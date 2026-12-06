// Interfaz del juego en el editor (como el diseñador de UMG): se ve y se usa
// en la vista Juego; fuera de Play, clic selecciona un elemento, arrastrar lo
// mueve y las esquinas le cambian el tamano. Menu GameObject > UI para crear
// Canvas, panel, imagen, texto, boton, slider, campo de texto y casilla, y
// anclas predefinidas en el Inspector del Rect Transform.

#include "EditorApp.h"

#include "UiRenderer.h"

#include <imgui.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>

namespace cramion::editor {

namespace {
constexpr ImU32 kSelection = IM_COL32(255, 160, 40, 255);
}

// UI en el mundo (Canvas en modo Mundo): cada frame, se vea o no la vista
// Juego (sus paneles salen tambien en la vista Escena y en el casco). En Play
// se usa con los rayos de las manos (XR Interactor).
void EditorApp::updateWorldUi() {
    const bool running = play_state_ == PlayState::Playing;
    ui_.updateWorld(world_, xr_rig_.uiPointers(), running, static_cast<float>(ImGui::GetTime()));
    xr_rig_.setUiHits(ui_.pointerHits());
    dispatchUiEvents();
    renderer_.setWorldUi(buildWorldUi(ui_.worldCanvases(), imgui_, project_.assetsFolder()));
}

// Los eventos de la UI (clic, valor...) a los scripts de C++.
void EditorApp::dispatchUiEvents() {
    for (const ui::UiEvent& e : ui_.takeEvents()) {
        switch (e.kind) {
            case ui::UiEvent::Kind::Click: scripts_.callMethod(e.target, e.method, e.source); break;
            case ui::UiEvent::Kind::Number: scripts_.callMethod(e.target, e.method, e.number); break;
            case ui::UiEvent::Kind::Text: scripts_.callMethod(e.target, e.method, e.text); break;
            case ui::UiEvent::Kind::Bool: scripts_.callMethod(e.target, e.method, e.flag); break;
            case ui::UiEvent::Kind::Pointer: scripts_.callMethod(e.target, e.method, e.source); break;
        }
        // Y al script de C++ del objeto (Script::on("OnJugar", ...) / onMessage).
        switch (e.kind) {
            case ui::UiEvent::Kind::Click: cpp_scripts_.sendMessage(e.target, e.method, cpp_scripts_.entityJson(e.source)); break;
            case ui::UiEvent::Kind::Number: cpp_scripts_.sendMessage(e.target, e.method, nlohmann::json(e.number).dump()); break;
            case ui::UiEvent::Kind::Text: cpp_scripts_.sendMessage(e.target, e.method, nlohmann::json(e.text).dump()); break;
            case ui::UiEvent::Kind::Bool: cpp_scripts_.sendMessage(e.target, e.method, e.flag ? "true" : "false"); break;
            case ui::UiEvent::Kind::Pointer: {
                // UIEventTrigger: {entity, position, button, other}.
                const nlohmann::json v{
                    {"entity", nlohmann::json::parse(cpp_scripts_.entityJson(e.source))},
                    {"position", {{"$v", {e.position.x, e.position.y, 0.0f}}}},
                    {"button", e.button},
                    {"wheel", e.number},
                    {"other", e.other.valid() ? nlohmann::json::parse(cpp_scripts_.entityJson(e.other)) : nlohmann::json()}};
                cpp_scripts_.sendMessage(e.target, e.method, v.dump());
                break;
            }
        }
    }
}

void EditorApp::drawGameUi(ImVec2 origin, ImVec2 size) {
    const bool hovered = ImGui::IsWindowHovered();
    const bool running = play_state_ == PlayState::Playing;
    const ui::UiInput input = uiInputFromImGui(origin, size, hovered && running, running && ui_.typing());
    ui_.setAssetsRoot(project_.assetsFolder());  // mascaras por sprite
    ui_.update(world_, size.x, size.y, input, running, static_cast<float>(ImGui::GetTime()));
    dispatchUiEvents();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->PushClipRect(origin, ImVec2(origin.x + size.x, origin.y + size.y), true);
    drawUiList(draw, origin, ui_.drawList(), imgui_, project_.assetsFolder());

    // --- Diseñador (fuera de Play) ---
    if (!playing()) {
        const ImGuiIO& io = ImGui::GetIO();
        const float mx = io.MousePos.x - origin.x;
        const float my = io.MousePos.y - origin.y;
        const ecs::Entity selected = world_.find(active_);
        ui::UiRect sel_rect;
        const bool has_rect = selected.valid() && selected.has<ui::RectTransform>() && ui_.rectOf(selected.handle(), sel_rect);
        int hovered_handle = -1;  // 0 mover, 1..4 esquinas
        // Girado o escalado (RectTransform.rotation/scale): su contorno real,
        // sin asas de las esquinas (el tamano se cambia en el Inspector).
        ui::UiXform sel_xform;
        const bool sel_transformed = has_rect && ui_.xformOf(selected.handle(), sel_xform) && !sel_xform.isIdentity();
        if (has_rect) {
            const ImVec2 a{origin.x + sel_rect.x, origin.y + sel_rect.y};
            const ImVec2 b{a.x + sel_rect.w, a.y + sel_rect.h};
            if (sel_transformed) {
                const ui::UiPolygon q = ui::rectPolygon(sel_rect, sel_xform);
                ImVec2 outline[4];
                for (int i = 0; i < 4; ++i) outline[i] = ImVec2(origin.x + q[static_cast<std::size_t>(i)].x, origin.y + q[static_cast<std::size_t>(i)].y);
                draw->AddPolyline(outline, 4, kSelection, ImDrawFlags_Closed, 2.0f);
            } else {
                draw->AddRect(a, b, kSelection, 0.0f, 0, 2.0f);
            }
            const ImVec2 corners[4] = {a, ImVec2(b.x, a.y), b, ImVec2(a.x, b.y)};
            for (int i = 0; i < 4 && !sel_transformed; ++i) {
                const bool over = hovered && std::abs(io.MousePos.x - corners[i].x) < 7.0f && std::abs(io.MousePos.y - corners[i].y) < 7.0f;
                if (over) hovered_handle = i + 1;
                draw->AddRectFilled(ImVec2(corners[i].x - 5, corners[i].y - 5), ImVec2(corners[i].x + 5, corners[i].y + 5),
                                    over ? IM_COL32(255, 220, 120, 255) : IM_COL32(255, 255, 255, 255));
                draw->AddRect(ImVec2(corners[i].x - 5, corners[i].y - 5), ImVec2(corners[i].x + 5, corners[i].y + 5), kSelection);
            }
            // Anclas: triangulitos donde estan (sobre el rectangulo del padre).
            const ui::RectTransform& rt = selected.get<ui::RectTransform>();
            ui::UiRect parent{0.0f, 0.0f, size.x, size.y};
            if (const ecs::Entity p = selected.parent(); p.valid()) ui_.rectOf(p.handle(), parent);
            for (int i = 0; i < 4; ++i) {
                const float ax = i % 2 == 0 ? rt.anchor_min.x : rt.anchor_max.x;
                const float ay = i < 2 ? rt.anchor_min.y : rt.anchor_max.y;
                const ImVec2 p{origin.x + parent.x + parent.w * ax, origin.y + parent.y + parent.h * ay};
                draw->AddTriangleFilled(p, ImVec2(p.x - 6, p.y - 10), ImVec2(p.x + 6, p.y - 10), IM_COL32(120, 200, 255, 230));
            }
            const core::Vec2 local = sel_transformed ? sel_xform.inverse().apply(mx, my) : core::Vec2{mx, my};
            if (hovered && hovered_handle < 0 && sel_rect.contains(local.x, local.y)) hovered_handle = 0;
        }
        if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            if (hovered_handle >= 1 || (hovered_handle == 0 && has_rect)) {
                const ui::RectTransform& rt = selected.get<ui::RectTransform>();
                ui_drag_ = UiDrag{true, selected.uuid(), hovered_handle, io.MousePos, rt.position, rt.size,
                                  ui_.scaleOf(selected.handle())};
            } else {
                const entt::entity hit = ui_.pick(mx, my);
                if (hit != entt::null) {
                    ecs::Entity e = world_.wrap(hit);
                    selectOnly(e.uuid());
                    revealInHierarchy(e.uuid());
                    if (e.has<ui::RectTransform>()) {
                        const ui::RectTransform& rt = e.get<ui::RectTransform>();
                        ui_drag_ = UiDrag{true, e.uuid(), 0, io.MousePos, rt.position, rt.size, ui_.scaleOf(hit)};
                    }
                }
            }
        }
        if (ui_drag_.active) {
            ecs::Entity e = world_.find(ui_drag_.entity);
            ui::RectTransform* rt = e.valid() ? e.tryGet<ui::RectTransform>() : nullptr;
            if (rt == nullptr || !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                if (rt != nullptr && (rt->position.x != ui_drag_.start_position.x || rt->position.y != ui_drag_.start_position.y ||
                                      rt->size.x != ui_drag_.start_size.x || rt->size.y != ui_drag_.start_size.y)) {
                    commit();
                }
                ui_drag_.active = false;
            } else {
                const float s = std::max(ui_drag_.scale, 1e-3f);
                const core::Vec2 d{(io.MousePos.x - ui_drag_.start_mouse.x) / s, (io.MousePos.y - ui_drag_.start_mouse.y) / s};
                if (ui_drag_.mode == 0) {
                    rt->position = core::Vec2{ui_drag_.start_position.x + d.x, ui_drag_.start_position.y + d.y};
                } else {
                    // Esquina: crece hacia ese lado; la opuesta se queda quieta.
                    const float sx = (ui_drag_.mode == 2 || ui_drag_.mode == 3) ? 1.0f : -1.0f;
                    const float sy = (ui_drag_.mode == 3 || ui_drag_.mode == 4) ? 1.0f : -1.0f;
                    const core::Vec2 grow{d.x * sx, d.y * sy};
                    rt->size = core::Vec2{std::max(ui_drag_.start_size.x + grow.x, 4.0f - (rt->anchor_max.x - rt->anchor_min.x) * 1e4f),
                                          std::max(ui_drag_.start_size.y + grow.y, 4.0f - (rt->anchor_max.y - rt->anchor_min.y) * 1e4f)};
                    const float gx = rt->size.x - ui_drag_.start_size.x;
                    const float gy = rt->size.y - ui_drag_.start_size.y;
                    rt->position = core::Vec2{ui_drag_.start_position.x + gx * (sx > 0 ? rt->pivot.x : rt->pivot.x - 1.0f),
                                              ui_drag_.start_position.y + gy * (sy > 0 ? rt->pivot.y : rt->pivot.y - 1.0f)};
                }
            }
        }
        if (ui_.drawList().empty() && world_.registry().view<ui::Canvas>().empty()) {
            // Nada
        }
    }
    draw->PopClipRect();
}

// Canvas raiz (o uno nuevo) donde colgar un elemento nuevo.
ecs::Entity EditorApp::uiParentForNewElement() {
    // Lo seleccionado, si esta dentro de un Canvas.
    for (ecs::Entity e = world_.find(active_); e.valid(); e = e.parent()) {
        if (e.has<ui::Canvas>()) return world_.find(active_);
    }
    ecs::Entity canvas;
    world_.forEachDepthFirst([&](ecs::Entity e) {
        if (!canvas.valid() && e.has<ui::Canvas>()) canvas = e;
    });
    if (!canvas.valid()) {
        canvas = world_.create("Canvas");
        canvas.add<ui::Canvas>();
    }
    return canvas;
}

ecs::Entity EditorApp::createUiElement(int kind) {
    if (kind == 0) {
        ecs::Entity canvas = world_.create("Canvas");
        canvas.add<ui::Canvas>();
        selectOnly(canvas.uuid());
        revealInHierarchy(canvas.uuid());
        commit();
        return canvas;
    }
    static constexpr const char* kNames[] = {"Canvas",   "Panel",       "Imagen",  "Texto", "Boton",  "Slider", "Campo de texto",
                                             "Casilla",  "Desplegable", "Scroll View", "Columna", "Fila", "Rejilla"};
    const ecs::Entity parent = uiParentForNewElement();
    ecs::Entity e = world_.create(kNames[std::clamp(kind, 0, 12)], parent);
    ui::RectTransform& rt = e.add<ui::RectTransform>();
    const auto label = [&](const char* text, float font_size, ui::HAlign align) {
        ecs::Entity t = world_.create("Texto", e);
        ui::RectTransform& trt = t.add<ui::RectTransform>();
        trt.anchor_min = core::Vec2{0.0f, 0.0f};
        trt.anchor_max = core::Vec2{1.0f, 1.0f};
        trt.size = core::Vec2{0.0f, 0.0f};
        ui::Text& text_component = t.add<ui::Text>();
        text_component.text = text;
        text_component.font_size = font_size;
        text_component.h_align = align;
        return t;
    };
    switch (kind) {
        case 1: {  // Panel: estirado, oscuro translucido
            rt.anchor_min = core::Vec2{0.0f, 0.0f};
            rt.anchor_max = core::Vec2{1.0f, 1.0f};
            rt.size = core::Vec2{-80.0f, -80.0f};
            ui::Image& image = e.add<ui::Image>();
            image.color = core::Vec3{0.08f, 0.09f, 0.11f};
            image.alpha = 0.85f;
            image.corner_radius = 12.0f;
            break;
        }
        case 2:
            rt.size = core::Vec2{200.0f, 200.0f};
            e.add<ui::Image>();
            break;
        case 3: {
            rt.size = core::Vec2{400.0f, 80.0f};
            e.add<ui::Text>().text = "Nuevo texto";
            break;
        }
        case 4:
            rt.size = core::Vec2{260.0f, 70.0f};
            e.add<ui::Button>();
            label("Boton", 30.0f, ui::HAlign::Center);
            break;
        case 5:
            rt.size = core::Vec2{360.0f, 36.0f};
            e.add<ui::Slider>();
            break;
        case 6:
            rt.size = core::Vec2{420.0f, 60.0f};
            e.add<ui::InputField>();
            break;
        case 7: {
            rt.size = core::Vec2{260.0f, 44.0f};
            e.add<ui::Toggle>();
            ecs::Entity t = label("Casilla", 26.0f, ui::HAlign::Left);
            ui::RectTransform& trt = t.get<ui::RectTransform>();
            trt.position = core::Vec2{56.0f, 0.0f};
            trt.size = core::Vec2{-56.0f, 0.0f};
            trt.pivot = core::Vec2{0.0f, 0.5f};
            break;
        }
        case 8:
            rt.size = core::Vec2{320.0f, 56.0f};
            e.add<ui::Dropdown>().options = {"Baja", "Media", "Alta", "Ultra"};
            break;
        case 9: {  // Scroll View con un Content en columna que crece con los hijos
            rt.size = core::Vec2{480.0f, 420.0f};
            e.add<ui::ScrollView>().background_alpha = 0.6f;
            ecs::Entity content = world_.create("Content", e);
            ui::RectTransform& crt = content.add<ui::RectTransform>();
            crt.anchor_min = core::Vec2{0.0f, 0.0f};
            crt.anchor_max = core::Vec2{1.0f, 0.0f};
            crt.pivot = core::Vec2{0.5f, 0.0f};
            crt.size = core::Vec2{0.0f, 0.0f};
            ui::LayoutGroup& lg = content.add<ui::LayoutGroup>();
            lg.fit_content = true;
            for (int i = 1; i <= 12; ++i) {
                ecs::Entity item = world_.create("Elemento " + std::to_string(i), content);
                item.add<ui::RectTransform>().size = core::Vec2{0.0f, 56.0f};
                ui::Image& img = item.add<ui::Image>();
                img.color = core::Vec3{0.16f, 0.17f, 0.21f};
                img.corner_radius = 8.0f;
                ecs::Entity t = world_.create("Texto", item);
                ui::RectTransform& trt = t.add<ui::RectTransform>();
                trt.anchor_min = core::Vec2{0.0f, 0.0f};
                trt.anchor_max = core::Vec2{1.0f, 1.0f};
                trt.size = core::Vec2{-24.0f, 0.0f};
                ui::Text& tx = t.add<ui::Text>();
                tx.text = "<b>Elemento " + std::to_string(i) + "</b>  <color=#9aa0aa>texto enriquecido</color>";
                tx.font_size = 24.0f;
                tx.h_align = ui::HAlign::Left;
            }
            break;
        }
        case 10:
        case 11:
        case 12: {  // Columna, fila o rejilla
            rt.size = kind == 11 ? core::Vec2{640.0f, 120.0f} : core::Vec2{420.0f, 420.0f};
            ui::Image& bg = e.add<ui::Image>();
            bg.color = core::Vec3{0.08f, 0.09f, 0.11f};
            bg.alpha = 0.8f;
            bg.corner_radius = 10.0f;
            ui::LayoutGroup& lg = e.add<ui::LayoutGroup>();
            lg.type = kind == 10 ? ui::LayoutType::Vertical : (kind == 11 ? ui::LayoutType::Horizontal : ui::LayoutType::Grid);
            lg.expand_width = kind != 12;
            lg.cell_size = core::Vec2{120.0f, 120.0f};
            for (int i = 1; i <= (kind == 12 ? 9 : 4); ++i) {
                ecs::Entity item = world_.create("Boton " + std::to_string(i), e);
                item.add<ui::RectTransform>().size = kind == 11 ? core::Vec2{140.0f, 0.0f} : core::Vec2{0.0f, 70.0f};
                item.add<ui::Button>();
                ecs::Entity t = world_.create("Texto", item);
                ui::RectTransform& trt = t.add<ui::RectTransform>();
                trt.anchor_min = core::Vec2{0.0f, 0.0f};
                trt.anchor_max = core::Vec2{1.0f, 1.0f};
                trt.size = core::Vec2{0.0f, 0.0f};
                t.add<ui::Text>().text = std::to_string(i);
            }
            break;
        }
        default:
            break;
    }
    selectOnly(e.uuid());
    revealInHierarchy(e.uuid());
    commit();
    return e;
}

void EditorApp::drawUiCreateMenu() {
    if (!ImGui::BeginMenu("UI")) return;
    static constexpr const char* kItems[] = {"Canvas",      "Panel",       "Imagen",           "Texto",
                                             "Botón",       "Slider",      "Campo de texto",   "Casilla",
                                             "Desplegable", "Scroll View", "Columna (Layout)", "Fila (Layout)",
                                             "Rejilla (Layout)"};
    for (int i = 0; i < 13; ++i) {
        if (i == 8 || i == 10) ImGui::Separator();
        if (ImGui::MenuItem(kItems[i])) createUiElement(i);
    }
    ImGui::EndMenu();
}

// Anclas predefinidas (como las de UMG / Unity): arriba/centro/abajo por
// izquierda/centro/derecha, y estirar en horizontal, vertical o ambos.
void EditorApp::drawRectTransformInspector(ecs::Entity entity) {
    ui::RectTransform* rt = entity.tryGet<ui::RectTransform>();
    if (rt == nullptr) return;
    ImGui::TextDisabled("Anclas (Mayus: tambien el pivote y la posicion)");
    const float cell = 34.0f;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    // Columnas: izq, centro, der, estirar; filas: arriba, medio, abajo, estirar.
    static constexpr float kMin[4] = {0.0f, 0.5f, 1.0f, 0.0f};
    static constexpr float kMax[4] = {0.0f, 0.5f, 1.0f, 1.0f};
    for (int row = 0; row < 4; ++row) {
        for (int col = 0; col < 4; ++col) {
            if (col > 0) ImGui::SameLine();
            ImGui::PushID(row * 4 + col);
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const bool current = rt->anchor_min.x == kMin[col] && rt->anchor_max.x == kMax[col] &&
                                 rt->anchor_min.y == kMin[row] && rt->anchor_max.y == kMax[row];
            if (ImGui::InvisibleButton("##preset", ImVec2(cell, cell))) {
                rt->anchor_min = core::Vec2{kMin[col], kMin[row]};
                rt->anchor_max = core::Vec2{kMax[col], kMax[row]};
                if (ImGui::GetIO().KeyShift) {
                    rt->pivot = core::Vec2{col == 3 ? 0.5f : kMin[col], row == 3 ? 0.5f : kMin[row]};
                    rt->position = core::Vec2{0.0f, 0.0f};
                }
                if (col == 3) rt->size.x = ImGui::GetIO().KeyShift ? 0.0f : std::min(rt->size.x, 0.0f);
                if (row == 3) rt->size.y = ImGui::GetIO().KeyShift ? 0.0f : std::min(rt->size.y, 0.0f);
                commit();
            }
            const bool over = ImGui::IsItemHovered();
            draw->AddRectFilled(p, ImVec2(p.x + cell, p.y + cell),
                                current ? IM_COL32(40, 90, 160, 255) : (over ? IM_COL32(70, 70, 80, 255) : IM_COL32(45, 45, 52, 255)), 4.0f);
            // Dibujito: el rectangulo y donde se ancla.
            const ImVec2 a{p.x + 7, p.y + 7};
            const ImVec2 b{p.x + cell - 7, p.y + cell - 7};
            draw->AddRect(a, b, IM_COL32(150, 150, 160, 255));
            const float x0 = a.x + (b.x - a.x) * kMin[col];
            const float x1 = a.x + (b.x - a.x) * kMax[col];
            const float y0 = a.y + (b.y - a.y) * kMin[row];
            const float y1 = a.y + (b.y - a.y) * kMax[row];
            if (col == 3 || row == 3) {
                draw->AddRectFilled(ImVec2(x0 - 2, y0 - 2), ImVec2(x1 + 2, y1 + 2), IM_COL32(255, 160, 60, 200));
            } else {
                draw->AddCircleFilled(ImVec2(x0, y0), 3.0f, IM_COL32(255, 160, 60, 255));
            }
            ImGui::PopID();
        }
    }
}

}  // namespace cramion::editor
