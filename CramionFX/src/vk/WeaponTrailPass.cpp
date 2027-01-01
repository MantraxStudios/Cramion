#include "CramionFX/vk/VulkanCompat.h"
#include "CramionFX/vk/PipelineBatch.h"
#include "CramionFX/vk/WeaponTrailPass.h"

#include "CramionFX/vk/VulkanDevice.h"
#include "CramionFX/vk/VulkanShader.h"

#include <algorithm>
#include <array>
#include <cstddef>

namespace cramion::gfx {
namespace {

// Debe coincidir con weapon_trail_common.glsl.
struct PushConstants {
    core::Mat4 view_projection;
    core::Vec4 light;
    core::Vec4 screen;
};
static_assert(sizeof(PushConstants) <= 128);

constexpr vk::ShaderStageFlags kStages = vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment;

}  // namespace

void WeaponTrailPass::create(const VulkanDevice& device, vk::Format color_format, vk::Format distortion_format,
                             vk::Format depth_format, std::uint32_t frames_in_flight) {
    destroy();
    const vk::PushConstantRange push{kStages, 0, sizeof(PushConstants)};
    vk::PipelineLayoutCreateInfo layout_info{};
    layout_info.setPushConstantRanges(push);
    layout_ = vk::raii::PipelineLayout(device.handle(), layout_info);
    PipelineBatch::into(color_pipeline_, [&] { return createPipeline(device, color_format, depth_format, false); });
    PipelineBatch::into(distortion_pipeline_, [&] { return createPipeline(device, distortion_format, depth_format, true); });
    frames_.resize(frames_in_flight);
}

void WeaponTrailPass::destroy() {
    for (Frame& frame : frames_) frame.buffer.destroy();
    frames_.clear();
    color_pipeline_ = nullptr;
    distortion_pipeline_ = nullptr;
    layout_ = nullptr;
}

vk::raii::Pipeline WeaponTrailPass::createPipeline(const VulkanDevice& device, vk::Format format, vk::Format depth_format,
                                                   bool distortion) const {
    const vk::raii::ShaderModule vertex_module = shaders::loadModule(device, "weapon_trail.vert.spv");
    const vk::raii::ShaderModule fragment_module =
        shaders::loadModule(device, distortion ? "weapon_trail_distortion.frag.spv" : "weapon_trail.frag.spv");
    std::array<vk::PipelineShaderStageCreateInfo, 2> stages{};
    stages[0].stage = vk::ShaderStageFlagBits::eVertex;
    stages[0].module = *vertex_module;
    stages[0].pName = "main";
    stages[1].stage = vk::ShaderStageFlagBits::eFragment;
    stages[1].module = *fragment_module;
    stages[1].pName = "main";

    const vk::VertexInputBindingDescription binding{0, sizeof(WeaponTrailVertex), vk::VertexInputRate::eVertex};
    const std::array<vk::VertexInputAttributeDescription, 4> attributes = {{
        {0, 0, vk::Format::eR32G32B32A32Sfloat, offsetof(WeaponTrailVertex, position)},
        {1, 0, vk::Format::eR32G32B32A32Sfloat, offsetof(WeaponTrailVertex, color)},
        {2, 0, vk::Format::eR32G32B32A32Sfloat, offsetof(WeaponTrailVertex, along)},
        {3, 0, vk::Format::eR32Sfloat, offsetof(WeaponTrailVertex, seed)},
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

    // Color premultiplicado; el alfa acumula la opacidad (mascara reactiva del TAA y de FSR 3), como las particulas.
    vk::PipelineColorBlendAttachmentState blend{};
    blend.blendEnable = VK_TRUE;
    blend.srcColorBlendFactor = vk::BlendFactor::eOne;
    blend.dstColorBlendFactor = distortion ? vk::BlendFactor::eOne : vk::BlendFactor::eOneMinusSrcAlpha;
    blend.colorBlendOp = vk::BlendOp::eAdd;
    blend.srcAlphaBlendFactor = vk::BlendFactor::eOne;
    blend.dstAlphaBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha;
    blend.alphaBlendOp = vk::BlendOp::eAdd;
    blend.colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG;
    if (!distortion) blend.colorWriteMask |= vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA;
    vk::PipelineColorBlendStateCreateInfo color_blend{};
    color_blend.setAttachments(blend);
    const std::array<vk::DynamicState, 2> dynamic_states = {vk::DynamicState::eViewport, vk::DynamicState::eScissor};
    vk::PipelineDynamicStateCreateInfo dynamic_state{};
    dynamic_state.setDynamicStates(dynamic_states);
    vk::PipelineRenderingCreateInfo rendering_info{};
    rendering_info.setColorAttachmentFormats(format);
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

void WeaponTrailPass::prepare(const VulkanDevice& device, std::uint32_t frame, const std::vector<WeaponTrailVertex>& vertices) {
    if (frame >= frames_.size()) return;
    Frame& f = frames_[frame];
    f.count = static_cast<std::uint32_t>(vertices.size());
    f.distorts = std::any_of(vertices.begin(), vertices.end(),
                             [](const WeaponTrailVertex& v) { return v.distortion > 0.0f && v.strength > 0.0f; });
    if (vertices.empty()) return;
    const vk::DeviceSize bytes = sizeof(WeaponTrailVertex) * vertices.size();
    if (!f.buffer.isValid() || f.buffer.size() < bytes) {
        f.buffer.destroy();
        f.buffer.create(device, std::max<vk::DeviceSize>(bytes * 2, 256 * 1024), vk::BufferUsageFlagBits::eVertexBuffer,
                        vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
    }
    f.buffer.write(vertices.data(), bytes);
}

void WeaponTrailPass::record(const vk::raii::CommandBuffer& cmd, std::uint32_t frame, vk::Extent2D viewport,
                             const core::Mat4& view_projection, const core::Vec3& light, float seconds, bool distortion) const {
    if (frame >= frames_.size() || frames_[frame].count == 0) return;
    cmd.setViewport(0, vk::Viewport{0.0f, 0.0f, static_cast<float>(viewport.width), static_cast<float>(viewport.height), 0.0f, 1.0f});
    cmd.setScissor(0, vk::Rect2D{vk::Offset2D{0, 0}, viewport});
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, distortion ? *distortion_pipeline_ : *color_pipeline_);
    PushConstants push{};
    push.view_projection = view_projection;
    push.light = core::Vec4{light.x, light.y, light.z, seconds};
    push.screen = core::Vec4{static_cast<float>(viewport.height) / static_cast<float>(std::max(viewport.width, 1u)), 0.0f, 0.0f, 0.0f};
    cmd.pushConstants<PushConstants>(*layout_, kStages, 0, push);
    cmd.bindVertexBuffers(0, *frames_[frame].buffer.handle(), {0});
    cmd.draw(frames_[frame].count, 1, 0, 0);
}

}  // namespace cramion::gfx
