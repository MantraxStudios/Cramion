// Pruebas del terreno (consola, sin GPU): herramientas de escultura y
// pintura, guardar/leer, consultas y colision con Jolt. Devuelve 0 si todo va.

#include "CramionCore/ecs/SceneSerializer.h"
#include "CramionCore/foliage/Foliage.h"
#include "CramionCore/foliage/TreeSlots.h"
#include "CramionCore/ecs/World.h"
#include "CramionCore/jobs/JobSystem.h"
#include "CramionCore/physics/PhysicsComponents.h"
#include "CramionCore/physics/PhysicsSystem.h"
#include "CramionCore/terrain/GroundLibrary.h"
#include "CramionCore/terrain/HeightmapImport.h"
#include "CramionCore/terrain/Terrain.h"
#include "CramionCore/terrain/TerrainGrid.h"
#include "CramionCore/terrain/TerrainGenerator.h"
#include "CramionCore/terrain/TerrainTools.h"
#include "../src/scripting/ComponentFields.h"

#include <CramionFX/asset/GroundTexture.h>
#include <CramionFX/asset/HouseGenerator.h>
#include <CramionFX/asset/MedievalBuildings.h>
#include <CramionFX/asset/SettlementGenerator.h>
#include <CramionFX/asset/ImageFile.h>
#include <CramionFX/asset/PlantGenerator.h>
#include <CramionFX/asset/TreeGenerator.h>
#include <CramionFX/vk/FoliageImpostors.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <mutex>
#include <set>
#include <vector>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <limits>
#include <string>
#include <thread>

using namespace cramion;
using namespace cramion::terrain;
using core::Vec3;

namespace {

int failures = 0;
int checks = 0;

void check(bool condition, const char* what) {
    ++checks;
    std::printf("  %s %s\n", condition ? "OK   " : "FALLO", what);
    if (!condition) ++failures;
}

bool finite(const TerrainData& data) {
    for (float h : data.heights()) {
        if (!std::isfinite(h) || h < 0.0f || h > 1.0f) return false;
    }
    return true;
}

float maxSlope(const TerrainData& data, const Terrain& t) {
    const int res = static_cast<int>(data.resolution());
    const float cell = t.size / static_cast<float>(res - 1);
    float worst = 0.0f;
    for (int y = 1; y < res; ++y) {
        for (int x = 1; x < res; ++x) {
            const float h = data.heights()[static_cast<std::size_t>(y) * res + x];
            worst = std::max(worst, std::abs(h - data.heights()[static_cast<std::size_t>(y) * res + x - 1]) * t.height / cell);
        }
    }
    return worst;
}

void testTools() {
    std::printf("Herramientas\n");
    Terrain t;
    t.size = 128.0f;
    t.height = 50.0f;
    TerrainData data;
    data.create(129, 128, 0.2f);
    const Vec3 origin{-64.0f, -10.0f, -64.0f};
    (void)data.takeDirtyHeights();

    TerrainBrush brush;
    brush.radius = 12.0f;
    brush.strength = 1.0f;
    const float before = heightAt(data, t, origin, 0.0f, 0.0f);
    for (int i = 0; i < 30; ++i) applyBrush(data, t, origin, Vec3{0, 0, 0}, brush, 1.0f / 30.0f);
    const float after = heightAt(data, t, origin, 0.0f, 0.0f);
    check(after > before + 5.0f, "esculpir sube el centro");
    check(std::abs(heightAt(data, t, origin, 40.0f, 40.0f) - before) < 1e-4f, "y no toca lo de fuera del pincel");
    const DirtyRegion region = data.takeDirtyHeights();
    check(region.valid() && region.x1 - region.x0 < 40, "solo se marca la zona cambiada");

    for (int i = 0; i < 10; ++i) applyBrush(data, t, origin, Vec3{0, 0, 0}, brush, 1.0f / 30.0f, /*invert=*/true);
    check(heightAt(data, t, origin, 0.0f, 0.0f) < after, "Mayus (invertir) baja");

    const float spike = maxSlope(data, t);
    brush.tool = TerrainTool::Smooth;
    for (int i = 0; i < 60; ++i) applyBrush(data, t, origin, Vec3{0, 0, 0}, brush, 1.0f / 30.0f);
    check(maxSlope(data, t) < spike, "suavizar reduce la pendiente");

    brush.tool = TerrainTool::Flatten;
    brush.target_height = 3.0f;
    for (int i = 0; i < 120; ++i) applyBrush(data, t, origin, Vec3{20, 0, 20}, brush, 1.0f / 30.0f);
    check(std::abs(heightAt(data, t, origin, 20.0f, 20.0f) - 3.0f) < 0.1f, "aplanar a 3 m");
    Vec3 hit{};
    const bool hits = raycast(data, t, origin, Vec3{20, 100, 20}, Vec3{0, -1, 0}, 500.0f, hit);
    check(hits && std::abs(hit.y - heightAt(data, t, origin, 20.0f, 20.0f)) < 0.02f, "raycast contra el terreno");

    brush.tool = TerrainTool::Erosion;
    for (int i = 0; i < 60; ++i) applyBrush(data, t, origin, Vec3{0, 0, 0}, brush, 1.0f / 30.0f);
    brush.tool = TerrainTool::Hydraulic;
    for (int i = 0; i < 30; ++i) applyBrush(data, t, origin, Vec3{0, 0, 0}, brush, 1.0f / 30.0f);
    brush.tool = TerrainTool::Noise;
    for (int i = 0; i < 10; ++i) applyBrush(data, t, origin, Vec3{-30, 0, -30}, brush, 1.0f / 30.0f);
    brush.tool = TerrainTool::Terrace;
    for (int i = 0; i < 10; ++i) applyBrush(data, t, origin, Vec3{-30, 0, 30}, brush, 1.0f / 30.0f);
    check(finite(data), "erosion, hidraulica, ruido y terrazas sin valores rotos");

    brush.ramp_width = 6.0f;
    applyRamp(data, t, origin, Vec3{-40, 0, 40}, Vec3{-10, 15, 40}, brush);
    const float ramp_mid = heightAt(data, t, origin, -25.0f, 40.0f);
    check(std::abs(ramp_mid - 7.5f) < 0.5f, "la rampa sube recta de 0 a 15 m");

    brush.tool = TerrainTool::Paint;
    brush.layer = 2;
    brush.radius = 8.0f;
    for (int i = 0; i < 60; ++i) applyBrush(data, t, origin, Vec3{0, 0, 0}, brush, 1.0f / 30.0f);
    const std::uint32_t cx = data.splatResolution() / 2;
    int sum = 0;
    for (int l = 0; l < kMaxLayers; ++l) sum += data.weight(l, cx, cx);
    check(data.weight(2, cx, cx) > 240 && sum == 255, "pintar la capa 2 (los pesos suman 255)");
    check(data.weight(2, 2, 2) == 0, "fuera del pincel no se pinta");
    for (int i = 0; i < 90; ++i) applyBrush(data, t, origin, Vec3{0, 0, 0}, brush, 1.0f / 30.0f, true);
    check(data.weight(2, cx, cx) < 20, "Mayus borra la capa");

    check(!raycast(data, t, origin, Vec3{500, 100, 500}, Vec3{0, -1, 0}, 500.0f, hit), "fuera del terreno no toca");

    generateRelief(data, 7, 4.0f, 0.5f, 0.4f, 0.1f);
    check(finite(data) && maxSlope(data, t) > 0.05f, "generar relieve");
}

void testSaveLoad() {
    std::printf("Guardar y leer\n");
    TerrainData data;
    data.create(65, 32, 0.3f);
    data.heights()[100] = 0.9f;
    *data.weightPtr(5, 3, 4) = 200;
    const std::filesystem::path file = std::filesystem::temp_directory_path() / "cramion_test.crterrain";
    check(data.save(file) && !data.unsaved(), "guardar .crterrain");
    TerrainData loaded;
    check(loaded.load(file) && loaded.resolution() == 65 && loaded.splatResolution() == 32 &&
              loaded.heights()[100] == 0.9f && loaded.weight(5, 3, 4) == 200,
          "leerlo igual");
    std::filesystem::remove(file);

    ecs::World world;
    registerTerrainComponents();
    ecs::Entity e = world.create("Terreno");
    Terrain& t = e.add<Terrain>();
    t.data = "Terrains/Prueba.crterrain";
    t.layers[1].albedo = "Textures/tierra.png";
    t.layers.push_back(TerrainLayer{});
    ecs::World copy;
    ecs::deserializeWorld(copy, ecs::serializeWorld(world));
    const ecs::Entity c = copy.findByName("Terreno");
    check(c.valid() && c.has<Terrain>() && c.get<Terrain>().layers.size() == 5 &&
              c.get<Terrain>().layers[1].albedo == "Textures/tierra.png" && c.get<Terrain>().data == t.data,
          "el componente (capas incluidas) en la escena");
}

void testPhysics() {
    std::printf("Colision (Jolt)\n");
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "cramion_terrain_assets";
    std::filesystem::remove_all(root);
    TerrainStore store;
    store.setRoot(root);
    ecs::World world;
    ecs::Entity e = world.create("Terreno");
    e.setWorldPosition(Vec3{-32.0f, 0.0f, -32.0f});
    Terrain& t = e.add<Terrain>();
    t.data = "Terrains/Fisica.crterrain";
    t.size = 64.0f;
    t.height = 20.0f;
    t.resolution = 65;
    std::shared_ptr<TerrainData> data = store.get(t);
    // Una loma de 10 m en el centro.
    TerrainBrush brush;
    brush.radius = 10.0f;
    brush.strength = 1.0f;
    brush.tool = TerrainTool::Flatten;
    brush.target_height = 10.0f;
    for (int i = 0; i < 200; ++i) applyBrush(*data, t, e.worldPosition(), Vec3{0, 0, 0}, brush, 1.0f / 30.0f);
    data->commitCollision();

    ecs::Entity box = world.create("Caja");
    box.setWorldPosition(Vec3{0.0f, 20.0f, 0.0f});
    box.add<physics::BoxCollider>();
    box.add<physics::Rigidbody>();

    physics::PhysicsSystem physics;
    physics.setTerrainProvider([&](ecs::Entity entity) -> std::shared_ptr<const TerrainData> {
        const Terrain* comp = entity.tryGet<Terrain>();
        return comp != nullptr ? store.get(*comp) : nullptr;
    });
    physics.start(world);
    for (int i = 0; i < 180; ++i) physics.update(world, 1.0f / 60.0f);
    check(std::abs(box.worldPosition().y - 10.5f) < 0.1f, "la caja cae y se queda sobre la loma (10 m)");
    physics::RaycastHit hit;
    check(physics.raycast(Vec3{20, 50, 20}, Vec3{0, -1, 0}, 100.0f, hit) && hit.entity == e && std::abs(hit.point.y) < 0.1f,
          "raycast de la fisica contra el terreno");

    // Esculpir y confirmar el trazo: el collider se rehace.
    brush.target_height = 2.0f;
    for (int i = 0; i < 200; ++i) applyBrush(*data, t, e.worldPosition(), Vec3{0, 0, 0}, brush, 1.0f / 30.0f);
    data->commitCollision();
    physics.wakeUp(box);
    for (int i = 0; i < 180; ++i) physics.update(world, 1.0f / 60.0f);
    check(std::abs(box.worldPosition().y - 2.5f) < 0.1f, "al bajar la loma, la caja baja con ella");

    check(store.saveAll() == 1 && std::filesystem::exists(root / "Terrains" / "Fisica.crterrain"),
          "el almacen guarda los terrenos con cambios");
    std::filesystem::remove_all(root);
}

}  // namespace

// Vegetacion: siembra en paralelo, repetible, sobre el terreno y con filtros.
void testFoliage() {
    std::printf("\nVegetacion\n");
    foliage::Foliage f;
    f.area = 1000.0f;
    f.density = 100.0f;  // celda de 10 m -> 100 x 100
    f.on_terrain = false;
    f.min_height = -1000.0f;
    foliage::FoliageResult flat = foliage::generateFoliage(f, Vec3{0, 2, 0}, {});
    check(flat.instances.size() == 10000 && std::abs(flat.cell - 10.0f) < 1e-3f, "100 arboles/ha en 1 km2 = 10.000");
    bool inside = true;
    for (const auto& i : flat.instances) inside = inside && std::abs(i.x) <= 500.0f && std::abs(i.z) <= 500.0f;
    check(inside, "todos dentro del cuadrado");
    foliage::FoliageResult again = foliage::generateFoliage(f, Vec3{0, 2, 0}, {});
    bool same = again.instances.size() == flat.instances.size();
    for (std::size_t i = 0; same && i < flat.instances.size(); ++i) {
        same = flat.instances[i].x == again.instances[i].x && flat.instances[i].packed == again.instances[i].packed;
    }
    check(same, "misma semilla, mismo bosque (aunque se siembre en varios hilos)");
    f.seed = 2;
    check(foliage::generateFoliage(f, Vec3{0, 2, 0}, {}).instances[0].x != flat.instances[0].x, "otra semilla, otro bosque");
    int species[3] = {0, 0, 0};
    for (const auto& i : flat.instances) ++species[(i.packed >> 18) & 3u];
    check(std::abs(species[0] / 10000.0f - 0.5f) < 0.03f && std::abs(species[1] / 10000.0f - 0.3f) < 0.03f,
          "la mezcla de especies (50% pinos, 30% robles, 20% abedules)");

    // Sobre un terreno con relieve: la altura del terreno, sin el mar ni las laderas empinadas.
    auto data = std::make_shared<TerrainData>();
    data->create(257, 64, 0.0f);
    generateRelief(*data, 11, 3.0f, 0.5f, 0.4f, 0.0f);
    Terrain t;
    t.size = 1000.0f;
    t.height = 120.0f;
    std::vector<foliage::FoliageGround> ground{{data, t, Vec3{-500.0f, -30.0f, -500.0f}}};
    f.on_terrain = true;
    f.min_height = 0.0f;  // el mar esta a 0
    f.max_slope = 30.0f;
    foliage::FoliageResult hills = foliage::generateFoliage(f, Vec3{0, 0, 0}, ground);
    bool on_ground = !hills.instances.empty();
    bool dry = true;
    for (std::size_t i = 0; i < hills.instances.size(); i += 97) {
        const auto& in = hills.instances[i];
        const float h = heightAt(*data, t, ground[0].origin, in.x, in.z);
        on_ground = on_ground && std::abs(in.y - h) < 0.7f;
        dry = dry && h >= 0.0f;
    }
    std::printf("    en el terreno: %zu de %llu (descartados %llu por el mar o la pendiente)\n", hills.instances.size(),
                static_cast<unsigned long long>(hills.candidates), static_cast<unsigned long long>(hills.rejected));
    check(on_ground, "apoyados en el terreno");
    check(dry && hills.rejected > 0, "ninguno bajo el mar ni en laderas empinadas");
    {
        // Lo mismo leyendo un snapshot inmutable (la siembra en otro hilo)
        // en vez de los datos vivos: el mismo bosque, arbol por arbol.
        std::vector<foliage::FoliageGround> snap_ground{{nullptr, t, ground[0].origin, data->snapshot()}};
        const foliage::FoliageResult from_snapshot = foliage::generateFoliage(f, Vec3{0, 0, 0}, snap_ground);
        bool same = from_snapshot.instances.size() == hills.instances.size();
        for (std::size_t i = 0; same && i < hills.instances.size(); ++i) {
            same = std::memcmp(&from_snapshot.instances[i], &hills.instances[i], sizeof(hills.instances[i])) == 0;
        }
        check(same, "sembrar sobre un snapshot del terreno da el mismo bosque");
    }

    // Millones: 12,65 km x 12,65 km (16.000 ha) a 250/ha = 4 millones.
    foliage::Foliage big;
    big.area = 12650.0f;
    big.density = 250.0f;
    big.on_terrain = false;
    big.min_height = -1000.0f;
    const auto start = std::chrono::steady_clock::now();
    foliage::FoliageResult millions = foliage::generateFoliage(big, Vec3{}, {});
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    std::printf("    12,65 km x 12,65 km a 250/ha: %zu arboles en %.0f ms\n", millions.instances.size(), ms);
    check(millions.instances.size() >= 3990000, "4 millones de arboles");
    big.max_instances = 1000000;
    check(foliage::generateFoliage(big, Vec3{}, {}).instances.size() <= 1000000, "el tope de arboles se respeta (celdas mayores)");
}

std::uint64_t fnv(const void* data, std::size_t size, std::uint64_t h = 1469598103934665603ull) {
    const auto* p = static_cast<const std::uint8_t*>(data);
    for (std::size_t i = 0; i < size; ++i) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

// Arboles realistas (3.3): los bosques de siempre, en su sitio, con arboles distintos.
void testRealisticForest() {
    std::printf("\nArboles realistas: la siembra\n");
    foliage::Foliage f;
    check(f.look == 0 && f.variety == asset::kTreeIndividuals && f.dryness == 0.0f && f.species1_on && f.species2_on && f.species3_on,
          "de fabrica: realista, todos los individuos y las tres especies puestas");
    f.area = 1000.0f;
    f.density = 100.0f;
    f.on_terrain = false;
    f.min_height = -1000.0f;
    f.look = 1;
    const foliage::FoliageResult classic = foliage::generateFoliage(f, Vec3{0, 2, 0}, {});
    // Calculado con el motor de antes de haber arboles realistas (3.2.0).
    const std::uint64_t hash = fnv(classic.instances.data(), classic.instances.size() * sizeof(classic.instances[0]));
    std::printf("    huella del bosque clasico: %016llx\n", static_cast<unsigned long long>(hash));
    check(hash == 0xef3eccbf1c2a2876ull, "clasico: el mismo bosque que en la 3.2, bit a bit");

    f.look = 0;
    const foliage::FoliageResult real = foliage::generateFoliage(f, Vec3{0, 2, 0}, {});
    bool same = real.instances.size() == classic.instances.size();
    int seen[8] = {};
    for (std::size_t i = 0; same && i < real.instances.size(); ++i) {
        const auto &a = real.instances[i], &b = classic.instances[i];
        // Sitio, escala y especie (bits 10-19) no cambian: los choques de los troncos valen.
        same = a.x == b.x && a.y == b.y && a.z == b.z && ((a.packed ^ b.packed) & 0x000FFC00u) == 0;
        ++seen[(a.packed >> 28) & 7u];
    }
    check(same, "realista: cada arbol donde estaba, con su especie y su escala");
    bool all = seen[6] == 0 && seen[7] == 0;
    for (int i = 0; i < asset::kTreeIndividuals; ++i) all = all && seen[i] > 300;
    check(all && seen[0] > seen[4], "salen los seis individuos (y pocos medio secos)");
    f.variety = 1;
    bool alike = true;
    for (const auto& i : foliage::generateFoliage(f, Vec3{0, 2, 0}, {}).instances) alike = alike && (i.packed >> 28) == 0u;
    check(alike, "variedad 1: todos iguales");
    f.variety = asset::kTreeIndividuals;

    // Una especie apagada: sus arboles no salen y los demas, identicos.
    f.species2_on = false;
    const foliage::FoliageResult without = foliage::generateFoliage(f, Vec3{0, 2, 0}, {});
    std::vector<gfx::FoliageInstance> expected;
    for (const auto& i : real.instances) {
        if (((i.packed >> 18) & 3u) != 1u) expected.push_back(i);
    }
    check(without.instances.size() == expected.size() && expected.size() < real.instances.size() &&
              std::memcmp(without.instances.data(), expected.data(), expected.size() * sizeof(expected[0])) == 0,
          "una especie apagada no mueve a las otras");
    f.species2_on = true;

    // La sequedad solo cambia el matiz (bits 24-27).
    f.dryness = 0.6f;
    const foliage::FoliageResult dry = foliage::generateFoliage(f, Vec3{0, 2, 0}, {});
    bool only_hue = dry.instances.size() == real.instances.size();
    double before = 0.0, after = 0.0;
    for (std::size_t i = 0; only_hue && i < dry.instances.size(); ++i) {
        only_hue = ((dry.instances[i].packed ^ real.instances[i].packed) & ~0x0F000000u) == 0u && dry.instances[i].x == real.instances[i].x;
        before += (real.instances[i].packed >> 24) & 15u;
        after += (dry.instances[i].packed >> 24) & 15u;
    }
    check(only_hue && after > before * 2.0, "la sequedad amarillea las hojas y no toca nada mas");

    // Una escena de antes: lo que no trae se queda como de fabrica.
    foliage::registerFoliageComponents();
    ecs::World world;
    ecs::Entity e = world.create("Bosque");
    e.add<foliage::Foliage>();
    std::string error;
    check(ecs::componentFromJson(world, e, "Foliage",
                                 R"({"area": 448.0, "density": 4.0, "species1": "Abeto", "species2": "Roble", "species3": "Abedul", "tree_seed": 3})", &error),
          "se lee un bosque guardado antes de la 3.3");
    const foliage::Foliage& old = e.get<foliage::Foliage>();
    check(old.area == 448.0f && old.species1 == 1 && old.species2 == 2 && old.species3 == 3 && old.look == 0 && old.variety == 6 &&
              old.dryness == 0.0f && old.species2_on,
          "con sus especies de siempre y el aspecto realista");
    check(ecs::componentFromJson(world, e, "Foliage",
                                 R"({"species1": "Encina", "species2": "Cipres", "species3": "Seco", "tree_look": "Clasico", "species3_on": false})", &error) &&
              e.get<foliage::Foliage>().look == 1 && !e.get<foliage::Foliage>().species3_on &&
              e.get<foliage::Foliage>().species1 == static_cast<int>(asset::TreeKind::HolmOak),
          "y las especies nuevas y los interruptores se guardan por su nombre");
}

// Ocho especies en la escena: como van en cada instancia y en que hueco cae cada una.
void testTreeSlots() {
    std::printf("\nEspecies de arboles de toda la escena\n");
    using foliage::TreeSlots;
    using asset::TreeKind;
    using gfx::FoliageInstance;
    using gfx::FoliagePass;

    // La instancia: ocho especies de seis individuos, sin pisar lo demas.
    bool round = true;
    bool own_list = true;
    std::vector<int> lists(FoliagePass::kTrees, 0);
    for (std::uint32_t s = 0; s < FoliagePass::kSpecies; ++s) {
        for (std::uint32_t v = 0; v < FoliagePass::kVariants; ++v) {
            const FoliageInstance i = FoliageInstance::make(Vec3{1, 2, 3}, 2.1f, 1.7f, s, 0.8f, v, 8);
            const FoliageInstance plain = FoliageInstance::make(Vec3{1, 2, 3}, 2.1f, 1.7f, 0, 0.8f, v, 8);
            round = round && i.species() == s && i.individual() == v && ((i.packed ^ plain.packed) & 0x7FF3FFFFu) == 0;
            // La cuenta de foliage_common.glsl (foliageTree).
            const std::uint32_t tree = (((i.packed >> 18) & 3u) | ((i.packed >> 31) << 2)) * 6u + std::min((i.packed >> 28) & 7u, 5u);
            own_list = own_list && tree == FoliagePass::treeOf(i) && tree < FoliagePass::kTrees;
            ++lists[tree];
            FoliageInstance moved = i;
            for (std::uint32_t to = 0; to < FoliagePass::kSpecies; ++to) {
                moved.setSpecies(to);
                round = round && moved.species() == to && ((moved.packed ^ i.packed) & 0x7FF3FFFFu) == 0;
            }
        }
    }
    check(round, "ocho especies por instancia, sin tocar giro, escala, tono ni individuo");
    check(own_list && std::all_of(lists.begin(), lists.end(), [](int n) { return n == 1; }), "y cada especie e individuo, en su lista");

    const auto forest = [](std::uint64_t id, TreeKind a, TreeKind b, TreeKind c, int seed = 1) {
        foliage::Foliage f;
        f.species1 = static_cast<int>(a);
        f.species2 = static_cast<int>(b);
        f.species3 = static_cast<int>(c);
        f.tree_seed = seed;
        return TreeSlots::Forest{id, f.species(), f.plantedSpecies(), static_cast<std::uint32_t>(seed)};
    };
    using Map = TreeSlots::Map;

    // Un solo bosque: lo de siempre.
    TreeSlots slots;
    const TreeSlots::Forest slopes = forest(10, TreeKind::Oak, TreeKind::Birch, TreeKind::Fir);
    check(slots.assign(std::vector{slopes}) && slots.of(10) == Map{0, 1, 2} && slots.species().size() == 3 &&
              std::equal(slopes.species.begin(), slopes.species.end(), slots.species().begin()),
          "un solo bosque: sus tres especies, en los huecos 0, 1 y 2");
    check(!slots.assign(std::vector{slopes}), "y si no cambia nada, nada");

    // El valle: laderas y ribera, cada una con lo suyo.
    const TreeSlots::Forest bank = forest(11, TreeKind::Willow, TreeKind::Poplar, TreeKind::Birch, 5);
    check(slots.assign(std::vector{slopes, bank}) && slots.of(10) == Map{0, 1, 2} && slots.of(11) == Map{3, 4, 5} &&
              slots.species()[3].kind == TreeKind::Willow && slots.species()[4].kind == TreeKind::Poplar,
          "un segundo bosque trae las suyas y el primero no se mueve");

    // La misma especie en otro sitio de la mezcla: el mismo hueco (otra altura, no).
    const TreeSlots::Forest edge = forest(12, TreeKind::Pine, TreeKind::Fir, TreeKind::Oak);
    slots.assign(std::vector{slopes, bank, edge});
    check(slots.of(12) == Map{6, 2, 0} && slots.species().size() == 7, "dos bosques con el mismo arbol comparten hueco");
    TreeSlots::Forest tall = edge;
    tall.id = 13;
    tall.species[1].height *= 1.5f;
    slots.assign(std::vector{slopes, bank, edge, tall});
    check(slots.of(13) == Map{6, 7, 0} && slots.species().size() == 8, "y si uno lo quiere mas alto, el suyo");

    // Un bosque que se va y vuelve (otra entidad): no se rehace nada.
    const std::vector<asset::TreeSpecies> full = slots.species();
    slots.assign(std::vector{slopes, edge, tall});
    TreeSlots::Forest back = bank;
    back.id = 99;
    slots.assign(std::vector{slopes, edge, tall, back});
    check(slots.species() == full && slots.of(99) == Map{3, 4, 5}, "streaming: el que vuelve encuentra sus arboles");

    // Llenos: el hueco que lleva mas sin usarse; si todos se usan, uno de su tipo; y si no, el del que manda.
    slots.assign(std::vector{slopes, bank, edge});           // sobra el 7 (el abeto alto)
    slots.assign(std::vector{slopes, edge});                 // y luego 3, 4 y 5
    const TreeSlots::Forest dry = forest(14, TreeKind::Olive, TreeKind::Pine, TreeKind::Fir);
    slots.assign(std::vector{slopes, edge, dry});
    check(slots.of(14) == Map{7, 6, 2} && slots.species()[7].kind == TreeKind::Olive, "sin sitio: el hueco que lleva mas sin usarse");
    slots.assign(std::vector{slopes, edge, dry, back});
    TreeSlots::Forest more = forest(15, TreeKind::Willow, TreeKind::Cypress, TreeKind::Oak, 7);
    slots.assign(std::vector{slopes, edge, dry, back, more});
    check(slots.species().size() == 8 && slots.of(15) == Map{3, 1, 0} && slots.of(99) == Map{3, 4, 5},
          "todos en uso: otro de su tipo, y si no lo hay, el del bosque que manda");
    slots.assign(std::vector{slopes, more});
    check(slots.of(15) != Map{3, 1, 0} && slots.species()[slots.of(15)[1]].kind == TreeKind::Cypress &&
              slots.species()[slots.of(15)[0]] == more.species[0],
          "y en cuanto hay sitio, los suyos");

    // El Inspector: cambiar una especie rehace su hueco; si lo comparte, el otro se queda como estaba.
    slots.clear();
    TreeSlots::Forest a = forest(20, TreeKind::Oak, TreeKind::Birch, TreeKind::Fir);
    TreeSlots::Forest b = forest(21, TreeKind::Oak, TreeKind::Pine, TreeKind::Willow);
    slots.assign(std::vector{a, b});
    b.species[1].leaf_density = 0.5f;
    check(slots.assign(std::vector{a, b}) && slots.species().size() == 5 && slots.species()[slots.of(21)[1]] == b.species[1],
          "cambiar una especie rehace su hueco");
    b.species[0].height *= 2.0f;
    slots.assign(std::vector{a, b});
    check(slots.species().size() == 6 && slots.of(20) == Map{0, 1, 2} && slots.species()[0] == a.species[0] &&
              slots.species()[slots.of(21)[0]] == b.species[0],
          "y si lo comparte, el otro bosque se queda con el suyo");

    // Dos especies iguales en un bosque son arboles distintos; las apagadas no ocupan.
    slots.clear();
    const TreeSlots::Forest pines = forest(30, TreeKind::Pine, TreeKind::Pine, TreeKind::Pine);
    slots.assign(std::vector{pines});
    check(slots.of(30) == Map{0, 1, 2} && slots.species()[0].seed != slots.species()[1].seed, "tres pinos: tres juegos de pinos");
    TreeSlots::Forest willows = forest(31, TreeKind::Willow, TreeKind::Olive, TreeKind::Palm);
    willows.planted = {true, false, false};
    slots.assign(std::vector{pines, willows});
    check(slots.species().size() == 4 && slots.of(31) == Map{3, 3, 3}, "las especies apagadas o sin peso no ocupan hueco");

    // Otra escena: de cero, con las del que manda delante; la misma (Play y Stop), como estaba.
    slots.restart();
    std::vector<asset::TreeSpecies> before = slots.species();
    slots.assign(std::vector{willows, pines});
    check(slots.species() == before && slots.of(31)[0] == 3, "la misma escena otra vez: no se rehace ni un arbol");
    slots.restart();
    slots.assign(std::vector{b});
    check(slots.of(21) == Map{0, 1, 2} && slots.species().size() == 3, "otra escena: de cero");
    // El aspecto es de toda la vegetacion.
    TreeSlots::Forest classic = b;
    for (asset::TreeSpecies& s : classic.species) s.look = asset::TreeLook::Classic;
    slots.assign(std::vector{classic});
    check(slots.species().size() == 3 && slots.species()[0].look == asset::TreeLook::Classic, "al cambiar de aspecto, tambien");

    // Lo sembrado, a sus huecos.
    foliage::Foliage f;
    f.area = 400.0f;
    f.on_terrain = false;
    f.min_height = -1000.0f;
    const std::vector<FoliageInstance> seeded = foliage::generateFoliage(f, Vec3{}, {}).instances;
    std::vector<FoliageInstance> placed = seeded;
    foliage::remapSpecies(placed, Map{0, 1, 2});
    check(!seeded.empty() && std::memcmp(placed.data(), seeded.data(), seeded.size() * sizeof(seeded[0])) == 0,
          "con los huecos 0, 1 y 2, las instancias de siempre, bit a bit");
    foliage::remapSpecies(placed, Map{6, 2, 7});
    bool right = true;
    for (std::size_t i = 0; i < seeded.size(); ++i) {
        const std::uint32_t to[3] = {6, 2, 7};
        right = right && placed[i].species() == to[seeded[i].species()] && ((placed[i].packed ^ seeded[i].packed) & 0x7FF3FFFFu) == 0;
    }
    check(right, "y con otros, cada arbol con su especie");
}

// Los impostores de los arboles lejanos: las cuentas de foliage_impostor.vert y
// foliage_impostor.frag, con la camara en cualquier sitio, contra los puntos del arbol.
void testTreeImpostors() {
    std::printf("\nImpostores de los arboles lejanos\n");
    using Impostors = gfx::FoliageImpostors;
    constexpr float kYawStep = 6.2831853f / static_cast<float>(Impostors::kYaws);
    const auto dot = [](const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; };
    const auto cross = [](const Vec3& a, const Vec3& b) {
        return Vec3{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
    };
    const auto near_to = [&](const Vec3& a, const Vec3& b, float by) { return core::length(a - b) <= by; };

    bool axes = true, wrapped = true, tight = true;
    bool covered = true, in_front = true, close_view = true, same_point = true, inside = true;
    float worst_angle = 0.0f;
    std::uint32_t dice = 7;
    const auto random = [&dice](float low, float high) {
        dice = dice * 1664525u + 1013904223u;
        return low + (high - low) * static_cast<float>(dice >> 8) / 16777215.0f;
    };
    for (const asset::TreeKind kind : {asset::TreeKind::Fir, asset::TreeKind::Willow, asset::TreeKind::Oak}) {
        const asset::TreeSpecies species = asset::treePreset(kind, asset::TreeLook::Realistic);
        const asset::TreeMeshData mesh = asset::buildRealisticTree(species, 1, 2);
        const Impostors::Box box = Impostors::boxOf(mesh);
        std::vector<Vec3> points;  // desde el centro
        for (std::size_t v = 0; v < mesh.vertices.size(); v += 37) {
            const asset::TreeVertex& p = mesh.vertices[v];
            points.push_back(Vec3{p.px, p.py, p.pz} - box.center);
        }
        // Las 36 vistas del atlas: ejes a derechas y el arbol entero dentro, sin que sobre mucho.
        for (std::uint32_t row = 0; row < Impostors::kRows; ++row) {
            for (std::uint32_t yaw = 0; yaw < Impostors::kYaws; ++yaw) {
                const Impostors::View v =
                    Impostors::viewOf(box, kYawStep * static_cast<float>(yaw), Impostors::kRowStep * static_cast<float>(row));
                axes = axes && near_to(cross(v.right, v.up), v.toward, 1e-4f) && std::abs(dot(v.right, v.up)) < 1e-4f &&
                       std::abs(core::length(v.up) - 1.0f) < 1e-4f && std::abs(core::length(v.right) - 1.0f) < 1e-4f;
                float wide = 0.0f, high = 0.0f, deep = 0.0f;
                for (const asset::TreeVertex& vertex : mesh.vertices) {
                    const Vec3 p = Vec3{vertex.px, vertex.py, vertex.pz} - box.center;
                    wide = std::max(wide, std::abs(dot(p, v.right)));
                    high = std::max(high, std::abs(dot(p, v.up)));
                    deep = std::max(deep, std::abs(dot(p, v.toward)));
                }
                wrapped = wrapped && wide <= v.half_width + 1e-3f && high <= v.half_height + 1e-3f && deep <= v.reach + 1e-3f;
                tight = tight && wide > 0.6f * v.half_width && high > 0.6f * v.half_height;
            }
        }
        // La camara a la distancia de los impostores, a cualquier altura, y un punto de la copa.
        for (int i = 0; i < 6000; ++i) {
            const float yaw = random(0.0f, 6.2831853f);  // el giro del arbol
            const float far_away = random(60.0f, 900.0f);
            const float around = random(-3.1415926f, 3.1415926f);
            const float above = random(-0.35f, 1.5f);
            const Vec3 eye = Vec3{std::cos(around) * std::cos(above), std::sin(above), std::sin(around) * std::cos(above)} * far_away;
            const Vec3& still = points[static_cast<std::size_t>(random(0.0f, static_cast<float>(points.size()) - 0.01f))];
            const float c = std::cos(yaw), s = std::sin(yaw);
            const Vec3 point{c * still.x + s * still.z, still.y, -s * still.x + c * still.z};
            // foliage_impostor.vert: el rectangulo, de cara a la camara.
            const Vec3 toward = core::normalize(eye);
            const float azimuth = std::atan2(toward.z, toward.x);
            const float elevation = std::asin(std::clamp(toward.y, -1.0f, 1.0f));
            const Impostors::View quad = Impostors::viewOf(box, azimuth, elevation);
            const Vec3 to_point = point - eye;
            const float reach = (quad.reach - dot(eye, quad.toward)) / dot(to_point, quad.toward);  // donde lo cruza
            const Vec3 from = eye + to_point * reach;
            covered = covered && std::abs(dot(from, quad.right)) <= quad.half_width * 1.02f + 1e-2f &&
                      std::abs(dot(from, quad.up)) <= quad.half_height * 1.02f + 1e-2f;
            in_front = in_front && reach <= 1.0f + 1e-4f;
            // foliage_impostor.frag: la vista mas cercana, y el rayo hasta la hoja guardada.
            const float turn = (azimuth + yaw) / 6.2831853f;
            const float column = std::floor((turn - std::floor(turn)) * static_cast<float>(Impostors::kYaws) + 0.5f);
            const float row = std::min(std::floor(std::clamp(elevation / Impostors::kRowStep, 0.0f, 2.0f) + 0.5f), 2.0f);
            const Impostors::View view = Impostors::viewOf(box, column * kYawStep - yaw, row * Impostors::kRowStep);
            const float angle = std::acos(std::clamp(dot(toward, view.toward), -1.0f, 1.0f));
            worst_angle = std::max(worst_angle, angle);
            const float along = dot(to_point, view.toward);
            const Vec3 per_metre = to_point * (1.0f / along);
            const Vec3 middle = from - per_metre * dot(from, view.toward);
            const float depth = dot(point, view.toward);
            same_point = same_point && near_to(middle + per_metre * depth, point, 0.02f);
            inside = inside && std::abs(dot(point, view.right)) <= view.half_width + 1e-2f &&
                     std::abs(dot(point, view.up)) <= view.half_height + 1e-2f && std::abs(depth) <= view.reach + 1e-2f;
        }
    }
    close_view = worst_angle < 0.441f;  // medio paso de rumbo (15 grados) y, desde arriba del todo, 20 de altura
    std::printf("  la vista del atlas mas apartada de la camara, a %.1f grados\n", static_cast<double>(worst_angle) * 57.29578);
    check(axes, "las 36 vistas: ejes ortogonales y a derechas");
    check(wrapped && tight, "el arbol entero cabe en cada una y la llena");
    check(covered && in_front, "el rectangulo tapa el arbol desde cualquier camara, y va por delante");
    check(close_view && inside, "la vista elegida es la mas cercana, y cada punto cae dentro de su recuadro");
    check(same_point, "el rayo del pixel y la profundidad guardada devuelven el punto de verdad");
    check(Impostors::boxOf(asset::TreeMeshData{}).radius == 0.0f, "sin malla, sin caja");
}

void testRealisticTrees() {
    std::printf("\nArboles realistas: las mallas\n");
    std::uint64_t triangles = 0;
    std::uint64_t bytes = 0;
    const auto start = std::chrono::steady_clock::now();
    for (int k = 0; k < asset::kTreeKindCount; ++k) {
        const auto kind = static_cast<asset::TreeKind>(k);
        const asset::TreeSpecies species = asset::treePreset(kind, asset::TreeLook::Realistic);
        bool sane = true, levels = true, leafy = true, shares = true, planted = true, distinct = true;
        std::uint64_t first_hash = 0;
        for (int i = 0; i < asset::kTreeIndividuals; ++i) {
            asset::TreeFamily family = asset::buildRealisticFamily(species, i);
            shares = shares && family.levels[1].vertices.empty() && !family.levels[1].indices.empty();
            std::size_t previous = std::numeric_limits<std::size_t>::max();
            for (int l = 0; l < asset::kTreeRealLevels; ++l) {
                const asset::TreeMeshData& m = family.levels[static_cast<std::size_t>(l)];
                const std::vector<asset::TreeVertex>& v = m.vertices.empty() ? family.levels[0].vertices : m.vertices;
                sane = sane && !m.indices.empty() && m.indices.size() % 3 == 0 && m.height > 3.0f && m.radius > 1.0f;
                for (const std::uint32_t index : m.indices) sane = sane && index < v.size();
                bool leaves = false;
                for (const asset::TreeVertex& p : v) {
                    const float n = p.nx * p.nx + p.ny * p.ny + p.nz * p.nz;
                    sane = sane && std::isfinite(p.px + p.py + p.pz + p.u + p.v) && n > 0.9f && n < 1.1f;
                    leaves = leaves || p.flutter > 0.0f;
                }
                leafy = leafy && leaves == (kind != asset::TreeKind::Dead);
                levels = levels && m.indices.size() <= previous;
                previous = m.indices.size();
                triangles += l == 0 ? m.indices.size() / 3 : 0;
                bytes += m.vertices.size() * sizeof(asset::TreeVertex) + m.indices.size() * sizeof(std::uint32_t);
            }
            levels = levels && family.levels[0].indices.size() / 3 < 65000;
            // El pie, en su sitio y metido en el suelo: donde lo esperan los choques.
            float low = 0.0f, x = 0.0f, z = 0.0f;
            int foot = 0;
            for (const asset::TreeVertex& p : family.levels[2].vertices) {
                low = std::min(low, p.py);
                // (Solo el tronco: al abeto le cuelgan ramas secas hasta el suelo.)
                if (p.flutter == 0.0f && p.py > -0.2f && p.py < 0.6f && std::hypot(p.px, p.pz) < 1.2f) {
                    x += p.px;
                    z += p.pz;
                    ++foot;
                }
            }
            planted = planted && low < -0.15f && foot > 0 && std::hypot(x, z) / static_cast<float>(foot) < 0.25f;
            const std::uint64_t h = fnv(family.levels[0].vertices.data(), family.levels[0].vertices.size() * sizeof(asset::TreeVertex));
            if (i == 0) {
                first_hash = h;
                const asset::TreeMeshData again = asset::buildRealisticTree(species, 0, 0);
                sane = sane && fnv(again.vertices.data(), again.vertices.size() * sizeof(asset::TreeVertex)) == h;
            } else {
                distinct = distinct && h != first_hash;
            }
        }
        const std::string name = asset::treeKindName(kind);
        check(sane, (name + ": mallas sanas y siempre las mismas").c_str());
        check(levels, (name + ": cada nivel, menos triangulos").c_str());
        check(leafy && shares, (name + ": hojas (menos el seco) y el nivel 1 con los vertices del 0").c_str());
        check(planted, (name + ": el pie en su sitio y hundido").c_str());
        check(distinct, (name + ": seis individuos distintos").c_str());
    }
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    std::printf("    72 arboles: %.0f ms, %.1f MB, %.0f triangulos de media en el nivel de cerca\n", ms, bytes / 1048576.0, triangles / 72.0);
}

void testGenerator() {
    std::printf("Generador de terreno\n");
    GenSettings s;
    s.seed = std::getenv("CRAMION_GEN_SEED") ? static_cast<std::uint32_t>(std::atoi(std::getenv("CRAMION_GEN_SEED"))) : 42;
    s.resolution = std::getenv("CRAMION_GEN_RES") ? std::atoi(std::getenv("CRAMION_GEN_RES")) : 513;
    s.splat_resolution = s.resolution - 1;
    s.size = 2048.0f;
    s.rivers = 3;
    GenResult a;
    const auto start = std::chrono::steady_clock::now();
    const bool done = generateTerrain(s, a);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    std::printf("    isla 513: %.0f ms, %zu rios, %zu lagos, erosion %.0f m3\n", ms, a.rivers.size(), a.lakes.size(),
                a.erosion_volume);
    check(done, "genera la isla");
    if (const char* probe = std::getenv("CRAMION_GEN_PROBE")) {
        // Depuracion: pesos en un punto del mundo "x,z" (terreno centrado).
        float px = 0.0f, pz = 0.0f;
        std::sscanf(probe, "%f,%f", &px, &pz);
        const std::uint32_t sr = a.data.splatResolution();
        const auto sx = static_cast<std::uint32_t>((px / s.size + 0.5f) * sr);
        const auto sy = static_cast<std::uint32_t>((pz / s.size + 0.5f) * sr);
        std::printf("    sonda (%.0f, %.0f) h=%.3f:", px, pz, a.data.sample(px / s.size + 0.5f, pz / s.size + 0.5f));
        for (int l = 0; l < 8; ++l) std::printf(" %d", a.data.weight(l, sx, sy));
        std::printf("\n");
    }
    check(finite(a.data), "alturas finitas en 0..1");
    // Hay mar alrededor y tierra en el centro.
    const float corner = a.data.sample(0.02f, 0.02f);
    const float center = a.data.sample(0.5f, 0.5f);
    check(corner < s.sea_level && center > s.sea_level, "mar en el borde y tierra en el centro");
    check(a.erosion_volume > 0.0f, "la erosion mueve tierra");
    check(!a.rivers.empty(), "al menos un rio");
    bool downhill = true;
    bool reaches_sea = true;
    for (const GenRiver& r : a.rivers) {
        for (std::size_t i = 1; i < r.points.size(); ++i) downhill = downhill && r.points[i].y <= r.points[i - 1].y + 1e-3f;
        reaches_sea = reaches_sea && r.points.back().y < 1.5f;
    }
    check(downhill, "el agua de los rios siempre baja");
    check(reaches_sea, "los rios llegan al mar (y ~ 0)");
    // Las capas suman 255 en cada texel.
    bool sums = true;
    for (std::uint32_t y = 0; y < a.data.splatResolution() && sums; y += 17) {
        for (std::uint32_t x = 0; x < a.data.splatResolution(); x += 13) {
            int total = 0;
            for (int l = 0; l < 8; ++l) total += a.data.weight(l, x, y);
            if (total != 255) sums = false;
        }
    }
    check(sums, "los pesos de las 8 capas suman 255");
    {
        // Cobertura de cada capa (en tierra): la hierba debe dominar.
        double cover[8] = {};
        double land = 0.0;
        const std::uint32_t sr = a.data.splatResolution();
        for (std::uint32_t y = 0; y < sr; y += 2) {
            for (std::uint32_t x = 0; x < sr; x += 2) {
                const float h = a.data.sample((x + 0.5f) / sr, (y + 0.5f) / sr);
                if (h <= s.sea_level) continue;
                land += 1.0;
                for (int l = 0; l < 8; ++l) cover[l] += a.data.weight(l, x, y) / 255.0;
            }
        }
        const char* names[8] = {"hierba", "seca", "tierra", "roca", "arena", "grava", "nieve", "barro"};
        std::printf("    capas en tierra:");
        for (int l = 0; l < 8; ++l) std::printf(" %s %.0f%%", names[l], 100.0 * cover[l] / std::max(land, 1.0));
        std::printf("\n");
        check(cover[0] + cover[1] > cover[5] + cover[3], "la hierba cubre mas que la grava y la roca");
    }
    // Misma semilla, mismo terreno.
    GenResult b;
    generateTerrain(s, b);
    check(a.data.heights() == b.data.heights(), "misma semilla = mismo terreno");
    // Las otras formas tambien salen.
    for (int shape = 1; shape < kGenShapeCount; ++shape) {
        GenSettings o = s;
        o.shape = static_cast<GenShape>(shape);
        o.resolution = 257;
        o.splat_resolution = 256;
        GenResult r;
        const bool ok = generateTerrain(o, r) && finite(r.data);
        char label[96];
        std::snprintf(label, sizeof(label), "forma %s", genShapeName(o.shape));
        check(ok, label);
    }
    // Cancelar.
    GenResult c;
    check(!generateTerrain(s, c, [](float t, const char*) { return t < 0.3f; }), "se puede cancelar");
    // Texturas de las capas.
    const std::filesystem::path folder = std::filesystem::temp_directory_path() / "cramion_gen_textures";
    check(writeGeneratorTextures(folder.string(), 128) &&
              std::filesystem::exists(folder / "Roca_Color.png") && std::filesystem::exists(folder / "Hierba_Normal.png"),
          "texturas de las 8 capas");
}

// Lluvia sobre un relieve de fuera (terrain::erodeHeights): una sierra lisa.
void testErodeHeights() {
    std::printf("Erosion de un relieve propio\n");
    constexpr int kN = 257;
    ErosionSettings rain;
    rain.size = 1024.0f;
    rain.height = 220.0f;
    rain.water = 1.0f;
    rain.talus = 40.0f;
    rain.seed = 5;
    const auto ridge = [] {
        std::vector<float> h(static_cast<std::size_t>(kN) * kN);
        for (int y = 0; y < kN; ++y) {
            for (int x = 0; x < kN; ++x) {
                const float across = std::abs(static_cast<float>(x) - 128.0f) / 128.0f;
                const float wave = 0.01f * std::sin(static_cast<float>(x) * 0.9f) * std::sin(static_cast<float>(y) * 0.7f);
                h[static_cast<std::size_t>(y) * kN + static_cast<std::size_t>(x)] = std::clamp(0.12f + 0.75f * (1.0f - across) + wave, 0.0f, 1.0f);
            }
        }
        return h;
    };
    const std::vector<float> before = ridge();
    std::vector<float> after = before;
    std::vector<float> deposits;
    const float moved = erodeHeights(after, kN, rain, &deposits);
    double sum_before = 0.0;
    double sum_after = 0.0;
    bool inside = after.size() == before.size() && deposits.size() == before.size();
    float left = 0.0f;
    for (std::size_t i = 0; inside && i < after.size(); ++i) {
        inside = std::isfinite(after[i]) && after[i] > -0.02f && after[i] < 1.02f && deposits[i] >= 0.0f;
        sum_before += static_cast<double>(before[i]);
        sum_after += static_cast<double>(after[i]);
        left = std::max(left, deposits[i]);
    }
    std::printf("    movidos %.0f m3; tierra %.4f -> %.4f\n", static_cast<double>(moved), sum_before / (kN * kN), sum_after / (kN * kN));
    check(inside, "alturas en su sitio, sin huecos");
    check(moved > 0.0f && left > 0.0f, "el agua arranca tierra y la deja en otro sitio");
    // (Lo que falta es lo que las gotas se llevan al salir del mapa.)
    check(sum_after < sum_before * 1.002 && sum_after > sum_before * 0.9, "no aparece tierra, y el agua se lleva menos de una decima parte");
    // Los barrancos: a media ladera, la altura ya no es la misma a lo largo de la sierra.
    const auto uneven = [](const std::vector<float>& h) {
        float low = 1.0f;
        float high = 0.0f;
        for (int y = 20; y < kN - 20; ++y) {
            const float v = h[static_cast<std::size_t>(y) * kN + 70];
            low = std::min(low, v);
            high = std::max(high, v);
        }
        return high - low;
    };
    check(uneven(after) > uneven(before) * 1.3f, "y salen barrancos en la ladera");
    std::vector<float> again = ridge();
    erodeHeights(again, kN, rain);
    check(again == after, "misma semilla = mismo relieve");
    std::vector<float> dry = before;
    ErosionSettings none = rain;
    none.water = 0.0f;
    none.thermal = 0.0f;
    check(erodeHeights(dry, kN, none) == 0.0f && dry == before, "sin lluvia ni desmoronamiento, igual que estaba");
    std::vector<float> wrong(10, 0.5f);
    check(erodeHeights(wrong, kN, rain) == 0.0f && wrong.size() == 10, "con un tamano que no cuadra no toca nada");
}

// CRAMION_DUMP_TEXTURES=carpeta: guarda las texturas procedurales de arboles
// y casas como PNG (para revisarlas a ojo).
// Aplanar bajo una huella girada, altura de apoyo, parches y caminos.
void testFootprints() {
    std::printf("-- Huellas y caminos --\n");
    Terrain t;
    t.size = 128.0f;
    t.height = 40.0f;
    TerrainData data;
    data.create(129, 64, 0.0f);
    const Vec3 origin{0.0f, 0.0f, 0.0f};
    // Ladera: sube 1 m cada 4 m en X, con ondas.
    const auto res = static_cast<int>(data.resolution());
    for (int y = 0; y < res; ++y) {
        for (int x = 0; x < res; ++x) {
            const float wx = static_cast<float>(x);
            const float wz = static_cast<float>(y);
            data.heights()[static_cast<std::size_t>(y) * res + x] = (5.0f + wx * 0.25f + std::sin(wz * 0.3f) * 1.5f) / t.height;
        }
    }
    Footprint fp;
    fp.center = Vec3{60.0f, 0.0f, 50.0f};
    fp.half = core::Vec2{5.0f, 3.5f};
    fp.yaw_degrees = 30.0f;
    float lo = 0.0f;
    float hi = 0.0f;
    const float h = footprintHeight(data, t, origin, fp, &lo, &hi);
    check(h >= lo && h <= hi && hi - lo > 1.0f, "altura de apoyo: la mediana entre la mas baja y la mas alta");
    const TerrainData before = data;
    const HeightPatch patch = captureFootprint(data, t, origin, fp, 4.0f);
    check(patch.valid() && !patch.heights.empty(), "se guarda el trozo que se va a tocar");
    check(flattenFootprint(data, t, origin, fp, h, 4.0f), "aplanar bajo la huella");
    // Dentro (incluidas las esquinas giradas), plano a la altura pedida.
    bool flat = true;
    const float a = fp.yaw_degrees * core::kPi / 180.0f;
    for (int i = -10; i <= 10; ++i) {
        for (int j = -10; j <= 10; ++j) {
            const float lx = fp.half.x * static_cast<float>(i) / 10.0f;
            const float lz = fp.half.y * static_cast<float>(j) / 10.0f;
            const float x = fp.center.x + std::cos(a) * lx + std::sin(a) * lz;
            const float z = fp.center.z - std::sin(a) * lx + std::cos(a) * lz;
            flat = flat && std::abs(heightAt(data, t, origin, x, z) - h) < 1e-3f;
        }
    }
    check(flat, "toda la huella (girada 30 grados) queda plana, sin asomar entre vertices");
    const float far_before = heightAt(before, t, origin, fp.center.x + 20.0f, fp.center.z);
    check(std::abs(heightAt(data, t, origin, fp.center.x + 20.0f, fp.center.z) - far_before) < 1e-5f, "lejos no cambia nada");
    // El talud: entre medias, ni lo de antes ni lo plano del todo.
    const float edge_x = fp.center.x + 5.0f * std::cos(a) + 2.0f + 2.0f;
    const float mid = heightAt(data, t, origin, edge_x, fp.center.z - 5.0f * std::sin(a));
    const float orig = heightAt(before, t, origin, edge_x, fp.center.z - 5.0f * std::sin(a));
    check(std::abs(mid - orig) > 1e-3f || std::abs(mid - h) > 1e-3f, "talud suave alrededor");
    restorePatch(data, patch);
    check(data.heights() == before.heights(), "restaurar el trozo deja el terreno como estaba");
    // Pintar tierra bajo la huella.
    check(paintFootprint(data, t, origin, fp, 2, 1.0f, 1.0f), "pintar una capa bajo la huella");
    const std::uint32_t sx = static_cast<std::uint32_t>(fp.center.x / t.size * 64.0f);
    const std::uint32_t sz = static_cast<std::uint32_t>(fp.center.z / t.size * 64.0f);
    check(data.weight(2, sx, sz) > 240, "debajo queda la capa pintada (la hierba no crece)");
    // Camino: sigue la altura de sus puntos.
    const std::vector<Vec3> road = {Vec3{10.0f, 12.0f, 100.0f}, Vec3{60.0f, 14.0f, 100.0f}, Vec3{110.0f, 16.0f, 110.0f}};
    check(flattenPath(data, t, origin, road, 5.0f, 3.0f), "allanar un camino");
    check(std::abs(heightAt(data, t, origin, 35.0f, 100.0f) - 13.0f) < 0.05f, "el camino va a la altura de sus puntos (13 m a medio tramo)");
    check(std::abs(heightAt(data, t, origin, 35.0f, 101.5f) - 13.0f) < 0.05f, "y es plano a lo ancho");
    check(paintPath(data, t, origin, road, 5.0f, 5, 1.0f, 1.0f), "pintar el camino");
    check(finite(data), "alturas validas");
}

// Casas medievales con interior, edificios del pueblo, muralla y vallas.
void testBuildings() {
    std::printf("-- Casas y edificios medievales --\n");
    using namespace cramion::asset;
    bool all_ok = true;
    for (int st = 0; st < kHouseStyleCount; ++st) {
        HouseSettings s = housePreset(static_cast<HouseStyle>(st), 7);
        s.interior = false;
        const HouseModel bare = buildHouse(s);
        s.interior = true;
        const HouseModel full = buildHouse(s);
        const bool ok = bare.triangles > 500 && full.triangles > bare.triangles && !full.door.vertices.empty() &&
                        full.bounds_max.y > 3.0f && (!s.chimney || !full.lights.empty());
        if (!ok) std::printf("    estilo %s: %zu / %zu triangulos\n", houseStyleName(s.style), bare.triangles, full.triangles);
        all_ok = all_ok && ok;
    }
    check(all_ok, "los 6 estilos: con interior tienen mas geometria, puerta y fuego en el hogar");
    // Tamanos extremos de la ventana (4 x 3.5 m con 3 plantas, 16 x 12 m) y todos los usos.
    bool extremes = true;
    for (int st = 0; st < kHouseStyleCount; ++st) {
        for (const auto& [w, d] : {std::pair<float, float>{4.0f, 3.5f}, std::pair<float, float>{16.0f, 12.0f}}) {
            for (int u = 0; u < kHouseUseCount; ++u) {
                HouseSettings s = housePreset(static_cast<HouseStyle>(st), 5);
                s.width = w;
                s.depth = d;
                s.floors = 3;
                s.use = static_cast<HouseUse>(u);
                const HouseModel m = buildHouse(s);
                bool finite_bounds = std::isfinite(m.bounds_min.x) && std::isfinite(m.bounds_max.y) && m.bounds_max.x > m.bounds_min.x;
                for (const asset::SkinnedVertex& v : m.house.vertices) {
                    finite_bounds = finite_bounds && std::isfinite(v.position.x) && std::isfinite(v.position.y) && std::isfinite(v.position.z);
                }
                if (!finite_bounds || m.triangles < 500) {
                    std::printf("    %s %.0fx%.0f uso %d: %zu triangulos\n", houseStyleName(s.style), w, d, u, m.triangles);
                    extremes = false;
                }
            }
        }
    }
    check(extremes, "casas de 4 x 3.5 m y de 16 x 12 m con 3 plantas en todos los estilos y usos");
    HouseSettings t = housePreset(HouseStyle::HalfTimbered, 3);
    t.floors = 3;
    const HouseModel tall = buildHouse(t);
    check(tall.bounds_max.z > t.depth * 0.5f + t.jetty, "entramado: la planta alta vuela sobre la calle");
    bool uses = true;
    for (int u = 0; u < kHouseUseCount; ++u) {
        t.use = static_cast<HouseUse>(u);
        t.floors = 2;
        uses = uses && buildHouse(t).triangles > 2000;
    }
    check(uses, "vivienda, taberna, herreria y tienda");
    bool textures = true;
    for (int m = kHousePlaster; m <= kHouseBeams; ++m) {
        HouseTextureSet set;
        textures = textures && generateHouseTexture(m, 64, 7, set) && set.color.width == 64;
    }
    check(textures, "texturas nuevas: enlucido, paja, teja, tela y vigas");
    bool buildings = true;
    for (int b = 0; b < kMedievalBuildingCount; ++b) {
        MedievalSettings ms;
        ms.type = static_cast<MedievalBuilding>(b);
        const HouseModel m = buildMedieval(ms);
        const bool ok = m.triangles > 50 && m.bounds_max.x > m.bounds_min.x;
        if (!ok) std::printf("    %s: %zu triangulos\n", medievalBuildingName(ms.type), m.triangles);
        buildings = buildings && ok;
    }
    check(buildings, "iglesia, granero, pozo, puesto, torre, puerta, molino y objetos");
    MedievalSettings mill;
    mill.type = MedievalBuilding::Windmill;
    const HouseModel mm = buildMedieval(mill);
    check(mm.parts.size() == 1 && mm.parts[0].name == "Aspas" && !mm.parts[0].model.vertices.empty(), "el molino lleva las aspas aparte");
    MedievalSettings church;
    church.type = MedievalBuilding::Church;
    check(!buildMedieval(church).door.vertices.empty() && !buildMedieval(church).lights.empty(), "la iglesia tiene puerta y luz en el altar");
    CityWallSettings ws;
    for (int i = 0; i < 12; ++i) {
        const float ang = 2.0f * core::kPi * static_cast<float>(i) / 12.0f;
        ws.points.push_back(Vec3{std::cos(ang) * 60.0f, std::sin(ang * 2.0f) * 2.0f, std::sin(ang) * 60.0f});
        ws.towers.push_back(i % 3 != 1);
        ws.gaps.push_back(i == 4);
    }
    const HouseModel wall = buildCityWall(ws);
    check(wall.triangles > 1000 && wall.bounds_max.x > 58.0f && wall.bounds_min.x < -58.0f, "muralla con torres y un hueco de puerta");
    const HouseModel fences = buildFences({{Vec3{0, 0, 0}, Vec3{8, 0.5f, 0}}, {Vec3{8, 0.5f, 0}, Vec3{8, 1.0f, 6}}});
    check(fences.triangles > 50, "vallas");
}

// Trazado de aldea, pueblo y ciudad sobre un terreno con un lago.
void testSettlements() {
    std::printf("-- Pueblos medievales --\n");
    using namespace cramion::asset;
    SettlementTerrain T;
    T.height = [](float x, float z) { return 20.0f + std::sin(x * 0.01f) * 6.0f + std::cos(z * 0.013f) * 5.0f; };
    T.dry = [](float x, float z, float margin) {
        const float dx = x - 420.0f;
        const float dz = z - 300.0f;
        return std::sqrt(dx * dx + dz * dz) > 40.0f + margin;  // un lago
    };
    T.min_x = -600.0f;
    T.min_z = -600.0f;
    T.max_x = 600.0f;
    T.max_z = 600.0f;
    // Huellas de verdad (los modelos).
    std::vector<HouseModel> houses;
    for (int st : {4, 4, 2, 5, 5, 0}) houses.push_back(buildHouse(housePreset(static_cast<HouseStyle>(st), 3U + static_cast<std::uint32_t>(houses.size()))));
    std::vector<HouseModel> specials;
    for (int b = 0; b < kMedievalBuildingCount; ++b) {
        MedievalSettings ms;
        ms.type = static_cast<MedievalBuilding>(b);
        specials.push_back(buildMedieval(ms));
    }
    HouseSettings tv = housePreset(HouseStyle::HalfTimbered, 9);
    tv.use = HouseUse::Tavern;
    tv.width = 11.5f;
    const HouseModel tavern = buildHouse(tv);
    HouseSettings sm = housePreset(HouseStyle::StoneCottage, 9);
    sm.use = HouseUse::Smithy;
    const HouseModel smithy = buildHouse(sm);
    const auto fp = [&](const HouseModel& m, core::Vec2& half, core::Vec2& offset) {
        half = core::Vec2{(m.bounds_max.x - m.bounds_min.x) * 0.5f, (m.bounds_max.z - m.bounds_min.z) * 0.5f};
        offset = core::Vec2{(m.bounds_min.x + m.bounds_max.x) * 0.5f, (m.bounds_min.z + m.bounds_max.z) * 0.5f};
    };
    const SettlementFootprint footprint = [&](LotKind kind, int variant, core::Vec2& half, core::Vec2& offset) {
        switch (kind) {
            case LotKind::House: fp(houses[static_cast<std::size_t>(variant >= 0 ? variant : -1 - variant) % houses.size()], half, offset); break;
            case LotKind::Tavern: fp(tavern, half, offset); break;
            case LotKind::Smithy: fp(smithy, half, offset); break;
            case LotKind::Church: fp(specials[static_cast<std::size_t>(MedievalBuilding::Church)], half, offset); break;
            case LotKind::Barn: fp(specials[static_cast<std::size_t>(MedievalBuilding::Barn)], half, offset); break;
            case LotKind::Well: fp(specials[static_cast<std::size_t>(MedievalBuilding::Well)], half, offset); break;
            case LotKind::MarketStall: fp(specials[static_cast<std::size_t>(MedievalBuilding::MarketStall)], half, offset); break;
            case LotKind::Keep: fp(specials[static_cast<std::size_t>(MedievalBuilding::Keep)], half, offset); break;
            case LotKind::Gatehouse: fp(specials[static_cast<std::size_t>(MedievalBuilding::Gatehouse)], half, offset); break;
            case LotKind::Windmill: fp(specials[static_cast<std::size_t>(MedievalBuilding::Windmill)], half, offset); break;
            case LotKind::Prop: fp(specials[static_cast<std::size_t>(variant) % specials.size()], half, offset); break;
        }
    };
    for (int type = 0; type < kSettlementTypeCount; ++type) {
        SettlementSettings s;
        s.type = static_cast<SettlementType>(type);
        s.seed = 11;
        s.urban_variants = 3;
        s.rural_variants = 3;
        const auto t0 = std::chrono::steady_clock::now();
        const SettlementLayout L = layoutSettlement(s, T, footprint, Vec3{350.0f, 0.0f, 250.0f}, 200.0f);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        const int target = type == 0 ? 10 : (type == 1 ? 28 : 75);
        char label[200];
        std::snprintf(label, sizeof(label), "%s: %d casas, %zu lotes, %zu calles, %zu campos (%.0f ms)", settlementTypeName(s.type), L.houses,
                      L.lots.size(), L.roads.size(), L.fields.size(), ms);
        check(L.ok && L.houses >= target * 6 / 10, label);
        // Nada se pisa (salvo objetos y pacas de los campos).
        bool clean = true;
        for (std::size_t i = 0; i < L.lots.size() && clean; ++i) {
            if (L.lots[i].kind == LotKind::Prop) continue;
            const float ai = L.lots[i].yaw * core::kPi / 180.0f;
            for (std::size_t j = i + 1; j < L.lots.size() && clean; ++j) {
                if (L.lots[j].kind == LotKind::Prop) continue;
                // Separacion por circulos interiores (barato): los centros de las cajas
                // no pueden estar mas cerca que la menor de las medias medidas.
                const float aj = L.lots[j].yaw * core::kPi / 180.0f;
                const float cix = L.lots[i].position.x + std::cos(ai) * L.lots[i].offset.x + std::sin(ai) * L.lots[i].offset.y;
                const float ciz = L.lots[i].position.z - std::sin(ai) * L.lots[i].offset.x + std::cos(ai) * L.lots[i].offset.y;
                const float cjx = L.lots[j].position.x + std::cos(aj) * L.lots[j].offset.x + std::sin(aj) * L.lots[j].offset.y;
                const float cjz = L.lots[j].position.z - std::sin(aj) * L.lots[j].offset.x + std::cos(aj) * L.lots[j].offset.y;
                const float d = std::hypot(cix - cjx, ciz - cjz);
                const float ri = std::min(L.lots[i].half.x, L.lots[i].half.y);
                const float rj = std::min(L.lots[j].half.x, L.lots[j].half.y);
                if (d < ri + rj - 0.05f) clean = false;
            }
        }
        check(clean, "ningun edificio se mete en otro");
        bool dry = true;
        for (const SettlementLot& lot : L.lots) dry = dry && T.dry(lot.position.x, lot.position.z, 0.0f);
        check(dry, "nada en el lago");
        int church = 0;
        int gates = 0;
        int keep = 0;
        for (const SettlementLot& lot : L.lots) {
            church += lot.kind == LotKind::Church ? 1 : 0;
            gates += lot.kind == LotKind::Gatehouse ? 1 : 0;
            keep += lot.kind == LotKind::Keep ? 1 : 0;
        }
        if (type == 0) check(!L.fields.empty() && !L.fences.empty(), "la aldea tiene campos con vallas");
        if (type >= 1) check(church == 1, "una iglesia en la plaza");
        if (type == 2) {
            check(L.wall.size() >= 10 && gates >= 2 && gates == static_cast<int>(std::count(L.wall_gaps.begin(), L.wall_gaps.end(), true)),
                  "muralla con una puerta en cada camino que entra");
            check(keep == 1, "torre del homenaje");
        }
        const SettlementLayout again = layoutSettlement(s, T, footprint, Vec3{350.0f, 0.0f, 250.0f}, 200.0f);
        check(again.lots.size() == L.lots.size() && again.center.x == L.center.x, "misma semilla, mismo pueblo");
    }
}

// Terreno grande por teselas: importar un RAW de 16 bits, repartirlo en
// teselas con los bordes iguales, cargarlas por zonas y soltarlas, que no se
// guarden en la escena y que se cosan los bordes tras esculpir.
void testGrid() {
    std::printf("Terreno grande (teselas)\n");
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / "cramion_grid_test";
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root, ec);

    // RAW de 65 x 65 (16 bits, little endian): una rampa en X con un bulto.
    const int side = 65;
    {
        std::FILE* f = std::fopen((root / "mapa.r16").string().c_str(), "wb");
        for (int y = 0; y < side; ++y) {
            for (int x = 0; x < side; ++x) {
                const float v = static_cast<float>(x) / (side - 1) * 0.5f + (x == 32 && y == 32 ? 0.25f : 0.0f);
                const auto u = static_cast<std::uint16_t>(v * 65535.0f);
                const unsigned char bytes[2] = {static_cast<unsigned char>(u & 0xFF), static_cast<unsigned char>(u >> 8)};
                std::fwrite(bytes, 1, 2, f);
            }
        }
        std::fclose(f);
    }
    Heightmap map;
    std::string error;
    check(loadHeightmap(root / "mapa.r16", map, &error) && map.width == 65 && map.height == 65, "leer un RAW de 16 bits");
    check(std::abs(map.values[64] - 0.5f) < 0.001f && std::abs(sampleHeightmap(map, 0.5f, 0.0f) - 0.25f) < 0.01f,
          "sus valores (y el muestreo bicubico)");

    TerrainGrid grid;
    grid.folder = "Grid";
    grid.tiles_x = 3;
    grid.tiles_z = 2;
    grid.tile_size = 100.0f;
    grid.height = 100.0f;
    grid.tile_resolution = 33;
    grid.splat_resolution = 16;
    grid.load_range = 40.0f;
    grid.unload_margin = 10.0f;
    grid.loads_per_frame = 8;
    grid.max_loading = 8;
    GridImportProgress progress;
    check(writeTerrainGrid(map, grid, root, GridImportOptions{}, &progress, &error) && progress.done == 6,
          "escribir las 6 teselas");
    TerrainData a, b, c, d;
    const bool read = a.load(root / tilePath(grid, 0, 0)) && b.load(root / tilePath(grid, 1, 0)) &&
                      c.load(root / tilePath(grid, 0, 1)) && d.load(root / tilePath(grid, 1, 1));
    bool same_edge = read;
    for (int i = 0; read && i < 33; ++i) {
        same_edge = same_edge && a.heights()[static_cast<std::size_t>(i) * 33 + 32] == b.heights()[static_cast<std::size_t>(i) * 33];
        same_edge = same_edge && a.heights()[32 * 33 + i] == c.heights()[i];
    }
    check(same_edge, "los bordes compartidos son identicos (sin grietas)");
    check(read && a.heights()[32 * 33 + 32] == d.heights()[0], "y la esquina de las cuatro");
    check(read && std::abs(a.heights()[0]) < 0.01f && b.heights()[32] > a.heights()[32], "la rampa sigue de tesela en tesela");

    // Streaming.
    registerTerrainComponents();
    TerrainStore store;
    store.setRoot(root);
    ecs::World world;
    ecs::Entity grid_entity = world.create("Mundo");
    grid_entity.add<TerrainGrid>() = grid;
    TerrainStreamer streamer;
    const auto pump = [&](const Vec3& viewer, int want) {
        for (int i = 0; i < 400; ++i) {
            streamer.update(world, store, viewer, false, true);
            if (streamer.stats().tiles_loaded == want && streamer.stats().tiles_loading == 0) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return false;
    };
    check(pump(Vec3{10.0f, 0.0f, 10.0f}, 1), "solo la tesela de la camara se carga");
    ecs::Entity tile;
    world.forEachDepthFirst([&](ecs::Entity e) {
        if (e.has<TerrainTile>()) tile = e;
    });
    check(tile.valid() && tile.get<ecs::EntityInfo>().transient && tile.get<Terrain>().data == tilePath(grid, 0, 0),
          "una entidad transitoria con su Terrain");
    check(store.loadedCount() == 1, "y solo sus datos en memoria");
    check(ecs::serializeWorld(world).find("Tesela") == std::string::npos, "las teselas no se guardan en la escena");
    const entt::entity handle = tile.handle();
    ecs::deserializeWorld(world, ecs::serializeWorld(world));
    check(world.valid(handle) && world.findByName("Mundo").valid(), "rehacer la escena (deshacer) no toca las teselas");
    grid_entity = world.findByName("Mundo");

    check(pump(Vec3{100.0f, 0.0f, 100.0f}, 4), "en una esquina, las cuatro de alrededor");
    // Esculpir el borde de la (0,0) y terminar el trazo: pasa a la vecina.
    if (auto data00 = store.findPath(tilePath(grid, 0, 0))) {
        data00->heights()[10 * 33 + 32] = 0.9f;
        data00->markHeights(32, 10, 32, 10);
        data00->commitCollision();
    }
    streamer.update(world, store, Vec3{100.0f, 0.0f, 100.0f}, false, true);
    const auto data10 = store.findPath(tilePath(grid, 1, 0));
    check(data10 && data10->heights()[10 * 33] == 0.9f, "el borde esculpido se cose en la vecina");

    check(pump(Vec3{5000.0f, 0.0f, 5000.0f}, 0), "lejos: todas fuera");
    check(store.loadedCount() == 0, "y sus datos sueltos de la memoria");
    // Al soltarla se guarda en el hilo de IO (stream.AsyncTerrain): esperar.
    store.flushSaves();
    check(store.savingCount() == 0, "las escrituras en otro hilo terminan");
    TerrainData saved;
    check(saved.load(root / tilePath(grid, 1, 0)) && saved.heights()[10 * 33] == 0.9f,
          "lo esculpido se guardo al soltarla (editor)");

    // Un terreno normal desde un mapa.
    TerrainData single;
    single.create(129, 32);
    importIntoTerrain(map, single);
    check(std::abs(single.heights()[128] - 0.5f) < 0.01f && single.unsaved(), "importar a un terreno normal");
    fs::remove_all(root, ec);
}

void dumpTextures(const char* folder) {
    namespace fs = std::filesystem;
    fs::create_directories(folder);
    const cramion::asset::TreeTextures trees = cramion::asset::generateTreeTextures(512);
    for (std::size_t layer = 0; layer < trees.albedo.size(); ++layer) {
        cramion::asset::ImageRgba8 img;
        img.width = img.height = trees.size;
        img.pixels = trees.albedo[layer][0];
        cramion::asset::saveImagePng(fs::path(folder) / ("tree_" + std::to_string(layer) + ".png"), img);
        img.pixels = trees.normal[layer][0];
        cramion::asset::saveImagePng(fs::path(folder) / ("tree_" + std::to_string(layer) + "_n.png"), img);
    }
    for (int m = 0; m < cramion::asset::kHouseMaterialCount; ++m) {
        cramion::asset::HouseTextureSet set;
        if (!cramion::asset::generateHouseTexture(m, 512, 7, set)) continue;
        cramion::asset::saveImagePng(fs::path(folder) / (std::string("house_") + cramion::asset::houseTextureName(m) + ".png"), set.color);
    }
    std::printf("texturas en %s\n", folder);
}

// Fotos inmutables (TerrainSnapshot) con copia al escribir, remuestreo para
// la colision y guardar en otro hilo.
void testSnapshot() {
    std::printf("Fotos del terreno (otros hilos)\n");
    TerrainData d;
    d.create(33, 16);
    const auto s1 = d.snapshot();
    const auto s2 = d.snapshot();
    check(s1 && s1 == s2, "sin cambios, la misma foto (guardada por version)");
    const TerrainData& cd = d;
    check(s1->heights.get() == &cd.heights() && s1->splat0.get() == &cd.splat0(), "la foto no copia los datos");
    check(s1->resolution == 33 && s1->splat_resolution == 16 && s1->version == d.version(), "con su resolucion y version");

    d.heights()[0] = 0.5f;
    d.markHeights(0, 0, 0, 0);
    check((*s1->heights)[0] == 0.0f, "escribir despues no cambia la foto (copia al escribir)");
    const auto s3 = d.snapshot();
    check(s3 != s1 && (*s3->heights)[0] == 0.5f && s3->version > s1->version, "la foto nueva tiene el cambio");
    check(s3->splat0 == s1->splat0, "la pintura sin cambios se sigue compartiendo");

    if (std::uint8_t* w = d.weightPtr(1, 0, 0)) *w = 200;
    d.markSplat(0, 0, 0, 0);
    const auto s4 = d.snapshot();
    check(s4 != s3 && s4->splat_version > s3->splat_version && (*s3->splat0)[1] == 0 && (*s4->splat0)[1] == 200,
          "pintar: foto nueva, la vieja intacta");

    TerrainData copy = d;
    copy.heights()[1] = 0.7f;
    check(cd.heights()[1] == 0.0f && copy.heights()[1] == 0.7f, "una copia (deshacer) no comparte las escrituras");

    std::vector<float> resampled;
    resampleForCollision(*s4, 10.0f, 32, resampled);
    bool same = resampled.size() == 32u * 32u;
    for (std::uint32_t y = 0; same && y < 32; y += 7) {
        for (std::uint32_t x = 0; x < 32; x += 5) {
            const float expected = d.sample(static_cast<float>(x) / 31.0f, static_cast<float>(y) / 31.0f) * 10.0f;
            same = same && std::abs(resampled[static_cast<std::size_t>(y) * 32 + x] - expected) < 1e-6f;
        }
    }
    check(same, "remuestreo para la colision igual que sample()");

    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / "cramion_snapshot_test";
    std::error_code ec;
    fs::remove_all(root, ec);
    check(saveTerrainSnapshot(*s4, root / "foto.crterrain"), "guardar una foto");
    TerrainData back;
    check(back.load(root / "foto.crterrain") && back.heights()[0] == 0.5f && back.weight(1, 0, 0) == 200, "y leerla");

    TerrainStore store;
    store.setRoot(root);
    auto data = std::make_shared<TerrainData>();
    data->create(33, 16);
    data->heights()[5] = 0.25f;
    data->markHeights(5, 0, 5, 0);
    store.put("t.crterrain", data);
    store.saveAsync("t.crterrain", data);
    check(store.pendingSave("t.crterrain") && !store.findPath("t.crterrain"), "guardar en otro hilo: sale del almacen");
    check(store.takeSaving("t.crterrain") == data, "volver a pedirla mientras se escribe da los mismos datos");
    store.flushSaves();
    TerrainData written;
    check(!store.pendingSave("t.crterrain") && written.load(root / "t.crterrain") && written.heights()[5] == 0.25f,
          "la escritura termina con lo de la foto");
    check(!data->unsaved(), "y los datos quedan como guardados");
    fs::remove_all(root, ec);
}

// Version del archivo (los 4 bytes tras la marca CRTR).
std::uint32_t fileVersion(const std::filesystem::path& file) {
    std::FILE* f = std::fopen(file.string().c_str(), "rb");
    if (f == nullptr) return 0;
    char header[8] = {};
    const std::size_t read = std::fread(header, 1, sizeof(header), f);
    std::fclose(f);
    std::uint32_t version = 0;
    if (read == sizeof(header)) std::memcpy(&version, header + 4, sizeof(version));
    return version;
}

// Agujeros: la mascara, la regla de los triangulos (la de Jolt), el archivo
// (version 2 solo con agujeros; los de la 1 se leen igual), las fotos, el
// pincel, los rayos y la colision.
void testHoles() {
    std::printf("Agujeros\n");
    namespace fs = std::filesystem;
    TerrainData d;
    d.create(65, 32, 0.5f);
    check(!d.hasHoles() && d.holes().empty() && !d.holeAt(0.5f, 0.5f), "sin agujeros: sin mascara");
    const std::uint64_t version = d.version();
    check(d.setHole(10, 10, true) && !d.setHole(10, 10, true) && d.hasHoles() && d.holeCount() == 1 &&
              d.isHole(10, 10) && !d.isHole(11, 10),
          "un vertice agujero (repetirlo no cambia nada)");
    d.markHoles(10, 10, 10, 10);
    check(d.version() > version && d.takeDirtyHoles().valid() && !d.takeDirtyHoles().valid(),
          "marcarlo sube la version y deja la region para el render");
    const float cell = 1.0f / 64.0f;
    const auto uv = [&](float gx, float gy) { return std::pair<float, float>{gx * cell, gy * cell}; };
    const auto holeAtGrid2 = [&](float gx, float gy) {
        const auto [u, v] = uv(gx, gy);
        return d.holeAt(u, v);
    };
    // Celda (10,10): el vertice esta en la diagonal (x,y)-(x+1,y+1): fuera entera.
    // Celda (9,9): lo mismo (es su (x+1,y+1)). Celda (10,9): solo el triangulo
    // (x,y),(x,y+1),(x+1,y+1), el de fy >= fx (como Jolt).
    check(holeAtGrid2(10.3f, 10.7f) && holeAtGrid2(10.7f, 10.3f) && holeAtGrid2(9.5f, 9.4f) && holeAtGrid2(9.4f, 9.6f),
          "las celdas con el vertice en su diagonal: enteras");
    check(holeAtGrid2(10.2f, 9.8f) && !holeAtGrid2(10.8f, 9.2f), "celda (10,9): solo su triangulo de arriba");
    check(holeAtGrid2(9.8f, 10.2f) && !holeAtGrid2(9.2f, 10.8f), "celda (9,10): solo su triangulo de abajo");
    check(!holeAtGrid2(20.5f, 20.5f) && !holeAtGrid2(12.5f, 10.5f), "lejos del agujero, suelo");
    check(holeAtGrid(d.holes(), d.resolution(), 10.5f * cell, 10.5f * cell), "holeAtGrid (la de los hilos) igual");

    // Fotos: comparten la mascara y no ven lo que se escribe despues.
    const auto shot = d.snapshot();
    check(shot->hole_count == 1 && shot->holes && shot->holeAt(10.5f * cell, 10.5f * cell), "la foto lleva los agujeros");
    d.setHole(30, 30, true);
    d.markHoles(30, 30, 30, 30);
    check(shot->hole_count == 1 && !shot->holeAt(30.5f * cell, 30.5f * cell) && d.holeAt(30.5f * cell, 30.5f * cell),
          "escribir despues no cambia la foto (copia al escribir)");

    // Archivo: version 2 con agujeros, 1 sin ellos (byte a byte la de siempre).
    const fs::path root = fs::temp_directory_path() / "cramion_holes_test";
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root, ec);
    check(d.save(root / "con.crterrain") && fileVersion(root / "con.crterrain") == 2, "con agujeros: version 2");
    TerrainData back;
    check(back.load(root / "con.crterrain") && back.holeCount() == 2 && back.isHole(10, 10) && back.isHole(30, 30) &&
              !back.isHole(10, 11) && back.heights() == d.heights() && back.splat0() == d.splat0(),
          "se lee con su mascara, alturas y pesos");
    check(saveTerrainSnapshot(*d.snapshot(), root / "foto.crterrain"), "guardar una foto con agujeros");
    TerrainData from_shot;
    check(from_shot.load(root / "foto.crterrain") && from_shot.holeCount() == 2, "y la foto se lee con ellos");
    // Cortado a mitad de la mascara: no se lee y no toca lo que habia.
    fs::copy_file(root / "con.crterrain", root / "corto.crterrain", fs::copy_options::overwrite_existing, ec);
    fs::resize_file(root / "corto.crterrain", fs::file_size(root / "con.crterrain", ec) - 10u, ec);
    TerrainData cut;
    cut.create(33, 16, 0.25f);
    check(!ec && !cut.load(root / "corto.crterrain") && cut.resolution() == 33 && !cut.hasHoles() &&
              cut.heights()[0] == 0.25f,
          "una version 2 cortada no se lee (y se queda lo de antes)");
    TerrainData plain;
    plain.create(65, 32, 0.25f);
    check(plain.save(root / "sin.crterrain") && fileVersion(root / "sin.crterrain") == 1 &&
              fs::file_size(root / "sin.crterrain") == 16u + 65u * 65u * 4u + 32u * 32u * 8u,
          "sin agujeros: version 1, el formato de siempre");
    {
        // Un .crterrain de la version 1 escrito a mano (como los de antes).
        std::FILE* f = std::fopen((root / "viejo.crterrain").string().c_str(), "wb");
        const std::uint32_t header[3] = {1u, 33u, 16u};
        std::fwrite("CRTR", 1, 4, f);
        std::fwrite(header, sizeof(std::uint32_t), 3, f);
        const std::vector<float> heights(33u * 33u, 0.75f);
        std::vector<std::uint8_t> splat(16u * 16u * 4u, 0);
        for (std::size_t i = 0; i < splat.size(); i += 4) splat[i] = 255;
        std::fwrite(heights.data(), sizeof(float), heights.size(), f);
        std::fwrite(splat.data(), 1, splat.size(), f);
        std::fwrite(splat.data(), 1, splat.size(), f);
        std::fclose(f);
    }
    TerrainData old;
    check(old.load(root / "viejo.crterrain") && old.resolution() == 33 && old.heights()[100] == 0.75f && !old.hasHoles() &&
              old.weight(0, 3, 3) == 255,
          "un archivo de la version 1 se lee igual (sin agujeros)");
    check(back.clearHoles() && !back.hasHoles() && !back.holeAt(10.5f * cell, 10.5f * cell) && back.takeDirtyHoles().valid(),
          "quitar todos");
    check(back.save(root / "con.crterrain") && fileVersion(root / "con.crterrain") == 1, "y vuelve a guardarse en la version 1");
    TerrainData copy = d;
    copy.setHole(40, 40, true);
    check(!d.isHole(40, 40) && copy.isHole(40, 40) && copy.holeCount() == 3 && d.holeCount() == 2,
          "una copia (deshacer) no comparte las escrituras");
    fs::remove_all(root, ec);

    // Pincel: abre en el radio y Mayus (invert) los tapa.
    Terrain t;
    t.size = 64.0f;
    t.height = 20.0f;
    TerrainData flat;
    flat.create(65, 32, 0.5f);  // suelo a 10 m
    TerrainBrush brush;
    brush.tool = TerrainTool::Holes;
    brush.radius = 4.0f;
    check(std::string(toolName(TerrainTool::Holes)) == "Agujeros" && kTerrainToolCount == 11, "la herramienta Agujeros");
    check(applyBrush(flat, t, Vec3{}, Vec3{32.0f, 0.0f, 32.0f}, brush, 0.016f) && flat.hasHoles() &&
              holeAt(flat, t, Vec3{}, 32.0f, 32.0f) && !holeAt(flat, t, Vec3{}, 32.0f, 40.0f),
          "el pincel abre un agujero en el radio");
    const std::size_t opened = flat.holeCount();
    check(opened > 30 && opened < 70, "y solo en el radio (unos 50 vertices de 1 m)");

    // Rayos: pasan por el agujero; el pincel del editor (ignore_holes) no.
    Vec3 hit{};
    check(!raycast(flat, t, Vec3{}, Vec3{32.0f, 30.0f, 32.0f}, Vec3{0.0f, -1.0f, 0.0f}, 100.0f, hit),
          "un rayo por el agujero no toca el terreno");
    check(raycast(flat, t, Vec3{}, Vec3{32.0f, 30.0f, 32.0f}, Vec3{0.0f, -1.0f, 0.0f}, 100.0f, hit, true) &&
              std::abs(hit.y - 10.0f) < 0.05f,
          "ignorando los agujeros (el pincel), si");
    check(raycast(flat, t, Vec3{}, Vec3{20.0f, 30.0f, 20.0f}, Vec3{0.0f, -1.0f, 0.0f}, 100.0f, hit) &&
              std::abs(hit.y - 10.0f) < 0.05f,
          "fuera del agujero, el suelo");
    check(!raycast(flat, t, Vec3{}, Vec3{28.5f, 11.0f, 32.0f}, core::normalize(Vec3{1.0f, -0.5f, 0.0f}), 100.0f, hit),
          "un rayo inclinado que cruza la superficie dentro del agujero sigue por debajo");
    check(raycast(flat, t, Vec3{}, Vec3{20.5f, 11.0f, 32.0f}, core::normalize(Vec3{1.0f, -0.5f, 0.0f}), 100.0f, hit) &&
              std::abs(hit.x - 22.5f) < 0.05f && std::abs(hit.y - 10.0f) < 0.05f,
          "el mismo rayo fuera del agujero toca el suelo");
    check(raycast(flat, t, Vec3{}, Vec3{20.0f, 5.0f, 20.0f}, Vec3{0.0f, 1.0f, 0.0f}, 100.0f, hit) &&
              std::abs(hit.y - 10.0f) < 0.05f,
          "desde una cueva, hacia arriba: la cara de abajo del terreno");
    check(!raycast(flat, t, Vec3{}, Vec3{32.0f, 5.0f, 32.0f}, Vec3{0.0f, 1.0f, 0.0f}, 100.0f, hit),
          "y por el agujero sale al cielo");
    // Un rayo que empieza justo en la superficie (a 10 m) y baja: la toca en
    // su origen, con y sin agujeros (como en 2.8).
    const Vec3 slant = core::normalize(Vec3{1.0f, -1.0f, 0.0f});
    check(raycast(flat, t, Vec3{}, Vec3{20.0f, 10.0f, 20.0f}, slant, 100.0f, hit) && std::abs(hit.x - 20.0f) < 0.05f &&
              std::abs(hit.y - 10.0f) < 0.05f,
          "con agujeros, un rayo desde la superficie la toca en su origen");
    TerrainData solid;
    solid.create(65, 32, 0.5f);
    check(raycast(solid, t, Vec3{}, Vec3{20.0f, 10.0f, 20.0f}, slant, 100.0f, hit) && std::abs(hit.x - 20.0f) < 0.05f &&
              std::abs(hit.y - 10.0f) < 0.05f,
          "sin agujeros, igual que antes (no medio texel mas alla)");
    brush.radius = 10.0f;
    check(applyBrush(flat, t, Vec3{}, Vec3{32.0f, 0.0f, 32.0f}, brush, 0.016f, true) && !flat.hasHoles(),
          "Mayus tapa los agujeros");
    check(paintHoles(flat, t, Vec3{}, 32.0f, 32.0f, 4.0f, true) == static_cast<int>(opened) &&
              paintHoles(flat, t, Vec3{}, 32.0f, 32.0f, 4.0f, false) == static_cast<int>(opened) && !flat.hasHoles(),
          "paintHoles (la API de los scripts) abre y tapa lo mismo");

    // Colision (Jolt): la caja sobre el agujero cae; al lado se queda.
    const fs::path assets = fs::temp_directory_path() / "cramion_holes_assets";
    fs::remove_all(assets, ec);
    TerrainStore store;
    store.setRoot(assets);
    ecs::World world;
    registerTerrainComponents();
    ecs::Entity e = world.create("Terreno");
    e.setWorldPosition(Vec3{-32.0f, 0.0f, -32.0f});
    Terrain& tc = e.add<Terrain>();
    tc.data = "Terrains/Agujero.crterrain";
    tc.size = 64.0f;
    tc.height = 20.0f;
    tc.resolution = 65;
    std::shared_ptr<TerrainData> data = store.get(tc);
    std::fill(data->heights().begin(), data->heights().end(), 0.5f);
    data->markAll();
    check(paintHoles(*data, tc, e.worldPosition(), 0.0f, 0.0f, 4.0f, true) > 0, "un agujero de 4 m en el centro");
    data->commitCollision();
    ecs::Entity over = world.create("Sobre el agujero");
    over.setWorldPosition(Vec3{0.0f, 15.0f, 0.0f});
    over.add<physics::BoxCollider>();
    over.add<physics::Rigidbody>();
    ecs::Entity beside = world.create("Al lado");
    beside.setWorldPosition(Vec3{12.0f, 15.0f, 12.0f});
    beside.add<physics::BoxCollider>();
    beside.add<physics::Rigidbody>();
    physics::PhysicsSystem physics;
    physics.setTerrainProvider([&](ecs::Entity entity) -> std::shared_ptr<const TerrainData> {
        const Terrain* comp = entity.tryGet<Terrain>();
        return comp != nullptr ? store.get(*comp) : nullptr;
    });
    physics.start(world);
    for (int i = 0; i < 120; ++i) physics.update(world, 1.0f / 60.0f);
    check(over.worldPosition().y < 5.0f, "la caja sobre el agujero lo atraviesa (colision de Jolt)");
    check(std::abs(beside.worldPosition().y - 10.5f) < 0.1f, "la de al lado se queda en el suelo (10 m)");
    physics::RaycastHit phit;
    check(!physics.raycast(Vec3{0.0f, 30.0f, 0.0f}, Vec3{0.0f, -1.0f, 0.0f}, 100.0f, phit) || phit.entity != e,
          "raycast de la fisica por el agujero: no toca el terreno");
    check(physics.raycast(Vec3{12.0f, 30.0f, -12.0f}, Vec3{0.0f, -1.0f, 0.0f}, 100.0f, phit) && phit.entity == e &&
              std::abs(phit.point.y - 10.0f) < 0.1f,
          "y fuera de el, si");
    // Tapar y confirmar: el collider se rehace con el suelo entero.
    paintHoles(*data, tc, e.worldPosition(), 0.0f, 0.0f, 6.0f, false);
    data->commitCollision();
    for (int i = 0; i < 5; ++i) physics.update(world, 1.0f / 60.0f);
    physics.flushPendingTerrain();
    for (int i = 0; i < 5; ++i) physics.update(world, 1.0f / 60.0f);
    check(physics.raycast(Vec3{0.0f, 30.0f, 0.0f}, Vec3{0.0f, -1.0f, 0.0f}, 100.0f, phit) && phit.entity == e &&
              std::abs(phit.point.y - 10.0f) < 0.1f,
          "tapado: el raycast vuelve a tocar el suelo");
    physics.stop();
    fs::remove_all(assets, ec);
}

// Mezcla por altura (la de terrain.frag): la capa mas alta asoma, las que no
// estan no aparecen y los pesos siguen sumando 1.
void testHeightBlend() {
    std::printf("Mezcla por altura\n");
    const auto sum = [](const float* w, int n) {
        float s = 0.0f;
        for (int i = 0; i < n; ++i) s += w[i];
        return s;
    };
    float w[3] = {0.5f, 0.5f, 0.0f};
    const float h[3] = {0.9f, 0.2f, 1.0f};
    heightBlendWeights(w, h, 3, 0.9f);
    check(w[0] > 0.95f && w[1] < 0.05f && w[2] == 0.0f && std::abs(sum(w, 3) - 1.0f) < 1e-4f,
          "contraste alto: gana la capa mas alta (la que no esta pintada no aparece)");
    float soft[3] = {0.5f, 0.5f, 0.0f};
    heightBlendWeights(soft, h, 3, 0.0f);
    check(soft[0] > soft[1] && soft[1] > 0.2f && std::abs(sum(soft, 3) - 1.0f) < 1e-4f,
          "contraste 0: mezcla suave, la alta algo mas");
    float equal[2] = {0.3f, 0.7f};
    const float same[2] = {0.5f, 0.5f};
    heightBlendWeights(equal, same, 2, 0.6f);
    check(equal[1] > equal[0] && std::abs(sum(equal, 2) - 1.0f) < 1e-4f, "alturas iguales: manda el peso pintado");
    float one[1] = {1.0f};
    const float any[1] = {0.1f};
    heightBlendWeights(one, any, 1, 1.0f);
    check(std::abs(one[0] - 1.0f) < 1e-6f, "una capa sola sigue entera");

    // El componente guarda lo nuevo (y una escena vieja sin ello, por defecto).
    ecs::World world;
    registerTerrainComponents();
    ecs::Entity e = world.create("Terreno");
    Terrain& t = e.add<Terrain>();
    t.height_blend = true;
    t.blend_contrast = 0.8f;
    t.layers[2].triplanar = true;
    t.layers[2].triplanar_sharpness = 6.0f;
    t.layers[2].height_map = "Textures/roca_altura.png";
    t.layers[1].height_from_alpha = true;
    t.layers[1].height_offset = -0.2f;
    ecs::World copy;
    ecs::deserializeWorld(copy, ecs::serializeWorld(world));
    const ecs::Entity c = copy.findByName("Terreno");
    const Terrain* ct = c.valid() ? c.tryGet<Terrain>() : nullptr;
    check(ct != nullptr && ct->height_blend && std::abs(ct->blend_contrast - 0.8f) < 1e-6f && ct->layers[2].triplanar &&
              std::abs(ct->layers[2].triplanar_sharpness - 6.0f) < 1e-6f &&
              ct->layers[2].height_map == "Textures/roca_altura.png" && ct->layers[1].height_from_alpha &&
              std::abs(ct->layers[1].height_offset + 0.2f) < 1e-6f && !ct->layers[0].triplanar,
          "triplanar, altura y mezcla en la escena");
    Terrain defaults;
    check(!defaults.height_blend && !defaults.layers[0].triplanar && defaults.layers[0].height_map.empty() &&
              !defaults.layers[0].height_from_alpha,
          "por defecto, todo apagado (como antes)");
    // Un Terreno de una escena de antes (sin los campos nuevos, tampoco en
    // las capas): se lee con todo lo nuevo apagado.
    ecs::Entity old_terrain = world.create("Terreno viejo");
    check(ecs::componentFromJson(world, old_terrain, "Terrain",
                                 R"({"size":128.0,"height":40.0,"layers":[{"name":"Hierba","tiling":6.0},{"name":"Roca"}]})"),
          "un Terreno de antes se lee");
    const Terrain* ot = old_terrain.tryGet<Terrain>();
    check(ot != nullptr && ot->layers.size() == 2 && std::abs(ot->layers[0].tiling - 6.0f) < 1e-6f && !ot->height_blend &&
              std::abs(ot->blend_contrast - 0.6f) < 1e-6f && !ot->layers[0].triplanar && !ot->layers[1].triplanar &&
              ot->layers[1].height_map.empty() && !ot->layers[1].height_from_alpha && ot->layers[1].height_scale == 1.0f &&
              ot->layers[1].height_offset == 0.0f,
          "y sin triplanar ni mezcla por altura");
    TerrainGrid grid;
    grid.height_blend = true;
    grid.blend_contrast = 0.3f;
    Terrain tile;
    applyGridSettings(grid, tile);
    check(tile.height_blend && std::abs(tile.blend_contrast - 0.3f) < 1e-6f, "las teselas toman la mezcla del Terreno grande");
}

// Un cuadrado RGBA8 con `paint(x, y, pixel)`.
template <typename Paint>
std::vector<std::uint8_t> groundPicture(std::uint32_t side, Paint&& paint) {
    std::vector<std::uint8_t> rgba(static_cast<std::size_t>(side) * side * 4, 255);
    for (std::uint32_t y = 0; y < side; ++y) {
        for (std::uint32_t x = 0; x < side; ++x) paint(x, y, rgba.data() + (static_cast<std::size_t>(y) * side + x) * 4);
    }
    return rgba;
}

// Terreno sin repeticion: lo que se mide de cada foto, como se prepara y se
// guarda, y los ajustes en la escena (una vieja: encendido).
void testGround() {
    std::printf("Suelo sin repeticion\n");
    namespace fs = std::filesystem;
    constexpr std::uint32_t kSide = 128;
    const auto gray = [](std::uint8_t* p, float v) { p[0] = p[1] = p[2] = static_cast<std::uint8_t>(std::clamp(v, 0.0f, 1.0f) * 255.0f); };
    std::uint32_t state = 7;
    const auto random = [&state] {
        state = state * 1664525u + 1013904223u;
        return static_cast<float>(state >> 8u) / 16777216.0f;
    };
    // Giro de cada trozo: libre en un ruido, casi nada en unas rayas.
    const std::vector<std::uint8_t> flat = groundPicture(kSide, [&](std::uint32_t, std::uint32_t, std::uint8_t* p) { gray(p, 0.4f); });
    std::vector<std::uint8_t> noise = groundPicture(kSide, [&](std::uint32_t, std::uint32_t, std::uint8_t* p) { gray(p, 0.2f + 0.6f * random()); });
    const std::vector<std::uint8_t> stripes = groundPicture(
        kSide, [&](std::uint32_t, std::uint32_t y, std::uint8_t* p) { gray(p, 0.5f + 0.3f * std::sin(static_cast<float>(y) * 6.2831853f / 16.0f)); });
    const asset::GroundTextureInfo flat_info = asset::analyzeGroundTexture(flat, kSide);
    const asset::GroundTextureInfo noise_info = asset::analyzeGroundTexture(noise, kSide);
    const asset::GroundTextureInfo stripes_info = asset::analyzeGroundTexture(stripes, kSide);
    check(std::abs(flat_info.mean[0] - 0.4f) < 0.01f && flat_info.spin > 3.1f, "una foto lisa: su media y giro libre");
    check(noise_info.spin > 3.0f && noise_info.direction < 0.1f && noise_info.far_gain > 1.5f, "un grano sin direccion gira entero y de lejos recupera contraste");
    check(stripes_info.direction > 0.9f && stripes_info.spin < 0.3f, "unas rayas casi no giran");

    // Altura de la claridad, si la foto no trae ninguna.
    check(!asset::hasAlphaDetail(noise), "un alfa entero no es una altura");
    asset::heightFromLuminance(noise, kSide);
    double height = 0.0;
    double light = 0.0;
    double dark = 0.0;
    int lights = 0;
    int darks = 0;
    for (std::size_t p = 0; p < noise.size(); p += 4) {
        height += noise[p + 3];
        if (noise[p] > 160) light += noise[p + 3], ++lights;
        if (noise[p] < 95) dark += noise[p + 3], ++darks;
    }
    check(asset::hasAlphaDetail(noise) && std::abs(height / (kSide * kSide) - 127.5) < 6.0 && light / std::max(lights, 1) > dark / std::max(darks, 1) + 60.0,
          "la altura sale de la claridad: lo claro sobresale, media 0,5");

    // Una lamina de archivos: tamanos, normal nivelada, superficie y altura.
    const fs::path folder = fs::temp_directory_path() / "cramion_ground_test";
    fs::remove_all(folder);
    fs::create_directories(folder);
    asset::ImageRgba8 image;
    image.width = image.height = 96;
    image.pixels = groundPicture(96, [&](std::uint32_t x, std::uint32_t, std::uint8_t* p) { gray(p, (x < 48 ? 0.3f : 0.5f) + 0.1f * random()); });
    bool saved = asset::saveImagePng(folder / "color.png", image);
    image.pixels = groundPicture(96, [&](std::uint32_t, std::uint32_t, std::uint8_t* p) {
        const float tilt = 0.55f + 0.05f * (random() - 0.5f);  // inclinada 33 grados, como algun mapa mal guardado
        p[0] = static_cast<std::uint8_t>((tilt + 1.0f) * 127.5f);
        p[1] = 128;
        p[2] = static_cast<std::uint8_t>((std::sqrt(1.0f - tilt * tilt) + 1.0f) * 127.5f);
    });
    saved = asset::saveImagePng(folder / "normal.png", image) && saved;
    image.pixels = groundPicture(96, [&](std::uint32_t, std::uint32_t, std::uint8_t* p) { p[0] = 200, p[1] = 150, p[2] = 90; });
    saved = asset::saveImagePng(folder / "mapas.png", image) && saved;
    asset::GroundSliceFiles files;
    files.color = folder / "color.png";
    files.normal = folder / "normal.png";
    files.surface = folder / "mapas.png";
    const asset::GroundSourceSide source = asset::groundSourceSide(files);
    check(saved && source.color == 96 && source.detail == 96, "el tamano de las fotos, sin decodificarlas");
    asset::GroundSlice slice = asset::loadGroundSlice(files, 128, 64);
    bool sizes = slice.color.size() == 8 && slice.detail.size() == 7;
    for (std::size_t m = 0; sizes && m < slice.color.size(); ++m) sizes = slice.color[m].size() == (std::size_t{128} >> m) * (std::size_t{128} >> m) * 4;
    check(sizes && slice.has_color && slice.has_normal && slice.has_surface && !slice.compressed, "una lamina con todos sus mips");
    double tilt = 0.0;
    for (std::size_t p = 0; p < slice.detail[0].size(); p += 4) tilt += slice.detail[0][p] / 127.5 - 1.0;
    check(std::abs(tilt / (64.0 * 64.0)) < 0.03, "una normal inclinada se nivela");
    check(std::abs(slice.detail[0][2] - 150) <= 1 && std::abs(slice.detail[0][3] - 200) <= 1 && std::abs(slice.color[0][3] - 90) <= 1,
          "rugosidad y oclusion van con la normal, y la altura con el color");
    double left = 0.0;
    double right = 0.0;
    for (std::uint32_t y = 0; y < 128; ++y) {
        for (std::uint32_t x = 16; x < 48; ++x) left += slice.color[0][(y * 128 + x) * 4], right += slice.color[0][(y * 128 + x + 64) * 4];
    }
    check(right / left < 1.25, "las manchas grandes de la foto se aplanan (eran 1,6 a 1)");

    // Comprimida, a la cache y de vuelta.
    const std::uint64_t key = asset::groundSliceKey(files, 128, 64);
    check(key != 0 && key == asset::groundSliceKey(files, 128, 64) && key != asset::groundSliceKey(files, 64, 64), "la clave sale del contenido y del tamano");
    const std::atomic<bool> keep{false};
    const std::atomic<bool> halt{true};
    asset::GroundSlice stopped = slice;
    check(!asset::compressGroundSlice(stopped, 1, halt), "comprimir se puede parar");
    const fs::path cache = folder / "cache" / "lamina.bin";
    asset::GroundSlice back;
    check(asset::compressGroundSlice(slice, 2, keep) && slice.compressed && asset::writeGroundCache(cache, key, slice) &&
              asset::readGroundCache(cache, key, back) && back.color == slice.color && back.detail == slice.detail &&
              back.info.spin == slice.info.spin && back.info.mean == slice.info.mean && back.has_surface,
          "comprimida, guardada y leida igual");
    check(!asset::readGroundCache(cache, key + 1, back), "con otra clave no vale");
    fs::resize_file(cache, fs::file_size(cache) - 100);
    check(!asset::readGroundCache(cache, key, back), "ni un archivo cortado");
    std::size_t bytes = 0;
    for (const std::vector<std::uint8_t>& level : slice.color) bytes += level.size();
    check(bytes == asset::groundMipBytes(128, true), "los bytes que se reservan son los que se suben");
    std::error_code ec;
    fs::remove_all(folder, ec);

    // La escena guarda lo nuevo, y una de antes lo lee encendido.
    registerTerrainComponents();
    ecs::World world;
    ecs::Entity e = world.create("Terreno");
    Terrain& t = e.add<Terrain>();
    t.no_repeat = false;
    t.variation = 0.4f;
    t.close_relief = false;
    t.layers[1].no_repeat = 0.0f;
    t.layers[1].strata = 0.8f;
    t.layers[1].surface_map = "Suelos/Tierra_Mapas.jpg";
    t.layers[1].second_albedo = "Suelos/Barro_Color.jpg";
    t.layers[1].second_tiling = 1.5f;
    t.layers[1].second_amount = 0.3f;
    t.layers[1].relief = 0.04f;
    ecs::World copy;
    ecs::deserializeWorld(copy, ecs::serializeWorld(world));
    const ecs::Entity c = copy.findByName("Terreno");
    const Terrain* ct = c.valid() ? c.tryGet<Terrain>() : nullptr;
    check(ct != nullptr && !ct->no_repeat && std::abs(ct->variation - 0.4f) < 1e-6f && !ct->close_relief && ct->layers[1].no_repeat == 0.0f &&
              std::abs(ct->layers[1].strata - 0.8f) < 1e-6f && ct->layers[1].surface_map == "Suelos/Tierra_Mapas.jpg" &&
              ct->layers[1].second_albedo == "Suelos/Barro_Color.jpg" && std::abs(ct->layers[1].second_tiling - 1.5f) < 1e-6f &&
              std::abs(ct->layers[1].second_amount - 0.3f) < 1e-6f && std::abs(ct->layers[1].relief - 0.04f) < 1e-6f,
          "sin repeticion, segunda version y relieve en la escena");
    ecs::Entity old_terrain = world.create("Terreno viejo");
    ecs::componentFromJson(world, old_terrain, "Terrain", R"({"size":128.0,"height":40.0,"layers":[{"name":"Hierba","tiling":6.0},{"name":"Roca"}]})");
    const Terrain* ot = old_terrain.tryGet<Terrain>();
    check(ot != nullptr && ot->no_repeat && ot->variation == 1.0f && ot->close_relief && ot->layers.size() == 2 && ot->layers[0].no_repeat == 1.0f &&
              ot->layers[0].surface_map.empty() && ot->layers[0].second_albedo.empty() && ot->layers[0].relief == 0.0f,
          "un Terreno de antes sale sin repeticion, con sus fotos de siempre");
    ecs::Entity old_grid = world.create("Terreno grande viejo");
    ecs::componentFromJson(world, old_grid, "TerrainGrid", R"({"tiles_x":2,"tiles_z":2})");
    const TerrainGrid* og = old_grid.tryGet<TerrainGrid>();
    check(og != nullptr && og->no_repeat && og->variation == 1.0f && og->close_relief, "y un Terreno grande de antes, tambien");
    TerrainGrid grid;
    grid.no_repeat = false;
    grid.variation = 0.2f;
    grid.close_relief = false;
    Terrain tile;
    applyGridSettings(grid, tile);
    check(!tile.no_repeat && std::abs(tile.variation - 0.2f) < 1e-6f && !tile.close_relief, "las teselas lo toman del Terreno grande");
}

// La biblioteca de fotos del suelo, los juegos de capas y su reparto.
void testGroundLibrary() {
    std::printf("Biblioteca de suelos\n");
    namespace fs = std::filesystem;
    std::set<std::string> ids;
    bool sane = true;
    for (const GroundMaterial& m : groundMaterials()) {
        sane = sane && ids.insert(m.id).second && *m.name != '\0' && *m.group != '\0' && m.tiling > 0.5f && m.tiling < 10.0f && m.relief >= 0.0f &&
               m.relief < 0.3f && m.color.x > 0.0f && m.color.x <= 1.0f;
    }
    check(ids.size() >= 20 && sane && findGroundMaterial("Hierba") != nullptr && findGroundMaterial("NoEsta") == nullptr,
          "los materiales tienen nombre propio, familia, medida y color");
    bool complete = groundSets().size() == 6;
    bool alternate = true;
    bool paths = true;
    bool paint_under = true;
    for (const GroundSet& set : groundSets()) {
        const std::vector<TerrainLayer> layers = groundLayers(set, "Terrains/Suelos");
        complete = complete && layers.size() == 8 && findGroundSet(set.id) == &set && !set.name.empty() && !set.help.empty();
        int seconds = 0;
        bool dirt = false;
        for (std::size_t i = 0; i < layers.size(); ++i) {
            const TerrainLayer& l = layers[i];
            const GroundLayerPick& pick = set.layers[i];
            complete = complete && !l.name.empty() && findGroundMaterial(pick.first) != nullptr &&
                       (pick.second.empty() || findGroundMaterial(pick.second) != nullptr) && pick.first != pick.second;
            paths = paths && l.albedo == "Terrains/Suelos/" + pick.first + "_Color.jpg" && l.normal == "Terrains/Suelos/" + pick.first + "_Normal.jpg" &&
                    l.surface_map == "Terrains/Suelos/" + pick.first + "_Mapas.jpg" &&
                    (pick.second.empty() ? l.second_albedo.empty() : l.second_albedo == "Terrains/Suelos/" + pick.second + "_Color.jpg");
            seconds += l.second_albedo.empty() ? 0 : 1;
            std::string name = l.name;
            std::transform(name.begin(), name.end(), name.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
            // (La primera que lo dice: asi la buscan las casas y los caminos.)
            if (!dirt && name.find("tierra") != std::string::npos) {
                dirt = true;
                paint_under = paint_under && i == static_cast<std::size_t>(kGenLayerDirt);
            }
        }
        alternate = alternate && seconds >= 7;
        paint_under = paint_under && dirt;
    }
    check(complete, "seis juegos de ocho capas, con fotos que existen");
    check(alternate && paths, "cada capa alterna dos fotos y sabe donde estan");
    check(paint_under, "en todos, la primera capa que se llama tierra es la de los claros (la que pintan los caminos y las casas)");
    const std::vector<TerrainLayer> plain = groundLayers(groundSets().front(), "");
    check(plain.size() == 8 && plain[0].albedo.empty() && plain[0].tint.y > plain[0].tint.z, "sin fotos, el color de cada una");

    TerrainLayer paved;
    paved.name = "Adoquín viejo";
    TerrainLayer bricks;
    bricks.albedo = "Textures/red_Brick_02.png";
    TerrainLayer grass = plain[0];
    grass.albedo = "Textures/Ladrillos/hierba.png";
    const bool pattern = groundKeepsPattern(paved) && groundKeepsPattern(bricks) && !groundKeepsPattern(grass);
    paved.no_repeat = 0.95f;
    check(pattern && !groundKeepsPattern(paved), "un adoquinado o un ladrillo no se barajan, salvo que se pida");

    // Copiar al proyecto: solo lo que usa el juego, y sin repetir.
    const fs::path root = fs::temp_directory_path() / "cramion_ground_library";
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root / "biblioteca");
    for (const GroundMaterial& m : groundMaterials()) {
        for (const char* suffix : {"_Color.jpg", "_Normal.jpg", "_Mapas.jpg"}) {
            std::FILE* f = std::fopen((root / "biblioteca" / (std::string(m.id) + suffix)).string().c_str(), "wb");
            if (f != nullptr) {
                std::fputs(m.id, f);
                std::fclose(f);
            }
        }
    }
    const GroundSet& desert = *findGroundSet("desierto");
    const std::string library = (root / "biblioteca").string();
    const std::string project = (root / "proyecto").string();
    std::set<std::string> used;
    for (const GroundLayerPick& pick : desert.layers) {
        used.insert(pick.first);
        if (!pick.second.empty()) used.insert(pick.second);
    }
    const bool copied = copyGroundTextures(desert, library, project);
    std::size_t files = 0;
    for (const auto& entry : fs::directory_iterator(root / "proyecto")) files += entry.is_regular_file() ? 1 : 0;
    check(copied && files == used.size() * 3, "al proyecto solo van las fotos del juego elegido");
    const fs::path one = root / "proyecto" / (desert.layers[0].first + "_Color.jpg");
    const auto written = fs::last_write_time(one);
    check(copyGroundTextures(desert, library, project) && fs::last_write_time(one) == written, "copiarlas otra vez no toca las que estan");
    check(!copyGroundTextures(desert, (root / "no_esta").string(), (root / "otro").string()), "sin la biblioteca, se dice");
    fs::remove_all(root, ec);

    // Reparto: la segunda capa ocupa lo que se pide, la arena mojada va en la
    // orilla y el relieve no cambia.
    GenSettings s;
    s.seed = 42;
    s.size = 2048.0f;
    s.resolution = 513;
    s.splat_resolution = 512;
    struct Paint {
        GenResult result;
        double cover[8] = {};  // parte de la tierra
        double shore = 0.0;    // de la ultima capa, a menos de un metro del mar
        double above = 0.0;    // y a mas de tres
        bool sums = true;
    };
    const auto paint = [](const GenSettings& settings) {
        Paint p;
        generateTerrain(settings, p.result);
        const std::uint32_t sr = p.result.data.splatResolution();
        double land = 0.0;
        double low = 0.0;
        double high = 0.0;
        for (std::uint32_t y = 0; y < sr; ++y) {
            for (std::uint32_t x = 0; x < sr; ++x) {
                const float h = p.result.data.sample((static_cast<float>(x) + 0.5f) / static_cast<float>(sr), (static_cast<float>(y) + 0.5f) / static_cast<float>(sr));
                const float meters = (h - settings.sea_level) * settings.height;
                int total = 0;
                for (int l = 0; l < 8; ++l) total += p.result.data.weight(l, x, y);
                p.sums = p.sums && total == 255;
                const double wet = p.result.data.weight(kGenLayerMud, x, y) / 255.0;
                if (std::abs(meters) < 0.4f) low += 1.0, p.shore += wet;
                if (meters <= 0.0f) continue;
                if (meters > 3.0f) high += 1.0, p.above += wet;
                land += 1.0;
                for (int l = 0; l < 8; ++l) p.cover[l] += p.result.data.weight(l, x, y) / 255.0;
            }
        }
        for (double& v : p.cover) v /= std::max(land, 1.0);
        p.shore /= std::max(low, 1.0);
        p.above /= std::max(high, 1.0);
        return p;
    };
    s.dry_grass = 0.0f;
    const Paint none = paint(s);
    s.dry_grass = 0.35f;
    const Paint some = paint(s);
    s.dry_grass = 0.8f;
    const Paint most = paint(s);
    std::printf("    segunda capa: %.0f%%, %.0f%% y %.0f%%\n", 100.0 * none.cover[1], 100.0 * some.cover[1], 100.0 * most.cover[1]);
    check(none.sums && some.sums && most.sums, "los pesos suman 255 en todo el mapa");
    check(none.cover[1] < 0.01 && some.cover[1] > 0.08 && some.cover[1] < 0.3 && most.cover[1] > some.cover[1] * 1.5, "la segunda capa ocupa lo que se pide");
    s.dry_grass = 0.35f;
    s.wet_shore = true;
    const Paint coast = paint(s);
    std::printf("    ultima capa en la orilla: %.0f%% (sin pedirla %.0f%%); tierra adentro %.1f%%\n", 100.0 * coast.shore, 100.0 * some.shore, 100.0 * coast.above);
    check(coast.sums && coast.shore > 0.4 && coast.shore > some.shore * 2.0 && coast.above < 0.05, "la arena mojada, solo en la orilla del mar");
    check(coast.result.data.heights() == some.result.data.heights() && none.result.data.heights() == some.result.data.heights(),
          "el relieve es el mismo se pinte como se pinte");
}

// Prioridades, esperar solo lo propio, cancelacion y presupuesto por frame.
void testJobs() {
    std::printf("Job system\n");
    const int workers_before = jobs::workerCount();
    jobs::setWorkerCount(1);  // un hilo: orden determinista
    std::atomic<bool> gate{false};
    const jobs::JobHandle blocker = jobs::schedule([&gate] {
        while (!gate.load()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    });
    // Que el hilo coja el bloqueo antes de encolar lo demas.
    for (int i = 0; i < 200 && jobs::stats().queued > 0; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    std::mutex mutex;
    std::vector<char> order;
    const auto record = [&](char c) {
        std::lock_guard<std::mutex> lock(mutex);
        order.push_back(c);
    };
    std::atomic<bool> background_ran{false};
    const jobs::JobHandle b = jobs::schedule(
        [&] {
            background_ran = true;
            record('B');
        },
        nullptr, jobs::Priority::Background);
    const jobs::JobHandle h = jobs::schedule([&] { record('H'); }, nullptr, jobs::Priority::High);
    // Esperar una tarea propia no ejecuta las de otros (la Background sigue en cola).
    std::atomic<bool> own_ran{false};
    const jobs::JobHandle own = jobs::schedule([&] { own_ran = true; });
    jobs::wait(own);
    check(own_ran.load() && !background_ran.load(), "quien espera solo ejecuta su grupo (no la tarea larga de otro)");
    gate = true;
    jobs::wait(blocker);
    jobs::wait(h);
    jobs::wait(b);
    check(order.size() == 2 && order[0] == 'H' && order[1] == 'B', "High antes que Background");

    const jobs::Cancel cancel = std::make_shared<jobs::CancelToken>();
    cancel->cancelled = true;
    std::atomic<bool> worked{false};
    const jobs::JobHandle io = jobs::scheduleIo([cancel, &worked] {
        if (!jobs::isCancelled(cancel)) worked = true;
    });
    jobs::wait(io);
    check(io->done() && !worked.load(), "una tarea de IO cancelada no hace su trabajo");

    jobs::FrameBudget none(0.0);
    const bool first = none.spend();
    const bool second = none.spend();
    check(first && !second, "presupuesto 0: siempre deja pasar uno, y solo uno");
    jobs::FrameBudget plenty(1000.0);
    check(plenty.spend() && plenty.spend() && plenty.spend() && plenty.spent() == 3, "con tiempo, todos");
    jobs::setWorkerCount(workers_before > 0 ? -1 : 0);
}

#include "GrassSpeciesTests.inc"

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);  // si algo falla, que se vea hasta donde llego
    if (const char* dump = std::getenv("CRAMION_DUMP_TEXTURES")) {
        dumpTextures(dump);
        return 0;
    }
    testJobs();
    testSnapshot();
    testGenerator();
    testErodeHeights();
    testFoliage();
    testGrassSpecies();
    testRealisticForest();
    testTreeSlots();
    testTreeImpostors();
    testRealisticTrees();
    testTools();
    testSaveLoad();
    testPhysics();
    testFootprints();
    testBuildings();
    testSettlements();
    testGrid();
    testHoles();
    testHeightBlend();
    testGround();
    testGroundLibrary();
    std::printf("\n%d comprobaciones, %d fallos\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
