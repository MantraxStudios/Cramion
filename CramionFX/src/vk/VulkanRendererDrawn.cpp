// Que modelos dibuja de verdad la vista: lo que queda despues del frustum y de la
// oclusion, leido de los comandos que dejo cull.comp. Solo para medir (orden
// "drawn" de las pruebas del juego).
#include "CramionFX/vk/VulkanCompat.h"
#include "CramionFX/vk/VulkanRenderer.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <map>
#include <tuple>
#include <unordered_map>
#include <unordered_set>

namespace cramion::gfx {

void VulkanRenderer::recordDrawnReport(const vk::raii::CommandBuffer& cmd) {
    if (drawn_report_state_ != 1 || gpu_culling_.clusterCount() == 0 || isolated()) return;
    drawn_report_batches_.clear();
    for (const std::uint32_t b : draw_batch_order_) {
        const DrawBatch& batch = draw_batches_[b];
        if (batch.capacity > 0) drawn_report_batches_.push_back(DrawnBatch{b, batch.model, batch.first_slot, batch.capacity, batch.mesh});
    }
    std::array<vk::DeviceSize, 4> offsets{};
    vk::DeviceSize total = 0;
    const std::array<const VulkanBuffer*, 4> sources = {&gpu_culling_.commands(0), &gpu_culling_.counts(0),
                                                        &gpu_culling_.commands(1), &gpu_culling_.counts(1)};
    for (std::size_t i = 0; i < sources.size(); ++i) {
        offsets[i] = total;
        total += (sources[i]->size() + 15) & ~vk::DeviceSize{15};
    }
    if (drawn_report_buffer_.size() < total) {
        drawn_report_buffer_ = VulkanBuffer{};
        drawn_report_buffer_.create(device_, total, vk::BufferUsageFlagBits::eTransferDst,
                                    vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
    }
    drawn_report_offsets_ = offsets;
    vk::MemoryBarrier2 written{};
    written.srcStageMask = vk::PipelineStageFlagBits2::eComputeShader;
    written.srcAccessMask = vk::AccessFlagBits2::eShaderWrite;
    written.dstStageMask = vk::PipelineStageFlagBits2::eTransfer;
    written.dstAccessMask = vk::AccessFlagBits2::eTransferRead;
    vk::DependencyInfo dependency{};
    dependency.setMemoryBarriers(written);
    compat::pipelineBarrier(cmd, dependency);
    for (std::size_t i = 0; i < sources.size(); ++i) {
        cmd.copyBuffer(*sources[i]->handle(), *drawn_report_buffer_.handle(), vk::BufferCopy{0, offsets[i], sources[i]->size()});
    }
    drawn_report_state_ = 2;
    drawn_report_wait_ = kMaxFramesInFlight + 2;
}

bool VulkanRenderer::drawnReport(std::vector<DrawnModel>& out) {
    if (drawn_report_state_ != 2 || drawn_report_wait_ > 0) return false;
    drawn_report_state_ = 0;
    out.clear();
    const auto* bytes = static_cast<const std::uint8_t*>(drawn_report_buffer_.mapped());
    if (bytes == nullptr) return true;
    std::unordered_map<std::uint32_t, std::uint32_t> draw_of;  // la matriz de cada objeto -> su dibujo
    for (std::uint32_t d = 0; d < actor_draws_.size(); ++d) {
        const ActorDraw& draw = actor_draws_[d];
        if (draw.bone_entries > 0) draw_of[draw.bone_offset + draw.bone_entries - 1] = d;
    }
    struct Command {
        std::uint32_t index_count, second, first_index, fourth, instance;
    };
    static_assert(sizeof(Command) == GpuCulling::kCommandSize);
    std::map<std::tuple<std::uint32_t, std::uint32_t, bool>, std::pair<DrawnModel, std::unordered_set<std::uint32_t>>> models;
    for (std::uint32_t phase = 0; phase < 2; ++phase) {
        for (const DrawnBatch& batch : drawn_report_batches_) {
            std::uint32_t count = 0;
            std::memcpy(&count, bytes + drawn_report_offsets_[phase * 2 + 1] + static_cast<std::size_t>(batch.index) * GpuCulling::kCountSize,
                        sizeof(count));
            if (batch.model >= skinned_models_.size()) continue;
            const SkinnedModel& model = skinned_models_[batch.model];
            for (std::uint32_t i = 0; i < std::min(count, batch.capacity); ++i) {
                Command command{};
                std::memcpy(&command, bytes + drawn_report_offsets_[phase * 2] +
                                          static_cast<std::size_t>(batch.first_slot + i) * GpuCulling::kCommandSize,
                            sizeof(command));
                const auto at = draw_of.find(command.instance);
                const std::uint32_t lod = at != draw_of.end() ? actor_draws_[at->second].lod : 0u;
                auto& [line, instances] = models[{batch.model, lod, batch.mesh}];
                line.model = batch.model;
                line.lod = lod;
                line.lods = model.lodCount();
                line.mesh = batch.mesh;
                ++line.clusters;
                line.triangles += command.index_count / 3;
                instances.insert(command.instance);
                if (at != draw_of.end()) {
                    const ActorDraw& draw = actor_draws_[at->second];
                    const float distance = core::length(draw.bounds_center - camera_position_);
                    line.reach = std::min(line.reach, nearestDistance(draw.bounds_center, draw.bounds_radius, draw.shape, camera_position_));
                    line.nearest = std::min(line.nearest, distance);
                    line.farthest = std::max(line.farthest, distance);
                    line.radius = std::max(line.radius, draw.bounds_radius);
                }
            }
        }
    }
    for (auto& [key, value] : models) {
        value.first.objects = static_cast<std::uint32_t>(value.second.size());
        const SkinnedModel& model = skinned_models_[value.first.model];
        const float reach = std::max(value.first.reach, 0.01f);
        value.first.allowed = post_.lod_pixel_error;
        for (std::uint32_t lod = 0; lod < model.lodCount(); ++lod) {
            std::uint32_t triangles = 0;
            for (const asset::SubMesh& submesh : model.lodSubmeshes(lod)) triangles += submesh.index_count / 3;
            const float error = lod == 0 ? 0.0f : model.lods()[lod - 1].error;
            value.first.levels.emplace_back(triangles, lod_error_per_meter_ > 0.0f
                                                           ? error * post_.lod_pixel_error / (lod_error_per_meter_ * reach)
                                                           : 0.0f);
        }
        out.push_back(value.first);
    }
    std::sort(out.begin(), out.end(), [](const DrawnModel& a, const DrawnModel& b) { return a.triangles > b.triangles; });
    return true;
}

}  // namespace cramion::gfx
