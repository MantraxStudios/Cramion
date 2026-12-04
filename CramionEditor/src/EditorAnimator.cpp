// Ventana Animator (como la de Unity): edita un Animator Controller
// (.cranimator) como un grafo. Estados = clips; flechas = transiciones con
// condiciones sobre parametros. Con una entidad que usa el controlador
// seleccionada, se ve en vivo el estado activo y se pueden cambiar los
// parametros para probar las transiciones sin modo Play.
//
//   Clic derecho en el fondo   crear estado (vacio o con un clip del modelo)
//   Clic derecho en un estado  crear transicion, estado por defecto, borrar
//   Arrastrar                  mover estados
//   Boton central / Alt+clic   desplazar;  rueda = zoom;  Supr = borrar
//
// Tambien: extraer los clips de un objeto animado a .cranim (dialogo de
// Windows para elegir donde) y crear un Animator con sus clips.

#include "EditorApp.h"

#include "Dialogs.h"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <iostream>

namespace cramion::editor {

namespace {

constexpr float kNodeWidth = 170.0f;
constexpr float kNodeHeight = 42.0f;
constexpr int kEntryNode = -2;

const char* const kParameterTypeNames[] = {"Float", "Int", "Bool", "Trigger"};
const char* const kConditionNames[] = {"es verdadero", "es falso", "mayor que", "menor que", "igual a",
                                       "distinto de"};

// Nombre de archivo valido a partir del nombre de un clip.
std::string safeFileName(std::string name) {
    for (char& c : name) {
        if (c == '<' || c == '>' || c == ':' || c == '"' || c == '/' || c == '\\' || c == '|' || c == '?' ||
            c == '*' || static_cast<unsigned char>(c) < 32) {
            c = '_';
        }
    }
    if (name.empty()) name = "Clip";
    return name;
}

std::filesystem::path uniquePath(const std::filesystem::path& folder, const std::string& stem,
                                 const std::string& extension) {
    std::filesystem::path path = folder / dialogs::fromUtf8(stem + extension);
    for (int i = 2; std::filesystem::exists(path); ++i) {
        path = folder / dialogs::fromUtf8(stem + " " + std::to_string(i) + extension);
    }
    return path;
}

float distanceToSegment(ImVec2 p, ImVec2 a, ImVec2 b) {
    const float dx = b.x - a.x;
    const float dy = b.y - a.y;
    const float length2 = dx * dx + dy * dy;
    float t = length2 > 0.0f ? ((p.x - a.x) * dx + (p.y - a.y) * dy) / length2 : 0.0f;
    t = std::clamp(t, 0.0f, 1.0f);
    const float x = a.x + t * dx - p.x;
    const float y = a.y + t * dy - p.y;
    return std::sqrt(x * x + y * y);
}

// Los modos que tienen sentido para cada tipo de parametro.
bool conditionFits(ecs::AnimatorParameterType type, int mode) {
    switch (type) {
        case ecs::AnimatorParameterType::Bool: return mode <= 1;
        case ecs::AnimatorParameterType::Trigger: return mode == 0;
        case ecs::AnimatorParameterType::Float: return mode == 2 || mode == 3;
        case ecs::AnimatorParameterType::Int: return mode >= 2;
    }
    return true;
}

int defaultCondition(ecs::AnimatorParameterType type) {
    return type == ecs::AnimatorParameterType::Float || type == ecs::AnimatorParameterType::Int ? 2 : 0;
}

}  // namespace

// --- Assets --------------------------------------------------------------------

void EditorApp::createAnimatorAsset(const std::filesystem::path& folder) {
    ecs::AnimatorController controller;
    controller.uuid = Uuid::generate();

    // Si la seleccion esta animada, un estado por clip (el primero, por
    // defecto), como al arrastrar clips al Animator de Unity.
    std::string stem = "Nuevo Animator";
    ecs::Entity animated;
    if (const ecs::Entity active = world_.find(active_); active.valid()) animated = animatedEntityIn(active);
    if (animated.valid()) {
        if (const asset::ModelData* data = sync_->actorModelData(animated, scene_)) {
            for (std::size_t i = 0; i < data->animations.size(); ++i) {
                ecs::AnimatorState state;
                state.name = data->animations[i].name.empty() ? "Clip " + std::to_string(i) : data->animations[i].name;
                state.clip_name = data->animations[i].name;
                state.position = core::Vec2{0.0f, static_cast<float>(i) * 70.0f};
                controller.states.push_back(std::move(state));
            }
        }
        const ecs::Entity root = world_.find(active_);
        stem = root.name() + " Animator";
    }

    const std::filesystem::path path = uniquePath(folder, safeFileName(stem), ".cranimator");
    std::string error;
    if (!ecs::saveAnimatorController(controller, path, &error)) {
        std::cerr << "[Editor] No se pudo crear el Animator: " << error << "\n";
        return;
    }
    refreshDatabase();
    std::cout << "[Editor] Animator creado: " << dialogs::utf8(path.filename()) << "\n";
    if (animated.valid()) {
        assignAnimatorToSelection(controller.uuid);
    }
    openAnimatorEditor(controller.uuid);
}

void EditorApp::createBoneMaskAsset(const std::filesystem::path& folder) {
    // Lo mas comun: el torso de un humanoide (apuntar o disparar andando). Sus
    // huesos se cambian en el panel de la capa que la use (ventana Animator).
    std::string error;
    const std::filesystem::path path =
        ecs::createBoneMaskAsset({ecs::BoneMaskEntry{"Spine", true, 1.0f}}, folder / "Mascara", nullptr, &error);
    if (path.empty()) {
        std::cerr << "[Editor] No se pudo crear la mascara de huesos: " << error << "\n";
        return;
    }
    refreshDatabase();
    std::cout << "[Editor] Mascara de huesos creada: " << dialogs::utf8(path.filename())
              << " (eligela en una capa del Animator para editar sus huesos)\n";
}

void EditorApp::openAnimatorEditor(const Uuid& uuid) {
    if (animator_dirty_) saveAnimatorEditor();
    const auto info = database_->find(uuid);
    if (!info || info->type != assets::AssetType::AnimatorController) return;
    ecs::AnimatorController controller;
    std::string error;
    if (!ecs::loadAnimatorController(info->path, controller, &error)) {
        std::cerr << "[Editor] No se pudo abrir el Animator: " << error << "\n";
        return;
    }
    if (!controller.uuid.valid()) controller.uuid = uuid;
    animator_ = std::move(controller);
    animator_uuid_ = uuid;
    animator_path_ = info->path;
    animator_dirty_ = false;
    animator_selected_state_ = -1;
    animator_selected_transition_ = -1;
    animator_link_from_ = -2;
    animator_drag_ = -3;
    animator_layer_ = 0;
    show_animator_ = true;
    animator_focus_ = true;
}

void EditorApp::saveAnimatorEditor() {
    if (animator_path_.empty()) return;
    std::string error;
    if (!ecs::saveAnimatorController(animator_, animator_path_, &error)) {
        std::cerr << "[Editor] No se pudo guardar el Animator: " << error << "\n";
        return;
    }
    animator_dirty_ = false;
    if (sync_) sync_->reloadAnimatorController(animator_uuid_);
}

void EditorApp::assignAnimatorToSelection(const Uuid& uuid) {
    int assigned = 0;
    for (ecs::Entity e : topLevelSelection()) {
        ecs::Entity target = animatedEntityIn(e);
        if (!target.valid()) target = e;
        ecs::Animator* animator = target.tryGet<ecs::Animator>();
        if (animator == nullptr) animator = &target.add<ecs::Animator>();
        animator->controller = assets::AssetRef{uuid, assets::AssetType::AnimatorController};
        animator->runtime = {};
        ++assigned;
    }
    if (assigned > 0) {
        commit();
        std::cout << "[Editor] Animator asignado a " << assigned << " objeto(s)\n";
    }
}

ecs::Entity EditorApp::animatedEntityIn(ecs::Entity entity) {
    if (!entity.valid() || !sync_) return {};
    std::function<ecs::Entity(ecs::Entity)> search = [&](ecs::Entity e) -> ecs::Entity {
        if (e.has<ecs::Animator>()) {
            const asset::ModelData* data = sync_->actorModelData(e, scene_);
            if (data != nullptr && !data->animations.empty()) return e;
        }
        for (const entt::entity child : e.children()) {
            if (!world_.valid(child)) continue;
            if (const ecs::Entity found = search(world_.wrap(child)); found.valid()) return found;
        }
        return {};
    };
    return search(entity);
}

ecs::Entity EditorApp::animatorPreviewEntity() {
    if (!animator_uuid_.valid()) return {};
    const auto uses = [&](ecs::Entity e) {
        const ecs::Animator* a = e.valid() ? e.tryGet<ecs::Animator>() : nullptr;
        return a != nullptr && a->controller.uuid == animator_uuid_;
    };
    // Primero la seleccion (o algo animado dentro de ella)...
    if (const ecs::Entity active = world_.find(active_); active.valid()) {
        if (uses(active)) return active;
        if (const ecs::Entity inside = animatedEntityIn(active); uses(inside)) return inside;
    }
    // ...si no, cualquiera que lo use.
    for (const entt::entity handle : world_.registry().view<ecs::Animator>()) {
        const ecs::Entity e = world_.wrap(handle);
        if (uses(e)) return e;
    }
    return {};
}

// --- Extraer clips ---------------------------------------------------------------

void EditorApp::drawExtractAnimationsMenu(ecs::Entity entity) {
    const ecs::Entity target = animatedEntityIn(entity);
    if (!target.valid()) return;
    const asset::ModelData* data = sync_->actorModelData(target, scene_);
    if (data == nullptr || data->animations.empty()) return;
    if (ImGui::BeginMenu("Animaciones")) {
        if (ImGui::MenuItem("Extraer todas...")) extractAnimations(target, -1);
        ImGui::Separator();
        for (std::size_t i = 0; i < data->animations.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            const std::string label = "Extraer \"" + data->animations[i].name + "\"...";
            if (ImGui::MenuItem(label.c_str())) extractAnimations(target, static_cast<int>(i));
            ImGui::PopID();
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Crear Animator con sus clips")) {
            selectOnly(entity.uuid());
            createAnimatorAsset(current_folder_.empty() ? project_.assetsFolder() : current_folder_);
        }
        ImGui::EndMenu();
    }
}

void EditorApp::extractAnimations(ecs::Entity entity, int clip) {
    const asset::ModelData* data = sync_->actorModelData(entity, scene_);
    if (data == nullptr || data->animations.empty()) return;
    extractClips(*data, clip);
}

void EditorApp::drawModelAssetAnimationsMenu(const assets::AssetInfo& info) {
    if (clip_source_uuid_ != info.uuid) {
        // Se lee aparte (sin tocar lo que usa la escena).
        clip_source_ = assets::AssetManager::readModel(info.uuid, info.path, info.name);
        clip_source_uuid_ = info.uuid;
    }
    const asset::ModelData* animated = nullptr;
    if (clip_source_) {
        for (const auto& part : clip_source_->parts) {
            if (part && !part->animations.empty()) {
                animated = part.get();
                break;
            }
        }
    }
    if (animated == nullptr) {
        ImGui::TextDisabled(clip_source_ ? "El modelo no tiene animaciones" : "No se pudo leer el modelo");
        return;
    }
    if (ImGui::MenuItem("Extraer todas...")) extractClips(*animated, -1);
    ImGui::Separator();
    for (std::size_t i = 0; i < animated->animations.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        char label[256];
        std::snprintf(label, sizeof(label), "Extraer \"%s\" (%.1f s)...", animated->animations[i].name.c_str(),
                      static_cast<double>(animated->animations[i].duration));
        if (ImGui::MenuItem(label)) extractClips(*animated, static_cast<int>(i));
        ImGui::PopID();
    }
    ImGui::Separator();
    ImGui::TextDisabled("Los .cranim se usan en los estados del Animator.");
}

void EditorApp::extractClips(const asset::ModelData& model, int clip) {
    const asset::ModelData* data = &model;
    const std::filesystem::path initial = current_folder_.empty() ? project_.assetsFolder() : current_folder_;

    std::vector<std::pair<int, std::filesystem::path>> jobs;
    if (clip < 0) {
        const std::filesystem::path folder = dialogs::pickFolder(window_.handle(), initial);
        if (folder.empty()) return;
        for (std::size_t i = 0; i < data->animations.size(); ++i) {
            jobs.emplace_back(static_cast<int>(i),
                              uniquePath(folder, safeFileName(data->animations[i].name), ".cranim"));
        }
    } else {
        if (clip >= static_cast<int>(data->animations.size())) return;
        const std::filesystem::path path = dialogs::saveFile(
            window_.handle(), L"Clip de animacion (*.cranim)\0*.cranim\0", L"cranim", initial,
            dialogs::fromUtf8(safeFileName(data->animations[clip].name)).wstring());
        if (path.empty()) return;
        jobs.emplace_back(clip, path);
    }
    int written = 0;
    for (const auto& [index, path] : jobs) {
        std::string error;
        if (ecs::saveAnimationClip(*data, data->animations[index], path, &error)) {
            ++written;
            std::cout << "[Editor] Clip extraido: " << dialogs::utf8(path) << "\n";
        } else {
            std::cerr << "[Editor] No se pudo extraer " << data->animations[index].name << ": " << error << "\n";
        }
    }
    if (written > 0) refreshDatabase();
}

// --- Ventana --------------------------------------------------------------------

void EditorApp::drawAnimatorEditor() {
    if (!beginGraphWorkspace(GraphKind::Animator, "Animator###animator_editor")) return;  // en su pestana de arriba
    if (!animator_uuid_.valid() || !database_->find(animator_uuid_)) {
        ImGui::TextDisabled("Sin Animator abierto.");
        ImGui::TextDisabled("Proyecto > clic derecho > Crear > Animator, o doble clic en un .cranimator.");
        ImGui::End();
        return;
    }
    const ecs::Entity preview = animatorPreviewEntity();

    ImGui::BeginChild("animator_side", ImVec2(270.0f, 0.0f), ImGuiChildFlags_ResizeX | ImGuiChildFlags_Borders);
    drawAnimatorLayersPanel();
    // Una capa de encima se edita con el mismo grafo: sus estados y
    // transiciones pasan un momento al sitio de los de la base (y vuelven
    // antes de guardar).
    ecs::AnimatorController& controller = animator_;
    const int layer = animator_layer_ >= 1 && animator_layer_ <= static_cast<int>(controller.layers.size()) ? animator_layer_ : 0;
    animator_layer_ = layer;
    const auto swapLayer = [&]() {
        if (layer == 0) return;
        ecs::AnimatorLayer& l = controller.layers[static_cast<std::size_t>(layer - 1)];
        std::swap(controller.states, l.states);
        std::swap(controller.transitions, l.transitions);
        std::swap(controller.default_state, l.default_state);
        std::swap(controller.entry_position, l.entry_position);
        std::swap(controller.any_state_position, l.any_state_position);
    };
    // Estado en vivo de la capa elegida (antes de cambiar sus estados de sitio).
    ecs::Animator* live_animator = preview.valid() ? preview.tryGet<ecs::Animator>() : nullptr;
    animator_live_ = live_animator != nullptr ? ecs::animatorLiveState(controller, live_animator->runtime, layer) : ecs::AnimatorLiveState{};
    animator_jump_ = -1;
    swapLayer();
    drawAnimatorSidePanel(preview);
    ImGui::EndChild();
    ImGui::SameLine();
    drawAnimatorGraph(preview);  // en vivo, el estado de la capa elegida
    swapLayer();
    if (animator_jump_ >= 0 && live_animator != nullptr) ecs::jumpAnimatorState(controller, live_animator->runtime, layer, animator_jump_);

    // Se guarda solo al terminar cada cambio (no mientras se arrastra/escribe).
    if (animator_dirty_ && !ImGui::IsAnyItemActive() && animator_drag_ == -3) {
        saveAnimatorEditor();
    }
    ImGui::End();
}

void EditorApp::drawAnimatorLayersPanel() {
    ecs::AnimatorController& c = animator_;
    ImGui::SeparatorText("Capas");
    const auto layerName = [&](int k) -> std::string {
        return k == 0 ? c.base_layer_name : c.layers[static_cast<std::size_t>(k - 1)].name;
    };
    int layer = animator_layer_ >= 1 && animator_layer_ <= static_cast<int>(c.layers.size()) ? animator_layer_ : 0;
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 60.0f);
    if (ImGui::BeginCombo("##layer", layerName(layer).c_str())) {
        for (int k = 0; k <= static_cast<int>(c.layers.size()); ++k) {
            ImGui::PushID(k);
            if (ImGui::Selectable(layerName(k).c_str(), k == layer)) {
                layer = k;
                animator_selected_state_ = -1;
                animator_selected_transition_ = -1;
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("+")) {
        ecs::AnimatorLayer l;
        l.name = "Capa " + std::to_string(c.layers.size() + 1);
        c.layers.push_back(std::move(l));
        layer = static_cast<int>(c.layers.size());
        animator_selected_state_ = -1;
        animator_selected_transition_ = -1;
        animator_dirty_ = true;
    }
    ImGui::SetItemTooltip("Capa nueva encima (su propia maquina de estados, peso y mascara)");
    if (layer > 0) {
        ImGui::SameLine();
        if (ImGui::SmallButton("x")) {
            c.layers.erase(c.layers.begin() + (layer - 1));
            // Las que se sincronizaban con ella (o con las de detras) dejan de hacerlo.
            for (ecs::AnimatorLayer& l : c.layers) {
                if (l.sync_layer >= layer) l.sync_layer = -1;
            }
            layer = 0;
            animator_selected_state_ = -1;
            animator_selected_transition_ = -1;
            animator_dirty_ = true;
        }
    }
    animator_layer_ = layer;
    if (layer == 0) {
        ImGui::TextDisabled("Base: la maquina de siempre.");
        return;
    }
    ecs::AnimatorLayer& l = c.layers[static_cast<std::size_t>(layer - 1)];
    ImGui::PushID("layer_props");
    ImGui::InputText("Nombre##layer", &l.name);
    if (ImGui::IsItemDeactivatedAfterEdit()) animator_dirty_ = true;
    if (ImGui::SliderFloat("Peso", &l.weight, 0.0f, 1.0f, "%.2f")) animator_dirty_ = true;
    int blending = static_cast<int>(l.blending);
    static constexpr const char* kBlend[] = {"Override", "Aditiva"};
    if (ImGui::Combo("Mezcla", &blending, kBlend, 2)) {
        l.blending = static_cast<ecs::AnimatorLayerBlend>(blending);
        animator_dirty_ = true;
    }
    if (l.blending == ecs::AnimatorLayerBlend::Additive) {
        ImGui::InputTextWithHint("Referencia", "primer fotograma", &l.reference_clip_name);
        if (ImGui::IsItemDeactivatedAfterEdit()) animator_dirty_ = true;
        ImGui::SetItemTooltip("Clip cuya pose se resta (vacio = el primer fotograma de cada clip de la capa)");
        if (!l.reference_clip_name.empty() && ImGui::DragFloat("Instante", &l.reference_time, 0.01f, 0.0f, 100.0f, "%.2f s")) {
            animator_dirty_ = true;
        }
    }
    // Sincronizada con una capa de antes.
    const std::string sync_label = l.sync_layer < 0 ? std::string("(no)") : layerName(l.sync_layer);
    if (ImGui::BeginCombo("Sincronizar", sync_label.c_str())) {
        if (ImGui::Selectable("(no)", l.sync_layer < 0)) {
            l.sync_layer = -1;
            animator_dirty_ = true;
        }
        for (int k = 0; k < layer; ++k) {
            ImGui::PushID(k);
            if (ImGui::Selectable(layerName(k).c_str(), l.sync_layer == k)) {
                l.sync_layer = k;
                animator_dirty_ = true;
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("Sigue los estados y el ciclo de esa capa; cada estado de esta pone su propio clip\n"
                          "(el estado i de esta capa = el estado i de la otra; sin clip, el de la otra).");
    // Mascara: lista de huesos (o un .crmask).
    {
        const auto info = l.mask.valid() ? database_->find(l.mask.uuid) : std::nullopt;
        const std::string label = !l.mask.valid() ? std::string("(lista de aqui)") : info ? info->name : std::string("(no encontrada)");
        if (ImGui::BeginCombo("Mascara", label.c_str())) {
            if (ImGui::Selectable("(lista de aqui)", !l.mask.valid())) {
                l.mask = assets::AssetRef{{}, assets::AssetType::BoneMask};
                animator_dirty_ = true;
            }
            for (const assets::AssetInfo& m : database_->all()) {
                if (m.type != assets::AssetType::BoneMask) continue;
                ImGui::PushID(m.uuid.toString().c_str());
                if (ImGui::Selectable(m.name.c_str(), l.mask.valid() && l.mask.uuid == m.uuid)) {
                    l.mask = assets::AssetRef{m.uuid, assets::AssetType::BoneMask};
                    animator_dirty_ = true;
                }
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        ImGui::SetItemTooltip("Un .crmask (Avatar Mask reutilizable) o la lista de huesos de esta capa");
        // Arrastrar un .crmask del Proyecto encima.
        if (ImGui::BeginDragDropTarget()) {
            if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kAssetPayload)) {
                const AssetPayload dropped_payload = *static_cast<const AssetPayload*>(payload->Data);
                const Uuid dropped = dropped_payload.uuid;
                if (const auto d = database_->find(dropped); d && d->type == assets::AssetType::BoneMask) {
                    l.mask = assets::AssetRef{dropped, assets::AssetType::BoneMask};
                    animator_dirty_ = true;
                }
            }
            ImGui::EndDragDropTarget();
        }
        if (!l.mask_bones.empty() && ImGui::SmallButton("Guardar como .crmask")) {
            const std::filesystem::path folder = current_folder_.empty() ? project_.assetsFolder() : current_folder_;
            Uuid made;
            std::string error;
            const std::filesystem::path file =
                ecs::createBoneMaskAsset(l.mask_bones, folder / dialogs::fromUtf8(l.name.empty() ? "Mascara" : l.name), &made, &error);
            if (file.empty()) {
                std::cerr << "[Animator] No se pudo crear la mascara: " << error << "\n";
            } else {
                refreshDatabase();
                l.mask = assets::AssetRef{made, assets::AssetType::BoneMask};
                l.mask_bones.clear();
                animator_dirty_ = true;
                std::cout << "[Animator] Mascara creada: " << dialogs::utf8(file.filename()) << "\n";
            }
        }
        if (!l.mask_bones.empty()) ImGui::SetItemTooltip("Estos huesos pasan a un .crmask nuevo (en la carpeta del Proyecto) y la capa lo usa");
        if (l.mask.valid() && info) drawBoneMaskAssetEditor(l.mask.uuid, info->path);
    }
    ImGui::TextDisabled(l.mask_bones.empty() && !l.mask.valid() ? "Mascara: todo el cuerpo" : "Huesos de la mascara:");
    int remove = -1;
    for (std::size_t i = 0; i < l.mask_bones.size(); ++i) {
        ecs::BoneMaskEntry& b = l.mask_bones[i];
        ImGui::PushID(static_cast<int>(i));
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.45f);
        ImGui::InputText("##bone", &b.bone);
        if (ImGui::IsItemDeactivatedAfterEdit()) animator_dirty_ = true;
        ImGui::SameLine();
        if (ImGui::Checkbox("hijos", &b.children)) animator_dirty_ = true;
        ImGui::SameLine();
        ImGui::SetNextItemWidth(40.0f);
        if (ImGui::DragFloat("##w", &b.weight, 0.01f, 0.0f, 1.0f, "%.1f")) animator_dirty_ = true;
        ImGui::SameLine();
        if (ImGui::SmallButton("x")) remove = static_cast<int>(i);
        ImGui::PopID();
    }
    if (remove >= 0) {
        l.mask_bones.erase(l.mask_bones.begin() + remove);
        animator_dirty_ = true;
    }
    if (ImGui::SmallButton("+ Hueso")) {
        l.mask_bones.push_back(ecs::BoneMaskEntry{"Spine", true, 1.0f});
        animator_dirty_ = true;
    }
    ImGui::PopID();
}

void EditorApp::drawAnimatorSidePanel(ecs::Entity preview) {
    ecs::AnimatorController& c = animator_;
    const auto info = database_->find(animator_uuid_);
    ImGui::TextUnformatted(info ? info->name.c_str() : "Animator");
    ImGui::SameLine();
    ImGui::TextDisabled(animator_dirty_ ? "(sin guardar)" : "(guardado)");
    ecs::Animator* live = preview.valid() ? preview.tryGet<ecs::Animator>() : nullptr;
    if (live != nullptr) {
        ImGui::TextColored(ImVec4(0.45f, 0.75f, 1.0f, 1.0f), "En vivo: %s", preview.name().c_str());
    } else {
        ImGui::TextDisabled("Selecciona un objeto con este Animator\npara verlo y probarlo en vivo.");
    }
    if (ImGui::Button("Asignar a la selección", ImVec2(-1.0f, 0.0f))) assignAnimatorToSelection(animator_uuid_);

    // --- Parametros ---
    ImGui::SeparatorText("Parámetros");
    if (ImGui::Button("+ Parámetro")) ImGui::OpenPopup("add_parameter");
    if (ImGui::BeginPopup("add_parameter")) {
        for (int t = 0; t < 4; ++t) {
            if (ImGui::MenuItem(kParameterTypeNames[t])) {
                ecs::AnimatorParameter p;
                p.type = static_cast<ecs::AnimatorParameterType>(t);
                std::string name = std::string("Nuevo") + kParameterTypeNames[t];
                for (int i = 2; c.findParameter(name) != nullptr; ++i) {
                    name = std::string("Nuevo") + kParameterTypeNames[t] + std::to_string(i);
                }
                p.name = name;
                c.parameters.push_back(std::move(p));
                animator_dirty_ = true;
            }
        }
        ImGui::EndPopup();
    }
    int remove_parameter = -1;
    for (std::size_t i = 0; i < c.parameters.size(); ++i) {
        ecs::AnimatorParameter& p = c.parameters[i];
        ImGui::PushID(static_cast<int>(i));
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.45f);
        std::string name = p.name;
        if (ImGui::InputText("##name", &name, ImGuiInputTextFlags_EnterReturnsTrue) ||
            (ImGui::IsItemDeactivatedAfterEdit() && name != p.name)) {
            if (!name.empty() && c.findParameter(name) == nullptr) {
                // Renombrar tambien en las condiciones que lo usan.
                for (ecs::AnimatorTransition& t : c.transitions) {
                    for (ecs::AnimatorCondition& k : t.conditions) {
                        if (k.parameter == p.name) k.parameter = name;
                    }
                }
                p.name = name;
                animator_dirty_ = true;
            }
        }
        ImGui::SameLine();
        // Valor: el de la entidad en vivo si la hay (probar), si no el inicial.
        const bool trigger = p.type == ecs::AnimatorParameterType::Trigger;
        float value = live != nullptr ? ecs::animatorParameterValue(c, live->runtime, p.name) : p.default_value;
        bool changed = false;
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 24.0f);
        switch (p.type) {
            case ecs::AnimatorParameterType::Float:
                changed = ImGui::DragFloat("##v", &value, 0.01f);
                break;
            case ecs::AnimatorParameterType::Int: {
                int v = static_cast<int>(std::lround(value));
                changed = ImGui::DragInt("##v", &v);
                value = static_cast<float>(v);
                break;
            }
            case ecs::AnimatorParameterType::Bool: {
                bool v = value != 0.0f;
                changed = ImGui::Checkbox("##v", &v);
                value = v ? 1.0f : 0.0f;
                break;
            }
            case ecs::AnimatorParameterType::Trigger:
                if (live != nullptr) {
                    if (ImGui::Button(value != 0.0f ? "● Disparado" : "Disparar")) {
                        value = 1.0f;
                        changed = true;
                    }
                } else {
                    ImGui::TextDisabled("trigger");
                }
                break;
        }
        if (changed) {
            if (live != nullptr) {
                live->runtime.values[p.name] = value;
            } else if (!trigger) {
                p.default_value = value;
                animator_dirty_ = true;
            }
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("x")) remove_parameter = static_cast<int>(i);
        ImGui::PopID();
    }
    if (remove_parameter >= 0) {
        c.parameters.erase(c.parameters.begin() + remove_parameter);
        animator_dirty_ = true;
    }

    // --- Estado seleccionado ---
    if (animator_selected_state_ >= 0 && animator_selected_state_ < static_cast<int>(c.states.size())) {
        ecs::AnimatorState& st = c.states[animator_selected_state_];
        ImGui::SeparatorText("Estado");
        ImGui::InputText("Nombre", &st.name);
        if (ImGui::IsItemDeactivatedAfterEdit()) animator_dirty_ = true;

        // Que suena: un clip o un Blend Tree.
        static constexpr const char* kMotionNames[] = {"Clip", "Blend Tree 1D", "Blend Tree 2D"};
        int motion = static_cast<int>(st.motion);
        if (ImGui::Combo("Movimiento", &motion, kMotionNames, 3)) {
            st.motion = static_cast<ecs::AnimatorMotion>(motion);
            // Al convertir un estado con clip, el clip pasa a ser el primero del arbol.
            if (st.isBlendTree() && st.children.empty() && (!st.clip_name.empty() || st.clip.valid())) {
                ecs::BlendTreeChild child;
                child.clip_name = st.clip_name;
                child.clip = st.clip;
                st.children.push_back(child);
            }
            animator_dirty_ = true;
        }
        ImGui::SetItemTooltip("Blend Tree: mezcla varios clips según parámetros (andar/correr por velocidad,\n"
                              "moverse en 8 direcciones con X e Y), con los pasos sincronizados.");

        // Clips del modelo (de la entidad en vivo); si no hay, el nombre a mano.
        const asset::ModelData* data = preview.valid() ? sync_->actorModelData(preview, scene_) : nullptr;
        if (st.isBlendTree()) {
            drawBlendTreeEditor(st, data, live);
        } else if (data != nullptr && !data->animations.empty()) {
            if (ImGui::BeginCombo("Clip", st.clip_name.empty() ? "(ninguno)" : st.clip_name.c_str())) {
                // Id por indice: los modelos importados repiten o dejan vacios los nombres de clip.
                for (std::size_t i = 0; i < data->animations.size(); ++i) {
                    const asset::AnimationClip& clip = data->animations[i];
                    ImGui::PushID(static_cast<int>(i));
                    if (ImGui::Selectable(clip.name.c_str(), clip.name == st.clip_name)) {
                        st.clip_name = clip.name;
                        if (st.name == "Estado" || st.name.empty()) st.name = clip.name;
                        animator_dirty_ = true;
                    }
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
        } else {
            ImGui::InputText("Clip", &st.clip_name);
            if (ImGui::IsItemDeactivatedAfterEdit()) animator_dirty_ = true;
        }
        // O un clip suelto (.cranim) arrastrado desde el Proyecto.
        if (!st.isBlendTree()) {
            ImGuiPropertyVisitor visitor(database_.get());
            if (visitor.asset({"clip_asset", "Clip (.cranim)", "Si se asigna, manda sobre el clip del modelo"}, st.clip,
                              assets::AssetType::AnimationClip)) {
                animator_dirty_ = true;
            }
        }
        if (ImGui::DragFloat("Velocidad", &st.speed, 0.01f, -4.0f, 4.0f, "%.2f")) {}
        if (ImGui::IsItemDeactivatedAfterEdit()) animator_dirty_ = true;
        if (ImGui::Checkbox("Bucle", &st.loop)) animator_dirty_ = true;
        const bool is_default = c.default_state == animator_selected_state_;
        ImGui::BeginDisabled(is_default);
        if (ImGui::Button(is_default ? "Estado por defecto" : "Hacer estado por defecto")) {
            c.default_state = animator_selected_state_;
            animator_dirty_ = true;
        }
        ImGui::EndDisabled();
        // En una capa sincronizada manda la capa que sigue: no se salta.
        const bool synced = animator_layer_ >= 1 && animator_layer_ <= static_cast<int>(animator_.layers.size()) &&
                            animator_.layers[static_cast<std::size_t>(animator_layer_ - 1)].sync_layer >= 0;
        if (live != nullptr && !synced && animator_live_.state != animator_selected_state_ && ImGui::Button("Saltar a este estado")) {
            animator_jump_ = animator_selected_state_;
        }
    }

    // --- Transicion seleccionada ---
    if (animator_selected_transition_ >= 0 &&
        animator_selected_transition_ < static_cast<int>(c.transitions.size())) {
        ecs::AnimatorTransition& t = c.transitions[animator_selected_transition_];
        ImGui::SeparatorText("Transición");
        const char* from = t.from == ecs::kAnyState ? "Cualquier estado" : c.states[t.from].name.c_str();
        ImGui::Text("%s  ->  %s", from, c.states[t.to].name.c_str());
        if (ImGui::Checkbox("Exit time", &t.has_exit_time)) animator_dirty_ = true;
        if (t.has_exit_time) {
            ImGui::DragFloat("Salir en", &t.exit_time, 0.01f, 0.0f, 10.0f, "%.2f (clip)");
            if (ImGui::IsItemDeactivatedAfterEdit()) animator_dirty_ = true;
        }
        ImGui::DragFloat("Fundido", &t.duration, 0.01f, 0.0f, 3.0f, t.duration > 0.0f ? "%.2f s" : "corte seco");
        if (ImGui::IsItemDeactivatedAfterEdit()) animator_dirty_ = true;
        ImGui::SetItemTooltip("Segundos en que la pose pasa del estado viejo al nuevo (0 = cambio instantáneo)");
        int blend_mode = t.inertial ? 0 : 1;
        if (ImGui::Combo("Mezcla", &blend_mode, "Inercial\0Fundido cruzado\0")) {
            t.inertial = blend_mode == 0;
            animator_dirty_ = true;
        }
        ImGui::SetItemTooltip("Inercial (como Unreal): pasa a la pose nueva y el cuerpo conserva su impulso; "
                              "sin poses flotando ni pies que patinan.\nFundido cruzado: mezcla las dos poses.");
        if (ImGui::Checkbox("Continuar el ciclo", &t.sync_phase)) animator_dirty_ = true;
        ImGui::SetItemTooltip("El estado nuevo empieza en el mismo punto del ciclo que el viejo "
                              "(andar -> correr con el mismo pie delante)");
        ImGui::TextDisabled("Condiciones (todas deben cumplirse)");
        int remove_condition = -1;
        for (std::size_t i = 0; i < t.conditions.size(); ++i) {
            ecs::AnimatorCondition& k = t.conditions[i];
            ImGui::PushID(static_cast<int>(i) + 1000);
            ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.38f);
            if (ImGui::BeginCombo("##param", k.parameter.empty() ? "(parámetro)" : k.parameter.c_str())) {
                for (const ecs::AnimatorParameter& p : c.parameters) {
                    if (ImGui::Selectable(p.name.c_str(), p.name == k.parameter)) {
                        k.parameter = p.name;
                        if (!conditionFits(p.type, static_cast<int>(k.mode))) {
                            k.mode = static_cast<ecs::AnimatorConditionMode>(defaultCondition(p.type));
                        }
                        animator_dirty_ = true;
                    }
                }
                ImGui::EndCombo();
            }
            const ecs::AnimatorParameter* p = c.findParameter(k.parameter);
            const ecs::AnimatorParameterType type = p ? p->type : ecs::AnimatorParameterType::Float;
            ImGui::SameLine();
            const bool numeric = type == ecs::AnimatorParameterType::Float || type == ecs::AnimatorParameterType::Int;
            ImGui::SetNextItemWidth(numeric ? ImGui::GetContentRegionAvail().x * 0.5f
                                            : ImGui::GetContentRegionAvail().x - 24.0f);
            if (ImGui::BeginCombo("##mode", kConditionNames[static_cast<int>(k.mode)])) {
                for (int m = 0; m < 6; ++m) {
                    if (!conditionFits(type, m)) continue;
                    if (ImGui::Selectable(kConditionNames[m], m == static_cast<int>(k.mode))) {
                        k.mode = static_cast<ecs::AnimatorConditionMode>(m);
                        animator_dirty_ = true;
                    }
                }
                ImGui::EndCombo();
            }
            if (numeric) {
                ImGui::SameLine();
                ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 24.0f);
                ImGui::DragFloat("##th", &k.threshold, 0.01f);
                if (ImGui::IsItemDeactivatedAfterEdit()) animator_dirty_ = true;
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("x")) remove_condition = static_cast<int>(i);
            ImGui::PopID();
        }
        if (remove_condition >= 0) {
            t.conditions.erase(t.conditions.begin() + remove_condition);
            animator_dirty_ = true;
        }
        if (ImGui::Button("+ Condición")) {
            ecs::AnimatorCondition k;
            if (!c.parameters.empty()) {
                k.parameter = c.parameters.front().name;
                k.mode = static_cast<ecs::AnimatorConditionMode>(defaultCondition(c.parameters.front().type));
            }
            t.conditions.push_back(std::move(k));
            animator_dirty_ = true;
        }
        if (t.conditions.empty() && !t.has_exit_time) {
            ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.35f, 1.0f), "Sin condiciones ni exit time:\nnunca se dispara.");
        }
        if (ImGui::Button("Borrar transición")) {
            c.transitions.erase(c.transitions.begin() + animator_selected_transition_);
            animator_selected_transition_ = -1;
            animator_dirty_ = true;
        }
    }
}

void EditorApp::drawAnimatorGraph(ecs::Entity preview) {
    ecs::AnimatorController& c = animator_;
    ImGui::BeginChild("animator_graph", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoMove);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImVec2 size = ImGui::GetContentRegionAvail();
    ImGui::InvisibleButton("##canvas", ImVec2(std::max(size.x, 1.0f), std::max(size.y, 1.0f)),
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight |
                               ImGuiButtonFlags_MouseButtonMiddle);
    const bool hovered = ImGui::IsItemHovered();
    ImGuiIO& io = ImGui::GetIO();
    const float zoom = animator_zoom_;
    const auto toScreen = [&](core::Vec2 p) {
        return ImVec2(origin.x + animator_pan_.x + p.x * zoom, origin.y + animator_pan_.y + p.y * zoom);
    };
    const ImVec2 node_size(kNodeWidth * zoom, kNodeHeight * zoom);

    // Posicion de cada nodo: estados >= 0, Any = -1, Entry = -2.
    const auto nodePosition = [&](int node) -> core::Vec2& {
        if (node == ecs::kAnyState) return c.any_state_position;
        if (node == kEntryNode) return c.entry_position;
        return c.states[node].position;
    };
    const auto nodeCenter = [&](int node) {
        const ImVec2 min = toScreen(nodePosition(node));
        return ImVec2(min.x + node_size.x * 0.5f, min.y + node_size.y * 0.5f);
    };
    const int state_count = static_cast<int>(c.states.size());
    const auto nodeAt = [&](ImVec2 mouse) {
        for (int i = state_count - 1; i >= kEntryNode; --i) {
            const ImVec2 min = toScreen(nodePosition(i));
            if (mouse.x >= min.x && mouse.y >= min.y && mouse.x <= min.x + node_size.x &&
                mouse.y <= min.y + node_size.y) {
                return i;
            }
        }
        return -3;
    };

    draw->PushClipRect(origin, ImVec2(origin.x + size.x, origin.y + size.y), true);
    draw->AddRectFilled(origin, ImVec2(origin.x + size.x, origin.y + size.y), theme::kBg1);
    // Rejilla.
    const float step = 32.0f * zoom;
    for (float x = std::fmod(animator_pan_.x, step); x < size.x; x += step) {
        draw->AddLine(ImVec2(origin.x + x, origin.y), ImVec2(origin.x + x, origin.y + size.y), IM_COL32(255, 255, 255, 12));
    }
    for (float y = std::fmod(animator_pan_.y, step); y < size.y; y += step) {
        draw->AddLine(ImVec2(origin.x, origin.y + y), ImVec2(origin.x + size.x, origin.y + y), IM_COL32(255, 255, 255, 12));
    }

    // --- Transiciones (flechas) ---
    const auto arrow = [&](ImVec2 a, ImVec2 b, ImU32 color, float thickness) {
        // Desplazada a un lado: A->B y B->A no se pisan.
        const float dx = b.x - a.x;
        const float dy = b.y - a.y;
        const float length = std::max(std::sqrt(dx * dx + dy * dy), 1.0f);
        const ImVec2 n(-dy / length * 6.0f * zoom, dx / length * 6.0f * zoom);
        a = ImVec2(a.x + n.x, a.y + n.y);
        b = ImVec2(b.x + n.x, b.y + n.y);
        draw->AddLine(a, b, color, thickness);
        const ImVec2 mid((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f);
        const ImVec2 d(dx / length * 7.0f * zoom, dy / length * 7.0f * zoom);
        draw->AddTriangleFilled(ImVec2(mid.x + d.x, mid.y + d.y), ImVec2(mid.x - d.x + d.y * 0.8f, mid.y - d.y - d.x * 0.8f),
                                ImVec2(mid.x - d.x - d.y * 0.8f, mid.y - d.y + d.x * 0.8f), color);
        return std::pair<ImVec2, ImVec2>{a, b};
    };
    if (state_count > 0) {
        arrow(nodeCenter(kEntryNode), nodeCenter(std::clamp(c.default_state, 0, state_count - 1)),
              theme::kAccent, 2.0f);  // entrada -> estado por defecto (acento del tema)
    }
    int hovered_transition = -1;
    for (std::size_t i = 0; i < c.transitions.size(); ++i) {
        const ecs::AnimatorTransition& t = c.transitions[i];
        const bool selected = static_cast<int>(i) == animator_selected_transition_;
        const auto [a, b] = arrow(nodeCenter(t.from), nodeCenter(t.to),
                                  selected ? theme::kAccent : theme::withAlpha(theme::kLabel, 220),
                                  selected ? 3.0f : 2.0f);
        if (hovered && distanceToSegment(io.MousePos, a, b) < 6.0f) hovered_transition = static_cast<int>(i);
    }
    if (animator_link_from_ != -2) {
        draw->AddLine(nodeCenter(animator_link_from_), io.MousePos, theme::kAccent, 2.0f);
    }

    // --- Nodos ---
    const ecs::Animator* live = preview.valid() ? preview.tryGet<ecs::Animator>() : nullptr;
    const asset::ModelData* live_data = preview.valid() ? sync_->actorModelData(preview, scene_) : nullptr;
    const auto drawNode = [&](int node, const char* label, ImU32 fill) {
        const ImVec2 min = toScreen(nodePosition(node));
        const ImVec2 max(min.x + node_size.x, min.y + node_size.y);
        draw->AddRectFilled(min, max, fill, 6.0f * zoom);
        const bool selected = node >= 0 && node == animator_selected_state_;
        draw->AddRect(min, max, selected ? IM_COL32(255, 255, 255, 255) : IM_COL32(0, 0, 0, 160), 6.0f * zoom, 0,
                      selected ? 2.0f : 1.0f);
        // Estado activo en la entidad en vivo (en la capa elegida): barra de progreso del clip.
        if (node >= 0 && live != nullptr && animator_live_.state == node) {
            float progress = std::max(animator_live_.progress, 0.0f);  // capas: su fase
            if (animator_live_.progress < 0.0f && live_data != nullptr) {
                for (const asset::AnimationClip& clip : live_data->animations) {
                    if (clip.name == c.states[node].clip_name && clip.duration > 0.0f) {
                        progress = std::fmod(live->time, clip.duration) / clip.duration;
                    }
                }
            }
            draw->AddRectFilled(ImVec2(min.x + 4.0f, max.y - 6.0f * zoom),
                                ImVec2(min.x + 4.0f + (node_size.x - 8.0f) * progress, max.y - 3.0f * zoom),
                                theme::kYellow, 2.0f);  // en vivo (amarillo, tema)
        }
        ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * std::clamp(zoom, 0.6f, 1.6f));
        const ImVec2 text = ImGui::CalcTextSize(label);
        draw->AddText(ImVec2(min.x + (node_size.x - text.x) * 0.5f, min.y + (node_size.y - text.y) * 0.5f),
                      IM_COL32(245, 245, 245, 255), label);
        ImGui::PopFont();
    };
    if (live != nullptr && animator_layer_ > 0) {
        char text[64];
        std::snprintf(text, sizeof(text), "En vivo: peso %.2f", animator_live_.weight);
        draw->AddText(ImVec2(origin.x + 8.0f, origin.y + 6.0f), theme::kYellow, text);
    }
    drawNode(kEntryNode, "Entry", IM_COL32(60, 140, 70, 255));
    drawNode(ecs::kAnyState, "Cualquier estado", IM_COL32(50, 130, 140, 255));
    for (int i = 0; i < state_count; ++i) {
        ImU32 fill = i == c.default_state ? IM_COL32(168, 36, 42, 255) : IM_COL32(62, 62, 68, 255);  // defecto en rojo
        if (live != nullptr && animator_live_.state == i) fill = IM_COL32(150, 104, 0, 255);  // en vivo: ambar
        else if (live != nullptr && animator_live_.fade_state == i) fill = IM_COL32(110, 84, 30, 255);  // el que se va en un fundido
        const std::string label = c.states[i].isBlendTree()
                                      ? c.states[i].name + (c.states[i].motion == ecs::AnimatorMotion::BlendTree1D ? "\n(Blend 1D)" : "\n(Blend 2D)")
                                      : c.states[i].name;
        drawNode(i, label.c_str(), fill);
    }

    // --- Entrada ---
    static int context_node = -3;
    static core::Vec2 context_position{};
    const int hovered_node = hovered ? nodeAt(io.MousePos) : -3;
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !io.KeyAlt) {
        if (animator_link_from_ != -2) {
            // Terminar la transicion sobre un estado.
            if (hovered_node >= 0 && hovered_node != animator_link_from_) {
                ecs::AnimatorTransition t;
                t.from = animator_link_from_;
                t.to = hovered_node;
                t.has_exit_time = animator_link_from_ >= 0 && c.parameters.empty();  // sin parametros: al acabar
                t.duration = 0.25f;  // fundido corto por defecto (como Unity)
                c.transitions.push_back(std::move(t));
                animator_selected_transition_ = static_cast<int>(c.transitions.size()) - 1;
                animator_selected_state_ = -1;
                animator_dirty_ = true;
            }
            animator_link_from_ = -2;
        } else if (hovered_node != -3) {
            animator_drag_ = hovered_node;
            animator_selected_state_ = hovered_node >= 0 ? hovered_node : -1;
            animator_selected_transition_ = -1;
        } else if (hovered_transition >= 0) {
            animator_selected_transition_ = hovered_transition;
            animator_selected_state_ = -1;
        } else {
            animator_selected_state_ = -1;
            animator_selected_transition_ = -1;
        }
    }
    if (animator_drag_ != -3) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            if (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f) {
                core::Vec2& p = nodePosition(animator_drag_);
                p.x += io.MouseDelta.x / zoom;
                p.y += io.MouseDelta.y / zoom;
                animator_dirty_ = true;
            }
        } else {
            animator_drag_ = -3;
        }
    }
    // Desplazar y zoom.
    if (ImGui::IsItemActive() && (ImGui::IsMouseDragging(ImGuiMouseButton_Middle, 0.0f) ||
                                  (io.KeyAlt && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f)))) {
        animator_pan_.x += io.MouseDelta.x;
        animator_pan_.y += io.MouseDelta.y;
    }
    if (hovered && io.MouseWheel != 0.0f) {
        const float old_zoom = animator_zoom_;
        animator_zoom_ = std::clamp(animator_zoom_ * (io.MouseWheel > 0.0f ? 1.1f : 1.0f / 1.1f), 0.4f, 2.0f);
        // Zoom hacia el raton.
        const float mx = io.MousePos.x - origin.x - animator_pan_.x;
        const float my = io.MousePos.y - origin.y - animator_pan_.y;
        animator_pan_.x -= mx * (animator_zoom_ / old_zoom - 1.0f);
        animator_pan_.y -= my * (animator_zoom_ / old_zoom - 1.0f);
    }
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        animator_link_from_ = -2;
        context_node = hovered_node;
        context_position = core::Vec2{(io.MousePos.x - origin.x - animator_pan_.x) / zoom - kNodeWidth * 0.5f,
                                      (io.MousePos.y - origin.y - animator_pan_.y) / zoom - kNodeHeight * 0.5f};
        if (hovered_node >= 0) {
            animator_selected_state_ = hovered_node;
            animator_selected_transition_ = -1;
        } else if (hovered_node == -3 && hovered_transition >= 0) {
            animator_selected_transition_ = hovered_transition;
            animator_selected_state_ = -1;
        }
        ImGui::OpenPopup(hovered_node != -3 ? "node_menu" : (hovered_transition >= 0 ? "transition_menu" : "canvas_menu"));
    }
    const auto deleteSelected = [&] {
        if (animator_selected_state_ >= 0) {
            c.removeState(animator_selected_state_);
            animator_selected_state_ = -1;
            animator_dirty_ = true;
        } else if (animator_selected_transition_ >= 0) {
            c.transitions.erase(c.transitions.begin() + animator_selected_transition_);
            animator_selected_transition_ = -1;
            animator_dirty_ = true;
        }
    };
    if (ImGui::IsWindowFocused() && ImGui::IsKeyPressed(ImGuiKey_Delete, false)) deleteSelected();
    if (ImGui::IsWindowFocused() && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) animator_link_from_ = -2;

    if (ImGui::BeginPopup("canvas_menu")) {
        const auto addState = [&](const std::string& name, const std::string& clip) {
            ecs::AnimatorState st;
            st.name = name;
            st.clip_name = clip;
            st.position = context_position;
            c.states.push_back(std::move(st));
            animator_selected_state_ = static_cast<int>(c.states.size()) - 1;
            animator_selected_transition_ = -1;
            animator_dirty_ = true;
        };
        if (ImGui::MenuItem("Crear estado vacío")) addState("Estado", "");
        if (ImGui::MenuItem("Crear Blend Tree 1D")) {
            addState("Blend Tree", "");
            ecs::AnimatorState& st = c.states.back();
            st.motion = ecs::AnimatorMotion::BlendTree1D;
            for (const ecs::AnimatorParameter& p : c.parameters) {
                if (p.type == ecs::AnimatorParameterType::Float) {
                    st.blend_parameter = p.name;
                    break;
                }
            }
        }
        if (ImGui::MenuItem("Crear Blend Tree 2D")) {
            addState("Blend Tree 2D", "");
            c.states.back().motion = ecs::AnimatorMotion::BlendTree2D;
        }
        if (live_data != nullptr && !live_data->animations.empty() && ImGui::BeginMenu("Crear estado con clip")) {
            // Id por indice: puede haber clips con el mismo nombre (o sin nombre).
            for (std::size_t i = 0; i < live_data->animations.size(); ++i) {
                const asset::AnimationClip& clip = live_data->animations[i];
                ImGui::PushID(static_cast<int>(i));
                if (ImGui::MenuItem(clip.name.c_str())) addState(clip.name, clip.name);
                ImGui::PopID();
            }
            ImGui::EndMenu();
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Centrar vista")) {
            animator_pan_ = core::Vec2{size.x * 0.4f, size.y * 0.3f};
            animator_zoom_ = 1.0f;
        }
        ImGui::EndPopup();
    }
    if (ImGui::BeginPopup("node_menu")) {
        if (ImGui::MenuItem("Crear transición", nullptr, false, context_node != kEntryNode)) {
            animator_link_from_ = context_node;
        }
        if (context_node >= 0) {
            if (ImGui::MenuItem("Estado por defecto", nullptr, c.default_state == context_node)) {
                c.default_state = context_node;
                animator_dirty_ = true;
            }
            if (ImGui::MenuItem("Duplicar")) {
                ecs::AnimatorState copy = c.states[context_node];
                copy.name += " copia";
                copy.position.y += 60.0f;
                c.states.push_back(std::move(copy));
                animator_dirty_ = true;
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Borrar", "Supr")) {
                animator_selected_state_ = context_node;
                animator_selected_transition_ = -1;
                deleteSelected();
            }
        }
        ImGui::EndPopup();
    }
    if (ImGui::BeginPopup("transition_menu")) {
        if (ImGui::MenuItem("Borrar transición", "Supr")) deleteSelected();
        ImGui::EndPopup();
    }

    // Ayuda.
    const char* hint = animator_link_from_ != -2
                           ? "Clic en el estado destino (Esc cancela)"
                           : "Clic derecho: crear | Arrastrar: mover | Rueda: zoom | Boton central: desplazar";
    draw->AddText(ImVec2(origin.x + 8.0f, origin.y + size.y - ImGui::GetTextLineHeight() - 6.0f),
                  IM_COL32(255, 255, 255, 110), hint);
    draw->PopClipRect();
    ImGui::EndChild();
}

// Blend Tree de un estado: parametros, clips con su umbral (1D) o su punto
// (2D) y un grafico con el valor actual y el peso de cada clip (en vivo, el de
// la entidad seleccionada).
void EditorApp::drawBlendTreeEditor(ecs::AnimatorState& st, const asset::ModelData* data, ecs::Animator* live) {
    ecs::AnimatorController& c = animator_;
    const bool two_d = st.motion == ecs::AnimatorMotion::BlendTree2D;
    const auto parameterCombo = [&](const char* label, std::string& name) {
        if (ImGui::BeginCombo(label, name.empty() ? "(parámetro float)" : name.c_str())) {
            for (const ecs::AnimatorParameter& p : c.parameters) {
                if (p.type != ecs::AnimatorParameterType::Float) continue;
                if (ImGui::Selectable(p.name.c_str(), p.name == name)) {
                    name = p.name;
                    animator_dirty_ = true;
                }
            }
            ImGui::Separator();
            if (ImGui::Selectable("+ Crear parámetro nuevo")) {
                std::string fresh = two_d ? (label[0] == 'Y' ? "MoverY" : "MoverX") : "Velocidad";
                for (int i = 2; c.findParameter(fresh) != nullptr; ++i) fresh = (two_d ? (label[0] == 'Y' ? "MoverY" : "MoverX") : "Velocidad") + std::to_string(i);
                c.parameters.push_back({fresh, ecs::AnimatorParameterType::Float, 0.0f});
                name = fresh;
                animator_dirty_ = true;
            }
            ImGui::EndCombo();
        }
    };
    parameterCombo(two_d ? "X" : "Parámetro", st.blend_parameter);
    if (two_d) parameterCombo("Y", st.blend_parameter_y);

    const float px = live != nullptr ? ecs::animatorParameterValue(c, live->runtime, st.blend_parameter)
                                     : (c.findParameter(st.blend_parameter) ? c.findParameter(st.blend_parameter)->default_value : 0.0f);
    const float py = live != nullptr ? ecs::animatorParameterValue(c, live->runtime, st.blend_parameter_y)
                                     : (c.findParameter(st.blend_parameter_y) ? c.findParameter(st.blend_parameter_y)->default_value : 0.0f);
    const std::vector<float> weights = ecs::blendTreeWeights(st, px, py);

    // --- Grafico ---
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float w = ImGui::GetContentRegionAvail().x;
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const float h = two_d ? std::min(w, 200.0f) : 46.0f;
    const ImVec2 b(a.x + w, a.y + h);
    draw->AddRectFilled(a, b, IM_COL32(24, 25, 30, 255), 6.0f);
    draw->AddRect(a, b, IM_COL32(60, 62, 70, 255), 6.0f);
    if (!st.children.empty()) {
        if (!two_d) {
            float lo = st.children[0].threshold, hi = lo;
            for (const ecs::BlendTreeChild& ch : st.children) {
                lo = std::min(lo, ch.threshold);
                hi = std::max(hi, ch.threshold);
            }
            if (hi - lo < 1e-4f) hi = lo + 1.0f;
            const auto toX = [&](float v) { return a.x + 12.0f + (w - 24.0f) * (v - lo) / (hi - lo); };
            const float mid = a.y + h * 0.5f;
            draw->AddLine(ImVec2(a.x + 12.0f, mid), ImVec2(b.x - 12.0f, mid), IM_COL32(90, 92, 100, 255), 2.0f);
            for (std::size_t k = 0; k < st.children.size(); ++k) {
                const float x = toX(st.children[k].threshold);
                const float r = 4.0f + 7.0f * weights[k];
                draw->AddCircleFilled(ImVec2(x, mid), r, theme::withAlpha(theme::kAccent, static_cast<int>(90 + 165 * weights[k])));
                const std::string tag = std::to_string(k + 1);
                draw->AddText(ImVec2(x - 3.0f, a.y + 3.0f), IM_COL32(200, 204, 212, 255), tag.c_str());
            }
            const float cx = toX(std::clamp(px, lo, hi));
            draw->AddLine(ImVec2(cx, a.y + 4.0f), ImVec2(cx, b.y - 4.0f), theme::kYellow, 2.0f);
        } else {
            float extent = 1.0f;
            for (const ecs::BlendTreeChild& ch : st.children) {
                extent = std::max({extent, std::abs(ch.position.x), std::abs(ch.position.y)});
            }
            extent *= 1.15f;
            const ImVec2 center((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f);
            const float half = std::min(w, h) * 0.5f - 10.0f;
            const auto toScreen = [&](core::Vec2 p) {
                return ImVec2(center.x + p.x / extent * half, center.y - p.y / extent * half);
            };
            draw->AddLine(ImVec2(center.x - half, center.y), ImVec2(center.x + half, center.y), IM_COL32(60, 62, 70, 255));
            draw->AddLine(ImVec2(center.x, center.y - half), ImVec2(center.x, center.y + half), IM_COL32(60, 62, 70, 255));
            for (std::size_t k = 0; k < st.children.size(); ++k) {
                const ImVec2 p = toScreen(st.children[k].position);
                draw->AddCircleFilled(p, 4.0f + 9.0f * weights[k], theme::withAlpha(theme::kAccent, static_cast<int>(90 + 165 * weights[k])));
                const std::string tag = std::to_string(k + 1);
                draw->AddText(ImVec2(p.x + 6.0f, p.y - 16.0f), IM_COL32(200, 204, 212, 255), tag.c_str());
            }
            const ImVec2 cur = toScreen(core::Vec2{std::clamp(px, -extent, extent), std::clamp(py, -extent, extent)});
            draw->AddCircle(cur, 6.0f, theme::kYellow, 16, 2.0f);
            draw->AddCircleFilled(cur, 2.5f, theme::kYellow);
        }
    }
    ImGui::Dummy(ImVec2(w, h + 4.0f));
    ImGui::TextDisabled(live != nullptr ? "En vivo: el naranja es el valor actual; el tamaño, el peso." : "Naranja: valor inicial del parámetro; tamaño: peso de cada clip.");

    // --- Clips ---
    int remove = -1;
    for (std::size_t k = 0; k < st.children.size(); ++k) {
        ecs::BlendTreeChild& ch = st.children[k];
        ImGui::PushID(static_cast<int>(k) + 5000);
        ImGui::Separator();
        ImGui::Text("%zu", k + 1);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 60.0f);
        if (data != nullptr && !data->animations.empty() && !ch.clip.valid()) {
            if (ImGui::BeginCombo("##clip", ch.clip_name.empty() ? "(clip)" : ch.clip_name.c_str())) {
                // Id por indice dentro del popup del combo: nombres de clip repetidos o vacios.
                for (std::size_t i = 0; i < data->animations.size(); ++i) {
                    const asset::AnimationClip& clip = data->animations[i];
                    ImGui::PushID(static_cast<int>(i));
                    if (ImGui::Selectable(clip.name.c_str(), clip.name == ch.clip_name)) {
                        ch.clip_name = clip.name;
                        animator_dirty_ = true;
                    }
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
        } else {
            ImGui::InputTextWithHint("##clip", "nombre del clip", &ch.clip_name);
            if (ImGui::IsItemDeactivatedAfterEdit()) animator_dirty_ = true;
        }
        ImGui::SameLine();
        ImGui::Text("%3.0f%%", weights[k] * 100.0f);
        ImGui::SameLine();
        if (ImGui::SmallButton("x")) remove = static_cast<int>(k);
        if (two_d) {
            float pos[2] = {ch.position.x, ch.position.y};
            ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.6f);
            if (ImGui::DragFloat2("Posición", pos, 0.01f)) ch.position = core::Vec2{pos[0], pos[1]};
            if (ImGui::IsItemDeactivatedAfterEdit()) animator_dirty_ = true;
        } else {
            ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.35f);
            ImGui::DragFloat("Umbral", &ch.threshold, 0.01f);
            if (ImGui::IsItemDeactivatedAfterEdit()) animator_dirty_ = true;
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(70.0f);
        ImGui::DragFloat("Vel.", &ch.speed, 0.01f, -4.0f, 4.0f, "%.2f");
        if (ImGui::IsItemDeactivatedAfterEdit()) animator_dirty_ = true;
        ImGuiPropertyVisitor visitor(database_.get());
        if (visitor.asset({"child_clip", "o un .cranim", "Si se asigna, manda sobre el clip del modelo"}, ch.clip,
                          assets::AssetType::AnimationClip)) {
            animator_dirty_ = true;
        }
        ImGui::PopID();
    }
    if (remove >= 0) {
        st.children.erase(st.children.begin() + remove);
        animator_dirty_ = true;
    }
    if (ImGui::Button("+ Clip")) {
        ecs::BlendTreeChild ch;
        if (!st.children.empty()) {
            ch.threshold = st.children.back().threshold + 1.0f;
        }
        st.children.push_back(ch);
        animator_dirty_ = true;
    }
    if (!two_d) {
        ImGui::SameLine();
        if (ImGui::Button("Umbrales 0, 1, 2...")) {
            for (std::size_t k = 0; k < st.children.size(); ++k) st.children[k].threshold = static_cast<float>(k);
            animator_dirty_ = true;
        }
    } else {
        ImGui::SameLine();
        if (ImGui::Button("Plantilla 8 direcciones")) {
            // Quieto en el centro y 8 direcciones alrededor (los clips se eligen despues).
            static const core::Vec2 kDirs[] = {{0, 0}, {0, 1}, {0.7071f, 0.7071f}, {1, 0}, {0.7071f, -0.7071f},
                                               {0, -1}, {-0.7071f, -0.7071f}, {-1, 0}, {-0.7071f, 0.7071f}};
            st.children.resize(9);
            for (std::size_t k = 0; k < 9; ++k) st.children[k].position = kDirs[k];
            animator_dirty_ = true;
        }
        ImGui::SetItemTooltip("1 quieto (0,0), 2 adelante, 3 adelante-derecha, 4 derecha... en el sentido de las agujas");
    }
}


// Huesos de un .crmask (el de la capa elegida): se editan aqui y Guardar
// escribe el archivo y hace que el juego lo relea (sin esperar a la recarga).
void EditorApp::drawBoneMaskAssetEditor(const Uuid& mask, const std::filesystem::path& path) {
    BoneMaskEdit& st = bone_mask_edit_;
    if (st.uuid != mask) {
        st = BoneMaskEdit{};
        st.uuid = mask;
        std::string error;
        if (!ecs::loadBoneMask(path, st.mask, &error)) std::cerr << "[Animator] " << error << "\n";
    }
    if (!ImGui::TreeNode("Huesos del .crmask")) return;
    int remove = -1;
    for (std::size_t i = 0; i < st.mask.bones.size(); ++i) {
        ecs::BoneMaskEntry& b = st.mask.bones[i];
        ImGui::PushID(static_cast<int>(i));
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.45f);
        if (ImGui::InputText("##bone", &b.bone)) st.dirty = true;
        ImGui::SameLine();
        if (ImGui::Checkbox("hijos", &b.children)) st.dirty = true;
        ImGui::SameLine();
        ImGui::SetNextItemWidth(40.0f);
        if (ImGui::DragFloat("##w", &b.weight, 0.01f, 0.0f, 1.0f, "%.1f")) st.dirty = true;
        ImGui::SameLine();
        if (ImGui::SmallButton("x")) remove = static_cast<int>(i);
        ImGui::PopID();
    }
    if (remove >= 0) {
        st.mask.bones.erase(st.mask.bones.begin() + remove);
        st.dirty = true;
    }
    if (ImGui::SmallButton("+ Hueso##crmask")) {
        st.mask.bones.push_back(ecs::BoneMaskEntry{"Spine", true, 1.0f});
        st.dirty = true;
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!st.dirty);
    if (ImGui::SmallButton("Guardar .crmask")) {
        std::string error;
        if (ecs::saveBoneMask(st.mask, path, &error)) {
            st.dirty = false;
            if (sync_) sync_->reloadBoneMasks();  // todas las capas que la usan
        } else {
            std::cerr << "[Animator] No se pudo guardar la mascara: " << error << "\n";
        }
    }
    ImGui::EndDisabled();
    ImGui::TreePop();
}

}  // namespace cramion::editor
