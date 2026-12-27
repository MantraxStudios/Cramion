#ifndef CRAMION_ASSET_CLOSE_DETAIL_H
#define CRAMION_ASSET_CLOSE_DETAIL_H

#include <cstdint>
#include <vector>

// Detalle de cerca: el relieve fino que se le pone a una textura cuando la
// camara se acerca tanto que cada uno de sus texeles ocupa varios pixeles. La
// imagen no guarda nada mas pequeno que un texel; sin esto la superficie se ve
// borrosa por grande que sea la textura (close_detail.glsl).
//
// Es una sola imagen para todos los materiales, repetida cada
// kCloseDetailTexels texeles de la textura que la lleva: su grano va siempre
// justo por debajo del texel, sea la textura de 1K o de 8K.
namespace cramion::asset {

inline constexpr std::uint32_t kCloseDetailSize = 512;
// Texeles de la textura del material que cubre una repeticion (la imagen tiene
// kCloseDetailSize / esto = 8 muestras por texel: hasta 8 veces de aumento).
inline constexpr std::uint32_t kCloseDetailTexels = 64;

// RGBA8, `size` x `size` (potencia de dos), sin costura al repetirse:
//   rg = pendiente del relieve en u y v (0.5 = plano)
//   b  = altura (0.5 = la media)
//   a  = grano mas ancho, para que el brillo no sea igual en todas partes
// La media de cada canal es 0.5: en los mips pequenos no queda nada.
std::vector<std::uint8_t> closeDetailImage(std::uint32_t size = kCloseDetailSize);

}  // namespace cramion::asset

#endif  // CRAMION_ASSET_CLOSE_DETAIL_H
