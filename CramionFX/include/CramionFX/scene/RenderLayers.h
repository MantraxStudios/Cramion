#ifndef CRAMION_SCENE_RENDER_LAYERS_H
#define CRAMION_SCENE_RENDER_LAYERS_H

// Capas de render, arma en primera persona y contornos de juego (RM-capas).
//
// Capas: cada actor lleva una mascara (Actor::layers, la de su MeshRenderer:
// bit i = capa i, las 32 capas con nombre del proyecto). La camara dibuja lo
// que comparte alguna capa con su culling mask; cada luz proyecta la sombra
// de lo que comparte alguna con su shadow_layers. Por defecto todo esta en la
// capa 0 y las mascaras de camaras y luces son "todas": nada cambia.
//
// Viewmodel: la camara puede dibujar las capas de su Viewmodel con otro campo
// de vision y al principio del rango de profundidad (como el glDepthRange del
// arma de Quake o el First Person Rendering de UE5): viewmodelMatrix() lleva
// el actor al espacio que da ese campo de vision (se aplica a su transform,
// asi que el G-buffer, la luz y los vectores de movimiento salen solos) y el
// viewport de su dibujo comprime la profundidad en [0, depth_range].
//
// Contornos: OutlineStyle describe un estilo (color, grosor, modo y relleno de
// lo tapado); packOutlineStyle() lo deja en los dos enteros que lee
// game_outline.frag. Todo lo de aqui no toca la GPU (se prueba sin ella).

#include "CramionFX/core/Math.h"
#include "CramionFX/scene/Camera.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace cramion::scene {

inline constexpr std::uint32_t kAllRenderLayers = 0xFFFFFFFFu;
inline constexpr std::uint32_t kDefaultRenderLayers = 1u;  // la capa 0

// La camara (o la luz) con `mask` ve a un objeto de `layers`.
constexpr bool layersVisible(std::uint32_t layers, std::uint32_t mask) { return (layers & mask) != 0u; }

// Lo que va en una lista paralela de capas (particulas: una por instancia):
// deja en `out` los elementos de `items` que esta vista ve. `layers` vacia o
// mas corta: los que faltan estan en la capa 0. Devuelve false (y no toca
// `out`) si no hay nada que quitar: se dibuja `items` tal cual.
template <typename T>
bool filterByLayers(const std::vector<T>& items, const std::vector<std::uint32_t>& layers, std::uint32_t mask,
                    std::vector<T>& out) {
    bool any_hidden = !layersVisible(kDefaultRenderLayers, mask) && layers.size() < items.size();
    for (std::size_t i = 0; i < layers.size() && i < items.size() && !any_hidden; ++i) {
        any_hidden = !layersVisible(layers[i], mask);
    }
    if (!any_hidden) return false;
    out.clear();
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (layersVisible(i < layers.size() ? layers[i] : kDefaultRenderLayers, mask)) out.push_back(items[i]);
    }
    return true;
}

// --- Sombras por rayos y capas (RM2-capas) -----------------------------------
// La mascara de una instancia de la TLAS tiene 8 bits (RayTracing::kMask*:
// escenario 0x01, terreno 0x02, arboles 0x04, sin sombra 0x08, personajes
// 0x10) y las capas son 32: no caben. Los tres bits libres dicen de que
// sombras por rayos se queda fuera una instancia por sus capas:
//   0x20 fuera del sol (si en las locales)   0x80 fuera de las locales
//   0x40 fuera de las dos                         (si en el sol)
// y los rayos eligen: el sol = 0x01 | 0x02 | 0x80; una luz local sin capas
// propias = todo menos 0x08 (ve los tres); una con capas propias = ademas sin
// 0x40 ni 0x80. Las instancias de siempre (en todas las sombras) no cambian.
// Las luces locales con capas propias se juntan: una instancia queda fuera de
// las locales si alguna de ellas la deja fuera (con varias mascaras distintas,
// a una luz le puede faltar la sombra por rayos de algo que otra quita; la de
// su mapa sigue y la iluminacion se queda con la mas oscura de las dos).
inline constexpr std::uint8_t kRtMaskLayerSunOut = 0x20;
inline constexpr std::uint8_t kRtMaskLayerBothOut = 0x40;
inline constexpr std::uint8_t kRtMaskLayerLocalOut = 0x80;
inline constexpr std::uint8_t kRtMaskFoliageBit = 0x04;   // RayTracing::kMaskFoliage
inline constexpr std::uint8_t kRtMaskNoShadowBit = 0x08;  // RayTracing::kMaskNoShadow

struct RtShadowLayers {
    std::uint32_t sun = kAllRenderLayers;  // Light.shadow_layers del sol
    std::vector<std::uint32_t> local;      // las distintas de las luces locales con capas propias
    bool active() const { return sun != kAllRenderLayers || !local.empty(); }
    void addLocal(std::uint32_t mask) {
        if (mask == kAllRenderLayers) return;
        if (std::find(local.begin(), local.end(), mask) == local.end()) local.push_back(mask);
    }
    bool castsSun(std::uint32_t layers) const { return layersVisible(layers, sun); }
    bool castsLocal(std::uint32_t layers) const {
        for (const std::uint32_t m : local) {
            if (!layersVisible(layers, m)) return false;
        }
        return true;
    }
};

// La mascara de la instancia (`base`, la de siempre) con sus capas.
inline std::uint8_t rtInstanceMask(std::uint8_t base, std::uint32_t layers, const RtShadowLayers& shadows) {
    if (!shadows.active() || (base & kRtMaskNoShadowBit) != 0u) return base;  // sin sombra: ningun rayo de sombra la ve
    const bool foliage = (base & kRtMaskFoliageBit) != 0u;
    const bool local = shadows.castsLocal(layers);
    // Los arboles no estan en los rayos del sol: solo cuentan las locales.
    const bool sun = foliage || shadows.castsSun(layers);
    if (sun && local) return base;
    if (local) return kRtMaskLayerSunOut;
    if (sun && !foliage) return kRtMaskLayerLocalOut;
    return kRtMaskLayerBothOut;
}

// Los enteros de las push constants de rt_shadows.comp con las capas (params
// es un vec4 de floats: cada uno lleva un entero de hasta 24 bits exacto).
//   z: lo que se traza (`trace`: 1 = luces locales, 2 = sol) | 4 = los bloques
//      no hacen sombra del sol | 8 = ni de las luces locales con capas propias
//      | bits 4..11 = que focos del UBO tienen capas propias;
//   y, w: que puntuales del UBO las tienen (bits 0..15 y 16..31).
// Sin capas propias en ninguna luz queda como antes (z = trace, y = w = 0).
struct RtShadowLayerPush {
    std::uint32_t y = 0;
    std::uint32_t z = 0;
    std::uint32_t w = 0;
};
inline RtShadowLayerPush rtShadowLayerPush(std::uint32_t trace, std::uint32_t layered_points,
                                           std::uint32_t layered_spots, bool voxels_out_of_sun,
                                           bool voxels_out_of_locals) {
    RtShadowLayerPush p;
    p.z = (trace & 3u) | (voxels_out_of_sun ? 4u : 0u) | (voxels_out_of_locals ? 8u : 0u) |
          ((layered_spots & 0xFFu) << 4u);
    p.y = layered_points & 0xFFFFu;
    p.w = layered_points >> 16u;
    return p;
}

// Una mascara de capas en la firma de la luz de una sonda (VulkanRenderer::
// lightingSignature): de 4 en 4 bits (0..15). La firma se compara con una
// tolerancia relativa (3 %): con la mascara en dos mitades de 16 bits, quitar
// la capa 0 de 0xFFFF (1 de 65535) no contaba como cambio y la sonda no se
// recapturaba; con 4 bits, cualquier capa cambia un valor en 1 o mas.
inline void appendLayerSignature(std::vector<float>& signature, std::uint32_t mask) {
    for (std::uint32_t shift = 0; shift < 32u; shift += 4u) {
        signature.push_back(static_cast<float>((mask >> shift) & 0xFu));
    }
}

// --- Viewmodel -----------------------------------------------------------------

// Factor de escala en x/y (espacio de vista) que da al viewmodel su campo de
// vision: tan(fov_camara / 2) / tan(fov_viewmodel / 2).
inline float viewmodelFovScale(float camera_fov_y, float viewmodel_fov_y) {
    const float a = std::tan(std::clamp(camera_fov_y, 0.01f, 3.1f) * 0.5f);
    const float b = std::tan(std::clamp(viewmodel_fov_y, 0.01f, 3.1f) * 0.5f);
    return a / b;
}

// Cuanto se aleja el arma (escala uniforme desde el ojo) para que su punto mas
// cercano (viewmodel near) no lo corte el plano cercano de la camara. Nunca la
// acerca: la profundidad comprimida ya la pone delante de todo.
inline float viewmodelDepthScale(float camera_near, float viewmodel_near) {
    return std::max(1.0f, camera_near / std::max(viewmodel_near, 1e-4f));
}

// Matriz (en el mundo) que se antepone al transform de un actor del viewmodel:
// inversa(vista) * escala(k*s, k*s, s) * vista. Lo que estaba a d metros del
// ojo queda a s*d en la misma direccion de pantalla, abierto por el campo de
// vision del viewmodel. Identidad si no aplica (ortografica o sin viewmodel).
inline core::Mat4 viewmodelMatrix(const Camera& camera) {
    const Camera::Viewmodel& vm = camera.viewmodel();
    if (!vm.active() || camera.orthographic()) return core::Mat4::identity();
    const float k = viewmodelFovScale(camera.fovY(), vm.fov_y);
    const float s = viewmodelDepthScale(camera.nearPlane(), vm.near_plane);
    const core::Mat4 view = camera.view();
    return core::inverse(view) * core::scale(core::Vec3{k * s, k * s, s}) * view;
}

// Rango del viewport para el viewmodel: [0, depth_range] (profundidad de 0
// cerca a 1 lejos). Acotado para que siempre quede algo de rango.
inline float viewmodelDepthRange(const Camera::Viewmodel& vm) { return std::clamp(vm.depth_range, 0.0005f, 0.5f); }

// --- Contornos de juego ------------------------------------------------------------

// Siempre: alrededor de toda la silueta (tambien la tapada).
// Tapado: solo donde algo lo tapa (silueta a traves de paredes, MOBA), con
//         relleno opcional de la parte tapada.
// Visible: solo alrededor de lo que se ve.
enum class OutlineMode : std::uint32_t { Always = 0, Occluded = 1, Visible = 2 };

struct OutlineStyle {
    core::Vec3 color{1.0f, 0.6f, 0.1f};  // sRGB 0..1 (se mezcla sobre la imagen final)
    float alpha = 1.0f;                  // con el pulso ya aplicado
    float width = 2.0f;                  // pixeles de pantalla (0.5..15)
    OutlineMode mode = OutlineMode::Always;
    float occluded_fill = 0.0f;  // opacidad del relleno de la parte tapada (0..1)
};

// Lo que cabe en las push constants de game_outline.frag: 15 estilos (2
// enteros cada uno) y el hueco 15 con (cuantos, radio de busqueda en px).
inline constexpr std::uint32_t kMaxOutlineStyles = 15;

inline std::uint32_t outlineUnorm8(float v) {
    return static_cast<std::uint32_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
}

// word0 = RGBA8 (r en el byte bajo); word1 = grosor en 1/16 px (bits 0-7),
// modo (bits 8-9) y relleno de lo tapado (bits 16-23).
inline std::array<std::uint32_t, 2> packOutlineStyle(const OutlineStyle& style) {
    const std::uint32_t color = outlineUnorm8(style.color.x) | (outlineUnorm8(style.color.y) << 8) |
                                (outlineUnorm8(style.color.z) << 16) | (outlineUnorm8(style.alpha) << 24);
    const auto width = static_cast<std::uint32_t>(std::lround(std::clamp(style.width, 0.5f, 15.9f) * 16.0f));
    const std::uint32_t params = (width & 0xFFu) | ((static_cast<std::uint32_t>(style.mode) & 3u) << 8) |
                                 (outlineUnorm8(style.occluded_fill) << 16);
    return {color, params};
}

inline float unpackOutlineWidth(std::uint32_t params) { return static_cast<float>(params & 0xFFu) / 16.0f; }
inline OutlineMode unpackOutlineMode(std::uint32_t params) { return static_cast<OutlineMode>((params >> 8) & 3u); }

// Pulso del contorno: multiplica a la opacidad, de `minimum` a 1 con
// `speed_hz` ciclos por segundo (0 = fijo en 1).
inline float outlinePulse(float time_seconds, float speed_hz, float minimum) {
    if (speed_hz <= 0.0f) return 1.0f;
    const float m = std::clamp(minimum, 0.0f, 1.0f);
    const float wave = 0.5f + 0.5f * std::cos(time_seconds * speed_hz * 2.0f * core::kPi);
    return m + (1.0f - m) * wave;
}

// Contornos de un frame: los estilos distintos (como mucho kMaxOutlineStyles;
// los de mas usan el ultimo) y los actores con el suyo (indice en styles).
struct OutlinedActor {
    std::uint32_t actor = 0;  // indice en Scene::actors()
    std::uint32_t style = 0;
};
struct GameOutlines {
    std::vector<OutlineStyle> styles;
    std::vector<OutlinedActor> actors;
    bool empty() const { return actors.empty() || styles.empty(); }

    // Indice del estilo (reutiliza uno igual ya anadido).
    std::uint32_t addStyle(const OutlineStyle& style) {
        const std::array<std::uint32_t, 2> packed = packOutlineStyle(style);
        for (std::size_t i = 0; i < styles.size(); ++i) {
            if (packOutlineStyle(styles[i]) == packed) return static_cast<std::uint32_t>(i);
        }
        if (styles.size() >= kMaxOutlineStyles) return kMaxOutlineStyles - 1;
        styles.push_back(style);
        return static_cast<std::uint32_t>(styles.size() - 1);
    }

    // Las push constants de game_outline.frag (32 enteros: 128 bytes).
    std::array<std::uint32_t, 32> pack() const {
        std::array<std::uint32_t, 32> out{};
        float radius = 0.0f;
        const std::size_t count = std::min<std::size_t>(styles.size(), kMaxOutlineStyles);
        for (std::size_t i = 0; i < count; ++i) {
            const std::array<std::uint32_t, 2> p = packOutlineStyle(styles[i]);
            out[i * 2] = p[0];
            out[i * 2 + 1] = p[1];
            radius = std::max(radius, unpackOutlineWidth(p[1]));
        }
        out[30] = static_cast<std::uint32_t>(count);
        out[31] = static_cast<std::uint32_t>(std::ceil(radius));
        return out;
    }
};

}  // namespace cramion::scene

#endif  // CRAMION_SCENE_RENDER_LAYERS_H
