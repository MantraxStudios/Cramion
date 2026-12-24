#include "CramionFX/vk/LightmapAtlas.h"

#include "CramionFX/vk/VulkanBuffer.h"
#include "CramionFX/vk/VulkanCompat.h"
#include "CramionFX/vk/VulkanDevice.h"
#include "CramionFX/vk/VulkanDeviceUpload.h"

#include <vk_mem_alloc.h>

#include <algorithm>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <utility>
#include <vector>

namespace cramion::gfx {

namespace {

constexpr vk::Format kFormat = vk::Format::eR16G16B16A16Sfloat;
constexpr std::uint16_t kHalfOne = 0x3C00u;
constexpr vk::DeviceSize kTexelBytes = 8;  // RGBA16F

vk::ImageMemoryBarrier2 layerBarrier(vk::Image image, std::uint32_t layers, vk::ImageLayout from, vk::ImageLayout to,
                                     vk::PipelineStageFlags2 src_stage, vk::AccessFlags2 src_access,
                                     vk::PipelineStageFlags2 dst_stage, vk::AccessFlags2 dst_access) {
    vk::ImageMemoryBarrier2 barrier{};
    barrier.srcStageMask = src_stage;
    barrier.srcAccessMask = src_access;
    barrier.dstStageMask = dst_stage;
    barrier.dstAccessMask = dst_access;
    barrier.oldLayout = from;
    barrier.newLayout = to;
    barrier.image = image;
    barrier.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, layers};
    return barrier;
}

void barrier(const vk::raii::CommandBuffer& cmd, const vk::ImageMemoryBarrier2& b) {
    vk::DependencyInfo dependency{};
    dependency.setImageMemoryBarriers(b);
    compat::pipelineBarrier(cmd, dependency);
}

}  // namespace

LightmapAtlas::LightmapAtlas(LightmapAtlas&& other) noexcept {
    *this = std::move(other);
}

LightmapAtlas& LightmapAtlas::operator=(LightmapAtlas&& other) noexcept {
    if (this != &other) {
        destroy();
        memory_ticket_ = std::move(other.memory_ticket_);
        device_ = std::exchange(other.device_, nullptr);
        allocation_ = std::exchange(other.allocation_, nullptr);
        image_ = std::move(other.image_);
        view_ = std::move(other.view_);
        sampler_ = std::move(other.sampler_);
        width_ = std::exchange(other.width_, 0u);
        height_ = std::exchange(other.height_, 0u);
        layers_ = std::exchange(other.layers_, 0u);
        bytes_ = std::exchange(other.bytes_, std::uint64_t{0});
        dummy_ = std::exchange(other.dummy_, true);
    }
    return *this;
}

void LightmapAtlas::releaseImage() {
    view_ = nullptr;
    image_ = nullptr;
    // (Sin asignador: el dispositivo ya se cerro con esto vivo; se deja.)
    if (allocation_ != nullptr && device_ != nullptr && device_->allocator() != nullptr) {
        vmaFreeMemory(device_->allocator(), allocation_);
    }
    allocation_ = nullptr;
    device_ = nullptr;
    memory_ticket_.release();
}

bool LightmapAtlas::createImage(const VulkanDevice& device, std::uint32_t width, std::uint32_t height, std::uint32_t layers) {
    releaseImage();
    width_ = height_ = layers_ = 0;
    bytes_ = 0;
    vk::ImageCreateInfo info{};
    info.imageType = vk::ImageType::e2D;
    info.format = kFormat;
    info.extent = vk::Extent3D{width, height, 1};
    info.mipLevels = 1;
    info.arrayLayers = layers;
    info.samples = vk::SampleCountFlagBits::e1;
    info.tiling = vk::ImageTiling::eOptimal;
    info.usage = vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst;
    info.sharingMode = vk::SharingMode::eExclusive;
    info.initialLayout = vk::ImageLayout::eUndefined;
    image_ = vk::raii::Image(device.handle(), info);
    // Un hueco en un bloque de VMA, como las texturas (antes una
    // vkAllocateMemory propia con findMemoryType: MEJORA.md A1).
    VmaAllocationCreateInfo allocation_info{};
    allocation_info.usage = VMA_MEMORY_USAGE_UNKNOWN;
    allocation_info.priority = VulkanDevice::kMemoryPriority;
    allocation_info.requiredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    VmaAllocation allocation = nullptr;
    VmaAllocationInfo result_info{};
    if (device.allocator() == nullptr ||
        vmaAllocateMemoryForImage(device.allocator(), static_cast<VkImage>(*image_), &allocation_info, &allocation,
                                  &result_info) != VK_SUCCESS) {
        image_ = nullptr;
        return false;
    }
    if (vmaBindImageMemory(device.allocator(), allocation, static_cast<VkImage>(*image_)) != VK_SUCCESS) {
        image_ = nullptr;
        vmaFreeMemory(device.allocator(), allocation);
        return false;
    }
    device_ = &device;
    allocation_ = allocation;
    memory_ticket_ = GpuMemoryTicket(GpuMemoryKind::Lightmap, result_info.size);
    vk::ImageViewCreateInfo view{};
    view.image = *image_;
    view.viewType = vk::ImageViewType::e2DArray;  // siempre array (sampler2DArray)
    view.format = kFormat;
    view.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, layers};
    view_ = vk::raii::ImageView(device.handle(), view);
    if (!*sampler_) {
        vk::SamplerCreateInfo sampler{};
        sampler.magFilter = vk::Filter::eLinear;
        sampler.minFilter = vk::Filter::eLinear;
        sampler.mipmapMode = vk::SamplerMipmapMode::eNearest;
        sampler.addressModeU = vk::SamplerAddressMode::eClampToEdge;
        sampler.addressModeV = vk::SamplerAddressMode::eClampToEdge;
        sampler.addressModeW = vk::SamplerAddressMode::eClampToEdge;
        sampler.minLod = 0.0f;
        sampler.maxLod = 0.0f;
        sampler_ = vk::raii::Sampler(device.handle(), sampler);
    }
    width_ = width;
    height_ = height;
    layers_ = layers;
    bytes_ = result_info.size;
    return true;
}

void LightmapAtlas::createDummy(const VulkanDevice& device) {
    if (!createImage(device, 1, 1, 1)) {
        throw std::runtime_error("No hay memoria de la GPU para el lightmap ficticio.");
    }
    dummy_ = true;
    const std::uint16_t texel[4] = {0, 0, 0, kHalfOne};
    VulkanBuffer staging;
    staging.create(device, sizeof(texel), vk::BufferUsageFlagBits::eTransferSrc,
                   vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
    staging.write(texel, sizeof(texel));
    const vk::Image image = *image_;
    device.submitOneTime([&](const vk::raii::CommandBuffer& cmd) {
        barrier(cmd, layerBarrier(image, 1, vk::ImageLayout::eUndefined, vk::ImageLayout::eTransferDstOptimal,
                                  vk::PipelineStageFlagBits2::eNone, vk::AccessFlagBits2::eNone,
                                  vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferWrite));
        vk::BufferImageCopy region{};
        region.imageSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, 0, 0, 1};
        region.imageExtent = vk::Extent3D{1, 1, 1};
        cmd.copyBufferToImage(*staging.handle(), image, vk::ImageLayout::eTransferDstOptimal, region);
        barrier(cmd, layerBarrier(image, 1, vk::ImageLayout::eTransferDstOptimal, vk::ImageLayout::eShaderReadOnlyOptimal,
                                  vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferWrite,
                                  vk::PipelineStageFlagBits2::eFragmentShader, vk::AccessFlagBits2::eShaderSampledRead));
    });
}

bool LightmapAtlas::measure(const VulkanDevice& device, const LightmapSet& set, std::uint32_t& width,
                            std::uint32_t& height, std::uint32_t& layers) const {
    width = height = layers = 0;
    for (const LightmapPage& page : set.pages) {
        if (page.width == 0 || page.height == 0 ||
            page.texels.size() < static_cast<std::size_t>(page.width) * page.height * 4) {
            break;
        }
        width = std::max(width, page.width);
        height = std::max(height, page.height);
        ++layers;
    }
    if (layers == 0 || layers != set.pages.size()) {
        if (!set.pages.empty()) std::cerr << "[Lightmap] Paginas del lightmap danadas: no se usan\n";
        return false;
    }
    width = std::max(width, set.width);
    height = std::max(height, set.height);
    const std::uint32_t max_size = device.physicalDevice().getProperties().limits.maxImageDimension2D;
    const std::uint32_t max_layers = device.physicalDevice().getProperties().limits.maxImageArrayLayers;
    if (width > max_size || height > max_size || layers > max_layers) {
        std::cerr << "[Lightmap] El atlas (" << width << " x " << height << " x " << layers
                  << ") no cabe en esta GPU: sin lightmaps\n";
        return false;
    }
    return true;
}

bool LightmapAtlas::upload(const VulkanDevice& device, const LightmapSet& set) {
    UploadBatch batch(device);
    const bool uploaded = upload(device, set, batch);
    batch.submitAndWait();
    return uploaded;
}

bool LightmapAtlas::upload(const VulkanDevice& device, const LightmapSet& set, UploadBatch& batch) {
    std::uint32_t width = 0, height = 0, layers = 0;
    if (!measure(device, set, width, height, layers)) {
        createDummy(device);
        return false;
    }
    if (!createImage(device, width, height, layers)) {
        std::cerr << "[Lightmap] No hay memoria de la GPU para el atlas (" << width << " x " << height << " x "
                  << layers << "): sin lightmaps\n";
        createDummy(device);
        return false;
    }
    dummy_ = false;
    const vk::Image image = *image_;
    // Copias en la cola de transferencia (si la hay; si no, en la de
    // graficos), como las texturas: UploadBatch.
    const vk::raii::CommandBuffer& cmd = batch.copyCommands();
    barrier(cmd, layerBarrier(image, layers, vk::ImageLayout::eUndefined, vk::ImageLayout::eTransferDstOptimal,
                              vk::PipelineStageFlagBits2::eNone, vk::AccessFlagBits2::eNone,
                              vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferWrite));
    // Una copia por pagina, cada una con su tramo de staging (del anillo o
    // propio si no cabe). Lo que no cubre una pagina mas pequena que el array
    // va sin luz y sin sombra (0, 0, 0, 1): antes con clearColorImage, que una
    // cola solo de copias no tiene; ahora la pagina se rellena aqui.
    std::vector<std::uint16_t> padded;
    for (std::uint32_t layer = 0; layer < layers; ++layer) {
        const LightmapPage& page = set.pages[layer];
        const std::uint16_t* texels = page.texels.data();
        if (page.width != width || page.height != height) {
            padded.assign(static_cast<std::size_t>(width) * height * 4, 0);
            for (std::size_t i = 3; i < padded.size(); i += 4) padded[i] = kHalfOne;
            for (std::uint32_t y = 0; y < page.height; ++y) {
                std::memcpy(padded.data() + static_cast<std::size_t>(y) * width * 4,
                            page.texels.data() + static_cast<std::size_t>(y) * page.width * 4,
                            static_cast<std::size_t>(page.width) * kTexelBytes);
            }
            texels = padded.data();
        }
        const vk::DeviceSize bytes = static_cast<vk::DeviceSize>(width) * height * kTexelBytes;
        const UploadBatch::Staging staging = batch.stage(texels, bytes, kTexelBytes);
        vk::BufferImageCopy region{};
        region.bufferOffset = staging.offset;
        region.imageSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, 0, layer, 1};
        region.imageExtent = vk::Extent3D{width, height, 1};
        cmd.copyBufferToImage(staging.buffer, image, vk::ImageLayout::eTransferDstOptimal, region);
    }
    // Lista para los shaders (con cola de transferencia, ademas pasa a la de
    // graficos: release + acquire).
    batch.handOffImage(layerBarrier(image, layers, vk::ImageLayout::eTransferDstOptimal,
                                    vk::ImageLayout::eShaderReadOnlyOptimal, vk::PipelineStageFlagBits2::eTransfer,
                                    vk::AccessFlagBits2::eTransferWrite, vk::PipelineStageFlagBits2::eFragmentShader,
                                    vk::AccessFlagBits2::eShaderSampledRead));
    return true;
}

void LightmapAtlas::destroy() {
    releaseImage();
    sampler_ = nullptr;
    width_ = height_ = layers_ = 0;
    bytes_ = 0;
    dummy_ = true;
}

}  // namespace cramion::gfx
