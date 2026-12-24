#ifndef CRAMION_SCENE_LIGHT_H
#define CRAMION_SCENE_LIGHT_H

#include "CramionFX/core/Math.h"

#include <cstdint>
#include <vector>

namespace cramion::scene {

// Luces principales por frame: las que van en el uniform de las luces
// (GpuLights) con teselas, sombras por rayos, niebla volumetrica, agua y
// vidrio. Deben coincidir con las constantes del shader shaders/lighting.frag.
// No son un tope: las demas que tocan la vista van por clusteres (lighting.frag,
// bindings 29 y 30; ver GpuClusterLight), sin sombras por rayos ni niebla.
inline constexpr std::uint32_t kMaxPointLights = 32;
inline constexpr std::uint32_t kMaxSpotLights = 8;
// Lo que se envia como mucho al renderizador por frame (RenderSync ordena por
// cercania y corta aqui): una red de seguridad, no un limite de diseno.
inline constexpr std::uint32_t kMaxSceneLights = 16384;

// Sombras en cascada del sol (ShadowCascades.h), a gusto de cada escena: el
// componente Light direccional las trae del editor.
struct SunCascadeSettings {
    float distance = 0.0f;      // donde acaba la ultima cascada, en metros (0 = segun el PC: 100)
    float distribution = 0.75f; // 0 = todas igual de largas .. 1 = mucho mas cortas de cerca
    float splits[3] = {0.0f, 0.0f, 0.0f};  // donde acaban las tres primeras, a mano (m; 0 = reparto)
    float blend = 0.12f;        // parte de cada cascada que se funde con la siguiente
    bool far_shadows = true;    // sombras mas alla de la ultima cascada
    float far_distance = 0.0f;  // hasta donde (m; 0 = automatico: hasta el plano lejano, 6 km como mucho)

    friend bool operator==(const SunCascadeSettings&, const SunCascadeSettings&) = default;
};

// Luz direccional: el sol. No tiene posicion, solo direccion de incidencia.
struct DirectionalLight {
    core::Vec3 direction{-0.45f, -0.80f, -0.40f};  // Hacia donde viajan los rayos.
    core::Vec3 color{1.0f, 0.95f, 0.85f};
    float intensity = 2.2f;
    // Capas de render que proyectan su sombra (bit i = capa i). Todas por defecto.
    std::uint32_t shadow_layers = 0xFFFFFFFFu;
    SunCascadeSettings cascades;
};

// Luz puntual: irradia en todas direcciones y se atenua con la distancia.
struct PointLight {
    core::Vec3 position{};
    core::Vec3 color{1.0f, 0.75f, 0.35f};
    float intensity = 12.0f;
    float range = 18.0f;
    bool cast_shadows = true;
    float shadow_strength = 1.0f;  // cuanto oscurece su sombra (0..1)
    float source_radius = 0.05f;   // tamano de la bombilla (m): penumbra de las sombras por rayos
    // true: no ilumina las mallas de voxeles (lighting.frag las reconoce por el
    // G-buffer). Para las luces de los bloques que dan luz (BlockLights): los
    // voxeles ya llevan esa luz propagada por celdas, que no atraviesa paredes;
    // la puntual, sin sombra, si (y ademas la sumaba dos veces).
    bool skip_voxels = false;
    // Capas de render que proyectan su sombra (bit i = capa i).
    std::uint32_t shadow_layers = 0xFFFFFFFFu;
};

// Foco: luz puntual limitada a un cono. Entre el angulo interior y el exterior
// el borde se difumina.
struct SpotLight {
    core::Vec3 position{};
    core::Vec3 direction{0.0f, -1.0f, 0.0f};
    core::Vec3 color{1.0f, 1.0f, 0.95f};
    float intensity = 25.0f;
    float range = 40.0f;
    float inner_angle = core::radians(14.0f);
    float outer_angle = core::radians(24.0f);
    bool enabled = true;
    bool cast_shadows = true;
    float shadow_strength = 1.0f;  // cuanto oscurece su sombra (0..1)
    float source_radius = 0.05f;   // tamano de la bombilla (m)
    // Capas de render que proyectan su sombra (bit i = capa i).
    std::uint32_t shadow_layers = 0xFFFFFFFFu;
};

// Iluminacion ambiental de relleno (cielo).
struct AmbientLight {
    core::Vec3 color{0.45f, 0.58f, 0.78f};
    float intensity = 0.18f;
};

// Posicion de los astros para pintar el cielo. A diferencia de la luz
// direccional, aqui el sol sigue existiendo aunque este bajo el horizonte.
struct SkyState {
    core::Vec3 to_sun{0.0f, 1.0f, 0.0f};   // Direccion hacia el sol (unitaria).
    core::Vec3 to_moon{0.0f, -1.0f, 0.0f}; // Direccion hacia la luna (unitaria).
    float daylight = 1.0f;  // 0 = noche cerrada, 1 = pleno dia.
    float twilight = 0.0f;  // 1 con el sol en el horizonte (amanecer / ocaso).
};

// Conjunto de luces que se envia a la pasada de iluminacion.
struct LightSet {
    // Luz direccional activa: el sol de dia y la luna de noche. Es la que
    // ilumina y proyecta las sombras en cascada.
    DirectionalLight sun;
    AmbientLight ambient;
    SkyState sky;
    std::vector<PointLight> points;
    std::vector<SpotLight> spots;
};

}  // namespace cramion::scene

#endif  // CRAMION_SCENE_LIGHT_H
