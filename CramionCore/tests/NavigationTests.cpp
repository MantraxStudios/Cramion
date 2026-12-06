// Pruebas de la navegacion (consola, sin GPU): la malla dentro del volumen,
// caminos que rodean un muro, regeneracion al moverlo (solo sus baldosas),
// modificadores, lo que no cuenta (triggers, dinamicos, agentes), agentes
// que llegan, el scripting y los ajustes. 3.0: malla horneada (.crnav),
// enlaces (NavMeshLink), areas con coste y tipos de agente. Devuelve 0 si
// todo va.

#include "CramionCore/cvar/CVar.h"
#include "CramionCore/ecs/SceneSerializer.h"
#include "CramionCore/ecs/World.h"
#include "CramionCore/navigation/NavMeshFile.h"
#include "CramionCore/navigation/Navigation.h"
#include "CramionCore/physics/PhysicsComponents.h"
#include "CramionCore/physics/PhysicsSystem.h"
#include "CramionCore/scripting/NativeApi.h"
#include "CramionCore/scripting/Scripting.h"
#include "CramionCore/scripting/VisualScript.h"
#include "CramionCore/terrain/Terrain.h"
#include "CramionCore/terrain/TerrainTools.h"

#include <nlohmann/json.hpp>

#include "TestTiming.h"  // limites de tiempo (mas margen con sanitizers o CRAMION_TESTS_TIME_SCALE)

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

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

// --- 3.0 -------------------------------------------------------------------------

// Los mismos puntos (con tolerancia).
bool samePath(const std::vector<Vec3>& a, const std::vector<Vec3>& b) {
    if (a.empty() || a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (core::length(a[i] - b[i]) > 1e-3f) return false;
    }
    return true;
}

std::vector<char> readBytes(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    return std::vector<char>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void writeBytes(const std::filesystem::path& file, const std::vector<char>& bytes) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

// Sin muro (suelo de 60 x 60 y volumen de 40 x 40).
struct OpenLevel {
    ecs::World world;
    ecs::Entity floor;
    ecs::Entity volume;

    OpenLevel() {
        floor = world.create("Suelo");
        floor.setWorldPosition(Vec3{0.0f, -0.5f, 0.0f});
        floor.add<physics::BoxCollider>().size = Vec3{60.0f, 1.0f, 60.0f};
        volume = world.create("Volumen");
        volume.setWorldPosition(Vec3{0.0f, 2.0f, 0.0f});
        volume.add<NavMeshBounds>().size = Vec3{40.0f, 10.0f, 40.0f};
    }
};

// Dos plataformas separadas por un hueco de 4 m (x de -2 a 2).
struct GapLevel {
    ecs::World world;

    GapLevel() {
        for (const float x : {-11.0f, 11.0f}) {
            ecs::Entity p = world.create("Plataforma");
            p.setWorldPosition(Vec3{x, -0.5f, 0.0f});
            p.add<physics::BoxCollider>().size = Vec3{18.0f, 1.0f, 40.0f};
        }
        ecs::Entity volume = world.create("Volumen");
        volume.setWorldPosition(Vec3{0.0f, 2.0f, 0.0f});
        volume.add<NavMeshBounds>().size = Vec3{40.0f, 10.0f, 40.0f};
    }

    // Un salto de (-3, 0, z) a (3, 0, z).
    ecs::Entity addLink(float z) {
        ecs::Entity link = world.create("Salto");
        link.setWorldPosition(Vec3{0.0f, 0.0f, z});
        NavMeshLink& l = link.add<NavMeshLink>();
        l.start = Vec3{-3.0f, 0.0f, 0.0f};
        l.end = Vec3{3.0f, 0.0f, 0.0f};
        return link;
    }
};

NavigationSettings giantSettings() {
    NavigationSettings s = testSettings();
    NavAgentType giant;
    giant.name = "Gigante";
    giant.radius = 1.2f;
    giant.height = 3.0f;
    s.agent_types.push_back(giant);
    return s;
}

void testBake() {
    std::printf("Malla horneada (.crnav)\n");
    const std::filesystem::path file = std::filesystem::temp_directory_path() / "cramion_nav_test.crnav";
    const std::filesystem::path broken = std::filesystem::temp_directory_path() / "cramion_nav_test_roto.crnav";
    std::filesystem::remove(file);
    check(navMeshFile("Assets/Escenas/Nivel1.crscene") == std::filesystem::path("Assets/Escenas/Nivel1.crnav"),
          "el .crnav va junto al .crscene");
    Level level;
    const NavigationSettings settings = giantSettings();
    NavFilter giant;
    giant.agent_type = 1;
    // Sin simetria (que no haya empates entre los dos lados del muro).
    const Vec3 from{-8.0f, 0.0f, -4.0f};
    const Vec3 to{8.0f, 0.0f, 6.0f};
    std::vector<Vec3> built, built_giant;
    NavStats built_stats, built_giant_stats;
    std::size_t built_triangles = 0;
    {
        NavigationSystem nav;
        nav.setSettings(settings);
        nav.waitForBuild(level.world);
        nav.findPath(from, to, built);
        nav.findPath(from, to, built_giant, giant);
        built_stats = nav.stats(0);
        built_giant_stats = nav.stats(1);
        built_triangles = nav.debugMesh().triangles.size();
        NavBakeReport report;
        std::string error;
        const bool saved = nav.saveBaked(file, &report, &error);
        std::printf("  (%d baldosas de %d tipos, %zu bytes) %s\n", report.tiles, report.agent_types, report.bytes,
                    error.c_str());
        check(saved && std::filesystem::exists(file) && report.agent_types == 2 &&
                  report.tiles == built_stats.tiles + built_giant_stats.tiles,
              "hornea las baldosas de los dos tipos de agente");
        check(built_stats.baked_tiles == 0 && pathLength(built) > 20.0f && pathLength(built_giant) > 20.0f,
              "lo generado no cuenta como horneado");
    }
    {
        NavigationSystem nav;
        nav.setSettings(settings);
        std::string error;
        check(nav.loadBaked(file, &error) && nav.bakeStatus().loaded, "lee el .crnav");
        nav.waitForBuild(level.world);
        const NavBakeStatus status = nav.bakeStatus();
        std::printf("  (al cargar: %d del archivo, %d generadas)\n", status.reused, status.rebuilt);
        check(status.reused == built_stats.tiles + built_giant_stats.tiles && status.rebuilt == 0,
              "todas las baldosas salen del archivo (ninguna se genera)");
        check(nav.stats(0).baked_tiles == built_stats.tiles && nav.stats(0).polygons == built_stats.polygons &&
                  nav.stats(1).polygons == built_giant_stats.polygons,
              "la misma malla (poligonos de los dos tipos)");
        check(nav.debugMesh().triangles.size() == built_triangles, "los mismos triangulos");
        std::vector<Vec3> path, giant_path;
        nav.findPath(from, to, path);
        nav.findPath(from, to, giant_path, giant);
        check(samePath(path, built) && samePath(giant_path, built_giant), "los mismos caminos (los dos tipos)");
    }
    {
        // CramionPlayer tras moverse el origen flotante en la escena anterior
        // (la navegacion no se desplaza al cargar otra): vacia, toma el
        // espacio del horneado y las baldosas encajan.
        NavigationSystem nav;
        nav.setSettings(settings);
        nav.shiftOrigin(Vec3{2048.0f, 0.0f, -1024.0f});
        nav.waitForBuild(level.world);  // la escena de antes, con el origen movido
        nav.clear();                    // cambio de escena
        nav.loadBaked(file);
        nav.waitForBuild(level.world);
        const NavBakeStatus status = nav.bakeStatus();
        std::vector<Vec3> path;
        nav.findPath(from, to, path);
        std::printf("  (origen movido: %d del archivo, %d generadas)\n", status.reused, status.rebuilt);
        check(status.reused == built_stats.tiles + built_giant_stats.tiles && status.rebuilt == 0 && samePath(path, built),
              "con el origen movido antes de cargar, las baldosas salen del archivo");
        // Con malla ya hecha no se cambia su espacio (moveria lo que hay).
        nav.shiftOrigin(Vec3{1024.0f, 0.0f, 0.0f});
        nav.loadBaked(file);
        const Vec3 offset = nav.navToLocal();
        check(offset.x == -1024.0f && offset.y == 0.0f && offset.z == 0.0f,
              "con malla ya generada, cargar el .crnav no mueve su espacio");
    }
    {
        // nav.UseBakedMesh = false: se genera todo aunque haya .crnav.
        cvar::Registry::instance().set("nav.UseBakedMesh", "false");
        NavigationSystem nav;
        nav.setSettings(settings);
        nav.loadBaked(file);
        nav.waitForBuild(level.world);
        check(nav.stats(0).baked_tiles == 0 && nav.stats(1).baked_tiles == 0 && nav.bakeStatus().reused == 0 &&
                  nav.ready(0),
              "con nav.UseBakedMesh apagado se genera todo");
        cvar::Registry::instance().set("nav.UseBakedMesh", "true");
    }

    // Archivos rotos: no se leen o la baldosa rota se genera.
    const std::vector<char> bytes = readBytes(file);
    {
        NavigationSystem nav;
        nav.setSettings(settings);
        std::string error;
        check(!nav.loadBaked(std::filesystem::temp_directory_path() / "cramion_no_existe.crnav", &error) && !error.empty(),
              "sin archivo: false y el motivo");
        writeBytes(broken, std::vector<char>(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(bytes.size() / 2)));
        error.clear();
        check(!nav.loadBaked(broken, &error) && !error.empty() && !nav.bakeStatus().loaded, "un .crnav cortado no se lee");
        std::vector<char> future = bytes;
        future[4] = 99;  // version
        writeBytes(broken, future);
        check(!nav.loadBaked(broken, &error), "ni uno de una version mas nueva");
        std::vector<char> flipped = bytes;
        flipped[flipped.size() - 16] = static_cast<char>(flipped[flipped.size() - 16] ^ 0x5A);
        writeBytes(broken, flipped);
        const bool read = nav.loadBaked(broken, &error);
        nav.waitForBuild(level.world);
        std::printf("  (archivo con un byte cambiado: %d del archivo, %d generadas)\n", nav.bakeStatus().reused,
                    nav.bakeStatus().rebuilt);
        check(read && nav.ready(0) && nav.ready(1) && nav.bakeStatus().rebuilt == 1,
              "una baldosa con los datos rotos se genera (solo esa)");
    }
    std::filesystem::remove(broken);

    // La escena cambia (el muro se mueve): solo se generan sus baldosas.
    level.wall.setWorldPosition(Vec3{5.0f, 1.5f, 0.0f});
    std::vector<Vec3> moved_path;
    {
        NavigationSystem fresh;
        fresh.setSettings(settings);
        fresh.waitForBuild(level.world);
        fresh.findPath(from, to, moved_path);

        NavigationSystem nav;
        nav.setSettings(settings);
        nav.loadBaked(file);
        nav.waitForBuild(level.world);
        const NavBakeStatus status = nav.bakeStatus();
        std::printf("  (muro movido: %d del archivo, %d generadas)\n", status.reused, status.rebuilt);
        check(status.rebuilt > 0 && status.reused > 0, "mover un collider invalida solo las baldosas que toca");
        std::vector<Vec3> path;
        nav.findPath(from, to, path);
        check(samePath(path, moved_path), "y el camino es el de la escena de ahora");
    }
    // En marcha: con la malla del archivo ya cargada, un obstaculo que se mueve
    // rehace sus baldosas encima (como sin horneado).
    level.wall.setWorldPosition(Vec3{0.0f, 1.5f, 0.0f});  // donde estaba al hornear
    {
        NavigationSystem nav;
        nav.setSettings(settings);
        nav.loadBaked(file);
        nav.waitForBuild(level.world);
        const bool all_baked = nav.bakeStatus().rebuilt == 0 && nav.stats(0).baked_tiles == nav.stats(0).tiles;
        level.wall.setWorldPosition(Vec3{5.0f, 1.5f, 0.0f});
        nav.update(level.world, 0.016f, true, true);
        nav.waitForBuild(level.world);
        std::vector<Vec3> path;
        nav.findPath(from, to, path);
        check(all_baked && nav.stats(0).baked_tiles < nav.stats(0).tiles && samePath(path, moved_path),
              "en marcha, mover un obstaculo rehace sus baldosas sobre la malla horneada");
    }
    {
        NavigationSettings other = settings;
        other.agent_radius = 0.5f;
        NavigationSystem nav;
        nav.setSettings(other);
        nav.loadBaked(file);
        nav.waitForBuild(level.world);
        check(nav.stats(0).baked_tiles == 0 && nav.stats(1).baked_tiles > 0,
              "otro radio de agente: ese tipo se genera, el otro se sigue cargando");
    }

    // Mundos por teselas (World Partition): volver a hornear con una tesela sin
    // cargar conserva sus baldosas, y al cargarla salen del archivo.
    {
        ecs::World world;
        ecs::Entity floor = world.create("Suelo");
        floor.setWorldPosition(Vec3{0.0f, -0.5f, 0.0f});
        floor.add<physics::BoxCollider>().size = Vec3{100.0f, 1.0f, 40.0f};
        // Baldosas de 12 m: cada volumen tiene las suyas (ninguna compartida).
        ecs::Entity west = world.create("Tesela oeste");
        west.setWorldPosition(Vec3{-30.0f, 2.0f, 0.0f});
        west.add<NavMeshBounds>().size = Vec3{24.0f, 8.0f, 23.0f};
        ecs::Entity east = world.create("Tesela este");
        east.setWorldPosition(Vec3{30.0f, 2.0f, 0.0f});
        east.add<NavMeshBounds>().size = Vec3{24.0f, 8.0f, 23.0f};
        const std::filesystem::path tiles_file = std::filesystem::temp_directory_path() / "cramion_nav_test_teselas.crnav";
        NavBakeReport full, again;
        int all_tiles = 0;
        {
            NavigationSystem nav;
            nav.setSettings(testSettings());
            nav.waitForBuild(world);
            all_tiles = nav.stats().tiles;
            nav.saveBaked(tiles_file, &full);
        }
        east.setActive(false);  // la tesela este se descarga
        int west_tiles = 0;
        {
            NavigationSystem nav;
            nav.setSettings(testSettings());
            nav.loadBaked(tiles_file);
            nav.waitForBuild(world);
            west_tiles = nav.stats().tiles;
            nav.saveBaked(tiles_file, &again);
        }
        std::printf("  (teselas: %d baldosas, %d cargadas; al volver a hornear %d en el archivo)\n", all_tiles, west_tiles,
                    again.tiles);
        check(west_tiles > 0 && west_tiles < all_tiles && full.tiles > 0 && again.tiles == full.tiles,
              "volver a hornear con una tesela sin cargar conserva sus baldosas");
        east.setActive(true);  // y se vuelve a cargar
        {
            NavigationSystem nav;
            nav.setSettings(testSettings());
            nav.loadBaked(tiles_file);
            nav.waitForBuild(world);
            const NavBakeStatus status = nav.bakeStatus();
            check(status.rebuilt == 0 && status.reused == full.tiles && nav.stats().tiles == all_tiles &&
                      nav.stats().baked_tiles == all_tiles,
                  "al cargar la tesela sus baldosas salen del archivo");
        }
        std::filesystem::remove(tiles_file);
    }

    // rebuildAll olvida lo horneado.
    {
        NavigationSystem nav;
        nav.setSettings(settings);
        nav.loadBaked(file);
        nav.waitForBuild(level.world);
        nav.rebuildAll();
        nav.waitForBuild(level.world);
        check(!nav.bakeStatus().loaded && nav.stats(0).baked_tiles == 0 && nav.ready(), "Reconstruir genera todo");
    }
    std::filesystem::remove(file);
}

void testLinks() {
    std::printf("Enlaces (NavMeshLink)\n");
    GapLevel level;
    NavigationSystem nav;
    nav.setSettings(testSettings());
    nav.waitForBuild(level.world);
    std::vector<Vec3> path;
    bool partial = false;
    const bool before = nav.findPath(Vec3{-8, 0, 3}, Vec3{8, 0, 3}, path, &partial);
    check(!before || partial, "sin enlace no se cruza el hueco");

    ecs::Entity link = level.addLink(3.0f);
    nav.waitForBuild(level.world);
    check(nav.stats().links == 1 && nav.debugMesh().links.size() == 2, "el enlace se engancha por los dos lados");
    const bool found = nav.findPath(Vec3{-8, 0, 3}, Vec3{8, 0, 3}, path, &partial);
    bool uses = false;
    for (const Vec3& p : path) uses = uses || core::length(p - Vec3{-3.0f, 0.0f, 3.0f}) < 0.6f;
    std::printf("  (camino de %zu puntos, %.1f m)\n", path.size(), static_cast<double>(pathLength(path)));
    check(found && !partial && uses, "el camino pasa por el enlace");

    link.get<NavMeshLink>().bidirectional = false;
    nav.waitForBuild(level.world);
    check(nav.findPath(Vec3{-8, 0, 3}, Vec3{8, 0, 3}, path, &partial) && !partial, "solo de ida: de ida si");
    const bool back = nav.findPath(Vec3{8, 0, 3}, Vec3{-8, 0, 3}, path, &partial);
    check(!back || partial, "y de vuelta no");
    link.get<NavMeshLink>().bidirectional = true;
    link.get<NavMeshLink>().width = 4.0f;
    nav.waitForBuild(level.world);
    check(nav.stats().links == 5, "con ancho: varias conexiones a lo largo");
    link.get<NavMeshLink>().width = 0.0f;

    // Un agente lo cruza (en linea recta) y avisa al empezar y al acabar.
    ecs::Entity agent = level.world.create("Saltador");
    agent.setWorldPosition(Vec3{-8.0f, 0.0f, 3.0f});
    agent.add<NavAgent>().speed = 4.0f;
    nav.waitForBuild(level.world);
    nav.takeLinkEvents();
    nav.moveTo(agent, Vec3{8.0f, 0.0f, 3.0f});
    bool seen_on_link = false;
    float lowest = 0.0f;
    for (int i = 0; i < 60 * 15 && (nav.isMoving(agent) || i < 5); ++i) {
        nav.update(level.world, 1.0f / 60.0f, true);
        if (nav.onLink(agent)) seen_on_link = true;
        lowest = std::min(lowest, agent.worldPosition().y);
    }
    const std::vector<NavLinkEvent> events = nav.takeLinkEvents();
    const Vec3 end = agent.worldPosition();
    std::printf("  (llego a (%.2f, %.2f, %.2f), %zu eventos)\n", end.x, end.y, end.z, events.size());
    check(seen_on_link && lowest > -0.3f, "el agente cruza el hueco por el enlace (onLink)");
    check(events.size() == 2 && events[0].start && !events[1].start && events[0].agent == agent.handle() &&
              events[0].link == link.uuid() && events[1].link == link.uuid() &&
              core::length(events[0].from - Vec3{-3.0f, 0.0f, 3.0f}) < 0.6f &&
              core::length(events[0].to - Vec3{3.0f, 0.0f, 3.0f}) < 0.6f,
          "eventos de inicio y fin con su enlace y sus extremos");
    check(core::length(end - Vec3{8.0f, 0.0f, 3.0f}) < 0.6f && !nav.isMoving(agent), "y llega al otro lado");

    // De vuelta (bidireccional) y quitar el enlace corta el camino.
    nav.moveTo(agent, Vec3{-8.0f, 0.0f, 3.0f});
    for (int i = 0; i < 60 * 15 && nav.isMoving(agent); ++i) nav.update(level.world, 1.0f / 60.0f, true);
    check(core::length(agent.worldPosition() - Vec3{-8.0f, 0.0f, 3.0f}) < 0.6f && nav.takeLinkEvents().size() == 2,
          "vuelve por el mismo enlace");
    level.world.destroy(link);
    nav.waitForBuild(level.world);
    const bool after = nav.findPath(Vec3{-8, 0, 3}, Vec3{8, 0, 3}, path, &partial);
    check((!after || partial) && nav.stats().links == 0, "sin el enlace ya no hay camino");
}

void testAreas() {
    std::printf("Areas con coste\n");
    OpenLevel level;
    NavigationSettings settings = testSettings();
    settings.areas.push_back(NavAreaType{"Agua", 20.0f});
    NavigationSystem nav;
    nav.setSettings(settings);
    const int water_area = nav.settings().findArea("Agua");
    ecs::Entity water = level.world.create("Charco");
    NavModifier& m = water.add<NavModifier>();
    m.size = Vec3{2.0f, 4.0f, 10.0f};
    m.area = NavArea::Custom;
    m.area_name = "Agua";
    nav.waitForBuild(level.world);
    std::vector<Vec3> path;
    nav.findPath(Vec3{-8, 0, 0}, Vec3{8, 0, 0}, path);
    std::printf("  (con Agua a coste 20: %.1f m)\n", static_cast<double>(pathLength(path)));
    check(water_area == 2 && pathLength(path) > 17.0f, "un area cara se rodea");
    bool marked = false;
    for (const std::uint8_t a : nav.debugMesh().triangle_area) marked = marked || a == water_area;
    check(marked, "la malla lleva el area (el editor la pinta de su color)");
    NavFilter cheap;
    cheap.area_costs[static_cast<std::size_t>(water_area)] = 1.0f;
    nav.findPath(Vec3{-8, 0, 0}, Vec3{8, 0, 0}, path, cheap);
    check(pathLength(path) < 16.5f, "con su propio coste (NavFilter) la cruza");
    nav.setAreaCost(water_area, 1.0f);
    nav.findPath(Vec3{-8, 0, 0}, Vec3{8, 0, 0}, path);
    check(pathLength(path) < 16.5f && nav.areaCost(water_area) == 1.0f, "setAreaCost cambia los caminos al momento");

    // Agente con sus costes (NavAgent.areas): rodea aunque para los demas sea barato.
    ecs::Entity cat = level.world.create("Gato");
    cat.setWorldPosition(Vec3{-8.0f, 0.0f, 0.0f});
    NavAgent& na = cat.add<NavAgent>();
    na.speed = 6.0f;
    NavAreaOverride dislikes;
    dislikes.area = "Agua";
    dislikes.cost = 50.0f;
    na.areas.push_back(dislikes);
    nav.update(level.world, 1.0f / 60.0f, true);
    nav.moveTo(cat, Vec3{8.0f, 0.0f, 0.0f});
    float widest = 0.0f;
    for (int i = 0; i < 60 * 15 && nav.isMoving(cat); ++i) {
        nav.update(level.world, 1.0f / 60.0f, true);
        widest = std::max(widest, std::abs(cat.worldPosition().z));
    }
    std::printf("  (el gato se aparto %.2f m)\n", static_cast<double>(widest));
    check(widest > 4.0f && core::length(cat.worldPosition() - Vec3{8, 0, 0}) < 0.6f,
          "un agente con el area cara la rodea y llega");
    level.world.destroy(cat);
    ecs::Entity dog = level.world.create("Perro");
    dog.setWorldPosition(Vec3{-8.0f, 0.0f, 0.0f});
    dog.add<NavAgent>().speed = 6.0f;
    nav.update(level.world, 1.0f / 60.0f, true);
    nav.moveTo(dog, Vec3{8.0f, 0.0f, 0.0f});
    widest = 0.0f;
    for (int i = 0; i < 60 * 15 && nav.isMoving(dog); ++i) {
        nav.update(level.world, 1.0f / 60.0f, true);
        widest = std::max(widest, std::abs(dog.worldPosition().z));
    }
    check(widest < 1.0f && core::length(dog.worldPosition() - Vec3{8, 0, 0}) < 0.6f, "los demas la cruzan recto");
    level.world.destroy(dog);
    nav.setAreaCost(water_area, -1.0f);
    check(nav.areaCost(water_area) == 20.0f, "un coste negativo vuelve al del proyecto");
    // Al salir de Play el editor llama a resetAreaCosts: el siguiente Play
    // (y las consultas del editor) vuelven a los costes del proyecto.
    nav.setAreaCost(water_area, 1.0f);
    nav.resetAreaCosts();
    nav.findPath(Vec3{-8, 0, 0}, Vec3{8, 0, 0}, path);
    check(nav.areaCost(water_area) == 20.0f && pathLength(path) > 17.0f, "resetAreaCosts vuelve a los costes del proyecto");

    // Franja de Agua de lado a lado: sin el bit del area no hay camino.
    water.get<NavModifier>().size = Vec3{2.0f, 4.0f, 50.0f};
    nav.waitForBuild(level.world);
    NavFilter dry;
    dry.area_mask &= ~(1u << static_cast<unsigned>(water_area));
    bool partial = false;
    const bool found = nav.findPath(Vec3{-8, 0, 0}, Vec3{8, 0, 0}, path, dry, &partial);
    check(!found || partial, "sin el bit del area (mascara) no la pisa");
    check(nav.findPath(Vec3{-8, 0, 0}, Vec3{8, 0, 0}, path, &partial) && !partial, "los demas si (cara pero posible)");

    // Un area que no existe en el proyecto no hace nada.
    water.get<NavModifier>().area_name = "Magma";
    nav.waitForBuild(level.world);
    nav.findPath(Vec3{-8, 0, 0}, Vec3{8, 0, 0}, path);
    check(pathLength(path) < 16.5f, "un area desconocida no cambia la malla");
}

// Un muro con un hueco de 2 m: el humanoide cabe, el gigante (radio 1.2) no.
void testAgentTypes() {
    std::printf("Tipos de agente\n");
    OpenLevel level;
    for (const float z : {-8.0f, 8.0f}) {
        ecs::Entity wall = level.world.create("Muro");
        wall.setWorldPosition(Vec3{0.0f, 1.5f, z});
        wall.add<physics::BoxCollider>().size = Vec3{1.0f, 3.0f, 14.0f};
    }
    NavigationSystem nav;
    nav.setSettings(giantSettings());
    nav.waitForBuild(level.world);
    check(nav.agentTypeCount() == 2 && nav.ready(0) && nav.ready(1) && nav.stats(1).tiles == nav.stats(0).tiles,
          "una malla por tipo de agente");
    NavFilter giant;
    giant.agent_type = 1;
    std::vector<Vec3> small, big;
    nav.findPath(Vec3{-8, 0, 0}, Vec3{8, 0, 0}, small);
    nav.findPath(Vec3{-8, 0, 0}, Vec3{8, 0, 0}, big, giant);
    std::printf("  (humanoide %.1f m, gigante %.1f m)\n", static_cast<double>(pathLength(small)),
                static_cast<double>(pathLength(big)));
    check(pathLength(small) < 17.0f, "el humanoide pasa por el hueco");
    check(pathLength(big) > 30.0f, "el gigante no cabe y rodea el muro");
    Vec3 p{};
    check(nav.projectPoint(Vec3{0.0f, 0.0f, 0.0f}, p, 0.3f) && !nav.projectPoint(Vec3{0.0f, 0.0f, 0.0f}, p, 0.3f, giant),
          "projectPoint por tipo (el hueco no es del gigante)");

    ecs::Entity human = level.world.create("Humano");
    human.setWorldPosition(Vec3{-8.0f, 0.0f, -3.0f});
    human.add<NavAgent>().speed = 6.0f;
    ecs::Entity troll = level.world.create("Troll");
    troll.setWorldPosition(Vec3{-10.0f, 0.0f, 10.0f});
    NavAgent& ta = troll.add<NavAgent>();
    ta.speed = 6.0f;
    ta.radius = 1.2f;
    ta.agent_type = "Gigante";
    nav.update(level.world, 1.0f / 60.0f, true);
    nav.moveTo(human, Vec3{8.0f, 0.0f, -3.0f});
    nav.moveTo(troll, Vec3{10.0f, 0.0f, 10.0f});
    float human_far = 0.0f, troll_far = 0.0f;
    for (int i = 0; i < 60 * 20 && (nav.isMoving(human) || nav.isMoving(troll)); ++i) {
        nav.update(level.world, 1.0f / 60.0f, true);
        human_far = std::max(human_far, std::abs(human.worldPosition().z));
        troll_far = std::max(troll_far, troll.worldPosition().z);
    }
    std::printf("  (el humano llego a |z| %.1f, el troll a z %.1f)\n", static_cast<double>(human_far),
                static_cast<double>(troll_far));
    check(nav.agentType(troll) == 1 && nav.agentType(human) == 0 && nav.stats(1).agents == 1,
          "cada agente va en la multitud de su tipo");
    check(human_far < 4.0f && core::length(human.worldPosition() - Vec3{8, 0, -3}) < 0.6f, "el humano cruza por el hueco");
    check(troll_far > 15.0f && core::length(troll.worldPosition() - Vec3{10, 0, 10}) < 1.0f,
          "el troll rodea el muro por su malla y llega");

    // Tipo desconocido: el principal (con un aviso).
    troll.get<NavAgent>().agent_type = "Dragon";
    nav.update(level.world, 1.0f / 60.0f, true);
    check(nav.agentType(troll) == 0, "un tipo que no existe usa el principal");
}

// Los eventos de los enlaces llegan a los scripts (C++ y Visual Scripts) y la API nueva.
void testScripting3() {
    std::printf("Scripting 3.0\n");
    using scripting::api::Value;
    using json = nlohmann::json;
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "cramion_nav_vs_test";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "Graphs");
    std::ofstream(root / "Graphs" / "Salto.crgraph", std::ios::binary) << R"({
        "variables": [{"name": "inicio", "type": "any", "value": ""}, {"name": "fin", "type": "any", "value": ""}],
        "nodes": [
            {"id": 1, "kind": "event.nav_link", "values": {"Evento": "Start"}},
            {"id": 2, "kind": "var.set", "fn": "inicio"},
            {"id": 3, "kind": "event.nav_link", "values": {"Evento": "End"}},
            {"id": 4, "kind": "var.set", "fn": "fin"}
        ],
        "links": [{"from": 1, "to": 2}, {"from": 1, "out": "Area", "to": 2, "in": "Valor"},
                  {"from": 3, "to": 4}, {"from": 3, "out": "Area", "to": 4, "in": "Valor"}]
    })";

    GapLevel level;
    NavigationSettings settings = giantSettings();
    settings.areas.push_back(NavAreaType{"Agua", 3.0f});
    NavigationSystem nav;
    nav.setSettings(settings);
    ecs::Entity link = level.addLink(3.0f);
    ecs::Entity agent = level.world.create("Saltador");
    agent.setWorldPosition(Vec3{-8.0f, 0.0f, 3.0f});
    agent.add<NavAgent>().speed = 6.0f;
    scripting::registerScriptComponents();
    vscript::registerVisualScriptComponents();
    agent.add<vscript::VisualScript>().graph = "Graphs/Salto.crgraph";
    nav.waitForBuild(level.world);

    scripting::ScriptSystem scripts;
    scripts.setAssetsRoot(root);
    scripts.setNavigation(&nav);
    std::vector<std::pair<std::string, json>> messages;
    scripts.setMessageListener([&](ecs::Entity e, const std::string& method, const std::string& value) {
        if (e == agent && method.rfind("OnNavLink", 0) == 0) messages.emplace_back(method, json::parse(value));
    });
    scripts.start(level.world);
    scripting::api::NativeApi& api = scripts.nativeApi();
    const Value self = Value::entity(agent.handle());

    const Value types = api.call("Navigation.agentTypes");
    check(types.size() == 2 && types[0].asString() == "Humanoide" && types[1].asString() == "Gigante",
          "Navigation.agentTypes");
    const Value areas = api.call("Navigation.areas");
    check(areas.size() == 16 && areas[0].asString() == "Suelo" && areas[1].asString() == "Evitar" &&
              areas[2].asString() == "Agua",
          "Navigation.areas");
    check(api.call("Navigation.areaCost", {Value("Agua")}).asNumber() == 3.0 &&
              api.call("Navigation.setAreaCost", {Value("Agua"), Value(7)}).truthy() &&
              api.call("Navigation.areaCost", {Value(2)}).asNumber() == 7.0,
          "Navigation.areaCost / setAreaCost (nombre o indice)");
    api.call("Navigation.setAreaCost", {Value("Agua"), Value(-1)});
    check(api.call("Navigation.isReadyFor", {Value("Gigante")}).truthy() &&
              !api.call("Navigation.isReadyFor", {Value("Dragon")}).truthy(),
          "Navigation.isReadyFor");
    const Value giant_path = api.call("Navigation.findPathFor",
                                      {Value("Gigante"), Value(Vec3{-8.0f, 0.0f, 3.0f}), Value(Vec3{-14.0f, 0.0f, 3.0f})});
    check(giant_path.isArray() && giant_path.size() >= 2, "Navigation.findPathFor con el nombre del tipo");
    Value filter = Value::object();
    filter.set("type", "Humanoide");
    filter.set("avoid", Value(Value::Array{Value("Suelo")}));
    check(api.call("Navigation.findPathFor", {filter, Value(Vec3{-8.0f, 0.0f, 3.0f}), Value(Vec3{-14.0f, 0.0f, 3.0f})}).isNil(),
          "Navigation.findPathFor con un filtro {type, avoid}");
    bool threw = false;
    try {
        api.call("Navigation.findPathFor", {Value("Dragon"), Value(Vec3{}), Value(Vec3{})});
    } catch (const scripting::api::Error&) {
        threw = true;
    }
    check(threw, "un tipo de agente desconocido da error");
    check(api.call("Navigation.projectPointFor", {Value(1), Value(Vec3{-8.0f, 1.0f, 3.0f})}).isVec3() &&
              api.call("Navigation.randomPointFor", {Value("Gigante"), Value(Vec3{-8.0f, 0.0f, 3.0f}), Value(2)}).isVec3() &&
              api.call("Navigation.raycastFor",
                       {Value("Gigante"), Value(Vec3{-8.0f, 0.0f, 3.0f}), Value(Vec3{8.0f, 0.0f, 3.0f})})
                  .isArray(),
          "projectPointFor, randomPointFor y raycastFor");
    const Value status = api.call("Navigation.bakeStatus");
    check(status.isObject() && !status["loaded"].truthy(), "Navigation.bakeStatus");
    check(api.get("navAgentType", self).asString() == "Humanoide" && !api.get("isOnNavLink", self).truthy(),
          "entity.navAgentType e isOnNavLink");

    api.call("moveTo", {Value(Vec3{8.0f, 0.0f, 3.0f})}, self);
    bool on_link = false;
    for (int i = 0; i < 60 * 10; ++i) {
        nav.update(level.world, 1.0f / 60.0f, true);
        scripts.update(level.world, 1.0f / 60.0f);
        on_link = on_link || api.get("isOnNavLink", self).truthy();
    }
    std::printf("  (%zu mensajes)\n", messages.size());
    check(on_link, "entity.isOnNavLink mientras cruza");
    check(messages.size() == 2 && messages[0].first == "OnNavLinkStart" && messages[1].first == "OnNavLinkEnd" &&
              messages[0].second["link"] == api.toJson(Value::entity(link.handle())) &&
              messages[0].second["area"] == "Suelo" && messages[0].second.contains("from") &&
              messages[0].second.contains("to"),
          "OnNavLinkStart y OnNavLinkEnd llegan a los scripts de C++ con el enlace");
    scripting::ScriptSystem::VisualScriptDebug debug;
    const bool has_vs = scripts.visualScriptDebug(agent, debug);
    std::printf("  (Visual Script: inicio=\"%s\" fin=\"%s\")\n", has_vs ? debug.variables["inicio"].c_str() : "?",
                has_vs ? debug.variables["fin"].c_str() : "?");
    check(has_vs && debug.variables["inicio"] == "Suelo" && debug.variables["fin"] == "Suelo",
          "el nodo On Nav Link (Start y End) del Visual Script");
    scripts.stop();
    std::filesystem::remove_all(root);
}

void testSettings3() {
    std::printf("Ajustes 3.0\n");
    const std::filesystem::path file = std::filesystem::temp_directory_path() / "cramion_nav_settings3.json";
    // Un proyecto sin tipos ni areas no escribe nada nuevo (Navigation.json como antes).
    check(saveNavigationSettings(file, NavigationSettings{}), "guarda los ajustes por defecto");
    std::ifstream in(file);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    in.close();
    check(text.find("agent_types") == std::string::npos && text.find("\"areas\"") == std::string::npos &&
              text.find("agent_name") == std::string::npos,
          "sin tipos ni areas el archivo no cambia");
    NavigationSettings s = giantSettings();
    s.agent_name = "Persona";
    s.areas.push_back(NavAreaType{"Agua", 4.0f});
    s.areas.push_back(NavAreaType{"Lava", 50.0f});
    check(saveNavigationSettings(file, s), "guarda tipos de agente y areas");
    NavigationSettings loaded;
    check(loadNavigationSettings(file, loaded) && loaded.agent_name == "Persona" && loaded.agent_types.size() == 1 &&
              loaded.agent_types[0].name == "Gigante" && loaded.agent_types[0].radius == 1.2f &&
              loaded.areas.size() == 2 && loaded.areas[1].name == "Lava" && loaded.areas[1].cost == 50.0f,
          "y los vuelve a leer");
    check(loaded.findAgentType("Persona") == 0 && loaded.findAgentType("Gigante") == 1 && loaded.findAgentType("X") == -1 &&
              loaded.findArea("Suelo") == 0 && loaded.findArea("Evitar") == 1 && loaded.findArea("Lava") == 3 &&
              loaded.findArea("X") == -1 && loaded.areaCost(3) == 50.0f && loaded.areaName(2) == "Agua",
          "nombres de tipos y areas");
    check(!s.sameGeometry(NavigationSettings{}) && giantSettings().sameGeometry(giantSettings()),
          "cambiar los tipos cambia la malla");
    std::filesystem::remove(file);

    // Los componentes nuevos se guardan en la escena.
    registerNavigationComponents();
    ecs::World world;
    ecs::Entity e = world.create("Cosas");
    NavMeshLink& link = e.add<NavMeshLink>();
    link.end = Vec3{0.0f, 2.0f, 3.0f};
    link.width = 1.5f;
    link.bidirectional = false;
    link.area = "Agua";
    link.cost = 4.0f;
    NavModifier& mod = e.add<NavModifier>();
    mod.area = NavArea::Custom;
    mod.area_name = "Lava";
    NavAgent& agent = e.add<NavAgent>();
    agent.agent_type = "Gigante";
    NavAreaOverride o;
    o.area = "Lava";
    o.walkable = false;
    agent.areas.push_back(o);
    ecs::World copy;
    ecs::deserializeWorld(copy, ecs::serializeWorld(world));
    const ecs::Entity c = copy.findByName("Cosas");
    const bool ok = c.valid() && c.has<NavMeshLink>() && c.has<NavModifier>() && c.has<NavAgent>();
    check(ok && c.get<NavMeshLink>().end.y == 2.0f && c.get<NavMeshLink>().width == 1.5f &&
              !c.get<NavMeshLink>().bidirectional && c.get<NavMeshLink>().area == "Agua" &&
              c.get<NavMeshLink>().cost == 4.0f && c.get<NavModifier>().area == NavArea::Custom &&
              c.get<NavModifier>().area_name == "Lava" && c.get<NavAgent>().agent_type == "Gigante" &&
              c.get<NavAgent>().areas.size() == 1 && !c.get<NavAgent>().areas[0].walkable,
          "NavMeshLink, el area del modificador y el tipo y las areas del agente se guardan");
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
    testBake();
    testLinks();
    testAreas();
    testAgentTypes();
    testScripting3();
    testSettings3();
    testPerformance();
    testTerrainHoles();
    std::printf("\n%d comprobaciones, %d fallos\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
