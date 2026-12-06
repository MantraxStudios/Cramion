#ifndef CRAMION_CORE_LIGHTING_REFLECTION_PROBES_H
#define CRAMION_CORE_LIGHTING_REFLECTION_PROBES_H

// Sondas de reflexion colocadas, como la Reflection Probe de Unity o la Box
// Reflection Capture de Unreal (CramionFX/vk/ReflectionProbeSet.h):
//
//   ReflectionProbeBox  componente: una caja de influencia (centrada en el
//                       objeto, sin giro) con su fundido en el borde, su
//                       prioridad y la proyeccion de caja (paralaje). Dentro,
//                       los reflejos que el SSR no encuentra salen de su cubo
//                       horneado en vez de la sonda que sigue a la camara.
//   bakeReflectionProbes el horneado: un cubo por sonda desde su posicion,
//                       con la escena tal como se ve (en el editor: boton
//                       Hornear del Inspector y la herramienta MCP
//                       bake_reflection_probes).
//   <escena>.crrefl     los cubos (RGBA16F con sus mips prefiltrados), junto
//                       a la escena; el editor y el juego lo cargan al abrirla
//                       (loadSceneReflectionProbes). Sin archivo, las sondas
//                       no hacen nada y todo se ve como antes.
//
// CVar render.probe.Placed (1): 0 = no se usan (como antes).
//
// .crrefl v1: "CRRF", u32 version, u32 cubos, u32 0; por cubo: u64 high,
// u64 low (UUID del objeto), f32 x3 (posicion del horneado), u32 lado,
// u32 mips, u64 halfs, u64 FNV-1a de los halfs, y los halfs (RGBA16F, mips
// seguidos y en cada uno las 6 caras, como BakedReflectionCube).
// .crrefl v2: igual, pero tras el FNV van u32 codec y u64 bytes
// guardados: codec 0 = los halfs tal cual (como v1), 1 = zstd de la
// diferencia de cada half con el del mismo canal del texel anterior (16 bits,
// con vuelta), separada en dos planos (primero todos los bytes bajos y luego
// todos los altos); un cubo que asi no ocupa menos va con el codec 0. ~1 MB
// por sonda en v1; en v2 una fraccion (ReflectionProbeTests lo mide). Se
// siguen leyendo los v1 ya guardados; se escribe siempre v2. (No BC6H: el
// cubo se sube una vez al abrir la escena y en el movil no hay BC; lo que se
// gana es disco y paquete.)
//
// En el juego (scripts: Graphics.bakeReflectionProbes) se puede hornear en
// memoria, sin archivo (bakeReflectionProbes con save = false), p. ej. al
// cambiar la hora del dia; Graphics.reflectionProbes da su estado.

#include "CramionCore/Uuid.h"
#include "CramionCore/ecs/Reflection.h"
#include "CramionCore/ecs/World.h"

#include <CramionFX/core/Math.h>
#include <CramionFX/vk/ReflectionProbeSet.h>

#include <filesystem>
#include <string>
#include <vector>

namespace cramion::gfx {
class VulkanRenderer;
}

namespace cramion::scene {
class Scene;
}

namespace cramion::lighting {

inline constexpr const char* kReflectionProbesExtension = ".crrefl";
inline constexpr std::uint32_t kReflectionProbesVersion = 2;

struct ReflectionProbeBox {
    core::Vec3 size{10.0f, 5.0f, 10.0f};  // m: caja de influencia y de proyeccion, centrada en el objeto
    float blend_distance = 1.0f;           // m hacia dentro en que la sonda entra fundiendose
    int priority = 0;                      // la de mas prioridad manda donde se solapan
    float intensity = 1.0f;                // multiplica el reflejo
    bool box_projection = true;            // paralaje de caja (interiores); apagado: como un cielo lejano
    // Capas de render que ve al hornearse (RM2-capas, el Culling Mask de la
    // Reflection Probe de Unity). Todas por defecto.
    std::uint32_t culling_mask = 0xFFFFFFFFu;
    void reflect(ecs::PropertyVisitor& v);
};

// Registra el componente (lo llama registerLightingComponents).
void registerReflectionProbeComponent();

// La sonda tal como la ve el renderizador (caja en el mundo).
gfx::PlacedReflectionProbe placedProbeOf(const ReflectionProbeBox& probe, const Uuid& id, const core::Vec3& position);
gfx::PlacedProbeId placedProbeId(const Uuid& id);

// --- Archivo .crrefl ---
std::filesystem::path reflectionProbesFile(const std::filesystem::path& scene_file);
// Se escribe a <archivo>.tmp y se renombra. Sin cubos validos, borra el archivo.
// v2; `compress` false: codec 0 (sin comprimir; para las pruebas).
bool saveReflectionProbes(const std::filesystem::path& file, const std::vector<gfx::BakedReflectionCube>& cubes,
                          std::string* error = nullptr, bool compress = true);
// Lee v1 y v2 (una version posterior o un archivo danado: false, sin cubos).
bool loadReflectionProbes(const std::filesystem::path& file, std::vector<gfx::BakedReflectionCube>& cubes,
                          std::string* error = nullptr);

// --- Con el renderizador ---
// Las sondas activas de la escena, cada frame (RenderSync).
void syncReflectionProbes(ecs::World& world, gfx::VulkanRenderer& renderer);
// El .crrefl de la escena al renderizador (sin archivo: ninguna). Al abrir la
// escena, en el editor y en el juego.
void loadSceneReflectionProbes(const std::filesystem::path& scene_file, gfx::VulkanRenderer& renderer);

struct ReflectionBakeReport {
    int baked = 0;
    int failed = 0;
    int total = 0;   // sondas en la escena
    std::string error;
    std::filesystem::path file;  // vacio si no se guardo (save = false)
};
// Hornea las sondas de la escena (`only` vacio: todas; si no, esas), guarda
// el .crrefl junto a `scene_file` (conserva el horneado de las demas; el de
// las que no estan en el mundo solo se quita al hornear todas y guardar: con
// World Partition pueden estar en una celda descargada) y lo pone en el
// renderizador. Entre frames: espera a la GPU en cada sonda. Con `save` false
// no hace falta la escena guardada ni se escribe nada: el horneado se queda
// en memoria (scripts en el juego exportado, donde la escena va dentro del
// paquete).
ReflectionBakeReport bakeReflectionProbes(ecs::World& world, gfx::VulkanRenderer& renderer, const scene::Scene& scene,
                                          const std::filesystem::path& scene_file,
                                          const std::vector<Uuid>& only = {}, bool save = true);
// Los cubos que quedan tras hornear (bakeReflectionProbes): los de `previous`
// de las sondas de `present` (las que estan en el mundo), con los de `baked`
// encima (por id; los nuevos detras) y, sin `prune`, los de las demas al
// final mientras quepan (kMaxPlacedProbeCubes). bakeReflectionProbes solo
// poda al hornear todas y guardar.
std::vector<gfx::BakedReflectionCube> mergeBakedReflectionCubes(const std::vector<gfx::BakedReflectionCube>& previous,
                                                                const std::vector<gfx::PlacedProbeId>& present,
                                                                std::vector<gfx::BakedReflectionCube> baked,
                                                                bool prune);

// Estado de cada sonda de la escena (MCP reflection_probes, scripts
// Graphics.reflectionProbes, gizmo del editor): horneada o no, y cuanto se
// ha movido desde el horneado (> kReflectionProbeMovedLimit: hay que volver a
// hornearla).
inline constexpr float kReflectionProbeMovedLimit = 0.05f;  // m
struct ReflectionProbeStatus {
    Uuid entity;
    std::string name;
    core::Vec3 position{};
    ReflectionProbeBox probe{};
    bool active = false;          // activa en la jerarquia
    bool baked = false;           // tiene cubo en el renderizador
    float moved_since_bake = 0.0f;  // m desde donde se horneo (0 sin hornear)
    bool stale() const { return baked && moved_since_bake > kReflectionProbeMovedLimit; }
};
std::vector<ReflectionProbeStatus> reflectionProbeStatus(ecs::World& world, const gfx::VulkanRenderer& renderer);
// El cubo horneado de esa sonda (nullptr si no tiene).
const gfx::BakedReflectionCube* bakedCubeOf(const gfx::VulkanRenderer& renderer, const Uuid& id);

}  // namespace cramion::lighting

#endif  // CRAMION_CORE_LIGHTING_REFLECTION_PROBES_H
