// Salida de imagen del renderizador (DisplayOutput.h):
//   - Baja latencia: NVIDIA Reflex (VK_NV_low_latency2), AMD Anti-Lag 2
//     (VK_AMD_anti_lag) o, con cualquier GPU que tenga VK_KHR_present_wait,
//     esperar a que se presente el frame anterior en vez de acumular frames.
//     Y la medida de la latencia ([Rendimiento]).
//   - Salida HDR10 / scRGB: la escena y la UI se dibujan en dos imagenes SDR y
//     hdr_output.frag las compone en la swapchain con el brillo de papel; las
//     luces de la escena por encima del papel salen del mapa de ganancia.
//   - LUT 3D (.cube) de la gradacion de color (composite.frag, binding 7).
// Apagado (lo de siempre): nada de esto hace trabajo por frame mas alla de
// apuntar un instante por frame (la latencia estimada).

#include "CramionFX/vk/VulkanCompat.h"
#include "CramionFX/vk/PipelineBatch.h"
#include "CramionFX/vk/VulkanRenderer.h"
#include <CramionFX/core/Vfs.h>

#include "CramionFX/vk/CubeLut.h"
#include "CramionFX/vk/DisplayOutputVk.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

namespace cramion::gfx {

namespace {

using Clock = std::chrono::steady_clock;
constexpr vk::ImageLayout kRead = vk::ImageLayout::eShaderReadOnlyOptimal;
// Mapa de ganancia de la salida HDR (>= 1 por canal, hasta el pico).
constexpr vk::Format kHdrGainFormat = vk::Format::eR16G16B16A16Sfloat;
// Tope de las esperas de baja latencia: un driver que no avisa no congela el
// juego (100 ms y se sigue).
constexpr std::uint64_t kLatencyWaitTimeoutNs = 100'000'000;
// VkLatencyMarkerNV (con sus valores: compila tambien con cabeceras sin
// VK_NV_low_latency2, donde las marcas no hacen nada).
constexpr int kMarkerSimulationStart = 0;
constexpr int kMarkerSimulationEnd = 1;
constexpr int kMarkerRenderSubmitStart = 2;
constexpr int kMarkerRenderSubmitEnd = 3;
constexpr int kMarkerPresentStart = 4;
constexpr int kMarkerInputSample = 6;
constexpr int kMarkerTriggerFlash = 7;

vk::ImageMemoryBarrier2 imageBarrier(vk::Image image, vk::ImageLayout old_layout, vk::ImageLayout new_layout,
                                     vk::PipelineStageFlags2 src_stage, vk::AccessFlags2 src_access,
                                     vk::PipelineStageFlags2 dst_stage, vk::AccessFlags2 dst_access) {
    vk::ImageMemoryBarrier2 barrier{};
    barrier.srcStageMask = src_stage;
    barrier.srcAccessMask = src_access;
    barrier.dstStageMask = dst_stage;
    barrier.dstAccessMask = dst_access;
    barrier.oldLayout = old_layout;
    barrier.newLayout = new_layout;
    barrier.image = image;
    barrier.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
    return barrier;
}

void barrierOne(const vk::raii::CommandBuffer& cmd, const vk::ImageMemoryBarrier2& barrier) {
    vk::DependencyInfo dependency{};
    dependency.setImageMemoryBarriers(barrier);
    compat::pipelineBarrier(cmd, dependency);
}

// Destino que se reescribe entero (lo anterior se leia como textura).
vk::ImageMemoryBarrier2 toAttachment(vk::Image image) {
    return imageBarrier(image, vk::ImageLayout::eUndefined, vk::ImageLayout::eColorAttachmentOptimal,
                        vk::PipelineStageFlagBits2::eFragmentShader, vk::AccessFlagBits2::eShaderSampledRead,
                        vk::PipelineStageFlagBits2::eColorAttachmentOutput, vk::AccessFlagBits2::eColorAttachmentWrite);
}

vk::ImageMemoryBarrier2 toSampled(vk::Image image) {
    return imageBarrier(image, vk::ImageLayout::eColorAttachmentOptimal, kRead,
                        vk::PipelineStageFlagBits2::eColorAttachmentOutput, vk::AccessFlagBits2::eColorAttachmentWrite,
                        vk::PipelineStageFlagBits2::eFragmentShader, vk::AccessFlagBits2::eShaderSampledRead);
}

void beginColor(const vk::raii::CommandBuffer& cmd, vk::ImageView view, vk::Extent2D extent, bool clear) {
    vk::RenderingAttachmentInfo attachment{};
    attachment.imageView = view;
    attachment.imageLayout = vk::ImageLayout::eColorAttachmentOptimal;
    attachment.loadOp = clear ? vk::AttachmentLoadOp::eClear : vk::AttachmentLoadOp::eDontCare;
    attachment.storeOp = vk::AttachmentStoreOp::eStore;
    attachment.clearValue = vk::ClearValue{vk::ClearColorValue{std::array<float, 4>{0.0f, 0.0f, 0.0f, 0.0f}}};
    vk::RenderingInfo info{};
    info.renderArea = vk::Rect2D{vk::Offset2D{0, 0}, extent};
    info.layerCount = 1;
    info.setColorAttachments(attachment);
    compat::beginRendering(cmd, info);
    cmd.setViewport(0, vk::Viewport{0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height),
                                    0.0f, 1.0f});
    cmd.setScissor(0, vk::Rect2D{vk::Offset2D{0, 0}, extent});
}

std::filesystem::path pathFromUtf8(const std::string& text) {
    return std::filesystem::path(std::u8string(text.begin(), text.end()));
}

}  // namespace

// -----------------------------------------------------------------------------
// Ajustes
// -----------------------------------------------------------------------------

bool VulkanRenderer::prepareSwapchainOutput() {
    HdrOutput hdr = hdr_output_override_ >= 0 ? static_cast<HdrOutput>(std::clamp(hdr_output_override_, 0, 3))
                                              : user_graphics_.hdr_output;
    LowLatencyMode mode = low_latency_override_ >= 0
                              ? static_cast<LowLatencyMode>(std::clamp(low_latency_override_, 0, 2))
                              : user_graphics_.low_latency;
    // Modo compatible (moviles, GPU antiguas) y Android: ni HDR ni baja
    // latencia (sin probar alli; como dicen las notas).
    bool forced_off = device_.compatMode();
#if defined(__ANDROID__)
    forced_off = true;
#endif
    if (forced_off) {
        hdr = HdrOutput::Off;
        mode = LowLatencyMode::Off;
    }
    const auto& instance_ext = instance_.enabledExtensions();
    const bool colorspace = std::find(instance_ext.begin(), instance_ext.end(),
                                      std::string(VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME)) != instance_ext.end();
    const LatencyBackend backend = chooseLatencyBackend(mode, device_.outputExtensions());
    const bool reflex = backend == LatencyBackend::Reflex;
    const bool changed = hdr != swapchain_.outputRequest() || reflex != swapchain_.latencyModeRequested();
    swapchain_.setOutputRequest(hdr, colorspace);
    swapchain_.setLatencyModeEnable(reflex);

    if (mode != latency_mode_ || backend != latency_backend_) {
#if defined(VK_AMD_anti_lag)
        // Anti-Lag 2 se apaga explicitamente (si no, el driver sigue con el).
        if (latency_backend_ == LatencyBackend::AntiLag && backend != LatencyBackend::AntiLag && initialized_) {
            vk::AntiLagDataAMD data{};
            data.mode = vk::AntiLagModeAMD::eOff;
            device_.handle().antiLagUpdateAMD(data);
        }
#endif
        if (mode != LowLatencyMode::Off || latency_mode_ != LowLatencyMode::Off) {
            std::cout << "[Vulkan] Baja latencia: " << lowLatencyModeName(mode)
                      << (mode != LowLatencyMode::Off ? std::string(" (") + latencyBackendName(backend) + ")" : std::string())
                      << "\n";
        }
        latency_mode_ = mode;
        latency_backend_ = backend;
        latency_meter_.reset();
        latency_breakdown_ = LatencyBreakdown{};
        // (Revision) Los frames ya presentados no llevaban VkPresentIdKHR (o
        // eran de otro metodo): present_wait no espera a ninguno de ellos (si
        // no, el primer frame tras activarla se quedaba los 100 ms del tope).
        latency_waited_id_ = present_id_;
        reflex_applied_mode_ = -1;
    }
    if (initialized_ && swapchain_.isValid() && !changed) {
        applyLatencyMode();
        // Otro brillo de papel o maximo: solo los metadatos.
        swapchain_.setHdrMetadata(user_graphics_.hdr_max_nits, user_graphics_.hdr_paper_white);
    }
    return changed;
}

void VulkanRenderer::setOutputOverrides(int low_latency, int hdr_output) {
    low_latency = std::clamp(low_latency, -1, 2);
    hdr_output = std::clamp(hdr_output, -1, 3);
    if (low_latency == low_latency_override_ && hdr_output == hdr_output_override_) return;
    low_latency_override_ = low_latency;
    hdr_output_override_ = hdr_output;
    if (prepareSwapchainOutput()) settings_dirty_ = true;
}

VulkanRenderer::OutputStatus VulkanRenderer::outputStatus() const {
    OutputStatus s{};
    s.low_latency = latency_mode_;
    s.backend = latency_backend_;
    s.encoding = swapchain_.encoding();
    s.hdr_fell_back = swapchain_.hdrFellBack();
    s.latency_ms = latency_meter_.averageMs();
    s.latency_last_ms = latency_meter_.lastMs();
    s.latency_samples = latency_meter_.samples();
    s.latency_measured = latency_backend_ == LatencyBackend::Reflex || latency_backend_ == LatencyBackend::PresentWait;
    s.color_lut_loaded = !post_.color_lut.empty() && color_lut_active_ != nullptr &&
                         post_.color_lut == color_lut_active_->path && color_lut_active_->size >= 2;
    // (Revision) Solo con Reflex en uso: si falla y se sigue sin el, la media
    // de antes ya no vale ([Rendimiento] y pc_latency_ms vuelven a lo de sin Reflex).
    if (latency_backend_ == LatencyBackend::Reflex) s.breakdown = latency_breakdown_;
    return s;
}

// -----------------------------------------------------------------------------
// Baja latencia
// -----------------------------------------------------------------------------

void VulkanRenderer::applyLatencyMode() {
#if defined(VK_NV_low_latency2)
    if (latency_backend_ != LatencyBackend::Reflex || !swapchain_.isValid() || !swapchain_.latencyModeEnabled()) return;
    if (!*latency_semaphore_) {
        vk::SemaphoreTypeCreateInfo type{};
        type.semaphoreType = vk::SemaphoreType::eTimeline;
        type.initialValue = 0;
        vk::SemaphoreCreateInfo info{};
        info.pNext = &type;
        latency_semaphore_ = vk::raii::Semaphore(device_.handle(), info);
        latency_sleep_value_ = 0;
    }
    // (RM2) La cola de transferencia, fuera de banda (una vez por dispositivo).
    if (!reflex_out_of_band_) {
        reflex_out_of_band_ = true;
        if (device_.notifyTransferQueueOutOfBand()) {
            std::cout << "[Vulkan] Reflex: cola de transferencia fuera de banda\n";
        }
    }
    const int want = static_cast<int>(latency_mode_);
    // (RM2) El tope de FPS del juego lo aplica Reflex (minimumIntervalUs): la
    // espera va antes de leer la entrada en vez de tras el frame.
    const std::uint32_t interval = reflexMinimumIntervalUs(frame_rate_cap_);
    if (want == reflex_applied_mode_ && interval == reflex_applied_interval_us_) return;
    vk::LatencySleepModeInfoNV info{};
    info.lowLatencyMode = latency_mode_ != LowLatencyMode::Off ? VK_TRUE : VK_FALSE;
    // Boost: la GPU a reloj alto aunque la CPU limite (menos latencia, mas consumo).
    info.lowLatencyBoost = latency_mode_ == LowLatencyMode::Boost ? VK_TRUE : VK_FALSE;
    info.minimumIntervalUs = interval;
    try {
        swapchain_.handle().setLatencySleepModeNV(info);
        reflex_applied_mode_ = want;
        reflex_applied_interval_us_ = interval;
    } catch (const vk::SystemError& e) {
        std::cerr << "[Vulkan] Reflex: setLatencySleepModeNV fallo (" << e.what() << "); se sigue sin el\n";
        latency_backend_ = LatencyBackend::None;
    }
#endif
}

void VulkanRenderer::latencyMarker(int marker) const {
#if defined(VK_NV_low_latency2)
    if (latency_backend_ != LatencyBackend::Reflex || reflex_applied_mode_ < 0 || !swapchain_.isValid()) return;
    vk::SetLatencyMarkerInfoNV info{};
    info.presentID = present_id_ + 1;
    info.marker = static_cast<vk::LatencyMarkerNV>(marker);
    swapchain_.handle().setLatencyMarkerNV(info);
#else
    (void)marker;
#endif
}

void VulkanRenderer::beginLatencyFrame() {
    if (!initialized_ || !swapchain_.isValid()) return;
    latency_frame_begun_ = false;
    latencySleep(true);
    latency_frame_begun_ = true;
}

void VulkanRenderer::latencyTriggerFlash() {
    // Marca del frame de ahora (el que lleva la entrada del clic). Solo con el
    // indicador activado (GraphicsSettings::latency_flash, apagado por
    // defecto): con la marca el driver dibuja un destello en cada clic, que
    // es lo que mide el analizador de latencia del monitor.
    if (!user_graphics_.latency_flash) return;
    latencyMarker(kMarkerTriggerFlash);
}

bool VulkanRenderer::frameRateCapByDriver() const {
    // Sin swapchain (ventana minimizada) no hay espera del driver: el tope lo
    // pone el bucle, como siempre.
    if (!initialized_ || !swapchain_.isValid()) return false;
    if (!latencyBackendCapsFps(latency_backend_, frame_rate_cap_)) return false;
    // Reflex: solo con ese intervalo ya dado al driver (el primer frame con
    // un tope nuevo aun no: ese lo espera el bucle, como antes).
    if (latency_backend_ == LatencyBackend::Reflex) {
        return reflex_applied_mode_ >= 0 && reflex_applied_interval_us_ == reflexMinimumIntervalUs(frame_rate_cap_);
    }
    return true;
}

void VulkanRenderer::latencySleep(bool from_loop) {
    if (latency_frame_begun_) {
        // Ya se espero al empezar el bucle (beginLatencyFrame): aqui empieza el render.
        latency_frame_begun_ = false;
        latencyMarker(kMarkerSimulationEnd);
        latencyMarker(kMarkerRenderSubmitStart);
        return;
    }
    const std::uint64_t next_id = present_id_ + 1;
    switch (latency_backend_) {
#if defined(VK_NV_low_latency2)
        case LatencyBackend::Reflex: {
            // Otro tope de FPS desde el ultimo frame: se vuelve a aplicar el modo.
            if (reflex_applied_mode_ >= 0 && reflexMinimumIntervalUs(frame_rate_cap_) != reflex_applied_interval_us_) {
                applyLatencyMode();
            }
            // (Revision) Si al volver a aplicarlo fallo, se sigue sin Reflex
            // ya en este frame (antes dormia una vez mas con el modo viejo).
            if (latency_backend_ != LatencyBackend::Reflex || reflex_applied_mode_ < 0 || !*latency_semaphore_) break;
            vk::LatencySleepInfoNV sleep{};
            sleep.signalSemaphore = *latency_semaphore_;
            sleep.value = ++latency_sleep_value_;
            try {
                swapchain_.handle().latencySleepNV(sleep);
                vk::SemaphoreWaitInfo wait{};
                const vk::Semaphore semaphore = *latency_semaphore_;
                wait.setSemaphores(semaphore);
                wait.setValues(latency_sleep_value_);
                (void)device_.handle().waitSemaphores(wait, kLatencyWaitTimeoutNs);
            } catch (const vk::SystemError& e) {
                std::cerr << "[Vulkan] Reflex: latencySleepNV fallo (" << e.what() << "); se sigue sin el\n";
                latency_backend_ = LatencyBackend::None;
                break;
            }
            latencyMarker(kMarkerSimulationStart);
            latencyMarker(kMarkerInputSample);
            break;
        }
#endif
#if defined(VK_AMD_anti_lag)
        case LatencyBackend::AntiLag: {
            // El driver duerme lo justo aqui (antes de leer la entrada).
            vk::AntiLagPresentationInfoAMD presentation{};
            presentation.stage = vk::AntiLagStageAMD::eInput;
            presentation.frameIndex = next_id;
            vk::AntiLagDataAMD data{};
            data.mode = vk::AntiLagModeAMD::eOn;
            // (RM2) El tope de FPS del juego, del driver (0 = sin tope).
            data.maxFPS = antiLagMaxFps(frame_rate_cap_);
            data.pPresentationInfo = &presentation;
            device_.handle().antiLagUpdateAMD(data);
            break;
        }
#endif
        case LatencyBackend::PresentWait: {
            const std::uint64_t target = presentWaitTarget(latency_mode_, next_id);
            if (target == 0 || target <= latency_waited_id_ || target > present_id_) break;
            try {
                const vk::Result r = swapchain_.handle().waitForPresent(target, kLatencyWaitTimeoutNs);
                latency_waited_id_ = target;
                if (r == vk::Result::eSuccess || r == vk::Result::eSuboptimalKHR) {
                    latency_meter_.frameFinished(target, Clock::now());
                }
            } catch (const vk::SystemError& e) {
                std::cerr << "[Vulkan] present_wait fallo (" << e.what() << "); se sigue sin esperar\n";
                latency_backend_ = LatencyBackend::None;
            }
            break;
        }
        default: break;
    }
    latency_meter_.frameStarted(next_id, Clock::now());
    // (RM2) Sin beginLatencyFrame (el editor, herramientas): la simulacion ya
    // paso; sus marcas de fin y el inicio del envio van aqui, para que
    // Reflex tenga el frame completo (antes solo tenia el inicio).
    if (!from_loop) {
        latencyMarker(kMarkerSimulationEnd);
        latencyMarker(kMarkerRenderSubmitStart);
    }
}

void VulkanRenderer::latencyFenceDone(std::uint32_t slot) {
    if (slot >= slot_present_id_.size()) return;
    const std::uint64_t id = slot_present_id_[slot];
    slot_present_id_[slot] = 0;
    // Con Reflex o present_wait la medida es la buena (no esta, que es una cota).
    if (id == 0 || latency_backend_ == LatencyBackend::Reflex || latency_backend_ == LatencyBackend::PresentWait) return;
    latency_meter_.frameFinished(id, Clock::now());
}

void VulkanRenderer::latencyBeforeSubmit(vk::SubmitInfo& submit) {
#if defined(VK_NV_low_latency2)
    if (latency_backend_ == LatencyBackend::Reflex && reflex_applied_mode_ >= 0) {
        latency_submit_info_ = vk::LatencySubmissionPresentIdNV{};
        latency_submit_info_.presentID = present_id_ + 1;
        latency_submit_info_.pNext = submit.pNext;
        submit.pNext = &latency_submit_info_;
    }
#else
    (void)submit;
#endif
}

void VulkanRenderer::latencyAfterSubmit() { latencyMarker(kMarkerRenderSubmitEnd); }

void VulkanRenderer::latencyBeforePresent(vk::PresentInfoKHR& present) {
    latencyMarker(kMarkerPresentStart);
    ++present_id_;
    if (current_frame_ < slot_present_id_.size()) slot_present_id_[current_frame_] = present_id_;
    // Solo con baja latencia: apagada, la presentacion va como siempre.
    if (latency_backend_ == LatencyBackend::None) return;
    if (device_.outputExtensions().present_id) {
        present_id_value_ = present_id_;
        present_id_info_ = vk::PresentIdKHR{};
        present_id_info_.swapchainCount = 1;
        present_id_info_.pPresentIds = &present_id_value_;
        present_id_info_.pNext = present.pNext;
        present.pNext = &present_id_info_;
    }
    // (Revision) Anti-Lag 2 no necesita present_id: antes su marca de
    // presentacion se saltaba en una GPU sin VK_KHR_present_id.
#if defined(VK_AMD_anti_lag)
    if (latency_backend_ == LatencyBackend::AntiLag) {
        vk::AntiLagPresentationInfoAMD presentation{};
        presentation.stage = vk::AntiLagStageAMD::ePresent;
        presentation.frameIndex = present_id_;
        vk::AntiLagDataAMD data{};
        data.mode = vk::AntiLagModeAMD::eOn;
        data.maxFPS = antiLagMaxFps(frame_rate_cap_);
        data.pPresentationInfo = &presentation;
        device_.handle().antiLagUpdateAMD(data);
    }
#endif
}

void VulkanRenderer::latencyAfterPresent() {
#if defined(VK_NV_low_latency2)
    if (latency_backend_ != LatencyBackend::Reflex || reflex_applied_mode_ < 0 || !swapchain_.isValid()) return;
    {
        // (La marca va con el id del frame que se acaba de presentar.)
        vk::SetLatencyMarkerInfoNV info{};
        info.presentID = present_id_;
        info.marker = vk::LatencyMarkerNV::ePresentEnd;
        swapchain_.handle().setLatencyMarkerNV(info);
    }
    // Tiempos de Reflex cada 16 frames: la latencia del PC (de la entrada, o
    // del inicio de la simulacion, a lo ultimo del frame: el render en la GPU
    // o la presentacion) y por partes (simulacion, envio, presentacion,
    // driver, cola del sistema y GPU).
    if (present_id_ % 16 != 0) return;
    std::array<vk::LatencyTimingsFrameReportNV, 64> reports{};
    vk::GetLatencyMarkerInfoNV info{};
    info.timingCount = static_cast<std::uint32_t>(reports.size());
    info.pTimings = reports.data();
    swapchain_.handle().getLatencyTimingsNV(&info);
    // (Revision) Los frames de la lista que aun estan en la GPU (los ultimos)
    // no cuentan: se miden en la siguiente consulta (accumulateReflexReport).
    std::vector<ReflexFrameTimes> frames;
    frames.reserve(reports.size());
    for (std::uint32_t i = 0; i < info.timingCount && i < reports.size(); ++i) {
        const vk::LatencyTimingsFrameReportNV& r = reports[i];
        if (r.presentID <= latency_reported_id_) continue;
        ReflexFrameTimes& t = frames.emplace_back();
        t.present_id = r.presentID;
        t.input_sample = r.inputSampleTimeUs;
        t.sim_start = r.simStartTimeUs;
        t.sim_end = r.simEndTimeUs;
        t.render_submit_start = r.renderSubmitStartTimeUs;
        t.render_submit_end = r.renderSubmitEndTimeUs;
        t.present_start = r.presentStartTimeUs;
        t.present_end = r.presentEndTimeUs;
        t.driver_start = r.driverStartTimeUs;
        t.driver_end = r.driverEndTimeUs;
        t.os_queue_start = r.osRenderQueueStartTimeUs;
        t.os_queue_end = r.osRenderQueueEndTimeUs;
        t.gpu_render_start = r.gpuRenderStartTimeUs;
        t.gpu_render_end = r.gpuRenderEndTimeUs;
    }
    std::vector<float> samples;
    latency_reported_id_ = accumulateReflexReport(frames, latency_reported_id_, latency_breakdown_, samples);
    for (const float ms : samples) latency_meter_.addSample(ms);
#endif
}

// -----------------------------------------------------------------------------
// Salida HDR
// -----------------------------------------------------------------------------

bool VulkanRenderer::hdrOutputReady() const {
    return swapchain_.hdrActive() && hdr_ui_scene_.isValid() && hdr_ui_layer_.isValid() &&
           hdr_output_format_ == swapchain_.imageFormat() && !hdr_output_sets_.empty() && hdr_output_written_;
}

void VulkanRenderer::createOutputTargets() {
    // Baja latencia: la swapchain nueva empieza sin ids presentados (no se
    // espera a los de la anterior) y sin el modo de Reflex aplicado.
    latency_waited_id_ = present_id_;
    reflex_applied_mode_ = -1;
    reflex_applied_interval_us_ = 0;
    applyLatencyMode();

    // Imagenes nuevas (o ninguna): los sets se vuelven a escribir
    // (updatePostDescriptors -> writeOutputDescriptors).
    hdr_output_written_ = false;
    if (!swapchain_.isValid() || !swapchain_.hdrActive()) {
        hdr_ui_scene_.destroy();
        hdr_ui_layer_.destroy();
        hdr_gain_.destroy();
        hdr_scene_snapshot_.destroy();
        return;
    }
    const vk::Extent2D extent = swapchain_.extent();
    const vk::ImageUsageFlags usage = vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled;
    hdr_ui_scene_.create(device_, extent, swapchain_.uiFormat(), usage, vk::ImageAspectFlagBits::eColor);
    hdr_ui_layer_.create(device_, extent, swapchain_.uiFormat(), usage, vk::ImageAspectFlagBits::eColor);
    hdr_ui_scene_.setName(device_, "HdrUiScene");
    hdr_ui_layer_.setName(device_, "HdrUiLayer");
    // Con un layout de lectura desde el principio (el set las referencia).
    device_.submitOneTime([&](const vk::raii::CommandBuffer& cmd) {
        for (const VulkanImage* image : {&hdr_ui_scene_, &hdr_ui_layer_}) {
            barrierOne(cmd, imageBarrier(*image->handle(), vk::ImageLayout::eUndefined, kRead,
                                         vk::PipelineStageFlagBits2::eTopOfPipe, vk::AccessFlagBits2::eNone,
                                         vk::PipelineStageFlagBits2::eFragmentShader,
                                         vk::AccessFlagBits2::eShaderSampledRead));
        }
    });

    if (hdr_output_format_ != swapchain_.imageFormat() || hdr_output_sets_.empty()) {
        hdr_output_sets_.clear();
        hdr_output_pool_ = nullptr;
        using Type = vk::DescriptorType;
        // Escena (FXAA), UI, mapa de ganancia, ldr_color_ y la copia tras la composicion.
        const std::array<Type, 5> bindings = {Type::eCombinedImageSampler, Type::eCombinedImageSampler,
                                              Type::eCombinedImageSampler, Type::eCombinedImageSampler,
                                              Type::eCombinedImageSampler};
        FullscreenPassDesc desc{};
        desc.fragment_shader = "hdr_output.frag.spv";
        desc.bindings = bindings;
        desc.push_constant_size = sizeof(GpuHdrOutputPush);
        desc.color_format = swapchain_.imageFormat();
        hdr_output_pass_.create(device_, desc);
        hdr_output_format_ = swapchain_.imageFormat();

        const std::array<vk::DescriptorPoolSize, 1> sizes = {
            vk::DescriptorPoolSize{Type::eCombinedImageSampler, kMaxFramesInFlight * 5}};
        vk::DescriptorPoolCreateInfo pool_info{};
        pool_info.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet;
        pool_info.maxSets = kMaxFramesInFlight;
        pool_info.setPoolSizes(sizes);
        hdr_output_pool_ = vk::raii::DescriptorPool(device_.handle(), pool_info);
        const std::vector<vk::DescriptorSetLayout> layouts(kMaxFramesInFlight, *hdr_output_pass_.descriptorSetLayout());
        vk::DescriptorSetAllocateInfo alloc{};
        alloc.descriptorPool = *hdr_output_pool_;
        alloc.setSetLayouts(layouts);
        vk::raii::DescriptorSets sets(device_.handle(), alloc);
        for (vk::raii::DescriptorSet& set : sets) hdr_output_sets_.push_back(std::move(set));
    }
    if (!*hdr_gain_pass_.pipeline()) {
        // La composicion con CRAMION_HDR_GAIN: los mismos bindings que
        // composite_pass_ (usa sus sets) y el pico en las push constants.
        using Type = vk::DescriptorType;
        const std::array<Type, 8> composite_bindings = {
            Type::eCombinedImageSampler, Type::eCombinedImageSampler, Type::eCombinedImageSampler,
            Type::eStorageBuffer,        Type::eUniformBuffer,        Type::eCombinedImageSampler,
            Type::eCombinedImageSampler, Type::eCombinedImageSampler};
        FullscreenPassDesc gain{};
        gain.fragment_shader = "composite_hdr_gain.frag.spv";
        gain.bindings = composite_bindings;
        gain.push_constant_size = sizeof(GpuHdrGainPush);
        gain.color_format = kHdrGainFormat;
        try {
            const PipelineBatch::Optional optional;
            hdr_gain_pass_.create(device_, gain);
        } catch (const std::exception& e) {
            // Sin el shader (una instalacion vieja): HDR sin luces por encima del papel.
            std::cerr << "[Vulkan] Salida HDR: sin mapa de ganancia (" << e.what() << ")\n";
            hdr_gain_pass_.destroy();
        }
    }
    swapchain_.setHdrMetadata(user_graphics_.hdr_max_nits, user_graphics_.hdr_paper_white);
    std::cout << "[Vulkan] Salida HDR: " << outputEncodingName(swapchain_.encoding()) << ", papel "
              << clampPaperWhite(user_graphics_.hdr_paper_white) << " nits, maximo "
              << clampMaxNits(user_graphics_.hdr_max_nits, user_graphics_.hdr_paper_white) << " nits"
              << (device_.outputExtensions().hdr_metadata ? "" : " (sin VK_EXT_hdr_metadata)") << "\n";
}

void VulkanRenderer::destroyOutputResources() {
    hdr_output_written_ = false;
    hdr_output_sets_.clear();
    hdr_output_pool_ = nullptr;
    hdr_output_pass_.destroy();
    hdr_gain_pass_.destroy();
    hdr_output_format_ = vk::Format::eUndefined;
    hdr_ui_scene_.destroy();
    hdr_ui_layer_.destroy();
    hdr_gain_.destroy();
    hdr_scene_snapshot_.destroy();
    latency_semaphore_ = nullptr;
    color_lut_active_ = nullptr;
    color_luts_.clear();
    color_lut_bound_.fill(vk::ImageView{});
    color_lut_failed_.clear();
}

void VulkanRenderer::ensureHdrSceneTargets() {
    // (Bajo waitIdle: lo llama updatePostDescriptors.)
    if (!swapchain_.isValid() || !swapchain_.hdrActive() || !ldr_color_.isValid()) {
        hdr_gain_.destroy();
        hdr_scene_snapshot_.destroy();
        return;
    }
    const vk::Extent2D extent = ldr_color_.extent();
    const auto same = [&](const VulkanImage& image) {
        return image.isValid() && image.extent().width == extent.width && image.extent().height == extent.height;
    };
    if (same(hdr_gain_) && same(hdr_scene_snapshot_)) return;
    hdr_gain_.create(device_, extent, kHdrGainFormat,
                     vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled,
                     vk::ImageAspectFlagBits::eColor);
    hdr_scene_snapshot_.create(device_, extent, kLdrFormat,
                               vk::ImageUsageFlagBits::eTransferDst | vk::ImageUsageFlagBits::eSampled,
                               vk::ImageAspectFlagBits::eColor);
    hdr_gain_.setName(device_, "HdrGain");
    hdr_scene_snapshot_.setName(device_, "HdrSceneSnapshot");
    device_.submitOneTime([&](const vk::raii::CommandBuffer& cmd) {
        for (const VulkanImage* image : {&hdr_gain_, &hdr_scene_snapshot_}) {
            barrierOne(cmd, imageBarrier(*image->handle(), vk::ImageLayout::eUndefined, kRead,
                                         vk::PipelineStageFlagBits2::eTopOfPipe, vk::AccessFlagBits2::eNone,
                                         vk::PipelineStageFlagBits2::eFragmentShader,
                                         vk::AccessFlagBits2::eShaderSampledRead));
        }
    });
    hdr_gain_frame_ = false;
    hdr_snapshot_frame_ = false;
}

void VulkanRenderer::writeOutputDescriptors() {
    hdr_output_written_ = false;
    if (hdr_output_sets_.empty() || !hdr_ui_scene_.isValid() || !hdr_ui_layer_.isValid()) return;
    ensureHdrSceneTargets();
    if (!hdr_gain_.isValid() || !hdr_scene_snapshot_.isValid() || !ldr_color_.isValid()) return;
    const std::array<const VulkanImage*, 5> sources = {&hdr_ui_scene_, &hdr_ui_layer_, &hdr_gain_, &ldr_color_,
                                                       &hdr_scene_snapshot_};
    for (const vk::raii::DescriptorSet& set : hdr_output_sets_) {
        std::array<vk::DescriptorImageInfo, 5> images{};
        std::array<vk::WriteDescriptorSet, 5> writes{};
        for (std::uint32_t i = 0; i < images.size(); ++i) {
            images[i].sampler = *hdr_output_pass_.sampler();
            images[i].imageView = *sources[i]->view();
            images[i].imageLayout = kRead;
            writes[i].dstSet = *set;
            writes[i].dstBinding = i;
            writes[i].descriptorType = vk::DescriptorType::eCombinedImageSampler;
            writes[i].setImageInfo(images[i]);
        }
        device_.handle().updateDescriptorSets(writes, nullptr);
    }
    hdr_output_written_ = true;
}

bool VulkanRenderer::hdrGainWanted() const {
    // Con vistas del editor (imagenes de ImGui) la escena de la swapchain no
    // se ve (la tapa la UI, que va al papel): sin el pase ni la copia.
    // (Revision) Sin margen por encima del papel (maximo <= papel) la salida
    // no aplica la ganancia (hdr_output.frag, peak > 1.001): tampoco el pase.
    // PSX: sin ella (sus pixeles no pasan del papel, y el mapa no lleva la trama).
    return hdrOutputReady() && !psx() && presenting_ && !mirror_only_ && xr_eye_target_ < 0 && render_texture_target_ < 0 &&
           !view_images_used_ && *hdr_gain_pass_.pipeline() && hdr_gain_.isValid() &&
           hdrPeakRatio(graphics_.hdr_max_nits, graphics_.hdr_paper_white) > 1.001f;
}

void VulkanRenderer::recordHdrGain(const vk::raii::CommandBuffer& cmd, const vk::raii::DescriptorSet& composite_set) {
    hdr_gain_frame_ = false;
    hdr_snapshot_frame_ = false;
    if (!hdrGainWanted()) return;
    // El set de la composicion de este frame (con sus ajustes ya escritos):
    // el pipeline tiene un layout de set identico. A la resolucion de
    // ldr_color_ aunque la composicion vaya a la interna (cadena corta de
    // FSR 1): composite.frag lee todo por UV y la variante termina antes del
    // grano y el ruido (lo unico que mira el pixel).
    barrierOne(cmd, toAttachment(*hdr_gain_.handle()));
    beginColor(cmd, *hdr_gain_.view(), hdr_gain_.extent(), false);
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *hdr_gain_pass_.pipeline());
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *hdr_gain_pass_.layout(), 0, *composite_set, nullptr);
    GpuHdrGainPush push{};
    push.params.x = hdrPeakRatio(graphics_.hdr_max_nits, graphics_.hdr_paper_white);
    cmd.pushConstants<GpuHdrGainPush>(*hdr_gain_pass_.layout(), vk::ShaderStageFlagBits::eFragment, 0, push);
    cmd.draw(3, 1, 0, 0);
    compat::endRendering(cmd);
    barrierOne(cmd, toSampled(*hdr_gain_.handle()));
    hdr_gain_frame_ = true;
}

void VulkanRenderer::recordHdrSceneSnapshot(const vk::raii::CommandBuffer& cmd) {
    if (!hdr_gain_frame_ || !hdr_scene_snapshot_.isValid() || !ldr_color_.isValid()) return;
    // (Revision) Sin nada que pueda dibujarse tras la composicion (los pases
    // de recordCommandBuffer entre esta copia y el FXAA: video, UI en el
    // mundo, contornos, gizmos y lineas de depuracion) la imagen final es la
    // compuesta: sin copia (a 4K, ~66 MB de trafico) ni mascara (ui_mask 0).
    // Un pase nuevo que dibuje ahi en ldr_color_ tiene que contar aqui.
    const bool drawn_over = video_textures_.hasPlanes() || !world_ui_pass_.empty() || !game_outlines_.empty() ||
                            !outlined_actors_.empty() || !overlay_geometry_.empty() || !debug_geometry_.empty();
    if (!drawn_over) return;
    const vk::Extent2D extent = ldr_color_.extent();
    if (hdr_scene_snapshot_.extent().width != extent.width || hdr_scene_snapshot_.extent().height != extent.height) {
        return;
    }
    using Stage = vk::PipelineStageFlagBits2;
    using Access = vk::AccessFlagBits2;
    // ldr_color_ acaba de quedar como textura (composicion o FSR 1).
    const std::array<vk::ImageMemoryBarrier2, 2> before = {
        imageBarrier(*ldr_color_.handle(), kRead, vk::ImageLayout::eTransferSrcOptimal,
                     Stage::eColorAttachmentOutput | Stage::eFragmentShader,
                     Access::eColorAttachmentWrite | Access::eShaderSampledRead, Stage::eTransfer,
                     Access::eTransferRead),
        imageBarrier(*hdr_scene_snapshot_.handle(), vk::ImageLayout::eUndefined, vk::ImageLayout::eTransferDstOptimal,
                     Stage::eFragmentShader, Access::eShaderSampledRead, Stage::eTransfer, Access::eTransferWrite)};
    vk::DependencyInfo dependency{};
    dependency.setImageMemoryBarriers(before);
    compat::pipelineBarrier(cmd, dependency);

    vk::ImageCopy region{};
    region.srcSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, 0, 0, 1};
    region.dstSubresource = region.srcSubresource;
    region.extent = vk::Extent3D{extent.width, extent.height, 1};
    cmd.copyImage(*ldr_color_.handle(), vk::ImageLayout::eTransferSrcOptimal, *hdr_scene_snapshot_.handle(),
                  vk::ImageLayout::eTransferDstOptimal, region);

    // De vuelta como textura: lo siguiente (video, UI en el mundo, contornos)
    // la pasa a destino desde ahi, como sin salida HDR.
    const std::array<vk::ImageMemoryBarrier2, 2> after = {
        imageBarrier(*ldr_color_.handle(), vk::ImageLayout::eTransferSrcOptimal, kRead, Stage::eTransfer,
                     Access::eTransferRead, Stage::eFragmentShader | Stage::eColorAttachmentOutput,
                     Access::eShaderSampledRead),
        imageBarrier(*hdr_scene_snapshot_.handle(), vk::ImageLayout::eTransferDstOptimal, kRead, Stage::eTransfer,
                     Access::eTransferWrite, Stage::eFragmentShader, Access::eShaderSampledRead)};
    dependency.setImageMemoryBarriers(after);
    compat::pipelineBarrier(cmd, dependency);
    hdr_snapshot_frame_ = true;
}

void VulkanRenderer::recordHdrPostProcess(const vk::raii::CommandBuffer& cmd, std::uint32_t image_index) {
    const vk::Extent2D extent = swapchain_.extent();

    // 1) La escena (FXAA y nitidez) a su imagen SDR, como iria a la pantalla.
    barrierOne(cmd, toAttachment(*hdr_ui_scene_.handle()));
    beginColor(cmd, *hdr_ui_scene_.view(), extent, false);
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *post_process_pass_.pipeline());
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *post_process_pass_.layout(), 0,
                           *post_process_sets_[current_frame_], nullptr);
    const GpuPostProcessPush fxaa = postProcessPush();
    cmd.pushConstants<GpuPostProcessPush>(*post_process_pass_.layout(), vk::ShaderStageFlagBits::eFragment, 0, fxaa);
    cmd.draw(3, 1, 0, 0);
    compat::endRendering(cmd);
    barrierOne(cmd, toSampled(*hdr_ui_scene_.handle()));

    // 2) La UI de la herramienta (ImGui, la UI del juego) sobre negro
    // transparente: queda con alfa premultiplicado.
    barrierOne(cmd, toAttachment(*hdr_ui_layer_.handle()));
    beginColor(cmd, *hdr_ui_layer_.view(), extent, true);
    if (overlay_) overlay_(*cmd);
    compat::endRendering(cmd);
    barrierOne(cmd, toSampled(*hdr_ui_layer_.handle()));

    // 3) Composicion y codificacion (PQ o scRGB) en la swapchain.
    const vk::Image swap_image = swapchain_.images()[image_index];
    barrierOne(cmd, imageBarrier(swap_image, vk::ImageLayout::eUndefined, vk::ImageLayout::eColorAttachmentOptimal,
                                 vk::PipelineStageFlagBits2::eColorAttachmentOutput, vk::AccessFlagBits2::eNone,
                                 vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                                 vk::AccessFlagBits2::eColorAttachmentWrite));
    beginColor(cmd, *swapchain_.imageViews()[image_index], extent, false);
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *hdr_output_pass_.pipeline());
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *hdr_output_pass_.layout(), 0,
                           *hdr_output_sets_[current_frame_], nullptr);
    GpuHdrOutputPush push{};
    push.encoding = swapchain_.encoding() == OutputEncoding::ScRgbLinear ? 2.0f : 1.0f;
    push.paper_white = clampPaperWhite(graphics_.hdr_paper_white);
    push.max_nits = clampMaxNits(graphics_.hdr_max_nits, graphics_.hdr_paper_white);
    // Sin mapa este frame (espejo de VR, sin el shader): sin ganancia.
    push.gain_strength = hdr_gain_frame_ && !mirror_only_ ? 1.0f : 0.0f;
    push.ui_mask = hdr_snapshot_frame_ ? 1.0f : 0.0f;
    hdr_gain_frame_ = false;
    hdr_snapshot_frame_ = false;
    cmd.pushConstants<GpuHdrOutputPush>(*hdr_output_pass_.layout(), vk::ShaderStageFlagBits::eFragment, 0, push);
    cmd.draw(3, 1, 0, 0);
    compat::endRendering(cmd);

    barrierOne(cmd, imageBarrier(swap_image, vk::ImageLayout::eColorAttachmentOptimal, vk::ImageLayout::ePresentSrcKHR,
                                 vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                                 vk::AccessFlagBits2::eColorAttachmentWrite, vk::PipelineStageFlagBits2::eBottomOfPipe,
                                 vk::AccessFlagBits2::eNone));
}

// -----------------------------------------------------------------------------
// LUT 3D (.cube)
// -----------------------------------------------------------------------------

namespace {
// LUT guardadas a la vez (ademas de la identidad): las de unos pocos
// volumenes. Cada una son lado^3 * 8 bytes (33^3: 287 KB; 65^3: 2,2 MB).
constexpr std::size_t kColorLutCache = 4;
// Cada cuanto se mira si el .cube en uso cambio en disco.
constexpr auto kColorLutCheckPeriod = std::chrono::seconds(1);

std::filesystem::file_time_type fileTime(const std::string& path) {
    std::error_code ec;
    const auto t = vfs::last_write_time(pathFromUtf8(path), ec);
    return ec ? std::filesystem::file_time_type{} : t;
}
}  // namespace

VulkanRenderer::ColorLutTexture* VulkanRenderer::uploadColorLut(const CubeLut& lut, const std::string& path) {
    if (!lut.valid()) return nullptr;
    const std::vector<std::uint16_t> texels = cubeLutToHalfRgba(lut);
    const vk::Format format = vk::Format::eR16G16B16A16Sfloat;
    const vk::DeviceSize bytes = texels.size() * sizeof(std::uint16_t);

    VulkanBuffer staging;
    staging.create(device_, bytes, vk::BufferUsageFlagBits::eTransferSrc,
                   vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
    staging.write(texels.data(), bytes);

    // (RM2) Una textura nueva (nada en vuelo la usa): sin waitIdle. Los sets
    // de cada hueco pasan a ella cuando ese hueco ya no esta en vuelo
    // (bindColorLutSlot).
    auto texture = std::make_unique<ColorLutTexture>();
    vk::ImageCreateInfo image_info{};
    image_info.imageType = vk::ImageType::e3D;
    image_info.format = format;
    image_info.extent = vk::Extent3D{lut.size, lut.size, lut.size};
    image_info.mipLevels = 1;
    image_info.arrayLayers = 1;
    image_info.samples = vk::SampleCountFlagBits::e1;
    image_info.tiling = vk::ImageTiling::eOptimal;
    image_info.usage = vk::ImageUsageFlagBits::eTransferDst | vk::ImageUsageFlagBits::eSampled;
    image_info.initialLayout = vk::ImageLayout::eUndefined;
    texture->image = vk::raii::Image(device_.handle(), image_info);
    const vk::MemoryRequirements requirements = texture->image.getMemoryRequirements();
    vk::MemoryAllocateInfo allocate{};
    allocate.allocationSize = requirements.size;
    allocate.memoryTypeIndex = device_.findMemoryType(requirements.memoryTypeBits, vk::MemoryPropertyFlagBits::eDeviceLocal);
    // Se usa en cada frame: con la memoria de video llena, lo ultimo que puede salir.
    const vk::MemoryPriorityAllocateInfoEXT priority{1.0f};
    if (device_.memoryPrioritySupported()) allocate.pNext = &priority;
    texture->memory = vk::raii::DeviceMemory(device_.handle(), allocate);
    texture->image.bindMemory(*texture->memory, 0);

    vk::ImageViewCreateInfo view_info{};
    view_info.image = *texture->image;
    view_info.viewType = vk::ImageViewType::e3D;
    view_info.format = format;
    view_info.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
    texture->view = vk::raii::ImageView(device_.handle(), view_info);

    const vk::Image image = *texture->image;
    device_.submitOneTime([&](const vk::raii::CommandBuffer& cmd) {
        barrierOne(cmd, imageBarrier(image, vk::ImageLayout::eUndefined, vk::ImageLayout::eTransferDstOptimal,
                                     vk::PipelineStageFlagBits2::eTopOfPipe, vk::AccessFlagBits2::eNone,
                                     vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferWrite));
        vk::BufferImageCopy region{};
        region.imageSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, 0, 0, 1};
        region.imageExtent = vk::Extent3D{lut.size, lut.size, lut.size};
        cmd.copyBufferToImage(*staging.handle(), image, vk::ImageLayout::eTransferDstOptimal, region);
        barrierOne(cmd, imageBarrier(image, vk::ImageLayout::eTransferDstOptimal, kRead,
                                     vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferWrite,
                                     vk::PipelineStageFlagBits2::eFragmentShader,
                                     vk::AccessFlagBits2::eShaderSampledRead));
    });
    texture->path = path;
    texture->size = lut.size;
    texture->domain_min = lut.domain_min;
    texture->domain_max = lut.domain_max;
    texture->last_use = ++color_lut_uses_;
    color_luts_.push_back(std::move(texture));
    return color_luts_.back().get();
}

VulkanRenderer::ColorLutTexture* VulkanRenderer::loadColorLut(const std::string& path) {
    // La fecha antes de leer: si el archivo cambia mientras se lee, la
    // siguiente mirada lo vuelve a cargar.
    const std::filesystem::file_time_type time = fileTime(path);
    CubeLut lut;
    std::string error;
    if (!loadCubeLut(pathFromUtf8(path), lut, error)) {
        std::cerr << "[Vulkan] " << error << "\n";
        color_lut_failed_ = path;
        color_lut_failed_time_ = time;
        return nullptr;
    }
    ColorLutTexture* texture = uploadColorLut(lut, path);
    if (texture == nullptr) return nullptr;
    texture->file_time = time;
    if (color_lut_failed_ == path) color_lut_failed_.clear();
    std::cout << "[Vulkan] LUT de color: " << path << " (" << lut.size << "^3"
              << (lut.title.empty() ? std::string() : ", " + lut.title) << ")\n";
    return texture;
}

VulkanRenderer::ColorLutTexture* VulkanRenderer::colorLutIdentity() {
    for (const auto& t : color_luts_) {
        if (t->path.empty()) return t.get();
    }
    return uploadColorLut(makeIdentityCubeLut(2), std::string());
}

void VulkanRenderer::releaseColorLuts() {
    // (Revision) Lo normal (sin LUT, o pocas y ninguna vieja): nada que
    // soltar y sin reservar memoria cada frame.
    const bool any_stale =
        std::any_of(color_luts_.begin(), color_luts_.end(), [](const auto& t) { return t->stale; });
    if (!any_stale && color_luts_.size() <= kColorLutCache + 1) return;
    // Se suelta una por llamada (basta: se llama cada frame).
    std::vector<LutCacheEntryState> states;
    states.reserve(color_luts_.size());
    for (const auto& t : color_luts_) {
        LutCacheEntryState st{};
        st.pinned = t->path.empty() || t.get() == color_lut_active_ ||
                    std::find(color_lut_bound_.begin(), color_lut_bound_.end(), *t->view) != color_lut_bound_.end();
        st.stale = t->stale;
        st.last_use = t->last_use;
        states.push_back(st);
    }
    const int victim = lutCacheVictim(states, kColorLutCache + 1);
    if (victim >= 0) color_luts_.erase(color_luts_.begin() + victim);
}

void VulkanRenderer::updateColorLut() {
    const std::string& wanted = user_post_.color_lut;
    const auto now = std::chrono::steady_clock::now();
    const bool check_disk = now - color_lut_checked_ >= kColorLutCheckPeriod;
    if (check_disk) color_lut_checked_ = now;

    if (wanted.empty()) {
        // Sin LUT: la intensidad va a 0 (fillColorLutSettings) y la textura
        // enlazada se queda (volver a entrar en el volumen no la relee).
        color_lut_active_ = nullptr;
        releaseColorLuts();
        return;
    }
    if (color_lut_active_ != nullptr && color_lut_active_->path == wanted) {
        color_lut_active_->last_use = ++color_lut_uses_;
        // (RM2) El .cube cambio en disco (editado en Resolve, reexportado): se
        // recarga. Si el nuevo no se puede leer (a medio guardar, roto) se
        // queda la de antes hasta que el archivo vuelva a cambiar.
        if (check_disk) {
            const auto t = fileTime(wanted);
            const bool failed_before = wanted == color_lut_failed_ && t == color_lut_failed_time_;
            if (t != std::filesystem::file_time_type{} && t != color_lut_active_->file_time && !failed_before) {
                std::cout << "[Vulkan] LUT de color: " << wanted << " cambio en disco, se recarga\n";
                if (ColorLutTexture* fresh = loadColorLut(wanted)) {
                    color_lut_active_->stale = true;  // se suelta cuando ningun hueco la use
                    color_lut_active_ = fresh;
                }
            }
        }
        releaseColorLuts();
        return;
    }
    // Ya subida (otra vez el mismo volumen): sin leer el disco.
    for (const auto& t : color_luts_) {
        if (t->path == wanted && !t->stale) {
            color_lut_active_ = t.get();
            t->last_use = ++color_lut_uses_;
            releaseColorLuts();
            return;
        }
    }
    color_lut_active_ = nullptr;
    // No se reintenta cada frame; si el archivo cambia (se arreglo), si.
    if (wanted != color_lut_failed_ || (check_disk && fileTime(wanted) != color_lut_failed_time_)) {
        color_lut_active_ = loadColorLut(wanted);
    }
    releaseColorLuts();
}

void VulkanRenderer::writeColorLutDescriptors() {
    // Todos los huecos (bajo waitIdle: updatePostDescriptors). La primera
    // vez, la identidad (el binding 7 siempre tiene algo).
    ColorLutTexture* texture = color_lut_active_ != nullptr ? color_lut_active_ : colorLutIdentity();
    if (texture == nullptr) return;
    color_lut_bound_.fill(vk::ImageView{});
    for (std::uint32_t i = 0; i < kMaxFramesInFlight; ++i) {
        ColorLutTexture* keep = color_lut_active_;
        color_lut_active_ = texture;
        bindColorLutSlot(i);
        color_lut_active_ = keep;
    }
}

void VulkanRenderer::bindColorLutSlot(std::uint32_t frame_index) {
    if (frame_index >= color_lut_bound_.size() || color_lut_active_ == nullptr) return;
    const vk::ImageView view = *color_lut_active_->view;
    if (color_lut_bound_[frame_index] == view) return;
    vk::DescriptorImageInfo info{};
    info.sampler = *composite_pass_.sampler();
    info.imageView = view;
    info.imageLayout = kRead;
    const auto write = [&](const vk::raii::DescriptorSet& set) {
        vk::WriteDescriptorSet w{};
        w.dstSet = *set;
        w.dstBinding = 7;
        w.descriptorType = vk::DescriptorType::eCombinedImageSampler;
        w.setImageInfo(info);
        device_.handle().updateDescriptorSets(w, nullptr);
    };
    if (frame_index < composite_sets_.size()) write(composite_sets_[frame_index]);
    if (frame_index < early_composite_sets_.size()) write(early_composite_sets_[frame_index]);
    color_lut_bound_[frame_index] = view;
}

void VulkanRenderer::fillColorLutSettings(GpuCompositeSettings& settings, std::uint32_t frame_index) {
    // Solo la LUT pedida: si la nueva no se pudo leer, no se aplica la anterior.
    const bool active = !post_.color_lut.empty() && color_lut_active_ != nullptr &&
                        post_.color_lut == color_lut_active_->path && color_lut_active_->size >= 2;
    // (RM2) El hueco de este frame ya no esta en vuelo (su fence se espero):
    // su binding 7 pasa a la LUT de ahora antes de grabar la composicion.
    if (active) bindColorLutSlot(frame_index);
    const bool bound = active && frame_index < color_lut_bound_.size() &&
                       color_lut_bound_[frame_index] == *color_lut_active_->view;
    const float intensity = bound ? std::clamp(post_.color_lut_intensity, 0.0f, 1.0f) : 0.0f;
    const core::Vec3 lo = bound ? color_lut_active_->domain_min : core::Vec3{0.0f, 0.0f, 0.0f};
    const core::Vec3 hi = bound ? color_lut_active_->domain_max : core::Vec3{1.0f, 1.0f, 1.0f};
    const std::uint32_t size = bound ? color_lut_active_->size : 2u;
    settings.lut_min = core::Vec4{lo.x, lo.y, lo.z, intensity};
    settings.lut_max = core::Vec4{hi.x, hi.y, hi.z, static_cast<float>(std::max(size, 2u))};
}

}  // namespace cramion::gfx
