#include "CramionFX/asset/CloseDetail.h"

#include "CramionFX/core/Parallel.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace cramion::asset {
namespace {

std::uint32_t hashCell(std::uint32_t x, std::uint32_t y, std::uint32_t seed) {
    std::uint32_t h = x * 0x8da6b343u ^ y * 0xd8163841u ^ seed * 0xcb1ab31fu;
    h ^= h >> 15u;
    h *= 0x2c1b3c6du;
    h ^= h >> 12u;
    h *= 0x297a2d39u;
    h ^= h >> 15u;
    return h;
}

float unit(std::uint32_t h) { return static_cast<float>(h & 0xFFFFFFu) / 16777215.0f; }

// Ruido de gradiente que se repite cada `cells` celdas (-0.7 .. 0.7 mas o menos).
float gradientNoise(float x, float y, std::uint32_t cells, std::uint32_t seed) {
    const float fx = std::floor(x);
    const float fy = std::floor(y);
    const auto x0 = static_cast<std::uint32_t>(fx) % cells;
    const auto y0 = static_cast<std::uint32_t>(fy) % cells;
    const std::uint32_t x1 = (x0 + 1u) % cells;
    const std::uint32_t y1 = (y0 + 1u) % cells;
    const float u = x - fx;
    const float v = y - fy;
    const auto corner = [&](std::uint32_t cx, std::uint32_t cy, float dx, float dy) {
        const float angle = unit(hashCell(cx, cy, seed)) * 6.2831853f;
        return std::cos(angle) * dx + std::sin(angle) * dy;
    };
    const auto fade = [](float t) { return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f); };
    const float a = corner(x0, y0, u, v);
    const float b = corner(x1, y0, u - 1.0f, v);
    const float c = corner(x0, y1, u, v - 1.0f);
    const float d = corner(x1, y1, u - 1.0f, v - 1.0f);
    const float s = fade(u);
    const float t = fade(v);
    return (a + (b - a) * s) * (1.0f - t) + (c + (d - c) * s) * t;
}

// Distancia al grano mas cercano (0 en su centro), repetida cada `cells`.
float grains(float x, float y, std::uint32_t cells, std::uint32_t seed) {
    const float fx = std::floor(x);
    const float fy = std::floor(y);
    float best = 4.0f;
    for (int j = -1; j <= 1; ++j) {
        for (int i = -1; i <= 1; ++i) {
            const auto cx = static_cast<std::uint32_t>(static_cast<int>(fx) + i + static_cast<int>(cells)) % cells;
            const auto cy = static_cast<std::uint32_t>(static_cast<int>(fy) + j + static_cast<int>(cells)) % cells;
            const std::uint32_t h = hashCell(cx, cy, seed);
            const float px = fx + static_cast<float>(i) + unit(h);
            const float py = fy + static_cast<float>(j) + unit(h * 0x9E3779B1u);
            best = std::min(best, (px - x) * (px - x) + (py - y) * (py - y));
        }
    }
    return std::sqrt(best);
}

void normalize(std::vector<float>& values) {
    double sum = 0.0;
    double squares = 0.0;
    for (const float v : values) sum += v;
    const double mean = sum / static_cast<double>(values.size());
    for (const float v : values) squares += (v - mean) * (v - mean);
    const double deviation = std::sqrt(squares / static_cast<double>(values.size()));
    const float scale = deviation > 1e-9 ? static_cast<float>(1.0 / deviation) : 0.0f;
    for (float& v : values) v = (v - static_cast<float>(mean)) * scale;
}

// Tres desviaciones a cada lado del 0.5.
std::uint8_t encode(float value) {
    return static_cast<std::uint8_t>(std::clamp(value / 6.0f + 0.5f, 0.0f, 1.0f) * 255.0f + 0.5f);
}

}  // namespace

std::vector<std::uint8_t> closeDetailImage(std::uint32_t size) {
    size = std::max(size, 8u);
    const std::size_t count = static_cast<std::size_t>(size) * size;
    std::vector<float> height(count);
    std::vector<float> wide(count);
    // Con 512 muestras por repeticion y 8 por texel, las celdas van de ~3
    // texeles (24 muestras: donde a la textura le empieza a faltar detalle) a
    // un tercio de texel.
    const float to_unit = 1.0f / static_cast<float>(size);
    core::parallelFor(size, 16, [&](std::size_t begin, std::size_t end) {
        for (std::size_t y = begin; y < end; ++y) {
            for (std::uint32_t x = 0; x < size; ++x) {
                const float u = (static_cast<float>(x) + 0.5f) * to_unit;
                const float v = (static_cast<float>(y) + 0.5f) * to_unit;
                const auto octave = [&](std::uint32_t cells, std::uint32_t seed) {
                    return gradientNoise(u * static_cast<float>(cells), v * static_cast<float>(cells), cells, seed);
                };
                float h = octave(22, 11) + 0.72f * octave(46, 23) + 0.5f * octave(93, 37) + 0.34f * octave(171, 53);
                // Granos sueltos y poros: lo que distingue una piedra o un
                // revoco de una nube.
                const float grain = grains(u * 58.0f, v * 58.0f, 58, 71);
                h += 0.55f * std::max(0.0f, 0.42f - grain);
                const float pore = grains(u * 31.0f, v * 31.0f, 31, 97);
                h -= 1.4f * std::max(0.0f, 0.2f - pore);
                const std::size_t i = y * size + x;
                height[i] = h;
                wide[i] = octave(13, 131) + 0.6f * octave(29, 149);
            }
        }
    });
    normalize(height);
    normalize(wide);

    std::vector<float> slope_u(count);
    std::vector<float> slope_v(count);
    for (std::uint32_t y = 0; y < size; ++y) {
        const std::size_t up = static_cast<std::size_t>((y + size - 1u) % size) * size;
        const std::size_t down = static_cast<std::size_t>((y + 1u) % size) * size;
        const std::size_t row = static_cast<std::size_t>(y) * size;
        for (std::uint32_t x = 0; x < size; ++x) {
            slope_u[row + x] = height[row + (x + 1u) % size] - height[row + (x + size - 1u) % size];
            slope_v[row + x] = height[down + x] - height[up + x];
        }
    }
    normalize(slope_u);
    normalize(slope_v);

    std::vector<std::uint8_t> rgba(count * 4u);
    for (std::size_t i = 0; i < count; ++i) {
        rgba[i * 4u + 0u] = encode(slope_u[i]);
        rgba[i * 4u + 1u] = encode(slope_v[i]);
        rgba[i * 4u + 2u] = encode(height[i]);
        rgba[i * 4u + 3u] = encode(wide[i]);
    }
    return rgba;
}

}  // namespace cramion::asset
