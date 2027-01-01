#include "RigidLod.h"

#include <CramionFX/core/Parallel.h>

#include <algorithm>
#include <array>
#include <bit>
#include <atomic>
#include <cmath>
#include <cstring>
#include <limits>
#include <numeric>

namespace cramion::asset {
namespace {

using core::Vec2;
using core::Vec3;

constexpr std::uint32_t kNone = 0xFFFFFFFFu;
constexpr float kFar = std::numeric_limits<float>::max();

// --- Lo que cuenta cada cosa, en "distancia" (el error de un nivel) ---
// El borde de una malla abierta: las baldosas de un terreno se simplifican por
// separado y entre dos vecinas quedaria una rendija.
constexpr float kBorderWeight = 2.0f;
// La linea entre dos materiales, y las aristas de mas de dos caras.
constexpr float kLineWeight = 1.0f;
// Lo que se puede perder de golpe (una zona de otro material, una pieza suelta):
// lo que tape esta parte de un pixel. Una raya se ve por su ancho; lo que mide
// menos de un pixel por los dos lados, por su superficie.
constexpr float kSeen = 0.25f;
// Una zona con su propio trozo de textura: lo de al lado suele parecerse.
constexpr float kTextureArea = 0.6f;
// Lo que resbala la textura (que se corra dos pixeles no se ve).
constexpr float kTextureWeight = 0.5f;
// Cambio medio de la normal y del color en lo que cambia, por su tamano.
constexpr float kNormalWeight = 0.25f;
constexpr float kColorWeight = 0.4f;
// Muchas piezas del mismo material: cuantas hacen falta, que parte de la
// superficie del modelo tienen que ser y con que tamano (veces el error) se
// empiezan a repartir: las hojas antes, que de lejos son ruido.
constexpr std::size_t kCrowdParts = 8;
constexpr double kCrowdArea = 0.03;
constexpr float kCrowdLeaf = 2.2f;
constexpr std::uint32_t kCrowdCard = 16;  // triangulos de una hoja, como mucho
constexpr float kCrowdSolid = 0.6f;
constexpr float kCrowdLeast = 4.0f;  // las que quedan como poco
// Solo se va la que tiene al lado una de las que se quedan (a estas veces el
// tamano que tendra): que no desaparezca la punta de una antena.
constexpr float kCrowdNear = 1.8f;
// Y si estaban mas separadas, a estas veces la distancia que habia a la mas cercana
// (repartidas las que quedan); pero no a mas de estos pixeles, que dos rayas asi de
// separadas se ven una a una.
constexpr float kCrowdApart = 1.5f;
constexpr float kCrowdFar = 4.0f;
// Lo mas que puede crecer una, en veces el tamano que se busca (si a la mas cercana ya
// no le cabe, a otra de las que tenga cerca).
constexpr float kCrowdRoom = 1.5f;
constexpr std::size_t kCrowdChoices = 4;

// Las largas (surcos, barrotes, briznas): las que quedan se ensanchan, no se
// alargan, hasta esta parte de un pixel.
constexpr float kCrowdStrip = 0.5f;
constexpr float kCrowdBlade = 1.0f;  // (las recortadas por alfa)
constexpr float kCrowdLong = 4.0f;   // veces mas largas que anchas
constexpr float kCrowdBent = 2.0f;   // lo que se apartan de su eje, en veces su ancho
constexpr float kCrowdAligned = 0.97f;  // el coseno entre dos que van igual
// Una zona de menos de estos pixeles de ancho no puede perder (ni ganar) mas que
// esta parte de lo que se ve de ella por cada lado: sus bordes se mueven menos de
// un pixel, pero cien surcos que adelgazan a la vez cambian el color del campo.
constexpr float kThin = 3.0f;
constexpr float kKeepArea = 0.3f;
// Dos capas casi pegadas (una cancha sobre el cesped, un cartel en la pared):
// cada una se puede acercar a la otra esta parte de lo que las separa.
constexpr float kLayerShare = 0.3f;
constexpr float kLayerReach = 0.05f;     // del tamano del modelo: mas lejos no se mira
constexpr float kLayerBack = 2e-3f;      // las dos caras de una chapa, si es mas fina: no

// Cada vuelta admite un error mayor que la anterior.
constexpr float kFirstError = 6e-5f;  // del tamano del modelo
constexpr std::size_t kMaxStar = 96;
constexpr float kErrorStep = 1.5f;
constexpr float kLastError = 0.3f;
// Dos puntos de medida a menos de esta parte del error dicen lo mismo.
constexpr float kSampleGap = 0.25f;
// En cada vuelta se pregunta a uno de cada tantos puntos, repartidos: de dos vecinos
// solo se puede mover uno, y medir es lo caro.
constexpr std::uint32_t kTurns = 8;

float square(float x) { return x * x; }

// El error (un pixel, a la distancia a la que se empieza a usar) con que se deja de
// ver algo de ancho x largo.
float seenUntil(float width, float length) { return std::min(width / kSeen, std::sqrt(width * length / kSeen)); }

// El punto del triangulo mas cercano a p: su distancia al cuadrado y el peso de b
// y de c en el.
inline float nearest(const Vec3& p, const Vec3& a, const Vec3& b, const Vec3& c, float& v, float& w) {
    const Vec3 ab = b - a, ac = c - a, ap = p - a;
    const float d1 = core::dot(ab, ap), d2 = core::dot(ac, ap);
    if (d1 <= 0.0f && d2 <= 0.0f) {
        v = w = 0.0f;
        return core::dot(ap, ap);
    }
    const Vec3 bp = p - b;
    const float d3 = core::dot(ab, bp), d4 = core::dot(ac, bp);
    if (d3 >= 0.0f && d4 <= d3) {
        v = 1.0f;
        w = 0.0f;
        return core::dot(bp, bp);
    }
    const Vec3 cp = p - c;
    const float d5 = core::dot(ab, cp), d6 = core::dot(ac, cp);
    if (d6 >= 0.0f && d5 <= d6) {
        v = 0.0f;
        w = 1.0f;
        return core::dot(cp, cp);
    }
    const float vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) {
        v = d1 / (d1 - d3);
        w = 0.0f;
    } else {
        const float vb = d5 * d2 - d1 * d6;
        const float va = d3 * d6 - d5 * d4;
        if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) {
            v = 0.0f;
            w = d2 / (d2 - d6);
        } else if (va <= 0.0f && d4 - d3 >= 0.0f && d5 - d6 >= 0.0f) {
            w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
            v = 1.0f - w;
        } else {
            const float sum = va + vb + vc;
            if (!(std::abs(sum) > 1e-30f)) {  // (sin area)
                v = w = 0.0f;
                return core::dot(ap, ap);
            }
            v = vb / sum;
            w = vc / sum;
        }
    }
    const Vec3 q = ap - ab * v - ac * w;
    return core::dot(q, q);
}

// Lo mismo contra cuatro triangulos a la vez: con 900.000 triangulos se mide
// cientos de millones de veces.
using Float4 = float __attribute__((vector_size(16)));
struct Four {
    Float4 ax, ay, az;  // un vertice y los dos lados que salen de el
    Float4 bx, by, bz;
    Float4 cx, cy, cz;
    Float4 bb, bc, cc;
    Float4 one_over_area, one_over_bb, one_over_cc, one_over_far;  // (0 = sin area, o sin largo)

    void set(std::size_t i, const Vec3& a, const Vec3& b, const Vec3& c) {
        const Vec3 ab = b - a, ac = c - a;
        ax[i] = a.x, ay[i] = a.y, az[i] = a.z;
        bx[i] = ab.x, by[i] = ab.y, bz[i] = ab.z;
        cx[i] = ac.x, cy[i] = ac.y, cz[i] = ac.z;
        const float d00 = core::dot(ab, ab), d01 = core::dot(ab, ac), d11 = core::dot(ac, ac);
        bb[i] = d00, bc[i] = d01, cc[i] = d11;
        const float area = d00 * d11 - d01 * d01, far = core::dot(c - b, c - b);
        one_over_area[i] = area > 1e-9f * d00 * d11 ? 1.0f / area : 0.0f;
        one_over_bb[i] = d00 > 0.0f ? 1.0f / d00 : 0.0f;
        one_over_cc[i] = d11 > 0.0f ? 1.0f / d11 : 0.0f;
        one_over_far[i] = far > 0.0f ? 1.0f / far : 0.0f;
    }
    void nearest(const Vec3& p, Float4& d2, Float4& v, Float4& w) const {
        const Float4 zero{}, one = zero + 1.0f;
        const auto clamped = [&](Float4 x) {
            x = x < zero ? zero : x;
            return x > one ? one : x;
        };
        const Float4 x = p.x - ax, y = p.y - ay, z = p.z - az;
        const auto distance = [&](Float4 s, Float4 t) {
            const Float4 dx = x - s * bx - t * cx, dy = y - s * by - t * cy, dz = z - s * bz - t * cz;
            return dx * dx + dy * dy + dz * dz;
        };
        const Float4 pb = x * bx + y * by + z * bz, pc = x * cx + y * cy + z * cz;
        // Los tres lados...
        const Float4 s0 = clamped(pb * one_over_bb), t1 = clamped(pc * one_over_cc), t2 = clamped((pc - pb - bc + bb) * one_over_far);
        const Float4 e0 = distance(s0, zero), e1 = distance(zero, t1), e2 = distance(one - t2, t2);
        d2 = e0, v = s0, w = zero;
        auto closer = e1 < d2;
        d2 = closer ? e1 : d2, v = closer ? zero : v, w = closer ? t1 : w;
        closer = e2 < d2;
        d2 = closer ? e2 : d2, v = closer ? one - t2 : v, w = closer ? t2 : w;
        // ...y lo de dentro.
        const Float4 s = (cc * pb - bc * pc) * one_over_area, t = (bb * pc - bc * pb) * one_over_area;
        const auto inside = (s >= zero) & (t >= zero) & (s + t <= one) & (one_over_area > zero);
        d2 = inside ? distance(s, t) : d2, v = inside ? s : v, w = inside ? t : w;
    }
};

inline float toSegment(const Vec3& p, const Vec3& a, const Vec3& b) {
    const Vec3 ab = b - a, ap = p - a;
    const float length2 = core::dot(ab, ab);
    const float t = length2 > 0.0f ? std::clamp(core::dot(ap, ab) / length2, 0.0f, 1.0f) : 0.0f;
    return core::length(ap - ab * t);
}

inline float apart(const Vec2& a, const Vec2& b) { return std::sqrt(square(a.x - b.x) + square(a.y - b.y)); }
inline Vec2 mix(const Vec2& a, const Vec2& b, const Vec2& c, float v, float w) {
    return Vec2{a.x + (b.x - a.x) * v + (c.x - a.x) * w, a.y + (b.y - a.y) * v + (c.y - a.y) * w};
}
// (los canales de cada color, en [0, 1])
inline std::array<float, 4> unpack(std::uint32_t color) {
    return {static_cast<float>(color & 255u) / 255.0f, static_cast<float>((color >> 8) & 255u) / 255.0f,
            static_cast<float>((color >> 16) & 255u) / 255.0f, static_cast<float>(color >> 24) / 255.0f};
}

inline float colorDistance(std::uint32_t a, std::uint32_t b) {
    const std::array<float, 4> x = unpack(a), y = unpack(b);
    float off = 0.0f;
    for (std::size_t k = 0; k < 4; ++k) off = std::max(off, std::abs(x[k] - y[k]));
    return off;
}

// Conjuntos que se van juntando.
struct Groups {
    std::vector<std::uint32_t> parent;
    explicit Groups(std::size_t count) : parent(count) { std::iota(parent.begin(), parent.end(), 0u); }
    std::uint32_t find(std::uint32_t i) {
        while (parent[i] != i) {
            parent[i] = parent[parent[i]];
            i = parent[i];
        }
        return i;
    }
    void join(std::uint32_t a, std::uint32_t b) {
        a = find(a);
        b = find(b);
        if (a != b) parent[std::max(a, b)] = std::min(a, b);
    }
};

// Las aristas de la malla, cada una con sus triangulos seguidos.
struct EdgeUse {
    std::uint64_t key = 0;  // los dos puntos, el menor delante
    std::uint32_t corner = 0;  // la esquina donde empieza
};
void sortEdges(std::vector<EdgeUse>& edges, std::uint64_t highest) {
    std::vector<EdgeUse> other(edges.size());
    constexpr int kBits = 11;
    for (int shift = 0; shift < 64 && (highest >> shift) != 0; shift += kBits) {
        std::array<std::uint32_t, (1u << kBits) + 1> start{};
        for (const EdgeUse& e : edges) ++start[((e.key >> shift) & ((1u << kBits) - 1)) + 1];
        for (std::size_t i = 1; i < start.size(); ++i) start[i] += start[i - 1];
        for (const EdgeUse& e : edges) other[start[(e.key >> shift) & ((1u << kBits) - 1)]++] = e;
        edges.swap(other);
    }
}

// Un arbol de cajas con los triangulos, para lanzar rayos.
class RayTree {
public:
    struct Hit {
        float distance = kFar;
        std::uint32_t triangle = kNone;
        float v = 0.0f, w = 0.0f;
    };
    RayTree(const std::vector<Vec3>& points, const std::vector<std::uint32_t>& corners) : points_(points), corners_(corners) {
        const std::size_t count = corners.size() / 3, leaves = (count + 3) / 4;
        if (count == 0) return;
        order_.resize(count);
        std::iota(order_.begin(), order_.end(), 0u);
        middle_.resize(count);
        for (std::size_t t = 0; t < count; ++t) middle_[t] = points[corners[t * 3]] + points[corners[t * 3 + 1]] + points[corners[t * 3 + 2]];
        nodes_.resize(leaves * 2 - 1);
        fours_.resize(leaves);
        // (las ramas pequenas, en varios hilos)
        std::vector<Branch> branches;
        build(Branch{0, 0, static_cast<std::uint32_t>(count)}, &branches);
        core::parallelFor(branches.size(), 1, [&](std::size_t begin, std::size_t end) {
            for (std::size_t i = begin; i < end; ++i) build(branches[i], nullptr);
        });
        join(0);
    }
    // Lo primero que toca el rayo entre `least` y `reach`, de lo que `accept`
    // (triangulo, distancia, v, w) de por bueno.
    template <typename Accept>
    Hit first(const Vec3& from, const Vec3& way, float least, float reach, const Accept& accept) const {
        Hit best;
        if (nodes_.empty()) return best;
        const auto inverse = [](float x) { return 1.0f / (std::abs(x) > 1e-12f ? x : std::copysign(1e-12f, x)); };
        const Vec3 one{inverse(way.x), inverse(way.y), inverse(way.z)};
        float far = reach;
        const auto enter = [&](const Node& n) {
            const float x0 = (n.low.x - from.x) * one.x, x1 = (n.high.x - from.x) * one.x;
            const float y0 = (n.low.y - from.y) * one.y, y1 = (n.high.y - from.y) * one.y;
            const float z0 = (n.low.z - from.z) * one.z, z1 = (n.high.z - from.z) * one.z;
            const float in = std::max(std::min(x0, x1), std::max(std::min(y0, y1), std::max(std::min(z0, z1), 0.0f)));
            const float out = std::min(std::max(x0, x1), std::min(std::max(y0, y1), std::max(z0, z1)));
            return in <= out * 1.00001f + 1e-20f && in < far ? in : kFar;
        };
        struct Pending {
            std::uint32_t node;
            float in;
        };
        std::array<Pending, 64> stack;
        std::size_t top = 0;
        stack[top++] = Pending{0, enter(nodes_[0])};
        while (top > 0) {
            const Pending next = stack[--top];
            if (next.in >= far) continue;
            const Node& node = nodes_[next.node];
            if (node.right != 0) {
                const std::uint32_t left = next.node + 1;
                const float a = enter(nodes_[left]), b = enter(nodes_[node.right]);
                const Pending x{left, a}, y{node.right, b};
                const Pending& late = a < b ? y : x;
                const Pending& soon = a < b ? x : y;
                if (late.in < far) stack[top++] = late;
                if (soon.in < far) stack[top++] = soon;
                continue;
            }
            const Triangles& f = fours_[node.leaf];
            const Float4 px = way.y * f.c[2] - way.z * f.c[1], py = way.z * f.c[0] - way.x * f.c[2], pz = way.x * f.c[1] - way.y * f.c[0];
            const Float4 determinant = f.b[0] * px + f.b[1] * py + f.b[2] * pz;
            const Float4 zero{}, lowest = zero + 1e-30f;
            const auto flat = (determinant < lowest) & (determinant > -lowest);
            const Float4 over = 1.0f / (flat ? zero + 1.0f : determinant);
            const Float4 sx = from.x - f.a[0], sy = from.y - f.a[1], sz = from.z - f.a[2];
            const Float4 v = (sx * px + sy * py + sz * pz) * over;
            const Float4 qx = sy * f.b[2] - sz * f.b[1], qy = sz * f.b[0] - sx * f.b[2], qz = sx * f.b[1] - sy * f.b[0];
            const Float4 w = (way.x * qx + way.y * qy + way.z * qz) * over;
            const Float4 distance = (f.c[0] * qx + f.c[1] * qy + f.c[2] * qz) * over;
            const auto hit = ~flat & (v >= zero) & (w >= zero) & (v + w <= zero + 1.0f) & (distance > zero + least) & (distance < zero + far);
            for (std::uint32_t k = 0; k < 4; ++k) {
                if (hit[k] == 0 || distance[k] >= far) continue;
                const std::size_t slot = static_cast<std::size_t>(node.leaf) * 4 + k;
                if (slot >= order_.size() || !accept(order_[slot], distance[k], v[k], w[k])) continue;
                far = distance[k];
                best = Hit{distance[k], order_[slot], v[k], w[k]};
            }
        }
        return best;
    }

private:
    struct Node {
        Vec3 low;
        std::uint32_t right = 0;  // (la otra rama va justo detras del nodo) 0 = una hoja
        Vec3 high;
        std::uint32_t leaf = 0;
    };
    struct Triangles {  // cuatro: un vertice y los dos lados que salen de el
        Float4 a[3], b[3], c[3];
    };
    struct Branch {
        std::uint32_t node = 0, first = 0, last = 0;
    };
    static constexpr std::uint32_t kBranch = 4096;
    void build(const Branch& x, std::vector<Branch>* later) {
        const std::uint32_t count = x.last - x.first;
        if (later != nullptr && count <= kBranch) {
            later->push_back(x);
            return;
        }
        Node& node = nodes_[x.node];
        if (count <= 4) {
            node.right = 0;
            node.leaf = x.first / 4;
            Triangles& f = fours_[node.leaf];
            node.low = Vec3{kFar, kFar, kFar};
            node.high = Vec3{-kFar, -kFar, -kFar};
            for (std::uint32_t k = 0; k < 4; ++k) {
                const std::uint32_t t = order_[std::min(x.first + k, x.last - 1)];
                const Vec3 a = points_[corners_[t * 3]], b = points_[corners_[t * 3 + 1]], c = points_[corners_[t * 3 + 2]];
                f.a[0][k] = a.x, f.a[1][k] = a.y, f.a[2][k] = a.z;
                f.b[0][k] = b.x - a.x, f.b[1][k] = b.y - a.y, f.b[2][k] = b.z - a.z;
                f.c[0][k] = c.x - a.x, f.c[1][k] = c.y - a.y, f.c[2][k] = c.z - a.z;
                for (const Vec3& p : {a, b, c}) {
                    node.low = Vec3{std::min(node.low.x, p.x), std::min(node.low.y, p.y), std::min(node.low.z, p.z)};
                    node.high = Vec3{std::max(node.high.x, p.x), std::max(node.high.y, p.y), std::max(node.high.z, p.z)};
                }
            }
            return;
        }
        Vec3 low{kFar, kFar, kFar}, high{-kFar, -kFar, -kFar};
        for (std::uint32_t i = x.first; i < x.last; ++i) {
            const Vec3& p = middle_[order_[i]];
            low = Vec3{std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
            high = Vec3{std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
        }
        const Vec3 size = high - low;
        const int axis = size.x >= size.y && size.x >= size.z ? 0 : size.y >= size.z ? 1 : 2;
        const auto key = [&](std::uint32_t t) { return axis == 0 ? middle_[t].x : axis == 1 ? middle_[t].y : middle_[t].z; };
        const std::uint32_t leaves = (count + 3) / 4, half = leaves / 2;
        std::nth_element(order_.begin() + x.first, order_.begin() + x.first + half * 4, order_.begin() + x.last,
                         [&](std::uint32_t a, std::uint32_t b) { return key(a) != key(b) ? key(a) < key(b) : a < b; });
        node.right = x.node + half * 2;
        build(Branch{x.node + 1, x.first, x.first + half * 4}, later);
        build(Branch{x.node + half * 2, x.first + half * 4, x.last}, later);
    }
    // (las cajas de arriba, cuando ya estan las de abajo)
    void join(std::uint32_t at) {
        Node& node = nodes_[at];
        if (node.right == 0) return;
        join(at + 1);
        join(node.right);
        const Node &a = nodes_[at + 1], &b = nodes_[node.right];
        node.low = Vec3{std::min(a.low.x, b.low.x), std::min(a.low.y, b.low.y), std::min(a.low.z, b.low.z)};
        node.high = Vec3{std::max(a.high.x, b.high.x), std::max(a.high.y, b.high.y), std::max(a.high.z, b.high.z)};
    }
    const std::vector<Vec3>& points_;
    const std::vector<std::uint32_t>& corners_;
    std::vector<Vec3> middle_;
    std::vector<std::uint32_t> order_;
    std::vector<Node> nodes_;
    std::vector<Triangles> fours_;
};

class Simplifier {
public:
    Simplifier(const ModelData& model, std::size_t vertex_count, const std::atomic<bool>* cancel)
        : vertices_(model.vertices.get()),
          colors_(model.vertex_colors.get()),
          light_uvs_(model.lightmap_uvs),
          vertex_count_(vertex_count),
          cancel_(cancel) {
        has_colors_ = colors_.size() >= vertex_count;
        has_light_ = light_uvs_.size() >= vertex_count;
    }

    bool cancelled() const { return cancel_ != nullptr && cancel_->load(std::memory_order_relaxed); }

    bool load(const ModelData& model, const std::vector<RigidLod::Use>& use);
    void run(std::size_t max_levels, std::vector<RigidLod::Level>& levels, std::vector<RigidLod::Added>& added);

private:
    struct Attributes {
        Vec3 normal;
        Vec2 uv;
        Vec2 light_uv;
        std::uint32_t color = 0xFFFFFFFFu;
    };
    // Un punto de la malla original, en la lista del triangulo que lo cubre ahora.
    struct Sample {
        Vec3 position;
        std::uint32_t next = kNone;
        Vec3 normal;
        float area = 0.0f;
        Vec2 uv;
        Vec2 light_uv;
        float uv_scale = 0.0f;     // unidades del modelo por unidad de UV (0 = un solo color)
        float light_scale = 0.0f;
        float uv_limit = 0.0f;     // lo mas que puede costar perder su textura
        float material_limit = 0.0f;
        std::uint32_t color = 0xFFFFFFFFu;
        std::uint32_t material = 0;
        std::uint32_t face = 0;    // el triangulo en el que estaba (faces_)
        // Lo que puede avanzar y retroceder (por la normal de su cara) sin pasar al
        // otro lado de la capa de delante o de la de detras, y lo que cuesta pasarse.
        float front = kFar, back = kFar;
        float front_limit = 0.0f, back_limit = 0.0f;
    };
    struct StarTriangle {
        std::uint32_t triangle = 0;
        std::uint32_t corner = 0;      // la de a
        std::uint32_t c = 0, d = 0;    // los otros dos puntos: (a, c, d) en orden
        std::uint32_t wa = 0, wc = 0, wd = 0;  // sus vertices
        std::uint32_t material = 0;
        Attributes at[3];
    };
    enum class Line : std::uint8_t { None, Border, Material, Seam };
    struct Neighbor {
        std::uint32_t point = 0;
        Line line = Line::None;
        float distance = 0.0f;
    };
    // Un triangulo donde puede caer un punto de la malla.
    struct Target {
        Vec3 p[3];
        Attributes at[3];
        std::uint32_t triangle = 0;
        std::uint32_t material = 0;
        std::uint32_t star = 0;      // su hueco en la estrella (los que se mueven)
        std::uint32_t wedge = kNone; // la esquina en b: un vertice, o kNone = uno nuevo
    };
    struct Assigned {
        std::uint32_t sample = 0;
        std::uint32_t triangle = 0;
    };
    struct Scratch {
        std::vector<Four> fours;      // los `targets`, de cuatro en cuatro
        std::vector<float> near;      // a que distancia esta cada uno, y donde
        std::vector<StarTriangle> star;
        std::vector<Neighbor> neighbors;
        std::vector<Target> targets;  // primero los que se mueven; detras, los de fuera
        std::vector<Assigned> assigned;
        std::size_t moved = 0;
        bool watched = false;  // alguno es de una zona fina
    };
    // Lo que se toca de un mismo material.
    struct Zone {
        float width = 0.0f;
        float limit = 0.0f;     // el error con que puede desaparecer
        // Su superficie vista por cada eje: cuando empezo a ser fina y ahora.
        std::array<float, 3> first{}, now{};
        float length = 0.0f;
        float unseen = 0.0f;    // y la que con este error ya no se ve
        float scale = 1.0f;     // lo que crece su pieza (la de un monton)
        bool entered = false;
        bool watched = false;
    };
    struct Change {
        std::uint32_t zone = 0;
        std::array<float, 3> by{};
    };
    // Una pieza suelta: sus triangulos seguidos en part_triangles_.
    struct Part {
        std::uint32_t first = 0, count = 0;
        float drop_at = 0.0f;
        // Las de un monton: entre cuantas esta, en que orden se va, lo que se ve
        // de ella (el lado de su silueta) y desde donde crece: su centro o, si esta
        // abierta (un surco, una mata sin fondo), su borde, que es por donde se apoya.
        std::uint32_t crowd = 0;
        float order = 0.0f;
        float side = 0.0f;
        float when = 0.0f;
        Vec3 center;
        std::uint32_t group = 0;
        bool gone = false;
        bool strip = false;  // larga: `side` es su ancho, y va por `axis`
        Vec3 axis;
        float length = 0.0f;
        float from = 0.0f, to = 0.0f;  // por su eje, desde donde hasta donde llegaban todas
        Vec3 face;           // su superficie vista por cada eje
        float area = 0.0f;   // su superficie entera
        float open = 0.0f;   // lo que mide su borde
        float near = 0.0f;   // a que distancia tenia la mas cercana
        float until = 0.0f;  // y con que error deja de verse ella sola
        float carry = 0.0f;  // su superficie y la de las que se fueron y tapa ella
        // Las hojas van al centro de todas esas, sin salirse de donde estaban: que la
        // copa no engorde.
        bool leaf = false;
        Vec3 sum, low, high;
        Vec3 size;  // (la caja de ella sola)
        Vec3 spot() const {
            if (leaf && carry > 0.0f) return sum * (1.0f / carry);
            return strip ? center + axis * ((from + to) * 0.5f) : center;
        }
        // Donde cabe una hoja: por donde estaban todas y, de lado, al menos la mitad de lo
        // que ocupan por el otro (una fila de briznas no tiene fondo).
        std::array<Vec3, 2> room() const {
            const float least = 0.25f * std::max(high.x - low.x, high.z - low.z), x = 0.5f * (low.x + high.x), z = 0.5f * (low.z + high.z);
            return {Vec3{std::min(low.x, x - least), low.y, std::min(low.z, z - least)}, Vec3{std::max(high.x, x + least), high.y, std::max(high.z, z + least)}};
        }
        // Lo que la separa de otra (kFar = no la puede tapar). Las hojas, cualquiera; lo
        // demas, entre iguales: un pasamanos no tapa un poste. Dos tramos que van en
        // linea, lo que haya entre sus puntas.
        float apart(const Part& other) const {
            const Vec3 off = other.spot() - spot();
            if (leaf) return core::length(off);
            if (strip != other.strip || (strip && std::abs(core::dot(axis, other.axis)) < kCrowdAligned)) return kFar;
            if (!strip) return core::length(off);
            const float along = core::dot(off, axis), gap = std::max(std::abs(along) - 0.5f * (to - from + other.to - other.from), 0.0f);
            return std::sqrt(std::max(core::dot(off, off) - along * along, 0.0f) + gap * gap);
        }
        // Por donde se busca: su centro y, las largas, sus puntas.
        std::size_t spots(std::array<Vec3, 3>& out) const {
            out[0] = spot();
            if (!strip || leaf) return 1;
            out[1] = center + axis * from;
            out[2] = center + axis * to;
            return 3;
        }
        void take(const Part& other) {
            carry += other.carry;
            sum = sum + other.sum;
            low = Vec3{std::min(low.x, other.low.x), std::min(low.y, other.low.y), std::min(low.z, other.low.z)};
            high = Vec3{std::max(high.x, other.high.x), std::max(high.y, other.high.y), std::max(high.z, other.high.z)};
            if (leaf || !strip) return;
            const float a = core::dot(other.center + other.axis * other.from - center, axis), b = core::dot(other.center + other.axis * other.to - center, axis);
            from = std::min(from, std::min(a, b));
            to = std::max(to, std::max(a, b));
        }
        float scale = 1.0f;  // lo que crece para taparla: lo que se le mueva se vera asi de grande
        // La parte que queda de las que son como ella con ese error.
        float share(float limit) const {
            const float wanted = std::max(when * limit, 1e-20f), ratio = side / wanted;
            return std::clamp(strip ? ratio * std::min(length / wanted, 1.0f) : square(ratio),
                              std::min(kCrowdLeast / static_cast<float>(crowd), 1.0f), 1.0f);
        }
        // Lo que crece para tapar `more` veces su superficie. La larga, primero hasta
        // donde llegaban las que iban en linea con ella (las rayas de la calle, los
        // tramos de un pasamanos); luego solo de ancho y, cuando ya es tan ancha como
        // larga, de las dos: {de ancho, de largo}. Las demas, {x, y, z}. Y las hojas, lo
        // que no quepa hacia un lado (la hierba no se hace mas alta) hacia los otros.
        std::array<float, 3> grown(float more) const {
            const std::array<Vec3, 2> box = room();
            const Vec3 wide = box[1] - box[0];
            if (strip) {
                float along = std::clamp((to - from) / length, 1.0f, std::max(more, 1.0f));
                if (side * more > length * along * along) along = std::sqrt(side * more / length);
                if (leaf) along = std::min(along, std::max((std::abs(axis.x) * wide.x + std::abs(axis.y) * wide.y + std::abs(axis.z) * wide.z) / length, 1.0f));
                return {more / along, along, 1.0f};
            }
            const float even = std::sqrt(more);
            std::array<float, 3> out{even, even, even};
            if (!leaf) return out;
            // (que de frente, de lado y desde arriba tape lo mismo que todas; lo que no
            // pueda ser, repartido segun lo que se ve de ella por cada eje)
            const float own[3] = {size.x, size.y, size.z}, most[3] = {wide.x, wide.y, wide.z}, seen[3] = {face.x, face.y, face.z};
            bool full[3] = {false, false, false};
            for (int turn = 0; turn < 2; ++turn) {
                std::size_t worst = 3;
                float over = 1.001f;
                for (std::size_t k = 0; k < 3; ++k) {
                    if (!full[k] && own[k] > 0.0f && own[k] * out[k] > most[k] * over) over = own[k] * out[k] / most[k], worst = k;
                }
                if (worst == 3) break;
                full[worst] = true;
                out[worst] = std::max(most[worst] / own[worst], 1.0f);
                float wanted = 0.0f, weight = 1e-20f;
                for (std::size_t k = 0; k < 3; ++k) {
                    const std::size_t i = (k + 1) % 3, j = (k + 2) % 3;
                    if (full[i] && full[j]) continue;
                    if (full[i] || full[j]) {
                        wanted += seen[k] * std::log(more / out[full[i] ? i : j]);
                        weight += seen[k];
                    } else {
                        wanted += seen[k] * 2.0f * std::log(more);
                        weight += seen[k] * 4.0f;
                    }
                }
                const float rest = std::exp(wanted / weight);
                for (std::size_t k = 0; k < 3; ++k) out[k] = full[k] ? out[k] : std::max(rest, 1.0f);
            }
            return out;
        }
        bool fits(const Part& other, float limit) const {
            Part whole = *this;
            whole.take(other);
            const float more = whole.carry / std::max(area, 1e-30f);
            return side * (strip ? whole.grown(more)[0] : std::sqrt(more)) <= kCrowdRoom * when * limit;
        }
        // Hasta donde puede estar la que la tape si se va.
        float reach(float limit) const {
            return std::max(kCrowdNear * when * limit, std::min(kCrowdApart * near / (strip ? share(limit) : std::sqrt(share(limit))), kCrowdFar * limit));
        }
    };
    struct Choice {
        std::uint32_t point = 0;
        std::uint32_t to = 0;
        float cost = 0.0f;
        float key = 0.0f;
    };

    Attributes attributes(std::uint32_t wedge) const {
        Attributes out;
        if (wedge < vertex_count_) {
            const SkinnedVertex& v = vertices_[wedge];
            out.normal = v.normal;
            out.uv = v.uv;
            if (has_light_) out.light_uv = light_uvs_[wedge];
            if (has_colors_) out.color = colors_[wedge];
        } else {
            const RigidLod::Added& x = added_[wedge - vertex_count_];
            out.normal = x.normal;
            out.uv = x.uv;
            out.light_uv = x.lightmap_uv;
            out.color = x.color;
        }
        return out;
    }

    void weld(const std::vector<std::uint32_t>& corners);
    void mendSeams();
    void measureAreas(const std::vector<RigidLod::Use>& use);
    void addSamples();
    void addSample(std::uint32_t triangle, float b, float c, float area);
    void loadStar(std::uint32_t a, Scratch& s) const;
    void chooseWedge(const Scratch& s, std::uint32_t a, std::uint32_t b, float limit, Target& m) const;
    void classify(Scratch& s) const;
    void addOutside(std::uint32_t a, std::uint32_t b, Scratch& s) const;
    float cost(Scratch& s, std::uint32_t a, std::uint32_t b, float limit, float stop, const std::uint32_t* wedges) const;
    float covers(Scratch& s, std::uint32_t a, std::uint32_t b, float stop) const;
    float lineCost(const Scratch& s, std::uint32_t a, std::uint32_t b) const;
    void evaluate(std::uint32_t a, float limit, Scratch& s);
    void plan(const Choice& choice, float limit, std::uint32_t* wedges, Scratch& s) const;
    void apply(const Choice& choice, float limit, const std::uint32_t* wedges, Scratch& s);
    void compact(std::uint32_t p);
    void findCrowds(const std::vector<RigidLod::Use>& use, const std::vector<float>& area);
    void findStrip(Part& part, const std::vector<float>& area, float when) const;
    void findLayers();
    void watchZones(float limit);
    std::size_t areaChange(std::uint32_t a, std::uint32_t b, std::array<Change, 4>& out) const;
    bool losesArea(const Change& x) const;
    void thinSamples(float limit);
    void dropPart(const Part& part);
    void dropLooseParts(float limit);
    std::size_t thinCrowds(float limit);
    void growCrowds();
    // El error que admite lo que lleva el punto: lo de las piezas que crecen, menos.
    float limitAt(std::uint32_t p, float limit) const { return scale_.empty() ? limit : limit / scale_[p]; }
    bool pass(float limit);
    void snapshot(std::vector<RigidLod::Level>& levels);

    const std::vector<SkinnedVertex>& vertices_;
    const std::vector<std::uint32_t>& colors_;
    const std::vector<Vec2>& light_uvs_;
    std::size_t vertex_count_ = 0;
    const std::atomic<bool>* cancel_ = nullptr;
    bool has_colors_ = false;
    bool has_light_ = false;

    float size_ = 0.0f;
    Vec3 center_;  // (los puntos van respecto a el)
    // Puntos: las posiciones sin repetir.
    std::vector<Vec3> point_;
    std::vector<std::uint32_t> place_;   // un vertice del modelo en ese punto
    std::vector<std::uint32_t> first_corner_, last_corner_;
    std::vector<float> line_error_;      // lo que ya se aparto su linea
    std::vector<float> need_;            // con menos error que esto no se puede quitar
    std::vector<float> scale_;           // lo que crece su pieza (vacio: no hay montones)
    std::vector<Choice> choice_;
    std::vector<std::uint32_t> touched_; // la vuelta en que cambio su estrella
    std::uint32_t round_ = 0;
    std::vector<std::uint32_t> live_;    // los que quedan

    // Triangulos y sus esquinas (3 por triangulo).
    std::vector<std::uint32_t> corner_point_, corner_wedge_, next_corner_;
    std::vector<std::uint32_t> material_;
    std::vector<std::uint8_t> alive_, hidden_;
    std::vector<std::uint32_t> first_sample_;
    std::vector<Sample> samples_;
    std::vector<float> uv_scale_, light_scale_, uv_limit_, material_limit_;
    std::vector<Vec3> faces_;              // la normal de cada triangulo, hacia donde miran sus vertices
    std::vector<std::uint32_t> zone_, patch_;  // su zona (zones_) y su trozo de textura
    std::vector<Zone> zones_;
    bool watching_ = false;  // alguna zona fina que todavia se ve

    // Las piezas sueltas de la malla.
    std::vector<Part> parts_;
    std::vector<std::uint32_t> part_triangles_;
    std::vector<std::uint32_t> part_of_;  // de cada triangulo
    std::size_t dropped_ = 0;
    std::size_t crowds_ = 0;  // desde esta, las de los montones

    // Lo que va a poner cada paso de la vuelta en su esquina (un vertice, o
    // kNone = uno nuevo con esos atributos).
    std::vector<std::uint32_t> planned_wedges_;
    mutable std::vector<Attributes> planned_;

    std::vector<RigidLod::Added> added_;
    std::atomic<std::uint32_t> added_count_{0};
    std::size_t triangles_ = 0;  // los que se dibujan
    std::size_t moved_ = 0;      // pasos dados
    float reached_ = 0.0f;       // el error del peor paso dado
};

// Los vertices de un mismo sitio son un solo punto (las costuras tienen varios).
void Simplifier::weld(const std::vector<std::uint32_t>& corners) {
    Vec3 low{kFar, kFar, kFar}, high{-kFar, -kFar, -kFar};
    for (const std::uint32_t v : corners) {
        const Vec3& p = vertices_[v].position;
        low = Vec3{std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
        high = Vec3{std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
    }
    const Vec3 center = (low + high) * 0.5f;
    center_ = center;
    size_ = core::length(high - low);
    const float cell = size_ > 0.0f ? 524288.0f / size_ : 0.0f;  // (dos millonesimas del tamano)
    std::size_t slots = 64;
    while (slots < corners.size()) slots *= 2;
    std::vector<std::uint32_t> table(slots, kNone);
    std::vector<std::array<std::int32_t, 3>> cells;
    std::vector<std::uint32_t> point_of(vertex_count_, kNone);
    corner_point_.resize(corners.size());
    for (std::size_t i = 0; i < corners.size(); ++i) {
        const std::uint32_t v = corners[i];
        if (point_of[v] == kNone) {
            const Vec3 p = vertices_[v].position - center;
            const std::array<std::int32_t, 3> at = {static_cast<std::int32_t>(std::lround(p.x * cell)),
                                                    static_cast<std::int32_t>(std::lround(p.y * cell)),
                                                    static_cast<std::int32_t>(std::lround(p.z * cell))};
            std::uint64_t hash = (static_cast<std::uint64_t>(static_cast<std::uint32_t>(at[0])) * 0x9E3779B97F4A7C15ull) ^
                                 (static_cast<std::uint64_t>(static_cast<std::uint32_t>(at[1])) * 0xC2B2AE3D27D4EB4Full) ^
                                 (static_cast<std::uint64_t>(static_cast<std::uint32_t>(at[2])) * 0x165667B19E3779F9ull);
            hash ^= hash >> 29;
            hash *= 0xBF58476D1CE4E5B9ull;
            std::size_t slot = static_cast<std::size_t>(hash >> 32) & (slots - 1);
            while (table[slot] != kNone && cells[table[slot]] != at) slot = (slot + 1) & (slots - 1);
            if (table[slot] == kNone) {
                table[slot] = static_cast<std::uint32_t>(point_.size());
                cells.push_back(at);
                point_.push_back(p);
                place_.push_back(v);
            }
            point_of[v] = table[slot];
        }
        corner_point_[i] = point_of[v];
    }
}

// Muchas mallas (terrenos y casas de bloques, paredes hechas a tiras) tienen caras
// que se tocan sin compartir vertices: la esquina de una cae en medio del lado de
// la otra. Cada tira iria por su cuenta y al simplificar se abririan rendijas entre
// ellas: se parten los lados por esas esquinas y queda una sola superficie.
void Simplifier::mendSeams() {
    const std::size_t count = material_.size();
    std::vector<EdgeUse> edges(count * 3);
    std::uint64_t highest = 0;
    for (std::size_t c = 0; c < count * 3; ++c) {
        const std::uint64_t a = corner_point_[c], b = corner_point_[c / 3 * 3 + (c + 1) % 3];
        edges[c] = EdgeUse{(std::min(a, b) << 32) | std::max(a, b), static_cast<std::uint32_t>(c)};
        highest |= edges[c].key;
    }
    sortEdges(edges, highest);
    std::vector<std::uint32_t> open;  // las esquinas donde empieza un lado suelto
    for (std::size_t i = 0; i < edges.size();) {
        std::size_t last = i + 1;
        while (last < edges.size() && edges[last].key == edges[i].key) ++last;
        if (last == i + 1) open.push_back(edges[i].corner);
        i = last;
    }
    if (open.size() < 2) return;
    std::sort(open.begin(), open.end());

    // Las puntas de esos lados, por sitio.
    std::vector<std::uint32_t> points;
    double length = 0.0;
    for (const std::uint32_t c : open) {
        const std::uint32_t a = corner_point_[c], b = corner_point_[c / 3 * 3 + (c + 1) % 3];
        points.push_back(a);
        points.push_back(b);
        length += core::length(point_[a] - point_[b]);
    }
    std::sort(points.begin(), points.end());
    points.erase(std::unique(points.begin(), points.end()), points.end());
    const float near = size_ * 1e-5f;
    const float cell = std::max(static_cast<float>(length / static_cast<double>(open.size())), std::max(size_ / 4096.0f, near * 8.0f));
    const auto key = [&](const Vec3& p, int dx, int dy, int dz) {
        const auto at = [&](float x, int d) {
            return static_cast<std::uint64_t>(static_cast<std::int64_t>(std::floor(x / cell)) + d + (1 << 20)) & 0x1FFFFFu;
        };
        return (at(p.x, dx) << 42) | (at(p.y, dy) << 21) | at(p.z, dz);
    };
    std::vector<std::pair<std::uint64_t, std::uint32_t>> grid;
    grid.reserve(points.size());
    for (const std::uint32_t p : points) grid.emplace_back(key(point_[p], 0, 0, 0), p);
    std::sort(grid.begin(), grid.end());

    // Los puntos que caen en medio de cada lado.
    struct Cut {
        float at = 0.0f;
        std::uint32_t point = 0;
    };
    std::vector<std::vector<Cut>> cuts(open.size());
    core::parallelFor(open.size(), 256, [&](std::size_t begin, std::size_t end) {
        thread_local std::vector<std::uint64_t> seen;
        for (std::size_t i = begin; i < end; ++i) {
            const std::uint32_t c = open[i];
            const std::uint32_t pa = corner_point_[c], pb = corner_point_[c / 3 * 3 + (c + 1) % 3];
            const Vec3 a = point_[pa], ab = point_[pb] - a;
            const float whole = core::length(ab);
            if (whole <= near * 4.0f) continue;
            const Vec3 way = ab * (1.0f / whole);
            seen.clear();
            const int steps = static_cast<int>(whole / cell) + 1;
            for (int s = 0; s <= steps; ++s) {
                const Vec3 at = a + ab * (static_cast<float>(s) / static_cast<float>(steps));
                for (int k = 0; k < 27; ++k) seen.push_back(key(at, k % 3 - 1, k / 3 % 3 - 1, k / 9 - 1));
            }
            std::sort(seen.begin(), seen.end());
            seen.erase(std::unique(seen.begin(), seen.end()), seen.end());
            for (const std::uint64_t k : seen) {
                for (auto it = std::lower_bound(grid.begin(), grid.end(), std::make_pair(k, 0u)); it != grid.end() && it->first == k; ++it) {
                    if (it->second == pa || it->second == pb) continue;
                    const Vec3 ap = point_[it->second] - a;
                    const float t = core::dot(ap, way);
                    if (t <= near * 2.0f || t >= whole - near * 2.0f || core::length(ap - way * t) > near) continue;
                    cuts[i].push_back(Cut{t / whole, it->second});
                }
            }
            std::sort(cuts[i].begin(), cuts[i].end(), [](const Cut& x, const Cut& y) { return x.at != y.at ? x.at < y.at : x.point < y.point; });
        }
    });

    // Cada triangulo con lados cortados, en varios: de un corte a la esquina de
    // enfrente, y otra vez con las dos mitades.
    struct Corner {
        std::uint32_t point = 0, wedge = 0;
    };
    struct Piece {
        Corner at[3];
        std::vector<std::pair<float, Corner>> side[3];  // los cortes del lado k -> k + 1, en orden
    };
    const auto between = [&](std::uint32_t wa, std::uint32_t wb, float t, std::uint32_t point) {
        const Attributes a = attributes(wa), b = attributes(wb);
        RigidLod::Added x;
        x.source = t < 0.5f ? wa : wb;
        x.position = vertices_[place_[point]].position;
        x.normal = core::normalize(a.normal * (1.0f - t) + b.normal * t);
        x.uv = Vec2{a.uv.x + (b.uv.x - a.uv.x) * t, a.uv.y + (b.uv.y - a.uv.y) * t};
        x.lightmap_uv = Vec2{a.light_uv.x + (b.light_uv.x - a.light_uv.x) * t, a.light_uv.y + (b.light_uv.y - a.light_uv.y) * t};
        x.color = t < 0.5f ? a.color : b.color;
        added_.push_back(x);
        return static_cast<std::uint32_t>(vertex_count_ + added_.size() - 1);
    };
    std::vector<Piece> stack;
    for (std::size_t i = 0; i < open.size();) {
        const std::uint32_t t = open[i] / 3;
        Piece whole;
        for (std::uint32_t k = 0; k < 3; ++k) whole.at[k] = Corner{corner_point_[t * 3 + k], corner_wedge_[t * 3 + k]};
        bool cut = false;
        for (; i < open.size() && open[i] / 3 == t; ++i) {
            const std::uint32_t k = open[i] % 3;
            std::uint32_t before = whole.at[k].point;
            for (const Cut& x : cuts[i]) {
                if (x.point == before) continue;  // (repetido)
                before = x.point;
                if (x.point == whole.at[(k + 2) % 3].point) continue;
                const std::uint32_t wedge = between(whole.at[k].wedge, whole.at[(k + 1) % 3].wedge, x.at, x.point);
                whole.side[k].emplace_back(x.at, Corner{x.point, wedge});
                cut = true;
            }
        }
        if (!cut) continue;
        stack.clear();
        stack.push_back(std::move(whole));
        bool first = true;
        while (!stack.empty()) {
            Piece p = std::move(stack.back());
            stack.pop_back();
            std::uint32_t k = 0;
            for (std::uint32_t j = 1; j < 3; ++j) k = p.side[j].size() > p.side[k].size() ? j : k;
            if (p.side[k].empty()) {
                // (en un triangulo muy fino el mismo punto puede caer en dos de sus
                // lados: el trozo de entre los dos no tapa nada, y con una esquina
                // repetida saldria dos veces entre los de ese punto)
                if (p.at[0].point == p.at[1].point || p.at[1].point == p.at[2].point || p.at[2].point == p.at[0].point) continue;
                const std::size_t to = first ? t : material_.size();
                if (!first) {
                    material_.push_back(material_[t]);
                    corner_point_.resize(corner_point_.size() + 3);
                    corner_wedge_.resize(corner_wedge_.size() + 3);
                }
                first = false;
                for (std::uint32_t j = 0; j < 3; ++j) {
                    corner_point_[to * 3 + j] = p.at[j].point;
                    corner_wedge_[to * 3 + j] = p.at[j].wedge;
                }
                continue;
            }
            const std::uint32_t k1 = (k + 1) % 3, k2 = (k + 2) % 3;
            const std::size_t middle = p.side[k].size() / 2;
            const Corner cut_at = p.side[k][middle].second;
            Piece one, two;  // (k, corte, enfrente) y (corte, k + 1, enfrente)
            one.at[0] = p.at[k], one.at[1] = cut_at, one.at[2] = p.at[k2];
            two.at[0] = cut_at, two.at[1] = p.at[k1], two.at[2] = p.at[k2];
            one.side[0].assign(p.side[k].begin(), p.side[k].begin() + static_cast<std::ptrdiff_t>(middle));
            two.side[0].assign(p.side[k].begin() + static_cast<std::ptrdiff_t>(middle) + 1, p.side[k].end());
            one.side[2] = std::move(p.side[k2]);
            two.side[1] = std::move(p.side[k1]);
            stack.push_back(std::move(one));
            stack.push_back(std::move(two));
        }
    }
    added_count_ = static_cast<std::uint32_t>(added_.size());
}

// De cada triangulo, cuanto puede costar perder su material y su trozo de
// textura: lo que se ve la zona que los comparte. Y las piezas sueltas.
void Simplifier::measureAreas(const std::vector<RigidLod::Use>& use) {
    const std::size_t count = material_.size();
    std::vector<EdgeUse> edges(count * 3);
    std::uint64_t highest = 0;
    core::parallelFor(count, 8192, [&](std::size_t begin, std::size_t end) {
        for (std::size_t t = begin; t < end; ++t) {
            for (std::uint32_t k = 0; k < 3; ++k) {
                const std::uint64_t a = corner_point_[t * 3 + k], b = corner_point_[t * 3 + (k + 1) % 3];
                edges[t * 3 + k] = EdgeUse{(std::min(a, b) << 32) | std::max(a, b), static_cast<std::uint32_t>(t * 3 + k)};
            }
        }
    });
    for (const EdgeUse& e : edges) highest |= e.key;
    sortEdges(edges, highest);

    Groups part(count), material(count), texture(count);
    std::vector<float> area(count), material_line(count, 0.0f), texture_line(count, 0.0f);
    std::vector<std::uint32_t> border;  // las aristas de un solo triangulo (su primera esquina)
    core::parallelFor(count, 8192, [&](std::size_t begin, std::size_t end) {
        for (std::size_t t = begin; t < end; ++t) {
            const Vec3& a = point_[corner_point_[t * 3]];
            area[t] = 0.5f * core::length(core::cross(point_[corner_point_[t * 3 + 1]] - a, point_[corner_point_[t * 3 + 2]] - a));
        }
    });
    // (la UV de los dos extremos de la arista, en el orden de la clave)
    const auto ends = [&](const EdgeUse& e, Vec2& a, Vec2& b) {
        const std::uint32_t t = e.corner / 3, k = e.corner % 3;
        const std::uint32_t c0 = e.corner, c1 = t * 3 + (k + 1) % 3;
        a = attributes(corner_wedge_[c0]).uv;
        b = attributes(corner_wedge_[c1]).uv;
        if (corner_point_[c0] > corner_point_[c1]) std::swap(a, b);
    };
    const auto same = [](const Vec2& a, const Vec2& b) { return std::abs(a.x - b.x) < 1e-5f && std::abs(a.y - b.y) < 1e-5f; };
    for (std::size_t i = 0; i < edges.size();) {
        std::size_t last = i + 1;
        while (last < edges.size() && edges[last].key == edges[i].key) ++last;
        const float length = core::length(point_[edges[i].key >> 32] - point_[edges[i].key & 0xFFFFFFFFu]);
        if (last - i == 1) border.push_back(edges[i].corner);
        for (std::size_t x = i; x < last; ++x) {
            const std::uint32_t tx = edges[x].corner / 3;
            if (x > i) part.join(tx, edges[i].corner / 3);
            bool material_ends = true, texture_ends = true;
            Vec2 ax, bx;
            ends(edges[x], ax, bx);
            for (std::size_t y = i; y < last; ++y) {
                const std::uint32_t ty = edges[y].corner / 3;
                if (y == x || material_[tx] != material_[ty]) continue;
                material_ends = false;
                material.join(tx, ty);
                Vec2 ay, by;
                ends(edges[y], ay, by);
                if (same(ax, ay) && same(bx, by)) {
                    texture_ends = false;
                    texture.join(tx, ty);
                }
            }
            if (material_ends) material_line[tx] += length;
            if (texture_ends) texture_line[tx] += length;
        }
        i = last;
    }
    const auto zones = [&](Groups& groups, const std::vector<float>& line, float weight, std::vector<float>& out,
                           std::vector<std::uint32_t>& index, std::vector<Zone>* keep) {
        struct Sum {
            double total = 0.0, around = 0.0, volume = 0.0;
            Vec3 low{kFar, kFar, kFar}, high{-kFar, -kFar, -kFar};
        };
        std::vector<Sum> sums;
        std::vector<std::uint32_t> slot(count, kNone);
        index.resize(count);
        for (std::uint32_t t = 0; t < count; ++t) {
            const std::uint32_t g = groups.find(t);
            if (slot[g] == kNone) {
                slot[g] = static_cast<std::uint32_t>(sums.size());
                sums.emplace_back();
            }
            index[t] = slot[g];
            Sum& s = sums[slot[g]];
            s.total += area[t];
            s.around += line[t];
            const Vec3 p[3] = {point_[corner_point_[t * 3]], point_[corner_point_[t * 3 + 1]], point_[corner_point_[t * 3 + 2]]};
            for (const Vec3& x : p) {
                s.low = Vec3{std::min(s.low.x, x.x), std::min(s.low.y, x.y), std::min(s.low.z, x.z)};
                s.high = Vec3{std::max(s.high.x, x.x), std::max(s.high.y, x.y), std::max(s.high.z, x.z)};
            }
            s.volume += static_cast<double>(core::dot(p[0], core::cross(p[1], p[2]))) / 6.0;
        }
        std::vector<float> until(sums.size());
        if (keep != nullptr) keep->resize(sums.size());
        for (std::size_t i = 0; i < sums.size(); ++i) {
            const Sum& s = sums[i];
            // Los lados del rectangulo con esa superficie y ese contorno (sin
            // contorno, cerrada: lo que se ve de una esfera).
            const double surface = s.around > 0.0 ? s.total : s.total * 0.25;
            const double half = s.around * 0.25, rest = half * half - surface;
            const double width = s.around > 0.0 && rest > 0.0 ? half - std::sqrt(rest) : std::sqrt(surface);
            until[i] = width > 0.0 ? seenUntil(static_cast<float>(width), static_cast<float>(surface / width)) : 0.0f;
            // Un calado (una reja, una celosia) se ve por lo que llena de su sitio,
            // no por el ancho de cada barrote.
            const Vec3 d = s.high - s.low;
            float side[3] = {d.x, d.y, d.z};
            std::sort(side, side + 3);
            const double full = side[1] > 0.0f ? surface / (static_cast<double>(side[1]) * side[2]) : 1.0;
            if (full >= kSeen && full < 1.0) until[i] = std::max(until[i], seenUntil(static_cast<float>(side[1] * full), side[2]));
            if (keep != nullptr) {
                // (cerrada: lo gorda que es, por su volumen)
                const double thick = s.around > 0.0 ? width : std::min(width, 4.0 * std::abs(s.volume) / std::max(s.total, 1e-30));
                (*keep)[i].width = static_cast<float>(thick);
                (*keep)[i].length = side[2];
                (*keep)[i].limit = until[i];
            }
        }
        out.resize(count);
        for (std::uint32_t t = 0; t < count; ++t) out[t] = weight * until[index[t]];
    };
    zones(material, material_line, 1.0f, material_limit_, zone_, &zones_);
    zones(texture, texture_line, kTextureArea, uv_limit_, patch_, nullptr);

    // Las piezas sueltas y cuando se dejan de ver.
    std::vector<std::uint32_t> index(count, kNone);
    std::vector<std::array<Vec3, 2>> box;
    for (std::uint32_t t = 0; t < count; ++t) {
        const std::uint32_t g = part.find(t);
        if (index[g] == kNone) {
            index[g] = static_cast<std::uint32_t>(parts_.size());
            parts_.push_back(Part{});
            box.push_back({Vec3{kFar, kFar, kFar}, Vec3{-kFar, -kFar, -kFar}});
        }
        ++parts_[index[g]].count;
        for (std::uint32_t k = 0; k < 3; ++k) {
            const Vec3& p = point_[corner_point_[t * 3 + k]];
            Vec3& low = box[index[g]][0];
            Vec3& high = box[index[g]][1];
            low = Vec3{std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
            high = Vec3{std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
        }
    }
    std::uint32_t first = 0;
    for (std::size_t i = 0; i < parts_.size(); ++i) {
        parts_[i].first = first;
        first += parts_[i].count;
        parts_[i].count = 0;
        const Vec3 d = box[i][1] - box[i][0];
        float side[3] = {d.x, d.y, d.z};
        std::sort(side, side + 3);
        parts_[i].drop_at = seenUntil(side[1], side[2]);
    }
    part_triangles_.resize(count);
    for (std::uint32_t t = 0; t < count; ++t) {
        Part& p = parts_[index[part.find(t)]];
        part_triangles_[p.first + p.count++] = t;
    }
    std::vector<Vec3> rim(parts_.size());
    for (const std::uint32_t c : border) {
        const std::uint32_t i = index[part.find(c / 3)];
        const Vec3 a = point_[corner_point_[c]], b = point_[corner_point_[c / 3 * 3 + (c % 3 + 1) % 3]];
        const float length = core::length(b - a);
        parts_[i].open += length;
        rim[i] = rim[i] + (a + b) * (0.5f * length);
    }
    for (std::size_t i = 0; i < parts_.size(); ++i) {
        parts_[i].center = parts_[i].open > 0.0f ? rim[i] * (1.0f / parts_[i].open) : (box[i][0] + box[i][1]) * 0.5f;
        parts_[i].low = box[i][0];
        parts_[i].high = box[i][1];
        parts_[i].size = box[i][1] - box[i][0];
    }
    findCrowds(use, area);
    // (las de un monton no desaparecen: se van unas y las que quedan crecen)
    for (const Part& p : parts_) {
        if (p.crowd == 0) continue;
        for (std::uint32_t k = 0; k < p.count; ++k) {
            const std::uint32_t t = part_triangles_[p.first + k];
            zones_[zone_[t]].limit = kFar;
            material_limit_[t] = kFar;
        }
    }
    std::stable_sort(parts_.begin(), parts_.end(), [](const Part& a, const Part& b) { return a.drop_at < b.drop_at; });
    crowds_ = parts_.size();
    while (crowds_ > 0 && parts_[crowds_ - 1].crowd != 0) --crowds_;
    part_of_.resize(count);
    for (std::uint32_t i = 0; i < parts_.size(); ++i) {
        for (std::uint32_t k = 0; k < parts_[i].count; ++k) part_of_[part_triangles_[parts_[i].first + k]] = i;
    }

    // Cuanto mide una unidad de textura en cada triangulo.
    uv_scale_.assign(count, 0.0f);
    light_scale_.assign(has_light_ ? count : 0, 0.0f);
    core::parallelFor(count, 8192, [&](std::size_t begin, std::size_t end) {
        for (std::size_t t = begin; t < end; ++t) {
            const Vec3 p[3] = {point_[corner_point_[t * 3]], point_[corner_point_[t * 3 + 1]], point_[corner_point_[t * 3 + 2]]};
            const auto scale = [&](const Vec2& a, const Vec2& b, const Vec2& c) {
                const float uv_area = 0.5f * std::abs((b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x));
                const float uv_edge = std::max(apart(b, a), std::max(apart(c, a), apart(c, b)));
                if (uv_edge < 1e-5f) return 0.0f;  // todo el triangulo, un punto de la textura
                if (uv_area > 1e-4f * uv_edge * uv_edge && area[t] > 0.0f) return std::sqrt(area[t] / uv_area);
                return std::max(core::length(p[1] - p[0]), std::max(core::length(p[2] - p[0]), core::length(p[2] - p[1]))) / uv_edge;
            };
            const std::uint32_t* w = &corner_wedge_[t * 3];
            const Attributes x = attributes(w[0]), y = attributes(w[1]), z = attributes(w[2]);
            uv_scale_[t] = scale(x.uv, y.uv, z.uv);
            if (has_light_ && x.light_uv.x >= 0.0f) light_scale_[t] = scale(x.light_uv, y.light_uv, z.light_uv);
        }
    });
}

// Una pieza larga y recta: su eje y su ancho. Torcida (un cable que cuelga) no se
// puede ensanchar: ni es larga ni del monton.
void Simplifier::findStrip(Part& part, const std::vector<float>& area, float when) const {
    const auto corner = [&](std::uint32_t i) -> const Vec3& { return point_[corner_point_[part_triangles_[part.first + i / 3] * 3 + i % 3]]; };
    const auto farthest = [&](const Vec3& from) {
        Vec3 best = from;
        float most = -1.0f;
        for (std::uint32_t i = 0; i < part.count * 3; ++i) {
            const Vec3 off = corner(i) - from;
            if (core::dot(off, off) > most) most = core::dot(off, off), best = corner(i);
        }
        return best;
    };
    const Vec3 one = farthest(part.center);
    Vec3 axis = farthest(one) - one;
    const float span = core::length(axis);
    if (!(span > 0.0f) || !(part.area > 0.0f)) return;
    if (span < kCrowdLong * part.area / span * 0.3f) return;
    axis = axis * (1.0f / span);
    // (por donde mas se reparte su superficie, desde su centro)
    Vec3 middle;
    for (std::uint32_t k = 0; k < part.count; ++k) {
        middle = middle + (corner(k * 3) + corner(k * 3 + 1) + corner(k * 3 + 2)) * (area[part_triangles_[part.first + k]] / 3.0f);
    }
    middle = middle * (1.0f / part.area);
    for (int turn = 0; turn < 6; ++turn) {
        Vec3 next;
        for (std::uint32_t k = 0; k < part.count; ++k) {
            const Vec3 a = corner(k * 3) - middle, b = corner(k * 3 + 1) - middle, c = corner(k * 3 + 2) - middle, all = a + b + c;
            next = next + (a * core::dot(a, axis) + b * core::dot(b, axis) + c * core::dot(c, axis) + all * core::dot(all, axis)) *
                              area[part_triangles_[part.first + k]];
        }
        const float size = core::length(next);
        if (!(size > 0.0f)) return;
        axis = next * (1.0f / size);
    }
    float low = kFar, high = -kFar, away = 0.0f;
    for (std::uint32_t i = 0; i < part.count * 3; ++i) {
        const Vec3 off = corner(i) - middle;
        const float along = core::dot(off, axis);
        low = std::min(low, along);
        high = std::max(high, along);
        away = std::max(away, core::length(off - axis * along));
    }
    // Lo ancha que se ve, por termino medio: una cinta, dos tercios de su ancho; un
    // barrote, un tercio de su contorno.
    const float length = high - low, wide = (part.open > length ? 2.0f : 1.0f) / core::kPi * part.area / std::max(length, 1e-20f);
    if (length < kCrowdLong * wide) return;
    if (away > kCrowdBent * wide) {
        part.crowd = 0;
        part.drop_at = seenUntil(wide, length);
        return;
    }
    part.strip = true;
    part.axis = axis;
    if (part.open <= 0.0f) part.center = middle;
    const float apart = core::dot(part.center - middle, axis);
    part.from = low - apart;
    part.to = high - apart;
    part.side = wide;
    part.length = length;
    part.when = when;
}

// Los montones de piezas del mismo material (hojas, tejas, briznas).
void Simplifier::findCrowds(const std::vector<RigidLod::Use>& use, const std::vector<float>& area) {
    if (parts_.size() < kCrowdParts) return;
    std::vector<std::vector<std::uint32_t>> by_material(use.size());
    std::vector<double> total(use.size(), 0.0);
    double whole = 0.0;
    for (std::uint32_t i = 0; i < parts_.size(); ++i) {
        Part& p = parts_[i];
        double sum = 0.0;
        for (std::uint32_t k = 0; k < p.count; ++k) {
            const std::uint32_t t = part_triangles_[p.first + k];
            const Vec3& a = point_[corner_point_[t * 3]];
            const Vec3 span = core::cross(point_[corner_point_[t * 3 + 1]] - a, point_[corner_point_[t * 3 + 2]] - a);
            p.face = p.face + Vec3{std::abs(span.x), std::abs(span.y), std::abs(span.z)} * 0.5f;
            sum += area[t];
        }
        // (lo que se ve de una lamina de cualquier lado: la mitad de su superficie)
        p.side = static_cast<float>(std::sqrt(0.5 * sum));
        p.area = p.carry = static_cast<float>(sum);
        const std::uint32_t m = material_[part_triangles_[p.first]];
        by_material[m].push_back(i);
        total[m] += sum;
        whole += sum;
    }
    for (std::size_t m = 0; m < by_material.size(); ++m) {
        std::vector<std::uint32_t>& list = by_material[m];
        // (hojas: las cartas de un follaje, no una copa entera de bloques)
        std::size_t cards = 0;
        for (const std::uint32_t i : list) cards += parts_[i].count <= kCrowdCard ? 1 : 0;
        const bool leaf = use[m] == RigidLod::Use::Cutout && cards * 2 > list.size();
        if (list.size() < kCrowdParts || (!leaf && total[m] < kCrowdArea * whole)) {
            // (una reja, un cartel recortado: no se quita de golpe)
            if (leaf) {
                for (const std::uint32_t i : list) parts_[i].drop_at = std::max(parts_[i].drop_at, 2.0f * parts_[i].side);
            }
            continue;
        }
        // Las mucho mayores que las demas (el tronco, si es del mismo material) no
        // son del monton.
        std::vector<float> sides;
        for (const std::uint32_t i : list) sides.push_back(parts_[i].side);
        std::nth_element(sides.begin(), sides.begin() + static_cast<std::ptrdiff_t>(sides.size() / 2), sides.end());
        const float usual = sides[sides.size() / 2];
        std::erase_if(list, [&](std::uint32_t i) { return parts_[i].side > 4.0f * usual; });
        if (list.size() < kCrowdParts) continue;
        // En que orden se van: repartido por el sitio (las seguidas en la curva de
        // Morton estan juntas; las que quedan son una de cada 2, 4, 8...).
        const auto spread = [](std::uint32_t x) {
            x &= 1023u;
            x = (x | (x << 16)) & 0x030000FFu;
            x = (x | (x << 8)) & 0x0300F00Fu;
            x = (x | (x << 4)) & 0x030C30C3u;
            return (x | (x << 2)) & 0x09249249u;
        };
        const auto cell = [&](float x) { return static_cast<std::uint32_t>(std::clamp((x / size_ + 0.5f) * 1023.0f, 0.0f, 1023.0f)); };
        std::vector<std::pair<std::uint32_t, std::uint32_t>> places;
        for (const std::uint32_t i : list) {
            const Vec3& c = parts_[i].center;
            places.emplace_back(spread(cell(c.x)) | (spread(cell(c.y)) << 1) | (spread(cell(c.z)) << 2), i);
        }
        std::sort(places.begin(), places.end());
        for (std::uint32_t k = 0; k < places.size(); ++k) {
            std::uint32_t reversed = 0;
            for (std::uint32_t bit = 0; bit < 32; ++bit) reversed |= ((k >> bit) & 1u) << (31 - bit);
            Part& p = parts_[places[k].second];
            p.crowd = static_cast<std::uint32_t>(places.size());
            p.group = static_cast<std::uint32_t>(m);
            p.order = static_cast<float>(reversed) / 4294967296.0f;
            p.when = leaf ? kCrowdLeaf : kCrowdSolid;
            p.until = p.drop_at;
            p.drop_at = kFar;
            findStrip(p, area, leaf ? kCrowdBlade : kCrowdStrip);
            p.leaf = leaf;
            p.sum = p.center * p.area;
        }
        // La mas cercana: por la curva estan casi seguidas.
        for (std::size_t k = 0; k < places.size(); ++k) {
            Part& p = parts_[places[k].second];
            float near = kFar;
            for (std::size_t j = k > 12 ? k - 12 : 0; j < std::min(k + 13, places.size()); ++j) {
                if (j != k) near = std::min(near, p.apart(parts_[places[j].second]));
            }
            p.near = near;
        }
    }
}

void Simplifier::addSample(std::uint32_t t, float b, float c, float area) {
    const std::uint32_t* p = &corner_point_[t * 3];
    const std::uint32_t* w = &corner_wedge_[t * 3];
    const float a = 1.0f - b - c;
    Sample s;
    s.position = point_[p[0]] * a + point_[p[1]] * b + point_[p[2]] * c;
    const Attributes x = attributes(w[0]), y = attributes(w[1]), z = attributes(w[2]);
    s.normal = core::normalize(x.normal * a + y.normal * b + z.normal * c);
    s.uv = mix(x.uv, y.uv, z.uv, b, c);
    s.light_uv = mix(x.light_uv, y.light_uv, z.light_uv, b, c);
    s.color = b > c && b > a ? y.color : c > a ? z.color : x.color;
    s.area = area;
    s.uv_scale = uv_scale_[t];
    s.light_scale = has_light_ ? light_scale_[t] : 0.0f;
    s.uv_limit = uv_limit_[t];
    s.material_limit = material_limit_[t];
    s.material = material_[t];
    s.face = t;
    s.next = first_sample_[t];
    first_sample_[t] = static_cast<std::uint32_t>(samples_.size());
    samples_.push_back(s);
}

// Con que se compara lo que queda: los vertices de la malla y, en los triangulos
// grandes, tambien su centro y el de sus lados (una pared son dos triangulos: con
// sus esquinas en su sitio podria cambiar todo lo de dentro).
void Simplifier::addSamples() {
    const std::size_t count = material_.size();
    first_sample_.assign(count, kNone);
    samples_.reserve(vertex_count_ + added_.size() + count / 4);
    const bool fine = count > 300000;
    const float with_center = size_ * (fine ? 1.0f / 64.0f : 1.0f / 200.0f);
    const float with_sides = size_ * (fine ? 1.0f / 16.0f : 1.0f / 64.0f);
    std::vector<std::uint32_t> sample_of(vertex_count_ + added_.size(), kNone);
    for (std::uint32_t t = 0; t < count; ++t) {
        const Vec3 p[3] = {point_[corner_point_[t * 3]], point_[corner_point_[t * 3 + 1]], point_[corner_point_[t * 3 + 2]]};
        const float area = 0.5f * core::length(core::cross(p[1] - p[0], p[2] - p[0]));
        const float longest = std::max(core::length(p[1] - p[0]), std::max(core::length(p[2] - p[1]), core::length(p[0] - p[2])));
        float rest = area;
        if (longest > with_center) {
            addSample(t, 1.0f / 3.0f, 1.0f / 3.0f, area * 0.5f);
            rest *= 0.5f;
        }
        if (longest > with_sides) {
            addSample(t, 0.5f, 0.0f, rest / 6.0f);
            addSample(t, 0.0f, 0.5f, rest / 6.0f);
            addSample(t, 0.5f, 0.5f, rest / 6.0f);
            rest *= 0.5f;
        }
        for (std::uint32_t k = 0; k < 3; ++k) {
            const std::uint32_t w = corner_wedge_[t * 3 + k];
            if (sample_of[w] != kNone && samples_[sample_of[w]].material == material_[t]) {
                samples_[sample_of[w]].area += rest / 3.0f;
                continue;
            }
            sample_of[w] = static_cast<std::uint32_t>(samples_.size());
            addSample(t, k == 1 ? 1.0f : 0.0f, k == 2 ? 1.0f : 0.0f, rest / 3.0f);
        }
    }
}

// Lo que cada punto de la malla tiene justo delante y justo detras: el cesped de
// debajo de una cancha, la pared de un cartel. Cada capa se simplifica por su lado
// y sin esto una acabaria asomando por encima de la otra.
void Simplifier::findLayers() {
    const std::size_t count = material_.size();
    const RayTree tree(point_, corner_point_);
    // Los materiales con la textura en mosaico: un trozo es igual que otro.
    std::vector<std::array<Vec2, 2>> range;
    for (std::size_t c = 0; c < count * 3; ++c) {
        const std::uint32_t m = material_[c / 3];
        if (range.size() <= m) range.resize(m + 1, {Vec2{kFar, kFar}, Vec2{-kFar, -kFar}});
        const Vec2 uv = attributes(corner_wedge_[c]).uv;
        range[m][0] = Vec2{std::min(range[m][0].x, uv.x), std::min(range[m][0].y, uv.y)};
        range[m][1] = Vec2{std::max(range[m][1].x, uv.x), std::max(range[m][1].y, uv.y)};
    }
    const auto tiled = [&](std::uint32_t m) { return std::max(range[m][1].x - range[m][0].x, range[m][1].y - range[m][0].y) > 1.5f; };
    const auto uvAt = [&](std::uint32_t t, float v, float w) {
        const std::uint32_t* k = &corner_wedge_[t * 3];
        return mix(attributes(k[0]).uv, attributes(k[1]).uv, attributes(k[2]).uv, v, w);
    };
    // (lo que cuesta que la otra tape a esta, si no se ven igual)
    const auto hides = [&](std::uint32_t t, const Vec2& uv, std::uint32_t other, const Vec2& other_uv) {
        if (material_[t] != material_[other]) return material_limit_[t];
        return patch_[t] == patch_[other] || tiled(material_[t]) || apart(uv, other_uv) < 1e-3f ? 0.0f : uv_limit_[t];
    };
    struct Below {
        std::uint32_t triangle = kNone;
        float v = 0.0f, w = 0.0f;
        float gap = 0.0f, limit = 0.0f;
    };
    std::vector<Below> below(samples_.size());
    const float least = size_ * 1e-5f, reach = size_ * kLayerReach, sheet = size_ * kLayerBack;
    const float small = size_ / 64.0f;
    // Las muestras de un triangulo pequeno, con un solo rayo desde su centro; las de
    // uno grande, cada una con el suyo.
    const auto each = [&](const auto& ask, const auto& found) {
        core::parallelFor(count, 256, [&](std::size_t begin, std::size_t end) {
            for (std::size_t i = begin; i < end && !cancelled(); ++i) {
                const auto t = static_cast<std::uint32_t>(i);
                if (first_sample_[t] == kNone || core::dot(faces_[t], faces_[t]) < 0.5f || !ask.wants(t)) continue;
                const Vec3 a = point_[corner_point_[t * 3]], b = point_[corner_point_[t * 3 + 1]], c = point_[corner_point_[t * 3 + 2]];
                const Vec3 middle = (a + b + c) * (1.0f / 3.0f);
                const float longest = std::max(core::length(b - a), std::max(core::length(c - b), core::length(a - c)));
                if (longest <= small) {
                    const RayTree::Hit hit = ask(t, middle, uvAt(t, 1.0f / 3.0f, 1.0f / 3.0f));
                    if (hit.triangle == kNone) continue;
                    for (std::uint32_t k = first_sample_[t]; k != kNone; k = samples_[k].next) found(t, k, hit, k == first_sample_[t]);
                    continue;
                }
                for (std::uint32_t k = first_sample_[t]; k != kNone; k = samples_[k].next) {
                    const Sample& x = samples_[k];
                    const RayTree::Hit hit = ask(t, x.position + (middle - x.position) * 0.01f, x.uv);  // (no por el filo)
                    if (hit.triangle != kNone) found(t, k, hit, true);
                }
            }
        });
    };
    // Detras: lo primero que no se vea igual.
    struct Behind {
        const Simplifier& s;
        const RayTree& tree;
        const decltype(hides)& hide;
        const decltype(uvAt)& uv_at;
        float least, reach, sheet;
        bool wants(std::uint32_t) const { return true; }
        RayTree::Hit operator()(std::uint32_t t, const Vec3& from, const Vec2& uv) const {
            const Vec3 normal = s.faces_[t];
            // (mas lejos que esto ya daria igual)
            const float far = std::min(reach, std::max(s.material_limit_[t], s.uv_limit_[t]) / kLayerShare);
            return tree.first(from, normal * -1.0f, least, far, [&](std::uint32_t u, float distance, float v, float w) {
                const float facing = core::dot(s.faces_[u], normal);
                if (facing < 0.3f && (facing > -0.3f || distance < sheet)) return false;
                return hide(t, uv, u, uv_at(u, v, w)) > kLayerShare * distance;
            });
        }
    };
    each(Behind{*this, tree, hides, uvAt, least, reach, sheet}, [&](std::uint32_t t, std::uint32_t k, const RayTree::Hit& hit, bool first) {
        Sample& x = samples_[k];
        x.back = kLayerShare * hit.distance;
        x.back_limit = hides(t, x.uv, hit.triangle, uvAt(hit.triangle, hit.v, hit.w));
        if (first && core::dot(faces_[hit.triangle], faces_[t]) > 0.0f) below[k] = Below{hit.triangle, hit.v, hit.w, x.back, x.back_limit};
    });
    // Delante, solo en las zonas que tienen algo encima.
    std::vector<std::uint8_t> covered(zones_.size(), 0);
    bool any = false;
    for (const Below& x : below) {
        if (x.triangle != kNone) covered[zone_[x.triangle]] = 1, any = true;
    }
    if (!any) return;
    struct Ahead {
        const Simplifier& s;
        const RayTree& tree;
        const decltype(hides)& hide;
        const decltype(uvAt)& uv_at;
        const std::vector<std::uint8_t>& covered;
        float least, reach;
        bool wants(std::uint32_t t) const { return covered[s.zone_[t]] != 0; }
        RayTree::Hit operator()(std::uint32_t t, const Vec3& from, const Vec2& uv) const {
            return tree.first(from, s.faces_[t], least, reach, [&](std::uint32_t u, float distance, float v, float w) {
                return core::dot(s.faces_[u], s.faces_[t]) > 0.3f && hide(u, uv_at(u, v, w), t, uv) > kLayerShare * distance;
            });
        }
    };
    each(Ahead{*this, tree, hides, uvAt, covered, least, reach}, [&](std::uint32_t t, std::uint32_t k, const RayTree::Hit& hit, bool) {
        Sample& x = samples_[k];
        x.front = kLayerShare * hit.distance;
        x.front_limit = hides(hit.triangle, uvAt(hit.triangle, hit.v, hit.w), t, x.uv);
    });
    // (la de debajo puede ser un solo triangulo enorme: que se mida justo ahi)
    for (std::size_t i = 0; i < below.size(); ++i) {
        const Below& x = below[i];
        if (x.triangle == kNone) continue;
        addSample(x.triangle, x.v, x.w, 0.0f);
        samples_.back().front = x.gap;
        samples_.back().front_limit = x.limit;
    }
}

// Las zonas que con este error ya son finas, y lo que se ve de ellas al empezar a serlo.
void Simplifier::watchZones(float limit) {
    std::vector<std::uint8_t> fresh;
    watching_ = false;
    for (std::size_t i = 0; i < zones_.size(); ++i) {
        Zone& z = zones_[i];
        const float own = limit / z.scale;
        if (!z.entered && z.width < kThin * own) {
            z.entered = true;
            if (fresh.empty()) fresh.assign(zones_.size(), 0);
            fresh[i] = 1;
        }
        z.watched = z.entered && z.limit > own;
        z.unseen = z.limit < kFar ? kSeen * own * z.length : 0.0f;  // (las de un monton, ni asi)
        watching_ = watching_ || z.watched;
    }
    if (fresh.empty()) return;
    for (std::size_t t = 0; t < material_.size(); ++t) {
        if (alive_[t] == 0 || fresh[zone_[t]] == 0) continue;
        const Vec3& a = point_[corner_point_[t * 3]];
        const Vec3 span = core::cross(point_[corner_point_[t * 3 + 1]] - a, point_[corner_point_[t * 3 + 2]] - a);
        Zone& z = zones_[zone_[t]];
        z.first[0] += 0.5f * std::abs(span.x);
        z.first[1] += 0.5f * std::abs(span.y);
        z.first[2] += 0.5f * std::abs(span.z);
    }
    for (std::size_t i = 0; i < zones_.size(); ++i) {
        if (fresh[i] == 0) continue;
        zones_[i].now = zones_[i].first;
    }
}

// Lo que cambia la superficie de las zonas finas al llevar el punto a hasta b.
std::size_t Simplifier::areaChange(std::uint32_t a, std::uint32_t b, std::array<Change, 4>& out) const {
    std::size_t count = 0;
    const Vec3 pa = point_[a], pb = point_[b];
    for (std::uint32_t c = first_corner_[a]; c != kNone; c = next_corner_[c]) {
        const std::uint32_t t = c / 3, k = c % 3;
        if (alive_[t] == 0 || !zones_[zone_[t]].watched) continue;
        std::size_t i = 0;
        while (i < count && out[i].zone != zone_[t]) ++i;
        if (i == count) {
            if (count == out.size()) continue;
            out[count++] = Change{zone_[t], {}};
        }
        const std::uint32_t one = corner_point_[t * 3 + (k + 1) % 3], two = corner_point_[t * 3 + (k + 2) % 3];
        const Vec3 pc = point_[one], pd = point_[two];
        const Vec3 before = core::cross(pc - pa, pd - pa);
        const Vec3 after = one == b || two == b ? Vec3{} : core::cross(pc - pb, pd - pb);
        out[i].by[0] += 0.5f * (std::abs(after.x) - std::abs(before.x));
        out[i].by[1] += 0.5f * (std::abs(after.y) - std::abs(before.y));
        out[i].by[2] += 0.5f * (std::abs(after.z) - std::abs(before.z));
    }
    return count;
}

bool Simplifier::losesArea(const Change& x) const {
    const Zone& z = zones_[x.zone];
    for (std::size_t k = 0; k < 3; ++k) {
        const float before = std::abs(z.now[k] - z.first[k]), after = std::abs(z.now[k] + x.by[k] - z.first[k]);
        if (after > std::max(kKeepArea * z.first[k], z.unseen) && after > before) return true;
    }
    return false;
}

bool Simplifier::load(const ModelData& model, const std::vector<RigidLod::Use>& use) {
    const std::vector<std::uint32_t>& indices = model.indices.get();
    std::vector<std::uint32_t> corners;
    std::vector<std::uint32_t> material;
    for (const SubMesh& submesh : model.submeshes) {
        if (submesh.material >= use.size() || use[submesh.material] == RigidLod::Use::Skip) continue;
        for (std::uint32_t i = 0; i + 2 < submesh.index_count; i += 3) {
            const std::uint32_t* t = &indices[submesh.first_index + i];
            if (t[0] >= vertex_count_ || t[1] >= vertex_count_ || t[2] >= vertex_count_) return false;
            corners.insert(corners.end(), t, t + 3);
            material.push_back(submesh.material);
        }
    }
    if (material.empty()) return false;
    weld(corners);
    if (!(size_ > 0.0f) || !std::isfinite(size_)) return false;
    // (los que no tienen area, fuera)
    std::size_t kept = 0;
    for (std::size_t t = 0; t < material.size(); ++t) {
        const std::uint32_t a = corner_point_[t * 3], b = corner_point_[t * 3 + 1], c = corner_point_[t * 3 + 2];
        if (a == b || b == c || a == c) continue;
        for (std::size_t k = 0; k < 3; ++k) {
            corner_point_[kept * 3 + k] = corner_point_[t * 3 + k];
            corners[kept * 3 + k] = corners[t * 3 + k];
        }
        material[kept++] = material[t];
    }
    if (kept == 0) return false;
    corner_point_.resize(kept * 3);
    corners.resize(kept * 3);
    material.resize(kept);
    corner_wedge_ = std::move(corners);
    material_ = std::move(material);
    mendSeams();
    if (cancelled()) return false;
    kept = material_.size();

    faces_.resize(kept);
    core::parallelFor(kept, 8192, [&](std::size_t begin, std::size_t end) {
        for (std::size_t t = begin; t < end; ++t) {
            const Vec3& a = point_[corner_point_[t * 3]];
            const Vec3 span = core::cross(point_[corner_point_[t * 3 + 1]] - a, point_[corner_point_[t * 3 + 2]] - a);
            const float length = core::length(span);
            const Vec3 shading =
                attributes(corner_wedge_[t * 3]).normal + attributes(corner_wedge_[t * 3 + 1]).normal + attributes(corner_wedge_[t * 3 + 2]).normal;
            faces_[t] = length > 0.0f ? span * ((core::dot(span, shading) < 0.0f ? -1.0f : 1.0f) / length) : Vec3{};
        }
    });
    measureAreas(use);
    if (cancelled()) return false;
    addSamples();
    findLayers();
    if (cancelled()) return false;

    alive_.assign(kept, 1);
    hidden_.assign(kept, 0);
    triangles_ = kept;
    const std::size_t points = point_.size();
    first_corner_.assign(points, kNone);
    last_corner_.assign(points, kNone);
    next_corner_.assign(kept * 3, kNone);
    for (std::uint32_t c = 0; c < kept * 3; ++c) {
        const std::uint32_t p = corner_point_[c];
        if (first_corner_[p] == kNone) {
            first_corner_[p] = c;
        } else {
            next_corner_[last_corner_[p]] = c;
        }
        last_corner_[p] = c;
    }
    line_error_.assign(points, 0.0f);
    need_.assign(points, 0.0f);
    choice_.resize(points);
    touched_.assign(points, 0);
    live_.resize(points);
    std::iota(live_.begin(), live_.end(), 0u);
    return true;
}

// Los triangulos que tocan el punto y sus vecinos.
void Simplifier::loadStar(std::uint32_t a, Scratch& s) const {
    s.star.clear();
    s.watched = false;
    for (std::uint32_t c = first_corner_[a]; c != kNone; c = next_corner_[c]) {
        const std::uint32_t t = c / 3, k = c % 3;
        if (alive_[t] == 0) continue;
        s.watched = s.watched || zones_[zone_[t]].watched;
        if (first_sample_[t] != kNone) __builtin_prefetch(&samples_[first_sample_[t]]);
        const std::uint32_t c1 = t * 3 + (k + 1) % 3, c2 = t * 3 + (k + 2) % 3;
        s.star.push_back(StarTriangle{t, c, corner_point_[c1], corner_point_[c2], corner_wedge_[c], corner_wedge_[c1], corner_wedge_[c2],
                                      material_[t], {attributes(corner_wedge_[c]), attributes(corner_wedge_[c1]), attributes(corner_wedge_[c2])}});
    }
}

// Que es cada arista que sale del punto: un borde, la linea entre dos
// materiales, una de mas de dos caras, o nada de eso.
void Simplifier::classify(Scratch& s) const {
    s.neighbors.clear();
    const auto add = [&](std::uint32_t p) {
        for (const Neighbor& n : s.neighbors) {
            if (n.point == p) return;
        }
        s.neighbors.push_back(Neighbor{p, Line::None, 0.0f});
    };
    for (const StarTriangle& t : s.star) {
        add(t.c);
        add(t.d);
    }
    for (Neighbor& n : s.neighbors) {
        // (dos laminas pegadas, una caja aplastada, tienen dos triangulos con
        // los mismos tres puntos: cuentan como una cara)
        std::uint32_t across[3] = {kNone, kNone, kNone};
        std::uint32_t faces = 0, sides = 0;
        for (const StarTriangle& t : s.star) {
            if (t.c != n.point && t.d != n.point) continue;
            const std::uint32_t other = t.c == n.point ? t.d : t.c;
            ++faces;
            std::uint32_t i = 0;
            while (i < sides && across[i] != other) ++i;
            if (i == sides && sides < 3) across[sides++] = other;
        }
        if (faces == 1) {
            n.line = Line::Border;
        } else if (sides >= 3) {
            n.line = Line::Seam;
        } else if (sides == 2) {
            // Los materiales de un lado y del otro.
            for (const StarTriangle& t : s.star) {
                if (t.c != n.point && t.d != n.point) continue;
                const std::uint32_t other = t.c == n.point ? t.d : t.c;
                bool matched = false;
                for (const StarTriangle& u : s.star) {
                    if (u.c != n.point && u.d != n.point) continue;
                    const std::uint32_t across_u = u.c == n.point ? u.d : u.c;
                    matched = matched || (across_u != other && u.material == t.material);
                }
                if (!matched) {
                    n.line = Line::Material;
                    break;
                }
            }
        }
    }
}

// Lo que se aparta la linea en la que esta el punto.
float Simplifier::lineCost(const Scratch& s, std::uint32_t a, std::uint32_t b) const {
    const Neighbor* ends[2] = {nullptr, nullptr};
    std::uint32_t count = 0;
    float weight = 0.0f;
    for (const Neighbor& n : s.neighbors) {
        if (n.line == Line::None) continue;
        if (count < 2) ends[count] = &n;
        ++count;
        weight = std::max(weight, n.line == Line::Border ? kBorderWeight : kLineWeight);
    }
    if (count == 0) return 0.0f;
    if (count == 2 && (ends[0]->point == b || ends[1]->point == b)) {
        const std::uint32_t other = ends[0]->point == b ? ends[1]->point : ends[0]->point;
        return weight * (line_error_[a] + toSegment(point_[a], point_[other], point_[b]));
    }
    // (fuera de su linea, o una esquina)
    return weight * (line_error_[a] + core::length(point_[a] - point_[b]));
}

// Los triangulos del otro lado de los que desaparecen: en un borde, lo que
// quedaba debajo de ellos puede no tener otra cosa cerca.
void Simplifier::addOutside(std::uint32_t a, std::uint32_t b, Scratch& s) const {
    const std::size_t star = s.star.size();
    for (std::size_t i = 0; i < star; ++i) {
        const StarTriangle& t = s.star[i];
        if (t.c != b && t.d != b) continue;
        const std::uint32_t x = t.c == b ? t.d : t.c;
        for (std::uint32_t c = first_corner_[b]; c != kNone; c = next_corner_[c]) {
            const std::uint32_t u = c / 3;
            if (alive_[u] == 0) continue;
            const std::uint32_t* p = &corner_point_[u * 3];
            if (p[0] == a || p[1] == a || p[2] == a || (p[0] != x && p[1] != x && p[2] != x)) continue;
            bool known = false;
            for (const Target& target : s.targets) known = known || target.triangle == u;
            if (known) continue;
            Target target;
            target.triangle = u;
            target.material = material_[u];
            for (std::uint32_t k = 0; k < 3; ++k) {
                target.p[k] = point_[p[k]];
                target.at[k] = attributes(corner_wedge_[u * 3 + k]);
            }
            s.targets.push_back(target);
        }
    }
}

// El vertice de la esquina de `m` en b: con que textura, normal y color queda.
void Simplifier::chooseWedge(const Scratch& s, std::uint32_t a, std::uint32_t b, float limit, Target& m) const {
    const StarTriangle& t = s.star[m.star];
    // El que iba con el suyo en un triangulo de la arista: la misma superficie.
    for (const StarTriangle& u : s.star) {
        if (u.wa != t.wa || u.material != t.material) continue;
        if (u.c == b || u.d == b) {
            m.wedge = u.c == b ? u.wc : u.wd;
            m.at[0] = u.c == b ? u.at[1] : u.at[2];
            return;
        }
    }
    // Su textura seguida hasta b (en el plano del triangulo de antes).
    const Vec3 pa = point_[a];
    const Vec3 v0 = m.p[1] - pa, v1 = m.p[2] - pa, v2 = m.p[0] - pa;
    const float d00 = core::dot(v0, v0), d01 = core::dot(v0, v1), d11 = core::dot(v1, v1);
    const float d20 = core::dot(v2, v0), d21 = core::dot(v2, v1);
    const float denominator = d00 * d11 - d01 * d01;
    float bv = 0.0f, bw = 0.0f;
    if (denominator > 1e-6f * d00 * d11) {
        bv = (d11 * d20 - d01 * d21) / denominator;
        bw = (d00 * d21 - d01 * d20) / denominator;
    }
    Attributes want = t.at[0];
    want.uv = mix(t.at[0].uv, t.at[1].uv, t.at[2].uv, bv, bw);
    want.light_uv = mix(t.at[0].light_uv, t.at[1].light_uv, t.at[2].light_uv, bv, bw);
    const float uv_scale = uv_scale_[t.triangle] > 0.0f ? uv_scale_[t.triangle] : 1e6f;
    const float light_scale = has_light_ ? light_scale_[t.triangle] : 0.0f;
    // Otro de b que tenga lo mismo; si no, uno nuevo con la normal de b que mas
    // se parezca a la suya (al otro lado de una costura de la textura la
    // superficie sigue).
    float best = 0.35f * limit, alike = 0.8f;
    Vec3 normal = want.normal;
    std::uint32_t color = want.color;
    for (std::uint32_t c = first_corner_[b]; c != kNone; c = next_corner_[c]) {
        if (alive_[c / 3] == 0 || material_[c / 3] != t.material) continue;
        const Attributes x = attributes(corner_wedge_[c]);
        const float turn = core::dot(x.normal, want.normal);
        const bool tint = !has_colors_ || x.color == want.color || colorDistance(x.color, want.color) < 0.1f;
        if (turn > alike && tint) {
            alike = turn;
            normal = x.normal;
            color = x.color;
        }
        if (turn < 0.95f || !tint) continue;
        const float off = std::max(apart(x.uv, want.uv) * uv_scale, apart(x.light_uv, want.light_uv) * light_scale);
        if (off <= best) {
            best = off;
            m.wedge = corner_wedge_[c];
            m.at[0] = x;
        }
    }
    if (m.wedge != kNone) return;
    want.normal = normal;
    want.color = color;
    m.at[0] = want;
}

// Lo que costaria llevar el punto a hasta su vecino b (con la estrella de a ya
// leida). `limit`: el error de esta vuelta. En cuanto pasa de `stop` se deja de
// medir y devuelve lo que llevaba. Con `wedges` (las esquinas ya elegidas) apunta
// ademas con que triangulo se queda cada punto de la malla.
float Simplifier::cost(Scratch& s, std::uint32_t a, std::uint32_t b, float limit, float stop, const std::uint32_t* wedges) const {
    const Vec3 pa = point_[a], pb = point_[b];
    s.assigned.clear();
    float worst = lineCost(s, a, b);
    if (worst > stop) return worst;
    if (s.watched && wedges == nullptr) {
        std::array<Change, 4> change;
        const std::size_t changes = areaChange(a, b, change);
        for (std::size_t i = 0; i < changes; ++i) {
            if (losesArea(change[i])) return std::max(worst, zones_[change[i].zone].limit);
        }
    }
    bool on_line = false;
    for (const Neighbor& n : s.neighbors) on_line = on_line || n.line != Line::None;

    // Los triangulos que siguen, con la esquina en b.
    s.targets.clear();
    for (std::uint32_t i = 0; i < s.star.size(); ++i) {
        const StarTriangle& t = s.star[i];
        if (t.c == b || t.d == b) continue;
        Target& m = s.targets.emplace_back();
        m.triangle = t.triangle;
        m.material = t.material;
        m.star = i;
        m.p[0] = pb;
        m.p[1] = point_[t.c];
        m.p[2] = point_[t.d];
    }
    s.moved = s.targets.size();
    if (s.moved > 0 && !on_line) {
        // (el propio punto: lo que antes falla)
        float best = kFar, v, w;
        for (const Target& m : s.targets) best = std::min(best, nearest(pa, m.p[0], m.p[1], m.p[2], v, w));
        if (best > stop * stop) return std::sqrt(best);
    }
    // (lo que no cabe por su forma: el error con que ya no importaria)
    const auto refused = [&](float until) { return std::max(until, std::max(limit, stop) * 1.01f); };
    for (std::size_t i = 0; i < s.moved; ++i) {
        Target& m = s.targets[i];
        const StarTriangle& t = s.star[m.star];
        const Vec3 normal = core::cross(m.p[1] - m.p[0], m.p[2] - m.p[0]);
        const float area2 = core::length(normal);
        if (wedges == nullptr) {
            const Vec3 e0 = m.p[1] - m.p[0], e1 = m.p[2] - m.p[1], e2 = m.p[0] - m.p[2];
            const float longest2 = std::max(core::dot(e0, e0), std::max(core::dot(e1, e1), core::dot(e2, e2)));
            // Sin area: dejaria una rendija de un pixel entre sus vecinos.
            if (area2 < 2e-3f * longest2 && longest2 > square(2.0f * limit)) return refused(0.5f * std::sqrt(longest2));
        }
        m.at[1] = t.at[1];
        m.at[2] = t.at[2];
        if (wedges != nullptr) {
            m.wedge = wedges[m.star];
            m.at[0] = m.wedge != kNone ? attributes(m.wedge) : planned_[static_cast<std::size_t>(wedges - planned_wedges_.data()) + m.star];
            continue;
        }
        chooseWedge(s, a, b, limit, m);
        // La cara no puede quedar mirando al reves que sus normales: el
        // sombreador les daria la vuelta.
        const Vec3 shading = m.at[0].normal + m.at[1].normal + m.at[2].normal;
        if (core::dot(normal, shading) <= 0.0f && area2 > 0.1f * limit * limit) {
            const Vec3 before = core::cross(m.p[1] - pa, m.p[2] - pa);
            if (core::dot(before, t.at[0].normal + t.at[1].normal + t.at[2].normal) > 0.0f) return refused(std::sqrt(10.0f * area2));
        }
    }
    if (on_line || s.moved == 0) addOutside(a, b, s);
    if (s.targets.empty()) return kFar;

    const std::size_t targets = s.targets.size(), padded = (targets + 3) / 4 * 4;
    s.fours.resize(padded / 4);
    for (std::size_t k = 0; k < padded; ++k) {
        const Target& m = s.targets[std::min(k, targets - 1)];
        s.fours[k / 4].set(k % 4, m.p[0], m.p[1], m.p[2]);
    }
    s.near.resize(padded * 3);
    float* const near_d2 = s.near.data();
    float* const near_v = near_d2 + padded;
    float* const near_w = near_v + padded;

    // Los puntos de la malla que estaban aqui. De lo que queda cerca, cada uno con
    // lo que mas se le parece: en una esquina viva todo esta a distancia cero.
    const float turn_weight = 0.25f * limit;
    float area = 0.0f, turned = 0.0f, tinted = 0.0f;
    for (const StarTriangle& t : s.star) {
        for (std::uint32_t i = first_sample_[t.triangle]; i != kNone; i = samples_[i].next) {
            const Sample& x = samples_[i];
            float rank = kFar, best = kFar, turn = 0.0f, tint = 0.0f;
            std::size_t owner = targets;
            // (primero el mas cercano: casi siempre ya no hace falta mirar otro)
            for (std::size_t k = 0; k < padded; k += 4) {
                Float4 d2, v, w;
                s.fours[k / 4].nearest(x.position, d2, v, w);
                std::memcpy(near_d2 + k, &d2, sizeof(d2));
                std::memcpy(near_v + k, &v, sizeof(v));
                std::memcpy(near_w + k, &w, sizeof(w));
            }
            std::size_t closest = 0;
            for (std::size_t k = 1; k < targets; ++k) closest = near_d2[k] < near_d2[closest] ? k : closest;
            for (std::size_t k = 0; k < targets; ++k) {
                const std::size_t at = k == 0 ? closest : k <= closest ? k - 1 : k;
                if (near_d2[at] >= rank * rank) continue;
                const Target& m = s.targets[at];
                const float v = near_v[at], w = near_w[at];
                float c = std::sqrt(near_d2[at]);
                if (m.material != x.material) {
                    c = std::max(c, x.material_limit);
                } else {
                    const float off = apart(mix(m.at[0].uv, m.at[1].uv, m.at[2].uv, v, w), x.uv);
                    const float slide = x.uv_scale > 0.0f ? off * x.uv_scale * kTextureWeight : off > 1e-3f ? kFar : 0.0f;
                    c = std::max(c, std::min(slide, x.uv_limit));
                    if (x.light_scale > 0.0f) {
                        const float light = apart(mix(m.at[0].light_uv, m.at[1].light_uv, m.at[2].light_uv, v, w), x.light_uv);
                        c = std::max(c, std::min(light * x.light_scale * kTextureWeight, x.uv_limit));
                    }
                }
                if (c >= rank) continue;
                // (al dibujar, la normal siempre mira a quien la ve: su signo da igual)
                const float u = 1.0f - v - w;
                const Vec3 normal = m.at[0].normal * u + m.at[1].normal * v + m.at[2].normal * w;
                const float length = core::length(normal);
                const float together = length > 1e-6f ? std::min(std::abs(core::dot(normal, x.normal)) / length, 1.0f) : 0.0f;
                const float turn2 = 2.0f - 2.0f * together;
                float off = 0.0f;
                if (has_colors_) {
                    const std::array<float, 4> c0 = unpack(m.at[0].color), c1 = unpack(m.at[1].color), c2 = unpack(m.at[2].color),
                                               cx = unpack(x.color);
                    for (std::size_t k = 0; k < 4; ++k) off = std::max(off, std::abs(c0[k] * u + c1[k] * v + c2[k] * w - cx[k]));
                }
                const float r = c + turn_weight * (turn2 + off);
                if (r >= rank) continue;
                rank = r;
                best = c;
                turn = turn2;
                tint = off;
                owner = at;
                if (r <= 1e-4f * limit) break;
            }
            if (owner < targets && (x.front < kFar || x.back < kFar)) {
                const Target& m = s.targets[owner];
                const Vec3 to = m.p[0] + (m.p[1] - m.p[0]) * near_v[owner] + (m.p[2] - m.p[0]) * near_w[owner];
                const float along = core::dot(to - x.position, faces_[x.face]);
                if (along > x.front) best = std::max(best, x.front_limit);
                if (-along > x.back) best = std::max(best, x.back_limit);
            }
            worst = std::max(worst, best);
            if (worst > stop) return worst;
            if (wedges != nullptr) s.assigned.push_back(Assigned{i, owner < targets ? s.targets[owner].triangle : kNone});
            area += x.area;
            turned += x.area * std::sqrt(turn);
            tinted += x.area * tint;
        }
    }
    if (area > 0.0f) {
        const float side = 1.0f / std::sqrt(area);  // (la media por el lado: suma / area * raiz del area)
        worst = std::max(worst, kNormalWeight * turned * side);
        if (has_colors_) worst = std::max(worst, kColorWeight * tinted * side);
        if (worst > stop) return worst;
    }
    return worst;
}

// Y al reves: lo nuevo, cerca de lo que habia (que no tape un hueco).
float Simplifier::covers(Scratch& s, std::uint32_t a, std::uint32_t b, float stop) const {
    const Vec3 pa = point_[a], pb = point_[b];
    const std::size_t count = s.star.size(), padded = (count + 3) / 4 * 4;
    s.fours.resize(padded / 4);
    for (std::size_t k = 0; k < padded; ++k) {
        const StarTriangle& t = s.star[std::min(k, count - 1)];
        s.fours[k / 4].set(k % 4, pa, point_[t.c], point_[t.d]);
    }
    float worst = 0.0f;
    for (const StarTriangle& x : s.star) {
        if (x.c == b || x.d == b) continue;
        const Vec3 pc = point_[x.c], pd = point_[x.d];
        const Vec3 check[2] = {(pb + pc) * 0.5f, (pb + pc + pd) * (1.0f / 3.0f)};
        for (const Vec3& q : check) {
            float best = kFar;
            for (const Four& four : s.fours) {
                Float4 d2, v, w;
                four.nearest(q, d2, v, w);
                for (int k = 0; k < 4; ++k) best = std::min(best, d2[k]);
            }
            worst = std::max(worst, best);
        }
        if (worst > stop * stop) break;
    }
    return std::sqrt(worst);
}

// El mejor sitio al que llevar el punto, si alguno cabe en el error.
void Simplifier::evaluate(std::uint32_t a, float limit, Scratch& s) {
    Choice& choice = choice_[a];
    choice = Choice{a, kNone, kFar, kFar};
    loadStar(a, s);
    if (s.star.empty()) {
        need_[a] = kFar;
        return;
    }
    if (s.star.size() > kMaxStar) {  // (el centro de un abanico: cuando el borde se haya quedado en menos)
        need_[a] = limit * 1.0001f;
        return;
    }
    classify(s);
    for (Neighbor& n : s.neighbors) n.distance = core::length(point_[n.point] - point_[a]);
    std::sort(s.neighbors.begin(), s.neighbors.end(), [](const Neighbor& x, const Neighbor& y) {
        return x.distance != y.distance ? x.distance < y.distance : x.point < y.point;
    });
    float need = kFar;
    // (lo nuevo contra lo viejo cuesta tanto como lo demas y casi nunca falla: solo
    // se mira en el elegido, y si falla se repite mirandolo en todos)
    bool careful = false;
    for (std::size_t k = 0; k <= s.neighbors.size(); ++k) {
        if (k == s.neighbors.size()) {
            if (careful || choice.to == kNone) break;
            const float c = covers(s, a, choice.to, limit);
            if (c <= limit) {
                choice.cost = std::max(choice.cost, c);
                break;
            }
            careful = true;
            choice = Choice{a, kNone, kFar, kFar};
            k = static_cast<std::size_t>(-1);
            continue;
        }
        const Neighbor& n = s.neighbors[k];
        const float allowed = std::min(limit, choice.key);
        float c = cost(s, a, n.point, limit, allowed, nullptr);
        if (c <= allowed && careful) c = std::max(c, covers(s, a, n.point, allowed));
        if (c > allowed) {
            need = std::min(need, std::max(c, limit * 1.0001f));
            continue;
        }
        // A igual error, lo que deje triangulos menos alargados.
        float shape = 0.0f;
        for (std::size_t i = 0; i < s.moved; ++i) {
            const Target& m = s.targets[i];
            const Vec3 e0 = m.p[1] - m.p[0], e1 = m.p[2] - m.p[1], e2 = m.p[0] - m.p[2];
            const float longest2 = std::max(core::dot(e0, e0), std::max(core::dot(e1, e1), core::dot(e2, e2)));
            const float area2 = core::length(core::cross(e0, e2));
            shape = std::max(shape, 1.0f - std::min(area2 / std::max(longest2, 1e-20f), 1.0f));
        }
        const float key = c + limit * 0.2f * shape;
        if (key < choice.key) {
            choice.to = n.point;
            choice.cost = c;
            choice.key = key;
            // (ya es bueno de sobra: no hace falta ver los demas)
            if (key < 0.5f * limit && !careful) k = s.neighbors.size() - 1;
        }
    }
    need_[a] = choice.to != kNone ? choice.cost : need;
}

// Las esquinas que pondra en b cada triangulo de la estrella. Aparte de apply():
// mira los triangulos de b, y alli otro paso de la misma vuelta puede estar
// cambiando alguno.
void Simplifier::plan(const Choice& choice, float limit, std::uint32_t* wedges, Scratch& s) const {
    const std::uint32_t a = choice.point, b = choice.to;
    loadStar(a, s);
    for (std::uint32_t i = 0; i < s.star.size(); ++i) {
        const StarTriangle& t = s.star[i];
        wedges[i] = kNone;
        if (t.c == b || t.d == b) continue;
        Target m;
        m.star = i;
        m.p[0] = point_[b];
        m.p[1] = point_[t.c];
        m.p[2] = point_[t.d];
        chooseWedge(s, a, b, limit, m);
        wedges[i] = m.wedge;
        if (m.wedge == kNone) planned_[static_cast<std::size_t>(wedges - planned_wedges_.data()) + i] = m.at[0];
    }
}

// Da el paso (los de una misma vuelta no comparten estrella: van en varios hilos).
void Simplifier::apply(const Choice& choice, float limit, const std::uint32_t* wedges, Scratch& s) {
    const std::uint32_t a = choice.point, b = choice.to;
    loadStar(a, s);
    classify(s);
    cost(s, a, b, limit, kFar, wedges);
    // La linea que pasaba por a.
    const Neighbor* ends[2] = {nullptr, nullptr};
    std::uint32_t lines = 0;
    for (const Neighbor& n : s.neighbors) {
        if (n.line == Line::None) continue;
        if (lines < 2) ends[lines] = &n;
        ++lines;
    }
    if (lines == 2 && (ends[0]->point == b || ends[1]->point == b)) {
        const std::uint32_t other = ends[0]->point == b ? ends[1]->point : ends[0]->point;
        const float off = line_error_[a] + toSegment(point_[a], point_[other], point_[b]);
        line_error_[b] = std::max(line_error_[b], off);
    } else if (lines > 0) {
        line_error_[b] = std::max(line_error_[b], line_error_[a]);
    }

    for (const StarTriangle& t : s.star) first_sample_[t.triangle] = kNone;
    for (const Assigned& x : s.assigned) {
        if (x.triangle == kNone) continue;
        samples_[x.sample].next = first_sample_[x.triangle];
        first_sample_[x.triangle] = x.sample;
    }
    for (const StarTriangle& t : s.star) {
        if (t.c == b || t.d == b) alive_[t.triangle] = 0;
    }
    for (std::size_t i = 0; i < s.moved; ++i) {
        const Target& m = s.targets[i];
        const StarTriangle& t = s.star[m.star];
        std::uint32_t wedge = m.wedge;
        if (wedge == kNone) {
            // Uno nuevo (o el que acaba de hacer otro triangulo de la misma cara).
            for (std::size_t j = 0; j < i && wedge == kNone; ++j) {
                const Target& other = s.targets[j];
                if (other.wedge == kNone && s.star[other.star].wa == t.wa && apart(other.at[0].uv, m.at[0].uv) < 1e-6f &&
                    apart(other.at[0].light_uv, m.at[0].light_uv) < 1e-6f) {
                    wedge = corner_wedge_[s.star[other.star].corner];
                }
            }
            if (wedge == kNone) {
                const std::uint32_t slot = added_count_.fetch_add(1, std::memory_order_relaxed);
                const std::uint32_t source = t.wa < vertex_count_ ? t.wa : added_[t.wa - vertex_count_].source;
                added_[slot] = RigidLod::Added{source,         vertices_[place_[b]].position, m.at[0].normal, m.at[0].uv,
                                               m.at[0].light_uv, m.at[0].color};
                wedge = static_cast<std::uint32_t>(vertex_count_) + slot;
            }
        }
        corner_point_[t.corner] = b;
        corner_wedge_[t.corner] = wedge;
    }
    // Dos triangulos con los mismos puntos y material: se dibuja uno.
    for (std::size_t i = 0; i < s.moved; ++i) {
        const Target& m = s.targets[i];
        const StarTriangle& t = s.star[m.star];
        if (hidden_[t.triangle] != 0) continue;
        const auto twin = [&](std::uint32_t c) {
            const std::uint32_t u = c / 3, k = c % 3;
            if (u == t.triangle || alive_[u] == 0 || hidden_[u] != 0 || material_[u] != t.material) return false;
            const std::uint32_t x = corner_point_[u * 3 + (k + 1) % 3], y = corner_point_[u * 3 + (k + 2) % 3];
            return (x == t.c && y == t.d) || (x == t.d && y == t.c);
        };
        for (std::uint32_t c = first_corner_[b]; c != kNone && hidden_[t.triangle] == 0; c = next_corner_[c]) {
            if (twin(c)) hidden_[t.triangle] = 1;
        }
        for (std::size_t j = 0; j < i && hidden_[t.triangle] == 0; ++j) {
            if (twin(s.star[s.targets[j].star].corner)) hidden_[t.triangle] = 1;
        }
    }
    // Las esquinas de a pasan a b.
    if (first_corner_[a] != kNone) {
        if (first_corner_[b] == kNone) {
            first_corner_[b] = first_corner_[a];
        } else {
            next_corner_[last_corner_[b]] = first_corner_[a];
        }
        last_corner_[b] = last_corner_[a];
        first_corner_[a] = last_corner_[a] = kNone;
    }
}

// Fuera de la lista del punto las esquinas de los triangulos que ya no estan.
void Simplifier::compact(std::uint32_t p) {
    std::uint32_t last = kNone;
    std::uint32_t c = first_corner_[p];
    first_corner_[p] = kNone;
    while (c != kNone) {
        const std::uint32_t next = next_corner_[c];
        if (alive_[c / 3] != 0) {
            if (last == kNone) {
                first_corner_[p] = c;
            } else {
                next_corner_[last] = c;
            }
            next_corner_[c] = kNone;
            last = c;
        }
        c = next;
    }
    last_corner_[p] = last;
}

// Con cada error, menos puntos con que medir: de los que estan en la misma casilla
// y son iguales en todo lo demas, queda el primero (con la superficie de todos).
void Simplifier::thinSamples(float whole) {
    core::parallelFor(material_.size(), 2048, [&](std::size_t begin, std::size_t end) {
        thread_local std::vector<std::uint32_t> table;
        for (std::size_t t = begin; t < end; ++t) {
            if (alive_[t] == 0) continue;
            std::size_t count = 0;
            for (std::uint32_t i = first_sample_[t]; i != kNone; i = samples_[i].next) ++count;
            if (count < 8) continue;
            const float limit = whole / parts_[part_of_[t]].scale;
            const float cells = 1.0f / (kSampleGap * limit);
            std::size_t slots = 16;
            while (slots < count * 2) slots *= 2;
            table.assign(slots, kNone);
            std::uint32_t last = kNone;
            for (std::uint32_t i = first_sample_[t], next; i != kNone; i = next) {
                Sample& x = samples_[i];
                next = x.next;
                // (las capas que ya no se ven)
                if (x.front_limit <= limit) x.front = kFar, x.front_limit = 0.0f;
                if (x.back_limit <= limit) x.back = kFar, x.back_limit = 0.0f;
                const auto cell = [&](const Vec3& p) {
                    return std::array<std::int32_t, 3>{static_cast<std::int32_t>(std::floor(p.x * cells)), static_cast<std::int32_t>(std::floor(p.y * cells)),
                                                       static_cast<std::int32_t>(std::floor(p.z * cells))};
                };
                const std::array<std::int32_t, 3> at = cell(x.position);
                // (con todo lo que tiene que ser igual: en una casilla pueden caer
                // miles de muestras de otro material o con otro limite, y cada una
                // pasaba por todas las de antes)
                std::uint32_t slot = 0;
                const auto add = [&slot](std::uint32_t v) {
                    slot = (slot ^ v) * 0x9E3779B1u;
                    slot ^= slot >> 15;
                };
                for (const std::int32_t c : at) add(static_cast<std::uint32_t>(c));
                add(x.material);
                add(x.color);
                for (const float v : {x.material_limit, x.uv_limit, x.front_limit, x.back_limit}) add(std::bit_cast<std::uint32_t>(v + 0.0f));
                bool same = false;
                for (;; ++slot) {
                    slot &= static_cast<std::uint32_t>(slots - 1);
                    if (table[slot] == kNone) break;
                    Sample& y = samples_[table[slot]];
                    same = y.material == x.material && y.material_limit == x.material_limit && y.uv_limit == x.uv_limit && y.color == x.color &&
                           y.front_limit == x.front_limit && y.back_limit == x.back_limit && core::dot(x.normal, y.normal) > 0.95f &&
                           cell(y.position) == at;
                    if (!same) continue;
                    y.area += x.area;
                    y.front = std::min(y.front, x.front);
                    y.back = std::min(y.back, x.back);
                    break;
                }
                if (same) continue;
                table[slot] = i;
                if (last == kNone) {
                    first_sample_[t] = i;
                } else {
                    samples_[last].next = i;
                }
                last = i;
            }
            samples_[last].next = kNone;
        }
    });
}

void Simplifier::dropPart(const Part& part) {
    for (std::uint32_t i = 0; i < part.count; ++i) alive_[part_triangles_[part.first + i]] = 0;
    for (std::uint32_t i = 0; i < part.count; ++i) {
        for (std::uint32_t k = 0; k < 3; ++k) compact(corner_point_[part_triangles_[part.first + i] * 3 + k]);
    }
}

void Simplifier::dropLooseParts(float limit) {
    while (dropped_ < crowds_ && parts_[dropped_].drop_at <= limit) {
        reached_ = std::max(reached_, parts_[dropped_].drop_at);
        dropPart(parts_[dropped_++]);
    }
    if (crowds_ == parts_.size()) return;
    // (las que ya taparon a otras llegan mas lejos: un tramo de cada cuatro tapa a los
    // tres, uno detras de otro)
    for (int turn = 0; turn < 4 && thinCrowds(limit) != 0; ++turn) {}
    growCrowds();
}

// Las de un monton que con este error sobran: su superficie pasa a la mas cercana de
// las que quedan (si no hay ninguna cerca, tampoco se van: la punta de una antena).
std::size_t Simplifier::thinCrowds(float limit) {
    // Las que se quedan, por sitio: en casillas tan grandes como lo mas lejos que se
    // busca (en cada material).
    std::vector<float> cells;
    for (std::size_t i = crowds_; i < parts_.size(); ++i) {
        const Part& p = parts_[i];
        if (p.gone) continue;
        if (cells.size() <= p.group) cells.resize(p.group + 1, 0.0f);
        cells[p.group] = std::max(cells[p.group], p.reach(limit));
    }
    const auto key = [&](const Part& p, const Vec3& spot, int dx, int dy, int dz) {
        const float cell = cells[p.group];
        const auto at = [&](float x, int d) { return static_cast<std::uint64_t>(static_cast<std::int64_t>(std::floor(x / cell)) + d + 32768) & 0xFFFFu; };
        return (static_cast<std::uint64_t>(p.group & 0xFFFFu) << 48) | (at(spot.x, dx) << 32) | (at(spot.y, dy) << 16) | at(spot.z, dz);
    };
    std::vector<std::pair<std::uint64_t, std::uint32_t>> stay;
    std::vector<std::uint32_t> leave;
    for (std::uint32_t i = static_cast<std::uint32_t>(crowds_); i < parts_.size(); ++i) {
        const Part& p = parts_[i];
        if (p.gone) continue;
        if (p.order < p.share(limit)) {
            std::array<Vec3, 3> spots;
            for (std::size_t k = p.spots(spots); k-- > 0;) stay.emplace_back(key(p, spots[k], 0, 0, 0), i);
        } else {
            leave.push_back(i);
        }
    }
    if (leave.empty()) return 0;
    std::sort(stay.begin(), stay.end());
    std::size_t gone = 0;
    struct Heir {
        float away = kFar;
        std::uint32_t part = kNone;
    };
    std::vector<std::array<Heir, kCrowdChoices>> heirs(leave.size());
    core::parallelFor(leave.size(), 256, [&](std::size_t begin, std::size_t end) {
        for (std::size_t i = begin; i < end; ++i) {
            const Part& p = parts_[leave[i]];
            const float reach = p.reach(limit);
            std::array<Vec3, 3> spots;
            const std::size_t count = p.spots(spots);
            std::array<Heir, kCrowdChoices>& best = heirs[i];
            for (std::size_t around = 0; around < 27 * count; ++around) {
                const int d = static_cast<int>(around % 27);
                const std::uint64_t k = key(p, spots[around / 27], d % 3 - 1, d / 3 % 3 - 1, d / 9 - 1);
                for (auto it = std::lower_bound(stay.begin(), stay.end(), std::make_pair(k, 0u)); it != stay.end() && it->first == k; ++it) {
                    const float away = p.apart(parts_[it->second]);
                    if (away > reach || away >= best.back().away) continue;
                    if (std::any_of(best.begin(), best.end(), [&](const Heir& h) { return h.part == it->second; })) continue;
                    std::size_t at = kCrowdChoices - 1;
                    for (; at > 0 && best[at - 1].away > away; --at) best[at] = best[at - 1];
                    best[at] = Heir{away, it->second};
                }
            }
        }
    });
    for (std::size_t i = 0; i < leave.size(); ++i) {
        Part& p = parts_[leave[i]];
        for (const Heir& h : heirs[i]) {
            if (h.part == kNone || !parts_[h.part].fits(p, limit)) continue;
            parts_[h.part].take(p);
            reached_ = std::max(reached_, limit);
            p.gone = true;
            break;
        }
        // (sola: cuando ya no se vea)
        if (!p.gone && p.until <= limit && p.near > kCrowdFar * limit && !(p.carry > p.area)) {
            reached_ = std::max(reached_, p.until);
            p.gone = true;
        }
        if (p.gone) dropPart(p), ++gone;
    }
    return gone;
}

// Y cuanto crecen las que quedan. Lo que se les mueva a ellas se vera igual de
// crecido: sus puntos admiten ese tanto menos.
void Simplifier::growCrowds() {
    for (std::size_t i = crowds_; i < parts_.size(); ++i) {
        Part& p = parts_[i];
        if (!(p.carry > p.area) || !(p.area > 0.0f)) continue;
        const std::array<float, 3> by = p.grown(p.carry / p.area);
        p.scale = std::max(by[0], p.strip ? 1.0f : std::max(by[1], by[2]));
    }
    scale_.assign(point_.size(), 1.0f);
    for (std::size_t t = 0; t < material_.size(); ++t) {
        if (alive_[t] == 0) continue;
        const float scale = parts_[part_of_[t]].scale;
        zones_[zone_[t]].scale = scale;
        for (std::size_t k = 0; k < 3; ++k) scale_[corner_point_[t * 3 + k]] = std::max(scale_[corner_point_[t * 3 + k]], scale);
    }
}

// Una vuelta: el mejor paso de cada punto y, de menor a mayor error, los que no
// se estorban. false = con este error ya no queda nadie a quien preguntar.
bool Simplifier::pass(float limit) {
    ++round_;
    std::vector<std::uint32_t> ask;
    std::size_t kept = 0, waiting = 0;
    for (const std::uint32_t p : live_) {
        if (first_corner_[p] == kNone) continue;
        live_[kept++] = p;
        if (need_[p] > limitAt(p, limit)) continue;
        ++waiting;
        if (((p * 0x9E3779B1u) >> 16) % kTurns == round_ % kTurns) ask.push_back(p);
    }
    live_.resize(kept);
    if (waiting == 0) return false;
    core::parallelFor(ask.size(), 64, [&](std::size_t begin, std::size_t end) {
        thread_local Scratch scratch;
        for (std::size_t i = begin; i < end && !cancelled(); ++i) evaluate(ask[i], limitAt(ask[i], limit), scratch);
    });
    if (cancelled()) return false;
    std::vector<Choice> choices;
    for (const std::uint32_t p : ask) {
        if (choice_[p].to != kNone) choices.push_back(choice_[p]);
    }
    std::sort(choices.begin(), choices.end(), [](const Choice& a, const Choice& b) { return a.key != b.key ? a.key < b.key : a.point < b.point; });
    std::vector<Choice> taken;
    std::vector<std::uint32_t> changed;
    std::size_t corners = 0;
    std::vector<std::size_t> first;  // de cada paso, sus esquinas en planned_wedges_
    const auto touch = [&](std::uint32_t p) {
        if (touched_[p] == round_) return;
        touched_[p] = round_;
        changed.push_back(p);
    };
    for (const Choice& c : choices) {
        if (touched_[c.point] == round_ || touched_[c.to] == round_) {
            need_[c.point] = 0.0f;  // (su estrella, o la del otro, acaba de cambiar)
            continue;
        }
        if (watching_) {
            // (entre todos los pasos de la vuelta tampoco)
            std::array<Change, 4> change;
            const std::size_t changes = areaChange(c.point, c.to, change);
            bool loses = false;
            for (std::size_t i = 0; i < changes; ++i) loses = loses || losesArea(change[i]);
            if (loses) {
                need_[c.point] = 0.0f;
                continue;
            }
            for (std::size_t i = 0; i < changes; ++i) {
                for (std::size_t k = 0; k < 3; ++k) zones_[change[i].zone].now[k] += change[i].by[k];
            }
        }
        taken.push_back(c);
        first.push_back(corners);
        reached_ = std::max(reached_, scale_.empty() ? c.cost : c.cost * scale_[c.point]);
        touch(c.point);
        touch(c.to);
        for (std::uint32_t k = first_corner_[c.point]; k != kNone; k = next_corner_[k]) {
            const std::uint32_t t = k / 3;
            if (alive_[t] == 0) continue;
            ++corners;
            bool gone = false;
            for (std::uint32_t i = 0; i < 3; ++i) {
                touch(corner_point_[t * 3 + i]);
                gone = gone || corner_point_[t * 3 + i] == c.to;
            }
            if (!gone) continue;
            // (los de enfrente pueden recibir puntos de la malla)
            for (std::uint32_t u = first_corner_[c.to]; u != kNone; u = next_corner_[u]) {
                if (alive_[u / 3] == 0) continue;
                for (std::uint32_t i = 0; i < 3; ++i) {
                    const std::uint32_t p = corner_point_[u / 3 * 3 + i];
                    if (p != c.point && p != c.to && touched_[p] != round_) {
                        bool shares = false;
                        for (std::uint32_t j = 0; j < 3; ++j) {
                            const std::uint32_t q = corner_point_[u / 3 * 3 + j];
                            for (std::uint32_t l = 0; l < 3; ++l) shares = shares || (q != c.to && q != c.point && q == corner_point_[t * 3 + l]);
                        }
                        if (shares) touch(p);
                    }
                }
            }
        }
    }
    moved_ += taken.size();
    if (taken.empty()) return true;
    planned_wedges_.resize(corners);
    planned_.resize(corners);
    core::parallelFor(taken.size(), 64, [&](std::size_t begin, std::size_t end) {
        thread_local Scratch scratch;
        for (std::size_t i = begin; i < end; ++i) plan(taken[i], limitAt(taken[i].point, limit), &planned_wedges_[first[i]], scratch);
    });
    added_.resize(added_count_.load() + corners);
    core::parallelFor(taken.size(), 64, [&](std::size_t begin, std::size_t end) {
        thread_local Scratch scratch;
        for (std::size_t i = begin; i < end; ++i) apply(taken[i], limitAt(taken[i].point, limit), &planned_wedges_[first[i]], scratch);
    });
    added_.resize(added_count_.load());
    core::parallelFor(changed.size(), 512, [&](std::size_t begin, std::size_t end) {
        for (std::size_t i = begin; i < end; ++i) {
            compact(changed[i]);
            need_[changed[i]] = 0.0f;
        }
    });
    return true;
}

void Simplifier::snapshot(std::vector<RigidLod::Level>& levels) {
    RigidLod::Level level;
    level.error = reached_;
    std::vector<std::uint32_t> slot;
    // Lo que perdio cada una al simplificarse, tambien lo crece.
    std::vector<std::array<float, 3>> by(crowds_ < parts_.size() ? parts_.size() : 0);
    std::vector<float> area(by.size(), 0.0f);
    for (std::size_t t = 0; t < material_.size() && !area.empty(); ++t) {
        if (alive_[t] == 0 || hidden_[t] != 0 || parts_[part_of_[t]].scale <= 1.0f) continue;
        const Vec3& a = point_[corner_point_[t * 3]];
        area[part_of_[t]] += 0.5f * core::length(core::cross(point_[corner_point_[t * 3 + 1]] - a, point_[corner_point_[t * 3 + 2]] - a));
    }
    for (std::size_t i = crowds_; i < parts_.size(); ++i) {
        const Part& p = parts_[i];
        if (!(p.scale > 1.0f) || !(area[i] > 0.0f)) continue;
        by[i] = p.grown(p.carry / p.area * std::clamp(p.area / area[i], 1.0f, 1.0f / (1.0f - kKeepArea)));
    }
    // Las que quedan de un monton, mas grandes: sus vertices, otros.
    std::vector<std::uint32_t> grown;
    const auto grow = [&](std::uint32_t wedge, const Part& part, const std::array<float, 3>& scale) {
        if (grown.empty()) grown.assign(vertex_count_ + added_.size(), kNone);
        if (grown[wedge] != kNone) return grown[wedge];
        RigidLod::Added x;
        if (wedge < vertex_count_) {
            const Attributes at = attributes(wedge);
            x = RigidLod::Added{wedge, vertices_[wedge].position, at.normal, at.uv, at.light_uv, at.color};
        } else {
            x = added_[wedge - vertex_count_];
        }
        const Vec3 off = x.position - center_ - part.center, along = part.strip ? part.axis * core::dot(off, part.axis) : Vec3{};
        Vec3 at = part.spot() + (part.strip ? along * scale[1] + (off - along) * scale[0] : Vec3{off.x * scale[0], off.y * scale[1], off.z * scale[2]});
        if (part.leaf) {
            const std::array<Vec3, 2> box = part.room();
            at = Vec3{std::clamp(at.x, box[0].x, box[1].x), std::clamp(at.y, box[0].y, box[1].y), std::clamp(at.z, box[0].z, box[1].z)};
        }
        x.position = center_ + at;
        added_.push_back(x);
        ++added_count_;
        return grown[wedge] = static_cast<std::uint32_t>(vertex_count_ + added_.size() - 1);
    };
    for (std::size_t t = 0; t < material_.size(); ++t) {
        if (alive_[t] == 0 || hidden_[t] != 0) continue;
        if (slot.size() <= material_[t]) slot.resize(material_[t] + 1, kNone);
        if (slot[material_[t]] == kNone) {
            slot[material_[t]] = static_cast<std::uint32_t>(level.parts.size());
            level.parts.push_back(RigidLod::Part{material_[t], {}});
        }
        std::vector<std::uint32_t>& out = level.parts[slot[material_[t]]].indices;
        const std::uint32_t part = part_of_[t];
        const bool grows = parts_[part].scale > 1.0f;
        for (std::uint32_t k = 0; k < 3; ++k) {
            const std::uint32_t wedge = corner_wedge_[t * 3 + k];
            out.push_back(grows ? grow(wedge, parts_[part], by[part]) : wedge);
        }
        ++level.triangles;
    }
    levels.push_back(std::move(level));
}

void Simplifier::run(std::size_t max_levels, std::vector<RigidLod::Level>& levels, std::vector<RigidLod::Added>& added) {
    // Cada nivel, con la mitad de triangulos que el anterior (o menos, en los
    // modelos muy pesados, para que los ultimos lleguen a ser baratos).
    const double first = static_cast<double>(triangles_);
    const double ratio = std::clamp(std::pow(64.0 / std::max(first, 65.0), 1.0 / static_cast<double>(std::max<std::size_t>(max_levels, 1))), 0.35, 0.5);
    std::size_t previous = triangles_;
    for (float step = kFirstError; step <= kLastError && levels.size() < max_levels && !cancelled(); step *= kErrorStep) {
        const float limit = step * size_;
        dropLooseParts(limit);
        thinSamples(limit);
        watchZones(limit);
        for (int i = 0; i < 24; ++i) {
            moved_ = 0;
            bool more = true;
            for (std::uint32_t k = 0; k < kTurns && more; ++k) more = pass(limit);  // (una vuelta a todos los puntos)
            if (!more || moved_ * 50 < live_.size()) break;
        }
        triangles_ = 0;
        for (std::size_t t = 0; t < material_.size(); ++t) triangles_ += alive_[t] != 0 && hidden_[t] == 0 ? 1 : 0;
        if (triangles_ == 0) break;
        if (static_cast<double>(triangles_) <= static_cast<double>(previous) * ratio) {
            snapshot(levels);
            previous = triangles_;
            if (triangles_ <= 24) break;
        }
    }
    // Solo los vertices nuevos que usa algun nivel, por orden de uso.
    std::vector<std::uint32_t> index(added_.size(), kNone);
    for (RigidLod::Level& level : levels) {
        for (RigidLod::Part& part : level.parts) {
            for (std::uint32_t& i : part.indices) {
                if (i < vertex_count_) continue;
                std::uint32_t& to = index[i - vertex_count_];
                if (to == kNone) {
                    to = static_cast<std::uint32_t>(added.size());
                    added.push_back(added_[i - vertex_count_]);
                }
                i = static_cast<std::uint32_t>(vertex_count_) + to;
            }
        }
    }
}

}  // namespace

bool RigidLod::build(const ModelData& model, const std::vector<Use>& use, std::size_t max_levels,
                     const std::atomic<bool>* cancel) {
    levels_.clear();
    added_.clear();
    vertex_count_ = model.lod0VertexCount();
    if (max_levels == 0) return false;
    Simplifier simplifier(model, vertex_count_, cancel);
    if (!simplifier.load(model, use) || simplifier.cancelled()) return false;
    simplifier.run(max_levels, levels_, added_);
    if (simplifier.cancelled()) levels_.clear();
    return !levels_.empty();
}

SkinnedVertex RigidLod::vertex(const ModelData& model, const Added& added) {
    SkinnedVertex out = model.vertices.get()[added.source];
    out.position = added.position;
    out.normal = added.normal;
    out.uv = added.uv;
    return out;
}

}  // namespace cramion::asset
