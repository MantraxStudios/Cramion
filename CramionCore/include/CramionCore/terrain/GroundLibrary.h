#ifndef CRAMION_CORE_TERRAIN_GROUND_LIBRARY_H
#define CRAMION_CORE_TERRAIN_GROUND_LIBRARY_H

// Biblioteca de suelos del motor: fotos de dominio publico (CC0) de hierba,
// tierra, roca, arena, nieve..., cada una con tres imagenes que se repiten:
//
//   <id>_Color.jpg   color (sRGB), sin sombras pintadas
//   <id>_Normal.jpg  relieve (OpenGL, +Y arriba)
//   <id>_Mapas.jpg   R = oclusion, G = rugosidad, B = altura
//
// y los juegos de ocho capas que usa el generador de terreno (Templado,
// Mediterraneo seco, Montana y nieve, Volcanico, Desierto y Costa). Cada capa
// lleva dos versiones, que se alternan por zonas (Terrain::no_repeat).
//
// Los archivos van con el motor (carpeta `suelos`, junto al ejecutable); al
// usarlos se copian al proyecto (copyGroundTextures): el juego solo lleva los
// que usa. De donde sale cada foto: `suelos/FUENTES.txt`.

#include "CramionCore/terrain/Terrain.h"

#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace cramion::terrain {

struct GroundMaterial {
    const char* id = "";     // como se llaman sus archivos
    const char* name = "";   // como se ensena
    const char* group = "";  // Hierba, Bosque, Tierra, Piedras, Roca, Arena, Nieve o Volcan
    float tiling = 2.0f;     // metros que mide la foto de verdad
    float relief = 0.03f;    // metros del hueco mas hondo a lo que mas sobresale
    float normal = 1.0f;     // fuerza de su normal
    float strata = 0.0f;     // bancos de roca en las paredes; > 0 = es una roca (se pinta de lado)
    core::Vec3 color{0.5f, 0.5f, 0.5f};  // su media (sRGB): para la capa sin texturas
};

const std::vector<GroundMaterial>& groundMaterials();
const GroundMaterial* findGroundMaterial(std::string_view id);  // nullptr si no hay

// Una capa de un juego.
struct GroundLayerPick {
    std::string name;      // el de la capa (de el sale si arde y si se pinta debajo de un camino)
    std::string first;     // id del material
    std::string second;    // el de su segunda version (vacio = sin ella)
    float amount = 0.4f;   // parte del suelo que lleva la segunda
    core::Vec3 tint{1.0f, 1.0f, 1.0f};
};

// Un juego: las ocho capas del generador, en su orden (kGenLayer*).
struct GroundSet {
    std::string id;    // "templado"
    std::string name;  // "Templado"
    std::string help;
    std::array<GroundLayerPick, 8> layers;
    // Con hierba en 3D sobre la primera capa, y sus colores (los de
    // foliage::Grass): los del suelo de debajo.
    bool grass = true;
    core::Vec3 grass_base{0.13f, 0.20f, 0.06f};
    core::Vec3 grass_tip{0.27f, 0.38f, 0.11f};
    core::Vec3 grass_dry{0.5f, 0.45f, 0.25f};
    float grass_amount = 1.0f;  // por la densidad pedida
    bool wet_shore = false;     // GenSettings::wet_shore: la ultima capa, en la orilla del mar
    float dry = 0.35f;  // manchas de la segunda capa
};

const std::vector<GroundSet>& groundSets();
const GroundSet* findGroundSet(std::string_view id);  // nullptr si no hay

// Una capa que es un dibujo entero (adoquines, baldosas, ladrillo, tablas...), por
// su nombre o el de su textura: con el "Sin repeticion" de fabrica no se baraja,
// que lo romperia. Para barajarla igual, un valor por debajo de 1.
bool groundKeepsPattern(const TerrainLayer& layer);

// Las capas de un juego. `texture_folder`: donde estan sus fotos, dentro de
// Assets (vacio = sin fotos, solo el color de cada una).
std::vector<TerrainLayer> groundLayers(const GroundSet& set, const std::string& texture_folder);
// Pone un material de la biblioteca en una capa (sin cambiar su nombre). `second`:
// en su segunda version.
void applyGroundMaterial(TerrainLayer& layer, const GroundMaterial& material, const std::string& texture_folder, bool second = false);

// Copia de `library` (disco) a `folder` (disco) las fotos del juego que falten o
// que sean otras. false si alguna no esta en la biblioteca o no se pudo copiar.
bool copyGroundTextures(const GroundSet& set, const std::string& library, const std::string& folder);
bool copyGroundMaterial(const GroundMaterial& material, const std::string& library, const std::string& folder);

}  // namespace cramion::terrain

#endif  // CRAMION_CORE_TERRAIN_GROUND_LIBRARY_H
