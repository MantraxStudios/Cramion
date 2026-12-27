#ifndef CRAMION_CORE_FOLIAGE_H
#define CRAMION_CORE_FOLIAGE_H

// Vegetacion (como el Foliage de Unreal o los arboles del Terrain de Unity):
// un componente que siembra MILLONES de arboles en un cuadrado alrededor de su
// entidad. No crea entidades: las posiciones se generan (en varios hilos) y el
// renderizador las dibuja instanciadas con recorte y niveles de detalle en la
// GPU (gfx::FoliagePass).
//
//   - Siembra en rejilla con desorden: un arbol por celda (el tamano de la
//     celda sale de la densidad), en un punto al azar de ella.
//   - Sobre el terreno que haya debajo (su altura), sin pasar de la pendiente
//     maxima ni bajar de la altura minima (el mar, la playa).
//   - Tres especies (de doce) mezcladas con los pesos dados, con giro, escala y
//     tono al azar. Misma semilla = mismo bosque. Cada bosque tiene las suyas, hasta
//     ocho distintas a la vez en toda la escena (TreeSlots).
//   - De cada especie hay hasta seis individuos distintos (variety): jovenes,
//     viejos, inclinados, uno medio seco... repartidos por la semilla.

#include "CramionCore/ecs/Reflection.h"
#include "CramionCore/terrain/Terrain.h"

#include <CramionFX/asset/PlantGenerator.h>
#include <CramionFX/vk/FoliagePass.h>
#include <CramionFX/vk/TerrainPass.h>

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

namespace cramion::foliage {

// Zona sin arboles (poblados, caminos, el punto de partida): un circulo en
// el suelo, en coordenadas del mundo.
struct FoliageClearing {
    core::Vec3 center{};
    float radius = 20.0f;
};

// Agua donde no crecen arboles (la pone RenderSync con los rios y lagos de la
// escena; no se guarda). Rio: tramo de `a` a `b` con su anchura. Lago:
// rectangulo (centro `a`, medio tamano `half`, giro `angle`) a su nivel: solo
// se quitan los que quedan por debajo del agua (en la orilla si crecen).
struct FoliageWater {
    bool river = false;
    core::Vec3 a{};
    core::Vec3 b{};
    float width = 0.0f;
    core::Vec2 half{};
    float angle = 0.0f;
    float level = 0.0f;
};

struct Foliage {
    float area = 2000.0f;     // lado del cuadrado sembrado (m), centrado en la entidad
    float density = 60.0f;    // arboles por hectarea (100 x 100 m)
    int seed = 1;
    float pine = 0.5f;        // mezcla de especies (pesos)
    float oak = 0.3f;
    float birch = 0.2f;
    float min_scale = 0.8f;
    float max_scale = 1.35f;
    bool on_terrain = true;   // apoyarlos en el terreno de debajo
    float min_height = 1.5f;  // altura del mundo minima (por encima del mar)
    float max_height = 100000.0f;
    float max_slope = 32.0f;  // grados
    int max_instances = 4000000;
    std::vector<FoliageClearing> clearings;
    // En marcha (no se guarda): la misma lista para todos los bosques.
    std::shared_ptr<const std::vector<FoliageWater>> water;
    // Dibujo (gfx::FoliageSettings).
    float lod1_distance = 120.0f;
    float lod2_distance = 450.0f;
    float max_distance = 3000.0f;
    float shadow_distance = 140.0f;
    bool cast_shadows = true;
    float wind = 1.0f;
    // Capas de render (RM2-capas): la vegetacion se dibuja (y hace sombra) por
    // ellas, como un MeshRenderer. Una para toda: la del bosque que manda (el que
    // tambien da las distancias, el viento y el aspecto). Por defecto la 0.
    std::uint32_t render_layers = 1u;

    // Especies (arboles procedurales): tipo de cada una de las 3 (pesos de
    // arriba: pine/oak/birch = especie 1/2/3) y como son.
    int species1 = 0;   // asset::TreeKind (0 pino, 1 abeto, 2 roble, 3 abedul, 4 palmera, 5 sauce, 6 encina...)
    int species2 = 2;
    int species3 = 3;
    // Apagada, sus arboles no salen (los de las otras no se mueven de sitio).
    bool species1_on = true;
    bool species2_on = true;
    bool species3_on = true;
    int look = 0;       // asset::TreeLook (0 realista: hojas y cortezas escaneadas; 1 clasico: los de antes de la 3.3)
    int variety = 6;    // individuos distintos de cada especie (1 = todos iguales); en el realista
    float dryness = 0.0f;  // cuanto amarillean las hojas de este bosque (0..1); en el realista
    int tree_seed = 1;
    float tree_height = 1.0f;     // multiplica la altura de fabrica
    float leaf_density = 1.0f;
    float branch_density = 1.0f;
    float gnarl = 1.0f;

    static constexpr std::size_t kSpecies = 3;  // las que trae un bosque

    void reflect(ecs::PropertyVisitor& v);
    gfx::FoliageSettings settings() const;
    asset::TreeLook treeLook() const { return look == 1 ? asset::TreeLook::Classic : asset::TreeLook::Realistic; }
    // Las suyas, con el aspecto de toda la vegetacion.
    std::array<asset::TreeSpecies, kSpecies> species(asset::TreeLook tree_look) const;
    std::array<asset::TreeSpecies, kSpecies> species() const { return species(treeLook()); }
    // Cuales salen: encendidas y con peso.
    std::array<bool, kSpecies> plantedSpecies() const;
};

// Las plantas que crecen entre la hierba: una mezcla hecha o la propia.
enum class GrassMix : int {
    Automatic = 0,  // segun los colores de la hierba: prado si es verde, paramo si es seca
    None,           // solo hierba
    Meadow,         // prado: hierba alta, trebol, margaritas, botones de oro
    DryScrub,       // monte seco: matas secas, espliego, brezo, cardos, arbustillos
    WetForest,      // bosque humedo: helechos, ortigas, trebol
    Riverside,      // ribera: juncos, totora, hierba alta
    Moor,           // paramo: matas, brezo, juncos en lo hondo, pocas flores
    Custom,         // la lista `plants`
    Species,        // especie a especie: las encendidas en `species`
};
// Las plantas de una mezcla (vacia con None, Custom y Species).
std::vector<gfx::GrassPlant> grassMixPlants(GrassMix mix);

// --- Especie a especie ---

// Una especie en un terreno: si crece, cuanta (1 = lo normal en ella) y de que tamano.
struct GrassSpecies {
    bool on = false;
    float amount = 1.0f;
    float size = 1.0f;
    bool operator==(const GrassSpecies&) const = default;
};
// Una por cada asset::PlantKind, en su orden.
using GrassSpeciesSet = std::array<GrassSpecies, asset::kPlantKindCount>;

// Como se llama y donde se ensena cada una. `key` es su nombre en la escena, en
// los guiones y en el MCP: "boj" son los campos species_boj, species_boj_amount
// y species_boj_size.
struct GrassSpeciesInfo {
    const char* key;
    const char* label;
    const char* group;
    const char* help;
};
const GrassSpeciesInfo& grassSpeciesInfo(asset::PlantKind kind);
// Todas, por grupos (Hierbas, Flores, Helechos y juncos, Arbustos...): el orden del Inspector.
const std::array<asset::PlantKind, asset::kPlantKindCount>& grassSpeciesOrder();
// Por su clave o su nombre, sin distinguir mayusculas ni acentos.
std::optional<asset::PlantKind> findGrassSpecies(std::string_view name);

// Mezclas hechas para empezar (los botones del Inspector y del generador de terreno).
enum class GrassPreset : int { All = 0, None, Meadow, Forest, Mediterranean, Riverside, Mountain, Dry };
inline constexpr std::array<const char*, 8> kGrassPresetNames = {
    "Todas", "Ninguna", "Pradera", "Bosque", "Matorral mediterr\u00e1neo", "Ribera", "Monta\u00f1a", "Seco"};
GrassSpeciesSet grassPreset(GrassPreset preset);
std::optional<GrassPreset> findGrassPreset(std::string_view name);  // sin distinguir mayusculas ni acentos
// La de un terreno nuevo: de todo un poco, cada cosa en su sitio y sin llenarlo.
GrassSpeciesSet newTerrainSpecies();

// Hierba (en la misma entidad que un Terreno): millones de briznas generadas
// en la GPU alrededor de la camara donde el terreno tiene su capa de hierba.
// Se mecen con el viento, brillan a contraluz y se apartan y aplastan con los
// objetos fisicos y los personajes. Sin coste en la CPU ni en memoria por brizna.
// Por defecto, muchas briznas muy finas: de cerca se lee como pelo, no como
// tiras de papel. Entre ella crecen plantas de verdad (asset::PlantGenerator):
// las elige `mix` y cada una busca su sitio (corros, humedad, pendiente).
struct Grass {
    int layer = 0;               // capa del terreno donde crece
    float threshold = 0.25f;     // peso minimo de esa capa (0..1)
    int dry_layer = 1;           // capa que la seca (-1 = ninguna)
    float density = 500.0f;      // briznas por m2
    float max_distance = 80.0f;  // m
    float far_distance = 150.0f;    // y en matas anchas hasta aqui (0 = solo max_distance)
    float detail_distance = 12.0f;  // briznas con detalle hasta aqui (m)
    float height = 0.35f;        // m
    float height_variation = 0.4f;
    float width = 0.007f;        // m
    float bend = 0.35f;
    core::Vec3 base_color{0.13f, 0.20f, 0.06f};
    core::Vec3 tip_color{0.27f, 0.38f, 0.11f};
    core::Vec3 dry_color{0.5f, 0.45f, 0.25f};
    float color_variation = 0.25f;
    float wind = 1.0f;
    float wind_direction = 30.0f;  // grados
    float interaction = 1.0f;      // cuanto la apartan los objetos
    int max_blades = 3000000;
    // --- Plantas ---
    GrassMix mix = GrassMix::Automatic;
    float plant_density = 3.0f;   // por m2
    float plant_size = 1.0f;
    float plant_distance = 1.0f;  // escala de hasta donde se ven
    float moisture = 0.45f;       // humedad general (0 seco, 1 encharcado)
    std::vector<gfx::GrassPlant> plants;  // solo con GrassMix::Custom
    GrassSpeciesSet species{};            // solo con GrassMix::Species
    float species_amount = 1.0f;          // cantidad de todas a la vez
    float species_groves = 0.9f;          // los arbustos: 1 = en manchas con claros limpios, 0 = repartidos
    // Las piedras y los guijarros sueltos, en su propia capa del terreno: los
    // cantos de una playa de rio (-1 = donde la hierba). Y su color, que
    // multiplica el gris de fabrica: el de la foto del suelo donde estan.
    int stone_layer = -1;
    core::Vec3 stone_tint{1.0f, 1.0f, 1.0f};

    // Encender, apagar o cambiar una especie, y saber como esta. Con otra mezcla
    // puesta, el terreno pasa a "Por especies" con las que ya tenia.
    void setSpecies(asset::PlantKind kind, bool on);
    void setSpecies(asset::PlantKind kind, const GrassSpecies& state);
    GrassSpecies speciesState(asset::PlantKind kind) const { return speciesInUse()[static_cast<std::size_t>(kind)]; }
    GrassSpeciesSet speciesInUse() const;
    void prepare(GrassPreset preset);  // y pasa a "Por especies"

    void reflect(ecs::PropertyVisitor& v);
    // Solo sus plantas: los botones de mezclas y las casillas (tambien las del
    // generador de terreno). true si se cambio o se leyo alguna.
    bool reflectSpecies(ecs::PropertyVisitor& v);
    gfx::GrassDesc desc() const;
    // La mezcla que toca (Automatic, ya decidida) y sus plantas. Con Species, su
    // peso son las plantas por m2 de cada una.
    GrassMix resolvedMix() const;
    std::vector<gfx::GrassPlant> plantsInUse() const;
};

// Un terreno donde apoyar la vegetacion (sus datos se leen, no se copian).
struct FoliageGround {
    std::shared_ptr<const terrain::TerrainData> data;
    terrain::Terrain terrain;
    core::Vec3 origin{};  // esquina (x, z minimas) y altura 0
    // Si esta, se lee esto (inmutable) en vez de `data`: lo que se siembra en
    // otro hilo mientras el editor esculpe o el streamer cose bordes.
    std::shared_ptr<const terrain::TerrainSnapshot> snapshot;
};

struct FoliageResult {
    std::vector<gfx::FoliageInstance> instances;
    std::uint64_t candidates = 0;  // celdas probadas
    std::uint64_t rejected = 0;    // por pendiente, altura o fuera del terreno
    float cell = 0.0f;             // lado de la celda usada (m)
};

// Siembra (en paralelo). `center` = posicion de la entidad.
FoliageResult generateFoliage(const Foliage& foliage, const core::Vec3& center, const std::vector<FoliageGround>& ground);

void registerFoliageComponents();

}  // namespace cramion::foliage

#endif  // CRAMION_CORE_FOLIAGE_H
