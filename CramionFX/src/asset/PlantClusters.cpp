// Los dibujos de las ramitas de los arbustos (buildPlantCluster): se proyectan
// en la CPU las mismas hojas que se pintan de cerca, con su contorno, su tono y
// su normal, y se guardan en una textura. Asi, al alejarse, una ramita de
// cincuenta triangulos pasa a ser una pieza de cuatro sin cambiar de aspecto.

#include "PlantBrush.h"

#include <cstddef>

namespace cramion::asset {

namespace {

using namespace plants;

float luma(const Vec3& c) { return c.x * 0.3f + c.y * 0.59f + c.z * 0.11f; }

// 0 en los enteros + 0.5, 1 en los enteros (plant_material.glsl).
float teeth(float x) { return std::abs(x - std::floor(x) - 0.5f) * 2.0f; }

// El contorno que plant_material.glsl recorta en las hojas que salen en los
// dibujos (plantCut): < 0, fuera.
float leafCut(PlantMaterial material, float u, float v) {
    const float side = std::abs(u);
    if (material == PlantMaterial::Serrate) {
        const float f = 1.0f - v * 13.0f;
        return 1.0f - 0.2f * (f - std::floor(f)) * (1.0f - v * v) - side;
    }
    if (material == PlantMaterial::Needle) {
        const float w = v * 24.0f - side * 1.9f + (u > 0.0f ? 0.5f : 0.0f);
        return std::max(0.66f * (1.0f - 0.8f * side * side * side) - teeth(w + 0.5f), 0.1f - side);
    }
    if (material == PlantMaterial::DeadLeaf) {
        const float body = std::pow(std::max(std::sin(kPi * std::pow(clamp01(v), 0.8f)), 0.0f), 0.75f);
        return std::max(body - side, v < 0.16f ? 0.09f - side : -1.0f);
    }
    return 1.0f;
}

struct Texel {
    float tone = 0.0f, nx = 0.0f, ny = 0.0f, alpha = 0.0f;
};

}  // namespace

std::vector<std::uint8_t> buildPlantCluster(int layer) {
    Builder b(0);
    canonicalCluster(b, layer);
    const ClusterExtent extent = clusterExtent(layer);

    // --- Proyeccion, con nueve muestras por texel ---
    constexpr int kSamples = 3;
    constexpr int kSide = kPlantClusterSize * kSamples;
    std::vector<float> depth(static_cast<std::size_t>(kSide) * kSide, -1e9f);
    std::vector<Vec3> found(depth.size());  // tono, normal x, normal y
    float back = 1e9f;
    float front = -1e9f;
    for (const Vertex& v : b.vertices) {
        back = std::min(back, v.p.z);
        front = std::max(front, v.p.z);
    }
    const float deep = 1.0f / std::max(front - back, 1e-4f);
    const float scale_x = static_cast<float>(kSide) / extent.width;
    const float scale_y = static_cast<float>(kSide) / extent.height;
    for (std::size_t i = 0; i + 2 < b.mesh.indices.size(); i += 3) {
        const Vertex& a = b.vertices[b.mesh.indices[i]];
        const Vertex& c = b.vertices[b.mesh.indices[i + 1]];
        const Vertex& e = b.vertices[b.mesh.indices[i + 2]];
        const auto place = [&](const Vec3& p) {
            return Vec3{(p.x + extent.width * 0.5f) * scale_x, (p.y + extent.below) * scale_y, p.z};
        };
        const Vec3 pa = place(a.p);
        const Vec3 pc = place(c.p);
        const Vec3 pe = place(e.p);
        const float area = (pc.x - pa.x) * (pe.y - pa.y) - (pe.x - pa.x) * (pc.y - pa.y);
        if (std::abs(area) < 1e-9f) continue;
        const int x0 = std::max(static_cast<int>(std::floor(std::min({pa.x, pc.x, pe.x}))), 0);
        const int x1 = std::min(static_cast<int>(std::ceil(std::max({pa.x, pc.x, pe.x}))), kSide - 1);
        const int y0 = std::max(static_cast<int>(std::floor(std::min({pa.y, pc.y, pe.y}))), 0);
        const int y1 = std::min(static_cast<int>(std::ceil(std::max({pa.y, pc.y, pe.y}))), kSide - 1);
        for (int y = y0; y <= y1; ++y) {
            for (int x = x0; x <= x1; ++x) {
                const float px = static_cast<float>(x) + 0.5f;
                const float py = static_cast<float>(y) + 0.5f;
                const float wc = ((px - pa.x) * (pe.y - pa.y) - (pe.x - pa.x) * (py - pa.y)) / area;
                const float we = ((pc.x - pa.x) * (py - pa.y) - (px - pa.x) * (pc.y - pa.y)) / area;
                const float wa = 1.0f - wc - we;
                if (wa < 0.0f || wc < 0.0f || we < 0.0f) continue;
                const float z = pa.z * wa + pc.z * wc + pe.z * we;
                const std::size_t at = static_cast<std::size_t>(y) * kSide + static_cast<std::size_t>(x);
                if (z <= depth[at]) continue;
                const float u = a.u * wa + c.u * wc + e.u * we;
                const float v = a.v * wa + c.v * wc + e.v * we;
                if (leafCut(a.material, u, v) < 0.0f) continue;
                depth[at] = z;
                Vec3 n = a.n * wa + c.n * wc + e.n * we;
                const float length = core::length(n);
                n = length > 1e-5f ? n * (1.0f / length) : Vec3{0.0f, 0.0f, 1.0f};
                if (n.z < 0.0f) n = -n;
                float tone = luma(a.color * wa + c.color * wc + e.color * we);
                if (a.material != PlantMaterial::Wood && a.material != PlantMaterial::Stem) {
                    // El nervio, algo mas claro, y los bordes, mas oscuros.
                    const float side = std::abs(u);
                    tone *= 1.0f + 0.22f * (1.0f - smooth(0.05f, 0.2f, side)) - 0.12f * side * side;
                }
                // Las hojas de detras, a la sombra de las de delante: aun pequena
                // se lee hoja a hoja, y no como una cinta.
                tone *= mixf(0.52f, 1.16f, smooth(0.12f, 0.8f, (z - back) * deep));
                found[at] = Vec3{tone, n.x, n.y};
            }
        }
    }
    // Respecto al color de la especie, el que lleva la pieza en sus vertices.
    const float reference = std::max(luma(clusterColor(layer)), 1e-3f);

    std::vector<Texel> level(static_cast<std::size_t>(kPlantClusterSize) * kPlantClusterSize);
    for (int y = 0; y < kPlantClusterSize; ++y) {
        for (int x = 0; x < kPlantClusterSize; ++x) {
            Texel& t = level[static_cast<std::size_t>(y) * kPlantClusterSize + static_cast<std::size_t>(x)];
            if (x == 0 || y == 0 || x == kPlantClusterSize - 1 || y == kPlantClusterSize - 1) continue;  // el borde, vacio
            for (int sy = 0; sy < kSamples; ++sy) {
                for (int sx = 0; sx < kSamples; ++sx) {
                    const std::size_t at = static_cast<std::size_t>(y * kSamples + sy) * kSide + static_cast<std::size_t>(x * kSamples + sx);
                    if (depth[at] < -1e8f) continue;
                    t.tone += found[at].x / reference;
                    t.nx += found[at].y;
                    t.ny += found[at].z;
                    t.alpha += 1.0f;
                }
            }
            if (t.alpha > 0.0f) {
                t.tone /= t.alpha;
                t.nx /= t.alpha;
                t.ny /= t.alpha;
                t.alpha /= static_cast<float>(kSamples * kSamples);
            }
        }
    }

    // --- Los niveles: el color, sin contar lo vacio; el recorte, lo que cubre de
    // media (el sombreador recorta esa parte de los pixeles: los huecos entre las
    // hojas no se cierran con la distancia) ---
    std::vector<std::vector<Texel>> levels;
    levels.push_back(std::move(level));
    for (int mip = 1, size = kPlantClusterSize / 2; mip < kPlantClusterMips; ++mip, size /= 2) {
        const std::vector<Texel>& big = levels.back();
        std::vector<Texel> next(static_cast<std::size_t>(size) * static_cast<std::size_t>(size));
        for (int y = 0; y < size; ++y) {
            for (int x = 0; x < size; ++x) {
                Texel& t = next[static_cast<std::size_t>(y * size + x)];
                float total = 0.0f;
                for (int k = 0; k < 4; ++k) {
                    const Texel& s = big[static_cast<std::size_t>((y * 2 + k / 2) * size * 2 + x * 2 + k % 2)];
                    const float w = s.alpha + 1e-4f;
                    t.tone += s.tone * w;
                    t.nx += s.nx * w;
                    t.ny += s.ny * w;
                    t.alpha += s.alpha * 0.25f;
                    total += w;
                }
                t.tone /= total;
                t.nx /= total;
                t.ny /= total;
            }
        }
        levels.push_back(std::move(next));
    }
    // Al reducir, el tono de las hojas se promedia y la ramita queda lisa: se le
    // devuelve la diferencia que habia entre ellas.
    const auto spread = [](const std::vector<Texel>& texels, float& mean) {
        float weight = 1e-6f;
        float sum = 0.0f;
        float squares = 0.0f;
        for (const Texel& t : texels) {
            weight += t.alpha;
            sum += t.tone * t.alpha;
            squares += t.tone * t.tone * t.alpha;
        }
        mean = sum / weight;
        return std::sqrt(std::max(squares / weight - mean * mean, 0.0f));
    };
    float whole_mean = 0.0f;
    const float whole = spread(levels[0], whole_mean);
    for (std::size_t mip = 1; mip < levels.size(); ++mip) {
        float mean = 0.0f;
        const float now = spread(levels[mip], mean);
        const float gain = std::clamp(whole * 0.9f / std::max(now, 1e-4f), 1.0f, 2.2f);
        for (Texel& t : levels[mip]) t.tone = std::max(mean + (t.tone - mean) * gain, 0.15f);
    }
    // Lo vacio toma el color de lo que tiene al lado (el filtro no lo oscurece).
    for (std::size_t mip = levels.size() - 1; mip-- > 0;) {
        const int size = kPlantClusterSize >> mip;
        const std::vector<Texel>& small = levels[mip + 1];
        std::vector<Texel>& own = levels[mip];
        for (int y = 0; y < size; ++y) {
            for (int x = 0; x < size; ++x) {
                Texel& t = own[static_cast<std::size_t>(y * size + x)];
                const Texel& s = small[static_cast<std::size_t>((y / 2) * (size / 2) + x / 2)];
                const float w = clamp01(t.alpha * 4.0f);
                t.tone = mixf(s.tone, t.tone, w);
                t.nx = mixf(s.nx, t.nx, w);
                t.ny = mixf(s.ny, t.ny, w);
            }
        }
    }
    std::vector<std::uint8_t> out;
    const auto byte = [](float v) { return static_cast<std::uint8_t>(std::lround(clamp01(v) * 255.0f)); };
    for (const std::vector<Texel>& texels : levels) {
        for (const Texel& t : texels) {
            out.push_back(byte(t.tone * 0.5f));
            out.push_back(byte(t.nx * 0.5f + 0.5f));
            out.push_back(byte(t.ny * 0.5f + 0.5f));
            out.push_back(byte(t.alpha));
        }
    }
    return out;
}

}  // namespace cramion::asset
