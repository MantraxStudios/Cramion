#ifndef CRAMION_CORE_WATER_GROUND_H
#define CRAMION_CORE_WATER_GROUND_H

// El suelo bajo el agua alrededor de la camara: con el, las olas se achican con
// la hondura y mueren en la orilla (sampleWater en la CPU y water_maps.comp en
// la GPU leen los mismos datos).
//
// Tres niveles de 256 x 256 celdas (0.5, 2 y 8 m: 128 m, 512 m y 2 km), en
// anillo: al moverse la camara solo se calculan las filas y columnas que
// entran. Si el suelo cambia (terreno esculpido, bloques, zonas que se cargan)
// se rehace poco a poco.

#include <CramionFX/core/Math.h>

#include <array>
#include <cstdint>
#include <functional>
#include <vector>

namespace cramion::water {

class GroundMap {
public:
    static constexpr int kLevels = 3;
    static constexpr int kSize = 256;  // celdas por lado
    static constexpr std::array<float, kLevels> kCell = {0.5f, 2.0f, 8.0f};
    static constexpr float kNone = -100000.0f;  // sin suelo conocido

    // Altura del suelo en (x, z); false = ahi no hay. Se llama desde varios hilos.
    using Source = std::function<bool(float x, float z, float& height)>;

    // Lo centra en `center`. `signature` = firma de lo que hay en el suelo.
    // `levels`: solo los primeros (los demas, vacios). `rows`: las que se
    // rehacen por llamada y nivel cuando cambia el suelo.
    void update(const core::Vec3& center, std::uint64_t signature, const Source& source, int levels = kLevels, int rows = 24);
    void clear();

    // Altura interpolada con el nivel mas fino que la tenga; false = no se sabe.
    bool height(float x, float z, float& out) const;

    struct Level {
        std::vector<float> heights;  // celda (i, j) del mundo en [(j & 255) * 256 + (i & 255)]
        int corner_x = 0;            // celda del mundo de la esquina
        int corner_z = 0;
        bool placed = false;
        std::uint64_t version = 0;   // cambia con sus datos
        int stale_rows = 0;          // filas que faltan por rehacer
    };
    const Level& level(int i) const { return levels_[static_cast<std::size_t>(i)]; }

private:
    void fill(Level& level, float cell, int x0, int x1, int z0, int z1, const Source& source);

    std::array<Level, kLevels> levels_{};
    std::uint64_t signature_ = 0;
    std::uint64_t next_version_ = 0;
};

// El que usa el agua (uno por proceso). updateGround lo llama RenderSync cada
// frame; las consultas valen desde cualquier hilo.
void updateGround(const core::Vec3& center, std::uint64_t signature, const GroundMap::Source& source,
                  int levels = GroundMap::kLevels, int rows = 24);
void clearGround();
// El mismo hilo que llama a updateGround (sin bloqueo).
const GroundMap& ground();
// Hondura suave (m) del agua en reposo a la altura `level` en (x, z): lo que
// notan las olas. Negativa en tierra; kDeepWater si no se conoce el suelo.
inline constexpr float kDeepWater = 1000.0f;
float depthAt(float x, float z, float level);

}  // namespace cramion::water

#endif  // CRAMION_CORE_WATER_GROUND_H
