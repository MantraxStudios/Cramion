#ifndef CRAMION_VK_TRANSPARENT_FOG_H
#define CRAMION_VK_TRANSPARENT_FOG_H

#include "CramionFX/core/Math.h"
#include "CramionFX/vk/ComputePass.h"
#include "CramionFX/vk/VulkanBuffer.h"
#include "CramionFX/vk/VulkanCommon.h"

#include <cstdint>
#include <vector>

namespace cramion::gfx {

class VulkanDevice;

// Niebla de lo transparente (Cramion 3.0, CVar render.FogOnTransparents).
//
// La niebla de altura/distancia y la luz volumetrica se aplicaban solo a lo
// opaco (lighting.frag): las particulas, los VFX y los sprites "brillaban" a
// traves de la niebla y el vidrio y el agua usaban cada uno su aproximacion.
// Ahora todos leen lo mismo desde un set propio (transparent_fog_common.glsl),
// el ultimo de su pipeline layout:
//
//   binding 0  GpuTransparentFog (UBO, por frame): la camara, la niebla
//              analitica (la misma formula que heightFog de lighting.frag) y
//              como leer el volumen de froxels.
//   binding 1  irradiancia del cielo (UBO, 9 vec4: el buffer de IblProbe):
//              el color de la niebla es el de lo opaco (luz media del cielo).
//   binding 2  volumen de froxels (sampler3D, rgb = luz dispersada, a =
//              transmitancia desde la camara). No existe en el modo
//              compatible: alli solo la niebla analitica.
//
// El volumen (volumetric_froxels.comp) integra la misma luz volumetrica que
// volumetric.frag en kFroxelWidth x kFroxelHeight columnas de pantalla y
// kFroxelSlices rebanadas exponenciales; cada texel guarda la integral desde
// la camara hasta el borde lejano de su rebanada.
//
// Cada pasada crea su propia copia del layout del set (createSetLayout): dos
// layouts definidos igual son compatibles, asi las pasadas no dependen del
// orden de creacion.

// Debe coincidir con TransparentFogBuffer de transparent_fog_common.glsl (std140).
struct GpuTransparentFog {
    // Vista-proyeccion del frame (con jitter) invertida: el punto del mundo
    // de cada fragmento a partir de gl_FragCoord.
    core::Mat4 inverse_view_projection = core::Mat4::identity();
    core::Vec4 camera{};      // xyz = posicion, w = modo (0 apagada, 1 analitica, 2 analitica + froxels)
    core::Vec4 fog{};         // x = densidad, y = caida con la altura, z = altura base, w = 1 vista sin niebla
    core::Vec4 sun{};         // xyz = hacia el sol (el del cielo)
    core::Vec4 sun_halo{};    // rgb = halo hacia el sol (lineal, por intensidad, 0.35 y su altura)
    core::Vec4 night{};       // rgb = minimo nocturno (ambiente lineal * intensidad * 0.05)
    core::Vec4 screen{};      // xy = 1 / tamano de render, zw = tamano
    core::Vec4 froxels{};     // x = cerca (m), y = lejos (m), z = 1 / log(lejos / cerca), w = rebanadas
    core::Vec4 volumetric{};  // x = 1 si el volumen de froxels vale en esta vista
};
static_assert(sizeof(GpuTransparentFog) == 64 + 8 * 16, "GpuTransparentFog debe seguir el layout std140");

// Push constants de volumetric_froxels.comp: las de volumetric.frag
// (GpuVolumetricPush) y el reparto de las rebanadas.
struct GpuFroxelPush {
    core::Vec4 params{};   // como GpuVolumetricPush::params
    core::Vec4 quality{};  // como GpuVolumetricPush::quality
    core::Vec4 froxels{};  // x = cerca (m), y = log(lejos / cerca), z = rebanadas
};
static_assert(sizeof(GpuFroxelPush) <= 128, "GpuFroxelPush: 128 bytes como mucho");

// Modos de render.FogOnTransparents.
enum class TransparentFogMode : int {
    Off = 0,       // como antes: el vidrio y el agua con su niebla, el resto sin ella
    Analytic = 1,  // niebla de altura/distancia comun en todo lo transparente
    Froxels = 2,   // + la luz volumetrica en froxels (no en el modo compatible)
};

class TransparentFog {
public:
    static constexpr std::uint32_t kFroxelWidth = 160;
    static constexpr std::uint32_t kFroxelHeight = 90;
    static constexpr std::uint32_t kFroxelSlices = 64;
    static constexpr float kFroxelNear = 0.25f;  // m: borde lejano de la primera rebanada = cerca * (lejos/cerca)^(1/64)
    static constexpr float kFroxelFar = 250.0f;  // m: el rayo de volumetric.frag llega como mucho a 250 m
    static constexpr vk::Format kFroxelFormat = vk::Format::eR16G16B16A16Sfloat;
    static constexpr std::uint32_t kFogBinding = 0;
    static constexpr std::uint32_t kSkyBinding = 1;
    static constexpr std::uint32_t kFroxelBinding = 2;
    // Bindings del compute de froxels: los 10 de volumetric.frag + el volumen.
    static constexpr std::uint32_t kFroxelImageBinding = 10;

    // Bindings del set: 2 en el modo compatible (sin froxels), 3 si no.
    static std::uint32_t bindingCount(bool compat) { return compat ? 2u : 3u; }
    static vk::raii::DescriptorSetLayout createSetLayout(const VulkanDevice& device);

    void create(const VulkanDevice& device, std::uint32_t frames_in_flight);
    void destroy();
    bool ready() const { return !sets_.empty(); }

    const vk::raii::DescriptorSetLayout& setLayout() const { return set_layout_; }
    vk::DescriptorSet set(std::uint32_t frame) const {
        return frame < sets_.size() ? *sets_[frame] : vk::DescriptorSet{};
    }
    void write(std::uint32_t frame, const GpuTransparentFog& data) const;

    // La irradiancia del cielo (IblProbe::irradianceBuffer, 9 vec4) en todos
    // los sets. Con la GPU parada (al crear o rehacer la sonda).
    void bindSky(const VulkanDevice& device, vk::Buffer irradiance);

    // --- Volumen de froxels (solo fuera del modo compatible) ---
    // Lo crea la primera vez que se pide (7 MB): hasta entonces el binding 2
    // apunta a un volumen vacio de 1x1x1. Rehace los sets: con la GPU parada.
    bool ensureFroxels(const VulkanDevice& device);
    bool froxelsReady() const { return froxel_ready_; }
    // Integra el volumen: copia los bindings 0-9 del set de volumetric.frag de
    // este frame (las mismas luces, sombras y volumenes de niebla) y lanza el
    // compute. Deja el volumen listo para los fragment shaders.
    void recordFroxels(const VulkanDevice& device, const vk::raii::CommandBuffer& cmd, std::uint32_t frame,
                       vk::DescriptorSet volumetric_set, const GpuFroxelPush& push) const;

private:
    struct Volume {
        vk::raii::DeviceMemory memory{nullptr};
        vk::raii::Image image{nullptr};
        vk::raii::ImageView view{nullptr};
    };
    Volume createVolume(const VulkanDevice& device, std::uint32_t width, std::uint32_t height,
                        std::uint32_t depth) const;
    void writeVolumeDescriptors(const VulkanDevice& device) const;

    bool compat_ = false;
    vk::raii::DescriptorSetLayout set_layout_{nullptr};
    vk::raii::DescriptorPool pool_{nullptr};
    std::vector<vk::raii::DescriptorSet> sets_;
    std::vector<VulkanBuffer> buffers_;
    vk::raii::Sampler sampler_{nullptr};
    Volume empty_volume_;
    Volume froxels_;
    bool froxel_ready_ = false;
    // Compute de los froxels: su propio set por frame (bindings 0-10).
    ComputePass froxel_pass_;
    vk::raii::DescriptorPool froxel_pool_{nullptr};
    std::vector<vk::raii::DescriptorSet> froxel_sets_;
};

}  // namespace cramion::gfx

#endif  // CRAMION_VK_TRANSPARENT_FOG_H
