#include "CramionFX/vk/VulkanCompat.h"
#include "CramionFX/vk/PipelineBatch.h"
#include "CramionFX/vk/ParticlePass.h"

#include "CramionFX/vk/OitPass.h"
#include "CramionFX/vk/TransparentFog.h"
#include "CramionFX/vk/VulkanDevice.h"
#include "CramionFX/vk/VulkanShader.h"

#include <algorithm>
#include <array>
#include <cstddef>

namespace cramion::gfx {

void ParticlePass::create(const VulkanDevice& device, vk::Format color_format,
                          vk::Format depth_format, std::uint32_t frames_in_flight) {
    destroy();

    // Set 0: la niebla de lo transparente (Cramion 3.0, particle.frag).
    fog_layout_ = TransparentFog::createSetLayout(device);
    vk::PipelineLayoutCreateInfo layout_info{};
    layout_info.setSetLayouts(*fog_layout_);
    layout_ = vk::raii::PipelineLayout(device.handle(), layout_info);

    PipelineBatch::into(alpha_pipeline_, [&] { return createPipeline(device, color_format, depth_format, false); });
    PipelineBatch::into(additive_pipeline_, [&] { return createPipeline(device, color_format, depth_format, true); });
    depth_format_ = depth_format;  // el pipeline del OIT, al primer uso
    PipelineBatch::into(distortion_pipeline_, [&] {
        return createPipeline(device, kDistortionFormat, depth_format, true, true);
    });

    buffers_.resize(frames_in_flight);
    alpha_counts_.assign(frames_in_flight, 0);
    additive_counts_.assign(frames_in_flight, 0);
    distortion_counts_.assign(frames_in_flight, 0);
}

void ParticlePass::destroy() {
    for (VulkanBuffer& buffer : buffers_) {
        buffer.destroy();
    }
    buffers_.clear();
    alpha_counts_.clear();
    additive_counts_.clear();
    distortion_counts_.clear();
    oit_pipeline_ = nullptr;
    distortion_pipeline_ = nullptr;
    additive_pipeline_ = nullptr;
    alpha_pipeline_ = nullptr;
    layout_ = nullptr;
    fog_layout_ = nullptr;
}

vk::raii::Pipeline ParticlePass::createPipeline(const VulkanDevice& device, vk::Format color_format,
                                                vk::Format depth_format, bool additive, bool distortion,
                                                bool oit) const {
    const vk::raii::ShaderModule vertex_module = shaders::loadModule(device, "particle.vert.spv");
    const vk::raii::ShaderModule fragment_module =
        shaders::loadModule(device, distortion ? "particle_distortion.frag.spv" : "particle.frag.spv");
    std::array<vk::PipelineShaderStageCreateInfo, 2> stages{};
    stages[0].stage = vk::ShaderStageFlagBits::eVertex;
    stages[0].module = *vertex_module;
    stages[0].pName = "main";
    stages[1].stage = vk::ShaderStageFlagBits::eFragment;
    stages[1].module = *fragment_module;
    stages[1].pName = "main";
    // particle.frag: 1 = aditiva (la niebla solo la apaga; constante 0) y,
    // con oit, la constante 1 (a los destinos del OIT; Cramion 3.0).
    const std::array<std::int32_t, 2> constants = {additive ? 1 : 0, oit ? 1 : 0};
    const std::array<vk::SpecializationMapEntry, 2> entries = {{
        {0, 0, sizeof(std::int32_t)},
        {1, sizeof(std::int32_t), sizeof(VkBool32)},
    }};
    vk::SpecializationInfo specialization{};
    specialization.mapEntryCount = oit ? 2u : 1u;
    specialization.pMapEntries = entries.data();
    specialization.dataSize = sizeof(constants);
    specialization.pData = constants.data();
    if (!distortion) stages[1].pSpecializationInfo = &specialization;

    const vk::VertexInputBindingDescription binding{0, sizeof(Vertex), vk::VertexInputRate::eVertex};
    const std::array<vk::VertexInputAttributeDescription, 3> attributes = {{
        {0, 0, vk::Format::eR32G32B32A32Sfloat, offsetof(Vertex, clip)},
        {1, 0, vk::Format::eR32G32B32A32Sfloat, offsetof(Vertex, color)},
        {2, 0, vk::Format::eR32G32Sfloat, offsetof(Vertex, uv)},
    }};
    vk::PipelineVertexInputStateCreateInfo vertex_input{};
    vertex_input.setVertexBindingDescriptions(binding);
    vertex_input.setVertexAttributeDescriptions(attributes);

    vk::PipelineInputAssemblyStateCreateInfo input_assembly{};
    input_assembly.topology = vk::PrimitiveTopology::eTriangleList;

    vk::PipelineViewportStateCreateInfo viewport_state{};
    viewport_state.viewportCount = 1;
    viewport_state.scissorCount = 1;

    vk::PipelineRasterizationStateCreateInfo rasterization{};
    rasterization.polygonMode = vk::PolygonMode::eFill;
    rasterization.cullMode = vk::CullModeFlagBits::eNone;
    rasterization.frontFace = vk::FrontFace::eCounterClockwise;
    rasterization.lineWidth = 1.0f;

    vk::PipelineMultisampleStateCreateInfo multisample{};
    multisample.rasterizationSamples = vk::SampleCountFlagBits::e1;

    vk::PipelineDepthStencilStateCreateInfo depth_stencil{};
    depth_stencil.depthTestEnable = VK_TRUE;
    depth_stencil.depthWriteEnable = VK_FALSE;
    depth_stencil.depthCompareOp = vk::CompareOp::eLessOrEqual;

    vk::PipelineColorBlendAttachmentState blend{};
    blend.blendEnable = VK_TRUE;
    blend.srcColorBlendFactor = vk::BlendFactor::eSrcAlpha;
    blend.dstColorBlendFactor = additive ? vk::BlendFactor::eOne : vk::BlendFactor::eOneMinusSrcAlpha;
    blend.colorBlendOp = vk::BlendOp::eAdd;
    // Alfa: la opacidad acumulada ("sobre": a + destino * (1 - a)), la mascara
    // reactiva del TAA y de FSR 3 (en la vista principal empieza a 0).
    blend.srcAlphaBlendFactor = vk::BlendFactor::eOne;
    blend.dstAlphaBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha;
    blend.alphaBlendOp = vk::BlendOp::eAdd;
    blend.colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                           vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA;
    if (distortion) {
        // Los desplazamientos se suman tal cual (RG, con signo).
        blend.srcColorBlendFactor = vk::BlendFactor::eOne;
        blend.dstColorBlendFactor = vk::BlendFactor::eOne;
        blend.colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG;
    }
    vk::PipelineColorBlendStateCreateInfo color_blend{};
    color_blend.setAttachments(blend);
    // OIT: los dos destinos, con la misma mezcla (OitPass::targetBlend).
    const std::array<vk::PipelineColorBlendAttachmentState, 2> oit_blends = {OitPass::targetBlend(),
                                                                             OitPass::targetBlend()};
    const std::array<vk::Format, 2> oit_formats = {OitPass::kAccumFormat, OitPass::kWeightFormat};
    if (oit) color_blend.setAttachments(oit_blends);

    const std::array<vk::DynamicState, 2> dynamic_states = {vk::DynamicState::eViewport,
                                                            vk::DynamicState::eScissor};
    vk::PipelineDynamicStateCreateInfo dynamic_state{};
    dynamic_state.setDynamicStates(dynamic_states);

    vk::PipelineRenderingCreateInfo rendering_info{};
    rendering_info.setColorAttachmentFormats(color_format);
    if (oit) rendering_info.setColorAttachmentFormats(oit_formats);
    rendering_info.depthAttachmentFormat = depth_format;

    vk::GraphicsPipelineCreateInfo info{};
    info.pNext = &rendering_info;
    info.setStages(stages);
    info.pVertexInputState = &vertex_input;
    info.pInputAssemblyState = &input_assembly;
    info.pViewportState = &viewport_state;
    info.pRasterizationState = &rasterization;
    info.pMultisampleState = &multisample;
    info.pDepthStencilState = &depth_stencil;
    info.pColorBlendState = &color_blend;
    info.pDynamicState = &dynamic_state;
    info.layout = *layout_;
    return compat::makeGraphicsPipeline(device, info);
}

bool ParticlePass::prepare(const VulkanDevice& device, std::uint32_t frame,
                           const ParticleDrawList& particles, const core::Mat4& view,
                           const core::Mat4& view_projection, const TransparentGaps* gaps,
                           const TransparentSortKey& key) {
    if (frame >= buffers_.size()) {
        return false;
    }
    if (gap_ranges_.size() < buffers_.size()) gap_ranges_.resize(buffers_.size());
    gap_ranges_[frame].clear();
    alpha_counts_[frame] = 0;
    additive_counts_[frame] = 0;
    distortion_counts_[frame] = 0;
    if (particles.empty()) {
        return false;
    }

    // Ejes derecho y arriba de la camara (filas de la matriz de vista).
    const core::Vec3 right = core::normalize(core::Vec3{view.m[0][0], view.m[1][0], view.m[2][0]});
    const core::Vec3 up = core::normalize(core::Vec3{view.m[0][1], view.m[1][1], view.m[2][1]});

    scratch_.clear();
    scratch_.reserve(particles.size() * 6);
    const auto expand = [&](const std::vector<ParticleInstance>& list) {
        static constexpr float kCorners[6][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, -1}, {1, 1}, {-1, 1}};
        for (const ParticleInstance& p : list) {
            if (p.color.w <= 0.0f || p.size <= 0.0f) {
                continue;
            }
            const float half = p.size * 0.5f;
            for (const auto& corner : kCorners) {
                const core::Vec3 world = p.position + right * (corner[0] * half) + up * (corner[1] * half);
                const core::Vec4 clip = view_projection * core::Vec4{world.x, world.y, world.z, 1.0f};
                scratch_.push_back(Vertex{{clip.x, clip.y, clip.z, clip.w},
                                          {p.color.x, p.color.y, p.color.z, p.color.w},
                                          {corner[0], corner[1]}});
            }
        }
    };
    // Cramion 3.0: por huecos (orden comun de lo transparente). Las que no se
    // ven (opacidad o tamano 0) no cuentan, como en expand.
    std::vector<ParticleInstance> sorted;
    const auto by_gap = [&](const std::vector<ParticleInstance>& list, bool additive) -> const std::vector<ParticleInstance>& {
        if (gaps == nullptr) return list;
        std::vector<ParticleInstance> visible;
        std::vector<std::uint32_t> gap_of;
        visible.reserve(list.size());
        gap_of.reserve(list.size());
        for (const ParticleInstance& p : list) {
            if (p.color.w <= 0.0f || p.size <= 0.0f) continue;
            visible.push_back(p);
            gap_of.push_back(gaps->gap(key(p.position)));
        }
        std::vector<std::uint32_t> order, first;
        bucketByGap(gap_of, gaps->count(), order, first);
        std::vector<GapRange>& ranges = gap_ranges_[frame];
        ranges.resize(gaps->count());
        const std::uint32_t base = static_cast<std::uint32_t>(scratch_.size());
        for (std::uint32_t g = 0; g < gaps->count(); ++g) {
            (additive ? ranges[g].additive_first : ranges[g].alpha_first) = base + first[g] * 6u;
            (additive ? ranges[g].additive_count : ranges[g].alpha_count) = (first[g + 1] - first[g]) * 6u;
        }
        sorted.clear();
        sorted.reserve(order.size());
        for (const std::uint32_t i : order) sorted.push_back(visible[i]);
        return sorted;
    };
    expand(by_gap(particles.alpha, false));
    const auto alpha_vertices = static_cast<std::uint32_t>(scratch_.size());
    expand(by_gap(particles.additive, true));
    const auto additive_vertices = static_cast<std::uint32_t>(scratch_.size()) - alpha_vertices;
    // Distorsion: en el color, xy = de su centro a la esquina en UV de
    // pantalla (interpolado da la posicion en el disco) y w = fuerza.
    for (const ParticleInstance& p : particles.distortion) {
        static constexpr float kCorners[6][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, -1}, {1, 1}, {-1, 1}};
        if (p.color.w == 0.0f || p.size <= 0.0f) {
            continue;
        }
        const core::Vec4 center = view_projection * core::Vec4{p.position.x, p.position.y, p.position.z, 1.0f};
        if (center.w <= 1e-3f) {
            continue;  // detras de la camara
        }
        const float half = p.size * 0.5f;
        for (const auto& corner : kCorners) {
            const core::Vec3 world = p.position + right * (corner[0] * half) + up * (corner[1] * half);
            const core::Vec4 clip = view_projection * core::Vec4{world.x, world.y, world.z, 1.0f};
            const float w = std::max(clip.w, 1e-3f);
            const float du = (clip.x / w - center.x / center.w) * 0.5f;
            const float dv = (clip.y / w - center.y / center.w) * 0.5f;
            scratch_.push_back(Vertex{{clip.x, clip.y, clip.z, clip.w}, {du, dv, 0.0f, p.color.w},
                                      {corner[0], corner[1]}});
        }
    }
    const auto distortion_vertices =
        static_cast<std::uint32_t>(scratch_.size()) - alpha_vertices - additive_vertices;
    if (scratch_.empty()) {
        return false;
    }

    const vk::DeviceSize bytes = sizeof(Vertex) * scratch_.size();
    VulkanBuffer& buffer = buffers_[frame];
    if (!buffer.isValid() || buffer.size() < bytes) {
        buffer.destroy();
        buffer.create(device, std::max<vk::DeviceSize>(bytes * 2, 256 * 1024),
                      vk::BufferUsageFlagBits::eVertexBuffer,
                      vk::MemoryPropertyFlagBits::eHostVisible |
                          vk::MemoryPropertyFlagBits::eHostCoherent);
    }
    buffer.write(scratch_.data(), bytes);
    alpha_counts_[frame] = alpha_vertices;
    additive_counts_[frame] = additive_vertices;
    distortion_counts_[frame] = distortion_vertices;
    return true;
}

void ParticlePass::record(const vk::raii::CommandBuffer& cmd, std::uint32_t frame,
                          vk::Extent2D viewport) const {
    if (frame >= buffers_.size() || alpha_counts_[frame] + additive_counts_[frame] == 0) {
        return;
    }
    cmd.setViewport(0, vk::Viewport{0.0f, 0.0f, static_cast<float>(viewport.width),
                                    static_cast<float>(viewport.height), 0.0f, 1.0f});
    cmd.setScissor(0, vk::Rect2D{vk::Offset2D{0, 0}, viewport});
    cmd.bindVertexBuffers(0, *buffers_[frame].handle(), {0});
    if (fog_ != nullptr && fog_->ready()) {
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *layout_, 0, fog_->set(frame), nullptr);
    }
    if (alpha_counts_[frame] > 0) {
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *alpha_pipeline_);
        cmd.draw(alpha_counts_[frame], 1, 0, 0);
    }
    if (additive_counts_[frame] > 0) {
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *additive_pipeline_);
        cmd.draw(additive_counts_[frame], 1, alpha_counts_[frame], 0);
    }
}

void ParticlePass::recordDistortion(const vk::raii::CommandBuffer& cmd, std::uint32_t frame,
                                    vk::Extent2D viewport) const {
    if (frame >= buffers_.size() || distortion_counts_[frame] == 0 || !buffers_[frame].isValid()) {
        return;
    }
    cmd.setViewport(0, vk::Viewport{0.0f, 0.0f, static_cast<float>(viewport.width),
                                    static_cast<float>(viewport.height), 0.0f, 1.0f});
    cmd.setScissor(0, vk::Rect2D{vk::Offset2D{0, 0}, viewport});
    cmd.bindVertexBuffers(0, *buffers_[frame].handle(), {0});
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *distortion_pipeline_);
    cmd.draw(distortion_counts_[frame], 1, alpha_counts_[frame] + additive_counts_[frame], 0);
}

void ParticlePass::gapCounts(std::uint32_t frame, std::vector<std::uint32_t>& out) const {
    out.clear();
    if (frame >= gap_ranges_.size()) return;
    for (const GapRange& range : gap_ranges_[frame]) out.push_back((range.alpha_count + range.additive_count) / 6u);
}

void ParticlePass::recordGap(const vk::raii::CommandBuffer& cmd, std::uint32_t frame, vk::Extent2D viewport,
                             std::uint32_t gap) const {
    if (frame >= buffers_.size() || frame >= gap_ranges_.size() || gap >= gap_ranges_[frame].size() ||
        !buffers_[frame].isValid()) {
        return;
    }
    const GapRange& range = gap_ranges_[frame][gap];
    if (range.alpha_count + range.additive_count == 0) return;
    cmd.setViewport(0, vk::Viewport{0.0f, 0.0f, static_cast<float>(viewport.width),
                                    static_cast<float>(viewport.height), 0.0f, 1.0f});
    cmd.setScissor(0, vk::Rect2D{vk::Offset2D{0, 0}, viewport});
    cmd.bindVertexBuffers(0, *buffers_[frame].handle(), {0});
    if (fog_ != nullptr && fog_->ready()) {
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *layout_, 0, fog_->set(frame), nullptr);
    }
    if (range.alpha_count > 0) {
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *alpha_pipeline_);
        cmd.draw(range.alpha_count, 1, range.alpha_first, 0);
    }
    if (range.additive_count > 0) {
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *additive_pipeline_);
        cmd.draw(range.additive_count, 1, range.additive_first, 0);
    }
}

void ParticlePass::createOitPipeline(const VulkanDevice& device) {
    if (oitReady() || !*layout_) return;
    PipelineBatch::into(oit_pipeline_, [&] {
        return createPipeline(device, OitPass::kAccumFormat, depth_format_, false, false, true);
    });
}

void ParticlePass::recordOit(const vk::raii::CommandBuffer& cmd, std::uint32_t frame, vk::Extent2D viewport) const {
    if (!oitReady() || frame >= buffers_.size() || alpha_counts_[frame] == 0 || !buffers_[frame].isValid()) return;
    cmd.setViewport(0, vk::Viewport{0.0f, 0.0f, static_cast<float>(viewport.width),
                                    static_cast<float>(viewport.height), 0.0f, 1.0f});
    cmd.setScissor(0, vk::Rect2D{vk::Offset2D{0, 0}, viewport});
    cmd.bindVertexBuffers(0, *buffers_[frame].handle(), {0});
    if (fog_ != nullptr && fog_->ready()) {
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *layout_, 0, fog_->set(frame), nullptr);
    }
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *oit_pipeline_);
    cmd.draw(alpha_counts_[frame], 1, 0, 0);
}

void ParticlePass::recordAdditive(const vk::raii::CommandBuffer& cmd, std::uint32_t frame,
                                  vk::Extent2D viewport) const {
    if (frame >= buffers_.size() || additive_counts_[frame] == 0 || !buffers_[frame].isValid()) return;
    cmd.setViewport(0, vk::Viewport{0.0f, 0.0f, static_cast<float>(viewport.width),
                                    static_cast<float>(viewport.height), 0.0f, 1.0f});
    cmd.setScissor(0, vk::Rect2D{vk::Offset2D{0, 0}, viewport});
    cmd.bindVertexBuffers(0, *buffers_[frame].handle(), {0});
    if (fog_ != nullptr && fog_->ready()) {
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *layout_, 0, fog_->set(frame), nullptr);
    }
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *additive_pipeline_);
    cmd.draw(additive_counts_[frame], 1, alpha_counts_[frame], 0);
}

}  // namespace cramion::gfx
