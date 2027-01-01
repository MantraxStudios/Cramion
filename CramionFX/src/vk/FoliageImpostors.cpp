#include "CramionFX/vk/FoliageImpostors.h"
#include "CramionFX/vk/PipelineBatch.h"

#include "CramionFX/vk/VulkanCompat.h"
#include "CramionFX/vk/VulkanDevice.h"
#include "CramionFX/vk/VulkanShader.h"

#include <algorithm>
#include <cmath>
#include <iostream>

namespace cramion::gfx {

using core::Vec3;
using core::Vec4;

namespace {

using Stage = vk::PipelineStageFlagBits2;
using Access = vk::AccessFlagBits2;
using Layout = vk::ImageLayout;

constexpr float kTwoPi = 6.2831853f;

// Filas del atlas por frame: cada una dibuja el arbol doce veces (150 000 triangulos).
constexpr std::uint32_t kRowsPerFrame = 2;
// Lo que usa el frame que se esta grabando se retira despues de tantas llamadas a update
// (con dos ojos de VR hay dos por frame).
constexpr std::uint32_t kUpdatesToLeave = 4;

constexpr std::uint32_t kRowWidth = FoliageImpostors::kTileWidth * FoliageImpostors::kYaws;
constexpr std::uint32_t kRowHeight = FoliageImpostors::kTileHeight;
constexpr vk::Extent2D kOvenSize{kRowWidth * FoliageImpostors::kSamples, kRowHeight * FoliageImpostors::kSamples};

// Lo que escribe foliage_impostor_pack.comp: dos niveles mas que el atlas (para rellenar).
constexpr std::uint32_t kPackLevels = FoliageImpostors::kMips + 2;
constexpr std::uint32_t kTexelBytes = 48;
constexpr std::uint32_t rowTexels() {
    std::uint32_t count = 0;
    for (std::uint32_t l = 0; l < kPackLevels; ++l) count += (kRowWidth >> l) * (kRowHeight >> l);
    return count;
}
constexpr std::uint32_t blocksBefore(std::uint32_t level) {
    std::uint32_t count = 0;
    for (std::uint32_t l = 0; l < level; ++l) count += (kRowWidth >> (l + 2)) * (kRowHeight >> (l + 2));
    return count;
}
constexpr std::uint32_t kRowBlocks = blocksBefore(FoliageImpostors::kMips);  // de una textura
constexpr std::uint32_t kBlockBytes = 16;
static_assert((kRowHeight >> (FoliageImpostors::kMips - 1)) % 4 == 0 && (FoliageImpostors::kTileWidth >> (FoliageImpostors::kMips - 1)) % 4 == 0,
              "cada vista, bloques enteros en todos los niveles");

constexpr std::array<vk::Format, 4> kAtlasFormats = {vk::Format::eBc7UnormBlock, vk::Format::eBc5UnormBlock,
                                                     vk::Format::eBc5UnormBlock, vk::Format::eBc5UnormBlock};
constexpr std::array<vk::Format, 4> kOvenFormats = {vk::Format::eR8G8B8A8Srgb, vk::Format::eR8G8B8A8Unorm,
                                                    vk::Format::eR8G8Unorm, vk::Format::eD32Sfloat};

// foliage_impostor_bake.vert.
struct BakePush {
    Vec4 right;
    Vec4 up;
    Vec4 toward;
    Vec4 center;
};
// foliage_impostor_pack.comp.
struct PackPush {
    std::uint32_t mode[4] = {0, 0, 0, 0};
    Vec4 row;
};
// ImpostorTree (foliage_impostor_common.glsl).
struct GpuTree {
    Vec4 center;
    Vec4 size;
};

vk::ImageMemoryBarrier2 change(vk::Image image, vk::ImageSubresourceRange range, vk::PipelineStageFlags2 from, vk::AccessFlags2 wrote,
                               Layout before, vk::PipelineStageFlags2 to, vk::AccessFlags2 reads, Layout after) {
    vk::ImageMemoryBarrier2 b{};
    b.srcStageMask = from;
    b.srcAccessMask = wrote;
    b.dstStageMask = to;
    b.dstAccessMask = reads;
    b.oldLayout = before;
    b.newLayout = after;
    b.image = image;
    b.subresourceRange = range;
    return b;
}

void buffersReady(const vk::raii::CommandBuffer& cmd, vk::PipelineStageFlags2 from, vk::AccessFlags2 wrote, vk::PipelineStageFlags2 to,
                  vk::AccessFlags2 reads) {
    vk::MemoryBarrier2 b{};
    b.srcStageMask = from;
    b.srcAccessMask = wrote;
    b.dstStageMask = to;
    b.dstAccessMask = reads;
    compat::pipelineBarrier(cmd, vk::DependencyInfo{}.setMemoryBarriers(b));
}

// Las capas del atlas que hacen falta para tantos arboles.
constexpr std::uint32_t layersFor(std::size_t trees) {
    return (static_cast<std::uint32_t>(trees) * FoliageImpostors::kRows + FoliageImpostors::kLayerRows - 1) / FoliageImpostors::kLayerRows;
}

vk::ImageSubresourceRange atlasRange(std::uint32_t layer, std::uint32_t layers) {
    return {vk::ImageAspectFlagBits::eColor, 0, FoliageImpostors::kMips, layer, layers};
}

}  // namespace

FoliageImpostors::Box FoliageImpostors::boxOf(const asset::TreeMeshData& mesh) {
    Box box;
    if (mesh.vertices.empty()) return box;
    Vec3 low{1.0e9f, 1.0e9f, 1.0e9f}, high{-1.0e9f, -1.0e9f, -1.0e9f};
    for (const asset::TreeVertex& v : mesh.vertices) {
        low = Vec3{std::min(low.x, v.px), std::min(low.y, v.py), std::min(low.z, v.pz)};
        high = Vec3{std::max(high.x, v.px), std::max(high.y, v.py), std::max(high.z, v.pz)};
    }
    box.center = (low + high) * 0.5f;
    box.half_height = (high.y - low.y) * 0.5f;
    for (const asset::TreeVertex& v : mesh.vertices) {
        box.radius = std::max(box.radius, std::hypot(v.px - box.center.x, v.pz - box.center.z));
    }
    return box;
}

FoliageImpostors::View FoliageImpostors::viewOf(const Box& box, float azimuth, float elevation) {
    const float ca = std::cos(azimuth), sa = std::sin(azimuth);
    const float ce = std::cos(elevation), se = std::sin(elevation);
    View v;
    v.toward = Vec3{ca * ce, se, sa * ce};
    v.right = Vec3{sa, 0.0f, -ca};
    v.up = Vec3{-se * ca, ce, -se * sa};
    v.half_width = box.radius;
    v.half_height = box.half_height * ce + box.radius * std::abs(se);
    v.reach = box.radius * ce + box.half_height * std::abs(se);
    return v;
}

void FoliageImpostors::create(const VulkanDevice& device, const vk::raii::DescriptorSetLayout& frame_layout,
                              const vk::raii::DescriptorSetLayout& tree_layout,
                              const vk::PipelineVertexInputStateCreateInfo& vertices,
                              std::array<vk::Format, GBuffer::kColorAttachmentCount> gbuffer_formats, vk::Format depth_format,
                              std::uint32_t push_bytes) {
    destroy();
    if (device.compatMode() || !device.textureCompressionBcSupported()) return;
    device_ = &device;
    gbuffer_formats_ = gbuffer_formats;
    depth_format_ = depth_format;
    push_bytes_ = push_bytes;

    vk::SamplerCreateInfo sampler{};
    sampler.magFilter = sampler.minFilter = vk::Filter::eLinear;
    sampler.mipmapMode = vk::SamplerMipmapMode::eLinear;
    sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = vk::SamplerAddressMode::eClampToEdge;
    sampler.maxLod = VK_LOD_CLAMP_NONE;
    sampler_ = vk::raii::Sampler(device.handle(), sampler);

    // --- El rectangulo de cada arbol (set 2: su lista y las cuatro texturas) ---
    {
        std::array<vk::DescriptorSetLayoutBinding, 1 + kMaps> bindings{};
        bindings[0] = {0, vk::DescriptorType::eStorageBuffer, 1, vk::ShaderStageFlagBits::eVertex};
        for (std::uint32_t m = 0; m < kMaps; ++m) {
            bindings[1 + m] = {1 + m, vk::DescriptorType::eCombinedImageSampler, 1, vk::ShaderStageFlagBits::eFragment};
        }
        vk::DescriptorSetLayoutCreateInfo set_info{};
        set_info.setBindings(bindings);
        set_layout_ = vk::raii::DescriptorSetLayout(device.handle(), set_info);
        const std::array<vk::DescriptorSetLayout, 3> layouts = {*frame_layout, *tree_layout, *set_layout_};
        vk::PushConstantRange push{vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment, 0, push_bytes};
        vk::PipelineLayoutCreateInfo layout{};
        layout.setSetLayouts(layouts);
        layout.setPushConstantRanges(push);
        draw_layout_ = vk::raii::PipelineLayout(device.handle(), layout);
    }
    // --- El horneado: el arbol con su sombreado, a tres imagenes y la profundidad ---
    {
        vk::PushConstantRange push{vk::ShaderStageFlagBits::eVertex, 0, sizeof(BakePush)};
        vk::PipelineLayoutCreateInfo layout{};
        layout.setSetLayouts(*tree_layout);
        layout.setPushConstantRanges(push);
        bake_layout_ = vk::raii::PipelineLayout(device.handle(), layout);
        const vk::raii::ShaderModule vertex = shaders::loadModule(device, "foliage_impostor_bake.vert.spv");
        const vk::raii::ShaderModule fragment = shaders::loadModule(device, "foliage_impostor_bake.frag.spv");
        const std::array<vk::PipelineShaderStageCreateInfo, 2> stages = {{
            {{}, vk::ShaderStageFlagBits::eVertex, *vertex, "main"},
            {{}, vk::ShaderStageFlagBits::eFragment, *fragment, "main"},
        }};
        vk::PipelineInputAssemblyStateCreateInfo input_assembly{};
        input_assembly.topology = vk::PrimitiveTopology::eTriangleList;
        vk::PipelineViewportStateCreateInfo viewport{};
        viewport.viewportCount = 1;
        viewport.scissorCount = 1;
        vk::PipelineRasterizationStateCreateInfo raster{};
        raster.polygonMode = vk::PolygonMode::eFill;
        raster.cullMode = vk::CullModeFlagBits::eNone;
        raster.lineWidth = 1.0f;
        vk::PipelineMultisampleStateCreateInfo multisample{};
        multisample.rasterizationSamples = vk::SampleCountFlagBits::e1;
        vk::PipelineDepthStencilStateCreateInfo depth{};
        depth.depthTestEnable = VK_TRUE;
        depth.depthWriteEnable = VK_TRUE;
        depth.depthCompareOp = vk::CompareOp::eLessOrEqual;
        std::array<vk::PipelineColorBlendAttachmentState, kMaps - 1> attachments{};
        for (vk::PipelineColorBlendAttachmentState& a : attachments) {
            a.colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG | vk::ColorComponentFlagBits::eB |
                               vk::ColorComponentFlagBits::eA;
        }
        vk::PipelineColorBlendStateCreateInfo blends{};
        blends.setAttachments(attachments);
        const std::array<vk::DynamicState, 2> dynamic_states = {vk::DynamicState::eViewport, vk::DynamicState::eScissor};
        vk::PipelineDynamicStateCreateInfo dynamic{};
        dynamic.setDynamicStates(dynamic_states);
        vk::PipelineRenderingCreateInfo rendering{};
        rendering.colorAttachmentCount = kMaps - 1;
        rendering.pColorAttachmentFormats = kOvenFormats.data();
        rendering.depthAttachmentFormat = kOvenFormats.back();
        vk::GraphicsPipelineCreateInfo pipeline{};
        pipeline.pNext = &rendering;
        pipeline.setStages(stages);
        pipeline.pVertexInputState = &vertices;
        pipeline.pInputAssemblyState = &input_assembly;
        pipeline.pViewportState = &viewport;
        pipeline.pRasterizationState = &raster;
        pipeline.pMultisampleState = &multisample;
        pipeline.pDepthStencilState = &depth;
        pipeline.pColorBlendState = &blends;
        pipeline.pDynamicState = &dynamic;
        pipeline.layout = *bake_layout_;
        PipelineBatch::into(bake_pipeline_, [&] { return compat::makeGraphicsPipeline(device, pipeline); });
    }
    // --- De las muestras a los bloques comprimidos ---
    {
        std::array<vk::DescriptorSetLayoutBinding, kMaps + 2> bindings{};
        for (std::uint32_t b = 0; b < bindings.size(); ++b) {
            bindings[b] = {b, b < kMaps ? vk::DescriptorType::eCombinedImageSampler : vk::DescriptorType::eStorageBuffer, 1,
                           vk::ShaderStageFlagBits::eCompute};
        }
        vk::DescriptorSetLayoutCreateInfo set_info{};
        set_info.setBindings(bindings);
        pack_set_layout_ = vk::raii::DescriptorSetLayout(device.handle(), set_info);
        vk::PushConstantRange push{vk::ShaderStageFlagBits::eCompute, 0, sizeof(PackPush)};
        vk::PipelineLayoutCreateInfo layout{};
        layout.setSetLayouts(*pack_set_layout_);
        layout.setPushConstantRanges(push);
        pack_layout_ = vk::raii::PipelineLayout(device.handle(), layout);
        const vk::raii::ShaderModule module = shaders::loadModule(device, "foliage_impostor_pack.comp.spv");
        vk::ComputePipelineCreateInfo pipeline{};
        pipeline.stage = vk::PipelineShaderStageCreateInfo{{}, vk::ShaderStageFlagBits::eCompute, *module, "main"};
        pipeline.layout = *pack_layout_;
        PipelineBatch::into(pack_pipeline_, [&] { return compat::makeComputePipeline(device, pipeline); });
    }
    PipelineBatch::into(draw_pipeline_, [&] { return makeDrawPipeline(); });
}

vk::raii::Pipeline FoliageImpostors::makeDrawPipeline() const {
    const VulkanDevice& device = *device_;
    const vk::raii::ShaderModule vertex = shaders::loadModule(device, "foliage_impostor.vert.spv");
    const vk::raii::ShaderModule fragment = shaders::loadModule(device, "foliage_impostor.frag.spv");
    const std::array<vk::PipelineShaderStageCreateInfo, 2> stages = {{
        {{}, vk::ShaderStageFlagBits::eVertex, *vertex, "main"},
        {{}, vk::ShaderStageFlagBits::eFragment, *fragment, "main"},
    }};
    const vk::PipelineVertexInputStateCreateInfo no_vertices{};
    vk::PipelineInputAssemblyStateCreateInfo input_assembly{};
    input_assembly.topology = vk::PrimitiveTopology::eTriangleList;
    vk::PipelineViewportStateCreateInfo viewport{};
    viewport.viewportCount = 1;
    viewport.scissorCount = 1;
    vk::PipelineRasterizationStateCreateInfo raster{};
    raster.polygonMode = vk::PolygonMode::eFill;
    raster.cullMode = vk::CullModeFlagBits::eNone;
    raster.lineWidth = 1.0f;
    vk::PipelineMultisampleStateCreateInfo multisample{};
    multisample.rasterizationSamples = vk::SampleCountFlagBits::e1;
    vk::PipelineDepthStencilStateCreateInfo depth{};
    depth.depthTestEnable = VK_TRUE;
    depth.depthWriteEnable = VK_TRUE;
    depth.depthCompareOp = vk::CompareOp::eLessOrEqual;
    std::array<vk::PipelineColorBlendAttachmentState, GBuffer::kColorAttachmentCount> attachments{};
    for (vk::PipelineColorBlendAttachmentState& a : attachments) {
        a.colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG | vk::ColorComponentFlagBits::eB |
                           vk::ColorComponentFlagBits::eA;
    }
    vk::PipelineColorBlendStateCreateInfo blends{};
    blends.setAttachments(attachments);
    const std::array<vk::DynamicState, 2> dynamic_states = {vk::DynamicState::eViewport, vk::DynamicState::eScissor};
    vk::PipelineDynamicStateCreateInfo dynamic{};
    dynamic.setDynamicStates(dynamic_states);
    vk::PipelineRenderingCreateInfo rendering{};
    rendering.setColorAttachmentFormats(gbuffer_formats_);
    rendering.depthAttachmentFormat = depth_format_;
    vk::GraphicsPipelineCreateInfo pipeline{};
    pipeline.pNext = &rendering;
    pipeline.setStages(stages);
    pipeline.pVertexInputState = &no_vertices;
    pipeline.pInputAssemblyState = &input_assembly;
    pipeline.pViewportState = &viewport;
    pipeline.pRasterizationState = &raster;
    pipeline.pMultisampleState = &multisample;
    pipeline.pDepthStencilState = &depth;
    pipeline.pColorBlendState = &blends;
    pipeline.pDynamicState = &dynamic;
    pipeline.layout = *draw_layout_;
    return compat::makeGraphicsPipeline(device, pipeline);
}

void FoliageImpostors::createPsx() {
    if (available()) PipelineBatch::into(psx_pipeline_, [&] { return makeDrawPipeline(); });
}

void FoliageImpostors::destroy() {
    draw_pipeline_ = nullptr;
    psx_pipeline_ = nullptr;
    draw_layout_ = nullptr;
    bake_pipeline_ = nullptr;
    bake_layout_ = nullptr;
    pack_pipeline_ = nullptr;
    pack_layout_ = nullptr;
    atlas_.reset();
    oven_.reset();
    leaving_.clear();
    set_layout_ = nullptr;
    pack_set_layout_ = nullptr;
    sampler_ = nullptr;
    slots_.clear();
    slot_of_ = noSlots();
    changed_ = false;
    baked_rows_ = 0;
    device_ = nullptr;
}

FoliageImpostors::Target FoliageImpostors::makeTarget(vk::Format format, vk::Extent2D size, std::uint32_t mips, std::uint32_t layers,
                                                      vk::ImageUsageFlags usage, vk::ImageAspectFlags aspect, const char* name) const {
    Target target;
    vk::ImageCreateInfo info{};
    info.imageType = vk::ImageType::e2D;
    info.format = format;
    info.extent = vk::Extent3D{size.width, size.height, 1};
    info.mipLevels = mips;
    info.arrayLayers = std::max(layers, 1u);
    info.samples = vk::SampleCountFlagBits::e1;
    info.tiling = vk::ImageTiling::eOptimal;
    info.usage = usage;
    info.initialLayout = Layout::eUndefined;
    target.image = vk::raii::Image(device_->handle(), info);
    const vk::MemoryRequirements requirements = target.image.getMemoryRequirements();
    vk::MemoryAllocateInfo allocate{};
    allocate.allocationSize = requirements.size;
    allocate.memoryTypeIndex = device_->findMemoryType(requirements.memoryTypeBits, vk::MemoryPropertyFlagBits::eDeviceLocal);
    // Se usa en cada frame: con la memoria de video llena, lo ultimo que puede salir.
    const vk::MemoryPriorityAllocateInfoEXT priority{1.0f};
    if (device_->memoryPrioritySupported()) allocate.pNext = &priority;
    target.memory = vk::raii::DeviceMemory(device_->handle(), allocate);
    target.ticket = GpuMemoryTicket(GpuMemoryKind::Texture, requirements.size);
    target.image.bindMemory(*target.memory, 0);
    device_->setObjectName(*target.image, name);
    vk::ImageViewCreateInfo view{};
    view.image = *target.image;
    view.viewType = layers > 0 ? vk::ImageViewType::e2DArray : vk::ImageViewType::e2D;
    view.format = format;
    view.subresourceRange = vk::ImageSubresourceRange{aspect, 0, mips, 0, info.arrayLayers};
    target.view = vk::raii::ImageView(device_->handle(), view);
    return target;
}

// Deja de usar algo que aun necesita el frame que se esta grabando: retireAfterGpu solo
// espera a los que ya se enviaron, asi que se le da unos frames mas tarde.
void FoliageImpostors::leave(std::shared_ptr<const void> resource) {
    if (resource) leaving_.push_back({std::move(resource), kUpdatesToLeave});
}

void FoliageImpostors::setTrees(std::span<const Tree> trees) {
    if (!available()) return;
    // (Entre dos frames: todo lo grabado ya se envio.)
    for (Leaving& l : leaving_) device_->retireAfterGpu({std::move(l.resource)});
    leaving_.clear();
    for (Slot& s : slots_) s.used = false;
    slot_of_ = noSlots();
    std::vector<std::size_t> missing;
    const std::size_t count = std::min<std::size_t>(trees.size(), kMaxTrees);
    const auto same = [](const Slot& s, const Tree& t) { return s.individual == t.individual && s.species == t.species; };
    // Primero, los que ya estan: su hueco no se toca (la malla si cambia de sitio).
    for (std::size_t t = 0; t < count; ++t) {
        if (trees[t].mesh.index_count == 0) continue;
        const auto at = std::find_if(slots_.begin(), slots_.end(), [&](const Slot& s) { return same(s, trees[t]); });
        if (at == slots_.end()) {
            missing.push_back(t);
            continue;
        }
        at->used = true;
        at->box = trees[t].box;
        at->mesh = trees[t].mesh;
        slot_of_[t] = static_cast<std::uint8_t>(at - slots_.begin());
    }
    for (const std::size_t t : missing) {
        auto at = std::find_if(slots_.begin(), slots_.end(), [&](const Slot& s) { return s.used && same(s, trees[t]); });
        if (at == slots_.end()) at = std::find_if(slots_.begin(), slots_.end(), [](const Slot& s) { return !s.used; });
        if (at == slots_.end()) at = slots_.insert(slots_.end(), Slot{});
        if (!at->used) *at = Slot{trees[t].species, trees[t].individual, trees[t].box, trees[t].mesh, 0, true};
        slot_of_[t] = static_cast<std::uint8_t>(at - slots_.begin());
    }
    while (!slots_.empty() && !slots_.back().used) slots_.pop_back();
    changed_ = true;
    if (slots_.empty()) {
        // Sin arboles realistas, sin su memoria (los frames en vuelo aun la leen).
        if (atlas_) device_->retireAfterGpu({std::shared_ptr<const void>(std::move(atlas_))});
        if (oven_) device_->retireAfterGpu({std::shared_ptr<const void>(std::move(oven_))});
    }
}

std::uint64_t FoliageImpostors::ready() const {
    if (!atlas_ || changed_) return 0;
    std::uint64_t mask = 0;
    for (std::size_t t = 0; t < slot_of_.size(); ++t) {
        if (slot_of_[t] != kNoSlot && slots_[slot_of_[t]].rows >= kRows) mask |= std::uint64_t{1} << t;
    }
    return mask;
}

std::uint64_t FoliageImpostors::memoryBytes() const {
    std::uint64_t bytes = 0;
    if (atlas_) {
        for (const Target& t : atlas_->maps) bytes += t.ticket.bytes();
    }
    return bytes;
}

// El atlas con sitio para todos los huecos (lo ya horneado se copia) y la lista de arboles.
void FoliageImpostors::ensureAtlas(const vk::raii::CommandBuffer& cmd) {
    const std::uint32_t needed = layersFor(slots_.size());
    if (!atlas_ || atlas_->layers < needed || atlas_->layers > needed + 7) {
        auto atlas = std::make_unique<Atlas>();
        atlas->layers = needed;
        const std::uint32_t kept = atlas_ ? std::min(atlas_->layers, needed) : 0;
        const vk::Extent2D size{kRowWidth, kRowHeight * kLayerRows};
        static constexpr std::array<const char*, kMaps> kNames = {"impostores de los arboles: color", "impostores de los arboles: normal",
                                                                  "impostores de los arboles: luz", "impostores de los arboles: profundidad"};
        for (std::size_t m = 0; m < kMaps; ++m) {
            atlas->maps[m] = makeTarget(kAtlasFormats[m], size, kMips, atlas->layers,
                                        vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst |
                                            vk::ImageUsageFlagBits::eTransferSrc,
                                        vk::ImageAspectFlagBits::eColor, kNames[m]);
        }
        atlas->trees.create(*device_, sizeof(GpuTree) * kMaxTrees,
                            vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eTransferDst,
                            vk::MemoryPropertyFlagBits::eDeviceLocal);
        const std::array<vk::DescriptorPoolSize, 2> sizes = {{
            {vk::DescriptorType::eStorageBuffer, 1},
            {vk::DescriptorType::eCombinedImageSampler, static_cast<std::uint32_t>(kMaps)},
        }};
        vk::DescriptorPoolCreateInfo pool_info{};
        pool_info.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet;
        pool_info.maxSets = 1;
        pool_info.setPoolSizes(sizes);
        atlas->pool = vk::raii::DescriptorPool(device_->handle(), pool_info);
        vk::DescriptorSetAllocateInfo allocate{};
        allocate.descriptorPool = *atlas->pool;
        allocate.setSetLayouts(*set_layout_);
        atlas->set = std::move(vk::raii::DescriptorSets(device_->handle(), allocate).front());
        const vk::DescriptorBufferInfo buffer{*atlas->trees.handle(), 0, VK_WHOLE_SIZE};
        std::array<vk::DescriptorImageInfo, kMaps> images{};
        std::array<vk::WriteDescriptorSet, 1 + kMaps> writes{};
        writes[0].dstSet = *atlas->set;
        writes[0].dstBinding = 0;
        writes[0].descriptorType = vk::DescriptorType::eStorageBuffer;
        writes[0].setBufferInfo(buffer);
        for (std::uint32_t m = 0; m < kMaps; ++m) {
            images[m] = vk::DescriptorImageInfo{*sampler_, *atlas->maps[m].view, Layout::eShaderReadOnlyOptimal};
            writes[1 + m].dstSet = *atlas->set;
            writes[1 + m].dstBinding = 1 + m;
            writes[1 + m].descriptorType = vk::DescriptorType::eCombinedImageSampler;
            writes[1 + m].setImageInfo(images[m]);
        }
        device_->handle().updateDescriptorSets(writes, nullptr);

        std::array<vk::ImageMemoryBarrier2, kMaps * 2> barriers{};
        if (kept > 0) {
            for (std::size_t m = 0; m < kMaps; ++m) {
                barriers[m] = change(*atlas_->maps[m].image, atlasRange(0, atlas_->layers), Stage::eFragmentShader | Stage::eTransfer,
                                     Access::eShaderSampledRead | Access::eTransferWrite, Layout::eShaderReadOnlyOptimal, Stage::eTransfer,
                                     Access::eTransferRead, Layout::eTransferSrcOptimal);
                barriers[kMaps + m] = change(*atlas->maps[m].image, atlasRange(0, atlas->layers), Stage::eTopOfPipe, {}, Layout::eUndefined,
                                             Stage::eTransfer, Access::eTransferWrite, Layout::eTransferDstOptimal);
            }
            compat::pipelineBarrier(cmd, vk::DependencyInfo{}.setImageMemoryBarriers(barriers));
            for (std::size_t m = 0; m < kMaps; ++m) {
                std::array<vk::ImageCopy, kMips> regions{};
                for (std::uint32_t l = 0; l < kMips; ++l) {
                    regions[l].srcSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, l, 0, kept};
                    regions[l].dstSubresource = regions[l].srcSubresource;
                    regions[l].extent = vk::Extent3D{size.width >> l, size.height >> l, 1};
                }
                cmd.copyImage(*atlas_->maps[m].image, Layout::eTransferSrcOptimal, *atlas->maps[m].image, Layout::eTransferDstOptimal, regions);
            }
        }
        for (std::size_t m = 0; m < kMaps; ++m) {
            barriers[m] = change(*atlas->maps[m].image, atlasRange(0, atlas->layers), kept > 0 ? Stage::eTransfer : Stage::eTopOfPipe,
                                 kept > 0 ? vk::AccessFlags2{Access::eTransferWrite} : vk::AccessFlags2{},
                                 kept > 0 ? Layout::eTransferDstOptimal : Layout::eUndefined, Stage::eFragmentShader | Stage::eTransfer,
                                 Access::eShaderSampledRead | Access::eTransferWrite, Layout::eShaderReadOnlyOptimal);
        }
        compat::pipelineBarrier(cmd, vk::DependencyInfo{}.setImageMemoryBarrierCount(kMaps).setPImageMemoryBarriers(barriers.data()));
        leave(std::shared_ptr<const void>(std::move(atlas_)));
        atlas_ = std::move(atlas);
    }
    std::array<GpuTree, kMaxTrees> trees{};
    for (std::size_t t = 0; t < slot_of_.size(); ++t) {
        if (slot_of_[t] == kNoSlot) continue;
        const Box& box = slots_[slot_of_[t]].box;
        trees[t].center = Vec4{box.center.x, box.center.y, box.center.z, box.radius};
        trees[t].size = Vec4{box.half_height, static_cast<float>(slot_of_[t]), 0.0f, 0.0f};
    }
    // Los frames de antes aun pueden estar leyendola (misma cola: basta esperar).
    buffersReady(cmd, Stage::eVertexShader, Access::eShaderStorageRead, Stage::eTransfer, Access::eTransferWrite);
    cmd.updateBuffer<std::array<GpuTree, kMaxTrees>>(*atlas_->trees.handle(), 0, trees);
    buffersReady(cmd, Stage::eTransfer, Access::eTransferWrite, Stage::eVertexShader, Access::eShaderStorageRead);
    changed_ = false;
}

void FoliageImpostors::ensureOven() {
    if (oven_) return;
    auto oven = std::make_unique<Oven>();
    static constexpr std::array<const char*, kMaps> kNames = {"horno de impostores: color", "horno de impostores: normal",
                                                              "horno de impostores: luz", "horno de impostores: profundidad"};
    for (std::size_t m = 0; m < kMaps; ++m) {
        const bool depth = m + 1 == kMaps;
        oven->targets[m] = makeTarget(kOvenFormats[m], kOvenSize, 1, 0,
                                      vk::ImageUsageFlagBits::eSampled | (depth ? vk::ImageUsageFlagBits::eDepthStencilAttachment
                                                                                : vk::ImageUsageFlagBits::eColorAttachment),
                                      depth ? vk::ImageAspectFlagBits::eDepth : vk::ImageAspectFlagBits::eColor, kNames[m]);
    }
    oven->texels.create(*device_, static_cast<vk::DeviceSize>(rowTexels()) * kTexelBytes, vk::BufferUsageFlagBits::eStorageBuffer,
                        vk::MemoryPropertyFlagBits::eDeviceLocal);
    oven->blocks.create(*device_, static_cast<vk::DeviceSize>(kRowBlocks) * kBlockBytes * kMaps,
                        vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eTransferSrc,
                        vk::MemoryPropertyFlagBits::eDeviceLocal);
    const std::array<vk::DescriptorPoolSize, 2> sizes = {{
        {vk::DescriptorType::eCombinedImageSampler, static_cast<std::uint32_t>(kMaps)},
        {vk::DescriptorType::eStorageBuffer, 2},
    }};
    vk::DescriptorPoolCreateInfo pool_info{};
    pool_info.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet;
    pool_info.maxSets = 1;
    pool_info.setPoolSizes(sizes);
    oven->pool = vk::raii::DescriptorPool(device_->handle(), pool_info);
    vk::DescriptorSetAllocateInfo allocate{};
    allocate.descriptorPool = *oven->pool;
    allocate.setSetLayouts(*pack_set_layout_);
    oven->set = std::move(vk::raii::DescriptorSets(device_->handle(), allocate).front());
    std::array<vk::DescriptorImageInfo, kMaps> images{};
    const std::array<vk::DescriptorBufferInfo, 2> buffers = {{{*oven->texels.handle(), 0, VK_WHOLE_SIZE},
                                                              {*oven->blocks.handle(), 0, VK_WHOLE_SIZE}}};
    std::array<vk::WriteDescriptorSet, kMaps + 2> writes{};
    for (std::uint32_t b = 0; b < writes.size(); ++b) {
        writes[b].dstSet = *oven->set;
        writes[b].dstBinding = b;
        if (b < kMaps) {
            images[b] = vk::DescriptorImageInfo{*sampler_, *oven->targets[b].view, Layout::eShaderReadOnlyOptimal};
            writes[b].descriptorType = vk::DescriptorType::eCombinedImageSampler;
            writes[b].setImageInfo(images[b]);
        } else {
            writes[b].descriptorType = vk::DescriptorType::eStorageBuffer;
            writes[b].setBufferInfo(buffers[b - kMaps]);
        }
    }
    device_->handle().updateDescriptorSets(writes, nullptr);
    oven_ = std::move(oven);
}

void FoliageImpostors::bakeRow(const vk::raii::CommandBuffer& cmd, std::uint32_t slot, std::uint32_t row, const VulkanBuffer& vertices,
                               const VulkanBuffer& indices, const vk::raii::DescriptorSet& tree_set) const {
    const Slot& tree = slots_[slot];
    const float elevation = kRowStep * static_cast<float>(row);
    // Su franja del atlas (impostorCell).
    const std::uint32_t layer = (slot * kRows + row) / kLayerRows;
    const std::uint32_t atlas_row = (slot * kRows + row) % kLayerRows;
    const auto oven_range = [](std::size_t map) {
        return vk::ImageSubresourceRange{map + 1 == kMaps ? vk::ImageAspectFlagBits::eDepth : vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
    };
    // --- El arbol desde los doce rumbos, con kSamples x kSamples muestras por texel ---
    std::array<vk::ImageMemoryBarrier2, kMaps> barriers{};
    for (std::size_t m = 0; m < kMaps; ++m) {
        const bool depth = m + 1 == kMaps;
        barriers[m] = change(*oven_->targets[m].image, oven_range(m), Stage::eComputeShader, {}, Layout::eUndefined,
                             depth ? vk::PipelineStageFlags2{Stage::eEarlyFragmentTests | Stage::eLateFragmentTests}
                                   : vk::PipelineStageFlags2{Stage::eColorAttachmentOutput},
                             depth ? vk::AccessFlags2{Access::eDepthStencilAttachmentRead | Access::eDepthStencilAttachmentWrite}
                                   : vk::AccessFlags2{Access::eColorAttachmentWrite},
                             depth ? compat::depthAttachmentLayout() : Layout::eColorAttachmentOptimal);
    }
    compat::pipelineBarrier(cmd, vk::DependencyInfo{}.setImageMemoryBarriers(barriers));
    std::array<vk::RenderingAttachmentInfo, kMaps - 1> colors{};
    for (std::size_t m = 0; m + 1 < kMaps; ++m) {
        colors[m].imageView = *oven_->targets[m].view;
        colors[m].imageLayout = Layout::eColorAttachmentOptimal;
        colors[m].loadOp = vk::AttachmentLoadOp::eClear;
        colors[m].storeOp = vk::AttachmentStoreOp::eStore;
    }
    vk::RenderingAttachmentInfo depth{};
    depth.imageView = *oven_->targets.back().view;
    depth.imageLayout = compat::depthAttachmentLayout();
    depth.loadOp = vk::AttachmentLoadOp::eClear;
    depth.storeOp = vk::AttachmentStoreOp::eStore;
    depth.clearValue.depthStencil = vk::ClearDepthStencilValue{1.0f, 0};
    vk::RenderingInfo rendering{};
    rendering.renderArea = vk::Rect2D{{0, 0}, kOvenSize};
    rendering.layerCount = 1;
    rendering.setColorAttachments(colors);
    rendering.pDepthAttachment = &depth;
    compat::beginRendering(cmd, rendering);
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *bake_pipeline_);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *bake_layout_, 0, *tree_set, nullptr);
    cmd.bindVertexBuffers(0, *vertices.handle(), {0});
    cmd.bindIndexBuffer(*indices.handle(), 0, vk::IndexType::eUint32);
    const std::uint32_t wide = kTileWidth * kSamples;
    for (std::uint32_t yaw = 0; yaw < kYaws; ++yaw) {
        const View view = viewOf(tree.box, kTwoPi * static_cast<float>(yaw) / static_cast<float>(kYaws), elevation);
        BakePush push{};
        push.right = Vec4{view.right.x, view.right.y, view.right.z, 1.0f / std::max(view.half_width, 1e-3f)};
        push.up = Vec4{view.up.x, view.up.y, view.up.z, 1.0f / std::max(view.half_height, 1e-3f)};
        push.toward = Vec4{view.toward.x, view.toward.y, view.toward.z, 0.5f / std::max(view.reach, 1e-3f)};
        push.center = Vec4{tree.box.center.x, tree.box.center.y, tree.box.center.z, 0.0f};
        const vk::Rect2D area{{static_cast<std::int32_t>(yaw * wide), 0}, {wide, kOvenSize.height}};
        cmd.setViewport(0, vk::Viewport{static_cast<float>(area.offset.x), 0.0f, static_cast<float>(wide),
                                        static_cast<float>(kOvenSize.height), 0.0f, 1.0f});
        cmd.setScissor(0, area);
        cmd.pushConstants<BakePush>(*bake_layout_, vk::ShaderStageFlagBits::eVertex, 0, push);
        cmd.drawIndexed(tree.mesh.index_count, 1, tree.mesh.first_index, tree.mesh.vertex_offset, 0);
    }
    compat::endRendering(cmd);

    // --- A bloques: reunir las muestras, los niveles y comprimir ---
    for (std::size_t m = 0; m < kMaps; ++m) {
        const bool is_depth = m + 1 == kMaps;
        barriers[m] = change(*oven_->targets[m].image, oven_range(m),
                             is_depth ? vk::PipelineStageFlags2{Stage::eLateFragmentTests} : vk::PipelineStageFlags2{Stage::eColorAttachmentOutput},
                             is_depth ? vk::AccessFlags2{Access::eDepthStencilAttachmentWrite} : vk::AccessFlags2{Access::eColorAttachmentWrite},
                             is_depth ? compat::depthAttachmentLayout() : Layout::eColorAttachmentOptimal, Stage::eComputeShader,
                             Access::eShaderSampledRead, Layout::eShaderReadOnlyOptimal);
    }
    compat::pipelineBarrier(cmd, vk::DependencyInfo{}.setImageMemoryBarriers(barriers));
    // (La fila anterior: sus bloques ya copiados y sus texeles ya leidos.)
    buffersReady(cmd, Stage::eTransfer | Stage::eComputeShader, Access::eTransferRead | Access::eShaderStorageRead | Access::eShaderStorageWrite,
                 Stage::eComputeShader, Access::eShaderStorageRead | Access::eShaderStorageWrite);
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *pack_pipeline_);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *pack_layout_, 0, *oven_->set, nullptr);
    const auto pack = [&](std::uint32_t step, std::uint32_t level) {
        PackPush push{};
        push.mode[0] = step;
        push.mode[1] = level;
        push.mode[2] = step == 2 ? blocksBefore(level) : 0;
        push.mode[3] = kRowBlocks;
        push.row = Vec4{elevation, 0.0f, 0.0f, 0.0f};
        cmd.pushConstants<PackPush>(*pack_layout_, vk::ShaderStageFlagBits::eCompute, 0, push);
        const std::uint32_t shift = level + (step == 2 ? 2 : 0);
        cmd.dispatch(((kRowWidth >> shift) + 7) / 8, ((kRowHeight >> shift) + 7) / 8, 1);
    };
    for (std::uint32_t level = 0; level < kPackLevels; ++level) {
        pack(level == 0 ? 0 : 1, level);
        buffersReady(cmd, Stage::eComputeShader, Access::eShaderStorageWrite, Stage::eComputeShader, Access::eShaderStorageRead);
    }
    for (std::uint32_t level = 0; level < kMips; ++level) pack(2, level);
    buffersReady(cmd, Stage::eComputeShader, Access::eShaderStorageWrite, Stage::eTransfer, Access::eTransferRead);

    // --- Y al atlas ---
    for (std::size_t m = 0; m < kMaps; ++m) {
        barriers[m] = change(*atlas_->maps[m].image, atlasRange(layer, 1), Stage::eFragmentShader | Stage::eTransfer,
                             Access::eShaderSampledRead | Access::eTransferWrite, Layout::eShaderReadOnlyOptimal, Stage::eTransfer,
                             Access::eTransferWrite, Layout::eTransferDstOptimal);
    }
    compat::pipelineBarrier(cmd, vk::DependencyInfo{}.setImageMemoryBarriers(barriers));
    for (std::uint32_t m = 0; m < kMaps; ++m) {
        std::array<vk::BufferImageCopy, kMips> regions{};
        for (std::uint32_t l = 0; l < kMips; ++l) {
            regions[l].bufferOffset = static_cast<vk::DeviceSize>(m * kRowBlocks + blocksBefore(l)) * kBlockBytes;
            regions[l].imageSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, l, layer, 1};
            regions[l].imageOffset = vk::Offset3D{0, static_cast<std::int32_t>((atlas_row * kRowHeight) >> l), 0};
            regions[l].imageExtent = vk::Extent3D{kRowWidth >> l, kRowHeight >> l, 1};
        }
        cmd.copyBufferToImage(*oven_->blocks.handle(), *atlas_->maps[m].image, Layout::eTransferDstOptimal, regions);
    }
    for (vk::ImageMemoryBarrier2& b : barriers) {
        b.srcStageMask = Stage::eTransfer;
        b.srcAccessMask = Access::eTransferWrite;
        b.dstStageMask = Stage::eFragmentShader | Stage::eTransfer;
        b.dstAccessMask = Access::eShaderSampledRead | Access::eTransferWrite;
        b.oldLayout = Layout::eTransferDstOptimal;
        b.newLayout = Layout::eShaderReadOnlyOptimal;
    }
    compat::pipelineBarrier(cmd, vk::DependencyInfo{}.setImageMemoryBarriers(barriers));
}

std::uint64_t FoliageImpostors::update(const vk::raii::CommandBuffer& cmd, const VulkanBuffer& vertices, const VulkanBuffer& indices,
                                       const vk::raii::DescriptorSet& tree_set, std::uint64_t used, bool bake) {
    if (!available() || slots_.empty()) return 0;
    if (!bake) return ready();
    std::erase_if(leaving_, [this](Leaving& l) {
        if (--l.updates > 0) return false;
        device_->retireAfterGpu({std::move(l.resource)});
        return true;
    });
    if (changed_ || !atlas_) ensureAtlas(cmd);
    std::uint32_t left = kRowsPerFrame;
    for (std::size_t t = 0; t < slot_of_.size() && left > 0; ++t) {
        if (((used >> t) & 1u) == 0 || slot_of_[t] == kNoSlot) continue;
        Slot& slot = slots_[slot_of_[t]];
        for (; slot.rows < kRows && left > 0; --left) {
            ensureOven();
            bakeRow(cmd, slot_of_[t], slot.rows, vertices, indices, tree_set);
            ++slot.rows;
            ++baked_rows_;
        }
    }
    if (left == kRowsPerFrame && oven_) {
        // No queda nada por hornear.
        std::cout << "[Vegetacion] Impostores de " << baked_rows_ / kRows << " arboles lejanos: " << memoryBytes() / (1024 * 1024)
                  << " MB\n";
        baked_rows_ = 0;
        leave(std::shared_ptr<const void>(std::move(oven_)));
    }
    return ready();
}

void FoliageImpostors::bind(const vk::raii::CommandBuffer& cmd, const vk::raii::DescriptorSet& frame_set,
                            const vk::raii::DescriptorSet& tree_set, const void* push, bool psx) const {
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, psx && *psx_pipeline_ ? *psx_pipeline_ : *draw_pipeline_);
    const std::array<vk::DescriptorSet, 3> sets = {*frame_set, *tree_set, *atlas_->set};
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *draw_layout_, 0, sets, nullptr);
    cmd.pushConstants<std::uint8_t>(*draw_layout_, vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment, 0,
                                    vk::ArrayProxy<const std::uint8_t>(push_bytes_, static_cast<const std::uint8_t*>(push)));
}

}  // namespace cramion::gfx
