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
//     camara con 1 cm de margen): nunca descartan algo que cull.comp dibujaria,
//     tampoco con cajas pegadas a los planos y la camara lejos del origen.
//   - RenderSync: los actores sin esqueleto en paralelo (anim.ParallelActors)
//     dan la misma lista de actores que en serie, frame a frame, con props
//     que se mueven, se esconden, se borran, cambian de modelo y de padre
//     (con un VulkanRenderer sin inicializar, como CramionRamCrashTests).
//   - RenderSync: la lista de actores que se conserva entre frames
//     (render.PersistentActors, 4.2) tiene los mismos actores que rehecha
//     entera, tambien cuando entran y salen, al vaciar y rehacer el mundo
//     (deshacer) y al cambiar de modo; y quien no sube su revision, igual
//     que en el frame anterior, byte a byte.
//
// Devuelve 0 si todo va.

#include "CramionCore/asset/AssetManager.h"
#include "CramionCore/asset/AssetTypes.h"
#include "CramionCore/cvar/CVar.h"
#include "CramionCore/ecs/Components.h"
#include "CramionCore/ecs/MathUtil.h"
#include "CramionCore/ecs/RenderSync.h"
#include "CramionCore/ecs/World.h"
#include "CramionCore/jobs/JobSystem.h"
#include "CramionCore/physics/PhysicsComponents.h"
#include "CramionCore/physics/PhysicsSystem.h"
#include "CramionCore/profiling/Profiler.h"

#include <CramionFX/core/CpuZones.h>
#include <CramionFX/core/Frustum.h>
#include <CramionFX/core/Parallel.h>
#include <CramionFX/scene/Scene.h>
#include <CramionFX/vk/VulkanRenderer.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <random>
#include <string>
#include <unordered_map>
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

// Revision: las cajas de arriba caen casi siempre lejos de los planos. Aqui,
// pegadas por fuera a cada plano (de 0 a 2 cm), con la camara lejos del
// origen (hasta 4 km: el origen flotante salta a los 2 km) y planos lejanos
// de hasta 5 km (con near 0,01 el plano lejano sale de restar dos filas casi
// iguales): el margen de 1 cm tiene que cubrir la diferencia de redondeo
// entre core::Frustum (normalizado) e inFrustum de cull.comp justo ahi.
void testFrustumEdges() {
    std::printf("Planos de la vista: cajas pegadas a los bordes, lejos del origen\n");
    std::mt19937 rng(4321);
    std::uniform_real_distribution<double> unit(0.0, 1.0);
    const float nears[] = {0.01f, 0.1f, 0.5f};
    const float fars[] = {500.0f, 2000.0f, 5000.0f};
    int tested[6] = {};
    int culled = 0;
    int wrong = 0;
    double widest_drawn = 0.0;  // lo mas fuera (m) que inFrustum aun da por visible
    for (int view = 0; view < 90; ++view) {
        const double ex = (unit(rng) * 2.0 - 1.0) * 4000.0;
        const double ey = 1.0 + unit(rng) * 300.0;
        const double ez = (unit(rng) * 2.0 - 1.0) * 4000.0;
        const double yaw = unit(rng) * 6.283185307179586;
        const double pitch = (unit(rng) - 0.5) * 1.2;
        const double fx = std::cos(pitch) * std::cos(yaw), fy = std::sin(pitch), fz = std::cos(pitch) * std::sin(yaw);
        const float fov = static_cast<float>(0.5 + unit(rng) * 1.1);
        const float aspect = 16.0f / 9.0f;
        const float near_plane = nears[view % 3];
        const float far_plane = fars[(view / 3) % 3];
        const Vec3 eye{static_cast<float>(ex), static_cast<float>(ey), static_cast<float>(ez)};
        const Vec3 forward{static_cast<float>(fx), static_cast<float>(fy), static_cast<float>(fz)};
        const core::Mat4 vp =
            core::translate(Vec3{static_cast<float>((unit(rng) - 0.5) * 0.002), static_cast<float>((unit(rng) - 0.5) * 0.002),
                                 0.0f}) *
            core::perspective(fov, aspect, near_plane, far_plane) *
            core::lookAt(eye, eye + forward * 10.0f, Vec3{0.0f, 1.0f, 0.0f});
        const core::Frustum frustum(vp);
        // Los planos de cull.comp (mismo orden) en doble y normalizados: los
        // exactos de esta matriz de float, para poner las cajas.
        double planes[6][4];
        for (int k = 0; k < 4; ++k) {
            const double r0 = vp.m[k][0], r1 = vp.m[k][1], r2 = vp.m[k][2], r3 = vp.m[k][3];
            planes[0][k] = r3 + r0;
            planes[1][k] = r3 - r0;
            planes[2][k] = r3 + r1;
            planes[3][k] = r3 - r1;
            planes[4][k] = r2;
            planes[5][k] = r3 - r2;
        }
        for (auto& p : planes) {
            const double length = std::sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
            for (double& v : p) v /= length;
        }
        const auto distance = [&](int k, double x, double y, double z) {
            return planes[k][0] * x + planes[k][1] * y + planes[k][2] * z + planes[k][3];
        };
        // Base de la camara (la de lookAt), en doble.
        double sx = fy * 0.0 - fz * 1.0, sy = fz * 0.0 - fx * 0.0, sz = fx * 1.0 - fy * 0.0;  // cross(f, arriba)
        const double sl = std::sqrt(sx * sx + sy * sy + sz * sz);
        sx /= sl, sy /= sl, sz /= sl;
        const double ux = sy * fz - sz * fy, uy = sz * fx - sx * fz, uz = sx * fy - sy * fx;  // cross(s, f)
        const double t = std::tan(fov * 0.5);
        for (int b = 0; b < 600; ++b) {
            const int k = b % 6;
            // Un punto dentro, a una profundidad que deje llegar al plano k.
            double depth, x, y, half;
            if (k == 4) {  // cerca
                depth = near_plane * (1.5 + unit(rng));
                x = (unit(rng) - 0.5), y = (unit(rng) - 0.5);
                half = near_plane * (0.001 + 0.05 * unit(rng));
            } else {
                const double low = std::max(4.0 * near_plane, 1.0), high = far_plane * 0.8;
                depth = low * std::pow(high / low, unit(rng));
                x = (unit(rng) - 0.5) * 1.4, y = (unit(rng) - 0.5) * 1.4;
                half = std::min(1e-3 * std::pow(2000.0, unit(rng)), 0.02 * depth);
            }
            double px = ex + fx * depth + sx * (x * depth * t * aspect) + ux * (y * depth * t);
            double py = ey + fy * depth + sy * (x * depth * t * aspect) + uy * (y * depth * t);
            double pz = ez + fz * depth + sz * (x * depth * t * aspect) + uz * (y * depth * t);
            // Al plano k (por su normal) y luego fuera, de 0 a 2 cm desde el
            // vertice de la caja mas adentro.
            const double on = distance(k, px, py, pz);
            px -= planes[k][0] * on, py -= planes[k][1] * on, pz -= planes[k][2] * on;
            bool inside_others = true;
            for (int o = 0; o < 6; ++o) {
                if (o != k && distance(o, px, py, pz) < 3.0 * half + 1e-3 * depth) inside_others = false;
            }
            if (!inside_others) continue;
            const double gap = unit(rng) * 0.02;
            const double reach = half * (std::abs(planes[k][0]) + std::abs(planes[k][1]) + std::abs(planes[k][2]));
            const double cx = px - planes[k][0] * (gap + reach);
            const double cy = py - planes[k][1] * (gap + reach);
            const double cz = pz - planes[k][2] * (gap + reach);
            const Vec3 low{static_cast<float>(cx - half), static_cast<float>(cy - half), static_cast<float>(cz - half)};
            const Vec3 high{static_cast<float>(cx + half), static_cast<float>(cy + half), static_cast<float>(cz + half)};
            // Lo que queda fuera de verdad, con la caja ya en float.
            const double outside = -distance(k, planes[k][0] >= 0.0 ? high.x : low.x, planes[k][1] >= 0.0 ? high.y : low.y,
                                             planes[k][2] >= 0.0 ? high.z : low.z);
            ++tested[k];
            constexpr float kMargin = 0.01f;  // el de drawGpuClusters
            const Vec3 margin{kMargin, kMargin, kMargin};
            const bool cpu = frustum.intersects(core::Aabb{low - margin, high + margin});
            const bool gpu = gpuInFrustum(vp, low, high);
            if (gpu) widest_drawn = std::max(widest_drawn, outside);
            if (!cpu) ++culled;
            if (!cpu && gpu) ++wrong;
        }
    }
    const int fewest = *std::min_element(std::begin(tested), std::end(tested));
    check(fewest >= 300, "cajas junto a cada uno de los seis planos (la que menos, " + std::to_string(fewest) + ")");
    check(culled > 3000, "las de mas de 1 cm fuera se descartan (" + std::to_string(culled) + ")");
    check(wrong == 0, "ninguna que cull.comp dibujaria (" + std::to_string(wrong) + "); por redondeo, inFrustum da "
                      "por visible hasta " + std::to_string(widest_drawn * 1000.0) + " mm fuera");
}

// --- RenderSync: actores sin esqueleto en paralelo (anim.ParallelActors) -----

// Un mundo de props con los modelos integrados, igual en las dos pasadas: las
// mismas entidades en el mismo orden (los mismos handles) y los mismos cambios.
struct PropWorld {
    assets::AssetDatabase database;
    assets::AssetManager manager{database};
    ecs::RenderSync sync{manager};
    scene::Scene scene;
    ecs::World world;
    ecs::Entity group;
    std::vector<ecs::Entity> props;
    int created = 0;
};

void addProp(PropWorld& w) {
    static const Uuid kModels[] = {assets::builtin::kCube, assets::builtin::kSphere, assets::builtin::kPlane,
                                   assets::builtin::kCylinder};
    const int i = w.created++;
    // Valores de la cuenta (sin aleatorios: las dos pasadas, iguales).
    const auto wave = [i](int salt) { return 0.5f + 0.5f * std::sin(static_cast<float>(i * 7 + salt * 13) * 0.37f); };
    const ecs::Entity parent = i % 5 == 0 ? w.group : ecs::Entity{};
    ecs::Entity e = w.world.create("Prop " + std::to_string(i), parent,
                                   Uuid{0x5150000000000000ull, static_cast<std::uint64_t>(i) + 1u});
    e.setLocalPosition(Vec3{(wave(1) - 0.5f) * 200.0f, wave(2) * 10.0f, (wave(3) - 0.5f) * 200.0f});
    e.setLocalRotation(ecs::quatFromEulerDegrees(Vec3{wave(4) * 40.0f, wave(5) * 360.0f, 0.0f}));
    e.setLocalScale(Vec3{0.5f + wave(6) * 2.0f, 0.5f + wave(7), 0.5f + wave(8) * 2.0f});
    ecs::MeshRenderer& r = e.add<ecs::MeshRenderer>();
    r.model = assets::AssetRef{kModels[i % 4], assets::AssetType::Model};
    r.tint = Vec3{wave(9), wave(10), wave(11)};
    r.alpha = i % 7 == 0 ? 0.5f : 1.0f;
    r.emission_scale = i % 3 == 0 ? 2.0f : 1.0f;
    r.cast_shadows = static_cast<ecs::ShadowCasting>(i % 3);
    r.render_layers = 1u << (i % 4);
    r.receive_decals = i % 11 != 0;
    r.smooth_fade = i % 19 == 0;
    r.vertex_color = i % 13 == 0;
    r.instance_data[0] = core::Vec4{wave(12), wave(13), 0.0f, 1.0f};
    r.visible = i % 97 != 0;
    w.props.push_back(e);
}

void buildPropWorld(PropWorld& w, int count) {
    w.group = w.world.create("Grupo", {}, Uuid{0x5150000000000000ull, 0x8000000000000000ull});
    for (int i = 0; i < count; ++i) addProp(w);
}

// Los cambios del frame (iguales en los dos mundos).
void changePropWorld(PropWorld& w, int frame) {
    const int n = static_cast<int>(w.props.size());
    switch (frame) {
    case 2:  // el padre se mueve: sus hijos, con la matriz por calcular
        w.group.setLocalPosition(Vec3{3.0f, 0.0f, -2.0f});
        break;
    case 4:  // tintes y algunos se esconden (los huecos de detras cambian de modelo)
        for (int i = 0; i < n; i += 9) w.props[static_cast<std::size_t>(i)].get<ecs::MeshRenderer>().tint = Vec3{1, 0, 0};
        for (int i = 3; i < n; i += 17) w.props[static_cast<std::size_t>(i)].get<ecs::MeshRenderer>().visible = false;
        break;
    case 6:  // se borran unos y entran otros
        for (int i = 10; i < 20 && i < n; ++i) w.world.destroy(w.props[static_cast<std::size_t>(i)]);
        w.props.erase(w.props.begin() + 10, w.props.begin() + std::min(20, n));
        for (int k = 0; k < 10; ++k) addProp(w);
        break;
    case 8:  // otro modelo
        for (int i = 1; i < n; i += 23) {
            w.props[static_cast<std::size_t>(i)].get<ecs::MeshRenderer>().model =
                assets::AssetRef{assets::builtin::kSphere, assets::AssetType::Model};
        }
        break;
    case 10:  // otra escala (otra esfera)
        for (int i = 0; i < n; i += 4) w.props[static_cast<std::size_t>(i)].setLocalScale(Vec3{3.0f, 0.25f, 1.5f});
        break;
    case 12:  // el padre gira
        w.group.setLocalRotation(ecs::quatFromEulerDegrees(Vec3{0.0f, 30.0f, 0.0f}));
        break;
    case 14:  // vuelven los escondidos; otros cambian de padre
        for (ecs::Entity e : w.props) e.get<ecs::MeshRenderer>().visible = true;
        for (int i = 2; i < n; i += 31) w.props[static_cast<std::size_t>(i)].setParent(w.group);
        break;
    default:
        break;
    }
}

bool sameActor(const scene::Actor& p, const scene::Actor& q) {
    const auto same_bytes = [](const auto& x, const auto& y) { return std::memcmp(&x, &y, sizeof(x)) == 0; };
    const std::vector<core::Mat4>& pb = p.animator.boneMatrices();
    const std::vector<core::Mat4>& qb = q.animator.boneMatrices();
    return p.model == q.model && p.id == q.id && same_bytes(p.transform, q.transform) &&
           same_bytes(p.bounds_center, q.bounds_center) && same_bytes(p.bounds_radius, q.bounds_radius) &&
           p.cast_shadows == q.cast_shadows && p.shadows_only == q.shadows_only && p.layers == q.layers &&
           p.lightmap_layer == q.lightmap_layer && same_bytes(p.lightmap_scale_offset, q.lightmap_scale_offset) &&
           same_bytes(p.tint, q.tint) && same_bytes(p.emission_scale, q.emission_scale) &&
           p.receive_decals == q.receive_decals && p.smooth_fade == q.smooth_fade && p.vertex_color == q.vertex_color &&
           same_bytes(p.instance_data, q.instance_data) && p.blend_weights == q.blend_weights &&
           pb.size() == qb.size() && (pb.empty() || std::memcmp(pb.data(), qb.data(), pb.size() * sizeof(core::Mat4)) == 0);
}

// Los mismos actores, en el orden que sea (la lista persistente no sigue el de
// la Jerarquia), y cada entidad en el hueco que dice actorIndex.
bool sameActorSet(PropWorld& whole, PropWorld& kept, std::string& where) {
    const std::vector<scene::Actor>& x = whole.scene.actors();
    const std::vector<scene::Actor>& y = kept.scene.actors();
    if (x.size() != y.size()) {
        where = "numero de actores " + std::to_string(x.size()) + " / " + std::to_string(y.size());
        return false;
    }
    std::unordered_map<std::uint64_t, std::size_t> by_id;
    for (std::size_t i = 0; i < y.size(); ++i) by_id[y[i].id] = i;
    for (std::size_t i = 0; i < x.size(); ++i) {
        const auto found = by_id.find(x[i].id);
        if (found == by_id.end() || !sameActor(x[i], y[found->second])) {
            where = "actor " + std::to_string(x[i].id) + (found == by_id.end() ? " (falta)" : "");
            return false;
        }
        const ecs::Entity e = kept.sync.entityForActor(kept.world, static_cast<std::uint32_t>(found->second));
        if (!e.valid() || static_cast<std::uint64_t>(entt::to_integral(e.handle())) + 1u != x[i].id ||
            kept.sync.actorIndex(e) != static_cast<int>(found->second)) {
            where = "indice del actor " + std::to_string(x[i].id);
            return false;
        }
    }
    return true;
}

bool sameActors(PropWorld& a, PropWorld& b, std::string& where) {
    const std::vector<scene::Actor>& x = a.scene.actors();
    const std::vector<scene::Actor>& y = b.scene.actors();
    if (x.size() != y.size()) {
        where = "numero de actores " + std::to_string(x.size()) + " / " + std::to_string(y.size());
        return false;
    }
    const auto same_bytes = [](const auto& p, const auto& q) { return std::memcmp(&p, &q, sizeof(p)) == 0; };
    for (std::size_t i = 0; i < x.size(); ++i) {
        const scene::Actor& p = x[i];
        const scene::Actor& q = y[i];
        const std::vector<core::Mat4>& pb = p.animator.boneMatrices();
        const std::vector<core::Mat4>& qb = q.animator.boneMatrices();
        const bool ok =
            p.model == q.model && p.id == q.id && same_bytes(p.transform, q.transform) &&
            same_bytes(p.bounds_center, q.bounds_center) && same_bytes(p.bounds_radius, q.bounds_radius) &&
            p.cast_shadows == q.cast_shadows && p.shadows_only == q.shadows_only && p.layers == q.layers &&
            p.lightmap_layer == q.lightmap_layer && same_bytes(p.lightmap_scale_offset, q.lightmap_scale_offset) &&
            same_bytes(p.tint, q.tint) && same_bytes(p.emission_scale, q.emission_scale) &&
            p.receive_decals == q.receive_decals && p.smooth_fade == q.smooth_fade && p.vertex_color == q.vertex_color &&
            same_bytes(p.instance_data, q.instance_data) && p.blend_weights == q.blend_weights &&
            pb.size() == qb.size() && (pb.empty() || std::memcmp(pb.data(), qb.data(), pb.size() * sizeof(core::Mat4)) == 0) &&
            a.sync.entityForActor(a.world, static_cast<std::uint32_t>(i)).handle() ==
                b.sync.entityForActor(b.world, static_cast<std::uint32_t>(i)).handle();
        if (!ok) {
            where = "actor " + std::to_string(i);
            return false;
        }
    }
    return true;
}

void testRenderSyncActors() {
    std::printf("RenderSync: actores sin esqueleto en paralelo (anim.ParallelActors) frente a en serie\n");
    // Sin GPU: el renderizador sin inicializar (no se destruye: sin
    // inicializar no hace falta; como en CramionRamCrashTests).
    static gfx::VulkanRenderer* renderer = new gfx::VulkanRenderer();
    constexpr int kProps = 1500;
    constexpr int kFrames = 18;
    prof::setEnabled(true);
    setCVar("render.PersistentActors", "0");  // (el reparto es el de la lista entera; la otra, abajo)
    const auto counter_max = [](const char* name) {
        for (const prof::CounterStats& c : prof::counters(kFrames)) {
            if (c.name == name) return c.max;
        }
        return -1.0;
    };
    for (const int workers : kWorkerCounts) {
        jobs::setWorkerCount(workers);
        auto serial = std::make_unique<PropWorld>();
        auto parallel = std::make_unique<PropWorld>();
        buildPropWorld(*serial, kProps);
        buildPropWorld(*parallel, kProps);
        bool same = true;
        std::string where;
        std::size_t most = 0;
        prof::reset();
        for (int frame = 0; frame < kFrames && same; ++frame) {
            changePropWorld(*serial, frame);
            changePropWorld(*parallel, frame);
            setCVar("anim.ParallelActors", "0");
            serial->sync.sync(serial->world, serial->scene, *renderer, 0.016f);
            setCVar("anim.ParallelActors", "1");
            prof::beginFrame();  // (los contadores, solo los de esta)
            parallel->sync.sync(parallel->world, parallel->scene, *renderer, 0.016f);
            prof::endFrame();
            most = std::max(most, parallel->scene.actors().size());
            if (!sameActors(*serial, *parallel, where)) {
                same = false;
                where = "frame " + std::to_string(frame) + ": " + where;
            }
        }
        check(most >= 1000, std::to_string(workers) + " hilos: hay actores de sobra para repartir (" +
                                std::to_string(most) + ")");
        check(same, std::to_string(workers) + " hilos: la lista de actores, igual que en serie" +
                        (same ? std::string() : " (distinto: " + where + ")"));
        if (workers > 0) {
            // Que la prueba pase por los dos caminos: en paralelo, y los
            // movidos este frame (matriz por calcular), en serie al final.
            const double spread = counter_max("Actores en paralelo");
            const double moved = counter_max("Actores movidos (en serie)");
            check(spread > 1000.0 && moved > 0.0, std::to_string(workers) + " hilos: en paralelo " +
                                                      std::to_string(static_cast<int>(spread)) + ", movidos en serie " +
                                                      std::to_string(static_cast<int>(moved)));
        }
    }
    setCVar("anim.ParallelActors", "1");
    setCVar("render.PersistentActors", "1");
    jobs::setWorkerCount(-1);
}

// --- RenderSync: la lista que se conserva entre frames (render.PersistentActors)

void testPersistentActors() {
    std::printf("RenderSync: la lista de actores conservada entre frames frente a rehecha entera\n");
    static gfx::VulkanRenderer* renderer = new gfx::VulkanRenderer();
    constexpr int kProps = 1200;
    constexpr int kFrames = 60;
    prof::setEnabled(true);
    for (const int workers : kWorkerCounts) {
        jobs::setWorkerCount(workers);
        auto whole = std::make_unique<PropWorld>();
        auto kept = std::make_unique<PropWorld>();
        buildPropWorld(*whole, kProps);
        buildPropWorld(*kept, kProps);
        bool same = true, honest = true;
        std::string where;
        std::unordered_map<std::uint64_t, scene::Actor> before;
        std::size_t untouched = 0, seen = 0;
        prof::reset();
        const auto change = [&](PropWorld& w, int frame) {
            if (frame < 18) {
                changePropWorld(w, frame);
                return;
            }
            std::mt19937 rng(static_cast<unsigned>(frame) * 977u);
            const auto pick = [&]() -> ecs::Entity& { return w.props[rng() % w.props.size()]; };
            if (frame == 30 || frame == 31) {  // deshacer: el mundo se vacia y vuelven los mismos handles y versiones
                w.world.clear();
                w.props.clear();
                w.created = frame == 30 ? 5 : 0;  // otros sitios para los mismos handles
                buildPropWorld(w, kProps);
                return;
            }
            for (int k = 0; k < 20; ++k) pick().setLocalPosition(Vec3{static_cast<float>(rng() % 100), 1.0f, static_cast<float>(k)});
            for (int k = 0; k < 3; ++k) pick().get<ecs::MeshRenderer>().emission_scale = static_cast<float>(rng() % 5);
            pick().get<ecs::MeshRenderer>().visible = false;
            pick().get<ecs::MeshRenderer>().visible = true;
            pick().setActive(false);
            pick().setActive(true);
            pick().get<ecs::EntityInfo>().active = rng() % 2 == 0;  // (a mano, sin avisar)
            pick().get<ecs::EntityInfo>().editor_hidden = rng() % 2 == 0;
            if (frame % 3 == 0) {
                for (int k = 0; k < 7; ++k) {  // salen y entran (el indice de la entidad se reutiliza)
                    const std::size_t at = rng() % w.props.size();
                    w.world.destroy(w.props[at]);
                    w.props.erase(w.props.begin() + static_cast<std::ptrdiff_t>(at));
                }
                for (int k = 0; k < static_cast<int>(rng() % 12); ++k) addProp(w);
            }
        };
        for (int frame = 0; frame < kFrames && same && honest; ++frame) {
            change(*whole, frame);
            change(*kept, frame);
            setCVar("render.PersistentActors", "0");
            whole->sync.sync(whole->world, whole->scene, *renderer, 0.016f);
            setCVar("render.PersistentActors", frame == 45 ? "0" : "1");  // (un frame en el otro modo)
            kept->sync.sync(kept->world, kept->scene, *renderer, 0.016f);
            if (!sameActorSet(*whole, *kept, where)) {
                same = false;
                where = "frame " + std::to_string(frame) + ": " + where;
            }
            std::unordered_map<std::uint64_t, scene::Actor> now;
            for (const scene::Actor& actor : kept->scene.actors()) {
                ++seen;
                const auto last = before.find(actor.id);
                if (actor.revision == 0) honest = false;
                if (last != before.end() && last->second.revision == actor.revision) {
                    ++untouched;
                    if (!sameActor(last->second, actor)) honest = false;
                }
                now.emplace(actor.id, actor);
            }
            if (!honest && where.empty()) where = "frame " + std::to_string(frame);
            before.swap(now);
        }
        const std::string threads = std::to_string(workers) + " hilos: ";
        check(same, threads + "los mismos actores que rehaciendola" + (same ? std::string() : " (distinto: " + where + ")"));
        check(honest, threads + "quien no sube su revision no ha cambiado" + (honest ? std::string() : " (" + where + ")"));
        check(untouched * 10 > seen * 8, threads + "casi todos se quedan como estaban (" +
                                             std::to_string(untouched * 100 / std::max<std::size_t>(seen, 1)) + " %)");
    }
    setCVar("render.PersistentActors", "1");
    jobs::setWorkerCount(-1);
}

// Lo que tarda un parallelFor corto (los de un frame) frente al de la 4.1, que metia
// cada trozo en la cola como una tarea suelta. Solo informa.
void testParallelForCost() {
    std::printf("Coste de repartir (us de media; entre medias, 60 us de trabajo en serie)\n");
    jobs::setWorkerCount(-1);
    using Clock = std::chrono::steady_clock;
    const auto work = [](double us) {
        const auto until = Clock::now() + std::chrono::nanoseconds(static_cast<long long>(us * 1000.0));
        while (Clock::now() < until) {
        }
    };
    const auto old_for = [](std::size_t count, std::size_t chunk, const std::function<void(std::size_t, std::size_t)>& body) {
        const jobs::JobHandle group = std::make_shared<jobs::JobCounter>();
        for (std::size_t begin = chunk; begin < count; begin += chunk) {
            const std::size_t end = std::min(count, begin + chunk);
            jobs::schedule([&body, begin, end] { body(begin, end); }, group, jobs::Priority::High, "parallelFor");
        }
        body(0, std::min(chunk, count));
        jobs::wait(group);
    };
    struct Case {
        std::size_t chunks;
        double us;
    };
    for (const Case c : {Case{8, 5.0}, Case{19, 10.0}, Case{60, 2.0}, Case{60, 10.0}, Case{60, 40.0}}) {
        std::printf("  %2zu trozos de %4.0f us (en serie %5.0f):", c.chunks, c.us, c.chunks * c.us);
        for (const bool old : {true, false}) {
            const std::function<void(std::size_t, std::size_t)> body = [&](std::size_t b, std::size_t e) { work(c.us * static_cast<double>(e - b)); };
            std::vector<double> times;
            for (int i = 0; i < 300; ++i) {
                work(60.0);
                const auto start = Clock::now();
                if (old) old_for(c.chunks, 1, body);
                else jobs::parallelFor(c.chunks, 1, body);
                times.push_back(std::chrono::duration<double, std::micro>(Clock::now() - start).count());
            }
            std::sort(times.begin(), times.end());
            std::printf("  %s %6.1f", old ? "tareas sueltas" : "| ahora", times[times.size() / 2]);
        }
        std::printf("\n");
    }
}

}  // namespace

int main() {
    std::printf("== v31-hilos: lo repartido entre hilos da lo mismo que en serie ==\n");
    testParallelFor();
    testFxZones();
    testFrustumPlanes();
    testFrustumEdges();
    testPhysicsParallelSync();
    testRenderSyncActors();
    testPersistentActors();
    testParallelForCost();
    jobs::shutdown();
    std::printf("\n%d comprobaciones, %d fallos\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
