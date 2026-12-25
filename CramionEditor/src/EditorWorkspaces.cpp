// Espacios de trabajo (pestanas debajo del menu), como los editores de
// assets de Unreal:
//
//   Escena   todo lo de siempre (el diseno guardado del editor)
//   Prefab   un escenario solo con el prefab: Jerarquia a la izquierda,
//            vista en el centro, componentes a la derecha, Proyecto y
//            Consola abajo. Guardar escribe el .crprefab y todas sus
//            instancias de la escena se ponen al dia (respetando sus
//            cambios propios).
//   Script   el editor de un .cpp / .crshader a toda la ventana
//   Maquina  el editor de la maquina de estados (.crfsm) a toda la ventana
//
// Solo hay un ecs::World (y un renderizador): el mundo de la pestana que no
// se ve se guarda en JSON con su deshacer, su seleccion y su camara, y se
// vuelve a cargar al volver. Asi todos los paneles (Jerarquia, Inspector,
// gizmos, deshacer) funcionan igual dentro del prefab.

#include "EditorApp.h"

#include "Dialogs.h"

#include <imgui.h>
#include <imgui_internal.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cctype>
#include <iostream>

namespace cramion::editor {

using core::Vec3;

namespace {

// Los dockspaces de las pestanas (el de la Escena es scene_dockspace_id_; el
// del Blueprint lo crea EditorBlueprint.cpp con este mismo nombre).
constexpr const char* kPrefabDockspace = "CramionPrefabDockspaceBlenderAreas";
constexpr const char* kScriptDockspace = "CramionScriptDockspace";
constexpr const char* kBlueprintDockspace = "CramionBlueprintDock";

const char* workspaceSuffix(int kind) {
    return kind == 1 ? "@prefab" : (kind == 3 ? "@fsm" : (kind == 4 ? "@graph" : (kind == 5 ? "@blueprint" : "@script")));
}

std::string lowerText(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

bool isCodeFile(const std::string& ext) {
    return ext == ".crshader" || ext == ".cpp" || ext == ".cc" || ext == ".cxx" || ext == ".h" || ext == ".hpp" ||
           ext == ".inl";
}

// Icono y color de un archivo del arbol por su extension.
Icon fileIcon(const std::string& ext, ImU32& tint) {
    tint = IM_COL32(200, 200, 210, 255);
    if (isCodeFile(ext)) {
        tint = IM_COL32(120, 210, 130, 255);
        return Icon::AssetBrowser;
    }
    if (ext == ".crprefab") {
        tint = IM_COL32(95, 170, 255, 255);
        return Icon::ColliderBox;
    }
    if (ext == ".crscene") {
        tint = IM_COL32(235, 200, 110, 255);
        return Icon::AssetBrowser;
    }
    if (ext == ".crdata" || ext == ".crmat") return Icon::MeshRenderer;
    if (ext == ".cranimator" || ext == ".cranim") return Icon::SkinnedMesh;
    if (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".tga" || ext == ".bmp") return Icon::Decal;
    if (ext == ".wav" || ext == ".ogg" || ext == ".mp3" || ext == ".flac") return Icon::AudioSource;
    if (ext == ".crterrain") return Icon::Terrain;
    return Icon::AssetBrowser;
}

// Algo de la rama contiene el texto buscado.
template <typename Node>
bool subtreeMatches(const Node& node, const std::string& filter) {
    if (filter.empty() || lowerText(node.name).find(filter) != std::string::npos) return true;
    return std::any_of(node.children.begin(), node.children.end(), [&](const Node& c) { return subtreeMatches(c, filter); });
}

}  // namespace

EditorApp::Workspace* EditorApp::findWorkspace(int id) {
    for (Workspace& ws : workspaces_) {
        if (ws.id == id) return &ws;
    }
    return nullptr;
}

const EditorApp::Workspace* EditorApp::findWorkspace(int id) const {
    for (const Workspace& ws : workspaces_) {
        if (ws.id == id) return &ws;
    }
    return nullptr;
}

void EditorApp::resetWorkspaces() {
    workspaces_.clear();
    blueprint_editors_.clear();
    Workspace scene;
    scene.id = 0;
    scene.kind = WorkspaceKind::Scene;
    scene.name = "Escena";
    workspaces_.push_back(std::move(scene));
    active_workspace_ = 0;
    world_workspace_ = 0;
    pending_workspace_ = -1;
    pending_play_ = false;
    pending_pause_ = false;
    workspace_close_ask_ = -1;
    workspace_focus_frames_ = 0;
    workspace_focus_.clear();
    workspace_restore_focus_ = 0;
}

EditorApp::WorkspaceKind EditorApp::activeWorkspaceKind() const {
    const Workspace* ws = findWorkspace(active_workspace_);
    return ws != nullptr ? ws->kind : WorkspaceKind::Scene;
}

std::string EditorApp::panelTitle(const char* name) const {
    const WorkspaceKind kind = activeWorkspaceKind();
    if (kind == WorkspaceKind::Scene) return name;
    const int suffix = kind == WorkspaceKind::Prefab         ? 1
                       : kind == WorkspaceKind::StateMachine ? 3
                       : kind == WorkspaceKind::Graph        ? 4
                       : kind == WorkspaceKind::Blueprint    ? 5
                                                             : 2;
    return std::string(name) + "###" + name + workspaceSuffix(suffix);
}

ecs::Entity EditorApp::prefabStageRoot() {
    const Workspace* ws = findWorkspace(world_workspace_);
    if (ws == nullptr || !isPrefabLikeWorkspace(ws->kind)) return {};
    return world_.find(ws->root);
}

bool EditorApp::isStageHelper(const Uuid& uuid) const {
    const Workspace* ws = findWorkspace(world_workspace_);
    if (ws == nullptr || !isPrefabLikeWorkspace(ws->kind)) return false;
    return std::any_of(ws->helpers.begin(), ws->helpers.end(), [&](const Uuid& h) { return h == uuid; });
}

std::filesystem::path EditorApp::activeScriptWorkspace() const {
    const Workspace* ws = findWorkspace(active_workspace_);
    return ws != nullptr && ws->kind == WorkspaceKind::Script ? ws->path : std::filesystem::path{};
}

// -----------------------------------------------------------------------------
// Abrir
// -----------------------------------------------------------------------------

void EditorApp::openPrefabWorkspace(const Uuid& prefab) {
    if (!has_project_) return;
    if (workspaces_.empty()) resetWorkspaces();
    const std::filesystem::path path = prefabPath(prefab);
    if (path.empty()) {
        std::cerr << "[Prefab] El asset del prefab no existe\n";
        return;
    }
    if (playing()) {
        std::cerr << "[Prefab] Sal del modo Play para editar el prefab\n";
        return;
    }
    // Un Blueprint de actor se edita en su pestana (Componentes, Event Graph...).
    if (ecs::isBlueprint(prefabText(prefab))) {
        openBlueprintWorkspace(prefab);
        return;
    }
    for (const Workspace& ws : workspaces_) {
        if (ws.kind == WorkspaceKind::Prefab && ws.prefab == prefab) {
            requestWorkspace(ws.id);
            return;
        }
    }
    Workspace ws;
    ws.id = next_workspace_id_++;
    ws.kind = WorkspaceKind::Prefab;
    ws.name = dialogs::utf8(path.stem());
    ws.prefab = prefab;
    ws.path = path;
    workspaces_.push_back(std::move(ws));
    requestWorkspace(workspaces_.back().id);
}

void EditorApp::openScriptWorkspace(const std::filesystem::path& file) {
    if (workspaces_.empty()) resetWorkspaces();
    syncScriptWorkspaces();
    for (const Workspace& ws : workspaces_) {
        if (ws.kind == WorkspaceKind::Script && ws.path == file) {
            activateWorkspace(ws.id);  // sin cambiar de mundo: puede ser ya
            return;
        }
    }
}

// Una sola pestana para la maquina de estados que se edita (abrir otra la
// reemplaza). No cambia el mundo: en Play se sigue viendo en vivo.
void EditorApp::openStateMachineWorkspace() {
    if (workspaces_.empty()) resetWorkspaces();
    const auto info = database_ ? database_->find(fsm_uuid_) : std::nullopt;
    const std::string name = info ? info->name : std::string("Máquina de estados");
    for (Workspace& ws : workspaces_) {
        if (ws.kind != WorkspaceKind::StateMachine) continue;
        ws.name = name;
        ws.path = fsm_path_;
        requestWorkspace(ws.id);
        return;
    }
    Workspace ws;
    ws.id = next_workspace_id_++;
    ws.kind = WorkspaceKind::StateMachine;
    ws.name = name;
    ws.path = fsm_path_;
    workspaces_.push_back(std::move(ws));
    requestWorkspace(workspaces_.back().id);
}

// Una pestana por cada script abierto (y ninguna de los que se cerraron).
void EditorApp::syncScriptWorkspaces() {
    for (const ScriptTab& tab : script_tabs_) {
        const bool known = std::any_of(workspaces_.begin(), workspaces_.end(), [&](const Workspace& ws) {
            return ws.kind == WorkspaceKind::Script && ws.path == tab.path;
        });
        if (known) continue;
        Workspace ws;
        ws.id = next_workspace_id_++;
        ws.kind = WorkspaceKind::Script;
        ws.name = dialogs::utf8(tab.path.filename());
        ws.path = tab.path;
        workspaces_.push_back(std::move(ws));
    }
    bool lost_active = false;
    workspaces_.erase(std::remove_if(workspaces_.begin(), workspaces_.end(),
                                     [&](const Workspace& ws) {
                                         if (ws.kind != WorkspaceKind::Script) return false;
                                         const bool open = std::any_of(script_tabs_.begin(), script_tabs_.end(),
                                                                       [&](const ScriptTab& t) { return t.path == ws.path; });
                                         if (!open && ws.id == active_workspace_) lost_active = true;
                                         return !open;
                                     }),
                      workspaces_.end());
    if (lost_active) {
        active_workspace_ = -1;
        activateWorkspace(world_workspace_ >= 0 ? world_workspace_ : 0);
    }
}

// Una pestana por cada editor de nodos abierto (VFX, Shader Graph, Visual
// Script, Behavior Tree, Dialogo, Animator); se quita al cerrarlo.
EditorApp::GraphDoc EditorApp::graphDoc(GraphKind kind) {
    switch (kind) {
        case GraphKind::Vfx: return graphDocVfx();
        case GraphKind::ShaderGraph: return graphDocShaderGraph();
        case GraphKind::VisualScript: return graphDocVisualScript();
        case GraphKind::BehaviorTree: return graphDocBehaviorTree();
        case GraphKind::Dialogue: return graphDocDialogue();
        case GraphKind::Animator: {
            GraphDoc d;
            d.show = &show_animator_;
            d.focus = &animator_focus_;
            d.dirty = animator_dirty_;
            d.path = animator_path_;
            const auto info = database_ ? database_->find(animator_uuid_) : std::nullopt;
            d.name = info ? info->name : std::string("Animator");
            return d;
        }
        default: return {};
    }
}

void EditorApp::saveGraphDoc(GraphKind kind) {
    switch (kind) {
        case GraphKind::Vfx: saveVfxEditor(); break;
        case GraphKind::ShaderGraph: saveShaderGraphEditor(); break;
        case GraphKind::VisualScript: saveVisualScriptEditor(); break;
        case GraphKind::BehaviorTree: saveBehaviorTreeEditor(); break;
        case GraphKind::Dialogue: saveDialogueEditor(); break;
        case GraphKind::Animator: saveAnimatorEditor(); break;
        default: break;
    }
}

void EditorApp::syncGraphWorkspaces() {
    if (!has_project_) return;
    bool lost_active = false;
    for (int k = 0; k < static_cast<int>(GraphKind::Count); ++k) {
        const GraphKind kind = static_cast<GraphKind>(k);
        const GraphDoc doc = graphDoc(kind);
        const bool open = doc.show != nullptr && *doc.show;
        auto it = std::find_if(workspaces_.begin(), workspaces_.end(),
                               [&](const Workspace& ws) { return ws.kind == WorkspaceKind::Graph && ws.graph == kind; });
        if (open) {
            if (it == workspaces_.end()) {
                Workspace ws;
                ws.id = next_workspace_id_++;
                ws.kind = WorkspaceKind::Graph;
                ws.graph = kind;
                workspaces_.push_back(std::move(ws));
                it = workspaces_.end() - 1;
                requestWorkspace(it->id);  // recien abierto: delante
            }
            it->name = doc.name.empty() ? dialogs::utf8(doc.path.stem()) : doc.name;
            it->path = doc.path;
            if (doc.focus != nullptr && *doc.focus) {
                *doc.focus = false;
                requestWorkspace(it->id);
            }
        } else if (it != workspaces_.end()) {
            if (it->id == active_workspace_) lost_active = true;
            workspaces_.erase(it);
        }
    }
    if (lost_active) {
        active_workspace_ = -1;
        activateWorkspace(world_workspace_ >= 0 ? world_workspace_ : 0);
    }
}

bool EditorApp::beginGraphWorkspace(GraphKind kind, const char* title) {
    const Workspace* ws = findWorkspace(active_workspace_);
    if (ws == nullptr || ws->kind != WorkspaceKind::Graph || ws->graph != kind) {
        // Sin Begin: que los SetNextWindow* de quien llama no pasen a otra ventana.
        ImGui::GetCurrentContext()->NextWindowData.ClearFlags();
        return false;
    }
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->WorkPos);
    ImGui::SetNextWindowSize(viewport->WorkSize);
    ImGui::SetNextWindowViewport(viewport->ID);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoDocking |
                                   ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoSavedSettings;
    // ID propio (@ws): la ventana flotante/acoplada de antes queda en el .ini sin estorbar.
    const std::string id = std::string(title) + "@ws";
    if (!ImGui::Begin(id.c_str(), nullptr, flags)) {
        ImGui::End();
        return false;
    }
    return true;
}

// -----------------------------------------------------------------------------
// Cambiar de pestana
// -----------------------------------------------------------------------------

void EditorApp::requestWorkspace(int id) { pending_workspace_ = id; }

// Un dockspace que no se dibuja no esta "vivo": ImGui desacopla de el las
// ventanas que si se dibujan (las de todas las pestanas: Git, MCP,
// Terminal...), y si un area se queda vacia la borra. Con KeepAliveOnly
// siguen acopladas (ocultas) y el diseno de cada pestana queda intacto.
// Solo los que ya existen (KeepAliveOnly crearia uno vacio). Al principio
// del frame, antes de cualquier ventana. Tambien el de la pestana activa:
// las ventanas de todas las pestanas se dibujan antes que su dockspace (y
// una pestana puede cerrarse o cambiar a mitad de frame, antes de dibujar el
// suyo); sin esto se desacoplaban igual. Su DockSpace de verdad, despues,
// pone sus flags y lo actualiza (KeepAliveOnly no lo marca activo).
void EditorApp::keepInactiveDockspacesAlive() {
    const auto keep = [](ImGuiID id) {
        if (id != 0 && ImGui::DockBuilderGetNode(id) != nullptr) {
            ImGui::DockSpace(id, ImVec2(0.0f, 0.0f), ImGuiDockNodeFlags_KeepAliveOnly);
        }
    };
    // Al arrancar aun no se ha dibujado la Escena: el mismo id que en drawUi
    // (se llama desde alli, con la misma pila de ids).
    if (scene_dockspace_id_ == 0) scene_dockspace_id_ = ImGui::GetID("CramionDockspaceBlenderAreas");
    keep(scene_dockspace_id_);
    keep(ImHashStr(kPrefabDockspace));
    keep(ImHashStr(kScriptDockspace));
    keep(ImHashStr(kBlueprintDockspace));
}

void EditorApp::applyPendingWorkspace() {
    if (workspaces_.empty()) resetWorkspaces();
    if (pending_workspace_ >= 0) {
        const int id = pending_workspace_;
        pending_workspace_ = -1;
        activateWorkspace(id);
    }
    if (pending_play_) {
        pending_play_ = false;
        if (active_workspace_ == 0 && world_workspace_ == 0) enterPlay();
        pending_pause_ = false;  // si no se pudo entrar, la pausa no queda para el proximo Play
    }
}

void EditorApp::activateWorkspace(int id) {
    Workspace* ws = findWorkspace(id);
    if (ws == nullptr || id == active_workspace_) return;
    if (isPrefabLikeWorkspace(ws->kind) && playing()) {
        std::cerr << "[Prefab] Sal del modo Play para editar el prefab\n";
        return;
    }
    const WorkspaceKind kind = ws->kind;
    const std::filesystem::path script = ws->path;
    if (kind != WorkspaceKind::Script && kind != WorkspaceKind::StateMachine && kind != WorkspaceKind::Graph) {
        loadWorkspaceWorld(id);
    }
    // Cada pestana conserva su diseno y el editor de cada area: este frame
    // las areas aparecen sin llevarse el foco (beginArea) y el foco vuelve a
    // la ventana que lo tenia en esta pestana (promoteFocusedArea).
    workspace_switch_frame_ = ImGui::GetFrameCount();
    const auto focused = workspace_focus_.find(id);
    workspace_restore_focus_ = focused != workspace_focus_.end() ? focused->second : 0;
    active_workspace_ = id;
    flying_ = false;
    if (kind == WorkspaceKind::Script) {
        for (std::size_t i = 0; i < script_tabs_.size(); ++i) {
            if (script_tabs_[i].path != script) continue;
            active_script_tab_ = static_cast<int>(i);
            script_tabs_[i].select = true;
        }
    }
    updateTitle();
}

void EditorApp::returnToSceneWorkspace() {
    if (workspaces_.empty()) resetWorkspaces();
    pending_workspace_ = -1;
    loadWorkspaceWorld(0);
    activateWorkspace(0);
}

// Pone en world_ el mundo del espacio `id` (Escena o Prefab); el que habia se
// guarda en su pestana.
void EditorApp::loadWorkspaceWorld(int id) {
    if (id == world_workspace_) return;
    Workspace* target = findWorkspace(id);
    if (target == nullptr || target->kind == WorkspaceKind::Script || target->kind == WorkspaceKind::StateMachine ||
        target->kind == WorkspaceKind::Graph) {
        return;
    }
    flushCommit();

    // El cielo de lo que se ve ahora: el escenario del prefab lo copia (el
    // prefab se ve con la misma luz que en la escena).
    std::optional<ecs::Sky> sky;
    for (const entt::entity h : world_.registry().view<ecs::Sky>()) {
        if (!isStageHelper(world_.wrap(h).uuid())) {
            sky = world_.wrap(h).get<ecs::Sky>();
            break;
        }
    }
    if (!sky) {
        for (const entt::entity h : world_.registry().view<ecs::Sky>()) {
            sky = world_.wrap(h).get<ecs::Sky>();
            break;
        }
    }

    if (Workspace* owner = findWorkspace(world_workspace_)) {
        // Del historial (sin volver a serializar: los registros ya estan).
        owner->world = history_.sceneText(world_);
        owner->stashed = true;
        if (owner->kind == WorkspaceKind::Scene) owner->name = world_.sceneName();
        owner->scene_path = scene_path_;
        owner->dirty = dirty_;
        owner->history = std::move(history_);
        owner->undo_kinds = std::move(undo_kinds_);
        owner->redo_kinds = std::move(redo_kinds_);
        owner->terrain_undo = std::move(terrain_undo_);
        owner->terrain_redo = std::move(terrain_redo_);
        owner->selection = selection_;
        owner->active = active_;
        owner->camera = scene_.camera();
    }
    history_ = UndoHistory{};
    undo_kinds_.clear();
    redo_kinds_.clear();
    terrain_undo_.clear();
    terrain_redo_.clear();
    commit_pending_ = false;
    collider_wire_cache_.clear();
    hierarchy_rows_.clear();
    renaming_ = {};
    reveal_ = {};
    flying_ = false;
    inspected_material_ = {};
    inspected_render_texture_ = {};

    const ecs::DVec3 origin_before = world_.origin();
    // Otra escena en el mismo mundo: la secuencia comun de cambio de escena
    // (las teselas, celdas, malla de navegacion y GPU de terrenos de la otra
    // pestana fuera). Lo esculpido sin guardar se queda en memoria: es de la
    // pestana que se guarda aparte y vuelve con ella.
    resetSceneSystems(/*keep_terrain_edits=*/true);
    if (target->stashed) {
        ecs::deserializeWorld(world_, target->world);
        alignOriginAfterLoad(origin_before);
        target->world.clear();
        target->world.shrink_to_fit();
        target->stashed = false;
        scene_path_ = target->scene_path;
        dirty_ = target->dirty;
        history_ = std::move(target->history);
        undo_kinds_ = std::move(target->undo_kinds);
        redo_kinds_ = std::move(target->redo_kinds);
        terrain_undo_ = std::move(target->terrain_undo);
        terrain_redo_ = std::move(target->terrain_redo);
        selection_ = target->selection;
        active_ = target->active;
        if (target->camera) scene_.camera() = *target->camera;
        world_workspace_ = id;
        // Prefabs guardados en otra pestana: sus instancias se ponen al dia
        // (un paso de deshacer, como Aplicar).
        syncPrefabInstances();
    } else {
        // Prefab abierto por primera vez: su escenario.
        world_.clear();
        alignOriginAfterLoad(origin_before);
        world_.setSceneUuid(Uuid::generate());
        world_.setSceneName("Prefab " + target->name);
        world_workspace_ = id;
        ecs::Entity light = ecs::createLight(world_, ecs::LightType::Directional);
        light.setName("Luz del escenario");
        ecs::Entity environment = world_.create("Cielo del escenario");
        environment.add<ecs::Sky>() = sky.value_or(ecs::Sky{});
        environment.add<ecs::PostProcessing>();
        target->helpers = {light.uuid(), environment.uuid()};
        const std::string text = prefabText(target->prefab);
        ecs::Entity root = text.empty() ? ecs::Entity{} : ecs::instantiatePrefab(world_, text);
        if (!root.valid()) {
            std::cerr << "[Prefab] No se pudo leer " << target->name << " (vacio o danado)\n";
            root = world_.create(target->name);
        }
        root.setLocalPosition(Vec3{0.0f, 0.0f, 0.0f});
        target->root = root.uuid();
        target->built = true;
        scene_path_.clear();
        clearSelection();
        selectOnly(root.uuid());
        revealInHierarchy(root.uuid());
        resetUndo();
        dirty_ = false;
        scene_.placeCamera(Vec3{4.0f, 3.0f, 6.0f}, Vec3{0.0f, 1.0f, 0.0f});
        workspace_focus_frames_ = 3;  // cuando ya tenga actores (su tamano real)
        std::cout << "[Prefab] Editando " << target->name << " (Ctrl+S guarda y actualiza sus instancias)\n";
    }
    if (has_project_) physics_.start(world_);  // resetSceneSystems la paro: con el mundo nuevo
    renderer_.invalidateHistory();
    updateTitle();
}

// -----------------------------------------------------------------------------
// Guardar y cerrar
// -----------------------------------------------------------------------------

bool EditorApp::savePrefabWorkspace() {
    Workspace* ws = findWorkspace(world_workspace_);
    if (ws == nullptr || !isPrefabLikeWorkspace(ws->kind)) return false;
    if (playing()) {
        std::cerr << "[Prefab] Sal del modo Play para guardar el prefab\n";
        return false;
    }
    flushCommit();
    ecs::Entity root = world_.find(ws->root);
    if (!root.valid()) {
        std::cerr << "[Prefab] Se borro la raiz del prefab: Ctrl+Z para recuperarla antes de guardar\n";
        return false;
    }
    // Lo que quedo suelto (fuera de la raiz) tambien es del prefab.
    const std::vector<entt::entity> roots = world_.roots();
    int moved = 0;
    for (const entt::entity h : roots) {
        ecs::Entity e = world_.wrap(h);
        if (e == root || isStageHelper(e.uuid())) continue;
        e.setParent(root, true);
        ++moved;
    }
    if (moved > 0) std::cout << "[Prefab] " << moved << " objeto(s) suelto(s) movido(s) dentro de la raiz\n";
    const std::filesystem::path path = prefabPath(ws->prefab);
    if (path.empty()) {
        std::cerr << "[Prefab] El asset del prefab ya no existe\n";
        return false;
    }
    std::string error;
    const std::string text = ecs::applyInstance(world_, root, path, &error);
    if (text.empty()) {
        std::cerr << "[Prefab] No se pudo guardar " << dialogs::utf8(path.filename()) << ": " << error << "\n";
        return false;
    }
    // Los prefabs que usan este (anidado o variante) tambien cambian.
    forgetPrefabTexts();
    prefab_texts_[ws->prefab.toString()] = text;
    // Los enlaces nuevos no son un cambio del usuario.
    history_.sync(world_);
    dirty_ = false;
    std::cout << "[Prefab] " << dialogs::utf8(path.filename()) << " guardado (revision " << ecs::prefabRevision(text)
              << "): sus instancias de la escena se actualizan\n";
    updateTitle();
    return true;
}

void EditorApp::closeWorkspace(int id, bool save) {
    Workspace* ws = findWorkspace(id);
    if (ws == nullptr || ws->kind == WorkspaceKind::Scene) return;
    if (ws->kind == WorkspaceKind::StateMachine) {
        if (fsm_dirty_) saveStateMachineEditor();
        show_state_machine_ = false;
        const bool was_active = active_workspace_ == id;
        workspaces_.erase(std::remove_if(workspaces_.begin(), workspaces_.end(), [&](const Workspace& w) { return w.id == id; }),
                          workspaces_.end());
        if (was_active) {
            active_workspace_ = -1;
            activateWorkspace(world_workspace_ >= 0 ? world_workspace_ : 0);
        }
        return;
    }
    if (ws->kind == WorkspaceKind::Graph) {
        const GraphKind graph = ws->graph;
        const GraphDoc doc = graphDoc(graph);
        if (doc.dirty) saveGraphDoc(graph);  // como los scripts: cerrar guarda
        if (doc.show != nullptr) *doc.show = false;
        syncGraphWorkspaces();
        return;
    }
    if (ws->kind == WorkspaceKind::Script) {
        const std::filesystem::path path = ws->path;
        for (std::size_t i = 0; i < script_tabs_.size(); ++i) {
            if (script_tabs_[i].path != path) continue;
            // Como antes: cerrar con cambios los guarda (sin perder nada).
            if (script_tabs_[i].text != script_tabs_[i].saved) saveScript(script_tabs_[i]);
            if (script_tabs_[i].cpp) clangd_.close(script_tabs_[i].path);
            script_tabs_.erase(script_tabs_.begin() + static_cast<std::ptrdiff_t>(i));
            break;
        }
        active_script_tab_ = std::min(active_script_tab_, static_cast<int>(script_tabs_.size()) - 1);
        if (script_tabs_.empty()) show_script_editor_ = false;
        syncScriptWorkspaces();
        return;
    }
    const bool blueprint = ws->kind == WorkspaceKind::Blueprint;
    if (save) {
        if (playing()) {
            std::cerr << "[Prefab] Sal del modo Play para guardar el prefab\n";
            return;
        }
        loadWorkspaceWorld(id);
        // Blueprint: tambien su grafo y los datos de la clase.
        if (!(blueprint ? saveBlueprintWorkspace() : savePrefabWorkspace())) return;  // no se cierra si no se pudo guardar
    }
    if (blueprint) blueprint_editors_.erase(id);  // su Event Graph (sin guardar si se descarto)
    const bool was_active = active_workspace_ == id;
    if (world_workspace_ == id) {
        world_workspace_ = -1;  // su mundo se tira
        loadWorkspaceWorld(0);
    }
    workspaces_.erase(std::remove_if(workspaces_.begin(), workspaces_.end(), [&](const Workspace& w) { return w.id == id; }),
                      workspaces_.end());
    if (was_active || active_workspace_ == id) {
        active_workspace_ = -1;
        activateWorkspace(0);
    }
}

// -----------------------------------------------------------------------------
// Interfaz
// -----------------------------------------------------------------------------

// Las pestanas de los espacios de trabajo van en la barra superior, junto a
// los menus (drawWorkspaceTabs, EditorAreas.cpp); aqui queda la pregunta al
// cerrar un prefab con cambios.
void EditorApp::drawWorkspaceBar() {
    if (workspaces_.empty()) resetWorkspaces();
    ImGuiViewport* viewport = ImGui::GetMainViewport();
    if (workspace_close_popup_) {
        workspace_close_popup_ = false;
        ImGui::OpenPopup("Guardar el prefab##workspace_close");
    }
    ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("Guardar el prefab##workspace_close", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        const Workspace* ws = findWorkspace(workspace_close_ask_);
        if (ws == nullptr) {
            ImGui::CloseCurrentPopup();
        } else {
            const bool blueprint = ws->kind == WorkspaceKind::Blueprint;
            ImGui::Text(blueprint ? "El Blueprint \"%s\" tiene cambios sin guardar." : "El prefab \"%s\" tiene cambios sin guardar.",
                        ws->name.c_str());
            ImGui::TextDisabled(blueprint ? "Guardar escribe su Event Graph y actualiza todas sus instancias de la escena."
                                          : "Guardar actualiza todas sus instancias de la escena.");
            ImGui::Spacing();
            const int id = workspace_close_ask_;
            if (ImGui::Button("Guardar", ImVec2(110.0f, 0.0f))) {
                ImGui::CloseCurrentPopup();
                workspace_close_ask_ = -1;
                closeWorkspace(id, true);
            }
            ImGui::SameLine();
            if (ImGui::Button("Descartar", ImVec2(110.0f, 0.0f))) {
                ImGui::CloseCurrentPopup();
                workspace_close_ask_ = -1;
                closeWorkspace(id, false);
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancelar", ImVec2(110.0f, 0.0f)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
                ImGui::CloseCurrentPopup();
                workspace_close_ask_ = -1;
            }
        }
        ImGui::EndPopup();
    }
}

// Unreal: el arbol a la izquierda, la vista en el centro y los detalles a la
// derecha; abajo el Proyecto (para soltar modelos y prefabs) y la Consola.
void EditorApp::buildPrefabLayout(unsigned int dockspace_id) {
    if (theme::docking()) {
        buildTabbedLayout(dockspace_id);  // la del modo, con los paneles de un prefab (EditorUiModes.cpp)
        return;
    }
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::DockBuilderRemoveNode(dockspace_id);
    ImGui::DockBuilderAddNode(dockspace_id, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(dockspace_id, viewport->WorkSize);
    // Como el de la escena (Blender, un editor por area): Jerarquia y
    // Propiedades a la derecha; Proyecto y Consola abajo.
    ImGuiID center = dockspace_id;
    ImGuiID right = ImGui::DockBuilderSplitNode(center, ImGuiDir_Right, 0.25f, nullptr, &center);
    const ImGuiID outliner = ImGui::DockBuilderSplitNode(right, ImGuiDir_Up, 0.38f, nullptr, &right);
    ImGuiID bottom = ImGui::DockBuilderSplitNode(center, ImGuiDir_Down, 0.27f, nullptr, &center);
    const ImGuiID console = ImGui::DockBuilderSplitNode(bottom, ImGuiDir_Right, 0.36f, nullptr, &bottom);
    ImGui::DockBuilderDockWindow(panelTitle("Jerarquía").c_str(), outliner);
    ImGui::DockBuilderDockWindow(panelTitle("Inspector").c_str(), right);
    ImGui::DockBuilderDockWindow(panelTitle("Proyecto").c_str(), bottom);
    ImGui::DockBuilderDockWindow(panelTitle("Consola").c_str(), console);
    ImGui::DockBuilderDockWindow(panelTitle("Escena").c_str(), center);
    ImGui::DockBuilderFinish(dockspace_id);
}

void EditorApp::drawWorkspacePanels(float delta_seconds) {
    (void)delta_seconds;
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    game_view_visible_ = false;
    if (activeWorkspaceKind() == WorkspaceKind::Prefab) {
        const ImGuiID dock = ImHashStr(kPrefabDockspace);
        if (ImGui::DockBuilderGetNode(dock) == nullptr) buildPrefabLayout(dock);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, theme::kGap);
        ImGui::DockSpaceOverViewport(dock, viewport);
        ImGui::PopStyleColor();
        if (workspace_focus_frames_ > 0 && --workspace_focus_frames_ == 0) {
            if (const ecs::Entity root = prefabStageRoot(); root.valid()) {
                selectOnly(root.uuid());
                focusSelection();
            }
        }
        drawSceneView();
        if (show_hierarchy_) drawHierarchy();
        if (show_inspector_) drawInspector();
        if (show_project_) drawProject();
        if (show_console_) drawConsole();
    } else if (activeWorkspaceKind() == WorkspaceKind::Blueprint) {
        // Su propio dock (EditorBlueprint.cpp): Componentes, Mi Blueprint,
        // Ventana grafica / Event Graph, Detalles y Resultados de compilacion.
        drawBlueprintWorkspace();
    } else if (activeWorkspaceKind() == WorkspaceKind::StateMachine) {
        scene_view_visible_ = false;
        flying_ = false;
        drawStateMachineEditor();
    } else if (activeWorkspaceKind() == WorkspaceKind::Graph) {
        // Los editores de nodos se dibujan en su sitio de siempre (drawGraphEditors,
        // drawEffectsWindows...) y ocupan la ventana con beginGraphWorkspace.
        scene_view_visible_ = false;
        flying_ = false;
        if (show_animator_) drawAnimatorEditor();
    } else {
        const ImGuiID dock = ImHashStr(kScriptDockspace);
        const ImGuiDockNode* node = ImGui::DockBuilderGetNode(dock);
        if (node == nullptr || node->IsLeafNode()) buildScriptLayout(dock);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, theme::kGap);
        ImGui::DockSpaceOverViewport(dock, viewport, ImGuiDockNodeFlags_AutoHideTabBar);
        ImGui::PopStyleColor();
        const ImGuiDockNode* central = ImGui::DockBuilderGetCentralNode(dock);
        script_workspace_dock_ = central != nullptr ? central->ID : dock;
        scene_view_visible_ = false;
        flying_ = false;
        drawScriptEditor();
        drawScriptFileTree();
    }
    drawMcpWindow();
    drawTerminalWindow();
    drawDataPackWindow();
    drawBuildConfigsWindow();
    drawTouchInterfaceWindow();
    drawInputActionsWindow();
    drawAudioMixerWindow();
    drawExportProgress();
    drawImportProgress();
    drawModals();
    promoteFocusedArea();
}

// Arriba de la Jerarquia y en el Inspector de la raiz.
void EditorApp::drawPrefabStageBanner() {
    const Workspace* ws = findWorkspace(world_workspace_);
    if (ws == nullptr || ws->kind != WorkspaceKind::Prefab) return;
    ImGui::PushID("prefab_stage");
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->ChannelsSplit(2);
    draw->ChannelsSetCurrent(1);
    ImGui::Dummy(ImVec2(0.0f, 2.0f));
    ImGui::Indent(6.0f);
    ImGui::TextColored(theme::vec(theme::kPrefab), "Editando prefab");
    ImGui::SameLine();
    ImGui::TextUnformatted(ws->name.c_str());
    ImGui::BeginDisabled(playing());
    if (ImGui::SmallButton(dirty_ ? "Guardar *" : "Guardar")) savePrefabWorkspace();
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("Ctrl+S: escribe el .crprefab y actualiza todas sus instancias");
    ImGui::SameLine();
    if (ImGui::SmallButton("Volver a la escena")) requestWorkspace(0);
    ImGui::Unindent(6.0f);
    ImGui::Dummy(ImVec2(0.0f, 2.0f));
    draw->ChannelsSetCurrent(0);
    const ImVec2 end(start.x + width, ImGui::GetCursorScreenPos().y);
    draw->AddRectFilled(start, end, theme::withAlpha(theme::kPrefab, 30), 4.0f);  // modo prefab (azul, tema)
    draw->AddRect(start, end, theme::withAlpha(theme::kPrefab, 140), 4.0f);
    draw->ChannelsMerge();
    ImGui::PopID();
}

// -----------------------------------------------------------------------------
// Pestana de script: arbol de carpetas y assets a la derecha
// -----------------------------------------------------------------------------

void EditorApp::buildScriptLayout(unsigned int dockspace_id) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::DockBuilderRemoveNode(dockspace_id);
    ImGui::DockBuilderAddNode(dockspace_id, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(dockspace_id, viewport->WorkSize);
    ImGuiID center = dockspace_id;
    const ImGuiID right = ImGui::DockBuilderSplitNode(center, ImGuiDir_Right, 0.22f, nullptr, &center);
    ImGui::DockBuilderDockWindow(panelTitle("Archivos").c_str(), right);
    ImGui::DockBuilderFinish(dockspace_id);
}

void EditorApp::rebuildFileTree(FileTreeNode& node, int depth) {
    node.children.clear();
    if (depth > 24) return;
    std::error_code e;
    for (std::filesystem::directory_iterator it(node.path, std::filesystem::directory_options::skip_permission_denied, e);
         !e && it != std::filesystem::directory_iterator(); it.increment(e)) {
        FileTreeNode child;
        child.path = it->path();
        child.name = dialogs::utf8(child.path.filename());
        if (child.name.empty() || child.name[0] == '.' || lowerText(dialogs::utf8(child.path.extension())) == ".meta") continue;
        std::error_code fe;
        child.folder = it->is_directory(fe);
        if (child.folder) rebuildFileTree(child, depth + 1);
        node.children.push_back(std::move(child));
    }
    // Carpetas primero, luego por nombre (como el Explorador).
    std::sort(node.children.begin(), node.children.end(), [](const FileTreeNode& a, const FileTreeNode& b) {
        if (a.folder != b.folder) return a.folder;
        return lowerText(a.name) < lowerText(b.name);
    });
}

// Devuelve true si se pidio cambiar algo que invalida el arbol (no seguir dibujando).
bool EditorApp::drawFileTreeNode(const FileTreeNode& node, const std::filesystem::path& active, const std::string& filter) {
    if (!subtreeMatches(node, filter)) return false;
    const std::string ext = lowerText(dialogs::utf8(node.path.extension()));
    const float icon_size = ImGui::GetTextLineHeight();
    ImGui::PushID(node.name.c_str());
    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_SpanAvailWidth;
    Icon icon = Icon::FolderClosed;
    ImU32 tint = IM_COL32(230, 190, 90, 255);
    if (node.folder) {
        flags |= ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick;
        // Abiertas: buscando, o si dentro esta el script que se edita.
        const std::string folder = dialogs::utf8(node.path);
        const std::string inside = dialogs::utf8(active);
        if (!filter.empty() || (!inside.empty() && inside.rfind(folder, 0) == 0)) ImGui::SetNextItemOpen(true, ImGuiCond_Always);
    } else {
        flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
        if (node.path == active) flags |= ImGuiTreeNodeFlags_Selected;
        icon = fileIcon(ext, tint);
    }
    // Hueco delante del nombre para el icono.
    const std::string label = "      " + node.name;
    const bool open = ImGui::TreeNodeEx("##node", flags, "%s", label.c_str());
    if (node.folder && open) icon = Icon::FolderOpen;
    const ImVec2 min = ImGui::GetItemRectMin();
    imgui_.drawIcon(ImGui::GetWindowDrawList(), icon,
                    ImVec2(min.x + ImGui::GetTreeNodeToLabelSpacing(),
                           min.y + (ImGui::GetItemRectSize().y - icon_size) * 0.5f),
                    icon_size, tint);
    bool changed = false;
    const std::string relative = assetRelative(node.path);
    if (!node.folder) {
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("%s", relative.c_str());
        // Un clic en un script lo abre; doble clic en un prefab o escena, tambien.
        if (isCodeFile(ext) && ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            openScript(node.path);  // doble clic: se abre en su pestana
            changed = true;
        } else if (isCodeFile(ext) && ImGui::IsItemClicked(ImGuiMouseButton_Left) && node.path != active) {
            openScript(node.path);
            changed = true;
        } else if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            if (ext == ".crprefab" && database_) {
                for (const assets::AssetInfo& info : database_->all()) {
                    if (info.path == node.path) openPrefabWorkspace(info.uuid);
                }
            } else if (ext == ".crscene") {
                runOrAskToSave(PendingAction::OpenScene, node.path);
                changed = true;
            }
        }
        // Arrastrar la ruta (p. ej. a un campo del Inspector que acepte scripts).
        if (isCodeFile(ext) && ImGui::BeginDragDropSource()) {
            const std::string path = dialogs::utf8(node.path);
            ImGui::SetDragDropPayload(kScriptPayload, path.c_str(), path.size() + 1);
            ImGui::TextUnformatted(node.name.c_str());
            ImGui::EndDragDropSource();
        }
    }
    if (ImGui::BeginPopupContextItem("##menu")) {
        if (node.folder && ImGui::MenuItem("Nuevo script C++ aqui")) {
            createCppScriptAsset(node.path, {});
            file_tree_time_ = -10.0;
            changed = true;
        }
        if (!node.folder && isCodeFile(ext) && ImGui::MenuItem("Abrir")) {
            openScript(node.path);
            changed = true;
        }
        if (ImGui::MenuItem("Copiar ruta (dentro de Assets)")) ImGui::SetClipboardText(relative.c_str());
        if (ImGui::MenuItem(node.folder ? "Buscar esta carpeta en el Proyecto"
                                         : (isCodeFile(ext) ? "Buscar este script en el Proyecto" : "Buscar en el Proyecto"))) {
            revealInProject(node.path);
            changed = true;
        }
        if (node.path != project_.assetsFolder()) {
            ImGui::Separator();
            if (ImGui::MenuItem("Borrar", "Supr")) {
                requestDelete({node.path});
                changed = true;
            }
        }
        ImGui::EndPopup();
    }
    // Supr con el raton encima (o sobre el script abierto).
    if (node.path != project_.assetsFolder() && ImGui::IsKeyPressed(ImGuiKey_Delete, false) && !ImGui::GetIO().WantTextInput &&
        ImGui::IsWindowFocused() && (ImGui::IsItemHovered() || (!node.folder && node.path == active && !ImGui::IsAnyItemHovered()))) {
        requestDelete({node.path});
    }
    if (node.folder && open) {
        for (const FileTreeNode& child : node.children) {
            if (changed) break;
            changed = drawFileTreeNode(child, active, filter);
        }
        ImGui::TreePop();
    }
    ImGui::PopID();
    return changed;
}

void EditorApp::drawScriptFileTree() {
    if (!ImGui::Begin(panelTitle("Archivos").c_str())) {
        ImGui::End();
        return;
    }
    // El arbol se rehace si cambia la base de datos o cada pocos segundos
    // (archivos creados fuera del editor).
    const double now = ImGui::GetTime();
    if (file_tree_version_ != database_version_ || now - file_tree_time_ > 3.0 || file_tree_.path != project_.assetsFolder()) {
        file_tree_version_ = database_version_;
        file_tree_time_ = now;
        file_tree_.path = project_.assetsFolder();
        file_tree_.name = "Assets";
        file_tree_.folder = true;
        rebuildFileTree(file_tree_, 0);
    }
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputTextWithHint("##filtro", "Buscar archivo...", &file_tree_filter_);
    ImGui::Separator();
    ImGui::BeginChild("##tree");
    const std::string filter = lowerText(file_tree_filter_);
    ImGui::SetNextItemOpen(true, ImGuiCond_Once);
    drawFileTreeNode(file_tree_, activeScriptWorkspace(), filter);
    ImGui::EndChild();
    ImGui::End();
}

}  // namespace cramion::editor
