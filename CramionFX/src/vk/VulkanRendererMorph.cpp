// VulkanRenderer: formas de mezcla (morph targets / blend shapes) en la GPU.
// Aparte para no engordar VulkanRenderer.cpp:
//
//   - updateActors apunta cada actor con algun peso distinto de 0
//     (scene::Actor::blend_weights) como una instancia deformada: una region
//     propia en el buffer de vertices por instancia de su hueco de frame. Sin
//     formas, o con todos los pesos a 0, no hay nada (coste cero) y el actor
//     se dibuja con los vertices compartidos de su modelo, como siempre;
//   - morph.comp escribe en esa region los vertices de reposo con sus formas
//     (antes de las sombras, la geometria y rt_skin.comp de la escena de
//     rayos) y, para los vectores de movimiento, la posicion con los pesos del
//     frame anterior en una region del buffer de huesos (skinned.vert la lee
//     con kFlagMorphMotion desde gl_InstanceIndex);
//   - los dibujos de esos actores (G-buffer, sombras, vidrio, contornos y
//     picking) enlazan su region en vez del buffer del modelo. Sus LODs
//     comparten los vertices, asi que valen tal cual;
//   - sin compute (modo compatible de los moviles, o si morph.comp no se pudo
//     crear) la misma cuenta se hace en la CPU (asset::applyPackedBlendShapes)
//     sobre un buffer visible desde la CPU, sin vectores de movimiento de las
//     formas.
//
// Todo va por hueco de frame: la captura de la sonda de reflexion (su propio
// hueco, kProbeFrameSlot) escribe y deforma los suyos en medio del frame de
// pantalla sin pisar los de este.

#include "CramionFX/vk/VulkanCompat.h"
#include "CramionFX/vk/VulkanRenderer.h"
#include "CramionFX/scene/Scene.h"

#include <algorithm>
#include <cstring>
#include <iostream>

namespace cramion::gfx {

namespace {

constexpr std::uint32_t kNoMorph = UINT32_MAX;
constexpr vk::DeviceSize kVertexBytes = sizeof(asset::SkinnedVertex);
static_assert(kMaxFramesInFlight <= 32, "un bit por hueco de frame");

}  // namespace

void VulkanRenderer::beginMorph(bool main_view) {
    morph_instances_.clear();
    morph_weight_staging_.clear();
    morph_vertex_count_ = 0;
    morph_previous_vec4_ = 0;
    // Las instancias cambian: ningun hueco vale hasta su writeMorphFrame.
    morph_ready_ = 0;
    morph_pending_ = 0;
    // VR, segundo ojo: los mismos pesos de antes que el primero (como los
    // huesos de antes, stereo_last_world_bones_); si no, partia de los de
    // este frame que acaba de apuntar el primer ojo y no tenia movimiento.
    if (main_view && !xrSecondEye()) {
        morph_last_weights_.swap(morph_next_weights_);
        morph_next_weights_.clear();
    }
}

std::uint32_t VulkanRenderer::addMorphInstance(const scene::Scene& scene, const scene::Actor& actor,
                                               std::uint64_t identity, bool main_view) {
    if (actor.model >= skinned_models_.size() || actor.model >= scene.models().size()) return kNoMorph;
    const SkinnedModel& model = skinned_models_[actor.model];
    if (!model.hasMorph() || !model.uploadReady()) return kNoMorph;
    // Con compute, su set de morph.comp; sin el, su copia en la CPU.
    if (skinned_pass_.morphEnabled() ? model.morphSet() == nullptr : model.morphPacked() == nullptr) return kNoMorph;
    const asset::ModelData* source = scene.models()[actor.model].get();
    if (source == nullptr) return kNoMorph;
    const asset::ModelData& data = *source;
    const std::uint32_t targets = asset::blendShapeTargetCount(data);
    // (Los vertices, los del modelo subido: recargandolo, la escena ya tiene
    // los nuevos y la GPU aun los de antes.)
    if (targets == 0 || targets != model.morphTargetCount() || data.vertices.empty() ||
        data.vertices.size() != model.morphVertexCount()) {
        return kNoMorph;
    }
    const bool any = asset::blendShapeTargetWeights(data, actor.blend_weights.data(), actor.blend_weights.size(),
                                                    morph_targets_scratch_);
    // Los del frame anterior (vista principal): si las formas acaban de volver
    // a 0, este frame aun se deforma (con 0) para que el movimiento de vuelta
    // llegue a los vectores de movimiento.
    const std::vector<float>* before = nullptr;
    if (main_view) {
        const auto it = morph_last_weights_.find(identity);
        if (it != morph_last_weights_.end() && it->second.size() == targets) before = &it->second;
    }
    const bool was_morphed =
        before != nullptr && std::any_of(before->begin(), before->end(), [](float w) { return w != 0.0f; });
    if (!any && !was_morphed) return kNoMorph;

    MorphInstance instance{};
    instance.model = actor.model;
    instance.data = &data;
    instance.vertex_base = morph_vertex_count_;
    instance.vertex_count = static_cast<std::uint32_t>(data.vertices.size());
    instance.targets = targets;
    instance.weight_base = static_cast<std::uint32_t>(morph_weight_staging_.size());
    morph_weight_staging_.insert(morph_weight_staging_.end(), morph_targets_scratch_.begin(),
                                 morph_targets_scratch_.end());
    instance.previous_weight = static_cast<std::uint32_t>(morph_weight_staging_.size());
    const std::vector<float>& previous = before != nullptr ? *before : morph_targets_scratch_;
    morph_weight_staging_.insert(morph_weight_staging_.end(), previous.begin(), previous.end());
    instance.reach = std::max(model.morphReach(morph_targets_scratch_), model.morphReach(previous));
    instance.previous_rel = morph_previous_vec4_;
    morph_vertex_count_ += instance.vertex_count;
    morph_previous_vec4_ += instance.vertex_count;
    if (main_view && any) morph_next_weights_[identity] = morph_targets_scratch_;
    morph_instances_.push_back(instance);
    return static_cast<std::uint32_t>(morph_instances_.size() - 1);
}

void VulkanRenderer::reserveMorphPrevious() {
    // Sin compute no hay posiciones de antes (las formas no llegan a los
    // vectores de movimiento): sin region.
    if (morph_instances_.empty() || !skinned_pass_.morphEnabled()) return;
    const std::size_t first_matrix = bone_staging_.size();
    const std::size_t matrices = (static_cast<std::size_t>(morph_previous_vec4_) + 3) / 4;
    bone_staging_.resize(first_matrix + matrices, core::Mat4::identity());
    const std::uint32_t base = static_cast<std::uint32_t>(first_matrix * 4);
    for (MorphInstance& instance : morph_instances_) instance.previous_base = base + instance.previous_rel;
}

void VulkanRenderer::writeMorphFrame(std::uint32_t frame_index) {
    if (frame_index >= kMaxFramesInFlight) return;
    const std::uint32_t bit = 1u << frame_index;
    morph_ready_ &= ~bit;
    morph_pending_ &= ~bit;
    if (morph_instances_.empty() || morph_vertex_count_ == 0) return;
    const bool gpu = skinned_pass_.morphEnabled();

    // --- Vertices por instancia ---
    // La fence de este hueco ya paso (como el buffer de huesos): se puede
    // recrear sin esperar.
    VulkanBuffer& vertices = morph_vertex_buffers_[frame_index];
    const vk::DeviceSize vertex_bytes = kVertexBytes * static_cast<vk::DeviceSize>(morph_vertex_count_);
    // (1 = en la GPU, 2 = visible desde la CPU: si cambia el camino, otro buffer.)
    const std::uint8_t kind = gpu ? 1 : 2;
    try {
        if (!vertices.isValid() || vertices.size() < vertex_bytes || morph_vertex_kind_[frame_index] != kind) {
            morph_vertex_kind_[frame_index] = 0;
            const vk::DeviceSize capacity =
                std::max<vk::DeviceSize>(vertex_bytes + vertex_bytes / 2, kVertexBytes * 4096);
            if (gpu) {
                vertices.create(device_, capacity,
                                vk::BufferUsageFlagBits::eVertexBuffer | vk::BufferUsageFlagBits::eStorageBuffer,
                                vk::MemoryPropertyFlagBits::eDeviceLocal, "Vertices de las formas de mezcla");
            } else {
                vertices.create(device_, capacity, vk::BufferUsageFlagBits::eVertexBuffer,
                                vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent,
                                "Vertices de las formas de mezcla (CPU)");
            }
            morph_vertex_kind_[frame_index] = kind;
        }
        // --- Pesos (visibles desde la CPU; solo los lee morph.comp) ---
        if (gpu) {
            VulkanBuffer& weights = morph_weight_buffers_[frame_index];
            const vk::DeviceSize weight_bytes = sizeof(float) * std::max<std::size_t>(morph_weight_staging_.size(), 1);
            if (!weights.isValid() || weights.size() < weight_bytes) {
                weights.create(device_, std::max<vk::DeviceSize>(weight_bytes * 2, 4096),
                               vk::BufferUsageFlagBits::eStorageBuffer,
                               vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent,
                               "Pesos de las formas de mezcla");
            }
            weights.write(morph_weight_staging_.data(), sizeof(float) * morph_weight_staging_.size());
        }
    } catch (const std::exception& e) {
        // Sin memoria para los vertices deformados: este frame, la malla base.
        std::cerr << "[Vulkan] Formas de mezcla: " << e.what() << "\n";
        vertices.destroy();
        morph_vertex_kind_[frame_index] = 0;
        return;
    }

    if (!gpu) {
        // Sin compute: la misma cuenta en la CPU, directa al buffer mapeado.
        auto* out = static_cast<asset::SkinnedVertex*>(vertices.mapped());
        if (out == nullptr) return;
        for (const MorphInstance& instance : morph_instances_) {
            const asset::PackedBlendShapes* packed = skinned_models_[instance.model].morphPacked();
            if (packed != nullptr) {
                asset::applyPackedBlendShapes(*instance.data, *packed,
                                              morph_weight_staging_.data() + instance.weight_base,
                                              out + instance.vertex_base);
            } else {
                std::memcpy(out + instance.vertex_base, instance.data->vertices.data(),
                            kVertexBytes * instance.vertex_count);
            }
        }
        morph_ready_ |= bit;
        return;
    }

    // --- Set del frame de morph.comp: pesos, vertices y buffer de huesos ---
    if (!*morph_pool_) {
        const vk::DescriptorPoolSize size{vk::DescriptorType::eStorageBuffer, 3 * kMaxFramesInFlight};
        vk::DescriptorPoolCreateInfo pool_info{};
        pool_info.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet;
        pool_info.maxSets = kMaxFramesInFlight;
        pool_info.setPoolSizes(size);
        morph_pool_ = vk::raii::DescriptorPool(device_.handle(), pool_info);
        const std::vector<vk::DescriptorSetLayout> layouts(kMaxFramesInFlight, *skinned_pass_.morphFrameSetLayout());
        vk::DescriptorSetAllocateInfo alloc{};
        alloc.descriptorPool = *morph_pool_;
        alloc.setSetLayouts(layouts);
        morph_frame_sets_ = vk::raii::DescriptorSets(device_.handle(), alloc);
    }
    if (frame_index >= morph_frame_sets_.size() || !bone_buffers_[frame_index].isValid()) return;
    const std::array<vk::DescriptorBufferInfo, 3> infos = {
        vk::DescriptorBufferInfo{*morph_weight_buffers_[frame_index].handle(), 0, VK_WHOLE_SIZE},
        vk::DescriptorBufferInfo{*vertices.handle(), 0, VK_WHOLE_SIZE},
        vk::DescriptorBufferInfo{*bone_buffers_[frame_index].handle(), 0, VK_WHOLE_SIZE}};
    std::array<vk::WriteDescriptorSet, 3> writes{};
    for (std::uint32_t i = 0; i < writes.size(); ++i) {
        writes[i].dstSet = *morph_frame_sets_[frame_index];
        writes[i].dstBinding = i;
        writes[i].descriptorType = vk::DescriptorType::eStorageBuffer;
        writes[i].setBufferInfo(infos[i]);
    }
    device_.handle().updateDescriptorSets(writes, nullptr);
    morph_ready_ |= bit;
    morph_pending_ |= bit;
}

void VulkanRenderer::recordMorph(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index) {
    if (frame_index >= kMaxFramesInFlight) return;
    const std::uint32_t bit = 1u << frame_index;
    const bool gpu_ready = (morph_ready_ & bit) != 0 && morph_vertex_kind_[frame_index] == 1;
    // La escena de rayos (rt_skin.comp) parte de los vertices deformados de
    // este hueco; sin ellos, de los de reposo.
    if (ray_tracing_.sceneBuilt()) {
        ray_tracing_.setMorphSource(gpu_ready ? *morph_vertex_buffers_[frame_index].handle() : vk::Buffer{});
    }
    if ((morph_pending_ & bit) == 0 || !gpu_ready || !skinned_pass_.morphEnabled()) return;
    morph_pending_ &= ~bit;
    if (morph_instances_.empty() || frame_index >= morph_frame_sets_.size()) return;
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *skinned_pass_.morphPipeline());
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *skinned_pass_.morphLayout(), 1,
                           *morph_frame_sets_[frame_index], nullptr);
    vk::DescriptorSet bound_model{};
    for (const MorphInstance& instance : morph_instances_) {
        const vk::raii::DescriptorSet* set = skinned_models_[instance.model].morphSet();
        if (set == nullptr) continue;
        if (**set != bound_model) {
            cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *skinned_pass_.morphLayout(), 0, **set, nullptr);
            bound_model = **set;
        }
        const std::array<std::uint32_t, 6> push = {instance.vertex_count,    instance.vertex_base,
                                                   instance.weight_base,     instance.previous_weight,
                                                   instance.previous_base,   instance.targets};
        cmd.pushConstants<std::array<std::uint32_t, 6>>(*skinned_pass_.morphLayout(), vk::ShaderStageFlagBits::eCompute,
                                                        0, push);
        cmd.dispatch((instance.vertex_count + 63) / 64, 1, 1);
    }
    // Lo escrito lo leen los vertices (atributos y, las posiciones de antes,
    // el buffer de huesos) y rt_skin.comp.
    vk::MemoryBarrier2 barrier{};
    barrier.srcStageMask = vk::PipelineStageFlagBits2::eComputeShader;
    barrier.srcAccessMask = vk::AccessFlagBits2::eShaderWrite;
    barrier.dstStageMask = vk::PipelineStageFlagBits2::eVertexAttributeInput | vk::PipelineStageFlagBits2::eVertexShader |
                           vk::PipelineStageFlagBits2::eComputeShader;
    barrier.dstAccessMask = vk::AccessFlagBits2::eVertexAttributeRead | vk::AccessFlagBits2::eShaderRead;
    vk::DependencyInfo dependency{};
    dependency.setMemoryBarriers(barrier);
    compat::pipelineBarrier(cmd, dependency);
}

void VulkanRenderer::destroyMorphResources() {
    morph_frame_sets_.clear();
    morph_pool_ = nullptr;
    for (VulkanBuffer& buffer : morph_vertex_buffers_) buffer.destroy();
    morph_vertex_kind_.fill(0);
    for (VulkanBuffer& buffer : morph_weight_buffers_) buffer.destroy();
    morph_instances_.clear();
    morph_ready_ = 0;
    morph_pending_ = 0;
}

void VulkanRenderer::bindActorVertices(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index,
                                       const ActorDraw& draw, const SkinnedModel& model) const {
    if (draw.morph < morph_instances_.size() && frame_index < kMaxFramesInFlight &&
        (morph_ready_ & (1u << frame_index)) != 0) {
        const vk::DeviceSize offset = kVertexBytes * morph_instances_[draw.morph].vertex_base;
        cmd.bindVertexBuffers(0, *morph_vertex_buffers_[frame_index].handle(), {offset});
        return;
    }
    cmd.bindVertexBuffers(0, *model.vertices().handle(), {0});
}

std::uint32_t VulkanRenderer::morphFirstInstance(std::uint32_t frame_index, const ActorDraw& draw) const {
    return morphMotionFlag(frame_index, draw) != 0 ? morph_instances_[draw.morph].previous_base : 0u;
}

std::uint32_t VulkanRenderer::morphMotionFlag(std::uint32_t frame_index, const ActorDraw& draw) const {
    // Solo con los vertices deformados en la GPU (con su region de antes).
    if (draw.morph >= morph_instances_.size() || frame_index >= kMaxFramesInFlight ||
        (morph_ready_ & (1u << frame_index)) == 0 || morph_vertex_kind_[frame_index] != 1) {
        return 0;
    }
    return morph_instances_[draw.morph].previous_base == UINT32_MAX ? 0u : GpuSkinnedPush::kFlagMorphMotion;
}

}  // namespace cramion::gfx
