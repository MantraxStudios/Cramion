// VulkanRenderer: geometria virtualizada (VirtualGeometry.h). Que modelos la usan,
// pedir y recoger sus jerarquias y los dibujos de la vista y de las sombras del sol.
// Aparte para no engordar VulkanRenderer.cpp.
//
// Entra lo rigido de muchos triangulos con materiales opacos del shader estandar.
// Siguen con los LODs de siempre los personajes, lo transparente, lo recortado por
// alfa, lo teselado, los shaders del usuario, lo que se esta disolviendo, las luces
// locales, los rayos y las GPU sin mesh shaders. Mientras la jerarquia de un modelo
// se lee o se construye (en otro hilo), tambien.

#include "CramionFX/vk/VulkanRenderer.h"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <utility>

#include "CramionFX/scene/Scene.h"

namespace cramion::gfx {
namespace {

using core::Vec3;
using core::Vec4;

// Error que se deja en las sombras del sol, en texeles de su mapa: el mismo que el de
// los LODs (kCascadeShadowLodTexels en VulkanRenderer.cpp). El shader lo cubre.
constexpr float kVirtualShadowTexels = 0.5f;
// El sesgo de profundidad de sus sombras: el de SkinnedPass::createMeshShadowPipeline, con
// un tope de estos texeles. Sin el, una cara casi de canto a la luz se aleja hasta pasar
// del suelo y deja una mota de luz en mitad de la sombra (cramion_virtual_bench --shadows).
constexpr float kVirtualShadowBias = 0.6f;
constexpr float kVirtualShadowSlopeBias = 1.1f;
constexpr float kVirtualShadowBiasTexels = 4.0f;
// Un modelo que cambia (una malla que se esta editando) espera a estar quieto: no se
// rehace la jerarquia de cada paso.
constexpr auto kEditDelay = std::chrono::milliseconds(250);
// Con la memoria de video casi llena no se sube nada mas; se vuelve a mirar luego.
constexpr double kMemoryLimit = 0.92;
constexpr auto kMemoryDelay = std::chrono::seconds(2);

// Los ejes de una matriz miden lo mismo (al 1 %): los conos de normales valen.
bool uniformScale(const core::Mat4& t, Vec3 (&columns)[3]) {
    float scales[3];
    for (int c = 0; c < 3; ++c) {
        columns[c] = Vec3{t.m[c][0], t.m[c][1], t.m[c][2]};
        scales[c] = core::length(columns[c]);
    }
    return scales[0] > 1e-6f && std::abs(scales[0] - scales[1]) < scales[0] * 0.01f &&
           std::abs(scales[0] - scales[2]) < scales[0] * 0.01f;
}

// El volumen (con signo) de los ejes: negativo, en espejo.
float handedness(const core::Mat4& t) {
    const Vec3 x{t.m[0][0], t.m[0][1], t.m[0][2]}, y{t.m[1][0], t.m[1][1], t.m[1][2]}, z{t.m[2][0], t.m[2][1], t.m[2][2]};
    return core::dot(core::cross(x, y), z);
}

}  // namespace

void VulkanRenderer::setVirtualGeometryOverrides(int enabled, float pixel_error) {
    virtual_override_ = std::clamp(enabled, -1, 1);
    virtual_error_override_ = std::isfinite(pixel_error) ? std::max(pixel_error, 0.0f) : 0.0f;
}

bool VulkanRenderer::virtualGeometryEnabled() const {
    if (!virtual_geometry_.created()) return false;
    return virtual_override_ >= 0 ? virtual_override_ != 0 : user_graphics_.virtual_geometry;
}

float VulkanRenderer::virtualPixelError() const {
    if (!post_.lods) return 0.0f;  // "LODs automaticos" apagado: todo el detalle
    const float chosen = virtual_error_override_ > 0.0f ? virtual_error_override_ : user_graphics_.virtual_pixel_error;
    // Lo que el presupuesto adaptativo y la gama le suben a los LODs, tambien aqui.
    const float bias = std::max(post_.lod_pixel_error, 0.05f) / std::max(user_post_.lod_pixel_error, 0.05f);
    return (std::isfinite(chosen) ? std::clamp(chosen, 0.25f, 8.0f) : 1.0f) * bias;
}

bool VulkanRenderer::virtualMaterial(const SkinnedModel::Material& material) const {
    return !material.transparent && material.opaque_albedo && material.base_color.w >= 1.0f &&
           material.surface_shader < 0 && !tessellatedMaterial(material);
}

// --- Las jerarquias de los modelos ---

void VulkanRenderer::dropVirtualModel(VirtualModel& state) {
    if (state.request) {
        state.request->cancel.store(true);
        state.request.reset();
    }
    if (state.set) {
        std::vector<std::shared_ptr<const void>> retired;
        retired.push_back(std::move(state.set));
        device_.retireAfterGpu(std::move(retired));
        state.set.reset();
    }
    state.wanted = false;
    state.any = state.all = false;
    state.drawn.clear();
    state.by_material.clear();
}

void VulkanRenderer::releaseVirtualModels() {
    for (VirtualModel& state : virtual_models_) dropVirtualModel(state);
    virtual_models_.clear();
    virtual_instances_.clear();
}

// Un modelo nuevo o que cambio: si puede ir asi, se pide su jerarquia.
void VulkanRenderer::examineVirtualModel(std::uint32_t index) {
    VirtualModel& state = virtual_models_[index];
    const SkinnedModel& model = skinned_models_[index];
    const bool first = !state.known;
    state.known = true;
    state.revision = modelRevision(index);

    std::vector<std::uint8_t> opaque(model.materials().size(), 0);
    std::uint64_t triangles = 0;
    state.used.clear();
    if (model.rigid()) {
        for (std::size_t m = 0; m < opaque.size(); ++m) opaque[m] = virtualMaterial(model.materials()[m]) ? 1 : 0;
        for (const asset::SubMesh& submesh : model.submeshes()) {
            if (submesh.material >= opaque.size()) continue;
            if (std::find(state.used.begin(), state.used.end(), submesh.material) == state.used.end()) {
                state.used.push_back(submesh.material);
            }
            if (opaque[submesh.material] != 0) triangles += submesh.index_count / 3;
        }
    }
    // El streaming de texturas rehace el modelo con los mismos vertices (compartidos):
    // la jerarquia que habia, o la que se esta haciendo, vale.
    const std::shared_ptr<VulkanBuffer>& vertices = model.sharedVertices();
    if (!first && vertices && opaque == state.opaque && state.vertices.lock() == vertices) return;
    dropVirtualModel(state);
    state.opaque = std::move(opaque);
    state.vertices = vertices;
    if (!vertices || triangles < asset::kMinVirtualTriangles) return;
    state.wanted = true;
    state.since = std::chrono::steady_clock::now();
    if (!first) state.since += kEditDelay;
}

void VulkanRenderer::updateVirtualModels(const scene::Scene& scene) {
    if (!virtualGeometryEnabled()) {
        if (!virtual_models_.empty()) releaseVirtualModels();
        return;
    }
    virtual_models_.resize(skinned_models_.size());
    // Donde no se dibuja con mallas no se piden mas; las que hay esperan a la vuelta.
    const bool usable = meshGeometryAllowed();
    const auto now = std::chrono::steady_clock::now();
    int memory = -1;  // aun sin mirar
    for (std::uint32_t i = 0; i < virtual_models_.size(); ++i) {
        VirtualModel& state = virtual_models_[i];
        if (!state.known || state.revision != modelRevision(i)) examineVirtualModel(i);
        state.any = state.all = false;
        if (state.wanted && usable && now >= state.since && i < scene.models().size()) {
            if (memory < 0) {
                std::uint64_t used = 0;
                std::uint64_t budget = 0;
                const bool known = device_.videoMemory(used, budget) && budget > 0;
                memory = known && static_cast<double>(used) > static_cast<double>(budget) * kMemoryLimit ? 0 : 1;
            }
            if (memory == 0) {
                state.since = now + kMemoryDelay;
            } else {
                state.wanted = false;
                asset::ClusterSource source = asset::virtualizableSource(*scene.models()[i], state.opaque);
                if (!source.submeshes.empty()) state.request = virtual_geometry_.request(std::move(source));
            }
        }
        if (state.request) {
            const VirtualMeshRequest::State step = state.request->state.load(std::memory_order_acquire);
            if (step == VirtualMeshRequest::State::Failed) {
                state.request.reset();  // con sus LODs de siempre
            } else if (step == VirtualMeshRequest::State::Ready && state.request->mesh->uploaded()) {
                state.set = virtual_geometry_.bind(state.request->mesh, state.vertices.lock());
                state.request.reset();
            }
        }
        if (!state.set) continue;
        // Los materiales se editan en vivo (un color con alfa, otro shader): cada frame.
        const std::vector<SkinnedModel::Material>& materials = skinned_models_[i].materials();
        const std::vector<asset::HierarchyMaterial>& list = state.set->mesh->materials;
        state.drawn.assign(list.size(), 0);
        state.by_material.assign(materials.size(), 0);
        for (std::size_t h = 0; h < list.size(); ++h) {
            const std::uint32_t m = list[h].material;
            if (m >= materials.size() || !virtualMaterial(materials[m])) continue;
            state.drawn[h] = 1;
            state.by_material[m] = 1;
            state.any = true;
        }
        state.all = state.any && std::all_of(state.used.begin(), state.used.end(), [&](std::uint32_t m) {
                        return m < state.by_material.size() && state.by_material[m] != 0;
                    });
    }
}

VulkanRenderer::VirtualGeometryStats VulkanRenderer::virtualGeometryStats() const {
    VirtualGeometryStats stats;
    stats.view = virtual_view_stats_;
    std::vector<const VirtualMesh*> meshes;
    const bool usable = meshGeometryAllowed();
    for (const VirtualModel& state : virtual_models_) {
        if (state.request || (state.wanted && usable)) ++stats.pending;
        if (state.set) meshes.push_back(state.set->mesh.get());
    }
    // Las variantes de material de un modelo comparten la jerarquia.
    std::sort(meshes.begin(), meshes.end());
    meshes.erase(std::unique(meshes.begin(), meshes.end()), meshes.end());
    stats.meshes = static_cast<std::uint32_t>(meshes.size());
    for (const VirtualMesh* mesh : meshes) {
        stats.mesh_triangles += mesh->source_triangles;
        stats.mesh_bytes += mesh->gpu_bytes;
        stats.source_bytes += mesh->source_bytes;
    }
    return stats;
}

// --- La vista ---

void VulkanRenderer::collectVirtualDraws() {
    virtual_instances_.clear();
    if (virtual_models_.empty()) return;
    // (La lista conservada sabe cuales son sin mirar los demas.)
    const bool listed = persistentVirtualDraws(virtual_draws_scratch_);
    const std::size_t count = listed ? virtual_draws_scratch_.size() : actor_draws_.size();
    for (std::size_t i = 0; i < count; ++i) {
        const ActorDraw& draw = actor_draws_[listed ? virtual_draws_scratch_[i] : i];
        if (!draw.virtual_drawn) continue;
        const VirtualModel& state = virtual_models_[draw.model];
        VirtualGeometry::Instance& item = virtual_instances_.emplace_back();
        item.model = draw.model;
        item.set = state.set.get();
        item.drawn = &state.drawn;
        item.slot = draw.bone_offset + draw.bone_entries - 1;  // su matriz de mundo, detras de sus huesos
        item.to_world = bone_staging_[item.slot];
        item.box = draw.world_box;
        item.scale = draw.max_scale;
        Vec3 columns[3];
        item.uniform = uniformScale(item.to_world, columns);
        item.mirrored = handedness(item.to_world) < 0.0f;
    }
}

bool VulkanRenderer::prepareVirtualView(std::uint32_t frame_index, bool occlusion) {
    if (!virtual_geometry_.created()) return false;
    VirtualGeometry::View view;
    view.view_projection = current_jittered_view_projection_;
    view.camera = camera_position_;
    view.forward = Vec3{-camera_view_.m[0][2], -camera_view_.m[1][2], -camera_view_.m[2][2]};
    // VR: los dos ojos, con el detalle de la cabeza.
    view.lod_camera = xr_view_frame_ && !capturing_ ? virtual_lod_camera_ : camera_position_;
    view.near_plane = std::max(camera_near_any_, 1e-4f);
    view.orthographic = camera_orthographic_;
    const vk::Extent2D extent = gbuffer_.extent();
    view.pixels_per_unit =
        std::abs(camera_projection_.m[1][1]) * 0.5f * static_cast<float>(std::max(extent.height, 1u));
    view.pixel_error = virtualPixelError();
    if (capturing_) {
        // Una cara de la sonda se dibuja al tamano de la pantalla y se reduce al del cubo.
        const auto side = static_cast<float>(std::min(extent.width, extent.height));
        view.pixel_error *= std::clamp(side / static_cast<float>(ReflectionProbe::kSize), 1.0f, 8.0f);
    }
    view.two_phases = occlusion;
    view.previous_hiz = occlusion && hiz_ready_;
    view.hiz_view_projection = hiz_view_projection_;
    view.hiz_view = gpu_culling_.hizView();
    view.hiz_sampler = gpu_culling_.hizSampler();
    const SceneDrawMode mode = drawModeNow();
    view.debug_view = mode == SceneDrawMode::VirtualClusters ? 1u : mode == SceneDrawMode::VirtualLevels ? 2u : 0u;
    view.main = !isolated();
    // (Con otra mascara de capas, lo dibuja todo drawCpuActors.)
    return virtual_geometry_.prepare(frame_index, view,
                                     layer_override_ ? std::span<const VirtualGeometry::Instance>{}
                                                     : std::span<const VirtualGeometry::Instance>{virtual_instances_});
}

void VulkanRenderer::drawVirtualGeometry(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index,
                                         std::uint32_t phase) {
    const std::vector<VirtualGeometry::Batch>& batches = virtual_geometry_.batches();
    if (batches.empty()) return;
    const SceneDrawMode mode = drawModeNow();
    const bool debug = mode == SceneDrawMode::VirtualClusters || mode == SceneDrawMode::VirtualLevels;
    const vk::PipelineLayout layout = virtual_geometry_.geometryLayout();
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, virtual_geometry_.geometryPipeline());
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, layout, 0, *skin_sets_[frame_index], nullptr);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, layout, 3, virtual_geometry_.sceneSet(frame_index), nullptr);
    std::uint32_t bound_model = UINT32_MAX;
    std::uint32_t bound_material = UINT32_MAX;
    for (const VirtualGeometry::Batch& batch : batches) {
        const SkinnedModel& model = skinned_models_[batch.model];
        const SkinnedModel::Material& material = model.materials()[batch.material];
        if (batch.model != bound_model) {
            cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, layout, 2, batch.set, nullptr);
            bound_model = batch.model;
            bound_material = UINT32_MAX;
        }
        if (batch.material != bound_material) {
            cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, layout, 1, *model.materialSet(batch.material), nullptr);
            bound_material = batch.material;
        }
        GpuSkinnedPush push{};
        // Donde el raster lleva la matriz del modelo: el lote (virtual_gbuffer.task).
        push.model.m[0][0] = std::bit_cast<float>(virtual_geometry_.listFirst(batch, phase));
        push.model.m[0][1] = std::bit_cast<float>(phase);
        push.base_color = material.base_color;
        push.emissive = material.emissive;
        push.material = material.params;
        push.reflectance = material.reflectance;
        push.flags = 1u | material.shader_flags | (debug ? GpuSkinnedPush::kFlagVertexColor : 0u);
        push.pick_id = material.shading;  // modelo de Disney (skinned.frag)
        cmd.pushConstants<GpuSkinnedPush>(layout,
                                          vk::ShaderStageFlagBits::eTaskEXT | vk::ShaderStageFlagBits::eMeshEXT |
                                              vk::ShaderStageFlagBits::eFragment,
                                          0, push);
        cmd.setCullMode(batch.cull);
        cmd.drawMeshTasksIndirectEXT(virtual_geometry_.args(), virtual_geometry_.argsOffset(batch, phase), 1,
                                     VirtualGeometry::kArgsStride);
    }
}

// --- Las sombras del sol ---

void VulkanRenderer::recordVirtualShadows(const vk::raii::CommandBuffer& cmd, const core::Mat4& light_view_projection,
                                          float texel_world_size) {
    if (virtual_shadow_scratch_.empty()) return;
    // CRAMION_SHADOW_CONE_CULL=0: como en los meshlets (comparar).
    static const bool cone_cull = [] {
        const char* v = std::getenv("CRAMION_SHADOW_CONE_CULL");
        return v == nullptr || v[0] != '0';
    }();
    const vk::PipelineLayout layout = virtual_geometry_.shadowLayout();
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, virtual_geometry_.shadowPipeline());
    const core::Mat4& light = light_view_projection;
    const float depth_per_meter =
        std::sqrt(light.m[0][2] * light.m[0][2] + light.m[1][2] * light.m[1][2] + light.m[2][2] * light.m[2][2]);
    const float bias_limit =
        device_.depthBiasClampSupported() ? kVirtualShadowBiasTexels * texel_world_size * depth_per_meter : 0.0f;
    cmd.setDepthBias(kVirtualShadowBias, bias_limit, kVirtualShadowSlopeBias);
    const VirtualModelSet* bound = nullptr;
    const Vec3 travel = -ibl_to_light_;
    for (const std::uint32_t index : virtual_shadow_scratch_) {
        const ActorDraw& draw = actor_draws_[index];
        const VirtualModel& state = virtual_models_[draw.model];
        const VirtualMesh& mesh = *state.set->mesh;
        const core::Mat4& to_world = bone_staging_[draw.bone_offset + draw.bone_entries - 1];
        if (bound != state.set.get()) {
            cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, layout, 0, state.set->set(), nullptr);
            bound = state.set.get();
        }
        // Todos los texeles de una cascada miden lo mismo: el error que se deja es fijo y
        // la sombra no cambia de detalle al mover la camara.
        const float allowed =
            post_.lods ? texel_world_size * kVirtualShadowTexels / std::max(draw.max_scale, 1e-6f) : 0.0f;
        Vec3 columns[3];
        const bool uniform = uniformScale(to_world, columns);
        const Vec3 direction{core::dot(columns[0], travel), core::dot(columns[1], travel), core::dot(columns[2], travel)};
        const float length = core::length(direction);
        GpuVirtualShadowPush push{};
        push.model_view_projection = light_view_projection * to_world;
        push.light_direction = length > 0.0f ? Vec4{direction.x / length, direction.y / length, direction.z / length, allowed}
                                             : Vec4{0.0f, 0.0f, 0.0f, allowed};
        // Cerrada y entera: basta con las caras que miran a la luz. Vistas desde ella giran
        // como en la malla si la matriz conserva la orientacion (aqui la z crece hacia dentro
        // y la y hacia abajo), y al reves si no.
        const bool solid = cone_cull && mesh.closed && bias_limit > 0.0f &&
                           std::all_of(state.drawn.begin(), state.drawn.end(), [](std::uint8_t drawn) { return drawn != 0; });
        push.flags = solid && uniform && length > 0.0f ? 1u : 0u;
        const float orientation = handedness(push.model_view_projection);
        cmd.setCullMode(!solid || !(std::abs(orientation) > 0.0f) ? vk::CullModeFlagBits::eNone
                        : orientation > 0.0f                      ? vk::CullModeFlagBits::eBack
                                                                  : vk::CullModeFlagBits::eFront);
        for (std::size_t m = 0; m < mesh.materials.size(); ++m) {
            if (state.drawn[m] == 0) continue;
            const asset::HierarchyMaterial& material = mesh.materials[m];
            const std::uint32_t nodes = mesh.shadowNodesNeeded(material, allowed);
            constexpr std::uint32_t kMaxTasks = 65535;  // maxTaskWorkGroupCount
            for (std::uint32_t first = 0; first < nodes; first += kMaxTasks) {
                push.first_node = material.first_node + first;
                cmd.pushConstants<GpuVirtualShadowPush>(
                    layout, vk::ShaderStageFlagBits::eTaskEXT | vk::ShaderStageFlagBits::eMeshEXT, 0, push);
                cmd.drawMeshTasksEXT(std::min(nodes - first, kMaxTasks), 1, 1);
                ++shadow_draw_calls_;
            }
        }
    }
}

core::Mat4 VulkanRenderer::depthTestTransform(const ActorDraw& draw) const {
    if (!draw.virtual_drawn) return draw.transform;
    // lod_error_per_meter_: lo que la malla dibujada puede separarse de la real por
    // metro de distancia. El doble, porque la comparada tambien puede ser un LOD.
    const float k = std::min(2.0f * lod_error_per_meter_, 0.1f);
    if (camera_orthographic_) {
        const Vec3 back{camera_view_.m[0][2] * k, camera_view_.m[1][2] * k, camera_view_.m[2][2] * k};
        return core::translate(back) * draw.transform;
    }
    const float s = 1.0f - k;
    return core::translate(camera_position_) * core::scale(Vec3{s, s, s}) * core::translate(-camera_position_) *
           draw.transform;
}

}  // namespace cramion::gfx
