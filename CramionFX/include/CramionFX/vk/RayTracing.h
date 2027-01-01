#ifndef CRAMION_VK_RAY_TRACING_H
#define CRAMION_VK_RAY_TRACING_H

#include "CramionFX/core/Math.h"
#include "CramionFX/vk/VulkanCommon.h"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace cramion::asset {
struct ModelData;
}

namespace cramion::gfx {

class SkinnedModel;
class VulkanBuffer;
class VulkanDevice;
class VulkanTexture;

// Trazado de rayos por hardware (VK_KHR_ray_query) para la luz rebotada, los
// reflejos y las sombras: rayos contra la escena real en cada frame, sin
// depender de la pantalla ni de capturas.
//
//   - Una BLAS por geometria con sus triangulos en dos geometrias: los opacos
//     (el hardware no para en ellos) y los recortados por alfa (follaje: el
//     shader prueba el alfa de cada candidato). Las variantes de material de
//     un modelo comparten la del original; los materiales van por instancia
//     (instanceCustomIndex = el modelo, rt_models[modelo].z).
//   - Mallas extra que no son modelos (el terreno y las especies de arboles):
//     las da el renderizador; el terreno se puede reescribir al esculpir
//     (misma cantidad de vertices: se rehace solo su BLAS, en la GPU).
//   - Una TLAS con una instancia por actor de escenario, por terreno, por
//     arbol cercano y por personaje animado cercano. Se actualiza EN LA GPU
//     dentro del frame: las instancias son persistentes (estaticas delante,
//     dinamicas detras) y solo se escribe lo que cambio; si solo se movieron,
//     se reajusta (MODE_UPDATE) y se reconstruye entera cuando cambia la
//     topologia o cada cierto numero de reajustes.
//   - Personajes animados: su piel en la GPU (rt_skin.comp) en una region
//     propia del buffer de vertices y una BLAS por personaje reajustada cada
//     frame (setSkinnedInstances).
//   - Vertices, indices, materiales y todas las texturas accesibles desde los
//     shaders (rt_common.glsl) para sombrear el punto de impacto.
//   - Compute shaders: rt_gi.comp (media resolucion), rt_reflections.comp,
//     rt_shadows.comp (sombras del sol y de las luces locales) y
//     path_trace.comp (path tracing de referencia, activable).
//
// Nada de esto existe hasta que se pide (build): con el trazado apagado no
// hay BLAS, TLAS ni cache en la memoria de video.
class RayTracing {
public:
    // Mascaras de las instancias (las usan los rayos para elegir que ven).
    static constexpr std::uint8_t kMaskScenery = 0x01;  // modelos rigidos
    static constexpr std::uint8_t kMaskTerrain = 0x02;
    static constexpr std::uint8_t kMaskFoliage = 0x04;  // arboles (en el raster se mecen)
    // Rigidos que no proyectan sombra (mandos de VR, el laser): los rayos de
    // sombra no los ven, como los mapas de sombras; la GI y los reflejos si.
    static constexpr std::uint8_t kMaskNoShadow = 0x08;
    // Personajes animados (setSkinnedInstances): un bit propio para poder
    // quitarlos de un tipo de rayo. Los de sombra lo incluyen.
    static constexpr std::uint8_t kMaskCharacter = 0x10;

    struct Instance {
        std::uint32_t model = 0;
        core::Mat4 transform = core::Mat4::identity();
        std::uint8_t mask = kMaskScenery;
    };

    // Un personaje animado con esqueleto: `bones` = sus huesos de este frame
    // (en el espacio del modelo, como el buffer de huesos del raster),
    // `transform` = la matriz del actor. `id`: identidad estable del actor (con
    // la misma, su BLAS se reajusta en vez de reconstruirse). `data`: el modelo
    // (sus vertices de reposo se suben la primera vez).
    struct SkinnedInstance {
        std::uint32_t model = 0;
        std::uint64_t id = 0;
        core::Mat4 transform = core::Mat4::identity();
        const core::Mat4* bones = nullptr;
        std::uint32_t bone_count = 0;
        const asset::ModelData* data = nullptr;
        std::uint8_t mask = kMaskCharacter;
        // Formas de mezcla: su primer vertice ya deformado (morph.comp) en el
        // buffer de setMorphSource; UINT32_MAX = los de reposo del modelo.
        std::uint32_t morph_base = UINT32_MAX;
        // Cada cuantos frames se pone al dia su postura (1 = en todos). Su
        // sitio va al dia siempre: solo espera la forma, y solo los que se ven
        // pequenos.
        std::uint32_t interval = 1;
    };

    // Los personajes de la escena de rayos en el ultimo frame.
    struct SkinnedStats {
        std::uint32_t characters = 0;
        std::uint32_t refreshed = 0;  // deformados y reajustados en ese frame
        std::uint64_t triangles = 0;  // los de los que se pusieron al dia
    };
    [[nodiscard]] SkinnedStats skinnedStats() const;

    // Vertice de la escena de rayos (igual que rt_common.glsl, 32 bytes).
    struct Vertex {
        float px = 0.0f, py = 0.0f, pz = 0.0f;
        float nx = 0.0f, ny = 1.0f, nz = 0.0f;
        float u = 0.0f, v = 0.0f;
    };

    // Material de una malla extra. `base_color` multiplica la textura ya en
    // lineal (como el de los modelos). La textura guarda color sRGB en UNORM
    // (como las de los modelos): -1 = blanca.
    struct ExtraMaterial {
        core::Vec4 base_color{1.0f, 1.0f, 1.0f, 1.0f};
        float roughness = 0.9f;
        bool alpha_masked = false;
        std::int32_t texture = -1;  // indice en ExtraScene::textures
    };
    struct ExtraMesh {
        std::vector<Vertex> vertices;  // en el espacio del objeto
        std::vector<std::uint32_t> indices;
        std::vector<std::uint32_t> triangle_materials;  // por triangulo, indice en `materials`
        std::vector<ExtraMaterial> materials;
        // Sus vertices se pueden reescribir despues (updateExtraVertices).
        bool updatable = false;
        // Un terreno: con sitio para las fotos de su suelo (setGround).
        bool ground = false;
    };
    // Textura de una malla extra: datos propios (RGBA8 con sus mips, el
    // primero el mayor; cuadrada) o una capa de un array de otro pase (se crea
    // una vista 2D UNORM de esa capa; la imagen debe vivir mas que la escena).
    struct ExtraTexture {
        std::uint32_t size = 0;
        std::vector<std::vector<std::uint8_t>> mips;
        vk::Image image{};
        vk::Format format = vk::Format::eUndefined;
        std::uint32_t layer = 0;
        std::uint32_t mip_count = 1;
    };
    // Las fotos del suelo de un terreno, para los reflejos nitidos. Los rayos
    // ven su color horneado (un texel por metro) y con eso una ladera en la
    // chapa de un coche o en un charco es una mancha lisa: encima se pone la
    // foto de la capa que manda en ese sitio (rt_common.glsl, groundPhoto).
    static constexpr std::uint32_t kGroundLayers = 8;
    struct GroundLayer {
        float metres = 0.0f;  // lo que mide la foto en el suelo (0 = capa sin foto)
        core::Vec3 mean{};    // su media (sRGB)
        core::Vec3 tint{1.0f, 1.0f, 1.0f};
        float relief = 0.0f;  // fuerza de su normal map (0 = no trae)
    };
    struct GroundPhotos {
        std::shared_ptr<const void> owner;  // el dueno de las imagenes: siguen vivas mientras las vean los rayos
        vk::Image color{};                  // un array: una foto por capa
        vk::Image normal{};
        vk::Format color_format = vk::Format::eUndefined;
        vk::Format normal_format = vk::Format::eUndefined;
        std::uint32_t color_mips = 1;
        std::uint32_t normal_mips = 1;
        std::array<GroundLayer, kGroundLayers> layers{};
        float size = 0.0f;    // lado del terreno (m): la UV de su malla va de 0 a 1
        float height = 0.0f;  // altura de su origen
    };
    struct ExtraScene {
        std::vector<ExtraMesh> meshes;
        std::vector<ExtraTexture> textures;
    };

    // Lo que leen y escriben los shaders cada frame (set 0).
    struct FrameInputs {
        const VulkanBuffer* camera = nullptr;
        const VulkanBuffer* lights = nullptr;
        vk::ImageView depth;
        vk::ImageView normal;
        vk::ImageView previous_color;
        vk::ImageView gi_output;          // storage, media resolucion
        vk::ImageView reflection_output;  // storage, resolucion completa
        vk::ImageView environment;        // cubo del IBL
        vk::ImageView albedo;             // G-buffer (path tracing)
        vk::ImageView material;           // G-buffer: emision y metalicidad
        vk::ImageView shading;            // G-buffer: modelo de sombreado de Disney
        vk::ImageView path_output;        // storage: la imagen HDR de la escena (o, en tiempo real, la de los reflejos)
        vk::ImageView accumulation;       // storage RGBA32F: suma de caminos
        vk::ImageView shadow_output;      // storage RGBA16F: sombras del sol y de las luces locales
        vk::ImageView cloud_shadow;       // sol que dejan pasar las nubes (path tracing; en General)
        vk::ImageView clouds;             // las nubes de esta vista (cloud_layer.glsl; en General)
        vk::ImageView air;                // volumen del aire (AirVolume, en General; path tracing)
        vk::Sampler air_sampler;
        vk::ImageView plant_shadow;       // sombra del sol de las plantas (TerrainPass; profundidad)
        vk::Sampler plant_shadow_sampler;
        vk::Sampler sampler;              // lineal, bordes fijados
        vk::Sampler environment_sampler;
    };

    // Debe coincidir con el bloque de push constants de rt_common.glsl.
    struct Push {
        core::Mat4 previous_view_projection = core::Mat4::identity();
        core::Vec4 params{};  // x = numero de frame, y = hay frame anterior valido (z, segun el pase)
    };

    // CacheResolve: la cache de radiancia en el mundo (rt_cache_resolve.comp),
    // despues de la GI; se lanza con cacheResolveExtent(). PathTrace: el path
    // tracing (path_trace.comp) a resolucion completa.
    // Shadows: sombras del sol y de las luces locales (rt_shadows.comp) a resolucion completa.
    // GlassReflections: los reflejos del vidrio (rt_reflections.comp con kGlass), con
    // lo que lee de setGlass; params.z = nivel minimo de la imagen de la pantalla.
    enum class Pass : std::uint32_t {
        Gi = 0,
        Reflections = 1,
        CacheResolve = 2,
        PathTrace = 3,
        Shadows = 4,
        GlassReflections = 5,
        // Los del barniz de lo opaco (kCoat), en la misma imagen y antes: los lee la
        // iluminacion, y el vidrio la escribe despues.
        CoatReflections = 6
    };
    static constexpr std::uint32_t kPassCount = 7;
    // Entradas de la cache (debe coincidir con kCacheSize de rt_common.glsl).
    static constexpr std::uint32_t kCacheEntries = 1u << 19;
    static vk::Extent2D cacheResolveExtent() { return vk::Extent2D{1024, kCacheEntries / 1024}; }

    RayTracing();
    ~RayTracing();
    RayTracing(const RayTracing&) = delete;
    RayTracing& operator=(const RayTracing&) = delete;

    void create(const VulkanDevice& device);
    // Sus pipelines, ya: con los de las demas pasadas (PipelineBatch), antes de la primera
    // escena. Sin llamarla los crea build, que es cuando hacen falta seguro.
    void prepare();
    void destroy();

    // Sube la escena: buffers, BLAS, materiales, texturas y los pipelines.
    // Los modelos van con los indices 0..model_slots-1 (model_slots >=
    // models.size(): las filas de mas quedan para los que lleguen despues,
    // addModel); la malla extra i, con el indice modelSlots() + i. No hace
    // falta parar la GPU: la escena anterior la sueltan los frames en vuelo.
    // `used`: los modelos que tienen instancias (vacio = todos); los demas no
    // entran (ni BLAS ni materiales) hasta que se anadan con addModel. Los
    // modelos con la misma geometria (variantes de material) comparten
    // triangulos y BLAS; cada uno con sus materiales.
    void build(const VulkanDevice& device, const std::vector<const asset::ModelData*>& models,
               const std::vector<SkinnedModel>& gpu_models, const VulkanBuffer& irradiance,
               const ExtraScene& extra, const std::vector<bool>& used = {}, std::uint32_t model_slots = 0);
    // Libera la escena (BLAS, TLAS, buffers, texturas, cache) sin parar la
    // GPU (cola de retirada del dispositivo).
    void releaseScene();
    bool sceneBuilt() const;
    std::uint32_t modelCount() const;  // filas de modelos + mallas extra
    std::uint32_t modelSlots() const;  // filas de modelos (las mallas extra van detras)
    // El modelo ya esta en la escena (con su BLAS, la de su grupo o sin
    // triangulos opacos ni recortados).
    bool hasModel(std::uint32_t model) const;
    // Un modelo que no estaba (streaming, variante nueva, sin instancias al
    // construirla) entra solo: sus datos al final de los buffers y su BLAS en
    // el siguiente recordUpdates, sin rehacer la escena ni parar la GPU. Sus
    // instancias cuentan desde el setInstances siguiente. false = no tiene
    // fila (indice >= modelSlots()): hay que reconstruirla entera.
    bool addModel(std::uint32_t index, const asset::ModelData& model, const std::vector<SkinnedModel>& gpu_models);
    // El modelo `index` tiene ya otra geometria (una tela que entra en el hueco
    // de otra, una malla editada): suelta su BLAS y sus datos, y addModel lo
    // mete otra vez en su sitio o en el que quepa, sin rehacer la escena. Los
    // que compartian su geometria se quedan con la de antes. false = todavia no
    // (lo suyo aun no se ha subido): otra vez en el frame siguiente.
    bool forgetModel(std::uint32_t index);

    // --- Texturas de los modelos y el streaming ---
    // La escena es duena de una version de cada imagen (los modelos que salen de la GPU
    // se siguen viendo en los rayos). Cuando un modelo cambia de detalle o vuelve, su
    // hueco pasa a la version nueva y la de antes se suelta: si no, con los rayos
    // encendidos bajar el detalle no liberaba nada y la VRAM se llenaba de versiones que
    // ya no usaba nadie. `before`: las que tenia el modelo (vacio: estaba fuera).
    void updateModelTextures(std::uint32_t model, const std::vector<std::shared_ptr<VulkanTexture>>& before,
                             const std::vector<std::shared_ptr<VulkanTexture>>& now);
    // Lado maximo de las texturas que solo usan ya los rayos (su modelo salio de la GPU):
    // las mayores se achican en la GPU en recordUpdates, unas pocas por frame. 0 = nunca.
    void setIdleTextureSize(std::uint32_t pixels);
    struct TextureUse {
        std::uint32_t count = 0;       // imagenes de modelos en la escena
        std::uint32_t only_rays = 0;   // las que solo usan los rayos
        std::uint64_t only_rays_bytes = 0;
        std::uint32_t reduced = 0;     // achicadas desde que se construyo
    };
    TextureUse textureUse() const;

    // Nuevos vertices de una malla extra `updatable` (la misma cantidad) y
    // nuevos mips de una textura propia (el mismo tamano): se suben y se rehace
    // su BLAS en el siguiente recordUpdates. `rebuild`: es otra superficie (otro
    // trozo de terreno en el mismo hueco), su BLAS se construye entera.
    void updateExtraVertices(std::uint32_t extra_index, std::vector<Vertex> vertices, bool rebuild = false);
    void updateExtraTexture(std::uint32_t texture_index, std::vector<std::vector<std::uint8_t>> mips);
    // Las fotos del suelo de una malla extra con `ground` (o sus tintes, si ya
    // las tiene). Sin parar la GPU: cada set las ve en su siguiente uso.
    void setGround(std::uint32_t extra_index, const GroundPhotos& photos);
    // Una malla extra `updatable` mas (un solo material opaco, con su textura
    // propia) sin rehacer la escena: sus datos al final de los buffers y su
    // BLAS en el siguiente recordUpdates, como addModel. Devuelve su indice (y
    // el de su textura) o -1 si no queda sitio: hay que rehacerla entera.
    std::int32_t addExtra(ExtraMesh mesh, const ExtraTexture& texture, std::uint32_t& texture_index);

    // Instancias estaticas (los arboles cercanos): solo cuando cambian. Van
    // delante de las dinamicas en el buffer de instancias y no se vuelven a
    // convertir, comparar ni copiar cada frame. Se olvidan al rehacer o
    // soltar la escena (hay que volver a darlas).
    void setStaticInstances(const std::vector<Instance>& instances);
    // Personajes animados de este frame (antes de setInstances), ya ordenados
    // por prioridad (los mas cercanos primero): entran como mucho 32. Cada uno
    // con su BLAS deformada en la GPU (rt_skin.comp), reajustada cada frame.
    // `in_tlas[i]` = 1 si el i-esimo esta en la TLAS de este frame (su modelo
    // ya esta en la escena y le toco hueco).
    void setSkinnedInstances(const std::vector<SkinnedInstance>& instances, std::vector<std::uint8_t>& in_tlas);
    // El buffer de vertices por instancia de las formas de mezcla de este
    // frame (VulkanRendererMorph.cpp; ya escrito antes de recordUpdates): los
    // personajes con SkinnedInstance::morph_base parten de ahi. Nulo = ninguno.
    void setMorphSource(vk::Buffer buffer);
    // Instancias dinamicas de este frame (actores rigidos, terrenos). Solo
    // para la CPU: se escribe en el buffer de instancias solo lo que cambio;
    // si solo se movieron, la TLAS se reajusta (MODE_UPDATE) en vez de
    // reconstruirse. Si no caben, la TLAS crece (sin esperar a la GPU: la
    // vieja la sueltan los frames en vuelo).
    void setInstances(const VulkanDevice& device, const std::vector<Instance>& instances);
    // Una instancia de `model` entra en la TLAS (tiene BLAS ya construida, la
    // suya o la de su grupo): lo que setInstances no salta.
    bool instanceReady(std::uint32_t model) const;
    // Material `material` de `model` editado en vivo (color, metal/rugosidad,
    // emision, tiling): se sube en el siguiente recordUpdates. false = cambio
    // el recorte por alfa (va en otra geometria de la BLAS): hay que rehacer
    // la escena.
    bool updateMaterial(std::uint32_t model, std::uint32_t material, const SkinnedModel& gpu);

    // Al principio del command buffer del frame (antes de cualquier pase de
    // rayos): subidas pendientes, BLAS nuevas (addModel) y rehechas, el set de
    // la escena de este hueco y la TLAS si cambio.
    // `mark` (si lo hay) recibe el nombre de cada parte al acabarla: el
    // desglose de la GPU las enseña por separado.
    void recordUpdates(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index,
                       const std::function<void(const char*)>& mark = {});

    // Solo el volumen del aire (enlace 15), en todos los frames: se crea y se rehace por
    // su cuenta, despues de updateFrameSet. Con la GPU parada.
    void setAirVolume(const VulkanDevice& device, vk::Sampler sampler, vk::ImageView air);
    // La sombra de las plantas de los sets de un frame que ya acabo (la imagen
    // se hace al aparecer las primeras plantas).
    void setPlantShadow(const VulkanDevice& device, std::uint32_t frame_index, vk::Sampler sampler, vk::ImageView map);
    void updateFrameSet(const VulkanDevice& device, std::uint32_t frame_index,
                        const FrameInputs& inputs);
    // Lo suyo del pase GlassReflections, en todos los frames y despues de
    // updateFrameSet (que lo pisa). Con la GPU parada.
    struct GlassInputs {
        vk::ImageView surface;  // la luna de delante: normal y rugosidad (glass_surface.frag)
        vk::ImageView depth;    // su profundidad
        vk::ImageView scene;    // la imagen de este frame sin el vidrio, con mips
        vk::ImageView output;   // storage RGBA16F
        vk::Sampler sampler;
        vk::Sampler scene_sampler;
    };
    void setGlass(const VulkanDevice& device, const GlassInputs& inputs);
    // Ocupacion de los voxeles (VoxelOccupancy: etiquetas y celdas) que ven
    // todos los rayos (set 0, bindings 11 y 12). Nulos = sin bloques. Los sets
    // de cada frame se reescriben en su siguiente recordUpdates.
    void setVoxelGrid(vk::Buffer info, vk::Buffer cells);

    // Todo listo para trazar este frame (escena subida y TLAS construida o
    // por construir en recordUpdates).
    bool ready() const;
    // El path tracing va por el pipeline de rayos con Shader Execution
    // Reordering (path_trace.rgen) en vez del compute: sus barreras deben
    // incluir la etapa de ray tracing.
    bool serActive() const;

    // Vacia la cache de radiancia en la siguiente resolucion (el origen
    // flotante se movio: sus celdas estan en las coordenadas viejas).
    void resetCache();

    // Sondas dinamicas (rt_probes.comp): actualiza `probe_count` sondas de
    // los volumenes horneados. Set 2 = el del renderizador (sondas + volumenes);
    // push.params: x = frame, y = primera sonda, z = cuantas, w = histeresis.
    void recordProbeUpdate(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index,
                           vk::DescriptorSetLayout probe_layout, vk::DescriptorSet probe_set, const Push& push,
                           std::uint32_t probe_count);

    void record(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index, Pass pass,
                vk::Extent2D extent, const Push& push) const;

private:
    struct Resources;
    std::unique_ptr<Resources> resources_;
};

}  // namespace cramion::gfx

#endif  // CRAMION_VK_RAY_TRACING_H
