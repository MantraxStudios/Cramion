#include "CramionCore/asset/AssetManager.h"
#include <CramionFX/core/Vfs.h>

#include "CramionCore/asset/Importer.h"

#include "CramionCore/asset/LightmapUv.h"

#include "CrData.h"
#include "Primitives.h"

#include <CramionFX/asset/Meshlets.h>
#include <CramionFX/asset/TextureStats.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <fstream>
#include <iostream>
#include <mutex>
#include <thread>

namespace cramion::assets {

// Hilos de fondo de requestModel(): una cola de modelos por leer y lo leido.
// readModel() es independiente (no toca el AssetManager): los hilos solo leen
// archivos y devuelven el asset; lo guarda pollLoads() en el hilo principal.
struct AssetManager::Loader {
    struct Job {
        Uuid uuid{};
        std::filesystem::path path;
        std::string name;
        std::uint64_t generation = 0;
        // Las UV de lightmap de la escena cuando se pidio (se leen en el hilo).
        std::shared_ptr<const lighting::LightmapUvSet> uvs;
    };
    struct Done {
        Uuid uuid{};
        std::shared_ptr<ModelAsset> asset;  // nullptr = no se pudo leer
        std::uint64_t generation = 0;
    };
    std::mutex mutex;
    std::condition_variable work;      // hay trabajo (o hay que salir)
    std::condition_variable finished;  // termino un modelo (loadModel puede estar esperandolo)
    std::deque<Job> queue;
    std::unordered_set<Uuid> in_flight;  // en la cola o leyendose
    std::vector<Done> done;
    std::vector<std::thread> threads;
    // Los hilos con indice >= active no cogen trabajo (setLoadThreads: mas
    // durante una pantalla de carga y despues otra vez los de siempre).
    unsigned active = 0;
    std::uint64_t generation = 0;  // clear()/unload(): lo que llegue de antes se tira
    bool stop = false;

    // Pocos hilos: el disco y la memoria mandan, y el juego sigue corriendo.
    static unsigned defaultCount() {
        const unsigned cores = std::max(2u, std::thread::hardware_concurrency());
        return std::clamp(cores / 3u, 1u, 4u);
    }
    explicit Loader(unsigned count) { setActive(count); }
    // Hilo principal. Los que sobran terminan su modelo y se quedan esperando.
    void setActive(unsigned count) {
        count = std::clamp(count == 0 ? defaultCount() : count, 1u, 32u);
        {
            std::lock_guard lock(mutex);
            active = count;
        }
        while (threads.size() < count) {
            const unsigned index = static_cast<unsigned>(threads.size());
            threads.emplace_back([this, index] { run(index); });
        }
        work.notify_all();
    }
    // Hay trabajo: si hay hilos parados, a todos (uno solo podria ser uno parado).
    void wake() {
        if (threads.size() > active) {
            work.notify_all();
        } else {
            work.notify_one();
        }
    }
    ~Loader() {
        {
            std::lock_guard lock(mutex);
            stop = true;
            queue.clear();
        }
        work.notify_all();
        for (std::thread& t : threads) t.join();
    }
    void run(unsigned index) {
        for (;;) {
            Job job;
            {
                std::unique_lock lock(mutex);
                work.wait(lock, [&] { return stop || (!queue.empty() && index < active); });
                if (stop) return;
                job = std::move(queue.front());
                queue.pop_front();
            }
            std::shared_ptr<ModelAsset> asset;
            try {
                asset = AssetManager::readModel(job.uuid, job.path, job.name, true, job.uvs.get());
            } catch (const std::exception& e) {
                std::cerr << "[Assets] " << job.name << ": " << e.what() << "\n";
            }
            {
                std::lock_guard lock(mutex);
                in_flight.erase(job.uuid);
                done.push_back(Done{job.uuid, std::move(asset), job.generation});
            }
            finished.notify_all();
        }
    }
};

AssetManager::AssetManager(AssetDatabase& database) : database_(database) {}

AssetManager::~AssetManager() = default;

std::shared_ptr<const ModelAsset> AssetManager::requestModel(const Uuid& uuid) {
    if (const auto it = models_.find(uuid); it != models_.end()) {
        touch(uuid);
        return it->second;
    }
    if (primitives::isBuiltin(uuid)) return loadModel(uuid);  // se generan al momento
    if (failed_loads_.contains(uuid)) return nullptr;
    if (!loader_) loader_ = std::make_unique<Loader>(load_threads_);
    {
        std::lock_guard lock(loader_->mutex);
        if (loader_->in_flight.contains(uuid)) return nullptr;
    }
    const std::optional<AssetInfo> info = database_.find(uuid);
    if (!info || info->type != AssetType::Model || info->path.empty()) {
        std::cerr << "[Assets] No hay ningun modelo con UUID " << uuid.toString() << "\n";
        failed_loads_.insert(uuid);
        return nullptr;
    }
    {
        std::lock_guard lock(loader_->mutex);
        loader_->queue.push_back(Loader::Job{uuid, info->path, info->name, loader_->generation, lightmap_uvs_});
        loader_->in_flight.insert(uuid);
    }
    loader_->wake();
    return nullptr;
}

void AssetManager::takeFinished(const Uuid* only) {
    if (!loader_) return;
    std::vector<Loader::Done> done;
    std::uint64_t generation = 0;
    {
        std::lock_guard lock(loader_->mutex);
        generation = loader_->generation;
        if (only == nullptr) {
            done.swap(loader_->done);
        } else {
            for (auto it = loader_->done.begin(); it != loader_->done.end();) {
                if (it->uuid == *only) {
                    done.push_back(std::move(*it));
                    it = loader_->done.erase(it);
                } else {
                    ++it;
                }
            }
        }
    }
    for (Loader::Done& d : done) {
        if (d.generation != generation) continue;  // de antes de un clear()/unload()
        if (d.asset) {
            models_.emplace(d.uuid, std::move(d.asset));
            touch(d.uuid);
        } else {
            failed_loads_.insert(d.uuid);
        }
    }
}

std::size_t AssetManager::pollLoads() {
    const std::size_t before = models_.size();
    takeFinished(nullptr);
    return models_.size() >= before ? models_.size() - before : 0;
}

void AssetManager::setLoadThreads(unsigned count) {
    load_threads_ = count;
    if (loader_) loader_->setActive(count);
}

unsigned AssetManager::defaultLoadThreads() { return Loader::defaultCount(); }

std::size_t AssetManager::loadsInFlight() const {
    if (!loader_) return 0;
    std::lock_guard lock(loader_->mutex);
    return loader_->in_flight.size() + loader_->done.size();
}

std::vector<asset::TextureData> AssetManager::readModelTextures(const std::filesystem::path& file) {
    std::vector<asset::TextureData> textures;
    crdata::Header header{};
    crdata::ModelContent content{};
    if (!crdata::readModel(file, header, content)) return textures;
    for (asset::ModelData& part : content.parts) {
        asset::assignTextureUsage(part);
        for (asset::TextureData& texture : part.textures) textures.push_back(std::move(texture));
    }
    return textures;
}

AssetManager::ShippedGeometry AssetManager::shipModelGeometry(const Uuid& uuid, const std::filesystem::path& file,
                                                              const std::filesystem::path& lod_folder,
                                                              const std::filesystem::path& meshlet_folder,
                                                              const lighting::LightmapUvSet* uvs) {
    ShippedGeometry out;
    const std::optional<crdata::Header> header = crdata::readHeader(file);
    if (!header || header->type != AssetType::Model) return out;
    // Leido como lo leera el juego: la misma malla, los mismos ajustes. (Y con sus niveles
    // de verdad, aunque el editor los estuviera haciendo en segundo plano.)
    const asset::BuildLodsNow now;
    const std::shared_ptr<ModelAsset> model =
        readModel(uuid, file, header->name.empty() ? crdata::utf8(file.stem()) : header->name, /*decode_textures=*/false, uvs);
    if (!model) return out;
    for (const std::shared_ptr<asset::ModelData>& part : model->parts) {
        if (!part) continue;
        asset::ShippedLods lods = asset::shipLods(*part, lod_folder);
        if (lods.key != 0) out.lods.push_back(std::move(lods));
        if (meshlet_folder.empty()) continue;
        if (std::filesystem::path meshlets = asset::shipMeshlets(*part, meshlet_folder); !meshlets.empty()) {
            out.meshlets.push_back(std::move(meshlets));
        }
    }
    return out;
}

std::vector<std::vector<MaterialColors>> AssetManager::readMaterialColors(const Uuid& uuid,
                                                                          const std::filesystem::path& file,
                                                                          const std::vector<bool>& wanted) {
    std::vector<asset::ModelData> parts;
    if (primitives::isBuiltin(uuid)) {
        const std::shared_ptr<ModelAsset> asset = primitives::make(uuid);
        if (asset) {
            for (const std::shared_ptr<asset::ModelData>& part : asset->parts) {
                parts.push_back(part ? *part : asset::ModelData{});
            }
        }
    } else {
        crdata::Header header{};
        crdata::ModelContent content{};
        if (file.empty() || !crdata::readModel(file, header, content)) {
            std::cerr << "[Assets] No se pudieron leer los materiales de " << crdata::utf8(file) << "\n";
            return {};
        }
        parts = std::move(content.parts);
    }
    // Lo mismo que skinned.frag: emision = textura x factor x kEmissiveIntensity.
    constexpr float kEmissiveIntensity = 6.0f;
    std::vector<std::vector<MaterialColors>> out(parts.size());
    for (std::size_t p = 0; p < parts.size(); ++p) {
        if (!wanted.empty() && (p >= wanted.size() || !wanted[p])) {
            parts[p] = asset::ModelData{};
            continue;
        }
        asset::ModelData& part = parts[p];
        // La media de cada textura, una vez (varios materiales la comparten).
        std::vector<std::uint8_t> state(part.textures.size(), 0);  // 0 sin mirar, 1 leida, 2 fallo
        std::vector<core::Vec3> average(part.textures.size());
        std::vector<float> opaque(part.textures.size(), 1.0f);
        const auto texture_average = [&](std::int32_t index, core::Vec3& rgb, float* opaque_fraction) {
            if (index < 0 || static_cast<std::size_t>(index) >= part.textures.size()) return false;
            const auto i = static_cast<std::size_t>(index);
            if (state[i] == 0) {
                state[i] = asset::averageStoredTextureLinear(part.textures[i], average[i], &opaque[i]) ? 1 : 2;
                // Ya no hace falta: fuera de la memoria.
                part.textures[i].pixels = {};
                part.textures[i].encoded = {};
            }
            if (state[i] != 1) return false;
            rgb = average[i];
            if (opaque_fraction != nullptr) *opaque_fraction = opaque[i];
            return true;
        };
        out[p].reserve(part.materials.size());
        for (const asset::MaterialData& md : part.materials) {
            MaterialColors c;
            c.albedo = core::Vec3{md.base_color.x, md.base_color.y, md.base_color.z};
            c.transparent = md.transparent;
            c.metallic = md.metallic;
            c.roughness = md.roughness;
            if (md.albedo_texture >= 0) {
                c.albedo_texture = true;
                core::Vec3 t{1.0f, 1.0f, 1.0f};
                float fraction = 1.0f;
                if (texture_average(md.albedo_texture, t, &fraction)) {
                    c.albedo = c.albedo * t;
                    c.opaque_fraction = fraction;
                    c.albedo_texture_read = true;
                } else {
                    c.albedo = c.albedo * 0.6f;  // sin leer: lo de antes
                }
            } else if (md.base_color.w < 0.5f) {
                c.opaque_fraction = 0.0f;  // todo recortado
            }
            core::Vec3 e{1.0f, 1.0f, 1.0f};
            if (md.emissive_texture >= 0) {
                core::Vec3 t;
                if (texture_average(md.emissive_texture, t, nullptr)) e = t;
            }
            c.emission = md.emissive * e * kEmissiveIntensity;
            out[p].push_back(c);
        }
        part = asset::ModelData{};  // suelta la pieza (y sus texturas)
    }
    return out;
}

namespace {

// Las UV de lightmap de cada pieza (si el conjunto tiene su disposicion), sobre
// la malla tal como sale del .crdata: antes de reagrupar y de los LODs (el
// hash es de esa malla, PLAN-LIGHTMAPS 1.4).
void applySceneLightmapUvs(const Uuid& uuid, std::vector<asset::ModelData*> parts, const lighting::LightmapUvSet* uvs) {
    if (uvs == nullptr || uvs->empty()) return;
    for (std::size_t p = 0; p < parts.size(); ++p) {
        if (parts[p] == nullptr) continue;
        const std::shared_ptr<const lighting::LightmapUvLayout> layout = uvs->load(uuid, static_cast<int>(p));
        if (!layout) continue;
        if (!lighting::applyLightmapUvs(*parts[p], *layout)) {
            std::cerr << "[Lightmap] Las UV de lightmap de " << parts[p]->name
                      << " son de otra version de la malla: vuelve a hornear\n";
        }
    }
}

}  // namespace

void AssetManager::setLightmapUvs(std::shared_ptr<const lighting::LightmapUvSet> uvs) {
    lightmap_uvs_ = std::move(uvs);
}

std::shared_ptr<ModelAsset> AssetManager::readModel(const Uuid& uuid, const std::filesystem::path& file,
                                                   const std::string& name, bool decode_textures,
                                                   const lighting::LightmapUvSet* uvs) {
    if (primitives::isBuiltin(uuid)) {
        std::shared_ptr<ModelAsset> asset = primitives::make(uuid);
        if (asset && uvs != nullptr) {
            std::vector<asset::ModelData*> parts;
            for (const std::shared_ptr<asset::ModelData>& part : asset->parts) parts.push_back(part.get());
            applySceneLightmapUvs(uuid, parts, uvs);
        }
        return asset;
    }
    const auto start = std::chrono::steady_clock::now();
    crdata::Header header{};
    crdata::ModelContent content{};
    if (!crdata::readModel(file, header, content)) {
        std::cerr << "[Assets] No se pudo leer " << crdata::utf8(file)
                  << " (danado o de otra version)\n";
        return nullptr;
    }

    const float read_seconds =
        std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count();

    if (uvs != nullptr) {
        std::vector<asset::ModelData*> parts;
        for (asset::ModelData& part : content.parts) parts.push_back(&part);
        applySceneLightmapUvs(uuid, parts, uvs);
    }

    auto asset = std::make_shared<ModelAsset>();
    asset->uuid = uuid;
    asset->name = name;
    asset->nodes = std::move(content.nodes);
    asset->animated = content.animated;
    asset->animation_names = std::move(content.animation_names);
    asset->parts.reserve(content.parts.size());
    double acmr_before = 0.0;
    double acmr_after = 0.0;
    std::size_t acmr_triangles = 0;
    try {
        std::size_t reclustered = 0;
        std::size_t before = 0;
        std::size_t after = 0;
        for (asset::ModelData& part : content.parts) {
            // .crdata de versiones anteriores con clusteres de 5 unidades
            // fijas: en un FBX en centimetros eran miles de submallas (y de
            // llamadas de dibujo) por objeto. Se reagrupan en memoria.
            if (asset::isOverClustered(part)) {
                before += part.submeshes.size();
                asset::clusterSubmeshes(part);
                after += part.submeshes.size();
                ++reclustered;
            }
        }
        if (reclustered > 0) {
            std::cout << "[Assets] " << name << ": reagrupadas " << reclustered << " piezas ("
                      << before << " -> " << after
                      << " submallas). Reimporta el modelo para guardarlo asi.\n";
        }
        // LODs del modelo (ajuste de importacion): los hechos a mano
        // (_LOD1.._LODn) pasan a su LOD0 y sus piezas se vacian (no tienen
        // nodo: nadie las dibuja); el resto, automaticos salvo Off/Manual.
        const ModelLodInfo lod_info = modelLodInfo(header.settings_json);
        std::vector<bool> manual_lods(content.parts.size(), false);
        std::vector<bool> merged_levels(content.parts.size(), false);
        if (lod_info.mode != ModelLodMode::Off) {
            const auto valid = [&](std::int32_t p) {
                return p >= 0 && static_cast<std::size_t>(p) < content.parts.size();
            };
            for (const std::vector<std::int32_t>& group : lod_info.groups) {
                if (!valid(group.front()) || manual_lods[static_cast<std::size_t>(group.front())]) continue;
                std::vector<const asset::ModelData*> levels;
                for (std::size_t k = 1; k < group.size(); ++k) {
                    if (valid(group[k]) && group[k] != group.front()) {
                        levels.push_back(&content.parts[static_cast<std::size_t>(group[k])]);
                    }
                }
                asset::ModelData& lod0 = content.parts[static_cast<std::size_t>(group.front())];
                // Lo que el renderizador pide antes de los LODs (el orden de
                // los triangulos de LOD0) se hace igual en el bucle de abajo.
                manual_lods[static_cast<std::size_t>(group.front())] = asset::setManualLods(lod0, levels) > 0;
            }
            for (const std::vector<std::int32_t>& group : lod_info.groups) {
                for (std::size_t k = 1; k < group.size(); ++k) {
                    if (!valid(group[k]) || group[k] == group.front()) continue;
                    asset::ModelData& level = content.parts[static_cast<std::size_t>(group[k])];
                    asset::ModelData empty{};
                    empty.name = level.name;
                    level = std::move(empty);
                    merged_levels[static_cast<std::size_t>(group[k])] = true;
                }
            }
        }
        for (asset::ModelData& part : content.parts) {
            const auto part_index = static_cast<std::size_t>(&part - content.parts.data());
            // Los triangulos de cada submalla en el orden que reutiliza los
            // vertices ya transformados (solo en memoria, como los LODs): los
            // clusteres del importador y del static batching los desordenan.
            const asset::VertexCacheStats cache = asset::optimizeVertexCache(part);
            acmr_before += static_cast<double>(cache.acmr_before) * static_cast<double>(part.indices.size() / 3);
            acmr_after += static_cast<double>(cache.acmr_after) * static_cast<double>(part.indices.size() / 3);
            acmr_triangles += part.indices.size() / 3;
            // LODs automaticos (solo en memoria): los estaticos pesados se
            // dibujan simplificados cuando la diferencia no se ve. No con
            // LODs a mano ni con el ajuste Off/Manual del modelo.
            if (lod_info.mode != ModelLodMode::Auto) part.automatic_detail = false;
            if (!manual_lods[part_index] && lod_info.mode == ModelLodMode::Auto) asset::generateLods(part);
            // Texturas incrustadas: se decodifican aqui (en paralelo).
            // Solo esqueleto y animaciones (paquetes de clips): se leen para extraerlos.
            const bool clips_only = part.indices.empty() && !part.animations.empty();
            // Las piezas _LOD1.._LODn ya van dentro de la _LOD0: quedaron vacias
            // arriba (sin esto, finalizeModel rechazaba el modelo entero).
            const bool merged_level = part.indices.empty() && part.vertices.empty() && merged_levels[part_index];
            if (decode_textures && !clips_only && !merged_level) asset::finalizeModel(part, name + "/" + part.name);
            asset->parts.push_back(std::make_shared<asset::ModelData>(std::move(part)));
        }
    } catch (const std::exception& error) {
        std::cerr << "[Assets] " << error.what() << "\n";
        return nullptr;
    }

    const float seconds =
        std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count();
    std::cout << "[Assets] Cargado " << name << ": " << asset->parts.size() << " piezas, "
              << asset->nodes.size() << " nodos, " << seconds << " s (lectura " << read_seconds
              << " s)";
    if (acmr_triangles >= 4096) {
        std::cout << ", vertices por triangulo " << acmr_before / static_cast<double>(acmr_triangles) << " -> "
                  << acmr_after / static_cast<double>(acmr_triangles);
    }
    std::cout << "\n";
    return asset;
}

std::shared_ptr<ModelAsset> AssetManager::readModelGeometry(const Uuid& uuid, const std::filesystem::path& file,
                                                           const std::string& name, const std::vector<bool>& wanted) {
    if (primitives::isBuiltin(uuid)) {
        return primitives::make(uuid);
    }
    if (file.empty()) {
        return nullptr;
    }
    crdata::Header header{};
    crdata::ModelContent content{};
    if (!crdata::readModelGeometry(file, header, content, wanted)) {
        std::cerr << "[Assets] No se pudo leer la geometria de " << crdata::utf8(file) << "\n";
        return nullptr;
    }
    auto asset = std::make_shared<ModelAsset>();
    asset->uuid = uuid;
    asset->name = name;
    asset->nodes = std::move(content.nodes);
    asset->animated = content.animated;
    asset->animation_names = std::move(content.animation_names);
    asset->parts.reserve(content.parts.size());
    for (asset::ModelData& part : content.parts) {
        asset->parts.push_back(std::make_shared<asset::ModelData>(std::move(part)));
    }
    return asset;
}

std::shared_ptr<const ModelAsset> AssetManager::loadModel(const Uuid& uuid) {
    if (const auto it = models_.find(uuid); it != models_.end()) {
        touch(uuid);
        return it->second;
    }
    // Se esta leyendo en segundo plano: se espera a ese hilo (no dos veces).
    if (loader_) {
        bool waited = false;
        {
            std::unique_lock lock(loader_->mutex);
            if (loader_->in_flight.contains(uuid)) {
                loader_->finished.wait(lock, [&] { return !loader_->in_flight.contains(uuid); });
                waited = true;
            }
            waited = waited || std::any_of(loader_->done.begin(), loader_->done.end(),
                                           [&](const Loader::Done& d) { return d.uuid == uuid; });
        }
        if (waited) {
            takeFinished(&uuid);
            if (const auto it = models_.find(uuid); it != models_.end()) {
                touch(uuid);
                return it->second;
            }
            if (failed_loads_.contains(uuid)) return nullptr;
        }
    }

    if (primitives::isBuiltin(uuid)) {
        std::shared_ptr<ModelAsset> asset = readModel(uuid, {}, {}, true, lightmap_uvs_.get());
        models_.emplace(uuid, asset);
        touch(uuid);
        return asset;
    }

    const std::optional<AssetInfo> info = database_.find(uuid);
    if (!info || info->type != AssetType::Model || info->path.empty()) {
        std::cerr << "[Assets] No hay ningun modelo con UUID " << uuid.toString() << "\n";
        return nullptr;
    }

    std::shared_ptr<ModelAsset> asset = readModel(uuid, info->path, info->name, true, lightmap_uvs_.get());
    if (!asset) return nullptr;
    models_.emplace(uuid, asset);
    touch(uuid);
    return asset;
}

std::filesystem::path AssetManager::environmentFile(const Uuid& uuid) {
    const std::optional<AssetInfo> info = database_.find(uuid);
    if (!info || info->type != AssetType::Environment || info->path.empty()) {
        std::cerr << "[Assets] No hay ningun cielo con UUID " << uuid.toString() << "\n";
        return {};
    }

    std::filesystem::path folder = cache_folder_;
    if (folder.empty()) {
        folder = std::filesystem::temp_directory_path() / "Cramion" / "Cache";
    }
    std::error_code error;
    std::filesystem::create_directories(folder, error);
    const std::filesystem::path extracted = folder / (uuid.toString() + ".hdr");

    // Ya extraido y mas nuevo que el .crdata: no se repite (el HDR de Bistro
    // son 24 MB).
    if (vfs::exists(extracted, error) &&
        vfs::last_write_time(extracted, error) >=
            vfs::last_write_time(info->path, error)) {
        return extracted;
    }

    crdata::Header header{};
    std::string extension;
    std::vector<std::uint8_t> bytes;
    if (!crdata::readEnvironment(info->path, header, extension, bytes)) {
        std::cerr << "[Assets] No se pudo leer el cielo " << crdata::utf8(info->path) << "\n";
        return {};
    }
    std::filesystem::path temporary = extracted;
    temporary += ".tmp";
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(bytes.data()),
                  static_cast<std::streamsize>(bytes.size()));
        if (!out) {
            std::cerr << "[Assets] No se pudo extraer el cielo a " << crdata::utf8(extracted)
                      << "\n";
            return {};
        }
    }
    std::filesystem::rename(temporary, extracted, error);
    if (error) {
        std::cerr << "[Assets] No se pudo extraer el cielo: " << error.message() << "\n";
        return {};
    }
    return extracted;
}

void AssetManager::unload(const Uuid& uuid) {
    models_.erase(uuid);
    last_use_.erase(uuid);
    failed_loads_.erase(uuid);
    if (loader_) {
        // Lo que se este leyendo de antes ya no vale (p. ej. se reimporto): se
        // tira al llegar y quien lo necesite lo vuelve a pedir.
        std::lock_guard lock(loader_->mutex);
        ++loader_->generation;
        loader_->queue.clear();
        loader_->in_flight.clear();
    }
}

void AssetManager::clear() {
    models_.clear();
    last_use_.clear();
    failed_loads_.clear();
    if (loader_) {
        std::lock_guard lock(loader_->mutex);
        ++loader_->generation;
        loader_->queue.clear();
        loader_->in_flight.clear();
        loader_->done.clear();
    }
}

// --- RAM ---------------------------------------------------------------------

std::uint64_t AssetManager::modelBytes(const ModelAsset& model) {
    std::uint64_t bytes = sizeof(ModelAsset) + model.nodes.capacity() * sizeof(ModelNode);
    for (const std::shared_ptr<asset::ModelData>& part : model.parts) {
        if (part) bytes += modelDataBytes(*part);
    }
    return bytes;
}

std::uint64_t AssetManager::modelDataBytes(const asset::ModelData& d) {
    std::uint64_t bytes = 0;
    {
        bytes += sizeof(asset::ModelData);
        bytes += d.vertices.capacity() * sizeof(asset::SkinnedVertex);
        bytes += d.indices.capacity() * sizeof(std::uint32_t);
        bytes += d.vertex_colors.capacity() * sizeof(std::uint32_t);
        bytes += d.lod_indices.capacity() * sizeof(std::uint32_t);
        bytes += d.lightmap_uvs.capacity() * sizeof(core::Vec2);
        bytes += d.submeshes.capacity() * sizeof(asset::SubMesh);
        bytes += d.materials.capacity() * sizeof(asset::MaterialData);
        bytes += d.bones.capacity() * sizeof(asset::Bone);
        bytes += d.nodes.capacity() * sizeof(asset::Node);
        for (const asset::TextureData& t : d.textures) {
            bytes += sizeof(asset::TextureData) + t.pixels.capacity() + t.encoded.capacity();
        }
        for (const asset::AnimationClip& clip : d.animations) {
            for (const asset::AnimationChannel& c : clip.channels) {
                bytes += sizeof(asset::AnimationChannel) + c.positions.capacity() * sizeof(asset::VectorKey) +
                         c.rotations.capacity() * sizeof(asset::QuatKey) + c.scales.capacity() * sizeof(asset::VectorKey);
            }
        }
    }
    return bytes;
}

AssetRamStats AssetManager::ramStats() const {
    AssetRamStats stats;
    stats.models = models_.size();
    stats.budget = ram_budget_;
    stats.evicted = evicted_;
    stats.evicted_bytes = evicted_bytes_;
    stats.trims = trims_;
    for (const auto& [uuid, asset] : models_) {
        if (!asset) continue;
        const std::uint64_t bytes = modelBytes(*asset);
        stats.bytes += bytes;
        // Solo el AssetManager lo tiene (las primitivas se rehacen al momento).
        if (asset.use_count() == 1) {
            ++stats.evictable;
            stats.evictable_bytes += bytes;
        }
    }
    return stats;
}

namespace {
std::uint64_t nowMs() {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}
}  // namespace

void AssetManager::touch(const Uuid& uuid) { last_use_[uuid] = nowMs(); }

std::uint64_t AssetManager::release(std::uint64_t target, std::uint64_t min_idle_ms) {
    // Candidatos: nadie mas los usa y no se han usado en `min_idle_ms`.
    const std::uint64_t now = nowMs();
    struct Candidate {
        Uuid uuid{};
        std::uint64_t last = 0;
        std::uint64_t bytes = 0;
    };
    std::vector<Candidate> candidates;
    std::uint64_t total = 0;
    for (const auto& [uuid, asset] : models_) {
        if (!asset) continue;
        const std::uint64_t bytes = modelBytes(*asset);
        total += bytes;
        if (asset.use_count() != 1) continue;
        const auto it = last_use_.find(uuid);
        const std::uint64_t last = it != last_use_.end() ? it->second : 0;
        if (now - std::min(now, last) < min_idle_ms) continue;
        candidates.push_back(Candidate{uuid, last, bytes});
    }
    // El usado hace mas tiempo primero (LRU).
    std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) { return a.last < b.last; });
    std::uint64_t freed = 0;
    for (const Candidate& c : candidates) {
        if (total - freed <= target) break;
        models_.erase(c.uuid);
        last_use_.erase(c.uuid);
        freed += c.bytes;
        ++evicted_;
        evicted_bytes_ += c.bytes;
    }
    return freed;
}

std::uint64_t AssetManager::enforceRamBudget(std::uint64_t min_idle_ms) {
    if (ram_budget_ == 0) return 0;
    return release(ram_budget_, min_idle_ms);
}

std::uint64_t AssetManager::enforceRamBudget(std::uint64_t min_idle_ms, std::uint64_t outside_bytes) {
    if (ram_budget_ == 0) return 0;
    // Si lo de fuera ya pasa del presupuesto, todo lo que se pueda (sin
    // tocar lo usado en `min_idle_ms`).
    return release(ram_budget_ > outside_bytes ? ram_budget_ - outside_bytes : 0, min_idle_ms);
}

std::uint64_t AssetManager::trim(TrimLevel level, std::uint64_t idle_ms) {
    ++trims_;
    // Moderado: lo que no se usa desde hace un rato (hasta quedar en cero si
    // hace falta); bajo y critico: todo lo que nadie usa.
    return release(0, level == TrimLevel::Moderate ? idle_ms : 0);
}

}  // namespace cramion::assets
