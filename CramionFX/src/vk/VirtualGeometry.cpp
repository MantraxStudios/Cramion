#include "CramionFX/vk/VirtualGeometry.h"

#include "CramionFX/vk/GpuTypes.h"
#include "CramionFX/vk/VulkanCompat.h"
#include "CramionFX/vk/VulkanDevice.h"
#include "CramionFX/vk/VulkanDeviceUpload.h"
#include "CramionFX/vk/VulkanShader.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <exception>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace cramion::gfx {
namespace {

using Stage = vk::PipelineStageFlagBits2;
using Access = vk::AccessFlagBits2;

struct CullPush {
    std::uint32_t phase = 0;
    std::uint32_t first = 0;
    std::uint32_t late_args = 0;
    std::uint32_t pad = 0;
};

constexpr std::uint32_t kStatWords = 8;
// Nodos de un lote: un grupo del task shader por cada uno (maxTaskWorkGroupCount
// es de 65535 como poco).
constexpr std::uint32_t kMaxBatchNodes = 65535;
constexpr std::uint32_t kMaxDispatch = 65535;
// Nodos que se le dan a mirar a la GPU en una vista. Son 36 bytes de listas por
// cada uno; si hicieran falta mas, esa vista se dibuja con algo menos de detalle.
constexpr std::uint64_t kMaxCandidates = 3'000'000;
// "Todo el detalle" (un error de 0 pixeles).
constexpr float kMinPixelError = 1.0e-4f;

constexpr vk::ShaderStageFlags kMeshStages = vk::ShaderStageFlagBits::eTaskEXT | vk::ShaderStageFlagBits::eMeshEXT;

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

std::size_t grown(std::size_t needed, std::size_t minimum) { return std::max(needed + needed / 2, minimum); }

vk::PipelineShaderStageCreateInfo shaderStage(vk::ShaderStageFlagBits stage, const vk::raii::ShaderModule& module) {
    vk::PipelineShaderStageCreateInfo info{};
    info.stage = stage;
    info.module = *module;
    info.pName = "main";
    return info;
}

// Por debajo de lo que dibuja y juega: construir una malla grande no quita el sitio
// a nadie.
void lowerPriority() {
#if defined(_WIN32)
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#endif
}

}  // namespace

// --- La malla en la GPU ---

bool VirtualMesh::uploaded() const { return upload == nullptr || upload->done(); }

namespace {

std::uint32_t countAbove(const std::vector<float>& errors, const asset::HierarchyMaterial& material, float allowed) {
    const auto begin = errors.begin() + material.first_node;
    const auto end = begin + material.node_count;
    return static_cast<std::uint32_t>(std::partition_point(begin, end, [&](float error) { return error > allowed; }) - begin);
}

}  // namespace

std::uint32_t VirtualMesh::nodesNeeded(const asset::HierarchyMaterial& material, float allowed) const {
    return countAbove(parent_errors, material, allowed);
}

std::uint32_t VirtualMesh::shadowNodesNeeded(const asset::HierarchyMaterial& material, float allowed) const {
    return countAbove(parent_shapes, material, allowed);
}

// --- El hilo de las jerarquias ---

struct VirtualGeometry::Worker {
    std::mutex mutex;
    std::condition_variable wake;
    std::deque<std::weak_ptr<VirtualMeshRequest>> queue;
    std::shared_ptr<VirtualMeshRequest> current;
    bool stop = false;
    std::atomic<std::size_t> pending{0};
    // Las que siguen en uso, por su clave (solo las toca el hilo).
    std::unordered_map<std::uint64_t, std::weak_ptr<const VirtualMesh>> meshes;
    // Los pipelines, aparte y a la vez que la primera jerarquia. `pipelines_failed_` solo
    // se mira despues de esperarlo.
    std::thread pipelines;
    bool pipelines_started = false;
    std::thread thread;
};

VirtualGeometry::VirtualGeometry() = default;
VirtualGeometry::~VirtualGeometry() { destroy(); }

std::shared_ptr<VirtualMeshRequest> VirtualGeometry::request(asset::ClusterSource source) {
    auto request = std::make_shared<VirtualMeshRequest>();
    request->source = std::move(source);
    if (!created()) {
        request->state.store(VirtualMeshRequest::State::Failed, std::memory_order_release);
        return request;
    }
    if (!worker_) {
        worker_ = std::make_unique<Worker>();
        worker_->thread = std::thread([this, worker = worker_.get()] { work(*worker); });
    }
    worker_->pending.fetch_add(1);
    {
        const std::lock_guard lock(worker_->mutex);
        worker_->queue.push_back(request);
    }
    worker_->wake.notify_one();
    return request;
}

std::size_t VirtualGeometry::pending() const { return worker_ ? worker_->pending.load() : 0; }

void VirtualGeometry::work(Worker& worker) {
    lowerPriority();
    for (;;) {
        std::shared_ptr<VirtualMeshRequest> request;
        {
            std::unique_lock lock(worker.mutex);
            worker.wake.wait(lock, [&] { return worker.stop || !worker.queue.empty(); });
            if (worker.stop) return;
            request = worker.queue.front().lock();  // (nulo: ya no lo espera nadie)
            worker.queue.pop_front();
            worker.current = request;
        }
        if (request && !request->cancel.load()) {
            std::shared_ptr<const VirtualMesh> mesh;
            try {
                mesh = makeMesh(*request, worker);
            } catch (const std::exception& e) {
                std::cerr << "[Geometria virtual] " << request->source.name << ": " << e.what()
                          << "; se dibuja con sus LODs de siempre\n";
            }
            request->source = asset::ClusterSource{};
            request->mesh = std::move(mesh);
            request->state.store(request->mesh ? VirtualMeshRequest::State::Ready : VirtualMeshRequest::State::Failed,
                                 std::memory_order_release);
        }
        {
            const std::lock_guard lock(worker.mutex);
            worker.current.reset();
        }
        request.reset();
        worker.pending.fetch_sub(1);
    }
}

std::shared_ptr<const VirtualMesh> VirtualGeometry::makeMesh(VirtualMeshRequest& request, Worker& worker) {
    if (!worker.pipelines_started) {
        // Con prioridad normal: la primera vez en un equipo (sin la cache del driver) son
        // segundos, y a la de este hilo, con el procesador ocupado, pasaban del minuto.
        worker.pipelines = std::thread([this] {
            try {
                createPipelines();
            } catch (const std::exception& e) {
                pipelines_failed_ = true;
                std::cerr << "[Geometria virtual] Desactivada: " << e.what() << "\n";
            }
        });
        worker.pipelines_started = true;
    }
    if (!worker.pipelines.joinable() && pipelines_failed_) return nullptr;
    const asset::ClusterSource& source = request.source;
    const std::uint64_t key = asset::clusterSourceKey(source);
    if (const auto it = worker.meshes.find(key); it != worker.meshes.end()) {
        if (std::shared_ptr<const VirtualMesh> alive = it->second.lock()) return alive;
    }
    std::erase_if(worker.meshes, [](const auto& entry) { return entry.second.expired(); });

    const auto start = std::chrono::steady_clock::now();
    asset::ClusterHierarchy hierarchy;
    const std::filesystem::path file = asset::clusterCachePath(key);
    const bool cached = asset::readClusterHierarchy(file, key, hierarchy);
    if (!cached) {
        asset::ClusterBuildOptions options;
        options.threads = std::clamp(std::thread::hardware_concurrency() / 4u, 1u, 4u);
        options.cancel = &request.cancel;
        if (!asset::buildClusterHierarchy(source, options, hierarchy)) return nullptr;
        asset::writeClusterHierarchy(file, key, hierarchy);
    }
    if (hierarchy.empty() || request.cancel.load()) return nullptr;
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    // Quien reciba la malla la dibuja sin mirar nada mas.
    if (worker.pipelines.joinable()) worker.pipelines.join();
    if (pipelines_failed_) return nullptr;

    auto mesh = std::make_shared<VirtualMesh>();
    mesh->materials = hierarchy.materials;
    mesh->parent_errors.reserve(hierarchy.nodes.size());
    for (const asset::HierarchyNode& node : hierarchy.nodes) mesh->parent_errors.push_back(node.parent_error);
    mesh->parent_shapes.reserve(hierarchy.nodes.size());
    for (const std::uint32_t n : hierarchy.shadow_nodes) mesh->parent_shapes.push_back(hierarchy.nodes[n].parentShape());
    mesh->lod_center = hierarchy.lod_center;
    mesh->lod_radius = hierarchy.lod_radius;
    mesh->closed = hierarchy.closed;
    mesh->levels = hierarchy.levels;
    mesh->cluster_count = static_cast<std::uint32_t>(hierarchy.clusters.size());
    mesh->source_triangles = hierarchy.source_triangles;
    mesh->source_vertices = source.vertices.size();
    mesh->source_bytes = source.vertices.size() * sizeof(asset::SkinnedVertex) + source.indices.size() * sizeof(std::uint32_t);
    hierarchy.triangles.resize((hierarchy.triangles.size() + 3) & ~std::size_t{3});  // el shader lee palabras de 4 bytes
    mesh->gpu_bytes = hierarchy.bytes();

    auto batch = std::make_shared<UploadBatch>(*device_);
    const auto upload = [&](const auto& list) {
        return VulkanBuffer::createDeviceLocal(*device_, list.data(), list.size() * sizeof(list[0]),
                                               vk::BufferUsageFlagBits::eStorageBuffer, *batch);
    };
    mesh->clusters = upload(hierarchy.clusters);
    mesh->cluster_vertices = upload(hierarchy.vertices);
    mesh->triangles = upload(hierarchy.triangles);
    mesh->nodes = upload(hierarchy.nodes);
    mesh->shadow_nodes = upload(hierarchy.shadow_nodes);
    mesh->upload = batch->submit();
    worker.meshes[key] = mesh;

    char line[320];
    std::snprintf(line, sizeof(line),
                  "[Geometria virtual] %s: %.2f M triangulos en %u clusteres, %zu nodos y %u niveles; %.1f MB (la malla, %.1f MB); %s en %.2f s",
                  source.name.empty() ? "malla" : source.name.c_str(), static_cast<double>(mesh->source_triangles) / 1.0e6,
                  mesh->cluster_count, hierarchy.nodes.size(), mesh->levels, static_cast<double>(mesh->gpu_bytes) / 1.0e6,
                  static_cast<double>(mesh->source_bytes) / 1.0e6, cached ? "de la cache" : "construida", seconds);
    std::cout << line << std::endl;
    return mesh;
}

std::shared_ptr<VirtualModelSet> VirtualGeometry::bind(std::shared_ptr<const VirtualMesh> mesh,
                                                       std::shared_ptr<VulkanBuffer> vertices) const {
    if (!mesh || !vertices || !vertices->isValid()) return nullptr;
    // El modelo cambio mientras se construia (el nuevo aun no esta en la GPU): sus
    // indices no son los de estos vertices. Se pedira otra vez al llegar.
    if (vertices->size() < mesh->source_vertices * sizeof(asset::SkinnedVertex)) return nullptr;
    auto result = std::make_shared<VirtualModelSet>();
    const vk::DescriptorPoolSize pool_size{vk::DescriptorType::eStorageBuffer, 6};
    vk::DescriptorPoolCreateInfo pool_info{};
    pool_info.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet;
    pool_info.maxSets = 1;
    pool_info.setPoolSizes(pool_size);
    result->pool = vk::raii::DescriptorPool(device_->handle(), pool_info);
    const vk::DescriptorSetLayout layout = *model_layout_;
    vk::DescriptorSetAllocateInfo alloc{};
    alloc.descriptorPool = *result->pool;
    alloc.setSetLayouts(layout);
    result->sets = vk::raii::DescriptorSets(device_->handle(), alloc);
    const std::array<vk::DescriptorBufferInfo, 6> buffers = {
        vk::DescriptorBufferInfo{*vertices->handle(), 0, VK_WHOLE_SIZE},
        vk::DescriptorBufferInfo{*mesh->clusters->handle(), 0, VK_WHOLE_SIZE},
        vk::DescriptorBufferInfo{*mesh->cluster_vertices->handle(), 0, VK_WHOLE_SIZE},
        vk::DescriptorBufferInfo{*mesh->triangles->handle(), 0, VK_WHOLE_SIZE},
        vk::DescriptorBufferInfo{*mesh->nodes->handle(), 0, VK_WHOLE_SIZE},
        vk::DescriptorBufferInfo{*mesh->shadow_nodes->handle(), 0, VK_WHOLE_SIZE}};
    std::array<vk::WriteDescriptorSet, 6> writes{};
    for (std::uint32_t i = 0; i < writes.size(); ++i) {
        writes[i].dstSet = result->set();
        writes[i].dstBinding = i;
        writes[i].descriptorType = vk::DescriptorType::eStorageBuffer;
        writes[i].setBufferInfo(buffers[i]);
    }
    device_->handle().updateDescriptorSets(writes, nullptr);
    result->mesh = std::move(mesh);
    result->vertices = std::move(vertices);
    return result;
}

// --- Creacion ---

void VirtualGeometry::create(const VulkanDevice& device, vk::DescriptorSetLayout frame_set,
                             vk::DescriptorSetLayout material_set, Formats formats) {
    destroy();
    if (!device.meshShaderSupported() || device.compatMode()) return;
    formats_ = std::move(formats);

    using Type = vk::DescriptorType;
    const vk::ShaderStageFlags stages = vk::ShaderStageFlagBits::eCompute | kMeshStages;
    const auto layout_of = [&](std::span<const Type> types) {
        std::vector<vk::DescriptorSetLayoutBinding> bindings(types.size());
        for (std::uint32_t i = 0; i < bindings.size(); ++i) {
            bindings[i].binding = i;
            bindings[i].descriptorType = types[i];
            bindings[i].descriptorCount = 1;
            bindings[i].stageFlags = stages;
        }
        vk::DescriptorSetLayoutCreateInfo info{};
        info.setBindings(bindings);
        return vk::raii::DescriptorSetLayout(device.handle(), info);
    };
    const std::array<Type, 7> scene_types = {Type::eUniformBuffer, Type::eStorageBuffer, Type::eStorageBuffer,
                                             Type::eStorageBuffer, Type::eStorageBuffer, Type::eStorageBuffer,
                                             Type::eCombinedImageSampler};
    const std::array<Type, 6> model_types = {Type::eStorageBuffer, Type::eStorageBuffer, Type::eStorageBuffer,
                                             Type::eStorageBuffer, Type::eStorageBuffer, Type::eStorageBuffer};
    scene_layout_ = layout_of(scene_types);
    model_layout_ = layout_of(model_types);

    const auto pipeline_layout = [&](std::span<const vk::DescriptorSetLayout> sets, vk::ShaderStageFlags push_stages,
                                     std::uint32_t push_size) {
        const vk::PushConstantRange push{push_stages, 0, push_size};
        vk::PipelineLayoutCreateInfo info{};
        info.setSetLayouts(sets);
        info.setPushConstantRanges(push);
        return vk::raii::PipelineLayout(device.handle(), info);
    };
    const std::array<vk::DescriptorSetLayout, 2> cull_sets = {*scene_layout_, *model_layout_};
    cull_layout_ = pipeline_layout(cull_sets, vk::ShaderStageFlagBits::eCompute, sizeof(CullPush));
    const std::array<vk::DescriptorSetLayout, 4> geometry_sets = {frame_set, material_set, *model_layout_, *scene_layout_};
    geometry_layout_ = pipeline_layout(geometry_sets, kMeshStages | vk::ShaderStageFlagBits::eFragment, sizeof(GpuSkinnedPush));
    const std::array<vk::DescriptorSetLayout, 1> shadow_sets = {*model_layout_};
    shadow_layout_ = pipeline_layout(shadow_sets, kMeshStages, sizeof(GpuVirtualShadowPush));

    const std::array<vk::DescriptorPoolSize, 3> pool_sizes = {
        vk::DescriptorPoolSize{Type::eUniformBuffer, kMaxFramesInFlight},
        vk::DescriptorPoolSize{Type::eStorageBuffer, kMaxFramesInFlight * 5},
        vk::DescriptorPoolSize{Type::eCombinedImageSampler, kMaxFramesInFlight}};
    vk::DescriptorPoolCreateInfo pool_info{};
    pool_info.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet;
    pool_info.maxSets = kMaxFramesInFlight;
    pool_info.setPoolSizes(pool_sizes);
    scene_pool_ = vk::raii::DescriptorPool(device.handle(), pool_info);
    const std::vector<vk::DescriptorSetLayout> layouts(kMaxFramesInFlight, *scene_layout_);
    vk::DescriptorSetAllocateInfo alloc{};
    alloc.descriptorPool = *scene_pool_;
    alloc.setSetLayouts(layouts);
    scene_sets_ = vk::raii::DescriptorSets(device.handle(), alloc);
    pipelines_failed_ = false;
    device_ = &device;
}

void VirtualGeometry::createPipelines() {
    const VulkanDevice& device = *device_;
    const auto start = std::chrono::steady_clock::now();
    {
        const vk::raii::ShaderModule module = shaders::loadModule(device, "virtual_cull.comp.spv");
        vk::ComputePipelineCreateInfo info{};
        info.stage = shaderStage(vk::ShaderStageFlagBits::eCompute, module);
        info.layout = *cull_layout_;
        cull_pipeline_ = vk::raii::Pipeline(device.handle(), device.pipelineCache(), info);
        device.setObjectName(*cull_pipeline_, "virtual_cull.comp");
    }

    vk::PipelineViewportStateCreateInfo viewport_state{};
    viewport_state.viewportCount = 1;
    viewport_state.scissorCount = 1;
    vk::PipelineMultisampleStateCreateInfo multisample{};
    multisample.rasterizationSamples = vk::SampleCountFlagBits::e1;
    vk::PipelineDepthStencilStateCreateInfo depth_stencil{};
    depth_stencil.depthTestEnable = VK_TRUE;
    depth_stencil.depthWriteEnable = VK_TRUE;
    depth_stencil.depthCompareOp = vk::CompareOp::eLess;
    // (Que caras se quitan: segun la malla y el actor.)
    const std::array<vk::DynamicState, 3> dynamic_states = {vk::DynamicState::eViewport, vk::DynamicState::eScissor,
                                                            vk::DynamicState::eCullMode};
    vk::PipelineDynamicStateCreateInfo dynamic_state{};
    dynamic_state.setDynamicStates(dynamic_states);

    // --- Sombras del sol: el estado de SkinnedPass::createMeshShadowPipeline ---
    {
        const vk::raii::ShaderModule task = shaders::loadModule(device, "virtual_shadow.task.spv");
        const vk::raii::ShaderModule mesh = shaders::loadModule(device, "virtual_shadow.mesh.spv");
        const std::array<vk::PipelineShaderStageCreateInfo, 2> stages = {shaderStage(vk::ShaderStageFlagBits::eTaskEXT, task),
                                                                         shaderStage(vk::ShaderStageFlagBits::eMeshEXT, mesh)};
        vk::PipelineRasterizationStateCreateInfo rasterization{};
        rasterization.polygonMode = vk::PolygonMode::eFill;
        rasterization.frontFace = vk::FrontFace::eCounterClockwise;
        rasterization.lineWidth = 1.0f;
        // (Cuanto, lo pone VulkanRenderer::recordVirtualShadows en cada mapa.)
        rasterization.depthBiasEnable = VK_TRUE;
        const std::array<vk::DynamicState, 4> shadow_states = {vk::DynamicState::eViewport, vk::DynamicState::eScissor,
                                                               vk::DynamicState::eCullMode, vk::DynamicState::eDepthBias};
        vk::PipelineDynamicStateCreateInfo shadow_dynamic{};
        shadow_dynamic.setDynamicStates(shadow_states);
        rasterization.depthClampEnable = device.depthClampSupported() ? VK_TRUE : VK_FALSE;
        vk::PipelineColorBlendStateCreateInfo color_blend{};
        vk::PipelineRenderingCreateInfo rendering_info{};
        rendering_info.depthAttachmentFormat = formats_.shadow;
        vk::GraphicsPipelineCreateInfo info{};
        info.pNext = &rendering_info;
        info.setStages(stages);
        info.pViewportState = &viewport_state;
        info.pRasterizationState = &rasterization;
        info.pMultisampleState = &multisample;
        info.pDepthStencilState = &depth_stencil;
        info.pColorBlendState = &color_blend;
        info.pDynamicState = &shadow_dynamic;
        info.layout = *shadow_layout_;
        shadow_pipeline_ = compat::makeGraphicsPipeline(device, info);
    }

    // --- G-buffer: el de SkinnedPass::createMeshGeometryPipeline, con el mismo
    // fragment shader. Sin recorte (constante 0 de skinned.frag): solo entra lo
    // opaco, y sin `discard` la profundidad se prueba antes de sombrear. ---
    {
        const vk::raii::ShaderModule task = shaders::loadModule(device, "virtual_gbuffer.task.spv");
        const vk::raii::ShaderModule mesh = shaders::loadModule(device, "virtual_gbuffer.mesh.spv");
        const vk::raii::ShaderModule fragment = shaders::loadModule(device, "skinned.frag.spv");
        std::array<vk::PipelineShaderStageCreateInfo, 3> stages = {shaderStage(vk::ShaderStageFlagBits::eTaskEXT, task),
                                                                   shaderStage(vk::ShaderStageFlagBits::eMeshEXT, mesh),
                                                                   shaderStage(vk::ShaderStageFlagBits::eFragment, fragment)};
        const vk::Bool32 alpha_cutout = VK_FALSE;
        const vk::SpecializationMapEntry entry{0, 0, sizeof(alpha_cutout)};
        const vk::SpecializationInfo specialization{1, &entry, sizeof(alpha_cutout), &alpha_cutout};
        stages[2].pSpecializationInfo = &specialization;
        vk::PipelineRasterizationStateCreateInfo rasterization{};
        rasterization.polygonMode = vk::PolygonMode::eFill;
        rasterization.frontFace = vk::FrontFace::eCounterClockwise;
        rasterization.lineWidth = 1.0f;
        vk::PipelineColorBlendAttachmentState blend_attachment{};
        blend_attachment.colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                                          vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA;
        const std::vector<vk::PipelineColorBlendAttachmentState> blend_attachments(formats_.color.size(), blend_attachment);
        vk::PipelineColorBlendStateCreateInfo color_blend{};
        color_blend.setAttachments(blend_attachments);
        vk::PipelineRenderingCreateInfo rendering_info{};
        rendering_info.setColorAttachmentFormats(formats_.color);
        rendering_info.depthAttachmentFormat = formats_.depth;
        vk::GraphicsPipelineCreateInfo info{};
        info.pNext = &rendering_info;
        info.setStages(stages);
        info.pViewportState = &viewport_state;
        info.pRasterizationState = &rasterization;
        info.pMultisampleState = &multisample;
        info.pDepthStencilState = &depth_stencil;
        info.pColorBlendState = &color_blend;
        info.pDynamicState = &dynamic_state;
        info.layout = *geometry_layout_;
        geometry_pipeline_ = compat::makeGraphicsPipeline(device, info);
    }
    std::cout << "[Geometria virtual] Activa: pipelines en "
              << std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count()
              << " ms (en segundo plano)" << std::endl;
}

void VirtualGeometry::destroy() {
    if (worker_) {
        {
            const std::lock_guard lock(worker_->mutex);
            worker_->stop = true;
            worker_->queue.clear();
            if (worker_->current) worker_->current->cancel.store(true);
        }
        worker_->wake.notify_all();
        if (worker_->thread.joinable()) worker_->thread.join();
        if (worker_->pipelines.joinable()) worker_->pipelines.join();
        worker_.reset();
    }
    batches_.clear();
    groups_.clear();
    for (Slot& slot : slots_) {
        slot.view.destroy();
        slot.draws.destroy();
        slot.chunks.destroy();
        slot.initial_args.destroy();
        slot.stats.destroy();
        slot.stats_written = false;
    }
    entries_.destroy();
    args_.destroy();
    stats_.destroy();
    scene_sets_.clear();
    scene_pool_ = nullptr;
    shadow_pipeline_ = nullptr;
    geometry_pipeline_ = nullptr;
    cull_pipeline_ = nullptr;
    shadow_layout_ = nullptr;
    geometry_layout_ = nullptr;
    cull_layout_ = nullptr;
    model_layout_ = nullptr;
    scene_layout_ = nullptr;
    device_ = nullptr;
}

// --- Una vista ---

void VirtualGeometry::reserve(std::uint32_t slot, std::size_t draws, std::size_t chunks, std::size_t args, std::size_t entries) {
    using Usage = vk::BufferUsageFlagBits;
    const vk::MemoryPropertyFlags host = vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent;
    const vk::MemoryPropertyFlags local = vk::MemoryPropertyFlagBits::eDeviceLocal;
    // Los de este hueco: su frame anterior ya termino. Los de la GPU los puede estar
    // usando otro frame: se sueltan cuando acabe.
    std::vector<std::shared_ptr<const void>> retired;
    const auto fit = [&](VulkanBuffer& buffer, std::size_t count, std::size_t stride, std::size_t minimum,
                         vk::BufferUsageFlags usage, vk::MemoryPropertyFlags memory, const char* name) {
        if (buffer.isValid() && buffer.size() >= count * stride) return;
        if (buffer.isValid()) retired.push_back(VulkanDevice::keepAlive(std::move(buffer)));
        buffer = VulkanBuffer{};
        buffer.create(*device_, grown(count, minimum) * stride, usage, memory, name);
    };
    Slot& s = slots_[slot];
    fit(s.view, 1, sizeof(GpuVirtualView), 1, Usage::eUniformBuffer, host, "Virtual: vista");
    fit(s.draws, draws, sizeof(GpuVirtualDraw), 256, Usage::eStorageBuffer, host, "Virtual: actores");
    fit(s.chunks, chunks, sizeof(GpuVirtualChunk), 1024, Usage::eStorageBuffer, host, "Virtual: tramos");
    fit(s.initial_args, args, kArgsStride, 256, Usage::eTransferSrc, host, "Virtual: contadores a cero");
    fit(s.stats, 1, kStatWords * sizeof(std::uint32_t), 1, Usage::eTransferDst, host, "Virtual: cuentas (CPU)");
    fit(args_, args, kArgsStride, 256, Usage::eStorageBuffer | Usage::eIndirectBuffer | Usage::eTransferDst, local,
        "Virtual: contadores");
    fit(entries_, entries, 3 * sizeof(std::uint32_t), 65536, Usage::eStorageBuffer, local, "Virtual: listas");
    fit(stats_, 1, kStatWords * sizeof(std::uint32_t), 1,
        Usage::eStorageBuffer | Usage::eTransferSrc | Usage::eTransferDst, local, "Virtual: cuentas");
    if (!retired.empty()) device_->retireAfterGpu(std::move(retired));
}

void VirtualGeometry::writeSceneSet(std::uint32_t slot, const View& view) const {
    const Slot& s = slots_[slot];
    const std::array<vk::DescriptorBufferInfo, 6> buffers = {
        vk::DescriptorBufferInfo{*s.view.handle(), 0, sizeof(GpuVirtualView)},
        vk::DescriptorBufferInfo{*s.draws.handle(), 0, VK_WHOLE_SIZE},
        vk::DescriptorBufferInfo{*s.chunks.handle(), 0, VK_WHOLE_SIZE},
        vk::DescriptorBufferInfo{*entries_.handle(), 0, VK_WHOLE_SIZE},
        vk::DescriptorBufferInfo{*args_.handle(), 0, VK_WHOLE_SIZE},
        vk::DescriptorBufferInfo{*stats_.handle(), 0, VK_WHOLE_SIZE}};
    const vk::DescriptorImageInfo hiz{view.hiz_sampler, view.hiz_view, vk::ImageLayout::eGeneral};
    std::array<vk::WriteDescriptorSet, 7> writes{};
    for (std::uint32_t i = 0; i < writes.size(); ++i) {
        writes[i].dstSet = *scene_sets_[slot];
        writes[i].dstBinding = i;
        writes[i].descriptorType = i == 0   ? vk::DescriptorType::eUniformBuffer
                                   : i == 6 ? vk::DescriptorType::eCombinedImageSampler
                                            : vk::DescriptorType::eStorageBuffer;
        if (i < buffers.size()) writes[i].setBufferInfo(buffers[i]);
    }
    writes[6].setImageInfo(hiz);
    device_->handle().updateDescriptorSets(writes, nullptr);
}

bool VirtualGeometry::prepare(std::uint32_t slot, const View& view, std::span<const Instance> instances) {
    batches_.clear();
    groups_.clear();
    draws_.clear();
    chunks_.clear();
    visible_.clear();
    candidate_total_ = 0;
    args_total_ = 0;
    late_phase_ = view.two_phases;
    Slot& s = slots_[slot];
    s.cpu = Stats{};
    s.stats_written = false;
    s.main = view.main;
    if (!created() || instances.empty()) return false;

    const core::Frustum frustum(view.view_projection);
    for (std::uint32_t i = 0; i < instances.size(); ++i) {
        const Instance& instance = instances[i];
        if (!frustum.intersects(instance.box)) continue;
        const VirtualMesh& mesh = *instance.set->mesh;
        const core::Vec4 c = instance.to_world * core::Vec4{mesh.lod_center.x, mesh.lod_center.y, mesh.lod_center.z, 1.0f};
        const float distance = core::length(core::Vec3{c.x, c.y, c.z} - view.lod_camera) - mesh.lod_radius * instance.scale;
        visible_.push_back(Visible{i, distance});
        for (std::size_t m = 0; m < mesh.materials.size(); ++m) {
            if ((*instance.drawn)[m] != 0) s.cpu.source_triangles += mesh.materials[m].source_triangles;
        }
    }
    if (visible_.empty()) return false;
    s.cpu.instances = static_cast<std::uint32_t>(visible_.size());
    // Los del mismo modelo, seguidos (un set y un despacho por modelo), y de cerca a
    // lejos (lo de delante tapa lo de detras).
    std::sort(visible_.begin(), visible_.end(), [&](const Visible& a, const Visible& b) {
        const std::uint32_t x = instances[a.instance].model, y = instances[b.instance].model;
        if (x != y) return x < y;
        return a.distance != b.distance ? a.distance < b.distance : a.instance < b.instance;
    });

    // El error que basta seguro, este donde este cada grupo del actor (la misma
    // cuenta que groupIsEnough en virtual_common.glsl con la distancia menor que
    // puede tener, y un pelo de margen).
    float detail = view.pixels_per_unit / std::max(view.pixel_error, kMinPixelError);
    const auto nodes_of = [&](const Visible& v, const asset::HierarchyMaterial& material) {
        const Instance& instance = instances[v.instance];
        const float reach = view.orthographic ? 1.0f : std::max(view.near_plane, v.distance);
        return instance.set->mesh->nodesNeeded(material, reach / (instance.scale * detail) * 0.9995f);
    };
    for (;;) {
        std::uint64_t total = 0;
        for (const Visible& v : visible_) {
            const Instance& instance = instances[v.instance];
            const std::vector<asset::HierarchyMaterial>& materials = instance.set->mesh->materials;
            for (std::size_t m = 0; m < materials.size(); ++m) {
                if ((*instance.drawn)[m] != 0) total += nodes_of(v, materials[m]);
            }
        }
        if (total <= kMaxCandidates) break;
        detail *= 0.7f;
    }

    for (std::size_t begin = 0; begin < visible_.size();) {
        const Instance& head = instances[visible_[begin].instance];
        std::size_t end = begin + 1;
        while (end < visible_.size() && instances[visible_[end].instance].model == head.model) ++end;
        const VirtualMesh& mesh = *head.set->mesh;
        Group group;
        group.set = head.set->set();
        group.first_chunk = static_cast<std::uint32_t>(chunks_.size());
        group.late_first = candidate_total_;
        // Cerrada y dibujada entera (sin un material en vivo que deje ver el interior).
        const bool solid =
            mesh.closed && std::all_of(head.drawn->begin(), head.drawn->end(), [](std::uint8_t drawn) { return drawn != 0; });
        using Cull = vk::CullModeFlagBits;
        const auto cull_of = [&](const Instance& instance) {
            return !solid ? Cull::eNone : instance.mirrored ? Cull::eFront : Cull::eBack;
        };
        for (std::size_t m = 0; m < mesh.materials.size() * 3; ++m) {
            if ((*head.drawn)[m / 3] == 0) continue;
            const asset::HierarchyMaterial& material = mesh.materials[m / 3];
            const Cull cull = std::array{Cull::eNone, Cull::eBack, Cull::eFront}[m % 3];
            std::uint32_t used = kMaxBatchNodes;  // sin lote abierto
            for (std::size_t k = begin; k < end; ++k) {
                const Instance& instance = instances[visible_[k].instance];
                if (cull_of(instance) != cull) continue;
                std::uint32_t first = material.first_node;
                for (std::uint32_t left = nodes_of(visible_[k], material); left > 0;) {
                    if (used == kMaxBatchNodes) {
                        batches_.push_back(Batch{head.model, material.material, candidate_total_, 0, group.set, cull});
                        used = 0;
                    }
                    const std::uint32_t take = std::min(left, kMaxBatchNodes - used);
                    const auto draw_index = static_cast<std::uint32_t>(draws_.size());
                    const core::Mat4& t = instance.to_world;
                    GpuVirtualDraw& draw = draws_.emplace_back();
                    for (int r = 0; r < 3; ++r) draw.rows[r] = core::Vec4{t.m[0][r], t.m[1][r], t.m[2][r], t.m[3][r]};
                    draw.instance = instance.slot;
                    draw.batch = static_cast<std::uint32_t>(batches_.size() - 1);  // (detras de los modelos, abajo)
                    draw.list_first = batches_.back().list_first;
                    draw.flags = solid && instance.uniform ? GpuVirtualDraw::kCone : 0u;
                    draw.scale = instance.scale;
                    draw.late_first = group.late_first;
                    draw.late_args = static_cast<std::uint32_t>(groups_.size());
                    for (std::uint32_t n = 0; n < take; n += 64) {
                        chunks_.push_back(GpuVirtualChunk{draw_index, first + n, std::min(take - n, 64u), 0});
                    }
                    candidate_total_ += take;
                    used += take;
                    first += take;
                    left -= take;
                }
            }
        }
        group.chunk_count = static_cast<std::uint32_t>(chunks_.size()) - group.first_chunk;
        if (group.chunk_count > 0) groups_.push_back(group);
        begin = end;
    }
    if (batches_.empty()) return false;

    // Contadores: uno por modelo (lo tapado) y dos por lote (uno por fase).
    const auto group_count = static_cast<std::uint32_t>(groups_.size());
    const auto batch_count = static_cast<std::uint32_t>(batches_.size());
    for (std::uint32_t b = 0; b < batch_count; ++b) batches_[b].args = group_count + b;
    for (GpuVirtualDraw& draw : draws_) draw.batch += group_count;
    args_total_ = group_count + batch_count * 2;
    s.cpu.candidates = candidate_total_;

    reserve(slot, draws_.size(), chunks_.size(), args_total_, static_cast<std::size_t>(candidate_total_) * 3);
    s.draws.write(draws_.data(), draws_.size() * sizeof(GpuVirtualDraw));
    s.chunks.write(chunks_.data(), chunks_.size() * sizeof(GpuVirtualChunk));
    {
        auto* args = static_cast<std::uint32_t*>(s.initial_args.mapped());
        for (std::uint32_t i = 0; i < args_total_; ++i) {
            const std::uint32_t none[4] = {0, 1, 1, 0};
            std::memcpy(args + i * 4, none, sizeof(none));
        }
    }
    GpuVirtualView data{};
    data.view_projection = view.view_projection;
    data.hiz_view_projection = view.hiz_view_projection;
    for (int i = 0; i < 6; ++i) data.planes[i] = frustum.plane(i);
    data.lod_camera = core::Vec4{view.lod_camera.x, view.lod_camera.y, view.lod_camera.z,
                                 view.orthographic ? 1.0f : view.near_plane};
    data.camera = view.orthographic ? core::Vec4{view.forward.x, view.forward.y, view.forward.z, 0.0f}
                                    : core::Vec4{view.camera.x, view.camera.y, view.camera.z, 1.0f};
    data.detail = detail;
    data.perspective = view.orthographic ? 0.0f : 1.0f;
    data.flags = !view.two_phases    ? 0u
                 : view.previous_hiz ? GpuVirtualView::kTwoPhases | GpuVirtualView::kPreviousHiz
                                     : GpuVirtualView::kTwoPhases;
    data.debug_view = view.debug_view;
    data.second_region = candidate_total_;
    data.late_region = candidate_total_ * 2;
    data.draw_args_stride = batch_count;
    s.view.write(&data, sizeof(data));
    writeSceneSet(slot, view);
    return true;
}

void VirtualGeometry::recordEarly(const vk::raii::CommandBuffer& cmd, std::uint32_t slot) const {
    if (batches_.empty()) return;
    // Lo que hizo con estas listas (y con la piramide) la vista anterior.
    memoryBarrier(cmd, Stage::eDrawIndirect | Stage::eComputeShader | Stage::eTaskShaderEXT | Stage::eTransfer,
                  Access::eIndirectCommandRead | Access::eShaderRead | Access::eShaderWrite | Access::eTransferRead,
                  Stage::eTransfer | Stage::eComputeShader | Stage::eTaskShaderEXT,
                  Access::eTransferWrite | Access::eShaderRead | Access::eShaderWrite);
    cmd.copyBuffer(*slots_[slot].initial_args.handle(), *args_.handle(),
                   vk::BufferCopy{0, 0, static_cast<vk::DeviceSize>(args_total_) * kArgsStride});
    cmd.fillBuffer(*stats_.handle(), 0, VK_WHOLE_SIZE, 0);
    memoryBarrier(cmd, Stage::eTransfer, Access::eTransferWrite, Stage::eComputeShader | Stage::eTaskShaderEXT,
                  Access::eShaderRead | Access::eShaderWrite);

    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *cull_pipeline_);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *cull_layout_, 0, *scene_sets_[slot], nullptr);
    for (const Group& group : groups_) {
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *cull_layout_, 1, group.set, nullptr);
        for (std::uint32_t done = 0; done < group.chunk_count; done += kMaxDispatch) {
            CullPush push{};
            push.first = group.first_chunk + done;
            cmd.pushConstants<CullPush>(*cull_layout_, vk::ShaderStageFlagBits::eCompute, 0, push);
            cmd.dispatch(std::min(group.chunk_count - done, kMaxDispatch), 1, 1);
        }
    }
    memoryBarrier(cmd, Stage::eComputeShader, Access::eShaderWrite, Stage::eDrawIndirect | Stage::eTaskShaderEXT,
                  Access::eIndirectCommandRead | Access::eShaderRead | Access::eShaderWrite);
}

void VirtualGeometry::recordDrawToLate(const vk::raii::CommandBuffer& cmd) const {
    if (batches_.empty()) return;
    memoryBarrier(cmd, Stage::eTaskShaderEXT | Stage::eDrawIndirect,
                  Access::eShaderRead | Access::eShaderWrite | Access::eIndirectCommandRead,
                  Stage::eComputeShader | Stage::eDrawIndirect,
                  Access::eShaderRead | Access::eShaderWrite | Access::eIndirectCommandRead);
}

void VirtualGeometry::recordLate(const vk::raii::CommandBuffer& cmd, std::uint32_t slot) const {
    if (batches_.empty()) return;
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *cull_pipeline_);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *cull_layout_, 0, *scene_sets_[slot], nullptr);
    for (std::uint32_t g = 0; g < groups_.size(); ++g) {
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *cull_layout_, 1, groups_[g].set, nullptr);
        CullPush push{};
        push.phase = 1;
        push.first = groups_[g].late_first;
        push.late_args = g;
        cmd.pushConstants<CullPush>(*cull_layout_, vk::ShaderStageFlagBits::eCompute, 0, push);
        cmd.dispatchIndirect(*args_.handle(), static_cast<vk::DeviceSize>(g) * kArgsStride);
    }
    memoryBarrier(cmd, Stage::eComputeShader, Access::eShaderWrite, Stage::eDrawIndirect | Stage::eTaskShaderEXT,
                  Access::eIndirectCommandRead | Access::eShaderRead | Access::eShaderWrite);
}

void VirtualGeometry::recordStats(const vk::raii::CommandBuffer& cmd, std::uint32_t slot) {
    if (batches_.empty()) return;
    memoryBarrier(cmd, Stage::eComputeShader | Stage::eTaskShaderEXT, Access::eShaderWrite, Stage::eTransfer,
                  Access::eTransferRead);
    cmd.copyBuffer(*stats_.handle(), *slots_[slot].stats.handle(), vk::BufferCopy{0, 0, kStatWords * sizeof(std::uint32_t)});
    memoryBarrier(cmd, Stage::eTransfer, Access::eTransferWrite, Stage::eHost, Access::eHostRead);
    slots_[slot].stats_written = true;
}

void VirtualGeometry::readStats(std::uint32_t slot, Stats& out) {
    if (!created()) {
        out = Stats{};
        return;
    }
    if (!slots_[slot].main) return;
    slots_[slot].main = false;
    if (!slots_[slot].stats_written) {
        out = Stats{};
        return;
    }
    slots_[slot].stats_written = false;
    std::uint32_t values[kStatWords] = {};
    std::memcpy(values, slots_[slot].stats.mapped(), sizeof(values));
    out = slots_[slot].cpu;
    out.nodes = values[0];
    out.nodes_occluded = values[1];
    out.clusters = values[2];
    out.triangles = values[3];
    out.clusters_occluded = values[4];
    out.late_clusters = values[5];
}

}  // namespace cramion::gfx
