#ifndef CRAMION_ASSET_PLANT_GENERATOR_H
#define CRAMION_ASSET_PLANT_GENERATOR_H

// Plantas bajas procedurales (hierba alta, trebol, helechos, juncos, flores
// silvestres, cardos, arbustos, zarzas, hiedra...) y lo que cae al suelo
// (ramas, hojarasca, pinas, setas, piedras), hermanas pequenas de
// TreeGenerator. Las reparte y las dibuja la GPU entre la hierba de los
// terrenos (TerrainGrass).
//
//   - Cada tipo es un esqueleto con las reglas de la planta de verdad (rosetas,
//     hojas opuestas en cruz, frondas con sus pinnas, capitulos con petalos,
//     espigas) convertido en hojas CURVADAS (dos arcos: la base casi recta y la
//     punta caida), tallos y flores. Sin texturas: el dibujo fino (nervios,
//     vetas, manchas, bordes secos) lo hace plant.frag por pixel con las UV.
//   - kPlantVariants formas distintas por tipo y hasta kPlantLods niveles de
//     detalle del MISMO esqueleto (la silueta no salta): menos tramos y menos
//     hojas, mas anchas.
//   - Los arbustos tienen volumen: tallos y ramas de madera que salen del pie y
//     miles de hojas de verdad en la punta de sus ramitas. De lejos, cada ramita
//     (y despues cada rama) es una pieza doblada con su dibujo, que se hace
//     proyectando esas mismas hojas (buildPlantCluster): no cambia ni la silueta
//     ni el color.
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
    // --- Arbustos ---
    Boxwood,         // boj, lentisco: redondo, de hoja pequena
    Rockrose,        // jara, con flor blanca
    Broom,           // retama, con flor amarilla
    Gorse,           // aulaga, tojo: pinchos y flor amarilla
    Hawthorn,        // espino, con sus bayas
    Rosemary,        // romero
    TallHeath,       // brezo alto
    BushWillow,      // sauce de ribera, mimbre
    Sapling,         // brote de arbol
    // --- Zarzas, trepadoras y matas grandes ---
    Bramble,         // zarza: canas en arco que se cruzan, con moras
    Ivy,             // hiedra por el suelo
    Bracken,         // helecho grande
    Reed,            // cana, carrizo
    TallTussock,     // hierba alta en macolla
    // --- Caido en el suelo ---
    DeadBranch,      // ramas secas
    Twigs,           // ramitas
    LeafLitter,      // hojarasca
    PineCones,       // pinas
    Mushrooms,       // setas
    Stones,          // piedras sueltas
    Pebbles,         // guijarros
};
inline constexpr int kPlantKindCount = 37;
inline constexpr int kPlantVariants = 3;
inline constexpr int kPlantLods = 4;
// Los niveles que tiene de verdad ese tipo (3 o 4).
int plantLods(PlantKind kind);
// Con volumen de mata: su luz sigue la forma de la mata entera y no la de cada
// hoja (plant.frag).
bool plantHasVolume(PlantKind kind);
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
    Ivy,           // hoja de hiedra (recorte: cinco puntas)
    Rock,          // piedra
    DeadLeaf,      // hoja caida, seca y enrollada (recorte)
    Cap,           // sombrero de seta
    // Desde aqui, ramitas con su dibujo: kPlantClusterMaterial + capa de buildPlantCluster.
};
inline constexpr int kPlantMaterialCount = 18;
inline constexpr int kPlantClusterMaterial = 32;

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

// `variant` 0..kPlantVariants-1; `lod` 0 cerca .. plantLods(kind)-1 lejos. Siempre
// la misma malla para los mismos valores. Cualquier hilo.
PlantMeshData buildPlant(PlantKind kind, int variant, int lod);

// Los dibujos de las ramitas de los arbustos: para cada uno, una ramita con sus
// hojas (de media distancia) y una rama con varias (de lejos), proyectadas sobre
// un cuadro de kPlantClusterSize. RGBA8 lineal: claridad respecto al color de la
// especie (0.5 = igual), normal (x, y) y recorte. Todos los niveles (mip)
// seguidos; el recorte cubre lo mismo en todos. Cualquier hilo.
inline constexpr int kPlantClusterSize = 256;
inline constexpr int kPlantClusterMips = 9;
inline constexpr int kPlantClusterLayers = 21;
std::vector<std::uint8_t> buildPlantCluster(int layer);

}  // namespace cramion::asset

#endif  // CRAMION_ASSET_PLANT_GENERATOR_H
