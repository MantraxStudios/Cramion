// Reflejos del vidrio con trazado de rayos: la luna que se ve delante en cada
// pixel (glass_surface.frag guarda su normal y su profundidad) lanza un rayo
// contra la escena real (rt_reflections.comp con kGlass), y glass.frag pone ese
// reflejo en ella. Sin rayos, o en las lunas de detras, sigue como siempre:
// la pantalla, la sonda y el entorno.
//
// Y los del barniz de lo opaco (kCoat), con la misma imagen: la laca de un coche
// es otro cristal, liso, sobre una pintura que no lo es.

#include "CramionFX/vk/VulkanCompat.h"
#include "CramionFX/vk/VulkanRenderer.h"

#include <array>

namespace cramion::gfx {

namespace {

using Stage = vk::PipelineStageFlagBits2;
using Access = vk::AccessFlagBits2;
using Layout = vk::ImageLayout;

vk::ImageMemoryBarrier2 imageBarrier(const VulkanImage& image, vk::ImageAspectFlagBits aspect, Layout from, Layout to,
                                     vk::PipelineStageFlags2 src_stage, vk::AccessFlags2 src_access,
                                     vk::PipelineStageFlags2 dst_stage, vk::AccessFlags2 dst_access) {
    vk::ImageMemoryBarrier2 barrier{};
    barrier.srcStageMask = src_stage;
    barrier.srcAccessMask = src_access;
    barrier.dstStageMask = dst_stage;
    barrier.dstAccessMask = dst_access;
    barrier.oldLayout = from;
    barrier.newLayout = to;
    barrier.image = *image.handle();
    barrier.subresourceRange = vk::ImageSubresourceRange{aspect, 0, 1, 0, 1};
    return barrier;
}

void barriers(const vk::raii::CommandBuffer& cmd, vk::ArrayProxyNoTemporaries<const vk::ImageMemoryBarrier2> list) {
    vk::DependencyInfo dependency{};
    dependency.setImageMemoryBarriers(list);
    compat::pipelineBarrier(cmd, dependency);
}

// La imagen de los reflejos a ceros (a = 0: sin trazar), lista para glass.frag.
void clearReflection(const vk::raii::CommandBuffer& cmd, const VulkanImage& image) {
    constexpr auto kColor = vk::ImageAspectFlagBits::eColor;
    const vk::ImageMemoryBarrier2 before =
        imageBarrier(image, kColor, Layout::eUndefined, Layout::eTransferDstOptimal, Stage::eFragmentShader,
                     Access::eShaderSampledRead, Stage::eTransfer, Access::eTransferWrite);
    barriers(cmd, before);
    cmd.clearColorImage(*image.handle(), Layout::eTransferDstOptimal, vk::ClearColorValue{0.0f, 0.0f, 0.0f, 0.0f},
                        vk::ImageSubresourceRange{kColor, 0, 1, 0, 1});
    const vk::ImageMemoryBarrier2 after =
        imageBarrier(image, kColor, Layout::eTransferDstOptimal, Layout::eShaderReadOnlyOptimal, Stage::eTransfer,
                     Access::eTransferWrite, Stage::eFragmentShader, Access::eShaderSampledRead);
    barriers(cmd, after);
}

}  // namespace

bool VulkanRenderer::glassRaysNow() const {
    if (isolated() || device_.compatMode() || glass_reflection_.extent() != render_extent_ ||
        *skinned_pass_.glassSurfacePipeline() == nullptr) {
        return false;
    }
    return (rayTracingActive() && post_.reflections) || pathTraceReplacesLighting();
}

// Que modelos tienen algo transparente (glass_models_): una vez por version del
// modelo o de sus materiales.
void VulkanRenderer::updateGlassModels() {
    const std::size_t count = skinned_models_.size();
    glass_models_.resize(count, 0);
    glass_model_versions_.resize(count, UINT64_MAX);
    for (std::size_t m = 0; m < count; ++m) {
        const std::uint64_t version =
            static_cast<std::uint64_t>(modelRevision(static_cast<std::uint32_t>(m))) << 32 |
            (m < model_material_revision_.size() ? model_material_revision_[m] : 0u);
        if (glass_model_versions_[m] == version) continue;
        glass_model_versions_[m] = version;
        const SkinnedModel& model = skinned_models_[m];
        glass_models_[m] = std::any_of(model.submeshes().begin(), model.submeshes().end(), [&](const asset::SubMesh& submesh) {
            return submesh.material < model.materials().size() && model.materials()[submesh.material].transparent;
        }) ? 1 : 0;
    }
}

bool VulkanRenderer::rayTracedGlass(const SkinnedModel::Material& material) const {
    return material.transparent && !surfaceTransparent(material.surface_shader) &&
           ((material.shading >> SkinnedModel::kBlendShift) & 3u) == 0u &&
           (material.shading & SkinnedModel::kShadingUnlitBit) == 0u;
}

bool VulkanRenderer::rayTracedGlass(const GlassDraw& glass) const {
    // El del arma en primera persona no: su profundidad es la comprimida.
    if (glass.fade || glass.actor->viewmodel) return false;
    const SkinnedModel& model = skinned_models_[glass.actor->model];
    return rayTracedGlass(model.materials()[model.submeshes()[glass.submesh].material]);
}

vk::Extent2D VulkanRenderer::glassTargetsExtent() const {
    return (glass_rays_wanted_ || coat_rays_wanted_) && (rt_targets_key_ & 1u) != 0 ? render_extent_ : vk::Extent2D{1, 1};
}

void VulkanRenderer::createGlassTargets() {
    if (device_.compatMode()) return;
    const vk::Extent2D extent = glassTargetsExtent();
    using Usage = vk::ImageUsageFlagBits;
    glass_surface_.create(device_, extent, SkinnedPass::kGlassSurfaceFormat, Usage::eColorAttachment | Usage::eSampled,
                          vk::ImageAspectFlagBits::eColor, 1, vk::Format::eUndefined, "GlassSurface");
    glass_depth_.create(device_, extent, device_.depthFormat(), Usage::eDepthStencilAttachment | Usage::eSampled,
                        vk::ImageAspectFlagBits::eDepth, 1, vk::Format::eUndefined, "GlassDepth");
    glass_reflection_.create(device_, extent, vk::Format::eR16G16B16A16Sfloat,
                             Usage::eStorage | Usage::eSampled | Usage::eTransferDst, vk::ImageAspectFlagBits::eColor, 1,
                             vk::Format::eUndefined, "GlassReflection");
    if (extent.width > 1 || extent.height > 1) skinned_pass_.ensureGlassSurfacePipeline(device_);
    // Los sets las tienen siempre puestas: con su layout y a ceros desde el principio.
    device_.submitOneTime([&](const vk::raii::CommandBuffer& cmd) {
        const std::array<vk::ImageMemoryBarrier2, 2> first = {
            imageBarrier(glass_surface_, vk::ImageAspectFlagBits::eColor, Layout::eUndefined,
                         Layout::eShaderReadOnlyOptimal, Stage::eTopOfPipe, Access::eNone, Stage::eComputeShader,
                         Access::eShaderSampledRead),
            imageBarrier(glass_depth_, vk::ImageAspectFlagBits::eDepth, Layout::eUndefined, compat::depthReadOnlyLayout(),
                         Stage::eTopOfPipe, Access::eNone, Stage::eFragmentShader | Stage::eComputeShader,
                         Access::eShaderSampledRead)};
        barriers(cmd, first);
        clearReflection(cmd, glass_reflection_);
    });
    glass_reflection_zero_ = true;
}

void VulkanRenderer::writeGlassTargets() {
    if (SkinnedPass::glassBindingCount() <= SkinnedPass::kGlassTracedBinding || glass_sets_.empty() ||
        glass_reflection_.extent().width == 0) {
        return;
    }
    const vk::DescriptorImageInfo reflection{*lighting_pass_.sampler(), *glass_reflection_.view(),
                                             Layout::eShaderReadOnlyOptimal};
    const vk::DescriptorImageInfo depth{*lighting_pass_.sampler(), *glass_depth_.view(), compat::depthReadOnlyLayout()};
    std::vector<vk::WriteDescriptorSet> writes;
    for (const vk::raii::DescriptorSet& set : glass_sets_) {
        for (std::uint32_t i = 0; i < 2; ++i) {
            vk::WriteDescriptorSet write{};
            write.dstSet = *set;
            write.dstBinding = SkinnedPass::kGlassTracedBinding + i;
            write.descriptorType = vk::DescriptorType::eCombinedImageSampler;
            write.setImageInfo(i == 0 ? reflection : depth);
            writes.push_back(write);
        }
    }
    for (const vk::raii::DescriptorSet& set : lighting_sets_) {
        vk::WriteDescriptorSet write{};
        write.dstSet = *set;
        write.dstBinding = LightingPass::kCoatBinding;
        write.descriptorType = vk::DescriptorType::eCombinedImageSampler;
        write.setImageInfo(reflection);
        writes.push_back(write);
    }
    device_.handle().updateDescriptorSets(writes, nullptr);
    if (!device_.rayTracingSupported()) return;
    RayTracing::GlassInputs inputs{};
    inputs.surface = *glass_surface_.view();
    inputs.depth = *glass_depth_.view();
    inputs.scene = *glass_source_.view();
    inputs.output = *glass_reflection_.view();
    inputs.sampler = *lighting_pass_.sampler();
    // El de la refraccion: trilineal.
    inputs.scene_sampler =
        *ssr_pyramids_.colorSampler() != vk::Sampler{} ? *ssr_pyramids_.colorSampler() : *lighting_pass_.sampler();
    ray_tracing_.setGlass(device_, inputs);
}

void VulkanRenderer::applyGlassTargets() {
    if (device_.compatMode() || glass_sets_.empty()) return;
    // Hay barniz si lo lleva algun material (los cuatro primeros bits son el modelo).
    constexpr std::uint32_t kModelMask = (1u << SkinnedModel::kBlendShift) - 1u;
    constexpr std::uint32_t kClearcoat = 1;  // disney_brdf.glsl
    for (std::size_t m = 0; m < skinned_models_.size() && !coat_rays_wanted_; ++m) {
        for (const SkinnedModel::Material& material : skinned_models_[m].materials()) {
            if ((material.shading & kModelMask) == kClearcoat && !material.transparent) coat_rays_wanted_ = true;
        }
    }
    if (glass_reflection_.extent() == glassTargetsExtent()) return;
    device_.waitIdle();  // los destinos anteriores pueden estar en uso
    createGlassTargets();
    writeGlassTargets();
}

bool VulkanRenderer::coatRaysNow() const {
    return coat_rays_wanted_ && !isolated() && !device_.compatMode() && rayTracingActive() && post_.reflections &&
           !pathTraceReplacesLighting() && glass_reflection_.extent() == render_extent_;
}

bool VulkanRenderer::recordCoatReflections(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index) {
    if (isolated() || !coat_rays_planned_) return false;
    if (!coatRaysNow()) {
        // Lo que iba a haber ya no: que la iluminacion no lea la del vidrio.
        if (!glass_reflection_zero_) clearReflection(cmd, glass_reflection_);
        glass_reflection_zero_ = true;
        return false;
    }
    constexpr auto kColor = vk::ImageAspectFlagBits::eColor;
    const vk::ImageMemoryBarrier2 to_rays =
        imageBarrier(glass_reflection_, kColor, Layout::eUndefined, Layout::eGeneral, Stage::eFragmentShader,
                     Access::eShaderSampledRead, Stage::eComputeShader, Access::eShaderStorageWrite);
    barriers(cmd, to_rays);
    // Lo que se ve en pantalla, de la imagen del frame anterior (como recordSsrPass).
    RayTracing::Push push{};
    push.previous_view_projection = scene_history_view_projection_;
    push.params = core::Vec4{static_cast<float>(noise_frame_ % 64), ssr_history_ready_ ? 1.0f : 0.0f, 0.0f, 0.0f};
    ray_tracing_.record(cmd, frame_index, RayTracing::Pass::CoatReflections, render_extent_, push);
    const vk::ImageMemoryBarrier2 to_lighting =
        imageBarrier(glass_reflection_, kColor, Layout::eGeneral, Layout::eShaderReadOnlyOptimal, Stage::eComputeShader,
                     Access::eShaderStorageWrite, Stage::eFragmentShader, Access::eShaderSampledRead);
    barriers(cmd, to_lighting);
    glass_reflection_zero_ = false;
    return true;
}

void VulkanRenderer::recordGlassReflections(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index) {
    if (device_.compatMode()) return;
    bool any = false;
    if (glassRaysNow()) {
        for (const GlassDraw& glass : glass_draws_) {
            if (rayTracedGlass(glass)) {
                any = true;
                break;
            }
        }
    }
    if (!any) {
        // La de otra vista (o de cuando habia rayos) no vale para esta.
        if (!glass_reflection_zero_) clearReflection(cmd, glass_reflection_);
        glass_reflection_zero_ = true;
        return;
    }

    // --- La luna de delante de cada pixel ---
    constexpr auto kColor = vk::ImageAspectFlagBits::eColor;
    constexpr auto kDepth = vk::ImageAspectFlagBits::eDepth;
    const vk::PipelineStageFlags2 depth_tests = Stage::eEarlyFragmentTests | Stage::eLateFragmentTests;
    const std::array<vk::ImageMemoryBarrier2, 2> to_targets = {
        imageBarrier(glass_surface_, kColor, Layout::eUndefined, Layout::eColorAttachmentOptimal, Stage::eComputeShader,
                     Access::eShaderSampledRead, Stage::eColorAttachmentOutput, Access::eColorAttachmentWrite),
        imageBarrier(glass_depth_, kDepth, Layout::eUndefined, Layout::eDepthAttachmentOptimal,
                     Stage::eFragmentShader | Stage::eComputeShader, Access::eShaderSampledRead, depth_tests,
                     Access::eDepthStencilAttachmentRead | Access::eDepthStencilAttachmentWrite)};
    barriers(cmd, to_targets);

    vk::RenderingAttachmentInfo color{};
    color.imageView = *glass_surface_.view();
    color.imageLayout = Layout::eColorAttachmentOptimal;
    color.loadOp = vk::AttachmentLoadOp::eDontCare;  // (solo se lee donde hay profundidad)
    color.storeOp = vk::AttachmentStoreOp::eStore;
    vk::RenderingAttachmentInfo depth{};
    depth.imageView = *glass_depth_.view();
    depth.imageLayout = Layout::eDepthAttachmentOptimal;
    depth.loadOp = vk::AttachmentLoadOp::eClear;
    depth.storeOp = vk::AttachmentStoreOp::eStore;
    depth.clearValue.depthStencil = vk::ClearDepthStencilValue{1.0f, 0};
    vk::RenderingInfo rendering{};
    rendering.renderArea = vk::Rect2D{vk::Offset2D{0, 0}, render_extent_};
    rendering.layerCount = 1;
    rendering.setColorAttachments(color);
    rendering.pDepthAttachment = &depth;
    compat::beginRendering(cmd, rendering);
    drawGlassRange(cmd, frame_index, 0, static_cast<std::uint32_t>(glass_draws_.size()), true);
    compat::endRendering(cmd);

    // --- Un rayo por pixel de vidrio ---
    const std::array<vk::ImageMemoryBarrier2, 3> to_rays = {
        imageBarrier(glass_surface_, kColor, Layout::eColorAttachmentOptimal, Layout::eShaderReadOnlyOptimal,
                     Stage::eColorAttachmentOutput, Access::eColorAttachmentWrite, Stage::eComputeShader,
                     Access::eShaderSampledRead),
        imageBarrier(glass_depth_, kDepth, Layout::eDepthAttachmentOptimal, compat::depthReadOnlyLayout(), depth_tests,
                     Access::eDepthStencilAttachmentWrite, Stage::eFragmentShader | Stage::eComputeShader,
                     Access::eShaderSampledRead),
        imageBarrier(glass_reflection_, kColor, Layout::eUndefined, Layout::eGeneral, Stage::eFragmentShader,
                     Access::eShaderSampledRead, Stage::eComputeShader, Access::eShaderStorageWrite)};
    barriers(cmd, to_rays);
    RayTracing::Push push{};
    // Lo que se ve en pantalla sale de la copia de ESTE frame (glass_source_).
    push.previous_view_projection = current_jittered_view_projection_;
    // Con el path tracing esa copia aun lleva el ruido de sus pocos caminos por
    // pixel (Ray Reconstruction va despues, y el reflejo no lo sabe quitar bien:
    // se mueve de otra forma que lo de detras): de un mip mas pequeno.
    push.params = core::Vec4{static_cast<float>(noise_frame_ % 64), 1.0f, pathTracingRealtimeNow() ? 1.5f : 0.0f, 0.0f};
    ray_tracing_.record(cmd, frame_index, RayTracing::Pass::GlassReflections, render_extent_, push);
    const vk::ImageMemoryBarrier2 to_glass =
        imageBarrier(glass_reflection_, kColor, Layout::eGeneral, Layout::eShaderReadOnlyOptimal, Stage::eComputeShader,
                     Access::eShaderStorageWrite, Stage::eFragmentShader, Access::eShaderSampledRead);
    barriers(cmd, to_glass);
    glass_reflection_zero_ = false;
    markPass(cmd, frame_index, "Reflejos del vidrio");
}

}  // namespace cramion::gfx
