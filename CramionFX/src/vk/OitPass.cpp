#include "CramionFX/vk/VulkanCompat.h"
#include "CramionFX/vk/PipelineBatch.h"
#include "CramionFX/vk/OitPass.h"

#include "CramionFX/vk/VulkanDevice.h"
#include "CramionFX/vk/VulkanShader.h"

#include <algorithm>
#include <array>
#include <span>

namespace cramion::gfx {

namespace {

vk::ImageMemoryBarrier2 colorTransition(vk::Image image, vk::ImageLayout from, vk::ImageLayout to,
                                        vk::PipelineStageFlags2 src_stage, vk::AccessFlags2 src_access,
                                        vk::PipelineStageFlags2 dst_stage, vk::AccessFlags2 dst_access) {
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
    return barrier;
}

void barriers(const vk::raii::CommandBuffer& cmd, std::span<const vk::ImageMemoryBarrier2> list) {
    vk::DependencyInfo dependency{};
    dependency.setImageMemoryBarriers(list);
    compat::pipelineBarrier(cmd, dependency);
}

}  // namespace

vk::PipelineColorBlendAttachmentState OitPass::targetBlend() {
    vk::PipelineColorBlendAttachmentState blend{};
    blend.blendEnable = VK_TRUE;
    blend.srcColorBlendFactor = vk::BlendFactor::eOne;
    blend.dstColorBlendFactor = vk::BlendFactor::eOne;
    blend.colorBlendOp = vk::BlendOp::eAdd;
    blend.srcAlphaBlendFactor = vk::BlendFactor::eZero;
    blend.dstAlphaBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha;
    blend.alphaBlendOp = vk::BlendOp::eAdd;
    blend.colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                           vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA;
    return blend;
}

void OitPass::create(const VulkanDevice& device, vk::Format hdr_format) {
    destroy();
    vk::SamplerCreateInfo sampler_info{};
    sampler_info.magFilter = vk::Filter::eNearest;
    sampler_info.minFilter = vk::Filter::eNearest;
    sampler_info.addressModeU = vk::SamplerAddressMode::eClampToEdge;
    sampler_info.addressModeV = vk::SamplerAddressMode::eClampToEdge;
    sampler_info.addressModeW = vk::SamplerAddressMode::eClampToEdge;
    sampler_ = vk::raii::Sampler(device.handle(), sampler_info);

    const std::array<vk::DescriptorSetLayoutBinding, 2> bindings = {{
        {0, vk::DescriptorType::eCombinedImageSampler, 1, vk::ShaderStageFlagBits::eFragment},
        {1, vk::DescriptorType::eCombinedImageSampler, 1, vk::ShaderStageFlagBits::eFragment},
    }};
    vk::DescriptorSetLayoutCreateInfo set_info{};
    set_info.setBindings(bindings);
    set_layout_ = vk::raii::DescriptorSetLayout(device.handle(), set_info);
    const vk::DescriptorPoolSize size{vk::DescriptorType::eCombinedImageSampler, 2};
    vk::DescriptorPoolCreateInfo pool_info{};
    pool_info.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet;
    pool_info.maxSets = 1;
    pool_info.setPoolSizes(size);
    pool_ = vk::raii::DescriptorPool(device.handle(), pool_info);
    vk::DescriptorSetAllocateInfo alloc{};
    alloc.descriptorPool = *pool_;
    alloc.setSetLayouts(*set_layout_);
    vk::raii::DescriptorSets sets(device.handle(), alloc);
    set_ = std::move(sets.front());

    vk::PipelineLayoutCreateInfo layout_info{};
    layout_info.setSetLayouts(*set_layout_);
    layout_ = vk::raii::PipelineLayout(device.handle(), layout_info);

    // Triangulo de pantalla completa (lighting.vert, como FullscreenPass).
    const vk::raii::ShaderModule vertex_module = shaders::loadModule(device, "lighting.vert.spv");
    const vk::raii::ShaderModule fragment_module = shaders::loadModule(device, "oit_composite.frag.spv");
    std::array<vk::PipelineShaderStageCreateInfo, 2> stages{};
    stages[0].stage = vk::ShaderStageFlagBits::eVertex;
    stages[0].module = *vertex_module;
    stages[0].pName = "main";
    stages[1].stage = vk::ShaderStageFlagBits::eFragment;
    stages[1].module = *fragment_module;
    stages[1].pName = "main";
    vk::PipelineVertexInputStateCreateInfo vertex_input{};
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
    // Mezcla alfa del color; el alfa (mascara reactiva) suma la cobertura
    // como las particulas: a + destino * (1 - a).
    vk::PipelineColorBlendAttachmentState blend{};
    blend.blendEnable = VK_TRUE;
    blend.srcColorBlendFactor = vk::BlendFactor::eSrcAlpha;
    blend.dstColorBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha;
    blend.colorBlendOp = vk::BlendOp::eAdd;
    blend.srcAlphaBlendFactor = vk::BlendFactor::eOne;
    blend.dstAlphaBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha;
    blend.alphaBlendOp = vk::BlendOp::eAdd;
    blend.colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                           vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA;
    vk::PipelineColorBlendStateCreateInfo color_blend{};
    color_blend.setAttachments(blend);
    const std::array<vk::DynamicState, 2> dynamic_states = {vk::DynamicState::eViewport, vk::DynamicState::eScissor};
    vk::PipelineDynamicStateCreateInfo dynamic_state{};
    dynamic_state.setDynamicStates(dynamic_states);
    vk::PipelineRenderingCreateInfo rendering_info{};
    rendering_info.setColorAttachmentFormats(hdr_format);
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
    PipelineBatch::into(pipeline_, [&] { return compat::makeGraphicsPipeline(device, info, "oit_composite"); });
}

void OitPass::destroy() {
    pipeline_ = nullptr;
    layout_ = nullptr;
    set_ = nullptr;
    pool_ = nullptr;
    set_layout_ = nullptr;
    sampler_ = nullptr;
    accum_.destroy();
    weight_.destroy();
}

bool OitPass::needsTargets(vk::Extent2D extent) const {
    if (!hasTargets()) return true;
    const vk::Extent2D have = accum_.extent();
    return have.width < extent.width || have.height < extent.height;
}

void OitPass::createTargets(const VulkanDevice& device, vk::Extent2D extent) {
    const vk::Extent2D size{std::max(extent.width, hasTargets() ? accum_.extent().width : 1u),
                            std::max(extent.height, hasTargets() ? accum_.extent().height : 1u)};
    const vk::ImageUsageFlags usage = vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled;
    accum_.create(device, size, kAccumFormat, usage, vk::ImageAspectFlagBits::eColor, 1, vk::Format::eUndefined,
                  "OIT acumulado");
    weight_.create(device, size, kWeightFormat, usage, vk::ImageAspectFlagBits::eColor, 1,
                      vk::Format::eUndefined, "OIT peso");
    // Como textura desde el principio (begin los pasa a destino cada vez).
    device.submitOneTime([&](const vk::raii::CommandBuffer& cmd) {
        const std::array<vk::ImageMemoryBarrier2, 2> list = {
            colorTransition(*accum_.handle(), vk::ImageLayout::eUndefined, vk::ImageLayout::eShaderReadOnlyOptimal,
                            vk::PipelineStageFlagBits2::eTopOfPipe, vk::AccessFlagBits2::eNone,
                            vk::PipelineStageFlagBits2::eFragmentShader, vk::AccessFlagBits2::eShaderSampledRead),
            colorTransition(*weight_.handle(), vk::ImageLayout::eUndefined,
                            vk::ImageLayout::eShaderReadOnlyOptimal, vk::PipelineStageFlagBits2::eTopOfPipe,
                            vk::AccessFlagBits2::eNone, vk::PipelineStageFlagBits2::eFragmentShader,
                            vk::AccessFlagBits2::eShaderSampledRead)};
        barriers(cmd, list);
    });
    const std::array<vk::DescriptorImageInfo, 2> infos = {{
        {*sampler_, *accum_.view(), vk::ImageLayout::eShaderReadOnlyOptimal},
        {*sampler_, *weight_.view(), vk::ImageLayout::eShaderReadOnlyOptimal},
    }};
    for (std::uint32_t b = 0; b < 2; ++b) {
        vk::WriteDescriptorSet write{};
        write.dstSet = *set_;
        write.dstBinding = b;
        write.descriptorType = vk::DescriptorType::eCombinedImageSampler;
        write.setImageInfo(infos[b]);
        device.handle().updateDescriptorSets(write, nullptr);
    }
}

void OitPass::begin(const vk::raii::CommandBuffer& cmd, vk::Extent2D extent, vk::ImageView depth,
                    vk::ImageLayout depth_layout) const {
    // Lo de la vista anterior ya se leyo (composicion): se descarta.
    const std::array<vk::ImageMemoryBarrier2, 2> list = {
        colorTransition(*accum_.handle(), vk::ImageLayout::eUndefined, vk::ImageLayout::eColorAttachmentOptimal,
                        vk::PipelineStageFlagBits2::eFragmentShader, vk::AccessFlagBits2::eShaderSampledRead,
                        vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                        vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eColorAttachmentWrite),
        colorTransition(*weight_.handle(), vk::ImageLayout::eUndefined, vk::ImageLayout::eColorAttachmentOptimal,
                        vk::PipelineStageFlagBits2::eFragmentShader, vk::AccessFlagBits2::eShaderSampledRead,
                        vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                        vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eColorAttachmentWrite)};
    barriers(cmd, list);
    std::array<vk::RenderingAttachmentInfo, 2> colors{};
    colors[0].imageView = *accum_.view();
    colors[0].imageLayout = vk::ImageLayout::eColorAttachmentOptimal;
    colors[0].loadOp = vk::AttachmentLoadOp::eClear;
    colors[0].storeOp = vk::AttachmentStoreOp::eStore;
    colors[0].clearValue = vk::ClearValue{vk::ClearColorValue{0.0f, 0.0f, 0.0f, 1.0f}};  // a = lo que se ve de detras
    colors[1] = colors[0];
    colors[1].imageView = *weight_.view();
    colors[1].clearValue = vk::ClearValue{vk::ClearColorValue{0.0f, 0.0f, 0.0f, 0.0f}};
    vk::RenderingAttachmentInfo depth_attachment{};
    depth_attachment.imageView = depth;
    depth_attachment.imageLayout = depth_layout;
    depth_attachment.loadOp = vk::AttachmentLoadOp::eLoad;
    depth_attachment.storeOp = vk::AttachmentStoreOp::eNone;
    vk::RenderingInfo rendering_info{};
    rendering_info.renderArea = vk::Rect2D{vk::Offset2D{0, 0}, extent};
    rendering_info.layerCount = 1;
    rendering_info.setColorAttachments(colors);
    rendering_info.pDepthAttachment = &depth_attachment;
    compat::beginRendering(cmd, rendering_info);
}

void OitPass::end(const vk::raii::CommandBuffer& cmd) const {
    compat::endRendering(cmd);
    const std::array<vk::ImageMemoryBarrier2, 2> list = {
        colorTransition(*accum_.handle(), vk::ImageLayout::eColorAttachmentOptimal,
                        vk::ImageLayout::eShaderReadOnlyOptimal, vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                        vk::AccessFlagBits2::eColorAttachmentWrite, vk::PipelineStageFlagBits2::eFragmentShader,
                        vk::AccessFlagBits2::eShaderSampledRead),
        colorTransition(*weight_.handle(), vk::ImageLayout::eColorAttachmentOptimal,
                        vk::ImageLayout::eShaderReadOnlyOptimal, vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                        vk::AccessFlagBits2::eColorAttachmentWrite, vk::PipelineStageFlagBits2::eFragmentShader,
                        vk::AccessFlagBits2::eShaderSampledRead)};
    barriers(cmd, list);
}

void OitPass::composite(const vk::raii::CommandBuffer& cmd, vk::Image target_image, vk::ImageView target,
                        vk::Extent2D extent) const {
    // La imagen HDR sigue como destino: solo ordenar las escrituras.
    const std::array<vk::ImageMemoryBarrier2, 1> list = {colorTransition(
        target_image, vk::ImageLayout::eColorAttachmentOptimal, vk::ImageLayout::eColorAttachmentOptimal,
        vk::PipelineStageFlagBits2::eColorAttachmentOutput, vk::AccessFlagBits2::eColorAttachmentWrite,
        vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eColorAttachmentWrite)};
    barriers(cmd, list);
    vk::RenderingAttachmentInfo color{};
    color.imageView = target;
    color.imageLayout = vk::ImageLayout::eColorAttachmentOptimal;
    color.loadOp = vk::AttachmentLoadOp::eLoad;
    color.storeOp = vk::AttachmentStoreOp::eStore;
    vk::RenderingInfo rendering_info{};
    rendering_info.renderArea = vk::Rect2D{vk::Offset2D{0, 0}, extent};
    rendering_info.layerCount = 1;
    rendering_info.setColorAttachments(color);
    compat::beginRendering(cmd, rendering_info);
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *pipeline_);
    cmd.setViewport(0, vk::Viewport{0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height),
                                    0.0f, 1.0f});
    cmd.setScissor(0, vk::Rect2D{vk::Offset2D{0, 0}, extent});
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *layout_, 0, *set_, nullptr);
    cmd.draw(3, 1, 0, 0);
    compat::endRendering(cmd);
}

}  // namespace cramion::gfx
