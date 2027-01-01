#include "CramionFX/vk/VulkanCompat.h"
#include "CramionFX/vk/PipelineBatch.h"
#include "CramionFX/vk/FoliagePass.h"

#include "CramionFX/asset/Dds.h"
#include "CramionFX/asset/TextureCompression.h"
#include "CramionFX/asset/TreeAtlas.h"
#include "CramionFX/asset/TreeGenerator.h"
#include "CramionFX/core/Vfs.h"

#include "CramionFX/vk/GBuffer.h"
#include "CramionFX/vk/VulkanDevice.h"
#include "CramionFX/vk/VulkanShader.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <chrono>
#include <cstdio>
#include <exception>
#include <iostream>
#include <mutex>
#include <span>
#include <stdexcept>
#include <thread>
#include <fstream>
#include <filesystem>
#include <cstdlib>

namespace cramion::gfx {

namespace {

constexpr float kPi = 3.14159265f;

using FoliageVertex = asset::TreeVertex;  // 64 bytes (foliage.vert)

// VkDrawIndexedIndirectCommand (20 bytes), igual que en foliage_cull.comp.
struct DrawCommand {
    std::uint32_t index_count = 0;
    std::uint32_t instance_count = 0;
    std::uint32_t first_index = 0;
    std::int32_t vertex_offset = 0;
    std::uint32_t first_instance = 0;
};
static_assert(sizeof(DrawCommand) == 20);

struct CullPush {
    core::Mat4 view_projection;
    core::Vec4 camera;   // xyz, w distancia maxima
    core::Vec4 lod;      // x nivel 1, y nivel 2, z sombras, w proyectan (0/1)
    // x total de instancias; como bits de un float: y distancia de las sombras con
    // la malla de detalle (0 = todas con el nivel medio), z hasta donde llega la
    // malla de los que se tocan (0 = no hay) y w parte de cada nivel que se funde
    // con el siguiente (0 = cambio seco).
    std::uint32_t counts[4] = {0, 0, 0, 0};
    core::Vec4 offset;
};
static_assert(sizeof(CullPush) == 128, "el minimo que garantiza Vulkan");

// foliage_shadow_cull.comp.
struct ShadowCullPush {
    core::Vec4 camera;
    core::Vec4 offset;
    std::uint32_t counts[4] = {0, 0, 0, 0};  // instancias, mapas de este frame
};
struct GpuShadowView {
    core::Mat4 light;
    core::Vec4 volume;  // xyz centro de la esfera del mapa, w radio
    core::Vec4 to_sun;  // xyz hacia el sol, w lo que tiene que subir por metro
    core::Vec4 limits;  // x distancia maxima, y con su malla hasta, z radio minimo, w mapa
    core::Vec4 rows;    // largo de las filas x, y, z de `light`
    core::Vec4 planes[6];  // trozo de la vista que lee el mapa
    core::Vec4 sweep;      // xyz hacia donde va la luz, w margen (m)
    core::Vec4 fall;       // x lo mas bajo del trozo, y hay trozo, z lo que baja la luz por metro
};
static_assert(sizeof(GpuShadowView) == 256, "ShadowView de foliage_shadow_cull.comp");
// El sitio de cada arbol, cuantos hay en cada lista doble (mapa x arbol) y detras
// los comandos: por mapa y arbol, los que van con su malla y los troncos de los que
// ponen su silueta; y al final, esas siluetas.
constexpr std::uint32_t kShadowPairs = FoliagePass::kShadowViews * FoliagePass::kTrees;
struct ShadowCommands {
    std::array<std::uint32_t, FoliagePass::kTrees> capacity{};
    std::array<std::uint32_t, kShadowPairs> used{};
    std::array<DrawCommand, kShadowPairs * 2> commands{};
    std::array<DrawCommand, kShadowPairs> silhouettes{};
};
static_assert(FoliagePass::kTrees == 48 && FoliagePass::kVariants == 6, "foliage_common.glsl");
static_assert(FoliagePass::kTrees <= 64, "un bit por arbol (ShadowCulled, FoliageSilhouettes)");
static_assert(FoliagePass::kShadowViews == 8, "used[] y kSilhouettes de foliage_shadow_cull.comp");
static_assert(FoliagePass::kMaxInstances <= (1u << 23), "foliageEntry de foliage_common.glsl");
static_assert(FoliageSilhouettes::kMaxCrowns >= FoliagePass::kTrees);
static_assert(FoliageImpostors::kMaxTrees >= FoliagePass::kTrees);
static_assert(sizeof(ShadowCommands) == (FoliagePass::kTrees + kShadowPairs) * 4 + kShadowPairs * 3 * 20);
static_assert(sizeof(ShadowCommands) <= 65536, "cabe en un vkCmdUpdateBuffer");
constexpr vk::DeviceSize kShadowCommandsStart = sizeof(std::uint32_t) * (FoliagePass::kTrees + kShadowPairs);
constexpr vk::DeviceSize shadowCommandOffset(std::uint32_t view, std::uint32_t tree, std::uint32_t mesh) {
    return kShadowCommandsStart + sizeof(DrawCommand) * ((view * FoliagePass::kTrees + tree) * 2 + mesh);
}
constexpr vk::DeviceSize silhouetteCommandOffset(std::uint32_t view, std::uint32_t tree) {
    return kShadowCommandsStart + sizeof(DrawCommand) * (kShadowPairs * 2 + view * FoliagePass::kTrees + tree);
}

// Vertices y fragmentos (foliage.vert / foliage.frag, mismo bloque).
struct DrawPush {
    core::Mat4 light_view_projection;
    core::Vec4 params;  // x segundos, y sombra, z viento, w segundos del ultimo frame
    core::Vec4 offset;  // xyz origen flotante, w alfa con ruido en las hojas (0/1)
    core::Vec4 sun;     // xyz hacia el sol, w distancia de las sombras
    core::Vec4 look;    // x arboles realistas (0/1), y rumbos de las siluetas
};
static_assert(sizeof(DrawPush) == 128, "FoliagePush de foliage.vert/.frag");

constexpr vk::ShaderStageFlags kDrawPushStages = vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment;

// Hasta donde las sombras usan la malla de detalle (nivel 0) en Alto/Ultra:
// de cerca la sombra de las hojas del nivel medio (menos tarjetas y mas
// grandes) se ve a manchas.
constexpr float kNearShadowDistance = 40.0f;

// Hasta donde llega la malla de los arboles que se tocan (ramitas de verdad, unos
// 40 000 triangulos): los dos o tres que se tienen delante.
constexpr float kHeroDistance = 13.0f;
// Lo que dura el cambio entre dos niveles (parte de la distancia del corte).
constexpr float kLevelBand = 0.07f;

// Juegos de sets de instancias que caben en el pool a la vez (el actual y los
// retirados esperando a los frames en vuelo).
constexpr std::uint32_t kSetGenerations = 6;

void memoryBarrier(const vk::raii::CommandBuffer& cmd, vk::PipelineStageFlags2 src_stage, vk::AccessFlags2 src_access,
                   vk::PipelineStageFlags2 dst_stage, vk::AccessFlags2 dst_access) {
    vk::MemoryBarrier2 barrier{};
    barrier.srcStageMask = src_stage;
    barrier.srcAccessMask = src_access;
    barrier.dstStageMask = dst_stage;
    barrier.dstAccessMask = dst_access;
    vk::DependencyInfo dependency{};
    dependency.setMemoryBarriers(barrier);
    compat::pipelineBarrier(cmd, dependency);
}

}  // namespace

FoliageInstance FoliageInstance::make(const core::Vec3& position, float yaw_radians, float scale, std::uint32_t species,
                                      float tint, std::uint32_t individual, std::uint32_t yaws) {
    FoliageInstance f;
    f.x = position.x;
    f.y = position.y;
    f.z = position.z;
    float turn = std::fmod(yaw_radians / (2.0f * kPi), 1.0f);
    if (turn < 0.0f) turn += 1.0f;
    const std::uint32_t yaw = static_cast<std::uint32_t>(turn * static_cast<float>(yaws) + 0.5f) % yaws * (1024u / yaws);
    const auto sc = static_cast<std::uint32_t>(std::clamp((scale - 0.25f) / 3.75f * 255.0f + 0.5f, 0.0f, 255.0f));
    const auto tn = static_cast<std::uint32_t>(std::clamp(tint, 0.0f, 1.0f) * 255.0f + 0.5f);
    f.packed = yaw | (sc << 10) | (tn << 20) | (std::min(individual, FoliagePass::kVariants - 1) << 28);
    f.setSpecies(species);
    return f;
}

// -----------------------------------------------------------------------------
// Creacion
// -----------------------------------------------------------------------------

namespace {

// Las de un proyecto que no pide otras (setSpecies).
std::vector<asset::TreeSpecies> defaultSpecies() {
    return {asset::treePreset(asset::TreeKind::Pine), asset::treePreset(asset::TreeKind::Oak),
            asset::treePreset(asset::TreeKind::Birch)};
}

}  // namespace

void FoliagePass::create(const VulkanDevice& device, const vk::raii::DescriptorSetLayout& frame_layout,
                         std::array<vk::Format, GBuffer::kColorAttachmentCount> gbuffer_formats, vk::Format depth_format, vk::Format shadow_format,
                         std::uint32_t frames_in_flight) {
    destroy();
    device_ = &device;
    frames_ = frames_in_flight;

    // Computo: instancias, visibles, comandos.
    {
        // 3: la esfera de cada arbol (cambia al regenerarlos).
        const std::array<vk::DescriptorSetLayoutBinding, 4> bindings = {{
            {0, vk::DescriptorType::eStorageBuffer, 1, vk::ShaderStageFlagBits::eCompute},
            {1, vk::DescriptorType::eStorageBuffer, 1, vk::ShaderStageFlagBits::eCompute},
            {2, vk::DescriptorType::eStorageBuffer, 1, vk::ShaderStageFlagBits::eCompute},
            {3, vk::DescriptorType::eStorageBuffer, 1, vk::ShaderStageFlagBits::eCompute},
        }};
        vk::DescriptorSetLayoutCreateInfo info{};
        info.setBindings(bindings);
        cull_set_layout_ = vk::raii::DescriptorSetLayout(device.handle(), info);
        vk::PushConstantRange push{vk::ShaderStageFlagBits::eCompute, 0, sizeof(CullPush)};
        vk::PipelineLayoutCreateInfo layout_info{};
        layout_info.setSetLayouts(*cull_set_layout_);
        layout_info.setPushConstantRanges(push);
        cull_layout_ = vk::raii::PipelineLayout(device.handle(), layout_info);
        const vk::raii::ShaderModule module = shaders::loadModule(device, "foliage_cull.comp.spv");
        vk::ComputePipelineCreateInfo pipeline{};
        pipeline.stage = vk::PipelineShaderStageCreateInfo{{}, vk::ShaderStageFlagBits::eCompute, *module, "main"};
        pipeline.layout = *cull_layout_;
        PipelineBatch::into(cull_pipeline_, [&] { return compat::makeComputePipeline(device, pipeline); });
    }
    // Lo mismo para los mapas de sombra: 0 instancias, 1 listas, 2 comandos,
    // 3 esferas de los arboles, 4 mapas de este frame.
    if (!device.compatMode()) {
        std::array<vk::DescriptorSetLayoutBinding, 5> bindings{};
        for (std::uint32_t b = 0; b < bindings.size(); ++b) {
            bindings[b] = {b, vk::DescriptorType::eStorageBuffer, 1, vk::ShaderStageFlagBits::eCompute};
        }
        vk::DescriptorSetLayoutCreateInfo info{};
        info.setBindings(bindings);
        shadow_cull_set_layout_ = vk::raii::DescriptorSetLayout(device.handle(), info);
        vk::PushConstantRange push{vk::ShaderStageFlagBits::eCompute, 0, sizeof(ShadowCullPush)};
        vk::PipelineLayoutCreateInfo layout_info{};
        layout_info.setSetLayouts(*shadow_cull_set_layout_);
        layout_info.setPushConstantRanges(push);
        shadow_cull_layout_ = vk::raii::PipelineLayout(device.handle(), layout_info);
        const vk::raii::ShaderModule module = shaders::loadModule(device, "foliage_shadow_cull.comp.spv");
        vk::ComputePipelineCreateInfo pipeline{};
        pipeline.stage = vk::PipelineShaderStageCreateInfo{{}, vk::ShaderStageFlagBits::eCompute, *module, "main"};
        pipeline.layout = *shadow_cull_layout_;
        PipelineBatch::into(shadow_cull_pipeline_, [&] { return compat::makeComputePipeline(device, pipeline); });
    }
    // Dibujo: set 0 = el de la geometria (camara, lluvia, decals), set 1 = instancias y visibles.
    {
        // 2 y 3: texturas de los arboles (color con alfa recortado, normal).
        const std::array<vk::DescriptorSetLayoutBinding, 4> bindings = {{
            {0, vk::DescriptorType::eStorageBuffer, 1, vk::ShaderStageFlagBits::eVertex},
            {1, vk::DescriptorType::eStorageBuffer, 1, vk::ShaderStageFlagBits::eVertex},
            {2, vk::DescriptorType::eCombinedImageSampler, 1, vk::ShaderStageFlagBits::eFragment},
            {3, vk::DescriptorType::eCombinedImageSampler, 1, vk::ShaderStageFlagBits::eFragment},
        }};
        vk::DescriptorSetLayoutCreateInfo info{};
        info.setBindings(bindings);
        draw_set_layout_ = vk::raii::DescriptorSetLayout(device.handle(), info);
        const std::array<vk::DescriptorSetLayout, 2> layouts = {*frame_layout, *draw_set_layout_};
        vk::PushConstantRange push{kDrawPushStages, 0, sizeof(DrawPush)};
        vk::PipelineLayoutCreateInfo layout_info{};
        layout_info.setSetLayouts(layouts);
        layout_info.setPushConstantRanges(push);
        draw_layout_ = vk::raii::PipelineLayout(device.handle(), layout_info);
    }
    // Sitio para kSetGenerations juegos de sets: el actual y los retirados que
    // aun usan los frames en vuelo (cambiar las instancias no para la GPU).
    // (Por frame: recorte 4, dibujo 2; y los de sombra, 5 y 2.)
    const std::array<vk::DescriptorPoolSize, 2> sizes = {{
        {vk::DescriptorType::eStorageBuffer, 13 * frames_in_flight * kSetGenerations},
        {vk::DescriptorType::eCombinedImageSampler, 4 * frames_in_flight * kSetGenerations},
    }};
    vk::DescriptorPoolCreateInfo pool_info{};
    pool_info.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet;
    pool_info.maxSets = 4 * frames_in_flight * kSetGenerations;
    pool_info.setPoolSizes(sizes);
    pool_ = vk::raii::DescriptorPool(device.handle(), pool_info);

    createPipelines(device, gbuffer_formats, depth_format, shadow_format, &frame_layout);
    // Las texturas de los arboles (11 capas de 1024 x 2, ~117 MB de VRAM y su
    // tiempo de generarlas) se hacen con los primeros arboles (setInstances),
    // en otro hilo (requestTextures): antes ocupaban memoria en cualquier
    // escena, sin un arbol.
    species_ = defaultSpecies();
    bounds_.create(device, sizeof(core::Vec4) * kTrees, vk::BufferUsageFlagBits::eStorageBuffer,
                   vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
    // El aspecto realista necesita BC7 y su archivo de hojas (en los moviles, el clasico).
    std::error_code missing;
    realistic_available_ = !device.compatMode() && device.textureCompressionBcSupported() &&
                           vfs::exists(shaders::directory() / asset::kTreeAtlasFile, missing);
    buildMeshes();
    readback_ready_.assign(frames_in_flight, false);
    impostor_trees_.assign(frames_in_flight, 0);
    impostor_stats_.assign(frames_in_flight, 0);
    culled_generation_.assign(frames_in_flight, 0);
    shadow_culled_.assign(frames_in_flight, ShadowCulled{});
    shadow_readback_views_.assign(frames_in_flight, 0);
}

void FoliagePass::destroy() {
    stopTextureCompression();
    // Una subida en segundo plano puede estar creando buffers: que termine.
    if (device_ != nullptr) device_->drainTasks();
    pending_.reset();
    pending_species_.reset();
    pending_textures_.reset();
    waiting_instances_.reset();
    textures_failed_ = false;
    retired_instances_.clear();
    retired_meshes_.clear();
    cpu_instances_.reset();
    cull_sets_.clear();
    draw_sets_.clear();
    shadow_cull_sets_.clear();
    shadow_draw_sets_.clear();
    instances_.destroy();
    for (VulkanBuffer& b : visible_) b.destroy();
    for (VulkanBuffer& b : commands_) b.destroy();
    for (VulkanBuffer& b : readback_) b.destroy();
    visible_.clear();
    commands_.clear();
    readback_.clear();
    shadow_visible_.clear();
    shadow_commands_.clear();
    shadow_views_.clear();
    shadow_readback_.clear();
    vertices_.destroy();
    indices_.destroy();
    bounds_.destroy();
    albedo_array_.reset();
    normal_array_.reset();
    albedo_format_ = vk::Format::eR8G8B8A8Srgb;
    albedo_layers_ = 0;
    textures_realistic_ = false;
    realistic_ = false;
    realistic_available_ = false;
    individuals_ = noIndividuals();
    texture_sampler_ = nullptr;
    gbuffer_pipeline_ = nullptr;
    gbuffer_wire_pipeline_ = nullptr;
    psx_pipeline_ = nullptr;
    psx_ = psx_tried_ = false;
    shadow_pipeline_ = nullptr;
    trunk_shadow_pipeline_ = nullptr;
    silhouettes_.destroy();
    impostors_.destroy();
    impostor_trees_.clear();
    impostor_stats_.clear();
    cull_pipeline_ = nullptr;
    shadow_cull_pipeline_ = nullptr;
    pool_ = nullptr;
    draw_layout_ = nullptr;
    cull_layout_ = nullptr;
    shadow_cull_layout_ = nullptr;
    draw_set_layout_ = nullptr;
    cull_set_layout_ = nullptr;
    shadow_cull_set_layout_ = nullptr;
    instance_count_ = 0;
    culled_generation_.clear();
    shadow_culled_.clear();
    shadow_readback_views_.clear();
    shadow_view_casters_ = {};
    ++draw_generation_;
    stats_ = FoliageStats{};
    device_ = nullptr;
}

void FoliagePass::setPsx(bool psx) {
    psx_ = psx;
    if (psx) preparePsx();
}

void FoliagePass::preparePsx() {
    if (psx_tried_ || device_ == nullptr) return;
    psx_tried_ = true;
    try {
        const compat::SpecializationScope scope(compat::kPsxConstant);
        createPipelines(*device_, gbuffer_formats_, depth_format_, vk::Format::eUndefined, nullptr, /*psx=*/true);
    } catch (const std::exception& e) {
        std::cerr << "[Vegetacion] Sin la version PSX de los arboles: " << e.what() << "\n";
    }
}

void FoliagePass::createPipelines(const VulkanDevice& device, std::array<vk::Format, GBuffer::kColorAttachmentCount> gbuffer_formats,
                                  vk::Format depth_format, vk::Format shadow_format,
                                  const vk::raii::DescriptorSetLayout* frame_layout, bool psx) {
    gbuffer_formats_ = gbuffer_formats;
    depth_format_ = depth_format;
    const vk::raii::ShaderModule vertex = shaders::loadModule(device, "foliage.vert.spv");
    const vk::raii::ShaderModule fragment = shaders::loadModule(device, "foliage.frag.spv");

    const vk::VertexInputBindingDescription binding{0, sizeof(FoliageVertex), vk::VertexInputRate::eVertex};
    static_assert(sizeof(FoliageVertex) == 64);
    const std::array<vk::VertexInputAttributeDescription, 8> attributes = {{
        {0, 0, vk::Format::eR32G32B32Sfloat, 0},
        {1, 0, vk::Format::eR32G32B32Sfloat, 12},
        {2, 0, vk::Format::eR8G8B8A8Unorm, 24},
        {3, 0, vk::Format::eR32Sfloat, 28},
        {4, 0, vk::Format::eR32G32Sfloat, 32},     // uv
        {5, 0, vk::Format::eR32G32Sfloat, 40},     // capa de textura, temblor (0 = corteza)
        {6, 0, vk::Format::eR32G32B32Sfloat, 48},  // pivote de la rama principal
        {7, 0, vk::Format::eR8G8B8A8Unorm, 60},    // fase y flexibilidad de la rama, fase de la hoja, extra
    }};
    vk::PipelineVertexInputStateCreateInfo vertex_input{};
    vertex_input.setVertexBindingDescriptions(binding);
    vertex_input.setVertexAttributeDescriptions(attributes);
    vk::PipelineInputAssemblyStateCreateInfo input_assembly{};
    input_assembly.topology = vk::PrimitiveTopology::eTriangleList;
    vk::PipelineViewportStateCreateInfo viewport{};
    viewport.viewportCount = 1;
    viewport.scissorCount = 1;
    vk::PipelineMultisampleStateCreateInfo multisample{};
    multisample.rasterizationSamples = vk::SampleCountFlagBits::e1;
    const std::array<vk::DynamicState, 2> dynamic_states = {vk::DynamicState::eViewport, vk::DynamicState::eScissor};
    vk::PipelineDynamicStateCreateInfo dynamic{};
    dynamic.setDynamicStates(dynamic_states);
    vk::PipelineDepthStencilStateCreateInfo depth{};
    depth.depthTestEnable = VK_TRUE;
    depth.depthWriteEnable = VK_TRUE;
    depth.depthCompareOp = vk::CompareOp::eLessOrEqual;

    // --- G-buffer (las dos caras: la normal se da la vuelta en el fragmento) ---
    {
        const std::array<vk::PipelineShaderStageCreateInfo, 2> stages = {{
            {{}, vk::ShaderStageFlagBits::eVertex, *vertex, "main"},
            {{}, vk::ShaderStageFlagBits::eFragment, *fragment, "main"},
        }};
        vk::PipelineRasterizationStateCreateInfo raster{};
        raster.polygonMode = vk::PolygonMode::eFill;
        raster.cullMode = vk::CullModeFlagBits::eNone;
        raster.lineWidth = 1.0f;
        std::array<vk::PipelineColorBlendAttachmentState, GBuffer::kColorAttachmentCount> blends{};
        for (auto& b : blends) {
            b.colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                               vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA;
        }
        vk::PipelineColorBlendStateCreateInfo blend{};
        blend.setAttachments(blends);
        vk::PipelineRenderingCreateInfo rendering{};
        rendering.setColorAttachmentFormats(gbuffer_formats);
        // Modo compatible: 4 destinos (GBuffer::activeColorAttachments).
        rendering.colorAttachmentCount = GBuffer::activeColorAttachments();
        blend.attachmentCount = GBuffer::activeColorAttachments();
        rendering.depthAttachmentFormat = depth_format;
        vk::GraphicsPipelineCreateInfo info{};
        info.pNext = &rendering;
        info.setStages(stages);
        info.pVertexInputState = &vertex_input;
        info.pInputAssemblyState = &input_assembly;
        info.pViewportState = &viewport;
        info.pRasterizationState = &raster;
        info.pMultisampleState = &multisample;
        info.pDepthStencilState = &depth;
        info.pColorBlendState = &blend;
        info.pDynamicState = &dynamic;
        info.layout = *draw_layout_;
        if (psx) {  // (setPsx: solo esta)
            PipelineBatch::into(psx_pipeline_, [&] { return compat::makeGraphicsPipeline(device, info); });
            impostors_.createPsx();
            return;
        }
        PipelineBatch::into(gbuffer_pipeline_, [&] { return compat::makeGraphicsPipeline(device, info); });
        if (device.fillModeNonSolidSupported()) {
            raster.polygonMode = vk::PolygonMode::eLine;
            PipelineBatch::into(gbuffer_wire_pipeline_, [&] { return compat::makeGraphicsPipeline(device, info); });
            raster.polygonMode = vk::PolygonMode::eFill;
        }
    }
    // --- Sombras (profundidad, con el recorte de las hojas) ---
    {
        const vk::raii::ShaderModule shadow_fragment = shaders::loadModule(device, "foliage_shadow.frag.spv");
        const std::array<vk::PipelineShaderStageCreateInfo, 2> stage = {{
            {{}, vk::ShaderStageFlagBits::eVertex, *vertex, "main"},
            {{}, vk::ShaderStageFlagBits::eFragment, *shadow_fragment, "main"},
        }};
        vk::PipelineRasterizationStateCreateInfo raster{};
        raster.polygonMode = vk::PolygonMode::eFill;
        raster.cullMode = vk::CullModeFlagBits::eNone;
        raster.lineWidth = 1.0f;
        raster.depthClampEnable = device.depthClampSupported() ? VK_TRUE : VK_FALSE;
        raster.depthBiasEnable = VK_TRUE;
        // Bias menor: con 1.0 / 1.75 la sombra se despegaba de las ramas y las
        // hojas (copas que flotaban sobre su sombra). Vigilar el acne en la corteza.
        raster.depthBiasConstantFactor = 0.5f;
        raster.depthBiasSlopeFactor = 1.0f;
        vk::PipelineColorBlendStateCreateInfo blend{};
        vk::PipelineRenderingCreateInfo rendering{};
        rendering.depthAttachmentFormat = shadow_format;
        vk::GraphicsPipelineCreateInfo info{};
        info.pNext = &rendering;
        info.setStages(stage);
        info.pVertexInputState = &vertex_input;
        info.pInputAssemblyState = &input_assembly;
        info.pViewportState = &viewport;
        info.pRasterizationState = &raster;
        info.pMultisampleState = &multisample;
        info.pDepthStencilState = &depth;
        info.pColorBlendState = &blend;
        info.pDynamicState = &dynamic;
        info.layout = *draw_layout_;
        // Los impostores de los lejanos (nada en el modo compatible).
        impostors_.create(device, *frame_layout, draw_set_layout_, vertex_input, gbuffer_formats, depth_format, sizeof(DrawPush));
        PipelineBatch::into(shadow_pipeline_, [&] { return compat::makeGraphicsPipeline(device, info); });
        if (shadowViewsSupported()) {
            info.stageCount = 1;
            PipelineBatch::into(trunk_shadow_pipeline_, [&] { return compat::makeGraphicsPipeline(device, info); });
            silhouettes_.create(device, draw_set_layout_, vertex_input, shadow_format, sizeof(DrawPush));
        }
    }
}

namespace {

// Los triangulos del tronco y las ramas delante de los de las hojas (los mapas de
// sombra dibujan solo los primeros). Devuelve cuantos indices son.
std::uint32_t barkFirst(asset::TreeMeshData& mesh, const std::vector<asset::TreeVertex>& vertices) {
    std::vector<std::uint32_t> bark, leaves;
    bark.reserve(mesh.indices.size());
    for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
        const bool leaf = vertices[mesh.indices[i]].flutter > 0.0f || vertices[mesh.indices[i + 1]].flutter > 0.0f ||
                          vertices[mesh.indices[i + 2]].flutter > 0.0f;
        std::vector<std::uint32_t>& list = leaf ? leaves : bark;
        list.insert(list.end(), {mesh.indices[i], mesh.indices[i + 1], mesh.indices[i + 2]});
    }
    const auto count = static_cast<std::uint32_t>(bark.size());
    bark.insert(bark.end(), leaves.begin(), leaves.end());
    mesh.indices = std::move(bark);
    return count;
}

}  // namespace

std::vector<asset::TreeKind> FoliagePass::kindsOf(const std::vector<asset::TreeSpecies>& species) {
    std::vector<asset::TreeKind> kinds;
    for (const asset::TreeSpecies& s : species) {
        if (std::find(kinds.begin(), kinds.end(), s.kind) == kinds.end()) kinds.push_back(s.kind);
    }
    return kinds;
}

std::unique_ptr<FoliagePass::SpeciesMeshes> FoliagePass::buildSpeciesMeshes(
    const VulkanDevice& device, const std::vector<asset::TreeSpecies>& species, bool realistic, bool keep_rays,
    TextureNeed textures) {
    const auto start = std::chrono::steady_clock::now();
    auto out = std::make_unique<SpeciesMeshes>();
    out->species = species;
    out->realistic = realistic;
    out->individuals.fill(1u);
    const auto species_count = static_cast<std::uint32_t>(std::min<std::size_t>(species.size(), kSpecies));
    const std::uint32_t tree_count = species_count * kVariants;  // (los demas se quedan sin malla)
    const std::vector<asset::TreeKind> kinds = kindsOf(species);
    std::vector<FoliageVertex> vertices;
    std::vector<std::uint32_t> indices;
    std::int32_t last_vertices = 0;
    const auto append = [&](const asset::TreeMeshData& m, std::uint32_t bark_count) {
        Mesh mesh;
        mesh.bark_count = bark_count;
        mesh.first_index = static_cast<std::uint32_t>(indices.size());
        mesh.index_count = static_cast<std::uint32_t>(m.indices.size());
        // (Sin vertices propios: usa los de la malla anterior.)
        if (!m.vertices.empty()) last_vertices = static_cast<std::int32_t>(vertices.size());
        mesh.vertex_offset = last_vertices;
        vertices.insert(vertices.end(), m.vertices.begin(), m.vertices.end());
        indices.insert(indices.end(), m.indices.begin(), m.indices.end());
        return mesh;
    };
    const auto boundsOf = [](const asset::TreeMeshData& m) { return core::Vec4{m.center_y, m.radius * 1.05f, m.height, 0.0f}; };
    if (realistic) {
        // Cada individuo con todos sus niveles, repartidos entre varios hilos (uno
        // solo tardaba mas de un segundo).
        struct Made {
            std::uint32_t species = 0;
            std::uint32_t individual = 0;
            asset::TreeFamily family;
            std::array<std::uint32_t, kLevels> bark{};
            FoliageSilhouettes::Crown crown;
            FoliageImpostors::Box box;
        };
        static_assert(kLevels == static_cast<std::uint32_t>(asset::kTreeRealLevels));
        std::vector<Made> made;
        std::array<std::size_t, kSpecies> first_made{};
        for (std::uint32_t s = 0; s < species_count; ++s) {
            out->individuals[s] = static_cast<std::uint32_t>(std::clamp(species[s].individuals, 1, asset::kTreeIndividuals));
            first_made[s] = made.size();
            for (std::uint32_t i = 0; i < out->individuals[s]; ++i) {
                Made& m = made.emplace_back();
                m.species = s;
                m.individual = i;
            }
        }
        std::atomic<std::size_t> next{0};
        std::exception_ptr failed;
        std::mutex failed_mutex;
        const auto work = [&] {
            try {
                for (std::size_t i = next.fetch_add(1); i < made.size(); i = next.fetch_add(1)) {
                    Made& m = made[i];
                    const asset::TreeSpecies& own_species = species[m.species];
                    m.family = asset::buildRealisticFamily(own_species, static_cast<int>(m.individual));
                    // Las dos capas de su tipo de arbol.
                    const auto shift = static_cast<float>(
                        static_cast<std::uint32_t>(std::find(kinds.begin(), kinds.end(), own_species.kind) - kinds.begin()) *
                        asset::kTreeLayersPerSpecies);
                    for (std::uint32_t l = 0; l < kLevels; ++l) {
                        for (FoliageVertex& v : m.family.levels[l].vertices) v.layer += shift;
                        const asset::TreeMeshData& own = m.family.levels[l].vertices.empty() ? m.family.levels[0] : m.family.levels[l];
                        m.bark[l] = barkFirst(m.family.levels[l], own.vertices);
                    }
                    for (FoliageVertex& v : m.family.rays.vertices) v.layer += shift;
                    m.crown = FoliageSilhouettes::crownOf(m.family.levels[kNearLevel]);
                    m.box = FoliageImpostors::boxOf(m.family.levels[kNearLevel]);
                }
            } catch (...) {
                const std::lock_guard lock(failed_mutex);
                failed = std::current_exception();
            }
        };
        std::vector<std::thread> helpers;
        const std::size_t extra = std::clamp<std::size_t>(std::thread::hardware_concurrency() / 2, 1, 8) - 1;
        for (std::size_t i = 0; i < std::min(extra, made.size()); ++i) helpers.emplace_back(work);
        work();
        for (std::thread& t : helpers) t.join();
        if (failed) std::rethrow_exception(failed);
        std::size_t vertex_count = 0, index_count = 0;
        for (const Made& m : made) {
            for (const asset::TreeMeshData& level : m.family.levels) {
                vertex_count += level.vertices.size();
                index_count += level.indices.size();
            }
        }
        vertices.reserve(vertex_count);
        indices.reserve(index_count + 6);
        out->crowns.resize(tree_count);
        for (std::uint32_t t = 0; t < tree_count; ++t) {
            const std::uint32_t individual = t % kVariants;
            const std::uint32_t individuals = out->individuals[t / kVariants];
            if (individual >= individuals) {
                // Con menos variedad, se repiten.
                const std::uint32_t model = t - individual + individual % individuals;
                for (std::uint32_t l = 0; l < kLevels; ++l) {
                    out->meshes[t * kLevels + l] = out->meshes[model * kLevels + l];
                    out->triangles[t * kLevels + l] = out->triangles[model * kLevels + l];
                }
                out->bounds[t] = out->bounds[model];
                out->crowns[t] = out->crowns[model];
                out->boxes[t] = out->boxes[model];
                continue;
            }
            Made& m = made[first_made[t / kVariants] + individual];
            for (std::uint32_t l = 0; l < kLevels; ++l) {
                out->meshes[t * kLevels + l] = append(m.family.levels[l], m.bark[l]);
                out->triangles[t * kLevels + l] = static_cast<std::uint32_t>(m.family.levels[l].indices.size() / 3);
            }
            // La esfera del nivel mas grande, para el recorte.
            const core::Vec4 near_bounds = boundsOf(m.family.levels[0]);
            const core::Vec4 next_bounds = boundsOf(m.family.levels[kNearLevel]);
            out->bounds[t] = near_bounds.y > next_bounds.y ? near_bounds : next_bounds;
            out->crowns[t] = std::move(m.crown);
            out->boxes[t] = m.box;
            if (keep_rays) out->rt_meshes[t] = std::move(m.family.rays);
            m.family = asset::TreeFamily{};
        }
    } else {
        out->crowns.resize(species_count);
        for (std::uint32_t s = 0; s < species_count; ++s) {
            const std::uint32_t first = s * kVariants;
            for (std::uint32_t l = 0; l < 3; ++l) {
                asset::TreeMeshData m = asset::buildTree(species[s], static_cast<int>(l));
                const std::uint32_t bark = barkFirst(m, m.vertices);
                // (Los dos primeros de la lista, los de los realistas, no se usan.)
                out->meshes[first * kLevels + kNearLevel + l] = append(m, bark);
                out->triangles[first * kLevels + kNearLevel + l] = static_cast<std::uint32_t>(m.indices.size() / 3);
                // La esfera del nivel 0 (el mas grande) para el recorte.
                if (l == 0) out->bounds[first] = boundsOf(m);
                if (l == 0) out->crowns[s] = FoliageSilhouettes::crownOf(m);
                if (l == 1 && keep_rays) out->rt_meshes[first] = asset::buildTreeRays(species[s]);
            }
            for (std::uint32_t l = 0; l < kNearLevel; ++l) {
                out->meshes[first * kLevels + l] = out->meshes[first * kLevels + kNearLevel];
                out->triangles[first * kLevels + l] = out->triangles[first * kLevels + kNearLevel];
            }
            for (std::uint32_t v = 1; v < kVariants; ++v) {
                for (std::uint32_t l = 0; l < kLevels; ++l) {
                    out->meshes[(first + v) * kLevels + l] = out->meshes[first * kLevels + l];
                    out->triangles[(first + v) * kLevels + l] = out->triangles[first * kLevels + l];
                }
                out->bounds[first + v] = out->bounds[first];
            }
        }
    }
    out->quad_first_index = static_cast<std::uint32_t>(indices.size());
    indices.insert(indices.end(), {0u, 1u, 2u, 2u, 1u, 3u});
    // createDeviceLocal espera solo a su propia copia (fence propia), no a la GPU.
    out->vertices = VulkanBuffer::createDeviceLocal(device, vertices.data(), vertices.size() * sizeof(FoliageVertex),
                                                    vk::BufferUsageFlagBits::eVertexBuffer);
    out->indices = VulkanBuffer::createDeviceLocal(device, indices.data(), indices.size() * sizeof(std::uint32_t),
                                                   vk::BufferUsageFlagBits::eIndexBuffer);
    if (textures == TextureNeed::Realistic) {
        out->textures = loadScannedTextures(device, kinds);
    } else if (textures == TextureNeed::Classic) {
        out->textures = buildTextures(device);
    }
    if (realistic) {
        std::cout << "[Vegetacion] " << species_count << " especies de arboles: "
                  << (vertices.size() * sizeof(FoliageVertex) + indices.size() * sizeof(std::uint32_t)) / (1024 * 1024) << " MB en "
                  << std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - start).count() << " ms\n";
    }
    return out;
}

bool FoliagePass::adoptSpeciesMeshes(SpeciesMeshes& m) {
    if (m.textures && instance_count_ > 0) {
        // Otras texturas: los sets de ahora los usan los frames en vuelo.
        RetiredInstances old;
        std::vector<vk::raii::DescriptorSet> cull_sets, draw_sets, shadow_cull_sets, shadow_draw_sets;
        if (!allocateSets(cull_sets, draw_sets, shadow_cull_sets, shadow_draw_sets)) return false;
        old.cull_sets = std::move(cull_sets_);
        old.draw_sets = std::move(draw_sets_);
        old.shadow_cull_sets = std::move(shadow_cull_sets_);
        old.shadow_draw_sets = std::move(shadow_draw_sets_);
        old.frames = frames_ + 1;
        retired_instances_.push_back(std::move(old));
        cull_sets_ = std::move(cull_sets);
        draw_sets_ = std::move(draw_sets);
        shadow_cull_sets_ = std::move(shadow_cull_sets);
        shadow_draw_sets_ = std::move(shadow_draw_sets);
    }
    // Los frames en vuelo aun dibujan con las mallas de antes: se retiran.
    if (vertices_.isValid() || indices_.isValid()) {
        RetiredMeshes old;
        old.vertices = std::move(vertices_);
        old.indices = std::move(indices_);
        if (m.textures) {
            old.albedo = std::move(albedo_array_);
            old.normal = std::move(normal_array_);
        }
        old.frames = frames_ + 1;
        retired_meshes_.push_back(std::move(old));
    }
    if (m.textures) {
        // Las clasicas que se estuvieran haciendo ya no valen.
        if (m.textures->realistic) pending_textures_.reset();
        adoptTextures(*m.textures);
        if (instance_count_ > 0) writeSets();
    }
    species_ = m.species;
    realistic_ = m.realistic;
    individuals_ = m.individuals;
    vertices_ = std::move(m.vertices);
    indices_ = std::move(m.indices);
    meshes_ = m.meshes;
    quad_first_index_ = m.quad_first_index;
    silhouettes_.setCrowns(std::move(m.crowns), realistic_ ? FoliageSilhouettes::kRealYaws : FoliageSilhouettes::kYaws,
                           realistic_ ? FoliageSilhouettes::kRealSize : FoliageSilhouettes::kSize);
    triangles_ = m.triangles;
    {
        // Sus impostores, de la malla de cerca (los clasicos no llevan).
        std::array<FoliageImpostors::Tree, kTrees> trees{};
        for (std::uint32_t t = 0; t < kTrees && realistic_; ++t) {
            if (t / kVariants >= species_.size()) break;
            const Mesh& mesh = meshes_[t * kLevels + kNearLevel];
            trees[t] = {species_[t / kVariants], treeModel(t) % kVariants, m.boxes[t],
                        {mesh.first_index, mesh.index_count, mesh.vertex_offset}};
        }
        impostors_.setTrees(trees);
    }
    rt_meshes_ = std::move(m.rt_meshes);
    // bounds_ es memoria visible y coherente que lee el recorte de los frames
    // en vuelo: 768 bytes; como mucho un frame recorta con la esfera nueva
    // sobre la malla vieja (sin efecto visible ni riesgo para la GPU).
    bounds_.write(m.bounds.data(), sizeof(m.bounds));
    ++species_revision_;
    // Los comandos ya recortados llevan los indices de las mallas de antes:
    // ningun frame los usa hasta recortar otra vez (recordCull).
    ++draw_generation_;
    return true;
}

void FoliagePass::prepareMeshes(const VulkanDevice& device) {
    prepared_meshes_ = std::async(std::launch::async, [&device] {
        return buildSpeciesMeshes(device, defaultSpecies(), false, device.rayTracingSupported(), TextureNeed::None);
    });
}

void FoliagePass::buildMeshes() {
    // Solo al crear el pase (aun no hay frames en vuelo).
    std::unique_ptr<SpeciesMeshes> m;
    if (prepared_meshes_.valid()) m = prepared_meshes_.get();
    if (!m || m->species != species_) {
        m = buildSpeciesMeshes(*device_, species_, false, device_->rayTracingSupported(), TextureNeed::None);
    }
    adoptSpeciesMeshes(*m);
}

void FoliagePass::setSpecies(const std::vector<asset::TreeSpecies>& species) {
    if (device_ == nullptr || species.empty() || species.size() > kSpecies) return;
    // Ya en construccion: nada (no se lanza otra igual cada frame).
    if (pending_species_ && species == pending_species_->species) return;
    if (!pending_species_ && species == species_) return;
    // Otra distinta mientras se construye una: la nueva la sustituye (el
    // resultado de la anterior se descarta al terminar). Volver a las de
    // ahora tambien cancela la pendiente.
    if (pending_species_ && species == species_) {
        pending_species_.reset();
        return;
    }
    // El aspecto es el de la primera (el mismo para todas: RenderSync).
    const bool realistic = realistic_available_ && species[0].look == asset::TreeLook::Realistic;
    TextureNeed textures = TextureNeed::None;
    if (realistic) {
        if (!textures_realistic_ || kindsOf(species) != texture_kinds_) textures = TextureNeed::Realistic;
    } else if (textures_realistic_) {
        textures = TextureNeed::Classic;
    }
    auto pending = std::make_shared<PendingSpecies>();
    pending->species = species;
    pending->textures = textures != TextureNeed::None;
    pending_species_ = pending;
    const VulkanDevice* device = device_;
    const bool keep_rays = device_->rayTracingSupported();
    const auto task = [device, pending, realistic, keep_rays, textures]() {
        try {
            pending->result = buildSpeciesMeshes(*device, pending->species, realistic, keep_rays, textures);
            pending->state.store(1, std::memory_order_release);
        } catch (const std::exception& e) {
            std::cerr << "[Vegetacion] No se pudieron rehacer las especies: " << e.what() << "\n";
            pending->state.store(2, std::memory_order_release);
        }
    };
    // Con texturas tarda mas (leerlas o generarlas): a los hilos de streaming, que
    // no dejan sin sitio a las tareas cortas del terreno.
    if (textures != TextureNeed::None) {
        device_->runStreamingTask(task);
    } else {
        device_->runTask(task);
    }
}

std::vector<asset::TreeSpecies> FoliagePass::canopySpecies() const {
    std::vector<asset::TreeSpecies> out = species_;
    // Radio de la copa de cada especie realista (en alturas suyas) entre el que la
    // hierba le supone a la clasica que hace de ella.
    struct As {
        asset::TreeKind kind;
        float height;
    };
    static constexpr std::array<As, asset::kTreeKindCount> kAs = {{
        {asset::TreeKind::Pine, 1.35f}, {asset::TreeKind::Fir, 0.97f}, {asset::TreeKind::Oak, 1.3f},
        {asset::TreeKind::Birch, 1.15f}, {asset::TreeKind::Palm, 1.8f}, {asset::TreeKind::Willow, 1.2f},
        {asset::TreeKind::Oak, 1.55f}, {asset::TreeKind::Oak, 1.5f}, {asset::TreeKind::Birch, 0.7f},
        {asset::TreeKind::Pine, 0.6f}, {asset::TreeKind::Oak, 1.3f}, {asset::TreeKind::Pine, 0.0f}}};
    for (asset::TreeSpecies& s : out) {
        const auto kind = static_cast<std::size_t>(std::clamp(static_cast<int>(s.kind), 0, asset::kTreeKindCount - 1));
        if (!realistic_ && kind < static_cast<std::size_t>(asset::kTreeClassicKindCount)) continue;
        s.kind = kAs[kind].kind;
        if (realistic_) s.height *= kAs[kind].height;
    }
    return out;
}

// Texturas de los arboles en BC7: generateTreeTextures da 11 capas de 1024
// con sus mips para el color y otras 11 para las normales (132 MB en RGBA8).
// Se comprimen una vez en segundo plano a la cache del usuario
// (asset::compressBc7Layers) y se suben en BC7 desde el arranque siguiente.
// Medido: el color da 41,8 dB y pasa a BC7 (66 -> 16,5 MB); las normales
// (con su oclusion y un dato en el alfa) dan 40,0 dB en su peor capa, se
// quedan en RGBA8.

void FoliagePass::stopTextureCompression() {
    if (bc7_stop_) bc7_stop_->store(true);
    if (bc7_thread_.joinable()) bc7_thread_.join();
    bc7_stop_.reset();
}

// Crea la imagen y sube sus capas; espera a su propia copia (submitOneTime), no a la
// GPU entera. En cualquier hilo.
void FoliagePass::uploadLayers(const VulkanDevice& device, TextureArray& texture,
                               const std::vector<std::vector<std::vector<std::uint8_t>>>& layers, std::uint32_t side,
                               std::uint32_t mips, vk::Format format) {
    const auto count = static_cast<std::uint32_t>(layers.size());
    vk::ImageCreateInfo info{};
    info.imageType = vk::ImageType::e2D;
    info.format = format;
    info.extent = vk::Extent3D{side, side, 1};
    info.mipLevels = mips;
    info.arrayLayers = count;
    info.samples = vk::SampleCountFlagBits::e1;
    info.tiling = vk::ImageTiling::eOptimal;
    info.usage = vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst;
    info.initialLayout = vk::ImageLayout::eUndefined;
    // El color (SRGB) tambien se ve como UNORM desde los rayos.
    if (format == vk::Format::eR8G8B8A8Srgb || format == vk::Format::eBc7SrgbBlock) {
        info.flags = vk::ImageCreateFlagBits::eMutableFormat;
    }
    texture.image = vk::raii::Image(device.handle(), info);
    const vk::MemoryRequirements requirements = texture.image.getMemoryRequirements();
    vk::MemoryAllocateInfo allocate{};
    allocate.allocationSize = requirements.size;
    allocate.memoryTypeIndex = device.findMemoryType(requirements.memoryTypeBits, vk::MemoryPropertyFlagBits::eDeviceLocal);
    // Se usa en cada frame: con la memoria de video llena, lo ultimo que puede salir.
    const vk::MemoryPriorityAllocateInfoEXT priority{1.0f};
    if (device.memoryPrioritySupported()) allocate.pNext = &priority;
    texture.memory = vk::raii::DeviceMemory(device.handle(), allocate);
    texture.ticket = GpuMemoryTicket(GpuMemoryKind::Texture, requirements.size);
    texture.image.bindMemory(*texture.memory, 0);

    vk::DeviceSize total = 0;
    for (const auto& layer : layers) {
        for (const auto& level : layer) total += level.size();
    }
    VulkanBuffer staging;
    staging.create(device, total, vk::BufferUsageFlagBits::eTransferSrc,
                   vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
    std::vector<vk::BufferImageCopy> regions;
    vk::DeviceSize offset = 0;
    for (std::uint32_t l = 0; l < count; ++l) {
        std::uint32_t size = side;
        for (std::uint32_t m = 0; m < mips && m < layers[l].size(); ++m) {
            staging.write(layers[l][m].data(), layers[l][m].size(), offset);
            vk::BufferImageCopy region{};
            region.bufferOffset = offset;
            region.imageSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, m, l, 1};
            region.imageExtent = vk::Extent3D{size, size, 1};
            regions.push_back(region);
            offset += layers[l][m].size();
            size = std::max(size / 2, 1U);
        }
    }
    const vk::Image image = *texture.image;
    device.submitOneTime([&](const vk::raii::CommandBuffer& cmd) {
        vk::ImageMemoryBarrier2 to_copy{};
        to_copy.srcStageMask = vk::PipelineStageFlagBits2::eTopOfPipe;
        to_copy.dstStageMask = vk::PipelineStageFlagBits2::eTransfer;
        to_copy.dstAccessMask = vk::AccessFlagBits2::eTransferWrite;
        to_copy.oldLayout = vk::ImageLayout::eUndefined;
        to_copy.newLayout = vk::ImageLayout::eTransferDstOptimal;
        to_copy.image = image;
        to_copy.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, mips, 0, count};
        compat::pipelineBarrier(cmd, vk::DependencyInfo{}.setImageMemoryBarriers(to_copy));
        cmd.copyBufferToImage(*staging.handle(), image, vk::ImageLayout::eTransferDstOptimal, regions);
        vk::ImageMemoryBarrier2 to_read = to_copy;
        to_read.srcStageMask = vk::PipelineStageFlagBits2::eTransfer;
        to_read.srcAccessMask = vk::AccessFlagBits2::eTransferWrite;
        to_read.dstStageMask = vk::PipelineStageFlagBits2::eFragmentShader;
        to_read.dstAccessMask = vk::AccessFlagBits2::eShaderSampledRead;
        to_read.oldLayout = vk::ImageLayout::eTransferDstOptimal;
        to_read.newLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
        compat::pipelineBarrier(cmd, vk::DependencyInfo{}.setImageMemoryBarriers(to_read));
    });
    vk::ImageViewCreateInfo view{};
    view.image = image;
    view.viewType = vk::ImageViewType::e2DArray;
    view.format = format;
    view.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, mips, 0, count};
    texture.view = vk::raii::ImageView(device.handle(), view);
}

std::unique_ptr<FoliagePass::BuiltTextures> FoliagePass::loadScannedTextures(const VulkanDevice& device,
                                                                             std::vector<asset::TreeKind> kinds) {
    const auto start = std::chrono::steady_clock::now();
    asset::TreeAtlasLayers atlas;
    std::string error;
    if (!asset::readTreeAtlas(shaders::directory() / asset::kTreeAtlasFile, kinds, atlas, &error)) {
        throw std::runtime_error(std::string(asset::kTreeAtlasFile) + ": " + error);
    }
    auto out = std::make_unique<BuiltTextures>();
    out->realistic = true;
    out->albedo_format = vk::Format::eBc7SrgbBlock;
    out->mips = atlas.mips;
    out->layers = static_cast<std::uint32_t>(atlas.albedo.size());
    uploadLayers(device, out->albedo, atlas.albedo, atlas.size, atlas.mips, out->albedo_format);
    uploadLayers(device, out->normal, atlas.normal, atlas.size, atlas.mips, vk::Format::eBc7UnormBlock);
    std::cout << "[Vegetacion] Hojas y cortezas de ";
    for (std::size_t k = 0; k < kinds.size(); ++k) {
        std::cout << (k == 0 ? "" : k + 1 == kinds.size() ? " y " : ", ") << asset::treeKindName(kinds[k]);
    }
    std::cout << " en " << std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - start).count() << " ms\n";
    out->kinds = std::move(kinds);
    return out;
}

// En cualquier hilo (runStreamingTask): genera, mira la cache de BC7, crea
// las imagenes y espera a su propia copia (submitOneTime), no a la GPU entera.
std::unique_ptr<FoliagePass::BuiltTextures> FoliagePass::buildTextures(const VulkanDevice& device) {
    auto out = std::make_unique<BuiltTextures>();
    auto generated = std::make_shared<asset::TreeTextures>(asset::generateTreeTextures(1024));
    const asset::TreeTextures& t = *generated;
    const std::uint64_t hash = asset::hashMipLayers(t.normal, asset::hashMipLayers(t.albedo, t.size));
    const std::filesystem::path cache_file = device.textureCompressionBcSupported()
                                                 ? asset::userTextureCachePath("arboles", hash)
                                                 : std::filesystem::path{};
    asset::Bc7ArrayCache cache;
    const bool cached =
        !cache_file.empty() && asset::readBc7ArrayCache(cache_file, hash, t.size, {&t.albedo, &t.normal}, cache);
    const bool albedo_bc7 = cached && cache.bc7[0];
    const bool normal_bc7 = cached && cache.bc7[1];
    out->albedo_format = albedo_bc7 ? vk::Format::eBc7SrgbBlock : vk::Format::eR8G8B8A8Srgb;
    uploadLayers(device, out->albedo, albedo_bc7 ? cache.blocks[0] : t.albedo, t.size, t.mips, out->albedo_format);
    out->mips = t.mips;
    out->layers = static_cast<std::uint32_t>(t.albedo.size());
    uploadLayers(device, out->normal, normal_bc7 ? cache.blocks[1] : t.normal, t.size, t.mips,
                 normal_bc7 ? vk::Format::eBc7UnormBlock : vk::Format::eR8G8B8A8Unorm);
    if (cached) {
        std::cout << "[Vegetacion] Texturas de los arboles (cache " << cache_file.filename().string() << "): color "
                  << (albedo_bc7 ? "BC7" : "RGBA8") << ", normales " << (normal_bc7 ? "BC7" : "RGBA8") << "\n";
    } else if (!cache_file.empty()) {
        out->generated = std::move(generated);
        out->cache_file = cache_file;
        out->hash = hash;
    }
    return out;
}

void FoliagePass::requestTextures() {
    if (albedo_layers_ > 0 || pending_textures_ || textures_failed_ || device_ == nullptr) return;
    auto pending = std::make_shared<PendingTextures>();
    pending_textures_ = pending;
    const VulkanDevice* device = device_;
    // Hilos de streaming (tarea larga): no deja sin hilo a las tareas cortas
    // del terreno ni a las propias instancias.
    device_->runStreamingTask([device, pending]() {
        try {
            pending->result = buildTextures(*device);
            pending->state.store(1, std::memory_order_release);
        } catch (const std::exception& e) {
            std::cerr << "[Vegetacion] No se pudieron crear las texturas de los arboles: " << e.what() << "\n";
            pending->state.store(2, std::memory_order_release);
        }
    });
}

void FoliagePass::adoptTextures(BuiltTextures& built) {
    stopTextureCompression();
    albedo_array_ = std::make_shared<TextureArray>(std::move(built.albedo));
    normal_array_ = std::make_shared<TextureArray>(std::move(built.normal));
    textures_realistic_ = built.realistic;
    texture_kinds_ = built.kinds;
    albedo_format_ = built.albedo_format;
    albedo_mips_ = built.mips;
    albedo_layers_ = built.layers;
    ++species_revision_;  // la escena de rayos las incluye al rehacerse
    if (built.generated) {
        // Una vez: a BC7 en segundo plano (3 hilos, para no frenar el juego)
        // y a la cache; el siguiente arranque ya las sube comprimidas.
        auto stop = std::make_shared<std::atomic<bool>>(false);
        bc7_stop_ = stop;
        bc7_thread_ = std::thread([generated = std::move(built.generated), hash = built.hash,
                                   cache_file = built.cache_file, stop] {
            const auto start = std::chrono::steady_clock::now();
            const unsigned threads = std::max(std::thread::hardware_concurrency() / 4, 1u);
            asset::Bc7ArrayCache result;
            result.bc7.assign(2, 0);
            result.blocks.assign(2, {});
            double psnr[2] = {0.0, 0.0};
            result.bc7[0] = asset::compressBc7Layers(generated->albedo, generated->size, result.blocks[0], *stop, threads,
                                                     /*premultiplied=*/true, psnr[0]) ? 1 : 0;
            if (stop->load()) return;
            result.bc7[1] = asset::compressBc7Layers(generated->normal, generated->size, result.blocks[1], *stop, threads,
                                                     /*premultiplied=*/false, psnr[1]) ? 1 : 0;
            if (stop->load()) return;
            for (std::size_t a = 0; a < 2; ++a) {
                if (!result.bc7[a]) result.blocks[a].clear();
            }
            if (!asset::writeBc7ArrayCache(cache_file, hash, generated->size, {&generated->albedo, &generated->normal},
                                           result)) {
                return;
            }
            const float seconds = std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count();
            std::cout << "[Vegetacion] Texturas de los arboles comprimidas para el proximo arranque en " << seconds
                      << " s: color " << (result.bc7[0] ? "BC7" : "RGBA8") << " (PSNR " << psnr[0] << " dB), normales "
                      << (result.bc7[1] ? "BC7" : "RGBA8") << " (PSNR " << psnr[1] << " dB)\n";
        });
    }
    // (Al cambiar de texturas el de antes sigue: lo usan los frames en vuelo.)
    if (!*texture_sampler_) createTextureSampler();
}

// Repetido, trilineal y con el filtrado de la configuracion grafica.
void FoliagePass::createTextureSampler() {
    vk::SamplerCreateInfo sampler{};
    sampler.magFilter = vk::Filter::eLinear;
    sampler.minFilter = vk::Filter::eLinear;
    sampler.mipmapMode = vk::SamplerMipmapMode::eLinear;
    sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = vk::SamplerAddressMode::eRepeat;
    sampler.maxLod = VK_LOD_CLAMP_NONE;
    applyTextureFiltering(sampler, device_->physicalDevice(), filtering_);
    texture_sampler_ = vk::raii::Sampler(device_->handle(), sampler);
}

void FoliagePass::setTextureFiltering(const TextureFiltering& filtering) {
    if (filtering == filtering_) return;
    filtering_ = filtering;
    if (device_ == nullptr || !*texture_sampler_) return;
    createTextureSampler();
    // Solo las dos texturas de los sets de dibujo (los buffers no cambian).
    for (std::size_t f = 0; f < draw_sets_.size(); ++f) {
        const vk::DescriptorImageInfo albedo{*texture_sampler_, *albedo_array_->view, vk::ImageLayout::eShaderReadOnlyOptimal};
        const vk::DescriptorImageInfo normal{*texture_sampler_, *normal_array_->view, vk::ImageLayout::eShaderReadOnlyOptimal};
        std::array<vk::WriteDescriptorSet, 2> writes{};
        writes[0].dstSet = *draw_sets_[f];
        writes[0].dstBinding = 2;
        writes[0].descriptorType = vk::DescriptorType::eCombinedImageSampler;
        writes[0].setImageInfo(albedo);
        writes[1].dstSet = *draw_sets_[f];
        writes[1].dstBinding = 3;
        writes[1].descriptorType = vk::DescriptorType::eCombinedImageSampler;
        writes[1].setImageInfo(normal);
        device_->handle().updateDescriptorSets(writes, nullptr);
        if (f >= shadow_draw_sets_.size()) continue;
        for (vk::WriteDescriptorSet& w : writes) w.dstSet = *shadow_draw_sets_[f];
        device_->handle().updateDescriptorSets(writes, nullptr);
    }
}

// -----------------------------------------------------------------------------
// Instancias
// -----------------------------------------------------------------------------

const std::vector<FoliageInstance>& FoliagePass::cpuInstances() const {
    static const std::vector<FoliageInstance> kEmpty;
    return cpu_instances_ ? *cpu_instances_ : kEmpty;
}

std::shared_ptr<FoliagePass::InstanceBuffers> FoliagePass::buildInstances(
    const VulkanDevice& device, std::uint32_t frames, bool shadow_views, const std::vector<FoliageInstance>& input,
    std::shared_ptr<const std::vector<FoliageInstance>> shared, bool keep_cpu, bool async,
    std::shared_ptr<GpuTicket>& ticket) {
    auto out = std::make_shared<InstanceBuffers>();
    const std::size_t count = std::min<std::size_t>(input.size(), kMaxInstances);
    out->count = static_cast<std::uint32_t>(count);
    if (keep_cpu) {
        // Los rayos leen las mismas (sin copiar si son todas).
        out->cpu = shared && count == input.size()
                       ? std::move(shared)
                       : std::make_shared<const std::vector<FoliageInstance>>(
                             input.begin(), input.begin() + static_cast<std::ptrdiff_t>(count));
    }
    if (count == 0) return out;
    for (std::size_t i = 0; i < count; ++i) {
        ++out->tree_count[treeOf(input[i])];
    }
    const vk::DeviceSize instance_bytes = count * sizeof(FoliageInstance);
    if (async) {
        auto staging = std::make_shared<VulkanBuffer>();
        staging->create(device, instance_bytes, vk::BufferUsageFlagBits::eTransferSrc,
                        vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
        staging->write(input.data(), instance_bytes);
        out->instances.create(device, instance_bytes,
                              vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eTransferDst,
                              vk::MemoryPropertyFlagBits::eDeviceLocal);
        const vk::Buffer source = *staging->handle();
        const vk::Buffer target = *out->instances.handle();
        // El destino (todo `out`) y el staging viven hasta que la GPU termina.
        ticket = device.submitAsync(
            [&](const vk::raii::CommandBuffer& cmd) {
                vk::BufferCopy region{};
                region.size = instance_bytes;
                cmd.copyBuffer(source, target, region);
                memoryBarrier(cmd, vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferWrite,
                              vk::PipelineStageFlagBits2::eComputeShader | vk::PipelineStageFlagBits2::eVertexShader,
                              vk::AccessFlagBits2::eShaderStorageRead);
            },
            {staging, out});
    } else {
        out->instances = VulkanBuffer::createDeviceLocal(device, input.data(), instance_bytes,
                                                         vk::BufferUsageFlagBits::eStorageBuffer);
    }
    // En cada lista caben todos los de su arbol. Con listas por mapa de sombras,
    // las dos de sombra de siempre no se usan (ni ocupan).
    const std::uint32_t lists = shadow_views ? kLevels : kLists;
    out->visible_bytes = static_cast<vk::DeviceSize>(count) * lists * sizeof(std::uint32_t);
    std::uint32_t offset = 0;
    for (std::uint32_t t = 0; t < kTrees; ++t) {
        for (std::uint32_t l = 0; l < lists; ++l) {
            out->template_first_instance[t * kLists + l] = offset * lists + l * out->tree_count[t];
        }
        offset += out->tree_count[t];
    }
    for (std::uint32_t f = 0; f < frames; ++f) {
        VulkanBuffer visible;
        visible.create(device, out->visible_bytes, vk::BufferUsageFlagBits::eStorageBuffer,
                       vk::MemoryPropertyFlagBits::eDeviceLocal);
        out->visible.push_back(std::move(visible));
        VulkanBuffer commands;
        commands.create(device, sizeof(DrawCommand) * kTrees * kLists,
                        vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eIndirectBuffer |
                            vk::BufferUsageFlagBits::eTransferDst | vk::BufferUsageFlagBits::eTransferSrc,
                        vk::MemoryPropertyFlagBits::eDeviceLocal);
        out->commands.push_back(std::move(commands));
        VulkanBuffer readback;
        readback.create(device, sizeof(DrawCommand) * kTrees * kLists, vk::BufferUsageFlagBits::eTransferDst,
                        vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
        out->readback.push_back(std::move(readback));
    }
    if (shadow_views) {
        std::uint32_t capacity = 0;
        for (const std::uint32_t n : out->tree_count) capacity += shadowCapacity(n);
        const vk::DeviceSize list_bytes = static_cast<vk::DeviceSize>(capacity) * kShadowViews * sizeof(std::uint32_t);
        for (std::uint32_t f = 0; f < frames; ++f) {
            VulkanBuffer visible;
            visible.create(device, list_bytes, vk::BufferUsageFlagBits::eStorageBuffer,
                           vk::MemoryPropertyFlagBits::eDeviceLocal);
            out->shadow_visible.push_back(std::move(visible));
            VulkanBuffer commands;
            commands.create(device, sizeof(ShadowCommands),
                            vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eIndirectBuffer |
                                vk::BufferUsageFlagBits::eTransferDst | vk::BufferUsageFlagBits::eTransferSrc,
                            vk::MemoryPropertyFlagBits::eDeviceLocal);
            out->shadow_commands.push_back(std::move(commands));
            VulkanBuffer views;
            views.create(device, sizeof(GpuShadowView) * kShadowViews,
                         vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eTransferDst,
                         vk::MemoryPropertyFlagBits::eDeviceLocal);
            out->shadow_views.push_back(std::move(views));
            VulkanBuffer readback;
            readback.create(device, sizeof(ShadowCommands), vk::BufferUsageFlagBits::eTransferDst,
                            vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
            out->shadow_readback.push_back(std::move(readback));
        }
        out->visible_bytes += list_bytes;
    }
    return out;
}

bool FoliagePass::adoptInstances(const std::shared_ptr<InstanceBuffers>& buffers) {
    InstanceBuffers& b = *buffers;
    std::vector<vk::raii::DescriptorSet> cull_sets;
    std::vector<vk::raii::DescriptorSet> draw_sets;
    std::vector<vk::raii::DescriptorSet> shadow_cull_sets;
    std::vector<vk::raii::DescriptorSet> shadow_draw_sets;
    // Un juego nuevo sustituye al que esperaba a las texturas.
    waiting_instances_.reset();
    if (b.count > 0) {
        const bool species_coming = pending_species_ && pending_species_->textures && instance_count_ == 0;
        if (albedo_layers_ == 0 || species_coming) {
            // Las texturas de los arboles se hacen en otro hilo con los
            // primeros (una vez): hasta que esten, este juego espera y lo
            // adopta pollAsync. Antes, ~1,1 s en este frame. (Si vienen con las
            // especies, tambien espera: no se ven un momento las de antes.)
            if (!species_coming) requestTextures();
            waiting_instances_ = buffers;
            return true;
        }
        if (!allocateSets(cull_sets, draw_sets, shadow_cull_sets, shadow_draw_sets)) return false;
    }
    // Lo de antes lo pueden estar usando los frames en vuelo: se retira.
    if (instances_.isValid() || !cull_sets_.empty() || !draw_sets_.empty()) {
        RetiredInstances old;
        old.instances = std::move(instances_);
        old.visible = std::move(visible_);
        old.commands = std::move(commands_);
        old.readback = std::move(readback_);
        for (std::vector<VulkanBuffer>* list : {&shadow_visible_, &shadow_commands_, &shadow_views_, &shadow_readback_}) {
            for (VulkanBuffer& buffer : *list) old.shadow_buffers.push_back(std::move(buffer));
            list->clear();
        }
        old.cull_sets = std::move(cull_sets_);
        old.draw_sets = std::move(draw_sets_);
        old.shadow_cull_sets = std::move(shadow_cull_sets_);
        old.shadow_draw_sets = std::move(shadow_draw_sets_);
        old.frames = frames_ + 1;
        retired_instances_.push_back(std::move(old));
    }
    instances_ = std::move(b.instances);
    visible_ = std::move(b.visible);
    commands_ = std::move(b.commands);
    readback_ = std::move(b.readback);
    shadow_visible_ = std::move(b.shadow_visible);
    shadow_commands_ = std::move(b.shadow_commands);
    shadow_views_ = std::move(b.shadow_views);
    shadow_readback_ = std::move(b.shadow_readback);
    cull_sets_ = std::move(cull_sets);
    draw_sets_ = std::move(draw_sets);
    shadow_cull_sets_ = std::move(shadow_cull_sets);
    shadow_draw_sets_ = std::move(shadow_draw_sets);
    instance_count_ = b.count;
    tree_count_ = b.tree_count;
    template_first_instance_ = b.template_first_instance;
    readback_ready_.assign(frames_, false);
    shadow_readback_views_.assign(frames_, 0);
    shadow_view_casters_ = {};
    // Los buffers de comandos son nuevos (sin escribir: basura): no se dibuja
    // con ellos hasta que recordCull los rellene en ese frame.
    ++draw_generation_;
    stats_ = FoliageStats{};
    stats_.instances = b.count;
    stats_.memory_bytes = static_cast<std::uint64_t>(b.count) * sizeof(FoliageInstance) + b.visible_bytes * frames_;
    cpu_instances_ = keep_cpu_copy_ ? std::move(b.cpu) : nullptr;
    ++instances_revision_;
    if (instance_count_ > 0) writeSets();
    return true;
}

void FoliagePass::setInstances(const std::vector<FoliageInstance>& input_all) {
    if (device_ == nullptr) return;
    // Lo que se estuviera subiendo en segundo plano queda viejo.
    pending_.reset();
    // GPU sin firstInstance en los comandos indirectos (algunos moviles): las
    // listas de cada especie empiezan en otro sitio del buffer y no se pueden
    // dibujar asi. Sin arboles instanciados (mejor que un render roto).
    static const std::vector<FoliageInstance> kNone;
    const std::vector<FoliageInstance>& input = device_->drawIndirectFirstInstanceSupported() ? input_all : kNone;
    // Sin waitIdle: buffers nuevos (su copia si se espera, submitOneTime) y
    // los de antes se retiran unos frames.
    std::shared_ptr<GpuTicket> ticket;
    std::shared_ptr<InstanceBuffers> buffers =
        buildInstances(*device_, frames_, shadowViewsSupported(), input, nullptr, keep_cpu_copy_, false, ticket);
    if (!adoptInstances(buffers)) {
        // Pool lleno de juegos retirados (muchos cambios seguidos): solo
        // entonces se espera a la GPU para soltarlos.
        device_->waitIdle();
        retired_instances_.clear();
        adoptInstances(buffers);
    }
}

void FoliagePass::setInstancesAsync(std::shared_ptr<const std::vector<FoliageInstance>> instances) {
    if (device_ == nullptr) return;
    if (!instances) instances = std::make_shared<const std::vector<FoliageInstance>>();
    if (!device_->drawIndirectFirstInstanceSupported()) instances = std::make_shared<const std::vector<FoliageInstance>>();
    // Las texturas de los arboles a la vez que se suben las primeras instancias.
    if (!instances->empty() && !(pending_species_ && pending_species_->textures)) requestTextures();
    // La nueva sustituye a la que se estuviera subiendo (su resultado se
    // descarta; sus buffers viven en su ticket hasta que la GPU termina).
    auto pending = std::make_shared<PendingInstances>();
    pending_ = pending;
    const VulkanDevice* device = device_;
    const std::uint32_t frames = frames_;
    const bool keep_cpu = keep_cpu_copy_;
    const bool shadow_views = shadowViewsSupported();
    device_->runTask([device, frames, keep_cpu, shadow_views, pending, instances = std::move(instances)]() {
        try {
            std::shared_ptr<GpuTicket> ticket;
            std::shared_ptr<InstanceBuffers> buffers =
                buildInstances(*device, frames, shadow_views, *instances, instances, keep_cpu, true, ticket);
            pending->buffers = std::move(buffers);
            pending->ticket = std::move(ticket);
            pending->state.store(1, std::memory_order_release);
        } catch (const std::exception& e) {
            std::cerr << "[Vegetacion] No se pudieron subir las instancias: " << e.what() << "\n";
            pending->state.store(2, std::memory_order_release);
        }
    });
}

bool FoliagePass::pollAsync() {
    for (RetiredInstances& r : retired_instances_) {
        if (r.frames > 0) --r.frames;
    }
    std::erase_if(retired_instances_, [](const RetiredInstances& r) { return r.frames == 0; });
    for (RetiredMeshes& r : retired_meshes_) {
        if (r.frames > 0) --r.frames;
    }
    std::erase_if(retired_meshes_, [](const RetiredMeshes& r) { return r.frames == 0; });
    // Especies construidas en segundo plano: se cambian ahora (sin esperar a la GPU).
    bool species_changed = false;
    if (pending_species_) {
        const int state = pending_species_->state.load(std::memory_order_acquire);
        if (state == 1 && pending_species_->result) {
            if (adoptSpeciesMeshes(*pending_species_->result)) {
                pending_species_.reset();
                species_changed = true;
            }  // si no, sin sets ahora: el frame siguiente
        } else if (state != 0) {
            // Si no se pudieron leer las hojas escaneadas, quedan los clasicos.
            std::vector<asset::TreeSpecies> wanted = std::move(pending_species_->species);
            const bool scanned = pending_species_->textures && wanted[0].look == asset::TreeLook::Realistic;
            pending_species_.reset();
            if (scanned && realistic_available_) {
                realistic_available_ = false;
                setSpecies(wanted);
            } else {
                species_ = std::move(wanted);  // (no se reintenta cada frame)
            }
        }
    }
    // Texturas de los arboles hechas en otro hilo: se ponen y entra el juego
    // de instancias que las esperaba.
    if (pending_textures_ && !(pending_species_ && pending_species_->textures)) {
        const int state = pending_textures_->state.load(std::memory_order_acquire);
        if (state == 1 && pending_textures_->result) {
            if (albedo_layers_ == 0) adoptTextures(*pending_textures_->result);
            pending_textures_.reset();
        } else if (state != 0) {
            // Sin texturas no se dibujan arboles (y no se reintenta cada frame).
            pending_textures_.reset();
            textures_failed_ = true;
            waiting_instances_.reset();
        }
    }
    if (waiting_instances_ && albedo_layers_ > 0 && !(pending_species_ && pending_species_->textures)) {
        const std::shared_ptr<InstanceBuffers> waiting = waiting_instances_;
        if (adoptInstances(waiting)) {
            species_changed = true;
        } else {
            waiting_instances_ = waiting;  // sin sets ahora: el frame siguiente
        }
    }
    if (!pending_) return species_changed;
    const int state = pending_->state.load(std::memory_order_acquire);
    if (state == 0) return species_changed;
    if (state == 2 || !pending_->buffers) {
        pending_.reset();
        return species_changed;
    }
    if (pending_->ticket && !pending_->ticket->done()) return species_changed;
    if (!adoptInstances(pending_->buffers)) return species_changed;  // sin sets ahora: el frame siguiente
    pending_.reset();
    return true;
}

bool FoliagePass::allocateSets(std::vector<vk::raii::DescriptorSet>& cull_sets,
                               std::vector<vk::raii::DescriptorSet>& draw_sets,
                               std::vector<vk::raii::DescriptorSet>& shadow_cull_sets,
                               std::vector<vk::raii::DescriptorSet>& shadow_draw_sets) {
    const vk::raii::Device& device = device_->handle();
    std::vector<vk::DescriptorSetLayout> cull_layouts(frames_, *cull_set_layout_);
    std::vector<vk::DescriptorSetLayout> draw_layouts(frames_, *draw_set_layout_);
    try {
        vk::DescriptorSetAllocateInfo cull_info{};
        cull_info.descriptorPool = *pool_;
        cull_info.setSetLayouts(cull_layouts);
        cull_sets = vk::raii::DescriptorSets(device, cull_info);
        vk::DescriptorSetAllocateInfo draw_info{};
        draw_info.descriptorPool = *pool_;
        draw_info.setSetLayouts(draw_layouts);
        draw_sets = vk::raii::DescriptorSets(device, draw_info);
        if (shadowViewsSupported()) {
            std::vector<vk::DescriptorSetLayout> shadow_layouts(frames_, *shadow_cull_set_layout_);
            vk::DescriptorSetAllocateInfo shadow_info{};
            shadow_info.descriptorPool = *pool_;
            shadow_info.setSetLayouts(shadow_layouts);
            shadow_cull_sets = vk::raii::DescriptorSets(device, shadow_info);
            shadow_draw_sets = vk::raii::DescriptorSets(device, draw_info);
        }
    } catch (const std::exception&) {
        cull_sets.clear();
        draw_sets.clear();
        shadow_cull_sets.clear();
        shadow_draw_sets.clear();
        return false;
    }
    return true;
}

void FoliagePass::writeSets() {
    const vk::raii::Device& device = device_->handle();
    for (std::uint32_t f = 0; f < frames_ && f < cull_sets_.size() && f < draw_sets_.size(); ++f) {
        const vk::DescriptorBufferInfo instances{*instances_.handle(), 0, VK_WHOLE_SIZE};
        const vk::DescriptorBufferInfo visible{*visible_[f].handle(), 0, VK_WHOLE_SIZE};
        const vk::DescriptorBufferInfo commands{*commands_[f].handle(), 0, VK_WHOLE_SIZE};
        const vk::DescriptorBufferInfo bounds{*bounds_.handle(), 0, VK_WHOLE_SIZE};
        const vk::DescriptorImageInfo albedo{*texture_sampler_, *albedo_array_->view, vk::ImageLayout::eShaderReadOnlyOptimal};
        const vk::DescriptorImageInfo normal{*texture_sampler_, *normal_array_->view, vk::ImageLayout::eShaderReadOnlyOptimal};
        std::array<vk::WriteDescriptorSet, 8> writes{};
        const auto write = [&](vk::WriteDescriptorSet& w, const vk::raii::DescriptorSet& set, std::uint32_t binding,
                               const vk::DescriptorBufferInfo& info) {
            w.dstSet = *set;
            w.dstBinding = binding;
            w.descriptorType = vk::DescriptorType::eStorageBuffer;
            w.setBufferInfo(info);
        };
        write(writes[0], cull_sets_[f], 0, instances);
        write(writes[1], cull_sets_[f], 1, visible);
        write(writes[2], cull_sets_[f], 2, commands);
        write(writes[3], draw_sets_[f], 0, instances);
        write(writes[4], draw_sets_[f], 1, visible);
        write(writes[5], cull_sets_[f], 3, bounds);
        writes[6].dstSet = *draw_sets_[f];
        writes[6].dstBinding = 2;
        writes[6].descriptorType = vk::DescriptorType::eCombinedImageSampler;
        writes[6].setImageInfo(albedo);
        writes[7].dstSet = *draw_sets_[f];
        writes[7].dstBinding = 3;
        writes[7].descriptorType = vk::DescriptorType::eCombinedImageSampler;
        writes[7].setImageInfo(normal);
        device.updateDescriptorSets(writes, nullptr);
        if (f >= shadow_cull_sets_.size() || f >= shadow_draw_sets_.size() || f >= shadow_visible_.size()) continue;
        const vk::DescriptorBufferInfo shadow_visible{*shadow_visible_[f].handle(), 0, VK_WHOLE_SIZE};
        const vk::DescriptorBufferInfo shadow_commands{*shadow_commands_[f].handle(), 0, VK_WHOLE_SIZE};
        const vk::DescriptorBufferInfo shadow_views{*shadow_views_[f].handle(), 0, VK_WHOLE_SIZE};
        std::array<vk::WriteDescriptorSet, 9> shadow_writes{};
        write(shadow_writes[0], shadow_cull_sets_[f], 0, instances);
        write(shadow_writes[1], shadow_cull_sets_[f], 1, shadow_visible);
        write(shadow_writes[2], shadow_cull_sets_[f], 2, shadow_commands);
        write(shadow_writes[3], shadow_cull_sets_[f], 3, bounds);
        write(shadow_writes[4], shadow_cull_sets_[f], 4, shadow_views);
        write(shadow_writes[5], shadow_draw_sets_[f], 0, instances);
        write(shadow_writes[6], shadow_draw_sets_[f], 1, shadow_visible);
        shadow_writes[7] = writes[6];
        shadow_writes[7].dstSet = *shadow_draw_sets_[f];
        shadow_writes[8] = writes[7];
        shadow_writes[8].dstSet = *shadow_draw_sets_[f];
        device.updateDescriptorSets(shadow_writes, nullptr);
    }
}

// -----------------------------------------------------------------------------
// Por frame
// -----------------------------------------------------------------------------

void FoliagePass::setSun(const core::Vec3& to_sun) {
    const float len = core::length(to_sun);
    to_sun_ = len > 1e-6f ? to_sun * (1.0f / len) : core::Vec3{0.0f, 1.0f, 0.0f};
}

void FoliagePass::recordCull(const vk::raii::CommandBuffer& cmd, std::uint32_t frame, const core::Vec3& camera_position,
                             const core::Mat4& view_projection, float delta_seconds, bool update_stats) {
    using Stage = vk::PipelineStageFlagBits2;
    using Access = vk::AccessFlagBits2;
    last_delta_ = std::clamp(delta_seconds, 0.0f, 0.25f);
    time_ += last_delta_;
    if (instance_count_ == 0 || frame >= commands_.size()) return;

    // Lo que conto la GPU la ultima vez que uso este frame (ya termino).
    if (update_stats && readback_ready_[frame]) {
        const auto* done = static_cast<const DrawCommand*>(readback_[frame].mapped());
        stats_.visible[0] = stats_.visible[1] = stats_.visible[2] = 0;
        stats_.shadow_casters = 0;
        stats_.triangles = 0;
        for (std::uint32_t t = 0; t < kTrees; ++t) {
            for (std::uint32_t l = 0; l < kLevels; ++l) {
                const std::uint32_t n = done[t * kLists + l].instance_count;
                stats_.visible[l <= kNearLevel ? 0 : l - kNearLevel] += n;
                const bool impostor = l == kLevels - 1 && ((impostor_stats_[frame] >> t) & 1u) != 0;
                stats_.triangles += static_cast<std::uint64_t>(n) * (impostor ? 2u : triangles_[t * kLevels + l]);
            }
            stats_.shadow_casters += done[t * kLists + kLevels].instance_count + done[t * kLists + kLevels + 1].instance_count;
        }
        if (shadowViewsSupported()) {
            stats_.shadow_casters = *std::max_element(shadow_view_casters_.begin(), shadow_view_casters_.begin() + kSkyShadowView);
        }
    }

    // Los que en el ultimo nivel van con su impostor (los que falten por hornear, con su
    // malla). En la vista de alambre, todos con la suya.
    std::uint64_t impostors = 0;
    if (impostors_on_ && realistic_ && !wireframe_ && frame < draw_sets_.size()) {
        std::uint64_t used = 0;
        for (std::uint32_t t = 0; t < kTrees; ++t) {
            if (tree_count_[t] != 0) used |= std::uint64_t{1} << t;
        }
        impostors = impostors_.update(cmd, vertices_, indices_, draw_sets_[frame], used, update_stats) & used;
    }
    impostor_trees_[frame] = impostors;
    if (update_stats) impostor_stats_[frame] = impostors;

    // Comandos con 0 instancias (el computo las cuenta).
    std::array<DrawCommand, kTrees * kLists> commands{};
    for (std::uint32_t t = 0; t < kTrees; ++t) {
        for (std::uint32_t l = 0; l < kLists; ++l) {
            // Primero, su nivel; luego: sombras (nivel medio) y sombras cercanas (nivel cercano).
            const Mesh& mesh = meshes_[t * kLevels + (l < kLevels ? l : (l == kLevels ? kNearLevel + 1 : kNearLevel))];
            DrawCommand& c = commands[t * kLists + l];
            c.index_count = mesh.index_count;
            c.first_index = mesh.first_index;
            c.vertex_offset = mesh.vertex_offset;
            c.first_instance = template_first_instance_[t * kLists + l];
            if (l == kLevels - 1 && ((impostors >> t) & 1u) != 0) {
                c.index_count = 6;
                c.first_index = quad_first_index_;
                c.vertex_offset = 0;
            }
        }
    }
    memoryBarrier(cmd, Stage::eDrawIndirect | Stage::eVertexShader | Stage::eTransfer,
                  Access::eIndirectCommandRead | Access::eShaderRead | Access::eTransferRead, Stage::eTransfer,
                  Access::eTransferWrite);
    cmd.updateBuffer<DrawCommand>(*commands_[frame].handle(), 0, commands);
    memoryBarrier(cmd, Stage::eTransfer, Access::eTransferWrite, Stage::eComputeShader, Access::eShaderRead | Access::eShaderWrite);

    CullPush push{};
    push.view_projection = view_projection;
    push.camera = core::Vec4{camera_position.x, camera_position.y, camera_position.z,
                             draw_limit_ > 0.0f ? std::min(settings_.max_distance, draw_limit_) : settings_.max_distance};
    float lod1 = settings_.lod1_distance * lod_scale_;
    float lod2 = std::max(settings_.lod2_distance * lod_scale_, lod1);
    if (realistic_) {
        // Sus mallas se cambian por lo que mide una ramita en pantalla: las distancias
        // del componente las mueven, sin que lleguen a verse las tarjetas (muy cortas)
        // ni se gaste en hojas de medio pixel (muy largas).
        // (A 240 lineas, el pipeline PSX, una hoja no llega al pixel ni al lado.)
        const float k = std::clamp(lod_scale_, psx_ ? 0.2f : 0.5f, 1.6f);
        lod1 = std::clamp(settings_.lod1_distance * 2.0f, 50.0f, 90.0f) * k;
        lod2 = std::clamp(settings_.lod2_distance * 1.8f, 130.0f, 220.0f) * k;
    }
    // (Con listas por mapa, recordShadowCull se ocupa de las sombras.)
    push.lod = core::Vec4{lod1, lod2, settings_.shadow_distance,
                          settings_.cast_shadows && !shadowViewsSupported() ? 1.0f : 0.0f};
    push.counts[0] = instance_count_;
    // Sombras cercanas con la malla de detalle solo en Alto/Ultra (cuesta
    // los triangulos del nivel 0 en el mapa de sombras).
    const bool near_shadows = tier_ == HardwareTier::High || tier_ == HardwareTier::Ultra;
    const float near_shadow = near_shadows ? std::min(kNearShadowDistance, settings_.shadow_distance) : 0.0f;
    std::memcpy(&push.counts[1], &near_shadow, sizeof(float));
    // Las mallas de cerca y el cambio fundido entre niveles: solo los realistas.
    const float hero = realistic_ && tier_ != HardwareTier::Low
                           ? std::min(kHeroDistance * std::clamp(lod_scale_, psx_ ? 0.2f : 0.6f, 1.6f), lod1 * 0.5f)
                           : 0.0f;
    std::memcpy(&push.counts[2], &hero, sizeof(float));
    const float band = realistic_ ? kLevelBand : 0.0f;
    std::memcpy(&push.counts[3], &band, sizeof(float));
    push.offset = core::Vec4{origin_offset_.x, origin_offset_.y, origin_offset_.z, 0.0f};
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *cull_pipeline_);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *cull_layout_, 0, *cull_sets_[frame], nullptr);
    cmd.pushConstants<CullPush>(*cull_layout_, vk::ShaderStageFlagBits::eCompute, 0, push);
    const std::uint32_t group = compat::lite() ? 128u : 256u;  // foliage_cull.comp
    cmd.dispatch((instance_count_ + group - 1) / group, 1, 1);

    memoryBarrier(cmd, Stage::eComputeShader, Access::eShaderWrite, Stage::eDrawIndirect | Stage::eVertexShader | Stage::eTransfer,
                  Access::eIndirectCommandRead | Access::eShaderRead | Access::eTransferRead);
    // Copia para las estadisticas (se lee la proxima vez que toque este frame).
    // No en las vistas aisladas: la sonda recorta antes que la pantalla en el
    // mismo hueco y esta leeria lo que vio la cara del cubo.
    if (update_stats) {
        const vk::BufferCopy region{0, 0, sizeof(DrawCommand) * kTrees * kLists};
        cmd.copyBuffer(*commands_[frame].handle(), *readback_[frame].handle(), region);
        memoryBarrier(cmd, Stage::eTransfer, Access::eTransferWrite, Stage::eHost, Access::eHostRead);
        readback_ready_[frame] = true;
    }
    if (frame < culled_generation_.size()) culled_generation_[frame] = draw_generation_;
}

void FoliagePass::recordShadowCull(const vk::raii::CommandBuffer& cmd, std::uint32_t frame,
                                   const core::Vec3& camera_position, const std::array<ShadowView, kShadowViews>& views,
                                   bool update_stats) {
    using Stage = vk::PipelineStageFlagBits2;
    using Access = vk::AccessFlagBits2;
    if (frame < shadow_culled_.size()) shadow_culled_[frame] = ShadowCulled{};
    if (!shadowViewsSupported() || instance_count_ == 0 || !settings_.cast_shadows || frame >= shadow_commands_.size() ||
        frame >= shadow_cull_sets_.size()) {
        shadow_view_casters_ = {};
        return;
    }
    // Lo que conto la GPU la ultima vez que uso este frame (ya termino).
    if (update_stats && shadow_readback_views_[frame] != 0) {
        const auto* done = static_cast<const ShadowCommands*>(shadow_readback_[frame].mapped());
        for (std::uint32_t v = 0; v < kShadowViews; ++v) {
            if ((shadow_readback_views_[frame] & (1u << v)) == 0) continue;
            std::uint32_t casters = 0;
            for (std::uint32_t t = 0; t < kTrees; ++t) {
                const std::uint32_t pair = v * kTrees + t;
                casters += done->commands[pair * 2].instance_count + done->commands[pair * 2 + 1].instance_count;
            }
            shadow_view_casters_[v] = casters;
        }
        shadow_readback_views_[frame] = 0;
    }

    std::array<GpuShadowView, kShadowViews> gpu{};
    std::uint32_t count = 0;
    std::uint32_t mask = 0;
    ShadowCommands commands{};
    std::array<std::uint32_t, kTrees>& capacity = commands.capacity;
    std::uint32_t total = 0;
    std::uint64_t crowns_used = 0;
    for (std::uint32_t t = 0; t < kTrees; ++t) {
        capacity[t] = shadowCapacity(tree_count_[t]);
        total += capacity[t];
        if (tree_count_[t] != 0) crowns_used |= std::uint64_t{1} << crownOf(t);
    }
    std::array<std::uint64_t, kShadowViews> silhouettes{};
    bool any_silhouette = false;
    for (std::uint32_t v = 0; v < kShadowViews; ++v) {
        const ShadowView& view = views[v];
        std::uint32_t offset = v * total;
        for (std::uint32_t t = 0; t < kTrees; ++t) {
            const std::uint32_t pair = v * kTrees + t;
            const bool silhouette = view.silhouettes && tree_count_[t] != 0 && silhouettes_.has(crownOf(t));
            if (silhouette) {
                silhouettes[v] |= std::uint64_t{1} << t;
                any_silhouette = true;
                DrawCommand& c = commands.silhouettes[pair];
                c.index_count = 6;
                c.first_index = quad_first_index_;
                c.first_instance = offset + capacity[t];
            }
            for (std::uint32_t mesh = 0; mesh < 2; ++mesh) {
                // (Los de la vista empiezan en kNearLevel. Un arbol realista a unos
                // pasos la hace con sus ramitas: en el suelo se ven los claros.)
                const std::uint32_t wanted = mesh == 0 ? view.mesh_level : view.trunk_level;
                const std::uint32_t level = realistic_ && mesh == 0 && wanted == 0 ? 1u : std::min(wanted + kNearLevel, kLevels - 1);
                const Mesh& m = meshes_[t * kLevels + level];
                DrawCommand& c = commands.commands[pair * 2 + mesh];
                c.index_count = mesh == 0 || !silhouette ? m.index_count : view.trunks ? m.bark_count : 0u;
                c.first_index = m.first_index;
                c.vertex_offset = m.vertex_offset;
                // La segunda lista crece desde el final del sitio hacia atras.
                c.first_instance = offset + (mesh == 0 ? 0u : capacity[t]);
            }
            offset += capacity[t];
        }
        if (!view.due) continue;
        const core::Mat4& m = view.light_view_projection;
        const auto row = [&m](int r) { return core::length(core::Vec3{m.m[0][r], m.m[1][r], m.m[2][r]}); };
        GpuShadowView& g = gpu[count++];
        g.light = m;
        g.volume = core::Vec4{view.sun.center.x, view.sun.center.y, view.sun.center.z, view.sun.radius};
        g.to_sun = core::Vec4{view.sun.to_sun.x, view.sun.to_sun.y, view.sun.to_sun.z, view.sun.rise()};
        g.limits = core::Vec4{view.max_distance, view.mesh_distance, view.min_radius, static_cast<float>(v)};
        g.rows = core::Vec4{row(0), row(1), row(2), 0.0f};
        for (int p = 0; p < 6; ++p) g.planes[p] = view.slice != nullptr ? view.slice->plane(p) : core::Vec4{};
        g.sweep = core::Vec4{view.light_travel.x, view.light_travel.y, view.light_travel.z, view.slice_pad};
        g.fall = core::Vec4{view.slice_lowest, view.slice != nullptr ? 1.0f : 0.0f,
                            std::max(-view.light_travel.y, 0.02f), 0.0f};
        mask |= 1u << v;
    }
    if (count == 0) return;
    if (any_silhouette) {
        std::array<FoliageSilhouettes::Mesh, kTrees> detail{};
        for (std::uint32_t t = 0; t < kTrees; ++t) {
            const Mesh& m = meshes_[t * kLevels + kNearLevel];
            detail[crownOf(t)] = {m.first_index, m.index_count, m.vertex_offset};
        }
        silhouettes_.update(cmd, to_sun_, species_revision_, vertices_, indices_, detail, crowns_used, shadow_draw_sets_[frame]);
    }

    memoryBarrier(cmd, Stage::eDrawIndirect | Stage::eVertexShader | Stage::eTransfer | Stage::eComputeShader,
                  Access::eIndirectCommandRead | Access::eShaderRead | Access::eTransferRead, Stage::eTransfer,
                  Access::eTransferWrite);
    cmd.updateBuffer<ShadowCommands>(*shadow_commands_[frame].handle(), 0, commands);
    cmd.updateBuffer<GpuShadowView>(*shadow_views_[frame].handle(), 0, gpu);
    memoryBarrier(cmd, Stage::eTransfer, Access::eTransferWrite, Stage::eComputeShader,
                  Access::eShaderRead | Access::eShaderWrite);

    ShadowCullPush push{};
    push.camera = core::Vec4{camera_position.x, camera_position.y, camera_position.z, 0.0f};
    push.offset = core::Vec4{origin_offset_.x, origin_offset_.y, origin_offset_.z, 0.0f};
    push.counts[0] = instance_count_;
    push.counts[1] = count;
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *shadow_cull_pipeline_);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *shadow_cull_layout_, 0, *shadow_cull_sets_[frame], nullptr);
    cmd.pushConstants<ShadowCullPush>(*shadow_cull_layout_, vk::ShaderStageFlagBits::eCompute, 0, push);
    cmd.dispatch((instance_count_ + 255u) / 256u, 1, 1);  // local_size_x de foliage_shadow_cull.comp

    memoryBarrier(cmd, Stage::eComputeShader, Access::eShaderWrite,
                  Stage::eDrawIndirect | Stage::eVertexShader | Stage::eTransfer,
                  Access::eIndirectCommandRead | Access::eShaderRead | Access::eTransferRead);
    if (update_stats) {
        const vk::BufferCopy region{0, 0, sizeof(ShadowCommands)};
        cmd.copyBuffer(*shadow_commands_[frame].handle(), *shadow_readback_[frame].handle(), region);
        memoryBarrier(cmd, Stage::eTransfer, Access::eTransferWrite, Stage::eHost, Access::eHostRead);
        shadow_readback_views_[frame] = mask;
    }
    shadow_culled_[frame] = ShadowCulled{draw_generation_, mask, silhouettes};
}

std::uint32_t FoliagePass::cascadeShadowCasters(std::uint32_t cascade) const {
    if (!shadowViewsSupported()) return stats_.shadow_casters;
    return cascade < kFarShadowView ? shadow_view_casters_[cascade] : 0;
}

void FoliagePass::draw(const vk::raii::CommandBuffer& cmd, std::uint32_t frame, bool shadow, std::uint64_t impostors) const {
    cmd.bindVertexBuffers(0, *vertices_.handle(), {0});
    cmd.bindIndexBuffer(*indices_.handle(), 0, vk::IndexType::eUint32);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *draw_layout_, 1, *draw_sets_[frame], nullptr);
    // Varios comandos por llamada donde se puede (muchos moviles no: uno a uno).
    const bool several = device_->indirectCountSupported();
    const auto lists = [&](std::uint32_t tree, std::uint32_t first, std::uint32_t count) {
        const vk::DeviceSize at = static_cast<vk::DeviceSize>(tree * kLists + first) * sizeof(DrawCommand);
        if (several) {
            cmd.drawIndexedIndirect(*commands_[frame].handle(), at, count, sizeof(DrawCommand));
            return;
        }
        for (std::uint32_t i = 0; i < count; ++i) {
            cmd.drawIndexedIndirect(*commands_[frame].handle(), at + i * sizeof(DrawCommand), 1, sizeof(DrawCommand));
        }
    };
    // Los de cerca (solo los tienen los realistas), antes: son los que tapan.
    if (!shadow) {
        for (std::uint32_t t = 0; t < kTrees && realistic_; ++t) {
            if (tree_count_[t] != 0) lists(t, 0, kNearLevel);
        }
    }
    for (std::uint32_t t = 0; t < kTrees; ++t) {
        if (tree_count_[t] == 0) continue;
        if (shadow) {
            // Nivel medio y, de cerca (Alto/Ultra; si no, con 0 instancias), el de detalle.
            lists(t, kLevels, 2);
        } else {
            lists(t, kNearLevel, kLevels - kNearLevel - (((impostors >> t) & 1u) != 0 ? 1u : 0u));
        }
    }
}

void FoliagePass::recordGBuffer(const vk::raii::CommandBuffer& cmd, std::uint32_t frame,
                                const vk::raii::DescriptorSet& frame_set) const {
    if (instance_count_ == 0 || frame >= draw_sets_.size() || !commandsCurrent(frame)) return;
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics,
                     wireframe_ && *gbuffer_wire_pipeline_ ? *gbuffer_wire_pipeline_
                     : psx_ && *psx_pipeline_              ? *psx_pipeline_
                                                           : *gbuffer_pipeline_);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *draw_layout_, 0, *frame_set, nullptr);
    DrawPush push{};
    push.params = core::Vec4{time_, 0.0f, settings_.wind, last_delta_};
    // Alfa con ruido en el borde de las hojas (el TAA lo funde): no en Bajo.
    const float hashed_alpha = tier_ == HardwareTier::Low ? 0.0f : 1.0f;
    push.offset = core::Vec4{origin_offset_.x, origin_offset_.y, origin_offset_.z, hashed_alpha};
    const float reach = shadow_reach_ > 0.0f ? shadow_reach_ : settings_.shadow_distance;
    push.sun = core::Vec4{to_sun_.x, to_sun_.y, to_sun_.z, settings_.cast_shadows ? reach : 0.0f};
    push.look = core::Vec4{realistic_ ? 1.0f : 0.0f, static_cast<float>(silhouettes_.yaws()), 0.0f, 0.0f};
    cmd.pushConstants<DrawPush>(*draw_layout_, kDrawPushStages, 0, push);
    const std::uint64_t impostors = impostor_trees_[frame];
    draw(cmd, frame, false, impostors);
    if (impostors == 0) return;
    // Los lejanos, al final: lo que tapan los de delante no pasa por su shader.
    impostors_.bind(cmd, frame_set, draw_sets_[frame], &push, psx_);
    for (std::uint32_t t = 0; t < kTrees; ++t) {
        if (((impostors >> t) & 1u) == 0) continue;
        cmd.drawIndexedIndirect(*commands_[frame].handle(),
                                static_cast<vk::DeviceSize>(t * kLists + kLevels - 1) * sizeof(DrawCommand), 1, sizeof(DrawCommand));
    }
}

void FoliagePass::recordShadow(const vk::raii::CommandBuffer& cmd, std::uint32_t frame,
                               const vk::raii::DescriptorSet& frame_set, const core::Mat4& light_view_projection,
                               int view) const {
    if (instance_count_ == 0 || !settings_.cast_shadows || frame >= draw_sets_.size() || !commandsCurrent(frame)) {
        return;
    }
    // Con listas por mapa, solo valen las recortadas en este frame.
    const bool listed = shadowViewsSupported();
    if (listed && !shadowViewCurrent(frame, view)) return;
    DrawPush push{};
    push.light_view_projection = light_view_projection;
    push.params = core::Vec4{time_, 1.0f, settings_.wind, 0.0f};
    if (listed && view >= static_cast<int>(kFarShadowView)) {
        // Los mapas que no se redibujan cada frame, con el arbol quieto; y con
        // las hojas recortadas segun lo que mide un texel (foliage_shadow.frag).
        push.params.z = 0.0f;
        push.params.w = 1.0f;
    }
    push.offset = core::Vec4{origin_offset_.x, origin_offset_.y, origin_offset_.z, 0.0f};
    push.sun = core::Vec4{to_sun_.x, to_sun_.y, to_sun_.z, settings_.shadow_distance};
    push.look = core::Vec4{realistic_ ? 1.0f : 0.0f, static_cast<float>(silhouettes_.yaws()), 0.0f, 0.0f};
    const auto bind = [&](const vk::raii::Pipeline& pipeline) {
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *pipeline);
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *draw_layout_, 0, *frame_set, nullptr);
        if (listed) {
            cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *draw_layout_, 1, *shadow_draw_sets_[frame], nullptr);
        }
        cmd.pushConstants<DrawPush>(*draw_layout_, kDrawPushStages, 0, push);
    };
    if (!listed) {
        bind(shadow_pipeline_);
        draw(cmd, frame, true);
        return;
    }
    cmd.bindVertexBuffers(0, *vertices_.handle(), {0});
    cmd.bindIndexBuffer(*indices_.handle(), 0, vk::IndexType::eUint32);
    const auto map = static_cast<std::uint32_t>(view);
    const auto draw_list = [&](vk::DeviceSize command) {
        cmd.drawIndexedIndirect(*shadow_commands_[frame].handle(), command, 1, sizeof(DrawCommand));
    };
    // Primero lo que no recorta con textura y lo que tapa mas con menos (la
    // tarjeta grafica descarta por bloques lo que queda detras): los troncos y las
    // siluetas. Al final, las copas que van con sus hojas.
    const auto silhouette = [silhouettes = shadow_culled_[frame].silhouettes[map]](std::uint32_t t) {
        return ((silhouettes >> t) & 1u) != 0;
    };
    if (shadow_culled_[frame].silhouettes[map] != 0) {
        bind(trunk_shadow_pipeline_);
        for (std::uint32_t t = 0; t < kTrees; ++t) {
            if (tree_count_[t] != 0 && silhouette(t)) draw_list(shadowCommandOffset(map, t, 1));
        }
        silhouettes_.bind(cmd, shadow_draw_sets_[frame], &push);
        for (std::uint32_t t = 0; t < kTrees; ++t) {
            if (tree_count_[t] != 0 && silhouette(t)) draw_list(silhouetteCommandOffset(map, t));
        }
    }
    bind(shadow_pipeline_);
    for (std::uint32_t t = 0; t < kTrees; ++t) {
        if (tree_count_[t] == 0) continue;
        draw_list(shadowCommandOffset(map, t, 0));
        if (!silhouette(t)) draw_list(shadowCommandOffset(map, t, 1));
    }
}

}  // namespace cramion::gfx
