// VulkanRenderer: lo transparente de Cramion 3.0 (v3-transparentes). La niebla
// comun de lo transparente (TransparentFog.h, CVar render.FogOnTransparents),
// el orden comun entre familias (TransparentOrder.h, render.TransparentSort) y
// el OIT de las particulas y los VFX (OitPass.h, render.Oit). Aparte para no
// engordar VulkanRenderer.cpp.

#include "CramionFX/vk/VulkanCompat.h"
#include "CramionFX/vk/VulkanRenderer.h"

#include "CramionFX/vk/TransparentOrder.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace cramion::gfx {

namespace {
// Orden comun: copias de la escena para el vidrio por vista (la de siempre
// incluida). Cada vidrio que va detras de algo ya dibujado necesita una copia
// nueva (si no, el vidrio con transmision tapa lo de detras con la copia
// vieja); pasado el tope reutiliza la ultima.
constexpr int kMaxGlassCopies = 4;

// La imagen HDR sigue como destino de color: solo hay que ordenar las
// escrituras (la mezcla lee lo de antes).
vk::ImageMemoryBarrier2 hdrColorBarrier(vk::Image image) {
    vk::ImageMemoryBarrier2 barrier{};
    barrier.srcStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput;
    barrier.srcAccessMask = vk::AccessFlagBits2::eColorAttachmentWrite;
    barrier.dstStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput;
    barrier.dstAccessMask = vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eColorAttachmentWrite;
    barrier.oldLayout = vk::ImageLayout::eColorAttachmentOptimal;
    barrier.newLayout = vk::ImageLayout::eColorAttachmentOptimal;
    barrier.image = image;
    barrier.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
    return barrier;
}

// Antes de lo transparente: el color como arriba y el depth de la escena en
// solo lectura (la prueba de profundidad y las particulas suaves, que lo leen).
void transparentBarriers(const vk::raii::CommandBuffer& cmd, vk::Image color, vk::Image depth) {
    vk::ImageMemoryBarrier2 depth_barrier{};
    depth_barrier.srcStageMask =
        vk::PipelineStageFlagBits2::eLateFragmentTests | vk::PipelineStageFlagBits2::eFragmentShader;
    depth_barrier.srcAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentWrite;
    depth_barrier.dstStageMask = vk::PipelineStageFlagBits2::eEarlyFragmentTests |
                                 vk::PipelineStageFlagBits2::eLateFragmentTests |
                                 vk::PipelineStageFlagBits2::eFragmentShader;
    depth_barrier.dstAccessMask =
        vk::AccessFlagBits2::eDepthStencilAttachmentRead | vk::AccessFlagBits2::eShaderSampledRead;
    depth_barrier.oldLayout = compat::depthReadOnlyLayout();
    depth_barrier.newLayout = compat::depthReadOnlyLayout();
    depth_barrier.image = depth;
    depth_barrier.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eDepth, 0, 1, 0, 1};
    const std::array<vk::ImageMemoryBarrier2, 2> barriers = {hdrColorBarrier(color), depth_barrier};
    vk::DependencyInfo dependency{};
    dependency.setImageMemoryBarriers(barriers);
    compat::pipelineBarrier(cmd, dependency);
}

void colorOnlyBarrier(const vk::raii::CommandBuffer& cmd, vk::Image color) {
    const vk::ImageMemoryBarrier2 barrier = hdrColorBarrier(color);
    vk::DependencyInfo dependency{};
    dependency.setImageMemoryBarriers(barrier);
    compat::pipelineBarrier(cmd, dependency);
}

// El renderizado sobre la imagen HDR (cargada) con el depth en solo lectura.
// Sin copia ni movimiento: rendering apunta a sus propios adjuntos.
struct HdrRendering {
    vk::RenderingAttachmentInfo color{};
    vk::RenderingAttachmentInfo depth{};
    vk::RenderingInfo rendering{};

    HdrRendering(vk::ImageView color_view, vk::ImageView depth_view, vk::Extent2D extent) {
        color.imageView = color_view;
        color.imageLayout = vk::ImageLayout::eColorAttachmentOptimal;
        color.loadOp = vk::AttachmentLoadOp::eLoad;
        color.storeOp = vk::AttachmentStoreOp::eStore;
        depth.imageView = depth_view;
        depth.imageLayout = compat::depthReadOnlyLayout();
        depth.loadOp = vk::AttachmentLoadOp::eLoad;
        depth.storeOp = vk::AttachmentStoreOp::eNone;
        rendering.renderArea = vk::Rect2D{vk::Offset2D{0, 0}, extent};
        rendering.layerCount = 1;
        rendering.setColorAttachments(color);
        rendering.pDepthAttachment = &depth;
    }
    HdrRendering(const HdrRendering&) = delete;
    HdrRendering& operator=(const HdrRendering&) = delete;
};
}  // namespace

void VulkanRenderer::createTransparentFog() {
    transparent_fog_.create(device_, kMaxFramesInFlight);
    transparent_fog_.bindSky(device_, *ibl_probe_.irradianceBuffer().handle());
    if (!device_.compatMode()) transparent_fog_.bindVolume(device_, air_volume_.sampler(), air_volume_.view());
    // Las pasadas enlazan el set ellas mismas (el ultimo de su layout); el
    // vidrio y los .crshader transparentes, recordGlassPass.
    particle_pass_.setFog(&transparent_fog_);
    sprite_pass_.setFog(&transparent_fog_);
    vfx_pass_.setFog(&transparent_fog_);
    water_pass_.setFog(&transparent_fog_);
}

void VulkanRenderer::destroyTransparents() {
    oit_pass_.destroy();
    oit_failed_ = false;
    oit_wanted_extent_ = vk::Extent2D{0, 0};
    particle_pass_.setFog(nullptr);
    sprite_pass_.setFog(nullptr);
    vfx_pass_.setFog(nullptr);
    water_pass_.setFog(nullptr);
    transparent_fog_.destroy();
}

void VulkanRenderer::applyTransparents() {
    // OIT (render.Oit): la pasada, sus pipelines y sus destinos (crecen con la
    // vista mas grande que los pidio en oitUsable). Al apagarlo se sueltan
    // los destinos (unos 10 bytes por pixel).
    if (!oit_requested_ || device_.compatMode()) {
        if (oit_pass_.hasTargets()) {
            device_.waitIdle();
            oit_pass_.destroy();
            oit_wanted_extent_ = vk::Extent2D{0, 0};
        }
        return;
    }
    if (oit_failed_ || scene_color_.format() == vk::Format::eUndefined) return;
    const bool need_targets =
        oit_wanted_extent_.width > 0 && oit_wanted_extent_.height > 0 && oit_pass_.needsTargets(oit_wanted_extent_);
    if (oit_pass_.ready() && particle_pass_.oitReady() && !need_targets) return;
    try {
        if (!oit_pass_.ready()) {
            oit_pass_.create(device_, scene_color_.format());
            // Sin la pasada de VFX (o si falla su pipeline) los VFX van sin OIT.
            vfx_pass_.ensureOitPipelines();
        }
        // (Tambien si la pasada de particulas se rehizo: su pipeline del OIT.)
        if (!particle_pass_.oitReady()) particle_pass_.createOitPipeline(device_);
        if (!particle_pass_.oitReady()) throw std::runtime_error("sin el pipeline de las particulas");
        if (need_targets) {
            device_.waitIdle();  // los destinos anteriores pueden estar en uso
            oit_pass_.createTargets(device_, oit_wanted_extent_);
        }
    } catch (const std::exception& e) {
        oit_failed_ = true;
        oit_pass_.destroy();
        std::cerr << "[Vulkan] Sin OIT (render.Oit): " << e.what() << "\n";
    }
}

void VulkanRenderer::updateTransparentFog(std::uint32_t frame_index, const GpuCamera& camera,
                                          const GpuLights& lights) {
    if (!transparent_fog_.ready()) return;
    int mode = transparent_fog_mode_;
    const bool in_volume = volumetricActive();
    if (in_volume) {
        // Lo opaco de detras lleva el volumen del aire: lo de delante tambien.
        mode = static_cast<int>(TransparentFogMode::Froxels);
    } else {
        // Sin volumen (o en el modo compatible), solo la niebla analitica. Y si
        // la escena usa lo que solo sabe la comun (altura base o color), esa.
        mode = std::min(mode, static_cast<int>(TransparentFogMode::Analytic));
        const bool plain = lights.fog_range.w == 0.0f && lights.fog_color.x == 1.0f && lights.fog_color.y == 1.0f &&
                           lights.fog_color.z == 1.0f;
        if (post_.fog_density > 0.0f && !plain) mode = static_cast<int>(TransparentFogMode::Analytic);
    }

    GpuTransparentFog fog{};
    fog.inverse_view_projection = camera.inverse_view_projection;
    fog.camera = core::Vec4{camera.position.x, camera.position.y, camera.position.z, static_cast<float>(mode)};
    // Las vistas del editor sin luz no llevan niebla (como lo opaco).
    const SceneDrawMode draw_mode = drawModeNow();
    const bool flat = draw_mode == SceneDrawMode::Unlit || draw_mode == SceneDrawMode::Wireframe ||
                      lightmapDebugView() > 0;
    // Densidad y caida como heightFog (lighting.frag): 0.08 si no hay caida.
    fog.fog = core::Vec4{lights.clouds.y, lights.clouds.z > 0.0f ? lights.clouds.z : 0.08f, lights.fog_range.w,
                         flat ? 1.0f : 0.0f};
    // Color de la niebla: el halo hacia el sol y el minimo nocturno de
    // lighting.frag, ya en lineal (toLinear = pow 2.2).
    const auto linear = [](float c) { return std::pow(std::max(c, 0.0f), 2.2f); };
    const float sun_height = lights.sky_sun.y;
    const float edge = std::clamp((sun_height + 0.05f) / 0.15f, 0.0f, 1.0f);
    const float halo = lights.sun_direction_intensity.w * 0.35f * edge * edge * (3.0f - 2.0f * edge);
    fog.sun = core::Vec4{lights.sky_sun.x, lights.sky_sun.y, lights.sky_sun.z, lights.fog_range.x};
    fog.sun_halo = core::Vec4{linear(lights.sun_color_ambient.x) * halo, linear(lights.sun_color_ambient.y) * halo,
                              linear(lights.sun_color_ambient.z) * halo, lights.fog_range.y};
    const float night = lights.sun_color_ambient.w * 0.05f;
    fog.night = core::Vec4{linear(lights.ambient_color.x) * night, linear(lights.ambient_color.y) * night,
                           linear(lights.ambient_color.z) * night, 0.0f};
    const float width = static_cast<float>(std::max(render_extent_.width, 1u));
    const float height = static_cast<float>(std::max(render_extent_.height, 1u));
    fog.screen = core::Vec4{1.0f / width, 1.0f / height, width, height};
    fog.froxels = lights.air_volume;
    fog.froxels.w = 0.0f;
    if (fire_nearest_ >= 0.0f) {
        // (Entero: desde donde hay; decimales: hasta donde, transparentFireRange.)
        const float nearest = std::floor(std::min(fire_nearest_, 60000.0f));
        const float ratio = std::max(1000.0f * fire_volumes_.reach(), 1.0f) / std::max(nearest, 0.5f);
        fog.froxels.w = nearest + 1.0f + std::clamp(std::log2(std::max(ratio, 1.0f)) / 16.0f, 0.0f, 0.98f);
    }
    if (fire_volumes_.ready()) transparent_fog_.bindFire(device_, frame_index, fire_volumes_.sampler(), fire_volumes_.result());
    // Las nubes: lo que queda mas cerca que la capa no las lee.
    float nearest_cloud = 0.0f;
    if (lights.clouds.x > 0.5f) {
        const float altitude = camera.position.y + static_cast<float>(world_origin_[1]);
        const float bottom = std::max(cloud_settings_.bottom, 0.0f);
        const float top = bottom + std::max(cloud_settings_.thickness, 100.0f);
        nearest_cloud = 1.0f + std::max(bottom - altitude, std::max(altitude - top, 0.0f));
    }
    // (Mas de medio: el volumen vale. Con fuego, lo que se pase de 1, o lo negativo, es lo mas
    // clara que sale una llama: transparentFireTop.)
    const float film_top = fire_nearest_ >= 0.0f ? std::max(fire_volumes_.filmTop(), 0.0f) : 0.0f;
    fog.volumetric = core::Vec4{in_volume ? 1.0f + film_top : -film_top, nearest_cloud, camera.jitter.x * 0.5f,
                                camera.jitter.y * 0.5f};
    fog.tint = lights.fog_color;
    // Con camara ortografica la distancia es la profundidad (rayos paralelos).
    fog.forward = core::Vec4{-camera.view.m[0][2], -camera.view.m[1][2], -camera.view.m[2][2],
                             camera.projection.m[2][3] == 0.0f ? 1.0f : 0.0f};
    psxTransparentFog(fog);
    transparent_fog_.write(frame_index, fog);
}

void VulkanRenderer::bindTransparentFog(const vk::raii::CommandBuffer& cmd, vk::PipelineLayout layout,
                                        std::uint32_t set, std::uint32_t frame_index) const {
    if (!transparent_fog_.ready()) return;
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, layout, set, transparent_fog_.set(frame_index), nullptr);
}

// --- Orden comun entre familias (render.TransparentSort) ---

float VulkanRenderer::glassDrawDistance(const GlassDraw& glass, const TransparentSortKey& key) const {
    const ActorDraw& draw = *glass.actor;
    // El arma en primera persona (RM-capas), delante de todo (en ortografica
    // la profundidad puede ser negativa: la menor clave posible).
    if (draw.viewmodel) return std::numeric_limits<float>::lowest();
    core::Vec3 center = draw.bounds_center;
    if (draw.per_submesh) {
        const core::Aabb& box = lod0Box(draw, glass.submesh);
        center = (box.min + box.max) * 0.5f;
    }
    return key(center);
}

void VulkanRenderer::recordSortedTransparents(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index,
                                              bool glass_on, bool sprites_on, bool particles_on, bool vfx_on) {
    const vk::Extent2D extent = scene_color_.extent();
    if (extent.width == 0 || extent.height == 0) return;
    // La clave de todas las familias: distancia a la camara, o profundidad
    // con una camara ortografica (2D: lo coplanar empata, orden de siempre).
    const TransparentSortKey key = TransparentSortKey::fromView(camera_position_, camera_view_, camera_orthographic_);

    // --- Cada familia se prepara antes (fuera de cualquier renderizado: la
    // oclusion del vidrio y la simulacion de los VFX son compute y la copia
    // de la escena una transferencia) ---
    std::vector<float> glass_keys;
    std::vector<float> sprite_keys;
    std::vector<float> vfx_keys;
    const bool glass_ready = glass_on && prepareGlassDraws(cmd, frame_index);
    if (glass_ready) {
        glass_keys.reserve(glass_draws_.size());
        for (const GlassDraw& glass : glass_draws_) glass_keys.push_back(glassDrawDistance(glass, key));
    }
    // Con el jitter del TAA, como lo opaco (como recordSpritePass y recordParticlePass),
    // y solo los sprites y las particulas de las capas que ve esta vista (RM2-capas).
    SpriteDrawList visible_sprites;
    ParticleDrawList visible_particles;
    if (sprites_on &&
        sprite_pass_.prepare(device_, frame_index, visibleSprites(visible_sprites), current_jittered_view_projection_)) {
        sprite_pass_.batchDistances(frame_index, key, sprite_keys);
    }
    const bool vfx_ready = vfx_on && prepareVfxDraws(cmd, frame_index);
    if (vfx_ready) vfx_pass_.drawDistances(frame_index, key, vfx_keys);

    const std::vector<TransparentPiece> pieces = mergeTransparentPieces(glass_keys, sprite_keys, vfx_keys);
    const TransparentGaps gaps(pieces);
    std::vector<std::uint32_t> per_gap;
    const bool particles_ready =
        particles_on && particle_pass_.prepare(device_, frame_index, visibleParticles(visible_particles), camera_view_,
                                               current_jittered_view_projection_, &gaps, key);
    if (particles_ready) particle_pass_.gapCounts(frame_index, per_gap);
    const std::vector<TransparentRun> runs = planTransparentRuns(pieces, per_gap);
    if (runs.empty()) {
        // Revision: particulas o VFX solo de distorsion (nada en la imagen HDR).
        // recordDistortionPass usa el depth sin su propia barrera: cuenta con
        // la de recordParticlePass / recordVfxPass, que la ponen aunque no
        // dibujen nada; aqui tambien.
        if (particles_ready || vfx_ready) {
            transparentBarriers(cmd, *scene_color_.handle(), *gbuffer_.depth().handle());
        }
        return;
    }

    transparentBarriers(cmd, *scene_color_.handle(), *gbuffer_.depth().handle());
    const HdrRendering hdr(*scene_color_.view(), *gbuffer_.depth().view(), extent);

    // Todo en un mismo renderizado (los mismos destinos), salvo las copias
    // de la escena del vidrio (una transferencia: fuera).
    compat::beginRendering(cmd, hdr.rendering);
    int copies = glass_ready ? 1 : 0;  // prepareGlassDraws ya copio
    bool drawn_since_copy = false;
    for (const TransparentRun& run : runs) {
        switch (run.family) {
        case TransparentFamily::Glass:
            if (drawn_since_copy && copies < kMaxGlassCopies) {
                compat::endRendering(cmd);
                copySceneForTransparency(cmd);
                ++copies;
                compat::beginRendering(cmd, hdr.rendering);
            }
            drawGlassRange(cmd, frame_index, run.first, run.count);
            break;
        case TransparentFamily::Sprites:
            sprite_pass_.recordBatches(cmd, frame_index, extent, run.first, run.count);
            break;
        case TransparentFamily::Particles:
            particle_pass_.recordGap(cmd, frame_index, extent, run.first);
            break;
        case TransparentFamily::Vfx:
            vfx_pass_.recordDrawRange(cmd, frame_index, extent, run.first, run.count);
            break;
        }
        drawn_since_copy = true;
    }
    compat::endRendering(cmd);
}

// --- OIT de las particulas y los VFX (render.Oit) ---

bool VulkanRenderer::oitUsable(vk::Extent2D extent) {
    if (!oit_requested_ || device_.compatMode() || oit_failed_ || extent.width == 0 || extent.height == 0) {
        return false;
    }
    if (oit_pass_.ready() && particle_pass_.oitReady() && !oit_pass_.needsTargets(extent)) return true;
    // Se crea (o crece) al empezar el frame siguiente (applyTransparents): este
    // va sin OIT.
    oit_wanted_extent_ = vk::Extent2D{std::max(oit_wanted_extent_.width, extent.width),
                                      std::max(oit_wanted_extent_.height, extent.height)};
    return false;
}

void VulkanRenderer::recordOitTransparents(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index,
                                           bool particles_on, bool vfx_on) {
    const vk::Extent2D extent = scene_color_.extent();
    if (extent.width == 0 || extent.height == 0) return;
    // Prepare fuera de cualquier renderizado (la simulacion de los VFX es
    // compute). Con el jitter del TAA, como lo opaco (como recordParticlePass),
    // y solo las particulas de las capas que ve esta vista (RM2-capas).
    ParticleDrawList visible_particles;
    const bool particles = particles_on && particle_pass_.prepare(device_, frame_index, visibleParticles(visible_particles),
                                                                  camera_view_, current_jittered_view_projection_);
    const bool vfx = vfx_on && prepareVfxDraws(cmd, frame_index);
    if (!particles && !vfx) return;
    const bool vfx_oit = vfx && vfx_pass_.oitReady();

    transparentBarriers(cmd, *scene_color_.handle(), *gbuffer_.depth().handle());
    const HdrRendering hdr(*scene_color_.view(), *gbuffer_.depth().view(), extent);

    // 1) Los VFX opacos, antes (no escriben depth: lo de mezcla alfa que va
    // delante se compone encima; uno opaco delante del humo queda detras).
    if (vfx_oit && vfx_pass_.hasSubset(frame_index, VfxPass::OitSubset::Opaque)) {
        compat::beginRendering(cmd, hdr.rendering);
        vfx_pass_.recordDrawSubset(cmd, frame_index, extent, VfxPass::OitSubset::Opaque);
        compat::endRendering(cmd);
    }

    // 2) Lo de mezcla alfa y premultiplicada, sin orden, a los destinos del
    // OIT (con el depth de la escena: lo tapado no suma) y 3) su composicion.
    const bool oit_particles = particles && particle_pass_.hasAlpha(frame_index);
    const bool oit_vfx = vfx_oit && vfx_pass_.hasSubset(frame_index, VfxPass::OitSubset::Oit);
    if (oit_particles || oit_vfx) {
        oit_pass_.begin(cmd, extent, *gbuffer_.depth().view(), compat::depthReadOnlyLayout());
        if (oit_particles) particle_pass_.recordOit(cmd, frame_index, extent);
        if (oit_vfx) vfx_pass_.recordDrawSubset(cmd, frame_index, extent, VfxPass::OitSubset::Oit);
        oit_pass_.end(cmd);
        oit_pass_.composite(cmd, *scene_color_.handle(), *scene_color_.view(), extent);
    }

    // 4) Lo aditivo (no tapa: el orden da igual), encima como antes. Sin los
    // pipelines del OIT de los VFX, todos los VFX aqui, en su orden.
    const bool additive_vfx = vfx_oit ? vfx_pass_.hasSubset(frame_index, VfxPass::OitSubset::Additive) : vfx;
    colorOnlyBarrier(cmd, *scene_color_.handle());
    compat::beginRendering(cmd, hdr.rendering);
    if (particles) particle_pass_.recordAdditive(cmd, frame_index, extent);
    if (additive_vfx) {
        if (vfx_oit) {
            vfx_pass_.recordDrawSubset(cmd, frame_index, extent, VfxPass::OitSubset::Additive);
        } else {
            vfx_pass_.recordDraw(cmd, frame_index, extent);
        }
    }
    compat::endRendering(cmd);
}

}  // namespace cramion::gfx
