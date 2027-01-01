// Grafo de dependencias de los assets en el editor (tanda 3.0, "v3-assets"),
// como el Reference Viewer de UE5 o las dependencias de Unity:
//
//   - se construye en un hilo de disco al abrir el proyecto, con la cache
//     Library/AssetDependencies.json (solo se leen los archivos con otra
//     fecha o tamano), y se pone al dia con las rutas que avisa el vigilante
//     de Assets/ (sobre una copia, en el hilo; el principal la cambia entera);
//   - lo que cambio con el editor cerrado se cuenta al abrir (Consola y
//     ventana Referencias de assets);
//   - Buscar referencias (menu del Proyecto): quien lo usa y que usa;
//   - Borrar: si alguien de fuera usa lo que se borra, la lista y "Borrar
//     igualmente" (la ventana ya no recorre las carpetas en cada frame);
//   - exportar solo lo usado (BuildConfig::export_only_used, apagado por
//     defecto) con su informe;
//   - recarga en caliente de lo que faltaba: sprites y tilesets, imagenes de
//     la interfaz del juego, capas de terreno y cielos HDR;
//   - bloqueos de Git LFS (git lfs lock/unlock) en el menu del Proyecto;
//   - herramientas MCP asset_dependencies y asset_references.

#include "EditorAssetGraph.h"

#include "EditorApp.h"

#include "Dialogs.h"
#include "SystemUtil.h"

#include <imgui.h>
#include <imgui_stdlib.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <unordered_set>

namespace cramion::editor {

using nlohmann::json;

namespace {

double nowSeconds() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::string lowerText(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

std::string extensionOf(const std::string& relative) {
    const std::size_t slash = relative.find_last_of('/');
    const std::size_t dot = relative.find_last_of('.');
    if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) return {};
    return lowerText(relative.substr(dot));
}

std::string megabytes(std::uint64_t bytes) {
    char text[32];
    if (bytes < 1024 * 1024) std::snprintf(text, sizeof(text), "%.1f KB", static_cast<double>(bytes) / 1024.0);
    else std::snprintf(text, sizeof(text), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    return text;
}

std::string trimmed(std::string text) {
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' ')) text.pop_back();
    while (!text.empty() && (text.front() == ' ' || text.front() == '\n')) text.erase(text.begin());
    return text;
}

// Una referencia para la interfaz: "Escenas/Nivel1.crscene  (uuid)".
std::string edgeLabel(const assets::AssetDependency& d) {
    std::string label = d.path + "  (" + assets::dependencyKindName(d.kind);
    if (d.kind == assets::DependencyKind::Name || d.kind == assets::DependencyKind::Code) label += ", heuristica";
    return label + ")";
}

// Las raices de "exportar solo lo usado" de una configuracion (la vista previa
// y la exportacion, iguales): sus escenas y su lista, la escena inicial (la de
// la configuracion, si no la del proyecto y si no la abierta, como
// startExport) y los ajustes del proyecto.
assets::ExportRoots exportRoots(const BuildConfig& config, const project::ProjectInfo& project,
                                const assets::AssetDatabase* database, const std::filesystem::path& open_scene) {
    assets::ExportRoots roots;
    roots.scenes = config.build_scenes;
    roots.always = config.always_include;
    std::filesystem::path first_scene = open_scene;
    if (database != nullptr) {
        for (const Uuid& uuid : {project.startup_scene, Uuid::parse(config.startup_scene)}) {
            if (!uuid.valid()) continue;
            if (const auto info = database->find(uuid); info && !info->path.empty()) first_scene = info->path;
        }
    }
    // (Absoluta: selectUsedAssets la pasa a relativa.)
    if (!first_scene.empty()) roots.always.push_back(dialogs::utf8(first_scene));
    // Los ajustes que lee el juego (iconos de la interfaz tactil, fuentes,
    // escena inicial...); no los del editor que nombran todo el proyecto
    // (BuildConfigs.json, ModelMaterials.json...: exportSettingsFiles).
    roots.settings_files = assets::exportSettingsFiles(project.settingsFolder(), project.file);
    return roots;
}

// Salida de `git lfs locks --json`.
std::vector<AssetGraphState::LfsLock> parseLocks(const std::string& output) {
    std::vector<AssetGraphState::LfsLock> locks;
    const std::size_t start = output.find('[');
    if (start == std::string::npos) return locks;
    const json list = json::parse(output.substr(start), nullptr, false);
    if (!list.is_array()) return locks;
    for (const json& entry : list) {
        if (!entry.is_object() || !entry.contains("path") || !entry["path"].is_string()) continue;
        AssetGraphState::LfsLock lock;
        lock.path = entry["path"].get<std::string>();
        std::replace(lock.path.begin(), lock.path.end(), '\\', '/');
        if (entry.contains("id") && entry["id"].is_string()) lock.id = entry["id"].get<std::string>();
        // (value() lanzaria con un "name": null de algun servidor, en el hilo principal.)
        if (entry.contains("owner") && entry["owner"].is_object()) {
            const json& owner = entry["owner"];
            if (owner.contains("name") && owner["name"].is_string()) lock.owner = owner["name"].get<std::string>();
        }
        locks.push_back(std::move(lock));
    }
    return locks;
}

bool futureReady(const std::future<AssetGraphState::LfsResult>& f) {
    return f.valid() && f.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
}

}  // namespace

// --- Ciclo de vida -------------------------------------------------------------

AssetGraphState& EditorApp::assetGraphState() {
    const std::filesystem::path root = project_.assetsFolder();
    if (!asset_graph_ || asset_graph_->root != root) {
        asset_graph_ = std::make_shared<AssetGraphState>();
        asset_graph_->root = root;
        asset_graph_->cache_file = project_.libraryFolder() / "AssetDependencies.json";
    }
    return *asset_graph_;
}

void EditorApp::assetGraphFrame() {
    if (!has_project_ || !database_) return;
    AssetGraphState& g = assetGraphState();

    // --- Lo que termino el hilo ---
    if (g.job && g.job->done()) {
        const bool failed = g.job->failed();
        g.job.reset();
        std::shared_ptr<assets::AssetDependencyGraph> result = std::move(g.result);
        if (failed || !result || !result->ready()) {
            std::cerr << "[Assets] No se pudo construir el grafo de dependencias (se reintenta al refrescar)\n";
        } else {
            if (g.job_full) {
                const assets::AssetDependencyGraph::Stats& st = result->stats();
                std::cout << "[Assets] Grafo de dependencias: " << st.files << " archivos, " << st.edges << " referencias ("
                          << st.read << " leidos, " << st.cached << " de la cache, "
                          << static_cast<int>(st.milliseconds) << " ms)\n";
                if (g.first) {
                    // Lo que cambio con el editor cerrado (fechas y contenido contra la cache).
                    g.first = false;
                    g.opened_changes = result->changesSinceCache();
                    const assets::DependencyChanges& c = g.opened_changes;
                    if (c.any()) {
                        std::cout << "[Assets] Cambios con el editor cerrado: " << c.added.size() << " nuevo(s), "
                                  << c.modified.size() << " cambiado(s), " << c.removed.size() << " borrado(s)\n";
                        const auto list = [](const char* what, const std::vector<std::string>& paths) {
                            for (std::size_t i = 0; i < paths.size() && i < 6; ++i) std::cout << "    " << what << " " << paths[i] << "\n";
                            if (paths.size() > 6) std::cout << "    ... y " << (paths.size() - 6) << " mas\n";
                        };
                        list("+", c.added);
                        list("~", c.modified);
                        list("-", c.removed);
                        // Un archivo movido o borrado fuera del editor deja rutas rotas.
                        std::size_t broken = 0;
                        for (const std::vector<std::string>* paths : {&c.added, &c.modified}) {
                            for (const std::string& path : *paths) {
                                if (const assets::AssetNode* n = result->node(path)) broken += n->missing.size();
                            }
                        }
                        if (broken > 0) {
                            std::cout << "[Assets] " << broken << " posible(s) referencia(s) rota(s) en lo cambiado "
                                         "(menu del Proyecto > Buscar referencias)\n";
                        }
                    }
                }
                // La cache la guardo el hilo si hacia falta.
                if (!result->dirty()) g.saved_version = result->version();
            }
            g.save_after = nowSeconds() + 15.0;
            g.graph = std::move(result);
        }
    }

    // --- Lanzar el siguiente ---
    // La primera construccion espera a que termine de cargar la escena (sin
    // cache lee todos los textos del proyecto: no le quita disco a la carga).
    const bool wait_first = !g.graph && (sceneLoading() || projectLoading());
    if (!g.job && !wait_first && !g.hold) {
        const bool full = g.rebuild_wanted || (!g.graph && !g.pending.empty());
        if (full && g.save_job) {
            // La construccion entera guarda la cache: no mientras la guarda
            // otro hilo (escribirian los dos el mismo .tmp). Espera su turno:
            // el guardado se recoge abajo.
        } else if (full) {
            g.rebuild_wanted = false;
            g.pending.clear();  // la construccion entera ya los ve
            g.job_full = true;
            auto next = std::make_shared<assets::AssetDependencyGraph>();
            g.result = next;
            g.job = jobs::scheduleIo(
                [next, root = g.root, cache = g.cache_file, uuids = assets::assetUuidList(*database_)] {
                    next->build(root, uuids, cache);
                    if (next->dirty() && next->saveCache(cache)) next->markSaved();
                },
                jobs::Priority::Background, "Grafo de dependencias de Assets");
        } else if (!g.pending.empty() && g.graph) {
            std::vector<std::filesystem::path> paths = std::move(g.pending);
            g.pending.clear();
            g.job_full = false;
            auto next = std::make_shared<assets::AssetDependencyGraph>();
            g.result = next;
            g.job = jobs::scheduleIo(
                [next, base = g.graph, root = g.root, paths = std::move(paths), uuids = assets::assetUuidList(*database_)] {
                    *next = *base;  // copia: el de ahora sigue sirviendo mientras
                    next->apply(assets::AssetDependencyGraph::scanPaths(root, paths), uuids);
                },
                jobs::Priority::Background, "Grafo de dependencias (cambios)");
        }
    }

    // --- Guardar la cache (en un hilo, con el grafo de ahora: no cambia) ---
    if (g.save_job && g.save_job->done()) {
        if (!g.save_job->failed()) g.saved_version = g.saving_version;
        else g.save_after = nowSeconds() + 60.0;  // Library/ sin escribir: otra vez en un rato
        g.save_job.reset();
    }
    if (g.graph && !g.save_job && !g.job && !g.hold && g.graph->version() != g.saved_version && nowSeconds() >= g.save_after) {
        g.saving_version = g.graph->version();
        g.save_job = jobs::scheduleIo(
            [graph = g.graph, file = g.cache_file] {
                if (!graph->saveCache(file)) throw std::runtime_error("no se pudo guardar " + dialogs::utf8(file));
            },
            jobs::Priority::Background, "Cache del grafo de assets");
    }

    // --- Git LFS: lo que terminaron sus hilos ---
    if (futureReady(g.lfs_check)) {
        const AssetGraphState::LfsResult r = g.lfs_check.get();
        g.lfs = r.code == 0 && !r.root.empty() ? 1 : 0;
        if (g.lfs == 1) g.repo_root = dialogs::fromUtf8(r.root);
    }
    if (futureReady(g.lfs_job)) {
        const AssetGraphState::LfsResult r = g.lfs_job.get();
        if (r.list) {
            g.locks = parseLocks(r.output);
            g.locks_known = true;
        }
        if (r.code != 0) {
            pushToast(g.lfs_job_name + ": fallo", trimmed(r.output).substr(0, 300), 3);  // (tambien a la Consola)
        } else if (!r.list || g.lfs_job_name != "Bloqueos") {
            pushToast(g.lfs_job_name, "", 1);
        }
        g.lfs_job_name.clear();
    }
}

void EditorApp::assetGraphChanged(const std::vector<std::filesystem::path>& paths) {
    if (!has_project_ || paths.empty()) return;
    AssetGraphState& g = assetGraphState();
    // Muchisimos a la vez (copiar media carpeta de assets): todo otra vez.
    if (g.pending.size() + paths.size() > 4000) {
        g.pending.clear();
        g.rebuild_wanted = true;
        return;
    }
    g.pending.insert(g.pending.end(), paths.begin(), paths.end());
}

void EditorApp::assetGraphRebuild() {
    if (asset_graph_) asset_graph_->rebuild_wanted = true;
}

void EditorApp::assetGraphClose() {
    if (!asset_graph_) return;
    AssetGraphState& g = *asset_graph_;
    // Lo que esta en marcha termina antes (si no, dos escrituras de la cache a la vez).
    try {
        if (g.job) jobs::wait(g.job);
        if (g.save_job) jobs::wait(g.save_job);
    } catch (const std::exception& e) {
        std::cerr << "[Assets] Grafo de dependencias: " << e.what() << "\n";
    }
    if (g.job && g.job->done() && !g.job->failed() && g.result && g.result->ready()) {
        if (g.job_full && !g.result->dirty()) g.saved_version = g.result->version();  // la guardo el hilo
        g.graph = std::move(g.result);
    }
    if (g.save_job && g.save_job->done() && !g.save_job->failed()) g.saved_version = g.saving_version;
    if (g.graph && g.graph->version() != g.saved_version) g.graph->saveCache(g.cache_file);
    asset_graph_.reset();
}

std::shared_ptr<const assets::AssetDependencyGraph> EditorApp::freshAssetGraph(bool rescan) {
    if (!has_project_ || !database_) return nullptr;
    AssetGraphState& g = assetGraphState();
    // Lo que este en marcha termina antes y se recoge sin lanzar nada mas (lo
    // que espera se hace aqui mismo: dos escrituras de la cache a la vez no).
    if (g.job || g.save_job) {
        try {
            if (g.job) jobs::wait(g.job);
            if (g.save_job) jobs::wait(g.save_job);
        } catch (const std::exception&) {
        }
        g.hold = true;
        assetGraphFrame();
        g.hold = false;
    }
    // Las rutas avisadas que esperaban y, con `rescan`, lo recien guardado (la
    // escena antes de exportar, un write_file del MCP) que el vigilante aun no
    // ha avisado: por fechas y tamanos, sin leer todo.
    // (En el hilo principal: una excepcion -sin memoria- no cierra el editor;
    // se avisa y se sigue con el grafo que hubiera.)
    try {
        if (g.graph && !g.rebuild_wanted && !g.job) {
            std::vector<std::filesystem::path> paths = std::move(g.pending);
            g.pending.clear();
            if (rescan) {
                bool ok = false;
                const std::vector<std::filesystem::path> changed = g.graph->changedOnDisk(&ok);
                if (!ok) g.rebuild_wanted = true;
                else paths.insert(paths.end(), changed.begin(), changed.end());
            }
            if (!g.rebuild_wanted && !paths.empty()) {
                auto next = std::make_shared<assets::AssetDependencyGraph>(*g.graph);
                next->apply(assets::AssetDependencyGraph::scanPaths(g.root, paths), *database_);
                g.graph = std::move(next);
            }
        }
        if (!g.graph || g.rebuild_wanted || g.job) {
            // Aqui mismo (exportar, MCP): con la cache solo se lee lo que cambio.
            auto next = std::make_shared<assets::AssetDependencyGraph>();
            next->build(g.root, *database_, g.cache_file);
            if (next->dirty() && next->saveCache(g.cache_file)) next->markSaved();
            if (g.first) {
                g.first = false;
                g.opened_changes = next->changesSinceCache();
            }
            if (!next->dirty()) g.saved_version = next->version();
            g.rebuild_wanted = false;
            g.pending.clear();
            g.graph = std::move(next);
        }
    } catch (const std::exception& e) {
        std::cerr << "[Assets] Grafo de dependencias: " << e.what() << "\n";
        g.rebuild_wanted = true;  // se reintenta en un hilo (assetGraphFrame)
    }
    return g.graph;
}

// --- Recarga en caliente de lo que faltaba ----------------------------------------

void EditorApp::assetGraphHotReload(const std::vector<std::filesystem::path>& changed) {
    if (!has_project_ || changed.empty()) return;
    const assets::AssetDependencyGraph* graph = asset_graph_ && asset_graph_->graph ? asset_graph_->graph.get() : nullptr;
    bool sprite_textures = false;
    bool ui_images = false;
    int sheets = 0, tilesets = 0, layers = 0, skies = 0;
    std::set<std::string> crdata;  // los .crdata cambiados (minusculas): pueden ser cielos
    for (const std::filesystem::path& path : changed) {
        const std::string relative = assetRelative(path);
        const std::string extension = extensionOf(relative);
        if (extension == ".crsprite") {
            // Los ajustes de una hoja de sprites (<imagen>.crsprite): se releen.
            twod_.sprites().invalidate(relative.substr(0, relative.size() - extension.size()));
            ++sheets;
            continue;
        }
        if (extension == ".crtileset") {
            twod_.tilesets().invalidate(relative);
            ++tilesets;
            continue;
        }
        if (extension == ".crdata") {
            // Un cielo HDR (los modelos ya se recargan en applyAssetScan, con sus
            // texturas incrustadas: la GPU las comparte por contenido).
            crdata.insert(lowerText(relative));
            continue;
        }
        const std::uint32_t targets = assets::hotReloadTargets(relative, graph);
        if ((targets & assets::kReloadSprite) != 0) {
            twod_.sprites().invalidate(relative);
            sprite_textures = true;
            if (graph != nullptr) {
                for (const assets::AssetDependency& user : graph->references(relative)) {
                    if (extensionOf(user.path) != ".crtileset") continue;
                    twod_.tilesets().invalidate(user.path);
                    ++tilesets;
                }
            }
        }
        if ((targets & assets::kReloadUiImage) != 0) ui_images = true;
        if ((targets & assets::kReloadTerrainLayer) != 0) layers += renderer_.reloadTerrainLayerFile(path);
    }
    // Una pasada por los cielos de la base de datos (pocos), no una por archivo.
    if (!crdata.empty() && database_ && sync_) {
        for (const assets::AssetInfo& info : database_->all()) {
            if (info.type != assets::AssetType::Environment || info.path.empty()) continue;
            if (!crdata.contains(lowerText(assetRelative(info.path)))) continue;
            sync_->reloadEnvironment(info.uuid);
            ++skies;
        }
    }
    if (sprite_textures) renderer_.reloadSpriteTextures();
    if (ui_images) imgui_.recheckImages();
    if (sheets + tilesets + layers + skies > 0) {
        std::cout << "[Proyecto] Recarga en caliente:";
        if (sheets > 0) std::cout << " " << sheets << " hoja(s) de sprites";
        if (tilesets > 0) std::cout << " " << tilesets << " tileset(s)";
        if (layers > 0) std::cout << " " << layers << " terreno(s) con capas nuevas";
        if (skies > 0) std::cout << " " << skies << " cielo(s)";
        std::cout << "\n";
    }
}

// --- Borrar con aviso -------------------------------------------------------------

const DeletePlan& EditorApp::deletePlan() {
    static const DeletePlan kNone;
    if (!has_project_) return kNone;
    AssetGraphState& g = assetGraphState();
    DeletePlan& plan = g.delete_plan;
    const bool graph_ready = g.graph != nullptr;
    const std::uint64_t graph_version = graph_ready ? g.graph->version() : 0;
    // Una vez por peticion (y otra si el grafo llega o cambia mientras la ventana esta abierta).
    if (plan.paths == pending_delete_paths_ && plan.graph_version == graph_version) return plan;
    plan = DeletePlan{};
    plan.paths = pending_delete_paths_;
    plan.graph_ready = graph_ready;
    plan.graph_version = graph_version;
    std::vector<std::string> relatives;
    for (const std::filesystem::path& p : plan.paths) {
        relatives.push_back(assetRelative(p));
        std::error_code ec;
        if (!std::filesystem::is_directory(p, ec)) continue;
        if (graph_ready && g.graph->isFolder(relatives.back())) {
            plan.files_inside += g.graph->filesUnder(relatives.back()).size();
        } else {
            for (std::filesystem::recursive_directory_iterator it(p, ec), end; !ec && it != end; it.increment(ec)) {
                if (it->is_regular_file(ec)) ++plan.files_inside;
            }
        }
    }
    // El .h de un .cpp (o el .cpp de un .h).
    for (const std::filesystem::path& p : plan.paths) {
        const std::filesystem::path other = cppCounterpart(p);
        if (!other.empty() && std::find(plan.paths.begin(), plan.paths.end(), other) == plan.paths.end() &&
            std::find(plan.companions.begin(), plan.companions.end(), other) == plan.companions.end()) {
            plan.companions.push_back(other);
        }
    }
    if (graph_ready) {
        plan.references = g.graph->externalReferences(relatives);
        if (!plan.companions.empty()) {
            for (const std::filesystem::path& p : plan.companions) relatives.push_back(assetRelative(p));
            plan.with_companions = g.graph->externalReferences(relatives);
        }
    }
    return plan;
}

// --- Ventana Referencias de assets ------------------------------------------------

void EditorApp::openAssetReferences(const std::filesystem::path& path) {
    if (!has_project_) return;
    AssetGraphState& g = assetGraphState();
    std::string relative = path == project_.assetsFolder() ? std::string() : assetRelative(path);
    if (relative == ".") relative.clear();
    g.target = relative;
    g.show = true;
    g.focus = true;
    g.view_version = 0;
}

void EditorApp::drawAssetReferencesWindow() {
    if (!asset_graph_ || !asset_graph_->show) return;
    AssetGraphState& g = *asset_graph_;
    ImGui::SetNextWindowSize(ImVec2(680.0f, 560.0f), ImGuiCond_FirstUseEver);
    if (g.focus) {
        ImGui::SetNextWindowFocus();
        g.focus = false;
    }
    if (!ImGui::Begin("Referencias de assets###asset_references", &g.show)) {
        ImGui::End();
        return;
    }
    const std::shared_ptr<const assets::AssetDependencyGraph> graph = g.graph;
    if (!graph) {
        ImGui::TextDisabled("Construyendo el grafo de dependencias del proyecto...");
        ImGui::End();
        return;
    }
    // Las listas se rehacen solo si cambia el grafo o lo que se mira.
    if (g.view_version != graph->version()) {
        g.view_version = graph->version();
        g.uses.clear();
        g.used_by.clear();
        g.missing.clear();
        const assets::AssetNode* node = graph->node(g.target);
        if (node != nullptr) {
            g.uses = graph->dependencies(g.target);
            g.used_by = graph->references(g.target);
            g.missing = node->missing;
        } else if (graph->isFolder(g.target)) {
            // Una carpeta: lo de fuera que usa lo de dentro, y lo de fuera que usa.
            std::set<std::string> users;
            for (const assets::ExternalReference& r : graph->externalReferences({g.target})) {
                if (users.insert(r.user).second) g.used_by.push_back(assets::AssetDependency{r.user, r.kind});
            }
            const std::string prefix = g.target.empty() ? std::string() : lowerText(g.target) + "/";
            std::set<std::string> seen;
            for (const std::string& file : graph->filesUnder(g.target)) {
                for (const assets::AssetDependency& d : graph->dependencies(file)) {
                    if (!prefix.empty() && lowerText(d.path).rfind(prefix, 0) == 0) continue;  // de dentro
                    if (prefix.empty()) continue;  // Assets entero: nada de fuera
                    if (seen.insert(d.path).second) g.uses.push_back(d);
                }
                if (const assets::AssetNode* n = graph->node(file)) {
                    for (const std::string& m : n->missing) g.missing.push_back(file + ": " + m);
                }
            }
        }
        const std::vector<std::string> closure = graph->dependenciesRecursive({g.target});
        g.closure_files = closure.size();
        g.closure_bytes = 0;
        for (const std::string& file : closure) {
            if (const assets::AssetNode* n = graph->node(file)) g.closure_bytes += n->size;
        }
    }

    ImGui::Text("%s", g.target.empty() ? "Assets (todo el proyecto)" : g.target.c_str());
    ImGui::SameLine();
    if (ImGui::SmallButton("Mostrar en el Proyecto")) revealInProject(g.root / dialogs::fromUtf8(g.target));
    ImGui::TextDisabled("Con todo lo que usa (recursivo): %zu archivo(s), %s", g.closure_files, megabytes(g.closure_bytes).c_str());
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputTextWithHint("##filtro", "Filtrar...", &g.filter);
    const std::string filter = lowerText(g.filter);

    std::string next_target;  // un clic en "Buscar referencias de este" (despues del dibujo)
    const auto list = [&](const char* id, const std::vector<assets::AssetDependency>& items) {
        ImGui::PushID(id);
        for (std::size_t i = 0; i < items.size(); ++i) {
            const assets::AssetDependency& d = items[i];
            if (!filter.empty() && lowerText(d.path).find(filter) == std::string::npos) continue;
            ImGui::PushID(static_cast<int>(i));
            const std::string label = edgeLabel(d);
            if (ImGui::Selectable(label.c_str(), false, ImGuiSelectableFlags_AllowDoubleClick) &&
                ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                next_target = d.path;
            }
            ImGui::SetItemTooltip("Doble clic: ver sus referencias. Clic derecho: mas opciones.");
            if (ImGui::BeginPopupContextItem("item")) {
                if (ImGui::MenuItem("Buscar referencias de este")) next_target = d.path;
                if (ImGui::MenuItem("Mostrar en el Proyecto")) revealInProject(g.root / dialogs::fromUtf8(d.path));
                if (ImGui::MenuItem("Copiar ruta")) ImGui::SetClipboardText(d.path.c_str());
                ImGui::EndPopup();
            }
            ImGui::PopID();
        }
        ImGui::PopID();
    };
    const std::string used_by_title = "Lo usan (" + std::to_string(g.used_by.size()) + ")###used_by";
    if (ImGui::CollapsingHeader(used_by_title.c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
        if (g.used_by.empty()) ImGui::TextDisabled("Nadie (se puede borrar sin romper nada que se sepa).");
        list("used_by", g.used_by);
    }
    const std::string uses_title = "Usa (" + std::to_string(g.uses.size()) + ")###uses";
    if (ImGui::CollapsingHeader(uses_title.c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
        if (g.uses.empty()) ImGui::TextDisabled("Nada.");
        list("uses", g.uses);
    }
    if (!g.missing.empty()) {
        const std::string missing_title = "Referencias rotas (" + std::to_string(g.missing.size()) + ")###missing";
        if (ImGui::CollapsingHeader(missing_title.c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::TextDisabled("Rutas que nombra y no existen (o textos que lo parecen).");
            for (const std::string& m : g.missing) {
                if (!filter.empty() && lowerText(m).find(filter) == std::string::npos) continue;
                ImGui::BulletText("%s", m.c_str());
            }
        }
    }
    const assets::DependencyChanges& opened = g.opened_changes;
    if (opened.any()) {
        const std::string title = "Cambiado con el editor cerrado (" +
                                  std::to_string(opened.added.size() + opened.modified.size() + opened.removed.size()) +
                                  ")###opened_changes";
        if (ImGui::CollapsingHeader(title.c_str())) {
            for (const std::string& p : opened.added) ImGui::BulletText("nuevo: %s", p.c_str());
            for (const std::string& p : opened.modified) ImGui::BulletText("cambiado: %s", p.c_str());
            for (const std::string& p : opened.removed) ImGui::BulletText("borrado: %s", p.c_str());
        }
    }
    ImGui::Separator();
    const assets::AssetDependencyGraph::Stats& st = graph->stats();
    ImGui::TextDisabled("Grafo: %zu archivos, %zu referencias, %zu rotas. \"nombre\" y \"codigo\" son heuristicas "
                        "(un nombre de escena o prefab suelto, un literal en un script).",
                        st.files, st.edges, st.missing);
    ImGui::End();
    if (!next_target.empty()) {
        g.target = next_target;
        g.view_version = 0;
    }
}

// --- Menu del Proyecto: Buscar referencias y Git LFS ------------------------------

void EditorApp::assetMenuItems(const std::filesystem::path& path) {
    if (!has_project_) return;
    if (ImGui::MenuItem("Buscar referencias")) openAssetReferences(path);
    ImGui::SetItemTooltip("Quien usa esto y que usa (escenas, prefabs, materiales, scripts...)");
    AssetGraphState& g = assetGraphState();
    // Git LFS: se mira una vez si el proyecto esta en un repositorio con git-lfs.
    if (g.lfs < 0 && !g.lfs_check.valid()) {
        g.lfs_check = std::async(std::launch::async, [folder = project_.folder] {
            AssetGraphState::LfsResult r;
            std::string out;
            if (sys::runCapture({"git", "rev-parse", "--show-toplevel"}, out, true, folder) != 0) {
                r.code = 1;
                return r;
            }
            r.root = trimmed(out);
            out.clear();
            r.code = sys::runCapture({"git", "lfs", "version"}, out, true, folder);
            r.output = out;
            return r;
        });
    }
    std::error_code ec;
    if (g.lfs != 1 || !std::filesystem::is_regular_file(path, ec)) return;
    std::string in_repo = dialogs::utf8(std::filesystem::relative(path, g.repo_root, ec));
    std::replace(in_repo.begin(), in_repo.end(), '\\', '/');
    if (ec || in_repo.empty() || in_repo.rfind("..", 0) == 0) return;
    if (!ImGui::BeginMenu("Git LFS")) return;
    const auto lock = std::find_if(g.locks.begin(), g.locks.end(), [&](const AssetGraphState::LfsLock& l) {
#if defined(_WIN32)
        return lowerText(l.path) == lowerText(in_repo);
#else
        return l.path == in_repo;
#endif
    });
    const bool busy = g.lfs_job.valid();
    const auto run = [&](std::string name, std::vector<std::string> action) {
        g.lfs_job_name = std::move(name);
        g.lfs_job = std::async(std::launch::async, [root = g.repo_root, action = std::move(action)] {
            AssetGraphState::LfsResult r;
            std::string out;
            if (!action.empty()) {
                r.code = sys::runCapture(action, out, true, root);
                r.output = out;
                if (r.code != 0) return r;
            }
            out.clear();
            const int code = sys::runCapture({"git", "lfs", "locks", "--json"}, out, true, root);
            if (code == 0) {
                r.list = true;
                r.output = out;
            } else if (action.empty()) {
                r.code = code;
                r.output = out;
            }
            return r;
        });
    };
    ImGui::BeginDisabled(busy);
    if (lock != g.locks.end()) {
        ImGui::TextDisabled("Bloqueado por %s", lock->owner.empty() ? "alguien" : lock->owner.c_str());
        if (ImGui::MenuItem("Desbloquear")) run("Desbloquear " + dialogs::utf8(path.filename()), {"git", "lfs", "unlock", "--", in_repo});
    } else if (ImGui::MenuItem("Bloquear (nadie mas podra subir cambios)")) {
        run("Bloquear " + dialogs::utf8(path.filename()), {"git", "lfs", "lock", "--", in_repo});
    }
    if (ImGui::MenuItem("Actualizar bloqueos")) run("Bloqueos", {});
    ImGui::EndDisabled();
    if (busy) ImGui::TextDisabled("%s...", g.lfs_job_name.c_str());
    else if (!g.locks_known) ImGui::TextDisabled("(bloqueos sin mirar: pide al servidor con Actualizar bloqueos)");
    ImGui::EndMenu();
}

void EditorApp::drawAssetPaths(const char* id, std::vector<std::string>& paths, bool& changed) {
    ImGui::PushID(id);
    for (std::size_t i = 0; i < paths.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        const bool remove = ImGui::SmallButton("x");
        if (!remove) {
            ImGui::SameLine();
            ImGui::TextUnformatted(paths[i].c_str());
        }
        ImGui::PopID();
        if (remove) {
            paths.erase(paths.begin() + static_cast<std::ptrdiff_t>(i));
            changed = true;
            break;
        }
    }
    static std::map<ImGuiID, std::string> typed;
    std::string& adding = typed[ImGui::GetID("##add")];
    ImGui::SetNextItemWidth(260.0f);
    ImGui::InputTextWithHint("##add", "Carpeta/archivo.ext", &adding);
    ImGui::SameLine();
    if (ImGui::Button("Anadir") && !trimmed(adding).empty()) {
        std::string item = trimmed(adding);
        std::replace(item.begin(), item.end(), '\\', '/');
        if (item.rfind("Assets/", 0) == 0) item.erase(0, 7);
        if (!item.empty() && std::find(paths.begin(), paths.end(), item) == paths.end()) {
            paths.push_back(item);
            changed = true;
        }
        adding.clear();
    }
    ImGui::PopID();
}

// --- Exportar solo lo usado -------------------------------------------------------

void EditorApp::drawExportOnlyUsed(BuildConfig& c, bool& changed) {
    if (!ImGui::CollapsingHeader("Assets: exportar solo lo usado")) return;
    changed |= ImGui::Checkbox("Exportar solo lo usado", &c.export_only_used);
    ImGui::SetItemTooltip(
        "El paquete del juego lleva solo lo que usan las escenas de la compilacion (con sus prefabs, modelos,\n"
        "materiales, texturas, audio, scripts, terrenos...), Resources/ (a cualquier profundidad), Mods/,\n"
        "TexturePacks/, Presets/, la lista de abajo, lo que nombran los ajustes del proyecto y las rutas que\n"
        "aparecen en los scripts de C++ y en los Visual Scripts. Lo que un script arma por partes (\"Nivel\" + n)\n"
        "no se ve: ponlo en Resources/ o en la lista. Apagado: Assets/ entero, como siempre.");
    if (!c.export_only_used) return;
    ImGui::TextDisabled("Escenas de la compilacion (ninguna marcada = todas; la inicial va siempre):");
    if (database_) {
        ImGui::BeginChild("##build_scenes", ImVec2(0.0f, 120.0f), ImGuiChildFlags_Borders);
        std::set<std::string> existing;
        for (const assets::AssetInfo& info : database_->all()) {
            if (info.type != assets::AssetType::Scene || info.path.empty()) continue;
            const std::string relative = assetRelative(info.path);
            existing.insert(relative);
            const auto it = std::find(c.build_scenes.begin(), c.build_scenes.end(), relative);
            bool on = it != c.build_scenes.end();
            if (ImGui::Checkbox(relative.c_str(), &on)) {
                if (on) c.build_scenes.push_back(relative);
                else c.build_scenes.erase(it);
                changed = true;
            }
        }
        // Las de la lista que ya no estan (renombradas o borradas): no
        // arrastran nada; se ven para quitarlas.
        ImGui::PushID("stale");
        for (std::size_t i = 0; i < c.build_scenes.size(); ++i) {
            if (existing.contains(c.build_scenes[i])) continue;
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::SmallButton("x")) {
                c.build_scenes.erase(c.build_scenes.begin() + static_cast<std::ptrdiff_t>(i));
                changed = true;
                ImGui::PopID();
                break;
            }
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.3f, 1.0f), "%s (ya no existe)", c.build_scenes[i].c_str());
            ImGui::PopID();
        }
        ImGui::PopID();
        ImGui::EndChild();
    }
    ImGui::TextDisabled("Siempre (archivos o carpetas de Assets, p. ej. Datos o Niveles/):");
    drawAssetPaths("always", c.always_include, changed);
    AssetGraphState& g = assetGraphState();
    if (ImGui::Button("Ver que quedaria fuera")) {
        if (const std::shared_ptr<const assets::AssetDependencyGraph> graph = g.graph) {
            const assets::ExportRoots roots = exportRoots(c, project_, database_.get(), scene_path_);
            g.export_preview = assets::exportSelectionReport(assets::selectUsedAssets(*graph, roots), 200);
        } else {
            g.export_preview = "El grafo de dependencias aun se esta construyendo: prueba en unos segundos.";
        }
    }
    if (!g.export_preview.empty()) {
        ImGui::BeginChild("##export_preview", ImVec2(0.0f, 160.0f), ImGuiChildFlags_Borders);
        ImGui::TextUnformatted(g.export_preview.c_str());
        ImGui::EndChild();
    }
}

bool EditorApp::exportUsedAssets(const BuildConfig& config, std::vector<std::filesystem::path>& files, std::string& summary) {
    const std::shared_ptr<const assets::AssetDependencyGraph> graph = freshAssetGraph(/*rescan=*/true);
    if (!graph || !graph->ready()) {
        std::cerr << "[Exportar] Sin grafo de dependencias: va Assets/ entero\n";
        return false;
    }
    // La escena inicial va siempre (la misma que elige startExport).
    const assets::ExportRoots roots = exportRoots(config, project_, database_.get(), scene_path_);
    const assets::ExportSelection selection = assets::selectUsedAssets(*graph, roots);
    files.reserve(selection.included.size());
    for (const std::string& relative : selection.included) files.push_back(project_.assetsFolder() / dialogs::fromUtf8(relative));
    // Al registro (lo gordo) y entero a Library/ExportAssets.txt.
    std::istringstream lines(assets::exportSelectionReport(selection, 30));
    for (std::string line; std::getline(lines, line);) std::cout << "[Exportar] " << line << "\n";
    const std::filesystem::path report = project_.libraryFolder() / "ExportAssets.txt";
    {
        std::error_code ec;
        std::filesystem::create_directories(report.parent_path(), ec);
        std::ofstream out(report, std::ios::binary | std::ios::trunc);
        out << assets::exportSelectionReport(selection, static_cast<std::size_t>(-1));
        out << "\nIncluidos:\n";
        for (const std::string& relative : selection.included) out << "  " << relative << "\n";
    }
    const std::uint64_t total = selection.included_bytes + selection.excluded_bytes;
    summary = "Solo lo usado: " + std::to_string(selection.included.size()) + " de " +
              std::to_string(selection.included.size() + selection.excluded.size()) + " archivos de Assets; fuera " +
              megabytes(selection.excluded_bytes) + " de " + megabytes(total) + " (lista en Library/ExportAssets.txt).";
    if (!selection.missing_roots.empty()) {
        summary += "\nOjo: " + std::to_string(selection.missing_roots.size()) +
                   " escena(s) o entrada(s) de la lista ya no existen (renombradas o borradas): " + selection.missing_roots.front() +
                   (selection.missing_roots.size() > 1 ? "..." : "");
    }
    return true;
}

void keepUsedTextures(std::vector<asset::TextureData>& textures, const std::filesystem::path& assets_root,
                      const std::vector<std::filesystem::path>& used_files) {
    // Sin esto, las texturas comprimidas de TODOS los materiales del proyecto
    // iban al paquete aunque su imagen se quedara fuera (y el ahorro del
    // informe no era el de verdad). Por la ruta relativa a Assets en
    // minusculas: el .crmat puede escribirla con otras que el disco. Una que
    // no se reconoce (fuera de Assets, otra forma de la ruta) se queda.
    const std::filesystem::path root = assets_root.lexically_normal();
    const auto key = [&](const std::filesystem::path& file) {
        std::string text = dialogs::utf8(file.lexically_normal().lexically_relative(root));
        std::replace(text.begin(), text.end(), '\\', '/');
        return text.empty() || text == "." || text.rfind("..", 0) == 0 ? std::string() : lowerText(text);
    };
    std::unordered_set<std::string> used;
    used.reserve(used_files.size());
    for (const std::filesystem::path& file : used_files) used.insert(key(file));
    std::erase_if(textures, [&](const asset::TextureData& t) {
        if (t.source_path.empty() || t.source_path.rfind("crpack:", 0) == 0) return false;
        const std::string k = key(dialogs::fromUtf8(t.source_path));
        return !k.empty() && !used.contains(k);
    });
}

// --- MCP --------------------------------------------------------------------------

std::string EditorApp::assetGraphMcpTool(const std::string& name, const std::string& args_json, std::string& error) {
    const json args = json::parse(args_json, nullptr, false);
    const auto str = [&](const char* key) {
        return args.is_object() && args.contains(key) && args[key].is_string() ? args[key].get<std::string>() : std::string();
    };
    const auto flag = [&](const char* key) {
        return args.is_object() && args.contains(key) && args[key].is_boolean() && args[key].get<bool>();
    };
    const std::shared_ptr<const assets::AssetDependencyGraph> graph = freshAssetGraph(/*rescan=*/true);
    if (!graph) {
        error = "no hay proyecto abierto";
        return {};
    }
    // Ruta relativa a Assets, absoluta o UUID de un asset.
    // Vacio, "." o "Assets": todo el proyecto.
    std::string relative;
    const std::string wanted = str("path");
    if (const Uuid uuid = Uuid::parse(wanted); uuid.valid()) {
        const assets::AssetNode* n = graph->node(uuid);
        if (n == nullptr) {
            error = "ningun archivo de Assets tiene el UUID " + wanted;
            return {};
        }
        relative = n->path;
    } else if (wanted != "Assets" && wanted != "Assets/") {
        relative = graph->relative(dialogs::fromUtf8(wanted));
    }
    const assets::AssetNode* node = graph->node(relative);
    if (node == nullptr && !graph->isFolder(relative)) {
        error = "no existe en Assets: " + wanted;
        return {};
    }
    const auto edges = [](const std::vector<assets::AssetDependency>& list) {
        json out = json::array();
        for (const assets::AssetDependency& d : list) out.push_back({{"path", d.path}, {"kind", assets::dependencyKindName(d.kind)}});
        return out;
    };
    json out{{"path", relative}};
    if (node != nullptr && node->uuid.valid()) out["uuid"] = node->uuid.toString();
    if (name == "asset_dependencies") {
        if (node != nullptr) {
            out["dependencies"] = edges(node->dependencies);
            out["missing"] = node->missing;
        } else {
            out["folder"] = true;
            out["files"] = graph->filesUnder(relative).size();
        }
        if (flag("recursive")) {
            const std::vector<std::string> all = graph->dependenciesRecursive({relative}, flag("include_sources"));
            std::uint64_t bytes = 0;
            for (const std::string& file : all) {
                if (const assets::AssetNode* n = graph->node(file)) bytes += n->size;
            }
            out["recursive"] = all;
            out["recursive_bytes"] = bytes;
        }
        out["kinds"] = "uuid, ruta, carpeta, hermano (.crbake, .crgraph, .meta...), original (FBX de un .crdata); "
                       "nombre y codigo son heuristicas";
        return out.dump();
    }
    if (name == "asset_references") {
        if (node != nullptr) {
            out["references"] = edges(graph->references(relative));
        } else {
            json list = json::array();
            for (const assets::ExternalReference& r : graph->externalReferences({relative})) {
                list.push_back({{"user", r.user}, {"target", r.target}, {"kind", assets::dependencyKindName(r.kind)}});
            }
            out["folder"] = true;
            out["references"] = std::move(list);
        }
        out["count"] = out["references"].size();
        return out.dump();
    }
    error = "herramienta desconocida: " + name;
    return {};
}

}  // namespace cramion::editor
