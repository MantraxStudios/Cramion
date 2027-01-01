#include "CramionFX/vk/PipelineBatch.h"

#include "../core/PartTimes.h"
#include "CramionFX/vk/VulkanDevice.h"
#include "CramionFX/vk/VulkanShader.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <exception>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <vector>

namespace cramion::gfx {

namespace {

thread_local PipelineBatch* t_batch = nullptr;
thread_local vk::raii::Pipeline* t_destination = nullptr;  // PipelineBatch::into
thread_local bool t_taken = false;
thread_local const std::function<void()>* t_optional = nullptr;  // PipelineBatch::Optional

// Un shader de la tanda: el modulo que usan sus pipelines, vivo hasta el final.
struct SharedModule {
    std::string name;
    std::vector<std::uint32_t> code;
    vk::raii::ShaderModule module{nullptr};
};

std::uint64_t moduleKey(vk::ShaderModule module) {
    return (std::uint64_t)(static_cast<VkShaderModule>(module));
}

vk::raii::ShaderModule makeModule(const VulkanDevice& device, const std::vector<std::uint32_t>& code,
                                  const std::string& file_name) {
    vk::ShaderModuleCreateInfo info{};
    info.setCode(code);
    vk::raii::ShaderModule module(device.handle(), info);
    shaders::nameModule(device, *module, file_name);
    return module;
}

struct Constants {
    vk::SpecializationInfo info{};
    std::vector<vk::SpecializationMapEntry> entries;
    std::vector<std::uint8_t> data;
};

// Un pipeline apuntado, con su descripcion copiada. Los punteros de `graphics` y
// `compute` van a lo de dentro: no se mueve de sitio.
struct Job {
    vk::raii::Pipeline* out = nullptr;
    std::string name;
    std::string shaders;              // sus archivos
    std::function<void()> otherwise;  // PipelineBatch::Optional (si no, vacia)
    bool is_compute = false;
    std::size_t weight = 0;  // bytes de sus shaders: los grandes, primero

    std::vector<vk::PipelineShaderStageCreateInfo> stages;
    std::vector<Constants> constants;  // por etapa

    vk::ComputePipelineCreateInfo compute{};

    vk::GraphicsPipelineCreateInfo graphics{};
    vk::PipelineVertexInputStateCreateInfo vertex_input{};
    std::vector<vk::VertexInputBindingDescription> bindings;
    std::vector<vk::VertexInputAttributeDescription> attributes;
    vk::PipelineInputAssemblyStateCreateInfo input_assembly{};
    vk::PipelineTessellationStateCreateInfo tessellation{};
    vk::PipelineViewportStateCreateInfo viewport{};
    vk::PipelineRasterizationStateCreateInfo rasterization{};
    vk::PipelineMultisampleStateCreateInfo multisample{};
    vk::PipelineDepthStencilStateCreateInfo depth_stencil{};
    vk::PipelineColorBlendStateCreateInfo color_blend{};
    std::vector<vk::PipelineColorBlendAttachmentState> blend_attachments;
    vk::PipelineDynamicStateCreateInfo dynamic{};
    std::vector<vk::DynamicState> dynamic_states;
    vk::PipelineRenderingCreateInfo rendering{};
    std::vector<vk::Format> color_formats;

    void create(const VulkanDevice& device) const {
        vk::raii::Pipeline made = is_compute ? vk::raii::Pipeline(device.handle(), device.pipelineCache(), compute)
                                             : vk::raii::Pipeline(device.handle(), device.pipelineCache(), graphics);
        if (!name.empty()) device.setObjectName(*made, name.c_str());
        *out = std::move(made);
    }
};

// Una parte de la descripcion sin nada detras (pNext). `at`: el puntero de la copia.
template <typename State>
bool copyState(const State* from, State& to, const State*& at) {
    at = nullptr;
    if (from == nullptr) return true;
    if (from->pNext != nullptr) return false;
    to = *from;
    at = &to;
    return true;
}

template <typename Item>
const Item* copyList(const Item* from, std::uint32_t count, std::vector<Item>& to) {
    if (from == nullptr || count == 0) return nullptr;
    to.assign(from, from + count);
    return to.data();
}

bool copyGraphics(const vk::GraphicsPipelineCreateInfo& info, Job& job) {
    job.graphics = info;
    // Los formatos de los destinos (dynamic rendering), y nada mas en la cadena.
    const auto* next = static_cast<const vk::BaseInStructure*>(info.pNext);
    if (next != nullptr) {
        if (next->sType != vk::StructureType::ePipelineRenderingCreateInfo || next->pNext != nullptr) return false;
        job.rendering = *reinterpret_cast<const vk::PipelineRenderingCreateInfo*>(next);
        job.rendering.pColorAttachmentFormats =
            copyList(job.rendering.pColorAttachmentFormats, job.rendering.colorAttachmentCount, job.color_formats);
        job.graphics.pNext = &job.rendering;
    }
    if (!copyState(info.pVertexInputState, job.vertex_input, job.graphics.pVertexInputState) ||
        !copyState(info.pInputAssemblyState, job.input_assembly, job.graphics.pInputAssemblyState) ||
        !copyState(info.pTessellationState, job.tessellation, job.graphics.pTessellationState) ||
        !copyState(info.pViewportState, job.viewport, job.graphics.pViewportState) ||
        !copyState(info.pRasterizationState, job.rasterization, job.graphics.pRasterizationState) ||
        !copyState(info.pMultisampleState, job.multisample, job.graphics.pMultisampleState) ||
        !copyState(info.pDepthStencilState, job.depth_stencil, job.graphics.pDepthStencilState) ||
        !copyState(info.pColorBlendState, job.color_blend, job.graphics.pColorBlendState) ||
        !copyState(info.pDynamicState, job.dynamic, job.graphics.pDynamicState)) {
        return false;
    }
    if (job.viewport.pViewports != nullptr || job.viewport.pScissors != nullptr || job.multisample.pSampleMask != nullptr) {
        return false;  // (nadie los usa: son dinamicos)
    }
    vk::PipelineVertexInputStateCreateInfo& input = job.vertex_input;
    input.pVertexBindingDescriptions =
        copyList(input.pVertexBindingDescriptions, input.vertexBindingDescriptionCount, job.bindings);
    input.pVertexAttributeDescriptions =
        copyList(input.pVertexAttributeDescriptions, input.vertexAttributeDescriptionCount, job.attributes);
    job.color_blend.pAttachments =
        copyList(job.color_blend.pAttachments, job.color_blend.attachmentCount, job.blend_attachments);
    job.dynamic.pDynamicStates = copyList(job.dynamic.pDynamicStates, job.dynamic.dynamicStateCount, job.dynamic_states);
    return true;
}

// Todos los hilos del PC menos dos: el que va creando las pasadas y otro para lo que la
// carga lee a la vez.
std::size_t threadLimit() {
    const unsigned hardware = std::thread::hardware_concurrency();
    return std::clamp<std::size_t>(hardware > 3 ? hardware - 2 : hardware, 1, 24);
}

}  // namespace

struct PipelineBatch::Impl {
    explicit Impl(const VulkanDevice& gpu) : device(gpu), limit(threadLimit()) {}

    const VulkanDevice& device;
    const std::size_t limit;

    // Solo el hilo de la tanda.
    std::unordered_map<std::string, std::unique_ptr<SharedModule>> files;
    std::unordered_map<std::uint64_t, const SharedModule*> loaded;  // modulo de la pasada -> el de la tanda
    std::vector<std::thread> threads;
    bool finished = false;

    std::mutex mutex;
    std::condition_variable work;
    std::condition_variable done;
    std::vector<std::unique_ptr<Job>> jobs;  // monticulo por peso
    std::size_t idle = 0;
    std::size_t pending = 0;  // apuntados y sin acabar
    bool closed = false;
    std::string error;
    std::vector<std::function<void()>> otherwise;  // de los opcionales que fallaron
    // CRAMION_TRACE_STARTUP: lo que tardo cada uno.
    struct Cost {
        double ms = 0.0;
        double start = 0.0;  // desde que empezo la tanda
        std::string shaders;
    };
    const bool traced = core::PartTimes::enabled();
    const std::chrono::steady_clock::time_point began = std::chrono::steady_clock::now();
    std::vector<Cost> costs;

    static bool lighter(const std::unique_ptr<Job>& a, const std::unique_ptr<Job>& b) { return a->weight < b->weight; }

    // Las etapas, con los modulos de la tanda.
    bool copyStages(const vk::PipelineShaderStageCreateInfo* from, std::uint32_t count, Job& job) const {
        job.stages.assign(from, from + count);
        job.constants.resize(count);
        for (std::uint32_t i = 0; i < count; ++i) {
            vk::PipelineShaderStageCreateInfo& stage = job.stages[i];
            const auto found = loaded.find(moduleKey(stage.module));
            if (stage.pNext != nullptr || found == loaded.end() || stage.pName == nullptr ||
                std::string_view(stage.pName) != "main") {
                return false;
            }
            stage.module = *found->second->module;
            stage.pName = "main";
            job.shaders += (i > 0 ? " + " : "") + found->second->name;
            job.weight += found->second->code.size() * sizeof(std::uint32_t);
            if (const vk::SpecializationInfo* info = stage.pSpecializationInfo; info != nullptr) {
                Constants& own = job.constants[i];
                own.entries.assign(info->pMapEntries, info->pMapEntries + info->mapEntryCount);
                const auto* bytes = static_cast<const std::uint8_t*>(info->pData);
                own.data.assign(bytes, bytes + info->dataSize);
                own.info.setMapEntries(own.entries);
                own.info.dataSize = own.data.size();
                own.info.pData = own.data.data();
                stage.pSpecializationInfo = &own.info;
            }
        }
        return true;
    }

    void add(std::unique_ptr<Job> job, const char* name) {
        job->out = t_destination;
        if (t_optional != nullptr) job->otherwise = *t_optional;
        if (name != nullptr) job->name = name;
        bool more = false;
        {
            const std::lock_guard lock(mutex);
            jobs.push_back(std::move(job));
            std::push_heap(jobs.begin(), jobs.end(), lighter);
            ++pending;
            more = idle < jobs.size() && threads.size() < limit;
        }
        if (more) {
            try {
                threads.emplace_back([this] { run(); });
            } catch (const std::system_error&) {
                // (Sin mas hilos: los que haya; sin ninguno, finish.)
            }
        }
        work.notify_one();
        t_taken = true;
        device.reportPipelines();
    }

    void run() {
        std::unique_lock lock(mutex);
        for (;;) {
            ++idle;
            work.wait(lock, [this] { return closed || !jobs.empty(); });
            --idle;
            if (jobs.empty()) return;  // closed
            std::pop_heap(jobs.begin(), jobs.end(), lighter);
            const std::unique_ptr<Job> job = std::move(jobs.back());
            jobs.pop_back();
            lock.unlock();
            std::string failed;
            const auto start = std::chrono::steady_clock::now();
            try {
                job->create(device);
            } catch (const std::exception& e) {
                failed = e.what();
            }
            const auto end = std::chrono::steady_clock::now();
            lock.lock();
            if (traced) {
                using Ms = std::chrono::duration<double, std::milli>;
                costs.push_back(Cost{Ms(end - start).count(), Ms(start - began).count(), job->shaders});
            }
            if (!failed.empty() && job->otherwise) {
                std::cerr << "[Vulkan] Sin el pipeline " << job->name << ": " << failed << "\n";
                otherwise.push_back(job->otherwise);
            } else if (!failed.empty() && error.empty()) {
                error = "No se pudo crear el pipeline " + job->name + ": " + failed;
            }
            if (--pending == 0) done.notify_all();
        }
    }

    void stop() {
        {
            const std::lock_guard lock(mutex);
            pending -= jobs.size();
            jobs.clear();
            closed = true;
        }
        work.notify_all();
        for (std::thread& thread : threads) thread.join();
        threads.clear();
        loaded.clear();
        files.clear();
        finished = true;
    }
};

PipelineBatch::PipelineBatch(const VulkanDevice& device) : impl_(std::make_unique<Impl>(device)), outer_(t_batch) {
    t_batch = this;
}

PipelineBatch::~PipelineBatch() {
    if (!impl_->finished) impl_->stop();
    if (t_batch == this) t_batch = outer_;
}

void PipelineBatch::finish() {
    if (impl_->finished) return;
    if (impl_->threads.empty()) {
        {
            const std::lock_guard lock(impl_->mutex);
            impl_->closed = true;
        }
        impl_->run();  // (acaba cuando no queda ninguno)
    } else {
        // Con la ventana de carga al dia mientras tanto.
        std::unique_lock lock(impl_->mutex);
        while (impl_->pending != 0) {
            impl_->done.wait_for(lock, std::chrono::milliseconds(30));
            lock.unlock();
            impl_->device.reportPipelines();
            lock.lock();
        }
    }
    impl_->stop();
    if (t_batch == this) t_batch = outer_;
    if (impl_->traced) {
        std::vector<Impl::Cost>& costs = impl_->costs;
        std::sort(costs.begin(), costs.end(), [](const Impl::Cost& a, const Impl::Cost& b) { return a.ms > b.ms; });
        double total = 0.0;
        for (const Impl::Cost& c : costs) total += c.ms;
        std::cout << "[Tiempos] " << costs.size() << " pipelines, " << static_cast<int>(total) << " ms entre todos los hilos\n";
        for (std::size_t i = 0; i < std::min<std::size_t>(costs.size(), 12); ++i) {
            std::cout << "[Tiempos]   " << static_cast<int>(costs[i].ms) << " ms (desde " << static_cast<int>(costs[i].start)
                      << "): " << costs[i].shaders << "\n";
        }
    }
    if (!impl_->error.empty()) throw std::runtime_error(impl_->error);
    for (const std::function<void()>& otherwise : impl_->otherwise) otherwise();
}

PipelineBatch* PipelineBatch::current() { return t_batch; }

bool PipelineBatch::take(const vk::GraphicsPipelineCreateInfo& info, const char* name) {
    if (t_destination == nullptr || t_taken || info.pStages == nullptr) return false;
    auto job = std::make_unique<Job>();
    if (!impl_->copyStages(info.pStages, info.stageCount, *job) || !copyGraphics(info, *job)) return false;
    job->graphics.setStages(job->stages);
    impl_->add(std::move(job), name);
    return true;
}

bool PipelineBatch::take(const vk::ComputePipelineCreateInfo& info, const char* name) {
    if (t_destination == nullptr || t_taken || info.pNext != nullptr) return false;
    auto job = std::make_unique<Job>();
    if (!impl_->copyStages(&info.stage, 1, *job)) return false;
    job->is_compute = true;
    job->compute = info;
    job->compute.stage = job->stages.front();
    impl_->add(std::move(job), name);
    return true;
}

vk::raii::ShaderModule PipelineBatch::loadModule(const std::string& file_name) {
    std::unique_ptr<SharedModule>& shared = impl_->files[file_name];
    if (!shared) {
        auto fresh = std::make_unique<SharedModule>();
        fresh->name = file_name;
        fresh->code = shaders::readCode(file_name);
        fresh->module = makeModule(impl_->device, fresh->code, file_name);
        shared = std::move(fresh);
    }
    vk::raii::ShaderModule module = makeModule(impl_->device, shared->code, file_name);
    impl_->loaded[moduleKey(*module)] = shared.get();
    return module;
}

PipelineBatch::Destination::Destination(vk::raii::Pipeline& out) : before_(t_destination), before_taken_(t_taken) {
    t_destination = &out;
    t_taken = false;
}

PipelineBatch::Destination::~Destination() {
    t_destination = before_;
    t_taken = before_taken_;
}

bool PipelineBatch::Destination::taken() const { return t_taken; }

PipelineBatch::Immediate::Immediate() : paused_(t_batch) { t_batch = nullptr; }
PipelineBatch::Immediate::~Immediate() { t_batch = paused_; }

PipelineBatch::Optional::Optional(std::function<void()> otherwise)
    : otherwise_(std::move(otherwise)), before_(t_optional) {
    t_optional = &otherwise_;
}
PipelineBatch::Optional::~Optional() { t_optional = before_; }

}  // namespace cramion::gfx
