#ifndef CRAMION_SCENE_ATMOSPHERE_H
#define CRAMION_SCENE_ATMOSPHERE_H

// La atmosfera del cielo fisico (shaders/sky_lut.frag) en la CPU: lo que deja
// pasar el aire desde fuera hasta el suelo en una direccion. De ahi sale el
// "sol fisico" del post-procesado (Luz fisica > physical_sun): el color y la
// intensidad del sol que llega al suelo, como el "Atmosphere Sun Light" de
// Unreal (Hillaire, "A Scalable and Production Ready Sky and Atmosphere
// Rendering Technique", EGSR 2020). A mediodia el sol es blanco calido (el
// aire quita algo de azul), al atardecer dorado y mas tenue, y al ponerse
// rojo: con el mismo aire que colorea el cielo, asi que sol y cielo cuadran.
//
// Mismos coeficientes que sky_lut.frag: si se cambia uno, se cambia el otro.

#include "CramionFX/core/Math.h"

#include <algorithm>
#include <cmath>

namespace cramion::scene::atmosphere {

// Unidades: kilometros (como sky_lut.frag).
constexpr double kGroundRadius = 6360.0;
constexpr double kAtmosphereRadius = 6460.0;
constexpr double kViewerHeight = 0.2;
constexpr double kRayleighScatteringR = 5.802e-3;
constexpr double kRayleighScatteringG = 13.558e-3;
constexpr double kRayleighScatteringB = 33.1e-3;
constexpr double kRayleighScale = 8.0;
constexpr double kMieExtinction = 4.440e-3;
constexpr double kMieScale = 1.2;
constexpr double kOzoneR = 0.650e-3;
constexpr double kOzoneG = 1.881e-3;
constexpr double kOzoneB = 0.085e-3;

// Intensidad del sol fuera de la atmosfera en las unidades de la luz
// direccional del motor (con pi dentro, como Scene::updateSun). Con el aire
// de mediodia (~0.94 en el rojo) queda en ~2.8: algo mas que el 2.4 de
// siempre, para que el sol a pleno dia ilumine ~4-5 veces mas que el cielo
// (lo que se mide en un dia despejado: ~100 000 lx de sol y ~20 000 del
// cielo, Frostbite/Filament).
constexpr float kPhysicalSunIntensity = 3.0f;
// El disco del sol (lighting.frag, kSunDiskRadiance) con el sol alto: lo que
// valia el tinte a mano de siempre a mediodia.
constexpr float kZenithPeak = 0.94f;

// Transmitancia (rgb, 0..1) desde la camara (a kViewerHeight km sobre el
// suelo) hasta fuera de la atmosfera hacia `to_light` (unitaria). 0 si el
// planeta la tapa. Integracion numerica con pasos mas cortos cerca de la
// camara (donde el aire es denso): con el sol rasante el camino tiene cientos
// de kilometros y casi todo el aire esta en los primeros.
inline core::Vec3 transmittance(const core::Vec3& to_light, double viewer_height_km = kViewerHeight) {
    const double length = std::sqrt(static_cast<double>(to_light.x) * to_light.x +
                                    static_cast<double>(to_light.y) * to_light.y +
                                    static_cast<double>(to_light.z) * to_light.z);
    if (!(length > 1e-9)) return core::Vec3{0.0f, 0.0f, 0.0f};
    const double mu = static_cast<double>(to_light.y) / length;  // coseno con la vertical
    const double r0 = kGroundRadius + std::max(viewer_height_km, 0.0);
    // El suelo: el rayo baja y pasa por debajo del radio del planeta.
    if (mu < 0.0 && r0 * r0 * (1.0 - mu * mu) < kGroundRadius * kGroundRadius) {
        return core::Vec3{0.0f, 0.0f, 0.0f};
    }
    const double b = r0 * mu;
    const double distance_out = -b + std::sqrt(std::max(b * b - r0 * r0 + kAtmosphereRadius * kAtmosphereRadius, 0.0));
    constexpr int kSteps = 64;
    double depth_r = 0.0;
    double depth_m = 0.0;
    double depth_o = 0.0;
    double previous = 0.0;
    for (int i = 1; i <= kSteps; ++i) {
        // Pasos cuadraticos: el tramo i va de (i-1)^2 a i^2 (por kSteps^2).
        const double u = static_cast<double>(i) / kSteps;
        const double s1 = distance_out * u * u;
        const double ds = s1 - previous;
        const double s = 0.5 * (s1 + previous);
        previous = s1;
        const double height = std::sqrt(r0 * r0 + s * s + 2.0 * r0 * s * mu) - kGroundRadius;
        depth_r += std::exp(-height / kRayleighScale) * ds;
        depth_m += std::exp(-height / kMieScale) * ds;
        depth_o += std::max(0.0, 1.0 - std::abs(height - 25.0) / 15.0) * ds;
    }
    const auto channel = [&](double rayleigh, double ozone) {
        return static_cast<float>(std::exp(-(rayleigh * depth_r + kMieExtinction * depth_m + ozone * depth_o)));
    };
    return core::Vec3{channel(kRayleighScatteringR, kOzoneR), channel(kRayleighScatteringG, kOzoneG),
                      channel(kRayleighScatteringB, kOzoneB)};
}

struct PhysicalSun {
    core::Vec3 color{1.0f, 1.0f, 1.0f};  // como DirectionalLight::color (el shader lo eleva a 2.2)
    float intensity = 0.0f;               // como DirectionalLight::intensity
    // Tinte LINEAL del disco del sol (GpuLights::sky_tint, lighting.frag): lo
    // que hay que multiplicar al tinte a mano de skyColor() para que el disco
    // tenga el color y el brillo de la luz que llega.
    core::Vec3 disk_tint{1.0f, 1.0f, 1.0f};
};

// El sol que llega al suelo con el sol en `to_sun` (unitaria; y = seno de su
// altura). Por debajo del horizonte, intensidad 0 (de noche manda la luna de
// Scene::updateSun).
inline PhysicalSun physicalSun(const core::Vec3& to_sun) {
    PhysicalSun out;
    const core::Vec3 t = transmittance(to_sun);
    const float peak = std::max({t.x, t.y, t.z});
    // Al ocultarse tras el horizonte (el disco mide ~0.5 grados y el terreno
    // lejano lo tapa antes) se apaga del todo, sin salto con la luna.
    const float y = to_sun.y;
    const float fade = std::clamp(y / 0.035f, 0.0f, 1.0f);
    const float horizon = fade * fade * (3.0f - 2.0f * fade);
    if (!(peak > 1e-6f) || horizon <= 0.0f) {
        out.color = core::Vec3{1.0f, 0.5f, 0.25f};
        out.intensity = 0.0f;
        out.disk_tint = core::Vec3{0.0f, 0.0f, 0.0f};
        return out;
    }
    const core::Vec3 linear{t.x / peak, t.y / peak, t.z / peak};
    const auto srgb = [](float c) { return std::pow(std::clamp(c, 0.0f, 1.0f), 1.0f / 2.2f); };
    out.color = core::Vec3{srgb(linear.x), srgb(linear.y), srgb(linear.z)};
    out.intensity = kPhysicalSunIntensity * peak * horizon;
    // Tinte a mano del disco en lighting.frag (skyColor): de (1, 0.35, 0.10)
    // rasante a (1, 0.96, 0.90) con el sol alto. El disco fisico = la luz que
    // llega (respecto a la de mediodia).
    const float high = std::clamp(y / 0.35f, 0.0f, 1.0f);
    const float k = high * high * (3.0f - 2.0f * high);
    const core::Vec3 hand{1.0f, 0.35f + (0.96f - 0.35f) * k, 0.10f + (0.90f - 0.10f) * k};
    const float scale = horizon / kZenithPeak;
    out.disk_tint = core::Vec3{std::min(t.x * scale / hand.x, 4.0f), std::min(t.y * scale / hand.y, 4.0f),
                               std::min(t.z * scale / hand.z, 4.0f)};
    return out;
}

}  // namespace cramion::scene::atmosphere

#endif  // CRAMION_SCENE_ATMOSPHERE_H
