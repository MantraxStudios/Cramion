#include "CramionFX/vk/WaterSight.h"

#include "CramionFX/vk/VulkanCompat.h"
#include "CramionFX/vk/VulkanDevice.h"
#include "CramionFX/vk/VulkanImage.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace cramion::gfx {
namespace {

using Stage = vk::PipelineStageFlagBits2;
using Access = vk::AccessFlagBits2;

struct GpuBoxes {
    core::Vec4 head{};
    WaterSight::Box boxes[WaterSight::kMaxBoxes]{};
};
static_assert(sizeof(GpuBoxes) == 16 + 32 * WaterSight::kMaxBoxes, "GpuBoxes debe coincidir con water_seen.comp");

// Lo que escribe water_seen.comp: la decision y cuantos pixeles la ven.
struct Answer {
    std::uint32_t seen = 0;
    std::uint32_t pixels = 0;
};

// Parte de la pantalla (16 pixeles a 1600 x 900, y 4).
constexpr float kEnoughToShow = 1.1e-5f;
constexpr float kEnoughToStay = 2.8e-6f;

struct CopyPush {
    std::uint32_t first = 0;
    std::uint32_t levels = 0;
};

void memoryBarrier(const vk::raii::CommandBuffer& cmd, vk::PipelineStageFlags2 src_stage, vk::AccessFlags2 src_access,
                   vk::PipelineStageFlags2 dst_stage, vk::AccessFlags2 dst_access) {
    const vk::MemoryBarrier2 barrier{src_stage, src_access, dst_stage, dst_access};
    vk::DependencyInfo dependency{};
    dependency.setMemoryBarriers(barrier);
    compat::pipelineBarrier(cmd, dependency);
}

}  // namespace

void WaterSight::create(const VulkanDevice& device, std::uint32_t frames_in_flight) {
    destroy();
    if (!device.conditionalRenderingSupported() || frames_in_flight == 0) return;
    using Type = vk::DescriptorType;
    const std::array<Type, 4> look_bindings = {Type::eUniformBuffer, Type::eCombinedImageSampler, Type::eUniformBuffer,
                                               Type::eStorageBuffer};
    ComputePassDesc look{};
    look.shader = "water_seen.comp.spv";
    look.bindings = look_bindings;
    look_pass_.create(device, look);
    const std::array<Type, 5> copy_bindings = {Type::eCombinedImageSampler, Type::eStorageImage, Type::eStorageImage,
                                               Type::eStorageImage, Type::eStorageImage};
    ComputePassDesc copy{};
    copy.shader = "water_scene_copy.comp.spv";
    copy.bindings = copy_bindings;
    copy.push_constant_size = sizeof(CopyPush);
    copy_pass_.create(device, copy);

    const std::array<vk::DescriptorPoolSize, 4> sizes = {{
        {Type::eUniformBuffer, frames_in_flight * 2},
        {Type::eCombinedImageSampler, frames_in_flight + 2},
        {Type::eStorageBuffer, frames_in_flight},
        {Type::eStorageImage, 8},
    }};
    vk::DescriptorPoolCreateInfo pool_info{};
    pool_info.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet;
    pool_info.maxSets = frames_in_flight + 2;
    pool_info.setPoolSizes(sizes);
    pool_ = vk::raii::DescriptorPool(device.handle(), pool_info);
    const auto allocate = [&](const ComputePass& pass, std::uint32_t count) {
        const std::vector<vk::DescriptorSetLayout> layouts(count, *pass.descriptorSetLayout());
        vk::DescriptorSetAllocateInfo info{};
        info.descriptorPool = *pool_;
        info.setSetLayouts(layouts);
        return static_cast<std::vector<vk::raii::DescriptorSet>>(vk::raii::DescriptorSets(device.handle(), info));
    };
    sets_ = allocate(look_pass_, frames_in_flight);
    copy_sets_ = allocate(copy_pass_, 2);

    using Usage = vk::BufferUsageFlagBits;
    using Memory = vk::MemoryPropertyFlagBits;
    seen_.create(device, sizeof(Answer),
                 Usage::eStorageBuffer | Usage::eTransferDst | Usage::eTransferSrc | Usage::eConditionalRenderingEXT,
                 Memory::eDeviceLocal, "agua: se ve");
    boxes_.resize(frames_in_flight);
    answers_.resize(frames_in_flight);
    asked_.assign(frames_in_flight, 0);
    for (std::uint32_t i = 0; i < frames_in_flight; ++i) {
        boxes_[i].create(device, sizeof(GpuBoxes), Usage::eUniformBuffer, Memory::eHostVisible | Memory::eHostCoherent,
                         "agua: donde mirar");
        answers_[i].create(device, sizeof(Answer), Usage::eTransferDst, Memory::eHostVisible | Memory::eHostCoherent,
                           "agua: se vio");
    }
}

void WaterSight::destroy() {
    targets_ = false;
    hidden_frames_ = 0;
    asked_.clear();
    copy_levels_.clear();
    copy_image_ = vk::Image{};
    copy_sets_.clear();
    sets_.clear();
    pool_ = nullptr;
    boxes_.clear();
    answers_.clear();
    seen_.destroy();
    look_pass_.destroy();
    copy_pass_.destroy();
}

void WaterSight::setTargets(const VulkanDevice& device, std::span<const vk::Buffer> cameras, vk::DeviceSize camera_size,
                            vk::Sampler sampler, const VulkanImage& depth, const VulkanImage& scene, const VulkanImage& copy) {
    targets_ = false;
    if (!available() || cameras.size() < sets_.size() || !depth.isValid() || !scene.isValid() || !copy.isValid()) return;
    extent_ = copy.extent();
    levels_ = std::min(copy.mips(), kLevels);
    // (Las vistas viejas se sueltan despues de escribir los sets que las tenian.)
    std::vector<vk::raii::ImageView> views;
    for (std::uint32_t level = 0; level < levels_; ++level) {
        vk::ImageViewCreateInfo info{};
        info.image = *copy.handle();
        info.viewType = vk::ImageViewType::e2D;
        info.format = copy.format();
        info.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, level, 1, 0, 1};
        views.emplace_back(device.handle(), info);
    }
    for (std::size_t i = 0; i < sets_.size(); ++i) {
        const vk::DescriptorBufferInfo camera{cameras[i], 0, camera_size};
        const vk::DescriptorBufferInfo boxes{*boxes_[i].handle(), 0, sizeof(GpuBoxes)};
        const vk::DescriptorBufferInfo seen{*seen_.handle(), 0, sizeof(Answer)};
        const vk::DescriptorImageInfo image{sampler, *depth.view(), compat::depthReadOnlyLayout()};
        std::array<vk::WriteDescriptorSet, 4> writes{};
        for (std::uint32_t b = 0; b < writes.size(); ++b) {
            writes[b].dstSet = *sets_[i];
            writes[b].dstBinding = b;
        }
        writes[0].descriptorType = vk::DescriptorType::eUniformBuffer;
        writes[0].setBufferInfo(camera);
        writes[1].descriptorType = vk::DescriptorType::eCombinedImageSampler;
        writes[1].setImageInfo(image);
        writes[2].descriptorType = vk::DescriptorType::eUniformBuffer;
        writes[2].setBufferInfo(boxes);
        writes[3].descriptorType = vk::DescriptorType::eStorageBuffer;
        writes[3].setBufferInfo(seen);
        device.handle().updateDescriptorSets(writes, nullptr);
    }
    // La primera pasada va de la escena a los niveles 0..3; la segunda, del 3 a los 4..6.
    const auto level = [&](std::uint32_t i) { return *views[std::min(i, levels_ - 1)]; };
    for (std::uint32_t pass = 0; pass < 2; ++pass) {
        const std::uint32_t first = pass * 3;
        const vk::DescriptorImageInfo source =
            pass == 0 ? vk::DescriptorImageInfo{*copy_pass_.sampler(), *scene.view(), vk::ImageLayout::eShaderReadOnlyOptimal}
                      : vk::DescriptorImageInfo{*copy_pass_.sampler(), level(3), vk::ImageLayout::eGeneral};
        std::array<vk::DescriptorImageInfo, 4> targets{};
        for (std::uint32_t i = 0; i < targets.size(); ++i) {
            targets[i] = vk::DescriptorImageInfo{vk::Sampler{}, level(first + i), vk::ImageLayout::eGeneral};
        }
        std::array<vk::WriteDescriptorSet, 5> writes{};
        writes[0].dstSet = *copy_sets_[pass];
        writes[0].descriptorType = vk::DescriptorType::eCombinedImageSampler;
        writes[0].setImageInfo(source);
        for (std::uint32_t i = 0; i < targets.size(); ++i) {
            writes[i + 1].dstSet = *copy_sets_[pass];
            writes[i + 1].dstBinding = i + 1;
            writes[i + 1].descriptorType = vk::DescriptorType::eStorageImage;
            writes[i + 1].setImageInfo(targets[i]);
        }
        device.handle().updateDescriptorSets(writes, nullptr);
    }
    copy_levels_ = std::move(views);
    targets_ = true;
}

void WaterSight::start(const vk::raii::CommandBuffer& cmd, std::uint32_t frame) {
    if (!targets_ || frame >= sets_.size()) return;
    if (asked_[frame] != 0) {
        Answer answer{1, 0};
        std::memcpy(&answer, answers_[frame].mapped(), sizeof(answer));
        hidden_frames_ = answer.seen == 0 ? hidden_frames_ + 1 : 0;
        asked_[frame] = 0;
    } else {
        hidden_frames_ = 0;  // (sin mirar, como si se viera)
    }
    memoryBarrier(cmd, Stage::eConditionalRenderingEXT | Stage::eTransfer, Access::eConditionalRenderingReadEXT | Access::eTransferRead,
                  Stage::eTransfer, Access::eTransferWrite);
    cmd.fillBuffer(*seen_.handle(), 0, sizeof(Answer), 0u);
}

void WaterSight::look(const vk::raii::CommandBuffer& cmd, std::uint32_t frame, const Places& places) {
    if (!targets_ || frame >= sets_.size()) return;
    GpuBoxes data{};
    const std::size_t count = std::min<std::size_t>(places.boxes.size(), kMaxBoxes);
    float top = Places::kNoSea;
    for (std::size_t i = 0; i < count; ++i) {
        data.boxes[i] = places.boxes[i];
        top = std::max(top, places.boxes[i].center.y + places.boxes[i].half.y);
    }
    // Las rendijas de un pixel entre mallas no cuentan. Para dejar de verla, menos
    // que para empezar: en el borde no parpadea.
    const float all = static_cast<float>(extent_.width) * static_cast<float>(extent_.height);
    const float enough = std::max(all * (hidden_frames_ > 0 ? kEnoughToShow : kEnoughToStay), 2.0f);
    data.head = core::Vec4{static_cast<float>(count), top, places.sea, std::ceil(enough)};
    boxes_[frame].write(&data, sizeof(data));

    // La profundidad ya es textura para los fragment: tambien para el compute.
    memoryBarrier(cmd, Stage::eLateFragmentTests | Stage::eFragmentShader | Stage::eTransfer,
                  Access::eDepthStencilAttachmentWrite | Access::eTransferWrite, Stage::eComputeShader,
                  Access::eShaderSampledRead | Access::eShaderStorageRead | Access::eShaderStorageWrite);
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *look_pass_.pipeline());
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *look_pass_.layout(), 0, *sets_[frame], nullptr);
    cmd.dispatch((extent_.width + 31) / 32, (extent_.height + 31) / 32, 1);
    memoryBarrier(cmd, Stage::eComputeShader, Access::eShaderStorageWrite, Stage::eConditionalRenderingEXT | Stage::eTransfer,
                  Access::eConditionalRenderingReadEXT | Access::eTransferRead);
    cmd.copyBuffer(*seen_.handle(), *answers_[frame].handle(), vk::BufferCopy{0, 0, sizeof(Answer)});
    memoryBarrier(cmd, Stage::eTransfer, Access::eTransferWrite, Stage::eHost, Access::eHostRead);
    asked_[frame] = 1;
}

void WaterSight::begin(const vk::raii::CommandBuffer& cmd) const {
    vk::ConditionalRenderingBeginInfoEXT info{};
    info.buffer = *seen_.handle();
    cmd.beginConditionalRenderingEXT(info);
}

void WaterSight::end(const vk::raii::CommandBuffer& cmd) const { cmd.endConditionalRenderingEXT(); }

void WaterSight::copyScene(const vk::raii::CommandBuffer& cmd, std::uint32_t levels) const {
    levels = std::clamp(levels, 1u, levels_);
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *copy_pass_.pipeline());
    const auto run = [&](std::uint32_t pass, std::uint32_t first_level, std::uint32_t written) {
        const CopyPush push{pass == 0 ? 1u : 0u, written};
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *copy_pass_.layout(), 0, *copy_sets_[pass], nullptr);
        cmd.pushConstants<CopyPush>(*copy_pass_.layout(), vk::ShaderStageFlagBits::eCompute, 0, push);
        cmd.dispatch((std::max(extent_.width >> first_level, 1u) + 7) / 8, (std::max(extent_.height >> first_level, 1u) + 7) / 8, 1);
    };
    run(0, 0, std::min(levels - 1, 3u));
    if (levels <= 4) return;
    memoryBarrier(cmd, Stage::eComputeShader, Access::eShaderStorageWrite, Stage::eComputeShader, Access::eShaderSampledRead);
    run(1, 3, std::min(levels - 4, 3u));
}

}  // namespace cramion::gfx
