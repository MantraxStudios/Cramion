// Pruebas de v31-hilos (consola, sin GPU): lo que se reparte entre los hilos
// del JobSystem en el frame tiene que dar exactamente lo mismo que en serie,
// con cualquier numero de hilos (0 = todo en el hilo que llama).
//
//   - core::parallelFor de CramionFX (el gancho que instala el JobSystem):
//     cada indice una vez, el mismo resultado que en serie.
//   - Zonas de CramionFX (CR_FX_ZONE, cpuZoneRecord) en el perfilador.
//   - Fisica: la comprobacion en paralelo de los colliders
//     (physics.ParallelSync) frente a la de siempre, frame a frame, con
//     cambios sin aviso (tamano, trigger, capa), padres que se mueven, se
//     desactivan o se borran, cinematicos y dinamicos.
//   - Lotes enteros fuera de la vista (drawGpuClusters: core::Frustum de la
//     camara con 1 cm de margen): nunca descartan algo que cull.comp dibujaria.
//
// Devuelve 0 si todo va.

#include "CramionCore/cvar/CVar.h"
#include "CramionCore/ecs/Components.h"
#include "CramionCore/ecs/World.h"
#include "CramionCore/jobs/JobSystem.h"
#include "CramionCore/physics/PhysicsComponents.h"
#include "CramionCore/physics/PhysicsSystem.h"
#include "CramionCore/profiling/Profiler.h"

#include <CramionFX/core/CpuZones.h>
#include <CramionFX/core/Frustum.h>
#include <CramionFX/core/Parallel.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>

using namespace cramion;
using core::Vec3;

namespace {

int failures = 0;
int checks = 0;

void check(bool condition, const std::string& what) {
    ++checks;
    std::printf("  %s %s\n", condition ? "OK   " : "FALLO", what.c_str());
    if (!condition) ++failures;
}

const int kWorkerCounts[] = {0, 1, 3, 8};

// --- core::parallelFor (CramionFX) -------------------------------------------

void testParallelFor() {
    std::printf("core::parallelFor (CramionFX) con el gancho del JobSystem\n");
    check(core::parallelAvailable(), "el JobSystem instala el gancho al arrancar");
    for (const int workers : kWorkerCounts) {
        jobs::setWorkerCount(workers);
        for (const std::size_t count : {std::size_t{0}, std::size_t{1}, std::size_t{7}, std::size_t{1000},
                                        std::size_t{100000}}) {
            for (const std::size_t grain : {std::size_t{1}, std::size_t{64}, std::size_t{4096}}) {
                std::vector<std::uint32_t> visits(count, 0);
                std::vector<double> out(count, 0.0);
                core::parallelFor(count, grain, [&](std::size_t begin, std::size_t end) {
                    for (std::size_t i = begin; i < end; ++i) {
                        ++visits[i];
                        out[i] = std::sqrt(static_cast<double>(i)) * 3.0 + 1.0;
                    }
                });
                bool once = true;
                bool same = true;
                for (std::size_t i = 0; i < count; ++i) {
                    once = once && visits[i] == 1;
                    same = same && out[i] == std::sqrt(static_cast<double>(i)) * 3.0 + 1.0;
                }
                if (!once || !same) {
                    check(false, std::to_string(workers) + " hilos, " + std::to_string(count) + " elementos, grano " +
                                     std::to_string(grain) + ": cada indice una vez y como en serie");
                    return;
                }
            }
        }
        check(true, std::to_string(workers) + " hilos: cada indice una vez y el mismo resultado que en serie");
    }
}

// --- Zonas de CramionFX en el perfilador -------------------------------------

bool hasZone(const char* name) {
    for (const prof::ZoneStats& z : prof::stats(4)) {
        if (z.name == name) return true;
    }
    return false;
}

void testFxZones() {
    std::printf("Zonas de CramionFX (CR_FX_ZONE, cpuZoneRecord) en el perfilador\n");
    prof::setEnabled(true);
    prof::reset();
    prof::beginFrame();
    {
        CR_FX_ZONE("v31: zona de FX");
        const auto start = std::chrono::steady_clock::now();
        core::cpuZoneRecord("v31: pase grabado", start, start + std::chrono::microseconds(50));
    }
    prof::endFrame();
    check(hasZone("v31: zona de FX"), "CR_FX_ZONE sale en Insights");
    check(hasZone("v31: pase grabado"), "cpuZoneRecord sale en Insights");
}

// --- Fisica: physics.ParallelSync frente a la comprobacion en serie ----------

struct Frame {
    std::uint32_t bodies = 0;
    std::vector<std::uint8_t> has_body;
    std::vector<float> positions;  // dinamicos y cinematicos (x, y, z)
    std::vector<float> rays;       // distancia (o -1) y entidad tocada de cada rayo
    // Por pieza: lo que toca una esfera pequena a 0.8 m de su centro (solo
    // una caja crecida llega), con triggers y sin ellos.
    std::vector<std::uint32_t> probes;
};

bool sameFrames(const std::vector<Frame>& a, const std::vector<Frame>& b, std::string& where) {
    if (a.size() != b.size()) {
        where = "numero de frames";
        return false;
    }
    for (std::size_t f = 0; f < a.size(); ++f) {
        const auto tag = [&](const char* what) { return std::string(what) + " en el frame " + std::to_string(f); };
        if (a[f].bodies != b[f].bodies) {
            where = tag("cuerpos") + " (" + std::to_string(a[f].bodies) + " / " + std::to_string(b[f].bodies) + ")";
            return false;
        }
        if (a[f].has_body != b[f].has_body) {
            where = tag("hasBody");
            return false;
        }
        if (a[f].positions.size() != b[f].positions.size() ||
            std::memcmp(a[f].positions.data(), b[f].positions.data(), a[f].positions.size() * sizeof(float)) != 0) {
            where = tag("posiciones");
            return false;
        }
        if (a[f].rays.size() != b[f].rays.size() ||
            std::memcmp(a[f].rays.data(), b[f].rays.data(), a[f].rays.size() * sizeof(float)) != 0) {
            where = tag("rayos");
            return false;
        }
        if (a[f].probes != b[f].probes) {
            where = tag("sondas");
            return false;
        }
    }
    return true;
}

// Una ciudad de juguete: padres con piezas (como los props), dinamicos que
// caen, cinematicos que se mueven y cambios sin avisar a la fisica.
std::vector<Frame> runScenario() {
    using namespace physics;
    ecs::World world;
    std::vector<ecs::Entity> tracked;  // en orden de creacion (hasBody)
    std::vector<ecs::Entity> movers;   // dinamicos y cinematicos (posiciones)

    ecs::Entity floor = world.create("Suelo");
    floor.add<PlaneCollider>();
    tracked.push_back(floor);
    std::vector<ecs::Entity> parents;
    for (int i = 0; i < 300; ++i) {
        ecs::Entity parent = world.create("Prop_" + std::to_string(i));
        parent.setLocalPosition(Vec3{static_cast<float>(i % 20) * 4.0f, 0.0f, static_cast<float>(i / 20) * 4.0f});
        parents.push_back(parent);
        for (int k = 0; k < 3; ++k) {
            ecs::Entity piece = world.create("Malla", parent);
            piece.setLocalPosition(Vec3{0.0f, 0.5f + static_cast<float>(k), 0.0f});
            BoxCollider& box = piece.add<BoxCollider>();
            box.size = Vec3{1.0f + 0.1f * static_cast<float>(k), 1.0f, 1.0f};
            tracked.push_back(piece);
        }
    }
    for (int i = 0; i < 24; ++i) {
        ecs::Entity box = world.create("Dinamico");
        box.setWorldPosition(Vec3{1.0f + static_cast<float>(i % 6) * 9.0f, 8.0f + static_cast<float>(i) * 0.7f,
                                  1.0f + static_cast<float>(i / 6) * 9.0f});
        box.add<BoxCollider>();
        box.add<Rigidbody>().type = BodyType::Dynamic;
        tracked.push_back(box);
        movers.push_back(box);
    }
    for (int i = 0; i < 6; ++i) {
        ecs::Entity kinematic = world.create("Cinematico");
        kinematic.setWorldPosition(Vec3{static_cast<float>(i) * 10.0f, 6.0f, 30.0f});
        kinematic.add<BoxCollider>().size = Vec3{3.0f, 0.5f, 3.0f};
        kinematic.add<Rigidbody>().type = BodyType::Kinematic;
        tracked.push_back(kinematic);
        movers.push_back(kinematic);
    }
    ecs::Entity character = world.create("Personaje");
    character.setWorldPosition(Vec3{40.0f, 2.0f, 40.0f});
    character.add<CharacterController>();
    character.add<BoxCollider>();  // lo ignora: el personaje es su collider
    tracked.push_back(character);

    PhysicsSystem physics;
    physics.start(world);
    std::vector<Frame> frames;
    std::vector<ecs::Entity> created;
    for (int f = 0; f < 70; ++f) {
        // Cambios entre frames, como los haria un script (sin avisar).
        for (int i = 0; i < static_cast<int>(movers.size()); ++i) {
            if (movers[i].get<Rigidbody>().type != BodyType::Kinematic) continue;
            movers[i].setWorldPosition(Vec3{static_cast<float>(i) * 10.0f + std::sin(static_cast<float>(f) * 0.1f) * 2.0f,
                                            6.0f, 30.0f});
        }
        if (f == 10) {
            for (int i = 1; i < 60; i += 7) tracked[i].get<BoxCollider>().size = Vec3{2.0f, 0.3f, 2.0f};
        }
        if (f == 15) tracked[5].get<BoxCollider>().material.is_trigger = true;
        if (f == 20) parents[7].setActive(false);
        if (f == 25) parents[7].setActive(true);
        if (f == 30) {
            world.destroy(parents[11]);
            for (int i = 0; i < 5; ++i) {
                ecs::Entity extra = world.create("Nuevo");
                extra.setWorldPosition(Vec3{static_cast<float>(i) * 3.0f, 0.5f, -6.0f});
                extra.add<BoxCollider>();
                created.push_back(extra);
            }
        }
        if (f == 35) parents[3].setLocalPosition(Vec3{100.0f, 0.0f, 100.0f});  // sus piezas, con la matriz sin calcular
        if (f == 40) tracked[9].get<ecs::EntityInfo>().layer = kLayerIgnoreRaycast;  // fuera de las consultas
        if (f == 45) tracked[13].get<BoxCollider>().center = Vec3{0.0f, 0.25f, 0.0f};
        if (f == 50) {
            // Sin fisica de golpe: se quita el componente.
            tracked[17].remove<BoxCollider>();
        }

        physics.update(world, 1.0f / 60.0f, true);

        Frame frame;
        frame.bodies = physics.bodyCount();
        for (const ecs::Entity& e : tracked) frame.has_body.push_back(e.valid() && physics.hasBody(e) ? 1 : 0);
        for (const ecs::Entity& e : created) frame.has_body.push_back(e.valid() && physics.hasBody(e) ? 1 : 0);
        for (const ecs::Entity& e : movers) {
            const Vec3 p = e.worldPosition();
            frame.positions.insert(frame.positions.end(), {p.x, p.y, p.z});
        }
        for (int x = 0; x < 16; ++x) {
            for (int z = 0; z < 16; ++z) {
                RaycastHit hit;
                const Vec3 origin{static_cast<float>(x) * 5.3f - 2.0f, 30.0f, static_cast<float>(z) * 4.1f - 8.0f};
                const bool any = physics.raycast(origin, Vec3{0.0f, -1.0f, 0.0f}, 100.0f, hit);
                frame.rays.push_back(any ? hit.distance : -1.0f);
                frame.rays.push_back(any ? static_cast<float>(entt::to_integral(hit.entity.handle())) : -1.0f);
            }
        }
        for (const ecs::Entity& e : tracked) {
            if (!e.valid() || !e.has<BoxCollider>() || e.has<Rigidbody>()) continue;
            const Vec3 p = e.worldPosition() + Vec3{0.8f, 0.0f, 0.0f};
            QueryFilter with_triggers;
            with_triggers.triggers = QueryTriggers::Collide;
            with_triggers.record = false;
            QueryFilter solid_only = with_triggers;
            solid_only.triggers = QueryTriggers::Ignore;
            frame.probes.push_back(static_cast<std::uint32_t>(physics.overlapSphere(p, 0.1f, with_triggers).size()));
            frame.probes.push_back(static_cast<std::uint32_t>(physics.overlapSphere(p, 0.1f, solid_only).size()));
        }
        frames.push_back(std::move(frame));
    }
    physics.stop();
    return frames;
}

bool setCVar(const char* name, const char* value) {
    std::string error;
    return cvar::Registry::instance().set(name, value, &error);
}

void testPhysicsParallelSync() {
    std::printf("Fisica: comprobacion de colliders en paralelo (physics.ParallelSync)\n");
    jobs::setWorkerCount(0);
    check(setCVar("physics.ParallelSync", "false"), "physics.ParallelSync existe");
    const std::vector<Frame> serial = runScenario();
    check(serial.size() == 70 && serial.front().bodies > 900, "la escena de prueba tiene sus cuerpos (" +
                                                                   std::to_string(serial.front().bodies) + ")");
    // Los cambios sin aviso se notan en las consultas (si no, la comparacion
    // de abajo no probaria nada): la caja crecida, el trigger, la capa...
    int changes = 0;
    for (std::size_t f = 1; f < serial.size(); ++f) {
        if (serial[f].probes != serial[f - 1].probes || serial[f].bodies != serial[f - 1].bodies) ++changes;
    }
    check(changes >= 5, "los cambios de la escena se ven en las consultas (" + std::to_string(changes) + " frames)");
    setCVar("physics.ParallelSync", "true");
    for (const int workers : kWorkerCounts) {
        jobs::setWorkerCount(workers);
        std::string where;
        const bool same = sameFrames(serial, runScenario(), where);
        check(same, std::to_string(workers) + " hilos: los mismos cuerpos, posiciones y rayos que en serie" +
                        (same ? std::string() : " (distinto: " + where + ")"));
    }
}

// --- Planos de la vista (lotes fuera de la vista) ----------------------------

// inFrustum de cull.comp, tal cual (sin normalizar).
bool gpuInFrustum(const core::Mat4& m, const Vec3& low, const Vec3& high) {
    float r[4][4];
    for (int row = 0; row < 4; ++row) {
        for (int col = 0; col < 4; ++col) r[row][col] = m.m[col][row];
    }
    float planes[6][4];
    for (int k = 0; k < 4; ++k) {
        planes[0][k] = r[3][k] + r[0][k];
        planes[1][k] = r[3][k] - r[0][k];
        planes[2][k] = r[3][k] + r[1][k];
        planes[3][k] = r[3][k] - r[1][k];
        planes[4][k] = r[2][k];
        planes[5][k] = r[3][k] - r[2][k];
    }
    for (const auto& p : planes) {
        const float x = p[0] >= 0.0f ? high.x : low.x;
        const float y = p[1] >= 0.0f ? high.y : low.y;
        const float z = p[2] >= 0.0f ? high.z : low.z;
        if (p[0] * x + p[1] * y + p[2] * z + p[3] < 0.0f) return false;
    }
    return true;
}

void testFrustumPlanes() {
    std::printf("Planos de la vista: un lote fuera nunca tiene un cluster que la GPU dibujaria\n");
    std::mt19937 rng(1234);
    std::uniform_real_distribution<float> pos(-300.0f, 300.0f);
    std::uniform_real_distribution<float> size(0.05f, 40.0f);
    std::uniform_real_distribution<float> unit(0.0f, 1.0f);
    int culled = 0;
    int wrong = 0;
    for (int view = 0; view < 40; ++view) {
        const Vec3 eye{pos(rng) * 0.2f, 1.0f + unit(rng) * 30.0f, pos(rng) * 0.2f};
        const Vec3 target{pos(rng), unit(rng) * 10.0f, pos(rng)};
        const core::Mat4 projection = core::perspective(0.6f + unit(rng) * 0.8f, 16.0f / 9.0f, 0.1f, 2000.0f);
        const core::Mat4 view_matrix = core::lookAt(eye, target, Vec3{0.0f, 1.0f, 0.0f});
        // Con un poco de jitter de TAA, como el uniform de la camara.
        const core::Mat4 vp =
            core::translate(Vec3{(unit(rng) - 0.5f) * 0.002f, (unit(rng) - 0.5f) * 0.002f, 0.0f}) * projection * view_matrix;
        const core::Frustum frustum(vp);
        for (int b = 0; b < 400; ++b) {
            // Un lote: varios clusteres; su caja es la union.
            std::vector<core::Aabb> clusters;
            const Vec3 base{pos(rng), pos(rng) * 0.1f, pos(rng)};
            core::Aabb batch{base, base};
            for (int c = 0; c < 6; ++c) {
                const Vec3 low{base.x + pos(rng) * 0.05f, base.y + pos(rng) * 0.02f, base.z + pos(rng) * 0.05f};
                const Vec3 high{low.x + size(rng), low.y + size(rng), low.z + size(rng)};
                clusters.push_back(core::Aabb{low, high});
                batch.min = Vec3{std::min(batch.min.x, low.x), std::min(batch.min.y, low.y), std::min(batch.min.z, low.z)};
                batch.max = Vec3{std::max(batch.max.x, high.x), std::max(batch.max.y, high.y), std::max(batch.max.z, high.z)};
            }
            // Como drawGpuClusters: la caja del lote crecida 1 cm por lado.
            constexpr float kMargin = 0.01f;
            const Vec3 margin{kMargin, kMargin, kMargin};
            if (frustum.intersects(core::Aabb{batch.min - margin, batch.max + margin})) continue;
            ++culled;
            for (const core::Aabb& c : clusters) {
                if (gpuInFrustum(vp, c.min, c.max)) ++wrong;
            }
        }
    }
    check(culled > 1000, "se descartan lotes (" + std::to_string(culled) + ")");
    check(wrong == 0, "ninguno con un cluster que cull.comp dibujaria (" + std::to_string(wrong) + ")");
}

}  // namespace

int main() {
    std::printf("== v31-hilos: lo repartido entre hilos da lo mismo que en serie ==\n");
    testParallelFor();
    testFxZones();
    testFrustumPlanes();
    testPhysicsParallelSync();
    jobs::shutdown();
    std::printf("\n%d comprobaciones, %d fallos\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
