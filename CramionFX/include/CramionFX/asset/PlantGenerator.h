#ifndef CRAMION_ASSET_PLANT_GENERATOR_H
#define CRAMION_ASSET_PLANT_GENERATOR_H

// Plantas bajas procedurales (hierba alta, trebol, helechos, juncos, flores
// silvestres, cardos, matorral...), hermanas pequenas de TreeGenerator. Las
// reparte y las dibuja la GPU entre la hierba de los terrenos (TerrainGrass).
//
//   - Cada tipo es un esqueleto con las reglas de la planta de verdad (rosetas,
//     hojas opuestas en cruz, frondas con sus pinnas, capitulos con petalos,
//     espigas) convertido en hojas CURVADAS (dos arcos: la base casi recta y la
//     punta caida), tallos y flores. Sin texturas: el dibujo fino (nervios,
//     vetas, manchas, bordes secos) lo hace plant.frag por pixel con las UV.
//   - kPlantVariants formas distintas por tipo y kPlantLods niveles de detalle
//     del MISMO esqueleto (la silueta no salta): menos tramos y menos hojas,
//     mas anchas.
//   - Datos por vertice para el viento (flexibilidad, temblor, fase) y la luz
//     (oclusion, translucidez, rugosidad), y cuanto le afecta el tinte de la
//     especie y la sequedad (un petalo no se seca como una hoja).

#include "CramionFX/core/Math.h"

#include <cstdint>
#include <vector>

namespace cramion::asset {

enum class PlantKind : int {
    ShortGrass = 0,  // mata de hierba corta
    TallGrass,       // hierba alta con espiga
    DryTussock,      // mata seca
    Clover,          // trebol
    Broadleaf,       // llanten: roseta de hoja ancha
    Fern,            // helecho
    Rush,            // junco
    Cattail,         // totora (espadana)
    Daisy,           // margarita
    Poppy,           // amapola
    Buttercup,       // boton de oro
    Lavender,        // espliego
    Thistle,         // cardo
    Nettle,          // ortiga
    Heather,         // brezo
    Shrub,           // arbustillo (jara, retama)
};
inline constexpr int kPlantKindCount = 16;
inline constexpr int kPlantVariants = 3;
inline constexpr int kPlantLods = 3;
// Nombre para el usuario ("Hierba alta con espiga").
const char* plantKindName(PlantKind kind);

// Material de cada vertice: que dibuja plant.frag con las UV. Los de "recorte"
// quitan pixeles para dar el contorno (dientes, lobulos, pinnas), que asi no
// cuesta triangulos.
enum class PlantMaterial : int {
    Blade = 0,     // hoja de hierba: nervios paralelos y punta seca
    Leaf,          // hoja ancha: nervio central y laterales
    Stem,          // tallo redondo
    Petal,         // petalo
    Seed,          // espiga, grano
    Wood,          // ramita con corteza
    Disc,          // centro de una flor
    Clover,        // foliolo con su mancha clara en V
    Frond,         // pinna de helecho (recorte: lobulos)
    FrondCard,     // fronda entera en una tira (recorte: las pinnas; de lejos)
    Spiny,         // hoja de cardo (recorte: lobulos con pinchos)
    Serrate,       // hoja de borde dentado (recorte)
    Needle,        // ramita de hojas diminutas en una tira (recorte)
    Cluster,       // racimo de hojas en una tarjeta (recorte; de lejos)
};
inline constexpr int kPlantMaterialCount = 14;

// 32 bytes (plant.vert).
struct PlantVertex {
    float px, py, pz;     // metros, a escala 1, con el pie en el origen
    std::int16_t nx, ny;  // normal octaedrica (snorm16; en el eje Y arriba)
    std::uint32_t color;  // RGBA8: color (sRGB) y oclusion
    std::int16_t u, v;    // u: -1..1 de borde a borde; v: 0..1 a lo largo (snorm16)
    std::uint32_t anim;   // RGBA8: flexibilidad, temblor, fase, material
    std::uint32_t look;   // RGBA8: translucidez, rugosidad, cuanto toma el tinte, cuanto se seca
};
static_assert(sizeof(PlantVertex) == 32, "PlantVertex debe coincidir con plant.vert");

struct PlantMeshData {
    std::vector<PlantVertex> vertices;
    std::vector<std::uint16_t> indices;
    float height = 0.3f;  // metros, a escala 1
    float radius = 0.2f;  // en planta, desde el pie
};

// `variant` 0..kPlantVariants-1; `lod` 0 cerca, 1 media, 2 lejos. Siempre la
// misma malla para los mismos valores. Cualquier hilo.
PlantMeshData buildPlant(PlantKind kind, int variant, int lod);

}  // namespace cramion::asset

#endif  // CRAMION_ASSET_PLANT_GENERATOR_H
