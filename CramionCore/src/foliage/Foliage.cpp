#include "CramionCore/foliage/Foliage.h"

#include "CramionCore/ecs/World.h"
#include "CramionCore/jobs/JobSystem.h"
#include "CramionCore/terrain/TerrainTools.h"

#include <CramionFX/asset/PlantGenerator.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <string>

namespace cramion::foliage {

namespace {

// splitmix64: numero al azar estable por celda (el mismo bosque siempre).
std::uint64_t mix(std::uint64_t x) {
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

// Altura 0..1 de un snapshot en uv (0..1), bilineal: lo mismo que
// TerrainData::sample pero sobre datos inmutables (seguro en otro hilo).
float sampleSnapshot(const terrain::TerrainSnapshot& s, float u, float v) {
    if (!s.heights || s.resolution < 2 || s.heights->size() < static_cast<std::size_t>(s.resolution) * s.resolution) {
        return 0.0f;
    }
    const std::vector<float>& h = *s.heights;
    const std::uint32_t res = s.resolution;
    const float n = static_cast<float>(res - 1);
    const float x = std::clamp(u, 0.0f, 1.0f) * n;
    const float y = std::clamp(v, 0.0f, 1.0f) * n;
    const auto x0 = static_cast<std::uint32_t>(std::min(std::floor(x), n - 1.0f));
    const auto y0 = static_cast<std::uint32_t>(std::min(std::floor(y), n - 1.0f));
    const float tx = x - static_cast<float>(x0);
    const float ty = y - static_cast<float>(y0);
    const auto at = [&](std::uint32_t px, std::uint32_t py) { return h[static_cast<std::size_t>(py) * res + px]; };
    const float a = at(x0, y0) + (at(x0 + 1, y0) - at(x0, y0)) * tx;
    const float b = at(x0, y0 + 1) + (at(x0 + 1, y0 + 1) - at(x0, y0 + 1)) * tx;
    return a + (b - a) * ty;
}

// Altura en el mundo bajo (x, z): del snapshot si lo hay, si no de los datos.
float groundHeightAt(const FoliageGround& g, float x, float z) {
    if (g.snapshot) {
        const float size = std::max(g.terrain.size, 1.0f);
        return g.origin.y + sampleSnapshot(*g.snapshot, (x - g.origin.x) / size, (z - g.origin.z) / size) * g.terrain.height;
    }
    return terrain::heightAt(*g.data, g.terrain, g.origin, x, z);
}

// Si (x, z) cae en un agujero del terreno (alli no se planta nada).
bool groundHoleAt(const FoliageGround& g, float x, float z) {
    const float size = std::max(g.terrain.size, 1.0f);
    const float u = (x - g.origin.x) / size;
    const float v = (z - g.origin.z) / size;
    return g.snapshot ? g.snapshot->holeAt(u, v) : g.data->holeAt(u, v);
}

core::Vec3 groundNormalAt(const FoliageGround& g, float x, float z) {
    if (!g.snapshot) return terrain::normalAt(*g.data, g.terrain, g.origin, x, z);
    const float e = g.terrain.size / static_cast<float>(std::max<std::uint32_t>(g.snapshot->resolution - 1, 1));
    const float hl = groundHeightAt(g, x - e, z);
    const float hr = groundHeightAt(g, x + e, z);
    const float hd = groundHeightAt(g, x, z - e);
    const float hu = groundHeightAt(g, x, z + e);
    return core::normalize(core::Vec3{hl - hr, 2.0f * e, hd - hu});
}

struct Random {
    std::uint64_t state;
    float next() {
        state = mix(state);
        return static_cast<float>(state >> 40) / static_cast<float>(1ull << 24);
    }
};

}  // namespace

void Foliage::reflect(ecs::PropertyVisitor& v) {
    v.field({"area", "Area (m)", "Lado del cuadrado sembrado, centrado en el objeto"}, area,
            ecs::FloatRange{10.0f, 64000.0f, 10.0f, "%.0f m"});
    v.field({"density", "Densidad", "Arboles por hectarea (100 x 100 m). 60 = bosque; 300 = muy denso"}, density,
            ecs::FloatRange{0.1f, 2000.0f, 1.0f, "%.1f / ha"});
    v.field({"seed", "Semilla", "Otra semilla, otro bosque (la misma, el mismo)"}, seed, 0, 1000000);
    v.field({"pine", "Peso especie 1", "Cuanto de la mezcla es la especie 1 (por defecto pinos)"}, pine,
            ecs::FloatRange{0.0f, 1.0f, 0.01f, "%.2f"});
    v.field({"oak", "Peso especie 2", "Cuanto de la mezcla es la especie 2 (por defecto robles)"}, oak,
            ecs::FloatRange{0.0f, 1.0f, 0.01f, "%.2f"});
    v.field({"birch", "Peso especie 3", "Cuanto de la mezcla es la especie 3 (por defecto abedules)"}, birch,
            ecs::FloatRange{0.0f, 1.0f, 0.01f, "%.2f"});
    v.field({"min_scale", "Escala minima"}, min_scale, ecs::FloatRange{0.25f, 4.0f, 0.01f, "%.2f"});
    v.field({"max_scale", "Escala maxima"}, max_scale, ecs::FloatRange{0.25f, 4.0f, 0.01f, "%.2f"});
    v.field({"on_terrain", "Sobre el terreno", "Apoyarlos en el terreno de debajo (si no, a la altura del objeto)"},
            on_terrain);
    v.field({"min_height", "Altura minima", "No por debajo de esta altura del mundo (el mar, la playa)"}, min_height,
            ecs::FloatRange{-10000.0f, 10000.0f, 0.1f, "%.1f m"});
    v.field({"max_height", "Altura maxima", "No por encima (cumbres sin arboles)"}, max_height,
            ecs::FloatRange{-10000.0f, 100000.0f, 1.0f, "%.0f m"});
    v.field({"max_slope", "Pendiente maxima"}, max_slope, ecs::FloatRange{0.0f, 90.0f, 0.5f, "%.0f°"});
    ecs::listField(v, {"clearings", "Claros", "Zonas sin arboles: poblados, caminos, el punto de partida"}, clearings,
                   [](FoliageClearing& c, ecs::PropertyVisitor& item) {
                       item.field({"center", "Centro", "En el mundo (solo cuentan x y z)"}, c.center, ecs::Vec3Kind::Position);
                       item.field({"radius", "Radio"}, c.radius, ecs::FloatRange{0.0f, 10000.0f, 0.5f, "%.1f m"});
                   });
    v.field({"max_instances", "Maximo de arboles", "Tope de seguridad (memoria de la GPU: ~40 bytes por arbol)"},
            max_instances, 1, static_cast<int>(gfx::FoliagePass::kMaxInstances));
    v.field({"lod1_distance", "Detalle medio desde", "Distancia (m) a la que pasan a la malla media"}, lod1_distance,
            ecs::FloatRange{5.0f, 5000.0f, 1.0f, "%.0f m"});
    v.field({"lod2_distance", "Detalle bajo desde", "Distancia (m) a la que pasan a la malla lejana"}, lod2_distance,
            ecs::FloatRange{10.0f, 20000.0f, 5.0f, "%.0f m"});
    v.field({"max_distance", "Distancia maxima", "Mas lejos no se dibujan"}, max_distance,
            ecs::FloatRange{50.0f, 50000.0f, 10.0f, "%.0f m"});
    v.field({"shadow_distance", "Sombras hasta", "Los arboles mas cerca que esto proyectan sombra. Con las sombras lejanas del sol, todos los que lo tapan"}, shadow_distance,
            ecs::FloatRange{0.0f, 2000.0f, 1.0f, "%.0f m"});
    v.field({"cast_shadows", "Proyectan sombra"}, cast_shadows);
    v.field({"wind", "Viento", "Cuanto se mecen las copas (0 = quietos)"}, wind, ecs::FloatRange{0.0f, 5.0f, 0.01f, "%.2f"});
    if (v.wantsAllFields() || v.beginGroup("Especies (arboles procedurales)", true)) {
        static const std::array<const char*, asset::kTreeKindCount> kKinds = [] {
            std::array<const char*, asset::kTreeKindCount> names{};
            for (int i = 0; i < asset::kTreeKindCount; ++i) {
                names[static_cast<std::size_t>(i)] = asset::treeKindName(static_cast<asset::TreeKind>(i));
            }
            return names;
        }();
        static constexpr const char* kLooks[] = {"Realista", "Clasico"};
        v.enumeration({"tree_look", "Aspecto",
                       "Realista: hojas y cortezas de foto, el porte de cada especie y arboles distintos. Clasico: los de antes "
                       "(una para toda la vegetacion: la del bosque que manda)"},
                      look, kLooks);
        if (v.wantsAllFields() || look == 0) {
            v.field({"tree_variety", "Variedad",
                     "Cuantos arboles distintos hay de cada especie: jovenes, viejos, inclinados, medio secos (1 = todos iguales)"},
                    variety, 1, asset::kTreeIndividuals);
            v.field({"dryness", "Sequedad",
                     "Cuanto amarillean las hojas: 0 verdes, 0.5 de tierra seca, 1 agostadas. Cada bosque tiene la suya"},
                    dryness, ecs::FloatRange{0.0f, 1.0f, 0.01f, "%.2f"});
        }
        v.enumeration({"species1", "Especie 1", "Tipo de arbol del peso 1"}, species1, kKinds);
        v.field({"species1_on", "Plantar la 1", "Apagada, sus arboles no salen y los demas siguen donde estaban"}, species1_on);
        v.enumeration({"species2", "Especie 2", "Tipo de arbol del peso 2"}, species2, kKinds);
        v.field({"species2_on", "Plantar la 2", "Apagada, sus arboles no salen y los demas siguen donde estaban"}, species2_on);
        v.enumeration({"species3", "Especie 3", "Tipo de arbol del peso 3"}, species3, kKinds);
        v.field({"species3_on", "Plantar la 3", "Apagada, sus arboles no salen y los demas siguen donde estaban"}, species3_on);
        v.field({"tree_seed", "Semilla de los arboles", "Otra forma de ramas y hojas"}, tree_seed, 0, 100000);
        v.field({"tree_height", "Altura", "Multiplica la altura de cada especie"}, tree_height,
                ecs::FloatRange{0.3f, 3.0f, 0.01f, "%.2f"});
        v.field({"leaf_density", "Hojas", "Cuantas hojas (1 = normal)"}, leaf_density, ecs::FloatRange{0.1f, 3.0f, 0.01f, "%.2f"});
        v.field({"branch_density", "Ramas", "Cuantas ramas (1 = normal)"}, branch_density,
                ecs::FloatRange{0.2f, 2.5f, 0.01f, "%.2f"});
        v.field({"gnarl", "Torcido", "Ramas mas rectas (0) o mas retorcidas"}, gnarl, ecs::FloatRange{0.0f, 3.0f, 0.01f, "%.2f"});
        if (!v.wantsAllFields()) v.endGroup();
    }
    v.layerMask({"render_layers", "Capas de render",
                 "Las camaras dibujan los arboles si su Culling Mask incluye alguna de sus capas; las luces, su "
                 "sombra si sus Capas con sombra incluyen alguna (una para toda la vegetacion: la del bosque que manda)"},
                render_layers);
}

std::array<bool, Foliage::kSpecies> Foliage::plantedSpecies() const {
    const bool none = std::max(pine, 0.0f) + std::max(oak, 0.0f) + std::max(birch, 0.0f) <= 0.0f;  // (todos de la 1)
    return {species1_on && (none || pine > 0.0f), species2_on && oak > 0.0f, species3_on && birch > 0.0f};
}

std::array<asset::TreeSpecies, Foliage::kSpecies> Foliage::species(asset::TreeLook tree_look) const {
    std::array<asset::TreeSpecies, kSpecies> out{};
    const int kinds[3] = {species1, species2, species3};
    for (int i = 0; i < 3; ++i) {
        asset::TreeSpecies s =
            asset::treePreset(static_cast<asset::TreeKind>(std::clamp(kinds[i], 0, asset::kTreeKindCount - 1)), tree_look);
        if (tree_look == asset::TreeLook::Realistic) s.individuals = std::clamp(variety, 1, asset::kTreeIndividuals);
        s.seed = static_cast<std::uint32_t>(std::max(tree_seed, 0)) * 31U + static_cast<std::uint32_t>(i) * 7U + 1U;
        s.height *= std::max(tree_height, 0.1f);
        s.leaf_density = leaf_density;
        s.branch_density = branch_density;
        s.gnarl = gnarl;
        out[static_cast<std::size_t>(i)] = s;
    }
    return out;
}

gfx::FoliageSettings Foliage::settings() const {
    gfx::FoliageSettings s;
    s.lod1_distance = lod1_distance;
    s.lod2_distance = std::max(lod2_distance, lod1_distance);
    s.max_distance = max_distance;
    s.shadow_distance = shadow_distance;
    s.cast_shadows = cast_shadows;
    s.wind = wind;
    return s;
}

namespace {

// Que individuo de su especie es un arbol (asset::buildRealisticTree): lo normal, los
// adultos; pocos, los medio secos. `u` de 0 a 1.
std::uint32_t pickIndividual(float u, int variety) {
    static constexpr std::array<float, asset::kTreeIndividuals> kShare = {0.30f, 0.18f, 0.15f, 0.17f, 0.05f, 0.15f};
    const auto count = static_cast<std::size_t>(std::clamp(variety, 1, asset::kTreeIndividuals));
    float total = 0.0f;
    for (std::size_t i = 0; i < count; ++i) total += kShare[i];
    u *= total;
    for (std::size_t i = 0; i < count; ++i) {
        if (u < kShare[i]) return static_cast<std::uint32_t>(i);
        u -= kShare[i];
    }
    return 0;
}

// El tono de un arbol realista: 16 claridades y 16 matices, del verde azulado al pajizo
// (foliage.vert). `light` y `hue` de 0 a 1, al azar.
float realisticTint(float light, float hue, float dryness) {
    const float seen = std::clamp(std::clamp(dryness, 0.0f, 1.0f) * 0.75f + hue * 0.35f, 0.0f, 1.0f);
    const float steps = std::floor(seen * 15.0f + 0.5f) * 16.0f + std::floor(std::clamp(light, 0.0f, 1.0f) * 15.0f + 0.5f);
    return steps / 255.0f;
}

}  // namespace

FoliageResult generateFoliage(const Foliage& f, const core::Vec3& center, const std::vector<FoliageGround>& ground) {
    FoliageResult result;
    const float area = std::max(f.area, 1.0f);
    const std::uint64_t limit = static_cast<std::uint64_t>(std::clamp(f.max_instances, 1, static_cast<int>(gfx::FoliagePass::kMaxInstances)));
    // Celda de un arbol: 10000 / densidad m2. Si salen demasiados, celdas mayores.
    float cell = std::sqrt(10000.0f / std::max(f.density, 0.001f));
    auto per_side = static_cast<std::uint64_t>(std::ceil(area / cell));
    if (per_side * per_side > limit) {
        per_side = static_cast<std::uint64_t>(std::floor(std::sqrt(static_cast<double>(limit))));
        cell = area / static_cast<float>(std::max<std::uint64_t>(per_side, 1));
    }
    per_side = std::max<std::uint64_t>(per_side, 1);
    result.cell = cell;
    result.candidates = per_side * per_side;

    const float weights_total = std::max(f.pine, 0.0f) + std::max(f.oak, 0.0f) + std::max(f.birch, 0.0f);
    const float w_pine = weights_total > 0.0f ? std::max(f.pine, 0.0f) / weights_total : 1.0f;
    const float w_oak = weights_total > 0.0f ? std::max(f.oak, 0.0f) / weights_total : 0.0f;
    const float min_scale = std::min(f.min_scale, f.max_scale);
    const float max_scale = std::max(f.min_scale, f.max_scale);
    const float min_normal_y = std::cos(std::clamp(f.max_slope, 0.0f, 90.0f) * 3.14159265f / 180.0f);
    const float x0 = center.x - area * 0.5f;
    const float z0 = center.z - area * 0.5f;
    // Agua de la escena (compartida entre bosques; nula = ninguna).
    static const std::vector<FoliageWater> kNoWater;
    const std::array<bool, 3> planted = {f.species1_on, f.species2_on, f.species3_on};
    const bool realistic = f.look != 1;
    const std::uint32_t yaws = realistic ? gfx::FoliageSilhouettes::kRealYaws : gfx::FoliageSilhouettes::kYaws;
    const std::vector<FoliageWater>& waters = f.water != nullptr ? *f.water : kNoWater;

    // Filas repartidas en trozos fijos con el job system (no hilos propios):
    // el resultado sale en el mismo orden con cualquier numero de hilos.
    const std::size_t chunks = static_cast<std::size_t>(std::min<std::uint64_t>(per_side, 256));
    std::vector<std::vector<gfx::FoliageInstance>> parts(chunks);
    std::vector<std::uint64_t> rejected(chunks, 0);
    const auto work = [&](std::size_t t) {
        std::vector<gfx::FoliageInstance>& out = parts[t];
        const std::uint64_t row_begin = per_side * t / chunks;
        const std::uint64_t row_end = per_side * (t + 1) / chunks;
        out.reserve(static_cast<std::size_t>((row_end - row_begin) * per_side + 16));
        for (std::uint64_t row = row_begin; row < row_end; ++row) {
            for (std::uint64_t col = 0; col < per_side; ++col) {
                const std::uint64_t cell_seed = mix(static_cast<std::uint64_t>(f.seed) * 0x100000001B3ull ^ (row << 32) ^ col);
                Random rng{cell_seed};
                const float x = x0 + (static_cast<float>(col) + rng.next()) * cell;
                const float z = z0 + (static_cast<float>(row) + rng.next()) * cell;
                bool cleared = false;
                for (const FoliageClearing& c : f.clearings) {
                    const float dx = x - c.center.x, dz = z - c.center.z;
                    if (dx * dx + dz * dz < c.radius * c.radius) {
                        cleared = true;
                        break;
                    }
                }
                if (cleared) {
                    ++rejected[t];
                    continue;
                }
                float y = center.y;
                bool placed = !f.on_terrain;
                if (f.on_terrain) {
                    for (const FoliageGround& g : ground) {
                        const float size = std::max(g.terrain.size, 1.0f);
                        if ((!g.data && !g.snapshot) || x < g.origin.x || z < g.origin.z || x > g.origin.x + size ||
                            z > g.origin.z + size) {
                            continue;
                        }
                        if (groundHoleAt(g, x, z)) break;  // un agujero (cueva): nada
                        const core::Vec3 n = groundNormalAt(g, x, z);
                        if (n.y < min_normal_y) break;  // demasiado empinado
                        y = groundHeightAt(g, x, z);
                        placed = true;
                        break;
                    }
                    if (ground.empty()) placed = true;  // sin terreno: a la altura del objeto
                }
                if (!placed || y < f.min_height || y > f.max_height) {
                    ++rejected[t];
                    continue;
                }
                // Ni en los rios ni bajo el agua de los lagos.
                bool wet = false;
                for (const FoliageWater& w : waters) {
                    if (w.river) {
                        const float abx = w.b.x - w.a.x, abz = w.b.z - w.a.z;
                        const float len2 = abx * abx + abz * abz;
                        const float tt = len2 > 0.0f ? std::clamp(((x - w.a.x) * abx + (z - w.a.z) * abz) / len2, 0.0f, 1.0f) : 0.0f;
                        const float dx = x - (w.a.x + abx * tt), dz = z - (w.a.z + abz * tt);
                        const float reach = w.width * 0.5f + 3.0f;  // el cauce y un poco de orilla
                        if (dx * dx + dz * dz < reach * reach) wet = true;
                    } else {
                        const float c = std::cos(w.angle), s = std::sin(w.angle);
                        const float lx = (x - w.a.x) * c + (z - w.a.z) * s;
                        const float lz = -(x - w.a.x) * s + (z - w.a.z) * c;
                        if (std::abs(lx) < w.half.x && std::abs(lz) < w.half.y && y < w.level + 0.6f) wet = true;
                    }
                    if (wet) break;
                }
                if (wet) {
                    ++rejected[t];
                    continue;
                }
                const float pick = rng.next();
                const std::uint32_t species = pick < w_pine ? 0u : (pick < w_pine + w_oak ? 1u : 2u);
                if (!planted[species]) {
                    ++rejected[t];
                    continue;
                }
                // Cual de los individuos, con un numero aparte: los de siempre (sitio,
                // especie, escala, giro y tono) salen igual que antes de haberlos.
                std::uint32_t individual = 0;
                Random own{cell_seed ^ 0x6A09E667F3BCC909ull};
                if (realistic) individual = pickIndividual(own.next(), f.variety);
                const float scale = min_scale + (max_scale - min_scale) * rng.next();
                const float yaw = rng.next() * 6.2831853f;
                float tint = rng.next();
                if (realistic) tint = realisticTint(tint, own.next(), f.dryness);
                // Hundido un poco: en pendiente no queda el pie en el aire.
                out.push_back(gfx::FoliageInstance::make(core::Vec3{x, y - 0.15f * scale, z}, yaw, scale, species, tint, individual, yaws));
            }
        }
    };
    jobs::parallelFor(chunks, 1, [&](std::size_t begin, std::size_t end) {
        for (std::size_t t = begin; t < end; ++t) work(t);
    });
    std::size_t total = 0;
    for (const auto& p : parts) total += p.size();
    result.instances.reserve(total);
    for (auto& p : parts) result.instances.insert(result.instances.end(), p.begin(), p.end());
    for (const std::uint64_t r : rejected) result.rejected += r;
    return result;
}

// -----------------------------------------------------------------------------
// Hierba
// -----------------------------------------------------------------------------

std::vector<gfx::GrassPlant> grassMixPlants(GrassMix mix) {
    using asset::PlantKind;
    using core::Vec3;
    const auto plant = [](PlantKind kind, float weight, float patches, float patch_size, float moisture,
                          float size = 1.0f, Vec3 tint = Vec3{1.0f, 1.0f, 1.0f}, float max_slope = 45.0f) {
        gfx::GrassPlant p;
        p.kind = static_cast<int>(kind);
        p.weight = weight;
        p.patches = patches;
        p.patch_size = patch_size;
        p.moisture = moisture;
        p.size = size;
        p.tint = tint;
        p.max_slope = max_slope;
        return p;
    };
    const Vec3 faded{0.97f, 0.94f, 0.86f};  // verdes apagados
    const Vec3 muted{0.93f, 0.91f, 0.88f};  // flores sin saturar
    switch (mix) {
        case GrassMix::Meadow:
            return {
                plant(PlantKind::ShortGrass, 14.0f, 0.2f, 5.0f, 0.45f),
                plant(PlantKind::TallGrass, 20.0f, 0.5f, 7.0f, 0.45f, 0.9f),
                plant(PlantKind::Clover, 20.0f, 0.75f, 4.0f, 0.5f),
                plant(PlantKind::Broadleaf, 12.0f, 0.3f, 5.0f, 0.45f),
                plant(PlantKind::Daisy, 12.0f, 0.8f, 5.0f, 0.45f),
                plant(PlantKind::Buttercup, 8.0f, 0.8f, 8.0f, 0.6f),
                plant(PlantKind::Poppy, 2.5f, 0.9f, 9.0f, 0.3f, 1.0f, muted),
                plant(PlantKind::DryTussock, 3.0f, 0.3f, 9.0f, 0.25f),
                plant(PlantKind::Nettle, 3.0f, 0.9f, 4.0f, 0.65f, 0.9f),
                plant(PlantKind::Thistle, 2.0f, 0.5f, 7.0f, 0.35f, 0.9f),
                plant(PlantKind::Rush, 3.0f, 0.6f, 6.0f, 0.95f),
                plant(PlantKind::Shrub, 0.5f, 0.3f, 20.0f, 0.4f),
            };
        case GrassMix::DryScrub:
            return {
                plant(PlantKind::DryTussock, 28.0f, 0.25f, 6.0f, 0.25f),
                plant(PlantKind::TallGrass, 13.0f, 0.5f, 8.0f, 0.3f, 0.85f, faded),
                plant(PlantKind::ShortGrass, 12.0f, 0.2f, 5.0f, 0.35f, 0.9f, faded),
                plant(PlantKind::Lavender, 9.0f, 0.75f, 8.0f, 0.25f, 1.0f, muted, 55.0f),
                plant(PlantKind::Heather, 7.0f, 0.7f, 10.0f, 0.4f, 1.0f, muted, 55.0f),
                plant(PlantKind::Thistle, 7.0f, 0.5f, 7.0f, 0.3f),
                plant(PlantKind::Shrub, 8.0f, 0.55f, 14.0f, 0.3f, 1.1f, faded, 60.0f),
                plant(PlantKind::Broadleaf, 5.0f, 0.4f, 5.0f, 0.4f, 0.85f, faded),
                plant(PlantKind::Daisy, 3.0f, 0.8f, 5.0f, 0.4f, 0.9f, muted),
                plant(PlantKind::Poppy, 2.0f, 0.9f, 8.0f, 0.25f, 0.9f, muted),
                plant(PlantKind::Rush, 2.0f, 0.6f, 6.0f, 0.95f),
            };
        case GrassMix::WetForest:
            return {
                plant(PlantKind::Fern, 26.0f, 0.5f, 8.0f, 0.65f, 1.05f, Vec3{1.0f, 1.0f, 1.0f}, 60.0f),
                plant(PlantKind::Clover, 15.0f, 0.65f, 4.0f, 0.6f, 1.1f),
                plant(PlantKind::Broadleaf, 13.0f, 0.35f, 5.0f, 0.55f, 1.1f),
                plant(PlantKind::Nettle, 11.0f, 0.75f, 5.0f, 0.65f),
                plant(PlantKind::ShortGrass, 10.0f, 0.2f, 5.0f, 0.5f),
                plant(PlantKind::TallGrass, 8.0f, 0.6f, 7.0f, 0.5f, 0.95f),
                plant(PlantKind::Buttercup, 5.0f, 0.8f, 7.0f, 0.65f, 1.0f, muted),
                plant(PlantKind::Shrub, 5.0f, 0.5f, 13.0f, 0.5f, 1.1f),
                plant(PlantKind::Rush, 4.0f, 0.6f, 6.0f, 0.95f),
                plant(PlantKind::Daisy, 2.0f, 0.85f, 5.0f, 0.5f, 0.9f, muted),
            };
        case GrassMix::Riverside:
            return {
                plant(PlantKind::Rush, 28.0f, 0.55f, 6.0f, 0.85f),
                plant(PlantKind::TallGrass, 17.0f, 0.45f, 7.0f, 0.6f, 1.1f),
                plant(PlantKind::Cattail, 13.0f, 0.65f, 5.0f, 1.0f),
                plant(PlantKind::Buttercup, 10.0f, 0.75f, 7.0f, 0.7f),
                plant(PlantKind::Broadleaf, 8.0f, 0.3f, 5.0f, 0.6f, 1.15f),
                plant(PlantKind::Nettle, 8.0f, 0.75f, 5.0f, 0.65f),
                plant(PlantKind::Clover, 8.0f, 0.7f, 4.0f, 0.55f),
                plant(PlantKind::Fern, 6.0f, 0.6f, 7.0f, 0.65f),
                plant(PlantKind::Shrub, 3.0f, 0.5f, 13.0f, 0.55f, 1.1f),
                plant(PlantKind::Daisy, 2.0f, 0.8f, 5.0f, 0.5f),
            };
        case GrassMix::Moor:
            return {
                plant(PlantKind::DryTussock, 24.0f, 0.3f, 6.0f, 0.4f),
                plant(PlantKind::TallGrass, 13.0f, 0.5f, 8.0f, 0.4f, 0.8f, faded),
                plant(PlantKind::ShortGrass, 8.0f, 0.2f, 5.0f, 0.45f, 0.9f, faded),
                plant(PlantKind::Heather, 14.0f, 0.7f, 11.0f, 0.45f, 1.0f, muted, 55.0f),
                plant(PlantKind::Rush, 6.0f, 0.75f, 9.0f, 0.8f, 0.85f, faded),
                plant(PlantKind::Broadleaf, 6.0f, 0.4f, 5.0f, 0.45f, 0.8f, faded),
                plant(PlantKind::Clover, 7.0f, 0.75f, 4.0f, 0.55f, 0.85f, faded),
                plant(PlantKind::Thistle, 4.5f, 0.65f, 8.0f, 0.38f, 0.9f, faded),
                plant(PlantKind::Fern, 2.0f, 0.6f, 7.0f, 1.0f, 0.9f, faded),
                plant(PlantKind::Daisy, 11.0f, 0.75f, 5.0f, 0.45f, 1.0f),
                plant(PlantKind::Buttercup, 7.0f, 0.8f, 7.0f, 0.5f, 1.0f),
                plant(PlantKind::Shrub, 2.0f, 0.8f, 16.0f, 0.35f, 0.9f, faded, 60.0f),
            };
        default:
            return {};
    }
}

namespace {

// Lo normal en cada especie. `density`: plantas por m2 donde todo le gusta, de
// media entre sus corros y los claros. Con < 0 de humedad, la que haya.
struct SpeciesHabit {
    float density;
    float patches;
    float patch_size;
    float moisture;
    float max_slope;
    float size;
};
constexpr std::array<SpeciesHabit, asset::kPlantKindCount> kSpeciesHabits = {{
    {0.40f, 0.20f, 5.0f, 0.45f, 45.0f, 1.0f},    // hierba corta
    {0.60f, 0.50f, 7.0f, 0.45f, 45.0f, 0.95f},   // hierba alta
    {0.45f, 0.30f, 6.0f, 0.30f, 50.0f, 1.0f},    // mata seca
    {0.50f, 0.75f, 4.0f, 0.50f, 45.0f, 1.0f},    // trebol
    {0.30f, 0.35f, 5.0f, 0.47f, 45.0f, 1.0f},    // llanten
    {0.50f, 0.50f, 8.0f, 0.65f, 60.0f, 1.0f},    // helecho
    {0.50f, 0.60f, 6.0f, 0.90f, 45.0f, 1.0f},    // junco
    {0.40f, 0.65f, 5.0f, 1.00f, 45.0f, 1.0f},    // totora
    {0.30f, 0.80f, 5.0f, 0.45f, 45.0f, 1.0f},    // margarita
    {0.15f, 0.90f, 9.0f, 0.30f, 45.0f, 1.0f},    // amapola
    {0.25f, 0.80f, 8.0f, 0.60f, 45.0f, 1.0f},    // boton de oro
    {0.25f, 0.75f, 8.0f, 0.25f, 55.0f, 1.0f},    // espliego
    {0.12f, 0.50f, 7.0f, 0.35f, 50.0f, 1.0f},    // cardo
    {0.25f, 0.80f, 5.0f, 0.65f, 45.0f, 1.0f},    // ortiga
    {0.30f, 0.70f, 10.0f, 0.42f, 55.0f, 1.0f},   // brezo
    {0.080f, 0.50f, 14.0f, 0.40f, 60.0f, 1.0f},  // arbustillo
    {0.030f, 0.60f, 16.0f, 0.42f, 55.0f, 1.0f},  // boj, lentisco
    {0.035f, 0.70f, 18.0f, 0.28f, 55.0f, 1.0f},  // jara
    {0.022f, 0.70f, 20.0f, 0.28f, 60.0f, 1.0f},  // retama
    {0.030f, 0.70f, 16.0f, 0.32f, 60.0f, 1.0f},  // aulaga
    {0.010f, 0.40f, 24.0f, 0.50f, 50.0f, 1.0f},  // espino
    {0.030f, 0.65f, 14.0f, 0.25f, 60.0f, 1.0f},  // romero
    {0.022f, 0.65f, 18.0f, 0.50f, 55.0f, 1.0f},  // brezo alto
    {0.020f, 0.50f, 12.0f, 0.92f, 45.0f, 1.0f},  // sauce de ribera
    {0.012f, 0.40f, 18.0f, 0.55f, 50.0f, 1.0f},  // brote de arbol
    {0.022f, 0.75f, 14.0f, 0.52f, 55.0f, 1.0f},  // zarza
    {0.12f, 0.80f, 8.0f, 0.60f, 70.0f, 1.0f},    // hiedra
    {0.12f, 0.70f, 12.0f, 0.60f, 60.0f, 1.0f},   // helecho grande
    {0.90f, 0.75f, 7.0f, 1.00f, 40.0f, 1.0f},    // cana
    {0.10f, 0.60f, 10.0f, 0.50f, 50.0f, 1.0f},   // macolla alta
    {0.030f, 0.30f, 9.0f, -1.0f, 45.0f, 1.0f},   // ramas secas
    {0.25f, 0.40f, 6.0f, -1.0f, 45.0f, 1.0f},    // ramitas
    {0.50f, 0.60f, 7.0f, -1.0f, 50.0f, 1.0f},    // hojarasca
    {0.12f, 0.70f, 6.0f, -1.0f, 45.0f, 1.0f},    // pinas
    {0.08f, 0.85f, 4.0f, 0.65f, 50.0f, 1.0f},    // setas
    {0.045f, 0.60f, 9.0f, -1.0f, 60.0f, 1.0f},   // piedras sueltas
    {0.35f, 0.70f, 5.0f, -1.0f, 60.0f, 1.0f},    // guijarros
}};

constexpr const char* kGrasses = "Hierbas";
constexpr const char* kFlowers = "Flores";
constexpr const char* kFerns = "Helechos y juncos";
constexpr const char* kBushes = "Arbustos";
constexpr const char* kClimbers = "Zarzas y trepadoras";
constexpr const char* kFallen = "Ca\u00eddo en el suelo";
constexpr std::array<GrassSpeciesInfo, asset::kPlantKindCount> kSpecies = {{
    {"hierba_corta", "Hierba corta", kGrasses, "Matas bajas, por todo el prado"},
    {"hierba_alta", "Hierba alta", kGrasses, "Con espiga: asoma del c\u00e9sped, en corros"},
    {"mata_seca", "Mata seca", kGrasses, "De paja, en lo seco"},
    {"trebol", "Tr\u00e9bol", kGrasses, "Alfombras bajas, donde la hierba es corta"},
    {"llanten", "Llant\u00e9n", kGrasses, "Rosetas de hoja ancha"},
    {"helecho", "Helecho", kFerns, "Bajo los \u00e1rboles y en lo h\u00famedo"},
    {"junco", "Junco", kFerns, "En lo encharcado y junto al agua"},
    {"totora", "Totora", kFerns, "En la orilla, con el pie en el agua"},
    {"margarita", "Margarita", kFlowers, "Al sol, en corros"},
    {"amapola", "Amapola", kFlowers, "Al sol, en lo m\u00e1s seco"},
    {"boton_de_oro", "Bot\u00f3n de oro", kFlowers, "Al sol, en prados frescos"},
    {"espliego", "Espliego", kFlowers, "En laderas secas"},
    {"cardo", "Cardo", kFlowers, "Suelto, en lo seco"},
    {"ortiga", "Ortiga", kGrasses, "Rodales, en lo f\u00e9rtil y h\u00famedo"},
    {"brezo", "Brezo", kBushes, "Mata baja con flor, en laderas"},
    {"arbustillo", "Arbustillo", kBushes, "Matas sueltas de hoja redonda o de retama"},
    {"boj", "Boj y lentisco", kBushes, "Redondo y tupido, de hoja peque\u00f1a. Al borde del bosque"},
    {"jara", "Jara", kBushes, "Con flor blanca, en lo seco y al sol"},
    {"retama", "Retama", kBushes, "Ramas verdes con flor amarilla, junto a los caminos"},
    {"aulaga", "Aulaga (tojo)", kBushes, "Pinchos y flor amarilla, en laderas"},
    {"espino", "Espino", kBushes, "El m\u00e1s alto, con bayas. Al borde del bosque"},
    {"romero", "Romero", kBushes, "Ramas derechas de hoja fina, en lo m\u00e1s seco"},
    {"brezo_alto", "Brezo alto", kBushes, "En barrancos y al borde del bosque"},
    {"sauce", "Sauce de ribera", kBushes, "Varas largas junto al agua"},
    {"brote", "Brote de \u00e1rbol", kBushes, "\u00c1rboles jovenes, cerca de los grandes"},
    {"zarza", "Zarza", kClimbers, "Ca\u00f1as en arco que se cruzan, con moras. Lindes, caminos y barrancos"},
    {"hiedra", "Hiedra", kClimbers, "Por el suelo, bajo los \u00e1rboles"},
    {"helecho_grande", "Helecho grande", kFerns, "Hasta la cintura, en el bosque y su borde"},
    {"cana", "Ca\u00f1a (carrizo)", kFerns, "Ca\u00f1averal, con el pie en el agua"},
    {"macolla", "Macolla alta", kGrasses, "Matas grandes de hierba, sueltas"},
    {"ramas", "Ramas secas", kFallen, "Bajo los \u00e1rboles"},
    {"ramitas", "Ramitas", kFallen, "Bajo los \u00e1rboles"},
    {"hojarasca", "Hojarasca", kFallen, "Hojas ca\u00eddas, bajo los \u00e1rboles y en lo hondo"},
    {"pinas", "Pi\u00f1as", kFallen, "Bajo los \u00e1rboles"},
    {"setas", "Setas", kFallen, "En corros, en la sombra h\u00fameda"},
    {"piedras", "Piedras sueltas", kFallen, "Medio enterradas; m\u00e1s, en lindes y barrancos"},
    {"guijarros", "Guijarros", kFallen, "Rodales de cantos, junto a los caminos y el agua"},
}};

// Los campos de una especie: la casilla (la clave de siempre) y sus dos numeros.
struct SpeciesKeys {
    std::string on, amount, size;
};
const SpeciesKeys& speciesKeys(std::size_t kind) {
    static const std::array<SpeciesKeys, asset::kPlantKindCount> keys = [] {
        std::array<SpeciesKeys, asset::kPlantKindCount> made;
        for (std::size_t i = 0; i < made.size(); ++i) {
            const std::string base = std::string("species_") + kSpecies[i].key;
            made[i] = {base, base + "_amount", base + "_size"};
        }
        return made;
    }();
    return keys[kind];
}

using ecs::plainName;

using KindAmount = std::pair<asset::PlantKind, float>;
GrassSpeciesSet speciesOf(std::initializer_list<KindAmount> list) {
    GrassSpeciesSet out{};
    for (const auto& [kind, amount] : list) out[static_cast<std::size_t>(kind)] = GrassSpecies{true, amount, 1.0f};
    return out;
}

}  // namespace

const GrassSpeciesInfo& grassSpeciesInfo(asset::PlantKind kind) {
    return kSpecies[static_cast<std::size_t>(std::clamp(static_cast<int>(kind), 0, asset::kPlantKindCount - 1))];
}

const std::array<asset::PlantKind, asset::kPlantKindCount>& grassSpeciesOrder() {
    static const std::array<asset::PlantKind, asset::kPlantKindCount> order = [] {
        std::array<asset::PlantKind, asset::kPlantKindCount> made{};
        std::size_t at = 0;
        for (const char* group : {kGrasses, kFlowers, kFerns, kBushes, kClimbers, kFallen}) {
            for (std::size_t i = 0; i < kSpecies.size(); ++i) {
                if (kSpecies[i].group == group) made[at++] = static_cast<asset::PlantKind>(i);
            }
        }
        return made;
    }();
    return order;
}

std::optional<asset::PlantKind> findGrassSpecies(std::string_view name) {
    const std::string wanted = plainName(name);
    for (std::size_t i = 0; i < kSpecies.size(); ++i) {
        const auto kind = static_cast<asset::PlantKind>(i);
        if (wanted == plainName(kSpecies[i].key) || wanted == plainName(kSpecies[i].label) ||
            wanted == plainName(asset::plantKindName(kind))) {
            return kind;
        }
    }
    return std::nullopt;
}

std::optional<GrassPreset> findGrassPreset(std::string_view name) {
    const std::string wanted = plainName(name);
    for (std::size_t i = 0; i < kGrassPresetNames.size(); ++i) {
        if (wanted == plainName(kGrassPresetNames[i])) return static_cast<GrassPreset>(i);
    }
    return std::nullopt;
}

GrassSpeciesSet grassPreset(GrassPreset preset) {
    using K = asset::PlantKind;
    switch (preset) {
        case GrassPreset::All: {
            // (Todas a la vez y enteras no dejarian ver el prado.)
            GrassSpeciesSet all{};
            all.fill(GrassSpecies{true, 0.6f, 1.0f});
            return all;
        }
        case GrassPreset::None: return {};
        case GrassPreset::Meadow:
            return speciesOf({{K::ShortGrass, 1.0f}, {K::TallGrass, 1.0f}, {K::Clover, 1.1f}, {K::Broadleaf, 1.0f},
                              {K::Daisy, 1.2f}, {K::Buttercup, 1.0f}, {K::Poppy, 0.6f}, {K::Thistle, 0.5f}, {K::Nettle, 0.4f},
                              {K::DryTussock, 0.2f}, {K::Rush, 0.3f}, {K::TallTussock, 0.4f}, {K::Hawthorn, 0.6f},
                              {K::Bramble, 0.5f}, {K::Boxwood, 0.25f}, {K::Stones, 0.4f}});
        case GrassPreset::Forest:
            return speciesOf({{K::Fern, 1.2f}, {K::Bracken, 1.2f}, {K::Ivy, 1.0f}, {K::Clover, 0.6f}, {K::Broadleaf, 0.6f},
                              {K::Nettle, 0.6f}, {K::ShortGrass, 0.6f}, {K::TallGrass, 0.3f}, {K::Rush, 0.3f},
                              {K::Bramble, 1.1f}, {K::Boxwood, 0.7f}, {K::TallHeath, 0.5f}, {K::Hawthorn, 0.5f},
                              {K::Sapling, 1.3f}, {K::DeadBranch, 1.2f}, {K::Twigs, 1.0f}, {K::LeafLitter, 1.2f},
                              {K::PineCones, 0.8f}, {K::Mushrooms, 1.0f}, {K::Stones, 0.7f}});
        case GrassPreset::Mediterranean:
            return speciesOf({{K::DryTussock, 0.9f}, {K::TallGrass, 0.4f}, {K::ShortGrass, 0.6f}, {K::Lavender, 0.6f},
                              {K::Rosemary, 1.3f}, {K::Rockrose, 1.4f}, {K::Boxwood, 1.3f}, {K::Gorse, 1.0f},
                              {K::Broom, 0.8f}, {K::Heather, 0.4f}, {K::TallHeath, 0.3f}, {K::Thistle, 0.6f},
                              {K::Poppy, 0.3f}, {K::Daisy, 0.3f}, {K::DeadBranch, 0.4f}, {K::Twigs, 0.5f},
                              {K::Stones, 1.2f}, {K::Pebbles, 1.0f}});
        case GrassPreset::Riverside:
            return speciesOf({{K::Rush, 1.3f}, {K::Cattail, 1.0f}, {K::Reed, 0.8f}, {K::TallGrass, 0.9f}, {K::TallTussock, 0.8f},
                              {K::Buttercup, 1.0f}, {K::Broadleaf, 0.8f}, {K::Nettle, 0.8f}, {K::Clover, 0.6f},
                              {K::Fern, 0.4f}, {K::BushWillow, 1.5f}, {K::Bramble, 0.8f}, {K::Ivy, 0.3f}, {K::Sapling, 0.6f},
                              {K::DeadBranch, 0.5f}, {K::LeafLitter, 0.4f}, {K::Stones, 0.8f}, {K::Pebbles, 1.2f}});
        case GrassPreset::Mountain:
            return speciesOf({{K::DryTussock, 0.8f}, {K::ShortGrass, 0.8f}, {K::TallGrass, 0.3f}, {K::Heather, 1.2f},
                              {K::TallHeath, 0.9f}, {K::Gorse, 0.7f}, {K::Broom, 0.6f}, {K::Boxwood, 0.4f}, {K::Hawthorn, 0.4f},
                              {K::Fern, 0.4f}, {K::Bracken, 0.6f}, {K::Clover, 0.5f}, {K::Daisy, 0.5f}, {K::Buttercup, 0.3f},
                              {K::Thistle, 0.5f}, {K::Rush, 0.3f}, {K::DeadBranch, 0.4f}, {K::PineCones, 0.4f},
                              {K::Stones, 1.6f}, {K::Pebbles, 1.0f}});
        case GrassPreset::Dry:
            return speciesOf({{K::DryTussock, 1.3f}, {K::ShortGrass, 0.5f}, {K::TallGrass, 0.4f}, {K::Thistle, 1.1f},
                              {K::Lavender, 0.4f}, {K::Broom, 1.0f}, {K::Gorse, 1.0f}, {K::Rockrose, 0.4f}, {K::Rosemary, 0.4f},
                              {K::Shrub, 0.5f}, {K::Poppy, 0.2f}, {K::DeadBranch, 0.5f}, {K::Twigs, 0.5f}, {K::Stones, 1.3f},
                              {K::Pebbles, 1.2f}});
    }
    return {};
}

GrassSpeciesSet newTerrainSpecies() {
    using K = asset::PlantKind;
    return speciesOf({{K::ShortGrass, 0.8f}, {K::TallGrass, 0.8f}, {K::DryTussock, 0.35f}, {K::Clover, 0.8f}, {K::Broadleaf, 0.8f},
                      {K::Nettle, 0.4f}, {K::TallTussock, 0.4f}, {K::Daisy, 0.7f}, {K::Buttercup, 0.6f}, {K::Poppy, 0.3f},
                      {K::Thistle, 0.4f}, {K::Fern, 0.7f}, {K::Bracken, 0.6f}, {K::Rush, 0.8f}, {K::Cattail, 0.6f},
                      {K::Reed, 0.4f}, {K::Boxwood, 0.5f}, {K::Broom, 0.35f}, {K::Hawthorn, 0.6f}, {K::TallHeath, 0.35f},
                      {K::BushWillow, 0.8f}, {K::Sapling, 0.6f}, {K::Bramble, 0.6f}, {K::Ivy, 0.5f}, {K::DeadBranch, 0.6f},
                      {K::LeafLitter, 0.8f}, {K::Mushrooms, 0.5f}, {K::Stones, 0.6f}, {K::Pebbles, 0.4f}});
}

GrassSpeciesSet Grass::speciesInUse() const {
    if (mix == GrassMix::Species) return species;
    GrassSpeciesSet out{};
    const std::vector<gfx::GrassPlant> list = plantsInUse();
    float total = 0.0f;
    for (const gfx::GrassPlant& p : list) total += std::max(p.weight, 0.0f);
    if (!(total > 0.0f)) return out;
    for (const gfx::GrassPlant& p : list) {
        if (!(p.weight > 0.0f) || p.kind < 0 || p.kind >= asset::kPlantKindCount) continue;
        const auto kind = static_cast<std::size_t>(p.kind);
        GrassSpecies& s = out[kind];
        const float amount = std::max(plant_density, 0.0f) * p.weight / total / kSpeciesHabits[kind].density;
        s.amount = std::round(std::clamp((s.on ? s.amount : 0.0f) + amount, 0.0f, 5.0f) * 100.0f) / 100.0f;
        s.size = std::clamp(std::round(p.size / kSpeciesHabits[kind].size * 100.0f) / 100.0f, 0.2f, 3.0f);
        s.on = true;
    }
    return out;
}

void Grass::setSpecies(asset::PlantKind kind, const GrassSpecies& state) {
    const auto i = static_cast<std::size_t>(kind);
    if (i >= species.size()) return;
    if (mix != GrassMix::Species) {
        species = speciesInUse();
        species_amount = 1.0f;
        mix = GrassMix::Species;
    }
    species[i] = state;
}

void Grass::setSpecies(asset::PlantKind kind, bool on) {
    if (static_cast<std::size_t>(kind) >= species.size()) return;
    GrassSpecies state = speciesState(kind);
    state.on = on;
    setSpecies(kind, state);
}

void Grass::prepare(GrassPreset preset) {
    species = grassPreset(preset);
    species_amount = 1.0f;
    mix = GrassMix::Species;
}

GrassMix Grass::resolvedMix() const {
    if (mix != GrassMix::Automatic) return mix;
    // Lo verde que es la hierba: un prado o, con colores apagados o toda en su
    // capa seca, un paramo. Una escena de antes no cambia de caracter.
    const float green = (tip_color.y - (tip_color.x + tip_color.z) * 0.5f) / std::max(tip_color.y, 0.05f);
    return green < 0.36f || dry_layer == layer ? GrassMix::Moor : GrassMix::Meadow;
}

std::vector<gfx::GrassPlant> Grass::plantsInUse() const {
    if (mix == GrassMix::Custom) return plants;
    if (mix == GrassMix::Species) {
        std::vector<gfx::GrassPlant> out;
        for (std::size_t i = 0; i < species.size(); ++i) {
            const GrassSpecies& s = species[i];
            const SpeciesHabit& habit = kSpeciesHabits[i];
            const float density = habit.density * s.amount * species_amount;
            if (!s.on || !(density > 0.0f)) continue;
            gfx::GrassPlant p;
            p.kind = static_cast<int>(i);
            p.weight = density;
            p.size = habit.size * s.size;
            // Los arbustos comparten manchas (plant_cull.comp, thicket); los de la orilla siguen el agua.
            const auto kind = static_cast<asset::PlantKind>(i);
            const bool grows_in_thickets = kind >= asset::PlantKind::Boxwood && kind <= asset::PlantKind::Bramble &&
                                           kind != asset::PlantKind::BushWillow;
            p.patches = grows_in_thickets ? species_groves : habit.patches;
            p.patch_size = habit.patch_size;
            p.moisture = habit.moisture;
            p.max_slope = habit.max_slope;
            if (kind == asset::PlantKind::Stones || kind == asset::PlantKind::Pebbles) {
                p.layer = stone_layer;
                p.tint = stone_tint;
                if (stone_layer >= 0) {
                    // Entre la hierba hay alguna; en un pedregal, muchas, y en la orilla y en lo seco igual.
                    p.weight *= kind == asset::PlantKind::Stones ? 14.0f : 8.0f;
                    p.moisture = -1.0f;
                }
            }
            out.push_back(p);
        }
        return out;
    }
    std::vector<gfx::GrassPlant> out = grassMixPlants(resolvedMix());
    if (mix == GrassMix::Automatic) {
        // Nadie pidio flores: pocas.
        for (gfx::GrassPlant& p : out) {
            const auto kind = static_cast<asset::PlantKind>(p.kind);
            if (kind == asset::PlantKind::Daisy || kind == asset::PlantKind::Poppy ||
                kind == asset::PlantKind::Buttercup || kind == asset::PlantKind::Lavender) {
                p.weight *= 0.8f;
            }
        }
    }
    return out;
}

void Grass::reflect(ecs::PropertyVisitor& v) {
    v.field({"layer", "Capa", "Capa del terreno donde crece (0 = la primera)"}, layer, 0, 7);
    v.field({"threshold", "Umbral", "Peso minimo de la capa: mas alto = solo donde esta bien pintada"}, threshold,
            ecs::FloatRange{0.0f, 0.99f, 0.01f, "%.2f"});
    v.field({"dry_layer", "Capa seca", "Donde el terreno tiene esta capa, la hierba se seca (-1 = ninguna)"}, dry_layer,
            -1, 7);
    v.field({"density", "Densidad", "Briznas por metro cuadrado (de cerca)"}, density,
            ecs::FloatRange{1.0f, 2000.0f, 1.0f, "%.0f / m2"});
    v.field({"max_distance", "Distancia", "Hasta donde se dibuja; lejos, menos briznas y mas anchas"}, max_distance,
            ecs::FloatRange{5.0f, 400.0f, 1.0f, "%.0f m"});
    v.field({"far_distance", "Matas lejanas hasta",
             "Mas alla de la distancia sigue en matas anchas hasta aqui, y despues el suelo sigue siendo prado (0 = solo la distancia)"},
            far_distance, ecs::FloatRange{0.0f, 250.0f, 1.0f, "%.0f m"});
    v.field({"detail_distance", "Detalle hasta", "Briznas curvas y con todo el detalle hasta esta distancia"},
            detail_distance, ecs::FloatRange{1.0f, 200.0f, 0.5f, "%.0f m"});
    v.field({"height", "Altura"}, height, ecs::FloatRange{0.02f, 3.0f, 0.01f, "%.2f m"});
    v.field({"height_variation", "Variacion de altura"}, height_variation, ecs::FloatRange{0.0f, 1.0f, 0.01f, "%.2f"});
    v.field({"width", "Anchura", "Anchura de cada brizna en la base. Finas (0.005-0.01) y muchas = pelo"}, width,
            ecs::FloatRange{0.002f, 0.3f, 0.0005f, "%.4f m"});
    v.field({"bend", "Curvatura", "Cuanto se doblan solas"}, bend, ecs::FloatRange{0.0f, 1.5f, 0.01f, "%.2f"});
    v.field({"base_color", "Color base"}, base_color, ecs::Vec3Kind::Color);
    v.field({"tip_color", "Color de la punta"}, tip_color, ecs::Vec3Kind::Color);
    v.field({"dry_color", "Color seca"}, dry_color, ecs::Vec3Kind::Color);
    v.field({"color_variation", "Variacion de color",
             "Tono de cada mata, manchas del campo (frondosas y pobres), puntas secas y briznas de paja (0 = todas iguales)"},
            color_variation, ecs::FloatRange{0.0f, 1.0f, 0.01f, "%.2f"});
    v.field({"wind", "Viento", "Cuanto se mece (0 = quieta)"}, wind, ecs::FloatRange{0.0f, 4.0f, 0.01f, "%.2f"});
    v.field({"wind_direction", "Direccion del viento"}, wind_direction, ecs::FloatRange{0.0f, 360.0f, 1.0f, "%.0f°"});
    v.field({"interaction", "Interaccion", "Cuanto la apartan y aplastan los objetos fisicos y los personajes"},
            interaction, ecs::FloatRange{0.0f, 3.0f, 0.01f, "%.2f"});
    v.field({"max_blades", "Maximo de briznas", "Tope de memoria de la GPU (20 bytes por brizna)"}, max_blades, 10000,
            8000000);

    if (v.beginGroup("Plantas")) {
        static constexpr std::array<const char*, 9> kMixes = {"Automatica", "Solo hierba", "Prado",    "Monte seco",  "Bosque humedo",
                                                              "Ribera",     "Paramo",      "A medida", "Por especies"};
        const GrassMix before = mix;
        const std::vector<gfx::GrassPlant> were =
            mix == GrassMix::Custom || mix == GrassMix::Species ? std::vector<gfx::GrassPlant>{} : plantsInUse();
        ecs::enumField(v, {"plants_mix", "Mezcla",
                           "Las plantas que crecen entre la hierba. Automatica: segun sus colores. Por especies: las casillas de "
                           "abajo. A medida: una lista con todos sus ajustes. Las dos empiezan con la mezcla que habia"},
                       mix, kMixes);
        if (mix == GrassMix::Custom && before != GrassMix::Custom && plants.empty()) plants = were;
        // Al pasar a "Por especies", las que ya crecian; menos si en la misma vez
        // se dicen cuales (una escena que se abre, un guion): entonces, solo esas.
        const bool entered = mix == GrassMix::Species && before != GrassMix::Species && !v.writer();
        GrassSpeciesSet had{};
        if (entered) {
            mix = before;
            had = speciesInUse();
            mix = GrassMix::Species;
        }
        if (mix != GrassMix::Species || v.wantsAllFields()) {
            v.field({"plant_density", "Plantas por m2", "Donde todas crecen a gusto (0 = ninguna)"}, plant_density,
                    ecs::FloatRange{0.0f, 20.0f, 0.05f, "%.1f"});
        }
        v.field({"plant_size", "Tamano", "De todas las plantas"}, plant_size, ecs::FloatRange{0.2f, 4.0f, 0.01f, "%.2f"});
        v.field({"plant_distance", "Alcance", "Hasta donde se ven: 1 = lo normal de cada una (las grandes, unos 100 m)"},
                plant_distance, ecs::FloatRange{0.0f, 3.0f, 0.01f, "%.2f"});
        v.field({"moisture", "Humedad", "La general del terreno; en lo hondo y en las orillas de rios y lagos sube sola"},
                moisture, ecs::FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
        if (mix != GrassMix::Custom || v.wantsAllFields()) {
            const bool told = reflectSpecies(v);
            if (entered && !told) {
                species = had;
                species_amount = 1.0f;
            }
        }
        // La lista: solo cuenta (y se guarda) a medida.
        if (mix == GrassMix::Custom || (v.wantsAllFields() && !(v.writer() && plants.empty()))) {
            ecs::listField(v, {"plants", "Lista de plantas", "Hasta 40. El peso es la parte de cada una en la mezcla"}, plants,
                           [](gfx::GrassPlant& p, ecs::PropertyVisitor& item) {
                               static const std::array<const char*, asset::kPlantKindCount> kKinds = [] {
                                   std::array<const char*, asset::kPlantKindCount> names{};
                                   for (int i = 0; i < asset::kPlantKindCount; ++i) {
                                       names[static_cast<std::size_t>(i)] = asset::plantKindName(static_cast<asset::PlantKind>(i));
                                   }
                                   return names;
                               }();
                               item.enumeration({"kind", "Planta"}, p.kind, kKinds);
                               item.field({"weight", "Peso"}, p.weight, ecs::FloatRange{0.0f, 100.0f, 0.1f, "%.1f"});
                               item.field({"size", "Tamano"}, p.size, ecs::FloatRange{0.2f, 4.0f, 0.01f, "%.2f"});
                               item.field({"tint", "Tinte", "Multiplica su color"}, p.tint, ecs::Vec3Kind::Color);
                               item.field({"patches", "En corros", "0 = repartida, 1 = solo en grupos"}, p.patches,
                                          ecs::FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
                               item.field({"patch_size", "Tamano del corro"}, p.patch_size,
                                          ecs::FloatRange{0.5f, 100.0f, 0.1f, "%.1f m"});
                               item.field({"layer", "Capa", "Capa del terreno donde crece (-1 = donde la hierba)"}, p.layer, -1, 7);
                               item.field({"moisture", "Humedad", "La que prefiere: 0 = lo seco, 1 = la orilla, -1 = le da igual"},
                                          p.moisture, ecs::FloatRange{-1.0f, 1.0f, 0.01f, "%.2f", true});
                               item.field({"max_slope", "Pendiente maxima"}, p.max_slope,
                                          ecs::FloatRange{1.0f, 89.0f, 0.5f, "%.0f grados"});
                               item.field({"min_height", "Altura minima", "Altura del mundo"}, p.min_height,
                                          ecs::FloatRange{-10000.0f, 10000.0f, 1.0f, "%.0f m"});
                               item.field({"max_height", "Altura maxima", "Altura del mundo"}, p.max_height,
                                          ecs::FloatRange{-10000.0f, 10000.0f, 1.0f, "%.0f m"});
                           });
        }
        v.endGroup();
    }
}

bool Grass::reflectSpecies(ecs::PropertyVisitor& v) {
    // Una escena que no las usa no se llena de claves.
    if (v.writer() && mix != GrassMix::Species) return false;
    bool told = false;
    bool prepared = false;
    if (!v.writer()) {
        int chosen = -1;
        if (v.choices({"species_preset", "Preparar con", "Enciende las especies de ese paisaje, y despues quita o pon las que quieras"},
                      chosen, kGrassPresetNames) &&
            chosen >= 0 && chosen < static_cast<int>(kGrassPresetNames.size())) {
            prepare(static_cast<GrassPreset>(chosen));
            told = prepared = true;
        }
    }
    if (mix == GrassMix::Species || v.wantsAllFields()) {
        v.field({"species_amount", "Cantidad de todas", "Multiplica la de cada especie (0 = ninguna)"}, species_amount,
                ecs::FloatRange{0.0f, 4.0f, 0.01f, "%.2f"});
        v.field({"species_groves", "Arbustos en corros",
                 "1 = en manchas de 10 a 40 m, con claros limpios entre medias; 0 = repartidos por igual"},
                species_groves, ecs::FloatRange{0.0f, 1.0f, 0.01f, "%.2f"});
        v.field({"stone_layer", "Capa de las piedras",
                 "Capa del terreno con piedras y guijarros sueltos, si los hay: la grava de una playa (-1 = donde la hierba)"},
                stone_layer, -1, 7);
        v.field({"stone_tint", "Color de las piedras", "Multiplica su gris: ponlo como el suelo donde estan"}, stone_tint,
                ecs::Vec3Kind::Color);
    }
    // Con otra mezcla puesta se ven las que lleva; al tocar una, pasa a "Por especies".
    GrassSpeciesSet shown = speciesInUse();
    const GrassSpeciesSet mixed = species;
    int rows = 0;                 // las que dice quien lee
    const char* open = nullptr;   // el grupo en el que estamos
    bool visible = false;
    for (const asset::PlantKind kind : grassSpeciesOrder()) {
        const auto i = static_cast<std::size_t>(kind);
        const GrassSpeciesInfo& info = kSpecies[i];
        if (open == nullptr || info.group != open) {
            if (visible) v.endGroup();
            open = info.group;
            visible = v.beginGroup(open, false);
        }
        if (!visible) continue;
        const SpeciesKeys& keys = speciesKeys(i);
        const bool own = mix == GrassMix::Species;
        if (v.writer() && !species[i].on && species[i].amount == 1.0f && species[i].size == 1.0f) {
            v.field({keys.on.c_str(), info.label, info.help}, species[i].on);  // apagada y sin tocar: basta con eso
            continue;
        }
        GrassSpecies other = shown[i];
        GrassSpecies& state = own ? species[i] : other;
        const bool changed = v.toggleRow({keys.on.c_str(), info.label, info.help}, state.on,
                                         {keys.amount.c_str(), "  Cantidad", "Cantidad: 1 = lo normal en ella"}, state.amount,
                                         ecs::FloatRange{0.0f, 5.0f, 0.01f, "Cant. %.2f"},
                                         {keys.size.c_str(), "  Tamano", "Tamano: 1 = el suyo; cada planta varia a su alrededor"}, state.size,
                                         ecs::FloatRange{0.2f, 3.0f, 0.01f, "Tam. %.2f"});
        told |= changed;
        rows += changed ? 1 : 0;
        if (!own && changed && !(state == shown[i])) {
            setSpecies(kind, state);
            shown = species;
        }
    }
    if (visible) v.endGroup();
    // Un script cambia un campo mandando el componente entero: si con la mezcla
    // llegan todas las especies, son las que habia antes, y manda la mezcla.
    if (prepared && rows == asset::kPlantKindCount) species = mixed;
    return told;
}

gfx::GrassDesc Grass::desc() const {
    gfx::GrassDesc d;
    d.enabled = true;
    d.layer = layer;
    d.threshold = threshold;
    d.dry_layer = dry_layer;
    d.density = density;
    d.max_distance = max_distance;
    d.far_distance = far_distance;
    d.near_distance = detail_distance;
    d.height = height;
    d.height_variation = height_variation;
    d.width = width;
    // Escenas guardadas con los valores de fabrica de antes (0.028 m y 70 por
    // m2, briznas anchas: "de papel"): si nadie los toco, los de ahora (finas
    // y muchas: pelo). Lo que el usuario cambio se respeta.
    if (std::abs(width - 0.028f) < 1e-5f && std::abs(density - 70.0f) < 1e-3f) {
        d.width = 0.007f;
        d.density = 500.0f;
    }
    d.bend = bend;
    d.base_color = base_color;
    d.tip_color = tip_color;
    d.dry_color = dry_color;
    d.color_variation = color_variation;
    d.wind = wind;
    d.wind_direction = wind_direction;
    d.interaction = interaction;
    d.max_blades = static_cast<std::uint32_t>(std::max(max_blades, 10000));
    d.plant_density = plant_density;
    d.plant_size = plant_size;
    d.plant_distance = plant_distance;
    d.moisture = moisture;
    if (mix == GrassMix::Species) {
        // Cada especie trae las suyas por m2: encender otra no quita de las demas.
        d.plants = plantsInUse();
        d.plant_density = 0.0f;
        for (const gfx::GrassPlant& p : d.plants) d.plant_density += p.weight;
    } else if (plant_density > 0.0f) {
        d.plants = plantsInUse();
    }
    if (d.plants.size() > gfx::kMaxGrassPlants) d.plants.resize(gfx::kMaxGrassPlants);
    return d;
}

void registerFoliageComponents() {
    ecs::ComponentRegistry& registry = ecs::ComponentRegistry::instance();
    if (registry.find("Foliage") == nullptr) {
        registry.registerComponent<Foliage>("Foliage", "Vegetacion (bosque instanciado)", "Entorno");
    }
    if (registry.find("Grass") == nullptr) {
        registry.registerComponent<Grass>("Grass", "Hierba (en un terreno)", "Entorno");
    }
}

}  // namespace cramion::foliage
