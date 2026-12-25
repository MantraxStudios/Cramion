// Ventana Proyecto (como la de Unity): arbol de carpetas de Assets/ y rejilla
// con los assets de la carpeta. Se importan archivos (boton, menu o soltando
// desde el Explorador), se arrastran a la escena, la jerarquia o un campo del
// Inspector, se mueven a otra carpeta arrastrandolos y se renombran/borran.
// Los assets son .crdata/.crscene con UUID: moverlos no rompe referencias.
//
// Rendimiento: nada de disco por frame. El sistema avisa de que rutas de
// Assets/ cambiaron (assets::FileWatcher) y solo esas se vuelven a leer, en un
// hilo de disco; lo editado fuera se recarga en caliente. Mover o renombrar
// en el panel reescribe las rutas que lo usaban en todo el proyecto.

#include "EditorApp.h"

#include "Dialogs.h"
#include "EditorAssetGraph.h"

#include <CramionCore/asset/FileWatcher.h>
#include <CramionCore/asset/PathReferences.h>
#include <CramionCore/cvar/CVar.h>
#include <CramionCore/jobs/JobSystem.h>
#include <CramionCore/video/VideoFiles.h>

#if defined(_WIN32)
#include <shellapi.h>
#else
#include "SystemUtil.h"

#include <cstdio>
#include <ctime>
#include <vector>
#endif

#include <imgui.h>
#include <imgui_internal.h>
#include <imgui_stdlib.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <functional>
#include <fstream>
#include <iostream>
#include <span>
#include <unordered_set>

namespace cramion::editor {

namespace {

// ecs::isBlueprint con cache por texto (la insignia "BP" se pinta cada frame y
// un Blueprint con muchos objetos es un JSON grande de leer).
bool cachedIsBlueprint(const std::string& prefab_text) {
    if (prefab_text.find("\"blueprint\"") == std::string::npos) return false;
    static std::unordered_map<std::size_t, bool> cache;
    const std::size_t key = std::hash<std::string>{}(prefab_text);
    if (const auto it = cache.find(key); it != cache.end()) return it->second;
    if (cache.size() > 512) cache.clear();
    return cache.emplace(key, ecs::isBlueprint(prefab_text)).first->second;
}

std::string lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

Icon assetIcon(assets::AssetType type) {
    switch (type) {
        case assets::AssetType::Model: return Icon::MeshRenderer;
        case assets::AssetType::Environment: return Icon::ReflectionProbe;
        case assets::AssetType::Scene: return Icon::AssetBrowser;
        case assets::AssetType::AnimatorController: return Icon::SkinnedMesh;
        case assets::AssetType::AnimationClip: return Icon::SkinnedMesh;
        case assets::AssetType::Material: return Icon::MeshRenderer;
        case assets::AssetType::Prefab: return Icon::ColliderBox;
        case assets::AssetType::RenderTexture: return Icon::Camera;
        case assets::AssetType::StateMachine: return Icon::NavMeshAgent;
        case assets::AssetType::Dialogue: return Icon::AudioSource;
        default: return Icon::AssetBrowser;
    }
}

// Imagen (miniatura) encajada en un cuadrado sin deformarla, sobre un
// damero (se ven las transparencias).
void drawThumbnailTile(ImDrawList* draw, ImTextureID texture, ImVec2 image_size, ImVec2 min, float size) {
    const ImVec2 max{min.x + size, min.y + size};
    const float cell = std::max(size / 8.0f, 4.0f);
    draw->AddRectFilled(min, max, IM_COL32(70, 70, 76, 255), size * 0.06f);
    for (float y = 0.0f; y < size; y += cell) {
        for (float x = ((static_cast<int>(y / cell) % 2) != 0 ? cell : 0.0f); x < size; x += cell * 2.0f) {
            draw->AddRectFilled(ImVec2(min.x + x, min.y + y),
                                ImVec2(std::min(min.x + x + cell, max.x), std::min(min.y + y + cell, max.y)),
                                IM_COL32(90, 90, 98, 255));
        }
    }
    const float aspect = image_size.y > 0.0f ? image_size.x / image_size.y : 1.0f;
    ImVec2 fit(size, size);
    if (aspect > 1.0f) fit.y = size / aspect;
    else fit.x = size * aspect;
    const ImVec2 a{min.x + (size - fit.x) * 0.5f, min.y + (size - fit.y) * 0.5f};
    draw->AddImage(texture, a, ImVec2(a.x + fit.x, a.y + fit.y));
    draw->AddRect(min, max, IM_COL32(0, 0, 0, 120), size * 0.06f);
}

}  // namespace

void EditorApp::refreshDatabase() {
    const auto refresh_start = std::chrono::steady_clock::now();
    ++frame_refreshes_;
    if (database_) {
        database_->refresh();
    }
    ++database_version_;  // la cache del navegador se rehara
    assetGraphRebuild();  // el grafo de dependencias tambien (en su hilo, con su cache)
    model_previews_.invalidate();  // reimportados: se vuelve a mirar su fecha
    clip_source_.reset();
    clip_source_uuid_ = {};
    syncPrefabInstances();  // un .crprefab cambiado en disco
    if (sync_) sync_->reloadSurfaceShaders();  // un .crshader editado fuera del editor
    frame_refresh_ms_ +=
        std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - refresh_start).count();
}

// --- Vigilancia de Assets/ y recarga en caliente --------------------------------
//
// El vigilante (assets::FileWatcher: ReadDirectoryChangesW en Windows, inotify
// en Linux) corre en su hilo y dice QUE rutas cambiaron, ya agrupadas (300 ms
// sin cambios, como mucho 2 s). Solo esas rutas se vuelven a leer (cabeceras y
// UUID) en un hilo de disco; al terminar, el hilo principal las aplica a la
// base de datos (rapido, sin disco) y recarga lo que cambio de contenido. Antes
// cada aviso recorria Assets/ entero en el hilo principal (miles de prefabs) y
// solo se recargaban prefabs y .crshader.

namespace {

// Fecha del original de un modelo (la mira el hilo de disco).
struct SourceStamp {
    Uuid model{};
    std::string key;
    std::filesystem::file_time_type time{};
    bool exists = false;
};

}  // namespace

struct EditorApp::AssetHotReload {
    assets::FileWatcher watcher;
    bool watching = false;
    // Rescan en marcha (hilo de disco): sus rutas y lo que avisaba el vigilante.
    jobs::JobHandle job;
    std::shared_ptr<assets::AssetScan> scan;
    std::vector<assets::FileWatcher::Change> changes;
    // Lo que llego mientras: va en el siguiente.
    std::vector<assets::FileWatcher::Change> queued;
    bool overflow = false;

    // Reimportar si cambia el original (editor.assets.AutoReimport). La
    // primera pasada, al abrir el proyecto, solo apunta las fechas (abrir no
    // reimporta nada, y abrir una escena nunca procesa assets); despues, al
    // volver el foco a la ventana (como Godot) o si el vigilante ve cambiar un
    // original que esta dentro de Assets/, un hilo de disco mira las fechas y
    // los modelos cuyo original cambio desde la ultima vez se reimportan.
    std::unordered_map<Uuid, std::filesystem::file_time_type> source_stamps;
    std::unordered_set<std::string> source_keys;  // originales conocidos (sourceKey)
    bool sources_wanted = true;   // mirar en cuanto se pueda (la primera: fechas de referencia)
    // Fechas de los originales de la sesion anterior (Library/SourceStamps.json):
    // la primera pasada sabe que original cambio con el editor cerrado.
    std::unordered_map<Uuid, std::int64_t> last_session;
    bool focused = true;
    jobs::JobHandle source_job;
    std::shared_ptr<std::vector<SourceStamp>> source_result;
};

namespace {

// Imagenes que un .crmat (o una textura perezosa) puede leer.
bool isTextureFile(const std::string& extension) {
    static const std::unordered_set<std::string> kImages = {".png", ".jpg", ".jpeg", ".tga", ".bmp", ".psd",
                                                            ".tif", ".tiff", ".dds", ".hdr", ".exr", ".gif"};
    return kImages.contains(extension);
}

// Como el Auto Refresh de Unity / Auto Reimport de UE5: un modelo cuyo
// original (FBX, glTF, OBJ...) cambio en disco se reimporta solo.
cvar::CVar<bool> g_auto_reimport("editor.assets.AutoReimport", true,
                                 "Reimportar un modelo cuando cambia su archivo original (FBX, glTF, OBJ...): se mira "
                                 "al volver a la ventana y cuando el vigilante de Assets/ lo ve cambiar",
                                 cvar::Saved);

// Lo cambiado con el editor cerrado (tanda 3.0): un original cuya fecha no
// es la de la sesion anterior se reimporta al abrir solo con esta CVar; si no,
// se avisa en la Consola (antes, abrir solo apuntaba las fechas).
cvar::CVar<bool> g_reimport_on_open("editor.assets.ReimportOnOpen", false,
                                    "Al abrir el proyecto, reimportar los modelos cuyo original (FBX, glTF, OBJ...) "
                                    "cambio con el editor cerrado (apagado: solo se avisa en la Consola)",
                                    cvar::Saved);

std::int64_t stampCount(std::filesystem::file_time_type time) {
    return static_cast<std::int64_t>(time.time_since_epoch().count());
}

std::unordered_map<Uuid, std::int64_t> loadSourceStamps(const std::filesystem::path& file) {
    std::unordered_map<Uuid, std::int64_t> out;
    std::ifstream in(file, std::ios::binary);
    if (!in) return out;
    const nlohmann::json json = nlohmann::json::parse(in, nullptr, false);
    if (!json.is_object() || !json.contains("stamps") || !json["stamps"].is_object()) return out;
    for (const auto& [key, value] : json["stamps"].items()) {
        const Uuid uuid = Uuid::parse(key);
        if (uuid.valid() && value.is_number_integer()) out.emplace(uuid, value.get<std::int64_t>());
    }
    return out;
}

void saveSourceStamps(const std::filesystem::path& file, const std::unordered_map<Uuid, std::filesystem::file_time_type>& stamps) {
    nlohmann::json list = nlohmann::json::object();
    for (const auto& [uuid, time] : stamps) list[uuid.toString()] = stampCount(time);
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    std::filesystem::path temp = file;
    temp += ".tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (!out) return;
        out << nlohmann::json{{"format", "cramion-source-stamps"}, {"stamps", std::move(list)}}.dump();
    }
    std::filesystem::rename(temp, file, ec);
    if (ec) std::filesystem::remove(temp, ec);
}

// Clave de una ruta para comparar (separadores y, en Windows, mayusculas).
std::string sourceKey(const std::filesystem::path& path) {
    std::string text = dialogs::utf8(path.lexically_normal());
    std::replace(text.begin(), text.end(), '\\', '/');
#if defined(_WIN32)
    text = lower(std::move(text));
#endif
    return text;
}

#if !defined(_WIN32)
// Papelera de freedesktop (~/.local/share/Trash, la de Nautilus, Dolphin...):
// `gio trash` si esta (sabe de otros discos); si no, se mueve a mano con su
// .trashinfo. false si alguno no se pudo (el que llama lo borra).
bool moveToTrash(const std::vector<std::filesystem::path>& paths) {
    if (const std::filesystem::path gio = sys::findInPath("gio"); !gio.empty()) {
        std::vector<std::string> argv{gio.string(), "trash", "--"};
        for (const std::filesystem::path& p : paths) argv.push_back(std::filesystem::absolute(p).string());
        std::string output;
        if (sys::runCapture(argv, output, true) == 0) return true;
    }
    std::filesystem::path data = sys::env("XDG_DATA_HOME");
    if (data.empty()) data = std::filesystem::path(sys::env("HOME")) / ".local" / "share";
    const std::filesystem::path trash = data / "Trash";
    std::error_code ec;
    std::filesystem::create_directories(trash / "files", ec);
    std::filesystem::create_directories(trash / "info", ec);
    bool all = true;
    for (const std::filesystem::path& p : paths) {
        const std::filesystem::path absolute = std::filesystem::absolute(p, ec);
        if (!std::filesystem::exists(absolute, ec)) continue;
        // Nombre libre en la papelera (nombre, nombre.2, nombre.3...).
        std::string name = absolute.filename().string();
        for (int i = 2; std::filesystem::exists(trash / "files" / name, ec) ||
                        std::filesystem::exists(trash / "info" / (name + ".trashinfo"), ec);
             ++i) {
            name = absolute.filename().string() + "." + std::to_string(i);
        }
        char date[32] = "";
        const std::time_t now = std::time(nullptr);
        std::tm local{};
        localtime_r(&now, &local);
        std::strftime(date, sizeof(date), "%Y-%m-%dT%H:%M:%S", &local);
        // La ruta va codificada como URL (RFC 2396).
        std::string encoded;
        for (const unsigned char c : absolute.string()) {
            if (std::isalnum(c) || c == '/' || c == '-' || c == '_' || c == '.' || c == '~') {
                encoded += static_cast<char>(c);
            } else {
                char hex[4];
                std::snprintf(hex, sizeof(hex), "%%%02X", c);
                encoded += hex;
            }
        }
        std::ofstream(trash / "info" / (name + ".trashinfo"))
            << "[Trash Info]\nPath=" << encoded << "\nDeletionDate=" << date << "\n";
        std::filesystem::rename(absolute, trash / "files" / name, ec);
        if (ec) {
            std::filesystem::remove(trash / "info" / (name + ".trashinfo"), ec);
            all = false;
        }
    }
    return all;
}
#endif

}  // namespace

void EditorApp::watchAssets() {
    if (!has_project_ || !database_) {
        return;
    }
    if (!hot_reload_) {
        hot_reload_ = std::make_shared<AssetHotReload>();
        hot_reload_->last_session = loadSourceStamps(project_.libraryFolder() / "SourceStamps.json");
        hot_reload_->watching = hot_reload_->watcher.start(project_.assetsFolder());
        if (!hot_reload_->watching) {
            std::cerr << "[Proyecto] No se pueden vigilar los cambios de Assets/ en este sistema: "
                         "lo editado fuera no se vera hasta refrescar\n";
        }
    }
    assetGraphFrame();  // grafo de dependencias (EditorAssetGraph.cpp)
    AssetHotReload& hot = *hot_reload_;
    // --- Originales cambiados (editor.assets.AutoReimport) ---
    {
        const bool focused = window_.focused();
        if (focused && !hot.focused) hot.sources_wanted = true;  // volvio el foco (como Godot)
        hot.focused = focused;
        if (hot.source_job && hot.source_job->done()) {
            const bool failed = hot.source_job->failed();
            hot.source_job.reset();
            const std::shared_ptr<std::vector<SourceStamp>> result = std::move(hot.source_result);
            int started = 0;
            int closed_changes = 0;  // originales cambiados con el editor cerrado (sin reimportar)
            bool stamps_changed = false;
            const std::vector<SourceStamp> none;
            for (const SourceStamp& s : (!failed && result) ? *result : none) {
                hot.source_keys.insert(s.key);
                if (!s.exists) continue;  // el original ya no esta (otro equipo, borrado): nada
                const auto it = hot.source_stamps.find(s.model);
                if (it == hot.source_stamps.end()) {
                    hot.source_stamps.emplace(s.model, s.time);  // primera vez: solo su fecha
                    stamps_changed = true;
                    // Otra fecha que en la sesion anterior: cambio con el editor cerrado.
                    const auto last = hot.last_session.find(s.model);
                    if (last != hot.last_session.end() && last->second != stampCount(s.time)) {
                        if (g_reimport_on_open.get() && !playing() && !sceneLoading()) {
                            if (startReimport(s.model)) ++started;
                        } else {
                            ++closed_changes;
                        }
                    }
                    continue;
                }
                if (it->second == s.time) continue;
                if (playing() || sceneLoading()) {
                    // Ahora no: la fecha vieja se queda y se vuelve a mirar al acabar.
                    hot.sources_wanted = true;
                    continue;
                }
                it->second = s.time;
                stamps_changed = true;
                if (startReimport(s.model)) ++started;  // con sus ajustes de importacion
            }
            if (started > 0) {
                std::cout << "[Proyecto] Original cambiado en disco: reimportando " << started << " modelo(s)\n";
            }
            if (closed_changes > 0) {
                std::cout << "[Proyecto] " << closed_changes << " original(es) de modelo cambiaron con el editor cerrado: "
                             "reimportalos (menu del Proyecto) o activa editor.assets.ReimportOnOpen\n";
            }
            hot.last_session.clear();  // solo servia para la primera pasada
            if (stamps_changed) saveSourceStamps(project_.libraryFolder() / "SourceStamps.json", hot.source_stamps);
        }
        if (hot.sources_wanted && !hot.source_job && g_auto_reimport.get() && !playing() && !sceneLoading()) {
            hot.sources_wanted = false;
            // Solo las rutas (sin disco aqui): las fechas, en un hilo de disco.
            std::vector<std::pair<Uuid, std::filesystem::path>> sources;
            for (const assets::AssetInfo& info : database_->all()) {
                if (info.type == assets::AssetType::Model && !info.path.empty() && !info.source.empty()) {
                    sources.emplace_back(info.uuid, info.source);
                }
            }
            if (!sources.empty()) {
                hot.source_result = std::make_shared<std::vector<SourceStamp>>();
                hot.source_job = jobs::scheduleIo(
                    [result = hot.source_result, sources = std::move(sources)] {
                        result->reserve(sources.size());
                        for (const auto& [uuid, path] : sources) {
                            SourceStamp s;
                            s.model = uuid;
                            s.key = sourceKey(path);
                            std::error_code ec;
                            s.time = std::filesystem::last_write_time(path, ec);
                            s.exists = !ec;
                            result->push_back(std::move(s));
                        }
                    },
                    jobs::Priority::Background, "Fechas de los originales");
            }
        }
    }
    if (hot.job) {
        if (!hot.job->done()) {
            // Mientras, lo nuevo espera su turno (no se lanzan dos a la vez).
            assets::FileWatcher::Batch batch;
            if (hot.watcher.poll(batch)) {
                hot.overflow = hot.overflow || batch.overflow;
                hot.queued.insert(hot.queued.end(), std::make_move_iterator(batch.changes.begin()),
                                  std::make_move_iterator(batch.changes.end()));
            }
            return;
        }
        hot.job.reset();
        if (!hot.overflow) applyAssetScan();
    }
    assets::FileWatcher::Batch batch;
    hot.watcher.poll(batch);
    hot.overflow = hot.overflow || batch.overflow;
    batch.changes.insert(batch.changes.begin(), std::make_move_iterator(hot.queued.begin()),
                         std::make_move_iterator(hot.queued.end()));
    hot.queued.clear();
    if (hot.overflow) {
        // Se perdieron avisos: todo otra vez (como antes) y sin recarga fina.
        hot.overflow = false;
        refreshDatabase();
        return;
    }
    if (batch.changes.empty()) return;
    // Un original de modelo dentro de Assets/ (el .fbx junto a su .crdata)
    // cambio: se miran las fechas ya, sin esperar a que vuelva el foco.
    if (!hot.source_keys.empty()) {
        for (const assets::FileWatcher::Change& change : batch.changes) {
            if (change.kind != assets::FileWatcher::Kind::Removed && hot.source_keys.contains(sourceKey(change.path))) {
                hot.sources_wanted = true;
                break;
            }
        }
    }
    std::vector<std::filesystem::path> paths;
    paths.reserve(batch.changes.size());
    for (const assets::FileWatcher::Change& change : batch.changes) paths.push_back(change.path);
    hot.changes = std::move(batch.changes);
    hot.scan = std::make_shared<assets::AssetScan>();
    hot.job = jobs::scheduleIo(
        [scan = hot.scan, root = project_.assetsFolder(), paths = std::move(paths)]() mutable {
            *scan = assets::AssetDatabase::scanPaths(root, std::move(paths));
        },
        jobs::Priority::Normal, "Rescan de Assets");
}

void EditorApp::applyAssetScan() {
    if (!hot_reload_ || !hot_reload_->scan || !database_) return;
    AssetHotReload& hot = *hot_reload_;
    const auto start = std::chrono::steady_clock::now();
    ++frame_refreshes_;
    const assets::AssetChanges changes = database_->applyScan(*hot.scan);
    hot.scan.reset();

    // Recarga por tipo de lo que cambio de contenido (o aparecio: lo que lo
    // usaba y fallaba por no estar vuelve a probar).
    int models = 0, materials = 0, clips = 0, textures = 0, others = 0;
    bool prefabs = false;
    bool clip_sources = false;
    const auto reload = [&](const Uuid& uuid, bool added) {
        const std::optional<assets::AssetInfo> info = database_->find(uuid);
        if (!info) return;
        switch (info->type) {
            case assets::AssetType::Model:
                if (sync_) sync_->reloadModel(uuid);
                if (!added) ++models;
                clip_sources = true;
                break;
            case assets::AssetType::Material:
                if (sync_) sync_->reloadMaterial(uuid, /*from_disk=*/true);
                effectsAssetChanged(uuid);  // el de la salida Malla de un efecto
                if (!added) ++materials;
                break;
            case assets::AssetType::VisualEffect:
                effectsAssetChanged(uuid);
                if (!added) ++others;
                break;
            case assets::AssetType::AnimationClip:
                if (sync_ && !added) sync_->reloadAnimationClip(uuid);
                if (!added) ++clips;
                clip_sources = true;
                break;
            case assets::AssetType::AnimatorController:
                if (sync_ && !added) sync_->reloadAnimatorController(uuid);
                if (!added) ++others;
                break;
            case assets::AssetType::MotionDatabase:
                if (sync_ && !added) sync_->reloadMotionDatabase(uuid);
                if (!added) ++others;
                break;
            case assets::AssetType::Prefab:
                prefabs = prefabs || !added;
                break;
            case assets::AssetType::BoneMask:
                // Las capas que la usan la releen (mascaras en cache por capa y
                // modelo) y la ventana Animator tambien, si no tenia cambios suyos.
                if (sync_ && !added) sync_->reloadBoneMasks();
                if (bone_mask_edit_.uuid == uuid && !bone_mask_edit_.dirty) bone_mask_edit_ = BoneMaskEdit{};
                if (!added) ++others;
                break;
            default:
                break;
        }
    };
    for (const Uuid& uuid : changes.modified) reload(uuid, false);
    for (const Uuid& uuid : changes.added) reload(uuid, true);
    // Un .crmask borrado (ya no se sabe su tipo): las capas que lo usaban
    // vuelven a su lista de huesos (la cache de mascaras se rehace sola).
    if (!changes.removed.empty() && sync_) sync_->reloadBoneMasks();

    // Archivos sin UUID: imagenes (las de los .crmat), .crshader y videos.
    bool shaders = false;
    for (const assets::FileWatcher::Change& change : hot.changes) {
        if (ecs::isClipMetaSidecar(change.path)) {
            // Eventos, curvas y secciones de los clips de un modelo editados
            // fuera (o borrados): se releen y lo que ya no este se quita.
            if (sync_) sync_->reloadClipMeta();
            ++clips;
            continue;
        }
        if (change.kind == assets::FileWatcher::Kind::Removed) continue;
        const std::string extension = lower(dialogs::utf8(change.path.extension()));
        if (isTextureFile(extension)) {
            const std::string relative = assetRelative(change.path);
            if (sync_ && sync_->reloadTextureFile(relative) > 0) ++textures;
            textures += effectsTextureChanged(relative);  // las de los efectos (VFX Graph)
        } else if (extension == assets::kSurfaceShaderExtension) {
            shaders = true;
        } else if (video::isVideoFile(change.path)) {
            video_.invalidateFile(assetRelative(change.path));
        }
    }
    // El grafo de dependencias y lo que no se recargaba (sprites, tilesets,
    // imagenes de la interfaz, capas de terreno, cielos): EditorAssetGraph.cpp.
    {
        std::vector<std::filesystem::path> all;
        std::vector<std::filesystem::path> changed;
        for (const assets::FileWatcher::Change& change : hot.changes) {
            all.push_back(change.path);
            if (change.kind != assets::FileWatcher::Kind::Removed) changed.push_back(change.path);
        }
        assetGraphChanged(all);
        assetGraphHotReload(changed);
    }
    hot.changes.clear();

    ++database_version_;  // la cache del navegador se rehara
    if (models > 0 || !changes.added.empty()) model_previews_.invalidate();
    if (clip_sources) {
        clip_source_.reset();
        clip_source_uuid_ = {};
    }
    if (prefabs) syncPrefabInstances();  // un .crprefab cambiado en disco
    if (shaders && sync_) sync_->reloadSurfaceShaders();  // compara fechas: solo los cambiados
    if (models + materials + clips + textures + others > 0) {
        std::cout << "[Proyecto] Recarga en caliente:";
        if (models > 0) std::cout << " " << models << " modelo(s)";
        if (materials > 0) std::cout << " " << materials << " material(es)";
        if (textures > 0) std::cout << " " << textures << " textura(s) en uso";
        if (clips > 0) std::cout << " " << clips << " clip(s)";
        if (others > 0) std::cout << " " << others << " controlador(es)/base(s)";
        std::cout << "\n";
    }
    frame_refresh_ms_ += std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - start).count();
}

// --- Referencias por ruta al mover o renombrar ---------------------------------

namespace {

// Visita los campos de texto de un componente y cambia las rutas movidas (el
// AudioSource, la imagen de la UI, el CppScript, el VideoPlayer, la escena
// que carga un script...). Las listas se recorren sin cambiar su tamano.
class PathRetargetVisitor final : public ecs::PropertyVisitor {
public:
    explicit PathRetargetVisitor(std::span<const assets::PathRename> renames) : renames_(renames) {}
    int changed = 0;

    bool field(const ecs::Meta&, float&, const ecs::FloatRange&) override { return false; }
    bool field(const ecs::Meta&, int&, int, int) override { return false; }
    bool field(const ecs::Meta&, bool&) override { return false; }
    bool field(const ecs::Meta&, std::string& value) override {
        if (!assets::rewritePath(value, renames_)) return false;
        ++changed;
        return true;
    }
    bool field(const ecs::Meta&, core::Vec3&, ecs::Vec3Kind) override { return false; }
    bool field(const ecs::Meta&, core::Vec2&, float) override { return false; }
    bool enumeration(const ecs::Meta&, int&, std::span<const char* const>) override { return false; }
    bool asset(const ecs::Meta&, assets::AssetRef&, assets::AssetType) override { return false; }
    bool entity(const ecs::Meta&, Uuid&) override { return false; }
    bool layerMask(const ecs::Meta&, std::uint32_t&) override { return false; }
    bool beginList(const ecs::Meta&, std::size_t&) override { return true; }

private:
    std::span<const assets::PathRename> renames_;
};

}  // namespace

void EditorApp::updatePathReferences(const std::vector<std::pair<std::filesystem::path, std::filesystem::path>>& moves) {
    if (!has_project_ || moves.empty()) return;
    const auto start = std::chrono::steady_clock::now();
    // Rutas como las guarda el editor (relativas a Assets, con '/').
    const std::filesystem::path root = project_.assetsFolder().lexically_normal();
    const auto relative = [&](const std::filesystem::path& path) -> std::string {
        const std::filesystem::path rel = path.lexically_normal().lexically_relative(root);
        if (rel.empty() || *rel.begin() == "..") return {};
        std::string text = dialogs::utf8(rel);
        std::replace(text.begin(), text.end(), '\\', '/');
        return text;
    };
    std::vector<assets::PathRename> renames;
    for (const auto& [from, to] : moves) {
        assets::PathRename rename;
        rename.from = relative(from);
        rename.to = relative(to);
        std::error_code error;
        rename.folder = std::filesystem::is_directory(to, error);
        if (rename.from.empty() || rename.to.empty() || rename.from == rename.to) continue;
        renames.push_back(std::move(rename));
    }
    if (renames.empty()) return;

    // 1) Todos los JSON del proyecto (escenas, prefabs, materiales...) en disco.
    const assets::PathRewriteReport report = assets::rewriteProjectReferences(project_.assetsFolder(), renames);

    // 2) La escena abierta, en memoria (puede tener cambios sin guardar).
    PathRetargetVisitor visitor(renames);
    const auto& types = ecs::ComponentRegistry::instance().types();
    world_.forEachDepthFirst([&](ecs::Entity e) {
        for (const ecs::ComponentType& type : types) {
            if (type.has && type.reflect && type.has(world_, e.handle())) type.reflect(world_, e.handle(), visitor);
        }
    });
    const int in_memory = visitor.changed;

    // 3) Las otras pestanas guardadas en JSON (una escena no cargada, un prefab).
    int in_tabs = 0;
    for (Workspace& ws : workspaces_) {
        if (ws.stashed) in_tabs += assets::rewritePathReferences(ws.world, renames);
    }

    // Lo que guardaban las caches por ruta.
    for (const assets::PathRename& rename : renames) video_.invalidateFile(rename.from);
    if (in_memory > 0) {
        dirty_ = true;
        commit();
    }

    const float ms = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - start).count();
    std::cout << "[Proyecto] Referencias por ruta: " << report.updated.size() << " archivo(s) actualizados ("
              << report.references << " ruta(s)) de " << report.scanned << ", " << in_memory
              << " en la escena abierta" << (in_tabs > 0 ? ", " + std::to_string(in_tabs) + " en otras pestanas" : std::string())
              << " (" << static_cast<int>(ms) << " ms)\n";
    for (const std::filesystem::path& file : report.updated) std::cout << "  " << assetRelative(file) << "\n";
    if (!report.updated.empty() || in_memory > 0 || in_tabs > 0) {
        std::string text = std::to_string(report.updated.size()) + " archivo(s) del proyecto";
        if (in_memory > 0) text += " y " + std::to_string(in_memory) + " referencia(s) de la escena abierta";
        if (in_tabs > 0) text += " (+" + std::to_string(in_tabs) + " en otras pestañas)";
        pushToast("Referencias actualizadas", text, 0);
    }
    if (!report.failed.empty()) {
        pushToast("Referencias", std::to_string(report.failed.size()) + " archivo(s) no se pudieron actualizar (ver Consola)", 2);
    }
}

// Lee del disco lo que dibuja el panel (arbol, subcarpetas y assets de la
// carpeta actual). Solo se llama si cambio la base de datos o la carpeta.
void EditorApp::rebuildBrowserCache() {
    cached_version_ = database_version_;
    cached_folder_ = current_folder_;

    folder_nodes_.clear();
    std::error_code error;
    const std::function<std::size_t(const std::filesystem::path&)> add =
        [&](const std::filesystem::path& folder) -> std::size_t {
        const std::size_t index = folder_nodes_.size();
        folder_nodes_.push_back(FolderNode{folder, dialogs::utf8(folder.filename()), {}});
        std::vector<std::filesystem::path> children;
        for (const auto& entry : std::filesystem::directory_iterator(folder, error)) {
            if (entry.is_directory(error)) children.push_back(entry.path());
        }
        std::sort(children.begin(), children.end());
        for (const std::filesystem::path& child : children) {
            const std::size_t child_index = add(child);
            folder_nodes_[index].children.push_back(child_index);
        }
        return index;
    };
    add(project_.assetsFolder());

    current_subfolders_.clear();
    current_assets_.clear();
    current_images_.clear();
    current_scripts_.clear();
    current_shaders_.clear();
    current_audio_.clear();
    current_videos_.clear();
    if (current_folder_.empty()) {
        for (const assets::AssetInfo& info : database_->all()) {
            if (info.path.empty()) current_assets_.push_back(info);
        }
    } else {
        for (const auto& entry : std::filesystem::directory_iterator(current_folder_, error)) {
            if (entry.is_directory(error)) current_subfolders_.push_back(entry.path());
        }
        std::sort(current_subfolders_.begin(), current_subfolders_.end());
        current_assets_ = database_->inFolder(current_folder_);
        for (const auto& entry : std::filesystem::directory_iterator(current_folder_, error)) {
            if (!entry.is_regular_file(error)) continue;
            if (isDecalImage(entry.path())) current_images_.push_back(entry.path());
            std::string ext = dialogs::utf8(entry.path().extension());
            std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (ext == ".cpp" || ext == ".cc" || ext == ".cxx" || ext == ".h" || ext == ".hpp") {
                current_scripts_.push_back(entry.path());
            }
            if (ext == assets::kSurfaceShaderExtension || isGraphFileExtension(ext)) current_shaders_.push_back(entry.path());
            if (audio::isAudioFile(entry.path())) current_audio_.push_back(entry.path());
            if (video::isVideoFile(entry.path())) current_videos_.push_back(entry.path());
        }
        std::sort(current_images_.begin(), current_images_.end());
        std::sort(current_scripts_.begin(), current_scripts_.end());
        std::sort(current_shaders_.begin(), current_shaders_.end());
        std::sort(current_audio_.begin(), current_audio_.end());
        std::sort(current_videos_.begin(), current_videos_.end());
    }
}

void EditorApp::createSceneAsset(const std::filesystem::path& folder) {
    std::filesystem::path path = folder / "Nueva escena.crscene";
    for (int i = 2; std::filesystem::exists(path); ++i) {
        path = folder / ("Nueva escena " + std::to_string(i) + ".crscene");
    }
    ecs::World world;
    world.setSceneName(dialogs::utf8(path.stem()));
    ecs::populateDefaultScene(world);
    std::string error;
    if (ecs::saveScene(world, path, &error)) {
        refreshDatabase();
        std::cout << "[Editor] Escena creada: " << dialogs::utf8(path.filename()) << "\n";
    } else {
        std::cerr << "[Editor] No se pudo crear la escena: " << error << "\n";
    }
}

// =============================================================================
// Navegador de contenido (como el Content Browser de Unreal)
// =============================================================================

namespace {

const ImU32& kBrand = theme::kAccent;  // seleccion (tema)

// Filtros por tipo (bits de browser_filter_).
enum BrowserFilter : std::uint32_t {
    kFilterModels = 1u << 0,
    kFilterMaterials = 1u << 1,
    kFilterTextures = 1u << 2,
    kFilterScenes = 1u << 3,
    kFilterPrefabs = 1u << 4,
    kFilterScripts = 1u << 5,
    kFilterShaders = 1u << 6,
    kFilterAudio = 1u << 7,
    kFilterSkies = 1u << 8,
    kFilterAnimation = 1u << 9,
    kFilterVideo = 1u << 10,
};
struct FilterInfo {
    std::uint32_t bit;
    const char* name;
    ImU32 color;
};
constexpr FilterInfo kFilters[] = {
    {kFilterModels, "Modelos", IM_COL32(70, 130, 210, 255)},    {kFilterMaterials, "Materiales", IM_COL32(60, 190, 110, 255)},
    {kFilterTextures, "Texturas", IM_COL32(200, 80, 140, 255)}, {kFilterScenes, "Escenas", IM_COL32(150, 95, 200, 255)},
    {kFilterPrefabs, "Prefabs", IM_COL32(95, 170, 255, 255)},    {kFilterScripts, "Scripts", IM_COL32(90, 170, 250, 255)},
    {kFilterShaders, "Shaders", IM_COL32(190, 120, 255, 255)},   {kFilterAudio, "Audio", IM_COL32(240, 170, 60, 255)},
    {kFilterSkies, "Cielos", IM_COL32(225, 140, 50, 255)},       {kFilterAnimation, "Animación", IM_COL32(40, 150, 160, 255)},
    {kFilterVideo, "Vídeo", IM_COL32(230, 90, 70, 255)},
};

using Item = EditorApp::BrowserItem;
using Kind = EditorApp::BrowserItem::Kind;

std::uint32_t categoryOf(const Item& item) {
    switch (item.kind) {
        case Kind::Folder: return 0;
        case Kind::Image: return kFilterTextures;
        case Kind::Script: return kFilterScripts;
        case Kind::Audio: return kFilterAudio;
        case Kind::Shader: return kFilterShaders;
        case Kind::Video: return kFilterVideo;
        case Kind::Asset: break;
    }
    switch (item.info.type) {
        case assets::AssetType::Model: return kFilterModels;
        case assets::AssetType::Material:
        case assets::AssetType::RenderTexture: return kFilterMaterials;
        case assets::AssetType::Scene: return kFilterScenes;
        case assets::AssetType::Prefab: return kFilterPrefabs;
        case assets::AssetType::Environment: return kFilterSkies;
        case assets::AssetType::AnimatorController:
        case assets::AssetType::AnimationClip: return kFilterAnimation;
        case assets::AssetType::StateMachine: return kFilterScripts;  // logica de juego, como los scripts
        case assets::AssetType::Dialogue: return kFilterScripts;
        default: return 0;
    }
}

ImU32 itemColor(const Item& item) {
    const std::uint32_t category = categoryOf(item);
    for (const FilterInfo& f : kFilters) {
        if (f.bit == category) return f.color;
    }
    return IM_COL32(110, 110, 115, 255);
}

Icon itemIcon(const Item& item) {
    switch (item.kind) {
        case Kind::Folder: return Icon::FolderClosed;
        case Kind::Image: return Icon::Decal;
        case Kind::Script: return Icon::AssetBrowser;
        case Kind::Audio: return Icon::AudioSource;
        case Kind::Shader: return Icon::MeshRenderer;
        case Kind::Video: return Icon::Camera;
        case Kind::Asset: break;
    }
    if (item.info.type == assets::AssetType::Prefab) return Icon::ColliderBox;
    return assetIcon(item.info.type);
}

std::string sizeText(std::uint64_t bytes) {
    char text[32];
    if (bytes >= (1ull << 30)) std::snprintf(text, sizeof(text), "%.1f GB", static_cast<double>(bytes) / (1ull << 30));
    else if (bytes >= (1ull << 20)) std::snprintf(text, sizeof(text), "%.1f MB", static_cast<double>(bytes) / (1ull << 20));
    else if (bytes >= 1024) std::snprintf(text, sizeof(text), "%.0f KB", static_cast<double>(bytes) / 1024.0);
    else std::snprintf(text, sizeof(text), "%llu B", static_cast<unsigned long long>(bytes));
    return text;
}

// Texto recortado con "..." para que quepa en `width` (hasta `lines` lineas).
std::string fitText(const std::string& text, float width, int lines) {
    if (ImGui::CalcTextSize(text.c_str()).x <= width * static_cast<float>(lines) * 0.95f) return text;
    std::string cut = text;
    while (!cut.empty() && ImGui::CalcTextSize((cut + "...").c_str()).x > width * static_cast<float>(lines) * 0.92f) {
        cut.pop_back();
        while (!cut.empty() && (static_cast<unsigned char>(cut.back()) & 0xC0) == 0x80) cut.pop_back();  // UTF-8
    }
    return cut + "...";
}

}  // namespace

void EditorApp::drawFolderNode(std::size_t index) {
    const FolderNode& node = folder_nodes_[index];
    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth |
                               ImGuiTreeNodeFlags_OpenOnDoubleClick | ImGuiTreeNodeFlags_FramePadding;
    if (node.children.empty()) flags |= ImGuiTreeNodeFlags_Leaf;
    if (node.path == current_folder_) flags |= ImGuiTreeNodeFlags_Selected;
    if (index == 0) flags |= ImGuiTreeNodeFlags_DefaultOpen;
    // La carpeta actual deja sus padres abiertos.
    if (!current_folder_.empty() && node.path != current_folder_) {
        // UTF-8 (path::string() lanza con nombres fuera de la pagina ANSI) y
        // con separador detras: "Assets/Arbol" no es padre de "Assets/Arboles".
        const std::string mine = dialogs::utf8(node.path);
        const std::string current = dialogs::utf8(current_folder_);
        if (current.size() > mine.size() && current.compare(0, mine.size(), mine) == 0 &&
            (current[mine.size()] == '\\' || current[mine.size()] == '/')) {
            ImGui::SetNextItemOpen(true, ImGuiCond_Once);
        }
    }
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(4.0f, 3.0f));
    const float label_x = ImGui::GetCursorScreenPos().x;
    const bool open = ImGui::TreeNodeEx(reinterpret_cast<void*>(index + 1), flags, "%s", "");
    ImGui::PopStyleVar();
    const ImVec2 min = ImGui::GetItemRectMin();
    const ImVec2 max = ImGui::GetItemRectMax();
    if (ImGui::IsItemVisible()) folder_drop_zones_.push_back(FolderDropZone{min.x, min.y, max.x, max.y, node.path});
    {
        // Icono de carpeta y nombre (posicion exacta, como la Jerarquia).
        const float h = max.y - min.y;
        const float x = label_x + ImGui::GetTreeNodeToLabelSpacing();
        const float icon = h - 6.0f;
        imgui_.drawIcon(ImGui::GetWindowDrawList(), open && !node.children.empty() ? Icon::FolderOpen : Icon::FolderClosed,
                        ImVec2(x, min.y + 3.0f), icon, IM_COL32(232, 194, 96, 255));
        ImGui::GetWindowDrawList()->AddText(ImVec2(x + icon + 6.0f, min.y + (h - ImGui::GetTextLineHeight()) * 0.5f),
                                            ImGui::GetColorU32(ImGuiCol_Text), index == 0 ? "Assets" : node.name.c_str());
    }
    if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) navigateTo(node.path);
    // Soltar assets o archivos en la carpeta: se mueven alli; un objeto: prefab.
    if (ImGui::BeginDragDropTarget()) {
        acceptBrowserMove(node.path);
        if (ImGui::AcceptDragDropPayload(kEntityPayload)) createPrefabs(draggedEntities(), node.path);
        ImGui::EndDragDropTarget();
    }
    // Con el indice en el ID: si no, las carpetas hermanas comparten el menu
    // y sale repetido (y ImGui avisa del ID duplicado).
    ImGui::PushID(static_cast<int>(index));
    if (ImGui::BeginPopupContextItem("folder_tree_menu")) {
        Item folder;
        folder.kind = Kind::Folder;
        folder.path = node.path;
        folder.name = node.name;
        browserItemMenu(folder);
        ImGui::EndPopup();
    }
    ImGui::PopID();
    if (open) {
        for (const std::size_t child : node.children) drawFolderNode(child);
        ImGui::TreePop();
    }
}

void EditorApp::navigateTo(const std::filesystem::path& folder) {
    if (folder == current_folder_) return;
    browser_back_.push_back(current_folder_);
    if (browser_back_.size() > 64) browser_back_.erase(browser_back_.begin());
    browser_forward_.clear();
    current_folder_ = folder;
    browser_selection_.clear();
    project_filter_.clear();
}

void EditorApp::loadBrowserFavorites() {
    browser_favorites_.clear();
    std::ifstream in(project_.settingsFolder() / "BrowserFavorites.txt", std::ios::binary);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        const std::filesystem::path folder = project_.assetsFolder() / dialogs::fromUtf8(line);
        std::error_code error;
        if (std::filesystem::is_directory(folder, error)) browser_favorites_.push_back(folder);
    }
}

void EditorApp::saveBrowserFavorites() {
    std::error_code error;
    std::filesystem::create_directories(project_.settingsFolder(), error);
    std::ofstream out(project_.settingsFolder() / "BrowserFavorites.txt", std::ios::binary | std::ios::trunc);
    for (const std::filesystem::path& folder : browser_favorites_) out << assetRelative(folder) << "\n";
}

// Lo que se ve: la carpeta actual o, con busqueda, todo el proyecto; y los
// filtros por tipo. Solo cuando cambia algo (no cada frame).
void EditorApp::buildBrowserItems() {
    browser_cached_filter_ = project_filter_;
    browser_cached_bits_ = browser_filter_;
    browser_items_.clear();
    const std::string needle = lower(project_filter_);
    const bool searching = !needle.empty();
    const auto wanted = [&](const Item& item) {
        if (browser_filter_ != 0 && (categoryOf(item) & browser_filter_) == 0) return false;
        return !searching || lower(item.name).find(needle) != std::string::npos;
    };
    const auto file_item = [](const std::filesystem::path& path, Kind kind, const char* type) {
        Item item;
        item.kind = kind;
        item.path = path;
        item.name = dialogs::utf8(path.filename());
        item.type = type;
        std::error_code error;
        item.size = std::filesystem::file_size(path, error);
        return item;
    };

    if (searching || (browser_filter_ != 0 && !current_folder_.empty())) {
        // Busqueda o filtro: todo el proyecto (como Unreal con "Search all").
        if (browser_all_loose_.empty() || cached_version_ != database_version_) {
            browser_all_loose_.clear();
            std::error_code error;
            for (auto it = std::filesystem::recursive_directory_iterator(project_.assetsFolder(), error);
                 !error && it != std::filesystem::recursive_directory_iterator(); it.increment(error)) {
                if (!it->is_regular_file(error)) continue;
                const std::filesystem::path& p = it->path();
                std::string ext = lower(dialogs::utf8(p.extension()));
                if (isDecalImage(p)) browser_all_loose_.push_back(file_item(p, Kind::Image, "Textura"));
                else if (ext == ".cpp" || ext == ".cc" || ext == ".cxx" || ext == ".h" || ext == ".hpp") {
                    browser_all_loose_.push_back(file_item(p, Kind::Script, "Script C++"));
                }
                else if (ext == assets::kSurfaceShaderExtension || isGraphFileExtension(ext)) {
                    browser_all_loose_.push_back(file_item(p, Kind::Shader, graphFileLabel(ext)));
                }
                else if (audio::isAudioFile(p)) browser_all_loose_.push_back(file_item(p, Kind::Audio, "Audio"));
                else if (video::isVideoFile(p)) browser_all_loose_.push_back(file_item(p, Kind::Video, "Vídeo"));
            }
        }
        for (const assets::AssetInfo& info : database_->all()) {
            if (info.path.empty() && !current_folder_.empty()) continue;
            Item item;
            item.kind = Kind::Asset;
            item.path = info.path;
            item.name = info.name;
            item.type = assets::assetTypeName(info.type);
            item.info = info;
            item.size = info.size_bytes;
            if (wanted(item)) browser_items_.push_back(std::move(item));
        }
        for (const Item& item : browser_all_loose_) {
            if (wanted(item)) browser_items_.push_back(item);
        }
    } else {
        for (const std::filesystem::path& folder : current_subfolders_) {
            Item item;
            item.kind = Kind::Folder;
            item.path = folder;
            item.name = dialogs::utf8(folder.filename());
            item.type = "Carpeta";
            browser_items_.push_back(std::move(item));
        }
        for (const assets::AssetInfo& info : current_assets_) {
            Item item;
            item.kind = Kind::Asset;
            item.path = info.path;
            item.name = info.name;
            item.type = assets::assetTypeName(info.type);
            item.info = info;
            item.size = info.size_bytes;
            if (wanted(item)) browser_items_.push_back(std::move(item));
        }
        for (const std::filesystem::path& p : current_images_) browser_items_.push_back(file_item(p, Kind::Image, "Textura"));
        for (const std::filesystem::path& p : current_scripts_) {
            browser_items_.push_back(file_item(p, Kind::Script, "Script C++"));
        }
        for (const std::filesystem::path& p : current_shaders_) {
            browser_items_.push_back(file_item(p, Kind::Shader, graphFileLabel(lower(dialogs::utf8(p.extension())))));
        }
        for (const std::filesystem::path& p : current_audio_) browser_items_.push_back(file_item(p, Kind::Audio, "Audio"));
        for (const std::filesystem::path& p : current_videos_) browser_items_.push_back(file_item(p, Kind::Video, "Vídeo"));
    }
    // Carpetas primero; luego por tipo y por nombre (como Unreal).
    std::stable_sort(browser_items_.begin(), browser_items_.end(), [](const Item& a, const Item& b) {
        if ((a.kind == Kind::Folder) != (b.kind == Kind::Folder)) return a.kind == Kind::Folder;
        if (a.type != b.type) return a.type < b.type;
        return lower(a.name) < lower(b.name);
    });
}

bool EditorApp::browserSelected(const BrowserItem& item) const {
    const std::string key = item.key();
    return std::find(browser_selection_.begin(), browser_selection_.end(), key) != browser_selection_.end();
}

// Clic: solo este; Ctrl: anadir/quitar; Mayus: rango desde el ultimo.
void EditorApp::browserClick(const BrowserItem& item, std::size_t index) {
    const std::string key = item.key();
    ImGuiIO& io = ImGui::GetIO();
    if (io.KeyCtrl) {
        const auto it = std::find(browser_selection_.begin(), browser_selection_.end(), key);
        if (it != browser_selection_.end()) browser_selection_.erase(it);
        else browser_selection_.push_back(key);
    } else if (io.KeyShift && !browser_selection_.empty()) {
        std::size_t anchor = index;
        for (std::size_t i = 0; i < browser_items_.size(); ++i) {
            if (browser_items_[i].key() == browser_selection_.back()) anchor = i;
        }
        browser_selection_.clear();
        for (std::size_t i = std::min(anchor, index); i <= std::max(anchor, index); ++i) {
            browser_selection_.push_back(browser_items_[i].key());
        }
    } else {
        browser_selection_ = {key};
    }
    // Un material elegido se ve y se edita en el Inspector, pero al SOLTAR
    // sin arrastrar (como Unity): si se arrastra a los objetos seleccionados
    // en la Jerarquia, el Inspector no debe cambiar ni perder esa seleccion.
    if (item.kind == Kind::Asset &&
        (item.info.type == assets::AssetType::Material || item.info.type == assets::AssetType::RenderTexture ||
         item.info.type == assets::AssetType::Model) &&
        !io.KeyCtrl && !io.KeyShift) {
        pending_inspect_material_ = item.info.uuid;
    }
}

void EditorApp::openBrowserItem(const BrowserItem& item) {
    switch (item.kind) {
        case Kind::Folder: navigateTo(item.path); return;
        case Kind::Script:
        case Kind::Shader:
            if (openGraphFile(item.path)) return;  // .crshadergraph, .crgraph, .crtileset (EditorGraphs.cpp)
            openScript(item.path);
            return;
        case Kind::Audio:
            if (audio_.previewing()) audio_.stopPreview();
            else audio_.preview(item.path);
            return;
        case Kind::Video: previewVideoFile(item.path); return;  // ventana de vista previa (EditorVideo.cpp)
        case Kind::Image:
            stamp_brush_.texture = decalImageInAssets(item.path);
            stamp_brush_.type = 0;
            stamp_mode_ = true;
            return;
        case Kind::Asset: break;
    }
    const assets::AssetInfo& info = item.info;
    switch (info.type) {
        case assets::AssetType::Scene: runOrAskToSave(PendingAction::OpenScene, info.path); break;
        // Como Unreal: doble clic en un modelo pregunta por un Blueprint de actor
        // (el modal tambien tiene "Solo ponerlo en la escena"; arrastrarlo sigue igual).
        case assets::AssetType::Model: requestNewBlueprint(info.uuid, info.type, info.name); break;
        // Como Unity: modo prefab (un Blueprint abre su pestana Blueprint).
        case assets::AssetType::Prefab: openPrefabWorkspace(info.uuid); break;
        case assets::AssetType::Environment: assignEnvironment(info.uuid); break;
        case assets::AssetType::AnimatorController: openAnimatorEditor(info.uuid); break;
        case assets::AssetType::StateMachine: openStateMachineEditor(info.uuid); break;
        case assets::AssetType::Dialogue: openDialogueEditor(info.path); break;
        case assets::AssetType::VisualEffect: openVfxEditor(info.uuid); break;
        case assets::AssetType::BehaviorTree: openBehaviorTreeEditor(info.uuid); break;
        case assets::AssetType::MotionDatabase: openMotionDatabaseEditor(info.uuid); break;
        case assets::AssetType::Material: inspected_material_ = info.uuid; break;
        case assets::AssetType::RenderTexture:
            inspected_material_ = {};
            inspected_render_texture_ = info.uuid;
            break;
        default: break;
    }
}

// Modelo con esqueleto humanoide (lo sabe su miniatura) o clip (.cranim)
// extraido de un humanoide (su cabecera).
bool EditorApp::browserItemHumanoid(const BrowserItem& item) {
    if (item.kind != Kind::Asset) return false;
    if (item.info.type == assets::AssetType::Model) return model_previews_.isHumanoid(item.info.uuid);
    if (item.info.type != assets::AssetType::AnimationClip) return false;
    std::error_code ec;
    const auto stamp = std::filesystem::last_write_time(item.info.path, ec);
    const std::string key = dialogs::utf8(item.info.path) + "|" + std::to_string(stamp.time_since_epoch().count());
    if (const auto it = clip_humanoid_.find(key); it != clip_humanoid_.end()) return it->second;
    std::ifstream in(item.info.path, std::ios::binary);
    std::string header;
    std::getline(in, header);
    const bool human = header.find("\"humanoid\":true") != std::string::npos;
    clip_humanoid_[key] = human;
    return human;
}

void EditorApp::browserDragSource(const BrowserItem& item) {
    if (!ImGui::BeginDragDropSource()) return;
    switch (item.kind) {
        case Kind::Folder: {
            const std::string path = dialogs::utf8(item.path);
            ImGui::SetDragDropPayload(kFolderPayload, path.c_str(), path.size() + 1);
            break;
        }
        case Kind::Asset: {
            const AssetPayload payload{item.info.uuid, item.info.type};
            ImGui::SetDragDropPayload(kAssetPayload, &payload, sizeof(payload));
            break;
        }
        case Kind::Image: {
            const std::string path = dialogs::utf8(item.path);
            ImGui::SetDragDropPayload(kImagePayload, path.c_str(), path.size() + 1);
            break;
        }
        case Kind::Script:
        case Kind::Audio: {
            const std::string path = dialogs::utf8(item.path);
            ImGui::SetDragDropPayload(item.kind == Kind::Script ? kScriptPayload : kAudioPayload, path.c_str(), path.size() + 1);
            break;
        }
        case Kind::Video: {
            const std::string path = dialogs::utf8(item.path);
            ImGui::SetDragDropPayload(kVideoPayload, path.c_str(), path.size() + 1);
            break;
        }
        default: break;
    }
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddRectFilled(pos, ImVec2(pos.x + 4.0f, pos.y + ImGui::GetTextLineHeight()), itemColor(item));
    ImGui::Dummy(ImVec2(6.0f, 0.0f));
    ImGui::SameLine();
    ImGui::Text("%s", item.name.c_str());
    if (browserSelected(item) && browser_selection_.size() > 1) {
        ImGui::TextDisabled("y %zu más (suéltalos en una carpeta para moverlos)", browser_selection_.size() - 1);
    } else {
        ImGui::TextDisabled("%s", item.type.c_str());
    }
    ImGui::EndDragDropSource();
}

bool EditorApp::acceptBrowserMove(const std::filesystem::path& folder) {
    if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kAssetPayload)) {
        AssetPayload asset{};
        std::memcpy(&asset, payload->Data, sizeof(asset));
        moveBrowserItems(folder, asset.uuid.toString());
        return true;
    }
    for (const char* type : {kImagePayload, kScriptPayload, kAudioPayload, kVideoPayload, kFolderPayload}) {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(type)) {
            moveBrowserItems(folder, dialogs::utf8(dialogs::fromUtf8(static_cast<const char*>(payload->Data))));
            return true;
        }
    }
    return false;
}

void EditorApp::moveBrowserItems(const std::filesystem::path& folder, const std::string& dragged_key) {
    const bool whole_selection =
        std::find(browser_selection_.begin(), browser_selection_.end(), dragged_key) != browser_selection_.end();
    std::vector<Item> items;
    for (const Item& item : browser_items_) {
        if (whole_selection ? browserSelected(item) : item.key() == dragged_key) items.push_back(item);
    }
    const std::string target = dialogs::utf8(folder.lexically_normal());
    int moved = 0;
    int skipped = 0;
    // Lo movido (de -> a): sus referencias por ruta se reescriben al final.
    std::vector<std::pair<std::filesystem::path, std::filesystem::path>> moves;
    for (const Item& item : items) {
        const std::filesystem::path from = item.kind == Kind::Asset ? item.info.path : item.path;
        if (from.empty() || from.parent_path() == folder) continue;  // integrado o ya esta ahi
        const std::filesystem::path to = folder / from.filename();
        std::error_code error;
        if (item.kind == Kind::Asset) {
            if (database_->move(item.info.uuid, to)) {
                ++moved;
                // (Con UUID, pero una escena tambien se carga por su ruta.)
                moves.emplace_back(from, to);
                blueprintMoved(item.info.uuid, from, to);  // un Blueprint se lleva su .crgraph
            } else {
                ++skipped;
            }
            continue;
        }
        if (item.kind == Kind::Folder) {
            // Una carpeta no puede ir dentro de si misma.
            const std::string self = dialogs::utf8(from.lexically_normal());
            if (target == self || (target.size() > self.size() && target.compare(0, self.size(), self) == 0 &&
                                   (target[self.size()] == '\\' || target[self.size()] == '/'))) {
                ++skipped;
                continue;
            }
        }
        if (std::filesystem::exists(to, error)) {
            std::cerr << "[Proyecto] Ya existe " << dialogs::utf8(to) << "\n";
            ++skipped;
            continue;
        }
        std::filesystem::rename(from, to, error);
        if (error) {
            std::cerr << "[Proyecto] No se pudo mover " << dialogs::utf8(from) << ": " << error.message() << "\n";
            ++skipped;
            continue;
        }
        // Su .meta al lado, si tiene.
        std::filesystem::path meta = from;
        meta += ".meta";
        if (std::filesystem::exists(meta, error)) {
            std::filesystem::path meta_to = to;
            meta_to += ".meta";
            std::filesystem::rename(meta, meta_to, error);
        }
        if (item.kind == Kind::Folder && current_folder_ == from) current_folder_ = to;
        moves.emplace_back(from, to);
        ++moved;
    }
    if (moved == 0 && skipped == 0) return;
    std::cout << "[Proyecto] " << moved << " movido(s) a " << assetRelative(folder)
              << (skipped > 0 ? " (" + std::to_string(skipped) + " no se pudieron: ya existian o es la misma carpeta)" : std::string())
              << "\n";
    browser_selection_.clear();
    // Audio, imagenes de UI, scripts, videos, texturas de los .crmat, escenas
    // por ruta...: en todo el proyecto (antes solo los VideoPlayer de la escena
    // abierta) y en la escena abierta.
    updatePathReferences(moves);
    refreshDatabase();
}

void EditorApp::browserDropTarget(const BrowserItem& item) {
    if (item.kind != Kind::Folder || !ImGui::BeginDragDropTarget()) return;
    acceptBrowserMove(item.path);
    if (ImGui::AcceptDragDropPayload(kEntityPayload)) createPrefabs(draggedEntities(), item.path);
    ImGui::EndDragDropTarget();
}

// Menu contextual de cada cosa (el de Unreal: acciones del tipo y comunes).
void EditorApp::browserItemMenu(const BrowserItem& item) {
    const auto show_in_explorer = [](const std::filesystem::path& path, bool select) {
#if defined(_WIN32)
        if (select) {
            const std::wstring args = L"/select,\"" + path.wstring() + L"\"";
            ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
        } else {
            ShellExecuteW(nullptr, L"open", path.wstring().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
#else
        if (select) {
            sys::revealInFileManager(path);
        } else {
            sys::openWithSystem(path);
        }
#endif
    };
    ImGui::TextDisabled("%s", item.type.c_str());
    ImGui::Separator();
    switch (item.kind) {
        case Kind::Folder: {
            if (ImGui::MenuItem("Abrir")) navigateTo(item.path);
            const bool favorite = std::find(browser_favorites_.begin(), browser_favorites_.end(), item.path) != browser_favorites_.end();
            if (ImGui::MenuItem(favorite ? "Quitar de favoritos" : "Añadir a favoritos")) {
                if (favorite) std::erase(browser_favorites_, item.path);
                else browser_favorites_.push_back(item.path);
                saveBrowserFavorites();
            }
            if (item.path != project_.assetsFolder()) {
                if (ImGui::MenuItem("Renombrar", "F2")) {
                    renaming_folder_ = item.path;
                    folder_rename_buffer_ = item.name;
                }
            }
            if (ImGui::MenuItem("Nueva carpeta dentro")) createFolderIn(item.path);
            if (ImGui::MenuItem("Mostrar en el Explorador")) show_in_explorer(item.path, false);
            assetMenuItems(item.path);  // Buscar referencias (EditorAssetGraph.cpp)
            if (item.path != project_.assetsFolder()) {
                ImGui::Separator();
                if (ImGui::MenuItem("Borrar", "Supr")) requestDelete({item.path});
            }
            return;
        }
        case Kind::Image: {
            if (ImGui::MenuItem("Crear material")) {
                const std::string relative = decalImageInAssets(item.path);
                if (!relative.empty()) createMaterialAsset(item.path.parent_path(), relative);
            }
            if (ImGui::MenuItem("Estampar con esta imagen")) openBrowserItem(item);
            bool any_decal = false;
            for (const ecs::Entity e : selectedEntities()) any_decal = any_decal || e.has<ecs::Decal>();
            if (ImGui::MenuItem("Asignar a los decals seleccionados", nullptr, false, any_decal)) {
                const std::string texture = decalImageInAssets(item.path);
                for (ecs::Entity e : selectedEntities()) {
                    if (ecs::Decal* d = e.tryGet<ecs::Decal>()) d->texture = texture;
                }
                commit();
            }
            break;
        }
        case Kind::Script:
        case Kind::Audio: {
            const bool is_script = item.kind == Kind::Script;
            if (is_script && ImGui::MenuItem("Editar")) openScript(item.path);
            if (!is_script && ImGui::MenuItem(audio_.previewing() ? "Parar" : "Escuchar")) openBrowserItem(item);
            if (ImGui::MenuItem("Asignar a la selección", nullptr, false, !selection_.empty())) {
                for (ecs::Entity e : selectedEntities()) {
                    if (is_script) {
                        attachScriptFile(e, assetRelative(item.path));
                    } else {
                        audio::AudioSource& a = e.has<audio::AudioSource>() ? e.get<audio::AudioSource>() : e.add<audio::AudioSource>();
                        a.clip = assetRelative(item.path);
                    }
                }
                commit();
            }
            break;
        }
        case Kind::Video: {
            if (ImGui::MenuItem("Vista previa")) previewVideoFile(item.path);
            if (ImGui::MenuItem("Crear pantalla en la escena", nullptr, false, !playing())) {
                createVideoScreen(assetRelative(item.path), false, std::nullopt);
            }
            ImGui::SetItemTooltip("Un plano con la proporción del vídeo, un VideoPlayer sobre su emisión\n"
                                  "y el sonido saliendo de la pantalla (3D).");
            if (ImGui::MenuItem("Asignar a la selección", nullptr, false, !selection_.empty())) {
                for (ecs::Entity e : selectedEntities()) assignVideoClip(e, item.path);
                commit();
            }
            if (ImGui::MenuItem("Volver a leer (miniatura y datos)")) {
                // Su cache fuera: se vuelve a abrir el video (miniatura y datos).
                const video::VideoCachePaths paths = video::videoCachePaths(videoCacheFolder(), item.path);
                std::error_code ec;
                std::filesystem::remove(paths.json, ec);
                std::filesystem::remove(paths.png, ec);
                video_info_.erase(item.path.wstring());
                video_.invalidateFile(assetRelative(item.path));
                startVideoImport({item.path});
            }
            break;
        }
        case Kind::Shader: {
            if (ImGui::MenuItem("Editar")) openScript(item.path);
            if (ImGui::MenuItem("Crear material con este shader")) {
                std::filesystem::path target = item.path.parent_path() / (item.path.stem().wstring() + L".crmat");
                for (int i = 2; std::filesystem::exists(target); ++i) {
                    target = item.path.parent_path() / (item.path.stem().wstring() + L" " + std::to_wstring(i) + L".crmat");
                }
                assets::MaterialAsset material;
                material.shader = assetRelative(item.path);
                if (assets::saveMaterial(material, target)) {
                    refreshDatabase();
                    inspected_material_ = material.uuid;
                }
            }
            break;
        }
        case Kind::Asset: {
            const assets::AssetInfo& info = item.info;
            switch (info.type) {
                case assets::AssetType::Scene:
                    if (ImGui::MenuItem("Abrir")) runOrAskToSave(PendingAction::OpenScene, info.path);
                    break;
                case assets::AssetType::Model:
                    if (ImGui::MenuItem("Poner en la escena")) instantiateAsset(info.uuid, {}, std::nullopt);
                    if (ImGui::MenuItem("Crear Blueprint de actor...", nullptr, false, !playing())) {
                        requestNewBlueprint(info.uuid, info.type, info.name);
                    }
                    ImGui::SetItemTooltip("Como Unreal: un actor con este modelo, sus componentes y su Event Graph\n"
                                          "(Assets/Blueprints). Sus copias de la escena se actualizan al guardarlo.");
                    {
                        // Todos los modelos seleccionados (si este es uno de ellos).
                        std::vector<Uuid> models;
                        if (browserSelected(item)) {
                            for (const BrowserItem& other : browser_items_) {
                                if (other.kind == Kind::Asset && other.info.type == assets::AssetType::Model &&
                                    !other.info.path.empty() && browserSelected(other)) {
                                    models.push_back(other.info.uuid);
                                }
                            }
                        }
                        if (models.empty()) models.push_back(info.uuid);
                        const std::string label = models.size() > 1
                                                      ? "Crear materiales y asignarlos (" + std::to_string(models.size()) + " modelos)"
                                                      : std::string("Crear materiales y asignarlos");
                        if (ImGui::MenuItem(label.c_str())) createModelMaterials(models);
                        ImGui::SetItemTooltip("Un material (.crmat) por cada material del modelo, en Materials/<modelo>,\n"
                                              "con sus texturas: las que trae el modelo se sacan a Textures/<modelo>\n"
                                              "(metal y rugosidad en mapas sueltos) y las que le faltan se buscan en\n"
                                              "el proyecto y junto al archivo original por el nombre del material,\n"
                                              "de la malla o del modelo (_BaseColor, _Normal, _Roughness...).\n"
                                              "Cada material va a su hueco en cada pieza: las instancias de la escena\n"
                                              "y las que pongas desde ahora ya salen con ellos. Los .crmat que ya\n"
                                              "existan no se sobrescriben.");
                    }
                    if (ImGui::MenuItem("Reimportar (combinar mallas)")) startReimport(info.uuid);
                    ImGui::SetItemTooltip("Lo vuelve a importar desde el archivo original. Si tiene muchas piezas\n"
                                          "(una palmera con cada hoja suelta) las junta por material: muchos\n"
                                          "menos objetos y mucho menos coste de CPU. Rehace sus instancias\n"
                                          "en la escena conservando posicion, materiales y Static.");
                    if (ImGui::BeginMenu("Animaciones")) {
                        drawModelAssetAnimationsMenu(info);
                        ImGui::EndMenu();
                    }
                    break;
                case assets::AssetType::Prefab: {
                    const bool is_blueprint = ecs::isBlueprint(prefabText(info.uuid));
                    if (ImGui::MenuItem(is_blueprint ? "Abrir Blueprint" : "Abrir (editar)", nullptr, false, !playing())) {
                        openPrefabWorkspace(info.uuid);  // un Blueprint va a su pestana
                    }
                    if (ImGui::MenuItem("Poner en la escena")) instantiatePrefabAsset(info.uuid, {}, std::nullopt);
                    if (!is_blueprint) {
                        if (ImGui::MenuItem("Convertir en Blueprint", nullptr, false, !playing())) {
                            convertPrefabToBlueprintAsset(info.uuid);
                        }
                        ImGui::SetItemTooltip("El mismo prefab pasa a ser un Blueprint de actor: se le anade un Event Graph\n"
                                              "(.crgraph al lado) y sus instancias lo reciben.");
                    }
                    if (ImGui::MenuItem("Crear Blueprint de actor...", nullptr, false, !playing())) {
                        requestNewBlueprint(info.uuid, info.type, info.name);
                    }
                    ImGui::SetItemTooltip("Un Blueprint nuevo (en Assets/Blueprints) con una copia de este prefab.");
                    if (ImGui::MenuItem("Crear variante", nullptr, false, !playing())) {
                        createPrefabVariantAsset(info.path.is_absolute() ? info.path : database_->root() / info.path);
                    }
                    ImGui::SetItemTooltip("Un prefab nuevo basado en este (al lado): hereda todo y guarda solo lo que cambies.\n"
                                          "Los cambios de este le llegan salvo lo que la variante sobrescriba.");
                    drawPrefabBaseMenu(info.uuid, info.path.is_absolute() ? info.path : database_->root() / info.path);
                    const std::size_t count = ecs::prefabInstances(world_, info.uuid).size();
                    if (ImGui::MenuItem(("Seleccionar instancias (" + std::to_string(count) + ")").c_str(), nullptr, false, count > 0)) {
                        selectPrefabInstances(info.uuid);
                    }
                    break;
                }
                case assets::AssetType::Environment:
                    if (ImGui::MenuItem("Usar como cielo")) assignEnvironment(info.uuid);
                    break;
                case assets::AssetType::Material:
                    if (ImGui::MenuItem("Editar")) inspected_material_ = info.uuid;
                    if (ImGui::MenuItem("Crear Blueprint de actor...", nullptr, false, !playing())) {
                        requestNewBlueprint(info.uuid, info.type, info.name);
                    }
                    ImGui::SetItemTooltip("Un Blueprint de actor con un cubo con este material.");
                    if (ImGui::MenuItem("Asignar a la selección", nullptr, false, !selection_.empty())) {
                        bool any = false;
                        for (ecs::Entity e : selectedEntities()) any = applyMaterial(e, info.uuid, -1) || any;
                        if (any) commit();
                    }
                    if (ImGui::MenuItem("Duplicar")) {
                        assets::MaterialAsset copy;
                        if (assets::loadMaterial(info.path, copy)) {
                            copy.uuid = {};
                            std::filesystem::path target = info.path.parent_path() / (info.path.stem().wstring() + L" copia.crmat");
                            for (int i = 2; std::filesystem::exists(target); ++i) {
                                target = info.path.parent_path() /
                                         (info.path.stem().wstring() + L" copia " + std::to_wstring(i) + L".crmat");
                            }
                            if (assets::saveMaterial(copy, target)) refreshDatabase();
                        }
                    }
                    break;
                case assets::AssetType::AnimatorController:
                    if (ImGui::MenuItem("Abrir en el editor Animator")) openAnimatorEditor(info.uuid);
                    if (ImGui::MenuItem("Asignar a la selección", nullptr, false, !selection_.empty())) {
                        assignAnimatorToSelection(info.uuid);
                    }
                    break;
                case assets::AssetType::StateMachine:
                    if (ImGui::MenuItem("Abrir en la ventana Máquina de estados")) openStateMachineEditor(info.uuid);
                    if (ImGui::MenuItem("Asignar a la selección", nullptr, false, !selection_.empty())) {
                        assignStateMachineToSelection(info.uuid);
                    }
                    break;
                default: break;
            }
            if (info.path.empty()) {  // integrado: sin archivo
                if (ImGui::MenuItem("Copiar UUID")) ImGui::SetClipboardText(info.uuid.toString().c_str());
                return;
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Renombrar", "F2")) {
                renaming_asset_ = info.uuid;
                asset_rename_buffer_ = info.name;
            }
            if (ImGui::MenuItem("Copiar UUID")) ImGui::SetClipboardText(info.uuid.toString().c_str());
            if (ImGui::MenuItem("Copiar ruta")) ImGui::SetClipboardText(assetRelative(info.path).c_str());
            if (ImGui::MenuItem("Mostrar en el Explorador")) show_in_explorer(info.path, true);
            assetMenuItems(info.path);  // Buscar referencias y Git LFS (EditorAssetGraph.cpp)
            ImGui::Separator();
            if (ImGui::MenuItem("Borrar", "Supr")) requestDelete({info.path});
            return;
        }
    }
    // Archivos sueltos: comunes.
    ImGui::Separator();
    if (ImGui::MenuItem("Renombrar", "F2")) {
        renaming_file_ = item.path;
        asset_rename_buffer_ = dialogs::utf8(item.path.stem());
    }
    if (ImGui::MenuItem("Copiar ruta")) ImGui::SetClipboardText(assetRelative(item.path).c_str());
    if (ImGui::MenuItem("Mostrar en el Explorador")) show_in_explorer(item.path, true);
    assetMenuItems(item.path);  // Buscar referencias y Git LFS (EditorAssetGraph.cpp)
    ImGui::Separator();
    if (ImGui::MenuItem("Borrar", "Supr")) requestDelete({item.path});
}

// Lo que se puede crear en una carpeta: "+ Añadir" del Proyecto y Assets >
// Crear (modo Unity).
void EditorApp::drawCreateAssetItems(const std::filesystem::path& folder) {
    if (ImGui::MenuItem("Carpeta")) createFolderIn(folder);
    ImGui::Separator();
    if (ImGui::MenuItem("Escena")) createSceneAsset(folder);
    if (ImGui::MenuItem("Material")) createMaterialAsset(folder);
    if (ImGui::MenuItem("Render Texture")) createRenderTextureAsset(folder);
    if (ImGui::MenuItem("Script C++")) createCppScriptAsset(folder, {});
    if (ImGui::MenuItem("Shader (GLSL)")) openScript(createShaderAsset(folder));
    if (ImGui::MenuItem("Animator")) createAnimatorAsset(folder);
    if (ImGui::MenuItem("Máscara de huesos (.crmask)")) createBoneMaskAsset(folder);
    if (ImGui::BeginMenu("Máquina de estados (IA)")) {
        if (ImGui::MenuItem("Vacía")) createStateMachineAsset(folder, false);
        if (ImGui::MenuItem("Enemigo de ejemplo")) createStateMachineAsset(folder, true);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Diálogo")) {
        if (ImGui::MenuItem("Vacío")) createDialogueAsset(folder, false);
        if (ImGui::MenuItem("Mercader de ejemplo")) createDialogueAsset(folder, true);
        ImGui::EndMenu();
    }
    drawCreateMenuExtras(folder);  // VFX, Shader Graph, Visual Script, BT, 2D...
    ImGui::Separator();
    if (ImGui::MenuItem("Prefab desde la selección", nullptr, false, !selection_.empty())) createPrefabsFromSelection(folder);
}

void EditorApp::drawProject() {
    if (!beginArea(AreaEditor::Project, &show_project_)) {
        endArea();
        return;
    }
    if (current_folder_.empty() && has_project_ && cached_version_ == ~0ull) current_folder_ = project_.assetsFolder();
    if (cached_version_ != database_version_ || cached_folder_ != current_folder_) {
        const bool version_changed = cached_version_ != database_version_;
        rebuildBrowserCache();
        if (version_changed) browser_all_loose_.clear();
        buildBrowserItems();
        if (browser_favorites_.empty() && version_changed) loadBrowserFavorites();
    } else if (browser_cached_filter_ != project_filter_ || browser_cached_bits_ != browser_filter_) {
        buildBrowserItems();
    }
    folder_drop_zones_.clear();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImGuiStyle& style = ImGui::GetStyle();

    // ------------------------------------------------------------ barra
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8.0f, 5.0f));
    if (theme::primaryButton("+ Añadir")) ImGui::OpenPopup("add_menu");  // accion principal (rojo)
    const std::filesystem::path target_folder = current_folder_.empty() ? project_.assetsFolder() : current_folder_;
    if (ImGui::BeginPopup("add_menu")) {
        drawCreateAssetItems(target_folder);
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Importar")) {
        const auto files = dialogs::openFiles(
            window_.handle(),
            L"Modelos, cielos, imagenes y audio\0*.obj;*.fbx;*.gltf;*.glb;*.dae;*.hdr;*.png;*.jpg;*.jpeg;*.tga;*.wav;*.ogg;*.mp3\0Todos\0*.*\0");
        startImport(files, target_folder);
    }
    ImGui::SetItemTooltip("Importar archivos (también: arrastrarlos desde el Explorador)");
    ImGui::SameLine();
    ImGui::TextDisabled("|");
    ImGui::SameLine();
    // Historial y subir.
    ImGui::BeginDisabled(browser_back_.empty());
    if (ImGui::ArrowButton("##back", ImGuiDir_Left) || (!browser_back_.empty() && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
                                                         ImGui::GetIO().KeyAlt && ImGui::IsKeyPressed(ImGuiKey_LeftArrow, false))) {
        browser_forward_.push_back(current_folder_);
        current_folder_ = browser_back_.back();
        browser_back_.pop_back();
        browser_selection_.clear();
    }
    ImGui::EndDisabled();
    ImGui::SameLine(0.0f, 2.0f);
    ImGui::BeginDisabled(browser_forward_.empty());
    if (ImGui::ArrowButton("##forward", ImGuiDir_Right)) {
        browser_back_.push_back(current_folder_);
        current_folder_ = browser_forward_.back();
        browser_forward_.pop_back();
        browser_selection_.clear();
    }
    ImGui::EndDisabled();
    ImGui::SameLine(0.0f, 2.0f);
    const bool can_go_up = !current_folder_.empty() && current_folder_ != project_.assetsFolder();
    ImGui::BeginDisabled(!can_go_up);
    if (ImGui::ArrowButton("##up", ImGuiDir_Up)) navigateTo(current_folder_.parent_path());
    ImGui::EndDisabled();
    ImGui::SameLine();

    // Migas: Assets > Carpeta > ...
    {
        std::vector<std::pair<std::string, std::filesystem::path>> crumbs;
        if (current_folder_.empty()) {
            crumbs.emplace_back("Integrados", std::filesystem::path{});
        } else {
            crumbs.emplace_back("Assets", project_.assetsFolder());
            std::error_code error;
            const std::filesystem::path relative = std::filesystem::relative(current_folder_, project_.assetsFolder(), error);
            std::filesystem::path walk = project_.assetsFolder();
            for (const auto& part : relative) {
                if (part == ".") continue;
                walk /= part;
                crumbs.emplace_back(dialogs::utf8(part), walk);
            }
        }
        ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(0, 0, 0, 0));
        for (std::size_t i = 0; i < crumbs.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            if (i > 0) {
                ImGui::SameLine(0.0f, 0.0f);
                ImGui::TextDisabled(">");
                ImGui::SameLine(0.0f, 0.0f);
            }
            const bool last = i + 1 == crumbs.size();
            if (last) ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(255, 255, 255, 255));
            if (ImGui::Button(crumbs[i].first.c_str()) && !crumbs[i].second.empty()) navigateTo(crumbs[i].second);
            if (last) ImGui::PopStyleColor();
            // Soltar en una miga: mover alli.
            if (!crumbs[i].second.empty()) {
                Item crumb;
                crumb.kind = Kind::Folder;
                crumb.path = crumbs[i].second;
                browserDropTarget(crumb);
            }
            ImGui::PopID();
        }
        ImGui::PopStyleColor();
    }

    // A la derecha: busqueda, filtros y vista.
    const float right_width = 230.0f + 90.0f + 36.0f;
    ImGui::SameLine(std::max(ImGui::GetCursorPosX() + 8.0f, ImGui::GetWindowContentRegionMax().x - right_width));
    ImGui::SetNextItemWidth(230.0f);
    ImGui::InputTextWithHint("##buscar", "Buscar en el proyecto...", &project_filter_);
    ImGui::SameLine();
    int active_filters = 0;
    for (const FilterInfo& f : kFilters) active_filters += (browser_filter_ & f.bit) != 0 ? 1 : 0;
    const std::string filter_label = active_filters > 0 ? "Filtros (" + std::to_string(active_filters) + ")" : "Filtros";
    if (ImGui::Button(filter_label.c_str(), ImVec2(90.0f, 0.0f))) ImGui::OpenPopup("filters");
    if (ImGui::BeginPopup("filters")) {
        for (const FilterInfo& f : kFilters) {
            bool on = (browser_filter_ & f.bit) != 0;
            const ImVec2 p = ImGui::GetCursorScreenPos();
            ImGui::GetWindowDrawList()->AddRectFilled(p, ImVec2(p.x + 4.0f, p.y + ImGui::GetFrameHeight()), f.color);
            ImGui::Dummy(ImVec2(6.0f, 0.0f));
            ImGui::SameLine();
            if (ImGui::Checkbox(f.name, &on)) browser_filter_ = on ? (browser_filter_ | f.bit) : (browser_filter_ & ~f.bit);
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Quitar filtros", nullptr, false, browser_filter_ != 0)) browser_filter_ = 0;
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("...", ImVec2(28.0f, 0.0f))) ImGui::OpenPopup("view_options");
    if (ImGui::BeginPopup("view_options")) {
        if (ImGui::RadioButton("Tarjetas", !browser_list_view_)) browser_list_view_ = false;
        if (ImGui::RadioButton("Lista", browser_list_view_)) browser_list_view_ = true;
        ImGui::SetNextItemWidth(160.0f);
        ImGui::SliderFloat("Tamaño", &icon_size_, 56.0f, 180.0f, "%.0f px");
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();

    // Chips de los filtros activos (clic = quitarlo).
    if (browser_filter_ != 0) {
        for (const FilterInfo& f : kFilters) {
            if ((browser_filter_ & f.bit) == 0) continue;
            ImGui::PushID(static_cast<int>(f.bit));
            ImGui::PushStyleColor(ImGuiCol_Button, (f.color & 0x00FFFFFFu) | 0x55000000u);
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, (f.color & 0x00FFFFFFu) | 0x88000000u);
            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 10.0f);
            if (ImGui::SmallButton((std::string(f.name) + "  x").c_str())) browser_filter_ &= ~f.bit;
            ImGui::PopStyleVar();
            ImGui::PopStyleColor(2);
            ImGui::PopID();
            ImGui::SameLine();
        }
        ImGui::NewLine();
    }
    if (!imports_.empty()) {
        // Resumen; el detalle (archivo y etapa) va en la ventana de progreso.
        const float overall = importFraction();
        char overlay[96];
        std::snprintf(overlay, sizeof(overlay), "Importando %zu de %zu  (%.0f %%)",
                      std::min(imports_done_ + 1, imports_total_), imports_total_, overall * 100.0f);
        ImGui::ProgressBar(overall, ImVec2(-1.0f, 0.0f), overlay);
    }

    // ------------------------------------------------------------ fuentes
    const float status_height = ImGui::GetFrameHeightWithSpacing();
    ImGui::BeginChild("sources", ImVec2(220.0f, -status_height), ImGuiChildFlags_ResizeX | ImGuiChildFlags_Borders);
    if (!browser_favorites_.empty() &&
        ImGui::CollapsingHeader("Favoritos", ImGuiTreeNodeFlags_DefaultOpen)) {
        theme::pushSelectionColors();
        for (std::size_t i = 0; i < browser_favorites_.size(); ++i) {
            const std::filesystem::path folder = browser_favorites_[i];
            ImGui::PushID(static_cast<int>(i) + 5000);
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const float h = ImGui::GetFrameHeight();
            if (ImGui::Selectable("##fav", folder == current_folder_, 0, ImVec2(0.0f, h))) navigateTo(folder);
            imgui_.drawIcon(ImGui::GetWindowDrawList(), Icon::FolderClosed, ImVec2(p.x + 4.0f, p.y + 3.0f), h - 6.0f,
                            IM_COL32(255, 200, 80, 255));
            ImGui::GetWindowDrawList()->AddText(ImVec2(p.x + h + 6.0f, p.y + (h - ImGui::GetTextLineHeight()) * 0.5f),
                                                ImGui::GetColorU32(ImGuiCol_Text), dialogs::utf8(folder.filename()).c_str());
            if (ImGui::BeginPopupContextItem("fav_menu")) {
                if (ImGui::MenuItem("Quitar de favoritos")) {
                    browser_favorites_.erase(browser_favorites_.begin() + static_cast<std::ptrdiff_t>(i));
                    saveBrowserFavorites();
                }
                ImGui::EndPopup();
            }
            ImGui::PopID();
        }
        ImGui::PopStyleColor(3);  // pushSelectionColors
    }
    if (ImGui::CollapsingHeader("Carpetas", ImGuiTreeNodeFlags_DefaultOpen)) {
        theme::pushSelectionColors();  // carpeta actual en rojo (tema)
        if (!folder_nodes_.empty()) drawFolderNode(0);
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float h = ImGui::GetFrameHeight();
        if (ImGui::Selectable("##builtin", current_folder_.empty(), 0, ImVec2(0.0f, h))) navigateTo({});
        imgui_.drawIcon(ImGui::GetWindowDrawList(), Icon::MeshRenderer, ImVec2(p.x + 4.0f, p.y + 3.0f), h - 6.0f,
                        IM_COL32(150, 150, 160, 255));
        ImGui::GetWindowDrawList()->AddText(ImVec2(p.x + h + 6.0f, p.y + (h - ImGui::GetTextLineHeight()) * 0.5f),
                                            ImGui::GetColorU32(ImGuiCol_TextDisabled), "Integrados (primitivas)");
        ImGui::PopStyleColor(3);  // pushSelectionColors
    }
    ImGui::EndChild();
    ImGui::SameLine();

    // ------------------------------------------------------------ contenido
    ImGui::PushStyleColor(ImGuiCol_ChildBg, theme::kBg2);
    ImGui::BeginChild("content", ImVec2(0.0f, -status_height), ImGuiChildFlags_None);
    theme::pushSelectionColors();  // filas elegidas de la vista de lista en rojo (tema)
    draw = ImGui::GetWindowDrawList();
    const std::vector<Item> items = browser_items_;  // copia: una accion puede cambiar la lista
    bool clicked_item = false;
    int id = 0;

    const auto rename_field = [&](const Item& item, float width) -> bool {
        const bool asset = item.kind == Kind::Asset && renaming_asset_.valid() && renaming_asset_ == item.info.uuid;
        const bool folder = item.kind == Kind::Folder && !renaming_folder_.empty() && renaming_folder_ == item.path;
        const bool file = item.kind != Kind::Asset && item.kind != Kind::Folder && !renaming_file_.empty() && renaming_file_ == item.path;
        if (!asset && !folder && !file) return false;
        std::string& buffer = folder ? folder_rename_buffer_ : asset_rename_buffer_;
        ImGui::SetNextItemWidth(width);
        if (!ImGui::IsAnyItemActive()) ImGui::SetKeyboardFocusHere();
        const bool done = ImGui::InputText("##rename", &buffer, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
        if (done || ImGui::IsItemDeactivated()) {
            std::error_code error;
            if (asset && !buffer.empty() && buffer != item.info.name) {
                const std::filesystem::path renamed =
                    item.info.path.parent_path() / (dialogs::fromUtf8(buffer).wstring() + item.info.path.extension().wstring());
                // Un Blueprint renombrado se lleva su .crgraph (y las rutas que lo usan).
                if (database_->move(item.info.uuid, renamed)) {
                    blueprintMoved(item.info.uuid, item.info.path, renamed);
                    updatePathReferences({{item.info.path, renamed}});
                }
                refreshDatabase();
            } else if (folder && !buffer.empty()) {
                const std::filesystem::path renamed = item.path.parent_path() / dialogs::fromUtf8(buffer);
                if (renamed != item.path && !std::filesystem::exists(renamed)) {
                    std::filesystem::rename(item.path, renamed, error);
                    if (current_folder_ == item.path) current_folder_ = renamed;
                    if (!error) updatePathReferences({{item.path, renamed}});  // todo lo de dentro
                    refreshDatabase();
                }
            } else if (file && !buffer.empty()) {
                const std::filesystem::path renamed =
                    item.path.parent_path() / (dialogs::fromUtf8(buffer).wstring() + item.path.extension().wstring());
                if (renamed != item.path && !std::filesystem::exists(renamed)) {
                    std::filesystem::rename(item.path, renamed, error);
                    if (!error) updatePathReferences({{item.path, renamed}});
                    refreshDatabase();
                }
            }
            renaming_asset_ = {};
            renaming_folder_.clear();
            renaming_file_.clear();
        }
        return true;
    };

    // Miniatura de un elemento en un cuadrado.
    const auto draw_thumbnail = [&](const Item& item, ImVec2 pos, float size) {
        const ImU32 color = itemColor(item);
        if (item.kind == Kind::Folder) {
            imgui_.drawIcon(draw, Icon::FolderClosed, ImVec2(pos.x + size * 0.1f, pos.y + size * 0.1f), size * 0.8f,
                            IM_COL32(232, 194, 96, 255));
            return;
        }
        ImVec2 thumb_size{};
        ImTextureID texture = 0;
        if (item.kind == Kind::Image) texture = imgui_.thumbnail(item.path, &thumb_size);
        // Video: la miniatura de la importacion (Library/Cache/Video).
        const VideoProbeInfo* video_info = item.kind == Kind::Video ? videoInfo(item.path) : nullptr;
        if (video_info != nullptr && !video_info->thumbnail.empty()) texture = imgui_.thumbnail(video_info->thumbnail, &thumb_size);
        if (item.kind == Kind::Asset && item.info.type == assets::AssetType::Environment && !item.info.source.empty()) {
            std::error_code error;
            if (std::filesystem::exists(item.info.source, error)) texture = imgui_.thumbnail(item.info.source, &thumb_size);
        }
        if (item.kind == Kind::Asset && item.info.type == assets::AssetType::Model) {
            if (const auto png = model_previews_.preview(item.info.uuid, item.info.path, item.info.name)) {
                texture = imgui_.thumbnail(*png, &thumb_size);
            }
        }
        if (item.kind == Kind::Asset && item.info.type == assets::AssetType::Material) {
            draw->AddRectFilled(pos, ImVec2(pos.x + size, pos.y + size), IM_COL32(30, 30, 34, 255), 3.0f);
            drawMaterialBall(draw, ImVec2(pos.x + size * 0.5f, pos.y + size * 0.5f), size * 0.38f, item.info.uuid);
        } else if (texture != 0) {
            drawThumbnailTile(draw, texture, thumb_size, pos, size);
        } else {
            draw->AddRectFilled(pos, ImVec2(pos.x + size, pos.y + size), IM_COL32(30, 30, 34, 255), 3.0f);
            const float inner = size * 0.5f;
            imgui_.drawIcon(draw, itemIcon(item), ImVec2(pos.x + (size - inner) * 0.5f, pos.y + (size - inner) * 0.5f), inner, color);
            const char* tag = item.kind == Kind::Script ? "C++"
                              : item.kind == Kind::Shader ? "GLSL" : nullptr;
            if (tag != nullptr) {
                const ImVec2 t = ImGui::CalcTextSize(tag);
                draw->AddText(ImVec2(pos.x + (size - t.x) * 0.5f, pos.y + size * 0.78f), color, tag);
            }
        }
        // Video: triangulo de reproducir y la duracion abajo a la derecha.
        if (item.kind == Kind::Video) {
            const float r = std::max(6.0f, size * 0.12f);
            const ImVec2 c(pos.x + size * 0.5f, pos.y + size * 0.5f);
            draw->AddCircleFilled(c, r * 1.25f, IM_COL32(0, 0, 0, 130), 24);
            draw->AddTriangleFilled(ImVec2(c.x - r * 0.45f, c.y - r * 0.7f), ImVec2(c.x - r * 0.45f, c.y + r * 0.7f),
                                    ImVec2(c.x + r * 0.75f, c.y), IM_COL32(245, 245, 250, 230));
            if (video_info != nullptr && video_info->duration > 0.0) {
                const int total = static_cast<int>(video_info->duration + 0.5);
                char text[24];
                if (total >= 3600) std::snprintf(text, sizeof(text), "%d:%02d:%02d", total / 3600, (total / 60) % 60, total % 60);
                else std::snprintf(text, sizeof(text), "%d:%02d", total / 60, total % 60);
                const ImVec2 t = ImGui::CalcTextSize(text);
                const ImVec2 tmax(pos.x + size - 3.0f, pos.y + size - 3.0f);
                const ImVec2 tmin(tmax.x - t.x - 6.0f, tmax.y - t.y - 2.0f);
                draw->AddRectFilled(tmin, tmax, IM_COL32(0, 0, 0, 190), 3.0f);
                draw->AddText(ImVec2(tmin.x + 3.0f, tmin.y + 1.0f), IM_COL32(240, 240, 245, 255), text);
            } else if (video_info != nullptr && video_info->failed) {
                draw->AddCircleFilled(ImVec2(pos.x + size - 8.0f, pos.y + 8.0f), 5.0f, IM_COL32(255, 80, 80, 255));
            }
        }
        // Blueprint de actor: insignia "BP" arriba a la izquierda (como Unreal).
        if (item.kind == Kind::Asset && item.info.type == assets::AssetType::Prefab &&
            cachedIsBlueprint(prefabText(item.info.uuid))) {
            const char* tag = "BP";
            const ImVec2 t = ImGui::CalcTextSize(tag);
            const ImVec2 tmin(pos.x + 3.0f, pos.y + 3.0f);
            const ImVec2 tmax(tmin.x + t.x + 8.0f, tmin.y + t.y + 2.0f);
            draw->AddRectFilled(tmin, tmax, IM_COL32(40, 100, 210, 235), 3.0f);
            draw->AddText(ImVec2(tmin.x + 4.0f, tmin.y + 1.0f), IM_COL32(240, 245, 255, 255), tag);
        }
        // Variante de prefab: su icono (la caja de la base y la suya) arriba a la derecha.
        if (item.kind == Kind::Asset && item.info.type == assets::AssetType::Prefab) {
            const float badge = std::max(12.0f, size * 0.24f);
            const ImVec2 bmin(pos.x + size - badge - 4.0f, pos.y + 4.0f);
            // (prefabStructured primero: un prefab de los de siempre no se lee mas.)
            if (prefabStructured(item.info.uuid) && cachedPrefabVariantBase(item.info.uuid, item.path).valid()) {
                draw->AddRectFilled(ImVec2(bmin.x - 2.0f, bmin.y - 2.0f), ImVec2(bmin.x + badge + 2.0f, bmin.y + badge + 2.0f),
                                    IM_COL32(12, 14, 18, 220), 3.0f);
                drawPrefabAssetIcon(draw, item.info.uuid, item.path, bmin, badge, IM_COL32(150, 200, 255, 255));
                if (ImGui::IsMouseHoveringRect(bmin, ImVec2(bmin.x + badge, bmin.y + badge))) ImGui::SetTooltip("Variante de prefab");
            }
        }
        // Shader con error: marca roja.
        if (item.kind == Kind::Shader && sync_ && !sync_->surfaceShaderError(assetRelative(item.path)).empty()) {
            draw->AddCircleFilled(ImVec2(pos.x + size - 8.0f, pos.y + 8.0f), 5.0f, IM_COL32(255, 80, 80, 255));
        }
        // Humanoide (modelo o clip): insignia con el icono de SkinnedMesh
        // abajo a la derecha; sus animaciones sirven a cualquier humanoide.
        if (browserItemHumanoid(item)) {
            const float r = std::max(7.0f, size * 0.13f);
            const ImVec2 c(pos.x + size - r - 3.0f, pos.y + size - r - 3.0f);
            draw->AddCircleFilled(c, r + 1.5f, IM_COL32(12, 14, 18, 235), 24);
            draw->AddCircle(c, r + 1.0f, theme::kYellow, 24, 1.5f);  // insignia (tema)
            const float icon = r * 1.35f;
            imgui_.drawIcon(draw, Icon::SkinnedMesh, ImVec2(c.x - icon * 0.5f, c.y - icon * 0.5f), icon,
                            IM_COL32(235, 240, 250, 255));
        }
    };

    const auto item_interaction = [&](const Item& item, std::size_t index, bool hovered) {
        if (!browser_reveal_.empty() && item.key() == browser_reveal_) {
            ImGui::SetScrollHereY(0.5f);  // "Buscar en el Proyecto": a la vista
            ImGui::SetWindowFocus();
            browser_reveal_.clear();
        }
        if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
            browserClick(item, index);
            clicked_item = true;
        }
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right) && !browserSelected(item)) {
            browser_selection_ = {item.key()};
            clicked_item = true;
        }
        if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) openBrowserItem(item);
        browserDragSource(item);
        browserDropTarget(item);
        if (ImGui::BeginPopupContextItem("item_menu")) {
            browserItemMenu(item);
            ImGui::EndPopup();
        }
        if (hovered && item.kind == Kind::Video) {
            // Datos de la importacion: resolucion, fps, duracion, codec, pistas.
            std::string details;
            if (const VideoProbeInfo* v = videoInfo(item.path); v == nullptr) {
                details = "Leyendo datos del vídeo...";
            } else if (v->failed) {
                details = "No se pudo leer: " + v->error;
            } else {
                char text[160];
                const int total = v->duration > 0.0 ? static_cast<int>(v->duration + 0.5) : -1;
                char length[32] = "directo";
                if (total >= 0) std::snprintf(length, sizeof(length), "%d:%02d", total / 60, total % 60);
                std::snprintf(text, sizeof(text), "%ux%u  ·  %.3g fps  ·  %s", v->width, v->height, v->fps, length);
                details = text;
                if (!v->codec.empty()) details += "\n" + v->codec + (v->backend.empty() ? "" : " (" + v->backend + ")");
                details += "\n" + std::to_string(v->audio_tracks) + (v->audio_tracks == 1 ? " pista de audio" : " pistas de audio");
            }
            ImGui::SetItemTooltip("%s\nVídeo  ·  %s\n%s\n%s\nDoble clic: vista previa  ·  Arrástralo a la escena: pantalla",
                                  item.name.c_str(), sizeText(item.size).c_str(), details.c_str(), assetRelative(item.path).c_str());
        } else if (hovered && item.kind != Kind::Folder) {
            ImGui::SetItemTooltip("%s\n%s%s%s", item.name.c_str(), item.type.c_str(),
                                  item.size > 0 ? ("  ·  " + sizeText(item.size)).c_str() : "",
                                  item.kind == Kind::Asset && !item.info.path.empty()
                                      ? ("\n" + assetRelative(item.info.path)).c_str()
                                      : (item.kind != Kind::Asset ? ("\n" + assetRelative(item.path)).c_str() : ""));
        }
    };

    if (browser_list_view_) {
        // --- Lista: nombre, tipo, tamano ---
        if (ImGui::BeginTable("##list", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY |
                                               ImGuiTableFlags_BordersInnerV)) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("Nombre", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("Tipo", ImGuiTableColumnFlags_WidthFixed, 120.0f);
            ImGui::TableSetupColumn("Tamaño", ImGuiTableColumnFlags_WidthFixed, 80.0f);
            ImGui::TableHeadersRow();
            ImGuiListClipper clipper;
            clipper.Begin(static_cast<int>(items.size()));
            while (clipper.Step()) {
                for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
                    const Item& item = items[static_cast<std::size_t>(row)];
                    ImGui::PushID(row);
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    const float h = ImGui::GetTextLineHeight() + 4.0f;
                    const ImVec2 p = ImGui::GetCursorScreenPos();
                    if (!rename_field(item, -1.0f)) {
                        ImGui::Selectable("##row", browserSelected(item), ImGuiSelectableFlags_SpanAllColumns |
                                                                               ImGuiSelectableFlags_AllowDoubleClick,
                                          ImVec2(0.0f, h));
                        const bool hovered = ImGui::IsItemHovered();
                        if (item.kind == Kind::Folder && ImGui::IsItemVisible()) {
                            const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
                            folder_drop_zones_.push_back(FolderDropZone{a.x, a.y, b.x, b.y, item.path});
                        }
                        item_interaction(item, static_cast<std::size_t>(row), hovered);
                        ImDrawList* row_draw = ImGui::GetWindowDrawList();
                        row_draw->AddRectFilled(p, ImVec2(p.x + 3.0f, p.y + h), itemColor(item));
                        const bool variant_icon = item.kind == Kind::Asset && item.info.type == assets::AssetType::Prefab &&
                                                  drawPrefabAssetIcon(row_draw, item.info.uuid, item.path, ImVec2(p.x + 8.0f, p.y + 2.0f),
                                                                      h - 4.0f, itemColor(item));
                        if (!variant_icon) {
                            imgui_.drawIcon(row_draw, itemIcon(item), ImVec2(p.x + 8.0f, p.y + 2.0f), h - 4.0f,
                                            item.kind == Kind::Folder ? IM_COL32(232, 194, 96, 255) : itemColor(item));
                        }
                        row_draw->AddText(ImVec2(p.x + h + 12.0f, p.y + 2.0f), ImGui::GetColorU32(ImGuiCol_Text), item.name.c_str());
                    }
                    ImGui::TableNextColumn();
                    ImGui::TextDisabled("%s", item.type.c_str());
                    ImGui::TableNextColumn();
                    if (item.size > 0) ImGui::TextDisabled("%s", sizeText(item.size).c_str());
                    ImGui::PopID();
                }
            }
            ImGui::EndTable();
        }
    } else {
        // --- Tarjetas (Unreal): miniatura, franja del color del tipo, nombre y tipo ---
        const float thumb = icon_size_;
        const float pad = 6.0f;
        const float card_w = thumb + pad * 2.0f;
        const float name_h = ImGui::GetTextLineHeight() * 2.0f + 2.0f;
        const float card_h = pad + thumb + 4.0f + name_h + ImGui::GetTextLineHeight() + pad;
        const float spacing = 8.0f;
        ImGui::SetCursorPos(ImVec2(ImGui::GetCursorPosX() + 6.0f, ImGui::GetCursorPosY() + 6.0f));
        const float avail = ImGui::GetContentRegionAvail().x;
        const int columns = std::max(1, static_cast<int>((avail + spacing) / (card_w + spacing)));
        const int rows = static_cast<int>((items.size() + static_cast<std::size_t>(columns) - 1) / static_cast<std::size_t>(columns));
        const float start_x = ImGui::GetCursorPosX();
        ImGuiListClipper clipper;
        clipper.Begin(rows, card_h + spacing);
        while (clipper.Step()) {
            for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
                for (int column = 0; column < columns; ++column) {
                    const std::size_t index = static_cast<std::size_t>(row * columns + column);
                    if (index >= items.size()) break;
                    const Item& item = items[index];
                    ImGui::PushID(id++ + row * 1000);
                    if (column > 0) ImGui::SameLine(0.0f, spacing);
                    else ImGui::SetCursorPosX(start_x);
                    const ImVec2 pos = ImGui::GetCursorScreenPos();
                    ImGui::InvisibleButton("##card", ImVec2(card_w, card_h));
                    const bool hovered = ImGui::IsItemHovered();
                    const bool selected = browserSelected(item);
                    if (item.kind == Kind::Folder && ImGui::IsItemVisible()) {
                        folder_drop_zones_.push_back(FolderDropZone{pos.x, pos.y, pos.x + card_w, pos.y + card_h, item.path});
                    }
                    item_interaction(item, index, hovered);

                    // Fondo de la tarjeta (las carpetas, sin tarjeta, como Unreal).
                    const ImVec2 end(pos.x + card_w, pos.y + card_h);
                    if (item.kind != Kind::Folder) {
                        draw->AddRectFilled(pos, end, hovered ? IM_COL32(52, 52, 60, 255) : IM_COL32(40, 40, 46, 255), 5.0f);
                    } else if (hovered) {
                        draw->AddRectFilled(pos, end, IM_COL32(255, 255, 255, 16), 5.0f);
                    }
                    if (selected) {
                        draw->AddRectFilled(pos, end, (kBrand & 0x00FFFFFFu) | 0x30000000u, 5.0f);
                        draw->AddRect(pos, end, kBrand, 5.0f, 0, 2.0f);
                    }
                    const ImVec2 thumb_pos(pos.x + pad, pos.y + pad);
                    draw_thumbnail(item, thumb_pos, thumb);
                    // Franja del color del tipo bajo la miniatura.
                    if (item.kind != Kind::Folder) {
                        draw->AddRectFilled(ImVec2(pos.x, thumb_pos.y + thumb + 1.0f), ImVec2(end.x, thumb_pos.y + thumb + 4.0f),
                                            itemColor(item));
                    }
                    // Nombre (2 lineas) y tipo.
                    const ImVec2 text_pos(pos.x + pad, thumb_pos.y + thumb + 6.0f);
                    ImGui::SetCursorScreenPos(text_pos);
                    if (!rename_field(item, thumb)) {
                        const std::string name = fitText(item.name, thumb, 2);
                        const ImVec4 clip(pos.x + pad, text_pos.y, end.x - pad, text_pos.y + name_h);
                        draw->AddText(ImGui::GetFont(), ImGui::GetFontSize(), text_pos, ImGui::GetColorU32(ImGuiCol_Text),
                                      name.c_str(), nullptr, thumb, &clip);
                        if (item.kind != Kind::Folder) {
                            draw->AddText(ImVec2(text_pos.x, text_pos.y + name_h), ImGui::GetColorU32(ImGuiCol_TextDisabled),
                                          item.type.c_str());
                        }
                    }
                    ImGui::SetCursorScreenPos(pos);
                    ImGui::Dummy(ImVec2(card_w, card_h));
                    ImGui::PopID();
                }
            }
        }
    }

    if (items.empty()) {
        ImGui::SetCursorPos(ImVec2(20.0f, 20.0f));
        if (!project_filter_.empty() || browser_filter_ != 0) {
            ImGui::TextDisabled("Nada coincide con la búsqueda o los filtros.");
        } else if (!current_folder_.empty()) {
            ImGui::TextDisabled("Carpeta vacía.\nArrastra aquí archivos desde el Explorador (FBX, OBJ, glTF, HDR, imágenes, audio)\n"
                                "o usa Importar. Clic derecho: crear.");
        }
    }

    // Fondo: soltar un objeto de la Jerarquia = prefab aqui; clic = deseleccionar.
    if (ImGui::BeginDragDropTargetCustom(ImGui::GetCurrentWindow()->InnerRect, ImGui::GetID("##content_drop"))) {
        if (ImGui::AcceptDragDropPayload(kEntityPayload)) createPrefabs(draggedEntities(), target_folder);
        ImGui::EndDragDropTarget();
    }
    if (ImGui::IsWindowHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !clicked_item && !ImGui::IsAnyItemHovered()) {
        browser_selection_.clear();
    }
    if (!current_folder_.empty() &&
        ImGui::BeginPopupContextWindow("content_menu", ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems)) {
        if (ImGui::MenuItem("Nueva carpeta")) createFolderIn(target_folder);
        if (ImGui::BeginMenu("Crear")) {
            if (ImGui::MenuItem("Escena")) createSceneAsset(target_folder);
            if (ImGui::MenuItem("Material")) createMaterialAsset(target_folder);
            if (ImGui::MenuItem("Render Texture")) createRenderTextureAsset(target_folder);
            if (ImGui::MenuItem("Script C++")) createCppScriptAsset(target_folder, {});
            if (ImGui::MenuItem("Shader (GLSL)")) openScript(createShaderAsset(target_folder));
            if (ImGui::MenuItem("Animator")) createAnimatorAsset(target_folder);
            if (ImGui::MenuItem("Máscara de huesos (.crmask)")) createBoneMaskAsset(target_folder);
            if (ImGui::MenuItem("Blueprint de actor vacío", nullptr, false, !playing())) {
                requestNewBlueprint({}, assets::AssetType::Unknown, {}, dialogs::fromUtf8(assetRelative(target_folder)));
            }
            if (ImGui::BeginMenu("Máquina de estados (IA)")) {
                if (ImGui::MenuItem("Vacía")) createStateMachineAsset(target_folder, false);
                if (ImGui::MenuItem("Enemigo de ejemplo")) createStateMachineAsset(target_folder, true);
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu("Diálogo")) {
                if (ImGui::MenuItem("Vacío")) createDialogueAsset(target_folder, false);
                if (ImGui::MenuItem("Mercader de ejemplo")) createDialogueAsset(target_folder, true);
                ImGui::EndMenu();
            }
            drawCreateMenuExtras(target_folder);  // VFX, Shader Graph, Visual Script, BT, 2D...
            ImGui::EndMenu();
        }
        if (ImGui::MenuItem("Importar...")) {
            const auto files = dialogs::openFiles(
                window_.handle(), L"Modelos y cielos (*.obj;*.fbx;*.gltf;*.glb;*.dae;*.hdr)\0*.obj;*.fbx;*.gltf;*.glb;*.dae;*.hdr\0Todos\0*.*\0");
            startImport(files, target_folder);
        }
        bool auto_reimport = g_auto_reimport.get();
        if (ImGui::MenuItem("Reimportar al cambiar el original", nullptr, &auto_reimport)) {
            g_auto_reimport.set(auto_reimport);
            if (auto_reimport && hot_reload_) hot_reload_->sources_wanted = true;
        }
        ImGui::SetItemTooltip("Como el Auto Refresh de Unity: si el FBX/glTF/OBJ del que se importo un modelo\n"
                              "cambia en disco, el modelo se reimporta solo (con sus ajustes) y sus instancias\n"
                              "se rehacen. Se mira al volver a la ventana del editor y, si el original esta\n"
                              "dentro de Assets/, en cuanto se guarda. Nunca en Play ni al abrir una escena.");
        ImGui::Separator();
        const bool favorite = std::find(browser_favorites_.begin(), browser_favorites_.end(), current_folder_) != browser_favorites_.end();
        if (ImGui::MenuItem(favorite ? "Quitar carpeta de favoritos" : "Añadir carpeta a favoritos")) {
            if (favorite) std::erase(browser_favorites_, current_folder_);
            else browser_favorites_.push_back(current_folder_);
            saveBrowserFavorites();
        }
        if (ImGui::MenuItem("Mostrar en el Explorador")) {
#if defined(_WIN32)
            ShellExecuteW(nullptr, L"open", current_folder_.wstring().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#else
            sys::openWithSystem(current_folder_);
#endif
        }
        ImGui::EndPopup();
    }

    // Atajos (con el navegador enfocado).
    if (ImGui::IsWindowFocused() && !ImGui::GetIO().WantTextInput) {
        const Item* single = nullptr;
        for (const Item& item : items) {
            if (browser_selection_.size() == 1 && item.key() == browser_selection_.front()) single = &item;
        }
        if (single != nullptr && ImGui::IsKeyPressed(ImGuiKey_Enter, false)) openBrowserItem(*single);
        if (single != nullptr && ImGui::IsKeyPressed(ImGuiKey_F2, false)) {
            if (single->kind == Kind::Asset && !single->info.path.empty()) {
                renaming_asset_ = single->info.uuid;
                asset_rename_buffer_ = single->info.name;
            } else if (single->kind == Kind::Folder) {
                renaming_folder_ = single->path;
                folder_rename_buffer_ = single->name;
            } else if (single->kind != Kind::Asset) {
                renaming_file_ = single->path;
                asset_rename_buffer_ = dialogs::utf8(single->path.stem());
            }
        }
        if (!browser_selection_.empty() && ImGui::IsKeyPressed(ImGuiKey_Delete, false) && !ImGui::GetIO().WantTextInput) {
            std::vector<std::filesystem::path> paths;
            for (const Item& item : items) {
                if (std::find(browser_selection_.begin(), browser_selection_.end(), item.key()) == browser_selection_.end()) continue;
                const std::filesystem::path p = item.kind == Kind::Asset ? item.info.path : item.path;
                if (!p.empty() && p != project_.assetsFolder()) paths.push_back(p);
            }
            requestDelete(std::move(paths));
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Backspace, false) && can_go_up) navigateTo(current_folder_.parent_path());
        if (ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_A, false)) {
            browser_selection_.clear();
            for (const Item& item : items) browser_selection_.push_back(item.key());
        }
    }
    ImGui::PopStyleColor(3);  // pushSelectionColors
    ImGui::EndChild();
    ImGui::PopStyleColor();

    // ------------------------------------------------------------ estado
    std::string status = std::to_string(items.size()) + " elementos";
    if (!browser_selection_.empty()) status += "  ·  " + std::to_string(browser_selection_.size()) + " seleccionado(s)";
    if (!project_filter_.empty() || (browser_filter_ != 0 && !current_folder_.empty())) status += "  ·  en todo el proyecto";
    ImGui::TextDisabled("%s", status.c_str());
    (void)style;
    endArea();
}

// -----------------------------------------------------------------------------
// Borrar (Proyecto y explorador de scripts): a la Papelera de reciclaje
// -----------------------------------------------------------------------------

namespace {

bool insidePath(const std::filesystem::path& file, const std::filesystem::path& folder) {
    if (file == folder) return true;
    const std::filesystem::path rel = file.lexically_normal().lexically_relative(folder.lexically_normal());
    return !rel.empty() && rel.native()[0] != L'.';
}

}  // namespace

void EditorApp::revealInProject(const std::filesystem::path& path) {
    std::error_code ec;
    const bool folder = std::filesystem::is_directory(path, ec);
    // Una carpeta se abre; un archivo se ensena dentro de la suya.
    if (folder) {
        navigateTo(path);
        browser_selection_.clear();
    } else {
        navigateTo(path.parent_path());
        std::string key = dialogs::utf8(path);
        if (database_) {
            for (const assets::AssetInfo& info : database_->all()) {
                if (info.path == path && info.uuid.valid()) key = info.uuid.toString();
            }
        }
        browser_selection_ = {key};
        browser_reveal_ = key;
    }
    project_filter_.clear();  // con una busqueda puesta no se veria
    show_project_ = true;
    requestWorkspace(0);
}

void EditorApp::requestDelete(std::vector<std::filesystem::path> paths) {
    std::vector<std::filesystem::path> clean;
    for (std::filesystem::path& p : paths) {
        if (p.empty() || p == project_.assetsFolder()) continue;
        if (std::find(clean.begin(), clean.end(), p) == clean.end()) clean.push_back(std::move(p));
    }
    if (clean.empty()) return;
    pending_delete_paths_ = std::move(clean);
    delete_companions_ = true;
}

void EditorApp::deletePaths(const std::vector<std::filesystem::path>& paths) {
    if (paths.empty()) return;
    const auto affected = [&](const std::filesystem::path& file) {
        return std::any_of(paths.begin(), paths.end(), [&](const std::filesystem::path& p) { return insidePath(file, p); });
    };
    // Sus pestanas de script se cierran sin guardar (se borran).
    for (std::size_t i = script_tabs_.size(); i-- > 0;) {
        if (!affected(script_tabs_[i].path)) continue;
        if (script_tabs_[i].cpp) clangd_.close(script_tabs_[i].path);
        script_tabs_.erase(script_tabs_.begin() + static_cast<std::ptrdiff_t>(i));
    }
    active_script_tab_ = std::min(active_script_tab_, static_cast<int>(script_tabs_.size()) - 1);
    if (script_tabs_.empty()) show_script_editor_ = false;
    syncScriptWorkspaces();
    // Los assets cargados se sueltan antes.
    if (database_ && asset_manager_) {
        for (const assets::AssetInfo& info : database_->all()) {
            if (!info.path.empty() && affected(info.path)) asset_manager_->unload(info.uuid);
        }
    }
    // A la Papelera (se puede recuperar); si no se puede, se borra.
#if defined(_WIN32)
    std::wstring list;
    for (const std::filesystem::path& p : paths) {
        list += std::filesystem::absolute(p).wstring();
        list.push_back(L'\0');
    }
    list.push_back(L'\0');
    SHFILEOPSTRUCTW op{};
    op.wFunc = FO_DELETE;
    op.pFrom = list.c_str();
    op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT;
    const int result = SHFileOperationW(&op);
#else
    const int result = moveToTrash(paths) ? 0 : 1;
#endif
    int removed = 0;
    for (const std::filesystem::path& p : paths) {
        std::error_code ec;
        if (result != 0 && std::filesystem::exists(p, ec)) std::filesystem::remove_all(p, ec);
        if (!std::filesystem::exists(p, ec)) {
            ++removed;
            std::cout << "[Editor] Borrado (a la Papelera): " << assetRelative(p) << std::endl;
        } else {
            std::cerr << "[Editor] No se pudo borrar " << assetRelative(p) << " (¿abierto en otro programa?)" << std::endl;
        }
    }
    (void)removed;
    if (!current_folder_.empty() && affected(current_folder_)) current_folder_ = paths.front().parent_path();
    browser_selection_.clear();
    file_tree_time_ = -10.0;  // el arbol del explorador de scripts
    cpp_last_check_ = -10.0;  // si era un .cpp, se compila sin el
    refreshDatabase();        // el navegador se rehace (antes no se veia el cambio)
}

void EditorApp::drawDeleteModal() {
    if (!pending_delete_paths_.empty() && !ImGui::IsPopupOpen("Borrar")) ImGui::OpenPopup("Borrar");
    if (!ImGui::BeginPopupModal("Borrar", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    const std::vector<std::filesystem::path>& paths = pending_delete_paths_;
    if (paths.size() == 1) {
        ImGui::Text("¿Borrar \"%s\"?", assetRelative(paths.front()).c_str());
    } else {
        ImGui::Text("¿Borrar estos %zu elementos?", paths.size());
    }
    for (std::size_t i = 0; i < paths.size() && i < 10; ++i) {
        if (paths.size() > 1) ImGui::BulletText("%s", assetRelative(paths[i]).c_str());
    }
    if (paths.size() > 10) ImGui::TextDisabled("... y %zu mas", paths.size() - 10);
    // Lo que se calcula una vez al pedirlo (antes se recorrian las carpetas en
    // cada frame): archivos de dentro, sus .h/.cpp y quien de fuera los usa.
    const DeletePlan& plan = deletePlan();
    if (plan.files_inside > 0) ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.35f, 1.0f), "Con %zu archivos dentro.", plan.files_inside);
    // El .h de un .cpp (o el .cpp de un .h).
    const std::vector<std::filesystem::path> companions = plan.companions;
    if (!companions.empty()) {
        const std::string label = companions.size() == 1 ? "Borrar también " + dialogs::utf8(companions.front().filename())
                                                         : "Borrar también sus " + std::to_string(companions.size()) + " .h/.cpp";
        ImGui::Checkbox(label.c_str(), &delete_companions_);
    }
    // Quien de fuera lo usa (grafo de dependencias): sus referencias se romperian.
    const std::vector<assets::ExternalReference> references =
        delete_companions_ && !companions.empty() ? plan.with_companions : plan.references;
    bool show_references = false;
    if (!references.empty()) {
        ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.35f, 1.0f), "Lo usan %zu referencia(s) de fuera: se romperán.",
                           references.size());
        for (std::size_t i = 0; i < references.size() && i < 8; ++i) {
            const assets::ExternalReference& r = references[i];
            ImGui::BulletText("%s  usa  %s  (%s)", r.user.c_str(), r.target.c_str(), assets::dependencyKindName(r.kind));
        }
        if (references.size() > 8) ImGui::TextDisabled("... y %zu mas", references.size() - 8);
        show_references = ImGui::SmallButton("Cancelar y ver las referencias");
    } else if (!plan.graph_ready) {
        ImGui::TextDisabled("(Aún se está mirando qué usa el proyecto: no se sabe si algo lo usa.)");
    }
    ImGui::TextDisabled("Va a la Papelera de reciclaje (se puede recuperar).");
    ImGui::Spacing();
    ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(170, 45, 45, 255));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, IM_COL32(200, 60, 60, 255));
    // Con referencias, Intro no borra: hay que pulsar "Borrar igualmente".
    const bool referenced = !references.empty();
    const bool confirm = ImGui::Button(referenced ? "Borrar igualmente" : "Borrar", ImVec2(referenced ? 160.0f : 120.0f, 0.0f)) ||
                         (!referenced && ImGui::IsKeyPressed(ImGuiKey_Enter, false));
    ImGui::PopStyleColor(2);
    ImGui::SameLine();
    const bool cancel = ImGui::Button("Cancelar", ImVec2(120.0f, 0.0f)) || ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    if (confirm) {
        std::vector<std::filesystem::path> all = paths;
        if (delete_companions_) all.insert(all.end(), companions.begin(), companions.end());
        pending_delete_paths_.clear();
        ImGui::CloseCurrentPopup();
        deletePaths(all);
    } else if (cancel || show_references) {
        if (show_references && !paths.empty()) openAssetReferences(paths.front());
        pending_delete_paths_.clear();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

}  // namespace cramion::editor
