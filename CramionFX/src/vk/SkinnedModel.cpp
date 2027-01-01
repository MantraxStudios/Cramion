#include "CramionFX/vk/SkinnedModel.h"

#include "CramionFX/asset/Dds.h"
#include "CramionFX/vk/GpuTypes.h"
#include "CramionFX/vk/SkinnedPass.h"
#include "CramionFX/vk/VulkanDevice.h"
#include "CramionFX/vk/VulkanDeviceUpload.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstring>
#include <iostream>
#include <functional>
#include <mutex>
#include <stdexcept>
#include <unordered_map>

namespace cramion::gfx {
namespace {

static_assert(sizeof(asset::SkinnedVertex) == 80, "meshlet_common.glsl lee los vertices como 20 floats");

// --- Texturas compartidas entre modelos ---
// La clave es el contenido (MurmurHash64A de los texeles, con el tamano y el
// formato) y el dispositivo: dos modelos con la misma imagen comparten la
// textura de la GPU. La cache solo guarda referencias debiles: la textura vive
// mientras algun modelo la use (los retirados esperan sus frames en vuelo).
std::uint64_t mix64(std::uint64_t a, std::uint64_t b) {
    std::uint64_t h = a ^ (b + 0x9e3779b97f4a7c15ULL + (a << 6) + (a >> 2));
    h ^= h >> 33;
    h *= 0xff51afd7ed558ccdULL;
    h ^= h >> 33;
    h *= 0xc4ceb9fe1a85ec53ULL;
    h ^= h >> 33;
    return h;
}

std::uint64_t murmur64(const std::uint8_t* data, std::size_t len, std::uint64_t seed) {
    constexpr std::uint64_t m = 0xc6a4a7935bd1e995ULL;
    constexpr int r = 47;
    std::uint64_t h = seed ^ (len * m);
    const std::size_t blocks = len / 8;
    for (std::size_t i = 0; i < blocks; ++i) {
        std::uint64_t k = 0;
        std::memcpy(&k, data + i * 8, 8);
        k *= m;
        k ^= k >> r;
        k *= m;
        h ^= k;
        h *= m;
    }
    const std::uint8_t* tail = data + blocks * 8;
    std::uint64_t t = 0;
    for (std::size_t i = 0; i < (len & 7); ++i) t |= static_cast<std::uint64_t>(tail[i]) << (8 * i);
    if ((len & 7) != 0) {
        h ^= t;
        h *= m;
    }
    h ^= h >> r;
    h *= m;
    h ^= h >> r;
    return h;
}

std::uint64_t textureKey(const asset::TextureData& texture, const void* device) {
    std::uint64_t key = murmur64(texture.pixels.data(), texture.pixels.size(), 0x5eed5eedULL);
    key = mix64(key, (static_cast<std::uint64_t>(texture.width) << 32) | texture.height);
    key = mix64(key, (static_cast<std::uint64_t>(texture.format) << 32) | texture.mip_levels);
    return mix64(key, reinterpret_cast<std::uintptr_t>(device));
}

// Mitad de lado (caja 2x2) de una imagen RGBA8.
std::vector<std::uint8_t> halveRgba(const std::uint8_t* src, std::uint32_t w, std::uint32_t h, std::uint32_t& out_w,
                                    std::uint32_t& out_h) {
    out_w = std::max(w / 2, 1u);
    out_h = std::max(h / 2, 1u);
    std::vector<std::uint8_t> out(static_cast<std::size_t>(out_w) * out_h * 4);
    for (std::uint32_t y = 0; y < out_h; ++y) {
        for (std::uint32_t x = 0; x < out_w; ++x) {
            const std::uint32_t x0 = std::min(x * 2, w - 1), x1 = std::min(x * 2 + 1, w - 1);
            const std::uint32_t y0 = std::min(y * 2, h - 1), y1 = std::min(y * 2 + 1, h - 1);
            for (int c = 0; c < 4; ++c) {
                const auto at = [&](std::uint32_t px, std::uint32_t py) {
                    return static_cast<std::uint32_t>(src[(static_cast<std::size_t>(py) * w + px) * 4 + static_cast<std::size_t>(c)]);
                };
                out[(static_cast<std::size_t>(y) * out_w + x) * 4 + static_cast<std::size_t>(c)] =
                    static_cast<std::uint8_t>((at(x0, y0) + at(x1, y0) + at(x0, y1) + at(x1, y1) + 2) / 4);
            }
        }
    }
    return out;
}

// Crea una textura RGBA8 sin sus `lod` mips mas grandes (no baja de kMinTextureLodSide).
void createRgbaLod(VulkanTexture& out, const VulkanDevice& device, std::uint32_t w, std::uint32_t h,
                   const std::uint8_t* pixels, int lod, UploadBatch& batch) {
    std::vector<std::uint8_t> current;
    const std::uint8_t* src = pixels;
    for (int i = 0; i < lod && std::min(w, h) >= 2 * asset::kMinTextureLodSide; ++i) {
        std::uint32_t nw = 0, nh = 0;
        current = halveRgba(src, w, h, nw, nh);
        src = current.data();
        w = nw;
        h = nh;
    }
    out.create(device, w, h, src, batch);
}

// Si las texturas perezosas (que no guardan pixeles) tienen alfa recortado:
// se mira al decodificarlas, una vez por textura.
std::mutex g_lazy_alpha_mutex;
std::unordered_map<std::uint64_t, bool> g_lazy_alpha;

// La ruta se normaliza para la clave (separadores y mayusculas, como el
// sistema de archivos de Windows): "Textures/Rock.png" y "textures/ROCK.png"
// son la misma imagen y se suben una vez. Y entra el uso (sRGB o lineal,
// BC1/BC7): resolveLazyTexture decodifica distinto segun el uso, y antes la
// misma imagen como albedo y como mascara compartia la del primero que llegaba.
std::string normalizedTexturePath(std::string path) {
    for (char& c : path) {
        if (c == '\\') c = '/';
#if defined(_WIN32)
        else if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
#endif
    }
    return path;
}

// Recarga en caliente (invalidateSharedTextureFile): archivos cambiados en
// disco y cuantas veces. Entran en la clave de las texturas perezosas cuya
// ruta (o receta empaquetada) los contiene: la siguiente subida hace otra
// textura aunque los modelos de antes sigan vivos con la vieja. Casi siempre
// vacio (solo se mira con el atomico).
std::mutex g_file_generation_mutex;
std::vector<std::pair<std::string, std::uint64_t>> g_file_generations;
std::atomic<bool> g_any_file_generation{false};

std::uint64_t lazyTextureKey(const asset::TextureData& texture, const void* device) {
    const std::string path = normalizedTexturePath(texture.source_path);
    std::uint64_t key = murmur64(reinterpret_cast<const std::uint8_t*>(path.data()), path.size(), 0x1a2e5eedULL);
    if (g_any_file_generation.load(std::memory_order_acquire)) {
        const std::lock_guard<std::mutex> lock(g_file_generation_mutex);
        for (const auto& [file, generation] : g_file_generations) {
            if (path.find(file) != std::string::npos) key = mix64(key, 0x4E1A0000ULL + generation);
        }
    }
    key = mix64(key, (texture.height_map ? 1ULL : 0ULL) | (static_cast<std::uint64_t>(asset::maxTextureSize()) << 1));
    key = mix64(key, 0x05A6E000ULL + static_cast<std::uint64_t>(texture.usage));
    return mix64(key, reinterpret_cast<std::uintptr_t>(device));
}

// --- Lo que comparten varios modelos ---
//
// Por su contenido: la misma clave es el mismo recurso de la GPU, y vive mientras algun
// modelo lo use (aqui solo hay referencias debiles). Cada uno recuerda el lote que lo
// sube: quien lo reutiliza no puede dibujarlo hasta que ese lote termine
// (UploadBatch::dependOn); si la fence ya no existe, termino hace tiempo.
//
// Con varios hilos de streaming y celdas que traen a la vez los mismos materiales, cada
// hilo decodificaba y subia lo mismo y solo se quedaba uno: el segundo espera al primero
// (que no espera a nadie mientras lo hace: sin ciclos posibles) y depende de su lote.
template <typename T>
class SharedResources {
public:
    // El de esa clave; si nadie lo tiene, el que devuelva `make` (sus copias, en `batch`).
    std::shared_ptr<T> get(std::uint64_t key, UploadBatch& batch, const std::function<std::shared_ptr<T>()>& make) {
        std::shared_ptr<Flight> mine;
        for (int attempt = 0; attempt < 2 && !mine; ++attempt) {
            std::shared_ptr<Flight> other;
            {
                const std::lock_guard<std::mutex> lock(mutex_);
                if (std::shared_ptr<T> alive = use(key, batch)) return alive;
                const auto [flight, inserted] = flights_.try_emplace(key);
                if (inserted) {
                    mine = flight->second = std::make_shared<Flight>();
                } else {
                    other = flight->second;
                }
            }
            if (!other) break;
            // Con tope: si algo raro lo retiene, se hace aqui.
            std::unique_lock<std::mutex> wait_lock(other->mutex);
            if (!other->cv.wait_for(wait_lock, std::chrono::seconds(2), [&] { return other->done; })) break;
            if (other->result) {
                batch.dependOn(other->fence);
                return other->result;
            }
            // Fallo en el otro hilo: se intenta aqui (una vez).
        }
        // Pase lo que pase (`make` puede lanzar), quien espera sigue.
        struct Landing {
            SharedResources& shared;
            std::uint64_t key;
            std::shared_ptr<Flight> flight;
            std::shared_ptr<T> result;
            std::shared_ptr<UploadFence> fence;
            ~Landing() {
                if (!flight) return;
                {
                    const std::lock_guard<std::mutex> lock(shared.mutex_);
                    const auto it = shared.flights_.find(key);
                    if (it != shared.flights_.end() && it->second == flight) shared.flights_.erase(it);
                }
                {
                    const std::lock_guard<std::mutex> lock(flight->mutex);
                    flight->done = true;
                    flight->result = std::move(result);
                    flight->fence = std::move(fence);
                }
                flight->cv.notify_all();
            }
        } landing{*this, key, mine, nullptr, nullptr};
        std::shared_ptr<T> made = make();
        // La GPU copia en el hasta que el lote termina, aunque el modelo se tire antes.
        batch.keepAlive(made);
        const std::lock_guard<std::mutex> lock(mutex_);
        // De vez en cuando, fuera los de modelos que ya no existen.
        if (entries_.size() > 4096) {
            std::erase_if(entries_, [](const auto& entry) { return entry.second.resource.expired(); });
        }
        if (std::shared_ptr<T> alive = use(key, batch)) {  // otro hilo lo subio a la vez
            landing.result = alive;
            landing.fence = entries_[key].fence.lock();
            return alive;
        }
        entries_[key] = Entry{made, batch.fence()};
        landing.result = made;
        landing.fence = batch.fence();
        return made;
    }

    // El que ya esta entero en la GPU con esa clave (nulo: no esta, o aun se copia).
    std::shared_ptr<T> ready(std::uint64_t key) {
        const std::lock_guard<std::mutex> lock(mutex_);
        const auto it = entries_.find(key);
        if (it == entries_.end()) return nullptr;
        const std::shared_ptr<UploadFence> fence = it->second.fence.lock();
        if (fence && !fence->done()) return nullptr;
        return it->second.resource.lock();
    }

private:
    struct Entry {
        std::weak_ptr<T> resource;
        std::weak_ptr<UploadFence> fence;
    };
    // Uno que otro hilo esta haciendo ahora mismo.
    struct Flight {
        std::mutex mutex;
        std::condition_variable cv;
        bool done = false;
        std::shared_ptr<T> result;  // nulo si fallo
        std::shared_ptr<UploadFence> fence;
    };

    // (con mutex_ tomado)
    std::shared_ptr<T> use(std::uint64_t key, UploadBatch& batch) {
        const auto it = entries_.find(key);
        if (it == entries_.end()) return nullptr;
        std::shared_ptr<T> alive = it->second.resource.lock();
        if (alive) batch.dependOn(it->second.fence.lock());
        return alive;
    }

    std::mutex mutex_;
    std::unordered_map<std::uint64_t, Entry> entries_;
    std::unordered_map<std::uint64_t, std::shared_ptr<Flight>> flights_;
};

// Las texturas que hay en la GPU, por imagen y detalle.
SharedResources<VulkanTexture>& sharedTextures() {
    static SharedResources<VulkanTexture> shared;
    return shared;
}

// La clave de una imagen a un detalle.
std::uint64_t textureLodKey(std::uint64_t image_key, int lod) {
    return mix64(image_key, 0x10D0000ull + static_cast<std::uint64_t>(lod));
}

std::shared_ptr<VulkanTexture> sharedTexture(std::uint64_t key, UploadBatch& batch,
                                             const std::function<void(VulkanTexture&)>& make) {
    return sharedTextures().get(key, batch, [&] {
        auto texture = std::make_shared<VulkanTexture>();
        make(*texture);
        return texture;
    });
}

// Vertices, indices... Las variantes de material de RenderSync copian la malla del
// original tal cual, asi que comparten sus buffers.
std::shared_ptr<VulkanBuffer> sharedBuffer(std::uint64_t key, UploadBatch& batch,
                                           const std::function<std::shared_ptr<VulkanBuffer>()>& make) {
    static SharedResources<VulkanBuffer> shared;
    return shared.get(key, batch, make);
}

template <typename T>
std::uint64_t vectorKey(const std::vector<T>& values, std::uint64_t seed) {
    return mix64(murmur64(reinterpret_cast<const std::uint8_t*>(values.data()), values.size() * sizeof(T), seed),
                 values.size());
}

// UV de lightmap empaquetadas como las lee skinned.vert (unorm16x2, u en los
// 16 bits bajos); (-1, -1) = sin lightmap (0xFFFFFFFF). Igual que
// lighting::packLightmapUv de CramionCore.
std::vector<std::uint32_t> packLightmapUvs(const std::vector<core::Vec2>& uvs) {
    std::vector<std::uint32_t> packed(uvs.size());
    const auto q = [](float v) { return static_cast<std::uint32_t>(std::clamp(v, 0.0f, 1.0f) * 65535.0f + 0.5f); };
    for (std::size_t i = 0; i < uvs.size(); ++i) {
        const core::Vec2& uv = uvs[i];
        if (uv.x < 0.0f || uv.y < 0.0f) {
            packed[i] = 0xFFFFFFFFu;
            continue;
        }
        const std::uint32_t value = q(uv.x) | (q(uv.y) << 16);
        packed[i] = value == 0xFFFFFFFFu ? 0xFFFEFFFFu : value;
    }
    return packed;
}

// Formato de Vulkan de una textura comprimida del DDS. Variantes UNORM: el
// shader linealiza el color base a mano.
vk::Format blockFormat(asset::TextureFormat format) {
    switch (format) {
        case asset::TextureFormat::Bc1: return vk::Format::eBc1RgbaUnormBlock;
        case asset::TextureFormat::Bc2: return vk::Format::eBc2UnormBlock;
        case asset::TextureFormat::Bc3: return vk::Format::eBc3UnormBlock;
        case asset::TextureFormat::Bc4: return vk::Format::eBc4UnormBlock;
        case asset::TextureFormat::Bc5: return vk::Format::eBc5UnormBlock;
        case asset::TextureFormat::Bc7: return vk::Format::eBc7UnormBlock;
        // Las de movil (MobileTextures.h).
        case asset::TextureFormat::Astc4x4: return vk::Format::eAstc4x4UnormBlock;
        case asset::TextureFormat::Etc2Rgba8: return vk::Format::eEtc2R8G8B8A8UnormBlock;
        case asset::TextureFormat::Rgba8: break;
    }
    return vk::Format::eR8G8B8A8Unorm;
}

// El color base tiene zonas recortadas por alfa (el raster las descarta con
// alfa < 0.5). DXT1 se toma como opaco; DXT3/5 y BC7 casi siempre llevan alfa
// cuando se eligen; RGBA8 se comprueba.
bool hasAlpha(const asset::TextureData& texture) {
    if (texture.alpha >= 0) return texture.alpha == 1;  // lo midio la compresion
    switch (texture.format) {
        case asset::TextureFormat::Rgba8:
            for (std::size_t i = 3; i < texture.pixels.size(); i += 4) {
                if (texture.pixels[i] < 128) {
                    return true;
                }
            }
            return false;
        case asset::TextureFormat::Bc2:
        case asset::TextureFormat::Bc3:
        case asset::TextureFormat::Bc7:
            return true;
        default:
            return false;
    }
}

}  // namespace

void invalidateSharedTextureFile(const std::string& path) {
    const std::string file = normalizedTexturePath(path);
    if (file.empty()) return;
    const std::lock_guard<std::mutex> lock(g_file_generation_mutex);
    const auto it = std::find_if(g_file_generations.begin(), g_file_generations.end(),
                                 [&](const auto& entry) { return entry.first == file; });
    if (it != g_file_generations.end()) {
        ++it->second;
    } else {
        g_file_generations.emplace_back(file, 1);
    }
    g_any_file_generation.store(true, std::memory_order_release);
}

std::uint32_t SkinnedModel::shadingBits(const asset::MaterialData& material) {
    const auto byte = [](float value) {
        return static_cast<std::uint32_t>(std::clamp(value, 0.0f, 1.0f) * 255.0f + 0.5f);
    };
    int model = std::clamp(material.shading_model, 0, 6);
    // La transmision es del vidrio (pasada forward); en lo opaco, estandar.
    if (model == 5 && !material.transparent) model = 0;
    float p0 = material.specular_tint;
    float p1 = 0.0f;
    float p2 = 0.0f;
    switch (model) {
        case 1: p0 = material.clearcoat; p1 = material.clearcoat_roughness; p2 = material.specular_tint; break;
        case 2: p0 = material.sheen; p1 = material.sheen_tint; p2 = material.specular_tint; break;
        case 3:
            p0 = material.subsurface;
            p1 = material.translucency;
            p2 = (material.subsurface_thickness - 0.01f) / 0.29f;
            break;
        case 4: p0 = material.anisotropy; p1 = material.anisotropy_rotation / 180.0f; p2 = material.specular_tint; break;
        case 5: p0 = (material.ior - 1.0f) / 1.5f; p1 = material.transmission_thickness / 0.2f; break;
        case 6: p0 = material.hair_shift; p1 = material.anisotropy_rotation / 180.0f; p2 = material.hair_secondary; break;
        default: break;
    }
    // Sin luz y opaco: el modelo 8 del G-buffer (lighting.frag deja albedo +
    // emision). Transparente: el bit de unlit de glass.frag.
    if (material.unlit && !material.transparent) model = kShadingUnlit;
    std::uint32_t bits = static_cast<std::uint32_t>(model) | (byte(p0) << 8) | (byte(p1) << 16) | (byte(p2) << 24);
    if (material.transparent) {
        bits |= (static_cast<std::uint32_t>(std::min<std::uint8_t>(material.transparent_blend, 2)) << kBlendShift);
        if (material.unlit) bits |= kShadingUnlitBit;
    }
    if (material.vertex_color_albedo) bits |= kShadingVertexColorBit;
    return bits;
}

std::uint32_t SkinnedModel::reliefFlags(std::uint32_t flags, const asset::MaterialData& material, bool has_height,
                                        bool tessellation) {
    flags &= ~(GpuSkinnedPush::kFlagHeightMap | GpuSkinnedPush::kFlagTessellation |
               GpuSkinnedPush::kFlagParallaxShadow | GpuSkinnedPush::kTessFactorMask |
               GpuSkinnedPush::kCloseDetailMask);
    // (El detalle de cerca lo tienen todos, con mapa de alturas o sin el.)
    flags |= static_cast<std::uint32_t>(std::clamp(material.close_detail * 8.0f + 0.5f, 0.0f, 15.0f))
             << GpuSkinnedPush::kCloseDetailShift;
    if (!has_height) return flags;
    if (material.tessellation && tessellation) {
        const auto factor = static_cast<std::uint32_t>(std::clamp(material.tessellation_density, 1.0f, 64.0f) + 0.5f);
        return flags | GpuSkinnedPush::kFlagTessellation | (factor << GpuSkinnedPush::kTessFactorShift);
    }
    // Parallax (tambien si se pidio teselacion y la GPU no la tiene).
    flags |= GpuSkinnedPush::kFlagHeightMap;
    if (material.parallax_shadows) flags |= GpuSkinnedPush::kFlagParallaxShadow;
    return flags;
}

void SkinnedModel::create(const VulkanDevice& device, const asset::ModelData& model,
                          const SkinnedPass& pass, int texture_lod, bool wait_for_gpu, float texel_need) {
    destroy();
    std::vector<asset::TextureSize> texture_sizes;
    texture_sizes.reserve(model.textures.size());
    for (const asset::TextureData& texture : model.textures) texture_sizes.push_back(asset::textureSize(texture));
    texture_detail_ = asset::textureDetail(model, texture_sizes);
    if (texel_need > 0.0f) texture_lod = std::min(texture_lod, asset::textureLodFor(texture_detail_.texels, texel_need));
    texture_lod_ = std::clamp(texture_lod, 0, asset::kMaxTextureLod);

    // Un lote para todo el modelo: antes cada buffer y cada textura esperaba
    // a la GPU por separado (un modelo con 30 texturas, ~32 esperas).
    const auto batch = std::make_shared<UploadBatch>(device);

    // (Tambien storage: los mesh shaders leen los vertices de los meshlets.)
    const std::uint64_t device_key = reinterpret_cast<std::uintptr_t>(&device);
    const std::uint64_t vertex_key = mix64(vectorKey(model.vertices.get(), 0x7e47e4ULL), device_key);
    vertices_ = sharedBuffer(vertex_key, *batch, [&] {
        return VulkanBuffer::createDeviceLocal(
            device, model.vertices.data(), sizeof(asset::SkinnedVertex) * model.vertices.size(),
            vk::BufferUsageFlagBits::eVertexBuffer | vk::BufferUsageFlagBits::eStorageBuffer, *batch);
    });
    // Indices de LOD0 y detras los de los LODs (sus submallas se desplazan).
    const std::uint64_t index_key =
        mix64(mix64(vectorKey(model.indices.get(), 0x1d1ce5ULL), vectorKey(model.lod_indices.get(), 0x10d1ULL)), device_key);
    indices_ = sharedBuffer(index_key, *batch, [&] {
        if (model.lod_indices.empty()) {
            return VulkanBuffer::createDeviceLocal(device, model.indices.data(),
                                                   sizeof(std::uint32_t) * model.indices.size(),
                                                   vk::BufferUsageFlagBits::eIndexBuffer, *batch);
        }
        std::vector<std::uint32_t> all;
        all.reserve(model.indices.size() + model.lod_indices.size());
        all.insert(all.end(), model.indices.begin(), model.indices.end());
        all.insert(all.end(), model.lod_indices.begin(), model.lod_indices.end());
        return VulkanBuffer::createDeviceLocal(device, all.data(), sizeof(std::uint32_t) * all.size(),
                                               vk::BufferUsageFlagBits::eIndexBuffer, *batch);
    });
    index_count_ = static_cast<std::uint32_t>(model.indices.size());
    // UV de lightmap (PLAN-LIGHTMAPS 1.6): una por vertice, compartidas como
    // los vertices (las variantes de material las copian del original).
    lightmap_uvs_.reset();
    if (!model.lightmap_uvs.empty() && model.lightmap_uvs.size() == model.vertices.size()) {
        lightmap_uvs_ = sharedBuffer(mix64(vectorKey(model.lightmap_uvs, 0x11e3a9ULL), device_key), *batch, [&] {
            const std::vector<std::uint32_t> packed = packLightmapUvs(model.lightmap_uvs);
            return VulkanBuffer::createDeviceLocal(device, packed.data(), sizeof(std::uint32_t) * packed.size(),
                                                   vk::BufferUsageFlagBits::eStorageBuffer, *batch);
        });
    }
    // Color de vertice (COLOR_0): uno por vertice, compartido igual.
    vertex_colors_.reset();
    if (!model.vertex_colors.empty() && model.vertex_colors.size() == model.vertices.size()) {
        vertex_colors_ = sharedBuffer(mix64(vectorKey(model.vertex_colors.get(), 0xc0102ULL), device_key), *batch, [&] {
            return VulkanBuffer::createDeviceLocal(device, model.vertex_colors.data(),
                                                   sizeof(std::uint32_t) * model.vertex_colors.size(),
                                                   vk::BufferUsageFlagBits::eStorageBuffer, *batch);
        });
    }
    // Formas de mezcla: empaquetadas por vertice para morph.comp (o, sin
    // compute, en la CPU). Sin formas no hay nada (coste cero).
    morph_sets_.clear();
    morph_pool_ = nullptr;
    morph_offsets_.reset();
    morph_entries_.reset();
    morph_packed_.reset();
    morph_targets_ = 0;
    morph_vertex_count_ = 0;
    morph_reach_.clear();
    if (!model.blend_shapes.empty()) {
        auto packed = std::make_shared<asset::PackedBlendShapes>(asset::packBlendShapes(model));
        if (!packed->empty()) {
            morph_targets_ = packed->targets;
            morph_vertex_count_ = static_cast<std::uint32_t>(model.vertices.size());
            morph_reach_ = packed->reach;
            if (pass.morphEnabled()) {
                morph_offsets_ = VulkanBuffer::createDeviceLocal(device, packed->offsets.data(),
                                                                 sizeof(std::uint32_t) * packed->offsets.size(),
                                                                 vk::BufferUsageFlagBits::eStorageBuffer, *batch);
                morph_entries_ = VulkanBuffer::createDeviceLocal(device, packed->entries.data(),
                                                                 sizeof(float) * packed->entries.size(),
                                                                 vk::BufferUsageFlagBits::eStorageBuffer, *batch);
                const vk::DescriptorPoolSize size{vk::DescriptorType::eStorageBuffer, 3};
                vk::DescriptorPoolCreateInfo morph_pool_info{};
                morph_pool_info.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet;
                morph_pool_info.maxSets = 1;
                morph_pool_info.setPoolSizes(size);
                morph_pool_ = vk::raii::DescriptorPool(device.handle(), morph_pool_info);
                const vk::DescriptorSetLayout layout = *pass.morphModelSetLayout();
                vk::DescriptorSetAllocateInfo alloc{};
                alloc.descriptorPool = *morph_pool_;
                alloc.setSetLayouts(layout);
                morph_sets_ = vk::raii::DescriptorSets(device.handle(), alloc);
                const std::array<vk::DescriptorBufferInfo, 3> infos = {
                    vk::DescriptorBufferInfo{*vertices_->handle(), 0, VK_WHOLE_SIZE},
                    vk::DescriptorBufferInfo{*morph_offsets_->handle(), 0, VK_WHOLE_SIZE},
                    vk::DescriptorBufferInfo{*morph_entries_->handle(), 0, VK_WHOLE_SIZE}};
                std::array<vk::WriteDescriptorSet, 3> writes{};
                for (std::uint32_t i = 0; i < writes.size(); ++i) {
                    writes[i].dstSet = *morph_sets_[0];
                    writes[i].dstBinding = i;
                    writes[i].descriptorType = vk::DescriptorType::eStorageBuffer;
                    writes[i].setBufferInfo(infos[i]);
                }
                device.handle().updateDescriptorSets(writes, nullptr);
            } else {
                morph_packed_ = std::move(packed);
            }
        }
    }

    submeshes_ = model.submeshes;
    box_ = core::Aabb{};
    for (std::size_t i = 0; i < submeshes_.size(); ++i) {
        const asset::SubMesh& s = submeshes_[i];
        if (i == 0) {
            box_ = core::Aabb{s.bounds_min, s.bounds_max};
            continue;
        }
        box_.min = core::Vec3{std::min(box_.min.x, s.bounds_min.x), std::min(box_.min.y, s.bounds_min.y), std::min(box_.min.z, s.bounds_min.z)};
        box_.max = core::Vec3{std::max(box_.max.x, s.bounds_max.x), std::max(box_.max.y, s.bounds_max.y), std::max(box_.max.z, s.bounds_max.z)};
    }
    lods_.clear();
    for (const asset::MeshLod& lod : model.lods) {
        Lod gpu{};
        gpu.submeshes = lod.submeshes;
        for (asset::SubMesh& submesh : gpu.submeshes) submesh.first_index += index_count_;
        gpu.error = lod.error;
        lods_.push_back(std::move(gpu));
    }
    rigid_ = model.animations.empty();

    // --- Texturas, con los texeles por defecto al final ---
    // La misma imagen en varios modelos (materiales compartidos) se sube una
    // vez: antes cada casa de un pueblo llevaba su copia de todas y la VRAM
    // se llenaba (decenas de modelos x cientos de MB).
    textures_.reserve(model.textures.size() + 3);
    std::vector<bool> lazy_alpha(model.textures.size(), false);
    for (std::size_t t = 0; t < model.textures.size(); ++t) {
        const asset::TextureData& stored = model.textures[t];
        const bool lazy = asset::isLazyTexture(stored);
        const std::uint64_t image_key = lazy ? lazyTextureKey(stored, &device) : textureKey(stored, &device);
        const int lod = texture_detail_.level(t, texture_lod_);  // (cada una, los que le sobran)
        texture_levels_.push_back(lod);
        const std::uint64_t key = textureLodKey(image_key, lod);
        textures_.push_back(sharedTexture(key, *batch, [&](VulkanTexture& out) {
            // Menos detalle que una version que ya esta en la GPU (el streaming la baja al
            // alejarse): copia de ella sin sus mips grandes. Antes se leia y descomprimia la
            // imagen entera otra vez para quedarse con su octava parte.
            for (int bigger = lod - 1; bigger >= 0; --bigger) {
                const std::uint64_t bigger_key = textureLodKey(image_key, bigger);
                const std::shared_ptr<VulkanTexture> source = sharedTextures().ready(bigger_key);
                if (!source) continue;
                std::uint32_t skip = 0;
                std::uint32_t side = std::min(source->width(), source->height());
                while (skip < static_cast<std::uint32_t>(lod - bigger) && skip + 1 < source->mipLevels() &&
                       side >= 2 * asset::kMinTextureLodSide) {
                    side /= 2;
                    ++skip;
                }
                if (skip == 0) break;  // ya es pequena: el camino de siempre
                batch->keepAlive(source);
                out.createReduced(device, batch->graphicsCommands(), *source, skip,
                                  vk::PipelineStageFlagBits2::eAllCommands);
                if (lazy) {
                    const std::lock_guard<std::mutex> lock(g_lazy_alpha_mutex);
                    const auto alpha = g_lazy_alpha.find(bigger_key);
                    g_lazy_alpha[key] = alpha != g_lazy_alpha.end() && alpha->second;
                }
                return;
            }
            // Perezosa: se decodifica aqui (este hilo) y se tira al subirla. De las que estan
            // en la cache solo se leen los mips que se van a subir.
            asset::TextureData decoded;
            asset::TextureTail tail;
            tail.skip = lod;
            if (lazy) {
                if (!asset::resolveLazyTexture(stored, decoded, &tail)) {
                    std::cerr << "[Vulkan] No se pudo leer la textura " << stored.name << "\n";
                    decoded.width = decoded.height = 1;
                    decoded.format = asset::TextureFormat::Rgba8;
                    decoded.pixels = {255, 255, 255, 255};
                }
                const bool alpha = hasAlpha(decoded);
                const std::lock_guard<std::mutex> lock(g_lazy_alpha_mutex);
                g_lazy_alpha[key] = alpha;
            }
            const asset::TextureData& texture = lazy ? decoded : stored;
            if (lazy) {
                asset::rememberTextureSize(stored, tail.skipped > 0 ? asset::TextureSize{tail.width, tail.height}
                                                                    : asset::TextureSize{texture.width, texture.height});
            }
            const int left = lod - tail.skipped;  // los que aun hay que quitar
            if (texture.format == asset::TextureFormat::Rgba8) {
                createRgbaLod(out, device, texture.width, texture.height, texture.pixels.data(), left, *batch);
            } else if (texture.format == asset::TextureFormat::Astc4x4 ? !device.textureCompressionAstcSupported()
                       : texture.format == asset::TextureFormat::Etc2Rgba8 ? !device.textureCompressionEtc2Supported()
                                                                            : !device.textureCompressionBcSupported()) {
                // GPU sin BC (casi todas las de movil): se descomprime aqui (el
                // nivel 0; los mips los hace la GPU). Antes el modelo entero
                // fallaba y el juego no arrancaba en esos moviles.
                // (ASTC no se decodifica en la CPU: no llega aqui, la cache de
                // movil solo se activa si la GPU lo lee.)
                const std::vector<std::uint8_t> rgba = asset::decodeBlockCompressed(texture);
                if (rgba.empty()) throw std::runtime_error("Textura comprimida con datos incompletos: " + texture.name);
                createRgbaLod(out, device, texture.width, texture.height, rgba.data(), left, *batch);
            } else {
                // Comprimida con mips: se salta los `left` mas grandes (si
                // tiene; sin bajar de kMinTextureLodSide).
                std::uint32_t w = texture.width;
                std::uint32_t h = texture.height;
                std::uint32_t mips = texture.mip_levels;
                std::size_t offset = 0;
                const std::uint32_t block = asset::blockBytes(texture.format);
                for (int i = 0; i < left && mips > 1 && std::min(w, h) >= 2 * asset::kMinTextureLodSide; ++i) {
                    offset += static_cast<std::size_t>(std::max((w + 3) / 4, 1u)) * std::max((h + 3) / 4, 1u) * block;
                    w = std::max(w / 2, 1u);
                    h = std::max(h / 2, 1u);
                    --mips;
                }
                if (offset >= texture.pixels.size()) {
                    offset = 0;
                    w = texture.width;
                    h = texture.height;
                    mips = texture.mip_levels;
                }
                out.createCompressed(device, w, h, blockFormat(texture.format), block, mips,
                                     texture.pixels.data() + offset, texture.pixels.size() - offset, *batch);
            }
            // Nombre de depuracion (RenderDoc/Nsight; solo con VK_EXT_debug_utils):
            // "Modelo: textura". La comparten los modelos con la misma imagen:
            // lleva el del primero que la subio.
            if (device.debugLabelsEnabled()) {
                const std::string texture_name =
                    stored.name.empty() ? "textura " + std::to_string(t) : stored.name;
                out.setName((model.name + ": " + texture_name).c_str());
            }
        }));
        if (lazy) {
            const std::lock_guard<std::mutex> lock(g_lazy_alpha_mutex);
            const auto it = g_lazy_alpha.find(key);
            lazy_alpha[t] = it != g_lazy_alpha.end() && it->second;
        }
    }
    const auto add_texel = [&](std::uint8_t r, std::uint8_t g, std::uint8_t b) {
        const std::array<std::uint8_t, 4> texel = {r, g, b, 255};
        const std::uint64_t key = mix64(0x7e7e1u ^ (static_cast<std::uint64_t>(r) << 16 | static_cast<std::uint64_t>(g) << 8 | b),
                                        reinterpret_cast<std::uintptr_t>(&device));
        textures_.push_back(
            sharedTexture(key, *batch, [&](VulkanTexture& out) { out.create(device, 1, 1, texel.data(), *batch); }));
        return textures_.size() - 1;
    };
    // Las que se han leido por primera vez: con su tamano de verdad.
    bool sizes_known = true;
    for (std::size_t t = 0; t < texture_sizes.size(); ++t) {
        if (texture_sizes[t].width != 0) continue;
        texture_sizes[t] = asset::textureSize(model.textures[t]);
        sizes_known = false;
    }
    if (!sizes_known) texture_detail_ = asset::textureDetail(model, texture_sizes);

    const std::size_t white_index = add_texel(255, 255, 255);
    // (0.5, 0.5, 1) en espacio tangente = la normal de la malla sin cambios.
    const std::size_t flat_normal_index = add_texel(128, 128, 255);
    const std::size_t black_index = add_texel(0, 0, 0);
    white_index_ = white_index;
    black_index_ = black_index;
    render_texture_refs_.clear();

    // --- Un descriptor set por material ---
    const auto material_count = static_cast<std::uint32_t>(model.materials.size());

    // (+ por material: un uniform buffer, el tiling de las UV, binding 9, y
    // dos storage buffers, las UV de lightmap y el color de vertice, 10 y 11.)
    const std::array<vk::DescriptorPoolSize, 3> pool_sizes = {
        vk::DescriptorPoolSize{vk::DescriptorType::eCombinedImageSampler,
                               material_count * SkinnedPass::kMaterialBindingCount},
        vk::DescriptorPoolSize{vk::DescriptorType::eUniformBuffer, std::max(material_count, 1u)},
        vk::DescriptorPoolSize{vk::DescriptorType::eStorageBuffer, std::max(material_count, 1u) * 2}};
    vk::DescriptorPoolCreateInfo pool_info{};
    pool_info.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet;
    pool_info.maxSets = material_count;
    pool_info.setPoolSizes(pool_sizes);
    pool_ = vk::raii::DescriptorPool(device.handle(), pool_info);

    const std::vector<vk::DescriptorSetLayout> layouts(material_count, *pass.materialSetLayout());
    vk::DescriptorSetAllocateInfo alloc_info{};
    alloc_info.descriptorPool = *pool_;
    alloc_info.setSetLayouts(layouts);
    material_sets_ = vk::raii::DescriptorSets(device.handle(), alloc_info);

    const auto pick = [](std::int32_t texture, std::size_t fallback) {
        return (texture >= 0) ? static_cast<std::size_t>(texture) : fallback;
    };

    // --- Tiling de las UV (binding kMaterialUvBinding de cada set) ---
    // Un vec4 por material (xy repeticion, zw desplazamiento), cada uno en su
    // offset alineado. Compartido por contenido como la geometria: los modelos
    // sin tiling (casi todos) usan el mismo buffer de identidad, y las
    // variantes con el mismo tiling, el mismo.
    const auto uv_transform = [](const asset::MaterialData& material) {
        return core::Vec4{material.uv_scale.x, material.uv_scale.y, material.uv_offset.x, material.uv_offset.y};
    };
    const vk::DeviceSize uv_stride =
        std::max<vk::DeviceSize>(device.limits().minUniformBufferOffsetAlignment, sizeof(core::Vec4));
    bool tiled = false;
    for (const asset::MaterialData& material : model.materials) {
        tiled = tiled || material.uv_scale.x != 1.0f || material.uv_scale.y != 1.0f || material.uv_offset.x != 0.0f ||
                material.uv_offset.y != 0.0f;
    }
    std::vector<std::uint8_t> uv_data(static_cast<std::size_t>(uv_stride) * (tiled ? material_count : 1u), 0);
    for (std::uint32_t m = 0; m < (tiled ? material_count : 1u); ++m) {
        const core::Vec4 value = tiled ? uv_transform(model.materials[m]) : core::Vec4{1.0f, 1.0f, 0.0f, 0.0f};
        std::memcpy(uv_data.data() + static_cast<std::size_t>(uv_stride) * m, &value, sizeof(value));
    }
    uv_buffer_ = sharedBuffer(mix64(vectorKey(uv_data, 0x71e5ULL), device_key), *batch, [&] {
        return VulkanBuffer::createDeviceLocal(device, uv_data.data(), uv_data.size(),
                                               vk::BufferUsageFlagBits::eUniformBuffer, *batch);
    });

    materials_.reserve(material_count);
    material_views_.assign(material_count, std::vector<vk::ImageView>(SkinnedPass::kMaterialBindingCount));
    material_sampler_revision_ = pass.samplerRevision();
    for (std::uint32_t m = 0; m < material_count; ++m) {
        const asset::MaterialData& material = model.materials[m];

        Material gpu{};
        gpu.base_color = material.base_color;
        const bool parallax = material.height_scale > 0.0f && material.occlusion_texture >= 0;
        gpu.emissive = core::Vec4{material.emissive.x, material.emissive.y, material.emissive.z,
                                  parallax ? material.height_scale : 0.0f};
        gpu.shader_flags = material.specular_map && material.metallic_roughness_texture >= 0
                               ? GpuSkinnedPush::kFlagSpecularMap
                               : 0u;
        gpu.shader_flags = reliefFlags(gpu.shader_flags, material, parallax, pass.tessellationEnabled());
        if (lightmap_uvs_) gpu.shader_flags |= GpuSkinnedPush::kFlagLightmap;
        if (vertex_colors_) gpu.shader_flags |= GpuSkinnedPush::kFlagVertexColor;
        gpu.shading = shadingBits(material);
        // El signo de la escala del normal map dice su convenio (ver
        // skinned.frag): positivo = OpenGL, negativo = DirectX.
        gpu.params = core::Vec4{material.metallic, material.roughness, material.occlusion_strength,
                                material.normal_map_directx ? -material.normal_scale
                                                            : material.normal_scale};
        gpu.reflectance = material.reflectance;
        gpu.transparent = material.transparent;
        gpu.surface_shader = material.surface_shader;
        gpu.surface_params = material.surface_params;
        gpu.uv_transform = uv_transform(material);

        // Sin textura emisiva, el factor multiplica al blanco: un material
        // emisivo liso (glTF sin mapa) sigue brillando.
        const bool emits =
            material.emissive.x > 0.0f || material.emissive.y > 0.0f || material.emissive.z > 0.0f;

        // Mismo orden que los bindings del set 1 (ver SkinnedPass).
        // (+ las 4 del shader de superficie del usuario, blancas si no hay.)
        const std::array<std::size_t, SkinnedPass::kMaterialBindingCount> textures = {
            pick(material.albedo_texture, white_index),
            pick(material.metallic_roughness_texture, white_index),
            pick(material.normal_texture, flat_normal_index),
            pick(material.occlusion_texture, white_index),
            pick(material.emissive_texture, emits ? white_index : black_index),
            pick(material.surface_textures[0], white_index),
            pick(material.surface_textures[1], white_index),
            pick(material.surface_textures[2], white_index),
            pick(material.surface_textures[3], white_index),
        };
        gpu.albedo_texture = static_cast<std::uint32_t>(textures[0]);
        gpu.metallic_roughness_texture = static_cast<std::uint32_t>(textures[1]);
        gpu.emissive_texture = static_cast<std::uint32_t>(textures[4]);
        if (material.albedo_texture >= 0) {
            const auto albedo = static_cast<std::size_t>(material.albedo_texture);
            gpu.alpha_masked = albedo < lazy_alpha.size() && asset::isLazyTexture(model.textures[albedo])
                                   ? lazy_alpha[albedo]
                                   : hasAlpha(model.textures[albedo]);
        }
        // Un factor de alfa bajo recorta aunque la textura sea opaca (como en
        // skinned.frag): la sombra y los rayos tienen que recortarlo igual.
        gpu.texture_alpha = gpu.alpha_masked;
        gpu.alpha_masked = gpu.texture_alpha || gpu.base_color.w < 0.5f;
        // BC1 que no viene de la cache de texturas (un DDS del artista): puede
        // llevar el alfa de 1 bit, asi que se trata como recortada.
        bool unknown_alpha = false;
        if (material.albedo_texture >= 0 && static_cast<std::size_t>(material.albedo_texture) < model.textures.size()) {
            const asset::TextureData& albedo = model.textures[static_cast<std::size_t>(material.albedo_texture)];
            unknown_alpha = !asset::isLazyTexture(albedo) && albedo.alpha < 0 && albedo.format == asset::TextureFormat::Bc1;
        }
        // Con texture_alpha (no alpha_masked): el factor base_color.w cambia en
        // vivo y bindMaterialPipeline lo mira aparte.
        gpu.opaque_albedo = !gpu.texture_alpha && !unknown_alpha && material.albedo_render_texture < 0;
        materials_.push_back(gpu);
        if (material.albedo_render_texture >= 0) render_texture_refs_.push_back({m, 0, material.albedo_render_texture});
        if (material.emissive_render_texture >= 0) render_texture_refs_.push_back({m, 4, material.emissive_render_texture});

        std::array<vk::DescriptorImageInfo, SkinnedPass::kMaterialBindingCount> infos{};
        for (std::uint32_t t = 0; t < SkinnedPass::kMaterialBindingCount; ++t) {
            infos[t].sampler = *pass.sampler();
            infos[t].imageView = *textures_[textures[t]]->view();
            infos[t].imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
            material_views_[m][t] = infos[t].imageView;
        }

        std::array<vk::WriteDescriptorSet, SkinnedPass::kMaterialBindingCount + 1> writes{};
        for (std::uint32_t t = 0; t < SkinnedPass::kMaterialBindingCount; ++t) {
            writes[t].dstSet = *material_sets_[m];
            writes[t].dstBinding = t;
            writes[t].descriptorType = vk::DescriptorType::eCombinedImageSampler;
            writes[t].setImageInfo(infos[t]);
        }
        // Modo compatible: el set solo tiene las texturas PBR (y el tiling,
        // que va justo detras de las que se escriben).
        const std::uint32_t texture_writes = SkinnedPass::materialBindingCount();
        const vk::DescriptorBufferInfo uv_info{*uv_buffer_->handle(), tiled ? uv_stride * m : 0,
                                               sizeof(core::Vec4)};
        vk::WriteDescriptorSet& uv_write = writes[texture_writes];
        uv_write = vk::WriteDescriptorSet{};
        uv_write.dstSet = *material_sets_[m];
        uv_write.dstBinding = SkinnedPass::kMaterialUvBinding;
        uv_write.descriptorType = vk::DescriptorType::eUniformBuffer;
        uv_write.setBufferInfo(uv_info);
        device.handle().updateDescriptorSets(
            vk::ArrayProxy<const vk::WriteDescriptorSet>(texture_writes + 1, writes.data()), nullptr);
        // Binding 10: sus UV de lightmap (o el buffer ficticio de la pasada).
        vk::DescriptorBufferInfo lightmap_info{};
        lightmap_info.buffer = lightmap_uvs_ ? *lightmap_uvs_->handle() : *pass.dummyLightmapUvs().handle();
        lightmap_info.range = VK_WHOLE_SIZE;
        vk::WriteDescriptorSet lightmap_write{};
        lightmap_write.dstSet = *material_sets_[m];
        lightmap_write.dstBinding = SkinnedPass::kLightmapUvBinding;
        lightmap_write.descriptorType = vk::DescriptorType::eStorageBuffer;
        lightmap_write.setBufferInfo(lightmap_info);
        // Binding 11: su color de vertice (o el mismo ficticio).
        vk::DescriptorBufferInfo color_info{};
        color_info.buffer = vertex_colors_ ? *vertex_colors_->handle() : *pass.dummyLightmapUvs().handle();
        color_info.range = VK_WHOLE_SIZE;
        vk::WriteDescriptorSet color_write = lightmap_write;
        color_write.dstBinding = SkinnedPass::kVertexColorBinding;
        color_write.setBufferInfo(color_info);
        const std::array<vk::WriteDescriptorSet, 2> buffer_writes = {lightmap_write, color_write};
        device.handle().updateDescriptorSets(buffer_writes, nullptr);
    }

    // --- Grupos de dibujo (un grupo por material con submallas opacas) ---
    draw_groups_.clear();
    submesh_groups_.assign(submeshes_.size(), kNoGroup);
    std::vector<std::uint32_t> material_group(materials_.size(), kNoGroup);
    for (std::uint32_t i = 0; i < submeshes_.size(); ++i) {
        const std::uint32_t material = submeshes_[i].material;
        if (materials_[material].transparent) {
            continue;
        }
        if (material_group[material] == kNoGroup) {
            material_group[material] = static_cast<std::uint32_t>(draw_groups_.size());
            draw_groups_.push_back(DrawGroup{material, 0, 0});
        }
        submesh_groups_[i] = material_group[material];
        ++draw_groups_[material_group[material]].capacity;
    }
    // Las submallas de los LODs, al grupo de su material (un material que
    // solo aparece en un LOD no pasa: generateLods no crea materiales).
    for (Lod& lod : lods_) {
        lod.groups.resize(lod.submeshes.size());
        for (std::size_t i = 0; i < lod.submeshes.size(); ++i) {
            const std::uint32_t material = lod.submeshes[i].material;
            lod.groups[i] = material < material_group.size() ? material_group[material] : kNoGroup;
        }
    }
    slot_count_ = 0;
    for (DrawGroup& group : draw_groups_) {
        group.first_slot = slot_count_;
        slot_count_ += group.capacity;
    }

    shareMeshlets(device, model, pass, *batch, mix64(vertex_key, index_key));

    // Todo grabado: un envio (sin esperar a la GPU salvo que se pida).
    upload_ = batch->submit();
    if (wait_for_gpu) waitUpload();

    if (VulkanDevice::debugLog()) {
        std::cout << "[Vulkan] Modelo " << model.name << " subido: " << model.textures.size()
                  << " texturas con mipmaps, " << material_count << " materiales\n";
    }
}

std::int64_t SkinnedModel::textureLodCost(const VulkanDevice& device, const asset::ModelData& model, int lod,
                                          bool rays) const {
    std::int64_t change = 0;
    const std::size_t count = std::min(textures_.size(), model.textures.size());
    for (std::size_t t = 0; t < count; ++t) {
        const std::shared_ptr<VulkanTexture>& current = textures_[t];
        if (!current || std::find(textures_.begin(), textures_.begin() + static_cast<std::ptrdiff_t>(t), current) !=
                            textures_.begin() + static_cast<std::ptrdiff_t>(t)) {
            continue;  // (la misma imagen dos veces en el modelo cuenta una)
        }
        const auto now = static_cast<std::int64_t>(current->bytes());
        const asset::TextureData& stored = model.textures[t];
        const int from = t < texture_levels_.size() ? texture_levels_[t] : texture_lod_;
        const int to = texture_detail_.level(t, lod);
        if (from == to) continue;  // esta se queda como esta
        const bool shared = asset::isLazyTexture(stored) &&
                            sharedTextures().ready(textureLodKey(lazyTextureKey(stored, &device), to)) != nullptr;
        if (!shared) change += to < from ? now << (2 * (from - to)) : now >> (2 * (to - from));
        // La de ahora se va si solo la usa este modelo (y, con rayos, su escena).
        if (current.use_count() <= (rays ? 2 : 1)) change -= now;
    }
    return change;
}

bool SkinnedModel::uploadReady() const {
    if (!upload_) return true;
    if (!upload_->done()) return false;
    upload_.reset();
    return true;
}

void SkinnedModel::waitUpload() const {
    if (!upload_) return;
    upload_->wait();
    upload_.reset();
}

void SkinnedModel::shareMeshlets(const VulkanDevice& device, const asset::ModelData& model, const SkinnedPass& pass,
                                 UploadBatch& batch, std::uint64_t mesh_key) {
    meshlets_.reset();
    // Solo escenarios (rigidos): los animados se deforman y sus esferas y conos no valdrian.
    if (!pass.meshShadersEnabled() || !rigid_ || model.vertices.empty()) return;
    std::vector<bool> transparent(materials_.size());
    for (std::size_t m = 0; m < materials_.size(); ++m) transparent[m] = materials_[m].transparent;
    // La malla, como esta repartida y que no lleva meshlets.
    std::uint64_t key = mix64(mesh_key, 0x3E541E75ULL);
    const auto add = [&](const std::vector<asset::SubMesh>& submeshes) {
        key = mix64(key, submeshes.size());
        for (const asset::SubMesh& s : submeshes) {
            key = mix64(key, (static_cast<std::uint64_t>(s.first_index) << 32) | s.index_count);
            key = mix64(key, s.material < transparent.size() && transparent[s.material] ? 1 : 0);
        }
    };
    add(model.submeshes);
    for (const asset::MeshLod& lod : model.lods) add(lod.submeshes);
    static SharedResources<const MeshletSet> shared;
    std::shared_ptr<const MeshletSet> set =
        shared.get(key, batch, [&] { return uploadMeshlets(device, model, pass, batch, transparent); });
    if (set->buffer) meshlets_ = std::move(set);
}

std::shared_ptr<const SkinnedModel::MeshletSet> SkinnedModel::uploadMeshlets(const VulkanDevice& device,
                                                                             const asset::ModelData& model,
                                                                             const SkinnedPass& pass, UploadBatch& batch,
                                                                             const std::vector<bool>& transparent) const {
    auto set = std::make_shared<MeshletSet>();
    asset::MeshletMesh mesh = asset::meshletsOf(model, transparent);
    if (mesh.meshlets.empty()) return set;  // (todo transparente)
    for (const std::vector<MeshletRange>& level : mesh.ranges) {
        for (const MeshletRange& range : level) set->max_cluster = std::max(set->max_cluster, range.count);
    }
    set->ranges = std::move(mesh.ranges);
    set->closed = mesh.closed;
    set->one_bone = mesh.one_bone;
    mesh.triangles.resize((mesh.triangles.size() + 3) / 4 * 4);  // (la GPU los lee de cuatro en cuatro bytes)

    const auto storage = vk::BufferUsageFlagBits::eStorageBuffer;
    set->mesh = vertices_;
    static_assert(sizeof(asset::Meshlet) == sizeof(GpuMeshlet) &&
                  offsetof(asset::Meshlet, cone_axis_cutoff) == offsetof(GpuMeshlet, cone_axis_cutoff) &&
                  offsetof(asset::Meshlet, cone_apex) == offsetof(GpuMeshlet, cone_apex) &&
                  offsetof(asset::Meshlet, vertex_offset) == offsetof(GpuMeshlet, vertex_offset) &&
                  offsetof(asset::Meshlet, triangle_offset) == offsetof(GpuMeshlet, triangle_offset) &&
                  offsetof(asset::Meshlet, vertex_count) == offsetof(GpuMeshlet, vertex_count) &&
                  offsetof(asset::Meshlet, triangle_count) == offsetof(GpuMeshlet, triangle_count));
    set->buffer = VulkanBuffer::createDeviceLocal(device, mesh.meshlets.data(), sizeof(GpuMeshlet) * mesh.meshlets.size(),
                                                  storage, batch);
    set->vertices = VulkanBuffer::createDeviceLocal(device, mesh.vertices.data(),
                                                    sizeof(std::uint32_t) * mesh.vertices.size(), storage, batch);
    set->triangles = VulkanBuffer::createDeviceLocal(device, mesh.triangles.data(), mesh.triangles.size(), storage, batch);

    const vk::DescriptorPoolSize pool_size{vk::DescriptorType::eStorageBuffer, 4};
    vk::DescriptorPoolCreateInfo pool_info{};
    pool_info.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet;
    pool_info.maxSets = 1;
    pool_info.setPoolSizes(pool_size);
    set->pool = vk::raii::DescriptorPool(device.handle(), pool_info);
    const vk::DescriptorSetLayout layout = *pass.meshletSetLayout();
    vk::DescriptorSetAllocateInfo alloc{};
    alloc.descriptorPool = *set->pool;
    alloc.setSetLayouts(layout);
    set->sets = vk::raii::DescriptorSets(device.handle(), alloc);
    const std::array<vk::DescriptorBufferInfo, 4> infos = {
        vk::DescriptorBufferInfo{*set->mesh->handle(), 0, VK_WHOLE_SIZE},
        vk::DescriptorBufferInfo{*set->buffer->handle(), 0, VK_WHOLE_SIZE},
        vk::DescriptorBufferInfo{*set->vertices->handle(), 0, VK_WHOLE_SIZE},
        vk::DescriptorBufferInfo{*set->triangles->handle(), 0, VK_WHOLE_SIZE}};
    std::array<vk::WriteDescriptorSet, 4> writes{};
    for (std::uint32_t i = 0; i < 4; ++i) {
        writes[i].dstSet = *set->sets[0];
        writes[i].dstBinding = i;
        writes[i].descriptorType = vk::DescriptorType::eStorageBuffer;
        writes[i].setBufferInfo(infos[i]);
    }
    device.handle().updateDescriptorSets(writes, nullptr);
    if (VulkanDevice::debugLog()) {
        std::cout << "[Vulkan] " << model.name << ": " << mesh.meshlets.size() << " meshlets en " << model.lods.size() + 1 << " LODs"
                  << (set->closed ? " (malla cerrada)" : "") << "\n";
    }
    return set;
}

void SkinnedModel::setMaterialImage(const VulkanDevice& device, const SkinnedPass& pass, std::uint32_t material,
                                    std::uint32_t binding, vk::ImageView view) {
    if (material >= material_sets_.size()) return;
    if (!view) view = *textures_[binding == 4 ? black_index_ : white_index_]->view();
    vk::DescriptorImageInfo info{};
    info.sampler = *pass.sampler();
    info.imageView = view;
    info.imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
    vk::WriteDescriptorSet write{};
    write.dstSet = *material_sets_[material];
    write.dstBinding = binding;
    write.descriptorType = vk::DescriptorType::eCombinedImageSampler;
    write.setImageInfo(info);
    device.handle().updateDescriptorSets(write, nullptr);
    if (material < material_views_.size() && binding < material_views_[material].size()) {
        material_views_[material][binding] = view;
    }
}

void SkinnedModel::refreshSampler(const VulkanDevice& device, const SkinnedPass& pass) {
    const std::uint32_t count = SkinnedPass::materialBindingCount();
    std::vector<vk::DescriptorImageInfo> infos;
    std::vector<vk::WriteDescriptorSet> writes;
    infos.reserve(static_cast<std::size_t>(material_sets_.size()) * count);
    writes.reserve(infos.capacity());
    for (std::size_t m = 0; m < material_sets_.size() && m < material_views_.size(); ++m) {
        for (std::uint32_t t = 0; t < count && t < material_views_[m].size(); ++t) {
            if (!material_views_[m][t]) continue;
            infos.push_back(vk::DescriptorImageInfo{*pass.sampler(), material_views_[m][t],
                                                    vk::ImageLayout::eShaderReadOnlyOptimal});
            vk::WriteDescriptorSet write{};
            write.dstSet = *material_sets_[m];
            write.dstBinding = t;
            write.descriptorType = vk::DescriptorType::eCombinedImageSampler;
            write.setImageInfo(infos.back());  // reservado: la direccion no cambia
            writes.push_back(write);
        }
    }
    if (!writes.empty()) device.handle().updateDescriptorSets(writes, nullptr);
    material_sampler_revision_ = pass.samplerRevision();
}

void SkinnedModel::destroy() {
    morph_reach_.clear();
    morph_sets_.clear();
    morph_pool_ = nullptr;
    morph_offsets_.reset();
    morph_entries_.reset();
    morph_packed_.reset();
    morph_targets_ = 0;
    morph_vertex_count_ = 0;
    // (Si la GPU aun los copia, el lote de subida los mantiene vivos.)
    meshlets_.reset();
    upload_.reset();
    material_sets_.clear();
    material_views_.clear();
    material_sampler_revision_ = 0;
    pool_ = nullptr;
    uv_buffer_.reset();
    textures_.clear();
    texture_detail_ = {};
    texture_levels_.clear();
    materials_.clear();
    submeshes_.clear();
    lods_.clear();
    limited_indices_.reset();
    limited_ = {};
    indices_.reset();
    vertices_.reset();
    lightmap_uvs_.reset();
    vertex_colors_.reset();
    index_count_ = 0;
}

std::shared_ptr<VulkanBuffer> SkinnedModel::setLimited(std::shared_ptr<VulkanBuffer> indices,
                                                       std::vector<asset::SubMesh> submeshes) {
    std::shared_ptr<VulkanBuffer> before = std::exchange(limited_indices_, std::move(indices));
    limited_ = {};
    if (!limited_indices_) return before;
    limited_.submeshes = std::move(submeshes);
    limited_.groups.reserve(limited_.submeshes.size());
    for (const asset::SubMesh& submesh : limited_.submeshes) {
        const auto group = std::find_if(draw_groups_.begin(), draw_groups_.end(),
                                        [&](const DrawGroup& g) { return g.material == submesh.material; });
        limited_.groups.push_back(group == draw_groups_.end() ? kNoGroup
                                                              : static_cast<std::uint32_t>(group - draw_groups_.begin()));
    }
    return before;
}

const VulkanBuffer& SkinnedModel::emptyBuffer() {
    static const VulkanBuffer empty;
    return empty;
}

}  // namespace cramion::gfx
