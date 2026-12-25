// Lo que cae al suelo: ramas secas, ramitas, hojarasca, pinas, setas, piedras
// sueltas y guijarros (PlantGenerator.h). Cada uno es un punado de piezas
// repartidas alrededor de un punto: al repetirse por el campo no se lee el
// mismo objeto. No se mecen (TerrainGrass.cpp).

#include "PlantBrush.h"

#include <cstddef>

namespace cramion::asset::plants {

namespace {

constexpr float kTwoPi = 2.0f * kPi;

Vec3 unit(const Vec3& v, const Vec3& otherwise = kUp) {
    const float l = core::length(v);
    return l > 1e-6f ? v * (1.0f / l) : otherwise;
}
Look tinted(const Look& look, float tone) {
    Look l = look;
    l.base = l.base * tone;
    l.tip = l.tip * tone;
    return l;
}
Look still(PlantMaterial material, const Vec3& base, const Vec3& tip, float roughness) {
    Look l;
    l.material = material;
    l.base = base;
    l.tip = tip;
    l.translucency = 0.0f;
    l.roughness = roughness;
    l.tint = 0.0f;
    l.drying = 0.0f;
    l.flutter = 0.0f;
    return l;
}

// --- Ramas ---

// Un palo por el suelo, desde `from` hacia `yaw`: se apoya y se levanta un poco.
Builder::Path lying(const Vec3& from, float yaw, float length, float lift, float crook, Rng& rng) {
    Builder::Path way;
    Vec3 p = from;
    const float wave = rng.next() * kTwoPi;
    const float bends = rng.range(1.2f, 2.6f);
    for (std::size_t i = 0; i <= 12; ++i) {
        const float t = static_cast<float>(i) / 12.0f;
        way.p[i] = p;
        way.p[i].y = from.y + lift * std::sin(kPi * std::pow(t, 0.8f)) + 0.004f * std::sin(t * 9.0f + wave);
        const float a = yaw + crook * std::sin(t * bends * kPi + wave);
        p += aroundY(a) * (length / 12.0f);
    }
    for (std::size_t i = 0; i <= 12; ++i) way.d[i] = unit(way.p[std::min<std::size_t>(i + 1, 12)] - way.p[i > 0 ? i - 1 : 0]);
    return way;
}

void deadBranch(Builder& b, Rng& rng, int variant) {
    const Look bark = still(PlantMaterial::Wood, {0.37f, 0.325f, 0.275f}, {0.41f, 0.37f, 0.32f}, 0.9f);
    const float size = std::array<float, 3>{1.0f, 0.68f, 1.35f}[static_cast<std::size_t>(variant)];
    const int limbs = variant == 1 ? 3 : 2;
    const float turn = rng.next() * kTwoPi;
    for (int i = 0; i < limbs; ++i) {
        const float yaw = turn + static_cast<float>(i) * 1.9f + rng.spread(0.5f);
        const float length = rng.range(0.75f, 1.15f) * size * (i == 0 ? 1.0f : 0.66f);
        Builder::Stem s;
        s.radius0 = 0.017f * size * (i == 0 ? 1.0f : 0.66f);
        s.radius1 = 0.005f * size;
        s.segments = b.count(9, 5, 3);
        s.sides = b.count(7, 5, 3);
        s.ao0 = 0.75f;
        s.ao1 = 0.95f;
        const Vec3 from = aroundY(yaw + kPi) * (length * 0.45f) + aroundY(yaw + 1.4f) * rng.spread(0.18f) + kUp * (s.radius0 * 0.55f);
        const Builder::Path way = lying(from, yaw, length, 0.045f * size, 0.34f, rng);
        const float phase = rng.next();
        const float tone = rng.range(0.82f, 1.14f);
        Rng own(rng.state ^ 0x1234u);
        rng.next();
        b.stem(s, way, tinted(bark, tone), phase);
        // Las ramas que le quedan.
        const int side = b.lod >= 2 ? 2 : 6;
        for (int k = 0; k < side; ++k) {
            const float t = mixf(0.3f, 0.95f, (static_cast<float>(k) + own.next()) / static_cast<float>(side));
            const float out = yaw + (k % 2 == 0 ? 1.0f : -1.0f) * own.range(0.45f, 1.0f);
            Builder::Stem q;
            q.radius0 = mixf(s.radius0, s.radius1, t) * 0.62f;
            q.radius1 = 0.0014f;
            q.segments = b.count(5, 3, 1);
            q.sides = b.count(5, 3, 2);
            q.ao0 = 0.8f;
            const float reach = own.range(0.16f, 0.42f) * size * (1.15f - t * 0.6f);
            const Builder::Path twig = lying(way.at(t), out, reach, own.range(0.0f, 0.08f) * size, 0.4f, own);
            b.stem(q, twig, tinted(bark, tone * own.range(0.85f, 1.05f)), own.next());
            if (b.lod > 0) continue;
            for (int g = 0; g < 2; ++g) {
                Builder::Stem r;
                const float at = own.range(0.35f, 0.9f);
                r.radius0 = mixf(q.radius0, q.radius1, at) * 0.7f;
                r.radius1 = 0.0008f;
                r.segments = 3;
                r.sides = 3;
                r.ao0 = 0.85f;
                b.stem(r, lying(twig.at(at), out + (g == 0 ? 0.7f : -0.8f), reach * own.range(0.25f, 0.5f), own.range(0.0f, 0.03f), 0.4f, own), tinted(bark, tone), own.next());
            }
        }
    }
}

void twigs(Builder& b, Rng& rng, int variant) {
    const Look bark = still(PlantMaterial::Wood, {0.35f, 0.29f, 0.225f}, {0.42f, 0.36f, 0.29f}, 0.9f);
    const int count = variant == 1 ? 9 : 14;
    const int emitted = b.count(count, count * 2 / 3, count / 3);
    const float turn = rng.next() * kTwoPi;
    for (int i = 0; i < count; ++i) {
        const float out = std::sqrt((static_cast<float>(i) + 0.4f) / static_cast<float>(count));
        const float a = turn + static_cast<float>(i) * kGolden;
        const float yaw = rng.next() * kTwoPi;
        const float length = rng.range(0.06f, 0.21f);
        const float radius = rng.range(0.0014f, 0.0034f);
        const float lift = rng.range(0.0f, 0.02f);
        const float tone = rng.range(0.75f, 1.18f);
        const float phase = rng.next();
        Rng own(rng.state ^ 0x4242u);
        rng.next();
        if (i >= emitted) continue;
        const Vec3 from = aroundY(a) * (0.3f * out) + aroundY(yaw + kPi) * (length * 0.5f) + kUp * (radius * 0.6f + 0.002f);
        const Builder::Path way = lying(from, yaw, length, lift, 0.45f, own);
        Builder::Stem s;
        s.radius0 = std::max(radius, b.thin(0.0f) * 0.4f);
        s.radius1 = s.radius0 * 0.5f;
        s.segments = b.count(5, 3, 1);
        s.sides = b.count(5, 3, 2);
        s.ao0 = 0.8f;
        b.stem(s, way, tinted(bark, tone), phase);
        if (b.lod == 0 && length > 0.1f) {
            Builder::Stem q = s;
            q.radius0 = radius * 0.65f;
            q.radius1 = 0.0006f;
            q.segments = 3;
            q.sides = 3;
            b.stem(q, lying(way.at(0.55f), yaw + (i % 2 == 0 ? 0.7f : -0.7f), length * 0.4f, 0.008f, 0.3f, own), tinted(bark, tone), phase);
        }
    }
}

// --- Hojarasca ---

struct DeadLeafTone {
    Vec3 base, tip;
};
constexpr std::array<DeadLeafTone, 7> kDeadLeaves = {{
    {{0.345f, 0.255f, 0.175f}, {0.41f, 0.315f, 0.22f}},   // parda
    {{0.385f, 0.285f, 0.19f}, {0.465f, 0.355f, 0.245f}},  // canela
    {{0.275f, 0.215f, 0.16f}, {0.335f, 0.27f, 0.20f}},    // oscura, humeda
    {{0.42f, 0.30f, 0.195f}, {0.50f, 0.375f, 0.25f}},     // rojiza clara
    {{0.41f, 0.355f, 0.27f}, {0.49f, 0.435f, 0.335f}},    // gris paja
    {{0.455f, 0.385f, 0.225f}, {0.53f, 0.465f, 0.285f}},  // aun amarilla
    {{0.315f, 0.24f, 0.175f}, {0.38f, 0.295f, 0.215f}},
}};

// Una hoja caida: curvada, apoyada en dos o tres puntos.
void deadLeaf(Builder& b, Rng& rng, const Vec3& p, float size, float lie, float ao) {
    const DeadLeafTone& tone = kDeadLeaves[static_cast<std::size_t>(rng.next() * 6.999f)];
    Look look = still(PlantMaterial::DeadLeaf, tone.base, tone.tip, 0.72f);
    look.translucency = 0.16f;
    look = tinted(look, rng.range(0.84f, 1.14f));
    const float yaw = rng.next() * kTwoPi;
    const Vec3 n = unit(kUp + aroundY(rng.next() * kTwoPi) * (lie * rng.next()));
    const Vec3 d = unit(aroundY(yaw) - n * core::dot(aroundY(yaw), n));
    const Vec3 side = core::cross(n, d);
    const float curl = rng.range(-0.35f, 0.75f);   // a lo largo
    const float roll = rng.range(-0.2f, 0.6f);     // de lado a lado
    const float wide = size * rng.range(0.46f, 0.62f);
    const float phase = rng.next();
    const int rows = b.lod == 0 ? 4 : 2;
    int left0 = -1, mid0 = -1, right0 = -1;
    for (int r = 0; r <= rows; ++r) {
        const float t = static_cast<float>(r) / static_cast<float>(rows);
        const float s = 2.0f * t - 1.0f;
        const Vec3 middle = p + d * (size * (t - 0.5f)) + n * (size * curl * 0.28f * s * s);
        const float half = 0.5f * wide;
        const Vec3 lift = n * (half * roll * 0.8f);
        const Vec3 bent = unit(n - d * (curl * 1.1f * s));
        const Vec3 color = core::lerp(look.base, look.tip, t);
        const int left = b.add(middle - side * half + lift, bent + side * roll, color, ao, -1.0f, t, phase, look);
        const int mid = b.add(middle, bent, color * 0.94f, ao * 0.94f, 0.0f, t, phase, look);
        const int right = b.add(middle + side * half + lift, bent - side * roll, color, ao, 1.0f, t, phase, look);
        if (r > 0) {
            b.tri(left0, mid0, left);
            b.tri(mid0, mid, left);
            b.tri(mid0, right0, mid);
            b.tri(right0, right, mid);
        }
        left0 = left;
        mid0 = mid;
        right0 = right;
    }
}

constexpr int kLitterLayer = 20;

void leafLitter(Builder& b, Rng& rng, int variant) {
    const float reach = variant == 1 ? 0.34f : 0.5f;
    const int count = variant == 1 ? 46 : 84;
    const int emitted = b.count(count, count * 2 / 5, 0);
    const float widen = b.lod == 0 ? 1.0f : 1.4f;
    const float turn = rng.next() * kTwoPi;
    for (int i = 0; i < count; ++i) {
        const int k = (i * 13) % count;
        const float out = std::pow((static_cast<float>(k) + 0.4f) / static_cast<float>(count), 0.62f);
        const Vec3 at = aroundY(turn + static_cast<float>(k) * kGolden + rng.spread(0.6f)) * (reach * out);
        const float heap = 0.03f * (1.0f - out);
        const float y = 0.006f + heap * rng.next() + 0.008f * rng.next();
        const float size = rng.range(0.042f, 0.085f) * widen;
        Rng own(rng.state ^ 0xBEEFu);
        rng.next();
        if (i >= emitted) continue;
        deadLeaf(b, own, at + kUp * y, size, 0.65f, mixf(0.62f, 1.0f, clamp01(y / 0.03f)));
    }
    if (b.lod >= 2) {
        // De lejos, el monton visto desde arriba, en una pieza.
        for (int i = 0; i < 1; ++i) {
            Look look = still(static_cast<PlantMaterial>(kPlantClusterMaterial + kLitterLayer), clusterColor(kLitterLayer), clusterColor(kLitterLayer), 0.75f);
            const float yaw = turn + 1.3f * static_cast<float>(i);
            const Vec3 n = unit(kUp + aroundY(yaw) * 0.05f);
            b.card(kUp * (0.018f + 0.008f * static_cast<float>(i)), aroundY(yaw) * (reach * 1.02f), aroundY(yaw + kPi * 0.5f) * (reach * 1.02f), n, look, rng.next(), 0.85f, 0.95f);
        }
    }
}

// --- Pinas ---

void pineCones(Builder& b, Rng& rng, int variant) {
    const Look scale = still(PlantMaterial::Wood, {0.29f, 0.20f, 0.13f}, {0.47f, 0.35f, 0.235f}, 0.8f);
    const Look needle = still(PlantMaterial::Blade, {0.36f, 0.265f, 0.175f}, {0.45f, 0.345f, 0.235f}, 0.7f);
    const int cones = 2 + variant;
    const float turn = rng.next() * kTwoPi;
    for (int i = 0; i < cones; ++i) {
        const float yaw = rng.next() * kTwoPi;
        const float size = rng.range(0.055f, 0.085f);
        const float thick = size * rng.range(0.27f, 0.33f);
        const Vec3 at = aroundY(turn + static_cast<float>(i) * kGolden) * rng.range(0.02f, 0.2f) + kUp * (thick * 0.72f);
        const Vec3 d = unit(aroundY(yaw) + kUp * rng.range(-0.1f, 0.35f));
        const float phase = rng.next();
        const float tone = rng.range(0.8f, 1.12f);
        Rng own(rng.state ^ 0x77u);
        rng.next();
        const Vec3 foot = at - d * (size * 0.5f);
        if (b.lod >= 2) {
            b.spindle(foot, d, size, thick, 2, 5, tinted(scale, tone * 0.95f), phase, 0.6f, 0.95f, 0.7f);
            continue;
        }
        b.spindle(foot, d, size * 0.96f, thick * 0.72f, b.lod == 0 ? 4 : 2, 6, tinted(scale, tone * 0.55f), phase, 0.45f, 0.7f, 0.7f);
        const Vec3 x = anySide(d);
        const Vec3 y = core::cross(d, x);
        const int scales = b.lod == 0 ? 64 : 26;
        for (int k = 0; k < scales; ++k) {  // las escamas, en espiral
            const float t = (static_cast<float>(k) + 0.5f) / static_cast<float>(scales);
            const float a = static_cast<float>(k) * kGolden;
            const Vec3 out = x * std::cos(a) + y * std::sin(a);
            const float r = thick * std::pow(std::sin(kPi * mixf(0.06f, 0.96f, t)), 0.7f);
            const float length = thick * mixf(0.75f, 0.4f, t) * (b.lod == 0 ? 1.0f : 1.35f);
            const float wide = length * 0.95f;
            const Vec3 p = foot + d * (size * t) + out * (r * 0.62f);
            const Vec3 up = unit(out * 0.9f + d * 0.5f);
            const Vec3 side = core::cross(d, out);
            const Vec3 n = unit(core::cross(side, up));
            const Vec3 tip = p + up * length;
            const float ao = mixf(0.65f, 1.0f, t);
            const Look look = tinted(scale, tone * own.range(0.85f, 1.12f));
            const int e = b.add(p - side * (wide * 0.3f), n, look.base, ao * 0.45f, -0.6f, 0.0f, phase, look);
            const int f = b.add(p + side * (wide * 0.3f), n, look.base, ao * 0.45f, 0.6f, 0.0f, phase, look);
            const int g = b.add(tip - side * (wide * 0.5f) + n * (length * 0.1f), n + out * 0.6f, look.tip, ao, -1.0f, 0.85f, phase, look);
            const int h = b.add(tip + side * (wide * 0.5f) + n * (length * 0.1f), n + out * 0.6f, look.tip, ao, 1.0f, 0.85f, phase, look);
            const int m = b.add(tip + up * (length * 0.16f) - n * (length * 0.12f), out, look.tip * 1.08f, ao, 0.0f, 1.0f, phase, look);
            b.tri(e, f, g);
            b.tri(f, h, g);
            b.tri(g, h, m);
        }
    }
    const int needles = b.count(26, 10, 4);  // y unas agujas secas
    for (int i = 0; i < needles; ++i) {
        Leaf l;
        const float yaw = rng.next() * kTwoPi;
        l.base = aroundY(rng.next() * kTwoPi) * rng.range(0.02f, 0.26f) + kUp * rng.range(0.002f, 0.008f);
        l.dir = aroundY(yaw);
        l.side = aroundY(yaw + kPi * 0.5f);
        l.length = rng.range(0.05f, 0.09f);
        l.width = b.thin(0.0016f);
        l.droop = 0.0f;
        l.fold = 0.0f;
        l.segments = 1;
        l.profile = brokenProfile;
        l.blunt = true;
        l.ao0 = l.ao1 = 0.8f;
        b.leaf(l, tinted(needle, rng.range(0.8f, 1.15f)), 0.5f);
    }
}

// --- Setas ---

void mushrooms(Builder& b, Rng& rng, int variant) {
    // 0: pardas de pinar. 1: boletos. 2: blancas de prado.
    constexpr std::array<Vec3, 3> kCap = {{{0.47f, 0.345f, 0.235f}, {0.345f, 0.24f, 0.165f}, {0.70f, 0.655f, 0.575f}}};
    constexpr std::array<Vec3, 3> kGill = {{{0.54f, 0.43f, 0.32f}, {0.60f, 0.56f, 0.40f}, {0.50f, 0.40f, 0.35f}}};
    const auto v = static_cast<std::size_t>(variant);
    const Look cap = [&] {
        Look l = still(PlantMaterial::Cap, kCap[v] * 0.9f, kCap[v], variant == 1 ? 0.5f : 0.62f);
        l.translucency = 0.08f;
        return l;
    }();
    const Look gill = still(PlantMaterial::Petal, kGill[v] * 0.6f, kGill[v] * 0.85f, 0.8f);
    const Look foot = still(PlantMaterial::Cap, variant == 1 ? Vec3{0.64f, 0.56f, 0.42f} : Vec3{0.70f, 0.62f, 0.5f}, {0.76f, 0.69f, 0.58f}, 0.7f);
    const int count = variant == 0 ? 5 : 6;
    const float turn = rng.next() * kTwoPi;
    for (int i = 0; i < count; ++i) {
        const float yaw = turn + static_cast<float>(i) * kGolden;
        const float size = rng.range(0.55f, 1.15f) * (i == 0 ? 1.25f : 1.0f);
        const float radius = (variant == 1 ? 0.034f : 0.028f) * size;
        const float height = (variant == 1 ? 0.052f : 0.045f) * size;
        const float thick = (variant == 1 ? 0.0125f : 0.006f) * size;
        const Vec3 at = aroundY(yaw) * (i == 0 ? 0.0f : rng.range(0.04f, 0.15f)) - kUp * 0.008f;
        const Vec3 up = unit(kUp + aroundY(rng.next() * kTwoPi) * rng.range(0.0f, 0.22f));
        const float phase = rng.next();
        const float tone = rng.range(0.85f, 1.1f);
        const float hollow = variant == 0 ? -0.05f : -0.12f;  // (algo apuntadas en medio)
        if (b.lod >= 2 && i > 3) continue;
        const int sides = b.lod == 0 ? 12 : (b.lod == 1 ? 8 : 5);
        Builder::Stem s;
        s.base = at;
        s.dir = up;
        s.length = height + 0.008f;
        s.radius0 = thick * 1.15f;
        s.radius1 = thick * 0.85f;
        s.droop = 0.0f;
        s.segments = b.lod == 0 ? 3 : 1;
        s.sides = std::min(sides, 8);
        s.ao0 = 0.45f;
        s.ao1 = 0.6f;
        Rng own(17u);
        b.stem(s, b.path(s, own), tinted(foot, tone), phase);
        // El sombrero: por arriba en anillos, y por debajo las laminas.
        const Vec3 top = at + up * (height + 0.004f);
        const Vec3 x = anySide(up);
        const Vec3 y = core::cross(up, x);
        const int rings = b.lod == 0 ? 5 : (b.lod == 1 ? 3 : 2);
        const auto profile = [&](float r) {  // altura del sombrero a `r` del centro (0..1)
            return radius * (0.62f * std::sqrt(std::max(1.0f - r * r, 0.0f)) - hollow * std::pow(std::max(1.0f - r * 1.6f, 0.0f), 2.0f));
        };
        const Look own_cap = tinted(cap, tone);
        const int middle = b.add(top + up * profile(0.0f), up, own_cap.tip * 0.94f, 1.0f, 0.0f, 0.5f, phase, own_cap);
        std::array<int, 12> previous{};
        previous.fill(middle);
        for (int r = 1; r <= rings; ++r) {
            const float f = std::pow(static_cast<float>(r) / static_cast<float>(rings), 0.75f);
            std::array<int, 12> ring{};
            for (int k = 0; k < sides; ++k) {
                const float a = kTwoPi * static_cast<float>(k) / static_cast<float>(sides);
                const float wavy = 1.0f + 0.05f * std::sin(a * 3.0f + phase * 9.0f) * f;
                const Vec3 out = x * std::cos(a) + y * std::sin(a);
                const float slope = (profile(std::min(f + 0.02f, 1.0f)) - profile(f - 0.02f)) / (0.04f * radius);
                ring[static_cast<std::size_t>(k)] = b.add(top + out * (radius * f * wavy) + up * profile(f), up - out * std::clamp(slope, -2.5f, 0.6f),
                                                          core::lerp(own_cap.tip, own_cap.base, f), mixf(1.0f, 0.86f, f), std::cos(a) * f, 0.5f + 0.5f * std::sin(a) * f, phase, own_cap);
            }
            for (int k = 0; k < sides; ++k) {
                const auto a = static_cast<std::size_t>(k);
                const auto c = static_cast<std::size_t>((k + 1) % sides);
                b.tri(previous[a], ring[a], ring[c]);
                if (r > 1) b.tri(previous[a], ring[c], previous[c]);
            }
            previous = ring;
        }
        if (b.lod >= 2) continue;
        const Look own_gill = tinted(gill, tone);
        const int under = b.add(top - up * 0.002f, -up, own_gill.base, 0.35f, 0.0f, 0.0f, phase, own_gill);
        std::array<int, 12> rim{};
        for (int k = 0; k < sides; ++k) {
            const float a = kTwoPi * static_cast<float>(k) / static_cast<float>(sides);
            const Vec3 out = x * std::cos(a) + y * std::sin(a);
            const float wavy = 1.0f + 0.05f * std::sin(a * 3.0f + phase * 9.0f);
            rim[static_cast<std::size_t>(k)] = b.add(top + out * (radius * wavy * 0.985f), -up + out * 0.3f, own_gill.tip, 0.6f, (k % 2 == 0 ? 1.0f : -1.0f), 1.0f, phase, own_gill);
        }
        for (int k = 0; k < sides; ++k) b.tri(under, rim[static_cast<std::size_t>((k + 1) % sides)], rim[static_cast<std::size_t>(k)]);
    }
}

// --- Piedras ---

// Una esfera de `rings` anillos deformada: facetas grandes, cantos y algo de
// relieve. `sink`: parte del alto que queda enterrada.
void stone(Builder& b, Rng& rng, const Vec3& at, const Vec3& half, float yaw, float sink, float rough, int rings, int sides, const Look& look, float ao) {
    struct Cut {
        Vec3 n;
        float d;
    };
    std::array<Cut, 11> cuts{};
    for (std::size_t i = 0; i < cuts.size(); ++i) {
        const float y = rng.range(-0.8f, 1.0f);
        const float r = std::sqrt(1.0f - y * y);
        cuts[i] = Cut{aroundY((static_cast<float>(i) + rng.next()) * kGolden) * r + kUp * y, rng.range(0.66f, 0.98f)};
    }
    const float w0 = rng.next() * 6.28f;
    const float w1 = rng.next() * 6.28f;
    const Vec3 dx = aroundY(yaw);
    const Vec3 dz = aroundY(yaw + kPi * 0.5f);
    const float base_y = at.y + half.y * (1.0f - 2.0f * sink);
    const auto shape = [&](float theta, float phi) {  // theta desde arriba
        const Vec3 u{std::sin(theta) * std::cos(phi), std::cos(theta), std::sin(theta) * std::sin(phi)};
        float r = 1.0f;
        for (const Cut& c : cuts) {
            const float along = core::dot(u, c.n);
            // Cortada por el plano, con el canto algo gastado.
            if (along > 0.05f) r = std::min(r, mixf(c.d / along, r, 0.12f));
        }
        r *= 1.0f + rough * (0.5f * std::sin(u.x * 5.0f + w0) * std::sin(u.z * 6.0f + w1) + 0.35f * std::sin(u.y * 9.0f + w1 + u.x * 7.0f));
        const Vec3 p{u.x * r * half.x, u.y * r * half.y, u.z * r * half.z};
        return dx * p.x + dz * p.z + kUp * p.y;
    };
    const float phase = rng.next();
    const auto normal = [&](float theta, float phi) {
        constexpr float kStep = 0.16f;
        const Vec3 a = shape(std::max(theta - kStep, 0.01f), phi);
        const Vec3 c = shape(std::min(theta + kStep, kPi - 0.01f), phi);
        const Vec3 e = shape(theta, phi - kStep / std::max(std::sin(theta), 0.25f));
        const Vec3 f = shape(theta, phi + kStep / std::max(std::sin(theta), 0.25f));
        const Vec3 n = core::cross(f - e, c - a);
        const Vec3 p = shape(theta, phi);
        return unit(core::dot(n, p) < 0.0f ? -n : n);
    };
    std::vector<int> previous(static_cast<std::size_t>(sides), 0);
    const Vec3 center{at.x, base_y, at.z};
    for (int r = 0; r <= rings; ++r) {
        const float theta = mixf(0.02f, kPi * 0.86f, static_cast<float>(r) / static_cast<float>(rings));
        std::vector<int> ring(static_cast<std::size_t>(sides), 0);
        for (int k = 0; k < sides; ++k) {
            const float phi = kTwoPi * (static_cast<float>(k) + 0.5f * static_cast<float>(r % 2)) / static_cast<float>(sides);
            const Vec3 p = center + shape(theta, phi);
            const float low = smooth(-0.02f, 0.75f * half.y, p.y);
            const Vec3 color = core::lerp(look.base, look.tip, smooth(0.0f, 1.0f, std::cos(theta) * 0.5f + 0.5f));
            ring[static_cast<std::size_t>(k)] = b.add(p, normal(theta, phi), color, ao * mixf(0.4f, 1.0f, low), phi / kPi - 1.0f, theta / kPi, phase, look);
        }
        if (r > 0) {
            for (int k = 0; k < sides; ++k) {
                const auto a = static_cast<std::size_t>(k);
                const auto c = static_cast<std::size_t>((k + 1) % sides);
                b.tri(previous[a], previous[c], ring[a]);
                b.tri(previous[c], ring[c], ring[a]);
            }
        }
        previous = ring;
    }
}

constexpr std::array<Vec3, 4> kStone = {{{0.47f, 0.45f, 0.41f}, {0.52f, 0.48f, 0.42f}, {0.41f, 0.40f, 0.385f}, {0.50f, 0.455f, 0.385f}}};

void stones(Builder& b, Rng& rng, int variant) {
    const float size = std::array<float, 3>{1.0f, 0.6f, 1.5f}[static_cast<std::size_t>(variant)];
    const int count = 5;
    const int emitted = b.count(5, 4, 3);
    const float turn = rng.next() * kTwoPi;
    for (int i = 0; i < count; ++i) {
        const float big = i == 0 ? 1.0f : rng.range(0.2f, 0.52f);
        const Vec3 half = Vec3{rng.range(0.13f, 0.18f), rng.range(0.085f, 0.125f), rng.range(0.1f, 0.145f)} * (size * big);
        const Vec3 at = aroundY(turn + static_cast<float>(i) * kGolden) * (i == 0 ? 0.0f : (0.17f + 0.16f * rng.next()) * size);
        const Vec3 tone = kStone[static_cast<std::size_t>(rng.next() * 3.999f)] * rng.range(0.88f, 1.1f);
        const float yaw = rng.next() * kTwoPi;
        const float sink = rng.range(0.2f, 0.38f);
        Rng own(rng.state ^ 0xACDCu);
        rng.next();
        if (i >= emitted) continue;
        const Look look = still(PlantMaterial::Rock, tone * 0.9f, tone, 0.88f);
        const int detail = b.lod == 0 ? (i == 0 ? 12 : 8) : (b.lod == 1 ? (i == 0 ? 7 : 5) : 4);
        stone(b, own, at, half, yaw, sink, 0.05f, detail, detail == 12 ? 20 : (b.lod == 2 ? 6 : detail * 3 / 2 + 1), look, 1.0f);
    }
}

void pebbles(Builder& b, Rng& rng, int variant) {
    const int count = variant == 1 ? 16 : 26;
    const int emitted = b.count(count, count / 2, count / 4);
    const float widen = b.lod == 0 ? 1.0f : (b.lod == 1 ? 1.35f : 1.9f);
    const float turn = rng.next() * kTwoPi;
    for (int i = 0; i < count; ++i) {
        const float out = std::sqrt((static_cast<float>((i * 11) % count) + 0.4f) / static_cast<float>(count));
        const float s = std::pow(rng.next(), 2.2f) * 0.021f + 0.0065f;
        const Vec3 half = Vec3{s * rng.range(0.95f, 1.35f), s * rng.range(0.55f, 0.85f), s * rng.range(0.8f, 1.05f)} * widen;
        const Vec3 at = aroundY(turn + static_cast<float>(i) * kGolden + rng.spread(0.5f)) * (0.27f * out);
        const Vec3 tone = kStone[static_cast<std::size_t>(rng.next() * 3.999f)] * rng.range(0.8f, 1.16f);
        const float yaw = rng.next() * kTwoPi;
        Rng own(rng.state ^ 0xACDCu);
        rng.next();
        if (i >= emitted) continue;
        const Look look = still(PlantMaterial::Rock, tone * 0.9f, tone, 0.85f);
        stone(b, own, at, half, yaw, 0.3f, 0.02f, b.count(5, 3, 2), b.count(8, 6, 4), look, 1.0f);
    }
}

}  // namespace

void canonicalLitter(Builder& b, int layer) {
    if (layer != kLitterLayer) return;
    // El monton visto desde arriba (hacia +Z, con el centro en medio).
    Rng rng(4711u);
    const int count = 150;
    for (int i = 0; i < count; ++i) {
        const int k = (i * 37) % count;
        const float out = std::pow((static_cast<float>(k) + 0.4f) / static_cast<float>(count), 0.58f);
        const Vec3 at = aroundY(static_cast<float>(k) * kGolden + rng.spread(0.6f)) * (0.46f * out);
        deadLeaf(b, rng, at + kUp * (0.03f * (1.0f - out) * rng.next() + 0.0002f * static_cast<float>(i)), rng.range(0.045f, 0.085f), 0.5f, 1.0f);
    }
    for (Vertex& v : b.vertices) {
        v.p = Vec3{v.p.x, v.p.z + 0.5f, v.p.y};
        v.n = Vec3{v.n.x, v.n.z, v.n.y};
    }
}

bool buildLitter(Builder& b, Rng& rng, PlantKind kind, int variant) {
    switch (kind) {
        case PlantKind::DeadBranch: deadBranch(b, rng, variant); return true;
        case PlantKind::Twigs: twigs(b, rng, variant); return true;
        case PlantKind::LeafLitter: leafLitter(b, rng, variant); return true;
        case PlantKind::PineCones: pineCones(b, rng, variant); return true;
        case PlantKind::Mushrooms: mushrooms(b, rng, variant); return true;
        case PlantKind::Stones: stones(b, rng, variant); return true;
        case PlantKind::Pebbles: pebbles(b, rng, variant); return true;
        default: return false;
    }
}

}  // namespace cramion::asset::plants
