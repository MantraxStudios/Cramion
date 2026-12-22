#pragma once

// Hasta donde proyectan sombra del sol los arboles (FoliagePass) con la opcion
// del jugador Graphics.set("foliage_shadow_lod"), sin Vulkan (lo prueban los
// tests).

#include <algorithm>

namespace cramion::scene {

// Margen sobre el alcance de las sombras del sol: lo alto que queda un poco
// mas alla proyecta hacia dentro con el sol bajo. Es la proporcion de los
// valores por defecto (140 m de un Foliage nuevo frente a los 100 m del sol en PC).
inline constexpr float kFoliageShadowReach = 1.4f;

// own: el shadow_distance del Foliage. lod: 0 = ese tal cual; 1 = tambien los
// de detalle medio, hasta lod2_distance; 2 = todos, hasta max_distance.
// sun_reach: el alcance de las sombras del sol con su margen. Mas alla no hay
// cascada que reciba la sombra: dibujarlos en las cuatro solo cuesta (con los
// valores por defecto eran 450 m o 3 km de arboles). Nunca baja lo que pide
// el propio Foliage.
inline float foliageShadowDistance(float own, float lod2_distance, float max_distance, int lod, float sun_reach) {
    if (lod <= 0) return own;
    const float wanted = lod == 1 ? lod2_distance : max_distance;
    return std::max(own, std::min(wanted, sun_reach));
}

}  // namespace cramion::scene
