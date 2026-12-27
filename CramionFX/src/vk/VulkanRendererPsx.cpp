// Pipeline PSX (RenderPipeline.h): lo que cambia en el renderizador cuando la
// escena se dibuja con el aspecto de una consola de 1994.
//
// El G-buffer, las sombras del sol, el cielo, el agua y los efectos son los de
// siempre. Cambian cuatro cosas: la resolucion (la imagen virtual de
// psxExtent), las pipelines de la geometria (constante kPsx de
// shaders/psx_common.glsl), la iluminacion (lighting_psx.frag) y el final del
// frame (recordPsxPost). Lo que ese aspecto no ensena no se calcula
// (simpleLighting, como en el modo Unlit): GI, rayos, reflejos, oclusion, TAA...
//
// Al cambiar de pipeline no se recarga nada: los modelos, las texturas y la
// escena son los mismos, y la de rayos se guarda un rato (updateActors) para
// que la vuelta al realista tambien sea al momento.

#include "CramionFX/vk/VulkanCompat.h"
#include "CramionFX/vk/VulkanDeviceUpload.h"
#include "CramionFX/vk/VulkanRenderer.h"

#include "CramionFX/asset/MeshLimit.h"
#include "CramionFX/core/Parallel.h"
#include "CramionFX/scene/Scene.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <functional>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

namespace cramion::gfx {

using core::Vec3;
using core::Vec4;

namespace {

// Lo que se puede apartar una UV con el mapeo afin, en repeticiones de la
// textura (psxUv): los triangulos de ahora son mucho mas grandes que los de
// entonces y sin tope un suelo entero se iria a cualquier sitio.
constexpr float kMaxWarp = 0.35f;

// Las imagenes del post-procesado, en 16 bits: la estela mezcla la de ahora con
// la de antes muchas veces y con 8 se quedaria pegada sin llegar a irse.
constexpr vk::Format kPsxPostFormat = vk::Format::eR16G16B16A16Sfloat;

std::vector<vk::raii::DescriptorSet> makePsxSets(const VulkanDevice& device, vk::raii::DescriptorPool& pool,
                                                 const FullscreenPass& pass, std::uint32_t sets, std::uint32_t textures) {
    const vk::DescriptorPoolSize size{vk::DescriptorType::eCombinedImageSampler, sets * textures};
    vk::DescriptorPoolCreateInfo info{};
    info.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet;
    info.maxSets = sets;
    info.setPoolSizes(size);
    pool = vk::raii::DescriptorPool(device.handle(), info);
    const std::vector<vk::DescriptorSetLayout> layouts(sets, *pass.descriptorSetLayout());
    vk::DescriptorSetAllocateInfo alloc{};
    alloc.descriptorPool = *pool;
    alloc.setSetLayouts(layouts);
    return vk::raii::DescriptorSets(device.handle(), alloc);
}

void writePsxTexture(const VulkanDevice& device, const vk::raii::DescriptorSet& set, std::uint32_t binding,
                     const FullscreenPass& pass, const VulkanImage& texture) {
    vk::DescriptorImageInfo image{};
    image.sampler = *pass.sampler();
    image.imageView = *texture.view();
    image.imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
    vk::WriteDescriptorSet write{};
    write.dstSet = *set;
    write.dstBinding = binding;
    write.descriptorType = vk::DescriptorType::eCombinedImageSampler;
    write.setImageInfo(image);
    device.handle().updateDescriptorSets(write, nullptr);
}

}  // namespace

// --- Tope de triangulos por modelo ---

struct VulkanRenderer::PsxMeshJob {
    std::uint32_t limit = 0;
    asset::MeshLimitSource source;  // (compartida: el modelo puede cambiar o borrarse)
    std::atomic<bool> done{false};
    // Lo que deja el hilo antes de `done`:
    std::shared_ptr<VulkanBuffer> indices;
    std::vector<asset::SubMesh> submeshes;
    std::shared_ptr<UploadFence> uploaded;
};

void VulkanRenderer::updatePsxMeshes(const scene::Scene& scene) {
    const std::uint32_t limit = psx() ? static_cast<std::uint32_t>(std::max(psx_.triangles, 0)) : 0;
    if (limit == 0 && psx_mesh_jobs_.empty()) return;
    const auto now = std::chrono::steady_clock::now();
    if (limit != 0 && limit != psx_mesh_limit_) {
        // Otro tope son todos los modelos otra vez: con el mando moviendose se
        // espera a que pare. El primero, ya.
        if (psx_mesh_limit_ != 0) psx_mesh_asked_ = now + std::chrono::milliseconds(300);
        psx_mesh_limit_ = limit;
    }
    const auto count = static_cast<std::uint32_t>(std::min(skinned_models_.size(), scene.models().size()));
    psx_meshes_.resize(count);

    const auto kind = [](const SkinnedModel::Material& material) -> std::uint8_t {
        return material.transparent ? 2 : material.alpha_masked ? 1 : 0;
    };
    const auto matches = [&](const core::SharedVector<std::uint32_t>& of, const std::vector<std::uint8_t>& kinds,
                             std::uint32_t model) {
        const std::vector<SkinnedModel::Material>& materials = skinned_models_[model].materials();
        return of.sharesWith(scene.models()[model]->indices) &&
               std::equal(kinds.begin(), kinds.end(), materials.begin(), materials.end(),
                          [&](std::uint8_t k, const SkinnedModel::Material& m) { return k == kind(m); });
    };
    const auto put = [&](std::uint32_t model) {
        SkinnedModel& gpu = skinned_models_[model];
        const PsxMesh& mesh = psx_meshes_[model];
        if (&gpu.indices(gpu.limitedLod()) == mesh.indices.get() || (mesh.indices == nullptr && !gpu.hasLimited())) return;
        // Los frames en vuelo aun pueden dibujar el de antes.
        if (std::shared_ptr<VulkanBuffer> before = gpu.setLimited(mesh.indices, mesh.submeshes)) {
            device_.retireAfterGpu({std::move(before)});
        }
        bumpModelRevision(model);  // las cajas guardadas de sus actores ya no valen
        staticGeometryChanged();
    };

    // Lo que ya termino (y copio la GPU).
    std::erase_if(psx_mesh_jobs_, [&](const std::shared_ptr<PsxMeshJob>& job) {
        if (!job->done.load(std::memory_order_acquire) || (job->uploaded && !job->uploaded->done())) return false;
        if (job->limit != psx_mesh_limit_) return true;  // ya se pide otro
        // Al suyo y a los que comparten su geometria (variantes de material).
        for (std::uint32_t i = 0; i < count; ++i) {
            if (!modelResident(i) || !matches(job->source.indices, job->source.kinds, i)) continue;
            psx_meshes_[i] = PsxMesh{job->source.indices, job->source.kinds, job->limit, job->indices, job->submeshes};
        }
        return true;
    });
    if (limit == 0) return;

    constexpr std::size_t kMaxJobs = 4;
    for (std::uint32_t i = 0; i < count; ++i) {
        if (!modelResident(i) || skinned_models_[i].submeshes().empty()) continue;
        if (psx_meshes_[i].limit == limit && matches(psx_meshes_[i].of, psx_meshes_[i].kinds, i)) {
            put(i);  // recien hecha, o el modelo volvio a la GPU
            continue;
        }
        if (now < psx_mesh_asked_ || psx_mesh_jobs_.size() >= kMaxJobs) continue;
        if (std::any_of(psx_mesh_jobs_.begin(), psx_mesh_jobs_.end(), [&](const std::shared_ptr<PsxMeshJob>& job) {
                return job->limit == limit && matches(job->source.indices, job->source.kinds, i);
            })) {
            continue;
        }
        std::vector<std::uint8_t> kinds;
        for (const SkinnedModel::Material& material : skinned_models_[i].materials()) kinds.push_back(kind(material));
        auto job = std::make_shared<PsxMeshJob>();
        job->limit = limit;
        job->source = asset::meshLimitSource(*scene.models()[i], std::move(kinds));
        psx_mesh_jobs_.push_back(job);
        device_.runStreamingTask([this, job, name = scene.models()[i]->name]() {
            try {
                asset::LimitedMesh mesh = asset::limitTriangles(job->source, job->limit);
                if (!mesh.indices.empty()) {
                    auto batch = std::make_shared<UploadBatch>(device_);
                    job->indices = VulkanBuffer::createDeviceLocal(device_, mesh.indices.data(),
                                                                   mesh.indices.size() * sizeof(std::uint32_t),
                                                                   vk::BufferUsageFlagBits::eIndexBuffer, *batch);
                    job->uploaded = batch->submit();
                    job->submeshes = std::move(mesh.submeshes);
                    std::cout << "[PSX] " << name << ": " << asset::opaqueTriangles(job->source) << " -> " << mesh.triangles
                              << " triangulos\n";
                }
            } catch (const std::exception& e) {
                std::cerr << "[PSX] No se pudo recortar " << name << " (se queda entero): " << e.what() << "\n";
                job->indices.reset();
            }
            job->done.store(true, std::memory_order_release);
            job->done.notify_all();
        });
    }
}

void VulkanRenderer::clearPsxMeshes() {
    for (const std::shared_ptr<PsxMeshJob>& job : psx_mesh_jobs_) job->done.wait(false);
    psx_mesh_jobs_.clear();
    psx_meshes_.clear();
    psx_mesh_limit_ = 0;
}

void VulkanRenderer::setRenderPipeline(RenderPipeline pipeline, bool wait) {
    wanted_pipeline_ = pipeline;
    if (pipeline == pipeline_) return;
    if (pipeline == RenderPipeline::Psx && !preparePsx(wait || frame_count_ == 0)) return;  // (se vuelve a pedir cada frame)
    pipeline_ = pipeline;
    std::cout << "[Vulkan] Pipeline de dibujo: " << (psx() ? "PSX" : "realista") << "\n";
    psx_full_resolution_ = false;
    psx_drawn_frame_ = frame_count_;
    // El coste cambia por completo: se mide de nuevo, y el post-proceso con lo
    // que este pipeline apaga (o vuelve a encender).
    budget_.reset();
    post_ = mobilePost(budget_.apply(user_post_));
    if (initialized_) {
        applyEffectiveGraphics();
        // El relieve teselado, que tambien va en las sombras guardadas, es solo
        // del realista.
        staticGeometryChanged();
    }
    targets_dirty_ = true;         // otra resolucion interna
    sky_frames_skipped_ = 1000;    // el cielo y el IBL, sin esperar su turno
    path_tracing_reset_ = true;
}

// Compila lo que falta para dibujar con el PSX, repartido entre los hilos: en
// frio son unos segundos de compilador del controlador. true si ya esta todo; con
// `wait` no vuelve hasta entonces.
bool VulkanRenderer::preparePsx(bool wait) {
    if (psx_prepared_ || !initialized_) return true;  // (sin iniciar: selectPipeline)
    if (!psx_warmup_) {
        psx_warmup_ = std::make_shared<PsxWarmup>();
        PsxWarmup& warmup = *psx_warmup_;
        for (std::size_t i = 0; i < psx_surfaces_.size(); ++i) {
            const PsxSurface& surface = psx_surfaces_[i];
            if (surface.tried) continue;
            PsxWarmup::Surface& copy = warmup.surfaces.emplace_back();
            copy.index = i;
            copy.vertex = surface.vertex;
            copy.fragment = surface.fragment;
            copy.transparent = surface.transparent;
        }
        std::vector<std::function<void()>> tasks;
        for (int part = 0; part < SkinnedPass::kPsxParts; ++part) {
            tasks.emplace_back([this, part]() { skinned_pass_.preparePsx(device_, part); });
        }
        for (int part = 0; part < TerrainPass::kPsxParts; ++part) {
            tasks.emplace_back([this, part]() { terrain_pass_.preparePsx(part); });
        }
        tasks.emplace_back([this]() { foliage_pass_.preparePsx(); });
        tasks.emplace_back([this]() { voxel_pass_.preparePsx(); });
        tasks.emplace_back([this]() { lighting_pass_.ensurePsx(device_); });
        tasks.emplace_back([this]() { createPsxPresentPass(); });
        tasks.emplace_back([this]() { createPsxPostPass(); });
        for (PsxWarmup::Surface& surface : warmup.surfaces) {
            tasks.emplace_back([this, &surface]() {
                const compat::SpecializationScope scope(compat::kPsxConstant);
                surface.pipeline = skinned_pass_.createSurfacePipeline(device_, surface.vertex, surface.fragment, surface.transparent);
            });
        }
        const auto run = [](const std::function<void()>& task) {
            try {
                task();
            } catch (const std::exception& e) {
                std::cerr << "[Vulkan] Una parte del pipeline PSX no compilo: " << e.what() << "\n";
            }
        };
        if (wait) {
            core::parallelFor(tasks.size(), 1, [&](std::size_t begin, std::size_t end) {
                for (std::size_t i = begin; i < end; ++i) run(tasks[i]);
            });
        } else {
            warmup.left.store(static_cast<std::uint32_t>(tasks.size()));
            for (std::function<void()>& task : tasks) {
                device_.runTask([run, task = std::move(task), warmup = psx_warmup_]() {
                    run(task);
                    warmup->left.fetch_sub(1, std::memory_order_release);
                });
            }
        }
    }
    while (psx_warmup_->left.load(std::memory_order_acquire) != 0) {
        if (!wait) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    // Los .crshader que sigan siendo los mismos (pudieron recompilarse entre tanto).
    for (PsxWarmup::Surface& made : psx_warmup_->surfaces) {
        if (made.index >= psx_surfaces_.size()) continue;
        PsxSurface& surface = psx_surfaces_[made.index];
        if (surface.tried || !*made.pipeline || surface.transparent != made.transparent || surface.vertex != made.vertex ||
            surface.fragment != made.fragment) {
            continue;
        }
        surface.tried = true;
        surface.pipeline = std::move(made.pipeline);
    }
    psx_warmup_.reset();
    psx_prepared_ = true;
    return true;
}

void VulkanRenderer::setPsxSettings(const PsxSettings& settings) {
    const PsxSettings clean = clampPsxSettings(settings);
    if (clean == psx_) return;
    const bool resized = clean.lines != psx_.lines;
    const bool capped = (clean.triangles > 0) != (psx_.triangles > 0);
    psx_ = clean;
    if (!psx()) return;
    if (resized) targets_dirty_ = true;
    if (capped) staticGeometryChanged();  // las sombras guardadas llevan la otra malla
}

// Los ajustes en uso con el PSX: los del usuario, sin su escalador. Se declara
// FSR 1, que es espacial (sin jitter, historias ni contexto del fabricante),
// porque la imagen interna es menor que la ventana; de agrandarla se encarga
// recordPsxPost.
GraphicsSettings VulkanRenderer::psxGraphics() const {
    GraphicsSettings settings = user_graphics_;
    settings.upscaler = Upscaler::Fsr1;
    settings.quality = UpscaleQuality::Native;
    settings.custom_scale = 1.0f;
    return settings;
}

vk::Extent2D VulkanRenderer::psxRenderExtent() const {
    const vk::Extent2D output = outputExtent();
    if (xr_output_extent_.width > 0 && xr_output_extent_.height > 0) {
        // En el casco, la resolucion del ojo: con 240 lineas a un palmo de la
        // cara no se lee nada y marea. El resto del aspecto se queda.
        const float wanted = std::isfinite(user_graphics_.vr_render_scale)
                                 ? std::clamp(user_graphics_.vr_render_scale, 0.5f, 1.0f)
                                 : 1.0f;
        const float scale = std::min(wanted, vrVramScaleCap(hardware_.vram_mb, output.width, output.height));
        return vk::Extent2D{
            std::max(1u, static_cast<std::uint32_t>(std::lround(static_cast<float>(output.width) * scale))),
            std::max(1u, static_cast<std::uint32_t>(std::lround(static_cast<float>(output.height) * scale)))};
    }
    if (psx_full_resolution_) return output;
    const PsxExtent image = psxExtent(psx_, output.width, output.height);
    return vk::Extent2D{image.width, image.height};
}

// Los modos de depuracion de la vista Escena (Wireframe, Unlit, lightmaps) no
// llevan el aspecto PSX: si es la unica vista que se dibuja, va a la resolucion
// de la ventana. Con otra en PSX a la vez (la de Juego) comparten las imagenes y
// manda esa. Los frames de margen, porque cada vista cuenta como uno.
void VulkanRenderer::watchPsxResolution() {
    if (!psx()) return;
    const bool full = frame_count_ > psx_drawn_frame_ + 3;
    if (full == psx_full_resolution_) return;
    psx_full_resolution_ = full;
    targets_dirty_ = true;
}

void VulkanRenderer::createPsxBuffers() {
    psx_buffers_.resize(kMaxFramesInFlight);
    const GpuPsx empty{};
    for (VulkanBuffer& buffer : psx_buffers_) {
        buffer.create(device_, sizeof(GpuPsx), vk::BufferUsageFlagBits::eUniformBuffer,
                      vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
        buffer.write(&empty, sizeof(empty));
    }
}

void VulkanRenderer::destroyPsx() {
    psx_prepared_ = false;
    releasePsxPostImages();
    psx_post_sets_.clear();
    psx_post_pool_ = nullptr;
    psx_post_pass_.destroy();
    psx_post_tried_ = psx_post_ready_ = false;
    psx_present_sets_.clear();
    psx_present_pool_ = nullptr;
    psx_present_pass_.destroy();
    psx_present_tried_ = psx_present_ready_ = false;
    psx_surfaces_.clear();
    for (VulkanBuffer& buffer : psx_buffers_) buffer.destroy();
    psx_buffers_.clear();
}

// El pase final (psx_present.frag).
void VulkanRenderer::createPsxPresentPass() {
    if (psx_present_tried_) return;
    psx_present_tried_ = true;
    try {
        const std::array<vk::DescriptorType, 1> one_texture = {vk::DescriptorType::eCombinedImageSampler};
        FullscreenPassDesc desc{};
        desc.fragment_shader = "psx_present.frag.spv";
        desc.bindings = one_texture;
        desc.push_constant_size = sizeof(GpuPsxPresentPush);
        desc.color_format = kLdrFormat;
        desc.filter = vk::Filter::eNearest;
        psx_present_pass_.create(device_, desc);
        psx_present_ready_ = true;
    } catch (const std::exception& e) {
        std::cerr << "[Vulkan] Sin la salida del pipeline PSX (psx_present.frag): " << e.what() << "\n";
    }
}

// Con sus texturas de entrada, la primera vez que hace falta: un set para la
// imagen compuesta y otro para cada una del post-procesado.
bool VulkanRenderer::ensurePsxPresent() {
    createPsxPresentPass();
    if (psx_present_ready_ && psx_present_sets_.empty()) {
        try {
            constexpr std::uint32_t kSets = 1 + static_cast<std::uint32_t>(std::tuple_size_v<decltype(psx_post_images_)>);
            psx_present_sets_ = makePsxSets(device_, psx_present_pool_, psx_present_pass_, kSets, 1);
            writePsxPresentDescriptor();
        } catch (const std::exception& e) {
            psx_present_sets_.clear();
            psx_present_ready_ = false;  // (no se vuelve a intentar en cada frame)
            std::cerr << "[Vulkan] Sin la salida del pipeline PSX (psx_present.frag): " << e.what() << "\n";
        }
    }
    return !psx_present_sets_.empty();
}

// La imagen compuesta, que se rehace con cada tamano (updatePostDescriptors, con
// la GPU parada). Las del post-procesado van con ella.
void VulkanRenderer::writePsxPresentDescriptor() {
    releasePsxPostImages();
    if (psx_present_sets_.empty() || !early_ldr_.isValid()) return;
    writePsxTexture(device_, psx_present_sets_[0], 0, psx_present_pass_, early_ldr_);
}

// El post-procesado propio (psx_post.frag).
void VulkanRenderer::createPsxPostPass() {
    if (psx_post_tried_) return;
    psx_post_tried_ = true;
    try {
        const std::array<vk::DescriptorType, 2> two_textures = {vk::DescriptorType::eCombinedImageSampler,
                                                                vk::DescriptorType::eCombinedImageSampler};
        FullscreenPassDesc desc{};
        desc.fragment_shader = "psx_post.frag.spv";
        desc.bindings = two_textures;
        desc.push_constant_size = sizeof(GpuPsxPostPush);
        desc.color_format = kPsxPostFormat;
        desc.filter = vk::Filter::eNearest;
        psx_post_pass_.create(device_, desc);
        psx_post_ready_ = true;
    } catch (const std::exception& e) {
        std::cerr << "[Vulkan] Sin el post-procesado del pipeline PSX (psx_post.frag): " << e.what() << "\n";
    }
}

// Con sus imagenes, del tamano de la compuesta: la primera vez que hace falta y
// tras cada cambio de tamano.
bool VulkanRenderer::ensurePsxPost(const vk::raii::CommandBuffer& cmd) {
    createPsxPostPass();
    if (!psx_post_ready_ || !early_ldr_.isValid() || psx_present_sets_.size() <= psx_post_images_.size()) return false;
    if (psx_post_images_[0].isValid()) return true;
    try {
        if (psx_post_sets_.empty()) {
            psx_post_sets_ = makePsxSets(device_, psx_post_pool_, psx_post_pass_,
                                         static_cast<std::uint32_t>(psx_post_images_.size()), 2);
        }
        std::array<vk::ImageMemoryBarrier2, std::tuple_size_v<decltype(psx_post_images_)>> barriers{};
        for (std::size_t i = 0; i < psx_post_images_.size(); ++i) {
            VulkanImage& image = psx_post_images_[i];
            image.create(device_, early_ldr_.extent(), kPsxPostFormat,
                         vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled,
                         vk::ImageAspectFlagBits::eColor);
            device_.setObjectName(*image.handle(), ("PsxPost" + std::to_string(i)).c_str());
            // Todas se enlazan como textura antes de tener nada dentro.
            barriers[i].srcStageMask = vk::PipelineStageFlagBits2::eTopOfPipe;
            barriers[i].dstStageMask = vk::PipelineStageFlagBits2::eFragmentShader;
            barriers[i].dstAccessMask = vk::AccessFlagBits2::eShaderSampledRead;
            barriers[i].oldLayout = vk::ImageLayout::eUndefined;
            barriers[i].newLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
            barriers[i].image = *image.handle();
            barriers[i].subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
        }
        vk::DependencyInfo dependency{};
        dependency.setImageMemoryBarriers(barriers);
        compat::pipelineBarrier(cmd, dependency);
        for (std::size_t i = 0; i < psx_post_images_.size(); ++i) {
            writePsxTexture(device_, psx_post_sets_[i], 0, psx_post_pass_, early_ldr_);
            writePsxTexture(device_, psx_post_sets_[i], 1, psx_post_pass_, psx_post_images_[i == 0 ? 1 : 0]);  // la de antes
            writePsxTexture(device_, psx_present_sets_[1 + i], 0, psx_present_pass_, psx_post_images_[i]);
        }
        psx_post_last_ = -1;
        return true;
    } catch (const std::exception& e) {
        releasePsxPostImages();
        psx_post_ready_ = false;  // (no se vuelve a intentar en cada frame)
        std::cerr << "[Vulkan] Sin el post-procesado del pipeline PSX (psx_post.frag): " << e.what() << "\n";
        return false;
    }
}

// Con la GPU parada.
void VulkanRenderer::releasePsxPostImages() {
    for (VulkanImage& image : psx_post_images_) image.destroy();
    psx_post_last_ = -1;
}

// El uniform del PSX en el set 0 de la geometria (los modelos, el terreno, las
// plantas, los bloques y el vidrio lo comparten).
void VulkanRenderer::writePsxFrameDescriptor(std::uint32_t frame_index) {
    vk::DescriptorBufferInfo info{};
    info.buffer = *psx_buffers_[frame_index].handle();
    info.range = sizeof(GpuPsx);
    vk::WriteDescriptorSet write{};
    write.dstSet = *skin_sets_[frame_index];
    write.dstBinding = SkinnedPass::kPsxBinding;
    write.descriptorType = vk::DescriptorType::eUniformBuffer;
    write.setBufferInfo(info);
    device_.handle().updateDescriptorSets(write, nullptr);
}

// Al empezar a grabar una vista: cada pasada, con las pipelines que le tocan.
// Las del PSX se crean aqui la primera vez.
void VulkanRenderer::selectPipeline() {
    const bool now = psxNow();
    if (now) {
        psx_drawn_frame_ = frame_count_;
        preparePsx(true);  // (si se pidio antes de iniciar el renderizador)
    }
    skinned_pass_.setPsx(device_, now);
    terrain_pass_.setPsx(now);
    foliage_pass_.setPsx(now);
    foliage_pass_.setDrawLimit(psxReach());
    voxel_pass_.setPsx(now);
    if (now) lighting_pass_.ensurePsx(device_);
}

// La pipeline de un .crshader para esta vista; nula si no la hay (no compilo):
// el material va entonces con el shader estandar.
vk::Pipeline VulkanRenderer::surfacePipeline(std::int32_t shader) {
    if (shader < 0 || static_cast<std::size_t>(shader) >= surface_pipelines_.size()) return vk::Pipeline{};
    const auto index = static_cast<std::size_t>(shader);
    if (!skinned_pass_.psx()) return *surface_pipelines_[index];
    PsxSurface& surface = psx_surfaces_[index];
    if (!surface.tried) {
        surface.tried = true;
        try {
            const compat::SpecializationScope scope(compat::kPsxConstant);
            surface.pipeline = skinned_pass_.createSurfacePipeline(device_, surface.vertex, surface.fragment, surface.transparent);
        } catch (const std::exception& e) {
            std::cerr << "[Vulkan] Un shader de superficie no tiene version PSX (sus materiales van con el estandar): "
                      << e.what() << "\n";
        }
    }
    return *surface.pipeline;
}

// Metros que se ven: hasta donde su niebla lo tapa todo o hasta la distancia de
// dibujo.
float VulkanRenderer::psxReach() const {
    if (!psxNow()) return 0.0f;
    const PsxAir air = psxAir(psx_, post_.psx);
    const float reach = air.amount >= 1.0f ? air.end : 0.0f;
    if (psx_.draw_distance <= 0.0f) return reach;
    return reach > 0.0f ? std::min(reach, psx_.draw_distance) : psx_.draw_distance;
}

// Lo que leen los shaders del PSX en esta vista: la precision de los vertices,
// los limites de las texturas, el sol, la niebla y las luces.
void VulkanRenderer::updatePsx(const scene::Camera& camera, const scene::LightSet& lights, const GpuLights& light_data,
                               std::uint32_t frame_index) {
    if (!psxNow()) return;
    GpuPsx data{};
    // La profundidad de la proyeccion (Math.h): y + z / w en perspectiva, y * d +
    // z en ortografica. En el modo compatible no hay donde guardar la de verdad
    // para la iluminacion: sin orden por huecos.
    const core::Mat4& projection = camera_projection_;
    const bool ortho = std::abs(projection.m[2][3]) < 0.5f;
    data.depth = Vec4{device_.compatMode() ? 0.0f : psx_.depth_sort, -projection.m[2][2], projection.m[3][2], ortho ? 1.0f : 0.0f};
    const core::Mat4 view = camera.view();
    data.forward = Vec4{-view.m[0][2], -view.m[1][2], -view.m[2][2], -view.m[3][2]};
    if (psx_.fixed_point > 0.0f) {
        data.fixed_point = Vec4{psx_.fixed_point * std::max(std::abs(projection.m[0][0]), 1e-6f),
                                psx_.fixed_point * std::max(std::abs(projection.m[1][1]), 1e-6f), psx_.fixed_point, 1.0f};
    }
    const vk::Extent2D output = outputExtent();
    const PsxExtent image = psxExtent(psx_, output.width, output.height);
    if (psx_.vertex_snap > 0.0f) {
        data.grid.x = 0.5f * static_cast<float>(image.width) / psx_.vertex_snap;
        data.grid.y = 0.5f * static_cast<float>(image.height) / psx_.vertex_snap;
    }
    data.grid.z = psx_.affine;
    data.grid.w = kMaxWarp;
    data.texels = Vec4{static_cast<float>(psx_.texture_size),
                       psx_.color_bits < 8 ? static_cast<float>((1 << psx_.color_bits) - 1) : 0.0f,
                       psx_.texture_mips ? 1.0f : 0.0f, 0.0f};
    const Vec3 to_sun = core::length(lights.sun.direction) > 1e-6f ? core::normalize(lights.sun.direction) * -1.0f
                                                                   : Vec3{0.0f, 1.0f, 0.0f};
    data.sun = Vec4{to_sun.x, to_sun.y, to_sun.z, sunShadows() ? 1.0f : 0.0f};
    const PsxAir air = psxAir(psx_, post_.psx);
    data.fog = Vec4{air.start, air.end, air.amount, air.sky};
    data.fog_color = Vec4{air.color.x, air.color.y, air.color.z, air.ambient};
    data.info[1] = psx_.flat_shading ? 2u : psx_.vertex_lighting ? 0u : 1u;

    // --- Luces ---
    // Cada una cuesta en todos los vertices: las que mas alumbran cerca de la
    // camara. La ultima que cabe entra y sale sin saltos: su luz baja a cero
    // segun se acerca a la primera que se queda fuera.
    psx_lights_.clear();
    const auto add = [this](const Vec4& position_range, const Vec4& color, float intensity) -> GpuPsxLight& {
        std::pair<float, GpuPsxLight>& entry = psx_lights_.emplace_back();
        GpuPsxLight& light = entry.second;
        light.position = position_range;
        light.color = Vec4{color.x * intensity, color.y * intensity, color.z * intensity, 0.0f};
        light.cone.x = -2.0f;  // puntual
        const Vec3 offset{position_range.x - camera_position_.x, position_range.y - camera_position_.y,
                          position_range.z - camera_position_.z};
        const float reach = std::min(position_range.w / std::max(core::length(offset), 1e-3f), 4.0f);
        entry.first = std::max({light.color.x, light.color.y, light.color.z}) * reach * reach;
        return light;
    };
    for (std::int32_t i = 0; i < light_data.point_count; ++i) {
        const GpuPointLight& point = light_data.points[i];
        add(point.position_range, point.color_intensity, point.color_intensity.w).color.w = point.shadow.w;
    }
    for (std::int32_t i = 0; i < light_data.spot_count; ++i) {
        const GpuSpotLight& spot = light_data.spots[i];
        GpuPsxLight& light = add(spot.position_range, spot.color_inner, spot.direction_intensity.w);
        light.direction = Vec4{spot.direction_intensity.x, spot.direction_intensity.y, spot.direction_intensity.z,
                               spot.color_inner.w};
        light.cone.x = spot.outer_shadow.x;
    }
    for (const GpuClusterLight& other : cluster_lights_) {
        GpuPsxLight& light = add(other.position_range, other.color_intensity, other.color_intensity.w);
        if (other.params.x < -2.5f) {
            light.cone.y = std::max(other.direction_inner.x, 0.01f);  // de particula: caida lineal
        } else if (other.params.x < -1.5f) {
            light.color.w = other.direction_inner.w;
        } else {
            light.direction = other.direction_inner;
            light.cone.x = other.params.x;
        }
    }
    std::size_t count = psx_lights_.size();
    const auto most = static_cast<std::size_t>(std::clamp(psx_.lights, 0, static_cast<std::int32_t>(GpuPsx::kMaxLights)));
    if (count > most) {
        count = most;
        std::nth_element(psx_lights_.begin(), psx_lights_.begin() + static_cast<std::ptrdiff_t>(most), psx_lights_.end(),
                         [](const auto& a, const auto& b) { return a.first > b.first; });
        const float cut = std::max(psx_lights_[most].first, 1e-6f);
        for (std::size_t i = 0; i < count; ++i) {
            const float fade = std::clamp((psx_lights_[i].first - cut) / (0.35f * cut), 0.0f, 1.0f);
            Vec4& color = psx_lights_[i].second.color;
            color = Vec4{color.x * fade, color.y * fade, color.z * fade, color.w};
        }
    }
    for (std::size_t i = 0; i < count; ++i) data.lights[i] = psx_lights_[i].second;
    data.info[0] = static_cast<std::uint32_t>(count);
    psx_buffers_[frame_index].write(&data, sizeof(data));
}

// El agua, el vidrio, las particulas y los efectos: la misma niebla recta que lo
// opaco, y nada de la de altura, el volumen del aire ni las nubes.
void VulkanRenderer::psxTransparentFog(GpuTransparentFog& fog) const {
    if (!psxNow()) return;
    const PsxAir air = psxAir(psx_, post_.psx);
    fog.straight = Vec4{air.start, air.end, air.amount, 1.0f};
    fog.straight_color = Vec4{air.color.x, air.color.y, air.color.z, air.sky};
}

}  // namespace cramion::gfx
