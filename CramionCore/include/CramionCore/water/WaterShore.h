#ifndef CRAMION_CORE_WATER_SHORE_H
#define CRAMION_CORE_WATER_SHORE_H

// Las olas que llegan a la playa.
//
// El mapa de llegada: para cada sitio de la costa, cuanto tarda una ola en
// llegar a la orilla (a la velocidad que le deja el fondo: se frena, se dobla
// y se pone paralela a la playa), a que punto llega, con que pendiente y
// cuanto mar abierto tiene delante. Se hace en un hilo, a partir del suelo que
// guarda WaterGround, cuando ese suelo cambia; la GPU recibe los mismos datos.
//
// La forma de las olas (como se arman, rompen y suben por la arena) esta en
// CramionFX/shaders/water_shore.glsl, el mismo archivo para la GPU y la CPU.

#include <CramionFX/core/Math.h>

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace cramion::water {

// El oleaje que llega a la playa de un agua.
struct ShoreSea {
    float period = 7.0f;   // s entre olas
    float height = 0.0f;   // altura al romper de una ola grande normal (m); 0 = sin olas de orilla
    float variety = 1.0f;  // 0 = todas iguales, 1 = como en la vida real
    float power = 1.0f;    // fuerza de la rotura
    core::Vec2 wind{1.0f, 0.0f};  // hacia donde va el oleaje (unidad)
};

struct ShoreLevel {
    static constexpr int kSize = 256;  // celdas por lado
    float cell = 2.0f;                 // m
    core::Vec2 corner{};               // celda (0, 0), desde el origen del agua (m)
    bool waves = false;                // hay alguna orilla a la que lleguen olas
    // Con la precision de la textura (medio float): la CPU y la GPU leen exactamente lo mismo.
    std::vector<core::Vec4> arrival;   // llegada (s), pie (x, z: desde la propia celda, m) y pendiente
    std::vector<core::Vec4> depth;     // hondura (m), mar abierto, y de alrededor: la menor hondura y el mayor mar abierto
    std::vector<std::uint16_t> texels; // las dos, una detras de otra, para la GPU (rgba16f)
    std::uint64_t version = 0;
};
struct ShoreMap {
    static constexpr int kLevels = 2;  // celdas de 2 y de 8 m (los dos niveles gruesos de GroundMap)
    core::Vec3 origin{};               // del agua, al hacerlo
    std::array<std::shared_ptr<const ShoreLevel>, kLevels> levels;
};

// Un nivel, a partir de las alturas del suelo (kSize x kSize por filas; GroundMap::kNone = no hay suelo: mar abierto).
// `corner` = la celda (0, 0) en el mundo, `origin` = el agua, `wind` = hacia donde va el oleaje, `height` = el de ShoreSea.
ShoreLevel buildShoreLevel(const std::vector<float>& heights, core::Vec2 corner, float cell, const core::Vec3& origin,
                           core::Vec2 wind, float height);

// Lo mantiene al dia con el suelo de ahora (water::ground(), el mismo hilo que updateGround). `wait` = hecho al volver
// (las pruebas); si no, en un hilo.
void updateShore(const core::Vec3& origin, const ShoreSea& sea, bool wait = false);
void clearShore();
std::shared_ptr<const ShoreMap> shoreMap();  // nulo = aun no hay; vale desde cualquier hilo

// Altura (m, sobre el nivel del agua) que suman las olas de orilla en `p` (x, z desde el origen del agua): la misma
// superficie que se dibuja, menos el labio que vuelca (no aguanta nada).
float shoreHeight(const ShoreMap& map, const ShoreSea& sea, core::Vec2 p, float time);
// Un punto de la superficie que se dibuja: lo que en calma estaba en `p` acaba en p + (x, z) a la altura y.
core::Vec3 shoreDisplacement(const ShoreMap& map, const ShoreSea& sea, core::Vec2 p, float time);

}  // namespace cramion::water

#endif  // CRAMION_CORE_WATER_SHORE_H
