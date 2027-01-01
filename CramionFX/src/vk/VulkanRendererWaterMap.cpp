#include "CramionFX/vk/VulkanCompat.h"
#include "CramionFX/vk/VulkanRenderer.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

// El agua y lo que tiene alrededor (WaterField.h): lo solido de la escena visto
// desde arriba (rocas, postes, muelles, barcas), una vez por ventana, para que
// ni las olas ni las ondas ni el agua misma lo atraviesen. Despues, en computo,
// el mapa del fondo (water_maps.comp) y las ondas (water_ripples.comp).

namespace cramion::gfx {

using core::Vec3;

namespace {
void pipelineBarrier(const vk::raii::CommandBuffer& cmd, const vk::ImageMemoryBarrier2& barrier) {
    vk::DependencyInfo dependency{};
    dependency.setImageMemoryBarriers(barrier);
    compat::pipelineBarrier(cmd, dependency);
}
}  // namespace

void VulkanRenderer::recordWaterField(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index) {
    WaterField& field = water_pass_.field();
    std::vector<WaterField::MapView>& views = field.views();
    std::vector<std::uint32_t> visible;
    for (WaterField::MapView& view : views) {
        if (view.layer >= WaterField::kSolidLayers || !*water_solid_pipeline_) continue;
        using Stage = vk::PipelineStageFlagBits2;
        using Access = vk::AccessFlagBits2;
        const auto readers = Stage::eComputeShader;
        vk::ImageMemoryBarrier2 barrier{};
        barrier.srcStageMask = readers;
        barrier.srcAccessMask = Access::eShaderSampledRead;
        barrier.dstStageMask = Stage::eColorAttachmentOutput;
        barrier.dstAccessMask = Access::eColorAttachmentRead | Access::eColorAttachmentWrite;
        barrier.oldLayout = vk::ImageLayout::eUndefined;
        barrier.newLayout = vk::ImageLayout::eColorAttachmentOptimal;
        barrier.image = field.solidImage();
        barrier.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, view.layer, 1};
        pipelineBarrier(cmd, barrier);

        vk::RenderingAttachmentInfo color{};
        color.imageView = field.solidView(view.layer);
        color.imageLayout = vk::ImageLayout::eColorAttachmentOptimal;
        color.loadOp = vk::AttachmentLoadOp::eClear;
        color.storeOp = vk::AttachmentStoreOp::eStore;
        color.clearValue = vk::ClearValue{vk::ClearColorValue{std::array<float, 4>{0.0f, 0.0f, 0.0f, -1000.0f}}};
        const vk::Extent2D extent{WaterField::kMapSize, WaterField::kMapSize};
        vk::RenderingInfo info{};
        info.renderArea = vk::Rect2D{vk::Offset2D{0, 0}, extent};
        info.layerCount = 1;
        info.setColorAttachments(color);
        compat::beginRendering(cmd, info);
        cmd.setViewport(0, vk::Viewport{0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height), 0.0f, 1.0f});
        cmd.setScissor(0, vk::Rect2D{vk::Offset2D{0, 0}, extent});
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *water_solid_pipeline_);
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *skinned_pass_.shadowLayout(), 0, *skin_sets_[frame_index], nullptr);

        const float texel = view.window.z;
        const float side = texel * static_cast<float>(WaterField::kMapSize);
        const core::Frustum frustum(view.view_projection);
        std::uint32_t bound_model = UINT32_MAX;
        for (std::size_t d = 0; d < actor_draws_.size(); ++d) {
            // Lo que se mueve con huesos o se transparenta no corta el agua. (Y lo que
            // cae lejos de la ventana, fuera por su esfera sin traer su ActorDraw: la
            // caja de abajo no se sale de ella mas que raiz de 3.)
            const DrawLite& lite = draw_lites_[d];
            if ((lite.flags & (kLiteRigid | kLiteSolid | kLiteViewmodel)) != (kLiteRigid | kLiteSolid) || lite.radius < texel * 0.75f) continue;
            const float wide = lite.radius * 1.8f;
            if (lite.center.x + wide < view.window.x || lite.center.x - wide > view.window.x + side ||
                lite.center.z + wide < view.window.y || lite.center.z - wide > view.window.y + side) {
                continue;
            }
            const ActorDraw& draw = actor_draws_[d];
            const core::Aabb& box = draw.world_box;
            if (box.max.x < view.window.x || box.min.x > view.window.x + side || box.max.z < view.window.y ||
                box.min.z > view.window.y + side) {
                continue;
            }
            // Una barca sube y baja con las olas: su nivel es el del agua que tiene debajo.
            float lift = 0.0f;
            bool floats = false;
            const float middle_x = (box.min.x + box.max.x) * 0.5f;
            const float middle_z = (box.min.z + box.max.z) * 0.5f;
            for (const WaterHull& hull : field.desc().hulls) {
                const float x = middle_x - hull.center.x;
                const float z = middle_z - hull.center.y;
                const float side_v = hull.half_v < 0.0f ? hull.half_u : hull.half_v;
                if (std::abs(x * hull.axis.x + z * hull.axis.y) < hull.half_u && std::abs(z * hull.axis.x - x * hull.axis.y) < side_v) {
                    const float rest = view.plane.x * middle_x + view.plane.y * middle_z + view.plane.z;
                    if (hull.half_u > 1e5f) {
                        // Sin collider: que corte el agua en reposo y tenga el tamano de una barca.
                        const float wide = std::max(box.max.x - box.min.x, box.max.z - box.min.z);
                        const float narrow = std::min(box.max.x - box.min.x, box.max.z - box.min.z);
                        // Solo en el mapa cercano, que se rehace cada frame: puede ir navegando.
                        floats = view.layer == 0 && narrow > 0.8f && wide < 12.0f && box.min.y < rest - 0.1f && box.max.y > rest + 0.05f;
                    } else {
                        // Lo que hay por debajo de la quilla (una roca del fondo) no es de la barca.
                        floats = box.max.y > rest + hull.lift + hull.bottom + 0.05f;
                    }
                    lift = floats ? hull.lift : 0.0f;
                    break;
                }
            }
            // Por encima del nivel del agua en toda su planta: ni lo corta ni es fondo.
            const float level_top = view.plane.z + std::max(view.plane.x * box.min.x, view.plane.x * box.max.x) +
                                    std::max(view.plane.y * box.min.z, view.plane.y * box.max.z);
            if (!floats && box.min.y > level_top + 0.02f) continue;
            const SkinnedModel& model = skinned_models_[draw.model];
            const auto& submeshes = model.lodSubmeshes(draw.lod);
            visible.clear();
            for (std::uint32_t i = 0; i < submeshes.size(); ++i) {
                // Ni lo transparente ni lo recortado (hojas, rejas) corta el agua.
                const SkinnedModel::Material& material = model.materials()[submeshes[i].material];
                if (material.transparent || material.alpha_masked) continue;
                if (const core::Aabb* piece = submeshBox(draw, i); piece != nullptr && !frustum.intersects(*piece)) continue;
                visible.push_back(i);
            }
            if (visible.empty()) continue;
            GpuSkinnedShadowPush push{};
            push.light_model_view_projection = view.view_projection * draw.transform;
            push.bone_offset = draw.bone_offset;
            const core::Mat4& t = draw.transform;
            const Vec3 x{t.m[0][0], t.m[0][1], t.m[0][2]};
            const Vec3 y{t.m[1][0], t.m[1][1], t.m[1][2]};
            const Vec3 z{t.m[2][0], t.m[2][1], t.m[2][2]};
            push.flags = core::dot(core::cross(x, y), z) < 0.0f ? 1u : 0u;  // escala negativa: las caras se dan la vuelta
            push.camera_model = view.range;
            push.camera_model.z = lift;
            push.camera_model.w = floats ? 1.0f : 0.0f;
            cmd.pushConstants<GpuSkinnedShadowPush>(*skinned_pass_.shadowLayout(), skinned_pass_.shadowPushStages(), 0, push);
            if (draw.model != bound_model || draw.morph != UINT32_MAX) {
                bindActorVertices(cmd, frame_index, draw, model);
                cmd.bindIndexBuffer(*model.indices(draw.lod).handle(), 0, vk::IndexType::eUint32);
                bound_model = draw.morph != UINT32_MAX ? UINT32_MAX : draw.model;
            }
            std::uint32_t first = 0;
            std::uint32_t count = 0;
            const auto flush = [&] {
                if (count > 0) cmd.drawIndexed(count, 1, first, 0, 0);
                count = 0;
            };
            for (const std::uint32_t i : visible) {
                const asset::SubMesh& submesh = submeshes[i];
                if (count > 0 && first + count == submesh.first_index) {
                    count += submesh.index_count;
                } else {
                    flush();
                    first = submesh.first_index;
                    count = submesh.index_count;
                }
            }
            flush();
        }
        compat::endRendering(cmd);
        view.objects = true;

        barrier.srcStageMask = Stage::eColorAttachmentOutput;
        barrier.srcAccessMask = Access::eColorAttachmentWrite;
        barrier.dstStageMask = readers;
        barrier.dstAccessMask = Access::eShaderSampledRead;
        barrier.oldLayout = vk::ImageLayout::eColorAttachmentOptimal;
        barrier.newLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
        pipelineBarrier(cmd, barrier);
    }
    field.recordMaps(cmd, frame_index);
    field.recordRipples(cmd, frame_index);
}

}  // namespace cramion::gfx
