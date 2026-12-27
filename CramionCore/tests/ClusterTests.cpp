// Pruebas de la geometria virtualizada (consola, sin GPU): la jerarquia de
// clusteres de ClusterHierarchy.h.
//
//   - Estructura: topes, rangos, orden de los nodos y el nivel 0 = la malla.
//   - Error y esferas monotonos de un nivel al siguiente.
//   - Ningun corte deja grietas: decisiones al azar por grupo (todas las
//     combinaciones que puede elegir la GPU) y camaras al azar. En una malla
//     cerrada cada arista tiene que tener su pareja; en una abierta, el borde
//     solo puede ser el de la malla.
//   - El error dice la verdad: lo que se separan la superficie y la textura.
//   - Costuras, materiales, color, UV2, piezas sueltas, sombreado plano, mallas
//     rotas; igual con cualquier numero de hilos; cache en disco.
//
// Con `--medir <millones de triangulos> [hilos]` solo mide una malla grande.
// Devuelve 0 si todo va.

#include <CramionFX/asset/ClusterHierarchy.h>
#include <CramionFX/asset/Model.h>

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
#include <functional>
#include <limits>
#include <map>
#include <random>
#include <string>
#include <thread>
#include <vector>

using namespace cramion;
using asset::ClusterHierarchy;
using asset::HierarchyCluster;
using asset::HierarchyNode;
using core::Vec3;

namespace {

int failures = 0;
int checks = 0;

void check(bool condition, const std::string& what) {
    ++checks;
    std::printf("  %s %s\n", condition ? "OK   " : "FALLO", what.c_str());
    if (!condition) ++failures;
}

// --- Mallas de prueba ---

// Una malla y lo que se sabe de ella por como se hizo.
struct TestMesh {
    std::string name;
    asset::ModelData model;
    std::vector<std::uint32_t> canon;   // vertice -> el primero en su mismo sitio
    std::vector<std::uint8_t> opaque;   // por material: entra en la jerarquia
    bool closed = false;
    // Es un mapa de alturas de 20 x 20 m (-10..10 en x y z): desde arriba, todo
    // corte tiene que taparlo entero.
    bool ground = false;
    // Tiene triangulos repetidos: contar aristas no sirve para buscar grietas.
    bool repeated = false;
    // Distancia de un punto a la superficie de verdad (vacia: no se sabe).
    std::function<float(const Vec3&)> distance;
    // Cuantos metros resbala la textura: la UV que toca en `p` frente a `uv`.
    std::function<float(const Vec3&, const core::Vec2&)> slide;
};

asset::SkinnedVertex makeVertex(const Vec3& position, const Vec3& normal, const core::Vec2& uv) {
    asset::SkinnedVertex v{};
    v.position = position;
    v.normal = core::normalize(normal);
    v.uv = uv;
    v.weights[0] = 1.0f;
    return v;
}

void addMaterials(asset::ModelData& model, std::size_t count) {
    for (std::size_t i = 0; i < count; ++i) {
        asset::MaterialData material{};
        material.name = "Material " + std::to_string(i);
        model.materials.push_back(material);
    }
}

// Un submesh por material a partir de los triangulos de cada uno.
void setTriangles(asset::ModelData& model, const std::vector<std::vector<std::uint32_t>>& by_material) {
    std::vector<std::uint32_t> indices;
    for (std::size_t m = 0; m < by_material.size(); ++m) {
        asset::SubMesh submesh{};
        submesh.first_index = static_cast<std::uint32_t>(indices.size());
        submesh.index_count = static_cast<std::uint32_t>(by_material[m].size());
        submesh.material = static_cast<std::uint32_t>(m);
        indices.insert(indices.end(), by_material[m].begin(), by_material[m].end());
        model.submeshes.push_back(submesh);
    }
    model.indices = std::move(indices);
    addMaterials(model, by_material.size());
}

// Relieve de la esfera: grande, mediano y fino.
float bump(const Vec3& d) {
    return 1.0f + 0.05f * std::sin(5.0f * d.x + 1.0f) * std::sin(4.0f * d.y) * std::cos(6.0f * d.z) +
           0.008f * std::sin(31.0f * d.x) * std::sin(27.0f * d.y + 2.0f) * std::sin(29.0f * d.z);
}

Vec3 direction(float u, float v) {
    const float theta = v * core::kPi;
    const float phi = u * 2.0f * core::kPi;
    return {std::sin(theta) * std::cos(phi), std::cos(theta), -std::sin(theta) * std::sin(phi)};
}

// Esfera con relieve y costura de UV (la columna del final repite la primera,
// con el redondeo de cos(2 pi): no son los mismos bits). `material(u, v)`.
TestMesh sphere(const std::string& name, int segments, int rings, std::size_t materials,
                const std::function<std::size_t(float, float)>& material) {
    TestMesh mesh;
    mesh.name = name;
    mesh.closed = true;
    std::vector<asset::SkinnedVertex> vertices;
    const int stride = segments + 1;
    const auto surface = [](float u, float v) {
        const Vec3 d = direction(u, v);
        return d * bump(d);
    };
    for (int r = 0; r <= rings; ++r) {
        for (int s = 0; s <= segments; ++s) {
            const float u = static_cast<float>(s) / static_cast<float>(segments);
            const float v = static_cast<float>(r) / static_cast<float>(rings);
            const Vec3 p = surface(u, v);
            const float e = 2e-4f;
            Vec3 n = core::cross(surface(u + e, v) - surface(u - e, v), surface(u, v + e) - surface(u, v - e));
            if (core::length(n) < 1e-10f || r == 0 || r == rings) n = p;
            if (core::dot(n, p) < 0.0f) n = -n;
            vertices.push_back(makeVertex(p, n, {u, v}));
            // El sitio de cada vertice: los polos son uno, y la costura la primera columna.
            mesh.canon.push_back(r == 0 ? 0u
                                 : r == rings ? static_cast<std::uint32_t>(rings * stride)
                                              : static_cast<std::uint32_t>(r * stride + s % segments));
        }
    }
    std::vector<std::vector<std::uint32_t>> triangles(materials);
    for (int r = 0; r < rings; ++r) {
        for (int s = 0; s < segments; ++s) {
            const auto a = static_cast<std::uint32_t>(r * stride + s);
            const auto b = static_cast<std::uint32_t>((r + 1) * stride + s);
            std::vector<std::uint32_t>& list =
                triangles[material((static_cast<float>(s) + 0.5f) / static_cast<float>(segments),
                                   (static_cast<float>(r) + 0.5f) / static_cast<float>(rings))];
            if (r + 1 < rings) list.insert(list.end(), {a, b, b + 1});
            if (r > 0) list.insert(list.end(), {a, b + 1, a + 1});
        }
    }
    mesh.model.name = name;
    mesh.model.vertices = std::move(vertices);
    setTriangles(mesh.model, triangles);
    mesh.opaque.assign(materials, 1);
    mesh.distance = [](const Vec3& p) {
        const float length = core::length(p);
        return std::abs(length - bump(p * (1.0f / length)));
    };
    mesh.slide = [](const Vec3& p, const core::Vec2& uv) {
        const Vec3 d = p * (1.0f / core::length(p));
        const float v = std::acos(std::clamp(d.y, -1.0f, 1.0f)) / core::kPi;
        const float ring = std::sqrt(std::max(1.0f - d.y * d.y, 0.0f));
        float du = std::atan2(-d.z, d.x) / (2.0f * core::kPi) - uv.x;
        du -= std::round(du);
        const float along = du * 2.0f * core::kPi * ring;
        const float down = (v - uv.y) * core::kPi;
        return std::sqrt(along * along + down * down);
    };
    return mesh;
}

float hills(float x, float z) {
    return 0.6f * std::sin(x * 0.7f) * std::cos(z * 0.5f) + 0.08f * std::sin(x * 5.0f + z * 3.0f) +
           0.02f * std::sin(x * 17.0f) * std::sin(z * 19.0f);
}

// Terreno abierto de 20 x 20 m con color de vertice y UV2 en cuadros (como un
// lightmap: cada cuadro, su trozo del atlas y sus vertices).
TestMesh terrain(const std::string& name, int side, bool lightmap) {
    TestMesh mesh;
    mesh.name = name;
    std::vector<asset::SkinnedVertex> vertices;
    std::vector<std::uint32_t> colors;
    std::vector<std::vector<std::uint32_t>> triangles(1);
    const int charts = lightmap ? 4 : 1;
    const int cells = side / charts;
    std::map<std::pair<int, int>, std::uint32_t> first;
    for (int cz = 0; cz < charts; ++cz) {
        for (int cx = 0; cx < charts; ++cx) {
            const auto base = static_cast<std::uint32_t>(vertices.size());
            for (int z = 0; z <= cells; ++z) {
                for (int x = 0; x <= cells; ++x) {
                    const int gx = cx * cells + x, gz = cz * cells + z;
                    const float px = static_cast<float>(gx) / static_cast<float>(cells * charts) * 20.0f - 10.0f;
                    const float pz = static_cast<float>(gz) / static_cast<float>(cells * charts) * 20.0f - 10.0f;
                    const float e = 1e-2f;
                    const Vec3 n{hills(px - e, pz) - hills(px + e, pz), 2.0f * e, hills(px, pz - e) - hills(px, pz + e)};
                    const auto index = static_cast<std::uint32_t>(vertices.size());
                    vertices.push_back(makeVertex({px, hills(px, pz), pz}, n, {px * 0.5f, pz * 0.5f}));
                    mesh.canon.push_back(first.try_emplace({gx, gz}, index).first->second);
                    const auto shade = static_cast<std::uint32_t>(std::clamp((hills(px, pz) + 1.0f) * 127.0f, 0.0f, 255.0f));
                    colors.push_back(0xFF000000u | shade | ((255u - shade) << 8));
                    if (lightmap) {
                        const float step = 1.0f / static_cast<float>(charts);
                        mesh.model.lightmap_uvs.push_back(
                            {(static_cast<float>(cx) + 0.05f + 0.9f * static_cast<float>(x) / static_cast<float>(cells)) * step,
                             (static_cast<float>(cz) + 0.05f + 0.9f * static_cast<float>(z) / static_cast<float>(cells)) * step});
                    }
                }
            }
            const int stride = cells + 1;
            for (int z = 0; z < cells; ++z) {
                for (int x = 0; x < cells; ++x) {
                    const std::uint32_t a = base + static_cast<std::uint32_t>(z * stride + x);
                    const std::uint32_t b = a + static_cast<std::uint32_t>(stride);
                    triangles[0].insert(triangles[0].end(), {a, b, b + 1, a, b + 1, a + 1});
                }
            }
        }
    }
    mesh.model.name = name;
    mesh.model.vertices = std::move(vertices);
    mesh.model.vertex_colors = std::move(colors);
    setTriangles(mesh.model, triangles);
    mesh.opaque.assign(1, 1);
    mesh.ground = true;
    mesh.distance = [](const Vec3& p) { return std::abs(p.y - hills(p.x, p.z)); };
    mesh.slide = [](const Vec3& p, const core::Vec2& uv) {
        const float dx = p.x - uv.x * 2.0f, dz = p.z - uv.y * 2.0f;
        return std::sqrt(dx * dx + dz * dz);
    };
    return mesh;
}

// La misma malla con sombreado plano: cada triangulo con sus tres vertices.
TestMesh flatShaded(const TestMesh& source) {
    TestMesh mesh;
    mesh.name = source.name + " plana";
    mesh.closed = source.closed;
    mesh.opaque = source.opaque;
    mesh.distance = source.distance;
    mesh.slide = source.slide;
    const std::vector<asset::SkinnedVertex>& old = source.model.vertices.get();
    std::vector<asset::SkinnedVertex> vertices;
    std::vector<std::vector<std::uint32_t>> triangles(source.model.submeshes.size());
    std::vector<std::uint32_t> first(old.size(), UINT32_MAX);
    for (const asset::SubMesh& submesh : source.model.submeshes) {
        for (std::uint32_t i = 0; i < submesh.index_count; i += 3) {
            const std::vector<std::uint32_t>& indices = source.model.indices.get();
            const std::uint32_t* t = &indices[submesh.first_index + i];
            const Vec3 n = core::cross(old[t[1]].position - old[t[0]].position, old[t[2]].position - old[t[0]].position);
            for (int k = 0; k < 3; ++k) {
                const auto index = static_cast<std::uint32_t>(vertices.size());
                asset::SkinnedVertex v = old[t[k]];
                v.normal = core::normalize(n * 1e4f);
                vertices.push_back(v);
                std::uint32_t& f = first[source.canon[t[k]]];
                if (f == UINT32_MAX) f = index;
                mesh.canon.push_back(f);
                triangles[submesh.material].push_back(index);
            }
        }
    }
    mesh.model.name = mesh.name;
    mesh.model.vertices = std::move(vertices);
    setTriangles(mesh.model, triangles);
    return mesh;
}

// Grava: miles de cajas sueltas de varios tamanos.
TestMesh gravel(const std::string& name, int count) {
    TestMesh mesh;
    mesh.name = name;
    mesh.closed = true;
    mesh.opaque.assign(1, 1);
    std::mt19937 random(7);
    std::uniform_real_distribution<float> unit(0.0f, 1.0f);
    std::vector<asset::SkinnedVertex> vertices;
    std::vector<std::vector<std::uint32_t>> triangles(1);
    const Vec3 normals[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    for (int i = 0; i < count; ++i) {
        const Vec3 center{unit(random) * 10.0f, unit(random) * 0.5f, unit(random) * 10.0f};
        const float half = 0.004f + 0.02f * unit(random) * unit(random);
        std::map<int, std::uint32_t> corner_first;
        for (const Vec3& n : normals) {
            const Vec3 up = std::abs(n.y) > 0.5f ? Vec3{0.0f, 0.0f, n.y > 0.0f ? -1.0f : 1.0f} : Vec3{0.0f, 1.0f, 0.0f};
            const Vec3 u = core::cross(up, n);
            const Vec3 v = core::cross(n, u);
            const auto base = static_cast<std::uint32_t>(vertices.size());
            const float signs[4][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
            for (const auto& s : signs) {
                const Vec3 p = n + u * s[0] + v * s[1];
                const int id = (p.x > 0 ? 1 : 0) | (p.y > 0 ? 2 : 0) | (p.z > 0 ? 4 : 0);
                const auto index = static_cast<std::uint32_t>(vertices.size());
                // (Cada esquina con los mismos bits en sus tres caras.)
                vertices.push_back(makeVertex(Vec3{center.x + (p.x > 0 ? half : -half), center.y + (p.y > 0 ? half : -half),
                                                   center.z + (p.z > 0 ? half : -half)},
                                              n, {s[0] * 0.5f + 0.5f, s[1] * 0.5f + 0.5f}));
                mesh.canon.push_back(corner_first.try_emplace(id, index).first->second);
            }
            triangles[0].insert(triangles[0].end(), {base, base + 1, base + 2, base, base + 2, base + 3});
        }
    }
    mesh.model.name = name;
    mesh.model.vertices = std::move(vertices);
    setTriangles(mesh.model, triangles);
    return mesh;
}

// Un terreno con de todo lo que trae una malla mal hecha: triangulos repetidos y
// de area cero, una hoja de canto (aristas de tres caras), NaN e indices de mas.
TestMesh broken() {
    TestMesh mesh = terrain("Rota", 140, false);
    mesh.distance = {};
    mesh.slide = {};
    mesh.repeated = true;
    std::vector<asset::SkinnedVertex> vertices = mesh.model.vertices.get();
    std::vector<std::uint32_t> triangles = mesh.model.indices.get();
    std::vector<std::uint32_t> colors = mesh.model.vertex_colors.get();
    const std::vector<std::uint32_t> original = triangles;
    const int stride = 141;
    for (std::size_t i = 0; i < original.size(); i += 303) triangles.insert(triangles.end(), original.begin() + static_cast<std::ptrdiff_t>(i), original.begin() + static_cast<std::ptrdiff_t>(i) + 3);
    for (std::uint32_t i = 0; i < 300; i += 3) triangles.insert(triangles.end(), {i, i, i + 1});
    // La hoja: una fila de triangulos de pie sobre la fila 70.
    for (int x = 0; x < 140; ++x) {
        const auto a = static_cast<std::uint32_t>(70 * stride + x);
        const auto top = static_cast<std::uint32_t>(vertices.size());
        asset::SkinnedVertex v = vertices[a];
        v.position.y += 1.0f;
        vertices.push_back(v);
        colors.push_back(0xFFFFFFFFu);
        mesh.canon.push_back(top);
        triangles.insert(triangles.end(), {a, a + 1, top});
    }
    asset::SkinnedVertex bad = vertices[0];
    bad.position.x = std::numeric_limits<float>::quiet_NaN();
    const auto nan = static_cast<std::uint32_t>(vertices.size());
    vertices.push_back(bad);
    colors.push_back(0);
    mesh.canon.push_back(nan);
    triangles.insert(triangles.end(), {0, 1, nan});
    triangles.insert(triangles.end(), {0, 1, 4'000'000'000u});
    mesh.model.vertices = std::move(vertices);
    mesh.model.vertex_colors = std::move(colors);
    mesh.model.submeshes[0].index_count = static_cast<std::uint32_t>(triangles.size());
    mesh.model.indices = std::move(triangles);
    return mesh;
}

// --- Lecturas de la jerarquia ---

// Los grupos: quien comparte esfera y error comparte decision.
struct Groups {
    static constexpr std::uint32_t kNone = UINT32_MAX;
    std::vector<std::array<float, 5>> data;          // centro, radio, error
    std::vector<float> shape;                        // la parte de ese error que es forma
    std::vector<std::uint32_t> cluster_self;         // por cluster: el grupo del que salio
    std::vector<std::uint32_t> node_parent;          // por nodo: su grupo (kNone = nada lo sustituye)
    std::vector<std::vector<std::uint32_t>> parents;  // por grupo: los que contienen lo que salio de el
    std::vector<std::uint32_t> by_error;             // de mayor a menor error
    bool orphan = false;                             // un cluster con un grupo que no esta en ningun nodo
    bool same_shape = true;                          // todos los de un grupo dicen la misma, bit a bit

    explicit Groups(const ClusterHierarchy& h) {
        std::map<std::array<std::uint32_t, 5>, std::uint32_t> ids;
        const auto key = [](const Vec3& center, float radius, float error) {
            const std::array<float, 5> values{center.x, center.y, center.z, radius, error};
            std::array<std::uint32_t, 5> bits;
            std::memcpy(bits.data(), values.data(), sizeof(bits));
            return std::pair(bits, values);
        };
        for (const HierarchyNode& node : h.nodes) {
            if (node.parent_error == asset::kNoParentError) {
                node_parent.push_back(kNone);
                continue;
            }
            const auto [bits, values] = key(node.lod_center, node.lod_radius, node.parent_error);
            const auto [it, inserted] = ids.try_emplace(bits, static_cast<std::uint32_t>(data.size()));
            if (inserted) {
                data.push_back(values);
                shape.push_back(node.parentShape());
            }
            same_shape = same_shape && shape[it->second] == node.parentShape();
            node_parent.push_back(it->second);
        }
        parents.resize(data.size());
        cluster_self.assign(h.clusters.size(), kNone);
        for (std::size_t n = 0; n < h.nodes.size(); ++n) {
            for (std::uint32_t c = h.nodes[n].first_cluster; c < h.nodes[n].first_cluster + h.nodes[n].cluster_count; ++c) {
                const HierarchyCluster& cluster = h.clusters[c];
                if (cluster.error == 0.0f) continue;
                const auto it = ids.find(key(cluster.lod_center, cluster.lod_radius, cluster.error).first);
                if (it == ids.end()) {
                    orphan = true;
                    continue;
                }
                cluster_self[c] = it->second;
                same_shape = same_shape && shape[it->second] == cluster.shape();
                if (node_parent[n] != kNone) parents[it->second].push_back(node_parent[n]);
            }
        }
        for (std::uint32_t g = 0; g < data.size(); ++g) {
            std::sort(parents[g].begin(), parents[g].end());
            parents[g].erase(std::unique(parents[g].begin(), parents[g].end()), parents[g].end());
            by_error.push_back(g);
        }
        std::stable_sort(by_error.begin(), by_error.end(), [&](std::uint32_t a, std::uint32_t b) { return data[a][4] > data[b][4]; });
    }
};

// Los triangulos (indices de vertice) que se dibujan con esas decisiones.
std::vector<std::uint32_t> cut(const ClusterHierarchy& h, const Groups& groups, const std::vector<char>& enough,
                               std::vector<std::uint32_t>* drawn = nullptr) {
    std::vector<std::uint32_t> out;
    for (std::size_t n = 0; n < h.nodes.size(); ++n) {
        const std::uint32_t parent = groups.node_parent[n];
        if (parent != Groups::kNone && enough[parent] != 0) continue;
        for (std::uint32_t c = h.nodes[n].first_cluster; c < h.nodes[n].first_cluster + h.nodes[n].cluster_count; ++c) {
            const std::uint32_t self = groups.cluster_self[c];
            if (self != Groups::kNone && enough[self] == 0) continue;
            const HierarchyCluster& cluster = h.clusters[c];
            if (drawn != nullptr) drawn->push_back(c);
            const std::uint8_t* t = &h.triangles[static_cast<std::size_t>(cluster.triangle_offset) * 4];
            for (std::uint32_t i = 0; i < cluster.triangleCount() * 3; ++i) out.push_back(h.vertices[cluster.vertex_offset + t[i]]);
        }
    }
    return out;
}

// Las aristas sin pareja en sentido contrario, por posicion.
struct Border {
    std::vector<std::pair<std::uint32_t, std::uint32_t>> edges;
    double length = 0.0;
};
Border border(const TestMesh& mesh, const std::vector<std::uint32_t>& triangles) {
    std::vector<std::uint64_t> edges;
    edges.reserve(triangles.size());
    for (std::size_t i = 0; i < triangles.size(); i += 3) {
        const std::uint32_t v[3] = {mesh.canon[triangles[i]], mesh.canon[triangles[i + 1]], mesh.canon[triangles[i + 2]]};
        if (v[0] == v[1] || v[1] == v[2] || v[2] == v[0]) continue;
        for (int k = 0; k < 3; ++k) {
            const std::uint32_t a = v[k], b = v[(k + 1) % 3];
            edges.push_back((static_cast<std::uint64_t>(std::min(a, b)) << 33) | (static_cast<std::uint64_t>(std::max(a, b)) << 1) |
                            (a > b ? 1u : 0u));
        }
    }
    std::sort(edges.begin(), edges.end());
    Border out;
    const std::vector<asset::SkinnedVertex>& vertices = mesh.model.vertices.get();
    for (std::size_t i = 0; i < edges.size();) {
        const std::uint64_t key = edges[i] >> 1;
        int balance = 0;
        for (; i < edges.size() && (edges[i] >> 1) == key; ++i) balance += (edges[i] & 1u) != 0 ? -1 : 1;
        if (balance == 0) continue;
        const auto a = static_cast<std::uint32_t>(key >> 32), b = static_cast<std::uint32_t>(key);
        out.edges.emplace_back(a, b);
        out.length += static_cast<double>(core::length(vertices[a].position - vertices[b].position)) * std::abs(balance);
    }
    return out;
}

// Puntos de una rejilla vista desde arriba que no tapa ningun triangulo.
struct Uncovered {
    std::size_t inside = 0;  // un agujero: no llega al borde del terreno
    double retreat = 0.0;    // cuanto se mete el borde del terreno (m)
};
Uncovered uncovered(const TestMesh& mesh, const std::vector<std::uint32_t>& triangles) {
    constexpr int kSide = 400;
    std::vector<char> covered(static_cast<std::size_t>(kSide) * kSide, 0);
    const std::vector<asset::SkinnedVertex>& vertices = mesh.model.vertices.get();
    // Centros en -10..10, sin caer en los vertices de la malla ni en su borde.
    const auto place = [](int i) { return -9.97 + 19.94 * (static_cast<double>(i) + 0.37) / kSide; };
    const auto cell = [](double p) { return (p + 9.97) / 19.94 * kSide - 0.37; };
    for (std::size_t i = 0; i < triangles.size(); i += 3) {
        const Vec3 &a = vertices[triangles[i]].position, &b = vertices[triangles[i + 1]].position, &c = vertices[triangles[i + 2]].position;
        const double ax = a.x, az = a.z, bx = b.x, bz = b.z, cx = c.x, cz = c.z;
        const double area = (bx - ax) * (cz - az) - (cx - ax) * (bz - az);
        if (std::abs(area) < 1e-12) continue;
        const int x0 = std::max(static_cast<int>(std::floor(cell(std::min({ax, bx, cx})))), 0);
        const int x1 = std::min(static_cast<int>(std::ceil(cell(std::max({ax, bx, cx})))), kSide - 1);
        const int z0 = std::max(static_cast<int>(std::floor(cell(std::min({az, bz, cz})))), 0);
        const int z1 = std::min(static_cast<int>(std::ceil(cell(std::max({az, bz, cz})))), kSide - 1);
        for (int z = z0; z <= z1; ++z) {
            for (int x = x0; x <= x1; ++x) {
                const double px = place(x), pz = place(z);
                const double u = ((bx - px) * (cz - pz) - (cx - px) * (bz - pz)) / area;
                const double v = ((cx - px) * (az - pz) - (ax - px) * (cz - pz)) / area;
                if (u >= -1e-9 && v >= -1e-9 && 1.0 - u - v >= -1e-9) covered[static_cast<std::size_t>(z) * kSide + static_cast<std::size_t>(x)] = 1;
            }
        }
    }
    // Lo que se ve desde fuera es el borde, que tambien se simplifica; lo demas,
    // un agujero.
    Uncovered out;
    std::vector<std::pair<int, int>> open;
    const auto visit = [&](int x, int z) {
        if (x < 0 || z < 0 || x >= kSide || z >= kSide) return;
        char& c = covered[static_cast<std::size_t>(z) * kSide + static_cast<std::size_t>(x)];
        if (c != 0) return;
        c = 2;
        open.emplace_back(x, z);
    };
    for (int i = 0; i < kSide; ++i) {
        visit(i, 0);
        visit(i, kSide - 1);
        visit(0, i);
        visit(kSide - 1, i);
    }
    while (!open.empty()) {
        const auto [x, z] = open.back();
        open.pop_back();
        out.retreat = std::max(out.retreat, 10.0 - std::max(std::abs(place(x)), std::abs(place(z))));
        visit(x - 1, z);
        visit(x + 1, z);
        visit(x, z - 1);
        visit(x, z + 1);
    }
    out.inside = static_cast<std::size_t>(std::count(covered.begin(), covered.end(), char{0}));
    return out;
}

struct Extent {
    double area = 0.0;
    double volume = 0.0;
};
Extent measure(const TestMesh& mesh, const std::vector<std::uint32_t>& triangles) {
    Extent out;
    const std::vector<asset::SkinnedVertex>& vertices = mesh.model.vertices.get();
    for (std::size_t i = 0; i < triangles.size(); i += 3) {
        const Vec3 &a = vertices[triangles[i]].position, &b = vertices[triangles[i + 1]].position, &c = vertices[triangles[i + 2]].position;
        const Vec3 n = core::cross(b - a, c - a);
        out.area += 0.5 * static_cast<double>(core::length(n));
        out.volume += static_cast<double>(core::dot(a, core::cross(b, c))) / 6.0;
    }
    return out;
}

ClusterHierarchy build(const TestMesh& mesh, unsigned threads, bool print = true) {
    ClusterHierarchy h;
    const asset::ClusterSource source = asset::virtualizableSource(mesh.model, mesh.opaque, 1);
    asset::ClusterBuildOptions options;
    options.threads = threads;
    options.low_priority = false;
    asset::buildClusterHierarchy(source, options, h);
    if (!print) return h;
    std::printf("%s: %llu triangulos, %zu clusteres en %zu nodos y %u niveles, %.0f ms, %.1f bytes por triangulo, %s\n",
                mesh.name.c_str(), static_cast<unsigned long long>(h.source_triangles), h.clusters.size(), h.nodes.size(), h.levels,
                static_cast<double>(h.build_seconds) * 1000.0, static_cast<double>(h.bytes()) / static_cast<double>(std::max<std::uint64_t>(h.source_triangles, 1)),
                h.closed ? "cerrada" : "abierta");
    struct Level {
        std::size_t clusters = 0, triangles = 0, roots = 0, root_triangles = 0;
        float low = std::numeric_limits<float>::max(), high = 0.0f;
    };
    std::vector<Level> levels(h.levels);
    for (const HierarchyNode& node : h.nodes) {
        for (std::uint32_t c = node.first_cluster; c < node.first_cluster + node.cluster_count; ++c) {
            const HierarchyCluster& cluster = h.clusters[c];
            Level& level = levels[cluster.level()];
            ++level.clusters;
            level.triangles += cluster.triangleCount();
            level.low = std::min(level.low, cluster.error);
            level.high = std::max(level.high, cluster.error);
            if (node.parent_error == asset::kNoParentError) {
                ++level.roots;
                level.root_triangles += cluster.triangleCount();
            }
        }
    }
    for (std::size_t l = 0; l < levels.size(); ++l) {
        const Level& level = levels[l];
        if (level.clusters == 0) continue;
        std::printf("    nivel %2zu: %6zu clusteres %8zu triangulos (%5.1f por cluster) error %.2e..%.2e", l, level.clusters,
                    level.triangles, static_cast<double>(level.triangles) / static_cast<double>(level.clusters),
                    static_cast<double>(level.low), static_cast<double>(level.high));
        if (level.roots != 0) std::printf("  sin padre: %zu (%zu triangulos)", level.roots, level.root_triangles);
        std::printf("\n");
    }
    return h;
}

// --- Las pruebas de cada malla ---

void testStructure(const TestMesh& mesh, const ClusterHierarchy& h) {
    const std::vector<asset::SkinnedVertex>& vertices = mesh.model.vertices.get();
    bool limits = !h.clusters.empty();
    bool ranges = true;
    bool bounds = true;
    bool order = true;
    bool totals = true;
    bool floors = true;
    std::size_t covered = 0;
    std::size_t material = 0;
    std::vector<std::array<std::uint32_t, 4>> leaves;  // triangulo (empezando por el menor) y material
    for (std::size_t n = 0; n < h.nodes.size(); ++n) {
        const HierarchyNode& node = h.nodes[n];
        limits = limits && node.cluster_count >= 1 && node.cluster_count <= asset::kNodeMaxClusters;
        ranges = ranges && node.first_cluster == covered;
        covered += node.cluster_count;
        while (material < h.materials.size() && n >= h.materials[material].first_node + h.materials[material].node_count) ++material;
        order = order && material < h.materials.size() && node.material == h.materials[material].material;
        if (order && n > h.materials[material].first_node) order = h.nodes[n - 1].parent_error >= node.parent_error;
        float min_error = std::numeric_limits<float>::max();
        float min_shape = std::numeric_limits<float>::max();
        std::uint32_t triangles = 0;
        for (std::uint32_t c = node.first_cluster; c < node.first_cluster + node.cluster_count && c < h.clusters.size(); ++c) {
            const HierarchyCluster& cluster = h.clusters[c];
            limits = limits && cluster.vertexCount() >= 3 && cluster.vertexCount() <= asset::kClusterMaxVertices &&
                     cluster.triangleCount() >= 1 && cluster.triangleCount() <= asset::kClusterMaxTriangles;
            min_error = std::min(min_error, cluster.error);
            min_shape = std::min(min_shape, cluster.shape());
            triangles += cluster.triangleCount();
            const std::size_t first = static_cast<std::size_t>(cluster.triangle_offset) * 4;
            if (cluster.vertex_offset + cluster.vertexCount() > h.vertices.size() || first + cluster.triangleCount() * 3 > h.triangles.size()) {
                ranges = false;
                continue;
            }
            for (std::uint32_t v = 0; v < cluster.vertexCount(); ++v) {
                const std::uint32_t index = h.vertices[cluster.vertex_offset + v];
                if (index >= vertices.size()) {
                    ranges = false;
                    continue;
                }
                const Vec3 d = vertices[index].position - cluster.center;
                bounds = bounds && core::length(d) <= cluster.radius && std::abs(d.x) <= cluster.half_extent.x &&
                         std::abs(d.y) <= cluster.half_extent.y && std::abs(d.z) <= cluster.half_extent.z;
                const Vec3 e = vertices[index].position - node.center;
                bounds = bounds && std::abs(e.x) <= node.half_extent.x && std::abs(e.y) <= node.half_extent.y &&
                         std::abs(e.z) <= node.half_extent.z;
                // La esfera del grupo contiene la geometria: el error se proyecta
                // desde el punto mas cercano.
                bounds = bounds && core::length(vertices[index].position - node.lod_center) <= node.lod_radius * 1.0001f;
            }
            for (std::uint32_t t = 0; t < cluster.triangleCount(); ++t) {
                const std::uint8_t* local = &h.triangles[first + t * 3];
                if (local[0] >= cluster.vertexCount() || local[1] >= cluster.vertexCount() || local[2] >= cluster.vertexCount()) {
                    ranges = false;
                    continue;
                }
                if (cluster.error != 0.0f) continue;
                std::uint32_t v[3] = {h.vertices[cluster.vertex_offset + local[0]], h.vertices[cluster.vertex_offset + local[1]],
                                      h.vertices[cluster.vertex_offset + local[2]]};
                while (v[0] > v[1] || v[0] > v[2]) std::rotate(v, v + 1, v + 3);
                leaves.push_back({v[0], v[1], v[2], node.material});
            }
        }
        totals = totals && min_error == node.min_error && triangles == node.triangleCount();
        // La cota por abajo del nodo no puede quitar ninguno, ni ser inutil.
        floors = floors && node.minShape() <= min_shape && node.minShape() + min_error / 128.0f >= min_shape * 0.99f;
    }
    check(limits, mesh.name + ": topes de vertices, triangulos y clusteres por nodo");
    check(ranges && covered == h.clusters.size(), mesh.name + ": todos los clusteres en un nodo y los indices en rango");
    check(order && totals, mesh.name + ": nodos por material y de mayor a menor error, con sus totales");
    check(floors, mesh.name + ": el menor error de forma de cada nodo, bien acotado");
    // El orden de las sombras: los mismos nodos en cada material, por su forma.
    bool shadow = h.shadow_nodes.size() == h.nodes.size();
    std::vector<char> seen(h.nodes.size(), 0);
    for (const asset::HierarchyMaterial& m : h.materials) {
        for (std::uint32_t i = m.first_node; shadow && i < m.first_node + m.node_count; ++i) {
            const std::uint32_t n = h.shadow_nodes[i];
            shadow = n >= m.first_node && n < m.first_node + m.node_count && seen[n] == 0;
            if (!shadow) break;
            seen[n] = 1;
            shadow = i == m.first_node || h.nodes[h.shadow_nodes[i - 1]].parentShape() >= h.nodes[n].parentShape();
        }
    }
    check(shadow, mesh.name + ": el orden de las sombras tiene los mismos nodos, de mayor a menor");
    check(bounds, mesh.name + ": cajas y esferas contienen sus vertices");

    // El nivel 0 es la malla: los mismos triangulos, con su material y su sentido.
    std::vector<std::array<std::uint32_t, 4>> expected;
    for (const asset::SubMesh& submesh : mesh.model.submeshes) {
        if (mesh.opaque[submesh.material] == 0) continue;
        const std::vector<std::uint32_t>& indices = mesh.model.indices.get();
        for (std::uint32_t i = submesh.first_index; i < submesh.first_index + submesh.index_count; i += 3) {
            std::uint32_t v[3] = {indices[i], indices[i + 1], indices[i + 2]};
            if (std::max({v[0], v[1], v[2]}) >= vertices.size()) continue;
            if (mesh.canon[v[0]] == mesh.canon[v[1]] || mesh.canon[v[1]] == mesh.canon[v[2]] || mesh.canon[v[2]] == mesh.canon[v[0]]) continue;
            if (std::isnan(vertices[v[0]].position.x + vertices[v[1]].position.x + vertices[v[2]].position.x)) continue;
            while (v[0] > v[1] || v[0] > v[2]) std::rotate(v, v + 1, v + 3);
            expected.push_back({v[0], v[1], v[2], submesh.material});
        }
    }
    std::sort(expected.begin(), expected.end());
    std::sort(leaves.begin(), leaves.end());
    check(leaves == expected && h.source_triangles == expected.size(), mesh.name + ": el nivel 0 es la malla original, triangulo a triangulo");
}

void testMonotone(const TestMesh& mesh, const ClusterHierarchy& h, const Groups& groups) {
    bool errors = true;
    bool shapes = groups.same_shape;
    bool spheres = true;
    for (std::uint32_t g = 0; g < groups.data.size(); ++g) {
        const auto& child = groups.data[g];
        errors = errors && child[4] > 0.0f && std::isfinite(child[4]);
        shapes = shapes && groups.shape[g] > 0.0f && groups.shape[g] <= child[4];
        for (const std::uint32_t p : groups.parents[g]) {
            const auto& parent = groups.data[p];
            errors = errors && parent[4] > child[4];
            shapes = shapes && groups.shape[p] > groups.shape[g];
            const Vec3 d = Vec3{child[0], child[1], child[2]} - Vec3{parent[0], parent[1], parent[2]};
            spheres = spheres && core::length(d) + child[3] <= parent[3] * 1.000001f;
        }
    }
    check(!groups.orphan, mesh.name + ": el grupo de cada cluster simplificado esta en la jerarquia");
    check(errors, mesh.name + ": el error crece de cada grupo al siguiente");
    check(shapes, mesh.name + ": el error de forma tambien, es parte del otro y es igual en todo el grupo");
    check(spheres, mesh.name + ": la esfera de cada grupo contiene las de lo que hay debajo");
    // La esfera del modelo contiene todas: la CPU corta con ella los nodos.
    bool root = true;
    for (const HierarchyNode& node : h.nodes) {
        root = root && core::length(node.lod_center - h.lod_center) + node.lod_radius <= h.lod_radius * 1.000001f;
    }
    check(root, mesh.name + ": la esfera del modelo contiene las de todos los grupos");
}

void testCuts(const TestMesh& mesh, const ClusterHierarchy& h, const Groups& groups, int count) {
    const std::vector<char> none(groups.data.size(), 0);
    const std::vector<std::uint32_t> full = cut(h, groups, none);
    const Border original = border(mesh, full);
    const Extent whole = measure(mesh, full);
    std::vector<char> on_border(mesh.canon.size(), 0);
    for (const auto& [a, b] : original.edges) on_border[a] = on_border[b] = 1;
    check(full.size() / 3 == h.source_triangles, mesh.name + ": si nada basta, se dibuja la malla original entera");
    check(mesh.closed == original.edges.empty() && h.closed == mesh.closed, mesh.name + ": cerrada o abierta, como se hizo");

    std::mt19937 random(1234);
    std::uniform_real_distribution<float> unit(0.0f, 1.0f);
    std::size_t cracks = 0;
    std::size_t bad_length = 0;
    std::size_t bad_volume = 0;
    std::size_t doubled = 0;
    std::size_t not_monotone = 0;
    std::size_t smallest = SIZE_MAX;
    std::size_t largest = 0;
    std::size_t mixed = 0;
    std::size_t holes = 0;
    std::size_t bad_retreat = 0;
    std::vector<char> enough(groups.data.size());
    std::size_t wrong_shadow = 0;
    for (int i = 0; i < count; ++i) {
        const bool camera = i % 3 == 1;
        const bool shadow = i % 3 == 2;
        float allowed = 0.0f;
        if (shadow) {
            // Una sombra: el mismo error de forma para todo el modelo.
            allowed = h.lod_radius * std::pow(10.0f, -6.0f + 5.0f * unit(random));
            for (std::size_t g = 0; g < enough.size(); ++g) enough[g] = groups.shape[g] <= allowed ? 1 : 0;
        } else if (camera) {
            // Una camara cualquiera, dentro o fuera, con cualquier exigencia.
            asset::ClusterView view;
            const float reach = h.lod_radius * (0.2f + 6.0f * unit(random) * unit(random));
            view.camera = h.lod_center + direction(unit(random), unit(random)) * reach;
            view.near_distance = 0.01f * h.lod_radius;
            view.scale = std::pow(10.0f, 1.0f + 3.0f * unit(random));
            for (std::size_t g = 0; g < enough.size(); ++g) {
                const auto& d = groups.data[g];
                enough[g] = asset::groupIsEnough(d[4], Vec3{d[0], d[1], d[2]}, d[3], view) ? 1 : 0;
            }
            // Lo que basta arriba basta debajo (si no, se dibujaria dos veces).
            for (std::size_t g = 0; g < enough.size(); ++g) {
                for (const std::uint32_t p : groups.parents[g]) not_monotone += (enough[p] != 0 && enough[g] == 0) ? 1 : 0;
            }
        } else {
            // Al azar, grupo a grupo, desde lo mas simple: cualquier mezcla.
            const float chance = std::pow(unit(random), 2.0f);
            for (const std::uint32_t g : groups.by_error) {
                bool value = unit(random) < chance;
                for (const std::uint32_t p : groups.parents[g]) value = value || enough[p] != 0;
                enough[g] = value ? 1 : 0;
            }
        }
        std::vector<std::uint32_t> drawn;
        const std::vector<std::uint32_t> triangles = cut(h, groups, enough, &drawn);
        if (shadow) {
            // Lo mismo que hacen la CPU (los primeros nodos) y virtual_shadow.task.
            std::vector<std::uint32_t> gpu;
            for (const asset::HierarchyMaterial& m : h.materials) {
                const auto first = h.shadow_nodes.begin() + m.first_node;
                const auto last = std::partition_point(first, first + m.node_count, [&](std::uint32_t n) {
                    return h.nodes[n].parentShape() > allowed;
                });
                for (auto it = first; it != last; ++it) {
                    const HierarchyNode& node = h.nodes[*it];
                    if (!(node.parentShape() > allowed && node.minShape() <= allowed)) continue;
                    for (std::uint32_t c = node.first_cluster; c < node.first_cluster + node.cluster_count; ++c) {
                        if (h.clusters[c].shape() <= allowed) gpu.push_back(c);
                    }
                }
            }
            std::sort(gpu.begin(), gpu.end());
            std::vector<std::uint32_t> expected = drawn;
            std::sort(expected.begin(), expected.end());
            wrong_shadow += gpu != expected ? 1 : 0;
        }
        smallest = std::min(smallest, triangles.size() / 3);
        largest = std::max(largest, triangles.size() / 3);
        std::uint32_t low = UINT32_MAX, high = 0;
        float error = 0.0f;
        for (const std::uint32_t c : drawn) {
            low = std::min(low, h.clusters[c].level());
            high = std::max(high, h.clusters[c].level());
            error = std::max(error, h.clusters[c].error);
        }
        mixed += high > low + 1 ? 1 : 0;
        if (mesh.ground) {
            const Uncovered open = uncovered(mesh, triangles);
            holes += open.inside;
            // (Con un paso de la rejilla de margen.)
            bad_retreat += open.retreat > static_cast<double>(error) + 0.1 ? 1 : 0;
        }
        const Border edges = border(mesh, triangles);
        for (const auto& [a, b] : edges.edges) cracks += (on_border[a] == 0 || on_border[b] == 0) ? 1 : 0;
        // El borde simplificado nunca es mas largo que el de la malla: una grieta
        // entre dos puntos del borde sumaria la suya.
        bad_length += edges.length > original.length * 1.0001 + 1e-9 ? 1 : 0;
        const Extent extent = measure(mesh, triangles);
        doubled += extent.area > whole.area * 1.05 ? 1 : 0;
        if (mesh.closed) bad_volume += std::abs(extent.volume - whole.volume) > whole.area * static_cast<double>(error) + 1e-6 ? 1 : 0;
    }
    std::printf("    %d cortes, de %zu a %zu triangulos; %zu mezclan tres niveles o mas\n", count, smallest, largest, mixed);
    if (!mesh.repeated) {
        check(cracks == 0, mesh.name + ": ningun corte abre una grieta (" + std::to_string(cracks) + " aristas sueltas)");
        check(bad_length == 0, mesh.name + ": el borde de ningun corte es mas largo que el de la malla");
    }
    if (mesh.ground) {
        const Uncovered open = uncovered(mesh, full);
        check(open.inside == 0 && open.retreat == 0.0 && holes == 0,
              mesh.name + ": desde arriba, ningun corte tiene agujeros (" + std::to_string(holes) + " puntos)");
        check(bad_retreat == 0, mesh.name + ": el borde se mete como mucho lo que dice el error (" + std::to_string(bad_retreat) + " cortes)");
    }
    check(bad_volume == 0 && doubled == 0, mesh.name + ": ningun corte pierde ni repite un trozo");
    check(not_monotone == 0, mesh.name + ": con una camara, lo que basta arriba basta debajo");
    check(wrong_shadow == 0, mesh.name + ": una sombra dibuja el corte de su error de forma (" + std::to_string(wrong_shadow) + " mal)");
}

// Cuanto se separan de verdad la superficie y la textura, frente a lo que dice
// el error de cada cluster.
void testError(const TestMesh& mesh, const ClusterHierarchy& h) {
    if (!mesh.distance) return;
    const std::vector<asset::SkinnedVertex>& vertices = mesh.model.vertices.get();
    struct Stat {
        double worst = 0.0, sum = 0.0;
        std::size_t over = 0, count = 0;
        void add(float value, float error) {
            const double ratio = static_cast<double>(value) / static_cast<double>(error);
            worst = std::max(worst, ratio);
            sum += ratio;
            over += ratio > 1.0 ? 1 : 0;
            ++count;
        }
        double mean() const { return count > 0 ? sum / static_cast<double>(count) : 0.0; }
        double percent() const { return count > 0 ? 100.0 * static_cast<double>(over) / static_cast<double>(count) : 0.0; }
    };
    Stat surface;
    Stat shape;
    Stat texture;
    // Lo que ya se separaba la malla original de la superficie de verdad.
    double base = 0.0;
    double base_slide = 0.0;
    for (int pass = 0; pass < 2; ++pass) {
        for (const HierarchyCluster& cluster : h.clusters) {
            if ((cluster.error == 0.0f) != (pass == 0)) continue;
            const std::uint8_t* t = &h.triangles[static_cast<std::size_t>(cluster.triangle_offset) * 4];
            for (std::uint32_t i = 0; i < cluster.triangleCount(); ++i, t += 3) {
                const asset::SkinnedVertex* v[3];
                for (int k = 0; k < 3; ++k) v[k] = &vertices[h.vertices[cluster.vertex_offset + t[k]]];
                const Vec3 p = (v[0]->position + v[1]->position + v[2]->position) * (1.0f / 3.0f);
                const core::Vec2 uv{(v[0]->uv.x + v[1]->uv.x + v[2]->uv.x) / 3.0f, (v[0]->uv.y + v[1]->uv.y + v[2]->uv.y) / 3.0f};
                const float distance = mesh.distance(p);
                const float slide = mesh.slide(p, uv);
                if (pass == 0) {
                    base = std::max(base, static_cast<double>(distance));
                    base_slide = std::max(base_slide, static_cast<double>(slide));
                } else {
                    surface.add(std::max(distance - static_cast<float>(base), 0.0f), cluster.error);
                    shape.add(std::max(distance - static_cast<float>(base), 0.0f), cluster.shape());
                    texture.add(std::max(slide - static_cast<float>(base_slide), 0.0f), cluster.error);
                }
            }
        }
    }
    std::printf("    superficie: media %.2f del error, peor %.2f, se pasa el %.2f %%; textura: media %.2f, peor %.2f, se pasa el %.2f %%\n",
                surface.mean(), surface.worst, surface.percent(), texture.mean(), texture.worst, texture.percent());
    std::printf("    forma: media %.2f de su error, peor %.2f, se pasa el %.2f %%\n", shape.mean(), shape.worst, shape.percent());
    check(surface.percent() < 1.0 && surface.worst < 4.0, mesh.name + ": la superficie no se separa mas de lo que dice el error");
    check(shape.percent() < 2.0 && shape.worst < 4.0, mesh.name + ": ni de lo que dice el error de forma");
    check(texture.percent() < 3.0 && texture.worst < 6.0, mesh.name + ": la textura no resbala mas de lo que dice el error");
}

void testMesh(const TestMesh& mesh, int cuts) {
    const ClusterHierarchy h = build(mesh, std::max(std::thread::hardware_concurrency() / 2, 1u));
    testStructure(mesh, h);
    if (h.empty()) return;
    const Groups groups(h);
    testMonotone(mesh, h, groups);
    testCuts(mesh, h, groups, cuts);
    testError(mesh, h);
}

bool same(const ClusterHierarchy& a, const ClusterHierarchy& b) {
    const auto equal = [](const auto& x, const auto& y) {
        return x.size() == y.size() && (x.empty() || std::memcmp(x.data(), y.data(), x.size() * sizeof(x[0])) == 0);
    };
    return equal(a.clusters, b.clusters) && equal(a.nodes, b.nodes) && equal(a.materials, b.materials) &&
           equal(a.vertices, b.vertices) && equal(a.triangles, b.triangles) && a.closed == b.closed && a.levels == b.levels &&
           a.lod_radius == b.lod_radius && a.source_triangles == b.source_triangles;
}

void testThreadsAndCache() {
    const TestMesh mesh = sphere("Hilos y cache", 256, 128, 1, [](float, float) { return std::size_t{0}; });
    const ClusterHierarchy one = build(mesh, 1, false);
    const ClusterHierarchy many = build(mesh, 7, false);
    check(!one.empty() && same(one, many), "La jerarquia es la misma con uno o varios hilos");

    const asset::ClusterSource source = asset::virtualizableSource(mesh.model, mesh.opaque, 1);
    const std::uint64_t key = asset::clusterSourceKey(source);
    check(key == asset::clusterSourceKey(asset::virtualizableSource(mesh.model, mesh.opaque, 1)), "La clave de la cache es estable");
    TestMesh moved = mesh;
    moved.model.vertices[100].position.y += 0.001f;
    check(key != asset::clusterSourceKey(asset::virtualizableSource(moved.model, moved.opaque, 1)), "Mover un vertice cambia la clave");
    check(!same(one, build(moved, 7, false)) && same(one, build(mesh, 7, false)), "Y el modelo de partida no se toca");

    const std::filesystem::path folder = std::filesystem::temp_directory_path() / "cramion_cluster_tests";
    std::error_code ec;
    std::filesystem::remove_all(folder, ec);
    const std::filesystem::path file = folder / "prueba.crclusters";
    ClusterHierarchy read;
    check(!asset::readClusterHierarchy(file, key, read), "Sin archivo no hay nada que leer");
    check(asset::writeClusterHierarchy(file, key, one) && asset::readClusterHierarchy(file, key, read) && same(one, read),
          "Escribir y leer da la misma jerarquia");
    check(!asset::readClusterHierarchy(file, key + 1, read) && read.empty(), "Con otra clave no vale");
    {
        std::fstream stream(file, std::ios::binary | std::ios::in | std::ios::out);
        stream.seekp(static_cast<std::streamoff>(std::filesystem::file_size(file) / 2));
        stream.put('\x5A').put('\x5A').put('\x5A');
    }
    check(!asset::readClusterHierarchy(file, key, read) && read.empty(), "Un archivo estropeado no vale");
    std::filesystem::resize_file(file, 1000, ec);
    check(!asset::readClusterHierarchy(file, key, read), "Un archivo cortado no vale");
    std::filesystem::remove_all(folder, ec);

    // Cancelada a medias: false y nada a medio hacer.
    std::atomic<bool> cancel{true};
    asset::ClusterBuildOptions options;
    options.threads = 4;
    options.cancel = &cancel;
    ClusterHierarchy half;
    check(!asset::buildClusterHierarchy(source, options, half), "Cancelar la construccion la deja sin hacer");
}

void testEligibility() {
    TestMesh mesh = sphere("Que entra", 200, 120, 2, [](float, float v) { return v < 0.5f ? std::size_t{0} : std::size_t{1}; });
    const auto triangles = [&](const std::vector<std::uint8_t>& opaque, std::uint64_t min_triangles) {
        return asset::virtualizableSource(mesh.model, opaque, min_triangles).eligibleTriangles();
    };
    check(triangles({1, 1}, 1) == mesh.model.indices.size() / 3 && triangles({1, 0}, 1) == mesh.model.submeshes[0].index_count / 3 &&
              triangles({0, 0}, 1) == 0,
          "Solo cuentan los triangulos de los materiales opacos");
    check(triangles({1, 1}, 1'000'000) == 0, "Una malla pequena no entra");
    mesh.model.animations.push_back(asset::AnimationClip{});
    check(triangles({1, 1}, 1) == 0, "Un modelo animado no entra");
    mesh.model.animations.clear();
    mesh.model.blend_shapes.push_back(asset::BlendShape{});
    check(triangles({1, 1}, 1) == 0, "Un modelo con formas de mezcla no entra");
    mesh.model.blend_shapes.clear();
    // Con LODs a mano (y con el ajuste Off / Manual de la importacion), como lo dejo su autor.
    const TestMesh level = sphere("Nivel", 40, 20, 2, [](float, float v) { return v < 0.5f ? std::size_t{0} : std::size_t{1}; });
    const bool entered = triangles({1, 1}, 1) > 0;
    check(entered && asset::setManualLods(mesh.model, {&level.model}) == 1 && triangles({1, 1}, 1) == 0,
          "Un modelo con LODs a mano no entra");
}

// --- Medida ---

int measureLarge(double millions, unsigned threads) {
    const int rings = std::max(static_cast<int>(std::sqrt(millions * 1e6 / 4.0)), 8);
    std::printf("Haciendo la malla...\n");
    const TestMesh mesh = sphere("Esfera grande", rings * 2, rings, 1, [](float, float) { return std::size_t{0}; });
    const auto start = std::chrono::steady_clock::now();
    const asset::ClusterSource source = asset::virtualizableSource(mesh.model, mesh.opaque, 1);
    const std::uint64_t key = asset::clusterSourceKey(source);
    const auto keyed = std::chrono::steady_clock::now();
    std::printf("Clave en %.0f ms\n", std::chrono::duration<double, std::milli>(keyed - start).count());
    const ClusterHierarchy h = build(mesh, threads);
    const std::filesystem::path file = std::filesystem::temp_directory_path() / "cramion_cluster_tests_medida.crclusters";
    const auto a = std::chrono::steady_clock::now();
    const bool written = asset::writeClusterHierarchy(file, key, h);
    const auto b = std::chrono::steady_clock::now();
    ClusterHierarchy read;
    const bool ok = written && asset::readClusterHierarchy(file, key, read) && same(h, read);
    const auto c = std::chrono::steady_clock::now();
    std::printf("Con %u hilos: %.2f s. Cache: %.1f MB, escribir %.0f ms, leer %.0f ms (%s). Malla: %.1f MB de vertices e indices\n", threads,
                static_cast<double>(h.build_seconds), static_cast<double>(h.bytes()) / 1048576.0,
                std::chrono::duration<double, std::milli>(b - a).count(), std::chrono::duration<double, std::milli>(c - b).count(),
                ok ? "igual" : "DISTINTA",
                static_cast<double>(mesh.model.vertices.size() * sizeof(asset::SkinnedVertex) + mesh.model.indices.size() * 4) / 1048576.0);
    std::error_code ec;
    std::filesystem::remove(file, ec);
    return ok ? 0 : 1;
}

// Lo que da la espalda solo se puede descartar si la malla es cerrada y todas sus
// piezas miran hacia fuera.
void testOrientation() {
    std::printf("Hacia donde miran las piezas\n");
    const auto one = [](float, float) { return std::size_t{0}; };
    const TestMesh out = sphere("Hacia fuera", 64, 48, 1, one);
    check(build(out, 1, false).closed, "Esfera hacia fuera: se puede descartar lo que da la espalda");
    // Del reves: cada triangulo con dos vertices cambiados.
    const auto flip = [](std::vector<std::uint32_t> indices) {
        for (std::size_t i = 0; i + 2 < indices.size(); i += 3) std::swap(indices[i + 1], indices[i + 2]);
        return indices;
    };
    TestMesh reversed = out;
    reversed.model.indices = flip(out.model.indices.get());
    check(!build(reversed, 1, false).closed, "Esfera del reves: no");
    // Una dentro de otra: la de dentro (la mitad de grande), del reves o no.
    const auto nested = [&](bool inside_out) {
        TestMesh pair = out;
        std::vector<asset::SkinnedVertex> vertices = out.model.vertices.get();
        std::vector<std::uint32_t> indices = out.model.indices.get();
        const auto base = static_cast<std::uint32_t>(vertices.size());
        const std::vector<std::uint32_t> inner = inside_out ? flip(indices) : indices;
        for (std::uint32_t v = 0; v < base; ++v) {
            vertices.push_back(vertices[v]);
            vertices.back().position = vertices[v].position * 0.5f;
        }
        for (const std::uint32_t i : inner) indices.push_back(i + base);
        pair.model.submeshes[0].index_count = static_cast<std::uint32_t>(indices.size());
        pair.model.vertices = std::move(vertices);
        pair.model.indices = std::move(indices);
        return build(pair, 1, false).closed;
    };
    check(nested(false), "Dos esferas hacia fuera: si");
    check(!nested(true), "Con un hueco dentro: no");
}

}  // namespace

int main(int argc, char** argv) {
    if (argc >= 3 && std::string(argv[1]) == "--medir") {
        return measureLarge(std::atof(argv[2]), argc >= 4 ? static_cast<unsigned>(std::atoi(argv[3])) : 4u);
    }
    const auto one = [](float, float) { return std::size_t{0}; };
    const TestMesh ball = sphere("Esfera", 384, 192, 1, one);
    testMesh(ball, 60);
    testMesh(sphere("Tres materiales", 256, 160, 3,
                    [](float u, float v) {
                        return static_cast<std::size_t>(std::sin(u * 40.0f) * std::sin(v * 25.0f) > 0.2f ? 1 : v > 0.7f ? 2 : 0);
                    }),
             60);
    testMesh(terrain("Terreno", 256, false), 40);
    testMesh(terrain("Terreno con lightmap", 256, true), 40);
    testMesh(flatShaded(sphere("Esfera", 200, 120, 1, one)), 40);
    testMesh(gravel("Grava", 4000), 40);
    testMesh(broken(), 40);
    {
        // Un material que no entra: lo que comparte con los demas no se mueve nunca.
        TestMesh part = sphere("Con un material fuera", 256, 160, 2, [](float, float v) { return v < 0.3f ? std::size_t{1} : std::size_t{0}; });
        part.opaque = {1, 0};
        part.closed = false;
        testMesh(part, 40);
        const ClusterHierarchy h = build(part, 4, false);
        const Groups groups(h);
        const Border full = border(part, cut(h, groups, std::vector<char>(groups.data.size(), 0)));
        const Border simple = border(part, cut(h, groups, std::vector<char>(groups.data.size(), 1)));
        check(full.edges == simple.edges && !full.edges.empty(), "Con un material fuera: su borde es el mismo en lo mas simple");
    }
    testOrientation();
    testThreadsAndCache();
    testEligibility();
    std::printf("\n%d comprobaciones, %d fallos\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
