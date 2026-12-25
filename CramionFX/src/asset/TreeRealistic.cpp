#include "CramionFX/asset/TreeAtlas.h"
#include "CramionFX/asset/TreeGenerator.h"

// Arboles con aspecto realista (TreeLook::Realistic): el esqueleto crece hacia la
// luz (colonizacion del espacio, Runions y otros 2007) dentro de una copa hecha de
// lobulos con huecos, el grosor sale del modelo de tuberias (cada rama lleva lo que
// llevan sus hijas) y las hojas son ramitas escaneadas a su tamano real. Las
// coniferas, el cipres y la palmera, por reglas: su porte es regular.
//
// Un individuo (0 a 5) es el mismo arbol con otra vida: adulto, joven, viejo, ancho,
// medio seco e inclinado. Cuatro niveles: 0 de cerca (ramitas de medio metro), 1
// (ramas de metro y medio), 2 y 3 (las mismas, menos y mas grandes, con la misma
// superficie de hoja: la copa no se aclara al alejarse).

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace cramion::asset {
namespace {

using core::Vec3;

constexpr float kPi = 3.14159265358979f;
constexpr Vec3 kUp{0.0f, 1.0f, 0.0f};

float clamp01(float v) { return std::clamp(v, 0.0f, 1.0f); }
float mixF(float a, float b, float t) { return a + (b - a) * t; }
Vec3 mixV(const Vec3& a, const Vec3& b, float t) { return a + (b - a) * t; }
float smoothF(float a, float b, float x) {
    const float t = clamp01((x - a) / (b - a));
    return t * t * (3.0f - 2.0f * t);
}
Vec3 unit(const Vec3& v, const Vec3& other = kUp) {
    const float l = core::length(v);
    return l > 1e-6f ? v * (1.0f / l) : other;
}
std::uint32_t pack4(float r, float g, float b, float a) {
    const auto q = [](float v) { return static_cast<std::uint32_t>(clamp01(v) * 255.0f + 0.5f); };
    return q(r) | (q(g) << 8) | (q(b) << 16) | (q(a) << 24);
}

struct Rng {
    std::uint64_t s;
    explicit Rng(std::uint64_t seed) : s(seed * 0x9E3779B97F4A7C15ULL + 0xD1B54A32D192ED03ULL) {
        for (int i = 0; i < 4; ++i) (void)next();
    }
    float next() {
        s ^= s >> 12;
        s ^= s << 25;
        s ^= s >> 27;
        return static_cast<float>((s * 0x2545F4914F6CDD1DULL) >> 40) / 16777216.0f;
    }
    float range(float a, float b) { return a + (b - a) * next(); }
    // Campana de media 0 y desviacion ~1.
    float bell() { return (next() + next() + next() - 1.5f) * 2.0f; }
    Vec3 sphere() {
        const float y = 1.0f - 2.0f * next();
        const float r = std::sqrt(std::max(1.0f - y * y, 0.0f));
        const float a = 2.0f * kPi * next();
        return {r * std::cos(a), y, r * std::sin(a)};
    }
};

// Ruido suave de una dimension (curvas del tronco).
float wave(float x, std::uint32_t seed) {
    const auto at = [seed](int i) {
        std::uint32_t h = static_cast<std::uint32_t>(i) * 0x8da6b343U ^ seed * 0xcb1ab31fU;
        h ^= h >> 16;
        h *= 0x7feb352dU;
        h ^= h >> 15;
        h *= 0x846ca68bU;
        h ^= h >> 16;
        return static_cast<float>(h & 0xFFFFFFU) / 8388607.5f - 1.0f;
    };
    const float f = std::floor(x);
    const float t = x - f;
    const int i = static_cast<int>(f);
    return mixF(at(i), at(i + 1), t * t * (3.0f - 2.0f * t));
}

// ---------------------------------------------------------------------------
// Como es cada especie
// ---------------------------------------------------------------------------

struct Habit {
    float trunk = 0.3f;    // radio a un metro del suelo, con la altura de fabrica
    float base = 0.25f;    // donde empieza la copa (de la altura)
    float leader = 0.6f;   // hasta donde sube el tronco sin deshacerse
    float spread = 0.4f;   // radio de la copa (de la altura)
    int lobes = 10;
    float lobe = 0.42f;    // radio de cada lobulo (del de la copa)
    float flat = 0.8f;     // alto de los lobulos
    int points = 1800;     // brotes que buscan la luz
    float step = 0.32f;
    float kill = 0.55f;
    float up = 0.1f;       // tira hacia arriba al crecer
    int limbs = 7;         // ramas principales
    float gnarl = 0.12f;
    float tip = 0.0055f;   // radio de las puntas
    float flare = 0.55f;   // ensanche del pie
    int roots = 6;
    float twig = 0.40f;    // metros que mide cada dibujo de la capa de hojas
    float bough = 1.40f;
    float twig_cover = 0.27f;   // lo que tapa cada uno
    float bough_cover = 0.24f;
    float leaf_area = 3.6f;     // superficie de hoja sobre el suelo que cubre la copa
    float hang = 0.0f;     // cuanto cuelgan las ramitas
    float outward = 0.55f; // cuanto se abren de su rama
    float light = 0.9f;    // luz que atraviesa la hoja
    float moss = 0.5f;
    float tile_w = 1.0f;   // metros que cubre la corteza
    float tile_h = 1.0f;
    std::uint32_t bark = kTreeSurfaceBark;
    std::uint32_t leaf = kTreeSurfaceLeaf;
    int stubs = 3;         // ramas secas en el tronco
    bool mid_twigs = false;  // a media distancia, ramitas (hojas pequenas) y no ramas enteras
};

Habit habitOf(TreeKind kind) {
    Habit h;
    switch (kind) {
        case TreeKind::Pine:
            h = {0.40f, 0.42f, 0.92f, 0.275f, 19, 0.43f, 0.36f, 1900, 0.32f, 0.48f, 0.20f, 16, 0.15f, 0.006f, 0.35f, 5,
                 0.36f, 1.15f, 0.18f, 0.21f, 5.2f, 0.0f, 0.5f, 0.35f, 0.25f, 1.3f, 1.3f,
                 kTreeSurfacePineBark, kTreeSurfaceNeedles, 9};
            break;
        case TreeKind::Fir:
            h.trunk = 0.35f; h.base = 0.08f; h.leader = 1.0f; h.spread = 0.20f; h.gnarl = 0.03f; h.flare = 0.4f; h.roots = 5;
            h.twig = 0.36f; h.bough = 1.30f; h.twig_cover = 0.225f; h.bough_cover = 0.33f; h.light = 0.3f; h.moss = 0.45f;
            h.tile_w = 1.1f; h.tile_h = 1.1f; h.leaf = kTreeSurfaceNeedles; h.stubs = 14; h.leaf_area = 5.0f;
            break;
        case TreeKind::Oak:
            h = {0.70f, 0.20f, 0.50f, 0.46f, 16, 0.37f, 0.80f, 2500, 0.36f, 0.62f, 0.06f, 8, 0.20f, 0.0055f, 0.62f, 7,
                 0.42f, 1.45f, 0.33f, 0.21f, 5.0f, 0.05f, 0.6f, 0.9f, 0.75f, 0.75f, 1.5f,
                 kTreeSurfaceBark, kTreeSurfaceLeaf, 4};
            break;
        case TreeKind::Birch:
            h = {0.30f, 0.24f, 0.95f, 0.215f, 19, 0.46f, 1.05f, 1900, 0.32f, 0.50f, 0.30f, 24, 0.10f, 0.0045f, 0.38f, 5,
                 0.36f, 1.35f, 0.235f, 0.17f, 5.6f, 0.75f, 0.5f, 1.0f, 0.2f, 1.3f, 1.3f,
                 kTreeSurfaceBirchBark, kTreeSurfaceLeaf, 3};
            break;
        case TreeKind::Palm:
            h.trunk = 0.20f; h.flare = 0.5f; h.roots = 0; h.tile_w = 1.3f; h.tile_h = 1.3f; h.moss = 0.1f; h.light = 0.75f;
            h.leaf = kTreeSurfaceFrond;
            break;
        case TreeKind::Willow:
            h = {0.50f, 0.24f, 0.36f, 0.42f, 12, 0.40f, 0.62f, 700, 0.36f, 0.75f, 0.20f, 8, 0.16f, 0.006f, 0.55f, 6,
                 0.46f, 1.50f, 0.25f, 0.175f, 3.4f, 1.0f, 0.3f, 0.95f, 0.6f, 1.4f, 1.4f,
                 kTreeSurfaceBark, kTreeSurfaceLeaf, 2};
            break;
        case TreeKind::HolmOak:
            h = {0.46f, 0.24f, 0.36f, 0.52f, 14, 0.42f, 0.80f, 2100, 0.30f, 0.46f, 0.08f, 6, 0.22f, 0.005f, 0.55f, 6,
                 0.34f, 1.10f, 0.23f, 0.22f, 5.6f, 0.0f, 0.6f, 0.45f, 0.5f, 0.9f, 0.9f,
                 kTreeSurfaceBark, kTreeSurfaceLeaf, 3};
            break;
        case TreeKind::Olive:
            h = {0.40f, 0.26f, 0.36f, 0.50f, 10, 0.44f, 0.80f, 1300, 0.24f, 0.36f, 0.14f, 5, 0.34f, 0.0045f, 0.55f, 7,
                 0.32f, 1.10f, 0.23f, 0.215f, 3.0f, 0.05f, 0.5f, 0.45f, 0.3f, 0.9f, 0.9f,
                 kTreeSurfaceBark, kTreeSurfaceLeaf, 3};
            break;
        case TreeKind::Poplar:
            h = {0.42f, 0.055f, 0.97f, 0.098f, 26, 0.66f, 1.9f, 2700, 0.34f, 0.44f, 1.05f, 70, 0.07f, 0.005f, 0.45f, 6,
                 0.38f, 1.35f, 0.17f, 0.24f, 9.5f, -0.45f, 0.35f, 1.0f, 0.35f, 1.0f, 1.6f,
                 kTreeSurfaceBark, kTreeSurfaceLeaf, 2};
            break;
        case TreeKind::Cypress:
            h.trunk = 0.24f; h.base = 0.045f; h.leader = 0.98f; h.spread = 0.075f; h.gnarl = 0.03f; h.flare = 0.4f; h.roots = 4;
            h.twig = 0.34f; h.bough = 1.05f; h.twig_cover = 0.43f; h.bough_cover = 0.34f; h.light = 0.25f; h.moss = 0.1f;
            h.tile_w = 1.0f; h.tile_h = 1.6f; h.leaf = kTreeSurfaceNeedles; h.stubs = 0; h.leaf_area = 9.0f;
            break;
        case TreeKind::StonePine:
            h = {0.36f, 0.62f, 0.60f, 0.46f, 20, 0.31f, 0.52f, 2100, 0.32f, 0.48f, 0.30f, 7, 0.14f, 0.006f, 0.35f, 5,
                 0.40f, 1.15f, 0.18f, 0.21f, 5.4f, -0.45f, 0.5f, 0.35f, 0.1f, 1.3f, 1.3f,
                 kTreeSurfacePineBark, kTreeSurfaceNeedles, 5};
            break;
        case TreeKind::Dead:
            h = {0.36f, 0.20f, 0.50f, 0.37f, 11, 0.42f, 0.95f, 900, 0.34f, 0.62f, 0.16f, 6, 0.36f, 0.0085f, 0.6f, 6,
                 0.40f, 1.40f, 0.0f, 0.0f, 0.0f, 0.0f, 0.5f, 0.0f, 0.15f, 1.0f, 1.6f,
                 kTreeSurfaceDeadWood, kTreeSurfaceLeaf, 8};
            break;
    }
    h.mid_twigs = kind == TreeKind::Pine || kind == TreeKind::StonePine || kind == TreeKind::HolmOak || kind == TreeKind::Olive || kind == TreeKind::Poplar;
    return h;
}

// De las dos ramas enteras de cada capa, la que mas tapa y cuanto mas que la media. De
// lejos y para los rayos basta esa: con menos tarjetas la copa tapa lo mismo.
struct Dense {
    int which = 0;
    float gain = 1.0f;
};
Dense denseBough(TreeKind kind) {
    switch (kind) {
        case TreeKind::Pine:
        case TreeKind::StonePine: return {0, 1.05f};
        case TreeKind::Fir: return {1, 1.08f};
        case TreeKind::Oak: return {0, 1.18f};
        case TreeKind::Birch: return {1, 1.37f};
        case TreeKind::Willow: return {1, 1.09f};
        case TreeKind::HolmOak: return {0, 1.17f};
        case TreeKind::Poplar: return {1, 1.05f};
        case TreeKind::Cypress: return {1, 1.02f};
        default: return {0, 1.0f};
    }
}

// Medio ancho de la copa a cada altura (t: 0 su base, 1 la punta).
float profile(TreeKind kind, float t) {
    switch (kind) {
        case TreeKind::Birch: return std::pow(std::sin(kPi * mixF(0.13f, 0.95f, std::pow(t, 0.80f))), 0.62f) * 1.05f;
        case TreeKind::Poplar: return std::pow(std::sin(kPi * mixF(0.16f, 0.97f, t)), 0.55f);
        case TreeKind::Pine: return std::pow(std::sin(kPi * mixF(0.20f, 0.93f, t)), 0.7f);
        case TreeKind::Dead: return std::pow(std::sin(kPi * mixF(0.24f, 0.97f, t)), 0.7f);
        default: return std::pow(std::sin(kPi * mixF(0.26f, 0.97f, t)), 0.55f);
    }
}

// La vida de cada individuo.
struct Life {
    float height = 1.0f;
    float trunk = 1.0f;
    float spread = 1.0f;
    float base = 1.0f;
    float leaves = 1.0f;
    float lean = 0.02f;
    float dry = 0.0f;   // parte de la copa sin hojas
    float gnarl = 1.0f;
    float old = 0.5f;   // 0 joven, 1 viejo (raices, ramas secas, musgo)
    Vec3 tone{1.0f, 1.0f, 1.0f};  // el verde de cada uno
};
constexpr std::array<Life, kTreeIndividuals> kLives = {{
    {1.00f, 1.00f, 1.00f, 1.00f, 1.00f, 0.015f, 0.00f, 1.0f, 0.5f, {1.0f, 1.0f, 1.0f}},       // adulto
    {0.80f, 0.94f, 0.80f, 0.72f, 1.10f, 0.030f, 0.00f, 0.7f, 0.15f, {1.05f, 1.06f, 0.96f}},   // joven
    {1.07f, 1.05f, 1.10f, 1.12f, 0.88f, 0.030f, 0.12f, 1.25f, 1.0f, {0.96f, 0.95f, 0.98f}},   // viejo, con ramas muertas
    {0.90f, 1.03f, 1.17f, 0.84f, 1.02f, 0.045f, 0.03f, 1.15f, 0.7f, {0.98f, 1.0f, 1.03f}},    // ancho y bajo
    {0.96f, 1.00f, 0.95f, 1.05f, 0.62f, 0.050f, 0.50f, 1.2f, 0.9f, {1.12f, 1.0f, 0.86f}},     // medio seco
    {0.98f, 0.97f, 0.94f, 0.95f, 0.95f, 0.120f, 0.04f, 1.1f, 0.6f, {1.02f, 1.0f, 0.95f}},     // inclinado
}};

struct Lobe {
    Vec3 center;
    Vec3 radius;
    bool dry = false;
    float tint = 0.0f;
};

struct Node {
    Vec3 p;
    int parent = -1;
    float r = 0.0f;
    std::array<int, 4> kids{-1, -1, -1, -1};
    int count = 0;
    bool bud = true;  // puede brotar
};

// Una rama entera: del nudo de su madre a la punta.
struct Chain {
    std::vector<Vec3> p;
    std::vector<float> r;
    int limb = -1;     // rama principal que la lleva (-1: el tronco)
    int order = 0;     // 0 tronco, 1 rama principal...
    bool broken = false;
    bool root = false;
    float phase = 0.0f;
};

struct Limb {
    Vec3 pivot{};
    float phase = 0.0f;
    float flex = 0.0f;
};

// Un ramillete de hojas.
struct Card {
    Vec3 base;
    Vec3 dir;
    Vec3 face;
    float size = 0.4f;
    int bough = 0;       // 0 ramita, 1 rama
    float bend = 0.3f;   // lo que cae (rad)
    float fold = 0.0f;   // en V (rad)
    int limb = -1;
    float tint = 0.0f;   // -1 oscura y vieja .. 1 tierna
    float dry = 0.0f;
    float light = 1.0f;
};

class Builder {
public:
    Builder(const TreeSpecies& species, int individual)
        : species_(species), kind_(species.kind), life_(kLives[static_cast<std::size_t>(std::clamp(individual, 0, kTreeIndividuals - 1))]),
          habit_(habitOf(species.kind)),
          seed_(species.seed * 7919ULL + static_cast<std::uint64_t>(individual) * 104729ULL + static_cast<std::uint64_t>(species.kind) * 15485863ULL + 17ULL),
          rng_(seed_) {
        const float preset = treePreset(species.kind, TreeLook::Realistic).height;
        size_ = species.height / preset;
        height_ = species.height * life_.height;
        trunk_ = habit_.trunk * size_ * life_.trunk;
        spread_ = habit_.spread * species.height * life_.spread;
        base_ = habit_.base * species.height * life_.base;
        // Los ajustes de frondosidad vienen de cuando un arbol eran cuatro hojas: hay
        // escenas con el triple para que no se vieran pelados. Aqui ya son los de un
        // arbol de verdad, asi que cambian la copa poco a poco.
        leafy_ = std::clamp(std::pow(std::max(species.leaf_density, 0.0f), 0.30f), 0.0f, 1.25f);
        branchy_ = std::clamp(std::pow(std::max(species.branch_density, 0.05f), 0.35f), 0.4f, 1.3f);
        individual_ = individual;
    }

    // El esqueleto y la luz de dentro de la copa, comunes a todos los niveles.
    void skeleton() {
        if (kind_ == TreeKind::Palm) return;
        trunkLine();
        if (kind_ == TreeKind::Fir) {
            firBranches();
        } else if (kind_ == TreeKind::Cypress) {
            cypressBranches();
        } else {
            crown();
            grow();
            prune();
            thicken();
            smooth();
            if (kind_ == TreeKind::Dead) breakOff();
            chains();
        }
        lod_ = 2;
        rays_ = false;
        foliage();
        shade();
        cards_.clear();
    }

    TreeMeshData level(int lod, bool rays) {
        lod_ = lod;
        rays_ = rays;
        mesh_ = TreeMeshData{};
        second_.clear();
        cards_.clear();
        const std::size_t branches = chains_.size();
        if (kind_ == TreeKind::Palm) {
            palm();
        } else {
            foliage();
            stubs();
            wood();
        }
        chains_.resize(branches);
        finish();
        // (Estos son baratos: el nivel 1 es el 0. Al seco se le ven todas las ramas.)
        if (kind_ == TreeKind::Palm || kind_ == TreeKind::Dead) second_ = mesh_.indices;
        return std::move(mesh_);
    }

    // El nivel 1, despues de hacer el 0: menos triangulos con sus mismos vertices.
    std::vector<std::uint32_t> takeSecond() { return std::move(second_); }

private:
    const TreeSpecies& species_;
    TreeKind kind_;
    Life life_;
    Habit habit_;
    std::uint64_t seed_;
    Rng rng_;
    float size_ = 1.0f;
    float height_ = 10.0f;
    float trunk_ = 0.3f;
    float spread_ = 4.0f;
    float base_ = 2.0f;
    float leafy_ = 1.0f;    // cuanta hoja y cuanta rama pide el componente
    float branchy_ = 1.0f;
    int individual_ = 0;
    int lod_ = 0;
    bool rays_ = false;
    TreeMeshData mesh_;
    std::vector<std::uint32_t> second_;
    std::vector<Node> nodes_;
    std::vector<Lobe> lobes_;
    std::vector<Vec3> points_;
    std::vector<Chain> chains_;
    std::vector<Limb> limbs_;
    std::vector<Card> cards_;
    Vec3 crown_center_{};
    int trunk_nodes_ = 0;

    // El nivel de detalle que toca: los rayos ven el de lejos.
    int detail() const { return rays_ ? 3 : lod_; }

    // Cada fase con sus numeros: que un nivel tenga menos hojas no cambia el resto.
    void reseed(std::uint64_t phase) { rng_ = Rng(seed_ ^ (phase * 0x632BE59BD9B4E019ULL)); }

    void foliage() {
        reseed(2);
        if (kind_ == TreeKind::Fir) {
            firLeaves();
        } else if (kind_ == TreeKind::Cypress) {
            cypressLeaves();
        } else {
            broadLeaves();
        }
    }

    // Por donde va el eje del tronco a cada altura.
    Vec3 axis(float y) const {
        const float t = std::max(y, 0.0f);
        const float a = static_cast<float>(individual_) * 2.4f + static_cast<float>(species_.seed % 97U);
        // Se inclina y se tuerce de un metro para arriba: el pie queda en su sitio
        // (los choques del tronco los pone el juego en la vertical del arbol).
        const float lean = life_.lean * t * t * (1.0f + 0.015f * t / std::max(size_, 0.2f)) / (t + 1.6f * size_);
        const float bow = habit_.gnarl * life_.gnarl * species_.gnarl;
        const float k = 0.34f / std::max(size_, 0.2f);
        const float w = std::min(t * t * 0.13f / std::max(size_ * size_, 0.05f), 1.0f) * bow * 1.6f * size_;
        return {std::cos(a) * lean + w * wave(t * k + 3.7f, species_.seed * 31U + static_cast<std::uint32_t>(individual_)), y,
                std::sin(a) * lean + w * wave(t * k + 9.1f, species_.seed * 57U + static_cast<std::uint32_t>(individual_))};
    }

    void trunkLine() {
        const float top = kind_ == TreeKind::Fir || kind_ == TreeKind::Cypress ? height_ : std::max(habit_.leader * height_, base_ * 1.15f);
        const float step = std::min(habit_.step, 0.36f) * std::max(size_, 0.4f);
        const int n = std::max(4, static_cast<int>(std::ceil((top + 0.6f) / step)));
        for (int i = 0; i <= n; ++i) {
            Node node;
            node.p = axis(-0.6f + (top + 0.6f) * static_cast<float>(i) / static_cast<float>(n));
            node.parent = i - 1;
            node.bud = false;
            if (i > 0) {
                nodes_[static_cast<std::size_t>(i - 1)].kids[0] = i;
                nodes_[static_cast<std::size_t>(i - 1)].count = 1;
            }
            nodes_.push_back(node);
        }
        trunk_nodes_ = static_cast<int>(nodes_.size());
        crown_center_ = axis(mixF(base_, height_, 0.45f));
    }

    // Los lobulos de la copa y los brotes que buscan la luz en ellos.
    void crown() {
        const int count = std::max(3, static_cast<int>(static_cast<float>(habit_.lobes) * mixF(0.85f, 1.1f, life_.old) + 0.5f));
        const float golden = 2.39996f;
        const float turn = rng_.next() * 2.0f * kPi;
        const float top = height_;
        for (int i = 0; i < count; ++i) {
            Lobe l;
            const float s = (static_cast<float>(i) + rng_.range(0.2f, 0.8f)) / static_cast<float>(count);
            const float a = turn + golden * static_cast<float>(i) + rng_.bell() * 0.25f;
            float r = habit_.lobe * spread_ * rng_.range(0.72f, 1.22f);
            Vec3 c;
            if (kind_ == TreeKind::StonePine) {
                // Una sombrilla: los lobulos en una losa abombada.
                const float d = std::sqrt(s) * 0.86f;
                c = axis(mixF(0.93f, 0.80f, d * d) * height_ + rng_.bell() * 0.012f * height_) + Vec3{std::cos(a), 0.0f, std::sin(a)} * (d * spread_);
            } else {
                float t = std::pow(s, 0.85f);
                if (kind_ == TreeKind::Pine) {
                    // En pisos: nubes planas de agujas, con aire entre una y la siguiente.
                    constexpr int kFloors = 5;
                    t = (static_cast<float>(i % kFloors) + 0.42f + rng_.bell() * 0.16f) / static_cast<float>(kFloors);
                }
                const float wide = profile(kind_, t) * spread_;
                r *= mixF(1.0f, 0.68f, t * t);
                const float d = std::max(wide - r * 0.72f, 0.0f) * rng_.range(0.78f, 1.06f);
                const float low = base_ + r * habit_.flat * 0.5f;
                const float high = top - r * habit_.flat * 0.9f;
                c = axis(mixF(low, high, t)) + Vec3{std::cos(a), 0.0f, std::sin(a)} * d;
            }
            l.center = c;
            l.radius = {r, r * habit_.flat * rng_.range(0.85f, 1.15f), r};
            l.dry = rng_.next() < life_.dry;
            l.tint = rng_.bell() * 0.22f;
            lobes_.push_back(l);
        }
        // Uno arriba del todo, que remata la copa.
        if (kind_ != TreeKind::StonePine) {
            Lobe l;
            const float r = habit_.lobe * spread_ * 0.8f;
            l.center = axis(top - r * habit_.flat * 0.85f);
            l.radius = {r, r * habit_.flat, r};
            l.dry = life_.dry > 0.1f && rng_.next() < life_.dry * 2.0f;
            lobes_.push_back(l);
        }
        float volume = 0.0f;
        for (const Lobe& l : lobes_) volume += l.radius.x * l.radius.y * l.radius.z;
        const float total = static_cast<float>(habit_.points) * branchy_ * std::clamp(life_.spread * life_.height, 0.6f, 1.2f);
        for (const Lobe& l : lobes_) {
            const int n = static_cast<int>(total * l.radius.x * l.radius.y * l.radius.z / volume + 0.5f);
            for (int i = 0; i < n; ++i) {
                // Mas en la cascara que dentro: alli hay luz.
                const float r = 0.35f + 0.65f * std::sqrt(rng_.next());
                const Vec3 p = l.center + rng_.sphere() * l.radius * r;
                if (p.y > base_ * 0.8f) points_.push_back(p);
            }
        }
    }

    // Colonizacion del espacio: cada brote tira del nudo mas cercano, que crece hacia
    // la media de los que tiran de el; al llegar, el brote desaparece.
    void grow() {
        const float step = habit_.step * std::max(size_, 0.4f);
        const float kill = habit_.kill * std::max(size_, 0.4f);
        // Los nudos del tronco de donde salen las ramas principales.
        int first = trunk_nodes_ - 1;
        for (int i = 0; i < trunk_nodes_; ++i) {
            if (nodes_[static_cast<std::size_t>(i)].p.y > base_ * (kind_ == TreeKind::StonePine ? 0.86f : 0.92f)) {
                first = std::min(first, i);
            }
        }
        const int limbs = std::max(2, static_cast<int>(static_cast<float>(habit_.limbs) * mixF(0.9f, 1.1f, rng_.next()) + 0.5f));
        for (int i = 0; i < limbs; ++i) {
            const float s = (static_cast<float>(i) + rng_.range(0.0f, 0.7f)) / static_cast<float>(limbs);
            const int at = std::clamp(first + static_cast<int>(s * static_cast<float>(trunk_nodes_ - first)), 0, trunk_nodes_ - 1);
            nodes_[static_cast<std::size_t>(at)].bud = true;
        }
        nodes_[static_cast<std::size_t>(trunk_nodes_ - 1)].bud = true;

        const std::size_t count = points_.size();
        std::vector<int> nearest(count, -1);
        std::vector<float> distance(count, std::numeric_limits<float>::max());
        std::vector<char> alive(count, 1);
        const auto meet = [&](int node) {
            const Vec3 p = nodes_[static_cast<std::size_t>(node)].p;
            for (std::size_t i = 0; i < count; ++i) {
                if (alive[i] == 0) continue;
                const Vec3 d = points_[i] - p;
                const float q = d.x * d.x + d.y * d.y + d.z * d.z;
                if (q < distance[i]) {
                    distance[i] = q;
                    nearest[i] = node;
                    if (q < kill * kill) alive[i] = 0;
                }
            }
        };
        for (int i = 0; i < trunk_nodes_; ++i) {
            if (nodes_[static_cast<std::size_t>(i)].bud) meet(i);
        }
        const float bend = habit_.gnarl * life_.gnarl * species_.gnarl;
        std::vector<Vec3> pull;
        std::vector<int> pulls;
        for (int round = 0; round < 160 && nodes_.size() < 9000; ++round) {
            pull.assign(nodes_.size(), Vec3{});
            pulls.assign(nodes_.size(), 0);
            for (std::size_t i = 0; i < count; ++i) {
                if (alive[i] == 0 || nearest[i] < 0) continue;
                const auto n = static_cast<std::size_t>(nearest[i]);
                pull[n] = pull[n] + unit(points_[i] - nodes_[n].p);
                ++pulls[n];
            }
            const std::size_t before = nodes_.size();
            for (std::size_t n = 0; n < before; ++n) {
                if (pulls[n] == 0) continue;
                Vec3 along = kUp;
                if (nodes_[n].parent >= 0) along = unit(nodes_[n].p - nodes_[static_cast<std::size_t>(nodes_[n].parent)].p);
                const bool from_trunk = static_cast<int>(n) < trunk_nodes_;
                Vec3 d = unit(pull[n]);
                d = unit(d + along * (from_trunk ? 0.05f : 0.45f) + kUp * habit_.up + rng_.sphere() * (bend * 1.9f));
                const Vec3 p = nodes_[n].p + d * step;
                bool again = nodes_[n].count >= 4;
                for (int k = 0; k < nodes_[n].count && !again; ++k) {
                    again = core::length(nodes_[static_cast<std::size_t>(nodes_[n].kids[static_cast<std::size_t>(k)])].p - p) < step * 0.55f;
                }
                if (again) {
                    // Los que tiran de el sin llegar nunca (entre dos ramas): fuera.
                    for (std::size_t i = 0; i < count; ++i) {
                        if (nearest[i] == static_cast<int>(n)) alive[i] = 0;
                    }
                    continue;
                }
                Node child;
                child.p = p;
                child.parent = static_cast<int>(n);
                nodes_[n].kids[static_cast<std::size_t>(nodes_[n].count++)] = static_cast<int>(nodes_.size());
                nodes_.push_back(child);
            }
            if (nodes_.size() == before) break;
            for (std::size_t n = before; n < nodes_.size(); ++n) meet(static_cast<int>(n));
        }
    }

    // El trozo de tronco por encima de la ultima rama sobra.
    void prune() {
        for (int i = trunk_nodes_ - 1; i > 3; --i) {
            Node& n = nodes_[static_cast<std::size_t>(i)];
            if (n.count > 0) break;
            Node& parent = nodes_[static_cast<std::size_t>(n.parent)];
            parent.count = 0;
            for (int k = 0; k < 4; ++k) {
                const int kid = parent.kids[static_cast<std::size_t>(k)];
                parent.kids[static_cast<std::size_t>(k)] = -1;
                if (kid >= 0 && kid != i) parent.kids[static_cast<std::size_t>(parent.count++)] = kid;
            }
            n.parent = -2;  // suelto
        }
    }

    void thicken() {
        constexpr float kPipe = 2.15f;
        std::vector<float> area(nodes_.size(), 0.0f);
        const float tip = habit_.tip * std::sqrt(std::max(size_, 0.3f));
        for (std::size_t i = nodes_.size(); i-- > 0;) {
            if (nodes_[i].parent == -2) continue;
            if (area[i] <= 0.0f) area[i] = std::pow(tip, kPipe);
            nodes_[i].r = std::pow(area[i], 1.0f / kPipe);
            // Cada nudo engorda un poco aunque no se divida.
            if (nodes_[i].parent >= 0) area[static_cast<std::size_t>(nodes_[i].parent)] += area[i] * 1.012f;
        }
        // Al grosor que tiene que tener el tronco: las ramas gordas lo siguen y las
        // ramitas se quedan como estan.
        const float now = nodes_[2].r;
        const float k = trunk_ / std::max(now, 1e-4f);
        const float span = std::log(std::max(now / tip, 1.5f));
        for (Node& n : nodes_) {
            if (n.parent == -2) continue;
            n.r *= std::pow(k, smoothF(0.10f, 0.72f, std::log(std::max(n.r / tip, 1.0f)) / span));
        }
        if (habit_.leader > 0.75f) {
            // Un solo tronco hasta arriba, que se afila; sus ramas, siempre mas finas que el.
            const float top = nodes_[static_cast<std::size_t>(trunk_nodes_ - 1)].p.y;
            for (std::size_t i = 0; i < nodes_.size(); ++i) {
                Node& n = nodes_[i];
                if (n.parent == -2) continue;
                if (static_cast<int>(i) < trunk_nodes_) {
                    n.r = std::max(trunk_ * 1.03f * std::pow(std::max(1.0f - 0.96f * clamp01(n.p.y / top), 0.0f), 0.82f), tip);
                } else {
                    n.r = std::min(n.r, nodes_[static_cast<std::size_t>(n.parent)].r * (n.parent < trunk_nodes_ ? 0.46f : 1.0f));
                }
            }
            return;
        }
        for (int i = 0; i < trunk_nodes_; ++i) {
            Node& n = nodes_[static_cast<std::size_t>(i)];
            n.r *= 1.0f + 0.10f * (1.0f - smoothF(0.0f, std::max(base_, 1.0f), n.p.y)) - 0.06f;
        }
    }

    void smooth() {
        std::vector<Vec3> p(nodes_.size());
        for (int pass = 0; pass < 2; ++pass) {
            for (std::size_t i = 0; i < nodes_.size(); ++i) {
                const Node& n = nodes_[i];
                p[i] = n.p;
                if (n.parent < 0 || n.count == 0 || static_cast<int>(i) < trunk_nodes_) continue;
                int heavy = n.kids[0];
                for (int k = 1; k < n.count; ++k) {
                    const int kid = n.kids[static_cast<std::size_t>(k)];
                    if (nodes_[static_cast<std::size_t>(kid)].r > nodes_[static_cast<std::size_t>(heavy)].r) heavy = kid;
                }
                p[i] = n.p * 0.5f + (nodes_[static_cast<std::size_t>(n.parent)].p + nodes_[static_cast<std::size_t>(heavy)].p) * 0.25f;
            }
            for (std::size_t i = 0; i < nodes_.size(); ++i) nodes_[i].p = p[i];
        }
    }

    // El seco: ramas maestras tronchadas, que acaban en un munon con lo que llevaban
    // ya en el suelo. Quedan enteras algo mas de la mitad.
    void breakOff() {
        // Primero, las maestras: un arbol grande y sin hojas ensena ramas de un tercio de
        // su tronco, no los alambres que bastan para llevar cuatro ramitas.
        std::vector<float> fat(nodes_.size(), 1.0f);
        for (std::size_t i = static_cast<std::size_t>(trunk_nodes_); i < nodes_.size(); ++i) {
            Node& n = nodes_[i];
            if (n.parent < 0) continue;
            const auto mother = static_cast<std::size_t>(n.parent);
            if (n.parent < trunk_nodes_) {
                const float base = nodes_[mother].r;
                const float master = smoothF(0.05f, 0.16f, n.r / base);
                fat[i] = std::max(base * mixF(0.14f, 0.46f, master) * rng_.range(0.8f, 1.15f) / n.r, 1.0f);
            } else {
                fat[i] = 1.0f + (fat[mother] - 1.0f) * 0.93f;
            }
            n.r = std::min(n.r * fat[i], nodes_[mother].r * (n.parent < trunk_nodes_ ? 0.62f : 0.97f));
        }
        for (std::size_t i = static_cast<std::size_t>(trunk_nodes_); i < nodes_.size(); ++i) {
            Node& n = nodes_[i];
            if (n.parent == -2 || n.count == 0) continue;
            const float thick = n.r / trunk_;
            const float chance = thick < 0.07f ? 0.16f : thick < 0.5f ? 0.055f : 0.0f;
            if (rng_.next() > chance) continue;
            for (int k = 0; k < n.count; ++k) n.kids[static_cast<std::size_t>(k)] = -1;
            n.count = 0;  // (lo que colgaba de el ya no se recorre)
        }
    }

    // De nudos a ramas: cada una sigue por su hija mas gorda.
    void chains() {
        struct Start {
            int node;
            int from;
            int limb;
            int order;
        };
        std::vector<Start> todo{{0, -1, -1, 0}};
        while (!todo.empty()) {
            const Start start = todo.back();
            todo.pop_back();
            Chain c;
            c.order = start.order;
            c.limb = start.limb;
            c.phase = rng_.next();
            if (start.from >= 0) {
                const Node& mother = nodes_[static_cast<std::size_t>(start.from)];
                const float r = nodes_[static_cast<std::size_t>(start.node)].r;
                c.p.push_back(mother.p);
                c.r.push_back(std::min(r * 1.45f, mother.r * 0.92f));
                if (start.order == 1) {
                    Limb limb;
                    limb.pivot = mother.p;
                    limb.phase = c.phase;
                    limb.flex = 0.35f + 0.5f * smoothF(0.16f * size_, 0.02f * size_, r);
                    c.limb = static_cast<int>(limbs_.size());
                    limbs_.push_back(limb);
                }
            }
            int at = start.node;
            while (at >= 0) {
                const Node& n = nodes_[static_cast<std::size_t>(at)];
                c.p.push_back(n.p);
                c.r.push_back(n.r);
                int heavy = -1;
                for (int k = 0; k < n.count; ++k) {
                    const int kid = n.kids[static_cast<std::size_t>(k)];
                    if (heavy < 0 || nodes_[static_cast<std::size_t>(kid)].r > nodes_[static_cast<std::size_t>(heavy)].r) heavy = kid;
                }
                // El tronco sigue por el tronco.
                if (start.order == 0 && at + 1 < trunk_nodes_ && n.count > 0 && n.kids[0] == at + 1) heavy = at + 1;
                for (int k = 0; k < n.count; ++k) {
                    const int kid = n.kids[static_cast<std::size_t>(k)];
                    if (kid != heavy) todo.push_back({kid, at, c.limb, start.order + 1});
                }
                at = heavy;
            }
            c.broken = kind_ == TreeKind::Dead;
            chains_.push_back(std::move(c));
        }
    }

    const Lobe* lobeOf(const Vec3& p, float* how = nullptr) const {
        const Lobe* best = nullptr;
        float d = std::numeric_limits<float>::max();
        for (const Lobe& l : lobes_) {
            const Vec3 v = p - l.center;
            const float q = std::sqrt(v.x * v.x / (l.radius.x * l.radius.x) + v.y * v.y / (l.radius.y * l.radius.y) + v.z * v.z / (l.radius.z * l.radius.z));
            if (q < d) {
                d = q;
                best = &l;
            }
        }
        if (how != nullptr) *how = d;
        return best;
    }

    // Cuantos ramilletes hacen falta para la superficie de hoja de la especie.
    float leafArea() const {
        // Lo que tapa la copa, entre mirada desde arriba y de lado (un chopo es casi todo lado).
        const float tall = std::max(height_ - base_, 0.5f);
        return habit_.leaf_area * leafy_ * life_.leaves * 0.36f * (kPi * spread_ * spread_ + 2.0f * spread_ * tall);
    }

    void broadLeaves() {
        if (habit_.leaf_area <= 0.0f) return;
        if (kind_ == TreeKind::Willow) curtains();
        // Sitios donde nacen ramitas: la madera joven.
        struct Spot {
            Vec3 p;
            Vec3 dir;
            int limb;
            bool tip;
        };
        std::vector<Spot> spots;
        std::vector<Spot> tips;
        const float young = habit_.tip * 3.6f * std::sqrt(std::max(size_, 0.3f));
        for (const Chain& c : chains_) {
            const std::size_t n = c.p.size();
            if (n < 2) continue;
            const Vec3 end = unit(c.p[n - 1] - c.p[n - 2]);
            tips.push_back({c.p[n - 1], end, c.limb, true});
            for (std::size_t i = 1; i < n; ++i) {
                if (c.r[i] > young) continue;
                const Vec3 d = unit(c.p[i] - c.p[i - 1]);
                spots.push_back({c.p[i], d, c.limb, i + 1 == n});
                spots.push_back({mixV(c.p[i - 1], c.p[i], 0.5f), d, c.limb, false});
            }
        }
        if (kind_ == TreeKind::Poplar) {
            // El chopo lombardo echa ramillas por todo el tronco: no se le ve.
            const Chain& trunk = chains_.front();
            for (std::size_t i = 1; i < trunk.p.size(); ++i) {
                if (trunk.p[i].y < base_ * 1.2f) continue;
                for (int k = 0; k < 9; ++k) {
                    const float a = rng_.next() * 2.0f * kPi;
                    const Vec3 out{std::cos(a), 0.0f, std::sin(a)};
                    const Vec3 at = mixV(trunk.p[i - 1], trunk.p[i], rng_.next()) + out * (trunk.r[i] + rng_.next() * spread_ * 0.42f);
                    spots.push_back({at, unit(kUp * 1.3f + out * 0.6f), -1, false});
                    if (k < 3) tips.push_back(spots.back());
                }
            }
        }
        if (tips.empty()) return;
        const float area = leafArea() * (kind_ == TreeKind::Willow ? 0.32f : 1.0f);
        const float twig = habit_.twig * species_.leaf_size;
        const float bough = habit_.bough * species_.leaf_size;
        const auto put = [&](const Spot& s, float size, int kind, float open, int turn) {
            float how = 0.0f;
            const Lobe* lobe = lobeOf(s.p, &how);
            Card c;
            c.dry = lobe != nullptr && lobe->dry ? 1.0f : 0.0f;
            if (c.dry > 0.0f && rng_.next() < 0.86f) return;
            const Vec3 out = unit(s.p - (lobe != nullptr ? mixV(crown_center_, lobe->center, 0.6f) : crown_center_));
            // Alrededor de su rama, en espiral.
            const Vec3 side = unit(core::cross(s.dir, std::abs(s.dir.y) > 0.9f ? Vec3{1.0f, 0.0f, 0.0f} : kUp));
            const Vec3 over = core::cross(side, s.dir);
            const float a = 2.39996f * static_cast<float>(turn) + rng_.bell() * 0.4f;
            const Vec3 radial = side * std::cos(a) + over * std::sin(a);
            Vec3 d = unit(s.dir * (1.0f - open) + radial * open + out * 0.35f + rng_.sphere() * 0.18f);
            d = unit(d + Vec3{0.0f, -habit_.hang, 0.0f} * (kind == 0 ? 1.0f : 0.8f));
            c.dir = d;
            // Cuanto mas grande la tarjeta, mas adentro nace: la copa no crece al alejarse.
            c.base = s.p - d * (size * (kind == 0 ? 0.06f : detail() <= 2 ? 0.30f : detail() == 3 ? 0.40f : 0.58f));
            const Vec3 look = unit(kUp * 0.55f + out * 0.65f + rng_.sphere() * 0.75f);
            c.face = unit(look - d * core::dot(look, d), side);
            c.size = size * rng_.range(0.82f, 1.18f);
            c.bough = kind;
            c.bend = rng_.range(0.1f, 0.55f) * (kind_ == TreeKind::Pine || kind_ == TreeKind::StonePine ? 0.3f : 1.0f);
            c.limb = s.limb;
            c.tint = std::clamp((lobe != nullptr ? lobe->tint : 0.0f) + rng_.bell() * 0.17f + (how - 0.75f) * 0.30f, -1.0f, 1.0f);
            c.light = habit_.light;
            cards_.push_back(c);
        };
        if (lod_ <= 1 && !rays_) {
            // De cerca: ramitas con las hojas a su tamano y, dentro, ramas que la llenan.
            const float inner = bough * 0.58f;
            const float big = area * 0.28f / (inner * inner * habit_.bough_cover);
            const float each = big / static_cast<float>(tips.size());
            for (std::size_t i = 0; i < tips.size(); ++i) {
                const int n = static_cast<int>(each + rng_.next());
                for (int k = 0; k < n; ++k) put(tips[i], inner, 1, 0.35f, static_cast<int>(i) + k * 3);
            }
            const float small = area * 0.76f / (twig * twig * habit_.twig_cover);
            constexpr float kMost = 7600.0f;
            const float per = std::min(small, kMost) / static_cast<float>(std::max<std::size_t>(spots.size(), 1));
            const float grow = std::min(std::sqrt(std::max(small / kMost, 1.0f)), 1.15f);
            int turn = 0;
            for (const Spot& s : spots) {
                const int n = static_cast<int>(per * (s.tip ? 1.8f : 0.92f) + rng_.next());
                for (int k = 0; k < n; ++k) put(s, twig * grow, 0, s.tip && k == 0 ? 0.15f : habit_.outward, turn++);
            }
            return;
        }
        const int level = detail();
        // Pequenos y muchos (dos triangulos cada uno): con pocos y grandes, cada tarjeta
        // parece una hoja enorme.
        // Para los rayos, algo mas de la mitad: cada tarjeta que cruza un rayo cuesta una
        // lectura del recorte, y con todas los reflejos y la luz rebotada costaban 3 ms mas.
        const float share = rays_ ? 0.47f : level == 2 ? 1.0f : level == 3 ? 0.98f : 0.95f;
        const float most = level == 2 ? 4200.0f : level == 3 ? 1050.0f : 260.0f;
        const int kind = level == 2 && habit_.mid_twigs ? 0 : 1;
        const float card = kind == 0 ? std::max(twig * 1.35f, 0.46f * species_.leaf_size) : bough * (level == 2 ? 0.42f : level == 3 ? 0.80f : 1.0f);
        const float cover = kind == 0 ? habit_.twig_cover : habit_.bough_cover * (level >= 3 ? denseBough(kind_).gain : 1.0f);
        const float want = area * share / (card * card * cover);
        const float cards = std::min(want, most);
        const float grow = std::sqrt(std::max(want / cards, 1.0f));
        const std::vector<Spot>& from = cards > static_cast<float>(tips.size()) * 1.6f && spots.size() > tips.size() ? spots : tips;
        const float each = cards / static_cast<float>(from.size());
        for (std::size_t i = 0; i < from.size(); ++i) {
            const int n = static_cast<int>(each + rng_.next());
            for (int k = 0; k < n; ++k) put(from[i], card * grow, kind, kind == 0 ? 0.5f : 0.35f, static_cast<int>(i) + k * 3);
        }
    }

    // El sauce: cordones que cuelgan de las puntas casi hasta el suelo.
    void curtains() {
        std::vector<std::pair<Vec3, int>> from;
        for (const Chain& c : chains_) {
            if (c.order == 0) continue;
            for (std::size_t i = 1; i < c.p.size(); ++i) {
                if (c.r[i] < 0.03f * size_ || i + 1 == c.p.size()) from.emplace_back(c.p[i], c.limb);
            }
        }
        if (from.empty()) return;
        const float size = habit_.bough * species_.leaf_size;
        const float strands = leafArea() / (size * size * habit_.bough_cover) * 0.5f;
        const int level = detail();
        const float most = level <= 1 ? 560.0f : level == 2 ? 420.0f : level == 3 ? 130.0f : 42.0f;
        const float used = std::min(strands, most);
        const float grow = std::pow(std::max(strands / used, 1.0f), 0.62f);
        for (int i = 0; i < static_cast<int>(used); ++i) {
            const auto& [start, limb] = from[static_cast<std::size_t>(rng_.next() * static_cast<float>(from.size())) % from.size()];
            Vec3 p = start + rng_.sphere() * (0.35f * size_);
            const Vec3 away{p.x - crown_center_.x, 0.0f, p.z - crown_center_.z};
            const Vec3 out = unit(away, Vec3{1.0f, 0.0f, 0.0f});
            const float reach = clamp01(core::length(away) / std::max(spread_, 0.5f));
            const float low = mixF(4.2f, 0.9f, reach) * size_ + rng_.next() * 1.6f * size_;
            Vec3 d = unit(out * (0.55f + 0.4f * rng_.next()) + kUp * 0.15f);
            const float tint = rng_.bell() * 0.4f;
            const float dry = rng_.next() < life_.dry * 0.6f ? 1.0f : 0.0f;
            const Vec3 spin = unit(out + rng_.sphere() * 0.8f);
            for (int k = 0; k < 7 && p.y > low; ++k) {
                d = unit(d * 0.35f - kUp * (0.55f + 0.35f * static_cast<float>(k)) + rng_.sphere() * 0.08f, -kUp);
                Card c;
                c.base = p;
                c.dir = d;
                c.face = unit(spin - d * core::dot(spin, d), out);
                c.size = size * grow * rng_.range(0.85f, 1.1f);
                c.bough = 1;
                c.bend = 0.12f;
                c.limb = limb;
                c.tint = tint;
                c.dry = dry;
                c.light = habit_.light;
                if (dry <= 0.0f || rng_.next() < 0.3f) cards_.push_back(c);
                p = p + d * (c.size * 0.80f);
            }
        }
    }

    // Verticilos de ramas que caen y se levantan en la punta.
    struct Bough {
        std::size_t chain = 0;
        float reach = 1.0f;
        float tint = 0.0f;
        float t = 0.0f;
    };
    std::vector<Bough> boughs_;
    float top_turn_ = 0.0f;

    void firBranches() {
        Chain trunk;
        const auto n = static_cast<std::size_t>(trunk_nodes_);
        for (std::size_t i = 0; i < n; ++i) {
            const float t = clamp01(nodes_[i].p.y / height_);
            trunk.p.push_back(nodes_[i].p);
            trunk.r.push_back(std::max(trunk_ * 1.02f * std::pow(1.0f - t * 0.985f, 0.9f), 0.008f));
        }
        const auto radiusAt = [&](float y) { return trunk_ * std::pow(1.0f - clamp01(y / height_) * 0.985f, 0.9f); };
        chains_.push_back(std::move(trunk));
        lobes_.push_back({axis(height_ * 0.4f), {spread_, height_ * 0.6f, spread_}, false, 0.0f});
        const float gap = 0.42f * std::sqrt(std::max(size_, 0.4f)) / branchy_;
        const float turn = rng_.next() * 6.28f;
        top_turn_ = turn;
        int ring = 0;
        for (float y = std::max(base_, 0.5f); y < height_ * 0.985f; y += gap * mixF(1.0f, 0.62f, y / height_) * rng_.range(0.8f, 1.2f), ++ring) {
            const float t = (y - base_) / std::max(height_ - base_, 0.1f);
            const int around = t > 0.9f ? 4 : 5;
            for (int k = 0; k < around; ++k) {
                const float a = turn + static_cast<float>(ring) * 0.61f + 2.0f * kPi * (static_cast<float>(k) + rng_.bell() * 0.13f) / static_cast<float>(around);
                // Mas anchas abajo, con alguna corta: el perfil no es un cono de papel.
                const float shape = std::pow(1.0f - t, 0.80f) * mixF(0.72f, 1.0f, smoothF(0.0f, 0.12f, t)) + 0.035f;
                const float reach = spread_ * shape * rng_.range(0.74f, 1.16f) * (rng_.next() < 0.08f ? 0.55f : 1.0f);
                const Vec3 out{std::cos(a), 0.0f, std::sin(a)};
                const float lift = mixF(-0.30f, 0.75f, std::pow(clamp01(t), 1.4f)) + rng_.bell() * 0.07f;
                Chain c;
                c.order = 1;
                c.phase = rng_.next();
                Limb limb;
                limb.pivot = axis(y + rng_.bell() * 0.08f);
                limb.phase = c.phase;
                limb.flex = 0.45f;
                c.limb = static_cast<int>(limbs_.size());
                const float r0 = std::min(0.010f + reach * 0.0105f, radiusAt(y) * 0.6f);
                const int steps = 6;
                Vec3 p = limb.pivot;
                const bool bare = rng_.next() < life_.dry * (1.2f - t) || (t < 0.05f && life_.old > 0.6f);
                const float swing = rng_.bell() * 0.10f;
                for (int i = 0; i <= steps; ++i) {
                    const float s = static_cast<float>(i) / static_cast<float>(steps);
                    c.p.push_back(p);
                    c.r.push_back(r0 * std::pow(1.0f - s, 0.8f) + 0.0035f);
                    // Cae por su peso y se levanta al final.
                    const float slope = lift - 0.42f * std::sin(s * 2.4f) * (1.0f - t) + 0.40f * s * s;
                    const Vec3 side{-out.z, 0.0f, out.x};
                    p = p + unit(out + kUp * slope + side * (swing * (s - 0.3f)) + rng_.sphere() * 0.045f) * (reach / static_cast<float>(steps));
                }
                limbs_.push_back(limb);
                const float tint = rng_.bell() * 0.30f + (t - 0.5f) * 0.3f;
                if (!bare) boughs_.push_back({chains_.size(), reach, tint, t});
                chains_.push_back(std::move(c));
            }
        }
    }

    void firLeaves() {
        const float twig = habit_.twig * species_.leaf_size;
        const float bough = habit_.bough * species_.leaf_size;
        const float full = leafy_ * life_.leaves;
        for (const Bough& b : boughs_) firBranch(chains_[b.chain], b.reach, b.tint, twig, bough, full, b.t);
        // El brote de arriba.
        for (int k = 0; k < 4; ++k) {
            Card c;
            c.base = axis(height_ - twig * (0.9f + 0.4f * static_cast<float>(k)));
            const float a = static_cast<float>(k) * 1.57f + top_turn_;
            c.dir = unit(kUp + Vec3{std::cos(a), 0.0f, std::sin(a)} * (k == 0 ? 0.0f : 0.55f));
            c.face = unit(core::cross(c.dir, Vec3{std::sin(a), 0.1f, -std::cos(a)}));
            c.size = twig * (k == 0 ? 1.2f : 1.0f);
            c.light = habit_.light;
            c.tint = 0.4f;
            cards_.push_back(c);
        }
    }

    void firBranch(const Chain& c, float reach, float tint, float twig, float bough, float full, float t) {
        const auto at = [&](float s) {
            const float x = clamp01(s) * static_cast<float>(c.p.size() - 1);
            const auto i = std::min(static_cast<std::size_t>(x), c.p.size() - 2);
            return std::pair{mixV(c.p[i], c.p[i + 1], x - static_cast<float>(i)), unit(c.p[i + 1] - c.p[i])};
        };
        const auto put = [&](float s, float open, float size, int kind, float fold, float sink) {
            const auto [p, d] = at(s);
            const Vec3 side = unit(core::cross(kUp, d), Vec3{1.0f, 0.0f, 0.0f});
            const Vec3 above = core::cross(d, side);
            Card q;
            q.dir = unit(d * std::cos(open) + side * std::sin(open) - kUp * sink + rng_.sphere() * 0.07f);
            q.base = p;
            q.face = unit(above + rng_.sphere() * 0.28f + side * (rng_.bell() * 0.2f));
            q.face = unit(q.face - q.dir * core::dot(q.face, q.dir), above);
            q.size = size * rng_.range(0.88f, 1.12f);
            q.bough = kind;
            q.bend = rng_.range(0.05f, 0.35f);
            q.fold = fold;
            q.limb = c.limb;
            q.tint = std::clamp(tint + (s - 0.6f) * 0.7f + rng_.bell() * 0.12f, -1.0f, 1.0f);
            q.light = habit_.light;
            cards_.push_back(q);
        };
        const int level = detail();
        if (level <= 1) {
            const float gap = 0.125f / std::max(full, 0.3f);
            const int n = std::max(2, static_cast<int>(reach * 0.86f / gap));
            for (int i = 0; i < n; ++i) {
                const float s = 0.14f + 0.86f * (static_cast<float>(i) + rng_.next() * 0.6f) / static_cast<float>(n);
                const float side = (i & 1) != 0 ? 1.0f : -1.0f;
                const float size = twig * mixF(1.30f, 0.85f, s) * std::clamp(reach / 1.2f, 0.6f, 1.2f);
                put(s, side * mixF(1.05f, 0.45f, s), size, 0, 0.45f, 0.30f * (1.0f - t));
            }
            put(0.86f, 0.0f, twig * 1.05f, 0, 0.35f, 0.0f);
            // Por encima, brotes cortos que tapan la madera: solo se ve la de dentro.
            const int top = static_cast<int>(reach * 0.62f / (0.25f / std::clamp(full, 0.3f, 1.0f)));
            for (int i = 0; i < top; ++i) {
                const float s = 0.30f + 0.62f * (static_cast<float>(i) + rng_.next() * 0.7f) / static_cast<float>(top);
                put(s, (i & 1) != 0 ? 0.42f : -0.42f, twig * mixF(0.95f, 0.72f, s), 0, 0.30f, -0.20f);
            }
            if (reach > 0.9f) {
                put(0.22f, 0.10f, std::min(reach * 0.62f, bough), 1, 0.55f, 0.12f);
                put(0.42f, -0.12f, std::min(reach * 0.55f, bough), 1, 0.55f, 0.18f);
            }
            return;
        }
        if (level == 2) {
            const float long_card = std::min(reach * 0.80f, bough * 1.12f);
            put(std::max(1.0f - long_card / std::max(reach, 0.1f), 0.0f) * 0.92f, 0.0f, long_card, 1, 0.50f, 0.05f);
            if (reach > 0.7f) {
                put(0.24f, 0.62f, std::min(reach * 0.62f, bough), 1, 0.45f, 0.16f);
                put(0.30f, -0.62f, std::min(reach * 0.62f, bough), 1, 0.45f, 0.16f);
            }
            if (reach > 1.7f) {
                put(0.55f, 0.72f, reach * 0.42f, 1, 0.45f, 0.12f);
                put(0.60f, -0.72f, reach * 0.42f, 1, 0.45f, 0.12f);
            }
            return;
        }
        // De lejos: una o dos por rama; mas lejos, la mitad de las ramas y mas anchas.
        if (level == 4) {
            if (rng_.next() > 0.50f) return;
            put(0.06f, 0.0f, std::min(reach * 1.62f, bough * 2.9f), 1, 0.50f, 0.06f);
            return;
        }
        put(0.10f, 0.20f, std::min(reach * 0.98f, bough * 1.75f), 1, 0.50f, 0.06f);
        if (reach > 0.9f) put(0.16f, -0.55f, std::min(reach * 0.72f, bough * 1.3f), 1, 0.50f, 0.12f);
    }

    // Una columna de ramas que suben pegadas al tronco.
    void cypressBranches() {
        Chain trunk;
        for (const Node& n : nodes_) {
            const float t = clamp01(n.p.y / height_);
            trunk.p.push_back(n.p);
            trunk.r.push_back(std::max(trunk_ * 1.02f * (1.0f - 0.97f * t), 0.008f));
        }
        chains_.push_back(std::move(trunk));
        lobes_.push_back({axis(height_ * 0.45f), {spread_, height_ * 0.55f, spread_}, false, 0.0f});
        for (int i = 0; i < 26; ++i) {
            Limb limb;
            limb.pivot = axis(mixF(base_, height_ * 0.9f, static_cast<float>(i) / 26.0f));
            limb.phase = rng_.next();
            limb.flex = 0.22f;
            limbs_.push_back(limb);
        }
        // Las ramas que suben por dentro.
        for (int i = 0; i < 46; ++i) {
            const float t = rng_.range(0.02f, 0.72f);
            const float a = rng_.next() * 2.0f * kPi;
            const Vec3 out{std::cos(a), 0.0f, std::sin(a)};
            Chain c;
            c.order = 1;
            c.limb = std::clamp(static_cast<int>(t * 26.0f), 0, 25);
            Vec3 p = axis(mixF(base_, height_, t));
            const float long_branch = rng_.range(1.0f, 2.1f) * size_;
            for (int k = 0; k <= 4; ++k) {
                const float s = static_cast<float>(k) / 4.0f;
                c.p.push_back(p);
                c.r.push_back(mixF(0.022f, 0.005f, s) * size_);
                p = p + unit(kUp + out * mixF(0.75f, 0.12f, s) + rng_.sphere() * 0.08f) * (long_branch * 0.25f);
            }
            chains_.push_back(std::move(c));
        }
    }

    void cypressLeaves() {
        const auto widthAt = [&](float t) {
            return spread_ * std::pow(std::sin(kPi * mixF(0.17f, 0.985f, std::pow(clamp01(t), 0.86f))), 0.62f);
        };
        const int level = detail();
        const float unit_size = (level <= 1 ? habit_.twig * 1.35f : habit_.bough * (level == 2 ? 0.7f : 1.0f)) * species_.leaf_size;
        const float skin = 2.0f * kPi * spread_ * 0.8f * height_;
        const float cover = level <= 1 ? habit_.twig_cover : habit_.bough_cover;
        const float want = skin * (level <= 1 ? 2.3f : 2.6f) * leafy_ * life_.leaves / (unit_size * unit_size * cover);
        const float most = level <= 1 ? 3000.0f : level == 2 ? 1200.0f : level == 3 ? 260.0f : 70.0f;
        const float used = std::min(want, most);
        const float grow = std::pow(std::max(want / used, 1.0f), 0.5f);
        const int n = static_cast<int>(used);
        const float bump = rng_.next() * 9.0f;
        for (int i = 0; i < n; ++i) {
            const float t = (static_cast<float>(i) + rng_.next()) / static_cast<float>(n);
            const float a = 2.39996f * static_cast<float>(i) + rng_.bell() * 0.5f;
            const Vec3 out{std::cos(a), 0.0f, std::sin(a)};
            // Bultos y surcos a lo alto: no es un cono liso.
            const float lump = 1.0f + 0.20f * std::sin(a * 3.0f + bump + t * 5.0f) * std::sin(t * 17.0f + a * 2.0f + bump) + rng_.bell() * 0.05f;
            if (life_.dry > 0.0f && rng_.next() < life_.dry * smoothF(0.55f, 0.0f, t) * 1.3f) continue;
            const float w = widthAt(t) * lump;
            const float y = mixF(base_, height_ - unit_size * grow * 0.55f, t);
            Card c;
            const float depth = level <= 1 ? (rng_.next() < 0.75f ? 0.92f : 0.62f) : 0.72f;
            c.size = unit_size * grow * rng_.range(0.82f, 1.15f) * mixF(1.0f, 0.72f, smoothF(0.86f, 1.0f, t));
            c.dir = unit(kUp + out * (0.34f + rng_.bell() * 0.10f) + rng_.sphere() * 0.12f);
            c.base = axis(y) + out * (w * depth) - c.dir * (c.size * 0.35f);
            const Vec3 look = unit(out + rng_.sphere() * 0.55f);
            c.face = unit(look - c.dir * core::dot(look, c.dir), out);
            c.bough = level <= 1 ? 0 : 1;
            c.bend = -0.15f;
            c.limb = std::clamp(static_cast<int>(t * 26.0f), 0, 25);
            c.tint = std::clamp(rng_.bell() * 0.3f + (lump - 1.0f) * 1.8f, -1.0f, 1.0f);
            c.light = habit_.light;
            cards_.push_back(c);
        }
    }

    // Ramas secas y rotas en el tronco, por debajo de la copa.
    void stubs() {
        if (lod_ > 2 || rays_ || habit_.stubs == 0 || chains_.empty()) return;
        reseed(3);
        const Chain trunk = chains_.front();
        const int n = static_cast<int>(static_cast<float>(habit_.stubs) * mixF(0.35f, 1.35f, life_.old) + 0.5f);
        for (int i = 0; i < n; ++i) {
            const bool thin = kind_ == TreeKind::Fir || kind_ == TreeKind::Pine;
            const float low = thin ? 1.2f * size_ : std::max(1.7f * size_, base_ * 0.55f);
            const float high = kind_ == TreeKind::Fir ? base_ + 2.5f * size_ : std::max(base_ * 1.25f, low + 0.5f);
            const float y = rng_.range(low, high);
            std::size_t at = 1;
            while (at + 1 < trunk.p.size() && trunk.p[at].y < y) ++at;
            const float a = rng_.next() * 2.0f * kPi;
            Vec3 d = unit(Vec3{std::cos(a), rng_.range(-0.15f, 0.7f), std::sin(a)});
            const float long_stub = (thin ? rng_.range(0.35f, 1.5f) : rng_.range(0.25f, 0.9f)) * size_;
            const float r = thin ? rng_.range(0.007f, 0.016f) * size_ : trunk.r[at] * rng_.range(0.13f, 0.26f);
            Chain c;
            c.order = 2;
            c.broken = true;
            Vec3 p = trunk.p[at];
            const float start = trunk.r[at] * 0.7f;
            p = p + d * start;
            for (int k = 0; k <= 4; ++k) {
                const float s = static_cast<float>(k) / 4.0f;
                c.p.push_back(p);
                c.r.push_back(r * mixF(1.0f, thin ? 0.35f : 0.62f, s));
                d = unit(d + rng_.sphere() * 0.22f + kUp * (thin ? -0.05f : 0.06f));
                p = p + d * (long_stub * 0.25f);
            }
            chains_.push_back(std::move(c));
        }
    }

    // ------------------------------------------------------------------
    // Luz dentro de la copa: cuanto cielo llega a cada sitio
    // ------------------------------------------------------------------
    static constexpr int kGrid = 28;
    std::array<float, kGrid * kGrid * kGrid> sky_{};
    Vec3 grid_low_{};
    Vec3 grid_cell_{1.0f, 1.0f, 1.0f};

    float coverOf(const Card& c) const { return c.bough != 0 ? habit_.bough_cover : habit_.twig_cover; }

    void shade() {
        if (cards_.empty()) {
            sky_.fill(1.0f);
            return;
        }
        Vec3 low{1e9f, 1e9f, 1e9f};
        Vec3 high{-1e9f, -1e9f, -1e9f};
        for (const Card& c : cards_) {
            const Vec3 p = c.base + c.dir * (c.size * 0.5f);
            low = {std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
            high = {std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
        }
        low = low - Vec3{0.3f, 0.3f, 0.3f};
        high = high + Vec3{0.3f, 0.3f, 0.3f};
        grid_low_ = low;
        grid_cell_ = (high - low) * (1.0f / static_cast<float>(kGrid));
        std::vector<float> leaf(sky_.size(), 0.0f);
        const float volume = grid_cell_.x * grid_cell_.y * grid_cell_.z;
        for (const Card& c : cards_) {
            // En tres sitios a lo largo: una rama grande no cabe en una celda.
            for (int k = 0; k < 3; ++k) {
                const Vec3 p = c.base + c.dir * (c.size * (0.25f + 0.28f * static_cast<float>(k)));
                leaf[cell(p)] += c.size * c.size * coverOf(c) / (3.0f * volume);
            }
        }
        constexpr int kRays = 13;
        std::array<Vec3, kRays> rays{};
        std::array<float, kRays> weight{};
        for (int i = 0; i < kRays; ++i) {
            const float y = 0.10f + 0.90f * (static_cast<float>(i) + 0.5f) / static_cast<float>(kRays);
            const float r = std::sqrt(1.0f - y * y);
            const float a = 2.39996f * static_cast<float>(i);
            rays[static_cast<std::size_t>(i)] = {r * std::cos(a), y, r * std::sin(a)};
            weight[static_cast<std::size_t>(i)] = 0.35f + 0.65f * y;
        }
        const float hop = std::max(std::min({grid_cell_.x, grid_cell_.y, grid_cell_.z}), 0.12f);
        for (int z = 0; z < kGrid; ++z) {
            for (int y = 0; y < kGrid; ++y) {
                for (int x = 0; x < kGrid; ++x) {
                    const Vec3 from = grid_low_ + Vec3{(static_cast<float>(x) + 0.5f) * grid_cell_.x, (static_cast<float>(y) + 0.5f) * grid_cell_.y,
                                                       (static_cast<float>(z) + 0.5f) * grid_cell_.z};
                    float sum = 0.0f;
                    float all = 0.0f;
                    for (std::size_t r = 0; r < rays.size(); ++r) {
                        float through = 0.0f;
                        for (float s = hop * 0.8f; s < 7.0f; s += hop * 1.25f) {
                            const Vec3 p = from + rays[r] * s;
                            if (!inside(p)) break;
                            through += leaf[cell(p)] * hop * 1.25f;
                            if (through > 5.0f) break;
                        }
                        sum += weight[r] * std::exp(-0.62f * through);
                        all += weight[r];
                    }
                    sky_[static_cast<std::size_t>((z * kGrid + y) * kGrid + x)] = sum / all;
                }
            }
        }
    }
    bool inside(const Vec3& p) const {
        const Vec3 q = p - grid_low_;
        return q.x >= 0.0f && q.y >= 0.0f && q.z >= 0.0f && q.x < grid_cell_.x * kGrid && q.y < grid_cell_.y * kGrid && q.z < grid_cell_.z * kGrid;
    }
    std::size_t cell(const Vec3& p) const {
        const Vec3 q = p - grid_low_;
        const auto at = [](float v, float c) { return std::clamp(static_cast<int>(v / c), 0, kGrid - 1); };
        return static_cast<std::size_t>((at(q.z, grid_cell_.z) * kGrid + at(q.y, grid_cell_.y)) * kGrid + at(q.x, grid_cell_.x));
    }
    // 1 al aire libre, ~0.2 en el fondo de la copa.
    float skyAt(const Vec3& p) const {
        if (!inside(p)) return 1.0f;
        const Vec3 q{(p.x - grid_low_.x) / grid_cell_.x - 0.5f, (p.y - grid_low_.y) / grid_cell_.y - 0.5f, (p.z - grid_low_.z) / grid_cell_.z - 0.5f};
        const auto low = [](float v) { return std::clamp(static_cast<int>(std::floor(v)), 0, kGrid - 2); };
        const int x = low(q.x);
        const int y = low(q.y);
        const int z = low(q.z);
        const float fx = clamp01(q.x - static_cast<float>(x));
        const float fy = clamp01(q.y - static_cast<float>(y));
        const float fz = clamp01(q.z - static_cast<float>(z));
        const auto v = [&](int i, int j, int k) { return sky_[static_cast<std::size_t>(((z + k) * kGrid + y + j) * kGrid + x + i)]; };
        const float a = mixF(mixF(v(0, 0, 0), v(1, 0, 0), fx), mixF(v(0, 1, 0), v(1, 1, 0), fx), fy);
        const float b = mixF(mixF(v(0, 0, 1), v(1, 0, 1), fx), mixF(v(0, 1, 1), v(1, 1, 1), fx), fy);
        return mixF(a, b, fz);
    }

    // ------------------------------------------------------------------
    // Mallas
    // ------------------------------------------------------------------
    float windAt(float y) const {
        const float t = clamp01(y / std::max(height_, 0.5f));
        return std::pow(t, 1.7f) * 0.8f;
    }

    // Los contrafuertes del pie: cuanto sale el tronco en cada rumbo.
    struct Foot {
        std::array<float, 10> angle{};
        std::array<float, 10> size{};
        int count = 0;
    };
    Foot foot_;

    float footAt(float theta) const {
        float s = 0.0f;
        for (int i = 0; i < foot_.count; ++i) {
            float d = std::fmod(theta - foot_.angle[static_cast<std::size_t>(i)] + 9.0f * kPi, 2.0f * kPi) - kPi;
            d /= 0.36f;
            s += foot_.size[static_cast<std::size_t>(i)] * std::exp(-d * d);
        }
        return s;
    }

    void wood() {
        const int level = detail();
        // Raices.
        reseed(4);
        foot_.count = 0;
        if (habit_.roots > 0) {
            const int n = std::clamp(habit_.roots + static_cast<int>(rng_.range(-1.0f, 1.99f)), 3, 10);
            const float turn = rng_.next() * 2.0f * kPi;
            for (int i = 0; i < n; ++i) {
                foot_.angle[static_cast<std::size_t>(i)] = turn + 2.0f * kPi * (static_cast<float>(i) + rng_.bell() * 0.18f) / static_cast<float>(n);
                foot_.size[static_cast<std::size_t>(i)] = rng_.range(0.55f, 1.2f);
            }
            foot_.count = n;
        }
        static constexpr std::array<float, 5> thin = {0.0f, 0.0062f, 0.012f, 0.030f, 0.10f};
        // (Las ramas del abeto van tapadas por sus agujas: de lejos, solo las gordas.)
        const float cut = thin[static_cast<std::size_t>(level)] * std::sqrt(std::max(size_, 0.3f)) *
                          (level == 3 && species_.kind == TreeKind::Fir ? 1.5f : 1.0f);
        const float second_cut = thin[1] * std::sqrt(std::max(size_, 0.3f));
        for (std::size_t i = 0; i < chains_.size(); ++i) {
            const Chain& c = chains_[i];
            if (c.p.size() < 2) continue;
            const float r = c.r[std::min<std::size_t>(1, c.r.size() - 1)];
            if (i > 0 && r < cut) continue;
            if (level == 4 && c.order > 1) continue;
            if (kind_ == TreeKind::Dead && level >= 2) {
                // Sin hojas que las tapen, las ramitas se recortan contra el cielo: de lejos no
                // bajan de medio pixel, que si no se quedan en una fila de puntos.
                static constexpr std::array<float, 5> least = {0.0f, 0.0f, 0.017f, 0.034f, 0.08f};
                Chain fat = c;
                for (float& q : fat.r) q = std::max(q, least[static_cast<std::size_t>(level)]);
                tube(fat, i == 0);
                continue;
            }
            tube(c, i == 0, i == 0 || r >= second_cut);
        }
        if (level <= 1 && !rays_ && foot_.count > 0) {
            for (int i = 0; i < foot_.count; ++i) {
                const float a = foot_.angle[static_cast<std::size_t>(i)];
                const float s = foot_.size[static_cast<std::size_t>(i)];
                if (s < 0.72f) continue;
                Chain c;
                c.root = true;
                c.order = 3;
                const Vec3 out{std::cos(a), 0.0f, std::sin(a)};
                const Vec3 side{-out.z, 0.0f, out.x};
                const float reach = trunk_ * rng_.range(2.0f, 3.6f) * s * mixF(0.7f, 1.2f, life_.old);
                const float swing = rng_.bell() * 0.55f;
                const float r0 = trunk_ * 0.27f * s;
                for (int k = 0; k <= 7; ++k) {
                    const float t = static_cast<float>(k) / 7.0f;
                    const float y = trunk_ * (0.30f * (1.0f - t) * (1.0f - t) - 0.10f - 0.42f * t + 0.07f * std::sin(t * 8.0f + a * 5.0f) * (1.0f - t));
                    c.p.push_back(out * (trunk_ * 0.55f + reach * t) + side * (swing * reach * t * t + 0.10f * trunk_ * std::sin(t * 7.0f + a * 3.0f)) + kUp * y);
                    c.r.push_back(r0 * (1.0f - 0.62f * t) * (1.0f + 0.14f * std::sin(t * 11.0f + a * 7.0f)));
                }
                tube(c, false);
            }
        }
        // Hojas.
        reseed(5);
        for (const Card& c : cards_) leaves(c);
    }

    void tube(const Chain& c, bool trunk, bool second = true) {
        const int level = detail();
        const float r1 = c.r[std::min<std::size_t>(1, c.r.size() - 1)];
        const float r_mean = trunk ? trunk_ : r1;
        static constexpr std::array<float, 5> kSide = {0.085f, 0.13f, 0.19f, 0.40f, 1.2f};
        static constexpr std::array<int, 5> kMost = {30, 18, 12, 8, 5};
        static constexpr std::array<int, 5> kTrunk = {22, 16, 11, 7, 4};
        int sides = std::clamp(static_cast<int>(2.0f * kPi * r_mean / kSide[static_cast<std::size_t>(level)] + 0.5f), 3, kMost[static_cast<std::size_t>(level)]);
        if (level == 0 && r_mean > 0.012f) sides = std::max(sides, 5);
        if (level == 0 && sides > 4) sides += sides & 1;  // el nivel 1 usa uno de cada dos
        if (trunk) sides = std::max(sides, kTrunk[static_cast<std::size_t>(level)]);

        // Los nudos que se usan: todos de cerca; de lejos, uno de cada varios.
        std::vector<Vec3> p;
        std::vector<float> r;
        const std::size_t n = c.p.size();
        if (trunk && level <= 2) {
            // El pie necesita mas anillos que el resto.
            for (std::size_t i = 0; i + 1 < n; ++i) {
                const bool low = c.p[i].y < 1.8f * trunk_ + 0.4f;
                const int cuts = low ? (level == 0 ? 4 : 2) : 1;
                for (int k = 0; k < cuts; ++k) {
                    const float t = static_cast<float>(k) / static_cast<float>(cuts);
                    p.push_back(mixV(c.p[i], c.p[i + 1], t));
                    r.push_back(mixF(c.r[i], c.r[i + 1], t));
                }
            }
            p.push_back(c.p.back());
            r.push_back(c.r.back());
        } else {
            const std::size_t stride = level <= 2 ? (level > 0 && c.order > (level == 1 ? 1 : 0) ? 2 : 1) : level == 3 ? 3 : 7;
            for (std::size_t i = 0; i < n; i += stride) {
                p.push_back(c.p[i]);
                r.push_back(c.r[i]);
            }
            if ((n - 1) % stride != 0) {
                p.push_back(c.p.back());
                r.push_back(c.r.back());
            }
        }
        const std::size_t rows = p.size();
        const float tile = habit_.tile_w * std::sqrt(std::clamp(size_, 0.4f, 1.6f));
        const int repeats = std::max(1, static_cast<int>(2.0f * kPi * r_mean / tile + 0.5f));
        const float r_tile = static_cast<float>(repeats) * tile / (2.0f * kPi);
        const float shrink = rays_ ? 0.84f : 1.0f;

        Vec3 t0 = unit(p[1] - p[0]);
        Vec3 a = unit(core::cross(t0, std::abs(t0.y) > 0.9f ? Vec3{1.0f, 0.0f, 0.0f} : kUp));
        const auto first = static_cast<std::uint32_t>(mesh_.vertices.size());
        float v = c.phase * 3.7f;
        const Limb* limb = c.limb >= 0 && c.limb < static_cast<int>(limbs_.size()) ? &limbs_[static_cast<std::size_t>(c.limb)] : nullptr;
        const Vec3 pivot = limb != nullptr ? limb->pivot : p[0];
        const float flex = limb != nullptr ? limb->flex : 0.0f;
        const float phase = limb != nullptr ? limb->phase : 0.0f;
        const Vec3 bark = species_.bark_color;
        for (std::size_t i = 0; i < rows; ++i) {
            const Vec3 t = unit(p[std::min(i + 1, rows - 1)] - p[i == 0 ? 0 : i - 1]);
            a = unit(a - t * core::dot(a, t), core::cross(t, Vec3{0.3f, 0.2f, 0.9f}));
            const Vec3 b = core::cross(t, a);
            if (i > 0) {
                const float ds = core::length(p[i] - p[i - 1]);
                v += ds / (habit_.tile_h * std::sqrt(std::clamp(size_, 0.4f, 1.6f)) * std::clamp(r[i] / r_tile, 0.35f, 1.4f));
            }
            const float slope = i + 1 < rows && i > 0 ? (r[i - 1] - r[i + 1]) / std::max(core::length(p[i + 1] - p[i - 1]), 1e-3f) : 0.0f;
            const float low = std::max(p[i].y, -0.6f * trunk_);
            const float flare = trunk ? habit_.flare * std::exp(-std::max(low, 0.0f) / (0.62f * trunk_ + 0.12f)) * mixF(0.7f, 1.2f, life_.old) : 0.0f;
            const float sky = c.root ? 1.0f : mixF(0.30f, 1.0f, std::pow(skyAt(p[i]), 0.8f));
            for (int k = 0; k <= sides; ++k) {
                const float theta = 2.0f * kPi * static_cast<float>(k % sides) / static_cast<float>(sides);
                const Vec3 radial = a * std::cos(theta) + b * std::sin(theta);
                float rr = r[i];
                float hollow = 1.0f;
                if (trunk && level <= 3) {
                    const float world = std::atan2(radial.z, radial.x);
                    const float ridge = foot_.count > 0 ? footAt(world) : 0.4f;
                    // Raices que nacen del tronco, surcos suaves mas arriba y bultos.
                    rr *= 1.0f + flare * (0.18f + 1.05f * ridge);
                    const float folds = 0.050f * mixF(0.6f, 1.3f, life_.old) * std::sin(world * 5.0f + p[i].y * 0.45f + static_cast<float>(individual_)) +
                                        0.035f * std::sin(world * 3.0f - p[i].y * 0.8f + 1.3f);
                    if (kind_ != TreeKind::Birch && kind_ != TreeKind::Fir) rr *= 1.0f + folds * (kind_ == TreeKind::Olive ? 2.6f : 1.0f);
                    hollow = mixF(1.0f, mixF(0.55f, 1.0f, clamp01(ridge * 1.4f)), clamp01(flare * 1.5f));
                } else if (!trunk && c.order <= 2) {
                    rr *= 1.0f + 0.05f * std::sin(theta * 2.0f + static_cast<float>(i) * 0.9f + c.phase * 20.0f);
                }
                rr *= shrink;
                Vec3 q = p[i] + radial * rr;
                if (c.broken && i + 1 == rows && r[i] > 0.02f * size_ && level <= 2) {
                    // Donde se rompio, astillas: el borde sube y baja.
                    const float jag = wave(static_cast<float>(k % sides) * 2.3f + c.phase * 40.0f, 77U);
                    q = q + t * (r[i] * (0.9f + 1.9f * jag));
                }
                const Vec3 nrm = unit(radial + t * slope);
                float ao = hollow * sky;
                if (!trunk && !c.root) ao *= mixF(0.55f, 1.0f, smoothF(0.0f, 0.8f, static_cast<float>(i)));
                ao *= mixF(0.42f, 1.0f, smoothF(-0.12f, 0.55f * std::max(trunk_, 0.25f) + 0.1f, q.y));
                const float upward = clamp01(nrm.y * 0.8f + 0.12f);
                const float ground = std::exp(-std::max(q.y, 0.0f) / (1.5f * size_));
                float extra = habit_.moss * mixF(0.65f, 1.25f, life_.old) * clamp01(upward * 0.7f + ground * 0.85f) * (c.order >= 3 && !c.root ? 0.35f : 1.0f);
                if (habit_.bark == kTreeSurfaceBirchBark) {
                    extra = trunk || c.root ? 1.0f - smoothF(0.15f, 0.085f * height_ + 0.4f, q.y + 0.5f * wave(world_angle(radial) * 1.9f + 7.0f, 5U)) : 0.0f;
                }
                if (habit_.bark == kTreeSurfaceDeadWood) {
                    // Cuanta corteza le queda (foliage.frag): en el pie, mucha; arriba, a trozos.
                    extra = clamp01(mixF(trunk ? 0.46f : 0.38f, 0.66f, ground) + (life_.old - 0.5f) * -0.10f + 0.05f * wave(p[i].y * 0.9f + c.phase * 9.0f, 91U));
                }
                float young = 0.0f;
                if (!c.root && !c.broken && !trunk) young = 1.0f - smoothF(0.010f * size_, 0.05f * size_, r[i]);
                if (habit_.bark == kTreeSurfacePineBark && !c.root) {
                    // Abajo, la corteza vieja, gruesa y parda; de media altura arriba y en las
                    // ramas, la fina y anaranjada. El cambio va por corros, no por una raya.
                    const float turn = q.y / height_ + 0.05f * wave(q.y * 1.3f + world_angle(radial) * 1.6f, 33U);
                    young = std::max(young, trunk ? smoothF(0.42f, 0.74f, turn) : c.broken ? 0.25f : 0.35f + 0.55f * smoothF(0.36f, 0.60f, turn));
                }
                const Vec3 tone = c.broken && kind_ != TreeKind::Dead ? mixV(bark, Vec3{0.92f, 0.95f, 1.0f}, 0.4f) : bark;
                mesh_.vertices.push_back({q.x, q.y, q.z, nrm.x, nrm.y, nrm.z, pack4(tone.x * 0.5f, tone.y * 0.5f, tone.z * 0.5f, ao),
                                          c.root ? 0.0f : windAt(p[i].y), static_cast<float>(k) / static_cast<float>(sides) * static_cast<float>(repeats), v,
                                          static_cast<float>(kTreeLayerRealBark + habit_.bark * kTreeSurfaceStride), 0.0f, pivot.x, pivot.y, pivot.z,
                                          pack4(phase, flex * 0.6f, young, extra)});
            }
        }
        const auto row = static_cast<std::uint32_t>(sides + 1);
        for (std::uint32_t i = 0; i + 1 < rows; ++i) {
            for (std::uint32_t k = 0; k < static_cast<std::uint32_t>(sides); ++k) {
                const std::uint32_t p0 = first + i * row + k;
                const std::uint32_t p1 = p0 + row;
                mesh_.indices.insert(mesh_.indices.end(), {p0, p1, p0 + 1, p0 + 1, p1, p1 + 1});
            }
        }
        if (level == 0 && second) {
            const std::uint32_t around = sides > 4 ? 2 : 1;
            const auto last = static_cast<std::uint32_t>(rows - 1);
            for (std::uint32_t i = 0; i < last;) {
                const std::uint32_t next = std::min(i + (trunk ? 1U : 2U), last);
                for (std::uint32_t k = 0; k < static_cast<std::uint32_t>(sides); k += around) {
                    const std::uint32_t p0 = first + i * row + k;
                    const std::uint32_t p1 = first + next * row + k;
                    second_.insert(second_.end(), {p0, p1, p0 + around, p0 + around, p1, p1 + around});
                }
                i = next;
            }
        }
        // La punta (y lo roto), tapada.
        if (r.back() > 0.012f * size_ && level <= 2) {
            const Vec3 d = unit(p[rows - 1] - p[rows - 2]);
            TreeVertex cap = mesh_.vertices[first + static_cast<std::uint32_t>(rows - 1) * row];
            const Vec3 tip = p[rows - 1] + d * (r.back() * (c.broken ? 0.7f : 0.3f));
            cap.px = tip.x;
            cap.py = tip.y;
            cap.pz = tip.z;
            cap.nx = d.x;
            cap.ny = d.y;
            cap.nz = d.z;
            cap.v += 0.04f;
            const auto center = static_cast<std::uint32_t>(mesh_.vertices.size());
            mesh_.vertices.push_back(cap);
            const std::uint32_t last = first + static_cast<std::uint32_t>(rows - 1) * row;
            for (std::uint32_t k = 0; k < static_cast<std::uint32_t>(sides); ++k) mesh_.indices.insert(mesh_.indices.end(), {last + k, center, last + k + 1});
        }
    }
    static float world_angle(const Vec3& v) { return std::atan2(v.z, v.x); }

    // Tarjeta con un dibujo de la capa de hojas: `rows` tramos que caen por su peso y,
    // con `fold`, doblada en V por el nervio (se ve tambien de lado).
    void leaves(const Card& c) {
        const int level = detail();
        // Se doblan las que se pueden mirar desde abajo a dos pasos; las altas, planas.
        const bool close = level == 0 && c.base.y < 6.5f;
        const int rows = close || (level <= 2 && kind_ == TreeKind::Willow) || (level == 2 && c.fold > 0.0f) ? 2 : 1;
        const int cols = c.fold > 0.0f && level <= 3 ? 2 : 1;
        // De lejos manda la forma de la copa: con la cara de cada tarjeta, cada una sale
        // de un tono y la copa parece hecha de hojas enormes.
        static constexpr std::array<float, 5> kFlat = {0.32f, 0.28f, 0.22f, 0.18f, 0.18f};
        const float flat = kFlat[static_cast<std::size_t>(level)];
        const Vec3 side0 = unit(core::cross(c.face, c.dir), Vec3{1.0f, 0.0f, 0.0f});
        const Limb* limb = c.limb >= 0 && c.limb < static_cast<int>(limbs_.size()) ? &limbs_[static_cast<std::size_t>(c.limb)] : nullptr;
        const Vec3 pivot = limb != nullptr ? limb->pivot : c.base;
        const float flex = limb != nullptr ? limb->flex : 0.0f;
        const float phase = limb != nullptr ? limb->phase : 0.0f;
        const float random = rng_.next();
        const bool left = rng_.next() < 0.5f;
        const int which = level >= 3 && c.bough != 0 ? denseBough(kind_).which : left ? 0 : 1;
        const bool mirror = rng_.next() < 0.5f;
        constexpr float kInset = 0.004f;
        const float u0 = 0.5f * static_cast<float>(which) + kInset;
        const float v0 = 0.5f * static_cast<float>(c.bough) + kInset;
        constexpr float kSpan = 0.5f - 2.0f * kInset;
        // El color de cada una: las tiernas, mas claras y amarillas; las viejas, mas oscuras y azuladas.
        const float t = c.tint * (level <= 1 ? 0.7f : 0.5f);
        Vec3 tint{species_.leaf_color.x * (1.0f + 0.16f * t), species_.leaf_color.y * (1.0f + 0.10f * t), species_.leaf_color.z * (1.0f - 0.02f * t)};
        tint = Vec3{tint.x * life_.tone.x, tint.y * life_.tone.y, tint.z * life_.tone.z};
        // Y cada rama, su verde: un 6 % mas clara o mas oscura, mas amarilla o mas fria.
        const float limb_light = 1.0f + 0.065f * wave(static_cast<float>(c.limb) * 3.71f + 0.5f, 41U + static_cast<std::uint32_t>(individual_));
        const float limb_warm = 0.035f * wave(static_cast<float>(c.limb) * 5.13f + 0.5f, 59U + static_cast<std::uint32_t>(individual_));
        tint = Vec3{tint.x * limb_light * (1.0f + limb_warm), tint.y * limb_light, tint.z * limb_light * (1.0f - limb_warm)};
        if (c.dry > 0.0f) tint = Vec3{1.18f, 0.84f, 0.74f} * (0.78f + 0.25f * random);
        // La normal de la copa: la del lobulo y la del arbol. Con ella la luz pinta bultos.
        const Vec3 middle = c.base + c.dir * (c.size * 0.55f);
        const Lobe* lobe = lobeOf(middle);
        Vec3 crown = unit(middle - crown_center_ + kUp * 0.4f);
        if (lobe != nullptr) {
            const Vec3 r = lobe->radius;
            const Vec3 q = middle - lobe->center;
            crown = unit(unit(Vec3{q.x / r.x, q.y / r.y, q.z / r.z}) * 0.70f + unit(middle - crown_center_) * 0.30f + kUp * 0.12f);
        }
        if (kind_ == TreeKind::Fir || kind_ == TreeKind::Cypress) {
            const Vec3 q = middle - axis(middle.y);
            crown = unit(unit(Vec3{q.x, 0.0f, q.z}, kUp) * 0.85f + kUp * (kind_ == TreeKind::Fir ? 0.55f : 0.18f) + rng_.sphere() * 0.22f);
        } else {
            crown = unit(crown + rng_.sphere() * (level <= 1 ? 0.18f : 0.13f));
        }
        const auto first = static_cast<std::uint32_t>(mesh_.vertices.size());
        Vec3 p = c.base;
        Vec3 d = c.dir;
        const float sink = c.bend / static_cast<float>(rows);
        for (int i = 0; i <= rows; ++i) {
            const float s = static_cast<float>(i) / static_cast<float>(rows);
            const Vec3 face = unit(core::cross(d, side0), c.face);
            const float sky = mixF(0.22f, 1.0f, std::pow(skyAt(p), 0.85f));
            for (int k = 0; k <= cols; ++k) {
                const float x = static_cast<float>(k) / static_cast<float>(cols) - 0.5f;
                Vec3 q = p + side0 * (x * c.size * std::cos(c.fold));
                if (cols == 2) q = q - face * (std::abs(x) * c.size * std::sin(c.fold));
                Vec3 own = face;
                if (cols == 2) own = unit(face + side0 * (x * 2.0f * std::sin(c.fold)));
                const Vec3 nrm = unit(own * flat + crown * (1.0f - flat), crown);
                const float u = u0 + kSpan * (mirror ? 0.5f - x : 0.5f + x);
                mesh_.vertices.push_back({q.x, q.y, q.z, nrm.x, nrm.y, nrm.z, pack4(tint.x * 0.5f, tint.y * 0.5f, tint.z * 0.5f, sky), windAt(q.y), u, v0 + kSpan * (1.0f - s),
                                          static_cast<float>(kTreeLayerRealLeaf + habit_.leaf * kTreeSurfaceStride), 0.06f + 0.94f * s, pivot.x, pivot.y, pivot.z,
                                          pack4(phase, flex * 0.6f, random, c.light * (c.dry > 0.0f ? 0.5f : 1.0f))});
            }
            if (i < rows) {
                p = p + d * (c.size / static_cast<float>(rows));
                d = unit(d - kUp * sink, d);
            }
        }
        const auto row = static_cast<std::uint32_t>(cols + 1);
        for (std::uint32_t i = 0; i < static_cast<std::uint32_t>(rows); ++i) {
            for (std::uint32_t k = 0; k < static_cast<std::uint32_t>(cols); ++k) {
                const std::uint32_t p0 = first + i * row + k;
                const std::uint32_t p1 = p0 + row;
                mesh_.indices.insert(mesh_.indices.end(), {p0, p0 + 1, p1, p0 + 1, p1 + 1, p1});
            }
        }
        if (level == 0) {
            // En el nivel 1, planas (menos los cordones del sauce, que cuelgan curvos).
            const auto hop = kind_ == TreeKind::Willow ? 1U : static_cast<std::uint32_t>(rows);
            for (std::uint32_t i = 0; i < static_cast<std::uint32_t>(rows); i += hop) {
                for (std::uint32_t k = 0; k < static_cast<std::uint32_t>(cols); ++k) {
                    const std::uint32_t p0 = first + i * row + k;
                    const std::uint32_t p1 = p0 + hop * row;
                    second_.insert(second_.end(), {p0, p0 + 1, p1, p0 + 1, p1 + 1, p1});
                }
            }
        }
    }

    // La palmera: estipe con sus anillos, un penacho de frondas en arco y las secas colgando.
    void palm() {
        const int level = detail();
        Chain trunk;
        const float long_trunk = height_ * 0.86f;
        const int rings = 18;
        const float a0 = static_cast<float>(individual_) * 2.4f + 0.7f;
        const float lean = life_.lean * 1.6f + 0.035f;
        const auto at = [&](float y) {
            const float t = clamp01(y / long_trunk);
            const float x = lean * long_trunk * (t * t * 1.4f + 0.2f * t) + 0.10f * size_ * std::sin(t * 5.0f + a0);
            return Vec3{std::cos(a0) * x, y, std::sin(a0) * x};
        };
        for (int i = 0; i <= rings; ++i) {
            const float y = mixF(-0.6f, long_trunk, static_cast<float>(i) / static_cast<float>(rings));
            trunk.p.push_back(at(y));
            const float t = clamp01(y / long_trunk);
            trunk.r.push_back(trunk_ * (1.05f - 0.26f * t + 0.22f * std::exp(-t * 14.0f)) * (t > 0.95f ? 1.12f : 1.0f));
        }
        crown_center_ = at(long_trunk);
        sky_.fill(1.0f);
        grid_low_ = {1e6f, 1e6f, 1e6f};
        chains_.push_back(std::move(trunk));
        cards_.clear();
        wood();
        const int live = static_cast<int>(static_cast<float>(level == 4 ? 21 : 30) * leafy_ * mixF(0.8f, 1.1f, life_.leaves));
        const int dead = static_cast<int>((mixF(3.0f, 13.0f, life_.old) + life_.dry * 10.0f) * (level == 4 ? 0.4f : 1.0f));
        const float reach = 3.1f * std::sqrt(std::max(size_, 0.4f)) * species_.leaf_size;
        for (int i = 0; i < live + dead; ++i) {
            const bool brown = i >= live;
            const float s = brown ? 1.0f : (static_cast<float>(i) + 0.5f) / static_cast<float>(live);
            const float a = 2.39996f * static_cast<float>(i) + rng_.bell() * 0.12f;
            const Vec3 out{std::cos(a), 0.0f, std::sin(a)};
            // Las nuevas, de pie; las viejas, tumbadas; las secas, colgando.
            const float up = brown ? rng_.range(-0.95f, -0.55f) : mixF(1.45f, -0.22f, std::pow(s, 0.8f)) + rng_.bell() * 0.07f;
            const float bend = brown ? 0.9f : mixF(0.55f, 1.55f, s) + rng_.bell() * 0.12f;
            frond(crown_center_ + out * (trunk_ * 0.35f) + kUp * (brown ? -0.10f : 0.22f * (1.0f - s)) * size_, out, up, bend, reach * (brown ? 0.82f : mixF(0.72f, 1.06f, std::sin(kPi * mixF(0.15f, 0.85f, s)))),
                  brown, mixF(1.0f, 0.55f, s));
        }
    }

    void frond(const Vec3& base, const Vec3& out, float up, float bend, float reach, bool brown, float sky) {
        const int level = detail();
        static constexpr std::array<int, 5> kRows = {11, 9, 7, 4, 3};
        const int rows = kRows[static_cast<std::size_t>(level)];
        const int cols = level <= 3 ? 2 : 1;
        const Vec3 side{-out.z, 0.0f, out.x};
        const float width = reach * (level == 4 ? 0.68f : 0.5f);
        const float random = rng_.next();
        const float twist = rng_.bell() * 0.35f;
        const float kInset = 0.004f;
        const float u0 = brown ? 0.5f : 0.0f;
        const float tone = 1.0f + rng_.bell() * 0.12f;
        const Vec3 tint = species_.leaf_color * tone;
        const auto first = static_cast<std::uint32_t>(mesh_.vertices.size());
        Vec3 p = base;
        for (int i = 0; i <= rows; ++i) {
            const float s = static_cast<float>(i) / static_cast<float>(rows);
            const float angle = up - bend * std::pow(s, 1.35f);
            const Vec3 d = unit(out * std::cos(angle) + kUp * std::sin(angle));
            const Vec3 across = unit(side + core::cross(d, side) * (twist * s));
            const Vec3 face = unit(core::cross(d, across) * -1.0f);
            const Vec3 above = core::dot(face, kUp) >= 0.0f || std::abs(d.y) > 0.8f ? face : face * -1.0f;
            const float fold = brown ? 0.9f : mixF(0.55f, 0.30f, s);
            for (int k = 0; k <= cols; ++k) {
                const float x = static_cast<float>(k) / static_cast<float>(cols) - 0.5f;
                Vec3 q = p + across * (x * width * std::cos(fold));
                if (cols == 2) q = q + above * (std::abs(x) * width * std::sin(fold) * (brown ? -1.0f : 1.0f));
                const Vec3 own = cols == 2 ? unit(above - across * (x * 2.0f * std::sin(fold))) : above;
                const Vec3 crown = unit(q - crown_center_ + kUp * 0.8f);
                const Vec3 nrm = unit(own * 0.4f + crown * 0.6f, kUp);
                mesh_.vertices.push_back({q.x, q.y, q.z, nrm.x, nrm.y, nrm.z,
                                          pack4(tint.x * 0.5f, tint.y * 0.5f, tint.z * 0.5f, mixF(sky * 0.55f, 1.0f, smoothF(0.0f, 0.45f, s)) * (brown ? 0.75f : 1.0f)), windAt(q.y),
                                          u0 + kInset + (0.5f - 2.0f * kInset) * (0.5f + x), kInset + (1.0f - 2.0f * kInset) * (1.0f - s),
                                          static_cast<float>(kTreeLayerRealLeaf + habit_.leaf * kTreeSurfaceStride), 0.03f + 0.45f * s, crown_center_.x, crown_center_.y, crown_center_.z,
                                          pack4(random, 0.55f, random, habit_.light * (brown ? 0.4f : 1.0f))});
            }
            p = p + d * (reach / static_cast<float>(rows));
        }
        const auto row = static_cast<std::uint32_t>(cols + 1);
        for (std::uint32_t i = 0; i < static_cast<std::uint32_t>(rows); ++i) {
            for (std::uint32_t k = 0; k < static_cast<std::uint32_t>(cols); ++k) {
                const std::uint32_t p0 = first + i * row + k;
                const std::uint32_t p1 = p0 + row;
                mesh_.indices.insert(mesh_.indices.end(), {p0, p0 + 1, p1, p0 + 1, p1 + 1, p1});
            }
        }
    }

    void finish() {
        float low = 1e9f;
        float high = -1e9f;
        for (const TreeVertex& v : mesh_.vertices) {
            low = std::min(low, v.py);
            high = std::max(high, v.py);
        }
        if (mesh_.vertices.empty()) return;
        mesh_.height = high;
        mesh_.center_y = 0.5f * (low + high);
        float far = 0.0f;
        for (const TreeVertex& v : mesh_.vertices) {
            const float y = v.py - mesh_.center_y;
            far = std::max(far, v.px * v.px + y * y + v.pz * v.pz);
        }
        mesh_.radius = std::sqrt(far);
    }
};

}  // namespace

TreeMeshData buildRealisticTree(const TreeSpecies& species, int individual, int lod) {
    Builder builder(species, individual);
    builder.skeleton();
    lod = std::clamp(lod, 0, kTreeRealLevels - 1);
    TreeMeshData mesh = builder.level(lod == 1 ? 0 : lod, false);
    if (lod == 1) mesh.indices = builder.takeSecond();
    return mesh;
}

TreeMeshData buildRealisticTreeRays(const TreeSpecies& species, int individual) {
    Builder builder(species, individual);
    builder.skeleton();
    return builder.level(3, true);
}

TreeFamily buildRealisticFamily(const TreeSpecies& species, int individual) {
    TreeFamily out;
    Builder builder(species, individual);
    builder.skeleton();
    out.levels[0] = builder.level(0, false);
    out.levels[1].indices = builder.takeSecond();
    out.levels[1].height = out.levels[0].height;
    out.levels[1].center_y = out.levels[0].center_y;
    out.levels[1].radius = out.levels[0].radius;
    for (int lod = 2; lod < kTreeRealLevels; ++lod) out.levels[static_cast<std::size_t>(lod)] = builder.level(lod, false);
    out.rays = builder.level(3, true);
    return out;
}

}  // namespace cramion::asset
