#ifndef CRAMION_VK_FLUID_TYPES_H
#define CRAMION_VK_FLUID_TYPES_H

// Liquidos por particulas: lo que comparten la simulacion (FluidPass.h) y la
// superficie realista (FluidSurface.h).

#include "CramionFX/core/Math.h"
#include "CramionFX/vk/VulkanCommon.h"

#include <cstdint>

namespace cramion::gfx {

inline constexpr std::uint32_t kFluidMaterialCount = 8;

// Material de un liquido (uno por tipo: agua, aceite, miel...). Lo usan la
// simulacion (viscosidad, cohesion, vorticidad) y el sombreado.
struct FluidMaterial {
    core::Vec3 absorption{0.9f, 0.25f, 0.18f};  // Beer-Lambert (1/m por canal)
    float viscosity = 0.02f;                    // XSPH 0..1
    core::Vec3 scatter{0.02f, 0.07f, 0.09f};    // color difuso (lo que se ve con grosor)
    float cohesion = 0.6f;                      // tension superficial (m/s2)
    core::Vec3 emission{};                      // HDR (lava)
    float vorticity = 0.25f;                    // confinamiento de vorticidad
    float foam = 1.0f;                          // espuma con velocidad
    float roughness = 0.04f;
    float damping = 0.0f;                       // frenado de la velocidad (1/s)
    float crust = 0.0f;                         // lava: costra oscura con ruido
    // Optica de la superficie realista.
    float ior = 1.333f;        // indice de refraccion
    float turbidity = 0.05f;   // cuanto dispersa (1/m): 0 = transparente, 300 = opaco
    float anisotropy = 0.6f;   // hacia donde dispersa (-1 atras, 0 igual, 1 adelante)
    float adhesion = 0.2f;     // cuanto se pega a los solidos
};

struct FluidSimSettings {
    float particle_radius = 0.06f;        // m (separacion = 2 * radio)
    std::uint32_t max_particles = 32768;  // capacidad
    core::Vec3 gravity{0.0f, -9.81f, 0.0f};
    std::uint32_t iterations = 3;  // de la restriccion de densidad
    float substep = 1.0f / 120.0f;  // s (fijo)
    core::Vec3 domain_min{-5.0f, -1.0f, -5.0f};
    core::Vec3 domain_max{5.0f, 6.0f, 5.0f};
    bool solid_walls = false;    // el dominio es un tanque
    bool kill_outside = true;    // las que salen del dominio mueren
    float friction = 0.1f;       // contra los colliders
    float max_speed = 25.0f;     // m/s
    float surface_tension = 1.0f;  // escala de la cohesion
};

struct FluidRenderSettings {
    float render_radius = 1.3f;     // * radio de particula (tamano de las gotas; 1.3 = el suyo)
    float smoothing = 1.0f;         // suavizado de la superficie (0..2)
    float thickness = 1.0f;         // escala del grosor
    float refraction = 1.0f;        // escala de la refraccion
    bool debug_particles = false;   // ver las particulas (sin superficie)
    // Superficie realista.
    float foam = 1.0f;       // escala de la espuma y el rocio
    float caustics = 1.0f;   // sombra coloreada y causticas del sol (0 = sin ellas)
    float wetness = 45.0f;   // s que tarda en secarse lo que moja (0 = no moja)
    std::uint32_t volume_voxels = 1500000;  // tope del volumen de densidad
};

// Vista desde la que se dibuja el liquido y lo que lee de la escena.
struct FluidView {
    core::Mat4 view = core::Mat4::identity();
    core::Mat4 projection = core::Mat4::identity();  // con jitter (como la escena)
    // Sin jitter, este frame y el anterior: los vectores de movimiento.
    core::Mat4 motion_view_projection = core::Mat4::identity();
    core::Mat4 previous_view_projection = core::Mat4::identity();
    vk::Extent2D extent{};
    struct Scene {
        vk::ImageView depth{};   // solo lectura
        vk::ImageView albedo{};  // G-buffer
        vk::ImageView normal{};
        vk::ImageView shadow_map{};  // cascadas del sol
        vk::Sampler shadow_sampler{};  // sin comparar
        vk::Buffer shadow_matrices{};  // GpuShadows
        vk::DeviceSize shadow_matrices_size = 0;
        bool operator==(const Scene&) const = default;
    } scene;
    bool sun = false;  // hay sol y su mapa de sombras
};

}  // namespace cramion::gfx

#endif  // CRAMION_VK_FLUID_TYPES_H
