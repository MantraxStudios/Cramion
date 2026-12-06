#include "CramionFX/vk/DisplayOutput.h"
#include "CramionFX/vk/DisplayOutputVk.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace cramion::gfx {

const char* outputEncodingName(OutputEncoding encoding) {
    switch (encoding) {
        case OutputEncoding::Hdr10Pq: return "HDR10 (PQ, BT.2020)";
        case OutputEncoding::ScRgbLinear: return "scRGB (lineal)";
        default: return "SDR";
    }
}

namespace {

vk::SurfaceFormatKHR chooseSdr(const std::vector<vk::SurfaceFormatKHR>& available) {
    // Preferencia: BGRA8 (el habitual en Windows), luego RGBA8 (Android) y
    // luego el de 10 bits.
    const std::array<vk::Format, 4> preferred = {vk::Format::eB8G8R8A8Unorm, vk::Format::eR8G8B8A8Unorm,
                                                 vk::Format::eA2B10G10R10UnormPack32,
                                                 vk::Format::eA2R10G10B10UnormPack32};
    for (const vk::Format wanted : preferred) {
        for (const auto& format : available) {
            if (format.format == wanted && format.colorSpace == vk::ColorSpaceKHR::eSrgbNonlinear) return format;
        }
    }
    // Como ultimo recurso cualquiera que no sea _SRGB.
    for (const auto& format : available) {
        const bool srgb = format.format == vk::Format::eB8G8R8A8Srgb || format.format == vk::Format::eR8G8B8A8Srgb ||
                          format.format == vk::Format::eA8B8G8R8SrgbPack32;
        if (!srgb && format.colorSpace == vk::ColorSpaceKHR::eSrgbNonlinear) return format;
    }
    // (Revision) Con VK_EXT_swapchain_colorspace la lista trae tambien los
    // HDR: el ultimo recurso sigue siendo el primero en sRGB no lineal (el
    // front() de antes, cuando la lista solo tenia esos).
    for (const auto& format : available) {
        if (format.colorSpace == vk::ColorSpaceKHR::eSrgbNonlinear) return format;
    }
    return available.front();
}

bool findHdr10(const std::vector<vk::SurfaceFormatKHR>& available, vk::SurfaceFormatKHR& out) {
    for (const vk::Format wanted : {vk::Format::eA2B10G10R10UnormPack32, vk::Format::eA2R10G10B10UnormPack32}) {
        for (const auto& format : available) {
            if (format.format == wanted && format.colorSpace == vk::ColorSpaceKHR::eHdr10St2084EXT) {
                out = format;
                return true;
            }
        }
    }
    return false;
}

bool findScRgb(const std::vector<vk::SurfaceFormatKHR>& available, vk::SurfaceFormatKHR& out) {
    for (const auto& format : available) {
        if (format.format == vk::Format::eR16G16B16A16Sfloat &&
            format.colorSpace == vk::ColorSpaceKHR::eExtendedSrgbLinearEXT) {
            out = format;
            return true;
        }
    }
    return false;
}

}  // namespace

SurfaceFormatChoice chooseOutputFormat(const std::vector<vk::SurfaceFormatKHR>& available, HdrOutput wanted,
                                       bool colorspace_extension) {
    if (available.empty()) {
        throw std::runtime_error("La superficie no expone ningun formato de color.");
    }
    SurfaceFormatChoice choice{};
    choice.surface = chooseSdr(available);
    choice.ui_format = choice.surface.format;
    if (wanted == HdrOutput::Off) return choice;
    // La UI y el FXAA se dibujan en una imagen SDR aparte con el formato SDR
    // de siempre: los pipelines de las herramientas (ImGui) se crearon con el
    // y no cambian al encender o apagar el HDR.
    vk::SurfaceFormatKHR hdr{};
    bool found = false;
    OutputEncoding encoding = OutputEncoding::Sdr;
    if (colorspace_extension) {
        if ((wanted == HdrOutput::Auto || wanted == HdrOutput::Hdr10) && findHdr10(available, hdr)) {
            found = true;
            encoding = OutputEncoding::Hdr10Pq;
        } else if ((wanted == HdrOutput::Auto || wanted == HdrOutput::ScRgb) && findScRgb(available, hdr)) {
            found = true;
            encoding = OutputEncoding::ScRgbLinear;
        }
    }
    if (!found) {
        // Vuelta a SDR: todo como si no se hubiera pedido.
        choice.hdr_fell_back = true;
        return choice;
    }
    choice.surface = hdr;
    choice.encoding = encoding;
    return choice;
}

float pqEncode(float nits) {
    constexpr float m1 = 2610.0f / 16384.0f;
    constexpr float m2 = 2523.0f / 4096.0f * 128.0f;
    constexpr float c1 = 3424.0f / 4096.0f;
    constexpr float c2 = 2413.0f / 4096.0f * 32.0f;
    constexpr float c3 = 2392.0f / 4096.0f * 32.0f;
    const float y = std::clamp(nits / 10000.0f, 0.0f, 1.0f);
    const float p = std::pow(y, m1);
    return std::pow((c1 + c2 * p) / (1.0f + c3 * p), m2);
}

float pqDecode(float value) {
    constexpr float m1 = 2610.0f / 16384.0f;
    constexpr float m2 = 2523.0f / 4096.0f * 128.0f;
    constexpr float c1 = 3424.0f / 4096.0f;
    constexpr float c2 = 2413.0f / 4096.0f * 32.0f;
    constexpr float c3 = 2392.0f / 4096.0f * 32.0f;
    const float e = std::pow(std::clamp(value, 0.0f, 1.0f), 1.0f / m2);
    const float y = std::pow(std::max(e - c1, 0.0f) / (c2 - c3 * e), 1.0f / m1);
    return y * 10000.0f;
}

float clampPaperWhite(float nits) {
    if (!std::isfinite(nits)) return 200.0f;
    return std::clamp(nits, 80.0f, 500.0f);
}

float clampMaxNits(float nits, float paper_white) {
    if (!std::isfinite(nits)) nits = 1000.0f;
    return std::clamp(nits, clampPaperWhite(paper_white), 10000.0f);
}

float hdrPeakRatio(float max_nits, float paper_white) {
    const float paper = clampPaperWhite(paper_white);
    return std::max(clampMaxNits(max_nits, paper_white) / paper, 1.0f);
}

float hdrShoulderWeight(float sdr_max) {
    // smoothstep(0.5, 0.95, sdr_max), como en el shader.
    const float t = std::clamp((sdr_max - 0.5f) / (0.95f - 0.5f), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

std::array<float, 3> hdrGain(const std::array<float, 3>& sdr, const std::array<float, 3>& extended, float peak,
                             float saturation, float vibrance, float colorblind) {
    // Paso a paso como composite.frag (CRAMION_HDR_GAIN).
    using Rgb = std::array<float, 3>;
    peak = std::isfinite(peak) ? std::max(peak, 1.0f) : 1.0f;
    const auto luminance = [](const Rgb& c) { return 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]; };
    const auto max3 = [](const Rgb& c) { return std::max(c[0], std::max(c[1], c[2])); };
    const auto min3 = [](const Rgb& c) { return std::min(c[0], std::min(c[1], c[2])); };
    // mix(vec3(luminance(c)), c, t), con su tope por abajo y por arriba.
    const auto around_luma = [&](const Rgb& c, float t, float top) {
        const float l = luminance(c);
        Rgb r{};
        for (int i = 0; i < 3; ++i) r[i] = std::clamp(l + (c[i] - l) * t, 0.0f, top);
        return r;
    };
    const float w = hdrShoulderWeight(max3(sdr));
    Rgb hdr{};
    for (int i = 0; i < 3; ++i) {
        const float ext = std::isfinite(extended[i]) ? extended[i] : sdr[i];
        hdr[i] = sdr[i] + (std::max(sdr[i], ext) - sdr[i]) * w;
    }
    constexpr float kNoTop = 1e30f;
    Rgb s = around_luma(sdr, saturation, kNoTop);
    Rgb h = around_luma(hdr, saturation, kNoTop);
    const float vib = 1.0f + vibrance * (1.0f - (max3(s) - min3(s)));
    s = around_luma(s, vib, 1.0f);
    h = around_luma(h, vib, peak);
    Rgb gain{1.0f, 1.0f, 1.0f};
    for (int i = 0; i < 3; ++i) {
        if (s[i] > 1e-4f) gain[i] = std::clamp(h[i] / s[i], 0.0f, peak);
    }
    if (colorblind > 0.0f) {
        const float lum_gain = std::clamp(luminance(h) / std::max(luminance(s), 1e-4f), 1.0f, peak);
        const float k = std::clamp(colorblind, 0.0f, 1.0f);
        for (float& g : gain) g += (lum_gain - g) * k;
    }
    return gain;
}

float hdrUiCover(float max_abs_diff) {
    return std::clamp(max_abs_diff * 255.0f - 1.0f, 0.0f, 1.0f);
}

int lutCacheVictim(const std::vector<LutCacheEntryState>& entries, std::size_t max_entries) {
    for (std::size_t i = 0; i < entries.size(); ++i) {
        if (entries[i].stale && !entries[i].pinned) return static_cast<int>(i);
    }
    if (entries.size() <= max_entries) return -1;
    int victim = -1;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        if (entries[i].pinned) continue;
        if (victim < 0 || entries[i].last_use < entries[static_cast<std::size_t>(victim)].last_use) {
            victim = static_cast<int>(i);
        }
    }
    return victim;
}

std::uint32_t reflexMinimumIntervalUs(float fps_cap) {
    // Sin tope o uno absurdo (mas de 1000 FPS): 0 = sin tope.
    if (!std::isfinite(fps_cap) || fps_cap <= 0.0f || fps_cap > 1000.0f) return 0;
    return static_cast<std::uint32_t>(std::lround(1'000'000.0 / std::max(fps_cap, 1.0f)));
}

std::uint32_t antiLagMaxFps(float fps_cap) {
    if (!std::isfinite(fps_cap) || fps_cap <= 0.0f || fps_cap > 1000.0f) return 0;
    return static_cast<std::uint32_t>(std::max(std::lround(fps_cap), 1L));
}

bool latencyBackendCapsFps(LatencyBackend backend, float fps_cap) {
    if (backend == LatencyBackend::Reflex) return reflexMinimumIntervalUs(fps_cap) > 0;
    if (backend == LatencyBackend::AntiLag) return antiLagMaxFps(fps_cap) > 0;
    return false;
}

bool reflexBreakdown(const ReflexFrameTimes& t, LatencyBreakdown& out) {
    const std::uint64_t start = t.input_sample != 0 ? t.input_sample : t.sim_start;
    // (Revision) Sin el final del render en la GPU el frame sigue en vuelo
    // (los ultimos de cada consulta, justo tras presentar): no es una
    // muestra. Antes contaba hasta el final de la presentacion (solo la CPU,
    // bastante menos) y ese frame ya no se volvia a medir: la media salia baja.
    if (start == 0 || t.gpu_render_end <= start) return false;
    const std::uint64_t end = std::max(t.gpu_render_end, t.present_end);
    const auto span = [](std::uint64_t a, std::uint64_t b) {
        return a != 0 && b > a ? static_cast<float>(b - a) / 1000.0f : 0.0f;
    };
    LatencyBreakdown b{};
    b.pc_latency_ms = static_cast<float>(end - start) / 1000.0f;
    // Mas de 2 s: un frame de carga o tiempos rotos (no es latencia).
    if (b.pc_latency_ms > 2000.0f) return false;
    b.simulation_ms = span(t.sim_start, t.sim_end);
    b.render_submit_ms = span(t.render_submit_start, t.render_submit_end);
    b.present_ms = span(t.present_start, t.present_end);
    b.driver_ms = span(t.driver_start, t.driver_end);
    b.os_queue_ms = span(t.os_queue_start, t.os_queue_end);
    b.gpu_ms = span(t.gpu_render_start, t.gpu_render_end);
    b.samples = 1;
    out = b;
    return true;
}

void accumulateBreakdown(LatencyBreakdown& average, const LatencyBreakdown& sample) {
    if (sample.samples == 0) return;
    if (average.samples == 0) {
        average = sample;
        average.samples = 1;
        return;
    }
    constexpr float k = 1.0f / 8.0f;
    const auto mix = [](float& a, float b) { a += (b - a) * k; };
    mix(average.pc_latency_ms, sample.pc_latency_ms);
    mix(average.simulation_ms, sample.simulation_ms);
    mix(average.render_submit_ms, sample.render_submit_ms);
    mix(average.present_ms, sample.present_ms);
    mix(average.driver_ms, sample.driver_ms);
    mix(average.os_queue_ms, sample.os_queue_ms);
    mix(average.gpu_ms, sample.gpu_ms);
    ++average.samples;
}

std::uint64_t accumulateReflexReport(std::vector<ReflexFrameTimes>& frames, std::uint64_t last_reported,
                                     LatencyBreakdown& average, std::vector<float>& samples) {
    std::sort(frames.begin(), frames.end(),
              [](const ReflexFrameTimes& a, const ReflexFrameTimes& b) { return a.present_id < b.present_id; });
    for (const ReflexFrameTimes& t : frames) {
        if (t.present_id <= last_reported) continue;
        LatencyBreakdown sample{};
        if (!reflexBreakdown(t, sample)) continue;  // en vuelo (o roto): la siguiente consulta
        samples.push_back(sample.pc_latency_ms);
        accumulateBreakdown(average, sample);
        last_reported = t.present_id;
    }
    return last_reported;
}

const char* latencyBackendName(LatencyBackend backend) {
    switch (backend) {
        case LatencyBackend::PresentWait: return "present_wait";
        case LatencyBackend::Reflex: return "Reflex";
        case LatencyBackend::AntiLag: return "Anti-Lag 2";
        default: return "ninguno";
    }
}

const char* lowLatencyModeName(LowLatencyMode mode) {
    switch (mode) {
        case LowLatencyMode::On: return "activado";
        case LowLatencyMode::Boost: return "activado+boost";
        default: return "apagado";
    }
}

LatencyBackend chooseLatencyBackend(LowLatencyMode mode, const OutputExtensions& ext) {
    if (mode == LowLatencyMode::Off) return LatencyBackend::None;
    if (ext.nv_low_latency2 && ext.present_id) return LatencyBackend::Reflex;
    if (ext.amd_anti_lag) return LatencyBackend::AntiLag;
    if (ext.present_id && ext.present_wait) return LatencyBackend::PresentWait;
    return LatencyBackend::None;
}

std::uint64_t presentWaitTarget(LowLatencyMode mode, std::uint64_t next_id) {
    const std::uint64_t behind = mode == LowLatencyMode::Boost ? 1 : mode == LowLatencyMode::On ? 2 : 0;
    if (behind == 0 || next_id <= behind) return 0;
    return next_id - behind;
}

void LatencyMeter::frameStarted(std::uint64_t id, Clock::time_point when) {
    if (id == 0) return;
    starts_[id % starts_.size()] = Start{id, when};
}

bool LatencyMeter::frameFinished(std::uint64_t id, Clock::time_point when) {
    if (id == 0) return false;
    Start& s = starts_[id % starts_.size()];
    if (s.id != id) return false;
    s.id = 0;
    const float ms = std::chrono::duration<float, std::milli>(when - s.when).count();
    if (!(ms >= 0.0f) || ms > 2000.0f) return false;
    addSample(ms);
    return true;
}

void LatencyMeter::addSample(float ms) {
    if (!std::isfinite(ms) || ms < 0.0f) return;
    window_[next_] = ms;
    next_ = (next_ + 1) % kWindow;
    count_ = std::min(count_ + 1, kWindow);
    last_ms_ = ms;
}

float LatencyMeter::averageMs() const {
    if (count_ == 0) return 0.0f;
    float sum = 0.0f;
    for (std::size_t i = 0; i < count_; ++i) sum += window_[i];
    return sum / static_cast<float>(count_);
}

void LatencyMeter::reset() {
    starts_ = {};
    window_ = {};
    next_ = 0;
    count_ = 0;
    last_ms_ = 0.0f;
}

}  // namespace cramion::gfx
