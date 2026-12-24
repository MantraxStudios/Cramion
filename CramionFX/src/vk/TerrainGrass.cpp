// Hierba y plantas de los terrenos (la mitad de TerrainPass que las genera y
// las dibuja). Nada en la CPU por brizna ni por planta: cada frame la GPU las
// reparte alrededor de la camara (grass_cull.comp, plant_cull.comp) sobre las
// teselas que se ven.
//
//   - Briznas: millones de hojas sin malla, en matas, con la densidad en
//     PANTALLA constante (menos y mas anchas con la distancia, en la misma
//     proporcion). Cuatro listas segun el detalle.
//   - Plantas: las mallas de asset::PlantGenerator (hierba alta, trebol,
//     helechos, juncos, flores, cardos, brezo, arbustillos...), elegidas por
//     la mezcla del terreno y por el sitio (capa, humedad, pendiente, altura).
//   - El suelo sigue siendo el mismo prado donde ya no hay briznas
//     (terrain.frag con los parametros de grassFloor).
//
// Un "campo" son los buffers de una descripcion de hierba: todas las teselas
// con la misma (las de un TerrainGrid) comparten uno, con sitio para lo que
// cabe a la vista. Antes cada tesela tenia el suyo de 96 MB.

#include "CramionFX/asset/PlantGenerator.h"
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
    core::Vec4 sun;
    core::Mat4 view_projection;
    core::Vec4 interactors[kMaxGrassInteractors];
    core::Vec4 water[kMaxGrassWater * 2];
    GpuGrassPlant plants[kMaxGrassPlants];
    core::Vec4 canopy;
    std::uint32_t canopy_cells[kCanopySide * kCanopySide / 4];
};
static_assert(sizeof(GpuGrassParams) == 16 * (14 + 4 + kMaxGrassInteractors + kMaxGrassWater * 2 + 5 * kMaxGrassPlants + 1) +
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
    std::uint32_t ring;
};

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
    // Plantas. Dos rejillas: la de las pequenas y la de las grandes.
    float plant_scale = 1.0f;     // de sus distancias
    float plant_limit = 1000.0f;  // como mucho hasta aqui (m)
    int plant_lod = 0;            // nivel minimo
    float plant_density = 0.0f;   // por m2
    std::array<float, 2> plant_cell{0.6f, 1.2f};   // lado de la celda (m)
    std::array<float, 2> plant_reach{0.0f, 0.0f};  // hasta donde llega la que mas (0 = ninguna)
    bool low_patches = false;  // hay plantas bajas: rodales de hierba corta donde crecen
    std::uint32_t plant_capacity = 0;
};

// Como vive cada tipo: de que rejilla sale, hasta donde se ve con cada nivel
// (m, en Alto, a tamano 1) y cuanta agua aguanta sobre el pie.
struct PlantHabit {
    float near_end;  // hasta aqui, todo el detalle
    float mid_end;   // hasta aqui, el medio
    float far_end;   // hasta aqui se dibuja
    int size_class;
    float wade;
};
PlantHabit plantHabit(int kind) {
    static constexpr std::array<PlantHabit, asset::kPlantKindCount> kHabits = {{
        {4.5f, 13.0f, 30.0f, 0, -0.02f},   // hierba corta
        {7.0f, 22.0f, 110.0f, 1, 0.02f},   // hierba alta
        {6.5f, 20.0f, 95.0f, 1, -0.02f},   // mata seca
        {4.5f, 12.0f, 28.0f, 0, -0.02f},   // trebol
        {5.5f, 15.0f, 38.0f, 0, -0.02f},   // hoja ancha
        {7.0f, 20.0f, 100.0f, 1, -0.02f},  // helecho
        {7.0f, 20.0f, 100.0f, 1, 0.3f},    // junco
        {9.0f, 28.0f, 150.0f, 1, 0.75f},   // espadana
        {5.0f, 14.0f, 42.0f, 0, -0.02f},   // margarita
        {5.5f, 16.0f, 55.0f, 0, -0.02f},   // amapola
        {5.0f, 14.0f, 42.0f, 0, 0.0f},     // boton de oro
        {5.5f, 17.0f, 60.0f, 0, -0.02f},   // espliego
        {6.5f, 20.0f, 75.0f, 1, -0.02f},   // cardo
        {6.5f, 20.0f, 75.0f, 1, -0.02f},   // ortiga
        {5.5f, 17.0f, 85.0f, 1, -0.02f},   // brezo
        {7.5f, 23.0f, 150.0f, 1, -0.02f},  // arbustillo
    }};
    return kHabits[static_cast<std::size_t>(std::clamp(kind, 0, asset::kPlantKindCount - 1))];
}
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
    std::array<float, 2> share_of{};
    for (std::size_t i = 0; i < plants; ++i) {
        const GrassPlant& plant = g.plants[i];
        if (!(plant.weight > 0.0f)) continue;
        const PlantHabit habit = plantHabit(plant.kind);
        const auto grid = static_cast<std::size_t>(habit.size_class);
        weights += plant.weight;
        share_of[grid] += plant.weight;
        // Las mas altas se ven desde mas lejos.
        r.plant_reach[grid] = std::max(r.plant_reach[grid], std::min(habit.far_end * r.plant_scale * std::sqrt(plantSize(g, plant)),
                                                                     r.plant_limit));
    }
    if (weights > 0.0f && r.plant_density > 0.0f && r.plant_scale > 0.0f) {
        const std::array<float, 2> smallest = {0.16f, 0.3f};
        for (std::size_t grid = 0; grid < 2; ++grid) {
            const float asked_here = r.plant_density * share_of[grid] / weights;
            r.plant_cell[grid] = std::clamp(std::sqrt(0.33f / std::max(asked_here, 1e-3f)), smallest[grid], r.plant_cell[grid]);
        }
        r.plant_capacity = static_cast<std::uint32_t>(budget);
        r.low_patches = share_of[0] > 0.0f;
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
GroundRect visibleGround(const core::Mat4& view_projection, const core::Vec3& camera, float reach) {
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
    constexpr float kMargin = 1.2f;  // lo que asoma desde fuera (matas, viento)
    rect.x0 -= kMargin;
    rect.z0 -= kMargin;
    rect.x1 += kMargin;
    rect.z1 += kMargin;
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

void memoryBarrier(const vk::raii::CommandBuffer& cmd, vk::PipelineStageFlags2 src_stage, vk::AccessFlags2 src_access,
                   vk::PipelineStageFlags2 dst_stage, vk::AccessFlags2 dst_access) {
    vk::MemoryBarrier2 b{};
    b.srcStageMask = src_stage;
    b.srcAccessMask = src_access;
    b.dstStageMask = dst_stage;
    b.dstAccessMask = dst_access;
    compat::pipelineBarrier(cmd, vk::DependencyInfo{}.setMemoryBarriers(b));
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
        // Lo de este frame.
        bool used = false;
        bool has_plants = false;
        std::uint32_t render_layers = 1u;
        std::uint32_t kinds = 0;  // un bit por tipo de planta de su mezcla
        std::array<std::uint32_t, kGrassLists> segments{};
        std::uint32_t bunch = 1;
    };
    struct Retired {
        std::unique_ptr<Field> field;
        std::uint32_t frames = 0;
    };
    // Las mallas de las plantas: las hace una tarea y se copian sin esperar.
    struct Meshes {
        VulkanBuffer vertices;
        VulkanBuffer indices;
        VulkanBuffer table;
        std::array<float, asset::kPlantKindCount> height{};
        std::array<float, asset::kPlantKindCount> radius{};
        std::shared_ptr<GpuTicket> ticket;
        std::atomic<int> state{0};  // 0 haciendose, 1 enviadas, 2 fallo, 3 listas
    };

    vk::raii::DescriptorSetLayout set_layout{nullptr};
    vk::raii::DescriptorSetLayout plant_set_layout{nullptr};
    vk::raii::PipelineLayout cull_layout{nullptr};
    vk::raii::PipelineLayout plant_cull_layout{nullptr};
    vk::raii::PipelineLayout plant_sort_layout{nullptr};
    vk::raii::PipelineLayout draw_layout{nullptr};
    vk::raii::PipelineLayout plant_draw_layout{nullptr};
    vk::raii::Pipeline cull{nullptr};
    vk::raii::Pipeline plant_cull{nullptr};
    vk::raii::Pipeline plant_sort{nullptr};
    vk::raii::Pipeline draw{nullptr};
    vk::raii::Pipeline plant_draw{nullptr};
    VulkanBuffer indices;  // los de una brizna del mayor numero de tramos
    std::shared_ptr<Meshes> meshes;
    std::vector<std::unique_ptr<Field>> fields;
    std::vector<Retired> retired;

    std::unique_ptr<Field> createField(const VulkanDevice& device, std::uint32_t frames,
                                       const std::array<std::uint32_t, kGrassLists>& capacity,
                                       std::uint32_t plant_capacity) const;
    void writePlantSets(const VulkanDevice& device, Field& field) const;
    static void buildMeshes(const VulkanDevice& device, const std::shared_ptr<Meshes>& meshes);
    // Un campo para `signature` con sitio para `range`: el mismo del frame
    // anterior, uno libre que sirva, o uno nuevo.
    Field* acquire(const VulkanDevice& device, std::uint32_t frames, std::uint64_t signature, const GrassRange& range,
                   std::uint32_t pool_size);
};

void TerrainPass::createGrassPipelines(const VulkanDevice& device, const vk::raii::DescriptorSetLayout& frame_layout,
                                       std::array<vk::Format, GBuffer::kColorAttachmentCount> gbuffer_formats,
                                       vk::Format depth_format) {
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
        const std::array<vk::DescriptorSetLayoutBinding, 5> bindings = {{
            {0, vk::DescriptorType::eUniformBuffer, 1, all},
            {1, storage, 1, compute | vertex_stage},  // plantas
            {2, storage, 1, compute},                 // comandos y contadores
            {3, storage, 1, compute | vertex_stage},  // orden
            {4, storage, 1, compute},                 // las mallas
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
        return vk::raii::Pipeline(device.handle(), device.pipelineCache(), info);
    };
    s.cull_layout = make_layout({*set_layout_, *s.set_layout}, compute, sizeof(CullPush));
    s.plant_cull_layout = make_layout({*set_layout_, *s.plant_set_layout}, compute, sizeof(CullPush));
    s.plant_sort_layout = make_layout({*s.plant_set_layout}, compute, sizeof(std::uint32_t));
    s.cull = make_compute("grass_cull.comp.spv", s.cull_layout);
    s.plant_cull = make_compute("plant_cull.comp.spv", s.plant_cull_layout);
    s.plant_sort = make_compute("plant_sort.comp.spv", s.plant_sort_layout);

    // Dibujo: set 0 el del frame, set 1 el del campo.
    s.draw_layout = make_layout({*frame_layout, *s.set_layout}, vertex_stage, sizeof(std::uint32_t));
    s.plant_draw_layout = make_layout({*frame_layout, *s.plant_set_layout}, vertex_stage, 0);
    const auto make_draw = [&](const char* vertex_shader, const char* fragment_shader,
                               const vk::PipelineVertexInputStateCreateInfo& vertex_input,
                               const vk::raii::PipelineLayout& layout) {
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
        rendering.depthAttachmentFormat = depth_format;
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
    {
        const vk::PipelineVertexInputStateCreateInfo none{};  // sin vertices: salen del indice
        s.draw = make_draw("grass.vert.spv", "grass.frag.spv", none, s.draw_layout);
    }
    {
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
        s.plant_draw = make_draw("plant.vert.spv", "plant.frag.spv", input, s.plant_draw_layout);
    }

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
    field->params.resize(frames);
    for (VulkanBuffer& b : field->params) {
        b.create(device, sizeof(GpuGrassParams), vk::BufferUsageFlagBits::eUniformBuffer,
                 vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
    }

    const std::array<vk::DescriptorPoolSize, 2> sizes = {{
        {vk::DescriptorType::eUniformBuffer, frames * 2},
        {vk::DescriptorType::eStorageBuffer, frames * 6},
    }};
    vk::DescriptorPoolCreateInfo pool_info{};
    pool_info.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet;
    pool_info.maxSets = frames * 2;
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
    return field;
}

// Los sets de las plantas necesitan las mallas: se escriben cuando llegan
// (hasta entonces el campo no dibuja plantas y ningun frame los usa).
void TerrainPass::GrassSystem::writePlantSets(const VulkanDevice& device, Field& field) const {
    for (std::size_t f = 0; f < field.plant_sets.size(); ++f) {
        const vk::DescriptorBufferInfo params{*field.params[f].handle(), 0, sizeof(GpuGrassParams)};
        const vk::DescriptorBufferInfo plants{*field.plants.handle(), 0, VK_WHOLE_SIZE};
        const vk::DescriptorBufferInfo draws{*field.plant_draws.handle(), 0, VK_WHOLE_SIZE};
        const vk::DescriptorBufferInfo order{*field.plant_order.handle(), 0, VK_WHOLE_SIZE};
        const vk::DescriptorBufferInfo table{*meshes->table.handle(), 0, VK_WHOLE_SIZE};
        const std::array<vk::WriteDescriptorSet, 5> writes = {{
            {*field.plant_sets[f], 0, 0, 1, vk::DescriptorType::eUniformBuffer, nullptr, &params},
            {*field.plant_sets[f], 1, 0, 1, vk::DescriptorType::eStorageBuffer, nullptr, &plants},
            {*field.plant_sets[f], 2, 0, 1, vk::DescriptorType::eStorageBuffer, nullptr, &draws},
            {*field.plant_sets[f], 3, 0, 1, vk::DescriptorType::eStorageBuffer, nullptr, &order},
            {*field.plant_sets[f], 4, 0, 1, vk::DescriptorType::eStorageBuffer, nullptr, &table},
        }};
        device.handle().updateDescriptorSets(writes, nullptr);
    }
}

// Hilo de trabajo: las 144 mallas (unos 50 ms) en dos buffers y su copia a la GPU.
void TerrainPass::GrassSystem::buildMeshes(const VulkanDevice& device, const std::shared_ptr<Meshes>& meshes) {
    std::vector<asset::PlantVertex> vertices;
    std::vector<std::uint16_t> indices;
    std::vector<GpuPlantMesh> table;
    for (int kind = 0; kind < asset::kPlantKindCount; ++kind) {
        const auto k = static_cast<std::size_t>(kind);
        for (int variant = 0; variant < asset::kPlantVariants; ++variant) {
            for (int lod = 0; lod < asset::kPlantLods; ++lod) {
                const asset::PlantMeshData mesh = asset::buildPlant(static_cast<asset::PlantKind>(kind), variant, lod);
                table.push_back(GpuPlantMesh{static_cast<std::uint32_t>(mesh.indices.size()),
                                             static_cast<std::uint32_t>(indices.size()),
                                             static_cast<std::int32_t>(vertices.size()), mesh.height});
                vertices.insert(vertices.end(), mesh.vertices.begin(), mesh.vertices.end());
                indices.insert(indices.end(), mesh.indices.begin(), mesh.indices.end());
                if (lod == 0) {
                    meshes->height[k] = std::max(meshes->height[k], mesh.height);
                    meshes->radius[k] = std::max(meshes->radius[k], mesh.radius);
                }
            }
        }
    }
    const vk::DeviceSize vertex_bytes = vertices.size() * sizeof(asset::PlantVertex);
    const vk::DeviceSize index_bytes = indices.size() * sizeof(std::uint16_t);
    const vk::DeviceSize table_bytes = table.size() * sizeof(GpuPlantMesh);
    const auto local = vk::MemoryPropertyFlagBits::eDeviceLocal;
    const auto copy_to = vk::BufferUsageFlagBits::eTransferDst;
    meshes->vertices.create(device, vertex_bytes, vk::BufferUsageFlagBits::eVertexBuffer | copy_to, local,
                            "Plantas: vertices");
    meshes->indices.create(device, index_bytes, vk::BufferUsageFlagBits::eIndexBuffer | copy_to, local,
                           "Plantas: indices");
    meshes->table.create(device, table_bytes, vk::BufferUsageFlagBits::eStorageBuffer | copy_to, local,
                         "Plantas: mallas");
    auto staging = std::make_shared<VulkanBuffer>();
    // (Cada trozo, alineado a 4 bytes: lo que pide vkCmdCopyBuffer.)
    const vk::DeviceSize index_at = vertex_bytes;
    const vk::DeviceSize table_at = (index_at + index_bytes + 15) & ~vk::DeviceSize{15};
    staging->create(device, table_at + table_bytes, vk::BufferUsageFlagBits::eTransferSrc,
                    vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
    staging->write(vertices.data(), vertex_bytes, 0);
    staging->write(indices.data(), index_bytes, index_at);
    staging->write(table.data(), table_bytes, table_at);
    meshes->ticket = device.submitAsync(
        [&](const vk::raii::CommandBuffer& cmd) {
            cmd.copyBuffer(*staging->handle(), *meshes->vertices.handle(), vk::BufferCopy{0, 0, vertex_bytes});
            cmd.copyBuffer(*staging->handle(), *meshes->indices.handle(), vk::BufferCopy{index_at, 0, index_bytes});
            cmd.copyBuffer(*staging->handle(), *meshes->table.handle(), vk::BufferCopy{table_at, 0, table_bytes});
            memoryBarrier(cmd, vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferWrite,
                          vk::PipelineStageFlagBits2::eVertexInput | vk::PipelineStageFlagBits2::eComputeShader,
                          vk::AccessFlagBits2::eVertexAttributeRead | vk::AccessFlagBits2::eIndexRead |
                              vk::AccessFlagBits2::eShaderStorageRead);
        },
        {staging, meshes});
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
    std::array<float, 4> crowns{};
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
        const float radius = std::clamp(grass_crowns_[(tree.packed >> 18) & 3u] * scale, 0.0f, 16.0f);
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
        const float dx = std::max({t.desc.origin.x - camera_position.x, 0.0f, camera_position.x - x1});
        const float dz = std::max({t.desc.origin.z - camera_position.z, 0.0f, camera_position.z - z1});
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
        if (distance > std::max({range.max_distance, range.plant_reach[0], range.plant_reach[1]}) + 1.0f) continue;
        group->distance = std::min(group->distance, distance);
        group->tiles.push_back(&t);
    }
    std::erase_if(groups, [](const Group& g) { return g.tiles.empty(); });
    std::sort(groups.begin(), groups.end(), [](const Group& a, const Group& b) { return a.distance < b.distance; });
    if (grass_pool_size_ > 0 && groups.size() > grass_pool_size_) groups.resize(grass_pool_size_);

    // Las mallas de las plantas, la primera vez que hacen falta (en otro hilo).
    const bool wants_plants =
        std::any_of(groups.begin(), groups.end(), [](const Group& g) { return g.range.plant_capacity > 0; });
    if (wants_plants && !s.meshes) {
        s.meshes = std::make_shared<GrassSystem::Meshes>();
        const VulkanDevice* device = device_;
        device_->runTask([device, meshes = s.meshes]() {
            try {
                GrassSystem::buildMeshes(*device, meshes);
                meshes->state.store(1, std::memory_order_release);
            } catch (const std::exception& e) {
                std::cerr << "[Terreno] No se pudieron crear las plantas: " << e.what() << "\n";
                meshes->state.store(2, std::memory_order_release);
            }
        });
    }
    if (s.meshes && s.meshes->state.load(std::memory_order_acquire) == 1 && s.meshes->ticket && s.meshes->ticket->done()) {
        s.meshes->ticket.reset();
        s.meshes->state.store(3, std::memory_order_release);
        for (const auto& f : s.fields) {
            if (f->plant_capacity > 0) s.writePlantSets(*device_, *f);
        }
    }
    const bool plants_ready = s.meshes && s.meshes->state.load(std::memory_order_acquire) == 3;

    for (Group& group : groups) {
        const std::size_t before = s.fields.size();
        GrassSystem::Field* field = nullptr;
        try {
            field = s.acquire(*device_, frames_, group.signature, group.range, grass_pool_size_);
        } catch (const std::exception& e) {
            std::cerr << "[Terreno] Sin memoria para la hierba: " << e.what() << "\n";
        }
        if (field == nullptr) continue;
        const bool fresh = field->signature == 0;
        if (fresh && before != s.fields.size()) field->idle = 0;
        if (fresh && plants_ready && field->plant_capacity > 0) s.writePlantSets(*device_, *field);
        field->used = true;
        field->idle = 0;
        field->signature = group.signature;
        field->render_layers = group.render_layers;
        field->segments = group.range.segments;
        field->bunch = group.range.bunch;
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
        field.has_plants = plants_ready && field.plant_capacity > 0 && r.plant_capacity > 0;
        if (field.has_plants) {
            const std::size_t count = std::min<std::size_t>(g.plants.size(), kMaxGrassPlants);
            float total = 0.0f;
            for (std::size_t i = 0; i < count; ++i) total += std::max(g.plants[i].weight, 0.0f);
            for (std::size_t i = 0; i < count; ++i) {
                const GrassPlant& plant = g.plants[i];
                const int kind = std::clamp(plant.kind, 0, asset::kPlantKindCount - 1);
                const PlantHabit habit = plantHabit(kind);
                const float part = std::max(plant.weight, 0.0f) / std::max(total, 1e-6f);
                if (part > 0.0f) field.kinds |= 1u << kind;
                const float size = plantSize(g, plant);
                GpuGrassPlant& out = p.plants[i];
                out.tint = core::Vec4{plant.tint.x, plant.tint.y, plant.tint.z, static_cast<float>(kind)};
                out.grow = core::Vec4{part, size, std::clamp(plant.patches, 0.0f, 1.0f),
                                      1.0f / std::clamp(plant.patch_size, 0.5f, 200.0f)};
                out.place = core::Vec4{static_cast<float>(plant.layer), std::clamp(plant.moisture, 0.0f, 1.0f),
                                       std::tan(std::clamp(plant.max_slope, 1.0f, 89.0f) * 3.14159265f / 180.0f),
                                       habit.near_end * r.plant_scale};
                out.range = core::Vec4{plant.min_height, plant.max_height, habit.mid_end * r.plant_scale,
                                       std::min(habit.far_end * r.plant_scale * std::sqrt(size), r.plant_limit)};
                out.size = core::Vec4{static_cast<float>(habit.size_class), habit.wade,
                                      s.meshes->height[static_cast<std::size_t>(kind)],
                                      s.meshes->radius[static_cast<std::size_t>(kind)]};
            }
            p.plant_cells = core::Vec4{r.plant_cell[0], r.plant_cell[1], r.plant_density * r.plant_cell[0] * r.plant_cell[0],
                                       r.plant_density * r.plant_cell[1] * r.plant_cell[1]};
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
    const auto dispatch = [&](const vk::raii::PipelineLayout& layout, const GroundRect& rect, float cell, std::uint32_t ring) {
        if (rect.empty()) return;
        CullPush push{};
        push.first[0] = static_cast<std::int32_t>(std::floor(rect.x0 / cell));
        push.first[1] = static_cast<std::int32_t>(std::floor(rect.z0 / cell));
        push.cells[0] = static_cast<std::uint32_t>(static_cast<std::int32_t>(std::floor(rect.x1 / cell)) - push.first[0] + 1);
        push.cells[1] = static_cast<std::uint32_t>(static_cast<std::int32_t>(std::floor(rect.z1 / cell)) - push.first[1] + 1);
        push.ring = ring;
        cmd.pushConstants<CullPush>(*layout, vk::ShaderStageFlagBits::eCompute, 0, push);
        cmd.dispatch((push.cells[0] + 7) / 8, (push.cells[1] + 7) / 8, 1);
    };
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
                dispatch(s.cull_layout, intersect(visibleGround(view_projection, camera_position, reach), tile_rect(*t)),
                         group.range.spacing * scale, ring);
            }
        }
    }

    // --- Plantas ---
    if (any_plants) {
        cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *s.plant_cull);
        for (const Group& group : groups) {
            const GrassSystem::Field& field = *group.field;
            if (!field.has_plants) continue;
            for (std::uint32_t grid = 0; grid < 2; ++grid) {
                if (group.range.plant_reach[grid] <= 0.0f) continue;
                const GroundRect seen = visibleGround(view_projection, camera_position, group.range.plant_reach[grid]);
                for (Terrain* t : group.tiles) {
                    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *s.plant_cull_layout, 0,
                                           {*t->sets[frame], *field.plant_sets[frame]}, nullptr);
                    dispatch(s.plant_cull_layout, intersect(seen, tile_rect(*t)), group.range.plant_cell[grid], grid);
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
                cmd.pushConstants<std::uint32_t>(*s.plant_sort_layout, vk::ShaderStageFlagBits::eCompute, 0, stage);
                cmd.dispatch(stage == 0 ? 1 : (field.plant_capacity + 63) / 64, 1, 1);
            }
        }
    }
    memoryBarrier(cmd, compute_stage, vk::AccessFlagBits2::eShaderStorageWrite,
                  vk::PipelineStageFlagBits2::eDrawIndirect | vk::PipelineStageFlagBits2::eVertexShader,
                  vk::AccessFlagBits2::eIndirectCommandRead | vk::AccessFlagBits2::eShaderStorageRead);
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
            cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *s.plant_draw);
            cmd.bindVertexBuffers(0, *s.meshes->vertices.handle(), vk::DeviceSize{0});
            cmd.bindIndexBuffer(*s.meshes->indices.handle(), 0, vk::IndexType::eUint16);
            cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *s.plant_draw_layout, 0, *frame_set, nullptr);
            bound = true;
        }
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *s.plant_draw_layout, 1, *field->plant_sets[frame], nullptr);
        for (std::uint32_t kind = 0; kind < static_cast<std::uint32_t>(asset::kPlantKindCount); ++kind) {
            if ((field->kinds & (1u << kind)) == 0u) continue;
            const vk::DeviceSize at = static_cast<vk::DeviceSize>(kind) * kDrawsPerKind * sizeof(DrawIndexed);
            if (device_->indirectCountSupported()) {  // (va con multiDrawIndirect)
                cmd.drawIndexedIndirect(*field->plant_draws.handle(), at, kDrawsPerKind, sizeof(DrawIndexed));
            } else {
                for (std::uint32_t d = 0; d < kDrawsPerKind; ++d) {
                    cmd.drawIndexedIndirect(*field->plant_draws.handle(), at + d * sizeof(DrawIndexed), 1, sizeof(DrawIndexed));
                }
            }
        }
    }
    bound = false;
    for (const auto& field : s.fields) {
        if (!seen(*field)) continue;
        if (!bound) {
            cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *s.draw);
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
