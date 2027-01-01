// Banco del World Partition (consola, sin GPU) con una escena de verdad: lo que
// tarda en empezar y lo que cuesta cada frame con el jugador quieto, andando,
// corriendo y saltando a otra punta del mapa. Y comprueba que lo que esta cargado
// es lo que toca: todo lo que esta a su radio dentro, lo que pasa del margen
// fuera, y que al parar vuelve cada objeto como estaba.
//
//   cramion_partition_bench <escena.crscene> [--frames N] [--cvar nombre=valor]...
//
// No escribe nada en el proyecto (las celdas que van a disco, a %TEMP%).

#include <CramionCore/audio/Audio.h>
#include <CramionCore/cinematics/Cinematics.h>
#include <CramionCore/cvar/CVar.h>
#include <CramionCore/ecs/Components.h>
#include <CramionCore/ecs/Prefab.h>
#include <CramionCore/ecs/SceneSerializer.h>
#include <CramionCore/ecs/World.h>
#include <CramionCore/fire/Fire.h>
#include <CramionCore/fluid/Fluid.h>
#include <CramionCore/foliage/Foliage.h>
#include <CramionCore/navigation/Navigation.h>
#include <CramionCore/physics/PhysicsComponents.h>
#include <CramionCore/scripting/Scripting.h>
#include <CramionCore/terrain/Terrain.h>
#include <CramionCore/ui/UI.h>
#include <CramionCore/vfx/VisualEffect.h>
#include <CramionCore/video/VideoPlayer.h>
#include <CramionCore/voxel/Voxel.h>
#include <CramionCore/water/Water.h>
#include <CramionCore/world/WorldPartition.h>
#include <CramionCore/xr/XrRig.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

using namespace cramion;
using core::Vec3;

namespace {

double nowMs() {
    using namespace std::chrono;
    return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

std::vector<entt::entity> sourcesOf(ecs::World& world) {
    std::vector<entt::entity> out;
    for (const entt::entity h : world.registry().view<worldpart::StreamingSource>()) {
        const ecs::Entity e = world.wrap(h);
        if (e.get<worldpart::StreamingSource>().enabled && e.activeInHierarchy()) out.push_back(h);
    }
    return out;
}

// Celdas que deberian estar cargadas y no lo estan, y al reves (sin contar las
// dependencias ni las capas: solo las celdas sin capas).
std::pair<int, int> wrongCells(ecs::World& world, const worldpart::WorldPartitionSystem& wp, const Vec3& viewer) {
    std::vector<std::pair<Vec3, float>> sources;
    for (const entt::entity h : sourcesOf(world)) {
        sources.emplace_back(world.wrap(h).worldPosition(), world.wrap(h).get<worldpart::StreamingSource>().range_scale);
    }
    if (sources.empty()) sources.emplace_back(viewer, 1.0f);
    int missing = 0, extra = 0;
    for (const worldpart::CellInfo& cell : wp.cellInfos()) {
        if (!cell.layers.empty()) continue;
        float gap = 1e30f;
        for (const auto& [p, scale] : sources) {
            const ecs::DVec3 at = world.absolute(p);
            const double size = cell.cell_size;
            const double dx = std::max({cell.coord.x * size - at.x, at.x - (cell.coord.x + 1) * size, 0.0});
            const double dz = std::max({cell.coord.z * size - at.z, at.z - (cell.coord.z + 1) * size, 0.0});
            const double distance = std::sqrt(dx * dx + dz * dz);
            gap = std::min(gap, static_cast<float>(distance) -
                                    worldpart::WorldPartitionSystem::gridLoadRange(wp.settings(), cell.grid) * scale);
        }
        // (Un metro de tolerancia: no se mira otra vez hasta moverse eso.)
        if (gap < -1.5f && !cell.loaded) ++missing;
        if (gap > wp.settings().unload_margin + 1.5f && cell.loaded && cell.entities > 0) ++extra;
    }
    return {missing, extra};
}

std::vector<std::string> rootTexts(ecs::World& world) {
    std::vector<std::string> out;
    out.reserve(world.roots().size());
    for (const entt::entity h : world.roots()) out.push_back(ecs::serializeEntity(world, world.wrap(h)));
    std::sort(out.begin(), out.end());
    return out;
}

}  // namespace

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::string scene;
    int frames = 600;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--frames" && i + 1 < argc) {
            frames = std::max(1, std::atoi(argv[++i]));
        } else if (arg == "--cvar" && i + 1 < argc) {
            const std::string pair = argv[++i];
            const std::size_t eq = pair.find('=');
            std::string error;
            if (eq == std::string::npos ||
                !cvar::Registry::instance().set(pair.substr(0, eq), pair.substr(eq + 1), &error, true)) {
                std::printf("--cvar %s: %s\n", pair.c_str(), error.c_str());
                return 2;
            }
        } else {
            scene = arg;
        }
    }
    if (scene.empty()) {
        std::printf("cramion_partition_bench <escena.crscene> [--frames N] [--cvar nombre=valor]...\n");
        return 2;
    }

    ecs::registerPrefabComponents();
    physics::registerPhysicsComponents();
    cinema::registerCinematicComponents();
    terrain::registerTerrainComponents();
    water::registerWaterComponents();
    foliage::registerFoliageComponents();
    fire::registerFireComponents();
    fluid::registerFluidComponents();
    navigation::registerNavigationComponents();
    voxel::registerVoxelComponents();
    audio::registerAudioComponents();
    video::registerVideoComponents();
    scripting::registerScriptComponents();
    ui::registerUiComponents();
    xr::registerXrComponents();
    vfx::registerVfxComponents();
    worldpart::registerWorldPartitionComponents();

    ecs::World world;
    std::string error;
    double t = nowMs();
    if (!ecs::loadScene(world, scene, &error)) {
        std::printf("No se pudo abrir %s: %s\n", scene.c_str(), error.c_str());
        return 1;
    }
    const std::size_t entities = world.entityCount();
    std::printf("Escena: %zu entidades (%zu raices) en %.0f ms\n", entities, world.roots().size(), nowMs() - t);
    const std::vector<std::string> before = rootTexts(world);

    worldpart::WorldPartitionSystem wp;
    const Vec3 viewer{};
    t = nowMs();
    wp.begin(world, viewer);
    std::printf("Empezar: %.0f ms; %d celdas, %d cargadas, %d objetos fuera, %.1f MB en memoria\n", nowMs() - t,
                wp.stats().cells, wp.stats().loaded_cells, wp.stats().unloaded_entities,
                static_cast<double>(wp.stats().stored_bytes) / (1024.0 * 1024.0));

    bool good = true;
    const auto run = [&](const char* name, int count, const Vec3& step) {
        std::vector<double> ms;
        ms.reserve(static_cast<std::size_t>(count));
        const int loads = wp.stats().loads, unloads = wp.stats().unloads;
        for (int i = 0; i < count; ++i) {
            for (const entt::entity h : sourcesOf(world)) {
                ecs::Entity e = world.wrap(h);
                e.setWorldPosition(e.worldPosition() + step);
            }
            const double start = nowMs();
            wp.update(world, viewer);
            ms.push_back(nowMs() - start);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));  // (las lecturas van en otros hilos)
        }
        double sum = 0.0;
        for (const double x : ms) sum += x;
        std::sort(ms.begin(), ms.end());
        const auto at = [&](double p) { return ms[static_cast<std::size_t>(p * static_cast<double>(ms.size() - 1))]; };
        std::printf("%-28s media %6.3f  p50 %6.3f  p90 %6.3f  p99 %6.3f  max %6.3f ms  (%d celdas entran, %d salen)\n", name,
                    sum / static_cast<double>(ms.size()), at(0.5), at(0.9), at(0.99), ms.back(), wp.stats().loads - loads,
                    wp.stats().unloads - unloads);
    };
    const auto verify = [&](const char* when) {
        for (int i = 0; i < 2000; ++i) {
            wp.update(world, viewer);
            if (wp.stats().loading_cells == 0 && i > 60) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        const auto [missing, extra] = wrongCells(world, wp, viewer);
        if (missing + extra > 0) good = false;
        std::printf("  %s %s: %d celdas de menos, %d de mas\n", missing + extra == 0 ? "OK   " : "FALLO", when, missing, extra);
    };

    run("Quieto al empezar", frames, Vec3{});
    verify("quieto");
    run("Quieto", frames, Vec3{});
    run("Andando (2 m/s)", frames, Vec3{0.033f, 0.0f, 0.0f});
    run("Corriendo (15 m/s)", frames, Vec3{0.25f, 0.0f, 0.0f});
    verify("corriendo");
    run("Muy deprisa (120 m/s)", frames, Vec3{1.4f, 0.0f, 1.4f});
    verify("muy deprisa");
    run("Un salto de 3 km", 1, Vec3{-3000.0f, 0.0f, 0.0f});
    run("  y los frames siguientes", frames / 2, Vec3{});
    verify("tras el salto");
    run("Quieto otra vez", frames, Vec3{});

    // Al parar, el mundo entero: cada objeto como estaba (las fuentes se han movido).
    std::vector<std::string> moved;
    for (const entt::entity h : sourcesOf(world)) moved.push_back(ecs::serializeEntity(world, world.wrap(h)));
    t = nowMs();
    wp.end(world, true);
    std::printf("Parar: %.0f ms\n", nowMs() - t);
    const std::vector<std::string> after = rootTexts(world);
    std::vector<std::string> different;
    std::set_symmetric_difference(before.begin(), before.end(), after.begin(), after.end(), std::back_inserter(different));
    const bool same = world.entityCount() == entities && different.size() <= 2 * moved.size();
    if (!same) good = false;
    std::printf("  %s todo vuelve: %zu entidades (antes %zu), %zu raices distintas (%zu fuentes movidas)\n",
                same ? "OK   " : "FALLO", world.entityCount(), entities, different.size() / 2, moved.size());
    return good ? 0 : 1;
}
