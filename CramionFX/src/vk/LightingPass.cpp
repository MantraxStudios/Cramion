#include "CramionFX/vk/VulkanCompat.h"
#include "CramionFX/vk/PipelineBatch.h"
#include "CramionFX/vk/LightingPass.h"

#include "CramionFX/vk/GBuffer.h"
#include "CramionFX/vk/VulkanDevice.h"
#include "CramionFX/vk/VulkanShader.h"

#include <array>
#include <optional>
#include <iostream>
#include <vector>

namespace cramion::gfx {

void LightingPass::create(const VulkanDevice& device, vk::Format color_format) {
    destroy();

    // --- Muestreador del G-buffer ---
    // Filtrado lineal y bordes fijados: la pasada lee exactamente un texel por
    // pixel, pero el modo clamp evita artefactos en los bordes de la pantalla.
    vk::SamplerCreateInfo sampler_info{};
    sampler_info.magFilter = vk::Filter::eLinear;
    sampler_info.minFilter = vk::Filter::eLinear;
    sampler_info.mipmapMode = vk::SamplerMipmapMode::eNearest;
    sampler_info.addressModeU = vk::SamplerAddressMode::eClampToEdge;
    sampler_info.addressModeV = vk::SamplerAddressMode::eClampToEdge;
    sampler_info.addressModeW = vk::SamplerAddressMode::eClampToEdge;
    sampler_info.borderColor = vk::BorderColor::eFloatOpaqueBlack;

    sampler_ = vk::raii::Sampler(device.handle(), sampler_info);

    // --- Descriptores ---
    compat_ = device.compatMode();
    std::array<vk::DescriptorSetLayoutBinding, 36> bindings{};

    bindings[0].binding = 0;
    bindings[0].descriptorType = vk::DescriptorType::eUniformBuffer;
    bindings[0].descriptorCount = 1;
    bindings[0].stageFlags = vk::ShaderStageFlagBits::eFragment;

    // Bindings 1 y 2: albedo y normales. Binding 3: la profundidad, de la que
    // el shader deduce la posicion del mundo.
    for (std::uint32_t i = 0; i < 3; ++i) {
        bindings[1 + i].binding = 1 + i;
        bindings[1 + i].descriptorType = vk::DescriptorType::eCombinedImageSampler;
        bindings[1 + i].descriptorCount = 1;
        bindings[1 + i].stageFlags = vk::ShaderStageFlagBits::eFragment;
    }

    bindings[4].binding = 4;
    bindings[4].descriptorType = vk::DescriptorType::eUniformBuffer;
    bindings[4].descriptorCount = 1;
    bindings[4].stageFlags = vk::ShaderStageFlagBits::eFragment;

    // Binding 5: array de mapas de sombra (muestreador de comparacion).
    bindings[5].binding = 5;
    bindings[5].descriptorType = vk::DescriptorType::eCombinedImageSampler;
    bindings[5].descriptorCount = 1;
    bindings[5].stageFlags = vk::ShaderStageFlagBits::eFragment;

    // Binding 6: matrices y cortes de las cascadas.
    bindings[6].binding = 6;
    bindings[6].descriptorType = vk::DescriptorType::eUniformBuffer;
    bindings[6].descriptorCount = 1;
    bindings[6].stageFlags = vk::ShaderStageFlagBits::eFragment;

    // Bindings 7 y 8: mapas de sombra de los focos y de las caras de las luces
    // puntuales. Binding 9: sus matrices.
    for (std::uint32_t binding = 7; binding <= 8; ++binding) {
        bindings[binding].binding = binding;
        bindings[binding].descriptorType = vk::DescriptorType::eCombinedImageSampler;
        bindings[binding].descriptorCount = 1;
        bindings[binding].stageFlags = vk::ShaderStageFlagBits::eFragment;
    }

    bindings[9].binding = 9;
    bindings[9].descriptorType = vk::DescriptorType::eUniformBuffer;
    bindings[9].descriptorCount = 1;
    bindings[9].stageFlags = vk::ShaderStageFlagBits::eFragment;

    // Binding 10: oclusion ambiental de pantalla (SSAO).
    bindings[10].binding = 10;
    bindings[10].descriptorType = vk::DescriptorType::eCombinedImageSampler;
    bindings[10].descriptorCount = 1;
    bindings[10].stageFlags = vk::ShaderStageFlagBits::eFragment;

    // Binding 11: LUT del cielo fisico.
    bindings[11].binding = 11;
    bindings[11].descriptorType = vk::DescriptorType::eCombinedImageSampler;
    bindings[11].descriptorCount = 1;
    bindings[11].stageFlags = vk::ShaderStageFlagBits::eFragment;

    // Binding 12: G-buffer de material (emision + metalicidad).
    // Bindings 13 y 14: IBL, entorno prefiltrado (cubo) y LUT de la BRDF.
    for (std::uint32_t binding = 12; binding <= 14; ++binding) {
        bindings[binding].binding = binding;
        bindings[binding].descriptorType = vk::DescriptorType::eCombinedImageSampler;
        bindings[binding].descriptorCount = 1;
        bindings[binding].stageFlags = vk::ShaderStageFlagBits::eFragment;
    }

    // Binding 15: irradiancia del entorno en armonicos esfericos.
    bindings[15].binding = 15;
    bindings[15].descriptorType = vk::DescriptorType::eStorageBuffer;
    bindings[15].descriptorCount = 1;
    bindings[15].stageFlags = vk::ShaderStageFlagBits::eFragment;

    // Binding 16: iluminacion global de pantalla (media resolucion).
    bindings[16].binding = 16;
    bindings[16].descriptorType = vk::DescriptorType::eCombinedImageSampler;
    bindings[16].descriptorCount = 1;
    bindings[16].stageFlags = vk::ShaderStageFlagBits::eFragment;

    // Binding 17: reflejos de pantalla (SSR).
    bindings[17].binding = 17;
    bindings[17].descriptorType = vk::DescriptorType::eCombinedImageSampler;
    bindings[17].descriptorCount = 1;
    bindings[17].stageFlags = vk::ShaderStageFlagBits::eFragment;

    // Bindings 18 y 19: los dos cubos de la sonda de reflexion de la escena.
    // Binding 20: nubes volumetricas (media resolucion). Binding 21: mapa de
    // entorno HDR.
    // Binding 22: luz volumetrica (media resolucion). Binding 23: sombra de
    // las nubes sobre el suelo. Binding 24: las cascadas sin comparacion
    // (busqueda de lo que tapa de las sombras suaves).
    // Binding 25: sombras por rayos de las luces locales (rt_shadows.comp).
    // Binding 26: modelo de sombreado de Disney del G-buffer.
    // Bindings 27 y 28: la oclusion del cielo vista desde arriba (solo el
    // terreno y todo).
    for (std::uint32_t binding = 18; binding <= 28; ++binding) {
        bindings[binding].binding = binding;
        bindings[binding].descriptorType = vk::DescriptorType::eCombinedImageSampler;
        bindings[binding].descriptorCount = 1;
        bindings[binding].stageFlags = vk::ShaderStageFlagBits::eFragment;
    }
    // Bindings 29 y 30: las luces locales por clusteres (light_clusters.glsl):
    // cabecera + luces y las listas de cada cluster. Tambien en el modo
    // compatible (son buffers, no texturas).
    for (std::uint32_t binding = 29; binding <= 30; ++binding) {
        bindings[binding].binding = binding;
        bindings[binding].descriptorType = vk::DescriptorType::eStorageBuffer;
        bindings[binding].descriptorCount = 1;
        bindings[binding].stageFlags = vk::ShaderStageFlagBits::eFragment;
    }
    // Binding 31: los cubos de las sondas de reflexion colocadas (array de
    // cubos, ReflectionProbe::placedView). No en el modo compatible.
    bindings[31].binding = 31;
    bindings[31].descriptorType = vk::DescriptorType::eCombinedImageSampler;
    bindings[31].descriptorCount = 1;
    bindings[31].stageFlags = vk::ShaderStageFlagBits::eFragment;
    // Binding 32: la sombra del sol de las plantas y la hierba alta
    // (TerrainPass::plantShadowView). Tampoco en el modo compatible.
    bindings[32].binding = 32;
    bindings[32].descriptorType = vk::DescriptorType::eCombinedImageSampler;
    bindings[32].descriptorCount = 1;
    bindings[32].stageFlags = vk::ShaderStageFlagBits::eFragment;

    // Binding 33: el pipeline PSX (GpuPsx). Un uniform buffer: tambien en el
    // modo compatible.
    bindings[kPsxBinding].binding = kPsxBinding;
    bindings[kPsxBinding].descriptorType = vk::DescriptorType::eUniformBuffer;
    bindings[kPsxBinding].descriptorCount = 1;
    bindings[kPsxBinding].stageFlags = vk::ShaderStageFlagBits::eFragment;

    // Binding 34: los reflejos por rayos del barniz (VulkanRendererGlass.cpp).
    bindings[kCoatBinding].binding = kCoatBinding;
    bindings[kCoatBinding].descriptorType = vk::DescriptorType::eCombinedImageSampler;
    bindings[kCoatBinding].descriptorCount = 1;
    bindings[kCoatBinding].stageFlags = vk::ShaderStageFlagBits::eFragment;

    // Binding 35: profundidad y normal de cada texel de la GI (gi_guide.comp).
    bindings[kGiGuideBinding].binding = kGiGuideBinding;
    bindings[kGiGuideBinding].descriptorType = vk::DescriptorType::eCombinedImageSampler;
    bindings[kGiGuideBinding].descriptorCount = 1;
    bindings[kGiGuideBinding].stageFlags = vk::ShaderStageFlagBits::eFragment;

    // Modo compatible: sin los que el shader no declara (16 texturas).
    std::vector<vk::DescriptorSetLayoutBinding> used;
    for (const vk::DescriptorSetLayoutBinding& binding : bindings) {
        if (hasBinding(binding.binding)) used.push_back(binding);
    }
    vk::DescriptorSetLayoutCreateInfo set_layout_info{};
    set_layout_info.setBindings(used);
    set_layout_ = vk::raii::DescriptorSetLayout(device.handle(), set_layout_info);

    const vk::DescriptorSetLayout raw_set_layout = *set_layout_;

    vk::PipelineLayoutCreateInfo layout_info{};
    layout_info.setSetLayouts(raw_set_layout);
    pipeline_layout_ = vk::raii::PipelineLayout(device.handle(), layout_info);

    // --- Pipelines ---
    color_format_ = color_format;
    const vk::raii::ShaderModule fragment_module = shaders::loadModule(device, "lighting.frag.spv");
    PipelineBatch::into(pipeline_, [&] { return makePipeline(device, fragment_module, nullptr); });

    // La ligera: la misma con kLite = true (en el modo compatible el shader
    // ya es el ligero).
    if (!compat_) {
        const VkBool32 lite = VK_TRUE;
        const vk::SpecializationMapEntry entry{0, 0, sizeof(VkBool32)};
        vk::SpecializationInfo specialization{};
        specialization.setMapEntries(entry);
        specialization.dataSize = sizeof(VkBool32);
        specialization.pData = &lite;
        PipelineBatch::into(lite_pipeline_, [&] { return makePipeline(device, fragment_module, &specialization); });
    }
    // La del movil en Baja: kLite y kMobile (lighting.frag, mobileMain).
    {
        const std::array<VkBool32, 2> values = {VK_TRUE, VK_TRUE};
        const std::array<vk::SpecializationMapEntry, 2> entries = {
            vk::SpecializationMapEntry{0, 0, sizeof(VkBool32)}, vk::SpecializationMapEntry{1, sizeof(VkBool32), sizeof(VkBool32)}};
        vk::SpecializationInfo specialization{};
        specialization.setMapEntries(entries);
        specialization.dataSize = sizeof(values);
        specialization.pData = values.data();
        // Su propio shader (lighting_mobile.frag: solo mobileMain, sin el resto
        // del de siempre); sin el (shaders de antes), lighting.frag con kMobile.
        std::optional<vk::raii::ShaderModule> mobile_module;
        try {
            mobile_module.emplace(shaders::loadModule(device, "lighting_mobile.frag.spv"));
        } catch (const std::exception&) {
            mobile_module.reset();
        }
        PipelineBatch::into(mobile_pipeline_, [&] {
            return makePipeline(device, mobile_module ? *mobile_module : fragment_module, &specialization);
        });
        // UNLIT: la del modo Unlit del juego (lighting_unlit.frag: solo unlitMain). Sin el shader
        // (instalacion antigua), la del movil.
        try {
            const PipelineBatch::Optional optional;
            PipelineBatch::into(unlit_pipeline_, [&] {
                return makePipeline(device, shaders::loadModule(device, "lighting_unlit.frag.spv"), &specialization);
            });
        } catch (const std::exception& e) {
            std::cerr << "[Vulkan] Sin iluminacion Unlit (lighting_unlit.frag): " << e.what() << "\n";
            unlit_pipeline_ = nullptr;
        }
    }

    std::cout << "[Vulkan] Pipeline de iluminacion creado\n";
}

bool LightingPass::ensurePsx(const VulkanDevice& device) {
    if (!psx_tried_ && *pipeline_layout_) {
        psx_tried_ = true;
        // Las sombras del sol, las ligeras (kLite): a esta resolucion no se
        // distinguen de las de penumbra variable.
        const VkBool32 lite = VK_TRUE;
        const vk::SpecializationMapEntry entry{0, 0, sizeof(VkBool32)};
        vk::SpecializationInfo specialization{};
        specialization.setMapEntries(entry);
        specialization.dataSize = sizeof(VkBool32);
        specialization.pData = &lite;
        try {
            psx_pipeline_ = makePipeline(device, shaders::loadModule(device, "lighting_psx.frag.spv"), &specialization);
        } catch (const std::exception& e) {
            std::cerr << "[Vulkan] Sin la iluminacion del pipeline PSX (lighting_psx.frag): " << e.what() << "\n";
        }
    }
    return *psx_pipeline_ != nullptr;
}

vk::raii::Pipeline LightingPass::makePipeline(const VulkanDevice& device, const vk::raii::ShaderModule& fragment,
                                              const vk::SpecializationInfo* constants) const {
    const vk::raii::ShaderModule vertex = shaders::loadModule(device, "lighting.vert.spv");
    std::array<vk::PipelineShaderStageCreateInfo, 2> stages{};
    stages[0].stage = vk::ShaderStageFlagBits::eVertex;
    stages[0].module = *vertex;
    stages[0].pName = "main";
    stages[1].stage = vk::ShaderStageFlagBits::eFragment;
    stages[1].module = *fragment;
    stages[1].pName = "main";
    stages[1].pSpecializationInfo = constants;

    // El triangulo se genera en el vertex shader: no hay buffer de vertices.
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

    // Sin profundidad: cubre la pantalla entera.
    vk::PipelineDepthStencilStateCreateInfo depth_stencil{};
    depth_stencil.depthTestEnable = VK_FALSE;
    depth_stencil.depthWriteEnable = VK_FALSE;

    vk::PipelineColorBlendAttachmentState blend_attachment{};
    blend_attachment.blendEnable = VK_FALSE;
    blend_attachment.colorWriteMask =
        vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
        vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA;

    vk::PipelineColorBlendStateCreateInfo color_blend{};
    color_blend.setAttachments(blend_attachment);

    const std::array<vk::DynamicState, 2> dynamic_states = {vk::DynamicState::eViewport,
                                                            vk::DynamicState::eScissor};
    vk::PipelineDynamicStateCreateInfo dynamic_state{};
    dynamic_state.setDynamicStates(dynamic_states);

    vk::PipelineRenderingCreateInfo rendering_info{};
    rendering_info.setColorAttachmentFormats(color_format_);

    vk::GraphicsPipelineCreateInfo pipeline_info{};
    pipeline_info.pNext = &rendering_info;
    pipeline_info.setStages(stages);
    pipeline_info.pVertexInputState = &vertex_input;
    pipeline_info.pInputAssemblyState = &input_assembly;
    pipeline_info.pViewportState = &viewport_state;
    pipeline_info.pRasterizationState = &rasterization;
    pipeline_info.pMultisampleState = &multisample;
    pipeline_info.pDepthStencilState = &depth_stencil;
    pipeline_info.pColorBlendState = &color_blend;
    pipeline_info.pDynamicState = &dynamic_state;
    pipeline_info.layout = *pipeline_layout_;

    return compat::makeGraphicsPipeline(device, pipeline_info);
}

bool LightingPass::hasBinding(std::uint32_t binding) const {
    if (binding == kPsxBinding) return true;
    if (!compat_) return binding <= 32 || binding == kCoatBinding || binding == kGiGuideBinding;
    switch (binding) {
        case 19: case 21: case 22: case 24: case 25: case 26: case 27: case 28: case 31: return false;
        default: return binding <= 30;
    }
}

void LightingPass::destroy() {
    psx_pipeline_ = nullptr;
    psx_tried_ = false;
    unlit_pipeline_ = nullptr;  // UNLIT
    mobile_pipeline_ = nullptr;
    lite_pipeline_ = nullptr;
    pipeline_ = nullptr;
    pipeline_layout_ = nullptr;
    set_layout_ = nullptr;
    sampler_ = nullptr;
}

}  // namespace cramion::gfx
