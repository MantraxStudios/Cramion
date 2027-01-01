#include "CramionCore/water/WaterGround.h"

#include "CramionCore/jobs/JobSystem.h"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <shared_mutex>

namespace cramion::water {

namespace {
constexpr int kMask = GroundMap::kSize - 1;

std::shared_mutex g_ground_mutex;
GroundMap g_ground;
}  // namespace

void GroundMap::fill(Level& level, float cell, int x0, int x1, int z0, int z1, const Source& source) {
    if (x1 <= x0 || z1 <= z0) return;
    const auto rows = [&](std::size_t begin, std::size_t end) {
        for (std::size_t r = begin; r < end; ++r) {
            const int z = z0 + static_cast<int>(r);
            float* row = level.heights.data() + static_cast<std::size_t>(z & kMask) * kSize;
            for (int x = x0; x < x1; ++x) {
                float h = 0.0f;
                row[x & kMask] = source(static_cast<float>(x) * cell, static_cast<float>(z) * cell, h) ? h : kNone;
            }
        }
    };
    const std::size_t count = static_cast<std::size_t>(z1 - z0);
    if (static_cast<std::size_t>(x1 - x0) * count >= 8192) jobs::parallelFor(count, 8, rows);
    else rows(0, count);
    level.version = ++next_version_;
}

void GroundMap::update(const core::Vec3& center, std::uint64_t signature, const Source& source, int levels, int rows) {
    const bool changed = signature != signature_;
    signature_ = signature;
    for (int l = 0; l < kLevels; ++l) {
        Level& level = levels_[static_cast<std::size_t>(l)];
        const float cell = kCell[static_cast<std::size_t>(l)];
        if (l >= levels) {
            level.placed = false;
            continue;
        }
        // Al cambiar de sitio, de 4 en 4 celdas: no se rehace en cada paso.
        const int cx = static_cast<int>(std::floor(center.x / (cell * 4.0f) + 0.5f)) * 4 - kSize / 2;
        const int cz = static_cast<int>(std::floor(center.z / (cell * 4.0f) + 0.5f)) * 4 - kSize / 2;
        const int dx = cx - level.corner_x;
        const int dz = cz - level.corner_z;
        if (!level.placed || std::abs(dx) >= kSize || std::abs(dz) >= kSize) {
            level.heights.resize(static_cast<std::size_t>(kSize) * kSize);
            level.corner_x = cx;
            level.corner_z = cz;
            level.placed = true;
            level.stale_rows = 0;
            fill(level, cell, cx, cx + kSize, cz, cz + kSize, source);
            continue;
        }
        if (dx != 0 || dz != 0) {
            level.corner_x = cx;
            level.corner_z = cz;
            // Las columnas que entran y las filas que entran.
            if (dx > 0) fill(level, cell, cx + kSize - dx, cx + kSize, cz, cz + kSize, source);
            if (dx < 0) fill(level, cell, cx, cx - dx, cz, cz + kSize, source);
            if (dz > 0) fill(level, cell, cx, cx + kSize, cz + kSize - dz, cz + kSize, source);
            if (dz < 0) fill(level, cell, cx, cx + kSize, cz, cz - dz, source);
        }
        if (changed) level.stale_rows = kSize;
        if (level.stale_rows > 0) {
            // Por filas del anillo: da igual si la camara se mueve mientras tanto.
            const int now = std::min(level.stale_rows, std::max(rows, 1));
            for (int r = 0; r < now; ++r) {
                const int z = cz + ((kSize - level.stale_rows + r - cz) & kMask);
                fill(level, cell, cx, cx + kSize, z, z + 1, source);
            }
            level.stale_rows -= now;
        }
    }
}

void GroundMap::clear() {
    for (Level& level : levels_) level = Level{};
    signature_ = 0;
}

bool GroundMap::height(float x, float z, float& out) const {
    for (int l = 0; l < kLevels; ++l) {
        const Level& level = levels_[static_cast<std::size_t>(l)];
        if (!level.placed) continue;
        const float gx = x / kCell[static_cast<std::size_t>(l)];
        const float gz = z / kCell[static_cast<std::size_t>(l)];
        const int i = static_cast<int>(std::floor(gx));
        const int j = static_cast<int>(std::floor(gz));
        if (i < level.corner_x || j < level.corner_z || i > level.corner_x + kSize - 2 || j > level.corner_z + kSize - 2) continue;
        const auto at = [&](int a, int b) {
            return level.heights[static_cast<std::size_t>(b & kMask) * kSize + static_cast<std::size_t>(a & kMask)];
        };
        const float h00 = at(i, j);
        const float h10 = at(i + 1, j);
        const float h01 = at(i, j + 1);
        const float h11 = at(i + 1, j + 1);
        if (std::min(h00, std::min(h10, std::min(h01, h11))) < -9000.0f) return false;
        const float fx = gx - static_cast<float>(i);
        const float fz = gz - static_cast<float>(j);
        const float a = h00 + (h10 - h00) * fx;
        const float b = h01 + (h11 - h01) * fx;
        out = a + (b - a) * fz;
        return true;
    }
    return false;
}

void updateGround(const core::Vec3& center, std::uint64_t signature, const GroundMap::Source& source, int levels, int rows) {
    std::unique_lock lock(g_ground_mutex);
    g_ground.update(center, signature, source, levels, rows);
}

void clearGround() {
    std::unique_lock lock(g_ground_mutex);
    g_ground.clear();
}

const GroundMap& ground() { return g_ground; }

float depthAt(float x, float z, float level) {
    std::shared_lock lock(g_ground_mutex);
    // Media de alrededor, como el mapa suave de la GPU (1.5 m de desviacion).
    constexpr float e = 1.7f;
    constexpr std::array<core::Vec2, 5> kOffsets = {core::Vec2{0.0f, 0.0f}, core::Vec2{e, 0.0f}, core::Vec2{-e, 0.0f},
                                                    core::Vec2{0.0f, e}, core::Vec2{0.0f, -e}};
    constexpr std::array<float, 5> kWeights = {0.36f, 0.16f, 0.16f, 0.16f, 0.16f};
    float sum = 0.0f;
    float weight = 0.0f;
    for (std::size_t i = 0; i < kOffsets.size(); ++i) {
        float h = 0.0f;
        if (!g_ground.height(x + kOffsets[i].x, z + kOffsets[i].y, h)) continue;
        sum += std::clamp(level - h, -6.0f, 60.0f) * kWeights[i];
        weight += kWeights[i];
    }
    return weight > 0.0f ? sum / weight : kDeepWater;
}

}  // namespace cramion::water
