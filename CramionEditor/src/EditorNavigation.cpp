// Navegacion en el editor, como en Unreal:
//
//   - La malla se genera sola y en tiempo real mientras se edita (mover un
//     collider rehace solo sus baldosas, en hilos de fondo).
//   - Se ve en la vista de escena en verde, con su borde (tecla P o el boton
//     "Nav" de la barra), las zonas de Evitar en naranja, los volumenes y los
//     modificadores como cajas y, en Play, el camino de cada agente.
//   - Ventana Navegacion: los ajustes del agente y de la malla
//     (ProjectSettings/Navigation.json), estadisticas y "Reconstruir".
//   - Crear > Navegacion: volumen de NavMesh (ajustado a la escena),
//     modificador y enlace.
//
// 3.0:
//   - "Hornear" guarda la malla en <escena>.crnav. Al abrir la escena (y en
//     Play, en el juego y en el servidor) las baldosas cuyas entradas no
//     cambiaron se cargan sin generar; las demas se generan como siempre.
//   - Enlaces (NavMeshLink): un arco de su inicio a su final (con flecha si
//     es de un solo sentido) y su ancho; en la malla, los ya enganchados.
//   - Areas del proyecto con su color (en la malla y en los modificadores) y
//     tipos de agente (una malla por tipo: se ve la del tipo elegido).

#include "EditorApp.h"

#include <imgui.h>
#include <imgui_stdlib.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iostream>
#include <iterator>

namespace cramion::editor {

using core::Mat4;
using core::Vec3;

namespace {

constexpr ImU32 kNavFill = IM_COL32(46, 204, 90, 96);
constexpr ImU32 kNavAvoidFill = IM_COL32(240, 150, 40, 110);
constexpr ImU32 kNavEdge = IM_COL32(24, 120, 52, 235);
constexpr ImU32 kVolumeColor = IM_COL32(255, 170, 40, 255);
constexpr ImU32 kBlockColor = IM_COL32(235, 70, 70, 255);
constexpr ImU32 kAvoidColor = IM_COL32(240, 150, 40, 255);
constexpr ImU32 kPathColor = IM_COL32(255, 225, 60, 255);
constexpr ImU32 kAgentColor = IM_COL32(90, 200, 255, 255);
constexpr ImU32 kLinkColor = IM_COL32(80, 220, 255, 255);
constexpr ImU32 kMeshLinkColor = IM_COL32(40, 160, 255, 255);
constexpr ImU32 kInactiveColor = IM_COL32(150, 150, 150, 255);

ImU32 withAlpha(ImU32 color, int alpha) {
    return (color & 0x00FFFFFFu) | (static_cast<ImU32>(std::clamp(alpha, 0, 255)) << 24);
}

// Relleno de cada area en la vista: 0 suelo (verde), 1 Evitar (naranja) y
// las del proyecto por su indice.
ImU32 areaFill(int area) {
    if (area <= navigation::kNavAreaGround) return kNavFill;
    if (area == navigation::kNavAreaAvoid) return kNavAvoidFill;
    static constexpr ImU32 kPalette[] = {
        IM_COL32(70, 140, 255, 110),  IM_COL32(200, 80, 220, 110),  IM_COL32(240, 220, 60, 110),
        IM_COL32(60, 220, 220, 110),  IM_COL32(255, 90, 120, 110),  IM_COL32(150, 110, 60, 110),
        IM_COL32(160, 230, 90, 110),  IM_COL32(120, 120, 255, 110), IM_COL32(255, 160, 200, 110),
        IM_COL32(100, 200, 160, 110), IM_COL32(220, 140, 90, 110),  IM_COL32(180, 180, 180, 110),
        IM_COL32(90, 90, 160, 110),   IM_COL32(230, 110, 40, 110)};
    return kPalette[static_cast<std::size_t>(area - navigation::kNavFirstProjectArea) % std::size(kPalette)];
}

ImVec4 toImVec4(ImU32 color) {
    return ImVec4(static_cast<float>(color & 0xFF) / 255.0f, static_cast<float>((color >> 8) & 0xFF) / 255.0f,
                  static_cast<float>((color >> 16) & 0xFF) / 255.0f, 1.0f);
}

Vec3 transformPoint(const Mat4& m, const Vec3& p) {
    const core::Vec4 r = m * core::Vec4{p.x, p.y, p.z, 1.0f};
    return Vec3{r.x, r.y, r.z};
}

// Matriz de una caja de `size` centrada en la entidad, alineada con el mundo
// (el volumen de NavMesh no gira).
Mat4 axisAlignedBox(const ecs::Entity& e, const Vec3& size) {
    const Mat4& w = e.worldMatrix();
    Vec3 lo{1e9f, 1e9f, 1e9f};
    Vec3 hi{-1e9f, -1e9f, -1e9f};
    for (int i = 0; i < 8; ++i) {
        const core::Vec4 p = w * core::Vec4{((i & 1) ? 0.5f : -0.5f) * std::abs(size.x),
                                            ((i & 2) ? 0.5f : -0.5f) * std::abs(size.y),
                                            ((i & 4) ? 0.5f : -0.5f) * std::abs(size.z), 1.0f};
        lo = Vec3{std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
        hi = Vec3{std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
    }
    return core::translate((lo + hi) * 0.5f) * core::scale(hi - lo);
}

// Las areas del proyecto con nombre (para los desplegables).
std::vector<std::string> areaNames(const navigation::NavigationSettings& s) {
    std::vector<std::string> names;
    for (int i = 0; i < navigation::kNavAreaCount; ++i) {
        std::string name = s.areaName(i);
        if (!name.empty()) names.push_back(std::move(name));
    }
    return names;
}

// Desplegable de un texto entre opciones (el valor actual aunque no este).
bool comboText(const char* label, std::string& value, const std::vector<std::string>& options, const char* empty_label) {
    bool changed = false;
    const std::string preview = value.empty() ? std::string(empty_label) : value;
    if (ImGui::BeginCombo(label, preview.c_str())) {
        for (const std::string& option : options) {
            const bool selected = option == value || (value.empty() && option == empty_label);
            if (ImGui::Selectable(option.c_str(), selected)) {
                value = option == empty_label ? std::string() : option;
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    return changed;
}

}  // namespace

// -----------------------------------------------------------------------------
// Ajustes y ciclo
// -----------------------------------------------------------------------------

void EditorApp::loadNavigationSettings() {
    nav_settings_ = navigation::NavigationSettings{};
    const std::filesystem::path file = project_.settingsFolder() / "Navigation.json";
    if (!navigation::loadNavigationSettings(file, nav_settings_)) {
        saveNavigationSettings();  // primera vez: con los valores por defecto
    }
    nav_.setSettings(nav_settings_);
}

void EditorApp::saveNavigationSettings() {
    if (!has_project_ && project_.folder.empty()) return;
    const std::filesystem::path file = project_.settingsFolder() / "Navigation.json";
    if (!navigation::saveNavigationSettings(file, nav_settings_)) {
        std::cerr << "[Navegacion] No se pudo guardar " << dialogs::utf8(file) << "\n";
    }
}

void EditorApp::updateNavigation(float delta_seconds) {
    if (!has_project_ || world_workspace_ != 0) return;  // la malla es de la escena, no del prefab
    switch (play_state_) {
        case PlayState::Edit:
            nav_.update(world_, delta_seconds, false, true);
            break;
        case PlayState::Playing:
            nav_.update(world_, delta_seconds, true, nav_settings_.runtime_generation);
            break;
        case PlayState::Paused:
            nav_.update(world_, step_requests_ > 0 ? physics_settings_.fixed_step : 0.0f, step_requests_ > 0,
                        nav_settings_.runtime_generation);
            break;
    }
}

// -----------------------------------------------------------------------------
// Malla horneada (<escena>.crnav)
// -----------------------------------------------------------------------------

void EditorApp::loadSceneNavigation() { loadSceneNavigation(scene_path_); }

void EditorApp::loadSceneNavigation(const std::filesystem::path& scene) {
    nav_bake_message_.clear();  // el del horneado de otra escena
    std::string error;
    if (!navigation::loadSceneNavMesh(nav_, scene, &error)) std::cerr << "[Navegacion] " << error << "\n";
}

bool EditorApp::bakeNavigation(std::string* message) {
    const auto fail = [&](const std::string& text) {
        std::cerr << "[Navegacion] No se pudo hornear: " << text << "\n";
        if (message != nullptr) *message = "No se pudo hornear: " + text;
        return false;
    };
    if (!has_project_) return fail("no hay un proyecto abierto");
    if (playing()) return fail("sal de Play (se hornea la escena del editor)");
    if (world_workspace_ != 0) return fail("vuelve a la escena (la malla es de la escena, no del prefab)");
    if (scene_path_.empty()) return fail("guarda la escena primero (el .crnav va junto al .crscene)");
    // Lo que falte, generado ya (en el editor la malla suele estar al dia).
    nav_.waitForBuild(world_, 120.0f);
    if (nav_.building()) return fail("la malla no termino de generarse en 2 minutos (prueba otra vez)");
    navigation::NavBakeReport report;
    std::string error;
    const std::filesystem::path file = navigation::navMeshFile(scene_path_);
    if (!nav_.saveBaked(file, &report, &error)) return fail(error);
    char text[256];
    std::snprintf(text, sizeof(text), "Horneado: %d baldosas de %d tipo%s de agente (%.0f KB) en %s", report.tiles,
                  report.agent_types, report.agent_types == 1 ? "" : "s", static_cast<double>(report.bytes) / 1024.0,
                  dialogs::utf8(file.filename()).c_str());
    std::cout << "[Navegacion] " << text << "\n";
    if (message != nullptr) *message = text;
    return true;
}

// -----------------------------------------------------------------------------
// Vista de escena
// -----------------------------------------------------------------------------

void EditorApp::drawNavigationGizmos() {
    if (!has_project_) return;
    ImGuiIO& io = ImGui::GetIO();
    // P: mostrar/ocultar la navegacion (la tecla de Unreal).
    if ((view_hovered_ || view_focused_) && !io.WantTextInput && !flying_ && !io.KeyCtrl && !io.KeyAlt &&
        ImGui::IsKeyPressed(ImGuiKey_P, false)) {
        show_navigation_ = !show_navigation_;
    }

    // --- Volumenes y modificadores (siempre, como las brochas de Unreal) ---
    for (const entt::entity h : world_.registry().view<navigation::NavMeshBounds>()) {
        const ecs::Entity e = world_.wrap(h);
        if (!e.activeInHierarchy()) continue;
        const bool selected = isSelected(e.uuid());
        if (!selected && !show_navigation_) continue;
        overlayBoxEdges(axisAlignedBox(e, e.get<navigation::NavMeshBounds>().size),
                        selected ? kVolumeColor : withAlpha(kVolumeColor, 150));
    }
    for (const entt::entity h : world_.registry().view<navigation::NavModifier>()) {
        const ecs::Entity e = world_.wrap(h);
        if (!e.activeInHierarchy()) continue;
        const bool selected = isSelected(e.uuid());
        if (!selected && !show_navigation_) continue;
        const navigation::NavModifier& m = e.get<navigation::NavModifier>();
        ImU32 color = m.area == navigation::NavArea::Block ? kBlockColor : kAvoidColor;
        if (m.area == navigation::NavArea::Custom) {
            const int area = nav_settings_.findArea(m.area_name);
            color = area < 0 ? kInactiveColor : withAlpha(areaFill(area), 255);  // sin area: no hace nada
        }
        overlayBoxEdges(e.worldMatrix() * core::scale(Vec3{std::abs(m.size.x), std::abs(m.size.y), std::abs(m.size.z)}),
                        selected ? color : withAlpha(color, 150));
    }
    // --- Enlaces: un arco del inicio al final (flecha si es de un solo sentido) ---
    for (const entt::entity h : world_.registry().view<navigation::NavMeshLink>()) {
        const ecs::Entity e = world_.wrap(h);
        if (!e.activeInHierarchy()) continue;
        const bool selected = isSelected(e.uuid());
        if (!selected && !show_navigation_) continue;
        const navigation::NavMeshLink& l = e.get<navigation::NavMeshLink>();
        const Mat4& w = e.worldMatrix();
        const Vec3 a = transformPoint(w, l.start);
        const Vec3 b = transformPoint(w, l.end);
        const ImU32 color = selected ? kLinkColor : withAlpha(kLinkColor, 170);
        Vec3 side{-(b.z - a.z), 0.0f, b.x - a.x};
        if (core::length(side) < 1e-4f) side = transformPoint(w, Vec3{1.0f, 0.0f, 0.0f}) - transformPoint(w, Vec3{});
        side.y = 0.0f;
        side = core::length(side) > 1e-4f ? core::normalize(side) : Vec3{1.0f, 0.0f, 0.0f};
        const float half = std::max(l.width, 0.0f) * 0.5f;
        const float height = std::max(0.4f, core::length(b - a) * 0.25f);
        const auto arc = [&](const Vec3& offset, ImU32 c) {
            constexpr int kSteps = 16;
            Vec3 previous = a + offset;
            for (int i = 1; i <= kSteps; ++i) {
                const float t = static_cast<float>(i) / kSteps;
                const Vec3 p = a + (b - a) * t + offset + Vec3{0.0f, height * 4.0f * t * (1.0f - t), 0.0f};
                overlayLine(previous, p, c);
                previous = p;
            }
        };
        arc(Vec3{}, color);
        if (half > 0.0f) {
            arc(side * half, withAlpha(color, 110));
            arc(side * -half, withAlpha(color, 110));
            overlayLine(a - side * half, a + side * half, color);
            overlayLine(b - side * half, b + side * half, color);
        }
        overlayScreenDisc(a, 0.1f, color);
        overlayScreenDisc(b, 0.1f, color);
        if (!l.bidirectional) {
            // Flecha al final del arco (llega bajando hacia b).
            const Vec3 near_end = a + (b - a) * 0.9f + Vec3{0.0f, height * 4.0f * 0.9f * 0.1f, 0.0f};
            const Vec3 dir = b - near_end;
            if (core::length(dir) > 1e-4f) overlayCone(near_end, core::normalize(dir), core::length(dir), 0.12f, color);
        }
    }
    if (!show_navigation_) return;

    // --- La malla del tipo elegido (cache: solo se rehace cuando cambia) ---
    const int type = std::clamp(nav_debug_type_, 0, std::max(0, nav_.agentTypeCount() - 1));
    const navigation::NavDebugMesh& mesh = nav_.debugMesh(type);
    // La malla vive en su propio espacio (origen flotante): se lleva al del mundo.
    const Vec3 nav_to_local = nav_.navToLocal();
    const bool moved = nav_to_local.x != nav_draw_offset_.x || nav_to_local.y != nav_draw_offset_.y ||
                       nav_to_local.z != nav_draw_offset_.z;
    if (mesh.version != nav_draw_version_ || moved || type != nav_draw_type_) {
        nav_draw_version_ = mesh.version;
        nav_draw_offset_ = nav_to_local;
        nav_draw_type_ = type;
        nav_draw_triangles_.clear();
        nav_draw_edges_.clear();
        nav_draw_links_.clear();
        nav_draw_triangles_.reserve(mesh.triangles.size());
        for (std::size_t i = 0; i < mesh.triangles.size(); ++i) {
            const std::size_t triangle = i / 3;
            const int area = triangle < mesh.triangle_area.size() ? mesh.triangle_area[triangle] : 0;
            nav_draw_triangles_.push_back({mesh.triangles[i] + nav_to_local, areaFill(area)});
        }
        nav_draw_edges_.reserve(mesh.edges.size());
        for (const Vec3& p : mesh.edges) nav_draw_edges_.push_back({p + nav_to_local, kNavEdge});
        nav_draw_links_.reserve(mesh.links.size());
        for (const Vec3& p : mesh.links) nav_draw_links_.push_back({p + nav_to_local, kMeshLinkColor});
    }
    overlay_.triangles.insert(overlay_.triangles.end(), nav_draw_triangles_.begin(), nav_draw_triangles_.end());
    overlay_.lines.insert(overlay_.lines.end(), nav_draw_edges_.begin(), nav_draw_edges_.end());
    overlay_.lines.insert(overlay_.lines.end(), nav_draw_links_.begin(), nav_draw_links_.end());

    // --- Agentes: su radio y, en Play, el camino que siguen ---
    for (const entt::entity h : world_.registry().view<navigation::NavAgent>()) {
        const ecs::Entity e = world_.wrap(h);
        if (!e.activeInHierarchy()) continue;
        const navigation::NavAgent& a = e.get<navigation::NavAgent>();
        const Vec3 feet = e.worldPosition() - Vec3{0.0f, a.base_offset, 0.0f} + Vec3{0.0f, 0.05f, 0.0f};
        overlayCircle(feet, Vec3{1.0f, 0.0f, 0.0f}, Vec3{0.0f, 0.0f, 1.0f}, std::max(a.radius, 0.05f), kAgentColor,
                      false, 24);
        if (!playing()) continue;
        const std::vector<Vec3> path = nav_.agentPath(e);
        for (std::size_t i = 1; i < path.size(); ++i) {
            overlayLine(path[i - 1] + Vec3{0.0f, 0.1f, 0.0f}, path[i] + Vec3{0.0f, 0.1f, 0.0f}, kPathColor);
        }
        if (!path.empty()) overlayScreenDisc(path.back() + Vec3{0.0f, 0.1f, 0.0f}, 0.12f, kPathColor);
    }
}

// -----------------------------------------------------------------------------
// Crear
// -----------------------------------------------------------------------------

// Caja de toda la geometria estatica de la escena (lo que puede tener malla).
bool EditorApp::navigationSceneBounds(Vec3& lo, Vec3& hi) const {
    lo = Vec3{1e9f, 1e9f, 1e9f};
    hi = Vec3{-1e9f, -1e9f, -1e9f};
    bool any = false;
    const auto grow = [&](const ecs::Entity& e, const Vec3& half, const Vec3& center) {
        const Mat4& w = e.worldMatrix();
        for (int i = 0; i < 8; ++i) {
            const core::Vec4 p = w * core::Vec4{center.x + ((i & 1) ? half.x : -half.x),
                                                center.y + ((i & 2) ? half.y : -half.y),
                                                center.z + ((i & 4) ? half.z : -half.z), 1.0f};
            lo = Vec3{std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
            hi = Vec3{std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
        }
        any = true;
    };
    const entt::registry& registry = world_.registry();
    for (const entt::entity h : registry.view<physics::BoxCollider>()) {
        const ecs::Entity e = world_.wrap(h);
        if (!e.activeInHierarchy() || e.has<navigation::NavAgent>()) continue;
        const auto& c = e.get<physics::BoxCollider>();
        if (c.material.is_trigger) continue;
        grow(e, c.size * 0.5f, c.center);
    }
    for (const entt::entity h : registry.view<physics::MeshCollider>()) {
        const ecs::Entity e = world_.wrap(h);
        if (!e.activeInHierarchy() || e.has<navigation::NavAgent>() || !sync_) continue;
        // La misma malla que usa la navegacion (tambien la de un MeshCollider oculto).
        if (const asset::ModelData* data = sync_->collisionModelData(e, scene_)) {
            Vec3 mlo{1e9f, 1e9f, 1e9f};
            Vec3 mhi{-1e9f, -1e9f, -1e9f};
            for (const auto& v : data->vertices) {
                mlo = Vec3{std::min(mlo.x, v.position.x), std::min(mlo.y, v.position.y), std::min(mlo.z, v.position.z)};
                mhi = Vec3{std::max(mhi.x, v.position.x), std::max(mhi.y, v.position.y), std::max(mhi.z, v.position.z)};
            }
            if (!data->vertices.empty()) grow(e, (mhi - mlo) * 0.5f, (mhi + mlo) * 0.5f);
        }
    }
    for (const entt::entity h : registry.view<terrain::Terrain>()) {
        const ecs::Entity e = world_.wrap(h);
        if (!e.activeInHierarchy()) continue;
        const auto& t = e.get<terrain::Terrain>();
        grow(e, Vec3{t.size, t.height, t.size} * 0.5f, Vec3{t.size, t.height, t.size} * 0.5f);
    }
    return any && lo.x <= hi.x;
}

void EditorApp::fitNavBoundsToScene(ecs::Entity volume) {
    navigation::NavMeshBounds* bounds = volume.tryGet<navigation::NavMeshBounds>();
    if (bounds == nullptr) return;
    Vec3 lo{};
    Vec3 hi{};
    if (!navigationSceneBounds(lo, hi)) return;
    // Un poco de margen arriba (para la altura del agente) y abajo.
    lo = lo - Vec3{0.5f, 1.0f, 0.5f};
    hi = hi + Vec3{0.5f, nav_settings_.agent_height + 1.0f, 0.5f};
    volume.setLocalScale(Vec3{1.0f, 1.0f, 1.0f});
    volume.setLocalEulerDegrees(Vec3{});
    volume.setWorldPosition((lo + hi) * 0.5f);
    bounds->size = hi - lo;
}

ecs::Entity EditorApp::createNavigationEntity(int kind) {
    ecs::Entity entity;
    if (kind == 0) {
        entity = world_.create("NavMeshBoundsVolume");
        entity.add<navigation::NavMeshBounds>();
        Vec3 lo{};
        Vec3 hi{};
        if (navigationSceneBounds(lo, hi)) {
            fitNavBoundsToScene(entity);
        } else {
            const Vec3 forward = scene_.camera().forward();
            Vec3 flat{forward.x, 0.0f, forward.z};
            flat = core::length(flat) > 1e-3f ? core::normalize(flat) : Vec3{0.0f, 0.0f, -1.0f};
            const Vec3 at = scene_.camera().position() + flat * 20.0f;
            entity.setWorldPosition(Vec3{at.x, 2.0f, at.z});
        }
    } else {
        const bool link = kind == 2;
        entity = world_.create(link ? "NavMeshLink" : "NavModifier");
        if (link) {
            entity.add<navigation::NavMeshLink>();
        } else {
            entity.add<navigation::NavModifier>();
        }
        const Vec3 forward = scene_.camera().forward();
        Vec3 flat{forward.x, 0.0f, forward.z};
        flat = core::length(flat) > 1e-3f ? core::normalize(flat) : Vec3{0.0f, 0.0f, -1.0f};
        const Vec3 at = scene_.camera().position() + flat * 8.0f;
        float ground = 0.0f;
        groundHeightAt(at.x, at.z, ground);
        // El enlace en el suelo (sus extremos se enganchan a la malla); el modificador lo envuelve.
        entity.setWorldPosition(Vec3{at.x, ground + (link ? 0.0f : 2.0f), at.z});
    }
    show_navigation_ = true;
    selectOnly(entity.uuid());
    revealInHierarchy(entity.uuid());
    commit();
    return entity;
}

void EditorApp::drawNavigationCreateMenu() {
    if (ImGui::BeginMenu("Navegación")) {
        if (ImGui::MenuItem("Volumen de NavMesh")) createNavigationEntity(0);
        ImGui::SetItemTooltip("Dentro se genera la malla de navegación (se ajusta a la escena)");
        if (ImGui::MenuItem("Modificador de navegación")) createNavigationEntity(1);
        ImGui::SetItemTooltip("Caja que bloquea o encarece la navegación de su interior (o la marca con un área)");
        if (ImGui::MenuItem("Enlace de navegación")) createNavigationEntity(2);
        ImGui::SetItemTooltip("Une dos puntos de la malla que no se tocan: un salto, una escalera, una puerta...");
        ImGui::EndMenu();
    }
}

// -----------------------------------------------------------------------------
// Inspector y ventana
// -----------------------------------------------------------------------------

void EditorApp::drawNavigationStats() {
    const navigation::NavStats stats = nav_.stats();
    if (stats.pending_tiles > 0) {
        ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.3f, 1.0f), "Generando... %d baldosas pendientes", stats.pending_tiles);
    } else if (stats.tiles == 0) {
        ImGui::TextDisabled("Sin malla: hace falta un volumen de NavMesh con colliders dentro");
    } else {
        ImGui::TextDisabled("%d baldosas · %d polígonos · %.0f KB · %.1f ms/baldosa", stats.tiles, stats.polygons,
                            static_cast<double>(stats.memory_bytes) / 1024.0, static_cast<double>(stats.last_tile_ms));
    }
    if (stats.baked_tiles > 0 || stats.links > 0) {
        ImGui::TextDisabled("%d horneadas · %d enlaces enganchados", stats.baked_tiles, stats.links);
    }
    if (stats.agents > 0) ImGui::TextDisabled("%d agentes", stats.agents);
}

void EditorApp::drawNavMeshBoundsInspector(ecs::Entity entity) {
    ImGui::Spacing();
    drawNavigationStats();
    const float w = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
    if (ImGui::Button("Ajustar a la escena", ImVec2(w, 0.0f))) {
        fitNavBoundsToScene(entity);
        commit();
    }
    ImGui::SetItemTooltip("Cubre toda la geometría con colisión de la escena");
    ImGui::SameLine();
    if (ImGui::Button("Reconstruir", ImVec2(w, 0.0f))) nav_.rebuildAll();
    ImGui::BeginDisabled(playing() || scene_path_.empty());
    if (ImGui::Button("Hornear", ImVec2(w, 0.0f))) bakeNavigation(&nav_bake_message_);
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("Guarda la malla junto a la escena (.crnav): al abrirla, en Play y en el juego se carga sin "
                          "generar (lo que cambie después se vuelve a generar)");
    ImGui::SameLine();
    if (ImGui::Checkbox("Mostrar navegación (P)", &show_navigation_)) {}
    ImGui::SameLine();
    if (ImGui::SmallButton("Ajustes...")) show_navigation_window_ = true;
    if (!nav_bake_message_.empty()) ImGui::TextDisabled("%s", nav_bake_message_.c_str());
}

// Bajo los campos de NavAgent, NavModifier y NavMeshLink: elegir el tipo de
// agente o el area de la lista del proyecto (los campos guardan el nombre).
void EditorApp::drawNavigationComponentInspector(const std::string& type, ecs::Entity entity) {
    const std::vector<std::string> areas = areaNames(nav_settings_);
    bool changed = false;
    if (type == "NavAgent") {
        navigation::NavAgent* agent = entity.tryGet<navigation::NavAgent>();
        if (agent == nullptr) return;
        if (nav_settings_.agentTypeCount() > 1) {
            std::vector<std::string> types;
            for (int i = 0; i < nav_settings_.agentTypeCount(); ++i) types.push_back(nav_settings_.agentType(i).name);
            changed |= comboText("Elegir tipo", agent->agent_type, types, nav_settings_.agent_name.c_str());
            if (!agent->agent_type.empty() && nav_settings_.findAgentType(agent->agent_type) < 0) {
                ImGui::TextColored(ImVec4(1.0f, 0.7f, 0.3f, 1.0f), "El tipo '%s' no existe: usa el principal",
                                   agent->agent_type.c_str());
            }
        }
        for (const navigation::NavAreaOverride& o : agent->areas) {
            if (nav_settings_.findArea(o.area) < 0) {
                ImGui::TextColored(ImVec4(1.0f, 0.7f, 0.3f, 1.0f), "El área '%s' no existe (no cambia nada)",
                                   o.area.c_str());
            }
        }
        if (!agent->areas.empty() || areas.size() > 2) {
            std::string list;
            for (const std::string& name : areas) list += (list.empty() ? "" : ", ") + name;
            ImGui::TextDisabled("Áreas: %s", list.c_str());
        }
    } else if (type == "NavModifier") {
        navigation::NavModifier* m = entity.tryGet<navigation::NavModifier>();
        if (m == nullptr || m->area != navigation::NavArea::Custom) return;
        changed |= comboText("Elegir área", m->area_name, areas, "Suelo");
        if (nav_settings_.findArea(m->area_name) < 0) {
            ImGui::TextColored(ImVec4(1.0f, 0.7f, 0.3f, 1.0f), "El área '%s' no existe: el modificador no hace nada",
                               m->area_name.c_str());
        }
    } else if (type == "NavMeshLink") {
        navigation::NavMeshLink* l = entity.tryGet<navigation::NavMeshLink>();
        if (l == nullptr) return;
        changed |= comboText("Elegir área", l->area, areas, "Suelo");
        if (nav_settings_.findArea(l->area) < 0) {
            ImGui::TextColored(ImVec4(1.0f, 0.7f, 0.3f, 1.0f), "El área '%s' no existe: se usa Suelo", l->area.c_str());
        }
    }
    if (changed) commit();
}

void EditorApp::drawNavigationTypesAndAreas() {
    navigation::NavigationSettings& s = nav_settings_;
    bool apply = false;  // se aplica al soltar o al pulsar (cambiar tipos o areas rehace la malla)
    const auto done = [&]() { apply |= ImGui::IsItemDeactivatedAfterEdit(); };

    ImGui::SeparatorText("Tipos de agente");
    ImGui::TextDisabled("Una malla por tipo; el principal usa los valores de Agente");
    ImGui::InputText("Principal", &s.agent_name);
    done();
    int remove_type = -1;
    for (std::size_t i = 0; i < s.agent_types.size(); ++i) {
        navigation::NavAgentType& t = s.agent_types[i];
        ImGui::PushID(static_cast<int>(i));
        const std::string title = (t.name.empty() ? std::string("(sin nombre)") : t.name) + "###tipo";
        if (ImGui::TreeNodeEx(title.c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::InputText("Nombre", &t.name);
            done();
            // Al leer Navigation.json se saltan los tipos sin nombre o repetidos (los agentes eligen por nombre).
            if (s.findAgentType(t.name) != static_cast<int>(i) + 1) {
                ImGui::TextColored(ImVec4(1.0f, 0.7f, 0.3f, 1.0f),
                                   "Nombre vacío o repetido: al reabrir el proyecto (y en el juego) no se carga");
            }
            ImGui::DragFloat("Radio", &t.radius, 0.01f, 0.05f, 10.0f, "%.2f m");
            done();
            ImGui::DragFloat("Altura", &t.height, 0.01f, 0.2f, 20.0f, "%.2f m");
            done();
            ImGui::DragFloat("Escalón máximo", &t.max_step_height, 0.01f, 0.0f, 5.0f, "%.2f m");
            done();
            ImGui::DragFloat("Pendiente máxima", &t.max_slope, 0.5f, 0.0f, 89.0f, "%.0f°");
            done();
            if (ImGui::SmallButton("Quitar tipo")) remove_type = static_cast<int>(i);
            ImGui::TreePop();
        }
        ImGui::PopID();
    }
    if (remove_type >= 0) {
        s.agent_types.erase(s.agent_types.begin() + remove_type);
        apply = true;
    }
    if (s.agent_types.size() < 15 && ImGui::Button("Añadir tipo de agente")) {
        navigation::NavAgentType t;
        t.name = "Tipo " + std::to_string(s.agent_types.size() + 2);
        t.radius = s.agent_radius;
        t.height = s.agent_height;
        t.max_step_height = s.max_step_height;
        t.max_slope = s.max_slope;
        s.agent_types.push_back(t);
        apply = true;
    }

    ImGui::SeparatorText("Áreas");
    ImGui::TextDisabled("Suelo (coste 1) y Evitar (Coste de Evitar) siempre existen");
    int remove_area = -1;
    for (std::size_t i = 0; i < s.areas.size(); ++i) {
        navigation::NavAreaType& a = s.areas[i];
        ImGui::PushID(1000 + static_cast<int>(i));
        ImGui::ColorButton("##color", toImVec4(areaFill(static_cast<int>(i) + navigation::kNavFirstProjectArea)),
                           ImGuiColorEditFlags_NoTooltip, ImVec2(ImGui::GetFrameHeight(), ImGui::GetFrameHeight()));
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.45f);
        ImGui::InputText("##nombre", &a.name);
        done();
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() - ImGui::GetStyle().ItemSpacing.x);
        ImGui::DragFloat("##coste", &a.cost, 0.05f, 0.0f, 1000.0f, "coste %.2f");
        done();
        ImGui::SameLine();
        if (ImGui::Button("x", ImVec2(ImGui::GetFrameHeight(), 0.0f))) remove_area = static_cast<int>(i);
        ImGui::PopID();
    }
    if (remove_area >= 0) {
        s.areas.erase(s.areas.begin() + remove_area);
        apply = true;
    }
    if (s.areas.size() < static_cast<std::size_t>(navigation::kNavAreaCount - navigation::kNavFirstProjectArea) &&
        ImGui::Button("Añadir área")) {
        s.areas.push_back(navigation::NavAreaType{"Area " + std::to_string(s.areas.size() + 1), 2.0f});
        apply = true;
    }
    ImGui::TextDisabled("Coste por metro (1 = como el suelo). Los modificadores marcan un área (Área del proyecto) "
                        "y cada agente puede tener su propio coste o no pisarla (Agente de navegación > Áreas).");
    if (apply) {
        nav_.setSettings(nav_settings_);
        saveNavigationSettings();
    }
}

void EditorApp::drawNavigationWindow() {
    if (!ImGui::Begin("Navegación", &show_navigation_window_)) {
        ImGui::End();
        return;
    }
    if (!has_project_) {
        ImGui::TextDisabled("Abre un proyecto");
        ImGui::End();
        return;
    }
    drawNavigationStats();
    ImGui::Checkbox("Mostrar en la escena (P)", &show_navigation_);
    ImGui::SameLine();
    if (ImGui::Button("Reconstruir todo")) nav_.rebuildAll();
    if (nav_.agentTypeCount() > 1) {
        // Que malla se ve en la escena (una por tipo de agente).
        nav_debug_type_ = std::clamp(nav_debug_type_, 0, nav_.agentTypeCount() - 1);
        const std::string current = nav_settings_.agentType(nav_debug_type_).name;
        if (ImGui::BeginCombo("Ver malla de", current.c_str())) {
            for (int i = 0; i < nav_.agentTypeCount(); ++i) {
                const std::string name = nav_settings_.agentType(i).name;
                if (ImGui::Selectable(name.c_str(), i == nav_debug_type_)) nav_debug_type_ = i;
            }
            ImGui::EndCombo();
        }
        const navigation::NavStats st = nav_.stats(nav_debug_type_);
        ImGui::TextDisabled("%s: %d baldosas · %d polígonos · %d agentes", current.c_str(), st.tiles, st.polygons,
                            st.agents);
    }

    // --- Malla horneada ---
    ImGui::SeparatorText("Malla horneada");
    const navigation::NavBakeStatus bake = nav_.bakeStatus();
    if (bake.loaded) {
        ImGui::TextDisabled("%d baldosas en %s: %d cargadas, %d generadas (cambiaron)", bake.file_tiles,
                            dialogs::utf8(dialogs::fromUtf8(bake.file).filename()).c_str(), bake.reused,
                            bake.rebuilt);
    } else {
        ImGui::TextDisabled("Sin hornear: la malla se genera al abrir la escena");
    }
    ImGui::BeginDisabled(playing() || scene_path_.empty());
    if (ImGui::Button("Hornear")) bakeNavigation(&nav_bake_message_);
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("Guarda la malla de todos los tipos de agente en <escena>.crnav. Al abrir la escena, en Play, "
                          "en el juego y en el servidor se cargan las baldosas que no cambiaron; las demás se generan");
    if (bake.loaded) {
        ImGui::SameLine();
        if (ImGui::Button("Borrar horneado")) {
            std::error_code ec;
            std::filesystem::remove(navigation::navMeshFile(scene_path_), ec);
            nav_.forgetBaked();
            nav_bake_message_ = "Horneado borrado: la malla se genera al abrir la escena";
        }
    }
    if (!nav_bake_message_.empty()) ImGui::TextWrapped("%s", nav_bake_message_.c_str());

    bool changed = false;   // se aplica al soltar (no en cada paso del arrastre)
    bool finished = false;
    const auto track = [&](bool edit) {
        changed |= edit;
        finished |= ImGui::IsItemDeactivatedAfterEdit();
    };
    navigation::NavigationSettings& s = nav_settings_;
    ImGui::SeparatorText("Agente");
    track(ImGui::DragFloat("Radio", &s.agent_radius, 0.01f, 0.0f, 5.0f, "%.2f m"));
    ImGui::SetItemTooltip("Distancia mínima a las paredes");
    track(ImGui::DragFloat("Altura", &s.agent_height, 0.01f, 0.2f, 10.0f, "%.2f m"));
    track(ImGui::DragFloat("Escalón máximo", &s.max_step_height, 0.01f, 0.0f, 3.0f, "%.2f m"));
    track(ImGui::DragFloat("Pendiente máxima", &s.max_slope, 0.5f, 0.0f, 89.0f, "%.0f°"));

    ImGui::SeparatorText("Malla");
    track(ImGui::DragFloat("Tamaño de celda", &s.cell_size, 0.005f, 0.05f, 2.0f, "%.3f m"));
    ImGui::SetItemTooltip("Menos = más detalle (y más lento de generar)");
    track(ImGui::DragFloat("Altura de celda", &s.cell_height, 0.005f, 0.02f, 1.0f, "%.3f m"));
    track(ImGui::SliderInt("Celdas por baldosa", &s.tile_size, 16, 256));
    ImGui::SetItemTooltip("Baldosa de %.1f m: al mover algo se rehacen las baldosas que toca",
                          static_cast<double>(s.tileWorldSize()));
    track(ImGui::DragFloat("Área mínima", &s.min_region_area, 0.1f, 0.0f, 100.0f, "%.1f m²"));
    ImGui::SetItemTooltip("Las islas más pequeñas se quitan");
    track(ImGui::DragFloat("Detalle de altura", &s.detail_sample_distance, 0.1f, 0.0f, 32.0f, "%.1f"));
    ImGui::SetItemTooltip("Cada cuántas celdas se muestrea el relieve (0 = sin detalle)");
    track(ImGui::DragFloat("Error de altura", &s.detail_max_error, 0.05f, 0.1f, 16.0f, "%.2f"));

    ImGui::SeparatorText("Ejecución");
    track(ImGui::DragFloat("Coste de Evitar", &s.avoid_cost, 0.1f, 1.0f, 1000.0f, "%.1f"));
    ImGui::SetItemTooltip("Cuánto más caras son las zonas de Evitar que el suelo normal");
    track(ImGui::SliderInt("Agentes máximos", &s.max_agents, 1, 1024));
    const bool generation = ImGui::Checkbox("Generación en tiempo real (en Play y en el juego)", &s.runtime_generation);
    changed |= generation;
    finished |= generation;
    ImGui::SetItemTooltip("Si está desactivada, en el juego la malla se genera al cargar y ya no cambia");
    track(ImGui::SliderInt("Hilos (0 = auto)", &s.build_threads, 0, 16));

    if (changed && finished) {
        nav_.setSettings(nav_settings_);
        saveNavigationSettings();
    }
    if (ImGui::Button("Valores por defecto")) {
        // Los tipos de agente y las areas son del proyecto: se quedan.
        navigation::NavigationSettings defaults;
        defaults.agent_name = nav_settings_.agent_name;
        defaults.agent_types = nav_settings_.agent_types;
        defaults.areas = nav_settings_.areas;
        nav_settings_ = defaults;
        nav_.setSettings(nav_settings_);
        saveNavigationSettings();
    }

    drawNavigationTypesAndAreas();

    ImGui::SeparatorText("Ayuda");
    ImGui::TextWrapped(
        "La malla sale de la geometría de colisión (como en Unreal): colliders de caja, esfera, cápsula, malla y "
        "plano, y terrenos con colisión. No cuentan los triggers, los Rigidbody dinámicos ni los agentes. "
        "Crea un volumen con Crear > Navegación y añade el componente Agente de navegación a lo que tenga que "
        "moverse (desde un script: entity().moveTo(destino)). Los enlaces de navegación unen zonas separadas "
        "(saltos, escaleras): los agentes los cruzan en línea recta y avisan con OnNavLinkStart / OnNavLinkEnd.");
    ImGui::End();
}

// -----------------------------------------------------------------------------
// MCP: bake_navmesh, navmesh_state y set_navigation_settings
// -----------------------------------------------------------------------------

std::string EditorApp::navigationMcpTool(const std::string& name, const std::string& args_json, std::string& error) {
    using nlohmann::json;
    const json args = json::parse(args_json, nullptr, false);
    const auto state = [&]() {
        json types = json::array();
        for (int i = 0; i < nav_.agentTypeCount(); ++i) {
            const navigation::NavAgentType t = nav_settings_.agentType(i);
            const navigation::NavStats st = nav_.stats(i);
            types.push_back({{"name", t.name},
                             {"radius", t.radius},
                             {"height", t.height},
                             {"max_step_height", t.max_step_height},
                             {"max_slope", t.max_slope},
                             {"tiles", st.tiles},
                             {"polygons", st.polygons},
                             {"baked_tiles", st.baked_tiles},
                             {"links", st.links},
                             {"agents", st.agents}});
        }
        json areas = json::array();
        for (int i = 0; i < navigation::kNavAreaCount; ++i) {
            const std::string area = nav_settings_.areaName(i);
            if (!area.empty()) areas.push_back({{"index", i}, {"name", area}, {"cost", nav_.areaCost(i)}});
        }
        const navigation::NavBakeStatus bake = nav_.bakeStatus();
        std::error_code ec;
        const std::filesystem::path file = scene_path_.empty() ? std::filesystem::path() : navigation::navMeshFile(scene_path_);
        return json{{"scene", dialogs::utf8(scene_path_)},
                    {"file", dialogs::utf8(file)},
                    {"file_exists", !file.empty() && std::filesystem::exists(file, ec)},
                    {"bake", {{"loaded", bake.loaded}, {"file_tiles", bake.file_tiles}, {"reused", bake.reused},
                              {"rebuilt", bake.rebuilt}}},
                    {"building", nav_.building()},
                    {"pending_tiles", nav_.stats().pending_tiles},
                    {"agent_types", types},
                    {"areas", areas}};
    };
    if (name == "bake_navmesh") {
        std::string message;
        if (!bakeNavigation(&message)) {
            error = message;
            return {};
        }
        nav_bake_message_ = message;
        json out = state();
        out["message"] = message;
        return out.dump();
    }
    if (name == "navmesh_state") return state().dump();
    if (name == "set_navigation_settings") {
        if (!args.is_object()) {
            error = "faltan los argumentos";
            return {};
        }
        navigation::NavigationSettings s = nav_settings_;
        if (args.contains("agent_name") && args["agent_name"].is_string()) s.agent_name = args["agent_name"].get<std::string>();
        if (args.contains("agent_types") && args["agent_types"].is_array()) {
            s.agent_types.clear();
            for (const json& t : args["agent_types"]) {
                if (!t.is_object() || !t.contains("name") || !t["name"].is_string()) continue;
                navigation::NavAgentType type;
                type.name = t["name"].get<std::string>();
                // Las mismas reglas que al leer Navigation.json (sin nombre o repetido no entra).
                if (type.name.empty() || s.findAgentType(type.name) >= 0 || s.agent_types.size() >= 15) continue;
                type.radius = std::max(t.value("radius", s.agent_radius), 0.0f);
                type.height = std::max(t.value("height", s.agent_height), s.cell_height * 3.0f);
                type.max_step_height = std::max(t.value("max_step_height", s.max_step_height), 0.0f);
                type.max_slope = std::clamp(t.value("max_slope", s.max_slope), 0.0f, 89.0f);
                s.agent_types.push_back(type);
            }
        }
        if (args.contains("areas") && args["areas"].is_array()) {
            s.areas.clear();
            for (const json& a : args["areas"]) {
                if (!a.is_object() || !a.contains("name") || !a["name"].is_string()) continue;
                const std::size_t max_areas = static_cast<std::size_t>(navigation::kNavAreaCount - navigation::kNavFirstProjectArea);
                if (s.areas.size() < max_areas) {
                    s.areas.push_back({a["name"].get<std::string>(), std::max(a.value("cost", 1.0f), 0.0f)});
                }
            }
        }
        nav_settings_ = s;
        nav_.setSettings(nav_settings_);
        saveNavigationSettings();
        return state().dump();
    }
    error = "herramienta desconocida: " + name;
    return {};
}

}  // namespace cramion::editor
