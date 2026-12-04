// La escala del tiempo del juego (GameTime.h).

#include "CramionCore/scripting/GameTime.h"

#include "CramionCore/cvar/CVar.h"

#include <algorithm>
#include <atomic>
#include <cmath>

namespace cramion::gametime {

namespace {

// El audio lo lee desde su hilo: atomico.
std::atomic<float> g_scale{1.0f};
float g_unscaled_delta = 0.0f;
double g_unscaled_time = 0.0;
std::uint64_t g_frame_index = 0;

cvar::CVar<bool> g_scale_audio("time.ScaleAudio", false,
                               "Time.timeScale tambien cambia el tono del audio (camara lenta = sonido mas grave). "
                               "Apagado: el audio suena siempre igual",
                               cvar::Saved);

}  // namespace

float scale() { return g_scale.load(std::memory_order_relaxed); }

void setScale(float s) {
    if (!std::isfinite(s) || s < 0.0f) s = 0.0f;
    g_scale.store(std::min(s, 100.0f), std::memory_order_relaxed);
}

void reset() {
    g_scale.store(1.0f, std::memory_order_relaxed);
    g_unscaled_delta = 0.0f;
    g_unscaled_time = 0.0;
}

float beginFrame(float real_delta) {
    const float dt = std::isfinite(real_delta) && real_delta > 0.0f ? real_delta : 0.0f;
    g_unscaled_delta = dt;
    g_unscaled_time += dt;
    ++g_frame_index;
    const float s = scale();
    return s == 1.0f ? dt : dt * s;  // con 1, exactamente el mismo valor de antes
}

float unscaledDelta() { return g_unscaled_delta; }
double unscaledTime() { return g_unscaled_time; }
std::uint64_t frameIndex() { return g_frame_index; }

float audioPitch() {
    if (!g_scale_audio.get()) return 1.0f;
    return std::max(scale(), 0.01f);
}

}  // namespace cramion::gametime
