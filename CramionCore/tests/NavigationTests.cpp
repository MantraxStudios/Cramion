// Pruebas de la navegacion (consola, sin GPU): la malla dentro del volumen,
// caminos que rodean un muro, regeneracion al moverlo (solo sus baldosas),
// modificadores, lo que no cuenta (triggers, dinamicos, agentes), agentes
// que llegan, el scripting y los ajustes. Devuelve 0 si todo va.

#include "CramionCore/ecs/SceneSerializer.h"
#include "CramionCore/ecs/World.h"
#include "CramionCore/navigation/Navigation.h"
#include "CramionCore/physics/PhysicsComponents.h"
#include "CramionCore/physics/PhysicsSystem.h"
#include "CramionCore/scripting/NativeApi.h"
#include "CramionCore/scripting/Scripting.h"
#include "CramionCore/terrain/Terrain.h"
#include "CramionCore/terrain/TerrainTools.h"

#include <nlohmann/json.hpp>

#include "TestTiming.h"  // limites de tiempo (mas margen con sanitizers o CRAMION_TESTS_TIME_SCALE)

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>

using namespace cramion;
using namespace cramion::navigation;
using core::Vec3;

namespace {

int failures = 0;
int checks = 0;

void check(bool condition, const char* what) {
    ++checks;
    std::printf("  %s %s\n", condition ? "OK   " : "FALLO", what);
    if (!condition) ++failures;
}

float pathLength(const std::vector<Vec3>& path) {
    float total = 0.0f;
    for (std::size_t i = 1; i < path.size(); ++i) total += core::length(path[i] - path[i - 1]);
    return total;
}

// Suelo de 60 x 60 (arriba en y = 0), muro en x = 0 de z -15 a 15 y un
// volumen de 40 x 40.
struct Level {
    ecs::World world;
    ecs::Entity floor;
    ecs::Entity wall;
    ecs::Entity volume;

    Level() {
        floor = world.create("Suelo");
        floor.setWorldPosition(Vec3{0.0f, -0.5f, 0.0f});
        floor.add<physics::BoxCollider>().size = Vec3{60.0f, 1.0f, 60.0f};
        wall = world.create("Muro");
        wall.setWorldPosition(Vec3{0.0f, 1.5f, 0.0f});
        wall.add<physics::BoxCollider>().size = Vec3{1.0f, 3.0f, 30.0f};
        volume = world.create("Volumen");
        volume.setWorldPosition(Vec3{0.0f, 2.0f, 0.0f});
        volume.add<NavMeshBounds>().size = Vec3{40.0f, 10.0f, 40.0f};
    }
};

NavigationSettings testSettings() {
    NavigationSettings s;
    s.cell_size = 0.25f;  // mas rapido que el valor por defecto
    s.cell_height = 0.1f;
    s.tile_size = 48;
    return s;
}

void testBuild() {
    std::printf("Malla y caminos\n");
    Level level;
    NavigationSystem nav;
    nav.setSettings(testSettings());
    const auto start = std::chrono::steady_clock::now();
    nav.waitForBuild(level.world);
    const float seconds = std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count();
    const NavStats stats = nav.stats();
    std::printf("  (%d baldosas, %d poligonos, %.0f KB en %.2f s)\n", stats.tiles, stats.polygons,
                static_cast<double>(stats.memory_bytes) / 1024.0, static_cast<double>(seconds));
    check(nav.ready() && stats.tiles > 0 && stats.polygons > 0, "genera la malla dentro del volumen");
    check(!nav.building(), "termina de generar");

    std::vector<Vec3> path;
    bool partial = true;
    const bool found = nav.findPath(Vec3{-8, 0, 0}, Vec3{8, 0, 0}, path, &partial);
    std::printf("  (camino de %zu puntos, %.1f m)\n", path.size(), static_cast<double>(pathLength(path)));
    check(found && !partial, "hay camino de un lado del muro al otro");
    check(pathLength(path) > 30.0f, "el camino rodea el muro (no lo atraviesa)");
    check(!nav.raycast(Vec3{-8, 0, 0}, Vec3{8, 0, 0}), "la linea recta choca con el muro");
    check(nav.raycast(Vec3{-8, 0, -18}, Vec3{8, 0, -18}), "la linea recta por fuera del muro llega");

    Vec3 p{};
    check(nav.projectPoint(Vec3{5, 1, 5}, p) && std::abs(p.y) < 0.3f, "proyecta un punto sobre el suelo");
    check(!nav.projectPoint(Vec3{25, 0, 0}, p), "fuera del volumen no hay malla");
    check(!nav.projectPoint(Vec3{0, 3, 0}, p, 0.3f), "encima del muro no hay malla (muy estrecho)");
    int inside = 0;
    for (int i = 0; i < 20; ++i) {
        if (nav.randomPoint(Vec3{-8, 0, 0}, 3.0f, p) && core::length(p - Vec3{-8, 0, 0}) < 3.5f) ++inside;
    }
    check(inside == 20, "puntos al azar dentro del radio");

    // --- Tiempo real: se mueve el muro (bajo el suelo) ---
    const int tiles_before = nav.stats().tiles;
    level.wall.setWorldPosition(Vec3{0.0f, -10.0f, 0.0f});
    nav.update(level.world, 0.016f, false);
    const int pending = nav.stats().pending_tiles;
    std::printf("  (al mover el muro: %d de %d baldosas pendientes)\n", pending, tiles_before);
    check(pending > 0 && pending < tiles_before, "mover un collider solo rehace sus baldosas");
    nav.waitForBuild(level.world);
    nav.findPath(Vec3{-8, 0, 0}, Vec3{8, 0, 0}, path);
    check(!path.empty() && pathLength(path) < 16.5f, "sin muro el camino va recto");

    // --- Modificadores ---
    ecs::Entity modifier = level.world.create("Zanja");
    modifier.setWorldPosition(Vec3{0.0f, 0.0f, 0.0f});
    NavModifier& mod = modifier.add<NavModifier>();
    mod.size = Vec3{2.0f, 4.0f, 50.0f};
    nav.waitForBuild(level.world);
    const bool blocked_found = nav.findPath(Vec3{-8, 0, 0}, Vec3{8, 0, 0}, path, &partial);
    check(!blocked_found || partial, "Bloquear corta la malla");
    modifier.get<NavModifier>().area = NavArea::Avoid;
    nav.waitForBuild(level.world);
    check(nav.findPath(Vec3{-8, 0, 0}, Vec3{8, 0, 0}, path, &partial) && !partial, "Evitar deja pasar");
    // Evitar en una zona rodeable: el camino da la vuelta.
    modifier.get<NavModifier>().size = Vec3{2.0f, 4.0f, 10.0f};
    nav.waitForBuild(level.world);
    nav.findPath(Vec3{-8, 0, 0}, Vec3{8, 0, 0}, path);
    check(pathLength(path) > 17.0f, "los caminos rodean las zonas de Evitar si pueden");
    level.world.destroy(modifier);
    nav.waitForBuild(level.world);
    nav.findPath(Vec3{-8, 0, 0}, Vec3{8, 0, 0}, path);
    check(pathLength(path) < 16.5f, "borrar el modificador lo quita");

    // --- Lo que no cuenta ---
    ecs::Entity trigger = level.world.create("Trigger");
    trigger.setWorldPosition(Vec3{0.0f, 1.5f, 0.0f});
    auto& tb = trigger.add<physics::BoxCollider>();
    tb.size = Vec3{1.0f, 3.0f, 50.0f};
    tb.material.is_trigger = true;
    ecs::Entity dynamic = level.world.create("Caja dinamica");
    dynamic.setWorldPosition(Vec3{0.0f, 1.5f, 0.0f});
    dynamic.add<physics::BoxCollider>().size = Vec3{1.0f, 3.0f, 50.0f};
    dynamic.add<physics::Rigidbody>();
    nav.waitForBuild(level.world);
    nav.findPath(Vec3{-8, 0, 0}, Vec3{8, 0, 0}, path);
    check(pathLength(path) < 16.5f, "los triggers y los Rigidbody dinamicos no cuentan");

    // --- El volumen: se encoge y la malla le sigue ---
    level.volume.get<NavMeshBounds>().size = Vec3{10.0f, 10.0f, 10.0f};
    nav.waitForBuild(level.world);
    check(!nav.projectPoint(Vec3{12, 0, 0}, p) && nav.projectPoint(Vec3{3, 0, 0}, p),
          "al cambiar el volumen la malla se ajusta");
    level.volume.setActive(false);
    nav.waitForBuild(level.world);
    check(!nav.ready(), "sin volumen no hay malla");
}

void testAgents() {
    std::printf("Agentes\n");
    Level level;
    NavigationSystem nav;
    nav.setSettings(testSettings());

    ecs::Entity agent = level.world.create("Agente");
    agent.setWorldPosition(Vec3{-8.0f, 0.0f, 0.0f});
    agent.add<NavAgent>().speed = 6.0f;
    // Su collider (y el de un hijo) no tallan la malla.
    agent.add<physics::CapsuleCollider>();
    ecs::Entity arma = level.world.create("Arma", agent);
    arma.add<physics::BoxCollider>().size = Vec3{3.0f, 3.0f, 3.0f};

    // Se pide antes de que exista la malla: arranca en cuanto este.
    check(nav.moveTo(agent, Vec3{8.0f, 0.0f, 0.0f}), "moveTo antes de tener malla se guarda");
    nav.waitForBuild(level.world);
    std::vector<Vec3> path;
    nav.findPath(Vec3{-8, 0, 2}, Vec3{-8, 0, -2}, path);
    check(pathLength(path) < 4.5f, "el agente no se talla a si mismo");

    float t = 0.0f;
    bool moved = false;
    while (t < 20.0f && (nav.isMoving(agent) || t < 0.1f)) {
        nav.update(level.world, 1.0f / 60.0f, true);
        t += 1.0f / 60.0f;
        if (!moved && nav.remainingDistance(agent) > 20.0f) moved = true;
    }
    const Vec3 end = agent.worldPosition();
    std::printf("  (llego a (%.2f, %.2f, %.2f) en %.1f s)\n", end.x, end.y, end.z, static_cast<double>(t));
    check(moved, "remainingDistance cuenta el rodeo del muro");
    check(core::length(end - Vec3{8, 0, 0}) < 0.6f, "llega al destino rodeando el muro");
    check(!nav.isMoving(agent), "al llegar deja de moverse");
    // Mira hacia donde iba (ultimo tramo: hacia -Z o +X).
    check(std::abs(agent.localEulerDegrees().y) > 1.0f, "gira hacia el movimiento");

    // Un objetivo fuera de la malla: va a lo mas cerca.
    nav.moveTo(agent, Vec3{8.0f, 0.0f, 19.0f});
    for (int i = 0; i < 600 && nav.isMoving(agent); ++i) nav.update(level.world, 1.0f / 60.0f, true);
    check(agent.worldPosition().z > 15.0f, "un destino en el borde se alcanza");

    // Dos agentes que se cruzan no se atraviesan (evitacion).
    ecs::Entity a = level.world.create("A");
    a.setWorldPosition(Vec3{-6.0f, 0.0f, -17.0f});
    a.add<NavAgent>();
    ecs::Entity b = level.world.create("B");
    b.setWorldPosition(Vec3{6.0f, 0.0f, -17.0f});
    b.add<NavAgent>();
    nav.moveTo(a, Vec3{6.0f, 0.0f, -17.0f});
    nav.moveTo(b, Vec3{-6.0f, 0.0f, -17.0f});
    float closest = 1e9f;
    for (int i = 0; i < 900; ++i) {
        nav.update(level.world, 1.0f / 60.0f, true);
        closest = std::min(closest, core::length(a.worldPosition() - b.worldPosition()));
    }
    std::printf("  (distancia minima entre agentes %.2f m)\n", static_cast<double>(closest));
    check(closest > 0.45f, "los agentes se esquivan");
    check(core::length(a.worldPosition() - Vec3{6, 0, -17}) < 1.0f &&
              core::length(b.worldPosition() - Vec3{-6, 0, -17}) < 1.0f,
          "y los dos llegan");

    // Teletransporte desde fuera (un script): sigue desde ahi.
    a.setWorldPosition(Vec3{-10.0f, 0.0f, 10.0f});
    nav.moveTo(a, Vec3{-10.0f, 0.0f, 5.0f});
    for (int i = 0; i < 600 && nav.isMoving(a); ++i) nav.update(level.world, 1.0f / 60.0f, true);
    check(core::length(a.worldPosition() - Vec3{-10, 0, 5}) < 0.6f, "tras moverlo a mano sigue desde alli");
}

void testRigidbodyAgent() {
    std::printf("Agente con Rigidbody\n");
    Level level;
    NavigationSystem nav;
    nav.setSettings(testSettings());
    physics::PhysicsSystem physics;
    nav.setPhysics(&physics);
    ecs::Entity agent = level.world.create("Fisico");
    agent.setWorldPosition(Vec3{-8.0f, 1.0f, 0.0f});
    auto& capsule = agent.add<physics::CapsuleCollider>();
    capsule.center = Vec3{0.0f, 0.0f, 0.0f};
    auto& rb = agent.add<physics::Rigidbody>();
    rb.lock_rotation_x = rb.lock_rotation_z = true;
    NavAgent& na = agent.add<NavAgent>();
    na.base_offset = 1.0f;  // pivote en el centro de la capsula
    physics.start(level.world);
    nav.waitForBuild(level.world);
    nav.moveTo(agent, Vec3{-8.0f, 0.0f, 10.0f});
    for (int i = 0; i < 900 && nav.isMoving(agent); ++i) {
        physics.update(level.world, 1.0f / 60.0f, true);
        nav.update(level.world, 1.0f / 60.0f, true);
    }
    const Vec3 p = agent.worldPosition();
    std::printf("  (en (%.2f, %.2f, %.2f))\n", p.x, p.y, p.z);
    check(std::abs(p.z - 10.0f) < 1.0f && std::abs(p.x + 8.0f) < 1.0f, "se mueve por velocidad y llega");
}

// La API de scripting (lo que usan los scripts de C++ y los Visual Scripts):
// entity().moveTo, entity.isMoving... y la tabla Navigation.
void testScripting() {
    std::printf("Scripting\n");
    using scripting::api::Value;
    using json = nlohmann::json;
    Level level;
    NavigationSystem nav;
    nav.setSettings(testSettings());
    nav.waitForBuild(level.world);
    ecs::Entity agent = level.world.create("Guardia");
    agent.setWorldPosition(Vec3{-8.0f, 0.0f, 0.0f});
    agent.add<NavAgent>().speed = 8.0f;

    scripting::ScriptSystem scripts;
    scripts.setNavigation(&nav);
    scripts.start(level.world);
    scripting::api::NativeApi& api = scripts.nativeApi();
    // Como un script de C++: el mismo JSON que el SDK.
    const auto bridge = [&](const json& request) { return json::parse(scripts.bridgeCall(request.dump())); };
    const auto vec = [](float x, float y, float z) { return json{{"$v", {x, y, z}}}; };
    const Value self = Value::entity(agent.handle());
    const json guard = api.toJson(self);

    // Lo que hacia el Start del script.
    const json moved = bridge({{"fn", "moveTo"}, {"self", guard}, {"args", json::array({vec(8, 0, 0)})}});
    check(moved["ok"] == true && moved["result"] == true, "entity().moveTo devuelve true");
    const bool moving = api.get("isMoving", self).truthy();
    const json path = bridge({{"fn", "Navigation.findPath"}, {"args", json::array({vec(-8, 0, 0), vec(8, 0, 0)})}});
    check(path["ok"] == true && path["result"].is_array() && path["result"].size() >= 3 &&
              path["result"][0].contains("$v"),
          "Navigation.findPath da los puntos de giro");
    const Value p = api.call("Navigation.projectPoint", {Value(Vec3{3.0f, 2.0f, 3.0f})});
    const bool projected = p.isVec3() && std::abs(p.asVec3().y) < 0.3f;
    const bool random_point = api.call("Navigation.randomPoint", {Value(Vec3{0.0f, 0.0f, -18.0f}), Value(2)}).isVec3();
    const bool ready = api.call("Navigation.isReady").truthy();
    check(projected && random_point && ready, "projectPoint, randomPoint e isReady");
    const Value ray = api.call("Navigation.raycast", {Value(Vec3{-8.0f, 0.0f, 0.0f}), Value(Vec3{8.0f, 0.0f, 0.0f})});
    check(ray.isArray() && ray.size() == 2 && !ray[0].truthy() && ray[1].isVec3() && ray[1].asVec3().x < 0.0f &&
              ray[1].asVec3().x > -3.0f,
          "Navigation.raycast contra el muro da [false, punto del choque]");

    // Lo que hacia su Update: mirar cuando llega.
    bool arrived = false;
    float remaining = -1.0f;
    for (int i = 0; i < 60 * 15; ++i) {
        nav.update(level.world, 1.0f / 60.0f, true);
        scripts.update(level.world, 1.0f / 60.0f);
        if (!arrived && !api.get("isMoving", self).truthy()) {
            arrived = true;
            remaining = static_cast<float>(api.get("remainingDistance", self).asNumber());
        }
    }
    check(moving && arrived, "entity.isMoving pasa a false al llegar");
    check(remaining >= 0.0f && remaining < 0.6f, "entity.remainingDistance al llegar");
    const json still = bridge({{"op", "get"}, {"fn", "isMoving"}, {"self", guard}});
    check(still["ok"] == true && still["result"] == false, "isMoving por el puente");
    std::printf("  (guardia en (%.2f, %.2f, %.2f))\n", agent.worldPosition().x, agent.worldPosition().y,
                agent.worldPosition().z);
    check(core::length(agent.worldPosition() - Vec3{8, 0, 0}) < 0.6f, "el script mueve al agente");
    scripts.stop();
}

void testSettingsAndScene() {
    std::printf("Ajustes y escena\n");
    NavigationSettings s;
    s.agent_radius = 0.6f;
    s.max_slope = 30.0f;
    s.tile_size = 32;
    s.runtime_generation = false;
    const std::filesystem::path file = std::filesystem::temp_directory_path() / "cramion_nav_settings.json";
    check(saveNavigationSettings(file, s), "guarda Navigation.json");
    NavigationSettings loaded;
    check(loadNavigationSettings(file, loaded) && loaded.agent_radius == 0.6f && loaded.max_slope == 30.0f &&
              loaded.tile_size == 32 && !loaded.runtime_generation,
          "y lo vuelve a leer");
    std::filesystem::remove(file);

    registerNavigationComponents();
    ecs::World world;
    ecs::Entity e = world.create("Zona");
    e.add<NavMeshBounds>().size = Vec3{12.0f, 3.0f, 7.0f};
    e.add<NavModifier>().area = NavArea::Avoid;
    e.add<NavAgent>().speed = 7.5f;
    ecs::World copy;
    ecs::deserializeWorld(copy, ecs::serializeWorld(world));
    const ecs::Entity c = copy.findByName("Zona");
    check(c.valid() && c.has<NavMeshBounds>() && c.get<NavMeshBounds>().size.x == 12.0f &&
              c.get<NavModifier>().area == NavArea::Avoid && c.get<NavAgent>().speed == 7.5f,
          "los componentes se guardan en la escena");
}

// Rendimiento con los ajustes por defecto: 400 x 400 m con 3000 cajas.
void testPerformance() {
    std::printf("Rendimiento\n");
    ecs::World world;
    ecs::Entity floor = world.create("Suelo");
    floor.setWorldPosition(Vec3{0.0f, -0.5f, 0.0f});
    floor.add<physics::BoxCollider>().size = Vec3{400.0f, 1.0f, 400.0f};
    ecs::Entity volume = world.create("Volumen");
    volume.setWorldPosition(Vec3{0.0f, 4.0f, 0.0f});
    volume.add<NavMeshBounds>().size = Vec3{400.0f, 12.0f, 400.0f};
    std::uint32_t seed = 12345;
    const auto rnd = [&]() {
        seed = seed * 1664525u + 1013904223u;
        return static_cast<float>(seed >> 8) / static_cast<float>(1u << 24);
    };
    ecs::Entity last;
    for (int i = 0; i < 3000; ++i) {
        last = world.create("Caja");
        last.setWorldPosition(Vec3{rnd() * 380.0f - 190.0f, 1.0f, rnd() * 380.0f - 190.0f});
        last.setLocalEulerDegrees(Vec3{0.0f, rnd() * 360.0f, 0.0f});
        last.add<physics::BoxCollider>().size = Vec3{0.5f + rnd() * 3.0f, 2.0f, 0.5f + rnd() * 3.0f};
    }
    NavigationSystem nav;
    auto start = std::chrono::steady_clock::now();
    nav.waitForBuild(world, 120.0f);
    const float full = std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count();
    const NavStats stats = nav.stats();
    std::printf("  (malla completa: %d baldosas, %d poligonos, %.1f MB en %.2f s)\n", stats.tiles, stats.polygons,
                static_cast<double>(stats.memory_bytes) / (1024.0 * 1024.0), static_cast<double>(full));
    check(stats.tiles > 100 && full < 60.0 * testing::timeScale(), "genera 400 x 400 m con 3000 obstaculos");

    // Un frame del editor sin cambios: solo mira firmas.
    start = std::chrono::steady_clock::now();
    nav.update(world, 0.016f, false);
    const float idle_ms = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - start).count();

    // Mover una caja: el frame que lo nota solo marca sus baldosas (se rehacen en otros hilos).
    // Hasta 3 veces (la caja va y vuelve) y cuentan los mejores tiempos (como bestOfMs de
    // TestTiming.h): una pausa del sistema justo en ese frame (PC cargado, la CI) no hace fallar
    // la prueba; un frame caro de verdad lo es todas las veces. Sin carga basta la primera. Las
    // baldosas marcadas cuentan en todas.
    float frame_ms = 0.0f, moved = 0.0f;
    int pending = 0;
    for (int i = 0; i < 3; ++i) {
        last.setWorldPosition(last.worldPosition() + Vec3{i % 2 == 0 ? 2.0f : -2.0f, 0.0f, 0.0f});
        start = std::chrono::steady_clock::now();
        nav.update(world, 0.016f, false);
        const float f = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - start).count();
        pending = std::max(pending, nav.stats().pending_tiles);
        nav.waitForBuild(world);
        const float m = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - start).count();
        frame_ms = i == 0 ? f : std::min(frame_ms, f);
        moved = i == 0 ? m : std::min(moved, m);
        if (frame_ms < testing::budgetMs(16.0) && moved < testing::budgetMs(500.0)) break;
    }
    std::printf("  (frame sin cambios %.2f ms; mover una caja: frame %.2f ms, %d baldosas, lista en %.0f ms)\n",
                static_cast<double>(idle_ms), static_cast<double>(frame_ms), pending, static_cast<double>(moved));
    check(pending <= 6 && moved < testing::budgetMs(500.0), "mover un obstaculo se actualiza al momento");
    check(frame_ms < testing::budgetMs(16.0), "sin parar el frame del editor");
}

}  // namespace

// Terreno con un agujero: la malla no pasa por encima del vacio (y se rehace
// al abrirlo, como la colision).
void testTerrainHoles() {
    std::printf("Terreno con agujeros\n");
    ecs::World world;
    terrain::registerTerrainComponents();
    ecs::Entity e = world.create("Terreno");
    e.setWorldPosition(Vec3{-20.0f, 0.0f, -20.0f});
    terrain::Terrain& t = e.add<terrain::Terrain>();
    t.size = 40.0f;
    t.height = 10.0f;
    auto data = std::make_shared<terrain::TerrainData>();
    data->create(81, 32, 0.0f);  // celdas de 0.5 m, suelo en y = 0
    data->commitCollision();
    ecs::Entity volume = world.create("Volumen");
    volume.setWorldPosition(Vec3{0.0f, 2.0f, 0.0f});
    volume.add<NavMeshBounds>().size = Vec3{36.0f, 10.0f, 36.0f};
    NavigationSystem nav;
    nav.setSettings(testSettings());
    nav.setTerrainProvider([&](ecs::Entity entity) -> std::shared_ptr<const terrain::TerrainData> {
        return entity.has<terrain::Terrain>() ? data : nullptr;
    });
    nav.waitForBuild(world);
    Vec3 p{};
    check(nav.projectPoint(Vec3{0.0f, 0.0f, 0.0f}, p, 1.0f) && std::abs(p.y) < 0.3f, "sin agujero: malla en el centro");
    check(terrain::paintHoles(*data, t, e.worldPosition(), 0.0f, 0.0f, 5.0f, true) > 0, "un agujero de 5 m");
    data->commitCollision();
    nav.waitForBuild(world);
    // Detour da el punto mas cercano de los poligonos cuya caja toca la de la
    // busqueda: puede ser uno del borde del agujero (a unos 5 m), nunca uno del
    // centro.
    const bool projected = nav.projectPoint(Vec3{0.0f, 0.0f, 0.0f}, p, 1.0f);
    const float from_center = projected ? std::sqrt(p.x * p.x + p.z * p.z) : 99.0f;
    if (projected) std::printf("        (lo mas cercano, a %.2f m del centro)\n", from_center);
    check(from_center > 4.0f, "con el agujero, nada de malla en el centro");
    check(nav.projectPoint(Vec3{12.0f, 0.0f, 12.0f}, p, 1.0f), "al lado sigue habiendo malla");
    std::vector<Vec3> path;
    check(nav.findPath(Vec3{-12.0f, 0.0f, 0.0f}, Vec3{12.0f, 0.0f, 0.0f}, path) && pathLength(path) > 24.5f,
          "el camino rodea el agujero");
}

int main() {
    testBuild();
    testAgents();
    testRigidbodyAgent();
    testScripting();
    testSettingsAndScene();
    testPerformance();
    testTerrainHoles();
    std::printf("\n%d comprobaciones, %d fallos\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
