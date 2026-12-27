// El fuego y el humo simulados (FireVolumes) dentro del cuadro: lo que necesita de
// la escena y su sitio sobre la imagen HDR.

#include "CramionFX/vk/VulkanRenderer.h"

#include "CramionFX/vk/VulkanCompat.h"

#include <algorithm>
#include <cmath>

namespace cramion::gfx {

namespace {

float toLinearChannel(float c) { return std::pow(std::max(c, 0.0f), 2.2f); }

}  // namespace

void VulkanRenderer::setFireQuality(int level) {
    level = std::clamp(level, -1, 3);
    if (level == fire_quality_) return;
    fire_quality_ = level;
    budget_.restoreLevers(1u << static_cast<std::uint32_t>(Lever::Fire));
}

PostProcessSettings VulkanRenderer::firePost(PostProcessSettings s) const {
    const int level = fire_quality_ >= 0 ? fire_quality_ : static_cast<int>(hardware_.tier);
    s.fire_simulated = s.fire_simulated && level > 0;
    s.fire_quality = std::clamp(level, 0, 3);
    return s;
}

void VulkanRenderer::updateFireVolumes(std::uint32_t frame_index, const GpuCamera& camera, const GpuLights& lights) {
    fire_nearest_ = -1.0f;
    if (!fire_volumes_.ready()) return;
    if (!fireSimulated()) {
        // Se acaba de dejar de simular: al rato se suelta su memoria.
        fire_volumes_.setVolumes({});
        fire_volumes_.setZones({});
    }
    fire_volumes_.gather(isolated() || xrSecondEye() ? 0.0f : frame_delta_seconds_);
    FireVolumes::View view{};
    view.isolated = isolated();
    view.second_eye = xrSecondEye();
    // Las caras de la sonda no lo llevan: se captura una vez y se quedaria pegado.
    view.active = !capturing_ && gbuffer_.depth().isValid();
    view.delta = frame_delta_seconds_;
    view.quality = post_.fire_quality;
    view.mirrors = post_.reflections && post_.fire_quality > 0;
    const vk::Extent2D render = scene_color_.extent();
    view.extent = vk::Extent2D{std::max(render.width / 2u, 1u), std::max(render.height / 2u, 1u)};
    view.camera = core::Vec3{camera.position.x, camera.position.y, camera.position.z};
    view.view_projection = camera.unjittered_view_projection;
    view.projection_y = std::abs(camera.projection.m[1][1]);
    // La misma luz que las superficies: el sol (o la luna) y el cielo.
    view.to_sun = ibl_to_light_;
    const core::Vec3 sun{toLinearChannel(lights.sun_color_ambient.x), toLinearChannel(lights.sun_color_ambient.y),
                         toLinearChannel(lights.sun_color_ambient.z)};
    view.sun_radiance = sun * std::max(lights.sun_direction_intensity.w, 0.0f);
    view.cloud_shadow = lights.cloud_shadow;
    // Lo que devuelve el suelo hacia arriba (un color de tierra medio).
    const float bounce = 0.16f * std::max(view.to_sun.y, 0.0f);
    view.ground_light = view.sun_radiance * bounce + core::Vec3{0.02f, 0.02f, 0.02f} * std::max(lights.sky_sun.w, 0.0f);
    view.exposure = displayed_exposure_ * std::exp2(post_.exposure_compensation);
    // Las lamparas cercanas a un fuego (la que pone el propio fuego la quita fire_light.comp:
    // su resplandor ya sale de la llama).
    for (std::int32_t i = 0; i < lights.point_count && view.lights.size() < kFireLights; ++i) {
        const auto& p = lights.points[i];
        const core::Vec3 at{p.position_range.x, p.position_range.y, p.position_range.z};
        if (!fire_volumes_.reaches(at, p.position_range.w)) continue;
        // (El humo se ve junto a la llama: de la de otro fuego le llega su luz, sin aumentar.)
        view.lights.push_back(FireVolumes::Light{at, p.position_range.w,
                                                 core::Vec3{p.color_intensity.x, p.color_intensity.y, p.color_intensity.z} * (p.color_intensity.w * fire_volumes_.lampShare(at))});
    }

    FireVolumes::Inputs in{};
    in.camera = *camera_buffers_[frame_index].handle();
    in.camera_size = sizeof(GpuCamera);
    in.shadows = *shadow_buffers_[frame_index].handle();
    in.shadows_size = sizeof(GpuShadows);
    in.irradiance = *ibl_probe_.irradianceBuffer().handle();
    in.depth = *gbuffer_.depth().view();
    in.normal = *gbuffer_.normal().view();
    in.albedo = *gbuffer_.albedo().view();
    in.material = *gbuffer_.material().view();
    in.shadow_map = *shadow_map_.image().view();
    in.shadow_sampler = *shadow_map_.sampler();
    in.shadow_layout = compat::depthReadOnlyLayout();
    in.cloud_shadow = *clouds_.shadow().view();
    in.cloud_shadow_image = *clouds_.shadow().handle();
    in.smoke_layer = clouds_.shadow().layers() > VolumetricClouds::kSmokeShadowLayer;
    in.noise = *clouds_.noise().view();
    in.noise_sampler = *clouds_.noise().sampler();
    in.blue_noise = clouds_.blueNoise();
    in.zone_map = *fire_pass_.mapView();
    in.zone_height = *fire_pass_.heightView();
    in.zone_sampler = *fire_pass_.mapSampler();
    fire_nearest_ = fire_volumes_.update(frame_index, view, in);
}

// El fuego y el humo sobre la imagen HDR, leyendo la profundidad como textura.
void VulkanRenderer::recordFireComposite(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index) {
    const vk::Extent2D extent = scene_color_.extent();
    vk::ImageMemoryBarrier2 color{};
    color.srcStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput;
    color.srcAccessMask = vk::AccessFlagBits2::eColorAttachmentWrite;
    color.dstStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput;
    color.dstAccessMask = vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eColorAttachmentWrite;
    color.oldLayout = vk::ImageLayout::eColorAttachmentOptimal;
    color.newLayout = vk::ImageLayout::eColorAttachmentOptimal;
    color.image = *scene_color_.handle();
    color.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
    compat::pipelineBarrier(cmd, vk::DependencyInfo{}.setImageMemoryBarriers(color));

    vk::RenderingAttachmentInfo attachment{};
    attachment.imageView = *scene_color_.view();
    attachment.imageLayout = vk::ImageLayout::eColorAttachmentOptimal;
    attachment.loadOp = vk::AttachmentLoadOp::eLoad;
    attachment.storeOp = vk::AttachmentStoreOp::eStore;
    vk::RenderingInfo rendering{};
    rendering.renderArea = vk::Rect2D{vk::Offset2D{0, 0}, extent};
    rendering.layerCount = 1;
    rendering.setColorAttachments(attachment);
    compat::beginRendering(cmd, rendering);
    fire_volumes_.recordComposite(cmd, frame_index, transparent_fog_.set(frame_index), extent);
    compat::endRendering(cmd);
}

}  // namespace cramion::gfx
