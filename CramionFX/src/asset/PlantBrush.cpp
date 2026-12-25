// Arbustos, zarzas y matas grandes (PlantGenerator.h). Todos los arbustos salen
// del mismo esqueleto con otras medidas:
//
//   - La copa es un elipsoide con bultos y huecos, distinto en cada forma.
//   - Del pie salen varios tallos que se abren; de ellos, ramas hacia toda la
//     copa; y de las ramas, una ramita por cada punta con hojas. Las puntas se
//     reparten por la superficie y algunas por dentro.
//   - De cerca, cada ramita lleva sus hojas de verdad (Dress). A media distancia
//     es una pieza doblada con el dibujo de esas mismas hojas (buildPlantCluster);
//     de lejos, lo es cada rama; y muy lejos quedan unas pocas para toda la copa.
//   - La normal de las hojas sigue la copa y la oclusion crece hacia el centro y
//     hacia el pie: la mata se lee como un volumen con luz y sombra, no como un
//     monton de hojas sueltas.

#include "PlantBrush.h"

#include <cstddef>

namespace cramion::asset::plants {

namespace {

constexpr float kTwoPi = 2.0f * kPi;

Vec3 unit(const Vec3& v, const Vec3& otherwise = kUp) {
    const float l = core::length(v);
    return l > 1e-6f ? v * (1.0f / l) : otherwise;
}
Vec3 randomUnit(Rng& rng) {
    const float y = rng.range(-1.0f, 1.0f);
    const float r = std::sqrt(std::max(1.0f - y * y, 0.0f));
    return aroundY(rng.next() * kTwoPi) * r + kUp * y;
}
Look shaded(const Look& look, float tone) {
    Look l = look;
    l.base = l.base * tone;
    l.tip = l.tip * tone;
    return l;
}
Look clusterLook(const Look& leaf, int layer) {
    Look l = leaf;
    l.material = static_cast<PlantMaterial>(kPlantClusterMaterial + layer);
    // El dibujo ya lleva el paso de la base a la punta de cada hoja.
    l.base = l.tip = clusterColor(layer);
    return l;
}
Look woodLook(const Vec3& base, const Vec3& tip) {
    Look l = stemLook(base * 1.2f, tip * 1.2f);
    l.material = PlantMaterial::Wood;
    l.tint = 0.0f;
    l.drying = 0.08f;
    l.translucency = 0.0f;
    l.roughness = 0.86f;
    return l;
}

// Curva de `from` a `to` que sale hacia `control`, con algun quiebro.
Builder::Path curve(const Vec3& from, const Vec3& control, const Vec3& to, float wobble = 0.0f, float phase = 0.0f) {
    Builder::Path way;
    const Vec3 along = unit(to - from);
    const Vec3 side = anySide(along);
    const Vec3 other = core::cross(along, side);
    for (std::size_t i = 0; i <= 12; ++i) {
        const float t = static_cast<float>(i) / 12.0f;
        const float s = 1.0f - t;
        const float bend = wobble * std::sin(kPi * t);
        way.p[i] = from * (s * s) + control * (2.0f * s * t) + to * (t * t) +
                   side * (bend * std::sin(7.0f * t + phase * 6.28f)) + other * (bend * std::sin(9.0f * t + phase * 17.0f));
    }
    for (std::size_t i = 0; i <= 12; ++i) {
        const std::size_t a = i > 0 ? i - 1 : 0;
        const std::size_t b = i < 12 ? i + 1 : 12;
        way.d[i] = unit(way.p[b] - way.p[a], along);
    }
    return way;
}

// --- Las hojas ---

// Una hoja pequena: pie, una o dos filas y punta (2 o 4 triangulos).
struct LeafShape {
    int rows = 2;
    float t1 = 0.28f, w1 = 0.86f;  // donde y cuanto mide de ancho cada fila (1 = la anchura)
    float t2 = 0.68f, w2 = 0.86f;
};
constexpr LeafShape kOval{2, 0.27f, 0.86f, 0.68f, 0.88f};
constexpr LeafShape kNarrow{2, 0.3f, 0.95f, 0.66f, 0.74f};
constexpr LeafShape kThorn{1, 0.12f, 1.0f, 0.0f, 0.0f};

void smallLeaf(Builder& b, const Vec3& base, const Vec3& dir, const Vec3& side, float length, float width, float droop,
               float fold, const LeafShape& shape, const Look& look, float ao0, float ao1, float phase) {
    const auto at = [&](float t) { return base + dir * (length * t) - kUp * (droop * length * t * t * 0.5f); };
    const auto along = [&](float t) { return unit(dir - kUp * (droop * t)); };
    const auto up = [&](float t) { return unit(core::cross(side, along(t))); };
    const auto color = [&](float t) { return core::lerp(look.base, look.tip, t); };
    const float half = 0.5f * width;
    if (shape.rows <= 1) {  // un pincho o una aguja: un rombo doblado
        const int foot = b.add(at(0.0f), up(0.0f), color(0.0f), ao0, 0.0f, 0.0f, phase, look);
        const Vec3 n = up(shape.t1);
        const Vec3 p = at(shape.t1) + n * (half * fold);
        const int left = b.add(p - side * half, n + side * fold, color(shape.t1), mixf(ao0, ao1, shape.t1), -1.0f, shape.t1, phase, look);
        const int right = b.add(p + side * half, n - side * fold, color(shape.t1), mixf(ao0, ao1, shape.t1), 1.0f, shape.t1, phase, look);
        const int tip = b.add(at(1.0f), up(1.0f), color(1.0f), ao1, 0.0f, 1.0f, phase, look);
        b.tri(foot, left, tip);
        b.tri(foot, tip, right);
        return;
    }
    const int foot = b.add(at(0.0f), up(0.0f), color(0.0f), ao0, 0.0f, 0.0f, phase, look);
    std::array<int, 4> edge{};
    for (int row = 0; row < 2; ++row) {
        const float t = row == 0 ? shape.t1 : shape.t2;
        const float w = half * (row == 0 ? shape.w1 : shape.w2);
        const Vec3 n = up(t);
        const Vec3 p = at(t) + n * (w * fold);
        const float ao = mixf(ao0, ao1, t);
        edge[static_cast<std::size_t>(row * 2)] = b.add(p - side * w, n + side * fold, color(t), ao, -shape.w1, t, phase, look);
        edge[static_cast<std::size_t>(row * 2 + 1)] = b.add(p + side * w, n - side * fold, color(t), ao, shape.w1, t, phase, look);
    }
    const int tip = b.add(at(1.0f), up(1.0f), color(1.0f), ao1, 0.0f, 1.0f, phase, look);
    b.tri(foot, edge[0], edge[1]);
    b.tri(edge[0], edge[2], edge[1]);
    b.tri(edge[1], edge[2], edge[3]);
    b.tri(edge[2], tip, edge[3]);
}

// Como se viste una ramita.
struct Dress {
    int leaves = 14;
    float length = 0.024f, width = 0.013f;  // m
    float from = 0.12f;       // donde empiezan (parte de la ramita)
    float open = 0.95f;       // radianes que se abren de ella
    float spiral = kGolden;   // giro de un nudo al siguiente
    int per_node = 1;         // 2 = opuestas
    float droop = 0.25f, fold = 0.3f;
    LeafShape shape = kOval;
    Look look;
    float shade = 0.22f;      // diferencias de tono entre hojas
    float young = 0.35f;      // cuanto menores son las de la punta
    float face_up = 0.7f;     // cuanto buscan la luz (0 = salen como caigan)
    float (*profile)(float) = nullptr;  // hoja grande: su contorno, con el nervio y mas filas
};

// Una ramita con hojas, desde `t0` de su recorrido hasta la punta.
struct Sprig {
    Builder::Path way;
    float t0 = 0.0f;
    Vec3 outward{0.0f, 1.0f, 0.0f};
    float ao = 1.0f;
    float phase = 0.0f;
    float tone = 1.0f;
    float depth = 1.0f;  // 0 en el centro de la copa, 1 en la superficie
    bool dead = false;
    int index = 0;
};

void dressSprig(Builder& b, Rng& rng, const Sprig& s, const Dress& dress) {
    const int nodes = std::max(dress.leaves / std::max(dress.per_node, 1), 1);
    const Look dry = [&] {
        Look l = dress.look;
        l.base = Vec3{0.36f, 0.28f, 0.17f};
        l.tip = Vec3{0.47f, 0.38f, 0.24f};
        l.tint = 0.0f;
        l.translucency *= 0.4f;
        return l;
    }();
    for (int node = 0; node < nodes; ++node) {
        const float f = (static_cast<float>(node) + 0.5f) / static_cast<float>(nodes);
        const float t = mixf(s.t0, 1.0f, mixf(dress.from, 1.0f, f));
        const Vec3 p = s.way.at(t);
        const Vec3 d = s.way.dirAt(t);
        const Vec3 x = anySide(d);
        const Vec3 y = core::cross(d, x);
        for (int k = 0; k < dress.per_node; ++k) {
            const float around = static_cast<float>(node) * dress.spiral + static_cast<float>(k) * kPi + s.phase * kTwoPi + rng.spread(0.3f);
            const Vec3 out = x * std::cos(around) + y * std::sin(around);
            const float open = dress.open * mixf(1.0f, 0.62f, f) * rng.range(0.8f, 1.2f);
            const Vec3 dir = unit(d * std::cos(open) + out * std::sin(open));
            // La cara, hacia fuera y hacia la luz.
            const Vec3 want = unit(core::lerp(out, s.outward * 0.55f + kUp * 0.65f, dress.face_up) + randomUnit(rng) * 0.32f);
            Vec3 side = core::cross(want, dir);
            side = unit(side, x);
            const float size = mixf(1.0f, 1.0f - dress.young, f * f) * rng.range(0.78f, 1.16f);
            const float tone = s.tone * (1.0f + rng.spread(dress.shade)) * mixf(0.92f, 1.06f, f);
            const Look look = shaded(s.dead ? dry : dress.look, tone);
            const float ao = s.ao * mixf(0.72f, 1.0f, f);
            if (dress.profile != nullptr) {
                Leaf l;
                l.base = p;
                l.dir = dir;
                l.side = side;
                l.length = dress.length * size;
                l.width = dress.width * size;
                l.droop = dress.droop * rng.range(0.5f, 1.5f);
                l.twist = rng.spread(0.5f);
                l.fold = dress.fold;
                l.profile = dress.profile;
                l.segments = 5;
                l.rib = true;
                l.row_power = 1.0f;
                l.ao0 = ao * 0.86f;
                l.ao1 = ao;
                b.leaf(l, look, s.phase);
                continue;
            }
            smallLeaf(b, p, dir, side, dress.length * size, dress.width * size, dress.droop * rng.range(0.5f, 1.5f), dress.fold,
                      dress.shape, look, ao * 0.86f, ao, s.phase);
        }
    }
}

// Una pieza doblada por su eje con el dibujo de la capa `layer`: la ramita (o
// la rama) entera.
void clusterCard(Builder& b, const Vec3& foot, const Vec3& dir, const Vec3& normal, float length, float width, const Look& look,
                 float ao0, float ao1, float phase, float bend = 0.22f, bool folded = true) {
    const Vec3 d = unit(dir);
    Vec3 side = unit(core::cross(normal, d), anySide(d));
    const Vec3 n = unit(core::cross(d, side));
    const float half = 0.5f * width;
    const Vec3 lift = n * (half * bend);
    const Vec3 low = foot;
    const Vec3 high = foot + d * length;
    if (!folded) {
        b.card(foot + d * (length * 0.5f), side * half, d * (length * 0.5f), n, look, phase, ao0, ao1);
        return;
    }
    const int a = b.add(low - side * half - lift, n - side * bend, look.base, ao0 * 0.94f, -1.0f, 0.0f, phase, look);
    const int c = b.add(low + lift, n, look.base, ao0, 0.0f, 0.0f, phase, look);
    const int e = b.add(low + side * half - lift, n + side * bend, look.base, ao0 * 0.94f, 1.0f, 0.0f, phase, look);
    const int f = b.add(high - side * half - lift, n - side * bend, look.tip, ao1 * 0.94f, -1.0f, 1.0f, phase, look);
    const int g = b.add(high + lift, n, look.tip, ao1, 0.0f, 1.0f, phase, look);
    const int h = b.add(high + side * half - lift, n + side * bend, look.tip, ao1 * 0.94f, 1.0f, 1.0f, phase, look);
    b.tri(a, c, f);
    b.tri(c, g, f);
    b.tri(c, e, g);
    b.tri(e, h, g);
}

// --- El esqueleto ---

struct Crown {
    Vec3 center;
    float up = 0.5f, down = 0.4f, radius = 0.6f;
    float skirt = 0.0f;  // cuanto se ensancha por abajo (las matas tapadas hasta el suelo)
    std::array<Vec3, 9> bump{};
    std::array<float, 9> amount{};

    float scaleAt(const Vec3& u) const {
        float s = 1.0f;
        for (std::size_t i = 0; i < bump.size(); ++i) s += amount[i] * smooth(0.45f, 1.0f, core::dot(u, bump[i]));
        return std::clamp(s, 0.68f, 1.3f);
    }
    // `u` unitario; `depth` 0 en el centro, 1 en la superficie.
    Vec3 at(const Vec3& u, float depth) const {
        const float s = scaleAt(u) * depth;
        const float wide = radius * s * (u.y < 0.0f ? 1.0f + skirt * u.y * u.y : 1.0f);
        return center + Vec3{u.x * wide, u.y * (u.y > 0.0f ? up : down) * s, u.z * wide};
    }
    // Un punto respecto al centro, sin lo que se ensancha por abajo.
    Vec3 local(const Vec3& p) const {
        Vec3 d = p - center;
        const float t = clamp01(-d.y / std::max(down, 1e-3f));
        const float wide = 1.0f + skirt * t * t;
        d.x /= wide;
        d.z /= wide;
        return d;
    }
    Vec3 outward(const Vec3& p) const {
        const Vec3 d = local(p);
        const float v = d.y > 0.0f ? up : down;
        // (Algo hacia arriba: a lo de abajo tambien le llega luz del cielo y del suelo.)
        return unit(Vec3{d.x / (radius * radius), d.y / (v * v), d.z / (radius * radius)} * radius + kUp * 0.22f);
    }
    float depth(const Vec3& p) const {
        const Vec3 d = local(p);
        const float v = d.y > 0.0f ? up : down;
        const Vec3 q{d.x / radius, d.y / v, d.z / radius};
        const float l = core::length(q);
        return l < 1e-4f ? 0.0f : l / scaleAt(q * (1.0f / l));
    }
    // Lo que le llega del cielo a un punto de la mata: poco en el centro y en el pie.
    float open(const Vec3& p) const {
        const float inside = mixf(0.34f, 1.0f, smooth(0.35f, 0.98f, depth(p)));
        const float height = clamp01(p.y / std::max(center.y + up, 0.05f));
        return inside * mixf(0.58f, 1.0f, smooth(0.0f, 0.62f, height));
    }
};

struct Bush {
    float height = 1.2f, radius = 0.6f;  // m, de la copa
    float low = 0.2f;          // donde empieza la copa (parte del alto)
    float belly = 0.42f;       // a que altura de ella es mas ancha
    float skirt = 0.0f;        // cuanto se ensancha por abajo
    float lumps = 0.24f;
    int stems = 6;
    float foot = 0.085f;       // radio del pie (m)
    float stem_radius = 0.011f;
    float straight = 0.36f;    // cuanto tardan los tallos en abrirse (0 = en estrella)
    float wobble = 0.03f;
    int branches = 30;
    int tips = 190;
    float inner = 0.26f;       // parte de las ramitas que quedan por dentro
    float lowest = -0.62f;     // hasta donde bajan (seno de la elevacion desde el centro de la copa)
    float sprig = 0.13f;       // largo de cada una (m)
    float rise = 0.45f;        // cuanto se levantan las puntas
    float dead = 0.05f;        // ramitas secas
    int cover = 150;           // ramitas de una pieza que cierran la copa, detras de las de verdad
    int fill = 56;             // y ramas enteras, mas adentro
    Look wood;
    Look twig;
    Dress dress;
    int layer = 0;             // de buildPlantCluster: la de la ramita; la siguiente, la de la rama
    float volume = 0.66f;      // cuanto sigue la normal de las hojas a la copa
    bool airy = false;         // rala: a media distancia, aun ramita a ramita
    float limbs = 1.0f;        // tamano de sus ramas de una pieza (las matas pequenas)
    float card_tone = 1.0f;    // y su tono (las que usan los dibujos de otra, con la hoja mas clara)
};

// Para que un nivel no se distinga del siguiente: cuanto se agrandan las piezas
// del nivel 1, del 2 y del 3 de un arbusto y su tono respecto al de cerca.
// Medido: con el mismo sol, la silueta ocupa lo mismo y tiene la misma luz.
struct LodMatch {
    float near_size, near_tone, mid_size, mid_tone, far_size, far_tone;
};
constexpr std::array<LodMatch, 9> kLodMatch = {{
    {1.223f, 0.997f, 0.757f, 0.972f, 1.395f, 0.995f},  // Boj y lentisco
    {1.390f, 1.024f, 0.749f, 1.031f, 1.397f, 1.036f},  // Jara
    {1.700f, 1.026f, 1.346f, 1.028f, 1.700f, 0.961f},  // Retama
    {1.519f, 0.984f, 1.101f, 1.034f, 1.700f, 1.043f},  // Aulaga (tojo)
    {1.142f, 0.997f, 0.773f, 1.024f, 1.329f, 1.008f},  // Espino
    {1.700f, 1.001f, 1.039f, 1.008f, 1.700f, 1.076f},  // Romero
    {1.700f, 0.950f, 0.911f, 1.012f, 1.670f, 1.049f},  // Brezo alto
    {1.536f, 1.020f, 0.783f, 1.006f, 1.379f, 0.989f},  // Sauce de ribera
    {0.817f, 1.020f, 1.090f, 0.981f, 1.039f, 0.953f},  // Brote de arbol
}};

Crown makeCrown(Rng& rng, const Bush& s) {
    Crown c;
    const float bottom = s.height * s.low;
    const float middle = mixf(bottom, s.height, s.belly);
    c.center = Vec3{rng.spread(0.12f) * s.radius, middle, rng.spread(0.12f) * s.radius};
    c.up = s.height - middle;
    c.down = middle - bottom;
    c.radius = s.radius;
    c.skirt = s.skirt;
    for (std::size_t i = 0; i < c.bump.size(); ++i) {
        const float yaw = (static_cast<float>(i) + rng.next()) * kGolden;
        const float y = rng.range(-0.35f, 0.95f);
        const float r = std::sqrt(1.0f - y * y);
        c.bump[i] = Vec3{std::cos(yaw) * r, y, std::sin(yaw) * r};
        c.amount[i] = (i % 2 == 0 ? 1.0f : -0.85f) * rng.range(0.4f, 1.0f) * s.lumps;
    }
    return c;
}

// La direccion `i` de `count`, repartidas por igual desde arriba hasta `lowest`.
Vec3 spreadOut(int i, int count, float lowest, float turn) {
    const float y = 1.0f - (1.0f - lowest) * (static_cast<float>(i) + 0.5f) / static_cast<float>(count);
    const float r = std::sqrt(std::max(1.0f - y * y, 0.0f));
    return aroundY(turn + static_cast<float>(i) * kGolden) * r + kUp * y;
}
int stepFor(int count) {  // para recorrerlas todas salteadas
    int step = std::max(static_cast<int>(static_cast<float>(count) * 0.618f), 1);
    const auto shares = [&](int a) {
        for (int d = 2; d <= a; ++d) {
            if (a % d == 0 && count % d == 0) return true;
        }
        return false;
    };
    while (step > 1 && shares(step)) --step;
    return step;
}

struct Limb {
    Builder::Path way;
    float r0 = 0.01f, r1 = 0.004f;
};

void limb(Builder& b, const Limb& l, const Look& look, int sides, int segments, float ao0, float ao1, float phase, float from = 0.0f) {
    Builder::Stem s;
    s.radius0 = l.r0;
    s.radius1 = l.r1;
    s.sides = sides;
    s.segments = segments;
    s.ao0 = ao0;
    s.ao1 = ao1;
    b.stem(s, l.way, look, phase, from, 1.0f);
}

// Donde conviene que nazca una rama que va a `to`: el punto mas cercano de las
// que hay, mejor por debajo de ella y que no este mas afuera.
struct Fork {
    std::size_t limb = 0;
    float t = 0.5f;
};
Fork nearest(const std::vector<Limb>& limbs, const Vec3& to, const Vec3& center, float first) {
    Fork best;
    float best_cost = 1e9f;
    const float reach = core::length(to - center);
    for (std::size_t i = 0; i < limbs.size(); ++i) {
        for (int k = static_cast<int>(first * 12.0f); k <= 12; ++k) {
            const Vec3& p = limbs[i].way.p[static_cast<std::size_t>(k)];
            const float above = std::max(p.y - to.y + 0.03f, 0.0f);
            const float beyond = std::max(core::length(p - center) - reach, 0.0f);
            const float cost = core::length(to - p) + above * 1.6f + beyond * 1.2f;
            if (cost < best_cost) {
                best_cost = cost;
                best = Fork{i, static_cast<float>(k) / 12.0f};
            }
        }
    }
    return best;
}

// La normal de las hojas, hacia la de la copa (por las dos caras la misma).
void followCrown(Builder& b, std::size_t from, const Crown& crown, float amount) {
    for (std::size_t i = from; i < b.vertices.size(); ++i) {
        Vertex& v = b.vertices[i];
        if (v.material == PlantMaterial::Wood || v.material == PlantMaterial::Stem) continue;
        const Vec3 out = crown.outward(v.p);
        Vec3 n = unit(v.n);
        if (core::dot(n, out) < 0.0f) n = -n;
        v.n = unit(core::lerp(n, out, amount));
    }
}

struct NoExtra {
    void operator()(Builder&, Rng&, const Sprig&) const {}
};

// `extra`: flores, bayas o pinchos de cada ramita (en todos los niveles).
template <typename Extra = NoExtra>
void bush(Builder& b, Rng& rng, const Bush& s, const Extra& extra = {}) {
    const std::size_t first_vertex = b.vertices.size();
    const Crown crown = makeCrown(rng, s);
    const float turn = rng.next() * kTwoPi;

    // Los tallos: del pie a algo mas de media copa.
    std::vector<Limb> stems;
    for (int i = 0; i < s.stems; ++i) {
        const float out = std::sqrt((static_cast<float>(i) + 0.35f) / static_cast<float>(s.stems));
        const float yaw = turn + static_cast<float>(i) * kGolden + rng.spread(0.35f);
        const Vec3 u = unit(tilted(yaw, mixf(0.05f, 1.25f, out)) + kUp * 0.12f);
        const Vec3 to = crown.at(u, rng.range(0.5f, 0.68f));
        const Vec3 from = aroundY(yaw) * (s.foot * out) - kUp * (0.05f + 0.03f * s.height);
        Vec3 control = core::lerp(from, to, 0.5f);
        control.x *= 1.0f - s.straight * 0.75f;
        control.z *= 1.0f - s.straight * 0.75f;
        control.y = mixf(control.y, to.y, 0.35f * s.straight);
        Limb l;
        l.way = curve(from, control, to, s.wobble, rng.next());
        l.r0 = s.stem_radius * mixf(1.2f, 0.78f, out) * rng.range(0.85f, 1.15f);
        l.r1 = l.r0 * 0.24f;
        stems.push_back(l);
    }
    // Las ramas.
    std::vector<Limb> branches;
    std::vector<Vec3> branch_out;
    for (int i = 0; i < s.branches; ++i) {
        const Vec3 u = unit(spreadOut(i, s.branches, s.lowest * 0.9f, turn + 1.1f) + randomUnit(rng) * 0.14f);
        Vec3 to = crown.at(u, rng.range(0.66f, 0.82f));
        to.y = std::max(to.y, 0.05f * s.height);
        const Fork fork = nearest(stems, to, crown.center, 0.25f);
        const Limb& parent = stems[fork.limb];
        const Vec3 from = parent.way.at(fork.t);
        const float length = core::length(to - from);
        const Vec3 control = from + unit(parent.way.dirAt(fork.t) + kUp * 0.25f) * (length * 0.38f) + (to - from) * 0.18f;
        Limb l;
        l.way = curve(from, control, to, s.wobble * 0.7f, rng.next());
        l.r0 = std::min(mixf(parent.r0, parent.r1, fork.t) * 0.66f, s.stem_radius * 0.6f);
        l.r1 = l.r0 * 0.3f;
        branches.push_back(l);
        branch_out.push_back(crown.outward(to));
    }
    // Las ramitas con hojas.
    std::vector<Sprig> sprigs;
    std::vector<std::size_t> owner;
    std::vector<float> twig_radius;
    const int step = stepFor(s.tips);
    for (int i = 0; i < s.tips; ++i) {
        const int k = (i * step) % s.tips;
        const Vec3 u = unit(spreadOut(k, s.tips, s.lowest, turn + 0.4f) + randomUnit(rng) * 0.1f);
        const bool inside = rng.next() < s.inner;
        const float depth = inside ? rng.range(0.42f, 0.8f) : rng.range(0.84f, 1.04f);
        Vec3 to = crown.at(u, depth);
        to.y = std::max(to.y, rng.range(0.03f, 0.08f));
        const Fork fork = nearest(branches, to, crown.center, 0.3f);
        const Limb& parent = branches[fork.limb];
        const Vec3 from = parent.way.at(fork.t);
        const float length = core::length(to - from);
        Sprig q;
        q.outward = crown.outward(to);
        const Vec3 end = unit(core::lerp(q.outward, kUp, s.rise) + randomUnit(rng) * 0.34f);
        q.way = curve(from, to - end * std::max(length * 0.45f, s.sprig * 0.55f), to, s.wobble * 0.3f, rng.next());
        q.t0 = 1.0f - std::min(s.sprig * rng.range(0.85f, 1.2f) / std::max(length, 1e-3f), 1.0f);
        q.depth = depth;
        q.ao = crown.open(to);
        q.phase = rng.next();
        q.tone = rng.range(0.86f, 1.13f) * mixf(0.86f, 1.05f, smooth(0.4f, 1.0f, depth));
        q.dead = rng.next() < s.dead * (inside ? 2.5f : 1.0f);
        q.index = i;
        sprigs.push_back(q);
        owner.push_back(fork.limb);
        twig_radius.push_back(std::min(mixf(parent.r0, parent.r1, fork.t) * 0.7f, 0.0022f));
    }

    // --- Lo que se ve de el en cada nivel ---
    for (std::size_t i = 0; i < stems.size(); ++i) {
        const float phase = static_cast<float>(i) * 0.37f - std::floor(static_cast<float>(i) * 0.37f);
        if (b.lod == 3 && i % 2 == 1) continue;
        limb(b, stems[i], s.wood, b.count(6, 4, 3) - (b.lod == 3 ? 1 : 0), b.lod == 3 ? 1 : b.count(7, 4, 2), 0.42f, 0.42f, phase);
    }
    if (b.lod <= 1) {
        for (std::size_t i = 0; i < branches.size(); ++i) {
            const float ao = crown.open(branches[i].way.at(0.8f)) * 0.8f;
            limb(b, branches[i], s.wood, b.lod == 0 ? 4 : 3, b.lod == 0 ? 4 : 2, 0.36f, ao, static_cast<float>(i % 7) / 7.0f);
        }
    }
    Rng own(rng.state ^ 0x5bd1e995u);
    const ClusterExtent sprig_size = clusterExtent(s.layer);
    const ClusterExtent limb_size = clusterExtent(s.layer + 1);
    const Look sprig_look = shaded(clusterLook(s.dress.look, s.layer), s.card_tone);
    const Look limb_look = shaded(clusterLook(s.dress.look, s.layer + 1), s.card_tone);
    const LodMatch& match = kLodMatch[static_cast<std::size_t>(s.layer / 2)];
    const float sprig_scale = b.lod == 0 ? 1.0f : (b.lod == 1 ? match.near_size : (b.lod == 2 ? match.mid_size : match.far_size * 1.7f));
    const float sprig_tone = b.lod == 0 ? 1.0f : (b.lod == 1 ? match.near_tone : (b.lod == 2 ? match.mid_tone : match.far_tone));
    const bool by_sprig = b.lod <= 1 || s.airy;
    // Una pieza grande no cuelga por debajo de la copa: se acorta por el pie.
    const float hem = crown.center.y - crown.down * 0.97f;
    const auto trimmed = [hem](Vec3& foot, const Vec3& d, float& length) {
        if (foot.y >= hem || d.y < 0.05f) return;
        const float cut = std::min((hem - foot.y) / d.y, length * 0.55f);
        foot += d * cut;
        foot.y = std::max(foot.y, hem);
        length -= cut;
    };
    // Ni se mete de lado en el suelo: las bajas se tumban, con el ancho en horizontal.
    const auto levelled = [hem](const Vec3& foot, const Vec3& d, float length, const Vec3& face, float width) {
        const Vec3 side = unit(core::cross(face, d), anySide(d));
        const float sink = std::abs(side.y) * width * 0.5f;
        const float room = std::max(foot.y + d.y * length * 0.3f - hem, 0.0f);
        if (sink <= room) return face;
        const Vec3 flat = unit(core::cross(d, core::cross(kUp, d)), kUp);
        return unit(core::lerp(flat, face, room / sink), flat);
    };
    for (std::size_t i = 0; i < sprigs.size() && by_sprig; i += b.lod == 3 ? 2 : 1) {
        const Sprig& q = sprigs[i];
        Rng leaf_rng(own.state + static_cast<std::uint32_t>(i) * 977u);
        const Vec3 start = q.way.at(q.t0);
        const Vec3 end = q.way.at(1.0f);
        if (b.lod == 3 && end.y < hem + 0.3f * (crown.center.y - hem)) continue;  // (tan grandes, irian por el suelo)
        if (b.lod == 0 && q.depth > 0.82f) {
            Limb twig;
            twig.way = q.way;
            twig.r0 = twig_radius[i];
            twig.r1 = 0.0007f;
            limb(b, twig, q.dead ? s.wood : s.twig, 3, 2, q.ao * 0.6f, q.ao * 0.9f, q.phase);
            dressSprig(b, leaf_rng, q, s.dress);
        } else {
            const Vec3 d = unit(end - start, q.outward);
            const Vec3 face = unit(q.outward * 0.8f + kUp * 0.35f + randomUnit(leaf_rng) * 0.55f);
            const float length = core::length(end - start);
            const float natural = length / std::max(sprig_size.length, 1e-3f);
            const float scale = natural * sprig_scale;
            // (Si crece, hacia dentro: la punta se queda donde esta.)
            Vec3 foot = start + d * ((sprig_size.height - sprig_size.below) * natural - sprig_size.height * scale);
            float piece = sprig_size.height * scale;
            if (b.lod > 0) trimmed(foot, d, piece);
            Look look = shaded(sprig_look, q.tone * sprig_tone);
            if (q.dead) look.base = look.tip = Vec3{0.42f, 0.33f, 0.2f};
            const float width = sprig_size.width * std::max(scale, 0.8f);
            clusterCard(b, foot, d, b.lod > 0 ? levelled(foot, d, piece, face, width) : face, piece, width, look,
                        q.ao * 0.7f, q.ao, q.phase, 0.3f, q.depth > 0.8f && b.lod <= 2);
            if (b.lod == 1 && q.depth > 0.82f) {
                // Otra que la cruza: las hojas salen a todos los lados de la ramita.
                const Vec3 across = unit(core::cross(d, face) + face * leaf_rng.range(0.1f, 0.5f), face);
                clusterCard(b, foot + d * (piece * 0.05f), unit(d + randomUnit(leaf_rng) * 0.18f), across,
                            piece * 0.95f, sprig_size.width * std::max(scale, 0.8f), shaded(look, 0.94f), q.ao * 0.7f, q.ao, q.phase,
                            0.3f, false);
            }
        }
        extra(b, leaf_rng, q);
    }
    if (b.lod <= 1) {
        // Lo que cierra la copa: ramitas y ramas de una pieza entre las hojas de
        // verdad y el centro, cada vez mas a la sombra. Sin ellas la mata se
        // veia transparente.
        const int cover = s.cover * 8 / 5;
        for (int i = 0; i < cover; ++i) {
            const Vec3 u = unit(spreadOut(i, cover, s.lowest, turn + 2.0f) + randomUnit(own) * 0.2f);
            const Vec3 p = crown.at(u, own.range(0.66f, 0.97f));
            const Vec3 out = crown.outward(p);
            const Vec3 d = unit(core::lerp(out, kUp, s.rise) + randomUnit(own) * 0.6f);
            const float ao = crown.open(p) * 0.94f;
            const float size = own.range(0.95f, 1.25f);
            clusterCard(b, p - d * (sprig_size.height * size * 0.75f), d, unit(out + randomUnit(own) * 0.7f), sprig_size.height * size,
                        sprig_size.width * size, shaded(sprig_look, sprig_tone * own.range(0.84f, 1.03f)), ao * 0.78f, ao, own.next(), 0.3f, b.lod == 0);
        }
        const int fill = s.fill * 2;
        for (int i = 0; i < fill; ++i) {
            const Vec3 u = unit(spreadOut(i, fill, s.lowest, turn + 0.9f) + randomUnit(own) * 0.2f);
            const Vec3 p = crown.at(u, own.range(0.34f, 0.8f));
            const Vec3 out = crown.outward(p);
            const Vec3 d = unit(core::lerp(out, kUp, s.rise) + randomUnit(own) * 0.7f);
            const float ao = crown.open(p) * 0.86f;
            const float size = own.range(0.8f, 1.05f);
            const float whole = size * s.limbs;
            clusterCard(b, p - d * (limb_size.height * whole * 0.6f), d, unit(out + randomUnit(own) * 0.8f), limb_size.height * whole, limb_size.width * whole,
                        shaded(limb_look, sprig_tone * own.range(0.76f, 0.94f)), ao * 0.8f, ao, own.next(), 0.3f, b.lod == 0);
        }
    }
    if (!by_sprig) {
        // Una rama por pieza; muy lejos, unas pocas para toda la copa. Llegan
        // hasta donde llegan sus ramitas: la silueta es la de cerca.
        const int groups = b.lod == 2 ? s.branches : std::max(s.branches * 3 / 5, 12);
        const float bigger = b.lod == 2 ? match.mid_size : std::sqrt(static_cast<float>(s.branches) / static_cast<float>(groups)) * match.far_size;
        const float tone = b.lod == 2 ? match.mid_tone : match.far_tone;
        for (int i = 0; i < groups; ++i) {
            const std::size_t branch = static_cast<std::size_t>(b.lod == 2 ? i : (i * s.branches) / groups);
            Vec3 middle{0.0f, 0.0f, 0.0f};
            float count = 0.0f;
            for (std::size_t k = 0; k < sprigs.size(); ++k) {
                if (owner[k] != branch || sprigs[k].depth < 0.82f) continue;
                middle += sprigs[k].way.at(1.0f);
                count += 1.0f;
            }
            middle = count > 0.0f ? middle * (1.0f / count) : crown.at(unit(branches[branch].way.at(1.0f) - crown.center), 0.92f);
            float reach = 0.0f;
            for (std::size_t k = 0; k < sprigs.size(); ++k) {
                if (owner[k] == branch && sprigs[k].depth >= 0.82f) reach = std::max(reach, core::length(sprigs[k].way.at(1.0f) - middle));
            }
            reach = std::clamp(reach * 0.95f + s.sprig * 0.3f, 0.14f * s.radius + s.sprig * 0.4f, 0.5f * s.radius + s.sprig * 0.3f) * bigger;
            const Vec3 out = crown.outward(middle);
            const float height = reach * 2.0f;
            const float width = height * std::clamp(limb_size.width / limb_size.height, 0.6f, 1.1f);
            const int pieces = b.lod == 2 ? 2 : 1;
            for (int piece = 0; piece < pieces; ++piece) {
                Rng card(own.state + static_cast<std::uint32_t>(i * 7 + piece) * 1973u);
                Vec3 d = unit(core::lerp(out, kUp, mixf(s.rise, 0.8f, 0.35f)) + randomUnit(card) * 0.4f);
                d = unit(Vec3{d.x, std::max(d.y, 0.25f), d.z});  // (las de abajo, sin meterse en el suelo)
                const Vec3 face = piece == 0 ? unit(out + randomUnit(card) * 0.35f) : unit(core::cross(out, d) + randomUnit(card) * 0.3f);
                const Vec3 high = core::lerp(middle, crown.center, piece == 0 ? 0.0f : 0.1f) + d * (s.sprig * 0.12f);
                Vec3 foot = high - d * height;
                float length = height;
                trimmed(foot, d, length);
                const float ao = crown.open(middle);
                clusterCard(b, foot, d, levelled(foot, d, length, face, width), length, width,
                            shaded(limb_look, tone * card.range(0.9f, 1.08f)), ao * 0.72f, ao,
                            card.next(), 0.3f, b.lod == 2);
            }
        }
        // Y lo de dentro, para que no se vea el campo a traves de la mata.
        const int inside = b.lod == 2 ? 18 : 8;
        for (int i = 0; i < inside; ++i) {
            Rng card(own.state + static_cast<std::uint32_t>(i) * 3469u + 11u);
            const Vec3 u = unit(spreadOut(i, inside, s.lowest * 0.8f, turn + 0.9f) + randomUnit(card) * 0.2f);
            const Vec3 p = crown.at(u, card.range(0.25f, 0.55f));
            const Vec3 out = crown.outward(p);
            Vec3 d = unit(core::lerp(out, kUp, s.rise) + randomUnit(card) * 0.6f);
            d = unit(Vec3{d.x, std::max(d.y, 0.25f), d.z});
            const float height = crown.radius * (b.lod == 2 ? 0.8f : 1.05f) * card.range(0.85f, 1.1f);
            const float ao = crown.open(p) * 0.9f;
            Vec3 foot = p - d * (height * 0.55f);
            float length = height;
            trimmed(foot, d, length);
            const Vec3 face = unit(out + randomUnit(card) * 0.8f);
            const float width = height * std::clamp(limb_size.width / limb_size.height, 0.7f, 1.1f);
            clusterCard(b, foot, d, levelled(foot, d, length, face, width), length, width,
                        shaded(limb_look, tone * card.range(0.78f, 0.94f)), ao * 0.8f, ao, card.next(), 0.3f, false);
        }
        for (std::size_t i = 0; i < sprigs.size(); ++i) {
            Rng leaf_rng(own.state + static_cast<std::uint32_t>(i) * 977u);
            extra(b, leaf_rng, sprigs[i]);
        }
    }
    followCrown(b, first_vertex, crown, b.lod == 0 ? s.volume : 0.78f);
}

// --- Los arbustos ---

constexpr std::array<float, 3> kBig = {1.0f, 0.78f, 1.22f};  // el tamano de cada forma

Bush boxwoodBush(int variant) {
    Bush s;
    const float size = kBig[static_cast<std::size_t>(variant)];
    s.height = 1.02f * size;
    s.radius = 0.62f * size;
    s.low = 0.03f;
    s.skirt = 0.8f;
    s.belly = 0.46f;
    s.lumps = 0.3f;
    s.stems = 7;
    s.branches = 34;
    s.tips = variant == 1 ? 210 : 270;
    s.sprig = 0.125f;
    s.rise = 0.42f;
    s.lowest = -0.8f;
    s.cover = 230;
    s.fill = 64;
    s.wood = woodLook({0.33f, 0.28f, 0.22f}, {0.38f, 0.32f, 0.22f});
    s.twig = stemLook({0.33f, 0.32f, 0.18f}, {0.38f, 0.42f, 0.2f});
    s.twig.tint = 0.2f;
    s.dress.leaves = 17;
    s.dress.length = 0.027f;
    s.dress.width = 0.0145f;
    s.dress.per_node = 1;
    s.dress.open = 0.98f;
    s.dress.shape = kOval;
    s.dress.fold = 0.26f;
    s.dress.look = leafLook(PlantMaterial::Leaf, {0.268f, 0.363f, 0.147f}, {0.383f, 0.497f, 0.197f}, 0.3f, 0.36f);
    s.dress.look.tint = 0.3f;
    s.dress.look.drying = 0.18f;
    s.dress.look.flutter = 0.22f;
    s.layer = 0;
    return s;
}
void boxwood(Builder& b, Rng& rng, int variant) {
    // Lentisco: racimos de bayas rojas, y negras las maduras.
    const Look berry = petalLook({0.42f, 0.09f, 0.06f}, {0.55f, 0.13f, 0.08f}, 0.35f);
    bush(b, rng, boxwoodBush(variant), [&](Builder& o, Rng& own, const Sprig& q) {
        if (variant != 2 || q.index % 9 != 0 || q.depth < 0.8f || o.lod > 1) return;
        const Vec3 p = q.way.at(mixf(q.t0, 1.0f, 0.35f));
        for (int i = 0; i < (o.lod == 0 ? 9 : 2); ++i) {
            const Vec3 at = p + randomUnit(own) * 0.012f + q.outward * 0.012f;
            const float r = (o.lod == 0 ? 0.0028f : 0.006f) * own.range(0.8f, 1.2f);
            o.spindle(at - kUp * r, kUp, r * 2.0f, r, 1, o.lod == 0 ? 5 : 4, shaded(berry, own.next() < 0.35f ? 0.3f : 1.0f), q.phase, q.ao * 0.7f, q.ao);
        }
    });
}

Bush rockroseBush(int variant) {
    Bush s;
    const float size = kBig[static_cast<std::size_t>(variant)];
    s.height = 1.12f * size;
    s.radius = 0.6f * size;
    s.low = 0.09f;
    s.skirt = 0.6f;
    s.belly = 0.55f;
    s.lumps = 0.34f;
    s.stems = 8;
    s.straight = 0.4f;
    s.branches = 32;
    s.tips = variant == 1 ? 150 : 195;
    s.inner = 0.2f;
    s.sprig = 0.15f;
    s.rise = 0.62f;
    s.lowest = -0.7f;
    s.dead = 0.08f;
    s.cover = 120;
    s.fill = 40;
    s.wood = woodLook({0.30f, 0.20f, 0.14f}, {0.36f, 0.25f, 0.17f});
    s.twig = stemLook({0.36f, 0.30f, 0.18f}, {0.40f, 0.40f, 0.22f});
    s.twig.tint = 0.15f;
    s.dress.leaves = 16;
    s.dress.per_node = 2;
    s.dress.spiral = kPi * 0.5f;
    s.dress.length = 0.054f;
    s.dress.width = 0.0125f;
    s.dress.open = 0.82f;
    s.dress.droop = 0.4f;
    s.dress.fold = 0.35f;
    s.dress.shape = kNarrow;
    s.dress.look = leafLook(PlantMaterial::Leaf, {0.312f, 0.372f, 0.165f}, {0.432f, 0.497f, 0.226f}, 0.34f, 0.5f);
    s.dress.look.tint = 0.25f;
    s.dress.look.drying = 0.25f;
    s.dress.look.flutter = 0.25f;
    s.layer = 2;
    return s;
}
void rockrose(Builder& b, Rng& rng, int variant) {
    const Look petal = petalLook({0.80f, 0.79f, 0.70f}, {0.90f, 0.90f, 0.87f}, 0.7f);
    const Look blotch = petalLook({0.24f, 0.05f, 0.08f}, {0.36f, 0.09f, 0.12f}, 0.7f);
    const Look yolk = discLook({0.70f, 0.50f, 0.08f}, {0.86f, 0.68f, 0.14f});
    const Look bud = seedLook({0.35f, 0.33f, 0.18f}, {0.45f, 0.36f, 0.22f});
    bush(b, rng, rockroseBush(variant), [&](Builder& o, Rng& own, const Sprig& q) {
        const bool outer = q.depth > 0.86f && q.outward.y > 0.05f && !q.dead;
        if (!outer) return;
        if (q.index % (variant == 0 ? 5 : 7) == 0) {
            const Vec3 d = q.way.dirAt(1.0f);
            const Vec3 face = unit(d + q.outward * 0.7f + kUp * 0.3f + randomUnit(own) * 0.25f);
            const Vec3 at = q.way.at(1.0f) + d * 0.018f;
            Builder::Flower f;
            f.radius = own.range(0.027f, 0.034f);
            f.inner = 0.003f;
            f.petals = 5;
            f.petal_width = f.radius * 1.18f;
            f.cup = 0.34f;
            f.droop = 0.45f;
            f.segments = 3;
            f.disc = 0.0072f;
            f.disc_height = 0.005f;
            f.profile = [](float t) { return 0.2f + 0.8f * std::pow(std::sin(kPi * std::pow(clamp01(t * 0.9f + 0.02f), 1.1f)), 0.5f); };
            o.flower(at, face, f, petal, yolk, own);
            if (o.lod == 0) {
                // La mancha granate en la base de cada petalo.
                Builder::Flower m = f;
                m.radius = f.radius * 0.36f;
                m.petal_width = f.petal_width * 0.34f;
                m.disc = 0.0f;
                m.segments = 1;
                m.droop = 0.0f;
                o.flower(at + face * 0.0022f, face, m, blotch, yolk, own);
            }
        } else if (o.lod == 0 && q.index % 4 == 1) {
            const Vec3 d = q.way.dirAt(1.0f);
            o.spindle(q.way.at(1.0f), d, 0.013f, 0.0042f, 2, 5, bud, q.phase, q.ao * 0.8f, q.ao, 0.8f);
        }
    });
}

Bush broomBush(int variant) {
    Bush s;
    const float size = kBig[static_cast<std::size_t>(variant)];
    s.height = 1.48f * size;
    s.radius = 0.66f * size;
    s.low = 0.2f;
    s.skirt = 0.35f;
    s.belly = 0.62f;
    s.lumps = 0.3f;
    s.stems = 9;
    s.straight = 0.42f;
    s.foot = 0.07f;
    s.stem_radius = 0.012f;
    s.branches = 36;
    s.tips = variant == 1 ? 170 : 220;
    s.inner = 0.3f;
    s.sprig = 0.3f;
    s.rise = 0.74f;
    s.lowest = -0.75f;
    s.dead = 0.03f;
    s.cover = 190;
    s.fill = 60;
    s.wood = woodLook({0.34f, 0.29f, 0.20f}, {0.36f, 0.37f, 0.2f});
    s.twig = stemLook({0.348f, 0.42f, 0.168f}, {0.442f, 0.528f, 0.21f});
    s.twig.tint = 0.3f;
    s.twig.translucency = 0.12f;
    s.dress.leaves = 16;  // varillas verdes, casi sin hojas
    s.dress.length = 0.18f;
    s.dress.width = 0.005f;  // (a 4 m, un pixel: mas finas, la mata se veia medio transparente)
    s.dress.open = 0.3f;
    s.dress.droop = 0.1f;
    s.dress.fold = 0.5f;
    s.dress.young = 0.55f;
    s.dress.face_up = 0.4f;
    s.dress.shape = kThorn;
    s.dress.look = s.twig;
    s.dress.look.material = PlantMaterial::Blade;
    s.dress.look.flutter = 0.12f;
    s.dress.look.roughness = 0.5f;
    s.layer = 4;
    return s;
}
// Las flores de mariposa de la retama y la aulaga: quilla, alas y estandarte.
void peaFlower(Builder& b, Rng& rng, const Vec3& p, const Vec3& out, float size, const Look& yellow, float ao, float phase) {
    if (b.lod >= 2) {  // de lejos, unas cuantas en una pieza recortada
        const Vec3 x = anySide(out);
        const Vec3 y = core::cross(out, x);
        Look many = yellow;
        many.material = PlantMaterial::Cluster;
        b.card(p + out * (size * 0.4f), x * size, y * size, out, many, phase, ao * 0.9f, ao);
        return;
    }
    const Vec3 side = unit(core::cross(out, kUp + randomUnit(rng) * 0.3f));
    // (El estandarte, levantado; las alas, hacia delante.)
    smallLeaf(b, p, unit(out * 0.35f + kUp), side, size, size * 0.95f, -0.2f, 0.3f, kOval, yellow, ao * 0.85f, ao, phase);
    if (b.lod == 0) {
        for (int k = -1; k <= 1; k += 2) {
            smallLeaf(b, p + side * (static_cast<float>(k) * size * 0.1f), unit(out + kUp * 0.1f), unit(kUp + side * static_cast<float>(k)), size * 0.85f, size * 0.42f, 0.3f,
                      0.35f, kOval, shaded(yellow, 0.95f), ao * 0.85f, ao, phase);
        }
    }
}
void broom(Builder& b, Rng& rng, int variant) {
    const Look yellow = petalLook({0.80f, 0.69f, 0.06f}, {0.93f, 0.84f, 0.10f}, 0.55f);
    const int flowers = variant == 1 ? 2 : 5;
    bush(b, rng, broomBush(variant), [&](Builder& o, Rng& own, const Sprig& q) {
        if (q.depth < 0.82f || q.dead) return;
        const int count = o.lod <= 1 ? flowers : (q.index % (o.lod == 2 ? 2 : 4) == 0 ? 1 : 0) * (variant == 1 ? 1 : 2);
        for (int i = 0; i < count; ++i) {
            const float t = mixf(q.t0, 1.0f, own.range(0.25f, 0.95f));
            const Vec3 out = unit(q.outward + randomUnit(own) * 0.8f);
            const float size = o.lod == 0 ? own.range(0.016f, 0.021f) : (o.lod == 1 ? 0.0195f : (o.lod == 2 ? 0.026f : 0.038f));
            peaFlower(o, own, q.way.at(t) + out * (o.lod == 0 ? 0.004f : 0.02f), out, size, shaded(yellow, own.range(0.9f, 1.05f)), q.ao, q.phase);
        }
    });
}

Bush gorseBush(int variant) {
    Bush s;
    const float size = kBig[static_cast<std::size_t>(variant)];
    s.height = 0.88f * size;
    s.radius = 0.62f * size;
    s.low = 0.03f;
    s.skirt = 0.85f;
    s.belly = 0.42f;
    s.lumps = 0.36f;
    s.stems = 9;
    s.straight = 0.25f;
    s.branches = 34;
    s.tips = variant == 1 ? 230 : 300;
    s.inner = 0.24f;
    s.sprig = 0.105f;
    s.rise = 0.4f;
    s.lowest = -0.85f;
    s.dead = 0.1f;
    s.cover = 420;
    s.fill = 110;
    s.wood = woodLook({0.33f, 0.27f, 0.19f}, {0.35f, 0.33f, 0.2f});
    s.twig = stemLook({0.288f, 0.335f, 0.135f}, {0.38f, 0.435f, 0.172f});
    s.twig.tint = 0.25f;
    s.dress.leaves = 26;
    s.dress.length = 0.026f;
    s.dress.width = 0.0036f;
    s.dress.open = 0.95f;
    s.dress.droop = 0.0f;
    s.dress.fold = 0.6f;
    s.dress.young = 0.25f;
    s.dress.face_up = 0.25f;
    s.dress.shape = kThorn;
    s.dress.look = leafLook(PlantMaterial::Blade, {0.295f, 0.357f, 0.137f}, {0.47f, 0.507f, 0.206f}, 0.16f, 0.55f);
    s.dress.look.tint = 0.25f;
    s.dress.look.drying = 0.3f;
    s.dress.look.flutter = 0.05f;
    s.layer = 6;
    return s;
}
void gorse(Builder& b, Rng& rng, int variant) {
    const Look yellow = petalLook({0.79f, 0.66f, 0.05f}, {0.92f, 0.81f, 0.08f}, 0.55f);
    bush(b, rng, gorseBush(variant), [&](Builder& o, Rng& own, const Sprig& q) {
        if (q.depth < 0.84f || q.dead || q.index % (variant == 1 ? 4 : 2) != 0) return;
        const int count = o.lod >= 2 ? (q.index % 6 == 0 ? 1 : 0) : (o.lod == 1 ? 3 : 5);
        for (int i = 0; i < count; ++i) {
            const float t = mixf(q.t0, 1.0f, own.range(0.45f, 1.0f));
            const Vec3 out = unit(q.outward + randomUnit(own) * 0.7f);
            const float size = o.lod == 0 ? own.range(0.012f, 0.016f) : (o.lod == 1 ? 0.018f : 0.032f);
            peaFlower(o, own, q.way.at(t) + out * (o.lod == 0 ? 0.006f : 0.018f), out, size, shaded(yellow, own.range(0.9f, 1.05f)), q.ao, q.phase);
        }
    });
}

Bush hawthornBush(int variant) {
    Bush s;
    const float size = kBig[static_cast<std::size_t>(variant)];
    s.height = 1.72f * size;
    s.radius = 0.86f * size;
    s.low = 0.16f;
    s.skirt = 0.2f;
    s.belly = 0.5f;
    s.lumps = 0.34f;
    s.stems = 5;
    s.straight = 0.5f;
    s.foot = 0.09f;
    s.stem_radius = 0.021f;
    s.wobble = 0.055f;
    s.branches = 40;
    s.tips = variant == 1 ? 230 : 290;
    s.inner = 0.25f;
    s.sprig = 0.17f;
    s.rise = 0.35f;
    s.lowest = -0.75f;
    s.dead = 0.06f;
    s.cover = 200;
    s.fill = 64;
    s.wood = woodLook({0.35f, 0.31f, 0.27f}, {0.37f, 0.31f, 0.25f});
    s.twig = stemLook({0.34f, 0.27f, 0.19f}, {0.40f, 0.36f, 0.22f});
    s.twig.tint = 0.1f;
    s.dress.leaves = 11;
    s.dress.length = 0.043f;
    s.dress.width = 0.034f;
    s.dress.open = 0.9f;
    s.dress.droop = 0.35f;
    s.dress.fold = 0.28f;
    s.dress.shape = kOval;
    s.dress.look = leafLook(PlantMaterial::Serrate, {0.294f, 0.405f, 0.153f}, {0.423f, 0.552f, 0.22f}, 0.4f, 0.42f);
    s.dress.look.tint = 0.3f;
    s.dress.look.drying = 0.25f;
    s.dress.look.flutter = 0.35f;
    s.layer = 8;
    return s;
}
void hawthorn(Builder& b, Rng& rng, int variant) {
    const Look haw = petalLook({0.46f, 0.07f, 0.05f}, {0.58f, 0.10f, 0.07f}, 0.32f);
    const Look thorn = woodLook({0.36f, 0.29f, 0.22f}, {0.45f, 0.37f, 0.28f});
    bush(b, rng, hawthornBush(variant), [&](Builder& o, Rng& own, const Sprig& q) {
        if (o.lod == 0 && q.index % 2 == 0) {  // espinas
            for (int i = 0; i < 2; ++i) {
                const float t = own.range(0.15f, 0.7f);
                const Vec3 d = unit(q.way.dirAt(t) * 0.35f + randomUnit(own));
                smallLeaf(o, q.way.at(t), d, anySide(d), 0.021f, 0.0021f, 0.0f, 0.4f, kThorn, thorn, q.ao * 0.7f, q.ao, q.phase);
            }
        }
        if (variant == 1 || q.depth < 0.82f || q.index % 5 != 0) return;
        const int count = o.lod == 0 ? 6 : (o.lod == 1 ? 2 : 1);
        const Vec3 p = q.way.at(mixf(q.t0, 1.0f, 0.55f)) + q.outward * 0.012f - kUp * 0.012f;
        for (int i = 0; i < count; ++i) {
            const float r = o.lod == 0 ? own.range(0.0042f, 0.0056f) : (o.lod == 1 ? 0.008f : 0.013f);
            const Vec3 at = p + randomUnit(own) * (o.lod == 0 ? 0.017f : 0.02f);
            o.spindle(at - kUp * r, kUp, r * 2.0f, r, o.lod == 0 ? 2 : 1, o.lod == 0 ? 6 : 4, shaded(haw, own.range(0.75f, 1.1f)), q.phase, q.ao * 0.7f, q.ao, 0.6f);
        }
    });
}

Bush rosemaryBush(int variant) {
    Bush s;
    const float size = kBig[static_cast<std::size_t>(variant)];
    s.height = 0.86f * size;
    s.radius = 0.52f * size;
    s.low = 0.04f;
    s.skirt = 0.7f;
    s.belly = 0.5f;
    s.lumps = 0.32f;
    s.stems = 9;
    s.straight = 0.35f;
    s.branches = 30;
    s.tips = variant == 1 ? 130 : 170;
    s.inner = 0.22f;
    s.sprig = 0.2f;
    s.rise = 0.76f;
    s.lowest = -0.7f;
    s.dead = 0.05f;
    s.cover = 185;
    s.fill = 56;
    s.wood = woodLook({0.36f, 0.31f, 0.25f}, {0.40f, 0.34f, 0.26f});
    s.twig = stemLook({0.38f, 0.36f, 0.24f}, {0.43f, 0.46f, 0.3f});
    s.twig.tint = 0.15f;
    s.dress.leaves = 44;
    s.dress.per_node = 2;
    s.dress.spiral = 1.15f;
    s.dress.length = 0.027f;
    s.dress.width = 0.0034f;
    s.dress.open = 0.85f;
    s.dress.droop = -0.25f;
    s.dress.fold = 0.5f;
    s.dress.young = 0.35f;
    s.dress.face_up = 0.5f;
    s.dress.shape = LeafShape{1, 0.42f, 1.0f, 0.0f, 0.0f};
    s.dress.look = leafLook(PlantMaterial::Blade, {0.27f, 0.34f, 0.221f}, {0.373f, 0.454f, 0.297f}, 0.18f, 0.5f);
    s.dress.look.tint = 0.2f;
    s.dress.look.drying = 0.2f;
    s.dress.look.flutter = 0.1f;
    s.layer = 10;
    return s;
}
void rosemary(Builder& b, Rng& rng, int variant) {
    const Look blue = petalLook({0.50f, 0.50f, 0.70f}, {0.62f, 0.63f, 0.82f}, 0.6f);
    bush(b, rng, rosemaryBush(variant), [&](Builder& o, Rng& own, const Sprig& q) {
        if (variant == 1 || q.depth < 0.84f || q.dead || q.index % 3 != 0) return;
        const int count = o.lod == 0 ? 7 : (o.lod == 1 ? 3 : (q.index % 9 == 0 ? 1 : 0));
        for (int i = 0; i < count; ++i) {
            const float t = mixf(q.t0, 1.0f, own.range(0.35f, 0.9f));
            const Vec3 out = unit(q.outward * 0.7f + randomUnit(own));
            const float size = o.lod == 0 ? 0.0085f : (o.lod == 1 ? 0.012f : 0.022f);
            peaFlower(o, own, q.way.at(t) + out * 0.008f, out, size, blue, q.ao, q.phase);
        }
    });
}

Bush tallHeathBush(int variant) {
    Bush s;
    const float size = kBig[static_cast<std::size_t>(variant)];
    s.height = 1.55f * size;
    s.radius = 0.56f * size;
    s.low = 0.14f;
    s.skirt = 0.4f;
    s.belly = 0.56f;
    s.lumps = 0.36f;
    s.stems = 8;
    s.straight = 0.4f;
    s.foot = 0.07f;
    s.stem_radius = 0.013f;
    s.branches = 38;
    s.tips = variant == 1 ? 180 : 240;
    s.inner = 0.24f;
    s.sprig = 0.22f;
    s.rise = 0.72f;
    s.lowest = -0.75f;
    s.dead = 0.05f;
    s.cover = 240;
    s.fill = 64;
    s.wood = woodLook({0.31f, 0.22f, 0.16f}, {0.35f, 0.27f, 0.19f});
    s.twig = stemLook({0.33f, 0.28f, 0.17f}, {0.36f, 0.37f, 0.2f});
    s.twig.tint = 0.15f;
    s.layer = 12;
    // (Las hojas son de dos milimetros: ramillas enteras, dressHeath.)
    s.dress.leaves = 24;
    s.dress.length = 0.04f;
    s.dress.width = 0.0095f;
    s.dress.open = 0.62f;
    s.dress.droop = -0.15f;
    s.dress.fold = 0.2f;
    s.dress.young = 0.4f;
    s.dress.face_up = 0.3f;
    s.dress.shape = LeafShape{2, 0.14f, 0.92f, 0.72f, 0.8f};
    s.dress.look = leafLook(PlantMaterial::Needle, {0.285f, 0.367f, 0.177f}, {0.395f, 0.49f, 0.236f}, 0.24f, 0.6f);
    s.dress.look.tint = 0.3f;
    s.dress.look.drying = 0.25f;
    s.dress.look.flutter = 0.12f;
    return s;
}
void tallHeath(Builder& b, Rng& rng, int variant) {
    const Look bell = petalLook(variant == 2 ? Vec3{0.62f, 0.42f, 0.50f} : Vec3{0.72f, 0.66f, 0.62f},
                                variant == 2 ? Vec3{0.72f, 0.52f, 0.60f} : Vec3{0.84f, 0.79f, 0.76f}, 0.65f);
    bush(b, rng, tallHeathBush(variant), [&](Builder& o, Rng& own, const Sprig& q) {
        // Las puntas de arriba, cuajadas de campanillas.
        if (variant == 1 || q.depth < 0.85f || q.outward.y < 0.1f || q.dead || q.index % 3 == 1) return;
        const int count = o.lod == 0 ? 44 : (o.lod == 1 ? 11 : (q.index % (o.lod == 2 ? 3 : 6) == 0 ? 1 : 0));
        for (int i = 0; i < count; ++i) {
            const float t = mixf(q.t0, 1.0f, mixf(0.35f, 1.0f, (static_cast<float>(i) + own.next()) / static_cast<float>(count)));
            const Vec3 out = unit(q.outward * 0.4f + randomUnit(own));
            const float size = o.lod == 0 ? 0.0062f : (o.lod == 1 ? 0.0115f : 0.032f);
            const Vec3 p = q.way.at(t) + out * (o.lod == 0 ? own.range(0.007f, 0.018f) : 0.014f);
            if (o.lod >= 2) {
                peaFlower(o, own, p, out, size, bell, q.ao, q.phase);
            } else {
                smallLeaf(o, p, unit(out - kUp * 0.5f), anySide(out), size, size * 0.8f, 0.2f, 0.4f, LeafShape{1, 0.62f, 1.0f, 0.0f, 0.0f},
                          shaded(bell, own.range(0.82f, 1.05f)), q.ao * 0.8f, q.ao, q.phase);
            }
        }
    });
}

Bush willowBush(int variant) {
    Bush s;
    const float size = kBig[static_cast<std::size_t>(variant)];
    s.height = 1.75f * size;
    s.radius = 0.78f * size;
    s.low = 0.12f;
    s.skirt = 0.3f;
    s.belly = 0.6f;
    s.lumps = 0.28f;
    s.stems = 12;
    s.straight = 0.4f;
    s.foot = 0.1f;
    s.stem_radius = 0.0125f;
    s.wobble = 0.02f;
    s.branches = 42;
    s.tips = variant == 1 ? 170 : 215;
    s.inner = 0.25f;
    s.sprig = 0.3f;
    s.rise = 0.7f;
    s.lowest = -0.7f;
    s.dead = 0.03f;
    s.cover = 130;
    s.fill = 44;
    s.wood = woodLook({0.35f, 0.30f, 0.20f}, {0.44f, 0.36f, 0.2f});
    s.twig = stemLook({0.45f, 0.37f, 0.19f}, {0.48f, 0.48f, 0.24f});
    s.twig.tint = 0.1f;
    s.dress.leaves = 17;
    s.dress.length = 0.083f;
    s.dress.width = 0.0125f;
    s.dress.open = 0.68f;
    s.dress.droop = 0.55f;
    s.dress.fold = 0.3f;
    s.dress.young = 0.45f;
    s.dress.face_up = 0.5f;
    s.dress.shape = kNarrow;
    s.dress.look = leafLook(PlantMaterial::Leaf, {0.304f, 0.404f, 0.179f}, {0.441f, 0.536f, 0.278f}, 0.42f, 0.45f);
    s.dress.look.tint = 0.3f;
    s.dress.look.drying = 0.25f;
    s.dress.look.flutter = 0.55f;
    s.layer = 14;
    return s;
}
void bushWillow(Builder& b, Rng& rng, int variant) { bush(b, rng, willowBush(variant)); }

Bush saplingBush(int variant) {
    // 0: roble joven; 1: haya, mas bajo; 2: abedul, alto y ralo.
    Bush s;
    const std::array<float, 3> tall = {1.25f, 0.82f, 1.75f};
    s.height = tall[static_cast<std::size_t>(variant)];
    s.radius = s.height * (variant == 2 ? 0.22f : 0.29f);
    s.low = 0.22f;
    s.belly = 0.4f;
    s.lumps = 0.35f;
    s.stems = 1;
    s.straight = 0.9f;
    s.foot = 0.0f;
    s.stem_radius = 0.0045f + 0.0042f * s.height;
    s.wobble = 0.035f;
    s.branches = variant == 1 ? 13 : 17;
    s.tips = variant == 1 ? 42 : 66;
    s.inner = 0.12f;
    s.sprig = 0.15f;
    s.rise = 0.3f;
    s.lowest = -0.8f;
    s.dead = 0.02f;
    s.cover = 0;
    s.fill = 0;
    s.wood = woodLook(variant == 2 ? Vec3{0.50f, 0.46f, 0.41f} : Vec3{0.36f, 0.31f, 0.25f}, {0.38f, 0.32f, 0.23f});
    s.twig = stemLook({0.38f, 0.33f, 0.2f}, {0.42f, 0.42f, 0.22f});
    s.twig.tint = 0.1f;
    s.dress.leaves = 8;
    s.dress.length = variant == 2 ? 0.058f : 0.088f;
    s.dress.width = variant == 2 ? 0.036f : 0.045f;
    s.dress.spiral = kPi * 0.93f;
    s.dress.open = 0.95f;
    s.dress.droop = 0.5f;
    s.dress.fold = 0.2f;
    s.dress.young = 0.25f;
    s.dress.face_up = 0.85f;
    s.dress.shape = kOval;
    s.dress.profile = petioleOvate;
    s.dress.look = leafLook(variant == 2 ? PlantMaterial::Serrate : PlantMaterial::Leaf, {0.29f, 0.40f, 0.13f}, {0.39f, 0.51f, 0.185f}, 0.5f, 0.45f);
    s.dress.look.tint = 0.4f;
    s.dress.look.drying = 0.35f;
    s.dress.look.flutter = 0.55f;
    s.layer = 16;
    s.airy = true;
    s.volume = 0.35f;
    return s;
}
void sapling(Builder& b, Rng& rng, int variant) { bush(b, rng, saplingBush(variant)); }

// --- Zarza ---

// Una hoja de zarza: tres foliolos dentados y su peciolo.
void brambleLeaf(Builder& b, Rng& rng, const Vec3& foot, const Vec3& out, const Vec3& face, float size, const Look& leaf, const Look& petiole,
                 float ao, float phase) {
    const Vec3 end = foot + out * (size * 0.85f) + kUp * (size * 0.12f);
    if (b.lod == 0) {
        Limb l;
        l.way = curve(foot, core::lerp(foot, end, 0.5f) + kUp * (size * 0.12f), end);
        l.r0 = 0.0011f;
        l.r1 = 0.0008f;
        limb(b, l, petiole, 3, 2, ao * 0.7f, ao * 0.9f, phase);
    }
    const Vec3 side = unit(core::cross(face, out), anySide(out));
    for (int k = -1; k <= 1; ++k) {
        const float s = static_cast<float>(k);
        const Vec3 d = unit(out * (k == 0 ? 1.0f : 0.25f) + side * (s * 0.95f) + randomUnit(rng) * 0.1f);
        Leaf l;
        l.base = end;
        l.dir = d;
        l.side = unit(core::cross(face, d), side);
        l.length = size * (k == 0 ? 1.08f : 0.84f) * rng.range(0.92f, 1.08f);
        l.width = l.length * 0.66f;
        l.droop = rng.range(0.25f, 0.65f);
        l.fold = 0.26f;
        l.profile = ovateProfile;
        l.segments = b.lod == 0 ? 4 : 2;
        l.rib = b.lod == 0;
        l.row_power = 1.0f;
        l.ao0 = ao * 0.82f;
        l.ao1 = ao;
        b.leaf(l, shaded(leaf, 1.0f + rng.spread(0.14f)), phase);
    }
}

Look brambleGreen() {
    Look l = leafLook(PlantMaterial::Serrate, {0.205f, 0.29f, 0.105f}, {0.295f, 0.395f, 0.15f}, 0.4f, 0.64f);
    l.tint = 0.3f;
    l.drying = 0.25f;
    l.flutter = 0.4f;
    return l;
}
constexpr int kBrambleLayer = 18;

void bramble(Builder& b, Rng& rng, int variant) {
    const float size = kBig[static_cast<std::size_t>(variant)];
    const Look cane = [] {
        Look l = woodLook({0.36f, 0.22f, 0.17f}, {0.42f, 0.32f, 0.2f});
        l.roughness = 0.6f;
        l.material = PlantMaterial::Stem;
        l.translucency = 0.05f;
        return l;
    }();
    const Look green = brambleGreen();
    const Look petiole = stemLook({0.40f, 0.34f, 0.2f}, {0.42f, 0.44f, 0.22f});
    const Look thorn = woodLook({0.44f, 0.26f, 0.18f}, {0.55f, 0.42f, 0.3f});
    const Look petal = petalLook({0.78f, 0.70f, 0.72f}, {0.88f, 0.84f, 0.85f});
    const Look yolk = discLook({0.60f, 0.55f, 0.25f}, {0.72f, 0.68f, 0.36f});
    // La mata entera, para la luz y la oclusion: un monton bajo y ancho.
    Crown crown;
    crown.center = Vec3{0.0f, 0.2f * size, 0.0f};
    crown.up = 0.72f * size;
    crown.down = 0.2f * size;
    crown.radius = 1.12f * size;
    const float turn = rng.next() * kTwoPi;
    const int canes = 17;
    const int nodes = 17;
    const ClusterExtent leaf_size = clusterExtent(kBrambleLayer);
    const Look leaf_card = clusterLook(green, kBrambleLayer);
    for (int i = 0; i < canes; ++i) {
        const float yaw = turn + static_cast<float>(i) * kGolden + rng.spread(0.5f);
        Builder::Stem s;
        s.base = aroundY(yaw + 1.0f) * (rng.range(0.02f, 0.3f) * size) - kUp * 0.05f;
        s.dir = tilted(yaw, rng.range(0.18f, 0.75f));
        s.length = rng.range(1.15f, 2.0f) * size;
        s.radius0 = 0.0052f;
        s.radius1 = 0.0018f;
        s.droop = rng.range(1.5f, 2.5f);  // en arco, hasta tocar el suelo
        s.wobble = 0.22f;
        s.segments = b.lod == 3 ? 3 : b.count(12, 7, 5);
        s.sides = b.count(5, 3, 2);
        s.ao0 = 0.35f;
        s.ao1 = 0.85f;
        Builder::Path way = b.path(s, rng);
        for (std::size_t k = 1; k < way.p.size(); ++k) way.p[k].y = std::max(way.p[k].y, 0.02f + 0.02f * static_cast<float>(k % 2));
        const float phase = rng.next();
        Rng own(rng.state ^ 0x2545F491u);
        rng.next();
        if (b.lod == 3 && i % 2 == 1) continue;
        b.stem(s, way, cane, phase);
        if (b.lod == 0) {
            for (int k = 0; k < 26; ++k) {  // espinas en gancho
                const float t = own.range(0.03f, 0.95f);
                const Vec3 d = way.dirAt(t);
                const Vec3 x = anySide(d);
                const float a = own.next() * kTwoPi;
                const Vec3 out = x * std::cos(a) + core::cross(d, x) * std::sin(a);
                smallLeaf(b, way.at(t) + out * 0.002f, unit(out - d * 0.45f), d, 0.0075f, 0.0036f, 0.0f, 0.3f, kThorn, thorn, 0.6f, 0.8f, phase);
            }
        }
        if (b.lod >= 2) continue;
        for (int k = 0; k < nodes; ++k) {
            const float t = mixf(0.12f, 0.99f, (static_cast<float>(k) + 0.5f) / static_cast<float>(nodes));
            const Vec3 p = way.at(t);
            const Vec3 d = way.dirAt(t);
            const float a = static_cast<float>(k) * kGolden + phase * 6.28f;
            const Vec3 x = anySide(d);
            Vec3 out = unit(x * std::cos(a) + core::cross(d, x) * std::sin(a) + d * 0.35f + kUp * 0.35f);
            const Vec3 up = crown.outward(p);
            const float length = own.range(0.05f, 0.072f) * mixf(1.0f, 0.62f, t * t);
            const float ao = crown.open(p + out * 0.08f);
            const Look tone = shaded(own.next() < 0.06f ? [&] {
                Look red = green;  // alguna, ya rojiza
                red.base = Vec3{0.30f, 0.185f, 0.105f};
                red.tip = Vec3{0.38f, 0.235f, 0.125f};
                red.tint = 0.0f;
                return red;
            }() : green, own.range(0.84f, 1.14f));
            const int shoots = k % 3 == 0 ? 3 : 1;  // en algunos nudos, un brote corto con varias
            for (int g = 0; g < shoots; ++g) {
                const Vec3 dir = g == 0 ? out : unit(out + randomUnit(own) * 0.9f + kUp * 0.3f);
                const Vec3 foot = g == 0 ? p : p + dir * (0.05f * static_cast<float>(g));
                const Vec3 face = unit(up + kUp * 0.7f + randomUnit(own) * 0.35f);
                if (b.lod == 0) {
                    brambleLeaf(b, own, foot, dir, face, length, tone, petiole, ao, phase);
                } else {
                    const float scale = length * 1.05f / 0.062f;
                    clusterCard(b, foot, dir, face, leaf_size.height * scale, leaf_size.width * scale, shaded(leaf_card, own.range(0.86f, 1.12f)), ao * 0.8f, ao, phase, 0.16f);
                }
            }
            // Moras (verdes, rojas y negras) y flores, en la punta de los brotes.
            if (k % 3 == 0 && t > 0.3f && p.y > 0.15f) {
                const Vec3 at = p + unit(out + kUp * 0.6f) * 0.09f;
                if (variant == 1) {
                    Builder::Flower f;
                    f.radius = 0.0125f;
                    f.petals = 5;
                    f.petal_width = 0.0105f;
                    f.disc = 0.0042f;
                    f.cup = 0.2f;
                    b.flower(at, unit(up + kUp * 0.4f), f, petal, yolk, own);
                    continue;
                }
                const int berries = b.lod == 0 ? 4 : 2;
                for (int g = 0; g < berries; ++g) {
                    const float ripe = own.next();
                    Look berry = petalLook(ripe < 0.5f ? Vec3{0.075f, 0.045f, 0.075f} : (ripe < 0.8f ? Vec3{0.45f, 0.08f, 0.07f} : Vec3{0.38f, 0.42f, 0.18f}),
                                                 ripe < 0.5f ? Vec3{0.12f, 0.07f, 0.11f} : (ripe < 0.8f ? Vec3{0.58f, 0.13f, 0.10f} : Vec3{0.48f, 0.52f, 0.24f}), 0.3f);
                    berry.material = PlantMaterial::Seed;  // sus granos
                    const Vec3 c = at + randomUnit(own) * 0.02f;
                    b.spindle(c - kUp * 0.008f, unit(kUp + randomUnit(own) * 0.5f), 0.0185f, 0.0078f, b.lod == 0 ? 4 : 1, b.lod == 0 ? 7 : 4, berry, phase, ao * 0.7f, ao, 0.5f);
                }
            }
        }
    }
    {
        // Las hojas de dentro del monton (y, de lejos, todas), por piezas.
        const Look card = clusterLook(green, kBrambleLayer + 1);
        const ClusterExtent extent = clusterExtent(kBrambleLayer + 1);
        const int pieces = b.lod == 3 ? 21 : (b.lod == 2 ? 74 : 92);
        const float length = (b.lod == 3 ? 0.70f : (b.lod == 2 ? 0.385f : 0.34f)) * size;
        const float far_tone = b.lod == 3 ? 0.905f : 0.885f;  // (la luz de cerca, con los huecos entre hojas)
        Rng own(977u + static_cast<std::uint32_t>(variant));
        for (int i = 0; i < pieces; ++i) {
            const Vec3 u = unit(spreadOut(i, pieces, 0.0f, turn) + randomUnit(own) * 0.2f);
            const Vec3 p = crown.at(u, b.lod >= 2 ? own.range(0.62f, 0.86f) : own.range(0.3f, 0.82f));
            const Vec3 out = crown.outward(p);
            const Vec3 d = unit(aroundY(own.next() * kTwoPi) + out * 0.6f);
            const float ao = crown.open(p + out * 0.1f);
            clusterCard(b, p - d * (length * 0.5f), d, unit(out + randomUnit(own) * 0.45f), length, length * std::clamp(extent.width / extent.height, 0.6f, 1.2f), shaded(card, own.range(0.88f, 1.1f) * (b.lod >= 2 ? far_tone : 0.82f)), ao * 0.8f, ao, own.next(), 0.25f, b.lod <= 2);
        }
    }
    followCrown(b, 0, crown, b.lod == 0 ? 0.5f : 0.7f);
}

// --- Hiedra ---

Look ivyGreen() {
    Look l = leafLook(PlantMaterial::Ivy, {0.165f, 0.24f, 0.09f}, {0.225f, 0.315f, 0.12f}, 0.25f, 0.62f);
    l.tint = 0.2f;
    l.drying = 0.12f;
    l.flutter = 0.18f;
    return l;
}

// Una hoja de cinco puntas: dos cuadros doblados por el nervio (el contorno se recorta).
void ivyLeaf(Builder& b, const Vec3& center, const Vec3& dir, const Vec3& face, float size, const Look& look, float ao, float phase) {
    const Vec3 side = unit(core::cross(face, dir), anySide(dir));
    const Vec3 n = unit(core::cross(dir, side));
    const Vec3 low = center - dir * (size * 0.42f);
    const Vec3 high = center + dir * (size * 0.58f) - n * (size * 0.1f);
    const Vec3 lift = n * (size * 0.13f);
    const int a = b.add(low - side * (size * 0.5f) + lift, n + side * 0.25f, look.base, ao, -1.0f, 0.0f, phase, look);
    const int c = b.add(low, n, look.base, ao, 0.0f, 0.0f, phase, look);
    const int e = b.add(low + side * (size * 0.5f) + lift, n - side * 0.25f, look.base, ao, 1.0f, 0.0f, phase, look);
    const int f = b.add(high - side * (size * 0.5f) + lift, n + side * 0.25f, look.tip, ao, -1.0f, 1.0f, phase, look);
    const int g = b.add(high, n, look.tip, ao, 0.0f, 1.0f, phase, look);
    const int h = b.add(high + side * (size * 0.5f) + lift, n - side * 0.25f, look.tip, ao, 1.0f, 1.0f, phase, look);
    b.tri(a, c, f);
    b.tri(c, g, f);
    b.tri(c, e, g);
    b.tri(e, h, g);
}

void ivy(Builder& b, Rng& rng, int variant) {
    const Look runner = woodLook({0.33f, 0.26f, 0.19f}, {0.38f, 0.34f, 0.2f});
    const Look green = ivyGreen();
    const Look petiole = stemLook({0.40f, 0.33f, 0.21f}, {0.40f, 0.42f, 0.2f});
    const float reach = variant == 1 ? 0.5f : 0.68f;
    const float turn = rng.next() * kTwoPi;
    const int runners = 15;
    const int each = variant == 1 ? 24 : 32;
    for (int i = 0; i < runners; ++i) {
        // Un tallo que serpentea por el suelo.
        float yaw = turn + static_cast<float>(i) * kTwoPi / static_cast<float>(runners) + rng.spread(0.4f);
        Vec3 p = aroundY(yaw) * rng.range(0.0f, 0.12f) + kUp * 0.006f;
        Builder::Path way;
        const float length = reach * rng.range(0.7f, 1.05f);
        const float swerve = rng.range(-0.22f, 0.22f);
        for (std::size_t k = 0; k <= 12; ++k) {
            way.p[k] = p;
            way.p[k].y = 0.006f + 0.012f * (0.5f + 0.5f * std::sin(static_cast<float>(k) * 1.9f + yaw * 3.0f));
            yaw += swerve + rng.spread(0.4f);
            p += aroundY(yaw) * (length / 12.0f);
        }
        for (std::size_t k = 0; k <= 12; ++k) way.d[k] = unit(way.p[std::min<std::size_t>(k + 1, 12)] - way.p[k > 0 ? k - 1 : 0], aroundY(yaw));
        const float phase = rng.next();
        Rng own(rng.state ^ 0x77A1u);
        rng.next();
        if (b.lod <= 1) {
            Limb l;
            l.way = way;
            l.r0 = 0.0026f;
            l.r1 = 0.0014f;
            limb(b, l, runner, b.lod == 0 ? 4 : 2, b.lod == 0 ? 10 : 5, 0.5f, 0.6f, phase);
        }
        const int emitted = b.lod == 0 ? each : (b.lod == 1 ? each * 3 / 5 : each / 3);
        const float widen = b.lod == 0 ? 1.0f : (b.lod == 1 ? 1.34f : 1.92f);
        for (int k = 0; k < emitted; ++k) {
            const float t = (static_cast<float>(k) + own.next()) / static_cast<float>(emitted);
            const Vec3 foot = way.at(t);
            const float around = own.next() * kTwoPi;
            const float rise = own.range(0.025f, 0.085f) * (b.lod >= 2 ? 0.8f : 1.0f);
            const Vec3 center = foot + aroundY(around) * own.range(0.01f, 0.075f) + kUp * rise;
            const Vec3 face = unit(kUp + randomUnit(own) * 0.42f);
            const float size = own.range(0.042f, 0.068f) * widen * mixf(1.05f, 0.75f, t);
            const float ao = mixf(0.62f, 1.0f, smooth(0.02f, 0.085f, rise));
            if (b.lod == 0 && k % 2 == 0) {
                Limb l;
                l.way = curve(foot, core::lerp(foot, center, 0.5f) + kUp * 0.01f, center);
                l.r0 = l.r1 = 0.0009f;
                limb(b, l, petiole, 2, 1, 0.5f, 0.7f, phase);
            }
            ivyLeaf(b, center, unit(aroundY(around) - kUp * 0.18f), face, size, shaded(green, own.range(0.8f, 1.22f)), ao, own.next());
        }
    }
}

// --- Helecho grande ---

void bracken(Builder& b, Rng& rng, int variant) {
    Look green = leafLook(PlantMaterial::FrondCard, {0.25f, 0.355f, 0.125f}, {0.36f, 0.48f, 0.185f}, 0.45f, 0.62f);
    green.tint = 0.6f;
    green.drying = 0.6f;
    green.flutter = 0.22f;
    const Look rachis = stemLook({0.35f, 0.28f, 0.15f}, {0.40f, 0.45f, 0.21f});
    const float size = kBig[static_cast<std::size_t>(variant)];
    const float turn = rng.next() * kTwoPi;
    const int fronds = 11;
    for (int i = 0; i < fronds; ++i) {
        const float yaw = turn + static_cast<float>(i) * kGolden;
        const float young = rng.next();
        // El tallo sube y la hoja, un triangulo grande, se tumba hacia fuera.
        Builder::Stem s;
        s.base = aroundY(yaw) * rng.range(0.02f, 0.16f) - kUp * 0.03f;
        s.dir = tilted(yaw, mixf(0.42f, 0.14f, young) + rng.spread(0.1f));
        s.length = rng.range(1.0f, 1.35f) * size * mixf(0.85f, 1.05f, young);
        s.radius0 = 0.0042f;
        s.radius1 = 0.0009f;
        s.droop = rng.range(0.95f, 1.45f);
        s.wobble = 0.08f;
        s.segments = b.count(8, 5, 3);
        s.sides = b.count(4, 3, 2);
        s.ao0 = 0.35f;
        const Builder::Path way = b.path(s, rng);
        const float phase = rng.next();
        const float tone = rng.range(0.86f, 1.12f);
        const bool dead = rng.next() < 0.14f;
        const float roll = rng.spread(0.4f);
        Rng own(rng.state ^ 0x3C6Eu);
        rng.next();
        if (b.lod == 3 && i % 4 == 3) continue;
        Look leaf_look = green;
        if (dead) {
            leaf_look.base = Vec3{0.35f, 0.265f, 0.165f};
            leaf_look.tip = Vec3{0.43f, 0.33f, 0.205f};
            leaf_look.tint = 0.0f;
        }
        leaf_look = shaded(leaf_look, b.lod == 3 ? tone * 1.12f : tone);
        b.stem(s, way, rachis, phase);
        const Vec3 across0 = rotated(aroundY(yaw + kPi * 0.5f), s.dir, roll);
        constexpr float kFrom = 0.36f;
        const float widest = 0.36f * s.length;
        const int pairs = b.lod == 3 ? 4 : b.count(13, 9, 6);
        for (int k = 0; k < pairs; ++k) {
            const float f = (static_cast<float>(k) + 0.4f) / static_cast<float>(pairs);
            const float t = mixf(kFrom, 0.985f, f);
            const Vec3 p = way.at(t);
            const Vec3 d = way.dirAt(t);
            const Vec3 x = unit(across0 - d * core::dot(across0, d));
            Vec3 n = core::cross(x, d);
            if (n.y < 0.0f) n = -n;
            const float length = widest * std::pow(1.0f - f, 0.82f) + 0.018f;
            for (int side = -1; side <= 1; side += 2) {
                Leaf l;
                l.base = p;
                l.dir = unit(x * static_cast<float>(side) + d * mixf(0.12f, 0.75f, f) + n * 0.1f + randomUnit(own) * 0.05f);
                l.side = unit(core::cross(n, l.dir));
                l.length = length * own.range(0.92f, 1.06f);
                l.width = std::max(s.length * (1.0f - kFrom) / static_cast<float>(pairs) * 1.12f, b.thin(0.003f)) * mixf(1.05f, 0.6f, f) * (b.lod == 3 ? 1.22f : 1.0f);
                l.droop = own.range(0.35f, 0.65f);
                l.fold = -0.14f;
                l.profile = [](float u) { return std::pow(std::max(1.0f - u, 0.0f), 0.42f) * (0.8f + 0.2f * smooth(0.0f, 0.14f, u)); };
                l.segments = b.lod == 3 ? 1 : b.count(5, 3, 2);
                l.ao0 = mixf(0.6f, 0.9f, f);
                l.ao1 = mixf(0.88f, 1.0f, f);
                l.row_power = 1.0f;
                l.blunt = true;
                b.leaf(l, shaded(leaf_look, 1.0f + own.spread(0.08f)), phase);
            }
        }
    }
}

// --- Canas ---

void reed(Builder& b, Rng& rng, int variant) {
    const Look cane = stemLook({0.45f, 0.45f, 0.24f}, {0.47f, 0.50f, 0.26f});
    Look strap = bladeLook({0.33f, 0.41f, 0.185f}, {0.45f, 0.53f, 0.27f}, 0.4f);
    strap.tint = 0.55f;
    strap.drying = 0.6f;
    strap.flutter = 0.6f;
    const Look plume = seedLook({0.46f, 0.37f, 0.30f}, {0.63f, 0.54f, 0.44f});
    const float size = std::array<float, 3>{1.0f, 0.82f, 1.14f}[static_cast<std::size_t>(variant)];
    const int canes = 17;
    const int emitted = b.lod == 3 ? 9 : b.count(17, 17, 13);
    const float turn = rng.next() * kTwoPi;
    for (int i = 0; i < canes; ++i) {
        const float out = std::sqrt((static_cast<float>(i) + 0.4f) / static_cast<float>(canes));
        const float yaw = turn + static_cast<float>(i) * kGolden;
        Builder::Stem s;
        s.base = aroundY(yaw) * (0.26f * out) - kUp * 0.04f;
        s.dir = tilted(yaw + rng.spread(1.0f), rng.range(0.02f, 0.16f));
        s.length = rng.range(1.5f, 2.1f) * size;
        s.radius0 = 0.0052f;
        s.radius1 = 0.0022f;
        s.droop = rng.range(0.05f, 0.2f);
        s.wobble = 0.02f;
        s.segments = b.lod == 3 ? 1 : b.count(6, 4, 2);
        s.sides = b.count(5, 3, 2);
        s.ao0 = 0.35f;
        const Builder::Path way = b.path(s, rng);
        const float phase = rng.next();
        const float tone = rng.range(0.86f, 1.12f);
        const bool blooms = rng.next() < 0.7f;
        const bool dry = rng.next() < 0.18f;
        Rng own(rng.state ^ 0x51EDu);
        rng.next();
        if (i >= emitted) continue;
        Look blade = shaded(strap, tone);
        Look stalk = shaded(cane, tone);
        if (dry) {
            blade.base = Vec3{0.55f, 0.47f, 0.29f};
            blade.tip = Vec3{0.68f, 0.6f, 0.4f};
            stalk = shaded(stemLook({0.58f, 0.51f, 0.33f}, {0.62f, 0.55f, 0.37f}), tone);
        }
        b.stem(s, way, stalk, phase);
        const int leaves = b.lod == 3 ? 5 : b.count(11, 9, 7);
        for (int k = 0; k < leaves; ++k) {  // en dos filas, largas y vencidas
            const float t = mixf(0.12f, 0.93f, (static_cast<float>(k) + 0.5f) / static_cast<float>(leaves));
            const float a = yaw + static_cast<float>(k) * kPi + own.spread(0.7f);
            Leaf l;
            l.base = way.at(t);
            l.dir = unit(way.dirAt(t) * 0.95f + aroundY(a) * 0.65f);
            l.side = unit(core::cross(l.dir, aroundY(a)), anySide(l.dir));
            l.length = own.range(0.36f, 0.6f) * size * mixf(1.0f, 0.75f, t);
            // (Menos hojas y mas anchas: a la vista tapan lo mismo.)
            l.width = b.thin(own.range(0.021f, 0.031f)) * (b.lod == 3 ? 4.6f : (b.lod == 2 ? 2.35f : (b.lod == 1 ? 1.25f : 1.0f)));
            l.droop = own.range(0.8f, 1.7f);
            l.twist = own.spread(1.2f);
            l.fold = 0.22f;
            l.profile = [](float u) { return std::min(0.35f + 5.0f * u, 1.0f) * std::pow(std::max(1.0f - u, 0.0f), 0.6f); };
            l.segments = b.lod == 3 ? 1 : b.count(6, 4, 2);
            l.row_power = 1.0f;
            l.ao0 = mixf(0.5f, 0.85f, t);
            l.ao1 = mixf(0.75f, 1.0f, t);
            l.dry_tip = own.range(0.0f, 0.6f);
            b.leaf(l, shaded(blade, 1.0f + own.spread(0.12f)), phase);
        }
        if (!blooms) continue;
        const float head = own.range(0.2f, 0.3f) * size;
        if (b.lod >= 2) {
            Leaf l;
            l.base = way.at(1.0f - 0.02f);
            l.dir = unit(way.dirAt(1.0f) + aroundY(yaw) * 0.2f);
            l.side = anySide(l.dir);
            l.length = head * 1.15f;
            l.width = 0.075f * size;
            l.droop = 0.7f;
            l.profile = lanceProfile;
            l.segments = 2;
            l.ao0 = 0.9f;
            l.fold = 0.0f;
            b.leaf(l, plume, phase);
            continue;
        }
        seedHead(b, own, 2, way, 0.985f, head, plume);
        seedHead(b, own, 1, way, 0.985f, head * 0.9f, shaded(plume, 0.9f));
    }
}

// --- Macolla ---

void tallTussock(Builder& b, Rng& rng, int variant) {
    const float size = std::array<float, 3>{1.0f, 0.8f, 1.15f}[static_cast<std::size_t>(variant)];
    Look green = bladeLook({0.30f, 0.35f, 0.16f}, {0.49f, 0.52f, 0.27f}, 0.42f);
    green.tint = 0.6f;
    green.drying = 0.8f;
    Look straw = bladeLook({0.47f, 0.41f, 0.25f}, {0.67f, 0.61f, 0.41f}, 0.4f);
    straw.tint = 0.2f;
    straw.drying = 0.1f;
    Tuft old;  // las secas del ano pasado, por fuera y caidas
    old.blades = 60;
    old.emitted = b.lod == 3 ? 6 : b.count(60, 26, 11);
    old.crown = 0.1f * size;
    old.length0 = 0.34f * size;
    old.length1 = 0.66f * size;
    old.width = 0.0036f;
    old.tilt0 = 0.6f;
    old.tilt1 = 1.25f;
    old.droop0 = 1.2f;
    old.droop1 = 2.4f;
    old.segments = b.lod == 3 ? 2 : b.count(8, 5, 3);
    old.broken = 0.2f;
    old.ao0 = 0.25f;
    old.dry_tip = 0.0f;
    tuft(b, rng, old, straw);
    Tuft t;
    t.blades = 118;
    t.emitted = b.lod == 3 ? 12 : b.count(118, 50, 22);
    t.crown = 0.085f * size;
    t.length0 = 0.55f * size;
    t.length1 = 0.98f * size;
    t.width = 0.0044f;
    t.tilt0 = 0.05f;
    t.tilt1 = 0.72f;
    t.droop0 = 0.7f;
    t.droop1 = 2.3f;
    t.segments = b.lod == 3 ? 2 : b.count(10, 6, 3);
    t.broken = 0.06f;
    t.ao0 = 0.24f;
    t.dry_tip = 0.75f;
    tuft(b, rng, t, green);
    const Look cane = stemLook({0.47f, 0.45f, 0.25f}, {0.65f, 0.58f, 0.37f});
    const Look head = seedLook({0.58f, 0.50f, 0.34f}, {0.73f, 0.66f, 0.48f});
    const int stems = 12;
    const int emitted = b.lod == 3 ? 3 : b.count(12, 8, 5);
    const float turn = rng.next() * kTwoPi;
    for (int i = 0; i < stems; ++i) {
        const float yaw = turn + static_cast<float>(i) * kGolden;
        Builder::Stem s;
        s.base = aroundY(yaw) * (rng.range(0.01f, 0.08f) * size);
        s.dir = tilted(yaw, rng.range(0.05f, 0.4f));
        s.length = rng.range(1.0f, 1.4f) * size;
        s.radius0 = 0.0019f;
        s.radius1 = 0.0009f;
        s.droop = rng.range(0.1f, 0.42f);
        s.wobble = 0.04f;
        s.segments = b.lod == 3 ? 2 : b.count(6, 4, 2);
        s.sides = b.count(3, 2, 2);
        s.ao0 = 0.3f;
        const Builder::Path way = b.path(s, rng);
        const float phase = rng.next();
        const float length = rng.range(0.2f, 0.3f) * size;
        Rng own(rng.state ^ 0x9E37u);
        rng.next();
        if (i >= emitted) continue;
        b.stem(s, way, cane, phase);
        seedHead(b, own, variant == 1 ? 2 : 1, way, 1.0f - 0.55f * length / s.length, length, head);
    }
}

// --- Los dibujos de las ramitas ---

// Los arbustos, por el orden de sus capas (dos cada uno).
// --- Arbustillo: la mata baja que ya habia, hecha como las demas ---

Bush smallShrub(int variant) {
    // 0 y 1: de hoja redondeada. 2: de varillas verdes, casi sin hojas.
    Bush s = variant == 2 ? broomBush(0) : boxwoodBush(0);
    s.dress.look.tint = 0.6f;
    s.dress.look.drying = 0.45f;
    if (variant == 2) {
        s.height = 0.82f;
        s.radius = 0.4f;
        s.low = 0.12f;
        s.stems = 6;
        s.foot = 0.04f;
        s.stem_radius = 0.0065f;
        s.branches = 20;
        s.tips = 95;
        s.sprig = 0.2f;
        s.cover = 74;
        s.fill = 22;
        s.dress.leaves = 13;
        s.dress.length = 0.12f;
        s.dress.width = 0.0046f;
        s.limbs = 0.62f;
        return s;
    }
    const float size = variant == 1 ? 1.12f : 1.0f;
    s.height = 0.68f * size;
    s.radius = 0.41f * size;
    s.low = 0.05f;
    s.skirt = 0.6f;
    s.lumps = 0.36f;
    s.stems = 6;
    s.foot = 0.035f;
    s.stem_radius = 0.006f;
    s.branches = 22;
    s.tips = variant == 1 ? 118 : 104;
    s.sprig = 0.112f;
    s.rise = variant == 1 ? 0.55f : 0.45f;
    s.cover = 88;
    s.fill = 24;
    s.dress.leaves = 13;
    s.dress.length = 0.031f;
    s.dress.width = variant == 1 ? 0.0145f : 0.018f;
    s.dress.look.base = Vec3{0.28f, 0.342f, 0.138f};
    s.dress.look.tip = Vec3{0.392f, 0.468f, 0.202f};
    s.dress.look.translucency = 0.38f;
    s.limbs = 0.66f;
    s.card_tone = 1.1f;
    return s;
}
void shrub(Builder& b, Rng& rng, int variant) { bush(b, rng, smallShrub(variant)); }

Bush bushOf(int species) {
    switch (species) {
        case 0: return boxwoodBush(0);
        case 1: return rockroseBush(0);
        case 2: return broomBush(0);
        case 3: return gorseBush(0);
        case 4: return hawthornBush(0);
        case 5: return rosemaryBush(0);
        case 6: return tallHeathBush(0);
        case 7: return willowBush(0);
        default: return saplingBush(0);
    }
}

// La ramita (o la rama) que se proyecta en cada capa: de pie, con la punta
// hacia +Y y la cara hacia +Z.
void canonicalSprig(Builder& b, int layer) {
    Rng rng(static_cast<std::uint32_t>(layer) * 401u + 19u);
    const int species = layer / 2;
    const bool whole = layer % 2 == 1;
    if (species == 9) {  // zarza: una hoja de tres; y una cana con varias
        const Look petiole = stemLook({0.40f, 0.34f, 0.2f}, {0.42f, 0.44f, 0.22f});
        if (!whole) {
            brambleLeaf(b, rng, Vec3{0.0f, 0.0f, 0.0f}, kUp, Vec3{0.0f, 0.0f, 1.0f}, 0.062f, brambleGreen(), petiole, 1.0f, 0.3f);
            return;
        }
        for (int i = 0; i < 26; ++i) {
            const Vec3 p{rng.range(-0.13f, 0.13f), rng.range(0.0f, 0.34f), rng.range(-0.06f, 0.06f)};
            const Vec3 out = unit(Vec3{rng.range(-1.0f, 1.0f), rng.range(-0.3f, 1.0f), 0.1f});
            const float back = mixf(0.62f, 1.05f, clamp01((p.z + 0.06f) / 0.12f));
            brambleLeaf(b, rng, p, out, unit(Vec3{0.0f, 0.25f, 1.0f} + randomUnit(rng) * 0.4f), rng.range(0.046f, 0.062f), shaded(brambleGreen(), back), petiole, 1.0f, rng.next());
        }
        return;
    }
    const Bush s = bushOf(species);
    const auto sprig = [&](const Vec3& from, const Vec3& control, const Vec3& to, float tone) {
        Sprig q;
        q.way = curve(from, control, to, 0.004f, rng.next());
        q.outward = Vec3{0.0f, 0.0f, 1.0f};
        q.phase = rng.next();
        q.tone = tone;
        Limb twig;
        twig.way = q.way;
        twig.r0 = 0.0016f;
        twig.r1 = 0.0007f;
        limb(b, twig, s.twig, 3, 3, 1.0f, 1.0f, q.phase);
        dressSprig(b, rng, q, s.dress);
    };
    if (!whole) {
        sprig(Vec3{0.0f, 0.0f, 0.0f}, Vec3{0.006f, s.sprig * 0.5f, 0.0f}, Vec3{0.0f, s.sprig, 0.0f}, 1.0f);
        return;
    }
    // La rama: sus ramitas en abanico, las de atras mas oscuras.
    const float height = s.sprig * (s.sprig > 0.19f ? 1.75f : 2.9f);
    const float width = height * 0.46f;
    const int count = s.sprig > 0.19f ? 15 : 24;
    Limb wood;
    wood.way = curve(Vec3{0.0f, 0.0f, -0.02f}, Vec3{0.02f, height * 0.4f, -0.02f}, Vec3{0.0f, height * 0.72f, 0.0f}, 0.008f, 0.4f);
    wood.r0 = 0.004f;
    wood.r1 = 0.0015f;
    limb(b, wood, shaded(s.wood, 0.7f), 4, 5, 1.0f, 1.0f, 0.2f);
    for (int i = 0; i < count; ++i) {
        const float f = (static_cast<float>((i * 7) % count) + 0.5f) / static_cast<float>(count);
        const float side = rng.range(-1.0f, 1.0f);
        const float reach = std::sqrt(std::max(1.0f - std::pow(f * 1.6f - 0.8f, 2.0f), 0.05f));
        const float z = (static_cast<float>(i) / static_cast<float>(count) - 0.5f) * 0.12f;
        const Vec3 to{side * width * reach, height * mixf(0.2f, 1.0f, f), z};
        const Vec3 from{to.x * 0.35f, std::max(to.y - s.sprig * 0.95f, 0.0f), z * 0.5f};
        const Vec3 control{to.x * 0.8f, mixf(from.y, to.y, 0.45f), z};
        sprig(from, control, to, mixf(0.6f, 1.06f, static_cast<float>(i) / static_cast<float>(count - 1)));
    }
}

}  // namespace

ClusterExtent clusterExtent(int layer) {
    static const std::array<ClusterExtent, kPlantClusterLayers> kExtents = [] {
        std::array<ClusterExtent, kPlantClusterLayers> all{};
        for (int i = 0; i < kPlantClusterLayers; ++i) {
            Builder b(0);
            canonicalCluster(b, i);
            ClusterExtent& e = all[static_cast<std::size_t>(i)];
            if (b.vertices.empty()) continue;
            float half = 0.0f;
            float low = 1e9f;
            float high = -1e9f;
            for (const Vertex& v : b.vertices) {
                half = std::max(half, std::abs(v.p.x));
                low = std::min(low, v.p.y);
                high = std::max(high, v.p.y);
            }
            e.width = half * 2.06f;
            e.below = std::max(-low, 0.0f) + (high - low) * 0.015f;
            e.height = (high - low) * 1.03f;
            e.length = std::max(high - std::max(low, 0.0f), 0.01f);
        }
        // (`length`: lo que mide el tallo de la ramita, sin las hojas de la punta.)
        for (int i = 0; i < 9; ++i) all[static_cast<std::size_t>(i) * 2].length = bushOf(i).sprig;
        return all;
    }();
    return kExtents[static_cast<std::size_t>(std::clamp(layer, 0, kPlantClusterLayers - 1))];
}

Vec3 clusterColor(int layer) {
    if (layer >= 2 * 10) return Vec3{0.40f, 0.30f, 0.185f};  // hojarasca
    const Look look = layer / 2 == 9 ? brambleGreen() : bushOf(layer / 2).dress.look;
    return core::lerp(look.base, look.tip, 0.5f);
}

void canonicalCluster(Builder& b, int layer) {
    if (layer < 20) {
        canonicalSprig(b, layer);
    } else {
        canonicalLitter(b, layer);
    }
}

bool buildBrush(Builder& b, Rng& rng, PlantKind kind, int variant) {
    switch (kind) {
        case PlantKind::Shrub: shrub(b, rng, variant); return true;
        case PlantKind::Boxwood: boxwood(b, rng, variant); return true;
        case PlantKind::Rockrose: rockrose(b, rng, variant); return true;
        case PlantKind::Broom: broom(b, rng, variant); return true;
        case PlantKind::Gorse: gorse(b, rng, variant); return true;
        case PlantKind::Hawthorn: hawthorn(b, rng, variant); return true;
        case PlantKind::Rosemary: rosemary(b, rng, variant); return true;
        case PlantKind::TallHeath: tallHeath(b, rng, variant); return true;
        case PlantKind::BushWillow: bushWillow(b, rng, variant); return true;
        case PlantKind::Sapling: sapling(b, rng, variant); return true;
        case PlantKind::Bramble: bramble(b, rng, variant); return true;
        case PlantKind::Ivy: ivy(b, rng, variant); return true;
        case PlantKind::Bracken: bracken(b, rng, variant); return true;
        case PlantKind::Reed: reed(b, rng, variant); return true;
        case PlantKind::TallTussock: tallTussock(b, rng, variant); return true;
        default: return false;
    }
}

}  // namespace cramion::asset::plants
