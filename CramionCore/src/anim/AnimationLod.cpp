#include "CramionCore/anim/AnimationLod.h"

#include <algorithm>
#include <bit>
#include <cmath>

namespace cramion::anim {

using core::Mat4;
using core::Vec3;

namespace {
// Lo que aceleran las manos y los pies de alguien corriendo (m/s^2): un pie que
// va y viene 0,4 m vez y media por segundo. En un gigante el recorrido es mayor
// y el paso mas lento: sale parecido.
constexpr float kLimbAcceleration = 35.0f;
// Lo que no se ve de frente: al menos 10 poses por segundo.
constexpr float kOffscreenSeconds = 0.1f;
}  // namespace

float pixelsPerMeter(const LodView& view, const Vec3& center, float radius) {
    if (view.orthographic) return view.pixels_per_meter;
    const float distance = core::length(center - view.position);
    return view.pixels_per_meter / std::max(distance - radius, 0.1f);
}

int animationInterval(const LodView* views, std::size_t view_count, const Vec3& center, float radius,
                      float frame_seconds, const AnimationLodSettings& settings) {
    if (view_count == 0 || !(frame_seconds > 0.0f) || !std::isfinite(frame_seconds)) return 1;
    int best = 1 << 16;
    for (std::size_t i = 0; i < view_count && best > 1; ++i) {
        const LodView& view = views[i];
        const Vec3 to = center - view.position;
        const float distance = core::length(to);
        if (!std::isfinite(distance)) return 1;
        // Entero detras de la camara, con margen para lo que esta justo al lado.
        if (!view.orthographic && distance > radius + 1.0f &&
            core::dot(to, view.forward) < -0.25f * distance - radius) {
            const int frames = static_cast<int>(kOffscreenSeconds / frame_seconds + 0.01f);
            best = std::min(best, std::clamp(frames, 1, std::max(settings.offscreen_frames, 1)));
            continue;
        }
        const float away = std::max(distance - radius, 0.0f);
        // Los topes en metros valen para una vista normal; con zoom manda el error.
        const int cap = away <= settings.near_distance  ? 1
                        : away <= settings.mid_distance ? 2
                        : away <= settings.far_distance ? 4
                                                        : 8;
        if (cap == 1) return 1;
        const float pixels = std::max(pixelsPerMeter(view, center, radius), 1e-3f);
        const float seconds = std::sqrt(8.0f * std::max(settings.pixel_error, 0.01f) / (kLimbAcceleration * pixels));
        const int frames = std::clamp(static_cast<int>(seconds / frame_seconds + 0.001f), 1, cap);
        // En potencias de 2: menos cambios de ritmo al acercarse.
        best = std::min(best, static_cast<int>(std::bit_floor(static_cast<unsigned>(frames))));
    }
    return std::max(best, 1);
}

bool AnimationPace::step(int interval, std::uint32_t seed) {
    interval = std::max(interval, 1);
    ++waited_;
    if (interval_ != 0 && waited_ < interval) {
        interval_ = interval;
        return false;
    }
    // La primera, ya; la siguiente, cada uno a su turno.
    const bool spread = interval > 1 && interval_ <= 1;
    waited_ = spread ? static_cast<int>(seed % static_cast<std::uint32_t>(interval)) : 0;
    interval_ = interval;
    return true;
}

void PoseBlend::begin(const std::vector<Mat4>& current, int steps) {
    if (steps <= 1) {
        reset();
        return;
    }
    if (blending() && from_.size() == current.size()) {
        // A medio camino (cambio el ritmo): se parte de lo que se veia.
        apply(current, from_);
    } else {
        from_ = current;
    }
    steps_ = steps;
    step_ = 1;
}

Mat4 PoseBlend::bone(const std::vector<Mat4>& target, std::size_t index) const {
    if (index >= target.size()) return Mat4::identity();
    if (!blending() || index >= from_.size()) return target[index];
    const float t = amount();
    Mat4 out = target[index];
    const Mat4& from = from_[index];
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 3; ++r) out.m[c][r] = from.m[c][r] + (out.m[c][r] - from.m[c][r]) * t;
    }
    return out;
}

void PoseBlend::apply(const std::vector<Mat4>& target, std::vector<Mat4>& out) const {
    if (!blending() || from_.size() != target.size()) {
        out = target;
        return;
    }
    const float t = amount();
    out.resize(target.size());  // (puede ser from_: cada hueso se lee antes de escribirse)
    for (std::size_t i = 0; i < target.size(); ++i) {
        const Mat4 from = from_[i];
        const Mat4& to = target[i];
        Mat4& result = out[i];
        for (int c = 0; c < 4; ++c) {
            for (int r = 0; r < 3; ++r) result.m[c][r] = from.m[c][r] + (to.m[c][r] - from.m[c][r]) * t;
            result.m[c][3] = to.m[c][3];
        }
    }
}

}  // namespace cramion::anim
