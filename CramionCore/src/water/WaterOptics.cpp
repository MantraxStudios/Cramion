#include "CramionCore/water/WaterOptics.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace cramion::water {
namespace {

using core::Vec3;

// Las longitudes de onda de los tres colores de la pantalla (sRGB): 610, 545 y
// 465 nm.

// Agua pura (Pope y Fry, 1997) y lo que ella misma devuelve (Morel, 1974).
constexpr Vec3 kWaterAbsorption{0.2644f, 0.0511f, 0.0101f};
constexpr Vec3 kWaterBackscatter{0.0006f, 0.0010f, 0.0018f};
// Materia organica disuelta (taninos): cae con la longitud de onda,
// exp(-0,015 (l - 440)) (Bricaud, 1981).
constexpr Vec3 kTannin{0.0781f, 0.2070f, 0.6873f};
// Mineral en suspension, por g/m3 (Babin, 2003).
constexpr Vec3 kSedimentAbsorption{0.0050f, 0.0105f, 0.0263f};
constexpr Vec3 kSedimentBackscatter{0.0107f, 0.0115f, 0.0126f};
// Algas: la absorcion de su clorofila a 440 nm es 0,0654 C^0,728 (Bricaud, 1998).
constexpr Vec3 kAlgae{0.22f, 0.18f, 0.85f};

// La luz baja hasta el fondo y vuelve al ojo; el sombreador solo cuenta la
// vuelta. Con el sol a media altura y la vista normal, la bajada es unas ocho
// decimas de la vuelta.
constexpr float kThereAndBack = 1.8f;
// El agua del sombreador recibe un tercio del sol y todo el cielo (inner_light):
// a mediodia, la mitad de la luz que una superficie de fuera.
constexpr float kInnerLight = 0.5f;

// waterExtinction() en water_common.glsl: (1,05 - shallow) 2,3 / clarity.
constexpr float kShallowTop = 1.05f;
constexpr float kExtinctionScale = 2.3f;
constexpr float kMinClarity = 0.05f;
constexpr float kMaxClarity = 60.0f;

float clean(float value, float top) { return std::isfinite(value) ? std::clamp(value, 0.0f, top) : 0.0f; }

float& channel(Vec3& v, int i) { return i == 0 ? v.x : i == 1 ? v.y : v.z; }
float channel(const Vec3& v, int i) { return i == 0 ? v.x : i == 1 ? v.y : v.z; }

constexpr std::array<NaturalWater, kNaturalWaterCount> kKnown = {{
    {"montana", "Torrente de montana", "Limpia: se ve el fondo a varios metros, verde azulada en las pozas", {0.15f, 0.8f, 0.2f}},
    {"bosque", "Rio de bosque", "Taninos de las hojas: ambar en la orilla, casi negra donde cubre", {2.6f, 2.5f, 1.0f}},
    {"negro", "Rio negro", "Mucha materia organica, como el Negro: te rojizo y un espejo oscuro", {9.0f, 2.0f, 0.5f}},
    {"ancho", "Rio ancho", "Sedimento y algas: verde pardo, el fondo se pierde a un metro", {1.1f, 14.0f, 9.0f}},
    {"riada", "Riada", "Barro: cafe con leche, sin fondo", {2.0f, 420.0f, 2.0f}},
    {"alpino", "Lago alpino", "La mas clara: azul", {0.03f, 0.25f, 0.15f}},
    {"glaciar", "Lago glaciar", "Harina de roca en suspension: turquesa lechoso", {0.03f, 7.0f, 0.1f}},
    {"estanque", "Estanque verde", "Algas: verde espeso", {1.6f, 6.0f, 45.0f}},
}};

}  // namespace

WaterOptics naturalWater(const WaterContent& content) {
    const float tannin = clean(content.tannin, 60.0f);
    const float sediment = clean(content.sediment, 5000.0f);
    const float algae = clean(content.algae, 500.0f);
    const float algae_absorption = algae > 0.0f ? 0.0654f * std::pow(algae, 0.728f) : 0.0f;
    // Lo que devuelven las algas (Loisel y Morel, 1998), como mucho un 1 % de lo que dispersan.
    const float algae_backscatter =
        algae > 0.0f ? 0.416f * std::pow(algae, 0.766f) *
                           std::clamp(0.002f + 0.01f * (0.5f - 0.25f * std::log10(algae)), 0.002f, 0.01f)
                     : 0.0f;

    WaterOptics o;
    float strongest = 0.0f;
    for (int i = 0; i < 3; ++i) {
        const float a = channel(kWaterAbsorption, i) + tannin * channel(kTannin, i) +
                        sediment * channel(kSedimentAbsorption, i) + algae_absorption * channel(kAlgae, i);
        const float bb = channel(kWaterBackscatter, i) + sediment * channel(kSedimentBackscatter, i) + algae_backscatter;
        channel(o.absorption, i) = a;
        channel(o.backscatter, i) = bb;
        // Lo que sale de un agua sin fondo (Gordon, 1988) y lo que se queda en
        // la superficie al salir (Lee, 2002), como el color de algo mate.
        const float u = bb / (a + bb);
        const float inside = (0.0949f + 0.0794f * u) * u;
        const float outside = 0.52f * inside / (1.0f - 1.7f * inside);
        channel(o.reflectance, i) = 3.14159265f * outside;
        channel(o.deep, i) = std::min(channel(o.reflectance, i) / kInnerLight, 0.6f);
        channel(o.extinction, i) = (a + bb) * kThereAndBack;
        strongest = std::max(strongest, channel(o.extinction, i));
    }
    o.clarity = std::clamp(kShallowTop * kExtinctionScale / strongest, kMinClarity, kMaxClarity);
    for (int i = 0; i < 3; ++i) {
        channel(o.shallow, i) = std::clamp(kShallowTop - channel(o.extinction, i) * o.clarity / kExtinctionScale, 0.0f, 1.0f);
    }
    return o;
}

WaterOptics waterOptics(const WaterBody& body) {
    if (body.natural_color) return naturalWater({body.tannin, body.sediment, body.algae});
    WaterOptics o;
    o.shallow = body.shallow_color;
    o.deep = body.deep_color;
    o.clarity = body.clarity;
    o.reflectance = body.deep_color * kInnerLight;
    for (int i = 0; i < 3; ++i) {
        channel(o.extinction, i) = (kShallowTop - std::clamp(channel(o.shallow, i), 0.0f, 1.0f)) * kExtinctionScale /
                                   std::max(body.clarity, kMinClarity);
        channel(o.absorption, i) = channel(o.extinction, i) / kThereAndBack;
    }
    return o;
}

const NaturalWater& naturalWaterAt(int index) {
    return kKnown[static_cast<std::size_t>(std::clamp(index, 0, kNaturalWaterCount - 1))];
}

const NaturalWater* findNaturalWater(const char* id) {
    if (id == nullptr) return nullptr;
    for (const NaturalWater& water : kKnown) {
        if (std::strcmp(water.id, id) == 0) return &water;
    }
    return nullptr;
}

}  // namespace cramion::water
