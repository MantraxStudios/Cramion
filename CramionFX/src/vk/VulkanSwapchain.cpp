#include "CramionFX/vk/VulkanSwapchain.h"

#include "CramionFX/vk/VulkanCompat.h"
#include "CramionFX/vk/VulkanDevice.h"
#include "CramionFX/vk/VulkanSurface.h"

#include <algorithm>
#include <array>
#include <iostream>
#include <stdexcept>
#include <string>

namespace cramion::gfx {

void VulkanSwapchain::initialize(const VulkanDevice& device, const VulkanSurface& surface,
                                 std::uint32_t width, std::uint32_t height) {
    device_ = &device;
    surface_ = &surface;
    create(width, height);
}

bool VulkanSwapchain::recreate(std::uint32_t width, std::uint32_t height) {
    if (device_ == nullptr || surface_ == nullptr) {
        throw std::runtime_error("VulkanSwapchain::recreate llamado antes de initialize.");
    }

    // Ventana minimizada: se libera la swapchain y se espera a que vuelva a
    // tener area.
    if (width == 0 || height == 0) {
        device_->waitIdle();
        image_views_.clear();
        images_.clear();
        swapchain_ = nullptr;
        extent_ = vk::Extent2D{0, 0};
        return false;
    }

    device_->waitIdle();
    return create(width, height);
}

bool VulkanSwapchain::create(std::uint32_t width, std::uint32_t height) {
    const auto& physical = device_->physicalDevice();
    const vk::SurfaceKHR surface = *surface_->handle();

    const auto capabilities = physical.getSurfaceCapabilitiesKHR(surface);
    const auto formats = physical.getSurfaceFormatsKHR(surface);
    const auto present_modes = physical.getSurfacePresentModesKHR(surface);

    const SurfaceFormatChoice output = chooseOutputFormat(formats, hdr_request_, colorspace_extension_);
    const vk::SurfaceFormatKHR surface_format = output.surface;
    if (output.hdr_fell_back && !hdr_fallback_logged_) {
        std::cout << "[Vulkan] Salida HDR pedida, pero la pantalla o el driver no la ofrecen"
                  << (colorspace_extension_ ? "" : " (sin VK_EXT_swapchain_colorspace)") << ": SDR\n";
        hdr_fallback_logged_ = true;
    }
    hdr_fell_back_ = output.hdr_fell_back;
    const vk::PresentModeKHR present_mode = choosePresentMode(present_modes);
    vk::Extent2D extent = chooseExtent(capabilities, width, height);
    vk::SurfaceTransformFlagBitsKHR transform = capabilities.currentTransform;
#if defined(__ANDROID__)
    // Movil girado: el compositor rota la imagen (preTransform = identidad).
    // currentExtent ya viene en la orientacion de la ventana: se usa tal
    // cual (girarlo daba una imagen vertical en la pantalla horizontal).
    // Si el driver no lo fija, el tamano de la ventana.
    if (capabilities.supportedTransforms & vk::SurfaceTransformFlagBitsKHR::eIdentity) {
        transform = vk::SurfaceTransformFlagBitsKHR::eIdentity;
    }
    if (width > 0 && height > 0 && capabilities.currentExtent.width != UINT32_MAX) {
        const vk::Extent2D surface = capabilities.currentExtent;
        // La ventana ya giro y la superficie aun no: manda la ventana.
        const bool rotated = (surface.width > surface.height) != (width > height);
        // La ventana pide menos pixeles que la pantalla (Window::
        // setMaxShortSide): la swapchain se crea a ese tamano y Android la
        // escala a la ventana (SCALE_TO_WINDOW, en el compositor: sin coste
        // para la GPU). Admite cualquier tamano entre minImageExtent (1x1) y
        // maxImageExtent.
        const bool reduced = static_cast<std::uint64_t>(width) * height <
                             static_cast<std::uint64_t>(surface.width) * surface.height;
        if (rotated || reduced) {
            extent = vk::Extent2D{
                std::clamp(width, capabilities.minImageExtent.width, capabilities.maxImageExtent.width),
                std::clamp(height, capabilities.minImageExtent.height, capabilities.maxImageExtent.height)};
        }
    }
#endif
    // Windows da currentExtent 0x0 con la ventana minimizada (p. ej. el juego
    // arranca minimizado o lo minimizan mientras carga): no hay swapchain
    // posible. Se deja invalida y se rehace cuando la ventana tenga area.
    image_format_ = surface_format.format;
    ui_format_ = output.ui_format;
    color_space_ = surface_format.colorSpace;
    encoding_ = output.encoding;
    if (extent.width == 0 || extent.height == 0) {
        image_views_.clear();
        images_.clear();
        swapchain_ = nullptr;
        extent_ = vk::Extent2D{0, 0};
        if (!zero_area_logged_) std::cout << "[Vulkan] Ventana sin area (minimizada): swapchain aplazada.\n";
        zero_area_logged_ = true;
        return false;
    }
    zero_area_logged_ = false;
    // Opaco si se puede (Android suele dar solo "heredado").
    vk::CompositeAlphaFlagBitsKHR alpha = vk::CompositeAlphaFlagBitsKHR::eOpaque;
    for (const vk::CompositeAlphaFlagBitsKHR candidate :
         {vk::CompositeAlphaFlagBitsKHR::eOpaque, vk::CompositeAlphaFlagBitsKHR::eInherit,
          vk::CompositeAlphaFlagBitsKHR::ePreMultiplied, vk::CompositeAlphaFlagBitsKHR::ePostMultiplied}) {
        if (capabilities.supportedCompositeAlpha & candidate) {
            alpha = candidate;
            break;
        }
    }

    // Una imagen mas que el minimo para no quedarse esperando al driver.
    std::uint32_t image_count = capabilities.minImageCount + 1;
    if (capabilities.maxImageCount > 0 && image_count > capabilities.maxImageCount) {
        image_count = capabilities.maxImageCount;
    }

    vk::SwapchainCreateInfoKHR create_info{};
    create_info.surface = surface;
    create_info.minImageCount = image_count;
    create_info.imageFormat = surface_format.format;
    create_info.imageColorSpace = surface_format.colorSpace;
    create_info.imageExtent = extent;
    create_info.imageArrayLayers = 1;
    usage_ = vk::ImageUsageFlagBits::eColorAttachment | (extra_usage_ & capabilities.supportedUsageFlags);
    create_info.imageUsage = usage_;
    create_info.preTransform = transform;
    create_info.compositeAlpha = alpha;
    create_info.presentMode = present_mode;
    create_info.clipped = VK_TRUE;

    // Reutilizar la swapchain antigua acelera el redimensionado.
    create_info.oldSwapchain = *swapchain_;

    // NVIDIA Reflex: la swapchain tiene que nacer con el modo de latencia.
#if defined(VK_NV_low_latency2)
    vk::SwapchainLatencyCreateInfoNV latency_info{};
    latency_info.latencyModeEnable = VK_TRUE;
    if (latency_mode_enable_) create_info.pNext = &latency_info;
    latency_created_ = latency_mode_enable_;
#else
    latency_created_ = false;
#endif

    // Si graficos y presentacion son familias distintas, las imagenes deben ser
    // compartidas (o habria que hacer transferencias de propiedad explicitas).
    const QueueFamilyIndices& families = device_->queueFamilies();
    const std::array<std::uint32_t, 2> family_indices = {families.graphics, families.present};
    if (families.graphics != families.present) {
        create_info.imageSharingMode = vk::SharingMode::eConcurrent;
        create_info.setQueueFamilyIndices(family_indices);
    } else {
        create_info.imageSharingMode = vk::SharingMode::eExclusive;
    }

    vk::raii::SwapchainKHR new_swapchain(device_->handle(), create_info);

    // Las vistas antiguas apuntan a la swapchain antigua: se liberan antes de
    // reemplazarla.
    image_views_.clear();
    images_.clear();
    swapchain_ = std::move(new_swapchain);

    image_format_ = surface_format.format;
    extent_ = extent;
    images_ = swapchain_.getImages();
    createImageViews();

    std::cout << "[Vulkan] Swapchain creada: " << extent_.width << "x" << extent_.height << ", "
              << images_.size() << " imagenes, formato " << vk::to_string(image_format_) << ", modo "
              << vk::to_string(present_mode)
              << (encoding_ != OutputEncoding::Sdr ? std::string(", salida ") + outputEncodingName(encoding_) : std::string())
              << "\n";
    return true;
}

void VulkanSwapchain::setHdrMetadata(float max_nits, float paper_white) const {
    if (encoding_ == OutputEncoding::Sdr || !isValid() || device_ == nullptr) return;
    if (!device_->outputExtensions().hdr_metadata) return;
    // Primarios de la imagen: BT.2020 (HDR10) o BT.709 (scRGB), blanco D65.
    vk::HdrMetadataEXT metadata{};
    if (encoding_ == OutputEncoding::Hdr10Pq) {
        metadata.displayPrimaryRed = vk::XYColorEXT{0.708f, 0.292f};
        metadata.displayPrimaryGreen = vk::XYColorEXT{0.170f, 0.797f};
        metadata.displayPrimaryBlue = vk::XYColorEXT{0.131f, 0.046f};
    } else {
        metadata.displayPrimaryRed = vk::XYColorEXT{0.640f, 0.330f};
        metadata.displayPrimaryGreen = vk::XYColorEXT{0.300f, 0.600f};
        metadata.displayPrimaryBlue = vk::XYColorEXT{0.150f, 0.060f};
    }
    metadata.whitePoint = vk::XYColorEXT{0.3127f, 0.3290f};
    const float paper = clampPaperWhite(paper_white);
    const float peak = clampMaxNits(max_nits, paper);
    metadata.maxLuminance = peak;
    metadata.minLuminance = 0.001f;
    metadata.maxContentLightLevel = peak;
    metadata.maxFrameAverageLightLevel = std::min(peak, paper * 2.0f);
    const vk::SwapchainKHR swapchain = *swapchain_;
    device_->handle().setHdrMetadataEXT(swapchain, metadata);
}

void VulkanSwapchain::createImageViews() {
    image_views_.reserve(images_.size());

    for (const vk::Image image : images_) {
        vk::ImageViewCreateInfo create_info{};
        create_info.image = image;
        create_info.viewType = vk::ImageViewType::e2D;
        create_info.format = image_format_;
        create_info.components = vk::ComponentMapping{};
        create_info.subresourceRange =
            vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};

        image_views_.emplace_back(device_->handle(), create_info);
        compat::registerView(static_cast<VkImageView>(*image_views_.back()), create_info.format);
    }
}

vk::PresentModeKHR VulkanSwapchain::choosePresentMode(
    const std::vector<vk::PresentModeKHR>& available) const {
    // VSync: FIFO (siempre esta garantizado).
    if (vsync_) return vk::PresentModeKHR::eFifo;
    // Mailbox = triple buffer sin tearing.
    const auto has = [&](vk::PresentModeKHR mode) {
        return std::find(available.begin(), available.end(), mode) != available.end();
    };
    if (has(vk::PresentModeKHR::eMailbox)) return vk::PresentModeKHR::eMailbox;
    // Sin Mailbox (p. ej. integradas AMD), Immediate: si no, vsync=0 seguiria atado al refresco de la pantalla.
    if (has(vk::PresentModeKHR::eImmediate)) return vk::PresentModeKHR::eImmediate;
    return vk::PresentModeKHR::eFifo;
}

vk::Extent2D VulkanSwapchain::chooseExtent(const vk::SurfaceCapabilitiesKHR& capabilities,
                                           std::uint32_t width, std::uint32_t height) {
    // Si el driver fija el tamano, se respeta tal cual.
    if (capabilities.currentExtent.width != UINT32_MAX) {
        return capabilities.currentExtent;  // 0x0 = minimizada (create lo trata)
    }

    vk::Extent2D extent{width, height};
    extent.width = std::clamp(extent.width, capabilities.minImageExtent.width,
                              capabilities.maxImageExtent.width);
    extent.height = std::clamp(extent.height, capabilities.minImageExtent.height,
                               capabilities.maxImageExtent.height);
    return extent;
}

void VulkanSwapchain::shutdown() {
    image_views_.clear();
    images_.clear();
    swapchain_ = nullptr;

    image_format_ = vk::Format::eUndefined;
    ui_format_ = vk::Format::eUndefined;
    encoding_ = OutputEncoding::Sdr;
    latency_created_ = false;
    extent_ = vk::Extent2D{0, 0};
    device_ = nullptr;
    surface_ = nullptr;
}

}  // namespace cramion::gfx
