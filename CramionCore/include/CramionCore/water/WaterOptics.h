#ifndef CRAMION_CORE_WATER_OPTICS_H
#define CRAMION_CORE_WATER_OPTICS_H

// El color del agua de verdad. No es una paleta: sale de lo que el agua lleva
// dentro, que es lo que le da a cada rio el suyo. Cuatro cosas, con sus
// coeficientes medidos (por metro, en el rojo, el verde y el azul):
//
//   el agua pura      se traga el rojo: por eso un lago de montana es azul
//   los taninos       lo que sueltan las hojas y la turba. Se tragan el azul:
//                     ambar donde cubre poco y casi negro donde cubre
//   el sedimento      barro en suspension: devuelve la luz (color cafe con
//                     leche) y no deja ver el fondo
//   las algas         se tragan el azul y el rojo: verde
//
// De ahi salen la luz que se pierde por metro y la que vuelve de lo hondo, y
// con ellas los tres numeros que entiende el sombreador (waterExtinction en
// water_common.glsl). Las mismas valen para el agua vista por encima, desde
// dentro, en los reflejos y en el path tracing.

#include "CramionCore/water/Water.h"

#include <CramionFX/core/Math.h>

namespace cramion::water {

// Lo que lleva el agua.
struct WaterContent {
    float tannin = 0.0f;    // 1/m a 440 nm: 0,1 un torrente, 2-4 un rio de bosque, 10 el rio Negro
    float sediment = 0.0f;  // g/m3: 1 un torrente, 20 un rio ancho, 500 una riada
    float algae = 0.0f;     // mg/m3 de clorofila: 0,2 un lago alpino, 30 un estanque verde
};

struct WaterOptics {
    core::Vec3 absorption{};  // 1/m
    core::Vec3 backscatter{};  // 1/m: la luz que da la vuelta
    core::Vec3 reflectance{};  // lo que vuelve de un agua sin fondo, como el color de una superficie mate
    // Lo que se pierde mirando el fondo: la luz baja hasta el y vuelve.
    core::Vec3 extinction{};
    // Lo mismo, como lo pide el sombreador (GpuWaterBody).
    core::Vec3 shallow{};
    core::Vec3 deep{};
    float clarity = 1.0f;
};

WaterOptics naturalWater(const WaterContent& content);

// La que se dibuja: la natural del componente (WaterBody::natural_color) o la de
// sus tres colores puestos a mano.
WaterOptics waterOptics(const WaterBody& body);

// Aguas de sitios conocidos.
struct NaturalWater {
    const char* id = "";
    const char* name = "";
    const char* help = "";
    WaterContent content;
};
inline constexpr int kNaturalWaterCount = 8;
const NaturalWater& naturalWaterAt(int index);
const NaturalWater* findNaturalWater(const char* id);  // nullptr si no hay

}  // namespace cramion::water

#endif  // CRAMION_CORE_WATER_OPTICS_H
