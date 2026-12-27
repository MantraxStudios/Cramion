#ifndef CRAMION_VK_TERRAIN_PASS_H
#define CRAMION_VK_TERRAIN_PASS_H

// Terrenos de mapa de alturas (como el Landscape de Unreal), dibujados en el
// G-buffer y en las cascadas de sombra.
//
//   - Alturas en una textura R32F (0..1, por la altura maxima) que lee el
//     vertex shader: esculpir solo sube el trozo cambiado.
//   - Geometria: una malla de trozo (32 x 32 celdas con faldon) repetida con
//     LOD por distancia (quadtree): cerca, una celda por texel; lejos, menos.
//     Los faldones tapan las grietas entre trozos de distinto LOD.
//   - Hasta 8 capas de textura (color + normal map, tamano de repeticion,
//     rugosidad, metal) mezcladas con dos mapas de pesos RGBA8 (splat). Sin
//     textura, la capa es su color con una variacion procedural.
//   - La superficie pasa por gbuffer_surface.glsl: lluvia, charcos, humedad y
//     decals como cualquier suelo.
//   - Agujeros (cuevas, tuneles): una mascara R8 por vertice que descartan
//     terrain.frag y terrain_shadow.frag con la regla de la colision. Solo la
//     tienen los terrenos con agujeros (los demas, sin imagen ni coste).
//   - Capas triplanares y mezcla por altura: otra variante de la pipeline
//     (constante de especializacion), solo para los terrenos que las usan.
//   - Sin repeticion (terrain_layers.glsl): otra variante, la de fabrica. Las
//     fotos de las capas no se pegan en baldosas, ni de cerca ni a lo lejos.
//
// Las subidas (alturas, pesos) se graban en el command buffer del frame, con
// un staging fijo por frame en vuelo y un tope de bytes por frame (las
// grandes se parten en bandas de filas): esculpir no para la GPU.
//
// Streaming de teselas sin tirones: prepareTerrainAsync (en un hilo de
// trabajo) crea las imagenes y envia su copia con submitAsync; el hilo
// principal solo las adopta (adoptTerrain: sets de descriptores y alta en el
// mapa) cuando la GPU termino. Nunca se espera a la GPU en el frame.

#include "CramionFX/vk/GBuffer.h"
#include "CramionFX/core/Math.h"
#include "CramionFX/scene/ShadowCascades.h"
#include "CramionFX/vk/FrameBudget.h"
#include "CramionFX/vk/TextureFiltering.h"
#include "CramionFX/vk/VulkanBuffer.h"
#include "CramionFX/vk/VulkanCommon.h"
#include "CramionFX/vk/VulkanImage.h"

#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace cramion::asset {
struct TreeSpecies;
}

namespace cramion::gfx {

class VulkanDevice;
class GpuTicket;
struct FoliageInstance;

// Alturas y pesos de un terreno, inmutables y compartidos (sin copiar) con
// quien los genero (el snapshot de CramionCore: CramionFX no depende de el).
struct TerrainPixels {
    std::uint32_t resolution = 0;
    std::uint32_t splat_resolution = 0;
    std::shared_ptr<const std::vector<float>> heights;         // resolution^2 (0..1)
    std::shared_ptr<const std::vector<std::uint8_t>> splat0;   // splat_resolution^2 x 4
    std::shared_ptr<const std::vector<std::uint8_t>> splat1;
    std::uint64_t version = 0;
    std::shared_ptr<const std::vector<std::uint8_t>> holes;  // resolution^2 (255 = agujero); nullptr = sin agujeros
};
// Un terreno preparado en otro hilo (imagenes subiendose). Opaco.
struct PreparedTerrain;

inline constexpr std::uint32_t kMaxTerrainLayers = 8;

struct TerrainLayerDesc {
    std::filesystem::path albedo;  // vacia = sin textura (el color `tint`)
    std::filesystem::path normal;  // vacia = plano
    float tiling = 8.0f;           // metros que ocupa una repeticion de la textura
    float roughness = 0.85f;
    float metallic = 0.0f;
    float normal_strength = 1.0f;
    core::Vec3 tint{1.0f, 1.0f, 1.0f};  // multiplica el color (sRGB)
    // Triplanar: las paredes sin estirar (biplanar en el modo compatible).
    // `triplanar_sharpness`: lo rapido que se pasa de una proyeccion a otra.
    bool triplanar = false;
    float triplanar_sharpness = 4.0f;
    // Altura para la mezcla por altura (TerrainDesc::height_blend): una
    // textura en gris (su canal R) o el alfa del color (`height_from_alpha`).
    std::filesystem::path height;
    bool height_from_alpha = false;
    float height_scale = 1.0f;   // contraste de la altura (alrededor de 0.5)
    float height_offset = 0.0f;  // sube o baja la capa entera
    // Con TerrainDesc::no_repeat: 0 = en baldosas, 1 = trozos al azar del todo.
    float no_repeat = 1.0f;
    float strata = 0.35f;  // bancos horizontales en las paredes (capas triplanares)
    // R = oclusion, G = rugosidad (por `roughness`), B = altura.
    std::filesystem::path surface;
    // Segunda version (otra foto del mismo suelo), alternada por zonas.
    std::filesystem::path second_albedo;
    std::filesystem::path second_normal;
    std::filesystem::path second_surface;
    float second_tiling = 0.0f;  // metros (0 = `tiling`)
    float second_amount = 0.5f;  // parte del suelo que la lleva
    float relief = 0.0f;         // metros de relieve de cerca (0 = plana)
};

// Una planta de la mezcla que crece entre la hierba (GrassDesc::plants).
inline constexpr std::uint32_t kMaxGrassPlants = 40;
struct GrassPlant {
    int kind = 0;             // asset::PlantKind
    float weight = 1.0f;      // parte de la mezcla
    float size = 1.0f;        // 1 = su tamano natural
    core::Vec3 tint{1.0f, 1.0f, 1.0f};  // multiplica su color
    float patches = 0.5f;     // 0 = repartida, 1 = solo en corros
    float patch_size = 6.0f;  // lado de los corros (m)
    int layer = -1;           // capa del terreno donde crece (-1 = donde la hierba)
    float moisture = 0.45f;   // humedad que le gusta (0 seco, 1 orilla; < 0 = cualquiera)
    float max_slope = 45.0f;  // grados
    float min_height = -1.0e6f;  // altura del mundo donde crece (m)
    float max_height = 1.0e6f;
};

// Hierba de un terreno: millones de briznas generadas cada frame en la GPU
// alrededor de la camara (grass_cull.comp), sin mallas ni instancias en la
// CPU. Crece donde el terreno tiene su capa; mas lejos, menos y mas anchas.
// Cerca, muchas briznas muy finas (como pelo): las distancias y la densidad
// son las del nivel Alto; los otros niveles del hardware las escalan
// (TerrainPass::setQualityTier). Entre ella crecen las plantas de `plants`
// (plant_cull.comp, mallas de asset::PlantGenerator).
struct GrassDesc {
    bool enabled = false;
    int layer = 0;               // capa del terreno donde crece
    float threshold = 0.25f;     // peso minimo de esa capa
    int dry_layer = 1;           // capa que la vuelve seca (-1 = ninguna)
    float density = 500.0f;      // briznas por m2 a `near_distance` (como mucho 10 m)
    float max_distance = 80.0f;  // hasta donde llega (m)
    float far_distance = 150.0f; // y hasta aqui en matas anchas (0 = solo `max_distance`)
    float near_distance = 12.0f; // con todo el detalle hasta aqui
    float height = 0.35f;        // m
    float height_variation = 0.4f;
    float width = 0.007f;        // m (en la base)
    float bend = 0.35f;          // curvatura propia
    core::Vec3 base_color{0.13f, 0.20f, 0.06f};  // sRGB
    core::Vec3 tip_color{0.27f, 0.38f, 0.11f};
    core::Vec3 dry_color{0.5f, 0.45f, 0.25f};
    float color_variation = 0.25f;
    float wind = 1.0f;
    float wind_direction = 30.0f;  // grados (0 = +X)
    float interaction = 1.0f;      // cuanto la apartan los objetos
    std::uint32_t max_blades = 3000000;
    // Plantas entre la hierba (vacia = solo hierba).
    std::vector<GrassPlant> plants;  // como mucho kMaxGrassPlants
    float plant_density = 3.0f;   // por m2, donde todas crecen a gusto
    float plant_size = 1.0f;      // de todas
    float plant_distance = 1.0f;  // escala de hasta donde se ven (0 = sin plantas)
    float moisture = 0.45f;       // humedad general del terreno (0 seco, 1 encharcado)
};

// Agua cerca de la hierba (las plantas de ribera, la hierba mas alta y verde
// en la orilla, nada bajo el agua): un tramo de rio de `a` a `b`, un lago
// (centro `a`, medias medidas y giro en radianes) o el mar (la Y de `a`). La
// Y, el nivel del agua.
struct GrassWater {
    enum class Kind { River, Lake, Ocean };
    Kind kind = Kind::Lake;
    core::Vec3 a{};
    core::Vec3 b{};
    float width = 0.0f;
    float half_x = 0.0f;
    float half_z = 0.0f;
    float angle = 0.0f;
};

struct TerrainDesc {
    core::Vec3 origin{};   // esquina (x minima, z minima) y altura 0
    float size = 256.0f;   // metros en X y en Z
    float max_height = 60.0f;
    bool visible = true;
    bool cast_shadows = true;
    float lod_distance = 2.0f;  // mas = mas detalle lejos
    std::vector<TerrainLayerDesc> layers;
    GrassDesc grass;
    // Mezcla por altura entre capas: la mas alta asoma sobre las demas.
    // `blend_contrast` 0..1: 0 = mezcla suave, 1 = borde duro.
    bool height_blend = false;
    float blend_contrast = 0.6f;
    // Capas de render (RM2-capas; bit i = capa i, como MeshRenderer): las
    // vistas con esas capas en su culling mask lo dibujan (con su hierba) y
    // las luces con alguna en sus shadow_layers, su sombra. Por defecto la 0.
    std::uint32_t render_layers = 1u;
    // Sin repeticion (terrain_layers.glsl) y sus manchas grandes (0 = ninguna).
    bool no_repeat = true;
    float variation = 1.0f;
    bool close_relief = true;  // el relieve de cerca (TerrainLayerDesc::relief)
    // Donde empieza este terreno en el dibujo del suelo (m): las teselas de uno
    // grande siguen el mismo y no se nota donde acaba cada una.
    core::Vec2 pattern_offset{0.0f, 0.0f};
};

// Las manchas grandes de tono y claridad del suelo sin repeticion, como las
// pinta terrain_layers.glsl (x = claridad, y = calido, z = seco) en un punto
// del dibujo (m), y un color (sRGB) con ellas. Para el color del terreno que
// ven los rayos.
core::Vec3 terrainMacro(float x, float z);
core::Vec3 terrainMacroColor(const core::Vec3& color, const core::Vec3& macro, float strength);

// Altura minima y maxima de cada trozo del arbol de LOD de un terreno: con ellas
// un trozo se recorta por lo que ocupa de verdad y no por la altura maxima de
// todo el terreno (con 1500 m, casi nada quedaba fuera).
class TerrainRelief {
public:
    bool valid() const { return leaves_ > 0; }
    void clear() { leaves_ = 0; }
    // `heights`: las alturas completas (resolution^2, 0..1).
    void build(const float* heights, std::uint32_t resolution);
    // Una region cambio (x, y, ancho, alto en texeles).
    void update(const float* heights, std::uint32_t resolution, std::uint32_t x, std::uint32_t y, std::uint32_t w,
                std::uint32_t h);
    // Las del trozo (u, v, tamano; 0..1).
    std::array<float, 2> range(float u, float v, float size) const;
    // Las del trozo mas pequeno que contiene ese punto (u, v; 0..1).
    std::array<float, 2> rangeAt(float u, float v) const {
        const float size = 1.0f / static_cast<float>(leaves_);
        return range(std::floor(u / size) * size, std::floor(v / size) * size, size);
    }

private:
    void leaf(const float* heights, std::uint32_t resolution, std::uint32_t x, std::uint32_t y);
    void parents(std::uint32_t x0, std::uint32_t y0, std::uint32_t x1, std::uint32_t y1);
    std::uint32_t leaves_ = 0;  // trozos mas pequenos por lado (potencia de 2)
    std::uint32_t levels_ = 0;  // de 0 (el terreno entero) a este, incluido
    std::vector<std::array<float, 2>> nodes_;
};

// Donde hay agujeros en un terreno, a cuadros. Solo los trozos que los tocan se
// dibujan descartando pixeles (sin eso la GPU descarta antes lo tapado).
class TerrainHoleMap {
public:
    // `holes`: la mascara completa (resolution^2, 0 = suelo); cambio la region
    // (x, y, ancho, alto).
    void update(const std::uint8_t* holes, std::uint32_t resolution, std::uint32_t x, std::uint32_t y, std::uint32_t w,
                std::uint32_t h);
    // ¿Toca alguno el trozo (u, v, tamano; 0..1)?
    bool any(float u, float v, float size) const;

private:
    static constexpr std::uint32_t kSide = 64;
    std::array<std::uint8_t, kSide * kSide> cells_{};
};

class TerrainPass {
public:
    // Dibujar el G-buffer en lineas (vista Wireframe del editor).
    void setWireframe(bool wireframe) { wireframe_ = wireframe; }
    // Pipeline PSX (RenderPipeline.h): el suelo, la hierba y las plantas con su
    // version, que se crea la primera vez. Antes de prepare().
    void setPsx(bool psx);
    // Crea las de una parte (0 = el suelo, 1 = el suelo con huecos, 2 = la hierba y
    // las plantas), si no estaban; en otro hilo si aqui no se dibuja con el PSX.
    static constexpr int kPsxParts = 3;
    void preparePsx(int part);
    // `frame_layout`: el set 0 de la geometria (camara, lluvia, clima,
    // decals), que el terreno comparte con los modelos.
    void create(const VulkanDevice& device, const vk::raii::DescriptorSetLayout& frame_layout,
                std::array<vk::Format, GBuffer::kColorAttachmentCount> gbuffer_formats, vk::Format depth_format, vk::Format shadow_format,
                std::uint32_t frames_in_flight);
    void destroy();
    // Filtrado de las texturas de las capas (anisotropico y sesgo de los mips):
    // rehace su sampler y los sets de los terrenos. Con la GPU parada; antes
    // de create solo lo guarda.
    void setTextureFiltering(const TextureFiltering& filtering);

    // --- Terrenos ---
    // Sincrono (terrenos que no van en streaming): las imagenes se limpian
    // (plano, capa 0) en el command buffer del siguiente frame y no se dibuja
    // hasta entonces. Sin esperar a la GPU.
    std::uint32_t createTerrain(std::uint32_t resolution, std::uint32_t splat_resolution);
    // Desde CUALQUIER hilo (con la pasada creada): imagenes, parametros y la
    // copia de `pixels` enviada con submitAsync. nullptr si los datos no
    // valen o no hay memoria. No toca nada del frame.
    std::shared_ptr<PreparedTerrain> prepareTerrainAsync(const TerrainPixels& pixels) const;
    // ¿Termino ya su copia en la GPU? (no bloquea; cualquier hilo)
    static bool preparedTerrainReady(const std::shared_ptr<PreparedTerrain>& prepared);
    // Hilo principal, O(1): sets de descriptores y alta. Devuelve el id, o 0
    // si aun no esta listo o no hay descriptores ahora (se reintenta despues).
    std::uint32_t adoptTerrain(const std::shared_ptr<PreparedTerrain>& prepared);
    // Bytes como mucho por frame de las subidas de esculpir/pintar (0 = sin
    // tope, como antes). CVar stream.UploadMBPerFrame.
    void setUploadBudget(std::size_t bytes_per_frame);
    std::size_t uploadBudget() const { return upload_budget_; }
    // Bytes subidos en el ultimo recordUploads y los que quedan en cola.
    std::size_t lastUploadBytes() const { return last_upload_bytes_; }
    std::size_t pendingUploadBytes() const;
    // Calidad del suelo sin repeticion: -1 = la del nivel del hardware, 0 = una
    // muestra por capa, 1 = completa, 2 = completa con el relieve de cerca. CVar
    // render.terrain.GroundQuality.
    void setGroundQuality(int quality) { ground_quality_ = quality; }
    // Texturas de las capas leidas en segundo plano (true, por defecto) o en
    // el momento (false, como antes). CVar render.terrain.AsyncLayers.
    void setAsyncLayers(bool async) { async_layers_ = async; }
    void destroyTerrain(std::uint32_t id);
    void setDesc(std::uint32_t id, const TerrainDesc& desc);
    // Recarga en caliente: una imagen de capa (albedo, normal o alturas; ruta absoluta)
    // cambio en disco. Los terrenos que la usan vuelven a leer sus capas (el
    // set de antes se retira como al cambiar las rutas). Devuelve cuantos.
    int reloadLayerFile(const std::filesystem::path& file);
    // Sube una region (x, y, ancho, alto en texeles) de las alturas completas
    // (resolution^2 valores 0..1) / de los pesos (splat_resolution^2 * 4 bytes
    // por mapa). Se graba en el siguiente frame.
    void updateHeights(std::uint32_t id, const float* heights, std::uint32_t x, std::uint32_t y, std::uint32_t w,
                       std::uint32_t h);
    void updateSplat(std::uint32_t id, const std::uint8_t* splat0, const std::uint8_t* splat1, std::uint32_t x,
                     std::uint32_t y, std::uint32_t w, std::uint32_t h);
    // Agujeros: una region de la mascara completa (resolution^2 bytes, 255 =
    // agujero). `holes` = nullptr: el terreno ya no tiene ninguno (vuelve a la
    // pipeline de siempre). La imagen de la mascara se crea con el primero.
    void updateHoles(std::uint32_t id, const std::uint8_t* holes, std::uint32_t x, std::uint32_t y, std::uint32_t w,
                     std::uint32_t h);
    bool empty() const { return terrains_.empty(); }

    // Subidas pendientes al command buffer del frame. true si cambiaron
    // alturas (las sombras cacheadas hay que rehacerlas).
    bool recordUploads(const vk::raii::CommandBuffer& cmd, std::uint32_t frame);

    // Elige los trozos de cada terreno (LOD por distancia a la camara y
    // recorte por el frustum). Una vez por frame antes de dibujar.
    void prepare(std::uint32_t frame, const core::Vec3& camera_position, const core::Mat4& view_projection);
    // Lo mismo para una vista aislada (las caras de la sonda de reflexion):
    // solo cambia los trozos que se dibujan y los parametros de su hueco, sin
    // lo retirado ni la camara del LOD de las luces locales (prepare() va una
    // vez por frame). `include` = false: el terreno no se dibuja en esa vista.
    // El siguiente prepare() vuelve a elegir los de la camara de pantalla.
    // `frame`: el hueco en que se dibuja la vista (sus parametros se escriben).
    void prepareView(std::uint32_t frame, const core::Vec3& camera_position, const core::Mat4& view_projection,
                     bool include);
    // Firma de lo que el terreno pinta en UN mapa del sol (una cascada o un
    // nivel lejano): un hash de los terrenos que caen en el, su sitio, sus
    // alturas y sus trozos con el LOD de ahora. Si no es la de cuando se
    // dibujo, ese mapa ya no coincide con el terreno (una tesela entra o sale,
    // se esculpe, cambia de LOD...) y hay que redibujarlo. No depende de lo que
    // ve la camara: girarla no obliga a redibujar nada. Los trozos con celdas
    // mas pequenas que `texel` no cuentan (su LOD no se nota en ese mapa).
    std::uint64_t sunShadowSignature(const core::Mat4& light_view_projection, const scene::SunShadowVolume& sun,
                                     float texel, std::uint32_t layer_mask = 0xFFFFFFFFu) const;
    // Metros de tierra que hay por encima de un punto (0 = a cielo abierto): una
    // mina o una cueva bajo el terreno. Lo mas bajo de la zona, para no pasarse.
    float earthAbove(const core::Vec3& position) const;
    // Hasta donde llega lo cargado desde un punto (la esquina mas lejana), en
    // metros; 0 sin terrenos que hagan sombra.
    float farthestShadowDistance(const core::Vec3& from) const;

    // Culling mask de la vista que se dibuja (RM2-capas): recordGBuffer y
    // recordGrassGBuffer saltan los terrenos sin ninguna de sus capas.
    void setViewLayers(std::uint32_t mask) { view_layers_ = mask; }
    // Sube cada vez que un terreno cambia de capas de render (setDesc): los
    // mapas de sombra en cache de las luces locales se rehacen (RM2-capas).
    std::uint32_t layersRevision() const { return layers_revision_; }
    // Dentro del pase de geometria (G-buffer abierto, set 0 del frame).
    void recordGBuffer(const vk::raii::CommandBuffer& cmd, std::uint32_t frame,
                       const vk::raii::DescriptorSet& frame_set) const;
    // Dentro de una cascada de sombra, o del mapa de una luz puntual/foco
    // (`local`). Los trozos se eligen por el volumen de la LUZ, no por lo que ve
    // la camara: un monte a la espalda tambien hace sombra. `sun` (mapas del
    // sol): deja fuera lo que no sube bastante para tapar algo de ese mapa.
    // `keep`: los trozos que dejan sombra en lo que se ve (una cascada).
    // `layer_mask`: las shadow_layers de la luz (RM2-capas).
    void recordShadow(const vk::raii::CommandBuffer& cmd, std::uint32_t frame, const vk::raii::DescriptorSet& frame_set,
                      const core::Mat4& light_view_projection, bool local = false,
                      std::uint32_t layer_mask = 0xFFFFFFFFu, const scene::SunShadowVolume* sun = nullptr,
                      const std::function<bool(const core::Aabb&)>& keep = {}) const;

    std::uint32_t chunkCount() const;

    // --- Hierba (TerrainGrass.cpp) ---
    // Hierbas distintas que se dibujan a la vez (cada una con sus buffers, unos
    // 25 MB): las teselas con la misma comparten una; las que no caben en el
    // tope (las mas lejanas) se quedan sin briznas. 0 = sin tope. CVar
    // render.terrain.GrassPool.
    void setGrassPoolSize(std::uint32_t blocks) { grass_pool_size_ = blocks; }
    std::uint32_t grassBlocks() const;
    // Nivel del hardware: cuantas briznas, hasta donde cada lista y cuantos
    // tramos tiene cada brizna. Por defecto, Alto.
    void setQualityTier(HardwareTier tier) { grass_tier_ = tier; }
    // Hacia el sol (normalizado; se normaliza aqui por si acaso): la
    // auto-sombra analitica dentro del cesped (grass.frag). Cada frame, antes
    // de recordGrassCull. Por defecto, el sol en lo alto (0, 1, 0).
    void setGrassLighting(const core::Vec3& to_sun);
    // La sombra de la hierba (Graphics.set("grass_shadows")): su auto-sombra
    // del sol y la oclusion dentro del cesped (grass.frag), y la sombra que las
    // plantas y la hierba alta dan en todo lo demas (planPlantShadow). false =
    // sin ellas.
    void setGrassShadows(bool enabled) { grass_shadows_ = enabled; }
    bool grassShadows() const { return grass_shadows_; }
    // Lo que aparta la hierba (objetos fisicos, personajes): xyz = centro, w = radio.
    void setGrassInteractors(const std::vector<core::Vec4>& spheres);
    // El agua de la escena (las mas cercanas de las que se ven, 24).
    void setGrassWater(std::vector<GrassWater> water);
    // Los arboles de la escena (coordenadas absolutas) y sus especies: bajo sus
    // copas la hierba es mas rala y mas verde y crecen los helechos.
    void setGrassTrees(std::shared_ptr<const std::vector<FoliageInstance>> trees);
    void setGrassCrowns(const core::Vec3& origin, std::span<const asset::TreeSpecies> species);
    // Fuera de cualquier pase de dibujo, antes del G-buffer: genera las
    // briznas y las plantas visibles de este frame (compute).
    void recordGrassCull(const vk::raii::CommandBuffer& cmd, std::uint32_t frame, const core::Vec3& camera_position,
                         const core::Mat4& view_projection, float delta_seconds);
    // Dentro del pase de geometria (G-buffer abierto, set 0 del frame). Antes
    // que recordGBuffer: lo que tapan las briznas ya no pasa por el shader del
    // terreno, que es mas caro.
    void recordGrassGBuffer(const vk::raii::CommandBuffer& cmd, std::uint32_t frame,
                            const vk::raii::DescriptorSet& frame_set) const;

    // --- La sombra del sol de las plantas y la hierba alta (plant_shadow.glsl) ---
    // Se reparten en la GPU cada frame: no estan en las cascadas ni en la escena
    // de rayos. Tienen tres mapas de profundidad propios, uno dentro de otro
    // alrededor de la camara. No los hay en el modo compatible.
    //
    // Con la vista principal, tras setGrassLighting, con la fence de este frame
    // ya esperada y antes de escribir las luces y de recordGrassCull: decide el
    // encuadre y que mapas se rehacen. `forward`: hacia donde mira la camara;
    // `world_origin`: el origen flotante (si cambia, se rehacen todos);
    // `strength`: cuanto oscurece la sombra del sol (0 = sin sombras).
    void planPlantShadow(const core::Vec3& camera, const core::Vec3& forward, const std::array<double, 3>& world_origin,
                         float strength);
    // GpuLights::plant_shadow de la vista principal.
    const std::array<core::Vec4, 6>& plantShadow() const { return plant_shadow_params_; }
    // El array de tres mapas y su muestreador (compara). Al cambiar la revision
    // hay que volver a escribir los descriptores; la imagen de antes vive hasta
    // que ningun frame en vuelo la usa.
    std::uint32_t plantShadowRevision() const { return plant_shadow_revision_; }
    vk::ImageView plantShadowView() const;
    vk::Sampler plantShadowSampler() const;
    // Fuera de cualquier pase, tras recordGrassCull y antes de la iluminacion,
    // siempre que se grabe la vista principal: rehace los que tocan.
    void recordPlantShadow(const vk::raii::CommandBuffer& cmd, std::uint32_t frame, const vk::raii::DescriptorSet& frame_set);

    // Firma de los trozos (y su LOD) que tocan el volumen de una luz local. Si
    // cambia, el mapa cacheado de esa luz ya no coincide con el terreno que ve
    // la camara y hay que redibujarlo.
    std::uint64_t localSignature(const core::Vec3& position, float range) const;

    // --- Para el trazado de rayos: el terreno tambien en la escena de rayos ---
    // Solo con rayos por hardware: se guarda una copia de las alturas y los
    // pesos en la CPU (si no, sobra).
    void setKeepCpuCopy(bool keep) { keep_cpu_copy_ = keep; }
    struct RayTracingSource {
        std::uint32_t id = 0;
        std::uint32_t resolution = 0;
        std::uint32_t splat_resolution = 0;
        core::Vec3 origin{};       // esquina (x, z minimas) y altura 0
        float size = 0.0f;
        float max_height = 0.0f;
        bool visible = true;
        std::uint32_t render_layers = 1u;  // TerrainDesc::render_layers (sombras por rayos con capas, RM2-capas)
        const float* heights = nullptr;        // resolution^2 (0..1)
        const std::uint8_t* splat0 = nullptr;  // splat_resolution^2 x 4
        const std::uint8_t* splat1 = nullptr;
        // Los mismos datos, compartidos: un hilo de trabajo puede leerlos
        // aunque despues se esculpa (se copian al escribir si alguien los tiene).
        std::shared_ptr<const std::vector<float>> heights_data;
        std::shared_ptr<const std::vector<std::uint8_t>> splat0_data;
        std::shared_ptr<const std::vector<std::uint8_t>> splat1_data;
        std::uint32_t layer_count = 0;
        // Color de cada capa como lo pinta terrain.frag (sRGB): la media de su
        // textura por el tinte.
        std::array<core::Vec3, kMaxTerrainLayers> layer_color{};
        std::uint64_t height_revision = 0;  // cambia al esculpir
        std::uint64_t look_revision = 0;    // pesos, texturas, tintes o hierba
        // Hierba de la GPU: donde crece, lo que se ve (y lo que rebota la
        // luz) es el color de las briznas, no la textura del suelo de debajo.
        bool grass = false;
        std::uint32_t grass_layer = 0;
        std::int32_t grass_dry_layer = -1;
        float grass_threshold = 0.25f;
        core::Vec3 grass_color{};      // sRGB: briznas vistas de arriba (base y punta)
        core::Vec3 grass_dry_color{};  // sRGB
        // Manchas del suelo sin repeticion (terrainMacro): fuerza de cada capa.
        bool no_repeat = false;
        core::Vec2 pattern_offset{};
        std::array<float, kMaxTerrainLayers> layer_variation{};
        // Las fotos de las capas (dos arrays, una lamina por capa) para los
        // reflejos nitidos (RayTracing::setGround), y quien las tiene vivas.
        std::shared_ptr<const void> photos;
        vk::Image photo_color{};
        vk::Image photo_normal{};
        vk::Format photo_color_format = vk::Format::eUndefined;
        vk::Format photo_normal_format = vk::Format::eUndefined;
        std::uint32_t photo_color_mips = 1;
        std::uint32_t photo_normal_mips = 1;
        struct Photo {
            float metres = 0.0f;  // lo que mide en el suelo (0 = capa sin foto)
            core::Vec3 mean{};    // su media (sRGB)
            core::Vec3 tint{1.0f, 1.0f, 1.0f};
            float relief = 0.0f;  // fuerza de su normal map (0 = no trae)
        };
        std::array<Photo, kMaxTerrainLayers> layer_photos{};
    };
    std::vector<RayTracingSource> rayTracingSources() const;

private:
    struct Upload {
        std::uint32_t id = 0;
        int kind = 0;  // 0 alturas, 1 pesos, 2 agujeros
        std::uint32_t x = 0, y = 0, w = 0, h = 0;
        std::vector<std::uint8_t> bytes;   // alturas: floats; pesos: splat0 y luego splat1
        std::uint32_t done_rows = 0;       // filas ya subidas (bandas, por el tope por frame)
    };
    struct Chunk {
        float u = 0.0f, v = 0.0f, size = 1.0f, skirt = 1.0f;
    };
    // Array 2D de texturas con mipmaps (las capas).
    struct ArrayTexture {
        vk::raii::DeviceMemory memory{nullptr};
        vk::raii::Image image{nullptr};
        vk::raii::ImageView view{nullptr};
        vk::Format format = vk::Format::eUndefined;
        std::uint32_t mips = 1;
    };
    // Las texturas de las capas: compartidas por los terrenos con las mismas
    // (las teselas de un TerrainGrid usan todas el mismo juego). En el .cpp.
    struct LayerSet;
    // Las del suelo sin repeticion: sus fotos a tamano grande, comprimidas y en
    // la cache del usuario (TerrainPass.cpp).
    struct GroundBuild;
    // Los buffers y las pipelines de la hierba (TerrainGrass.cpp).
    struct GrassSystem;
    // Lo que terrain.frag sabe de ella: grass_floor, grass_floor_color y meadow.
    struct GrassFloor {
        core::Vec4 floor{-1.0f, 0.0f, 0.0f, 0.0f};
        core::Vec4 color{};
        std::array<core::Vec4, 4> meadow{};
    };
    struct Terrain {
        std::uint32_t resolution = 0;
        std::uint32_t splat_resolution = 0;
        TerrainDesc desc;
        VulkanImage heights;
        VulkanImage splat0;
        VulkanImage splat1;
        std::shared_ptr<LayerSet> layer_set;  // nullptr hasta el primer setDesc (no se dibuja)
        std::array<std::filesystem::path, kMaxTerrainLayers> albedo_paths{};  // las pedidas
        std::array<std::filesystem::path, kMaxTerrainLayers> normal_paths{};
        std::vector<VulkanBuffer> params;  // uno por frame en vuelo
        std::vector<vk::raii::DescriptorSet> sets;
        std::vector<Chunk> chunks;
        TerrainRelief relief;  // para recortar los trozos
        // Entra en la vista que se dibuja (tiene capas y contenido, y sus
        // parametros estan escritos): la camara puede no ver ningun trozo suyo
        // y aun asi hace sombra.
        bool in_view = false;
        // La camara de los trozos elegidos esta por debajo del terreno: los
        // faldones no se dibujan en el G-buffer (desde abajo eran una rejilla
        // de paredes; solo se ve la superficie, como en Unity o Unreal).
        bool camera_below = false;
        // Limpiar las imagenes en el siguiente recordUploads (createTerrain):
        // hasta entonces no se dibuja.
        bool needs_clear = false;
        // Capas pedidas que aun se estan leyendo (clave de layer_sets_).
        std::string pending_layers;
        // Copia en la CPU para la escena de rayos (setKeepCpuCopy). Compartida
        // con el snapshot del que salio (sin copiar) y con los hilos que hacen
        // la malla de los rayos: se copia al escribir si no es solo nuestra.
        std::shared_ptr<const std::vector<float>> cpu_heights;
        std::shared_ptr<const std::vector<std::uint8_t>> cpu_splat0;
        std::shared_ptr<const std::vector<std::uint8_t>> cpu_splat1;
        bool cpu_heights_owned = false;  // creada aqui: se puede escribir si nadie mas la tiene
        bool cpu_splat_owned = false;
        std::uint64_t height_revision = 0;
        std::uint64_t look_revision = 0;
        std::uint64_t look_signature = 0;
        std::array<std::filesystem::path, kMaxTerrainLayers> height_paths{};  // las pedidas
        // Las demas de cada capa (superficie y segunda version) y su modo: sin
        // repeticion las fotos se cargan mas grandes.
        std::array<std::filesystem::path, kMaxTerrainLayers * 4> more_paths{};
        bool layers_no_repeat = false;
        // Agujeros: la mascara (R8) se crea con el primero. `holes_bound`: los
        // sets la tienen (si no, el binding 6 apunta a las alturas y no se lee).
        VulkanImage holes;
        TerrainHoleMap hole_map;
        bool has_holes = false;
        bool holes_bound = false;
        bool holes_needs_clear = false;  // imagen nueva: a cero en el siguiente recordUploads
        std::uint64_t holes_revision = 0;
        bool features = false;  // triplanar o mezcla por altura (otra variante de la pipeline)
        bool no_repeat = false;  // sin repeticion (otra variante; ya lleva lo de `features`)
        bool desc_set = false;  // ya paso un setDesc (RM2-capas: layers_revision_)
    };

    void createPipelines(const VulkanDevice& device, std::array<vk::Format, GBuffer::kColorAttachmentCount> gbuffer_formats,
                         vk::Format depth_format, vk::Format shadow_format);
    void createPatchMesh(const VulkanDevice& device);
    // Pide las capas de `terrain` (rutas de su desc): ya cargadas, se ponen;
    // si no, se leen en segundo plano (o en el momento sin setAsyncLayers).
    void requestLayerTextures(Terrain& terrain);
    // Pone otras capas a un terreno sin parar la GPU: sets nuevos y los de
    // antes retirados. false si no hay descriptores ahora.
    bool swapLayerSet(Terrain& terrain, std::shared_ptr<LayerSet> set);
    // Lo que llego de los hilos (capas leidas). Hilo principal, en prepare().
    void pollAsync();
    using LayerPaths = std::array<std::filesystem::path, kMaxTerrainLayers>;
    // Hilos que comprimen las capas a BC7 para la cache del usuario (definido
    // en el .cpp). destroy() los para y los espera.
    struct LayerBc7Jobs;
    // Desde cualquier hilo: lee, reescala y sube (submitAsync) las capas. Si
    // no estaban en la cache de BC7, lanza su compresion en `bc7_jobs`.
    static std::shared_ptr<LayerSet> buildLayerSet(const VulkanDevice& device, const LayerPaths& albedo_paths,
                                                   const LayerPaths& normal_paths, const LayerPaths& height_paths,
                                                   std::vector<std::shared_ptr<GpuTicket>>& tickets,
                                                   const std::shared_ptr<LayerBc7Jobs>& bc7_jobs);
    // `owner` (el LayerSet de la textura) vive hasta que la GPU termina la copia.
    // `bc7`: las capas ya en BC7 con todos sus mips (de la cache del usuario);
    // si no, RGBA8 y los mips con la GPU, como siempre.
    static std::shared_ptr<GpuTicket> createArrayTexture(const VulkanDevice& device, ArrayTexture& texture,
                                                         const std::vector<std::vector<std::uint8_t>>& layers,
                                                         std::shared_ptr<const void> owner,
                                                         const std::vector<std::vector<std::vector<std::uint8_t>>>* bc7 = nullptr,
                                                         vk::Format compressed_format = vk::Format::eBc7UnormBlock);
    void writeDescriptors(Terrain& terrain);
    void selectChunks(Terrain& terrain, const core::Vec3& camera, const core::Mat4& view_projection);
    // Los parametros del terreno (GpuTerrainParams) en el buffer del hueco `frame`.
    void writeParams(Terrain& terrain, std::uint32_t frame);
    // Pipelines del terreno: G-buffer (relleno o lineas) o sombra; `holes`,
    // `features` y `no_repeat` son las variantes (terrain.frag, constantes 20,
    // 21 y 22; la sombra con agujeros lleva terrain_shadow.frag).
    vk::raii::Pipeline createTerrainPipeline(bool shadow, bool wire, bool holes, bool features, bool no_repeat = false) const;
    // Las variantes que pide `terrain`, la primera vez (si fallan, la de siempre).
    void ensurePipelines(const Terrain& terrain);
    // `holes`: la que descarta los agujeros.
    vk::Pipeline gbufferPipelineFor(const Terrain& terrain, bool holes) const;
    // Sets nuevos (los de antes se retiran) con lo que tiene ahora el terreno.
    // false si no hay descriptores ahora.
    bool rebindSets(Terrain& terrain);
    // Los agujeros se pueden leer: hay alguno, los sets tienen la mascara y
    // ya se puso a cero (recordUploads).
    static bool holesReady(const Terrain& t) { return t.has_holes && t.holes_bound && !t.holes_needs_clear; }
    void createGrassPipelines(const VulkanDevice& device, const vk::raii::DescriptorSetLayout& frame_layout,
                              std::array<vk::Format, GBuffer::kColorAttachmentCount> gbuffer_formats,
                              vk::Format depth_format);
    GrassFloor grassFloor(const TerrainDesc& desc) const;
    // Los mapas de la sombra de las plantas (`resolution` de lado; 1 = los de
    // cuando no hay nada que pintar, a plena luz).
    void createPlantShadowMaps(std::uint32_t resolution);
    // Altura del suelo en ese sitio, lo mas cerca de `y` que cabe en su trozo.
    float groundNear(float x, float y, float z) const;

    const VulkanDevice* device_ = nullptr;
    std::uint32_t frames_ = 2;
    vk::raii::DescriptorSetLayout set_layout_{nullptr};
    vk::raii::PipelineLayout layout_{nullptr};
    vk::raii::Pipeline gbuffer_pipeline_{nullptr};
    vk::raii::Pipeline gbuffer_wire_pipeline_{nullptr};  // vista Wireframe del editor
    bool wireframe_ = false;
    vk::raii::Pipeline shadow_pipeline_{nullptr};
    // Variantes: [agujeros | rasgos << 1 | lineas << 2 | sin repeticion << 3]
    // (la 0 y la 4 son las de arriba) y la sombra con agujeros. Se crean al
    // pedirlas un terreno.
    static constexpr std::size_t kVariants = 16;
    std::vector<vk::raii::Pipeline> variants_;
    vk::raii::Pipeline shadow_holes_pipeline_{nullptr};
    std::uint32_t variants_tried_ = 0;  // bit por variante (0..15) y 16 = sombra con agujeros
    // Las del pipeline PSX: sin y con agujeros (lo demas no lo usa).
    std::array<vk::raii::Pipeline, 2> psx_pipelines_{nullptr, nullptr};
    std::array<bool, kPsxParts> psx_tried_{};  // (uno por hilo: sin bits compartidos)
    bool psx_ = false;
    std::array<vk::Format, GBuffer::kColorAttachmentCount> gbuffer_formats_{};
    vk::Format depth_format_ = vk::Format::eUndefined;
    vk::Format shadow_format_ = vk::Format::eUndefined;
    // Pools de los sets de los terrenos: crecen bajo demanda (muchas teselas
    // vivas mas las retiradas que esperan a la GPU). Van antes que terrains_ y
    // retired_ para destruirse despues de sus sets.
    std::vector<vk::raii::DescriptorPool> pools_;
    bool pool_warned_ = false;
    void addPool();
    bool allocateSets(std::vector<vk::raii::DescriptorSet>& sets);
    vk::raii::Sampler clamp_sampler_{nullptr};
    vk::raii::Sampler repeat_sampler_{nullptr};
    TextureFiltering filtering_{};
    void createRepeatSampler();
    VulkanBuffer patch_vertices_;
    VulkanBuffer patch_indices_;
    std::uint32_t patch_index_count_ = 0;
    std::unordered_map<std::uint32_t, std::unique_ptr<Terrain>> terrains_;
    // Juegos de capas cargados. Se guardan aunque ya no los use ningun
    // terreno durante un rato (kLayerKeepFrames): las teselas que salen y
    // vuelven a entrar (streaming) no los vuelven a leer del disco.
    struct LayerEntry {
        std::shared_ptr<LayerSet> set;
        std::uint32_t unused_frames = 0;
    };
    std::unordered_map<std::string, LayerEntry> layer_sets_;
    // Capas leyendose en segundo plano (misma clave que layer_sets_).
    struct PendingLayers {
        std::shared_ptr<LayerSet> set;                    // lo escribe la tarea
        std::vector<std::shared_ptr<GpuTicket>> tickets;  // lo escribe la tarea
        std::atomic<int> state{0};                        // 0 leyendo, 1 enviado, 2 fallo
    };
    std::unordered_map<std::string, std::shared_ptr<PendingLayers>> pending_layers_;
    // Los mismos juegos ya comprimidos y a su tamano (primer arranque): cuando
    // estan en la GPU sustituyen a los reducidos con los que se empezo.
    std::unordered_map<std::string, std::shared_ptr<PendingLayers>> upgrades_;
    bool async_layers_ = true;
    int ground_quality_ = -1;  // setGroundQuality
    std::shared_ptr<LayerBc7Jobs> layer_bc7_;  // se crea con la primera peticion de capas
    // Lo quitado espera a que ningun frame en vuelo lo use (sin parar la GPU:
    // el streaming de teselas quita terrenos a menudo).
    struct Retired {
        std::unique_ptr<Terrain> terrain;
        std::shared_ptr<LayerSet> layers;
        std::uint32_t frames = 0;
        std::vector<vk::raii::DescriptorSet> sets;  // los de antes de cambiar de capas
    };
    std::vector<Retired> retired_;
    std::uint32_t next_id_ = 1;
    // Camara del ultimo prepare(): decide el LOD tambien en los mapas de las
    // luces locales.
    core::Vec3 lod_camera_{};
    std::uint32_t view_layers_ = 0xFFFFFFFFu;  // setViewLayers (RM2-capas)
    std::uint32_t layers_revision_ = 0;        // layersRevision (RM2-capas)
    std::vector<Upload> uploads_;
    std::vector<VulkanBuffer> staging_;  // por frame en vuelo (tamano fijo con tope)
    std::size_t upload_budget_ = std::size_t{16} << 20;
    std::size_t last_upload_bytes_ = 0;
    std::atomic<bool> keep_cpu_copy_{false};  // lo lee prepareTerrainAsync (otro hilo)

    // Hierba (TerrainGrass.cpp). nullptr: la GPU no puede con ella.
    std::shared_ptr<GrassSystem> grass_;  // (shared: el tipo solo se conoce alli)
    std::uint32_t grass_pool_size_ = 6;
    std::vector<core::Vec4> grass_interactors_;
    std::vector<GrassWater> grass_water_;
    void updateGrassCanopy(const core::Vec3& camera);
    std::shared_ptr<const std::vector<FoliageInstance>> grass_trees_;
    std::array<float, 8> grass_crowns_{};  // radio de la copa de cada especie (FoliagePass::kSpecies), a escala 1 (m)
    core::Vec3 grass_canopy_origin_{0.0f, 0.0f, 0.0f};
    core::Vec2 grass_canopy_corner_{0.0f, 0.0f};
    std::vector<std::uint32_t> grass_canopy_cells_;  // un byte por celda; vacia: no hay arboles cerca
    bool grass_canopy_valid_ = false;
    HardwareTier grass_tier_ = HardwareTier::High;
    core::Vec3 grass_to_sun_{0.0f, 1.0f, 0.0f};
    bool grass_shadows_ = true;  // setGrassShadows
    // Sombra del sol de las plantas (planPlantShadow). Nulo en el modo compatible.
    struct PlantShadowMaps;
    std::shared_ptr<PlantShadowMaps> plant_shadow_;
    std::array<core::Vec4, 6> plant_shadow_params_{};
    std::uint32_t plant_shadow_revision_ = 0;
    float grass_seconds_ = 0.0f;
    float grass_previous_seconds_ = 0.0f;
};

}  // namespace cramion::gfx

#endif  // CRAMION_VK_TERRAIN_PASS_H
