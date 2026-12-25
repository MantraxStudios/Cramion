// Pruebas de la fisica (consola, sin GPU): Jolt a traves de PhysicsSystem.
// Caidas y reposo, eventos de colision y de trigger (Enter/Stay/Exit),
// raycast/sphereCast/overlap con mascaras de capas, la matriz de capas,
// cinematicos, fuerzas, particulas que chocan y guardar/leer los componentes.
// Devuelve 0 si todo va.

#include "CramionCore/ecs/Components.h"
#include "CramionCore/ecs/MathUtil.h"

#include <CramionFX/asset/Model.h>
#include "CramionCore/ecs/SceneSerializer.h"
#include "CramionCore/ecs/World.h"
#include "CramionCore/ecs/RuntimeMesh.h"
#include "CramionCore/physics/Cloth.h"
#include "CramionCore/physics/Joints.h"
#include "CramionCore/physics/SoftBody.h"
#include "CramionCore/physics/Particles.h"
#include "CramionCore/physics/PhysicsComponents.h"
#include "CramionCore/physics/PhysicsSystem.h"
#include "CramionCore/terrain/Terrain.h"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <map>
#include <memory>
#include <string>

using namespace cramion;
using namespace cramion::physics;
using core::Vec3;

namespace {

int failures = 0;
int checks = 0;

void check(bool condition, const char* what) {
    ++checks;
    std::printf("  %s %s\n", condition ? "OK   " : "FALLO", what);
    if (!condition) ++failures;
}

ecs::Entity makeFloor(ecs::World& world) {
    ecs::Entity floor = world.create("Suelo");
    floor.add<PlaneCollider>();
    return floor;
}

ecs::Entity makeBox(ecs::World& world, const char* name, const Vec3& position, BodyType type = BodyType::Dynamic) {
    ecs::Entity box = world.create(name);
    box.setWorldPosition(position);
    box.add<BoxCollider>();
    box.add<Rigidbody>().type = type;
    return box;
}

void run(PhysicsSystem& physics, ecs::World& world, float seconds, std::map<PhysicsEventType, int>* counts = nullptr) {
    const int frames = static_cast<int>(seconds * 60.0f);
    for (int i = 0; i < frames; ++i) {
        physics.update(world, 1.0f / 60.0f);
        if (counts != nullptr) {
            for (const PhysicsEvent& e : physics.events()) ++(*counts)[e.type];
        }
    }
}

void testFallAndRest() {
    std::printf("Caida, reposo y eventos de colision\n");
    ecs::World world;
    makeFloor(world);
    ecs::Entity box = makeBox(world, "Caja", Vec3{0.0f, 5.0f, 0.0f});
    PhysicsSystem physics;
    physics.start(world);

    std::map<PhysicsEventType, int> counts;
    int box_listener_hits = 0;
    physics.addEntityListener(box, [&](const PhysicsEvent& e) {
        if (e.a == box) ++box_listener_hits;
    });
    run(physics, world, 3.0f, &counts);
    const float y = box.worldPosition().y;
    check(std::abs(y - 0.5f) < 0.05f, "la caja cae y reposa sobre el plano (y ~ 0.5)");
    check(counts[PhysicsEventType::CollisionEnter] == 1, "un CollisionEnter");
    check(counts[PhysicsEventType::CollisionStay] > 0, "CollisionStay mientras se tocan");
    check(box_listener_hits > 0, "el oyente de la entidad recibe sus eventos con a = ella");
    check(physics.bodyCount() == 2, "dos cuerpos (suelo y caja)");

    // Quieta se duerme: sin Exit (como Unity) y sin Stay.
    counts.clear();
    run(physics, world, 3.0f, &counts);
    check(physics.isSleeping(box), "en reposo se duerme");
    check(counts[PhysicsEventType::CollisionExit] == 0, "dormirse no da CollisionExit");

    // Separar: impulso hacia arriba -> Exit.
    counts.clear();
    physics.setLinearVelocity(box, Vec3{0.0f, 8.0f, 0.0f});
    run(physics, world, 0.3f, &counts);
    check(counts[PhysicsEventType::CollisionExit] == 1, "CollisionExit al separarse");
    check(box.worldPosition().y > 1.0f, "setLinearVelocity la lanza hacia arriba");

    // Borrar la caja mientras toca: el cuerpo desaparece.
    run(physics, world, 2.0f);
    world.destroy(box);
    run(physics, world, 0.1f);
    check(physics.bodyCount() == 1, "al borrar la entidad se borra su cuerpo");
}

// Una caja dormida que se lleva a otro sitio (un objeto que reaparece, una moneda
// que se recoloca) se ha separado de lo que tocaba: su siguiente golpe es un Enter.
void testMovedAsleep() {
    std::printf("Mover un cuerpo dormido\n");
    ecs::World world;
    makeFloor(world);
    ecs::Entity box = makeBox(world, "Caja", Vec3{0.0f, 0.6f, 0.0f});
    ecs::Entity other = makeBox(world, "Otra", Vec3{6.0f, 0.6f, 0.0f});
    PhysicsSystem physics;
    physics.start(world);
    run(physics, world, 4.0f);
    check(physics.isSleeping(box) && physics.isSleeping(other), "las dos cajas se duermen en el suelo");

    std::map<PhysicsEventType, int> counts;
    box.setWorldPosition(Vec3{0.0f, 4.0f, 0.0f});
    run(physics, world, 0.2f, &counts);
    check(counts[PhysicsEventType::CollisionExit] == 1, "al llevarla arriba dormida, un CollisionExit");
    check(counts[PhysicsEventType::CollisionEnter] == 0, "y ningun Enter en el aire");
    run(physics, world, 2.0f, &counts);
    check(counts[PhysicsEventType::CollisionEnter] == 1, "al caer otra vez en el mismo suelo, CollisionEnter");
    check(counts[PhysicsEventType::CollisionExit] == 1, "sin mas Exit (la otra caja, dormida, no ha hecho nada)");

    // Recolocada tocando todavia el suelo: ni Exit ni Enter.
    run(physics, world, 3.0f);
    counts.clear();
    const Vec3 at = box.worldPosition();
    box.setWorldPosition(Vec3{at.x + 0.5f, at.y, at.z});
    run(physics, world, 0.5f, &counts);
    check(counts[PhysicsEventType::CollisionEnter] == 0 && counts[PhysicsEventType::CollisionExit] == 0,
          "corrida por el suelo sin dejar de tocarlo, ni Exit ni Enter");
}

void testInterpolation() {
    std::printf("Interpolacion (dibujar a mas FPS que la fisica)\n");
    ecs::World world;
    ecs::Entity smooth = makeBox(world, "Suave", Vec3{0.0f, 20.0f, 0.0f});
    ecs::Entity raw = makeBox(world, "Sin interpolar", Vec3{5.0f, 20.0f, 0.0f});
    raw.get<Rigidbody>().interpolate = false;
    PhysicsSystem physics;
    physics.start(world);
    run(physics, world, 0.2f);
    int smooth_still = 0;
    int raw_still = 0;
    float smooth_y = smooth.worldPosition().y;
    float raw_y = raw.worldPosition().y;
    for (int i = 0; i < 60; ++i) {
        physics.update(world, 1.0f / 120.0f);  // 120 FPS, fisica a 60 Hz
        if (!(smooth.worldPosition().y < smooth_y)) ++smooth_still;
        if (!(raw.worldPosition().y < raw_y)) ++raw_still;
        smooth_y = smooth.worldPosition().y;
        raw_y = raw.worldPosition().y;
    }
    check(smooth_still == 0, "interpolado: se mueve en todos los frames");
    check(raw_still >= 25, "sin interpolar: un frame de cada dos se queda quieto (a saltos)");
    check(std::abs(smooth_y - raw_y) < 0.2f, "la interpolacion va como mucho un paso por detras");
}

void testTriggers() {
    std::printf("Triggers\n");
    ecs::World world;
    makeFloor(world);
    ecs::Entity zone = world.create("Zona");
    zone.setWorldPosition(Vec3{0.0f, 2.0f, 0.0f});
    BoxCollider& collider = zone.add<BoxCollider>();
    collider.size = Vec3{3.0f, 1.0f, 3.0f};
    collider.material.is_trigger = true;
    ecs::Entity ball = world.create("Bola");
    ball.setWorldPosition(Vec3{0.0f, 6.0f, 0.0f});
    ball.add<SphereCollider>().radius = 0.25f;
    ball.add<Rigidbody>();

    PhysicsSystem physics;
    physics.start(world);
    std::map<PhysicsEventType, int> counts;
    ecs::Entity trigger_a;
    ecs::Entity trigger_b;
    physics.addListener([&](const PhysicsEvent& e) {
        if (e.type == PhysicsEventType::TriggerEnter) {
            trigger_a = e.a;
            trigger_b = e.b;
        }
    });
    run(physics, world, 3.0f, &counts);
    check(counts[PhysicsEventType::TriggerEnter] == 1, "TriggerEnter al entrar en la zona");
    check(counts[PhysicsEventType::TriggerStay] > 0, "TriggerStay mientras cruza");
    check(counts[PhysicsEventType::TriggerExit] == 1, "TriggerExit al salir por abajo");
    check(trigger_a == zone && trigger_b == ball, "en los eventos de trigger, a = el trigger");
    check(ball.worldPosition().y < 0.5f, "el trigger no la frena (cae hasta el suelo)");

    // Collider solido + trigger en la misma entidad: no se detectan entre si.
    ecs::Entity mixed = makeBox(world, "Mixta", Vec3{5.0f, 3.0f, 0.0f});
    SphereCollider& aura = mixed.add<SphereCollider>();
    aura.radius = 1.5f;
    aura.material.is_trigger = true;
    int self_hits = 0;
    int aura_floor = 0;
    physics.addListener([&](const PhysicsEvent& e) {
        if (e.type != PhysicsEventType::TriggerEnter) return;
        if (e.a == mixed && e.b == mixed) ++self_hits;
        if (e.a == mixed && e.b.name() == "Suelo") ++aura_floor;
    });
    run(physics, world, 2.0f);
    check(self_hits == 0, "el trigger no se detecta con el solido de su entidad");
    check(aura_floor == 1, "el trigger de un cuerpo que se mueve detecta el suelo estatico");
    check(std::abs(mixed.worldPosition().y - 0.5f) < 0.05f, "la parte solida choca con el suelo");
}

void testLayersAndQueries() {
    std::printf("Capas, raycast y overlaps\n");
    ecs::World world;
    PhysicsSettings settings;
    settings.layer_names[8] = "Jugador";
    settings.layer_names[9] = "Fantasma";
    settings.setLayersCollide(9, 0, false);  // Fantasma atraviesa Default
    makeFloor(world);
    ecs::Entity ghost = makeBox(world, "Fantasma", Vec3{0.0f, 3.0f, 0.0f});
    ghost.get<ecs::EntityInfo>().layer = 9;
    ecs::Entity wall = world.create("Pared");
    wall.setWorldPosition(Vec3{0.0f, 1.0f, -5.0f});
    wall.add<BoxCollider>().size = Vec3{4.0f, 2.0f, 0.5f};
    wall.get<ecs::EntityInfo>().layer = 8;
    ecs::Entity sensor = world.create("Sensor");
    sensor.setWorldPosition(Vec3{0.0f, 1.0f, -2.0f});
    SphereCollider& sensor_shape = sensor.add<SphereCollider>();
    sensor_shape.radius = 0.5f;
    sensor_shape.material.is_trigger = true;

    PhysicsSystem physics;
    physics.setSettings(settings);
    check(settings.layerIndex("Jugador") == 8 && settings.mask({"Jugador", "Fantasma"}) == ((1u << 8) | (1u << 9)),
          "nombres de capas y mascaras");
    physics.start(world);
    run(physics, world, 1.5f);
    check(ghost.worldPosition().y < -2.0f, "la capa Fantasma atraviesa el suelo (matriz de capas)");

    RaycastHit hit;
    const Vec3 origin{0.0f, 1.0f, 5.0f};
    const Vec3 forward{0.0f, 0.0f, -1.0f};
    check(physics.raycast(origin, forward, 100.0f, hit) && hit.entity == sensor && hit.trigger,
          "raycast toca primero el trigger (queries_hit_triggers)");
    QueryFilter solid_only;
    solid_only.triggers = QueryTriggers::Ignore;
    check(physics.raycast(origin, forward, 100.0f, hit, solid_only) && hit.entity == wall,
          "raycast ignorando triggers toca la pared");
    check(std::abs(hit.distance - 9.75f) < 0.02f && std::abs(hit.normal.z - 1.0f) < 1e-3f,
          "distancia y normal del impacto");
    QueryFilter only_default;
    only_default.layer_mask = layerBit(0);
    only_default.triggers = QueryTriggers::Ignore;
    check(!physics.raycast(origin, forward, 100.0f, hit, only_default), "la mascara sin la capa de la pared no la toca");
    const auto all = physics.raycastAll(origin, forward, 100.0f);
    check(all.size() == 2 && all[0].entity == sensor && all[1].entity == wall, "raycastAll ordenado por distancia");
    check(physics.raycast(Vec3{0.0f, 5.0f, 0.0f}, Vec3{0.0f, -1.0f, 0.0f}, 10.0f, hit) &&
              std::abs(hit.point.y) < 1e-3f,
          "raycast hacia abajo toca el plano en y = 0");
    check(physics.sphereCast(origin, 0.3f, forward, 100.0f, hit, solid_only) && hit.entity == wall &&
              std::abs(hit.distance - 9.45f) < 0.05f,
          "sphereCast toca la pared a la distancia correcta");
    const auto near_wall = physics.overlapSphere(Vec3{0.0f, 1.0f, -4.0f}, 1.0f);
    check(near_wall.size() == 1 && near_wall[0] == wall, "overlapSphere encuentra la pared");
    const auto box_hits = physics.overlapBox(Vec3{0.0f, 1.0f, -3.5f}, Vec3{0.5f, 0.5f, 2.0f}, core::Quat{});
    check(box_hits.size() == 2, "overlapBox encuentra pared y sensor");
    QueryFilter ignore_wall;
    ignore_wall.ignore = wall;
    ignore_wall.triggers = QueryTriggers::Ignore;
    check(!physics.raycast(origin, forward, 100.0f, hit, ignore_wall), "QueryFilter::ignore descarta una entidad");

    // Cambiar la capa en marcha rehace el cuerpo.
    ghost.setWorldPosition(Vec3{0.0f, 3.0f, 0.0f});
    ghost.get<ecs::EntityInfo>().layer = 0;
    physics.setLinearVelocity(ghost, Vec3{});
    run(physics, world, 2.0f);
    check(std::abs(ghost.worldPosition().y - 0.5f) < 0.05f, "al volver a Default choca con el suelo");
}

void testLayerOverrides() {
    std::printf("Anular capas (incluir / excluir)\n");
    ecs::World world;
    PhysicsSettings settings;
    settings.layer_names[9] = "Fantasma";
    settings.setLayersCollide(9, 0, false);  // la matriz: Fantasma no choca con Default
    makeFloor(world);
    // Fantasma que incluye Default: choca con el suelo aunque la matriz diga que no.
    ecs::Entity included = makeBox(world, "Incluida", Vec3{0.0f, 3.0f, 0.0f});
    included.get<ecs::EntityInfo>().layer = 9;
    included.get<Rigidbody>().include_layers = layerBit(0);
    // Default que excluye Default: atraviesa el suelo aunque la matriz diga que si.
    ecs::Entity excluded = makeBox(world, "Excluida", Vec3{4.0f, 3.0f, 0.0f});
    excluded.get<Rigidbody>().exclude_layers = layerBit(0);
    // Excluir gana a incluir.
    ecs::Entity both = makeBox(world, "Ambas", Vec3{8.0f, 3.0f, 0.0f});
    both.get<Rigidbody>().include_layers = layerBit(0);
    both.get<BoxCollider>().material.exclude_layers = layerBit(0);
    // Un trigger que excluye la capa de la caja que lo cruza no la detecta.
    ecs::Entity zone = world.create("Zona");
    zone.setWorldPosition(Vec3{12.0f, 1.5f, 0.0f});
    BoxCollider& zone_box = zone.add<BoxCollider>();
    zone_box.size = Vec3{3.0f, 1.0f, 3.0f};
    zone_box.material.is_trigger = true;
    zone_box.material.exclude_layers = layerBit(0);
    makeBox(world, "Cruza", Vec3{12.0f, 4.0f, 0.0f});

    PhysicsSystem physics;
    physics.setSettings(settings);
    physics.start(world);
    std::map<PhysicsEventType, int> counts;
    run(physics, world, 2.0f, &counts);
    check(std::abs(included.worldPosition().y - 0.5f) < 0.05f, "Incluir: choca con una capa que la matriz no permite");
    check(excluded.worldPosition().y < -2.0f, "Excluir: atraviesa una capa que la matriz permite");
    check(both.worldPosition().y < -2.0f, "Excluir gana a Incluir");
    check(counts[PhysicsEventType::TriggerEnter] == 0, "un trigger que excluye la capa no la detecta");

    // Quitar la exclusion en marcha rehace el cuerpo y vuelve a chocar.
    excluded.get<Rigidbody>().exclude_layers = 0;
    excluded.setWorldPosition(Vec3{4.0f, 3.0f, 0.0f});
    physics.setLinearVelocity(excluded, Vec3{});
    run(physics, world, 2.0f);
    check(std::abs(excluded.worldPosition().y - 0.5f) < 0.05f, "sin la exclusion vuelve a chocar");
}

void testKinematicAndForces() {
    std::printf("Cinematicos, fuerzas y restricciones\n");
    ecs::World world;
    makeFloor(world);
    ecs::Entity pusher = makeBox(world, "Empujador", Vec3{-3.0f, 0.5f, 0.0f}, BodyType::Kinematic);
    ecs::Entity target = makeBox(world, "Objetivo", Vec3{0.0f, 0.5f, 0.0f});
    ecs::Entity locked = makeBox(world, "Bloqueado", Vec3{6.0f, 3.0f, 0.0f});
    locked.get<Rigidbody>().lock_position_y = true;
    PhysicsSystem physics;
    physics.start(world);
    run(physics, world, 0.5f);
    std::map<PhysicsEventType, int> counts;
    for (int i = 0; i < 120; ++i) {
        pusher.setWorldPosition(pusher.worldPosition() + Vec3{0.05f, 0.0f, 0.0f});
        physics.update(world, 1.0f / 60.0f);
        for (const PhysicsEvent& e : physics.events()) ++counts[e.type];
    }
    check(target.worldPosition().x > 1.5f, "el cinematico empuja al dinamico");
    check(counts[PhysicsEventType::CollisionEnter] >= 1, "el empujon da CollisionEnter");
    check(std::abs(locked.worldPosition().y - 3.0f) < 1e-3f, "congelar posicion Y lo mantiene en el aire");

    ecs::Entity ball = world.create("Bola");
    ball.setWorldPosition(Vec3{0.0f, 0.5f, 10.0f});
    ball.add<SphereCollider>();
    ball.add<Rigidbody>().mass = 2.0f;
    run(physics, world, 0.2f);
    physics.addForce(ball, Vec3{0.0f, 0.0f, 3.0f}, ForceMode::VelocityChange);
    check(std::abs(physics.linearVelocity(ball).z - 3.0f) < 1e-3f, "VelocityChange = 3 m/s sin importar la masa");
    physics.addForce(ball, Vec3{0.0f, 0.0f, 4.0f}, ForceMode::Impulse);
    check(std::abs(physics.linearVelocity(ball).z - 5.0f) < 1e-3f, "Impulse / masa (2 kg) = +2 m/s");
    physics.sleep(ball);
    check(physics.isSleeping(ball), "dormir un cuerpo");
    physics.wakeUp(ball);
    check(!physics.isSleeping(ball), "despertarlo");
}

void testParticles() {
    std::printf("Particulas que chocan\n");
    ecs::World world;
    makeFloor(world);
    ecs::Entity emitter = world.create("Chispas");
    emitter.setWorldPosition(Vec3{0.0f, 2.0f, 0.0f});
    ParticleSystem& ps = emitter.add<ParticleSystem>();
    ps.rate = 200.0f;
    ps.speed_min = ps.speed_max = 1.0f;
    ps.lifetime_min = ps.lifetime_max = 4.0f;
    ps.bounce = 0.5f;
    ecs::Entity roof = world.create("Techo");  // una capa con la que no chocan
    roof.setWorldPosition(Vec3{0.0f, 1.0f, 0.0f});
    roof.add<BoxCollider>().size = Vec3{0.2f, 0.1f, 0.2f};
    roof.get<ecs::EntityInfo>().layer = 3;
    ps.collides_with = ~layerBit(3);

    PhysicsSystem physics;
    physics.start(world);
    ParticleWorld particles;
    int particle_events = 0;
    bool hit_floor = false;
    bool hit_roof = false;
    physics.addListener([&](const PhysicsEvent& e) {
        if (e.type != PhysicsEventType::ParticleCollision) return;
        ++particle_events;
        hit_floor = hit_floor || e.b.name() == "Suelo";
        hit_roof = hit_roof || e.b == roof;
    });
    float lowest = 100.0f;
    for (int i = 0; i < 180; ++i) {
        physics.update(world, 1.0f / 60.0f);
        particles.update(world, 1.0f / 60.0f, &physics);
        const gfx::ParticleDrawList list = particles.drawList(Vec3{0.0f, 2.0f, 10.0f});
        for (const auto& p : list.additive) lowest = std::min(lowest, p.position.y);
    }
    check(particles.particleCount() > 100, "el emisor emite");
    check(particle_events > 0 && hit_floor, "eventos ParticleCollision contra el suelo");
    check(!hit_roof, "la mascara de capas del modulo de colision se respeta");
    check(lowest > -0.01f, "ninguna particula atraviesa el suelo");
    check(particles.collisionCount() > 0, "contador de choques");
}

void testSerialization() {
    std::printf("Guardar y leer componentes de fisica\n");
    physics::registerPhysicsComponents();
    ecs::World world;
    ecs::Entity e = world.create("Objeto");
    Rigidbody& rb = e.add<Rigidbody>();
    rb.type = BodyType::Kinematic;
    rb.mass = 7.0f;
    CapsuleCollider& capsule = e.add<CapsuleCollider>();
    capsule.axis = CapsuleAxis::Z;
    capsule.material.is_trigger = true;
    capsule.material.bounciness = 0.75f;
    ParticleSystem& ps = e.add<ParticleSystem>();
    ps.collides_with = layerBit(31) | layerBit(0);
    const std::string json = ecs::serializeWorld(world);
    ecs::World copy;
    ecs::deserializeWorld(copy, json);
    const ecs::Entity c = copy.findByName("Objeto");
    check(c.valid() && c.has<Rigidbody>() && c.get<Rigidbody>().type == BodyType::Kinematic &&
              c.get<Rigidbody>().mass == 7.0f,
          "Rigidbody de ida y vuelta");
    check(c.valid() && c.has<CapsuleCollider>() && c.get<CapsuleCollider>().axis == CapsuleAxis::Z &&
              c.get<CapsuleCollider>().material.is_trigger && c.get<CapsuleCollider>().material.bounciness == 0.75f,
          "CapsuleCollider con su material");
    check(c.valid() && c.has<ParticleSystem>() && c.get<ParticleSystem>().collides_with == (layerBit(31) | layerBit(0)),
          "mascara de capas (con el bit 31) de ida y vuelta");

    PhysicsSettings settings;
    settings.layer_names[12] = "Enemigos";
    settings.setLayersCollide(12, 12, false);
    settings.gravity = Vec3{0.0f, -3.0f, 0.0f};
    const std::filesystem::path file = std::filesystem::temp_directory_path() / "cramion_physics_test.json";
    PhysicsSettings loaded;
    check(savePhysicsSettings(file, settings) && loadPhysicsSettings(file, loaded), "guardar y leer Physics.json");
    check(loaded.layer_names[12] == "Enemigos" && !loaded.layersCollide(12, 12) && loaded.layersCollide(12, 0) &&
              loaded.gravity.y == -3.0f,
          "capas, matriz y gravedad leidas");
    std::filesystem::remove(file);
}

// Tela (soft body de Jolt): una sabana cae sobre una caja y se queda encima
// (no la atraviesa) con los bordes colgando; una cortina fijada sigue a su
// entidad; el viento empuja una bandera; resetCloth la devuelve a su sitio.
void testCloth() {
    std::printf("Tela\n");
    {
        ecs::World world;
        ecs::Entity box = world.create("Caja");
        box.add<BoxCollider>().size = Vec3{1.0f, 1.0f, 1.0f};  // arriba en y = 0.5
        ecs::Entity sheet = world.create("Sabana");
        Cloth& cloth = sheet.add<Cloth>();
        cloth.pin = ClothPin::None;
        cloth.width = cloth.height = 2.0f;
        cloth.segments_x = cloth.segments_y = 16;
        cloth.bending = 0.05f;
        sheet.setLocalEulerDegrees(Vec3{-90.0f, 0.0f, 0.0f});  // tumbada
        sheet.setLocalPosition(Vec3{0.0f, 1.5f, 0.0f});
        PhysicsSystem physics;
        physics.start(world);
        for (int i = 0; i < 180; ++i) physics.update(world, 1.0f / 60.0f);
        const auto& rt = sheet.get<Cloth>().runtime.ptr;
        check(rt && rt->simulated && rt->positions.size() == 17u * 17u, "la tela se simula (17x17 particulas)");
        if (rt && rt->positions.size() == 17u * 17u) {
            const Vec3 middle = rt->positions[8 * 17 + 8];
            const Vec3 corner = rt->positions[0];
            check(middle.y > 0.45f && middle.y < 0.7f, "el centro queda encima de la caja (no la atraviesa)");
            check(corner.y < 0.2f, "las esquinas cuelgan por los lados");
        }
        physics.stop();
    }
    {
        ecs::World world;
        ecs::Entity curtain = world.create("Cortina");
        Cloth& cloth = curtain.add<Cloth>();
        cloth.pin = ClothPin::TopEdge;
        curtain.setLocalPosition(Vec3{0.0f, 3.0f, 0.0f});
        PhysicsSystem physics;
        physics.start(world);
        for (int i = 0; i < 30; ++i) physics.update(world, 1.0f / 60.0f);
        // Se lleva 2 m a la derecha en un segundo y se deja quieta.
        for (int i = 1; i <= 60; ++i) {
            curtain.setLocalPosition(Vec3{2.0f * static_cast<float>(i) / 60.0f, 3.0f, 0.0f});
            physics.update(world, 1.0f / 60.0f);
        }
        for (int i = 0; i < 240; ++i) physics.update(world, 1.0f / 60.0f);
        const auto& rt = curtain.get<Cloth>().runtime.ptr;
        const int nx = cloth.particlesX();
        const Vec3 top_left = rt->positions[0];
        check(std::abs(top_left.x - (2.0f - 1.0f)) < 0.05f && std::abs(top_left.y - 4.0f) < 0.05f,
              "las particulas fijadas siguen a la entidad");
        const Vec3 bottom = rt->positions[static_cast<std::size_t>(cloth.particleCount() - nx / 2 - 1)];
        check(bottom.y < 2.2f && bottom.y > 1.5f, "la cortina cuelga sin estirarse de mas");

        // Viento: la bandera se va hacia +Z.
        cloth.wind = Vec3{0.0f, 0.0f, 10.0f};
        for (int i = 0; i < 120; ++i) physics.update(world, 1.0f / 60.0f);
        check(rt->positions[static_cast<std::size_t>(cloth.particleCount() - nx / 2 - 1)].z > 0.3f, "el viento la empuja");

        rt->reset_requested = true;
        cloth.wind = Vec3{};
        physics.update(world, 1.0f / 60.0f);
        physics.update(world, 1.0f / 60.0f);
        check(std::abs(rt->positions[static_cast<std::size_t>(cloth.particleCount() - 1)].z) < 0.1f, "resetCloth la devuelve a su sitio");
        physics.stop();
        check(!rt->simulated, "al parar, sin simulacion");
    }
    {
        // Render: cada vertice de la rejilla (skinning, un hueso por
        // particula) cae en su particula y la normal sigue a la tela, con la
        // entidad movida y girada.
        Cloth cloth;
        cloth.segments_x = cloth.segments_y = 4;
        const asset::ModelData model = clothModel(cloth);
        check(model.vertices.size() == 2u * 25u && model.bones.size() == 25u, "modelo: doble cara y un hueso por particula");
        ecs::World world;
        ecs::Entity e = world.create("Tela");
        e.setLocalPosition(Vec3{5.0f, 1.0f, -2.0f});
        e.setLocalEulerDegrees(Vec3{0.0f, 90.0f, 0.0f});
        const core::Mat4 entity_world = e.worldMatrix();
        // Tela doblada: la mitad de abajo hacia +X del mundo.
        std::vector<Vec3> positions = clothRestPositions(cloth);
        for (Vec3& p : positions) {
            p = ecs::transformPoint(entity_world, p);
            if (p.y < 1.0f) p.x += (1.0f - p.y);
        }
        std::vector<core::Mat4> globals;
        clothBoneGlobals(cloth, entity_world, positions, globals);
        float worst = 0.0f;
        for (std::size_t v = 0; v < 25; ++v) {
            const asset::SkinnedVertex& vertex = model.vertices[v];
            const core::Mat4 bone = globals[vertex.joints[0]] * model.bones[vertex.joints[0]].offset;
            const Vec3 skinned = ecs::transformPoint(entity_world * bone, vertex.position);
            worst = std::max(worst, core::length(skinned - positions[v]));
        }
        check(worst < 1e-3f, "el skinning pone cada vertice en su particula");
        std::vector<Vec3> normals;
        clothNormals(cloth, positions, normals);
        const core::Mat4 bone = globals[2] * model.bones[2].offset;  // fila de arriba (plana)
        const Vec3 n = core::normalize(ecs::transformDirection(entity_world * bone, model.vertices[2].normal));
        check(core::dot(n, normals[2]) > 0.99f && std::abs(n.x - 1.0f) < 0.01f, "la normal de delante gira con la entidad (+X)");
    }
}

// Cuerpo blando: una pelota cae al suelo, no lo atraviesa, se aplasta un
// poco pero guarda el volumen (mas presion = menos aplastada), la entidad va
// con ella, los empujones la mueven y el render pone cada vertice en su
// particula.
void testSoftBody() {
    std::printf("Cuerpo blando\n");
    const auto drop = [](float pressure, float& height, float& lowest, Vec3& entity_position) {
        ecs::World world;
        makeFloor(world);
        ecs::Entity ball = world.create("Pelota");
        SoftBody& soft = ball.add<SoftBody>();
        soft.size = Vec3{1.0f, 1.0f, 1.0f};
        soft.pressure = pressure;
        ball.setLocalPosition(Vec3{0.0f, 2.0f, 0.0f});
        PhysicsSystem physics;
        physics.start(world);
        for (int i = 0; i < 240; ++i) physics.update(world, 1.0f / 60.0f);
        const auto& rt = ball.get<SoftBody>().runtime.ptr;
        float lo = 1e9f, hi = -1e9f;
        for (const Vec3& p : rt->positions) {
            lo = std::min(lo, p.y);
            hi = std::max(hi, p.y);
        }
        height = hi - lo;
        lowest = lo;
        entity_position = ball.worldPosition();
        physics.stop();
    };
    float firm_height = 0, firm_low = 0, soft_height = 0, soft_low = 0;
    Vec3 firm_entity{}, soft_entity{};
    drop(3.0f, firm_height, firm_low, firm_entity);
    drop(0.2f, soft_height, soft_low, soft_entity);
    check(firm_low > -0.05f && soft_low > -0.05f, "no atraviesa el suelo");
    check(firm_height > 0.75f && firm_height < 1.05f, "con presion guarda casi toda su forma");
    check(soft_height < firm_height - 0.05f, "con poca presion se aplasta mas (gelatina)");
    check(std::abs(firm_entity.y - firm_height * 0.5f) < 0.2f && std::abs(firm_entity.x) < 0.1f,
          "la entidad va al centro del cuerpo");

    {
        ecs::World world;
        makeFloor(world);
        ecs::Entity jelly = world.create("Gelatina");
        SoftBody& soft = jelly.add<SoftBody>();
        soft.shape = SoftBodyShape::Cube;
        soft.resolution = 4;
        jelly.setLocalPosition(Vec3{0.0f, 0.6f, 0.0f});
        PhysicsSystem physics;
        physics.start(world);
        for (int i = 0; i < 60; ++i) physics.update(world, 1.0f / 60.0f);
        const float before = jelly.worldPosition().y;
        soft.runtime.ptr->pending_velocity = Vec3{0.0f, 6.0f, 0.0f};
        for (int i = 0; i < 15; ++i) physics.update(world, 1.0f / 60.0f);
        check(jelly.worldPosition().y > before + 0.4f, "addSoftBodyImpulse la lanza hacia arriba");

        // Render: cada vertice sigue a su particula.
        const SoftBodyMesh mesh = softBodyMesh(soft);
        const asset::ModelData model = softBodyModel(soft);
        check(model.bones.size() == mesh.particles.size() && mesh.particles.size() == 6u * 25u - 12u * 3u - 16u,
              "cubo 4x4: particulas soldadas en las aristas");
        const core::Mat4 world_matrix = jelly.worldMatrix();
        std::vector<core::Mat4> globals;
        softBodyBoneGlobals(mesh, world_matrix, soft.runtime.ptr->positions, globals);
        float worst = 0.0f;
        for (const asset::SkinnedVertex& v : model.vertices) {
            const core::Mat4 bone = globals[v.joints[0]] * model.bones[v.joints[0]].offset;
            const Vec3 skinned = ecs::transformPoint(world_matrix * bone, v.position);
            worst = std::max(worst, core::length(skinned - soft.runtime.ptr->positions[v.joints[0]]));
        }
        check(worst < 1e-3f, "el skinning pone cada vertice en su particula");
        physics.stop();
    }
}

}  // namespace

ecs::Entity makeCharacter(ecs::World& world, const Vec3& feet, bool keyboard = false) {
    ecs::Entity c = world.create("Personaje");
    c.setWorldPosition(feet);
    CharacterController& cc = c.add<CharacterController>();
    cc.keyboard = keyboard;
    return c;
}

ecs::Entity makeStaticBox(ecs::World& world, const char* name, const Vec3& center, const Vec3& size) {
    ecs::Entity box = world.create(name);
    box.setWorldPosition(center);
    box.add<BoxCollider>().size = size;
    return box;
}

void testCharacterController() {
    std::printf("Character Controller\n");
    {
        // Cae, se posa, anda, choca con la pared y da sus eventos.
        ecs::World world;
        makeFloor(world);
        ecs::Entity wall = makeStaticBox(world, "Pared", Vec3{6.0f, 2.0f, 0.0f}, Vec3{1.0f, 4.0f, 6.0f});
        ecs::Entity hero = makeCharacter(world, Vec3{0.0f, 3.0f, 0.0f});
        PhysicsSystem physics;
        physics.start(world);
        std::map<PhysicsEventType, int> counts;
        bool wall_hit = false;
        physics.addEntityListener(hero, [&](const PhysicsEvent& e) {
            if (e.type == PhysicsEventType::CollisionEnter && e.b == wall) wall_hit = true;
        });
        run(physics, world, 2.0f, &counts);
        check(physics.isCharacter(hero), "el CharacterController crea su personaje al simular");
        check(std::abs(hero.worldPosition().y) < 0.06f, "cae y se posa con los pies en el suelo (y ~ 0)");
        check(physics.characterState(hero).grounded, "isGrounded en el suelo");
        check(counts[PhysicsEventType::CollisionEnter] >= 1, "CollisionEnter al tocar el suelo");

        physics.setCharacterInput(hero, Vec3{1.0f, 0.0f, 0.0f});
        run(physics, world, 1.0f);
        const float walked = hero.worldPosition().x;
        check(walked > 3.0f && walked < 4.5f, "anda a su velocidad (4 m/s, con aceleracion)");
        check(std::abs(physics.linearVelocity(hero).x - 4.0f) < 0.3f, "linearVelocity da la del personaje");
        run(physics, world, 2.0f);
        const float stop = 6.0f - 0.5f - 0.4f;  // cara de la pared - radio
        check(hero.worldPosition().x < stop + 0.01f && hero.worldPosition().x > stop - 0.1f,
              "la pared lo para (no la atraviesa)");
        check((physics.characterState(hero).collision_flags & PhysicsSystem::kCollidedSides) != 0,
              "collision_flags marca Sides contra la pared");
        check(wall_hit, "CollisionEnter con la pared (a = el personaje)");
        // Desliza a lo largo de la pared en diagonal.
        physics.setCharacterInput(hero, Vec3{1.0f, 0.0f, 1.0f});
        const float z0 = hero.worldPosition().z;
        run(physics, world, 0.5f);
        check(hero.worldPosition().z - z0 > 0.8f, "en diagonal contra la pared, desliza por ella");

        // Lo ven los rayos.
        RaycastHit hit;
        const Vec3 p = hero.worldPosition();
        check(physics.raycast(p + Vec3{0.0f, 1.0f, -5.0f}, Vec3{0.0f, 0.0f, 1.0f}, 10.0f, hit) && hit.entity == hero,
              "un rayo toca al personaje (su inner body)");
        QueryFilter skip;
        skip.ignore = hero;
        check(!physics.raycast(p + Vec3{0.0f, 1.0f, -5.0f}, Vec3{0.0f, 0.0f, 1.0f}, 10.0f, hit, skip) || hit.entity != hero,
              "QueryFilter::ignore lo salta");

        // Salto: hasta su altura de salto.
        physics.setCharacterInput(hero, Vec3{});
        run(physics, world, 0.5f);
        check(physics.characterJump(hero), "puede saltar en el suelo");
        float top = 0.0f;
        for (int i = 0; i < 120; ++i) {
            physics.update(world, 1.0f / 60.0f);
            top = std::max(top, hero.worldPosition().y);
        }
        check(top > 1.05f && top < 1.35f, "el salto sube su altura de salto (1.2 m)");
        check(physics.characterState(hero).grounded, "vuelve a posarse tras el salto");
    }
    {
        // Escalones: sube los bajos, no los altos.
        ecs::World world;
        makeFloor(world);
        makeStaticBox(world, "Escalon", Vec3{3.0f, 0.15f, 0.0f}, Vec3{2.0f, 0.3f, 4.0f});
        makeStaticBox(world, "Muro bajo", Vec3{3.0f, 0.4f, 8.0f}, Vec3{2.0f, 0.8f, 4.0f});
        ecs::Entity a = makeCharacter(world, Vec3{0.0f, 0.0f, 0.0f});
        ecs::Entity b = makeCharacter(world, Vec3{0.0f, 0.0f, 8.0f});
        PhysicsSystem physics;
        physics.start(world);
        run(physics, world, 0.3f);
        physics.setCharacterInput(a, Vec3{1.0f, 0.0f, 0.0f});
        physics.setCharacterInput(b, Vec3{1.0f, 0.0f, 0.0f});
        run(physics, world, 0.9f);
        check(std::abs(a.worldPosition().y - 0.3f) < 0.06f && a.worldPosition().x > 2.2f,
              "sube solo un escalon de 0.3 m (altura de escalon 0.35)");
        check(b.worldPosition().x < 2.0f && b.worldPosition().y < 0.1f, "un escalon de 0.8 m lo para");
        run(physics, world, 1.0f);
        check(std::abs(a.worldPosition().y) < 0.06f, "al bajar del escalon vuelve al suelo pegado");
    }
    {
        // Rampas: la suave se sube, la empinada no.
        ecs::World world;
        makeFloor(world);
        const auto ramp = [&](const char* name, float degrees, float z) {
            ecs::Entity r = makeStaticBox(world, name, Vec3{4.0f, 0.0f, z}, Vec3{6.0f, 0.4f, 3.0f});
            r.setLocalEulerDegrees(Vec3{0.0f, 0.0f, degrees});
        };
        ramp("Rampa suave", 25.0f, 0.0f);
        ramp("Rampa empinada", 60.0f, 8.0f);
        ecs::Entity soft = makeCharacter(world, Vec3{0.0f, 0.0f, 0.0f});
        ecs::Entity steep = makeCharacter(world, Vec3{0.0f, 0.0f, 8.0f});
        PhysicsSystem physics;
        physics.start(world);
        run(physics, world, 0.3f);
        physics.setCharacterInput(soft, Vec3{1.0f, 0.0f, 0.0f});
        physics.setCharacterInput(steep, Vec3{1.0f, 0.0f, 0.0f});
        run(physics, world, 1.5f);
        check(soft.worldPosition().y > 0.6f, "sube la rampa de 25 grados");
        check(steep.worldPosition().y < 0.6f, "no sube la rampa de 60 grados (pendiente maxima 45)");
    }
    {
        // Empuja Rigidbody, entra en triggers y sigue a una plataforma.
        ecs::World world;
        makeFloor(world);
        ecs::Entity crate = makeBox(world, "Caja", Vec3{2.0f, 0.5f, 0.0f});
        crate.get<Rigidbody>().mass = 5.0f;
        ecs::Entity zone = makeStaticBox(world, "Zona", Vec3{0.0f, 1.0f, 6.0f}, Vec3{2.0f, 2.0f, 2.0f});
        zone.get<BoxCollider>().material.is_trigger = true;
        ecs::Entity platform = makeBox(world, "Plataforma", Vec3{20.0f, 1.0f, 0.0f}, BodyType::Kinematic);
        platform.get<BoxCollider>().size = Vec3{4.0f, 0.2f, 4.0f};
        ecs::Entity pusher = makeCharacter(world, Vec3{0.0f, 0.0f, 0.0f});
        ecs::Entity walker = makeCharacter(world, Vec3{0.0f, 0.0f, 3.0f});
        ecs::Entity rider = makeCharacter(world, Vec3{20.0f, 1.2f, 0.0f});
        PhysicsSystem physics;
        physics.start(world);
        bool entered = false;
        physics.addEntityListener(zone, [&](const PhysicsEvent& e) {
            if (e.type == PhysicsEventType::TriggerEnter && e.b == walker) entered = true;
        });
        run(physics, world, 0.5f);
        physics.setCharacterInput(pusher, Vec3{1.0f, 0.0f, 0.0f});
        physics.setCharacterInput(walker, Vec3{0.0f, 0.0f, 1.0f});
        const float rider_y = rider.worldPosition().y;
        for (int i = 0; i < 90; ++i) {
            platform.setWorldPosition(Vec3{20.0f + 3.0f * static_cast<float>(i + 1) / 60.0f, 1.0f, 0.0f});
            physics.update(world, 1.0f / 60.0f);
        }
        check(crate.worldPosition().x > 3.0f, "empuja la caja dinamica");
        check(entered, "entra en el trigger (TriggerEnter con b = el personaje)");
        check(rider.worldPosition().x > 23.5f && std::abs(rider.worldPosition().y - rider_y) < 0.1f,
              "de pie sobre una plataforma cinematica, se mueve con ella");
    }
    {
        // Manual (Move de Unity) y agacharse bajo un techo.
        ecs::World world;
        makeFloor(world);
        makeStaticBox(world, "Pared", Vec3{0.0f, 2.0f, -4.0f}, Vec3{6.0f, 4.0f, 1.0f});
        makeStaticBox(world, "Techo bajo", Vec3{8.0f, 1.65f, 0.0f}, Vec3{4.0f, 0.3f, 4.0f});
        ecs::Entity manual = makeCharacter(world, Vec3{0.0f, 0.0f, 0.0f});
        manual.get<CharacterController>().movement = CharacterMovement::Manual;
        ecs::Entity crouch = makeCharacter(world, Vec3{4.0f, 0.0f, 0.0f});
        PhysicsSystem physics;
        physics.start(world);
        run(physics, world, 0.2f);
        const float y0 = manual.worldPosition().y;
        const std::uint32_t flags = physics.moveCharacter(world, manual, Vec3{0.0f, 0.0f, -10.0f});
        check(std::abs(manual.worldPosition().z - (-3.5f + 0.4f)) < 0.1f, "move() avanza hasta la pared y se para");
        check((flags & PhysicsSystem::kCollidedSides) != 0, "move() devuelve Sides");
        run(physics, world, 0.5f);
        check(std::abs(manual.worldPosition().y - y0) < 0.01f, "en Manual no hay gravedad propia");

        physics.setCharacterCrouch(crouch, true);
        physics.setCharacterInput(crouch, Vec3{1.0f, 0.0f, 0.0f});
        run(physics, world, 2.0f);
        check(physics.characterState(crouch).crouching, "se agacha");
        check(crouch.worldPosition().x > 6.5f, "agachado pasa bajo el techo de 1.5 m");
        physics.setCharacterInput(crouch, Vec3{});
        physics.setCharacterCrouch(crouch, false);
        run(physics, world, 0.3f);
        check(physics.characterState(crouch).crouching, "bajo el techo no puede levantarse");
    }
    {
        // Se guarda y se lee con la escena.
        ecs::World world;
        ecs::Entity c = makeCharacter(world, Vec3{1.0f, 2.0f, 3.0f});
        c.get<CharacterController>().jump_height = 2.5f;
        c.get<CharacterController>().movement = CharacterMovement::Manual;
        const std::filesystem::path file = std::filesystem::temp_directory_path() / "cramion_character_test.crscene";
        std::string error;
        check(ecs::saveScene(world, file, &error), "guardar escena con CharacterController");
        ecs::World loaded;
        check(ecs::loadScene(loaded, file, &error), "leerla");
        bool found = false;
        for (const entt::entity h : loaded.registry().view<CharacterController>()) {
            const CharacterController& cc = loaded.registry().get<CharacterController>(h);
            found = std::abs(cc.jump_height - 2.5f) < 1e-4f && cc.movement == CharacterMovement::Manual;
        }
        check(found, "conserva sus campos");
        std::filesystem::remove(file);
    }
}

// Physics.IgnoreCollision: parejas que no chocan (cuerpos y la capsula de
// un personaje, como el Jugador VR con lo que coge).
void testIgnoreCollision() {
    std::printf("Ignorar colisiones\n");
    {
        // Una caja cae sobre otra: con la pareja ignorada la atraviesa.
        ecs::World world;
        makeFloor(world);
        ecs::Entity bottom = makeBox(world, "Abajo", Vec3{0.0f, 0.5f, 0.0f}, BodyType::Static);
        ecs::Entity falling = makeBox(world, "Cae", Vec3{0.0f, 3.0f, 0.0f});
        ecs::Entity stacked = makeBox(world, "Se apila", Vec3{3.0f, 3.0f, 0.0f});
        makeBox(world, "Abajo 2", Vec3{3.0f, 0.5f, 0.0f}, BodyType::Static);
        PhysicsSystem physics;
        physics.start(world);
        physics.ignoreCollision(falling, bottom);
        run(physics, world, 2.0f);
        check(physics.collisionIgnored(bottom, falling) && falling.worldPosition().y < 0.7f,
              "con la pareja ignorada cae a traves de la caja (hasta el suelo)");
        check(stacked.worldPosition().y > 1.3f, "sin ignorar se queda encima");
    }
    {
        // Un Character Controller anda contra una caja dinamica: la atraviesa
        // sin empujarla; ignorar despues de tocarla tambien la suelta.
        ecs::World world;
        makeFloor(world);
        ecs::Entity crate = makeBox(world, "Caja", Vec3{2.0f, 0.5f, 0.0f});
        crate.get<Rigidbody>().mass = 5.0f;
        ecs::Entity walker = makeCharacter(world, Vec3{0.0f, 0.0f, 0.0f});
        PhysicsSystem physics;
        physics.start(world);
        physics.ignoreCollision(walker, crate);
        run(physics, world, 0.3f);
        physics.setCharacterInput(walker, Vec3{1.0f, 0.0f, 0.0f});
        run(physics, world, 1.5f);
        check(walker.worldPosition().x > 3.0f && std::abs(crate.worldPosition().x - 2.0f) < 0.05f,
              "el personaje atraviesa la caja sin empujarla");
        physics.ignoreCollision(walker, crate, false);
        check(!physics.collisionIgnored(walker, crate), "false lo deshace");
    }
}


// Colliders que se ajustan al AABB de la malla (como al anadirlos en Unity).
void testFitColliders() {
    std::printf("-- Ajustar colliders a la malla --\n");
    ecs::World world;
    PhysicsSystem physics;
    // Malla de 4 x 2 x 1 m desplazada (centro en (1, 1.5, -0.5)).
    const auto make_mesh = [](const Vec3& lo, const Vec3& hi) {
        auto mesh = std::make_shared<ecs::Mesh>();
        for (int i = 0; i < 8; ++i) mesh->vertices.push_back(Vec3{(i & 1) ? hi.x : lo.x, (i & 2) ? hi.y : lo.y, (i & 4) ? hi.z : lo.z});
        return mesh;
    };
    ecs::Entity e = world.create("Caja");
    e.add<ecs::MeshRenderer>().mesh = make_mesh(Vec3{-1.0f, 0.5f, -1.0f}, Vec3{3.0f, 2.5f, 0.0f});
    e.add<BoxCollider>();
    check(physics.fitColliderToMesh(e), "fitColliderToMesh con una malla");
    const BoxCollider& box = e.get<BoxCollider>();
    check(std::abs(box.size.x - 4.0f) < 1e-4f && std::abs(box.size.y - 2.0f) < 1e-4f && std::abs(box.size.z - 1.0f) < 1e-4f,
          "la caja mide lo que su malla (4 x 2 x 1)");
    check(std::abs(box.center.x - 1.0f) < 1e-4f && std::abs(box.center.y - 1.5f) < 1e-4f && std::abs(box.center.z + 0.5f) < 1e-4f,
          "y esta centrada en ella");
    // La escala del Transform la multiplica despues (no se mete en el tamano).
    e.setLocalScale(Vec3{2.0f, 2.0f, 2.0f});
    physics.fitColliderToMesh(e);
    check(std::abs(e.get<BoxCollider>().size.x - 4.0f) < 1e-4f, "la escala no cambia el tamano local (la aplica la fisica)");
    // Esfera y capsula.
    ecs::Entity s = world.create("Esfera");
    s.add<ecs::MeshRenderer>().mesh = make_mesh(Vec3{-0.5f, 0.0f, -0.5f}, Vec3{0.5f, 3.0f, 0.5f});
    s.add<SphereCollider>();
    s.add<CapsuleCollider>();
    physics.fitColliderToMesh(s);
    check(std::abs(s.get<SphereCollider>().radius - 1.5f) < 1e-4f && std::abs(s.get<SphereCollider>().center.y - 1.5f) < 1e-4f,
          "esfera: la mayor media medida y el centro de la caja");
    const CapsuleCollider& cap = s.get<CapsuleCollider>();
    check(cap.axis == CapsuleAxis::Y && std::abs(cap.height - 3.0f) < 1e-4f && std::abs(cap.radius - 0.5f) < 1e-4f,
          "capsula: a lo largo del eje mas largo (Y, 3 m, radio 0.5)");
    ecs::Entity log = world.create("Tronco");
    log.add<ecs::MeshRenderer>().mesh = make_mesh(Vec3{-2.0f, -0.3f, -0.3f}, Vec3{2.0f, 0.3f, 0.3f});
    log.add<CapsuleCollider>();
    physics.fitColliderToMesh(log);
    check(log.get<CapsuleCollider>().axis == CapsuleAxis::X && std::abs(log.get<CapsuleCollider>().height - 4.0f) < 1e-4f,
          "capsula tumbada: eje X");
    // Sin malla propia: las de los hijos en el espacio del padre (giro y escala incluidos).
    ecs::Entity root = world.create("Raiz");
    root.setWorldPosition(Vec3{10.0f, 0.0f, 0.0f});
    ecs::Entity child = world.create("Hijo", root);
    child.setLocalPosition(Vec3{0.0f, 1.0f, 0.0f});
    child.setLocalEulerDegrees(Vec3{0.0f, 90.0f, 0.0f});
    child.setLocalScale(Vec3{2.0f, 1.0f, 1.0f});
    child.add<ecs::MeshRenderer>().mesh = make_mesh(Vec3{-1.0f, 0.0f, -0.25f}, Vec3{1.0f, 1.0f, 0.25f});
    Vec3 lo{};
    Vec3 hi{};
    check(physics.localMeshBounds(root, lo, hi), "localMeshBounds junta las mallas de los hijos");
    // El hijo mide 4 x 1 x 0.5 (escala 2 en X) y girado 90 grados queda a lo largo de Z.
    check(std::abs((hi.z - lo.z) - 4.0f) < 1e-3f && std::abs((hi.x - lo.x) - 0.5f) < 1e-3f && std::abs(lo.y - 1.0f) < 1e-3f,
          "con el giro y la escala del hijo");
    root.add<BoxCollider>();
    check(physics.fitColliderToMesh(root, "BoxCollider") && std::abs(root.get<BoxCollider>().size.z - 4.0f) < 1e-3f,
          "la caja del padre envuelve a los hijos");
    ecs::Entity empty = world.create("Vacio");
    empty.add<BoxCollider>();
    check(!physics.fitColliderToMesh(empty) && std::abs(empty.get<BoxCollider>().size.x - 1.0f) < 1e-6f,
          "sin malla no cambia nada (caja de 1 m)");
    // Plano: caja fina, no nula.
    check(fitColliderToBounds(empty, Vec3{-5.0f, 0.0f, -5.0f}, Vec3{5.0f, 0.0f, 5.0f}) && empty.get<BoxCollider>().size.y > 0.0f,
          "malla plana: caja fina (no de grosor 0)");
}

// Collider de terreno en un hilo de fondo (physics.AsyncTerrain): la primera
// sincronizacion tras start() lo crea al momento; despues de un cambio el
// cuerpo viejo sigue hasta que llega el nuevo, y flushPendingTerrain() lo trae.
void testAsyncTerrain() {
    std::printf("Terreno en segundo plano\n");
    ecs::World world;
    ecs::Entity e = world.create("Terreno");
    e.setWorldPosition(Vec3{-16.0f, 0.0f, -16.0f});
    terrain::Terrain& t = e.add<terrain::Terrain>();
    t.size = 32.0f;
    t.height = 10.0f;
    auto data = std::make_shared<terrain::TerrainData>();
    data->create(33, 32, 0.0f);
    data->commitCollision();

    PhysicsSystem physics;
    physics.setTerrainProvider([&](ecs::Entity entity) -> std::shared_ptr<const terrain::TerrainData> {
        return entity.has<terrain::Terrain>() ? data : nullptr;
    });
    physics.start(world);
    physics.update(world, 1.0f / 60.0f, false);
    RaycastHit hit;
    check(physics.raycast(Vec3{0.0f, 50.0f, 0.0f}, Vec3{0.0f, -1.0f, 0.0f}, 100.0f, hit) && hit.entity == e &&
              std::abs(hit.point.y) < 0.05f,
          "tras start() el terreno tiene collider en la primera sincronizacion");

    // Todo a 0.5 (5 m) y se confirma el trazo.
    for (float& h : data->heights()) h = 0.5f;
    data->markAll();
    data->commitCollision();
    physics.update(world, 1.0f / 60.0f, false);
    check(physics.raycast(Vec3{0.0f, 50.0f, 0.0f}, Vec3{0.0f, -1.0f, 0.0f}, 100.0f, hit) && hit.entity == e,
          "mientras se rehace sigue habiendo suelo (el cuerpo viejo o ya el nuevo)");
    physics.flushPendingTerrain();
    check(physics.pendingTerrainCount() <= 1, "flushPendingTerrain termina los colliders pendientes");
    physics.update(world, 1.0f / 60.0f, false);
    check(physics.pendingTerrainCount() == 0, "y la siguiente sincronizacion los mete");
    check(physics.raycast(Vec3{0.0f, 50.0f, 0.0f}, Vec3{0.0f, -1.0f, 0.0f}, 100.0f, hit) && hit.entity == e &&
              std::abs(hit.point.y - 5.0f) < 0.05f,
          "el collider nuevo tiene las alturas nuevas");

    // Otro cambio y la entidad desaparece antes de que llegue: se cancela sin dejar nada.
    for (float& h : data->heights()) h = 0.2f;
    data->markAll();
    data->commitCollision();
    physics.update(world, 1.0f / 60.0f, false);
    world.destroy(e);
    physics.update(world, 1.0f / 60.0f, false);
    check(physics.pendingTerrainCount() == 0 && !physics.raycast(Vec3{0.0f, 50.0f, 0.0f}, Vec3{0.0f, -1.0f, 0.0f}, 100.0f, hit),
          "al borrar el terreno se cancela su collider pendiente");
    physics.stop();
}

// boxCast, capsuleCast, sphereCastAll, boxCastAll, capsuleCastAll y
// overlapCapsule: distancias, orden, mascaras y triggers como raycast.
void testShapeQueries() {
    std::printf("Barridos y solapes con caja y capsula\n");
    ecs::World world;
    makeFloor(world);
    ecs::Entity near_box = makeBox(world, "Cerca", Vec3{0.0f, 1.0f, -5.0f}, BodyType::Static);
    ecs::Entity far_box = makeBox(world, "Lejos", Vec3{0.0f, 1.0f, -9.0f}, BodyType::Static);
    ecs::Entity sensor = world.create("Sensor");
    sensor.setWorldPosition(Vec3{0.0f, 1.0f, -2.0f});
    sensor.add<BoxCollider>().material.is_trigger = true;
    PhysicsSystem physics;
    physics.start(world);
    physics.update(world, 1.0f / 60.0f, false);

    const Vec3 origin{0.0f, 1.0f, 0.0f};
    const Vec3 forward{0.0f, 0.0f, -1.0f};
    QueryFilter solid;
    solid.triggers = QueryTriggers::Ignore;
    RaycastHit hit;
    check(physics.boxCast(origin, Vec3{0.25f, 0.25f, 0.25f}, core::Quat{}, forward, 20.0f, hit, solid) &&
              hit.entity == near_box && std::abs(hit.distance - 4.25f) < 0.05f && hit.normal.z > 0.9f,
          "boxCast toca la caja cercana a la distancia correcta");
    // Caja girada 45 grados en Y: su esquina llega antes (0.25 * sqrt(2)).
    const core::Quat turned = ecs::quatFromEulerDegrees(Vec3{0.0f, 45.0f, 0.0f});
    check(physics.boxCast(origin, Vec3{0.25f, 0.25f, 0.25f}, turned, forward, 20.0f, hit, solid) &&
              std::abs(hit.distance - (4.5f - 0.3536f)) < 0.05f,
          "boxCast con giro (llega la esquina)");
    check(physics.boxCast(origin, Vec3{0.25f, 0.25f, 0.25f}, core::Quat{}, forward, 20.0f, hit) && hit.entity == sensor &&
              hit.trigger,
          "boxCast toca el trigger con los ajustes por defecto");
    check(physics.capsuleCast(Vec3{0.0f, 0.6f, 0.0f}, Vec3{0.0f, 1.4f, 0.0f}, 0.3f, forward, 20.0f, hit, solid) &&
              hit.entity == near_box && std::abs(hit.distance - 4.2f) < 0.05f,
          "capsuleCast (centros de las semiesferas) a la distancia correcta");
    check(physics.capsuleCast(Vec3{-0.4f, 1.0f, 0.0f}, Vec3{0.4f, 1.0f, 0.0f}, 0.2f, forward, 20.0f, hit, solid) &&
              std::abs(hit.distance - 4.3f) < 0.05f,
          "capsuleCast tumbada");
    check(!physics.capsuleCast(Vec3{0.0f, 0.6f, 0.0f}, Vec3{0.0f, 1.4f, 0.0f}, 0.3f, Vec3{0.0f, 0.0f, 1.0f}, 20.0f, hit, solid),
          "capsuleCast hacia donde no hay nada");
    const auto spheres = physics.sphereCastAll(origin, 0.2f, forward, 20.0f, solid);
    check(spheres.size() == 2 && spheres[0].entity == near_box && spheres[1].entity == far_box &&
              spheres[0].distance < spheres[1].distance,
          "sphereCastAll: las dos cajas, de la mas cercana a la mas lejana");
    const auto boxes = physics.boxCastAll(origin, Vec3{0.2f, 0.2f, 0.2f}, core::Quat{}, forward, 20.0f);
    check(boxes.size() == 3 && boxes[0].entity == sensor && boxes[2].entity == far_box, "boxCastAll con el trigger delante");
    const auto capsules =
        physics.capsuleCastAll(Vec3{0.0f, 0.6f, 0.0f}, Vec3{0.0f, 1.4f, 0.0f}, 0.3f, forward, 6.0f, solid);
    check(capsules.size() == 1 && capsules[0].entity == near_box, "capsuleCastAll respeta la distancia");
    QueryFilter nothing;
    nothing.layer_mask = 0;
    check(!physics.boxCast(origin, Vec3{0.25f, 0.25f, 0.25f}, core::Quat{}, forward, 20.0f, hit, nothing) &&
              physics.capsuleCastAll(Vec3{0.0f, 0.6f, 0.0f}, Vec3{0.0f, 1.4f, 0.0f}, 0.3f, forward, 20.0f, nothing).empty(),
          "la mascara sin capas no toca nada");
    QueryFilter ignore_near = solid;
    ignore_near.ignore = near_box;
    check(physics.boxCast(origin, Vec3{0.25f, 0.25f, 0.25f}, core::Quat{}, forward, 20.0f, hit, ignore_near) &&
              hit.entity == far_box,
          "ignorar una entidad");

    const auto touching = physics.overlapCapsule(Vec3{0.0f, 1.0f, -3.0f}, Vec3{0.0f, 1.0f, -5.0f}, 0.3f);
    check(touching.size() == 1 && touching[0] == near_box, "overlapCapsule (de lado) toca la caja cercana");
    const auto with_trigger = physics.overlapCapsule(Vec3{0.0f, 1.0f, -1.5f}, Vec3{0.0f, 1.0f, -5.0f}, 0.3f);
    check(with_trigger.size() == 2, "overlapCapsule con el trigger");
    check(physics.overlapCapsule(Vec3{0.0f, 1.0f, -1.5f}, Vec3{0.0f, 1.0f, -5.0f}, 0.3f, solid).size() == 1,
          "overlapCapsule ignorando triggers");
    check(physics.overlapCapsule(Vec3{3.0f, 1.0f, 0.0f}, Vec3{3.0f, 1.0f, 0.0f}, 0.5f).empty(),
          "overlapCapsule degenerada (esfera) en el aire");
    physics.stop();
}

// Juntas de Jolt: bisagra (pendulo, limites, motor), fija (y su rotura),
// corredera con limites, distancia, 6DOF, romper/reparar desde codigo y
// guardarlas con la escena.
void testJoints() {
    std::printf("Juntas (Fixed, Hinge, Slider, Distance, Spring, Configurable)\n");
    registerPhysicsComponents();
    ecs::World world;
    // Pendulo: caja a 1 m del eje, horizontal al empezar.
    ecs::Entity pendulum = makeBox(world, "Pendulo", Vec3{1.0f, 10.0f, 0.0f});
    HingeJoint& hinge = pendulum.add<HingeJoint>();
    hinge.anchor = Vec3{-1.0f, 0.0f, 0.0f};
    hinge.axis = Vec3{0.0f, 0.0f, 1.0f};
    // Bisagra con limites (+-10 grados): apenas cae.
    ecs::Entity limited = makeBox(world, "Limitada", Vec3{11.0f, 10.0f, 0.0f});
    HingeJoint& limits = limited.add<HingeJoint>();
    limits.anchor = Vec3{-1.0f, 0.0f, 0.0f};
    limits.axis = Vec3{0.0f, 0.0f, 1.0f};
    limits.use_limits = true;
    limits.min_angle = -10.0f;
    limits.max_angle = 10.0f;
    // Motor: gira en su sitio a 90 grados/s (eje Y, anclada en su centro).
    ecs::Entity rotor = makeBox(world, "Rotor", Vec3{20.0f, 10.0f, 0.0f});
    HingeJoint& motor = rotor.add<HingeJoint>();
    motor.axis = Vec3{0.0f, 1.0f, 0.0f};
    motor.use_motor = true;
    motor.motor_speed = 90.0f;
    motor.motor_force = 1000.0f;
    // Fija al mundo: no cae. Otra unida a ella tampoco.
    ecs::Entity fixed = makeBox(world, "Fija", Vec3{30.0f, 10.0f, 0.0f});
    fixed.add<FixedJoint>();
    ecs::Entity hanging = makeBox(world, "Colgada", Vec3{30.0f, 8.9f, 0.0f});
    hanging.add<FixedJoint>().connected_body = fixed.uuid();
    // Fija que se rompe con su peso (1 kg: ~9.8 N > 5 N).
    ecs::Entity weak = makeBox(world, "Debil", Vec3{40.0f, 10.0f, 0.0f});
    weak.add<FixedJoint>().break_force = 5.0f;
    // Corredera vertical con limites: baja 1 m y para.
    ecs::Entity slider = makeBox(world, "Corredera", Vec3{50.0f, 10.0f, 0.0f});
    SliderJoint& slide = slider.add<SliderJoint>();
    slide.axis = Vec3{0.0f, 1.0f, 0.0f};
    slide.use_limits = true;
    slide.min_distance = -1.0f;
    slide.max_distance = 0.0f;
    // Cuerda rigida de 3 m a un techo estatico, con empujon lateral.
    ecs::Entity ceiling = makeBox(world, "Techo", Vec3{60.0f, 13.0f, 0.0f}, BodyType::Static);
    ecs::Entity rope = makeBox(world, "Cuerda", Vec3{60.0f, 10.0f, 0.0f});
    rope.get<Rigidbody>().initial_velocity = Vec3{3.0f, 0.0f, 0.0f};
    rope.add<DistanceJoint>().connected_body = ceiling.uuid();
    // Muelle: cuelga y oscila alrededor de su largo, se estira con el peso.
    ecs::Entity spring_box = makeBox(world, "Muelle", Vec3{70.0f, 10.0f, 0.0f});
    ecs::Entity spring_top = makeBox(world, "TechoMuelle", Vec3{70.0f, 13.0f, 0.0f}, BodyType::Static);
    spring_box.add<SpringJoint>().connected_body = spring_top.uuid();
    spring_box.get<SpringJoint>().spring_frequency = 0.5f;  // blando: se estira ~1 m
    // 6DOF: solo se mueve en Y (como una corredera libre).
    ecs::Entity six = makeBox(world, "SeisGrados", Vec3{80.0f, 10.0f, 0.0f});
    six.get<Rigidbody>().initial_velocity = Vec3{2.0f, 0.0f, 2.0f};
    ConfigurableJoint& cfg = six.add<ConfigurableJoint>();
    cfg.y_motion = JointMotion::Free;

    PhysicsSystem physics;
    int break_events = 0;
    JointBreakEvent last{};
    physics.addJointBreakListener([&](const JointBreakEvent& e) {
        ++break_events;
        last = e;
    });
    physics.start(world);
    physics.update(world, 1.0f / 60.0f);
    check(physics.activeJointCount() == 10 || physics.activeJointCount() == 9,
          "las juntas se crean al empezar (la debil puede romperse en el primer paso)");
    run(physics, world, 1.0f);

    const Vec3 pivot{0.0f, 10.0f, 0.0f};
    const float arm = core::length(pendulum.worldPosition() - pivot);
    const JointState hs = physics.jointState(pendulum, JointType::Hinge);
    std::printf("  pendulo: brazo %.3f m, y %.2f, angulo %.1f\n", arm, pendulum.worldPosition().y, hs.angle);
    check(std::abs(arm - 1.0f) < 0.03f && pendulum.worldPosition().x < 0.9f, "el pendulo gira alrededor de su eje sin separarse");
    check(hs.exists && hs.active && !hs.broken && std::abs(hs.angle) > 20.0f, "jointState: activa y con angulo");
    check(std::abs(pendulum.worldPosition().z) < 0.02f, "la bisagra no deja salir del plano de giro");
    const JointState ls = physics.jointState(limited, JointType::Hinge);
    check(std::abs(ls.angle) < 12.0f && limited.worldPosition().y > 9.75f, "los limites de la bisagra la paran a 10 grados");
    const JointState ms = physics.jointState(rotor, JointType::Hinge);
    std::printf("  motor: %.1f grados en 1 s, y %.3f\n", ms.angle, rotor.worldPosition().y);
    check(std::abs(std::abs(ms.angle) - 90.0f) < 15.0f && std::abs(rotor.worldPosition().y - 10.0f) < 0.02f,
          "el motor la gira ~90 grados en 1 s sin que caiga");
    check(std::abs(fixed.worldPosition().y - 10.0f) < 0.02f && std::abs(hanging.worldPosition().y - 8.9f) < 0.03f,
          "la fija no cae y la unida a ella tampoco");
    check(break_events >= 1 && last.entity == weak && last.type == JointType::Fixed && last.force > 5.0f,
          "la fija debil se rompe con su peso (evento con la fuerza)");
    check(physics.jointState(weak, JointType::Fixed).broken && weak.worldPosition().y < 7.0f, "y cae");
    check(std::abs(slider.worldPosition().y - 9.0f) < 0.05f && std::abs(slider.worldPosition().x - 50.0f) < 0.01f,
          "la corredera baja hasta su limite y no se sale del eje");
    const float rope_length = core::length(rope.worldPosition() - ceiling.worldPosition());
    std::printf("  cuerda: %.3f m (posicion %.3f)\n", rope_length, physics.jointState(rope, JointType::Distance).position);
    check(std::abs(rope_length - 3.0f) < 0.05f && rope.worldPosition().x > 60.2f, "la cuerda mantiene 3 m mientras balancea");
    check(std::abs(physics.jointState(rope, JointType::Distance).position - 3.0f) < 0.05f, "jointState: distancia actual");
    check(physics.collisionIgnored(rope, ceiling), "unidos sin enable_collision: collisionIgnored lo dice");
    const float spring_length = core::length(spring_box.worldPosition() - spring_top.worldPosition());
    check(spring_length > 3.3f && spring_length < 6.0f, "el muelle se estira con el peso (no es rigido)");
    check(std::abs(six.worldPosition().x - 80.0f) < 0.02f && std::abs(six.worldPosition().z) < 0.02f &&
              six.worldPosition().y < 8.0f,
          "6DOF con solo Y libre: cae recto");

    // Romper y reparar desde codigo; quitar el componente quita la constraint.
    const int before = break_events;
    check(physics.breakJoint(fixed) && break_events == before + 1 && !physics.breakJoint(fixed), "breakJoint (y avisa una vez)");
    run(physics, world, 0.5f);
    check(fixed.worldPosition().y < 9.0f, "rota, cae (y arrastra a la colgada)");
    check(physics.repairJoint(fixed) && !physics.jointState(fixed, JointType::Fixed).broken, "repairJoint");
    run(physics, world, 0.1f);
    check(physics.jointState(fixed, JointType::Fixed).active, "reparada vuelve a unir");
    const std::size_t count = physics.activeJointCount();
    six.remove<ConfigurableJoint>();
    physics.update(world, 1.0f / 60.0f);
    check(physics.activeJointCount() == count - 1, "quitar el componente quita la junta");
    const auto gizmos = physics.jointDebug(world);
    check(gizmos.size() == 9 && std::abs(core::length(gizmos[0].anchor - gizmos[0].connected_anchor)) < 0.05f,
          "jointDebug para los gizmos");

    // Si se destruye el cuerpo conectado la constraint se quita antes que el cuerpo.
    world.destroy(spring_top);
    physics.update(world, 1.0f / 60.0f);
    run(physics, world, 0.3f);
    check(!physics.jointState(spring_box, JointType::Spring).active, "sin el cuerpo conectado la junta no une (y no peta)");
    physics.stop();
    check(physics.activeJointCount() == 0, "stop quita todas");

    // Con enable_collision = false (por defecto) los dos unidos no chocan.
    {
        ecs::World w2;
        ecs::Entity base = makeBox(w2, "Base", Vec3{0.0f, 5.0f, 0.0f}, BodyType::Static);
        ecs::Entity inside = makeBox(w2, "Dentro", Vec3{0.3f, 5.0f, 0.0f});  // metida en la base, a un lado
        inside.add<DistanceJoint>().connected_body = base.uuid();  // 0.3 m del centro de la base
        PhysicsSystem p2;
        p2.start(w2);
        run(p2, w2, 0.27f);  // un cuarto de periodo: abajo
        const float d = core::length(inside.worldPosition() - base.worldPosition());
        std::printf("  unidos sin colision: y %.3f, a %.3f m\n", inside.worldPosition().y, d);
        check(inside.worldPosition().y < 4.85f && std::abs(d - 0.3f) < 0.02f,
              "unidos sin colision: oscila a 0.3 m dentro de la base sin que los empuje");
        check(p2.collisionIgnored(inside, base), "collisionIgnored lo dice");
        p2.stop();
    }

    // Revision: con el origen flotante (Horizonz) la bisagra unida al mundo
    // sigue en el mismo punto real (su punto del mundo se mueve con el origen).
    {
        ecs::World w3;
        ecs::Entity bob = makeBox(w3, "PenduloLejos", Vec3{1.0f, 10.0f, 0.0f});
        HingeJoint& h3 = bob.add<HingeJoint>();
        h3.anchor = Vec3{-1.0f, 0.0f, 0.0f};
        h3.axis = Vec3{0.0f, 0.0f, 1.0f};
        PhysicsSystem p3;
        p3.start(w3);
        run(p3, w3, 0.3f);
        const Vec3 shift{100.0f, 0.0f, 0.0f};
        w3.shiftOrigin(shift);
        p3.shiftOrigin(shift);
        run(p3, w3, 0.7f);
        const Vec3 pivot3 = Vec3{0.0f, 10.0f, 0.0f} - shift;
        const float arm3 = core::length(bob.worldPosition() - pivot3);
        std::printf("  origen desplazado: brazo %.3f m (x %.2f)\n", arm3, bob.worldPosition().x);
        check(std::abs(arm3 - 1.0f) < 0.03f && p3.jointState(bob, JointType::Hinge).active,
              "origen flotante: la bisagra al mundo sigue girando en su punto real");
        p3.stop();
    }

    // Revision: la fuerza de rotura no depende de collision_steps (los
    // impulsos de Jolt son del ultimo subpaso).
    {
        ecs::World w4;
        ecs::Entity weak4 = makeBox(w4, "Debil4", Vec3{0.0f, 10.0f, 0.0f});
        weak4.add<FixedJoint>().break_force = 5.0f;  // 1 kg: ~9.8 N
        ecs::Entity strong4 = makeBox(w4, "Fuerte4", Vec3{5.0f, 10.0f, 0.0f});
        strong4.add<FixedJoint>().break_force = 20.0f;
        PhysicsSystem p4;
        PhysicsSettings s4 = p4.settings();
        s4.collision_steps = 4;
        p4.setSettings(s4);
        p4.start(w4);
        run(p4, w4, 0.5f);
        const JointState weak_state = p4.jointState(weak4, JointType::Fixed);
        const JointState strong_state = p4.jointState(strong4, JointType::Fixed);
        std::printf("  4 subpasos: fuerte %.2f N\n", strong_state.force);
        check(weak_state.broken && !strong_state.broken && std::abs(strong_state.force - 9.81f) < 1.5f,
              "con 4 subpasos la fuerza es la real (~9.8 N): rompe la de 5 N y no la de 20 N");
        p4.stop();
    }

    // De ida y vuelta por la escena (y las escenas sin juntas se abren igual).
    const std::string json = ecs::serializeWorld(world);
    ecs::World copy;
    ecs::deserializeWorld(copy, json);
    const ecs::Entity c = copy.findByName("Limitada");
    check(c.valid() && c.has<HingeJoint>() && c.get<HingeJoint>().use_limits && c.get<HingeJoint>().min_angle == -10.0f &&
              c.get<HingeJoint>().axis.z == 1.0f,
          "HingeJoint de ida y vuelta");
    const ecs::Entity r = copy.findByName("Cuerda");
    check(r.valid() && r.has<DistanceJoint>() && r.get<DistanceJoint>().connected_body == ceiling.uuid(),
          "la referencia al cuerpo conectado se guarda");
    const ecs::Entity s = copy.findByName("Muelle");
    check(s.valid() && s.has<SpringJoint>() && s.get<SpringJoint>().spring_frequency == 0.5f && SpringJoint{}.spring_frequency == 2.0f,
          "SpringJoint con su muelle (2 Hz por defecto)");
    JointType t{};
    check(jointTypeFromName("HingeJoint", t) && t == JointType::Hinge && jointTypeFromName("6dof", t) &&
              t == JointType::Configurable && !jointTypeFromName("nada", t),
          "nombres de los tipos");
}

// audiofis 2: giro libre de la bisagra, limites de giro blandos, drives por
// eje y a velocidad de la ConfigurableJoint, iteraciones del solver y los
// datos de los gizmos (limites).
void testJoints2() {
    std::printf("Juntas 2 (giro libre, limites blandos, drives por eje y a velocidad)\n");
    registerPhysicsComponents();
    ecs::World world;
    // Rotores en su centro (eje Y: la gravedad no los gira). Arrancan a 360 grados/s.
    const auto rotor = [&](const char* name, float x) {
        ecs::Entity e = makeBox(world, name, Vec3{x, 10.0f, 0.0f});
        HingeJoint& h = e.add<HingeJoint>();
        h.axis = Vec3{0.0f, 1.0f, 0.0f};
        h.use_motor = true;
        h.motor_speed = 360.0f;
        h.motor_force = 1000.0f;
        return e;
    };
    ecs::Entity braked = rotor("Frena", 0.0f);
    ecs::Entity free_spin = rotor("GiroLibre", 10.0f);
    ecs::Entity from_rest = rotor("DesdeParado", 20.0f);
    from_rest.get<HingeJoint>().motor_speed = 90.0f;
    from_rest.get<HingeJoint>().free_spin = true;
    from_rest.get<HingeJoint>().solver_iterations = 20;
    // Pendulos con 6DOF: solo giran en Z, limitado a +-10 grados; rigido y blandos
    // (3 Hz y 1 Hz). Los Hz son los de Jolt: con la inercia del cuerpo en su
    // centro, asi que un pendulo de 1 m a 1 Hz cede mucho.
    const auto pendulum = [&](const char* name, float x, float spring) {
        ecs::Entity e = makeBox(world, name, Vec3{x + 1.0f, 10.0f, 0.0f});
        ConfigurableJoint& c = e.add<ConfigurableJoint>();
        c.anchor = Vec3{-1.0f, 0.0f, 0.0f};
        c.angular_z_motion = JointMotion::Limited;
        c.angular_limit_min = Vec3{-10.0f, -10.0f, -10.0f};
        c.angular_limit_max = Vec3{10.0f, 10.0f, 10.0f};
        c.angular_limit_spring = spring;
        c.angular_limit_damping = 0.5f;
        return e;
    };
    ecs::Entity hard = pendulum("Rigido", 30.0f, 0.0f);
    ecs::Entity soft = pendulum("Blando", 40.0f, 3.0f);
    ecs::Entity softer = pendulum("MuyBlando", 90.0f, 1.0f);
    // Empuje a posicion (0, 0, 1) con todos los ejes lineales libres: comun y por eje (Y sin empuje: cae).
    const auto driven = [&](const char* name, float x, bool per_axis) {
        ecs::Entity e = makeBox(world, name, Vec3{x, 10.0f, 0.0f});
        ConfigurableJoint& c = e.add<ConfigurableJoint>();
        c.x_motion = c.y_motion = c.z_motion = JointMotion::Free;
        c.position_drive = true;
        c.target_position = Vec3{0.0f, 0.0f, 1.0f};
        c.drive_frequency = 2.0f;
        c.per_axis_drives = per_axis;
        c.linear_drive_frequency = Vec3{0.0f, 0.0f, 2.0f};
        return e;
    };
    ecs::Entity common = driven("DriveComun", 50.0f, false);
    ecs::Entity per_axis = driven("DrivePorEje", 60.0f, true);
    // Empuje a velocidad: solo X libre, a 1 m/s.
    ecs::Entity runner = makeBox(world, "AVelocidad", Vec3{70.0f, 10.0f, 0.0f});
    {
        ConfigurableJoint& c = runner.add<ConfigurableJoint>();
        c.x_motion = JointMotion::Free;
        c.velocity_drive = true;
        c.target_velocity = Vec3{1.0f, 0.0f, 0.0f};
    }

    PhysicsSystem physics;
    physics.start(world);
    // Cuanto cae cada pendulo (grados bajo la horizontal), desde el primer paso.
    float max_hard = 0.0f;
    float max_soft = 0.0f;
    float max_softer = 0.0f;
    const auto swing = [](ecs::Entity e) {
        return std::asin(std::clamp(10.0f - e.worldPosition().y, -1.0f, 1.0f)) * 57.29578f;
    };
    const auto step = [&](int frames) {
        for (int i = 0; i < frames; ++i) {
            physics.update(world, 1.0f / 60.0f);
            max_hard = std::max(max_hard, swing(hard));
            max_soft = std::max(max_soft, swing(soft));
            max_softer = std::max(max_softer, swing(softer));
        }
    };
    step(60);
    const float spin_up = core::length(physics.angularVelocity(braked));
    // Baja el motor a 90 grados/s: sin giro libre frena; con giro libre sigue a lo que iba.
    braked.get<HingeJoint>().motor_speed = 90.0f;
    free_spin.get<HingeJoint>().motor_speed = 90.0f;
    free_spin.get<HingeJoint>().free_spin = true;
    step(120);
    const float braked_speed = core::length(physics.angularVelocity(braked)) * 57.29578f;
    const float free_speed = core::length(physics.angularVelocity(free_spin)) * 57.29578f;
    const Vec3 rest_w = physics.angularVelocity(from_rest);
    std::printf("  motor: arranque %.0f grados/s; a 90: frena a %.0f, giro libre %.0f; desde parado %.0f\n", spin_up * 57.29578f,
                braked_speed, free_speed, core::length(rest_w) * 57.29578f);
    check(std::abs(spin_up * 57.29578f - 360.0f) < 30.0f, "el motor la lleva a 360 grados/s");
    check(std::abs(braked_speed - 90.0f) < 15.0f, "sin giro libre el motor frena hasta su velocidad");
    check(free_speed > 300.0f, "con giro libre (free_spin) no frena: sigue a lo que iba");
    check(std::abs(core::length(rest_w) * 57.29578f - 90.0f) < 15.0f &&
              rest_w.y * physics.angularVelocity(braked).y > 0.0f,
          "con giro libre empuja desde parado hacia su sentido (y con iteraciones propias)");

    step(120);
    const float hard_now = swing(hard);
    const float soft_now = swing(soft);
    const float softer_now = swing(softer);
    std::printf("  limites de giro: rigido max %.1f (ahora %.1f), blando 3 Hz max %.1f (ahora %.1f), 1 Hz max %.1f (ahora %.1f)\n",
                max_hard, hard_now, max_soft, soft_now, max_softer, softer_now);
    check(max_hard < 12.0f && hard_now < 12.0f, "limite de giro rigido: para a 10 grados");
    check(max_soft > max_hard + 2.0f && soft_now > 11.0f && soft_now < 45.0f && max_soft < 70.0f,
          "limite de giro blando (3 Hz): se pasa y el muelle lo sujeta (sin caer del todo)");
    check(softer_now > soft_now + 5.0f && softer_now < 80.0f, "un limite mas blando (1 Hz) cede mas, pero tambien lo sujeta");

    const Vec3 pc = common.worldPosition();
    const Vec3 pp = per_axis.worldPosition();
    std::printf("  drives: comun (%.2f, %.2f, %.2f), por eje (%.2f, %.2f, %.2f)\n", pc.x - 50.0f, pc.y, pc.z, pp.x - 60.0f,
                pp.y, pp.z);
    check(std::abs(std::abs(pc.z) - 1.0f) < 0.15f && pc.y > 9.8f && std::abs(pc.x - 50.0f) < 0.05f,
          "drive comun: va a la posicion objetivo y sujeta Y");
    check(std::abs(std::abs(pp.z) - 1.0f) < 0.15f && pp.y < 5.0f && std::abs(pp.x - 60.0f) < 0.05f,
          "drives por eje: Z con empuje, Y con frecuencia 0 cae");
    const float run_x = runner.worldPosition().x - 70.0f;
    std::printf("  a velocidad: %.2f m en 5 s\n", run_x);
    check(std::abs(std::abs(run_x) - 5.0f) < 0.4f && std::abs(runner.worldPosition().y - 10.0f) < 0.05f,
          "empuje a velocidad: 1 m/s en su eje (manda sobre lo demas)");

    // Gizmos: limites de la bisagra y de la 6DOF.
    braked.get<HingeJoint>().use_limits = true;
    braked.get<HingeJoint>().min_angle = -30.0f;
    braked.get<HingeJoint>().max_angle = 45.0f;
    bool hinge_ok = false;
    bool six_ok = false;
    for (const JointDebug& d : physics.jointDebug(world)) {
        if (d.entity == braked) hinge_ok = d.use_limits && d.limit_min == -30.0f && d.limit_max == 45.0f && d.active;
        if (d.entity == soft) six_ok = d.motion[5] == JointMotion::Limited && d.angular_max.z == 10.0f && d.motion[0] == JointMotion::Locked;
    }
    check(hinge_ok && six_ok, "jointDebug trae los limites para los gizmos (bisagra y 6DOF)");
    physics.stop();
}

int main() {
    testIgnoreCollision();
    testCharacterController();
    testFallAndRest();
    testMovedAsleep();
    testInterpolation();
    testTriggers();
    testLayersAndQueries();
    testLayerOverrides();
    testKinematicAndForces();
    testParticles();
    testSerialization();
    testCloth();
    testSoftBody();
    testFitColliders();
    testAsyncTerrain();
    testShapeQueries();
    testJoints();
    testJoints2();
    std::printf("\n%d comprobaciones, %d fallos\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
