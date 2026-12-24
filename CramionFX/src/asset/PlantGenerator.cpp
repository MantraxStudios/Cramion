#include "CramionFX/asset/PlantGenerator.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace cramion::asset {

namespace {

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

float mixf(float a, float b, float t) { return a + (b - a) * t; }
float clamp01(float v) { return std::clamp(v, 0.0f, 1.0f); }
float smooth(float a, float b, float v) {
    const float t = clamp01((v - a) / (b - a));
    return t * t * (3.0f - 2.0f * t);
}
Vec3 aroundY(float angle) { return Vec3{std::cos(angle), 0.0f, std::sin(angle)}; }
// Direccion que sale hacia `yaw` con `tilt` radianes desde la vertical.
Vec3 tilted(float yaw, float tilt) {
    const float s = std::sin(tilt);
    return Vec3{std::cos(yaw) * s, std::cos(tilt), std::sin(yaw) * s};
}
Vec3 rotated(const Vec3& v, const Vec3& axis, float angle) {  // Rodrigues, eje unitario
    const float c = std::cos(angle);
    const float s = std::sin(angle);
    return v * c + core::cross(axis, v) * s + axis * (core::dot(axis, v) * (1.0f - c));
}
Vec3 anySide(const Vec3& d) {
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

float grassProfile(float t) {
    return (0.62f + 0.38f * smooth(0.0f, 0.2f, t)) * std::pow(std::max(1.0f - t, 0.0f), 0.72f);
}
float brokenProfile(float t) { return 0.7f + 0.3f * smooth(0.0f, 0.2f, t) - 0.25f * t; }
float lanceProfile(float t) { return std::pow(std::sin(kPi * std::pow(clamp01(t), 0.72f)), 0.95f); }
float ovateProfile(float t) { return std::pow(std::sin(kPi * std::pow(clamp01(t), 0.62f)), 0.8f); }
// Peciolo estrecho y luego la hoja.
float petioleOvate(float t) {
    const float s = (t - 0.3f) / 0.7f;
    return s <= 0.0f ? 0.13f : std::max(0.13f * (1.0f - s), std::pow(std::sin(kPi * std::pow(s, 0.68f)), 0.85f));
}
float spoonProfile(float t) {
    return std::max(0.2f * (1.0f - t), std::pow(std::sin(kPi * std::pow(clamp01(t), 1.7f)), 0.9f));
}
float petalProfile(float t) { return std::pow(std::sin(kPi * std::pow(clamp01(t * 0.93f + 0.02f), 1.35f)), 0.6f); }
float ribbonProfile(float) { return 1.0f; }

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
        constexpr std::array<float, 3> kMin = {0.0f, 0.0075f, 0.02f};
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
        if (lod == 2) {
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

std::uint32_t pack4(float r, float g, float b, float a) {
    const auto q = [](float v) { return static_cast<std::uint32_t>(std::lround(clamp01(v) * 255.0f)); };
    return q(r) | (q(g) << 8) | (q(b) << 16) | (q(a) << 24);
}
std::int16_t snorm16(float v) { return static_cast<std::int16_t>(std::lround(std::clamp(v, -1.0f, 1.0f) * 32767.0f)); }

PlantMeshData Builder::finish() {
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

Look bladeLook(const Vec3& base, const Vec3& tip, float translucency = 0.55f) {
    Look l;
    l.material = PlantMaterial::Blade;
    l.base = base;
    l.tip = tip;
    l.translucency = translucency;
    l.roughness = 0.52f;
    l.flutter = 0.35f;
    return l;
}
Look stemLook(const Vec3& base, const Vec3& tip) {
    Look l;
    l.material = PlantMaterial::Stem;
    l.base = base;
    l.tip = tip;
    l.translucency = 0.28f;
    l.roughness = 0.6f;
    l.flutter = 0.0f;
    return l;
}
Look leafLook(PlantMaterial material, const Vec3& base, const Vec3& tip, float translucency = 0.45f, float roughness = 0.5f) {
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
Look petalLook(const Vec3& base, const Vec3& tip, float roughness = 0.6f) {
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
Look seedLook(const Vec3& base, const Vec3& tip) {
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
Look discLook(const Vec3& base, const Vec3& tip) {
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
void tuft(Builder& b, Rng& rng, const Tuft& t, const Look& look) {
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
void seedHead(Builder& b, Rng& rng, int style, const Builder::Path& way, float from, float length, const Look& look) {
    const Vec3 base = way.at(from);
    const Vec3 dir = way.dirAt(from);
    const float phase = rng.next();
    if (b.lod == 2) {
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

// --- Los tipos ---

void shortGrass(Builder& b, Rng& rng, int variant) {
    Tuft t;
    t.blades = 30;
    t.emitted = b.count(30, 13, 6);
    t.crown = 0.03f;
    t.length0 = 0.07f + 0.02f * static_cast<float>(variant);
    t.length1 = 0.17f + 0.03f * static_cast<float>(variant);
    t.width = 0.0034f;
    t.tilt0 = 0.12f;
    t.tilt1 = 0.95f;
    t.droop0 = 0.5f;
    t.droop1 = 1.7f;
    t.segments = b.count(6, 3, 2);
    t.broken = 0.12f;
    tuft(b, rng, t, bladeLook({0.27f, 0.36f, 0.14f}, {0.42f, 0.53f, 0.22f}));
}

void tallGrass(Builder& b, Rng& rng, int variant) {
    Tuft t;
    t.blades = 22;
    t.emitted = b.count(22, 10, 4);
    t.crown = 0.035f;
    t.length0 = 0.28f;
    t.length1 = 0.58f;
    t.width = variant == 2 ? 0.0042f : 0.0062f;
    t.tilt0 = 0.08f;
    t.tilt1 = 0.62f;
    t.droop0 = 0.7f;
    t.droop1 = 1.9f;
    t.segments = b.count(8, 4, 2);
    t.broken = 0.08f;
    t.ao0 = 0.25f;
    tuft(b, rng, t, bladeLook({0.27f, 0.35f, 0.14f}, {0.45f, 0.53f, 0.24f}));

    const Look cane = stemLook({0.42f, 0.45f, 0.22f}, {0.61f, 0.58f, 0.36f});
    const Look head = seedLook(variant == 0 ? Vec3{0.56f, 0.52f, 0.33f} : (variant == 1 ? Vec3{0.46f, 0.42f, 0.28f} : Vec3{0.65f, 0.62f, 0.46f}),
                               variant == 0 ? Vec3{0.69f, 0.65f, 0.45f} : (variant == 1 ? Vec3{0.57f, 0.53f, 0.37f} : Vec3{0.77f, 0.745f, 0.60f}));
    const int stems = 7;
    const int emitted = b.count(7, 4, 3);
    const float turn = rng.next() * 6.28f;
    for (int i = 0; i < stems; ++i) {
        const float yaw = turn + static_cast<float>(i) * kGolden;
        Builder::Stem s;
        s.base = aroundY(yaw) * rng.range(0.004f, 0.03f);
        s.dir = tilted(yaw, rng.range(0.03f, 0.22f));
        s.length = rng.range(0.66f, 0.98f);
        s.radius0 = 0.0014f;
        s.radius1 = 0.0008f;
        s.droop = rng.range(0.05f, 0.32f);
        s.wobble = 0.05f;
        s.segments = b.count(5, 3, 2);
        s.sides = b.count(3, 2, 2);
        s.ao0 = 0.3f;
        const Builder::Path way = b.path(s, rng);
        const float phase = rng.next();
        const float head_length = (variant == 1 ? 0.17f : (variant == 2 ? 0.15f : 0.075f)) * rng.range(0.8f, 1.2f);
        Rng own(rng.state ^ 0x9E37u);
        if (i >= emitted) continue;
        const float from = 1.0f - (variant == 0 ? 0.0f : 0.5f * head_length / s.length);
        b.stem(s, way, cane, phase, 0.0f, 1.0f);
        seedHead(b, own, variant, way, from, head_length, head);
        if (b.lod == 0 && i < 4) {  // una hoja que sale del tallo
            Leaf l;
            const float at = own.range(0.25f, 0.5f);
            l.base = way.at(at);
            l.dir = tilted(yaw + own.spread(2.0f), 0.45f);
            l.side = core::normalize(core::cross(l.dir, kUp));
            l.length = own.range(0.12f, 0.22f);
            l.width = 0.0048f;
            l.droop = 1.6f;
            l.segments = 4;
            l.ao0 = 0.7f;
            b.leaf(l, bladeLook({0.36f, 0.43f, 0.18f}, {0.55f, 0.55f, 0.29f}), phase);
        }
    }
}

void dryTussock(Builder& b, Rng& rng, int variant) {
    Look straw = bladeLook({0.45f, 0.41f, 0.25f}, {0.665f, 0.625f, 0.425f}, 0.45f);
    straw.tint = 0.35f;
    straw.drying = 0.1f;
    Tuft t;
    t.blades = 54;
    t.emitted = b.count(54, 22, 8);
    t.crown = 0.05f;
    t.length0 = 0.2f + 0.05f * static_cast<float>(variant);
    t.length1 = 0.42f + 0.06f * static_cast<float>(variant);
    t.width = 0.0031f;
    t.tilt0 = 0.05f;
    t.tilt1 = 0.95f;
    t.droop0 = 0.8f;
    t.droop1 = 2.6f;
    t.segments = b.count(8, 4, 2);
    t.broken = 0.22f;
    t.ao0 = 0.25f;
    t.dry_tip = 0.0f;
    tuft(b, rng, t, straw);
    // Lo verde que rebrota en el centro.
    Tuft young;
    young.blades = 12;
    young.emitted = b.count(12, 4, 1);
    young.crown = 0.025f;
    young.length0 = 0.12f;
    young.length1 = 0.27f;
    young.width = 0.0036f;
    young.tilt0 = 0.05f;
    young.tilt1 = 0.4f;
    young.droop0 = 0.4f;
    young.droop1 = 1.0f;
    young.segments = b.count(4, 3, 2);
    tuft(b, rng, young, bladeLook({0.31f, 0.37f, 0.16f}, {0.49f, 0.52f, 0.25f}));
}

void clover(Builder& b, Rng& rng, int variant) {
    Look leaflet = leafLook(PlantMaterial::Clover, {0.25f, 0.38f, 0.15f}, {0.31f, 0.46f, 0.19f}, 0.45f, 0.55f);
    leaflet.flutter = 0.2f;
    const Look petiole = stemLook({0.33f, 0.40f, 0.18f}, {0.38f, 0.47f, 0.21f});
    const int leaves = 34;
    const int emitted = b.count(34, 17, 8);
    const float widen = b.lod == 0 ? 1.0f : (b.lod == 1 ? 1.35f : 1.9f);
    const float turn = rng.next() * 6.28f;
    for (int i = 0; i < leaves; ++i) {
        const float out = std::sqrt((static_cast<float>(i) + 0.4f) / static_cast<float>(leaves));
        const float yaw = turn + static_cast<float>((i * 11) % leaves) * kGolden;
        const Vec3 foot = aroundY(yaw) * (0.15f * out);
        const float rise = rng.range(0.055f, 0.125f) * mixf(1.15f, 0.7f, out);
        const Vec3 lean = tilted(yaw + rng.spread(1.2f), rng.range(0.05f, 0.45f));
        const Vec3 crown = foot + lean * rise;
        const float size = rng.range(0.0135f, 0.0215f) * widen;
        const Vec3 n = core::normalize(kUp + aroundY(rng.next() * 6.28f) * rng.range(0.05f, 0.45f));
        const float spin = rng.next() * 6.28f;
        const float phase = rng.next();
        const float tone = rng.range(0.85f, 1.12f);
        if (i >= emitted) continue;
        if (b.lod == 0) {
            Builder::Stem s;
            s.base = foot;
            s.dir = lean;
            s.length = rise;
            s.radius0 = s.radius1 = 0.0007f;
            s.droop = 0.0f;
            s.segments = 1;
            s.sides = 2;
            Rng own(static_cast<std::uint32_t>(i) + 71u);
            b.stem(s, b.path(s, own), petiole, phase);
        }
        Look own = leaflet;
        own.base = own.base * tone;
        own.tip = own.tip * tone;
        const Vec3 x = anySide(n);
        const Vec3 y = core::cross(n, x);
        if (b.lod == 2) {
            const Vec3 r = (x * std::cos(spin) + y * std::sin(spin)) * (size * 1.05f);
            const Vec3 q = (y * std::cos(spin) - x * std::sin(spin)) * (size * 1.05f);
            Look far_look = own;
            far_look.material = PlantMaterial::Leaf;
            b.card(crown, r, q, n, far_look, phase, 0.8f, 0.95f);
            continue;
        }
        for (int k = 0; k < 3; ++k) {
            const float a = spin + static_cast<float>(k) * (2.0f * kPi / 3.0f);
            const Vec3 out_dir = x * std::cos(a) + y * std::sin(a);
            Leaf l;
            l.base = crown;
            l.dir = core::normalize(out_dir + n * 0.12f);
            l.side = core::cross(n, out_dir);
            l.length = size;
            l.width = size * 0.98f;
            l.droop = 0.35f;
            l.fold = 0.22f;
            l.profile = [](float t) { return 0.12f + 0.88f * std::pow(std::sin(kPi * std::pow(clamp01(t * 0.86f), 1.05f)), 0.75f); };
            l.segments = b.lod == 0 ? 3 : 1;
            l.rib = b.lod == 0;
            l.blunt = true;
            l.ao0 = 0.7f;
            l.row_power = 1.0f;
            b.leaf(l, own, phase);
        }
    }
    // Cabezuelas: blancas, rosadas o ninguna.
    if (variant == 2) return;
    const Look bloom = variant == 0 ? petalLook({0.66f, 0.62f, 0.50f}, {0.86f, 0.84f, 0.78f}) : petalLook({0.60f, 0.42f, 0.47f}, {0.74f, 0.53f, 0.60f});
    const int heads = b.count(3, 2, 1);
    for (int i = 0; i < heads; ++i) {
        const float yaw = turn + 1.3f + static_cast<float>(i) * kGolden;
        Builder::Stem s;
        s.base = aroundY(yaw) * (0.03f + 0.03f * static_cast<float>(i));
        s.dir = tilted(yaw, rng.range(0.05f, 0.3f));
        s.length = rng.range(0.13f, 0.18f);
        s.radius0 = 0.0011f;
        s.radius1 = 0.0009f;
        s.segments = b.count(3, 2, 1);
        s.sides = b.count(3, 2, 2);
        const Builder::Path way = b.path(s, rng);
        const float phase = rng.next();
        b.stem(s, way, petiole, phase);
        const Vec3 center = way.at(1.0f);
        const float r = 0.0095f;
        if (b.lod > 0) {
            b.spindle(center - kUp * (r * 0.8f), kUp, r * 1.9f, r * (b.lod == 2 ? 1.35f : 1.05f), 1, 5, bloom, phase, 0.65f, 1.0f, 0.5f);
            continue;
        }
        b.spindle(center - kUp * (r * 0.6f), kUp, r * 1.2f, r * 0.6f, 2, 6, bloom, phase, 0.45f, 0.7f, 0.5f);
        const int florets = 34;
        for (int k = 0; k < florets; ++k) {
            const float h = 1.0f - 1.55f * (static_cast<float>(k) + 0.5f) / static_cast<float>(florets);
            const float around = static_cast<float>(k) * kGolden;
            const float ring = std::sqrt(std::max(1.0f - h * h, 0.0f));
            const Vec3 d = core::normalize(Vec3{std::cos(around) * ring, h, std::sin(around) * ring});
            Leaf l;
            l.base = center + d * (r * 0.4f);
            l.dir = core::normalize(d + kUp * 0.35f);
            l.side = core::normalize(core::cross(d, Vec3{0.31f, 0.2f, 0.9f}));
            l.length = r * 0.95f;
            l.width = 0.0030f;
            l.droop = 0.2f;
            l.segments = 1;
            l.ao0 = 0.6f;
            l.profile = lanceProfile;
            l.blunt = false;
            l.segments = 2;
            b.leaf(l, bloom, phase);
        }
    }
}

void broadleaf(Builder& b, Rng& rng, int variant) {
    Look look = leafLook(PlantMaterial::Leaf, {0.30f, 0.38f, 0.16f}, {0.36f, 0.48f, 0.20f}, 0.42f, 0.5f);
    look.flutter = 0.2f;
    const int leaves = 11;
    const int emitted = b.count(11, 8, 5);
    const float turn = rng.next() * 6.28f;
    const float size = variant == 1 ? 1.25f : 1.0f;
    for (int i = 0; i < leaves; ++i) {
        const float out = static_cast<float>(i) / static_cast<float>(leaves - 1);  // 0 fuera, 1 dentro
        const float yaw = turn + static_cast<float>(i) * kGolden;
        const float tilt = mixf(1.32f, 0.5f, out) + rng.spread(0.14f);
        const float length = mixf(0.21f, 0.11f, out) * size * rng.range(0.85f, 1.15f);
        const float width = length * (variant == 2 ? 0.26f : 0.40f) * rng.range(0.85f, 1.15f);
        const float phase = rng.next();
        const float tone = rng.range(0.82f, 1.12f);
        const float side_turn = rng.spread(0.5f);
        const float droop = rng.range(0.35f, 0.85f);
        const float worn = rng.next();
        if (i >= emitted) continue;
        Leaf l;
        l.base = aroundY(yaw) * 0.008f + kUp * (0.004f + 0.012f * out);
        l.dir = tilted(yaw, tilt);
        l.side = rotated(aroundY(yaw + kPi * 0.5f), l.dir, side_turn);
        l.length = length;
        l.width = width * (b.lod == 2 ? 1.25f : 1.0f);
        l.droop = droop;
        l.twist = side_turn * 0.6f;
        l.fold = 0.3f;
        l.profile = petioleOvate;
        l.segments = b.count(8, 5, 3);
        l.rib = b.lod == 0;
        l.ao0 = 0.4f;
        l.ao1 = mixf(0.85f, 1.0f, out);
        l.row_power = 1.0f;
        l.dry_tip = worn > 0.72f ? (worn - 0.72f) * 2.8f : 0.0f;
        Look own = look;
        own.base = own.base * tone;
        own.tip = own.tip * tone;
        b.leaf(l, own, phase);
    }
    const Look scape = stemLook({0.36f, 0.42f, 0.20f}, {0.45f, 0.46f, 0.25f});
    const Look spike = seedLook({0.34f, 0.29f, 0.18f}, {0.45f, 0.36f, 0.24f});
    const int stems = b.count(4, 3, 2);
    for (int i = 0; i < 4; ++i) {
        const float yaw = turn + 0.9f + static_cast<float>(i) * kGolden;
        Builder::Stem s;
        s.base = aroundY(yaw) * 0.006f;
        s.dir = tilted(yaw, rng.range(0.08f, 0.35f));
        s.length = rng.range(0.17f, 0.31f) * size;
        s.radius0 = 0.0013f;
        s.radius1 = 0.0011f;
        s.droop = -0.12f;  // se endereza
        s.wobble = 0.05f;
        s.segments = b.count(4, 2, 1);
        s.sides = b.count(3, 2, 2);
        const Builder::Path way = b.path(s, rng);
        const float phase = rng.next();
        const float head = rng.range(0.045f, 0.085f);
        if (i >= stems) continue;
        b.stem(s, way, scape, phase);
        b.spindle(way.at(1.0f), way.dirAt(1.0f), head, b.lod == 0 ? 0.0036f : b.thin(0.0072f) * 0.5f, b.count(4, 2, 1), b.count(6, 3, 3), spike, phase, 0.85f, 1.0f, 0.35f);
    }
}

void fern(Builder& b, Rng& rng, int variant) {
    Look green = leafLook(PlantMaterial::Frond, {0.23f, 0.34f, 0.12f}, {0.35f, 0.46f, 0.18f}, 0.42f, 0.62f);
    green.flutter = 0.25f;
    const Look rachis = stemLook({0.33f, 0.27f, 0.14f}, {0.40f, 0.45f, 0.20f});
    const int fronds = 11;
    const int emitted = b.count(11, 9, 7);
    const float turn = rng.next() * 6.28f;
    const float size = 0.86f + 0.14f * static_cast<float>(variant);
    for (int i = 0; i < fronds; ++i) {
        const float yaw = turn + static_cast<float>(i) * kGolden;
        const float young = rng.next();
        Builder::Stem s;
        s.base = aroundY(yaw) * 0.022f;
        s.dir = tilted(yaw, mixf(0.92f, 0.3f, young) + rng.spread(0.1f));
        s.length = rng.range(0.46f, 0.74f) * size;
        s.radius0 = 0.0023f;
        s.radius1 = 0.0007f;
        s.droop = rng.range(0.75f, 1.35f) * mixf(1.0f, 0.6f, young);
        s.wobble = 0.08f;
        s.segments = b.count(6, 4, 3);
        s.sides = b.count(3, 2, 2);
        s.ao0 = 0.3f;
        const Builder::Path way = b.path(s, rng);
        const float phase = rng.next();
        const float tone = rng.range(0.85f, 1.12f);
        const bool dead = rng.next() < 0.16f;
        const float roll = rng.spread(0.35f);
        if (i >= emitted) continue;
        Look own = green;
        own.base = (dead ? Vec3{0.37f, 0.30f, 0.17f} : own.base) * tone;
        own.tip = (dead ? Vec3{0.51f, 0.42f, 0.26f} : own.tip) * tone;
        const Vec3 across0 = rotated(aroundY(yaw + kPi * 0.5f), s.dir, roll);
        const float widest = 0.24f * s.length;
        const auto pinnaLength = [&](float t) {  // t: 0 donde empieza la hoja, 1 en la punta
            return widest * std::pow(std::sin(kPi * std::pow(clamp01(t * 0.97f + 0.03f), 0.55f)), 0.8f);
        };
        constexpr float kFrom = 0.2f;  // el pie, sin pinnas
        if (b.lod == 2) {
            // De lejos, la fronda entera en una tira con las pinnas recortadas.
            Look card = own;
            card.material = PlantMaterial::FrondCard;
            int left0 = -1, right0 = -1;
            constexpr int kRows = 4;
            for (int r = 0; r <= kRows; ++r) {
                const float f = static_cast<float>(r) / kRows;
                const float t = mixf(kFrom, 1.0f, f);
                const Vec3 p = way.at(t);
                const Vec3 d = way.dirAt(t);
                const Vec3 x = core::normalize(across0 - d * core::dot(across0, d));
                Vec3 n = core::cross(x, d);
                if (n.y < 0.0f) n = -n;
                const float half = widest * std::pow(std::sin(kPi * std::pow(clamp01(f * 0.9f + 0.08f), 0.55f)), 0.7f) * 1.05f;
                const Vec3 c = core::lerp(card.base, card.tip, f);
                const float ao = mixf(0.6f, 1.0f, f);
                const int left = b.add(p - x * half - n * (half * 0.25f), n - x * 0.25f, c, ao, -1.0f, f, phase, card);
                const int right = b.add(p + x * half - n * (half * 0.25f), n + x * 0.25f, c, ao, 1.0f, f, phase, card);
                if (r > 0) {
                    b.tri(left0, right0, left);
                    b.tri(right0, right, left);
                }
                left0 = left;
                right0 = right;
            }
            continue;
        }
        b.stem(s, way, rachis, phase);
        const int pairs = b.count(19, 11, 0);
        for (int k = 0; k < pairs; ++k) {
            const float f = (static_cast<float>(k) + 0.5f) / static_cast<float>(pairs);
            const float t = mixf(kFrom, 0.985f, f);
            const Vec3 p = way.at(t);
            const Vec3 d = way.dirAt(t);
            const Vec3 x = core::normalize(across0 - d * core::dot(across0, d));
            Vec3 n = core::cross(x, d);
            if (n.y < 0.0f) n = -n;
            const float length = pinnaLength(f);
            for (int side = -1; side <= 1; side += 2) {
                const Vec3 out = x * static_cast<float>(side);
                Leaf l;
                l.base = p;
                l.dir = core::normalize(out + d * mixf(0.18f, 0.7f, f) + n * 0.12f);
                l.side = core::normalize(core::cross(n, l.dir));
                l.length = length;
                l.width = std::max(s.length * (1.0f - kFrom) / static_cast<float>(pairs) * 0.98f, b.thin(0.003f)) * mixf(1.0f, 0.55f, f);
                l.droop = 0.4f;
                l.fold = 0.12f;
                l.profile = [](float u) { return std::pow(std::max(1.0f - u, 0.0f), 0.55f) * (0.75f + 0.25f * smooth(0.0f, 0.12f, u)); };
                l.segments = b.lod == 0 ? 3 : 1;
                l.ao0 = mixf(0.55f, 0.85f, f);
                l.ao1 = mixf(0.85f, 1.0f, f);
                l.row_power = 1.0f;
                Look leaf_look = own;
                leaf_look.base = core::lerp(own.base, own.tip, f * 0.6f);
                leaf_look.tip = core::lerp(own.base, own.tip, 0.35f + 0.65f * f);
                b.leaf(l, leaf_look, phase);
            }
        }
    }
}

void rush(Builder& b, Rng& rng, int variant) {
    Look cane = stemLook({0.28f, 0.36f, 0.17f}, {0.42f, 0.49f, 0.24f});
    cane.translucency = 0.3f;
    cane.roughness = 0.45f;
    const Look seed = seedLook({0.36f, 0.26f, 0.15f}, {0.50f, 0.37f, 0.22f});
    const int stems = 46;
    const int emitted = b.count(46, 20, 8);
    const float widen = std::sqrt(static_cast<float>(stems) / static_cast<float>(emitted));
    const float turn = rng.next() * 6.28f;
    for (int i = 0; i < stems; ++i) {
        const float out = std::sqrt((static_cast<float>(i) + 0.5f) / static_cast<float>(stems));
        const float yaw = turn + static_cast<float>((i * 17) % stems) * kGolden;
        Builder::Stem s;
        s.base = aroundY(yaw) * (0.06f * out);
        s.dir = tilted(yaw, 0.03f + 0.34f * out * rng.range(0.5f, 1.2f));
        s.length = rng.range(0.42f, 0.78f) * (1.0f + 0.1f * static_cast<float>(variant)) * mixf(1.08f, 0.8f, out);
        s.radius0 = 0.0015f * (b.lod == 0 ? 1.0f : widen);
        s.radius1 = 0.0006f * (b.lod == 0 ? 1.0f : widen);
        s.droop = rng.range(0.0f, 0.3f);
        s.wobble = 0.03f;
        s.segments = b.count(4, 2, 1);
        s.sides = b.count(3, 2, 2);
        s.ao0 = 0.38f;
        const Builder::Path way = b.path(s, rng);
        const float phase = rng.next();
        const float tone = rng.range(0.82f, 1.14f);
        const bool dry = rng.next() < 0.12f;
        const bool flowers = rng.next() < 0.4f;
        const float at = rng.range(0.74f, 0.86f);
        if (i >= emitted) continue;
        Look own = cane;
        own.base = (dry ? Vec3{0.44f, 0.39f, 0.24f} : own.base) * tone;
        own.tip = (dry ? Vec3{0.60f, 0.55f, 0.37f} : own.tip) * tone;
        b.stem(s, way, own, phase);
        if (!flowers || b.lod == 2) continue;
        const int grains = b.count(6, 1, 0);
        for (int g = 0; g < grains; ++g) {
            const Vec3 d = way.dirAt(at);
            Leaf l;
            l.base = way.at(at);
            l.dir = core::normalize(d * 0.6f + aroundY(yaw + static_cast<float>(g) * 1.3f + phase * 6.0f) * 0.7f);
            l.side = anySide(l.dir);
            l.length = b.lod == 0 ? 0.017f : 0.026f;
            l.width = b.lod == 0 ? 0.0038f : 0.011f;
            l.droop = 0.2f;
            l.profile = lanceProfile;
            l.segments = 2;
            l.ao0 = 0.85f;
            b.leaf(l, seed, phase);
        }
    }
}

void cattail(Builder& b, Rng& rng, int variant) {
    const Look strap = bladeLook({0.34f, 0.42f, 0.20f}, {0.43f, 0.51f, 0.27f}, 0.4f);
    const int leaves = 11;
    const int emitted = b.count(11, 8, 5);
    const float turn = rng.next() * 6.28f;
    const float size = 0.88f + 0.12f * static_cast<float>(variant);
    for (int i = 0; i < leaves; ++i) {
        const float yaw = turn + static_cast<float>(i) * kGolden;
        Leaf l;
        l.base = aroundY(yaw) * rng.range(0.01f, 0.05f);
        l.dir = tilted(yaw, rng.range(0.04f, 0.3f));
        l.side = aroundY(yaw + kPi * 0.5f + rng.spread(1.2f));
        l.length = rng.range(0.95f, 1.55f) * size;
        l.width = b.thin(rng.range(0.011f, 0.016f)) * (b.lod == 2 ? 1.3f : 1.0f);
        l.droop = rng.range(0.15f, 1.15f);
        l.twist = rng.spread(2.4f);
        l.fold = 0.2f;
        l.profile = [](float t) { return 0.8f + 0.2f * smooth(0.0f, 0.2f, t) - 0.62f * std::pow(t, 5.0f); };
        l.segments = b.count(8, 5, 3);
        l.ao0 = 0.3f;
        l.row_power = 1.0f;
        l.dry_tip = rng.range(0.1f, 0.7f);
        const float phase = rng.next();
        const float tone = rng.range(0.86f, 1.12f);
        if (i >= emitted) continue;
        Look own = strap;
        own.base = own.base * tone;
        own.tip = own.tip * tone;
        b.leaf(l, own, phase);
    }
    const Look cane = stemLook({0.42f, 0.45f, 0.23f}, {0.56f, 0.52f, 0.30f});
    const Look head = seedLook({0.25f, 0.155f, 0.09f}, {0.30f, 0.19f, 0.11f});
    const int stems = b.count(3, 3, 2);
    for (int i = 0; i < 3; ++i) {
        const float yaw = turn + 2.0f + static_cast<float>(i) * kGolden;
        Builder::Stem s;
        s.base = aroundY(yaw) * 0.03f;
        s.dir = tilted(yaw, rng.range(0.02f, 0.1f));
        s.length = rng.range(1.15f, 1.5f) * size;
        s.radius0 = 0.0036f;
        s.radius1 = 0.0022f;
        s.droop = 0.06f;
        s.segments = b.count(4, 2, 1);
        s.sides = b.count(4, 3, 2);
        s.ao0 = 0.3f;
        const Builder::Path way = b.path(s, rng);
        const float phase = rng.next();
        const float length = rng.range(0.12f, 0.17f);
        if (i >= stems) continue;
        b.stem(s, way, cane, phase);
        const float from = 1.0f - (length + 0.09f) / s.length;
        b.spindle(way.at(from), way.dirAt(from), length, 0.0115f * (b.lod == 2 ? 1.25f : 1.0f), b.count(5, 3, 1), b.count(8, 5, 3), head, phase, 0.95f, 1.0f, 0.16f);
    }
}

void daisy(Builder& b, Rng& rng, int variant) {
    const Look green = leafLook(PlantMaterial::Leaf, {0.27f, 0.36f, 0.15f}, {0.34f, 0.45f, 0.19f}, 0.4f, 0.55f);
    const int leaves = 10;
    const int emitted = b.count(10, 6, 3);
    const float turn = rng.next() * 6.28f;
    for (int i = 0; i < leaves; ++i) {
        const float yaw = turn + static_cast<float>(i) * kGolden;
        Leaf l;
        l.base = aroundY(yaw) * 0.006f + kUp * 0.004f;
        l.dir = tilted(yaw, rng.range(0.75f, 1.35f));
        l.side = aroundY(yaw + kPi * 0.5f);
        l.length = rng.range(0.035f, 0.07f);
        l.width = l.length * 0.36f * (b.lod == 2 ? 1.6f : 1.0f);
        l.droop = rng.range(0.2f, 0.6f);
        l.fold = 0.2f;
        l.profile = spoonProfile;
        l.segments = b.count(5, 3, 2);
        l.ao0 = 0.4f;
        l.ao1 = 0.85f;
        l.row_power = 1.0f;
        const float phase = rng.next();
        if (i >= emitted) continue;
        b.leaf(l, green, phase);
    }
    const Look cane = stemLook({0.33f, 0.40f, 0.18f}, {0.39f, 0.47f, 0.22f});
    const Look petal = petalLook(variant == 1 ? Vec3{0.80f, 0.78f, 0.76f} : Vec3{0.84f, 0.84f, 0.80f},
                                 variant == 1 ? Vec3{0.86f, 0.78f, 0.80f} : Vec3{0.90f, 0.90f, 0.88f});
    const Look disc = discLook({0.64f, 0.46f, 0.08f}, {0.82f, 0.64f, 0.12f});
    const int stems = 5;
    const int blooms = b.count(5, 4, 3);
    for (int i = 0; i < stems; ++i) {
        const float yaw = turn + 0.7f + static_cast<float>(i) * kGolden;
        Builder::Stem s;
        s.base = aroundY(yaw) * 0.006f;
        s.dir = tilted(yaw, rng.range(0.08f, 0.42f));
        s.length = rng.range(0.15f, 0.29f);
        s.radius0 = 0.0011f;
        s.radius1 = 0.0008f;
        s.droop = -0.2f;
        s.wobble = 0.07f;
        s.segments = b.count(4, 2, 1);
        s.sides = b.count(3, 2, 2);
        const Builder::Path way = b.path(s, rng);
        const float phase = rng.next();
        Rng own(rng.state ^ 0x51u);
        rng.next();
        if (i >= blooms) continue;
        b.stem(s, way, cane, phase);
        Builder::Flower f;
        f.radius = own.range(0.0125f, 0.0165f);
        f.inner = 0.0042f;
        f.petal_width = 0.0042f;
        f.petals = 17;
        f.cup = own.range(0.0f, 0.4f);
        f.droop = 0.45f;
        f.disc = 0.0052f;
        f.disc_height = 0.0034f;
        b.flower(way.at(1.0f), core::normalize(way.dirAt(1.0f) + kUp * 0.4f), f, petal, disc, own);
    }
}

void poppy(Builder& b, Rng& rng, int variant) {
    const Look green = leafLook(PlantMaterial::Spiny, {0.27f, 0.37f, 0.19f}, {0.36f, 0.46f, 0.24f}, 0.4f, 0.6f);
    const float turn = rng.next() * 6.28f;
    for (int i = 0; i < 9; ++i) {
        const float yaw = turn + static_cast<float>(i) * kGolden;
        Leaf l;
        l.base = aroundY(yaw) * 0.006f + kUp * 0.004f;
        l.dir = tilted(yaw, rng.range(0.5f, 1.2f));
        l.side = aroundY(yaw + kPi * 0.5f);
        l.length = rng.range(0.08f, 0.15f);
        l.width = l.length * 0.42f;
        l.droop = rng.range(0.3f, 0.8f);
        l.profile = lanceProfile;
        l.segments = b.count(5, 3, 2);
        l.ao0 = 0.4f;
        l.ao1 = 0.9f;
        l.row_power = 1.0f;
        const float phase = rng.next();
        if (i >= b.count(9, 6, 3)) continue;
        b.leaf(l, green, phase);
    }
    const Look cane = stemLook({0.34f, 0.40f, 0.21f}, {0.40f, 0.44f, 0.25f});
    const Look petal = petalLook({0.34f, 0.04f, 0.035f}, {0.60f, 0.105f, 0.06f}, 0.55f);
    const Look disc = discLook({0.10f, 0.11f, 0.08f}, {0.25f, 0.29f, 0.17f});
    const Look bud = leafLook(PlantMaterial::Stem, {0.32f, 0.38f, 0.20f}, {0.38f, 0.42f, 0.24f}, 0.15f, 0.65f);
    for (int i = 0; i < 5; ++i) {
        const float yaw = turn + 0.5f + static_cast<float>(i) * kGolden;
        const bool closed = i >= 3;
        Builder::Stem s;
        s.base = aroundY(yaw) * 0.008f;
        s.dir = tilted(yaw, rng.range(0.05f, 0.3f));
        s.length = rng.range(0.26f, 0.44f) * (closed ? 0.8f : 1.0f);
        s.radius0 = 0.0013f;
        s.radius1 = 0.0009f;
        s.droop = closed ? 1.9f : rng.range(0.0f, 0.2f);
        s.wobble = 0.1f;
        s.segments = b.count(closed ? 7 : 5, 3, 1);
        s.sides = b.count(3, 2, 2);
        const Builder::Path way = b.path(s, rng);
        const float phase = rng.next();
        Rng own(rng.state ^ 0x77u);
        if (i >= b.count(5, 4, 3)) continue;
        b.stem(s, way, cane, phase);
        if (closed) {
            b.spindle(way.at(1.0f), way.dirAt(1.0f), 0.017f, 0.0052f, b.count(3, 1, 1), b.count(6, 4, 3), bud, phase, 0.8f, 1.0f, 0.6f);
            continue;
        }
        Builder::Flower f;
        f.radius = own.range(0.027f, 0.035f);
        f.inner = 0.002f;
        f.petal_width = f.radius * 1.55f;
        f.petals = 4;
        f.cup = own.range(0.55f, 1.0f);
        f.droop = 0.7f;
        f.segments = 4;
        f.disc = 0.0045f;
        f.disc_height = 0.007f;
        f.profile = [](float t) { return 0.2f + 0.8f * std::pow(std::sin(kPi * std::pow(clamp01(t * 0.82f), 0.95f)), 0.7f); };
        b.flower(way.at(1.0f), core::normalize(way.dirAt(1.0f) + kUp * 0.5f), f, petal, disc, own);
    }
    (void)variant;
}

void buttercup(Builder& b, Rng& rng, int variant) {
    const Look green = leafLook(PlantMaterial::Spiny, {0.24f, 0.34f, 0.13f}, {0.33f, 0.44f, 0.18f}, 0.4f, 0.55f);
    const float turn = rng.next() * 6.28f;
    for (int i = 0; i < 8; ++i) {
        const float yaw = turn + static_cast<float>(i) * kGolden;
        const Vec3 lean = tilted(yaw, rng.range(0.4f, 1.0f));
        const float rise = rng.range(0.03f, 0.1f);
        const float size = rng.range(0.028f, 0.048f);
        const float phase = rng.next();
        if (i >= b.count(8, 5, 3)) continue;
        const Vec3 at = lean * rise;
        if (b.lod == 0) {
            Builder::Stem s;
            s.dir = lean;
            s.length = rise;
            s.radius0 = s.radius1 = 0.0009f;
            s.segments = 1;
            s.sides = 2;
            Rng own(static_cast<std::uint32_t>(i) + 17u);
            b.stem(s, b.path(s, own), green, phase);
        }
        const int lobes = b.count(5, 3, 1);
        for (int k = 0; k < lobes; ++k) {  // hoja palmeada
            const float a = yaw + (static_cast<float>(k) - 0.5f * static_cast<float>(lobes - 1)) * (lobes == 5 ? 0.62f : 0.9f);
            Leaf l;
            l.base = at;
            l.dir = core::normalize(aroundY(a) + kUp * 0.25f);
            l.side = aroundY(a + kPi * 0.5f);
            l.length = size * (lobes == 1 ? 1.5f : 1.0f);
            l.width = size * (lobes == 1 ? 1.4f : 0.5f);
            l.droop = 0.55f;
            l.profile = spoonProfile;
            l.segments = b.count(4, 2, 2);
            l.ao0 = 0.5f;
            l.ao1 = 0.9f;
            l.row_power = 1.0f;
            b.leaf(l, green, phase);
        }
    }
    const Look cane = stemLook({0.33f, 0.41f, 0.18f}, {0.42f, 0.49f, 0.23f});
    const Look petal = petalLook({0.78f, 0.62f, 0.05f}, {0.92f, 0.79f, 0.09f}, 0.35f);
    const Look disc = discLook({0.55f, 0.47f, 0.10f}, {0.70f, 0.62f, 0.20f});
    for (int i = 0; i < 6; ++i) {
        const float yaw = turn + 1.1f + static_cast<float>(i) * kGolden;
        Builder::Stem s;
        s.base = aroundY(yaw) * 0.006f;
        s.dir = tilted(yaw, rng.range(0.1f, 0.45f));
        s.length = rng.range(0.19f, 0.36f) * (1.0f + 0.1f * static_cast<float>(variant));
        s.radius0 = 0.0011f;
        s.radius1 = 0.0007f;
        s.droop = -0.15f;
        s.wobble = 0.12f;
        s.segments = b.count(5, 2, 1);
        s.sides = b.count(3, 2, 2);
        const Builder::Path way = b.path(s, rng);
        const float phase = rng.next();
        Rng own(rng.state ^ 0x33u);
        if (i >= b.count(6, 4, 3)) continue;
        b.stem(s, way, cane, phase);
        Builder::Flower f;
        f.radius = own.range(0.0105f, 0.0135f);
        f.inner = 0.0015f;
        f.petal_width = f.radius * 1.0f;
        f.petals = 5;
        f.cup = own.range(0.3f, 0.75f);
        f.droop = 0.3f;
        f.segments = 3;
        f.disc = 0.0036f;
        f.disc_height = 0.0034f;
        f.profile = [](float t) { return 0.15f + 0.85f * std::pow(std::sin(kPi * std::pow(clamp01(t * 0.84f), 1.1f)), 0.65f); };
        b.flower(way.at(1.0f), core::normalize(way.dirAt(1.0f) + kUp * 0.6f), f, petal, disc, own);
    }
}

void lavender(Builder& b, Rng& rng, int variant) {
    const Look leaf_look = bladeLook({0.38f, 0.42f, 0.30f}, {0.52f, 0.56f, 0.44f}, 0.35f);
    const Look cane = stemLook({0.40f, 0.43f, 0.29f}, {0.48f, 0.50f, 0.37f});
    Look bloom = petalLook({0.33f, 0.27f, 0.45f}, {0.49f, 0.40f, 0.62f}, 0.75f);
    bloom.drying = 0.5f;
    const float turn = rng.next() * 6.28f;
    const int stems = 30;
    const int emitted = b.count(30, 14, 7);
    const float size = 0.9f + 0.1f * static_cast<float>(variant);
    for (int i = 0; i < stems; ++i) {
        const float out = std::sqrt((static_cast<float>(i) + 0.5f) / static_cast<float>(stems));
        const float yaw = turn + static_cast<float>((i * 13) % stems) * kGolden;
        Builder::Stem s;
        s.base = aroundY(yaw) * (0.045f * out) + kUp * 0.02f;
        s.dir = tilted(yaw, 0.05f + 0.62f * out * rng.range(0.7f, 1.15f));
        s.length = rng.range(0.27f, 0.41f) * size * mixf(1.1f, 0.85f, out);
        s.radius0 = 0.0010f;
        s.radius1 = 0.0007f;
        s.droop = -0.1f;
        s.wobble = 0.04f;
        s.segments = b.count(4, 2, 1);
        s.sides = b.count(3, 2, 2);
        s.ao0 = 0.25f;
        const Builder::Path way = b.path(s, rng);
        const float phase = rng.next();
        const float tone = rng.range(0.85f, 1.12f);
        Rng own(rng.state ^ 0x91u);
        if (i >= emitted) continue;
        const float head = own.range(0.04f, 0.065f) * (b.lod == 2 ? 1.3f : 1.0f);
        b.stem(s, way, cane, phase);
        Look flower = bloom;
        flower.base = flower.base * tone;
        flower.tip = flower.tip * tone;
        const float from = 1.0f - head / s.length;
        if (b.lod > 0) {
            b.spindle(way.at(from), way.dirAt(1.0f), head, b.lod == 1 ? 0.0055f : 0.0115f, b.lod == 1 ? 2 : 1, 3, flower, phase, 0.8f, 1.0f, 0.4f);
            if (b.lod == 1 && i % 2 == 0) {
                Leaf l;
                l.base = way.at(0.1f);
                l.dir = tilted(yaw + 0.8f, 0.7f);
                l.side = aroundY(yaw + kPi * 0.5f);
                l.length = 0.075f;
                l.width = 0.0095f;
                l.droop = 0.6f;
                l.segments = 2;
                b.leaf(l, leaf_look, phase);
            }
            continue;
        }
        constexpr int kWhorls = 6;
        for (int w = 0; w < kWhorls; ++w) {  // verticilos de flores
            const float t = mixf(from, 1.0f, (static_cast<float>(w) + 0.3f) / kWhorls);
            const Vec3 p = way.at(t);
            const Vec3 d = way.dirAt(t);
            const Vec3 x = anySide(d);
            const Vec3 y = core::cross(d, x);
            for (int k = 0; k < 5; ++k) {
                const float a = static_cast<float>(k) * 1.2566f + static_cast<float>(w) * 0.6f;
                const Vec3 o = x * std::cos(a) + y * std::sin(a);
                Leaf l;
                l.base = p;
                l.dir = core::normalize(o + d * 0.8f);
                l.side = core::cross(d, o);
                l.length = 0.0072f * mixf(1.1f, 0.75f, static_cast<float>(w) / kWhorls);
                l.width = 0.0042f;
                l.droop = 0.1f;
                l.profile = lanceProfile;
                l.segments = 2;
                l.ao0 = 0.6f;
                b.leaf(l, flower, phase);
            }
        }
        for (int k = 0; k < 8; ++k) {  // hojas lineales, por parejas en la parte baja
            Leaf l;
            const float at = 0.04f + 0.065f * static_cast<float>(k);
            l.base = way.at(at);
            const float a = yaw + static_cast<float>(k) * 1.57f + own.spread(0.6f);
            l.dir = tilted(a, own.range(0.5f, 0.9f));
            l.side = aroundY(a + kPi * 0.5f);
            l.length = own.range(0.032f, 0.055f);
            l.width = 0.0036f;
            l.droop = 0.5f;
            l.segments = 2;
            l.ao0 = 0.35f + 0.4f * at;
            l.ao1 = 0.75f + 0.25f * at;
            b.leaf(l, leaf_look, phase);
        }
    }
}

void thistle(Builder& b, Rng& rng, int variant) {
    const bool dead = variant == 2;  // seco, del ano pasado
    Look spiny = leafLook(PlantMaterial::Spiny, dead ? Vec3{0.38f, 0.33f, 0.21f} : Vec3{0.32f, 0.40f, 0.23f},
                          dead ? Vec3{0.53f, 0.47f, 0.32f} : Vec3{0.44f, 0.51f, 0.33f}, 0.35f, 0.6f);
    spiny.tint = dead ? 0.2f : 0.7f;
    Look cane = stemLook(dead ? Vec3{0.39f, 0.34f, 0.23f} : Vec3{0.35f, 0.42f, 0.26f}, dead ? Vec3{0.50f, 0.45f, 0.32f} : Vec3{0.42f, 0.47f, 0.31f});
    cane.tint = dead ? 0.2f : 0.7f;
    const Look scales = seedLook(dead ? Vec3{0.35f, 0.30f, 0.20f} : Vec3{0.32f, 0.39f, 0.23f}, dead ? Vec3{0.47f, 0.42f, 0.29f} : Vec3{0.42f, 0.43f, 0.30f});
    const Look tuft_look = dead ? seedLook({0.66f, 0.60f, 0.48f}, {0.80f, 0.75f, 0.64f}) : petalLook({0.40f, 0.21f, 0.40f}, {0.56f, 0.31f, 0.55f}, 0.7f);
    const float turn = rng.next() * 6.28f;

    // Roseta del pie.
    for (int i = 0; i < 7; ++i) {
        const float yaw = turn + static_cast<float>(i) * kGolden;
        Leaf l;
        l.base = aroundY(yaw) * 0.01f + kUp * 0.006f;
        l.dir = tilted(yaw, rng.range(1.0f, 1.4f));
        l.side = aroundY(yaw + kPi * 0.5f);
        l.length = rng.range(0.14f, 0.25f);
        l.width = l.length * 0.36f;
        l.droop = rng.range(0.2f, 0.5f);
        l.fold = 0.35f;
        l.profile = lanceProfile;
        l.segments = b.count(6, 4, 2);
        l.rib = b.lod == 0;
        l.ao0 = 0.35f;
        l.ao1 = 0.85f;
        l.row_power = 1.0f;
        const float phase = rng.next();
        if (i >= b.count(7, 5, 3)) continue;
        b.leaf(l, spiny, phase);
    }

    Builder::Stem main;
    main.dir = tilted(turn, 0.06f);
    main.length = rng.range(0.5f, 0.72f) * (variant == 1 ? 1.2f : 1.0f);
    main.radius0 = 0.0042f;
    main.radius1 = 0.0022f;
    main.droop = 0.03f;
    main.wobble = 0.05f;
    main.segments = b.count(6, 3, 2);
    main.sides = b.count(5, 3, 2);
    const Builder::Path trunk = b.path(main, rng);
    const float main_phase = rng.next();
    b.stem(main, trunk, cane, main_phase);

    const auto headAt = [&](const Builder::Path& way, float phase, Rng& own) {
        const Vec3 p = way.at(1.0f);
        const Vec3 d = core::normalize(way.dirAt(1.0f) + kUp * 0.3f);
        const float r = own.range(0.0105f, 0.014f);
        b.spindle(p - d * 0.002f, d, r * 2.0f, r, b.count(4, 2, 1), b.count(8, 5, 4), scales, phase, 0.7f, 0.95f, 0.55f);
        if (b.lod == 0) {
            for (int k = 0; k < 26; ++k) {  // bracteas con pincho
                const float h = 0.12f + 0.62f * (static_cast<float>(k) + 0.5f) / 26.0f;
                const float a = static_cast<float>(k) * kGolden;
                const Vec3 x = anySide(d);
                const Vec3 o = x * std::cos(a) + core::cross(d, x) * std::sin(a);
                Leaf l;
                l.base = p + d * (r * 2.0f * h) + o * (r * std::pow(std::sin(kPi * h), 0.55f) * 0.95f);
                l.dir = core::normalize(o + d * 0.35f);
                l.side = core::cross(d, o);
                l.length = own.range(0.005f, 0.0085f);
                l.width = 0.0024f;
                l.droop = -0.1f;
                l.segments = 1;
                l.ao0 = 0.7f;
                b.leaf(l, scales, phase);
            }
        }
        const int hairs = b.count(30, 9, 3);
        for (int k = 0; k < hairs; ++k) {
            const float a = static_cast<float>(k) * kGolden;
            const float out = std::sqrt((static_cast<float>(k) + 0.5f) / static_cast<float>(hairs));
            const Vec3 x = anySide(d);
            const Vec3 o = x * std::cos(a) + core::cross(d, x) * std::sin(a);
            Leaf l;
            l.base = p + d * (r * 1.7f) + o * (r * 0.42f * out);
            l.dir = core::normalize(d + o * (0.15f + 0.85f * out));
            l.side = core::cross(d, o);
            l.length = r * own.range(1.1f, 1.55f) * (dead ? 0.75f : 1.0f);
            l.width = b.lod == 0 ? 0.0017f : (b.lod == 1 ? 0.0075f : 0.02f);
            l.droop = 0.25f * out;
            l.segments = b.lod == 0 ? 2 : 1;
            l.ao0 = 0.7f;
            l.fold = 0.1f;
            l.blunt = b.lod > 0;
            l.profile = b.lod > 0 ? ribbonProfile : lanceProfile;
            b.leaf(l, tuft_look, phase);
        }
    };
    const auto leavesOn = [&](const Builder::Path& way, float from, float to, int count, int emitted, float size, float phase) {
        for (int i = 0; i < count; ++i) {
            const float t = mixf(from, to, (static_cast<float>(i) + 0.5f) / static_cast<float>(count));
            const float yaw = turn + 0.6f + static_cast<float>(i) * kGolden;
            const float length = size * mixf(1.0f, 0.45f, static_cast<float>(i) / static_cast<float>(count)) * rng.range(0.85f, 1.15f);
            const float tilt = rng.range(0.75f, 1.15f);
            const float droop = rng.range(0.4f, 1.0f);
            if (i % count >= emitted) continue;
            Leaf l;
            l.base = way.at(t);
            l.dir = tilted(yaw, tilt);
            l.side = aroundY(yaw + kPi * 0.5f);
            l.length = length * (dead ? 0.85f : 1.0f);
            l.width = l.length * 0.38f;
            l.droop = droop * (dead ? 1.8f : 1.0f);
            l.twist = dead ? 0.8f : 0.2f;
            l.fold = 0.4f;
            l.profile = lanceProfile;
            l.segments = b.count(5, 3, 2);
            l.rib = b.lod == 0;
            l.ao0 = 0.6f;
            l.row_power = 1.0f;
            b.leaf(l, spiny, phase);
        }
    };
    leavesOn(trunk, 0.12f, 0.9f, 11, b.count(11, 8, 5), 0.17f, main_phase);
    Rng head_rng(rng.state ^ 0x1234u);
    headAt(trunk, main_phase, head_rng);
    for (int i = 0; i < 4; ++i) {
        Builder::Stem s;
        const float t = 0.5f + 0.11f * static_cast<float>(i);
        const float yaw = turn + 1.7f + static_cast<float>(i) * kGolden;
        s.base = trunk.at(t);
        s.dir = tilted(yaw, rng.range(0.55f, 0.8f));
        s.length = main.length * (1.02f - t) * rng.range(0.75f, 1.05f);
        s.radius0 = 0.0022f;
        s.radius1 = 0.0014f;
        s.droop = -0.45f;
        s.segments = b.count(4, 2, 1);
        s.sides = b.count(4, 2, 2);
        s.ao0 = 0.75f;
        const Builder::Path way = b.path(s, rng);
        const float phase = rng.next();
        Rng own(rng.state ^ 0x4321u);
        if (i >= b.count(4, 3, 2)) continue;
        b.stem(s, way, cane, phase);
        headAt(way, phase, own);
        if (b.lod == 0) leavesOn(way, 0.3f, 0.8f, 2, 2, 0.06f, phase);
    }
}

void nettle(Builder& b, Rng& rng, int variant) {
    Look serrate = leafLook(PlantMaterial::Serrate, {0.21f, 0.31f, 0.12f}, {0.30f, 0.42f, 0.17f}, 0.5f, 0.62f);
    const Look cane = stemLook({0.32f, 0.31f, 0.17f}, {0.36f, 0.42f, 0.20f});
    const Look string = seedLook({0.40f, 0.44f, 0.24f}, {0.52f, 0.53f, 0.33f});
    const int stems = 6;
    const int emitted = b.count(6, 5, 4);
    const float turn = rng.next() * 6.28f;
    for (int i = 0; i < stems; ++i) {
        const float yaw = turn + static_cast<float>(i) * kGolden;
        Builder::Stem s;
        s.base = aroundY(yaw) * rng.range(0.02f, 0.09f);
        s.dir = tilted(yaw, rng.range(0.03f, 0.22f));
        s.length = rng.range(0.42f, 0.68f) * (1.0f + 0.1f * static_cast<float>(variant));
        s.radius0 = 0.0024f;
        s.radius1 = 0.0012f;
        s.droop = 0.05f;
        s.wobble = 0.05f;
        s.segments = b.count(5, 3, 1);
        s.sides = b.count(4, 2, 2);
        s.ao0 = 0.25f;
        const Builder::Path way = b.path(s, rng);
        const float phase = rng.next();
        const float tone = rng.range(0.85f, 1.14f);
        Rng own(rng.state ^ 0x5151u);
        if (i >= emitted) continue;
        b.stem(s, way, cane, phase);
        const int pairs = b.count(9, 6, 4);
        for (int k = 0; k < pairs; ++k) {
            const float f = (static_cast<float>(k) + 0.6f) / static_cast<float>(pairs);
            const float t = mixf(0.16f, 0.99f, f);
            const float size = mixf(0.082f, 0.024f, std::pow(f, 1.4f)) * (b.lod == 2 ? 1.45f : 1.0f);
            const float quarter = (k % 2 == 0 ? 0.0f : kPi * 0.5f) + yaw + own.spread(0.3f);
            for (int side = 0; side < 2; ++side) {
                const float a = quarter + static_cast<float>(side) * kPi;
                Leaf l;
                l.base = way.at(t);
                l.dir = tilted(a, mixf(1.35f, 0.85f, f) + own.spread(0.2f));
                l.side = aroundY(a + kPi * 0.5f);
                l.length = size * own.range(0.88f, 1.12f) * 1.25f;
                l.width = size * 0.62f;
                l.droop = mixf(1.0f, 0.45f, f);
                l.fold = 0.28f;
                l.profile = petioleOvate;
                l.segments = b.count(5, 3, 2);
                l.rib = b.lod == 0;
                l.ao0 = mixf(0.4f, 0.75f, f);
                l.ao1 = mixf(0.7f, 1.0f, f);
                l.row_power = 1.0f;
                Look leaf_look = serrate;
                leaf_look.base = leaf_look.base * tone;
                leaf_look.tip = core::lerp(leaf_look.tip, Vec3{0.40f, 0.50f, 0.22f}, f) * tone;
                b.leaf(l, leaf_look, phase);
                if (b.lod == 0 && f > 0.4f && f < 0.9f) {  // cordones de flores
                    Leaf c;
                    c.base = way.at(t);
                    c.dir = tilted(a + 0.6f, 1.2f);
                    c.side = aroundY(a + 2.2f);
                    c.length = 0.032f;
                    c.width = 0.0032f;
                    c.droop = 1.6f;
                    c.segments = 3;
                    c.profile = lanceProfile;
                    c.ao0 = 0.7f;
                    b.leaf(c, string, phase);
                }
            }
        }
    }
}

void heather(Builder& b, Rng& rng, int variant) {
    Look needles = leafLook(PlantMaterial::Needle, {0.25f, 0.28f, 0.15f}, {0.36f, 0.41f, 0.22f}, 0.3f, 0.65f);
    needles.flutter = 0.08f;
    needles.tint = 0.5f;
    const Look wood = [] {
        Look l = stemLook({0.24f, 0.18f, 0.13f}, {0.34f, 0.25f, 0.17f});
        l.material = PlantMaterial::Wood;
        l.tint = 0.0f;
        l.drying = 0.1f;
        l.roughness = 0.85f;
        return l;
    }();
    Look bloom = petalLook(variant == 2 ? Vec3{0.42f, 0.30f, 0.24f} : Vec3{0.44f, 0.25f, 0.36f}, variant == 2 ? Vec3{0.56f, 0.42f, 0.34f} : Vec3{0.60f, 0.38f, 0.51f}, 0.7f);
    bloom.drying = 0.6f;
    const int twigs = 40;
    const int emitted = b.count(40, 20, 9);
    const float turn = rng.next() * 6.28f;
    for (int i = 0; i < twigs; ++i) {
        const float out = std::sqrt((static_cast<float>(i) + 0.5f) / static_cast<float>(twigs));
        const float yaw = turn + static_cast<float>((i * 11) % twigs) * kGolden;
        Builder::Stem s;
        s.base = aroundY(yaw) * (0.11f * out);
        s.dir = tilted(yaw + rng.spread(0.9f), 0.1f + 0.95f * out * rng.range(0.6f, 1.2f));
        s.length = rng.range(0.13f, 0.27f) * mixf(1.1f, 0.8f, out);
        s.radius0 = 0.0017f;
        s.radius1 = 0.0007f;
        s.droop = -0.5f;
        s.wobble = 0.42f;
        s.segments = b.count(4, 2, 1);
        s.sides = b.count(3, 2, 2);
        s.ao0 = 0.2f;
        const Builder::Path way = b.path(s, rng);
        const float phase = rng.next();
        const float tone = rng.range(0.82f, 1.15f);
        Rng own(rng.state ^ 0xABCu);
        if (i >= emitted) continue;
        if (b.lod < 2) b.stem(s, way, wood, phase);
        Look sleeve = needles;
        sleeve.base = sleeve.base * tone;
        sleeve.tip = sleeve.tip * tone;
        const int crossed = 2;
        for (int k = 0; k < crossed; ++k) {  // las hojitas, en tiras cruzadas con recorte
            const float a = kPi * static_cast<float>(k) / static_cast<float>(crossed) + phase * 3.0f;
            const int rows = b.count(4, 2, 1);
            int left0 = -1, right0 = -1;
            for (int r = 0; r <= rows; ++r) {
                const float f = static_cast<float>(r) / static_cast<float>(rows);
                const float t = mixf(0.18f, 1.03f, f);
                const Vec3 p = way.at(std::min(t, 1.0f)) + way.dirAt(1.0f) * (std::max(t - 1.0f, 0.0f) * s.length);
                const Vec3 d = way.dirAt(std::min(t, 1.0f));
                const Vec3 side = rotated(anySide(d), d, a);
                const float half = (b.lod == 0 ? 0.0056f : (b.lod == 1 ? 0.0092f : 0.018f)) * mixf(1.0f, 0.6f, f);
                const Vec3 n = core::cross(side, d);
                const float ao = mixf(0.4f, 1.0f, f);
                const Vec3 c = core::lerp(sleeve.base, sleeve.tip, f);
                const int left = b.add(p - side * half, n + aroundY(yaw) * 0.6f, c, ao, -1.0f, f, phase, sleeve);
                const int right = b.add(p + side * half, n + aroundY(yaw) * 0.6f, c, ao, 1.0f, f, phase, sleeve);
                if (r > 0) {
                    b.tri(left0, right0, left);
                    b.tri(right0, right, left);
                }
                left0 = left;
                right0 = right;
            }
        }
        const int bells = b.count(12, 4, 2);
        for (int k = 0; k < bells; ++k) {
            const float t = mixf(0.45f, 0.99f, (static_cast<float>(k) + own.next()) / static_cast<float>(bells));
            const float a = static_cast<float>(k) * kGolden + phase;
            const Vec3 d = way.dirAt(t);
            const Vec3 x = anySide(d);
            const Vec3 o = x * std::cos(a) + core::cross(d, x) * std::sin(a);
            Leaf l;
            l.base = way.at(t);
            l.dir = core::normalize(o - kUp * 0.15f + d * 0.3f);
            l.side = core::cross(d, o);
            l.length = b.lod == 0 ? 0.0066f : (b.lod == 1 ? 0.013f : 0.026f);
            l.width = b.lod == 0 ? 0.0045f : (b.lod == 1 ? 0.0095f : 0.021f);
            l.droop = 0.5f;
            l.fold = 0.35f;
            l.profile = petalProfile;
            l.blunt = true;
            l.segments = b.lod == 0 ? 2 : 1;
            l.row_power = 1.0f;
            l.ao0 = 0.7f;
            b.leaf(l, bloom, phase);
        }
    }
}

void shrub(Builder& b, Rng& rng, int variant) {
    // 0 y 1: hoja redondeada (jara, coscoja). 2: retama, ramas verdes casi sin hojas.
    const Look wood = [] {
        Look l = stemLook({0.27f, 0.21f, 0.15f}, {0.38f, 0.30f, 0.20f});
        l.material = PlantMaterial::Wood;
        l.tint = 0.0f;
        l.drying = 0.1f;
        l.roughness = 0.85f;
        return l;
    }();
    Look green = leafLook(PlantMaterial::Leaf, {0.24f, 0.31f, 0.14f}, {0.36f, 0.44f, 0.21f}, 0.38f, 0.42f);
    green.tint = 0.7f;
    green.drying = 0.45f;
    const Look broom = [] {
        Look l = stemLook({0.26f, 0.34f, 0.15f}, {0.38f, 0.46f, 0.22f});
        l.tint = 0.7f;
        l.drying = 0.4f;
        return l;
    }();
    const float turn = rng.next() * 6.28f;
    const int branches = 8;
    const int emitted = b.count(8, 7, 5);
    const float size = variant == 1 ? 1.2f : 1.0f;
    for (int i = 0; i < branches; ++i) {
        const float yaw = turn + static_cast<float>(i) * kGolden;
        const float out = std::sqrt((static_cast<float>(i) + 0.4f) / static_cast<float>(branches));
        Builder::Stem s;
        s.base = aroundY(yaw) * 0.025f;
        s.dir = tilted(yaw, 0.12f + 0.75f * out * rng.range(0.8f, 1.15f));
        s.length = rng.range(0.38f, 0.58f) * size;
        s.radius0 = 0.0058f;
        s.radius1 = 0.0020f;
        s.droop = -0.35f;
        s.wobble = 0.28f;
        s.segments = b.count(5, 3, 2);
        s.sides = b.count(5, 3, 2);
        s.ao0 = 0.25f;
        s.ao1 = 0.7f;
        const Builder::Path way = b.path(s, rng);
        const float phase = rng.next();
        Rng own(rng.state ^ 0x7777u);
        if (i >= emitted) continue;
        b.stem(s, way, wood, phase);
        const int twigs = variant == 2 ? b.count(9, 5, 3) : b.count(9, 6, 4);
        for (int k = 0; k < twigs; ++k) {
            const float t = mixf(0.25f, 1.0f, (static_cast<float>(k) + 0.7f) / static_cast<float>(twigs));
            const float a = yaw + static_cast<float>(k) * kGolden + own.spread(0.5f);
            Builder::Stem q;
            q.base = way.at(t);
            q.dir = core::normalize(way.dirAt(t) * 0.6f + tilted(a, 1.1f) * (variant == 2 ? 0.35f : 1.0f));
            q.length = own.range(0.13f, 0.25f) * size * (variant == 2 ? 1.7f : 1.0f);
            q.radius0 = variant == 2 ? 0.0014f : 0.0017f;
            q.radius1 = 0.0008f;
            q.droop = variant == 2 ? 0.05f : -0.15f;
            q.wobble = 0.12f;
            q.segments = b.count(3, 1, 1);
            q.sides = b.count(3, 2, 2);
            q.ao0 = 0.55f;
            const Builder::Path twig = b.path(q, own);
            const float twig_phase = own.next();
            if (b.lod < 2 || variant == 2) b.stem(q, twig, variant == 2 ? broom : wood, twig_phase);
            const float height_ao = clamp01(0.5f + q.base.y * 0.9f);
            if (variant == 2 && b.lod == 0) {  // ramillas de retama
                for (int g = 0; g < 4; ++g) {
                    Leaf l;
                    const float at = 0.2f + 0.2f * static_cast<float>(g);
                    l.base = twig.at(at);
                    l.dir = core::normalize(twig.dirAt(at) + aroundY(a + static_cast<float>(g) * 2.4f) * 0.4f);
                    l.side = anySide(l.dir);
                    l.length = own.range(0.09f, 0.15f);
                    l.width = 0.0022f;
                    l.droop = 0.2f;
                    l.segments = 2;
                    l.ao0 = 0.7f;
                    b.leaf(l, bladeLook({0.27f, 0.35f, 0.15f}, {0.40f, 0.48f, 0.23f}, 0.2f), twig_phase);
                }
                continue;
            }
            if (variant == 2) continue;
            if (b.lod == 2) {
                // De lejos, racimos: una tarjeta con las hojas recortadas.
                Look cluster = green;
                cluster.material = PlantMaterial::Cluster;
                const Vec3 c = twig.at(0.6f);
                const float r = 0.125f * size;
                const Vec3 out_dir = core::normalize(c - Vec3{0.0f, 0.1f, 0.0f});
                const Vec3 x = core::normalize(core::cross(kUp, out_dir + aroundY(twig_phase * 6.28f) * 0.5f));
                const Vec3 y = core::normalize(core::cross(out_dir, x));
                b.card(c, x * r, y * r, core::normalize(out_dir + kUp * 0.4f), cluster, twig_phase, height_ao * 0.8f, height_ao);
                continue;
            }
            // El relleno: las hojas de dentro, en sombra, en una tarjeta detras de
            // las de verdad (la mata no se ve transparente).
            {
                Look inner = green;
                inner.material = PlantMaterial::Cluster;
                inner.base = inner.base * 0.62f;
                inner.tip = inner.tip * 0.72f;
                const Vec3 c = twig.at(0.5f);
                const float r = (b.lod == 0 ? 0.062f : 0.088f) * size;
                const Vec3 out_dir = core::normalize(c - Vec3{0.0f, 0.1f, 0.0f} + aroundY(twig_phase * 6.28f) * 0.15f);
                const Vec3 x = core::normalize(core::cross(kUp, out_dir));
                const Vec3 y = core::normalize(core::cross(out_dir, x));
                b.card(c, x * r, y * r, core::normalize(out_dir + kUp * 0.4f), inner, twig_phase, height_ao * 0.55f, height_ao * 0.75f);
            }
            const int leaves = b.count(12, 5, 0);
            for (int g = 0; g < leaves; ++g) {
                const float at = mixf(0.12f, 1.0f, (static_cast<float>(g) + 0.6f) / static_cast<float>(leaves));
                const float around = static_cast<float>(g) * kGolden + twig_phase * 6.0f;
                const Vec3 d = twig.dirAt(at);
                const Vec3 x = anySide(d);
                const Vec3 o = core::normalize(x * std::cos(around) + core::cross(d, x) * std::sin(around));
                const float tone = own.range(0.8f, 1.15f);
                Leaf l;
                l.base = twig.at(at);
                l.dir = core::normalize(o + d * 0.7f + kUp * 0.25f);
                l.side = core::normalize(core::cross(d + kUp * 0.5f, o));
                l.length = own.range(0.027f, 0.043f) * (b.lod == 1 ? 1.75f : 1.0f);
                l.width = l.length * (variant == 1 ? 0.42f : 0.58f);
                l.droop = own.range(0.1f, 0.5f);
                l.fold = 0.35f;
                l.profile = ovateProfile;
                l.segments = b.lod == 0 ? 3 : 2;
                l.row_power = 1.0f;
                l.ao0 = height_ao * 0.75f;
                l.ao1 = height_ao;
                Look leaf_look = green;
                leaf_look.base = leaf_look.base * tone;
                leaf_look.tip = leaf_look.tip * tone;
                b.leaf(l, leaf_look, twig_phase);
            }
        }
    }
}

}  // namespace

const char* plantKindName(PlantKind kind) {
    switch (kind) {
        case PlantKind::ShortGrass: return "Hierba corta";
        case PlantKind::TallGrass: return "Hierba alta con espiga";
        case PlantKind::DryTussock: return "Mata seca";
        case PlantKind::Clover: return "Trebol";
        case PlantKind::Broadleaf: return "Llanten (hoja ancha)";
        case PlantKind::Fern: return "Helecho";
        case PlantKind::Rush: return "Junco";
        case PlantKind::Cattail: return "Totora";
        case PlantKind::Daisy: return "Margarita";
        case PlantKind::Poppy: return "Amapola";
        case PlantKind::Buttercup: return "Boton de oro";
        case PlantKind::Lavender: return "Espliego";
        case PlantKind::Thistle: return "Cardo";
        case PlantKind::Nettle: return "Ortiga";
        case PlantKind::Heather: return "Brezo";
        case PlantKind::Shrub: return "Arbustillo";
    }
    return "";
}

PlantMeshData buildPlant(PlantKind kind, int variant, int lod) {
    const int v = std::clamp(variant, 0, kPlantVariants - 1);
    Rng rng(static_cast<std::uint32_t>(kind) * 131u + static_cast<std::uint32_t>(v) * 17u + 5u);
    Builder b(lod);
    switch (kind) {
        case PlantKind::ShortGrass: shortGrass(b, rng, v); break;
        case PlantKind::TallGrass: tallGrass(b, rng, v); break;
        case PlantKind::DryTussock: dryTussock(b, rng, v); break;
        case PlantKind::Clover: clover(b, rng, v); break;
        case PlantKind::Broadleaf: broadleaf(b, rng, v); break;
        case PlantKind::Fern: fern(b, rng, v); break;
        case PlantKind::Rush: rush(b, rng, v); break;
        case PlantKind::Cattail: cattail(b, rng, v); break;
        case PlantKind::Daisy: daisy(b, rng, v); break;
        case PlantKind::Poppy: poppy(b, rng, v); break;
        case PlantKind::Buttercup: buttercup(b, rng, v); break;
        case PlantKind::Lavender: lavender(b, rng, v); break;
        case PlantKind::Thistle: thistle(b, rng, v); break;
        case PlantKind::Nettle: nettle(b, rng, v); break;
        case PlantKind::Heather: heather(b, rng, v); break;
        case PlantKind::Shrub: shrub(b, rng, v); break;
    }
    return b.finish();
}

}  // namespace cramion::asset
