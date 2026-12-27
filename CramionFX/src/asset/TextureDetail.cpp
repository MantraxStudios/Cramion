#include "CramionFX/asset/TextureDetail.h"

#include "CramionFX/asset/TextureCompression.h"
#include "CramionFX/core/Vfs.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <unordered_map>

namespace cramion::asset {

using core::Mat4;
using core::Vec2;
using core::Vec3;

namespace {

// Triangulos que se miran de cada material (repartidos por toda su malla).
constexpr std::size_t kSampledTriangles = 256;
// La parte de la superficie que puede tener menos texeles de los que se cuentan:
// un par de triangulos con la UV estirada no obligan a guardar la textura entera.
constexpr float kLowShare = 0.1f;
// Mas estirada que esto no se cuenta (el filtro anisotropico no llega mas alla).
constexpr float kMaxStretch = 8.0f;
// Un material que decide sus UV en su shader (.crshader): no se sabe cuanta
// textura cubre un metro. Como antes: con 400 pixeles de radio, entera.
constexpr float kUnknownTexels = 800.0f;

// Cuanta textura (su lado mayor = 1) cubre una unidad de la malla en la
// direccion en que menos cubre: la que decide el mip con filtro anisotropico.
// 0 = sin UV (un color plano de una paleta); < 0 = triangulo sin area.
float uvPerUnit(const SkinnedVertex& a, const SkinnedVertex& b, const SkinnedVertex& c, const Vec2& scale,
                float& area) {
    const Vec3 e1 = b.position - a.position;
    const Vec3 e2 = c.position - a.position;
    area = core::length(core::cross(e1, e2)) * 0.5f;
    const float base = core::length(e1);
    if (!(area > 1e-14f) || !(base > 1e-9f)) return -1.0f;
    // El triangulo en su plano: e1 = (base, 0), e2 = (x, y).
    const float x = core::dot(e1, e2) / base;
    const float y = 2.0f * area / base;
    const float u1 = (b.uv.x - a.uv.x) * scale.x, v1 = (b.uv.y - a.uv.y) * scale.y;
    const float u2 = (c.uv.x - a.uv.x) * scale.x, v2 = (c.uv.y - a.uv.y) * scale.y;
    // Lo que cambia la UV por unidad en cada eje del plano.
    const float ux = u1 / base, vx = v1 / base;
    const float uy = (u2 - ux * x) / y, vy = (v2 - vx * x) / y;
    // Valores singulares de [ux uy; vx vy].
    const float sum = ux * ux + uy * uy + vx * vx + vy * vy;
    const float det = std::abs(ux * vy - uy * vx);
    const float root = std::sqrt(std::max(sum * sum - 4.0f * det * det, 0.0f));
    const float high = std::sqrt(std::max((sum + root) * 0.5f, 0.0f));
    const float low = high > 0.0f ? det / high : 0.0f;
    return std::isfinite(high) ? std::max(low, high / kMaxStretch) : -1.0f;
}

struct MaterialTriangles {
    std::vector<const SubMesh*> submeshes;
    std::size_t triangles = 0;
};

// De los triangulos de un material: la densidad que supera casi toda su
// superficie. `scale`: tiling por la forma de la imagen. 0 = paleta.
float lowDensity(const ModelData& model, const MaterialTriangles& material, const Vec2& scale) {
    const std::vector<SkinnedVertex>& vertices = model.vertices.get();
    const std::vector<std::uint32_t>& indices = model.indices.get();
    std::vector<std::pair<float, float>> samples;  // densidad, area
    samples.reserve(kSampledTriangles + 8);
    const std::size_t step = std::max<std::size_t>(material.triangles / kSampledTriangles, 1);
    std::size_t next = step / 2;
    std::size_t passed = 0;
    float total = 0.0f;
    float flat = 0.0f;
    for (const SubMesh* submesh : material.submeshes) {
        const std::size_t count = submesh->index_count / 3;
        for (; next < passed + count; next += step) {
            const std::size_t first = submesh->first_index + (next - passed) * 3;
            if (first + 2 >= indices.size()) break;
            const std::uint32_t i0 = indices[first], i1 = indices[first + 1], i2 = indices[first + 2];
            if (std::max({i0, i1, i2}) >= vertices.size()) continue;
            float area = 0.0f;
            const float density = uvPerUnit(vertices[i0], vertices[i1], vertices[i2], scale, area);
            if (density < 0.0f) continue;
            total += area;
            if (density <= 1e-7f) {
                flat += area;
            } else {
                samples.emplace_back(density, area);
            }
        }
        passed += count;
    }
    if (samples.empty() || flat > total * 0.5f) return 0.0f;
    std::sort(samples.begin(), samples.end());
    float skip = (total - flat) * kLowShare;
    for (const auto& [density, area] : samples) {
        skip -= area;
        if (skip <= 0.0f) return density;
    }
    return samples.back().first;
}

std::mutex g_sizes_mutex;
std::unordered_map<std::string, TextureSize>& knownSizes() {
    static std::unordered_map<std::string, TextureSize> sizes;
    return sizes;
}

// Con el tamano maximo de texturas (calidad) en la clave: cambia lo que se sube.
std::string sizeKey(const TextureData& texture) {
    return texture.source_path + "|" + std::to_string(maxTextureSize());
}

}  // namespace

TextureDetail textureDetail(const ModelData& model, const std::vector<TextureSize>& sizes) {
    TextureDetail detail;
    detail.keep.assign(model.textures.size(), 0);
    if (model.vertices.empty()) return detail;
    detail.box_min = detail.box_max = model.vertices[0].position;
    for (const SkinnedVertex& v : model.vertices.get()) {
        detail.box_min = Vec3{std::min(detail.box_min.x, v.position.x), std::min(detail.box_min.y, v.position.y),
                              std::min(detail.box_min.z, v.position.z)};
        detail.box_max = Vec3{std::max(detail.box_max.x, v.position.x), std::max(detail.box_max.y, v.position.y),
                              std::max(detail.box_max.z, v.position.z)};
    }
    detail.radius = core::length(detail.box_max - detail.box_min) * 0.5f;
    if (model.textures.empty() || !(detail.radius > 0.0f)) return detail;

    std::vector<MaterialTriangles> materials(model.materials.size());
    for (const SubMesh& submesh : model.submeshes) {
        if (submesh.material >= materials.size() || submesh.index_count < 3) continue;
        materials[submesh.material].submeshes.push_back(&submesh);
        materials[submesh.material].triangles += submesh.index_count / 3;
    }

    // Texeles de cada textura en el radio: los del material que menos la repite.
    // -1 = nadie la usa; 0 = paleta (entera siempre).
    std::vector<float> texels(model.textures.size(), -1.0f);
    for (std::size_t m = 0; m < materials.size(); ++m) {
        if (materials[m].triangles == 0) continue;
        const MaterialData& material = model.materials[m];
        const bool own_shader = material.surface_shader >= 0;
        std::vector<std::pair<float, float>> done;  // forma de la imagen -> densidad
        const auto use = [&](std::int32_t index) {
            if (index < 0 || static_cast<std::size_t>(index) >= model.textures.size()) return;
            const auto t = static_cast<std::size_t>(index);
            TextureSize size = t < sizes.size() ? sizes[t] : TextureSize{};
            if (size.width == 0 || size.height == 0) size = TextureSize{2048, 2048};
            const float side = static_cast<float>(std::max(size.width, size.height));
            const float aspect = static_cast<float>(size.width) / static_cast<float>(size.height);
            float density = -1.0f;
            for (const auto& [known, value] : done) {
                if (std::abs(known - aspect) < 0.01f * aspect) density = value;
            }
            if (density < 0.0f) {
                const Vec2 scale{std::abs(material.uv_scale.x) * static_cast<float>(size.width) / side,
                                 std::abs(material.uv_scale.y) * static_cast<float>(size.height) / side};
                density = lowDensity(model, materials[m], scale);
                done.emplace_back(aspect, density);
            }
            float across = density * side * detail.radius;
            if (own_shader) across = across > 0.0f ? std::min(across, kUnknownTexels) : kUnknownTexels;
            texels[t] = texels[t] < 0.0f ? across : std::min(texels[t], across);
        };
        use(material.albedo_texture);
        use(material.normal_texture);
        use(material.metallic_roughness_texture);
        use(material.occlusion_texture);
        use(material.emissive_texture);
        for (const std::int32_t texture : material.surface_textures) use(texture);
    }
    for (const float t : texels) detail.texels = std::max(detail.texels, t);
    if (!(detail.texels > 0.0f)) {
        detail.texels = 0.0f;
        return detail;
    }
    for (std::size_t t = 0; t < texels.size(); ++t) {
        if (texels[t] < 0.0f) continue;  // no se ve en ningun material: como la mas densa
        const float levels = texels[t] > 0.0f ? std::log2(detail.texels / texels[t]) : 255.0f;
        // (Con algo de manga: 1,1 niveles son 1.)
        detail.keep[t] = static_cast<std::uint8_t>(std::clamp(std::ceil(levels - 0.15f), 0.0f, 255.0f));
    }
    return detail;
}

TextureSize textureSize(const TextureData& texture) {
    if (!isLazyTexture(texture)) return TextureSize{texture.width, texture.height};
    const std::string key = sizeKey(texture);
    {
        const std::lock_guard<std::mutex> lock(g_sizes_mutex);
        const auto it = knownSizes().find(key);
        if (it != knownSizes().end()) return it->second;
    }
    // La cabecera de su DDS en la cache de texturas ("DDS ", 124 bytes: alto y
    // ancho en los bytes 12 y 16).
    TextureSize size;
    const std::uint64_t cache = lazyTextureKey(texture);
    const std::filesystem::path file = cache != 0 ? cachedTexturePath(cache) : std::filesystem::path();
    if (!file.empty()) {
        std::array<char, 32> header{};
        vfs::ifstream in(file, std::ios::binary);
        if (in && in.read(header.data(), static_cast<std::streamsize>(header.size())) &&
            std::memcmp(header.data(), "DDS ", 4) == 0) {
            std::memcpy(&size.height, header.data() + 12, 4);
            std::memcpy(&size.width, header.data() + 16, 4);
        }
    }
    if (size.width == 0 || size.height == 0 || size.width > 65536 || size.height > 65536) return TextureSize{};
    // (Como limitTextureSize al subirla.)
    const std::uint32_t largest = maxTextureSize();
    while (largest > 0 && std::max(size.width, size.height) > largest && size.width > 1 && size.height > 1) {
        size.width /= 2;
        size.height /= 2;
    }
    rememberTextureSize(texture, size);
    return size;
}

void rememberTextureSize(const TextureData& texture, TextureSize size) {
    if (texture.source_path.empty() || size.width == 0 || size.height == 0) return;
    const std::lock_guard<std::mutex> lock(g_sizes_mutex);
    std::unordered_map<std::string, TextureSize>& sizes = knownSizes();
    if (sizes.size() > 65536) sizes.clear();
    sizes[sizeKey(texture)] = size;
}

int textureLodFor(float texels, float pixels) {
    if (!(texels > 0.0f)) return 0;
    if (!(pixels > 0.0f)) return kMaxTextureLod;
    return static_cast<int>(std::clamp(std::floor(std::log2(texels / pixels)), 0.0f, static_cast<float>(kMaxTextureLod)));
}

float boxSurfaceDistance(const Mat4& transform, const Vec3& box_min, const Vec3& box_max, const Vec3& eye) {
    const Vec3 center = (box_min + box_max) * 0.5f;
    const Vec3 half = (box_max - box_min) * 0.5f;
    const float halves[3] = {half.x, half.y, half.z};
    Vec3 to = eye - Vec3{transform.m[3][0], transform.m[3][1], transform.m[3][2]};
    const Vec3 axes[3] = {{transform.m[0][0], transform.m[0][1], transform.m[0][2]},
                          {transform.m[1][0], transform.m[1][1], transform.m[1][2]},
                          {transform.m[2][0], transform.m[2][1], transform.m[2][2]}};
    to = to - axes[0] * center.x - axes[1] * center.y - axes[2] * center.z;
    float squared = 0.0f;
    for (int i = 0; i < 3; ++i) {
        const float size = core::length(axes[i]);
        if (!(size > 1e-9f)) continue;
        const float out = std::max(std::abs(core::dot(to, axes[i])) / size - halves[i] * size, 0.0f);
        squared += out * out;
    }
    return std::sqrt(squared);
}

float textureLodShare(float coverage) {
    const float t = std::clamp((coverage - 0.1f) / 0.5f, 0.0f, 1.0f);
    return 1.0f - 0.67f * t * t * (3.0f - 2.0f * t);
}

}  // namespace cramion::asset
