// Matematica de las herramientas de la vista de Escena (ver SceneSelectMath.h).

#include "SceneSelectMath.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <unordered_set>

namespace cramion::editor::select {

using core::Mat4;
using core::Vec2;
using core::Vec3;
using core::Vec4;

namespace {

// Delante de la camara: como EditorApp::worldToScreen.
constexpr float kNearW = 0.01f;

Vec2 clipToScreen(const Viewport& view, const Vec4& clip) {
    return Vec2{view.x + (clip.x / clip.w * 0.5f + 0.5f) * view.width,
                view.y + (clip.y / clip.w * 0.5f + 0.5f) * view.height};
}

Vec3 transformPoint(const Mat4& m, const Vec3& p) {
    return Vec3{m.m[0][0] * p.x + m.m[1][0] * p.y + m.m[2][0] * p.z + m.m[3][0],
                m.m[0][1] * p.x + m.m[1][1] * p.y + m.m[2][1] * p.z + m.m[3][1],
                m.m[0][2] * p.x + m.m[1][2] * p.y + m.m[2][2] * p.z + m.m[3][2]};
}

Vec3 transformVector(const Mat4& m, const Vec3& v) {
    return Vec3{m.m[0][0] * v.x + m.m[1][0] * v.y + m.m[2][0] * v.z,
                m.m[0][1] * v.x + m.m[1][1] * v.y + m.m[2][1] * v.z,
                m.m[0][2] * v.x + m.m[1][2] * v.y + m.m[2][2] * v.z};
}

}  // namespace

// -----------------------------------------------------------------------------
// Rectangulos
// -----------------------------------------------------------------------------

Rect rectFromCorners(float ax, float ay, float bx, float by) {
    return Rect{std::min(ax, bx), std::min(ay, by), std::max(ax, bx), std::max(ay, by)};
}

bool overlaps(const Rect& a, const Rect& b) {
    return a.min_x <= b.max_x && a.max_x >= b.min_x && a.min_y <= b.max_y && a.max_y >= b.min_y;
}

bool contains(const Rect& outer, const Rect& inner) {
    return inner.min_x >= outer.min_x && inner.max_x <= outer.max_x && inner.min_y >= outer.min_y &&
           inner.max_y <= outer.max_y;
}

bool containsPoint(const Rect& r, float x, float y) {
    return x >= r.min_x && x <= r.max_x && y >= r.min_y && y <= r.max_y;
}

// -----------------------------------------------------------------------------
// Proyeccion
// -----------------------------------------------------------------------------

std::optional<Vec2> project(const Viewport& view, const Vec3& world) {
    const Vec4 clip = view.view_projection * Vec4{world, 1.0f};
    if (!(clip.w > kNearW)) return std::nullopt;
    return clipToScreen(view, clip);
}

std::optional<Rect> projectBox(const Viewport& view, const Mat4& model, const Vec3& mn, const Vec3& mx) {
    const Mat4 to_clip = view.view_projection * model;
    Vec4 clip[8];
    for (int i = 0; i < 8; ++i) {
        const Vec3 corner{(i & 1) != 0 ? mx.x : mn.x, (i & 2) != 0 ? mx.y : mn.y, (i & 4) != 0 ? mx.z : mn.z};
        clip[i] = to_clip * Vec4{corner, 1.0f};
    }
    Rect r{std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), -std::numeric_limits<float>::max(),
           -std::numeric_limits<float>::max()};
    bool any = false;
    const auto grow = [&](const Vec4& c) {
        const Vec2 s = clipToScreen(view, c);
        if (!std::isfinite(s.x) || !std::isfinite(s.y)) return;
        r.min_x = std::min(r.min_x, s.x);
        r.min_y = std::min(r.min_y, s.y);
        r.max_x = std::max(r.max_x, s.x);
        r.max_y = std::max(r.max_y, s.y);
        any = true;
    };
    for (const Vec4& c : clip) {
        if (c.w > kNearW) grow(c);
    }
    // Aristas que cruzan el plano cercano: el punto del corte (en el espacio
    // del clip la interpolacion es lineal). Asi la parte visible de una caja
    // que envuelve a la camara llega hasta el borde de la pantalla.
    for (int i = 0; i < 8; ++i) {
        for (const int bit : {1, 2, 4}) {
            if ((i & bit) != 0) continue;
            const Vec4& a = clip[i];
            const Vec4& b = clip[i | bit];
            const bool front_a = a.w > kNearW;
            const bool front_b = b.w > kNearW;
            if (front_a == front_b) continue;
            const float t = (kNearW - a.w) / (b.w - a.w);
            Vec4 cut{a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, kNearW};
            grow(cut);
        }
    }
    if (!any) return std::nullopt;
    return r;
}

bool boxHit(const Rect& box, const Rect& selection, BoxMode mode, bool dragged_left) {
    switch (mode) {
        case BoxMode::Contain: return contains(selection, box);
        case BoxMode::ByDirection: return dragged_left ? overlaps(box, selection) : contains(selection, box);
        case BoxMode::Touch:
        default: return overlaps(box, selection);
    }
}

// -----------------------------------------------------------------------------
// Combinar con la seleccion
// -----------------------------------------------------------------------------

Combine combineFromModifiers(bool shift, bool ctrl) {
    if (ctrl) return Combine::Toggle;
    if (shift) return Combine::Add;
    return Combine::Replace;
}

std::vector<Uuid> combine(std::span<const Uuid> current, std::span<const Uuid> hits, Combine mode) {
    std::vector<Uuid> out;
    std::unordered_set<Uuid> in_out;
    const auto push = [&](const Uuid& u) {
        if (u.valid() && in_out.insert(u).second) out.push_back(u);
    };
    if (mode == Combine::Replace) {
        for (const Uuid& u : hits) push(u);
        return out;
    }
    std::unordered_set<Uuid> hit_set(hits.begin(), hits.end());
    std::unordered_set<Uuid> current_set(current.begin(), current.end());
    for (const Uuid& u : current) {
        // Alternar: lo que estaba y vuelve a caer en el recuadro sale.
        if (mode == Combine::Toggle && hit_set.contains(u)) continue;
        push(u);
    }
    for (const Uuid& u : hits) {
        if (mode == Combine::Toggle && current_set.contains(u)) continue;
        push(u);
    }
    return out;
}

// -----------------------------------------------------------------------------
// Ajuste a vertice
// -----------------------------------------------------------------------------

int nearestPoint(std::span<const Vec2> points, float x, float y, float radius) {
    int best = -1;
    float best_d2 = radius * radius;
    for (std::size_t i = 0; i < points.size(); ++i) {
        const float dx = points[i].x - x;
        const float dy = points[i].y - y;
        const float d2 = dx * dx + dy * dy;
        if (d2 <= best_d2) {
            best_d2 = d2;
            best = static_cast<int>(i);
        }
    }
    return best;
}

Vec3 PositionView::at(std::size_t i) const {
    Vec3 v{};
    std::memcpy(&v, data + i * stride, sizeof(Vec3));
    return v;
}

VertexPick nearestVertex(const Viewport& view, const Mat4& model, const PositionView& positions, float x, float y,
                         float radius, std::size_t max_vertices) {
    VertexPick pick;
    if (positions.data == nullptr || positions.count == 0) return pick;
    const Mat4 to_clip = view.view_projection * model;
    const std::size_t step = max_vertices > 0 && positions.count > max_vertices
                                 ? (positions.count + max_vertices - 1) / max_vertices
                                 : 1;
    float best_d2 = radius * radius;
    for (std::size_t i = 0; i < positions.count; i += step) {
        const Vec4 clip = to_clip * Vec4{positions.at(i), 1.0f};
        if (!(clip.w > kNearW)) continue;
        const Vec2 s = clipToScreen(view, clip);
        const float dx = s.x - x;
        const float dy = s.y - y;
        const float d2 = dx * dx + dy * dy;
        if (d2 <= best_d2) {
            best_d2 = d2;
            pick.index = static_cast<int>(i);
        }
    }
    if (pick.index >= 0) {
        pick.distance = std::sqrt(best_d2);
        pick.world = transformPoint(model, positions.at(static_cast<std::size_t>(pick.index)));
    }
    return pick;
}

// -----------------------------------------------------------------------------
// Superficie y suelo
// -----------------------------------------------------------------------------

Vec3 restOnSurface(const Vec3& mn, const Vec3& mx, const Vec3& point, const Vec3& normal) {
    Vec3 n = core::normalize(normal);
    if (core::dot(n, n) < 0.5f) n = Vec3{0.0f, 1.0f, 0.0f};
    const Vec3 half = (mx - mn) * 0.5f;
    const Vec3 center = (mn + mx) * 0.5f;
    // Distancia del centro a la cara de la caja que mira hacia la superficie.
    const float support = std::abs(n.x) * half.x + std::abs(n.y) * half.y + std::abs(n.z) * half.z;
    return point + n * support - center;
}

std::array<Vec3, 5> dropRayOrigins(const Vec3& mn, const Vec3& mx, bool from_middle, float inset) {
    const Vec3 size = mx - mn;
    const float ix = size.x * std::clamp(inset, 0.0f, 0.5f);
    const float iz = size.z * std::clamp(inset, 0.0f, 0.5f);
    const Vec3 c = (mn + mx) * 0.5f;
    // La mitad de la caja o un poco por encima (lo justo para no empezar dentro de ella).
    const float top = from_middle ? c.y : mx.y + std::max(size.y * 0.01f, 0.01f);
    return {Vec3{c.x, top, c.z}, Vec3{mn.x + ix, top, mn.z + iz}, Vec3{mx.x - ix, top, mn.z + iz},
            Vec3{mn.x + ix, top, mx.z - iz}, Vec3{mx.x - ix, top, mx.z - iz}};
}

std::optional<float> dropOffset(float bottom_y, std::span<const std::optional<float>> ground_heights) {
    std::optional<float> highest;
    for (const std::optional<float>& h : ground_heights) {
        if (h && (!highest || *h > *highest)) highest = h;
    }
    if (!highest) return std::nullopt;
    return *highest - bottom_y;
}

std::optional<float> sunkTerrainSupport(float surface_y, float ray_origin_y, float top_y) {
    if (surface_y > ray_origin_y && surface_y <= top_y + 1e-3f) return surface_y;
    return std::nullopt;
}

std::optional<RayHit> rayBox(const Vec3& origin, const Vec3& direction, const Mat4& model, const Vec3& mn, const Vec3& mx) {
    const Mat4 to_local = core::inverse(model);
    const Vec3 lo = transformPoint(to_local, origin);
    const Vec3 ld = transformVector(to_local, direction);
    // Losas (slabs) en el espacio de la caja: el parametro t es el mismo que
    // el del rayo del mundo (la transformacion es afin).
    const float o[3] = {lo.x, lo.y, lo.z};
    const float d[3] = {ld.x, ld.y, ld.z};
    const float lo_b[3] = {mn.x, mn.y, mn.z};
    const float hi_b[3] = {mx.x, mx.y, mx.z};
    float t_min = -std::numeric_limits<float>::max();
    float t_max = std::numeric_limits<float>::max();
    int axis = -1;
    float sign = 0.0f;
    for (int i = 0; i < 3; ++i) {
        if (std::abs(d[i]) < 1e-12f) {
            if (o[i] < lo_b[i] || o[i] > hi_b[i]) return std::nullopt;
            continue;
        }
        float t0 = (lo_b[i] - o[i]) / d[i];
        float t1 = (hi_b[i] - o[i]) / d[i];
        float s = -1.0f;  // entra por la cara de abajo (min) mirando hacia -eje
        if (t0 > t1) {
            std::swap(t0, t1);
            s = 1.0f;
        }
        if (t0 > t_min) {
            t_min = t0;
            axis = i;
            sign = s;
        }
        t_max = std::min(t_max, t1);
        if (t_min > t_max) return std::nullopt;
    }
    if (axis < 0 || t_min < 0.0f || t_max < 0.0f) return std::nullopt;  // dentro, o la caja detras
    RayHit hit;
    hit.distance = t_min;
    hit.point = origin + direction * t_min;
    const Vec3 local_normal{axis == 0 ? sign : 0.0f, axis == 1 ? sign : 0.0f, axis == 2 ? sign : 0.0f};
    // Normal al mundo con la inversa traspuesta (escalas no uniformes).
    hit.normal = core::normalize(Vec3{
        to_local.m[0][0] * local_normal.x + to_local.m[0][1] * local_normal.y + to_local.m[0][2] * local_normal.z,
        to_local.m[1][0] * local_normal.x + to_local.m[1][1] * local_normal.y + to_local.m[1][2] * local_normal.z,
        to_local.m[2][0] * local_normal.x + to_local.m[2][1] * local_normal.y + to_local.m[2][2] * local_normal.z});
    return hit;
}

std::optional<RayHit> rayTriangles(const Vec3& origin, const Vec3& direction, const Mat4& model,
                                   const PositionView& positions, std::span<const std::uint32_t> indices) {
    if (positions.data == nullptr || positions.count == 0 || indices.size() < 3) return std::nullopt;
    const Mat4 to_local = core::inverse(model);
    const Vec3 lo = transformPoint(to_local, origin);
    const Vec3 ld = transformVector(to_local, direction);
    // Moller-Trumbore en el espacio de la malla: el parametro t es el del rayo
    // del mundo (la transformacion es afin).
    float best = std::numeric_limits<float>::max();
    Vec3 best_normal{};
    for (std::size_t i = 0; i + 2 < indices.size(); i += 3) {
        const std::uint32_t ia = indices[i];
        const std::uint32_t ib = indices[i + 1];
        const std::uint32_t ic = indices[i + 2];
        if (ia >= positions.count || ib >= positions.count || ic >= positions.count) continue;
        const Vec3 a = positions.at(ia);
        const Vec3 e1 = positions.at(ib) - a;
        const Vec3 e2 = positions.at(ic) - a;
        const Vec3 p = core::cross(ld, e2);
        const float det = core::dot(e1, p);
        if (std::abs(det) < 1e-12f) continue;  // paralelo o degenerado
        const float inv = 1.0f / det;
        const Vec3 s = lo - a;
        const float u = core::dot(s, p) * inv;
        if (u < 0.0f || u > 1.0f) continue;
        const Vec3 q = core::cross(s, e1);
        const float v = core::dot(ld, q) * inv;
        if (v < 0.0f || u + v > 1.0f) continue;
        const float t = core::dot(e2, q) * inv;
        if (t <= 1e-6f || t >= best) continue;
        best = t;
        best_normal = core::cross(e1, e2);
    }
    if (best == std::numeric_limits<float>::max()) return std::nullopt;
    RayHit hit;
    hit.distance = best;
    hit.point = origin + direction * best;
    // Normal al mundo con la inversa traspuesta (escalas no uniformes), hacia el rayo.
    Vec3 n = core::normalize(Vec3{
        to_local.m[0][0] * best_normal.x + to_local.m[0][1] * best_normal.y + to_local.m[0][2] * best_normal.z,
        to_local.m[1][0] * best_normal.x + to_local.m[1][1] * best_normal.y + to_local.m[1][2] * best_normal.z,
        to_local.m[2][0] * best_normal.x + to_local.m[2][1] * best_normal.y + to_local.m[2][2] * best_normal.z});
    if (core::dot(n, direction) > 0.0f) n = n * -1.0f;
    hit.normal = n;
    return hit;
}

}  // namespace cramion::editor::select
