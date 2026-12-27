// Valle.h: donde esta el rio (la misma curva con la que se tallo el terreno).
#pragma once

#include <cramion/Script.h>

#include <cmath>

using namespace cramion;

namespace valle {

// El eje del rio: su X en cada Z. El agua baja hacia +Z.
inline float eje(float z) {
    return 95.0f * std::sin(z / 560.0f + 0.3f) + 58.0f * std::sin(z / 158.0f + 0.6f) + 26.0f * std::sin(z / 73.0f + 2.1f);
}

// Altura del agua: siete centimetros menos cada cien metros.
inline float agua(float z) { return -0.0007f * z; }

inline Vec3 rio(float z, float altura = 0.0f) { return Vec3{eje(z), agua(z) + altura, z}; }

}  // namespace valle
