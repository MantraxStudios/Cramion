#ifndef CRAMION_ASSET_PLANT_BUILDER_H
#define CRAMION_ASSET_PLANT_BUILDER_H

// Herramientas de los generadores de plantas (PlantGenerator.cpp, PlantBrush.cpp,
// PlantLitter.cpp): azar repetible, perfiles de hoja, y el constructor de mallas
// con hojas curvadas, tallos, husos, tarjetas y flores. Interno de CramionFX.

#include "CramionFX/asset/PlantGenerator.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

namespace cramion::asset::plants {

using core::Vec3;

constexpr float kPi = core::kPi;
constexpr float kGolden = 2.39996323f;  // 137.5 grados: ningun reparto en espiral se repite
constexpr Vec3 kUp{0.0f, 1.0f, 0.0f};

// --- Azar: siempre el mismo para el mismo tipo y forma ---

struct Rng {
    std::uint32_t state;
    explicit Rng(std::uint32_t seed) : state(seed * 747796405u + 2891336453u) {}
    float next() {  // [0, 1)
        state = state * 747796405u + 2891336453u;
        std::uint32_t w = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
        w = (w >> 22u) ^ w;
        return static_cast<float>(w >> 8) / 16777216.0f;
    }
    float range(float a, float b) { return a + (b - a) * next(); }
    // Alrededor de 0, mas veces cerca de 0.
    float spread(float amount) { return (next() + next() - 1.0f) * amount; }
};

inline float mixf(float a, float b, float t) { return a + (b - a) * t; }
inline float clamp01(float v) { return std::clamp(v, 0.0f, 1.0f); }
inline float smooth(float a, float b, float v) {
    const float t = clamp01((v - a) / (b - a));
    return t * t * (3.0f - 2.0f * t);
}
inline Vec3 aroundY(float angle) { return Vec3{std::cos(angle), 0.0f, std::sin(angle)}; }
// Direccion que sale hacia `yaw` con `tilt` radianes desde la vertical.
inline Vec3 tilted(float yaw, float tilt) {
    const float s = std::sin(tilt);
    return Vec3{std::cos(yaw) * s, std::cos(tilt), std::sin(yaw) * s};
}
inline Vec3 rotated(const Vec3& v, const Vec3& axis, float angle) {  // Rodrigues, eje unitario
    const float c = std::cos(angle);
    const float s = std::sin(angle);
    return v * c + core::cross(axis, v) * s + axis * (core::dot(axis, v) * (1.0f - c));
}
inline Vec3 anySide(const Vec3& d) {
    const Vec3 s = std::abs(d.y) < 0.98f ? core::cross(d, kUp) : core::cross(d, Vec3{1.0f, 0.0f, 0.0f});
    return core::normalize(s);
}

// Como es una superficie de la planta.
struct Look {
    PlantMaterial material = PlantMaterial::Leaf;
    Vec3 base{0.3f, 0.4f, 0.15f};  // sRGB, en el nacimiento
    Vec3 tip{0.4f, 0.5f, 0.2f};
    float translucency = 0.5f;
    float roughness = 0.55f;
    float tint = 1.0f;    // cuanto sigue el color del prado
    float drying = 1.0f;  // cuanto se seca con el
    float flutter = 0.3f;
};

struct Vertex {
    Vec3 p, n, color;
    float ao = 1.0f, u = 0.0f, v = 0.0f, phase = 0.0f, flutter = 0.0f;
    const Look* look = nullptr;
    float translucency = 0.5f, roughness = 0.5f, tint = 1.0f, drying = 1.0f;
    PlantMaterial material = PlantMaterial::Leaf;
};

// --- Perfiles: anchura (0..1) a lo largo de la hoja ---

inline float grassProfile(float t) {
    return (0.62f + 0.38f * smooth(0.0f, 0.2f, t)) * std::pow(std::max(1.0f - t, 0.0f), 0.72f);
}
inline float brokenProfile(float t) { return 0.7f + 0.3f * smooth(0.0f, 0.2f, t) - 0.25f * t; }
inline float lanceProfile(float t) { return std::pow(std::sin(kPi * std::pow(clamp01(t), 0.72f)), 0.95f); }
inline float ovateProfile(float t) { return std::pow(std::sin(kPi * std::pow(clamp01(t), 0.62f)), 0.8f); }
// Peciolo estrecho y luego la hoja.
inline float petioleOvate(float t) {
    const float s = (t - 0.3f) / 0.7f;
    return s <= 0.0f ? 0.13f : std::max(0.13f * (1.0f - s), std::pow(std::sin(kPi * std::pow(s, 0.68f)), 0.85f));
}
inline float spoonProfile(float t) {
    return std::max(0.2f * (1.0f - t), std::pow(std::sin(kPi * std::pow(clamp01(t), 1.7f)), 0.9f));
}
inline float petalProfile(float t) { return std::pow(std::sin(kPi * std::pow(clamp01(t * 0.93f + 0.02f), 1.35f)), 0.6f); }
inline float ribbonProfile(float) { return 1.0f; }

struct Leaf {
    Vec3 base;
    Vec3 dir;             // unitaria: hacia donde sale
    Vec3 side;            // de lado a lado
    float length = 0.1f;
    float width = 0.005f;
    float droop = 1.0f;   // cuanto la dobla su peso
    float twist = 0.0f;   // radianes a lo largo
    float fold = 0.25f;   // pliegue en V (fraccion de la media anchura)
    float (*profile)(float) = grassProfile;
    int segments = 4;
    bool rib = false;     // con el nervio en medio (tres vertices por fila)
    bool blunt = false;   // sin punta (rota, o un petalo)
    float ao0 = 0.4f, ao1 = 1.0f;
    float row_power = 1.25f;  // > 1: filas mas juntas hacia la punta
    float dry_tip = 0.0f;
};

class Builder {
public:
    Builder(int lod) : lod(std::clamp(lod, 0, kPlantLods - 1)) {}

    int lod;
    PlantMeshData mesh;
    std::vector<Vertex> vertices;

    // Lo minimo que mide algo de ancho en cada nivel (m): de lejos lo mas fino
    // que un pixel parpadea. Con menos piezas y mas anchas se cubre lo mismo.
    float thin(float width) const {
        constexpr std::array<float, kPlantLods> kMin = {0.0f, 0.0075f, 0.02f, 0.03f};
        return std::max(width, kMin[static_cast<std::size_t>(lod)]);
    }
    int count(int near_count, int mid_count, int far_count) const {
        return lod == 0 ? near_count : (lod == 1 ? mid_count : far_count);
    }

    int add(const Vec3& p, const Vec3& n, const Vec3& color, float ao, float u, float v, float phase, const Look& look) {
        Vertex x;
        x.p = p;
        x.n = core::normalize(n);
        x.color = color;
        x.ao = ao;
        x.u = u;
        x.v = v;
        x.phase = phase;
        x.flutter = look.flutter;
        x.translucency = look.translucency;
        x.roughness = look.roughness;
        x.tint = look.tint;
        x.drying = look.drying;
        x.material = look.material;
        vertices.push_back(x);
        return static_cast<int>(vertices.size()) - 1;
    }
    void tri(int a, int b, int c) {
        mesh.indices.push_back(static_cast<std::uint16_t>(a));
        mesh.indices.push_back(static_cast<std::uint16_t>(b));
        mesh.indices.push_back(static_cast<std::uint16_t>(c));
    }

    // Una hoja curvada. Devuelve donde acaba y hacia donde mira la punta.
    Vec3 leaf(const Leaf& l, const Look& look, float phase, Vec3* out_dir = nullptr) {
        const int segments = std::max(l.segments, 1);
        const float width = l.width;
        Vec3 point = l.base;
        Vec3 dir = core::normalize(l.dir);
        Vec3 side = core::normalize(l.side - dir * core::dot(l.side, dir));
        const auto directionAt = [&](float t) {
            return core::normalize(l.dir - kUp * (l.droop * std::pow(t, 1.5f)));
        };
        int left0 = -1, mid0 = -1, right0 = -1;
        float t0 = 0.0f;
        // El haz hacia arriba: se decide una vez para toda la hoja (si cambiara
        // de una fila a otra, la normal interpolada no valdria nada).
        const Vec3 half_way = directionAt(0.5f);
        const float face = core::cross(core::normalize(l.side - half_way * core::dot(l.side, half_way)), half_way).y < 0.0f ? -1.0f : 1.0f;
        constexpr int kSteps = 5;  // pasos de la curva por tramo
        for (int row = 0; row <= segments; ++row) {
            const float t = 1.0f - std::pow(1.0f - static_cast<float>(row) / static_cast<float>(segments), l.row_power);
            for (int k = 0; k < kSteps && row > 0; ++k) {
                const float tm = mixf(t0, t, (static_cast<float>(k) + 0.5f) / kSteps);
                point += directionAt(tm) * (l.length * (t - t0) / kSteps);
            }
            t0 = t;
            dir = directionAt(t);
            side = core::normalize(side - dir * core::dot(side, dir));
            const Vec3 s = l.twist != 0.0f ? rotated(side, dir, l.twist * t) : side;
            const Vec3 n = core::normalize(core::cross(s, dir)) * face;
            const float ao = mixf(l.ao0, l.ao1, smooth(0.0f, 0.85f, t));
            Vec3 color = core::lerp(look.base, look.tip, smooth(0.0f, 0.75f, t));
            if (l.dry_tip > 0.0f) {
                color = core::lerp(color, Vec3{0.62f, 0.53f, 0.31f}, l.dry_tip * smooth(0.62f, 1.0f, t));
            }
            const float half = 0.5f * width * l.profile(t);
            if (row == segments && !l.blunt) {
                const int tip = add(point, n, color, ao, 0.0f, 1.0f, phase, look);
                if (l.rib) {
                    tri(left0, mid0, tip);
                    tri(mid0, right0, tip);
                } else {
                    tri(left0, right0, tip);
                }
                break;
            }
            const float lift = half * l.fold;
            const int left = add(point - s * half + n * lift, n + s * l.fold, color, ao, -1.0f, t, phase, look);
            const int mid = l.rib ? add(point, n, color, ao * 0.96f, 0.0f, t, phase, look) : -1;
            const int right = add(point + s * half + n * lift, n - s * l.fold, color, ao, 1.0f, t, phase, look);
            if (row > 0) {
                if (l.rib) {
                    tri(left0, mid0, left);
                    tri(mid0, mid, left);
                    tri(mid0, right0, mid);
                    tri(right0, right, mid);
                } else {
                    tri(left0, right0, left);
                    tri(right0, right, left);
                }
            }
            left0 = left;
            mid0 = mid;
            right0 = right;
        }
        if (out_dir != nullptr) *out_dir = dir;
        return point;
    }

    // Un tallo: tubo de `sides` lados, o una tira de dos vertices por fila si
    // `sides` < 3. `bend`: hacia donde se tuerce (m) de la base a la punta.
    struct Stem {
        Vec3 base;
        Vec3 dir;
        float length = 0.3f;
        float radius0 = 0.002f, radius1 = 0.0012f;
        float droop = 0.1f;
        int segments = 3;
        int sides = 3;
        float ao0 = 0.35f, ao1 = 1.0f;
        float wobble = 0.0f;
    };
    struct Path {  // para colgarle hojas y flores
        std::array<Vec3, 13> p{};
        std::array<Vec3, 13> d{};
        Vec3 at(float t) const {
            const float f = clamp01(t) * 12.0f;
            const int i = std::min(static_cast<int>(f), 11);
            return core::lerp(p[static_cast<std::size_t>(i)], p[static_cast<std::size_t>(i) + 1], f - static_cast<float>(i));
        }
        Vec3 dirAt(float t) const {
            const float f = clamp01(t) * 12.0f;
            const int i = std::min(static_cast<int>(f), 11);
            return core::normalize(core::lerp(d[static_cast<std::size_t>(i)], d[static_cast<std::size_t>(i) + 1], f - static_cast<float>(i)));
        }
    };
    Path path(const Stem& s, Rng& rng) const {
        Path out;
        Vec3 point = s.base;
        const Vec3 swerve = aroundY(rng.next() * 2.0f * kPi) * s.wobble;
        const float turn = rng.range(0.6f, 1.6f) * kPi;
        for (int i = 0; i <= 12; ++i) {
            const float t = static_cast<float>(i) / 12.0f;
            Vec3 d = s.dir - kUp * (s.droop * std::pow(t, 1.7f)) + swerve * std::sin(turn * t);
            d = core::normalize(d);
            out.p[static_cast<std::size_t>(i)] = point;
            out.d[static_cast<std::size_t>(i)] = d;
            point += d * (s.length / 12.0f);
        }
        return out;
    }
    void stem(const Stem& s, const Path& way, const Look& look, float phase, float from = 0.0f, float to = 1.0f) {
        const int segments = std::max(s.segments, 1);
        const int sides = s.sides < 3 ? 2 : s.sides;
        std::array<int, 8> previous{};
        const Vec3 first = way.dirAt(from);
        Vec3 side = anySide(first);
        if (sides == 2) side = rotated(side, first, phase * kPi);
        for (int row = 0; row <= segments; ++row) {
            const float f = static_cast<float>(row) / static_cast<float>(segments);
            const float t = mixf(from, to, f);
            const Vec3 p = way.at(t);
            const Vec3 d = way.dirAt(t);
            side = core::normalize(side - d * core::dot(side, d));
            const Vec3 other = core::cross(d, side);
            // (Lo engordado de lejos tambien se afila: si no, parecian palos cortados.)
            const float r = std::max(mixf(s.radius0, s.radius1, t), 0.5f * thin(0.0f) * mixf(1.0f, 0.25f, t));
            const float ao = mixf(s.ao0, s.ao1, smooth(0.0f, 0.7f, t));
            const Vec3 color = core::lerp(look.base, look.tip, t);
            std::array<int, 8> ring{};
            for (int k = 0; k < sides; ++k) {
                if (sides == 2) {
                    const float u = k == 0 ? -1.0f : 1.0f;
                    ring[static_cast<std::size_t>(k)] = add(p + side * (u * r), other + side * (u * 0.7f), color, ao, u, t, phase, look);
                } else {
                    const float a = 2.0f * kPi * static_cast<float>(k) / static_cast<float>(sides);
                    const Vec3 n = side * std::cos(a) + other * std::sin(a);
                    ring[static_cast<std::size_t>(k)] = add(p + n * r, n, color, ao, -1.0f + 2.0f * static_cast<float>(k) / static_cast<float>(sides), t, phase, look);
                }
            }
            if (row > 0) {
                for (int k = 0; k < (sides == 2 ? 1 : sides); ++k) {
                    const std::size_t a = static_cast<std::size_t>(k);
                    const std::size_t b = static_cast<std::size_t>((k + 1) % sides);
                    tri(previous[a], previous[b], ring[a]);
                    tri(previous[b], ring[b], ring[a]);
                }
            }
            previous = ring;
        }
    }

    // Un huso (espiga, boton, bola): anillos de `sides` lados a lo largo de `dir`.
    void spindle(const Vec3& base, const Vec3& dir, float length, float radius, int rings, int sides, const Look& look,
                 float phase, float ao0, float ao1, float power = 0.7f) {
        const Vec3 d = core::normalize(dir);
        const Vec3 side = anySide(d);
        const Vec3 other = core::cross(d, side);
        const int bottom = add(base, -d, look.base, ao0, 0.0f, 0.0f, phase, look);
        std::array<int, 12> previous{};
        previous.fill(bottom);
        bool fan = true;
        for (int r = 1; r <= rings; ++r) {
            const float t = static_cast<float>(r) / static_cast<float>(rings + 1);
            const float w = radius * std::pow(std::sin(kPi * t), power);
            std::array<int, 12> ring{};
            for (int k = 0; k < sides; ++k) {
                const float a = 2.0f * kPi * (static_cast<float>(k) + 0.5f * static_cast<float>(r % 2)) / static_cast<float>(sides);
                const Vec3 n = side * std::cos(a) + other * std::sin(a);
                ring[static_cast<std::size_t>(k)] = add(base + d * (length * t) + n * w, n + d * ((t - 0.5f) * 1.6f * radius / std::max(length * 0.5f, 1e-4f)),
                                    core::lerp(look.base, look.tip, t), mixf(ao0, ao1, t),
                                    -1.0f + 2.0f * static_cast<float>(k) / static_cast<float>(sides), t, phase, look);
            }
            for (int k = 0; k < sides; ++k) {
                const std::size_t a = static_cast<std::size_t>(k);
                const std::size_t b = static_cast<std::size_t>((k + 1) % sides);
                tri(previous[a], ring[b], ring[a]);
                if (!fan) tri(previous[a], previous[b], ring[b]);
            }
            previous = ring;
            fan = false;
        }
        const int top = add(base + d * length, d, look.tip, ao1, 0.0f, 1.0f, phase, look);
        for (int k = 0; k < sides; ++k) {
            tri(previous[static_cast<std::size_t>(k)], previous[static_cast<std::size_t>((k + 1) % sides)], top);
        }
    }

    // Tarjeta cuadrada (dos triangulos) con sus UV: racimos y petalos lejanos.
    void card(const Vec3& center, const Vec3& right, const Vec3& up, const Vec3& n, const Look& look, float phase, float ao0, float ao1) {
        const int a = add(center - right - up, n, look.base, ao0, -1.0f, 0.0f, phase, look);
        const int b = add(center + right - up, n, look.base, ao0, 1.0f, 0.0f, phase, look);
        const int c = add(center - right + up, n, look.tip, ao1, -1.0f, 1.0f, phase, look);
        const int d = add(center + right + up, n, look.tip, ao1, 1.0f, 1.0f, phase, look);
        tri(a, b, c);
        tri(b, d, c);
    }

    // Una flor de disco y petalos (margarita, boton de oro, amapola).
    struct Flower {
        float radius = 0.013f;       // petalo entero
        float inner = 0.004f;        // donde nacen
        float petal_width = 0.004f;
        int petals = 14;
        float cup = 0.25f;           // radianes que se levantan
        float droop = 0.5f;
        int segments = 2;
        float disc = 0.005f;         // radio del centro (0 = sin el)
        float disc_height = 0.003f;
        float (*profile)(float) = petalProfile;
    };
    void flower(const Vec3& center, const Vec3& normal, const Flower& f, const Look& petal, const Look& disc, Rng& rng) {
        const Vec3 n = core::normalize(normal);
        const Vec3 x = anySide(n);
        const Vec3 y = core::cross(n, x);
        const float turn = rng.next() * 2.0f * kPi;
        const float phase = rng.next();
        if (lod >= 2) {
            // De lejos: un cono de seis lados, el centro de su color y el borde del de los petalos.
            const float r = std::max(f.radius * 1.05f, 0.0135f);
            const int c = add(center + n * (f.disc_height * 0.6f), n, f.disc > 0.0f ? core::lerp(disc.tip, petal.base, 0.25f) : petal.base, 1.0f, 0.0f, 0.6f, phase, petal);
            std::array<int, 6> ring{};
            for (int k = 0; k < 6; ++k) {
                const float a = turn + 2.0f * kPi * static_cast<float>(k) / 6.0f;
                const Vec3 out = x * std::cos(a) + y * std::sin(a);
                ring[static_cast<std::size_t>(k)] = add(center + out * r + n * (r * std::sin(f.cup) * 0.8f), n + out * 0.3f, petal.tip, 1.0f, 0.4f, 0.8f, phase, petal);
            }
            for (int k = 0; k < 6; ++k) tri(c, ring[static_cast<std::size_t>(k)], ring[static_cast<std::size_t>((k + 1) % 6)]);
            return;
        }
        const int petals = lod == 0 ? f.petals : std::max(f.petals / 2, 4);
        const float widen = static_cast<float>(f.petals) / static_cast<float>(petals);
        for (int k = 0; k < petals; ++k) {
            const float a = turn + 2.0f * kPi * (static_cast<float>(k) + rng.spread(0.18f)) / static_cast<float>(petals);
            const Vec3 out = x * std::cos(a) + y * std::sin(a);
            const float cup = f.cup + rng.spread(0.16f);
            Leaf l;
            l.base = center + out * f.inner;
            l.dir = core::normalize(out * std::cos(cup) + n * std::sin(cup));
            l.side = core::cross(n, out);
            l.length = (f.radius - f.inner) * rng.range(0.9f, 1.08f);
            l.width = f.petal_width * widen * (lod == 1 ? 1.1f : 1.0f);
            l.droop = f.droop * rng.range(0.6f, 1.4f);
            l.fold = 0.12f;
            l.profile = f.profile;
            l.segments = lod == 0 ? f.segments : 1;
            l.blunt = true;
            l.ao0 = 0.75f;
            l.row_power = 1.0f;
            leaf(l, petal, phase);
        }
        if (f.disc > 0.0f) {
            const int sides = lod == 0 ? 8 : 5;
            const int top = add(center + n * f.disc_height, n, disc.tip, 1.0f, 0.0f, 0.5f, phase, disc);
            std::array<int, 8> ring{};
            for (int k = 0; k < sides; ++k) {
                const float a = 2.0f * kPi * static_cast<float>(k) / static_cast<float>(sides);
                const Vec3 out = x * std::cos(a) + y * std::sin(a);
                ring[static_cast<std::size_t>(k)] = add(center + out * f.disc + n * (f.disc_height * 0.25f), out + n * 0.5f, disc.base, 0.85f, std::cos(a), 0.5f + 0.5f * std::sin(a), phase, disc);
            }
            for (int k = 0; k < sides; ++k) tri(top, ring[static_cast<std::size_t>(k)], ring[static_cast<std::size_t>((k + 1) % sides)]);
        }
    }

    PlantMeshData finish();
};

// --- Empaquetado ---

inline std::uint32_t pack4(float r, float g, float b, float a) {
    const auto q = [](float v) { return static_cast<std::uint32_t>(std::lround(clamp01(v) * 255.0f)); };
    return q(r) | (q(g) << 8) | (q(b) << 16) | (q(a) << 24);
}
inline std::int16_t snorm16(float v) { return static_cast<std::int16_t>(std::lround(std::clamp(v, -1.0f, 1.0f) * 32767.0f)); }

inline PlantMeshData Builder::finish() {
    float reach = 0.01f;
    float height = 0.01f;
    float radius = 0.01f;
    for (const Vertex& v : vertices) {
        reach = std::max(reach, core::length(v.p));
        height = std::max(height, v.p.y);
        radius = std::max(radius, std::sqrt(v.p.x * v.p.x + v.p.z * v.p.z));
    }
    mesh.vertices.reserve(vertices.size());
    for (const Vertex& v : vertices) {
        PlantVertex out{};
        out.px = v.p.x;
        out.py = v.p.y;
        out.pz = v.p.z;
        const Vec3 n = core::length(v.n) > 0.5f ? v.n : kUp;
        const float sum = std::abs(n.x) + std::abs(n.y) + std::abs(n.z);
        float ox = n.x / sum;
        float oz = n.z / sum;
        if (n.y < 0.0f) {
            const float wx = (1.0f - std::abs(oz)) * (ox >= 0.0f ? 1.0f : -1.0f);
            const float wz = (1.0f - std::abs(ox)) * (oz >= 0.0f ? 1.0f : -1.0f);
            ox = wx;
            oz = wz;
        }
        out.nx = snorm16(ox);
        out.ny = snorm16(oz);
        out.color = pack4(v.color.x, v.color.y, v.color.z, v.ao);
        out.u = snorm16(v.u);
        out.v = snorm16(v.v);
        // Flexibilidad: por la distancia al pie (nada en la raiz, toda en lo
        // mas alto); el mismo criterio en los tres niveles: no salta.
        const float flex = std::pow(clamp01(core::length(v.p) / reach), 1.5f);
        out.anim = pack4(flex, v.flutter, v.phase, (static_cast<float>(v.material) + 0.5f) / 255.0f);
        out.anim = (out.anim & 0x00FFFFFFu) | (static_cast<std::uint32_t>(v.material) << 24);
        out.look = pack4(v.translucency, v.roughness, v.tint, v.drying);
        mesh.vertices.push_back(out);
    }
    mesh.height = height;
    mesh.radius = radius;
    return std::move(mesh);
}

// --- Aspectos comunes ---

inline Look bladeLook(const Vec3& base, const Vec3& tip, float translucency = 0.55f) {
    Look l;
    l.material = PlantMaterial::Blade;
    l.base = base;
    l.tip = tip;
    l.translucency = translucency;
    l.roughness = 0.52f;
    l.flutter = 0.35f;
    return l;
}
inline Look stemLook(const Vec3& base, const Vec3& tip) {
    Look l;
    l.material = PlantMaterial::Stem;
    l.base = base;
    l.tip = tip;
    l.translucency = 0.28f;
    l.roughness = 0.6f;
    l.flutter = 0.0f;
    return l;
}
inline Look leafLook(PlantMaterial material, const Vec3& base, const Vec3& tip, float translucency = 0.45f, float roughness = 0.5f) {
    Look l;
    l.material = material;
    l.base = base;
    l.tip = tip;
    l.translucency = translucency;
    l.roughness = roughness;
    l.flutter = 0.45f;
    l.drying = 0.8f;
    return l;
}
inline Look petalLook(const Vec3& base, const Vec3& tip, float roughness = 0.6f) {
    Look l;
    l.material = PlantMaterial::Petal;
    l.base = base;
    l.tip = tip;
    l.translucency = 0.42f;
    l.roughness = roughness;
    l.tint = 0.0f;
    l.drying = 0.08f;
    l.flutter = 0.12f;
    return l;
}
inline Look seedLook(const Vec3& base, const Vec3& tip) {
    Look l;
    l.material = PlantMaterial::Seed;
    l.base = base;
    l.tip = tip;
    l.translucency = 0.3f;
    l.roughness = 0.75f;
    l.tint = 0.35f;
    l.drying = 0.5f;
    l.flutter = 0.06f;
    return l;
}
inline Look discLook(const Vec3& base, const Vec3& tip) {
    Look l = petalLook(base, tip, 0.8f);
    l.material = PlantMaterial::Disc;
    l.translucency = 0.1f;
    return l;
}

// Una mata de hojas de hierba que se abren desde el centro.
struct Tuft {
    int blades = 20;       // de cerca
    int emitted = 20;      // las de este nivel (las primeras: el reparto en espiral es parejo)
    float crown = 0.025f;  // radio del pie
    float length0 = 0.1f, length1 = 0.2f;
    float width = 0.004f;
    float tilt0 = 0.15f, tilt1 = 0.9f;  // radianes desde la vertical: las del centro y las de fuera
    float droop0 = 0.6f, droop1 = 1.8f;
    int segments = 4;
    float broken = 0.0f;   // proporcion de hojas rotas
    float ao0 = 0.35f;
    float dry_tip = 0.35f;
};
inline void tuft(Builder& b, Rng& rng, const Tuft& t, const Look& look) {
    const float turn = rng.next() * 2.0f * kPi;
    const float widen = std::sqrt(static_cast<float>(t.blades) / static_cast<float>(std::max(t.emitted, 1)));
    for (int i = 0; i < t.blades; ++i) {
        const float out = std::sqrt((static_cast<float>(i) + 0.5f) / static_cast<float>(t.blades));
        const float yaw = turn + static_cast<float>((i * 7) % std::max(t.blades, 1)) * kGolden + rng.spread(0.35f);
        const float r = rng.next();
        const float tilt = mixf(t.tilt0, t.tilt1, out) * rng.range(0.7f, 1.25f);
        const float length = mixf(t.length0, t.length1, r) * mixf(1.1f, 0.85f, out);
        const float droop = mixf(t.droop0, t.droop1, out) * rng.range(0.7f, 1.35f);
        const float twist = rng.spread(1.5f);
        const float phase = rng.next();
        const float tone = rng.range(0.86f, 1.12f);
        const float side_turn = rng.spread(0.9f);
        const bool broken = rng.next() < t.broken;
        const float wide = rng.range(0.75f, 1.25f);
        if (i >= t.emitted) continue;
        Leaf l;
        l.base = aroundY(yaw) * (t.crown * out);
        l.dir = tilted(yaw, tilt);
        l.side = aroundY(yaw + kPi * 0.5f + side_turn);
        l.length = broken ? length * 0.62f : length;
        l.width = b.thin(t.width * wide * widen);
        l.droop = droop;
        l.twist = twist;
        l.fold = b.lod == 0 ? 0.3f : 0.15f;
        l.profile = broken ? brokenProfile : grassProfile;
        l.blunt = broken;
        l.segments = t.segments;
        l.row_power = 1.0f;
        l.ao0 = t.ao0;
        l.dry_tip = t.dry_tip * rng.next();
        Look own = look;
        own.base = own.base * tone;
        own.tip = own.tip * tone;
        b.leaf(l, own, phase);
    }
}

// Una espiga al final de un tallo. 0 cerrada, 1 panicula abierta, 2 plumero.
inline void seedHead(Builder& b, Rng& rng, int style, const Builder::Path& way, float from, float length, const Look& look) {
    const Vec3 base = way.at(from);
    const Vec3 dir = way.dirAt(from);
    const float phase = rng.next();
    if (b.lod >= 2) {
        Leaf l;
        l.base = base;
        l.dir = way.dirAt(1.0f);
        l.side = rotated(anySide(l.dir), l.dir, phase * kPi);
        l.length = length;
        l.width = style == 1 ? 0.034f : 0.022f;
        l.droop = 0.4f;
        l.profile = lanceProfile;
        l.segments = 2;
        l.ao0 = 0.9f;
        l.fold = 0.0f;
        b.leaf(l, look, phase);
        return;
    }
    if (style == 0) {
        b.spindle(base, way.dirAt(1.0f), length, b.lod == 0 ? 0.0046f : 0.0062f, b.lod == 0 ? 4 : 2, b.lod == 0 ? 5 : 3, look, phase, 0.8f, 1.0f, 0.45f);
        const int awns = b.count(14, 4, 0);
        for (int i = 0; i < awns; ++i) {
            const float t = (static_cast<float>(i) + rng.next()) / static_cast<float>(awns);
            const float yaw = static_cast<float>(i) * kGolden;
            const Vec3 d = way.dirAt(1.0f);
            const Vec3 x = anySide(d);
            const Vec3 out = x * std::cos(yaw) + core::cross(d, x) * std::sin(yaw);
            Leaf l;
            l.base = base + d * (length * t * 0.92f) + out * 0.003f;
            l.dir = core::normalize(d + out * 0.55f);
            l.side = core::cross(d, out);
            l.length = rng.range(0.014f, 0.026f);
            l.width = b.thin(0.0011f);
            l.droop = 0.1f;
            l.segments = 1;
            l.ao0 = 0.95f;
            l.fold = 0.0f;
            b.leaf(l, look, phase);
        }
        return;
    }
    const int branches = style == 1 ? b.count(15, 7, 0) : b.count(20, 8, 0);
    for (int i = 0; i < branches; ++i) {
        const float t = (static_cast<float>(i) + 0.4f) / static_cast<float>(branches);
        const float yaw = static_cast<float>(i) * kGolden + rng.spread(0.4f);
        const Vec3 p = core::lerp(base, base + dir * length, t);
        const Vec3 d = way.dirAt(1.0f);
        const Vec3 x = anySide(d);
        const Vec3 out = core::normalize(x * std::cos(yaw) + core::cross(d, x) * std::sin(yaw));
        if (style == 1) {
            // Panicula: ramitas finas con un par de espiguillas que cuelgan.
            const float reach = length * mixf(0.42f, 0.12f, t) * rng.range(0.7f, 1.2f);
            Leaf twig;
            twig.base = p;
            twig.dir = core::normalize(out + d * 0.75f);
            twig.side = core::cross(d, out);
            twig.length = reach;
            twig.width = b.thin(0.0009f);
            twig.droop = 0.9f;
            twig.segments = b.lod == 0 ? 2 : 1;
            twig.blunt = true;
            twig.profile = ribbonProfile;
            twig.ao0 = 0.9f;
            twig.fold = 0.0f;
            Vec3 end_dir = twig.dir;
            const Vec3 end = b.leaf(twig, look, phase, &end_dir);
            const int grains = b.count(3, 1, 0);
            for (int g = 0; g < grains; ++g) {
                Leaf grain;
                grain.base = core::lerp(p, end, 1.0f - 0.28f * static_cast<float>(g));
                grain.dir = core::normalize(end_dir + aroundY(yaw + static_cast<float>(g) * 2.1f) * 0.45f - kUp * 0.3f);
                grain.side = core::normalize(core::cross(grain.dir, aroundY(yaw * 1.7f + static_cast<float>(g))));
                grain.length = b.lod == 0 ? rng.range(0.007f, 0.011f) : 0.018f;
                grain.width = b.lod == 0 ? 0.0032f : 0.0085f;
                grain.droop = 0.3f;
                grain.profile = lanceProfile;
                grain.segments = 2;
                grain.ao0 = 0.95f;
                b.leaf(grain, look, phase);
            }
        } else {
            // Plumero: barbas largas y suaves que caen hacia un lado.
            Leaf plume;
            plume.base = p;
            plume.dir = core::normalize(d + out * 0.35f);
            plume.side = core::cross(d, out);
            plume.length = length * rng.range(0.3f, 0.5f);
            plume.width = b.thin(0.0016f);
            plume.droop = 0.9f;
            plume.segments = b.lod == 0 ? 3 : 2;
            plume.ao0 = 0.9f;
            plume.fold = 0.0f;
            b.leaf(plume, look, phase);
        }
    }
}

}  // namespace cramion::asset::plants

#endif  // CRAMION_ASSET_PLANT_BUILDER_H
