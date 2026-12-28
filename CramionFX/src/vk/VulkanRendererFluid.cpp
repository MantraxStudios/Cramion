// VulkanRenderer: los pases de los liquidos (FluidPass.h). Aparte para no
// engordar VulkanRenderer.cpp.

#include "CramionFX/vk/VulkanCompat.h"
#include "CramionFX/vk/VulkanRenderer.h"

#include <array>
#include <span>

namespace cramion::gfx {

namespace {

using Stage = vk::PipelineStageFlagBits2;
using Access = vk::AccessFlagBits2;
using Layout = vk::ImageLayout;

vk::ImageMemoryBarrier2 fluidBarrier(vk::Image image, vk::ImageAspectFlags aspect, Layout from, Layout to, vk::PipelineStageFlags2 src_stage,
                                     vk::AccessFlags2 src_access, vk::PipelineStageFlags2 dst_stage, vk::AccessFlags2 dst_access) {
    vk::ImageMemoryBarrier2 b{};
    b.srcStageMask = src_stage;
    b.srcAccessMask = src_access;
    b.dstStageMask = dst_stage;
    b.dstAccessMask = dst_access;
    b.oldLayout = from;
    b.newLayout = to;
    b.image = image;
    b.subresourceRange = vk::ImageSubresourceRange{aspect, 0, 1, 0, 1};
    return b;
}

// Dibujar encima de lo que hay, a pantalla completa.
void beginOver(const vk::raii::CommandBuffer& cmd, vk::Extent2D extent, std::span<const vk::ImageView> views) {
    std::array<vk::RenderingAttachmentInfo, 2> targets{};
    for (std::size_t i = 0; i < views.size() && i < targets.size(); ++i) {
        targets[i].imageView = views[i];
        targets[i].imageLayout = Layout::eColorAttachmentOptimal;
        targets[i].loadOp = vk::AttachmentLoadOp::eLoad;
        targets[i].storeOp = vk::AttachmentStoreOp::eStore;
    }
    vk::RenderingInfo info{};
    info.renderArea = vk::Rect2D{vk::Offset2D{0, 0}, extent};
    info.layerCount = 1;
    info.colorAttachmentCount = static_cast<std::uint32_t>(std::min(views.size(), targets.size()));
    info.pColorAttachments = targets.data();
    compat::beginRendering(cmd, info);
    cmd.setViewport(0, vk::Viewport{0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height), 0.0f, 1.0f});
    cmd.setScissor(0, vk::Rect2D{vk::Offset2D{0, 0}, extent});
}

}  // namespace

FluidView VulkanRenderer::fluidView(std::uint32_t frame_index) const {
    // La misma proyeccion (con jitter) que la escena: el liquido se prueba
    // contra su profundidad pixel a pixel.
    FluidView view;
    view.view = camera_view_;
    const bool temporal = upscaling_ && graphics_.upscaler != Upscaler::Fsr1 && !isolated();
    view.projection = temporal ? core::translate(core::Vec3{jitter_ndc_.x, jitter_ndc_.y, 0.0f}) * camera_projection_
                               : camera_projection_;
    view.motion_view_projection = camera_view_projection_;
    view.previous_view_projection = isolated() ? camera_view_projection_ : history_view_projection_;
    view.extent = render_extent_;
    view.scene.depth = *gbuffer_.depth().view();
    view.scene.albedo = *gbuffer_.albedo().view();
    view.scene.normal = *gbuffer_.normal().view();
    view.scene.shadow_map = *shadow_map_.image().view();
    view.scene.shadow_sampler = *shadow_map_.rawSampler();
    view.scene.shadow_matrices = *shadow_buffers_[frame_index].handle();
    view.scene.shadow_matrices_size = 4 * sizeof(core::Mat4) + 3 * sizeof(core::Vec4);  // las cascadas (GpuShadows)
    view.sun = sunShadows();
    return view;
}

void VulkanRenderer::recordFluidPrepare(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index) {
    if (!fluid_pass_.active() || render_extent_.width == 0 || render_extent_.height == 0) return;
    // La simulacion y la superficie, una vez por frame: las vistas aisladas y
    // el segundo ojo dibujan las mismas.
    const bool first = !isolated() && !xrSecondEye();
    if (first) {
        markPass(cmd, frame_index, "Preparacion (compute)");
        fluid_pass_.recordSimulate(cmd, frame_index);
        markPass(cmd, frame_index, "Liquidos (simulacion)");
    }
    fluid_pass_.recordSurface(cmd, frame_index, fluidView(frame_index), first);
    if (first) markPass(cmd, frame_index, "Liquidos (superficie)");
}

// Lo que el liquido acaba de mojar, sobre el G-buffer recien dibujado (despues
// queda todo como lo dejo la geometria: recordSsaoPass lo pasa a textura).
void VulkanRenderer::recordFluidWet(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index) {
    if (!fluid_pass_.active() || !fluid_pass_.wets() || drawModeNow() != SceneDrawMode::Lit) return;
    const vk::Image depth = *gbuffer_.depth().handle();
    const vk::ImageAspectFlags depth_aspect = vk::ImageAspectFlagBits::eDepth;
    const auto blended = [](vk::Image image) {
        return fluidBarrier(image, vk::ImageAspectFlagBits::eColor, Layout::eColorAttachmentOptimal, Layout::eColorAttachmentOptimal,
                            Stage::eColorAttachmentOutput, Access::eColorAttachmentWrite, Stage::eColorAttachmentOutput,
                            Access::eColorAttachmentRead | Access::eColorAttachmentWrite);
    };
    const std::array<vk::ImageMemoryBarrier2, 3> before = {
        fluidBarrier(depth, depth_aspect, compat::depthAttachmentLayout(), compat::depthReadOnlyLayout(), Stage::eLateFragmentTests,
                     Access::eDepthStencilAttachmentWrite, Stage::eFragmentShader, Access::eShaderSampledRead),
        blended(*gbuffer_.albedo().handle()), blended(*gbuffer_.normal().handle())};
    compat::pipelineBarrier(cmd, vk::DependencyInfo{}.setImageMemoryBarriers(before));
    const std::array<vk::ImageView, 2> views = {*gbuffer_.albedo().view(), *gbuffer_.normal().view()};
    beginOver(cmd, gbuffer_.extent(), views);
    fluid_pass_.recordWet(cmd, frame_index, glass_sets_[frame_index]);
    compat::endRendering(cmd);
    const vk::ImageMemoryBarrier2 after =
        fluidBarrier(depth, depth_aspect, compat::depthReadOnlyLayout(), compat::depthAttachmentLayout(), Stage::eFragmentShader,
                     Access::eShaderSampledRead, Stage::eEarlyFragmentTests | Stage::eLateFragmentTests,
                     Access::eDepthStencilAttachmentRead | Access::eDepthStencilAttachmentWrite);
    compat::pipelineBarrier(cmd, vk::DependencyInfo{}.setImageMemoryBarriers(after));
}

void VulkanRenderer::recordFluidPass(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index) {
    const vk::Extent2D extent = render_extent_;
    if (extent.width == 0 || extent.height == 0) return;
    const bool realistic = fluid_pass_.realistic();

    // La sombra coloreada y las causticas, antes de copiar la escena: tambien
    // se ven a traves del liquido.
    if (realistic) {
        fluid_pass_.recordLight(cmd, frame_index);
        const vk::ImageView hdr = *scene_color_.view();
        const vk::ImageMemoryBarrier2 over =
            fluidBarrier(*scene_color_.handle(), vk::ImageAspectFlagBits::eColor, Layout::eColorAttachmentOptimal,
                         Layout::eColorAttachmentOptimal, Stage::eColorAttachmentOutput, Access::eColorAttachmentWrite,
                         Stage::eColorAttachmentOutput, Access::eColorAttachmentRead | Access::eColorAttachmentWrite);
        compat::pipelineBarrier(cmd, vk::DependencyInfo{}.setImageMemoryBarriers(over));
        beginOver(cmd, extent, std::span(&hdr, 1));
        fluid_pass_.recordLightScene(cmd, frame_index, glass_sets_[frame_index]);
        compat::endRendering(cmd);
    }
    fluid_pass_.recordPrepare(cmd, frame_index, fluidView(frame_index));

    // Lo que hay detras (refraccion) y el sombreado sobre la imagen HDR. La
    // superficie realista escribe tambien su vector de movimiento.
    copySceneForTransparency(cmd);
    const vk::Image velocity = *gbuffer_.velocity().handle();
    if (realistic) {
        const vk::ImageMemoryBarrier2 barrier =
            fluidBarrier(velocity, vk::ImageAspectFlagBits::eColor, Layout::eShaderReadOnlyOptimal, Layout::eColorAttachmentOptimal,
                         Stage::eFragmentShader | Stage::eComputeShader, Access::eShaderSampledRead, Stage::eColorAttachmentOutput,
                         Access::eColorAttachmentRead | Access::eColorAttachmentWrite);
        compat::pipelineBarrier(cmd, vk::DependencyInfo{}.setImageMemoryBarriers(barrier));
    }
    const std::array<vk::ImageView, 2> views = {*scene_color_.view(), *gbuffer_.velocity().view()};
    beginOver(cmd, extent, std::span(views).first(realistic ? 2 : 1));
    fluid_pass_.recordShade(cmd, frame_index, glass_sets_[frame_index], transparent_fog_.set(frame_index), extent);
    compat::endRendering(cmd);
    if (realistic) {
        const vk::ImageMemoryBarrier2 barrier =
            fluidBarrier(velocity, vk::ImageAspectFlagBits::eColor, Layout::eColorAttachmentOptimal, Layout::eShaderReadOnlyOptimal,
                         Stage::eColorAttachmentOutput, Access::eColorAttachmentWrite, Stage::eFragmentShader | Stage::eComputeShader,
                         Access::eShaderSampledRead);
        compat::pipelineBarrier(cmd, vk::DependencyInfo{}.setImageMemoryBarriers(barrier));
    }
}

}  // namespace cramion::gfx
