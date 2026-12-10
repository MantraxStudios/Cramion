#include "CramionFX/asset/ImageFile.h"

#include "CramionFX/core/Vfs.h"

#include <stb_image.h>
#include <stb_image_write.h>

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdio>
#include <fstream>

namespace cramion::asset {

namespace {

// El archivo entero, del paquete del juego o del disco (vfs: el juego
// exportado lee sus imagenes del .crpack sin sacarlas a disco).
bool readImageFile(const std::filesystem::path& file, std::vector<std::uint8_t>& bytes) {
    return vfs::readFile(file, bytes) && !bytes.empty() && bytes.size() <= static_cast<std::size_t>(INT_MAX);
}

// Reduccion por media de areas (cada pixel de destino promedia su caja).
void downscale(ImageRgba8& image, std::uint32_t max_size) {
    const std::uint32_t largest = std::max(image.width, image.height);
    if (max_size == 0 || largest <= max_size) return;
    const float scale = static_cast<float>(max_size) / static_cast<float>(largest);
    const std::uint32_t w = std::max(1u, static_cast<std::uint32_t>(std::lround(static_cast<float>(image.width) * scale)));
    const std::uint32_t h = std::max(1u, static_cast<std::uint32_t>(std::lround(static_cast<float>(image.height) * scale)));
    std::vector<std::uint8_t> out(static_cast<std::size_t>(w) * h * 4);
    for (std::uint32_t y = 0; y < h; ++y) {
        const std::uint32_t y0 = y * image.height / h;
        const std::uint32_t y1 = std::max(y0 + 1, (y + 1) * image.height / h);
        for (std::uint32_t x = 0; x < w; ++x) {
            const std::uint32_t x0 = x * image.width / w;
            const std::uint32_t x1 = std::max(x0 + 1, (x + 1) * image.width / w);
            std::uint32_t sum[4] = {0, 0, 0, 0};
            for (std::uint32_t sy = y0; sy < y1; ++sy) {
                const std::uint8_t* row = image.pixels.data() + (static_cast<std::size_t>(sy) * image.width + x0) * 4;
                for (std::uint32_t sx = x0; sx < x1; ++sx, row += 4) {
                    sum[0] += row[0];
                    sum[1] += row[1];
                    sum[2] += row[2];
                    sum[3] += row[3];
                }
            }
            const std::uint32_t count = (y1 - y0) * (x1 - x0);
            std::uint8_t* dst = out.data() + (static_cast<std::size_t>(y) * w + x) * 4;
            for (int c = 0; c < 4; ++c) dst[c] = static_cast<std::uint8_t>(sum[c] / count);
        }
    }
    image.width = w;
    image.height = h;
    image.pixels = std::move(out);
}

}  // namespace

bool loadImageRgba8(const std::filesystem::path& file, ImageRgba8& image, std::uint32_t max_size) {
    std::vector<std::uint8_t> bytes;
    if (!readImageFile(file, bytes)) return false;
    const int size = static_cast<int>(bytes.size());
    int width = 0;
    int height = 0;
    int channels = 0;
    const bool hdr = stbi_is_hdr_from_memory(bytes.data(), size) != 0;
    image = ImageRgba8{};
    if (hdr) {
        // Cielos HDR: Reinhard y gamma 2.2 para que la miniatura se parezca.
        float* data = stbi_loadf_from_memory(bytes.data(), size, &width, &height, &channels, 4);
        if (data == nullptr) return false;
        image.width = static_cast<std::uint32_t>(width);
        image.height = static_cast<std::uint32_t>(height);
        image.pixels.resize(static_cast<std::size_t>(width) * height * 4);
        for (std::size_t i = 0; i < static_cast<std::size_t>(width) * height; ++i) {
            for (int c = 0; c < 3; ++c) {
                const float v = data[i * 4 + c];
                const float mapped = std::pow(v / (1.0f + v), 1.0f / 2.2f);
                image.pixels[i * 4 + c] = static_cast<std::uint8_t>(std::clamp(mapped, 0.0f, 1.0f) * 255.0f);
            }
            image.pixels[i * 4 + 3] = 255;
        }
        stbi_image_free(data);
    } else {
        stbi_uc* data = stbi_load_from_memory(bytes.data(), size, &width, &height, &channels, 4);
        if (data == nullptr) return false;
        image.width = static_cast<std::uint32_t>(width);
        image.height = static_cast<std::uint32_t>(height);
        image.pixels.assign(data, data + static_cast<std::size_t>(width) * height * 4);
        stbi_image_free(data);
    }
    downscale(image, max_size);
    return true;
}

bool decodeImageRgba8(const std::uint8_t* data, std::size_t size, ImageRgba8& image) {
    image = ImageRgba8{};
    if (data == nullptr || size == 0) return false;
    int width = 0;
    int height = 0;
    int channels = 0;
    stbi_uc* pixels = stbi_load_from_memory(data, static_cast<int>(size), &width, &height, &channels, 4);
    if (pixels == nullptr) return false;
    image.width = static_cast<std::uint32_t>(width);
    image.height = static_cast<std::uint32_t>(height);
    image.pixels.assign(pixels, pixels + static_cast<std::size_t>(width) * height * 4);
    stbi_image_free(pixels);
    return true;
}

bool saveImagePng(const std::filesystem::path& file, const ImageRgba8& image) {
    if (image.width == 0 || image.height == 0 || image.pixels.size() < static_cast<std::size_t>(image.width) * image.height * 4) {
        return false;
    }
    // A memoria y luego al archivo: rutas con acentos (UTF-16 en Windows).
    std::vector<std::uint8_t> png;
    const auto write = [](void* context, void* data, int size) {
        auto* out = static_cast<std::vector<std::uint8_t>*>(context);
        out->insert(out->end(), static_cast<std::uint8_t*>(data), static_cast<std::uint8_t*>(data) + size);
    };
    if (stbi_write_png_to_func(write, &png, static_cast<int>(image.width), static_cast<int>(image.height), 4,
                               image.pixels.data(), static_cast<int>(image.width) * 4) == 0) {
        return false;
    }
    std::error_code error;
    std::filesystem::create_directories(file.parent_path(), error);
    const std::filesystem::path temp = file.wstring() + L".tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
        if (!out) return false;
    }
    // Se escribe aparte y se renombra: nadie lee un PNG a medias.
    std::filesystem::rename(temp, file, error);
    return !error;
}

bool loadImageGray16(const std::filesystem::path& file, ImageGray16& image) {
    std::vector<std::uint8_t> bytes;
    if (!readImageFile(file, bytes)) return false;
    int width = 0;
    int height = 0;
    int channels = 0;
    // stb pasa las de 8 bits a 16 (x257) y las de color a gris.
    stbi_us* data = stbi_load_16_from_memory(bytes.data(), static_cast<int>(bytes.size()), &width, &height, &channels, 1);
    image = ImageGray16{};
    if (data == nullptr) return false;
    image.width = static_cast<std::uint32_t>(width);
    image.height = static_cast<std::uint32_t>(height);
    image.pixels.assign(data, data + static_cast<std::size_t>(width) * height);
    stbi_image_free(data);
    return true;
}

}  // namespace cramion::asset
