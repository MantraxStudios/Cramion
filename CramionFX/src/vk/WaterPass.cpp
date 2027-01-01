#include "CramionFX/vk/VulkanCompat.h"
#include "CramionFX/vk/PipelineBatch.h"
#include "CramionFX/vk/WaterPass.h"

#include "CramionFX/vk/GBuffer.h"
#include "CramionFX/vk/TransparentFog.h"
#include "CramionFX/vk/VoxelPass.h"
#include "CramionFX/vk/VulkanDevice.h"
#include "CramionFX/vk/VulkanShader.h"

#include <algorithm>
#include <cmath>

namespace cramion::gfx {

namespace {

struct GpuWaterUniform {
    core::Vec4 time_count{};     // x = tiempo, y = cuerpos, z = cuerpo con la camara dentro (-1), w = s desde el cuadro anterior (0 = no se sabe)
    core::Vec4 ripple{};         // ondas de lo que se mueve: x = 1 si hay; w = lo que llueve (0..1)
    core::Vec4 cascade_size{};   // lado de cada cascada del oceano (m)
    core::Vec4 cascade_slope{};  // varianza de la pendiente de cada cascada
    core::Vec4 ocean{};          // x choppiness, y altura significativa, z niveles del clipmap, w = calidad Baja (1)
    core::Vec4 ripple_window[WaterField::kRippleLevels]{};  // de aqui a `wash_window`: WaterFieldUniform
    core::Vec4 bed_window[WaterField::kMapLayers]{};
    core::Vec4 bed_plane[WaterField::kMapLayers]{};
    core::Vec4 level{};
    core::Vec4 lens{};
    core::Vec4 shore{};
    core::Vec4 shore_more{};
    core::Vec4 shore_window[kWaterShoreLevels]{};
    core::Vec4 wash_window[kWaterShoreLevels]{};
    core::Vec4 breeze{};         // rizado de lagos y rios: capa y escala del grande y del pequeno
    core::Vec4 breeze_gain{};
    GpuWaterBody bodies[kMaxWaterBodies];
};

struct GpuWaterPush {
    std::uint32_t body = 0;
    std::uint32_t mesh = 0;  // 0 lago, 1 oceano, 2 rio, 3 bloques
    std::uint32_t levels = 0;  // lago: niveles de la malla
    std::uint32_t pad = 0;
    core::Vec4 origin{};     // bloques: esquina de la seccion
};

struct GpuFftPush {
    std::uint32_t mode = 0;
    float time = 0.0f;
    float dt = 0.0f;
    float chop = 1.0f;
    float foam_threshold = 0.5f;
    float foam_decay = 0.25f;
    std::uint32_t reset = 1;
    float foam_amount = 1.0f;
};

// Clipmap del oceano: 128 x 128 celdas por nivel (el centro de 62 x 62 lo
// cubre el nivel anterior), 10 niveles: con 0.2 m en el primero, unos 6.5 km
// a cada lado en el ultimo, y su borde se estira hasta el horizonte.
constexpr std::int32_t kClipHalf = 64;
constexpr std::int32_t kClipHole = 31;
constexpr std::uint32_t kOceanLevels = 10;
constexpr vk::Format kFftFormat = vk::Format::eR32G32B32A32Sfloat;
constexpr vk::Format kOceanFormat = vk::Format::eR16G16B16A16Sfloat;

vk::ImageMemoryBarrier2 imageBarrier(vk::Image image, vk::ImageLayout from, vk::ImageLayout to,
                                     vk::PipelineStageFlags2 src_stage, vk::AccessFlags2 src_access,
                                     vk::PipelineStageFlags2 dst_stage, vk::AccessFlags2 dst_access,
                                     std::uint32_t base_mip, std::uint32_t mips, std::uint32_t layers) {
    vk::ImageMemoryBarrier2 b{};
    b.srcStageMask = src_stage;
    b.srcAccessMask = src_access;
    b.dstStageMask = dst_stage;
    b.dstAccessMask = dst_access;
    b.oldLayout = from;
    b.newLayout = to;
    b.image = image;
    b.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, base_mip, mips, 0, layers};
    return b;
}

void barriers(const vk::raii::CommandBuffer& cmd, const std::vector<vk::ImageMemoryBarrier2>& images,
              bool compute_memory = false) {
    vk::DependencyInfo dependency{};
    dependency.setImageMemoryBarriers(images);
    vk::MemoryBarrier2 memory{};
    if (compute_memory) {
        memory.srcStageMask = vk::PipelineStageFlagBits2::eComputeShader;
        memory.srcAccessMask = vk::AccessFlagBits2::eShaderStorageWrite;
        memory.dstStageMask = vk::PipelineStageFlagBits2::eComputeShader;
        memory.dstAccessMask = vk::AccessFlagBits2::eShaderStorageRead | vk::AccessFlagBits2::eShaderStorageWrite;
        dependency.setMemoryBarriers(memory);
    }
    compat::pipelineBarrier(cmd, dependency);
}

}  // namespace

void WaterPass::create(const VulkanDevice& device, const vk::raii::DescriptorSetLayout& frame_layout,
                       const vk::raii::DescriptorSetLayout& scene_layout, vk::Format color_format,
                       vk::Format depth_format, std::uint32_t frames_in_flight) {
    destroy();
    device_ = &device;
    frames_ = frames_in_flight;
    {
        vk::QueryPoolCreateInfo info{};
        info.queryType = vk::QueryType::eOcclusion;
        info.queryCount = frames_in_flight;
        ocean_queries_ = vk::raii::QueryPool(device.handle(), info);
        ocean_query_armed_.assign(frames_in_flight, 0);
        ocean_query_pending_.assign(frames_in_flight, 0);
        ocean_hidden_frames_ = 0;
    }

    const auto stages = vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment;
    const std::array<vk::DescriptorSetLayoutBinding, 10> bindings = {{
        {0, vk::DescriptorType::eUniformBuffer, 1, stages},
        {1, vk::DescriptorType::eCombinedImageSampler, 1, stages},  // ondas de lo que se mueve (WaterField)
        {2, vk::DescriptorType::eCombinedImageSampler, 1, stages},  // oceano: desplazamiento + espuma
        {3, vk::DescriptorType::eCombinedImageSampler, 1, stages},  // oceano: derivadas (normal)
        {4, vk::DescriptorType::eCombinedImageSampler, 1, stages},  // mapa del fondo (WaterField)
        {5, vk::DescriptorType::eCombinedImageSampler, 1, stages},  // espuma (WaterField)
        {6, vk::DescriptorType::eCombinedImageSampler, 1, stages},  // llegada de las olas de orilla (WaterField)
        {7, vk::DescriptorType::eCombinedImageSampler, 1, stages},  // y su lamina sobre la arena (WaterField)
        {8, vk::DescriptorType::eCombinedImageSampler, 1, vk::ShaderStageFlagBits::eFragment},  // color de lo de detras (setSurface)
        {9, vk::DescriptorType::eCombinedImageSampler, 1, vk::ShaderStageFlagBits::eFragment},  // y su normal
    }};
    vk::DescriptorSetLayoutCreateInfo set_info{};
    set_info.bindingCount = compat::lite() ? 8u : 10u;  // (alli no caben mas texturas)
    set_info.pBindings = bindings.data();
    set_layout_ = vk::raii::DescriptorSetLayout(device.handle(), set_info);

    // Set 3: la niebla de lo transparente (Cramion 3.0, water.frag).
    fog_layout_ = TransparentFog::createSetLayout(device);
    const std::array<vk::DescriptorSetLayout, 4> set_layouts = {*frame_layout, *set_layout_, *scene_layout,
                                                                *fog_layout_};
    vk::PushConstantRange push{};
    push.stageFlags = stages;
    push.size = sizeof(GpuWaterPush);
    vk::PipelineLayoutCreateInfo layout_info{};
    layout_info.setSetLayouts(set_layouts);
    layout_info.setPushConstantRanges(push);
    layout_ = vk::raii::PipelineLayout(device.handle(), layout_info);

    const std::array<vk::DescriptorPoolSize, 2> sizes = {{
        {vk::DescriptorType::eUniformBuffer, frames_in_flight},
        {vk::DescriptorType::eCombinedImageSampler, frames_in_flight * 9},
    }};
    vk::DescriptorPoolCreateInfo pool_info{};
    pool_info.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet;
    pool_info.maxSets = frames_in_flight;
    pool_info.setPoolSizes(sizes);
    pool_ = vk::raii::DescriptorPool(device.handle(), pool_info);
    const std::vector<vk::DescriptorSetLayout> layouts(frames_in_flight, *set_layout_);
    vk::DescriptorSetAllocateInfo alloc{};
    alloc.descriptorPool = *pool_;
    alloc.setSetLayouts(layouts);
    sets_ = vk::raii::DescriptorSets(device.handle(), alloc);

    createOcean(device);
    field_.create(device, frames_in_flight);
    writeFieldImages();
    writeSurface();

    uniforms_.resize(frames_in_flight);
    for (std::uint32_t i = 0; i < frames_in_flight; ++i) {
        uniforms_[i].create(device, sizeof(GpuWaterUniform), vk::BufferUsageFlagBits::eUniformBuffer,
                            vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
        vk::DescriptorBufferInfo info{};
        info.buffer = *uniforms_[i].handle();
        info.range = sizeof(GpuWaterUniform);
        vk::WriteDescriptorSet write{};
        write.dstSet = *sets_[i];
        write.dstBinding = 0;
        write.descriptorType = vk::DescriptorType::eUniformBuffer;
        write.setBufferInfo(info);
        device.handle().updateDescriptorSets(write, nullptr);
        const std::array<vk::DescriptorImageInfo, 2> ocean_infos = {{
            {*ocean_sampler_, *displacement_.sampled, vk::ImageLayout::eShaderReadOnlyOptimal},
            {*ocean_sampler_, *derivatives_.sampled, vk::ImageLayout::eShaderReadOnlyOptimal},
        }};
        for (std::uint32_t b = 0; b < 2; ++b) {
            vk::WriteDescriptorSet image_write{};
            image_write.dstSet = *sets_[i];
            image_write.dstBinding = 2 + b;
            image_write.descriptorType = vk::DescriptorType::eCombinedImageSampler;
            image_write.setImageInfo(ocean_infos[b]);
            device.handle().updateDescriptorSets(image_write, nullptr);
        }
    }
    std::vector<vk::DescriptorBufferInfo> water_infos;
    for (const VulkanBuffer& buffer : uniforms_) water_infos.push_back({*buffer.handle(), 0, sizeof(GpuWaterUniform)});
    field_.connectWaves(water_infos, {*ocean_sampler_, *displacement_.sampled, vk::ImageLayout::eShaderReadOnlyOptimal});

    // --- Pipeline: mezcla sobre la imagen HDR con su propia profundidad ---
    // Escribe profundidad (en una copia de la de la escena, ver
    // VulkanRenderer::recordWaterPass): sin ella las olas no se tapaban entre
    // si y una cresta de detras se veia delante de la de delante.
    const vk::raii::ShaderModule vertex = shaders::loadModule(device, "water.vert.spv");
    const vk::raii::ShaderModule fragment = shaders::loadModule(device, "water.frag.spv");
    const std::array<vk::PipelineShaderStageCreateInfo, 2> shader_stages = {{
        {{}, vk::ShaderStageFlagBits::eVertex, *vertex, "main"},
        {{}, vk::ShaderStageFlagBits::eFragment, *fragment, "main"},
    }};
    const vk::VertexInputBindingDescription vertex_binding{0, sizeof(WaterVertex), vk::VertexInputRate::eVertex};
    const std::array<vk::VertexInputAttributeDescription, 4> attributes = {{
        {0, 0, vk::Format::eR32G32B32Sfloat, offsetof(WaterVertex, position)},
        {1, 0, vk::Format::eR32G32Sfloat, offsetof(WaterVertex, uv)},
        {2, 0, vk::Format::eR32G32Sfloat, offsetof(WaterVertex, flow)},
        {3, 0, vk::Format::eR32G32B32Sfloat, offsetof(WaterVertex, slope)},  // desnivel y espuma
    }};
    vk::PipelineVertexInputStateCreateInfo vertex_input{};
    vertex_input.setVertexBindingDescriptions(vertex_binding);
    vertex_input.setVertexAttributeDescriptions(attributes);
    vk::PipelineInputAssemblyStateCreateInfo input_assembly{};
    input_assembly.topology = vk::PrimitiveTopology::eTriangleList;
    vk::PipelineViewportStateCreateInfo viewport{};
    viewport.viewportCount = 1;
    viewport.scissorCount = 1;
    vk::PipelineRasterizationStateCreateInfo raster{};
    raster.polygonMode = vk::PolygonMode::eFill;
    raster.cullMode = vk::CullModeFlagBits::eNone;  // tambien se ve desde abajo
    // Con la camara a ras, la superficie pasa por delante del plano cercano:
    // sin recortarla ahi, el agua llega hasta la linea del cristal.
    raster.depthClampEnable = device.depthClampSupported() ? VK_TRUE : VK_FALSE;
    raster.lineWidth = 1.0f;
    vk::PipelineMultisampleStateCreateInfo multisample{};
    multisample.rasterizationSamples = vk::SampleCountFlagBits::e1;
    vk::PipelineDepthStencilStateCreateInfo depth{};
    depth.depthTestEnable = VK_TRUE;
    depth.depthWriteEnable = VK_TRUE;
    depth.depthCompareOp = vk::CompareOp::eLessOrEqual;
    vk::PipelineColorBlendAttachmentState blend_attachment{};
    blend_attachment.blendEnable = VK_TRUE;
    blend_attachment.srcColorBlendFactor = vk::BlendFactor::eSrcAlpha;
    blend_attachment.dstColorBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha;
    blend_attachment.colorBlendOp = vk::BlendOp::eAdd;
    blend_attachment.srcAlphaBlendFactor = vk::BlendFactor::eZero;
    blend_attachment.dstAlphaBlendFactor = vk::BlendFactor::eOne;
    blend_attachment.alphaBlendOp = vk::BlendOp::eAdd;
    blend_attachment.colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                                      vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA;
    // Segunda salida: su movimiento, encima del del G-buffer (solo la superficie lo escribe; el fondo, la linea y las gotas no).
    own_motion_ = !compat::lite() && device.independentBlendSupported();
    vk::PipelineColorBlendAttachmentState motion_blend = blend_attachment;
    motion_blend.colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG;
    const std::uint32_t outputs = own_motion_ ? 2u : 1u;
    const std::array<vk::PipelineColorBlendAttachmentState, 2> surface_states = {blend_attachment, motion_blend};
    const std::array<vk::PipelineColorBlendAttachmentState, 2> color_states = {blend_attachment, vk::PipelineColorBlendAttachmentState{}};
    const std::array<vk::Format, 2> output_formats = {color_format, GBuffer::kVelocityFormat};
    vk::PipelineColorBlendStateCreateInfo blend{};
    blend.attachmentCount = outputs;
    blend.pAttachments = surface_states.data();
    vk::PipelineColorBlendStateCreateInfo color_blend{};
    color_blend.attachmentCount = outputs;
    color_blend.pAttachments = color_states.data();
    const std::array<vk::DynamicState, 2> dynamic_states = {vk::DynamicState::eViewport, vk::DynamicState::eScissor};
    vk::PipelineDynamicStateCreateInfo dynamic{};
    dynamic.setDynamicStates(dynamic_states);
    vk::PipelineRenderingCreateInfo rendering{};
    rendering.colorAttachmentCount = outputs;
    rendering.pColorAttachmentFormats = output_formats.data();
    rendering.depthAttachmentFormat = depth_format;
    vk::GraphicsPipelineCreateInfo info{};
    info.pNext = &rendering;
    info.setStages(shader_stages);
    info.pVertexInputState = &vertex_input;
    info.pInputAssemblyState = &input_assembly;
    info.pViewportState = &viewport;
    info.pRasterizationState = &raster;
    info.pMultisampleState = &multisample;
    info.pDepthStencilState = &depth;
    info.pColorBlendState = &blend;
    info.pDynamicState = &dynamic;
    info.layout = *layout_;
    PipelineBatch::into(pipeline_, [&] { return compat::makeGraphicsPipeline(device, info); });

    // --- Gotas y neblina de las olas de orilla: carteles sin vertices (salen de su numero), detras de la profundidad ---
    {
        const vk::raii::ShaderModule spray_vertex = shaders::loadModule(device, "water_spray.vert.spv");
        const vk::raii::ShaderModule spray_fragment = shaders::loadModule(device, "water_spray.frag.spv");
        const std::array<vk::PipelineShaderStageCreateInfo, 2> spray_stages = {{
            {{}, vk::ShaderStageFlagBits::eVertex, *spray_vertex, "main"},
            {{}, vk::ShaderStageFlagBits::eFragment, *spray_fragment, "main"},
        }};
        vk::PipelineVertexInputStateCreateInfo no_input{};
        vk::PipelineDepthStencilStateCreateInfo only_test = depth;
        only_test.depthWriteEnable = VK_FALSE;
        vk::PipelineRasterizationStateCreateInfo spray_raster = raster;
        spray_raster.depthClampEnable = VK_FALSE;
        vk::GraphicsPipelineCreateInfo spray_info = info;
        spray_info.setStages(spray_stages);
        spray_info.pVertexInputState = &no_input;
        spray_info.pDepthStencilState = &only_test;
        spray_info.pRasterizationState = &spray_raster;
        spray_info.pColorBlendState = &color_blend;
        PipelineBatch::into(spray_pipeline_, [&] { return compat::makeGraphicsPipeline(device, spray_info); });
    }

    // --- Bajo el agua: triangulo a pantalla completa, sin profundidad ---
    {
        const vk::raii::ShaderModule fullscreen = shaders::loadModule(device, "lighting.vert.spv");
        const vk::raii::ShaderModule under = shaders::loadModule(device, "water_under.frag.spv");
        const std::array<vk::PipelineShaderStageCreateInfo, 2> under_stages = {{
            {{}, vk::ShaderStageFlagBits::eVertex, *fullscreen, "main"},
            {{}, vk::ShaderStageFlagBits::eFragment, *under, "main"},
        }};
        vk::PipelineVertexInputStateCreateInfo no_input{};
        vk::PipelineDepthStencilStateCreateInfo no_depth{};
        vk::PipelineColorBlendAttachmentState opaque{};
        opaque.colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                                vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA;
        const std::array<vk::PipelineColorBlendAttachmentState, 2> under_states = {opaque, vk::PipelineColorBlendAttachmentState{}};
        vk::PipelineColorBlendStateCreateInfo under_blend{};
        under_blend.attachmentCount = outputs;
        under_blend.pAttachments = under_states.data();
        vk::GraphicsPipelineCreateInfo under_info = info;
        under_info.setStages(under_stages);
        under_info.pVertexInputState = &no_input;
        under_info.pDepthStencilState = &no_depth;
        under_info.pColorBlendState = &under_blend;
        PipelineBatch::into(underwater_pipeline_, [&] { return compat::makeGraphicsPipeline(device, under_info); });

        // La linea del agua en el cristal: lo mismo, mezclado encima de todo.
        const vk::raii::ShaderModule line = shaders::loadModule(device, "water_line.frag.spv");
        const std::array<vk::PipelineShaderStageCreateInfo, 2> line_stages = {{
            {{}, vk::ShaderStageFlagBits::eVertex, *fullscreen, "main"},
            {{}, vk::ShaderStageFlagBits::eFragment, *line, "main"},
        }};
        vk::GraphicsPipelineCreateInfo line_info = under_info;
        line_info.setStages(line_stages);
        line_info.pColorBlendState = &color_blend;
        PipelineBatch::into(line_pipeline_, [&] { return compat::makeGraphicsPipeline(device, line_info); });

        // La profundidad de la escena a la del agua (WaterSight.h: si no se ve
        // agua, la GPU se lo salta; una copia no se puede).
        if (device.conditionalRenderingSupported()) {
            const vk::raii::ShaderModule copy = shaders::loadModule(device, "water_depth.frag.spv");
            const std::array<vk::PipelineShaderStageCreateInfo, 2> copy_stages = {{
                {{}, vk::ShaderStageFlagBits::eVertex, *fullscreen, "main"},
                {{}, vk::ShaderStageFlagBits::eFragment, *copy, "main"},
            }};
            vk::PipelineDepthStencilStateCreateInfo write_depth{};
            write_depth.depthTestEnable = VK_TRUE;
            write_depth.depthWriteEnable = VK_TRUE;
            write_depth.depthCompareOp = vk::CompareOp::eAlways;
            const std::array<vk::PipelineColorBlendAttachmentState, 2> no_color{};
            vk::PipelineColorBlendStateCreateInfo copy_blend{};
            copy_blend.attachmentCount = outputs;
            copy_blend.pAttachments = no_color.data();
            vk::GraphicsPipelineCreateInfo copy_info = under_info;
            copy_info.setStages(copy_stages);
            copy_info.pDepthStencilState = &write_depth;
            copy_info.pColorBlendState = &copy_blend;
            PipelineBatch::into(depth_pipeline_, [&] { return compat::makeGraphicsPipeline(device, copy_info); });
        }

        // Lo mojado: las rocas y los muros multiplican el color (rgb) y la rugosidad
        // (b de la normal) del G-buffer, sin tocar lo demas; la arena de la playa
        // mezcla los suyos (la pelicula de agua es lisa y su espuma, blanca). Cada
        // destino con su mascara: sin independentBlend (moviles viejos) no hay.
        if (device.independentBlendSupported()) {
            const vk::raii::ShaderModule wet = shaders::loadModule(device, "water_wet.frag.spv");
            const std::array<vk::PipelineShaderStageCreateInfo, 2> wet_stages = {{
                {{}, vk::ShaderStageFlagBits::eVertex, *fullscreen, "main"},
                {{}, vk::ShaderStageFlagBits::eFragment, *wet, "main"},
            }};
            std::array<vk::PipelineColorBlendAttachmentState, 2> multiply{};
            for (vk::PipelineColorBlendAttachmentState& state : multiply) {
                state.blendEnable = VK_TRUE;
                state.srcColorBlendFactor = vk::BlendFactor::eDstColor;
                state.dstColorBlendFactor = vk::BlendFactor::eZero;
                state.colorBlendOp = vk::BlendOp::eAdd;
                state.srcAlphaBlendFactor = vk::BlendFactor::eZero;
                state.dstAlphaBlendFactor = vk::BlendFactor::eOne;
                state.alphaBlendOp = vk::BlendOp::eAdd;
            }
            multiply[0].colorWriteMask =
                vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG | vk::ColorComponentFlagBits::eB;
            multiply[1].colorWriteMask = vk::ColorComponentFlagBits::eB;
            vk::PipelineColorBlendStateCreateInfo wet_blend{};
            wet_blend.setAttachments(multiply);
            const std::array<vk::Format, 2> wet_formats = {GBuffer::kAlbedoFormat, GBuffer::kNormalFormat};
            vk::PipelineRenderingCreateInfo wet_rendering{};
            wet_rendering.setColorAttachmentFormats(wet_formats);
            vk::GraphicsPipelineCreateInfo wet_info = under_info;
            wet_info.pNext = &wet_rendering;
            wet_info.setStages(wet_stages);
            wet_info.pColorBlendState = &wet_blend;
            PipelineBatch::into(wet_pipeline_, [&] { return compat::makeGraphicsPipeline(device, wet_info); });

            const VkBool32 beach = VK_TRUE;
            const vk::SpecializationMapEntry entry{0, 0, sizeof(VkBool32)};
            const vk::SpecializationInfo specialization{1, &entry, sizeof(beach), &beach};
            std::array<vk::PipelineShaderStageCreateInfo, 2> beach_stages = wet_stages;
            beach_stages[1].pSpecializationInfo = &specialization;
            for (vk::PipelineColorBlendAttachmentState& state : multiply) {
                state.srcColorBlendFactor = vk::BlendFactor::eOne;
                state.dstColorBlendFactor = vk::BlendFactor::eSrcAlpha;
                state.colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG | vk::ColorComponentFlagBits::eB;
            }
            wet_blend.setAttachments(multiply);
            wet_info.setStages(beach_stages);
            PipelineBatch::into(wet_beach_pipeline_, [&] { return compat::makeGraphicsPipeline(device, wet_info); });
        }
    }

    // --- Agua de bloques: los vertices empaquetados del VoxelPass (2 uint32) ---
    {
        const vk::raii::ShaderModule voxel_vertex = shaders::loadModule(device, "water_voxel.vert.spv");
        const std::array<vk::PipelineShaderStageCreateInfo, 2> voxel_stages = {{
            {{}, vk::ShaderStageFlagBits::eVertex, *voxel_vertex, "main"},
            {{}, vk::ShaderStageFlagBits::eFragment, *fragment, "main"},
        }};
        const vk::VertexInputBindingDescription packed_binding{0, sizeof(std::uint32_t) * 2, vk::VertexInputRate::eVertex};
        const vk::VertexInputAttributeDescription packed{0, 0, vk::Format::eR32G32Uint, 0};
        vk::PipelineVertexInputStateCreateInfo packed_input{};
        packed_input.setVertexBindingDescriptions(packed_binding);
        packed_input.setVertexAttributeDescriptions(packed);
        vk::GraphicsPipelineCreateInfo voxel_info = info;
        voxel_info.setStages(voxel_stages);
        voxel_info.pVertexInputState = &packed_input;
        PipelineBatch::into(voxel_pipeline_, [&] { return compat::makeGraphicsPipeline(device, voxel_info); });
    }

    createMeshes(device);
}

void WaterPass::createOceanImage(const VulkanDevice& device, OceanImage& out, vk::Format format,
                                 std::uint32_t layers, std::uint32_t mips, vk::ImageUsageFlags usage) {
    vk::ImageCreateInfo image_info{};
    image_info.imageType = vk::ImageType::e2D;
    image_info.format = format;
    image_info.extent = vk::Extent3D{kOceanResolution, kOceanResolution, 1};
    image_info.mipLevels = mips;
    image_info.arrayLayers = layers;
    image_info.samples = vk::SampleCountFlagBits::e1;
    image_info.tiling = vk::ImageTiling::eOptimal;
    image_info.usage = usage;
    image_info.initialLayout = vk::ImageLayout::eUndefined;
    out.image = vk::raii::Image(device.handle(), image_info);
    const vk::MemoryRequirements requirements = out.image.getMemoryRequirements();
    vk::MemoryAllocateInfo allocate_info{};
    allocate_info.allocationSize = requirements.size;
    allocate_info.memoryTypeIndex =
        device.findMemoryType(requirements.memoryTypeBits, vk::MemoryPropertyFlagBits::eDeviceLocal);
    // Se usa en cada frame: con la memoria de video llena, lo ultimo que puede salir.
    const vk::MemoryPriorityAllocateInfoEXT priority{1.0f};
    if (device.memoryPrioritySupported()) allocate_info.pNext = &priority;
    out.memory = vk::raii::DeviceMemory(device.handle(), allocate_info);
    out.image.bindMemory(*out.memory, 0);

    vk::ImageViewCreateInfo view_info{};
    view_info.image = *out.image;
    view_info.viewType = vk::ImageViewType::e2DArray;
    view_info.format = format;
    view_info.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, mips, 0, layers};
    if (usage & vk::ImageUsageFlagBits::eSampled) out.sampled = vk::raii::ImageView(device.handle(), view_info);
    view_info.subresourceRange.levelCount = 1;
    // (Los shaders solo escriben en las de este cuadro; las del anterior siguen en lectura.)
    if (usage & vk::ImageUsageFlagBits::eSampled) view_info.subresourceRange.layerCount = std::min(layers, kOceanCascades);
    out.storage = vk::raii::ImageView(device.handle(), view_info);
}

// Repetir (cada cascada es periodica), trilineal y anisotropico (el de la
// configuracion grafica): de cerca nitido y a lo lejos la media (sin parpadeo).
void WaterPass::createOceanSampler(const VulkanDevice& device) {
    vk::SamplerCreateInfo sampler_info{};
    sampler_info.magFilter = vk::Filter::eLinear;
    sampler_info.minFilter = vk::Filter::eLinear;
    sampler_info.mipmapMode = vk::SamplerMipmapMode::eLinear;
    sampler_info.addressModeU = vk::SamplerAddressMode::eRepeat;
    sampler_info.addressModeV = vk::SamplerAddressMode::eRepeat;
    sampler_info.addressModeW = vk::SamplerAddressMode::eClampToEdge;
    sampler_info.maxLod = static_cast<float>(ocean_mips_);
    applyTextureFiltering(sampler_info, device.physicalDevice(), TextureFiltering{filtering_.anisotropy, 0.0f});
    ocean_sampler_ = vk::raii::Sampler(device.handle(), sampler_info);
}

void WaterPass::setTextureFiltering(const TextureFiltering& filtering) {
    if (filtering.anisotropy == filtering_.anisotropy) {
        filtering_ = filtering;
        return;
    }
    filtering_ = filtering;
    if (device_ == nullptr || !*ocean_sampler_) return;
    createOceanSampler(*device_);
    for (std::size_t i = 0; i < sets_.size(); ++i) {
        const std::array<vk::DescriptorImageInfo, 2> ocean_infos = {{
            {*ocean_sampler_, *displacement_.sampled, vk::ImageLayout::eShaderReadOnlyOptimal},
            {*ocean_sampler_, *derivatives_.sampled, vk::ImageLayout::eShaderReadOnlyOptimal},
        }};
        std::array<vk::WriteDescriptorSet, 2> writes{};
        for (std::uint32_t b = 0; b < 2; ++b) {
            writes[b].dstSet = *sets_[i];
            writes[b].dstBinding = 2 + b;
            writes[b].descriptorType = vk::DescriptorType::eCombinedImageSampler;
            writes[b].setImageInfo(ocean_infos[b]);
        }
        device_->handle().updateDescriptorSets(writes, nullptr);
    }
    // La simulacion de las ondas tambien lee el oleaje: sin esto se quedaba con el muestreador destruido.
    std::vector<vk::DescriptorBufferInfo> water_infos;
    for (const VulkanBuffer& buffer : uniforms_) water_infos.push_back({*buffer.handle(), 0, sizeof(GpuWaterUniform)});
    field_.connectWaves(water_infos, {*ocean_sampler_, *displacement_.sampled, vk::ImageLayout::eShaderReadOnlyOptimal});
}

void WaterPass::createOcean(const VulkanDevice& device) {
    ocean_mips_ = 0;
    for (std::uint32_t s = kOceanResolution; s > 0; s >>= 1) ++ocean_mips_;
    createOceanImage(device, fft_image_, kFftFormat, kOceanCascades * 2, 1, vk::ImageUsageFlagBits::eStorage);
    const auto usage = vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled |
                       vk::ImageUsageFlagBits::eTransferSrc | vk::ImageUsageFlagBits::eTransferDst;
    createOceanImage(device, displacement_, kOceanFormat, kOceanCascades * 2, ocean_mips_, usage);  // (y el del cuadro anterior)
    createOceanImage(device, derivatives_, kOceanFormat, kOceanCascades, ocean_mips_, usage);

    createOceanSampler(device);

    // Computo: un solo shader con cuatro modos (espectro, filas, columnas, montaje).
    const std::array<vk::DescriptorType, 4> fft_bindings = {
        vk::DescriptorType::eStorageBuffer, vk::DescriptorType::eStorageImage, vk::DescriptorType::eStorageImage,
        vk::DescriptorType::eStorageImage};
    ComputePassDesc desc{};
    desc.shader = "water_fft.comp.spv";
    desc.bindings = fft_bindings;
    desc.push_constant_size = sizeof(GpuFftPush);
    fft_pass_.create(device, desc);

    const std::array<vk::DescriptorPoolSize, 2> pool_sizes = {{
        {vk::DescriptorType::eStorageBuffer, frames_},
        {vk::DescriptorType::eStorageImage, frames_ * 3},
    }};
    vk::DescriptorPoolCreateInfo pool_info{};
    pool_info.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet;
    pool_info.maxSets = frames_;
    pool_info.setPoolSizes(pool_sizes);
    fft_pool_ = vk::raii::DescriptorPool(device.handle(), pool_info);
    const std::vector<vk::DescriptorSetLayout> layouts(frames_, *fft_pass_.descriptorSetLayout());
    vk::DescriptorSetAllocateInfo alloc{};
    alloc.descriptorPool = *fft_pool_;
    alloc.setSetLayouts(layouts);
    fft_sets_ = vk::raii::DescriptorSets(device.handle(), alloc);

    const vk::DeviceSize spectrum_size =
        sizeof(float) * 8ull * kOceanCascades * kOceanResolution * kOceanResolution;
    spectrum_buffers_.resize(frames_);
    spectrum_uploaded_.assign(frames_, 0);
    for (std::uint32_t i = 0; i < frames_; ++i) {
        spectrum_buffers_[i].create(device, spectrum_size, vk::BufferUsageFlagBits::eStorageBuffer,
                                    vk::MemoryPropertyFlagBits::eHostVisible |
                                        vk::MemoryPropertyFlagBits::eHostCoherent);
        vk::DescriptorBufferInfo buffer_info{};
        buffer_info.buffer = *spectrum_buffers_[i].handle();
        buffer_info.range = VK_WHOLE_SIZE;
        const std::array<vk::DescriptorImageInfo, 3> images = {{
            {nullptr, *fft_image_.storage, vk::ImageLayout::eGeneral},
            {nullptr, *displacement_.storage, vk::ImageLayout::eGeneral},
            {nullptr, *derivatives_.storage, vk::ImageLayout::eGeneral},
        }};
        std::array<vk::WriteDescriptorSet, 4> writes{};
        writes[0].dstSet = *fft_sets_[i];
        writes[0].dstBinding = 0;
        writes[0].descriptorType = vk::DescriptorType::eStorageBuffer;
        writes[0].setBufferInfo(buffer_info);
        for (std::uint32_t b = 0; b < 3; ++b) {
            writes[b + 1].dstSet = *fft_sets_[i];
            writes[b + 1].dstBinding = b + 1;
            writes[b + 1].descriptorType = vk::DescriptorType::eStorageImage;
            writes[b + 1].setImageInfo(images[b]);
        }
        device.handle().updateDescriptorSets(writes, nullptr);
    }

    // Las imagenes del FFT siempre en General; las del oceano empiezan
    // legibles (en calma) hasta el primer frame.
    const vk::Image fft = *fft_image_.image;
    const vk::Image disp = *displacement_.image;
    const vk::Image deriv = *derivatives_.image;
    const std::uint32_t mips = ocean_mips_;
    constexpr std::uint32_t kBoth = kOceanCascades * 2;  // este cuadro y el anterior
    device.submitOneTime([&](const vk::raii::CommandBuffer& cmd) {
        using Stage = vk::PipelineStageFlagBits2;
        using Access = vk::AccessFlagBits2;
        barriers(cmd, {imageBarrier(fft, vk::ImageLayout::eUndefined, vk::ImageLayout::eGeneral, Stage::eNone,
                                    Access::eNone, Stage::eComputeShader, Access::eShaderStorageWrite, 0, 1,
                                    kOceanCascades * 2),
                       imageBarrier(disp, vk::ImageLayout::eUndefined, vk::ImageLayout::eTransferDstOptimal,
                                    Stage::eNone, Access::eNone, Stage::eClear, Access::eTransferWrite, 0, mips,
                                    kBoth),
                       imageBarrier(deriv, vk::ImageLayout::eUndefined, vk::ImageLayout::eTransferDstOptimal,
                                    Stage::eNone, Access::eNone, Stage::eClear, Access::eTransferWrite, 0, mips,
                                    kOceanCascades)});
        const vk::ImageSubresourceRange range{vk::ImageAspectFlagBits::eColor, 0, mips, 0, kOceanCascades};
        const vk::ClearColorValue zero{std::array<float, 4>{0.0f, 0.0f, 0.0f, 0.0f}};
        vk::ImageSubresourceRange both = range;
        both.layerCount = kBoth;
        cmd.clearColorImage(disp, vk::ImageLayout::eTransferDstOptimal, zero, both);
        cmd.clearColorImage(deriv, vk::ImageLayout::eTransferDstOptimal, zero, range);
        barriers(cmd, {imageBarrier(disp, vk::ImageLayout::eTransferDstOptimal, vk::ImageLayout::eShaderReadOnlyOptimal,
                                    Stage::eClear, Access::eTransferWrite, Stage::eVertexShader | Stage::eFragmentShader,
                                    Access::eShaderSampledRead, 0, mips, kBoth),
                       imageBarrier(deriv, vk::ImageLayout::eTransferDstOptimal, vk::ImageLayout::eShaderReadOnlyOptimal,
                                    Stage::eClear, Access::eTransferWrite, Stage::eVertexShader | Stage::eFragmentShader,
                                    Access::eShaderSampledRead, 0, mips, kOceanCascades)});
    });
    ocean_ready_ = false;
}

// Lo de WaterField que lee el agua: ondas, fondo, espuma y olas de orilla.
void WaterPass::writeFieldImages() {
    const std::array<vk::DescriptorImageInfo, 5> infos = {field_.rippleInfo(), field_.bedInfo(), field_.foamInfo(), field_.shoreInfo(),
                                                          field_.washInfo()};
    constexpr std::array<std::uint32_t, 5> kBindings = {1, 4, 5, 6, 7};
    for (const vk::raii::DescriptorSet& set : sets_) {
        std::array<vk::WriteDescriptorSet, 5> writes{};
        for (std::uint32_t b = 0; b < 5; ++b) {
            writes[b].dstSet = *set;
            writes[b].dstBinding = kBindings[b];
            writes[b].descriptorType = vk::DescriptorType::eCombinedImageSampler;
            writes[b].setImageInfo(infos[b]);
        }
        device_->handle().updateDescriptorSets(writes, nullptr);
    }
}

void WaterPass::writeSurface() {
    if (device_ == nullptr || compat::lite() || !surface_[0].imageView || !surface_[1].imageView) return;
    for (const vk::raii::DescriptorSet& set : sets_) {
        std::array<vk::WriteDescriptorSet, 2> writes{};
        for (std::uint32_t b = 0; b < 2; ++b) {
            writes[b].dstSet = *set;
            writes[b].dstBinding = 8 + b;
            writes[b].descriptorType = vk::DescriptorType::eCombinedImageSampler;
            writes[b].setImageInfo(surface_[b]);
        }
        device_->handle().updateDescriptorSets(writes, nullptr);
    }
}

void WaterPass::destroy() {
    field_.destroy();
    bodies_.clear();
    garbage_.clear();
    for (Mesh& river : rivers_) river = Mesh{};
    ocean_full_ = Mesh{};
    ocean_ring_ = Mesh{};
    ocean_queries_ = nullptr;
    ocean_query_armed_.clear();
    ocean_query_pending_.clear();
    for (VulkanBuffer& buffer : uniforms_) buffer.destroy();
    uniforms_.clear();
    sets_.clear();
    pool_ = nullptr;
    pipeline_ = nullptr;
    underwater_pipeline_ = nullptr;
    line_pipeline_ = nullptr;
    depth_pipeline_ = nullptr;
    wet_pipeline_ = nullptr;
    wet_beach_pipeline_ = nullptr;
    spray_pipeline_ = nullptr;
    voxel_pipeline_ = nullptr;
    layout_ = nullptr;
    set_layout_ = nullptr;
    fog_layout_ = nullptr;
    fft_sets_.clear();
    fft_pool_ = nullptr;
    fft_pass_.destroy();
    spectrum_buffers_.clear();
    spectrum_uploaded_.clear();
    fft_image_ = OceanImage{};
    displacement_ = OceanImage{};
    derivatives_ = OceanImage{};
    ocean_sampler_ = nullptr;
    ocean_ready_ = false;
    device_ = nullptr;
}

void WaterPass::upload(const VulkanDevice& device, Mesh& mesh, const std::vector<WaterVertex>& vertices,
                       const std::vector<std::uint32_t>& indices) {
    mesh.vertices = VulkanBuffer::createDeviceLocal(device, vertices.data(), sizeof(WaterVertex) * vertices.size(),
                                                    vk::BufferUsageFlagBits::eVertexBuffer);
    mesh.indices = VulkanBuffer::createDeviceLocal(device, indices.data(), sizeof(std::uint32_t) * indices.size(),
                                                   vk::BufferUsageFlagBits::eIndexBuffer);
    mesh.index_count = static_cast<std::uint32_t>(indices.size());
}

std::vector<WaterPass::Stretch> WaterPass::riverStretches(const std::vector<WaterVertex>& vertices, const std::vector<std::uint32_t>& indices,
                                                          float waves) {
    constexpr std::size_t kIndices = 32 * 42;  // 32 filas de 7 celdas (RenderSync: una fila cada metro y medio)
    std::vector<Stretch> out;
    out.reserve(indices.size() / kIndices + 1);
    for (std::size_t first = 0; first < indices.size(); first += kIndices) {
        const std::size_t last = std::min(first + kIndices, indices.size());
        core::Vec3 low{1.0e9f, 1.0e9f, 1.0e9f};
        core::Vec3 high{-1.0e9f, -1.0e9f, -1.0e9f};
        for (std::size_t i = first; i < last; ++i) {
            if (indices[i] >= vertices.size()) continue;
            const auto& p = vertices[indices[i]].position;
            low = core::Vec3{std::min(low.x, p[0]), std::min(low.y, p[1]), std::min(low.z, p[2])};
            high = core::Vec3{std::max(high.x, p[0]), std::max(high.y, p[1]), std::max(high.z, p[2])};
        }
        const float room = 2.0f + 3.0f * std::max(waves, 0.0f);  // lo que la mueven las olas y las ondas
        out.push_back(Stretch{static_cast<std::uint32_t>(first), static_cast<std::uint32_t>(last - first),
                              core::Vec3{0.5f * (low.x + high.x), 0.5f * (low.y + high.y), 0.5f * (low.z + high.z)},
                              core::Vec3{0.5f * (high.x - low.x) + room, 0.5f * (high.y - low.y) + room, 0.5f * (high.z - low.z) + room}});
    }
    return out;
}

void WaterPass::createMeshes(const VulkanDevice& device) {
    // --- Oceano y lagos: rejilla de 128 x 128 celdas en coordenadas de celda
    // (-64..64); el nivel 0 entera, los demas con el hueco del centro.
    // Diagonales alternas (en rombo): sin direccion preferida en las olas.
    {
        constexpr std::int32_t n = kClipHalf * 2 + 1;
        std::vector<WaterVertex> vertices;
        vertices.reserve(static_cast<std::size_t>(n) * n);
        for (std::int32_t z = -kClipHalf; z <= kClipHalf; ++z) {
            for (std::int32_t x = -kClipHalf; x <= kClipHalf; ++x) {
                vertices.push_back(
                    WaterVertex{{static_cast<float>(x), 0.0f, static_cast<float>(z)}, {0.0f, 0.0f}, {0.0f, 0.0f}});
            }
        }
        std::vector<std::uint32_t> full;
        std::vector<std::uint32_t> ring;
        for (std::int32_t z = -kClipHalf; z < kClipHalf; ++z) {
            for (std::int32_t x = -kClipHalf; x < kClipHalf; ++x) {
                const std::uint32_t a = static_cast<std::uint32_t>((z + kClipHalf) * n + (x + kClipHalf));
                const std::uint32_t b = a + 1;
                const std::uint32_t c = a + static_cast<std::uint32_t>(n);
                const std::uint32_t d = c + 1;
                const bool flip = ((x + z) & 1) != 0;
                const std::array<std::uint32_t, 6> quad =
                    flip ? std::array<std::uint32_t, 6>{a, c, b, b, c, d} : std::array<std::uint32_t, 6>{a, c, d, a, d, b};
                full.insert(full.end(), quad.begin(), quad.end());
                const bool hole = x >= -kClipHole && x + 1 <= kClipHole && z >= -kClipHole && z + 1 <= kClipHole;
                if (!hole) ring.insert(ring.end(), quad.begin(), quad.end());
            }
        }
        upload(device, ocean_full_, vertices, full);
        upload(device, ocean_ring_, vertices, ring);
    }
}

bool WaterPass::voxelWaterActive() const { return voxel_enabled_ && voxels_ != nullptr && voxels_->hasWater(); }

int WaterPass::voxelBodyIndex() const {
    if (!voxelWaterActive() || bodies_.size() >= kMaxWaterBodies) return -1;
    return static_cast<int>(bodies_.size());
}

void WaterPass::setBodies(const std::vector<WaterBodyDesc>& bodies, float time, int underwater) {
    time_ = time;
    underwater_ = underwater < static_cast<int>(std::min<std::size_t>(bodies.size(), kMaxWaterBodies)) ? underwater : -1;
    bodies_.assign(bodies.begin(), bodies.begin() + std::min<std::size_t>(bodies.size(), kMaxWaterBodies));
}

void WaterPass::setSpectrum(const WaterSpectrumDesc& spectrum) {
    if (spectrum.modes == nullptr) {
        // Sin agua: nada que simular (la siguiente empieza en calma).
        spectrum_modes_.clear();
        spectrum_ = WaterSpectrumDesc{};
        ocean_ready_ = false;
        return;
    }
    const bool changed = spectrum.key != spectrum_.key || spectrum_modes_.empty();
    spectrum_ = spectrum;
    if (changed && spectrum.modes != nullptr &&
        spectrum.modes->size() == 8ull * kOceanCascades * kOceanResolution * kOceanResolution) {
        spectrum_modes_ = *spectrum.modes;
    }
    spectrum_.modes = nullptr;
}

void WaterPass::covered(const core::Vec3& position, core::Vec4* out, std::size_t lakes) const {
    out[0] = core::Vec4{-1.0e9f, 0.0f, 0.0f, 0.0f};
    for (std::size_t i = 0; i < lakes * 2; ++i) out[1 + i] = core::Vec4{};
    std::vector<std::pair<float, std::size_t>> closest;
    for (std::size_t i = 0; i < bodies_.size(); ++i) {
        const GpuWaterBody& b = bodies_[i].params;
        if (b.extent.z < 0.5f) {
            out[0].x = std::max(out[0].x, b.origin.y);
        } else if (b.extent.z < 1.5f) {
            const float dx = b.origin.x - position.x, dz = b.origin.z - position.z;
            closest.emplace_back(std::sqrt(dx * dx + dz * dz) - std::max(b.extent.x, b.extent.y), i);
        }
    }
    std::sort(closest.begin(), closest.end());
    for (std::size_t i = 0; i < std::min(closest.size(), lakes); ++i) {
        const GpuWaterBody& b = bodies_[closest[i].second].params;
        out[1 + i * 2] = b.origin;
        out[2 + i * 2] = core::Vec4{b.extent.x, b.extent.y, b.origin.y, 1.0f};
    }
}

std::uint32_t WaterPass::lakeLevels(const GpuWaterBody& lake) const {
    // Igual que water.vert: la separacion crece con la altura y la lejania.
    const float c = std::cos(lake.origin.w);
    const float s = std::sin(lake.origin.w);
    const float dx = camera_.x - lake.origin.x;
    const float dz = camera_.z - lake.origin.z;
    const float out_x = std::max(std::abs(dx * c - dz * s) - lake.extent.x, 0.0f);
    const float out_z = std::max(std::abs(dx * s + dz * c) - lake.extent.y, 0.0f);
    const float height = std::max(std::abs(camera_.y - lake.origin.y), std::sqrt(out_x * out_x + out_z * out_z) * 0.5f);
    const float base = 0.1f * std::exp2(std::floor(std::log2(std::max(height, 1.0f) / 4.0f + 1.0f)));
    float farthest = 0.0f;
    for (int i = 0; i < 4; ++i) {
        const float u = (i & 1) != 0 ? lake.extent.x : -lake.extent.x;
        const float v = (i & 2) != 0 ? lake.extent.y : -lake.extent.y;
        farthest = std::max(farthest, std::max(std::abs(u * c + v * s - dx), std::abs(-u * s + v * c - dz)));
    }
    std::uint32_t levels = 1;
    for (float reach = base * 62.0f; reach < farthest && levels < kOceanLevels; reach *= 2.0f) ++levels;
    return levels;
}

int WaterPass::cameraBody(core::Vec4& lens) const {
    const int voxel_body = voxelBodyIndex();
    if (main_view_) {
        // En un bloque de agua manda el agua de bloques (el plano de un
        // WaterBody no sabe de cuevas ni de lagos).
        const int inside = voxel_body >= 0 && voxel_inside_ ? voxel_body : underwater_;
        const WaterFieldUniform u = field_.uniform();
        lens = u.lens;
        if (inside >= 0) {
            // Dentro de otra agua que la del campo: su superficie, la de siempre.
            if (inside != static_cast<int>(u.level.w)) {
                const GpuWaterBody& b = inside == voxel_body ? voxel_look_ : bodies_[static_cast<std::size_t>(inside)].params;
                lens.z = camera_.y - (b.extent.z > 1.5f ? b.extra.z : b.origin.y);
                lens.y = std::abs(lens.z) < 0.35f ? 1.0f : 0.0f;
            }
            return inside;
        }
        return lens.y > 0.5f ? static_cast<int>(u.level.w) : -1;
    }
    // Otra vista (una camara de textura, una sonda): segun su propia posicion.
    lens = core::Vec4{0.13f, 0.0f, 1000.0f, 0.0026f};
    for (std::size_t i = 0; i < bodies_.size(); ++i) {
        const GpuWaterBody& b = bodies_[i].params;
        if (b.extent.z > 1.5f) continue;
        if (b.extent.z > 0.5f) {
            const float c = std::cos(b.origin.w);
            const float s = std::sin(b.origin.w);
            const float dx = camera_.x - b.origin.x;
            const float dz = camera_.z - b.origin.z;
            if (std::abs(dx * c - dz * s) > b.extent.x || std::abs(dx * s + dz * c) > b.extent.y) continue;
        }
        const float above = camera_.y - b.origin.y;
        // Solo si la principal esta en esa misma agua: el suelo de otra parte no se conoce.
        if (above < 0.0f && static_cast<int>(i) == underwater_) {
            lens.z = above;
            return static_cast<int>(i);
        }
    }
    return -1;
}

void WaterPass::prepare(std::uint32_t frame) {
    if (device_ == nullptr || frame >= uniforms_.size()) return;
    // Mallas viejas de rios: se liberan cuando ningun frame en vuelo las usa.
    for (auto it = garbage_.begin(); it != garbage_.end();) {
        if (it->frames_left == 0) {
            it = garbage_.erase(it);
        } else {
            --it->frames_left;
            ++it;
        }
    }
    GpuWaterUniform data{};
    const float period = std::max(spectrum_.period, 1.0f);
    const int voxel_body = voxelBodyIndex();
    // Lo de la orilla (olas, lamina de la arena, gotas) solo se calcula y se dibuja con una playa dentro de la vista: tierra
    // adentro, o de espaldas a la costa, el mar cuesta lo que un mar sin ella.
    const auto coast_in_view = [&] {
        const int beach = field_.desc().shore.w > -0.5f ? static_cast<int>(field_.desc().shore.w + 0.5f) : -1;
        if (beach < 0 || beach >= static_cast<int>(bodies_.size())) return WaterField::kNoCoast;
        return field_.coastInView(camera_, view_projection_, bodies_[static_cast<std::size_t>(beach)].params.origin.y);
    };
    // --- El fondo, las ondas y la espuma (solo con la vista principal) ---
    if (field_.foamJustReady()) writeFieldImages();
    if (main_view_) {
        field_.setQuality(lowest_quality_ ? 2 : low_quality_ ? 1 : 0);
        if (field_new_) {
            if (field_desc_.body == kVoxelWaterBody) field_desc_.body = voxel_body;
            if (field_desc_.body >= static_cast<int>(bodies_.size()) && field_desc_.body != voxel_body) field_desc_.body = -1;
            field_.set(std::move(field_desc_));
            field_desc_ = WaterFieldDesc{};
            field_new_ = false;
        }
        // Las olas de esa agua (oceano o lago): las que chocan con lo solido.
        float waves = 0.0f;
        const int around_body = field_.desc().body;
        if (around_body >= 0 && around_body < static_cast<int>(bodies_.size())) {
            const GpuWaterBody& b = bodies_[static_cast<std::size_t>(around_body)].params;
            if (b.extent.z < 0.5f && !spectrum_modes_.empty()) waves = spectrum_.significant_height;
            else if (b.extent.z < 1.5f) waves = b.waves.x;
        }
        field_.setWaves(waves);
        coast_ = coast_in_view();
        field_.setCoast(other_coast_frames_ > 0 ? std::min(coast_, other_coast_) : coast_);
        other_coast_frames_ = std::max(other_coast_frames_ - 1, 0);
        field_.setUnseen(unseen_);
        field_.plan(camera_, camera_forward_);
        field_.prepare(frame);
    } else {
        coast_ = coast_in_view();
        if (coast_ < WaterField::kWashReach) {
            other_coast_ = coast_;
            other_coast_frames_ = 4;
        }
    }
    camera_body_ = cameraBody(camera_lens_);
    if (main_view_) {
        time_step_ = time_ - time_before_;
        if (time_before_ < 0.0f || time_step_ < 0.0f || time_step_ > 0.25f || !own_motion_) time_step_ = 0.0f;
        time_before_ = time_;
    }
    // (Con el oleaje a tirones, lo que se movio no es de un cuadro: sin vectores.)
    bool steady = true;
    if (main_view_) {
        steady = !unseen_ && !quiet_;
        quiet_ = unseen_;
    }
    data.time_count = core::Vec4{time_, static_cast<float>(bodies_.size() + (voxel_body >= 0 ? 1 : 0)),
                                 static_cast<float>(camera_body_), main_view_ && steady ? time_step_ : 0.0f};
    if (voxel_body >= 0) data.bodies[voxel_body] = voxel_look_;
    const WaterFieldUniform around = field_.uniform();
    data.ripple = around.ripple;
    data.ripple.w = rain_;
    std::copy(around.ripple_window.begin(), around.ripple_window.end(), data.ripple_window);
    std::copy(around.bed_window.begin(), around.bed_window.end(), data.bed_window);
    std::copy(around.bed_plane.begin(), around.bed_plane.end(), data.bed_plane);
    data.level = around.level;
    wet_ready_ = around.level.w > -0.5f && (around.bed_window[0].w > 0.5f || around.bed_window[1].w > 0.5f);
    data.lens = camera_lens_;
    data.shore = around.shore;
    data.shore_more = around.shore_more;
    std::copy(around.shore_window.begin(), around.shore_window.end(), data.shore_window);
    std::copy(around.wash_window.begin(), around.wash_window.end(), data.wash_window);
    if (data.shore.w >= static_cast<float>(bodies_.size()) || coast_ >= WaterField::kNoCoast) data.shore.w = -1.0f;
    surf_ = data.shore.w > -0.5f && data.shore.y > 0.004f &&
            std::any_of(around.shore_window.begin(), around.shore_window.end(), [](const core::Vec4& w) { return w.w > 0.5f; });
    surf_body_ = surf_ ? static_cast<int>(data.shore.w + 0.5f) : -1;
    if (!spectrum_modes_.empty()) {
        data.cascade_size = spectrum_.sizes;
        data.cascade_slope = spectrum_.slope_variance;
        // Rizado de lagos, rios y bloques: dos copias de la cascada que mas se
        // acerca a un mosaico de 9 m y a uno de 2.6 m (asi corre a su
        // velocidad), y a que se multiplican para la pendiente de una brisa
        // (0.085 de desviacion, Cox y Munk con ~1 m/s).
        const auto choose = [&](float tile, float slope, float& layer, float& scale, float& gain) {
            const float sizes[4] = {spectrum_.sizes.x, spectrum_.sizes.y, spectrum_.sizes.z, spectrum_.sizes.w};
            const float slopes[4] = {spectrum_.slope_variance.x, spectrum_.slope_variance.y, spectrum_.slope_variance.z,
                                     spectrum_.slope_variance.w};
            int best = 3;
            for (int c = 0; c < 4; ++c) {
                if (slopes[c] < 1e-9f || sizes[c] <= 0.0f) continue;
                if (slopes[best] < 1e-9f || std::abs(std::log(sizes[c] / tile)) < std::abs(std::log(sizes[best] / tile))) best = c;
            }
            layer = static_cast<float>(best);
            scale = sizes[best] / tile;
            gain = slopes[best] > 1e-9f ? slope / std::sqrt(slopes[best]) : 0.0f;
        };
        choose(9.3f, 0.066f, data.breeze.x, data.breeze.y, data.breeze_gain.x);
        choose(2.7f, 0.054f, data.breeze.z, data.breeze.w, data.breeze_gain.y);
    }
    data.ocean = core::Vec4{spectrum_.choppiness, spectrum_.significant_height, static_cast<float>(kOceanLevels),
                            lowest_quality_ ? 2.0f : low_quality_ ? 1.0f : 0.0f};
    for (std::size_t i = 0; i < bodies_.size(); ++i) {
        const WaterBodyDesc& body = bodies_[i];
        data.bodies[i] = body.params;
        Mesh& river = rivers_[i];
        if (body.params.extent.z > 1.5f && river.version != body.mesh_version) {
            if (river.index_count > 0) garbage_.push_back(Garbage{std::move(river), frames_ + 1});
            river = Mesh{};
            if (body.vertices && body.indices && !body.indices->empty()) {
                upload(*device_, river, *body.vertices, *body.indices);
                river.stretches = riverStretches(*body.vertices, *body.indices, body.params.waves.x);
            }
            river.version = body.mesh_version;
        }
    }
    uniforms_[frame].write(&data, sizeof(data));
}

bool WaterPass::sightPlaces(std::uint32_t view_layers, float pixel, float flat, WaterSight::Places& out) const {
    out.sea = WaterSight::Places::kNoSea;
    out.boxes.clear();
    if (voxelBodyIndex() >= 0 || camera_body_ >= 0 || !*depth_pipeline_) return false;
    const core::Vec4& shore = field_.desc().shore;
    const std::array<core::Vec4, 4> sides = WaterField::viewSides(view_projection_);
    const auto add = [&](const core::Vec3& center, const core::Vec3& half, float turn) {
        // Fuera de la vista (con el circulo que la encierra: puede ir girada).
        const float round = std::sqrt(half.x * half.x + half.z * half.z);
        for (const core::Vec4& p : sides) {
            if (p.x * center.x + p.y * center.y + p.z * center.z + p.w <
                -(std::sqrt(p.x * p.x + p.z * p.z) * round + std::abs(p.y) * half.y)) {
                return;
            }
        }
        const float away = core::length(center - camera_) + round + half.y;
        const float block = WaterSight::kBlockPixels * (flat + pixel * away);
        const core::Vec3 wide{half.x + block, half.y + block, half.z + block};
        out.boxes.push_back(WaterSight::Box{core::Vec4{center, std::cos(turn)}, core::Vec4{wide, std::sin(turn)}});
    };
    for (std::size_t i = 0; i < bodies_.size(); ++i) {
        if ((bodies_[i].render_layers & view_layers) == 0u) continue;
        const GpuWaterBody& b = bodies_[i].params;
        if (b.extent.z > 1.5f) {
            // Rio: unas cuantas cajas a lo largo, cada una con unos tramos seguidos.
            const std::vector<Stretch>& stretches = rivers_[i].stretches;
            constexpr std::size_t kPerRiver = 12;
            const std::size_t step = std::max<std::size_t>((stretches.size() + kPerRiver - 1) / kPerRiver, 1);
            for (std::size_t first = 0; first < stretches.size(); first += step) {
                core::Vec3 low{1.0e9f, 1.0e9f, 1.0e9f};
                core::Vec3 high{-1.0e9f, -1.0e9f, -1.0e9f};
                for (std::size_t s = first; s < std::min(first + step, stretches.size()); ++s) {
                    const core::Vec3 a = stretches[s].center - stretches[s].half;
                    const core::Vec3 c = stretches[s].center + stretches[s].half;
                    low = core::Vec3{std::min(low.x, a.x), std::min(low.y, a.y), std::min(low.z, a.z)};
                    high = core::Vec3{std::max(high.x, c.x), std::max(high.y, c.y), std::max(high.z, c.z)};
                }
                add((low + high) * 0.5f, (high - low) * 0.5f, 0.0f);
            }
            continue;
        }
        const bool ocean = b.extent.z < 0.5f;
        const float height = std::max(ocean && !spectrum_modes_.empty() ? spectrum_.significant_height : b.waves.x, 0.0f);
        const bool beach = shore.w > -0.5f && static_cast<std::size_t>(shore.w + 0.5f) == i;
        // Detras de un pixel de agua casi siempre se ve algo que queda por debajo
        // de su nivel: el fondo, la parte hundida de un muro o el horizonte. Solo
        // junto a la playa puede no haber mas agua a la vista que la lamina que
        // sube por la arena: ahi, hasta donde llega.
        const float above = beach && coast_ < 60.0f ? 1.6f * height + 2.2f * std::max(shore.y, 0.0f) + 0.35f : 0.12f + 0.1f * height;
        if (ocean) {
            out.sea = std::max(out.sea, b.origin.y + above);
            continue;
        }
        // Lago: la lamina de su superficie, con lo que la mueven las olas y las ondas.
        const float below = 1.6f * height + 0.35f;
        const float over = std::max(above, below);
        const float aside = 1.0f + 3.0f * height;
        add(core::Vec3{b.origin.x, b.origin.y + 0.5f * (over - below), b.origin.z},
            core::Vec3{b.extent.x + aside, 0.5f * (over + below), b.extent.y + aside}, b.origin.w);
    }
    return out.boxes.size() <= WaterSight::kMaxBoxes;
}

void WaterPass::recordSimulation(const vk::raii::CommandBuffer& cmd, std::uint32_t frame) {
    if (empty() || spectrum_modes_.empty() || frame >= fft_sets_.size()) return;
    // Los lagos, los rios y los bloques llevan el rizado del mismo oleaje: con
    // ellos a la vista no se para aunque el oceano no se vea.
    const bool only_ocean = voxelBodyIndex() < 0 && std::all_of(bodies_.begin(), bodies_.end(), [](const WaterBodyDesc& b) {
        return b.params.extent.z < 0.5f;
    });
    // Lo que conto la consulta de este hueco la ultima vez (su frame ya
    // termino: el renderizador espero su fence). Sin resultado, visible.
    if (*ocean_queries_ && frame < ocean_query_armed_.size()) {
        if (ocean_query_pending_[frame]) {
            std::uint64_t samples = 1;
            const vk::Result r = (*device_->handle()).getQueryPoolResults(
                *ocean_queries_, frame, 1, sizeof(samples), &samples, sizeof(samples), vk::QueryResultFlagBits::e64);
            if (r == vk::Result::eSuccess) ocean_hidden_frames_ = samples == 0 ? ocean_hidden_frames_ + 1 : 0;
            ocean_query_pending_[frame] = 0;
        }
        cmd.resetQueryPool(*ocean_queries_, frame, 1);
        ocean_query_armed_[frame] = 1;
        ocean_query_frame_ = frame;
    }
    // Sin un pixel de agua en dos lecturas seguidas (WaterSight, o la consulta
    // del oceano si no hay mas agua), unas pocas veces por segundo: cuando vuelva
    // a verse, sus olas seran las de hace un momento y no las de hace un rato.
    constexpr float kQuietSeconds = 0.125f;
    const bool quiet = unseen_ || (only_ocean && *ocean_queries_ && ocean_hidden_frames_ >= 2);
    if (quiet && ocean_ready_ && time_ >= last_simulated_ && time_ - last_simulated_ < kQuietSeconds) return;
    if (spectrum_uploaded_[frame] != spectrum_.key) {
        spectrum_buffers_[frame].write(spectrum_modes_.data(), sizeof(float) * spectrum_modes_.size());
        spectrum_uploaded_[frame] = spectrum_.key;
    }
    using Stage = vk::PipelineStageFlagBits2;
    using Access = vk::AccessFlagBits2;
    const std::uint32_t mips = ocean_mips_;
    const vk::Image disp = *displacement_.image;
    const vk::Image deriv = *derivatives_.image;
    // (El calculo de las ondas, tambien: la ola que choca con lo solido.)
    const auto readers = Stage::eVertexShader | Stage::eFragmentShader | Stage::eComputeShader;

    GpuFftPush push{};
    const float period = std::max(spectrum_.period, 1.0f);
    push.time = std::fmod(std::max(time_, 0.0f), period);
    float dt = time_ - last_simulated_;
    if (!ocean_ready_ || dt < 0.0f || dt > 1.0f) dt = 0.0f;
    last_simulated_ = time_;
    push.dt = dt;
    push.chop = spectrum_.choppiness;
    // Mas espuma = umbral de compresion mas alto (rompen olas menos empinadas).
    push.foam_threshold = 0.25f + 0.22f * std::clamp(spectrum_.foam, 0.0f, 3.0f);
    push.foam_decay = 1.0f / std::max(spectrum_.foam_persistence, 0.05f);
    push.reset = ocean_ready_ ? 0u : 1u;
    push.foam_amount = std::clamp(spectrum_.foam, 0.0f, 1.0f);

    // Mip 0 para escribir (General, conserva la espuma), el resto para copiar.
    const vk::ImageLayout previous = vk::ImageLayout::eShaderReadOnlyOptimal;
    // Antes, el oleaje que habia pasa a las capas del cuadro anterior: con la diferencia sale el movimiento de cada punto.
    if (own_motion_) {
        const auto before = [&](vk::ImageLayout from, vk::ImageLayout to, vk::PipelineStageFlags2 src, vk::AccessFlags2 src_access,
                                vk::PipelineStageFlags2 dst, vk::AccessFlags2 dst_access) {
            vk::ImageMemoryBarrier2 b = imageBarrier(disp, from, to, src, src_access, dst, dst_access, 0, mips, kOceanCascades);
            b.subresourceRange.baseArrayLayer = kOceanCascades;
            return b;
        };
        barriers(cmd, {imageBarrier(disp, previous, vk::ImageLayout::eTransferSrcOptimal, readers, Access::eShaderSampledRead,
                                    Stage::eCopy, Access::eTransferRead, 0, mips, kOceanCascades),
                       before(vk::ImageLayout::eUndefined, vk::ImageLayout::eTransferDstOptimal, readers, Access::eShaderSampledRead,
                              Stage::eCopy, Access::eTransferWrite)});
        std::vector<vk::ImageCopy> copies(mips);
        for (std::uint32_t m = 0; m < mips; ++m) {
            const std::uint32_t size = std::max(kOceanResolution >> m, 1u);
            copies[m].srcSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, m, 0, kOceanCascades};
            copies[m].dstSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, m, kOceanCascades, kOceanCascades};
            copies[m].extent = vk::Extent3D{size, size, 1};
        }
        cmd.copyImage(disp, vk::ImageLayout::eTransferSrcOptimal, disp, vk::ImageLayout::eTransferDstOptimal, copies);
        barriers(cmd, {imageBarrier(disp, vk::ImageLayout::eTransferSrcOptimal, previous, Stage::eCopy, Access::eTransferRead,
                                    readers, Access::eShaderSampledRead, 0, mips, kOceanCascades),
                       before(vk::ImageLayout::eTransferDstOptimal, previous, Stage::eCopy, Access::eTransferWrite, readers,
                              Access::eShaderSampledRead)});
    }
    barriers(cmd, {imageBarrier(disp, previous, vk::ImageLayout::eGeneral, readers, Access::eShaderSampledRead,
                                Stage::eComputeShader, Access::eShaderStorageRead | Access::eShaderStorageWrite, 0, 1,
                                kOceanCascades),
                   imageBarrier(deriv, previous, vk::ImageLayout::eGeneral, readers, Access::eShaderSampledRead,
                                Stage::eComputeShader, Access::eShaderStorageWrite, 0, 1, kOceanCascades),
                   imageBarrier(disp, previous, vk::ImageLayout::eTransferDstOptimal, readers,
                                Access::eShaderSampledRead, Stage::eBlit, Access::eTransferWrite, 1, mips - 1,
                                kOceanCascades),
                   imageBarrier(deriv, previous, vk::ImageLayout::eTransferDstOptimal, readers,
                                Access::eShaderSampledRead, Stage::eBlit, Access::eTransferWrite, 1, mips - 1,
                                kOceanCascades),
                   imageBarrier(*fft_image_.image, vk::ImageLayout::eGeneral, vk::ImageLayout::eGeneral,
                                Stage::eComputeShader, Access::eShaderStorageRead | Access::eShaderStorageWrite,
                                Stage::eComputeShader, Access::eShaderStorageRead | Access::eShaderStorageWrite, 0, 1,
                                kOceanCascades * 2)});

    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *fft_pass_.pipeline());
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *fft_pass_.layout(), 0, *fft_sets_[frame], nullptr);
    const auto run = [&](std::uint32_t mode, std::uint32_t layers) {
        push.mode = mode;
        cmd.pushConstants<GpuFftPush>(*fft_pass_.layout(), vk::ShaderStageFlagBits::eCompute, 0, push);
        cmd.dispatch(1, kOceanResolution, layers);
    };
    run(0, kOceanCascades);
    barriers(cmd, {}, true);
    run(1, kOceanCascades * 2);
    barriers(cmd, {}, true);
    run(2, kOceanCascades * 2);
    barriers(cmd, {}, true);
    run(3, kOceanCascades);

    // Mipmaps (media 2x2 por nivel): a lo lejos el oleaje se promedia.
    for (const vk::Image image : {disp, deriv}) {
        barriers(cmd, {imageBarrier(image, vk::ImageLayout::eGeneral, vk::ImageLayout::eTransferSrcOptimal,
                                    Stage::eComputeShader, Access::eShaderStorageWrite, Stage::eBlit,
                                    Access::eTransferRead, 0, 1, kOceanCascades)});
        for (std::uint32_t m = 1; m < mips; ++m) {
            const std::int32_t src = static_cast<std::int32_t>(kOceanResolution >> (m - 1));
            const std::int32_t dst = std::max(src / 2, 1);
            vk::ImageBlit2 region{};
            region.srcSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, m - 1, 0, kOceanCascades};
            region.srcOffsets[1] = vk::Offset3D{src, src, 1};
            region.dstSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, m, 0, kOceanCascades};
            region.dstOffsets[1] = vk::Offset3D{dst, dst, 1};
            vk::BlitImageInfo2 blit{};
            blit.srcImage = image;
            blit.srcImageLayout = vk::ImageLayout::eTransferSrcOptimal;
            blit.dstImage = image;
            blit.dstImageLayout = vk::ImageLayout::eTransferDstOptimal;
            blit.filter = vk::Filter::eLinear;
            blit.setRegions(region);
            cmd.blitImage2(blit);
            barriers(cmd, {imageBarrier(image, vk::ImageLayout::eTransferDstOptimal,
                                        vk::ImageLayout::eTransferSrcOptimal, Stage::eBlit, Access::eTransferWrite,
                                        Stage::eBlit, Access::eTransferRead, m, 1, kOceanCascades)});
        }
        barriers(cmd, {imageBarrier(image, vk::ImageLayout::eTransferSrcOptimal, vk::ImageLayout::eShaderReadOnlyOptimal,
                                    Stage::eBlit, Access::eTransferRead | Access::eTransferWrite, readers,
                                    Access::eShaderSampledRead, 0, mips, kOceanCascades)});
    }
    ocean_ready_ = true;
}

void WaterPass::recordWet(const vk::raii::CommandBuffer& cmd, std::uint32_t frame,
                          const vk::raii::DescriptorSet& frame_set, const vk::raii::DescriptorSet& scene_set) {
    if (!wetAvailable() || frame >= sets_.size()) return;
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *layout_, 0,
                           {*frame_set, *sets_[frame], *scene_set}, nullptr);
    if (fog_ != nullptr && fog_->ready()) {
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *layout_, 3, fog_->set(frame), nullptr);
    }
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *wet_pipeline_);
    cmd.draw(3, 1, 0, 0);
    if (surf_ && coast_ < 330.0f) {  // (water_wet.frag no llega mas lejos)
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *wet_beach_pipeline_);
        cmd.draw(3, 1, 0, 0);
    }
}

void WaterPass::record(const vk::raii::CommandBuffer& cmd, std::uint32_t frame, const vk::raii::DescriptorSet& frame_set,
                       const vk::raii::DescriptorSet& scene_set, bool own_depth) {
    if (empty() || frame >= sets_.size()) return;
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *layout_, 0,
                           {*frame_set, *sets_[frame], *scene_set}, nullptr);
    if (fog_ != nullptr && fog_->ready()) {
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *layout_, 3, fog_->set(frame), nullptr);
    }
    if (own_depth) {
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *depth_pipeline_);
        cmd.draw(3, 1, 0, 0);
    }
    const auto stages = vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment;
    // Capas de render (RM2-capas): el agua de bloques y cada cuerpo, si esta
    // vista los ve (el efecto de bajo el agua, con el cuerpo en que se esta).
    const bool voxel_visible = (voxel_layers_ & view_layers_) != 0u;
    const auto body_visible = [&](int body) {
        return body < 0 || body >= static_cast<int>(bodies_.size()) ||
               (bodies_[static_cast<std::size_t>(body)].render_layers & view_layers_) != 0u;
    };
    const int voxel_body = voxelBodyIndex();
    // El agua en la que esta la camara, o que tiene a ras (prepare).
    const int around = camera_body_;
    const bool around_visible = around >= 0 && (around == voxel_body ? voxel_visible : body_visible(around));
    const auto full_screen = [&](const vk::raii::Pipeline& pipeline) {
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *pipeline);
        GpuWaterPush push{};
        push.body = static_cast<std::uint32_t>(around);
        // Mismo codigo que la superficie (0 lago, 1 oceano, 2 rio, 3 bloques);
        // el tipo del cuerpo va al reves (0 oceano, 1 lago).
        const float type = around == voxel_body ? 3.0f : bodies_[static_cast<std::size_t>(around)].params.extent.z;
        push.mesh = type < 0.5f ? 1u : (type < 1.5f ? 0u : (type < 2.5f ? 2u : 3u));
        cmd.pushConstants<GpuWaterPush>(*layout_, stages, 0, push);
        cmd.draw(3, 1, 0, 0);
    };
    // Primero lo que se ve bajo el agua (con la copia de la escena), despues
    // las superficies encima.
    if (around_visible) full_screen(underwater_pipeline_);
    // Agua de bloques, de lejos a cerca (antes que los cuerpos de la escena).
    if (voxel_body >= 0 && *voxel_pipeline_ && voxel_visible) {
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *voxel_pipeline_);
        voxels_->drawWater(cmd, [&](const core::Vec3& origin) {
            GpuWaterPush push{};
            push.body = static_cast<std::uint32_t>(voxel_body);
            push.mesh = 3u;
            push.origin = core::Vec4{origin.x, origin.y, origin.z, 0.0f};
            cmd.pushConstants<GpuWaterPush>(*layout_, stages, 0, push);
        });
    }
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *pipeline_);
    // Primero el mar, luego los lagos y al final los rios: donde se tocan, el que llega se funde con el de debajo (water.frag).
    std::vector<std::uint32_t> order;
    order.reserve(bodies_.size());
    for (int kind = 0; kind < 3; ++kind) {
        for (std::uint32_t i = 0; i < bodies_.size(); ++i) {
            const float type = bodies_[i].params.extent.z;
            if (kind == (type < 0.5f ? 0 : (type < 1.5f ? 1 : 2))) order.push_back(i);
        }
    }
    const std::array<core::Vec4, 4> sides = WaterField::viewSides(view_projection_);
    for (const std::uint32_t i : order) {
        if (!body_visible(static_cast<int>(i))) continue;
        const float type = bodies_[i].params.extent.z;
        GpuWaterPush push{};
        push.body = i;
        push.mesh = type < 0.5f ? 1u : (type < 1.5f ? 0u : 2u);
        cmd.pushConstants<GpuWaterPush>(*layout_, stages, 0, push);
        if (type < 0.5f) {
            // Oceano: nivel 0 (instancia 0) y los anillos (instancias 1..).
            // Con su consulta de oclusion solo en la vista que preparo el FFT.
            const bool query = frame == ocean_query_frame_ && frame < ocean_query_armed_.size() &&
                               ocean_query_armed_[frame];
            if (query) cmd.beginQuery(*ocean_queries_, frame, {});
            cmd.bindVertexBuffers(0, *ocean_full_.vertices.handle(), {0});
            cmd.bindIndexBuffer(*ocean_full_.indices.handle(), 0, vk::IndexType::eUint32);
            cmd.drawIndexed(ocean_full_.index_count, 1, 0, 0, 0);
            cmd.bindIndexBuffer(*ocean_ring_.indices.handle(), 0, vk::IndexType::eUint32);
            cmd.drawIndexed(ocean_ring_.index_count, kOceanLevels - 1, 0, 0, 1);
            if (query) {
                cmd.endQuery(*ocean_queries_, frame);
                ocean_query_armed_[frame] = 0;
                ocean_query_pending_[frame] = 1;
            }
            continue;
        }
        if (type < 1.5f) {
            // Lago: los mismos anillos, los que hagan falta para cubrirlo.
            push.levels = lakeLevels(bodies_[i].params);
            cmd.pushConstants<GpuWaterPush>(*layout_, stages, 0, push);
            cmd.bindVertexBuffers(0, *ocean_full_.vertices.handle(), {0});
            cmd.bindIndexBuffer(*ocean_full_.indices.handle(), 0, vk::IndexType::eUint32);
            cmd.drawIndexed(ocean_full_.index_count, 1, 0, 0, 0);
            if (push.levels > 1) {
                cmd.bindIndexBuffer(*ocean_ring_.indices.handle(), 0, vk::IndexType::eUint32);
                cmd.drawIndexed(ocean_ring_.index_count, push.levels - 1, 0, 0, 1);
            }
            continue;
        }
        const Mesh& mesh = rivers_[i];
        if (mesh.index_count == 0) continue;
        cmd.bindVertexBuffers(0, *mesh.vertices.handle(), {0});
        cmd.bindIndexBuffer(*mesh.indices.handle(), 0, vk::IndexType::eUint32);
        // (los tramos seguidos que se ven, de una vez)
        std::uint32_t first = 0;
        std::uint32_t count = 0;
        for (const Stretch& s : mesh.stretches) {
            const bool outside = std::any_of(sides.begin(), sides.end(), [&](const core::Vec4& p) {
                return p.x * s.center.x + p.y * s.center.y + p.z * s.center.z + p.w <
                       -(std::abs(p.x) * s.half.x + std::abs(p.y) * s.half.y + std::abs(p.z) * s.half.z);
            });
            if (outside) {
                if (count > 0) cmd.drawIndexed(count, 1, first, 0, 0);
                count = 0;
                continue;
            }
            if (count == 0) first = s.first;
            count += s.count;
        }
        if (count > 0) cmd.drawIndexed(count, 1, first, 0, 0);
    }
    // Las gotas de las olas que rompen (water_spray.vert: tres tandas de 52 x 52 casillas alrededor de la camara).
    if (surf_ && coast_ < 95.0f && !lowest_quality_ && body_visible(surf_body_)) {
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *spray_pipeline_);
        GpuWaterPush push{};
        push.body = static_cast<std::uint32_t>(surf_body_);
        push.mesh = 1u;
        cmd.pushConstants<GpuWaterPush>(*layout_, stages, 0, push);
        cmd.draw(6, 3 * 52 * 52, 0, 0);
    }
    // La linea del agua en el cristal, encima de las dos mitades.
    if (around_visible && camera_lens_.y > 0.5f) full_screen(line_pipeline_);
}

}  // namespace cramion::gfx
