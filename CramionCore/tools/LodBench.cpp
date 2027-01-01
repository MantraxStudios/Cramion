// Banco de los niveles de detalle (asset::generateLods), sin GPU: lee modelos .crdata,
// genera sus niveles y dice, de cada uno, los triangulos, el error que declara y el que
// tiene de verdad (la distancia entre las dos superficies, medida en puntos repartidos
// por ellas, en los dos sentidos).
//
//   cramion_lod_bench [--info] [--serial] [--samples N] [--seen] [--pictures carpeta] [--part nombre] [--obj carpeta] archivo.crdata...
//
// --info     los materiales de cada pieza: triangulos, texturas y si recorta por alfa.
// --serial   todo en un hilo.
// --samples  puntos de cada medida (6000).
// --seen     ademas, que parte de lo que se ve cambia: las dos mallas dibujadas desde
//            varios lados, a la distancia a la que se empieza a usar cada nivel.
// --pictures con --seen: guarda la vista que mas cambia de cada nivel (.ppm, la malla
//            entera a la izquierda y el nivel a la derecha; un color por material).
// --part     solo las piezas con ese nombre.
// --obj      escribe cada nivel en un .obj (mirarlo en Blender).
// Codigo 3 si algun nivel se separa de la malla mas de lo que dice.

#include "../src/asset/CrData.h"

#include <CramionCore/jobs/JobSystem.h>
#include <CramionFX/asset/Model.h>
#include <CramionFX/core/Parallel.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <unordered_map>
#include <vector>

using namespace cramion;
using core::Vec3;

namespace {

float pointTriangle(const Vec3& p, const Vec3& a, const Vec3& b, const Vec3& c) {
    const Vec3 ab = b - a, ac = c - a, ap = p - a;
    const float d1 = core::dot(ab, ap), d2 = core::dot(ac, ap);
    if (d1 <= 0.0f && d2 <= 0.0f) return core::length(ap);
    const Vec3 bp = p - b;
    const float d3 = core::dot(ab, bp), d4 = core::dot(ac, bp);
    if (d3 >= 0.0f && d4 <= d3) return core::length(bp);
    const float vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) return core::length(p - (a + ab * (d1 / (d1 - d3))));
    const Vec3 cp = p - c;
    const float d5 = core::dot(ab, cp), d6 = core::dot(ac, cp);
    if (d6 >= 0.0f && d5 <= d6) return core::length(cp);
    const float vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) return core::length(p - (a + ac * (d2 / (d2 - d6))));
    const float va = d3 * d6 - d5 * d4;
    if (va <= 0.0f && d4 - d3 >= 0.0f && d5 - d6 >= 0.0f) {
        return core::length(p - (b + (c - b) * ((d4 - d3) / ((d4 - d3) + (d5 - d6)))));
    }
    const float sum = va + vb + vc;
    if (std::abs(sum) < 1e-20f) return std::min({core::length(ap), core::length(bp), core::length(cp)});
    return core::length(p - (a + ab * (vb / sum) + ac * (vc / sum)));
}

using Surface = std::vector<std::array<Vec3, 3>>;

Surface surfaceOf(const asset::ModelData& model, const std::vector<std::uint32_t>& indices,
                  const std::vector<asset::SubMesh>& submeshes) {
    Surface out;
    for (const asset::SubMesh& s : submeshes) {
        for (std::uint32_t i = 0; i + 2 < s.index_count; i += 3) {
            const std::uint32_t* t = &indices[s.first_index + i];
            out.push_back({model.vertices[t[0]].position, model.vertices[t[1]].position, model.vertices[t[2]].position});
        }
    }
    return out;
}

// Un arbol de cajas: la distancia de un punto a la superficie.
class Tree {
public:
    explicit Tree(const Surface& surface) : surface_(surface) {
        order_.resize(surface.size());
        for (std::uint32_t i = 0; i < order_.size(); ++i) order_[i] = i;
        if (!order_.empty()) build(0, static_cast<std::uint32_t>(order_.size()));
    }
    float distance(const Vec3& p) const {
        if (nodes_.empty()) return 1e30f;
        float best = 1e30f;
        std::array<std::uint32_t, 128> stack{};
        std::size_t top = 0;
        stack[top++] = 0;
        while (top > 0) {
            const Node& node = nodes_[stack[--top]];
            if (boxDistance(p, node) >= best) continue;
            if (node.count > 0) {
                for (std::uint32_t i = 0; i < node.count; ++i) {
                    const auto& t = surface_[order_[node.first + i]];
                    best = std::min(best, pointTriangle(p, t[0], t[1], t[2]));
                }
                continue;
            }
            const std::uint32_t a = node.first, b = node.second;
            const bool near_a = boxDistance(p, nodes_[a]) < boxDistance(p, nodes_[b]);
            stack[top++] = near_a ? b : a;
            stack[top++] = near_a ? a : b;
        }
        return best;
    }

private:
    struct Node {
        Vec3 lo, hi;
        std::uint32_t first = 0, second = 0, count = 0;
    };
    static float boxDistance(const Vec3& p, const Node& n) {
        const Vec3 d{std::max({n.lo.x - p.x, 0.0f, p.x - n.hi.x}), std::max({n.lo.y - p.y, 0.0f, p.y - n.hi.y}),
                     std::max({n.lo.z - p.z, 0.0f, p.z - n.hi.z})};
        return core::length(d);
    }
    std::uint32_t build(std::uint32_t first, std::uint32_t last) {
        const auto index = static_cast<std::uint32_t>(nodes_.size());
        nodes_.emplace_back();
        Vec3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f}, clo = lo, chi = hi;
        for (std::uint32_t i = first; i < last; ++i) {
            const auto& t = surface_[order_[i]];
            const Vec3 c = (t[0] + t[1] + t[2]) * (1.0f / 3.0f);
            for (const Vec3& v : t) {
                lo = Vec3{std::min(lo.x, v.x), std::min(lo.y, v.y), std::min(lo.z, v.z)};
                hi = Vec3{std::max(hi.x, v.x), std::max(hi.y, v.y), std::max(hi.z, v.z)};
            }
            clo = Vec3{std::min(clo.x, c.x), std::min(clo.y, c.y), std::min(clo.z, c.z)};
            chi = Vec3{std::max(chi.x, c.x), std::max(chi.y, c.y), std::max(chi.z, c.z)};
        }
        nodes_[index].lo = lo;
        nodes_[index].hi = hi;
        if (last - first <= 4) {
            nodes_[index].first = first;
            nodes_[index].count = last - first;
            return index;
        }
        const Vec3 size = chi - clo;
        const int axis = size.x >= size.y && size.x >= size.z ? 0 : size.y >= size.z ? 1 : 2;
        const std::uint32_t middle = (first + last) / 2;
        const auto key = [&](std::uint32_t i) {
            const auto& t = surface_[i];
            return axis == 0 ? t[0].x + t[1].x + t[2].x : axis == 1 ? t[0].y + t[1].y + t[2].y : t[0].z + t[1].z + t[2].z;
        };
        std::nth_element(order_.begin() + first, order_.begin() + middle, order_.begin() + last,
                         [&](std::uint32_t a, std::uint32_t b) { return key(a) < key(b); });
        const std::uint32_t a = build(first, middle);
        const std::uint32_t b = build(middle, last);
        nodes_[index].first = a;
        nodes_[index].second = b;
        return index;
    }
    const Surface& surface_;
    std::vector<std::uint32_t> order_;
    std::vector<Node> nodes_;
};

struct Deviation {
    float p95 = 0.0f, p99 = 0.0f, p999 = 0.0f, max = 0.0f;
};
Deviation deviation(const Surface& from, const Tree& to, int samples) {
    std::vector<double> area;
    double sum = 0.0;
    for (const auto& t : from) {
        sum += core::length(core::cross(t[1] - t[0], t[2] - t[0]));
        area.push_back(sum);
    }
    if (from.empty() || sum <= 0.0) return {};
    std::mt19937 random(7);
    std::uniform_real_distribution<double> unit(0.0, 1.0);
    std::vector<float> d;
    for (int k = 0; k < samples; ++k) {
        const std::size_t i =
            std::min<std::size_t>(static_cast<std::size_t>(std::lower_bound(area.begin(), area.end(), unit(random) * sum) - area.begin()),
                                  from.size() - 1);
        const auto& t = from[i];
        const float a = static_cast<float>(std::sqrt(unit(random))), b = static_cast<float>(unit(random));
        d.push_back(to.distance(t[0] * (1.0f - a) + t[1] * (a * (1.0f - b)) + t[2] * (a * b)));
    }
    std::sort(d.begin(), d.end());
    const auto at = [&](double q) { return d[std::min<std::size_t>(static_cast<std::size_t>(q * static_cast<double>(d.size())), d.size() - 1)]; };
    return {at(0.95), at(0.99), at(0.999), d.back()};
}

std::vector<std::uint32_t> materialsOf(const std::vector<asset::SubMesh>& submeshes) {
    std::vector<std::uint32_t> out;
    for (const asset::SubMesh& s : submeshes) out.insert(out.end(), s.index_count / 3, s.material);
    return out;
}

// Que parte de cada pixel cambia entre dos mallas (un hueco donde habia algo, al
// reves, u otro material), de media en los pixeles ocupados: la de todas las vistas y
// la de la peor. `pixel`: lo que mide uno, en unidades del modelo. `block`: lo mismo
// por cuadros de 4 x 4 pixeles (el color de lejos: que una raya se corra un pixel no
// cuenta; que falte la mitad de las rayas, si).
struct Seen {
    float mean = 0.0f, worst = 0.0f, block = 0.0f;
};
Seen seen(const Surface& full, const std::vector<std::uint32_t>& full_materials, const Surface& simple,
          const std::vector<std::uint32_t>& simple_materials, const Vec3& center, float size, float pixel, const std::string& picture) {
    constexpr int kPixels = 192, kFine = 4, kSide = kPixels * kFine;  // (cada pixel, con 4 x 4 puntos)
    const Vec3 ways[] = {{1.0f, 0.35f, 0.2f}, {-1.0f, 0.3f, -0.35f}, {0.25f, 0.4f, 1.0f}, {-0.2f, 0.3f, -1.0f}, {0.1f, 1.0f, 0.15f}, {1.0f, 0.9f, 0.8f}};
    constexpr std::size_t kWays = std::size(ways);
    const bool whole = size < pixel * static_cast<float>(kPixels);
    const std::size_t windows = whole ? 1 : 3;  // (si no cabe, trozos al azar)
    std::vector<double> changed(kWays * windows, 0.0), used(kWays * windows, 0.0), block_changed(kWays * windows, 0.0), block_used(kWays * windows, 0.0);
    std::vector<std::vector<std::uint16_t>> kept(picture.empty() ? 0 : kWays * windows * 2);
    jobs::parallelFor(kWays * windows, 1, [&](std::size_t begin, std::size_t end) {
        std::vector<float> depth(static_cast<std::size_t>(kSide) * kSide);
        std::vector<std::uint16_t> image[2];
        for (std::size_t job = begin; job < end; ++job) {
            const Vec3 forward = core::normalize(ways[job % kWays]);
            const Vec3 right = core::normalize(core::cross(std::abs(forward.y) > 0.9f ? Vec3{1.0f, 0.0f, 0.0f} : Vec3{0.0f, 1.0f, 0.0f}, forward));
            const Vec3 up = core::cross(forward, right);
            Vec3 middle = center;
            if (!whole) {
                std::mt19937 random(static_cast<unsigned>(job) * 7919u + 13u);
                const auto& t = full[random() % full.size()];
                middle = (t[0] + t[1] + t[2]) * (1.0f / 3.0f);
            }
            const float scale = static_cast<float>(kFine) / pixel;
            const auto draw = [&](const Surface& surface, const std::vector<std::uint32_t>& materials, std::vector<std::uint16_t>& out) {
                out.assign(depth.size(), 0);
                std::fill(depth.begin(), depth.end(), -1e30f);
                for (std::size_t i = 0; i < surface.size(); ++i) {
                    float x[3], y[3], z[3];
                    for (int k = 0; k < 3; ++k) {
                        const Vec3 p = surface[i][static_cast<std::size_t>(k)] - middle;
                        x[k] = core::dot(p, right) * scale + kSide * 0.5f;
                        y[k] = core::dot(p, up) * scale + kSide * 0.5f;
                        z[k] = core::dot(p, forward);
                    }
                    const int x0 = std::max(static_cast<int>(std::floor(std::min({x[0], x[1], x[2]}))), 0), x1 = std::min(static_cast<int>(std::max({x[0], x[1], x[2]})) + 1, kSide - 1);
                    const int y0 = std::max(static_cast<int>(std::floor(std::min({y[0], y[1], y[2]}))), 0), y1 = std::min(static_cast<int>(std::max({y[0], y[1], y[2]})) + 1, kSide - 1);
                    const float area = (x[1] - x[0]) * (y[2] - y[0]) - (y[1] - y[0]) * (x[2] - x[0]);
                    if (x0 > x1 || y0 > y1 || std::abs(area) < 1e-9f) continue;
                    for (int py = y0; py <= y1; ++py) {
                        for (int px = x0; px <= x1; ++px) {
                            const float cx = static_cast<float>(px) + 0.5f, cy = static_cast<float>(py) + 0.5f;
                            const float v = ((cx - x[0]) * (y[2] - y[0]) - (cy - y[0]) * (x[2] - x[0])) / area;
                            const float w = ((x[1] - x[0]) * (cy - y[0]) - (y[1] - y[0]) * (cx - x[0])) / area;
                            if (v < 0.0f || w < 0.0f || v + w > 1.0f) continue;
                            const float d = z[0] + v * (z[1] - z[0]) + w * (z[2] - z[0]);
                            const std::size_t at = static_cast<std::size_t>(py) * kSide + static_cast<std::size_t>(px);
                            if (d <= depth[at]) continue;
                            depth[at] = d;
                            out[at] = static_cast<std::uint16_t>(materials[i] + 1);
                        }
                    }
                }
            };
            draw(full, full_materials, image[0]);
            draw(simple, simple_materials, image[1]);
            std::vector<std::uint16_t> a, b;
            const auto compare = [&](int side, double& total, double& off) {
                const int points = side * side;
                a.resize(static_cast<std::size_t>(points));
                b.resize(static_cast<std::size_t>(points));
                for (int cell = 0; cell < (kSide / side) * (kSide / side); ++cell) {
                    const int cx = cell % (kSide / side) * side, cy = cell / (kSide / side) * side;
                    int filled = 0;
                    for (int k = 0; k < points; ++k) {
                        const std::size_t at = static_cast<std::size_t>(cy + k / side) * kSide + static_cast<std::size_t>(cx + k % side);
                        a[static_cast<std::size_t>(k)] = image[0][at], b[static_cast<std::size_t>(k)] = image[1][at];
                        filled += image[0][at] != 0 || image[1][at] != 0 ? 1 : 0;
                    }
                    if (filled == 0) continue;
                    std::sort(a.begin(), a.end());
                    std::sort(b.begin(), b.end());
                    int same = 0;
                    for (std::size_t i = 0, j = 0; i < a.size() && j < b.size();) {
                        if (a[i] == b[j]) ++same, ++i, ++j;
                        else if (a[i] < b[j]) ++i;
                        else ++j;
                    }
                    const double weight = side == kFine ? 1.0 : static_cast<double>(filled) / points;
                    total += weight;
                    off += 1.0 - static_cast<double>(same) / points;
                }
            };
            compare(kFine, used[job], changed[job]);
            compare(kFine * 4, block_used[job], block_changed[job]);
            if (!picture.empty()) kept[job * 2].swap(image[0]), kept[job * 2 + 1].swap(image[1]);
        }
    });
    Seen out;
    double all = 0.0, sum = 0.0, block_all = 0.0, block_sum = 0.0;
    std::size_t worst = 0;
    for (std::size_t i = 0; i < used.size(); ++i) {
        all += used[i], sum += changed[i], block_all += block_used[i], block_sum += block_changed[i];
        if (used[i] > 0.0 && static_cast<float>(changed[i] / used[i]) > out.worst) {
            out.worst = static_cast<float>(changed[i] / used[i]);
            worst = i;
        }
    }
    if (!picture.empty()) {
        std::ofstream file(picture, std::ios::binary);
        file << "P6 " << kSide * 2 << ' ' << kSide << " 255\n";
        for (int y = kSide - 1; y >= 0; --y) {
            for (int x = 0; x < kSide * 2; ++x) {
                const std::uint32_t m = kept[worst * 2 + static_cast<std::size_t>(x / kSide)][static_cast<std::size_t>(y) * kSide + static_cast<std::size_t>(x % kSide)];
                const std::uint32_t h = m * 2654435761u;
                const char color[3] = {static_cast<char>(m == 0 ? 20 : 80 + (h >> 24) % 176), static_cast<char>(m == 0 ? 20 : 80 + (h >> 16 & 255u) % 176),
                                       static_cast<char>(m == 0 ? 30 : 80 + (h >> 8 & 255u) % 176)};
                file.write(color, 3);
            }
        }
    }
    out.mean = all > 0.0 ? static_cast<float>(sum / all) : 0.0f;
    out.block = block_all > 0.0 ? static_cast<float>(block_sum / block_all) : 0.0f;
    return out;
}

void writeObj(const std::filesystem::path& file, const asset::ModelData& model, const std::vector<std::uint32_t>& indices,
              const std::vector<asset::SubMesh>& submeshes) {
    std::ofstream out(file);
    std::unordered_map<std::uint32_t, std::uint32_t> used;
    std::string faces;
    for (const asset::SubMesh& s : submeshes) {
        faces += "usemtl m" + std::to_string(s.material) + "\n";
        for (std::uint32_t i = 0; i + 2 < s.index_count; i += 3) {
            faces += "f";
            for (int k = 0; k < 3; ++k) {
                const std::uint32_t v = indices[s.first_index + i + static_cast<std::uint32_t>(k)];
                const auto [it, fresh] = used.try_emplace(v, static_cast<std::uint32_t>(used.size()) + 1);
                if (fresh) {
                    const asset::SkinnedVertex& x = model.vertices[v];
                    out << "v " << x.position.x << ' ' << x.position.y << ' ' << x.position.z << "\nvt " << x.uv.x << ' ' << 1.0f - x.uv.y
                        << "\nvn " << x.normal.x << ' ' << x.normal.y << ' ' << x.normal.z << "\n";
                }
                const std::string n = std::to_string(it->second);
                faces += " " + n + "/" + n + "/" + n;
            }
            faces += "\n";
        }
    }
    out << faces;
}

}  // namespace

int main(int argc, char** argv) {
    std::vector<std::string> files;
    std::string only, obj, pictures;
    bool info = false, serial = false, look = false;
    int samples = 6000;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--info") info = true;
        else if (a == "--serial") serial = true;
        else if (a == "--seen") look = true;
        else if (a == "--pictures" && i + 1 < argc) pictures = argv[++i];
        else if (a == "--samples" && i + 1 < argc) samples = std::atoi(argv[++i]);
        else if (a == "--part" && i + 1 < argc) only = argv[++i];
        else if (a == "--obj" && i + 1 < argc) obj = argv[++i];
        else files.push_back(a);
    }
    jobs::parallelFor(1, 1, [](std::size_t, std::size_t) {});  // (que el JobSystem entre en el programa)
    if (serial) core::setParallelForHook(nullptr);
    bool bad = false;
    for (const std::string& file : files) {
        assets::crdata::Header header;
        assets::crdata::ModelContent content;
        if (!assets::crdata::readModel(std::filesystem::path(file), header, content)) {
            std::printf("No se pudo leer %s\n", file.c_str());
            continue;
        }
        for (asset::ModelData& part : content.parts) {
            if (!only.empty() && part.name != only) continue;
            if (part.indices.size() < 3) continue;
            std::printf("== %s / %s: %zu triangulos, %zu vertices, %zu huesos, %zu materiales\n", header.name.c_str(), part.name.c_str(),
                        part.indices.size() / 3, part.vertices.size(), part.bones.size(), part.materials.size());
            if (info) {
                std::vector<std::size_t> triangles(part.materials.size(), 0);
                for (const asset::SubMesh& s : part.submeshes) triangles[s.material] += s.index_count / 3;
                for (std::size_t m = 0; m < part.materials.size(); ++m) {
                    const asset::MaterialData& x = part.materials[m];
                    const auto texture = [&](std::int32_t t) {
                        if (t < 0) return std::string("-");
                        const asset::TextureData& d = part.textures[static_cast<std::size_t>(t)];
                        return std::to_string(d.width) + "x" + std::to_string(d.height) + " f" + std::to_string(static_cast<int>(d.format)) +
                               " a" + std::to_string(d.alpha);
                    };
                    std::printf("   %8zu  %-28s color a=%.2f  %s%s  albedo %s  rugosidad %s  normal %s\n", triangles[m], x.name.c_str(),
                                x.base_color.w, x.transparent ? "transparente " : "", x.tessellation ? "teselado " : "",
                                texture(x.albedo_texture).c_str(), texture(x.metallic_roughness_texture).c_str(), texture(x.normal_texture).c_str());
                }
                continue;
            }
            asset::optimizeVertexCache(part);
            const auto start = std::chrono::steady_clock::now();
            asset::generateLods(part);
            const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            const Surface full = surfaceOf(part, part.indices, part.submeshes);
            const Tree full_tree(full);
            Vec3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
            for (const auto& t : full) {
                for (const Vec3& v : t) {
                    lo = Vec3{std::min(lo.x, v.x), std::min(lo.y, v.y), std::min(lo.z, v.z)};
                    hi = Vec3{std::max(hi.x, v.x), std::max(hi.y, v.y), std::max(hi.z, v.z)};
                }
            }
            const float size = core::length(hi - lo);
            std::printf("   tamano %.3f; %.3f s\n", size, seconds);
            for (std::size_t l = 0; l < part.lods.size(); ++l) {
                const Surface simple = surfaceOf(part, part.lod_indices, part.lods[l].submeshes);
                const Tree tree(simple);
                const Deviation a = deviation(full, tree, samples), b = deviation(simple, full_tree, samples);
                const float error = part.lods[l].error;
                const float p99 = std::max(a.p99, b.p99);
                const bool over = p99 > error * 1.05f + size * 1e-5f;
                bad = bad || over;
                std::printf("   LOD%zu %8zu tri  dice %.5f (%.3f %%)  mide p95 %.5f p99 %.5f p99.9 %.5f max %.5f%s\n", l + 1, simple.size(),
                            error, 100.0f * error / size, std::max(a.p95, b.p95), p99, std::max(a.p999, b.p999), std::max(a.max, b.max),
                            over ? "  MAS DE LO QUE DICE" : "");
                if (look) {
                    const Seen s = seen(full, materialsOf(part.submeshes), simple, materialsOf(part.lods[l].submeshes), (lo + hi) * 0.5f, size, error,
                                        pictures.empty() ? std::string() : pictures + "/" + part.name + "_" + std::to_string(l + 1) + ".ppm");
                    std::printf("        se ve distinto: %.2f %% (la peor vista %.2f %%), con %.0f pixeles de largo; de lejos %.2f %%\n", 100.0f * s.mean, 100.0f * s.worst,
                                size / error, 100.0f * s.block);
                }
                if (!obj.empty()) {
                    writeObj(std::filesystem::path(obj) / (part.name + "_LOD" + std::to_string(l + 1) + ".obj"), part, part.lod_indices,
                             part.lods[l].submeshes);
                }
            }
            if (!obj.empty()) writeObj(std::filesystem::path(obj) / (part.name + "_LOD0.obj"), part, part.indices, part.submeshes);
        }
    }
    return bad ? 3 : 0;
}
