#include "CramionCore/ui/UiGeometry.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <utility>

namespace cramion::ui {

using core::Vec2;

namespace {

constexpr float kPi = 3.14159265358979323846f;

// > 0 si p queda a la derecha de a->b en la pantalla (y hacia abajo), es decir,
// dentro de un poligono en sentido horario.
float side(const Vec2& a, const Vec2& b, float px, float py) { return (b.x - a.x) * (py - a.y) - (b.y - a.y) * (px - a.x); }

bool overlaps(const UiRect& a, const UiRect& b) {
    return a.x <= b.x + b.w && b.x <= a.x + a.w && a.y <= b.y + b.h && b.y <= a.y + a.h;
}

UiRect unite(const UiRect& a, const UiRect& b) {
    const float x0 = std::min(a.x, b.x);
    const float y0 = std::min(a.y, b.y);
    const float x1 = std::max(a.x + a.w, b.x + b.w);
    const float y1 = std::max(a.y + a.h, b.y + b.h);
    return UiRect{x0, y0, x1 - x0, y1 - y0};
}

std::uint32_t lerpColor(std::uint32_t c0, std::uint32_t c1, float t) {
    if (c0 == c1) return c0;
    std::uint32_t out = 0;
    for (int shift = 0; shift < 32; shift += 8) {
        const float a = static_cast<float>((c0 >> shift) & 255u);
        const float b = static_cast<float>((c1 >> shift) & 255u);
        const long v = std::lround(a + (b - a) * t);
        out |= static_cast<std::uint32_t>(std::clamp(v, 0L, 255L)) << shift;
    }
    return out;
}

UiVertex lerpVertex(const UiVertex& p, const UiVertex& q, float t) {
    UiVertex r;
    r.x = p.x + (q.x - p.x) * t;
    r.y = p.y + (q.y - p.y) * t;
    r.u = p.u + (q.u - p.u) * t;
    r.v = p.v + (q.v - p.v) * t;
    r.color = lerpColor(p.color, q.color, t);
    return r;
}

// Giro en la pantalla (y hacia abajo): positivo = horario.
Vec2 rotateClockwise(const Vec2& v, float radians) {
    const float c = std::cos(radians);
    const float s = std::sin(radians);
    return Vec2{v.x * c - v.y * s, v.x * s + v.y * c};
}

// Donde sale del cuadrado [0,1]^2 el rayo desde c (dentro o en el borde).
Vec2 squareExit(const Vec2& c, const Vec2& dir) {
    float t = 1e9f;
    if (dir.x > 1e-6f) t = std::min(t, (1.0f - c.x) / dir.x);
    if (dir.x < -1e-6f) t = std::min(t, (0.0f - c.x) / dir.x);
    if (dir.y > 1e-6f) t = std::min(t, (1.0f - c.y) / dir.y);
    if (dir.y < -1e-6f) t = std::min(t, (0.0f - c.y) / dir.y);
    t = std::max(t, 0.0f);
    return Vec2{std::clamp(c.x + dir.x * t, 0.0f, 1.0f), std::clamp(c.y + dir.y * t, 0.0f, 1.0f)};
}

// Angulo (0..2pi) de `start` a `v` en el sentido del relleno.
float sweepAngle(const Vec2& start, const Vec2& v, bool clockwise) {
    float a = std::atan2(v.y, v.x) - std::atan2(start.y, start.x);  // y hacia abajo: crece en sentido horario
    if (!clockwise) a = -a;
    a = std::fmod(a, 2.0f * kPi);
    if (a < 0.0f) a += 2.0f * kPi;
    return a;
}

std::vector<UiPolygon> radialPieces(const Vec2& center, const Vec2& start, float total, bool clockwise, float amount) {
    const float sweep = total * std::clamp(amount, 0.0f, 1.0f);
    std::vector<float> angles{0.0f, sweep};
    static constexpr Vec2 kCorners[4] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f}};
    for (const Vec2& corner : kCorners) {
        const Vec2 v{corner.x - center.x, corner.y - center.y};
        if (std::abs(v.x) + std::abs(v.y) < 1e-6f) continue;  // la esquina del centro (radial 90)
        const float a = sweepAngle(start, v, clockwise);
        if (a > 1e-5f && a < sweep - 1e-5f) angles.push_back(a);
    }
    std::sort(angles.begin(), angles.end());
    std::vector<UiPolygon> out;
    const float dir = clockwise ? 1.0f : -1.0f;
    for (std::size_t i = 0; i + 1 < angles.size(); ++i) {
        if (angles[i + 1] - angles[i] < 1e-6f) continue;
        const Vec2 p = squareExit(center, rotateClockwise(start, dir * angles[i]));
        const Vec2 q = squareExit(center, rotateClockwise(start, dir * angles[i + 1]));
        UiPolygon tri{center, p, q};
        if (std::abs(polygonArea(tri)) > 1e-9f) out.push_back(std::move(tri));
    }
    return out;
}

Vec2 normalized(const Vec2& v) {
    const float l = std::sqrt(v.x * v.x + v.y * v.y);
    return l > 0.0f ? Vec2{v.x / l, v.y / l} : Vec2{0.0f, -1.0f};
}

}  // namespace

// --- UiXform ---

bool UiXform::invertible() const { return std::abs(determinant()) > 1e-12f; }

UiXform UiXform::inverse() const {
    const float det = determinant();
    if (std::abs(det) <= 1e-12f) return UiXform{};
    const float inv = 1.0f / det;
    UiXform r;
    r.a = d * inv;
    r.b = -b * inv;
    r.c = -c * inv;
    r.d = a * inv;
    r.tx = -(r.a * tx + r.c * ty);
    r.ty = -(r.b * tx + r.d * ty);
    return r;
}

UiXform UiXform::rotateScaleAbout(const Vec2& pivot, float degrees, const Vec2& scale) {
    const float rad = degrees * kPi / 180.0f;
    float cs = std::cos(rad);
    float sn = std::sin(rad);
    // Multiplos de 90: exactos (un rectangulo girado 90 grados sigue alineado con la pantalla).
    if (std::fmod(std::abs(degrees), 90.0f) == 0.0f) {
        cs = std::round(cs);
        sn = std::round(sn);
    }
    // Antihorario en la pantalla con la y hacia abajo: (1, 0) -> (cos, -sin).
    UiXform m;
    m.a = cs * scale.x;
    m.c = sn * scale.y;
    m.b = -sn * scale.x;
    m.d = cs * scale.y;
    m.tx = pivot.x - (m.a * pivot.x + m.c * pivot.y);
    m.ty = pivot.y - (m.b * pivot.x + m.d * pivot.y);
    return m;
}

UiXform operator*(const UiXform& m, const UiXform& n) {
    UiXform r;
    r.a = m.a * n.a + m.c * n.b;
    r.b = m.b * n.a + m.d * n.b;
    r.c = m.a * n.c + m.c * n.d;
    r.d = m.b * n.c + m.d * n.d;
    r.tx = m.a * n.tx + m.c * n.ty + m.tx;
    r.ty = m.b * n.tx + m.d * n.ty + m.ty;
    return r;
}

UiRect transformedBounds(const UiRect& r, const UiXform& m) { return polygonBounds(rectPolygon(r, m)); }

// --- Poligonos ---

float polygonArea(const UiPolygon& p) {
    float area = 0.0f;
    const std::size_t n = p.size();
    for (std::size_t i = 0; i < n; ++i) {
        const Vec2& a = p[i];
        const Vec2& b = p[(i + 1) % n];
        area += a.x * b.y - b.x * a.y;
    }
    return area * 0.5f;
}

bool pointInConvex(const UiPolygon& p, float x, float y) {
    const std::size_t n = p.size();
    if (n < 3) return false;
    const float orient = polygonArea(p) >= 0.0f ? 1.0f : -1.0f;
    for (std::size_t i = 0; i < n; ++i) {
        if (side(p[i], p[(i + 1) % n], x, y) * orient < 0.0f) return false;
    }
    return true;
}

UiRect polygonBounds(const UiPolygon& p) {
    if (p.empty()) return UiRect{};
    float x0 = p[0].x, y0 = p[0].y, x1 = p[0].x, y1 = p[0].y;
    for (const Vec2& v : p) {
        x0 = std::min(x0, v.x);
        y0 = std::min(y0, v.y);
        x1 = std::max(x1, v.x);
        y1 = std::max(y1, v.y);
    }
    return UiRect{x0, y0, x1 - x0, y1 - y0};
}

UiPolygon rectPolygon(const UiRect& r, const UiXform& m) {
    return UiPolygon{m.apply(r.x, r.y), m.apply(r.x + r.w, r.y), m.apply(r.x + r.w, r.y + r.h), m.apply(r.x, r.y + r.h)};
}

UiPolygon ellipsePolygon(const UiRect& r, const UiXform& m, int segments) {
    if (segments <= 0) {
        // Un lado cada ~6 pixeles de contorno (en la pantalla).
        const float k = std::sqrt(std::abs(m.determinant()));
        const float perimeter = kPi * (std::abs(r.w) + std::abs(r.h)) * 0.5f * k;
        segments = std::clamp(static_cast<int>(std::ceil(perimeter / 6.0f)), 16, 96);
    }
    UiPolygon out;
    out.reserve(static_cast<std::size_t>(segments));
    const float cx = r.x + r.w * 0.5f;
    const float cy = r.y + r.h * 0.5f;
    for (int i = 0; i < segments; ++i) {
        const float a = 2.0f * kPi * static_cast<float>(i) / static_cast<float>(segments);
        out.push_back(m.apply(cx + std::cos(a) * r.w * 0.5f, cy + std::sin(a) * r.h * 0.5f));
    }
    return out;
}

UiPolygon clipConvex(const UiPolygon& subject, const UiPolygon& clip) {
    if (subject.size() < 3 || clip.size() < 3) return {};
    const float orient = polygonArea(clip) >= 0.0f ? 1.0f : -1.0f;
    UiPolygon out = subject;
    UiPolygon in;
    const std::size_t m = clip.size();
    for (std::size_t i = 0; i < m && !out.empty(); ++i) {
        const Vec2& a = clip[i];
        const Vec2& b = clip[(i + 1) % m];
        in.swap(out);
        out.clear();
        const std::size_t n = in.size();
        for (std::size_t j = 0; j < n; ++j) {
            const Vec2& p = in[j];
            const Vec2& q = in[(j + 1) % n];
            const float dp = side(a, b, p.x, p.y) * orient;
            const float dq = side(a, b, q.x, q.y) * orient;
            if (dp >= 0.0f) out.push_back(p);
            if ((dp >= 0.0f) != (dq >= 0.0f)) {
                const float t = dp / (dp - dq);
                out.push_back(Vec2{p.x + (q.x - p.x) * t, p.y + (q.y - p.y) * t});
            }
        }
    }
    if (out.size() < 3) return {};
    return out;
}

void clipVertices(const std::vector<UiVertex>& in_poly, const UiPolygon& clip, std::vector<UiVertex>& out,
                  std::vector<UiVertex>& tmp) {
    out = in_poly;
    if (in_poly.size() < 3 || clip.size() < 3) {
        out.clear();
        return;
    }
    const float orient = polygonArea(clip) >= 0.0f ? 1.0f : -1.0f;
    const std::size_t m = clip.size();
    for (std::size_t i = 0; i < m && !out.empty(); ++i) {
        const Vec2& a = clip[i];
        const Vec2& b = clip[(i + 1) % m];
        tmp.swap(out);
        out.clear();
        const std::size_t n = tmp.size();
        for (std::size_t j = 0; j < n; ++j) {
            const UiVertex& p = tmp[j];
            const UiVertex& q = tmp[(j + 1) % n];
            const float dp = side(a, b, p.x, p.y) * orient;
            const float dq = side(a, b, q.x, q.y) * orient;
            if (dp >= 0.0f) out.push_back(p);
            if ((dp >= 0.0f) != (dq >= 0.0f)) out.push_back(lerpVertex(p, q, dp / (dp - dq)));
        }
    }
    if (out.size() < 3) out.clear();
}

// --- Zonas ---

void UiClipShape::add(UiPolygon piece) {
    if (piece.size() < 3 || std::abs(polygonArea(piece)) < 1e-9f) return;
    const UiRect b = polygonBounds(piece);
    box = pieces.empty() ? b : unite(box, b);
    bounds.push_back(b);
    pieces.push_back(std::move(piece));
}

bool UiClipShape::contains(float x, float y) const {
    if (pieces.empty() || x < box.x || y < box.y || x > box.x + box.w || y > box.y + box.h) return false;
    for (std::size_t i = 0; i < pieces.size(); ++i) {
        const UiRect& b = bounds[i];
        if (x < b.x || y < b.y || x > b.x + b.w || y > b.y + b.h) continue;
        if (pointInConvex(pieces[i], x, y)) return true;
    }
    return false;
}

float UiClipShape::area() const {
    float total = 0.0f;
    for (const UiPolygon& p : pieces) total += std::abs(polygonArea(p));
    return total;
}

std::shared_ptr<const UiClipShape> intersectShapes(const std::shared_ptr<const UiClipShape>& a, const UiClipShape& b) {
    if (a == nullptr) return std::make_shared<UiClipShape>(b);
    auto out = std::make_shared<UiClipShape>();
    if (a->empty() || b.empty() || !overlaps(a->box, b.box)) return out;
    for (std::size_t i = 0; i < a->pieces.size(); ++i) {
        if (!overlaps(a->bounds[i], b.box)) continue;
        for (std::size_t j = 0; j < b.pieces.size(); ++j) {
            if (!overlaps(a->bounds[i], b.bounds[j])) continue;
            UiPolygon p = clipConvex(a->pieces[i], b.pieces[j]);
            if (!p.empty()) out->add(std::move(p));
        }
    }
    return out;
}

UiClipShape shapeFromPolygon(UiPolygon polygon) {
    UiClipShape s;
    s.add(std::move(polygon));
    return s;
}

UiClipShape mapUnitPieces(const std::vector<UiPolygon>& unit, const UiRect& r, const UiXform& m) {
    UiClipShape s;
    for (const UiPolygon& piece : unit) {
        UiPolygon p;
        p.reserve(piece.size());
        for (const Vec2& v : piece) p.push_back(m.apply(r.x + v.x * r.w, r.y + v.y * r.h));
        s.add(std::move(p));
    }
    return s;
}

// --- Relleno ---

std::vector<UiPolygon> fillPieces(FillMethod method, int origin, bool clockwise, float amount) {
    std::vector<UiPolygon> out;
    const UiPolygon full{{0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f}};
    if (method == FillMethod::None || amount >= 1.0f) {
        out.push_back(full);
        return out;
    }
    if (!(amount > 0.0f)) return out;  // tambien NaN
    const auto box = [&](float x0, float y0, float x1, float y1) {
        out.push_back(UiPolygon{{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}});
        return out;
    };
    switch (method) {
        case FillMethod::Horizontal:
            return origin == 1 ? box(1.0f - amount, 0.0f, 1.0f, 1.0f) : box(0.0f, 0.0f, amount, 1.0f);
        case FillMethod::Vertical:
            return origin == 1 ? box(0.0f, 0.0f, 1.0f, amount) : box(0.0f, 1.0f - amount, 1.0f, 1.0f);
        case FillMethod::Radial90: {
            static constexpr Vec2 kCenters[4] = {{0.0f, 1.0f}, {0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}};
            const Vec2 c = kCenters[std::clamp(origin, 0, 3)];
            const Vec2 inward = normalized(Vec2{0.5f - c.x, 0.5f - c.y});
            const Vec2 start = rotateClockwise(inward, (clockwise ? -0.25f : 0.25f) * kPi);
            return radialPieces(c, start, 0.5f * kPi, clockwise, amount);
        }
        case FillMethod::Radial180: {
            static constexpr Vec2 kCenters[4] = {{0.5f, 1.0f}, {0.0f, 0.5f}, {0.5f, 0.0f}, {1.0f, 0.5f}};
            const Vec2 c = kCenters[std::clamp(origin, 0, 3)];
            const Vec2 inward = normalized(Vec2{0.5f - c.x, 0.5f - c.y});
            const Vec2 start = rotateClockwise(inward, (clockwise ? -0.5f : 0.5f) * kPi);
            return radialPieces(c, start, kPi, clockwise, amount);
        }
        case FillMethod::Radial360: {
            static constexpr Vec2 kStarts[4] = {{0.0f, 1.0f}, {1.0f, 0.0f}, {0.0f, -1.0f}, {-1.0f, 0.0f}};
            return radialPieces(Vec2{0.5f, 0.5f}, kStarts[std::clamp(origin, 0, 3)], 2.0f * kPi, clockwise, amount);
        }
        case FillMethod::None: break;
    }
    out.push_back(full);
    return out;
}

// --- Mascara por alfa ---

std::vector<UiPolygon> alphaMaskPieces(const std::uint8_t* alpha, int width, int height, float threshold) {
    std::vector<UiPolygon> out;
    if (alpha == nullptr || width <= 0 || height <= 0) return out;
    const float thr = std::clamp(threshold, 0.0f, 1.0f) * 255.0f;
    const int W = width;
    const int H = height;
    // Valor en cada esquina de la rejilla (W+1 x H+1): media de los pixeles que la tocan.
    const auto pixel = [&](int x, int y) {
        return static_cast<float>(alpha[static_cast<std::size_t>(std::clamp(y, 0, H - 1)) * static_cast<std::size_t>(W) +
                                        static_cast<std::size_t>(std::clamp(x, 0, W - 1))]);
    };
    std::vector<float> corner(static_cast<std::size_t>((W + 1) * (H + 1)));
    for (int j = 0; j <= H; ++j) {
        for (int i = 0; i <= W; ++i) {
            corner[static_cast<std::size_t>(j * (W + 1) + i)] =
                0.25f * (pixel(i - 1, j - 1) + pixel(i, j - 1) + pixel(i - 1, j) + pixel(i, j));
        }
    }
    const auto at = [&](int i, int j) { return corner[static_cast<std::size_t>(j * (W + 1) + i)]; };
    const float sx = 1.0f / static_cast<float>(W);
    const float sy = 1.0f / static_cast<float>(H);
    // Interior: tramos de celdas llenas por fila, unidos hacia abajo si se repiten.
    std::map<std::pair<int, int>, int> open;  // (i0, i1) -> fila donde empezo
    const auto closeRect = [&](int i0, int i1, int j0, int j1) {
        out.push_back(UiPolygon{{static_cast<float>(i0) * sx, static_cast<float>(j0) * sy},
                                {static_cast<float>(i1) * sx, static_cast<float>(j0) * sy},
                                {static_cast<float>(i1) * sx, static_cast<float>(j1) * sy},
                                {static_cast<float>(i0) * sx, static_cast<float>(j1) * sy}});
    };
    for (int j = 0; j < H; ++j) {
        std::map<std::pair<int, int>, int> next;
        int run = -1;
        for (int i = 0; i <= W; ++i) {
            bool full = false;
            if (i < W) {
                const float v[4] = {at(i, j), at(i + 1, j), at(i + 1, j + 1), at(i, j + 1)};  // TL TR BR BL
                const bool in[4] = {v[0] >= thr, v[1] >= thr, v[2] >= thr, v[3] >= thr};
                full = in[0] && in[1] && in[2] && in[3];
                if (!full && (in[0] || in[1] || in[2] || in[3])) {
                    // Celda del borde: sus esquinas de dentro y los cortes, en orden.
                    const Vec2 p[4] = {{static_cast<float>(i) * sx, static_cast<float>(j) * sy},
                                       {static_cast<float>(i + 1) * sx, static_cast<float>(j) * sy},
                                       {static_cast<float>(i + 1) * sx, static_cast<float>(j + 1) * sy},
                                       {static_cast<float>(i) * sx, static_cast<float>(j + 1) * sy}};
                    const auto cut = [&](int k) {
                        const int l = (k + 1) % 4;
                        const float t = std::clamp((thr - v[k]) / (v[l] - v[k]), 0.0f, 1.0f);
                        return Vec2{p[k].x + (p[l].x - p[k].x) * t, p[k].y + (p[l].y - p[k].y) * t};
                    };
                    const bool saddle = (in[0] && in[2] && !in[1] && !in[3]) || (in[1] && in[3] && !in[0] && !in[2]);
                    const float center = 0.25f * (v[0] + v[1] + v[2] + v[3]);
                    if (saddle && center < thr) {
                        // Dos esquinas opuestas separadas: un triangulo en cada una.
                        for (int k = 0; k < 4; ++k) {
                            if (!in[k]) continue;
                            out.push_back(UiPolygon{p[k], cut(k), cut((k + 3) % 4)});
                        }
                    } else {
                        UiPolygon poly;
                        for (int k = 0; k < 4; ++k) {
                            if (in[k]) poly.push_back(p[k]);
                            if (in[k] != in[(k + 1) % 4]) poly.push_back(cut(k));
                        }
                        if (poly.size() >= 3) out.push_back(std::move(poly));
                    }
                }
            }
            if (full && run < 0) run = i;
            if (!full && run >= 0) {
                const std::pair<int, int> key{run, i};
                const auto it = open.find(key);
                next[key] = it != open.end() ? it->second : j;
                run = -1;
            }
        }
        for (const auto& [key, j0] : open) {
            if (!next.contains(key)) closeRect(key.first, key.second, j0, j);
        }
        open.swap(next);
    }
    for (const auto& [key, j0] : open) closeRect(key.first, key.second, j0, H);
    // Sin piezas degeneradas.
    out.erase(std::remove_if(out.begin(), out.end(), [](const UiPolygon& p) { return std::abs(polygonArea(p)) < 1e-9f; }),
              out.end());
    return out;
}

}  // namespace cramion::ui
