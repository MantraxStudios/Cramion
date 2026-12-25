#include "CramionCore/water/WaterShore.h"

#include "CramionCore/jobs/JobSystem.h"
#include "CramionCore/water/WaterGround.h"
#include "ShoreShared.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <mutex>

namespace cramion::water {

namespace shore {
namespace {
// De donde lee shoreTexel: el mapa por el que se pregunta en este hilo.
thread_local const ShoreMap* g_reading = nullptr;

vec4 shoreTexel(int layer, int x, int y) {
    const ShoreLevel& level = *g_reading->levels[static_cast<std::size_t>(layer / 2)];
    const std::vector<core::Vec4>& texels = (layer & 1) == 0 ? level.arrival : level.depth;
    const int i = std::clamp(x, 0, ShoreLevel::kSize - 1);
    const int j = std::clamp(y, 0, ShoreLevel::kSize - 1);
    const core::Vec4& t = texels[static_cast<std::size_t>(j) * ShoreLevel::kSize + static_cast<std::size_t>(i)];
    return {t.x, t.y, t.z, t.w};
}
}  // namespace
}  // namespace shore

namespace {

constexpr int kSize = ShoreLevel::kSize;
constexpr std::size_t kCells = static_cast<std::size_t>(kSize) * kSize;
static_assert(kSize == shore::kShoreCells && kSize == GroundMap::kSize, "el mapa de llegada va con el del suelo");
constexpr float kFar = 1.0e9f;
constexpr float kOpenDepth = 60.0f;     // m: sin suelo conocido, mar abierto
constexpr float kRockArea = 420.0f;     // m2: algo menor que asoma es una pena (la ola la rodea), no una orilla
constexpr float kFetchFrom = 20.0f;     // m de mar por delante con los que empieza a haber olas ...
constexpr float kFetchTo = 90.0f;       // ... y con los que estan enteras
constexpr float kInland = 45.0f;        // s tierra adentro que interesan (a 1 m/s)
// De cada mapa, sus 16 x 16 bloques: 1 = ahi hay orilla con olas (sin ninguno a la vista no se calcula ni se dibuja nada de ella).
// Van al final de ShoreLevel::texels, por filas.
constexpr int kBlocks = 16;
constexpr float kTorn = 2.5f;           // m sobre el agua: si el suelo conocido acaba mas arriba, falta suelo (no empieza el mar)

std::size_t at(int i, int j) { return static_cast<std::size_t>(j) * kSize + static_cast<std::size_t>(i); }

// Medio float (sin infinitos: aqui no hay nada mayor de 65504) y de vuelta.
std::uint16_t toHalf(float v) {
    const std::uint32_t bits = std::bit_cast<std::uint32_t>(std::clamp(v, -65504.0f, 65504.0f));
    const std::uint32_t sign = (bits >> 16) & 0x8000u;
    const std::uint32_t magnitude = bits & 0x7FFFFFFFu;
    if (magnitude < 0x38800000u) {  // menor de 2^-14: sin exponente
        return static_cast<std::uint16_t>(sign | static_cast<std::uint32_t>(std::lround(std::bit_cast<float>(magnitude) * 16777216.0f)));
    }
    return static_cast<std::uint16_t>(sign | ((magnitude - 0x38000000u + 0x1000u) >> 13));
}
float fromHalf(std::uint16_t h) {
    const float sign = (h & 0x8000u) != 0 ? -1.0f : 1.0f;
    const std::uint32_t magnitude = h & 0x7FFFu;
    if (magnitude < 0x0400u) return sign * static_cast<float>(magnitude) / 16777216.0f;
    return sign * std::bit_cast<float>((magnitude << 13) + 0x38000000u);
}

// Lo que lleva cada rayo de la orilla al mar: su punto de llegada, el mar abierto que tiene delante y la pendiente.
struct Ray {
    float x = 0.0f;
    float z = 0.0f;
    float open = 0.0f;
    float slope = 0.05f;
};
Ray blend(const Ray& a, float wa, const Ray& b, float wb) {
    const float s = 1.0f / std::max(wa + wb, 1e-12f);
    return {(a.x * wa + b.x * wb) * s, (a.z * wa + b.z * wb) * s, (a.open * wa + b.open * wb) * s, (a.slope * wa + b.slope * wb) * s};
}

class Builder {
public:
    Builder(const std::vector<float>& heights, core::Vec2 corner, float cell, float level, core::Vec2 wind, float height)
        : corner_(corner), cell_(cell), wind_(wind), height_(height), breaking_(std::clamp(0.9f * height, 0.25f, 2.0f)), depth_(kCells) {
        for (std::size_t c = 0; c < kCells; ++c) {
            depth_[c] = heights[c] < -9000.0f ? kOpenDepth : std::clamp(level - heights[c], -8.0f, kOpenDepth);
        }
        findTorn(heights, level);
        // Las celdas del terreno no se notan: la ola siente el fondo de alrededor (dos metros).
        for (int pass = 0; pass < (cell < 4.0f ? 2 : 1); ++pass) smooth(depth_);
        removeRocks();
    }

    void run() {
        time_.assign(kCells, kFar);
        ray_.assign(kCells, Ray{});
        fixed_.assign(kCells, 0);
        startAtTheShore();
        if (shore_cells_ == 0) return;
        for (int turn = 0; turn < 3; ++turn) {
            for (int order = 0; order < 4; ++order) sweep(order);
        }
    }

    ShoreLevel take(const core::Vec3& origin) {
        ShoreLevel out;
        out.cell = cell_;
        out.corner = core::Vec2{corner_.x - origin.x, corner_.y - origin.z};
        out.arrival.resize(kCells);
        out.depth.resize(kCells);
        out.texels.resize(kCells * 8 + static_cast<std::size_t>(kBlocks) * kBlocks);
        std::vector<float> time(kCells);
        std::vector<float> foot_x(kCells);
        std::vector<float> foot_z(kCells);
        std::vector<float> slope(kCells);
        std::vector<float> open(kCells);
        std::vector<float> weight(kCells);
        for (std::size_t c = 0; c < kCells; ++c) {
            const bool reached = time_[c] < kFar * 0.5f;
            const bool land = !wet(c);
            weight[c] = reached ? 1.0f : 0.0f;
            time[c] = reached ? (land ? -time_[c] : time_[c]) : 0.0f;
            foot_x[c] = reached ? ray_[c].x - origin.x : 0.0f;
            foot_z[c] = reached ? ray_[c].z - origin.z : 0.0f;
            slope[c] = ray_[c].slope;
            open[c] = reached ? ray_[c].open : 0.0f;
            if (reached && land) open[c] *= std::clamp((kInland - time_[c]) / 10.0f, 0.0f, 1.0f);
        }
        for (int pass = 0; pass < 2; ++pass) {
            smooth(time, weight);
            smooth(foot_x, weight);
            smooth(foot_z, weight);
        }
        // En lo hondo las olas son largas y no se quiebran donde se juntan las que van a dos orillas distintas.
        std::vector<float> long_waves(kCells);
        for (std::size_t c = 0; c < kCells; ++c) long_waves[c] = std::clamp((depth_[c] - 0.4f) * 0.7f, 0.0f, 1.0f);
        for (int pass = 0; pass < (cell_ < 4.0f ? 6 : 2); ++pass) {
            for (std::vector<float>* v : {&time, &foot_x, &foot_z}) {
                std::vector<float> even = *v;
                smooth(even, weight);
                for (std::size_t c = 0; c < kCells; ++c) (*v)[c] += (even[c] - (*v)[c]) * long_waves[c];
            }
        }
        for (int pass = 0; pass < 3; ++pass) {
            smooth(slope, weight);
            smooth(open);
        }
        for (int j = 0; j < kSize; ++j) {
            for (int i = 0; i < kSize; ++i) {
                const std::size_t c = at(i, j);
                float shallowest = kOpenDepth;
                float widest = 0.0f;
                for (int b = std::max(j - 1, 0); b <= std::min(j + 1, kSize - 1); ++b) {
                    for (int a = std::max(i - 1, 0); a <= std::min(i + 1, kSize - 1); ++a) {
                        shallowest = std::min(shallowest, depth_[at(a, b)]);
                        widest = std::max(widest, open[at(a, b)]);
                    }
                }
                const float x = out.corner.x + static_cast<float>(i) * cell_;
                const float z = out.corner.y + static_cast<float>(j) * cell_;
                const float a[4] = {time[c], weight[c] > 0.0f ? foot_x[c] - x : 0.0f, weight[c] > 0.0f ? foot_z[c] - z : 0.0f, slope[c]};
                const float d[4] = {depth_[c], open[c], shallowest, widest < 0.004f ? 0.0f : widest};
                std::uint16_t* first = out.texels.data() + c * 4;
                std::uint16_t* second = first + kCells * 4;
                for (int k = 0; k < 4; ++k) {
                    first[k] = toHalf(a[k]);
                    second[k] = toHalf(d[k]);
                }
                out.arrival[c] = core::Vec4{fromHalf(first[0]), fromHalf(first[1]), fromHalf(first[2]), fromHalf(first[3])};
                out.depth[c] = core::Vec4{fromHalf(second[0]), fromHalf(second[1]), fromHalf(second[2]), fromHalf(second[3])};
                if (widest < 0.004f) continue;
                out.waves = true;
                // (mas hondo no llegan a levantarse, y mas arriba no llegan)
                if (shallowest > shore::kShoreFar * height_ || depth_[c] < -2.6f * height_ - 1.0f) continue;
                constexpr int kIn = kSize / kBlocks;
                out.texels[kCells * 8 + static_cast<std::size_t>((j / kIn) * kBlocks + i / kIn)] = 1;
            }
        }
        return out;
    }

private:
    bool wet(std::size_t c) const { return depth_[c] > 0.0f; }

    // Donde se acaba el suelo cargado muy por encima del agua (un valle, lejos de la costa) no hay ninguna orilla.
    void findTorn(const std::vector<float>& heights, float level) {
        torn_.assign(kCells, 0);
        constexpr int kAround = 3;  // (lo que lo corren las medias de alrededor)
        for (int j = 0; j < kSize; ++j) {
            for (int i = 0; i < kSize; ++i) {
                const float h = heights[at(i, j)];
                if (h < -9000.0f || h - level < kTorn) continue;
                const auto missing = [&](int a, int b) { return a >= 0 && b >= 0 && a < kSize && b < kSize && heights[at(a, b)] < -9000.0f; };
                if (!missing(i - 1, j) && !missing(i + 1, j) && !missing(i, j - 1) && !missing(i, j + 1)) continue;
                for (int b = std::max(j - kAround, 0); b <= std::min(j + kAround, kSize - 1); ++b) {
                    for (int a = std::max(i - kAround, 0); a <= std::min(i + kAround, kSize - 1); ++a) torn_[at(a, b)] = 1;
                }
            }
        }
    }

    // Media de 3 x 3 (1 2 1), solo entre las que tienen `weight`.
    static void smooth(std::vector<float>& v, const std::vector<float>& weight = {}) {
        std::vector<float> across(kCells);
        const auto w = [&](std::size_t c) { return weight.empty() ? 1.0f : weight[c]; };
        for (int turn = 0; turn < 2; ++turn) {
            for (int j = 0; j < kSize; ++j) {
                for (int i = 0; i < kSize; ++i) {
                    const std::size_t c = at(i, j);
                    const std::size_t a = turn == 0 ? at(std::max(i - 1, 0), j) : at(i, std::max(j - 1, 0));
                    const std::size_t b = turn == 0 ? at(std::min(i + 1, kSize - 1), j) : at(i, std::min(j + 1, kSize - 1));
                    const float sum = 2.0f * w(c) + w(a) + w(b);
                    across[c] = w(c) > 0.0f ? (2.0f * v[c] * w(c) + v[a] * w(a) + v[b] * w(b)) / sum : v[c];
                }
            }
            v.swap(across);
        }
    }

    // Lo que asoma y es pequeno no es una orilla: las olas pasan por alrededor (chocan con ello en las ondas,
    // water_ripples.comp). En su sitio, el fondo que lo rodea.
    void removeRocks() {
        std::vector<std::uint8_t> seen(kCells, 0);
        std::vector<int> cells;
        const std::size_t limit = static_cast<std::size_t>(std::max(kRockArea / (cell_ * cell_), 2.0f));
        for (int j = 0; j < kSize; ++j) {
            for (int i = 0; i < kSize; ++i) {
                if (seen[at(i, j)] || wet(at(i, j))) continue;
                cells.clear();
                cells.push_back(j * kSize + i);
                seen[at(i, j)] = 1;
                bool border = false;
                for (std::size_t k = 0; k < cells.size(); ++k) {
                    const int x = cells[k] % kSize;
                    const int z = cells[k] / kSize;
                    border = border || x == 0 || z == 0 || x == kSize - 1 || z == kSize - 1;
                    const auto visit = [&](int a, int b) {
                        if (a < 0 || b < 0 || a >= kSize || b >= kSize || seen[at(a, b)] || wet(at(a, b))) return;
                        seen[at(a, b)] = 1;
                        cells.push_back(b * kSize + a);
                    };
                    visit(x - 1, z);
                    visit(x + 1, z);
                    visit(x, z - 1);
                    visit(x, z + 1);
                }
                if (border || cells.size() > limit) continue;
                // El fondo a tres celdas de ella.
                int x0 = kSize, x1 = 0, z0 = kSize, z1 = 0;
                for (const int c : cells) {
                    x0 = std::min(x0, c % kSize), x1 = std::max(x1, c % kSize);
                    z0 = std::min(z0, c / kSize), z1 = std::max(z1, c / kSize);
                }
                float sum = 0.0f;
                int count = 0;
                const auto around = [&](int margin, const auto& each) {
                    for (int z = std::max(z0 - margin, 0); z <= std::min(z1 + margin, kSize - 1); ++z) {
                        for (int x = std::max(x0 - margin, 0); x <= std::min(x1 + margin, kSize - 1); ++x) each(x, z);
                    }
                };
                around(3, [&](int x, int z) {
                    if (x > x0 - 3 && x < x1 + 3 && z > z0 - 3 && z < z1 + 3) return;
                    if (!wet(at(x, z))) return;
                    sum += depth_[at(x, z)];
                    ++count;
                });
                const float bottom = count > 0 ? sum / static_cast<float>(count) : 0.3f;
                for (const int c : cells) depth_[static_cast<std::size_t>(c)] = std::max(bottom, 0.05f);
                around(2, [&](int x, int z) {
                    float& d = depth_[at(x, z)];
                    if (d > 0.0f) d = std::max(d, 0.8f * bottom);
                });
            }
        }
    }

    float depthAt(float gx, float gz) const {
        gx = std::clamp(gx, 0.0f, static_cast<float>(kSize) - 1.001f);
        gz = std::clamp(gz, 0.0f, static_cast<float>(kSize) - 1.001f);
        const int i = static_cast<int>(gx);
        const int j = static_cast<int>(gz);
        const float u = gx - static_cast<float>(i);
        const float v = gz - static_cast<float>(j);
        const float a = depth_[at(i, j)] + (depth_[at(i + 1, j)] - depth_[at(i, j)]) * u;
        const float b = depth_[at(i, j + 1)] + (depth_[at(i + 1, j + 1)] - depth_[at(i, j + 1)]) * u;
        return a + (b - a) * v;
    }
    // Hacia donde baja el fondo (unidad), a la escala de dos celdas.
    core::Vec2 seaward(float gx, float gz) const {
        const float x = depthAt(gx + 1.5f, gz) - depthAt(gx - 1.5f, gz);
        const float z = depthAt(gx, gz + 1.5f) - depthAt(gx, gz - 1.5f);
        const float s = std::sqrt(x * x + z * z);
        return s > 1e-6f ? core::Vec2{x / s, z / s} : core::Vec2{0.0f, 0.0f};
    }

    // La playa en un punto de la orilla (en celdas): su pendiente hasta donde rompen las olas y el mar abierto que ve.
    Ray beach(float gx, float gz) const {
        Ray r;
        r.x = corner_.x + gx * cell_;
        r.z = corner_.y + gz * cell_;
        const core::Vec2 out = seaward(gx, gz);
        float x = gx;
        float z = gz;
        float walked = 0.0f;
        float deep = 0.0f;
        const float farthest = 90.0f / cell_;
        core::Vec2 way = out;
        while (walked < farthest) {
            x += way.x * 0.75f;
            z += way.y * 0.75f;
            walked += 0.75f;
            if (x < 0.0f || z < 0.0f || x > static_cast<float>(kSize - 1) || z > static_cast<float>(kSize - 1)) break;
            deep = depthAt(x, z);
            if (deep >= breaking_) break;
            const core::Vec2 next = seaward(x, z);
            way = core::Vec2{way.x * 0.7f + next.x * 0.3f, way.y * 0.7f + next.y * 0.3f};
            const float s = std::sqrt(way.x * way.x + way.y * way.y);
            if (s < 0.2f) break;
            way = core::Vec2{way.x / s, way.y / s};
        }
        r.slope = std::clamp(std::max(deep, 0.0f) / std::max(walked * cell_, 0.1f), 0.01f, 0.7f);

        // Mar por delante en un abanico: cuenta mas de frente a la playa y de donde viene el oleaje.
        constexpr int kSides = 5;
        float seen = 0.0f;
        float all = 0.0f;
        for (int s = -kSides; s <= kSides; ++s) {
            const float turn = 0.26f * static_cast<float>(s);
            const float c = std::cos(turn);
            const float n = std::sin(turn);
            const core::Vec2 d{out.x * c - out.y * n, out.x * n + out.y * c};
            const float from = std::max(-(d.x * wind_.x + d.y * wind_.y), 0.0f);  // el oleaje llega de ahi
            const float reach = fetch(gx, gz, d);
            seen += c * (0.6f + 0.4f * from) * shore::smoothstep(kFetchFrom, kFetchTo, reach);  // (el fondo las dobla hacia todas las costas)
            all += c * (0.6f + 0.4f * c);
        }
        r.open = std::clamp(1.15f * seen / all, 0.0f, 1.0f);
        return r;
    }
    float fetch(float gx, float gz, core::Vec2 d) const {
        const float step = cell_ < 4.0f ? 1.5f : 0.75f;
        for (float walked = 1.5f; walked * cell_ < kFetchTo; walked += step) {
            const int i = static_cast<int>(std::lround(gx + d.x * walked));
            const int j = static_cast<int>(std::lround(gz + d.y * walked));
            if (i < 0 || j < 0 || i >= kSize || j >= kSize) break;
            if (!wet(at(i, j))) return walked * cell_;
        }
        return kFetchTo;
    }

    // Las celdas pegadas a la linea del agua: el punto exacto de la orilla y lo que se tarda hasta el.
    void startAtTheShore() {
        for (int j = 0; j < kSize; ++j) {
            for (int i = 0; i < kSize; ++i) {
                const std::size_t c = at(i, j);
                if (torn_[c]) continue;
                const bool here = wet(c);
                float x = kFar;
                float z = kFar;
                const auto look = [&](int a, int b, float sign, float& to) {
                    if (a < 0 || b < 0 || a >= kSize || b >= kSize || wet(at(a, b)) == here) return;
                    const float d = std::abs(depth_[c]);
                    const float t = d / std::max(d + std::abs(depth_[at(a, b)]), 1e-6f);  // en celdas
                    if (t < std::abs(to)) to = sign * std::max(t, 1e-4f);
                };
                look(i - 1, j, -1.0f, x);
                look(i + 1, j, 1.0f, x);
                look(i, j - 1, -1.0f, z);
                look(i, j + 1, 1.0f, z);
                if (x == kFar && z == kFar) continue;
                float dx = x;
                float dz = z;
                if (x == kFar) {
                    dx = 0.0f;
                } else if (z == kFar) {
                    dz = 0.0f;
                } else {
                    // El punto mas cercano de la recta que pasa por los dos cruces.
                    const float s = x * x + z * z;
                    dx = x * z * z / s;
                    dz = z * x * x / s;
                }
                const float away = std::sqrt(dx * dx + dz * dz) * cell_;
                time_[c] = away / shore::shoreSpeed(here ? depth_[c] * 0.4f : 0.0f);
                ray_[c] = beach(static_cast<float>(i) + dx, static_cast<float>(j) + dz);
                fixed_[c] = 1;
                ++shore_cells_;
            }
        }
    }

    // La ecuacion de la llegada (|grad T| = 1 / velocidad), barriendo la rejilla en las cuatro diagonales. Mar y tierra
    // no se mezclan: cada uno se cuenta desde la orilla.
    void sweep(int order) {
        const bool left = (order & 1) != 0;
        const bool up = (order & 2) != 0;
        for (int b = 0; b < kSize; ++b) {
            const int j = up ? kSize - 1 - b : b;
            for (int a = 0; a < kSize; ++a) {
                const int i = left ? kSize - 1 - a : a;
                const std::size_t c = at(i, j);
                if (fixed_[c]) continue;
                const bool here = wet(c);
                std::size_t px = c;
                std::size_t pz = c;
                float tx = kFar;
                float tz = kFar;
                const auto look = [&](int x, int z, float& t, std::size_t& from) {
                    if (x < 0 || z < 0 || x >= kSize || z >= kSize) return;
                    const std::size_t n = at(x, z);
                    if (wet(n) != here || time_[n] >= t) return;
                    t = time_[n];
                    from = n;
                };
                look(i - 1, j, tx, px);
                look(i + 1, j, tx, px);
                look(i, j - 1, tz, pz);
                look(i, j + 1, tz, pz);
                if (tx >= kFar && tz >= kFar) continue;
                const float f = cell_ / shore::shoreSpeed(here ? depth_[c] : 0.0f);
                float t = 0.0f;
                float wx = 0.0f;
                float wz = 0.0f;
                if (std::abs(tx - tz) >= f) {
                    t = std::min(tx, tz) + f;
                    (tx < tz ? wx : wz) = 1.0f;
                } else {
                    t = 0.5f * (tx + tz + std::sqrt(std::max(2.0f * f * f - (tx - tz) * (tx - tz), 0.0f)));
                    wx = t - tx;
                    wz = t - tz;
                }
                if (t >= time_[c] - 1e-5f || (!here && t > kInland + 10.0f)) continue;
                time_[c] = t;
                ray_[c] = blend(ray_[px], wx, ray_[pz], wz);
            }
        }
    }

    core::Vec2 corner_;
    float cell_ = 2.0f;
    core::Vec2 wind_;
    float height_ = 0.0f;
    float breaking_ = 0.5f;
    std::vector<float> depth_;
    std::vector<std::uint8_t> torn_;
    std::vector<float> time_;
    std::vector<Ray> ray_;
    std::vector<std::uint8_t> fixed_;
    int shore_cells_ = 0;
};

// --- El que usa el agua ---
struct Shared {
    std::mutex mutex;
    std::shared_ptr<const ShoreMap> map;
    std::uint64_t next_version = 0;
};
Shared& shared() {
    static Shared s;
    return s;
}
// Solo el hilo que llama a updateShore.
struct Asked {
    std::array<std::uint64_t, ShoreMap::kLevels> ground{};
    core::Vec3 origin{};
    core::Vec2 wind{};
    float height = 0.0f;
};
struct Tracker {
    Asked asked;  // con lo que se hizo (o se esta haciendo) el mapa
    bool any = false;
    jobs::JobHandle job;
    std::chrono::steady_clock::time_point last{};
    std::uint64_t turn = 0;  // clearShore deja sin valor lo que este a medias
};
Tracker& tracker() {
    static Tracker t;
    return t;
}
std::atomic<std::uint64_t>& turnNow() {
    static std::atomic<std::uint64_t> turn{0};
    return turn;
}

struct Snapshot {
    std::vector<float> heights;
    core::Vec2 corner{};
    float cell = 2.0f;
    int level = 0;
};
Snapshot copyGround(const GroundMap::Level& ground, int level) {
    Snapshot s;
    s.level = level;
    s.cell = GroundMap::kCell[static_cast<std::size_t>(level + 1)];
    s.corner = core::Vec2{static_cast<float>(ground.corner_x) * s.cell, static_cast<float>(ground.corner_z) * s.cell};
    s.heights.resize(kCells);
    constexpr int kMask = GroundMap::kSize - 1;
    for (int j = 0; j < kSize; ++j) {
        const float* row = ground.heights.data() + static_cast<std::size_t>((ground.corner_z + j) & kMask) * kSize;
        float* to = s.heights.data() + static_cast<std::size_t>(j) * kSize;
        for (int i = 0; i < kSize; ++i) to[i] = row[static_cast<std::size_t>((ground.corner_x + i) & kMask)];
    }
    return s;
}

shore::ShoreSea seaAt(const ShoreSea& sea, float time, float lip) {
    shore::ShoreSea s;
    s.time = time;
    s.period = std::max(sea.period, 0.5f);
    s.height = sea.height;
    s.variety = sea.variety;
    s.power = sea.power;
    s.lip = lip;
    s.grain = 0.0f;
    s.wind = shore::vec2(sea.wind.x, sea.wind.y);
    return s;
}
bool siteAt(const ShoreMap& map, core::Vec2 p, shore::ShoreSite& site) {
    std::array<shore::vec4, ShoreMap::kLevels> windows;
    for (std::size_t l = 0; l < windows.size(); ++l) {
        if (map.levels[l] == nullptr) continue;
        const ShoreLevel& level = *map.levels[l];
        windows[l] = shore::vec4(level.corner.x, level.corner.y, level.cell, level.waves ? 1.0f : 0.0f);
    }
    shore::g_reading = &map;
    site = shore::shoreSite(windows[0], windows[1], shore::vec2(p.x, p.y));
    shore::g_reading = nullptr;
    return site.open > 0.0f;
}

}  // namespace

ShoreLevel buildShoreLevel(const std::vector<float>& heights, core::Vec2 corner, float cell, const core::Vec3& origin,
                           core::Vec2 wind, float height) {
    if (heights.size() != kCells) return {};
    Builder builder(heights, corner, cell, origin.y, wind, height);
    builder.run();
    return builder.take(origin);
}

void updateShore(const core::Vec3& origin, const ShoreSea& sea, bool wait) {
    if (sea.height <= 0.0f) {
        clearShore();
        return;
    }
    Tracker& t = tracker();
    if (t.job != nullptr && !t.job->done()) {
        if (!wait) return;
        jobs::wait(t.job);
    }
    t.job = nullptr;
    const GroundMap& ground = water::ground();
    Asked now;
    now.origin = origin;
    now.wind = sea.wind;
    now.height = sea.height;
    bool settled = true;
    for (int l = 0; l < ShoreMap::kLevels; ++l) {
        const GroundMap::Level& level = ground.level(l + 1);
        now.ground[static_cast<std::size_t>(l)] = level.placed ? level.version : 0;
        settled = settled && level.stale_rows == 0;
    }
    const auto differs = [](float a, float b, float by) { return std::abs(a - b) > by; };
    const bool sea_changed = !t.any || differs(now.origin.x, t.asked.origin.x, 0.01f) || differs(now.origin.y, t.asked.origin.y, 0.01f) ||
                             differs(now.origin.z, t.asked.origin.z, 0.01f) || differs(now.wind.x, t.asked.wind.x, 0.02f) ||
                             differs(now.wind.y, t.asked.wind.y, 0.02f) || differs(now.height, t.asked.height, 0.05f * t.asked.height);
    std::vector<Snapshot> todo;
    for (int l = 0; l < ShoreMap::kLevels; ++l) {
        const std::size_t i = static_cast<std::size_t>(l);
        if (now.ground[i] != 0 && (sea_changed || now.ground[i] != t.asked.ground[i])) todo.push_back(Snapshot{{}, {}, 0.0f, l});
    }
    if (todo.empty()) return;
    // El suelo se rehace por filas: se espera a que acabe (como mucho un segundo) y no mas de tres veces por segundo.
    const auto clock = std::chrono::steady_clock::now();
    const double since = std::chrono::duration<double>(clock - t.last).count();
    if (!wait && t.any && since < (settled ? 0.3 : 1.0)) return;
    for (Snapshot& s : todo) s = copyGround(ground.level(s.level + 1), s.level);
    t.asked = now;
    t.any = true;
    t.last = clock;
    const std::uint64_t turn = turnNow().load();
    auto work = [todo = std::move(todo), now, turn] {
        std::array<std::shared_ptr<ShoreLevel>, ShoreMap::kLevels> made;
        for (const Snapshot& s : todo) {
            made[static_cast<std::size_t>(s.level)] =
                std::make_shared<ShoreLevel>(buildShoreLevel(s.heights, s.corner, s.cell, now.origin, now.wind, now.height));
        }
        Shared& out = shared();
        const std::lock_guard lock(out.mutex);
        if (turn != turnNow().load()) return;
        auto map = std::make_shared<ShoreMap>();
        if (out.map != nullptr) *map = *out.map;
        map->origin = now.origin;
        for (std::size_t l = 0; l < made.size(); ++l) {
            if (made[l] == nullptr) continue;
            made[l]->version = ++out.next_version;
            map->levels[l] = std::move(made[l]);
        }
        out.map = std::move(map);
    };
    if (wait) {
        work();
    } else {
        t.job = jobs::schedule(std::move(work), nullptr, jobs::Priority::Normal, "agua: olas de orilla");
    }
}

void clearShore() {
    Tracker& t = tracker();
    if (!t.any) return;
    t.any = false;
    Shared& s = shared();
    const std::lock_guard lock(s.mutex);
    turnNow().fetch_add(1);
    s.map = nullptr;
}

std::shared_ptr<const ShoreMap> shoreMap() {
    Shared& s = shared();
    const std::lock_guard lock(s.mutex);
    return s.map;
}

float shoreHeight(const ShoreMap& map, const ShoreSea& sea, core::Vec2 p, float time) {
    shore::ShoreSite site;
    if (sea.height <= 0.0f || !siteAt(map, p, site)) return 0.0f;
    return shore::shoreLevel(seaAt(sea, time, 0.0f), site);
}

core::Vec3 shoreDisplacement(const ShoreMap& map, const ShoreSea& sea, core::Vec2 p, float time) {
    shore::ShoreSite site;
    if (sea.height <= 0.0f || !siteAt(map, p, site)) return {};
    const shore::ShoreWave w = shore::shoreWave(seaAt(sea, time, 1.0f), site);
    return core::Vec3{site.toward.x * w.push, w.height, site.toward.y * w.push};
}

}  // namespace cramion::water
