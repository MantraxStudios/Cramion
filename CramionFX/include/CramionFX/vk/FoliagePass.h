#ifndef CRAMION_VK_FOLIAGE_PASS_H
#define CRAMION_VK_FOLIAGE_PASS_H

// Vegetacion instanciada (como el Foliage / HISM de Unreal): millones de
// arboles sin una entidad ni una llamada de dibujo por arbol.
//
//   - Las instancias (16 bytes: posicion + giro, escala, especie y tono) se
//     suben UNA vez a la GPU.
//   - Cada frame un compute shader (foliage_cull.comp) recorre todas: descarta
//     las que estan fuera del campo de vision o demasiado lejos y elige su
//     nivel de detalle por distancia (el de los que se tocan, cerca, media y
//     lejos). Escribe los indices visibles en una lista por (arbol x nivel) y
//     cuenta cuantas hay en los comandos de dibujo indirecto. Un "arbol" es un
//     individuo de una especie: hasta seis por especie (kVariants), y hasta ocho
//     especies a la vez en toda la escena (kSpecies).
//   - Se dibuja con UNA llamada indirecta instanciada por lista en el
//     G-buffer: reciben toda la iluminacion diferida (sol con sombras,
//     cielo, SSAO, GI, niebla...).
//   - Sombras: otro compute (foliage_shadow_cull.comp) elige los de cada mapa
//     del sol por el volumen de la luz (tambien los que la camara no ve). En el
//     modo compatible, como antes: dos listas mas por especie con los que
//     estan a menos de shadow_distance de la camara.
//   - Los del ultimo nivel (casi todos) no llevan malla: un rectangulo con su
//     impostor (FoliageImpostors), horneado de la malla del nivel de cerca.
//   - Las mallas de las especies se generan por codigo: oclusion en la copa y
//     peso del viento (las copas se mecen). Con dos aspectos (asset::TreeLook):
//     el realista, con cortezas y hojas escaneadas (asset::readTreeAtlas) e
//     individuos distintos, y el clasico, con texturas procedurales y un arbol
//     por especie. El clasico va tambien donde no hay BC7 (moviles).

#include "CramionFX/asset/TreeGenerator.h"
#include "CramionFX/vk/GBuffer.h"
#include "CramionFX/core/Frustum.h"
#include "CramionFX/vk/FoliageImpostors.h"
#include "CramionFX/vk/FoliageSilhouettes.h"
#include "CramionFX/core/Math.h"
#include "CramionFX/scene/ShadowCascades.h"
#include "CramionFX/vk/FrameBudget.h"
#include "CramionFX/vk/GpuMemoryStats.h"
#include "CramionFX/vk/TextureFiltering.h"
#include "CramionFX/vk/VulkanBuffer.h"
#include "CramionFX/vk/VulkanCommon.h"

#include <array>
#include <atomic>
#include <future>
#include <thread>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <vector>

namespace cramion::gfx {

class VulkanDevice;
class GpuTicket;

// Una instancia tal como la lee la GPU (std430, 16 bytes).
struct FoliageInstance {
    float x = 0.0f, y = 0.0f, z = 0.0f;
    // bits 0-9 giro (0..1023 -> 0..2pi; solo los rumbos de FoliageSilhouettes::kYaws,
    // que asi su silueta es exacta), 10-17 escala (0..255 -> 0.25..4), 18-19 y 31
    // especie (0..7: los dos bits de abajo y el de arriba), 20-27 tono (variacion de color
    // 0..255; en los realistas, 4 bits de claridad y 4 de matiz: del verde azulado al
    // pajizo), 28-30 individuo (0..5).
    std::uint32_t packed = 0;

    std::uint32_t species() const { return ((packed >> 18) & 3u) | ((packed >> 31) << 2); }
    std::uint32_t individual() const { return (packed >> 28) & 7u; }
    void setSpecies(std::uint32_t species) {
        packed = (packed & 0x7FF3FFFFu) | ((species & 3u) << 18) | (((species >> 2) & 1u) << 31);
    }

    // `yaws`: los rumbos (FoliageSilhouettes::kYaws, o kRealYaws en los realistas).
    static FoliageInstance make(const core::Vec3& position, float yaw_radians, float scale, std::uint32_t species,
                                float tint, std::uint32_t individual = 0, std::uint32_t yaws = FoliageSilhouettes::kYaws);
};
static_assert(sizeof(FoliageInstance) == 16, "FoliageInstance debe coincidir con foliage_cull.comp");

struct FoliageSettings {
    float lod1_distance = 120.0f;   // mas alla: malla media
    float lod2_distance = 450.0f;   // mas alla: malla lejana
    float max_distance = 3000.0f;   // mas alla no se dibujan
    float shadow_distance = 140.0f; // proyectan sombra hasta aqui
    bool cast_shadows = true;
    float wind = 1.0f;              // 0 = quietos
};

struct FoliageStats {
    std::uint64_t instances = 0;
    std::uint64_t memory_bytes = 0;
    // Del frame que acaba de terminar en la GPU (van un par de frames tarde).
    std::uint32_t visible[3] = {0, 0, 0};  // por nivel de detalle
    std::uint32_t shadow_casters = 0;
    std::uint64_t triangles = 0;
};

class FoliagePass {
public:
    FoliagePass() = default;
    // Por si no se llamo a destroy(): un std::thread sin join al destruirse
    // termina el proceso (la compresion a BC7 de las texturas de los arboles).
    ~FoliagePass() { stopTextureCompression(); }
    FoliagePass(const FoliagePass&) = delete;
    FoliagePass& operator=(const FoliagePass&) = delete;
    // Dibujar el G-buffer en lineas (vista Wireframe del editor).
    void setWireframe(bool wireframe) { wireframe_ = wireframe; }
    // Pipeline PSX (RenderPipeline.h): el G-buffer con su version, que se crea
    // la primera vez.
    void setPsx(bool psx);
    void preparePsx();  // la crea, si no estaba (en otro hilo si aqui no se usa)
    // Mas alla de aqui (m) no se dibujan, diga lo que diga el componente (0 = sin tope).
    void setDrawLimit(float meters) { draw_limit_ = meters; }
    // Los arboles lejanos con su impostor en vez de su malla (solo los realistas).
    void setImpostors(bool on) { impostors_on_ = on; }
    // Especies a la vez en toda la escena (cada bosque trae las suyas, hasta tres).
    static constexpr std::uint32_t kSpecies = 8;
    // Arboles distintos: especie * kVariants + individuo (foliage_common.glsl).
    static constexpr std::uint32_t kVariants = static_cast<std::uint32_t>(asset::kTreeIndividuals);
    static constexpr std::uint32_t kTrees = kSpecies * kVariants;
    // Niveles: 0 el de los que se tocan y 1 el de los de al lado (solo los realistas);
    // 2, 3 y 4, los de siempre: hasta lod1_distance, hasta lod2_distance y el resto.
    static constexpr std::uint32_t kLevels = 5;
    static constexpr std::uint32_t kNearLevel = 2;  // el primero de los de siempre
    // Los niveles + sombras (nivel medio) + sombras cercanas (Alto/Ultra).
    static constexpr std::uint32_t kLists = kLevels + 2;
    static constexpr std::uint32_t kMaxInstances = 8'000'000;  // (caben en los 23 bits de foliageEntry)
    // Mapas de sombra con su propia lista de arboles: las cascadas, los niveles
    // lejanos y el mapa del cielo (oclusion desde arriba).
    static constexpr std::uint32_t kFarShadowView = scene::kShadowCascadeCount;  // el primero de los lejanos
    static constexpr std::uint32_t kSkyShadowView = kFarShadowView + scene::kFarShadowLevels;
    static constexpr std::uint32_t kShadowViews = kSkyShadowView + 1;
    // Arboles como mucho en cada mapa, por individuo.
    static constexpr std::uint32_t kMaxShadowTrees = 262'144;
    struct ShadowView {
        bool due = false;  // se dibuja este frame (los demas no se recortan)
        core::Mat4 light_view_projection = core::Mat4::identity();
        scene::SunShadowVolume sun;
        float max_distance = 0.0f;   // a la camara; 0 = sin limite
        // Las copas que se ven hasta esta distancia, con su malla (`mesh_level`);
        // las demas, con su silueta (FoliageSilhouettes) y el tronco de
        // `trunk_level`. Las especies sin silueta, con la malla de ese nivel.
        // (Los dos: 0 cerca, 1 media, 2 lejos; el de los que se tocan no hace sombra.)
        float mesh_distance = 0.0f;
        float min_radius = 0.0f;     // los mas pequenos no dejan sombra en este mapa
        std::uint32_t mesh_level = 1;
        std::uint32_t trunk_level = 1;
        bool trunks = true;       // false: ya no se distinguen
        bool silhouettes = true;  // false: la luz no viene del sol (mapa del cielo)
        // El trozo de la vista que lee este mapa (nullptr: todos los que caen en
        // el). Un arbol cuya sombra no lo toca no se dibuja.
        const core::Frustum* slice = nullptr;
        core::Vec3 light_travel{0.0f, -1.0f, 0.0f};
        float slice_pad = 0.0f;     // lo que la camara puede moverse antes de redibujar
        float slice_lowest = 0.0f;  // hasta donde cae la sombra (y)
    };

    // Empieza a hacer en otro hilo los arboles de serie que necesita create().
    void prepareMeshes(const VulkanDevice& device);
    void create(const VulkanDevice& device, const vk::raii::DescriptorSetLayout& frame_layout,
                std::array<vk::Format, GBuffer::kColorAttachmentCount> gbuffer_formats, vk::Format depth_format, vk::Format shadow_format,
                std::uint32_t frames_in_flight);
    void destroy();
    // Filtrado de las texturas de las especies (anisotropico y sesgo de los
    // mips): rehace su sampler y los sets de dibujo. Con la GPU parada; antes
    // de create solo lo guarda.
    void setTextureFiltering(const TextureFiltering& filtering);

    // Todas las instancias (reemplaza las que habia). Crea y sube los buffers
    // ahora (espera a esa copia), pero no a toda la GPU: los de antes se
    // retiran unos frames (los usan los frames en vuelo).
    void setInstances(const std::vector<FoliageInstance>& instances);
    void clear() { setInstances({}); }
    // Lo mismo en segundo plano (VulkanDevice::runTask + submitAsync): las
    // de antes se siguen dibujando hasta que las nuevas estan en la GPU
    // (pollAsync las cambia). Las instancias se comparten, sin copiar.
    void setInstancesAsync(std::shared_ptr<const std::vector<FoliageInstance>> instances);
    // Hilo principal, una vez por frame (con la fence del frame esperada):
    // retira lo viejo y pone lo subido en segundo plano. true si cambiaron
    // las instancias (las sombras cacheadas ya no valen).
    bool pollAsync();
    // Tambien mientras unas instancias ya subidas esperan a las texturas.
    bool asyncPending() const { return pending_ != nullptr || waiting_instances_ != nullptr; }
    void setSettings(const FoliageSettings& settings) { settings_ = settings; }
    // Las especies de la escena (arboles procedurales), de una a kSpecies: la de cada
    // instancia es su sitio en esta lista. Si cambian, sus mallas se rehacen
    // en segundo plano (runTask) y pollAsync las cambia cuando estan subidas;
    // las de antes se retiran unos frames. Sin waitIdle: antes paraba toda la
    // GPU y rehacia las 9 mallas en el hilo principal (70-135 ms por celda).
    // Un arbol de una especie que aun no tiene malla no se dibuja.
    void setSpecies(const std::vector<asset::TreeSpecies>& species);
    const std::vector<asset::TreeSpecies>& species() const { return species_; }
    // Las mismas para quien solo quiere saber cuanto tapan (la hierba): de las seis
    // clasicas y con la altura que da el ancho de su copa.
    std::vector<asset::TreeSpecies> canopySpecies() const;
    const FoliageSettings& settings() const { return settings_; }
    bool empty() const { return instance_count_ == 0; }

    // Antes de las sombras y fuera de cualquier render pass: recorte y niveles.
    // En CADA command buffer que dibuje la vegetacion (tambien las capturas de
    // la sonda): los comandos indirectos de un frame solo valen para las
    // instancias y mallas con que se recortaron. `update_stats` = false en las
    // vistas aisladas (no cuentan en las estadisticas).
    void recordCull(const vk::raii::CommandBuffer& cmd, std::uint32_t frame, const core::Vec3& camera_position,
                    const core::Mat4& view_projection, float delta_seconds, bool update_stats = true);
    // Si los comandos de `frame` no se recortaron con las instancias y mallas
    // de ahora (sin recordCull desde el ultimo cambio), no dibujan nada: un
    // buffer de comandos recien creado tiene basura (indices e instancias
    // fuera de rango: ErrorDeviceLost).
    void recordGBuffer(const vk::raii::CommandBuffer& cmd, std::uint32_t frame,
                       const vk::raii::DescriptorSet& frame_set) const;
    // Los arboles de cada mapa del sol que se dibuja este frame (`views[i].due`),
    // despues de recordCull y antes de las sombras. Nada en el modo compatible.
    void recordShadowCull(const vk::raii::CommandBuffer& cmd, std::uint32_t frame, const core::Vec3& camera_position,
                          const std::array<ShadowView, kShadowViews>& views, bool update_stats = true);
    // (Por el layout: el pipeline puede estar aun creandose, PipelineBatch.)
    bool shadowViewsSupported() const { return *shadow_cull_layout_ != nullptr; }
    // `view`: el mapa (la lista de recordShadowCull); -1 = la lista de siempre,
    // los que estan a menos de shadow_distance de la camara (modo compatible).
    void recordShadow(const vk::raii::CommandBuffer& cmd, std::uint32_t frame, const vk::raii::DescriptorSet& frame_set,
                      const core::Mat4& light_view_projection, int view = -1) const;
    // Arboles que hacen sombra en alguna cascada (la que mas tiene; un par de
    // frames tarde): con el viento, esas cascadas cambian solas.
    std::uint32_t cascadeShadowCasters(std::uint32_t cascade) const;
    // Hasta donde los mapas llevan la sombra de los arboles (m): mas alla, la
    // copa se sombrea a si misma en el shader. 0 = shadow_distance.
    void setShadowReach(float distance) { shadow_reach_ = distance; }

    FoliageStats stats() const { return stats_; }
    // Origen flotante: las instancias estan en coordenadas absolutas; el
    // programa dice cada frame donde esta el origen del mundo y los shaders lo
    // restan (desplazar el mundo no obliga a sembrar de nuevo).
    void setOrigin(const core::Vec3& origin) { origin_offset_ = origin; }
    const core::Vec3& origin() const { return origin_offset_; }

    // Las distancias de los niveles de detalle (lod1/lod2_distance) son las
    // de 1080p con 60 grados de campo de vision: `scale` las ajusta a la vista
    // real (menos pixeles o el presupuesto adaptativo: antes cambian de nivel).
    void setLodScale(float scale) { lod_scale_ = scale; }

    // Nivel del hardware (FrameBudget): en Bajo las hojas se recortan en 0.5
    // (sin el alfa con ruido) y en Alto/Ultra las sombras cercanas usan la
    // malla de detalle. Se puede llamar antes de create(). Por defecto, Alto.
    void setQualityTier(HardwareTier tier) { tier_ = tier; }
    HardwareTier qualityTier() const { return tier_; }
    // Direccion HACIA el sol (mundo, se normaliza): auto-sombra de la copa
    // (surface_sun_shadow). Cada frame; por defecto (0, 1, 0), el sol arriba.
    void setSun(const core::Vec3& to_sun);

    // --- Para el trazado de rayos (los arboles en la escena de rayos) ---
    // Solo con trazado de rayos (si no, la copia en la CPU sobra: hasta 128 MB).
    void setKeepCpuCopy(bool keep) { keep_cpu_copy_ = keep; }
    // Las instancias tal como se subieron y la malla media de cada especie.
    // Las revisiones cambian cuando se siembra de nuevo / se regeneran las especies.
    const std::vector<FoliageInstance>& cpuInstances() const;
    std::uint64_t instancesRevision() const { return instances_revision_; }
    // `tree`: especie * kVariants + individuo. Vacia si es igual que otra (treeModel).
    const asset::TreeMeshData& rayTracingMesh(std::uint32_t tree) const { return rt_meshes_[tree]; }
    // De que arbol es la malla de `tree` (con menos individuos que kVariants se repiten).
    std::uint32_t treeModel(std::uint32_t tree) const {
        return tree - tree % kVariants + (tree % kVariants) % individuals_[tree / kVariants];
    }
    static std::uint32_t treeOf(const FoliageInstance& instance) {
        static_assert(kSpecies == 8, "FoliageInstance::species: tres bits");
        const std::uint32_t individual = instance.individual();
        return instance.species() * kVariants + (individual < kVariants ? individual : kVariants - 1);
    }
    std::uint64_t speciesRevision() const { return species_revision_; }
    // Array de colores de los arboles (SRGB, creado con formato mutable: se
    // puede ver como UNORM, como leen las texturas los rayos).
    vk::Image albedoImage() const { return albedo_array_ ? *albedo_array_->image : vk::Image{}; }
    // Para que siga viva mientras la use quien la enlazo (al cambiar las especies
    // realistas cambian sus texturas).
    std::shared_ptr<const void> albedoOwner() const { return albedo_array_; }
    // R8G8B8A8_SRGB o, si ya estan en la cache de BC7 (ver buildTextures),
    // BC7_SRGB.
    vk::Format albedoFormat() const { return albedo_format_; }
    std::uint32_t albedoMips() const { return albedo_mips_; }
    std::uint32_t albedoLayers() const { return albedo_layers_; }

private:
    struct Mesh {
        std::uint32_t first_index = 0;
        std::uint32_t index_count = 0;
        std::int32_t vertex_offset = 0;
        std::uint32_t bark_count = 0;  // los primeros: tronco y ramas
    };

    void createPipelines(const VulkanDevice& device, std::array<vk::Format, GBuffer::kColorAttachmentCount> gbuffer_formats,
                         vk::Format depth_format, vk::Format shadow_format, const vk::raii::DescriptorSetLayout* frame_layout,
                         bool psx = false);
    struct BuiltTextures;
    // Las mallas (arboles x niveles) de unas especies, ya subidas, y sus texturas
    // si cambian con ellas. En cualquier hilo (solo crea buffers e imagenes y
    // espera a sus propias copias).
    struct SpeciesMeshes {
        std::vector<asset::TreeSpecies> species;
        bool realistic = false;
        std::array<std::uint32_t, kSpecies> individuals{};  // cuantos distintos hay de cada una
        VulkanBuffer vertices;
        VulkanBuffer indices;
        std::array<Mesh, kTrees * kLevels> meshes{};
        std::vector<FoliageSilhouettes::Crown> crowns;  // clasico: por especie; realista: por arbol (de las que hay)
        std::array<FoliageImpostors::Box, kTrees> boxes{};  // (realista) para sus impostores
        std::uint32_t quad_first_index = 0;  // 0 1 2 2 1 3 (siluetas)
        std::array<std::uint32_t, kTrees * kLevels> triangles{};
        std::array<asset::TreeMeshData, kTrees> rt_meshes{};
        std::array<core::Vec4, kTrees> bounds{};
        std::unique_ptr<BuiltTextures> textures;  // nulo: valen las puestas
    };
    enum class TextureNeed : std::uint8_t { None, Classic, Realistic };
    static std::unique_ptr<SpeciesMeshes> buildSpeciesMeshes(const VulkanDevice& device,
                                                             const std::vector<asset::TreeSpecies>& species,
                                                             bool realistic, bool keep_rays, TextureNeed textures);
    // Los tipos de arbol de unas especies, sin repetir: dos capas de textura cada uno.
    static std::vector<asset::TreeKind> kindsOf(const std::vector<asset::TreeSpecies>& species);
    // Pone unas mallas nuevas (las de antes se retiran unos frames). false si con
    // sus texturas hacen falta otros sets y ahora no caben: el frame siguiente.
    bool adoptSpeciesMeshes(SpeciesMeshes& meshes);
    void buildMeshes();
    std::future<std::unique_ptr<SpeciesMeshes>> prepared_meshes_;  // prepareMeshes
    // Las texturas de los arboles a BC7 en segundo plano, a la cache del
    // usuario (las usa el siguiente arranque).
    void stopTextureCompression();
    struct TextureArray {
        vk::raii::DeviceMemory memory{nullptr};
        vk::raii::Image image{nullptr};
        vk::raii::ImageView view{nullptr};
        GpuMemoryTicket ticket;
    };
    static void uploadLayers(const VulkanDevice& device, TextureArray& texture,
                             const std::vector<std::vector<std::vector<std::uint8_t>>>& layers, std::uint32_t size,
                             std::uint32_t mips, vk::Format format);
    // Texturas de los arboles generadas y subidas en otro hilo (buildTextures,
    // con runStreamingTask): generarlas cuesta ~1 s de CPU aunque esten en la
    // cache de BC7 (su clave es el hash de lo generado). Antes se hacian en el
    // hilo principal con los primeros arboles (1,1 s en un frame).
    struct BuiltTextures {
        TextureArray albedo;
        TextureArray normal;
        vk::Format albedo_format = vk::Format::eR8G8B8A8Srgb;
        std::uint32_t mips = 1;
        std::uint32_t layers = 0;
        bool realistic = false;
        std::vector<asset::TreeKind> kinds;  // (realista) de que especies son
        // Sin cache de BC7: lo generado y donde guardarlo comprimido (el
        // hilo de compresion lo arranca el hilo principal al adoptarlas).
        std::shared_ptr<asset::TreeTextures> generated;
        std::filesystem::path cache_file;
        std::uint64_t hash = 0;
    };
    struct PendingTextures {
        std::unique_ptr<BuiltTextures> result;  // lo escribe la tarea
        std::atomic<int> state{0};              // 0 creando, 1 listas, 2 fallo
    };
    static std::unique_ptr<BuiltTextures> buildTextures(const VulkanDevice& device);
    // Las escaneadas de esos tipos (2 capas cada uno). Lanza si no se pueden leer.
    static std::unique_ptr<BuiltTextures> loadScannedTextures(const VulkanDevice& device, std::vector<asset::TreeKind> kinds);
    // Lanza buildTextures una vez (con las primeras instancias).
    void requestTextures();
    // Hilo principal: pone las texturas (y la compresion a BC7 si no estaban
    // en la cache).
    void adoptTextures(BuiltTextures& built);
    std::shared_ptr<PendingTextures> pending_textures_;
    bool textures_failed_ = false;
    bool textures_realistic_ = false;  // las puestas son las escaneadas, de texture_kinds_
    std::vector<asset::TreeKind> texture_kinds_;
    // Se puede el aspecto realista: BC7 y el archivo de las hojas (si no, el clasico).
    bool realistic_available_ = false;
    // Sets de computo y dibujo de un juego de instancias. false si el pool
    // esta lleno (demasiados juegos retirados a la vez).
    bool allocateSets(std::vector<vk::raii::DescriptorSet>& cull_sets,
                      std::vector<vk::raii::DescriptorSet>& draw_sets,
                      std::vector<vk::raii::DescriptorSet>& shadow_cull_sets,
                      std::vector<vk::raii::DescriptorSet>& shadow_draw_sets);
    void writeSets();
    // `impostors`: los arboles (un bit cada uno) que en el ultimo nivel no van con su malla.
    void draw(const vk::raii::CommandBuffer& cmd, std::uint32_t frame, bool shadow, std::uint64_t impostors = 0) const;

    // Un juego de buffers de instancias, creado en cualquier hilo.
    struct InstanceBuffers {
        VulkanBuffer instances;
        std::vector<VulkanBuffer> visible;
        std::vector<VulkanBuffer> commands;
        std::vector<VulkanBuffer> readback;
        std::uint32_t count = 0;
        std::array<std::uint32_t, kTrees> tree_count{};
        std::array<std::uint32_t, kTrees * kLists> template_first_instance{};
        vk::DeviceSize visible_bytes = 0;
        // Listas de los mapas de sombra (recordShadowCull).
        std::vector<VulkanBuffer> shadow_visible;
        std::vector<VulkanBuffer> shadow_commands;
        std::vector<VulkanBuffer> shadow_views;
        std::vector<VulkanBuffer> shadow_readback;
        std::shared_ptr<const std::vector<FoliageInstance>> cpu;  // para los rayos (si se guarda)
    };
    // `async`: la copia con submitAsync (`ticket`, que mantiene vivo el
    // resultado); si no, submitOneTime.
    static std::shared_ptr<InstanceBuffers> buildInstances(const VulkanDevice& device, std::uint32_t frames,
                                                           bool shadow_views,
                                                           const std::vector<FoliageInstance>& input,
                                                           std::shared_ptr<const std::vector<FoliageInstance>> shared,
                                                           bool keep_cpu, bool async,
                                                           std::shared_ptr<GpuTicket>& ticket);
    // Pone un juego nuevo y retira el de antes. false si no hay sets ahora.
    bool adoptInstances(const std::shared_ptr<InstanceBuffers>& buffers);
    struct PendingInstances {
        std::shared_ptr<InstanceBuffers> buffers;  // lo escribe la tarea
        std::shared_ptr<GpuTicket> ticket;         // lo escribe la tarea
        std::atomic<int> state{0};                 // 0 creando, 1 enviado, 2 fallo
    };
    std::shared_ptr<PendingInstances> pending_;
    // Instancias ya subidas que esperan a las texturas (las primeras): se
    // adoptan en pollAsync en cuanto estan. Mientras, no hay arboles (unos
    // cientos de ms la primera vez, en vez de parar el frame).
    std::shared_ptr<InstanceBuffers> waiting_instances_;
    // Juegos de antes, hasta que ningun frame en vuelo los use.
    struct RetiredInstances {
        VulkanBuffer instances;
        std::vector<VulkanBuffer> visible;
        std::vector<VulkanBuffer> commands;
        std::vector<VulkanBuffer> readback;
        std::vector<VulkanBuffer> shadow_buffers;  // las cuatro de cada frame, seguidas
        std::vector<vk::raii::DescriptorSet> cull_sets;
        std::vector<vk::raii::DescriptorSet> draw_sets;
        std::vector<vk::raii::DescriptorSet> shadow_cull_sets;
        std::vector<vk::raii::DescriptorSet> shadow_draw_sets;
        std::uint32_t frames = 0;
    };
    std::vector<RetiredInstances> retired_instances_;
    // Especies que se estan construyendo en segundo plano (setSpecies).
    struct PendingSpecies {
        std::vector<asset::TreeSpecies> species;
        bool textures = false;                  // trae sus texturas
        std::unique_ptr<SpeciesMeshes> result;  // lo escribe la tarea
        std::atomic<int> state{0};              // 0 creando, 1 lista, 2 fallo
    };
    std::shared_ptr<PendingSpecies> pending_species_;
    // Mallas de antes, hasta que ningun frame en vuelo las dibuje.
    struct RetiredMeshes {
        VulkanBuffer vertices;
        VulkanBuffer indices;
        std::shared_ptr<TextureArray> albedo;  // si cambiaron con ellas
        std::shared_ptr<TextureArray> normal;
        std::uint32_t frames = 0;
    };
    std::vector<RetiredMeshes> retired_meshes_;

    const VulkanDevice* device_ = nullptr;
    std::uint32_t frames_ = 2;
    FoliageSettings settings_{};
    FoliageStats stats_{};

    // Culling (computo).
    vk::raii::DescriptorSetLayout cull_set_layout_{nullptr};
    vk::raii::PipelineLayout cull_layout_{nullptr};
    vk::raii::Pipeline cull_pipeline_{nullptr};
    // El de los mapas de sombra (nulo en el modo compatible).
    vk::raii::DescriptorSetLayout shadow_cull_set_layout_{nullptr};
    vk::raii::PipelineLayout shadow_cull_layout_{nullptr};
    vk::raii::Pipeline shadow_cull_pipeline_{nullptr};
    // Dibujo.
    vk::raii::DescriptorSetLayout draw_set_layout_{nullptr};
    vk::raii::PipelineLayout draw_layout_{nullptr};
    vk::raii::Pipeline gbuffer_pipeline_{nullptr};
    vk::raii::Pipeline gbuffer_wire_pipeline_{nullptr};  // vista Wireframe del editor
    bool wireframe_ = false;
    vk::raii::Pipeline psx_pipeline_{nullptr};
    bool psx_ = false;
    bool psx_tried_ = false;
    std::array<vk::Format, GBuffer::kColorAttachmentCount> gbuffer_formats_{};  // (para crearla despues)
    vk::Format depth_format_ = vk::Format::eUndefined;
    vk::raii::Pipeline shadow_pipeline_{nullptr};
    vk::raii::Pipeline trunk_shadow_pipeline_{nullptr};  // la corteza, sin recorte de alfa
    FoliageSilhouettes silhouettes_;
    FoliageImpostors impostors_;
    bool impostors_on_ = true;
    // Por frame, un bit por arbol: a los que recordCull puso el rectangulo en el ultimo
    // nivel, y los de la vista que cuenta en las estadisticas.
    std::vector<std::uint64_t> impostor_trees_;
    std::vector<std::uint64_t> impostor_stats_;
    vk::raii::DescriptorPool pool_{nullptr};
    std::vector<vk::raii::DescriptorSet> cull_sets_;
    std::vector<vk::raii::DescriptorSet> draw_sets_;
    std::vector<vk::raii::DescriptorSet> shadow_cull_sets_;
    std::vector<vk::raii::DescriptorSet> shadow_draw_sets_;  // como draw_sets_, con las listas de sombra

    VulkanBuffer vertices_;
    VulkanBuffer indices_;
    VulkanBuffer bounds_;  // vec4 por arbol: y del centro, radio, altura
    std::vector<asset::TreeSpecies> species_;  // las pedidas (setSpecies)
    bool realistic_ = false;        // como se dibujan las mallas puestas
    std::array<std::uint32_t, kSpecies> individuals_ = noIndividuals();
    static constexpr std::array<std::uint32_t, kSpecies> noIndividuals() {
        std::array<std::uint32_t, kSpecies> one{};
        one.fill(1u);
        return one;
    }
    std::shared_ptr<TextureArray> albedo_array_;
    std::shared_ptr<TextureArray> normal_array_;
    vk::Format albedo_format_ = vk::Format::eR8G8B8A8Srgb;
    std::thread bc7_thread_;
    std::shared_ptr<std::atomic<bool>> bc7_stop_;
    vk::raii::Sampler texture_sampler_{nullptr};
    TextureFiltering filtering_{};
    void createTextureSampler();
    std::array<Mesh, kTrees * kLevels> meshes_{};  // arbol * kLevels + nivel
    std::uint32_t quad_first_index_ = 0;
    std::array<std::uint32_t, kTrees * kLevels> triangles_{};
    std::array<asset::TreeMeshData, kTrees> rt_meshes_{};  // trazado de rayos (asset::buildTreeRays)
    std::uint64_t species_revision_ = 0;
    std::uint32_t albedo_mips_ = 1;
    std::uint32_t albedo_layers_ = 0;
    std::shared_ptr<const std::vector<FoliageInstance>> cpu_instances_;
    bool keep_cpu_copy_ = false;
    std::uint64_t instances_revision_ = 0;
    float lod_scale_ = 1.0f;
    float draw_limit_ = 0.0f;

    VulkanBuffer instances_;
    std::vector<VulkanBuffer> visible_;   // por frame: kLists listas por arbol
    std::vector<VulkanBuffer> commands_;  // por frame: kTrees x kLists comandos de dibujo indirecto
    std::vector<VulkanBuffer> readback_;  // por frame: los comandos (cuantos se dibujaron)
    std::vector<bool> readback_ready_;
    // Generacion de lo que dibujan los comandos (sube al adoptar instancias o
    // mallas) y la que tenian al recortar cada frame (recordCull): si no
    // coinciden, los comandos de ese frame no se usan.
    std::uint64_t draw_generation_ = 1;
    std::vector<std::uint64_t> culled_generation_;
    bool commandsCurrent(std::uint32_t frame) const {
        return frame < culled_generation_.size() && culled_generation_[frame] == draw_generation_;
    }
    std::uint32_t instance_count_ = 0;
    std::array<std::uint32_t, kTrees> tree_count_{};
    std::array<std::uint32_t, kTrees * kLists> template_first_instance_{};
    // La copa (FoliageSilhouettes) que le toca a un arbol.
    std::uint32_t crownOf(std::uint32_t tree) const { return realistic_ ? tree : tree / kVariants; }

    // Mapas de sombra: por frame, las listas, sus comandos, los mapas y la
    // copia de los comandos. `shadow_culled_`: que mapas se recortaron en ese
    // frame (bits) y con que generacion.
    std::vector<VulkanBuffer> shadow_visible_;
    std::vector<VulkanBuffer> shadow_commands_;
    std::vector<VulkanBuffer> shadow_views_;
    std::vector<VulkanBuffer> shadow_readback_;
    struct ShadowCulled {
        std::uint64_t generation = 0;
        std::uint32_t views = 0;
        std::array<std::uint64_t, kShadowViews> silhouettes{};  // por mapa, un bit por arbol con silueta
    };
    std::vector<ShadowCulled> shadow_culled_;
    std::vector<std::uint32_t> shadow_readback_views_;  // los que trae la copia de cada frame
    std::array<std::uint32_t, kShadowViews> shadow_view_casters_{};
    float shadow_reach_ = 0.0f;
    // Sitio de un arbol en la lista de cada mapa.
    static std::uint32_t shadowCapacity(std::uint32_t tree_count) {
        return tree_count < kMaxShadowTrees ? tree_count : kMaxShadowTrees;
    }
    bool shadowViewCurrent(std::uint32_t frame, int view) const {
        return view >= 0 && frame < shadow_culled_.size() && shadow_culled_[frame].generation == draw_generation_ &&
               (shadow_culled_[frame].views & (1u << static_cast<std::uint32_t>(view))) != 0u;
    }

    core::Vec3 origin_offset_{};
    HardwareTier tier_ = HardwareTier::High;
    core::Vec3 to_sun_{0.0f, 1.0f, 0.0f};
    float time_ = 0.0f;
    float last_delta_ = 0.0f;  // segundos del ultimo frame (viento del frame anterior, vectores de movimiento)
};

}  // namespace cramion::gfx

#endif  // CRAMION_VK_FOLIAGE_PASS_H
