#ifndef CRAMION_VK_LIGHTMAP_ATLAS_H
#define CRAMION_VK_LIGHTMAP_ATLAS_H

// Atlas de los lightmaps horneados en la GPU (PLAN-LIGHTMAPS.md 2.5): una
// imagen 2D array RGBA16F (capa = pagina; rgb = irradiancia, a = visibilidad
// del sol) con vista SIEMPRE de array (gbuffer_surface.glsl la lee como
// sampler2DArray: con una sola pagina VulkanImage daria una vista 2D). Sin
// mips (textureLod 0), filtro lineal y clamp a los bordes. Sin lightmaps, un
// ficticio de 1x1x1 con (0, 0, 0, 1): el binding 7 del set de la geometria
// siempre es valido.
//
// La memoria sale de VMA (como las texturas; antes una vkAllocateMemory propia
// con findMemoryType) y las paginas suben por un UploadBatch: anillo de
// staging, cola de transferencia si la hay y sin esperar a la GPU (el
// renderizador usa el atlas nuevo cuando su fence se cumple).

#include "CramionFX/vk/BakedGi.h"
#include "CramionFX/vk/GpuMemoryStats.h"
#include "CramionFX/vk/VulkanCommon.h"

#include <cstdint>

struct VmaAllocation_T;

namespace cramion::gfx {

class UploadBatch;
class VulkanDevice;

class LightmapAtlas {
public:
    LightmapAtlas() = default;
    ~LightmapAtlas() { destroy(); }
    LightmapAtlas(const LightmapAtlas&) = delete;
    LightmapAtlas& operator=(const LightmapAtlas&) = delete;
    // (Para retirarlo con VulkanDevice::retireAfterGpu.)
    LightmapAtlas(LightmapAtlas&& other) noexcept;
    LightmapAtlas& operator=(LightmapAtlas&& other) noexcept;

    // El ficticio (1x1x1). Tambien la primera vez, antes de los sets. Espera
    // a la GPU (un texel).
    void createDummy(const VulkanDevice& device);
    // Sube las paginas y espera a la GPU. false si no hay paginas validas (o
    // no caben): queda el ficticio. Sin frames en vuelo que la lean.
    bool upload(const VulkanDevice& device, const LightmapSet& set);
    // Lo mismo sin esperar: graba las copias en `batch` (la imagen vale cuando
    // se cumpla su fence; el lote debe mantener vivo este atlas hasta
    // entonces). false: queda el ficticio (ya subido, sin el lote).
    bool upload(const VulkanDevice& device, const LightmapSet& set, UploadBatch& batch);
    void destroy();

    vk::ImageView view() const { return *view_; }
    vk::Sampler sampler() const { return *sampler_; }
    bool real() const { return layers_ > 0 && !dummy_; }
    std::uint32_t layers() const { return layers_; }
    std::uint32_t width() const { return width_; }
    std::uint32_t height() const { return height_; }
    std::uint64_t bytes() const { return bytes_; }

private:
    // Las paginas que valen (todas o ninguna) y el tamano del array. false:
    // danadas o no caben en esta GPU (ya avisado).
    bool measure(const VulkanDevice& device, const LightmapSet& set, std::uint32_t& width, std::uint32_t& height,
                 std::uint32_t& layers) const;
    bool createImage(const VulkanDevice& device, std::uint32_t width, std::uint32_t height, std::uint32_t layers);
    void releaseImage();

    GpuMemoryTicket memory_ticket_;
    const VulkanDevice* device_ = nullptr;   // el de allocation_
    VmaAllocation_T* allocation_ = nullptr;  // VMA (antes vk::raii::DeviceMemory propia)
    vk::raii::Image image_{nullptr};
    vk::raii::ImageView view_{nullptr};
    vk::raii::Sampler sampler_{nullptr};
    std::uint32_t width_ = 0, height_ = 0, layers_ = 0;
    std::uint64_t bytes_ = 0;
    bool dummy_ = true;
};

}  // namespace cramion::gfx

#endif  // CRAMION_VK_LIGHTMAP_ATLAS_H
