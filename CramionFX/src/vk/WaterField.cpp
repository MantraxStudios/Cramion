#include "CramionFX/vk/VulkanCompat.h"
#include "CramionFX/vk/WaterField.h"

#include "CramionFX/vk/TextureFiltering.h"
#include "CramionFX/vk/VulkanDevice.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <future>
#include <numeric>
#include <vector>

namespace cramion::gfx {

namespace {

using Stage = vk::PipelineStageFlagBits2;
using Access = vk::AccessFlagBits2;

constexpr std::array<float, WaterField::kMapLayers> kWindowSize = {32.0f, 256.0f, 2048.0f};  // m
constexpr std::array<float, WaterField::kRippleLevels> kRippleCell = {0.05f, 0.2f, 0.8f};    // m
constexpr std::uint32_t kFarRipples = 2;  // la de las estelas vistas de lejos
constexpr std::uint32_t kRippleMips = 4;
constexpr std::uint32_t kMaxHulls = 24;
constexpr std::uint32_t kMaxSources = 64;
constexpr float kMapAbove = 60.0f;  // m por encima del nivel del agua que se miran
constexpr float kMapBelow = 40.0f;  // y por debajo
constexpr float kRippleStep = 1.0f / 60.0f;
// Desde que altura de ola (m) y hasta que distancia del agua se calcula el choque con lo solido.
constexpr float kWavesFrom = 0.03f;
constexpr float kWavesReach = 60.0f;
// La camara a menos de esto de la superficie: el agua puede cruzar el cristal.
constexpr float kLensRange = 0.35f;
constexpr std::uint32_t kFoamSize = 512;
constexpr std::uint32_t kGroundCells = kWaterGroundSize * kWaterGroundSize;
constexpr std::array<float, kWaterShoreLevels> kWashCell = {0.3f, 1.2f};  // m

// Igual que water_field.glsl.
struct GpuRippleSource {
    core::Vec4 center{};
    core::Vec4 shape{};
    core::Vec4 amount{};
    core::Vec4 wake{};
};
struct GpuWaterField {
    std::int32_t ground_corner[kWaterGroundLevels][4]{};
    core::Vec4 counts{};
    core::Vec4 hulls[kMaxHulls * 2]{};
    GpuRippleSource sources[kMaxSources]{};
};

struct GpuMapsPush {
    std::uint32_t mode = 0;
    std::uint32_t layer = 0;
    std::int32_t step = 0;
    std::uint32_t read_layer = 0;
    core::Vec4 window{};
    core::Vec4 plane{};
};

struct GpuRipplesPush {
    std::uint32_t mode = 0;
    std::uint32_t level = 0;
    std::uint32_t read_layer = 0;
    std::uint32_t write_layer = 0;
    std::int32_t shift[2] = {0, 0};
    float cell = 0.05f;
    float dt = kRippleStep;
    float corner[2] = {0.0f, 0.0f};
    float bed_corner[2] = {0.0f, 0.0f};
    float bed_scale = 0.0f;
    float bed_layer = 0.0f;
    float damping = 0.3f;
    float limit = 0.12f;
    std::int32_t radius = 6;
    float part_from = 0.0f;
    float part_to = 1.0f;
};

struct GpuWashPush {
    float corner[2] = {0.0f, 0.0f};
    float cell = 0.3f;
    std::int32_t level = 0;
};

vk::ImageMemoryBarrier2 layoutBarrier(vk::Image image, vk::ImageLayout from, vk::ImageLayout to, vk::PipelineStageFlags2 src_stage,
                                      vk::AccessFlags2 src_access, vk::PipelineStageFlags2 dst_stage, vk::AccessFlags2 dst_access,
                                      std::uint32_t mip, std::uint32_t mips, std::uint32_t layer, std::uint32_t layers) {
    vk::ImageMemoryBarrier2 b{};
    b.srcStageMask = src_stage;
    b.srcAccessMask = src_access;
    b.dstStageMask = dst_stage;
    b.dstAccessMask = dst_access;
    b.oldLayout = from;
    b.newLayout = to;
    b.image = image;
    b.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, mip, mips, layer, layers};
    return b;
}

void submitBarriers(const vk::raii::CommandBuffer& cmd, const std::vector<vk::ImageMemoryBarrier2>& images) {
    vk::DependencyInfo dependency{};
    dependency.setImageMemoryBarriers(images);
    compat::pipelineBarrier(cmd, dependency);
}

void computeBarrier(const vk::raii::CommandBuffer& cmd) {
    vk::MemoryBarrier2 memory{};
    memory.srcStageMask = Stage::eComputeShader;
    memory.srcAccessMask = Access::eShaderStorageWrite;
    memory.dstStageMask = Stage::eComputeShader;
    memory.dstAccessMask = Access::eShaderStorageRead | Access::eShaderStorageWrite;
    vk::DependencyInfo dependency{};
    dependency.setMemoryBarriers(memory);
    compat::pipelineBarrier(cmd, dependency);
}

// --- Textura de espuma ---
// Encaje (foamLace), burbujas sueltas (celdas pequenas), causticas (foamCaustics) y un ruido
// suave. Los valores del encaje se reparten por igual (cada uno, su puesto entre
// todos): con el umbral 1 - d se ve la fraccion d.
std::uint32_t foamHash(std::uint32_t x, std::uint32_t y, std::uint32_t seed) {
    std::uint32_t v = (x * 0x8DA6B343u) ^ (y * 0xD8163841u) ^ (seed * 0xCB1AB31Fu);
    v = v * 747796405u + 2891336453u;
    v = ((v >> ((v >> 28u) + 4u)) ^ v) * 277803737u;
    return (v >> 22u) ^ v;
}
float foamRandom(int x, int y, int seed) {
    return static_cast<float>(foamHash(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y), static_cast<std::uint32_t>(seed))) /
           4294967296.0f;
}
float foamNoise(float u, float v, int n, int seed) {
    const float x = u * static_cast<float>(n);
    const float y = v * static_cast<float>(n);
    const int i = static_cast<int>(std::floor(x));
    const int j = static_cast<int>(std::floor(y));
    float f = x - static_cast<float>(i);
    float g = y - static_cast<float>(j);
    f = f * f * f * (f * (f * 6.0f - 15.0f) + 10.0f);
    g = g * g * g * (g * (g * 6.0f - 15.0f) + 10.0f);
    const auto at = [&](int p, int q) { return foamRandom((i + p) % n, (j + q) % n, seed); };
    return (at(0, 0) * (1.0f - f) + at(1, 0) * f) * (1.0f - g) + (at(0, 1) * (1.0f - f) + at(1, 1) * f) * g;
}
float foamFbm(float u, float v, int n, int seed, int octaves) {
    float sum = 0.0f;
    float a = 0.5f;
    for (int k = 0; k < octaves; ++k) {
        sum += a * (foamNoise(u, v, n << k, seed + k) - 0.5f);
        a *= 0.5f;
    }
    return sum;
}
// Distancia (en radios) a los dos centros mas cercanos.
void foamCells(float u, float v, int n, int seed, float& first, float& second) {
    const float x = u * static_cast<float>(n);
    const float y = v * static_cast<float>(n);
    const int i = static_cast<int>(std::floor(x));
    const int j = static_cast<int>(std::floor(y));
    first = 9.0f;
    second = 9.0f;
    for (int q = -1; q <= 1; ++q) {
        for (int p = -1; p <= 1; ++p) {
            const int a = (i + p + n) % n;
            const int b = (j + q + n) % n;
            const float cx = static_cast<float>(i + p) + 0.5f + 0.9f * (foamRandom(a, b, seed) - 0.5f);
            const float cy = static_cast<float>(j + q) + 0.5f + 0.9f * (foamRandom(a, b, seed + 7) - 0.5f);
            const float r = 0.62f + 0.75f * std::pow(foamRandom(a, b, seed + 13), 1.6f);
            const float d = std::sqrt((x - cx) * (x - cx) + (y - cy) * (y - cy)) / r;
            if (d < first) {
                second = first;
                first = d;
            } else if (d < second) {
                second = d;
            }
        }
    }
}
// --- Lo que arrastra y desvia un agua ondulada ---
// Pendiente de un relieve de `waves` ondas que se repite en la textura (media cuadratica = 1).
struct FoamSlope {
    int size = 0;
    std::vector<float> x;
    std::vector<float> y;
};
FoamSlope foamSlope(int size, int waves, int seed, float lowest, float highest, float falloff) {
    constexpr float kTurn = 6.28318531f;
    const std::size_t n = static_cast<std::size_t>(size);
    FoamSlope out{size, std::vector<float>(n * n, 0.0f), std::vector<float>(n * n, 0.0f)};
    std::vector<float> sines(n);
    std::vector<float> cosines(n);
    for (int w = 0; w < waves; ++w) {
        // Cuantas vueltas da en la textura (enteras, para que case) y hacia donde.
        const float k = lowest * std::pow(highest / lowest, foamRandom(w, 0, seed));
        const float angle = kTurn * foamRandom(w, 1, seed);
        int kx = static_cast<int>(std::lround(k * std::cos(angle)));
        const int ky = static_cast<int>(std::lround(k * std::sin(angle)));
        if (kx == 0 && ky == 0) kx = 1;
        const float phase = kTurn * foamRandom(w, 2, seed);
        const float amount = std::pow(std::sqrt(static_cast<float>(kx * kx + ky * ky)), -falloff);
        const float step = kTurn / static_cast<float>(size);
        for (int i = 0; i < size; ++i) {
            const float a = static_cast<float>(kx * i % size) * step + phase;
            sines[static_cast<std::size_t>(i)] = std::sin(a) * amount;
            cosines[static_cast<std::size_t>(i)] = std::cos(a) * amount;
        }
        for (int j = 0; j < size; ++j) {
            const float b = static_cast<float>(ky * j % size) * step;
            const float cb = std::cos(b);
            const float sb = std::sin(b);
            float* row_x = out.x.data() + static_cast<std::size_t>(j) * n;
            float* row_y = out.y.data() + static_cast<std::size_t>(j) * n;
            for (std::size_t i = 0; i < n; ++i) {
                const float s = -(sines[i] * cb + cosines[i] * sb);
                row_x[i] += s * static_cast<float>(kx);
                row_y[i] += s * static_cast<float>(ky);
            }
        }
    }
    double sum = 0.0;
    for (std::size_t i = 0; i < n * n; ++i) sum += static_cast<double>(out.x[i] * out.x[i] + out.y[i] * out.y[i]);
    const float scale = 1.0f / std::sqrt(std::max(static_cast<float>(sum / static_cast<double>(n * n)), 1e-12f));
    for (std::size_t i = 0; i < n * n; ++i) {
        out.x[i] *= scale;
        out.y[i] *= scale;
    }
    return out;
}
// Las cuatro celdas de alrededor de (u, v) (0..1, se repite) y su peso.
struct FoamCorner {
    std::size_t at[4];
    float weight[4];
    FoamCorner(float u, float v, int size) {
        const float x = u * static_cast<float>(size) - 0.5f;
        const float y = v * static_cast<float>(size) - 0.5f;
        const float fx = std::floor(x);
        const float fy = std::floor(y);
        const auto wrap = [&](int a) { return static_cast<std::size_t>(((a % size) + size) % size); };
        const std::size_t x0 = wrap(static_cast<int>(fx));
        const std::size_t y0 = wrap(static_cast<int>(fy)) * static_cast<std::size_t>(size);
        const std::size_t x1 = wrap(static_cast<int>(fx) + 1);
        const std::size_t y1 = wrap(static_cast<int>(fy) + 1) * static_cast<std::size_t>(size);
        const float a = x - fx;
        const float b = y - fy;
        at[0] = y0 + x0, at[1] = y0 + x1, at[2] = y1 + x0, at[3] = y1 + x1;
        weight[0] = (1.0f - a) * (1.0f - b), weight[1] = a * (1.0f - b), weight[2] = (1.0f - a) * b, weight[3] = a * b;
    }
    float read(const std::vector<float>& grid) const {
        return grid[at[0]] * weight[0] + grid[at[1]] * weight[1] + grid[at[2]] * weight[2] + grid[at[3]] * weight[3];
    }
    void add(std::vector<float>& grid, float amount) const {
        for (int i = 0; i < 4; ++i) grid[at[i]] += weight[i] * amount;
    }
};
std::vector<float> foamBlur(const std::vector<float>& from, int size, float sigma) {
    const int radius = static_cast<int>(std::ceil(sigma * 3.0f));
    std::vector<float> weights;
    float total = 0.0f;
    for (int i = -radius; i <= radius; ++i) {
        weights.push_back(std::exp(-0.5f * static_cast<float>(i * i) / (sigma * sigma)));
        total += weights.back();
    }
    std::vector<float> middle(from.size(), 0.0f);
    std::vector<float> out(from.size(), 0.0f);
    const std::size_t n = static_cast<std::size_t>(size);
    for (int i = -radius; i <= radius; ++i) {
        const float w = weights[static_cast<std::size_t>(i + radius)] / total;
        const std::size_t shift = static_cast<std::size_t>(((i % size) + size) % size);
        for (std::size_t y = 0; y < n; ++y) {
            const float* row = from.data() + y * n;
            float* to = middle.data() + y * n;
            for (std::size_t x = 0; x < n - shift; ++x) to[x] += w * row[x + shift];
            for (std::size_t x = n - shift; x < n; ++x) to[x] += w * row[x + shift - n];
        }
    }
    for (int i = -radius; i <= radius; ++i) {
        const float w = weights[static_cast<std::size_t>(i + radius)] / total;
        for (std::size_t y = 0; y < n; ++y) {
            const float* row = middle.data() + static_cast<std::size_t>((static_cast<int>(y) + i + size) % size) * n;
            float* to = out.data() + y * n;
            for (std::size_t x = 0; x < n; ++x) to[x] += w * row[x];
        }
    }
    return out;
}
// --- La red de la espuma ---
// La espuma del mar es una red: huecos redondos de todos los tamanos (la pompa que se abre) y, entre ellos, hilos de
// burbujas que engordan donde se juntan tres. Cuatro redes, una dentro de otra: de 70, 30, 12 y 5 cm (en los 4,3 m de
// la baldosa). (La de antes seguia hilos arrastrados por remolinos: salian retorcidos y enrollados, como papel roto.)
class FoamNet {
public:
    // `mixed` = cuanto cambian de tamano los huecos; `thin` = ancho del hilo (en celdas).
    FoamNet(int side, int seed, float mixed, float thin) : side_(side), thin_(thin), holes_(static_cast<std::size_t>((side + 4) * (side + 4))) {
        for (int q = -2; q < side + 2; ++q) {
            for (int p = -2; p < side + 2; ++p) {
                const int a = (p + side) % side;
                const int b = (q + side) % side;
                const float h = foamRandom(a, b, seed + 13);  // (pocos grandes, muchos pequenos)
                holes_[index(p, q)] = {static_cast<float>(p) + 0.5f + 0.92f * (foamRandom(a, b, seed) - 0.5f),
                                       static_cast<float>(q) + 0.5f + 0.92f * (foamRandom(a, b, seed + 7) - 0.5f),
                                       mixed * (h * h * h * 1.15f - 0.12f)};
            }
        }
    }
    // 1 en el hilo, 0 dentro de un hueco.
    float wall(float u, float v) const {
        const float x = (u - std::floor(u)) * static_cast<float>(side_);
        const float y = (v - std::floor(v)) * static_cast<float>(side_);
        const int i = std::min(static_cast<int>(x), side_ - 1);
        const int j = std::min(static_cast<int>(y), side_ - 1);
        std::array<float, 25> away;
        std::size_t nearest = 0;
        std::size_t count = 0;
        for (int q = -2; q <= 2; ++q) {
            for (int p = -2; p <= 2; ++p) {
                const Hole& hole = holes_[index(i + p, j + q)];
                const float dx = x - hole.x;
                const float dy = y - hole.y;
                away[count] = std::sqrt(dx * dx + dy * dy) - hole.radius;  // (hasta su borde, no hasta su centro: huecos redondos)
                if (away[count] < away[nearest]) nearest = count;
                ++count;
            }
        }
        // Cuentan todos los vecinos, no solo el segundo: donde se juntan tres, el hilo engorda.
        constexpr float kSoft = 9.0f;
        float others = 0.0f;
        for (std::size_t k = 0; k < away.size(); ++k) {
            const float more = away[k] - away[nearest];
            if (k != nearest && more < 0.8f) others += std::exp(-kSoft * more);
        }
        if (others <= 1e-6f) return 0.0f;
        return std::clamp(1.0f + std::log(others) / (kSoft * thin_), 0.0f, 1.0f);
    }

private:
    struct Hole {
        float x = 0.0f;
        float y = 0.0f;
        float radius = 0.0f;
    };
    std::size_t index(int p, int q) const { return static_cast<std::size_t>((q + 2) * (side_ + 4) + p + 2); }

    int side_ = 0;
    float thin_ = 1.0f;
    std::vector<Hole> holes_;
};
std::vector<float> foamLace(int size) {
    const FoamNet wide(6, 101, 0.42f, 0.62f);
    const FoamNet middle(15, 202, 0.42f, 0.70f);
    const FoamNet narrow(36, 303, 0.38f, 0.72f);
    const FoamNet fine(88, 404, 0.34f, 0.80f);
    std::vector<float> lace(static_cast<std::size_t>(size) * static_cast<std::size_t>(size));
    const auto rows = [&](int from, int to) {
        for (int y = from; y < to; ++y) {
            for (int x = 0; x < size; ++x) {
                const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(size);
                const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(size);
                // El agua los estira un poco: ni rectos ni enrollados.
                const float a = u + foamFbm(u, v, 3, 11, 5) * 0.085f + foamFbm(u, v, 24, 51, 3) * 0.010f;
                const float b = v + foamFbm(u, v, 3, 41, 5) * 0.085f + foamFbm(u, v, 24, 61, 3) * 0.010f;
                const float patch = foamFbm(u, v, 4, 600, 4);    // donde hay mas y donde menos
                const float broken = foamFbm(u, v, 10, 500, 4);  // y por donde se rompen los hilos
                const float w1 = wide.wall(a, b);
                const float w2 = middle.wall(a + 0.13f, b + 0.31f);
                const float w3 = narrow.wall(a + 0.57f, b + 0.21f);
                const float w4 = fine.wall(a + 0.33f, b + 0.77f);
                // Los pequenos se abren pegados a los hilos de los grandes, no por su cuenta.
                lace[static_cast<std::size_t>(y) * static_cast<std::size_t>(size) + static_cast<std::size_t>(x)] =
                    std::pow(w1, 1.5f) * (0.75f + 1.1f * broken) + 0.55f * std::pow(w2, 1.6f) * (0.8f + 1.4f * broken + 0.5f * w1) +
                    0.34f * std::pow(w3, 1.7f) * (0.8f + 0.5f * w2) + 0.16f * std::pow(w4, 1.5f) + 0.95f * patch;
            }
        }
    };
    constexpr int kParts = 4;
    std::array<std::future<void>, kParts - 1> others;
    for (int k = 1; k < kParts; ++k) others[static_cast<std::size_t>(k - 1)] = std::async(std::launch::async, rows, size * k / kParts, size * (k + 1) / kParts);
    rows(0, size / kParts);
    for (std::future<void>& other : others) other.get();
    return lace;
}
// Causticas: la luz del sol que una superficie ondulada desvia y junta en el fondo, rayo a rayo.
// Raiz de la luz (1 = la media) entre 3.
std::vector<float> foamCaustics(int size) {
    constexpr int kSide = 1536;  // rayos por lado
    const FoamSlope surface = foamSlope(size, 60, 903, 2.0f, 17.0f, 2.6f);
    // El fondo, a la hondura en que las ondas empiezan a juntar la luz.
    double sum = 0.0;
    const std::size_t n = static_cast<std::size_t>(size);
    for (std::size_t y = 0; y < n; ++y) {
        for (std::size_t x = 0; x < n; ++x) {
            const float bend = surface.x[y * n + (x + 1) % n] - surface.x[y * n + x] + surface.y[(y + 1) % n * n + x] - surface.y[y * n + x];
            sum += static_cast<double>(bend * bend);
        }
    }
    const float depth = 0.8f / (std::sqrt(static_cast<float>(sum / static_cast<double>(n * n))) * static_cast<float>(size));
    std::vector<float> light(n * n, 0.0f);
    const float each = static_cast<float>(n * n) / (static_cast<float>(kSide) * kSide);
    for (int y = 0; y < kSide; ++y) {
        for (int x = 0; x < kSide; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) / kSide;
            const float v = (static_cast<float>(y) + 0.5f) / kSide;
            const FoamCorner c(u, v, size);
            FoamCorner(u + depth * c.read(surface.x), v + depth * c.read(surface.y), size).add(light, each);
        }
    }
    light = foamBlur(light, size, 0.6f);
    for (float& l : light) l = std::sqrt(l) / 3.0f;
    return light;
}
std::vector<std::uint8_t> makeFoam() {
    constexpr std::uint32_t n = kFoamSize;
    std::future<std::vector<float>> caustics = std::async(std::launch::async, foamCaustics, static_cast<int>(n));
    const std::vector<float> lace = foamLace(static_cast<int>(n));
    const std::vector<float> web = caustics.get();
    std::vector<float> bubbles(n * n);
    std::vector<float> soft(n * n);
    constexpr float kInverse = 1.0f / static_cast<float>(n);
    for (std::uint32_t y = 0; y < n; ++y) {
        for (std::uint32_t x = 0; x < n; ++x) {
            const float u = static_cast<float>(x) * kInverse;
            const float v = static_cast<float>(y) * kInverse;
            const auto wrap = [](float a) { return a - std::floor(a); };
            const float wu = wrap(u + foamFbm(u, v, 5, 1, 5) * 0.075f);
            const float wv = wrap(v + foamFbm(u, v, 5, 31, 5) * 0.075f);
            float f1 = 0.0f;
            float f2 = 0.0f;
            foamCells(wu, wv, 57, 301, f1, f2);
            const float wall = std::pow(std::clamp(1.0f - (f2 - f1) / 0.55f, 0.0f, 1.0f), 1.5f);
            const float edge = std::pow(std::clamp(f1 / 1.1f, 0.0f, 1.0f), 1.3f);
            const std::size_t i = static_cast<std::size_t>(y) * n + x;
            soft[i] = 0.5f + foamFbm(u, v, 4, 71, 5);
            bubbles[i] = std::clamp((0.55f * edge + 0.45f * wall) * 1.25f, 0.0f, 1.0f);
        }
    }
    std::vector<std::uint32_t> order(n * n);
    std::iota(order.begin(), order.end(), 0u);
    std::sort(order.begin(), order.end(), [&](std::uint32_t a, std::uint32_t b) { return lace[a] < lace[b]; });
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(n) * n * 4);
    const auto byte = [](float a) { return static_cast<std::uint8_t>(std::lround(std::clamp(a, 0.0f, 1.0f) * 255.0f)); };
    for (std::size_t rank = 0; rank < order.size(); ++rank) {
        const std::size_t i = order[rank];
        pixels[i * 4 + 0] = byte((static_cast<float>(rank) + 0.5f) / static_cast<float>(order.size()));
        pixels[i * 4 + 1] = byte(bubbles[i]);
        pixels[i * 4 + 2] = byte(web[i]);
        pixels[i * 4 + 3] = byte(soft[i]);
    }
    return pixels;
}

}  // namespace

void WaterField::createImage(Image& out, vk::Format format, std::uint32_t size, std::uint32_t layers, std::uint32_t mips,
                             vk::ImageUsageFlags usage, bool array) const {
    const VulkanDevice& device = *device_;
    vk::ImageCreateInfo image_info{};
    image_info.imageType = vk::ImageType::e2D;
    image_info.format = format;
    image_info.extent = vk::Extent3D{size, size, 1};
    image_info.mipLevels = mips;
    image_info.arrayLayers = layers;
    image_info.samples = vk::SampleCountFlagBits::e1;
    image_info.tiling = vk::ImageTiling::eOptimal;
    image_info.usage = usage;
    image_info.initialLayout = vk::ImageLayout::eUndefined;
    out.image = vk::raii::Image(device.handle(), image_info);
    const vk::MemoryRequirements requirements = out.image.getMemoryRequirements();
    vk::MemoryAllocateInfo allocate_info{};
    allocate_info.allocationSize = requirements.size;
    allocate_info.memoryTypeIndex = device.findMemoryType(requirements.memoryTypeBits, vk::MemoryPropertyFlagBits::eDeviceLocal);
    // Se usa en cada frame: con la memoria de video llena, lo ultimo que puede salir.
    const vk::MemoryPriorityAllocateInfoEXT priority{1.0f};
    if (device.memoryPrioritySupported()) allocate_info.pNext = &priority;
    out.memory = vk::raii::DeviceMemory(device.handle(), allocate_info);
    out.image.bindMemory(*out.memory, 0);

    vk::ImageViewCreateInfo view_info{};
    view_info.image = *out.image;
    view_info.viewType = array ? vk::ImageViewType::e2DArray : vk::ImageViewType::e2D;
    view_info.format = format;
    view_info.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, mips, 0, layers};
    if (usage & vk::ImageUsageFlagBits::eSampled) out.sampled = vk::raii::ImageView(device.handle(), view_info);
    view_info.subresourceRange.levelCount = 1;
    if (usage & vk::ImageUsageFlagBits::eStorage) out.storage = vk::raii::ImageView(device.handle(), view_info);
    if (usage & vk::ImageUsageFlagBits::eColorAttachment) {
        view_info.viewType = vk::ImageViewType::e2D;
        view_info.subresourceRange.layerCount = 1;
        for (std::uint32_t l = 0; l < layers; ++l) {
            view_info.subresourceRange.baseArrayLayer = l;
            out.layers.emplace_back(device.handle(), view_info);
            // (sin dynamic rendering, el modo compatible necesita saber de que es cada vista)
            compat::registerView(static_cast<VkImageView>(*out.layers.back()), format);
        }
    }
}

void WaterField::create(const VulkanDevice& device, std::uint32_t frames) {
    destroy();
    device_ = &device;
    frames_ = frames;
    using Usage = vk::ImageUsageFlagBits;
    createImage(solid_, kSolidFormat, kMapSize, kSolidLayers, 1, Usage::eColorAttachment | Usage::eSampled | Usage::eTransferDst);
    createImage(scratch_, vk::Format::eR16G16B16A16Sfloat, kMapSize, 2, 1, Usage::eStorage);
    createImage(bed_, vk::Format::eR16G16B16A16Sfloat, kMapSize, kMapLayers, 1, Usage::eStorage | Usage::eSampled | Usage::eTransferDst);
    createImage(state_, vk::Format::eR32G32B32A32Sfloat, kRippleSize, kRippleLevels * 2, 1, Usage::eStorage | Usage::eTransferDst);
    createImage(ripples_, vk::Format::eR16G16B16A16Sfloat, kRippleSize, kRippleLevels, kRippleMips,
                Usage::eStorage | Usage::eSampled | Usage::eTransferSrc | Usage::eTransferDst);
    // Espuma: un solo texel (sin espuma) hasta que el hilo termine la de verdad.
    createFoam(std::vector<std::uint8_t>{0, 0, 0, 128}, 1);
    createShore();
    constexpr std::uint32_t kWashAll = kWashLayers * kWaterShoreLevels;
    createImage(wash_, vk::Format::eR16G16B16A16Sfloat, kWashSize, kWashAll, 1, Usage::eStorage | Usage::eSampled | Usage::eTransferDst);
    foam_job_ = std::async(std::launch::async, makeFoam);
    foam_new_ = false;

    vk::SamplerCreateInfo sampler_info{};
    sampler_info.magFilter = vk::Filter::eLinear;
    sampler_info.minFilter = vk::Filter::eLinear;
    sampler_info.mipmapMode = vk::SamplerMipmapMode::eLinear;
    sampler_info.addressModeU = vk::SamplerAddressMode::eClampToEdge;
    sampler_info.addressModeV = vk::SamplerAddressMode::eClampToEdge;
    sampler_info.addressModeW = vk::SamplerAddressMode::eClampToEdge;
    sampler_info.maxLod = VK_LOD_CLAMP_NONE;
    clamp_ = vk::raii::Sampler(device.handle(), sampler_info);
    sampler_info.addressModeU = vk::SamplerAddressMode::eRepeat;
    sampler_info.addressModeV = vk::SamplerAddressMode::eRepeat;
    applyTextureFiltering(sampler_info, device.physicalDevice(), TextureFiltering{8.0f, 0.0f});
    repeat_ = vk::raii::Sampler(device.handle(), sampler_info);

    // Todo vacio y en su sitio: las de trabajo siempre en General; las que lee el agua, legibles. El
    // mapa del fondo tambien va siempre en General: se rehace una capa mientras las otras se leen, y
    // el descriptor con que se escribe las abarca todas.
    const vk::Image solid = *solid_.image;
    const vk::Image scratch = *scratch_.image;
    const vk::Image bed = *bed_.image;
    const vk::Image state = *state_.image;
    const vk::Image ripples = *ripples_.image;
    const vk::Image wash = *wash_.image;
    device.submitOneTime([&](const vk::raii::CommandBuffer& cmd) {
        constexpr auto kUndefined = vk::ImageLayout::eUndefined;
        constexpr auto kDst = vk::ImageLayout::eTransferDstOptimal;
        constexpr auto kRead = vk::ImageLayout::eShaderReadOnlyOptimal;
        constexpr auto kGeneral = vk::ImageLayout::eGeneral;
        submitBarriers(cmd, {layoutBarrier(solid, kUndefined, kDst, Stage::eNone, Access::eNone, Stage::eClear, Access::eTransferWrite, 0, 1, 0, kSolidLayers),
                             layoutBarrier(bed, kUndefined, kGeneral, Stage::eNone, Access::eNone, Stage::eClear, Access::eTransferWrite, 0, 1, 0, kMapLayers),
                             layoutBarrier(state, kUndefined, kGeneral, Stage::eNone, Access::eNone, Stage::eClear, Access::eTransferWrite, 0, 1, 0, kRippleLevels * 2),
                             layoutBarrier(ripples, kUndefined, kDst, Stage::eNone, Access::eNone, Stage::eClear, Access::eTransferWrite, 0, kRippleMips, 0, kRippleLevels),
                             layoutBarrier(wash, kUndefined, kGeneral, Stage::eNone, Access::eNone, Stage::eClear, Access::eTransferWrite, 0, 1, 0, kWashAll),
                             layoutBarrier(scratch, kUndefined, kGeneral, Stage::eNone, Access::eNone, Stage::eComputeShader, Access::eShaderStorageWrite, 0, 1, 0, 2)});
        const vk::ClearColorValue zero{std::array<float, 4>{0.0f, 0.0f, 0.0f, 0.0f}};
        const vk::ClearColorValue deep{std::array<float, 4>{-200.0f, 1000.0f, 60.0f, 0.0f}};
        const auto range = [](std::uint32_t mips, std::uint32_t layers) {
            return vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, mips, 0, layers};
        };
        cmd.clearColorImage(solid, kDst, zero, range(1, kSolidLayers));
        cmd.clearColorImage(bed, kGeneral, deep, range(1, kMapLayers));
        cmd.clearColorImage(state, kGeneral, zero, range(1, kRippleLevels * 2));
        cmd.clearColorImage(ripples, kDst, zero, range(kRippleMips, kRippleLevels));
        cmd.clearColorImage(wash, kGeneral, zero, range(1, kWashAll));
        const auto readers = Stage::eVertexShader | Stage::eFragmentShader | Stage::eComputeShader;
        submitBarriers(cmd, {layoutBarrier(solid, kDst, kRead, Stage::eClear, Access::eTransferWrite, readers, Access::eShaderSampledRead, 0, 1, 0, kSolidLayers),
                             layoutBarrier(bed, kGeneral, kGeneral, Stage::eClear, Access::eTransferWrite, readers, Access::eShaderSampledRead, 0, 1, 0, kMapLayers),
                             layoutBarrier(wash, kGeneral, kGeneral, Stage::eClear, Access::eTransferWrite, readers, Access::eShaderSampledRead, 0, 1, 0, kWashAll),
                             layoutBarrier(state, kGeneral, kGeneral, Stage::eClear, Access::eTransferWrite, Stage::eComputeShader, Access::eShaderStorageRead, 0, 1, 0, kRippleLevels * 2),
                             layoutBarrier(ripples, kDst, kRead, Stage::eClear, Access::eTransferWrite, readers, Access::eShaderSampledRead, 0, kRippleMips, 0, kRippleLevels)});
    });

    const std::array<vk::DescriptorType, 5> maps_bindings = {vk::DescriptorType::eStorageBuffer, vk::DescriptorType::eStorageBuffer,
                                                             vk::DescriptorType::eCombinedImageSampler, vk::DescriptorType::eStorageImage,
                                                             vk::DescriptorType::eStorageImage};
    ComputePassDesc maps_desc{};
    maps_desc.shader = "water_maps.comp.spv";
    maps_desc.bindings = maps_bindings;
    maps_desc.push_constant_size = sizeof(GpuMapsPush);
    maps_pass_.create(device, maps_desc);
    const std::array<vk::DescriptorType, 7> ripples_bindings = {vk::DescriptorType::eStorageBuffer, vk::DescriptorType::eCombinedImageSampler,
                                                                vk::DescriptorType::eStorageImage, vk::DescriptorType::eStorageImage,
                                                                vk::DescriptorType::eUniformBuffer, vk::DescriptorType::eCombinedImageSampler,
                                                                vk::DescriptorType::eCombinedImageSampler};
    ComputePassDesc ripples_desc{};
    ripples_desc.shader = "water_ripples.comp.spv";
    ripples_desc.bindings = ripples_bindings;
    ripples_desc.push_constant_size = sizeof(GpuRipplesPush);
    ripples_pass_.create(device, ripples_desc);
    // (los mismos numeros que las ondas: lo que no usa se queda sin escribir)
    ComputePassDesc wash_desc{};
    wash_desc.shader = "water_wash.comp.spv";
    wash_desc.bindings = ripples_bindings;
    wash_desc.push_constant_size = sizeof(GpuWashPush);
    wash_pass_.create(device, wash_desc);

    const std::array<vk::DescriptorPoolSize, 4> sizes = {{
        {vk::DescriptorType::eStorageBuffer, frames * 4},
        {vk::DescriptorType::eCombinedImageSampler, frames * 7},
        {vk::DescriptorType::eStorageImage, frames * 6},
        {vk::DescriptorType::eUniformBuffer, frames * 2},
    }};
    vk::DescriptorPoolCreateInfo pool_info{};
    pool_info.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet;
    pool_info.maxSets = frames * 3;
    pool_info.setPoolSizes(sizes);
    pool_ = vk::raii::DescriptorPool(device.handle(), pool_info);
    const auto allocate = [&](const ComputePass& pass) {
        const std::vector<vk::DescriptorSetLayout> layouts(frames, *pass.descriptorSetLayout());
        vk::DescriptorSetAllocateInfo alloc{};
        alloc.descriptorPool = *pool_;
        alloc.setSetLayouts(layouts);
        std::vector<vk::raii::DescriptorSet> sets = vk::raii::DescriptorSets(device.handle(), alloc);
        return sets;
    };
    maps_sets_ = allocate(maps_pass_);
    ripples_sets_ = allocate(ripples_pass_);
    wash_sets_ = allocate(wash_pass_);

    field_buffers_.resize(frames);
    ground_buffers_.resize(frames);
    ground_uploaded_.assign(frames, {});
    const auto host = vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent;
    for (std::uint32_t i = 0; i < frames; ++i) {
        field_buffers_[i].create(device, sizeof(GpuWaterField), vk::BufferUsageFlagBits::eStorageBuffer, host, "agua: fuentes y cascos");
        ground_buffers_[i].create(device, sizeof(float) * kGroundCells * kWaterGroundLevels, vk::BufferUsageFlagBits::eStorageBuffer, host,
                                  "agua: suelo");
        const auto buffer = [&](vk::DescriptorSet set, std::uint32_t binding, const VulkanBuffer& b) {
            vk::DescriptorBufferInfo info{};
            info.buffer = *b.handle();
            info.range = VK_WHOLE_SIZE;
            vk::WriteDescriptorSet write{};
            write.dstSet = set;
            write.dstBinding = binding;
            write.descriptorType = vk::DescriptorType::eStorageBuffer;
            write.setBufferInfo(info);
            device.handle().updateDescriptorSets(write, nullptr);
        };
        const auto image = [&](vk::DescriptorSet set, std::uint32_t binding, vk::DescriptorType type, vk::Sampler sampler, vk::ImageView view,
                               vk::ImageLayout layout) {
            const vk::DescriptorImageInfo info{sampler, view, layout};
            vk::WriteDescriptorSet write{};
            write.dstSet = set;
            write.dstBinding = binding;
            write.descriptorType = type;
            write.setImageInfo(info);
            device.handle().updateDescriptorSets(write, nullptr);
        };
        constexpr auto kSampled = vk::DescriptorType::eCombinedImageSampler;
        constexpr auto kStorage = vk::DescriptorType::eStorageImage;
        constexpr auto kRead = vk::ImageLayout::eShaderReadOnlyOptimal;
        constexpr auto kGeneral = vk::ImageLayout::eGeneral;
        buffer(*maps_sets_[i], 0, field_buffers_[i]);
        buffer(*maps_sets_[i], 1, ground_buffers_[i]);
        image(*maps_sets_[i], 2, kSampled, *clamp_, *solid_.sampled, kRead);
        image(*maps_sets_[i], 3, kStorage, nullptr, *scratch_.storage, kGeneral);
        image(*maps_sets_[i], 4, kStorage, nullptr, *bed_.storage, kGeneral);
        buffer(*ripples_sets_[i], 0, field_buffers_[i]);
        image(*ripples_sets_[i], 1, kSampled, *clamp_, *bed_.sampled, kGeneral);
        image(*ripples_sets_[i], 2, kStorage, nullptr, *state_.storage, kGeneral);
        image(*ripples_sets_[i], 3, kStorage, nullptr, *ripples_.storage, kGeneral);
        image(*ripples_sets_[i], 6, kSampled, *nearest_, *shore_.sampled, kRead);
        image(*wash_sets_[i], 1, kSampled, *clamp_, *bed_.sampled, kGeneral);
        image(*wash_sets_[i], 2, kStorage, nullptr, *wash_.storage, kGeneral);
        image(*wash_sets_[i], 6, kSampled, *nearest_, *shore_.sampled, kRead);
    }
    windows_ = {};
    grids_ = {};
    calm_ = 1000.0f;
    far_calm_ = 1000.0f;
    far_active_ = false;
    ripples_active_ = false;
}

void WaterField::connectWaves(const std::vector<vk::DescriptorBufferInfo>& water, const vk::DescriptorImageInfo& ocean) {
    for (std::size_t i = 0; i < ripples_sets_.size() && i < water.size(); ++i) {
        for (const vk::DescriptorSet set : {*ripples_sets_[i], *wash_sets_[i]}) {
            std::array<vk::WriteDescriptorSet, 2> writes{};
            writes[0].dstSet = set;
            writes[0].dstBinding = 4;
            writes[0].descriptorType = vk::DescriptorType::eUniformBuffer;
            writes[0].setBufferInfo(water[i]);
            writes[1].dstSet = set;
            writes[1].dstBinding = 5;
            writes[1].descriptorType = vk::DescriptorType::eCombinedImageSampler;
            writes[1].setImageInfo(ocean);
            device_->handle().updateDescriptorSets(writes, nullptr);
        }
    }
}

void WaterField::createFoam(const std::vector<std::uint8_t>& pixels, std::uint32_t size) {
    // Mipmaps en la CPU (media 2 x 2; en mosaico).
    std::vector<std::vector<std::uint8_t>> mips = {pixels};
    for (std::uint32_t s = size; s > 1; s /= 2) {
        const std::vector<std::uint8_t>& from = mips.back();
        const std::uint32_t half = s / 2;
        std::vector<std::uint8_t> to(static_cast<std::size_t>(half) * half * 4);
        for (std::uint32_t y = 0; y < half; ++y) {
            for (std::uint32_t x = 0; x < half; ++x) {
                for (std::uint32_t c = 0; c < 4; ++c) {
                    const auto at = [&](std::uint32_t px, std::uint32_t py) { return static_cast<std::uint32_t>(from[(static_cast<std::size_t>(py) * s + px) * 4 + c]); };
                    to[(static_cast<std::size_t>(y) * half + x) * 4 + c] =
                        static_cast<std::uint8_t>((at(2 * x, 2 * y) + at(2 * x + 1, 2 * y) + at(2 * x, 2 * y + 1) + at(2 * x + 1, 2 * y + 1) + 2) / 4);
                }
            }
        }
        mips.push_back(std::move(to));
    }
    foam_ = Image{};
    const auto levels = static_cast<std::uint32_t>(mips.size());
    createImage(foam_, vk::Format::eR8G8B8A8Unorm, size, 1, levels, vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst, false);
    std::vector<std::uint8_t> all;
    std::vector<vk::BufferImageCopy> regions;
    std::uint32_t s = size;
    for (std::uint32_t m = 0; m < levels; ++m, s = std::max(s / 2, 1u)) {
        vk::BufferImageCopy region{};
        region.bufferOffset = all.size();
        region.imageSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, m, 0, 1};
        region.imageExtent = vk::Extent3D{s, s, 1};
        regions.push_back(region);
        all.insert(all.end(), mips[m].begin(), mips[m].end());
    }
    VulkanBuffer staging;
    staging.create(*device_, all.size(), vk::BufferUsageFlagBits::eTransferSrc,
                   vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
    staging.write(all.data(), all.size());
    const vk::Image image = *foam_.image;
    device_->submitOneTime([&](const vk::raii::CommandBuffer& cmd) {
        submitBarriers(cmd, {layoutBarrier(image, vk::ImageLayout::eUndefined, vk::ImageLayout::eTransferDstOptimal, Stage::eNone, Access::eNone,
                                           Stage::eCopy, Access::eTransferWrite, 0, levels, 0, 1)});
        cmd.copyBufferToImage(*staging.handle(), image, vk::ImageLayout::eTransferDstOptimal, regions);
        submitBarriers(cmd, {layoutBarrier(image, vk::ImageLayout::eTransferDstOptimal, vk::ImageLayout::eShaderReadOnlyOptimal, Stage::eCopy,
                                           Access::eTransferWrite, Stage::eFragmentShader, Access::eShaderSampledRead, 0, levels, 0, 1)});
    });
}

// El mapa de llegada, vacio (sin olas de orilla) hasta que la CPU mande el suyo.
void WaterField::createShore() {
    vk::SamplerCreateInfo sampler_info{};
    sampler_info.magFilter = vk::Filter::eNearest;
    sampler_info.minFilter = vk::Filter::eNearest;
    sampler_info.addressModeU = vk::SamplerAddressMode::eClampToEdge;
    sampler_info.addressModeV = vk::SamplerAddressMode::eClampToEdge;
    sampler_info.addressModeW = vk::SamplerAddressMode::eClampToEdge;
    nearest_ = vk::raii::Sampler(device_->handle(), sampler_info);
    constexpr std::uint32_t kLayers = kWaterShoreLevels * 2;
    createImage(shore_, vk::Format::eR16G16B16A16Sfloat, kWaterShoreSize, kLayers, 1,
                vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst);
    const vk::Image image = *shore_.image;
    device_->submitOneTime([&](const vk::raii::CommandBuffer& cmd) {
        submitBarriers(cmd, {layoutBarrier(image, vk::ImageLayout::eUndefined, vk::ImageLayout::eTransferDstOptimal, Stage::eNone, Access::eNone,
                                           Stage::eClear, Access::eTransferWrite, 0, 1, 0, kLayers)});
        const vk::ClearColorValue zero{std::array<float, 4>{0.0f, 0.0f, 0.0f, 0.0f}};
        cmd.clearColorImage(image, vk::ImageLayout::eTransferDstOptimal, zero,
                            vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, kLayers});
        submitBarriers(cmd, {layoutBarrier(image, vk::ImageLayout::eTransferDstOptimal, vk::ImageLayout::eShaderReadOnlyOptimal, Stage::eClear,
                                           Access::eTransferWrite, Stage::eVertexShader | Stage::eFragmentShader | Stage::eComputeShader,
                                           Access::eShaderSampledRead, 0, 1, 0, kLayers)});
    });
    shore_buffers_.clear();
    shore_buffers_.resize(frames_);
    shore_uploaded_ = {};
    shore_copy_ = {};
}

// Copia a la imagen los niveles que han llegado nuevos en prepare().
void WaterField::recordShore(const vk::raii::CommandBuffer& cmd, std::uint32_t frame) {
    if (std::none_of(shore_copy_.begin(), shore_copy_.end(), [](bool b) { return b; })) return;
    const auto readers = Stage::eVertexShader | Stage::eFragmentShader | Stage::eComputeShader;
    const vk::Image image = *shore_.image;
    constexpr vk::DeviceSize kLayerBytes = sizeof(std::uint16_t) * 4 * kWaterShoreSize * kWaterShoreSize;
    for (std::uint32_t l = 0; l < kWaterShoreLevels; ++l) {
        if (!shore_copy_[l]) continue;
        shore_copy_[l] = false;
        submitBarriers(cmd, {layoutBarrier(image, vk::ImageLayout::eShaderReadOnlyOptimal, vk::ImageLayout::eTransferDstOptimal, readers,
                                           Access::eShaderSampledRead, Stage::eCopy, Access::eTransferWrite, 0, 1, l * 2, 2)});
        vk::BufferImageCopy region{};
        region.bufferOffset = kLayerBytes * 2 * l;
        region.imageSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, 0, l * 2, 2};
        region.imageExtent = vk::Extent3D{kWaterShoreSize, kWaterShoreSize, 1};
        cmd.copyBufferToImage(*shore_buffers_[frame].handle(), image, vk::ImageLayout::eTransferDstOptimal, region);
        submitBarriers(cmd, {layoutBarrier(image, vk::ImageLayout::eTransferDstOptimal, vk::ImageLayout::eShaderReadOnlyOptimal, Stage::eCopy,
                                           Access::eTransferWrite, readers, Access::eShaderSampledRead, 0, 1, l * 2, 2)});
    }
}

// La lamina que sube por la arena, una vez por casilla (los datos del agua de este frame ya estan escritos).
void WaterField::recordWash(const vk::raii::CommandBuffer& cmd, std::uint32_t frame) {
    if (wash_window_[0].w < 0.5f || frame >= wash_sets_.size()) return;
    const auto readers = Stage::eVertexShader | Stage::eFragmentShader;
    constexpr auto kGeneral = vk::ImageLayout::eGeneral;
    submitBarriers(cmd, {layoutBarrier(*wash_.image, kGeneral, kGeneral, readers, Access::eShaderSampledRead, Stage::eComputeShader,
                                       Access::eShaderStorageWrite, 0, 1, 0, kWashLayers * kWaterShoreLevels)});
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *wash_pass_.pipeline());
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *wash_pass_.layout(), 0, *wash_sets_[frame], nullptr);
    for (std::uint32_t l = 0; l < kWaterShoreLevels; ++l) {
        GpuWashPush push{};
        push.corner[0] = wash_window_[l].x;
        push.corner[1] = wash_window_[l].y;
        push.cell = wash_window_[l].z;
        push.level = static_cast<std::int32_t>(l);
        cmd.pushConstants<GpuWashPush>(*wash_pass_.layout(), vk::ShaderStageFlagBits::eCompute, 0, push);
        cmd.dispatch(kWashSize / 8, kWashSize / 8, 1);
    }
    submitBarriers(cmd, {layoutBarrier(*wash_.image, kGeneral, kGeneral, Stage::eComputeShader, Access::eShaderStorageWrite, readers,
                                       Access::eShaderSampledRead, 0, 1, 0, kWashLayers * kWaterShoreLevels)});
}

bool WaterField::foamJustReady() {
    if (device_ == nullptr || !foam_job_.valid() || foam_job_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return false;
    const std::vector<std::uint8_t> pixels = foam_job_.get();
    device_->handle().waitIdle();  // la de un texel puede estar en uso
    createFoam(pixels, kFoamSize);
    return true;
}

void WaterField::destroy() {
    if (foam_job_.valid()) foam_job_.wait();
    foam_job_ = {};
    maps_sets_.clear();
    ripples_sets_.clear();
    wash_sets_.clear();
    pool_ = nullptr;
    maps_pass_.destroy();
    ripples_pass_.destroy();
    wash_pass_.destroy();
    field_buffers_.clear();
    ground_buffers_.clear();
    ground_uploaded_.clear();
    solid_ = Image{};
    scratch_ = Image{};
    bed_ = Image{};
    state_ = Image{};
    ripples_ = Image{};
    foam_ = Image{};
    shore_ = Image{};
    wash_ = Image{};
    wash_window_ = {};
    shore_buffers_.clear();
    nearest_ = nullptr;
    clamp_ = nullptr;
    repeat_ = nullptr;
    views_.clear();
    device_ = nullptr;
}

namespace {
// Donde estan las barcas, a pasos de `step` m: si cambia, alguna se ha movido.
float hullMark(const std::vector<WaterHull>& hulls, float step) {
    std::uint32_t mark = 2166136261u;
    const auto mix = [&](float v) { mark = (mark ^ static_cast<std::uint32_t>(static_cast<std::int32_t>(std::lround(v)))) * 16777619u; };
    for (const WaterHull& hull : hulls) {
        if (hull.half_u > 1e5f) continue;
        mix(hull.center.x / step);
        mix(hull.center.y / step);
        mix(hull.axis.x * 40.0f);
        mix(hull.axis.y * 40.0f);
    }
    return static_cast<float>((mark ^ (mark >> 16)) & 0xFFFFu);
}
}  // namespace

std::array<core::Vec4, 4> WaterField::viewSides(const core::Mat4& view_projection) {
    std::array<core::Vec4, 4> sides{};
    const auto& m = view_projection.m;
    for (int s = 0; s < 4; ++s) {
        const int row = s / 2;
        const float sign = s % 2 == 0 ? 1.0f : -1.0f;
        sides[static_cast<std::size_t>(s)] = core::Vec4{m[0][3] + sign * m[0][row], m[1][3] + sign * m[1][row],
                                                        m[2][3] + sign * m[2][row], m[3][3] + sign * m[3][row]};
    }
    return sides;
}

float WaterField::coastInView(const core::Vec3& camera, const core::Mat4& view_projection, float level) const {
    float nearest = kNoCoast;
    if (desc_.shore.w < -0.5f || desc_.shore.y <= 0.004f) return nearest;
    const std::array<core::Vec4, 4> sides = viewSides(view_projection);
    const float tall = 3.0f * desc_.shore.y + 2.0f;
    for (const WaterShoreLevel& l : desc_.shore_map) {
        if (l.window.w < 0.5f) continue;
        const float size = l.window.z * static_cast<float>(kWaterShoreSize / kWaterShoreBlocks);
        const float half = 0.5f * size + l.window.z;
        for (std::uint32_t b = 0; b < kWaterShoreBlocks * kWaterShoreBlocks; ++b) {
            if (l.coast != nullptr && l.coast[b] == 0) continue;
            const float x = desc_.shore_origin.x + l.window.x + (static_cast<float>(b % kWaterShoreBlocks) + 0.5f) * size;
            const float z = desc_.shore_origin.y + l.window.y + (static_cast<float>(b / kWaterShoreBlocks) + 0.5f) * size;
            const float away_x = std::max(std::abs(camera.x - x) - half, 0.0f);
            const float away_z = std::max(std::abs(camera.z - z) - half, 0.0f);
            const float away = std::sqrt(away_x * away_x + away_z * away_z);
            if (away >= nearest) continue;
            const bool outside = away > 40.0f && std::any_of(sides.begin(), sides.end(), [&](const core::Vec4& p) {
                return p.x * x + p.y * level + p.z * z + p.w < -((std::abs(p.x) + std::abs(p.z)) * half + std::abs(p.y) * tall);
            });
            if (!outside) nearest = away;
        }
    }
    return nearest;
}

void WaterField::plan(const core::Vec3& camera, const core::Vec3& forward) {
    views_.clear();
    // La lamina de la arena: dos rejillas centradas en la camara, solo si llegan olas a alguna orilla.
    wash_window_ = {};
    if (device_ != nullptr && quality_ < 2 && coast_ < kWashReach && desc_.shore.w > -0.5f && desc_.shore.y > 0.004f &&
        std::any_of(desc_.shore_map.begin(), desc_.shore_map.end(), [](const WaterShoreLevel& l) { return l.window.w > 0.5f; })) {
        for (std::size_t l = 0; l < kWashCell.size(); ++l) {
            const float cell = kWashCell[l];
            const float half = 0.5f * cell * static_cast<float>(kWashSize);
            wash_window_[l] = core::Vec4{std::round((camera.x - desc_.shore_origin.x) / cell) * cell - half,
                                         std::round((camera.z - desc_.shore_origin.y) / cell) * cell - half, cell, 1.0f};
        }
    }
    if (device_ == nullptr || quality_ >= 2 || desc_.body < 0) {
        for (Window& w : windows_) w.valid = false;
        return;
    }
    core::Vec3 flat{forward.x, 0.0f, forward.z};
    flat = core::length(flat) > 1e-3f ? core::normalize(flat) : core::Vec3{0.0f, 0.0f, 0.0f};
    const core::Vec4 plane{desc_.level.x, desc_.level.y, desc_.level.z, 0.0f};
    std::uint64_t ground = 1469598103934665603ull;
    for (const WaterGroundLevel& level : desc_.ground) ground = (ground ^ (level.heights != nullptr ? level.version : 0u)) * 1099511628211ull;
    constexpr std::array<float, kMapLayers> kSnap = {0.5f, 8.0f, 64.0f};
    // Cada cuanto se rehacen aunque nada cambie (s): en segundos y no en frames, o
    // con el doble de FPS se pagarian el doble de veces.
    constexpr std::array<float, kMapLayers> kMaxAge = {0.0155f, 0.75f, 4.0f};
    constexpr std::array<float, kMapLayers> kGroundAge = {0.0155f, 0.2f, 0.5f};
    const auto clock = std::chrono::steady_clock::now();
    const float passed = std::clamp(std::chrono::duration<float>(clock - planned_).count(), 0.0f, 10.0f);
    planned_ = clock;
    bool slow = false;  // las dos grandes, nunca en el mismo frame (salvo al empezar)
    for (std::uint32_t l = 0; l < kMapLayers; ++l) {
        Window& w = windows_[l];
        w.age += passed;
        // Lejos del agua, el mapa cercano no se ve (y por encima, el siguiente tampoco).
        if (desc_.distance > (l == 0 ? 40.0f : l == 1 ? 500.0f : 3000.0f)) {
            w.valid = false;
            continue;
        }
        const float ahead = l == 0 ? 6.0f : 0.0f;
        const float half = kWindowSize[l] * 0.5f;
        const float cx = std::round((camera.x + flat.x * ahead) / kSnap[l]) * kSnap[l] - half;
        const float cz = std::round((camera.z + flat.z * ahead) / kSnap[l]) * kSnap[l] - half;
        const float moved = std::max(std::abs(cx - w.window.x), std::abs(cz - w.window.y));
        // El nivel del agua de antes y el de ahora en el centro.
        const float now = plane.x * camera.x + plane.y * camera.z + plane.z;
        const float then = w.plane.x * camera.x + w.plane.y * camera.z + w.plane.z;
        const bool changed = !w.valid || std::abs(now - then) > (l == 0 ? 0.002f : 0.05f) || map_body_ != desc_.body;
        const float max_age = l > 0 ? kMaxAge[l] : unseen_ ? 0.2f : quality_ > 0 ? 0.045f : kMaxAge[l];
        // Una barca que se mueve: su hueco seco va con ella (en la w del plano,
        // que nadie mas usa, la huella de donde estaban las barcas).
        const float boats = l < kSolidLayers ? hullMark(desc_.hulls, l == 0 ? 0.05f : 0.25f) : 0.0f;
        const bool sailed = w.plane.w != boats && w.age >= (l == 0 ? max_age : 0.1f);
        const bool due = changed || sailed || moved >= kSnap[l] * 0.99f || w.age >= max_age || (w.ground != ground && w.age >= kGroundAge[l]);
        if (!due || (l > 0 && slow && !changed)) continue;
        slow = slow || l > 0;
        w.valid = true;
        w.age = 0.0f;
        w.ground = ground;
        w.plane = plane;
        w.plane.w = boats;
        w.window = core::Vec4{cx, cz, kWindowSize[l] / static_cast<float>(kMapSize), 1.0f};
        MapView view;
        view.layer = l;
        view.window = w.window;
        view.plane = plane;
        view.range = core::Vec4{kMapAbove, kMapAbove + kMapBelow, 0.0f, 0.0f};
        // Desde arriba, con la profundidad medida desde el plano del agua (un
        // rio en cuesta sigue siendo "el nivel"): x del mapa = x, y = z.
        core::Mat4 m{};
        std::memset(&m, 0, sizeof(m));
        m.m[0][0] = 2.0f / kWindowSize[l];
        m.m[3][0] = -2.0f * cx / kWindowSize[l] - 1.0f;
        m.m[2][1] = 2.0f / kWindowSize[l];
        m.m[3][1] = -2.0f * cz / kWindowSize[l] - 1.0f;
        m.m[0][2] = plane.x / view.range.y;
        m.m[1][2] = -1.0f / view.range.y;
        m.m[2][2] = plane.y / view.range.y;
        m.m[3][2] = (plane.z + kMapAbove) / view.range.y;
        m.m[3][3] = 1.0f;
        view.view_projection = m;
        views_.push_back(view);
    }
    map_body_ = desc_.body;

    // --- Ondas: donde cae cada rejilla ---
    pending_step_ = fresh_ && desc_.steps > 0;
    fresh_ = false;
    // Con olas tambien: chocan con las rocas y los muros aunque no se mueva nada mas.
    const bool pushing = !desc_.sources.empty() || (waves_ > kWavesFrom && desc_.distance < kWavesReach);
    const float lasted = static_cast<float>(desc_.steps) * desc_.step_seconds;
    calm_ = pushing ? 0.0f : calm_ + lasted;
    // Las estelas: mientras quede alguna, todo sigue (y la rejilla lejana, solo entonces).
    const bool wakes = std::any_of(desc_.sources.begin(), desc_.sources.end(), [](const WaterRippleSource& s) { return s.wake > 0.02f; });
    far_calm_ = wakes ? 0.0f : far_calm_ + lasted;
    far_active_ = quality_ == 0 && far_calm_ < 4.0f * desc_.wake_seconds;
    // Sin que nadie vea el agua, a dormir: al volver empiezan en calma.
    constexpr float kUnseenSeconds = 5.0f;
    unseen_for_ = unseen_ ? unseen_for_ + passed : 0.0f;
    const bool asleep = unseen_for_ > kUnseenSeconds;
    if (ripple_body_ != desc_.body || asleep || (calm_ > 30.0f && far_calm_ > 4.0f * desc_.wake_seconds)) {
        ripples_active_ = false;
        if (ripple_body_ != desc_.body && !wakes) far_active_ = false;
        for (Grid& grid : grids_) grid.placed = false;
        ripple_body_ = desc_.body;
    }
    if (pushing && !asleep) ripples_active_ = true;
    if (ripples_active_ && pending_step_) {
        const float dt = static_cast<float>(desc_.steps) * desc_.step_seconds;
        drift_.x += desc_.drift.x * dt;
        drift_.y += desc_.drift.y * dt;
        // La deriva, siempre pequena (en celdas enteras no cambia nada).
        for (std::uint32_t l = 0; l < kRippleLevels; ++l) {
            grids_[l].shift_x = 0;
            grids_[l].shift_z = 0;
        }
        const float wrap = 64.0f * kRippleCell[1];
        const auto rebase = [&](float& value, std::int32_t Grid::*corner) {
            if (std::abs(value) < wrap) return;
            const float turns = value > 0.0f ? 1.0f : -1.0f;
            value -= turns * wrap;
            for (std::uint32_t l = 0; l < kRippleLevels; ++l) {
                grids_[l].*corner += static_cast<std::int32_t>(std::lround(turns * wrap / kRippleCell[l]));
            }
        };
        rebase(drift_.x, &Grid::corner_x);
        rebase(drift_.y, &Grid::corner_z);
        for (std::uint32_t l = 0; l < kRippleLevels; ++l) {
            Grid& grid = grids_[l];
            if (l == kFarRipples && !far_active_) {
                grid.placed = false;
                continue;
            }
            const float ahead = l == 0 ? 4.0f : l == 1 ? 8.0f : 24.0f;
            const float cell = kRippleCell[l];
            const auto corner = [&](float center, float offset) {
                return static_cast<std::int32_t>(std::lround((center - offset) / (cell * 8.0f))) * 8 - static_cast<std::int32_t>(kRippleSize / 2);
            };
            const std::int32_t x = corner(camera.x + flat.x * ahead, drift_.x);
            const std::int32_t z = corner(camera.z + flat.z * ahead, drift_.y);
            // Recien puesta: todo lo de antes cae fuera (en calma).
            grid.shift_x = grid.placed ? x - grid.corner_x : 1 << 20;
            grid.shift_z = grid.placed ? z - grid.corner_z : 1 << 20;
            grid.corner_x = x;
            grid.corner_z = z;
            grid.placed = true;
        }
    }
}

void WaterField::prepare(std::uint32_t frame) {
    if (device_ == nullptr || frame >= field_buffers_.size()) return;
    static thread_local GpuWaterField data;
    data = GpuWaterField{};
    for (std::uint32_t l = 0; l < kWaterGroundLevels; ++l) {
        const WaterGroundLevel& level = desc_.ground[l];
        if (level.heights == nullptr) continue;
        data.ground_corner[l][0] = level.corner_x;
        data.ground_corner[l][1] = level.corner_z;
        data.ground_corner[l][2] = 1;
        if (!views_.empty() && ground_uploaded_[frame][l] != level.version) {
            ground_buffers_[frame].write(level.heights, sizeof(float) * kGroundCells, sizeof(float) * kGroundCells * l);
            ground_uploaded_[frame][l] = level.version;
        }
    }
    const std::uint32_t hulls = static_cast<std::uint32_t>(std::min<std::size_t>(desc_.hulls.size(), kMaxHulls));
    for (std::uint32_t i = 0; i < hulls; ++i) {
        const WaterHull& h = desc_.hulls[i];
        data.hulls[i * 2] = core::Vec4{h.center.x, h.center.y, h.axis.x, h.axis.y};
        data.hulls[i * 2 + 1] = core::Vec4{h.half_u, h.half_v, h.bottom, h.lift};
    }
    const std::uint32_t sources = static_cast<std::uint32_t>(std::min<std::size_t>(desc_.sources.size(), kMaxSources));
    const float part = 1.0f / static_cast<float>(std::max(desc_.steps, 1u));
    for (std::uint32_t i = 0; i < sources; ++i) {
        const WaterRippleSource& s = desc_.sources[i];
        data.sources[i].center = core::Vec4{s.to.x, s.to.y, s.from.x, s.from.y};
        data.sources[i].shape = core::Vec4{s.axis.x, s.axis.y, s.half_u, s.half_v};
        data.sources[i].amount = core::Vec4{s.draft, s.sink * part, s.foam * part, s.coarse ? 1.0f : 0.0f};
        data.sources[i].wake = core::Vec4{s.wake, s.long_waves, 0.0f, 0.0f};
    }
    data.counts = core::Vec4{static_cast<float>(hulls), static_cast<float>(sources), desc_.blocks ? 1.0f : 0.0f, 0.0f};
    field_buffers_[frame].write(&data, sizeof(data));

    // El mapa de llegada de las olas de orilla, si ha cambiado.
    constexpr std::size_t kLayerBytes = sizeof(std::uint16_t) * 4 * kWaterShoreSize * kWaterShoreSize;
    for (std::uint32_t l = 0; l < kWaterShoreLevels; ++l) {
        const WaterShoreLevel& level = desc_.shore_map[l];
        if (level.texels == nullptr || level.window.w < 0.5f || shore_uploaded_[l] == level.version) continue;
        VulkanBuffer& buffer = shore_buffers_[frame];
        if (!*buffer.handle()) {
            buffer.create(*device_, kLayerBytes * 2 * kWaterShoreLevels, vk::BufferUsageFlagBits::eTransferSrc,
                          vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent, "agua: olas de orilla");
        }
        buffer.write(level.texels, kLayerBytes * 2, kLayerBytes * 2 * l);
        shore_uploaded_[l] = level.version;
        shore_copy_[l] = true;
    }
}

void WaterField::recordMaps(const vk::raii::CommandBuffer& cmd, std::uint32_t frame) {
    if (device_ == nullptr || frame >= maps_sets_.size()) return;
    recordShore(cmd, frame);
    recordWash(cmd, frame);
    if (views_.empty()) return;
    const auto readers = Stage::eVertexShader | Stage::eFragmentShader | Stage::eComputeShader;
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *maps_pass_.pipeline());
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *maps_pass_.layout(), 0, *maps_sets_[frame], nullptr);
    for (const MapView& view : views_) {
        GpuMapsPush push{};
        push.layer = view.layer;
        push.window = core::Vec4{view.window.x, view.window.y, view.window.z, view.objects ? 1.0f : 0.0f};
        push.plane = view.plane;
        const auto run = [&](std::uint32_t mode, std::int32_t step) {
            push.mode = mode;
            push.step = step;
            cmd.pushConstants<GpuMapsPush>(*maps_pass_.layout(), vk::ShaderStageFlagBits::eCompute, 0, push);
            cmd.dispatch(kMapSize / 8, kMapSize / 8, 1);
        };
        submitBarriers(cmd, {layoutBarrier(*scratch_.image, vk::ImageLayout::eGeneral, vk::ImageLayout::eGeneral, Stage::eComputeShader,
                                           Access::eShaderStorageRead | Access::eShaderStorageWrite, Stage::eComputeShader,
                                           Access::eShaderStorageRead | Access::eShaderStorageWrite, 0, 1, 0, 2),
                             layoutBarrier(*bed_.image, vk::ImageLayout::eGeneral, vk::ImageLayout::eGeneral, readers,
                                           Access::eShaderSampledRead, Stage::eComputeShader, Access::eShaderStorageWrite, 0, 1, view.layer, 1)});
        run(0, 0);
        push.read_layer = 0;
        const auto next = [&](std::uint32_t mode, std::int32_t step) {
            computeBarrier(cmd);
            run(mode, step);
            push.read_layer = 1u - push.read_layer;
        };
        if (view.layer < kSolidLayers) {
            for (const std::int32_t step : {16, 8, 4, 2, 1}) next(1, step);
        }
        const std::int32_t blur = view.layer == 1 ? 6 : view.layer == 2 ? 2 : 0;
        if (blur > 0) {
            next(2, blur);
            next(3, blur);
        }
        computeBarrier(cmd);
        run(4, 0);
        submitBarriers(cmd, {layoutBarrier(*bed_.image, vk::ImageLayout::eGeneral, vk::ImageLayout::eGeneral, Stage::eComputeShader,
                                           Access::eShaderStorageWrite, readers, Access::eShaderSampledRead, 0, 1, view.layer, 1)});
    }
}

void WaterField::recordRipples(const vk::raii::CommandBuffer& cmd, std::uint32_t frame) {
    if (device_ == nullptr || !ripples_active_ || !pending_step_ || quality_ >= 2 || frame >= ripples_sets_.size()) return;
    pending_step_ = false;
    const auto readers = Stage::eVertexShader | Stage::eFragmentShader;
    const vk::Image out = *ripples_.image;
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *ripples_pass_.pipeline());
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *ripples_pass_.layout(), 0, *ripples_sets_[frame], nullptr);
    submitBarriers(cmd, {layoutBarrier(*state_.image, vk::ImageLayout::eGeneral, vk::ImageLayout::eGeneral, Stage::eComputeShader,
                                       Access::eShaderStorageRead | Access::eShaderStorageWrite, Stage::eComputeShader,
                                       Access::eShaderStorageRead | Access::eShaderStorageWrite, 0, 1, 0, kRippleLevels * 2),
                         layoutBarrier(out, vk::ImageLayout::eShaderReadOnlyOptimal, vk::ImageLayout::eGeneral, readers, Access::eShaderSampledRead,
                                       Stage::eComputeShader, Access::eShaderStorageWrite, 0, 1, 0, kRippleLevels),
                         layoutBarrier(out, vk::ImageLayout::eShaderReadOnlyOptimal, vk::ImageLayout::eTransferDstOptimal, readers,
                                       Access::eShaderSampledRead, Stage::eBlit, Access::eTransferWrite, 1, kRippleMips - 1, 0, kRippleLevels)});
    const std::uint32_t steps = std::clamp(desc_.steps, 1u, 4u);
    for (std::uint32_t step = 0; step <= steps; ++step) {
        if (step > 0) computeBarrier(cmd);
        for (std::uint32_t l = 0; l < kRippleLevels; ++l) {
            Grid& grid = grids_[l];
            if (!grid.placed) continue;  // la lejana, sin estelas
            GpuRipplesPush push{};
            push.level = l;
            push.cell = kRippleCell[l];
            push.corner[0] = static_cast<float>(grid.corner_x) * push.cell + drift_.x;
            push.corner[1] = static_cast<float>(grid.corner_z) * push.cell + drift_.y;
            // Lo solido: el mapa de 32 m para la fina y el de 256 m para las otras.
            const std::uint32_t map = std::min(l, 1u);
            const Window& bed = windows_[map];
            if (bed.valid) {
                push.bed_corner[0] = bed.window.x;
                push.bed_corner[1] = bed.window.y;
                push.bed_scale = 1.0f / kWindowSize[map];
                push.bed_layer = static_cast<float>(map);
            }
            push.dt = desc_.step_seconds;
            push.damping = l == 0 ? 0.35f : l == 1 ? 0.18f : 0.10f;
            push.limit = l == 0 ? std::max(0.10f, std::min(0.12f * waves_, 0.2f)) : std::max(0.35f, 0.6f * waves_);
            push.radius = quality_ > 0 ? 4 : 6;
            if (step < steps) {
                push.mode = 0;
                push.read_layer = l * 2 + grid.current;
                push.write_layer = l * 2 + (1u - grid.current);
                push.shift[0] = step == 0 ? grid.shift_x : 0;
                push.shift[1] = step == 0 ? grid.shift_z : 0;
                push.part_from = static_cast<float>(step) / static_cast<float>(steps);
                push.part_to = static_cast<float>(step + 1) / static_cast<float>(steps);
                grid.current = 1u - grid.current;
            } else {
                push.mode = 1;
                push.read_layer = l * 2 + grid.current;
            }
            cmd.pushConstants<GpuRipplesPush>(*ripples_pass_.layout(), vk::ShaderStageFlagBits::eCompute, 0, push);
            cmd.dispatch(kRippleSize / 8, kRippleSize / 8, 1);
        }
    }
    // Mipmaps: la malla de lejos lee la media, no una muestra suelta.
    submitBarriers(cmd, {layoutBarrier(out, vk::ImageLayout::eGeneral, vk::ImageLayout::eTransferSrcOptimal, Stage::eComputeShader,
                                       Access::eShaderStorageWrite, Stage::eBlit, Access::eTransferRead, 0, 1, 0, kRippleLevels)});
    for (std::uint32_t m = 1; m < kRippleMips; ++m) {
        const std::int32_t src = static_cast<std::int32_t>(kRippleSize >> (m - 1));
        vk::ImageBlit2 region{};
        region.srcSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, m - 1, 0, kRippleLevels};
        region.srcOffsets[1] = vk::Offset3D{src, src, 1};
        region.dstSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, m, 0, kRippleLevels};
        region.dstOffsets[1] = vk::Offset3D{src / 2, src / 2, 1};
        vk::BlitImageInfo2 blit{};
        blit.srcImage = out;
        blit.srcImageLayout = vk::ImageLayout::eTransferSrcOptimal;
        blit.dstImage = out;
        blit.dstImageLayout = vk::ImageLayout::eTransferDstOptimal;
        blit.filter = vk::Filter::eLinear;
        blit.setRegions(region);
        cmd.blitImage2(blit);
        submitBarriers(cmd, {layoutBarrier(out, vk::ImageLayout::eTransferDstOptimal, vk::ImageLayout::eTransferSrcOptimal, Stage::eBlit,
                                           Access::eTransferWrite, Stage::eBlit, Access::eTransferRead, m, 1, 0, kRippleLevels)});
    }
    submitBarriers(cmd, {layoutBarrier(out, vk::ImageLayout::eTransferSrcOptimal, vk::ImageLayout::eShaderReadOnlyOptimal, Stage::eBlit,
                                       Access::eTransferRead | Access::eTransferWrite, readers, Access::eShaderSampledRead, 0, kRippleMips, 0,
                                       kRippleLevels)});
}

WaterFieldUniform WaterField::uniform() const {
    WaterFieldUniform u;
    if (device_ == nullptr) return u;
    u.shore = desc_.shore;
    u.shore_more = desc_.shore_more;
    for (std::uint32_t l = 0; l < kWaterShoreLevels; ++l) {
        // (lo que hay en la imagen: si este nivel no se ha subido, no vale)
        if (desc_.shore_map[l].version == shore_uploaded_[l]) u.shore_window[l] = desc_.shore_map[l].window;
        const core::Vec4& w = wash_window_[l];
        if (w.w > 0.5f) u.wash_window[l] = core::Vec4{w.x, w.y, 1.0f / (w.z * static_cast<float>(kWashSize)), 1.0f};
    }
    const float above = desc_.camera_above;
    // El cristal del objetivo a 13 cm: la mitad de la pantalla bajo el agua dura
    // unos 15 cm de camara, como con una carcasa de verdad.
    u.lens = core::Vec4{0.13f, std::abs(above) < kLensRange ? 1.0f : 0.0f, above, 0.0026f};
    if (desc_.body < 0) return u;
    u.level = core::Vec4{desc_.level.x, desc_.level.y, desc_.level.z, static_cast<float>(desc_.body)};
    for (std::uint32_t l = 0; l < kMapLayers; ++l) {
        const Window& w = windows_[l];
        u.bed_window[l] = core::Vec4{w.window.x, w.window.y, 1.0f / kWindowSize[l], w.valid ? 1.0f : 0.0f};
        u.bed_plane[l] = w.plane;
    }
    u.ripple.x = ripples_active_ && grids_[0].placed ? 1.0f : 0.0f;
    for (std::uint32_t l = 0; l < kRippleLevels; ++l) {
        if (!grids_[l].placed) continue;  // (z = 0: no se lee)
        const float cell = kRippleCell[l];
        u.ripple_window[l] = core::Vec4{static_cast<float>(grids_[l].corner_x) * cell + drift_.x,
                                        static_cast<float>(grids_[l].corner_z) * cell + drift_.y,
                                        1.0f / (cell * static_cast<float>(kRippleSize)), static_cast<float>(kRippleSize)};
    }
    return u;
}

vk::DescriptorImageInfo WaterField::rippleInfo() const {
    return vk::DescriptorImageInfo{*clamp_, *ripples_.sampled, vk::ImageLayout::eShaderReadOnlyOptimal};
}
vk::DescriptorImageInfo WaterField::bedInfo() const {
    return vk::DescriptorImageInfo{*clamp_, *bed_.sampled, vk::ImageLayout::eGeneral};
}
vk::DescriptorImageInfo WaterField::shoreInfo() const {
    return vk::DescriptorImageInfo{*nearest_, *shore_.sampled, vk::ImageLayout::eShaderReadOnlyOptimal};
}
vk::DescriptorImageInfo WaterField::washInfo() const {
    return vk::DescriptorImageInfo{*clamp_, *wash_.sampled, vk::ImageLayout::eGeneral};
}
vk::DescriptorImageInfo WaterField::foamInfo() const {
    return vk::DescriptorImageInfo{*repeat_, *foam_.sampled, vk::ImageLayout::eShaderReadOnlyOptimal};
}

}  // namespace cramion::gfx
