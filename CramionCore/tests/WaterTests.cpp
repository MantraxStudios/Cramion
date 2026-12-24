// Pruebas del agua (consola, sin GPU): oleaje Gerstner y consulta de altura,
// lago y rio, el componente en la escena y la flotacion con Jolt.
// Devuelve 0 si todo va.

#include "CramionCore/ecs/SceneSerializer.h"
#include "CramionCore/ecs/World.h"
#include "CramionCore/physics/PhysicsComponents.h"
#include "CramionCore/physics/PhysicsSystem.h"
#include "CramionCore/water/Ripples.h"
#include "CramionCore/water/WaterGround.h"
#include "CramionCore/water/Water.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

using namespace cramion;
using namespace cramion::water;
using core::Vec3;

namespace {

int failures = 0;
int checks = 0;

void check(bool condition, const char* what) {
    ++checks;
    std::printf("  %s %s\n", condition ? "OK   " : "FALLO", what);
    if (!condition) ++failures;
}

void testWaves() {
    std::printf("Oleaje\n");
    WaterBody ocean = oceanPreset();
    const core::Mat4 at_origin = core::Mat4::identity();
    float lowest = 1e9f;
    float highest = -1e9f;
    for (int i = 0; i < 400; ++i) {
        const float x = static_cast<float>(i) * 0.73f;
        const WaterSample s = sampleWater(ocean, at_origin, Vec3{x, 0.0f, x * 0.4f}, 3.0f);
        lowest = std::min(lowest, s.height);
        highest = std::max(highest, s.height);
    }
    check(highest - lowest > ocean.wave_height * 0.5f && highest - lowest < ocean.wave_height * 2.5f,
          "la altura de las olas corresponde a wave_height");

    // La consulta encuentra el punto de la cuadricula que el oleaje lleva a
    // la posicion pedida: su desplazamiento es el mismo que dibuja el shader.
    // Lagos y rios: Gerstner.
    const float gx = 12.3f;
    const float gz = -4.1f;
    WaterBody waves = ocean;
    waves.type = WaterType::Lake;
    waves.size = core::Vec2{1000.0f, 1000.0f};
    const Vec3 d = gerstner(waves, gx, gz, 5.0f);
    const WaterSample s = sampleWater(waves, at_origin, Vec3{gx + d.x, 0.0f, gz + d.z}, 5.0f);
    check(std::abs(s.height - d.y) < 0.02f, "la altura consultada coincide con la malla desplazada");
    check(s.normal.y > 0.5f, "la normal apunta hacia arriba");
    // Oceano: FFT (el mismo espectro que water_fft.comp).
    {
        const Vec3 od = oceanDisplacement(ocean, gx, gz, 5.0f);
        const WaterSample os = sampleWater(ocean, at_origin, Vec3{gx + od.x, 0.0f, gz + od.z}, 5.0f);
        check(std::abs(os.height - od.y) < 0.05f, "oceano FFT: la altura consultada coincide con la malla");
        check(os.normal.y > 0.3f, "oceano FFT: la normal apunta hacia arriba");
        double sum = 0.0;
        double sum2 = 0.0;
        int count = 0;
        for (int i = 0; i < 96; ++i) {
            for (int j = 0; j < 96; ++j) {
                const float h = oceanDisplacement(ocean, static_cast<float>(i) * 2.9f, static_cast<float>(j) * 3.3f, 9.0f).y;
                sum += h;
                sum2 += static_cast<double>(h) * h;
                ++count;
            }
        }
        const double mean = sum / count;
        const double hs = 4.0 * std::sqrt(std::max(sum2 / count - mean * mean, 0.0));
        std::printf("  oceano FFT: altura significativa medida %.2f m (pedida %.2f m)\n", hs, ocean.wave_height);
        check(std::abs(hs - ocean.wave_height) < ocean.wave_height * 0.35, "oceano FFT: altura significativa");
    }

    // Espectro JONSWAP: 4 x desviacion tipica de la superficie = altura
    // significativa (la definicion de los oceanografos).
    {
        double sum = 0.0;
        double sum2 = 0.0;
        int count = 0;
        for (int i = 0; i < 120; ++i) {
            for (int j = 0; j < 120; ++j) {
                const float h = gerstner(ocean, static_cast<float>(i) * 1.37f, static_cast<float>(j) * 1.91f, 7.0f).y;
                sum += h;
                sum2 += static_cast<double>(h) * h;
                ++count;
            }
        }
        const double mean = sum / count;
        const double hs = 4.0 * std::sqrt(std::max(sum2 / count - mean * mean, 0.0));
        std::printf("  altura significativa medida %.2f m (pedida %.2f m)\n", hs, ocean.wave_height);
        check(std::abs(hs - ocean.wave_height) < ocean.wave_height * 0.25, "la altura significativa es wave_height");
    }

    WaterBody calm = ocean;
    calm.wave_height = 0.0f;
    check(std::abs(sampleWater(calm, at_origin, Vec3{3, 0, 3}, 1.0f).height) < 1e-5f, "sin olas, plano");
}

void testLakeAndRiver() {
    std::printf("Lago y rio\n");
    WaterBody lake = lakePreset();
    lake.size = core::Vec2{20.0f, 10.0f};
    const core::Mat4 world = core::translate(Vec3{100.0f, 5.0f, 0.0f});
    check(sampleWater(lake, world, Vec3{105.0f, 5.0f, 2.0f}, 0.0f).inside, "dentro del lago");
    check(!sampleWater(lake, world, Vec3{115.0f, 5.0f, 2.0f}, 0.0f).inside, "fuera del lago (x)");
    check(std::abs(sampleWater(lake, world, Vec3{100.0f, 0.0f, 0.0f}, 0.0f).height - 5.0f) < lake.wave_height,
          "altura del lago = la de la entidad");

    WaterBody river = riverPreset();
    river.points = {RiverPoint{Vec3{0, 0, 0}, 6.0f}, RiverPoint{Vec3{30, -2, 0}, 6.0f}, RiverPoint{Vec3{60, -4, 0}, 6.0f}};
    const core::Mat4 identity = core::Mat4::identity();
    const WaterSample mid = sampleWater(river, identity, Vec3{30.0f, 0.0f, 1.0f}, 0.0f);
    check(mid.inside && std::abs(mid.height + 2.0f) < 0.3f, "el rio sigue sus puntos (altura)");
    check(mid.velocity.x > river.flow_speed * 0.8f, "la corriente va en el sentido de los puntos");
    check(!sampleWater(river, identity, Vec3{30.0f, 0.0f, 8.0f}, 0.0f).inside, "fuera del cauce");
    const std::vector<RiverSample> line = riverCenterline(river, identity, 1.0f);
    check(line.size() > 50 && std::abs(line.back().distance - 60.0f) < 2.0f, "linea central subdividida");

    // La linea en cache (con su caja) da lo mismo que rehacerla en cada
    // consulta, dentro y fuera del cauce (1.000 puntos).
    const RiverLine cached = riverLine(river, identity);
    check(cached.hash == riverHash(river, identity) && cached.samples.size() == line.size(), "linea en cache");
    bool same = true;
    for (int i = 0; i < 1000; ++i) {
        const Vec3 p{-10.0f + 0.08f * static_cast<float>(i), 0.0f, -12.0f + 0.024f * static_cast<float>(i)};
        const WaterSample a = sampleWater(river, identity, p, 1.5f);
        const WaterSample b = sampleWater(river, identity, p, 1.5f, cached);
        if (a.inside != b.inside || (a.inside && (a.height != b.height || a.velocity.x != b.velocity.x))) same = false;
    }
    check(same, "el muestreo con la linea en cache da lo mismo");
    WaterBody moved = river;
    moved.points[1].width = 7.0f;
    check(riverHash(moved, identity) != cached.hash, "la firma cambia con el rio");
}

void testScene() {
    std::printf("Componente\n");
    registerWaterComponents();
    ecs::World world;
    ecs::Entity e = world.create("Rio");
    WaterBody& body = e.add<WaterBody>();
    body = riverPreset();
    body.clarity = 2.5f;
    check(body.ripple_layers == 0xFFFFFFFFu, "por defecto, todas las capas mueven el agua");
    body.ripple_layers = 0b101u;
    ecs::World copy;
    ecs::deserializeWorld(copy, ecs::serializeWorld(world));
    const ecs::Entity c = copy.findByName("Rio");
    check(c.valid() && c.has<WaterBody>() && c.get<WaterBody>().type == WaterType::River &&
              c.get<WaterBody>().points.size() == body.points.size() && c.get<WaterBody>().clarity == 2.5f,
          "el agua (con los puntos del rio) en la escena");
    check(c.valid() && c.has<WaterBody>() && c.get<WaterBody>().ripple_layers == 0b101u,
          "las capas que mueven el agua se guardan");
}

void testBuoyancy() {
    std::printf("Flotacion (Jolt)\n");
    ecs::World world;
    ecs::Entity lake_entity = world.create("Lago");
    WaterBody& lake = lake_entity.add<WaterBody>();
    lake = lakePreset();
    lake.wave_height = 0.0f;
    lake.size = core::Vec2{40.0f, 40.0f};

    ecs::Entity floating = world.create("Boya");
    floating.setWorldPosition(Vec3{0.0f, 3.0f, 0.0f});
    floating.add<physics::BoxCollider>();
    floating.add<physics::Rigidbody>();

    ecs::Entity away = world.create("Fuera");
    away.setWorldPosition(Vec3{60.0f, 3.0f, 0.0f});
    away.add<physics::BoxCollider>();
    away.add<physics::Rigidbody>();

    physics::PhysicsSystem physics;
    physics.start(world);
    for (int i = 0; i < 600; ++i) physics.update(world, 1.0f / 60.0f);
    const float y = floating.worldPosition().y;
    std::printf("  (boya en y = %.2f, fuera en y = %.2f)\n", y, away.worldPosition().y);
    check(y > -0.8f && y < 0.6f, "flota en la superficie (no se hunde ni sale volando)");
    check(away.worldPosition().y < -5.0f, "fuera del lago cae");

    // Un rio arrastra lo que flota.
    ecs::World river_world;
    ecs::Entity river_entity = river_world.create("Rio");
    WaterBody& river = river_entity.add<WaterBody>();
    river = riverPreset();
    river.wave_height = 0.0f;
    river.points = {RiverPoint{Vec3{-50, 0, 0}, 10.0f}, RiverPoint{Vec3{0, 0, 0}, 10.0f}, RiverPoint{Vec3{50, 0, 0}, 10.0f}};
    ecs::Entity log = river_world.create("Tronco");
    log.setWorldPosition(Vec3{-20.0f, 1.0f, 0.0f});
    log.add<physics::BoxCollider>();
    log.add<physics::Rigidbody>();
    physics::PhysicsSystem river_physics;
    river_physics.start(river_world);
    for (int i = 0; i < 300; ++i) river_physics.update(river_world, 1.0f / 60.0f);
    std::printf("  (tronco en x = %.2f)\n", log.worldPosition().x);
    check(log.worldPosition().x > -14.0f, "la corriente del rio lo arrastra");
}

// Un cuerpo redondo (un personaje: 35 cm de radio, 1 m bajo el agua) que avanza a
// `speed` m/s por +X: la cresta mas alta que levanta a su alrededor.
float wakeHeight(float speed, bool runner_solid = false) {
    RippleSimulation sim;
    const float seconds = speed > 2.0f ? 1.6f : 2.4f;
    float x = -speed * seconds * 0.5f;
    float walked = 0.0f;
    float peak = 0.0f;
    for (int i = 0; i < static_cast<int>(seconds * 60.0f); ++i) {
        RippleBody body;
        body.from = core::Vec2{x, 0.0f};
        x += speed / 60.0f;
        walked += speed / 60.0f;
        body.to = core::Vec2{x, 0.0f};
        body.half_u = 0.35f;
        body.submerged = body.submerged_before = 1.0f;
        body.walker = true;
        body.walked = walked;
        std::vector<RippleObstacle> self;
        if (runner_solid) {
            RippleObstacle o;
            o.x = x;
            o.half_u = o.half_v = 0.35f;
            o.round = true;
            self.push_back(o);
        }
        sim.update(Vec3{0.0f, 2.0f, 0.0f}, 1.0f / 60.0f, {rippleSource(body)}, self);
        if (i > 20) peak = std::max(peak, sim.highest());
    }
    return peak;
}

// Algo que cae al agua en (0, 0): `steps` pasos hundiendose a `speed` m/s.
std::vector<RippleSource> plunge(int step, float speed = 5.0f, int steps = 12) {
    if (step >= steps) return {};
    RippleBody body;
    body.half_u = 0.35f;
    body.submerged_before = speed / 60.0f * static_cast<float>(step);
    body.submerged = speed / 60.0f * static_cast<float>(step + 1);
    return {rippleSource(body)};
}

void testRipples() {
    std::printf("Olas interactivas\n");
    RippleSimulation sim;
    const Vec3 camera{0.0f, 5.0f, 0.0f};
    sim.update(camera, 0.0f, {});
    check(!sim.active(), "sin nada que las mueva, agua en calma");
    float highest = 0.0f;
    float ring = 0.0f;
    for (int i = 0; i < 90; ++i) {
        sim.update(camera, 1.0f / 60.0f, plunge(i));
        highest = std::max(highest, sim.highest());
        if (i > 20) ring = std::max(ring, std::abs(sim.heightAt(1.5f, 0.0f)));
        if (i == 60) {
            // Igual en x y en z: sin direcciones preferidas.
            const float hx = sim.heightAt(1.5f, 0.0f);
            const float hz = sim.heightAt(0.0f, 1.5f);
            check(std::abs(hx - hz) < 0.0005f + std::abs(hx) * 0.1f, "se propaga igual en todas direcciones");
        }
    }
    std::printf("  (al caer: %.1f cm como mucho; el anillo a 1,5 m, %.2f cm)\n", highest * 100.0f, ring * 100.0f);
    check(highest > 0.02f && highest < 0.13f, "la salpicadura es de centimetros, sin columnas");
    check(ring > 0.002f && ring < highest * 0.7f, "el anillo se abre y se hace mas bajo");
    // La camara se mueve 1 m: las ondas se quedan quietas en el mundo.
    const float before = sim.heightAt(1.0f, 1.0f);
    RippleSimulation copy = sim;
    copy.update(Vec3{1.0f, 5.0f, 0.0f}, 0.0f, {});
    check(std::abs(copy.heightAt(1.0f, 1.0f) - before) < 1e-5f, "al moverse la rejilla, las olas no se mueven");
    // Se apagan solas.
    int steps = 0;
    while (sim.active() && steps < 60 * 20) {
        sim.update(camera, 1.0f / 60.0f, {});
        ++steps;
    }
    std::printf("  (calma a los %.1f s)\n", static_cast<double>(steps) / 60.0);
    check(!sim.active(), "pasado un rato vuelve la calma");

    // Lo que pedia el usuario: al andar por el agua se mueve poco, como en la vida real.
    const float slow = wakeHeight(0.7f);
    const float walk = wakeHeight(1.4f);
    const float run = wakeHeight(3.0f);
    const float sprint = wakeHeight(5.0f, true);
    std::printf("  (despacio %.1f cm, andando %.1f, corriendo %.1f, a toda prisa %.1f)\n", slow * 100.0f, walk * 100.0f,
                run * 100.0f, sprint * 100.0f);
    check(slow > 0.001f && slow < walk && walk < 0.03f, "andando, ondas de menos de 3 cm");
    check(run > walk && run < 0.12f && sprint < 0.13f, "corriendo, algo mas; nunca un pico");

    // Quieto no mueve nada, y un salto de posicion enorme no lo dispara.
    RippleBody still;
    still.submerged = still.submerged_before = 1.0f;
    check(!rippleSource(still).any(), "quieto no hace ondas");
    RippleBody jump = still;
    jump.to = core::Vec2{40.0f, 0.0f};
    jump.submerged = 3.0f;
    const RippleSource capped = rippleSource(jump);
    check(capped.draft <= 0.13f * 0.5f * 1.36f && std::abs(capped.sink) < 0.05f, "ni un tiron enorme pasa del tope");
}

// Un muro quieto que atraviesa el agua: detras no llegan las ondas (salvo lo
// que rodea su extremo) y delante rebotan.
void testRippleObstacles() {
    std::printf("Olas contra obstaculos\n");
    const Vec3 camera{0.0f, 5.0f, 0.0f};
    RippleObstacle wall;
    wall.x = 1.5f;
    wall.half_u = 0.25f;  // eje x: grosor
    wall.half_v = 8.0f;   // a lo largo de z
    // Lo que se mueve el agua en un punto: su pico y su media cuadratica.
    const auto run = [&](bool with_wall, float probe_x) {
        RippleSimulation sim;
        const std::vector<RippleObstacle> obstacles = with_wall ? std::vector<RippleObstacle>{wall}
                                                                : std::vector<RippleObstacle>{};
        float peak = 0.0f;
        float energy = 0.0f;
        for (int i = 0; i < 150; ++i) {
            sim.update(camera, 1.0f / 60.0f, plunge(i), obstacles);
            const float h = sim.heightAt(probe_x, 0.0f);
            peak = std::max(peak, std::abs(h));
            energy += h * h;
        }
        return std::pair{peak, std::sqrt(energy / 150.0f)};
    };
    const float behind_open = run(false, 2.4f).first;
    const float behind_wall = run(true, 2.4f).first;
    std::printf("  (detras: sin muro %.4f, con muro %.5f)\n", behind_open, behind_wall);
    check(behind_open > 0.0015f && behind_wall < behind_open * 0.05f, "nada atraviesa el muro");
    // Pegado al muro la onda que llega y la que rebota se suman.
    const float front_open = run(false, 1.2f).second;
    const float front_wall = run(true, 1.2f).second;
    std::printf("  (pegado al muro, en media: sin el %.4f, con el %.4f)\n", front_open, front_wall);
    check(front_wall > front_open * 1.25f, "delante del muro rebotan");

    // Una orilla (el fondo sube hacia +X y a 1.5 m es tierra): en seco no hay ondas.
    RippleSimulation beach;
    beach.depth = [](float x, float) { return (1.5f - x) * 0.3f; };
    float dry = 0.0f;
    for (int i = 0; i < 150; ++i) {
        beach.update(camera, 1.0f / 60.0f, plunge(i));
        dry = std::max(dry, std::abs(beach.heightAt(1.8f, 0.0f)));
    }
    check(dry == 0.0f, "las ondas no suben por la tierra");
}

// El fondo: con el, las olas se achican, y en la playa hay olas de orilla.
void testGround() {
    std::printf("El fondo\n");
    // Una playa: el suelo sube 1 m cada 15 hacia +Z; la orilla (nivel 0), en z = 0.
    const auto beach = [](float, float z, float& height) {
        height = z / 15.0f;
        return true;
    };
    check(depthAt(0.0f, -30.0f, 0.0f) == kDeepWater, "sin datos, agua honda");
    updateGround(Vec3{0.0f, 2.0f, -10.0f}, 1, beach);
    check(std::abs(depthAt(3.0f, -30.0f, 0.0f) - 2.0f) < 0.02f, "hondura a 30 m de la orilla");
    check(std::abs(depthAt(0.0f, -700.0f, 0.0f) - 700.0f / 15.0f) < 0.6f, "y a 700 m (nivel grueso)");
    check(depthAt(0.0f, 20.0f, 0.0f) < 0.0f, "en tierra, negativa");
    // Al andar solo se rehacen las filas que entran, y los datos no se descolocan.
    for (int i = 0; i < 40; ++i) updateGround(Vec3{static_cast<float>(i) * 3.7f, 2.0f, -10.0f - static_cast<float>(i) * 2.3f}, 1, beach);
    bool same = true;
    for (int i = 0; i < 300; ++i) {
        const float x = 144.0f + static_cast<float>(i % 17) * 5.0f - 40.0f;
        const float z = -102.0f + static_cast<float>(i % 23) * 4.0f - 40.0f;
        if (std::abs(depthAt(x, z, 0.0f) + z / 15.0f) > 0.05f) same = false;
    }
    check(same, "el anillo sigue a la camara");
    // El suelo cambia (se esculpe): en unos frames, el nuevo.
    const auto deeper = [&](float x, float z, float& height) {
        beach(x, z, height);
        height -= 1.0f;
        return true;
    };
    for (int i = 0; i < 12; ++i) updateGround(Vec3{144.3f, 2.0f, -99.7f}, 2, deeper);
    check(std::abs(depthAt(144.0f, -60.0f, 0.0f) - 5.0f) < 0.03f, "al esculpir se rehace");

    // El oceano de siempre sobre esa playa: mar adentro sus olas; en la orilla, casi nada
    // que suba por la tierra.
    updateGround(Vec3{0.0f, 2.0f, -10.0f}, 3, beach);
    updateGround(Vec3{500.0f, 2.0f, -10.0f}, 3, beach);
    updateGround(Vec3{0.0f, 2.0f, -10.0f}, 3, beach);
    const WaterBody ocean = oceanPreset();
    const core::Mat4 at_origin = core::Mat4::identity();
    float deep = 0.0f;
    float shallow = 0.0f;
    float inland = 0.0f;
    for (int i = 0; i < 400; ++i) {
        const float t = static_cast<float>(i) * 0.21f;
        const float x = static_cast<float>(i % 20) * 4.1f - 40.0f;
        deep = std::max(deep, std::abs(sampleWater(ocean, at_origin, Vec3{x, 0.0f, -600.0f}, t).height));
        shallow = std::max(shallow, std::abs(sampleWater(ocean, at_origin, Vec3{x, 0.0f, -4.0f}, t).height));
        inland = std::max(inland, sampleWater(ocean, at_origin, Vec3{x, 0.0f, 12.0f}, t).height);
    }
    std::printf("  (olas: a 40 m de hondo %.2f m, con 27 cm de agua %.2f m, 12 m tierra adentro %.2f m)\n", deep, shallow, inland);
    check(shallow < deep * 0.6f && shallow < 0.35f, "con poca agua, olas pequenas");
    check(inland < 0.12f, "no pasan por encima de la tierra");
    clearGround();
    check(depthAt(0.0f, 0.0f, 0.0f) == kDeepWater, "vacio, otra vez hondo");
}

// Lo que flota se mece, no bota: una caja que cae al agua se queda quieta pronto.
void testCalmFloat() {
    std::printf("Lo que flota no bota\n");
    ecs::World world;
    ecs::Entity lake_entity = world.create("Lago");
    WaterBody& lake = lake_entity.add<WaterBody>();
    lake = lakePreset();
    lake.wave_height = 0.0f;
    lake.size = core::Vec2{40.0f, 40.0f};
    ecs::Entity crate = world.create("Caja");
    crate.setWorldPosition(Vec3{0.0f, 3.0f, 0.0f});
    crate.add<physics::BoxCollider>();
    crate.add<physics::Rigidbody>();
    physics::PhysicsSystem physics;
    physics.start(world);
    float highest = -10.0f;   // despues de tocar el agua
    float lowest = 10.0f;
    bool wet = false;
    float late_low = 10.0f;
    float late_high = -10.0f;
    for (int i = 0; i < 480; ++i) {
        physics.update(world, 1.0f / 60.0f);
        const float y = crate.worldPosition().y;
        if (y < 0.0f) wet = true;
        if (wet) {
            lowest = std::min(lowest, y);
            if (lowest < y - 0.02f) highest = std::max(highest, y);
        }
        if (i >= 330) {
            late_low = std::min(late_low, y);
            late_high = std::max(late_high, y);
        }
    }
    std::printf("  (baja a %.2f, sube a %.2f; de 5,5 a 8 s se mueve %.1f cm)\n", lowest, highest, (late_high - late_low) * 100.0f);
    check(highest < 0.3f && highest - late_high < 0.1f, "al volver arriba no salta fuera del agua");
    check(late_high - late_low < 0.03f, "a los 5 s de caer desde 3 m esta quieta");
}

// Lo ligero flota mas alto que lo pesado, y nada de lo que flotaba se hunde.
void testFloatsByWeight() {
    std::printf("Flota segun lo que pesa\n");
    const auto rest = [](float mass) {
        ecs::World world;
        auto lake = world.create("Lago");
        lake.add<WaterBody>() = lakePreset();
        lake.get<WaterBody>().wave_height = 0.0f;
        auto raft = world.create("Balsa");
        raft.setWorldPosition(Vec3{0.0f, 0.2f, 0.0f});
        raft.add<physics::BoxCollider>().size = Vec3{3.0f, 1.0f, 2.0f};
        raft.add<physics::Rigidbody>().mass = mass;
        physics::PhysicsSystem physics;
        physics.start(world);
        for (int i = 0; i < 900; ++i) physics.update(world, 1.0f / 60.0f);
        return raft.worldPosition().y;
    };
    const float light = rest(600.0f);
    const float middle = rest(3300.0f);
    const float heavy = rest(20000.0f);
    std::printf("  (600 kg en y = %.2f, 3300 kg en %.2f, 20 t en %.2f)\n", light, middle, heavy);
    check(light > middle + 0.05f && middle > heavy + 0.05f && heavy > -0.35f, "lo ligero, mas alto; lo pesado no se hunde");
}

// La espuma de un rio: detras del escalon, en el estrechamiento y en la orilla
// de fuera de la curva; en el tramo recto y llano, nada.
void testRiverFoam() {
    std::printf("Espuma de los rios\n");
    const auto river = [](std::vector<RiverPoint> points) {
        WaterBody b = riverPreset();
        b.points = std::move(points);
        return riverFoam(riverCenterline(b, core::Mat4::identity(), 1.5f), 1.8f);
    };
    // Cuesta suave y recta de 4 cm por metro: lisa.
    std::vector<RiverPoint> calm;
    for (int i = 0; i <= 8; ++i) calm.push_back(RiverPoint{Vec3{i * 12.0f, -i * 0.48f, 0.0f}, 10.0f});
    float most = 0.0f;
    float bend = 0.0f;
    for (const core::Vec2& f : river(calm)) {
        most = std::max(most, f.x);
        bend = std::max(bend, std::abs(f.y));
    }
    check(most < 0.02f && bend < 0.05f, "recto y con cuesta suave, sin espuma");
    // Un escalon de 1 m a los 48 m.
    std::vector<RiverPoint> step = calm;
    for (std::size_t i = 5; i < step.size(); ++i) step[i].position.y -= 1.0f;
    step.insert(step.begin() + 5, RiverPoint{Vec3{50.0f, -48.0f * 0.04f - 1.0f, 0.0f}, 10.0f});
    WaterBody stepped = riverPreset();
    stepped.points = step;
    const std::vector<RiverSample> line = riverCenterline(stepped, core::Mat4::identity(), 1.5f);
    const std::vector<core::Vec2> foam = riverFoam(line, 1.8f);
    float before = 0.0f;
    float at = 0.0f;
    float after = 0.0f;
    float far = 1.0f;
    for (std::size_t i = 0; i < line.size(); ++i) {
        const float x = line[i].position.x;
        if (x < 40.0f) before = std::max(before, foam[i].x);
        if (x > 47.0f && x < 52.0f) at = std::max(at, foam[i].x);
        if (x > 54.0f && x < 57.0f) after = std::max(after, foam[i].x);
        if (x > 75.0f) far = std::min(far, foam[i].x);
    }
    std::printf("  (antes del escalon %.2f, en el %.2f, 5 m despues %.2f, 27 m despues %.2f)\n", before, at, after, far);
    check(before < 0.05f && at > 0.5f && after > 0.1f && after < at && far < 0.05f, "nace en el escalon y se deshace corriente abajo");
    // Una curva hacia +z: la orilla de fuera es la de -z.
    std::vector<RiverPoint> curve;
    for (int i = 0; i <= 8; ++i) {
        const float a = static_cast<float>(i) * 0.196f;
        curve.push_back(RiverPoint{Vec3{25.0f * std::sin(a), 0.0f, 25.0f * (1.0f - std::cos(a))}, 10.0f});
    }
    const std::vector<core::Vec2> turning = river(curve);
    check(turning[turning.size() / 2].y < -0.3f, "en la curva, a la orilla de fuera");
}

}  // namespace

// Oceano FFT: las olas avanzan con el viento y las crestas son afiladas
// (desplazamiento horizontal hacia ellas), como las de Gerstner.
void testOceanShape() {
    std::printf("Oceano FFT: forma y direccion\n");
    WaterBody ocean = oceanPreset();
    ocean.wind_direction = 0.0f;  // hacia +X
    ocean.wind_spread = 15.0f;
    // Direccion: el perfil a lo largo del viento un momento despues es el de
    // antes desplazado hacia +X.
    constexpr int kSamples = 1600;
    constexpr float kStep = 0.25f;
    std::vector<float> before(kSamples);
    std::vector<float> after(kSamples);
    for (int i = 0; i < kSamples; ++i) {
        before[i] = oceanDisplacement(ocean, static_cast<float>(i) * kStep, 3.0f, 10.0f).y;
        after[i] = oceanDisplacement(ocean, static_cast<float>(i) * kStep, 3.0f, 10.4f).y;
    }
    int best_shift = 0;
    double best_error = 1e30;
    for (int shift = -40; shift <= 40; ++shift) {
        double error = 0.0;
        for (int i = 60; i < kSamples - 60; ++i) {
            const double d = after[i] - before[i - shift];
            error += d * d;
        }
        if (error < best_error) {
            best_error = error;
            best_shift = shift;
        }
    }
    std::printf("  desplazamiento del perfil en 0.4 s: %.2f m\n", best_shift * kStep);
    check(best_shift > 0, "las olas avanzan a favor del viento");

    // Forma: el desplazamiento horizontal junta los puntos en las crestas
    // (afiladas) y los separa en los valles (anchos): dX/dx < 1 arriba y > 1
    // abajo. Con el signo al reves salia justo lo contrario.
    double crest = 0.0;
    double trough = 0.0;
    int crests = 0;
    int troughs = 0;
    for (int i = 0; i < 4000; ++i) {
        const float x = static_cast<float>(i) * 0.37f;
        const Vec3 d = oceanDisplacement(ocean, x, 5.0f, 9.0f);
        const Vec3 d0 = oceanDisplacement(ocean, x - 0.05f, 5.0f, 9.0f);
        const Vec3 d1 = oceanDisplacement(ocean, x + 0.05f, 5.0f, 9.0f);
        const double stretch = 1.0 + (d1.x - d0.x) / 0.1;
        if (d.y > ocean.wave_height * 0.45f) {
            crest += stretch;
            ++crests;
        } else if (d.y < -ocean.wave_height * 0.45f) {
            trough += stretch;
            ++troughs;
        }
    }
    crest /= std::max(crests, 1);
    trough /= std::max(troughs, 1);
    std::printf("  dX/dx en las crestas %.3f, en los valles %.3f\n", crest, trough);
    check(crests > 0 && troughs > 0 && crest < 1.0 && trough > 1.0, "crestas afiladas y valles anchos");
}

int main() {
    testWaves();
    testOceanShape();
    testLakeAndRiver();
    testScene();
    testBuoyancy();
    testRipples();
    testRippleObstacles();
    testGround();
    testCalmFloat();
    testFloatsByWeight();
    testRiverFoam();
    std::printf("\n%d comprobaciones, %d fallos\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
