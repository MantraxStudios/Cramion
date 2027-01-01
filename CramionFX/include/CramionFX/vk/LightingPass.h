#ifndef CRAMION_VK_LIGHTING_PASS_H
#define CRAMION_VK_LIGHTING_PASS_H

#include "CramionFX/vk/VulkanCommon.h"

namespace cramion::gfx {

class VulkanDevice;

// Segunda pasada del renderizador diferido: un triangulo a pantalla completa
// que lee el G-buffer y acumula todas las luces sobre la imagen final.
//
// Recursos que usa:
//   set 0, binding 0 -> uniform buffer de camara
//   set 0, binding 1 -> G-buffer albedo
//   set 0, binding 2 -> G-buffer normales
//   set 0, binding 3 -> G-buffer profundidad (de ahi sale la posicion)
//   set 0, binding 4 -> uniform buffer de luces
//   set 0, binding 5 -> array de mapas de sombra en cascada
//   set 0, binding 6 -> uniform buffer de las cascadas
//   set 0, binding 7 -> array de mapas de sombra de los focos
//   set 0, binding 8 -> array de mapas de sombra de las luces puntuales
//   set 0, binding 9 -> uniform buffer de las sombras locales
//   set 0, binding 10 -> oclusion ambiental de pantalla (SSAO)
//   set 0, binding 11 -> LUT del cielo fisico
//   set 0, binding 12 -> G-buffer de material (emision + metalicidad)
//   set 0, binding 13 -> IBL: entorno prefiltrado por rugosidad (cubo)
//   set 0, binding 14 -> IBL: LUT de la BRDF (split-sum)
//   set 0, binding 15 -> IBL: irradiancia difusa en armonicos esfericos
//   set 0, binding 16 -> iluminacion global de pantalla (SSGI)
//   set 0, binding 17 -> reflejos de pantalla (SSR)
//   set 0, binding 18 -> sonda de reflexion de la escena (cubo 0)
//   set 0, binding 19 -> sonda de reflexion de la escena (cubo 1)
//   set 0, binding 20 -> nubes volumetricas
//   set 0, binding 21 -> mapa de entorno HDR
//   (22-28: luz volumetrica, sombra de las nubes, cascadas sin comparar,
//   sombras por rayos, modelo de Disney y oclusion del cielo desde arriba)
//   set 0, binding 29 -> luces locales por clusteres: cabecera + luces (storage)
//   set 0, binding 30 -> listas de luces de cada cluster (storage)
//   set 0, binding 31 -> cubos de las sondas de reflexion colocadas (array de cubos)
//   set 0, binding 32 -> sombra del sol de las plantas y la hierba alta (tres mapas, comparando)
//   set 0, binding 33 -> uniform buffer del pipeline PSX (GpuPsx: solo lo lee lighting_psx.frag)
//
// En el modo compatible (VulkanCompat.h, moviles) no existen 19, 21, 22, 24,
// 25, 26, 27, 28, 31 ni 32: el shader se queda en 16 texturas (el minimo de Vulkan).
// hasBinding() dice cuales hay.
//
// Dos pipelines con los mismos descriptores: el completo y el ligero
// (constante kLite de lighting.frag: sin sombras suaves de contacto del sol
// ni oclusion del cielo desde arriba), para los PC de gama baja.
//
// Escribe HDR lineal: el tono y la gamma van en la composicion final.
class LightingPass {
public:
    // `color_format` es el formato de la imagen HDR intermedia.
    void create(const VulkanDevice& device, vk::Format color_format);
    void destroy();

    const vk::raii::Pipeline& pipeline() const { return pipeline_; }
    const vk::raii::Pipeline& pipeline(bool lite) const { return lite && *lite_pipeline_ ? lite_pipeline_ : pipeline_; }
    // Movil en Baja: la minima (lighting.frag con kMobile). La de siempre si no se pudo crear.
    const vk::raii::Pipeline& mobilePipeline() const { return *mobile_pipeline_ ? mobile_pipeline_ : pipeline(true); }
    // UNLIT: la del modo Unlit del juego (lighting_unlit.frag). La del movil si no se pudo crear.
    const vk::raii::Pipeline& unlitPipeline() const { return *unlit_pipeline_ ? unlit_pipeline_ : mobilePipeline(); }
    // La del pipeline PSX (lighting_psx.frag), que se crea aqui la primera vez;
    // false si no se pudo. Sin ella, la del modo Unlit.
    bool ensurePsx(const VulkanDevice& device);
    const vk::raii::Pipeline& psxPipeline() const { return *psx_pipeline_ ? psx_pipeline_ : unlitPipeline(); }
    static constexpr std::uint32_t kPsxBinding = 33;
    // Los reflejos por rayos de la capa de barniz (no en el modo compatible).
    static constexpr std::uint32_t kCoatBinding = 34;
    // La superficie de cada texel de la GI (gi_guide.comp; tampoco ahi).
    static constexpr std::uint32_t kGiGuideBinding = 35;
    // El binding existe en el layout (en el modo compatible faltan algunos).
    bool hasBinding(std::uint32_t binding) const;
    const vk::raii::PipelineLayout& layout() const { return pipeline_layout_; }
    const vk::raii::DescriptorSetLayout& descriptorSetLayout() const { return set_layout_; }

    // Muestreador compartido por los tres destinos del G-buffer.
    const vk::raii::Sampler& sampler() const { return sampler_; }

private:
    // Un triangulo a pantalla completa con el fragment shader `fragment` y sus
    // constantes; el estado es el mismo para todas.
    vk::raii::Pipeline makePipeline(const VulkanDevice& device, const vk::raii::ShaderModule& fragment,
                                    const vk::SpecializationInfo* constants) const;

    vk::Format color_format_ = vk::Format::eUndefined;
    vk::raii::Sampler sampler_{nullptr};
    vk::raii::DescriptorSetLayout set_layout_{nullptr};
    vk::raii::PipelineLayout pipeline_layout_{nullptr};
    vk::raii::Pipeline pipeline_{nullptr};
    vk::raii::Pipeline lite_pipeline_{nullptr};
    vk::raii::Pipeline mobile_pipeline_{nullptr};
    vk::raii::Pipeline unlit_pipeline_{nullptr};  // UNLIT
    vk::raii::Pipeline psx_pipeline_{nullptr};
    bool psx_tried_ = false;
    bool compat_ = false;
};

}  // namespace cramion::gfx

#endif  // CRAMION_VK_LIGHTING_PASS_H
