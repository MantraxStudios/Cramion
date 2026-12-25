#ifndef CRAMION_CORE_ENVIRONMENT_FOG_VOLUME_H
#define CRAMION_CORE_ENVIRONMENT_FOG_VOLUME_H

// Volumen de niebla local (como un cubo con Principled Volume en Blender, el
// Local Volumetric Fog de Unity o los Fog Volumes de Unreal): una caja (o
// esfera) de niebla con su densidad y color, borde suave y ruido que deriva.
// Recibe la luz del sol, del cielo y de las luces locales con sus sombras, y se
// da sombra a si mismo (va dentro del volumen del aire: necesita "Luz
// volumetrica" encendida en el post-proceso). La caja mide 1 m y se escala con
// el Transform. Hasta 16 a la vez (los mas cercanos a la camara), a menos de lo
// que diga "Niebla: volumen hasta" (250 m).

#include "CramionCore/ecs/Reflection.h"

#include <CramionFX/core/Math.h>

namespace cramion::ecs {
class World;
}

namespace cramion::gfx {
class VulkanRenderer;
}

namespace cramion::environment {

struct FogVolume {
    bool enabled = true;
    int shape = 0;                          // 0 caja, 1 esfera
    core::Vec3 color{0.85f, 0.88f, 0.92f};  // albedo (sRGB)
    float density = 0.08f;                  // 1/m
    float edge_falloff = 0.35f;             // 0 = borde duro, 1 = todo degradado
    float noise = 0.5f;                     // 0 = uniforme
    float noise_scale = 0.25f;              // 1/m (mas = grumos mas pequenos)
    float height_fade = 0.0f;               // 0 = igual en toda la altura, 1 = casi toda abajo

    void reflect(ecs::PropertyVisitor& v);
};

void registerFogVolumeComponents();
// Manda al render los volumenes activos (los 16 mas cercanos a `eye`).
void syncFogVolumes(ecs::World& world, gfx::VulkanRenderer& renderer, const core::Vec3& eye);

}  // namespace cramion::environment

#endif  // CRAMION_CORE_ENVIRONMENT_FOG_VOLUME_H
