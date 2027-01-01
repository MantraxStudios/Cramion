#ifndef CRAMION_VK_WATER_PASS_H
#define CRAMION_VK_WATER_PASS_H

// Agua (oceano, lagos y rios), dibujada tras la iluminacion y el vidrio sobre
// la imagen HDR, con la copia de la escena sin agua (refraccion), la
// profundidad (grosor del agua: color, espuma de orilla, causticas) y los
// reflejos en pantalla con el entorno de respaldo.
//
// Oceano: oleaje FFT (water_fft.comp) en 4 cascadas de 128 x 128 con el
// espectro que calcula CramionCore (water::oceanSpectrum, el mismo que usa la
// flotacion); mipmaps para verlo sin parpadeo a cualquier distancia. Malla:
// anillos concentricos centrados en la camara (clipmap, como Crest), cada uno
// con el doble de separacion, que se funden con el siguiente en su borde
// (sin grietas) y una falda hasta el horizonte. Los lagos usan la misma malla,
// recogida en el borde de su rectangulo.
// Lagos y rios: Gerstner en el vertice (water::sampleWater) y el rizado de las
// cascadas finas del FFT; en el rio, la corriente en dos fases (flow map).
//
// Lo que rodea al agua cerca de la camara (el fondo y lo solido, las ondas de
// lo que se mueve, la espuma) lo lleva WaterField: las olas se achican con la
// hondura y mueren en la orilla, y nada atraviesa lo solido.
//
// Bajo el agua (water_under.frag): absorcion y luz dispersada, causticas,
// rayos de sol con la sombra y particulas; la superficie vista desde abajo con
// la ventana de Snell (water.frag). Con la camara a ras, cada pixel sabe si
// mira por encima o por debajo (lensAbove) y la linea la dibuja
// water_line.frag.

#include "CramionFX/core/Math.h"
#include "CramionFX/vk/ComputePass.h"
#include "CramionFX/vk/TextureFiltering.h"
#include "CramionFX/vk/VulkanBuffer.h"
#include "CramionFX/vk/VulkanCommon.h"
#include "CramionFX/vk/WaterField.h"
#include "CramionFX/vk/WaterSight.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace cramion::gfx {

class VulkanDevice;
class VoxelPass;
class TransparentFog;

inline constexpr std::uint32_t kMaxWaterBodies = 16;

// Un cuerpo de agua para el shader (std140, igual que water_common.glsl).
struct GpuWaterBody {
    core::Vec4 origin{};         // xyz origen, w = giro en Y (rad)
    // xy = medio tamano (lago) o los metros que se pisa con otro tramo en cada punta (rio), z = tipo (0 oceano, 1 lago,
    // 2 rio, 3 bloques), w = largo del rio (m)
    core::Vec4 extent{};
    core::Vec4 shallow{};        // rgb dispersion, w = transparencia (m)
    core::Vec4 deep{};           // rgb color profundo, w = espuma
    core::Vec4 waves{};          // altura, longitud, velocidad, crestas
    core::Vec4 wind{};           // viento (rad), dispersion (rad), corriente (m/s), ondulacion fina
    core::Vec4 look{};           // rugosidad, refraccion, causticas, espuma de orilla (m)
    core::Vec4 extra{};          // olas de playa, luz en las crestas, superficie en la camara (rio), -
    core::Vec4 under{};          // rayos de sol, particulas, -, espuma de contacto
};
static_assert(sizeof(GpuWaterBody) == 144, "GpuWaterBody debe coincidir con water_common.glsl");

struct WaterVertex {
    float position[3];  // oceano: celda de la rejilla; lago: 0..1; rio: el mundo
    float uv[2];        // rio: (a traves 0..1, a lo largo en m)
    float flow[2];      // rio: direccion de la corriente (xz) por el ancho del rio (m)
    float slope = 0.0f; // rio: desnivel (m por m): rapidos
    float foam[2] = {0.0f, 0.0f};  // rio: agua blanca (0..1) y hacia que orilla empuja la curva (-1..1)
};

struct WaterBodyDesc {
    GpuWaterBody params{};
    // Rio: su cinta (nula en oceano/lago). Se vuelve a subir si cambia la
    // version. Compartida (RenderSync la guarda): no se copia cada frame.
    std::shared_ptr<const std::vector<WaterVertex>> vertices;
    std::shared_ptr<const std::vector<std::uint32_t>> indices;
    std::uint64_t mesh_version = 0;
    // Capas de render (RM2-capas; bit i = capa i): las vistas con alguna en su
    // culling mask lo dibujan. Por defecto la 0.
    std::uint32_t render_layers = 1u;
};

// Espectro del oceano FFT (water::OceanSpectrum de CramionCore).
inline constexpr std::uint32_t kOceanCascades = 4;
inline constexpr std::uint32_t kOceanResolution = 128;
struct WaterSpectrumDesc {
    const std::vector<float>* modes = nullptr;  // 4 x 128 x 128 x 8 floats
    std::uint64_t key = 0;
    core::Vec4 sizes{};           // lado de cada cascada (m)
    core::Vec4 slope_variance{};  // por cascada
    float choppiness = 1.0f;
    float significant_height = 0.0f;
    float foam = 1.0f;              // cantidad de espuma de las crestas
    float foam_persistence = 4.0f;  // s
    float period = 256.0f;          // las frecuencias se repiten cada `period` s
};

class WaterPass {
public:
    void create(const VulkanDevice& device, const vk::raii::DescriptorSetLayout& frame_layout,
                const vk::raii::DescriptorSetLayout& scene_layout, vk::Format color_format, vk::Format depth_format,
                std::uint32_t frames_in_flight);
    void destroy();
    // Anisotropico de los mapas del oceano (el sesgo de los mips no: el
    // desplazamiento se lee en el vertex shader y cambiaria las olas). Rehace
    // el sampler y los sets. Con la GPU parada; antes de create solo lo guarda.
    void setTextureFiltering(const TextureFiltering& filtering);

    // `underwater` = cuerpo en el que esta la camara (-1 = ninguno): se tine
    // lo que se ve bajo su superficie.
    void setBodies(const std::vector<WaterBodyDesc>& bodies, float time, int underwater = -1);
    // Espectro del oceano (o el de una brisa si no hay oceano: el rizado de
    // lagos y rios). Solo se vuelve a subir si cambia `key`.
    void setSpectrum(const WaterSpectrumDesc& spectrum);
    // El agua de alrededor de la camara: su nivel, el suelo, lo que la mueve y
    // las olas de orilla (WaterField.h). WaterFieldDesc::body puede ser
    // kVoxelWaterBody (la de bloques).
    static constexpr int kVoxelWaterBody = 1000;
    void setField(WaterFieldDesc desc) { field_desc_ = std::move(desc); field_new_ = true; }
    WaterField& field() { return field_; }
    // La camara de la vista que se va a grabar (antes de prepare). `main` = la
    // principal: las demas vistas usan el mapa y las ondas tal como estan.
    void setCamera(const core::Vec3& position, const core::Vec3& forward, const core::Mat4& view_projection, bool main) {
        camera_ = position;
        camera_forward_ = forward;
        view_projection_ = view_projection;
        main_view_ = main;
    }
    // Agua de bloques (mundos de voxeles): sus caras las guarda el VoxelPass
    // (setWaterSection) y se dibujan aqui con water_voxel.vert y el mismo
    // water.frag, como un cuerpo mas de tipo 3 (look; extra.z = superficie
    // en la camara, extra.w = luz del cielo en la camara). camera_inside: la
    // camara esta en un bloque de agua (bajo el agua con este cuerpo).
    void setVoxelSource(const VoxelPass* voxels) { voxels_ = voxels; }
    // El color y la normal de lo opaco (G-buffer): el fondo se alumbra con la luz que le llega dentro del agua. Al
    // crear las imagenes y al cambiar su tamano; en el modo compatible no se usan.
    void setSurface(const vk::DescriptorImageInfo& albedo, const vk::DescriptorImageInfo& normal) {
        surface_ = {albedo, normal};
        writeSurface();
    }
    void setVoxelWater(const GpuWaterBody& look, bool enabled, bool camera_inside) {
        voxel_look_ = look;
        voxel_enabled_ = enabled;
        voxel_inside_ = camera_inside;
    }
    // Su pase lleva una segunda salida: el movimiento del agua en pantalla, sobre el del G-buffer (GBuffer::velocity).
    bool writesMotion() const { return own_motion_; }
    bool empty() const { return bodies_.empty() && !voxelWaterActive(); }
    // La superficie del agua que envuelve a la camara o que tiene a ras (prepare); -1e9 = ninguna.
    float surfaceAround() const { return camera_body_ >= 0 && camera_lens_.z < 100.0f ? camera_.y - camera_lens_.z : -1.0e9f; }
    // El color del agua principal (el mar o, sin el, la primera): lo hondo y lo somero, con su claridad en w.
    bool look(core::Vec4& deep, core::Vec4& shallow) const {
        const GpuWaterBody* found = nullptr;
        for (const auto& body : bodies_) {
            if (found == nullptr || (body.params.extent.z < 0.5f && found->extent.z >= 0.5f)) found = &body.params;
        }
        if (found == nullptr) return false;
        deep = found->deep;
        shallow = found->shallow;
        return true;
    }
    // Metros de `position` bajo la superficie del agua en que esta la camara (setBodies); <= 0 = fuera.
    float depthOf(const core::Vec3& position) const {
        if (voxel_enabled_ && voxel_inside_) return std::max(voxel_look_.extra.z - position.y, 0.2f);
        return underwater_ >= 0 ? bodies_[static_cast<std::size_t>(underwater_)].params.extra.z - position.y : 0.0f;
    }
    // Lo que el agua tapa de la lluvia (gbuffer_surface.glsl): [0] = nivel del mar (-1e9 = no hay); detras, los
    // lagos mas cercanos a `position`, de dos en dos: centro y giro (w), medio tamano y nivel (z); w = 1 si vale.
    void covered(const core::Vec3& position, core::Vec4* out, std::size_t lakes) const;
    // Lo que llueve (0..1): las gotas pican el agua.
    void setRain(float amount) { rain_ = amount; }
    // Calidad Baja (iluminacion ligera): el reflejo en pantalla del agua con
    // 12 pasos y 3 de afinado en vez de 32 y 6 (water.frag, ocean.w).
    void setLowQuality(bool low) { low_quality_ = low; }
    // Movil en Baja: sin reflejos por pantalla (water.frag: solo el cielo/entorno).
    void setLowestQuality(bool lowest) { lowest_quality_ = lowest; }

    // Nadie ve el agua desde hace un par de cuadros (WaterSight::hidden): el
    // oleaje, solo de vez en cuando. Antes de prepare().
    void setUnseen(bool unseen) { unseen_ = unseen; }
    // Donde puede haber agua a la vista, para WaterSight. false = no se puede
    // saber asi (la camara esta dentro o a ras, agua de bloques): se dibuja y ya.
    // Despues de prepare().
    // `pixel` = lo que mide un pixel a un metro; `flat` = los metros que mide sin
    // perspectiva (0 con ella).
    bool sightPlaces(std::uint32_t view_layers, float pixel, float flat, WaterSight::Places& out) const;

    // Cada frame (sus buffers ya no los usa la GPU): parametros y mallas.
    void prepare(std::uint32_t frame);
    // Fuera de cualquier pase de dibujo, antes del agua: el oleaje FFT de este
    // frame (computo + mipmaps).
    void recordSimulation(const vk::raii::CommandBuffer& cmd, std::uint32_t frame);
    // Dentro de un pase de dibujo sobre la imagen HDR con la profundidad de
    // solo lectura. `frame_set` = set 0 (camara), `scene_set` = set 2 (luces,
    // sombras, profundidad, copia de la escena, entorno).
    // Culling mask de la vista y capas del agua de los bloques (RM2-capas):
    // record() salta los cuerpos (y el agua de bloques) que esa vista no ve.
    void setViewLayers(std::uint32_t view, std::uint32_t voxel_layers) {
        view_layers_ = view;
        voxel_layers_ = voxel_layers;
    }
    // `own_depth`: antes de nada, la profundidad de la escena a la suya (si no,
    // ya trae la copia).
    void record(const vk::raii::CommandBuffer& cmd, std::uint32_t frame, const vk::raii::DescriptorSet& frame_set,
                const vk::raii::DescriptorSet& scene_set, bool own_depth = false);
    // Lo que el agua acaba de mojar (la roca, el muro o la arena por donde llega
    // la ola): mas oscuro y mas liso. Entre la geometria y la iluminacion, sobre
    // el color y la normal del G-buffer (multiplica), con la profundidad legible.
    bool wetAvailable() const { return *wet_pipeline_ && wet_ready_ && !lowest_quality_; }
    void recordWet(const vk::raii::CommandBuffer& cmd, std::uint32_t frame, const vk::raii::DescriptorSet& frame_set,
                   const vk::raii::DescriptorSet& scene_set);

private:
    // Un tramo de rio (unos 50 m): sus indices y la caja donde cabe con sus olas. Solo se dibujan los que entran en la vista:
    // un mundo con 30 km de rios leia 11 MB de malla en cada frame sin que se viera ninguno.
    struct Stretch {
        std::uint32_t first = 0;
        std::uint32_t count = 0;
        core::Vec3 center{};
        core::Vec3 half{};
    };
    struct Mesh {
        VulkanBuffer vertices;
        VulkanBuffer indices;
        std::uint32_t index_count = 0;
        std::uint64_t version = 0;
        std::vector<Stretch> stretches;
    };
    struct Garbage {
        Mesh mesh;
        std::uint32_t frames_left = 0;
    };
    // Imagen array con mipmaps (desplazamiento / derivadas del oceano).
    struct OceanImage {
        vk::raii::DeviceMemory memory{nullptr};
        vk::raii::Image image{nullptr};
        vk::raii::ImageView sampled{nullptr};  // todos los mipmaps
        vk::raii::ImageView storage{nullptr};  // mip 0 (computo)
    };
    void createMeshes(const VulkanDevice& device);
    void createOcean(const VulkanDevice& device);
    static void createOceanImage(const VulkanDevice& device, OceanImage& image, vk::Format format,
                                 std::uint32_t layers, std::uint32_t mips, vk::ImageUsageFlags usage);
    static void upload(const VulkanDevice& device, Mesh& mesh, const std::vector<WaterVertex>& vertices,
                       const std::vector<std::uint32_t>& indices);
    static std::vector<Stretch> riverStretches(const std::vector<WaterVertex>& vertices, const std::vector<std::uint32_t>& indices, float waves);

    bool voxelWaterActive() const;
    // Indice del cuerpo del agua de bloques (despues de los de la escena), o -1.
    int voxelBodyIndex() const;
    // El agua cuyo volumen envuelve a la camara o la tiene a ras (-1 = ninguna).
    int cameraBody(core::Vec4& lens) const;
    // Niveles de malla que hacen falta para cubrir un lago desde la camara.
    std::uint32_t lakeLevels(const GpuWaterBody& lake) const;
    void writeFieldImages();
    void writeSurface();
    std::array<vk::DescriptorImageInfo, 2> surface_{};

    const VulkanDevice* device_ = nullptr;
    std::uint32_t frames_ = 0;
    const VoxelPass* voxels_ = nullptr;
    GpuWaterBody voxel_look_{};
    bool voxel_enabled_ = false;
    bool voxel_inside_ = false;
    vk::raii::Pipeline voxel_pipeline_{nullptr};
    // Oclusion del oceano: una consulta por frame en vuelo alrededor de su
    // dibujo. Sin ningun pixel visible dos frames seguidos (detras de murallas
    // o del terreno) no se simula su FFT: se sigue dibujando (barato) para
    // saber cuando vuelve a verse, y sus olas siguen del mismo instante.
    vk::raii::QueryPool ocean_queries_{nullptr};
    std::vector<std::uint8_t> ocean_query_armed_;    // reseteada en recordSimulation, para record()
    std::vector<std::uint8_t> ocean_query_pending_;  // con resultado por leer
    std::uint32_t ocean_hidden_frames_ = 0;
    std::uint32_t ocean_query_frame_ = 0;
    vk::raii::DescriptorSetLayout set_layout_{nullptr};
    vk::raii::PipelineLayout layout_{nullptr};
    vk::raii::Pipeline pipeline_{nullptr};
    vk::raii::Pipeline underwater_pipeline_{nullptr};
    vk::raii::Pipeline line_pipeline_{nullptr};  // el menisco (water_line.frag)
    vk::raii::Pipeline depth_pipeline_{nullptr};  // la profundidad de la escena a la suya (water_depth.frag)
    vk::raii::Pipeline wet_pipeline_{nullptr};   // lo mojado (water_wet.frag): rocas y muros ...
    vk::raii::Pipeline wet_beach_pipeline_{nullptr};  // ... y la arena de la playa
    bool wet_ready_ = false;                     // hay agua cerca, con su mapa del fondo
    vk::raii::Pipeline spray_pipeline_{nullptr};  // gotas y neblina de las olas que rompen
    bool surf_ = false;                          // hay playa con olas de orilla a la vista ...
    int surf_body_ = -1;                         // ... y son de esta agua
    float coast_ = 0.0f;                         // m a la mas cercana de las que se ven (WaterField::coastInView)
    float other_coast_ = 0.0f;                   // ... y lo mismo en otra vista, que tambien usa la lamina de la arena ...
    int other_coast_frames_ = 0;                 // ... mientras se siga dibujando
    int underwater_ = -1;
    int camera_body_ = -1;       // cameraBody de la vista preparada
    core::Vec4 camera_lens_{};
    vk::raii::DescriptorPool pool_{nullptr};
    std::vector<vk::raii::DescriptorSet> sets_;
    std::vector<VulkanBuffer> uniforms_;
    WaterField field_;
    WaterFieldDesc field_desc_;
    bool field_new_ = false;
    core::Vec3 camera_{};
    core::Vec3 camera_forward_{0.0f, 0.0f, -1.0f};
    core::Mat4 view_projection_{};
    bool main_view_ = true;

    // --- Oceano FFT ---
    ComputePass fft_pass_;
    vk::raii::DescriptorPool fft_pool_{nullptr};
    std::vector<vk::raii::DescriptorSet> fft_sets_;  // por frame en vuelo
    std::vector<VulkanBuffer> spectrum_buffers_;     // por frame en vuelo
    std::vector<std::uint64_t> spectrum_uploaded_;   // clave subida a cada uno
    std::vector<float> spectrum_modes_;
    WaterSpectrumDesc spectrum_{};
    OceanImage fft_image_;       // rgba32f, 2 capas por cascada
    OceanImage displacement_;    // rgba16f, mipmaps
    OceanImage derivatives_;     // rgba16f, mipmaps
    vk::raii::Sampler ocean_sampler_{nullptr};
    TextureFiltering filtering_{};
    void createOceanSampler(const VulkanDevice& device);
    std::uint32_t ocean_mips_ = 1;
    bool ocean_ready_ = false;   // las imagenes ya tienen un frame (la espuma sigue)
    bool unseen_ = false;        // setUnseen
    bool quiet_ = false;         // ... y el oleaje va a tirones: sin vectores de movimiento
    float last_simulated_ = -1.0f;

    Mesh ocean_full_;  // nivel 0 del clipmap (oceano y lagos)
    Mesh ocean_ring_;  // niveles 1.. (la misma rejilla con un hueco)
    std::array<Mesh, kMaxWaterBodies> rivers_;
    std::vector<Garbage> garbage_;

    std::vector<WaterBodyDesc> bodies_;
    std::uint32_t view_layers_ = 0xFFFFFFFFu;  // setViewLayers (RM2-capas)
    std::uint32_t voxel_layers_ = 1u;
    float time_ = 0.0f;
    float time_before_ = -1.0f;  // el de la vista principal en el cuadro anterior ...
    float time_step_ = 0.0f;     // ... y lo que ha pasado
    bool own_motion_ = false;    // writesMotion
    bool low_quality_ = false;
    bool lowest_quality_ = false;
    float rain_ = 0.0f;

public:
    // Cramion 3.0 (v3-transparentes): la niebla de lo transparente, el set de
    // TransparentFog (el ultimo del layout; TransparentFog::createSetLayout).
    // El renderizador la pone al crear la pasada: sin ella el set no se enlaza.
    void setFog(const TransparentFog* fog) { fog_ = fog; }

private:
    const TransparentFog* fog_ = nullptr;
    vk::raii::DescriptorSetLayout fog_layout_{nullptr};
};

}  // namespace cramion::gfx

#endif  // CRAMION_VK_WATER_PASS_H
