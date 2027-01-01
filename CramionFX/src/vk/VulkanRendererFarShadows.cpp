// VulkanRenderer: sombras lejanas del sol. Aparte para no engordar
// VulkanRenderer.cpp.
//
// Las cascadas llegan a 100 m (Light > Cascadas); mas alla todo quedaba a pleno
// sol: arboles sin sombra, laderas planas, un monte que no tapaba nada. Una capa
// mas del mapa de sombras, partida en 2 x 2 cuartos, cubre el resto
// (scene/ShadowCascades.h, shaders/far_shadows.glsl):
//   - hasta tres niveles alrededor de la camara, cada uno unas cuatro veces mas
//     grande, con lo que no se mueve: terreno, arboles, casas y bloques. Como
//     estan centrados en la camara, girarla no cambia nada; se redibujan, uno
//     cada pocos frames, al alejarse del centro, girar el sol o cambiar algo
//     dentro;
//   - un cuarto con lo animado (un titan a 300 m), cada frame y solo si lo hay.
//
// Aqui tambien se eligen los arboles de cada mapa del sol (recordFoliageShadowCull).

#include "CramionFX/vk/VulkanCompat.h"
#include "CramionFX/vk/VulkanRenderer.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace cramion::gfx {

using core::Vec3;
using core::Vec4;

namespace {

constexpr float kFarReachMax = 8000.0f;    // m: como mucho hasta aqui
constexpr float kFarAnimatedMax = 1600.0f; // m: lo animado, hasta aqui
// Frames como minimo entre dos redibujos del mismo nivel (por el turno del
// presupuesto) y entre dos cualesquiera: nunca dos en el mismo frame.
constexpr std::uint64_t kFarLevelGap[scene::kFarShadowLevels] = {8, 16, 32};
constexpr std::uint64_t kFarAnyGap = 3;
// Lo que puede girar el sol antes de redibujar cada nivel (grados).
constexpr float kFarSunTurn[scene::kFarShadowLevels] = {0.1f, 0.2f, 0.3f};
// Lo que puede alejarse la camara del centro (parte del radio).
constexpr float kFarMove = 1.0f / 14.0f;
constexpr float kFarMoveUrgent = 0.35f;
// Radio en pantalla (px) desde el que lo rigido que se mueve tiene sombra lejana.
constexpr float kMobileFarPixels = 5.0f;
// A trozos: como mucho estas franjas, y mas o menos cuantos triangulos en cada una.
constexpr std::uint32_t kFarStripsMax = 12;

}  // namespace

bool VulkanRenderer::animatedShadowFar(const Vec3& center, float radius, float texel) const {
    if (radius < 1.5f * texel) return false;
    const float depth = core::dot(center - shadow_view_position_, shadow_view_forward_);
    const float reach = radius * (1.0f + 2.0f * shadow_length_per_meter_) + 1.0f;
    return depth + reach >= cascades_.cascade(scene::kShadowCascadeCount - 1).split_distance * 0.85f;
}

float VulkanRenderer::farShadowContent(const Vec3& from) const {
    float reach = terrain_pass_.farthestShadowDistance(from);
    for (const DrawLite& draw : draw_lites_) {
        if ((draw.flags & (kLiteRigid | kLiteCasts | kLiteMobile)) != (kLiteRigid | kLiteCasts) || draw.radius < 2.0f) continue;
        reach = std::max(reach, core::length(draw.center - from) + std::min(draw.radius, 2000.0f));
    }
    if (!foliage_pass_.empty()) reach = std::max(reach, foliage_pass_.settings().max_distance);
    if (!voxel_pass_.empty()) reach = std::max(reach, 512.0f);
    return reach;
}

void VulkanRenderer::planFarShadows(const scene::Camera& camera, const scene::DirectionalLight& sun, bool sun_cascades) {
    far_due_ = {};
    // Las vistas aisladas (sondas, camaras secundarias) leen lo que haya. Una
    // foto suelta tambien, salvo que este lejos: a un kilometro solo la cubre el
    // nivel mas basto (o ninguno) y salia con los montes a pleno sol.
    if (isolated() || render_texture_target_ >= 0) {
        const bool covered = far_level_count_ > 0 && far_level_valid_[0] &&
                             core::length(camera.position() - far_levels_[0].center) < far_levels_[0].radius * kFarMoveUrgent;
        if (!still_view_ || capturing_ || covered) return;
        far_borrowed_ = true;
        far_level_valid_ = {};
        far_job_.level = -1;
        far_content_next_ = 0;
    }
    const float reach = cascades_.cascade(scene::kShadowCascadeCount - 1).split_distance;
    const auto off = [this]() {
        far_level_count_ = 0;
        far_level_valid_ = {};
        far_job_.level = -1;
        far_animated_on_ = false;
        foliage_pass_.setShadowReach(foliageShadowReach());
    };
    // (Un alcance enorme es el del sol horneado: un solo mapa fijo para todo.)
    if (!shadow_map_.hasFarLayer() || !sun_cascades || !sun.cascades.far_shadows || !user_graphics_.far_shadows ||
        camera.orthographic() || reach > 5000.0f) {
        off();
        return;
    }
    const std::uint64_t now = ++far_frame_;
    const Vec3 position = camera.position();
    const Vec3 light = core::normalize(sun.direction);
    const std::uint32_t tile_size = shadow_map_.farTileSize();

    // --- Hasta donde ---
    if (now >= far_content_next_) {
        far_content_ = farShadowContent(position);
        far_content_next_ = now + 90;
    }
    float far_distance = sun.cascades.far_distance;
    if (far_distance <= 0.0f) {
        // Automatico: lo que haya cargado. A escalones del 25 %, para que andar
        // no cambie el tamano de los niveles.
        if (far_content_ <= reach * 0.85f) {
            off();  // todo cabe en las cascadas (un interior, un nivel pequeno)
            return;
        }
        const float steps = std::ceil(std::log(std::max(far_content_ / reach, 1.0f)) / std::log(1.25f));
        far_distance = reach * std::pow(1.25f, steps);
    }
    const float limit = std::max(std::min(camera.farPlane(), kFarReachMax), reach * 1.5f);
    far_distance = std::clamp(far_distance, reach * 1.5f, limit);
    std::array<float, scene::kFarShadowLevels> radii{};
    far_level_count_ = scene::farShadowRadii(reach, far_distance, radii);
    for (std::uint32_t i = far_level_count_; i < scene::kFarShadowLevels; ++i) far_level_valid_[i] = false;

    // --- Algo grande se movio, entro o salio dentro de un nivel ---
    for (std::size_t s = 0; s < moved_spheres_.size(); ++s) {
        if (moved_sphere_animated_[s]) continue;  // va en su cuarto
        const Vec4& sphere = moved_spheres_[s];
        for (std::uint32_t i = 0; i < far_level_count_; ++i) {
            const scene::FarShadowLevel& level = far_levels_[i];
            if (!far_level_valid_[i] || far_level_stale_[i] || sphere.w < 1.5f * level.texel_world_size) continue;
            const Vec3 offset = Vec3{sphere.x, sphere.y, sphere.z} - level.center;
            const float range = level.radius * 1.5f + sphere.w;
            if (core::dot(offset, offset) < range * range) far_level_stale_[i] = true;
        }
    }

    // --- Que nivel toca ---
    // Mundos de bloques: redibujar todas sus secciones es caro y cambian a
    // menudo; con el path tracing en tiempo real solo los lee el aire.
    const std::uint64_t interval = static_cast<std::uint64_t>(std::max(budget_.farCascadeInterval(), 1u)) *
                                   (voxel_pass_.empty() ? 1u : 4u) * (pathTracingRealtimeNow() ? 2u : 1u);
    const auto redraw = [&](std::uint32_t i) {
        far_levels_[i] = scene::fitFarShadow(position, light, radii[i], tile_size);
        far_level_light_[i] = light;
        far_level_frame_[i] = now;
        far_level_valid_[i] = true;
        far_level_stale_[i] = false;
        far_due_[i] = true;
        far_last_redraw_ = now;
    };
    // --- El que se esta rehaciendo a trozos: su franja de este frame ---
    FarShadowJob& job = far_job_;
    const bool missed = job.draw;  // la de antes no se llego a grabar: otra vez la misma
    job.draw = false;
    if (job.level >= 0 && (static_cast<std::uint32_t>(job.level) >= far_level_count_ || !far_level_valid_[static_cast<std::size_t>(job.level)] ||
                           !shadow_map_.hasFarWork() || job.edges.size() < 2 || job.edges.back() != tile_size ||
                           core::length(position - job.fit.center) > job.fit.radius * kFarMoveUrgent)) {
        job.level = -1;
    }
    if (job.level >= 0) {
        if (!missed) ++job.strip;
        setFarStrip(tile_size);
        if (job.last()) {
            // Con la ultima, el nivel nuevo entero empieza a valer (recordFarStrip lo
            // copia antes de que nadie lo lea). `stale` se queda como este: lo que se
            // haya movido dentro mientras tanto.
            const auto done = static_cast<std::size_t>(job.level);
            far_levels_[done] = job.fit;
            far_level_light_[done] = job.light;
            far_level_frame_[done] = now;
            far_last_redraw_ = now;
        }
    }
    int chosen = -1;
    for (std::uint32_t i = 0; i < far_level_count_; ++i) {
        const scene::FarShadowLevel& level = far_levels_[i];
        const float moved = core::length(position - level.center);
        // Sin dibujar, o la camara salto (otra escena, un teletransporte).
        if (!far_level_valid_[i] || moved > level.radius * kFarMoveUrgent) {
            redraw(i);
            continue;
        }
        if (chosen >= 0 || job.level >= 0 || now - far_level_frame_[i] < kFarLevelGap[i] * interval) continue;
        const float turned = std::cos(kFarSunTurn[i] * std::numbers::pi_v<float> / 180.0f);
        // (La firma del terreno recorre sus trozos: un nivel por frame.)
        if (moved > level.radius * kFarMove || core::dot(light, far_level_light_[i]) < turned ||
            std::abs(level.radius - radii[i]) > radii[i] * 0.01f || far_level_stale_[i] ||
            (now % scene::kFarShadowLevels == i &&
             terrain_pass_.sunShadowSignature(level.light_view_projection, scene::shadowVolume(level, far_level_light_[i]),
                                              level.texel_world_size, sun_shadow_layers_) != far_terrain_signature_[i])) {
            chosen = static_cast<int>(i);
        }
    }
    if (chosen >= 0 && now - far_last_redraw_ >= kFarAnyGap) {
        // A trozos si son muchos triangulos; si no, de una vez.
        const auto i = static_cast<std::uint32_t>(chosen);
        job.edges.clear();
        if (far_slices_ && !isolated() && render_texture_target_ < 0) {
            job.fit = scene::fitFarShadow(position, light, radii[i], tile_size);
            job.light = light;
            job.level = chosen;
            planFarStrips(tile_size);
        }
        if (job.edges.size() > 2 && shadow_map_.createFarWork(device_)) {
            job.strip = 0;
            job.terrain_signature = terrain_pass_.sunShadowSignature(
                job.fit.light_view_projection, scene::shadowVolume(job.fit, light), job.fit.texel_world_size, sun_shadow_layers_);
            far_level_stale_[i] = false;
            setFarStrip(tile_size);
        } else {
            job.level = -1;
            redraw(i);
        }
    }

    // Los arboles se dan sombra a si mismos en los mapas mientras un texel mida
    // menos que un grupo de hojas; mas lejos, la del propio shader de la copa.
    if (foliage_pass_.shadowViewsSupported()) {
        float detailed = reach;
        for (std::uint32_t i = 0; i < far_level_count_; ++i) {
            if (2.0f * radii[i] / static_cast<float>(std::max(tile_size, 1u)) < 0.2f) detailed = std::max(detailed, radii[i]);
        }
        foliage_pass_.setShadowReach(detailed);
    }

    // --- Lo animado: el cuarto mas pequeno que cubre a todos y su sombra ---
    const float pixels_per_unit =
        std::abs(camera.projection().m[1][1]) * 0.5f * static_cast<float>(std::max(render_extent_.height, 1u));
    float need = 0.0f;
    for (const std::uint32_t d : animated_casters_) {
        const DrawLite& draw = draw_lites_[d];
        if ((draw.flags & kLiteShown) == 0 || !scene::layersVisible(draw.layers, sun_shadow_layers_)) {
            continue;
        }
        const float distance = core::length(draw.center - position);
        // Un coche a 600 m no agranda el cuarto: los de cerca perderian detalle por
        // una sombra de tres pixeles.
        if ((draw.flags & kLiteMobile) != 0 && draw.radius * pixels_per_unit < kMobileFarPixels * distance) continue;
        const float wanted = distance + draw.radius * (1.0f + 2.0f * shadow_length_per_meter_);
        const float radius = std::max(wanted, reach * 2.0f);
        if (radius <= std::max(kFarAnimatedMax, reach * 2.0f) &&
            animatedShadowFar(draw.center, draw.radius, 2.0f * radius / static_cast<float>(std::max(tile_size, 1u)))) {
            need = std::max(need, radius);
        }
    }
    const bool was_on = far_animated_on_;
    far_animated_on_ = need > 0.0f;
    if (far_animated_on_) {
        // A saltos del doble, y sin encoger hasta que sobre sitio: con otro
        // tamano la rejilla de texeles es otra y el borde de la sombra salta.
        float radius = reach * 2.0f;
        while (radius < need) radius *= 2.0f;
        if (was_on && far_animated_.radius > radius && need > far_animated_.radius * 0.4f) radius = far_animated_.radius;
        far_animated_ = scene::fitFarShadow(position, light, radius, tile_size);
        far_due_[scene::kFarShadowLevels] = true;
    }
}

void VulkanRenderer::prepareFarShadowLayer(const vk::raii::CommandBuffer& cmd) {
    if (!shadow_map_.hasFarLayer() || far_layer_ready_) return;
    far_layer_ready_ = true;
    const vk::Image image = *shadow_map_.image().handle();
    const vk::ImageSubresourceRange range{vk::ImageAspectFlagBits::eDepth, 0, 1, scene::kFarShadowLayer, 1};
    vk::ImageMemoryBarrier2 barrier{};
    barrier.srcStageMask = vk::PipelineStageFlagBits2::eTopOfPipe;
    barrier.srcAccessMask = vk::AccessFlagBits2::eNone;
    barrier.dstStageMask = vk::PipelineStageFlagBits2::eTransfer;
    barrier.dstAccessMask = vk::AccessFlagBits2::eTransferWrite;
    barrier.oldLayout = vk::ImageLayout::eUndefined;
    barrier.newLayout = vk::ImageLayout::eTransferDstOptimal;
    barrier.image = image;
    barrier.subresourceRange = range;
    vk::DependencyInfo dependency{};
    dependency.setImageMemoryBarriers(barrier);
    compat::pipelineBarrier(cmd, dependency);
    cmd.clearDepthStencilImage(image, vk::ImageLayout::eTransferDstOptimal, vk::ClearDepthStencilValue{1.0f, 0}, range);
    barrier.srcStageMask = vk::PipelineStageFlagBits2::eTransfer;
    barrier.srcAccessMask = vk::AccessFlagBits2::eTransferWrite;
    barrier.dstStageMask = vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eComputeShader;
    barrier.dstAccessMask = vk::AccessFlagBits2::eShaderSampledRead;
    barrier.oldLayout = vk::ImageLayout::eTransferDstOptimal;
    barrier.newLayout = compat::depthReadOnlyLayout();
    compat::pipelineBarrier(cmd, dependency);
}

// Reparte un nivel en franjas con parecido trabajo: por los triangulos de lo que cae
// en cada columna del cuarto. Una sola franja = de una vez.
void VulkanRenderer::planFarStrips(std::uint32_t tile_size) {
    FarShadowJob& job = far_job_;
    constexpr std::size_t kColumns = 64;
    std::array<float, kColumns> cost{};
    const int previous = shadow_cascade_drawing_;
    shadow_cascade_drawing_ = static_cast<int>(scene::kShadowCascadeCount) + job.level;
    const std::vector<std::uint32_t>& casters = shadowCasters(job.fit.texel_world_size, ShadowActors::Static, sun_shadow_layers_);
    shadow_cascade_drawing_ = previous;
    const core::Mat4& m = job.fit.light_view_projection;
    const float half = 0.5f * static_cast<float>(kColumns);
    for (const std::uint32_t d : casters) {
        const DrawLite& lite = draw_lites_[d];
        const float y = m.m[0][1] * lite.center.x + m.m[1][1] * lite.center.y + m.m[2][1] * lite.center.z + m.m[3][1];
        const float size = lite.radius / job.fit.radius;
        if (std::abs(y) > 1.0f + size) continue;
        const float x = m.m[0][0] * lite.center.x + m.m[1][0] * lite.center.y + m.m[2][0] * lite.center.z + m.m[3][0];
        if (std::abs(x) > 1.0f + size) continue;
        const SkinnedModel& model = skinned_models_[lite.model];
        const std::uint32_t lod = shadowLod(model, actor_draws_[d].max_scale, job.fit.texel_world_size * 0.5f);
        std::uint64_t indices = 0;
        for (const asset::SubMesh& submesh : model.lodSubmeshes(lod)) indices += submesh.index_count;
        // (Un dibujo cuesta aunque tenga pocos triangulos.)
        const float triangles = static_cast<float>(indices / 3) + 200.0f;
        const auto column = [&](float v) {
            return static_cast<std::size_t>(std::clamp((v + 1.0f) * half, 0.0f, static_cast<float>(kColumns - 1)));
        };
        const std::size_t first = column(x - size);
        const std::size_t last = column(x + size);
        for (std::size_t c = first; c <= last; ++c) cost[c] += triangles / static_cast<float>(last - first + 1);
    }
    // Terreno, bloques y arboles: no se sabe cuanto, asi que a partes iguales.
    const float per_strip = hardware_.tier == HardwareTier::Ultra || hardware_.tier == HardwareTier::High ? 1.5e6f
                            : hardware_.tier == HardwareTier::Medium                                     ? 8.0e5f
                                                                                                          : 4.0e5f;
    const float rest = (foliage_pass_.empty() ? 0.0f : 4.0f * per_strip) + (voxel_pass_.empty() ? 0.0f : 4.0f * per_strip) +
                       0.25f * per_strip;
    float total = 0.0f;
    for (float& c : cost) {
        c += rest / static_cast<float>(kColumns);
        total += c;
    }
    const auto strips = static_cast<std::uint32_t>(
        std::clamp(std::ceil(total / per_strip), 1.0f, static_cast<float>(kFarStripsMax)));
    job.edges.assign(1, 0u);
    float done = 0.0f;
    for (std::size_t c = 0; c + 1 < kColumns && job.edges.size() < strips; ++c) {
        done += cost[c];
        if (done >= total * static_cast<float>(job.edges.size()) / static_cast<float>(strips)) {
            job.edges.push_back(static_cast<std::uint32_t>((c + 1) * tile_size / kColumns));
        }
    }
    job.edges.push_back(tile_size);
}

// La franja de este frame: el trozo del cuarto, con su propia matriz (lo de fuera se
// descarta como si el mapa solo fuera ella).
void VulkanRenderer::setFarStrip(std::uint32_t tile_size) {
    FarShadowJob& job = far_job_;
    job.draw = true;
    const float from = 2.0f * static_cast<float>(job.edges[job.strip]) / static_cast<float>(tile_size) - 1.0f;
    const float to = 2.0f * static_cast<float>(job.edges[job.strip + 1]) / static_cast<float>(tile_size) - 1.0f;
    const float scale = 2.0f / (to - from);
    const float shift = -(to + from) / (to - from);
    job.strip_view_projection = job.fit.light_view_projection;
    for (int c = 0; c < 4; ++c) {
        float* column = job.strip_view_projection.m[c];
        column[0] = scale * column[0] + shift * column[3];
    }
}

void VulkanRenderer::recordFarStrip(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index) {
    using Stage = vk::PipelineStageFlagBits2;
    using Access = vk::AccessFlagBits2;
    FarShadowJob& job = far_job_;
    const std::uint32_t size = shadow_map_.farTileSize();
    const vk::Image work = *shadow_map_.farWork().handle();
    const auto barrier = [&](vk::Image image, std::uint32_t layer, vk::ImageLayout from, vk::ImageLayout to,
                             vk::PipelineStageFlags2 src_stage, vk::AccessFlags2 src_access, vk::PipelineStageFlags2 dst_stage,
                             vk::AccessFlags2 dst_access) {
        vk::ImageMemoryBarrier2 b{src_stage, src_access, dst_stage, dst_access, from, to};
        b.image = image;
        b.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eDepth, 0, 1, layer, 1};
        vk::DependencyInfo dependency{};
        dependency.setImageMemoryBarriers(b);
        compat::pipelineBarrier(cmd, dependency);
    };
    const vk::PipelineStageFlags2 depth_stages = Stage::eEarlyFragmentTests | Stage::eLateFragmentTests;
    const vk::AccessFlags2 depth_access = Access::eDepthStencilAttachmentWrite | Access::eDepthStencilAttachmentRead;
    // (Tras la primera, lo ya dibujado se queda; la imagen acaba cada vuelta como
    // origen de copia, y la primera franja descarta todo.)
    barrier(work, 0, job.strip == 0 ? vk::ImageLayout::eUndefined : compat::depthAttachmentLayout(),
            compat::depthAttachmentLayout(), job.strip == 0 ? depth_stages | Stage::eTransfer : depth_stages,
            job.strip == 0 ? vk::AccessFlags2(Access::eNone) : vk::AccessFlags2(Access::eDepthStencilAttachmentWrite),
            depth_stages, depth_access);
    const std::uint32_t from = job.edges[job.strip];
    const vk::Rect2D area{vk::Offset2D{static_cast<std::int32_t>(from), 0}, vk::Extent2D{job.edges[job.strip + 1] - from, size}};
    const auto tile = static_cast<std::uint32_t>(job.level);
    drawFarShadowArea(cmd, frame_index, shadow_map_.farWork().view(), area, tile, job.fit, job.light, job.strip_view_projection);
    if (!job.last()) return;

    // Entero: a su cuarto.
    const vk::Image map = *shadow_map_.image().handle();
    barrier(work, 0, compat::depthAttachmentLayout(), vk::ImageLayout::eTransferSrcOptimal, Stage::eLateFragmentTests,
            Access::eDepthStencilAttachmentWrite, Stage::eTransfer, Access::eTransferRead);
    barrier(map, scene::kFarShadowLayer, compat::depthReadOnlyLayout(), vk::ImageLayout::eTransferDstOptimal,
            Stage::eFragmentShader | Stage::eComputeShader, Access::eShaderSampledRead, Stage::eTransfer, Access::eTransferWrite);
    vk::ImageCopy region{};
    region.srcSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eDepth, 0, 0, 1};
    region.dstSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eDepth, 0, scene::kFarShadowLayer, 1};
    region.dstOffset = vk::Offset3D{static_cast<std::int32_t>((tile & 1u) * size), static_cast<std::int32_t>((tile >> 1) * size), 0};
    region.extent = vk::Extent3D{size, size, 1};
    cmd.copyImage(work, vk::ImageLayout::eTransferSrcOptimal, map, vk::ImageLayout::eTransferDstOptimal, region);
    barrier(map, scene::kFarShadowLayer, vk::ImageLayout::eTransferDstOptimal, compat::depthReadOnlyLayout(), Stage::eTransfer,
            Access::eTransferWrite, Stage::eFragmentShader | Stage::eComputeShader, Access::eShaderSampledRead);
    far_terrain_signature_[tile] = job.terrain_signature;
    job.level = -1;
}

void VulkanRenderer::recordFarShadows(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index) {
    const bool tiles = std::any_of(far_due_.begin(), far_due_.end(), [](bool due) { return due; });
    const bool strip = far_job_.draw && far_job_.level >= 0;
    if (!shadow_map_.hasFarLayer() || (!tiles && !strip)) return;
    if (strip) recordFarStrip(cmd, frame_index);
    far_job_.draw = false;
    if (tiles) {
        using Stage = vk::PipelineStageFlagBits2;
        using Access = vk::AccessFlagBits2;
        vk::ImageMemoryBarrier2 barrier{};
        barrier.srcStageMask = Stage::eFragmentShader | Stage::eComputeShader;
        barrier.srcAccessMask = Access::eShaderSampledRead;
        barrier.dstStageMask = Stage::eEarlyFragmentTests | Stage::eLateFragmentTests;
        barrier.dstAccessMask = Access::eDepthStencilAttachmentWrite | Access::eDepthStencilAttachmentRead;
        barrier.oldLayout = compat::depthReadOnlyLayout();
        barrier.newLayout = compat::depthAttachmentLayout();
        barrier.image = *shadow_map_.image().handle();
        barrier.subresourceRange =
            vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eDepth, 0, 1, scene::kFarShadowLayer, 1};
        vk::DependencyInfo dependency{};
        dependency.setImageMemoryBarriers(barrier);
        compat::pipelineBarrier(cmd, dependency);
        for (std::uint32_t tile = 0; tile < scene::kFarShadowTiles; ++tile) {
            if (far_due_[tile]) drawFarShadowTile(cmd, frame_index, tile);
        }
        std::swap(barrier.srcStageMask, barrier.dstStageMask);
        std::swap(barrier.srcAccessMask, barrier.dstAccessMask);
        std::swap(barrier.oldLayout, barrier.newLayout);
        compat::pipelineBarrier(cmd, dependency);
    }
    far_due_ = {};
    markPass(cmd, frame_index, "Sombras lejanas");
}

void VulkanRenderer::drawFarShadowTile(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index, std::uint32_t tile) {
    const bool animated = tile == scene::kFarShadowLevels;
    const scene::FarShadowLevel& level = animated ? far_animated_ : far_levels_[tile];
    const core::Vec3 light = animated ? Vec3{} : far_level_light_[tile];
    const std::uint32_t size = shadow_map_.farTileSize();
    // Solo este cuarto: lo demas de la capa se conserva.
    const vk::Rect2D area{vk::Offset2D{static_cast<std::int32_t>((tile & 1u) * size), static_cast<std::int32_t>((tile >> 1) * size)},
                          vk::Extent2D{size, size}};
    drawFarShadowArea(cmd, frame_index, shadow_map_.cascadeView(scene::kFarShadowLayer), area, tile, level, light,
                      level.light_view_projection);
    if (!animated) {
        far_terrain_signature_[tile] = terrain_pass_.sunShadowSignature(
            level.light_view_projection, scene::shadowVolume(level, light), level.texel_world_size, sun_shadow_layers_);
    }
}

void VulkanRenderer::drawFarShadowArea(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index,
                                       const vk::raii::ImageView& view, const vk::Rect2D& area, std::uint32_t tile,
                                       const scene::FarShadowLevel& level, const Vec3& light,
                                       const core::Mat4& view_projection) {
    const bool animated = tile == scene::kFarShadowLevels;
    vk::RenderingAttachmentInfo depth{};
    depth.imageView = *view;
    depth.imageLayout = compat::depthAttachmentLayout();
    depth.loadOp = vk::AttachmentLoadOp::eClear;
    depth.storeOp = vk::AttachmentStoreOp::eStore;
    depth.clearValue = vk::ClearValue{vk::ClearDepthStencilValue{1.0f, 0}};
    vk::RenderingInfo rendering{};
    rendering.renderArea = area;
    rendering.layerCount = 1;
    rendering.pDepthAttachment = &depth;
    // Con un numero de cascada fuera de las cuatro, los actores no se recortan por
    // el trozo de vista: aqui entra todo lo que cae en el mapa.
    beginSunMap(cmd, frame_index, rendering,
                vk::Viewport{static_cast<float>(area.offset.x), static_cast<float>(area.offset.y),
                             static_cast<float>(area.extent.width), static_cast<float>(area.extent.height), 0.0f, 1.0f},
                area, static_cast<int>(scene::kShadowCascadeCount + tile), view_projection, level.texel_world_size,
                animated ? ShadowActors::Animated : ShadowActors::Static);
    if (!animated) {
        const vk::raii::DescriptorSet& frame_set = skin_sets_[frame_index];
        const scene::SunShadowVolume volume = scene::shadowVolume(level, light);
        terrain_pass_.recordShadow(cmd, frame_index, frame_set, view_projection, false, sun_shadow_layers_, &volume);
        // Los bloques llegan a unos cientos de metros: los dos primeros.
        if (tile < 2 && scene::layersVisible(voxel_layers_, sun_shadow_layers_)) {
            voxel_pass_.recordShadow(cmd, frame_index, frame_set, view_projection, /*sun=*/true,
                                     [&volume](const core::Aabb& box) { return volume.reaches(box); });
        }
        if (scene::layersVisible(foliage_layers_, sun_shadow_layers_)) {
            foliage_pass_.recordShadow(cmd, frame_index, frame_set, view_projection,
                                       static_cast<int>(FoliagePass::kFarShadowView + tile));
        }
    }
    compat::endRendering(cmd);
}

void VulkanRenderer::recordFoliageShadowCull(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index,
                                             bool update_stats) {
    if (foliage_pass_.empty() || !foliage_pass_.shadowViewsSupported()) return;
    std::array<FoliagePass::ShadowView, FoliagePass::kShadowViews> views{};
    const FoliageSettings& settings = foliage_pass_.settings();
    // Con sombras lejanas, cualquier arbol que tape el sol; sin ellas, los que
    // diga su Foliage (shadow_distance, desde la camara).
    // Bajo tierra (una mina), el sol ya lo tapa el terreno: los del monte de
    // encima no anaden nada y tampoco cuentan mas que hasta esa distancia.
    const bool everywhere = far_level_count_ > 0 && terrain_pass_.earthAbove(camera_position_) < 8.0f;
    const float max_distance = everywhere ? 0.0f : settings.shadow_distance;
    const bool casts = sun_cascades_needed_ && scene::layersVisible(foliage_layers_, sun_shadow_layers_);
    const bool cast = casts && (everywhere || settings.shadow_distance > 0.0f);
    // Las copas que se ven muy de cerca, con su malla (en Alto/Ultra, la de
    // detalle). Las demas, con su silueta: a esa distancia un texel suyo (2 cm) ya
    // es menos que un pixel.
    const bool detail = hardware_.tier == HardwareTier::High || hardware_.tier == HardwareTier::Ultra;
    const float close = detail ? 18.0f : 8.0f;
    for (std::uint32_t c = 0; c < scene::kShadowCascadeCount; ++c) {
        FoliagePass::ShadowView& view = views[c];
        view.due = cast && cascade_due_[c];
        view.light_view_projection = rendered_cascades_[c].light_view_projection;
        view.sun = cascadeVolume(c);
        view.max_distance = max_distance;
        view.min_radius = 2.0f * rendered_cascades_[c].texel_world_size;
        view.mesh_level = c < 2 && detail ? 0 : 1;
        view.trunk_level = c < 2 ? 1 : 2;
        view.mesh_distance = close;
        // Solo los que dejan sombra en lo que se ve (con el margen de giro y de
        // paso con el que se redibuja la cascada, como los modelos).
        if (shadow_slices_valid_) {
            view.slice = &shadow_slice_frustums_[c];
            view.light_travel = shadow_light_travel_;
            view.slice_pad = shadow_slice_pad_[c];
            view.slice_lowest = shadow_slice_lowest_[c];
        }
    }
    for (std::uint32_t i = 0; i < scene::kFarShadowLevels; ++i) {
        FoliagePass::ShadowView& view = views[FoliagePass::kFarShadowView + i];
        const bool strip = far_job_.draw && far_job_.level == static_cast<int>(i);
        const scene::FarShadowLevel& level = strip ? far_job_.fit : far_levels_[i];
        view.due = casts && far_level_count_ > 0 && (far_due_[i] || strip);
        view.light_view_projection = strip ? far_job_.strip_view_projection : level.light_view_projection;
        view.sun = scene::shadowVolume(level, strip ? far_job_.light : far_level_light_[i]);
        view.min_radius = level.texel_world_size;
        view.trunk_level = 2;
        view.trunks = level.texel_world_size < 0.45f;
    }
    // Mapa del cielo: desde arriba, los de alrededor.
    FoliagePass::ShadowView& sky = views[FoliagePass::kSkyShadowView];
    sky.due = sky_map_redraw_ && !isolated() && !xrSecondEye();
    sky.light_view_projection = sky_map_view_projection_;
    sky.sun = scene::SunShadowVolume{camera_position_, 1.0e6f, Vec3{0.0f, 1.0f, 0.0f}};
    sky.silhouettes = false;
    sky.mesh_level = 1;
    sky.trunk_level = 2;
    sky.mesh_distance = std::max(settings.lod2_distance * foliage_lod_scale_, 40.0f);
    foliage_pass_.recordShadowCull(cmd, frame_index, camera_position_, views, update_stats);
}

}  // namespace cramion::gfx
