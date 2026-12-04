// Herramientas de la vista de Escena (ROADMAP 3.4): seleccion por recuadro
// (Mayus suma, Ctrl alterna), ajuste a vertice (mantener V y arrastrar desde
// un vertice de la seleccion hasta el de otro objeto), ajuste a superficie
// (Ctrl+Mayus mientras se arrastra el gizmo de mover), bajar al suelo (Fin)
// y el filtro de la Jerarquia con cache (t: l: p: y nombre).
//
// La matematica (proyectar cajas, combinar la seleccion, el vertice mas
// cercano, apoyar una caja en una superficie, rayos contra cajas y
// triangulos) esta en SceneSelectMath.h y se prueba en consola
// (CramionEditorUxTests); aqui se junta con la escena y ImGui.

#include "EditorApp.h"

#include "Dialogs.h"
#include "EditorPreferences.h"
#include "EditorShortcuts.h"
#include "EditorUxState.h"
#include "HierarchyFilter.h"
#include "SceneSelectMath.h"
#include "Theme.h"

#include <CramionCore/terrain/TerrainTools.h>
#include <CramionFX/asset/Model.h>
#include <CramionFX/core/Frustum.h>

#include <ImGuizmo.h>
#include <imgui.h>
#include <imgui_internal.h>  // MovingWindow: la Escena suelta se esta moviendo

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <iostream>
#include <optional>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace cramion::editor {

using core::Mat4;
using core::Vec3;
using core::Vec4;

namespace {

constexpr float kBoxThreshold = 4.0f;               // pixeles: menos es un clic (como el recuadro del modelado)
constexpr std::size_t kVertexSamples = 200000;      // vertices por malla al buscar el mas cercano
constexpr std::size_t kFrameTriangles = 300000;     // cada frame (ajuste a superficie): mas, su caja
constexpr std::size_t kActionTriangles = 4000000;   // una vez (bajar al suelo)

// Colores del recuadro: el del modelado; segun la direccion, verde al tocar
// (hacia la izquierda) y azul con lo que queda dentro.
constexpr ImU32 kBoxFill = IM_COL32(110, 170, 255, 40);
constexpr ImU32 kBoxBorder = IM_COL32(110, 170, 255, 200);
constexpr ImU32 kTouchFill = IM_COL32(110, 220, 140, 40);
constexpr ImU32 kTouchBorder = IM_COL32(110, 220, 140, 200);

select::PositionView positionsOf(const asset::ModelData& data) {
    return select::PositionView{reinterpret_cast<const unsigned char*>(data.vertices.data()) +
                                    offsetof(asset::SkinnedVertex, position),
                                data.vertices.size(), sizeof(asset::SkinnedVertex)};
}

std::array<Vec3, 8> boxCorners(const Vec3& mn, const Vec3& mx) {
    return {Vec3{mn.x, mn.y, mn.z}, Vec3{mx.x, mn.y, mn.z}, Vec3{mn.x, mx.y, mn.z}, Vec3{mx.x, mx.y, mn.z},
            Vec3{mn.x, mn.y, mx.z}, Vec3{mx.x, mn.y, mx.z}, Vec3{mn.x, mx.y, mx.z}, Vec3{mx.x, mx.y, mx.z}};
}

select::Viewport viewportOf(const scene::Camera& camera, float x, float y, float w, float h) {
    select::Viewport view;
    view.view_projection = camera.projection() * camera.view();
    view.x = x;
    view.y = y;
    view.width = std::max(w, 1.0f);
    view.height = std::max(h, 1.0f);
    return view;
}

// ¿La esfera del actor (en el mundo) puede quedar a menos de `radius` px de
// (x, y)? Descarta deprisa lo que esta lejos del raton. Sin esfera, o con la
// camara dentro, no descarta.
bool sphereNear(const select::Viewport& view, float focal_px, const Vec3& center, float sphere_radius, float x, float y,
                float radius) {
    if (sphere_radius <= 0.0f) return true;
    const Vec4 clip = view.view_projection * Vec4{center, 1.0f};
    if (clip.w <= sphere_radius + 0.01f) return true;
    const float sx = view.x + (clip.x / clip.w * 0.5f + 0.5f) * view.width;
    const float sy = view.y + (clip.y / clip.w * 0.5f + 0.5f) * view.height;
    const float r_px = sphere_radius * focal_px / (clip.w - sphere_radius);
    return std::hypot(sx - x, sy - y) <= r_px + radius;
}

// Rayo contra una caja del mundo (sin normal): para descartar deprisa.
bool rayHitsAabb(const Vec3& o, const Vec3& d, const core::Aabb& box, float max_t) {
    const float origin[3] = {o.x, o.y, o.z};
    const float dir[3] = {d.x, d.y, d.z};
    const float lo[3] = {box.min.x, box.min.y, box.min.z};
    const float hi[3] = {box.max.x, box.max.y, box.max.z};
    float t0 = 0.0f;
    float t1 = max_t;
    for (int i = 0; i < 3; ++i) {
        if (std::abs(dir[i]) < 1e-12f) {
            if (origin[i] < lo[i] || origin[i] > hi[i]) return false;
            continue;
        }
        float a = (lo[i] - origin[i]) / dir[i];
        float b = (hi[i] - origin[i]) / dir[i];
        if (a > b) std::swap(a, b);
        t0 = std::max(t0, a);
        t1 = std::min(t1, b);
        if (t0 > t1) return false;
    }
    return true;
}

// (x, z) sobre la planta de un terreno (la de terrain::raycast).
bool overTerrain(const terrain::Terrain& comp, const Vec3& base, float x, float z) {
    return x >= base.x && x <= base.x + comp.size && z >= base.z && z <= base.z + comp.size;
}

// Sin nada debajo: el plano y = 0 (la rejilla), como al soltar un asset.
bool groundPlaneHit(const Vec3& origin, const Vec3& direction, float max_distance, Vec3& point, Vec3& normal) {
    if (direction.y > -1e-6f || origin.y <= 0.0f) return false;
    const float t = -origin.y / direction.y;
    if (t >= max_distance) return false;
    point = origin + direction * t;
    normal = Vec3{0.0f, 1.0f, 0.0f};
    return true;
}

struct VertexHit {
    bool found = false;
    float distance = 0.0f;  // en pixeles
    Vec3 world{};
};

// El vertice mas cercano a (x, y) en la pantalla a menos de `radius` px: de
// los actores de `only` (si no es nullptr) o de todos menos los de `skip`.
// Lo que no tiene malla en memoria aporta las esquinas de su caja.
VertexHit nearestActorVertex(const select::Viewport& view, float focal_px, const ecs::World& world,
                             const ecs::RenderSync& sync, const scene::Scene& scene,
                             const std::vector<std::uint32_t>* only, const std::unordered_set<std::uint32_t>* skip,
                             float x, float y, float radius) {
    VertexHit best;
    best.distance = radius;
    const std::vector<scene::Actor>& actors = scene.actors();
    const auto visit = [&](std::uint32_t i) {
        if (i >= actors.size() || (skip != nullptr && skip->contains(i))) return;
        const scene::Actor& actor = actors[i];
        if (actor.shadows_only) return;
        if (!sphereNear(view, focal_px, actor.bounds_center, actor.bounds_radius, x, y, best.distance)) return;
        const ecs::Entity owner = sync.entityForActor(world, i);
        if (!owner.valid() || !owner.activeInHierarchy()) return;
        const Mat4 model = owner.worldMatrix();
        select::VertexPick pick;
        if (const asset::ModelData* data = sync.collisionModelData(owner, scene); data != nullptr && !data->vertices.empty()) {
            pick = select::nearestVertex(view, model, positionsOf(*data), x, y, best.distance, kVertexSamples);
        } else {
            Vec3 mn{};
            Vec3 mx{};
            if (!sync.actorLocalBounds(i, mn, mx)) return;
            const std::array<Vec3, 8> corners = boxCorners(mn, mx);
            const select::PositionView positions{reinterpret_cast<const unsigned char*>(corners.data()), corners.size(),
                                                 sizeof(Vec3)};
            pick = select::nearestVertex(view, model, positions, x, y, best.distance);
        }
        if (pick.index >= 0 && pick.distance < best.distance) {
            best.found = true;
            best.distance = pick.distance;
            best.world = pick.world;
        }
    };
    if (only != nullptr) {
        for (const std::uint32_t i : *only) visit(i);
    } else {
        for (std::uint32_t i = 0; i < actors.size(); ++i) visit(i);
    }
    return best;
}

// Las entidades con icono en la Escena (como iconEntities de
// EditorSceneView.cpp): el recuadro las elige por su posicion.
void gatherIconEntities(const ecs::World& world, std::vector<entt::entity>& out) {
    out.clear();
    const entt::registry& registry = world.registry();
    const auto gather = [&](auto view) {
        for (const entt::entity e : view) out.push_back(e);
    };
    gather(registry.view<ecs::Light>());
    gather(registry.view<ecs::Camera>());
    gather(registry.view<ecs::Decal>());
    gather(registry.view<physics::ParticleSystem>());
    gather(registry.view<water::WaterBody>());
    gather(registry.view<cinema::VirtualCamera>());
    gather(registry.view<cinema::DollyTrack>());
    gather(registry.view<cinema::CinematicSequence>());
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    std::erase_if(out, [&](entt::entity e) { return !world.wrap(e).activeInHierarchy(); });
}

// La Escena no se dibujo algun frame desde la ultima vez (pestana oculta u
// otra area delante a mitad de un arrastre): el recuadro y el ajuste a vertice
// que iban a medias se cierran sin elegir nada (al volver no se elige con un
// recuadro viejo). El ajuste que ya movio algo pide su paso de deshacer.
void closeStaleTools(EditorUxState& u) {
    const int frame = ImGui::GetFrameCount();
    if (u.tools_frame >= 0 && u.tools_frame < frame - 1) {
        if (u.vertex_dragging && u.vertex_moved) u.stale_commit = true;
        u.box_pending = u.box_active = false;
        u.vertex_dragging = u.vertex_moved = u.vertex_target_found = u.vertex_has_source = false;
        u.swallow_click = false;
    }
    u.tools_frame = frame;
}

}  // namespace

EditorUxState& EditorApp::ux() {
    if (!ux_) ux_ = std::make_shared<EditorUxState>();
    return *ux_;
}

// -----------------------------------------------------------------------------
// Ajuste a vertice y seleccion por recuadro
// -----------------------------------------------------------------------------

bool EditorApp::vertexSnapEngaged() {
    EditorUxState& u = ux();
    closeStaleTools(u);
    if (u.vertex_dragging) return true;
    const ImGuiIO& io = ImGui::GetIO();
    if (!scene_view_visible_ || !view_hovered_ || flying_ || io.WantTextInput) return false;
    // A mitad de un arrastre del gizmo o de la bola de girar, no.
    if (gizmo_was_using_ || free_rotate_drag_ || light_handle_drag_ != 0 || collider_handle_drag_ != 0) return false;
    if (selection_.empty() || !sync_ || modelingElementMode()) return false;
    return shortcuts::held(shortcuts::Action::VertexSnap);
}

bool EditorApp::handleSceneSelectTools(bool blocked) {
    EditorUxState& u = ux();
    closeStaleTools(u);
    if (u.stale_commit) {
        u.stale_commit = false;
        commit();  // el ajuste a vertice cortado: su paso de deshacer
    }
    const ImGuiIO& io = ImGui::GetIO();
    const prefs::Preferences& p = prefs::current();
    const select::Viewport view = viewportOf(scene_.camera(), view_x_, view_y_, view_w_, view_h_);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    bool consumed = false;

    // --- Ajuste a vertice (mantener V) ---
    if (vertexSnapEngaged()) {
        consumed = true;  // con V, el clic es de la herramienta
        const std::vector<ecs::Entity> targets = topLevelSelection();
        std::vector<std::uint32_t> own;
        for (const ecs::Entity& e : targets) {
            const std::vector<std::uint32_t> actors = sync_->actorIndicesInSubtree(e);
            own.insert(own.end(), actors.begin(), actors.end());
        }
        const float focal = std::abs(scene_.camera().projection().m[1][1]) * view.height * 0.5f;
        if (!u.vertex_dragging) {
            // El vertice de la seleccion mas cercano al raton (sin limite); sin
            // mallas, el punto de pivote del objeto activo.
            const VertexHit source = nearestActorVertex(view, focal, world_, *sync_, scene_, &own, nullptr, io.MousePos.x,
                                                        io.MousePos.y, 1e9f);
            u.vertex_has_source = source.found;
            u.vertex_source = source.world;
            if (!source.found) {
                if (const ecs::Entity active = world_.find(active_); active.valid()) {
                    u.vertex_has_source = true;
                    u.vertex_source = active.worldPosition();
                }
            }
            // Como en Unity: el arrastre empieza con el raton sobre ese vertice.
            float vx = 0.0f;
            float vy = 0.0f;
            const bool over_source = u.vertex_has_source && worldToScreen(u.vertex_source, vx, vy) &&
                                     std::hypot(vx - io.MousePos.x, vy - io.MousePos.y) <= std::max(p.vertex_snap_radius, 12.0f);
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                u.swallow_click = true;  // con V el clic no selecciona
                if (over_source) {
                    u.vertex_dragging = true;
                    u.vertex_moved = false;
                }
            }
        }
        if (u.vertex_dragging) {
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                u.vertex_dragging = false;
                u.vertex_target_found = false;
                if (u.vertex_moved) {
                    autoKeyTransforms("position");  // con la grabacion automatica, como al soltar el gizmo
                    commit();                       // un paso de deshacer por arrastre
                }
            } else {
                // Al vertice de otro objeto bajo el raton; si no hay, en el plano
                // de la pantalla que pasa por el vertice (como el centro del gizmo).
                const std::unordered_set<std::uint32_t> skip(own.begin(), own.end());
                const VertexHit target = nearestActorVertex(view, focal, world_, *sync_, scene_, nullptr, &skip,
                                                            io.MousePos.x, io.MousePos.y, p.vertex_snap_radius);
                std::optional<Vec3> goal;
                if (target.found) {
                    goal = target.world;
                } else {
                    Vec3 origin{};
                    Vec3 direction{};
                    if (mouseRay(io.MousePos.x, io.MousePos.y, origin, direction)) {
                        const Vec3 normal = scene_.camera().forward();
                        const float denom = core::dot(direction, normal);
                        if (std::abs(denom) > 1e-6f) {
                            const float t = core::dot(u.vertex_source - origin, normal) / denom;
                            if (t > 0.0f) goal = origin + direction * t;
                        }
                    }
                }
                u.vertex_target_found = target.found;
                u.vertex_target = target.world;
                if (goal) {
                    const Vec3 delta = *goal - u.vertex_source;
                    if (core::dot(delta, delta) > 1e-12f) {
                        for (ecs::Entity e : targets) e.setWorldPosition(e.worldPosition() + delta);
                        u.vertex_source = *goal;
                        u.vertex_moved = true;
                        dirty_ = true;
                    }
                }
            }
        }
        // El vertice que se lleva (cuadrado) y, arrastrando, al que va (circulo).
        float sx = 0.0f;
        float sy = 0.0f;
        if (u.vertex_has_source && worldToScreen(u.vertex_source, sx, sy)) {
            const float s = 5.0f;
            draw->AddRectFilled(ImVec2(sx - s, sy - s), ImVec2(sx + s, sy + s), theme::withAlpha(theme::kYellow, 220));
            draw->AddRect(ImVec2(sx - s - 1.0f, sy - s - 1.0f), ImVec2(sx + s + 1.0f, sy + s + 1.0f), IM_COL32(20, 20, 20, 255));
        }
        if (u.vertex_dragging && u.vertex_target_found && worldToScreen(u.vertex_target, sx, sy)) {
            draw->AddCircle(ImVec2(sx, sy), 9.0f, theme::kOk, 0, 2.5f);
        }
    } else {
        u.vertex_has_source = false;
        u.vertex_dragging = false;
        u.vertex_target_found = false;
    }

    // --- Seleccion por recuadro ---
    const bool can_start = p.box_select && view_hovered_ && !blocked && !consumed && !flying_ && !io.KeyAlt &&
                           !ImGuizmo::IsOver() && !ImGuizmo::IsUsing() && !gizmo_was_using_ && !free_rotate_drag_;
    if (can_start && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        u.box_pending = true;
        u.box_active = false;
        u.box_start = io.MousePos;
    }
    if (u.box_pending) {
        // Con la Escena suelta (sin acoplar), arrastrar en ella mueve la ventana: sin recuadro.
        const ImGuiContext* context = ImGui::GetCurrentContext();
        const bool moving_window = context != nullptr && context->MovingWindow != nullptr;
        if (flying_ || consumed || moving_window || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            u.box_pending = u.box_active = false;
        } else {
            const ImVec2 mouse = io.MousePos;
            if (!u.box_active &&
                (std::abs(mouse.x - u.box_start.x) > kBoxThreshold || std::abs(mouse.y - u.box_start.y) > kBoxThreshold)) {
                u.box_active = true;
            }
            const select::BoxMode mode = static_cast<select::BoxMode>(std::clamp(p.box_mode, 0, 2));
            const bool dragged_left = mouse.x < u.box_start.x;
            const bool touch = mode == select::BoxMode::Touch || (mode == select::BoxMode::ByDirection && dragged_left);
            // Lo que se ve del recuadro (puede salirse de la vista).
            const select::Rect drag = select::rectFromCorners(u.box_start.x, u.box_start.y, mouse.x, mouse.y);
            const select::Rect area{std::max(drag.min_x, view_x_), std::max(drag.min_y, view_y_),
                                    std::min(drag.max_x, view_x_ + view_w_), std::min(drag.max_y, view_y_ + view_h_)};
            if (u.box_active) {
                consumed = true;
                const bool green = mode == select::BoxMode::ByDirection && touch;
                draw->AddRectFilled(ImVec2(area.min_x, area.min_y), ImVec2(area.max_x, area.max_y), green ? kTouchFill : kBoxFill);
                draw->AddRect(ImVec2(area.min_x, area.min_y), ImVec2(area.max_x, area.max_y), green ? kTouchBorder : kBoxBorder);
            }
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                // (Un recuadro de alto o ancho 0, arrastrado en recto, tambien vale: lo que cruza.)
                if (u.box_active && sync_ && area.max_x >= area.min_x && area.max_y >= area.min_y) {
                    // Por objeto (la raiz, como el primer clic, o la pieza): si
                    // alguno de sus actores toca el recuadro y la caja de todos.
                    struct Target {
                        bool touched = false;
                        bool any = false;
                        select::Rect bounds{};
                    };
                    std::unordered_map<entt::entity, Target> per_target;
                    std::vector<entt::entity> order;
                    const std::vector<scene::Actor>& actors = scene_.actors();
                    for (std::uint32_t i = 0; i < actors.size(); ++i) {
                        // "Solo sombras": la camara no lo ve (el clic tampoco lo elige).
                        if (actors[i].shadows_only) continue;
                        const ecs::Entity owner = sync_->entityForActor(world_, i);
                        if (!owner.valid() || !owner.activeInHierarchy()) continue;
                        if (const ecs::EntityInfo* info = owner.tryGet<ecs::EntityInfo>();
                            info != nullptr && (info->transient || info->editor_hidden)) {
                            continue;
                        }
                        Vec3 mn{};
                        Vec3 mx{};
                        if (!sync_->actorLocalBounds(i, mn, mx)) continue;
                        const std::optional<select::Rect> rect = select::projectBox(view, owner.worldMatrix(), mn, mx);
                        if (!rect) continue;
                        ecs::Entity target = owner;
                        if (p.box_roots) {
                            while (target.parent().valid()) target = target.parent();
                        }
                        if (isStageHelper(target.uuid())) continue;
                        const auto [it, inserted] = per_target.try_emplace(target.handle());
                        if (inserted) order.push_back(target.handle());
                        Target& t = it->second;
                        t.touched = t.touched || select::overlaps(*rect, area);
                        t.bounds = t.any ? select::Rect{std::min(t.bounds.min_x, rect->min_x), std::min(t.bounds.min_y, rect->min_y),
                                                        std::max(t.bounds.max_x, rect->max_x), std::max(t.bounds.max_y, rect->max_y)}
                                         : *rect;
                        t.any = true;
                    }
                    std::vector<Uuid> hits;
                    for (const entt::entity h : order) {
                        const Target& t = per_target[h];
                        if (touch ? t.touched : select::contains(area, t.bounds)) hits.push_back(world_.wrap(h).uuid());
                    }
                    // Luces, camaras y demas iconos: por su posicion (con los gizmos a la vista).
                    if (show_gizmos_) {
                        std::vector<entt::entity> icons;
                        gatherIconEntities(world_, icons);
                        for (const entt::entity h : icons) {
                            const ecs::Entity e = world_.wrap(h);
                            if (isStageHelper(e.uuid())) continue;
                            const std::optional<core::Vec2> s = select::project(view, e.worldPosition());
                            if (s && select::containsPoint(area, s->x, s->y)) hits.push_back(e.uuid());
                        }
                    }
                    const std::vector<Uuid> current = selection_.items();
                    const std::vector<Uuid> next =
                        select::combine(current, hits, select::combineFromModifiers(io.KeyShift, io.KeyCtrl));
                    selection_ = next;
                    // Activo: el ultimo tocado que quede elegido; si no, el de antes si sigue.
                    Uuid active{};
                    for (auto it = hits.rbegin(); it != hits.rend() && !active.valid(); ++it) {
                        if (selection_.contains(*it)) active = *it;
                    }
                    if (!active.valid()) active = selection_.contains(active_) ? active_ : (next.empty() ? Uuid{} : next.back());
                    active_ = active;
                    inspected_material_ = {};
                    inspected_render_texture_ = {};
                    if (next.empty()) renaming_ = {};
                    if (active_.valid()) revealInHierarchy(active_);
                    last_pick_x_ = last_pick_y_ = -1.0f;  // el proximo clic no baja por la jerarquia
                    consumed = true;
                }
                u.box_pending = u.box_active = false;
            }
        }
    }

    // El clic que empezo una herramienta no selecciona lo de debajo al soltar.
    if (u.swallow_click) {
        consumed = true;
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) && !ImGui::IsMouseReleased(ImGuiMouseButton_Left)) u.swallow_click = false;
    }
    return consumed;
}

// -----------------------------------------------------------------------------
// Ajuste a superficie y bajar al suelo
// -----------------------------------------------------------------------------

bool EditorApp::sceneRayHit(const Vec3& origin, const Vec3& direction, float max_distance, const std::vector<ecs::Entity>& skip,
                            bool per_frame, Vec3& point, Vec3& normal) {
    float best = max_distance;
    bool found = false;
    const auto skipped = [&](const ecs::Entity& e) {
        for (const ecs::Entity& s : skip) {
            if (s.valid() && (s == e || s.isAncestorOf(e))) return true;
        }
        return false;
    };
    if (sync_) {
        std::unordered_set<std::uint32_t> skip_actors;
        for (const ecs::Entity& e : skip) {
            for (const std::uint32_t a : sync_->actorIndicesInSubtree(e)) skip_actors.insert(a);
        }
        const std::size_t triangle_limit = per_frame ? kFrameTriangles : kActionTriangles;
        const std::vector<scene::Actor>& actors = scene_.actors();
        for (std::uint32_t i = 0; i < actors.size(); ++i) {
            if (skip_actors.contains(i) || actors[i].shadows_only) continue;
            const ecs::Entity owner = sync_->entityForActor(world_, i);
            if (!owner.valid() || !owner.activeInHierarchy()) continue;
            if (const ecs::EntityInfo* info = owner.tryGet<ecs::EntityInfo>(); info != nullptr && info->editor_hidden) continue;
            Vec3 mn{};
            Vec3 mx{};
            if (!sync_->actorLocalBounds(i, mn, mx)) continue;
            const Mat4 model = owner.worldMatrix();
            if (!rayHitsAabb(origin, direction, core::transformAabb(model, core::Aabb{mn, mx}), best)) continue;
            // Sus triangulos (el rayo puede empezar dentro de su caja: un suelo
            // bajo un tejado); las mallas enormes o sin datos, su caja.
            std::optional<select::RayHit> hit;
            const asset::ModelData* data = sync_->collisionModelData(owner, scene_);
            if (data != nullptr && !data->vertices.empty() && data->indices.size() >= 3 &&
                data->indices.size() / 3 <= triangle_limit) {
                hit = select::rayTriangles(origin, direction, model, positionsOf(*data),
                                           std::span<const std::uint32_t>(data->indices.data(), data->indices.size()));
            } else {
                hit = select::rayBox(origin, direction, model, mn, mx);
            }
            if (hit && hit->distance < best) {
                best = hit->distance;
                point = hit->point;
                normal = hit->normal;
                found = true;
            }
        }
    }
    // Los terrenos.
    for (const entt::entity h : world_.registry().view<terrain::Terrain>()) {
        const ecs::Entity e = world_.wrap(h);
        if (!e.activeInHierarchy() || skipped(e)) continue;
        const terrain::Terrain& comp = e.get<terrain::Terrain>();
        const std::shared_ptr<terrain::TerrainData> data = terrain_store_.find(comp);
        if (!data || data->resolution() < 3) continue;
        const Vec3 base = e.worldPosition();
        // Un rayo que empieza bajo su superficie (una camara o un objeto
        // enterrados, una cueva debajo) no lo toca: sigue a lo de debajo.
        if (overTerrain(comp, base, origin.x, origin.z) && origin.y < terrain::heightAt(*data, comp, base, origin.x, origin.z)) {
            continue;
        }
        Vec3 hit{};
        if (!terrain::raycast(*data, comp, base, origin, direction, best, hit)) continue;
        const float distance = core::length(hit - origin);
        if (distance < best) {
            best = distance;
            point = hit;
            normal = terrain::normalAt(*data, comp, base, hit.x, hit.z);
            found = true;
        }
    }
    return found;
}

bool EditorApp::applySurfaceSnap(const Mat4& before, Mat4& matrix) {
    EditorUxState& u = ux();
    u.surface_hit = false;
    if (gizmo_ != GizmoOperation::Translate || !ImGuizmo::IsUsing() || !shortcuts::held(shortcuts::Action::SurfaceSnap)) {
        return false;
    }
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    Vec3 origin{};
    Vec3 direction{};
    if (!mouseRay(mouse.x, mouse.y, origin, direction)) return false;
    Vec3 point{};
    Vec3 normal{};
    if (!sceneRayHit(origin, direction, 5000.0f, topLevelSelection(), true, point, normal) &&
        !groundPlaneHit(origin, direction, 5000.0f, point, normal)) {
        return false;
    }
    Vec3 low{};
    Vec3 high{};
    if (!selectionBounds(low, high)) low = high = Vec3{before.m[3][0], before.m[3][1], before.m[3][2]};
    // La caja de la seleccion apoyada en la superficie bajo el raton.
    const Vec3 delta = select::restOnSurface(low, high, point, normal);
    u.surface_hit = true;
    u.surface_point = point;
    u.surface_normal = normal;
    matrix = before;
    matrix.m[3][0] += delta.x;
    matrix.m[3][1] += delta.y;
    matrix.m[3][2] += delta.z;
    // El punto tocado y su normal.
    float sx = 0.0f;
    float sy = 0.0f;
    float nx = 0.0f;
    float ny = 0.0f;
    if (worldToScreen(point, sx, sy)) {
        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->AddCircle(ImVec2(sx, sy), 6.0f, theme::kOk, 0, 2.0f);
        const float size = std::max(core::length(high - low) * 0.25f, 0.25f);
        if (worldToScreen(point + core::normalize(normal) * size, nx, ny)) {
            draw->AddLine(ImVec2(sx, sy), ImVec2(nx, ny), theme::kOk, 2.0f);
        }
    }
    return core::dot(delta, delta) > 1e-12f;
}

bool EditorApp::dropSelectionToGround() {
    const std::vector<ecs::Entity> targets = topLevelSelection();
    if (targets.empty()) return false;
    std::size_t moved = 0;
    std::size_t missing = 0;
    const auto in_targets = [&](const ecs::Entity& t) {
        for (const ecs::Entity& s : targets) {
            if (s == t || s.isAncestorOf(t)) return true;
        }
        return false;
    };
    for (ecs::Entity e : targets) {
        // Su caja en el mundo (sus actores); sin ninguno, su posicion.
        Vec3 low{1e30f, 1e30f, 1e30f};
        Vec3 high{-1e30f, -1e30f, -1e30f};
        bool any = false;
        if (sync_) {
            for (const std::uint32_t actor : sync_->actorIndicesInSubtree(e)) {
                const ecs::Entity owner = sync_->entityForActor(world_, actor);
                Vec3 mn{};
                Vec3 mx{};
                if (!owner.valid() || !sync_->actorLocalBounds(actor, mn, mx)) continue;
                const core::Aabb box = core::transformAabb(owner.worldMatrix(), core::Aabb{mn, mx});
                low = Vec3{std::min(low.x, box.min.x), std::min(low.y, box.min.y), std::min(low.z, box.min.z)};
                high = Vec3{std::max(high.x, box.max.x), std::max(high.y, box.max.y), std::max(high.z, box.max.z)};
                any = true;
            }
        }
        if (!any) low = high = e.worldPosition();
        // Cinco rayos hacia abajo (centro y esquinas) sin contar la seleccion,
        // desde la mitad de la caja (y, el que no toca nada, desde encima): el
        // suelo mas alto es el que la sostiene.
        const std::array<Vec3, 5> middle = select::dropRayOrigins(low, high, true);
        const std::array<Vec3, 5> above = select::dropRayOrigins(low, high, false);
        std::array<std::optional<float>, 5> heights{};
        const Vec3 down{0.0f, -1.0f, 0.0f};
        for (std::size_t k = 0; k < middle.size(); ++k) {
            // Los terrenos bajo este rayo: hundido en uno (su superficie entre
            // la mitad y lo alto de la caja), sale a ella; del todo debajo (una
            // cueva, un sotano), sigue hacia abajo como si no estuviera.
            bool over_terrain = false;
            for (const entt::entity h : world_.registry().view<terrain::Terrain>()) {
                const ecs::Entity t = world_.wrap(h);
                if (!t.activeInHierarchy() || in_targets(t)) continue;
                const terrain::Terrain& comp = t.get<terrain::Terrain>();
                const std::shared_ptr<terrain::TerrainData> data = terrain_store_.find(comp);
                const Vec3 base = t.worldPosition();
                if (!data || data->resolution() < 3 || !overTerrain(comp, base, middle[k].x, middle[k].z)) continue;
                over_terrain = true;
                const float surface = terrain::heightAt(*data, comp, base, middle[k].x, middle[k].z);
                if (const std::optional<float> support = select::sunkTerrainSupport(surface, middle[k].y, high.y)) {
                    heights[k] = std::max(heights[k].value_or(*support), *support);
                }
            }
            if (heights[k]) continue;
            Vec3 point{};
            Vec3 normal{};
            // El plano y = 0 solo fuera de los terrenos (bajo uno, sin nada
            // debajo, no se mueve).
            if (sceneRayHit(middle[k], down, 100000.0f, targets, false, point, normal) ||
                sceneRayHit(above[k], down, 100000.0f, targets, false, point, normal) ||
                (!over_terrain && groundPlaneHit(above[k], down, 100000.0f, point, normal))) {
                heights[k] = point.y;
            }
        }
        const std::optional<float> offset = select::dropOffset(low.y, heights);
        if (!offset) {
            ++missing;
            continue;
        }
        if (std::abs(*offset) < 1e-5f) continue;
        e.setWorldPosition(e.worldPosition() + Vec3{0.0f, *offset, 0.0f});
        ++moved;
    }
    if (moved > 0) {
        dirty_ = true;
        autoKeyTransforms("position");  // con la grabacion automatica, como el gizmo de mover
        commit();
    }
    if (missing > 0) {
        std::cout << "[Editor] Bajar al suelo: nada debajo de " << missing << (missing == 1 ? " objeto" : " objetos") << "\n";
    }
    return moved > 0;
}

// -----------------------------------------------------------------------------
// Filtro de la Jerarquia
// -----------------------------------------------------------------------------

void EditorApp::hierarchyFilterRows() {
    EditorUxState& u = ux();
    hierarchy::Filter::Context context;
    context.layer_name = [this](int layer) -> std::string {
        if (layer < 0 || layer >= physics::kLayerCount) return {};
        return physics_settings_.layer_names[static_cast<std::size_t>(layer)];
    };
    context.prefab_name = [this](const Uuid& uuid) -> std::string {
        if (!database_) return {};
        if (const auto info = database_->find(uuid)) return dialogs::utf8(info->path.stem());
        return {};
    };
    context.hidden = [this](const ecs::Entity& e) { return isStageHelper(e.uuid()); };
    u.hierarchy_filter.update(world_, hierarchy_filter_, context);
    for (const entt::entity h : u.hierarchy_filter.results()) hierarchy_rows_.push_back(HierarchyRow{h, 0});
}

}  // namespace cramion::editor
