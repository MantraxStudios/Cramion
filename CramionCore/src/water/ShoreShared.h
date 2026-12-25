#ifndef CRAMION_CORE_WATER_SHORE_SHARED_H
#define CRAMION_CORE_WATER_SHORE_SHARED_H

// Las olas de orilla (CramionFX/shaders/water_shore.glsl) compiladas para la
// CPU: el MISMO archivo que usa la GPU, con los tipos y las funciones de GLSL
// que necesita. Solo para dentro de CramionCore/water.

#include <cmath>
#include <cstdint>

namespace cramion::water::shore {

using uint = std::uint32_t;

struct vec2 {
    float x = 0.0f;
    float y = 0.0f;
    vec2() = default;
    vec2(float a, float b) : x(a), y(b) {}
    vec2& operator+=(vec2 b) {
        x += b.x;
        y += b.y;
        return *this;
    }
};
inline vec2 operator+(vec2 a, vec2 b) { return {a.x + b.x, a.y + b.y}; }
inline vec2 operator-(vec2 a, vec2 b) { return {a.x - b.x, a.y - b.y}; }
inline vec2 operator*(vec2 a, float s) { return {a.x * s, a.y * s}; }

struct vec4 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 0.0f;
    vec4() = default;
    vec4(float a, float b, float c, float d) : x(a), y(b), z(c), w(d) {}
    vec4& operator+=(const vec4& b) {
        x += b.x;
        y += b.y;
        z += b.z;
        w += b.w;
        return *this;
    }
};
inline vec4 operator+(const vec4& a, const vec4& b) { return {a.x + b.x, a.y + b.y, a.z + b.z, a.w + b.w}; }
inline vec4 operator-(const vec4& a, const vec4& b) { return {a.x - b.x, a.y - b.y, a.z - b.z, a.w - b.w}; }
inline vec4 operator*(const vec4& a, float s) { return {a.x * s, a.y * s, a.z * s, a.w * s}; }

inline float sqrt(float v) { return std::sqrt(v); }
inline float exp(float v) { return std::exp(v); }
inline float log(float v) { return std::log(v); }
inline float sin(float v) { return std::sin(v); }
inline float cos(float v) { return std::cos(v); }
inline float floor(float v) { return std::floor(v); }
inline float abs(float v) { return std::fabs(v); }
inline float min(float a, float b) { return b < a ? b : a; }
inline float max(float a, float b) { return a < b ? b : a; }
inline float clamp(float v, float low, float high) { return min(max(v, low), high); }
inline float mix(float a, float b, float t) { return a + (b - a) * t; }
inline vec2 mix(vec2 a, vec2 b, float t) { return a + (b - a) * t; }
inline vec4 mix(const vec4& a, const vec4& b, float t) { return a + (b - a) * t; }
inline float dot(vec2 a, vec2 b) { return a.x * b.x + a.y * b.y; }
inline float smoothstep(float a, float b, float x) {
    const float t = clamp((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#pragma clang diagnostic ignored "-Wunused-const-variable"
#endif
namespace {
#include "../../../CramionFX/shaders/water_shore.glsl"
}  // namespace
#if defined(__clang__)
#pragma clang diagnostic pop
#endif

}  // namespace cramion::water::shore

#endif  // CRAMION_CORE_WATER_SHORE_SHARED_H
