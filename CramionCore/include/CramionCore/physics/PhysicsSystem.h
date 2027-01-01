#ifndef CRAMION_CORE_PHYSICS_SYSTEM_H
#define CRAMION_CORE_PHYSICS_SYSTEM_H

// Simulacion fisica de un ecs::World con Jolt Physics.
//
//   PhysicsSystem physics;
//   physics.setSettings(settings);         // gravedad, capas... (PhysicsSettings.h)
//   physics.start(world);                  // crea los cuerpos desde los componentes
//   cada frame: physics.update(world, dt); // paso fijo por dentro (acumulador)
//   physics.stop();                        // destruye los cuerpos
//
// update(world, dt, /*simulate=*/false) solo lleva el mundo fisico al estado
// del World sin simular (modo edicion del editor: los raycast y la vista
// previa de particulas funcionan sin darle a Play).
//
// Dinamicos: la fisica escribe su posicion y rotacion en el Transform (en el
// mundo; respeta los padres). Cinematicos: se mueven hacia su Transform
// empujando a los dinamicos. Estaticos: fijos (si se mueve su Transform, se
// recolocan). Las entidades inactivas no tienen cuerpo.
//
// Entre pasos se detectan los cambios del World: entidades nuevas o borradas,
// componentes de fisica anadidos, quitados o editados, cambio de capa o de
// escala (se rehace el cuerpo).
//
// EVENTOS (como los mensajes OnCollision* / OnTrigger* / OnParticleCollision
// de Unity), en el hilo que llama a update(), tras cada paso fijo:
//
//   CollisionEnter / Stay / Exit   dos colliders solidos se tocan, siguen
//                                  tocandose (cada paso, si alguno esta
//                                  despierto) o se separan
//   TriggerEnter / Stay / Exit     un collider entra, sigue dentro o sale de
//                                  un trigger (`a` es el trigger)
//   ParticleCollision              una particula choca (`a` es el emisor)
//
// Se leen con events() (los del ultimo update) o con oyentes: addListener()
// recibe todos; addEntityListener() solo los de una entidad, con `a` = ella
// (como el script de ese objeto).
//
// Jolt no aparece en esta cabecera (pImpl): quien la incluye no necesita sus
// cabeceras.

#include "CramionCore/ecs/World.h"
#include "CramionCore/physics/Joints.h"
#include "CramionCore/physics/PhysicsComponents.h"
#include "CramionCore/physics/PhysicsSettings.h"

#include <CramionFX/asset/Model.h>
#include <CramionFX/core/Math.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace cramion::assets {
class AssetManager;
}
namespace cramion::terrain {
class TerrainData;
}
namespace cramion::input {
class InputMapper;
}

namespace cramion::physics {

class DestructionSystem;

// --- Eventos ------------------------------------------------------------------

enum class PhysicsEventType : int {
    CollisionEnter = 0,
    CollisionStay,
    CollisionExit,
    TriggerEnter,
    TriggerStay,
    TriggerExit,
    ParticleCollision,
};
inline constexpr int kPhysicsEventTypeCount = 7;
const char* eventTypeName(PhysicsEventType type);
bool isTriggerEvent(PhysicsEventType type);

// Suelo valido para apoyar los pies con IK: lo estatico o cinematico del
// escenario. No cuentan el propio personaje (su capsula, su modelo, sus
// armas, ni los colliders que cuelgan del mismo Character Controller o
// Rigidbody aunque esten en otra rama), otros personajes (su capsula), los
// ragdolls ni los objetos dinamicos (una caja que rueda, un cuerpo caido):
// los pies acababan pisando al rival o a si mismos y el cuerpo subia por el aire.
bool isFootGround(const ecs::Entity& hit, const ecs::Entity& self);

class PhysicsSystem;
// El rayo de los pies (IK): el impacto mas cercano que es suelo para `self`
// (isFootGround), sin contar los que empiezan dentro de algo (el pie metido en
// una pared o un escalon mas alto que el rayo: daba un impacto a distancia 0
// y el pie saltaba hacia arriba) ni paredes o techos (normal casi horizontal).
bool footGroundRaycast(const PhysicsSystem& physics, const core::Vec3& origin, const core::Vec3& direction,
                       float max_distance, core::Vec3& point, core::Vec3& normal, const ecs::Entity& self);
// ¿Pisa suelo el personaje de `self`? (el Character Controller de `self` o
// de un antepasado): 1 si, 0 en el aire, -1 no se sabe (no tiene o la fisica
// no esta en marcha). Para el IK de los pies.
int characterSupport(const PhysicsSystem& physics, const ecs::Entity& self);

struct PhysicsEvent {
    PhysicsEventType type = PhysicsEventType::CollisionEnter;
    ecs::Entity a;  // Collision: uno de los dos; Trigger: el trigger; Particle: el emisor
    ecs::Entity b;  // el otro
    // Contacto (Enter y Stay de colisiones y particulas; en Exit, el ultimo
    // conocido). La normal apunta de `a` hacia `b`.
    core::Vec3 point{};
    core::Vec3 normal{};
    core::Vec3 relative_velocity{};  // velocidad de b respecto a a en el punto
    float penetration = 0.0f;        // metros
    int contact_count = 0;           // puntos del contacto
    std::uint64_t step = 0;          // numero de paso fisico

    // El mismo evento visto desde `b` (a y b cambiados, la normal y la
    // velocidad relativa invertidas).
    PhysicsEvent flipped() const;
};

// --- Consultas ----------------------------------------------------------------

enum class QueryTriggers : int {
    UseGlobal = 0,  // PhysicsSettings::queries_hit_triggers
    Collide,        // tambien tocan triggers
    Ignore,         // solo colliders solidos
};

struct QueryFilter {
    std::uint32_t layer_mask = kDefaultRaycastLayers;
    QueryTriggers triggers = QueryTriggers::UseGlobal;
    ecs::Entity ignore;  // no tocar esta entidad (p. ej. quien dispara)
    bool record = true;  // se guarda para los gizmos (setRecordQueries)
};

struct RaycastHit {
    ecs::Entity entity;
    core::Vec3 point{};
    core::Vec3 normal{};
    float distance = 0.0f;
    bool trigger = false;
    int layer = 0;
};

// Consulta registrada para dibujarla (gizmos del editor).
struct QueryDebug {
    enum class Kind { Ray, SphereCast, OverlapSphere, OverlapBox } kind = Kind::Ray;
    core::Vec3 origin{};
    core::Vec3 end{};           // donde acaba el rayo (o el punto tocado)
    core::Vec3 extents{};       // radio (x) o semiejes de la caja
    core::Quat rotation{};
    bool hit = false;
    core::Vec3 hit_point{};
    core::Vec3 hit_normal{};
    int hits = 0;               // overlaps: cuantos
};

// --- Rigidbody -----------------------------------------------------------------

enum class ForceMode : int {
    Force = 0,       // N, continua (depende de la masa y del paso)
    Acceleration,    // m/s2, continua (no depende de la masa)
    Impulse,         // N*s, de golpe (depende de la masa)
    VelocityChange,  // m/s, de golpe (no depende de la masa)
};

// Punto de contacto para los gizmos (del ultimo paso).
struct ContactDebug {
    core::Vec3 point{};
    core::Vec3 normal{};
    bool trigger = false;
};

struct PhysicsStats {
    std::uint32_t bodies = 0;
    std::uint32_t active_bodies = 0;
    std::uint32_t contact_pairs = 0;
    std::uint32_t trigger_pairs = 0;
    std::uint64_t steps = 0;
    float step_milliseconds = 0.0f;  // del ultimo update (todos sus pasos)
};

class PhysicsSystem {
public:
    PhysicsSystem();
    ~PhysicsSystem();
    PhysicsSystem(const PhysicsSystem&) = delete;
    PhysicsSystem& operator=(const PhysicsSystem&) = delete;

    // Se aplican al momento (gravedad, capas) o al siguiente start()
    // (max_bodies, hilos).
    void setSettings(const PhysicsSettings& settings);
    const PhysicsSettings& settings() const;

    // Geometria de los MeshCollider: la de la pieza del MeshRenderer de la
    // entidad, en el espacio local de la entidad. Con el renderizador en
    // marcha, las piezas dibujadas ya se movieron a la escena de CramionFX (en
    // el AssetManager quedan vacias): el editor y el juego conectan aqui
    // RenderSync::collisionModelData(entity, scene). Sin proveedor (o si
    // devuelve nullptr) se pide al AssetManager.
    using MeshProvider = std::function<const asset::ModelData*(ecs::Entity)>;
    void setMeshProvider(MeshProvider provider);
    // La misma malla cuando se sabe sin mas que leer (RenderSync::actorModelData): se
    // llama desde varios hilos a la vez, en cada frame y con cada Mesh Collider. nullptr
    // = no se sabe, y se pregunta al proveedor en el hilo principal. Sin ella, a todos.
    void setMeshPeek(MeshProvider peek);
    void setAssetManager(assets::AssetManager* manager);
    // La malla del MeshRenderer de `entity` como la ve un MeshCollider (el
    // proveedor y, si no, el AssetManager), o nullptr. Hilo principal.
    const asset::ModelData* modelData(ecs::Entity entity) const;
    // Datos de los terrenos (componente Terrain con colision): su collider es
    // un campo de alturas. Se rehace cuando sube TerrainData::collisionVersion.
    using TerrainProvider = std::function<std::shared_ptr<const terrain::TerrainData>(ecs::Entity)>;
    void setTerrainProvider(TerrainProvider provider);

    // Geometria estatica sin entidad (los mundos de bloques): una malla por
    // clave, `triangles` = lista de triangulos (3 puntos, antihorarios vistos
    // desde fuera) relativos a `origin`. Sobrevive a stop()/start(): se crea
    // de nuevo en cada mundo fisico. Choca como el suelo (sin eventos) y los
    // rayos la tocan (hit.entity vacia).
    void setStaticMesh(std::uint64_t key, const core::Vec3& origin, std::vector<core::Vec3> triangles, int layer = 0);
    void removeStaticMesh(std::uint64_t key);
    void clearStaticMeshes();
    std::size_t staticMeshCount() const;

    // Crea el mundo fisico y los cuerpos. stop() lo destruye todo. La primera
    // sincronizacion tras start() crea todo al momento (terrenos incluidos).
    void start(ecs::World& world);
    void stop();
    bool running() const;
    // Los colliders de terreno se rehacen en un hilo de fondo (CVar
    // physics.AsyncTerrain): el cuerpo viejo se queda hasta que llega el nuevo.
    // flushPendingTerrain() BLOQUEA hasta terminar los que estan en marcha y
    // hace que la siguiente sincronizacion (update) cree al momento todos los
    // terrenos (y modelos de MeshCollider) que falten. Para cargas que no
    // pueden esperar (loadNow del Player, empezar Play); no en cada frame.
    void flushPendingTerrain();
    // Empieza ya los colliders de los terrenos del mundo, en otros hilos: mientras se
    // carga lo demas, antes de start(). La primera sincronizacion los recoge (los que no
    // valgan se hacen entonces, como siempre).
    void prepareTerrain(ecs::World& world);
    // Colliders de terreno haciendose ahora mismo (estadisticas).
    std::size_t pendingTerrainCount() const;
    // Origen flotante (ecs/FloatingOrigin.h): el mundo se desplazo -offset;
    // todos los cuerpos de Jolt (con su velocidad) y lo que guarda en coordenadas del mundo se mueve igual.
    void shiftOrigin(const core::Vec3& offset);


    // Lleva el mundo fisico al World y, si `simulate`, avanza `delta_seconds`
    // en pasos fijos (acumulador) y vuelca los resultados en los Transform.
    // Devuelve los pasos dados.
    int update(ecs::World& world, float delta_seconds, bool simulate = true);
    // Sincronizacion incremental en edicion (update con simulate = false y
    // CVar physics.IncrementalEditSync): solo se mira lo que se movio
    // (Transform::version) y una tanda rotatoria por frame. Quien cambia un
    // componente sin mover la entidad (Inspector, deshacer, MCP) lo avisa:
    // touchEdit la mira en la siguiente sincronizacion y touchAllEdit hace
    // una pasada completa (como antes en cada frame). Simulando no hace falta.
    void touchEdit(entt::entity entity);
    void touchAllEdit();
    // Un unico paso fijo (el boton "Paso" del modo Play en pausa).
    void singleStep(ecs::World& world);
    // Segundos de fisica simulados desde start() (pasos fijos dados por su
    // duracion). No depende de los FPS: sirve para medir velocidades reales.
    double simulatedTime() const;
    // Segundos de tiempo real que la fisica tiro desde la ultima llamada
    // (max_substeps o frames de mas de 0,25 s) y la vuelve a poner a 0.
    float takeDroppedTime();

    // --- Consultas (filtradas por capas; ver QueryFilter) ---
    bool raycast(const core::Vec3& origin, const core::Vec3& direction, float max_distance,
                 RaycastHit& hit, const QueryFilter& filter = {}) const;
    // Todos los que toca, del mas cercano al mas lejano.
    std::vector<RaycastHit> raycastAll(const core::Vec3& origin, const core::Vec3& direction,
                                       float max_distance, const QueryFilter& filter = {}) const;
    // Una esfera que avanza por el rayo: el primero que toca.
    bool sphereCast(const core::Vec3& origin, float radius, const core::Vec3& direction,
                    float max_distance, RaycastHit& hit, const QueryFilter& filter = {}) const;
    // Entidades cuyos cuerpos solapan una esfera / una caja.
    std::vector<ecs::Entity> overlapSphere(const core::Vec3& center, float radius,
                                           const QueryFilter& filter = {}) const;
    std::vector<ecs::Entity> overlapBox(const core::Vec3& center, const core::Vec3& half_extents,
                                        const core::Quat& rotation,
                                        const QueryFilter& filter = {}) const;
    // Barridos como los de Unity (Physics.BoxCast, CapsuleCast, *CastAll):
    // la forma avanza `max_distance` por `direction`; el primer impacto o
    // todos (uno por cuerpo, del mas cercano al mas lejano). Lo que ya toca
    // al salir da distancia 0. La capsula va por los centros de sus dos
    // semiesferas (point1, point2) y su radio.
    std::vector<RaycastHit> sphereCastAll(const core::Vec3& origin, float radius, const core::Vec3& direction,
                                          float max_distance, const QueryFilter& filter = {}) const;
    bool boxCast(const core::Vec3& center, const core::Vec3& half_extents, const core::Quat& rotation,
                 const core::Vec3& direction, float max_distance, RaycastHit& hit, const QueryFilter& filter = {}) const;
    std::vector<RaycastHit> boxCastAll(const core::Vec3& center, const core::Vec3& half_extents,
                                       const core::Quat& rotation, const core::Vec3& direction, float max_distance,
                                       const QueryFilter& filter = {}, bool all = true) const;
    bool capsuleCast(const core::Vec3& point1, const core::Vec3& point2, float radius, const core::Vec3& direction,
                     float max_distance, RaycastHit& hit, const QueryFilter& filter = {}) const;
    std::vector<RaycastHit> capsuleCastAll(const core::Vec3& point1, const core::Vec3& point2, float radius,
                                           const core::Vec3& direction, float max_distance,
                                           const QueryFilter& filter = {}, bool all = true) const;
    std::vector<ecs::Entity> overlapCapsule(const core::Vec3& point1, const core::Vec3& point2, float radius,
                                            const QueryFilter& filter = {}) const;

    // Guarda las ultimas consultas para dibujarlas (gizmos). Las que llevan
    // QueryFilter::record = false (las de las particulas) no se guardan.
    void setRecordQueries(bool record);
    const std::vector<QueryDebug>& recordedQueries() const;
    void clearRecordedQueries();

    // --- Rigidbody (dinamicos; en los demas no hacen nada) ---
    core::Vec3 linearVelocity(ecs::Entity entity) const;

    // --- Vehiculos (componentes Vehicle + WheelCollider) ---
    // Acelerador -1..1 (negativo = marcha atras), direccion -1..1 (derecha +),
    // freno y freno de mano 0..1. Hasta que se vuelva a llamar.
    void setVehicleInput(ecs::Entity vehicle, float throttle, float steering, float brake, float handbrake);
    // Los que tienen "Conducir con teclado" (W/S, A/D, Espacio).
    void driveVehiclesWithKeyboard(ecs::World& world, bool forward, bool back, bool left, bool right, bool handbrake);
    // Los que conduce el jugador con "Usar Input Actions": la accion de
    // conducir (Vec2), freno de mano, freno y cambio manual. Se llama despues
    // de driveVehiclesWithKeyboard (manda sobre ella en esos vehiculos).
    void driveVehiclesWithActions(ecs::World& world, const input::InputMapper& mapper);
    // Cambio manual: -1 atras, 0 punto muerto, 1..n. En automatico no hace nada.
    void setVehicleGear(ecs::Entity vehicle, int gear);
    void shiftVehicleGear(ecs::Entity vehicle, int delta);
    struct VehicleState {
        bool valid = false;
        float speed_kmh = 0.0f;          // velocidad (siempre positiva)
        float forward_speed_kmh = 0.0f;  // con signo: negativa marcha atras
        float rpm = 0.0f;
        float rpm_fraction = 0.0f;       // 0 = ralenti, 1 = maximo (cuentarrevoluciones)
        int gear = 0;                    // -1 atras, 0 punto muerto, 1..n
        int gear_count = 0;
        bool automatic = true;
        bool shifting = false;           // cambiando de marcha
        int wheels_on_ground = 0;
        int wheel_count = 0;
        float throttle = 0.0f, steering = 0.0f, brake = 0.0f, handbrake = 0.0f;  // entrada aplicada
        float skid = 0.0f;               // 0..1: lo que mas derrapa una rueda en el suelo
    };
    VehicleState vehicleState(ecs::Entity vehicle) const;
    struct WheelState {
        bool valid = false;
        bool contact = false;
        ecs::Entity wheel;               // la entidad del WheelCollider
        ecs::Entity ground;              // lo que pisa (vacia: suelo sin entidad o nada)
        core::Vec3 contact_point{};
        core::Vec3 contact_normal{0.0f, 1.0f, 0.0f};
        float suspension_length = 0.0f;  // m
        float compression = 0.0f;        // 0 = colgando, 1 = tope
        float rpm = 0.0f;
        float steer_degrees = 0.0f;
        float longitudinal_slip = 0.0f;  // deslizamiento adelante (0 = rueda en sincronia)
        float lateral_slip_degrees = 0.0f;
        float skid = 0.0f;               // 0..1 (pasado el pico de la curva de friccion)
    };
    WheelState wheelState(ecs::Entity vehicle, int index) const;

    // --- Destruccion (componente Destructible, Destruction.h) ---
    DestructionSystem& destruction();
    void setLinearVelocity(ecs::Entity entity, const core::Vec3& velocity);
    core::Vec3 angularVelocity(ecs::Entity entity) const;
    void setAngularVelocity(ecs::Entity entity, const core::Vec3& velocity);
    void addForce(ecs::Entity entity, const core::Vec3& force, ForceMode mode = ForceMode::Force);
    void addForceAtPosition(ecs::Entity entity, const core::Vec3& force, const core::Vec3& position,
                            ForceMode mode = ForceMode::Force);
    void addTorque(ecs::Entity entity, const core::Vec3& torque, ForceMode mode = ForceMode::Force);
    // Compatibilidad: addForce(..., ForceMode::Impulse).
    void addImpulse(ecs::Entity entity, const core::Vec3& impulse);
    bool isSleeping(ecs::Entity entity) const;
    void wakeUp(ecs::Entity entity);
    void sleep(ecs::Entity entity);
    bool hasBody(ecs::Entity entity) const;
    // Que dos objetos no choquen entre si (Physics.IgnoreCollision de Unity):
    // el cuerpo de cada uno (la entidad con el Rigidbody o los colliders) y,
    // si es un Character Controller, su capsula. ignore = false lo deshace.
    // Se olvida al parar (stop()).
    void ignoreCollision(ecs::Entity a, ecs::Entity b, bool ignore = true);
    bool collisionIgnored(ecs::Entity a, ecs::Entity b) const;
    // Centro de masas en el mundo.
    core::Vec3 centerOfMass(ecs::Entity entity) const;

    // --- Character Controller (componente CharacterController) ---
    // Bits de lo que toco el ultimo movimiento (CollisionFlags de Unity).
    enum CharacterCollision : std::uint32_t { kCollidedSides = 1, kCollidedAbove = 2, kCollidedBelow = 4 };
    enum class CharacterGround : int { OnGround = 0, OnSteepGround, NotSupported, InAir };
    struct CharacterState {
        bool valid = false;
        bool grounded = false;      // de pie sobre algo no demasiado empinado
        CharacterGround ground_state = CharacterGround::InAir;
        bool crouching = false;
        core::Vec3 velocity{};       // m/s (la del ultimo paso)
        core::Vec3 ground_normal{0.0f, 1.0f, 0.0f};
        core::Vec3 ground_point{};
        core::Vec3 ground_velocity{};  // la plataforma bajo los pies
        ecs::Entity ground;         // sobre que esta (vacia si nada o sin entidad)
        std::uint32_t collision_flags = 0;  // CharacterCollision
        int jumps_used = 0;
    };
    CharacterState characterState(ecs::Entity character) const;
    bool isCharacter(ecs::Entity entity) const;
    // Move de Unity: mueve ya `displacement` metros chocando y deslizando
    // (sube escalones, respeta la pendiente maxima). Sin gravedad. Devuelve
    // los CharacterCollision tocados.
    std::uint32_t moveCharacter(ecs::World& world, ecs::Entity character, const core::Vec3& displacement);
    // Movimiento integrado: direccion deseada en el mundo (longitud 0..1, la
    // Y se ignora), correr. Hasta que se vuelva a llamar.
    void setCharacterInput(ecs::Entity character, const core::Vec3& direction, bool run = false);
    // Salta (con el tiempo coyote y los saltos seguidos del componente).
    // height < 0: la del componente. false si no puede saltar ahora.
    bool characterJump(ecs::Entity character, float height = -1.0f);
    // Agacharse: si no cabe de pie al levantarse, sigue agachado hasta que quepa.
    void setCharacterCrouch(ecs::Entity character, bool crouch);
    // Velocidad (en Manual se mantiene; en Integrado es la de partida: la
    // gravedad y la entrada la cambian). Sirve para empujones y saltos.
    void setCharacterVelocity(ecs::Entity character, const core::Vec3& velocity);
    void addCharacterVelocity(ecs::Entity character, const core::Vec3& velocity);
    // Los que tienen "Mover con teclado": direcciones relativas a la camara
    // (camera_forward en el mundo, se usa su proyeccion horizontal; (0,0,0) =
    // la camara principal de la escena).
    struct CharacterKeys {
        bool forward = false, back = false, left = false, right = false;
        bool run = false, jump = false, crouch = false;
        core::Vec3 camera_forward{};
    };
    void driveCharactersWithKeyboard(ecs::World& world, const CharacterKeys& keys);

    // --- Eventos ---
    using EventCallback = std::function<void(const PhysicsEvent&)>;
    // Los del ultimo update() (se vacia al empezar cada update).
    const std::vector<PhysicsEvent>& events() const;
    int addListener(EventCallback callback);
    int addEntityListener(ecs::Entity entity, EventCallback callback);
    void removeListener(int id);
    // Para otros sistemas (las particulas): lo anade a events() y avisa a los
    // oyentes.
    void reportEvent(const PhysicsEvent& event);

    // --- Juntas (FixedJoint, HingeJoint... de Joints.h) ---
    // Se rompio una junta (por fuerza o con breakJoint); en el hilo de update().
    using JointBreakCallback = std::function<void(const JointBreakEvent&)>;
    int addJointBreakListener(JointBreakCallback callback);
    void removeJointBreakListener(int id);
    // Rompe ya una junta de la entidad (type: static_cast<int>(JointType); -1
    // = todas). Avisa a los oyentes. false si no habia ninguna sin romper.
    bool breakJoint(ecs::Entity entity, int type = -1);
    // Una junta rota vuelve a unir en el siguiente paso (con su pose de partida).
    bool repairJoint(ecs::Entity entity, int type = -1);
    JointState jointState(ecs::Entity entity, JointType type) const;
    // Las juntas para dibujarlas (gizmos): en Play, donde estan sus anclajes.
    std::vector<JointDebug> jointDebug(ecs::World& world) const;
    std::size_t activeJointCount() const;

    // --- Depuracion ---
    // Contactos del ultimo paso (para dibujarlos).
    const std::vector<ContactDebug>& contactPoints() const;
    // Triangulos (en el mundo) de la forma que usa la fisica para la entidad
    // (solido y trigger). false si no tiene cuerpo. Tope de triangulos.
    bool bodyTriangles(ecs::Entity entity, std::vector<core::Vec3>& triangles,
                       std::size_t max_triangles = 20000) const;

    // --- Ajustar colliders a la malla (como Unity) ---
    // AABB en el espacio local de la entidad de la malla de su MeshRenderer
    // (la pieza del modelo o la malla creada por codigo); si no tiene, el de
    // las mallas de todos sus descendientes. No necesita el mundo en marcha.
    bool localMeshBounds(ecs::Entity entity, core::Vec3& min, core::Vec3& max) const;
    // localMeshBounds + fitColliderToBounds (PhysicsComponents.h). `only`:
    // solo ese tipo de collider. false si no hay malla o collider ajustable.
    bool fitColliderToMesh(ecs::Entity entity, const std::string& only = {}) const;
    PhysicsStats stats() const;
    std::uint32_t bodyCount() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace cramion::physics

#endif  // CRAMION_CORE_PHYSICS_SYSTEM_H
