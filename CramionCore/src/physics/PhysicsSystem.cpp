// PhysicsSystem sobre Jolt Physics.
//
// Capas: la capa de la entidad (0..31) va en los 5 bits bajos de la
// ObjectLayer de Jolt y el bit 5 marca los cuerpos que no se mueven. Hay dos
// capas de broadphase (quietos / moviles); la matriz de PhysicsSettings decide
// que pares de capas chocan.
//
// Cada entidad con colliders tiene hasta dos cuerpos: el solido (sus
// colliders normales) y el sensor (sus triggers). Si la entidad se mueve
// (dinamica o cinematica), el sensor es cinematico y la acompana.
//
// Los callbacks de contacto de Jolt llegan desde sus hilos: solo se apuntan
// (con un mutex) y tras cada paso, en el hilo de update(), se convierten en
// eventos Enter / Stay / Exit por pareja de cuerpos.

#include "CramionCore/physics/PhysicsSystem.h"

#include "CramionCore/asset/AssetManager.h"
#include "CramionCore/ecs/Components.h"
#include "CramionCore/ecs/MathUtil.h"
#include "CramionCore/modeling/EditableMesh.h"
#include "CramionCore/audio/Audio.h"
#include "CramionCore/cvar/CVar.h"
#include "CramionCore/input/InputActions.h"
#include "CramionCore/jobs/JobSystem.h"
#include "CramionCore/physics/Cloth.h"
#include "CramionCore/physics/Destruction.h"
#include "CramionCore/physics/Particles.h"
#include "CramionCore/physics/Ragdoll.h"
#include "CramionCore/physics/SoftBody.h"
#include "CramionCore/profiling/Profiler.h"
#include "JointSet.h"
#include "CramionCore/terrain/Terrain.h"
#include "CramionCore/water/Water.h"

#include <Jolt/Jolt.h>

#if defined(_WIN32)
#include <windows.h>
#endif

#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Geometry/AABox.h>
#include <Jolt/Geometry/Plane.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseQuery.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <Jolt/Physics/Collision/NarrowPhaseQuery.h>
#include <Jolt/Physics/Collision/PhysicsMaterial.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/HeightFieldShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/OffsetCenterOfMassShape.h>
#include <Jolt/Physics/Collision/Shape/PlaneShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <Jolt/Physics/Collision/ShapeCast.h>
#include <Jolt/Physics/Collision/TransformedShape.h>
#include <Jolt/Physics/Collision/GroupFilter.h>
#include <Jolt/Physics/Constraints/SwingTwistConstraint.h>
#include <Jolt/Physics/SoftBody/SoftBodyCreationSettings.h>
#include <Jolt/Physics/SoftBody/SoftBodyMotionProperties.h>
#include <Jolt/Physics/SoftBody/SoftBodySharedSettings.h>
#include <Jolt/Physics/PhysicsSettings.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/RegisterTypes.h>
#include <Jolt/Physics/Vehicle/VehicleCollisionTester.h>
#include <Jolt/Physics/Vehicle/VehicleConstraint.h>
#include <Jolt/Physics/Vehicle/WheeledVehicleController.h>

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace cramion::physics {

using core::Quat;
using core::Vec3;

// -----------------------------------------------------------------------------
// Eventos
// -----------------------------------------------------------------------------

const char* eventTypeName(PhysicsEventType type) {
    switch (type) {
        case PhysicsEventType::CollisionEnter: return "CollisionEnter";
        case PhysicsEventType::CollisionStay: return "CollisionStay";
        case PhysicsEventType::CollisionExit: return "CollisionExit";
        case PhysicsEventType::TriggerEnter: return "TriggerEnter";
        case PhysicsEventType::TriggerStay: return "TriggerStay";
        case PhysicsEventType::TriggerExit: return "TriggerExit";
        case PhysicsEventType::ParticleCollision: return "ParticleCollision";
    }
    return "?";
}

bool isTriggerEvent(PhysicsEventType type) {
    return type == PhysicsEventType::TriggerEnter || type == PhysicsEventType::TriggerStay ||
           type == PhysicsEventType::TriggerExit;
}

PhysicsEvent PhysicsEvent::flipped() const {
    PhysicsEvent e = *this;
    std::swap(e.a, e.b);
    e.normal = -normal;
    e.relative_velocity = -relative_velocity;
    return e;
}

namespace {

// -----------------------------------------------------------------------------
// Jolt: arranque global, conversiones, capas y materiales
// -----------------------------------------------------------------------------

void joltTrace(const char* format, ...) {
    char buffer[1024];
    va_list args;
    va_start(args, format);
    std::vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    std::cerr << "[Jolt] " << buffer << "\n";
}

#ifdef JPH_ENABLE_ASSERTS
bool joltAssert(const char* expression, const char* message, const char* file, JPH::uint line) {
    std::cerr << "[Jolt] Asercion: " << expression << " " << (message != nullptr ? message : "") << " ("
              << file << ":" << line << ")\n";
    return false;  // no parar en el depurador
}
#endif

#if defined(_DEBUG) && defined(_WIN32)
// En Debug el malloc del CRT (msvcrtd) comprueba el heap en cada llamada:
// con Jolt eso multiplicaba por mas de 10 el coste de cada paso. Jolt pide
// memoria directamente al heap de Windows (el mismo que usa Release).
void* joltAllocate(size_t size) {
    return HeapAlloc(GetProcessHeap(), 0, size);
}
void* joltReallocate(void* block, size_t /*old_size*/, size_t new_size) {
    return block == nullptr ? HeapAlloc(GetProcessHeap(), 0, new_size)
                            : HeapReAlloc(GetProcessHeap(), 0, block, new_size);
}
void joltFree(void* block) {
    if (block != nullptr) HeapFree(GetProcessHeap(), 0, block);
}
// Alineado: se reserva de mas y se guarda el puntero original justo antes.
void* joltAlignedAllocate(size_t size, size_t alignment) {
    void* raw = HeapAlloc(GetProcessHeap(), 0, size + alignment + sizeof(void*));
    if (raw == nullptr) return nullptr;
    const std::uintptr_t start = reinterpret_cast<std::uintptr_t>(raw) + sizeof(void*);
    const std::uintptr_t aligned = (start + alignment - 1) & ~(static_cast<std::uintptr_t>(alignment) - 1);
    reinterpret_cast<void**>(aligned)[-1] = raw;
    return reinterpret_cast<void*>(aligned);
}
void joltAlignedFree(void* block) {
    if (block != nullptr) HeapFree(GetProcessHeap(), 0, reinterpret_cast<void**>(block)[-1]);
}
#endif

void ensureJolt() {
    static std::once_flag once;
    std::call_once(once, [] {
        JPH::RegisterDefaultAllocator();
#if defined(_DEBUG) && defined(_WIN32)
        JPH::Allocate = joltAllocate;
        JPH::Reallocate = joltReallocate;
        JPH::Free = joltFree;
        JPH::AlignedAllocate = joltAlignedAllocate;
        JPH::AlignedFree = joltAlignedFree;
#endif
        JPH::Trace = joltTrace;
        JPH_IF_ENABLE_ASSERTS(JPH::AssertFailed = joltAssert;)
        JPH::Factory::sInstance = new JPH::Factory();
        JPH::RegisterTypes();
    });
}

JPH::Vec3 toJolt(const Vec3& v) {
    return JPH::Vec3(v.x, v.y, v.z);
}
JPH::Quat toJolt(const Quat& q) {
    return JPH::Quat(q.x, q.y, q.z, q.w).Normalized();
}
Vec3 fromJolt(JPH::Vec3Arg v) {
    return Vec3{v.GetX(), v.GetY(), v.GetZ()};
}
Quat fromJolt(JPH::QuatArg q) {
    return Quat{q.GetX(), q.GetY(), q.GetZ(), q.GetW()};
}

std::uint64_t entityToUserData(entt::entity entity) {
    return static_cast<std::uint64_t>(entt::to_integral(entity));
}
}  // namespace

bool isFootGround(const ecs::Entity& hit, const ecs::Entity& self) {
    if (!hit.valid()) return true;  // terreno u otra cosa sin entidad
    if (hit == self || self.isAncestorOf(hit) || hit.isAncestorOf(self)) return false;
    // Lo que cuelga del mismo personaje en otra rama (el modelo en un hijo y
    // la capsula o un collider de los pies en otro): el antepasado que lo
    // mueve (Character Controller o Rigidbody que no es estatico) y todo lo suyo.
    for (ecs::Entity e = self.parent(); e.valid(); e = e.parent()) {
        const Rigidbody* rb = e.tryGet<Rigidbody>();
        if (e.has<CharacterController>() || (rb != nullptr && rb->type != BodyType::Static)) {
            if (e.isAncestorOf(hit)) return false;
            break;
        }
    }
    if (hit.has<ecs::Ragdoll>()) return false;
    if (const Rigidbody* rb = hit.tryGet<Rigidbody>(); rb != nullptr && rb->type == BodyType::Dynamic) return false;
    for (ecs::Entity e = hit; e.valid(); e = e.parent()) {
        if (e.has<CharacterController>()) return false;
    }
    return true;
}

bool footGroundRaycast(const PhysicsSystem& physics, const Vec3& origin, const Vec3& direction, float max_distance,
                       Vec3& point, Vec3& normal, const ecs::Entity& self) {
    const float length = core::length(direction);
    if (length < 1e-8f) return false;
    const Vec3 dir = direction * (1.0f / length);
    QueryFilter filter;
    filter.triggers = QueryTriggers::Ignore;
    filter.record = false;
    float best = max_distance + 1.0f;
    for (const RaycastHit& hit : physics.raycastAll(origin, dir, max_distance, filter)) {
        if (hit.trigger || hit.distance >= best) continue;
        // Empieza dentro de algo (distancia 0, normal inventada): no es suelo.
        if (hit.distance < 1e-3f) continue;
        // Pared o techo (o la cara de abajo de una malla): no es suelo.
        if (core::dot(hit.normal, dir) > -0.5f) continue;
        if (!isFootGround(hit.entity, self)) continue;
        best = hit.distance;
        point = hit.point;
        normal = hit.normal;
    }
    return best <= max_distance;
}

int characterSupport(const PhysicsSystem& physics, const ecs::Entity& self) {
    for (ecs::Entity e = self; e.valid(); e = e.parent()) {
        if (!e.has<CharacterController>()) continue;
        const PhysicsSystem::CharacterState state = physics.characterState(e);
        if (!state.valid) return -1;
        return state.grounded || state.ground_state == PhysicsSystem::CharacterGround::OnSteepGround ? 1 : 0;
    }
    return -1;
}

namespace {

entt::entity userDataToEntity(std::uint64_t data) {
    return static_cast<entt::entity>(static_cast<std::underlying_type_t<entt::entity>>(data));
}

constexpr JPH::ObjectLayer kStaticFlag = 32;

JPH::ObjectLayer objectLayer(int layer, bool moving) {
    const auto l = static_cast<JPH::ObjectLayer>(std::clamp(layer, 0, kLayerCount - 1));
    return moving ? l : static_cast<JPH::ObjectLayer>(l | kStaticFlag);
}

namespace broadphase {
constexpr JPH::BroadPhaseLayer kNonMoving(0);
constexpr JPH::BroadPhaseLayer kMoving(1);
constexpr JPH::uint kCount = 2;
}  // namespace broadphase

class BroadPhaseLayers final : public JPH::BroadPhaseLayerInterface {
public:
    JPH::uint GetNumBroadPhaseLayers() const override { return broadphase::kCount; }
    JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer layer) const override {
        return (layer & kStaticFlag) != 0 ? broadphase::kNonMoving : broadphase::kMoving;
    }
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
    const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer layer) const override {
        return layer == broadphase::kNonMoving ? "Quietos" : "Moviles";
    }
#endif
};

class ObjectVsBroadPhase final : public JPH::ObjectVsBroadPhaseLayerFilter {
public:
    bool ShouldCollide(JPH::ObjectLayer layer, JPH::BroadPhaseLayer bp) const override {
        // Lo quieto solo necesita mirar lo que se mueve.
        return (layer & kStaticFlag) == 0 || bp == broadphase::kMoving;
    }
};

class LayerPairFilter final : public JPH::ObjectLayerPairFilter {
public:
    LayerPairFilter(const PhysicsSettings& settings, const std::array<std::uint32_t, kLayerCount>& includes)
        : settings_(settings), includes_(includes) {}
    bool ShouldCollide(JPH::ObjectLayer a, JPH::ObjectLayer b) const override {
        if ((a & kStaticFlag) != 0 && (b & kStaticFlag) != 0) {
            return false;
        }
        // La matriz, o alguna capa anulada (Incluir) de algun cuerpo de esas
        // capas: la decision exacta, por cuerpo, en OnContactValidate.
        const int la = a & 31;
        const int lb = b & 31;
        return settings_.layersCollide(la, lb) || (includes_[static_cast<std::size_t>(la)] & layerBit(lb)) != 0;
    }

private:
    const PhysicsSettings& settings_;
    const std::array<std::uint32_t, kLayerCount>& includes_;
};

// Material de un collider (friccion y rebote por forma, no por cuerpo).
class ColliderPhysicsMaterial final : public JPH::PhysicsMaterial {
public:
    ColliderPhysicsMaterial(float friction, float restitution)
        : friction(friction), restitution(restitution) {}
    float friction;
    float restitution;
};

// Filtros de las consultas.
class MaskLayerFilter final : public JPH::ObjectLayerFilter {
public:
    explicit MaskLayerFilter(std::uint32_t mask) : mask_(mask) {}
    bool ShouldCollide(JPH::ObjectLayer layer) const override {
        return (mask_ & (1u << (layer & 31))) != 0;
    }

private:
    std::uint32_t mask_;
};

class QueryBodyFilter final : public JPH::BodyFilter {
public:
    QueryBodyFilter(bool hit_triggers, JPH::BodyID ignore_a, JPH::BodyID ignore_b)
        : hit_triggers_(hit_triggers), ignore_a_(ignore_a), ignore_b_(ignore_b) {}
    bool ShouldCollide(const JPH::BodyID& id) const override {
        return id != ignore_a_ && id != ignore_b_;
    }
    bool ShouldCollideLocked(const JPH::Body& body) const override {
        return hit_triggers_ || !body.IsSensor();
    }

private:
    bool hit_triggers_;
    JPH::BodyID ignore_a_;
    JPH::BodyID ignore_b_;
};

std::uint64_t pairKey(std::uint32_t a, std::uint32_t b) {
    if (a > b) std::swap(a, b);
    return (static_cast<std::uint64_t>(a) << 32) | b;
}

bool nearlyEqual(const Vec3& a, const Vec3& b, float epsilon) {
    return std::abs(a.x - b.x) <= epsilon && std::abs(a.y - b.y) <= epsilon && std::abs(a.z - b.z) <= epsilon;
}

bool sameRotation(const Quat& a, const Quat& b) {
    const float d = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    return std::abs(d) > 1.0f - 1e-6f;
}

bool sameScale(const Vec3& a, const Vec3& b) {
    const auto close = [](float x, float y) {
        return std::abs(x - y) <= 1e-4f * std::max(1.0f, std::max(std::abs(x), std::abs(y)));
    };
    return close(a.x, b.x) && close(a.y, b.y) && close(a.z, b.z);
}

// --- Colliders de terreno en segundo plano ---

cvar::CVar<bool> g_async_mesh("physics.AsyncMesh", true,
                              "Construir en un hilo de fondo las Mesh Collider grandes (su arbol de busqueda): el "
                              "cuerpo se crea sin ella y se rehace al llegar, unos frames despues",
                              cvar::Saved);
cvar::CVar<int> g_async_mesh_min("physics.AsyncMeshMinTriangles", 2000,
                                 "Triangulos a partir de los cuales una Mesh Collider se construye en segundo plano",
                                 cvar::Saved, 0, 100000000);
cvar::CVar<int> g_async_mesh_wait_frames("physics.AsyncMeshMaxWaitFrames", 60,
                                         "Frames que se espera a una Mesh Collider del hilo de fondo antes de "
                                         "terminarla en el hilo principal (con algo movil encima, al momento)",
                                         cvar::Saved, 0, 100000);
cvar::CVar<bool> g_async_terrain("physics.AsyncTerrain", true,
                                 "Rehacer el collider de los terrenos (campo de alturas) en un hilo de fondo: el "
                                 "cuerpo viejo se queda hasta que llega el nuevo",
                                 cvar::Saved);
cvar::CVar<float> g_async_terrain_budget_ms("physics.AsyncTerrainBudgetMs", 1.0f,
                                            "Tiempo del hilo principal por frame para meter colliders de terreno "
                                            "terminados (siempre entra al menos uno)",
                                            cvar::Saved, 0.0f, 50.0f);
cvar::CVar<int> g_async_terrain_wait_frames("physics.AsyncTerrainMaxWaitFrames", 3,
                                            "Frames que se espera al collider de una tesela sin suelo con algo "
                                            "movil encima antes de hacerlo en el hilo principal",
                                            cvar::Saved, 0, 600);
cvar::CVar<bool> g_defer_mesh_load("physics.DeferMeshLoad", true,
                                   "Los MeshCollider de modelos sin cargar piden el modelo en segundo plano (el "
                                   "cuerpo llega unos frames despues) en vez de leerlo del disco en el frame",
                                   cvar::Saved);
cvar::CVar<bool> g_incremental_edit("physics.IncrementalEditSync", true,
                                    "En edicion, sincronizar solo los colliders que se movieron o se marcaron como "
                                    "cambiados (mas una tanda rotatoria por frame) en vez de todos en cada frame",
                                    cvar::Saved);
cvar::CVar<int> g_edit_checks_per_frame("physics.EditSyncChecksPerFrame", 256,
                                        "Colliders sin mover que la sincronizacion incremental de edicion revisa "
                                        "por frame (firma completa) para recoger cambios hechos sin aviso",
                                        cvar::Saved, 0, 1000000);
cvar::CVar<int> g_defer_mesh_frames("physics.DeferMeshMaxFrames", 120,
                                    "Frames que un MeshCollider espera a su modelo antes de leerlo del disco",
                                    cvar::Saved, 0, 100000);
cvar::CVar<bool> g_parallel_sync("physics.ParallelSync", true,
                                 "Simulando, comprobar en varios hilos que colliders cambiaron antes de "
                                 "sincronizarlos (el resultado es el mismo que en serie)",
                                 cvar::Saved);
// Por debajo de esto la comprobacion va en serie (repartirla cuesta mas).
constexpr std::size_t kParallelSyncMin = 512;

// Campo de alturas de Jolt de un terreno. Puro: solo lee el snapshot
// (inmutable), asi que vale en un hilo de fondo. Jolt quiere 2^n muestras: se
// remuestrea (res - 1) cubriendo todo el terreno.
// Con agujeros, la rejilla exacta de las alturas (res, Jolt la rellena hasta
// su bloque) y cNoCollisionValue en los vertices agujero: Jolt quita los
// triangulos que los tocan, los mismos que no dibuja terrain.frag.
JPH::RefConst<JPH::Shape> makeTerrainShape(const terrain::TerrainSnapshot& snapshot, float height, float size,
                                           const JPH::PhysicsMaterial* material, std::string& error) {
    if (snapshot.resolution < 3 || !snapshot.heights) {
        error = "sin alturas";
        return nullptr;
    }
    if (snapshot.hole_count > 0 && snapshot.holes) {
        const std::uint32_t res = snapshot.resolution;
        std::vector<float> heights;
        terrain::heightsForCollision(snapshot, height, JPH::HeightFieldShapeConstants::cNoCollisionValue, heights);
        if (heights.size() < static_cast<std::size_t>(res) * res) {
            error = "alturas incompletas";
            return nullptr;
        }
        const float cell = size / static_cast<float>(res - 1);
        JPH::HeightFieldShapeSettings settings(heights.data(), JPH::Vec3::sZero(), JPH::Vec3(cell, 1.0f, cell), res);
        settings.mMaterials.push_back(material);
        const JPH::ShapeSettings::ShapeResult result = settings.Create();
        if (result.HasError()) {
            error = result.GetError().c_str();
            return nullptr;
        }
        return result.Get();
    }
    const std::uint32_t samples = std::max<std::uint32_t>(snapshot.resolution - 1, 4);
    std::vector<float> heights;
    terrain::resampleForCollision(snapshot, height, samples, heights);
    if (heights.size() < static_cast<std::size_t>(samples) * samples) {
        error = "remuestreo incompleto";
        return nullptr;
    }
    const float cell = size / static_cast<float>(samples - 1);
    JPH::HeightFieldShapeSettings settings(heights.data(), JPH::Vec3::sZero(), JPH::Vec3(cell, 1.0f, cell), samples);
    settings.mMaterials.push_back(material);
    const JPH::ShapeSettings::ShapeResult result = settings.Create();
    if (result.HasError()) {
        error = result.GetError().c_str();
        return nullptr;
    }
    return result.Get();
}

// Un collider de terreno que se esta haciendo. Lo comparten el job y el hilo
// principal (nunca `this`): si la fisica se destruye, el job termina solo.
// Lo calcula quien lo reclame primero (state 0 -> 1): el job o, como red de
// seguridad, el hilo principal.
struct TerrainBuild {
    std::atomic<int> state{0};  // 0 en cola, 1 calculandose, 2 terminado
    jobs::Cancel cancel = std::make_shared<jobs::CancelToken>();
    std::shared_ptr<const terrain::TerrainSnapshot> snapshot;
    float height = 0.0f;
    float size = 0.0f;
    JPH::RefConst<JPH::PhysicsMaterial> material;
    // Solo se leen con done() == true.
    JPH::RefConst<JPH::Shape> shape;
    std::string error;

    bool run() {
        int expected = 0;
        if (!state.compare_exchange_strong(expected, 1, std::memory_order_acq_rel)) return false;
        if (!cancel->cancelled.load(std::memory_order_acquire) && snapshot) {
            shape = makeTerrainShape(*snapshot, height, size, material.GetPtr(), error);
        }
        snapshot.reset();  // las alturas ya no hacen falta
        state.store(2, std::memory_order_release);
        return true;
    }
    bool done() const { return state.load(std::memory_order_acquire) == 2; }
    // Hilo principal: lo termina ya (lo calcula aqui o espera al hilo que lo
    // esta calculando, que ya va por la mitad).
    void finishNow() {
        if (run()) return;
        while (!done()) std::this_thread::yield();
    }
};

// Hay algun cuerpo movil (dinamico, cinematico o la capsula de un personaje)?
class AnyBodyCollector final : public JPH::CollideShapeBodyCollector {
public:
    void AddHit(const JPH::BodyID&) override {
        found = true;
        ForceEarlyOut();
    }
    bool found = false;
};

}  // namespace

// -----------------------------------------------------------------------------
// Estado
// -----------------------------------------------------------------------------

struct PhysicsSystem::Impl {
    // Contacto apuntado desde los hilos de Jolt.
    struct RawContact {
        enum class Kind { Added, Persisted, Removed } kind = Kind::Added;
        std::uint32_t body1 = 0;
        std::uint32_t body2 = 0;
        std::uint64_t sub_key = 0;
        entt::entity entity1 = entt::null;
        entt::entity entity2 = entt::null;
        bool sensor1 = false;
        bool sensor2 = false;
        Vec3 point{};
        Vec3 normal{};  // de 1 a 2
        Vec3 relative_velocity{};
        float penetration = 0.0f;
        int count = 0;
    };

    // Pareja de cuerpos en contacto (por sus subformas).
    struct Pair {
        entt::entity a = entt::null;  // en triggers, el sensor
        entt::entity b = entt::null;
        std::uint32_t body_a = 0;
        std::uint32_t body_b = 0;
        bool trigger = false;
        bool swapped = false;  // a es el cuerpo 2 del contacto (normales invertidas)
        std::unordered_set<std::uint64_t> subs;
        bool touched = false;  // Added o Persisted en este paso
        bool entered = false;  // Enter en este paso
        RawContact last{};
    };

    struct BodyEntry {
        entt::entity entity = entt::null;
        JPH::BodyID solid{};
        JPH::BodyID sensor{};
        BodyType type = BodyType::Static;
        std::uint64_t signature = 0;
        std::uint64_t terrain_key = 0;
        const void* mesh = nullptr;
        // Pose que tiene la entidad (la ultima que se leyo o se escribio).
        Vec3 position{};
        Quat rotation{};
        Vec3 scale{1.0f, 1.0f, 1.0f};
        core::Mat4 matrix{};  // su matriz de mundo entonces (para saltarla si no cambia)
        // Dinamicos: pose fisica antes y despues del ultimo paso (interpolacion).
        Vec3 previous_position{};
        Quat previous_rotation{};
        Vec3 current_position{};
        Quat current_rotation{};
        bool interpolate = true;
        int layer = 0;
        std::uint64_t seen = 0;  // ultima sincronizacion en que existia (las demas se borran)
        // Sincronizacion incremental en edicion: Transform::version con que
        // se miro y si hay que mirarlo siempre (terreno, malla sin cargar o
        // generada por codigo).
        std::uint64_t transform_version = ~0ull;
        bool edit_watch = true;
    };

    struct MeshKey {
        const void* data = nullptr;
        bool convex = false;
        const JPH::PhysicsMaterial* material = nullptr;
        bool operator<(const MeshKey& o) const {
            return std::tie(data, convex, material) < std::tie(o.data, o.convex, o.material);
        }
    };

    class Listener final : public JPH::ContactListener {
    public:
        explicit Listener(Impl& impl) : impl_(impl) {}

        JPH::ValidateResult OnContactValidate(const JPH::Body& body1, const JPH::Body& body2, JPH::RVec3Arg,
                                              const JPH::CollideShapeResult&) override {
            // El solido y el sensor de la misma entidad no se detectan.
            if (body1.GetUserData() == body2.GetUserData()) {
                return JPH::ValidateResult::RejectAllContactsForThisBodyPair;
            }
            // Parejas que no chocan (ignoreCollision), tambien con la capsula
            // de un personaje (su inner body lleva la entidad del personaje).
            if (impl_.pairIgnored(body1.GetUserData(), body2.GetUserData())) {
                return JPH::ValidateResult::RejectAllContactsForThisBodyPair;
            }
            // El ragdoll de un personaje no choca con su propia capsula (el
            // Character Controller esta en un antepasado del modelo).
            if (impl_.ragdollOf(body1.GetUserData(), body2.GetUserData()) ||
                impl_.ragdollOf(body2.GetUserData(), body1.GetUserData())) {
                return JPH::ValidateResult::RejectAllContactsForThisBodyPair;
            }
            // El inner body de un personaje: triggers y dinamicos (que no lo
            // atraviesen); con lo quieto ya choca el propio personaje.
            if (!body1.IsSensor() && !body2.IsSensor()) {
                const bool inner1 = impl_.isInnerBody(body1.GetID());
                const bool inner2 = impl_.isInnerBody(body2.GetID());
                if ((inner1 && !body2.IsDynamic()) || (inner2 && !body1.IsDynamic())) {
                    return JPH::ValidateResult::RejectAllContactsForThisBodyPair;
                }
            }
            return impl_.allowedByOverrides(body1, body2) ? JPH::ValidateResult::AcceptAllContactsForThisBodyPair
                                                          : JPH::ValidateResult::RejectAllContactsForThisBodyPair;
        }
        void OnContactAdded(const JPH::Body& body1, const JPH::Body& body2, const JPH::ContactManifold& manifold,
                            JPH::ContactSettings& settings) override {
            record(RawContact::Kind::Added, body1, body2, manifold, settings);
        }
        void OnContactPersisted(const JPH::Body& body1, const JPH::Body& body2,
                                const JPH::ContactManifold& manifold, JPH::ContactSettings& settings) override {
            record(RawContact::Kind::Persisted, body1, body2, manifold, settings);
        }
        void OnContactRemoved(const JPH::SubShapeIDPair& pair) override {
            RawContact c;
            c.kind = RawContact::Kind::Removed;
            c.body1 = pair.GetBody1ID().GetIndexAndSequenceNumber();
            c.body2 = pair.GetBody2ID().GetIndexAndSequenceNumber();
            c.sub_key = subKey(c.body1, c.body2, pair.GetSubShapeID1().GetValue(), pair.GetSubShapeID2().GetValue());
            std::lock_guard lock(impl_.contacts_mutex);
            impl_.raw_contacts.push_back(c);
        }

    private:
        static std::uint64_t subKey(std::uint32_t body1, std::uint32_t body2, std::uint32_t sub1, std::uint32_t sub2) {
            if (body1 > body2) std::swap(sub1, sub2);
            return (static_cast<std::uint64_t>(sub1) << 32) | sub2;
        }

        static void material(const JPH::Body& body, const JPH::SubShapeID& id, float& friction, float& restitution) {
            const JPH::PhysicsMaterial* m = body.GetShape()->GetMaterial(id);
            if (const auto* collider = dynamic_cast<const ColliderPhysicsMaterial*>(m)) {
                friction = collider->friction;
                restitution = collider->restitution;
            } else {
                friction = body.GetFriction();
                restitution = body.GetRestitution();
            }
        }

        void record(RawContact::Kind kind, const JPH::Body& body1, const JPH::Body& body2,
                    const JPH::ContactManifold& manifold, JPH::ContactSettings& settings) {
            // Material por collider: friccion media (como Unity) y el rebote
            // mayor.
            float f1 = 0.0f, r1 = 0.0f, f2 = 0.0f, r2 = 0.0f;
            material(body1, manifold.mSubShapeID1, f1, r1);
            material(body2, manifold.mSubShapeID2, f2, r2);
            settings.mCombinedFriction = 0.5f * (f1 + f2);
            settings.mCombinedRestitution = std::max(r1, r2);
            // Personaje contra algo solido: sus eventos salen de sus propios contactos.
            if (!body1.IsSensor() && !body2.IsSensor() &&
                (impl_.isInnerBody(body1.GetID()) || impl_.isInnerBody(body2.GetID()))) {
                return;
            }

            RawContact c;
            c.kind = kind;
            c.body1 = body1.GetID().GetIndexAndSequenceNumber();
            c.body2 = body2.GetID().GetIndexAndSequenceNumber();
            c.sub_key = subKey(c.body1, c.body2, manifold.mSubShapeID1.GetValue(), manifold.mSubShapeID2.GetValue());
            c.entity1 = userDataToEntity(body1.GetUserData());
            c.entity2 = userDataToEntity(body2.GetUserData());
            c.sensor1 = body1.IsSensor();
            c.sensor2 = body2.IsSensor();
            const JPH::uint points = manifold.mRelativeContactPointsOn1.size();
            JPH::RVec3 sum = JPH::RVec3::sZero();
            for (JPH::uint i = 0; i < points; ++i) {
                sum += 0.5f * (manifold.GetWorldSpaceContactPointOn1(i) + manifold.GetWorldSpaceContactPointOn2(i));
            }
            const JPH::RVec3 point = points > 0 ? sum / static_cast<float>(points) : manifold.mBaseOffset;
            c.point = fromJolt(JPH::Vec3(point));
            c.normal = fromJolt(manifold.mWorldSpaceNormal);
            c.relative_velocity = fromJolt(body2.GetPointVelocity(point) - body1.GetPointVelocity(point));
            c.penetration = manifold.mPenetrationDepth;
            c.count = static_cast<int>(points);
            std::lock_guard lock(impl_.contacts_mutex);
            impl_.raw_contacts.push_back(c);
        }

        Impl& impl_;
    };

    Impl() : layer_filter(settings, layer_includes), listener(*this) {}

    // Capas anuladas por cuerpo (solo los que tienen alguna). Se leen desde
    // los hilos de Jolt durante Update: solo se cambian en sync (fuera).
    struct LayerOverride {
        std::uint32_t include = 0;
        std::uint32_t exclude = 0;
    };
    std::unordered_map<std::uint32_t, LayerOverride> layer_overrides;
    std::array<std::uint32_t, kLayerCount> layer_includes{};  // union de Incluir por capa (simetrica)
    bool overrides_dirty = false;

    bool allowedByOverrides(const JPH::Body& body1, const JPH::Body& body2) const {
        if (layer_overrides.empty()) return true;  // ya lo decidio la matriz
        const int la = body1.GetObjectLayer() & 31;
        const int lb = body2.GetObjectLayer() & 31;
        const auto o1 = layer_overrides.find(body1.GetID().GetIndexAndSequenceNumber());
        const auto o2 = layer_overrides.find(body2.GetID().GetIndexAndSequenceNumber());
        const LayerOverride a = o1 != layer_overrides.end() ? o1->second : LayerOverride{};
        const LayerOverride b = o2 != layer_overrides.end() ? o2->second : LayerOverride{};
        if ((a.exclude & layerBit(lb)) != 0 || (b.exclude & layerBit(la)) != 0) return false;
        if ((a.include & layerBit(lb)) != 0 || (b.include & layerBit(la)) != 0) return true;
        return settings.layersCollide(la, lb);
    }

    void rebuildLayerIncludes() {
        layer_includes.fill(0);
        for (const auto& [body, o] : layer_overrides) {
            if (o.include == 0) continue;
            const auto it = body_entities.find(body);
            if (it == body_entities.end()) continue;
            const auto entry = entries.find(it->second);
            if (entry == entries.end()) continue;
            const int layer = entry->second.layer;
            layer_includes[static_cast<std::size_t>(layer)] |= o.include;
            for (int j = 0; j < kLayerCount; ++j) {
                if ((o.include & layerBit(j)) != 0) layer_includes[static_cast<std::size_t>(j)] |= layerBit(layer);
            }
        }
        overrides_dirty = false;
    }

    // Ragdoll -> personaje que lo lleva (se lee desde los hilos de Jolt; solo
    // cambia fuera del paso de la fisica).
    std::unordered_map<std::uint64_t, std::uint64_t> ragdoll_owner;
    // Cuerpos de ragdolls: los personajes no se suben encima (pasan por encima
    // de un cuerpo caido empujandolo, como en GTA, en vez de quedarse de pie en el).
    std::unordered_set<std::uint32_t> ragdoll_bodies;
    bool ragdollOf(std::uint64_t body, std::uint64_t owner) const {
        if (ragdoll_owner.empty()) return false;
        const auto it = ragdoll_owner.find(body);
        return it != ragdoll_owner.end() && it->second == owner;
    }

    bool isInnerBody(const JPH::BodyID& id) const {
        return !inner_bodies.empty() && inner_bodies.contains(id.GetIndexAndSequenceNumber());
    }

    // Parejas que no chocan (ignoreCollision): las dos entidades (datos de
    // usuario de 32 bits) en una clave, la menor abajo. Se leen desde los
    // hilos de Jolt; solo cambian fuera del paso de la fisica.
    std::unordered_set<std::uint64_t> ignored_pairs;
    static std::uint64_t pairKey(std::uint64_t a, std::uint64_t b) {
        const std::uint64_t low = std::min(a, b) & 0xFFFFFFFFull;
        const std::uint64_t high = std::max(a, b) & 0xFFFFFFFFull;
        return (high << 32) | low;
    }
    bool pairIgnored(std::uint64_t a, std::uint64_t b) const {
        return (!ignored_pairs.empty() && ignored_pairs.contains(pairKey(a, b))) || joints.collisionDisabled(a, b);
    }

    // --- Juntas (Joints.h): constraints de Jolt, roturas y sus oyentes ---
    JointSet joints;
    std::vector<std::pair<int, std::function<void(const JointBreakEvent&)>>> joint_break_listeners;
    int next_joint_listener = 1;
    void syncJoints(ecs::World& w) {
        if (!system) return;
        joints.sync(w, *system, [this](entt::entity h) {
            const auto it = entries.find(h);
            return it != entries.end() ? it->second.solid : JPH::BodyID();
        });
    }
    void afterStepJoints(float dt) {
        joints.afterStep(world, *system, dt);
        for (const JointBreakEvent& event : joints.takeBreaks()) dispatchJointBreak(event);
    }
    void dispatchJointBreak(const JointBreakEvent& event) {
        const auto listeners = joint_break_listeners;  // un oyente puede quitarse dentro
        for (const auto& [id, fn] : listeners) {
            if (fn) fn(event);
        }
    }

    PhysicsSettings settings;
    BroadPhaseLayers broadphase_layers;
    ObjectVsBroadPhase object_vs_broadphase;
    LayerPairFilter layer_filter;
    Listener listener;

    // Bloque fijo y, si una escena enorme no cabe, memoria del heap.
    std::unique_ptr<JPH::TempAllocatorImplWithMallocFallback> temp_allocator;
    std::unique_ptr<JPH::JobSystemThreadPool> job_system;
    std::unique_ptr<JPH::PhysicsSystem> system;

    MeshProvider mesh_provider;
    MeshProvider mesh_peek;
    TerrainProvider terrain_provider;
    // Geometria estatica sin entidad (setStaticMesh): los datos se quedan
    // entre mundos fisicos; el cuerpo solo existe con el mundo creado.
    struct StaticMesh {
        Vec3 origin{};
        std::vector<Vec3> triangles;
        int layer = 0;
        JPH::BodyID body;
    };
    std::unordered_map<std::uint64_t, StaticMesh> static_meshes;
    assets::AssetManager* asset_manager = nullptr;
    // Objetos que se rompen (Destructible): trozos, impactos y escombros.
    std::unique_ptr<DestructionSystem> destruction = std::make_unique<DestructionSystem>();

    std::unordered_map<entt::entity, BodyEntry> entries;
    std::unordered_map<std::uint32_t, entt::entity> body_entities;
    // Lo que se mueve en los pasos (dinamicos y cinematicos), en el orden de
    // `entries`: moveKinematics, capturePoses, writeBack y la flotacion
    // recorrian el mapa entero (miles de estaticos en una ciudad) en cada
    // paso, y a pocos FPS son varios pasos por frame. Se rehace cuando
    // `entries` gana o pierde algo o un cuerpo cambia de tipo (buildEntry).
    std::vector<std::pair<entt::entity, BodyEntry*>> moving_entries;
    bool moving_dirty = true;
    const std::vector<std::pair<entt::entity, BodyEntry*>>& movingEntries() {
        if (moving_dirty) {
            moving_entries.clear();
            for (auto& [handle, entry] : entries) {
                if (entry.type != BodyType::Static) moving_entries.emplace_back(handle, &entry);
            }
            moving_dirty = false;
        }
        return moving_entries;
    }

    // --- Ragdolls (ecs::Ragdoll): una capsula por hueso y sus articulaciones ---
    struct RagdollEntry {
        std::shared_ptr<ecs::RagdollRuntime> runtime;
        std::vector<JPH::BodyID> bodies;
        std::vector<JPH::Ref<JPH::Constraint>> constraints;
        std::vector<Quat> offset;       // giro del cuerpo = giro del hueso * offset
        std::vector<float> half;        // del hueso al centro, por el eje Y del cuerpo
        std::vector<float> cylinder;    // medio cilindro de la capsula
        std::vector<float> radius;
        std::vector<Vec3> previous_position, current_position;
        std::vector<Quat> previous_rotation, current_rotation;
        bool follow = true;
        Vec3 root_offset{};             // de la entidad a la raiz (horizontal)
        float ground_gap = 0.0f;        // del punto mas bajo del cuerpo a la entidad
    };
    std::unordered_map<entt::entity, RagdollEntry> ragdolls;

    void destroyRagdoll(RagdollEntry& r, float blend_out) {
        for (JPH::Ref<JPH::Constraint>& c : r.constraints) {
            if (system && c) system->RemoveConstraint(c);
        }
        r.constraints.clear();
        for (const JPH::BodyID& id : r.bodies) {
            if (id.IsInvalid() || !system) continue;
            body_entities.erase(id.GetIndexAndSequenceNumber());
            ragdoll_bodies.erase(id.GetIndexAndSequenceNumber());
            bodies().RemoveBody(id);
            bodies().DestroyBody(id);
        }
        r.bodies.clear();
        if (r.runtime) {
            r.runtime->simulating = false;
            r.runtime->blend_out = r.runtime->blend_out_total = std::max(blend_out, 0.0f);
            r.runtime->pushes.clear();
        }
    }

    static Quat axisRotation(const Vec3& from, const Vec3& to) {
        const float d = core::dot(from, to);
        if (d < -0.9999f) return Quat{1.0f, 0.0f, 0.0f, 0.0f};
        const Vec3 c = core::cross(from, to);
        return core::normalize(Quat{c.x, c.y, c.z, 1.0f + d});
    }

    void createRagdoll(ecs::World& w, entt::entity handle, const ecs::Ragdoll& rag,
                       const std::shared_ptr<ecs::RagdollRuntime>& runtime) {
        ecs::RagdollRuntime& rt = *runtime;
        RagdollEntry r;
        r.runtime = runtime;
        r.follow = rag.follow_entity;
        const ecs::Entity entity = w.wrap(handle);
        const int layer = entity.tryGet<ecs::EntityInfo>() != nullptr ? entity.get<ecs::EntityInfo>().layer : 0;
        const Vec3 kY{0.0f, 1.0f, 0.0f};
        const float dt = std::max(rt.pose_dt, 1e-3f);
        std::vector<Vec3> dirs(rt.bones.size());
        float lowest = 1e30f;
        for (std::size_t k = 0; k < rt.bones.size(); ++k) {
            const ecs::RagdollRuntime::Bone& b = rt.bones[k];
            Vec3 origin{};
            Quat bone_rotation{};
            Vec3 scale{};
            ecs::decomposeMatrix(b.world, origin, bone_rotation, scale);
            bone_rotation = core::normalize(bone_rotation);
            Vec3 axis = b.tip - origin;
            const float length = std::max(core::length(axis), 0.02f);
            const Vec3 dir = core::length(axis) > 1e-5f ? axis * (1.0f / core::length(axis)) : ecs::quatRotate(bone_rotation, kY);
            dirs[k] = dir;
            const float radius = std::clamp(b.radius, 0.01f, std::max(length * 0.5f, 0.01f));
            const float half_cylinder = std::max(length * 0.5f - radius, 0.005f);
            const Quat body_rotation = axisRotation(kY, dir);
            const Vec3 center = origin + dir * (length * 0.5f);
            JPH::RefConst<JPH::Shape> shape = new JPH::CapsuleShape(half_cylinder, radius);

            Vec3 linear{};
            Vec3 angular{};
            if (rag.inherit_velocity && rt.has_previous) {
                Vec3 origin_p{};
                Quat rotation_p{};
                Vec3 scale_p{};
                ecs::decomposeMatrix(b.previous, origin_p, rotation_p, scale_p);
                rotation_p = core::normalize(rotation_p);
                const Vec3 dir_local = ecs::quatRotate(ecs::quatConjugate(bone_rotation), dir);
                const Vec3 center_p = origin_p + ecs::quatRotate(rotation_p, dir_local) * (length * 0.5f);
                linear = (center - center_p) * (1.0f / dt);
                Quat dq = ecs::quatMultiply(bone_rotation, ecs::quatConjugate(rotation_p));
                if (dq.w < 0.0f) dq = Quat{-dq.x, -dq.y, -dq.z, -dq.w};
                const float angle = 2.0f * std::acos(std::clamp(dq.w, -1.0f, 1.0f));
                const float s = std::sqrt(std::max(1.0f - dq.w * dq.w, 0.0f));
                if (s > 1e-5f) angular = Vec3{dq.x / s, dq.y / s, dq.z / s} * (angle / dt);
                // Un teletransporte no es velocidad.
                if (core::length(linear) > 40.0f) linear = linear * (40.0f / core::length(linear));
                if (core::length(angular) > 40.0f) angular = angular * (40.0f / core::length(angular));
            }
            const JPH::BodyID id = createBody(shape, center, body_rotation, JPH::EMotionType::Dynamic, objectLayer(layer, true),
                                              handle, false, [&](JPH::BodyCreationSettings& s) {
                s.mFriction = rag.friction;
                s.mRestitution = 0.0f;
                s.mLinearDamping = std::max(rag.damping, 0.0f);
                s.mAngularDamping = std::max(rag.damping, 0.0f) + 0.05f;
                s.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
                s.mMassPropertiesOverride.mMass = std::max(b.mass, 0.05f);
                s.mMotionQuality = JPH::EMotionQuality::LinearCast;  // las capsulas finas no atraviesan el suelo
                s.mLinearVelocity = toJolt(linear);
                s.mAngularVelocity = toJolt(angular);
            });
            r.bodies.push_back(id);
            ragdoll_bodies.insert(id.GetIndexAndSequenceNumber());
            r.offset.push_back(ecs::quatMultiply(ecs::quatConjugate(bone_rotation), body_rotation));
            r.half.push_back(length * 0.5f);
            r.cylinder.push_back(half_cylinder);
            r.radius.push_back(radius);
            r.previous_position.push_back(center);
            r.current_position.push_back(center);
            r.previous_rotation.push_back(body_rotation);
            r.current_rotation.push_back(body_rotation);
            lowest = std::min(lowest, center.y - half_cylinder * std::abs(dir.y) - radius);
            rt.bones[k].sim_position = origin;
            rt.bones[k].sim_rotation = bone_rotation;
        }
        // Articulaciones: en el origen de cada hueso, con su padre.
        for (std::size_t k = 0; k < rt.bones.size(); ++k) {
            const int p = rt.bones[k].parent;
            if (p < 0 || r.bodies[k].IsInvalid() || r.bodies[static_cast<std::size_t>(p)].IsInvalid()) continue;
            const Vec3 anchor = rt.bones[k].sim_position;
            const Vec3 twist = dirs[k];
            const Vec3 pick = std::abs(twist.y) < 0.9f ? kY : Vec3{1.0f, 0.0f, 0.0f};
            const Vec3 plane = core::normalize(core::cross(twist, pick));
            JPH::SwingTwistConstraintSettings s;
            s.mSpace = JPH::EConstraintSpace::WorldSpace;
            s.mPosition1 = s.mPosition2 = JPH::RVec3(toJolt(anchor));
            s.mTwistAxis1 = s.mTwistAxis2 = toJolt(twist);
            s.mPlaneAxis1 = s.mPlaneAxis2 = toJolt(plane);
            const float swing = std::clamp(rt.bones[k].swing, 1.0f, 179.0f) * core::kPi / 180.0f;
            const float twist_angle = std::clamp(rt.bones[k].twist, 0.5f, 179.0f) * core::kPi / 180.0f;
            s.mNormalHalfConeAngle = swing;
            s.mPlaneHalfConeAngle = swing;
            s.mTwistMinAngle = -twist_angle;
            s.mTwistMaxAngle = twist_angle;
            s.mMaxFrictionTorque = std::max(rag.joint_friction, 0.0f) * rt.bones[k].mass;
            JPH::TwoBodyConstraint* c =
                bodies().CreateConstraint(&s, r.bodies[static_cast<std::size_t>(p)], r.bodies[k]);
            if (c == nullptr) continue;
            system->AddConstraint(c);
            r.constraints.emplace_back(c);
        }
        const Vec3 entity_position = entity.worldPosition();
        const Vec3 root = rt.bones.front().sim_position;
        r.root_offset = Vec3{root.x - entity_position.x, 0.0f, root.z - entity_position.z};
        r.ground_gap = lowest - entity_position.y;
        rt.simulating = true;
        rt.sim_ready = true;
        rt.blend_out = 0.0f;
        for (ecs::Entity a = entity.parent(); a.valid(); a = a.parent()) {
            if (a.has<CharacterController>()) {
                ragdoll_owner[entityToUserData(handle)] = entityToUserData(a.handle());
                break;
            }
        }
        std::cout << "[Fisica] Ragdoll de " << entity.name() << ": " << r.bodies.size() << " cuerpos, "
                  << r.constraints.size() << " articulaciones" << std::endl;
        ragdolls[handle] = std::move(r);
    }

    void syncRagdolls(ecs::World& w, bool simulate) {
        entt::registry& registry = w.registry();
        for (auto it = ragdolls.begin(); it != ragdolls.end();) {
            const entt::entity h = it->first;
            const ecs::Ragdoll* rag = registry.valid(h) ? registry.try_get<ecs::Ragdoll>(h) : nullptr;
            const bool keep = simulate && rag != nullptr && rag->active && w.wrap(h).activeInHierarchy() &&
                              rag->runtime.ptr == it->second.runtime;
            if (keep) {
                ++it;
                continue;
            }
            destroyRagdoll(it->second, rag != nullptr ? rag->blend_out : 0.0f);
            ragdoll_owner.erase(entityToUserData(h));
            it = ragdolls.erase(it);
        }
        if (!simulate) return;
        for (const entt::entity h : registry.view<ecs::Ragdoll>()) {
            ecs::Ragdoll& rag = registry.get<ecs::Ragdoll>(h);
            const std::shared_ptr<ecs::RagdollRuntime>& rt = rag.runtime.ptr;
            if (!rag.active) {
                if (rt) rt->pushes.clear();
                continue;
            }
            if (ragdolls.contains(h) || !w.wrap(h).activeInHierarchy()) continue;
            // La animacion todavia no dijo donde estan los huesos: el frame que viene.
            if (!rt || !rt->pose_ready || rt->bones.empty()) continue;
            createRagdoll(w, h, rag, rt);
        }
        // Empujones pedidos desde los scripts.
        for (auto& [h, r] : ragdolls) {
            if (!r.runtime) continue;
            for (const ecs::RagdollRuntime::Push& push : r.runtime->pushes) {
                std::size_t k = 0;
                if (push.bone >= 0 && static_cast<std::size_t>(push.bone) < r.bodies.size()) {
                    k = static_cast<std::size_t>(push.bone);
                } else if (push.at_point) {
                    float best = 1e30f;
                    for (std::size_t i = 0; i < r.current_position.size(); ++i) {
                        const float dd = core::length(r.current_position[i] - push.point);
                        if (dd < best) {
                            best = dd;
                            k = i;
                        }
                    }
                }
                if (k >= r.bodies.size() || r.bodies[k].IsInvalid()) continue;
                if (push.at_point) {
                    bodies().AddImpulse(r.bodies[k], toJolt(push.impulse), JPH::RVec3(toJolt(push.point)));
                } else {
                    bodies().AddImpulse(r.bodies[k], toJolt(push.impulse));
                }
            }
            r.runtime->pushes.clear();
        }
    }

    // --- Telas (physics::Cloth): un soft body de Jolt por entidad ---
    // Las particulas fijadas son vertices cinematicos (masa infinita) que se
    // llevan cada paso a su sitio en la entidad; el viento empuja segun la
    // normal de la tela (lo que le da de frente empuja mas).
    struct ClothEntry {
        JPH::BodyID body;
        std::shared_ptr<ClothRuntime> runtime;
        std::string layout;
        std::vector<Vec3> rest;              // en la entidad
        std::vector<std::uint32_t> pinned;
        std::vector<std::uint8_t> is_pinned;
        std::vector<Vec3> previous, current;  // en el mundo, por paso
        std::vector<Vec3> scratch, normals;
        core::Mat4 last_world{};
        float time = 0.0f;
        int layer = 0;
        bool collide = true;
    };
    std::unordered_map<entt::entity, ClothEntry> cloths;
    static int layerOf(const ecs::Entity& e) {
        const ecs::EntityInfo* info = e.tryGet<ecs::EntityInfo>();
        return info != nullptr ? info->layer : 0;
    }

    // Chocar = no: un filtro de grupo que no deja chocar con nada.
    class NoCollisionFilter final : public JPH::GroupFilter {
    public:
        bool CanCollide(const JPH::CollisionGroup&, const JPH::CollisionGroup&) const override { return false; }
    };
    JPH::Ref<JPH::GroupFilter> no_collision;  // se crea al usarlo (Jolt ya esta iniciado)

    void destroyCloth(ClothEntry& c) {
        if (!c.body.IsInvalid()) {
            body_entities.erase(c.body.GetIndexAndSequenceNumber());
            bodies().RemoveBody(c.body);
            bodies().DestroyBody(c.body);
        }
        c.body = JPH::BodyID();
        if (c.runtime) c.runtime->simulated = false;
    }

    void createCloth(ecs::World& w, entt::entity handle, Cloth& cloth) {
        const ecs::Entity e = w.wrap(handle);
        if (!cloth.runtime.ptr) cloth.runtime.ptr = std::make_shared<ClothRuntime>();
        ClothEntry c;
        c.runtime = cloth.runtime.ptr;
        c.layout = cloth.layoutKey();
        c.rest = clothRestPositions(cloth);
        c.layer = layerOf(e);
        c.collide = cloth.collide;
        const int nx = cloth.particlesX();
        const int ny = cloth.particlesY();
        const std::size_t count = c.rest.size();
        const core::Mat4 world = e.worldMatrix();
        c.last_world = world;
        c.current.resize(count);
        Vec3 center{};
        for (std::size_t i = 0; i < count; ++i) {
            c.current[i] = ecs::transformPoint(world, c.rest[i]);
            center = center + c.current[i];
        }
        center = center * (1.0f / static_cast<float>(count));
        c.previous = c.current;
        c.is_pinned.assign(count, 0);
        for (int y = 0; y < ny; ++y) {
            for (int x = 0; x < nx; ++x) {
                if (!clothPinned(cloth, x, y)) continue;
                const auto i = static_cast<std::uint32_t>(y * nx + x);
                c.pinned.push_back(i);
                c.is_pinned[i] = 1;
            }
        }

        JPH::Ref<JPH::SoftBodySharedSettings> shared = new JPH::SoftBodySharedSettings;
        const float inv_mass = static_cast<float>(count) / std::max(cloth.mass, 1e-3f);
        for (std::size_t i = 0; i < count; ++i) {
            const Vec3 local = c.current[i] - center;
            shared->mVertices.push_back(JPH::SoftBodySharedSettings::Vertex(JPH::Float3(local.x, local.y, local.z),
                                                                             JPH::Float3(0.0f, 0.0f, 0.0f),
                                                                             c.is_pinned[i] ? 0.0f : inv_mass));
        }
        const std::vector<std::uint32_t> triangles = clothTriangles(cloth);
        for (std::size_t t = 0; t + 2 < triangles.size(); t += 3) {
            shared->AddFace(JPH::SoftBodySharedSettings::Face(triangles[t], triangles[t + 1], triangles[t + 2]));
        }
        // Rigidez 0..1 -> compliance (inversa de la rigidez; 0 = rigida del todo).
        const float stretch = 1.0f - std::clamp(cloth.stiffness, 0.0f, 1.0f);
        const float edge = stretch * stretch * 1e-2f;
        const float bend_amount = std::clamp(cloth.bending, 0.0f, 1.0f);
        const float bend = bend_amount <= 1e-3f ? FLT_MAX : (1.0f - bend_amount) * (1.0f - bend_amount) * 2.0f + 1e-6f;
        // Con particulas fijas, un tope de distancia a ellas: no se estira de mas al colgar.
        const JPH::SoftBodySharedSettings::VertexAttributes attributes(
            edge, edge, bend,
            c.pinned.empty() ? JPH::SoftBodySharedSettings::ELRAType::None
                             : JPH::SoftBodySharedSettings::ELRAType::EuclideanDistance,
            1.0f + stretch * 0.15f);
        shared->CreateConstraints(&attributes, 1, JPH::SoftBodySharedSettings::EBendType::Distance);
        shared->mVertexRadius = std::max(cloth.thickness, 0.0f);
        shared->Optimize();

        JPH::SoftBodyCreationSettings settings_(shared, JPH::RVec3(toJolt(center)), JPH::Quat::sIdentity(),
                                                objectLayer(c.layer, true));
        settings_.mNumIterations = static_cast<JPH::uint32>(std::clamp(cloth.iterations, 1, 32));
        settings_.mLinearDamping = std::max(cloth.damping, 0.0f);
        settings_.mFriction = std::clamp(cloth.friction, 0.0f, 1.0f);
        settings_.mGravityFactor = cloth.gravity_scale;
        settings_.mUserData = entityToUserData(handle);
        if (!cloth.collide) {
            if (!no_collision) no_collision = new NoCollisionFilter;
            settings_.mCollisionGroup.SetGroupFilter(no_collision);
        }
        c.body = bodies().CreateAndAddSoftBody(settings_, JPH::EActivation::Activate);
        if (c.body.IsInvalid()) {
            std::cerr << "[Fisica] Tela de " << e.name() << ": no hay sitio para mas cuerpos (max_bodies)\n";
            return;
        }
        body_entities[c.body.GetIndexAndSequenceNumber()] = handle;
        c.runtime->positions = c.current;
        c.runtime->simulated = true;
        ++c.runtime->version;
        cloths[handle] = std::move(c);
    }

    void syncCloths(ecs::World& w, bool simulate) {
        auto& registry = w.registry();
        for (auto it = cloths.begin(); it != cloths.end();) {
            const entt::entity h = it->first;
            const Cloth* cloth = registry.valid(h) ? registry.try_get<Cloth>(h) : nullptr;
            const bool keep = cloth != nullptr && w.wrap(h).activeInHierarchy() && cloth->layoutKey() == it->second.layout &&
                              cloth->collide == it->second.collide && layerOf(w.wrap(h)) == it->second.layer &&
                              cloth->runtime.ptr == it->second.runtime;
            if (keep) {
                ++it;
                continue;
            }
            destroyCloth(it->second);
            it = cloths.erase(it);
        }
        if (!simulate) return;
        for (const entt::entity h : registry.view<Cloth>()) {
            if (cloths.contains(h) || !w.wrap(h).activeInHierarchy()) continue;
            createCloth(w, h, registry.get<Cloth>(h));
        }
    }

    // Antes de cada paso: fijadas a su sitio, viento, empujones y reinicios.
    void preStepCloths(ecs::World& w, float dt) {
        auto& registry = w.registry();
        for (auto& [h, c] : cloths) {
            if (c.body.IsInvalid() || !registry.valid(h)) continue;
            const Cloth* cloth = registry.try_get<Cloth>(h);
            if (cloth == nullptr) continue;
            const core::Mat4 world = w.wrap(h).worldMatrix();
            ClothRuntime& rt = *c.runtime;
            const bool reset = rt.reset_requested;
            const Vec3 push = rt.pending_velocity;
            rt.reset_requested = false;
            rt.pending_velocity = Vec3{};
            c.time += dt;
            // Viento con rachas: un poco de ruido en el tiempo y en el espacio.
            const float gust = 1.0f + cloth->turbulence * (0.6f * std::sin(c.time * 1.9f) + 0.4f * std::sin(c.time * 4.3f + 1.3f));
            const Vec3 wind = cloth->wind * std::max(gust, 0.0f);
            const bool windy = core::length(cloth->wind) > 1e-4f && cloth->air_drag > 0.0f;
            bool moved = reset || core::length(push) > 0.0f || windy;
            for (int k = 0; k < 16 && !moved; ++k) moved = world.m[k / 4][k % 4] != c.last_world.m[k / 4][k % 4];
            c.last_world = world;
            if (moved) bodies().ActivateBody(c.body);
            JPH::BodyLockWrite lock(system->GetBodyLockInterface(), c.body);
            if (!lock.Succeeded()) continue;
            JPH::Body& body = lock.GetBody();
            auto* motion = static_cast<JPH::SoftBodyMotionProperties*>(body.GetMotionProperties());
            motion->SetNumIterations(static_cast<JPH::uint32>(std::clamp(cloth->iterations, 1, 32)));
            motion->SetLinearDamping(std::max(cloth->damping, 0.0f));
            motion->SetGravityFactor(cloth->gravity_scale);
            body.SetFriction(std::clamp(cloth->friction, 0.0f, 1.0f));
            const JPH::RMat44 com = body.GetCenterOfMassTransform();
            const JPH::RMat44 to_body = com.InversedRotationTranslation();
            JPH::Array<JPH::SoftBodyVertex>& vertices = motion->GetVertices();
            if (vertices.size() != c.rest.size()) continue;
            if (windy) {
                c.scratch.resize(vertices.size());
                for (std::size_t i = 0; i < vertices.size(); ++i) {
                    c.scratch[i] = fromJolt(JPH::Vec3(com * vertices[i].mPosition));
                }
                clothNormals(*cloth, c.scratch, c.normals);
            }
            const float jiggle = cloth->turbulence * 0.35f;
            const int nx = cloth->particlesX();
            for (std::size_t i = 0; i < vertices.size(); ++i) {
                JPH::SoftBodyVertex& v = vertices[i];
                if (c.is_pinned[i] || reset) {
                    const JPH::Vec3 target = JPH::Vec3(to_body * JPH::RVec3(toJolt(ecs::transformPoint(world, c.rest[i]))));
                    if (reset) {
                        v.mPosition = target;
                        v.mVelocity = JPH::Vec3::sZero();
                    } else {
                        // Jolt integra la velocidad tambien de los cinematicos:
                        // con ella llegan justo al objetivo al final del paso.
                        v.mVelocity = (target - v.mPosition) / std::max(dt, 1e-4f);
                    }
                    if (c.is_pinned[i]) continue;
                }
                if (v.mInvMass <= 0.0f) continue;
                if (push.x != 0.0f || push.y != 0.0f || push.z != 0.0f) v.mVelocity += toJolt(push);
                if (windy) {
                    // Rachas locales: cada zona de la tela lleva un poco de retraso.
                    const float px = static_cast<float>(static_cast<int>(i) % nx);
                    const float local = 1.0f + jiggle * std::sin(c.time * 3.1f - px * 0.45f + static_cast<float>(i / nx) * 0.3f);
                    const Vec3 relative = wind * local - fromJolt(v.mVelocity);
                    const Vec3& n = c.normals[i];
                    const float pressure = core::dot(relative, n);
                    // Empuje por la cara que da al viento, y un poco de arrastre tangencial.
                    const Vec3 accel = n * (pressure * cloth->air_drag * 0.5f) + relative * (cloth->air_drag * 0.05f);
                    v.mVelocity += toJolt(accel * dt);
                }
            }
        }
    }

    // --- Cuerpos blandos (physics::SoftBody): malla cerrada con presion ---
    struct SoftEntry {
        JPH::BodyID body;
        std::shared_ptr<SoftBodyRuntime> runtime;
        std::string layout;
        std::vector<Vec3> rest;  // en la entidad
        std::vector<Vec3> previous, current;
        int layer = 0;
        bool collide = true;
    };
    std::unordered_map<entt::entity, SoftEntry> soft_bodies;

    void destroySoftBody(SoftEntry& s) {
        if (!s.body.IsInvalid()) {
            body_entities.erase(s.body.GetIndexAndSequenceNumber());
            bodies().RemoveBody(s.body);
            bodies().DestroyBody(s.body);
        }
        s.body = JPH::BodyID();
        if (s.runtime) s.runtime->simulated = false;
    }

    void createSoftBody(ecs::World& w, entt::entity handle, SoftBody& soft) {
        const ecs::Entity e = w.wrap(handle);
        if (!soft.runtime.ptr) soft.runtime.ptr = std::make_shared<SoftBodyRuntime>();
        SoftEntry s;
        s.runtime = soft.runtime.ptr;
        s.layout = soft.layoutKey();
        s.layer = layerOf(e);
        s.collide = soft.collide;
        const SoftBodyMesh mesh = softBodyMesh(soft);
        s.rest = mesh.particles;
        const core::Mat4 world = e.worldMatrix();
        const std::size_t count = s.rest.size();
        s.current.resize(count);
        Vec3 center{};
        for (std::size_t i = 0; i < count; ++i) {
            s.current[i] = ecs::transformPoint(world, s.rest[i]);
            center = center + s.current[i];
        }
        center = center * (1.0f / static_cast<float>(count));
        s.previous = s.current;
        // Volumen y area en reposo (para la presion).
        float volume = 0.0f, area = 0.0f;
        for (std::size_t t = 0; t + 2 < mesh.triangles.size(); t += 3) {
            const Vec3 a = s.current[mesh.triangles[t]] - center;
            const Vec3 b = s.current[mesh.triangles[t + 1]] - center;
            const Vec3 c = s.current[mesh.triangles[t + 2]] - center;
            volume += core::dot(a, core::cross(b, c)) / 6.0f;
            area += core::length(core::cross(b - a, c - a)) * 0.5f;
        }
        volume = std::max(std::abs(volume), 1e-6f);
        area = std::max(area, 1e-6f);

        JPH::Ref<JPH::SoftBodySharedSettings> shared = new JPH::SoftBodySharedSettings;
        const float inv_mass = static_cast<float>(count) / std::max(soft.mass, 1e-3f);
        for (std::size_t i = 0; i < count; ++i) {
            const Vec3 local = s.current[i] - center;
            shared->mVertices.push_back(JPH::SoftBodySharedSettings::Vertex(JPH::Float3(local.x, local.y, local.z),
                                                                             JPH::Float3(0.0f, 0.0f, 0.0f), inv_mass));
        }
        for (std::size_t t = 0; t + 2 < mesh.triangles.size(); t += 3) {
            shared->AddFace(JPH::SoftBodySharedSettings::Face(mesh.triangles[t], mesh.triangles[t + 1], mesh.triangles[t + 2]));
        }
        const float soft_amount = 1.0f - std::clamp(soft.stiffness, 0.0f, 1.0f);
        const float edge = soft_amount * soft_amount * 5e-3f + 1e-7f;
        const float bend = soft_amount * soft_amount * 0.5f + 1e-5f;  // guarda la forma (no se arruga como una tela)
        const JPH::SoftBodySharedSettings::VertexAttributes attributes(edge, edge, bend);
        shared->CreateConstraints(&attributes, 1, JPH::SoftBodySharedSettings::EBendType::Distance);
        shared->mVertexRadius = std::max(soft.thickness, 0.0f);
        shared->Optimize();

        JPH::SoftBodyCreationSettings settings_(shared, JPH::RVec3(toJolt(center)), JPH::Quat::sIdentity(),
                                                objectLayer(s.layer, true));
        settings_.mNumIterations = static_cast<JPH::uint32>(std::clamp(soft.iterations, 1, 32));
        settings_.mLinearDamping = std::max(soft.damping, 0.0f);
        settings_.mFriction = std::clamp(soft.friction, 0.0f, 1.0f);
        settings_.mRestitution = std::clamp(soft.restitution, 0.0f, 1.0f);
        settings_.mGravityFactor = soft.gravity_scale;
        // Presion (P = nRT / V): en reposo empuja hacia fuera `pressure` veces
        // lo que hace falta para aguantar su propio peso sobre su superficie.
        const float rest_pressure = std::max(soft.pressure, 0.0f) * std::max(soft.mass, 1e-3f) * 9.81f / area * 4.0f;
        settings_.mPressure = rest_pressure * volume;
        settings_.mUserData = entityToUserData(handle);
        if (!soft.collide) {
            if (!no_collision) no_collision = new NoCollisionFilter;
            settings_.mCollisionGroup.SetGroupFilter(no_collision);
        }
        s.body = bodies().CreateAndAddSoftBody(settings_, JPH::EActivation::Activate);
        if (s.body.IsInvalid()) {
            std::cerr << "[Fisica] Cuerpo blando de " << e.name() << ": no hay sitio para mas cuerpos (max_bodies)\n";
            return;
        }
        body_entities[s.body.GetIndexAndSequenceNumber()] = handle;
        s.runtime->positions = s.current;
        s.runtime->simulated = true;
        ++s.runtime->version;
        soft_bodies[handle] = std::move(s);
    }

    void syncSoftBodies(ecs::World& w, bool simulate) {
        auto& registry = w.registry();
        for (auto it = soft_bodies.begin(); it != soft_bodies.end();) {
            const entt::entity h = it->first;
            const SoftBody* soft = registry.valid(h) ? registry.try_get<SoftBody>(h) : nullptr;
            const bool keep = soft != nullptr && w.wrap(h).activeInHierarchy() && soft->layoutKey() == it->second.layout &&
                              soft->collide == it->second.collide && layerOf(w.wrap(h)) == it->second.layer &&
                              soft->runtime.ptr == it->second.runtime;
            if (keep) {
                ++it;
                continue;
            }
            destroySoftBody(it->second);
            it = soft_bodies.erase(it);
        }
        if (!simulate) return;
        for (const entt::entity h : registry.view<SoftBody>()) {
            if (soft_bodies.contains(h) || !w.wrap(h).activeInHierarchy()) continue;
            createSoftBody(w, h, registry.get<SoftBody>(h));
        }
    }

    void preStepSoftBodies(ecs::World& w) {
        auto& registry = w.registry();
        for (auto& [h, s] : soft_bodies) {
            if (s.body.IsInvalid() || !registry.valid(h)) continue;
            const SoftBody* soft = registry.try_get<SoftBody>(h);
            if (soft == nullptr) continue;
            SoftBodyRuntime& rt = *s.runtime;
            const bool reset = rt.reset_requested;
            const Vec3 push = rt.pending_velocity;
            rt.reset_requested = false;
            rt.pending_velocity = Vec3{};
            if (reset || core::length(push) > 0.0f) bodies().ActivateBody(s.body);
            const core::Mat4 world = w.wrap(h).worldMatrix();
            JPH::BodyLockWrite lock(system->GetBodyLockInterface(), s.body);
            if (!lock.Succeeded()) continue;
            JPH::Body& body = lock.GetBody();
            auto* motion = static_cast<JPH::SoftBodyMotionProperties*>(body.GetMotionProperties());
            motion->SetNumIterations(static_cast<JPH::uint32>(std::clamp(soft->iterations, 1, 32)));
            motion->SetLinearDamping(std::max(soft->damping, 0.0f));
            motion->SetGravityFactor(soft->gravity_scale);
            body.SetFriction(std::clamp(soft->friction, 0.0f, 1.0f));
            body.SetRestitution(std::clamp(soft->restitution, 0.0f, 1.0f));
            if (!reset && push.x == 0.0f && push.y == 0.0f && push.z == 0.0f) continue;
            const JPH::RMat44 to_body = body.GetCenterOfMassTransform().InversedRotationTranslation();
            JPH::Array<JPH::SoftBodyVertex>& vertices = motion->GetVertices();
            if (vertices.size() != s.rest.size()) continue;
            for (std::size_t i = 0; i < vertices.size(); ++i) {
                JPH::SoftBodyVertex& v = vertices[i];
                if (reset) {
                    v.mPosition = JPH::Vec3(to_body * JPH::RVec3(toJolt(ecs::transformPoint(world, s.rest[i]))));
                    v.mVelocity = JPH::Vec3::sZero();
                }
                v.mVelocity += toJolt(push);
            }
        }
    }

    void captureSoftBodies() {
        for (auto& [h, s] : soft_bodies) {
            if (s.body.IsInvalid()) continue;
            JPH::BodyLockRead lock(system->GetBodyLockInterface(), s.body);
            if (!lock.Succeeded()) continue;
            const JPH::Body& body = lock.GetBody();
            const auto* motion = static_cast<const JPH::SoftBodyMotionProperties*>(body.GetMotionProperties());
            const JPH::RMat44 com = body.GetCenterOfMassTransform();
            const JPH::Array<JPH::SoftBodyVertex>& vertices = motion->GetVertices();
            if (vertices.size() != s.current.size()) continue;
            s.previous.swap(s.current);
            for (std::size_t i = 0; i < vertices.size(); ++i) s.current[i] = fromJolt(JPH::Vec3(com * vertices[i].mPosition));
        }
    }

    // Posiciones al render y, si se pide, la entidad al centro del cuerpo.
    void writeSoftBodies(ecs::World& w, float alpha) {
        const float t = std::clamp(alpha, 0.0f, 1.0f);
        auto& registry = w.registry();
        for (auto& [h, s] : soft_bodies) {
            if (!s.runtime || s.current.size() != s.previous.size() || s.current.empty()) continue;
            s.runtime->positions.resize(s.current.size());
            Vec3 center{};
            for (std::size_t i = 0; i < s.current.size(); ++i) {
                s.runtime->positions[i] = core::lerp(s.previous[i], s.current[i], t);
                center = center + s.runtime->positions[i];
            }
            center = center * (1.0f / static_cast<float>(s.current.size()));
            s.runtime->simulated = true;
            ++s.runtime->version;
            const SoftBody* soft = registry.valid(h) ? registry.try_get<SoftBody>(h) : nullptr;
            if (soft != nullptr && soft->follow_entity) w.wrap(h).setWorldPosition(center);
        }
    }

    void captureCloths() {
        for (auto& [h, c] : cloths) {
            if (c.body.IsInvalid()) continue;
            JPH::BodyLockRead lock(system->GetBodyLockInterface(), c.body);
            if (!lock.Succeeded()) continue;
            const JPH::Body& body = lock.GetBody();
            const auto* motion = static_cast<const JPH::SoftBodyMotionProperties*>(body.GetMotionProperties());
            const JPH::RMat44 com = body.GetCenterOfMassTransform();
            const JPH::Array<JPH::SoftBodyVertex>& vertices = motion->GetVertices();
            if (vertices.size() != c.current.size()) continue;
            c.previous.swap(c.current);
            for (std::size_t i = 0; i < vertices.size(); ++i) c.current[i] = fromJolt(JPH::Vec3(com * vertices[i].mPosition));
        }
    }

    void writeCloths(float alpha) {
        const float t = std::clamp(alpha, 0.0f, 1.0f);
        for (auto& [h, c] : cloths) {
            if (!c.runtime || c.current.size() != c.previous.size()) continue;
            c.runtime->positions.resize(c.current.size());
            for (std::size_t i = 0; i < c.current.size(); ++i) c.runtime->positions[i] = core::lerp(c.previous[i], c.current[i], t);
            c.runtime->simulated = true;
            ++c.runtime->version;
        }
    }

    void captureRagdolls() {
        for (auto& [h, r] : ragdolls) {
            for (std::size_t k = 0; k < r.bodies.size(); ++k) {
                if (r.bodies[k].IsInvalid()) continue;
                r.previous_position[k] = r.current_position[k];
                r.previous_rotation[k] = r.current_rotation[k];
                JPH::RVec3 p;
                JPH::Quat q;
                bodies().GetPositionAndRotation(r.bodies[k], p, q);
                r.current_position[k] = fromJolt(JPH::Vec3(p));
                r.current_rotation[k] = fromJolt(q.Normalized());
            }
        }
    }

    // La pose de los huesos (interpolada como los cuerpos) y, si se pide, la
    // entidad va con el cuerpo.
    void writeRagdolls(ecs::World& w, float alpha) {
        const Vec3 kY{0.0f, 1.0f, 0.0f};
        const float t = std::clamp(alpha, 0.0f, 1.0f);
        for (auto& [h, r] : ragdolls) {
            if (!r.runtime || r.runtime->bones.size() != r.bodies.size()) continue;
            float lowest = 1e30f;
            for (std::size_t k = 0; k < r.bodies.size(); ++k) {
                const Vec3 center = core::lerp(r.previous_position[k], r.current_position[k], t);
                const Quat body_rotation = core::slerp(r.previous_rotation[k], r.current_rotation[k], t);
                const Vec3 axis = ecs::quatRotate(body_rotation, kY);
                ecs::RagdollRuntime::Bone& b = r.runtime->bones[k];
                b.sim_rotation = core::normalize(ecs::quatMultiply(body_rotation, ecs::quatConjugate(r.offset[k])));
                b.sim_position = center - axis * r.half[k];
                lowest = std::min(lowest, center.y - r.cylinder[k] * std::abs(axis.y) - r.radius[k]);
            }
            r.runtime->sim_ready = true;
            if (!r.follow || !w.valid(h)) continue;
            ecs::Entity e = w.wrap(h);
            const Vec3 root = r.runtime->bones.front().sim_position;
            e.setWorldPosition(Vec3{root.x - r.root_offset.x, lowest - r.ground_gap, root.z - r.root_offset.z});
        }
    }
    std::map<MeshKey, JPH::RefConst<JPH::Shape>> mesh_shapes;
    // Mesh Collider grandes construyendose en un hilo (g_async_mesh). Al
    // llegar se guardan en mesh_shapes y las entidades que esperaban se
    // rehacen. Antes se construian en el hilo principal la primera vez que
    // aparecia cada modelo: al cargar una celda del World Partition con
    // edificios, 100-150 ms de golpe (un tiron al andar).
    // Como TerrainBuild: run() lo calcula una sola vez (en el job o, con
    // finishNow, en el hilo principal si aun no habia empezado).
    struct PendingMeshShape {
        std::atomic<int> state{0};  // 0 en cola, 1 calculandose, 2 terminado
        std::shared_ptr<asset::ModelData> copy;  // la malla (se suelta al terminar)
        JPH::RefConst<JPH::PhysicsMaterial> material;
        // Solo se leen con done() == true.
        JPH::RefConst<JPH::Shape> result;
        bool failed = false;
        // Hilo principal.
        // World::sceneGeneration al lanzarse: MeshKey es la direccion del
        // ModelData y otra escena puede reutilizarla para otro modelo.
        std::uint64_t generation = 0;
        int frames = 0;              // sincronizaciones esperando
        Vec3 lo{}, hi{};             // caja de la malla (local), para bodiesInBox

        bool run() {
            int expected = 0;
            if (!state.compare_exchange_strong(expected, 1, std::memory_order_acq_rel)) return false;
            if (copy) {
                JPH::VertexList vertices;
                JPH::IndexedTriangleList triangles;
                meshTriangles(*copy, vertices, triangles);
                JPH::PhysicsMaterialList materials_list;
                materials_list.push_back(material);
                JPH::MeshShapeSettings settings(std::move(vertices), std::move(triangles), std::move(materials_list));
                const JPH::ShapeSettings::ShapeResult shape = settings.Create();
                if (!shape.HasError()) {
                    result = shape.Get();
                } else {
                    failed = true;
                }
            } else {
                failed = true;
            }
            copy.reset();
            state.store(2, std::memory_order_release);
            return true;
        }
        bool done() const { return state.load(std::memory_order_acquire) == 2; }
        void finishNow() {
            if (run()) return;
            while (!done()) std::this_thread::yield();
        }
    };
    std::map<MeshKey, std::shared_ptr<PendingMeshShape>> pending_mesh_shapes;
    std::map<MeshKey, std::vector<entt::entity>> pending_mesh_waiting;
    // Fallaron en el hilo: la proxima vez se hacen aqui (con su envolvente,
    // como siempre) en vez de relanzar el job una y otra vez.
    std::set<MeshKey> failed_mesh_shapes;
    entt::entity building_entity = entt::null;  // la que buildEntry esta construyendo
    std::uint64_t currentSceneGeneration() const { return world != nullptr ? world->sceneGeneration() : 0; }
    // Mallas creadas por codigo (MeshRenderer::mesh): por malla y version.
    struct RuntimeShapeKey {
        const ecs::Mesh* mesh = nullptr;
        std::uint64_t version = 0;
        bool convex = false;
        const JPH::PhysicsMaterial* material = nullptr;
        bool operator<(const RuntimeShapeKey& o) const {
            return std::tie(mesh, version, convex, material) < std::tie(o.mesh, o.version, o.convex, o.material);
        }
    };
    std::map<RuntimeShapeKey, JPH::RefConst<JPH::Shape>> runtime_shapes;
    // Poda de mesh_shapes y runtime_shapes: antes solo se vaciaban al cambiar
    // de escena y crecian con cada malla distinta (celdas que entran y salen).
    // Sale lo que solo tiene la cache (ningun cuerpo lo usa) en dos pasadas
    // seguidas (kShapePruneInterval sincronizaciones). Asi tampoco queda una
    // forma vieja ligada a la direccion de una malla ya liberada que otra
    // podria reutilizar.
    static constexpr std::uint64_t kShapePruneInterval = 600;
    std::set<const JPH::Shape*> unused_shapes;
    template <typename Map>
    void pruneShapeMap(Map& map, std::set<const JPH::Shape*>& unused_now) {
        for (auto it = map.begin(); it != map.end();) {
            const JPH::Shape* shape = it->second.GetPtr();
            if (shape == nullptr || shape->GetRefCount() > 1) {
                ++it;
                continue;
            }
            if (unused_shapes.contains(shape)) {
                it = map.erase(it);
                continue;
            }
            unused_now.insert(shape);
            ++it;
        }
    }
    void pruneShapeCaches() {
        std::set<const JPH::Shape*> unused_now;
        pruneShapeMap(mesh_shapes, unused_now);
        pruneShapeMap(runtime_shapes, unused_now);
        unused_shapes = std::move(unused_now);
    }
    std::map<std::pair<int, int>, JPH::RefConst<JPH::PhysicsMaterial>> materials;
    std::unordered_set<entt::entity> warned;

    std::mutex contacts_mutex;
    std::vector<RawContact> raw_contacts;
    std::unordered_map<std::uint64_t, Pair> pairs;
    std::unordered_set<std::uint32_t> moved_asleep;  // recolocados dormidos desde el ultimo paso (processContacts)

    ecs::World* world = nullptr;
    std::vector<entt::entity> sync_candidates;
    std::vector<std::uint8_t> sync_unchanged;  // por candidato: un QuickCheck (lo mirado en paralelo)
    // v42: lo que se vio de cada candidato la ultima vez que no cambio. Con la
    // misma version de su Transform y la misma firma, su cuerpo sigue bien: ni se
    // busca en `entries` (un mapa de miles) ni se compara su matriz. Vale
    // mientras la lista y `entries` sean los mismos (entries_epoch).
    struct SettledCandidate {
        std::uint64_t version = ~0ull;  // Transform::version
        std::uint64_t signature = 0;
        BodyEntry* entry = nullptr;     // nulo: sin mirar
    };
    std::vector<SettledCandidate> sync_settled;
    std::uint64_t entries_epoch = 1;  // sube si `entries` gana o pierde algo
    std::uint64_t settled_epoch = 0;
    std::uint64_t sync_generation = 0;
    // Sincronizacion incremental en edicion (ver sync): de que mundo y
    // estructura es la lista de candidatos, por donde va la tanda rotatoria y
    // lo que el editor marco como cambiado.
    struct CandidateKey {
        const ecs::World* world = nullptr;
        std::uint64_t structure = 0;
        std::uint64_t scene = 0;
        std::size_t components = 0;
        bool operator==(const CandidateKey&) const = default;
    };
    CandidateKey candidates_key{};
    bool candidates_valid = false;
    // v31-hilos: simulando, la lista (sin filtrar lo desactivado) tambien se
    // guarda mientras la clave no cambie: antes se juntaba y ordenaba en cada
    // frame (miles de colliders en una ciudad).
    bool play_candidates_valid = false;
    std::size_t edit_check_cursor = 0;
    bool edit_full_pass = true;
    std::unordered_set<entt::entity> edit_touched;
    // Colliders de terreno haciendose en segundo plano (physics.AsyncTerrain).
    // El cuerpo viejo (si hay) sigue en `entries` hasta el cambio.
    struct PendingTerrain {
        std::uint64_t key = 0;  // firma + terrain_key con que se lanzo (si cambia, se tira)
        std::shared_ptr<TerrainBuild> build;
        int frames = 0;         // frames esperando
        std::uint64_t seen = 0;  // ultima sincronizacion en que seguia haciendo falta
        // World::sceneGeneration al lanzarse: el de otra escena no se mete nunca.
        std::uint64_t generation = 0;
    };
    std::unordered_map<entt::entity, PendingTerrain> pending_terrain;
    // La proxima sincronizacion lo hace todo al momento (terrenos y modelos de
    // los MeshCollider): al empezar y tras flushPendingTerrain().
    bool sync_blocking = true;
    // Modelos de MeshCollider pedidos en segundo plano: sincronizacion en que
    // se pidieron (pasado physics.DeferMeshMaxFrames se leen del disco).
    std::unordered_map<Uuid, std::uint64_t> deferred_models;
    float accumulator = 0.0f;
    std::uint64_t steps = 0;
    double simulated_time = 0.0;  // segundos simulados desde start() (suma de los pasos fijos)
    float dropped_time = 0.0f;    // segundos perdidos por max_substeps o frames largos (takeDroppedTime)
    float step_ms = 0.0f;
    std::vector<PhysicsEvent> events;
    std::vector<ContactDebug> contact_points;

    struct ListenerEntry {
        int id = 0;
        entt::entity entity = entt::null;  // null = todos los eventos
        std::shared_ptr<EventCallback> callback;  // null = quitado durante un evento
    };
    int dispatching = 0;
    std::vector<ListenerEntry> listeners;
    int next_listener = 1;

    mutable std::vector<QueryDebug> queries;
    bool record_queries = false;

    // --- Utilidades ---
    JPH::BodyInterface& bodies() { return system->GetBodyInterface(); }
    const JPH::BodyInterface& bodies() const { return system->GetBodyInterface(); }

    const BodyEntry* entryOf(ecs::Entity entity) const {
        if (!system || !entity.valid()) return nullptr;
        const auto it = entries.find(entity.handle());
        return it != entries.end() ? &it->second : nullptr;
    }

    const JPH::PhysicsMaterial* materialFor(const ColliderMaterial& m) {
        const std::pair<int, int> key{static_cast<int>(std::lround(m.friction * 1000.0f)),
                                      static_cast<int>(std::lround(m.bounciness * 1000.0f))};
        auto& slot = materials[key];
        if (slot == nullptr) {
            slot = new ColliderPhysicsMaterial(std::max(m.friction, 0.0f), std::clamp(m.bounciness, 0.0f, 1.0f));
        }
        return slot.GetPtr();
    }

    void warnOnce(entt::entity entity, const std::string& name, const char* message) {
        if (warned.insert(entity).second) {
            std::cerr << "[Fisica] " << name << ": " << message << "\n";
        }
    }

    bool hitTriggers(const QueryFilter& filter) const {
        return filter.triggers == QueryTriggers::UseGlobal ? settings.queries_hit_triggers
                                                           : filter.triggers == QueryTriggers::Collide;
    }

    ecs::Entity entityOfBody(const JPH::BodyID& id) const {
        const auto it = body_entities.find(id.GetIndexAndSequenceNumber());
        return it != body_entities.end() && world != nullptr ? world->wrap(it->second) : ecs::Entity{};
    }

    void applySettings() {
        if (!system) return;
        system->SetGravity(toJolt(settings.gravity));
        JPH::PhysicsSettings ps = system->GetPhysicsSettings();
        ps.mPointVelocitySleepThreshold = std::max(settings.sleep_threshold, 1e-4f);
        system->SetPhysicsSettings(ps);
    }

    // Sin copiar la lista por evento (miles por paso con muchos contactos):
    // se recorre por indice; un oyente anadido durante el evento entra al
    // final y uno quitado queda vacio hasta que termina.
    void dispatch(const PhysicsEvent& event) {
        events.push_back(event);
        ++dispatching;
        const std::size_t count = listeners.size();
        for (std::size_t i = 0; i < count; ++i) {
            const entt::entity target = listeners[i].entity;
            const std::shared_ptr<EventCallback> callback = listeners[i].callback;
            if (!callback) continue;
            if (target == entt::null || event.a.handle() == target) {
                (*callback)(event);
            } else if (event.b.handle() == target) {
                (*callback)(event.flipped());
            }
        }
        if (--dispatching == 0) {
            listeners.erase(std::remove_if(listeners.begin(), listeners.end(),
                                           [](const ListenerEntry& l) { return !l.callback; }),
                            listeners.end());
        }
    }

    // --- Formas ---

    struct ShapePart {
        JPH::RefConst<JPH::Shape> shape;
        Vec3 position{};
        Quat rotation{};
    };

    // La malla creada por codigo del MeshRenderer de la entidad, si tiene.
    static const ecs::Mesh* runtimeMeshOf(ecs::Entity entity) {
        const ecs::MeshRenderer* renderer = entity.tryGet<ecs::MeshRenderer>();
        return renderer != nullptr ? renderer->mesh.get() : nullptr;
    }
    // Lo que identifica la malla del MeshCollider (si cambia, se rehace).
    const void* meshIdentity(ecs::Entity entity) {
        if (const ecs::Mesh* runtime = runtimeMeshOf(entity)) return runtime;
        return bodyMeshOf(entity);
    }

    // Como meshOf, para crear cuerpos en sync: un modelo que aun no esta en
    // memoria se pide en segundo plano (requestModel) y, mientras llega, el
    // cuerpo se hace sin esa malla; al llegar cambia meshIdentity y se rehace.
    // Sin leer el disco en el frame. Pasados physics.DeferMeshMaxFrames (o con
    // sync_blocking) se lee como siempre (loadModel). meshIdentity y
    // collectShapes pasan los dos por aqui: deciden lo mismo en el mismo frame.
    const asset::ModelData* bodyMeshOf(ecs::Entity entity) {
        const ecs::MeshRenderer* renderer = entity.tryGet<ecs::MeshRenderer>();
        if (renderer == nullptr || !renderer->model.valid()) return nullptr;
        if (mesh_provider) {
            if (const asset::ModelData* data = mesh_provider(entity)) return data;
        }
        if (asset_manager == nullptr) return nullptr;
        const Uuid& uuid = renderer->model.uuid;
        std::shared_ptr<const assets::ModelAsset> model;
        if (asset_manager->isLoaded(uuid)) {
            if (!deferred_models.empty()) deferred_models.erase(uuid);
        } else if (!sync_blocking && g_defer_mesh_load) {
            const auto [it, inserted] = deferred_models.try_emplace(uuid, sync_generation);
            if (sync_generation - it->second <= static_cast<std::uint64_t>(std::max(0, g_defer_mesh_frames.get()))) {
                model = asset_manager->requestModel(uuid);
                if (!model && !asset_manager->loadFailed(uuid)) return nullptr;  // llega en otro frame
            }
        }
        if (!model) model = asset_manager->loadModel(uuid);
        if (model && renderer->part >= 0 && static_cast<std::size_t>(renderer->part) < model->parts.size()) {
            return model->parts[static_cast<std::size_t>(renderer->part)].get();
        }
        return nullptr;
    }

    JPH::RefConst<JPH::Shape> runtimeMeshShape(const ecs::Mesh& mesh, bool convex, const JPH::PhysicsMaterial* material,
                                               const std::string& name) {
        // Las versiones viejas de esta malla ya no sirven. Solo su tramo del
        // mapa (ordenado por malla): antes se recorria entero por cuerpo.
        for (auto it = runtime_shapes.lower_bound(RuntimeShapeKey{&mesh, 0, false, nullptr});
             it != runtime_shapes.end() && it->first.mesh == &mesh;) {
            it = it->first.version != mesh.version() ? runtime_shapes.erase(it) : std::next(it);
        }
        auto& slot = runtime_shapes[RuntimeShapeKey{&mesh, mesh.version(), convex, material}];
        if (slot != nullptr) return slot;
        if (!mesh.validate().empty()) return nullptr;
        if (!convex) {
            JPH::VertexList vertices;
            vertices.reserve(mesh.vertices.size());
            for (const Vec3& p : mesh.vertices) vertices.push_back(JPH::Float3(p.x, p.y, p.z));
            JPH::IndexedTriangleList triangles;
            const std::vector<std::uint32_t> all = mesh.allTriangles();
            triangles.reserve(all.size() / 3);
            for (std::size_t i = 0; i + 2 < all.size(); i += 3) triangles.push_back(JPH::IndexedTriangle(all[i], all[i + 1], all[i + 2], 0));
            JPH::PhysicsMaterialList materials_list;
            materials_list.push_back(material);
            JPH::MeshShapeSettings settings(std::move(vertices), std::move(triangles), std::move(materials_list));
            const JPH::ShapeSettings::ShapeResult result = settings.Create();
            if (!result.HasError()) {
                slot = result.Get();
                return slot;
            }
            std::cerr << "[Fisica] " << name << ": malla no valida (" << result.GetError().c_str()
                      << "), se usa su envolvente convexa\n";
        }
        JPH::Array<JPH::Vec3> points;
        const std::size_t stride = std::max<std::size_t>(1, mesh.vertices.size() / 4000);
        for (std::size_t i = 0; i < mesh.vertices.size(); i += stride) points.push_back(toJolt(mesh.vertices[i]));
        JPH::ConvexHullShapeSettings hull(points, JPH::cDefaultConvexRadius, material);
        const JPH::ShapeSettings::ShapeResult result = hull.Create();
        if (!result.HasError()) slot = result.Get();
        return slot;
    }

    const asset::ModelData* meshOf(ecs::Entity entity) const {
        const ecs::MeshRenderer* renderer = entity.tryGet<ecs::MeshRenderer>();
        if (renderer == nullptr || !renderer->model.valid()) return nullptr;
        if (mesh_provider) {
            if (const asset::ModelData* data = mesh_provider(entity)) return data;
        }
        if (asset_manager != nullptr) {
            const auto model = asset_manager->loadModel(renderer->model.uuid);
            if (model && renderer->part >= 0 && static_cast<std::size_t>(renderer->part) < model->parts.size()) {
                return model->parts[static_cast<std::size_t>(renderer->part)].get();
            }
        }
        return nullptr;
    }

    // Vertices y triangulos de una malla para su MeshShape (caras hacia fuera,
    // como sus normales).
    static void meshTriangles(const asset::ModelData& data, JPH::VertexList& vertices,
                              JPH::IndexedTriangleList& triangles) {
        // (sin los de los niveles de detalle, que van detras)
        const std::size_t count = data.lod0VertexCount();
        vertices.reserve(count);
        for (std::size_t i = 0; i < count; ++i) {
            const Vec3& p = data.vertices[i].position;
            vertices.push_back(JPH::Float3(p.x, p.y, p.z));
        }
        triangles.reserve(data.indices.size() / 3);
        for (std::size_t i = 0; i + 2 < data.indices.size(); i += 3) {
            std::uint32_t i0 = data.indices[i], i1 = data.indices[i + 1], i2 = data.indices[i + 2];
            if (i0 >= count || i1 >= count || i2 >= count) continue;
            // La cara de delante de Jolt es la antihoraria respecto a su
            // normal: se orienta cada triangulo con las normales de la
            // malla (los modelos importados no siempre coinciden).
            const Vec3& p0 = data.vertices[i0].position;
            const Vec3 face = core::cross(data.vertices[i1].position - p0, data.vertices[i2].position - p0);
            const Vec3 normal = data.vertices[i0].normal + data.vertices[i1].normal + data.vertices[i2].normal;
            if (core::dot(face, normal) < 0.0f) std::swap(i1, i2);
            triangles.push_back(JPH::IndexedTriangle(i0, i1, i2, 0));
        }
    }

    JPH::RefConst<JPH::Shape> meshShape(const asset::ModelData& data, bool convex,
                                        const JPH::PhysicsMaterial* material, const std::string& name) {
        const MeshKey key{&data, convex, material};
        auto& slot = mesh_shapes[key];
        if (slot != nullptr) return slot;
        if (data.vertices.empty()) return nullptr;

        // Grande y sin prisa: en un hilo de fondo (ver PendingMeshShape).
        const bool big = data.indices.size() / 3 >= static_cast<std::size_t>(std::max(0, g_async_mesh_min.get()));
        if (!convex && big && g_async_mesh.get() && !sync_blocking && building_entity != entt::null &&
            !failed_mesh_shapes.contains(key)) {
            const std::uint64_t generation = currentSceneGeneration();
            auto found = pending_mesh_shapes.find(key);
            // De otra escena (misma direccion, otro modelo): se tira.
            if (found != pending_mesh_shapes.end() && found->second->generation != generation) {
                pending_mesh_waiting.erase(key);
                pending_mesh_shapes.erase(found);
                found = pending_mesh_shapes.end();
            }
            if (found == pending_mesh_shapes.end()) {
                auto pending = std::make_shared<PendingMeshShape>();
                // Copia de la malla (la del modelo puede cambiar mientras el
                // hilo trabaja; SharedVector: sin copiar los datos); los
                // triangulos y el arbol, en el hilo.
                pending->copy = std::make_shared<asset::ModelData>();
                pending->copy->vertices = data.vertices;
                pending->copy->lod0_vertices = data.lod0_vertices;
                pending->copy->indices = data.indices;
                pending->material = material;
                pending->generation = generation;
                Vec3 lo{1e30f, 1e30f, 1e30f};
                Vec3 hi{-1e30f, -1e30f, -1e30f};
                for (const asset::SkinnedVertex& v : data.vertices) {
                    lo = Vec3{std::min(lo.x, v.position.x), std::min(lo.y, v.position.y), std::min(lo.z, v.position.z)};
                    hi = Vec3{std::max(hi.x, v.position.x), std::max(hi.y, v.position.y), std::max(hi.z, v.position.z)};
                }
                pending->lo = lo;
                pending->hi = hi;
                jobs::schedule([pending]() { pending->run(); }, nullptr, jobs::Priority::Normal);
                pending_mesh_shapes.emplace(key, pending);
            }
            // Se espera (tambien si ya termino: lo mete la siguiente sincronizacion).
            pending_mesh_waiting[key].push_back(building_entity);
            return nullptr;
        }

        if (!convex && data.indices.size() >= 3) {
            JPH::VertexList vertices;
            JPH::IndexedTriangleList triangles;
            meshTriangles(data, vertices, triangles);
            JPH::PhysicsMaterialList materials_list;
            materials_list.push_back(material);
            JPH::MeshShapeSettings settings(std::move(vertices), std::move(triangles), std::move(materials_list));
            const JPH::ShapeSettings::ShapeResult result = settings.Create();
            if (!result.HasError()) {
                slot = result.Get();
                return slot;
            }
            std::cerr << "[Fisica] " << name << ": malla no valida (" << result.GetError().c_str()
                      << "), se usa su envolvente convexa\n";
        }

        // Envolvente convexa (como mucho ~4000 puntos: se submuestrea).
        JPH::Array<JPH::Vec3> points;
        const std::size_t count = data.lod0VertexCount();
        const std::size_t stride = std::max<std::size_t>(1, count / 4000);
        Vec3 lo{1e30f, 1e30f, 1e30f};
        Vec3 hi{-1e30f, -1e30f, -1e30f};
        for (std::size_t i = 0; i < count; ++i) {
            const Vec3& p = data.vertices[i].position;
            lo = Vec3{std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
            hi = Vec3{std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
            if (i % stride == 0) points.push_back(toJolt(p));
        }
        JPH::ConvexHullShapeSettings hull(points, JPH::cDefaultConvexRadius, material);
        const JPH::ShapeSettings::ShapeResult result = hull.Create();
        if (!result.HasError()) {
            slot = result.Get();
            return slot;
        }
        // Malla plana o degenerada: su caja.
        const Vec3 half{std::max((hi.x - lo.x) * 0.5f, 0.01f), std::max((hi.y - lo.y) * 0.5f, 0.01f),
                        std::max((hi.z - lo.z) * 0.5f, 0.01f)};
        const Vec3 center = (lo + hi) * 0.5f;
        const float radius = std::min({0.05f, half.x * 0.5f, half.y * 0.5f, half.z * 0.5f});
        const JPH::RefConst<JPH::Shape> box = new JPH::BoxShape(toJolt(half), radius, material);
        slot = JPH::RotatedTranslatedShapeSettings(toJolt(center), JPH::Quat::sIdentity(), box).Create().Get();
        return slot;
    }

    // Formas de los colliders de la entidad (en su espacio local, sin escala),
    // separadas en solidas y triggers.
    // `terrain_shape`: si no es nulo, el campo de alturas ya hecho (en un hilo
    // de fondo) en vez de calcularlo aqui; *terrain_shape nulo = sin el.
    void collectShapes(ecs::Entity entity, BodyType type, std::vector<ShapePart>& solid,
                       std::vector<ShapePart>& sensor, const void*& mesh_used,
                       const JPH::RefConst<JPH::Shape>* terrain_shape = nullptr) {
        const std::string& name = entity.name();
        const auto add = [&](const ColliderMaterial& m, JPH::RefConst<JPH::Shape> shape, const Vec3& position,
                             const Quat& rotation) {
            if (shape == nullptr) return;
            (m.is_trigger ? sensor : solid).push_back(ShapePart{std::move(shape), position, rotation});
        };
        if (const BoxCollider* box = entity.tryGet<BoxCollider>()) {
            const Vec3 half{std::max(std::abs(box->size.x) * 0.5f, 1e-3f), std::max(std::abs(box->size.y) * 0.5f, 1e-3f),
                            std::max(std::abs(box->size.z) * 0.5f, 1e-3f)};
            const float radius = std::min({JPH::cDefaultConvexRadius, half.x * 0.5f, half.y * 0.5f, half.z * 0.5f});
            add(box->material, new JPH::BoxShape(toJolt(half), radius, materialFor(box->material)), box->center, Quat{});
        }
        if (const SphereCollider* sphere = entity.tryGet<SphereCollider>()) {
            add(sphere->material, new JPH::SphereShape(std::max(sphere->radius, 1e-3f), materialFor(sphere->material)),
                sphere->center, Quat{});
        }
        if (const CapsuleCollider* capsule = entity.tryGet<CapsuleCollider>()) {
            const float radius = std::max(capsule->radius, 1e-3f);
            const float half_height = std::max(capsule->height * 0.5f - radius, 0.0f);
            const JPH::PhysicsMaterial* material = materialFor(capsule->material);
            JPH::RefConst<JPH::Shape> shape;
            if (half_height < 1e-3f) {
                shape = new JPH::SphereShape(radius, material);
            } else {
                shape = new JPH::CapsuleShape(half_height, radius, material);
            }
            // La capsula de Jolt va a lo largo de Y.
            Quat rotation{};
            if (capsule->axis == CapsuleAxis::X) {
                rotation = fromJolt(JPH::Quat::sRotation(JPH::Vec3::sAxisZ(), -0.5f * JPH::JPH_PI));
            } else if (capsule->axis == CapsuleAxis::Z) {
                rotation = fromJolt(JPH::Quat::sRotation(JPH::Vec3::sAxisX(), 0.5f * JPH::JPH_PI));
            }
            add(capsule->material, shape, capsule->center, rotation);
        }
        if (const MeshCollider* mesh = entity.tryGet<MeshCollider>(); mesh != nullptr && runtimeMeshOf(entity) != nullptr) {
            // Malla creada por codigo: sus vertices y triangulos tal cual.
            const ecs::Mesh& runtime = *runtimeMeshOf(entity);
            bool convex = mesh->convex || (type == BodyType::Dynamic) || (mesh->material.is_trigger && type != BodyType::Static);
            if (!mesh->convex && type == BodyType::Dynamic) {
                warnOnce(entity.handle(), name, "un Mesh Collider no convexo no puede ser dinamico: se usa su envolvente convexa");
            }
            add(mesh->material, runtimeMeshShape(runtime, convex, materialFor(mesh->material), name), Vec3{}, Quat{});
            mesh_used = &runtime;
        } else if (const MeshCollider* mesh = entity.tryGet<MeshCollider>()) {
            if (const asset::ModelData* data = bodyMeshOf(entity)) {
                bool convex = mesh->convex;
                if (!convex && type == BodyType::Dynamic) {
                    warnOnce(entity.handle(), name,
                             "un Mesh Collider no convexo no puede ser dinamico: se usa su envolvente convexa");
                    convex = true;
                }
                if (!convex && mesh->material.is_trigger && type != BodyType::Static) {
                    convex = true;
                }
                add(mesh->material, meshShape(*data, convex, materialFor(mesh->material), name), Vec3{}, Quat{});
                mesh_used = data;
            }
        }
        if (const terrain::Terrain* t = entity.tryGet<terrain::Terrain>(); t != nullptr && t->collision && terrain_provider) {
            if (type == BodyType::Dynamic) {
                warnOnce(entity.handle(), name, "un terreno no puede ser dinamico (se ignora su colision)");
            } else if (terrain_shape != nullptr) {
                // Hecho en un hilo de fondo (syncTerrainAsync).
                if (*terrain_shape != nullptr) solid.push_back(ShapePart{*terrain_shape, Vec3{}, Quat{}});
            } else if (const std::shared_ptr<const terrain::TerrainData> data = terrain_provider(entity);
                       data && data->resolution() >= 3) {
                ColliderMaterial material;
                material.friction = t->friction;
                std::string error;
                const std::shared_ptr<const terrain::TerrainSnapshot> snapshot = data->snapshot();
                JPH::RefConst<JPH::Shape> shape =
                    snapshot ? makeTerrainShape(*snapshot, t->height, t->size, materialFor(material), error) : nullptr;
                if (shape == nullptr) {
                    std::cerr << "[Fisica] " << name << ": terreno no valido (" << error << ")\n";
                } else {
                    solid.push_back(ShapePart{std::move(shape), Vec3{}, Quat{}});
                }
            }
        }
        if (const PlaneCollider* plane = entity.tryGet<PlaneCollider>()) {
            if (type == BodyType::Dynamic) {
                warnOnce(entity.handle(), name, "un Plane Collider no puede ser dinamico (se ignora)");
            } else {
                add(plane->material,
                    JPH::PlaneShapeSettings(JPH::Plane(JPH::Vec3::sAxisY(), 0.0f), materialFor(plane->material), 1000.0f)
                        .Create()
                        .Get(),
                    Vec3{}, Quat{});
            }
        }
    }

    JPH::RefConst<JPH::Shape> combine(const std::vector<ShapePart>& parts, const Vec3& scale, const std::string& name) {
        if (parts.empty()) return nullptr;
        const auto is_identity = [](const ShapePart& p) {
            return nearlyEqual(p.position, Vec3{}, 1e-6f) && std::abs(p.rotation.w) > 1.0f - 1e-6f;
        };
        JPH::RefConst<JPH::Shape> shape;
        if (parts.size() == 1 && is_identity(parts[0])) {
            shape = parts[0].shape;
        } else if (parts.size() == 1) {
            const auto result =
                JPH::RotatedTranslatedShapeSettings(toJolt(parts[0].position), toJolt(parts[0].rotation), parts[0].shape)
                    .Create();
            if (result.HasError()) {
                std::cerr << "[Fisica] " << name << ": " << result.GetError().c_str() << "\n";
                return nullptr;
            }
            shape = result.Get();
        } else {
            JPH::StaticCompoundShapeSettings compound;
            for (const ShapePart& p : parts) {
                compound.AddShape(toJolt(p.position), toJolt(p.rotation), p.shape);
            }
            const auto result = compound.Create();
            if (result.HasError()) {
                std::cerr << "[Fisica] " << name << ": " << result.GetError().c_str() << "\n";
                return nullptr;
            }
            shape = result.Get();
        }
        if (!sameScale(scale, Vec3{1.0f, 1.0f, 1.0f})) {
            // Jolt ajusta las escalas que una forma no admite (p. ej. una
            // esfera con escala no uniforme usa la media).
            const auto scaled = shape->ScaleShape(toJolt(scale));
            if (scaled.HasError()) {
                std::cerr << "[Fisica] " << name << ": escala no valida (" << scaled.GetError().c_str() << ")\n";
            } else {
                shape = scaled.Get();
            }
        }
        return shape;
    }

    // --- Sincronizacion con el World ---

    // Firma de todo lo que da forma al cuerpo: un hash (FNV-1a) de los
    // valores de sus componentes. Se calcula cada frame por entidad: sin
    // reservas de memoria, solo sumar numeros.
    struct Signature {
        std::uint64_t hash = 1469598103934665603ull;
        void push_back(float value) {
            std::uint32_t bits = 0;
            std::memcpy(&bits, &value, sizeof(bits));
            push_bits(bits);
        }
        void push_bits(std::uint32_t bits) { hash = (hash ^ bits) * 1099511628211ull; }
    };
    // Los pools de EnTT de lo que mira la sincronizacion, tomados una vez:
    // registry.try_get busca el pool en un mapa en cada llamada y, con
    // cientos de objetos por frame, eso era lo que mas costaba.
    struct Pools {
        explicit Pools(entt::registry& r)
            : info(r.storage<ecs::EntityInfo>()),
              hierarchy(r.storage<ecs::Hierarchy>()),
              rigidbody(r.storage<Rigidbody>()),
              box(r.storage<BoxCollider>()),
              sphere(r.storage<SphereCollider>()),
              capsule(r.storage<CapsuleCollider>()),
              mesh(r.storage<MeshCollider>()),
              plane(r.storage<PlaneCollider>()),
              terrain(r.storage<terrain::Terrain>()),
              renderer(r.storage<ecs::MeshRenderer>()),
              vehicle(r.storage<Vehicle>()),
              character(r.storage<CharacterController>()) {}
        template <typename Storage>
        static auto* find(Storage& storage, entt::entity e) {
            return storage.contains(e) ? &storage.get(e) : nullptr;
        }
        // activeInHierarchy sin pasar por el registry: la entidad y sus padres.
        bool active(entt::entity e) const {
            while (e != entt::null) {
                if (info.contains(e) && !info.get(e).active) return false;
                e = hierarchy.contains(e) ? hierarchy.get(e).parent : entt::null;
            }
            return true;
        }
        entt::storage_for_t<ecs::EntityInfo>& info;
        entt::storage_for_t<ecs::Hierarchy>& hierarchy;
        entt::storage_for_t<Rigidbody>& rigidbody;
        entt::storage_for_t<BoxCollider>& box;
        entt::storage_for_t<SphereCollider>& sphere;
        entt::storage_for_t<CapsuleCollider>& capsule;
        entt::storage_for_t<MeshCollider>& mesh;
        entt::storage_for_t<PlaneCollider>& plane;
        entt::storage_for_t<terrain::Terrain>& terrain;
        entt::storage_for_t<ecs::MeshRenderer>& renderer;
        entt::storage_for_t<Vehicle>& vehicle;
        entt::storage_for_t<CharacterController>& character;
    };

    static std::uint64_t signatureOf(Pools& pools, entt::entity entity, int layer) {
        Signature s;
        const auto push_material = [&](const ColliderMaterial& m) {
            s.push_back(m.is_trigger ? 1.0f : 0.0f);
            s.push_back(m.friction);
            s.push_back(m.bounciness);
            s.push_bits(m.include_layers);
            s.push_bits(m.exclude_layers);
        };
        const auto push3 = [&](const Vec3& v) {
            s.push_back(v.x);
            s.push_back(v.y);
            s.push_back(v.z);
        };
        s.push_back(static_cast<float>(layer));
        if (const Rigidbody* rb = Pools::find(pools.rigidbody, entity)) {
            s.push_back(1.0f + static_cast<float>(rb->type));
            s.push_back(rb->mass);
            s.push_back(rb->linear_damping);
            s.push_back(rb->angular_damping);
            s.push_back(rb->use_gravity ? rb->gravity_scale : 0.0f);
            s.push_back(static_cast<float>(rb->lock_position_x | rb->lock_position_y << 1 | rb->lock_position_z << 2 |
                                           rb->lock_rotation_x << 3 | rb->lock_rotation_y << 4 | rb->lock_rotation_z << 5 |
                                           rb->continuous << 6 | rb->allow_sleep << 7));
            push3(rb->initial_velocity);
            push3(rb->initial_angular_velocity);
            s.push_back(rb->interpolate ? 1.0f : 0.0f);
            s.push_bits(rb->include_layers);
            s.push_bits(rb->exclude_layers);
        } else {
            s.push_back(0.0f);
        }
        if (const BoxCollider* c = Pools::find(pools.box, entity)) {
            s.push_back(10.0f);
            push_material(c->material);
            push3(c->size);
            push3(c->center);
        }
        if (const SphereCollider* c = Pools::find(pools.sphere, entity)) {
            s.push_back(11.0f);
            push_material(c->material);
            s.push_back(c->radius);
            push3(c->center);
        }
        if (const CapsuleCollider* c = Pools::find(pools.capsule, entity)) {
            s.push_back(12.0f);
            push_material(c->material);
            s.push_back(c->radius);
            s.push_back(c->height);
            s.push_back(static_cast<float>(c->axis));
            push3(c->center);
        }
        if (const MeshCollider* c = Pools::find(pools.mesh, entity)) {
            s.push_back(13.0f);
            push_material(c->material);
            s.push_back(c->convex ? 1.0f : 0.0f);
            if (const ecs::MeshRenderer* r = Pools::find(pools.renderer, entity); r != nullptr && r->mesh) {
                s.push_bits(static_cast<std::uint32_t>(r->mesh->version()));
                s.push_bits(static_cast<std::uint32_t>(r->mesh->version() >> 32));
            }
        }
        if (const PlaneCollider* c = Pools::find(pools.plane, entity)) {
            s.push_back(14.0f);
            push_material(c->material);
        }
        if (const terrain::Terrain* t = Pools::find(pools.terrain, entity); t != nullptr && t->collision) {
            s.push_back(15.0f);
            s.push_back(t->size);
            s.push_back(t->height);
            s.push_back(t->friction);
        }
        if (const Vehicle* v = Pools::find(pools.vehicle, entity)) {
            s.push_back(16.0f);
            push3(v->center_of_mass_offset);
        }
        return s.hash;
    }

    // --- Vehiculos ---
    struct VehicleEntry {
        JPH::Ref<JPH::VehicleConstraint> constraint;
        JPH::BodyID body;
        std::uint64_t signature = 0;
        std::vector<Uuid> visuals;
        std::vector<Vec3> visual_scales;
        std::vector<Uuid> wheel_entities;
        // Para el derrape: el pico de la curva de friccion de cada rueda.
        std::vector<Vec3> friction_peaks;  // x = deslizamiento adelante, y = grados de lado, z = (sin uso)
        std::vector<Vec3> friction_tails;
        float throttle = 0.0f, steering = 0.0f, brake = 0.0f, handbrake = 0.0f;
        float applied_steering = 0.0f;  // con la velocidad del volante
        float steer_speed = 0.0f;
        bool automatic = true;
        int manual_gear = 1;
        int gear_count = 5;
        float min_rpm = 1000.0f, max_rpm = 6000.0f;
        float skid = 0.0f;
        float skid_particle_rate = -1.0f;  // emision original del humo (-1 = sin leer)
        Uuid skid_particles{};
    };
    std::unordered_map<entt::entity, VehicleEntry> vehicles;

    void removeVehicle(VehicleEntry& v) {
        if (v.constraint && system) {
            system->RemoveStepListener(v.constraint.GetPtr());
            system->RemoveConstraint(v.constraint.GetPtr());
        }
        v.constraint = nullptr;
    }

    void removeVehiclesOf(const JPH::BodyID& body) {
        for (auto it = vehicles.begin(); it != vehicles.end();) {
            if (it->second.body == body) {
                removeVehicle(it->second);
                it = vehicles.erase(it);
            } else {
                ++it;
            }
        }
    }

    // Las constraints de vehiculo de cada Vehicle con Rigidbody dinamico y
    // ruedas (WheelCollider en los hijos). Se rehacen si cambian sus datos.
    void syncVehicles(ecs::World& w) {
        std::unordered_set<entt::entity> seen;
        for (const entt::entity handle : w.registry().view<Vehicle>()) {
            const auto eit = entries.find(handle);
            if (eit == entries.end() || eit->second.type != BodyType::Dynamic || eit->second.solid.IsInvalid()) continue;
            // Con los seis ejes congelados el cuerpo es cinematico: sin masa que
            // apoyar en las ruedas (Jolt leeria un puntero nulo). Se queda quieto.
            if (system->GetBodyInterface().GetMotionType(eit->second.solid) != JPH::EMotionType::Dynamic) continue;
            const ecs::Entity e = w.wrap(handle);
            if (!e.activeInHierarchy()) continue;
            const Vehicle& vehicle = e.get<Vehicle>();
            // Ruedas: los WheelCollider de los hijos (sin entrar en otro vehiculo).
            std::vector<ecs::Entity> wheels;
            std::vector<ecs::Entity> stack(e.children().size());
            std::transform(e.children().begin(), e.children().end(), stack.begin(), [&](entt::entity c) { return w.wrap(c); });
            while (!stack.empty()) {
                const ecs::Entity c = stack.back();
                stack.pop_back();
                if (!c.activeSelf() || c.has<Vehicle>()) continue;
                if (c.has<WheelCollider>()) wheels.push_back(c);
                for (const entt::entity g : c.children()) stack.push_back(w.wrap(g));
            }
            if (wheels.empty()) continue;
            std::sort(wheels.begin(), wheels.end(), [](const ecs::Entity& a, const ecs::Entity& b) { return a.uuid() < b.uuid(); });

            Vec3 body_position;
            Quat body_rotation;
            Vec3 body_scale;
            ecs::decomposeMatrix(e.worldMatrix(), body_position, body_rotation, body_scale);
            body_rotation = core::normalize(body_rotation);
            const Quat inverse{-body_rotation.x, -body_rotation.y, -body_rotation.z, body_rotation.w};
            std::vector<Vec3> local(wheels.size());
            for (std::size_t i = 0; i < wheels.size(); ++i) {
                local[i] = ecs::quatRotate(inverse, wheels[i].worldPosition() - body_position);
            }

            Signature sig;
            sig.push_back(static_cast<float>(eit->second.solid.GetIndexAndSequenceNumber()));
            sig.push_back(vehicle.engine_torque);
            sig.push_back(vehicle.min_rpm);
            sig.push_back(vehicle.max_rpm);
            sig.push_back(vehicle.automatic ? 1.0f : 0.0f);
            sig.push_back(vehicle.max_pitch_roll);
            for (const VehicleCurvePoint& p : vehicle.torque_curve) {
                sig.push_back(p.x);
                sig.push_back(p.y);
            }
            sig.push_back(vehicle.engine_inertia);
            sig.push_back(vehicle.engine_damping);
            for (const VehicleGear& g : vehicle.gears) sig.push_back(g.ratio);
            for (const float f : {vehicle.reverse_ratio, vehicle.shift_up_rpm, vehicle.shift_down_rpm, vehicle.shift_time,
                                  vehicle.clutch_strength, vehicle.final_drive, vehicle.limited_slip,
                                  vehicle.front_torque_split, vehicle.anti_roll_bars ? vehicle.anti_roll_stiffness : -1.0f}) {
                sig.push_back(f);
            }
            for (std::size_t i = 0; i < wheels.size(); ++i) {
                const WheelCollider& wc = wheels[i].get<WheelCollider>();
                for (const float f : {local[i].x, local[i].y, local[i].z, wc.radius, wc.width, wc.suspension_min,
                                      wc.suspension_max, wc.spring_frequency, wc.damping, wc.max_steer_angle,
                                      wc.drive ? 1.0f : 0.0f, wc.max_brake_torque, wc.max_handbrake_torque, wc.grip,
                                      wc.mass, wc.suspension_preload, wc.forward_extremum_slip, wc.forward_extremum_value,
                                      wc.forward_asymptote_slip, wc.forward_asymptote_value, wc.sideways_extremum_slip,
                                      wc.sideways_extremum_value, wc.sideways_asymptote_slip, wc.sideways_asymptote_value}) {
                    sig.push_back(std::round(f * 1000.0f));
                }
            }
            seen.insert(handle);
            VehicleEntry& entry = vehicles[handle];
            // Lo que no obliga a rehacer la fisica se lee cada vez.
            entry.steer_speed = std::max(vehicle.steer_speed, 0.0f);
            entry.automatic = vehicle.automatic;
            entry.gear_count = static_cast<int>(vehicle.gears.size());
            entry.min_rpm = vehicle.min_rpm;
            entry.max_rpm = vehicle.max_rpm;
            if (entry.skid_particles != vehicle.skid_particles) {
                entry.skid_particles = vehicle.skid_particles;
                entry.skid_particle_rate = -1.0f;
            }
            entry.wheel_entities.resize(wheels.size());
            entry.friction_peaks.resize(wheels.size());
            entry.friction_tails.resize(wheels.size());
            for (std::size_t i = 0; i < wheels.size(); ++i) {
                const WheelCollider& wc = wheels[i].get<WheelCollider>();
                entry.wheel_entities[i] = wheels[i].uuid();
                entry.friction_peaks[i] = Vec3{wc.forward_extremum_slip, wc.sideways_extremum_slip, 0.0f};
                entry.friction_tails[i] = Vec3{wc.forward_asymptote_slip, wc.sideways_asymptote_slip, 0.0f};
            }
            // Las ruedas visibles se leen cada vez (cambian sin rehacer la fisica).
            entry.visuals.assign(wheels.size(), Uuid{});
            entry.visual_scales.assign(wheels.size(), Vec3{1.0f, 1.0f, 1.0f});
            for (std::size_t i = 0; i < wheels.size(); ++i) {
                entry.visuals[i] = wheels[i].get<WheelCollider>().visual;
                if (const ecs::Entity visual = w.find(entry.visuals[i]); visual.valid()) {
                    Vec3 p;
                    Quat r;
                    ecs::decomposeMatrix(visual.worldMatrix(), p, r, entry.visual_scales[i]);
                }
            }
            if (entry.constraint && entry.signature == sig.hash) continue;
            removeVehicle(entry);
            entry.signature = sig.hash;
            entry.body = eit->second.solid;

            JPH::VehicleConstraintSettings settings;
            settings.mUp = JPH::Vec3(0.0f, 1.0f, 0.0f);
            settings.mForward = JPH::Vec3(0.0f, 0.0f, -1.0f);  // -Z es el frente en el motor
            settings.mMaxPitchRollAngle = JPH::DegreesToRadians(std::clamp(vehicle.max_pitch_roll, 1.0f, 180.0f));
            for (std::size_t i = 0; i < wheels.size(); ++i) {
                const WheelCollider& wc = wheels[i].get<WheelCollider>();
                JPH::WheelSettingsWV* ws = new JPH::WheelSettingsWV;
                ws->mPosition = toJolt(local[i]);
                ws->mWheelForward = JPH::Vec3(0.0f, 0.0f, -1.0f);
                ws->mRadius = std::max(wc.radius, 0.02f);
                ws->mWidth = std::max(wc.width, 0.01f);
                ws->mSuspensionMinLength = std::max(wc.suspension_min, 0.0f);
                ws->mSuspensionMaxLength = std::max(wc.suspension_max, ws->mSuspensionMinLength + 0.01f);
                ws->mSuspensionPreloadLength = std::max(wc.suspension_preload, 0.0f);
                ws->mSuspensionSpring.mFrequency = std::max(wc.spring_frequency, 0.05f);
                ws->mSuspensionSpring.mDamping = std::clamp(wc.damping, 0.0f, 1.0f);
                ws->mMaxSteerAngle = JPH::DegreesToRadians(std::clamp(wc.max_steer_angle, 0.0f, 89.0f));
                ws->mMaxBrakeTorque = std::max(wc.max_brake_torque, 0.0f);
                ws->mMaxHandBrakeTorque = std::max(wc.max_handbrake_torque, 0.0f);
                // Inercia de un cilindro macizo: m r^2 / 2.
                ws->mInertia = std::max(0.5f * std::max(wc.mass, 0.1f) * ws->mRadius * ws->mRadius, 0.01f);
                // Curvas de friccion (WheelFrictionCurve de Unity): 0 -> pico -> asintota.
                const float grip = std::max(wc.grip, 0.0f);
                const float f_peak = std::max(wc.forward_extremum_slip, 0.001f);
                const float f_tail = std::max(wc.forward_asymptote_slip, f_peak + 0.001f);
                ws->mLongitudinalFriction.Clear();
                ws->mLongitudinalFriction.AddPoint(0.0f, 0.0f);
                ws->mLongitudinalFriction.AddPoint(f_peak, std::max(wc.forward_extremum_value, 0.0f) * grip);
                ws->mLongitudinalFriction.AddPoint(f_tail, std::max(wc.forward_asymptote_value, 0.0f) * grip);
                const float s_peak = std::max(wc.sideways_extremum_slip, 0.1f);
                const float s_tail = std::max(wc.sideways_asymptote_slip, s_peak + 0.1f);
                ws->mLateralFriction.Clear();
                ws->mLateralFriction.AddPoint(0.0f, 0.0f);
                ws->mLateralFriction.AddPoint(s_peak, std::max(wc.sideways_extremum_value, 0.0f) * grip);
                ws->mLateralFriction.AddPoint(s_tail, std::max(wc.sideways_asymptote_value, 0.0f) * grip);
                settings.mWheels.push_back(ws);
            }
            // Barras estabilizadoras: una por eje (izquierda/derecha a la misma altura del coche).
            if (vehicle.anti_roll_bars && vehicle.anti_roll_stiffness > 0.0f) {
                std::vector<bool> paired(wheels.size(), false);
                for (std::size_t a = 0; a < wheels.size(); ++a) {
                    if (paired[a]) continue;
                    for (std::size_t b = a + 1; b < wheels.size(); ++b) {
                        if (paired[b] || std::abs(local[b].z - local[a].z) >= 0.5f || (local[a].x < 0.0f) == (local[b].x < 0.0f)) {
                            continue;
                        }
                        JPH::VehicleAntiRollBar bar;
                        bar.mLeftWheel = static_cast<int>(local[a].x < 0.0f ? a : b);
                        bar.mRightWheel = static_cast<int>(local[a].x < 0.0f ? b : a);
                        bar.mStiffness = vehicle.anti_roll_stiffness;
                        settings.mAntiRollBars.push_back(bar);
                        paired[a] = paired[b] = true;
                        break;
                    }
                }
            }
            JPH::WheeledVehicleControllerSettings* controller = new JPH::WheeledVehicleControllerSettings;
            controller->mEngine.mMaxTorque = std::max(vehicle.engine_torque, 1.0f);
            controller->mEngine.mMinRPM = std::max(vehicle.min_rpm, 50.0f);
            controller->mEngine.mMaxRPM = std::max(vehicle.max_rpm, controller->mEngine.mMinRPM + 100.0f);
            controller->mEngine.mInertia = std::max(vehicle.engine_inertia, 0.01f);
            controller->mEngine.mAngularDamping = std::max(vehicle.engine_damping, 0.0f);
            if (vehicle.torque_curve.size() >= 2) {
                controller->mEngine.mNormalizedTorque.Clear();
                std::vector<VehicleCurvePoint> curve = vehicle.torque_curve;
                std::sort(curve.begin(), curve.end(), [](const VehicleCurvePoint& a, const VehicleCurvePoint& b) { return a.x < b.x; });
                for (const VehicleCurvePoint& p : curve) {
                    controller->mEngine.mNormalizedTorque.AddPoint(std::clamp(p.x, 0.0f, 1.0f), std::max(p.y, 0.0f));
                }
            }
            controller->mTransmission.mMode = vehicle.automatic ? JPH::ETransmissionMode::Auto : JPH::ETransmissionMode::Manual;
            if (!vehicle.gears.empty()) {
                controller->mTransmission.mGearRatios.clear();
                for (const VehicleGear& g : vehicle.gears) controller->mTransmission.mGearRatios.push_back(std::max(g.ratio, 0.05f));
            }
            controller->mTransmission.mReverseGearRatios.clear();
            controller->mTransmission.mReverseGearRatios.push_back(-std::max(std::abs(vehicle.reverse_ratio), 0.05f));
            controller->mTransmission.mShiftUpRPM = std::max(vehicle.shift_up_rpm, 100.0f);
            controller->mTransmission.mShiftDownRPM = std::clamp(vehicle.shift_down_rpm, 50.0f, controller->mTransmission.mShiftUpRPM - 50.0f);
            controller->mTransmission.mSwitchTime = std::max(vehicle.shift_time, 0.0f);
            controller->mTransmission.mClutchStrength = std::max(vehicle.clutch_strength, 0.1f);
            // Entre diferenciales (4x4): >= 10 es abierto.
            controller->mDifferentialLimitedSlipRatio = vehicle.limited_slip >= 10.0f ? FLT_MAX : std::max(vehicle.limited_slip, 1.01f);
            // Diferenciales: las ruedas motrices por parejas (izquierda/derecha a la
            // misma altura del coche); una suelta va sola.
            std::vector<int> drive;
            for (std::size_t i = 0; i < wheels.size(); ++i) {
                if (wheels[i].get<WheelCollider>().drive) drive.push_back(static_cast<int>(i));
            }
            std::vector<bool> used(wheels.size(), false);
            for (const int a : drive) {
                if (used[a]) continue;
                used[a] = true;
                int partner = -1;
                for (const int b : drive) {
                    if (!used[b] && std::abs(local[b].z - local[a].z) < 0.5f && (local[a].x < 0.0f) != (local[b].x < 0.0f)) {
                        partner = b;
                        break;
                    }
                }
                JPH::VehicleDifferentialSettings diff;
                if (partner >= 0) {
                    used[partner] = true;
                    diff.mLeftWheel = local[a].x < 0.0f ? a : partner;
                    diff.mRightWheel = local[a].x < 0.0f ? partner : a;
                } else {
                    diff.mLeftWheel = a;
                }
                diff.mDifferentialRatio = std::max(vehicle.final_drive, 0.05f);
                diff.mLimitedSlipRatio = vehicle.limited_slip >= 10.0f ? FLT_MAX : std::max(vehicle.limited_slip, 1.01f);
                controller->mDifferentials.push_back(diff);
            }
            // Reparto del par: con ejes delante (-Z) y detras traccionando, el
            // delantero se lleva front_torque_split; si no, a partes iguales.
            {
                const auto diff_z = [&](const JPH::VehicleDifferentialSettings& d) {
                    const int a = d.mLeftWheel >= 0 ? d.mLeftWheel : d.mRightWheel;
                    const int b = d.mRightWheel >= 0 ? d.mRightWheel : d.mLeftWheel;
                    return (local[static_cast<std::size_t>(a)].z + local[static_cast<std::size_t>(b)].z) * 0.5f;
                };
                int front = 0;
                int rear = 0;
                for (const auto& diff : controller->mDifferentials) (diff_z(diff) < 0.0f ? front : rear) += 1;
                const float split = std::clamp(vehicle.front_torque_split, 0.0f, 1.0f);
                for (auto& diff : controller->mDifferentials) {
                    if (front > 0 && rear > 0) {
                        diff.mEngineTorqueRatio = diff_z(diff) < 0.0f ? split / static_cast<float>(front)
                                                                      : (1.0f - split) / static_cast<float>(rear);
                    } else {
                        diff.mEngineTorqueRatio = 1.0f / static_cast<float>(controller->mDifferentials.size());
                    }
                }
            }
            settings.mController = controller;

            JPH::ObjectLayer layer = 0;
            {
                JPH::BodyLockWrite lock(system->GetBodyLockInterface(), entry.body);
                if (!lock.Succeeded()) continue;
                layer = lock.GetBody().GetObjectLayer();
                entry.constraint = new JPH::VehicleConstraint(lock.GetBody(), settings);
            }
            entry.constraint->SetVehicleCollisionTester(new JPH::VehicleCollisionTesterRay(layer));
            system->AddConstraint(entry.constraint.GetPtr());
            system->AddStepListener(entry.constraint.GetPtr());
        }
        for (auto it = vehicles.begin(); it != vehicles.end();) {
            if (!seen.contains(it->first)) {
                removeVehicle(it->second);
                it = vehicles.erase(it);
            } else {
                ++it;
            }
        }
    }

    void applyVehicleInputs(float dt) {
        for (auto& [handle, v] : vehicles) {
            if (!v.constraint) continue;
            auto* controller = static_cast<JPH::WheeledVehicleController*>(v.constraint->GetController());
            // Volante: hacia la direccion pedida a steer_speed por segundo.
            if (v.steer_speed <= 0.0f) {
                v.applied_steering = v.steering;
            } else {
                const float step = v.steer_speed * dt;
                v.applied_steering += std::clamp(v.steering - v.applied_steering, -step, step);
            }
            float forward = v.throttle;
            float brake = v.brake;
            if (!v.automatic) {
                // Manual: el acelerador es 0..1 y la marcha decide el sentido;
                // pedir lo contrario frena.
                const int gear = std::clamp(v.manual_gear, -1, std::max(v.gear_count, 1));
                controller->GetTransmission().Set(gear, 1.0f);
                if (gear < 0) {
                    forward = std::max(-v.throttle, 0.0f);
                    brake = std::max(brake, std::max(v.throttle, 0.0f));
                } else {
                    forward = std::max(v.throttle, 0.0f);
                    brake = std::max(brake, std::max(-v.throttle, 0.0f));
                }
            }
            controller->SetDriverInput(forward, v.applied_steering, brake, v.handbrake);
            if (v.throttle != 0.0f || v.steering != 0.0f || v.brake != 0.0f || v.handbrake != 0.0f ||
                std::abs(v.applied_steering) > 1e-3f) {
                bodies().ActivateBody(v.body);
            }
        }
    }

    // Derrape de una rueda (0..1): cuanto pasa del pico de su curva de friccion.
    float wheelSkid(const VehicleEntry& v, std::size_t i) const {
        if (!v.constraint || i >= v.constraint->GetWheels().size()) return 0.0f;
        const auto* wheel = static_cast<const JPH::WheelWV*>(v.constraint->GetWheels()[i]);
        if (!wheel->HasContact()) return 0.0f;
        // Casi parado y sin girar: los deslizamientos no significan nada.
        const float wheel_speed = std::abs(wheel->GetAngularVelocity()) * wheel->GetSettings()->mRadius;
        const float ground_speed = wheel->GetContactPointVelocity().Length();
        if (wheel_speed < 0.5f && ground_speed < 0.5f) return 0.0f;
        const Vec3 peak = i < v.friction_peaks.size() ? v.friction_peaks[i] : Vec3{0.06f, 3.0f, 0.0f};
        const Vec3 tail = i < v.friction_tails.size() ? v.friction_tails[i] : Vec3{0.2f, 20.0f, 0.0f};
        const float longitudinal = std::abs(wheel->mLongitudinalSlip);
        const float lateral = std::abs(JPH::RadiansToDegrees(wheel->mLateralSlip));
        const float a = longitudinal > peak.x ? (longitudinal - peak.x) / std::max(tail.x - peak.x, 0.05f) : 0.0f;
        const float b = lateral > peak.y ? (lateral - peak.y) / std::max(tail.y - peak.y, 1.0f) : 0.0f;
        return std::clamp(std::max(a, b), 0.0f, 1.0f);
    }

    // Sonido del motor (tono y volumen), derrape (sonido y humo). Cada frame.
    void updateVehicleEffects(ecs::World& w) {
        for (auto& [handle, v] : vehicles) {
            if (!v.constraint || !w.valid(handle)) continue;
            const Vehicle* vehicle = w.wrap(handle).tryGet<Vehicle>();
            if (vehicle == nullptr) continue;
            v.skid = 0.0f;
            for (std::size_t i = 0; i < v.constraint->GetWheels().size(); ++i) v.skid = std::max(v.skid, wheelSkid(v, i));
            const auto* controller = static_cast<const JPH::WheeledVehicleController*>(v.constraint->GetController());
            const float rpm = controller->GetEngine().GetCurrentRPM();
            const float t = std::clamp((rpm - v.min_rpm) / std::max(v.max_rpm - v.min_rpm, 1.0f), 0.0f, 1.0f);
            if (vehicle->engine_sound.valid()) {
                if (const ecs::Entity e = w.find(vehicle->engine_sound); e.valid()) {
                    if (audio::AudioSource* source = e.tryGet<audio::AudioSource>()) {
                        source->pitch = vehicle->engine_pitch_min + (vehicle->engine_pitch_max - vehicle->engine_pitch_min) * t;
                        const float gas = std::clamp(std::abs(v.throttle), 0.0f, 1.0f);
                        source->volume = vehicle->engine_volume_min + (vehicle->engine_volume_max - vehicle->engine_volume_min) * gas;
                    }
                }
            }
            const float threshold = std::clamp(vehicle->skid_threshold, 0.0f, 0.99f);
            const float amount = v.skid > threshold ? (v.skid - threshold) / (1.0f - threshold) : 0.0f;
            if (vehicle->skid_sound.valid()) {
                if (const ecs::Entity e = w.find(vehicle->skid_sound); e.valid()) {
                    if (audio::AudioSource* source = e.tryGet<audio::AudioSource>()) source->volume = amount;
                }
            }
            if (vehicle->skid_particles.valid()) {
                if (const ecs::Entity e = w.find(vehicle->skid_particles); e.valid()) {
                    if (ParticleSystem* particles = e.tryGet<ParticleSystem>()) {
                        if (v.skid_particle_rate < 0.0f) v.skid_particle_rate = particles->rate;
                        particles->rate = v.skid_particle_rate * amount;
                    }
                }
            }
        }
    }

    // Las ruedas visibles: la pose de Jolt respecto al cuerpo, sobre el cuerpo
    // ya interpolado (sin temblor a mas FPS que la fisica).
    void writeWheels(ecs::World& w) {
        for (auto& [handle, v] : vehicles) {
            if (!v.constraint || !w.valid(handle)) continue;
            JPH::RMat44 body_transform;
            {
                JPH::BodyLockRead lock(system->GetBodyLockInterface(), v.body);
                if (!lock.Succeeded()) continue;
                body_transform = lock.GetBody().GetWorldTransform();
            }
            const JPH::RMat44 inverse_body = body_transform.InversedRotationTranslation();
            const ecs::Entity e = w.wrap(handle);
            Vec3 p;
            Quat r;
            Vec3 s;
            ecs::decomposeMatrix(e.worldMatrix(), p, r, s);
            const core::Mat4 body_now = core::composeTrs(p, core::normalize(r), Vec3{1.0f, 1.0f, 1.0f});
            for (std::size_t i = 0; i < v.visuals.size(); ++i) {
                ecs::Entity visual = w.find(v.visuals[i]);
                if (!visual.valid()) continue;
                const JPH::RMat44 wheel = inverse_body *
                    v.constraint->GetWheelWorldTransform(static_cast<JPH::uint>(i), JPH::Vec3::sAxisX(), JPH::Vec3::sAxisY());
                core::Mat4 local = core::Mat4::identity();
                for (int c = 0; c < 4; ++c) {
                    const JPH::Vec4 column = c < 3 ? JPH::Vec4(wheel.GetColumn3(c), 0.0f)
                                                   : JPH::Vec4(JPH::Vec3(wheel.GetTranslation()), 1.0f);
                    local.m[c][0] = column.GetX();
                    local.m[c][1] = column.GetY();
                    local.m[c][2] = column.GetZ();
                    local.m[c][3] = column.GetW();
                }
                visual.setWorldMatrix(body_now * local * core::scale(v.visual_scales[i]));
            }
        }
    }

    void destroyEntry(BodyEntry& entry) {
        if (!entry.solid.IsInvalid()) removeVehiclesOf(entry.solid);
        if (!entry.solid.IsInvalid()) joints.removeBody(*system, entry.solid);  // antes de destruir el cuerpo
        for (JPH::BodyID* id : {&entry.solid, &entry.sensor}) {
            if (id->IsInvalid()) continue;
            const std::uint32_t key = id->GetIndexAndSequenceNumber();
            body_entities.erase(key);
            if (layer_overrides.erase(key) != 0) overrides_dirty = true;
            // Las parejas de este cuerpo terminan (Exit).
            for (auto it = pairs.begin(); it != pairs.end();) {
                if (it->second.body_a == key || it->second.body_b == key) {
                    emitExit(it->second);
                    it = pairs.erase(it);
                } else {
                    ++it;
                }
            }
            // Lo que dormia encima o al lado se despierta: si el collider cambia
            // (otra malla, otro tamano) o desaparece, no se queda flotando.
            JPH::AABox bounds = bodies().GetTransformedShape(*id).GetWorldSpaceBounds();
            bounds.ExpandBy(JPH::Vec3::sReplicate(0.25f));
            bodies().ActivateBodiesInAABox(bounds, JPH::BroadPhaseLayerFilter(), JPH::ObjectLayerFilter());
            bodies().RemoveBody(*id);
            bodies().DestroyBody(*id);
            *id = JPH::BodyID();
        }
    }

    JPH::BodyID createBody(const JPH::Shape* shape, const Vec3& position, const Quat& rotation, JPH::EMotionType motion,
                           JPH::ObjectLayer layer, entt::entity entity, bool sensor,
                           const std::function<void(JPH::BodyCreationSettings&)>& configure) {
        JPH::BodyCreationSettings settings(shape, JPH::RVec3(toJolt(position)), toJolt(rotation), motion, layer);
        settings.mUserData = entityToUserData(entity);
        settings.mIsSensor = sensor;
        if (motion == JPH::EMotionType::Kinematic) {
            settings.mCollideKinematicVsNonDynamic = true;
        }
        if (configure) configure(settings);
        JPH::Body* body = bodies().CreateBody(settings);
        if (body == nullptr) {
            std::cerr << "[Fisica] No quedan cuerpos libres (sube max_bodies en los ajustes de fisica)\n";
            return JPH::BodyID();
        }
        const JPH::BodyID id = body->GetID();
        const bool activate = motion != JPH::EMotionType::Static;
        bodies().AddBody(id, activate ? JPH::EActivation::Activate : JPH::EActivation::DontActivate);
        body_entities[id.GetIndexAndSequenceNumber()] = entity;
        return id;
    }

    void destroyStaticBody(StaticMesh& mesh) {
        if (!system || mesh.body.IsInvalid()) return;
        // Lo que dormia encima se despierta (si no, flotaria donde estaba el suelo).
        JPH::AABox bounds = bodies().GetTransformedShape(mesh.body).GetWorldSpaceBounds();
        bounds.ExpandBy(JPH::Vec3::sReplicate(0.5f));
        bodies().ActivateBodiesInAABox(bounds, JPH::BroadPhaseLayerFilter(), JPH::ObjectLayerFilter());
        bodies().RemoveBody(mesh.body);
        bodies().DestroyBody(mesh.body);
        mesh.body = JPH::BodyID();
    }

    void createStaticBody(StaticMesh& mesh) {
        destroyStaticBody(mesh);
        if (!system || mesh.triangles.size() < 3) return;
        JPH::TriangleList triangles;
        triangles.reserve(mesh.triangles.size() / 3);
        for (std::size_t i = 0; i + 2 < mesh.triangles.size(); i += 3) {
            const Vec3& a = mesh.triangles[i];
            const Vec3& b = mesh.triangles[i + 1];
            const Vec3& c = mesh.triangles[i + 2];
            triangles.push_back(JPH::Triangle(JPH::Float3(a.x, a.y, a.z), JPH::Float3(b.x, b.y, b.z), JPH::Float3(c.x, c.y, c.z)));
        }
        JPH::MeshShapeSettings settings(triangles);
        const JPH::ShapeSettings::ShapeResult result = settings.Create();
        if (result.HasError()) {
            std::cerr << "[Fisica] Malla estatica no valida: " << result.GetError().c_str() << "\n";
            return;
        }
        mesh.body = createBody(result.Get(), mesh.origin, Quat{0.0f, 0.0f, 0.0f, 1.0f}, JPH::EMotionType::Static,
                               objectLayer(mesh.layer, false), entt::null, false, {});
        // Sin entidad: no da eventos de colision ni sale en las consultas de entidades.
        if (!mesh.body.IsInvalid()) body_entities.erase(mesh.body.GetIndexAndSequenceNumber());
    }

    // Velocidad que conserva un dinamico al rehacer su cuerpo en Play (p. ej.
    // cambia la escala): sin ella se perderia y se volveria a aplicar la
    // initial_velocity del Rigidbody.
    struct KeptVelocity {
        JPH::Vec3 linear = JPH::Vec3::sZero();
        JPH::Vec3 angular = JPH::Vec3::sZero();
    };

    // `terrain_shape`: el campo de alturas ya hecho (ver collectShapes).
    void buildEntry(ecs::Entity entity, BodyEntry& entry, bool simulate, const KeptVelocity* kept = nullptr,
                    const JPH::RefConst<JPH::Shape>* terrain_shape = nullptr) {
        building_entity = entity.handle();
        struct ClearBuilding {
            entt::entity& e;
            ~ClearBuilding() { e = entt::null; }
        } clear_building{building_entity};
        const std::string& name = entity.name();
        const Rigidbody* rb = entity.tryGet<Rigidbody>();
        entry.type = rb != nullptr ? rb->type : BodyType::Static;
        moving_dirty = true;  // puede cambiar de tipo (movingEntries)
        entry.interpolate = rb == nullptr || rb->interpolate;
        entry.previous_position = entry.current_position = entry.position;
        entry.previous_rotation = entry.current_rotation = entry.rotation;

        std::vector<ShapePart> solid_parts;
        std::vector<ShapePart> sensor_parts;
        entry.mesh = nullptr;
        collectShapes(entity, entry.type, solid_parts, sensor_parts, entry.mesh, terrain_shape);
        JPH::RefConst<JPH::Shape> solid = combine(solid_parts, entry.scale, name);
        const JPH::RefConst<JPH::Shape> sensor = combine(sensor_parts, entry.scale, name);
        // Vehiculo: centro de masas desplazado (mas bajo = vuelca menos).
        if (const Vehicle* vehicle = entity.tryGet<Vehicle>();
            solid != nullptr && vehicle != nullptr && entry.type == BodyType::Dynamic &&
            core::length(vehicle->center_of_mass_offset) > 1e-4f) {
            const auto shifted =
                JPH::OffsetCenterOfMassShapeSettings(toJolt(vehicle->center_of_mass_offset), solid.GetPtr()).Create();
            if (!shifted.HasError()) solid = shifted.Get();
        }

        const int layer = entity.tryGet<ecs::EntityInfo>() != nullptr ? entity.get<ecs::EntityInfo>().layer : 0;
        const bool moving = entry.type != BodyType::Static;
        entry.layer = std::clamp(layer, 0, kLayerCount - 1);
        // Capas anuladas: las del Rigidbody y las de los colliders de cada cuerpo.
        LayerOverride solid_override{rb != nullptr ? rb->include_layers : 0u, rb != nullptr ? rb->exclude_layers : 0u};
        LayerOverride sensor_override = solid_override;
        const auto add_override = [&](const ColliderMaterial& m) {
            LayerOverride& o = m.is_trigger ? sensor_override : solid_override;
            o.include |= m.include_layers;
            o.exclude |= m.exclude_layers;
        };
        if (const auto* c = entity.tryGet<BoxCollider>()) add_override(c->material);
        if (const auto* c = entity.tryGet<SphereCollider>()) add_override(c->material);
        if (const auto* c = entity.tryGet<CapsuleCollider>()) add_override(c->material);
        if (const auto* c = entity.tryGet<MeshCollider>()) add_override(c->material);
        if (const auto* c = entity.tryGet<PlaneCollider>()) add_override(c->material);

        if (solid != nullptr) {
            JPH::EMotionType motion = entry.type == BodyType::Dynamic   ? JPH::EMotionType::Dynamic
                                      : entry.type == BodyType::Kinematic ? JPH::EMotionType::Kinematic
                                                                          : JPH::EMotionType::Static;
            // Todo congelado = no se mueve: cinematico.
            if (rb != nullptr && motion == JPH::EMotionType::Dynamic && rb->lock_position_x && rb->lock_position_y &&
                rb->lock_position_z && rb->lock_rotation_x && rb->lock_rotation_y && rb->lock_rotation_z) {
                motion = JPH::EMotionType::Kinematic;
            }
            entry.solid = createBody(solid, entry.position, entry.rotation, motion, objectLayer(layer, moving),
                                     entity.handle(), false, [&](JPH::BodyCreationSettings& s) {
                // La friccion y el rebote de verdad los pone el listener por
                // collider (ColliderPhysicsMaterial).
                s.mFriction = 0.6f;
                if (rb == nullptr || motion != JPH::EMotionType::Dynamic) return;
                s.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
                s.mMassPropertiesOverride.mMass = std::max(rb->mass, 1e-3f);
                s.mLinearDamping = std::max(rb->linear_damping, 0.0f);
                s.mAngularDamping = std::max(rb->angular_damping, 0.0f);
                s.mGravityFactor = rb->use_gravity ? rb->gravity_scale : 0.0f;
                s.mMotionQuality = rb->continuous ? JPH::EMotionQuality::LinearCast : JPH::EMotionQuality::Discrete;
                s.mAllowSleeping = rb->allow_sleep;
                JPH::EAllowedDOFs dofs = JPH::EAllowedDOFs::All;
                if (rb->lock_position_x) dofs &= ~JPH::EAllowedDOFs::TranslationX;
                if (rb->lock_position_y) dofs &= ~JPH::EAllowedDOFs::TranslationY;
                if (rb->lock_position_z) dofs &= ~JPH::EAllowedDOFs::TranslationZ;
                if (rb->lock_rotation_x) dofs &= ~JPH::EAllowedDOFs::RotationX;
                if (rb->lock_rotation_y) dofs &= ~JPH::EAllowedDOFs::RotationY;
                if (rb->lock_rotation_z) dofs &= ~JPH::EAllowedDOFs::RotationZ;
                s.mAllowedDOFs = dofs;
                if (kept != nullptr) {
                    // Cuerpo rehecho en Play: sigue con la velocidad que llevaba.
                    s.mLinearVelocity = kept->linear;
                    s.mAngularVelocity = kept->angular;
                } else if (simulate) {
                    // Solo al crearse: la velocidad inicial del Rigidbody.
                    s.mLinearVelocity = toJolt(rb->initial_velocity);
                    s.mAngularVelocity = toJolt(rb->initial_angular_velocity);
                }
            });
        }
        if (!entry.solid.IsInvalid() && (solid_override.include | solid_override.exclude) != 0) {
            layer_overrides[entry.solid.GetIndexAndSequenceNumber()] = solid_override;
            overrides_dirty = true;
        }
        if (sensor != nullptr) {
            // El trigger de algo que se mueve es cinematico y lo acompana;
            // despierto siempre (dormido no detectaria nada).
            entry.sensor = createBody(sensor, entry.position, entry.rotation,
                                      moving ? JPH::EMotionType::Kinematic : JPH::EMotionType::Static,
                                      objectLayer(layer, moving), entity.handle(), true,
                                      [&](JPH::BodyCreationSettings& s) { s.mAllowSleeping = !moving; });
            if (!entry.sensor.IsInvalid() && (sensor_override.include | sensor_override.exclude) != 0) {
                layer_overrides[entry.sensor.GetIndexAndSequenceNumber()] = sensor_override;
                overrides_dirty = true;
            }
        }
    }

    // Entidad cuyo unico collider es el terreno (lo demas sigue el camino de siempre).
    static bool terrainOnly(Pools& pools, entt::entity handle) {
        const terrain::Terrain* t = Pools::find(pools.terrain, handle);
        if (t == nullptr || !t->collision) return false;
        if (pools.box.contains(handle) || pools.sphere.contains(handle) || pools.capsule.contains(handle) ||
            pools.mesh.contains(handle) || pools.plane.contains(handle)) {
            return false;
        }
        const Rigidbody* rb = Pools::find(pools.rigidbody, handle);
        return rb == nullptr || rb->type != BodyType::Dynamic;
    }

    // Hay algo que se mueve (cuerpos moviles o personajes) sobre la tesela de
    // terreno con esquina `corner`? Una consulta a la broadphase: barata.
    bool bodiesOver(const Vec3& corner, float size, float height) const {
        const float lo_y = corner.y - 50.0f;
        const float hi_y = corner.y + std::max(height, 0.0f) + 500.0f;
        return bodiesInBox(Vec3{corner.x, lo_y, corner.z}, Vec3{corner.x + size, hi_y, corner.z + size});
    }
    // Lo mismo en una caja cualquiera (mundo).
    bool bodiesInBox(const Vec3& lo, const Vec3& hi) const {
        if (!system) return false;
        const JPH::AABox box(JPH::Vec3(lo.x, lo.y, lo.z), JPH::Vec3(hi.x, hi.y, hi.z));
        AnyBodyCollector collector;
        system->GetBroadPhaseQuery().CollideAABox(box, collector, JPH::SpecifiedBroadPhaseLayerFilter(broadphase::kMoving),
                                                  JPH::ObjectLayerFilter());
        if (collector.found) return true;
        for (const auto& [handle, c] : characters) {
            const Vec3& p = c.position;
            if (p.x >= lo.x && p.x <= hi.x && p.z >= lo.z && p.z <= hi.z && p.y >= lo.y && p.y <= hi.y) return true;
        }
        return false;
    }
    // Algo movil sobre (o dentro de) la Mesh Collider que `entry` espera: su
    // caja local en el mundo, con un metro de margen (mas arriba).
    bool bodiesOverMesh(const BodyEntry& entry, const PendingMeshShape& pending) const {
        if (pending.lo.x > pending.hi.x) return false;
        Vec3 lo{1e30f, 1e30f, 1e30f};
        Vec3 hi{-1e30f, -1e30f, -1e30f};
        for (int i = 0; i < 8; ++i) {
            const Vec3 local{(i & 1) ? pending.hi.x : pending.lo.x, (i & 2) ? pending.hi.y : pending.lo.y,
                             (i & 4) ? pending.hi.z : pending.lo.z};
            const Vec3 p = ecs::transformPoint(entry.matrix, local);
            lo = Vec3{std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
            hi = Vec3{std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
        }
        return bodiesInBox(Vec3{lo.x - 1.0f, lo.y - 1.0f, lo.z - 1.0f}, Vec3{hi.x + 1.0f, hi.y + 3.0f, hi.z + 1.0f});
    }

    // Lanza el calculo del collider de un terreno (en lugar del que tuviera en marcha).
    void launchTerrain(entt::entity handle, std::uint64_t key, std::uint64_t generation, const terrain::TerrainData& data,
                       const terrain::Terrain& t, bool urgent) {
        if (const auto old = pending_terrain.find(handle); old != pending_terrain.end()) {
            old->second.build->cancel->cancelled.store(true, std::memory_order_release);
        }
        auto build = std::make_shared<TerrainBuild>();
        build->snapshot = data.snapshot();  // hilo principal: inmutable desde aqui
        build->height = t.height;
        build->size = t.size;
        ColliderMaterial material;
        material.friction = t.friction;
        build->material = materialFor(material);
        jobs::schedule([build]() { build->run(); }, nullptr, urgent ? jobs::Priority::High : jobs::Priority::Normal);
        PendingTerrain& fresh = pending_terrain[handle];
        fresh = PendingTerrain{};
        fresh.key = key;
        fresh.generation = generation;
        fresh.build = std::move(build);
    }

    static std::uint64_t terrainKeyOf(const terrain::TerrainData& data) {
        return data.collisionVersion() * 1000003ull ^ reinterpret_cast<std::uintptr_t>(&data);
    }
    static std::uint64_t pendingTerrainKey(std::uint64_t signature, std::uint64_t terrain_key) {
        return (signature * 0x9E3779B97F4A7C15ull) ^ terrain_key;
    }

    // Con sync_blocking todos los terrenos se terminan en esta misma pasada: se
    // lanzan antes a la vez (uno detras de otro, las teselas de alrededor del
    // jugador eran medio segundo de la carga). Las mismas condiciones y la misma
    // clave que syncCandidate, que los recoge.
    void launchTerrains(ecs::World& w, Pools& pools) {
        if (!terrain_provider) return;
        for (const entt::entity handle : w.registry().view<terrain::Terrain>()) {
            if (!pools.active(handle) || ragdolls.contains(handle) || pools.character.contains(handle)) continue;
            const terrain::Terrain* t = Pools::find(pools.terrain, handle);
            if (t == nullptr || !t->collision || !terrainOnly(pools, handle)) continue;
            const std::shared_ptr<const terrain::TerrainData> data = terrain_provider(w.wrap(handle));
            if (!data || data->resolution() < 3) continue;
            const ecs::EntityInfo* info = Pools::find(pools.info, handle);
            const std::uint64_t signature = signatureOf(pools, handle, info != nullptr ? info->layer : 0);
            const std::uint64_t terrain_key = terrainKeyOf(*data);
            const auto entry = entries.find(handle);
            if (entry != entries.end() && entry->second.signature == signature && entry->second.terrain_key == terrain_key) continue;
            const std::uint64_t key = pendingTerrainKey(signature, terrain_key);
            const auto pending = pending_terrain.find(handle);
            if (pending != pending_terrain.end() && pending->second.key == key && pending->second.generation == w.sceneGeneration()) {
                continue;
            }
            launchTerrain(handle, key, w.sceneGeneration(), *data, *t, /*urgent=*/true);
        }
    }

    // Collider de un terreno en segundo plano (physics.AsyncTerrain):
    //   - Snapshot de las alturas aqui (hilo principal) y un job que remuestrea
    //     y crea el HeightFieldShape (Jolt lo permite fuera del PhysicsSystem).
    //   - Mientras, el cuerpo viejo se queda. Si cambia la clave (otro trazo,
    //     otros ajustes), el job viejo se cancela y se lanza otro.
    //   - Al terminar se mete con un presupuesto por frame (crear el cuerpo con
    //     la forma ya hecha es barato).
    //   - Red de seguridad: una tesela SIN collider con algo movil encima que
    //     sigue esperando tras physics.AsyncTerrainMaxWaitFrames se hace ya.
    //   - sync_blocking (al empezar, flushPendingTerrain): todo al momento.
    void syncTerrainAsync(ecs::Entity entity, std::unordered_map<entt::entity, BodyEntry>::iterator it,
                          std::uint64_t signature, std::uint64_t terrain_key, const core::Mat4& world_matrix,
                          const terrain::TerrainData& data, const terrain::Terrain& t, bool simulate,
                          std::optional<jobs::FrameBudget>& budget) {
        const entt::entity handle = entity.handle();
        const std::uint64_t key = pendingTerrainKey(signature, terrain_key);
        const bool has_collider = it != entries.end() && !it->second.solid.IsInvalid();
        const Vec3 corner{world_matrix.m[3][0], world_matrix.m[3][1], world_matrix.m[3][2]};

        // Generacion de escena: un collider lanzado para la escena anterior
        // (handle reutilizado) se tira y se hace otro.
        const std::uint64_t generation = entity.world() != nullptr ? entity.world()->sceneGeneration() : 0;
        auto pit = pending_terrain.find(handle);
        if (pit == pending_terrain.end() || pit->second.key != key || pit->second.generation != generation) {
            // Prisa si no hay suelo todavia o algo se mueve encima.
            const bool urgent = sync_blocking || !has_collider || bodiesOver(corner, t.size, t.height);
            launchTerrain(handle, key, generation, data, t, urgent);
            pit = pending_terrain.find(handle);
        }
        PendingTerrain& pending = pit->second;
        pending.seen = sync_generation;

        bool forced = sync_blocking;
        if (!pending.build->done()) {
            ++pending.frames;
            if (sync_blocking) {
                pending.build->finishNow();
            } else if (!has_collider && pending.frames > g_async_terrain_wait_frames.get() &&
                       bodiesOver(corner, t.size, t.height)) {
                std::cerr << "[Fisica] " << entity.name()
                          << ": collider del terreno sin terminar con algo encima: se hace ya\n";
                pending.build->finishNow();
                forced = true;
            } else {
                return;  // sigue el cuerpo viejo (o ninguno)
            }
        }
        if (!forced) {
            if (!budget) budget.emplace(static_cast<double>(g_async_terrain_budget_ms.get()));
            if (!budget->spend()) return;  // el siguiente frame
        }

        // Terminado: se cambia el cuerpo viejo por el nuevo en este mismo frame.
        const JPH::RefConst<JPH::Shape> shape = pending.build->shape;
        if (shape == nullptr && !pending.build->error.empty()) {
            std::cerr << "[Fisica] " << entity.name() << ": terreno no valido (" << pending.build->error << ")\n";
        }
        pending_terrain.erase(pit);

        Vec3 position{};
        Quat rotation{};
        Vec3 scale{};
        ecs::decomposeMatrix(world_matrix, position, rotation, scale);
        if (it != entries.end()) {
            destroyEntry(it->second);
        } else {
            it = entries.emplace(handle, BodyEntry{}).first;
            moving_dirty = true;
            ++entries_epoch;
        }
        BodyEntry& entry = it->second;
        entry.seen = sync_generation;
        entry.entity = handle;
        entry.signature = signature;
        entry.terrain_key = terrain_key;
        entry.matrix = world_matrix;
        entry.position = position;
        entry.rotation = Quat{};  // el terreno no gira ni escala: solo su esquina cuenta
        entry.scale = Vec3{1.0f, 1.0f, 1.0f};
        buildEntry(entity, entry, simulate, nullptr, &shape);
    }

    // Lo que syncCandidate decide sin hacer nada (lo normal en un frame de
    // juego: ni forma ni matriz cambiaron), solo leyendo: va en paralelo
    // (sync con physics.ParallelSync). Escribe solo en `known`, lo suyo.
    // kQuickSerial: hay que llamar a syncCandidate (algo cambio, o no se puede
    // decidir fuera del hilo principal: matriz sin calcular, malla que hay que pedir,
    // terreno, entidad aun sin cuerpo). kQuickIdle: no tiene nada que hacer (ni
    // cuerpo que conservar). kQuickSame: su cuerpo (known.entry) sigue igual.
    enum QuickCheck : std::uint8_t { kQuickSerial = 0, kQuickIdle = 1, kQuickSame = 2 };
    QuickCheck quickUnchanged(ecs::World& w, Pools& pools, entt::storage_for_t<ecs::Transform>& transforms, entt::entity handle,
                              SettledCandidate& known) {
        if (!pools.active(handle)) return kQuickIdle;  // syncCandidate tampoco hace nada
        const ecs::Transform* transform = Pools::find(transforms, handle);
        if (transform == nullptr || transform->dirty) return kQuickSerial;  // computeWorld escribe: en serie
        if ((!ragdolls.empty() && ragdolls.contains(handle)) || pools.character.contains(handle)) return kQuickIdle;
        if (pools.terrain.contains(handle)) return kQuickSerial;
        // Mesh Collider: su malla (meshIdentity), si se sabe sin mas que leer.
        const bool has_mesh = pools.mesh.contains(handle);
        const void* mesh = nullptr;
        if (has_mesh) {
            const ecs::MeshRenderer* renderer = Pools::find(pools.renderer, handle);
            if (renderer != nullptr && renderer->mesh) {
                mesh = renderer->mesh.get();
            } else if (renderer != nullptr && renderer->model.valid() && mesh_peek) {
                mesh = mesh_peek(w.wrap(handle));
            }
            if (mesh == nullptr) return kQuickSerial;
        }
        const ecs::EntityInfo* info = Pools::find(pools.info, handle);
        // (La firma, siempre: un script puede cambiar un tamano sin avisar.)
        const std::uint64_t signature = signatureOf(pools, handle, info != nullptr ? info->layer : 0);
        // (Una malla calculandose en otro hilo pone a 0 la firma de quien la espera.)
        if (known.entry != nullptr && known.version == transform->version && known.signature == signature &&
            (!has_mesh || (known.entry->mesh == mesh && known.entry->signature == signature))) {
            return kQuickSame;
        }
        known.entry = nullptr;
        const auto it = entries.find(handle);
        if (it == entries.end()) return kQuickSerial;
        BodyEntry& entry = it->second;
        if (entry.terrain_key != 0 || entry.signature != signature || (has_mesh && entry.mesh != mesh) ||
            std::memcmp(&entry.matrix, &transform->world_matrix, sizeof(core::Mat4)) != 0) {
            return kQuickSerial;
        }
        known = SettledCandidate{transform->version, signature, &entry};
        return kQuickSame;
    }

    // Un candidato de sync(): crea, rehace o recoloca su cuerpo (o nada si no
    // cambio). `terrain_budget` se comparte entre los de la misma pasada.
    void syncCandidate(ecs::World& w, Pools& pools, entt::entity handle, bool simulate, bool async_terrain,
                       std::optional<jobs::FrameBudget>& terrain_budget) {
        const ecs::Entity entity = w.wrap(handle);
        if (!pools.active(handle)) return;
        const core::Mat4& world_matrix = entity.worldMatrix();
        // Ragdoll cayendo: su propio collider (la capsula del personaje)
        // sale de la simulacion hasta que se apague.
        if (ragdolls.contains(handle)) return;
        // El CharacterController es su collider (los demas se ignoran).
        if (pools.character.contains(handle)) return;
        const ecs::EntityInfo* info = Pools::find(pools.info, handle);
        const std::uint64_t signature = signatureOf(pools, handle, info != nullptr ? info->layer : 0);
        auto it = entries.find(handle);
        if (it != entries.end()) it->second.seen = sync_generation;
        const bool has_mesh = pools.mesh.contains(handle);
        // Terreno: sus datos (y su version de colision) tambien cuentan.
        const terrain::Terrain* terrain_comp = Pools::find(pools.terrain, handle);
        const bool is_terrain = terrain_comp != nullptr;
        if (is_terrain && !terrain_comp->collision && !has_mesh && !pools.box.contains(handle) &&
            !pools.sphere.contains(handle) && !pools.capsule.contains(handle) && !pools.plane.contains(handle)) {
            if (it != entries.end()) it->second.seen = 0;  // si tenia cuerpo, se borra
            return;  // terreno sin colision y sin otros colliders: sin cuerpo
        }
        std::shared_ptr<const terrain::TerrainData> terrain_data =
            is_terrain && terrain_provider ? terrain_provider(entity) : nullptr;
        const std::uint64_t terrain_key =
            terrain_data ? terrainKeyOf(*terrain_data) : 0ull;
        const void* mesh_now = it != entries.end() && has_mesh ? meshIdentity(entity) : nullptr;
        const bool same_shape = it != entries.end() && it->second.signature == signature &&
                                (!has_mesh || mesh_now == it->second.mesh) &&
                                it->second.terrain_key == terrain_key;
        // Terreno (solo su campo de alturas) que hay que rehacer: en un hilo
        // de fondo; el cuerpo viejo sigue hasta que llegue el nuevo.
        if (!same_shape && async_terrain && terrain_key != 0 && terrainOnly(pools, handle) &&
            terrain_data->resolution() >= 3) {
            syncTerrainAsync(entity, it, signature, terrain_key, world_matrix, *terrain_data, *terrain_comp, simulate,
                             terrain_budget);
            return;
        }
        // Lo normal: nada cambio (ni forma ni matriz). Sin descomponer nada.
        if (same_shape && std::memcmp(&it->second.matrix, &world_matrix, sizeof(core::Mat4)) == 0) return;

        Vec3 position{};
        Quat rotation{};
        Vec3 scale{};
        ecs::decomposeMatrix(world_matrix, position, rotation, scale);
        rotation = core::normalize(rotation);
        if (is_terrain) {
            // El terreno no gira ni escala: solo su esquina cuenta.
            rotation = Quat{};
            scale = Vec3{1.0f, 1.0f, 1.0f};
        }
        const bool rebuild = !same_shape || !sameScale(it->second.scale, scale);
        if (rebuild) {
            std::optional<KeptVelocity> kept;
            if (it != entries.end()) {
                // En Play un dinamico que se rehace conserva su velocidad.
                if (simulate && it->second.type == BodyType::Dynamic && !it->second.solid.IsInvalid()) {
                    kept = KeptVelocity{bodies().GetLinearVelocity(it->second.solid),
                                        bodies().GetAngularVelocity(it->second.solid)};
                }
                destroyEntry(it->second);
            } else {
                it = entries.emplace(handle, BodyEntry{}).first;
                moving_dirty = true;
                ++entries_epoch;
            }
            BodyEntry& entry = it->second;
            entry.seen = sync_generation;
            entry.entity = handle;
            entry.signature = signature;
            entry.terrain_key = terrain_key;
            entry.matrix = world_matrix;
            entry.position = position;
            entry.rotation = rotation;
            entry.scale = scale;
            buildEntry(entity, entry, simulate, kept ? &*kept : nullptr);
            return;
        }

        // Mismo cuerpo: si el Transform se movio, se recoloca.
        BodyEntry& entry = it->second;
        entry.matrix = world_matrix;
        if (nearlyEqual(entry.position, position, 1e-5f) && sameRotation(entry.rotation, rotation)) return;
        entry.position = position;
        entry.rotation = rotation;
        // Teletransporte: sin interpolar desde donde estaba.
        entry.previous_position = entry.current_position = position;
        entry.previous_rotation = entry.current_rotation = rotation;
        const bool kinematic_follow = simulate && entry.type == BodyType::Kinematic;
        if (kinematic_follow) return;  // se mueve en el paso (MoveKinematic)
        const JPH::EActivation activation =
            entry.type == BodyType::Dynamic ? JPH::EActivation::Activate : JPH::EActivation::DontActivate;
        for (const JPH::BodyID& id : {entry.solid, entry.sensor}) {
            if (!id.IsInvalid()) {
                // Al dormirse, Jolt solto sus contactos sin que aqui hubiera Exit
                // (la pareja se conserva): si se lo llevan a otro sitio dormido,
                // nadie la quitaba y su siguiente golpe no daba Enter.
                if (sleeping(id.GetIndexAndSequenceNumber())) moved_asleep.insert(id.GetIndexAndSequenceNumber());
                bodies().SetPositionAndRotation(id, JPH::RVec3(toJolt(position)), toJolt(rotation), activation);
            }
        }
    }

    void sync(ecs::World& w, bool simulate) {
        world = &w;
        entt::registry& registry = w.registry();
        Pools pools(registry);
        // En edicion (sin simular), incremental (physics.IncrementalEditSync):
        // la lista de candidatos solo se rehace cuando cambia la estructura
        // del mundo (crear, borrar, activar, emparentar, poner o quitar
        // componentes; deshacer recrea el mundo), ya sin lo desactivado y con
        // una pasada completa; en los demas frames solo se mira de verdad
        // (firma y matriz) lo que se movio (Transform::version), lo marcado con
        // touchEdit / touchAllEdit, lo que espera algo (terreno, malla sin
        // cargar o generada) y una tanda rotatoria por frame
        // (physics.EditSyncChecksPerFrame) que recoge lo que cambio sin aviso.
        // Antes se ordenaban y firmaban todos los colliders en cada frame.
        const bool incremental = !simulate && !sync_blocking && g_incremental_edit.get();
        bool full_pass = !incremental || edit_full_pass;
        std::vector<entt::entity>& candidates = sync_candidates;  // se reutiliza
        // Clave de la lista: mundo, estructura, escena y cuantos componentes
        // hay (por si alguien los pone en el registry sin pasar por Entity).
        const std::size_t pool_total = pools.box.size() + pools.sphere.size() + pools.capsule.size() +
                                       pools.mesh.size() + pools.plane.size() + pools.terrain.size();
        const CandidateKey key{&w, w.structureVersion(), currentSceneGeneration(), pool_total};
        const bool play_reuse = !incremental && play_candidates_valid && candidates_key == key;
        if (!play_reuse && (full_pass || !candidates_valid || !(candidates_key == key))) {
            full_pass = true;
            candidates.clear();
            const auto gather = [&](auto view) {
                for (const entt::entity e : view) candidates.push_back(e);
            };
            gather(registry.view<BoxCollider>());
            gather(registry.view<SphereCollider>());
            gather(registry.view<CapsuleCollider>());
            gather(registry.view<MeshCollider>());
            gather(registry.view<PlaneCollider>());
            gather(registry.view<terrain::Terrain>());
            std::sort(candidates.begin(), candidates.end());
            candidates.erase(std::unique(candidates.begin(), candidates.end()), candidates.end());
            // En edicion lo desactivado sale ya de la lista (activar sube la
            // estructura y la rehace); simulando se filtra en syncCandidate.
            if (incremental) std::erase_if(candidates, [&](entt::entity e) { return !pools.active(e); });
            candidates_valid = incremental;
            play_candidates_valid = !incremental;
            candidates_key = key;
            settled_epoch = 0;
        }

        // Mesh Collider construidas en el hilo: a la cache, y quien las
        // esperaba se rehace (su firma no coincide). Como los terrenos: con
        // algo movil encima, pasados physics.AsyncMeshMaxWaitFrames o con
        // sync_blocking, se termina ya en este hilo.
        const std::uint64_t scene_generation = currentSceneGeneration();
        for (auto it = pending_mesh_shapes.begin(); it != pending_mesh_shapes.end();) {
            PendingMeshShape& pending = *it->second;
            const auto waiting = pending_mesh_waiting.find(it->first);
            if (pending.generation != scene_generation) {
                // De otra escena: no se mete nunca (el job termina solo).
                if (waiting != pending_mesh_waiting.end()) pending_mesh_waiting.erase(waiting);
                it = pending_mesh_shapes.erase(it);
                continue;
            }
            if (!pending.done()) {
                ++pending.frames;
                bool now = sync_blocking || pending.frames > g_async_mesh_wait_frames.get();
                if (!now && waiting != pending_mesh_waiting.end()) {
                    for (const entt::entity e : waiting->second) {
                        const auto entry = entries.find(e);
                        if (entry != entries.end() && bodiesOverMesh(entry->second, pending)) {
                            now = true;
                            break;
                        }
                    }
                }
                if (!now) {
                    ++it;
                    continue;
                }
                pending.finishNow();
            }
            if (pending.failed) {
                // Fallo en el hilo: se rehace aqui (con su envolvente).
                failed_mesh_shapes.insert(it->first);
            } else {
                mesh_shapes[it->first] = pending.result;
            }
            // Quien la esperaba se rehace (tambien si fallo: si no, se
            // quedaria sin esa malla para siempre).
            if (waiting != pending_mesh_waiting.end()) {
                for (const entt::entity e : waiting->second) {
                    if (const auto entry = entries.find(e); entry != entries.end()) entry->second.signature = 0;
                }
                pending_mesh_waiting.erase(waiting);
            }
            it = pending_mesh_shapes.erase(it);
        }
        if (sync_generation % kShapePruneInterval == kShapePruneInterval - 1) pruneShapeCaches();
        ++sync_generation;
        std::optional<jobs::FrameBudget> terrain_budget;  // se crea al meter el primer collider de terreno
        const bool async_terrain = g_async_terrain.get();
        if (sync_blocking && async_terrain) launchTerrains(w, pools);
        const std::size_t count = candidates.size();
        const std::size_t slice = static_cast<std::size_t>(std::max(0, g_edit_checks_per_frame.get()));
        const std::size_t cursor = edit_check_cursor < count ? edit_check_cursor : 0;
        auto& transforms = registry.storage<ecs::Transform>();
        // Simulando se mira todo en cada frame (un script puede cambiar un
        // tamano o un trigger sin avisar), pero casi nada cambia: lo que sigue
        // igual se descarta en paralelo (quickUnchanged) y el resto pasa por
        // syncCandidate en el orden de siempre. Antes, en una ciudad, eran
        // miles de firmas y subidas por la jerarquia en el hilo principal.
        const bool parallel_check = !incremental && count >= kParallelSyncMin && g_parallel_sync.get();
        // Cuantos de `entries` siguen haciendo falta (cada candidato es uno): si son
        // todos, abajo no hay nada que borrar y no se recorre el mapa entero.
        std::size_t kept = 0;
        if (parallel_check) {
            CR_PROFILE_SCOPE("Comprobar colliders (hilos)");
            if (settled_epoch != entries_epoch || sync_settled.size() != count) {
                sync_settled.assign(count, SettledCandidate{});
                settled_epoch = entries_epoch;
            }
            sync_unchanged.assign(count, 0);
            std::atomic<std::size_t> same{0};
            jobs::parallelFor(count, 64, [&](std::size_t begin, std::size_t end) {
                std::size_t mine = 0;
                for (std::size_t i = begin; i < end; ++i) {
                    sync_unchanged[i] = quickUnchanged(w, pools, transforms, candidates[i], sync_settled[i]);
                    mine += sync_unchanged[i] == kQuickSame ? 1u : 0u;
                }
                same.fetch_add(mine, std::memory_order_relaxed);
            });
            kept = same.load(std::memory_order_relaxed);
        }
        std::size_t serial = 0;
        for (std::size_t index = 0; index < count; ++index) {
            const entt::entity handle = candidates[index];
            if (parallel_check && sync_unchanged[index] != kQuickSerial) continue;
            ++serial;
            if (!registry.valid(handle)) continue;  // (lista guardada: nunca deberia pasar)
            if (!full_pass) {
                // Lo normal en edicion: con cuerpo, sin moverse y sin aviso.
                // Sin firma, sin matriz y sin subir por los padres.
                const auto it = entries.find(handle);
                if (it != entries.end()) {
                    BodyEntry& entry = it->second;
                    const bool in_slice = count <= slice || (index + count - cursor) % count < slice;
                    if (!in_slice && !entry.edit_watch && entry.signature != 0 && transforms.contains(handle) &&
                        transforms.get(handle).version == entry.transform_version &&
                        (edit_touched.empty() || !edit_touched.contains(handle))) {
                        entry.seen = sync_generation;
                        ++kept;
                        continue;
                    }
                }
            }
            syncCandidate(w, pools, handle, simulate, async_terrain, terrain_budget);
            const auto it = entries.find(handle);
            if (it == entries.end()) continue;
            BodyEntry& entry = it->second;
            if (entry.seen == sync_generation) ++kept;
            if (!incremental) continue;
            // Lo que se miro: version de su Transform ya con la matriz al dia
            // (syncCandidate la calculo) y si hay que seguir mirandolo. Sin
            // cuerpo (CharacterController, terreno sin colision) se mira siempre.
            entry.transform_version = transforms.contains(handle) ? transforms.get(handle).version : ~0ull;
            // Terreno (esculpir, teselas en un hilo), malla aun sin cargar o
            // generada por codigo (su version cambia sin tocar la entidad).
            entry.edit_watch = pools.terrain.contains(handle) || pending_terrain.contains(handle) ||
                               (pools.mesh.contains(handle) &&
                                (entry.mesh == nullptr || runtimeMeshOf(w.wrap(handle)) != nullptr));
        }
        if (incremental) {
            edit_check_cursor = count > 0 ? (cursor + slice) % count : 0;
            edit_full_pass = false;
            edit_touched.clear();
        } else {
            // Simulando (o con sync_blocking) todo se mira: al volver a
            // edicion se empieza con una pasada completa.
            edit_full_pass = true;
        }

        prof::counter("Colliders", static_cast<double>(count));
        prof::counter("Colliders mirados en serie", static_cast<double>(serial));

        // Borradas, desactivadas o sin colliders.
        if (kept != entries.size()) {
            for (std::size_t i = 0; parallel_check && i < count; ++i) {
                if (sync_unchanged[i] == kQuickSame) sync_settled[i].entry->seen = sync_generation;
            }
            for (auto it = entries.begin(); it != entries.end();) {
                if (it->second.seen != sync_generation) {
                    destroyEntry(it->second);
                    it = entries.erase(it);
                    moving_dirty = true;
                    ++entries_epoch;
                } else {
                    ++it;
                }
            }
        }
        // Colliders de terreno que ya no hacen falta (entidad borrada, sin
        // colision, o volvio a lo que ya tenia): se cancelan; el job termina solo.
        for (auto it = pending_terrain.begin(); it != pending_terrain.end();) {
            if (it->second.seen != sync_generation) {
                it->second.build->cancel->cancelled.store(true, std::memory_order_release);
                it = pending_terrain.erase(it);
            } else {
                ++it;
            }
        }
        sync_blocking = false;
        if (overrides_dirty) rebuildLayerIncludes();
        syncVehicles(w);
    }

    // Antes de cada paso: los cinematicos van hacia su Transform y los
    // sensores de lo dinamico, hacia su cuerpo.
    void moveKinematics(float dt) {
        for (const auto& [handle, entry_ptr] : movingEntries()) {
            BodyEntry& entry = *entry_ptr;
            if (entry.type == BodyType::Kinematic) {
                for (const JPH::BodyID& id : {entry.solid, entry.sensor}) {
                    if (!id.IsInvalid()) {
                        bodies().MoveKinematic(id, JPH::RVec3(toJolt(entry.position)), toJolt(entry.rotation), dt);
                    }
                }
            } else if (entry.type == BodyType::Dynamic && !entry.sensor.IsInvalid()) {
                JPH::RVec3 position = JPH::RVec3(toJolt(entry.position));
                JPH::Quat rotation = toJolt(entry.rotation);
                if (!entry.solid.IsInvalid()) {
                    bodies().GetPositionAndRotation(entry.solid, position, rotation);
                }
                bodies().MoveKinematic(entry.sensor, position, rotation, dt);
            }
        }
    }

    // Tras cada paso: la pose fisica de los dinamicos (la anterior se guarda
    // para interpolar).
    void capturePoses() {
        for (const auto& [handle, entry_ptr] : movingEntries()) {
            BodyEntry& entry = *entry_ptr;
            if (entry.type != BodyType::Dynamic || entry.solid.IsInvalid()) continue;
            entry.previous_position = entry.current_position;
            entry.previous_rotation = entry.current_rotation;
            JPH::RVec3 p;
            JPH::Quat q;
            bodies().GetPositionAndRotation(entry.solid, p, q);
            entry.current_position = fromJolt(JPH::Vec3(p));
            entry.current_rotation = fromJolt(q.Normalized());
        }
    }

    // Los dinamicos escriben su Transform: entre la pose anterior y la
    // actual segun lo que falta para el siguiente paso (`alpha`, 0..1). Asi
    // se mueven suaves aunque se dibuje a mas FPS que la fisica.
    void writeBack(ecs::World& w, float alpha) {
        for (const auto& [handle, entry_ptr] : movingEntries()) {
            BodyEntry& entry = *entry_ptr;
            if (entry.type != BodyType::Dynamic || entry.solid.IsInvalid() || !w.valid(handle)) continue;
            const float t = entry.interpolate ? std::clamp(alpha, 0.0f, 1.0f) : 1.0f;
            const Vec3 position = core::lerp(entry.previous_position, entry.current_position, t);
            const Quat rotation = core::slerp(entry.previous_rotation, entry.current_rotation, t);
            if (nearlyEqual(entry.position, position, 1e-6f) && sameRotation(entry.rotation, rotation)) continue;
            entry.position = position;
            entry.rotation = rotation;
            ecs::Entity entity = w.wrap(handle);
            entity.setWorldMatrix(core::composeTrs(position, rotation, entry.scale));
            entry.matrix = entity.worldMatrix();
        }
        writeWheels(w);
    }

    // --- Contactos -> eventos ---

    PhysicsEvent eventFrom(const Pair& pair, PhysicsEventType type) const {
        PhysicsEvent e;
        e.type = type;
        e.a = world->wrap(pair.a);
        e.b = world->wrap(pair.b);
        e.point = pair.last.point;
        e.normal = pair.swapped ? -pair.last.normal : pair.last.normal;
        e.relative_velocity = pair.swapped ? -pair.last.relative_velocity : pair.last.relative_velocity;
        e.penetration = pair.last.penetration;
        e.contact_count = pair.last.count;
        e.step = steps;
        return e;
    }

    void emitExit(const Pair& pair) {
        if (world == nullptr) return;
        dispatch(eventFrom(pair, pair.trigger ? PhysicsEventType::TriggerExit : PhysicsEventType::CollisionExit));
    }

    // Cuerpo que existe, se puede mover y esta dormido.
    bool sleeping(std::uint32_t body) const {
        if (body_entities.count(body) == 0) return false;
        const JPH::BodyID id(body);
        JPH::BodyLockRead lock(system->GetBodyLockInterface(), id);
        return lock.Succeeded() && !lock.GetBody().IsStatic() && !lock.GetBody().IsActive();
    }

    void processContacts() {
        std::vector<RawContact> raw;
        {
            std::lock_guard lock(contacts_mutex);
            raw.swap(raw_contacts);
        }
        contact_points.clear();
        for (auto& [key, pair] : pairs) {
            pair.touched = false;
            pair.entered = false;
        }
        std::vector<std::uint64_t> order;  // Enter en el orden en que llegaron
        for (const RawContact& c : raw) {
            const std::uint64_t key = pairKey(c.body1, c.body2);
            if (c.kind == RawContact::Kind::Removed) {
                const auto it = pairs.find(key);
                if (it == pairs.end()) continue;
                // Jolt quita los contactos de un cuerpo que se duerme; Unity no
                // da Exit por dormirse (solo deja de dar Stay): la pareja se
                // conserva hasta que se separen de verdad o se borre.
                if (sleeping(c.body1) || sleeping(c.body2)) continue;
                it->second.subs.erase(c.sub_key);
                continue;  // el Exit se decide al final (puede volver a tocarse en el mismo paso)
            }
            if (contact_points.size() < 4096) {
                contact_points.push_back(ContactDebug{c.point, c.normal, c.sensor1 || c.sensor2});
            }
            auto it = pairs.find(key);
            if (it == pairs.end()) {
                // Solo cuerpos que siguen siendo nuestros.
                if (body_entities.count(c.body1) == 0 || body_entities.count(c.body2) == 0) continue;
                Pair pair;
                pair.trigger = c.sensor1 || c.sensor2;
                // En los triggers, `a` es el sensor.
                pair.swapped = pair.trigger && !c.sensor1;
                pair.a = pair.swapped ? c.entity2 : c.entity1;
                pair.b = pair.swapped ? c.entity1 : c.entity2;
                pair.body_a = pair.swapped ? c.body2 : c.body1;
                pair.body_b = pair.swapped ? c.body1 : c.body2;
                it = pairs.emplace(key, std::move(pair)).first;
                it->second.entered = true;
                order.push_back(key);
            }
            Pair& pair = it->second;
            // Normal de body1 a body2 tal como llega; eventFrom la orienta.
            RawContact oriented = c;
            if (c.body1 != (pair.swapped ? pair.body_b : pair.body_a)) {
                oriented.normal = -c.normal;
                oriented.relative_velocity = -c.relative_velocity;
            }
            pair.last = oriented;
            pair.subs.insert(c.sub_key);
            pair.touched = true;
        }

        // Los que se llevaron a otro sitio dormidos y en este paso ya no se tocan
        // se han separado (si siguen tocandose, Jolt lo acaba de decir: touched).
        if (!moved_asleep.empty()) {
            for (auto& [key, pair] : pairs) {
                if (!pair.touched && (moved_asleep.contains(pair.body_a) || moved_asleep.contains(pair.body_b))) {
                    pair.subs.clear();
                }
            }
            moved_asleep.clear();
        }

        for (const std::uint64_t key : order) {
            const auto it = pairs.find(key);
            if (it == pairs.end()) continue;
            dispatch(eventFrom(it->second,
                               it->second.trigger ? PhysicsEventType::TriggerEnter : PhysicsEventType::CollisionEnter));
        }
        for (auto it = pairs.begin(); it != pairs.end();) {
            Pair& pair = it->second;
            if (pair.subs.empty()) {
                emitExit(pair);
                it = pairs.erase(it);
                continue;
            }
            if (pair.touched && !pair.entered) {
                dispatch(eventFrom(pair, pair.trigger ? PhysicsEventType::TriggerStay : PhysicsEventType::CollisionStay));
            }
            ++it;
        }
    }

    // Linea central de cada rio (paso 1 m) con su firma y su caja: se rehace
    // solo si el rio cambia de forma (antes, en cada paso de la fisica).
    std::unordered_map<entt::entity, water::RiverLine> buoyancy_rivers;
    struct BuoyancyWater {
        const water::WaterBody* body;
        water::WaterSampler surface;
        const water::RiverLine* river_line;  // rio: la de buoyancy_rivers
    };
    std::vector<BuoyancyWater> buoyancy_waters;  // se reutiliza en cada paso
    // Flotacion (componente WaterBody): cada cuerpo dinamico que toca el agua
    // recibe el empuje de Jolt, con la altura, la normal y la corriente del
    // agua (la misma ola que se dibuja) bajo lo que ocupa: una barca se apoya
    // en varias olas y se mece, no sigue cada una. Y el agua pesa: la que se
    // mueve con el cuerpo (masa anadida) y su roce frenan los botes.
    void applyBuoyancy(ecs::World& w, float dt) {
        auto view = w.registry().view<water::WaterBody>();
        if (view.begin() == view.end()) {
            buoyancy_rivers.clear();
            return;
        }
        // Sin cuerpos dinamicos no hay nada que empujar: ni se mira el agua.
        const auto& moving = movingEntries();
        const bool any_dynamic = std::any_of(moving.begin(), moving.end(), [](const auto& item) {
            return item.second->type == BodyType::Dynamic && !item.second->solid.IsInvalid();
        });
        if (!any_dynamic) return;
        std::vector<BuoyancyWater>& waters = buoyancy_waters;
        waters.clear();
        const float time = water::waterTime();
        for (const entt::entity handle : view) {
            const ecs::Entity e = w.wrap(handle);
            const water::WaterBody& body = view.get<water::WaterBody>(handle);
            if (!body.buoyancy || !e.activeInHierarchy()) continue;
            const core::Mat4& matrix = e.worldMatrix();
            const water::RiverLine* river_line = nullptr;
            if (body.type == water::WaterType::River) {
                water::RiverLine& line = buoyancy_rivers[handle];
                if (line.samples.empty() || line.hash != water::riverHash(body, matrix)) line = water::riverLine(body, matrix);
                river_line = &line;
            }
            waters.push_back(BuoyancyWater{&body, water::WaterSampler(body, matrix, time, river_line), river_line});
        }
        // Rios que ya no estan (borrados o sin flotacion): fuera de la cache.
        if (buoyancy_rivers.size() > waters.size()) {
            for (auto it = buoyancy_rivers.begin(); it != buoyancy_rivers.end();) {
                const bool used = std::any_of(waters.begin(), waters.end(), [&](const BuoyancyWater& b) {
                    return b.river_line == &it->second;
                });
                it = used ? std::next(it) : buoyancy_rivers.erase(it);
            }
        }
        if (waters.empty()) return;
        JPH::BodyInterface& bodies = system->GetBodyInterface();
        for (const auto& [handle, entry_ptr] : moving) {
            const BodyEntry& entry = *entry_ptr;
            if (entry.type != BodyType::Dynamic || entry.solid.IsInvalid()) continue;
            JPH::AABox box;
            float sunk = 1.0f;  // parte de el que va bajo el agua en reposo
            {
                JPH::BodyLockRead lock(system->GetBodyLockInterface(), entry.solid);
                if (!lock.Succeeded()) continue;
                const JPH::Body& floater = lock.GetBody();
                box = floater.GetWorldSpaceBounds();
                // Lo ligero flota mas alto (una barca vacia no lleva la borda a ras
                // del agua); lo pesado, como siempre: a 7 decimas, sin hundirse.
                const float inverse_mass = floater.GetMotionProperties()->GetInverseMassUnchecked();
                const float weight = inverse_mass > 0.0f ? 1.0f / inverse_mass : 1e9f;
                sunk = std::clamp(weight / std::max(1000.0f * floater.GetShape()->GetVolume(), 1e-3f), 0.4f, 1.0f / 1.4f);
            }
            const JPH::Vec3 center = box.GetCenter();
            const float span = std::max(box.GetExtent().GetX(), box.GetExtent().GetZ());
            for (const BuoyancyWater& water_body : waters) {
                const Vec3 at{center.GetX(), center.GetY(), center.GetZ()};
                const auto surface_at = [&](const Vec3& p) { return water_body.surface.at(p); };
                water::WaterSample sample = surface_at(at);
                if (!sample.inside || box.mMin.GetY() >= sample.height + 0.5f) continue;
                // El agua bajo todo el cuerpo: su altura media y su cuesta.
                const bool waves = water_body.body->type == water::WaterType::Ocean || water_body.body->wave_height > 0.01f;
                if (span > 0.35f && waves) {
                    const float ex = std::max(box.GetExtent().GetX(), 0.35f) * 0.6f;
                    const float ez = std::max(box.GetExtent().GetZ(), 0.35f) * 0.6f;
                    const auto height_at = [&](float dx, float dz) {
                        const water::WaterSample s = surface_at(Vec3{at.x + dx, at.y, at.z + dz});
                        return s.inside ? s.height : sample.height;
                    };
                    const float east = height_at(ex, 0.0f);
                    const float west = height_at(-ex, 0.0f);
                    const float south = height_at(0.0f, ez);
                    const float north = height_at(0.0f, -ez);
                    sample.height = sample.height * 0.4f + (east + west + south + north) * 0.15f;
                    sample.normal = core::normalize(Vec3{(west - east) / (2.0f * ex), 1.0f, (north - south) / (2.0f * ez)});
                }
                if (box.mMin.GetY() >= sample.height) continue;
                const JPH::Vec3 before = bodies.GetLinearVelocity(entry.solid);
                bodies.ApplyBuoyancyImpulse(entry.solid, JPH::RVec3(center.GetX(), sample.height, center.GetZ()),
                                            toJolt(sample.normal), water_body.body->density / sunk,
                                            water_body.body->drag, water_body.body->drag * 0.5f,
                                            toJolt(sample.velocity), system->GetGravity(), dt);
                // Cuanto tiene dentro del agua (0..1).
                const float under = std::clamp((sample.height - box.mMin.GetY()) / std::max(box.GetSize().GetY(), 0.01f), 0.0f, 1.0f);
                JPH::Vec3 velocity = bodies.GetLinearVelocity(entry.solid);
                // Masa anadida: para subir o bajar tiene que mover tambien agua
                // (0,6 de la suya); con la gravedad, que se suma despues, en la cuenta.
                const float fall = system->GetGravity().GetY() * bodies.GetGravityFactor(entry.solid) * dt;
                float vertical = before.GetY() + (velocity.GetY() - before.GetY() + fall) / (1.0f + 0.6f * under) - fall;
                // Roce con el agua: baja y sube con ella, sin rebotar.
                // (lo ligero va menos hundido y el agua lo empuja mas: se frena lo mismo).
                const float light = 1.0f / (1.4f * sunk);
                const float rub = under * light * std::sqrt(light) * std::clamp(water_body.body->drag * 2.0f, 0.0f, 3.0f);
                vertical += (sample.velocity.y - vertical) * (1.0f - std::exp(-3.2f * rub * dt));
                velocity.SetY(vertical);
                if (water_body.river_line != nullptr) {
                    // La corriente se lleva lo que flota.
                    const float carried = 1.0f - std::exp(-0.4f * rub * dt);
                    velocity.SetX(velocity.GetX() + (sample.velocity.x - velocity.GetX()) * carried);
                    velocity.SetZ(velocity.GetZ() + (sample.velocity.z - velocity.GetZ()) * carried);
                }
                bodies.SetLinearVelocity(entry.solid, velocity);
                // Y el balanceo (no el giro sobre si mismo: el timon es cosa del juego).
                const JPH::Vec3 spin = bodies.GetAngularVelocity(entry.solid);
                const float keep = std::exp(-1.5f * rub * dt);
                bodies.SetAngularVelocity(entry.solid, JPH::Vec3(spin.GetX() * keep, spin.GetY(), spin.GetZ() * keep));
                break;
            }
        }
        waters.clear();  // (suelta las olas de este instante: su memoria se reutiliza)
    }

    void stepOnce(ecs::World& w) {
        const float dt = settings.fixed_step;
        {
            CR_PROFILE_SCOPE("Antes del paso");
            moveKinematics(dt);
            {
                CR_PROFILE_SCOPE("Personajes (paso)");
                stepCharacters(w, dt);
            }
            preStepCloths(w, dt);
            preStepSoftBodies(w);
            applyBuoyancy(w, dt);
            applyVehicleInputs(dt);
            joints.beforeStep(*system);  // limites de giro blandos (audiofis 2)
        }
        {
            CR_PROFILE_SCOPE("Jolt (Update)");
            system->Update(dt, std::max(settings.collision_steps, 1), temp_allocator.get(), job_system.get());
        }
        CR_PROFILE_SCOPE("Despues del paso");
        // Los impulsos de las constraints son del ultimo subpaso (dt / collision_steps).
        afterStepJoints(dt / static_cast<float>(std::max(settings.collision_steps, 1)));
        ++steps;
        simulated_time += static_cast<double>(dt);
        capturePoses();
        captureRagdolls();
        captureCloths();
        captureSoftBodies();
        processContacts();
        (void)w;
    }

    // --- Character Controller (CharacterVirtual de Jolt) ---
    // El personaje no es un cuerpo: se mueve con barridos de su capsula antes
    // de cada paso. Su "inner body" (cinematico, con la entidad en su
    // UserData) es lo que ven los rayos y los triggers; con lo solido solo
    // empuja a los dinamicos (los eventos de colision salen de los contactos
    // del propio personaje).
    struct CharacterTouch {
        entt::entity other = entt::null;
        bool touched = false;  // en este paso
        bool active = false;   // ya dio Enter
        Vec3 point{};
        Vec3 normal{};  // del personaje hacia el otro
        Vec3 velocity{};
    };
    struct CharacterEntry {
        JPH::Ref<JPH::CharacterVirtual> character;
        JPH::RefConst<JPH::Shape> standing;
        JPH::RefConst<JPH::Shape> crouched;
        std::uint64_t key = 0;
        int layer = 0;
        Vec3 position{};  // la de la entidad (la ultima leida o escrita)
        Vec3 previous_position{}, current_position{};
        float previous_yaw = 0.0f, current_yaw = 0.0f;
        bool yaw_driven = false;  // hay que escribir el giro
        Vec3 scale{1.0f, 1.0f, 1.0f};
        // Entrada
        Vec3 input{};
        bool run = false;
        bool crouch_wanted = false;
        bool crouching = false;
        bool jump_held = false;
        float jump_buffer = 0.0f;  // s que sigue pedido un salto
        float jump_height = -1.0f;
        float since_grounded = 0.0f;
        int jumps_used = 0;
        Vec3 move_velocity{};      // horizontal, relativa al suelo
        Vec3 manual_velocity{};    // modo Manual
        Vec3 pending_velocity{};   // addCharacterVelocity
        Vec3 velocity{};           // la real del ultimo paso
        std::uint32_t flags = 0;
        std::unordered_map<std::uint32_t, CharacterTouch> touches;  // por cuerpo
        std::uint64_t seen = 0;
    };
    std::unordered_map<entt::entity, CharacterEntry> characters;
    std::unordered_set<std::uint32_t> inner_bodies;  // se leen desde los hilos de Jolt (solo cambian fuera)
    JPH::CharacterVsCharacterCollisionSimple character_vs_character;

    class CharacterListener final : public JPH::CharacterContactListener {
    public:
        explicit CharacterListener(Impl& impl) : impl_(impl) {}
        void OnContactAdded(const JPH::CharacterVirtual* character, const JPH::BodyID& body, const JPH::SubShapeID&,
                            JPH::RVec3Arg position, JPH::Vec3Arg normal, JPH::CharacterContactSettings& settings) override {
            touch(character, body, position, normal, settings);
        }
        void OnContactPersisted(const JPH::CharacterVirtual* character, const JPH::BodyID& body, const JPH::SubShapeID&,
                                JPH::RVec3Arg position, JPH::Vec3Arg normal, JPH::CharacterContactSettings& settings) override {
            touch(character, body, position, normal, settings);
        }
        void OnCharacterContactAdded(const JPH::CharacterVirtual* character, const JPH::CharacterVirtual* other,
                                     const JPH::SubShapeID&, JPH::RVec3Arg position, JPH::Vec3Arg normal,
                                     JPH::CharacterContactSettings&) override {
            touchCharacter(character, other, position, normal);
        }
        void OnCharacterContactPersisted(const JPH::CharacterVirtual* character, const JPH::CharacterVirtual* other,
                                         const JPH::SubShapeID&, JPH::RVec3Arg position, JPH::Vec3Arg normal,
                                         JPH::CharacterContactSettings&) override {
            touchCharacter(character, other, position, normal);
        }

    private:
        CharacterEntry* entryOf(const JPH::CharacterVirtual* character) const {
            const auto it = impl_.characters.find(userDataToEntity(character->GetUserData()));
            return it != impl_.characters.end() ? &it->second : nullptr;
        }
        static void store(CharacterTouch& t, entt::entity other, JPH::RVec3Arg position, JPH::Vec3Arg normal) {
            t.other = other;
            t.touched = true;
            t.point = fromJolt(JPH::Vec3(position));
            t.normal = -fromJolt(normal);  // Jolt: hacia el personaje
        }
        void touch(const JPH::CharacterVirtual* character, const JPH::BodyID& body, JPH::RVec3Arg position,
                   JPH::Vec3Arg normal, JPH::CharacterContactSettings& settings) {
            CharacterEntry* entry = entryOf(character);
            if (entry == nullptr) return;
            ecs::World* w = impl_.world;
            const entt::entity self = userDataToEntity(character->GetUserData());
            const CharacterController* cc =
                w != nullptr && w->valid(self) ? w->registry().try_get<CharacterController>(self) : nullptr;
            settings.mCanReceiveImpulses = cc == nullptr || cc->push_rigidbodies;
            const auto it = impl_.body_entities.find(body.GetIndexAndSequenceNumber());
            if (it == impl_.body_entities.end()) return;  // geometria sin entidad
            store(entry->touches[body.GetIndexAndSequenceNumber()], it->second, position, normal);
        }
        void touchCharacter(const JPH::CharacterVirtual* character, const JPH::CharacterVirtual* other,
                            JPH::RVec3Arg position, JPH::Vec3Arg normal) {
            CharacterEntry* entry = entryOf(character);
            if (entry == nullptr || other->GetInnerBodyID().IsInvalid()) return;
            store(entry->touches[other->GetInnerBodyID().GetIndexAndSequenceNumber()],
                  userDataToEntity(other->GetUserData()), position, normal);
        }
        Impl& impl_;
    };
    CharacterListener character_listener{*this};

    // Filtro de cuerpos del personaje: ni triggers ni lo de su propia entidad.
    class CharacterBodyFilter final : public JPH::BodyFilter {
    public:
        CharacterBodyFilter(std::uint64_t own, const Impl& impl) : own_(own), impl_(impl) {}
        bool ShouldCollideLocked(const JPH::Body& body) const override {
            return !body.IsSensor() && body.GetUserData() != own_ && !impl_.ragdollOf(body.GetUserData(), own_) &&
                   !impl_.ragdoll_bodies.contains(body.GetID().GetIndexAndSequenceNumber()) &&
                   !impl_.pairIgnored(body.GetUserData(), own_);
        }

    private:
        std::uint64_t own_;
        const Impl& impl_;
    };

    static float yawOf(const Quat& q) {
        // Giro alrededor de Y del -Z local (el "delante" del motor).
        return std::atan2(2.0f * (q.x * q.z + q.w * q.y), 1.0f - 2.0f * (q.x * q.x + q.y * q.y));
    }
    static Quat yawRotation(float yaw) {
        return Quat{0.0f, std::sin(yaw * 0.5f), 0.0f, std::cos(yaw * 0.5f)};
    }

    static std::uint64_t characterKey(const CharacterController& cc, const Vec3& scale, int layer) {
        Signature s;
        for (const float f : {cc.height, cc.radius, cc.center.x, cc.center.y, cc.center.z, cc.crouch_height, cc.skin_width,
                              static_cast<float>(layer)}) {
            s.push_back(f);
        }
        // La escala sale de descomponer la matriz (con ruido al girar): redondeada.
        for (const float f : {scale.x, scale.y, scale.z}) s.push_back(std::round(f * 1000.0f));
        return s.hash;
    }

    // Capsula (con su centro) a la escala de la entidad; agachada, con los pies en el mismo sitio.
    static JPH::RefConst<JPH::Shape> characterShape(const CharacterController& cc, const Vec3& scale, bool crouched) {
        const float radial = std::max(std::abs(scale.x), std::abs(scale.z));
        const float radius = std::max(cc.radius * radial, 0.01f);
        const float full = std::max(cc.height * std::abs(scale.y), 2.0f * radius + 0.01f);
        const float height = crouched ? std::clamp(cc.crouch_height * std::abs(scale.y), 2.0f * radius + 0.01f, full) : full;
        Vec3 center{cc.center.x * scale.x, cc.center.y * scale.y, cc.center.z * scale.z};
        center.y -= (full - height) * 0.5f;
        const float half_cylinder = std::max(height * 0.5f - radius, 0.005f);
        JPH::RefConst<JPH::Shape> capsule = new JPH::CapsuleShape(half_cylinder, radius);
        return JPH::RotatedTranslatedShapeSettings(toJolt(center), JPH::Quat::sIdentity(), capsule).Create().Get();
    }

    void destroyCharacter(entt::entity handle, CharacterEntry& c) {
        if (!c.character) return;
        const JPH::BodyID inner = c.character->GetInnerBodyID();
        if (!inner.IsInvalid()) {
            const std::uint32_t key = inner.GetIndexAndSequenceNumber();
            body_entities.erase(key);
            inner_bodies.erase(key);
            for (auto it = pairs.begin(); it != pairs.end();) {
                if (it->second.body_a == key || it->second.body_b == key) {
                    emitExit(it->second);
                    it = pairs.erase(it);
                } else {
                    ++it;
                }
            }
        }
        for (auto& [body, t] : c.touches) {
            if (t.active) dispatchTouch(handle, t, PhysicsEventType::CollisionExit);
        }
        c.touches.clear();
        character_vs_character.Remove(c.character);
        c.character = nullptr;  // el destructor quita el inner body
    }

    void createCharacter(ecs::World& w, entt::entity handle, const CharacterController& cc, CharacterEntry& c) {
        const ecs::Entity e = w.wrap(handle);
        Vec3 position{}, scale{};
        Quat rotation{};
        ecs::decomposeMatrix(e.worldMatrix(), position, rotation, scale);
        c.scale = scale;
        c.layer = layerOf(e);
        c.key = characterKey(cc, scale, c.layer);
        c.standing = characterShape(cc, scale, false);
        c.crouched = characterShape(cc, scale, true);
        c.crouching = false;
        c.position = c.previous_position = c.current_position = position;
        c.previous_yaw = c.current_yaw = yawOf(core::normalize(rotation));

        JPH::Ref<JPH::CharacterVirtualSettings> s = new JPH::CharacterVirtualSettings;
        s->mShape = c.standing;
        s->mInnerBodyShape = c.standing;
        s->mInnerBodyLayer = objectLayer(c.layer, true);
        s->mMaxSlopeAngle = core::radians(std::clamp(cc.slope_limit, 0.0f, 89.0f));
        s->mMass = std::max(cc.mass, 1.0f);
        s->mMaxStrength = cc.push_rigidbodies ? std::max(cc.push_strength, 0.0f) : 0.0f;
        s->mCharacterPadding = std::clamp(cc.skin_width, 0.001f, 0.2f);
        s->mBackFaceMode = JPH::EBackFaceMode::CollideWithBackFaces;
        s->mEnhancedInternalEdgeRemoval = true;
        // Solo lo que esta por debajo del centro de la semiesfera de abajo sostiene.
        const float radial = std::max(std::abs(scale.x), std::abs(scale.z));
        const float feet = cc.center.y * scale.y - std::max(cc.height * std::abs(scale.y), 0.0f) * 0.5f;
        s->mSupportingVolume = JPH::Plane(JPH::Vec3::sAxisY(), -(feet + cc.radius * radial));
        c.character = new JPH::CharacterVirtual(s, JPH::RVec3(toJolt(position)), JPH::Quat::sIdentity(),
                                                entityToUserData(handle), system.get());
        c.character->SetListener(&character_listener);
        c.character->SetCharacterVsCharacterCollision(&character_vs_character);
        character_vs_character.Add(c.character);
        const JPH::BodyID inner = c.character->GetInnerBodyID();
        if (!inner.IsInvalid()) {
            body_entities[inner.GetIndexAndSequenceNumber()] = handle;
            inner_bodies.insert(inner.GetIndexAndSequenceNumber());
            // Que lo detecten los triggers quietos.
            JPH::BodyLockWrite lock(system->GetBodyLockInterface(), inner);
            if (lock.Succeeded()) lock.GetBody().SetCollideKinematicVsNonDynamic(true);
        }
        refreshCharacterContacts(c, handle);
    }

    void refreshCharacterContacts(CharacterEntry& c, entt::entity handle) {
        const JPH::ObjectLayer layer = objectLayer(c.layer, true);
        const CharacterBodyFilter filter(entityToUserData(handle), *this);
        c.character->RefreshContacts(system->GetDefaultBroadPhaseLayerFilter(layer), system->GetDefaultLayerFilter(layer),
                                     filter, {}, *temp_allocator);
    }

    void syncCharacters(ecs::World& w, bool simulate) {
        auto& registry = w.registry();
        ++character_generation;
        if (simulate) {
            for (const entt::entity h : registry.view<CharacterController>()) {
                const ecs::Entity e = w.wrap(h);
                if (!e.activeInHierarchy()) continue;
                if (ragdolls.contains(h)) continue;  // cayendo como ragdoll: sin capsula
                const CharacterController& cc = registry.get<CharacterController>(h);
                const core::Mat4& m = e.worldMatrix();
                Vec3 position{}, scale{};
                Quat rotation{};
                ecs::decomposeMatrix(m, position, rotation, scale);
                CharacterEntry& c = characters[h];
                c.seen = character_generation;
                if (!c.character || c.key != characterKey(cc, scale, layerOf(e))) {
                    destroyCharacter(h, c);
                    createCharacter(w, h, cc, c);
                    continue;
                }
                // Movido desde fuera (script, editor): teletransporte.
                if (!nearlyEqual(c.position, position, 1e-4f)) {
                    c.character->SetPosition(JPH::RVec3(toJolt(position)));
                    c.position = c.previous_position = c.current_position = position;
                    refreshCharacterContacts(c, h);
                }
                if (!c.yaw_driven) c.previous_yaw = c.current_yaw = yawOf(core::normalize(rotation));
                c.character->SetMaxSlopeAngle(core::radians(std::clamp(cc.slope_limit, 0.0f, 89.0f)));
                c.character->SetMass(std::max(cc.mass, 1.0f));
                c.character->SetMaxStrength(cc.push_rigidbodies ? std::max(cc.push_strength, 0.0f) : 0.0f);
            }
        }
        for (auto it = characters.begin(); it != characters.end();) {
            if (it->second.seen != character_generation) {
                destroyCharacter(it->first, it->second);
                it = characters.erase(it);
            } else {
                ++it;
            }
        }
    }
    std::uint64_t character_generation = 0;

    // Lo que toca ahora (las banderas de Unity) a partir de sus contactos.
    static std::uint32_t contactFlags(const JPH::CharacterVirtual& ch, float slope_cos) {
        std::uint32_t flags = 0;
        for (const JPH::CharacterVirtual::Contact& k : ch.GetActiveContacts()) {
            if (k.mIsSensorB || (!k.mHadCollision && k.mDistance > ch.GetCharacterPadding() * 2.0f)) continue;
            const float y = k.mContactNormal.GetY();  // hacia el personaje
            if (y >= std::min(slope_cos, 0.7f) - 1e-3f) {
                flags |= PhysicsSystem::kCollidedBelow;
            } else if (y < -0.5f) {
                flags |= PhysicsSystem::kCollidedAbove;
            } else {
                flags |= PhysicsSystem::kCollidedSides;
            }
        }
        return flags;
    }

    // Un movimiento del personaje: velocidad durante dt, con escalones y pegado al suelo.
    void advanceCharacter(CharacterEntry& c, entt::entity handle, const CharacterController& cc, const Vec3& velocity,
                          float dt, const JPH::Vec3& gravity, bool stick) {
        JPH::CharacterVirtual& ch = *c.character;
        ch.SetLinearVelocity(toJolt(velocity));
        JPH::CharacterVirtual::ExtendedUpdateSettings update;
        update.mStickToFloorStepDown = stick ? JPH::Vec3(0.0f, -std::max(cc.step_offset, 0.25f), 0.0f) : JPH::Vec3::sZero();
        update.mWalkStairsStepUp = JPH::Vec3(0.0f, std::max(cc.step_offset * std::abs(c.scale.y), 0.0f), 0.0f);
        const JPH::ObjectLayer layer = objectLayer(c.layer, true);
        const CharacterBodyFilter filter(entityToUserData(handle), *this);
        ch.ExtendedUpdate(dt, gravity, update, system->GetDefaultBroadPhaseLayerFilter(layer),
                          system->GetDefaultLayerFilter(layer), filter, {}, *temp_allocator);
        c.flags = contactFlags(ch, std::cos(core::radians(std::clamp(cc.slope_limit, 0.0f, 89.0f))));
    }

    void tryCrouch(CharacterEntry& c, entt::entity handle, bool want) {
        if (want == c.crouching) return;
        const JPH::ObjectLayer layer = objectLayer(c.layer, true);
        const CharacterBodyFilter filter(entityToUserData(handle), *this);
        // Levantarse solo si cabe de pie.
        if (c.character->SetShape(want ? c.crouched.GetPtr() : c.standing.GetPtr(), 1.5f * c.character->GetCharacterPadding(),
                                  system->GetDefaultBroadPhaseLayerFilter(layer), system->GetDefaultLayerFilter(layer),
                                  filter, {}, *temp_allocator)) {
            c.character->SetInnerBodyShape(want ? c.crouched.GetPtr() : c.standing.GetPtr());
            c.crouching = want;
        }
    }

    static Vec3 moveTowards(const Vec3& from, const Vec3& to, float max_delta) {
        const Vec3 d = to - from;
        const float len = core::length(d);
        return len <= max_delta || len < 1e-6f ? to : from + d * (max_delta / len);
    }

    void stepCharacters(ecs::World& w, float dt) {
        if (characters.empty()) return;
        auto& registry = w.registry();
        for (auto& [h, c] : characters) {
            if (!c.character || !registry.valid(h)) continue;
            const CharacterController* ccp = registry.try_get<CharacterController>(h);
            if (ccp == nullptr) continue;
            const CharacterController& cc = *ccp;
            JPH::CharacterVirtual& ch = *c.character;
            const JPH::Vec3 up = JPH::Vec3::sAxisY();
            const Vec3 before = fromJolt(JPH::Vec3(ch.GetPosition()));
            c.previous_position = c.current_position;
            c.previous_yaw = c.current_yaw;

            if (cc.movement == CharacterMovement::Manual) {
                const Vec3 v = c.manual_velocity + c.pending_velocity;
                c.pending_velocity = Vec3{};
                advanceCharacter(c, h, cc, v, dt, system->GetGravity(), false);
            } else {
                const JPH::Vec3 gravity = system->GetGravity() * cc.gravity_scale;
                tryCrouch(c, h, c.crouch_wanted);
                ch.UpdateGroundVelocity();
                const bool grounded = ch.GetGroundState() == JPH::CharacterBase::EGroundState::OnGround;
                const JPH::Vec3 ground_velocity = ch.GetGroundVelocity();
                const float vertical = ch.GetLinearVelocity().Dot(up);
                const bool settling = vertical - ground_velocity.Dot(up) < 0.1f;
                c.since_grounded = grounded ? 0.0f : c.since_grounded + dt;
                if (grounded && settling) c.jumps_used = 0;

                // Horizontal: hacia la velocidad pedida con aceleracion (menos en el aire).
                Vec3 input{c.input.x, 0.0f, c.input.z};
                const float amount = core::length(input);
                if (amount > 1.0f) input = input * (1.0f / amount);
                const float speed = c.crouching ? cc.crouch_speed : (c.run ? cc.run_speed : cc.walk_speed);
                const Vec3 desired = input * speed;
                const float control = grounded ? 1.0f : std::clamp(cc.air_control, 0.0f, 1.0f);
                if (cc.acceleration <= 0.0f) {
                    c.move_velocity = grounded ? desired : core::lerp(c.move_velocity, desired, control);
                } else {
                    c.move_velocity = moveTowards(c.move_velocity, desired, cc.acceleration * control * dt);
                }
                c.move_velocity = c.move_velocity + Vec3{c.pending_velocity.x, 0.0f, c.pending_velocity.z};

                JPH::Vec3 v = grounded && settling ? ground_velocity : up * vertical;
                v += JPH::Vec3(0.0f, c.pending_velocity.y, 0.0f);
                c.pending_velocity = Vec3{};
                // Salto (pedido hace poco, en el suelo, en tiempo coyote o saltos que quedan).
                if (c.jump_buffer > 0.0f) {
                    const bool from_ground = (grounded || c.since_grounded <= cc.coyote_time) && c.jumps_used == 0;
                    const bool in_air = !from_ground && c.jumps_used > 0 && c.jumps_used < std::max(cc.max_jumps, 1);
                    const bool first_in_air = !from_ground && c.jumps_used == 0 && cc.max_jumps > 1;  // cayendo sin saltar
                    if (cc.max_jumps > 0 && (from_ground || in_air || first_in_air)) {
                        const float h = c.jump_height >= 0.0f ? c.jump_height : cc.jump_height;
                        const float g = std::max(gravity.Length(), 1e-3f);
                        const float base = from_ground && grounded ? ground_velocity.Dot(up) : 0.0f;
                        v = v - up * v.Dot(up) + up * (std::sqrt(2.0f * g * std::max(h, 0.0f)) + base);
                        c.jumps_used = first_in_air ? 2 : c.jumps_used + 1;
                        c.jump_buffer = 0.0f;
                        c.since_grounded = cc.coyote_time + 1.0f;
                    } else {
                        c.jump_buffer -= dt;
                    }
                }
                v += toJolt(c.move_velocity) + gravity * dt;
                const bool jumping = v.Dot(up) - ground_velocity.Dot(up) > 0.5f;
                advanceCharacter(c, h, cc, fromJolt(v), dt, gravity, cc.stick_to_floor && !jumping);
                // Contra el techo: no sigue subiendo.
                const float moved_up = (fromJolt(JPH::Vec3(ch.GetPosition())) - before).y / dt;
                if ((c.flags & PhysicsSystem::kCollidedAbove) != 0 && v.GetY() > 0.0f && moved_up < v.GetY()) {
                    ch.SetLinearVelocity(ch.GetLinearVelocity() - up * (ch.GetLinearVelocity().GetY() - std::max(moved_up, 0.0f)));
                }
                // Mirar hacia donde anda.
                if (cc.rotate_to_movement && core::length(c.move_velocity) > 0.2f && amount > 0.05f) {
                    const float target = std::atan2(-c.move_velocity.x, -c.move_velocity.z);
                    float delta = std::remainder(target - c.current_yaw, 2.0f * core::kPi);
                    const float max_turn = core::radians(std::max(cc.rotation_speed, 0.0f)) * dt;
                    delta = std::clamp(delta, -max_turn, max_turn);
                    c.current_yaw = std::remainder(c.current_yaw + delta, 2.0f * core::kPi);
                    c.yaw_driven = true;
                }
            }
            c.current_position = fromJolt(JPH::Vec3(ch.GetPosition()));
            c.velocity = (c.current_position - before) * (1.0f / dt);
        }
        processCharacterTouches();
    }

    void dispatchTouch(entt::entity self, const CharacterTouch& t, PhysicsEventType type) {
        if (world == nullptr) return;
        PhysicsEvent e;
        e.type = type;
        e.a = world->wrap(self);
        e.b = world->wrap(t.other);
        e.point = t.point;
        e.normal = t.normal;
        e.relative_velocity = t.velocity;
        e.contact_count = 1;
        e.step = steps;
        dispatch(e);
    }

    // Toques de este paso -> Enter / Stay / Exit (por cuerpo tocado).
    void processCharacterTouches() {
        for (auto& [h, c] : characters) {
            for (auto it = c.touches.begin(); it != c.touches.end();) {
                CharacterTouch& t = it->second;
                const bool gone = !body_entities.contains(it->first);
                if (t.touched && !gone) {
                    t.velocity = -c.velocity;
                    dispatchTouch(h, t, t.active ? PhysicsEventType::CollisionStay : PhysicsEventType::CollisionEnter);
                    t.active = true;
                    t.touched = false;
                    ++it;
                    continue;
                }
                if (t.active) dispatchTouch(h, t, PhysicsEventType::CollisionExit);
                it = c.touches.erase(it);
            }
        }
    }

    // Transform suave entre pasos, como los dinamicos.
    void writeCharacters(ecs::World& w, float alpha) {
        const float t = std::clamp(alpha, 0.0f, 1.0f);
        for (auto& [h, c] : characters) {
            if (!c.character || !w.valid(h)) continue;
            const Vec3 position = core::lerp(c.previous_position, c.current_position, t);
            ecs::Entity e = w.wrap(h);
            if (c.yaw_driven) {
                const float d = std::remainder(c.current_yaw - c.previous_yaw, 2.0f * core::kPi);
                Vec3 p{}, scale{};
                Quat r{};
                ecs::decomposeMatrix(e.worldMatrix(), p, r, scale);
                e.setWorldMatrix(core::composeTrs(position, yawRotation(c.previous_yaw + d * t), scale));
            } else {
                // Quieto: la misma posicion no se reescribe (marcaria sucia toda
                // su jerarquia cada paso).
                const Vec3 now = e.worldPosition();
                if (position.x != now.x || position.y != now.y || position.z != now.z) e.setWorldPosition(position);
            }
            c.position = e.worldPosition();
        }
    }

    // --- Consultas ---

    void recordQuery(const QueryDebug& q) const {
        if (!record_queries) return;
        if (queries.size() >= 256) queries.erase(queries.begin());
        queries.push_back(q);
    }

    void ignoreIds(const QueryFilter& filter, JPH::BodyID& a, JPH::BodyID& b) const {
        if (const BodyEntry* entry = entryOf(filter.ignore)) {
            a = entry->solid;
            b = entry->sensor;
        } else if (filter.ignore.valid()) {
            const auto it = characters.find(filter.ignore.handle());
            if (it != characters.end() && it->second.character) a = it->second.character->GetInnerBodyID();
        }
    }

    RaycastHit hitFrom(const JPH::BodyID& id, const JPH::SubShapeID& sub, const Vec3& origin, const Vec3& direction,
                       float distance) const {
        RaycastHit hit;
        hit.entity = entityOfBody(id);
        hit.distance = distance;
        hit.point = origin + direction * distance;
        hit.normal = -direction;
        JPH::BodyLockRead lock(system->GetBodyLockInterface(), id);
        if (lock.Succeeded()) {
            const JPH::Body& body = lock.GetBody();
            if (distance > 0.0f) {
                hit.normal = fromJolt(body.GetWorldSpaceSurfaceNormal(sub, JPH::RVec3(toJolt(hit.point))));
            }
            hit.trigger = body.IsSensor();
            hit.layer = body.GetObjectLayer() & 31;
        }
        return hit;
    }

    // Barrido de una forma convexa (boxCast, capsuleCast, sphereCastAll...):
    // el primer impacto (all = false) o uno por cuerpo del mas cercano al mas
    // lejano. Mismos filtros (capas, triggers, ignorar) que sphereCast.
    std::vector<RaycastHit> castShape(const JPH::Shape& shape, const JPH::RMat44& start, const Vec3& dir,
                                      float max_distance, const QueryFilter& filter, bool all) const {
        std::vector<RaycastHit> result;
        const JPH::RShapeCast cast(&shape, JPH::Vec3::sReplicate(1.0f), start, toJolt(dir * max_distance));
        JPH::ShapeCastSettings settings;
        settings.mBackFaceModeTriangles = JPH::EBackFaceMode::CollideWithBackFaces;
        settings.mBackFaceModeConvex = JPH::EBackFaceMode::CollideWithBackFaces;
        JPH::BodyID ignore_a, ignore_b;
        ignoreIds(filter, ignore_a, ignore_b);
        const MaskLayerFilter layers(filter.layer_mask);
        const QueryBodyFilter body_filter(hitTriggers(filter), ignore_a, ignore_b);
        std::vector<JPH::ShapeCastResult> raw;
        if (all) {
            JPH::AllHitCollisionCollector<JPH::CastShapeCollector> collector;
            system->GetNarrowPhaseQuery().CastShape(cast, settings, JPH::RVec3::sZero(), collector, {}, layers, body_filter);
            collector.Sort();
            raw.assign(collector.mHits.begin(), collector.mHits.end());
        } else {
            JPH::ClosestHitCollisionCollector<JPH::CastShapeCollector> collector;
            system->GetNarrowPhaseQuery().CastShape(cast, settings, JPH::RVec3::sZero(), collector, {}, layers, body_filter);
            if (collector.HadHit()) raw.push_back(collector.mHit);
        }
        std::unordered_set<std::uint32_t> seen;  // un impacto por cuerpo (el mas cercano)
        for (const JPH::ShapeCastResult& r : raw) {
            if (!seen.insert(r.mBodyID2.GetIndexAndSequenceNumber()).second) continue;
            RaycastHit hit;
            hit.entity = entityOfBody(r.mBodyID2);
            hit.distance = r.mFraction * max_distance;
            hit.point = fromJolt(JPH::Vec3(r.mContactPointOn2));
            const JPH::Vec3 axis = r.mPenetrationAxis;
            hit.normal = axis.LengthSq() > 1e-12f ? fromJolt(-axis.Normalized()) : -dir;
            JPH::BodyLockRead lock(system->GetBodyLockInterface(), r.mBodyID2);
            if (lock.Succeeded()) {
                hit.trigger = lock.GetBody().IsSensor();
                hit.layer = lock.GetBody().GetObjectLayer() & 31;
            }
            result.push_back(hit);
        }
        return result;
    }

    // Entidades cuyos cuerpos solapan una forma (overlapCapsule...).
    std::vector<ecs::Entity> overlapShape(const JPH::Shape& shape, const JPH::RMat44& transform,
                                          const QueryFilter& filter) const {
        std::vector<ecs::Entity> result;
        JPH::BodyID ignore_a, ignore_b;
        ignoreIds(filter, ignore_a, ignore_b);
        const MaskLayerFilter layers(filter.layer_mask);
        const QueryBodyFilter body_filter(hitTriggers(filter), ignore_a, ignore_b);
        JPH::CollideShapeSettings settings;
        settings.mBackFaceMode = JPH::EBackFaceMode::CollideWithBackFaces;
        JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> collector;
        system->GetNarrowPhaseQuery().CollideShape(&shape, JPH::Vec3::sReplicate(1.0f), transform, settings,
                                                   JPH::RVec3::sZero(), collector, {}, layers, body_filter);
        std::unordered_set<std::uint32_t> seen;
        for (const JPH::CollideShapeResult& r : collector.mHits) {
            const ecs::Entity e = entityOfBody(r.mBodyID2);
            if (e.valid() && seen.insert(static_cast<std::uint32_t>(entt::to_integral(e.handle()))).second) {
                result.push_back(e);
            }
        }
        return result;
    }

    // Gizmo de un barrido: la linea del recorrido y la forma donde acaba
    // (con los tipos de QueryDebug de siempre: el editor ya los dibuja).
    void recordCast(const Vec3& origin, const Vec3& dir, float max_distance, const std::vector<RaycastHit>& hits,
                    const QueryDebug& shape_at_end, const QueryFilter& filter) const {
        if (!filter.record || !record_queries) return;
        QueryDebug ray;
        ray.kind = QueryDebug::Kind::Ray;
        ray.origin = origin;
        ray.end = origin + dir * (hits.empty() ? max_distance : hits.front().distance);
        ray.hit = !hits.empty();
        ray.hits = static_cast<int>(hits.size());
        if (!hits.empty()) {
            ray.hit_point = hits.front().point;
            ray.hit_normal = hits.front().normal;
        }
        recordQuery(ray);
        QueryDebug end = shape_at_end;
        end.origin = end.origin + (ray.end - origin);
        end.end = end.origin;
        end.hit = ray.hit;
        recordQuery(end);
    }
};

namespace {
// Capsula de Unity (dos centros de semiesfera y radio) a una forma de Jolt
// (eje Y) y su giro; con los dos puntos casi iguales, una esfera.
JPH::Ref<JPH::Shape> capsuleShape(const Vec3& point1, const Vec3& point2, float radius, JPH::Quat& rotation) {
    const Vec3 axis = point2 - point1;
    const float length = core::length(axis);
    rotation = JPH::Quat::sIdentity();
    if (length < 1e-5f) return new JPH::SphereShape(radius);
    rotation = JPH::Quat::sFromTo(JPH::Vec3::sAxisY(), toJolt(axis * (1.0f / length)));
    return new JPH::CapsuleShape(length * 0.5f, radius);
}
}  // namespace

// -----------------------------------------------------------------------------
// PhysicsSystem
// -----------------------------------------------------------------------------

PhysicsSystem::PhysicsSystem() : impl_(std::make_unique<Impl>()) {
    ensureJolt();
    registerPhysicsComponents();
}

PhysicsSystem::~PhysicsSystem() {
    stop();
}

void PhysicsSystem::setSettings(const PhysicsSettings& settings) {
    impl_->settings = settings;
    impl_->applySettings();
}

const PhysicsSettings& PhysicsSystem::settings() const {
    return impl_->settings;
}

void PhysicsSystem::setMeshProvider(MeshProvider provider) {
    impl_->mesh_provider = std::move(provider);
}

void PhysicsSystem::setMeshPeek(MeshProvider peek) {
    impl_->mesh_peek = std::move(peek);
}

void PhysicsSystem::setTerrainProvider(TerrainProvider provider) {
    impl_->terrain_provider = std::move(provider);
}

void PhysicsSystem::setAssetManager(assets::AssetManager* manager) {
    impl_->asset_manager = manager;
    impl_->destruction->setAssetManager(manager);
}

const asset::ModelData* PhysicsSystem::modelData(ecs::Entity entity) const {
    return entity.valid() ? impl_->meshOf(entity) : nullptr;
}

DestructionSystem& PhysicsSystem::destruction() {
    return *impl_->destruction;
}

void PhysicsSystem::start(ecs::World& world) {
    stop();
    Impl& d = *impl_;
    d.world = &world;
    d.temp_allocator = std::make_unique<JPH::TempAllocatorImplWithMallocFallback>(32 * 1024 * 1024);
    const unsigned hardware = std::max(2u, std::thread::hardware_concurrency());
    const int threads = d.settings.worker_threads > 0 ? static_cast<int>(d.settings.worker_threads)
                                                      : static_cast<int>(std::min(hardware - 1, 8u));
    d.job_system = std::make_unique<JPH::JobSystemThreadPool>(JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers, threads);
    d.system = std::make_unique<JPH::PhysicsSystem>();
    const JPH::uint max_bodies = std::max<JPH::uint>(d.settings.max_bodies, 16);
    d.system->Init(max_bodies, 0, max_bodies, max_bodies, d.broadphase_layers, d.object_vs_broadphase,
                   d.layer_filter);
    d.system->SetContactListener(&d.listener);
    d.applySettings();
    d.accumulator = 0.0f;
    d.steps = 0;
    d.simulated_time = 0.0;
    d.dropped_time = 0.0f;
    d.events.clear();
    d.contact_points.clear();
    d.pairs.clear();
    d.moved_asleep.clear();
    d.warned.clear();
    // La primera sincronizacion crea todo al momento (como siempre): nada cae
    // por un suelo que aun se esta haciendo en otro hilo.
    d.sync_blocking = true;
    for (auto& [key, mesh] : d.static_meshes) {
        mesh.body = JPH::BodyID();
        d.createStaticBody(mesh);
    }
}

void PhysicsSystem::stop() {
    Impl& d = *impl_;
    if (!d.system) return;
    for (auto& [handle, ragdoll] : d.ragdolls) d.destroyRagdoll(ragdoll, 0.0f);
    d.ragdolls.clear();
    for (auto& [handle, cloth] : d.cloths) d.destroyCloth(cloth);
    d.cloths.clear();
    for (auto& [handle, soft] : d.soft_bodies) d.destroySoftBody(soft);
    d.soft_bodies.clear();
    for (auto& [handle, vehicle] : d.vehicles) d.removeVehicle(vehicle);
    d.vehicles.clear();
    d.joints.clear(d.system.get());  // las constraints antes que sus cuerpos
    d.destruction->reset();
    d.pairs.clear();  // sin eventos Exit al parar
    for (auto& [handle, character] : d.characters) {
        character.touches.clear();
        d.destroyCharacter(handle, character);
    }
    d.characters.clear();
    d.inner_bodies.clear();
    d.ignored_pairs.clear();
    for (auto& [handle, entry] : d.entries) {
        for (const JPH::BodyID& id : {entry.solid, entry.sensor}) {
            if (id.IsInvalid()) continue;
            d.bodies().RemoveBody(id);
            d.bodies().DestroyBody(id);
        }
    }
    d.entries.clear();
    d.moving_dirty = true;
    ++d.entries_epoch;
    // Los colliders de terreno a medias se cancelan (sus jobs terminan solos).
    for (auto& [handle, pending] : d.pending_terrain) {
        pending.build->cancel->cancelled.store(true, std::memory_order_release);
    }
    d.pending_terrain.clear();
    // Las Mesh Collider a medias tambien (sus jobs terminan solos y nadie las
    // lee): su clave es la direccion del modelo, que otra escena puede reutilizar.
    d.pending_mesh_shapes.clear();
    d.pending_mesh_waiting.clear();
    d.failed_mesh_shapes.clear();
    d.deferred_models.clear();
    for (auto& [key, mesh] : d.static_meshes) d.destroyStaticBody(mesh);  // los datos se quedan
    d.body_entities.clear();
    d.layer_overrides.clear();
    d.layer_includes.fill(0);
    d.pairs.clear();
    {
        std::lock_guard lock(d.contacts_mutex);
        d.raw_contacts.clear();
    }
    d.system.reset();
    d.job_system.reset();
    d.temp_allocator.reset();
    d.mesh_shapes.clear();
    d.runtime_shapes.clear();
    d.unused_shapes.clear();
    d.candidates_valid = false;
    d.play_candidates_valid = false;
    d.edit_full_pass = true;
    d.edit_touched.clear();
    d.contact_points.clear();
    d.queries.clear();
    d.world = nullptr;
}

void PhysicsSystem::setStaticMesh(std::uint64_t key, const Vec3& origin, std::vector<Vec3> triangles, int layer) {
    Impl& d = *impl_;
    if (triangles.size() < 3) {
        removeStaticMesh(key);
        return;
    }
    Impl::StaticMesh& mesh = d.static_meshes[key];
    mesh.origin = origin;
    mesh.triangles = std::move(triangles);
    mesh.layer = layer;
    d.createStaticBody(mesh);
}

void PhysicsSystem::removeStaticMesh(std::uint64_t key) {
    Impl& d = *impl_;
    const auto it = d.static_meshes.find(key);
    if (it == d.static_meshes.end()) return;
    d.destroyStaticBody(it->second);
    d.static_meshes.erase(it);
}

void PhysicsSystem::shiftOrigin(const core::Vec3& offset) {
    Impl& d = *impl_;
    const auto shift_matrix = [&](core::Mat4& m) {
        m.m[3][0] -= offset.x;
        m.m[3][1] -= offset.y;
        m.m[3][2] -= offset.z;
    };
    for (auto& [handle, entry] : d.entries) {
        entry.position = entry.position - offset;
        entry.previous_position = entry.previous_position - offset;
        entry.current_position = entry.current_position - offset;
        shift_matrix(entry.matrix);
    }
    for (auto& [key, mesh] : d.static_meshes) mesh.origin = mesh.origin - offset;
    for (auto& [handle, c] : d.characters) {
        c.position = c.position - offset;
        c.previous_position = c.previous_position - offset;
        c.current_position = c.current_position - offset;
        // SetPosition ya recoloca su inner body (abajo se salta).
        if (c.character) c.character->SetPosition(c.character->GetPosition() - JPH::RVec3(toJolt(offset)));
    }
    for (auto& [handle, ragdoll] : d.ragdolls) {
        for (Vec3& p : ragdoll.previous_position) p = p - offset;
        for (Vec3& p : ragdoll.current_position) p = p - offset;
    }
    for (auto& [handle, cloth] : d.cloths) {
        for (Vec3& p : cloth.previous) p = p - offset;
        for (Vec3& p : cloth.current) p = p - offset;
        shift_matrix(cloth.last_world);
        if (cloth.runtime) {
            for (Vec3& p : cloth.runtime->positions) p = p - offset;
        }
    }
    for (auto& [handle, soft] : d.soft_bodies) {
        for (Vec3& p : soft.previous) p = p - offset;
        for (Vec3& p : soft.current) p = p - offset;
        if (soft.runtime) {
            for (Vec3& p : soft.runtime->positions) p = p - offset;
        }
    }
    d.queries.clear();
    if (d.system == nullptr) return;
    // Todos los cuerpos (tambien los de las mallas estaticas y las ruedas):
    // SetPosition conserva la velocidad y no los despierta. Los inner body de
    // los personajes ya se movieron con su CharacterVirtual (arriba).
    JPH::BodyIDVector ids;
    d.system->GetBodies(ids);
    JPH::BodyInterface& bodies = d.bodies();
    const JPH::Vec3 delta = toJolt(offset);
    for (const JPH::BodyID& id : ids) {
        if (d.isInnerBody(id)) continue;
        bodies.SetPosition(id, bodies.GetPosition(id) - JPH::RVec3(delta), JPH::EActivation::DontActivate);
    }
    // Las juntas al mundo guardan su punto en coordenadas del mundo: se mueven con el.
    d.joints.shiftOrigin(*d.system, delta);
}

void PhysicsSystem::clearStaticMeshes() {
    Impl& d = *impl_;
    for (auto& [key, mesh] : d.static_meshes) d.destroyStaticBody(mesh);
    d.static_meshes.clear();
}

std::size_t PhysicsSystem::staticMeshCount() const { return impl_->static_meshes.size(); }

bool PhysicsSystem::running() const {
    return impl_->system != nullptr;
}

void PhysicsSystem::flushPendingTerrain() {
    Impl& d = *impl_;
    // Bloquea: los que van en un job se terminan aqui (o se espera al hilo que
    // los calcula). Se meten en la siguiente sincronizacion (update), que
    // ademas hace al momento los terrenos y modelos nuevos (sync_blocking).
    for (auto& [handle, pending] : d.pending_terrain) pending.build->finishNow();
    // Y las Mesh Collider del hilo de fondo (las mete la misma sincronizacion).
    for (auto& [key, pending] : d.pending_mesh_shapes) pending->finishNow();
    d.sync_blocking = true;
}

void PhysicsSystem::prepareTerrain(ecs::World& world) {
    if (!g_async_terrain.get()) return;
    Impl::Pools pools(world.registry());
    impl_->launchTerrains(world, pools);
}

void PhysicsSystem::touchEdit(entt::entity entity) {
    if (entity != entt::null) impl_->edit_touched.insert(entity);
}

void PhysicsSystem::touchAllEdit() {
    impl_->edit_full_pass = true;
}

std::size_t PhysicsSystem::pendingTerrainCount() const {
    return impl_->pending_terrain.size();
}

int PhysicsSystem::update(ecs::World& world, float delta_seconds, bool simulate) {
    Impl& d = *impl_;
    if (!d.system) return 0;
    d.events.clear();
    const auto begin = std::chrono::steady_clock::now();
    modeling::updateEditableMeshes(world);  // su MeshCollider usa la malla generada
    {
        CR_PROFILE_SCOPE("Colliders (sync)");
        d.sync(world, simulate);
    }
    {
        CR_PROFILE_SCOPE("Personajes, ragdolls y telas (sync)");
        d.syncCharacters(world, simulate);
        d.syncRagdolls(world, simulate);
        d.syncCloths(world, simulate);
        d.syncSoftBodies(world, simulate);
        if (simulate) d.syncJoints(world);  // en edicion no hay juntas (la pose de partida es la del Play)
    }
    int steps = 0;
    if (simulate) {
        const float step = d.settings.fixed_step;
        const float clamped = std::clamp(delta_seconds, 0.0f, 0.25f);
        d.dropped_time += std::max(delta_seconds - clamped, 0.0f);
        d.accumulator += clamped;
        while (d.accumulator >= step && steps < d.settings.max_substeps) {
            CR_PROFILE_SCOPE("Paso de fisica");
            d.stepOnce(world);
            d.accumulator -= step;
            ++steps;
        }
        // Si el frame fue demasiado largo, la simulacion se ralentiza en vez
        // de acumular retraso. Lo que se tira se apunta (takeDroppedTime) para
        // que el editor avise en la consola.
        if (d.accumulator > step) d.dropped_time += d.accumulator - step;
        d.accumulator = std::min(d.accumulator, step);
        CR_PROFILE_SCOPE("Escribir transforms (fisica)");
        d.writeBack(world, d.accumulator / step);
        d.writeCharacters(world, d.accumulator / step);
        d.writeRagdolls(world, d.accumulator / step);
        d.writeCloths(d.accumulator / step);
        d.writeSoftBodies(world, d.accumulator / step);
        d.updateVehicleEffects(world);
        // Impactos que rompen Destructible, escombros que caducan.
        d.destruction->update(world, *this, delta_seconds);
    } else {
        d.accumulator = 0.0f;
        d.contact_points.clear();
    }
    d.step_ms = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - begin).count();
    return steps;
}

void PhysicsSystem::singleStep(ecs::World& world) {
    Impl& d = *impl_;
    if (!d.system) return;
    d.events.clear();
    d.sync(world, true);
    d.syncCharacters(world, true);
    d.syncRagdolls(world, true);  // como en update(): sin esto el ragdoll no avanza
    d.syncCloths(world, true);
    d.syncSoftBodies(world, true);
    d.syncJoints(world);
    d.stepOnce(world);
    d.writeBack(world, 1.0f);
    d.writeCharacters(world, 1.0f);
    d.writeRagdolls(world, 1.0f);
    d.writeCloths(1.0f);
    d.writeSoftBodies(world, 1.0f);
}

double PhysicsSystem::simulatedTime() const {
    return impl_->simulated_time;
}

float PhysicsSystem::takeDroppedTime() {
    const float dropped = impl_->dropped_time;
    impl_->dropped_time = 0.0f;
    return dropped;
}

// --- Consultas ---------------------------------------------------------------

bool PhysicsSystem::raycast(const Vec3& origin, const Vec3& direction, float max_distance, RaycastHit& hit,
                            const QueryFilter& filter) const {
    const Impl& d = *impl_;
    QueryDebug debug;
    debug.kind = QueryDebug::Kind::Ray;
    debug.origin = origin;
    const float length = core::length(direction);
    if (!d.system || length < 1e-8f || max_distance <= 0.0f) return false;
    const Vec3 dir = direction * (1.0f / length);
    debug.end = origin + dir * max_distance;

    JPH::BodyID ignore_a, ignore_b;
    d.ignoreIds(filter, ignore_a, ignore_b);
    const MaskLayerFilter layers(filter.layer_mask);
    const QueryBodyFilter body_filter(d.hitTriggers(filter), ignore_a, ignore_b);
    JPH::RRayCast ray(JPH::RVec3(toJolt(origin)), toJolt(dir * max_distance));
    JPH::RayCastSettings settings;
    settings.SetBackFaceMode(JPH::EBackFaceMode::CollideWithBackFaces);
    settings.mTreatConvexAsSolid = true;
    JPH::ClosestHitCollisionCollector<JPH::CastRayCollector> collector;
    d.system->GetNarrowPhaseQuery().CastRay(ray, settings, collector, {}, layers, body_filter);
    if (!collector.HadHit()) {
        if (filter.record) d.recordQuery(debug);
        return false;
    }
    hit = d.hitFrom(collector.mHit.mBodyID, collector.mHit.mSubShapeID2, origin, dir,
                    collector.mHit.mFraction * max_distance);
    debug.hit = true;
    debug.hit_point = hit.point;
    debug.hit_normal = hit.normal;
    debug.end = hit.point;
    debug.hits = 1;
    if (filter.record) d.recordQuery(debug);
    return true;
}

std::vector<RaycastHit> PhysicsSystem::raycastAll(const Vec3& origin, const Vec3& direction, float max_distance,
                                                  const QueryFilter& filter) const {
    const Impl& d = *impl_;
    std::vector<RaycastHit> result;
    const float length = core::length(direction);
    if (!d.system || length < 1e-8f || max_distance <= 0.0f) return result;
    const Vec3 dir = direction * (1.0f / length);

    JPH::BodyID ignore_a, ignore_b;
    d.ignoreIds(filter, ignore_a, ignore_b);
    const MaskLayerFilter layers(filter.layer_mask);
    const QueryBodyFilter body_filter(d.hitTriggers(filter), ignore_a, ignore_b);
    JPH::RRayCast ray(JPH::RVec3(toJolt(origin)), toJolt(dir * max_distance));
    JPH::RayCastSettings settings;
    settings.SetBackFaceMode(JPH::EBackFaceMode::CollideWithBackFaces);
    settings.mTreatConvexAsSolid = true;
    JPH::AllHitCollisionCollector<JPH::CastRayCollector> collector;
    d.system->GetNarrowPhaseQuery().CastRay(ray, settings, collector, {}, layers, body_filter);
    collector.Sort();
    std::unordered_set<std::uint32_t> seen;  // un impacto por cuerpo (el mas cercano)
    for (const JPH::RayCastResult& r : collector.mHits) {
        if (!seen.insert(r.mBodyID.GetIndexAndSequenceNumber()).second) continue;
        result.push_back(d.hitFrom(r.mBodyID, r.mSubShapeID2, origin, dir, r.mFraction * max_distance));
    }
    QueryDebug debug;
    debug.kind = QueryDebug::Kind::Ray;
    debug.origin = origin;
    debug.end = origin + dir * max_distance;
    debug.hit = !result.empty();
    debug.hits = static_cast<int>(result.size());
    if (!result.empty()) {
        debug.hit_point = result.front().point;
        debug.hit_normal = result.front().normal;
    }
    if (filter.record) d.recordQuery(debug);
    return result;
}

bool PhysicsSystem::sphereCast(const Vec3& origin, float radius, const Vec3& direction, float max_distance,
                               RaycastHit& hit, const QueryFilter& filter) const {
    const Impl& d = *impl_;
    const float length = core::length(direction);
    if (!d.system || length < 1e-8f || radius <= 0.0f) return false;
    const Vec3 dir = direction * (1.0f / length);

    JPH::SphereShape sphere(radius);
    sphere.SetEmbedded();
    const JPH::RShapeCast cast = JPH::RShapeCast::sFromWorldTransform(
        &sphere, JPH::Vec3::sReplicate(1.0f), JPH::RMat44::sTranslation(JPH::RVec3(toJolt(origin))),
        toJolt(dir * max_distance));
    JPH::ShapeCastSettings settings;
    settings.mBackFaceModeTriangles = JPH::EBackFaceMode::CollideWithBackFaces;
    settings.mBackFaceModeConvex = JPH::EBackFaceMode::CollideWithBackFaces;
    JPH::BodyID ignore_a, ignore_b;
    d.ignoreIds(filter, ignore_a, ignore_b);
    const MaskLayerFilter layers(filter.layer_mask);
    const QueryBodyFilter body_filter(d.hitTriggers(filter), ignore_a, ignore_b);
    JPH::ClosestHitCollisionCollector<JPH::CastShapeCollector> collector;
    d.system->GetNarrowPhaseQuery().CastShape(cast, settings, JPH::RVec3::sZero(), collector, {}, layers, body_filter);

    QueryDebug debug;
    debug.kind = QueryDebug::Kind::SphereCast;
    debug.origin = origin;
    debug.extents = Vec3{radius, radius, radius};
    debug.end = origin + dir * max_distance;
    if (!collector.HadHit()) {
        if (filter.record) d.recordQuery(debug);
        return false;
    }
    const JPH::ShapeCastResult& r = collector.mHit;
    hit = RaycastHit{};
    hit.entity = d.entityOfBody(r.mBodyID2);
    hit.distance = r.mFraction * max_distance;
    hit.point = fromJolt(JPH::Vec3(r.mContactPointOn2));
    const JPH::Vec3 axis = r.mPenetrationAxis;
    hit.normal = axis.LengthSq() > 1e-12f ? fromJolt(-axis.Normalized()) : -dir;
    {
        JPH::BodyLockRead lock(d.system->GetBodyLockInterface(), r.mBodyID2);
        if (lock.Succeeded()) {
            hit.trigger = lock.GetBody().IsSensor();
            hit.layer = lock.GetBody().GetObjectLayer() & 31;
        }
    }
    debug.hit = true;
    debug.hit_point = hit.point;
    debug.hit_normal = hit.normal;
    debug.end = origin + dir * hit.distance;
    debug.hits = 1;
    if (filter.record) d.recordQuery(debug);
    return true;
}

std::vector<ecs::Entity> PhysicsSystem::overlapSphere(const Vec3& center, float radius,
                                                      const QueryFilter& filter) const {
    const Impl& d = *impl_;
    std::vector<ecs::Entity> result;
    if (!d.system || radius <= 0.0f) return result;
    JPH::SphereShape sphere(radius);
    sphere.SetEmbedded();
    JPH::BodyID ignore_a, ignore_b;
    d.ignoreIds(filter, ignore_a, ignore_b);
    const MaskLayerFilter layers(filter.layer_mask);
    const QueryBodyFilter body_filter(d.hitTriggers(filter), ignore_a, ignore_b);
    JPH::CollideShapeSettings settings;
    settings.mBackFaceMode = JPH::EBackFaceMode::CollideWithBackFaces;
    JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> collector;
    d.system->GetNarrowPhaseQuery().CollideShape(&sphere, JPH::Vec3::sReplicate(1.0f),
                                                 JPH::RMat44::sTranslation(JPH::RVec3(toJolt(center))), settings,
                                                 JPH::RVec3::sZero(), collector, {}, layers, body_filter);
    std::unordered_set<std::uint32_t> seen;
    for (const JPH::CollideShapeResult& r : collector.mHits) {
        const ecs::Entity e = d.entityOfBody(r.mBodyID2);
        if (e.valid() && seen.insert(static_cast<std::uint32_t>(entt::to_integral(e.handle()))).second) {
            result.push_back(e);
        }
    }
    QueryDebug debug;
    debug.kind = QueryDebug::Kind::OverlapSphere;
    debug.origin = center;
    debug.end = center;
    debug.extents = Vec3{radius, radius, radius};
    debug.hit = !result.empty();
    debug.hits = static_cast<int>(result.size());
    if (filter.record) d.recordQuery(debug);
    return result;
}

std::vector<ecs::Entity> PhysicsSystem::overlapBox(const Vec3& center, const Vec3& half_extents, const Quat& rotation,
                                                   const QueryFilter& filter) const {
    const Impl& d = *impl_;
    std::vector<ecs::Entity> result;
    if (!d.system) return result;
    const Vec3 half{std::max(half_extents.x, 1e-3f), std::max(half_extents.y, 1e-3f), std::max(half_extents.z, 1e-3f)};
    JPH::BoxShape box(toJolt(half), std::min({JPH::cDefaultConvexRadius, half.x * 0.5f, half.y * 0.5f, half.z * 0.5f}));
    box.SetEmbedded();
    JPH::BodyID ignore_a, ignore_b;
    d.ignoreIds(filter, ignore_a, ignore_b);
    const MaskLayerFilter layers(filter.layer_mask);
    const QueryBodyFilter body_filter(d.hitTriggers(filter), ignore_a, ignore_b);
    JPH::CollideShapeSettings settings;
    settings.mBackFaceMode = JPH::EBackFaceMode::CollideWithBackFaces;
    JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> collector;
    d.system->GetNarrowPhaseQuery().CollideShape(
        &box, JPH::Vec3::sReplicate(1.0f), JPH::RMat44::sRotationTranslation(toJolt(rotation), JPH::RVec3(toJolt(center))),
        settings, JPH::RVec3::sZero(), collector, {}, layers, body_filter);
    std::unordered_set<std::uint32_t> seen;
    for (const JPH::CollideShapeResult& r : collector.mHits) {
        const ecs::Entity e = d.entityOfBody(r.mBodyID2);
        if (e.valid() && seen.insert(static_cast<std::uint32_t>(entt::to_integral(e.handle()))).second) {
            result.push_back(e);
        }
    }
    QueryDebug debug;
    debug.kind = QueryDebug::Kind::OverlapBox;
    debug.origin = center;
    debug.end = center;
    debug.extents = half;
    debug.rotation = rotation;
    debug.hit = !result.empty();
    debug.hits = static_cast<int>(result.size());
    if (filter.record) d.recordQuery(debug);
    return result;
}

// --- Barridos y solapes con caja y capsula (boxCast, capsuleCast...) ---------

std::vector<RaycastHit> PhysicsSystem::sphereCastAll(const Vec3& origin, float radius, const Vec3& direction,
                                                     float max_distance, const QueryFilter& filter) const {
    const Impl& d = *impl_;
    const float length = core::length(direction);
    if (!d.system || length < 1e-8f || radius <= 0.0f || max_distance < 0.0f) return {};
    const Vec3 dir = direction * (1.0f / length);
    JPH::SphereShape sphere(radius);
    sphere.SetEmbedded();
    std::vector<RaycastHit> hits =
        d.castShape(sphere, JPH::RMat44::sTranslation(JPH::RVec3(toJolt(origin))), dir, max_distance, filter, true);
    QueryDebug end;
    end.kind = QueryDebug::Kind::OverlapSphere;
    end.origin = origin;
    end.extents = Vec3{radius, radius, radius};
    d.recordCast(origin, dir, max_distance, hits, end, filter);
    return hits;
}

std::vector<RaycastHit> PhysicsSystem::boxCastAll(const Vec3& center, const Vec3& half_extents, const Quat& rotation,
                                                  const Vec3& direction, float max_distance, const QueryFilter& filter,
                                                  bool all) const {
    const Impl& d = *impl_;
    const float length = core::length(direction);
    if (!d.system || length < 1e-8f || max_distance < 0.0f) return {};
    const Vec3 dir = direction * (1.0f / length);
    const Vec3 half{std::max(half_extents.x, 1e-3f), std::max(half_extents.y, 1e-3f), std::max(half_extents.z, 1e-3f)};
    JPH::BoxShape box(toJolt(half), std::min({JPH::cDefaultConvexRadius, half.x * 0.5f, half.y * 0.5f, half.z * 0.5f}));
    box.SetEmbedded();
    const Quat r = core::normalize(rotation);
    std::vector<RaycastHit> hits = d.castShape(
        box, JPH::RMat44::sRotationTranslation(toJolt(r), JPH::RVec3(toJolt(center))), dir, max_distance, filter, all);
    QueryDebug end;
    end.kind = QueryDebug::Kind::OverlapBox;
    end.origin = center;
    end.extents = half;
    end.rotation = r;
    d.recordCast(center, dir, max_distance, hits, end, filter);
    return hits;
}

bool PhysicsSystem::boxCast(const Vec3& center, const Vec3& half_extents, const Quat& rotation, const Vec3& direction,
                            float max_distance, RaycastHit& hit, const QueryFilter& filter) const {
    const std::vector<RaycastHit> hits = boxCastAll(center, half_extents, rotation, direction, max_distance, filter, false);
    if (hits.empty()) return false;
    hit = hits.front();
    return true;
}

std::vector<RaycastHit> PhysicsSystem::capsuleCastAll(const Vec3& point1, const Vec3& point2, float radius,
                                                      const Vec3& direction, float max_distance,
                                                      const QueryFilter& filter, bool all) const {
    const Impl& d = *impl_;
    const float length = core::length(direction);
    if (!d.system || length < 1e-8f || radius <= 0.0f || max_distance < 0.0f) return {};
    const Vec3 dir = direction * (1.0f / length);
    JPH::Quat rotation;
    const JPH::Ref<JPH::Shape> shape = capsuleShape(point1, point2, radius, rotation);
    const Vec3 center = (point1 + point2) * 0.5f;
    std::vector<RaycastHit> hits = d.castShape(
        *shape, JPH::RMat44::sRotationTranslation(rotation, JPH::RVec3(toJolt(center))), dir, max_distance, filter, all);
    // Gizmo: las dos semiesferas donde acaba.
    QueryDebug end;
    end.kind = QueryDebug::Kind::OverlapSphere;
    end.extents = Vec3{radius, radius, radius};
    end.origin = point1;
    d.recordCast(point1, dir, max_distance, hits, end, filter);
    if (filter.record && d.record_queries) {
        const float travelled = hits.empty() ? max_distance : hits.front().distance;
        QueryDebug top = end;
        top.origin = point2 + dir * travelled;
        top.end = top.origin;
        top.hit = !hits.empty();
        d.recordQuery(top);
    }
    return hits;
}

bool PhysicsSystem::capsuleCast(const Vec3& point1, const Vec3& point2, float radius, const Vec3& direction,
                                float max_distance, RaycastHit& hit, const QueryFilter& filter) const {
    const std::vector<RaycastHit> hits = capsuleCastAll(point1, point2, radius, direction, max_distance, filter, false);
    if (hits.empty()) return false;
    hit = hits.front();
    return true;
}

std::vector<ecs::Entity> PhysicsSystem::overlapCapsule(const Vec3& point1, const Vec3& point2, float radius,
                                                       const QueryFilter& filter) const {
    const Impl& d = *impl_;
    if (!d.system || radius <= 0.0f) return {};
    JPH::Quat rotation;
    const JPH::Ref<JPH::Shape> shape = capsuleShape(point1, point2, radius, rotation);
    const Vec3 center = (point1 + point2) * 0.5f;
    std::vector<ecs::Entity> result =
        d.overlapShape(*shape, JPH::RMat44::sRotationTranslation(rotation, JPH::RVec3(toJolt(center))), filter);
    if (filter.record) {
        for (const Vec3& p : {point1, point2}) {
            QueryDebug debug;
            debug.kind = QueryDebug::Kind::OverlapSphere;
            debug.origin = p;
            debug.end = p;
            debug.extents = Vec3{radius, radius, radius};
            debug.hit = !result.empty();
            debug.hits = static_cast<int>(result.size());
            d.recordQuery(debug);
        }
    }
    return result;
}

// --- Juntas ------------------------------------------------------------------

int PhysicsSystem::addJointBreakListener(JointBreakCallback callback) {
    const int id = impl_->next_joint_listener++;
    impl_->joint_break_listeners.emplace_back(id, std::move(callback));
    return id;
}

void PhysicsSystem::removeJointBreakListener(int id) {
    auto& list = impl_->joint_break_listeners;
    list.erase(std::remove_if(list.begin(), list.end(), [id](const auto& l) { return l.first == id; }), list.end());
}

bool PhysicsSystem::breakJoint(ecs::Entity entity, int type) {
    Impl& d = *impl_;
    if (!d.system || !entity.valid()) return false;
    const bool any = d.joints.breakJoint(d.world, *d.system, entity.handle(), type, true);
    for (const JointBreakEvent& event : d.joints.takeBreaks()) d.dispatchJointBreak(event);
    return any;
}

bool PhysicsSystem::repairJoint(ecs::Entity entity, int type) {
    return entity.valid() && impl_->joints.repair(entity.handle(), type);
}

JointState PhysicsSystem::jointState(ecs::Entity entity, JointType type) const {
    if (!entity.valid() || entity.world() == nullptr) return {};
    return impl_->joints.state(*entity.world(), entity.handle(), type, impl_->system.get());
}

std::vector<JointDebug> PhysicsSystem::jointDebug(ecs::World& world) const {
    return impl_->joints.debug(world, impl_->system.get());
}

std::size_t PhysicsSystem::activeJointCount() const { return impl_->joints.activeCount(); }

void PhysicsSystem::setRecordQueries(bool record) {
    impl_->record_queries = record;
    if (!record) impl_->queries.clear();
}

const std::vector<QueryDebug>& PhysicsSystem::recordedQueries() const {
    return impl_->queries;
}

void PhysicsSystem::clearRecordedQueries() {
    impl_->queries.clear();
}

// --- Rigidbody -----------------------------------------------------------------

Vec3 PhysicsSystem::linearVelocity(ecs::Entity entity) const {
    if (const auto it = impl_->characters.find(entity.handle()); entity.valid() && it != impl_->characters.end()) {
        return it->second.velocity;
    }
    const Impl::BodyEntry* entry = impl_->entryOf(entity);
    if (entry == nullptr || entry->solid.IsInvalid()) return {};
    return fromJolt(impl_->bodies().GetLinearVelocity(entry->solid));
}

void PhysicsSystem::setVehicleInput(ecs::Entity vehicle, float throttle, float steering, float brake, float handbrake) {
    const auto it = impl_->vehicles.find(vehicle.handle());
    if (it == impl_->vehicles.end()) return;
    it->second.throttle = std::clamp(throttle, -1.0f, 1.0f);
    it->second.steering = std::clamp(steering, -1.0f, 1.0f);
    it->second.brake = std::clamp(brake, 0.0f, 1.0f);
    it->second.handbrake = std::clamp(handbrake, 0.0f, 1.0f);
}

void PhysicsSystem::driveVehiclesWithKeyboard(ecs::World& world, bool forward, bool back, bool left, bool right,
                                              bool handbrake) {
    for (auto& [handle, v] : impl_->vehicles) {
        if (!world.valid(handle)) continue;
        const Vehicle* vehicle = world.wrap(handle).tryGet<Vehicle>();
        if (vehicle == nullptr || !vehicle->keyboard) continue;
        float throttle = (forward ? 1.0f : 0.0f) - (back ? 1.0f : 0.0f);
        float brake = 0.0f;
        // Hacia delante y se pide atras (o al reves): primero frena.
        const ecs::Entity e = world.wrap(handle);
        const float along = core::dot(linearVelocity(e), e.forward());
        if ((throttle < 0.0f && along > 1.0f) || (throttle > 0.0f && along < -1.0f)) {
            brake = 1.0f;
            throttle = 0.0f;
        }
        setVehicleInput(e, throttle, (right ? 1.0f : 0.0f) - (left ? 1.0f : 0.0f), brake, handbrake ? 1.0f : 0.0f);
    }
}

void PhysicsSystem::driveVehiclesWithActions(ecs::World& world, const input::InputMapper& mapper) {
    const auto value = [&](const std::string& action) -> const input::ActionState* {
        return action.empty() ? nullptr : mapper.state(action);
    };
    for (auto& [handle, v] : impl_->vehicles) {
        if (!world.valid(handle)) continue;
        const ecs::Entity e = world.wrap(handle);
        const Vehicle* vehicle = e.tryGet<Vehicle>();
        if (vehicle == nullptr || !vehicle->keyboard || !vehicle->use_input_actions) continue;
        const input::ActionState* drive = value(vehicle->drive_action);
        if (drive == nullptr) continue;  // la accion no existe: se queda el teclado
        float throttle = std::clamp(drive->value.y, -1.0f, 1.0f);
        const float steering = std::clamp(drive->value.x, -1.0f, 1.0f);
        float brake = 0.0f;
        if (const input::ActionState* b = value(vehicle->brake_action)) brake = std::clamp(b->value.magnitude(), 0.0f, 1.0f);
        float handbrake = 0.0f;
        if (const input::ActionState* h = value(vehicle->handbrake_action)) {
            handbrake = std::clamp(h->value.magnitude(), 0.0f, 1.0f);
        }
        if (vehicle->automatic) {
            // Como con el teclado: pedir el sentido contrario mientras avanza frena.
            const float along = core::dot(linearVelocity(e), e.forward());
            if ((throttle < -0.05f && along > 1.0f) || (throttle > 0.05f && along < -1.0f)) {
                brake = std::max(brake, std::abs(throttle));
                throttle = 0.0f;
            }
        }
        if (const input::ActionState* up = value(vehicle->shift_up_action); up != nullptr && (up->events & input::EventStarted)) {
            shiftVehicleGear(e, 1);
        }
        if (const input::ActionState* down = value(vehicle->shift_down_action);
            down != nullptr && (down->events & input::EventStarted)) {
            shiftVehicleGear(e, -1);
        }
        setVehicleInput(e, throttle, steering, brake, handbrake);
    }
}

void PhysicsSystem::setVehicleGear(ecs::Entity vehicle, int gear) {
    const auto it = impl_->vehicles.find(vehicle.handle());
    if (it == impl_->vehicles.end() || it->second.automatic) return;
    it->second.manual_gear = std::clamp(gear, -1, std::max(it->second.gear_count, 1));
}

void PhysicsSystem::shiftVehicleGear(ecs::Entity vehicle, int delta) {
    const auto it = impl_->vehicles.find(vehicle.handle());
    if (it == impl_->vehicles.end() || it->second.automatic) return;
    setVehicleGear(vehicle, it->second.manual_gear + delta);
}

PhysicsSystem::VehicleState PhysicsSystem::vehicleState(ecs::Entity vehicle) const {
    VehicleState state;
    const auto it = impl_->vehicles.find(vehicle.handle());
    if (it == impl_->vehicles.end() || !it->second.constraint) return state;
    const Impl::VehicleEntry& v = it->second;
    const auto* controller = static_cast<const JPH::WheeledVehicleController*>(v.constraint->GetController());
    state.valid = true;
    state.rpm = controller->GetEngine().GetCurrentRPM();
    state.rpm_fraction = std::clamp((state.rpm - v.min_rpm) / std::max(v.max_rpm - v.min_rpm, 1.0f), 0.0f, 1.0f);
    state.gear = controller->GetTransmission().GetCurrentGear();
    state.gear_count = v.gear_count;
    state.automatic = v.automatic;
    state.shifting = controller->GetTransmission().IsSwitchingGear();
    const Vec3 velocity = linearVelocity(vehicle);
    state.speed_kmh = core::length(velocity) * 3.6f;
    state.forward_speed_kmh = vehicle.valid() ? core::dot(velocity, vehicle.forward()) * 3.6f : state.speed_kmh;
    state.wheel_count = static_cast<int>(v.constraint->GetWheels().size());
    for (const JPH::Wheel* wheel : v.constraint->GetWheels()) {
        if (wheel->HasContact()) ++state.wheels_on_ground;
    }
    state.throttle = v.throttle;
    state.steering = v.applied_steering;
    state.brake = v.brake;
    state.handbrake = v.handbrake;
    state.skid = v.skid;
    return state;
}

PhysicsSystem::WheelState PhysicsSystem::wheelState(ecs::Entity vehicle, int index) const {
    WheelState state;
    const auto it = impl_->vehicles.find(vehicle.handle());
    if (it == impl_->vehicles.end() || !it->second.constraint || index < 0) return state;
    const Impl::VehicleEntry& v = it->second;
    const std::size_t i = static_cast<std::size_t>(index);
    if (i >= v.constraint->GetWheels().size()) return state;
    const auto* wheel = static_cast<const JPH::WheelWV*>(v.constraint->GetWheels()[i]);
    const JPH::WheelSettings* settings = wheel->GetSettings();
    state.valid = true;
    if (vehicle.world() != nullptr && i < v.wheel_entities.size()) state.wheel = vehicle.world()->find(v.wheel_entities[i]);
    state.contact = wheel->HasContact();
    state.suspension_length = wheel->GetSuspensionLength();
    const float range = std::max(settings->mSuspensionMaxLength - settings->mSuspensionMinLength, 1e-4f);
    state.compression = std::clamp((settings->mSuspensionMaxLength - state.suspension_length) / range, 0.0f, 1.0f);
    state.rpm = wheel->GetAngularVelocity() * 60.0f / (2.0f * 3.14159265f);
    state.steer_degrees = JPH::RadiansToDegrees(wheel->GetSteerAngle());
    state.longitudinal_slip = wheel->mLongitudinalSlip;
    state.lateral_slip_degrees = JPH::RadiansToDegrees(wheel->mLateralSlip);
    state.skid = impl_->wheelSkid(v, i);
    if (state.contact) {
        state.contact_point = fromJolt(JPH::Vec3(wheel->GetContactPosition()));
        state.contact_normal = fromJolt(wheel->GetContactNormal());
        const auto found = impl_->body_entities.find(wheel->GetContactBodyID().GetIndexAndSequenceNumber());
        if (found != impl_->body_entities.end() && vehicle.world() != nullptr && vehicle.world()->valid(found->second)) {
            state.ground = vehicle.world()->wrap(found->second);
        }
    }
    return state;
}

void PhysicsSystem::setLinearVelocity(ecs::Entity entity, const Vec3& velocity) {
    if (isCharacter(entity)) {
        setCharacterVelocity(entity, velocity);
        return;
    }
    const Impl::BodyEntry* entry = impl_->entryOf(entity);
    if (entry == nullptr || entry->solid.IsInvalid() || entry->type != BodyType::Dynamic) return;
    impl_->bodies().SetLinearVelocity(entry->solid, toJolt(velocity));
}

Vec3 PhysicsSystem::angularVelocity(ecs::Entity entity) const {
    const Impl::BodyEntry* entry = impl_->entryOf(entity);
    if (entry == nullptr || entry->solid.IsInvalid()) return {};
    return fromJolt(impl_->bodies().GetAngularVelocity(entry->solid));
}

void PhysicsSystem::setAngularVelocity(ecs::Entity entity, const Vec3& velocity) {
    const Impl::BodyEntry* entry = impl_->entryOf(entity);
    if (entry == nullptr || entry->solid.IsInvalid() || entry->type != BodyType::Dynamic) return;
    impl_->bodies().SetAngularVelocity(entry->solid, toJolt(velocity));
}

void PhysicsSystem::addForce(ecs::Entity entity, const Vec3& force, ForceMode mode) {
    const Impl::BodyEntry* entry = impl_->entryOf(entity);
    if (entry == nullptr || entry->solid.IsInvalid() || entry->type != BodyType::Dynamic) return;
    JPH::BodyInterface& bodies = impl_->bodies();
    float mass = 1.0f;
    if (mode == ForceMode::Acceleration || mode == ForceMode::VelocityChange) {
        JPH::BodyLockRead lock(impl_->system->GetBodyLockInterface(), entry->solid);
        if (lock.Succeeded() && lock.GetBody().GetMotionProperties() != nullptr) {
            const float inverse = lock.GetBody().GetMotionProperties()->GetInverseMass();
            mass = inverse > 0.0f ? 1.0f / inverse : 0.0f;
        }
    }
    switch (mode) {
        case ForceMode::Force: bodies.AddForce(entry->solid, toJolt(force)); break;
        case ForceMode::Acceleration: bodies.AddForce(entry->solid, toJolt(force * mass)); break;
        case ForceMode::Impulse: bodies.AddImpulse(entry->solid, toJolt(force)); break;
        case ForceMode::VelocityChange: bodies.AddImpulse(entry->solid, toJolt(force * mass)); break;
    }
}

void PhysicsSystem::addForceAtPosition(ecs::Entity entity, const Vec3& force, const Vec3& position, ForceMode mode) {
    const Impl::BodyEntry* entry = impl_->entryOf(entity);
    if (entry == nullptr || entry->solid.IsInvalid() || entry->type != BodyType::Dynamic) return;
    JPH::BodyInterface& bodies = impl_->bodies();
    const JPH::RVec3 point(toJolt(position));
    if (mode == ForceMode::Impulse || mode == ForceMode::VelocityChange) {
        bodies.AddImpulse(entry->solid, toJolt(force), point);
    } else {
        bodies.AddForce(entry->solid, toJolt(force), point, JPH::EActivation::Activate);
    }
}

void PhysicsSystem::addTorque(ecs::Entity entity, const Vec3& torque, ForceMode mode) {
    const Impl::BodyEntry* entry = impl_->entryOf(entity);
    if (entry == nullptr || entry->solid.IsInvalid() || entry->type != BodyType::Dynamic) return;
    JPH::BodyInterface& bodies = impl_->bodies();
    switch (mode) {
        case ForceMode::Force: bodies.AddTorque(entry->solid, toJolt(torque)); break;
        case ForceMode::Impulse: bodies.AddAngularImpulse(entry->solid, toJolt(torque)); break;
        case ForceMode::VelocityChange:
            bodies.SetAngularVelocity(entry->solid, bodies.GetAngularVelocity(entry->solid) + toJolt(torque));
            bodies.ActivateBody(entry->solid);
            break;
        case ForceMode::Acceleration:
            bodies.SetAngularVelocity(entry->solid, bodies.GetAngularVelocity(entry->solid) +
                                                        toJolt(torque * impl_->settings.fixed_step));
            bodies.ActivateBody(entry->solid);
            break;
    }
}

void PhysicsSystem::addImpulse(ecs::Entity entity, const Vec3& impulse) {
    addForce(entity, impulse, ForceMode::Impulse);
}

bool PhysicsSystem::isSleeping(ecs::Entity entity) const {
    const Impl::BodyEntry* entry = impl_->entryOf(entity);
    if (entry == nullptr || entry->solid.IsInvalid()) return false;
    return !impl_->bodies().IsActive(entry->solid);
}

void PhysicsSystem::wakeUp(ecs::Entity entity) {
    const Impl::BodyEntry* entry = impl_->entryOf(entity);
    if (entry != nullptr && !entry->solid.IsInvalid()) impl_->bodies().ActivateBody(entry->solid);
}

void PhysicsSystem::ignoreCollision(ecs::Entity a, ecs::Entity b, bool ignore) {
    Impl& d = *impl_;
    if (!a.valid() || !b.valid() || a == b) return;
    const std::uint64_t key = Impl::pairKey(entityToUserData(a.handle()), entityToUserData(b.handle()));
    const bool changed = ignore ? d.ignored_pairs.insert(key).second : d.ignored_pairs.erase(key) > 0;
    if (!changed || !d.system) return;
    // Lo que ya se tocaba sigue en la cache de contactos (no se vuelve a
    // validar): se rehace la de los dos.
    for (const ecs::Entity& e : {a, b}) {
        if (const Impl::BodyEntry* entry = d.entryOf(e)) {
            if (!entry->solid.IsInvalid()) d.bodies().InvalidateContactCache(entry->solid);
        }
        const auto it = d.characters.find(e.handle());
        if (it != d.characters.end() && it->second.character) {
            const JPH::BodyID inner = it->second.character->GetInnerBodyID();
            if (!inner.IsInvalid()) d.bodies().InvalidateContactCache(inner);
        }
    }
}

bool PhysicsSystem::collisionIgnored(ecs::Entity a, ecs::Entity b) const {
    if (!a.valid() || !b.valid()) return false;
    return impl_->pairIgnored(entityToUserData(a.handle()), entityToUserData(b.handle()));
}

void PhysicsSystem::sleep(ecs::Entity entity) {
    const Impl::BodyEntry* entry = impl_->entryOf(entity);
    if (entry != nullptr && !entry->solid.IsInvalid()) impl_->bodies().DeactivateBody(entry->solid);
}

bool PhysicsSystem::hasBody(ecs::Entity entity) const {
    return impl_->entryOf(entity) != nullptr;
}

Vec3 PhysicsSystem::centerOfMass(ecs::Entity entity) const {
    const Impl::BodyEntry* entry = impl_->entryOf(entity);
    if (entry == nullptr || entry->solid.IsInvalid()) return entity.valid() ? entity.worldPosition() : Vec3{};
    return fromJolt(JPH::Vec3(impl_->bodies().GetCenterOfMassPosition(entry->solid)));
}

// --- Character Controller --------------------------------------------------------

bool PhysicsSystem::isCharacter(ecs::Entity entity) const {
    const auto it = impl_->characters.find(entity.handle());
    return entity.valid() && it != impl_->characters.end() && it->second.character;
}

PhysicsSystem::CharacterState PhysicsSystem::characterState(ecs::Entity character) const {
    CharacterState state;
    if (!isCharacter(character)) return state;
    const Impl::CharacterEntry& c = impl_->characters.at(character.handle());
    const JPH::CharacterVirtual& ch = *c.character;
    state.valid = true;
    state.ground_state = static_cast<CharacterGround>(static_cast<int>(ch.GetGroundState()));
    state.grounded = ch.GetGroundState() == JPH::CharacterBase::EGroundState::OnGround;
    state.crouching = c.crouching;
    state.velocity = c.velocity;
    if (ch.GetGroundState() != JPH::CharacterBase::EGroundState::InAir) {
        state.ground_normal = fromJolt(ch.GetGroundNormal());
        state.ground_point = fromJolt(JPH::Vec3(ch.GetGroundPosition()));
        state.ground_velocity = fromJolt(ch.GetGroundVelocity());
        state.ground = impl_->entityOfBody(ch.GetGroundBodyID());
    }
    state.collision_flags = c.flags;
    state.jumps_used = c.jumps_used;
    return state;
}

std::uint32_t PhysicsSystem::moveCharacter(ecs::World& world, ecs::Entity character, const Vec3& displacement) {
    Impl& d = *impl_;
    if (!d.system || !character.valid()) return 0;
    const CharacterController* cc = character.tryGet<CharacterController>();
    if (cc == nullptr) return 0;
    d.world = &world;
    if (!isCharacter(character)) {
        // Aun sin capsula (se crea en el siguiente update): solo se desplaza.
        character.setWorldPosition(character.worldPosition() + displacement);
        return 0;
    }
    Impl::CharacterEntry& c = d.characters.at(character.handle());
    // Movido desde fuera desde el ultimo paso: teletransporte antes de moverlo.
    if (const Vec3 now = character.worldPosition(); !nearlyEqual(c.position, now, 1e-4f)) {
        c.character->SetPosition(JPH::RVec3(toJolt(now)));
        c.position = c.previous_position = c.current_position = now;
    }
    const Vec3 start = fromJolt(JPH::Vec3(c.character->GetPosition()));
    const float dt = std::max(d.settings.fixed_step, 1e-4f);
    const JPH::Vec3 keep = c.character->GetLinearVelocity();
    d.advanceCharacter(c, character.handle(), *cc, displacement * (1.0f / dt), dt, JPH::Vec3::sZero(), false);
    c.character->SetLinearVelocity(keep);
    // Se ve ya donde acaba: lo movido se suma a los dos extremos de la
    // interpolacion (llamarlo cada frame, como el rig de VR, no la rompe).
    const Vec3 moved = fromJolt(JPH::Vec3(c.character->GetPosition())) - start;
    c.current_position = c.current_position + moved;
    c.previous_position = c.previous_position + moved;
    character.setWorldPosition(character.worldPosition() + moved);
    c.position = character.worldPosition();
    return c.flags;
}

void PhysicsSystem::setCharacterInput(ecs::Entity character, const Vec3& direction, bool run) {
    const auto it = impl_->characters.find(character.handle());
    if (it == impl_->characters.end()) return;
    it->second.input = Vec3{direction.x, 0.0f, direction.z};
    it->second.run = run;
}

bool PhysicsSystem::characterJump(ecs::Entity character, float height) {
    const auto it = impl_->characters.find(character.handle());
    if (it == impl_->characters.end() || !it->second.character) return false;
    Impl::CharacterEntry& c = it->second;
    const CharacterController* cc = character.valid() ? character.tryGet<CharacterController>() : nullptr;
    if (cc == nullptr || cc->max_jumps <= 0) return false;
    const bool grounded = c.character->GetGroundState() == JPH::CharacterBase::EGroundState::OnGround;
    const bool can = grounded || c.since_grounded <= cc->coyote_time || c.jumps_used < cc->max_jumps;
    // Guardado un momento: si se pulsa justo antes de tocar el suelo, salta al tocarlo.
    c.jump_buffer = 0.15f;
    c.jump_height = height;
    return can;
}

void PhysicsSystem::setCharacterCrouch(ecs::Entity character, bool crouch) {
    const auto it = impl_->characters.find(character.handle());
    if (it != impl_->characters.end()) it->second.crouch_wanted = crouch;
}

void PhysicsSystem::setCharacterVelocity(ecs::Entity character, const Vec3& velocity) {
    const auto it = impl_->characters.find(character.handle());
    if (it == impl_->characters.end() || !it->second.character) return;
    Impl::CharacterEntry& c = it->second;
    c.manual_velocity = velocity;
    c.move_velocity = Vec3{velocity.x, 0.0f, velocity.z};
    const JPH::Vec3 v = c.character->GetLinearVelocity();
    c.character->SetLinearVelocity(JPH::Vec3(v.GetX(), velocity.y, v.GetZ()));
}

void PhysicsSystem::addCharacterVelocity(ecs::Entity character, const Vec3& velocity) {
    const auto it = impl_->characters.find(character.handle());
    if (it != impl_->characters.end()) it->second.pending_velocity = it->second.pending_velocity + velocity;
}

void PhysicsSystem::driveCharactersWithKeyboard(ecs::World& world, const CharacterKeys& keys) {
    if (impl_->characters.empty()) return;
    Vec3 look = keys.camera_forward;
    if (core::length(look) < 1e-6f) {
        // La camara principal (la marcada como principal, o la primera activa).
        ecs::Entity main;
        for (const entt::entity h : world.registry().view<ecs::Camera>()) {
            const ecs::Entity e = world.wrap(h);
            if (!e.activeInHierarchy()) continue;
            const bool is_main = world.registry().get<ecs::Camera>(h).is_main;
            if (!main.valid() || (is_main && !main.get<ecs::Camera>().is_main)) main = e;
        }
        look = main.valid() ? main.forward() : Vec3{0.0f, 0.0f, -1.0f};
    }
    Vec3 forward{look.x, 0.0f, look.z};
    const float len = core::length(forward);
    forward = len > 1e-4f ? forward * (1.0f / len) : Vec3{0.0f, 0.0f, -1.0f};
    const Vec3 right{-forward.z, 0.0f, forward.x};
    Vec3 direction = forward * ((keys.forward ? 1.0f : 0.0f) - (keys.back ? 1.0f : 0.0f)) +
                     right * ((keys.right ? 1.0f : 0.0f) - (keys.left ? 1.0f : 0.0f));
    if (const float l = core::length(direction); l > 1.0f) direction = direction * (1.0f / l);
    for (auto& [handle, c] : impl_->characters) {
        if (!world.valid(handle)) continue;
        const CharacterController* cc = world.registry().try_get<CharacterController>(handle);
        if (cc == nullptr || !cc->keyboard || cc->movement != CharacterMovement::Integrated) continue;
        c.input = direction;
        c.run = keys.run;
        c.crouch_wanted = keys.crouch;
        // El salto cuenta al pulsar (no mientras se mantiene).
        if (keys.jump && !c.jump_held) characterJump(world.wrap(handle));
        c.jump_held = keys.jump;
    }
}

// --- Eventos -------------------------------------------------------------------

const std::vector<PhysicsEvent>& PhysicsSystem::events() const {
    return impl_->events;
}

int PhysicsSystem::addListener(EventCallback callback) {
    const int id = impl_->next_listener++;
    impl_->listeners.push_back(
        Impl::ListenerEntry{id, entt::null, std::make_shared<EventCallback>(std::move(callback))});
    return id;
}

int PhysicsSystem::addEntityListener(ecs::Entity entity, EventCallback callback) {
    const int id = impl_->next_listener++;
    impl_->listeners.push_back(
        Impl::ListenerEntry{id, entity.handle(), std::make_shared<EventCallback>(std::move(callback))});
    return id;
}

void PhysicsSystem::removeListener(int id) {
    auto& list = impl_->listeners;
    if (impl_->dispatching > 0) {
        for (Impl::ListenerEntry& l : list) {
            if (l.id == id) l.callback.reset();  // se borra al terminar el evento
        }
        return;
    }
    list.erase(std::remove_if(list.begin(), list.end(), [&](const Impl::ListenerEntry& l) { return l.id == id; }),
               list.end());
}

void PhysicsSystem::reportEvent(const PhysicsEvent& event) {
    PhysicsEvent e = event;
    e.step = impl_->steps;
    impl_->dispatch(e);
}

// --- Depuracion ------------------------------------------------------------------

const std::vector<ContactDebug>& PhysicsSystem::contactPoints() const {
    return impl_->contact_points;
}

bool PhysicsSystem::bodyTriangles(ecs::Entity entity, std::vector<Vec3>& triangles, std::size_t max_triangles) const {
    const Impl::BodyEntry* entry = impl_->entryOf(entity);
    if (entry == nullptr) return false;
    bool any = false;
    for (const JPH::BodyID& id : {entry->solid, entry->sensor}) {
        if (id.IsInvalid()) continue;
        JPH::BodyLockRead lock(impl_->system->GetBodyLockInterface(), id);
        if (!lock.Succeeded()) continue;
        // Las formas compuestas o escaladas no dan triangulos: se recogen sus
        // hojas (ya con su escala y su posicion en el mundo).
        JPH::AllHitCollisionCollector<JPH::TransformedShapeCollector> leaves;
        lock.GetBody().GetTransformedShape().CollectTransformedShapes(JPH::AABox::sBiggest(), leaves);
        constexpr int kBatch = JPH::Shape::cGetTrianglesMinTrianglesRequested;
        JPH::Float3 vertices[kBatch * 3];
        for (const JPH::TransformedShape& leaf : leaves.mHits) {
            JPH::Shape::GetTrianglesContext context;
            leaf.GetTrianglesStart(context, JPH::AABox::sBiggest(), JPH::RVec3::sZero());
            for (;;) {
                const int count = leaf.GetTrianglesNext(context, kBatch, vertices);
                if (count <= 0) break;
                for (int i = 0; i < count * 3; ++i) {
                    triangles.push_back(Vec3{vertices[i].x, vertices[i].y, vertices[i].z});
                }
                any = true;
                if (triangles.size() / 3 >= max_triangles) return true;
            }
        }
    }
    return any;
}

bool PhysicsSystem::localMeshBounds(ecs::Entity entity, Vec3& min, Vec3& max) const {
    if (!entity.valid()) return false;
    // Caja de la malla propia de una entidad (en su espacio local).
    const auto own = [&](ecs::Entity e, Vec3& lo, Vec3& hi) {
        lo = Vec3{FLT_MAX, FLT_MAX, FLT_MAX};
        hi = Vec3{-FLT_MAX, -FLT_MAX, -FLT_MAX};
        const auto grow = [&](const Vec3& p) {
            lo = Vec3{std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
            hi = Vec3{std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
        };
        if (const ecs::Mesh* runtime = Impl::runtimeMeshOf(e)) {
            for (const Vec3& p : runtime->vertices) grow(p);
        } else if (const asset::ModelData* data = impl_->meshOf(e)) {
            for (const asset::SkinnedVertex& v : data->vertices) grow(v.position);
        }
        return hi.x >= lo.x;
    };
    if (own(entity, min, max)) return true;
    // Sin malla propia (la raiz de un modelo, un grupo): las de sus
    // descendientes llevadas a su espacio (las 8 esquinas de cada caja).
    const core::Mat4 to_local = core::inverse(entity.worldMatrix());
    min = Vec3{FLT_MAX, FLT_MAX, FLT_MAX};
    max = Vec3{-FLT_MAX, -FLT_MAX, -FLT_MAX};
    bool any = false;
    std::vector<entt::entity> stack(entity.children().begin(), entity.children().end());
    while (!stack.empty()) {
        const ecs::Entity e = entity.world()->wrap(stack.back());
        stack.pop_back();
        if (!e.valid()) continue;
        for (const entt::entity child : e.children()) stack.push_back(child);
        Vec3 lo{};
        Vec3 hi{};
        if (!e.activeSelf() || !own(e, lo, hi)) continue;
        const core::Mat4 m = to_local * e.worldMatrix();
        for (int i = 0; i < 8; ++i) {
            const Vec3 corner{(i & 1) ? hi.x : lo.x, (i & 2) ? hi.y : lo.y, (i & 4) ? hi.z : lo.z};
            const Vec3 p = ecs::transformPoint(m, corner);
            min = Vec3{std::min(min.x, p.x), std::min(min.y, p.y), std::min(min.z, p.z)};
            max = Vec3{std::max(max.x, p.x), std::max(max.y, p.y), std::max(max.z, p.z)};
        }
        any = true;
    }
    return any;
}

bool PhysicsSystem::fitColliderToMesh(ecs::Entity entity, const std::string& only) const {
    Vec3 lo{};
    Vec3 hi{};
    if (!localMeshBounds(entity, lo, hi)) return false;
    return fitColliderToBounds(entity, lo, hi, only);
}

PhysicsStats PhysicsSystem::stats() const {
    PhysicsStats s;
    const Impl& d = *impl_;
    if (!d.system) return s;
    s.bodies = d.system->GetNumBodies();
    s.active_bodies = d.system->GetNumActiveBodies(JPH::EBodyType::RigidBody);
    for (const auto& [key, pair] : d.pairs) {
        (pair.trigger ? s.trigger_pairs : s.contact_pairs)++;
    }
    s.steps = d.steps;
    s.step_milliseconds = d.step_ms;
    return s;
}

std::uint32_t PhysicsSystem::bodyCount() const {
    return impl_->system ? impl_->system->GetNumBodies() : 0;
}

}  // namespace cramion::physics
