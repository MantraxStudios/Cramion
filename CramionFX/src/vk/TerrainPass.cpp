#include "CramionFX/vk/VulkanCompat.h"
#include "CramionFX/vk/PipelineBatch.h"
#include "CramionFX/vk/TerrainPass.h"
#include "CramionFX/vk/GBuffer.h"

#include "CramionFX/asset/GroundTexture.h"
#include "CramionFX/asset/ImageFile.h"
#include "CramionFX/asset/MobileTextures.h"
#include "CramionFX/asset/TextureCompression.h"
#include "CramionFX/core/Frustum.h"
#include "CramionFX/vk/VulkanDevice.h"
#include "CramionFX/vk/VulkanShader.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <iostream>
#include <unordered_set>
#include <thread>
#include <mutex>
#include <filesystem>
#include <chrono>
#include <atomic>
#include <memory>
#include <string>
#include <utility>

namespace cramion::gfx {

namespace {

constexpr std::uint32_t kPatchCells = 32;      // celdas por lado de un trozo
// Lado de las texturas de capa del suelo con baldosas (se reescalan). A 512, una
// que se repite cada 4 m son 128 texeles por metro: borrosa a los pies.
#if defined(__ANDROID__)
constexpr std::uint32_t kLayerSize = 512;
#else
constexpr std::uint32_t kLayerSize = 1024;
#endif
constexpr std::uint32_t kQuickGroundSize = 512;  // las del suelo sin repeticion mientras se comprimen las buenas
constexpr std::uint32_t kMaxTerrainSlices = 16;  // laminas del array de texturas (terrain.frag)
// Lado maximo de las fotos del suelo sin repeticion (GroundBuild): el color y el
// detalle (normales y superficie), segun la gama.
struct GroundSides {
    std::uint32_t color;
    std::uint32_t detail;
};
constexpr GroundSides groundSidesFor(HardwareTier tier) {
    switch (tier) {
        case HardwareTier::Low: return {1024, 512};
        case HardwareTier::Medium: return {1536, 1024};
        case HardwareTier::High: return {2048, 1536};
        case HardwareTier::Ultra: return {2048, 2048};
    }
    return {1536, 1024};
}
// El mayor lado que se hace sin pasar de la foto ni del tope.
constexpr std::uint32_t groundSide(std::uint32_t source, std::uint32_t largest) {
    for (const std::uint32_t side : {2048u, 1536u, 1024u}) {
        if (side <= largest && source >= side) return side;
    }
    return kQuickGroundSize;
}
constexpr vk::Format kHeightFormat = vk::Format::eR32Sfloat;
constexpr vk::Format kSplatFormat = vk::Format::eR8G8B8A8Unorm;
constexpr vk::Format kLayerFormat = vk::Format::eR8G8B8A8Unorm;
constexpr vk::Format kHoleFormat = vk::Format::eR8Unorm;  // agujeros: 0 suelo, 1 agujero

// Debe coincidir con TerrainParams de terrain.vert / terrain.frag.
struct GpuTerrainParams {
    core::Vec4 origin_size;  // xyz origen, w tamano
    core::Vec4 info;         // x altura maxima, y resolucion, z 1/resolucion, w capas
    core::Vec4 layer_params[kMaxTerrainLayers];  // x repeticion (m), y rugosidad, z metal, w fuerza normal
    core::Vec4 layer_tint[kMaxTerrainLayers];    // rgb tinte, a = tiene color
    core::Vec4 layer_extra[kMaxTerrainLayers];   // x = tiene normal map
    // Suelo bajo la hierba (terrain.frag): x = capa de la hierba (-1 = sin
    // hierba), y = 1 si hay briznas + 2 si hay rodales bajos + 4 sin el relieve de lejos, z = empiezan a irse (m), w = distancia maxima.
    core::Vec4 grass_floor;
    core::Vec4 grass_floor_color;  // rgb = color de la punta (sRGB), a = umbral de la capa
    // x = triplanar, y = nitidez, z = escala de la altura, w = desplazamiento.
    core::Vec4 layer_blend[kMaxTerrainLayers];
    // x = tiene agujeros, y = transicion de la mezcla por altura (0 = sin ella).
    core::Vec4 surface_flags;
    // El prado de terrain.frag (TerrainPass::grassFloor): color de la base y
    // variacion; color seco y su capa; altura, extincion, hasta donde las
    // briznas son todas y area de hoja; hacia el sol.
    core::Vec4 meadow[4];
    // Sin repeticion (terrain_layers.glsl). De cada foto: su media (a = altura) y
    // x = contraste de lejos, y = giro maximo, z = 1 normal + 2 superficie, w = 1 / metros.
    core::Vec4 slice_mean[kMaxTerrainSlices];
    core::Vec4 slice_shape[kMaxTerrainSlices];
    core::Vec4 layer_ground[kMaxTerrainLayers];  // x = fuerza (0 = baldosas), y = estratos, z = relieve de cerca (m), w = triplanar
    // La segunda version: x = su lamina (0 = no hay), z = parte del suelo. Y de la capa: y = escala de la altura, w = desplazamiento.
    core::Vec4 layer_second[kMaxTerrainLayers];
    core::Vec4 ground;       // xy = sitio de este terreno en el dibujo (m), z = manchas, w = calidad (0 = una muestra)
    core::Vec4 ground_look;  // x = con relieve de cerca, z = lado de las fotos (pixeles)
};
static_assert(sizeof(GpuTerrainParams) == 16 * (2 + 3 * kMaxTerrainLayers + 2 + kMaxTerrainLayers + 1 + 4 +
                                                2 * kMaxTerrainSlices + 2 * kMaxTerrainLayers + 2),
              "GpuTerrainParams debe coincidir con TerrainParams (std140)");

// Debe coincidir con el push de terrain.vert.
struct GpuTerrainPush {
    core::Vec4 chunk;                 // xy = esquina (0..1), z = tamano (0..1), w = faldon (m)
    core::Mat4 light_view_projection;
    std::uint32_t shadow = 0;
    std::uint32_t pad[3] = {0, 0, 0};
};

void barrier(const vk::raii::CommandBuffer& cmd, vk::Image image, vk::ImageLayout from, vk::ImageLayout to,
             vk::PipelineStageFlags2 src_stage, vk::AccessFlags2 src_access, vk::PipelineStageFlags2 dst_stage,
             vk::AccessFlags2 dst_access, std::uint32_t base_mip = 0, std::uint32_t mips = 1,
             std::uint32_t layers = 1) {
    vk::ImageMemoryBarrier2 b{};
    b.srcStageMask = src_stage;
    b.srcAccessMask = src_access;
    b.dstStageMask = dst_stage;
    b.dstAccessMask = dst_access;
    b.oldLayout = from;
    b.newLayout = to;
    b.image = image;
    b.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, base_mip, mips, 0, layers};
    vk::DependencyInfo dependency{};
    dependency.setImageMemoryBarriers(b);
    compat::pipelineBarrier(cmd, dependency);
}

// Imagen RGBA8 (cualquier tamano) a kLayerSize x kLayerSize (bilineal).
std::vector<std::uint8_t> resizeSquare(const asset::ImageRgba8& image) {
    std::vector<std::uint8_t> out(static_cast<std::size_t>(kLayerSize) * kLayerSize * 4);
    for (std::uint32_t y = 0; y < kLayerSize; ++y) {
        const float fy = (static_cast<float>(y) + 0.5f) / kLayerSize * image.height - 0.5f;
        const auto y0 = static_cast<std::uint32_t>(std::clamp(std::floor(fy), 0.0f, static_cast<float>(image.height - 1)));
        const std::uint32_t y1 = std::min(y0 + 1, image.height - 1);
        const float ty = std::clamp(fy - static_cast<float>(y0), 0.0f, 1.0f);
        for (std::uint32_t x = 0; x < kLayerSize; ++x) {
            const float fx = (static_cast<float>(x) + 0.5f) / kLayerSize * image.width - 0.5f;
            const auto x0 = static_cast<std::uint32_t>(std::clamp(std::floor(fx), 0.0f, static_cast<float>(image.width - 1)));
            const std::uint32_t x1 = std::min(x0 + 1, image.width - 1);
            const float tx = std::clamp(fx - static_cast<float>(x0), 0.0f, 1.0f);
            for (int c = 0; c < 4; ++c) {
                const auto at = [&](std::uint32_t px, std::uint32_t py) {
                    return static_cast<float>(image.pixels[(static_cast<std::size_t>(py) * image.width + px) * 4 + c]);
                };
                const float top = at(x0, y0) + (at(x1, y0) - at(x0, y0)) * tx;
                const float bottom = at(x0, y1) + (at(x1, y1) - at(x0, y1)) * tx;
                out[(static_cast<std::size_t>(y) * kLayerSize + x) * 4 + c] =
                    static_cast<std::uint8_t>(std::clamp(top + (bottom - top) * ty + 0.5f, 0.0f, 255.0f));
            }
        }
    }
    return out;
}

std::vector<std::uint8_t> solidLayer(std::uint8_t r, std::uint8_t g, std::uint8_t b, std::uint8_t a) {
    std::vector<std::uint8_t> out(static_cast<std::size_t>(kLayerSize) * kLayerSize * 4);
    for (std::size_t i = 0; i < out.size(); i += 4) {
        out[i] = r;
        out[i + 1] = g;
        out[i + 2] = b;
        out[i + 3] = a;
    }
    return out;
}

// Frames que se guarda un juego de capas que ya no usa ningun terreno (~10 s
// a 60 FPS): las teselas que vuelven a entrar lo encuentran cargado.
constexpr std::uint32_t kLayerKeepFrames = 600;

// Lo que leen las imagenes del terreno: vertices, fragmentos y el compute de
// la hierba.
// Las fotos de las capas las leen el terreno y los rayos (RayTracing::setGround).
constexpr vk::PipelineStageFlags2 kLayerReadStages = vk::PipelineStageFlagBits2::eAllCommands;
constexpr vk::PipelineStageFlags2 kTerrainReadStages = vk::PipelineStageFlagBits2::eVertexShader |
                                                       vk::PipelineStageFlagBits2::eFragmentShader |
                                                       vk::PipelineStageFlagBits2::eComputeShader;

std::string layerKey(const std::array<std::filesystem::path, kMaxTerrainLayers>& albedo,
                     const std::array<std::filesystem::path, kMaxTerrainLayers>& normal,
                     const std::array<std::filesystem::path, kMaxTerrainLayers>& height) {
    std::string key;
    for (std::uint32_t i = 0; i < kMaxTerrainLayers; ++i) {
        key += albedo[i].string() + "|" + normal[i].string() + "|";
        // La altura cambia el alfa del color: otro juego (sin alturas, la clave de siempre).
        if (!height[i].empty()) key += "h:" + height[i].string() + "|";
    }
    return key;
}

// Copia propia (escribible) de unos datos de la CPU compartidos: si nadie mas
// los tiene y son nuestros, los mismos; si no, una copia (o de `size`
// valores `fill` si no habia).
template <typename T>
std::vector<T>& writableCopy(std::shared_ptr<const std::vector<T>>& data, bool& owned, std::size_t size, T fill) {
    if (!data || !owned || data.use_count() != 1 || data->size() != size) {
        auto copy = data && data->size() == size ? std::make_shared<std::vector<T>>(*data)
                                                 : std::make_shared<std::vector<T>>(size, fill);
        data = copy;
        owned = true;
        return *copy;
    }
    // Creado aqui como no-const (owned) y sin nadie mas: se puede escribir.
    return const_cast<std::vector<T>&>(*data);
}

// El azar de terrain.frag (hash12) en la CPU.
float groundHash(float x, float y) {
    const auto fraction = [](float v) { return v - std::floor(v); };
    float a = fraction(x * 0.1031f);
    float b = fraction(y * 0.1031f);
    float c = a;
    const float d = a * (b + 33.33f) + b * (c + 33.33f) + c * (a + 33.33f);
    a += d;
    b += d;
    c += d;
    return fraction((a + b) * c);
}

// terrainNoise de terrain_layers.glsl: -1..1, una celda por unidad.
float groundNoise(float x, float y) {
    const float ix = std::floor(x);
    const float iy = std::floor(y);
    const float fx = x - ix;
    const float fy = y - iy;
    const float ux = fx * fx * fx * (fx * (fx * 6.0f - 15.0f) + 10.0f);
    const float uy = fy * fy * fy * (fy * (fy * 6.0f - 15.0f) + 10.0f);
    const float low = groundHash(ix, iy) * (1.0f - ux) + groundHash(ix + 1.0f, iy) * ux;
    const float high = groundHash(ix, iy + 1.0f) * (1.0f - ux) + groundHash(ix + 1.0f, iy + 1.0f) * ux;
    return (low * (1.0f - uy) + high * uy) * 2.0f - 1.0f;
}

}  // namespace

core::Vec3 terrainMacro(float x, float z) {
    // (La misma cuenta que terrainMacro en terrain_layers.glsl.)
    const float qx = 0.8f * x - 0.6f * z;
    const float qz = 0.6f * x + 0.8f * z;
    const float a = groundNoise(x / 7.0f + 11.7f, z / 7.0f + 11.7f);
    const float b = groundNoise(qx / 19.0f + 3.1f, qz / 19.0f + 3.1f);
    const float c = groundNoise(x / 47.0f + 71.3f, z / 47.0f + 71.3f);
    const float d = groundNoise(qx / 121.0f + 19.9f, qz / 121.0f + 19.9f);
    const float e = groundNoise(x / 300.0f + 5.5f, z / 300.0f + 5.5f);
    return core::Vec3{a * 0.2f + b * 0.3f + c * 0.35f + d * 0.35f + e * 0.2f, b * 0.35f - c * 0.45f + d * 0.3f + e * 0.5f,
                      c * 0.4f - b * 0.3f - d * 0.5f + e * 0.5f};
}

core::Vec3 terrainMacroColor(const core::Vec3& color, const core::Vec3& macro, float strength) {
    const float luma = color.x * 0.3f + color.y * 0.59f + color.z * 0.11f;
    const float vivid = 1.0f - macro.z * 0.25f * strength;
    const float light = 1.0f + macro.x * 0.2f * strength;
    return core::Vec3{(luma + (color.x - luma) * vivid) * light * (1.0f + 0.07f * macro.y * strength),
                      (luma + (color.y - luma) * vivid) * light,
                      (luma + (color.z - luma) * vivid) * light * (1.0f - 0.09f * macro.y * strength)};
}

// Un terreno preparado en un hilo de trabajo: sus imagenes (copiandose en la
// GPU hasta que `ticket` termine) y sus parametros por frame.
struct PreparedTerrain {
    std::uint32_t resolution = 0;
    std::uint32_t splat_resolution = 0;
    VulkanImage heights;
    VulkanImage splat0;
    VulkanImage splat1;
    VulkanImage holes;  // solo si el snapshot tiene agujeros
    TerrainHoleMap hole_map;
    std::vector<VulkanBuffer> params;
    TerrainRelief relief;
    TerrainPixels pixels;  // la copia de la CPU para los rayos (compartida, sin copiar)
    std::shared_ptr<GpuTicket> ticket;
    bool adopted = false;
};

struct TerrainPass::LayerSet {
    ArrayTexture albedo;
    ArrayTexture normal;
    std::array<std::filesystem::path, kMaxTerrainLayers> albedo_paths{};  // las que se leyeron
    std::array<std::filesystem::path, kMaxTerrainLayers> normal_paths{};
    std::array<core::Vec3, kMaxTerrainLayers> average{};  // media de cada textura (sRGB)
    // Alturas que se leyeron (van en el alfa del color de su capa).
    std::array<std::filesystem::path, kMaxTerrainLayers> height_paths{};
    // Del suelo sin repeticion (GroundBuild), por lamina: lo que mide
    // terrain_layers.glsl de cada foto y si trae relieve y superficie. Las
    // laminas 0..7 son las capas; despues, las segundas versiones.
    std::array<asset::GroundTextureInfo, kMaxTerrainSlices> ground{};
    std::array<bool, kMaxTerrainSlices> ground_normal{};
    std::array<bool, kMaxTerrainSlices> ground_surface{};
    std::array<int, kMaxTerrainLayers> second{-1, -1, -1, -1, -1, -1, -1, -1};
    std::uint32_t color_side = kLayerSize;
    std::uint32_t detail_side = kLayerSize;
};

// -----------------------------------------------------------------------------
// Creacion
// -----------------------------------------------------------------------------

void TerrainPass::create(const VulkanDevice& device, const vk::raii::DescriptorSetLayout& frame_layout,
                         std::array<vk::Format, GBuffer::kColorAttachmentCount> gbuffer_formats, vk::Format depth_format,
                         vk::Format shadow_format, std::uint32_t frames_in_flight) {
    destroy();
    device_ = &device;
    frames_ = frames_in_flight;

    // Set 1: alturas y parametros (vertice y fragmento), pesos y capas.
    // (La hierba lee alturas, parametros y pesos en su compute.) 6: la
    // mascara de agujeros (sin agujeros, las alturas: nunca se lee).
    const auto stage_all =
        vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment | vk::ShaderStageFlagBits::eCompute;
    const auto stage_splat = vk::ShaderStageFlagBits::eFragment | vk::ShaderStageFlagBits::eCompute;
    const std::array<vk::DescriptorSetLayoutBinding, 7> bindings = {{
        {0, vk::DescriptorType::eCombinedImageSampler, 1, stage_all},
        {1, vk::DescriptorType::eUniformBuffer, 1, stage_all},
        {2, vk::DescriptorType::eCombinedImageSampler, 1, stage_splat},
        {3, vk::DescriptorType::eCombinedImageSampler, 1, stage_splat},
        {4, vk::DescriptorType::eCombinedImageSampler, 1, vk::ShaderStageFlagBits::eFragment},
        {5, vk::DescriptorType::eCombinedImageSampler, 1, vk::ShaderStageFlagBits::eFragment},
        {6, vk::DescriptorType::eCombinedImageSampler, 1, stage_splat},
    }};
    vk::DescriptorSetLayoutCreateInfo set_info{};
    set_info.setBindings(bindings);
    set_layout_ = vk::raii::DescriptorSetLayout(device.handle(), set_info);

    const std::array<vk::DescriptorSetLayout, 2> set_layouts = {*frame_layout, *set_layout_};
    vk::PushConstantRange push{};
    push.stageFlags = vk::ShaderStageFlagBits::eVertex;
    push.size = sizeof(GpuTerrainPush);
    vk::PipelineLayoutCreateInfo layout_info{};
    layout_info.setSetLayouts(set_layouts);
    layout_info.setPushConstantRanges(push);
    layout_ = vk::raii::PipelineLayout(device.handle(), layout_info);

    // Los sets de los terrenos salen de pools que crecen bajo demanda (ver
    // allocateSets): el primero se crea ya.
    pools_.clear();
    pool_warned_ = false;
    addPool();

    vk::SamplerCreateInfo clamp{};
    clamp.magFilter = vk::Filter::eLinear;
    clamp.minFilter = vk::Filter::eLinear;
    clamp.mipmapMode = vk::SamplerMipmapMode::eNearest;
    clamp.addressModeU = clamp.addressModeV = clamp.addressModeW = vk::SamplerAddressMode::eClampToEdge;
    clamp_sampler_ = vk::raii::Sampler(device.handle(), clamp);

    createRepeatSampler();

    createPipelines(device, gbuffer_formats, depth_format, shadow_format);
    createGrassPipelines(device, frame_layout, gbuffer_formats, depth_format);
    createPatchMesh(device);
    staging_.resize(frames_in_flight);
}

// Capas (color y normal): repetidas, trilineal y con el filtrado de la
// configuracion grafica (anisotropico y sesgo de los mips).
void TerrainPass::createRepeatSampler() {
    vk::SamplerCreateInfo repeat{};
    repeat.magFilter = vk::Filter::eLinear;
    repeat.minFilter = vk::Filter::eLinear;
    repeat.mipmapMode = vk::SamplerMipmapMode::eLinear;
    repeat.addressModeU = repeat.addressModeV = repeat.addressModeW = vk::SamplerAddressMode::eRepeat;
    repeat.maxLod = VK_LOD_CLAMP_NONE;
    applyTextureFiltering(repeat, device_->physicalDevice(), filtering_);
    repeat_sampler_ = vk::raii::Sampler(device_->handle(), repeat);
}

void TerrainPass::setTextureFiltering(const TextureFiltering& filtering) {
    if (filtering == filtering_) return;
    filtering_ = filtering;
    if (device_ == nullptr || !*repeat_sampler_) return;
    createRepeatSampler();
    // Los sets que apuntaban al de antes (los retirados ya no se dibujan).
    for (auto& [id, terrain] : terrains_) {
        if (terrain && terrain->layer_set && !terrain->sets.empty()) writeDescriptors(*terrain);
    }
}

// Hilos que comprimen las capas a BC7 para la cache del usuario (ver
// buildLayerSet). Se guardan para pararlos y esperarlos en destroy() (y, por
// si acaso, al destruirse), en vez de dejarlos sueltos con detach().
struct TerrainPass::LayerBc7Jobs {
    std::shared_ptr<std::atomic<bool>> stop = std::make_shared<std::atomic<bool>>(false);
    std::mutex mutex;
    std::vector<std::thread> threads;  // (con mutex)

    void add(std::thread thread) {
        const std::lock_guard<std::mutex> lock(mutex);
        threads.push_back(std::move(thread));
    }
    void stopAndJoin() {
        stop->store(true);
        std::vector<std::thread> joining;
        {
            const std::lock_guard<std::mutex> lock(mutex);
            joining.swap(threads);
        }
        for (std::thread& thread : joining) {
            if (thread.joinable()) thread.join();
        }
    }
    ~LayerBc7Jobs() { stopAndJoin(); }
};

void TerrainPass::destroy() {
    // Las compresiones a BC7 de las capas (solo escriben la cache) paran ya;
    // se esperan despues de drainTasks (una tarea aun podria lanzar otra, que
    // ve `stop` y sale enseguida).
    if (layer_bc7_) layer_bc7_->stop->store(true);
    // Las capas que se estaban leyendo en otro hilo crean recursos con el
    // dispositivo: que terminen antes de soltar nada.
    if (device_ != nullptr) device_->drainTasks();
    if (layer_bc7_) {
        layer_bc7_->stopAndJoin();
        layer_bc7_.reset();
    }
    pending_layers_.clear();
    upgrades_.clear();
    terrains_.clear();
    retired_.clear();
    layer_sets_.clear();
    grass_.reset();
    plant_shadow_.reset();
    plant_shadow_params_ = {};
    grass_interactors_.clear();
    grass_water_.clear();
    uploads_.clear();
    for (VulkanBuffer& buffer : staging_) buffer.destroy();
    staging_.clear();
    patch_vertices_.destroy();
    patch_indices_.destroy();
    shadow_pipeline_ = nullptr;
    gbuffer_pipeline_ = nullptr;
    gbuffer_wire_pipeline_ = nullptr;
    variants_.clear();
    shadow_holes_pipeline_ = nullptr;
    variants_tried_ = 0;
    for (vk::raii::Pipeline& pipeline : psx_pipelines_) pipeline = nullptr;
    psx_tried_ = {};
    psx_ = false;
    repeat_sampler_ = nullptr;
    clamp_sampler_ = nullptr;
    pools_.clear();
    layout_ = nullptr;
    set_layout_ = nullptr;
    device_ = nullptr;
}

void TerrainPass::createPipelines(const VulkanDevice& device, std::array<vk::Format, GBuffer::kColorAttachmentCount> gbuffer_formats,
                                  vk::Format depth_format, vk::Format shadow_format) {
    // Los formatos se guardan: las variantes se crean despues, al pedirlas.
    gbuffer_formats_ = gbuffer_formats;
    depth_format_ = depth_format;
    shadow_format_ = shadow_format;
    PipelineBatch::into(gbuffer_pipeline_, [&] { return createTerrainPipeline(false, false, false, false); });
    if (device.fillModeNonSolidSupported()) {
        PipelineBatch::into(gbuffer_wire_pipeline_, [&] {
            return createTerrainPipeline(false, true, false, false);
        });
    }
    PipelineBatch::into(shadow_pipeline_, [&] { return createTerrainPipeline(true, false, false, false); });
    variants_.clear();
    for (std::size_t i = 0; i < kVariants; ++i) variants_.emplace_back(nullptr);
    shadow_holes_pipeline_ = nullptr;
    variants_tried_ = 0;
}

vk::raii::Pipeline TerrainPass::createTerrainPipeline(bool shadow, bool wire, bool holes, bool features,
                                                      bool no_repeat) const {
    const VulkanDevice& device = *device_;
    const vk::raii::ShaderModule vertex = shaders::loadModule(device, "terrain.vert.spv");
    // La sombra de siempre va sin fragment shader (solo profundidad).
    vk::raii::ShaderModule fragment{nullptr};
    if (!shadow) {
        fragment = shaders::loadModule(device, "terrain.frag.spv");
    } else if (holes) {
        fragment = shaders::loadModule(device, "terrain_shadow.frag.spv");
    }

    const vk::VertexInputBindingDescription binding{0, sizeof(float) * 3, vk::VertexInputRate::eVertex};
    const vk::VertexInputAttributeDescription attribute{0, 0, vk::Format::eR32G32B32Sfloat, 0};
    vk::PipelineVertexInputStateCreateInfo vertex_input{};
    vertex_input.setVertexBindingDescriptions(binding);
    vertex_input.setVertexAttributeDescriptions(attribute);
    vk::PipelineInputAssemblyStateCreateInfo input_assembly{};
    input_assembly.topology = vk::PrimitiveTopology::eTriangleList;
    vk::PipelineViewportStateCreateInfo viewport{};
    viewport.viewportCount = 1;
    viewport.scissorCount = 1;
    vk::PipelineMultisampleStateCreateInfo multisample{};
    multisample.rasterizationSamples = vk::SampleCountFlagBits::e1;
    const std::array<vk::DynamicState, 2> dynamic_states = {vk::DynamicState::eViewport, vk::DynamicState::eScissor};
    vk::PipelineDynamicStateCreateInfo dynamic{};
    dynamic.setDynamicStates(dynamic_states);

    // terrain.frag: constant_id 20 = kTerrainHoles, 21 = kTerrainLayersPlus,
    // 22 = kTerrainNoRepeat (la de siempre, sin especializar: todas en false).
    const std::array<VkBool32, 3> spec_values = {holes ? VK_TRUE : VK_FALSE, features ? VK_TRUE : VK_FALSE,
                                                 no_repeat ? VK_TRUE : VK_FALSE};
    const std::array<vk::SpecializationMapEntry, 3> spec_entries = {
        vk::SpecializationMapEntry{20, 0, sizeof(VkBool32)},
        vk::SpecializationMapEntry{21, sizeof(VkBool32), sizeof(VkBool32)},
        vk::SpecializationMapEntry{22, 2 * sizeof(VkBool32), sizeof(VkBool32)}};
    vk::SpecializationInfo spec{};
    spec.setMapEntries(spec_entries);
    spec.dataSize = sizeof(spec_values);
    spec.pData = spec_values.data();
    std::vector<vk::PipelineShaderStageCreateInfo> stages = {{{}, vk::ShaderStageFlagBits::eVertex, *vertex, "main"}};
    if (*fragment) {
        stages.push_back({{}, vk::ShaderStageFlagBits::eFragment, *fragment, "main"});
        if (!shadow && (holes || features || no_repeat)) stages.back().pSpecializationInfo = &spec;
    }

    vk::PipelineRasterizationStateCreateInfo raster{};
    raster.polygonMode = wire ? vk::PolygonMode::eLine : vk::PolygonMode::eFill;
    raster.cullMode = vk::CullModeFlagBits::eNone;  // faldones y vistas por debajo
    raster.lineWidth = 1.0f;
    vk::PipelineDepthStencilStateCreateInfo depth{};
    depth.depthTestEnable = VK_TRUE;
    depth.depthWriteEnable = VK_TRUE;
    depth.depthCompareOp = vk::CompareOp::eLessOrEqual;
    std::array<vk::PipelineColorBlendAttachmentState, GBuffer::kColorAttachmentCount> blends{};
    for (auto& b : blends) {
        b.colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                           vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA;
    }
    vk::PipelineColorBlendStateCreateInfo blend{};
    vk::PipelineRenderingCreateInfo rendering{};
    if (!shadow) {
        // --- G-buffer ---
        blend.setAttachments(blends);
        rendering.setColorAttachmentFormats(gbuffer_formats_);
        // Modo compatible: 4 destinos (GBuffer::activeColorAttachments).
        rendering.colorAttachmentCount = GBuffer::activeColorAttachments();
        blend.attachmentCount = GBuffer::activeColorAttachments();
        rendering.depthAttachmentFormat = depth_format_;
    } else {
        // --- Sombras (solo profundidad) ---
        raster.depthClampEnable = device.depthClampSupported() ? VK_TRUE : VK_FALSE;
        raster.depthBiasEnable = VK_TRUE;
        raster.depthBiasConstantFactor = 0.8f;
        raster.depthBiasSlopeFactor = 1.5f;
        rendering.depthAttachmentFormat = shadow_format_;
    }
    vk::GraphicsPipelineCreateInfo info{};
    info.pNext = &rendering;
    info.setStages(stages);
    info.pVertexInputState = &vertex_input;
    info.pInputAssemblyState = &input_assembly;
    info.pViewportState = &viewport;
    info.pRasterizationState = &raster;
    info.pMultisampleState = &multisample;
    info.pDepthStencilState = &depth;
    info.pColorBlendState = &blend;
    info.pDynamicState = &dynamic;
    info.layout = *layout_;
    return compat::makeGraphicsPipeline(device, info);
}

void TerrainPass::ensurePipelines(const Terrain& terrain) {
    const bool holes = holesReady(terrain);
    if (psx_) {
        preparePsx(0);
        if (holes) preparePsx(1);
    }
    const std::uint32_t features = terrain.no_repeat ? 8u : (terrain.features ? 2u : 0u);
    if ((!holes && features == 0) || device_ == nullptr || variants_.size() != kVariants) return;
    const auto make = [&](std::uint32_t bit) {
        if ((bit & 11u) == 0 || (variants_tried_ & (1u << bit)) != 0) return;
        variants_tried_ |= 1u << bit;
        try {
            variants_[bit] = createTerrainPipeline(false, (bit & 4u) != 0, (bit & 1u) != 0, (bit & 2u) != 0, (bit & 8u) != 0);
        } catch (const std::exception& e) {
            // Sin ella se dibuja con la de siempre (sin agujeros ni triplanar).
            std::cerr << "[TerrainPass] No se pudo crear la variante " << bit << " del terreno: " << e.what() << '\n';
        }
    };
    // Con agujeros, las dos: los trozos sin ninguno van con la que no descarta.
    const std::uint32_t wire = wireframe_ && device_->fillModeNonSolidSupported() ? 4u : 0u;
    make(features | wire);
    if (holes) make(features | wire | 1u);
    if (holes && terrain.desc.cast_shadows) {
        if ((variants_tried_ & (1u << kVariants)) == 0) {
            variants_tried_ |= 1u << kVariants;
            try {
                shadow_holes_pipeline_ = createTerrainPipeline(true, false, true, false);
            } catch (const std::exception& e) {
                std::cerr << "[TerrainPass] No se pudo crear la sombra con agujeros: " << e.what() << '\n';
            }
        }
    }
}

vk::Pipeline TerrainPass::gbufferPipelineFor(const Terrain& terrain, bool holes) const {
    const bool wire = wireframe_ && *gbuffer_wire_pipeline_;
    if (psx_ && !wire) {
        if (holes && *psx_pipelines_[1]) return *psx_pipelines_[1];
        if (*psx_pipelines_[0]) return *psx_pipelines_[0];
    }
    const std::uint32_t key = (holes ? 1u : 0u) | (terrain.no_repeat ? 8u : (terrain.features ? 2u : 0u));
    if (key != 0 && variants_.size() == kVariants) {
        const vk::raii::Pipeline& variant = variants_[key | (wire ? 4u : 0u)];
        if (*variant) return *variant;
    }
    return wire ? *gbuffer_wire_pipeline_ : *gbuffer_pipeline_;
}

// (La hierba, en TerrainGrass.cpp.)

// Malla de un trozo: (kPatchCells + 1)^2 vertices (x, z en 0..1, faldon 0)
// y un anillo de faldon (faldon 1) que baja desde el borde.
void TerrainPass::createPatchMesh(const VulkanDevice& device) {
    constexpr std::uint32_t n = kPatchCells + 1;
    std::vector<float> vertices;
    vertices.reserve(n * n * 3 + n * 4 * 3);
    for (std::uint32_t z = 0; z < n; ++z) {
        for (std::uint32_t x = 0; x < n; ++x) {
            vertices.push_back(static_cast<float>(x) / kPatchCells);
            vertices.push_back(static_cast<float>(z) / kPatchCells);
            vertices.push_back(0.0f);
        }
    }
    std::vector<std::uint32_t> indices;
    for (std::uint32_t z = 0; z < kPatchCells; ++z) {
        for (std::uint32_t x = 0; x < kPatchCells; ++x) {
            const std::uint32_t a = z * n + x;
            const std::uint32_t b = a + 1;
            const std::uint32_t c = a + n;
            const std::uint32_t d = c + 1;
            indices.insert(indices.end(), {a, c, b, b, c, d});
        }
    }
    // Faldones: por cada lado, una tira del borde hacia abajo.
    const auto border = [&](std::uint32_t i, int side) {
        switch (side) {
            case 0: return i;                      // z = 0
            case 1: return (n - 1) * n + i;        // z = 1
            case 2: return i * n;                  // x = 0
            default: return i * n + (n - 1);       // x = 1
        }
    };
    for (int side = 0; side < 4; ++side) {
        const auto first = static_cast<std::uint32_t>(vertices.size() / 3);
        for (std::uint32_t i = 0; i < n; ++i) {
            const std::uint32_t top = border(i, side);
            vertices.push_back(vertices[top * 3]);
            vertices.push_back(vertices[top * 3 + 1]);
            vertices.push_back(1.0f);
        }
        for (std::uint32_t i = 0; i + 1 < n; ++i) {
            const std::uint32_t t0 = border(i, side);
            const std::uint32_t t1 = border(i + 1, side);
            const std::uint32_t s0 = first + i;
            const std::uint32_t s1 = first + i + 1;
            indices.insert(indices.end(), {t0, s0, t1, t1, s0, s1});
        }
    }
    patch_vertices_ = VulkanBuffer::createDeviceLocal(device, vertices.data(), vertices.size() * sizeof(float),
                                                      vk::BufferUsageFlagBits::eVertexBuffer);
    patch_indices_ = VulkanBuffer::createDeviceLocal(device, indices.data(), indices.size() * sizeof(std::uint32_t),
                                                     vk::BufferUsageFlagBits::eIndexBuffer);
    patch_index_count_ = static_cast<std::uint32_t>(indices.size());
}

// -----------------------------------------------------------------------------
// Terrenos
// -----------------------------------------------------------------------------

void TerrainPass::addPool() {
    // 64 terrenos (teselas de un TerrainGrid) por pool, con un set por frame en vuelo.
    const std::uint32_t max_sets = 64 * frames_;
    const std::array<vk::DescriptorPoolSize, 2> sizes = {{
        {vk::DescriptorType::eCombinedImageSampler, max_sets * 6},
        {vk::DescriptorType::eUniformBuffer, max_sets},
    }};
    vk::DescriptorPoolCreateInfo pool_info{};
    pool_info.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet;
    pool_info.maxSets = max_sets;
    pool_info.setPoolSizes(sizes);
    pools_.emplace_back(device_->handle(), pool_info);
}

bool TerrainPass::allocateSets(std::vector<vk::raii::DescriptorSet>& sets) {
    std::vector<vk::DescriptorSetLayout> layouts(frames_, *set_layout_);
    vk::DescriptorSetAllocateInfo allocate{};
    allocate.setSetLayouts(layouts);
    // Primero los pools que ya hay (los mas nuevos suelen tener sitio)...
    for (auto it = pools_.rbegin(); it != pools_.rend(); ++it) {
        allocate.descriptorPool = **it;
        try {
            sets = vk::raii::DescriptorSets(device_->handle(), allocate);
            return true;
        } catch (const std::exception&) {
            // lleno o fragmentado: el siguiente
        }
    }
    // ...y si todos estan llenos, uno nuevo.
    try {
        addPool();
        allocate.descriptorPool = *pools_.back();
        sets = vk::raii::DescriptorSets(device_->handle(), allocate);
        return true;
    } catch (const std::exception& e) {
        if (!pool_warned_) {
            std::cerr << "[TerrainPass] no se pudieron reservar descriptores para un terreno ("
                      << terrains_.size() << " vivos, " << retired_.size() << " retirados): " << e.what() << '\n';
            pool_warned_ = true;
        }
        return false;
    }
}

std::uint32_t TerrainPass::createTerrain(std::uint32_t resolution, std::uint32_t splat_resolution) {
    if (device_ == nullptr || resolution < 3 || splat_resolution < 2) return 0;
    auto terrain = std::make_unique<Terrain>();
    // Los descriptores antes que las imagenes: si no hay, no se crea nada (0).
    if (!allocateSets(terrain->sets)) return 0;
    const std::uint32_t id = next_id_++;
    terrain->resolution = resolution;
    terrain->splat_resolution = splat_resolution;
    const auto usage = vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst;
    terrain->heights.create(*device_, vk::Extent2D{resolution, resolution}, kHeightFormat, usage,
                            vk::ImageAspectFlagBits::eColor);
    terrain->splat0.create(*device_, vk::Extent2D{splat_resolution, splat_resolution}, kSplatFormat, usage,
                           vk::ImageAspectFlagBits::eColor);
    terrain->splat1.create(*device_, vk::Extent2D{splat_resolution, splat_resolution}, kSplatFormat, usage,
                           vk::ImageAspectFlagBits::eColor);
    // Contenido valido (plano, capa 0) con un clear en el command buffer del
    // siguiente frame (recordUploads), antes que sus datos: ni submitOneTime
    // (esperaba a la GPU) ni una subida plana que luego se repetia con los
    // datos de verdad. Hasta entonces no se dibuja.
    terrain->needs_clear = true;
    terrain->params.resize(frames_);
    for (VulkanBuffer& buffer : terrain->params) {
        buffer.create(*device_, sizeof(GpuTerrainParams), vk::BufferUsageFlagBits::eUniformBuffer,
                      vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
    }
    terrains_.emplace(id, std::move(terrain));
    // Las capas llegan con el primer setDesc (hasta entonces no se dibuja).
    return id;
}

std::shared_ptr<PreparedTerrain> TerrainPass::prepareTerrainAsync(const TerrainPixels& pixels) const {
    // Solo lee lo fijo desde create() (dispositivo, frames en vuelo, copia de
    // la CPU): se puede llamar desde cualquier hilo.
    const VulkanDevice* device = device_;
    const std::uint32_t res = pixels.resolution;
    const std::uint32_t splat_res = pixels.splat_resolution;
    if (device == nullptr || res < 3 || splat_res < 2) return nullptr;
    const std::size_t height_count = static_cast<std::size_t>(res) * res;
    const std::size_t splat_bytes = static_cast<std::size_t>(splat_res) * splat_res * 4;
    if (!pixels.heights || pixels.heights->size() < height_count || !pixels.splat0 ||
        pixels.splat0->size() < splat_bytes || !pixels.splat1 || pixels.splat1->size() < splat_bytes) {
        return nullptr;
    }
    // Agujeros: la mascara va en la misma copia (si no hay, ni imagen).
    const bool with_holes = pixels.holes && pixels.holes->size() >= height_count;
    try {
        auto prepared = std::make_shared<PreparedTerrain>();
        prepared->resolution = res;
        prepared->splat_resolution = splat_res;
        const auto usage = vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst;
        prepared->heights.create(*device, vk::Extent2D{res, res}, kHeightFormat, usage, vk::ImageAspectFlagBits::eColor);
        prepared->splat0.create(*device, vk::Extent2D{splat_res, splat_res}, kSplatFormat, usage,
                                vk::ImageAspectFlagBits::eColor);
        prepared->splat1.create(*device, vk::Extent2D{splat_res, splat_res}, kSplatFormat, usage,
                                vk::ImageAspectFlagBits::eColor);
        if (with_holes) {
            prepared->holes.create(*device, vk::Extent2D{res, res}, kHoleFormat, usage, vk::ImageAspectFlagBits::eColor);
        }
        prepared->params.resize(frames_);
        for (VulkanBuffer& buffer : prepared->params) {
            buffer.create(*device, sizeof(GpuTerrainParams), vk::BufferUsageFlagBits::eUniformBuffer,
                          vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
        }
        // Staging de usar y tirar (vive hasta que la GPU termine la copia).
        const vk::DeviceSize height_bytes = height_count * sizeof(float);
        const vk::DeviceSize hole_bytes = with_holes ? height_count : 0;
        auto staging = std::make_shared<VulkanBuffer>();
        staging->create(*device, height_bytes + splat_bytes * 2 + hole_bytes, vk::BufferUsageFlagBits::eTransferSrc,
                        vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
        staging->write(pixels.heights->data(), height_bytes, 0);
        staging->write(pixels.splat0->data(), splat_bytes, height_bytes);
        staging->write(pixels.splat1->data(), splat_bytes, height_bytes + splat_bytes);
        if (with_holes) staging->write(pixels.holes->data(), hole_bytes, height_bytes + splat_bytes * 2);

        const vk::Buffer source = *staging->handle();
        std::vector<std::pair<vk::Image, vk::DeviceSize>> targets = {
            {*prepared->heights.handle(), 0},
            {*prepared->splat0.handle(), height_bytes},
            {*prepared->splat1.handle(), height_bytes + splat_bytes},
        };
        if (with_holes) targets.emplace_back(*prepared->holes.handle(), height_bytes + splat_bytes * 2);
        // Lo envia y no espera: el hilo principal lo adopta cuando la fence
        // ya esta (preparedTerrainReady). Si nadie lo adopta, las imagenes
        // viven en el ticket hasta que la GPU termina.
        prepared->ticket = device->submitAsync(
            [&](const vk::raii::CommandBuffer& cmd) {
                for (std::size_t i = 0; i < targets.size(); ++i) {
                    barrier(cmd, targets[i].first, vk::ImageLayout::eUndefined, vk::ImageLayout::eTransferDstOptimal,
                            vk::PipelineStageFlagBits2::eTopOfPipe, vk::AccessFlagBits2::eNone,
                            vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferWrite);
                    const std::uint32_t side = i == 0 || i == 3 ? res : splat_res;  // 3 = agujeros
                    vk::BufferImageCopy region{};
                    region.bufferOffset = targets[i].second;
                    region.imageSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, 0, 0, 1};
                    region.imageExtent = vk::Extent3D{side, side, 1};
                    cmd.copyBufferToImage(source, targets[i].first, vk::ImageLayout::eTransferDstOptimal, region);
                    barrier(cmd, targets[i].first, vk::ImageLayout::eTransferDstOptimal,
                            vk::ImageLayout::eShaderReadOnlyOptimal, vk::PipelineStageFlagBits2::eTransfer,
                            vk::AccessFlagBits2::eTransferWrite, kTerrainReadStages,
                            vk::AccessFlagBits2::eShaderSampledRead);
                }
            },
            {staging, prepared});
        prepared->relief.build(pixels.heights->data(), res);
        if (with_holes) prepared->hole_map.update(pixels.holes->data(), res, 0, 0, res, res);
        if (keep_cpu_copy_) prepared->pixels = pixels;  // para los rayos: los mismos buffers, sin copiar
        prepared->pixels.resolution = res;
        prepared->pixels.splat_resolution = splat_res;
        return prepared;
    } catch (const std::exception& e) {
        std::cerr << "[TerrainPass] No se pudo preparar un terreno de " << res << "x" << res << ": " << e.what() << "\n";
        return nullptr;
    }
}

bool TerrainPass::preparedTerrainReady(const std::shared_ptr<PreparedTerrain>& prepared) {
    return prepared && !prepared->adopted && prepared->ticket && prepared->ticket->done();
}

std::uint32_t TerrainPass::adoptTerrain(const std::shared_ptr<PreparedTerrain>& prepared) {
    if (device_ == nullptr || !preparedTerrainReady(prepared)) return 0;
    PreparedTerrain& p = *prepared;
    if (p.params.size() != frames_) return 0;
    auto terrain = std::make_unique<Terrain>();
    // Sin descriptores ahora: se reintenta (el preparado sigue valido).
    if (!allocateSets(terrain->sets)) return 0;
    const std::uint32_t id = next_id_++;
    terrain->resolution = p.resolution;
    terrain->splat_resolution = p.splat_resolution;
    terrain->heights = std::move(p.heights);
    terrain->splat0 = std::move(p.splat0);
    terrain->splat1 = std::move(p.splat1);
    terrain->params = std::move(p.params);
    terrain->relief = std::move(p.relief);
    if (p.holes.isValid()) {
        // (Los sets se escriben con las capas: la mascara entra entonces.)
        terrain->holes = std::move(p.holes);
        terrain->hole_map = p.hole_map;
        terrain->has_holes = true;
        terrain->holes_revision = 1;
    }
    if (keep_cpu_copy_ && p.pixels.heights && p.pixels.splat0 && p.pixels.splat1) {
        // Los mismos buffers del snapshot (sin copiar): solo se copian si se
        // esculpe mientras alguien mas los tiene.
        terrain->cpu_heights = std::move(p.pixels.heights);
        terrain->cpu_splat0 = std::move(p.pixels.splat0);
        terrain->cpu_splat1 = std::move(p.pixels.splat1);
        terrain->height_revision = 1;
        terrain->look_revision = 1;
    }
    p.pixels = TerrainPixels{};
    p.adopted = true;
    terrains_.emplace(id, std::move(terrain));
    // Las capas llegan con el primer setDesc (hasta entonces no se dibuja).
    return id;
}

void TerrainPass::setUploadBudget(std::size_t bytes_per_frame) {
    // Como poco 256 KB: una fila de cualquier terreno cabe de sobra.
    const std::size_t budget = bytes_per_frame == 0 ? 0 : std::max<std::size_t>(bytes_per_frame, std::size_t{256} << 10);
    if (budget == upload_budget_) return;
    upload_budget_ = budget;
    // Los staging se rehacen a su tamano en el siguiente recordUploads de
    // cada hueco (el de un frame en vuelo no se toca hasta que vuelve a tocarle).
}

std::size_t TerrainPass::pendingUploadBytes() const {
    std::size_t total = 0;
    for (const Upload& u : uploads_) {
        const std::size_t row = static_cast<std::size_t>(u.w) * (u.kind == 0 ? sizeof(float) : u.kind == 1 ? 8 : 1);
        total += row * (u.h - u.done_rows);
    }
    return total;
}

void TerrainPass::destroyTerrain(std::uint32_t id) {
    const auto it = terrains_.find(id);
    if (it == terrains_.end()) return;
    // Algun frame en vuelo puede estar usandolo: se borra unos frames despues.
    retired_.push_back(Retired{std::move(it->second), nullptr, frames_ + 1});
    terrains_.erase(it);
    uploads_.erase(std::remove_if(uploads_.begin(), uploads_.end(), [&](const Upload& u) { return u.id == id; }),
                   uploads_.end());
}

void TerrainPass::setDesc(std::uint32_t id, const TerrainDesc& desc) {
    const auto it = terrains_.find(id);
    if (it == terrains_.end()) return;
    Terrain& t = *it->second;
    // Otras capas en un terreno que ya estaba (RM2-capas). Uno nuevo (una
    // tesela que entra) no cuenta: no estaba en ningun mapa.
    if (t.desc_set && desc.render_layers != t.desc.render_layers) ++layers_revision_;
    t.desc_set = true;
    t.desc = desc;
    if (t.desc.layers.size() > kMaxTerrainLayers) t.desc.layers.resize(kMaxTerrainLayers);
    // Las texturas de las capas solo se recargan si cambian sus rutas.
    bool changed = !t.layer_set;
    for (std::uint32_t i = 0; i < kMaxTerrainLayers; ++i) {
        const std::filesystem::path albedo = i < t.desc.layers.size() ? t.desc.layers[i].albedo : std::filesystem::path{};
        const std::filesystem::path normal = i < t.desc.layers.size() ? t.desc.layers[i].normal : std::filesystem::path{};
        const std::filesystem::path height = i < t.desc.layers.size() ? t.desc.layers[i].height : std::filesystem::path{};
        changed = changed || albedo != t.albedo_paths[i] || normal != t.normal_paths[i] || height != t.height_paths[i];
        if (i < t.desc.layers.size()) {
            const TerrainLayerDesc& layer = t.desc.layers[i];
            changed = changed || layer.surface != t.more_paths[i * 4] || layer.second_albedo != t.more_paths[i * 4 + 1] ||
                      layer.second_normal != t.more_paths[i * 4 + 2] || layer.second_surface != t.more_paths[i * 4 + 3];
        } else {
            changed = changed || !t.more_paths[i * 4].empty() || !t.more_paths[i * 4 + 1].empty();
        }
    }
    // Triplanar o mezcla por altura: la otra variante de la pipeline (si no,
    // la de siempre, sin coste).
    t.features = t.desc.height_blend;
    for (const TerrainLayerDesc& layer : t.desc.layers) t.features = t.features || layer.triplanar;
    // Sin repeticion: solo si hay fotos que poner (solo colores, lo de siempre).
    t.no_repeat = false;
    for (const TerrainLayerDesc& layer : t.desc.layers) t.no_repeat = t.no_repeat || (t.desc.no_repeat && !layer.albedo.empty());
    // Sin parar la GPU: si ya habia capas, el cambio pone sets nuevos y retira
    // los de antes (un frame en vuelo puede estar usandolos).
    if (changed || t.no_repeat != t.layers_no_repeat) requestLayerTextures(t);
    // Lo que cambia el color del terreno para los rayos: capas, tintes y hierba.
    std::uint64_t signature = 1469598103934665603ull ^ t.desc.layers.size();
    const auto mix_float = [&](float f) {
        std::uint32_t bits = 0;
        std::memcpy(&bits, &f, sizeof(bits));
        signature = (signature ^ bits) * 1099511628211ull;
    };
    for (const TerrainLayerDesc& layer : t.desc.layers) {
        for (const float f : {layer.tint.x, layer.tint.y, layer.tint.z}) mix_float(f);
        if (t.no_repeat) {
            mix_float(layer.no_repeat);
            mix_float(layer.second_amount);
        }
    }
    if (t.no_repeat) {
        for (const float f : {t.desc.variation, t.desc.pattern_offset.x, t.desc.pattern_offset.y}) mix_float(f);
    }
    const GrassDesc& grass = t.desc.grass;
    for (const float f : {grass.enabled ? 1.0f : 0.0f, static_cast<float>(grass.layer), static_cast<float>(grass.dry_layer),
                          grass.threshold, grass.base_color.x, grass.base_color.y, grass.base_color.z, grass.tip_color.x,
                          grass.tip_color.y, grass.tip_color.z, grass.dry_color.x, grass.dry_color.y,
                          grass.dry_color.z}) {
        mix_float(f);
    }
    if (signature != t.look_signature) {
        t.look_signature = signature;
        ++t.look_revision;
    }
}

namespace {

// --- Capas del terreno en BC7 (asset::compressBc7Layers, cache del usuario) ---
// 8 capas de 1024 de color y 8 de normales: 90 MB en RGBA8, 22 MB en BC7. Los
// mips de la CPU son la media de 2x2, lo mismo que el blit lineal que hace la
// GPU en el camino RGBA8.
asset::MipLayers boxMipChains(const std::vector<std::vector<std::uint8_t>>& level0) {
    asset::MipLayers chains(level0.size());
    for (std::size_t l = 0; l < level0.size(); ++l) {
        chains[l].push_back(level0[l]);
        std::uint32_t side = kLayerSize;
        while (side > 1) {
            const std::vector<std::uint8_t>& src = chains[l].back();
            const std::uint32_t next = side / 2;
            std::vector<std::uint8_t> dst(static_cast<std::size_t>(next) * next * 4);
            for (std::uint32_t y = 0; y < next; ++y) {
                for (std::uint32_t x = 0; x < next; ++x) {
                    for (std::uint32_t c = 0; c < 4; ++c) {
                        const auto at = [&](std::uint32_t sx, std::uint32_t sy) {
                            return static_cast<std::uint32_t>(src[(static_cast<std::size_t>(sy) * side + sx) * 4 + c]);
                        };
                        const std::uint32_t sum = at(2 * x, 2 * y) + at(2 * x + 1, 2 * y) + at(2 * x, 2 * y + 1) +
                                                  at(2 * x + 1, 2 * y + 1);
                        dst[(static_cast<std::size_t>(y) * next + x) * 4 + c] = static_cast<std::uint8_t>((sum + 2) / 4);
                    }
                }
            }
            chains[l].push_back(std::move(dst));
            side = next;
        }
    }
    return chains;
}

// Compresiones en marcha (una por juego de capas, en todo el proceso: dos
// pases no escriben a la vez el mismo archivo de la cache). Los hilos y la
// orden de parar, en TerrainPass::LayerBc7Jobs.
std::mutex g_layer_bc7_mutex;
std::unordered_set<std::uint64_t> g_layer_bc7_running;

}  // namespace

std::shared_ptr<GpuTicket> TerrainPass::createArrayTexture(const VulkanDevice& device, ArrayTexture& texture,
                                                           const std::vector<std::vector<std::uint8_t>>& layers,
                                                           std::shared_ptr<const void> owner,
                                                           const std::vector<std::vector<std::vector<std::uint8_t>>>* bc7,
                                                           vk::Format compressed_format) {
    const auto count = static_cast<std::uint32_t>(layers.size());
    const std::uint32_t mips = static_cast<std::uint32_t>(std::bit_width(kLayerSize));
    texture = ArrayTexture{};
    texture.format = bc7 != nullptr ? compressed_format : kLayerFormat;
    texture.mips = mips;
    if (bc7 != nullptr) {
        // Ya comprimidas, con sus mips: solo una copia (BC7, o ETC2 en el movil).
        vk::ImageCreateInfo info{};
        info.imageType = vk::ImageType::e2D;
        info.format = compressed_format;
        info.extent = vk::Extent3D{kLayerSize, kLayerSize, 1};
        info.mipLevels = mips;
        info.arrayLayers = count;
        info.samples = vk::SampleCountFlagBits::e1;
        info.tiling = vk::ImageTiling::eOptimal;
        info.usage = vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst;
        info.initialLayout = vk::ImageLayout::eUndefined;
        texture.image = vk::raii::Image(device.handle(), info);
        const vk::MemoryRequirements requirements = texture.image.getMemoryRequirements();
        vk::MemoryAllocateInfo allocate{};
        allocate.allocationSize = requirements.size;
        allocate.memoryTypeIndex =
            device.findMemoryType(requirements.memoryTypeBits, vk::MemoryPropertyFlagBits::eDeviceLocal);
        // Se usa en cada frame: con la memoria de video llena, lo ultimo que puede salir.
        const vk::MemoryPriorityAllocateInfoEXT priority{1.0f};
        if (device.memoryPrioritySupported()) allocate.pNext = &priority;
        texture.memory = vk::raii::DeviceMemory(device.handle(), allocate);
        texture.image.bindMemory(*texture.memory, 0);
        vk::DeviceSize total = 0;
        for (const auto& layer : *bc7) {
            for (const auto& level : layer) total += level.size();
        }
        auto staging = std::make_shared<VulkanBuffer>();
        staging->create(device, total, vk::BufferUsageFlagBits::eTransferSrc,
                        vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
        std::vector<vk::BufferImageCopy> regions;
        vk::DeviceSize offset = 0;
        for (std::uint32_t l = 0; l < count && l < bc7->size(); ++l) {
            std::uint32_t side = kLayerSize;
            for (std::uint32_t m = 0; m < mips && m < (*bc7)[l].size(); ++m) {
                staging->write((*bc7)[l][m].data(), (*bc7)[l][m].size(), offset);
                vk::BufferImageCopy region{};
                region.bufferOffset = offset;
                region.imageSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, m, l, 1};
                region.imageExtent = vk::Extent3D{side, side, 1};
                regions.push_back(region);
                offset += (*bc7)[l][m].size();
                side = std::max(side / 2, 1u);
            }
        }
        const vk::Image image = *texture.image;
        const vk::Buffer source = *staging->handle();
        std::shared_ptr<GpuTicket> ticket = device.submitAsync(
            [&](const vk::raii::CommandBuffer& cmd) {
                barrier(cmd, image, vk::ImageLayout::eUndefined, vk::ImageLayout::eTransferDstOptimal,
                        vk::PipelineStageFlagBits2::eTopOfPipe, vk::AccessFlagBits2::eNone,
                        vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferWrite, 0, mips, count);
                cmd.copyBufferToImage(source, image, vk::ImageLayout::eTransferDstOptimal, regions);
                barrier(cmd, image, vk::ImageLayout::eTransferDstOptimal, vk::ImageLayout::eShaderReadOnlyOptimal,
                        vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferWrite,
                        kLayerReadStages, vk::AccessFlagBits2::eShaderSampledRead, 0, mips, count);
            },
            {staging, std::move(owner)});
        vk::ImageViewCreateInfo view{};
        view.image = image;
        view.viewType = vk::ImageViewType::e2DArray;
        view.format = compressed_format;
        view.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, mips, 0, count};
        texture.view = vk::raii::ImageView(device.handle(), view);
        return ticket;
    }
    vk::ImageCreateInfo info{};
    info.imageType = vk::ImageType::e2D;
    info.format = kLayerFormat;
    info.extent = vk::Extent3D{kLayerSize, kLayerSize, 1};
    info.mipLevels = mips;
    info.arrayLayers = count;
    info.samples = vk::SampleCountFlagBits::e1;
    info.tiling = vk::ImageTiling::eOptimal;
    info.usage = vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst |
                 vk::ImageUsageFlagBits::eTransferSrc;
    info.initialLayout = vk::ImageLayout::eUndefined;
    texture.image = vk::raii::Image(device.handle(), info);
    const vk::MemoryRequirements requirements = texture.image.getMemoryRequirements();
    vk::MemoryAllocateInfo allocate{};
    allocate.allocationSize = requirements.size;
    allocate.memoryTypeIndex = device.findMemoryType(requirements.memoryTypeBits, vk::MemoryPropertyFlagBits::eDeviceLocal);
    // Se usa en cada frame: con la memoria de video llena, lo ultimo que puede salir.
    const vk::MemoryPriorityAllocateInfoEXT priority{1.0f};
    if (device.memoryPrioritySupported()) allocate.pNext = &priority;
    texture.memory = vk::raii::DeviceMemory(device.handle(), allocate);
    texture.image.bindMemory(*texture.memory, 0);

    const vk::DeviceSize layer_bytes = static_cast<vk::DeviceSize>(kLayerSize) * kLayerSize * 4;
    auto staging = std::make_shared<VulkanBuffer>();
    staging->create(device, layer_bytes * count, vk::BufferUsageFlagBits::eTransferSrc,
                    vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
    for (std::uint32_t i = 0; i < count; ++i) staging->write(layers[i].data(), layer_bytes, layer_bytes * i);

    const vk::Image image = *texture.image;
    const vk::Buffer source = *staging->handle();
    // Sin esperar: el staging vive en el ticket hasta que la GPU termina; las
    // capas no se ponen a ningun terreno hasta entonces (pollAsync).
    std::shared_ptr<GpuTicket> ticket = device.submitAsync(
        [&](const vk::raii::CommandBuffer& cmd) {
            barrier(cmd, image, vk::ImageLayout::eUndefined, vk::ImageLayout::eTransferDstOptimal,
                    vk::PipelineStageFlagBits2::eTopOfPipe, vk::AccessFlagBits2::eNone, vk::PipelineStageFlagBits2::eTransfer,
                    vk::AccessFlagBits2::eTransferWrite, 0, mips, count);
            std::vector<vk::BufferImageCopy> regions;
            for (std::uint32_t i = 0; i < count; ++i) {
                vk::BufferImageCopy region{};
                region.bufferOffset = layer_bytes * i;
                region.imageSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, 0, i, 1};
                region.imageExtent = vk::Extent3D{kLayerSize, kLayerSize, 1};
                regions.push_back(region);
            }
            cmd.copyBufferToImage(source, image, vk::ImageLayout::eTransferDstOptimal, regions);
            // Mipmaps: cada nivel desde el anterior (blit lineal), todas las capas.
            std::int32_t size = static_cast<std::int32_t>(kLayerSize);
            for (std::uint32_t level = 1; level < mips; ++level) {
                barrier(cmd, image, vk::ImageLayout::eTransferDstOptimal, vk::ImageLayout::eTransferSrcOptimal,
                        vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferWrite,
                        vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferRead, level - 1, 1, count);
                vk::ImageBlit blit{};
                blit.srcSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, level - 1, 0, count};
                blit.srcOffsets[1] = vk::Offset3D{size, size, 1};
                const std::int32_t next = std::max(size / 2, 1);
                blit.dstSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, level, 0, count};
                blit.dstOffsets[1] = vk::Offset3D{next, next, 1};
                cmd.blitImage(image, vk::ImageLayout::eTransferSrcOptimal, image, vk::ImageLayout::eTransferDstOptimal,
                              blit, vk::Filter::eLinear);
                barrier(cmd, image, vk::ImageLayout::eTransferSrcOptimal, vk::ImageLayout::eShaderReadOnlyOptimal,
                        vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferRead,
                        kLayerReadStages, vk::AccessFlagBits2::eShaderSampledRead, level - 1, 1, count);
                size = next;
            }
            barrier(cmd, image, vk::ImageLayout::eTransferDstOptimal, vk::ImageLayout::eShaderReadOnlyOptimal,
                    vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferWrite,
                    kLayerReadStages, vk::AccessFlagBits2::eShaderSampledRead, mips - 1, 1, count);
        },
        {staging, std::move(owner)});

    vk::ImageViewCreateInfo view{};
    view.image = image;
    view.viewType = vk::ImageViewType::e2DArray;
    view.format = kLayerFormat;
    view.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, mips, 0, count};
    texture.view = vk::raii::ImageView(device.handle(), view);
    return ticket;
}

std::shared_ptr<TerrainPass::LayerSet> TerrainPass::buildLayerSet(const VulkanDevice& device,
                                                                  const LayerPaths& albedo_paths,
                                                                  const LayerPaths& normal_paths,
                                                                  const LayerPaths& height_paths,
                                                                  std::vector<std::shared_ptr<GpuTicket>>& tickets,
                                                                  const std::shared_ptr<LayerBc7Jobs>& bc7_jobs) {
    auto set = std::make_shared<LayerSet>();
    std::vector<std::vector<std::uint8_t>> albedo(kMaxTerrainLayers);
    std::vector<std::vector<std::uint8_t>> normal(kMaxTerrainLayers);
    for (std::uint32_t i = 0; i < kMaxTerrainLayers; ++i) {
        set->albedo_paths[i] = albedo_paths[i];
        set->normal_paths[i] = normal_paths[i];
        asset::ImageRgba8 image;
        if (!set->albedo_paths[i].empty() && asset::loadImageRgba8(set->albedo_paths[i], image, 2048)) {
            albedo[i] = resizeSquare(image);
        } else {
            if (!set->albedo_paths[i].empty()) {
                std::cerr << "[Terreno] No se pudo leer " << set->albedo_paths[i].string() << "\n";
                set->albedo_paths[i].clear();
            }
            albedo[i] = solidLayer(255, 255, 255, 255);
        }
        if (!set->normal_paths[i].empty() && asset::loadImageRgba8(set->normal_paths[i], image, 2048)) {
            normal[i] = resizeSquare(image);
        } else {
            set->normal_paths[i].clear();
            normal[i] = solidLayer(128, 128, 255, 255);
        }
        set->ground_normal[i] = !set->normal_paths[i].empty();
        // Altura (mezcla por altura): su canal R en el alfa del color. Sin
        // ella el alfa sigue siendo el de la textura (height_from_alpha).
        if (!height_paths[i].empty()) {
            if (asset::loadImageRgba8(height_paths[i], image, 2048)) {
                const std::vector<std::uint8_t> height = resizeSquare(image);
                for (std::size_t p = 0; p + 3 < albedo[i].size(); p += 4) albedo[i][p + 3] = height[p];
                set->height_paths[i] = height_paths[i];
            } else {
                std::cerr << "[Terreno] No se pudo leer " << height_paths[i].string() << "\n";
            }
        }
    }
    // BC7 si ya estan en la cache del usuario; si no, RGBA8 (como siempre) y
    // se comprimen en segundo plano para el arranque siguiente.
    asset::Bc7ArrayCache cache;
    bool cached = false;
    std::filesystem::path cache_file;
    std::uint64_t hash = 0;
    std::shared_ptr<asset::MipLayers> albedo_mips;
    std::shared_ptr<asset::MipLayers> normal_mips;
    // Movil (sin BC): ETC2 si el paquete trae texturas de movil (la opcion de
    // la exportacion) y la GPU lo lee. Solo el color: las normales en ETC2
    // (modos de ETC1) pierden demasiado y se quedan en RGBA8.
    bool mobile_astc = false;
    bool mobile_etc2 = false;
    asset::mobileTextureFormats(mobile_astc, mobile_etc2);
    const bool etc2 = !device.textureCompressionBcSupported() && mobile_etc2 && device.textureCompressionEtc2Supported();
    const vk::Format compressed_format = etc2 ? vk::Format::eEtc2R8G8B8A8UnormBlock : vk::Format::eBc7UnormBlock;
    const char* compressed_name = etc2 ? "ETC2" : "BC7";
    if (device.textureCompressionBcSupported() || etc2) {
        albedo_mips = std::make_shared<asset::MipLayers>(boxMipChains(albedo));
        normal_mips = std::make_shared<asset::MipLayers>(boxMipChains(normal));
        hash = asset::hashMipLayers(*normal_mips, asset::hashMipLayers(*albedo_mips, kLayerSize));
        cache_file = asset::userTextureCachePath(etc2 ? "terreno_capas_etc2" : "terreno_capas", hash);
        cached = !cache_file.empty() &&
                 asset::readBc7ArrayCache(cache_file, hash, kLayerSize, {albedo_mips.get(), normal_mips.get()}, cache);
    }
    // `set` vive en los tickets hasta que la GPU termina: si algo falla
    // despues, sus imagenes no se destruyen con la copia en vuelo.
    tickets.push_back(createArrayTexture(device, set->albedo, albedo, set, cached && cache.bc7[0] ? &cache.blocks[0] : nullptr,
                                         compressed_format));
    tickets.push_back(createArrayTexture(device, set->normal, normal, set, cached && cache.bc7[1] ? &cache.blocks[1] : nullptr,
                                         compressed_format));
    if (cached) {
        std::cout << "[Terreno] Capas (cache " << cache_file.filename().string() << "): color "
                  << (cache.bc7[0] ? compressed_name : "RGBA8") << ", normales " << (cache.bc7[1] ? compressed_name : "RGBA8")
                  << "\n";
    } else if (!cache_file.empty() && bc7_jobs != nullptr && !bc7_jobs->stop->load()) {
        bool start = false;
        {
            const std::lock_guard<std::mutex> lock(g_layer_bc7_mutex);
            start = g_layer_bc7_running.insert(hash).second;
        }
        if (start) {
            std::shared_ptr<std::atomic<bool>> stop = bc7_jobs->stop;
            // Guardado en `bc7_jobs` (no detach): TerrainPass::destroy lo para y lo espera.
            bc7_jobs->add(std::thread([albedo_mips, normal_mips, hash, cache_file, stop, etc2, compressed_name] {
                const auto begin = std::chrono::steady_clock::now();
                const unsigned threads = std::max(std::thread::hardware_concurrency() / 4, 1u);
                asset::Bc7ArrayCache result;
                result.bc7.assign(2, 0);
                result.blocks.assign(2, {});
                double psnr[2] = {0.0, 0.0};
                if (etc2) {
                    // Movil: el color en ETC2 si no pierde demasiado
                    // (kMinMobileLayerPsnr); las normales, RGBA8.
                    result.bc7[0] = asset::compressEtc2Layers(*albedo_mips, kLayerSize, result.blocks[0], *stop, threads,
                                                              asset::kMinMobileLayerPsnr, psnr[0]) ? 1 : 0;
                } else {
                    result.bc7[0] = asset::compressBc7Layers(*albedo_mips, kLayerSize, result.blocks[0], *stop, threads,
                                                             /*premultiplied=*/false, psnr[0]) ? 1 : 0;
                    result.bc7[1] = !stop->load() && asset::compressBc7Layers(*normal_mips, kLayerSize, result.blocks[1],
                                                                              *stop, threads, false, psnr[1]) ? 1 : 0;
                }
                bool written = false;
                if (!stop->load()) {
                    for (std::size_t a = 0; a < 2; ++a) {
                        if (!result.bc7[a]) result.blocks[a].clear();
                    }
                    written = asset::writeBc7ArrayCache(cache_file, hash, kLayerSize, {albedo_mips.get(), normal_mips.get()},
                                                        result);
                }
                {
                    const std::lock_guard<std::mutex> lock(g_layer_bc7_mutex);
                    g_layer_bc7_running.erase(hash);
                }
                if (!written) return;
                const float seconds = std::chrono::duration<float>(std::chrono::steady_clock::now() - begin).count();
                std::cout << "[Terreno] Capas comprimidas para el proximo arranque en " << seconds << " s: color "
                          << (result.bc7[0] ? compressed_name : "RGBA8") << " (PSNR " << psnr[0] << " dB), normales "
                          << (result.bc7[1] ? compressed_name : "RGBA8") << " (PSNR " << psnr[1] << " dB)\n";
            }));
        }
    }
    // Color medio de cada capa (lo que se ve de lejos, y lo que ven los rayos).
    for (std::uint32_t i = 0; i < kMaxTerrainLayers; ++i) {
        double sum[3] = {0.0, 0.0, 0.0};
        const std::vector<std::uint8_t>& pixels = albedo[i];
        const std::size_t count = pixels.size() / 4;
        for (std::size_t p = 0; p < count; ++p) {
            for (std::size_t c = 0; c < 3; ++c) sum[c] += pixels[p * 4 + c];
        }
        const double scale = count > 0 ? 1.0 / (255.0 * static_cast<double>(count)) : 0.0;
        set->average[i] = core::Vec3{static_cast<float>(sum[0] * scale), static_cast<float>(sum[1] * scale),
                                     static_cast<float>(sum[2] * scale)};
    }
    return set;
}

// -----------------------------------------------------------------------------
// Las fotos del suelo sin repeticion
// -----------------------------------------------------------------------------

// Una lamina por capa y otra por cada segunda version, de hasta 2048 pixeles
// (groundSidesFor; asset::GroundSlice), en BC7. La primera vez se empieza
// con las fotos reducidas a 512 (medio segundo) y, mientras, un hilo comprime las
// buenas y las deja en la cache del usuario; al estar en la GPU se cambian solas.
struct TerrainPass::GroundBuild {
    std::array<asset::GroundSliceFiles, kMaxTerrainSlices> files;
    std::array<int, kMaxTerrainLayers> second{-1, -1, -1, -1, -1, -1, -1, -1};
    std::uint32_t count = kMaxTerrainLayers;
    GroundSides largest{1536, 1024};  // lado maximo, segun la gama

    explicit GroundBuild(const Terrain& terrain, HardwareTier tier) {
        for (std::uint32_t i = 0; i < kMaxTerrainLayers; ++i) {
            files[i] = asset::GroundSliceFiles{terrain.albedo_paths[i], terrain.normal_paths[i], terrain.more_paths[i * 4],
                                               terrain.height_paths[i]};
            if (terrain.more_paths[i * 4 + 1].empty()) continue;
            second[i] = static_cast<int>(count);
            files[count++] = asset::GroundSliceFiles{terrain.more_paths[i * 4 + 1], terrain.more_paths[i * 4 + 2],
                                                     terrain.more_paths[i * 4 + 3], {}};
        }
        largest = groundSidesFor(tier);
    }

    // (Otra que la del camino de siempre: las mismas fotos, a otro tamano.)
    std::string key() const {
        std::string out = "suelo" + std::to_string(largest.color) + "x" + std::to_string(largest.detail) + "|";
        for (std::uint32_t i = 0; i < count; ++i) {
            const asset::GroundSliceFiles& f = files[i];
            out += f.color.string() + "|" + f.normal.string() + "|" + f.surface.string() + "|" + f.height.string() + "|";
        }
        for (const int slice : second) out += std::to_string(slice) + ",";
        return out;
    }

    // La clave de las capas que pidio un terreno (sus rutas y su modo).
    static std::string keyOf(const Terrain& terrain, HardwareTier tier) {
        if (terrain.layers_no_repeat) return GroundBuild(terrain, tier).key();
        return layerKey(terrain.albedo_paths, terrain.normal_paths, terrain.height_paths);
    }

    // El lado de las dos imagenes: el de la foto mas grande, entre 512 y el tope.
    void sides(std::uint32_t& color, std::uint32_t& detail) const {
        asset::GroundSourceSide most;
        for (std::uint32_t i = 0; i < count; ++i) {
            const asset::GroundSourceSide side = asset::groundSourceSide(files[i]);
            most.color = std::max(most.color, side.color);
            most.detail = std::max(most.detail, side.detail);
        }
        color = groundSide(most.color, largest.color);
        detail = groundSide(most.detail, largest.detail);
    }

    static std::shared_ptr<GpuTicket> createArray(const VulkanDevice& device, ArrayTexture& texture, std::uint32_t side,
                                                  const std::vector<const asset::GroundMips*>& layers, bool compressed,
                                                  std::shared_ptr<const void> owner) {
        const auto count = static_cast<std::uint32_t>(layers.size());
        const std::uint32_t mips = asset::groundMipCount(side);
        const vk::Format format = compressed ? vk::Format::eBc7UnormBlock : kLayerFormat;
        texture = ArrayTexture{};
        texture.format = format;
        texture.mips = mips;
        vk::ImageCreateInfo info{};
        info.imageType = vk::ImageType::e2D;
        info.format = format;
        info.extent = vk::Extent3D{side, side, 1};
        info.mipLevels = mips;
        info.arrayLayers = count;
        info.samples = vk::SampleCountFlagBits::e1;
        info.tiling = vk::ImageTiling::eOptimal;
        info.usage = vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst;
        info.initialLayout = vk::ImageLayout::eUndefined;
        texture.image = vk::raii::Image(device.handle(), info);
        const vk::MemoryRequirements requirements = texture.image.getMemoryRequirements();
        vk::MemoryAllocateInfo allocate{};
        allocate.allocationSize = requirements.size;
        allocate.memoryTypeIndex = device.findMemoryType(requirements.memoryTypeBits, vk::MemoryPropertyFlagBits::eDeviceLocal);
        // Se usa en cada frame: con la memoria de video llena, lo ultimo que puede salir.
        const vk::MemoryPriorityAllocateInfoEXT priority{1.0f};
        if (device.memoryPrioritySupported()) allocate.pNext = &priority;
        texture.memory = vk::raii::DeviceMemory(device.handle(), allocate);
        texture.image.bindMemory(*texture.memory, 0);
        auto staging = std::make_shared<VulkanBuffer>();
        staging->create(device, static_cast<vk::DeviceSize>(asset::groundMipBytes(side, compressed)) * count,
                        vk::BufferUsageFlagBits::eTransferSrc,
                        vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
        std::vector<vk::BufferImageCopy> regions;
        vk::DeviceSize offset = 0;
        for (std::uint32_t l = 0; l < count; ++l) {
            std::uint32_t extent = side;
            for (std::uint32_t m = 0; m < mips; ++m) {
                const std::vector<std::uint8_t>& level = (*layers[l])[m];
                staging->write(level.data(), level.size(), offset);
                vk::BufferImageCopy region{};
                region.bufferOffset = offset;
                region.imageSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, m, l, 1};
                region.imageExtent = vk::Extent3D{extent, extent, 1};
                regions.push_back(region);
                offset += level.size();
                extent = std::max(extent / 2, 1u);
            }
        }
        const vk::Image image = *texture.image;
        const vk::Buffer source = *staging->handle();
        std::shared_ptr<GpuTicket> ticket = device.submitAsync(
            [&](const vk::raii::CommandBuffer& cmd) {
                barrier(cmd, image, vk::ImageLayout::eUndefined, vk::ImageLayout::eTransferDstOptimal,
                        vk::PipelineStageFlagBits2::eTopOfPipe, vk::AccessFlagBits2::eNone,
                        vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferWrite, 0, mips, count);
                cmd.copyBufferToImage(source, image, vk::ImageLayout::eTransferDstOptimal, regions);
                barrier(cmd, image, vk::ImageLayout::eTransferDstOptimal, vk::ImageLayout::eShaderReadOnlyOptimal,
                        vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferWrite,
                        kLayerReadStages, vk::AccessFlagBits2::eShaderSampledRead, 0, mips, count);
            },
            {staging, std::move(owner)});
        vk::ImageViewCreateInfo view{};
        view.image = image;
        view.viewType = vk::ImageViewType::e2DArray;
        view.format = format;
        view.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, mips, 0, count};
        texture.view = vk::raii::ImageView(device.handle(), view);
        return ticket;
    }

    // Las laminas (todas del mismo tamano y formato) a la GPU.
    std::shared_ptr<LayerSet> upload(const VulkanDevice& device, const std::vector<asset::GroundSlice>& slices,
                                     std::vector<std::shared_ptr<GpuTicket>>& tickets) const {
        auto set = std::make_shared<LayerSet>();
        std::vector<const asset::GroundMips*> color;
        std::vector<const asset::GroundMips*> detail;
        for (std::uint32_t i = 0; i < slices.size(); ++i) {
            const asset::GroundSlice& slice = slices[i];
            color.push_back(&slice.color);
            detail.push_back(&slice.detail);
            set->ground[i] = slice.info;
            set->ground_normal[i] = slice.has_normal;
            set->ground_surface[i] = slice.has_surface;
            if (i >= kMaxTerrainLayers) continue;
            set->average[i] = core::Vec3{slice.info.mean[0], slice.info.mean[1], slice.info.mean[2]};
            if (slice.has_color) set->albedo_paths[i] = files[i].color;
            if (slice.has_normal) set->normal_paths[i] = files[i].normal;
            set->height_paths[i] = files[i].height;
        }
        set->second = second;
        for (int& slice : set->second) {
            // Una segunda version que no se pudo leer no cuenta.
            if (slice >= 0 && !slices[static_cast<std::size_t>(slice)].has_color) slice = -1;
        }
        set->color_side = slices.front().color_side;
        set->detail_side = slices.front().detail_side;
        const bool compressed = slices.front().compressed;
        tickets.push_back(createArray(device, set->albedo, set->color_side, color, compressed, set));
        tickets.push_back(createArray(device, set->normal, set->detail_side, detail, compressed, set));
        return set;
    }

    // En un hilo de trabajo: deja las laminas en `now` (state 1). Si faltaba
    // alguna en la cache, las buenas llegan despues a `later`.
    void run(const VulkanDevice& device, const std::shared_ptr<PendingLayers>& now, const std::shared_ptr<PendingLayers>& later,
             const std::shared_ptr<LayerBc7Jobs>& jobs) const {
        const auto started = std::chrono::steady_clock::now();
        const auto seconds = [&started] {
            return std::chrono::duration<float>(std::chrono::steady_clock::now() - started).count();
        };
        std::uint32_t color_side = kQuickGroundSize;
        std::uint32_t detail_side = kQuickGroundSize;
        const bool bc7 = device.textureCompressionBcSupported();
        if (bc7) sides(color_side, detail_side);
        std::vector<asset::GroundSlice> slices(count);
        std::vector<std::uint64_t> keys(count, 0);
        std::vector<char> cached(count, 0);
        const unsigned workers = std::clamp(std::thread::hardware_concurrency() / 4, 1u, 4u);
        if (bc7) {
            parallel(workers, [&](std::uint32_t i) {
                keys[i] = asset::groundSliceKey(files[i], color_side, detail_side);
                cached[i] = asset::readGroundCache(asset::groundCacheFile(keys[i]), keys[i], slices[i]) ? 1 : 0;
            });
        }
        const bool ready = bc7 && std::all_of(cached.begin(), cached.end(), [](char c) { return c != 0; });
        if (!ready) {
            slices.assign(count, {});
            parallel(workers, [&](std::uint32_t i) { slices[i] = asset::loadGroundSlice(files[i], kQuickGroundSize, kQuickGroundSize); });
        }
        std::vector<std::shared_ptr<GpuTicket>> tickets;
        now->set = upload(device, slices, tickets);
        now->tickets = std::move(tickets);
        now->state.store(1, std::memory_order_release);
        std::cout << "[Terreno] Suelo sin repeticion: " << count << " fotos en " << seconds() << " s ("
                  << (ready ? "cache, " + std::to_string(color_side) + " px, BC7" : std::string("reducidas a 512; las buenas, al comprimirlas"))
                  << ")\n";
        if (ready || !bc7 || jobs == nullptr || jobs->stop->load()) {
            later->state.store(2, std::memory_order_release);
            return;
        }
        slices.clear();
        jobs->add(std::thread([build = *this, &device, later, keys, color_side, detail_side, workers, stop = jobs->stop] {
            const auto begin = std::chrono::steady_clock::now();
            try {
                std::vector<asset::GroundSlice> good(build.count);
                for (std::uint32_t i = 0; i < build.count; ++i) {
                    if (stop->load()) break;
                    // Otro terreno (u otro motor abierto) pudo dejarla hecha mientras.
                    const std::filesystem::path file = asset::groundCacheFile(keys[i]);
                    if (asset::readGroundCache(file, keys[i], good[i])) continue;
                    good[i] = asset::loadGroundSlice(build.files[i], color_side, detail_side);
                    if (!asset::compressGroundSlice(good[i], workers, *stop)) break;
                    asset::writeGroundCache(file, keys[i], good[i]);
                }
                if (stop->load()) {
                    later->state.store(2, std::memory_order_release);
                    return;
                }
                std::vector<std::shared_ptr<GpuTicket>> uploads;
                later->set = build.upload(device, good, uploads);
                later->tickets = std::move(uploads);
                later->state.store(1, std::memory_order_release);
                std::cout << "[Terreno] Suelo comprimido (BC7, " << color_side << " px) en "
                          << std::chrono::duration<float>(std::chrono::steady_clock::now() - begin).count()
                          << " s: queda en la cache para los proximos arranques\n";
            } catch (const std::exception& e) {
                std::cerr << "[Terreno] No se pudieron comprimir las fotos del suelo: " << e.what() << "\n";
                later->state.store(2, std::memory_order_release);
            }
        }));
    }

    template <typename Work>
    void parallel(unsigned workers, const Work& work) const {
        std::atomic<std::uint32_t> next{0};
        const auto loop = [&] {
            for (std::uint32_t i = next.fetch_add(1); i < count; i = next.fetch_add(1)) work(i);
        };
        std::vector<std::thread> threads;
        for (unsigned t = 1; t < workers; ++t) threads.emplace_back(loop);
        loop();
        for (std::thread& thread : threads) thread.join();
    }
};

void TerrainPass::requestLayerTextures(Terrain& terrain) {
    for (std::uint32_t i = 0; i < kMaxTerrainLayers; ++i) {
        const TerrainLayerDesc* layer = i < terrain.desc.layers.size() ? &terrain.desc.layers[i] : nullptr;
        terrain.albedo_paths[i] = layer != nullptr ? layer->albedo : std::filesystem::path{};
        terrain.normal_paths[i] = layer != nullptr ? layer->normal : std::filesystem::path{};
        terrain.height_paths[i] = layer != nullptr ? layer->height : std::filesystem::path{};
        terrain.more_paths[i * 4 + 0] = layer != nullptr ? layer->surface : std::filesystem::path{};
        terrain.more_paths[i * 4 + 1] = layer != nullptr ? layer->second_albedo : std::filesystem::path{};
        terrain.more_paths[i * 4 + 2] = layer != nullptr ? layer->second_normal : std::filesystem::path{};
        terrain.more_paths[i * 4 + 3] = layer != nullptr ? layer->second_surface : std::filesystem::path{};
    }
    terrain.layers_no_repeat = terrain.no_repeat;
    const std::string key = GroundBuild::keyOf(terrain, grass_tier_);
    // Otro terreno con las mismas texturas (las teselas de una rejilla): se
    // comparten, ni se vuelven a leer ni ocupan VRAM otra vez.
    if (const auto found = layer_sets_.find(key); found != layer_sets_.end()) {
        found->second.unused_frames = 0;
        if (terrain.layer_set == found->second.set || swapLayerSet(terrain, found->second.set)) {
            terrain.pending_layers.clear();
        } else {
            terrain.pending_layers = key;  // sin descriptores ahora: se reintenta en pollAsync
        }
        return;
    }
    if (terrain.pending_layers == key && pending_layers_.contains(key)) return;  // ya se estan leyendo
    terrain.pending_layers = key;
    if (pending_layers_.contains(key)) return;

    if (!layer_bc7_) layer_bc7_ = std::make_shared<LayerBc7Jobs>();
    if (terrain.layers_no_repeat) {
        // Sin repeticion: sus fotos (GroundBuild).
        auto now = std::make_shared<PendingLayers>();
        auto later = std::make_shared<PendingLayers>();
        upgrades_[key] = later;
        const GroundBuild build(terrain, grass_tier_);
        if (!async_layers_) {
            build.run(*device_, now, later, layer_bc7_);
            for (const auto& ticket : now->tickets) ticket->wait();
            layer_sets_[key] = LayerEntry{now->set, 0};
            if (swapLayerSet(terrain, now->set)) terrain.pending_layers.clear();
            return;
        }
        pending_layers_.emplace(key, now);
        device_->runTask([device = device_, build, now, later, jobs = layer_bc7_]() {
            try {
                build.run(*device, now, later, jobs);
            } catch (const std::exception& e) {
                std::cerr << "[Terreno] No se pudieron cargar las capas: " << e.what() << "\n";
                now->state.store(2, std::memory_order_release);
                later->state.store(2, std::memory_order_release);
            }
        });
        return;
    }
    if (!async_layers_) {
        // Como antes: leer y subir ahora mismo (espera a la copia, no a toda la GPU).
        std::vector<std::shared_ptr<GpuTicket>> tickets;
        std::shared_ptr<LayerSet> set =
            buildLayerSet(*device_, terrain.albedo_paths, terrain.normal_paths, terrain.height_paths, tickets, layer_bc7_);
        for (const auto& ticket : tickets) ticket->wait();
        layer_sets_[key] = LayerEntry{set, 0};
        if (swapLayerSet(terrain, set)) terrain.pending_layers.clear();
        return;
    }

    // En segundo plano: leer del disco, reescalar y crear/subir las texturas
    // (submitAsync). Solo ve sus rutas (copiadas) y su PendingLayers.
    auto pending = std::make_shared<PendingLayers>();
    pending_layers_.emplace(key, pending);
    const VulkanDevice* device = device_;
    device_->runTask([device, pending, albedo = terrain.albedo_paths, normal = terrain.normal_paths,
                      height = terrain.height_paths, bc7_jobs = layer_bc7_]() {
        try {
            std::vector<std::shared_ptr<GpuTicket>> tickets;
            std::shared_ptr<LayerSet> set = buildLayerSet(*device, albedo, normal, height, tickets, bc7_jobs);
            pending->set = std::move(set);
            pending->tickets = std::move(tickets);
            pending->state.store(1, std::memory_order_release);
        } catch (const std::exception& e) {
            std::cerr << "[Terreno] No se pudieron cargar las capas: " << e.what() << "\n";
            pending->state.store(2, std::memory_order_release);
        }
    });
}

bool TerrainPass::swapLayerSet(Terrain& terrain, std::shared_ptr<LayerSet> set) {
    if (!set) return false;
    if (terrain.layer_set == set) return true;
    if (terrain.layer_set) {
        // Ya se dibujaba: sus sets pueden estar en un frame en vuelo y no se
        // pueden reescribir. Sets nuevos, y los de antes (con sus capas) se
        // retiran unos frames (antes: waitIdle).
        std::vector<vk::raii::DescriptorSet> fresh;
        if (!allocateSets(fresh)) return false;
        std::swap(terrain.sets, fresh);
        retired_.push_back(Retired{nullptr, terrain.layer_set, frames_ + 1, std::move(fresh)});
    }
    // (Sin capas aun no se dibujo nunca: sus sets no estan en ningun frame.)
    terrain.layer_set = std::move(set);
    ++terrain.look_revision;
    writeDescriptors(terrain);
    return true;
}

bool TerrainPass::rebindSets(Terrain& terrain) {
    // Sin capas aun no se dibujo nunca: los sets se escriben cuando lleguen.
    if (!terrain.layer_set) return true;
    std::vector<vk::raii::DescriptorSet> fresh;
    if (!allocateSets(fresh)) return false;
    std::swap(terrain.sets, fresh);
    retired_.push_back(Retired{nullptr, nullptr, frames_ + 1, std::move(fresh)});
    writeDescriptors(terrain);
    return true;
}

void TerrainPass::pollAsync() {
    // Capas leidas en otro hilo: listas cuando su copia termino en la GPU.
    for (auto it = pending_layers_.begin(); it != pending_layers_.end();) {
        PendingLayers& pending = *it->second;
        const int state = pending.state.load(std::memory_order_acquire);
        if (state == 0) {
            ++it;
            continue;
        }
        if (state == 2) {
            // Fallo (sin memoria...): los que no tenian capas lo vuelven a
            // pedir con su siguiente setDesc; los que si, siguen con las suyas.
            for (auto& [id, terrain] : terrains_) {
                if (terrain->pending_layers == it->first) terrain->pending_layers.clear();
            }
            it = pending_layers_.erase(it);
            continue;
        }
        bool done = true;
        for (const auto& ticket : pending.tickets) done = done && (!ticket || ticket->done());
        if (!done) {
            ++it;
            continue;
        }
        layer_sets_[it->first] = LayerEntry{pending.set, 0};
        it = pending_layers_.erase(it);
    }
    // Las fotos buenas del suelo, ya comprimidas: en lugar de las reducidas.
    for (auto it = upgrades_.begin(); it != upgrades_.end();) {
        PendingLayers& upgrade = *it->second;
        const int state = upgrade.state.load(std::memory_order_acquire);
        const auto entry = layer_sets_.find(it->first);
        // (Sin las reducidas aun en su sitio, a esperar su turno.)
        if (state == 0 || (state == 1 && entry == layer_sets_.end() && pending_layers_.contains(it->first))) {
            ++it;
            continue;
        }
        if (state == 1) {
            bool done = true;
            for (const auto& ticket : upgrade.tickets) done = done && (!ticket || ticket->done());
            if (!done) {
                ++it;
                continue;
            }
            if (entry != layer_sets_.end()) {
                const std::shared_ptr<LayerSet> before = std::exchange(entry->second.set, upgrade.set);
                for (auto& [id, terrain] : terrains_) {
                    if (before && terrain->layer_set == before) terrain->pending_layers = it->first;
                }
            }
        }
        it = upgrades_.erase(it);
    }
    // Terrenos esperando unas capas que ya estan.
    for (auto& [id, terrain] : terrains_) {
        if (terrain->pending_layers.empty()) continue;
        const auto found = layer_sets_.find(terrain->pending_layers);
        if (found == layer_sets_.end()) continue;
        if (swapLayerSet(*terrain, found->second.set)) terrain->pending_layers.clear();
    }
}

void TerrainPass::writeDescriptors(Terrain& terrain) {
    // La mascara de agujeros entra en los sets cuando ya esta a cero (o
    // subida): una recien creada sigue sin layout hasta el clear de
    // recordUploads, y un set que la tuviera (una sonda que se captura antes)
    // apuntaria a una imagen indefinida. Hasta entonces, las alturas.
    const bool with_holes = terrain.holes.isValid() && !terrain.holes_needs_clear;
    for (std::uint32_t frame = 0; frame < terrain.sets.size(); ++frame) {
        const vk::DescriptorImageInfo heights{*clamp_sampler_, *terrain.heights.view(), vk::ImageLayout::eShaderReadOnlyOptimal};
        const vk::DescriptorBufferInfo params{*terrain.params[frame].handle(), 0, sizeof(GpuTerrainParams)};
        const vk::DescriptorImageInfo splat0{*clamp_sampler_, *terrain.splat0.view(), vk::ImageLayout::eShaderReadOnlyOptimal};
        const vk::DescriptorImageInfo splat1{*clamp_sampler_, *terrain.splat1.view(), vk::ImageLayout::eShaderReadOnlyOptimal};
        const vk::DescriptorImageInfo albedo{*repeat_sampler_, *terrain.layer_set->albedo.view, vk::ImageLayout::eShaderReadOnlyOptimal};
        const vk::DescriptorImageInfo normal{*repeat_sampler_, *terrain.layer_set->normal.view, vk::ImageLayout::eShaderReadOnlyOptimal};
        // Sin mascara de agujeros, las alturas (valida y nunca se lee).
        const vk::DescriptorImageInfo holes{*clamp_sampler_,
                                            with_holes ? *terrain.holes.view() : *terrain.heights.view(),
                                            vk::ImageLayout::eShaderReadOnlyOptimal};
        const vk::DescriptorSet set = *terrain.sets[frame];
        const std::array<vk::WriteDescriptorSet, 7> writes = {{
            {set, 0, 0, 1, vk::DescriptorType::eCombinedImageSampler, &heights},
            {set, 1, 0, 1, vk::DescriptorType::eUniformBuffer, nullptr, &params},
            {set, 2, 0, 1, vk::DescriptorType::eCombinedImageSampler, &splat0},
            {set, 3, 0, 1, vk::DescriptorType::eCombinedImageSampler, &splat1},
            {set, 4, 0, 1, vk::DescriptorType::eCombinedImageSampler, &albedo},
            {set, 5, 0, 1, vk::DescriptorType::eCombinedImageSampler, &normal},
            {set, 6, 0, 1, vk::DescriptorType::eCombinedImageSampler, &holes},
        }};
        device_->handle().updateDescriptorSets(writes, nullptr);
    }
    terrain.holes_bound = with_holes;
}

// -----------------------------------------------------------------------------
// Subidas
// -----------------------------------------------------------------------------

void TerrainPass::updateHeights(std::uint32_t id, const float* heights, std::uint32_t x, std::uint32_t y,
                                std::uint32_t w, std::uint32_t h) {
    const auto it = terrains_.find(id);
    if (it == terrains_.end() || heights == nullptr || w == 0 || h == 0) return;
    const std::uint32_t res = it->second->resolution;
    x = std::min(x, res - 1);
    y = std::min(y, res - 1);
    w = std::min(w, res - x);
    h = std::min(h, res - y);
    Upload upload{id, 0, x, y, w, h, {}};
    upload.bytes.resize(static_cast<std::size_t>(w) * h * sizeof(float));
    for (std::uint32_t row = 0; row < h; ++row) {
        std::memcpy(upload.bytes.data() + static_cast<std::size_t>(row) * w * sizeof(float),
                    heights + static_cast<std::size_t>(y + row) * res + x, w * sizeof(float));
    }
    uploads_.push_back(std::move(upload));
    {
        // El relieve de los trozos (`heights` son las alturas completas) y la
        // firma de su sombra.
        Terrain& t = *it->second;
        if (t.relief.valid()) {
            t.relief.update(heights, res, x, y, w, h);
        } else {
            t.relief.build(heights, res);
        }
        ++t.height_revision;
    }
    if (keep_cpu_copy_) {
        Terrain& t = *it->second;
        // Solo la region (la copia entera solo si otro la comparte: el
        // snapshot de la tesela o un hilo haciendo la malla de los rayos).
        std::vector<float>& cpu = writableCopy(t.cpu_heights, t.cpu_heights_owned, static_cast<std::size_t>(res) * res, 0.0f);
        for (std::uint32_t row = 0; row < h; ++row) {
            const std::size_t at = static_cast<std::size_t>(y + row) * res + x;
            std::memcpy(cpu.data() + at, heights + at, w * sizeof(float));
        }
    }
}

void TerrainPass::updateSplat(std::uint32_t id, const std::uint8_t* splat0, const std::uint8_t* splat1,
                              std::uint32_t x, std::uint32_t y, std::uint32_t w, std::uint32_t h) {
    const auto it = terrains_.find(id);
    if (it == terrains_.end() || splat0 == nullptr || splat1 == nullptr || w == 0 || h == 0) return;
    const std::uint32_t res = it->second->splat_resolution;
    x = std::min(x, res - 1);
    y = std::min(y, res - 1);
    w = std::min(w, res - x);
    h = std::min(h, res - y);
    Upload upload{id, 1, x, y, w, h, {}};
    const std::size_t plane = static_cast<std::size_t>(w) * h * 4;
    upload.bytes.resize(plane * 2);
    for (std::uint32_t row = 0; row < h; ++row) {
        const std::size_t source = (static_cast<std::size_t>(y + row) * res + x) * 4;
        std::memcpy(upload.bytes.data() + static_cast<std::size_t>(row) * w * 4, splat0 + source, w * 4);
        std::memcpy(upload.bytes.data() + plane + static_cast<std::size_t>(row) * w * 4, splat1 + source, w * 4);
    }
    uploads_.push_back(std::move(upload));
    if (keep_cpu_copy_) {
        Terrain& t = *it->second;
        const std::size_t splat_size = static_cast<std::size_t>(res) * res * 4;
        // Los dos mapas comparten la bandera: si hay que copiar uno, los dos.
        bool owned0 = t.cpu_splat_owned;
        bool owned1 = t.cpu_splat_owned;
        std::vector<std::uint8_t>& cpu0 = writableCopy(t.cpu_splat0, owned0, splat_size, std::uint8_t{0});
        std::vector<std::uint8_t>& cpu1 = writableCopy(t.cpu_splat1, owned1, splat_size, std::uint8_t{0});
        t.cpu_splat_owned = owned0 && owned1;
        for (std::uint32_t row = 0; row < h; ++row) {
            const std::size_t at = (static_cast<std::size_t>(y + row) * res + x) * 4;
            std::memcpy(cpu0.data() + at, splat0 + at, w * 4);
            std::memcpy(cpu1.data() + at, splat1 + at, w * 4);
        }
        ++t.look_revision;
    }
}

void TerrainPass::updateHoles(std::uint32_t id, const std::uint8_t* holes, std::uint32_t x, std::uint32_t y,
                              std::uint32_t w, std::uint32_t h) {
    const auto it = terrains_.find(id);
    if (it == terrains_.end() || device_ == nullptr) return;
    Terrain& t = *it->second;
    const std::uint32_t res = t.resolution;
    const auto drop_pending = [&] {
        uploads_.erase(std::remove_if(uploads_.begin(), uploads_.end(),
                                      [&](const Upload& u) { return u.id == id && u.kind == 2; }),
                       uploads_.end());
    };
    if (holes == nullptr) {
        // Ya no hay agujeros: la pipeline de siempre (la mascara se queda, sin leerse).
        drop_pending();
        if (t.has_holes) {
            t.has_holes = false;
            ++t.holes_revision;
        }
        return;
    }
    if (w == 0 || h == 0) return;
    if (!t.holes.isValid()) {
        // El primer agujero: la mascara, a cero en el siguiente recordUploads,
        // y alli (ya con layout) sets nuevos que la tengan (los de antes
        // pueden estar en vuelo). Hasta entonces los sets siguen sin ella.
        try {
            t.holes.create(*device_, vk::Extent2D{res, res}, kHoleFormat,
                           vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst,
                           vk::ImageAspectFlagBits::eColor);
        } catch (const std::exception& e) {
            std::cerr << "[TerrainPass] No se pudo crear la mascara de agujeros de un terreno: " << e.what() << '\n';
            return;
        }
        t.holes_needs_clear = true;
        t.has_holes = false;
    }
    if (!t.has_holes) {
        // Antes sin agujeros: la mascara entera (la de la GPU puede ser vieja).
        drop_pending();
        x = 0;
        y = 0;
        w = res;
        h = res;
        t.has_holes = true;
    }
    x = std::min(x, res - 1);
    y = std::min(y, res - 1);
    w = std::min(w, res - x);
    h = std::min(h, res - y);
    Upload upload{id, 2, x, y, w, h, {}};
    upload.bytes.resize(static_cast<std::size_t>(w) * h);
    for (std::uint32_t row = 0; row < h; ++row) {
        std::memcpy(upload.bytes.data() + static_cast<std::size_t>(row) * w, holes + static_cast<std::size_t>(y + row) * res + x,
                    w);
    }
    uploads_.push_back(std::move(upload));
    t.hole_map.update(holes, res, x, y, w, h);
    ++t.holes_revision;
}

std::vector<TerrainPass::RayTracingSource> TerrainPass::rayTracingSources() const {
    std::vector<RayTracingSource> out;
    for (const auto& [id, terrain] : terrains_) {
        const Terrain& t = *terrain;
        const std::size_t heights = static_cast<std::size_t>(t.resolution) * t.resolution;
        const std::size_t splat = static_cast<std::size_t>(t.splat_resolution) * t.splat_resolution * 4;
        if (!t.cpu_heights || !t.cpu_splat0 || !t.cpu_splat1 || t.cpu_heights->size() < heights ||
            t.cpu_splat0->size() < splat || t.cpu_splat1->size() < splat) {
            continue;
        }
        RayTracingSource s;
        s.id = id;
        s.resolution = t.resolution;
        s.splat_resolution = t.splat_resolution;
        s.origin = t.desc.origin;
        s.size = t.desc.size;
        s.max_height = t.desc.max_height;
        s.visible = t.desc.visible;
        s.render_layers = t.desc.render_layers;
        s.heights = t.cpu_heights->data();
        s.splat0 = t.cpu_splat0->data();
        s.splat1 = t.cpu_splat1->data();
        s.heights_data = t.cpu_heights;
        s.splat0_data = t.cpu_splat0;
        s.splat1_data = t.cpu_splat1;
        s.layer_count = static_cast<std::uint32_t>(std::min<std::size_t>(t.desc.layers.size(), kMaxTerrainLayers));
        for (std::uint32_t i = 0; i < kMaxTerrainLayers; ++i) {
            // Sin textura, terrain.frag pinta su tinte con manchas de media ~1.
            const core::Vec3 tint = i < t.desc.layers.size() ? t.desc.layers[i].tint : core::Vec3{1.0f, 1.0f, 1.0f};
            core::Vec3 base = t.layer_set ? t.layer_set->average[i] : core::Vec3{1.0f, 1.0f, 1.0f};
            const int second = t.layer_set && t.no_repeat && i < t.desc.layers.size() ? t.layer_set->second[i] : -1;
            if (second > 0) {
                // (Con su segunda version, la mezcla de las dos.)
                const std::array<float, 4>& mean = t.layer_set->ground[static_cast<std::size_t>(second)].mean;
                const float part = std::clamp(t.desc.layers[i].second_amount, 0.0f, 1.0f);
                base = base * (1.0f - part) + core::Vec3{mean[0], mean[1], mean[2]} * part;
            }
            s.layer_color[i] = core::Vec3{base.x * tint.x, base.y * tint.y, base.z * tint.z};
            s.layer_variation[i] = i < t.desc.layers.size() ? t.desc.variation * t.desc.layers[i].no_repeat : 0.0f;
            if (!t.layer_set || i >= t.desc.layers.size() || t.layer_set->albedo_paths[i].empty()) continue;
            RayTracingSource::Photo& photo = s.layer_photos[i];
            photo.metres = std::max(t.desc.layers[i].tiling, 0.01f);
            photo.mean = t.layer_set->average[i];
            photo.tint = tint;
            photo.relief = t.layer_set->normal_paths[i].empty() ? 0.0f : t.desc.layers[i].normal_strength;
        }
        if (t.layer_set) {
            s.photos = t.layer_set;
            s.photo_color = *t.layer_set->albedo.image;
            s.photo_normal = *t.layer_set->normal.image;
            s.photo_color_format = t.layer_set->albedo.format;
            s.photo_normal_format = t.layer_set->normal.format;
            s.photo_color_mips = t.layer_set->albedo.mips;
            s.photo_normal_mips = t.layer_set->normal.mips;
        }
        s.no_repeat = t.no_repeat;
        s.pattern_offset = t.desc.pattern_offset;
        s.height_revision = t.height_revision;
        s.look_revision = t.look_revision;
        const GrassDesc& grass = t.desc.grass;
        if (grass.enabled && grass.layer >= 0 && static_cast<std::uint32_t>(grass.layer) < kMaxTerrainLayers) {
            s.grass = true;
            s.grass_layer = static_cast<std::uint32_t>(grass.layer);
            s.grass_dry_layer = grass.dry_layer;
            s.grass_threshold = grass.threshold;
            // La brizna es casi toda del color de la punta (grass.vert); la
            // base solo asoma entre ellas.
            s.grass_color = grass.base_color * 0.15f + grass.tip_color * 0.85f;
            s.grass_dry_color = grass.dry_color;
        }
        out.push_back(s);
    }
    return out;
}

bool TerrainPass::recordUploads(const vk::raii::CommandBuffer& cmd, std::uint32_t frame) {
    last_upload_bytes_ = 0;
    bool heights_changed = false;

    // Terrenos nuevos de createTerrain: contenido valido (plano, capa 0) antes
    // que nada. Un clear en la GPU, sin staging ni esperas.
    for (auto& [id, terrain] : terrains_) {
        Terrain& t = *terrain;
        if (!t.needs_clear) continue;
        const auto clear = [&](const VulkanImage& image, const std::array<float, 4>& value) {
            const vk::Image handle = *image.handle();
            barrier(cmd, handle, vk::ImageLayout::eUndefined, vk::ImageLayout::eTransferDstOptimal,
                    vk::PipelineStageFlagBits2::eTopOfPipe, vk::AccessFlagBits2::eNone,
                    vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferWrite);
            cmd.clearColorImage(handle, vk::ImageLayout::eTransferDstOptimal, vk::ClearColorValue{value},
                                vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1});
            barrier(cmd, handle, vk::ImageLayout::eTransferDstOptimal, vk::ImageLayout::eShaderReadOnlyOptimal,
                    vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferWrite, kTerrainReadStages,
                    vk::AccessFlagBits2::eShaderSampledRead);
        };
        clear(t.heights, {0.0f, 0.0f, 0.0f, 0.0f});
        clear(t.splat0, {1.0f, 0.0f, 0.0f, 0.0f});
        clear(t.splat1, {0.0f, 0.0f, 0.0f, 0.0f});
        t.needs_clear = false;
        heights_changed = true;
    }
    // Mascaras de agujeros nuevas (updateHoles): a cero (sin agujeros) antes
    // de que nada las lea; la mascara llega despues con las subidas.
    for (auto& [id, terrain] : terrains_) {
        Terrain& t = *terrain;
        if (!t.holes_needs_clear || !t.holes.isValid()) continue;
        const vk::Image handle = *t.holes.handle();
        barrier(cmd, handle, vk::ImageLayout::eUndefined, vk::ImageLayout::eTransferDstOptimal,
                vk::PipelineStageFlagBits2::eTopOfPipe, vk::AccessFlagBits2::eNone, vk::PipelineStageFlagBits2::eTransfer,
                vk::AccessFlagBits2::eTransferWrite);
        cmd.clearColorImage(handle, vk::ImageLayout::eTransferDstOptimal, vk::ClearColorValue{std::array<float, 4>{}},
                            vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1});
        barrier(cmd, handle, vk::ImageLayout::eTransferDstOptimal, vk::ImageLayout::eShaderReadOnlyOptimal,
                vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferWrite, kTerrainReadStages,
                vk::AccessFlagBits2::eShaderSampledRead);
        t.holes_needs_clear = false;
        // Ya tiene layout: sets nuevos con ella (aun no se ataron en este
        // command buffer; los de antes se retiran). Sin descriptores ahora,
        // prepare() lo reintenta.
        rebindSets(t);
    }
    if (uploads_.empty() || frame >= staging_.size()) return heights_changed;

    // Cada plano empieza alineado a 16 bytes en el staging.
    const auto align = [](vk::DeviceSize bytes) { return (bytes + 15) & ~static_cast<vk::DeviceSize>(15); };
    const auto rowBytes = [](const Upload& u) {  // por plano (agujeros: 1 byte por texel)
        return static_cast<vk::DeviceSize>(u.w) * (u.kind == 2 ? 1 : 4);
    };
    const auto planesOf = [](const Upload& u) { return static_cast<vk::DeviceSize>(u.kind == 1 ? 2 : 1); };

    // Staging de este hueco: con tope, de tamano fijo (el tope) y lo que no
    // quepa sigue el frame siguiente (bandas de filas); sin tope (0), como
    // antes: crece hasta caber todo.
    const bool limited = upload_budget_ > 0;
    vk::DeviceSize wanted = 0;
    if (limited) {
        wanted = align(upload_budget_);
        // Una fila de la primera subida siempre cabe (como poco una por frame).
        const Upload& first = uploads_.front();
        wanted = std::max(wanted, planesOf(first) * align(rowBytes(first)));
    } else {
        for (const Upload& u : uploads_) wanted += planesOf(u) * align(rowBytes(u) * (u.h - u.done_rows));
    }
    VulkanBuffer& staging = staging_[frame];
    // (La fence de este hueco ya se espero: su staging no esta en vuelo.)
    // (Con tope se rehace si no cabe o si sobra mucho: el tope bajo.)
    const bool recreate = !staging.isValid() || staging.size() < wanted || (limited && staging.size() > wanted * 2);
    if (recreate) {
        staging.destroy();
        staging.create(*device_, limited ? wanted : std::max<vk::DeviceSize>(wanted * 2, 1 << 20),
                       vk::BufferUsageFlagBits::eTransferSrc,
                       vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
    }
    const vk::DeviceSize capacity = limited ? wanted : staging.size();

    vk::DeviceSize offset = 0;
    std::size_t finished = 0;  // subidas completas (prefijo de uploads_)
    for (Upload& u : uploads_) {
        const auto it = terrains_.find(u.id);
        if (it == terrains_.end()) {
            ++finished;
            continue;
        }
        Terrain& t = *it->second;
        const vk::DeviceSize row = rowBytes(u);
        const vk::DeviceSize planes = planesOf(u);
        const std::uint32_t remaining = u.h - u.done_rows;
        // Filas que caben en lo que queda del staging de este frame.
        std::uint32_t rows = remaining;
        if (limited) {
            const vk::DeviceSize space = capacity > offset ? capacity - offset : 0;
            rows = static_cast<std::uint32_t>(std::min<vk::DeviceSize>(remaining, space / planes / row));
            while (rows > 0 && planes * align(row * rows) > space) --rows;
            if (rows == 0) {
                if (offset > 0) break;  // el resto, el frame siguiente
                rows = 1;               // como poco una fila por frame (cabe: ver `wanted`)
            }
        }
        const vk::DeviceSize band = row * rows;
        const vk::DeviceSize plane_total = row * u.h;  // pesos: splat0 entero y luego splat1
        for (vk::DeviceSize p = 0; p < planes; ++p) {
            staging.write(u.bytes.data() + p * plane_total + static_cast<vk::DeviceSize>(u.done_rows) * row, band,
                          offset + p * align(band));
        }
        const auto copy = [&](const VulkanImage& image, vk::DeviceSize at) {
            const vk::Image handle = *image.handle();
            barrier(cmd, handle, vk::ImageLayout::eShaderReadOnlyOptimal, vk::ImageLayout::eTransferDstOptimal,
                    kTerrainReadStages, vk::AccessFlagBits2::eShaderSampledRead, vk::PipelineStageFlagBits2::eTransfer,
                    vk::AccessFlagBits2::eTransferWrite);
            vk::BufferImageCopy region{};
            region.bufferOffset = at;
            region.imageSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, 0, 0, 1};
            region.imageOffset = vk::Offset3D{static_cast<std::int32_t>(u.x), static_cast<std::int32_t>(u.y + u.done_rows), 0};
            region.imageExtent = vk::Extent3D{u.w, rows, 1};
            cmd.copyBufferToImage(*staging.handle(), handle, vk::ImageLayout::eTransferDstOptimal, region);
            barrier(cmd, handle, vk::ImageLayout::eTransferDstOptimal, vk::ImageLayout::eShaderReadOnlyOptimal,
                    vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferWrite, kTerrainReadStages,
                    vk::AccessFlagBits2::eShaderSampledRead);
        };
        if (u.kind == 0) {
            copy(t.heights, offset);
            heights_changed = true;
        } else if (u.kind == 2) {
            // Agujeros: cambian tambien las sombras.
            if (t.holes.isValid() && !t.holes_needs_clear) copy(t.holes, offset);
            heights_changed = true;
        } else {
            copy(t.splat0, offset);
            copy(t.splat1, offset + align(band));
        }
        offset += planes * align(band);
        last_upload_bytes_ += static_cast<std::size_t>(planes * band);
        u.done_rows += rows;
        if (u.done_rows < u.h) break;  // tope de este frame
        ++finished;
    }
    uploads_.erase(uploads_.begin(), uploads_.begin() + static_cast<std::ptrdiff_t>(finished));
    return heights_changed;
}

// -----------------------------------------------------------------------------
// Trozos (LOD)
// -----------------------------------------------------------------------------

namespace {

// Recorre el arbol de trozos de un terreno: el LOD lo decide solo la
// distancia a `camera`, y `keep` recorta (una caja por nodo: la de lo que hay
// de verdad en el si se conoce su relieve). Asi el G-buffer y los mapas de las
// luces eligen el MISMO detalle para un mismo sitio aunque recorten con
// volumenes distintos.
template <typename Keep, typename Visit>
void walkChunks(const TerrainDesc& d, std::uint32_t resolution, const TerrainRelief& relief, const core::Vec3& camera,
                Keep&& keep, Visit&& visit) {
    if (!d.visible || resolution < 3) return;
    // El trozo mas pequeno: kPatchCells texeles de alturas por lado.
    const float min_size = std::min(1.0f, static_cast<float>(kPatchCells) / static_cast<float>(resolution - 1));
    struct Node {
        float u, v, size;
    };
    std::vector<Node> stack = {{0.0f, 0.0f, 1.0f}};
    while (!stack.empty()) {
        const Node node = stack.back();
        stack.pop_back();
        const core::Vec3 lo{d.origin.x + node.u * d.size, d.origin.y, d.origin.z + node.v * d.size};
        const core::Vec3 hi{lo.x + node.size * d.size, d.origin.y + d.max_height, lo.z + node.size * d.size};
        core::Aabb box{lo, hi};
        if (relief.valid()) {
            // (Dos celdas por debajo: lo que asoma del faldon por una grieta.)
            const std::array<float, 2> range = relief.range(node.u, node.v, node.size);
            const float crack = node.size * d.size / kPatchCells * 2.0f + 0.5f;
            box.min.y = d.origin.y + range[0] * d.max_height - crack;
            box.max.y = d.origin.y + range[1] * d.max_height + 0.01f;
        }
        if (!keep(box)) continue;
        // Distancia de la camara a la caja del trozo.
        const core::Vec3 closest{std::clamp(camera.x, lo.x, hi.x), std::clamp(camera.y, lo.y, hi.y),
                                 std::clamp(camera.z, lo.z, hi.z)};
        const float distance = core::length(closest - camera);
        const float world_size = node.size * d.size;
        if (node.size > min_size * 1.001f && distance < world_size * std::max(d.lod_distance, 0.5f)) {
            const float half = node.size * 0.5f;
            stack.push_back({node.u, node.v, half});
            stack.push_back({node.u + half, node.v, half});
            stack.push_back({node.u, node.v + half, half});
            stack.push_back({node.u + half, node.v + half, half});
            continue;
        }
        // Faldon: lo bastante para tapar el salto con el vecino de otro LOD.
        const float cell = world_size / kPatchCells;
        visit(node.u, node.v, node.size, cell * 2.0f + d.max_height * 0.02f + 0.5f);
    }
}

}  // namespace

// --- Relieve de los trozos ---

void TerrainRelief::build(const float* heights, std::uint32_t resolution) {
    leaves_ = 0;
    if (heights == nullptr || resolution < 3) return;
    // Los mismos cortes que walkChunks: a la mitad hasta kPatchCells texeles.
    const float min_size = std::min(1.0f, static_cast<float>(kPatchCells) / static_cast<float>(resolution - 1));
    levels_ = 0;
    leaves_ = 1;
    for (float size = 1.0f; size > min_size * 1.001f && levels_ < 12; size *= 0.5f) {
        leaves_ *= 2;
        ++levels_;
    }
    std::size_t count = 0;
    for (std::uint32_t l = 0; l <= levels_; ++l) count += std::size_t{1} << (2 * l);
    nodes_.assign(count, {0.0f, 1.0f});
    for (std::uint32_t y = 0; y < leaves_; ++y) {
        for (std::uint32_t x = 0; x < leaves_; ++x) leaf(heights, resolution, x, y);
    }
    parents(0, 0, leaves_ - 1, leaves_ - 1);
}

void TerrainRelief::update(const float* heights, std::uint32_t resolution, std::uint32_t x, std::uint32_t y,
                           std::uint32_t w, std::uint32_t h) {
    if (!valid() || heights == nullptr || w == 0 || h == 0) return;
    // Un texel de borde es de los dos trozos que lo tocan.
    const auto to_leaf = [&](std::uint32_t texel) {
        return std::min(static_cast<std::uint32_t>(static_cast<std::uint64_t>(texel) * leaves_ / (resolution - 1)),
                        leaves_ - 1);
    };
    const std::uint32_t x0 = to_leaf(x > 0 ? x - 1 : 0), x1 = to_leaf(std::min(x + w, resolution - 1));
    const std::uint32_t y0 = to_leaf(y > 0 ? y - 1 : 0), y1 = to_leaf(std::min(y + h, resolution - 1));
    for (std::uint32_t ly = y0; ly <= y1; ++ly) {
        for (std::uint32_t lx = x0; lx <= x1; ++lx) leaf(heights, resolution, lx, ly);
    }
    parents(x0, y0, x1, y1);
}

void TerrainRelief::leaf(const float* heights, std::uint32_t resolution, std::uint32_t x, std::uint32_t y) {
    const std::uint32_t last = resolution - 1;
    const auto first_texel = [&](std::uint32_t i) {
        return static_cast<std::uint32_t>(static_cast<std::uint64_t>(i) * last / leaves_);
    };
    const auto last_texel = [&](std::uint32_t i) {
        return static_cast<std::uint32_t>((static_cast<std::uint64_t>(i + 1) * last + leaves_ - 1) / leaves_);
    };
    const std::uint32_t x0 = first_texel(x), x1 = std::min(last_texel(x), last);
    const std::uint32_t y0 = first_texel(y), y1 = std::min(last_texel(y), last);
    float low = 1.0e9f, high = -1.0e9f;
    for (std::uint32_t row = y0; row <= y1; ++row) {
        const float* p = heights + static_cast<std::size_t>(row) * resolution;
        for (std::uint32_t i = x0; i <= x1; ++i) {
            low = std::min(low, p[i]);
            high = std::max(high, p[i]);
        }
    }
    std::size_t start = 0;
    for (std::uint32_t l = 0; l < levels_; ++l) start += std::size_t{1} << (2 * l);
    nodes_[start + static_cast<std::size_t>(y) * leaves_ + x] = {low, high};
}

void TerrainRelief::parents(std::uint32_t x0, std::uint32_t y0, std::uint32_t x1, std::uint32_t y1) {
    std::size_t child_start = 0;
    for (std::uint32_t l = 0; l < levels_; ++l) child_start += std::size_t{1} << (2 * l);
    for (std::uint32_t l = levels_; l > 0; --l) {
        const std::uint32_t child_side = 1u << l;
        const std::uint32_t side = child_side / 2;
        const std::size_t start = child_start - (std::size_t{1} << (2 * (l - 1)));
        x0 /= 2;
        y0 /= 2;
        x1 /= 2;
        y1 /= 2;
        for (std::uint32_t y = y0; y <= y1; ++y) {
            for (std::uint32_t x = x0; x <= x1; ++x) {
                std::array<float, 2> sum{1.0e9f, -1.0e9f};
                for (std::uint32_t k = 0; k < 4; ++k) {
                    const std::array<float, 2>& child =
                        nodes_[child_start + static_cast<std::size_t>(y * 2 + (k >> 1)) * child_side + x * 2 + (k & 1u)];
                    sum[0] = std::min(sum[0], child[0]);
                    sum[1] = std::max(sum[1], child[1]);
                }
                nodes_[start + static_cast<std::size_t>(y) * side + x] = sum;
            }
        }
        child_start = start;
    }
}

std::array<float, 2> TerrainRelief::range(float u, float v, float size) const {
    std::uint32_t level = 0;
    std::size_t start = 0;
    for (float s = 1.0f; s > size * 1.5f && level < levels_; s *= 0.5f) {
        start += std::size_t{1} << (2 * level);
        ++level;
    }
    const std::uint32_t side = 1u << level;
    const auto x = std::min(static_cast<std::uint32_t>(std::max(u, 0.0f) * static_cast<float>(side) + 0.5f), side - 1);
    const auto y = std::min(static_cast<std::uint32_t>(std::max(v, 0.0f) * static_cast<float>(side) + 0.5f), side - 1);
    return nodes_[start + static_cast<std::size_t>(y) * side + x];
}

void TerrainHoleMap::update(const std::uint8_t* holes, std::uint32_t resolution, std::uint32_t x, std::uint32_t y,
                            std::uint32_t w, std::uint32_t h) {
    if (holes == nullptr || resolution < 2 || w == 0 || h == 0) return;
    // Un agujero se lleva los triangulos de alrededor (terrain_holes.glsl) y el
    // faldon de al lado: cuenta tambien en los cuadros a dos texeles.
    constexpr std::int64_t kMargin = 2;
    const std::int64_t last = static_cast<std::int64_t>(resolution) - 1;
    const auto cell = [&](std::int64_t texel) {
        return static_cast<std::uint32_t>(std::clamp<std::int64_t>(texel * kSide / last, 0, kSide - 1));
    };
    const std::uint32_t x1 = cell(static_cast<std::int64_t>(x) + w + kMargin);
    const std::uint32_t y1 = cell(static_cast<std::int64_t>(y) + h + kMargin);
    for (std::uint32_t cy = cell(static_cast<std::int64_t>(y) - kMargin); cy <= y1; ++cy) {
        for (std::uint32_t cx = cell(static_cast<std::int64_t>(x) - kMargin); cx <= x1; ++cx) {
            const auto from = [&](std::uint32_t c) { return std::max<std::int64_t>(c * last / kSide - kMargin, 0); };
            const auto to = [&](std::uint32_t c) { return std::min<std::int64_t>((c + 1) * last / kSide + 1 + kMargin, last); };
            bool found = false;
            for (std::int64_t row = from(cy); row <= to(cy) && !found; ++row) {
                const std::uint8_t* p = holes + row * static_cast<std::int64_t>(resolution);
                found = std::any_of(p + from(cx), p + to(cx) + 1, [](std::uint8_t hole) { return hole != 0; });
            }
            cells_[static_cast<std::size_t>(cy) * kSide + cx] = found ? 1 : 0;
        }
    }
}

bool TerrainHoleMap::any(float u, float v, float size) const {
    const auto cell = [](float at) {
        return static_cast<std::uint32_t>(std::clamp(at * static_cast<float>(kSide), 0.0f, static_cast<float>(kSide - 1)));
    };
    const std::uint32_t x0 = cell(u), x1 = cell(u + size);
    for (std::uint32_t y = cell(v); y <= cell(v + size); ++y) {
        for (std::uint32_t x = x0; x <= x1; ++x) {
            if (cells_[static_cast<std::size_t>(y) * kSide + x] != 0) return true;
        }
    }
    return false;
}

void TerrainPass::selectChunks(Terrain& terrain, const core::Vec3& camera, const core::Mat4& view_projection) {
    terrain.chunks.clear();
    // Camara por debajo de la superficie (altura bilineal en su x, z; fuera
    // del terreno, la del borde mas cercano: las teselas vecinas de un
    // TerrainGrid; sin copia en la CPU, por debajo de la base). Los faldones
    // solo tapan las grietas entre LODs vistas desde arriba o de lado.
    {
        const TerrainDesc& d = terrain.desc;
        const float u = std::clamp((camera.x - d.origin.x) / std::max(d.size, 1e-3f), 0.0f, 1.0f);
        const float v = std::clamp((camera.z - d.origin.z) / std::max(d.size, 1e-3f), 0.0f, 1.0f);
        float ground = d.origin.y;
        const std::uint32_t res = terrain.resolution;
        if (res > 1 && terrain.cpu_heights &&
            terrain.cpu_heights->size() >= static_cast<std::size_t>(res) * res) {
            const std::vector<float>& h = *terrain.cpu_heights;
            const float fx = u * static_cast<float>(res - 1);
            const float fz = v * static_cast<float>(res - 1);
            const auto x0 = std::min(static_cast<std::uint32_t>(fx), res - 2);
            const auto z0 = std::min(static_cast<std::uint32_t>(fz), res - 2);
            const float tx = fx - static_cast<float>(x0), tz = fz - static_cast<float>(z0);
            const auto at = [&](std::uint32_t x, std::uint32_t z) { return h[static_cast<std::size_t>(z) * res + x]; };
            const float top = at(x0, z0) + (at(x0 + 1, z0) - at(x0, z0)) * tx;
            const float bottom = at(x0, z0 + 1) + (at(x0 + 1, z0 + 1) - at(x0, z0 + 1)) * tx;
            ground += (top + (bottom - top) * tz) * d.max_height;
        }
        terrain.camera_below = camera.y < ground;
    }
    const core::Frustum frustum(view_projection);
    // De cerca a lejos: lo que tapa un monte no se llega a pintar.
    struct Near {
        float distance;
        Chunk chunk;
    };
    thread_local std::vector<Near> order;
    order.clear();
    walkChunks(
        terrain.desc, terrain.resolution, terrain.relief, camera,
        [&](const core::Aabb& box) { return frustum.intersects(box); },
        [&](float u, float v, float size, float skirt) {
            const TerrainDesc& d = terrain.desc;
            const float x = d.origin.x + u * d.size;
            const float z = d.origin.z + v * d.size;
            const float dx = std::clamp(camera.x, x, x + size * d.size) - camera.x;
            const float dz = std::clamp(camera.z, z, z + size * d.size) - camera.z;
            order.push_back({dx * dx + dz * dz, Chunk{u, v, size, skirt}});
        });
    std::sort(order.begin(), order.end(), [](const Near& a, const Near& b) { return a.distance < b.distance; });
    for (const Near& near_chunk : order) terrain.chunks.push_back(near_chunk.chunk);
}

std::uint64_t TerrainPass::localSignature(const core::Vec3& position, float range) const {
    // FNV-1a de los trozos (con su LOD) que tocan la caja de la luz.
    std::uint64_t hash = 1469598103934665603ull;
    const auto mix = [&hash](std::uint64_t value) {
        hash ^= value;
        hash *= 1099511628211ull;
    };
    const core::Vec3 r{range, range, range};
    const core::Vec3 light_lo = position - r;
    const core::Vec3 light_hi = position + r;
    for (const auto& [id, terrain] : terrains_) {
        if (!terrain->desc.cast_shadows) continue;
        mix(id);
        walkChunks(
            terrain->desc, terrain->resolution, terrain->relief, lod_camera_,
            [&](const core::Aabb& box) {
                // El faldon cuelga por debajo del origen (como mucho el ancho
                // del trozo).
                const float skirt_bottom = box.min.y - (box.max.x - box.min.x);
                return box.min.x <= light_hi.x && box.max.x >= light_lo.x && skirt_bottom <= light_hi.y &&
                       box.max.y >= light_lo.y && box.min.z <= light_hi.z && box.max.z >= light_lo.z;
            },
            [&](float u, float v, float size, float) {
                mix(std::bit_cast<std::uint32_t>(u));
                mix(std::bit_cast<std::uint32_t>(v));
                mix(std::bit_cast<std::uint32_t>(size));
            });
    }
    return hash;
}

void TerrainPass::prepare(std::uint32_t frame, const core::Vec3& camera_position, const core::Mat4& view_projection) {
    lod_camera_ = camera_position;
    // Lo quitado hace frames_ + 1 frames ya no lo usa ningun frame en vuelo.
    for (Retired& r : retired_) --r.frames;
    std::erase_if(retired_, [](const Retired& r) { return r.frames == 0; });
    // Capas que terminaron de leerse/subirse en otro hilo.
    pollAsync();
    // Las capas que ya no usa nadie se guardan un rato (teselas que vuelven).
    std::erase_if(layer_sets_, [](auto& entry) {
        LayerEntry& e = entry.second;
        if (!e.set || e.set.use_count() > 1) {
            e.unused_frames = 0;
            return !e.set;
        }
        return ++e.unused_frames > kLayerKeepFrames;
    });
    for (auto& [id, terrain] : terrains_) {
        terrain->in_view = terrain->layer_set && !terrain->needs_clear;
        if (!terrain->in_view) {
            terrain->chunks.clear();  // sin capas o sin contenido aun: no se dibuja
            continue;
        }
        // Una mascara de agujeros ya a cero que aun no esta en los sets (no
        // habia descriptores en recordUploads): se reintenta.
        if (terrain->holes.isValid() && !terrain->holes_needs_clear && !terrain->holes_bound) rebindSets(*terrain);
        ensurePipelines(*terrain);
        selectChunks(*terrain, camera_position, view_projection);
        writeParams(*terrain, frame);
    }
}

void TerrainPass::writeParams(Terrain& terrain, std::uint32_t frame) {
    if (frame >= terrain.params.size()) return;
    const TerrainDesc& d = terrain.desc;
    GpuTerrainParams params{};
    params.origin_size = core::Vec4{d.origin.x, d.origin.y, d.origin.z, d.size};
    params.info = core::Vec4{d.max_height, static_cast<float>(terrain.resolution),
                             1.0f / static_cast<float>(terrain.resolution),
                             static_cast<float>(std::max<std::size_t>(d.layers.size(), 1))};
    for (std::uint32_t i = 0; i < kMaxTerrainLayers; ++i) {
        const TerrainLayerDesc layer = i < d.layers.size() ? d.layers[i] : TerrainLayerDesc{};
        params.layer_params[i] = core::Vec4{std::max(layer.tiling, 0.01f), layer.roughness, layer.metallic,
                                            layer.normal_strength};
        params.layer_tint[i] = core::Vec4{layer.tint.x, layer.tint.y, layer.tint.z,
                                          terrain.layer_set->albedo_paths[i].empty() ? 0.0f : 1.0f};
        // y = el alfa del color es la altura: su textura de altura, o el alfa
        // de la textura de color si la capa lo pide.
        const bool alpha_height = !terrain.layer_set->height_paths[i].empty() ||
                                  (layer.height_from_alpha && !terrain.layer_set->albedo_paths[i].empty());
        params.layer_extra[i] = core::Vec4{terrain.layer_set->normal_paths[i].empty() ? 0.0f : 1.0f,
                                           alpha_height ? 1.0f : 0.0f, 0.0f, 0.0f};
        params.layer_blend[i] = core::Vec4{layer.triplanar ? 1.0f : 0.0f, std::clamp(layer.triplanar_sharpness, 1.0f, 16.0f),
                                           layer.height_scale, layer.height_offset};
    }
    // Agujeros (solo si los sets tienen la mascara) y mezcla por altura: su
    // transicion (la de terrain::heightBlendWeights).
    params.surface_flags = core::Vec4{
        holesReady(terrain) ? 1.0f : 0.0f,
        d.height_blend ? std::max(1.0f - std::clamp(d.blend_contrast, 0.0f, 1.0f), 0.01f) : 0.0f, grass_to_sun_.x,
        grass_to_sun_.z};
    // El prado: donde crece la hierba, el suelo pinta la que no pintan las
    // briznas (oscuro y con hojarasca debajo de ellas, prado entero lejos).
    const GrassFloor floor = grassFloor(d);
    params.grass_floor = floor.floor;
    params.grass_floor_color = floor.color;
    for (std::size_t i = 0; i < floor.meadow.size(); ++i) params.meadow[i] = floor.meadow[i];
    // (Hacia el sol, tambien sin hierba: la sombra de las piedras del suelo.)
    params.meadow[3] = core::Vec4{grass_to_sun_.x, grass_to_sun_.y, grass_to_sun_.z, floor.meadow[3].w};
    // Sin repeticion.
    for (std::uint32_t i = 0; i < kMaxTerrainLayers; ++i) {
        const TerrainLayerDesc layer = i < d.layers.size() ? d.layers[i] : TerrainLayerDesc{};
        params.layer_ground[i] = core::Vec4{std::clamp(layer.no_repeat, 0.0f, 1.0f),
                                            layer.triplanar ? std::clamp(layer.strata, 0.0f, 1.0f) : 0.0f,
                                            std::clamp(layer.relief, 0.0f, 0.5f), layer.triplanar ? 1.0f : 0.0f};
        const int second = terrain.layer_set->second[i];
        params.layer_second[i] = core::Vec4{static_cast<float>(std::max(second, 0)), layer.height_scale,
                                            second > 0 ? std::clamp(layer.second_amount, 0.0f, 1.0f) : 0.0f, layer.height_offset};
        params.slice_shape[i].w = 1.0f / std::max(layer.tiling, 0.01f);
        if (second > 0) params.slice_shape[second].w = 1.0f / std::max(layer.second_tiling > 0.0f ? layer.second_tiling : layer.tiling, 0.01f);
    }
    for (std::uint32_t i = 0; i < kMaxTerrainSlices; ++i) {
        const LayerSet& set = *terrain.layer_set;
        const asset::GroundTextureInfo& info = set.ground[i];
        params.slice_mean[i] = core::Vec4{info.mean[0], info.mean[1], info.mean[2], info.mean[3]};
        params.slice_shape[i] = core::Vec4{info.far_gain, info.spin, (set.ground_normal[i] ? 1.0f : 0.0f) + (set.ground_surface[i] ? 2.0f : 0.0f),
                                           params.slice_shape[i].w};
    }
    // Completa salvo en las tarjetas flojas; el relieve de cerca, desde las altas.
    const int quality = ground_quality_ >= 0 ? ground_quality_
                                             : (grass_tier_ == HardwareTier::Low ? 0 : (grass_tier_ == HardwareTier::Medium ? 1 : 2));
    params.ground = core::Vec4{d.pattern_offset.x, d.pattern_offset.y, std::clamp(d.variation, 0.0f, 2.0f),
                               static_cast<float>(quality)};
    params.ground_look = core::Vec4{d.close_relief && quality >= 2 ? 1.0f : 0.0f, 0.0f,
                                    static_cast<float>(terrain.layer_set->color_side), 0.0f};
    terrain.params[frame].write(&params, sizeof(params));
}

void TerrainPass::prepareView(std::uint32_t frame, const core::Vec3& camera_position,
                              const core::Mat4& view_projection, bool include) {
    for (auto& [id, terrain] : terrains_) {
        terrain->in_view = include && terrain->layer_set && !terrain->needs_clear;
        if (!terrain->in_view) {
            terrain->chunks.clear();
            continue;
        }
        ensurePipelines(*terrain);
        selectChunks(*terrain, camera_position, view_projection);
        // La sonda dibuja en su propio hueco de frame (kProbeFrameSlot): sus
        // parametros no los escribe ningun prepare().
        writeParams(*terrain, frame);
    }
}

float TerrainPass::earthAbove(const core::Vec3& position) const {
    float above = 0.0f;
    for (const auto& [id, terrain] : terrains_) {
        const TerrainDesc& d = terrain->desc;
        if (!d.visible || !d.cast_shadows || !terrain->relief.valid() || d.size <= 0.0f) continue;
        const float u = (position.x - d.origin.x) / d.size;
        const float v = (position.z - d.origin.z) / d.size;
        if (u < 0.0f || v < 0.0f || u >= 1.0f || v >= 1.0f) continue;
        above = std::max(above, d.origin.y + terrain->relief.rangeAt(u, v)[0] * d.max_height - position.y);
    }
    return above;
}

std::uint64_t TerrainPass::sunShadowSignature(const core::Mat4& light_view_projection,
                                              const scene::SunShadowVolume& sun, float texel,
                                              std::uint32_t layer_mask) const {
    // FNV-1a por terreno; entre terrenos, suma (el orden de terrains_ no cuenta).
    std::uint64_t total = 0x9e3779b97f4a7c15ull;
    const core::Frustum light_frustum(light_view_projection, /*ignore_near=*/true);
    for (const auto& [id, terrain] : terrains_) {
        const TerrainDesc& d = terrain->desc;
        if (!terrain->in_view || !d.cast_shadows || (d.render_layers & layer_mask) == 0u) continue;
        std::uint64_t hash = 1469598103934665603ull;
        const auto mix = [&hash](std::uint64_t value) {
            hash ^= value;
            hash *= 1099511628211ull;
        };
        bool inside = false;
        walkChunks(
            d, terrain->resolution, terrain->relief, lod_camera_,
            [&](const core::Aabb& box) { return light_frustum.intersects(box) && sun.reaches(box); },
            [&](float u, float v, float size, float) {
                inside = true;
                const float side = size * d.size;
                if (side < texel * static_cast<float>(kPatchCells)) return;
                // De camino al sol (fuera de lo que cubre el mapa) basta con
                // que esten: su LOD no se nota en la sombra que dejan.
                const float dx = std::max(std::abs(d.origin.x + u * d.size + side * 0.5f - sun.center.x) - side * 0.5f, 0.0f);
                const float dz = std::max(std::abs(d.origin.z + v * d.size + side * 0.5f - sun.center.z) - side * 0.5f, 0.0f);
                if (dx * dx + dz * dz > sun.radius * sun.radius) return;
                mix(std::bit_cast<std::uint32_t>(u));
                mix(std::bit_cast<std::uint32_t>(v));
                mix(std::bit_cast<std::uint32_t>(size));
            });
        if (!inside) continue;  // no llega a este mapa: que entre, salga o cambie no importa
        mix(id);
        mix(terrain->height_revision);
        // Agujeros: abrir o tapar cambia la sombra.
        if (holesReady(*terrain)) mix(terrain->holes_revision);
        // Donde esta y cuanto mide (mover una tesela tambien mueve su sombra).
        mix(std::bit_cast<std::uint32_t>(d.origin.x));
        mix(std::bit_cast<std::uint32_t>(d.origin.y));
        mix(std::bit_cast<std::uint32_t>(d.origin.z));
        mix(std::bit_cast<std::uint32_t>(d.size));
        mix(std::bit_cast<std::uint32_t>(d.max_height));
        total += hash * 0xff51afd7ed558ccdull + (hash >> 29);
    }
    return total;
}

float TerrainPass::farthestShadowDistance(const core::Vec3& from) const {
    float farthest = 0.0f;
    for (const auto& [id, terrain] : terrains_) {
        const TerrainDesc& d = terrain->desc;
        if (!terrain->in_view || !d.cast_shadows || !d.visible) continue;
        const float dx = std::max(std::abs(d.origin.x - from.x), std::abs(d.origin.x + d.size - from.x));
        const float dz = std::max(std::abs(d.origin.z - from.z), std::abs(d.origin.z + d.size - from.z));
        farthest = std::max(farthest, std::sqrt(dx * dx + dz * dz));
    }
    return farthest;
}

void TerrainPass::recordGBuffer(const vk::raii::CommandBuffer& cmd, std::uint32_t frame,
                                const vk::raii::DescriptorSet& frame_set) const {
    bool bound = false;
    vk::Pipeline bound_pipeline{};  // la variante de cada terreno (agujeros, triplanar...)
    // Tambien los terrenos (las teselas de uno grande), de cerca a lejos.
    std::vector<std::pair<float, const Terrain*>> order;
    for (const auto& [id, terrain] : terrains_) {
        if (terrain->chunks.empty() || frame >= terrain->sets.size() || (terrain->desc.render_layers & view_layers_) == 0u) {
            continue;  // (o sus capas no se ven en esta vista: RM2-capas)
        }
        const TerrainDesc& d = terrain->desc;
        const float dx = std::clamp(lod_camera_.x, d.origin.x, d.origin.x + d.size) - lod_camera_.x;
        const float dz = std::clamp(lod_camera_.z, d.origin.z, d.origin.z + d.size) - lod_camera_.z;
        order.emplace_back(dx * dx + dz * dz, terrain.get());
    }
    std::sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    for (const auto& [distance, terrain] : order) {
        // Solo los trozos con agujeros llevan la que los descarta.
        const vk::Pipeline whole = gbufferPipelineFor(*terrain, false);
        const vk::Pipeline cut = holesReady(*terrain) ? gbufferPipelineFor(*terrain, true) : whole;
        if (!bound) {
            cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *layout_, 0, *frame_set, nullptr);
            cmd.bindVertexBuffers(0, *patch_vertices_.handle(), {0});
            cmd.bindIndexBuffer(*patch_indices_.handle(), 0, vk::IndexType::eUint32);
            bound = true;
        }
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *layout_, 1, *terrain->sets[frame], nullptr);
        for (const Chunk& chunk : terrain->chunks) {
            const vk::Pipeline pipeline = cut != whole && terrain->hole_map.any(chunk.u, chunk.v, chunk.size) ? cut : whole;
            if (pipeline != bound_pipeline) {
                cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline);
                bound_pipeline = pipeline;
            }
            GpuTerrainPush push{};
            // Desde abajo, faldon 0: sus triangulos quedan sin area (no se ven).
            push.chunk = core::Vec4{chunk.u, chunk.v, chunk.size, terrain->camera_below ? 0.0f : chunk.skirt};
            cmd.pushConstants<GpuTerrainPush>(*layout_, vk::ShaderStageFlagBits::eVertex, 0, push);
            cmd.drawIndexed(patch_index_count_, 1, 0, 0, 0);
        }
    }
}

void TerrainPass::recordShadow(const vk::raii::CommandBuffer& cmd, std::uint32_t frame,
                               const vk::raii::DescriptorSet& frame_set, const core::Mat4& light_view_projection,
                               bool local, std::uint32_t layer_mask, const scene::SunShadowVolume* sun,
                               const std::function<bool(const core::Aabb&)>& keep) const {
    bool bound = false;
    vk::Pipeline bound_pipeline{};
    const core::Frustum light_frustum(light_view_projection, /*ignore_near=*/!local);
    for (const auto& [id, terrain] : terrains_) {
        if (!terrain->in_view || !terrain->desc.cast_shadows || frame >= terrain->sets.size() ||
            (terrain->desc.render_layers & layer_mask) == 0u) {
            continue;  // (o sus capas sin sombra de esta luz: RM2-capas)
        }
        // Los trozos con agujeros, con la que los descarta (si se pudo crear).
        const bool holes = holesReady(*terrain) && *shadow_holes_pipeline_;
        if (!bound) {
            cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *layout_, 0, *frame_set, nullptr);
            cmd.bindVertexBuffers(0, *patch_vertices_.handle(), {0});
            cmd.bindIndexBuffer(*patch_indices_.handle(), 0, vk::IndexType::eUint32);
            bound = true;
        }
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *layout_, 1, *terrain->sets[frame], nullptr);
        const auto draw = [&](float u, float v, float size, float skirt) {
            const vk::Pipeline pipeline =
                holes && terrain->hole_map.any(u, v, size) ? *shadow_holes_pipeline_ : *shadow_pipeline_;
            if (pipeline != bound_pipeline) {
                cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline);
                bound_pipeline = pipeline;
            }
            GpuTerrainPush push{};
            push.chunk = core::Vec4{u, v, size, skirt};
            push.light_view_projection = light_view_projection;
            push.shadow = 1;
            cmd.pushConstants<GpuTerrainPush>(*layout_, vk::ShaderStageFlagBits::eVertex, 0, push);
            cmd.drawIndexed(patch_index_count_, 1, 0, 0, 0);
        };
        if (local) {
            // Luz local: sus propios trozos, recortados por SU volumen pero con
            // el LOD de la camara. Con los trozos de la camara faltaba lo que
            // queda fuera de pantalla y, como el mapa se cachea, al moverse la
            // camara el terreno cambiaba de LOD y el del mapa no: el terreno se
            // sombreaba a si mismo a manchas (ruido). Ver localSignature().
            walkChunks(
                terrain->desc, terrain->resolution, terrain->relief, lod_camera_,
                [&](const core::Aabb& box) {
                    // El faldon cuelga por debajo del origen (como mucho el
                    // ancho del trozo).
                    const core::Vec3 skirt{0.0f, box.max.x - box.min.x, 0.0f};
                    return light_frustum.intersects(core::Aabb{box.min - skirt, box.max});
                },
                draw);
        } else {
            // Mapa del sol: todos los trozos que caen en el, hacia el sol
            // tambien (sin plano cercano), los vea la camara o no. Antes eran
            // los que elegia la camara para la pantalla: lo que quedaba fuera
            // de cuadro (un monte a la espalda con el sol detras) no hacia
            // sombra, y al girar aparecia o desaparecia. El LOD es el de la
            // camara, como en el G-buffer (que no se sombree a si mismo). En una
            // cascada, solo los que dejan sombra en lo que se ve (`keep`).
            walkChunks(
                terrain->desc, terrain->resolution, terrain->relief, lod_camera_,
                [&](const core::Aabb& box) {
                    return light_frustum.intersects(box) && (sun == nullptr || sun->reaches(box)) && (!keep || keep(box));
                },
                draw);
        }
    }
}

std::uint32_t TerrainPass::chunkCount() const {
    std::uint32_t count = 0;
    for (const auto& [id, terrain] : terrains_) count += static_cast<std::uint32_t>(terrain->chunks.size());
    return count;
}

int TerrainPass::reloadLayerFile(const std::filesystem::path& file) {
    if (file.empty() || device_ == nullptr) return 0;
    // La misma ruta aunque cambien los separadores (y, en Windows, las mayusculas).
    const auto same = [](const std::filesystem::path& path) {
        const std::u8string text = path.lexically_normal().generic_u8string();
        std::string out(text.begin(), text.end());
#if defined(_WIN32)
        for (char& c : out) {
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        }
#endif
        return out;
    };
    const std::string wanted = same(file);
    std::vector<std::string> stale;  // claves de layer_sets_ con esa imagen
    int count = 0;
    for (const auto& [id, terrain] : terrains_) {
        bool uses = false;
        for (std::uint32_t i = 0; i < kMaxTerrainLayers && !uses; ++i) {
            // (Integracion 3.0: tambien el mapa de alturas de la capa de v3-terreno,
            // que va en el mismo juego de capas y en su clave.)
            uses = (!terrain->albedo_paths[i].empty() && same(terrain->albedo_paths[i]) == wanted) ||
                   (!terrain->normal_paths[i].empty() && same(terrain->normal_paths[i]) == wanted) ||
                   (!terrain->height_paths[i].empty() && same(terrain->height_paths[i]) == wanted);
        }
        for (const std::filesystem::path& path : terrain->more_paths) uses = uses || (!path.empty() && same(path) == wanted);
        if (!uses) continue;
        ++count;
        const std::string key = GroundBuild::keyOf(*terrain, grass_tier_);
        if (std::find(stale.begin(), stale.end(), key) == stale.end()) stale.push_back(key);
    }
    if (count == 0) return 0;
    // Fuera de la cache: se vuelven a leer (los terrenos siguen con las de
    // antes hasta que esten, y esas se retiran como al cambiar las rutas).
    // Las que aun se estan leyendo terminan con lo que leyeron.
    for (const std::string& key : stale) layer_sets_.erase(key);
    for (auto& [id, terrain] : terrains_) {
        if (std::find(stale.begin(), stale.end(), GroundBuild::keyOf(*terrain, grass_tier_)) != stale.end()) {
            requestLayerTextures(*terrain);
        }
    }
    return count;
}

}  // namespace cramion::gfx
