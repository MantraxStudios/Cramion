#ifndef CRAMION_CORE_NAVIGATION_H
#define CRAMION_CORE_NAVIGATION_H

// Navegacion (navmesh) como la de Unreal Engine, con Recast/Detour (la misma
// biblioteca que usa Unreal):
//
//   NavMeshBounds   el volumen (NavMeshBoundsVolume): dentro se genera la
//                   malla de navegacion. Sin ninguno no hay navmesh. Caja
//                   alineada con los ejes del mundo (posicion y escala de la
//                   entidad por `size`; el giro no cuenta).
//   NavModifier     volumen modificador (NavModifierVolume): caja que quita la
//                   navegacion de su interior (Bloquear, como NavArea_Null),
//                   la encarece (Evitar: los caminos la rodean si pueden, como
//                   NavArea_Obstacle) o marca un area del proyecto (Agua,
//                   Barro...: su coste y la mascara de cada agente). Gira en Y.
//   NavMeshLink     enlace fuera de malla (Off-Mesh Link / NavLinkProxy): de un
//                   punto a otro aunque no haya suelo entre ellos (saltar un
//                   hueco, bajar de un muro, una escalera). Los agentes lo
//                   cruzan en linea recta y avisan con OnNavLinkStart y
//                   OnNavLinkEnd (animaciones de salto o de escalada).
//   NavAgent        lo que se mueve por la malla (el CharacterMovement +
//                   AIController de Unreal): moveTo(destino), velocidad,
//                   aceleracion, evitar a los demas agentes (DetourCrowd), su
//                   tipo de agente y sus costes o mascara de areas.
//
// La malla sale de la GEOMETRIA DE COLISION (como en Unreal, no de lo que se
// dibuja): los colliders de caja, esfera, capsula, malla y plano y los
// terrenos con colision. No cuentan los triggers, los Rigidbody dinamicos ni
// los agentes (y sus hijos).
//
// Generacion en tiempo real ("Runtime Generation: Dynamic" de Unreal): la
// malla esta dividida en baldosas (tiles) y al mover, crear o borrar un
// collider solo se rehacen las baldosas que toca, en hilos de fondo, sin
// parar el editor ni el juego. Funciona igual en el editor, en Play y en el
// juego exportado.
//
// Malla horneada (3.0): <escena>.crnav guarda las baldosas generadas (todas
// las de cada tipo de agente) con el hash de lo que entro en cada una. Al
// arrancar, una baldosa cuyas entradas no cambiaron se carga del archivo en
// vez de generarse; las demas se generan como siempre. Ver loadBaked.
//
// Varios tipos de agente (3.0): una malla por tipo (radio, altura, escalon y
// pendiente propios), cada NavAgent elige el suyo y cada tipo tiene su
// multitud. Sin tipos extra todo va como antes (un solo tipo).
//
// Ajustes del proyecto (los tipos de agente, las areas y la resolucion de la
// malla) en ProjectSettings/Navigation.json.

#include "CramionCore/ecs/Reflection.h"
#include "CramionCore/ecs/World.h"

#include <CramionFX/core/Math.h>

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace cramion::asset {
struct ModelData;
}
namespace cramion::terrain {
class TerrainData;
}
namespace cramion::physics {
class PhysicsSystem;
}

namespace cramion::navigation {

// --- Areas -------------------------------------------------------------------
//
// 16 areas por proyecto (como las de Unity): 0 "Suelo" (lo normal, coste 1),
// 1 "Evitar" (el de los modificadores de antes, coste avoid_cost) y 2..15 las
// de la tabla del proyecto (NavigationSettings::areas, nombre y coste). Cada
// agente puede cambiar el coste de un area o no pisarla (mascara).
inline constexpr int kNavAreaCount = 16;
inline constexpr int kNavAreaGround = 0;
inline constexpr int kNavAreaAvoid = 1;
inline constexpr int kNavFirstProjectArea = 2;
inline constexpr std::uint32_t kNavAllAreas = 0xFFFFu;

// --- Componentes -------------------------------------------------------------

struct NavMeshBounds {
    core::Vec3 size{40.0f, 12.0f, 40.0f};  // metros (por la escala de la entidad)

    void reflect(ecs::PropertyVisitor& v);
};

// Custom (3.0): el area del proyecto que dice NavModifier::area_name.
enum class NavArea : int { Block = 0, Avoid = 1, Custom = 2 };

struct NavModifier {
    core::Vec3 size{4.0f, 4.0f, 4.0f};  // metros (por la escala de la entidad)
    NavArea area = NavArea::Block;
    // Con area = Custom: el nombre del area del proyecto que marca (si ya no
    // existe en la tabla, el modificador no hace nada).
    std::string area_name;

    void reflect(ecs::PropertyVisitor& v);
};

// Coste o mascara de un area para un agente (NavAgent::areas).
struct NavAreaOverride {
    std::string area;      // "Suelo", "Evitar" o una del proyecto
    bool walkable = true;  // false: el agente no la pisa (como la mascara de areas de Unity)
    float cost = -1.0f;    // >= 0: su coste para este agente; < 0: el del proyecto

    void reflect(ecs::PropertyVisitor& v);
};

struct NavAgent {
    float speed = 3.5f;           // m/s
    float acceleration = 12.0f;   // m/s^2
    float radius = 0.35f;         // para esquivar a otros agentes
    float height = 1.8f;
    float stopping_distance = 0.15f;  // llega cuando esta a esta distancia
    bool rotate_to_movement = true;   // mira hacia donde camina (en Y)
    float turn_speed = 540.0f;        // grados por segundo
    bool avoidance = true;            // esquiva a los demas agentes
    float base_offset = 0.0f;         // altura del pivote sobre la malla
    // 3.0: tipo de agente del proyecto (vacio o desconocido = el principal) y
    // sus costes o areas prohibidas.
    std::string agent_type;
    std::vector<NavAreaOverride> areas;

    void reflect(ecs::PropertyVisitor& v);
};

// Enlace fuera de malla (3.0; NavMeshLink de Unity, NavLinkProxy de Unreal).
// `start` y `end` son locales a la entidad (siguen su posicion, giro y
// escala). Con `width` > 0 se puede cruzar por cualquier punto de un tramo
// de ese ancho (varias conexiones, una por metro, hasta 8).
struct NavMeshLink {
    core::Vec3 start{0.0f, 0.0f, -1.0f};
    core::Vec3 end{0.0f, 0.0f, 1.0f};
    float width = 0.0f;         // m
    bool bidirectional = true;  // false: solo de start a end
    std::string area;           // vacio = "Suelo"
    float cost = -1.0f;         // por metro; < 0 = el coste de su area

    void reflect(ecs::PropertyVisitor& v);
};

// Registra NavMeshBounds, NavModifier, NavAgent y NavMeshLink (idempotente).
void registerNavigationComponents();

// --- Ajustes del proyecto -------------------------------------------------------

// Un tipo de agente extra (el "Supported Agent" de Unreal, el Agent Type de Unity).
struct NavAgentType {
    std::string name;
    float radius = 0.35f;
    float height = 1.8f;
    float max_step_height = 0.45f;
    float max_slope = 45.0f;
};

// Un area de la tabla del proyecto (indice 2 en adelante).
struct NavAreaType {
    std::string name;
    float cost = 1.0f;
};

struct NavigationSettings {
    // El agente para el que se genera la malla (el "Supported Agent" de Unreal).
    float agent_radius = 0.35f;     // distancia a las paredes
    float agent_height = 1.8f;      // altura libre minima
    float max_step_height = 0.45f;  // escalones que sube
    float max_slope = 45.0f;        // grados de pendiente que sube

    // Resolucion.
    float cell_size = 0.15f;       // metros (horizontal): menos = mas detalle
    float cell_height = 0.10f;     // metros (vertical)
    int tile_size = 64;            // celdas por lado de cada baldosa
    float min_region_area = 2.0f;  // m^2: islas mas pequenas se quitan
    float detail_sample_distance = 6.0f;  // en celdas: ajuste de la malla al relieve
    float detail_max_error = 1.0f;        // en celdas de altura

    float avoid_cost = 10.0f;  // coste de las zonas "Evitar" (1 = como el suelo)
    int max_agents = 256;
    bool runtime_generation = true;  // rehacer al cambiar la escena (en Play y en el juego)
    int build_threads = 0;           // 0 = automatico

    // --- 3.0 (sin nada de esto, todo como antes) ---
    std::string agent_name = "Humanoide";  // nombre del tipo principal (el de agent_*)
    std::vector<NavAgentType> agent_types;  // tipos extra: una malla por tipo
    std::vector<NavAreaType> areas;         // areas del proyecto (hasta 14: indices 2..15)

    // Lo que cambia la malla (no el coste ni los agentes).
    bool sameGeometry(const NavigationSettings& o) const;
    float tileWorldSize() const { return cell_size * static_cast<float>(tile_size); }

    // Tipos de agente: 0 = el principal (agent_*), 1.. = agent_types.
    int agentTypeCount() const { return 1 + static_cast<int>(agent_types.size()); }
    NavAgentType agentType(int index) const;
    // Indice del tipo por su nombre ("" = 0); -1 si no existe.
    int findAgentType(std::string_view name) const;
    // Los ajustes con el agente de ese tipo (radio, altura, escalon, pendiente).
    NavigationSettings forAgentType(int index) const;
    // Areas: indice 0..15 por su nombre ("" = Suelo); -1 si no existe.
    int findArea(std::string_view name) const;
    std::string areaName(int index) const;  // "" si el hueco no se usa
    float areaCost(int index) const;
};

bool loadNavigationSettings(const std::filesystem::path& file, NavigationSettings& settings);
bool saveNavigationSettings(const std::filesystem::path& file, const NavigationSettings& settings);

// <escena>.crnav: la malla horneada de una escena (junto al .crscene).
std::filesystem::path navMeshFile(const std::filesystem::path& scene_file);

// --- Sistema -------------------------------------------------------------------

struct NavPathPoint {
    core::Vec3 position{};
};

struct NavStats {
    int tiles = 0;          // baldosas con malla
    int polygons = 0;
    int pending_tiles = 0;  // en cola o generandose
    int agents = 0;
    float last_tile_ms = 0.0f;  // ultima baldosa generada
    std::size_t memory_bytes = 0;
    // 3.0
    int baked_tiles = 0;  // de ellas, cargadas del .crnav (sin generar)
    int links = 0;        // conexiones de los NavMeshLink metidas en la malla
};

// Malla para verla en el editor (verde, como la tecla P de Unreal): los
// triangulos de la malla de detalle (un poco por encima del suelo) y el
// borde de la zona navegable. `version` sube con cada cambio.
struct NavDebugMesh {
    std::vector<core::Vec3> triangles;  // de 3 en 3
    std::vector<std::uint8_t> triangle_area;  // una por triangulo: el area (0 suelo, 1 evitar, 2.. del proyecto)
    std::vector<core::Vec3> edges;      // de 2 en 2
    std::uint64_t version = 0;
    std::vector<core::Vec3> links;      // 3.0: conexiones de los NavMeshLink en la malla (de 2 en 2)
};

// Filtro de una consulta: el tipo de agente, las areas que se pueden pisar
// y los costes (como el NavMeshQueryFilter de Unity).
struct NavFilter {
    int agent_type = 0;                      // NavigationSettings::findAgentType
    std::uint32_t area_mask = kNavAllAreas;  // bit i = el area i se puede pisar
    std::array<float, kNavAreaCount> area_costs;  // < 0: el del proyecto
    NavFilter() { area_costs.fill(-1.0f); }
};

// Un agente empieza o termina de cruzar un NavMeshLink (OnNavLinkStart /
// OnNavLinkEnd para los scripts).
struct NavLinkEvent {
    bool start = true;
    entt::entity agent = entt::null;
    Uuid link;                   // la entidad del NavMeshLink
    core::Vec3 from{};           // donde empieza el tramo (mundo)
    core::Vec3 to{};             // donde acaba
    int area = kNavAreaGround;
};

// Resultado de guardar o leer la malla horneada.
struct NavBakeReport {
    int tiles = 0;              // baldosas guardadas (o leidas)
    int agent_types = 0;
    std::size_t bytes = 0;      // tamano del archivo
    std::uint64_t inputs_hash = 0;
    std::string file;
};

// Lo que se aprovecho del .crnav leido (loadBaked).
struct NavBakeStatus {
    bool loaded = false;      // hay un .crnav leido
    int file_tiles = 0;       // baldosas que trae
    int reused = 0;           // cargadas tal cual (sus entradas no cambiaron)
    int rebuilt = 0;          // generadas porque sus entradas ya no coinciden
    std::uint64_t inputs_hash = 0;
    std::string file;
};

class NavigationSystem {
public:
    NavigationSystem();
    ~NavigationSystem();
    NavigationSystem(const NavigationSystem&) = delete;
    NavigationSystem& operator=(const NavigationSystem&) = delete;

    // Cambiar la resolucion o el agente rehace toda la malla.
    void setSettings(const NavigationSettings& settings);
    const NavigationSettings& settings() const;

    // Geometria de los MeshCollider y terrenos: los mismos proveedores que la
    // fisica (PhysicsSystem::setMeshProvider / setTerrainProvider).
    using MeshProvider = std::function<const asset::ModelData*(ecs::Entity)>;
    using TerrainProvider = std::function<std::shared_ptr<const terrain::TerrainData>(ecs::Entity)>;
    void setMeshProvider(MeshProvider provider);
    void setTerrainProvider(TerrainProvider provider);
    // Agentes con Rigidbody dinamico: se mueven por velocidad (si no, por el Transform).
    void setPhysics(physics::PhysicsSystem* physics);

    // Cada frame: busca cambios en la escena, lanza las baldosas afectadas en
    // los hilos de fondo y mete las terminadas. `simulate_agents`: mueve los
    // agentes (Play / juego). Con `rebuild` = false (Runtime Generation
    // desactivada) la malla no cambia.
    void update(ecs::World& world, float delta_seconds, bool simulate_agents, bool rebuild = true);

    // Espera a que no quede ninguna baldosa pendiente (pruebas, cargar un
    // nivel). Hace update() sin agentes mientras espera.
    void waitForBuild(ecs::World& world, float timeout_seconds = 30.0f);
    // Tira la malla y la vuelve a generar entera (sin la malla horneada leida).
    void rebuildAll();
    // Sin malla, sin agentes ni cache (al cambiar de escena). La malla
    // horneada leida se queda (solo vale para baldosas con las mismas
    // entradas): la cambia el siguiente loadBaked.
    void clear();
    // Quita los agentes (al salir de Play); la malla se queda.
    void resetAgents();

    bool ready() const;  // hay alguna baldosa
    bool building() const;
    NavStats stats() const;
    const NavDebugMesh& debugMesh() const;

    // --- Consultas (mundo) ---
    // Camino por la malla (puntos de giro, del inicio al final). false si no
    // hay. `partial`: si el destino no se alcanza, hasta lo mas cerca.
    // Origen flotante (ecs/FloatingOrigin.h): el mundo se desplazo -offset.
    // La malla no se rehace: vive en su propio espacio y las consultas
    // convierten al entrar y al salir.
    void shiftOrigin(const core::Vec3& offset);
    // Lo que hay que sumar a debugMesh() para llevarlo al espacio del mundo.
    core::Vec3 navToLocal() const;

    bool findPath(const core::Vec3& from, const core::Vec3& to, std::vector<core::Vec3>& path,
                  bool* partial = nullptr) const;
    // Punto de la malla mas cercano (buscando `extent` m alrededor).
    bool projectPoint(const core::Vec3& point, core::Vec3& result, float extent = 2.0f) const;
    // Punto al azar de la malla a menos de `radius` de `center`.
    bool randomPoint(const core::Vec3& center, float radius, core::Vec3& result) const;
    // Linea recta por la malla: false si choca con un borde (`hit` = donde).
    bool raycast(const core::Vec3& from, const core::Vec3& to, core::Vec3* hit = nullptr) const;

    // --- Agentes (NavAgent) ---
    // Se guarda aunque la malla aun no este lista: arranca en cuanto lo este.
    bool moveTo(ecs::Entity agent, const core::Vec3& target);
    void stop(ecs::Entity agent);
    bool isMoving(ecs::Entity agent) const;
    float remainingDistance(ecs::Entity agent) const;  // por el camino
    core::Vec3 agentVelocity(ecs::Entity agent) const;
    // Esquinas del camino actual del agente (para verlo en el editor).
    std::vector<core::Vec3> agentPath(ecs::Entity agent) const;

    // --- 3.0: malla horneada (<escena>.crnav) ---
    // Lee el .crnav: desde ahora, una baldosa que haya que generar y cuyo
    // hash de entradas (la geometria, volumenes, modificadores y enlaces que
    // la tocan, los ajustes de su tipo de agente) coincida con el del archivo
    // se carga de el tal cual (al momento); las que no, se generan como
    // siempre. Sustituye lo leido antes (sin archivo, o si no se puede leer:
    // nada; `error` dice por que). Devuelve si lo leyo.
    bool loadBaked(const std::filesystem::path& file, std::string* error = nullptr);
    // Guarda en `file` la malla de ahora (todas las baldosas generadas de
    // todos los tipos, con el hash de sus entradas; zstd). Lo que esta a
    // medio generar no entra: llama antes a waitForBuild. Las baldosas del
    // archivo anterior que ahora no estan generadas pero siguen dentro de un
    // volumen (World Partition, teselas sin cargar) se conservan.
    bool saveBaked(const std::filesystem::path& file, NavBakeReport* report = nullptr, std::string* error = nullptr);
    void forgetBaked();
    NavBakeStatus bakeStatus() const;

    // --- 3.0: tipos de agente, areas y filtros ---
    int agentTypeCount() const;
    NavStats stats(int agent_type) const;
    const NavDebugMesh& debugMesh(int agent_type) const;
    bool ready(int agent_type) const;
    // Coste de un area en tiempo de ejecucion (no se guarda en los ajustes).
    void setAreaCost(int area, float cost);
    float areaCost(int area) const;
    // Todas las areas vuelven al coste del proyecto (al salir de Play: lo que
    // cambio el juego no se queda en el editor ni en el siguiente Play).
    void resetAreaCosts();
    bool findPath(const core::Vec3& from, const core::Vec3& to, std::vector<core::Vec3>& path, const NavFilter& filter,
                  bool* partial = nullptr) const;
    bool projectPoint(const core::Vec3& point, core::Vec3& result, float extent, const NavFilter& filter) const;
    bool randomPoint(const core::Vec3& center, float radius, core::Vec3& result, const NavFilter& filter) const;
    bool raycast(const core::Vec3& from, const core::Vec3& to, core::Vec3* hit, const NavFilter& filter) const;
    // El tipo de agente que usa (el indice) y si esta cruzando un NavMeshLink.
    int agentType(ecs::Entity agent) const;
    bool onLink(ecs::Entity agent) const;
    // Los OnNavLinkStart/End desde la ultima llamada (los entrega a los scripts
    // el ScriptSystem; si nadie los recoge se guardan hasta 1024).
    std::vector<NavLinkEvent> takeLinkEvents();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// La malla horneada de una escena (<escena>.crnav) al abrirla (editor,
// CramionPlayer y servidor). Sin archivo olvida la de antes y devuelve true;
// false y `error` si esta rota o es de una version mas nueva (la malla se
// genera como siempre).
bool loadSceneNavMesh(NavigationSystem& nav, const std::filesystem::path& scene_file, std::string* error = nullptr);

}  // namespace cramion::navigation

#endif  // CRAMION_CORE_NAVIGATION_H
