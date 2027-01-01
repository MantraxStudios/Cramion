#include "CramionFX/vk/FoliageSilhouettes.h"
#include "CramionFX/vk/PipelineBatch.h"

#include "CramionFX/vk/VulkanCompat.h"
#include "CramionFX/vk/VulkanDevice.h"
#include "CramionFX/vk/VulkanShader.h"

#include <algorithm>
#include <cmath>

namespace cramion::gfx {

using core::Vec3;
using core::Vec4;

namespace {

constexpr vk::Format kLightFormat = vk::Format::eR8Unorm;
constexpr vk::Format kReliefFormat = vk::Format::eR16Sfloat;

// foliage_silhouette_bake.vert.
struct BakePush {
    Vec4 right;  // xyz eje horizontal de la silueta, w coseno del rumbo
    Vec4 up;     // xyz eje vertical, w seno del rumbo
    Vec4 box;    // minimo (x derecha, y arriba) y metros -> 0..1
    Vec4 sun;    // xyz hacia el sol, w donde queda el rectangulo
};

// Coseno y seno del rumbo de una silueta.
struct Heading {
    float c;
    float s;
};
Heading heading(std::uint32_t layer, std::uint32_t yaws) {
    const float angle = 6.2831853f * static_cast<float>(layer % yaws) / static_cast<float>(yaws);
    return {std::cos(angle), std::sin(angle)};
}

Vec3 turned(const Vec3& p, const Heading& h) { return Vec3{h.c * p.x + h.s * p.z, p.y, -h.s * p.x + h.c * p.z}; }

Vec3 xyz(const Vec4& v) { return Vec3{v.x, v.y, v.z}; }

}  // namespace

FoliageSilhouettes::Crown FoliageSilhouettes::crownOf(const asset::TreeMeshData& mesh) {
    Crown crown;
    // Los puntos de las hojas que mas lejos llegan en cada direccion: con ellos
    // se saca el rectangulo de la copa mirada desde cualquier sol.
    constexpr int kDirections = 200;
    std::array<float, kDirections> reach{};
    std::array<Vec3, kDirections> direction{};
    std::array<Vec3, kDirections> point{};
    for (int i = 0; i < kDirections; ++i) {
        const float y = 1.0f - 2.0f * (static_cast<float>(i) + 0.5f) / static_cast<float>(kDirections);
        const float r = std::sqrt(std::max(1.0f - y * y, 0.0f));
        const float a = 2.3999632f * static_cast<float>(i);  // angulo aureo
        direction[static_cast<std::size_t>(i)] = Vec3{r * std::cos(a), y, r * std::sin(a)};
        reach[static_cast<std::size_t>(i)] = -1.0e9f;
    }
    std::size_t leaves = 0;
    Vec3 sum{};
    for (const asset::TreeVertex& v : mesh.vertices) {
        if (v.flutter <= 0.0f) continue;
        const Vec3 p{v.px, v.py, v.pz};
        ++leaves;
        sum = sum + p;
        for (std::size_t i = 0; i < reach.size(); ++i) {
            const float along = core::dot(p, direction[i]);
            if (along > reach[i]) {
                reach[i] = along;
                point[i] = p;
            }
        }
    }
    // Una palmera ya son pocas hojas, y un arbol seco, ninguna.
    if (mesh.indices.size() < 900 || leaves < 150) return crown;
    crown.outline.assign(point.begin(), point.end());
    crown.center = sum * (1.0f / static_cast<float>(leaves));
    return crown;
}

void FoliageSilhouettes::create(const VulkanDevice& device, const vk::raii::DescriptorSetLayout& tree_layout,
                                const vk::PipelineVertexInputStateCreateInfo& vertices, vk::Format shadow_format,
                                std::uint32_t push_bytes) {
    destroy();
    if (!device.independentBlendSupported()) return;
    device_ = &device;
    push_bytes_ = push_bytes;
    frames_buffer_.create(device, sizeof(frames_),
                          vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eTransferDst,
                          vk::MemoryPropertyFlagBits::eDeviceLocal);

    vk::SamplerCreateInfo sampler{};
    sampler.magFilter = sampler.minFilter = vk::Filter::eLinear;
    sampler.mipmapMode = vk::SamplerMipmapMode::eLinear;
    sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = vk::SamplerAddressMode::eClampToEdge;
    sampler.maxLod = VK_LOD_CLAMP_NONE;
    sampler_ = vk::raii::Sampler(device.handle(), sampler);

    const std::array<vk::DescriptorSetLayoutBinding, 3> bindings = {{
        {0, vk::DescriptorType::eCombinedImageSampler, 1, vk::ShaderStageFlagBits::eFragment},
        {1, vk::DescriptorType::eStorageBuffer, 1, vk::ShaderStageFlagBits::eVertex},
        {2, vk::DescriptorType::eCombinedImageSampler, 1, vk::ShaderStageFlagBits::eFragment},
    }};
    vk::DescriptorSetLayoutCreateInfo set_info{};
    set_info.setBindings(bindings);
    set_layout_ = vk::raii::DescriptorSetLayout(device.handle(), set_info);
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
    vk::PipelineRasterizationStateCreateInfo raster{};
    raster.polygonMode = vk::PolygonMode::eFill;
    raster.cullMode = vk::CullModeFlagBits::eNone;
    raster.lineWidth = 1.0f;
    vk::PipelineDepthStencilStateCreateInfo depth{};

    // --- Las siluetas: cada capa de hojas deja pasar (1 - alfa) de la luz ---
    {
        vk::PushConstantRange push{vk::ShaderStageFlagBits::eVertex, 0, sizeof(BakePush)};
        vk::PipelineLayoutCreateInfo layout{};
        layout.setSetLayouts(*tree_layout);
        layout.setPushConstantRanges(push);
        bake_layout_ = vk::raii::PipelineLayout(device.handle(), layout);
        const vk::raii::ShaderModule vertex = shaders::loadModule(device, "foliage_silhouette_bake.vert.spv");
        const vk::raii::ShaderModule fragment = shaders::loadModule(device, "foliage_silhouette_bake.frag.spv");
        const std::array<vk::PipelineShaderStageCreateInfo, 2> stages = {{
            {{}, vk::ShaderStageFlagBits::eVertex, *vertex, "main"},
            {{}, vk::ShaderStageFlagBits::eFragment, *fragment, "main"},
        }};
        vk::PipelineColorBlendAttachmentState blend{};
        blend.blendEnable = VK_TRUE;
        blend.srcColorBlendFactor = vk::BlendFactor::eZero;
        blend.dstColorBlendFactor = vk::BlendFactor::eOneMinusSrcColor;
        blend.colorBlendOp = vk::BlendOp::eAdd;
        blend.srcAlphaBlendFactor = vk::BlendFactor::eZero;
        blend.dstAlphaBlendFactor = vk::BlendFactor::eOne;
        blend.alphaBlendOp = vk::BlendOp::eAdd;
        blend.colorWriteMask = vk::ColorComponentFlagBits::eR;
        // Y la hoja mas cercana al sol.
        vk::PipelineColorBlendAttachmentState nearest = blend;
        nearest.srcColorBlendFactor = nearest.dstColorBlendFactor = vk::BlendFactor::eOne;
        nearest.colorBlendOp = vk::BlendOp::eMax;
        const std::array<vk::PipelineColorBlendAttachmentState, 2> attachments = {blend, nearest};
        vk::PipelineColorBlendStateCreateInfo blends{};
        blends.setAttachments(attachments);
        const std::array<vk::Format, 2> formats = {kLightFormat, kReliefFormat};
        vk::PipelineRenderingCreateInfo rendering{};
        rendering.setColorAttachmentFormats(formats);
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
    // --- El rectangulo de cada arbol en los mapas de sombra ---
    {
        const std::array<vk::DescriptorSetLayout, 2> layouts = {*tree_layout, *set_layout_};
        vk::PushConstantRange push{vk::ShaderStageFlagBits::eVertex, 0, push_bytes};
        vk::PipelineLayoutCreateInfo layout{};
        layout.setSetLayouts(layouts);
        layout.setPushConstantRanges(push);
        draw_layout_ = vk::raii::PipelineLayout(device.handle(), layout);
        const vk::raii::ShaderModule vertex = shaders::loadModule(device, "foliage_silhouette.vert.spv");
        const vk::raii::ShaderModule fragment = shaders::loadModule(device, "foliage_silhouette.frag.spv");
        const std::array<vk::PipelineShaderStageCreateInfo, 2> stages = {{
            {{}, vk::ShaderStageFlagBits::eVertex, *vertex, "main"},
            {{}, vk::ShaderStageFlagBits::eFragment, *fragment, "main"},
        }};
        const vk::PipelineVertexInputStateCreateInfo no_vertices{};
        raster.depthClampEnable = device.depthClampSupported() ? VK_TRUE : VK_FALSE;
        depth.depthTestEnable = VK_TRUE;
        depth.depthWriteEnable = VK_TRUE;
        depth.depthCompareOp = vk::CompareOp::eLessOrEqual;
        const vk::PipelineColorBlendStateCreateInfo blends{};
        vk::PipelineRenderingCreateInfo rendering{};
        rendering.depthAttachmentFormat = shadow_format;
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
        PipelineBatch::into(draw_pipeline_, [&] { return compat::makeGraphicsPipeline(device, pipeline); });
    }
}

void FoliageSilhouettes::createImage(Target& target, vk::Format format, const char* name) {
    const VulkanDevice& device = *device_;
    vk::ImageCreateInfo info{};
    info.imageType = vk::ImageType::e2D;
    info.format = format;
    info.extent = vk::Extent3D{size_, size_, 1};
    info.mipLevels = kMips;
    info.arrayLayers = layers();
    info.samples = vk::SampleCountFlagBits::e1;
    info.tiling = vk::ImageTiling::eOptimal;
    info.usage = vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled |
                 vk::ImageUsageFlagBits::eTransferSrc | vk::ImageUsageFlagBits::eTransferDst;
    info.initialLayout = vk::ImageLayout::eUndefined;
    target.image = vk::raii::Image(device.handle(), info);
    const vk::MemoryRequirements requirements = target.image.getMemoryRequirements();
    vk::MemoryAllocateInfo allocate{};
    allocate.allocationSize = requirements.size;
    allocate.memoryTypeIndex = device.findMemoryType(requirements.memoryTypeBits, vk::MemoryPropertyFlagBits::eDeviceLocal);
    // Se usa en cada frame: con la memoria de video llena, lo ultimo que puede salir.
    const vk::MemoryPriorityAllocateInfoEXT priority{1.0f};
    if (device.memoryPrioritySupported()) allocate.pNext = &priority;
    target.memory = vk::raii::DeviceMemory(device.handle(), allocate);
    target.ticket = GpuMemoryTicket(GpuMemoryKind::Image, requirements.size);
    target.image.bindMemory(*target.memory, 0);
    device.setObjectName(*target.image, name);

    vk::ImageViewCreateInfo view{};
    view.image = *target.image;
    view.viewType = vk::ImageViewType::e2DArray;
    view.format = format;
    view.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, kMips, 0, layers()};
    target.view = vk::raii::ImageView(device.handle(), view);
    view.viewType = vk::ImageViewType::e2D;
    for (std::uint32_t l = 0; l < layers(); ++l) {
        view.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, l, 1};
        target.layers.emplace_back(device.handle(), view);
        compat::registerView(static_cast<VkImageView>(*target.layers.back()), format);
    }
}

void FoliageSilhouettes::createImages() {
    images_ = std::make_unique<Images>();
    createImage(images_->light, kLightFormat, "siluetas de los arboles: luz");
    createImage(images_->relief, kReliefFormat, "siluetas de los arboles: relieve");
    const std::array<vk::DescriptorPoolSize, 2> sizes = {{
        {vk::DescriptorType::eCombinedImageSampler, 2},
        {vk::DescriptorType::eStorageBuffer, 1},
    }};
    vk::DescriptorPoolCreateInfo pool_info{};
    pool_info.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet;
    pool_info.maxSets = 1;
    pool_info.setPoolSizes(sizes);
    images_->pool = vk::raii::DescriptorPool(device_->handle(), pool_info);
    vk::DescriptorSetAllocateInfo allocate_set{};
    allocate_set.descriptorPool = *images_->pool;
    allocate_set.setSetLayouts(*set_layout_);
    images_->set = std::move(vk::raii::DescriptorSets(device_->handle(), allocate_set).front());
    const std::array<vk::DescriptorImageInfo, 2> images = {{
        {*sampler_, *images_->light.view, vk::ImageLayout::eShaderReadOnlyOptimal},
        {*sampler_, *images_->relief.view, vk::ImageLayout::eShaderReadOnlyOptimal},
    }};
    const vk::DescriptorBufferInfo buffer{*frames_buffer_.handle(), 0, VK_WHOLE_SIZE};
    std::array<vk::WriteDescriptorSet, 3> writes{};
    writes[0].dstBinding = 0;
    writes[0].descriptorType = vk::DescriptorType::eCombinedImageSampler;
    writes[0].setImageInfo(images[0]);
    writes[1].dstBinding = 1;
    writes[1].descriptorType = vk::DescriptorType::eStorageBuffer;
    writes[1].setBufferInfo(buffer);
    writes[2].dstBinding = 2;
    writes[2].descriptorType = vk::DescriptorType::eCombinedImageSampler;
    writes[2].setImageInfo(images[1]);
    for (vk::WriteDescriptorSet& w : writes) w.dstSet = *images_->set;
    device_->handle().updateDescriptorSets(writes, nullptr);
}

void FoliageSilhouettes::destroy() {
    draw_pipeline_ = nullptr;
    draw_layout_ = nullptr;
    bake_pipeline_ = nullptr;
    bake_layout_ = nullptr;
    images_.reset();
    set_layout_ = nullptr;
    sampler_ = nullptr;
    frames_buffer_.destroy();
    baked_ = false;
    baked_crowns_ = 0;
    device_ = nullptr;
}

void FoliageSilhouettes::setCrowns(std::vector<Crown> crowns, std::uint32_t yaws, std::uint32_t size) {
    // Las copas que no quepan se quedan sin silueta (va su malla).
    static_assert(kMaxCrowns <= 64);
    std::uint32_t most = kMaxLayers;
    if (device_ != nullptr) most = std::min(most, device_->physicalDevice().getProperties().limits.maxImageArrayLayers);
    if (crowns.size() * yaws > most) crowns.resize(most / yaws);
    const std::uint32_t before = layers();
    const std::uint32_t before_size = size_;
    crowns_ = std::move(crowns);
    yaws_ = yaws;
    size_ = size;
    baked_ = false;
    baked_crowns_ = 0;
    if (images_ && (layers() != before || size_ != before_size)) {
        // Los frames en vuelo aun leen las de antes.
        device_->retireAfterGpu({std::shared_ptr<const void>(std::move(images_))});
    }
}

FoliageSilhouettes::Frame FoliageSilhouettes::frameOf(std::uint32_t layer, const Vec3& to_sun) const {
    const Crown& crown = crowns_[layer / yaws_];
    const Vec3 right = std::abs(to_sun.y) > 0.9995f ? Vec3{1.0f, 0.0f, 0.0f}
                                                    : core::normalize(core::cross(Vec3{0.0f, 1.0f, 0.0f}, to_sun));
    const Vec3 up = core::cross(to_sun, right);
    const Heading h = heading(layer, yaws_);
    Frame frame{};
    frame.right = Vec4{right.x, right.y, right.z, 0.0f};
    frame.up = Vec4{up.x, up.y, up.z, 0.0f};
    frame.sun = Vec4{to_sun.x, to_sun.y, to_sun.z, core::dot(turned(crown.center, h), to_sun)};
    if (crown.outline.empty()) return frame;
    Vec4 box{1.0e9f, 1.0e9f, -1.0e9f, -1.0e9f};
    for (const Vec3& p : crown.outline) {
        const Vec3 q = turned(p, h);
        const float x = core::dot(q, right);
        const float y = core::dot(q, up);
        box = Vec4{std::min(box.x, x), std::min(box.y, y), std::max(box.z, x), std::max(box.w, y)};
    }
    // Un margen: el contorno sale de 200 direcciones, y en el borde de la imagen
    // tiene que quedar luz entera (el muestreo repite el borde).
    const float margin = 0.03f * std::max(box.z - box.x, box.w - box.y) + 0.05f;
    frame.box = Vec4{box.x - margin, box.y - margin, box.z + margin, box.w + margin};
    return frame;
}

void FoliageSilhouettes::bake(const vk::raii::CommandBuffer& cmd, std::uint32_t layer, const Mesh& mesh) const {
    const Frame& frame = frames_[layer];
    const vk::Rect2D area{{0, 0}, {size_, size_}};
    // Sin hojas: toda la luz, y el relieve en la espalda de la copa.
    const float back = -0.5f * (frame.box.z - frame.box.x);
    std::array<vk::RenderingAttachmentInfo, 2> targets{};
    for (vk::RenderingAttachmentInfo& target : targets) {
        target.imageLayout = vk::ImageLayout::eColorAttachmentOptimal;
        target.loadOp = vk::AttachmentLoadOp::eClear;
        target.storeOp = vk::AttachmentStoreOp::eStore;
    }
    targets[0].imageView = *images_->light.layers[layer];
    targets[0].clearValue = vk::ClearValue{vk::ClearColorValue{std::array<float, 4>{1.0f, 1.0f, 1.0f, 1.0f}}};
    targets[1].imageView = *images_->relief.layers[layer];
    targets[1].clearValue = vk::ClearValue{vk::ClearColorValue{std::array<float, 4>{back, 0.0f, 0.0f, 0.0f}}};
    vk::RenderingInfo rendering{};
    rendering.renderArea = area;
    rendering.layerCount = 1;
    rendering.setColorAttachments(targets);
    compat::beginRendering(cmd, rendering);
    if (!crowns_[layer / yaws_].outline.empty()) {
        cmd.setViewport(0, vk::Viewport{0.0f, 0.0f, static_cast<float>(size_), static_cast<float>(size_), 0.0f, 1.0f});
        cmd.setScissor(0, area);
        const Heading h = heading(layer, yaws_);
        BakePush push{};
        push.right = Vec4{frame.right.x, frame.right.y, frame.right.z, h.c};
        push.up = Vec4{frame.up.x, frame.up.y, frame.up.z, h.s};
        push.box = Vec4{frame.box.x, frame.box.y, 1.0f / (frame.box.z - frame.box.x), 1.0f / (frame.box.w - frame.box.y)};
        push.sun = frame.sun;
        cmd.pushConstants<BakePush>(*bake_layout_, vk::ShaderStageFlagBits::eVertex, 0, push);
        cmd.drawIndexed(mesh.index_count, 1, mesh.first_index, mesh.vertex_offset, 0);
    }
    compat::endRendering(cmd);
}

void FoliageSilhouettes::update(const vk::raii::CommandBuffer& cmd, const Vec3& to_sun, std::uint64_t revision,
                                const VulkanBuffer& vertices, const VulkanBuffer& indices, std::span<const Mesh> meshes,
                                std::uint64_t used, const vk::raii::DescriptorSet& tree_set) {
    using Stage = vk::PipelineStageFlagBits2;
    using Access = vk::AccessFlagBits2;
    if (*draw_pipeline_ == nullptr || layers() == 0 || meshes.size() < crowns_.size()) return;
    if (crowns_.size() < 64) used &= (std::uint64_t{1} << crowns_.size()) - 1;
    // Cuales tocan: todas si cambiaron las especies o el sol salto (cinco grados),
    // y si gira poco a poco, las que mas se apartan (de un grado en adelante).
    constexpr float kTurn = 0.99985f;
    constexpr float kJump = 0.9962f;
    constexpr std::uint32_t kMostPerFrame = 6;
    const std::uint32_t per_frame = yaws_ == kYaws ? 2u : kMostPerFrame;  // (mas arboles, con menos triangulos)
    const auto in_use = [&](std::uint32_t layer) { return ((used >> (layer / yaws_)) & 1u) != 0; };
    std::array<std::uint32_t, kMaxLayers> due{};
    std::uint32_t count = 0;
    bool all = !baked_ || baked_revision_ != revision || (used & ~baked_crowns_) != 0;
    for (std::uint32_t l = 0; l < layers() && !all; ++l) {
        if (!in_use(l)) continue;
        const float same = core::dot(xyz(frames_[l].sun), to_sun);
        all = same < kJump;
        if (same < kTurn) due[count++] = l;
    }
    if (all) {
        count = 0;
        for (std::uint32_t l = 0; l < layers(); ++l) {
            if (in_use(l)) due[count++] = l;
        }
        baked_crowns_ = used;
    } else if (count > per_frame) {
        std::partial_sort(due.begin(), due.begin() + per_frame, due.begin() + count, [&](std::uint32_t a, std::uint32_t b) {
            return core::dot(xyz(frames_[a].sun), to_sun) < core::dot(xyz(frames_[b].sun), to_sun);
        });
        count = per_frame;
    }
    if (count == 0) return;
    if (!images_) createImages();
    baked_ = true;
    baked_revision_ = revision;
    for (std::uint32_t i = 0; i < count; ++i) frames_[due[i]] = frameOf(due[i], to_sun);

    // Los frames de antes aun pueden estar leyendolas (misma cola: basta esperar).
    vk::MemoryBarrier2 read{};
    read.srcStageMask = Stage::eVertexShader;
    read.srcAccessMask = Access::eShaderRead;
    read.dstStageMask = Stage::eTransfer;
    read.dstAccessMask = Access::eTransferWrite;
    compat::pipelineBarrier(cmd, vk::DependencyInfo{}.setMemoryBarriers(read));
    cmd.updateBuffer<std::array<Frame, kMaxLayers>>(*frames_buffer_.handle(), 0, frames_);
    vk::MemoryBarrier2 wrote{};
    wrote.srcStageMask = Stage::eTransfer;
    wrote.srcAccessMask = Access::eTransferWrite;
    wrote.dstStageMask = Stage::eVertexShader;
    wrote.dstAccessMask = Access::eShaderRead;
    compat::pipelineBarrier(cmd, vk::DependencyInfo{}.setMemoryBarriers(wrote));

    // Todas a la vez, o cada una por su lado (las demas siguen como estan).
    const std::uint32_t groups = all ? 1u : count;
    const std::uint32_t layers_each = all ? layers() : 1u;
    const auto first_of = [&](std::uint32_t group) { return all ? 0u : due[group]; };
    const auto barrier = [&](std::uint32_t mip, std::uint32_t mips, Stage from, vk::AccessFlags2 wrote_with,
                             vk::ImageLayout before, Stage to, vk::AccessFlags2 reads, vk::ImageLayout after) {
        std::array<vk::ImageMemoryBarrier2, 2 * kMostPerFrame> both{};
        for (std::uint32_t i = 0; i < groups * 2; ++i) {
            vk::ImageMemoryBarrier2& b = both[i];
            b.srcStageMask = from;
            b.srcAccessMask = wrote_with;
            b.dstStageMask = to;
            b.dstAccessMask = reads;
            b.oldLayout = before;
            b.newLayout = after;
            b.image = (i & 1u) == 0 ? *images_->light.image : *images_->relief.image;
            b.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, mip, mips, first_of(i / 2), layers_each};
        }
        compat::pipelineBarrier(cmd, vk::DependencyInfo{}.setImageMemoryBarrierCount(groups * 2).setPImageMemoryBarriers(both.data()));
    };
    barrier(0, 1, Stage::eFragmentShader, Access::eShaderRead, vk::ImageLayout::eUndefined, Stage::eColorAttachmentOutput,
            Access::eColorAttachmentRead | Access::eColorAttachmentWrite, vk::ImageLayout::eColorAttachmentOptimal);
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *bake_pipeline_);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *bake_layout_, 0, *tree_set, nullptr);
    cmd.bindVertexBuffers(0, *vertices.handle(), {0});
    cmd.bindIndexBuffer(*indices.handle(), 0, vk::IndexType::eUint32);
    for (std::uint32_t i = 0; i < count; ++i) bake(cmd, due[i], meshes[due[i] / yaws_]);

    // Sus mitades: en los mapas lejanos un texel mide decimetros.
    barrier(0, 1, Stage::eColorAttachmentOutput, Access::eColorAttachmentWrite, vk::ImageLayout::eColorAttachmentOptimal,
            Stage::eTransfer, Access::eTransferRead, vk::ImageLayout::eTransferSrcOptimal);
    barrier(1, kMips - 1, Stage::eFragmentShader, Access::eShaderRead, vk::ImageLayout::eUndefined, Stage::eTransfer,
            Access::eTransferWrite, vk::ImageLayout::eTransferDstOptimal);
    for (std::uint32_t m = 1; m < kMips; ++m) {
        const auto half = [&](std::uint32_t mip) { return static_cast<std::int32_t>(size_ >> mip); };
        for (std::uint32_t g = 0; g < groups; ++g) {
            vk::ImageBlit blit{};
            blit.srcSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, m - 1, first_of(g), layers_each};
            blit.dstSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, m, first_of(g), layers_each};
            blit.srcOffsets[1] = vk::Offset3D{half(m - 1), half(m - 1), 1};
            blit.dstOffsets[1] = vk::Offset3D{half(m), half(m), 1};
            for (const Target* target : {&images_->light, &images_->relief}) {
                cmd.blitImage(*target->image, vk::ImageLayout::eTransferSrcOptimal, *target->image,
                              vk::ImageLayout::eTransferDstOptimal, blit, vk::Filter::eLinear);
            }
        }
        barrier(m, 1, Stage::eTransfer, Access::eTransferWrite, vk::ImageLayout::eTransferDstOptimal, Stage::eTransfer,
                Access::eTransferRead, vk::ImageLayout::eTransferSrcOptimal);
    }
    barrier(0, kMips, Stage::eTransfer, Access::eTransferRead, vk::ImageLayout::eTransferSrcOptimal, Stage::eFragmentShader,
            Access::eShaderSampledRead, vk::ImageLayout::eShaderReadOnlyOptimal);
}

void FoliageSilhouettes::bind(const vk::raii::CommandBuffer& cmd, const vk::raii::DescriptorSet& tree_set,
                              const void* push) const {
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *draw_pipeline_);
    const std::array<vk::DescriptorSet, 2> sets = {*tree_set, *images_->set};
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *draw_layout_, 0, sets, nullptr);
    cmd.pushConstants<std::uint8_t>(*draw_layout_, vk::ShaderStageFlagBits::eVertex, 0,
                                    vk::ArrayProxy<const std::uint8_t>(push_bytes_, static_cast<const std::uint8_t*>(push)));
}

}  // namespace cramion::gfx
