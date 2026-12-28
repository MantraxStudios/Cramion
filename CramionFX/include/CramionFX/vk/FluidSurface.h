#ifndef CRAMION_VK_FLUID_SURFACE_H
#define CRAMION_VK_FLUID_SURFACE_H

// Superficie realista de los liquidos (la usa FluidPass; no existe en el modo
// compatible, que sigue con la de esferas suavizadas en pantalla).
//
// Una vez por frame, en computo (recordBuild), de las particulas salen:
//   - un volumen 3D de densidad (un voxel por separacion) con el aire atrapado,
//     la mezcla de liquidos, la velocidad y cuanto liquido hay desde cada punto
//     hasta el sol y hasta el cielo;
//   - una elipse por particula cerca de la superficie: tangente a la
//     isosuperficie del volumen donde hay cuerpo, o con la forma de sus vecinas
//     en laminas, hilos y gotas (Yu y Turk 2013).
// Por vista:
//   - recordWet: lo mojado, sobre el G-buffer;
//   - recordLight + recordLightScene: el sol a traves del liquido (sombra
//     coloreada y causticas) sobre la escena ya iluminada;
//   - recordSplats: la cara de delante (rayo contra elipse) y su promedio por
//     pixel, sin desenfocar la imagen;
//   - recordShade: refleja y refracta de verdad, siguiendo el rayo por el
//     volumen y por la escena, y escribe su vector de movimiento.

#include "CramionFX/core/Math.h"
#include "CramionFX/vk/FluidTypes.h"
#include "CramionFX/vk/VulkanBuffer.h"
#include "CramionFX/vk/VulkanCommon.h"
#include "CramionFX/vk/VulkanImage.h"

#include <array>
#include <cstdint>
#include <vector>

namespace cramion::gfx {

class VulkanDevice;

// Lo que presta la simulacion (FluidPass): sus buffers y su rejilla.
struct FluidParticleBuffers {
    vk::Buffer positions{};   // vec4: xyz, w material
    vk::Buffer velocities{};  // vec4: xyz, w edad
    vk::Buffer infos{};       // vec4: vida, densidad, aire, azar + temperatura
    vk::Buffer cell_start{};
    vk::Buffer cell_count{};
    vk::Buffer state{};       // [0..2] dispatch indirecto por particulas, [3] vivas
    std::uint32_t capacity = 0;
    bool operator==(const FluidParticleBuffers&) const = default;
};

class FluidSurface {
public:
    // Lados del volumen para un dominio: un voxel por separacion si cabe en
    // `budget` voxeles; si no, menos (y entonces el volumen sigue al liquido).
    // `whole` = cubre el dominio entero.
    static std::array<std::int32_t, 3> volumeSize(const core::Vec3& domain, float spacing, std::uint32_t budget, bool& whole);
    // Celdas (y su lado, en `cell`) donde se apunta lo mojado.
    static std::array<std::int32_t, 3> wetSize(const core::Vec3& domain, float spacing, float& cell);

    void create(const VulkanDevice& device, const vk::raii::DescriptorSetLayout& scene_layout, vk::Format color_format,
                vk::Format velocity_format, std::uint32_t frames_in_flight);
    void destroy();
    bool ready() const { return device_ != nullptr; }
    // Todo seco (al borrar el liquido).
    void clear() { wet_fresh_ = true; }

    // Buffers de las particulas (cambian con la capacidad y la rejilla).
    void setParticles(const FluidParticleBuffers& buffers);

    struct Frame {
        const FluidSimSettings* sim = nullptr;
        const FluidRenderSettings* look = nullptr;
        const std::array<FluidMaterial, kFluidMaterialCount>* materials = nullptr;
        std::array<std::int32_t, 3> grid{1, 1, 1};
        std::uint32_t used_materials = 1;  // bits
        float time = 0.0f;                 // s simulados
        float ahead = 0.0f;                // s aun sin simular (las particulas se adelantan)
        float motion_seconds = 0.0f;       // s que avanzo el liquido en este frame
        core::Vec3 toward_sun{0.0f, 1.0f, 0.0f};
    };
    // Antes de grabar nada de la vista: recursos, descriptores y parametros.
    void begin(std::uint32_t frame, const Frame& data, const FluidView& view);
    // Volumen y elipses (fuera de cualquier render pass; una vez por frame).
    void recordBuild(const vk::raii::CommandBuffer& cmd, std::uint32_t frame);
    // Lo mojado: con el renderizado abierto sobre el color y la normal del
    // G-buffer (multiplica) y la profundidad de solo lectura.
    void recordWet(const vk::raii::CommandBuffer& cmd, std::uint32_t frame, vk::DescriptorSet scene_set) const;
    // El sol a traves del liquido: el mapa de causticas (fuera de cualquier
    // render pass) y su efecto sobre la imagen HDR (con ella abierta).
    void recordLight(const vk::raii::CommandBuffer& cmd, std::uint32_t frame);
    void recordLightScene(const vk::raii::CommandBuffer& cmd, std::uint32_t frame, vk::DescriptorSet scene_set) const;
    // Cara de delante y su promedio (fuera de cualquier render pass).
    void recordSplats(const vk::raii::CommandBuffer& cmd, std::uint32_t frame);
    // Sombreado: con el renderizado abierto sobre la imagen HDR y la de
    // velocidades. `fog_set`: la niebla de lo transparente (TransparentFog).
    void recordShade(const vk::raii::CommandBuffer& cmd, std::uint32_t frame, vk::DescriptorSet scene_set,
                     vk::DescriptorSet fog_set) const;

    std::uint64_t memoryBytes() const { return memory_bytes_; }

private:
    // Imagen 3D (siempre en General: la escribe el computo y la leen todos).
    struct Volume {
        vk::raii::DeviceMemory memory{nullptr};
        vk::raii::Image image{nullptr};
        vk::raii::ImageView view{nullptr};
        void reset() {
            view = nullptr;
            image = nullptr;
            memory = nullptr;
        }
    };
    enum VolumeIndex : std::size_t { kRaw = 0, kField, kAbsorb, kCloudy, kMotion, kVolumes };

    void createPipelines(const vk::raii::DescriptorSetLayout& scene_layout, vk::Format color_format, vk::Format velocity_format);
    void createVolume(Volume& volume, vk::Extent3D size, vk::Format format, const char* name) const;
    void ensureVolumes(const Frame& data);
    void ensureTargets(vk::Extent2D extent);
    void updateMemory();
    void writeSet(std::uint32_t frame, const FluidView& view);
    void writeFrame(std::uint32_t frame, const Frame& data, const FluidView& view);
    bool drawable() const { return ready() && volume_size_[0] > 0 && !volumes_fresh_ && targets_ready_; }

    const VulkanDevice* device_ = nullptr;
    std::uint32_t frames_ = 2;
    FluidParticleBuffers particles_{};
    std::uint64_t memory_bytes_ = 0;

    vk::raii::DescriptorSetLayout set_layout_{nullptr};
    vk::raii::DescriptorPool pool_{nullptr};
    std::vector<vk::raii::DescriptorSet> sets_;
    // Lo que tiene escrito cada set: se rehace si cambia lo de fuera o lo propio.
    struct Bound {
        FluidView::Scene scene;
        std::uint64_t version = 0;
    };
    std::vector<Bound> bound_;
    std::uint64_t version_ = 1;
    std::vector<VulkanBuffer> params_;  // FrameGpu, por frame
    vk::raii::Sampler volume_sampler_{nullptr};
    vk::raii::Sampler point_sampler_{nullptr};
    vk::raii::Sampler linear_sampler_{nullptr};

    vk::raii::PipelineLayout compute_layout_{nullptr};
    vk::raii::PipelineLayout splat_layout_{nullptr};
    vk::raii::PipelineLayout scene_layout_{nullptr};
    vk::raii::PipelineLayout shade_layout_{nullptr};
    vk::raii::Pipeline surface_pipeline_{nullptr};
    vk::raii::Pipeline volume_pipeline_{nullptr};
    vk::raii::Pipeline light_pipeline_{nullptr};
    vk::raii::Pipeline scene_depth_pipeline_{nullptr};
    vk::raii::Pipeline front_pipeline_{nullptr};
    vk::raii::Pipeline front_drops_pipeline_{nullptr};
    vk::raii::Pipeline blend_drops_pipeline_{nullptr};
    vk::raii::Pipeline blend_pipeline_{nullptr};
    vk::raii::Pipeline light_front_pipeline_{nullptr};
    vk::raii::Pipeline caustic_pipeline_{nullptr};
    vk::raii::Pipeline light_scene_pipeline_{nullptr};
    vk::raii::Pipeline wet_pipeline_{nullptr};
    vk::raii::Pipeline shade_pipeline_{nullptr};

    VulkanBuffer window_;   // FluidWindow
    VulkanBuffer slopes_;   // vec4 por particula
    VulkanBuffer shapes_;   // 5 vec4 por elipse
    VulkanBuffer sums_;     // 8 uint por voxel
    VulkanBuffer wet_;      // uint por celda del dominio: cuando se mojo
    VulkanBuffer rays_;     // 2 vec4 por rayo de sol
    std::array<Volume, kVolumes> volumes_{};
    std::array<std::int32_t, 3> volume_size_{0, 0, 0};
    std::array<std::int32_t, 3> wet_size_{0, 0, 0};
    float wet_cell_ = 1.0f;
    bool volume_whole_ = false;
    bool volumes_fresh_ = false;  // recien creados: sin layout y sin limpiar
    bool wet_fresh_ = false;
    std::uint32_t capacity_ = 0;

    // Vista del sol.
    VulkanImage light_depth_;
    std::array<VulkanImage, 2> light_front_{};  // RGBA16F: normal y forma
    VulkanImage caustics_;                      // RGBA16F: luz del sol que llega (1 = sin liquido)
    bool sun_lit_ = false;                      // este frame hay sol y mapa de sombras

    // Por vista.
    VulkanImage front_;                   // D32: la cara de delante (con la escena donde no hay)
    VulkanImage material_;                // R8UI: liquido + 1
    std::array<VulkanImage, 3> blend_{};  // RGBA16F: normal, forma, movimiento (sumas ponderadas)
    vk::Extent2D extent_{};
    float spacing_ = 0.08f;
    bool targets_ready_ = false;
};

}  // namespace cramion::gfx

#endif  // CRAMION_VK_FLUID_SURFACE_H
