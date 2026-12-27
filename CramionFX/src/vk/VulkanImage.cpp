#include "CramionFX/vk/VulkanImage.h"

#include "CramionFX/vk/VulkanCompat.h"
#include "CramionFX/vk/VulkanDevice.h"

#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>

namespace cramion::gfx {

void VulkanImage::create(const VulkanDevice& device, vk::Extent2D extent, vk::Format format,
                         vk::ImageUsageFlags usage, vk::ImageAspectFlags aspect,
                         std::uint32_t layers, vk::Format view_format, const char* name, std::uint32_t mips) {
    if (extent.width == 0 || extent.height == 0) {
        throw std::runtime_error("No se puede crear una imagen de area 0.");
    }

    destroy();

    vk::ImageCreateInfo image_info{};
    image_info.imageType = vk::ImageType::e2D;
    image_info.format = format;
    image_info.extent = vk::Extent3D{extent.width, extent.height, 1};
    image_info.mipLevels = mips;
    image_info.arrayLayers = layers;
    image_info.samples = vk::SampleCountFlagBits::e1;
    image_info.tiling = vk::ImageTiling::eOptimal;
    image_info.usage = usage;
    image_info.sharingMode = vk::SharingMode::eExclusive;
    image_info.initialLayout = vk::ImageLayout::eUndefined;
    const bool other_view = view_format != vk::Format::eUndefined && view_format != format;
    if (other_view) image_info.flags = vk::ImageCreateFlagBits::eMutableFormat;

    image_ = vk::raii::Image(device.handle(), image_info);

    const vk::MemoryRequirements requirements = image_.getMemoryRequirements();

    vk::MemoryAllocateInfo allocate_info{};
    allocate_info.allocationSize = requirements.size;
    allocate_info.memoryTypeIndex = device.findMemoryType(
        requirements.memoryTypeBits, vk::MemoryPropertyFlagBits::eDeviceLocal);
    // Lo que la GPU escribe cada frame es lo ultimo que puede salir de la VRAM.
    const vk::MemoryPriorityAllocateInfoEXT priority{1.0f};
    if (device.memoryPrioritySupported()) allocate_info.pNext = &priority;

    memory_ = vk::raii::DeviceMemory(device.handle(), allocate_info);
    memory_ticket_ = GpuMemoryTicket(GpuMemoryKind::Image, requirements.size);
    // Diagnostico: CRAMION_IMAGE_LOG=1 apunta en el registro cada destino de render de 4 MB o mas.
    static const bool log_images = std::getenv("CRAMION_IMAGE_LOG") != nullptr;
    if (log_images && requirements.size >= (4ull << 20)) {
        std::cout << "[Imagen] " << (requirements.size >> 20) << " MB " << extent.width << "x" << extent.height << "x" << layers << " "
                  << vk::to_string(format) << " " << (name != nullptr ? name : "-") << std::endl;
    }
    image_.bindMemory(*memory_, 0);

    vk::ImageViewCreateInfo view_info{};
    view_info.image = *image_;
    view_info.viewType = (layers > 1) ? vk::ImageViewType::e2DArray : vk::ImageViewType::e2D;
    view_info.format = other_view ? view_format : format;
    view_info.subresourceRange = vk::ImageSubresourceRange{aspect, 0, mips, 0, layers};

    view_ = vk::raii::ImageView(device.handle(), view_info);
    // Puede ser destino de render (framebuffers del modo compatible).
    compat::registerView(static_cast<VkImageView>(*view_), view_info.format);

    // Una vista por capa: cada cascada de sombras se renderiza por separado.
    layer_views_.reserve(layers);
    for (std::uint32_t layer = 0; layer < layers; ++layer) {
        vk::ImageViewCreateInfo layer_info{};
        layer_info.image = *image_;
        layer_info.viewType = vk::ImageViewType::e2D;
        layer_info.format = format;
        layer_info.subresourceRange = vk::ImageSubresourceRange{aspect, 0, 1, layer, 1};

        layer_views_.emplace_back(device.handle(), layer_info);
        compat::registerView(static_cast<VkImageView>(*layer_views_.back()), layer_info.format);
    }

    format_ = format;
    extent_ = extent;
    aspect_ = aspect;
    layers_ = layers;
    mips_ = mips;
    if (name != nullptr) setName(device, name);
}

void VulkanImage::setName(const VulkanDevice& device, const char* name) const {
    if (!device.debugLabelsEnabled() || !isValid() || name == nullptr) return;
    device.setObjectName(*image_, name);
    if (*view_ != VK_NULL_HANDLE) device.setObjectName(*view_, name);
    // Las vistas por capa, con el indice (cascada de sombras, capa del array).
    for (std::size_t layer = 0; layer < layer_views_.size(); ++layer) {
        const std::string layer_name = std::string(name) + "[" + std::to_string(layer) + "]";
        device.setObjectName(*layer_views_[layer], layer_name.c_str());
    }
}

void VulkanImage::destroy() {
    layer_views_.clear();
    view_ = nullptr;
    image_ = nullptr;
    memory_ = nullptr;
    memory_ticket_.release();

    format_ = vk::Format::eUndefined;
    extent_ = vk::Extent2D{0, 0};
    layers_ = 1;
}

}  // namespace cramion::gfx
