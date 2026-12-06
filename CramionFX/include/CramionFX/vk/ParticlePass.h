#ifndef CRAMION_VK_PARTICLE_PASS_H
#define CRAMION_VK_PARTICLE_PASS_H

#include "CramionFX/vk/ParticleGeometry.h"
#include "CramionFX/vk/TransparentOrder.h"
#include "CramionFX/vk/VulkanBuffer.h"
#include "CramionFX/vk/VulkanCommon.h"

#include <cstdint>
#include <vector>

namespace cramion::gfx {

class VulkanDevice;
class TransparentFog;

// Dibuja ParticleDrawList sobre la imagen HDR con prueba de profundidad
// (sin escribirla): primero las transparentes (mezcla alfa) y luego las
// aditivas. Cada particula se expande en la CPU a un quad de cara a la
// camara, ya en espacio de recorte; el fragment shader lo recorta a un disco
// de borde suave. Un buffer de vertices por frame en vuelo, que crece.
class ParticlePass {
public:
    void create(const VulkanDevice& device, vk::Format color_format, vk::Format depth_format,
                std::uint32_t frames_in_flight);
    void destroy();

    // Prepara los vertices del frame. false si no hay nada que dibujar.
    // Cramion 3.0 (orden comun de lo transparente, render.TransparentSort):
    // con `gaps`, cada particula cae en su hueco de la secuencia de vidrio,
    // sprites y VFX (TransparentGaps, por su clave `key`: la distancia a la
    // camara, o la profundidad si es ortografica); en el buffer,
    // las de mezcla alfa y las aditivas siguen cada una en su bloque, ahora
    // agrupadas por hueco (estable: las alfa siguen de atras adelante).
    bool prepare(const VulkanDevice& device, std::uint32_t frame, const ParticleDrawList& particles,
                 const core::Mat4& view, const core::Mat4& view_projection, const TransparentGaps* gaps = nullptr,
                 const TransparentSortKey& key = {});
    // Tras prepare con huecos: cuantas particulas tiene cada hueco y el dibujo
    // de uno (alfa y despues aditivas, con el renderizado abierto).
    void gapCounts(std::uint32_t frame, std::vector<std::uint32_t>& out) const;
    void recordGap(const vk::raii::CommandBuffer& cmd, std::uint32_t frame, vk::Extent2D viewport,
                   std::uint32_t gap) const;

    // Graba el dibujo (con el renderizado ya abierto sobre la imagen HDR y el
    // depth de la escena en solo lectura).
    void record(const vk::raii::CommandBuffer& cmd, std::uint32_t frame, vk::Extent2D viewport) const;

    // Buffer de distorsion: las particulas de ParticleDrawList::distortion
    // suman (mezcla aditiva) un desplazamiento en UV de pantalla en una imagen
    // RG16F a la resolucion interna; composite.frag lo suma a donde lee la
    // escena. recordDistortion, con el renderizado abierto sobre esa imagen
    // (y el depth de la escena en solo lectura: lo de delante las tapa).
    static constexpr vk::Format kDistortionFormat = vk::Format::eR16G16Sfloat;
    std::uint32_t distortionVertices(std::uint32_t frame) const {
        return frame < distortion_counts_.size() ? distortion_counts_[frame] : 0u;
    }
    void recordDistortion(const vk::raii::CommandBuffer& cmd, std::uint32_t frame, vk::Extent2D viewport) const;

private:
    struct Vertex {
        float clip[4];
        float color[4];
        float uv[2];
    };

    // oit (Cramion 3.0): a los dos destinos del OIT (OitPass.h), con la
    // constante 1 de particle.frag; color_format no se usa.
    vk::raii::Pipeline createPipeline(const VulkanDevice& device, vk::Format color_format,
                                      vk::Format depth_format, bool additive, bool distortion = false,
                                      bool oit = false) const;

    vk::raii::PipelineLayout layout_{nullptr};
    vk::raii::Pipeline alpha_pipeline_{nullptr};
    vk::raii::Pipeline additive_pipeline_{nullptr};
    vk::raii::Pipeline distortion_pipeline_{nullptr};
    std::vector<VulkanBuffer> buffers_;
    std::vector<std::uint32_t> alpha_counts_;
    std::vector<std::uint32_t> additive_counts_;
    std::vector<std::uint32_t> distortion_counts_;
    std::vector<Vertex> scratch_;

public:
    // Cramion 3.0 (v3-transparentes): la niebla de lo transparente, el set de
    // TransparentFog (el ultimo del layout; TransparentFog::createSetLayout).
    // El renderizador la pone al crear la pasada: sin ella el set no se enlaza.
    void setFog(const TransparentFog* fog) { fog_ = fog; }

private:
    const TransparentFog* fog_ = nullptr;
    vk::raii::DescriptorSetLayout fog_layout_{nullptr};
    // Tramos de cada hueco (prepare con huecos), por hueco de frame.
    struct GapRange {
        std::uint32_t alpha_first = 0;
        std::uint32_t alpha_count = 0;
        std::uint32_t additive_first = 0;
        std::uint32_t additive_count = 0;
    };
    std::vector<std::vector<GapRange>> gap_ranges_;

public:
    // Cramion 3.0 (render.Oit, OitPass.h): las de mezcla alfa a los destinos
    // del OIT, sin orden (recordOit, con el renderizado del OIT abierto), y
    // las aditivas aparte sobre la imagen HDR (recordAdditive). El pipeline
    // del OIT se crea la primera vez que hace falta (nunca en el modo
    // compatible).
    void createOitPipeline(const VulkanDevice& device);
    bool oitReady() const { return *oit_pipeline_ != VK_NULL_HANDLE; }
    void recordOit(const vk::raii::CommandBuffer& cmd, std::uint32_t frame, vk::Extent2D viewport) const;
    void recordAdditive(const vk::raii::CommandBuffer& cmd, std::uint32_t frame, vk::Extent2D viewport) const;
    bool hasAlpha(std::uint32_t frame) const { return frame < alpha_counts_.size() && alpha_counts_[frame] > 0; }

private:
    vk::raii::Pipeline oit_pipeline_{nullptr};
    vk::Format depth_format_ = vk::Format::eUndefined;
};

}  // namespace cramion::gfx

#endif  // CRAMION_VK_PARTICLE_PASS_H
