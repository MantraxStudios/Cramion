// Pruebas del World Partition (consola, sin GPU): descargar lo lejano al
// empezar, cargar y descargar al mover la fuente con su presupuesto por frame,
// los objetos creados en Play, el mismo UUID al volver, restaurar todo al
// parar y lo que tarda un frame con muchos objetos. Fase 1: varias rejillas,
// Data Layers, dependencias entre celdas, lo que se guarda con la escena y
// las celdas en disco con rejillas y capas (y las de antes). Regiones
// cargadas en el editor: radio de la camara, celdas fijadas, borrado por
// trozos, guardar lo descargado, Play que hereda y el mundo rehecho con una
// instantanea. Devuelve 0 si todo va.

#include "CramionCore/cvar/CVar.h"
#include "CramionCore/ecs/Components.h"
#include "CramionCore/ecs/SceneSerializer.h"
#include "CramionCore/ecs/World.h"
#include "CramionCore/world/WorldPartition.h"

#include "TestTiming.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>

using namespace cramion;
using core::Vec3;

namespace {

int failures = 0;
int checks = 0;

void check(bool condition, const char* what) {
    ++checks;
    std::printf("  %s %s\n", condition ? "OK   " : "FALLO", what);
    if (!condition) ++failures;
}

ecs::Entity prop(ecs::World& world, const std::string& name, float x, float z) {
    ecs::Entity e = world.create(name);
    e.setWorldPosition(Vec3{x, 0.0f, z});
    e.add<ecs::MeshRenderer>();
    return e;
}

// Una fila de objetos cada 100 m en X (celdas de 100 m: uno por celda).
ecs::World& row(ecs::World& world, int count) {
    for (int i = 0; i < count; ++i) prop(world, "Roca" + std::to_string(i), 50.0f + 100.0f * static_cast<float>(i), 50.0f);
    return world;
}

// Unos frames hasta que no quede nada leyendose de disco (otro hilo).
void settle(worldpart::WorldPartitionSystem& wp, ecs::World& world) {
    for (int i = 0; i < 3; ++i) wp.update(world, Vec3{});
    for (int i = 0; i < 400 && wp.stats().loading_cells > 0; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        wp.update(world, Vec3{});
    }
    for (int i = 0; i < 3; ++i) wp.update(world, Vec3{});
}

// Frames (con pausas cortas: hay lecturas y escrituras en otros hilos) hasta
// que se cumpla `done` (como mucho ~1 s).
template <typename Fn>
bool until(worldpart::WorldPartitionSystem& wp, ecs::World& world, Fn&& done) {
    for (int i = 0; i < 500; ++i) {
        wp.update(world, Vec3{});
        if (done()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return false;
}

// Un objeto con PartitionObject (rejilla y/o capas).
ecs::Entity placed(ecs::World& world, const std::string& name, float x, float z, const std::string& grid,
                   const std::string& layers) {
    ecs::Entity e = prop(world, name, x, z);
    auto& po = e.add<worldpart::PartitionObject>();
    po.grid = grid;
    po.data_layers = layers;
    return e;
}

ecs::Entity partition(ecs::World& world, int loads, int unloads) {
    ecs::Entity e = world.create("World Partition");
    auto& wp = e.add<worldpart::WorldPartition>();
    wp.cell_size = 100.0f;
    wp.load_range = 150.0f;
    wp.unload_margin = 50.0f;
    wp.loads_per_frame = loads;
    wp.unloads_per_frame = unloads;
    return e;
}

}  // namespace

int main() {
    worldpart::registerWorldPartitionComponents();
    // (Casi todas miran lo que va a disco; la memoria tiene la suya.)
    cvar::Registry::instance().set("wp.MemoryCacheMB", "0");

    std::printf("Al empezar\n");
    {
        ecs::World world;
        partition(world, 64, 64);
        row(world, 10);
        ecs::Entity player = world.create("Jugador");
        player.add<worldpart::StreamingSource>();
        player.setWorldPosition(Vec3{50.0f, 0.0f, 50.0f});
        Uuid roca9{};
        world.forEachDepthFirst([&](ecs::Entity e) {
            if (e.name() == "Roca9") roca9 = e.uuid();
        });
        const std::size_t before = world.entityCount();

        worldpart::WorldPartitionSystem wp;
        wp.begin(world, Vec3{});
        check(wp.active(), "activo con un WorldPartition");
        check(wp.stats().streamed_entities == 10, "10 objetos que se pueden descargar (no el jugador ni el WP)");
        // Fuente en x=50: celdas 0 y 1 a menos de 150 m (la 1 empieza en 100).
        check(wp.cellLoaded({0, 0}) && wp.cellLoaded({1, 0}), "las celdas cerca del jugador, cargadas");
        check(!wp.cellLoaded({5, 0}) && !wp.cellLoaded({9, 0}), "las lejanas, descargadas");
        check(!world.find(roca9).valid(), "la roca lejana ya no esta en el mundo");

        std::printf("Mover la fuente\n");
        player.setWorldPosition(Vec3{950.0f, 0.0f, 50.0f});
        settle(wp, world);
        check(wp.cellLoaded({9, 0}), "la celda del jugador se carga al llegar");
        check(world.find(roca9).valid(), "la roca vuelve con el mismo UUID");
        check(!wp.cellLoaded({0, 0}), "la celda de donde salio se descarga");

        std::printf("Creado en Play\n");
        ecs::Entity spawned = prop(world, "Disparo", 950.0f, 50.0f);
        const Uuid spawned_uuid = spawned.uuid();
        for (int i = 0; i < 12; ++i) wp.update(world, Vec3{});  // un repaso cada 10 frames
        player.setWorldPosition(Vec3{50.0f, 0.0f, 50.0f});
        settle(wp, world);
        check(!world.find(spawned_uuid).valid(), "lo creado en Play tambien se descarga");

        std::printf("Al parar\n");
        wp.end(world, true);
        check(world.entityCount() == before + 1, "todo vuelve (y lo creado en Play)");
        check(world.find(roca9).valid() && world.find(spawned_uuid).valid(), "con sus UUID");
    }

    std::printf("Muchos objetos de golpe\n");
    {
        // Lo que sale al empezar se guarda en varios hilos y se borra de una pasada: al
        // volver, cada objeto (con sus hijos y componentes) tiene que ser el mismo.
        ecs::World world;
        partition(world, 64, 64);
        std::vector<Uuid> ids;
        for (int i = 0; i < 600; ++i) {
            const auto at = static_cast<float>(i);
            ecs::Entity e = prop(world, "Cosa" + std::to_string(i), 400.0f + at * 7.0f, 50.0f + 30.0f * std::sin(at));
            e.setWorldPosition(Vec3{400.0f + at * 7.0f, at * 0.01f, 50.0f + 30.0f * std::sin(at)});
            for (int k = 0; k < i % 4; ++k) {
                ecs::Entity child = world.create("Hijo \"" + std::to_string(k) + "\" ni\xC3\xB1o", e);
                child.setLocalPosition(Vec3{static_cast<float>(k), at, -1.0f});
                if (k == 1) child.add<ecs::MeshRenderer>();
            }
            ids.push_back(e.uuid());
        }
        std::vector<std::string> texts;
        for (const Uuid& id : ids) texts.push_back(ecs::serializeEntity(world, world.find(id)));
        const std::size_t before = world.entityCount();
        worldpart::WorldPartitionSystem wp;
        wp.begin(world, Vec3{});
        check(wp.stats().unloaded_entities > 500 && !world.find(ids.back()).valid(), "se descargan cientos al empezar");
        wp.end(world, true);
        bool same = world.entityCount() == before;
        for (std::size_t i = 0; same && i < ids.size(); ++i) {
            same = world.find(ids[i]).valid() && ecs::serializeEntity(world, world.find(ids[i])) == texts[i];
        }
        check(same, "y vuelven todos iguales, con sus hijos");
    }
    {
        // World::destroyRoots: los que son raices, con sus hijos; el resto, en su orden.
        ecs::World world;
        std::vector<ecs::Entity> all;
        for (int i = 0; i < 50; ++i) {
            all.push_back(world.create("R" + std::to_string(i)));
            world.create("H" + std::to_string(i), all.back());
        }
        const ecs::Entity child = world.findByName("H7");
        const Uuid gone = all[10].uuid(), gone_child = world.findByName("H10").uuid();
        std::vector<entt::entity> leaving;
        for (int i = 0; i < 50; i += 5) leaving.push_back(all[static_cast<std::size_t>(i)].handle());
        leaving.push_back(child.handle());  // no es raiz: se queda
        const std::uint64_t version = world.structureVersion();
        world.destroyRoots(leaving);
        bool order = world.roots().size() == 40;
        for (std::size_t i = 0, r = 0; order && i < 50; ++i) {
            if (i % 5 != 0) order = world.roots()[r++] == all[i].handle();
        }
        check(order && world.entityCount() == 80 && world.structureVersion() != version, "destroyRoots quita las raices y sus hijos");
        check(!world.find(gone).valid() && !world.find(gone_child).valid() && child.valid(), "sin sus UUID, y lo que no es raiz se queda");
    }

    std::printf("Presupuesto por frame\n");
    {
        ecs::World world;
        partition(world, 1, 2);
        row(world, 10);
        ecs::Entity player = world.create("Jugador");
        player.add<worldpart::StreamingSource>().range_scale = 100.0f;  // todo a la vista
        worldpart::WorldPartitionSystem wp;
        wp.begin(world, Vec3{});
        check(wp.stats().loaded_cells == 10, "todo cargado con la fuente que lo ve todo");
        player.get<worldpart::StreamingSource>().range_scale = 0.01f;
        player.setWorldPosition(Vec3{-5000.0f, 0.0f, 0.0f});
        wp.update(world, Vec3{});
        check(wp.stats().loaded_cells == 8, "2 descargas por frame como mucho");
        for (int i = 0; i < 10; ++i) wp.update(world, Vec3{});
        check(wp.stats().loaded_cells == 0, "y al rato, todas");
        player.get<worldpart::StreamingSource>().range_scale = 100.0f;
        wp.update(world, Vec3{});
        check(wp.stats().loaded_cells + wp.stats().loading_cells == 1, "1 carga por frame como mucho");
        wp.end(world, true);
    }

    std::printf("Celdas descargadas en disco\n");
    {
        namespace fs = std::filesystem;
        const fs::path cache = fs::temp_directory_path() / "cramion_wp_cache_test";
        std::error_code ec;
        fs::remove_all(cache, ec);
        ecs::World world;
        partition(world, 64, 64);
        row(world, 10);
        ecs::Entity player = world.create("Jugador");
        player.add<worldpart::StreamingSource>();
        player.setWorldPosition(Vec3{50.0f, 0.0f, 50.0f});
        Uuid roca9{};
        world.forEachDepthFirst([&](ecs::Entity e) {
            if (e.name() == "Roca9") roca9 = e.uuid();
        });
        worldpart::WorldPartitionSystem wp;
        wp.setCacheFolder(cache);
        wp.begin(world, Vec3{});
        // La escritura va en el hilo de IO (wp.AsyncCells): unos frames.
        for (int i = 0; i < 400 && wp.stats().writes_in_flight > 0; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            wp.update(world, Vec3{});
        }
        wp.update(world, Vec3{});
        check(wp.stats().disk_bytes > 0 && wp.stats().stored_bytes == 0, "lo descargado va a disco, no a memoria");
        player.setWorldPosition(Vec3{950.0f, 0.0f, 50.0f});
        bool back = false;
        for (int i = 0; i < 400 && !back; ++i) {
            wp.update(world, Vec3{});
            back = world.find(roca9).valid();
            if (!back) std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        check(back, "se lee en otro hilo y vuelve con el mismo UUID");
        wp.end(world, true);
        check(world.entityCount() == 10 + 2, "al parar, todo de vuelta");
        check(!fs::exists(cache) || fs::is_empty(cache), "la cache de la sesion se borra");
        fs::remove_all(cache, ec);
    }

    std::printf("Lo que cabe, en memoria\n");
    {
        namespace fs = std::filesystem;
        const fs::path cache = fs::temp_directory_path() / "cramion_wp_memoria";
        std::error_code ec;
        fs::remove_all(cache, ec);
        cvar::Registry::instance().set("wp.MemoryCacheMB", "1");
        ecs::World world;
        partition(world, 64, 64);
        row(world, 10);
        ecs::Entity player = world.create("Jugador");
        player.add<worldpart::StreamingSource>();
        player.setWorldPosition(Vec3{50.0f, 0.0f, 50.0f});
        const Uuid roca9 = world.findByName("Roca9").uuid();
        worldpart::WorldPartitionSystem wp;
        wp.setCacheFolder(cache);
        wp.begin(world, Vec3{});
        check(wp.stats().unloaded_entities > 0 && !world.find(roca9).valid() && wp.stats().stored_bytes > 0 &&
                  wp.stats().writes_in_flight == 0 && !fs::exists(cache),
              "al empezar no se escribe ningun archivo");
        player.setWorldPosition(Vec3{950.0f, 0.0f, 50.0f});
        check(until(wp, world, [&] { return world.find(roca9).valid(); }), "vuelve con el mismo UUID");
        check(until(wp, world, [&] { return !world.findByName("Roca0").valid(); }) && !fs::exists(cache),
              "y lo que se queda atras, tambien a memoria");
        // Sin sitio: a disco, como siempre.
        cvar::Registry::instance().set("wp.MemoryCacheMB", "0");
        player.setWorldPosition(Vec3{50.0f, 0.0f, 50.0f});
        check(until(wp, world, [&] { return !world.find(roca9).valid() && wp.stats().disk_bytes > 0; }),
              "sin sitio, a disco");
        check(until(wp, world, [&] { return wp.stats().writes_in_flight == 0 && wp.stats().loading_cells == 0; }),
              "y las escrituras terminan");
        // Quieto: nada que hacer, y las cuentas siguen siendo las de verdad.
        for (int i = 0; i < 25; ++i) wp.update(world, Vec3{});
        int there = 0;
        for (const worldpart::CellInfo& cell : wp.cellInfos()) there += cell.loaded ? 1 : 0;
        check(wp.stats().loaded_cells == there, "quieto, las cuentas cuadran");
        // Una raiz creada lejos en Play se guarda con su celda, aunque nadie se mueva.
        const Uuid nueva = prop(world, "Nueva", 950.0f, 50.0f).uuid();
        check(until(wp, world, [&] { return !world.find(nueva).valid() && wp.stats().loading_cells == 0; }),
              "lo creado lejos en Play sale aunque la fuente este quieta");
        wp.end(world, true);
        check(world.entityCount() == 11 + 2 && world.find(nueva).valid(), "al parar, todo de vuelta");
        fs::remove_all(cache, ec);
    }

    std::printf("Celdas en disco de la escena (mundos grandes)\n");
    {
        namespace fs = std::filesystem;
        const fs::path folder = fs::temp_directory_path() / "cramion_wp_scene_test";
        std::error_code ec;
        fs::remove_all(folder, ec);
        fs::create_directories(folder, ec);
        const fs::path scene = folder / "Mundo.crscene";
        {
            ecs::World editor;
            row(editor, 10);
            check(worldpart::WorldPartitionSystem::writeExternalCells(editor, 100.0f, scene) == 10, "una celda por archivo (10)");
            check(fs::exists(worldpart::WorldPartitionSystem::cellsFolder(scene) / "cell_9_0.crcell"), "en Mundo.cells/");
            ecs::World reopened;
            check(worldpart::WorldPartitionSystem::loadExternalCells(reopened, scene) == 10, "el editor las vuelve a leer todas");
        }
        // El juego: la escena sin esos objetos; solo se leen los cercanos.
        ecs::World world;
        partition(world, 64, 64);
        ecs::Entity player = world.create("Jugador");
        player.add<worldpart::StreamingSource>();
        player.setWorldPosition(Vec3{50.0f, 0.0f, 50.0f});
        worldpart::WorldPartitionSystem wp;
        wp.setCacheFolder(folder / "cache");
        wp.setSceneFile(scene, false);
        wp.begin(world, Vec3{});
        check(wp.stats().external_cells == 10, "las 10 celdas registradas sin leerlas");
        check(world.entityCount() >= 2 + 2 && world.entityCount() <= 3 + 2 && !world.findByName("Roca9").valid(),
              "al empezar, solo las cercanas en el mundo");
        player.setWorldPosition(Vec3{950.0f, 0.0f, 50.0f});
        for (int i = 0; i < 400 && !wp.cellLoaded({9, 0}); ++i) {
            wp.update(world, Vec3{});
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        check(wp.cellLoaded({9, 0}) && world.findByName("Roca9").valid(), "al llegar, la celda se lee de disco");
        wp.end(world, true);
        check(world.entityCount() == 10 + 2, "al parar, las 10");
        worldpart::WorldPartitionSystem::removeExternalCells(scene);
        check(!worldpart::WorldPartitionSystem::hasExternalCells(scene), "y se borran al apagarlo");
        fs::remove_all(folder, ec);
    }

    std::printf("Muchos objetos\n");
    {
        ecs::World world;
        partition(world, 4, 4);
        for (int i = 0; i < 20000; ++i) {
            ecs::Entity e = prop(world, "Arbol", static_cast<float>(i % 200) * 20.0f, static_cast<float>(i / 200) * 20.0f);
            world.create("Hoja", e);  // un hijo: antes se recorria cada frame
        }
        ecs::Entity player = world.create("Jugador");
        player.add<worldpart::StreamingSource>();
        worldpart::WorldPartitionSystem wp;
        wp.begin(world, Vec3{});
        // 100 frames, la mejor de 3 tandas (TestTiming.h: una pausa del sistema
        // no cuenta; con sanitizers el limite va multiplicado).
        const double budget = testing::budgetMs(2.0);
        const auto hundredFrames = [&]() {
            const auto t0 = std::chrono::steady_clock::now();
            for (int i = 0; i < 100; ++i) wp.update(world, Vec3{});
            return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / 100.0;
        };
        const double ms = testing::bestOfMs(3, budget, hundredFrames);
        std::printf("  frame sin moverse: %.3f ms (20000 raices con un hijo)\n", ms);
        check(ms < budget, "un frame quieto cuesta menos de 2 ms");
        // Todo cargado (lo caro: antes cada frame miraba cada objeto y su hijo).
        player.get<worldpart::StreamingSource>().range_scale = 100.0f;
        // Leer y parsear va en otros hilos (wp.AsyncCells): con pausas cortas.
        // (Con sanitizers leer y parsear va varias veces mas lento: mas vueltas.)
        const int tries = static_cast<int>(4000.0 * testing::timeScale());
        for (int i = 0; i < tries && wp.stats().loaded_cells < wp.stats().cells; ++i) {
            wp.update(world, Vec3{});
            if (wp.stats().loading_cells > 0) std::this_thread::sleep_for(std::chrono::microseconds(500));
        }
        check(wp.stats().loaded_cells == wp.stats().cells, "todo cargado al ampliar la distancia");
        const double loaded_ms = testing::bestOfMs(3, budget, hundredFrames);
        std::printf("  frame con las 20000 cargadas: %.3f ms\n", loaded_ms);
        check(loaded_ms < budget, "con todo cargado, menos de 2 ms");
        wp.end(world, true);
        check(world.entityCount() == 40000 + 2, "todo vuelve al parar");
    }

    std::printf("Varias rejillas\n");
    {
        ecs::World world;
        auto& settings = partition(world, 64, 64).get<worldpart::WorldPartition>();
        worldpart::PartitionGrid big;
        big.name = "Grandes";
        big.cell_size = 400.0f;
        big.load_range = 2000.0f;
        big.tag = "Edificio";
        settings.grids.push_back(big);
        ecs::Entity torre = prop(world, "Torre", 1050.0f, 50.0f);
        torre.setTag("Edificio");
        placed(world, "Faro", 1550.0f, 50.0f, "Grandes", "");
        placed(world, "Boya", 1150.0f, 50.0f, "NoExiste", "");  // rejilla que no hay: la principal
        prop(world, "Roca", 1050.0f, 50.0f);
        ecs::Entity player = world.create("Jugador");
        player.add<worldpart::StreamingSource>();
        player.setWorldPosition(Vec3{50.0f, 0.0f, 50.0f});
        check(worldpart::WorldPartitionSystem::gridOf(settings, torre) == 1, "la etiqueta lleva a su rejilla");
        check(worldpart::WorldPartitionSystem::gridOf(settings, world.findByName("Faro")) == 1, "el PartitionObject pide la suya");
        check(worldpart::WorldPartitionSystem::gridOf(settings, world.findByName("Boya")) == 0, "una rejilla que no existe: la principal");
        worldpart::WorldPartitionSystem wp;
        wp.begin(world, Vec3{});
        // Torre: celda 2 de 400 m (800..1200), a 750 m; Faro: celda 3, a 1150 m.
        check(world.findByName("Torre").valid() && world.findByName("Faro").valid(), "lo grande se queda (2 km de carga)");
        check(wp.cellLoaded(1, {2, 0}) && wp.cellLoaded(1, {3, 0}), "sus celdas de 400 m, cargadas");
        check(!world.findByName("Roca").valid() && !world.findByName("Boya").valid() && !wp.cellLoaded({10, 0}),
              "lo pequeno al mismo sitio, descargado (150 m)");
        bool sizes = true;
        for (const worldpart::CellInfo& c : wp.cellInfos()) sizes = sizes && c.cell_size == (c.grid == 1 ? 400.0f : 100.0f);
        check(sizes, "cada celda con el tamano de su rejilla");
        player.setWorldPosition(Vec3{-3000.0f, 0.0f, 50.0f});
        check(until(wp, world, [&] { return !world.findByName("Torre").valid() && !world.findByName("Faro").valid(); }),
              "lejos de todo, lo grande tambien sale");
        player.setWorldPosition(Vec3{1050.0f, 0.0f, 50.0f});
        check(until(wp, world, [&] { return world.findByName("Roca").valid() && world.findByName("Torre").valid(); }),
              "y vuelve todo al llegar");
        wp.end(world, true);
        check(world.entityCount() == 4 + 2, "al parar, las 4 y el resto");
    }

    std::printf("Rejilla por tamano\n");
    {
        using WPS = worldpart::WorldPartitionSystem;
        ecs::World world;
        auto& settings = partition(world, 64, 64).get<worldpart::WorldPartition>();  // principal: 100 m
        worldpart::PartitionGrid big;
        big.name = "Grandes";
        big.cell_size = 400.0f;
        big.load_range = 2000.0f;
        worldpart::PartitionGrid detail;
        detail.name = "Detalle";
        detail.cell_size = 25.0f;
        detail.load_range = 60.0f;
        worldpart::PartitionGrid trees;
        trees.name = "Arboles";
        trees.cell_size = 50.0f;
        trees.tag = "Arbol";
        settings.grids = {big, detail, trees};
        check(WPS::gridForSize(settings, 10.0f) == 2, "10 m: la de celda mas pequena en la que cabe (Detalle, 25 m)");
        check(WPS::gridForSize(settings, 30.0f) == 0, "30 m: la principal (100 m); la de etiqueta no cuenta");
        check(WPS::gridForSize(settings, 150.0f) == 1, "150 m: Grandes (400 m)");
        check(WPS::gridForSize(settings, 1000.0f) == 1, "no cabe en ninguna: la de celda mas grande");
        settings.auto_grid_ratio = 2.0f;
        check(WPS::gridForSize(settings, 60.0f) == 1, "con margen 2, 60 m necesita 120 m: Grandes");
        settings.auto_grid_ratio = 1.0f;

        // El tamano de una raiz: cajas de 1 m (las mallas de la prueba) en mundo.
        const WPS::LocalBounds unit = [](const ecs::Entity& e, Vec3& lo, Vec3& hi) {
            if (!e.has<ecs::MeshRenderer>()) return false;
            lo = Vec3{-0.5f, -0.5f, -0.5f};
            hi = Vec3{0.5f, 0.5f, 0.5f};
            return true;
        };
        ecs::Entity castle = prop(world, "Castillo", 1050.0f, 50.0f);
        castle.setLocalScale(Vec3{150.0f, 20.0f, 80.0f});
        ecs::Entity wall = world.create("Muralla");
        wall.setWorldPosition(Vec3{3050.0f, 0.0f, 50.0f});
        prop(world, "Tramo A", 3000.0f, 50.0f).setParent(wall, true);
        prop(world, "Tramo B", 3040.0f, 50.0f).setParent(wall, true);
        ecs::Entity hidden = prop(world, "Tramo oculto", 3500.0f, 50.0f);
        hidden.setParent(wall, true);
        hidden.setActive(false);
        ecs::Entity pebble = prop(world, "Guijarro", 1050.0f, 50.0f);
        check(std::fabs(WPS::measureRoot(castle, unit) - 150.0f) < 0.01f, "una malla escalada: 150 m (el lado mayor en XZ)");
        check(std::fabs(WPS::measureRoot(wall, unit) - 41.0f) < 0.01f, "dos hijos a 40 m: 41 m (el inactivo no cuenta)");
        check(std::fabs(WPS::measureRoot(pebble, unit) - 1.0f) < 0.01f && WPS::measureRoot(world.create("Vacio"), unit) == 0.0f,
              "un guijarro, 1 m; sin mallas, 0");

        // Sin auto_grid, lo medido no cuenta (como antes).
        castle.add<worldpart::PartitionObject>().size = WPS::measureRoot(castle, unit);
        pebble.add<worldpart::PartitionObject>().size = WPS::measureRoot(pebble, unit);
        check(WPS::gridOf(settings, castle) == 0, "rejilla por tamano apagada: la principal");
        worldpart::WorldPartition before = settings;
        settings.auto_grid = true;
        worldpart::WorldPartitionSystem probe;
        probe.refreshSettings(before);
        check(!probe.sameLayout(settings), "encender la rejilla por tamano cambia las celdas (sameLayout)");
        check(WPS::gridOf(settings, castle) == 1 && WPS::gridOf(settings, pebble) == 2, "encendida: el castillo a Grandes, el guijarro a Detalle");
        ecs::Entity tree = prop(world, "Roble", 1050.0f, 50.0f);
        tree.setTag("Arbol");
        tree.add<worldpart::PartitionObject>().size = 300.0f;
        ecs::Entity asked = placed(world, "Torre pedida", 1050.0f, 50.0f, "Detalle", "");
        asked.get<worldpart::PartitionObject>().size = 300.0f;
        check(WPS::gridOf(settings, tree) == 3 && WPS::gridOf(settings, asked) == 2, "la etiqueta y la rejilla pedida mandan");

        // Se guarda con la escena; una escena de antes, sin los campos, igual que siempre.
        const std::string text = ecs::serializeWorld(world);
        ecs::World copy;
        check(ecs::deserializeWorld(copy, text), "la escena se lee");
        bool saved = false;
        for (const entt::entity h : copy.registry().view<worldpart::WorldPartition>()) {
            const auto& s = copy.registry().get<worldpart::WorldPartition>(h);
            saved = s.auto_grid && s.auto_grid_ratio == 1.0f;
        }
        const ecs::Entity castle_copy = copy.findByName("Castillo");
        check(saved && castle_copy.valid() && castle_copy.get<worldpart::PartitionObject>().size == 150.0f,
              "auto_grid y el tamano medido se guardan");
        // Sin "auto_grid", "auto_grid_ratio" ni "size" (y sin dejar comas sueltas).
        std::string old_text = text;
        for (const char* key : {"\"auto_grid\"", "\"auto_grid_ratio\"", "\"size\""}) {
            for (std::size_t at = old_text.find(key); at != std::string::npos; at = old_text.find(key)) {
                const std::size_t end = old_text.find_first_of(",}", at);
                if (end == std::string::npos) break;
                if (old_text[end] == ',') {
                    old_text.erase(at, end + 1 - at);
                    continue;
                }
                const std::size_t comma = old_text.find_last_not_of(" \t\r\n", at - 1);
                if (comma != std::string::npos && old_text[comma] == ',') {
                    old_text.erase(comma, end - comma);
                } else {
                    old_text.erase(at, end - at);
                }
            }
        }
        ecs::World old_world;
        bool defaults = ecs::deserializeWorld(old_world, old_text);
        for (const entt::entity h : old_world.registry().view<worldpart::WorldPartition>()) {
            defaults = defaults && !old_world.registry().get<worldpart::WorldPartition>(h).auto_grid;
        }
        const ecs::Entity old_castle = old_world.findByName("Castillo");
        check(defaults && old_castle.valid() && old_castle.get<worldpart::PartitionObject>().size == 0.0f,
              "sin los campos (escena de antes): apagada y sin medir");

        // En el juego: el castillo (Grandes, 2 km) se queda; el guijarro (Detalle, 60 m), fuera.
        ecs::Entity player = world.create("Jugador");
        player.add<worldpart::StreamingSource>();
        player.setWorldPosition(Vec3{50.0f, 0.0f, 50.0f});
        worldpart::WorldPartitionSystem wp;
        wp.begin(world, Vec3{});
        check(world.findByName("Castillo").valid() && !world.findByName("Guijarro").valid(),
              "lo grande se carga de lejos y lo pequeno solo cerca");
        player.setWorldPosition(Vec3{1050.0f, 0.0f, 50.0f});
        check(until(wp, world, [&] { return world.findByName("Guijarro").valid(); }), "y el guijarro vuelve al llegar");
        wp.end(world, true);
    }

    std::printf("Data Layers\n");
    {
        check(worldpart::WorldPartitionSystem::canonicalLayers(" Ruinas ,Noche,,Ruinas") == "Noche,Ruinas",
              "capas ordenadas, sin espacios ni repetidas");
        ecs::World world;
        auto& settings = partition(world, 64, 64).get<worldpart::WorldPartition>();
        worldpart::DataLayer noche;
        noche.name = "Noche";
        noche.active = false;
        worldpart::DataLayer ruinas;
        ruinas.name = "Ruinas";
        settings.data_layers = {noche, ruinas};
        placed(world, "Farola", 50.0f, 50.0f, "", "Noche");
        placed(world, "Columna", 60.0f, 50.0f, "", "Ruinas");
        placed(world, "Mixto", 70.0f, 50.0f, "", "Ruinas, Noche");
        prop(world, "Roca", 80.0f, 50.0f);
        ecs::Entity luz = world.create("Luz");  // sin malla, pero en una capa
        luz.setWorldPosition(Vec3{40.0f, 3.0f, 50.0f});
        luz.add<ecs::Light>();
        luz.add<worldpart::PartitionObject>().data_layers = "Noche";
        ecs::Entity solo = world.create("Sin malla");
        solo.add<ecs::Light>();
        check(worldpart::WorldPartitionSystem::streamable(luz) && !worldpart::WorldPartitionSystem::streamable(solo),
              "con capa se descarga aunque no tenga malla (sin ella, no)");
        ecs::Entity player = world.create("Jugador");
        player.add<worldpart::StreamingSource>();
        player.setWorldPosition(Vec3{50.0f, 0.0f, 50.0f});
        const std::size_t before = world.entityCount();
        worldpart::WorldPartitionSystem wp;
        wp.begin(world, Vec3{});
        check(!world.findByName("Farola").valid() && !world.findByName("Mixto").valid() && !world.findByName("Luz").valid(),
              "la capa apagada al empezar no se carga (aunque este cerca)");
        check(world.findByName("Columna").valid() && world.findByName("Roca").valid(), "lo de la capa activa y lo sin capa, si");
        bool mixed = false;
        for (const worldpart::CellInfo& c : wp.cellInfos()) mixed = mixed || c.layers == "Noche,Ruinas";
        check(mixed && wp.stats().cells == 4, "una celda por cada juego de capas en el mismo sitio");
        wp.setDataLayerActive("Noche", true);
        check(until(wp, world, [&] { return world.findByName("Farola").valid() && world.findByName("Mixto").valid(); }),
              "encender la capa la carga");
        wp.setDataLayerActive("Ruinas", false);
        check(until(wp, world, [&] { return !world.findByName("Columna").valid() && !world.findByName("Mixto").valid(); }),
              "apagar otra la descarga (y lo que esta en las dos)");
        check(world.findByName("Farola").valid() && world.findByName("Roca").valid(), "lo demas se queda");
        check(!wp.dataLayerActive("Ruinas") && wp.dataLayerActive("Noche") && wp.dataLayerActive("SinDeclarar"),
              "estado de las capas (sin declarar = activa)");
        wp.end(world, true);
        check(world.entityCount() == before, "al parar, todo de vuelta");
        // setDataLayerActive antes de empezar: vale al empezar.
        worldpart::WorldPartitionSystem early;
        early.setDataLayerActive("Ruinas", false);
        early.begin(world, Vec3{});
        check(!world.findByName("Columna").valid() && !world.findByName("Farola").valid(),
              "lo tocado antes de begin se aplica (y lo del componente)");
        early.end(world, true);
        check(world.entityCount() == before && early.dataLayerActive("Ruinas"), "end lo olvida");
    }

    std::printf("Dependencias entre celdas\n");
    {
        ecs::World world;
        auto& settings = partition(world, 64, 64).get<worldpart::WorldPartition>();
        worldpart::CellDependency dep;
        dep.x = 0;
        dep.z = 0;
        dep.load_x = 20;
        dep.load_z = 0;
        settings.dependencies.push_back(dep);
        prop(world, "Fachada", 50.0f, 50.0f);
        prop(world, "Interior", 2050.0f, 50.0f);  // celda 20, a 2 km
        prop(world, "Lejos", 1050.0f, 50.0f);
        ecs::Entity player = world.create("Jugador");
        player.add<worldpart::StreamingSource>();
        player.setWorldPosition(Vec3{50.0f, 0.0f, 50.0f});
        worldpart::WorldPartitionSystem wp;
        wp.begin(world, Vec3{});
        check(world.findByName("Interior").valid() && wp.cellLoaded({20, 0}), "la celda 0 carga la 20 (aunque este lejos)");
        check(!world.findByName("Lejos").valid(), "lo que no pide nadie, lejos, fuera");
        player.setWorldPosition(Vec3{-5000.0f, 0.0f, 50.0f});
        check(until(wp, world, [&] { return !world.findByName("Fachada").valid() && !world.findByName("Interior").valid(); }),
              "al irse, las dos salen");
        player.setWorldPosition(Vec3{50.0f, 0.0f, 50.0f});
        check(until(wp, world, [&] { return world.findByName("Fachada").valid() && world.findByName("Interior").valid(); }),
              "al volver, las dos entran");
        wp.end(world, true);
        // En bucle (0 -> 20 -> 0) y con una rejilla que no existe: no se cuelga.
        worldpart::CellDependency back;
        back.x = 20;
        back.load_x = 0;
        settings.dependencies.push_back(back);
        worldpart::CellDependency broken;
        broken.grid = "NoExiste";
        settings.dependencies.push_back(broken);
        worldpart::WorldPartitionSystem loop;
        loop.begin(world, Vec3{});
        for (int i = 0; i < 20; ++i) loop.update(world, Vec3{});
        check(world.findByName("Interior").valid() && !world.findByName("Lejos").valid(), "dependencias en bucle: sin colgarse");
        loop.end(world, true);
    }

    std::printf("Se guarda con la escena\n");
    {
        ecs::World world;
        ecs::Entity e = world.create("World Partition");
        auto& settings = e.add<worldpart::WorldPartition>();
        worldpart::PartitionGrid g;
        g.name = "Grandes";
        g.cell_size = 512.0f;
        g.load_range = 3000.0f;
        g.tag = "Edificio";
        settings.grids.push_back(g);
        worldpart::DataLayer l;
        l.name = "Noche";
        l.active = false;
        l.editor_visible = false;
        settings.data_layers.push_back(l);
        worldpart::CellDependency d;
        d.grid = "Grandes";
        d.x = 1;
        d.z = -2;
        d.load_x = 7;
        d.load_z = 8;
        settings.dependencies.push_back(d);
        placed(world, "Farola", 10.0f, 10.0f, "Grandes", "Noche");
        ecs::World copy;
        std::string error;
        check(ecs::deserializeWorld(copy, ecs::serializeWorld(world), &error), "escena guardada y leida");
        const ecs::Entity ce = copy.findByName("World Partition");
        const worldpart::WorldPartition* cw = ce.valid() ? ce.tryGet<worldpart::WorldPartition>() : nullptr;
        check(cw != nullptr && cw->grids.size() == 1 && cw->grids[0].name == "Grandes" && cw->grids[0].cell_size == 512.0f &&
                  cw->grids[0].load_range == 3000.0f && cw->grids[0].tag == "Edificio",
              "las rejillas");
        check(cw != nullptr && cw->data_layers.size() == 1 && cw->data_layers[0].name == "Noche" && !cw->data_layers[0].active &&
                  !cw->data_layers[0].editor_visible,
              "las Data Layers");
        check(cw != nullptr && cw->dependencies.size() == 1 && cw->dependencies[0].grid == "Grandes" &&
                  cw->dependencies[0].x == 1 && cw->dependencies[0].z == -2 && cw->dependencies[0].load_x == 7 &&
                  cw->dependencies[0].load_z == 8,
              "las dependencias");
        const ecs::Entity cf = copy.findByName("Farola");
        const worldpart::PartitionObject* cpo = cf.valid() ? cf.tryGet<worldpart::PartitionObject>() : nullptr;
        check(cpo != nullptr && cpo->grid == "Grandes" && cpo->data_layers == "Noche", "el PartitionObject del objeto");
        // Una escena de antes (sin las listas): una rejilla, sin capas.
        ecs::World old;
        ecs::Entity oe = old.create("World Partition");
        check(ecs::componentFromJson(old, oe, "WorldPartition", R"({"cell_size": 64.0, "load_range": 200.0, "enabled": true})"),
              "un WorldPartition de antes se lee");
        const worldpart::WorldPartition* ow = oe.tryGet<worldpart::WorldPartition>();
        check(ow != nullptr && ow->cell_size == 64.0f && ow->grids.empty() && ow->data_layers.empty() && ow->dependencies.empty(),
              "y queda como antes (sin rejillas, capas ni dependencias)");
    }

    std::printf("Celdas en disco con rejillas y capas\n");
    {
        namespace fs = std::filesystem;
        const fs::path folder = fs::temp_directory_path() / "cramion_wp_layers_test";
        std::error_code ec;
        fs::remove_all(folder, ec);
        fs::create_directories(folder, ec);
        const fs::path scene = folder / "Mundo.crscene";
        worldpart::WorldPartition settings;
        settings.cell_size = 100.0f;
        settings.load_range = 150.0f;
        settings.unload_margin = 50.0f;
        settings.loads_per_frame = 64;
        settings.unloads_per_frame = 64;
        worldpart::PartitionGrid big;
        big.name = "Grandes";
        big.cell_size = 400.0f;
        big.load_range = 2000.0f;
        big.tag = "Edificio";
        settings.grids.push_back(big);
        worldpart::DataLayer noche;
        noche.name = "Noche";
        noche.active = false;
        settings.data_layers.push_back(noche);
        {
            ecs::World editor;
            prop(editor, "Roca", 50.0f, 50.0f);
            prop(editor, "Torre", 1050.0f, 50.0f).setTag("Edificio");
            placed(editor, "Farola", 60.0f, 50.0f, "", "Noche");
            check(worldpart::WorldPartitionSystem::writeExternalCells(editor, settings, scene) == 3,
                  "3 celdas: principal, la de la capa y la de la otra rejilla");
            const fs::path cells = worldpart::WorldPartitionSystem::cellsFolder(scene);
            int files = 0;
            for (const auto& entry : fs::directory_iterator(cells, ec)) files += entry.path().extension() == ".crcell" ? 1 : 0;
            check(files == 3 && fs::exists(cells / "cell_0_0.crcell"), "la principal sin capas con el nombre de siempre");
            ecs::World reopened;
            check(worldpart::WorldPartitionSystem::loadExternalCells(reopened, scene) == 3, "el editor las lee todas");
            // Una celda de antes (version 2, sin rejilla ni capas): la principal.
            ecs::World tmp;
            const std::string text = ecs::serializeEntity(tmp, prop(tmp, "Vieja", 550.0f, 50.0f));
            std::ofstream out(cells / "cell_5_0.crcell", std::ios::binary);
            out << "#CramionCell 2 1 0 0 0\n" << text << '\n';
        }
        ecs::World world;
        world.create("World Partition").add<worldpart::WorldPartition>() = settings;
        ecs::Entity player = world.create("Jugador");
        player.add<worldpart::StreamingSource>();
        player.setWorldPosition(Vec3{50.0f, 0.0f, 50.0f});
        worldpart::WorldPartitionSystem wp;
        wp.setCacheFolder(folder / "cache");
        wp.setSceneFile(scene, false);
        wp.begin(world, Vec3{});
        check(wp.stats().external_cells == 4, "las 4 celdas registradas (tambien la de antes)");
        check(world.findByName("Roca").valid() && world.findByName("Torre").valid(), "cerca: la principal y la grande");
        check(!world.findByName("Farola").valid() && !world.findByName("Vieja").valid(), "la capa apagada y lo lejano, no");
        wp.setDataLayerActive("Noche", true);
        check(until(wp, world, [&] { return world.findByName("Farola").valid(); }), "al encender la capa se lee de disco");
        player.setWorldPosition(Vec3{550.0f, 0.0f, 50.0f});
        check(until(wp, world, [&] { return world.findByName("Vieja").valid(); }), "la celda de antes se lee como la principal");
        wp.end(world, true);
        check(world.entityCount() == 4 + 2, "al parar, las 4");
        fs::remove_all(folder, ec);
    }

    std::printf("UUID repetidos\n");
    {
        ecs::World world;
        ecs::Entity a = prop(world, "Roca", 10.0f, 10.0f);
        world.create("Hijo", a);
        const Uuid id = a.uuid();
        const std::string saved = ecs::serializeEntity(world, a);
        const std::size_t before = world.entityCount();
        // Recrear lo guardado con el original aun vivo: no se duplica.
        const ecs::Entity again = ecs::restoreEntities(world, saved);
        check(!again.valid() && world.entityCount() == before, "restaurar un UUID que ya esta: no se crea otra copia");
        check(world.find(id) == a, "y el original sigue encontrandose por su UUID");
        // Lo mismo parseado en otro hilo.
        auto parsed = ecs::parseEntities(saved);
        check(parsed != nullptr, "parsear en otro hilo (sin mundo)");
        check(parsed && !ecs::restoreParsedEntities(world, *parsed).valid() && world.entityCount() == before,
              "tampoco desde lo parseado");
        // Borrar el original y recrear: vuelve con el mismo UUID y su hijo.
        world.destroy(a);
        const ecs::Entity back = parsed ? ecs::restoreParsedEntities(world, *parsed) : ecs::Entity{};
        check(back.valid() && back.uuid() == id && world.find(id) == back && back.children().size() == 1,
              "borrado y recreado: mismo UUID, con su hijo");
        // Destruir otra entidad no toca el mapa de UUID del resto.
        ecs::Entity other = world.create("Otro");
        world.destroy(other);
        check(world.find(id) == back, "destruir otra entidad no toca el mapa de UUID ajeno");
    }

    std::printf("Regiones cargadas en el editor\n");
    {
        namespace fs = std::filesystem;
        const fs::path folder = fs::temp_directory_path() / "cramion_wp_regions_test";
        std::error_code ec;
        fs::remove_all(folder, ec);
        fs::create_directories(folder, ec);
        const fs::path scene = folder / "Mundo.crscene";
        worldpart::WorldPartition settings;
        settings.cell_size = 100.0f;
        settings.unload_margin = 50.0f;
        settings.loads_per_frame = 64;
        settings.unloads_per_frame = 64;
        settings.external_cells = true;
        {
            ecs::World editor;
            row(editor, 10);
            check(worldpart::WorldPartitionSystem::writeExternalCells(editor, settings, scene) == 10, "10 celdas en disco");
        }
        ecs::World world;
        world.create("World Partition").add<worldpart::WorldPartition>() = settings;
        worldpart::WorldPartitionSystem wp;
        wp.setCacheFolder(folder / "cache");
        wp.setSceneFile(scene, false);
        worldpart::WorldPartitionSystem::EditorRegions regions;
        regions.radius = 120.0f;
        wp.setEditorRegions(regions);
        const Vec3 near_cam{50.0f, 0.0f, 50.0f};
        wp.beginEditor(world, near_cam);
        check(wp.active() && wp.editorMode(), "modo editor con celdas en disco");
        check(wp.stats().external_cells == 10 && !world.findByName("Roca0").valid(), "al abrir no se lee nada (sin congelar)");
        const auto pump = [&](const Vec3& cam, const auto& done) {
            for (int i = 0; i < 500; ++i) {
                wp.update(world, cam);
                if (done()) return true;
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
            return false;
        };
        check(pump(near_cam, [&] { return world.findByName("Roca0").valid() && world.findByName("Roca1").valid(); }) &&
                  !world.findByName("Roca5").valid(),
              "solo las celdas a su radio de la camara");
        wp.setCellPinned(0, worldpart::CellCoord{8, 0}, true);
        check(pump(near_cam, [&] { return world.findByName("Roca8").valid(); }), "una celda fijada se carga aunque este lejos");
        // Editar y alejarse: se descarga (borrada por trozos) con lo editado.
        ecs::Entity roca0 = world.findByName("Roca0");
        const Uuid id0 = roca0.uuid();
        roca0.setWorldPosition(Vec3{60.0f, 0.0f, 50.0f});
        const Vec3 far_cam{550.0f, 0.0f, 50.0f};
        check(pump(far_cam, [&] { return !world.find(id0).valid(); }), "al alejarse la camara se descarga (sin UUID ya)");
        check(pump(far_cam, [&] { return wp.pendingDestroys() == 0; }), "y se acaba de borrar en unos frames");
        check(world.findByName("Roca8").valid(), "la fijada sigue cargada");
        // Guardar: lo descargado (y editado) tambien va a disco.
        check(wp.saveCells(world, settings, scene) == 10, "guardar escribe las 10 celdas (cargadas y descargadas)");
        {
            ecs::World reopened;
            worldpart::WorldPartitionSystem::loadExternalCells(reopened, scene);
            const ecs::Entity back = reopened.find(id0);
            check(back.valid() && std::abs(back.worldPosition().x - 60.0f) < 0.01f, "lo editado y descargado se guardo");
        }
        // Play: el World Partition del juego toma las descargadas sin leerlas.
        wp.settle(world);
        {
            ecs::World play;
            play.create("World Partition").add<worldpart::WorldPartition>() = settings;
            ecs::Entity player = play.create("Jugador");
            player.add<worldpart::StreamingSource>();
            player.setWorldPosition(Vec3{950.0f, 0.0f, 50.0f});
            worldpart::WorldPartitionSystem game;
            game.setCacheFolder(folder / "cache_play");
            game.setSceneFile(scene, true);
            game.inheritUnloadedFrom(&wp);
            game.begin(play, Vec3{});
            check(play.findByName("Roca9").valid() && !play.findByName("Roca0").valid(),
                  "Play: la celda del jugador viene de lo descargado en el editor");
            game.end(play, false);
        }
        check(wp.stats().loaded_cells >= 1 && !world.find(id0).valid(), "el editor sigue igual despues de Play");
        // El mundo se rehace con una instantanea de antes de cargar una celda
        // (parar Play, volver de una pestana): la celda vuelve de su archivo.
        const std::uint64_t epoch = wp.loadEpoch();
        const std::string snapshot = ecs::serializeWorld(world);
        wp.setCellPinned(0, worldpart::CellCoord{2, 0}, true);
        check(pump(far_cam, [&] { return world.findByName("Roca2").valid(); }), "otra celda fijada se carga");
        ecs::deserializeWorld(world, snapshot);
        check(!world.findByName("Roca2").valid() && wp.worldRebuilt(world), "la instantanea no la tiene");
        wp.recoverAfterRebuild(world, epoch);
        check(pump(far_cam, [&] { return world.findByName("Roca2").valid(); }) && world.findByName("Roca8").valid(),
              "vuelve de su archivo y lo de la instantanea se queda");
        // Apagar las regiones: todo de vuelta al mundo.
        wp.end(world, true);
        check(world.find(id0).valid() && world.entityCount() == 10 + 1, "al apagarlas, la escena entera (y con su UUID)");
        fs::remove_all(folder, ec);
    }

    std::printf("\n%d de %d comprobaciones bien\n", checks - failures, checks);
    return failures == 0 ? 0 : 1;
}
