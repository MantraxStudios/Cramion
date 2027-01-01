// Hierba y plantas de los terrenos (la mitad de TerrainPass que las genera y
// las dibuja). Nada en la CPU por brizna ni por planta: cada frame la GPU las
// reparte alrededor de la camara (grass_cull.comp, plant_cull.comp) sobre las
// teselas que se ven.
//
//   - Briznas: millones de hojas sin malla, en matas, con la densidad en
//     PANTALLA constante (menos y mas anchas con la distancia, en la misma
//     proporcion). Cuatro listas segun el detalle.
//   - Plantas: las mallas de asset::PlantGenerator (hierba alta, trebol,
//     helechos, juncos, flores, cardos, arbustos, zarzas, lo caido...), elegidas
//     por la mezcla del terreno y por el sitio (capa, humedad, pendiente, altura,
//     borde del bosque). Las de cada tipo se hacen la primera vez que sale en una
//     mezcla: no se carga ni ocupa memoria lo que no esta encendido.
//   - El suelo sigue siendo el mismo prado donde ya no hay briznas
//     (terrain.frag con los parametros de grassFloor).
//   - La sombra del sol de las plantas: otro reparto, por zona y no por lo que
//     se ve, a tres mapas de profundidad propios (planPlantShadow).
//
// Un "campo" son los buffers de una descripcion de hierba: todas las teselas
// con la misma (las de un TerrainGrid) comparten uno, con sitio para lo que
// cabe a la vista. Antes cada tesela tenia el suyo de 96 MB.

#include "CramionFX/asset/PlantGenerator.h"
#include "CramionFX/vk/PipelineBatch.h"
#include "CramionFX/asset/TreeGenerator.h"
#include "CramionFX/vk/FoliagePass.h"
#include "CramionFX/vk/GBuffer.h"
#include "CramionFX/vk/TerrainPass.h"
#include "CramionFX/vk/VulkanCompat.h"
#include "CramionFX/vk/VulkanDevice.h"
#include "CramionFX/vk/VulkanShader.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <functional>
#include <iostream>
#include <memory>
#include <utility>
#include <vector>

namespace cramion::gfx {

namespace {

// Deben coincidir con grass_common.glsl.
constexpr std::uint32_t kMaxGrassInteractors = 32;
constexpr std::uint32_t kMaxGrassWater = 24;
constexpr int kCanopySide = 64;
constexpr float kCanopyCell = 3.0f;  // m
constexpr std::uint32_t kGrassLists = 4;
constexpr std::uint32_t kMaxGrassSegments = 8;
// Manojos (grass.vert): cada brizna de la lista dibuja varias. Sus indices van
// detras de los de una sola, un bloque por numero de tramos; los vertices de
// cada brizna del manojo empiezan en un multiplo de 32.
constexpr std::uint32_t kMaxGrassBunch = 4;
constexpr std::uint32_t kMaxBunchSegments = 4;
constexpr std::uint32_t bunchFirstIndex(std::uint32_t segments) {
    return (kMaxGrassSegments + 1) * 6 + kMaxGrassBunch * 3 * segments * segments;
}

struct GpuGrassPlant {
    core::Vec4 tint;
    core::Vec4 grow;
    core::Vec4 place;
    core::Vec4 range;
    core::Vec4 size;
    core::Vec4 body;
    core::Vec4 site;
};
struct GpuGrassParams {
    core::Vec4 rings;
    core::Vec4 lists;
    std::uint32_t capacity[4];
    core::Vec4 shape;
    core::Vec4 base_color;
    core::Vec4 tip_color;
    core::Vec4 dry_color;
    core::Vec4 wind;
    core::Vec4 camera_pos;
    core::Vec4 origin;
    std::int32_t layers[4];
    std::int32_t plant_info[4];
    core::Vec4 plant_cells;
    core::Vec4 plant_rates;
    core::Vec4 sun;
    core::Mat4 view_projection;
    core::Vec4 interactors[kMaxGrassInteractors];
    core::Vec4 water[kMaxGrassWater * 2];
    GpuGrassPlant plants[kMaxGrassPlants];
    core::Vec4 canopy;
    std::uint32_t canopy_cells[kCanopySide * kCanopySide / 4];
    core::Vec4 shadow[6];
};
static_assert(sizeof(GpuGrassParams) == 16 * (15 + 4 + kMaxGrassInteractors + kMaxGrassWater * 2 + 7 * kMaxGrassPlants + 1 + 6) +
                                            kCanopySide * kCanopySide,
              "GpuGrassParams debe coincidir con GrassParams (std140)");
constexpr vk::DeviceSize kBladeBytes = 20;     // GrassBlade
constexpr vk::DeviceSize kPlantBytes = 32;     // PlantInstance
constexpr std::uint32_t kPlantDraws =
    static_cast<std::uint32_t>(asset::kPlantKindCount * asset::kPlantVariants * asset::kPlantLods);
constexpr std::uint32_t kDrawsPerKind = static_cast<std::uint32_t>(asset::kPlantVariants * asset::kPlantLods);

struct DrawIndexed {
    std::uint32_t index_count;
    std::uint32_t instance_count;
    std::uint32_t first_index;
    std::int32_t vertex_offset;
    std::uint32_t first_instance;
};
// plant_common.glsl: los comandos, un contador por comando y el total.
constexpr vk::DeviceSize kPlantDrawBytes = kPlantDraws * (sizeof(DrawIndexed) + 4) + 4;
struct GpuPlantMesh {
    std::uint32_t index_count;
    std::uint32_t first_index;
    std::int32_t vertex_offset;
    float height;
};

struct CullPush {
    std::int32_t first[2];
    std::uint32_t cells[2];
    std::uint32_t ring;           // el anillo de las briznas o la rejilla de las plantas (0..kPlantGrids-1)
    std::uint32_t shadow = 0;     // plantas: 0 = las que se ven, 1 + i = las del mapa de sombra i
    std::uint32_t capacity = 0;   // plantas: las que caben en esa lista
};
struct SortPush {
    std::uint32_t stage;
    std::uint32_t capacity;
};

// Las rejillas de las plantas (plant_cull.comp): pequenas, grandes y arbustos.
constexpr std::size_t kPlantGrids = 3;

// --- Los mapas de sombra de las plantas (plant_shadow.glsl) ---
constexpr std::uint32_t kPlantShadowMaps = 3;
constexpr vk::Format kPlantShadowFormat = vk::Format::eD16Unorm;  // (milimetros: sobra)
// Lado (m): lo que se pisa, con las hojas; el jardin de alrededor; y hasta donde
// una mata todavia se distingue.
constexpr std::array<float, kPlantShadowMaps> kPlantShadowSize = {14.0f, 56.0f, 190.0f};
// Lo que se anade al alto, que con el sol bajo se aplasta (cuestas y plantas altas).
constexpr std::array<float, kPlantShadowMaps> kPlantShadowMargin = {2.5f, 6.0f, 15.0f};
constexpr float kPlantShadowDepth = 60.0f;  // m, ademas de su ancho
// Las que caben en cada uno (las bajas no se pintan: plant_cull.comp).
constexpr std::array<std::uint32_t, kPlantShadowMaps> kPlantShadowCapacity = {8192, 16384, 24576};
// Cada cuantos frames se rehace: lo de lejos se mece menos de un texel.
constexpr std::array<std::uint32_t, kPlantShadowMaps> kPlantShadowEvery = {1, 2, 4};

// Lo que cambia con el nivel del hardware. La referencia es Alto: la densidad
// y la anchura del usuario a `reference` metros (10); hasta `full` (5), mas
// densa y mas fina en la misma proporcion.
//
// Bajo dibuja manojos de tres briznas finas: con las mismas cuentas en la GPU
// se ve un prado, y no palitos sueltos.
//
//   Nivel   completa  referencia  densidad  hasta     listas (m)     tramos
//   Bajo    2.5       5           x0.28     45        4 / 10 / 22    3 1 0 0 (x3)
//   Medio   3.5       7           x0.6      80        6 / 14 / 32    5 3 1 0
//   Alto    5         10          x1        usuario   8 / 20 / 45    7 3 1 0
//   Ultra   7         13          x1.25     usuario   11 / 27 / 60   8 4 2 0
struct GrassRange {
    float spacing = 0.02f;
    float full = 5.0f;
    float reference = 10.0f;
    float max_distance = 150.0f;
    float fade_start = 110.0f;
    float width = 0.007f;    // a `reference` metros
    float density = 2000.0f; // briznas por m2 de cerca
    std::array<float, 3> list_end{8.0f, 20.0f, 45.0f};
    std::array<std::uint32_t, kGrassLists> segments{7, 3, 1, 0};
    std::uint32_t bunch = 1;  // briznas de cada manojo (hasta kMaxGrassBunch)
    std::array<std::uint32_t, kGrassLists> capacity{};
    std::uint32_t rings = 5;
    float extinction = 2.0f;  // cuanto cesped se cruza por metro (1/m)
    float leaf_area = 2.0f;   // m2 de hoja por m2 de suelo, de cerca
    // Plantas. Tres rejillas: la de las pequenas, la de las grandes y la de los arbustos.
    float plant_scale = 1.0f;     // de sus distancias
    float plant_limit = 1000.0f;  // como mucho hasta aqui (m)
    int plant_lod = 0;            // nivel minimo
    float plant_density = 0.0f;   // por m2
    std::array<float, kPlantGrids> plant_cell{0.6f, 1.2f, 2.4f};  // lado de la celda (m)
    std::array<float, kPlantGrids> plant_reach{};                 // hasta donde llega la que mas (0 = ninguna)
    float bush_height = 2.0f;  // lo que mide y lo que ocupa el mayor arbusto (m)
    float bush_radius = 1.2f;
    bool low_patches = false;  // hay plantas bajas: rodales de hierba corta donde crecen
    std::uint32_t plant_capacity = 0;
};

// Como vive cada tipo: hasta donde se ve con cada nivel (m, en Alto, a tamano
// 1), de que rejilla sale, cuanta agua aguanta sobre el pie, cuanto cede al
// viento y donde crece mas.
struct PlantHabit {
    float near_end;  // hasta aqui, todo el detalle
    float mid_end;   // hasta aqui, el medio
    float low_end;   // hasta aqui, el tercero (0 = no tiene cuarto)
    float far_end;   // hasta aqui se dibuja
    int grid;        // 0 pequenas, 1 grandes, 2 arbustos
    float wade;
    float give;      // 1 = como la hierba, 0 = no se mueve
    // Cuanto mas crece (0 = le da igual, -1 = nada): bajo las copas, al borde del
    // bosque, en hondonadas y barrancos y en las lindes de la hierba.
    float canopy, edge, hollow, border;
};
PlantHabit plantHabit(int kind) {
    static constexpr std::array<PlantHabit, asset::kPlantKindCount> kHabits = {{
        {4.5f, 13.0f, 0.0f, 30.0f, 0, -0.02f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f},     // hierba corta
        {7.0f, 22.0f, 0.0f, 110.0f, 1, 0.02f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f},     // hierba alta
        {6.5f, 20.0f, 0.0f, 95.0f, 1, -0.02f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f},     // mata seca
        {4.5f, 12.0f, 0.0f, 28.0f, 0, -0.02f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f},     // trebol
        {5.5f, 15.0f, 0.0f, 38.0f, 0, -0.02f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f},     // hoja ancha
        {7.0f, 20.0f, 0.0f, 100.0f, 1, -0.02f, 1.0f, 4.0f, 0.0f, 0.0f, 0.0f},    // helecho
        {7.0f, 20.0f, 0.0f, 100.0f, 1, 0.3f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f},      // junco
        {9.0f, 28.0f, 0.0f, 150.0f, 1, 0.75f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f},     // espadana
        {5.0f, 14.0f, 0.0f, 42.0f, 0, -0.02f, 1.0f, -0.85f, 0.0f, 0.0f, 0.0f},   // margarita
        {5.5f, 16.0f, 0.0f, 55.0f, 0, -0.02f, 1.0f, -0.85f, 0.0f, 0.0f, 0.0f},   // amapola
        {5.0f, 14.0f, 0.0f, 42.0f, 0, 0.0f, 1.0f, -0.85f, 0.0f, 0.0f, 0.0f},     // boton de oro
        {5.5f, 17.0f, 0.0f, 60.0f, 0, -0.02f, 1.0f, -0.85f, 0.0f, 0.0f, 0.0f},   // espliego
        {6.5f, 20.0f, 0.0f, 75.0f, 1, -0.02f, 1.0f, -0.85f, 0.0f, 0.0f, 0.0f},   // cardo
        {6.5f, 20.0f, 0.0f, 75.0f, 1, -0.02f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f},     // ortiga
        {5.5f, 17.0f, 0.0f, 85.0f, 1, -0.02f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f},     // brezo
        {8.0f, 19.0f, 45.0f, 150.0f, 1, -0.02f, 0.4f, 0.0f, 0.0f, 0.0f, 0.0f},    // arbustillo
        {10.0f, 20.5f, 50.0f, 190.0f, 2, -0.02f, 0.22f, 0.2f, 1.2f, 0.4f, 0.5f},  // boj, lentisco
        {10.0f, 20.0f, 48.0f, 180.0f, 2, -0.02f, 0.28f, -0.6f, 0.8f, 0.0f, 0.6f}, // jara
        {10.0f, 22.0f, 53.0f, 200.0f, 2, -0.02f, 0.4f, -0.7f, 0.5f, 0.0f, 0.8f},  // retama
        {8.5f, 18.0f, 45.0f, 170.0f, 2, -0.02f, 0.15f, -0.8f, 0.4f, 0.0f, 0.6f},  // aulaga
        {11.5f, 25.0f, 62.0f, 230.0f, 2, -0.02f, 0.2f, -0.2f, 2.0f, 0.6f, 0.8f},  // espino
        {8.5f, 18.0f, 44.0f, 150.0f, 2, -0.02f, 0.25f, -0.8f, 0.2f, 0.0f, 0.5f},  // romero
        {9.5f, 20.5f, 53.0f, 200.0f, 2, -0.02f, 0.3f, 0.2f, 1.5f, 0.6f, 0.3f},   // brezo alto
        {11.5f, 25.0f, 62.0f, 230.0f, 2, 0.25f, 0.4f, -0.3f, 0.4f, 1.0f, 0.0f},   // sauce de ribera
        {10.5f, 21.0f, 50.0f, 170.0f, 2, -0.02f, 0.45f, 1.5f, 2.0f, 0.0f, 0.0f},  // brote de arbol
        {10.0f, 21.0f, 48.0f, 170.0f, 2, -0.02f, 0.25f, 0.4f, 2.2f, 1.0f, 1.2f},  // zarza
        {5.0f, 14.0f, 0.0f, 35.0f, 1, -0.02f, 0.08f, 3.0f, 0.6f, 0.2f, 0.0f},    // hiedra
        {10.5f, 25.0f, 62.0f, 140.0f, 1, -0.02f, 0.5f, 3.5f, 1.6f, 0.5f, 0.0f},   // helecho grande
        {10.5f, 26.0f, 70.0f, 190.0f, 1, 0.9f, 0.9f, -0.6f, 0.0f, 0.5f, 0.0f},    // cana
        {10.5f, 24.0f, 62.0f, 150.0f, 1, -0.02f, 0.9f, -0.6f, 0.2f, 0.3f, 0.0f},  // macolla alta
        {5.0f, 14.0f, 0.0f, 70.0f, 1, -0.02f, 0.0f, 3.5f, 1.0f, 0.3f, 0.0f},     // ramas secas
        {3.5f, 8.0f, 0.0f, 20.0f, 0, -0.02f, 0.0f, 4.0f, 1.0f, 0.0f, 0.0f},      // ramitas
        {4.0f, 10.0f, 0.0f, 38.0f, 0, -0.02f, 0.0f, 5.0f, 1.2f, 0.6f, 0.0f},     // hojarasca
        {3.5f, 9.0f, 0.0f, 22.0f, 0, -0.02f, 0.0f, 5.0f, 0.6f, 0.0f, 0.0f},      // pinas
        {3.5f, 9.0f, 0.0f, 22.0f, 0, -0.02f, 0.0f, 4.0f, 1.0f, 0.5f, 0.0f},      // setas
        {4.5f, 13.0f, 0.0f, 80.0f, 1, 0.5f, 0.0f, 0.0f, 0.0f, 0.4f, 1.0f},       // piedras sueltas
        {3.5f, 9.0f, 0.0f, 26.0f, 0, 0.6f, 0.0f, 0.0f, 0.0f, 0.6f, 1.2f},        // guijarros
    }};
    return kHabits[static_cast<std::size_t>(std::clamp(kind, 0, asset::kPlantKindCount - 1))];
}
// Se estira hasta asomar del cesped (flores y hierbas altas).
bool plantRises(int kind) {
    return kind == static_cast<int>(asset::PlantKind::TallGrass) ||
           (kind >= static_cast<int>(asset::PlantKind::Daisy) && kind <= static_cast<int>(asset::PlantKind::Nettle));
}
// Lo mas que miden y ocupan los arbustos, a tamano 1 (m): con lo que varia cada uno.
constexpr float kBushHeight = 3.0f;
constexpr float kBushRadius = 2.1f;
float plantSize(const GrassDesc& g, const GrassPlant& plant) {
    return std::clamp(plant.size, 0.05f, 6.0f) * std::clamp(g.plant_size, 0.05f, 6.0f);
}

GrassRange grassRangeFor(HardwareTier tier, const GrassDesc& g) {
    GrassRange r;
    // (250 m: hasta donde llegan las posiciones empaquetadas de las briznas.)
    constexpr float kReach = 250.0f;
    const float user_max = std::clamp(std::max(g.max_distance, g.far_distance), 4.0f, kReach);
    const float user_near = std::clamp(g.near_distance, 1.0f, 40.0f);
    float density_scale = 1.0f;
    float list_scale = 1.0f;
    float plant_density = 1.0f;
    float budget = 60000.0f;  // plantas a la vista
    switch (tier) {
        case HardwareTier::Low:
            density_scale = 0.28f;
            r.full = 2.5f;
            r.reference = std::min(user_near, 5.0f);
            r.max_distance = std::min(user_max, 45.0f);
            list_scale = 0.5f;
            r.segments = {3, 1, 0, 0};
            r.bunch = 3;
            r.plant_scale = 0.45f;
            plant_density = 0.5f;
            r.plant_limit = 26.0f;
            r.plant_lod = 1;
            budget = 12000.0f;
            break;
        case HardwareTier::Medium:
            density_scale = 0.6f;
            r.full = 3.5f;
            r.reference = std::min(user_near, 7.0f);
            r.max_distance = std::min(user_max, 80.0f);
            list_scale = 0.7f;
            r.segments = {5, 3, 1, 0};
            r.plant_scale = 0.7f;
            plant_density = 0.8f;
            r.plant_limit = 60.0f;
            budget = 30000.0f;
            break;
        case HardwareTier::High:
            r.reference = std::min(user_near, 10.0f);
            r.max_distance = user_max;
            break;
        case HardwareTier::Ultra:
            density_scale = 1.25f;
            r.full = 7.0f;
            r.reference = std::min(user_near * 1.3f, 13.0f);
            r.max_distance = std::min(user_max * 1.3f, kReach);
            list_scale = 1.35f;
            r.segments = {kMaxGrassSegments, 4, 2, 0};
            r.plant_scale = 1.3f;
            budget = 90000.0f;
            break;
    }
    r.full = std::min(r.full, r.reference);
    r.width = std::max(g.width, 0.0005f) / std::sqrt(density_scale);
    const float asked = std::clamp(g.density, 0.01f, 4000.0f) * density_scale;
    const float ratio = r.reference / r.full;
    r.density = asked * ratio * ratio;
    // Lo que cuesta un anillo es su numero de celdas (16 x densidad x full^2):
    // con densidades enormes, menos briznas y mas anchas.
    const auto thin = [&](float by) {
        if (by <= 1.0f) return;
        r.density /= by;
        r.width *= std::sqrt(by);
    };
    thin(r.density * r.full * r.full / 110000.0f);
    r.max_distance = std::max(r.max_distance, r.full * 1.5f);
    for (std::size_t i = 0; i < r.list_end.size(); ++i) {
        r.list_end[i] = std::min(r.list_end[i] * list_scale, r.max_distance * (0.7f + 0.1f * static_cast<float>(i)));
    }
    r.fade_start = std::max(r.max_distance * 0.62f, r.full);

    // Cuantas caben: la parte de cada corona que entra en la vista en el peor
    // caso (95 grados de campo y mirando al suelo), con holgura.
    const auto inside = [&](float to) {
        const float core = std::min(to, r.full);
        float area = 3.14159265f * core * core;
        if (to > r.full) area += 6.2831853f * r.full * r.full * std::log(to / r.full);
        return area * r.density;
    };
    const std::array<float, kGrassLists + 1> ends = {0.0f, r.list_end[0], r.list_end[1], r.list_end[2], r.max_distance};
    const std::array<float, kGrassLists> share = {0.75f, 0.55f, 0.45f, 0.42f};
    const auto count = [&](std::uint32_t list) { return (inside(ends[list + 1]) - inside(ends[list])) * share[list]; };
    float total = 0.0f;
    for (std::uint32_t list = 0; list < kGrassLists; ++list) total += count(list);
    const float limit = static_cast<float>(std::clamp<std::uint32_t>(g.max_blades, 10000, 8000000));
    thin(total * 1.08f / limit);
    for (std::uint32_t list = 0; list < kGrassLists; ++list) {
        r.capacity[list] = static_cast<std::uint32_t>(std::max(count(list) * 1.08f, 256.0f));
    }
    r.spacing = 1.0f / std::sqrt(std::max(r.density, 0.01f));
    r.rings = 1;
    while (r.full * std::exp2(static_cast<float>(r.rings)) < r.max_distance && r.rings < 9) ++r.rings;

    // Extincion y area de hoja: del cesped pedido (no cambian con el nivel).
    const float height = std::max(g.height, 0.02f);
    const float leaf = std::max(g.density, 0.01f) * std::max(g.width, 0.0005f) * 0.6f;  // m2 de hoja por m3
    r.extinction = std::clamp(leaf, 0.5f, 12.0f);
    r.leaf_area = std::clamp(leaf * height * ratio, 0.2f, 8.0f);

    // Plantas: cada rejilla, con celdas que casi nunca pidan mas de una.
    r.plant_scale *= std::clamp(g.plant_distance, 0.0f, 3.0f);
    r.plant_density = std::clamp(g.plant_density, 0.0f, 40.0f) * plant_density;
    const std::size_t plants = std::min<std::size_t>(g.plants.size(), kMaxGrassPlants);
    float weights = 0.0f;
    std::array<float, kPlantGrids> share_of{};
    float low_share = 0.0f;
    float largest = 0.0f;
    for (std::size_t i = 0; i < plants; ++i) {
        const GrassPlant& plant = g.plants[i];
        if (!(plant.weight > 0.0f)) continue;
        const PlantHabit habit = plantHabit(plant.kind);
        const auto grid = static_cast<std::size_t>(habit.grid);
        weights += plant.weight;
        share_of[grid] += plant.weight;
        if (grid == 0 && habit.give > 0.0f) low_share += plant.weight;
        if (grid == 2) largest = std::max(largest, plantSize(g, plant));
        // Las mas altas se ven desde mas lejos.
        r.plant_reach[grid] = std::max(r.plant_reach[grid], std::min(habit.far_end * r.plant_scale * std::sqrt(plantSize(g, plant)),
                                                                     r.plant_limit));
    }
    if (weights > 0.0f && r.plant_density > 0.0f && r.plant_scale > 0.0f) {
        const std::array<float, kPlantGrids> smallest = {0.16f, 0.3f, 0.8f};
        for (std::size_t grid = 0; grid < kPlantGrids; ++grid) {
            const float asked_here = r.plant_density * share_of[grid] / weights;
            r.plant_cell[grid] = std::clamp(std::sqrt(0.33f / std::max(asked_here, 1e-3f)), smallest[grid], r.plant_cell[grid]);
        }
        r.plant_capacity = static_cast<std::uint32_t>(budget);
        r.low_patches = low_share > 0.0f;
        r.bush_height = kBushHeight * std::max(largest, 0.2f);
        r.bush_radius = kBushRadius * std::max(largest, 0.2f);
    }
    return r;
}

// Rectangulo del suelo (x, z) que puede verse hasta `reach` metros: la camara
// y lo que alcanza una rejilla de 3 x 3 rayos de la pantalla, con holgura.
struct GroundRect {
    float x0 = 0.0f, z0 = 0.0f, x1 = 0.0f, z1 = 0.0f;
    bool empty() const { return x1 <= x0 || z1 <= z0; }
};
GroundRect intersect(const GroundRect& a, const GroundRect& b) {
    return {std::max(a.x0, b.x0), std::max(a.z0, b.z0), std::min(a.x1, b.x1), std::min(a.z1, b.z1)};
}
// (`margin`: lo que asoma desde fuera, matas y viento.)
GroundRect visibleGround(const core::Mat4& view_projection, const core::Vec3& camera, float reach, float margin = 1.2f) {
    const GroundRect all{camera.x - reach, camera.z - reach, camera.x + reach, camera.z + reach};
    const auto row = [&](int r) {
        return core::Vec3{view_projection.m[0][r], view_projection.m[1][r], view_projection.m[2][r]};
    };
    const core::Vec3 right = row(0);
    const core::Vec3 up = row(1);
    const core::Vec3 forward = row(3);
    if (core::length(forward) < 1e-5f) return all;  // ortografica
    GroundRect rect{camera.x, camera.z, camera.x, camera.z};
    for (int iy = -1; iy <= 1; ++iy) {
        for (int ix = -1; ix <= 1; ++ix) {
            // El rayo de ese punto de la pantalla: perpendicular a sus dos planos.
            core::Vec3 d = core::cross(right - forward * static_cast<float>(ix), up - forward * static_cast<float>(iy));
            const float length = core::length(d);
            if (!(length > 1e-9f)) return all;
            d = d * ((core::dot(d, forward) < 0.0f ? -1.2f : 1.2f) * reach / length);
            rect.x0 = std::min(rect.x0, camera.x + d.x);
            rect.z0 = std::min(rect.z0, camera.z + d.z);
            rect.x1 = std::max(rect.x1, camera.x + d.x);
            rect.z1 = std::max(rect.z1, camera.z + d.z);
        }
    }
    rect.x0 -= margin;
    rect.z0 -= margin;
    rect.x1 += margin;
    rect.z1 += margin;
    return intersect(rect, all);
}

std::uint64_t mixBits(std::uint64_t signature, std::uint32_t bits) { return (signature ^ bits) * 1099511628211ull; }
std::uint64_t mixFloat(std::uint64_t signature, float f) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &f, sizeof(bits));
    return mixBits(signature, bits);
}

// Todo lo que distingue una hierba de otra.
std::uint64_t grassSignature(const GrassDesc& g, std::uint32_t render_layers) {
    std::uint64_t s = mixBits(1469598103934665603ull, render_layers);
    s = mixBits(s, static_cast<std::uint32_t>(g.layer));
    s = mixBits(s, static_cast<std::uint32_t>(g.dry_layer));
    s = mixBits(s, g.max_blades);
    for (const float f : {g.threshold, g.density, g.max_distance, g.near_distance, g.far_distance, g.height,
                          g.height_variation, g.width, g.bend, g.base_color.x, g.base_color.y, g.base_color.z,
                          g.tip_color.x, g.tip_color.y, g.tip_color.z, g.dry_color.x, g.dry_color.y, g.dry_color.z,
                          g.color_variation, g.wind, g.wind_direction, g.interaction, g.plant_density, g.plant_size,
                          g.plant_distance, g.moisture}) {
        s = mixFloat(s, f);
    }
    for (const GrassPlant& p : g.plants) {
        s = mixBits(s, static_cast<std::uint32_t>(p.kind));
        s = mixBits(s, static_cast<std::uint32_t>(p.layer));
        for (const float f : {p.weight, p.size, p.tint.x, p.tint.y, p.tint.z, p.patches, p.patch_size, p.moisture,
                              p.max_slope, p.min_height, p.max_height}) {
            s = mixFloat(s, f);
        }
    }
    return s;
}

// Un hilo por celda de una rejilla del mundo (grass_cull.comp, plant_cull.comp).
void dispatchCells(const vk::raii::CommandBuffer& cmd, const vk::raii::PipelineLayout& layout, const GroundRect& rect,
                   float cell, std::uint32_t ring, std::uint32_t shadow = 0, std::uint32_t capacity = 0) {
    if (rect.empty()) return;
    CullPush push{};
    push.first[0] = static_cast<std::int32_t>(std::floor(rect.x0 / cell));
    push.first[1] = static_cast<std::int32_t>(std::floor(rect.z0 / cell));
    push.cells[0] = static_cast<std::uint32_t>(static_cast<std::int32_t>(std::floor(rect.x1 / cell)) - push.first[0] + 1);
    push.cells[1] = static_cast<std::uint32_t>(static_cast<std::int32_t>(std::floor(rect.z1 / cell)) - push.first[1] + 1);
    push.ring = ring;
    push.shadow = shadow;
    push.capacity = capacity;
    cmd.pushConstants<CullPush>(*layout, vk::ShaderStageFlagBits::eCompute, 0, push);
    cmd.dispatch((push.cells[0] + 7) / 8, (push.cells[1] + 7) / 8, 1);
}

void memoryBarrier(const vk::raii::CommandBuffer& cmd, vk::PipelineStageFlags2 src_stage, vk::AccessFlags2 src_access,
                   vk::PipelineStageFlags2 dst_stage, vk::AccessFlags2 dst_access) {
    vk::MemoryBarrier2 b{};
    b.srcStageMask = src_stage;
    b.srcAccessMask = src_access;
    b.dstStageMask = dst_stage;
    b.dstAccessMask = dst_access;
    compat::pipelineBarrier(cmd, vk::DependencyInfo{}.setMemoryBarriers(b));
}

// Unas capas del dibujo de las ramitas, de un uso a otro (`before`: en el que
// estaban; sin definir = recien creadas).
void turnClusters(const vk::raii::CommandBuffer& cmd, vk::Image image, const vk::ImageSubresourceRange& range,
                  vk::ImageLayout before, vk::ImageLayout from, vk::ImageLayout to) {
    const auto stage = [](vk::ImageLayout layout) -> vk::PipelineStageFlags2 {
        if (layout == vk::ImageLayout::eTransferDstOptimal) return vk::PipelineStageFlagBits2::eTransfer;
        if (layout == vk::ImageLayout::eShaderReadOnlyOptimal) return vk::PipelineStageFlagBits2::eFragmentShader;
        return vk::PipelineStageFlagBits2::eNone;
    };
    const auto access = [](vk::ImageLayout layout) -> vk::AccessFlags2 {
        if (layout == vk::ImageLayout::eTransferDstOptimal) return vk::AccessFlagBits2::eTransferWrite;
        if (layout == vk::ImageLayout::eShaderReadOnlyOptimal) return vk::AccessFlagBits2::eShaderSampledRead;
        return vk::AccessFlagBits2::eNone;
    };
    vk::ImageMemoryBarrier2 b{};
    b.srcStageMask = stage(before);
    b.srcAccessMask = access(before);
    b.dstStageMask = stage(to);
    b.dstAccessMask = access(to);
    b.oldLayout = from;
    b.newLayout = to;
    b.image = image;
    b.subresourceRange = range;
    compat::pipelineBarrier(cmd, vk::DependencyInfo{}.setImageMemoryBarriers(b));
}

}  // namespace

// Los recursos de la GPU de la hierba.
struct TerrainPass::GrassSystem {
    struct Field {
        std::uint64_t signature = 0;
        std::array<std::uint32_t, kGrassLists> capacity{};
        std::uint32_t plant_capacity = 0;
        VulkanBuffer blades;       // las cuatro listas seguidas
        VulkanBuffer args;         // cuatro comandos
        VulkanBuffer plants;       // las plantas a la vista, revueltas
        VulkanBuffer plant_draws;  // los comandos y sus contadores
        VulkanBuffer plant_order;  // las plantas, por comando
        std::vector<VulkanBuffer> params;  // uno por frame en vuelo
        vk::raii::DescriptorPool pool{nullptr};
        std::vector<vk::raii::DescriptorSet> sets;
        std::vector<vk::raii::DescriptorSet> plant_sets;
        std::uint32_t idle = 0;  // frames sin usarse
        // Las que dan sombra en cada mapa: otra lista, con la misma forma.
        struct ShadowList {
            VulkanBuffer plants;
            VulkanBuffer draws;
            VulkanBuffer order;
            std::vector<vk::raii::DescriptorSet> sets;
        };
        std::array<ShadowList, kPlantShadowMaps> shadow;
        // Lo de este frame.
        bool used = false;
        bool has_plants = false;
        std::vector<Terrain*> tiles;
        GrassRange range;
        std::uint32_t render_layers = 1u;
        std::uint64_t kinds = 0;  // un bit por tipo de planta de su mezcla que ya tiene mallas
        std::array<std::uint32_t, kGrassLists> segments{};
        std::uint32_t bunch = 1;
    };
    struct Retired {
        std::unique_ptr<Field> field;
        std::uint32_t frames = 0;
    };
    // Las mallas de un tipo de planta (sus formas y niveles) y, si lleva, sus
    // dibujos de ramitas: las hace una tarea y se copian sin esperar.
    struct KindMesh {
        VulkanBuffer geometry;  // los vertices y, detras, los indices
        vk::DeviceSize indices_at = 0;
        std::array<GpuPlantMesh, kDrawsPerKind> table{};
        float height = 0.0f;
        float radius = 0.0f;
        std::shared_ptr<GpuTicket> ticket;
        std::atomic<int> state{0};  // 0 haciendose, 1 enviadas, 2 fallo, 3 listas
        std::uint32_t idle = 0;     // frames sin salir en ninguna mezcla
    };
    struct Meshes {
        VulkanBuffer table;  // GpuPlantMesh de cada dibujo (a cero, los que aun no hay)
        // Los dibujos de las ramitas (asset::buildPlantCluster), una capa cada uno.
        vk::raii::DeviceMemory memory{nullptr};
        vk::raii::Image clusters{nullptr};
        vk::raii::ImageView view{nullptr};
        vk::raii::Sampler sampler{nullptr};
        GpuMemoryTicket memory_ticket;
        std::array<std::shared_ptr<KindMesh>, asset::kPlantKindCount> kinds;
    };
    struct RetiredMesh {
        std::shared_ptr<KindMesh> mesh;
        std::uint32_t frames = 0;
    };

    vk::raii::DescriptorSetLayout set_layout{nullptr};
    vk::raii::DescriptorSetLayout plant_set_layout{nullptr};
    vk::raii::PipelineLayout cull_layout{nullptr};
    vk::raii::PipelineLayout plant_cull_layout{nullptr};
    vk::raii::PipelineLayout plant_sort_layout{nullptr};
    vk::raii::PipelineLayout draw_layout{nullptr};
    vk::raii::PipelineLayout plant_draw_layout{nullptr};
    vk::raii::PipelineLayout plant_shadow_layout{nullptr};
    vk::raii::Pipeline cull{nullptr};
    vk::raii::Pipeline plant_cull{nullptr};
    vk::raii::Pipeline plant_sort{nullptr};
    vk::raii::Pipeline draw{nullptr};
    vk::raii::Pipeline plant_draw{nullptr};
    vk::raii::Pipeline plant_shadow{nullptr};  // nula en el modo compatible: sin sombra de las plantas
    // Las del pipeline PSX (TerrainPass::setPsx) y como se hacen.
    vk::raii::Pipeline psx_draw{nullptr};
    vk::raii::Pipeline psx_plant_draw{nullptr};
    std::function<void(GrassSystem&)> create_psx;
    VulkanBuffer indices;  // los de una brizna del mayor numero de tramos
    std::shared_ptr<Meshes> meshes;
    std::vector<std::unique_ptr<Field>> fields;
    std::vector<Retired> retired;
    std::vector<RetiredMesh> retired_meshes;
    // La vista del ultimo reparto.
    core::Mat4 view_projection{};
    core::Vec3 view_camera{};

    std::unique_ptr<Field> createField(const VulkanDevice& device, std::uint32_t frames,
                                       const std::array<std::uint32_t, kGrassLists>& capacity,
                                       std::uint32_t plant_capacity) const;
    void writePlantSets(const VulkanDevice& device, Field& field) const;
    // Los comandos de los tipos que hay en la mezcla de `field`, desde el nivel
    // `first_lod` (con la pipeline y los sets ya puestos).
    void drawKinds(const VulkanDevice& device, const vk::raii::CommandBuffer& cmd, const Field& field, const VulkanBuffer& draws,
                   int first_lod = 0) const;
    static std::shared_ptr<Meshes> createMeshes(const VulkanDevice& device);
    static void buildKind(const VulkanDevice& device, const std::shared_ptr<Meshes>& meshes, const std::shared_ptr<KindMesh>& mesh,
                          asset::PlantKind kind);
    // Las mallas de ese tipo, si ya estan; si no, se piden.
    const KindMesh* want(const VulkanDevice& device, int kind);
    // Un campo para `signature` con sitio para `range`: el mismo del frame
    // anterior, uno libre que sirva, o uno nuevo.
    Field* acquire(const VulkanDevice& device, std::uint32_t frames, std::uint64_t signature, const GrassRange& range,
                   std::uint32_t pool_size);
};

// Los tres mapas de la sombra de las plantas y como se miran.
struct TerrainPass::PlantShadowMaps {
    VulkanImage image;             // una capa por mapa
    std::uint32_t resolution = 0;  // 1 = nada que pintar: a plena luz
    vk::raii::Sampler sampler{nullptr};
    vk::PipelineStageFlags2 readers{};
    bool fresh = false;   // recien creada: sin contenido ni layout
    bool failed = false;  // no cupo: sin sombra
    struct Map {
        bool drawn = false;   // vale lo que tiene
        bool due = false;     // se rehace en este frame
        core::Vec3 camera{};  // donde estaba la camara al dibujarlo
    };
    std::array<Map, kPlantShadowMaps> maps;
    core::Vec3 to_sun{0.0f, 1.0f, 0.0f};  // con el que se dibujaron
    std::array<double, 3> world_origin{};
    std::uint32_t plants = 0;  // frames que quedan dando por hecho que hay plantas (recordGrassCull)
    std::uint32_t idle = 0;    // frames sin hacer falta
    std::uint32_t frame = 0;
    struct Old {
        VulkanImage image;
        std::uint32_t frames = 0;
    };
    std::vector<Old> retired;

    // Las capas [first, first + count) pasan de un uso a otro.
    void turn(const vk::raii::CommandBuffer& cmd, std::uint32_t first, std::uint32_t count, vk::PipelineStageFlags2 src_stage,
              vk::AccessFlags2 src_access, vk::PipelineStageFlags2 dst_stage, vk::AccessFlags2 dst_access, vk::ImageLayout from,
              vk::ImageLayout to) const {
        vk::ImageMemoryBarrier2 b{};
        b.srcStageMask = src_stage;
        b.srcAccessMask = src_access;
        b.dstStageMask = dst_stage;
        b.dstAccessMask = dst_access;
        b.oldLayout = from;
        b.newLayout = to;
        b.image = *image.handle();
        b.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eDepth, 0, 1, first, count};
        compat::pipelineBarrier(cmd, vk::DependencyInfo{}.setImageMemoryBarriers(b));
    }
    // Recien creada: todo al sol y lista para leer.
    void clear(const vk::raii::CommandBuffer& cmd) {
        if (!fresh) return;
        fresh = false;
        turn(cmd, 0, kPlantShadowMaps, {}, {}, vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferWrite,
             vk::ImageLayout::eUndefined, vk::ImageLayout::eTransferDstOptimal);
        cmd.clearDepthStencilImage(*image.handle(), vk::ImageLayout::eTransferDstOptimal, vk::ClearDepthStencilValue{1.0f, 0},
                                   vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eDepth, 0, 1, 0, kPlantShadowMaps});
        turn(cmd, 0, kPlantShadowMaps, vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferWrite, readers,
             vk::AccessFlagBits2::eShaderSampledRead, vk::ImageLayout::eTransferDstOptimal, compat::depthReadOnlyLayout());
    }
};

void TerrainPass::createGrassPipelines(const VulkanDevice& device, const vk::raii::DescriptorSetLayout& frame_layout,
                                       std::array<vk::Format, GBuffer::kColorAttachmentCount> gbuffer_formats,
                                       vk::Format depth_format) {
    plant_shadow_.reset();
    plant_shadow_params_ = {};
    if (!device.compatMode()) {
        plant_shadow_ = std::make_shared<PlantShadowMaps>();
        vk::SamplerCreateInfo info{};
        info.magFilter = vk::Filter::eLinear;
        info.minFilter = vk::Filter::eLinear;
        info.mipmapMode = vk::SamplerMipmapMode::eNearest;
        info.addressModeU = info.addressModeV = info.addressModeW = vk::SamplerAddressMode::eClampToBorder;
        info.borderColor = vk::BorderColor::eFloatOpaqueWhite;  // fuera del mapa, al sol
        info.compareEnable = VK_TRUE;
        info.compareOp = vk::CompareOp::eLessOrEqual;
        plant_shadow_->sampler = vk::raii::Sampler(device.handle(), info);
        // La iluminacion y, con rayos, lo que ellos tocan.
        plant_shadow_->readers = vk::PipelineStageFlagBits2::eFragmentShader;
        if (device.rayTracingSupported()) plant_shadow_->readers |= vk::PipelineStageFlagBits2::eComputeShader;
        if (device.rayTracingPipelineSupported()) plant_shadow_->readers |= vk::PipelineStageFlagBits2::eRayTracingShaderKHR;
        createPlantShadowMaps(1);
        device.submitOneTime([&](const vk::raii::CommandBuffer& cmd) { plant_shadow_->clear(cmd); });
    }
    if (!device.drawIndirectFirstInstanceSupported()) return;  // sin firstInstance (algunos moviles): sin hierba
    grass_ = std::make_shared<GrassSystem>();
    GrassSystem& s = *grass_;
    const auto compute = vk::ShaderStageFlagBits::eCompute;
    const auto vertex_stage = vk::ShaderStageFlagBits::eVertex;
    const vk::ShaderStageFlags all = compute | vertex_stage | vk::ShaderStageFlagBits::eFragment;
    const auto storage = vk::DescriptorType::eStorageBuffer;
    {
        const std::array<vk::DescriptorSetLayoutBinding, 3> bindings = {{
            {0, vk::DescriptorType::eUniformBuffer, 1, all},
            {1, storage, 1, compute | vertex_stage},  // briznas
            {2, storage, 1, compute},                 // comandos
        }};
        vk::DescriptorSetLayoutCreateInfo info{};
        info.setBindings(bindings);
        s.set_layout = vk::raii::DescriptorSetLayout(device.handle(), info);
    }
    {
        // (Cuatro storage buffers en el compute: el minimo de Vulkan.)
        const std::array<vk::DescriptorSetLayoutBinding, 6> bindings = {{
            {0, vk::DescriptorType::eUniformBuffer, 1, all},
            {1, storage, 1, compute | vertex_stage},  // plantas
            {2, storage, 1, compute},                 // comandos y contadores
            {3, storage, 1, compute | vertex_stage},  // orden
            {4, storage, 1, compute},                 // las mallas
            {5, vk::DescriptorType::eCombinedImageSampler, 1, vk::ShaderStageFlagBits::eFragment},  // ramitas
        }};
        vk::DescriptorSetLayoutCreateInfo info{};
        info.setBindings(bindings);
        s.plant_set_layout = vk::raii::DescriptorSetLayout(device.handle(), info);
    }

    const auto make_layout = [&](std::vector<vk::DescriptorSetLayout> sets, vk::ShaderStageFlags stages,
                                 std::uint32_t push_size) {
        const vk::PushConstantRange push{stages, 0, push_size};
        vk::PipelineLayoutCreateInfo info{};
        info.setSetLayouts(sets);
        if (push_size > 0) info.setPushConstantRanges(push);
        return vk::raii::PipelineLayout(device.handle(), info);
    };
    const auto make_compute = [&](const char* shader, const vk::raii::PipelineLayout& layout) {
        const vk::raii::ShaderModule module = shaders::loadModule(device, shader);
        vk::ComputePipelineCreateInfo info{};
        info.stage = vk::PipelineShaderStageCreateInfo{{}, compute, *module, "main"};
        info.layout = *layout;
        return compat::makeComputePipeline(device, info);
    };
    s.cull_layout = make_layout({*set_layout_, *s.set_layout}, compute, sizeof(CullPush));
    s.plant_cull_layout = make_layout({*set_layout_, *s.plant_set_layout}, compute, sizeof(CullPush));
    s.plant_sort_layout = make_layout({*s.plant_set_layout}, compute, sizeof(SortPush));
    PipelineBatch::into(s.cull, [&] { return make_compute("grass_cull.comp.spv", s.cull_layout); });
    PipelineBatch::into(s.plant_cull, [&] { return make_compute("plant_cull.comp.spv", s.plant_cull_layout); });
    PipelineBatch::into(s.plant_sort, [&] { return make_compute("plant_sort.comp.spv", s.plant_sort_layout); });

    // Dibujo: set 0 el del frame, set 1 el del campo.
    s.draw_layout = make_layout({*frame_layout, *s.set_layout}, vertex_stage, sizeof(std::uint32_t));
    s.plant_draw_layout = make_layout({*frame_layout, *s.plant_set_layout}, vertex_stage, 0);
    // `shadow`: solo la profundidad, desde el sol.
    const auto make_draw = [&device, vertex_stage, gbuffer_formats, depth_format](
                               const char* vertex_shader, const char* fragment_shader,
                               const vk::PipelineVertexInputStateCreateInfo& vertex_input,
                               const vk::raii::PipelineLayout& layout, bool shadow = false) {
        const vk::raii::ShaderModule vertex = shaders::loadModule(device, vertex_shader);
        const vk::raii::ShaderModule fragment = shaders::loadModule(device, fragment_shader);
        const std::array<vk::PipelineShaderStageCreateInfo, 2> stages = {{
            {{}, vertex_stage, *vertex, "main"},
            {{}, vk::ShaderStageFlagBits::eFragment, *fragment, "main"},
        }};
        vk::PipelineInputAssemblyStateCreateInfo input_assembly{};
        input_assembly.topology = vk::PrimitiveTopology::eTriangleList;
        vk::PipelineViewportStateCreateInfo viewport{};
        viewport.viewportCount = 1;
        viewport.scissorCount = 1;
        vk::PipelineRasterizationStateCreateInfo raster{};
        raster.polygonMode = vk::PolygonMode::eFill;
        raster.cullMode = vk::CullModeFlagBits::eNone;  // las hojas se ven por las dos caras
        raster.lineWidth = 1.0f;
        raster.depthClampEnable = shadow && device.depthClampSupported() ? VK_TRUE : VK_FALSE;
        vk::PipelineMultisampleStateCreateInfo multisample{};
        multisample.rasterizationSamples = vk::SampleCountFlagBits::e1;
        vk::PipelineDepthStencilStateCreateInfo depth{};
        depth.depthTestEnable = VK_TRUE;
        depth.depthWriteEnable = VK_TRUE;
        depth.depthCompareOp = vk::CompareOp::eLessOrEqual;
        std::array<vk::PipelineColorBlendAttachmentState, GBuffer::kColorAttachmentCount> blends{};
        for (auto& b : blends) {
            b.colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                               vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA;
        }
        vk::PipelineColorBlendStateCreateInfo blend{};
        blend.setAttachments(blends);
        const std::array<vk::DynamicState, 2> dynamic_states = {vk::DynamicState::eViewport, vk::DynamicState::eScissor};
        vk::PipelineDynamicStateCreateInfo dynamic{};
        dynamic.setDynamicStates(dynamic_states);
        vk::PipelineRenderingCreateInfo rendering{};
        rendering.setColorAttachmentFormats(gbuffer_formats);
        // Modo compatible: 4 destinos (GBuffer::activeColorAttachments).
        rendering.colorAttachmentCount = GBuffer::activeColorAttachments();
        blend.attachmentCount = GBuffer::activeColorAttachments();
        rendering.depthAttachmentFormat = shadow ? kPlantShadowFormat : depth_format;
        if (shadow) rendering.colorAttachmentCount = blend.attachmentCount = 0;
        vk::GraphicsPipelineCreateInfo info{};
        info.pNext = &rendering;
        info.setStages(stages);
        info.pVertexInputState = &vertex_input;
        info.pInputAssemblyState = &input_assembly;
        info.pViewportState = &viewport;
        info.pRasterizationState = &raster;
        info.pMultisampleState = &multisample;
        info.pDepthStencilState = &depth;
        info.pColorBlendState = &blend;
        info.pDynamicState = &dynamic;
        info.layout = *layout;
        return compat::makeGraphicsPipeline(device, info);
    };
    const auto make_blades = [make_draw](const GrassSystem& system) {
        const vk::PipelineVertexInputStateCreateInfo none{};  // sin vertices: salen del indice
        return make_draw("grass.vert.spv", "grass.frag.spv", none, system.draw_layout);
    };
    const auto make_plants = [make_draw](const GrassSystem& system, bool shadow) {
        const vk::VertexInputBindingDescription binding{0, sizeof(asset::PlantVertex), vk::VertexInputRate::eVertex};
        const std::array<vk::VertexInputAttributeDescription, 6> attributes = {{
            {0, 0, vk::Format::eR32G32B32Sfloat, offsetof(asset::PlantVertex, px)},
            {1, 0, vk::Format::eR16G16Snorm, offsetof(asset::PlantVertex, nx)},
            {2, 0, vk::Format::eR8G8B8A8Unorm, offsetof(asset::PlantVertex, color)},
            {3, 0, vk::Format::eR16G16Snorm, offsetof(asset::PlantVertex, u)},
            {4, 0, vk::Format::eR8G8B8A8Unorm, offsetof(asset::PlantVertex, anim)},
            {5, 0, vk::Format::eR8G8B8A8Unorm, offsetof(asset::PlantVertex, look)},
        }};
        vk::PipelineVertexInputStateCreateInfo input{};
        input.setVertexBindingDescriptions(binding);
        input.setVertexAttributeDescriptions(attributes);
        return shadow ? make_draw("plant_shadow.vert.spv", "plant_shadow.frag.spv", input, system.plant_shadow_layout, true)
                      : make_draw("plant.vert.spv", "plant.frag.spv", input, system.plant_draw_layout);
    };
    PipelineBatch::into(s.draw, [&] { return make_blades(s); });
    PipelineBatch::into(s.plant_draw, [&] { return make_plants(s, false); });
    if (plant_shadow_) {
        s.plant_shadow_layout = make_layout({*frame_layout, *s.plant_set_layout}, vertex_stage, sizeof(std::uint32_t));
        PipelineBatch::into(s.plant_shadow, [&] { return make_plants(s, true); });
    }
    s.create_psx = [make_blades, make_plants](GrassSystem& system) {
        const compat::SpecializationScope scope(compat::kPsxConstant);
        PipelineBatch::into(system.psx_draw, [&] { return make_blades(system); });
        PipelineBatch::into(system.psx_plant_draw, [&] { return make_plants(system, false); });
    };

    // Los triangulos de una brizna: los del cuadro r son (2r, 2r+1, 2r+2) y
    // (2r+1, 2r+3, 2r+2); el de la punta es el primero del cuadro siguiente,
    // asi que valen los mismos para cualquier numero de tramos.
    std::vector<std::uint16_t> indices;
    for (std::uint16_t r = 0; r <= kMaxGrassSegments; ++r) {
        const auto v = static_cast<std::uint16_t>(r * 2);
        for (const int k : {0, 1, 2, 1, 3, 2}) indices.push_back(static_cast<std::uint16_t>(v + k));
    }
    for (std::uint32_t segments = 0; segments <= kMaxBunchSegments; ++segments) {
        for (std::uint32_t blade = 0; blade < kMaxGrassBunch; ++blade) {
            for (std::uint32_t i = 0; i < segments * 6 + 3; ++i) {
                indices.push_back(static_cast<std::uint16_t>(blade * 32 + indices[i]));
            }
        }
    }
    s.indices.create(device, indices.size() * sizeof(std::uint16_t), vk::BufferUsageFlagBits::eIndexBuffer,
                     vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent,
                     "Hierba: indices");
    s.indices.write(indices.data(), indices.size() * sizeof(std::uint16_t));
}

std::unique_ptr<TerrainPass::GrassSystem::Field> TerrainPass::GrassSystem::createField(
    const VulkanDevice& device, std::uint32_t frames, const std::array<std::uint32_t, kGrassLists>& capacity,
    std::uint32_t plant_capacity) const {
    auto field = std::make_unique<Field>();
    field->capacity = capacity;
    field->plant_capacity = plant_capacity;
    const auto local = vk::MemoryPropertyFlagBits::eDeviceLocal;
    const auto storage = vk::BufferUsageFlagBits::eStorageBuffer;
    const auto commands = storage | vk::BufferUsageFlagBits::eIndirectBuffer | vk::BufferUsageFlagBits::eTransferDst;
    vk::DeviceSize blades = 0;
    for (const std::uint32_t c : capacity) blades += c;
    field->blades.create(device, blades * kBladeBytes, storage, local, "Hierba: briznas");
    field->args.create(device, sizeof(DrawIndexed) * kGrassLists, commands, local, "Hierba: comandos");
    if (plant_capacity > 0) {
        field->plants.create(device, plant_capacity * kPlantBytes, storage, local, "Hierba: plantas");
        field->plant_draws.create(device, kPlantDrawBytes, commands, local, "Hierba: comandos de las plantas");
        field->plant_order.create(device, plant_capacity * sizeof(std::uint32_t), storage, local, "Hierba: orden");
    }
    const bool shadows = plant_capacity > 0 && *plant_shadow != nullptr;
    if (shadows) {
        for (std::uint32_t map = 0; map < kPlantShadowMaps; ++map) {
            Field::ShadowList& list = field->shadow[map];
            list.plants.create(device, kPlantShadowCapacity[map] * kPlantBytes, storage, local, "Sombra de las plantas: plantas");
            list.draws.create(device, kPlantDrawBytes, commands, local, "Sombra de las plantas: comandos");
            list.order.create(device, kPlantShadowCapacity[map] * sizeof(std::uint32_t), storage, local,
                              "Sombra de las plantas: orden");
        }
    }
    field->params.resize(frames);
    for (VulkanBuffer& b : field->params) {
        b.create(device, sizeof(GpuGrassParams), vk::BufferUsageFlagBits::eUniformBuffer,
                 vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
    }

    // Por frame: el de las briznas, el de las plantas y los de sus mapas de sombra.
    const std::uint32_t plant_lists = 1 + (shadows ? kPlantShadowMaps : 0);
    const std::array<vk::DescriptorPoolSize, 3> sizes = {{
        {vk::DescriptorType::eUniformBuffer, frames * (1 + plant_lists)},
        {vk::DescriptorType::eStorageBuffer, frames * (2 + 4 * plant_lists)},
        {vk::DescriptorType::eCombinedImageSampler, frames * plant_lists},
    }};
    vk::DescriptorPoolCreateInfo pool_info{};
    pool_info.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet;
    pool_info.maxSets = frames * (1 + plant_lists);
    pool_info.setPoolSizes(sizes);
    field->pool = vk::raii::DescriptorPool(device.handle(), pool_info);
    const auto allocate = [&](const vk::raii::DescriptorSetLayout& layout) {
        const std::vector<vk::DescriptorSetLayout> layouts(frames, *layout);
        vk::DescriptorSetAllocateInfo info{};
        info.descriptorPool = *field->pool;
        info.setSetLayouts(layouts);
        return vk::raii::DescriptorSets(device.handle(), info);
    };
    field->sets = allocate(set_layout);
    for (std::uint32_t f = 0; f < frames; ++f) {
        const vk::DescriptorBufferInfo params{*field->params[f].handle(), 0, sizeof(GpuGrassParams)};
        const vk::DescriptorBufferInfo blade_info{*field->blades.handle(), 0, VK_WHOLE_SIZE};
        const vk::DescriptorBufferInfo args{*field->args.handle(), 0, VK_WHOLE_SIZE};
        const std::array<vk::WriteDescriptorSet, 3> writes = {{
            {*field->sets[f], 0, 0, 1, vk::DescriptorType::eUniformBuffer, nullptr, &params},
            {*field->sets[f], 1, 0, 1, vk::DescriptorType::eStorageBuffer, nullptr, &blade_info},
            {*field->sets[f], 2, 0, 1, vk::DescriptorType::eStorageBuffer, nullptr, &args},
        }};
        device.handle().updateDescriptorSets(writes, nullptr);
    }
    if (plant_capacity > 0) field->plant_sets = allocate(plant_set_layout);
    if (shadows) {
        for (Field::ShadowList& list : field->shadow) list.sets = allocate(plant_set_layout);
    }
    if (plant_capacity > 0 && meshes) writePlantSets(device, *field);
    return field;
}

void TerrainPass::GrassSystem::writePlantSets(const VulkanDevice& device, Field& field) const {
    const auto write = [&](const std::vector<vk::raii::DescriptorSet>& sets, const VulkanBuffer& plant_buffer,
                           const VulkanBuffer& draw_buffer, const VulkanBuffer& order_buffer) {
        for (std::size_t f = 0; f < sets.size(); ++f) {
            const vk::DescriptorBufferInfo params{*field.params[f].handle(), 0, sizeof(GpuGrassParams)};
            const vk::DescriptorBufferInfo plants{*plant_buffer.handle(), 0, VK_WHOLE_SIZE};
            const vk::DescriptorBufferInfo draws{*draw_buffer.handle(), 0, VK_WHOLE_SIZE};
            const vk::DescriptorBufferInfo order{*order_buffer.handle(), 0, VK_WHOLE_SIZE};
            const vk::DescriptorBufferInfo table{*meshes->table.handle(), 0, VK_WHOLE_SIZE};
            const vk::DescriptorImageInfo clusters{*meshes->sampler, *meshes->view, vk::ImageLayout::eShaderReadOnlyOptimal};
            const std::array<vk::WriteDescriptorSet, 6> writes = {{
                {*sets[f], 0, 0, 1, vk::DescriptorType::eUniformBuffer, nullptr, &params},
                {*sets[f], 1, 0, 1, vk::DescriptorType::eStorageBuffer, nullptr, &plants},
                {*sets[f], 2, 0, 1, vk::DescriptorType::eStorageBuffer, nullptr, &draws},
                {*sets[f], 3, 0, 1, vk::DescriptorType::eStorageBuffer, nullptr, &order},
                {*sets[f], 4, 0, 1, vk::DescriptorType::eStorageBuffer, nullptr, &table},
                {*sets[f], 5, 0, 1, vk::DescriptorType::eCombinedImageSampler, &clusters},
            }};
            device.handle().updateDescriptorSets(writes, nullptr);
        }
    };
    write(field.plant_sets, field.plants, field.plant_draws, field.plant_order);
    for (const Field::ShadowList& list : field.shadow) write(list.sets, list.plants, list.draws, list.order);
}

// Lo que comparten las mallas de todos los tipos: su tabla y la imagen de los
// dibujos de las ramitas (transparente hasta que llega cada uno).
std::shared_ptr<TerrainPass::GrassSystem::Meshes> TerrainPass::GrassSystem::createMeshes(const VulkanDevice& device) {
    auto meshes = std::make_shared<Meshes>();
    const std::vector<GpuPlantMesh> empty(kPlantDraws, GpuPlantMesh{});
    meshes->table.create(device, empty.size() * sizeof(GpuPlantMesh), vk::BufferUsageFlagBits::eStorageBuffer,
                         vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent, "Plantas: mallas");
    meshes->table.write(empty.data(), empty.size() * sizeof(GpuPlantMesh));

    constexpr auto side = static_cast<std::uint32_t>(asset::kPlantClusterSize);
    vk::ImageCreateInfo info{};
    info.imageType = vk::ImageType::e2D;
    info.format = vk::Format::eR8G8B8A8Unorm;
    info.extent = vk::Extent3D{side, side, 1};
    info.mipLevels = asset::kPlantClusterMips;
    info.arrayLayers = asset::kPlantClusterLayers;
    info.samples = vk::SampleCountFlagBits::e1;
    info.tiling = vk::ImageTiling::eOptimal;
    info.usage = vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst;
    info.initialLayout = vk::ImageLayout::eUndefined;
    meshes->clusters = vk::raii::Image(device.handle(), info);
    const vk::MemoryRequirements requirements = meshes->clusters.getMemoryRequirements();
    vk::MemoryAllocateInfo allocate{};
    allocate.allocationSize = requirements.size;
    allocate.memoryTypeIndex = device.findMemoryType(requirements.memoryTypeBits, vk::MemoryPropertyFlagBits::eDeviceLocal);
    // Se usa en cada frame: con la memoria de video llena, lo ultimo que puede salir.
    const vk::MemoryPriorityAllocateInfoEXT priority{1.0f};
    if (device.memoryPrioritySupported()) allocate.pNext = &priority;
    meshes->memory = vk::raii::DeviceMemory(device.handle(), allocate);
    meshes->memory_ticket = GpuMemoryTicket(GpuMemoryKind::Image, requirements.size);
    meshes->clusters.bindMemory(*meshes->memory, 0);
    device.setObjectName(*meshes->clusters, "Plantas: ramitas");
    const vk::ImageSubresourceRange all{vk::ImageAspectFlagBits::eColor, 0, asset::kPlantClusterMips, 0, asset::kPlantClusterLayers};
    vk::ImageViewCreateInfo view{};
    view.image = *meshes->clusters;
    view.viewType = vk::ImageViewType::e2DArray;
    view.format = info.format;
    view.subresourceRange = all;
    meshes->view = vk::raii::ImageView(device.handle(), view);
    vk::SamplerCreateInfo sampler{};
    sampler.magFilter = sampler.minFilter = vk::Filter::eLinear;
    sampler.mipmapMode = vk::SamplerMipmapMode::eLinear;
    sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = vk::SamplerAddressMode::eClampToEdge;
    sampler.maxLod = VK_LOD_CLAMP_NONE;
    // (Algo mas nitido: el DLSS y el TAA ya suavizan.)
    sampler.mipLodBias = -0.4f;
    meshes->sampler = vk::raii::Sampler(device.handle(), sampler);
    device.submitAsync(
        [&](const vk::raii::CommandBuffer& cmd) {
            turnClusters(cmd, *meshes->clusters, all, vk::ImageLayout::eUndefined, vk::ImageLayout::eUndefined,
                         vk::ImageLayout::eTransferDstOptimal);
            cmd.clearColorImage(*meshes->clusters, vk::ImageLayout::eTransferDstOptimal,
                                vk::ClearColorValue{std::array<float, 4>{0.5f, 0.5f, 0.5f, 0.0f}}, all);
            turnClusters(cmd, *meshes->clusters, all, vk::ImageLayout::eTransferDstOptimal, vk::ImageLayout::eTransferDstOptimal,
                         vk::ImageLayout::eShaderReadOnlyOptimal);
        },
        {meshes});
    return meshes;
}

// Hilo de trabajo: las mallas de un tipo (hasta 80 ms) y su copia a la GPU.
void TerrainPass::GrassSystem::buildKind(const VulkanDevice& device, const std::shared_ptr<Meshes>& meshes,
                                         const std::shared_ptr<KindMesh>& mesh, asset::PlantKind kind) {
    std::vector<asset::PlantVertex> vertices;
    std::vector<std::uint16_t> indices;
    std::vector<int> layers;  // los dibujos que usa
    for (int variant = 0; variant < asset::kPlantVariants; ++variant) {
        for (int lod = 0; lod < asset::kPlantLods; ++lod) {
            GpuPlantMesh& entry = mesh->table[static_cast<std::size_t>(variant * asset::kPlantLods + lod)];
            if (lod >= asset::plantLods(kind)) {  // sin cuarto nivel: el tercero
                entry = mesh->table[static_cast<std::size_t>(variant * asset::kPlantLods + lod - 1)];
                continue;
            }
            const asset::PlantMeshData data = asset::buildPlant(kind, variant, lod);
            entry = GpuPlantMesh{static_cast<std::uint32_t>(data.indices.size()), static_cast<std::uint32_t>(indices.size()),
                                 static_cast<std::int32_t>(vertices.size()), data.height};
            vertices.insert(vertices.end(), data.vertices.begin(), data.vertices.end());
            indices.insert(indices.end(), data.indices.begin(), data.indices.end());
            if (lod == 0) {
                mesh->height = std::max(mesh->height, data.height);
                mesh->radius = std::max(mesh->radius, data.radius);
            }
        }
    }
    for (const asset::PlantVertex& v : vertices) {
        const int layer = static_cast<int>(v.anim >> 24u) - asset::kPlantClusterMaterial;
        if (layer >= 0 && layer < asset::kPlantClusterLayers && std::find(layers.begin(), layers.end(), layer) == layers.end()) {
            layers.push_back(layer);
        }
    }

    const vk::DeviceSize vertex_bytes = vertices.size() * sizeof(asset::PlantVertex);
    const vk::DeviceSize index_bytes = indices.size() * sizeof(std::uint16_t);
    mesh->indices_at = vertex_bytes;  // (multiplo de 32)
    mesh->geometry.create(device, vertex_bytes + index_bytes,
                          vk::BufferUsageFlagBits::eVertexBuffer | vk::BufferUsageFlagBits::eIndexBuffer |
                              vk::BufferUsageFlagBits::eTransferDst,
                          vk::MemoryPropertyFlagBits::eDeviceLocal, "Plantas: malla de un tipo");
    std::vector<std::vector<std::uint8_t>> drawings;
    for (const int layer : layers) drawings.push_back(asset::buildPlantCluster(layer));
    const vk::DeviceSize drawings_at = (vertex_bytes + index_bytes + 15) & ~vk::DeviceSize{15};
    vk::DeviceSize total = drawings_at;
    for (const std::vector<std::uint8_t>& d : drawings) total += d.size();
    auto staging = std::make_shared<VulkanBuffer>();
    staging->create(device, total, vk::BufferUsageFlagBits::eTransferSrc,
                    vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
    staging->write(vertices.data(), vertex_bytes, 0);
    staging->write(indices.data(), index_bytes, vertex_bytes);
    std::vector<vk::BufferImageCopy> copies;
    vk::DeviceSize at = drawings_at;
    for (std::size_t i = 0; i < layers.size(); ++i) {
        staging->write(drawings[i].data(), drawings[i].size(), at);
        vk::DeviceSize level_at = at;
        for (std::uint32_t mip = 0; mip < static_cast<std::uint32_t>(asset::kPlantClusterMips); ++mip) {
            const std::uint32_t side = std::max(static_cast<std::uint32_t>(asset::kPlantClusterSize) >> mip, 1u);
            vk::BufferImageCopy copy{};
            copy.bufferOffset = level_at;
            copy.imageSubresource =
                vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, mip, static_cast<std::uint32_t>(layers[i]), 1};
            copy.imageExtent = vk::Extent3D{side, side, 1};
            copies.push_back(copy);
            level_at += static_cast<vk::DeviceSize>(side) * side * 4;
        }
        at += drawings[i].size();
    }
    mesh->ticket = device.submitAsync(
        [&](const vk::raii::CommandBuffer& cmd) {
            const std::array<vk::BufferCopy, 1> copy = {vk::BufferCopy{0, 0, vertex_bytes + index_bytes}};
            cmd.copyBuffer(*staging->handle(), *mesh->geometry.handle(), copy);
            // (Las capas de un tipo nadie las mira hasta que esta listo.)
            for (const int layer : layers) {
                turnClusters(cmd, *meshes->clusters,
                             vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, asset::kPlantClusterMips,
                                                       static_cast<std::uint32_t>(layer), 1},
                             vk::ImageLayout::eShaderReadOnlyOptimal, vk::ImageLayout::eShaderReadOnlyOptimal,
                             vk::ImageLayout::eTransferDstOptimal);
            }
            if (!copies.empty()) {
                cmd.copyBufferToImage(*staging->handle(), *meshes->clusters, vk::ImageLayout::eTransferDstOptimal, copies);
            }
            for (const int layer : layers) {
                turnClusters(cmd, *meshes->clusters,
                             vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, asset::kPlantClusterMips,
                                                       static_cast<std::uint32_t>(layer), 1},
                             vk::ImageLayout::eTransferDstOptimal, vk::ImageLayout::eTransferDstOptimal,
                             vk::ImageLayout::eShaderReadOnlyOptimal);
            }
            memoryBarrier(cmd, vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferWrite,
                          vk::PipelineStageFlagBits2::eVertexInput,
                          vk::AccessFlagBits2::eVertexAttributeRead | vk::AccessFlagBits2::eIndexRead);
        },
        {staging, mesh, meshes});
}

const TerrainPass::GrassSystem::KindMesh* TerrainPass::GrassSystem::want(const VulkanDevice& device, int kind) {
    std::shared_ptr<KindMesh>& mesh = meshes->kinds[static_cast<std::size_t>(kind)];
    if (!mesh) {
        mesh = std::make_shared<KindMesh>();
        const VulkanDevice* target = &device;
        device.runTask([target, shared = meshes, mesh, kind]() {
            try {
                buildKind(*target, shared, mesh, static_cast<asset::PlantKind>(kind));
                mesh->state.store(1, std::memory_order_release);
            } catch (const std::exception& e) {
                std::cerr << "[Terreno] No se pudieron crear las plantas (" << asset::plantKindName(static_cast<asset::PlantKind>(kind))
                          << "): " << e.what() << "\n";
                mesh->state.store(2, std::memory_order_release);
            }
        });
    }
    mesh->idle = 0;
    if (mesh->state.load(std::memory_order_acquire) == 1 && mesh->ticket && mesh->ticket->done()) {
        mesh->ticket.reset();
        // (Nadie lee aun estas filas: ningun dibujo de este tipo tiene plantas.)
        meshes->table.write(mesh->table.data(), sizeof(mesh->table), static_cast<vk::DeviceSize>(kind) * sizeof(mesh->table));
        mesh->state.store(3, std::memory_order_release);
    }
    return mesh->state.load(std::memory_order_acquire) == 3 ? mesh.get() : nullptr;
}

void TerrainPass::GrassSystem::drawKinds(const VulkanDevice& device, const vk::raii::CommandBuffer& cmd, const Field& field,
                                         const VulkanBuffer& draws, int first_lod) const {
    // De cerca a lejos: lo de delante tapa lo de detras. De cada tipo y nivel,
    // sus formas (seguidas, cada kPlantLods comandos).
    constexpr auto kForms = static_cast<std::uint32_t>(asset::kPlantVariants);
    constexpr auto kStride = static_cast<std::uint32_t>(asset::kPlantLods * sizeof(DrawIndexed));
    for (int lod = first_lod; lod < asset::kPlantLods; ++lod) {
        for (std::uint32_t kind = 0; kind < static_cast<std::uint32_t>(asset::kPlantKindCount); ++kind) {
            if (((field.kinds >> kind) & 1u) == 0u || lod >= asset::plantLods(static_cast<asset::PlantKind>(kind))) continue;
            const KindMesh& mesh = *meshes->kinds[kind];
            cmd.bindVertexBuffers(0, *mesh.geometry.handle(), vk::DeviceSize{0});
            cmd.bindIndexBuffer(*mesh.geometry.handle(), mesh.indices_at, vk::IndexType::eUint16);
            const vk::DeviceSize at = (static_cast<vk::DeviceSize>(kind) * kDrawsPerKind + static_cast<vk::DeviceSize>(lod)) * sizeof(DrawIndexed);
            if (device.indirectCountSupported()) {  // (va con multiDrawIndirect)
                cmd.drawIndexedIndirect(*draws.handle(), at, kForms, kStride);
            } else {
                for (std::uint32_t d = 0; d < kForms; ++d) {
                    cmd.drawIndexedIndirect(*draws.handle(), at + static_cast<vk::DeviceSize>(d) * kStride, 1, kStride);
                }
            }
        }
    }
}

TerrainPass::GrassSystem::Field* TerrainPass::GrassSystem::acquire(const VulkanDevice& device, std::uint32_t frames,
                                                                   std::uint64_t signature, const GrassRange& range,
                                                                   std::uint32_t pool_size) {
    const auto fits = [&](const Field& f) {
        for (std::uint32_t list = 0; list < kGrassLists; ++list) {
            if (f.capacity[list] < range.capacity[list] || f.capacity[list] > range.capacity[list] * 3 + 4096) return false;
        }
        return f.plant_capacity >= range.plant_capacity;
    };
    Field* free_field = nullptr;  // que sirve tal cual
    std::unique_ptr<Field>* reuse = nullptr;  // que hay que rehacer
    for (std::unique_ptr<Field>& f : fields) {
        if (f->used) continue;
        if (!fits(*f)) {
            if (reuse == nullptr || (*reuse)->idle < f->idle) reuse = &f;
            continue;
        }
        if (f->signature == signature) return f.get();
        if (free_field == nullptr || free_field->idle < f->idle) free_field = f.get();
    }
    if (free_field != nullptr) return free_field;
    // Uno nuevo, con holgura: cambiar un poco la densidad no lo rehace. Los de
    // antes esperan a que ningun frame en vuelo los use.
    std::array<std::uint32_t, kGrassLists> capacity = range.capacity;
    for (std::uint32_t& c : capacity) c += c / 7;
    const bool room = pool_size == 0 || fields.size() < pool_size;
    if (!room && reuse == nullptr) return nullptr;
    std::unique_ptr<Field> made = createField(device, frames, capacity, range.plant_capacity);
    if (reuse != nullptr) {
        retired.push_back(Retired{std::move(*reuse), frames + 1});
        *reuse = std::move(made);
        return reuse->get();
    }
    fields.push_back(std::move(made));
    return fields.back().get();
}

std::uint32_t TerrainPass::grassBlocks() const {
    return grass_ ? static_cast<std::uint32_t>(grass_->fields.size()) : 0u;
}

void TerrainPass::setGrassLighting(const core::Vec3& to_sun) {
    const float length = std::sqrt(to_sun.x * to_sun.x + to_sun.y * to_sun.y + to_sun.z * to_sun.z);
    if (!(length > 1e-6f)) return;  // tambien NaN
    grass_to_sun_ = core::Vec3{to_sun.x / length, to_sun.y / length, to_sun.z / length};
}

void TerrainPass::setGrassInteractors(const std::vector<core::Vec4>& spheres) {
    grass_interactors_.assign(spheres.begin(), spheres.begin() + std::min<std::size_t>(spheres.size(), kMaxGrassInteractors));
}

void TerrainPass::setGrassWater(std::vector<GrassWater> water) { grass_water_ = std::move(water); }

// --- Las copas de los arboles: debajo la hierba es mas rala y verde y crecen
// los helechos. Una rejilla de 192 m alrededor de la camara, que solo se rehace
// al andar unos metros o al cambiar el bosque ---

void TerrainPass::setGrassTrees(std::shared_ptr<const std::vector<FoliageInstance>> trees) {
    grass_trees_ = std::move(trees);
    grass_canopy_valid_ = false;
}

void TerrainPass::setGrassCrowns(const core::Vec3& origin, std::span<const asset::TreeSpecies> species) {
    // Radio de la copa en alturas del arbol: pino, abeto, roble, abedul, palmera, sauce.
    static constexpr std::array<float, asset::kTreeKindCount> kCrown = {0.2f, 0.2f, 0.4f, 0.22f, 0.2f, 0.42f};
    std::array<float, FoliagePass::kSpecies> crowns{};
    static_assert(sizeof(crowns) == sizeof(grass_crowns_));
    for (std::size_t i = 0; i < std::min(crowns.size(), species.size()); ++i) {
        const int kind = std::clamp(static_cast<int>(species[i].kind), 0, asset::kTreeKindCount - 1);
        crowns[i] = species[i].height * kCrown[static_cast<std::size_t>(kind)];
    }
    if (crowns == grass_crowns_ && origin.x == grass_canopy_origin_.x && origin.z == grass_canopy_origin_.z) return;
    grass_crowns_ = crowns;
    grass_canopy_origin_ = origin;
    grass_canopy_valid_ = false;
}

void TerrainPass::updateGrassCanopy(const core::Vec3& camera) {
    // Los arboles van en coordenadas absolutas (sin el origen flotante).
    constexpr float kSize = kCanopyCell * static_cast<float>(kCanopySide);
    constexpr float kSnap = kCanopyCell * 2.0f;
    const core::Vec3& o = grass_canopy_origin_;
    const float corner_x = std::floor((camera.x + o.x) / kSnap) * kSnap - kSize * 0.5f;
    const float corner_z = std::floor((camera.z + o.z) / kSnap) * kSnap - kSize * 0.5f;
    if (grass_canopy_valid_ && corner_x == grass_canopy_corner_.x && corner_z == grass_canopy_corner_.y) return;
    grass_canopy_valid_ = true;
    grass_canopy_corner_ = core::Vec2{corner_x, corner_z};
    grass_canopy_cells_.clear();
    if (!grass_trees_ || grass_trees_->empty()) return;
    std::vector<float> open(static_cast<std::size_t>(kCanopySide * kCanopySide), 1.0f);  // lo que no tapan
    bool any = false;
    for (const FoliageInstance& tree : *grass_trees_) {
        const float x = tree.x - corner_x;
        const float z = tree.z - corner_z;
        if (x < -24.0f || z < -24.0f || x > kSize + 24.0f || z > kSize + 24.0f) continue;
        const float scale = 0.25f + static_cast<float>((tree.packed >> 10) & 255u) / 255.0f * 3.75f;
        const float radius = std::clamp(grass_crowns_[tree.species()] * scale, 0.0f, 16.0f);
        if (radius < 0.5f) continue;
        const float reach = radius * 1.25f;
        const int x0 = std::max(static_cast<int>(std::floor((x - reach) / kCanopyCell)), 0);
        const int x1 = std::min(static_cast<int>(std::floor((x + reach) / kCanopyCell)), kCanopySide - 1);
        const int z0 = std::max(static_cast<int>(std::floor((z - reach) / kCanopyCell)), 0);
        const int z1 = std::min(static_cast<int>(std::floor((z + reach) / kCanopyCell)), kCanopySide - 1);
        for (int cz = z0; cz <= z1; ++cz) {
            for (int cx = x0; cx <= x1; ++cx) {
                const float dx = (static_cast<float>(cx) + 0.5f) * kCanopyCell - x;
                const float dz = (static_cast<float>(cz) + 0.5f) * kCanopyCell - z;
                const float t = std::clamp((std::sqrt(dx * dx + dz * dz) / radius - 0.5f) / 0.75f, 0.0f, 1.0f);
                open[static_cast<std::size_t>(cz * kCanopySide + cx)] *= 1.0f - 0.9f * (1.0f - t * t * (3.0f - 2.0f * t));
                any = true;
            }
        }
    }
    if (!any) return;
    grass_canopy_cells_.assign(static_cast<std::size_t>(kCanopySide * kCanopySide / 4), 0u);
    for (int cz = 0; cz < kCanopySide; ++cz) {
        for (int cx = 0; cx < kCanopySide; ++cx) {
            // Hacia el borde se apaga: al andar no aparece de golpe.
            const float dx = static_cast<float>(cx) + 0.5f - static_cast<float>(kCanopySide / 2);
            const float dz = static_cast<float>(cz) + 0.5f - static_cast<float>(kCanopySide / 2);
            const float fade = std::clamp((static_cast<float>(kCanopySide / 2) - 1.0f - std::sqrt(dx * dx + dz * dz)) / 6.0f, 0.0f, 1.0f);
            const std::size_t n = static_cast<std::size_t>(cz * kCanopySide + cx);
            const auto value = static_cast<std::uint32_t>((1.0f - open[n]) * fade * 255.0f + 0.5f);
            grass_canopy_cells_[n >> 2] |= value << ((n & 3u) * 8u);
        }
    }
}

// Lo que terrain.frag sabe de la hierba: donde crece, su color, y cuanta de
// la que hay de verdad pintan las briznas a cada distancia (el resto, el suelo).
TerrainPass::GrassFloor TerrainPass::grassFloor(const TerrainDesc& desc) const {
    GrassFloor floor;
    const GrassDesc& g = desc.grass;
    const std::size_t layer_count = std::max<std::size_t>(desc.layers.size(), 1);
    if (!g.enabled || g.layer < 0 || static_cast<std::size_t>(g.layer) >= layer_count ||
        static_cast<std::uint32_t>(g.layer) >= kMaxTerrainLayers) {
        return floor;
    }
    const GrassRange r = grassRangeFor(grass_tier_, g);
    const bool blades = grass_ != nullptr;  // sin briznas (algunos moviles), todo el prado lo pinta el suelo
    // (4: en los PC flojos, el relieve brizna a brizna con menos cuentas.)
    const float flags = (blades ? 1.0f : 0.0f) + (r.low_patches ? 2.0f : 0.0f) + (grass_tier_ == HardwareTier::Low ? 4.0f : 0.0f);
    floor.floor = core::Vec4{static_cast<float>(g.layer), flags, r.fade_start, r.max_distance};
    floor.color = core::Vec4{g.tip_color.x, g.tip_color.y, g.tip_color.z, std::clamp(g.threshold, 0.0f, 0.99f)};
    floor.meadow[0] = core::Vec4{g.base_color.x, g.base_color.y, g.base_color.z, g.color_variation};
    floor.meadow[1] = core::Vec4{g.dry_color.x, g.dry_color.y, g.dry_color.z, static_cast<float>(g.dry_layer)};
    floor.meadow[2] = core::Vec4{std::max(g.height, 0.02f), grass_shadows_ ? r.extinction : 0.0f, r.full, r.leaf_area};
    floor.meadow[3] = core::Vec4{grass_to_sun_.x, grass_to_sun_.y, grass_to_sun_.z, g.height_variation};
    return floor;
}

void TerrainPass::recordGrassCull(const vk::raii::CommandBuffer& cmd, std::uint32_t frame,
                                  const core::Vec3& camera_position, const core::Mat4& view_projection,
                                  float delta_seconds) {
    grass_previous_seconds_ = grass_seconds_;
    grass_seconds_ += std::clamp(delta_seconds, 0.0f, 0.1f);
    if (!grass_) return;
    GrassSystem& s = *grass_;
    for (GrassSystem::Retired& r : s.retired) --r.frames;
    std::erase_if(s.retired, [](const GrassSystem::Retired& r) { return r.frames == 0; });
    for (GrassSystem::RetiredMesh& r : s.retired_meshes) --r.frames;
    std::erase_if(s.retired_meshes, [](const GrassSystem::RetiredMesh& r) { return r.frames == 0; });
    for (const auto& f : s.fields) f->used = false;

    // Las teselas que tocan el circulo de la hierba, por campos (una misma
    // hierba en varias teselas es un solo campo). Los mas cercanos primero:
    // si no caben todos en el tope, se quedan sin hierba los lejanos.
    struct Group {
        std::uint64_t signature = 0;
        float distance = 0.0f;
        const GrassDesc* desc = nullptr;
        std::uint32_t render_layers = 1u;
        GrassRange range;
        std::vector<Terrain*> tiles;
        GrassSystem::Field* field = nullptr;
    };
    std::vector<Group> groups;
    for (auto& [id, terrain] : terrains_) {
        Terrain& t = *terrain;
        const GrassDesc& g = t.desc.grass;
        if (!g.enabled || !t.desc.visible || frame >= t.sets.size() || !t.layer_set || t.needs_clear) continue;
        const float x1 = t.desc.origin.x + t.desc.size;
        const float z1 = t.desc.origin.z + t.desc.size;
        const float dx = std::max(t.desc.origin.x - camera_position.x, std::max(0.0f, camera_position.x - x1));
        const float dz = std::max(t.desc.origin.z - camera_position.z, std::max(0.0f, camera_position.z - z1));
        const float distance = std::sqrt(dx * dx + dz * dz);
        if (distance > 600.0f) continue;  // mas que cualquier alcance: ni se mira
        const std::uint64_t signature = grassSignature(g, t.desc.render_layers);
        auto group = std::find_if(groups.begin(), groups.end(), [&](const Group& o) { return o.signature == signature; });
        if (group == groups.end()) {
            Group fresh;
            fresh.signature = signature;
            fresh.distance = distance;
            fresh.desc = &g;
            fresh.render_layers = t.desc.render_layers;
            fresh.range = grassRangeFor(grass_tier_, g);
            groups.push_back(std::move(fresh));
            group = groups.end() - 1;
        }
        const GrassRange& range = group->range;
        if (distance > std::max(range.max_distance, std::max(range.plant_reach[0], std::max(range.plant_reach[1], range.plant_reach[2]))) + 1.0f) continue;
        group->distance = std::min(group->distance, distance);
        group->tiles.push_back(&t);
    }
    std::erase_if(groups, [](const Group& g) { return g.tiles.empty(); });
    std::sort(groups.begin(), groups.end(), [](const Group& a, const Group& b) { return a.distance < b.distance; });
    if (grass_pool_size_ > 0 && groups.size() > grass_pool_size_) groups.resize(grass_pool_size_);

    // Las mallas de las plantas: las de cada tipo, la primera vez que hacen falta
    // (en otro hilo); las que llevan un rato sin salir en ninguna mezcla, fuera.
    const bool wants_plants =
        std::any_of(groups.begin(), groups.end(), [](const Group& g) { return g.range.plant_capacity > 0; });
    if (wants_plants && !s.meshes) {
        try {
            s.meshes = GrassSystem::createMeshes(*device_);
            for (const auto& f : s.fields) {
                if (f->plant_capacity > 0) s.writePlantSets(*device_, *f);
            }
        } catch (const std::exception& e) {
            std::cerr << "[Terreno] Sin memoria para las plantas: " << e.what() << "\n";
            s.meshes.reset();
        }
    }
    if (s.meshes) {
        for (std::shared_ptr<GrassSystem::KindMesh>& mesh : s.meshes->kinds) {
            if (!mesh || ++mesh->idle < 3600 || mesh->state.load(std::memory_order_acquire) != 3) continue;
            s.retired_meshes.push_back(GrassSystem::RetiredMesh{std::move(mesh), frames_ + 1});
            mesh.reset();
        }
    }

    for (Group& group : groups) {
        GrassSystem::Field* field = nullptr;
        try {
            field = s.acquire(*device_, frames_, group.signature, group.range, grass_pool_size_);
        } catch (const std::exception& e) {
            std::cerr << "[Terreno] Sin memoria para la hierba: " << e.what() << "\n";
        }
        if (field == nullptr) continue;
        field->used = true;
        field->idle = 0;
        field->signature = group.signature;
        field->render_layers = group.render_layers;
        field->segments = group.range.segments;
        field->bunch = group.range.bunch;
        field->tiles = group.tiles;
        field->range = group.range;
        group.field = field;
    }
    // Lo que nadie usa en un rato, fuera (al alejarse de la hierba no se queda
    // su memoria); y si se bajo el tope, lo que sobra.
    for (const auto& f : s.fields) {
        if (!f->used) ++f->idle;
    }
    for (std::size_t i = 0; i < s.fields.size();) {
        const bool extra = grass_pool_size_ > 0 && s.fields.size() > grass_pool_size_;
        if (!s.fields[i]->used && (extra || s.fields[i]->idle > 600)) {
            s.retired.push_back(GrassSystem::Retired{std::move(s.fields[i]), frames_ + 1});
            s.fields.erase(s.fields.begin() + static_cast<std::ptrdiff_t>(i));
        } else {
            ++i;
        }
    }
    std::erase_if(groups, [](const Group& g) { return g.field == nullptr; });
    if (groups.empty()) return;

    updateGrassCanopy(camera_position);

    // --- Los parametros de cada campo ---
    for (Group& group : groups) {
        const GrassDesc& g = *group.desc;
        const GrassRange& r = group.range;
        GrassSystem::Field& field = *group.field;
        GpuGrassParams p{};
        p.rings = core::Vec4{r.spacing, r.full, r.reference, r.max_distance};
        p.lists = core::Vec4{r.list_end[0], r.list_end[1], r.list_end[2], r.fade_start};
        for (std::uint32_t list = 0; list < kGrassLists; ++list) p.capacity[list] = field.capacity[list];
        p.shape = core::Vec4{std::max(g.height, 0.02f), g.height_variation, r.width, g.bend};
        p.base_color = core::Vec4{g.base_color.x, g.base_color.y, g.base_color.z, g.color_variation};
        p.tip_color = core::Vec4{g.tip_color.x, g.tip_color.y, g.tip_color.z, g.wind};
        p.dry_color = core::Vec4{g.dry_color.x, g.dry_color.y, g.dry_color.z, g.interaction};
        const float wind_angle = g.wind_direction * 3.14159265f / 180.0f;
        p.wind = core::Vec4{std::cos(wind_angle), std::sin(wind_angle), grass_seconds_, grass_previous_seconds_};
        p.camera_pos = core::Vec4{camera_position.x, camera_position.y, camera_position.z, r.leaf_area};
        // El origen de las posiciones empaquetadas: a metros enteros, para que
        // una brizna caiga siempre en el mismo punto al andar. 512 m de lado:
        // sobra para lo que llega la hierba (con mas alcance, se centra igual).
        p.origin = core::Vec4{std::floor(camera_position.x) - 256.0f, std::clamp(g.threshold, 0.0f, 0.99f),
                              std::floor(camera_position.z) - 256.0f, std::clamp(g.moisture, 0.0f, 1.0f)};
        p.layers[0] = g.layer;
        p.layers[1] = g.dry_layer;
        p.layers[2] = static_cast<std::int32_t>(grass_interactors_.size());
        p.plant_info[2] = r.plant_lod;
        p.plant_info[3] = r.low_patches ? 1 : 0;
        p.sun = core::Vec4{grass_to_sun_.x, grass_to_sun_.y, grass_to_sun_.z, grass_shadows_ ? r.extinction : 0.0f};
        p.view_projection = view_projection;
        std::copy(plant_shadow_params_.begin(), plant_shadow_params_.end(), p.shadow);
        for (std::size_t i = 0; i < grass_interactors_.size(); ++i) p.interactors[i] = grass_interactors_[i];

        // El agua mas cercana de la que alcanza la vista.
        std::vector<std::pair<float, const GrassWater*>> near_water;
        for (const GrassWater& w : grass_water_) {
            const bool river = w.kind == GrassWater::Kind::River;
            const core::Vec3 middle = river ? (w.a + w.b) * 0.5f : w.a;
            const float around = river ? core::length(w.b - w.a) * 0.5f + w.width * 0.5f
                                       : std::sqrt(w.half_x * w.half_x + w.half_z * w.half_z);
            const float dx = middle.x - camera_position.x;
            const float dz = middle.z - camera_position.z;
            const float distance = w.kind == GrassWater::Kind::Ocean ? 0.0f : std::sqrt(dx * dx + dz * dz) - around;
            if (distance < r.max_distance + 15.0f) near_water.emplace_back(distance, &w);
        }
        std::sort(near_water.begin(), near_water.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        if (near_water.size() > kMaxGrassWater) near_water.resize(kMaxGrassWater);
        std::uint32_t water = 0;
        for (const auto& [distance, w] : near_water) {
            core::Vec4& a = p.water[water * 2];
            core::Vec4& b = p.water[water * 2 + 1];
            switch (w->kind) {
                case GrassWater::Kind::River:
                    a = core::Vec4{w->a.x, w->a.y, w->a.z, w->width * 0.5f};
                    b = core::Vec4{w->b.x, w->b.y, w->b.z, 0.0f};
                    break;
                case GrassWater::Kind::Lake:
                    a = core::Vec4{w->a.x, w->a.y, w->a.z, w->angle};
                    b = core::Vec4{w->half_x, w->half_z, 0.0f, 1.0f};
                    break;
                case GrassWater::Kind::Ocean:
                    a = core::Vec4{0.0f, w->a.y, 0.0f, 0.0f};
                    b = core::Vec4{0.0f, 0.0f, 0.0f, 2.0f};
                    break;
            }
            ++water;
        }
        p.layers[3] = static_cast<std::int32_t>(water);
        if (!grass_canopy_cells_.empty()) {
            p.canopy = core::Vec4{grass_canopy_corner_.x - grass_canopy_origin_.x, 1.0f / kCanopyCell,
                                  grass_canopy_corner_.y - grass_canopy_origin_.z, 1.0f};
            std::memcpy(p.canopy_cells, grass_canopy_cells_.data(), sizeof(p.canopy_cells));
        }

        // La mezcla de plantas.
        field.kinds = 0;
        field.has_plants = false;
        if (s.meshes && field.plant_capacity > 0 && r.plant_capacity > 0) {
            const std::size_t count = std::min<std::size_t>(g.plants.size(), kMaxGrassPlants);
            float total = 0.0f;
            for (std::size_t i = 0; i < count; ++i) total += std::max(g.plants[i].weight, 0.0f);
            for (std::size_t i = 0; i < count; ++i) {
                const GrassPlant& plant = g.plants[i];
                const int kind = std::clamp(plant.kind, 0, asset::kPlantKindCount - 1);
                const PlantHabit habit = plantHabit(kind);
                const float part = std::max(plant.weight, 0.0f) / std::max(total, 1e-6f);
                if (!(part > 0.0f)) continue;
                const GrassSystem::KindMesh* mesh = s.want(*device_, kind);
                if (mesh == nullptr) continue;  // aun se esta haciendo: sin ella por ahora
                field.kinds |= std::uint64_t{1} << kind;
                field.has_plants = true;
                const float size = plantSize(g, plant);
                GpuGrassPlant& out = p.plants[i];
                out.tint = core::Vec4{plant.tint.x, plant.tint.y, plant.tint.z, static_cast<float>(kind)};
                out.grow = core::Vec4{part, size, std::clamp(plant.patches, 0.0f, 1.0f),
                                      1.0f / std::clamp(plant.patch_size, 0.5f, 200.0f)};
                out.place = core::Vec4{static_cast<float>(plant.layer), plant.moisture < 0.0f ? -1.0f : std::min(plant.moisture, 1.0f),
                                       std::tan(std::clamp(plant.max_slope, 1.0f, 89.0f) * 3.14159265f / 180.0f),
                                       habit.near_end * r.plant_scale};
                out.range = core::Vec4{plant.min_height, plant.max_height, habit.mid_end * r.plant_scale,
                                       std::min(habit.far_end * r.plant_scale * std::sqrt(size), r.plant_limit)};
                out.size = core::Vec4{static_cast<float>(habit.grid), habit.wade, mesh->height, mesh->radius};
                out.body = core::Vec4{habit.give, asset::plantHasVolume(static_cast<asset::PlantKind>(kind)) ? 1.0f : 0.0f,
                                      habit.low_end * r.plant_scale,
                                      kind == static_cast<int>(asset::PlantKind::Ivy) ? 2.0f : (plantRises(kind) ? 1.0f : 0.0f)};
                out.site = core::Vec4{habit.canopy, habit.edge, habit.hollow, habit.border};
            }
            const auto rate = [&](std::size_t grid) { return r.plant_density * r.plant_cell[grid] * r.plant_cell[grid]; };
            p.plant_cells = core::Vec4{r.plant_cell[0], r.plant_cell[1], r.plant_cell[2], 0.5f * r.bush_height};
            p.plant_rates = core::Vec4{rate(0), rate(1), rate(2), std::sqrt(r.bush_radius * r.bush_radius + 0.25f * r.bush_height * r.bush_height)};
            p.plant_info[0] = static_cast<std::int32_t>(count);
            p.plant_info[1] = static_cast<std::int32_t>(field.plant_capacity);
        }
        field.params[frame].write(&p, sizeof(p));
    }

    // --- Contadores a cero (despues de que el frame anterior dibujara) ---
    memoryBarrier(cmd, vk::PipelineStageFlagBits2::eDrawIndirect | vk::PipelineStageFlagBits2::eVertexShader,
                  vk::AccessFlagBits2::eIndirectCommandRead | vk::AccessFlagBits2::eShaderStorageRead,
                  vk::PipelineStageFlagBits2::eTransfer | vk::PipelineStageFlagBits2::eComputeShader,
                  vk::AccessFlagBits2::eTransferWrite | vk::AccessFlagBits2::eShaderStorageWrite);
    bool any_plants = false;
    for (const Group& group : groups) {
        const GrassSystem::Field& field = *group.field;
        std::array<DrawIndexed, kGrassLists> reset{};
        std::uint32_t first = 0;
        for (std::uint32_t list = 0; list < kGrassLists; ++list) {
            const std::uint32_t segments = group.range.segments[list];
            const std::uint32_t bunch = group.range.bunch;
            reset[list] = DrawIndexed{(segments * 6 + 3) * bunch, 0, bunch > 1 ? bunchFirstIndex(segments) : 0, 0, first};
            first += field.capacity[list];
        }
        cmd.updateBuffer<DrawIndexed>(*field.args.handle(), 0, reset);
        if (field.has_plants) {
            cmd.fillBuffer(*field.plant_draws.handle(), 0, VK_WHOLE_SIZE, 0u);
            any_plants = true;
        }
    }
    constexpr auto compute_stage = vk::PipelineStageFlagBits2::eComputeShader;
    const auto storage_access = vk::AccessFlagBits2::eShaderStorageRead | vk::AccessFlagBits2::eShaderStorageWrite;
    memoryBarrier(cmd, vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferWrite, compute_stage,
                  storage_access);

    // --- Briznas: cada anillo, solo en el rectangulo que se ve de cada tesela ---
    // (Solo suman en contadores y escriben huecos distintos: sin barreras
    // entre despachos.)
    const auto tile_rect = [](const Terrain& t) {
        return GroundRect{t.desc.origin.x, t.desc.origin.z, t.desc.origin.x + t.desc.size, t.desc.origin.z + t.desc.size};
    };
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *s.cull);
    for (const Group& group : groups) {
        for (Terrain* t : group.tiles) {
            cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *s.cull_layout, 0,
                                   {*t->sets[frame], *group.field->sets[frame]}, nullptr);
            for (std::uint32_t ring = 0; ring < group.range.rings; ++ring) {
                const float scale = std::exp2(static_cast<float>(ring));
                const float reach = std::min(group.range.full * scale * 2.0f, group.range.max_distance);
                dispatchCells(cmd, s.cull_layout, intersect(visibleGround(view_projection, camera_position, reach), tile_rect(*t)),
                              group.range.spacing * scale, ring);
            }
        }
    }

    // --- Plantas ---
    s.view_projection = view_projection;
    s.view_camera = camera_position;
    if (any_plants && plant_shadow_) plant_shadow_->plants = 8;
    if (any_plants) {
        cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *s.plant_cull);
        for (const Group& group : groups) {
            const GrassSystem::Field& field = *group.field;
            if (!field.has_plants) continue;
            for (std::uint32_t grid = 0; grid < kPlantGrids; ++grid) {
                if (group.range.plant_reach[grid] <= 0.0f) continue;
                const GroundRect seen = visibleGround(view_projection, camera_position, group.range.plant_reach[grid],
                                                      grid == 2 ? group.range.bush_radius + 0.5f : 1.2f);
                for (Terrain* t : group.tiles) {
                    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *s.plant_cull_layout, 0,
                                           {*t->sets[frame], *field.plant_sets[frame]}, nullptr);
                    dispatchCells(cmd, s.plant_cull_layout, intersect(seen, tile_rect(*t)), group.range.plant_cell[grid], grid, 0,
                                  field.plant_capacity);
                }
            }
        }
        // De la lista revuelta a un tramo por comando.
        cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *s.plant_sort);
        for (std::uint32_t stage = 0; stage < 2; ++stage) {
            memoryBarrier(cmd, compute_stage, vk::AccessFlagBits2::eShaderStorageWrite, compute_stage, storage_access);
            for (const Group& group : groups) {
                const GrassSystem::Field& field = *group.field;
                if (!field.has_plants) continue;
                cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *s.plant_sort_layout, 0, *field.plant_sets[frame], nullptr);
                cmd.pushConstants<SortPush>(*s.plant_sort_layout, vk::ShaderStageFlagBits::eCompute, 0,
                                            SortPush{stage, field.plant_capacity});
                cmd.dispatch(stage == 0 ? 1 : (field.plant_capacity + 63) / 64, 1, 1);
            }
        }
    }
    memoryBarrier(cmd, compute_stage, vk::AccessFlagBits2::eShaderStorageWrite,
                  vk::PipelineStageFlagBits2::eDrawIndirect | vk::PipelineStageFlagBits2::eVertexShader,
                  vk::AccessFlagBits2::eIndirectCommandRead | vk::AccessFlagBits2::eShaderStorageRead);
}

// --- La sombra del sol de las plantas y la hierba alta (plant_shadow.glsl) ---

void TerrainPass::createPlantShadowMaps(std::uint32_t resolution) {
    PlantShadowMaps& s = *plant_shadow_;
    if (s.resolution == resolution) return;
    VulkanImage image;
    image.create(*device_, vk::Extent2D{resolution, resolution}, kPlantShadowFormat,
                 vk::ImageUsageFlagBits::eDepthStencilAttachment | vk::ImageUsageFlagBits::eSampled |
                     vk::ImageUsageFlagBits::eTransferDst,
                 vk::ImageAspectFlagBits::eDepth, kPlantShadowMaps, vk::Format::eUndefined, "Sombra de las plantas");
    if (s.image.isValid()) s.retired.push_back(PlantShadowMaps::Old{std::move(s.image), frames_ + 1});
    s.image = std::move(image);
    s.resolution = resolution;
    s.fresh = true;
    s.maps = {};
    ++plant_shadow_revision_;
}

vk::ImageView TerrainPass::plantShadowView() const {
    return plant_shadow_ && plant_shadow_->image.isValid() ? *plant_shadow_->image.view() : vk::ImageView{};
}

vk::Sampler TerrainPass::plantShadowSampler() const { return plant_shadow_ ? *plant_shadow_->sampler : vk::Sampler{}; }

float TerrainPass::groundNear(float x, float y, float z) const {
    for (const auto& [id, terrain] : terrains_) {
        const TerrainDesc& d = terrain->desc;
        if (!d.visible || !terrain->relief.valid() || d.size <= 0.0f) continue;
        const float u = (x - d.origin.x) / d.size;
        const float v = (z - d.origin.z) / d.size;
        if (u < 0.0f || v < 0.0f || u >= 1.0f || v >= 1.0f) continue;
        const std::array<float, 2> range = terrain->relief.rangeAt(u, v);
        return std::clamp(y, d.origin.y + range[0] * d.max_height, d.origin.y + range[1] * d.max_height);
    }
    return y;
}

void TerrainPass::planPlantShadow(const core::Vec3& camera, const core::Vec3& forward,
                                  const std::array<double, 3>& world_origin, float strength) {
    plant_shadow_params_[0].w = 0.0f;
    if (!plant_shadow_) return;
    PlantShadowMaps& s = *plant_shadow_;
    for (PlantShadowMaps::Old& old : s.retired) --old.frames;
    std::erase_if(s.retired, [](const PlantShadowMaps::Old& old) { return old.frames == 0; });
    ++s.frame;
    if (s.plants > 0) --s.plants;
    for (PlantShadowMaps::Map& map : s.maps) {
        if (map.due) map.drawn = false;  // se quedo sin grabar
        map.due = false;
    }
    // Con el sol a ras, la sombra de una mata son decenas de metros de nada: se
    // apaga entre 3 y 1 grados.
    const float climb = std::clamp((grass_to_sun_.y - 0.017f) / 0.035f, 0.0f, 1.0f);
    strength *= climb * climb * (3.0f - 2.0f * climb);
    if (!grass_ || *grass_->plant_shadow == nullptr || !grass_shadows_ || s.failed || s.plants == 0 || !(strength > 0.0f)) {
        for (PlantShadowMaps::Map& map : s.maps) map.drawn = false;
        if (s.resolution > 1 && ++s.idle > 600) createPlantShadowMaps(1);  // no se queda su memoria
        return;
    }
    s.idle = 0;
    const std::uint32_t resolution = grass_tier_ == HardwareTier::Low ? 1024 : (grass_tier_ == HardwareTier::Medium ? 1536 : 2048);
    if (s.resolution != resolution) {
        try {
            createPlantShadowMaps(resolution);
        } catch (const std::exception& e) {
            std::cerr << "[Terreno] Sin memoria para la sombra de las plantas: " << e.what() << "\n";
            s.failed = true;
            return;
        }
    }
    // El sol del dia se mueve muy poco cada frame. Los mapas no giran con el
    // hasta que se nota (una decima de grado): cada giro cambia todos sus
    // texeles y el borde de las sombras herviria.
    if (core::length(s.to_sun - grass_to_sun_) > 0.0015f || s.world_origin != world_origin) {
        s.to_sun = grass_to_sun_;
        s.world_origin = world_origin;
        for (PlantShadowMaps::Map& map : s.maps) map.drawn = false;
    }
    const core::Vec3 to_sun = s.to_sun;
    // Ejes: x, horizontal y de lado al sol; y, hacia arriba (y su inversa: x cruz y = hacia el sol).
    core::Vec3 axis_x{to_sun.z, 0.0f, -to_sun.x};
    const float side = core::length(axis_x);
    axis_x = side > 1e-3f ? axis_x * (1.0f / side) : core::Vec3{1.0f, 0.0f, 0.0f};
    const core::Vec3 axis_y = core::cross(to_sun, axis_x);
    plant_shadow_params_[0] = core::Vec4{axis_x.x, axis_x.y, axis_x.z, std::min(strength, 1.0f)};
    plant_shadow_params_[1] = core::Vec4{axis_y.x, axis_y.y, axis_y.z, kPlantShadowDepth};
    plant_shadow_params_[5].w = 1.0f / static_cast<float>(resolution);
    std::array<float*, kPlantShadowMaps> per_height = {&plant_shadow_params_[5].x, &plant_shadow_params_[5].y,
                                                       &plant_shadow_params_[5].z};
    for (std::uint32_t i = 0; i < kPlantShadowMaps; ++i) {
        PlantShadowMaps::Map& map = s.maps[i];
        const float size = kPlantShadowSize[i];
        const std::uint32_t every = kPlantShadowEvery[i];
        // (Los de cada varios frames, en frames distintos.)
        const bool turn = s.frame % every == (i == 1 ? 1u : 0u);
        if (map.drawn && !turn && core::length(camera - map.camera) < 0.1f * size) continue;
        map.due = true;
        map.camera = camera;
        // Delante de la camara, a la altura del suelo.
        core::Vec3 center{camera.x + forward.x * 0.25f * size, 0.0f, camera.z + forward.z * 0.25f * size};
        center.y = groundNear(center.x, camera.y - 1.7f, center.z);
        // Con el sol bajo el suelo se ve de canto: el mapa se aplasta (mas nitido).
        const float squash = std::ceil(std::clamp(to_sun.y, 0.0f, 1.0f) * 16.0f) / 16.0f;
        const float height = std::min(size * squash + 2.0f * kPlantShadowMargin[i], size);
        // Encajado en sus texeles: al andar la sombra no tiembla.
        const float texel_x = size / static_cast<float>(resolution);
        const float texel_y = height / static_cast<float>(resolution);
        const float x = std::round(core::dot(center, axis_x) / texel_x) * texel_x;
        const float y = std::round(core::dot(center, axis_y) / texel_y) * texel_y;
        center = axis_x * x + axis_y * y + to_sun * core::dot(center, to_sun);
        plant_shadow_params_[2 + i] = core::Vec4{center.x, center.y, center.z, 1.0f / size};
        *per_height[i] = 1.0f / height;
    }
}

void TerrainPass::recordPlantShadow(const vk::raii::CommandBuffer& cmd, std::uint32_t frame,
                                    const vk::raii::DescriptorSet& frame_set) {
    if (!plant_shadow_ || !plant_shadow_->image.isValid()) return;
    PlantShadowMaps& s = *plant_shadow_;
    s.clear(cmd);
    if (!grass_ || *grass_->plant_shadow == nullptr || s.resolution <= 1) return;
    if (std::none_of(s.maps.begin(), s.maps.end(), [](const PlantShadowMaps::Map& map) { return map.due; })) return;
    GrassSystem& g = *grass_;
    std::vector<const GrassSystem::Field*> fields;
    for (const auto& field : g.fields) {
        if (field->used && field->has_plants && frame < field->shadow[0].sets.size() && (field->render_layers & view_layers_) != 0u) {
            fields.push_back(field.get());
        }
    }

    // --- El reparto de cada mapa ---
    constexpr auto compute_stage = vk::PipelineStageFlagBits2::eComputeShader;
    const auto storage_access = vk::AccessFlagBits2::eShaderStorageRead | vk::AccessFlagBits2::eShaderStorageWrite;
    if (!fields.empty()) {
        memoryBarrier(cmd, vk::PipelineStageFlagBits2::eDrawIndirect | vk::PipelineStageFlagBits2::eVertexShader,
                      vk::AccessFlagBits2::eIndirectCommandRead | vk::AccessFlagBits2::eShaderStorageRead,
                      vk::PipelineStageFlagBits2::eTransfer | compute_stage,
                      vk::AccessFlagBits2::eTransferWrite | vk::AccessFlagBits2::eShaderStorageWrite);
        for (std::uint32_t map = 0; map < kPlantShadowMaps; ++map) {
            if (!s.maps[map].due) continue;
            for (const GrassSystem::Field* field : fields) {
                cmd.fillBuffer(*field->shadow[map].draws.handle(), 0, VK_WHOLE_SIZE, 0u);
            }
        }
        memoryBarrier(cmd, vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferWrite, compute_stage, storage_access);

        // Hasta donde puede llegar la sombra de lo mas alto, y hacia donde.
        const core::Vec3 to_sun = s.to_sun;
        const float flat = std::sqrt(to_sun.x * to_sun.x + to_sun.z * to_sun.z);
        float tallest = 3.0f;
        float widest = 1.2f;
        for (const GrassSystem::Field* field : fields) {
            if (field->range.plant_reach[2] <= 0.0f) continue;
            tallest = std::max(tallest, field->range.bush_height);
            widest = std::max(widest, field->range.bush_radius);
        }
        const float reach = std::min(tallest * flat / std::max(to_sun.y, 0.03f), 40.0f);
        const float dir_x = flat > 1e-3f ? to_sun.x / flat : 0.0f;
        const float dir_z = flat > 1e-3f ? to_sun.z / flat : 1.0f;
        cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *g.plant_cull);
        for (std::uint32_t map = 0; map < kPlantShadowMaps; ++map) {
            if (!s.maps[map].due) continue;
            // El suelo que entra en el mapa, alargado hacia el sol.
            const core::Vec4& place = plant_shadow_params_[2 + map];
            const float half = 0.5f * kPlantShadowSize[map] + widest;
            GroundRect ground{place.x, place.z, place.x, place.z};
            for (int corner = 0; corner < 4; ++corner) {
                const float across = (corner & 1) != 0 ? half : -half;
                const float along = (corner & 2) != 0 ? half + reach : -half;
                const float x = place.x + plant_shadow_params_[0].x * across + dir_x * along;
                const float z = place.z + plant_shadow_params_[0].z * across + dir_z * along;
                ground = {std::min(ground.x0, x), std::min(ground.z0, z), std::max(ground.x1, x), std::max(ground.z1, z)};
            }
            // Y de el, lo que se ve (con la holgura de plantCastsShadow).
            GroundRect seen = visibleGround(g.view_projection, g.view_camera, 0.75f * kPlantShadowSize[map]);
            const float slack = reach + 0.09f * static_cast<float>(map) * kPlantShadowSize[map];
            seen = {seen.x0 - slack, seen.z0 - slack, seen.x1 + slack, seen.z1 + slack};
            ground = intersect(ground, seen);
            for (const GrassSystem::Field* field : fields) {
                // (De la rejilla de las pequenas solo se ve la sombra de cerca.)
                for (std::uint32_t grid = map == 0 ? 0u : 1u; grid < kPlantGrids; ++grid) {
                    const float limit = field->range.plant_reach[grid];
                    if (limit <= 0.0f) continue;
                    const GroundRect near_rect = intersect(ground, GroundRect{g.view_camera.x - limit, g.view_camera.z - limit,
                                                                              g.view_camera.x + limit, g.view_camera.z + limit});
                    for (const Terrain* t : field->tiles) {
                        const GroundRect tile{t->desc.origin.x, t->desc.origin.z, t->desc.origin.x + t->desc.size,
                                              t->desc.origin.z + t->desc.size};
                        const GroundRect rect = intersect(near_rect, tile);
                        if (rect.empty()) continue;
                        cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *g.plant_cull_layout, 0,
                                               {*t->sets[frame], *field->shadow[map].sets[frame]}, nullptr);
                        dispatchCells(cmd, g.plant_cull_layout, rect, field->range.plant_cell[grid], grid, 1 + map,
                                      kPlantShadowCapacity[map]);
                    }
                }
            }
        }
        cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *g.plant_sort);
        for (std::uint32_t stage = 0; stage < 2; ++stage) {
            memoryBarrier(cmd, compute_stage, vk::AccessFlagBits2::eShaderStorageWrite, compute_stage, storage_access);
            for (std::uint32_t map = 0; map < kPlantShadowMaps; ++map) {
                if (!s.maps[map].due) continue;
                for (const GrassSystem::Field* field : fields) {
                    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *g.plant_sort_layout, 0, *field->shadow[map].sets[frame],
                                           nullptr);
                    cmd.pushConstants<SortPush>(*g.plant_sort_layout, vk::ShaderStageFlagBits::eCompute, 0,
                                                SortPush{stage, kPlantShadowCapacity[map]});
                    cmd.dispatch(stage == 0 ? 1 : (kPlantShadowCapacity[map] + 63) / 64, 1, 1);
                }
            }
        }
        memoryBarrier(cmd, compute_stage, vk::AccessFlagBits2::eShaderStorageWrite,
                      vk::PipelineStageFlagBits2::eDrawIndirect | vk::PipelineStageFlagBits2::eVertexShader,
                      vk::AccessFlagBits2::eIndirectCommandRead | vk::AccessFlagBits2::eShaderStorageRead);
    }

    // --- El dibujo (sin plantas, vacio: a plena luz) ---
    constexpr auto kDepthStages = vk::PipelineStageFlagBits2::eEarlyFragmentTests | vk::PipelineStageFlagBits2::eLateFragmentTests;
    constexpr auto kDepthAccess =
        vk::AccessFlagBits2::eDepthStencilAttachmentRead | vk::AccessFlagBits2::eDepthStencilAttachmentWrite;
    const vk::Extent2D extent{s.resolution, s.resolution};
    for (std::uint32_t map = 0; map < kPlantShadowMaps; ++map) {
        if (!s.maps[map].due) continue;
        s.turn(cmd, map, 1, s.readers, vk::AccessFlagBits2::eShaderSampledRead, kDepthStages, kDepthAccess, vk::ImageLayout::eUndefined,
             compat::depthAttachmentLayout());
        vk::RenderingAttachmentInfo depth{};
        depth.imageView = *s.image.layerView(map);
        depth.imageLayout = compat::depthAttachmentLayout();
        depth.loadOp = vk::AttachmentLoadOp::eClear;
        depth.storeOp = vk::AttachmentStoreOp::eStore;
        depth.clearValue = vk::ClearValue{vk::ClearDepthStencilValue{1.0f, 0}};
        vk::RenderingInfo rendering{};
        rendering.renderArea = vk::Rect2D{vk::Offset2D{0, 0}, extent};
        rendering.layerCount = 1;
        rendering.pDepthAttachment = &depth;
        compat::beginRendering(cmd, rendering);
        if (!fields.empty()) {
            cmd.setViewport(0, vk::Viewport{0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height), 0.0f, 1.0f});
            cmd.setScissor(0, vk::Rect2D{vk::Offset2D{0, 0}, extent});
            cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *g.plant_shadow);
            cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *g.plant_shadow_layout, 0, *frame_set, nullptr);
            cmd.pushConstants<std::uint32_t>(*g.plant_shadow_layout, vk::ShaderStageFlagBits::eVertex, 0, map);
            for (const GrassSystem::Field* field : fields) {
                cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *g.plant_shadow_layout, 1, *field->shadow[map].sets[frame],
                                       nullptr);
                g.drawKinds(*device_, cmd, *field, field->shadow[map].draws, static_cast<int>(map));
            }
        }
        compat::endRendering(cmd);
        s.turn(cmd, map, 1, vk::PipelineStageFlagBits2::eLateFragmentTests, vk::AccessFlagBits2::eDepthStencilAttachmentWrite, s.readers,
               vk::AccessFlagBits2::eShaderSampledRead, compat::depthAttachmentLayout(), compat::depthReadOnlyLayout());
        s.maps[map].due = false;
        s.maps[map].drawn = true;
    }
}

void TerrainPass::setPsx(bool psx) {
    psx_ = psx;
    if (psx) preparePsx(2);
}

void TerrainPass::preparePsx(int part) {
    const auto index = static_cast<std::size_t>(part);
    if (psx_tried_[index] || device_ == nullptr || (part == 2 && !grass_)) return;
    psx_tried_[index] = true;
    try {
        if (part == 2) {
            grass_->create_psx(*grass_);
        } else {
            const compat::SpecializationScope scope(compat::kPsxConstant);
            psx_pipelines_[index] = createTerrainPipeline(false, false, part == 1, false);
        }
    } catch (const std::exception& e) {
        std::cerr << "[TerrainPass] Sin la version PSX " << (part == 2 ? "de la hierba: " : "del terreno: ") << e.what() << '\n';
    }
}

void TerrainPass::recordGrassGBuffer(const vk::raii::CommandBuffer& cmd, std::uint32_t frame,
                                     const vk::raii::DescriptorSet& frame_set) const {
    if (!grass_) return;
    const GrassSystem& s = *grass_;
    // (Sin hierba este frame, o sus capas no se ven en esta vista: RM2-capas.)
    const auto seen = [&](const GrassSystem::Field& field) {
        return field.used && frame < field.sets.size() && (field.render_layers & view_layers_) != 0u;
    };
    // Las plantas antes que las briznas: tapan mas por triangulo.
    bool bound = false;
    for (const auto& field : s.fields) {
        if (!seen(*field) || !field->has_plants) continue;
        if (!bound) {
            cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, psx_ && *s.psx_plant_draw ? *s.psx_plant_draw : *s.plant_draw);
            cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *s.plant_draw_layout, 0, *frame_set, nullptr);
            bound = true;
        }
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *s.plant_draw_layout, 1, *field->plant_sets[frame], nullptr);
        s.drawKinds(*device_, cmd, *field, field->plant_draws);
    }
    bound = false;
    for (const auto& field : s.fields) {
        if (!seen(*field)) continue;
        if (!bound) {
            cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, psx_ && *s.psx_draw ? *s.psx_draw : *s.draw);
            cmd.bindIndexBuffer(*s.indices.handle(), 0, vk::IndexType::eUint16);
            cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *s.draw_layout, 0, *frame_set, nullptr);
            bound = true;
        }
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *s.draw_layout, 1, *field->sets[frame], nullptr);
        for (std::uint32_t list = 0; list < kGrassLists; ++list) {  // de cerca a lejos
            const std::uint32_t push = field->segments[list] | (field->bunch > 1 ? field->bunch << 8 : 0u);
            cmd.pushConstants<std::uint32_t>(*s.draw_layout, vk::ShaderStageFlagBits::eVertex, 0, push);
            cmd.drawIndexedIndirect(*field->args.handle(), sizeof(DrawIndexed) * list, 1, sizeof(DrawIndexed));
        }
    }
}

}  // namespace cramion::gfx
