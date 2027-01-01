// El paquete del juego exportado (ExportPack.h): la lista de archivos y lo
// que se prepara para el antes de escribirlo. Era parte del hilo de la
// exportacion (EditorExport.cpp); en la 3.1 lo usa tambien cramion_pack_tool.

#include "ExportPack.h"

#include <CramionCore/asset/AssetDatabase.h>
#include <CramionCore/asset/AssetManager.h>
#include <CramionCore/asset/BakedLightingFile.h>
#include <CramionCore/asset/LightmapUv.h>
#include <CramionCore/asset/SurfaceShader.h>
#include <CramionCore/ecs/SceneSerializer.h>
#include <CramionCore/ecs/StaticBatching.h>
#include <CramionCore/lighting/ProbeBaker.h>
#include <CramionCore/video/VideoPlayer.h>
#include <CramionFX/asset/LodCache.h>
#include <CramionFX/asset/MobileTextures.h>
#include <CramionFX/asset/TextureCompression.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <mutex>
#include <set>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace cramion::editor {

namespace {

std::string utf8(const std::filesystem::path& path) {
    const std::u8string text = path.u8string();
    return std::string(text.begin(), text.end());
}

std::filesystem::path fromUtf8(const std::string& text) { return std::filesystem::path(std::u8string(text.begin(), text.end())); }

// El nombre de un archivo del lote (como el de la carpeta del juego).
std::string safeName(std::string name) {
    for (char& c : name) {
        if (c == '<' || c == '>' || c == ':' || c == '"' || c == '/' || c == '\\' || c == '|' || c == '?' || c == '*') c = '_';
    }
    return name.empty() ? std::string("Juego") : name;
}

std::string lowerExtension(const std::filesystem::path& file) {
    std::string extension = utf8(file.extension());
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return extension;
}

}  // namespace

std::vector<std::string> scriptsReadingGameFolder(const std::filesystem::path& assets_root, std::size_t limit) {
    std::vector<std::string> found;
    std::error_code e;
    for (std::filesystem::recursive_directory_iterator it(assets_root, std::filesystem::directory_options::skip_permission_denied, e);
         !e && it != std::filesystem::recursive_directory_iterator() && found.size() < limit; it.increment(e)) {
        std::error_code fe;
        if (!it->is_regular_file(fe)) continue;
        const std::string extension = lowerExtension(it->path());
        if (extension != ".cpp" && extension != ".h" && extension != ".hpp" && extension != ".cc") continue;
        if (it->file_size(fe) > (4u << 20)) continue;
        std::ifstream in(it->path(), std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (text.find("\"Games\"") == std::string::npos) continue;
        bool reads = false;
        for (const char* api : {"ifstream", "fopen", "directory_iterator", "exists(", "file_size(", "is_directory("}) {
            if (text.find(api) != std::string::npos) reads = true;
        }
        if (!reads) continue;
        std::string name = utf8(it->path().lexically_relative(assets_root));
        std::replace(name.begin(), name.end(), '\\', '/');
        found.push_back(name);
    }
    return found;
}

ExportPackMode exportPackMode(int pack_mode, const std::filesystem::path& assets_root, const std::vector<std::string>& loose) {
    ExportPackMode result;
    if (pack_mode == 1) return result;  // Extraer: la linea la pone buildConfigIni
    const std::vector<std::string> readers = scriptsReadingGameFolder(assets_root);
    if (readers.empty()) return result;
    std::string list;
    for (const std::string& name : readers) list += (list.empty() ? "" : ", ") + name;
    const bool one = readers.size() == 1;
    const std::string seems = one ? " parece" : " parecen";
    const std::string those = one ? "ese script" : "esos scripts";
    const std::string need = one ? " los necesita" : " los necesitan";
    if (!loose.empty()) {
        std::string items;
        for (const std::string& item : loose) items += (items.empty() ? "" : ", ") + item;
        result.warning = list + seems + " leer por su cuenta la carpeta de datos del juego (Games/<juego>): alli solo estara " +
                         "lo apuntado en la configuracion de compilacion (" + items + "). Si " + those +
                         (one ? " lee" : " leen") + " algo mas, apuntalo tambien.";
    } else if (pack_mode == 0) {
        result.ini = "pack_mode=extraer\n";
        result.warning = "Aviso: " + list + seems +
                         " leer por su cuenta la carpeta de datos del juego (Games/<juego>): se exporta con Leer "
                         "el paquete: Extraer (los assets descomprimidos en esa carpeta, como hasta la 3.0). Para que el "
                         "juego ocupe la mitad y no espere a descomprimir, apunta en la configuracion de compilacion los "
                         "archivos que " + std::string(one ? "lee" : "leen") + "; si " + those + " no" + need +
                         ", elige alli Directo siempre.";
    } else {
        result.warning = "Aviso: " + list + seems +
                         " leer por su cuenta la carpeta de datos del juego (Games/<juego>). Con Leer el "
                         "paquete: Directo siempre los assets no estan alli; elige Extraer si " + those + need + ".";
    }
    return result;
}

bool isScriptSource(const std::filesystem::path& file) {
    const std::string extension = lowerExtension(file);
    return extension == ".cpp" || extension == ".cc" || extension == ".cxx" || extension == ".h" ||
           extension == ".hpp" || extension == ".inl";
}

std::uint64_t collectProjectPack(const std::filesystem::path& project_file, const std::filesystem::path& assets_root,
                                 const std::filesystem::path& settings_folder,
                                 const std::vector<std::filesystem::path>* used_assets,
                                 std::vector<project::PackInput>& pack, bool script_sources) {
    std::uint64_t total = 0;
    const auto pack_file = [&](const std::filesystem::path& from, const std::filesystem::path& inside) {
        std::error_code e;
        const auto size = std::filesystem::file_size(from, e);
        if (e) return;
        const std::u8string generic = inside.generic_u8string();  // con '/'
        pack.push_back(project::PackInput{from, std::string(generic.begin(), generic.end())});
        total += size;
    };
    const auto pack_folder = [&](const std::filesystem::path& from, const std::filesystem::path& inside) {
        std::error_code e;
        std::filesystem::recursive_directory_iterator it(from, std::filesystem::directory_options::skip_permission_denied, e);
        for (; !e && it != std::filesystem::recursive_directory_iterator(); it.increment(e)) {
            std::error_code fe;
            if (!it->is_regular_file(fe) || (!script_sources && isScriptSource(it->path()))) continue;
            pack_file(it->path(), inside / std::filesystem::relative(it->path(), from, fe));
        }
    };
    pack_file(project_file, project_file.filename());
    // Exportar solo lo usado (Configuraciones de compilacion, apagado por
    // defecto): lo que arrastran las escenas de la compilacion, Resources/ y
    // lo demas que se pide (EditorAssetGraph.cpp). Sin grafo: Assets/ entero.
    if (used_assets != nullptr) {
        for (const std::filesystem::path& file : *used_assets) {
            if (!script_sources && isScriptSource(file)) continue;
            std::error_code fe;
            pack_file(file, std::filesystem::path("Assets") / std::filesystem::relative(file, assets_root, fe));
        }
    } else {
        pack_folder(assets_root, "Assets");
    }
    pack_folder(settings_folder, "ProjectSettings");
    return total;
}

std::set<std::filesystem::path> referencedImages(const std::filesystem::path& assets_root,
                                                 const std::atomic<bool>& cancel) {
    std::set<std::filesystem::path> ui_images;
    // Textos entre comillas (en una linea) que acaban en una
    // extension de imagen. A mano y no con std::regex: la
    // implementacion recursiva de MSVC puede reventar la pila
    // con textos entre comillas muy largos.
    const std::filesystem::path root_normal = assets_root.lexically_normal();
    const auto scanQuoted = [&](const std::string& text) {
        static constexpr const char* kExtensions[] = {".png", ".jpg", ".jpeg", ".tga"};
        std::size_t open = text.find('"');
        while (open != std::string::npos) {
            std::size_t close = open + 1;
            while (close < text.size() && text[close] != '"' && text[close] != '\r' && text[close] != '\n') {
                ++close;
            }
            if (close >= text.size()) break;
            if (text[close] != '"') {  // fin de linea sin cerrar: la siguiente comilla
                open = text.find('"', close);
                continue;
            }
            std::string candidate = text.substr(open + 1, close - open - 1);
            std::string lower = candidate;
            std::transform(lower.begin(), lower.end(), lower.begin(),
                           [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
            bool image = false;
            for (const char* extension : kExtensions) {
                const std::size_t n = std::strlen(extension);
                if (lower.size() > n && lower.compare(lower.size() - n, n, extension) == 0) image = true;
            }
            if (!image) {
                // Como la regex: la comilla de cierre puede abrir el siguiente texto.
                open = close;
                continue;
            }
            // "UI\\icono.png" en un .cpp: la barra escapada.
            for (std::size_t p = candidate.find("\\\\"); p != std::string::npos;
                 p = candidate.find("\\\\", p + 1)) {
                candidate.replace(p, 2, "/");
            }
            const std::filesystem::path relative(std::u8string(candidate.begin(), candidate.end()));
            if (relative.is_relative() && !relative.has_root_name()) {
                const std::filesystem::path file = (assets_root / relative).lexically_normal();
                // Solo lo que queda dentro de los assets del proyecto.
                const std::filesystem::path inside = file.lexically_relative(root_normal);
                std::error_code fe;
                if (!inside.empty() && *inside.begin() != ".." && std::filesystem::is_regular_file(file, fe)) {
                    ui_images.insert(file);
                }
            }
            open = text.find('"', close + 1);
        }
    };
    std::error_code e;
    for (auto it = std::filesystem::recursive_directory_iterator(
             assets_root, std::filesystem::directory_options::skip_permission_denied, e);
         it != std::filesystem::recursive_directory_iterator() && !cancel; it.increment(e)) {
        if (e || !it->is_regular_file(e)) continue;
        const std::string ext = lowerExtension(it->path());
        if (ext != ".cpp" && ext != ".h" && ext != ".hpp" && ext != ".crscene" && ext != ".crprefab") continue;
        // (Una escena enorme no se lee entera por unas rutas.)
        std::error_code se;
        const auto file_bytes = it->file_size(se);
        if (se || file_bytes > 64ull * 1024 * 1024) continue;
        std::ifstream in(it->path(), std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        scanQuoted(text);
    }
    return ui_images;
}

namespace {

// Los niveles de detalle y los meshlets de todos los modelos del paquete, ya hechos: en
// varios hilos (los que falten en la cache del editor cuestan segundos de CPU). Devuelve
// los bytes.
std::uint64_t packGeometry(ExportPackJob& job, const std::atomic<bool>& cancel,
                           const std::function<void(const std::string&)>& status) {
    const std::filesystem::path folder = job.batch_cache.parent_path() / "Lods";
    // (Un movil no tiene mesh shaders.)
    const std::filesystem::path meshlet_folder =
        job.android ? std::filesystem::path() : job.batch_cache.parent_path() / "Meshlets";
    std::error_code e;
    std::filesystem::remove_all(folder, e);
    if (!meshlet_folder.empty()) std::filesystem::remove_all(meshlet_folder, e);
    // Cada modelo tal cual y, si una escena lleva la iluminacion horneada, tambien con
    // la malla partida por sus UV de lightmap (asi lo lee el juego en esa escena).
    struct Task {
        Uuid uuid{};
        std::filesystem::path file;
        std::shared_ptr<const lighting::LightmapUvSet> uvs;
    };
    std::vector<Task> tasks;
    std::unique_ptr<assets::AssetDatabase> database;
    for (const project::PackInput& input : job.pack) {
        const std::string extension = lowerExtension(input.source);
        if (extension == ".crdata") {
            tasks.push_back(Task{Uuid{}, input.source, nullptr});
        } else if (extension == ".crbake") {
            auto uvs = std::make_shared<lighting::LightmapUvSet>();
            gfx::BakedLighting baked;
            gfx::LightingMode mode = gfx::LightingMode::Realtime;
            if (!lighting::loadBakedLighting(input.source, baked, mode, nullptr, uvs.get()) || uvs->empty()) continue;
            if (!database) {
                database = std::make_unique<assets::AssetDatabase>();
                database->open(job.assets_root);
            }
            std::unordered_set<Uuid> models;
            for (const auto& [key, source] : uvs->parts) {
                if (!models.insert(key.model).second) continue;
                if (const auto info = database->find(key.model); info && !info->path.empty()) {
                    tasks.push_back(Task{key.model, info->path, uvs});
                }
            }
        }
    }
    std::mutex mutex;
    std::atomic<std::size_t> next{0};
    std::size_t done = 0;
    std::unordered_map<std::uint64_t, asset::ShippedLods> shipped;
    std::unordered_set<std::uint64_t> mixed;  // la misma malla con niveles distintos: el juego los hara
    std::set<std::filesystem::path> meshlets;  // (dos iguales dan el mismo archivo)
    const auto worker = [&] {
        for (std::size_t i = next++; i < tasks.size() && !cancel; i = next++) {
            const Task& task = tasks[i];
            const assets::AssetManager::ShippedGeometry found =
                assets::AssetManager::shipModelGeometry(task.uuid, task.file, folder, meshlet_folder, task.uvs.get());
            const std::lock_guard<std::mutex> lock(mutex);
            for (const asset::ShippedLods& lods : found.lods) {
                const auto [it, inserted] = shipped.try_emplace(lods.key, lods);
                if (!inserted && it->second.content != lods.content) mixed.insert(lods.key);
            }
            meshlets.insert(found.meshlets.begin(), found.meshlets.end());
            ++done;
            status("Niveles de detalle (" + std::to_string(done) + "/" + std::to_string(tasks.size()) +
                   "): " + utf8(task.file.stem()));
        }
    };
    // (cada modelo ya reparte lo suyo entre hilos: con unos pocos a la vez sobra, y no se
    // llena la memoria con las texturas de todos)
    const std::size_t most = std::clamp<std::size_t>(std::thread::hardware_concurrency() / 2, 1, 6);
    std::vector<std::thread> threads(std::min(tasks.size(), most));
    for (std::thread& thread : threads) thread = std::thread(worker);
    for (std::thread& thread : threads) thread.join();
    std::uint64_t bytes = 0;
    std::size_t count = 0;
    for (const auto& [key, lods] : shipped) {
        if (cancel || mixed.contains(key)) continue;
        const auto size = std::filesystem::file_size(lods.file, e);
        if (e) continue;
        job.pack.push_back(project::PackInput{lods.file, "LodCache/" + utf8(lods.file.filename())});
        bytes += size;
        ++count;
    }
    std::cout << "[Exportar] Niveles de detalle ya hechos: " << count << " (" << (bytes >> 10) << " KB)\n";
    std::uint64_t meshlet_bytes = 0;
    for (const std::filesystem::path& file : meshlets) {
        if (cancel) break;
        const auto size = std::filesystem::file_size(file, e);
        if (e) continue;
        job.pack.push_back(project::PackInput{file, "MeshletCache/" + utf8(file.filename())});
        meshlet_bytes += size;
    }
    std::cout << "[Exportar] Meshlets ya hechos: " << meshlets.size() << " (" << (meshlet_bytes >> 10) << " KB)\n";
    return bytes + meshlet_bytes;
}

// Los .crshader del paquete ya compilados, en varios hilos (los que el editor tiene en su
// cache no se vuelven a compilar). Devuelve los bytes.
std::uint64_t packShaders(ExportPackJob& job, const std::atomic<bool>& cancel,
                          const std::function<void(const std::string&)>& status) {
    const std::filesystem::path folder = job.batch_cache.parent_path() / "Spirv";
    std::error_code e;
    std::filesystem::remove_all(folder, e);
    std::vector<std::size_t> inputs;
    for (std::size_t i = 0; i < job.pack.size(); ++i) {
        if (lowerExtension(job.pack[i].source) == ".crshader") inputs.push_back(i);
    }
    std::mutex mutex;
    std::atomic<std::size_t> next{0};
    std::size_t done = 0;
    std::set<std::filesystem::path> files;  // (dos iguales dan el mismo archivo)
    const auto worker = [&] {
        for (std::size_t n = next++; n < inputs.size() && !cancel; n = next++) {
            const project::PackInput& input = job.pack[inputs[n]];
            assets::SurfaceShaderSource shader;
            std::vector<std::filesystem::path> made;
            std::string error;
            const bool ok = assets::loadSurfaceShader(input.source, shader, &error) &&
                            assets::shipSurfaceShader(shader, assets::surfaceTemplateDirectory(), folder, made, &error);
            const std::lock_guard<std::mutex> lock(mutex);
            if (ok) {
                files.insert(made.begin(), made.end());
            } else {
                std::cerr << "[Exportar] El shader " << input.path << " no compila: " << error << '\n';
            }
            ++done;
            status("Compilando los shaders (" + std::to_string(done) + "/" + std::to_string(inputs.size()) +
                   "): " + utf8(input.source.stem()));
        }
    };
    const std::size_t most = std::clamp<std::size_t>(std::thread::hardware_concurrency() / 2, 1, 8);
    std::vector<std::thread> threads(std::min(inputs.size(), most));
    for (std::thread& thread : threads) thread = std::thread(worker);
    for (std::thread& thread : threads) thread.join();
    std::uint64_t bytes = 0;
    for (const std::filesystem::path& file : files) {
        if (cancel) break;
        const auto size = std::filesystem::file_size(file, e);
        if (e) continue;
        job.pack.push_back(project::PackInput{file, "SpirvCache/" + utf8(file.filename())});
        bytes += size;
    }
    std::cout << "[Exportar] Shaders ya compilados: " << inputs.size() << " (" << (bytes >> 10) << " KB)\n";
    return bytes;
}

}  // namespace

bool buildExportPack(ExportPackJob& job) {
    const std::atomic<bool> never{false};
    const std::atomic<bool>& cancel = job.cancel != nullptr ? *job.cancel : never;
    const auto status = [&](const std::string& what) {
        if (job.status) job.status(what);
    };
    const auto add_total = [&](std::uint64_t bytes) {
        if (job.total != nullptr) *job.total += bytes;
    };

    // Static batching: cada escena con objetos Static va al paquete como
    // una copia con sus mallas combinadas (el proyecto no se toca).
    if (job.static_batching && !cancel) {
        assets::AssetDatabase database;
        database.open(job.assets_root);
        std::error_code e;
        std::filesystem::remove_all(job.batch_cache, e);
        std::filesystem::create_directories(job.batch_cache, e);
        const std::size_t count = job.pack.size();
        for (std::size_t i = 0; i < count && !cancel; ++i) {
            if (lowerExtension(job.pack[i].source) != ".crscene") continue;
            const std::string scene_name = utf8(job.pack[i].source.stem());
            status("Combinando mallas estaticas: " + scene_name);
            ecs::World world;
            std::string error;
            if (!ecs::loadScene(world, job.pack[i].source, &error)) {
                std::cerr << "[Exportar] No se pudo abrir " << scene_name << " para combinar: " << error << '\n';
                continue;
            }
            const std::string id = std::to_string(i) + "_" + safeName(scene_name);
            const std::filesystem::path model = job.batch_cache / fromUtf8(id + ".crdata");
            ecs::StaticBatchReport report;
            // Lo que lleva lightmap se queda fuera del lote: el lote pierde su
            // UV2 y crea UUID nuevos (PLAN-LIGHTMAPS 1.2). Solo los registros
            // del .crbake de la escena (LMRC), sin las paginas.
            ecs::StaticBatchOptions options;
            std::vector<gfx::LightmapRecord> lightmap_records;
            lighting::loadLightmapRecords(lighting::bakedLightingFile(job.pack[i].source), lightmap_records);
            if (!lightmap_records.empty()) {
                auto lightmapped = std::make_shared<std::unordered_set<Uuid>>();
                for (const gfx::LightmapRecord& r : lightmap_records) {
                    if (r.page != gfx::kLightmapNone) lightmapped->insert(Uuid{r.entity[0], r.entity[1]});
                }
                options.keep_out = [lightmapped](const Uuid& entity) { return lightmapped->contains(entity); };
            }
            if (!ecs::buildStaticBatch(world, database, model, options, report)) {
                std::cout << "[Exportar] " << scene_name << ": " << report.message << '\n';
                continue;
            }
            const std::filesystem::path scene = job.batch_cache / fromUtf8(id + ".crscene");
            if (!ecs::saveScene(world, scene, &error)) {
                std::cerr << "[Exportar] No se pudo guardar la escena combinada " << scene_name << ": " << error << '\n';
                std::filesystem::remove(model, e);
                continue;
            }
            add_total(std::filesystem::file_size(model, e));
            job.pack[i].source = scene;
            job.pack.push_back(project::PackInput{model, "Assets/_StaticBatches/" + id + ".crdata"});
            std::cout << "[Exportar] Static batching en " << scene_name << ": " << report.message << '\n';
            job.batch_summary += "\n" + scene_name + ": " + report.message;
        }
    }
    // Texturas comprimidas (BC1/BC7, las de la cache del editor) en
    // TextureCache/ con la clave que buscara el juego: sus rutas dentro de
    // Assets (las de los materiales) o sus bytes (las de los modelos).
    if (job.compress_textures && !cancel) {
        std::unordered_set<std::uint64_t> added;
        std::uint64_t bytes = 0;
        const auto add = [&](const asset::TextureData& texture) {
            std::filesystem::path dds;
            const std::uint64_t key = asset::prepareExportTexture(texture, job.assets_root, dds);
            if (key == 0 || !added.insert(key).second) return;
            std::error_code e;
            const auto size = std::filesystem::file_size(dds, e);
            if (e) return;
            char name[48];
            std::snprintf(name, sizeof(name), "TextureCache/%016llx.dds", static_cast<unsigned long long>(key));
            job.pack.push_back(project::PackInput{dds, name});
            add_total(size);
            bytes += size;
        };
        for (std::size_t i = 0; i < job.material_textures.size() && !cancel; ++i) {
            status("Comprimiendo texturas (" + std::to_string(i + 1) + "/" + std::to_string(job.material_textures.size()) +
                   "): " + job.material_textures[i].name);
            add(job.material_textures[i]);
        }
        // Imagenes de la interfaz (ImGuiLayer::uiImage): las que nombran
        // los scripts, las escenas y los prefabs del proyecto ("UI/....png"),
        // en BC7 si no pierden nitidez (loadUiTexture mide el PSNR).
        {
            const std::set<std::filesystem::path> ui_images = referencedImages(job.assets_root, cancel);
            std::error_code e;
            std::size_t ui_count = 0;
            for (const std::filesystem::path& file : ui_images) {
                if (cancel) break;
                status("Comprimiendo la interfaz: " + utf8(file.filename()));
                std::filesystem::path dds;
                const std::uint64_t key = asset::prepareExportUiTexture(file, 2048, job.assets_root, dds);
                if (key == 0 || !added.insert(key).second) continue;
                const auto size = std::filesystem::file_size(dds, e);
                if (e) continue;
                char name[48];
                std::snprintf(name, sizeof(name), "TextureCache/%016llx.dds", static_cast<unsigned long long>(key));
                job.pack.push_back(project::PackInput{dds, name});
                add_total(size);
                bytes += size;
                ++ui_count;
            }
            std::cout << "[Exportar] Imagenes de interfaz en BC7: " << ui_count << " de " << ui_images.size() << '\n';
        }
        const std::size_t count = job.pack.size();
        for (std::size_t i = 0; i < count && !cancel; ++i) {
            if (lowerExtension(job.pack[i].source) != ".crdata") continue;
            status("Comprimiendo texturas: " + utf8(job.pack[i].source.stem()));
            for (const asset::TextureData& texture : assets::AssetManager::readModelTextures(job.pack[i].source)) {
                add(texture);
            }
        }
        std::cout << "[Exportar] Texturas comprimidas: " << added.size() << " (" << (bytes >> 20) << " MB)\n";
    }
    // Despues de los lotes y de las texturas: los lotes tambien llevan niveles, y si
    // una textura recorta por alfa lo dice su version comprimida.
    if (job.ship_lods && !cancel) add_total(packGeometry(job, cancel, status));
    if (job.ship_shaders && !job.android && !cancel) add_total(packShaders(job, cancel, status));
    // Android: las texturas en ASTC 4x4 (y ETC2 de respaldo) en TextureCache/
    // con la clave que buscara el juego (MobileTextures.h). Lo convertido
    // queda en Library/Cache/MobileTextures para la proxima vez.
    if (job.android && job.mobile_texture_format > 0 && !cancel) {
        std::vector<asset::MobileFormat> formats;
        if (asset::astcEncoderAvailable()) formats.push_back(asset::MobileFormat::Astc4x4);
        if (job.mobile_texture_format >= 2 || formats.empty()) formats.push_back(asset::MobileFormat::Etc2Rgba8);
        std::unordered_set<std::string> added;
        std::uint64_t bytes = 0;
        std::size_t converted = 0;
        const auto add = [&](const asset::TextureData& texture) {
            for (const asset::MobileFormat format : formats) {
                if (cancel) return;
                std::filesystem::path file;
                const std::uint64_t key = asset::prepareMobileExportTexture(texture, job.assets_root, format, job.mobile_cache, file);
                if (key == 0) continue;
                char name[48];
                std::snprintf(name, sizeof(name), "TextureCache/%016llx%s", static_cast<unsigned long long>(key),
                              asset::mobileTextureExtension(format));
                if (!added.insert(name).second) continue;
                std::error_code e;
                const auto size = std::filesystem::file_size(file, e);
                if (e) continue;
                job.pack.push_back(project::PackInput{file, name});
                add_total(size);
                bytes += size;
                ++converted;
            }
        };
        for (std::size_t i = 0; i < job.material_textures.size() && !cancel; ++i) {
            status("Texturas de movil (" + std::to_string(i + 1) + "/" + std::to_string(job.material_textures.size()) +
                   "): " + job.material_textures[i].name);
            add(job.material_textures[i]);
        }
        const std::size_t count = job.pack.size();
        for (std::size_t i = 0; i < count && !cancel; ++i) {
            if (lowerExtension(job.pack[i].source) != ".crdata") continue;
            status("Texturas de movil: " + utf8(job.pack[i].source.stem()));
            for (const asset::TextureData& texture : assets::AssetManager::readModelTextures(job.pack[i].source)) {
                add(texture);
            }
        }
        // Las imagenes que no pasan por los modelos (interfaz, sprites,
        // terreno, VFX): las que nombran las escenas, los prefabs y los
        // scripts, con su propia clave (asset::mobileImageKey). Solo si no
        // pierden nitidez (como la interfaz en BC7): si no, RGBA8.
        std::size_t images = 0;
        std::size_t blurry = 0;
        for (const std::filesystem::path& image : referencedImages(job.assets_root, cancel)) {
            if (cancel) break;
            status("Texturas de movil (imagenes): " + utf8(image.filename()));
            for (const asset::MobileFormat format : formats) {
                std::filesystem::path file;
                double psnr = 0.0;
                const std::uint64_t key =
                    asset::prepareMobileExportImage(image, job.assets_root, format, job.mobile_cache, file, 4096, &psnr);
                if (key == 0) {
                    if (psnr > 0.0) {
                        ++blurry;
                        std::cout << "[Exportar] " << utf8(image.filename()) << " sin "
                                  << (format == asset::MobileFormat::Astc4x4 ? "ASTC" : "ETC2") << " (PSNR " << psnr
                                  << " dB < " << asset::kMinUiPsnr << "): RGBA8\n";
                    }
                    continue;
                }
                char name[48];
                std::snprintf(name, sizeof(name), "TextureCache/%016llx%s", static_cast<unsigned long long>(key),
                              asset::mobileTextureExtension(format));
                if (!added.insert(name).second) continue;
                std::error_code e;
                const auto size = std::filesystem::file_size(file, e);
                if (e) continue;
                job.pack.push_back(project::PackInput{file, name});
                add_total(size);
                bytes += size;
                ++converted;
                ++images;
            }
        }
        std::cout << "[Exportar] Texturas de movil de imagenes sueltas: " << images;
        if (blurry > 0) std::cout << " (" << blurry << " se quedan en RGBA8: perdian nitidez)";
        std::cout << '\n';
        std::cout << "[Exportar] Texturas de movil (" << (formats.front() == asset::MobileFormat::Astc4x4 ? "ASTC 4x4" : "ETC2")
                  << (formats.size() > 1 ? " + ETC2" : "") << "): " << converted << " (" << (bytes >> 20) << " MB)\n";
    }
    // Android no tiene compilador de shaders: cada .crshader va al paquete
    // tambien compilado (<archivo>.vert.spv / .frag.spv al lado).
    if (job.android && !cancel) {
        const std::filesystem::path spv_cache = job.batch_cache.parent_path() / "AndroidShaders";
        std::error_code e;
        std::filesystem::remove_all(spv_cache, e);
        const std::size_t count = job.pack.size();
        for (std::size_t i = 0; i < count; ++i) {
            if (lowerExtension(job.pack[i].source) != ".crshader") continue;
            // Con el mismo montaje que en el editor (RenderSync): domain
            // transparent sale con surface_forward.frag y, con vertex() en
            // lo opaco, tambien su sombra (<archivo>.shadow.vert.spv).
            assets::SurfaceShaderSource shader;
            assets::SurfaceShaderPrograms programs;
            std::string error;
            if (!assets::loadSurfaceShader(job.pack[i].source, shader, &error) ||
                !assets::compileSurfaceShader(shader, assets::surfaceTemplateDirectory(), programs, &error)) {
                std::cerr << "[Exportar] El shader " << job.pack[i].path << " no compila (en el movil se vera sin el): " << error
                          << '\n';
                continue;
            }
            const std::filesystem::path base = spv_cache / std::to_string(i);
            const std::filesystem::path vfile = std::filesystem::path(base).concat(".vert.spv");
            const std::filesystem::path ffile = std::filesystem::path(base).concat(".frag.spv");
            const std::filesystem::path sfile = std::filesystem::path(base).concat(".shadow.vert.spv");
            if (assets::writePrecompiledSurfaceShader(vfile, ffile, programs.vertex, programs.fragment)) {
                job.pack.push_back(project::PackInput{vfile, job.pack[i].path + ".vert.spv"});
                job.pack.push_back(project::PackInput{ffile, job.pack[i].path + ".frag.spv"});
                if (assets::writePrecompiledSurfaceShadow(sfile, programs.shadow_vertex)) {
                    job.pack.push_back(project::PackInput{sfile, job.pack[i].path + ".shadow.vert.spv"});
                }
            }
        }
    }
    // Que es cada asset del paquete, ya apuntado (AssetDatabase::setIndexFile): el juego
    // no abre todos sus archivos al empezar para saberlo.
    if (!cancel) {
        status("Indice de assets");
        constexpr std::string_view kAssets = "Assets/";
        std::vector<std::pair<std::filesystem::path, std::string>> assets;
        for (const project::PackInput& input : job.pack) {
            if (input.path.starts_with(kAssets)) assets.emplace_back(input.source, input.path.substr(kAssets.size()));
        }
        const std::filesystem::path index = job.batch_cache.parent_path() / "AssetIndex.bin";
        if (assets::AssetDatabase::writeIndex(index, assets)) {
            job.pack.push_back(project::PackInput{index, "AssetIndex.bin"});
        } else {
            std::cerr << "[Exportar] AVISO: no se pudo escribir el indice de assets (el juego los mirara al empezar)\n";
        }
    }
    if (cancel) {
        job.error = "Cancelado";
        return false;
    }
    // Los assets al paquete (siempre se rehace: es rapido y asi nunca queda viejo).
    // Videos a nivel 1: ya vienen comprimidos (H.264...); a 6 solo
    // gastarian CPU sin ganar nada.
    for (project::PackInput& input : job.pack) {
        if (video::isVideoFile(input.source)) input.level = 1;
    }
    const std::uint64_t base = job.done != nullptr ? job.done->load() : 0;
    std::string error;
    const bool ok = project::writePack(job.pack_file, job.pack, job.level, [&](std::uint64_t done, const std::string& current) {
        if (job.done != nullptr) *job.done = base + done;
        if (!current.empty()) status("Comprimiendo " + current);
        return !cancel.load();
    }, &error);
    if (!ok) {
        job.error = cancel ? std::string("Cancelado") : error;
        return false;
    }
    return true;
}

}  // namespace cramion::editor
