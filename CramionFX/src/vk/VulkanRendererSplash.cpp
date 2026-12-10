// Pantalla de arranque del renderizador (VulkanRenderer::setSplashImage): el
// banner del juego y una barra de progreso en la ventana mientras
// initialize() compila los shaders. Solo copias: vkCmdClearColorImage para el
// fondo y vkCmdBlitImage para la imagen y la barra, sin ningun pipeline (que
// es justo lo que se esta creando). En Android es lo que se ve en vez de una
// pantalla negra la primera vez (o tras actualizar el driver), cuando
// compilar los shaders tarda de verdad.

#include "CramionFX/vk/VulkanCompat.h"
#include "CramionFX/vk/VulkanRenderer.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <iostream>
#include <thread>

namespace cramion::gfx {

struct VulkanRenderer::SplashScreen {
    std::vector<std::uint8_t> rgba;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::array<std::uint8_t, 3> background{};
    std::thread::id owner;  // solo presenta el hilo que la puso (el de initialize)
    bool ready = false;     // objetos creados y la imagen en la GPU
    bool failed = false;    // no se puede (formato, memoria...): se deja de intentar
    bool presented = false;
    std::chrono::steady_clock::time_point last{};
    vk::raii::Image image{nullptr};
    vk::raii::DeviceMemory image_memory{nullptr};
    vk::raii::Image colors{nullptr};  // 2x1: el fondo de la barra y la barra
    vk::raii::DeviceMemory colors_memory{nullptr};
    vk::raii::CommandPool pool{nullptr};
    vk::raii::CommandBuffer cmd{nullptr};
    vk::raii::Fence fence{nullptr};
    vk::raii::Semaphore acquired{nullptr};
    std::vector<vk::raii::Semaphore> done;  // uno por imagen de la swapchain
};

namespace {

void imageBarrier(const vk::raii::CommandBuffer& cmd, vk::Image image, vk::ImageLayout from, vk::ImageLayout to,
                  vk::PipelineStageFlags2 src_stage, vk::AccessFlags2 src_access, vk::PipelineStageFlags2 dst_stage,
                  vk::AccessFlags2 dst_access) {
    vk::ImageMemoryBarrier2 barrier{};
    barrier.srcStageMask = src_stage;
    barrier.srcAccessMask = src_access;
    barrier.dstStageMask = dst_stage;
    barrier.dstAccessMask = dst_access;
    barrier.oldLayout = from;
    barrier.newLayout = to;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
    vk::DependencyInfo dependency{};
    dependency.setImageMemoryBarriers(barrier);
    compat::pipelineBarrier(cmd, dependency);
}

// Una copia tras otra sobre la misma imagen (escritura tras escritura).
void transferBarrier(const vk::raii::CommandBuffer& cmd, vk::Image image) {
    imageBarrier(cmd, image, vk::ImageLayout::eTransferDstOptimal, vk::ImageLayout::eTransferDstOptimal,
                 vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferWrite,
                 vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferWrite);
}

bool isSrgb(vk::Format f) {
    return f == vk::Format::eB8G8R8A8Srgb || f == vk::Format::eR8G8B8A8Srgb || f == vk::Format::eA8B8G8R8SrgbPack32;
}

// Solo las swapchains de 8 bits por canal (SDR): en HDR (10 bits, scRGB) una
// copia tal cual se veria mal.
bool isPlain8Bit(vk::Format f) {
    return isSrgb(f) || f == vk::Format::eB8G8R8A8Unorm || f == vk::Format::eR8G8B8A8Unorm ||
           f == vk::Format::eA8B8G8R8UnormPack32;
}

float srgbToLinear(float c) { return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); }

// Imagen de origen para copias (RGBA8) con `pixels` ya dentro.
void createSourceImage(const VulkanDevice& device, vk::Format format, std::uint32_t w, std::uint32_t h,
                       const std::uint8_t* pixels, vk::raii::Image& image, vk::raii::DeviceMemory& memory) {
    const vk::raii::Device& d = device.handle();
    vk::ImageCreateInfo info{};
    info.imageType = vk::ImageType::e2D;
    info.format = format;
    info.extent = vk::Extent3D{w, h, 1};
    info.mipLevels = 1;
    info.arrayLayers = 1;
    info.samples = vk::SampleCountFlagBits::e1;
    info.tiling = vk::ImageTiling::eOptimal;
    info.usage = vk::ImageUsageFlagBits::eTransferSrc | vk::ImageUsageFlagBits::eTransferDst;
    info.sharingMode = vk::SharingMode::eExclusive;
    info.initialLayout = vk::ImageLayout::eUndefined;
    image = vk::raii::Image(d, info);
    const vk::MemoryRequirements requirements = image.getMemoryRequirements();
    memory = vk::raii::DeviceMemory(
        d, vk::MemoryAllocateInfo{requirements.size,
                                  device.findMemoryType(requirements.memoryTypeBits, vk::MemoryPropertyFlagBits::eDeviceLocal)});
    image.bindMemory(*memory, 0);

    const vk::DeviceSize bytes = static_cast<vk::DeviceSize>(w) * h * 4;
    vk::BufferCreateInfo buffer_info{};
    buffer_info.size = bytes;
    buffer_info.usage = vk::BufferUsageFlagBits::eTransferSrc;
    buffer_info.sharingMode = vk::SharingMode::eExclusive;
    vk::raii::Buffer staging(d, buffer_info);
    const vk::MemoryRequirements staging_requirements = staging.getMemoryRequirements();
    vk::raii::DeviceMemory staging_memory(
        d, vk::MemoryAllocateInfo{staging_requirements.size,
                                  device.findMemoryType(staging_requirements.memoryTypeBits,
                                                        vk::MemoryPropertyFlagBits::eHostVisible |
                                                            vk::MemoryPropertyFlagBits::eHostCoherent)});
    staging.bindMemory(*staging_memory, 0);
    void* mapped = staging_memory.mapMemory(0, bytes);
    std::memcpy(mapped, pixels, static_cast<std::size_t>(bytes));
    staging_memory.unmapMemory();

    device.submitOneTime([&](const vk::raii::CommandBuffer& cmd) {
        imageBarrier(cmd, *image, vk::ImageLayout::eUndefined, vk::ImageLayout::eTransferDstOptimal,
                     vk::PipelineStageFlagBits2::eNone, vk::AccessFlagBits2::eNone, vk::PipelineStageFlagBits2::eTransfer,
                     vk::AccessFlagBits2::eTransferWrite);
        vk::BufferImageCopy region{};
        region.imageSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, 0, 0, 1};
        region.imageExtent = vk::Extent3D{w, h, 1};
        cmd.copyBufferToImage(*staging, *image, vk::ImageLayout::eTransferDstOptimal, region);
        imageBarrier(cmd, *image, vk::ImageLayout::eTransferDstOptimal, vk::ImageLayout::eTransferSrcOptimal,
                     vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferWrite,
                     vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferRead);
    });
}

vk::ImageBlit blitRegion(std::int32_t sx0, std::int32_t sy0, std::int32_t sx1, std::int32_t sy1, std::int32_t dx0,
                         std::int32_t dy0, std::int32_t dx1, std::int32_t dy1) {
    vk::ImageBlit region{};
    region.srcSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, 0, 0, 1};
    region.dstSubresource = region.srcSubresource;
    region.srcOffsets[0] = vk::Offset3D{sx0, sy0, 0};
    region.srcOffsets[1] = vk::Offset3D{sx1, sy1, 1};
    region.dstOffsets[0] = vk::Offset3D{dx0, dy0, 0};
    region.dstOffsets[1] = vk::Offset3D{dx1, dy1, 1};
    return region;
}

}  // namespace

void VulkanRenderer::destroySplashScreen(SplashScreen* splash) { delete splash; }

void VulkanRenderer::setSplashImage(std::vector<std::uint8_t> rgba, std::uint32_t width, std::uint32_t height,
                                    std::array<std::uint8_t, 3> background) {
    if (initialized_ || width == 0 || height == 0 || rgba.size() < static_cast<std::size_t>(width) * height * 4) return;
    splash_.reset(new SplashScreen());
    splash_->rgba = std::move(rgba);
    splash_->width = width;
    splash_->height = height;
    splash_->background = background;
    splash_->owner = std::this_thread::get_id();
}

void VulkanRenderer::presentSplash(float fraction) {
    SplashScreen* s = splash_.get();
    if (s == nullptr || s->failed || std::this_thread::get_id() != s->owner) return;
    if (!swapchain_.isValid() || !(swapchain_.usage() & vk::ImageUsageFlagBits::eTransferDst) || swapchain_.hdrActive()) return;
    const auto now = std::chrono::steady_clock::now();
    if (s->presented && now - s->last < std::chrono::milliseconds(40)) return;  // ~25 por segundo bastan
    s->last = now;
    try {
        const vk::raii::Device& d = device_.handle();
        const vk::Format target = swapchain_.imageFormat();
        if (!s->ready) {
            const vk::Format source = isSrgb(target) ? vk::Format::eR8G8B8A8Srgb : vk::Format::eR8G8B8A8Unorm;
            const vk::FormatFeatureFlags source_features = device_.physicalDevice().getFormatProperties(source).optimalTilingFeatures;
            const vk::FormatFeatureFlags target_features = device_.physicalDevice().getFormatProperties(target).optimalTilingFeatures;
            if (!isPlain8Bit(target) || !(source_features & vk::FormatFeatureFlagBits::eBlitSrc) ||
                !(target_features & vk::FormatFeatureFlagBits::eBlitDst)) {
                std::cout << "[Vulkan] Pantalla de arranque: la swapchain (" << vk::to_string(target)
                          << ") no admite copias escaladas; sin ella\n";
                s->failed = true;
                return;
            }
            createSourceImage(device_, source, s->width, s->height, s->rgba.data(), s->image, s->image_memory);
            // El fondo de la barra y la barra (los colores de la del juego).
            const std::uint8_t bar[8] = {34, 37, 46, 255, 58, 150, 255, 255};
            createSourceImage(device_, source, 2, 1, bar, s->colors, s->colors_memory);
            s->rgba.clear();
            s->rgba.shrink_to_fit();
            s->pool = vk::raii::CommandPool(
                d, vk::CommandPoolCreateInfo{vk::CommandPoolCreateFlagBits::eResetCommandBuffer, device_.queueFamilies().graphics});
            vk::raii::CommandBuffers buffers(d, vk::CommandBufferAllocateInfo{*s->pool, vk::CommandBufferLevel::ePrimary, 1});
            s->cmd = std::move(buffers.front());
            s->fence = vk::raii::Fence(d, vk::FenceCreateInfo{});
            s->acquired = vk::raii::Semaphore(d, vk::SemaphoreCreateInfo{});
            s->ready = true;
        }
        if (s->done.size() != swapchain_.imageCount()) {
            s->done.clear();
            for (std::uint32_t i = 0; i < swapchain_.imageCount(); ++i) s->done.emplace_back(d, vk::SemaphoreCreateInfo{});
        }

        // Como mucho 100 ms esperando una imagen: si no hay, el siguiente aviso.
        const auto [acquire_result, index] = swapchain_.handle().acquireNextImage(100'000'000ull, *s->acquired, nullptr);
        if (acquire_result != vk::Result::eSuccess && acquire_result != vk::Result::eSuboptimalKHR) return;
        const vk::Image dst = swapchain_.images()[index];
        const vk::Extent2D extent = swapchain_.extent();
        const float W = static_cast<float>(extent.width);
        const float H = static_cast<float>(extent.height);

        const vk::raii::CommandBuffer& cmd = s->cmd;
        cmd.reset();
        cmd.begin(vk::CommandBufferBeginInfo{vk::CommandBufferUsageFlagBits::eOneTimeSubmit});
        imageBarrier(cmd, dst, vk::ImageLayout::eUndefined, vk::ImageLayout::eTransferDstOptimal,
                     vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eNone, vk::PipelineStageFlagBits2::eTransfer,
                     vk::AccessFlagBits2::eTransferWrite);
        // Fondo: el color del borde del banner (en una swapchain sRGB se da lineal).
        const bool srgb = isSrgb(target);
        const auto channel = [&](std::uint8_t c) {
            const float v = static_cast<float>(c) / 255.0f;
            return srgb ? srgbToLinear(v) : v;
        };
        const vk::ClearColorValue clear(
            std::array<float, 4>{channel(s->background[0]), channel(s->background[1]), channel(s->background[2]), 1.0f});
        cmd.clearColorImage(dst, vk::ImageLayout::eTransferDstOptimal, clear,
                            vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1});
        transferBarrier(cmd, dst);

        // El banner como lo pinta el juego (LoadingScreen.h bannerFillRect):
        // cubre la ventana sin recortar nunca el 60 % central; lo que sobra se
        // recorta del origen.
        const float iw = static_cast<float>(s->width);
        const float ih = static_cast<float>(s->height);
        const float cover = std::max(W / iw, H / ih);
        const float contain = std::min(W / iw, H / ih);
        const float safe = std::min(W / (iw * 0.6f), H / (ih * 0.6f));
        const float scale = std::max(contain, std::min(cover, safe));
        const float dx = (W - iw * scale) * 0.5f;
        const float dy = (H - ih * scale) * 0.5f;
        const float vx0 = std::max(dx, 0.0f);
        const float vy0 = std::max(dy, 0.0f);
        const float vx1 = std::min(dx + iw * scale, W);
        const float vy1 = std::min(dy + ih * scale, H);
        if (vx1 - vx0 >= 1.0f && vy1 - vy0 >= 1.0f) {
            const auto px = [](float v) { return static_cast<std::int32_t>(std::lround(v)); };
            const vk::ImageBlit region =
                blitRegion(px((vx0 - dx) / scale), px((vy0 - dy) / scale), px((vx1 - dx) / scale), px((vy1 - dy) / scale),
                           px(vx0), px(vy0), px(vx1), px(vy1));
            cmd.blitImage(*s->image, vk::ImageLayout::eTransferSrcOptimal, dst, vk::ImageLayout::eTransferDstOptimal, region,
                          vk::Filter::eLinear);
            transferBarrier(cmd, dst);
        }

        // La barra: fina, abajo y de lado a lado (como la ventana de arranque de Windows).
        const std::int32_t width = static_cast<std::int32_t>(extent.width);
        const std::int32_t height = static_cast<std::int32_t>(extent.height);
        const std::int32_t bar_h = std::max<std::int32_t>(4, static_cast<std::int32_t>(std::lround(H * 0.006f)));
        cmd.blitImage(*s->colors, vk::ImageLayout::eTransferSrcOptimal, dst, vk::ImageLayout::eTransferDstOptimal,
                      blitRegion(0, 0, 1, 1, 0, height - bar_h, width, height), vk::Filter::eNearest);
        transferBarrier(cmd, dst);
        const std::int32_t filled =
            std::clamp(static_cast<std::int32_t>(std::lround(W * std::clamp(fraction, 0.0f, 1.0f))), 1, width);
        cmd.blitImage(*s->colors, vk::ImageLayout::eTransferSrcOptimal, dst, vk::ImageLayout::eTransferDstOptimal,
                      blitRegion(1, 0, 2, 1, 0, height - bar_h, filled, height), vk::Filter::eNearest);

        imageBarrier(cmd, dst, vk::ImageLayout::eTransferDstOptimal, vk::ImageLayout::ePresentSrcKHR,
                     vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferWrite,
                     vk::PipelineStageFlagBits2::eBottomOfPipe, vk::AccessFlagBits2::eNone);
        cmd.end();

        const vk::PipelineStageFlags wait_stage = vk::PipelineStageFlagBits::eTransfer;
        const vk::Semaphore wait = *s->acquired;
        const vk::Semaphore signal = *s->done[index];
        const vk::CommandBuffer buffer = *cmd;
        vk::SubmitInfo submit{};
        submit.waitSemaphoreCount = 1;
        submit.pWaitSemaphores = &wait;
        submit.pWaitDstStageMask = &wait_stage;
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &buffer;
        submit.signalSemaphoreCount = 1;
        submit.pSignalSemaphores = &signal;
        const vk::SwapchainKHR swapchain = *swapchain_.handle();
        vk::PresentInfoKHR present{};
        present.waitSemaphoreCount = 1;
        present.pWaitSemaphores = &signal;
        present.swapchainCount = 1;
        present.pSwapchains = &swapchain;
        present.pImageIndices = &index;
        {
            const std::lock_guard lock(device_.queueMutex());
            device_.graphicsQueue().submit(submit, *s->fence);
            (void)device_.presentQueue().presentKHR(present);
        }
        // La siguiente vez se reutilizan el command buffer y el semaforo.
        if (d.waitForFences(*s->fence, VK_TRUE, 2'000'000'000ull) != vk::Result::eSuccess) {
            // La valla sigue en uso: ni se reinicia ni se vuelve a grabar
            // (finishSplash espera a la GPU antes de soltarlo todo).
            std::cerr << "[Vulkan] Pantalla de arranque desactivada: la GPU no termino la copia en 2 s\n";
            s->failed = true;
            return;
        }
        d.resetFences(*s->fence);
        if (!s->presented) {
            std::cout << "[Vulkan] Pantalla de arranque en la swapchain (" << extent.width << "x" << extent.height << ", "
                      << vk::to_string(target) << ")\n";
        }
        s->presented = true;
    } catch (const std::exception& e) {
        std::cerr << "[Vulkan] Pantalla de arranque desactivada: " << e.what() << "\n";
        s->failed = true;
    }
}

void VulkanRenderer::finishSplash() {
    if (!splash_) return;
    const bool used = static_cast<bool>(swapchain_.usage() & vk::ImageUsageFlagBits::eTransferDst);
    device_.waitIdle();
    splash_.reset();
    swapchain_.setExtraUsage({});
    // Sin el uso de copias (en algunas GPU de movil quita la compresion del
    // framebuffer). Mismo tamano y formato: solo cambian las imagenes.
    if (used && swapchain_.isValid() && swapchain_.recreate(window_width_, window_height_)) createOutputTargets();
}

}  // namespace cramion::gfx
