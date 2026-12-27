#ifndef CRAMION_CORE_FIRE_VOLUME_H
#define CRAMION_CORE_FIRE_VOLUME_H

// Fuego y humo simulados: una hoguera, una antorcha, el humo de una chimenea, un
// coche que arde, una columna de humo negro o una explosion.
//
// Cada uno es una caja con el aire de dentro, que la GPU mueve de verdad
// (gfx::FireVolumes): lo caliente sube, el viento lo tumba, la llama deja hollin y
// el humo rodea lo que se cruza con el (los objetos con Collider y los personajes).
// Se dibuja como las nubes: con la luz del sol, la del cielo y la de la propia
// llama por dentro. La luz que alumbra la escena sale de la llama que se ve, asi que
// parpadea con ella.
//
// Para un incendio que se propaga por el terreno esta el componente Fire (Fire.h).
//
// El objeto marca el centro de la base de lo que arde (el suelo, la punta de la
// antorcha, la boca de la chimenea); su escala agranda el fuego entero.

#include "CramionCore/ecs/Reflection.h"
#include "CramionCore/fire/Fire.h"

#include <CramionFX/core/Math.h>
#include <CramionFX/scene/Light.h>
#include <CramionFX/vk/FirePass.h>
#include <CramionFX/vk/FireVolumes.h>

#include <functional>
#include <memory>
#include <string_view>
#include <vector>

namespace cramion::ecs {
class Entity;
class World;
}
namespace cramion::gfx {
class VulkanRenderer;
}

namespace cramion::fire {

struct FireVolumeState;  // lo que lleva en marcha (no se guarda)

struct FireVolume {
    bool enabled = true;
    // Lo que arde (o echa humo)
    int source_shape = 0;                           // 0 disco, 1 esfera, 2 caja
    core::Vec3 source_size{0.60f, 0.30f, 0.60f};    // m: ancho, alto y fondo
    bool ground = true;                             // la base esta en el suelo (si no, le entra aire por debajo)
    // La llama
    float flame = 1.0f;                             // cuanto arde (0 = solo humo .. 1)
    float flame_height = 1.15f;                     // m, sin viento
    float flame_intensity = 1.0f;
    float flame_temperature = 1950.0f;              // K
    core::Vec3 flame_color{1.0f, 1.0f, 1.0f};       // blanco = el suyo natural
    float flame_life = 0.0f;                        // s que dura cada lengua (0 = segun la altura)
    float exit_speed = 0.6f;                        // m/s hacia arriba al salir
    // El humo
    float smoke = 0.30f;                            // el que deja la llama
    float smoke_density = 0.8f;                     // lo que tapa
    core::Vec3 smoke_color{0.76f, 0.76f, 0.77f};
    float smoke_life = 3.5f;                        // s
    float smoke_height = 3.0f;                      // m: hasta donde se ve subir
    float smoke_detail = 0.6f;
    float smoke_source = 0.0f;                      // humo sin llama (por s)
    float smoke_heat = 0.0f;                        // y lo caliente que sale
    float ember = 0.3f;                             // el humo recien salido, al rojo
    bool smoke_shadows = true;
    // El aire
    bool sky_wind = true;                           // el del Cielo, con el que hay a esa altura
    float wind_speed = 0.0f;                        // m/s (si no usa el del cielo)
    float wind_direction = 0.0f;                    // grados (0 = hacia +X)
    float buoyancy = 1.0f;
    float turbulence = 1.0f;
    float swirl = 1.0f;
    float cooling = 1.0f;
    bool obstacles = true;                          // rodea lo que tiene Collider
    // La explosion
    float blast = 0.0f;                             // cuanto se hincha lo que arde (1/s; 0 = no explota)
    float blast_time = 0.32f;                       // s
    // La luz
    bool light = true;
    float light_intensity = 1.0f;
    float light_range = 0.0f;                       // m (0 = segun la llama)
    bool light_shadows = true;
    // En marcha
    bool play_on_start = true;
    float duration = 0.0f;                          // s que arde (0 = siempre)
    bool loop = false;
    float fade_in = 0.8f;                           // s hasta arder del todo
    float fade_out = 1.5f;
    bool destroy_when_done = false;
    bool simulate_in_editor = true;
    // Detalle
    float width = 0.0f;                             // m de la caja (0 = automatico)
    float quality = 1.0f;                           // celdas por lado

    std::shared_ptr<FireVolumeState> state;

    // Pone los ajustes de uno de fabrica (la luz y la escala no las toca).
    void prepare(gfx::FirePreset preset);
    void reflect(ecs::PropertyVisitor& v);
};

void registerFireVolumeComponents();

// "Hoguera", "Antorcha", "Chimenea", "Humo de chimenea", "Humo negro", "Coche
// ardiendo" y "Explosion" (sin contar acentos ni mayusculas; tambien en ingles).
// Count si no es ninguno.
gfx::FirePreset firePresetNamed(std::string_view name);
const char* firePresetName(gfx::FirePreset preset);

// El encendido, la duracion y las explosiones (la llama la mueve la GPU). La llama
// updateFires.
void updateFireVolumes(ecs::World& world, float delta_seconds, FireMode mode);

// Caja de la malla de un objeto en su propio espacio (para los Mesh Collider).
using FireBounds = std::function<bool(ecs::Entity, core::Vec3& min, core::Vec3& max)>;

// Lo que hay que dibujar en este cuadro, visto desde `eye`, y las luces que alumbran la
// escena. Donde no hay fuego simulado (moviles) salen como zonas del de siempre.
void collectFireVolumes(ecs::World& world, const gfx::VulkanRenderer& renderer, const core::Vec3& eye, const FireBounds& bounds,
                        std::vector<gfx::FireVolumeDesc>& volumes, std::vector<gfx::FireZone>& zones,
                        std::vector<scene::PointLight>& lights);
// El de un componente, tal como se manda al renderizador (sin obstaculos).
gfx::FireVolumeDesc describe(const FireVolume& f, const core::Vec3& position, const core::Vec3& scale, float yaw, const core::Vec3& wind);

// --- Acciones (scripts, MCP, el editor) ---
void play(ecs::Entity entity);
// Deja de arder y el humo que queda se va (`now`: desaparece del todo).
void stop(ecs::Entity entity, bool now = false);
bool isBurning(ecs::Entity entity);
// Encendido: con llama o solo con humo. Al pararlo ya no, aunque la llama tarde en irse.
bool isPlaying(ecs::Entity entity);
// Como va (para el editor, el MCP y las pruebas).
struct FireVolumeInfo {
    bool started = false;
    bool playing = false;    // sale llama (o humo) de donde arde
    bool finished = false;   // ya no queda nada
    float time = 0.0f;       // s desde que se encendio
    float level = 0.0f;      // cuanto arde (0..1)
    std::uint64_t id = 0;    // el de su simulacion (gfx::FireVolumeDesc::id)
    core::Vec3 light_position{};
    float light_intensity = 0.0f;
};
FireVolumeInfo info(ecs::Entity entity);
// Uno nuevo de fabrica en ese sitio. `scale` lo agranda; `seconds` = lo que arde (0 =
// siempre): al acabar se borra solo. Una explosion siempre se borra al deshacerse.
ecs::Entity spawn(ecs::World& world, gfx::FirePreset preset, const core::Vec3& position, float scale = 1.0f, float seconds = 0.0f);
// Calor de las llamas simuladas en un punto (0..1; heatAt ya lo cuenta).
float flameHeatAt(ecs::World& world, const core::Vec3& position);

}  // namespace cramion::fire

#endif  // CRAMION_CORE_FIRE_VOLUME_H
