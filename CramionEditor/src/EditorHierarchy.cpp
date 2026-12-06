// Ventana Jerarquia (como la de Unity): el arbol del mundo en orden, con
// multiseleccion, arrastrar para emparentar o reordenar, renombrar en el
// sitio, activo atenuado, busqueda y menu Crear.

#include "EditorApp.h"

#include "BlenderUi.h"

#include "Dialogs.h"

#include <imgui.h>
#include <imgui_internal.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cctype>
#include <cstring>

namespace cramion::editor {

namespace {


std::string lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

// Donde cae lo arrastrado respecto a una fila: antes, dentro o despues.
enum class DropZone { Before, Inside, After };

DropZone dropZone() {
    const float top = ImGui::GetItemRectMin().y;
    const float height = ImGui::GetItemRectSize().y;
    const float y = ImGui::GetMousePos().y - top;
    if (y < height * 0.25f) return DropZone::Before;
    if (y > height * 0.75f) return DropZone::After;
    return DropZone::Inside;
}

}  // namespace

Icon EditorApp::entityIcon(const ecs::Entity& e, ImU32& tint) const {
    // Iconos en gris claro; color solo donde dice algo (luces en amarillo,
    // prefabs en azul, fisica en verde).
    tint = theme::kLabel;
    if (e.has<ecs::PrefabInstance>()) {
        tint = theme::kPrefab;
        return Icon::ColliderBox;  // cubo azul: raiz de una instancia de prefab
    }
    if (const ecs::Light* light = e.tryGet<ecs::Light>()) {
        tint = theme::kYellow;
        return light->type == ecs::LightType::Directional ? Icon::DirectionalLight
               : light->type == ecs::LightType::Spot      ? Icon::SpotLight
                                                          : Icon::PointLight;
    }
    if (e.has<ecs::Camera>()) {
        tint = theme::kText;
        return Icon::Camera;
    }
    if (e.has<terrain::Terrain>()) {
        tint = IM_COL32(140, 200, 110, 255);
        return Icon::Terrain;
    }
    if (e.has<water::WaterBody>()) {
        tint = IM_COL32(80, 180, 255, 255);
        return Icon::FogVolume;
    }
    if (e.has<cinema::VirtualCamera>()) {
        tint = IM_COL32(120, 190, 255, 255);
        return Icon::Camera;
    }
    if (e.has<cinema::DollyTrack>() || e.has<cinema::DollyCart>()) {
        tint = IM_COL32(255, 196, 64, 255);
        return Icon::Waypoint;
    }
    if (e.has<cinema::CinematicSequence>()) {
        tint = IM_COL32(255, 120, 120, 255);
        return Icon::Camera;
    }
    if (e.has<physics::ParticleSystem>()) {
        tint = IM_COL32(255, 160, 90, 255);
        return Icon::ParticleSystem;
    }
    if (e.has<ecs::Decal>()) {
        tint = IM_COL32(255, 170, 60, 255);
        return Icon::Decal;
    }
    if (e.has<physics::Rigidbody>()) {
        tint = IM_COL32(145, 244, 139, 255);
        return Icon::Rigidbody;
    }
    if (const physics::BoxCollider* box = e.tryGet<physics::BoxCollider>(); box != nullptr && !e.has<ecs::MeshRenderer>()) {
        tint = box->material.is_trigger ? IM_COL32(110, 190, 255, 255) : IM_COL32(145, 244, 139, 255);
        return box->material.is_trigger ? Icon::TriggerVolume : Icon::ColliderBox;
    }
    if (e.has<ecs::Animator>()) {
        tint = theme::kLabel;
        return Icon::SkinnedMesh;
    }
    if (e.has<ecs::MeshRenderer>()) {
        tint = theme::kLabel;
        return Icon::MeshRenderer;
    }
    if (e.has<ecs::Sky>() || e.has<ecs::PostProcessing>() || e.has<ecs::Weather>()) {
        tint = IM_COL32(120, 220, 230, 255);
        return Icon::AmbientLight;
    }
    return e.childCount() > 0 ? Icon::FolderClosed : Icon::AssetBrowser;
}

void EditorApp::drawHierarchy() {
    // Como el Outliner de Blender: buscar y crear en la cabecera del area.
    bool open_create = false;
    const auto header = [&] {
        const float button = ImGui::GetFrameHeight();
        theme::searchBox("buscar", hierarchy_filter_, "Buscar...",
                         std::max(ImGui::GetContentRegionAvail().x - button - 10.0f, 60.0f));
        ImGui::SameLine(0.0f, 4.0f);
        if (blender::iconButton("##crear", blender::Glyph::Plus, false, "Crear objeto")) open_create = true;
    };
    if (!beginArea(AreaEditor::Hierarchy, &show_hierarchy_, 0, header)) {
        endArea();
        return;
    }
    drawPrefabStageBanner();  // solo en la pestana de un prefab

    if (open_create) ImGui::OpenPopup("crear_menu");
    drawHierarchyContents({});
    endArea();
}

// El arbol sin su ventana (y sin la cabecera): `root_filter` valido = solo esa
// rama. El menu "crear_menu" lo abre quien llama.
void EditorApp::drawHierarchyContents(ecs::Entity root_filter) {
    hierarchy_root_filter_ = root_filter.valid() ? root_filter.uuid() : Uuid{};
    if (ImGui::BeginPopup("crear_menu")) {
        const ecs::Entity parent = world_.find(active_);
        const auto item = [&](const char* label, int kind) {
            if (ImGui::MenuItem(label)) createEntity(kind, parent);
        };
        item("Vacío", 0);
        item("Cubo", 1);
        item("Esfera", 2);
        item("Plano", 3);
        item("Cilindro", 4);
        item("Cápsula", 5);
        ImGui::Separator();
        item("Luz direccional", 6);
        item("Luz puntual", 7);
        item("Foco", 8);
        item("Cámara", 9);
        ImGui::Separator();
        item("Decal (estampa)", 10);
        item("Charco", 11);
        item("Humedad", 12);
        ImGui::Separator();
        item("Vehículo (4 ruedas)", 17);
        if (ImGui::MenuItem("Terreno")) createTerrainEntity();
        if (ImGui::MenuItem("Terreno grande (teselas)")) createTerrainGridEntity();
        if (ImGui::MenuItem("Vegetación (bosque)")) createFoliageEntity();
        if (ImGui::MenuItem("Mundo de bloques")) createVoxelWorldEntity();
        if (ImGui::MenuItem("Fuego (incendio)")) createFireEntity();
        if (ImGui::MenuItem("Volumen de niebla")) createFogVolumeEntity();
        if (ImGui::BeginMenu("Spline")) {
            if (ImGui::MenuItem("Carretera")) createSplineObject(0);
            if (ImGui::MenuItem("Camino")) createSplineObject(1);
            if (ImGui::MenuItem("Río (cauce por spline)")) createSplineObject(2);
            if (ImGui::MenuItem("Muro")) createSplineObject(3);
            if (ImGui::MenuItem("Valla")) createSplineObject(4);
            if (ImGui::MenuItem("Tubería")) createSplineObject(5);
            if (ImGui::MenuItem("Raíles")) createSplineObject(6);
            if (ImGui::MenuItem("Cinta")) createSplineObject(7);
            ImGui::Separator();
            if (ImGui::MenuItem("Spline vacía (solo la curva)")) createSplineObject(-1);
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Agua")) {
            if (ImGui::MenuItem("Océano / playa")) createWaterEntity(0);
            if (ImGui::MenuItem("Lago")) createWaterEntity(1);
            if (ImGui::MenuItem("Río")) createWaterEntity(2);
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Líquidos")) {
            if (ImGui::MenuItem("Grifo de agua (emisor)")) createFluidEntity(0);
            if (ImGui::MenuItem("Bloque de agua (cae y salpica)")) createFluidEntity(1);
            if (ImGui::MenuItem("Chorro de miel")) createFluidEntity(2);
            if (ImGui::MenuItem("Chorro de lava")) createFluidEntity(3);
            ImGui::Separator();
            if (ImGui::MenuItem("Mundo de líquidos (ajustes)")) createFluidEntity(4);
            if (ImGui::MenuItem("Desagüe")) createFluidEntity(5);
            if (ImGui::MenuItem("Tanque de demostración")) createFluidEntity(6);
            ImGui::EndMenu();
        }
        drawNavigationCreateMenu();
        drawUiCreateMenu();
        ImGui::EndPopup();
    }
    ImGui::Separator();

    ImGui::BeginChild("tree", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None);

    // Revelar: abrir los padres de la entidad elegida en la vista.
    if (reveal_.valid()) {
        const ecs::Entity target = world_.find(reveal_);
        if (!target.valid()) reveal_ = {};
    }

    // Solo se dibujan las filas que se ven (ImGuiListClipper): con miles de
    // objetos el coste es el de las ~40 filas de la ventana, no el del mundo.
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4.0f, 1.0f));
    theme::pushSelectionColors();  // seleccion en rojo (tema)
    buildHierarchyRows();
    if (!hierarchy_filter_.empty()) {
        // Busqueda: lista plana de coincidencias (como Unity).
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(hierarchy_rows_.size()));
        while (clipper.Step()) {
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                const entt::entity handle = hierarchy_rows_[static_cast<std::size_t>(i)].entity;
                if (!world_.valid(handle)) continue;
                const ecs::Entity e = world_.wrap(handle);
                const Uuid uuid = e.uuid();
                ImGui::PushID(static_cast<int>(entt::to_integral(handle)));
                if (ImGui::Selectable(e.name().c_str(), isSelected(uuid))) {
                    if (ImGui::GetIO().KeyCtrl) toggleSelection(uuid);
                    else selectOnly(uuid);
                }
                ImGui::PopID();
            }
        }
    } else {
        // La fila que se renombra se dibuja siempre (su campo de texto) y la
        // que se revela se lleva a la vista.
        const auto row_of = [&](const Uuid& uuid) {
            const ecs::Entity target = uuid.valid() ? world_.find(uuid) : ecs::Entity{};
            for (std::size_t i = 0; target.valid() && i < hierarchy_rows_.size(); ++i) {
                if (hierarchy_rows_[i].entity == target.handle()) return static_cast<int>(i);
            }
            return -1;
        };
        const int renaming_row = row_of(renaming_);
        const int reveal_row = row_of(reveal_);
        const std::vector<HierarchyRow> rows = hierarchy_rows_;  // copia: una fila puede cambiar el mundo
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(rows.size()));
        if (renaming_row >= 0) clipper.IncludeItemByIndex(renaming_row);
        if (reveal_row >= 0) clipper.IncludeItemByIndex(reveal_row);
        while (clipper.Step()) {
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                drawHierarchyRow(rows[static_cast<std::size_t>(i)], i == reveal_row);
            }
        }
    }
    ImGui::PopStyleColor(3);
    ImGui::PopStyleVar();
    reveal_ = {};

    // Espacio vacio debajo: soltar = raiz al final; clic = deseleccionar;
    // clic derecho = crear.
    const ImVec2 rest = ImGui::GetContentRegionAvail();
    ImGui::InvisibleButton("##empty", ImVec2(std::max(rest.x, 1.0f), std::max(rest.y, 40.0f)));
    if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
        clearSelection();
    }
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kEntityPayload)) {
            (void)payload;
            for (ecs::Entity e : draggedEntities()) {
                e.setParent({}, true, -1);
            }
            commit();
        }
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kAssetPayload)) {
            AssetPayload asset{};
            std::memcpy(&asset, payload->Data, sizeof(asset));
            if (asset.type == assets::AssetType::Model) instantiateAsset(asset.uuid, {}, std::nullopt);
            if (asset.type == assets::AssetType::Prefab) instantiatePrefabAsset(asset.uuid, {}, std::nullopt);
            if (asset.type == assets::AssetType::Environment) assignEnvironment(asset.uuid);
        }
        ImGui::EndDragDropTarget();
    }
    if (ImGui::BeginPopupContextItem("##empty_menu")) {
        const auto item = [&](const char* label, int kind) {
            if (ImGui::MenuItem(label)) createEntity(kind, {});
        };
        item("Crear vacío", 0);
        item("Cubo", 1);
        item("Esfera", 2);
        item("Plano", 3);
        item("Luz puntual", 7);
        item("Foco", 8);
        item("Cámara", 9);
        ImGui::Separator();
        item("Decal (estampa)", 10);
        item("Charco", 11);
        item("Humedad", 12);
        ImGui::Separator();
        item("Vehículo (4 ruedas)", 17);
        if (ImGui::MenuItem("Terreno")) createTerrainEntity();
        if (ImGui::MenuItem("Terreno grande (teselas)")) createTerrainGridEntity();
        if (ImGui::MenuItem("Vegetación (bosque)")) createFoliageEntity();
        if (ImGui::MenuItem("Mundo de bloques")) createVoxelWorldEntity();
        if (ImGui::MenuItem("Fuego (incendio)")) createFireEntity();
        if (ImGui::MenuItem("Volumen de niebla")) createFogVolumeEntity();
        if (ImGui::BeginMenu("Spline")) {
            if (ImGui::MenuItem("Carretera")) createSplineObject(0);
            if (ImGui::MenuItem("Camino")) createSplineObject(1);
            if (ImGui::MenuItem("Río (cauce por spline)")) createSplineObject(2);
            if (ImGui::MenuItem("Muro")) createSplineObject(3);
            if (ImGui::MenuItem("Valla")) createSplineObject(4);
            if (ImGui::MenuItem("Tubería")) createSplineObject(5);
            if (ImGui::MenuItem("Raíles")) createSplineObject(6);
            if (ImGui::MenuItem("Cinta")) createSplineObject(7);
            ImGui::Separator();
            if (ImGui::MenuItem("Spline vacía (solo la curva)")) createSplineObject(-1);
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Agua")) {
            if (ImGui::MenuItem("Océano / playa")) createWaterEntity(0);
            if (ImGui::MenuItem("Lago")) createWaterEntity(1);
            if (ImGui::MenuItem("Río")) createWaterEntity(2);
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Líquidos")) {
            if (ImGui::MenuItem("Grifo de agua (emisor)")) createFluidEntity(0);
            if (ImGui::MenuItem("Bloque de agua (cae y salpica)")) createFluidEntity(1);
            if (ImGui::MenuItem("Chorro de miel")) createFluidEntity(2);
            if (ImGui::MenuItem("Chorro de lava")) createFluidEntity(3);
            ImGui::Separator();
            if (ImGui::MenuItem("Mundo de líquidos (ajustes)")) createFluidEntity(4);
            if (ImGui::MenuItem("Desagüe")) createFluidEntity(5);
            if (ImGui::MenuItem("Tanque de demostración")) createFluidEntity(6);
            ImGui::EndMenu();
        }
        drawNavigationCreateMenu();
        drawUiCreateMenu();
        if (!clipboard_.empty() && ImGui::MenuItem("Pegar")) pasteClipboard();
        ImGui::EndPopup();
    }
    ImGui::EndChild();

    // Atajos de la jerarquia (con la ventana enfocada).
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) && !ImGui::GetIO().WantTextInput) {
        ImGuiIO& io = ImGui::GetIO();
        if (ImGui::IsKeyPressed(ImGuiKey_Delete)) deleteSelection();
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_D, false)) duplicateSelection();
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_C, false)) copySelection();
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_V, false)) pasteClipboard();
        if (ImGui::IsKeyPressed(ImGuiKey_F2) && active_.valid()) {
            renaming_ = active_;
            rename_buffer_ = world_.find(active_).name();
            rename_focus_ = true;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_F, false)) focusSelection();
    }
    hierarchy_root_filter_ = {};
}

// Filas del arbol en orden (padre antes que hijos) bajando solo por los
// nodos abiertos. El estado abierto lo guarda ImGui por el ID de la fila.
void EditorApp::buildHierarchyRows() {
    hierarchy_rows_.clear();
    if (!hierarchy_filter_.empty()) {
        const std::string needle = lower(hierarchy_filter_);
        world_.forEachDepthFirst([&](ecs::Entity e) {
            if (isStageHelper(e.uuid())) return;
            if (lower(e.name()).find(needle) != std::string::npos) {
                hierarchy_rows_.push_back(HierarchyRow{e.handle(), 0});
            }
        });
        return;
    }
    const ecs::Entity reveal_target = reveal_.valid() ? world_.find(reveal_) : ecs::Entity{};
    ImGuiStorage* storage = ImGui::GetStateStorage();
    std::vector<HierarchyRow> stack;
    // drawHierarchyContents con una rama: solo esa raiz (y lo de debajo).
    const ecs::Entity only = hierarchy_root_filter_.valid() ? world_.find(hierarchy_root_filter_) : ecs::Entity{};
    std::vector<entt::entity> only_root;
    if (only.valid()) only_root.push_back(only.handle());
    const std::vector<entt::entity>& roots = only.valid() ? only_root : world_.roots();
    for (auto it = roots.rbegin(); it != roots.rend(); ++it) {
        const ecs::Entity root = world_.wrap(*it);
        // Las teselas de un Terreno grande las pone y quita el streaming: no
        // salen (se eligen con un clic en la Escena).
        if (root.get<ecs::EntityInfo>().transient) continue;
        if (!isStageHelper(root.uuid())) stack.push_back(HierarchyRow{*it, 0});
    }
    while (!stack.empty()) {
        const HierarchyRow row = stack.back();
        stack.pop_back();
        if (!world_.valid(row.entity)) continue;
        hierarchy_rows_.push_back(row);
        const ecs::Entity e = world_.wrap(row.entity);
        const std::vector<entt::entity>& children = e.children();
        if (children.empty()) continue;
        const ImGuiID id = ImGui::GetID(hierarchyRowId(row.entity));
        if (reveal_target.valid() && e.isAncestorOf(reveal_target)) storage->SetInt(id, 1);
        if (storage->GetInt(id, 0) == 0) continue;
        for (auto it = children.rbegin(); it != children.rend(); ++it) {
            stack.push_back(HierarchyRow{*it, row.depth + 1});
        }
    }
}

const void* EditorApp::hierarchyRowId(entt::entity entity) {
    // ID numerico del handle: nada de cadenas por fila y por frame.
    return reinterpret_cast<const void*>(static_cast<std::uintptr_t>(entt::to_integral(entity)) + 1);
}

void EditorApp::drawHierarchyRow(const HierarchyRow& row, bool scroll_to) {
    if (!world_.valid(row.entity)) return;  // borrada por una fila anterior
    ecs::Entity entity = world_.wrap(row.entity);
    const Uuid uuid = entity.uuid();
    const void* id = hierarchyRowId(row.entity);
    const float indent = static_cast<float>(row.depth) * ImGui::GetStyle().IndentSpacing;
    if (indent > 0.0f) ImGui::Indent(indent);
    struct Unindent {
        float amount;
        ~Unindent() {
            if (amount > 0.0f) ImGui::Unindent(amount);
        }
    } unindent{indent};

    // Sin TreePush: la sangria la pone la profundidad de la fila.
    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick |
                               ImGuiTreeNodeFlags_SpanFullWidth | ImGuiTreeNodeFlags_FramePadding |
                               ImGuiTreeNodeFlags_NoTreePushOnOpen;
    if (entity.childCount() == 0) {
        flags |= ImGuiTreeNodeFlags_Leaf;
    }
    const bool selected = isSelected(uuid);
    if (selected) {
        flags |= ImGuiTreeNodeFlags_Selected;
    }

    const bool active = entity.activeInHierarchy();
    // Instancias de prefab en azul (como Unity); rojo si su asset ya no existe.
    const bool prefab = entity.has<ecs::PrefabInstance>() || entity.has<ecs::PrefabLink>();
    if (prefab) {
        const ecs::Entity root = ecs::prefabRoot(entity);
        const bool missing = root.valid() && prefabPath(root.get<ecs::PrefabInstance>().prefab.uuid).empty();
        ImVec4 color = missing ? ImVec4(0.92f, 0.40f, 0.40f, 1.0f) : ImVec4(0.45f, 0.70f, 1.0f, 1.0f);
        if (!active) color.w = 0.5f;
        ImGui::PushStyleColor(ImGuiCol_Text, color);
    } else if (!active) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    }
    const bool renaming = renaming_ == uuid;
    // El nodo sin texto: el icono y el nombre se dibujan despues en su sitio
    // exacto. Con SpanFullWidth el rectangulo del item empieza en el borde
    // de la ventana (sin la sangria), asi que la posicion de la flecha se
    // toma del cursor antes del nodo.
    const float row_x = ImGui::GetCursorScreenPos().x;
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(4.0f, 2.0f));
    const float label_x = row_x + ImGui::GetTreeNodeToLabelSpacing();  // justo despues de la flecha
    ImGui::TreeNodeEx(id, flags, "%s", "");
    if (scroll_to) ImGui::SetScrollHereY(0.5f);
    ImGui::PopStyleVar();
    const ImU32 text_color = ImGui::GetColorU32(ImGuiCol_Text);
    if (prefab || !active) {
        ImGui::PopStyleColor();
    }

    {
        // Icono de lo que es (luz, camara, malla, fisica...) y el nombre.
        const ImVec2 row_min = ImGui::GetItemRectMin();
        const ImVec2 row_max = ImGui::GetItemRectMax();
        const float row_h = row_max.y - row_min.y;
        const float icon_size = std::max(row_h - 4.0f, 8.0f);
        const float name_x = label_x + icon_size + 4.0f;
        {
            ImDrawList* draw = ImGui::GetWindowDrawList();
            // Seleccionada: barra azul al borde izquierdo (la del objeto activo, entera).
            if (selected) {
                const bool is_active = active_ == uuid;
                draw->AddRectFilled(ImVec2(row_min.x, row_min.y + 1.0f), ImVec2(row_min.x + 2.0f, row_max.y - 1.0f),
                                    is_active ? theme::kAccent : theme::withAlpha(theme::kAccent, 140));
            }
            ImU32 tint = IM_COL32_WHITE;
            const Icon icon = entityIcon(entity, tint);
            if (!entity.activeInHierarchy()) tint = (tint & 0x00FFFFFFu) | 0x70000000u;
            const ImVec2 icon_pos(label_x, row_min.y + (row_h - icon_size) * 0.5f);
            // Raiz de un prefab anidado: su propio icono (caja dentro de caja).
            if (!drawPrefabEntityIcon(draw, entity, icon_pos, icon_size, tint)) imgui_.drawIcon(draw, icon, icon_pos, icon_size, tint);
            if (!renaming) {
                const std::string& label = entity.name();
                const ImVec2 text_pos(name_x, row_min.y + (row_h - ImGui::GetTextLineHeight()) * 0.5f);
                const ImVec4 clip(row_min.x, row_min.y, row_max.x - 2.0f, row_max.y);
                draw->AddText(nullptr, 0.0f, text_pos, text_color, label.c_str(), label.c_str() + label.size(), 0.0f, &clip);
            }
        }

        // Seleccion (no al abrir con la flecha).
        if (ImGui::IsItemClicked(ImGuiMouseButton_Left) && !ImGui::IsItemToggledOpen()) {
            ImGuiIO& io = ImGui::GetIO();
            if (io.KeyCtrl) {
                toggleSelection(uuid);
            } else if (io.KeyShift && active_.valid()) {
                // Rango en el orden de las filas del arbol.
                const ecs::Entity anchor = world_.find(active_);
                std::ptrdiff_t a = -1;
                std::ptrdiff_t b = -1;
                for (std::size_t i = 0; i < hierarchy_rows_.size(); ++i) {
                    if (anchor.valid() && hierarchy_rows_[i].entity == anchor.handle()) a = static_cast<std::ptrdiff_t>(i);
                    if (hierarchy_rows_[i].entity == row.entity) b = static_cast<std::ptrdiff_t>(i);
                }
                if (a >= 0 && b >= 0) {
                    selection_.clear();
                    for (std::ptrdiff_t i = std::min(a, b); i <= std::max(a, b); ++i) {
                        const entt::entity h = hierarchy_rows_[static_cast<std::size_t>(i)].entity;
                        if (world_.valid(h)) selection_.push_back(world_.wrap(h).uuid());
                    }
                } else {
                    toggleSelection(uuid);
                }
            } else {
                // Al soltar, si no se arrastra: asi arrastrar otra fila no
                // cambia la seleccion (p. ej. a un campo del Inspector).
                pending_select_only_ = uuid;
            }
        }
        if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) &&
            entity.childCount() == 0) {
            selectOnly(uuid);
            focusSelection();
        }

        // Arrastrar: la seleccion (si la fila esta seleccionada) o solo esta,
        // sin tocar la seleccion.
        if (ImGui::BeginDragDropSource()) {
            drag_single_ = selected ? Uuid{} : uuid;
            ImGui::SetDragDropPayload(kEntityPayload, &uuid, sizeof(Uuid));
            ImGui::Text("%s%s", entity.name().c_str(),
                        selected && selection_.size() > 1
                            ? (" (+" + std::to_string(selection_.size() - 1) + ")").c_str()
                            : "");
            ImGui::EndDragDropSource();
        }
        if (pending_select_only_ == uuid) {
            if (ImGui::IsDragDropActive()) {
                pending_select_only_ = {};  // se arrastra toda la seleccion
            } else if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
                if (ImGui::IsItemHovered()) selectOnly(uuid);
                pending_select_only_ = {};
            }
        }
        // Soltar: antes / dentro / despues de esta fila (linea de insercion).
        if (ImGui::BeginDragDropTarget()) {
            const DropZone zone = dropZone();
            const ImVec2 min = ImGui::GetItemRectMin();
            const ImVec2 max = ImGui::GetItemRectMax();
            ImDrawList* draw = ImGui::GetWindowDrawList();
            const ImU32 accent = theme::kYellow;  // destino al soltar
            if (const ImGuiPayload* payload =
                    ImGui::AcceptDragDropPayload(kEntityPayload, ImGuiDragDropFlags_AcceptBeforeDelivery |
                                                                     ImGuiDragDropFlags_AcceptNoDrawDefaultRect)) {
                if (zone == DropZone::Before) draw->AddLine(ImVec2(min.x, min.y), ImVec2(max.x, min.y), accent, 2.0f);
                else if (zone == DropZone::After) draw->AddLine(ImVec2(min.x, max.y), ImVec2(max.x, max.y), accent, 2.0f);
                else draw->AddRect(min, max, accent, 3.0f, 0, 1.5f);
                if (payload->IsDelivery()) {
                    const std::vector<ecs::Entity> moving = draggedEntities();
                    const ecs::Entity parent = entity.parent();
                    for (ecs::Entity m : moving) {
                        if (m == entity || m.isAncestorOf(entity)) continue;  // no dentro de si mismo
                        if (zone == DropZone::Inside) {
                            m.setParent(entity, true, -1);
                        } else {
                            // Hermano: en la posicion de esta fila (o la siguiente).
                            int index = entity.siblingIndex();
                            if (m.parent() == parent && m.siblingIndex() < index) --index;
                            if (zone == DropZone::After) ++index;
                            m.setParent(parent, true, index);
                        }
                    }
                    if (zone == DropZone::Inside) ImGui::GetStateStorage()->SetInt(ImGui::GetID(id), 1);
                    commit();
                }
            }
            if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kAssetPayload)) {
                AssetPayload asset{};
                std::memcpy(&asset, payload->Data, sizeof(asset));
                if (asset.type == assets::AssetType::Model) instantiateAsset(asset.uuid, entity, std::nullopt);
                if (asset.type == assets::AssetType::Prefab) instantiatePrefabAsset(asset.uuid, entity, std::nullopt);
                if (asset.type == assets::AssetType::Environment) assignEnvironment(asset.uuid);
                // Maquina de estados: el componente StateMachine con ella.
                if (asset.type == assets::AssetType::StateMachine) {
                    ai::StateMachine& sm = entity.has<ai::StateMachine>() ? entity.get<ai::StateMachine>()
                                                                          : entity.add<ai::StateMachine>();
                    sm.machine = assets::AssetRef{asset.uuid, assets::AssetType::StateMachine};
                    selectOnly(entity.uuid());
                    commit();
                }
                // Material: a todos sus huecos (y a los de sus hijos si no tiene malla).
                if (asset.type == assets::AssetType::Material && applyMaterial(entity, asset.uuid, -1)) {
                    inline_material_ = asset.uuid;
                    commit();
                }
            }
            if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kScriptPayload)) {
                attachScriptFile(entity, assetRelative(dialogs::fromUtf8(static_cast<const char*>(payload->Data))));
                selectOnly(entity.uuid());
                commit();
            }
            if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kAudioPayload)) {
                audio::AudioSource& a = entity.has<audio::AudioSource>() ? entity.get<audio::AudioSource>()
                                                                         : entity.add<audio::AudioSource>();
                a.clip = assetRelative(dialogs::fromUtf8(static_cast<const char*>(payload->Data)));
                selectOnly(entity.uuid());
                commit();
            }
            if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kVideoPayload)) {
                assignVideoClip(entity, dialogs::fromUtf8(static_cast<const char*>(payload->Data)));
                selectOnly(entity.uuid());
                commit();
            }
            ImGui::EndDragDropTarget();
        }

        // Menu contextual.
        if (ImGui::BeginPopupContextItem()) {
            if (!selected) selectOnly(uuid);
            if (ImGui::BeginMenu("Crear hijo")) {
                const auto item = [&](const char* text, int kind) {
                    if (ImGui::MenuItem(text)) createEntity(kind, entity);
                };
                item("Vacío", 0);
                item("Cubo", 1);
                item("Esfera", 2);
                item("Plano", 3);
                item("Luz puntual", 7);
                item("Foco", 8);
                item("Cámara", 9);
        ImGui::Separator();
        item("Decal (estampa)", 10);
        item("Charco", 11);
        item("Humedad", 12);
        ImGui::Separator();
        item("Vehículo (4 ruedas)", 17);
        if (ImGui::MenuItem("Terreno")) createTerrainEntity();
        if (ImGui::MenuItem("Terreno grande (teselas)")) createTerrainGridEntity();
        if (ImGui::MenuItem("Mundo de bloques")) createVoxelWorldEntity();
        if (ImGui::MenuItem("Fuego (incendio)")) createFireEntity();
        if (ImGui::MenuItem("Volumen de niebla")) createFogVolumeEntity();
        if (ImGui::BeginMenu("Spline")) {
            if (ImGui::MenuItem("Carretera")) createSplineObject(0);
            if (ImGui::MenuItem("Camino")) createSplineObject(1);
            if (ImGui::MenuItem("Río (cauce por spline)")) createSplineObject(2);
            if (ImGui::MenuItem("Muro")) createSplineObject(3);
            if (ImGui::MenuItem("Valla")) createSplineObject(4);
            if (ImGui::MenuItem("Tubería")) createSplineObject(5);
            if (ImGui::MenuItem("Raíles")) createSplineObject(6);
            if (ImGui::MenuItem("Cinta")) createSplineObject(7);
            ImGui::Separator();
            if (ImGui::MenuItem("Spline vacía (solo la curva)")) createSplineObject(-1);
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Agua")) {
            if (ImGui::MenuItem("Océano / playa")) createWaterEntity(0);
            if (ImGui::MenuItem("Lago")) createWaterEntity(1);
            if (ImGui::MenuItem("Río")) createWaterEntity(2);
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Líquidos")) {
            if (ImGui::MenuItem("Grifo de agua (emisor)")) createFluidEntity(0);
            if (ImGui::MenuItem("Bloque de agua (cae y salpica)")) createFluidEntity(1);
            if (ImGui::MenuItem("Chorro de miel")) createFluidEntity(2);
            if (ImGui::MenuItem("Chorro de lava")) createFluidEntity(3);
            ImGui::Separator();
            if (ImGui::MenuItem("Mundo de líquidos (ajustes)")) createFluidEntity(4);
            if (ImGui::MenuItem("Desagüe")) createFluidEntity(5);
            if (ImGui::MenuItem("Tanque de demostración")) createFluidEntity(6);
            ImGui::EndMenu();
        }
        drawNavigationCreateMenu();
        drawUiCreateMenu();
                ImGui::EndMenu();
            }
            if (ImGui::MenuItem("Renombrar", "F2")) {
                renaming_ = uuid;
                rename_buffer_ = entity.name();
                rename_focus_ = true;
            }
            if (ImGui::MenuItem("Duplicar", "Ctrl+D")) duplicateSelection();
            if (ImGui::MenuItem("Copiar", "Ctrl+C")) copySelection();
            if (ImGui::MenuItem("Pegar", "Ctrl+V", false, !clipboard_.empty())) pasteClipboard();
            if (ImGui::MenuItem("Enfocar", "F")) focusSelection();
            drawExtractAnimationsMenu(entity);
            {
                // Sin RenderSync: el esqueleto sale del modelo en pose de reposo (Rigging.h).
                ecs::Entity skinned;
                std::shared_ptr<const assets::ModelAsset> keep;
                if (skinnedModelData(entity, skinned, keep, false) != nullptr) {
                    if (ImGui::MenuItem("Huesos como objetos")) createBoneObjects(entity);
                    ImGui::SetItemTooltip("Un objeto por hueso en la Jerarquia: moverlo mueve esa parte del modelo\n"
                                          "(una mano, un dedo) sin mover el resto.");
                }
            }
            drawPrefabHierarchyMenu(entity);
            if (ImGui::MenuItem("Empaquetar y exportar como DataPack...", nullptr, false, !playing())) {
                openDataPackExportFor(entity);
            }
            ImGui::Separator();
            if (ImGui::MenuItem(entity.activeSelf() ? "Desactivar" : "Activar")) {
                entity.setActive(!entity.activeSelf());
                commit();
            }
            if (ImGui::MenuItem("Borrar", "Supr")) {
                ImGui::EndPopup();
                deleteSelection();
                return;
            }
            ImGui::EndPopup();
        }

        // Renombrar en el sitio.
        if (renaming) {
            ImGui::SameLine();
            ImGui::SetCursorScreenPos(ImVec2(name_x, row_min.y));
            if (rename_focus_) {
                ImGui::SetKeyboardFocusHere();
                rename_focus_ = false;
            }
            ImGui::SetNextItemWidth(-1.0f);
            const bool done = ImGui::InputText("##rename", &rename_buffer_,
                                               ImGuiInputTextFlags_EnterReturnsTrue |
                                                   ImGuiInputTextFlags_AutoSelectAll);
            if (done || ImGui::IsItemDeactivated()) {
                if (!rename_buffer_.empty() && rename_buffer_ != entity.name()) {
                    entity.setName(rename_buffer_);
                    commit();
                }
                renaming_ = {};
            }
        }
    }
}

}  // namespace cramion::editor
