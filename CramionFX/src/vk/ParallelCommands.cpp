#include "CramionFX/vk/ParallelCommands.h"

#include "CramionFX/core/Parallel.h"
#include "CramionFX/vk/VulkanCompat.h"
#include "CramionFX/vk/VulkanDevice.h"

#include <algorithm>
#include <thread>

namespace cramion::gfx {

void ParallelCommands::create(const VulkanDevice& device) { device_ = &device; }

void ParallelCommands::destroy() {
    for (std::vector<Lane>& lanes : lanes_) lanes.clear();
    device_ = nullptr;
}

void ParallelCommands::begin(std::uint32_t frame) {
    frame_ = frame;
    for (Lane& lane : lanes_[frame_]) {
        if (lane.used == 0) continue;
        lane.pool.reset();
        lane.used = 0;
    }
}

std::size_t ParallelCommands::pieces(std::size_t items, std::size_t grain) const {
    if (!enabled_ || device_ == nullptr || !compat::caps().dynamic_rendering || !core::parallelAvailable()) return 1;
    static const std::size_t threads = std::clamp<std::size_t>(std::thread::hardware_concurrency(), 1, 16);
    return std::clamp<std::size_t>(items / std::max<std::size_t>(grain, 1), 1, threads);
}

void ParallelCommands::record(const vk::raii::CommandBuffer& cmd, const vk::RenderingInfo& info, const Target& target,
                              std::size_t pieces, const Body& body) {
    // Los secundarios de cada tramo, en este hilo (reservar tambien usa su pool).
    std::vector<Lane>& lanes = lanes_[frame_];
    while (lanes.size() < pieces) {
        vk::CommandPoolCreateInfo pool_info{};
        pool_info.flags = vk::CommandPoolCreateFlagBits::eTransient;
        pool_info.queueFamilyIndex = device_->queueFamilies().graphics;
        lanes.emplace_back().pool = vk::raii::CommandPool(device_->handle(), pool_info);
    }
    for (std::size_t p = 0; p < pieces; ++p) {
        Lane& lane = lanes[p];
        if (lane.used < lane.buffers.size()) continue;
        vk::CommandBufferAllocateInfo allocate{};
        allocate.commandPool = *lane.pool;
        allocate.level = vk::CommandBufferLevel::eSecondary;
        allocate.commandBufferCount = 4;
        for (vk::raii::CommandBuffer& buffer : vk::raii::CommandBuffers(device_->handle(), allocate)) {
            lane.buffers.push_back(std::move(buffer));
        }
    }

    vk::CommandBufferInheritanceRenderingInfo rendering{};
    rendering.flags = info.flags & ~vk::RenderingFlagBits::eContentsSecondaryCommandBuffers;
    rendering.viewMask = info.viewMask;
    rendering.colorAttachmentCount = target.color_count;
    rendering.pColorAttachmentFormats = target.colors.data();
    rendering.depthAttachmentFormat = target.depth;
    rendering.rasterizationSamples = vk::SampleCountFlagBits::e1;
    vk::CommandBufferInheritanceInfo inheritance{};
    inheritance.pNext = &rendering;
    vk::CommandBufferBeginInfo begin{};
    begin.flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit | vk::CommandBufferUsageFlagBits::eRenderPassContinue;
    begin.pInheritanceInfo = &inheritance;

    recorded_.resize(pieces);
    core::parallelFor(pieces, 1, [&](std::size_t first, std::size_t last) {
        for (std::size_t p = first; p < last; ++p) {
            const vk::raii::CommandBuffer& out = lanes[p].buffers[lanes[p].used];
            out.begin(begin);
            body(out, p);
            out.end();
            recorded_[p] = *out;
        }
    });
    for (std::size_t p = 0; p < pieces; ++p) ++lanes[p].used;

    vk::RenderingInfo opened = info;
    opened.flags |= vk::RenderingFlagBits::eContentsSecondaryCommandBuffers;
    cmd.beginRendering(opened);
    cmd.executeCommands(recorded_);
    cmd.endRendering();
}

}  // namespace cramion::gfx
