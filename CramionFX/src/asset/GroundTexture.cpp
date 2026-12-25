#include "CramionFX/asset/GroundTexture.h"

#include "CramionFX/asset/ImageFile.h"
#include "CramionFX/asset/TextureCompression.h"
#include "CramionFX/core/Vfs.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <thread>

#include <stb_image.h>

namespace cramion::asset {

namespace {

float luma(const std::uint8_t* p) {
    return (0.3f * static_cast<float>(p[0]) + 0.59f * static_cast<float>(p[1]) + 0.11f * static_cast<float>(p[2])) / 255.0f;
}

// La claridad reducida a `cells` x `cells` (medias de cuadros).
std::vector<float> reduced(const std::vector<std::uint8_t>& rgba, std::uint32_t size, std::uint32_t cells) {
    std::vector<float> sum(static_cast<std::size_t>(cells) * cells, 0.0f);
    std::vector<float> count(sum.size(), 0.0f);
    for (std::uint32_t y = 0; y < size; ++y) {
        const std::uint32_t cy = y * cells / size;
        for (std::uint32_t x = 0; x < size; ++x) {
            const std::size_t at = static_cast<std::size_t>(cy) * cells + x * cells / size;
            sum[at] += luma(rgba.data() + (static_cast<std::size_t>(y) * size + x) * 4);
            count[at] += 1.0f;
        }
    }
    for (std::size_t i = 0; i < sum.size(); ++i) sum[i] /= std::max(count[i], 1.0f);
    return sum;
}

float deviation(const std::vector<float>& values) {
    double sum = 0.0;
    double squares = 0.0;
    for (const float v : values) {
        sum += v;
        squares += static_cast<double>(v) * v;
    }
    const double n = static_cast<double>(std::max<std::size_t>(values.size(), 1));
    return static_cast<float>(std::sqrt(std::max(squares / n - (sum / n) * (sum / n), 0.0)));
}

// Una imagen cualquiera a side x side: media de areas al reducir (nitida y sin
// dientes) y bilineal repitiendo los bordes al ampliar.
std::vector<std::uint8_t> squared(const ImageRgba8& image, std::uint32_t side) {
    std::vector<std::uint8_t> out(static_cast<std::size_t>(side) * side * 4);
    if (image.width == side && image.height == side) return image.pixels;
    struct Span {
        std::uint32_t first = 0;
        std::vector<float> weights;
    };
    const auto spans = [side](std::uint32_t from) {
        std::vector<Span> list(side);
        const float scale = static_cast<float>(from) / static_cast<float>(side);
        for (std::uint32_t i = 0; i < side; ++i) {
            Span& s = list[i];
            if (scale >= 1.0f) {
                const float a = static_cast<float>(i) * scale;
                const float b = a + scale;
                s.first = static_cast<std::uint32_t>(a);
                for (std::uint32_t k = s.first; static_cast<float>(k) < b - 1e-4f; ++k) {
                    s.weights.push_back((std::min(b, static_cast<float>(k + 1)) - std::max(a, static_cast<float>(k))) / scale);
                }
            } else {
                const float at = (static_cast<float>(i) + 0.5f) * scale - 0.5f;
                const float low = std::floor(at);
                s.first = static_cast<std::uint32_t>(static_cast<std::int64_t>(low) + from) % from;
                s.weights = {1.0f - (at - low), at - low};
            }
        }
        return list;
    };
    const std::vector<Span> columns = spans(image.width);
    const std::vector<Span> rows = spans(image.height);
    std::vector<float> line(static_cast<std::size_t>(image.height) * side * 4);
    for (std::uint32_t y = 0; y < image.height; ++y) {
        const std::uint8_t* source = image.pixels.data() + static_cast<std::size_t>(y) * image.width * 4;
        for (std::uint32_t x = 0; x < side; ++x) {
            float sum[4] = {};
            std::uint32_t at = columns[x].first;
            for (const float w : columns[x].weights) {
                for (std::size_t c = 0; c < 4; ++c) sum[c] += w * static_cast<float>(source[static_cast<std::size_t>(at) * 4 + c]);
                at = at + 1 == image.width ? 0 : at + 1;
            }
            std::memcpy(line.data() + (static_cast<std::size_t>(y) * side + x) * 4, sum, sizeof(sum));
        }
    }
    for (std::uint32_t y = 0; y < side; ++y) {
        for (std::uint32_t x = 0; x < side; ++x) {
            float sum[4] = {};
            std::uint32_t at = rows[y].first;
            for (const float w : rows[y].weights) {
                const float* p = line.data() + (static_cast<std::size_t>(at) * side + x) * 4;
                for (std::size_t c = 0; c < 4; ++c) sum[c] += w * p[c];
                at = at + 1 == image.height ? 0 : at + 1;
            }
            std::uint8_t* p = out.data() + (static_cast<std::size_t>(y) * side + x) * 4;
            for (std::size_t c = 0; c < 4; ++c) p[c] = static_cast<std::uint8_t>(std::clamp(sum[c] + 0.5f, 0.0f, 255.0f));
        }
    }
    return out;
}

// Los mips de un cuadrado (media de 2x2). `srgb`: el rgb, promediado en lineal
// (de lejos el suelo no se oscurece); si no, tal cual.
GroundMips mipChain(std::vector<std::uint8_t>&& base, std::uint32_t side, bool srgb) {
    static const std::array<float, 256> kLinear = [] {
        std::array<float, 256> table{};
        for (std::size_t i = 0; i < table.size(); ++i) table[i] = std::pow(static_cast<float>(i) / 255.0f, 2.2f);
        return table;
    }();
    GroundMips mips;
    mips.push_back(std::move(base));
    while (side > 1) {
        const std::vector<std::uint8_t>& source = mips.back();
        const std::uint32_t next = side / 2;
        std::vector<std::uint8_t> level(static_cast<std::size_t>(next) * next * 4);
        for (std::uint32_t y = 0; y < next; ++y) {
            const std::uint8_t* a = source.data() + static_cast<std::size_t>(2 * y) * side * 4;
            const std::uint8_t* b = a + static_cast<std::size_t>(side) * 4;
            std::uint8_t* out = level.data() + static_cast<std::size_t>(y) * next * 4;
            for (std::uint32_t x = 0; x < next; ++x, a += 8, b += 8, out += 4) {
                for (std::size_t c = 0; c < 4; ++c) {
                    if (srgb && c < 3) {
                        const float mean = (kLinear[a[c]] + kLinear[a[c + 4]] + kLinear[b[c]] + kLinear[b[c + 4]]) * 0.25f;
                        out[c] = static_cast<std::uint8_t>(std::pow(mean, 1.0f / 2.2f) * 255.0f + 0.5f);
                    } else {
                        out[c] = static_cast<std::uint8_t>((a[c] + a[c + 4] + b[c] + b[c + 4] + 2) / 4);
                    }
                }
            }
        }
        mips.push_back(std::move(level));
        side = next;
    }
    return mips;
}

// Una rejilla de `n` x `n` medias, leida suave en cada pixel de un cuadrado de
// `side` que se repite.
class SoftGrid {
public:
    SoftGrid(std::uint32_t side, std::uint32_t n) : n_(n), at_(side) {
        for (std::uint32_t i = 0; i < side; ++i) {
            const float f = (static_cast<float>(i) + 0.5f) / static_cast<float>(side) * static_cast<float>(n) - 0.5f;
            const float low = std::floor(f);
            at_[i].a = static_cast<std::uint32_t>(static_cast<std::int32_t>(low) + static_cast<std::int32_t>(n)) % n;
            at_[i].b = (at_[i].a + 1) % n;
            const float t = f - low;
            at_[i].t = t * t * (3.0f - 2.0f * t);
        }
    }
    float at(const std::vector<float>& cells, std::uint32_t x, std::uint32_t y) const {
        const float* above = cells.data() + static_cast<std::size_t>(at_[y].a) * n_;
        const float* below = cells.data() + static_cast<std::size_t>(at_[y].b) * n_;
        const float top = above[at_[x].a] + (above[at_[x].b] - above[at_[x].a]) * at_[x].t;
        const float bottom = below[at_[x].a] + (below[at_[x].b] - below[at_[x].a]) * at_[x].t;
        return top + (bottom - top) * at_[y].t;
    }

private:
    struct Lerp {
        std::uint32_t a = 0;
        std::uint32_t b = 0;
        float t = 0.0f;
    };
    std::uint32_t n_;
    std::vector<Lerp> at_;
};

constexpr std::uint32_t kBlotchCells = 8;

// Sin las manchas grandes de la foto (lo que no cabe en la octava parte): cada
// trozo ensena un sitio distinto y con ellas uno sale claro y el de al lado
// oscuro, con la junta a la vista. Las manchas del suelo las pone el shader.
void flattenBlotches(std::vector<std::uint8_t>& rgba, std::uint32_t side) {
    const std::vector<float> blotches = reduced(rgba, side, kBlotchCells);
    double sum = 0.0;
    for (const float b : blotches) sum += b;
    const float mean = static_cast<float>(sum / static_cast<double>(blotches.size()));
    if (mean < 0.01f || deviation(blotches) < 0.006f) return;
    const SoftGrid grid(side, kBlotchCells);
    for (std::uint32_t y = 0; y < side; ++y) {
        for (std::uint32_t x = 0; x < side; ++x) {
            std::uint8_t* p = rgba.data() + (static_cast<std::size_t>(y) * side + x) * 4;
            const float k = 1.0f + (std::clamp(mean / std::max(grid.at(blotches, x, y), 0.02f), 0.5f, 2.0f) - 1.0f) * 0.8f;
            for (std::size_t c = 0; c < 3; ++c) p[c] = static_cast<std::uint8_t>(std::clamp(static_cast<float>(p[c]) * k + 0.5f, 0.0f, 255.0f));
        }
    }
}

// Un suelo que se repite no puede estar inclinado: la pendiente media de su
// normal (las hay de 30 grados, en mapas mal guardados) y casi toda la de sus
// ondas grandes se quitan. Girados al azar, unos trozos mirarian al sol y otros no.
void levelNormals(std::vector<std::uint8_t>& rgba, std::uint32_t side) {
    const std::size_t pixels = static_cast<std::size_t>(side) * side;
    std::vector<float> slope_x(pixels);
    std::vector<float> slope_y(pixels);
    std::vector<float> cells_x(static_cast<std::size_t>(kBlotchCells) * kBlotchCells, 0.0f);
    std::vector<float> cells_y(cells_x.size(), 0.0f);
    std::vector<float> count(cells_x.size(), 0.0f);
    double mean_x = 0.0;
    double mean_y = 0.0;
    for (std::uint32_t y = 0; y < side; ++y) {
        for (std::uint32_t x = 0; x < side; ++x) {
            const std::size_t i = static_cast<std::size_t>(y) * side + x;
            const float nx = static_cast<float>(rgba[i * 4]) / 127.5f - 1.0f;
            const float ny = static_cast<float>(rgba[i * 4 + 1]) / 127.5f - 1.0f;
            const float nz = std::max(std::sqrt(std::max(1.0f - nx * nx - ny * ny, 0.0f)), 0.1f);
            slope_x[i] = nx / nz;
            slope_y[i] = ny / nz;
            const std::size_t cell = static_cast<std::size_t>(y * kBlotchCells / side) * kBlotchCells + x * kBlotchCells / side;
            cells_x[cell] += slope_x[i];
            cells_y[cell] += slope_y[i];
            count[cell] += 1.0f;
            mean_x += slope_x[i];
            mean_y += slope_y[i];
        }
    }
    const float tilt_x = static_cast<float>(mean_x / static_cast<double>(pixels));
    const float tilt_y = static_cast<float>(mean_y / static_cast<double>(pixels));
    for (std::size_t c = 0; c < cells_x.size(); ++c) {
        cells_x[c] = tilt_x + (cells_x[c] / std::max(count[c], 1.0f) - tilt_x) * 0.8f;
        cells_y[c] = tilt_y + (cells_y[c] / std::max(count[c], 1.0f) - tilt_y) * 0.8f;
    }
    const SoftGrid grid(side, kBlotchCells);
    for (std::uint32_t y = 0; y < side; ++y) {
        for (std::uint32_t x = 0; x < side; ++x) {
            const std::size_t i = static_cast<std::size_t>(y) * side + x;
            const float sx = slope_x[i] - grid.at(cells_x, x, y);
            const float sy = slope_y[i] - grid.at(cells_y, x, y);
            const float k = 1.0f / std::sqrt(sx * sx + sy * sy + 1.0f);
            rgba[i * 4] = static_cast<std::uint8_t>(std::clamp((sx * k + 1.0f) * 127.5f + 0.5f, 0.0f, 255.0f));
            rgba[i * 4 + 1] = static_cast<std::uint8_t>(std::clamp((sy * k + 1.0f) * 127.5f + 0.5f, 0.0f, 255.0f));
        }
    }
}

bool readImage(const std::filesystem::path& file, ImageRgba8& image) {
    if (file.empty()) return false;
    if (loadImageRgba8(file, image) && image.width > 0 && image.height > 0) return true;
    std::cerr << "[Terreno] No se pudo leer " << file.string() << "\n";
    return false;
}

constexpr std::uint32_t kGroundMagic = 0x4C455553u;  // "SUEL"
// Sube al cambiar como se prepara una lamina: las de antes no valen.
constexpr std::uint32_t kGroundVersion = 1;

struct GroundHeader {
    std::uint32_t magic = kGroundMagic;
    std::uint32_t version = kGroundVersion;
    std::uint64_t key = 0;
    std::uint32_t color_side = 0;
    std::uint32_t detail_side = 0;
    std::uint32_t flags = 0;  // 1 = color, 2 = normal, 4 = superficie
    float info[7] = {};       // media (4), contraste de lejos, giro y direccion
};

}  // namespace

GroundTextureInfo analyzeGroundTexture(const std::vector<std::uint8_t>& rgba, std::uint32_t size) {
    GroundTextureInfo info;
    const std::size_t pixels = static_cast<std::size_t>(size) * size;
    if (size < 4 || rgba.size() < pixels * 4) return info;
    std::array<double, 4> sum{};
    for (std::size_t p = 0; p < pixels; ++p) {
        for (std::size_t c = 0; c < 4; ++c) sum[c] += rgba[p * 4 + c];
    }
    for (std::size_t c = 0; c < 4; ++c) info.mean[c] = static_cast<float>(sum[c] / (255.0 * static_cast<double>(pixels)));

    // Contraste: el de la foto (a 256 de lado, como se ve cerca) y el que le
    // queda cuando toda ella son 40 pixeles.
    const std::uint32_t side = std::min(size, 256u);
    const std::vector<float> near_view = reduced(rgba, size, side);
    const float full = deviation(near_view);
    const float far_view = deviation(reduced(rgba, size, std::min(size, 40u)));
    info.far_gain = std::clamp(0.8f * full / std::max(far_view, 1e-4f), 0.9f, 2.4f);

    // Direccion: el tensor de estructura de toda la imagen (cuanto mas parecidos
    // sean todos los gradientes, mas a rayas esta).
    double xx = 0.0;
    double yy = 0.0;
    double xy = 0.0;
    for (std::uint32_t y = 0; y < side; ++y) {
        for (std::uint32_t x = 0; x < side; ++x) {
            const auto at = [&](std::uint32_t px, std::uint32_t py) {
                return static_cast<double>(near_view[static_cast<std::size_t>(py % side) * side + px % side]);
            };
            const double dx = at(x + 1, y) - at(x + side - 1, y);
            const double dy = at(x, y + 1) - at(x, y + side - 1);
            xx += dx * dx;
            yy += dy * dy;
            xy += dx * dy;
        }
    }
    const double energy = xx + yy;
    info.direction = energy > 1e-9 ? static_cast<float>(std::sqrt((xx - yy) * (xx - yy) + 4.0 * xy * xy) / energy) : 0.0f;
    const float t = std::clamp((info.direction - 0.16f) / 0.14f, 0.0f, 1.0f);
    const float striped = t * t * (3.0f - 2.0f * t);
    info.spin = 3.14159265f + (0.16f - 3.14159265f) * striped;
    return info;
}

bool hasAlphaDetail(const std::vector<std::uint8_t>& rgba) {
    std::uint8_t low = 255;
    std::uint8_t high = 0;
    for (std::size_t p = 3; p < rgba.size(); p += 4) {
        low = std::min(low, rgba[p]);
        high = std::max(high, rgba[p]);
        if (high - low > 6) return true;
    }
    return false;
}

void heightFromLuminance(std::vector<std::uint8_t>& rgba, std::uint32_t size) {
    const std::size_t pixels = static_cast<std::size_t>(size) * size;
    if (size < 4 || rgba.size() < pixels * 4) return;
    const std::uint32_t n = std::min(size, 16u);
    const std::vector<float> blotches = reduced(rgba, size, n);
    const SoftGrid grid(size, n);
    std::vector<float> height(pixels);
    for (std::uint32_t y = 0; y < size; ++y) {
        for (std::uint32_t x = 0; x < size; ++x) {
            const std::size_t p = static_cast<std::size_t>(y) * size + x;
            height[p] = luma(rgba.data() + p * 4) - grid.at(blotches, x, y);
        }
    }
    const float spread = std::max(deviation(height), 1e-4f);
    for (std::size_t p = 0; p < pixels; ++p) {
        rgba[p * 4 + 3] = static_cast<std::uint8_t>(std::clamp(0.5f + height[p] / spread * 0.2f, 0.0f, 1.0f) * 255.0f + 0.5f);
    }
}

GroundSourceSide groundSourceSide(const GroundSliceFiles& files) {
    const auto side = [](const std::filesystem::path& file) -> std::uint32_t {
        std::vector<std::uint8_t> bytes;
        if (file.empty() || !vfs::readFile(file, bytes) || bytes.empty()) return 0;
        int width = 0;
        int height = 0;
        int channels = 0;
        if (stbi_info_from_memory(bytes.data(), static_cast<int>(bytes.size()), &width, &height, &channels) == 0) return 0;
        return static_cast<std::uint32_t>(std::max({width, height, 0}));
    };
    GroundSourceSide out;
    out.color = side(files.color);
    out.detail = std::max(side(files.normal), side(files.surface));
    return out;
}

GroundSlice loadGroundSlice(const GroundSliceFiles& files, std::uint32_t color_side, std::uint32_t detail_side) {
    GroundSlice slice;
    slice.color_side = color_side;
    slice.detail_side = detail_side;
    ImageRgba8 image;
    ImageRgba8 surface;
    slice.has_surface = readImage(files.surface, surface);

    std::vector<std::uint8_t> color;
    slice.has_color = readImage(files.color, image);
    if (slice.has_color) {
        color = squared(image, color_side);
    } else {
        color.assign(static_cast<std::size_t>(color_side) * color_side * 4, 255);
    }
    // La altura, en el alfa.
    const auto heightFrom = [&](const ImageRgba8& source, std::size_t channel) {
        const std::vector<std::uint8_t> height = squared(source, color_side);
        for (std::size_t p = 0; p + 3 < color.size(); p += 4) color[p + 3] = height[p + channel];
    };
    if (readImage(files.height, image)) {
        heightFrom(image, 0);
    } else if (slice.has_surface) {
        heightFrom(surface, 2);
    } else if (slice.has_color && !hasAlphaDetail(color)) {
        heightFromLuminance(color, color_side);
    }
    if (slice.has_color) flattenBlotches(color, color_side);
    slice.info = analyzeGroundTexture(color, color_side);
    slice.color = mipChain(std::move(color), color_side, true);
    if (slice.has_color) {
        // La media, la que de verdad queda a lo lejos: la del mip de un pixel.
        const std::vector<std::uint8_t>& last = slice.color.back();
        for (std::size_t c = 0; c < 4; ++c) slice.info.mean[c] = static_cast<float>(last[c]) / 255.0f;
    }

    std::vector<std::uint8_t> detail;
    slice.has_normal = readImage(files.normal, image);
    if (slice.has_normal) {
        detail = squared(image, detail_side);
        levelNormals(detail, detail_side);
    } else {
        detail.assign(static_cast<std::size_t>(detail_side) * detail_side * 4, 128);
    }
    if (slice.has_surface) {
        const std::vector<std::uint8_t> maps = squared(surface, detail_side);
        for (std::size_t p = 0; p + 3 < detail.size(); p += 4) {
            detail[p + 2] = maps[p + 1];
            detail[p + 3] = maps[p];
        }
    } else {
        for (std::size_t p = 0; p + 3 < detail.size(); p += 4) {
            detail[p + 2] = 255;
            detail[p + 3] = 255;
        }
    }
    slice.detail = mipChain(std::move(detail), detail_side, false);
    return slice;
}

bool compressGroundSlice(GroundSlice& slice, unsigned threads, const std::atomic<bool>& stop) {
    if (slice.compressed) return true;
    const auto pack = [&](GroundMips& mips, std::uint32_t side) {
        for (std::vector<std::uint8_t>& level : mips) {
            if (stop.load()) return false;
            level = encodeBc7Level(level.data(), side, side, threads);
            side = std::max(side / 2, 1u);
        }
        return true;
    };
    if (!pack(slice.color, slice.color_side) || !pack(slice.detail, slice.detail_side)) return false;
    slice.compressed = true;
    return true;
}

std::uint64_t groundSliceKey(const GroundSliceFiles& files, std::uint32_t color_side, std::uint32_t detail_side) {
    std::uint64_t key = 1469598103934665603ull ^ kGroundVersion;
    const auto mix = [&key](std::uint64_t value) { key = (key ^ value) * 1099511628211ull ^ (key >> 29); };
    mix(color_side);
    mix(detail_side);
    for (const std::filesystem::path* file : {&files.color, &files.normal, &files.surface, &files.height}) {
        if (file->empty()) {
            mix(0x5Au);
            continue;
        }
        std::vector<std::uint8_t> bytes;
        if (!vfs::readFile(*file, bytes)) return 0;
        mix(bytes.size());
        const std::size_t words = bytes.size() / 8;
        for (std::size_t i = 0; i < words; ++i) {
            std::uint64_t word = 0;
            std::memcpy(&word, bytes.data() + i * 8, 8);
            mix(word);
        }
        for (std::size_t i = words * 8; i < bytes.size(); ++i) mix(bytes[i]);
    }
    return key != 0 ? key : 1;
}

std::filesystem::path groundCacheFile(std::uint64_t key) { return userTextureCachePath("suelo", key); }

std::uint32_t groundMipCount(std::uint32_t side) { return static_cast<std::uint32_t>(std::bit_width(side)); }

std::size_t groundMipBytes(std::uint32_t side, bool compressed) {
    std::size_t bytes = 0;
    for (std::uint32_t mip = groundMipCount(side); mip > 0; --mip) {
        const std::size_t blocks = (side + 3) / 4;
        bytes += compressed ? blocks * blocks * 16 : static_cast<std::size_t>(side) * side * 4;
        side = std::max(side / 2, 1u);
    }
    return bytes;
}

bool readGroundCache(const std::filesystem::path& file, std::uint64_t key, GroundSlice& slice) {
    if (file.empty() || key == 0) return false;
    std::error_code ec;
    const std::uintmax_t bytes = std::filesystem::file_size(file, ec);
    if (ec) return false;
    std::ifstream in(file, std::ios::binary);
    GroundHeader header;
    in.read(reinterpret_cast<char*>(&header), sizeof(header));
    if (!in || header.magic != kGroundMagic || header.version != kGroundVersion || header.key != key || header.color_side == 0 ||
        header.color_side > 8192 || header.detail_side == 0 || header.detail_side > 8192 ||
        bytes != sizeof(header) + groundMipBytes(header.color_side, true) + groundMipBytes(header.detail_side, true)) {
        return false;
    }
    GroundSlice out;
    out.color_side = header.color_side;
    out.detail_side = header.detail_side;
    out.has_color = (header.flags & 1u) != 0;
    out.has_normal = (header.flags & 2u) != 0;
    out.has_surface = (header.flags & 4u) != 0;
    out.compressed = true;
    std::copy(header.info, header.info + 4, out.info.mean.begin());
    out.info.far_gain = header.info[4];
    out.info.spin = header.info[5];
    out.info.direction = header.info[6];
    const auto read = [&in](GroundMips& mips, std::uint32_t side) {
        for (std::uint32_t mip = groundMipCount(side); mip > 0; --mip) {
            const std::size_t blocks = (side + 3) / 4;
            std::vector<std::uint8_t> level(blocks * blocks * 16);
            in.read(reinterpret_cast<char*>(level.data()), static_cast<std::streamsize>(level.size()));
            mips.push_back(std::move(level));
            side = std::max(side / 2, 1u);
        }
    };
    read(out.color, out.color_side);
    read(out.detail, out.detail_side);
    if (!in) return false;
    slice = std::move(out);
    return true;
}

bool writeGroundCache(const std::filesystem::path& file, std::uint64_t key, const GroundSlice& slice) {
    if (file.empty() || key == 0 || !slice.compressed) return false;
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    // A un archivo aparte y de golpe a su sitio: otro motor abierto a la vez no
    // lee uno a medias.
    std::filesystem::path part = file;
    part += "." + std::to_string(std::hash<std::thread::id>{}(std::this_thread::get_id())) + ".tmp";
    {
        std::ofstream out(part, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        GroundHeader header;
        header.key = key;
        header.color_side = slice.color_side;
        header.detail_side = slice.detail_side;
        header.flags = (slice.has_color ? 1u : 0u) | (slice.has_normal ? 2u : 0u) | (slice.has_surface ? 4u : 0u);
        std::copy(slice.info.mean.begin(), slice.info.mean.end(), header.info);
        header.info[4] = slice.info.far_gain;
        header.info[5] = slice.info.spin;
        header.info[6] = slice.info.direction;
        out.write(reinterpret_cast<const char*>(&header), sizeof(header));
        for (const GroundMips* mips : {&slice.color, &slice.detail}) {
            for (const std::vector<std::uint8_t>& level : *mips) {
                out.write(reinterpret_cast<const char*>(level.data()), static_cast<std::streamsize>(level.size()));
            }
        }
        if (!out) {
            out.close();
            std::filesystem::remove(part, ec);
            return false;
        }
    }
    std::filesystem::rename(part, file, ec);
    if (ec) {
        std::filesystem::remove(part, ec);
        return false;
    }
    return true;
}

}  // namespace cramion::asset
