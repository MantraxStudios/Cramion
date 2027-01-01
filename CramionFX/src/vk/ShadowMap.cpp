#include "CramionFX/vk/ShadowMap.h"

#include "CramionFX/vk/VulkanDevice.h"

#include <algorithm>
#include <iostream>

namespace cramion::gfx {

void ShadowMap::create(const VulkanDevice& device, std::uint32_t resolution, bool far_layer) {
    destroy();
    resolution_ = std::max(resolution, 256u);
    const std::uint32_t layers = scene::kShadowCascadeCount + (far_layer ? 1u : 0u);

    // Destino y origen de copias: la cache rellena el mapa, y el mapa la
    // cache cuando lo estatico se dibujo directo en el (VulkanRenderer::
    // recordShadowPass).
    depth_.create(device, extent(), device.depthFormat(),
                  vk::ImageUsageFlagBits::eDepthStencilAttachment | vk::ImageUsageFlagBits::eSampled |
                      vk::ImageUsageFlagBits::eTransferDst | vk::ImageUsageFlagBits::eTransferSrc,
                  vk::ImageAspectFlagBits::eDepth, layers);
    // La cache de lo estatico, aparte y solo cuando hace falta
    // (createStaticCache).

    vk::SamplerCreateInfo sampler_info{};
    // Filtrado lineal + comparacion = PCF de 2x2 hecho por la GPU.
    sampler_info.magFilter = vk::Filter::eLinear;
    sampler_info.minFilter = vk::Filter::eLinear;
    sampler_info.mipmapMode = vk::SamplerMipmapMode::eNearest;

    // Fuera del mapa no hay sombra: el borde blanco (profundidad maxima) hace
    // que la comparacion siempre salga "iluminado".
    sampler_info.addressModeU = vk::SamplerAddressMode::eClampToBorder;
    sampler_info.addressModeV = vk::SamplerAddressMode::eClampToBorder;
    sampler_info.addressModeW = vk::SamplerAddressMode::eClampToBorder;
    sampler_info.borderColor = vk::BorderColor::eFloatOpaqueWhite;

    sampler_info.compareEnable = VK_TRUE;
    sampler_info.compareOp = vk::CompareOp::eLessOrEqual;

    sampler_ = vk::raii::Sampler(device.handle(), sampler_info);

    vk::SamplerCreateInfo raw_info = sampler_info;
    raw_info.magFilter = vk::Filter::eNearest;
    raw_info.minFilter = vk::Filter::eNearest;
    raw_info.compareEnable = VK_FALSE;
    raw_sampler_ = vk::raii::Sampler(device.handle(), raw_info);

    std::cout << "[Vulkan] Mapa de sombras creado: " << scene::kShadowCascadeCount
              << " cascadas de " << resolution_ << "x" << resolution_ << " ("
              << vk::to_string(depth_.format()) << ")" << (far_layer ? " y una capa de sombras lejanas" : "") << "\n";
}

void ShadowMap::createStaticCache(const VulkanDevice& device) {
    // Duplica la memoria del mapa: hasta 4096 (256 MB de mas).
    if (!canCacheStatic() || !depth_.isValid()) return;
    static_.create(device, extent(), device.depthFormat(),
                   vk::ImageUsageFlagBits::eDepthStencilAttachment | vk::ImageUsageFlagBits::eTransferSrc |
                       vk::ImageUsageFlagBits::eTransferDst,
                   vk::ImageAspectFlagBits::eDepth, scene::kShadowCascadeCount);
}

bool ShadowMap::createFarWork(const VulkanDevice& device) {
    if (far_work_.isValid()) return true;
    if (!hasFarLayer()) return false;
    try {
        far_work_.create(device, vk::Extent2D{farTileSize(), farTileSize()}, depth_.format(),
                         vk::ImageUsageFlagBits::eDepthStencilAttachment | vk::ImageUsageFlagBits::eTransferSrc,
                         vk::ImageAspectFlagBits::eDepth, 1);
    } catch (const std::exception& error) {
        std::cerr << "[Vulkan] Sin sitio para rehacer las sombras lejanas a trozos: " << error.what() << "\n";
        far_work_.destroy();
    }
    return far_work_.isValid();
}

void ShadowMap::destroy() {
    sampler_ = nullptr;
    raw_sampler_ = nullptr;
    depth_.destroy();
    static_.destroy();
    far_work_.destroy();
}

}  // namespace cramion::gfx
