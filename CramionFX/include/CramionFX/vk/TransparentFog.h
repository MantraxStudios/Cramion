#ifndef CRAMION_VK_TRANSPARENT_FOG_H
#define CRAMION_VK_TRANSPARENT_FOG_H

#include "CramionFX/core/Math.h"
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
//   binding 2  volumen del aire (sampler3D, AirVolume.h: niebla, polvo y
//              volumenes de niebla ya iluminados). No existe en el modo
//              compatible: alli solo la niebla analitica.
//   binding 3  nubes volumetricas de la vista (VolumetricClouds::result): una
//              particula dentro de una nube se vela con ella.
//   binding 4  su sombra. Tampoco en el modo compatible.
//
// Cada pasada crea su propia copia del layout del set (createSetLayout): dos
// layouts definidos igual son compatibles, asi las pasadas no dependen del
// orden de creacion.

// Debe coincidir con TransparentFogBuffer de transparent_fog_common.glsl (std140).
struct GpuTransparentFog {
    // Vista-proyeccion del frame (con jitter) invertida: el punto del mundo
    // de cada fragmento a partir de gl_FragCoord.
    core::Mat4 inverse_view_projection = core::Mat4::identity();
    core::Vec4 camera{};      // xyz = posicion, w = modo (0 apagada, 1 analitica, 2 + volumen del aire)
    core::Vec4 fog{};         // x = densidad, y = caida con la altura, z = altura base, w = 1 vista sin niebla
    core::Vec4 sun{};         // xyz = hacia el sol (el del cielo), w = desde donde se acumula la niebla (m)
    core::Vec4 sun_halo{};    // rgb = halo hacia el sol (lineal, por intensidad, 0.35 y su altura), w = hasta donde (m)
    core::Vec4 night{};       // rgb = minimo nocturno (ambiente lineal * intensidad * 0.05)
    core::Vec4 screen{};      // xy = 1 / tamano de render, zw = tamano
    core::Vec4 froxels{};     // x = alcance del volumen (m), y = rebanadas, z = 1 si lleva la niebla por altura, w = fuego: 0 no hay, si no lo mas cerca (m) + 1
    // x = 1 si el volumen vale en esta vista; y = nubes: 0 no hay, si no lo mas
    // cerca que puede haber una (m) + 1; zw = jitter del TAA en uv.
    core::Vec4 volumetric{};
    core::Vec4 tint{1.0f, 1.0f, 1.0f, 0.0f};  // rgb = color de la niebla (lineal), w = cuanto tapa las nubes de arriba
    core::Vec4 forward{};     // xyz = hacia donde mira la camara, w = 1 ortografica (rayos paralelos)
    // Pipeline PSX (RenderPipeline.h): su niebla recta, en lugar de todo lo de arriba.
    core::Vec4 straight{};        // x = desde (m), y = hasta (m), z = cuanta, w = 1 si manda esta
    core::Vec4 straight_color{};  // rgb = su color (lineal), w = 1 si es el del cielo
};
static_assert(sizeof(GpuTransparentFog) == 64 + 12 * 16, "GpuTransparentFog debe seguir el layout std140");

// Modos de render.FogOnTransparents.
enum class TransparentFogMode : int {
    Off = 0,       // como antes: el vidrio y el agua con su niebla, el resto sin ella
    Analytic = 1,  // niebla de altura/distancia comun en todo lo transparente
    Froxels = 2,   // + el volumen del aire (no en el modo compatible)
};

class TransparentFog {
public:
    static constexpr std::uint32_t kFogBinding = 0;
    static constexpr std::uint32_t kSkyBinding = 1;
    static constexpr std::uint32_t kFroxelBinding = 2;
    static constexpr std::uint32_t kCloudBinding = 3;
    static constexpr std::uint32_t kCloudShadowBinding = 4;
    static constexpr std::uint32_t kFireBinding = 5;

    // Bindings del set: 3 en el modo compatible (sin volumen, sombra de las nubes
    // ni fuego: una textura mas por pasada, dentro del minimo de 16), 6 si no.
    static std::uint32_t bindingCount(bool compat) { return compat ? 3u : 6u; }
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

    // Las nubes de la vista y su sombra (arrays, en General) en todos los sets:
    // al crear o rehacer sus imagenes, con la GPU parada.
    void bindClouds(const VulkanDevice& device, const vk::raii::Sampler& sampler, vk::ImageView clouds,
                    vk::ImageView shadow) const;

    // El fuego y el humo de la vista (FireVolumes::result, en layout General) en el
    // set de un cuadro que ya no use la GPU: sus imagenes se crean y se rehacen con
    // el primer fuego, sin parar nada.
    void bindFire(const VulkanDevice& device, std::uint32_t frame, vk::Sampler sampler, vk::ImageView fire) const;

    // El volumen del aire (AirVolume::view, en layout General) en todos los
    // sets. Con la GPU parada (al crearlo o cambiar de tamano).
    void bindVolume(const VulkanDevice& device, const vk::raii::Sampler& sampler, const vk::raii::ImageView& view);

private:
    bool compat_ = false;
    vk::raii::DescriptorSetLayout set_layout_{nullptr};
    vk::raii::DescriptorPool pool_{nullptr};
    std::vector<vk::raii::DescriptorSet> sets_;
    std::vector<VulkanBuffer> buffers_;
};

}  // namespace cramion::gfx

#endif  // CRAMION_VK_TRANSPARENT_FOG_H
