#ifndef CRAMION_VK_AIR_VOLUME_H
#define CRAMION_VK_AIR_VOLUME_H

#include "CramionFX/core/Math.h"
#include "CramionFX/vk/ComputePass.h"
#include "CramionFX/vk/VulkanBuffer.h"
#include "CramionFX/vk/VulkanCommon.h"

#include <array>
#include <cstdint>
#include <vector>

namespace cramion::gfx {

class VulkanDevice;
struct GpuVolumetricPush;

// El aire de la escena en un volumen de rebanadas (volumetric_froxels.comp):
// la niebla por altura rota en bancos, el polvo de la luz volumetrica y los
// volumenes de niebla, con la luz del sol, del cielo y de las lamparas (y sus
// sombras) dentro. Lo leen lo opaco y el cielo (lighting.frag, binding 22) y
// todo lo transparente (transparent_fog_common.glsl), cada uno a su distancia
// (air_volume.glsl).
//
// Tres texturas 3D RGBA16F del mismo tamano:
//   integrado    rgb = luz dispersada desde la camara, a = transmitancia. Los
//                dos ultimos planos: el color de la niebla lejana y el rayo
//                entero hasta el cielo.
//   historia x2  luz y extincion por metro de cada celda, mezcladas en el
//                tiempo: una se lee (la del frame anterior) y otra se escribe.
//                Solo las usa la vista principal; las aisladas (Render
//                Textures, segunda vista del editor) van sin historia y con mas
//                muestras.
//
// El reparto de las rebanadas es cuadratico: la k acaba a alcance *
// ((k + 1) / rebanadas)^2 metros.
//
// Antes, una pasada corta (air_limits.comp) mira lo mas lejano que se ve en cada
// columna: detras de eso no se calcula nada.
//
// Se crea la primera vez que hace falta (unos 50 MB a 1600 x 900): hasta
// entonces, un volumen vacio de 1x1x3.

// Debe coincidir con AirVolumeBuffer de volumetric_froxels.comp (std140).
struct GpuAirVolume {
    core::Mat4 previous_view_projection = core::Mat4::identity();  // sin jitter, la del frame de la historia
    core::Vec4 previous_camera{};                  // xyz = posicion, w = 1 si la historia vale
    core::Vec4 grid{250.0f, 96.0f, 250.0f, 96.0f};  // x = alcance (m), y = rebanadas; z, w = los de la historia
    core::Vec4 jitter{0.5f, 0.5f, 0.0f, 1.0f};     // xy = en la columna, z = en la rebanada, w = peso de lo nuevo
    core::Vec4 fog{};       // x = densidad (1/m), y = caida (1/m), z = altura base (m, de la escena), w = cielo de arriba (0..1)
    core::Vec4 fog_span{};  // x = desde (m), y = hasta (m), z = 1 guardar la historia, w = turnos + 8 * el de este frame
    core::Vec4 fog_color{1.0f, 1.0f, 1.0f, 0.72f};  // rgb = color (lineal), w = anisotropia
    core::Vec4 banks{};        // x = cuanto se rompe, y, z = baldosas de ruido por metro (grande, fina), w = aplastado
    core::Vec4 noise_large{};  // xyz = desplazamiento del ruido (0..1): origen del mundo y viento
    core::Vec4 noise_fine{};
    core::Vec4 noise_dust{};
};
static_assert(sizeof(GpuAirVolume) == 64 + 10 * 16, "GpuAirVolume debe seguir el layout std140");

class AirVolume {
public:
    static constexpr std::uint32_t kSlices = 96;       // las que hay
    static constexpr std::uint32_t kExtraPlanes = 2;   // niebla lejana y cielo
    static constexpr std::uint32_t kCellPixels = 8;    // lado de una columna a 1600 x 900
    static constexpr std::uint32_t kMaxColumns = 240;  // a mas resolucion, columnas mas grandes
    static constexpr std::uint32_t kNoiseSize = 128;
    static constexpr vk::Format kFormat = vk::Format::eR16G16B16A16Sfloat;
    // Bindings del compute: 0-9 los de la escena (los escribe VulkanRenderer:
    // camara, luces, sombras, profundidad, cielo y volumenes de niebla), 15 la
    // GI, 17 el cielo y 18 la sombra de las nubes (tambien suyos); los demas,
    // de aqui.
    static constexpr std::uint32_t kIntegratedBinding = 10;
    static constexpr std::uint32_t kHistoryOutBinding = 11;
    static constexpr std::uint32_t kHistoryInBinding = 12;
    static constexpr std::uint32_t kNoiseBinding = 13;
    static constexpr std::uint32_t kParamsBinding = 14;
    static constexpr std::uint32_t kGiBinding = 15;
    static constexpr std::uint32_t kLimitsBinding = 16;
    static constexpr std::uint32_t kSkyBinding = 17;
    static constexpr std::uint32_t kCloudShadowBinding = 18;

    // El compute, sus sets y el volumen vacio. Sin el sombreador (instalacion
    // a medias) o en el modo compatible, solo el volumen vacio.
    void create(const VulkanDevice& device, std::uint32_t frames_in_flight);
    void destroy();
    // No se pudo crear el volumen (sin memoria): se queda solo el vacio.
    void giveUp();

    // Hay pasada (los sets se pueden escribir).
    bool available() const { return !sets_.empty(); }
    // Hay volumen a la medida de esta vista.
    bool ready() const { return ready_; }
    bool fits(vk::Extent2D render_extent) const { return ready_ && columnsFor(render_extent) == columns_; }
    // Crea el volumen (y el ruido, la primera vez). Con la GPU parada: despues
    // hay que reescribir los sets que lo leen (view()).
    bool ensure(const VulkanDevice& device, vk::Extent2D render_extent);

    const vk::raii::DescriptorSet& set(std::uint32_t frame) const { return sets_[frame]; }
    // La profundidad de la escena, para air_limits.comp. Con la GPU parada.
    void bindDepth(const VulkanDevice& device, vk::Sampler sampler, vk::ImageView depth, vk::ImageLayout layout);
    const vk::raii::Sampler& sampler() const { return sampler_; }
    // El volumen integrado (o el vacio), en layout General.
    const vk::raii::ImageView& view() const { return ready_ ? integrated_.view : empty_.view; }

    // Integra el aire de una vista. `keep_history`: esta vista escribe la
    // historia (la siguiente lee lo que deja esta).
    void record(const VulkanDevice& device, const vk::raii::CommandBuffer& cmd, std::uint32_t frame,
                const GpuAirVolume& params, const GpuVolumetricPush& push, bool keep_history);

    std::uint64_t memoryBytes() const;

private:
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
    static vk::Extent2D columnsFor(vk::Extent2D render_extent);
    static Volume createVolume(const VulkanDevice& device, vk::Extent3D extent, vk::Format format, bool clear);
    void createNoise(const VulkanDevice& device);

    vk::raii::Sampler sampler_{nullptr};        // lineal, bordes fijados
    vk::raii::Sampler noise_sampler_{nullptr};  // lineal, se repite
    Volume empty_;
    Volume integrated_;
    std::array<Volume, 2> history_;
    Volume noise_;
    Volume limits_;  // R32F, una capa: la profundidad mas lejana de cada columna
    vk::Extent2D columns_{0, 0};
    std::uint32_t history_index_ = 0;  // la que se lee
    bool ready_ = false;
    bool noise_ready_ = false;
    ComputePass pass_;
    ComputePass limits_pass_;
    vk::raii::DescriptorPool pool_{nullptr};
    std::vector<vk::raii::DescriptorSet> sets_;
    vk::raii::DescriptorSet limits_set_{nullptr};
    std::vector<VulkanBuffer> params_;
};

}  // namespace cramion::gfx

#endif  // CRAMION_VK_AIR_VOLUME_H
