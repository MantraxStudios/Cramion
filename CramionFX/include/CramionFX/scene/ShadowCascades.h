#ifndef CRAMION_SCENE_SHADOW_CASCADES_H
#define CRAMION_SCENE_SHADOW_CASCADES_H

#include "CramionFX/core/Frustum.h"
#include "CramionFX/core/Math.h"
#include "CramionFX/scene/Camera.h"
#include "CramionFX/scene/Light.h"

#include <algorithm>
#include <array>
#include <cstdint>

namespace cramion::scene {

// Numero de cascadas. Debe coincidir con kShadowCascadeCount de
// shaders/lighting.frag.
inline constexpr std::uint32_t kShadowCascadeCount = 4;

// Datos de una cascada, listos para enviarse a la GPU.
struct ShadowCascade {
    core::Mat4 light_view_projection = core::Mat4::identity();

    // Distancia de vista (en unidades del mundo) donde termina esta cascada.
    float split_distance = 0.0f;

    // Cuanto mide un texel del mapa de sombras en el mundo. El shader lo usa
    // para desplazar la posicion a lo largo de la normal y evitar el acne.
    float texel_world_size = 0.0f;
};

// --- Sombras lejanas ---
// Mas alla de la ultima cascada (100 m por defecto) no habia mapa: todo quedaba
// a pleno sol, los arboles sin sombra y las laderas planas. Una capa mas del
// mapa de sombras, partida en cuatro cuartos, cubre el resto del paisaje:
//   - kFarShadowLevels niveles con lo que no se mueve (terreno, arboles, casas),
//     centrados en la camara y cada uno unas cuatro veces mas grande. Se
//     redibujan solo al alejarse la camara, girar el sol o cambiar algo dentro
//     (como las "distant shadows" de Cyberpunk o las Far Cascades de Unreal);
//   - un cuarto con lo animado (un titan a 300 m), cada frame y solo si hay.
// Como van en el mismo mapa, los leen con el mismo descriptor la iluminacion,
// el aire, el agua, el vidrio y las particulas (shaders/far_shadows.glsl).
inline constexpr std::uint32_t kFarShadowLevels = 3;
inline constexpr std::uint32_t kFarShadowTiles = 4;  // 2 x 2: los niveles y, el ultimo, lo animado
inline constexpr std::uint32_t kFarShadowLayer = kShadowCascadeCount;  // su capa del mapa

struct FarShadowLevel {
    core::Mat4 light_view_projection = core::Mat4::identity();
    core::Vec3 center{};            // la camara cuando se encuadro
    float radius = 0.0f;            // metros alrededor del centro
    float texel_world_size = 0.0f;  // metros por texel
};

// Encuadra una esfera vista desde el sol, ajustada a la rejilla de texeles
// (`tile_size`, el lado de un cuarto). Lo que quede entre el sol y ella tapa
// igual (sin plano cercano: depth clamp), por lejos que este.
FarShadowLevel fitFarShadow(const core::Vec3& center, const core::Vec3& light_direction, float radius,
                            std::uint32_t tile_size);

// Cuantos niveles hacen falta de donde acaban las cascadas a `far_distance` y
// el radio de cada uno, en progresion geometrica (la misma razon entre uno y
// el siguiente, unas cuatro veces). Devuelve cuantos (1..kFarShadowLevels).
std::uint32_t farShadowRadii(float near_distance, float far_distance, std::array<float, kFarShadowLevels>& radii);

// Que puede tapar el sol a algo de un mapa de sombras: todo lo que quede entre
// el sol y la esfera que cubre el mapa, lo vea la camara o no (un arbol a la
// espalda, un monte a dos kilometros). Lo que esta a `d` metros de la esfera
// hacia el sol solo la alcanza si sube al menos d * seno(altura del sol) por
// encima de lo mas bajo de ella: con el sol rasante no entra el mundo entero.
struct SunShadowVolume {
    core::Vec3 center{};
    float radius = 0.0f;
    core::Vec3 to_sun{0.0f, 1.0f, 0.0f};
    float rise() const { return std::max(to_sun.y, 0.02f); }
    bool reaches(const core::Aabb& box) const {
        const core::Vec3 middle = (box.min + box.max) * 0.5f;
        const float size = core::length(box.max - box.min) * 0.5f;
        const float beyond = core::dot(middle - center, to_sun) - radius - size;
        return beyond <= 0.0f || box.max.y >= center.y - radius + beyond * rise();
    }
};
// El de una cascada ya encuadrada.
SunShadowVolume shadowVolume(const ShadowCascade& cascade, const core::Vec3& light_direction,
                             std::uint32_t shadow_map_size, float caster_margin);
// El de un nivel lejano.
inline SunShadowVolume shadowVolume(const FarShadowLevel& level, const core::Vec3& light_direction) {
    return SunShadowVolume{level.center, level.radius, core::normalize(light_direction) * -1.0f};
}

// Cascaded Shadow Maps para la luz direccional, al estilo del que usa Unreal.
//
// Ideas clave:
//
//   - El frustum de la camara se parte en varias secciones (cascadas). Las
//     cercanas cubren poco terreno con el mismo numero de texeles, asi que las
//     sombras de cerca salen nitidas y las de lejos baratas.
//
//   - El reparto de los cortes mezcla una progresion logaritmica con una
//     uniforme; `distribution` es el mismo mando que en Unreal se llama
//     "Cascade Distribution Exponent" (1 = logaritmico, 0 = uniforme).
//
//     Ojo con el plano cercano: la parte logaritmica usa near como base, y con
//     un near de 0.1 las primeras cascadas salen diminutas y toda la escena
//     acaba cayendo en la ultima, que es la mas basta. Por eso la formula usa
//     un near efectivo (kDistributionNearFraction del alcance) en vez del de la
//     camara; la primera cascada sigue empezando en el near real.
//
//   - Cada cascada se encierra en una ESFERA, no en una caja. El radio de una
//     esfera no cambia al girar la camara, asi que el area cubierta es
//     constante y las sombras no hierven ("shadow shimmering").
//
//   - La proyeccion se ajusta ademas a la rejilla de texeles del mapa, para que
//     al moverse la camara las sombras no vibren texel a texel.
class ShadowCascades {
public:
    // Recalcula las cascadas para la camara y el sol de este frame.
    // `shadow_map_size` es la resolucion (en texeles) de cada cascada.
    void update(const Camera& camera, const DirectionalLight& sun,
                std::uint32_t shadow_map_size);

    // Sol Horneado sin cascadas por frame (PLAN-LIGHTMAPS 4.1): las cuatro
    // cascadas con el mismo encuadre fijo, la caja `world_box` vista desde el
    // sol (ortografica, ajustada a texeles). split_distance enorme: siempre la
    // 0. Mientras la caja y el sol no cambien, el mapa no se redibuja.
    void fitStatic(const core::Aabb& world_box, const DirectionalLight& sun, std::uint32_t shadow_map_size);

    const std::array<ShadowCascade, kShadowCascadeCount>& cascades() const { return cascades_; }
    const ShadowCascade& cascade(std::uint32_t index) const { return cascades_[index]; }

    // Distancia maxima a la que se proyectan sombras. Mas alla solo hay luz
    // directa sin sombrear, igual que la "Dynamic Shadow Distance" de Unreal.
    float shadowDistance() const { return shadow_distance_; }
    void setShadowDistance(float distance);

    // Lo que se extiende cada cascada hacia el sol por detras de su caja (m):
    // los objetos altos fuera de ella (islas flotantes, montanas) siguen
    // tapando. GraphicsSettings::shadow_height.
    float casterMargin() const { return caster_margin_; }
    void setCasterMargin(float margin) { caster_margin_ = margin > 1.0f ? margin : 1.0f; }
    // El de siempre (shadow_height = 0, automatico): precision y sesgo de las
    // cascadas ajustados a el. El renderizador lo usa en vez de copiarlo.
    static constexpr float kDefaultCasterMargin = 60.0f;

    float distribution() const { return distribution_; }
    void setDistribution(float distribution);

    // Donde acaban las tres primeras cascadas, a mano (metros; 0 = segun el
    // reparto). La ultima acaba siempre en shadowDistance(). Se ordenan solas:
    // cada una acaba algo despues que la anterior.
    using ManualSplits = std::array<float, kShadowCascadeCount - 1>;
    const ManualSplits& manualSplits() const { return manual_splits_; }
    void setManualSplits(const ManualSplits& splits) { manual_splits_ = splits; }

private:
    std::array<ShadowCascade, kShadowCascadeCount> cascades_{};

    // Base del reparto logaritmico, como fraccion del alcance de sombras.
    static constexpr float kDistributionNearFraction = 0.015f;

    float shadow_distance_ = 100.0f;
    float distribution_ = 0.75f;
    ManualSplits manual_splits_{};

    // Margen que se anade por detras de la cascada para que los objetos altos
    // situados fuera de ella sigan proyectando sombra dentro.
    float caster_margin_ = kDefaultCasterMargin;
};

}  // namespace cramion::scene

#endif  // CRAMION_SCENE_SHADOW_CASCADES_H
