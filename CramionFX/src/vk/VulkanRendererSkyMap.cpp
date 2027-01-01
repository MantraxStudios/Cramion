// VulkanRenderer: la oclusion del cielo vista desde arriba y el autoenfoque
// suave de la profundidad de campo. Aparte para no engordar VulkanRenderer.cpp.

#include "CramionFX/vk/VulkanCompat.h"
#include "CramionFX/vk/VulkanRenderer.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <future>
#include <mutex>
#include <utility>
#include <vector>

#include "CramionFX/scene/Scene.h"
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iostream>

namespace cramion::gfx {
namespace {

void pipelineBarrier(const vk::raii::CommandBuffer& cmd, const vk::ImageMemoryBarrier2& barrier) {
    vk::DependencyInfo dependency{};
    dependency.setImageMemoryBarriers(barrier);
    compat::pipelineBarrier(cmd, dependency);
}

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

}  // namespace

// --- Oclusion del cielo desde arriba (sin trazado de rayos) ---
//
// Lo que tapa el cielo de un punto suele estar ENCIMA de el: la copa de los
// arboles, un tejado, un voladizo. La GI de pantalla no lo ve si no sale en
// pantalla (mirando al suelo de un bosque, las copas quedan fuera) y el
// sotobosque recibia todo el cielo: un bosque iluminado como un prado.
//
// Dos mapas de profundidad vistos desde arriba alrededor de la camara: solo el
// terreno y todo (terreno, escenario y arboles). lighting.frag busca alrededor
// de cada punto lo que esta por encima de el y no es el propio relieve
// (skyMapVisibility). Se rehacen al moverse la camara o cada pocos segundos.
// Con trazado de rayos no hace falta: la GI de rayos ya lo ve.

namespace {
constexpr std::uint32_t kSkyMapSize = 512;
constexpr float kSkyMapExtent = 160.0f;  // m de lado (31 cm por texel)
constexpr float kSkyMapAbove = 120.0f;   // m sobre la camara desde donde se mira
constexpr float kSkyMapRange = 400.0f;   // m de profundidad que cubre

// Presupuesto de VRAM del streaming de modelos (fracciones del presupuesto que
// da VK_EXT_memory_budget al proceso). Por encima de kVramTarget salen los
// menos vistos aunque no lleven IdleSeconds fuera de vista; por debajo de
// kVramRelaxed no sale nada visto en los ultimos streaming_relaxed_seconds_
// (render.streaming.RelaxedIdleSeconds, 30 s por defecto; girar la
// camara no obliga a resubir lo que acaba de salir de cuadro).
constexpr std::uint64_t kVramTargetPercent = 80;
// CRAMION_VRAM_TARGET_PERCENT=N cambia el objetivo (pruebas: forzar la
// presion en una GPU grande).
std::uint64_t vramTargetPercent() {
    static const std::uint64_t percent = []() -> std::uint64_t {
        const char* text = std::getenv("CRAMION_VRAM_TARGET_PERCENT");
        const long value = text != nullptr ? std::strtol(text, nullptr, 10) : 0;
        return value >= 1 && value <= 100 ? static_cast<std::uint64_t>(value) : kVramTargetPercent;
    }();
    return percent;
}
constexpr std::uint64_t kVramRelaxedPercent = 60;
// Hasta donde se puede subir el detalle de las texturas (por encima del objetivo: lo que
// llena la pantalla vale mas que guardar lo que no se ve).
std::uint64_t vramRaisePercent() { return std::min<std::uint64_t>(92, vramTargetPercent() + 12); }
// Con presion: lo que lleve al menos esto sin verse ya puede salir.
constexpr float kPressureIdleSeconds = 1.0f;

// Lo que ocupa (aprox.) un modelo en la GPU: mallas y texturas al detalle
// `texture_lod`. Solo para estimar cuanto libera una expulsion hasta la
// siguiente medida de la VRAM (las texturas compartidas cuentan de mas).
std::uint64_t modelGpuBytes(const asset::ModelData& model, int texture_lod) {
    std::uint64_t bytes = static_cast<std::uint64_t>(model.vertices.size()) * sizeof(asset::SkinnedVertex) +
                          (static_cast<std::uint64_t>(model.indices.size()) + model.lod_indices.size()) * 4u;
    const int lod = std::clamp(texture_lod, 0, asset::kMaxTextureLod);
    for (const asset::TextureData& texture : model.textures) {
        std::uint64_t size = texture.pixels.size();
        if (texture.format == asset::TextureFormat::Rgba8) size += size / 3;  // los mips de la GPU
        if (size == 0) size = 4ull << 20;  // perezosa: sin saber, una 1024 RGBA8
        bytes += size >> (2 * lod);
    }
    return bytes;
}
}  // namespace

bool VulkanRenderer::skyMapWanted() const {
    const SceneDrawMode mode = drawModeNow();
    // Con la iluminacion ligera (lighting.frag, kLite) no se lee: se dibujaba
    // igual, y es el camino de las GPU de gama baja (sin rayos).
    return sky_occlusion_enabled_ && !simpleLighting() && !rayTracingActive() && !liteLighting() &&  // UNLIT, PSX
           mode != SceneDrawMode::Unlit &&
           mode != SceneDrawMode::Wireframe && *sky_map_scene_.handle() != nullptr;
}

void VulkanRenderer::createSkyMap() {
    for (VulkanImage* image : {&sky_map_terrain_, &sky_map_scene_}) {
        image->create(device_, vk::Extent2D{kSkyMapSize, kSkyMapSize}, shadow_map_.format(),
                      vk::ImageUsageFlagBits::eDepthStencilAttachment | vk::ImageUsageFlagBits::eSampled |
                          vk::ImageUsageFlagBits::eTransferDst,
                      vk::ImageAspectFlagBits::eDepth);
        // Hasta dibujarlo: vacio (profundidad maxima) y ya como textura.
        const vk::Image handle = *image->handle();
        device_.submitOneTime([&](const vk::raii::CommandBuffer& cmd) {
            const vk::ImageSubresourceRange range{vk::ImageAspectFlagBits::eDepth, 0, 1, 0, 1};
            vk::ImageMemoryBarrier2 barrier{};
            barrier.dstStageMask = vk::PipelineStageFlagBits2::eTransfer;
            barrier.dstAccessMask = vk::AccessFlagBits2::eTransferWrite;
            barrier.oldLayout = vk::ImageLayout::eUndefined;
            barrier.newLayout = vk::ImageLayout::eTransferDstOptimal;
            barrier.image = handle;
            barrier.subresourceRange = range;
            pipelineBarrier(cmd, barrier);
            cmd.clearDepthStencilImage(handle, vk::ImageLayout::eTransferDstOptimal, vk::ClearDepthStencilValue{1.0f, 0},
                                       range);
            barrier.srcStageMask = vk::PipelineStageFlagBits2::eTransfer;
            barrier.srcAccessMask = vk::AccessFlagBits2::eTransferWrite;
            barrier.dstStageMask = vk::PipelineStageFlagBits2::eFragmentShader;
            barrier.dstAccessMask = vk::AccessFlagBits2::eShaderSampledRead;
            barrier.oldLayout = vk::ImageLayout::eTransferDstOptimal;
            barrier.newLayout = compat::depthReadOnlyLayout();
            pipelineBarrier(cmd, barrier);
        });
    }
    sky_map_drawn_ = false;
}

void VulkanRenderer::planSkyMap() {
    if (isolated()) return;
    if (!skyMapWanted()) {
        // Sin usarse (iluminacion ligera, rayos...): lo dibujado se queda
        // viejo; cuando vuelva a hacer falta se rehace en ese mismo frame.
        sky_map_age_ = 1u << 20;
        return;
    }
    const core::Vec3 camera = camera_position_;
    ++sky_map_age_;
    const float dx = camera.x - sky_map_center_.x;
    const float dz = camera.z - sky_map_center_.z;
    // Al moverse, al subir o bajar mucho, cada ~3 s (lo que se mueve) o si
    // aparecen o desaparecen cosas.
    const bool due = !sky_map_drawn_ || dx * dx + dz * dz > 12.0f * 12.0f ||
                     std::abs(camera.y - sky_map_center_.y) > 25.0f || sky_map_age_ > 180 || actor_set_changed_;
    if (!due) return;
    // Encajado en la rejilla de 4 texeles: al moverse no tiembla.
    const float snap = kSkyMapExtent / static_cast<float>(kSkyMapSize) * 4.0f;
    const float cx = std::round(camera.x / snap) * snap;
    const float cz = std::round(camera.z / snap) * snap;
    const float half = kSkyMapExtent * 0.5f;
    const float top = camera.y + kSkyMapAbove;
    const core::Vec3 eye{cx, top, cz};
    // Mirando hacia abajo con "arriba" = -z: x del mapa = x del mundo y v
    // crece con z (la proyeccion de Vulkan invierte la y).
    const core::Mat4 view = core::lookAt(eye, core::Vec3{cx, top - 1.0f, cz}, core::Vec3{0.0f, 0.0f, -1.0f});
    sky_map_view_projection_ = core::orthographic(-half, half, -half, half, 0.0f, kSkyMapRange) * view;
    sky_map_params_ = core::Vec4{cx - half, cz - half, kSkyMapExtent, 1.0f};
    sky_map_depth_ = core::Vec4{top, kSkyMapRange, 0.0f, 0.0f};
    sky_map_center_ = camera;
    sky_map_age_ = 0;
    sky_map_redraw_ = true;
}

void VulkanRenderer::recordSkyMap(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index) {
    sky_map_redraw_ = false;
    const vk::Extent2D extent{kSkyMapSize, kSkyMapSize};
    const vk::ImageSubresourceRange range{vk::ImageAspectFlagBits::eDepth, 0, 1, 0, 1};
    const auto draw = [&](VulkanImage& image, bool everything) {
        vk::ImageMemoryBarrier2 to_attachment{};
        to_attachment.srcStageMask = vk::PipelineStageFlagBits2::eFragmentShader;
        to_attachment.srcAccessMask = vk::AccessFlagBits2::eShaderSampledRead;
        to_attachment.dstStageMask =
            vk::PipelineStageFlagBits2::eEarlyFragmentTests | vk::PipelineStageFlagBits2::eLateFragmentTests;
        to_attachment.dstAccessMask =
            vk::AccessFlagBits2::eDepthStencilAttachmentRead | vk::AccessFlagBits2::eDepthStencilAttachmentWrite;
        to_attachment.oldLayout = vk::ImageLayout::eUndefined;
        to_attachment.newLayout = compat::depthAttachmentLayout();
        to_attachment.image = *image.handle();
        to_attachment.subresourceRange = range;
        pipelineBarrier(cmd, to_attachment);

        vk::RenderingAttachmentInfo depth_attachment{};
        depth_attachment.imageView = *image.view();
        depth_attachment.imageLayout = compat::depthAttachmentLayout();
        depth_attachment.loadOp = vk::AttachmentLoadOp::eClear;
        depth_attachment.storeOp = vk::AttachmentStoreOp::eStore;
        depth_attachment.clearValue = vk::ClearValue{vk::ClearDepthStencilValue{1.0f, 0}};
        vk::RenderingInfo rendering_info{};
        rendering_info.renderArea = vk::Rect2D{vk::Offset2D{0, 0}, extent};
        rendering_info.layerCount = 1;
        rendering_info.pDepthAttachment = &depth_attachment;
        compat::beginRendering(cmd, rendering_info);
        cmd.setViewport(0, vk::Viewport{0.0f, 0.0f, static_cast<float>(extent.width),
                                        static_cast<float>(extent.height), 0.0f, 1.0f});
        cmd.setScissor(0, vk::Rect2D{vk::Offset2D{0, 0}, extent});
        // El terreno con sus trozos dentro de la caja (como una luz local).
        terrain_pass_.recordShadow(cmd, frame_index, skin_sets_[frame_index], sky_map_view_projection_, true);
        if (everything) {
            foliage_pass_.recordShadow(cmd, frame_index, skin_sets_[frame_index], sky_map_view_projection_,
                                       static_cast<int>(FoliagePass::kSkyShadowView));
            recordActorShadows(cmd, frame_index, sky_map_view_projection_);
            // Los bloques tambien tapan el cielo (techos de cuevas y casas):
            // sin esto, lo que no es voxel dentro de una cueva recibia todo el
            // cielo sin rayos. Los voxeles mismos no lo leen (lighting.frag:
            // ya llevan su luz del cielo propagada por celdas).
            voxel_pass_.recordShadow(cmd, frame_index, skin_sets_[frame_index], sky_map_view_projection_);
        }
        compat::endRendering(cmd);

        vk::ImageMemoryBarrier2 to_read = to_attachment;
        to_read.srcStageMask = vk::PipelineStageFlagBits2::eLateFragmentTests;
        to_read.srcAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentWrite;
        to_read.dstStageMask = vk::PipelineStageFlagBits2::eFragmentShader;
        to_read.dstAccessMask = vk::AccessFlagBits2::eShaderSampledRead;
        to_read.oldLayout = compat::depthAttachmentLayout();
        to_read.newLayout = compat::depthReadOnlyLayout();
        pipelineBarrier(cmd, to_read);
    };
    draw(sky_map_terrain_, false);
    draw(sky_map_scene_, true);
    if (!sky_map_drawn_) std::cout << "[Vulkan] Oclusion del cielo desde arriba: activa\n";
    sky_map_drawn_ = true;
}

std::uint32_t VulkanRenderer::evictedModelCount() const {
    return static_cast<std::uint32_t>(std::count(model_evicted_.begin(), model_evicted_.end(), true));
}

void VulkanRenderer::evictModel(std::uint32_t index) {
    if (!modelResident(index)) return;
    if (model_evicted_.size() < skinned_models_.size()) model_evicted_.resize(skinned_models_.size(), false);
    // Los frames en vuelo aun pueden usarlo (la escena de rayos tiene las suyas).
    retired_models_.push_back(RetiredModel{std::move(skinned_models_[index]), kMaxFramesInFlight + 1});
    skinned_models_[index] = SkinnedModel{};
    model_evicted_[index] = true;
    bumpModelRevision(index);
    // (La escena de rayos no se rehace: conserva su copia del modelo. Las
    // sombras cacheadas tampoco: no se veia, y rehacerlas todas era un tiron.)
}

// Un trabajo de subida de un modelo, compartido con su hilo. El hilo no toca
// el renderizador ni la escena si al empezar lo encuentra cancelado.
struct VulkanRenderer::ModelJobState {
    enum class Stage { Queued, Running, Done, Cancelled };
    std::mutex mutex;
    std::condition_variable cv;
    Stage stage = Stage::Queued;
    std::unique_ptr<SkinnedModel> model;
};

bool VulkanRenderer::modelJobReady(const ModelJob& job) {
    if (!job.state) return true;
    ModelJobState& state = *job.state;
    const std::lock_guard lock(state.mutex);
    if (state.stage == ModelJobState::Stage::Cancelled) return true;
    if (state.stage != ModelJobState::Stage::Done) return false;
    // Ademas, sus copias en la GPU (el hilo no espera a la GPU: lo mira aqui
    // el hilo principal, sin bloquear).
    return !state.model || state.model->uploadReady();
}

std::unique_ptr<SkinnedModel> VulkanRenderer::takeModelJob(ModelJob& job) {
    if (!job.state) return nullptr;
    const std::lock_guard lock(job.state->mutex);
    return std::move(job.state->model);
}

void VulkanRenderer::waitModelJob(const ModelJob& job) {
    if (!job.state) return;
    std::unique_lock lock(job.state->mutex);
    job.state->cv.wait(lock, [&]() {
        return job.state->stage == ModelJobState::Stage::Done || job.state->stage == ModelJobState::Stage::Cancelled;
    });
}

bool VulkanRenderer::modelJobPending(std::uint32_t index) const {
    return std::any_of(model_jobs_.begin(), model_jobs_.end(), [&](const ModelJob& job) { return job.index == index; });
}

void VulkanRenderer::reuploadModelAsync(const scene::Scene& scene, std::uint32_t index) {
    if (!initialized_ || index >= uploadedModelCount() || index >= scene.models().size()) return;
    // Una subida de antes (otro detalle, o la vuelta del streaming) traeria los
    // datos viejos: fuera.
    if (modelJobPending(index)) finishModelJobs(index, index + 1);
    if (!modelResident(index)) return;  // fuera de la GPU: volvera con los nuevos
    launchModelJob(scene, index, skinned_models_[index].textureLod(), false);
    model_jobs_.back().changed = true;
}

void VulkanRenderer::launchModelJob(const scene::Scene& scene, std::uint32_t index, int texture_lod, bool restore,
                                    bool append, float texel_need) {
    if (index >= scene.models().size()) return;
    // Antes de que la escena cambie o quite un modelo, el hilo que lo lee
    // termina (y lo suyo se tira). weak_ptr: la escena puede durar mas que el
    // renderizador.
    scene.setModelWriteHook([this, alive = std::weak_ptr<bool>(model_jobs_alive_)](std::uint32_t first,
                                                                                   std::uint32_t last) {
        if (alive.lock()) finishModelJobs(first, last);
    });
    const asset::ModelData* data = scene.models()[index].get();
    ModelJob job;
    job.index = index;
    job.texture_lod = texture_lod;
    job.restore = restore;
    job.append = append;
    // Lo lento (leer y convertir texturas, grabar sus copias) va en los hilos
    // de streaming del dispositivo (antes un std::async: un hilo del sistema
    // nuevo por modelo). No se espera a la GPU: el modelo entra cuando su
    // lote termina (modelJobReady).
    auto state = std::make_shared<ModelJobState>();
    job.state = state;
    device_.runStreamingTask([this, state, data, texture_lod, texel_need]() {
        {
            const std::lock_guard lock(state->mutex);
            if (state->stage == ModelJobState::Stage::Cancelled) return;  // la escena cambio: no tocar `data`
            state->stage = ModelJobState::Stage::Running;
        }
        std::unique_ptr<SkinnedModel> model;
        try {
            model = std::make_unique<SkinnedModel>();
            model->create(device_, *data, skinned_pass_, texture_lod, false, texel_need);
        } catch (const std::exception& e) {
            std::cerr << "[Streaming] No se pudo subir un modelo: " << e.what() << "\n";
            model.reset();
        }
        {
            const std::lock_guard lock(state->mutex);
            state->model = std::move(model);
            state->stage = ModelJobState::Stage::Done;
        }
        state->cv.notify_all();
    });
    model_jobs_.push_back(std::move(job));
}

void VulkanRenderer::finishModelJobs(std::uint32_t first, std::uint32_t last) {
    for (auto it = model_jobs_.begin(); it != model_jobs_.end();) {
        if (it->index < first || it->index >= last) {
            ++it;
            continue;
        }
        if (it->state) {
            // En cola: se cancela (el hilo ni lo empieza). En marcha: se
            // espera a que termine. Lo que traiga se tira (la GPU nunca lo
            // dibujo; si aun lo copia, su lote lo mantiene vivo).
            std::unique_lock lock(it->state->mutex);
            if (it->state->stage == ModelJobState::Stage::Queued) {
                it->state->stage = ModelJobState::Stage::Cancelled;
            } else {
                it->state->cv.wait(lock, [&]() {
                    return it->state->stage == ModelJobState::Stage::Done ||
                           it->state->stage == ModelJobState::Stage::Cancelled;
                });
            }
            std::unique_ptr<SkinnedModel> discarded = std::move(it->state->model);
            lock.unlock();
        }
        it = model_jobs_.erase(it);
    }
}

// --- Streaming de la memoria de video (residencia de los modelos) ---
//
// Cada frame updateActors mide lo grande que se ve cada modelo (la mayor de
// sus instancias, en pixeles). Si lleva `streaming_idle_seconds_` por debajo de
// `streaming_min_pixels_` (no se distingue: el recorte por tamano ya ni lo
// dibujaba), sus mallas y texturas salen de la GPU; en cuanto una instancia
// se acerca, vuelve a subirse desde la copia de la CPU en otro hilo y entra
// cuando esta lista. El detalle de las texturas cambia igual: el modelo se
// rehace en otro hilo y mientras tanto se ve el de antes. Que mips necesita
// cada uno no sale de lo grande que se ve sino de contar texeles contra
// pixeles, como hace la GPU al elegir el mip (asset/TextureDetail.h).

float VulkanRenderer::texelPixelsPerMeter(const scene::Camera& camera) const {
    // A la resolucion de salida: el sesgo de mips de los escaladores ya pide los
    // de esa imagen, y asi el presupuesto puede bajar la interna sin que las
    // texturas entren y salgan. Una Render Texture, a la suya.
    std::uint32_t height = std::max(render_extent_.height, 1u);
    if (render_texture_target_ < 0) height = std::max(height, outputExtent().height);
    const float bias = std::isfinite(user_graphics_.texture_lod_bias)
                           ? std::clamp(user_graphics_.texture_lod_bias, -1.0f, 2.0f)
                           : 0.0f;
    return std::abs(camera.projection().m[1][1]) * 0.5f * static_cast<float>(height) * std::exp2(-bias);
}

float VulkanRenderer::texelNeed(const scene::Actor& actor, const core::Vec3& eye, float pixels_per_meter,
                                bool orthographic) const {
    if (orthographic) return actor.bounds_radius * pixels_per_meter;
    float nearest = core::length(actor.bounds_center - eye) - actor.bounds_radius;
    // Cerca de su esfera o dentro: la de una pared larga o una casa abarca mucho
    // aire. Con su caja se sabe a cuanto esta de verdad.
    if (nearest < actor.bounds_radius * 0.5f && actor.model < model_texels_.size() && model_texels_[actor.model].rigid) {
        const ModelTexels& model = model_texels_[actor.model];
        const std::vector<core::Mat4>& bones = actor.animator.boneMatrices();
        nearest = std::max(nearest, asset::boxSurfaceDistance(bones.empty() ? actor.transform : actor.transform * bones[0],
                                                              model.box_min, model.box_max, eye));
    }
    return actor.bounds_radius * pixels_per_meter / std::max(nearest, 0.2f);
}

int VulkanRenderer::wantedTextureLod(std::uint32_t model, float need) const {
    const float texels = model < model_texels_.size() ? model_texels_[model].texels : -1.0f;
    if (texels < 0.0f) return 2;
    if (texels == 0.0f) return 0;  // una paleta: con menos mips se mezclan sus colores
    // Con la VRAM justa, cada uno cede segun lo grande que se ve.
    const float pixels = model < model_pixels_.size() ? model_pixels_[model] : 0.0f;
    const float coverage = pixels / (0.5f * static_cast<float>(std::max(render_extent_.height, 1u)));
    const float share = texture_pixel_scale_ > 1.0f ? std::pow(texture_pixel_scale_, asset::textureLodShare(coverage)) : 1.0f;
    return std::clamp(asset::textureLodFor(texels, need / share) + texture_lod_bias_, 0, asset::kMaxTextureLod);
}

void VulkanRenderer::streamModels(const scene::Scene& scene) {
    const auto now = std::chrono::steady_clock::now();
    // Diagnostico (cada 2 s, solo si hubo algo): que sube el streaming y
    // cuanta VRAM queda. La VRAM se mira cada medio segundo (no es gratis).
    static auto report_at = now;
    static auto vram_at = now - std::chrono::seconds(1);
    static std::uint64_t vram_used = 0, vram_budget = 0, vram_empty = 0;
    static bool vram_crowded = false;
    static int restores = 0, texture_uploads = 0, evictions = 0;
    if (now - vram_at > std::chrono::milliseconds(500)) {
        vram_at = now;
        if (!device_.videoMemory(vram_used, vram_budget)) vram_used = vram_budget = 0;
        // Pegado al tope del sistema (con huecos y todo): el driver ya empieza a sacar
        // cosas a la memoria del PC.
        vram_crowded = vram_used > vram_budget / 100 * 97;
        // Ni asi cabe: el mapa de sombras del sol cede sitio (con el objetivo de pruebas, en proporcion).
        watchShadowMemory(vram_used, vram_budget / kVramTargetPercent * vramTargetPercent(), vram_crowded);
        // Los huecos que dejo lo que se fue (dentro de los bloques del asignador) cuentan
        // como usados, pero lo siguiente cabe en ellos (casi todo: tres cuartos). Sin
        // restarlos, la VRAM parecia llena para siempre y no volvia a subir el detalle.
        vram_empty = std::min(vram_used, device_.reusableVideoMemory() / 4 * 3);
        vram_used -= vram_empty;
    }
    // Presion de VRAM (ver kVramTargetPercent). vram_used se rebaja con lo que
    // se va expulsando (estimado) hasta la siguiente medida: sin eso, en el
    // medio segundo hasta medir otra vez saldria todo.
    const std::uint64_t vram_target = vram_budget / 100 * vramTargetPercent();
    const bool vram_pressure = model_streaming_ && vram_budget > 0 && (vram_used > vram_target || vram_crowded);
    const bool vram_relaxed = vram_budget > 0 && !vram_pressure &&
                              vram_used < vram_budget / 100 * std::min(kVramRelaxedPercent, vramTargetPercent());
    vram_relaxed_ = vram_relaxed;
    const std::uint64_t vram_raise = vram_budget / 100 * vramRaisePercent();
    // Lo que se tiene delante puede apurar mas mientras las texturas no pasen de
    // su parte (un quinto): con otro programa ocupando la GPU, los destinos y las
    // mallas la llenaban solos y las texturas se quedaban a un octavo para siempre.
    const std::uint64_t vram_raise_near =
        gpuMemoryBytes(GpuMemoryKind::Texture) < vram_budget / 5 ? std::max(vram_raise, vram_budget / 100 * 96) : vram_raise;
    // Lo que solo ven ya los rayos (modelos fuera de la GPU) no necesita sus mips grandes.
    ray_tracing_.setIdleTextureSize(vram_budget == 0 || vram_relaxed ? 0u : vram_pressure ? 256u : 512u);
    if (now - report_at > std::chrono::seconds(2)) {
        if (restores + texture_uploads + evictions > 0) {
            const RayTracing::TextureUse rays = ray_tracing_.textureUse();
            std::cout << "[Streaming] 2 s: " << restores << " modelos vueltos, " << texture_uploads
                      << " cambios de detalle de texturas, " << evictions << " fuera; en hilos " << model_jobs_.size()
                      << ", retirados " << retired_models_.size() << ", texturas de los rayos " << rays.count
                      << " (solo suyas " << rays.only_rays << ", " << rays.only_rays_bytes / (1024 * 1024)
                      << " MB; achicadas " << rays.reduced << ")"
                      << "; VRAM " << vram_used / (1024 * 1024) << " de " << vram_budget / (1024 * 1024)
                      << " MB y " << vram_empty / (1024 * 1024) << " en huecos"
                      << (vram_crowded ? " (LLENA)" : "") << ", detalle entre " << texture_pixel_scale_
                      << " [texturas " << gpuMemoryBytes(GpuMemoryKind::Texture) / (1024 * 1024) << " MB, imagenes "
                      << gpuMemoryBytes(GpuMemoryKind::Image) / (1024 * 1024) << " MB, buffers "
                      << gpuMemoryBytes(GpuMemoryKind::Buffer) / (1024 * 1024) << " MB, CPU-visibles "
                      << gpuMemoryBytes(GpuMemoryKind::Staging) / (1024 * 1024) << " MB; " << skinned_models_.size()
                      << " modelos]\n";
        }
        report_at = now;
        restores = texture_uploads = evictions = 0;
    }

    const std::uint32_t count = std::min(static_cast<std::uint32_t>(scene.models().size()), uploadedModelCount());
    if (model_last_seen_.size() < count) model_last_seen_.resize(count, now);
    if (model_evicted_.size() < count) model_evicted_.resize(count, false);
    if (model_lod_since_.size() < count) model_lod_since_.resize(count, now);

    // Lo que terminaron los hilos entra ya (solo mover punteros: sin esperas).
    for (auto it = model_jobs_.begin(); it != model_jobs_.end();) {
        // (Los nuevos los mete uploadNewModels, en orden.)
        if (it->append || !modelJobReady(*it)) {
            ++it;
            continue;
        }
        std::unique_ptr<SkinnedModel> fresh = takeModelJob(*it);
        const std::uint32_t index = it->index;
        const bool restore = it->restore;
        const bool changed = it->changed;
        it = model_jobs_.erase(it);
        if (!fresh || index >= count) continue;
        installModel(scene, index, std::move(*fresh), !changed);
        model_lod_since_[index] = now;
        ++(restore ? restores : texture_uploads);
    }

    if (model_lod_retry_.size() < count) model_lod_retry_.resize(count, now);
    // Si algo grande no cabe, todos piden un poco menos (lo pequeno en pantalla baja y
    // deja sitio); con VRAM de sobra, poco a poco, otra vez lo que les toca.
    if (now - texture_scale_at_ > std::chrono::milliseconds(500)) {
        texture_scale_at_ = now;
        // Cada vez que se pide mas y no cabe se espera el doble antes de volver a probar
        // (3 .. 48 s): parado, el detalle se queda quieto en lo que cabe. Al moverse, de nuevo pronto.
        const core::Vec3 camera = scene.camera().position();
        if (core::length(camera - texture_hold_camera_) > 8.0f) {
            texture_hold_camera_ = camera;
            texture_hold_ = 0.0f;
        }
        if (texture_blocked_ && texture_lowering_ > 0) {
            // Aun hay quien tiene que bajar: que deje su sitio antes de pedir menos a todos.
            texture_hold_until_ = std::max(texture_hold_until_, now + std::chrono::seconds(2));
        } else if (texture_blocked_) {
            texture_pixel_scale_ = std::min(texture_pixel_scale_ * 1.15f, 16.0f);
            if (now >= texture_hold_until_) texture_hold_ = std::clamp(texture_hold_ * 2.0f, 3.0f, 48.0f);
            texture_hold_until_ = now + std::chrono::milliseconds(static_cast<int>(texture_hold_ * 1000.0f));
        } else if (texture_pixel_scale_ > 1.0f && now >= texture_hold_until_ && !vram_crowded &&
                   vram_used < vram_raise / 100 * 95) {
            // (Con mucho sitio, mas deprisa.)
            texture_pixel_scale_ =
                std::max(texture_pixel_scale_ / (vram_used < vram_raise / 100 * 85 ? 1.15f : 1.05f), 1.0f);
        }
        texture_blocked_ = false;
    }
    const auto need_of = [&](std::uint32_t i) { return i < model_texel_need_.size() ? model_texel_need_[i] : 0.0f; };
    // Con sitio de sobra se pide un poco antes de que haga falta: al acercarse,
    // el mip ya esta cuando la GPU lo quiere.
    const float ahead = vram_relaxed && texture_pixel_scale_ <= 1.0f ? 1.3f : 1.0f;
    // Pocos hilos a la vez: el resto espera su turno (los que mas se notan antes).
    const std::size_t kMaxJobs = vram_crowded ? 2 : 3;
    constexpr std::size_t kMaxLowerJobs = 4;  // con los que bajan de detalle (ceden sitio)

    // Vuelven los que se ven, con el detalle de texturas que ya piden.
    // Un modelo "solo base de variantes" (Scene::variantBaseOnly) sin el
    // streaming: vuelve (o sube por primera vez) solo si alguna instancia lo
    // dibuja, y cuenta como visto mientras alguna lo dibuje.
    std::vector<std::pair<float, std::uint32_t>> wanted;
    for (std::uint32_t i = 0; i < count; ++i) {
        const float pixels = i < model_pixels_.size() ? model_pixels_[i] : 0.0f;
        const bool base_only = scene.variantBaseOnly(i);
        if (pixels >= streaming_min_pixels_ || (!model_streaming_ && base_only && pixels > 0.0f)) {
            model_last_seen_[i] = now;
        }
        const bool want_back = pixels >= streaming_min_pixels_ || (!model_streaming_ && (!base_only || pixels > 0.0f));
        if (model_evicted_[i] && want_back && !modelJobPending(i)) {
            wanted.emplace_back(pixels, i);
        }
    }
    std::sort(wanted.begin(), wanted.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    for (const auto& [pixels, index] : wanted) {
        if (model_jobs_.size() >= kMaxJobs) break;
        if (!texture_streaming_) {
            launchModelJob(scene, index, 0, true);
        } else if (index < model_texels_.size() && model_texels_[index].texels >= 0.0f) {
            launchModelJob(scene, index, wantedTextureLod(index, need_of(index) * ahead), true);
        } else {  // nunca se ha subido: lo decide al leerlo
            launchModelJob(scene, index, vram_relaxed ? asset::kMaxTextureLod : 2, true, false,
                           vram_relaxed ? std::max(need_of(index), 1e-3f) : 0.0f);
        }
    }

    // Streaming de texturas por mips: el detalle que pide cada modelo. Mas
    // detalle: ya (los que mas se notan antes); menos: tras un rato pidiendolo.
    if (texture_streaming_ && model_jobs_.size() < kMaxLowerJobs) {
        int best = -1;
        float best_score = -1.0f;
        int best_lod = 0;
        int lower = -1;  // el que mas espera bajando (cede sitio)
        int lower_lod = 0;
        texture_lowering_ = 0;
        // Sin sitio, menos detalle en cuanto lo pide; con sitio, tras un rato (ir y volver no
        // cuesta nada); de sobra, bastante despues: al volver aun esta entera.
        const float lower_wait = vram_pressure || texture_pixel_scale_ > 1.0f ? 0.5f : vram_relaxed ? 20.0f : 4.0f;
        for (std::uint32_t i = 0; i < count; ++i) {
            if (model_evicted_[i] || skinned_models_[i].submeshes().empty() || modelJobPending(i)) continue;
            // Sin texturas propias el detalle de texturas no cambia nada:
            // rehacer el modelo entero (mallas, meshlets) en cada umbral de
            // tamano al acercarse o alejarse solo costaba y cambiaba su
            // version (los fundidos de LOD y las cajas guardadas la miran).
            if (scene.models()[i]->textures.empty()) continue;
            const int current = skinned_models_[i].textureLod();
            const float need = need_of(i) * ahead;
            int want = wantedTextureLod(i, need);
            // Para bajar, con un cuarto de nivel de margen: en el borde no va y viene.
            if (want > current) want = std::max(current, wantedTextureLod(i, need * 1.2f));
            if (want >= current) {
                if (want == current) model_lod_since_[i] = now;
                if (want > current) ++texture_lowering_;
                if (want > current &&
                    std::chrono::duration<float>(now - model_lod_since_[i]).count() > lower_wait &&
                    (lower < 0 || model_lod_since_[i] < model_lod_since_[static_cast<std::size_t>(lower)])) {
                    lower = static_cast<int>(i);
                    lower_lod = want;
                }
                continue;
            }
            model_lod_since_[i] = now;
            if (now < model_lod_retry_[i]) continue;  // no cupo hace nada
            // Le falta detalle: primero el que se ve mas grande y mas le falta.
            const float score = (i < model_pixels_.size() ? model_pixels_[i] : 0.0f) * static_cast<float>(current - want);
            if (score > best_score) {
                best_score = score;
                best = static_cast<int>(i);
                best_lod = want;
            }
        }
        if (best >= 0 && model_jobs_.size() < kMaxJobs) {
            // Todo lo que pide si cabe; si no, un paso menos. Si no cabe ni eso, que cedan
            // los demas (texture_pixel_scale_) y se vuelve a probar.
            const auto index = static_cast<std::uint32_t>(best);
            const SkinnedModel& model = skinned_models_[index];
            const bool rays = ray_tracing_.hasModel(index);
            // (Un cuarto de media pantalla ya es "lo que se tiene delante".)
            const bool close_up = index < model_pixels_.size() &&
                                  model_pixels_[index] > 0.125f * static_cast<float>(render_extent_.height);
            const std::uint64_t raise = close_up ? vram_raise_near : vram_raise;
            bool fits = false;
            int lod = best_lod;
            for (; lod < model.textureLod() && !fits; ++lod) {
                const std::int64_t cost = model.textureLodCost(device_, *scene.models()[index], lod, rays);
                // Pegado al tope del sistema solo entra lo que cabe en los huecos que ya son nuestros.
                fits = vram_budget == 0 || cost <= 0 ||
                       ((!vram_crowded || static_cast<std::uint64_t>(cost) <= vram_empty) &&
                        vram_used + static_cast<std::uint64_t>(cost) <= raise);
                if (!fits) continue;
                if (cost > 0) {
                    vram_used += static_cast<std::uint64_t>(cost);
                    vram_empty -= std::min(vram_empty, static_cast<std::uint64_t>(cost));
                }
                launchModelJob(scene, index, lod, false);
                model_lod_since_[index] = now;
            }
            if (!fits || lod - 1 > best_lod) {
                texture_blocked_ = true;
                model_lod_retry_[index] = now + std::chrono::milliseconds(fits ? 1500 : 700);
            }
        }
        // Bajar no cuesta (es una copia en la GPU, SkinnedModel::create): a la vez.
        if (lower >= 0 && model_jobs_.size() < kMaxLowerJobs) {
            launchModelJob(scene, static_cast<std::uint32_t>(lower), lower_lod, false);
            model_lod_since_[static_cast<std::size_t>(lower)] = now;
        }
    }
    // Salen los que llevan un rato sin verse (como mucho 8 por frame). Sin el
    // streaming, solo los "solo base de variantes" que nadie dibuja. Con VRAM
    // de sobra se espera mas: girar la camara y volver
    // no cuesta una resubida (streaming_relaxed_seconds_).
    const float idle_seconds =
        vram_relaxed ? std::max(streaming_idle_seconds_, streaming_relaxed_seconds_) : streaming_idle_seconds_;
    const auto evictable = [&](std::uint32_t i) {
        return !model_evicted_[i] && !skinned_models_[i].submeshes().empty() && !modelJobPending(i);
    };
    std::uint32_t evicted = 0;
    for (std::uint32_t i = 0; i < count && evicted < 8; ++i) {
        if (!model_streaming_ && !scene.variantBaseOnly(i)) continue;
        if (!evictable(i)) continue;
        if (std::chrono::duration<float>(now - model_last_seen_[i]).count() < idle_seconds) continue;
        const std::uint64_t freed = modelGpuBytes(*scene.models()[i], skinned_models_[i].textureLod());
        evictModel(i);
        vram_used -= std::min(vram_used, freed);
        ++evicted;
        ++evictions;
    }
    // Por encima del presupuesto: fuera los menos vistos (LRU por la ultima
    // vez que se vieron) hasta bajar del objetivo, aunque no lleven
    // IdleSeconds. Lo visible no sale nunca (kPressureIdleSeconds sin verse).
    // Antes no habia presupuesto: con mas variedad que VRAM, el driver
    // paginaba en silencio (tirones de cientos de ms, riesgo de DeviceLost).
    const std::uint32_t evict_limit = vram_used > vram_target ? 8u : 2u;  // (solo pegado al tope: despacio)
    if (vram_pressure && evicted < evict_limit) {
        std::vector<std::pair<std::chrono::steady_clock::time_point, std::uint32_t>> lru;
        for (std::uint32_t i = 0; i < count; ++i) {
            if (!evictable(i)) continue;
            if (std::chrono::duration<float>(now - model_last_seen_[i]).count() < kPressureIdleSeconds) continue;
            lru.emplace_back(model_last_seen_[i], i);
        }
        std::sort(lru.begin(), lru.end());
        for (const auto& [seen, i] : lru) {
            if (evicted >= evict_limit || (vram_used <= vram_target && !vram_crowded)) break;
            const std::uint64_t freed = modelGpuBytes(*scene.models()[i], skinned_models_[i].textureLod());
            evictModel(i);
            vram_used -= std::min(vram_used, freed);
            ++evicted;
            ++evictions;
        }
    }
}

// --- Autoenfoque suave ---
//
// Antes el shader de la profundidad de campo enfocaba en cada frame lo que
// hubiera en el centro: al pasar algo por delante o mover la camara, el
// enfoque saltaba de golpe. Ahora un compute (dof_focus.comp) mide la
// distancia y la CPU la sigue como el motor de una lente: exponencial en
// escala logaritmica (de 1 a 10 m tarda lo mismo que de 10 a 100 m), con la
// velocidad del ajuste "Velocidad del autoenfoque".

void VulkanRenderer::createDofFocus() {
    const std::array<vk::DescriptorType, 2> bindings = {vk::DescriptorType::eCombinedImageSampler,
                                                        vk::DescriptorType::eStorageBuffer};
    ComputePassDesc desc{};
    desc.shader = "dof_focus.comp.spv";
    desc.bindings = bindings;
    desc.push_constant_size = 2 * sizeof(core::Vec4);  // ver recordDofFocusMeasure
    dof_focus_pass_.create(device_, desc);

    const std::array<vk::DescriptorPoolSize, 2> sizes = {
        vk::DescriptorPoolSize{vk::DescriptorType::eCombinedImageSampler, kMaxFramesInFlight},
        vk::DescriptorPoolSize{vk::DescriptorType::eStorageBuffer, kMaxFramesInFlight}};
    vk::DescriptorPoolCreateInfo pool_info{};
    pool_info.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet;
    pool_info.maxSets = kMaxFramesInFlight;
    pool_info.setPoolSizes(sizes);
    dof_focus_pool_ = vk::raii::DescriptorPool(device_.handle(), pool_info);
    const std::vector<vk::DescriptorSetLayout> layouts(kMaxFramesInFlight, *dof_focus_pass_.descriptorSetLayout());
    vk::DescriptorSetAllocateInfo alloc{};
    alloc.descriptorPool = *dof_focus_pool_;
    alloc.setSetLayouts(layouts);
    dof_focus_sets_ = vk::raii::DescriptorSets(device_.handle(), alloc);

    dof_focus_buffers_.clear();
    dof_focus_buffers_.resize(kMaxFramesInFlight);
    for (VulkanBuffer& buffer : dof_focus_buffers_) {
        buffer.create(device_, sizeof(float), vk::BufferUsageFlagBits::eStorageBuffer,
                      vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
    }
    dof_focus_pending_.assign(kMaxFramesInFlight, false);
}

void VulkanRenderer::writeDofFocusDescriptors() {
    if (dof_focus_sets_.empty()) return;
    for (std::uint32_t i = 0; i < kMaxFramesInFlight; ++i) {
        const vk::DescriptorImageInfo depth{*dof_focus_pass_.sampler(), *gbuffer_.depth().view(),
                                            compat::depthReadOnlyLayout()};
        const vk::DescriptorBufferInfo focus{*dof_focus_buffers_[i].handle(), 0, sizeof(float)};
        std::array<vk::WriteDescriptorSet, 2> writes{};
        writes[0].dstSet = *dof_focus_sets_[i];
        writes[0].dstBinding = 0;
        writes[0].descriptorType = vk::DescriptorType::eCombinedImageSampler;
        writes[0].setImageInfo(depth);
        writes[1].dstSet = *dof_focus_sets_[i];
        writes[1].dstBinding = 1;
        writes[1].descriptorType = vk::DescriptorType::eStorageBuffer;
        writes[1].setBufferInfo(focus);
        device_.handle().updateDescriptorSets(writes, nullptr);
    }
}

void VulkanRenderer::readDofFocus(std::uint32_t frame_index) {
    if (frame_index >= dof_focus_pending_.size() || !dof_focus_pending_[frame_index]) return;
    dof_focus_pending_[frame_index] = false;
    float measured = 0.0f;
    std::memcpy(&measured, dof_focus_buffers_[frame_index].mapped(), sizeof(float));
    if (std::isfinite(measured) && measured > 0.0f) dof_focus_target_ = measured;
}

void VulkanRenderer::recordDofFocusMeasure(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index) {
    if (dof_focus_sets_.empty() || frame_index >= dof_focus_sets_.size()) return;
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *dof_focus_pass_.pipeline());
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *dof_focus_pass_.layout(), 0, *dof_focus_sets_[frame_index],
                           nullptr);
    // camera: [3][2], [2][2] y ancho / alto; projection_w: [2][3] y [3][3]
    // (la profundidad lineal tambien con la camara ortografica).
    const std::array<core::Vec4, 2> push{
        core::Vec4{camera_projection_.m[3][2], camera_projection_.m[2][2],
                   static_cast<float>(render_extent_.width) / static_cast<float>(std::max(render_extent_.height, 1u)),
                   0.0f},
        core::Vec4{camera_projection_.m[2][3], camera_projection_.m[3][3], 0.0f, 0.0f}};
    cmd.pushConstants<std::array<core::Vec4, 2>>(*dof_focus_pass_.layout(), vk::ShaderStageFlagBits::eCompute, 0,
                                                 push);
    cmd.dispatch(1, 1, 1);
    // La lee la CPU cuando vuelva a tocar este hueco (despues de su fence).
    memoryBarrier(cmd, vk::PipelineStageFlagBits2::eComputeShader, vk::AccessFlagBits2::eShaderStorageWrite,
                  vk::PipelineStageFlagBits2::eHost, vk::AccessFlagBits2::eHostRead);
    dof_focus_pending_[frame_index] = true;
}

float VulkanRenderer::smoothedDofFocus() {
    const float target = std::clamp(dof_focus_target_, 0.05f, 2000.0f);
    if (dof_focus_current_ <= 0.0f) {
        dof_focus_current_ = target;
        return dof_focus_current_;
    }
    const float speed = std::max(post_.dof_focus_speed, 0.05f);
    const float k = 1.0f - std::exp(-speed * std::clamp(frame_delta_seconds_, 0.0f, 0.25f));
    dof_focus_current_ = std::exp(std::log(dof_focus_current_) + (std::log(target) - std::log(dof_focus_current_)) * k);
    return dof_focus_current_;
}

}  // namespace cramion::gfx
