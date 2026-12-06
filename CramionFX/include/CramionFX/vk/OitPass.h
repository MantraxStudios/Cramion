#ifndef CRAMION_VK_OIT_PASS_H
#define CRAMION_VK_OIT_PASS_H

#include "CramionFX/vk/VulkanCommon.h"
#include "CramionFX/vk/VulkanImage.h"

#include <algorithm>
#include <cstdint>

namespace cramion::gfx {

class VulkanDevice;

// Referencia en la CPU de oit_common.glsl (las pruebas): el peso de cada
// fragmento (ecuacion 9 del articulo, acotado) y los topes que impiden
// desbordar el half float del acumulado (64 x 30 por fragmento).
inline constexpr float kOitMaxColor = 64.0f;
inline constexpr float kOitMaxWeight = 30.0f;
inline float oitWeight(float distance_to_camera, float alpha) {
    const float d = distance_to_camera / 200.0f;
    return alpha * std::clamp(0.03f / (1e-5f + d * d * d * d), 1e-2f, kOitMaxWeight);
}

// Weighted blended OIT (McGuire y Bavoil 2013) para las particulas y los VFX
// de mezcla alfa (Cramion 3.0, CVar render.Oit; apagado por defecto y nunca en
// el modo compatible). Lo que se cruza ya no parpadea al cambiar el orden: se
// suma sin ordenar en dos destinos y una pasada lo compone sobre la imagen HDR.
// Los dos destinos con la misma mezcla (color ONE + ONE, alfa ZERO +
// ONE_MINUS_SRC_ALPHA: no hace falta independentBlend):
//
//   acumulado  RGBA16F  borrado a (0,0,0,1)   rgb = sum(c a w), a = prod(1 - a)
//   peso       R16F     borrado a 0           r = sum(a w)
//
// Los shaders: oit_common.glsl (particle.frag y vfx.frag con su constante de
// especializacion) y oit_composite.frag (la composicion).
class OitPass {
public:
    static constexpr vk::Format kAccumFormat = vk::Format::eR16G16B16A16Sfloat;
    static constexpr vk::Format kWeightFormat = vk::Format::eR16Sfloat;
    // La mezcla de los dos destinos (la misma): para los pipelines que dibujan
    // en ellos (ParticlePass, VfxPass).
    static vk::PipelineColorBlendAttachmentState targetBlend();

    // La pasada de composicion (sin destinos todavia).
    void create(const VulkanDevice& device, vk::Format hdr_format);
    void destroy();
    bool ready() const { return *pipeline_ != VK_NULL_HANDLE; }
    bool hasTargets() const { return accum_.isValid() && weight_.isValid(); }

    // Destinos de al menos `extent` (solo crecen: vistas de tamanos distintos
    // usan su esquina). true si hubo que (re)crearlos: con la GPU parada.
    bool needsTargets(vk::Extent2D extent) const;
    void createTargets(const VulkanDevice& device, vk::Extent2D extent);

    // Abre el renderizado sobre los dos destinos (borrados) con el depth
    // de la escena en solo lectura; end los deja listos para leerse.
    void begin(const vk::raii::CommandBuffer& cmd, vk::Extent2D extent, vk::ImageView depth,
               vk::ImageLayout depth_layout) const;
    void end(const vk::raii::CommandBuffer& cmd) const;
    // Compone sobre `target` (destino de color, que ya tiene lo de detras).
    void composite(const vk::raii::CommandBuffer& cmd, vk::Image target_image, vk::ImageView target,
                   vk::Extent2D extent) const;

private:
    VulkanImage accum_;
    VulkanImage weight_;
    vk::raii::Sampler sampler_{nullptr};
    vk::raii::DescriptorSetLayout set_layout_{nullptr};
    vk::raii::DescriptorPool pool_{nullptr};
    vk::raii::DescriptorSet set_{nullptr};
    vk::raii::PipelineLayout layout_{nullptr};
    vk::raii::Pipeline pipeline_{nullptr};
};

}  // namespace cramion::gfx

#endif  // CRAMION_VK_OIT_PASS_H
