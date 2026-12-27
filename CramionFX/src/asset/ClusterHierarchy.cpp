// Construccion de la jerarquia de clusteres (ver ClusterHierarchy.h). El metodo
// es el de Nanite (Brian Karis, "Nanite: A Deep Dive", 2021) como lo resume
// clusterlod.h de meshoptimizer (Arseny Kapoulkine, MIT): agrupar clusteres
// vecinos, fijar lo que comparten con otros grupos, simplificar cada grupo y
// volver a partirlo. Lo que cambia aqui:
//
//   - Los grupos de un nivel no dependen entre si: van en varios hilos, cada uno
//     con su copia pequena de los vertices (el coste va con el grupo, no con el
//     modelo) y el resultado sale igual con cualquier numero de hilos.
//   - Varios materiales en el mismo grupo: el borde entre dos materiales es una
//     costura (los dos lados se mueven a la vez) en vez de quedarse fijo para
//     siempre, y cada cluster es de un solo material.
//   - Un grupo que no baja no se abandona: sus clusteres entran en el nivel
//     siguiente, donde se agrupan con otros y sus bordes dejan de estar fijos.
//   - El error de las UV se mide en distancia: cuanto resbala la textura.
//   - Aparte, el error de solo la forma, medido sobre la malla ya simplificada: con
//     el eligen las sombras, que no ven normales, texturas ni colores.

#include "CramionFX/asset/ClusterHierarchy.h"

#include "CramionFX/asset/TextureCompression.h"

#include <meshoptimizer.h>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <numeric>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <utility>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace cramion::asset {
namespace {

using core::Vec3;

// Cambia al cambiar el resultado del constructor o el formato: las caches de
// antes dejan de valer.
constexpr std::uint32_t kBuilderVersion = 3;

// Clusteres por grupo (meshopt_partitionClusters llega a un tercio mas: 21).
constexpr std::size_t kGroupTarget = 16;
// La malla de partida se trocea antes de hacer los clusteres, para repartirla
// entre los hilos.
constexpr std::size_t kChunkTriangles = 32768;
// Un grupo vale si se queda en menos de esto (de sus triangulos).
constexpr float kAcceptTriangles = 0.85f;
// Veces que un cluster puede entrar en un grupo que no baja antes de quedarse
// como esta para siempre.
constexpr int kMaxRetries = 3;
// Se deja de simplificar al llegar a esto (por material): lo mas lejano.
constexpr std::size_t kRootTriangles = 16;

// Atributos de meshopt_simplifyWithAttributes: normal (3), UV (2), UV de
// lightmap (2) y color de vertice (4). El error de un atributo es la raiz del
// area que cambia por lo que cambia por su peso: con 0,5, girar la normal 30
// grados en un trozo de 1 cm cuenta como mover la superficie 2,5 mm. Con el tope
// (ErrorClamped) nunca mas que el tamano de ese trozo: un trozo mas pequeno que
// un pixel siempre se puede quitar.
constexpr std::size_t kAttributes = 11;
constexpr float kNormalWeight = 0.5f;
constexpr float kColorWeight = 0.35f;

// --- Hilos ---

void lowerPriority() {
#if defined(_WIN32)
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#endif
}

// Reparte [0, count) entre los hilos de la construccion. Hilos propios y no los
// del motor (core::parallelFor): son segundos de trabajo, y ocuparian los que el
// juego necesita en cada frame.
class Workers {
public:
    Workers(unsigned threads, bool low_priority) : threads_(std::max(threads, 1u)), low_priority_(low_priority) {}
    unsigned count() const { return threads_; }

    // body(indice, hilo): cada indice una vez; hilo < count().
    void run(std::size_t count, const std::function<void(std::size_t, unsigned)>& body) const {
        const unsigned threads = static_cast<unsigned>(std::min<std::size_t>(threads_, count));
        if (threads <= 1) {
            for (std::size_t i = 0; i < count; ++i) body(i, 0);
            return;
        }
        std::atomic<std::size_t> next{0};
        const auto work = [&](unsigned thread) {
            for (std::size_t i = next++; i < count; i = next++) body(i, thread);
        };
        std::vector<std::thread> pool;
        pool.reserve(threads - 1);
        for (unsigned t = 1; t < threads; ++t) {
            pool.emplace_back([&, t] {
                if (low_priority_) lowerPriority();
                work(t);
            });
        }
        work(0);
        for (std::thread& thread : pool) thread.join();
    }

    // Lo mismo por tramos: body(principio, fin).
    void ranges(std::size_t count, std::size_t grain, const std::function<void(std::size_t, std::size_t)>& body) const {
        const std::size_t parts = std::clamp<std::size_t>(count / std::max<std::size_t>(grain, 1), 1, threads_ * 4u);
        run(parts, [&](std::size_t part, unsigned) { body(count * part / parts, count * (part + 1) / parts); });
    }

private:
    unsigned threads_;
    bool low_priority_;
};

// --- Tabla (clave -> indice local) que se vacia sin recorrerla ---
class LocalMap {
public:
    void begin(std::size_t expected) {
        const std::size_t size = std::bit_ceil(std::max<std::size_t>(expected * 2, 64));
        if (slots_.size() < size) {
            slots_.assign(size, Slot{});
            stamp_ = 0;
        }
        mask_ = slots_.size() - 1;
        if (++stamp_ == 0) {  // (vuelta entera del contador)
            slots_.assign(slots_.size(), Slot{});
            stamp_ = 1;
        }
    }
    // El valor de `key`; si no estaba, `next` (y lo guarda).
    std::uint32_t insert(std::uint64_t key, std::uint32_t next) {
        std::size_t h = static_cast<std::size_t>((key * 0x9E3779B97F4A7C15ull) >> 32) & mask_;
        while (slots_[h].stamp == stamp_) {
            if (slots_[h].key == key) return slots_[h].value;
            h = (h + 1) & mask_;
        }
        slots_[h] = Slot{key, next, stamp_};
        return next;
    }

private:
    struct Slot {
        std::uint64_t key = 0;
        std::uint32_t value = 0;
        std::uint32_t stamp = 0;
    };
    std::vector<Slot> slots_;
    std::size_t mask_ = 0;
    std::uint32_t stamp_ = 0;
};

// --- Soldado por posicion ---

bool finite(const Vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

// Vertices (canonicos) con alguna arista sin su pareja en sentido contrario: los
// bordes de la malla. Vacio: es cerrada.
std::vector<std::uint32_t> openVertices(const std::vector<std::uint32_t>& corners, const std::vector<std::uint32_t>& canon,
                                        const Workers& workers) {
    // Las aristas, repartidas por su vertice menor.
    std::vector<std::uint32_t> offsets(canon.size() + 1, 0);
    const auto each_edge = [&](auto&& visit) {
        for (std::size_t i = 0; i + 2 < corners.size(); i += 3) {
            const std::uint32_t a = canon[corners[i]], b = canon[corners[i + 1]], c = canon[corners[i + 2]];
            if (a == b || b == c || a == c) continue;
            visit(a, b);
            visit(b, c);
            visit(c, a);
        }
    };
    each_edge([&](std::uint32_t a, std::uint32_t b) { ++offsets[std::min(a, b) + 1]; });
    for (std::size_t i = 1; i < offsets.size(); ++i) offsets[i] += offsets[i - 1];
    std::vector<std::uint32_t> cursor(offsets.begin(), offsets.end() - 1);
    std::vector<std::uint32_t> edges(offsets.back());
    each_edge([&](std::uint32_t a, std::uint32_t b) {
        edges[cursor[std::min(a, b)]++] = (std::max(a, b) << 1) | (a > b ? 1u : 0u);
    });
    cursor = {};

    const std::size_t parts = std::max<std::size_t>(std::min<std::size_t>(workers.count() * 4u, canon.size() / 4096 + 1), 1);
    std::vector<std::vector<std::uint32_t>> found(parts);
    workers.run(parts, [&](std::size_t part, unsigned) {
        const std::size_t begin = canon.size() * part / parts;
        const std::size_t end = canon.size() * (part + 1) / parts;
        for (std::size_t v = begin; v < end; ++v) {
            std::uint32_t* first = edges.data() + offsets[v];
            std::uint32_t* last = edges.data() + offsets[v + 1];
            std::sort(first, last);
            for (std::uint32_t* e = first; e < last;) {
                const std::uint32_t other = *e >> 1;
                int balance = 0;
                for (; e < last && (*e >> 1) == other; ++e) balance += (*e & 1u) != 0 ? -1 : 1;
                if (balance == 0) continue;
                found[part].push_back(static_cast<std::uint32_t>(v));
                found[part].push_back(other);
            }
        }
    });
    std::vector<std::uint32_t> open;
    for (const std::vector<std::uint32_t>& f : found) open.insert(open.end(), f.begin(), f.end());
    std::sort(open.begin(), open.end());
    open.erase(std::unique(open.begin(), open.end()), open.end());
    return open;
}

// Con una malla cerrada: cada pieza suelta envuelve su volumen con las caras hacia
// fuera. Solo entonces lo que mira hacia atras queda siempre detras de algo: en una
// pieza del reves (o en el hueco de dentro de otra) lo que mira hacia atras es lo
// que se ve, porque se dibuja por las dos caras.
bool facesOutwards(const std::vector<SkinnedVertex>& vertices, const std::vector<std::uint32_t>& corners,
                   const std::vector<std::uint32_t>& canon, const Vec3& origin) {
    std::vector<std::uint32_t> piece(canon.size());
    std::iota(piece.begin(), piece.end(), 0u);
    const auto root = [&](std::uint32_t v) {
        while (piece[v] != v) {
            piece[v] = piece[piece[v]];
            v = piece[v];
        }
        return v;
    };
    for (std::size_t i = 0; i + 2 < corners.size(); i += 3) {
        const std::uint32_t a = root(canon[corners[i]]);
        const std::uint32_t b = root(canon[corners[i + 1]]);
        piece[std::max(a, b)] = std::min(a, b);
        const std::uint32_t ab = std::min(a, b), c = root(canon[corners[i + 2]]);
        piece[std::max(ab, c)] = std::min(ab, c);
    }
    std::unordered_map<std::uint32_t, double> volume;
    std::uint32_t last = UINT32_MAX;
    double* sum = nullptr;
    for (std::size_t i = 0; i + 2 < corners.size(); i += 3) {
        const std::uint32_t r = root(canon[corners[i]]);
        if (r != last) {
            sum = &volume[r];  // (los punteros a sus valores no cambian al crecer)
            last = r;
        }
        const Vec3 a = vertices[corners[i]].position - origin;
        const Vec3 b = vertices[corners[i + 1]].position - origin;
        const Vec3 c = vertices[corners[i + 2]].position - origin;
        *sum += static_cast<double>(a.x) * (static_cast<double>(b.y) * c.z - static_cast<double>(b.z) * c.y) +
                static_cast<double>(a.y) * (static_cast<double>(b.z) * c.x - static_cast<double>(b.x) * c.z) +
                static_cast<double>(a.z) * (static_cast<double>(b.x) * c.y - static_cast<double>(b.y) * c.x);
    }
    return std::all_of(volume.begin(), volume.end(), [](const auto& entry) { return entry.second > 0.0; });
}

// Junta los vertices del borde que casi coinciden (las copias de una costura de
// UV pueden diferir en el ultimo bit: cos(2 pi) != 1). Sin esto cada lado de la
// costura se simplificaria por su cuenta y se abriria una grieta. Devuelve si
// junto alguno.
bool weldNearby(const std::vector<SkinnedVertex>& vertices, const std::vector<std::uint32_t>& open, float tolerance,
                const Vec3& low, std::vector<std::uint32_t>& canon) {
    // Con millones de bordes son piezas sueltas (cartas, briznas), no costuras.
    if (open.empty() || open.size() > 4'000'000 || !(tolerance > 0.0f)) return false;
    const auto root = [&](std::uint32_t v) {
        while (canon[v] != v) v = canon[v];
        return v;
    };
    const float inverse = 1.0f / (tolerance * 4.0f);
    const auto cell_of = [&](float value, float from) {
        return static_cast<std::uint64_t>(std::max((value - from) * inverse, 0.0f)) & 0x1FFFFFull;
    };
    std::unordered_map<std::uint64_t, std::uint32_t> first;  // celda -> ultimo vertice puesto
    first.reserve(open.size());
    std::vector<std::uint32_t> next(open.size(), UINT32_MAX);
    bool welded = false;
    for (std::uint32_t i = 0; i < open.size(); ++i) {
        const Vec3& p = vertices[open[i]].position;
        if (!finite(p)) continue;
        // Las celdas que toca su caja de +-tolerancia: casi siempre una.
        const std::uint64_t x0 = cell_of(p.x - tolerance, low.x), x1 = cell_of(p.x + tolerance, low.x);
        const std::uint64_t y0 = cell_of(p.y - tolerance, low.y), y1 = cell_of(p.y + tolerance, low.y);
        const std::uint64_t z0 = cell_of(p.z - tolerance, low.z), z1 = cell_of(p.z + tolerance, low.z);
        for (std::uint64_t z = z0; z <= z1; ++z) {
            for (std::uint64_t y = y0; y <= y1; ++y) {
                for (std::uint64_t x = x0; x <= x1; ++x) {
                    const auto it = first.find(x | (y << 21) | (z << 42));
                    if (it == first.end()) continue;
                    for (std::uint32_t j = it->second; j != UINT32_MAX; j = next[j]) {
                        const Vec3 d = vertices[open[j]].position - p;
                        if (std::max({std::abs(d.x), std::abs(d.y), std::abs(d.z)}) > tolerance) continue;
                        const std::uint32_t a = root(open[i]), b = root(open[j]);
                        if (a == b) continue;
                        canon[std::max(a, b)] = std::min(a, b);
                        welded = true;
                    }
                }
            }
        }
        const std::uint64_t own = cell_of(p.x, low.x) | (cell_of(p.y, low.y) << 21) | (cell_of(p.z, low.z) << 42);
        const auto [it, inserted] = first.try_emplace(own, i);
        if (!inserted) {
            next[i] = it->second;
            it->second = i;
        }
    }
    if (welded) {
        for (std::uint32_t v = 0; v < canon.size(); ++v) canon[v] = root(v);
    }
    return welded;
}

// --- Datos de la construccion ---

struct BuildCluster {
    std::uint32_t vertex_offset = 0;    // en la lista de vertices
    std::uint32_t triangle_offset = 0;  // byte en la de triangulos
    std::uint16_t vertex_count = 0;
    std::uint16_t triangle_count = 0;
    std::uint32_t material = 0;
    // El grupo del que salio (la malla original: su propia esfera y error 0).
    Vec3 lod_center;
    float lod_radius = 0.0f;
    float error = 0.0f;
    std::uint8_t shape_share = 0;  // la parte de `error` que es forma (shapeError)
    // Para descartarlo: caja, esfera con el mismo centro y cono.
    Vec3 center;
    float radius = 0.0f;
    Vec3 half_extent;
    std::uint32_t cone = 0x7F000000u;
    std::uint8_t level = 0;
    std::uint8_t retries = 0;
};

struct BuildNode {
    std::uint32_t first = 0;  // en la lista de clusteres de los nodos
    std::uint32_t count = 0;
    std::uint32_t material = 0;
    Vec3 lod_center;
    float lod_radius = 0.0f;
    float parent_error = kNoParentError;
    std::uint8_t parent_share = 255;
};

// Clusteres con sus vertices y triangulos (los de un trozo, un grupo o todos).
struct ClusterSet {
    std::vector<BuildCluster> clusters;
    std::vector<std::uint32_t> vertices;
    std::vector<std::uint8_t> triangles;

    // Anade los de `other` (sus desplazamientos pasan a los de aqui). Devuelve el
    // primero.
    std::uint32_t append(const ClusterSet& other) {
        const auto first = static_cast<std::uint32_t>(clusters.size());
        const auto vertex_base = static_cast<std::uint32_t>(vertices.size());
        const auto triangle_base = static_cast<std::uint32_t>(triangles.size());
        vertices.insert(vertices.end(), other.vertices.begin(), other.vertices.end());
        triangles.insert(triangles.end(), other.triangles.begin(), other.triangles.end());
        for (const BuildCluster& cluster : other.clusters) {
            clusters.push_back(cluster);
            clusters.back().vertex_offset += vertex_base;
            clusters.back().triangle_offset += triangle_base;
        }
        return first;
    }
};

// La malla ya preparada, comun a todos los hilos (solo lectura).
struct Mesh {
    const std::vector<SkinnedVertex>& vertices;
    const std::vector<std::uint32_t>& colors;    // vacio = sin color de vertice
    const std::vector<core::Vec2>& lightmap_uvs;  // vacio = sin UV2
    std::vector<std::uint32_t> canon;  // por vertice: el primero con su misma posicion
    // Por vertice: 1 = la UV, el lado de la tangente, el color o la UV2 cambian
    // respecto a otro en el mismo sitio (una costura que hay que respetar).
    std::vector<std::uint8_t> seam;
    // Por vertice canonico: 1 = lo usan varios materiales; 2 = lo comparte con
    // algo que no entra en la jerarquia (no se mueve nunca); 4 = esta en el borde de
    // una malla abierta.
    std::vector<std::uint8_t> border;
    float extent = 0.0f;
};
constexpr std::uint8_t kBorderMaterials = 1;
constexpr std::uint8_t kBorderFixed = 2;
constexpr std::uint8_t kBorderOpen = 4;

// Memoria de trabajo de un hilo.
struct Scratch {
    LocalMap map;
    LocalMap positions_map;
    std::vector<std::uint32_t> global;  // vertice local -> del modelo
    std::vector<std::uint32_t> material;
    std::vector<Vec3> positions;
    std::vector<float> attributes;
    std::vector<unsigned char> locks;
    std::vector<unsigned char> loose_locks;
    std::vector<unsigned int> indices;
    std::vector<unsigned int> best;
    std::vector<unsigned int> trial;
    std::vector<unsigned int> part;
    std::vector<std::uint32_t> cluster_local;
    std::vector<meshopt_Meshlet> meshlets;
    std::vector<unsigned int> meshlet_vertices;
    std::vector<unsigned char> meshlet_triangles;
    // shapeDistance
    std::vector<std::uint8_t> vertex_state;
    std::vector<std::uint32_t> cell_starts, cell_fill, cell_items;
    std::vector<std::uint32_t> materials;
};

// Caja, esfera y cono de un cluster, con los vertices de verdad.
void computeBounds(const Mesh& mesh, const std::uint32_t* vertices, const std::uint8_t* triangles, BuildCluster& cluster) {
    Vec3 low = mesh.vertices[vertices[0]].position;
    Vec3 high = low;
    for (std::uint32_t i = 1; i < cluster.vertex_count; ++i) {
        const Vec3& p = mesh.vertices[vertices[i]].position;
        low = Vec3{std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
        high = Vec3{std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
    }
    cluster.center = (low + high) * 0.5f;
    float radius_sq = 0.0f;
    for (std::uint32_t i = 0; i < cluster.vertex_count; ++i) {
        const Vec3 d = mesh.vertices[vertices[i]].position - cluster.center;
        radius_sq = std::max(radius_sq, core::dot(d, d));
    }
    // Un pelo de mas: el centro esta redondeado.
    const float slack = 1e-6f * (std::max({std::abs(low.x), std::abs(low.y), std::abs(low.z), std::abs(high.x),
                                          std::abs(high.y), std::abs(high.z)}) +
                                 mesh.extent);
    cluster.radius = std::sqrt(radius_sq) + slack;
    cluster.half_extent = (high - low) * 0.5f + Vec3(slack);
    const meshopt_Bounds bounds = meshopt_computeMeshletBounds(vertices, triangles, cluster.triangle_count,
                                                               &mesh.vertices[0].position.x, mesh.vertices.size(),
                                                               sizeof(SkinnedVertex));
    cluster.cone = static_cast<std::uint32_t>(static_cast<std::uint8_t>(bounds.cone_axis_s8[0])) |
                   (static_cast<std::uint32_t>(static_cast<std::uint8_t>(bounds.cone_axis_s8[1])) << 8) |
                   (static_cast<std::uint32_t>(static_cast<std::uint8_t>(bounds.cone_axis_s8[2])) << 16) |
                   (static_cast<std::uint32_t>(static_cast<std::uint8_t>(bounds.cone_cutoff_s8)) << 24);
}

// Parte `indices` (vertices locales del hilo, de un solo material) en clusteres.
void clusterize(const Mesh& mesh, Scratch& s, const std::vector<unsigned int>& indices, std::uint32_t material,
                ClusterSet& out) {
    if (indices.empty()) return;
    // Los grupos parten de unos 60 triangulos sueltos como poco: con menos de un
    // tercio se juntan aunque queden lejos.
    constexpr std::size_t kMinTriangles = kClusterMaxTriangles / 3;
    const std::size_t bound = meshopt_buildMeshletsBound(indices.size(), kClusterMaxVertices, kMinTriangles);
    s.meshlets.resize(bound);
    s.meshlet_vertices.resize(indices.size());
    s.meshlet_triangles.resize(indices.size());
    const std::size_t count = meshopt_buildMeshletsFlex(
        s.meshlets.data(), s.meshlet_vertices.data(), s.meshlet_triangles.data(), indices.data(), indices.size(),
        &s.positions[0].x, s.positions.size(), sizeof(Vec3), kClusterMaxVertices, kMinTriangles, kClusterMaxTriangles,
        /*cone_weight=*/0.0f, /*split_factor=*/2.0f);
    for (std::size_t i = 0; i < count; ++i) {
        const meshopt_Meshlet& m = s.meshlets[i];
        unsigned int* local = &s.meshlet_vertices[m.vertex_offset];
        unsigned char* triangles = &s.meshlet_triangles[m.triangle_offset];
        meshopt_optimizeMeshlet(local, triangles, m.triangle_count, m.vertex_count);
        BuildCluster cluster;
        cluster.vertex_offset = static_cast<std::uint32_t>(out.vertices.size());
        cluster.triangle_offset = static_cast<std::uint32_t>(out.triangles.size());
        cluster.vertex_count = static_cast<std::uint16_t>(m.vertex_count);
        cluster.triangle_count = static_cast<std::uint16_t>(m.triangle_count);
        cluster.material = material;
        for (std::uint32_t v = 0; v < m.vertex_count; ++v) out.vertices.push_back(s.global[local[v]]);
        out.triangles.insert(out.triangles.end(), triangles, triangles + static_cast<std::size_t>(m.triangle_count) * 3);
        // A multiplo de 4 bytes: la GPU los lee por palabras.
        while (out.triangles.size() % 4 != 0) out.triangles.push_back(0);
        computeBounds(mesh, &out.vertices[cluster.vertex_offset], &out.triangles[cluster.triangle_offset], cluster);
        out.clusters.push_back(cluster);
    }
}

// --- Un grupo ---

struct GroupResult {
    bool accepted = false;
    float error = 0.0f;
    float own_error = 0.0f;  // solo el de este nivel
    std::uint8_t shape_share = 255;
    Vec3 center;
    float radius = 0.0f;
    ClusterSet set;
};

// Quita piezas enteras (de menor a mayor) hasta llegar a `target`. Solo las que
// estan del todo dentro del grupo: una con vertices fijos sigue en el grupo de al
// lado y quedaria cortada. Devuelve el error: el diametro de la mayor que quito.
float prunePieces(const Mesh& mesh, Scratch& s, std::vector<unsigned int>& indices, std::size_t target) {
    const std::size_t count = s.global.size();
    // Los vertices del mismo sitio, juntos.
    std::vector<std::uint32_t> parent(count);
    s.positions_map.begin(count);
    for (std::uint32_t v = 0; v < count; ++v) parent[v] = s.positions_map.insert(mesh.canon[s.global[v]], v);
    const auto root = [&](std::uint32_t v) {
        while (parent[v] != v) {
            parent[v] = parent[parent[v]];
            v = parent[v];
        }
        return v;
    };
    for (std::size_t i = 0; i < indices.size(); i += 3) {
        const std::uint32_t a = root(indices[i]);
        for (std::size_t k = 1; k < 3; ++k) {
            const std::uint32_t b = root(indices[i + k]);
            if (a != b) parent[b] = root(a);
        }
    }
    struct Piece {
        Vec3 low{INFINITY, INFINITY, INFINITY};
        Vec3 high{-INFINITY, -INFINITY, -INFINITY};
        std::size_t indices = 0;
        bool locked = false;
        bool removed = false;
        float size() const { return core::length(high - low); }
    };
    std::unordered_map<std::uint32_t, Piece> pieces;
    for (const unsigned int v : indices) {
        Piece& piece = pieces[root(v)];
        const Vec3& p = s.positions[v];
        piece.low = Vec3{std::min(piece.low.x, p.x), std::min(piece.low.y, p.y), std::min(piece.low.z, p.z)};
        piece.high = Vec3{std::max(piece.high.x, p.x), std::max(piece.high.y, p.y), std::max(piece.high.z, p.z)};
        piece.locked = piece.locked || (s.locks[v] & meshopt_SimplifyVertex_Lock) != 0;
        ++piece.indices;
    }
    if (pieces.size() < 2) return 0.0f;
    std::vector<std::pair<float, std::uint32_t>> order;
    for (const auto& [id, piece] : pieces) {
        if (!piece.locked) order.emplace_back(piece.size(), id);
    }
    std::sort(order.begin(), order.end());
    std::size_t left = indices.size();
    float error = 0.0f;
    for (const auto& [size, id] : order) {
        if (left <= target) break;
        Piece& piece = pieces[id];
        if (piece.indices >= left) break;  // nunca lo ultimo que queda
        piece.removed = true;
        left -= piece.indices;
        error = size;
    }
    if (left == indices.size()) return 0.0f;
    std::size_t write = 0;
    for (std::size_t i = 0; i < indices.size(); i += 3) {
        if (pieces[root(indices[i])].removed) continue;
        for (std::size_t k = 0; k < 3; ++k) indices[write + k] = indices[i + k];
        write += 3;
    }
    indices.resize(write);
    return error;
}

// Distancia al cuadrado de un punto a un triangulo (Ericson, Real-Time Collision
// Detection, 5.1.5).
float distanceToTriangle(const Vec3& p, const Vec3& a, const Vec3& b, const Vec3& c) {
    const auto to = [&](const Vec3& q) { return core::dot(p - q, p - q); };
    const Vec3 ab = b - a, ac = c - a, ap = p - a;
    const float d1 = core::dot(ab, ap), d2 = core::dot(ac, ap);
    if (d1 <= 0.0f && d2 <= 0.0f) return to(a);
    const Vec3 bp = p - b;
    const float d3 = core::dot(ab, bp), d4 = core::dot(ac, bp);
    if (d3 >= 0.0f && d4 <= d3) return to(b);
    const float vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f && d1 - d3 > 0.0f) return to(a + ab * (d1 / (d1 - d3)));
    const Vec3 cp = p - c;
    const float d5 = core::dot(ab, cp), d6 = core::dot(ac, cp);
    if (d6 >= 0.0f && d5 <= d6) return to(c);
    const float vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f && d2 - d6 > 0.0f) return to(a + ac * (d2 / (d2 - d6)));
    const float va = d3 * d6 - d5 * d4;
    const float bc = (d4 - d3) + (d5 - d6);
    if (va <= 0.0f && d4 - d3 >= 0.0f && d5 - d6 >= 0.0f && bc > 0.0f) return to(b + (c - b) * ((d4 - d3) / bc));
    const float sum = va + vb + vc;
    return sum > 0.0f ? to(a + ab * (vb / sum) + ac * (vc / sum)) : to(a);
}

// Cuanto se aparta la superficie simplificada de la de antes: de los vertices que ya
// no estan (los demas siguen en su sitio), el que queda mas lejos de los triangulos de
// ahora. Los triangulos, en una rejilla; y como solo importa el peor, un vertice se
// deja en cuanto se sabe que no lo es. Si alguno es del borde de una malla abierta,
// infinito: al quitarlo el borde puede salirse sin que ningun vertice quede lejos.
float shapeDistance(const Mesh& mesh, Scratch& s, const std::vector<unsigned int>& before, const std::vector<unsigned int>& after) {
    if (after.empty()) return std::numeric_limits<float>::max();
    const std::size_t count = s.positions.size();
    s.vertex_state.assign(count, 0);
    Vec3 low{INFINITY, INFINITY, INFINITY}, high{-INFINITY, -INFINITY, -INFINITY};
    for (const unsigned int v : after) {
        s.vertex_state[v] = 1;
        const Vec3& p = s.positions[v];
        low = Vec3{std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
        high = Vec3{std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
    }
    for (const unsigned int v : before) {
        if (s.vertex_state[v] == 0 && (mesh.border[mesh.canon[s.global[v]]] & kBorderOpen) != 0) return std::numeric_limits<float>::max();
    }
    double area = 0.0;
    for (std::size_t i = 0; i < after.size(); i += 3) {
        const Vec3& a = s.positions[after[i]];
        area += 0.5 * static_cast<double>(core::length(core::cross(s.positions[after[i + 1]] - a, s.positions[after[i + 2]] - a)));
    }
    // Celdas de un par de aristas.
    constexpr int kMaxCells = 24;
    const Vec3 size = high - low;
    const float longest = std::max({size.x, size.y, size.z, 1e-20f});
    const float cell = std::max(2.0f * static_cast<float>(std::sqrt(2.0 * area / static_cast<double>(after.size() / 3))),
                                longest / static_cast<float>(kMaxCells) * 1.0001f);
    const auto cells = [&](float extent) { return std::clamp(static_cast<int>(extent / cell) + 1, 1, kMaxCells); };
    const int nx = cells(size.x), ny = cells(size.y), nz = cells(size.z);
    const auto axis = [&](float value, float from, int n) { return std::clamp(static_cast<int>((value - from) / cell), 0, n - 1); };
    s.cell_starts.assign(static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny) * static_cast<std::size_t>(nz) + 1, 0);
    const auto each_cell = [&](auto&& visit) {
        for (std::uint32_t t = 0; t < after.size(); t += 3) {
            const Vec3 &a = s.positions[after[t]], &b = s.positions[after[t + 1]], &c = s.positions[after[t + 2]];
            const int x0 = axis(std::min({a.x, b.x, c.x}), low.x, nx), x1 = axis(std::max({a.x, b.x, c.x}), low.x, nx);
            const int y0 = axis(std::min({a.y, b.y, c.y}), low.y, ny), y1 = axis(std::max({a.y, b.y, c.y}), low.y, ny);
            const int z0 = axis(std::min({a.z, b.z, c.z}), low.z, nz), z1 = axis(std::max({a.z, b.z, c.z}), low.z, nz);
            for (int z = z0; z <= z1; ++z) {
                for (int y = y0; y <= y1; ++y) {
                    for (int x = x0; x <= x1; ++x) visit(static_cast<std::size_t>((z * ny + y) * nx + x), t);
                }
            }
        }
    };
    each_cell([&](std::size_t i, std::uint32_t) { ++s.cell_starts[i + 1]; });
    for (std::size_t i = 1; i < s.cell_starts.size(); ++i) s.cell_starts[i] += s.cell_starts[i - 1];
    s.cell_items.resize(s.cell_starts.back());
    s.cell_fill.assign(s.cell_starts.begin(), s.cell_starts.end() - 1);
    each_cell([&](std::size_t i, std::uint32_t t) { s.cell_items[s.cell_fill[i]++] = t; });

    float worst = 0.0f;  // al cuadrado
    for (const unsigned int v : before) {
        if (s.vertex_state[v] != 0) continue;
        s.vertex_state[v] = 1;  // una vez
        const Vec3& p = s.positions[v];
        const int x = axis(p.x, low.x, nx), y = axis(p.y, low.y, ny), z = axis(p.z, low.z, nz);
        // Lo que falta a la pared mas cercana de su celda: hasta ahi, lo visto es todo.
        const auto margin = [&](float value, float from, int i) {
            const float inside = value - from - static_cast<float>(i) * cell;
            return std::max(std::min(inside, cell - inside), 0.0f);
        };
        const float wall = std::min({margin(p.x, low.x, x), margin(p.y, low.y, y), margin(p.z, low.z, z)});
        float best = std::numeric_limits<float>::max();
        for (int ring = 0; ring <= kMaxCells && best > worst; ++ring) {
            const float seen = ring == 0 ? 0.0f : static_cast<float>(ring - 1) * cell + wall;
            if (best <= seen * seen) break;
            for (int k = std::max(z - ring, 0); k <= std::min(z + ring, nz - 1); ++k) {
                for (int j = std::max(y - ring, 0); j <= std::min(y + ring, ny - 1); ++j) {
                    // (Solo la cascara: lo de dentro ya se miro.)
                    const bool face = std::max(std::abs(k - z), std::abs(j - y)) == ring;
                    const int step = face || ring == 0 ? 1 : 2 * ring;
                    for (int i = x - ring; i <= x + ring; i += step) {
                        if (i < 0 || i >= nx) continue;
                        const auto c = static_cast<std::size_t>((k * ny + j) * nx + i);
                        for (std::uint32_t n = s.cell_starts[c]; n < s.cell_starts[c + 1]; ++n) {
                            const std::uint32_t t = s.cell_items[n];
                            best = std::min(best, distanceToTriangle(p, s.positions[after[t]], s.positions[after[t + 1]],
                                                                     s.positions[after[t + 2]]));
                        }
                    }
                }
            }
        }
        worst = std::max(worst, best);
    }
    return std::sqrt(worst);
}

// Junta los clusteres del grupo, los simplifica a la mitad y vuelve a partirlos.
// `shared[c]`: el vertice canonico c lo usa tambien otro grupo. `expected`: el
// error que seria normal en este nivel (0 = aun no se sabe).
void simplifyGroup(const Mesh& mesh, const ClusterSet& all, const std::uint32_t* ids, std::size_t id_count,
                   const std::vector<std::uint8_t>& shared, float expected, Scratch& s, GroupResult& out) {
    // --- Los vertices del grupo, renumerados. Uno que usan dos materiales sale dos
    // veces: para meshoptimizer es una costura y los dos lados se mueven juntos ---
    std::size_t vertex_total = 0;
    std::size_t triangle_total = 0;
    for (std::size_t i = 0; i < id_count; ++i) {
        vertex_total += all.clusters[ids[i]].vertex_count;
        triangle_total += all.clusters[ids[i]].triangle_count;
    }
    s.map.begin(vertex_total);
    s.global.clear();
    s.material.clear();
    s.materials.clear();
    s.indices.clear();
    s.indices.reserve(triangle_total * 3);
    float max_error = 0.0f;
    float max_shape = 0.0f;
    for (std::size_t i = 0; i < id_count; ++i) {
        const BuildCluster& cluster = all.clusters[ids[i]];
        max_error = std::max(max_error, cluster.error);
        max_shape = std::max(max_shape, shapeError(cluster.error, cluster.shape_share));
        if (std::find(s.materials.begin(), s.materials.end(), cluster.material) == s.materials.end()) {
            s.materials.push_back(cluster.material);
        }
        s.cluster_local.resize(cluster.vertex_count);
        for (std::uint32_t v = 0; v < cluster.vertex_count; ++v) {
            const std::uint32_t vertex = all.vertices[cluster.vertex_offset + v];
            const auto next = static_cast<std::uint32_t>(s.global.size());
            const std::uint32_t local = s.map.insert((static_cast<std::uint64_t>(cluster.material) << 32) | vertex, next);
            if (local == next) {
                s.global.push_back(vertex);
                s.material.push_back(cluster.material);
            }
            s.cluster_local[v] = local;
        }
        const std::uint8_t* triangles = &all.triangles[cluster.triangle_offset];
        for (std::uint32_t t = 0; t < cluster.triangle_count * 3u; ++t) s.indices.push_back(s.cluster_local[triangles[t]]);
    }
    std::sort(s.materials.begin(), s.materials.end());

    const std::size_t count = s.global.size();
    s.positions.resize(count);
    s.locks.resize(count);
    s.loose_locks.resize(count);
    for (std::size_t v = 0; v < count; ++v) {
        const std::uint32_t vertex = s.global[v];
        const std::uint32_t c = mesh.canon[vertex];
        s.positions[v] = mesh.vertices[c].position;
        const bool lock = shared[c] != 0 || (mesh.border[c] & kBorderFixed) != 0;
        const bool two_materials = (mesh.border[c] & kBorderMaterials) != 0;
        s.loose_locks[v] = static_cast<unsigned char>((lock ? meshopt_SimplifyVertex_Lock : 0) |
                                                      (two_materials ? meshopt_SimplifyVertex_Protect : 0));
        s.locks[v] = static_cast<unsigned char>(s.loose_locks[v] | (mesh.seam[vertex] != 0 ? meshopt_SimplifyVertex_Protect : 0));
    }

    // --- Pesos de los atributos ---
    // Una UV que resbala x metros de textura cuenta como mover la superficie x
    // metros: el peso sale de la densidad de la UV (unidades de UV por unidad del
    // modelo) y del tamano de lo que cambia al quitar un vertice (unos 6
    // triangulos), porque meshoptimizer mide los atributos por la raiz del area.
    double area = 0.0;
    double uv_area = 0.0;
    double uv2_area = 0.0;
    for (std::size_t i = 0; i < s.indices.size(); i += 3) {
        const unsigned int* t = &s.indices[i];
        const Vec3 n = core::cross(s.positions[t[1]] - s.positions[t[0]], s.positions[t[2]] - s.positions[t[0]]);
        area += 0.5 * static_cast<double>(core::length(n));
        const auto uv_of = [&](const core::Vec2& a, const core::Vec2& b, const core::Vec2& c) {
            const double value = 0.5 * std::abs(static_cast<double>(b.x - a.x) * static_cast<double>(c.y - a.y) -
                                                static_cast<double>(c.x - a.x) * static_cast<double>(b.y - a.y));
            return std::isfinite(value) ? value : 0.0;
        };
        const std::uint32_t g0 = s.global[t[0]], g1 = s.global[t[1]], g2 = s.global[t[2]];
        uv_area += uv_of(mesh.vertices[g0].uv, mesh.vertices[g1].uv, mesh.vertices[g2].uv);
        if (!mesh.lightmap_uvs.empty() && mesh.lightmap_uvs[g0].x >= 0.0f) {
            uv2_area += uv_of(mesh.lightmap_uvs[g0], mesh.lightmap_uvs[g1], mesh.lightmap_uvs[g2]);
        }
    }
    const double ring = std::sqrt(std::max(area, 1e-30) / static_cast<double>(s.indices.size() / 3) * 6.0);
    const auto uv_weight = [&](double uv) {
        if (!(area > 0.0) || uv < area * 1e-12) return 0.0f;  // sin UV: no cuentan
        return static_cast<float>(std::min(1.0 / (std::sqrt(uv / area) * ring), 1e6));
    };
    const float wu = uv_weight(uv_area);
    const float wl = mesh.lightmap_uvs.empty() ? 0.0f : uv_weight(uv2_area);
    const float wc = mesh.colors.empty() ? 0.0f : kColorWeight;
    const float weights[kAttributes] = {kNormalWeight, kNormalWeight, kNormalWeight, wu, wu, wl, wl, wc, wc, wc, wc};
    s.attributes.assign(count * kAttributes, 0.0f);
    const auto safe = [](float value) { return std::isfinite(value) ? value : 0.0f; };
    for (std::size_t v = 0; v < count; ++v) {
        const std::uint32_t vertex = s.global[v];
        const SkinnedVertex& x = mesh.vertices[vertex];
        float* a = &s.attributes[v * kAttributes];
        a[0] = safe(x.normal.x);
        a[1] = safe(x.normal.y);
        a[2] = safe(x.normal.z);
        a[3] = safe(x.uv.x);
        a[4] = safe(x.uv.y);
        if (!mesh.lightmap_uvs.empty()) {
            a[5] = safe(mesh.lightmap_uvs[vertex].x);
            a[6] = safe(mesh.lightmap_uvs[vertex].y);
        }
        if (!mesh.colors.empty()) {
            const std::uint32_t color = mesh.colors[vertex];
            for (std::uint32_t k = 0; k < 4; ++k) a[7 + k] = static_cast<float>((color >> (8 * k)) & 0xFFu) / 255.0f;
        }
    }

    // --- Simplificar ---
    const std::size_t total = s.indices.size();
    const std::size_t target = total / 6 * 3;
    const std::size_t goal = target + target / 10;  // la mitad, o casi
    s.best = s.indices;
    float error = 0.0f;
    // Sin limite de error, meshoptimizer fuerza en cada pasada unos pocos colapsos
    // pesimos (los buenos quedan bloqueados por sus vecinos) y el error del grupo,
    // que es el del peor, salia hasta 100 veces mayor con los mismos triangulos: lo
    // lejano se dibujaba con mucho mas detalle del necesario. Asi que primero con
    // un limite razonable y, si no basta, sin limite y bajandolo mientras se pueda.
    if (!(expected > 0.0f)) expected = 0.25f * static_cast<float>(std::sqrt(std::max(area, 0.0) / static_cast<double>(total / 3)));
    const auto simplify = [&](unsigned int options, const std::vector<unsigned char>& locks, float limit) {
        s.trial.resize(total);
        float result_error = 0.0f;
        const std::size_t count_left = meshopt_simplifyWithAttributes(
            s.trial.data(), s.indices.data(), total, &s.positions[0].x, count, sizeof(Vec3), s.attributes.data(),
            kAttributes * sizeof(float), weights, kAttributes, locks.data(), target, limit,
            options | meshopt_SimplifyErrorAbsolute | meshopt_SimplifyErrorClamped, &result_error);
        // Los que llegan, por su error; si no, el que mas quita.
        const bool enough = count_left <= goal;
        const bool enough_before = s.best.size() <= goal;
        if (enough != enough_before ? enough : enough ? result_error < error : count_left < s.best.size()) {
            s.trial.resize(count_left);
            s.best.swap(s.trial);
            error = result_error;
        }
        return std::pair(enough, result_error);
    };
    const auto attempt = [&](unsigned int options, const std::vector<unsigned char>& locks) {
        if (simplify(options, locks, expected).first) return;
        auto [enough, limit] = simplify(options, locks, std::numeric_limits<float>::max());
        for (int i = 0; i < 6 && enough && limit * 0.25f > expected; ++i) {
            limit *= 0.25f;
            enough = simplify(options, locks, limit).first;
        }
    };
    const auto stuck = [&](float ratio) { return static_cast<float>(s.best.size()) > ratio * static_cast<float>(total); };
    if (target >= 3) {
        attempt(0, s.locks);
        // Lo que no deja la topologia normal (esquinas de sombreado plano, tres
        // costuras en un punto): cruzando los cambios de normal, pero no las
        // costuras de la textura.
        if (stuck(0.6f) || error > expected * 4.0f) attempt(meshopt_SimplifyPermissive, s.locks);
        // Y si ni asi, tambien las de la textura: su error nunca es menor que el
        // trozo que cambia (ErrorClamped), asi que solo se ve cuando mide menos de
        // un pixel. Con lightmap no: su atlas no tiene mipmaps.
        if (stuck(0.75f) && mesh.lightmap_uvs.empty()) attempt(meshopt_SimplifyPermissive, s.loose_locks);
        // Muchas piezas sueltas (tornillos, grava): las mas pequenas enteras.
        if (stuck(kAcceptTriangles)) error = std::max(error, prunePieces(mesh, s, s.best, target));
    }
    out.own_error = error;

    // --- Partir lo que queda, cada material por su lado ---
    out.set = ClusterSet{};
    for (const std::uint32_t material : s.materials) {
        s.part.clear();
        for (std::size_t i = 0; i < s.best.size(); i += 3) {
            const unsigned int a = s.best[i], b = s.best[i + 1], c = s.best[i + 2];
            if (s.material[a] != material) continue;
            // (Las tres esquinas son del mismo material: sus bordes son costuras.)
            const std::uint32_t pa = mesh.canon[s.global[a]], pb = mesh.canon[s.global[b]], pc = mesh.canon[s.global[c]];
            if (pa == pb || pb == pc || pa == pc) continue;
            s.part.insert(s.part.end(), {a, b, c});
        }
        clusterize(mesh, s, s.part, material, out.set);
    }
    const bool fewer_clusters = out.set.clusters.size() * 4 <= id_count * 3;
    out.accepted = target >= 3 && (!stuck(kAcceptTriangles) || fewer_clusters);
    if (!out.accepted) {
        out.set = ClusterSet{};
        return;
    }

    // --- Esfera y error del grupo: nunca menores que los de lo que contiene ---
    std::vector<core::Vec4> spheres(id_count);
    for (std::size_t i = 0; i < id_count; ++i) {
        const BuildCluster& cluster = all.clusters[ids[i]];
        spheres[i] = core::Vec4{cluster.lod_center, cluster.lod_radius};
    }
    const meshopt_Bounds merged =
        meshopt_computeSphereBounds(&spheres[0].x, id_count, sizeof(core::Vec4), &spheres[0].w, sizeof(core::Vec4));
    out.center = Vec3{merged.center[0], merged.center[1], merged.center[2]};
    out.radius = 0.0f;
    for (const core::Vec4& sphere : spheres) {
        out.radius = std::max(out.radius, core::length(Vec3{sphere.x, sphere.y, sphere.z} - out.center) + sphere.w);
    }
    // (Holgura para que el redondeo no saque a ninguna.)
    out.radius = out.radius * 1.00001f + 1e-6f * (core::length(out.center) + mesh.extent);
    // Los errores de cada nivel son independientes entre si: se suman como tales.
    // Siempre algo mayor que el de lo que contiene (y que 0, el de la original).
    out.error = std::max({std::sqrt(max_error * max_error + error * error), max_error * 1.001f, mesh.extent * 1e-7f, 1e-20f});
    // De ese error, lo que es forma: la que se ha movido aqui, sumada igual a la de lo
    // que contiene, y tampoco nunca menor que ella (con la holgura del redondeo).
    const float moved = std::min(shapeDistance(mesh, s, s.indices, s.best), error);
    const float shape = std::max(std::sqrt(max_shape * max_shape + moved * moved), max_shape * 1.001f);
    auto share = static_cast<std::uint32_t>(std::clamp(std::ceil(shape / out.error * 256.0f) - 1.0f, 0.0f, 255.0f));
    while (share < 255 && shapeError(out.error, share) < max_shape * 1.0001f) ++share;
    out.shape_share = static_cast<std::uint8_t>(share);
    for (BuildCluster& cluster : out.set.clusters) {
        cluster.lod_center = out.center;
        cluster.lod_radius = out.radius;
        cluster.error = out.error;
        cluster.shape_share = out.shape_share;
    }
}

// Los grupos de este nivel: `order` son los clusteres de `pending` por grupos y
// `offsets` donde empieza cada uno.
void partition(const Mesh& mesh, const ClusterSet& all, const std::vector<std::uint32_t>& pending,
               std::vector<std::uint32_t>& order, std::vector<std::uint32_t>& offsets) {
    if (pending.size() <= kGroupTarget) {
        order = pending;
        offsets = {0, static_cast<std::uint32_t>(pending.size())};
        return;
    }
    std::vector<unsigned int> indices;
    std::vector<unsigned int> counts(pending.size());
    for (std::size_t i = 0; i < pending.size(); ++i) {
        const BuildCluster& cluster = all.clusters[pending[i]];
        counts[i] = cluster.vertex_count;
        for (std::uint32_t v = 0; v < cluster.vertex_count; ++v) {
            indices.push_back(mesh.canon[all.vertices[cluster.vertex_offset + v]]);
        }
    }
    std::vector<unsigned int> part(pending.size());
    const std::size_t groups = meshopt_partitionClusters(part.data(), indices.data(), indices.size(), counts.data(),
                                                         counts.size(), &mesh.vertices[0].position.x, mesh.vertices.size(),
                                                         sizeof(SkinnedVertex), kGroupTarget);
    offsets.assign(groups + 1, 0);
    for (const unsigned int p : part) ++offsets[p + 1];
    for (std::size_t g = 1; g <= groups; ++g) offsets[g] += offsets[g - 1];
    std::vector<std::uint32_t> cursor(offsets.begin(), offsets.end() - 1);
    order.resize(pending.size());
    for (std::size_t i = 0; i < pending.size(); ++i) order[cursor[part[i]]++] = pending[i];
}

// Trozos de `triangles` (indices de triangulo) de como mucho kChunkTriangles,
// cortando por la mitad por el eje mas largo. Cada uno, seguido.
std::vector<std::pair<std::size_t, std::size_t>> splitSpatially(std::vector<std::uint32_t>& triangles,
                                                                const std::vector<Vec3>& centers, const Workers& workers) {
    std::vector<std::pair<std::size_t, std::size_t>> ranges{{0, triangles.size()}};
    for (;;) {
        std::vector<std::pair<std::size_t, std::size_t>> next(ranges.size() * 2);
        std::atomic<bool> any{false};
        workers.run(ranges.size(), [&](std::size_t r, unsigned) {
            const auto [begin, end] = ranges[r];
            if (end - begin <= kChunkTriangles) {
                next[r * 2] = ranges[r];
                return;
            }
            any = true;
            Vec3 low = centers[triangles[begin]];
            Vec3 high = low;
            for (std::size_t i = begin; i < end; ++i) {
                const Vec3& p = centers[triangles[i]];
                low = Vec3{std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
                high = Vec3{std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
            }
            const Vec3 size = high - low;
            const int axis = size.x >= size.y && size.x >= size.z ? 0 : size.y >= size.z ? 1 : 2;
            const auto key = [&](std::uint32_t t) { return axis == 0 ? centers[t].x : axis == 1 ? centers[t].y : centers[t].z; };
            const std::size_t middle = begin + (end - begin) / 2;
            std::nth_element(triangles.begin() + static_cast<std::ptrdiff_t>(begin),
                             triangles.begin() + static_cast<std::ptrdiff_t>(middle),
                             triangles.begin() + static_cast<std::ptrdiff_t>(end), [&](std::uint32_t a, std::uint32_t b) {
                                 const float ka = key(a), kb = key(b);
                                 return ka < kb || (ka == kb && a < b);  // (siempre igual)
                             });
            next[r * 2] = {begin, middle};
            next[r * 2 + 1] = {middle, end};
        });
        ranges.clear();
        for (const auto& range : next) {
            if (range.second > range.first) ranges.push_back(range);
        }
        if (!any) return ranges;
    }
}

// --- Huella (MurmurHash64A de a 8 bytes) ---
std::uint64_t hashBytes(const void* data, std::size_t size, std::uint64_t seed) {
    constexpr std::uint64_t m = 0xc6a4a7935bd1e995ULL;
    const auto* bytes = static_cast<const std::uint8_t*>(data);
    std::uint64_t h = seed ^ (static_cast<std::uint64_t>(size) * m);
    for (; size >= 8; bytes += 8, size -= 8) {
        std::uint64_t k = 0;
        std::memcpy(&k, bytes, 8);
        k *= m;
        k ^= k >> 47;
        k *= m;
        h = (h ^ k) * m;
    }
    if (size > 0) {
        std::uint64_t k = 0;
        std::memcpy(&k, bytes, size);
        h = (h ^ k) * m;
    }
    h ^= h >> 47;
    h *= m;
    return h ^ (h >> 47);
}

// El orden de las sombras: los nodos de cada material, de mayor a menor parentShape().
void orderForShadows(ClusterHierarchy& h) {
    h.shadow_nodes.resize(h.nodes.size());
    std::iota(h.shadow_nodes.begin(), h.shadow_nodes.end(), 0u);
    for (const HierarchyMaterial& material : h.materials) {
        const auto first = h.shadow_nodes.begin() + static_cast<std::ptrdiff_t>(material.first_node);
        std::stable_sort(first, first + static_cast<std::ptrdiff_t>(material.node_count), [&](std::uint32_t a, std::uint32_t b) {
            return h.nodes[a].parentShape() > h.nodes[b].parentShape();
        });
    }
}

}  // namespace

std::uint64_t ClusterSource::eligibleTriangles() const {
    std::uint64_t total = 0;
    for (const SubMesh& submesh : submeshes) {
        if (submesh.material < eligible.size() && eligible[submesh.material] != 0) total += submesh.index_count / 3;
    }
    return total;
}

ClusterSource virtualizableSource(const ModelData& model, const std::vector<std::uint8_t>& opaque, std::uint64_t min_triangles) {
    ClusterSource source;
    if (!model.automatic_detail) return source;  // LODs a mano, o sin LODs: como lo dejo su autor
    // Rigido y de un hueso: las esferas y los errores valen en su espacio.
    if (!model.animations.empty() || model.bones.size() > 1 || !model.blend_shapes.empty() || model.vertices.empty()) {
        return source;
    }
    source.eligible = opaque;
    source.submeshes = model.submeshes;
    if (source.eligibleTriangles() < std::max<std::uint64_t>(min_triangles, 1)) return ClusterSource{};
    source.name = model.name;
    source.vertices = model.vertices;
    source.indices = model.indices;
    if (model.vertex_colors.size() == model.vertices.size()) source.vertex_colors = model.vertex_colors;
    if (model.lightmap_uvs.size() == model.vertices.size()) source.lightmap_uvs = model.lightmap_uvs;
    return source;
}

bool buildClusterHierarchy(const ClusterSource& source, const ClusterBuildOptions& options, ClusterHierarchy& out) {
    out = ClusterHierarchy{};
    const auto start = std::chrono::steady_clock::now();
    const Workers workers(options.threads, options.low_priority);
    const auto cancelled = [&] { return options.cancel != nullptr && options.cancel->load(std::memory_order_relaxed); };
    const std::vector<SkinnedVertex>& vertices = source.vertices.get();
    const std::vector<std::uint32_t>& indices = source.indices.get();
    const std::vector<std::uint32_t>& colors = source.vertex_colors.get();
    if (vertices.empty() || indices.empty()) return false;

    Mesh mesh{vertices, colors, source.lightmap_uvs, {}, {}, {}, 0.0f};

    // --- Los vertices que estan en el mismo sitio ---
    mesh.canon.resize(vertices.size());
    meshopt_generatePositionRemap(mesh.canon.data(), &vertices[0].position.x, vertices.size(), sizeof(SkinnedVertex));
    if (cancelled()) return false;

    // --- Los triangulos que entran, con su material ---
    std::vector<std::uint32_t> corners;
    std::vector<std::uint32_t> triangle_material;
    std::vector<std::uint32_t> outside;  // vertices de lo que no entra
    Vec3 low{INFINITY, INFINITY, INFINITY};
    Vec3 high{-INFINITY, -INFINITY, -INFINITY};
    corners.reserve(static_cast<std::size_t>(source.eligibleTriangles()) * 3);
    for (const SubMesh& submesh : source.submeshes) {
        const bool eligible = submesh.material < source.eligible.size() && source.eligible[submesh.material] != 0;
        const std::size_t end = std::min<std::size_t>(static_cast<std::size_t>(submesh.first_index) + submesh.index_count,
                                                      indices.size());
        for (std::size_t i = submesh.first_index; i + 2 < end; i += 3) {
            const std::uint32_t a = indices[i], b = indices[i + 1], c = indices[i + 2];
            if (a >= vertices.size() || b >= vertices.size() || c >= vertices.size()) continue;
            if (!eligible) {
                outside.insert(outside.end(), {a, b, c});
                continue;
            }
            // Los degenerados no pintan nada y estorban al simplificar.
            if (mesh.canon[a] == mesh.canon[b] || mesh.canon[b] == mesh.canon[c] || mesh.canon[a] == mesh.canon[c]) continue;
            if (!finite(vertices[a].position) || !finite(vertices[b].position) || !finite(vertices[c].position)) continue;
            corners.insert(corners.end(), {a, b, c});
            triangle_material.push_back(submesh.material);
            for (const std::uint32_t v : {a, b, c}) {
                const Vec3& p = vertices[v].position;
                low = Vec3{std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
                high = Vec3{std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
            }
        }
    }
    if (corners.empty()) return false;
    mesh.extent = std::max({high.x - low.x, high.y - low.y, high.z - low.z, 1e-20f});

    // --- Bordes: soldar las costuras que casi coinciden y ver si es cerrada ---
    std::vector<std::uint32_t> open;
    {
        open = openVertices(corners, mesh.canon, workers);
        if (!open.empty() && weldNearby(vertices, open, mesh.extent * 1e-5f, low, mesh.canon)) {
            open = openVertices(corners, mesh.canon, workers);
        }
        out.closed = open.empty() && facesOutwards(vertices, corners, mesh.canon, low);
    }
    if (cancelled()) return false;

    // --- Costuras y bordes entre materiales ---
    mesh.seam.assign(vertices.size(), 0);
    workers.ranges(vertices.size(), 65536, [&](std::size_t begin, std::size_t end) {
        const auto differs = [](float a, float b) { return !(std::abs(a - b) <= 1e-5f); };
        for (std::size_t v = begin; v < end; ++v) {
            const std::uint32_t c = mesh.canon[v];
            if (c == v) continue;
            const SkinnedVertex& a = vertices[v];
            const SkinnedVertex& b = vertices[c];
            bool seam = differs(a.uv.x, b.uv.x) || differs(a.uv.y, b.uv.y) || (a.tangent.w < 0.0f) != (b.tangent.w < 0.0f);
            if (!colors.empty()) seam = seam || colors[v] != colors[c];
            if (!source.lightmap_uvs.empty()) {
                seam = seam || differs(source.lightmap_uvs[v].x, source.lightmap_uvs[c].x) ||
                       differs(source.lightmap_uvs[v].y, source.lightmap_uvs[c].y);
            }
            mesh.seam[v] = seam ? 1 : 0;
        }
    });
    mesh.border.assign(vertices.size(), 0);
    for (const std::uint32_t v : open) mesh.border[v] |= kBorderOpen;
    open = {};
    {
        constexpr std::uint32_t kNone = UINT32_MAX;
        std::vector<std::uint32_t> material_of(vertices.size(), kNone);
        for (std::size_t t = 0; t < triangle_material.size(); ++t) {
            for (std::size_t k = 0; k < 3; ++k) {
                const std::uint32_t c = mesh.canon[corners[t * 3 + k]];
                if (material_of[c] == kNone) material_of[c] = triangle_material[t];
                else if (material_of[c] != triangle_material[t]) mesh.border[c] |= kBorderMaterials;
            }
        }
        for (const std::uint32_t v : outside) {
            if (v < vertices.size()) mesh.border[mesh.canon[v]] |= kBorderFixed;
        }
        outside = {};
    }

    // --- Nivel 0: la malla original en clusteres, por trozos ---
    const std::size_t triangle_count = triangle_material.size();
    std::vector<Scratch> scratch(workers.count());
    ClusterSet all;
    std::vector<std::uint32_t> pending;
    {
        std::vector<Vec3> centers(triangle_count);
        workers.ranges(triangle_count, 65536, [&](std::size_t begin, std::size_t end) {
            for (std::size_t t = begin; t < end; ++t) {
                centers[t] = (vertices[corners[t * 3]].position + vertices[corners[t * 3 + 1]].position +
                              vertices[corners[t * 3 + 2]].position) *
                             (1.0f / 3.0f);
            }
        });
        // Los triangulos de cada material, seguidos.
        std::vector<std::uint32_t> order(triangle_count);
        std::iota(order.begin(), order.end(), 0u);
        std::stable_sort(order.begin(), order.end(),
                         [&](std::uint32_t a, std::uint32_t b) { return triangle_material[a] < triangle_material[b]; });
        struct Chunk {
            std::vector<std::uint32_t> triangles;
            std::uint32_t material = 0;
        };
        std::vector<Chunk> chunks;
        for (std::size_t begin = 0; begin < triangle_count;) {
            const std::uint32_t material = triangle_material[order[begin]];
            std::size_t end = begin;
            while (end < triangle_count && triangle_material[order[end]] == material) ++end;
            std::vector<std::uint32_t> own(order.begin() + static_cast<std::ptrdiff_t>(begin),
                                           order.begin() + static_cast<std::ptrdiff_t>(end));
            HierarchyMaterial entry;
            entry.material = material;
            entry.source_triangles = static_cast<std::uint32_t>(own.size());
            out.materials.push_back(entry);
            for (const auto& [from, to] : splitSpatially(own, centers, workers)) {
                Chunk& chunk = chunks.emplace_back();
                chunk.material = material;
                chunk.triangles.assign(own.begin() + static_cast<std::ptrdiff_t>(from), own.begin() + static_cast<std::ptrdiff_t>(to));
            }
            begin = end;
        }
        std::vector<ClusterSet> parts(chunks.size());
        workers.run(chunks.size(), [&](std::size_t i, unsigned thread) {
            if (cancelled()) return;
            Scratch& s = scratch[thread];
            const Chunk& chunk = chunks[i];
            s.map.begin(chunk.triangles.size() * 3);
            s.global.clear();
            s.part.clear();
            for (const std::uint32_t t : chunk.triangles) {
                for (std::size_t k = 0; k < 3; ++k) {
                    const std::uint32_t vertex = corners[static_cast<std::size_t>(t) * 3 + k];
                    const auto next = static_cast<std::uint32_t>(s.global.size());
                    const std::uint32_t local = s.map.insert(vertex, next);
                    if (local == next) s.global.push_back(vertex);
                    s.part.push_back(local);
                }
            }
            s.positions.resize(s.global.size());
            for (std::size_t v = 0; v < s.global.size(); ++v) s.positions[v] = vertices[s.global[v]].position;
            clusterize(mesh, s, s.part, chunk.material, parts[i]);
        });
        if (cancelled()) return false;
        for (ClusterSet& part : parts) {
            all.append(part);
            part = ClusterSet{};
        }
        for (std::uint32_t i = 0; i < all.clusters.size(); ++i) {
            BuildCluster& cluster = all.clusters[i];
            cluster.lod_center = cluster.center;
            cluster.lod_radius = cluster.radius;
            pending.push_back(i);
        }
    }
    corners = {};
    triangle_material = {};

    // --- Los demas niveles ---
    std::vector<BuildNode> nodes;
    std::vector<std::uint32_t> node_clusters;
    // Cierra un grupo: sus clusteres ya no cambian; un nodo por material.
    const auto close_group = [&](std::vector<std::uint32_t> ids, const Vec3& center, float radius, float error, std::uint8_t share) {
        std::stable_sort(ids.begin(), ids.end(), [&](std::uint32_t a, std::uint32_t b) {
            return all.clusters[a].material < all.clusters[b].material;
        });
        for (std::size_t begin = 0; begin < ids.size();) {
            const std::uint32_t material = all.clusters[ids[begin]].material;
            std::size_t end = begin;
            while (end < ids.size() && end - begin < kNodeMaxClusters && all.clusters[ids[end]].material == material) ++end;
            BuildNode node;
            node.first = static_cast<std::uint32_t>(node_clusters.size());
            node.count = static_cast<std::uint32_t>(end - begin);
            node.material = material;
            node.lod_center = center;
            node.lod_radius = radius;
            node.parent_error = error;
            node.parent_share = share;
            nodes.push_back(node);
            node_clusters.insert(node_clusters.end(), ids.begin() + static_cast<std::ptrdiff_t>(begin),
                                 ids.begin() + static_cast<std::ptrdiff_t>(end));
            begin = end;
        }
    };
    // Los que se quedan para siempre: con la esfera de los suyos (da igual: su
    // error de padre es infinito).
    const auto close_final = [&](const std::vector<std::uint32_t>& ids) {
        Vec3 center;
        for (const std::uint32_t id : ids) center += all.clusters[id].lod_center * (1.0f / static_cast<float>(ids.size()));
        float radius = 0.0f;
        for (const std::uint32_t id : ids) {
            radius = std::max(radius, core::length(all.clusters[id].lod_center - center) + all.clusters[id].lod_radius);
        }
        close_group(ids, center, radius * 1.00001f, kNoParentError, 255);
    };

    std::vector<std::uint32_t> owner(vertices.size());
    std::vector<std::uint8_t> shared(vertices.size());
    std::vector<std::uint32_t> order;
    std::vector<std::uint32_t> offsets;
    std::vector<std::uint32_t> next;
    float expected = 0.0f;  // el error normal de un grupo en este nivel
    std::vector<float> level_errors;
    for (std::uint32_t level = 1; level < 200 && !pending.empty(); ++level) {
        if (cancelled()) return false;
        std::size_t left = 0;
        for (const std::uint32_t id : pending) left += all.clusters[id].triangle_count;
        if (left <= kRootTriangles * out.materials.size()) break;

        partition(mesh, all, pending, order, offsets);
        const std::size_t group_count = offsets.size() - 1;

        // Vertices que comparten dos grupos: no se mueven en este nivel.
        constexpr std::uint32_t kNone = UINT32_MAX;
        std::fill(owner.begin(), owner.end(), kNone);
        std::fill(shared.begin(), shared.end(), std::uint8_t{0});
        for (std::uint32_t g = 0; g < group_count; ++g) {
            for (std::uint32_t i = offsets[g]; i < offsets[g + 1]; ++i) {
                const BuildCluster& cluster = all.clusters[order[i]];
                for (std::uint32_t v = 0; v < cluster.vertex_count; ++v) {
                    const std::uint32_t c = mesh.canon[all.vertices[cluster.vertex_offset + v]];
                    if (owner[c] == kNone) owner[c] = g;
                    else if (owner[c] != g) shared[c] = 1;
                }
            }
        }

        std::vector<GroupResult> results(group_count);
        workers.run(group_count, [&](std::size_t g, unsigned thread) {
            if (cancelled()) return;
            simplifyGroup(mesh, all, &order[offsets[g]], offsets[g + 1] - offsets[g], shared, expected, scratch[thread], results[g]);
        });
        if (cancelled()) return false;

        // De un nivel al siguiente el error crece 2 o 3 veces: el limite del que
        // viene, 4 veces el del medio de este.
        level_errors.clear();
        for (const GroupResult& result : results) {
            if (result.accepted && result.own_error > 0.0f) level_errors.push_back(result.own_error);
        }
        if (!level_errors.empty()) {
            const auto middle = level_errors.begin() + static_cast<std::ptrdiff_t>(level_errors.size() / 2);
            std::nth_element(level_errors.begin(), middle, level_errors.end());
            expected = std::max(expected, *middle * 4.0f);
        }

        // En orden: el resultado no depende de que hilo acabo antes.
        next.clear();
        bool progress = false;
        for (std::size_t g = 0; g < group_count; ++g) {
            const std::vector<std::uint32_t> ids(order.begin() + offsets[g], order.begin() + offsets[g + 1]);
            GroupResult& result = results[g];
            if (result.accepted) {
                progress = true;
                close_group(ids, result.center, result.radius, result.error, result.shape_share);
                for (BuildCluster& cluster : result.set.clusters) {
                    cluster.level = static_cast<std::uint8_t>(std::min(level, 255u));
                }
                const std::uint32_t first = all.append(result.set);
                for (std::uint32_t i = first; i < all.clusters.size(); ++i) next.push_back(i);
                result.set = ClusterSet{};
                continue;
            }
            // No baja: otra vez en el nivel siguiente, con otros vecinos. Si ya lo
            // intento bastante, se queda asi (y sus vertices, fijos para los demas).
            std::vector<std::uint32_t> final_ids;
            for (const std::uint32_t id : ids) {
                if (all.clusters[id].retries < kMaxRetries) {
                    ++all.clusters[id].retries;
                    next.push_back(id);
                    continue;
                }
                final_ids.push_back(id);
                const BuildCluster& cluster = all.clusters[id];
                for (std::uint32_t v = 0; v < cluster.vertex_count; ++v) {
                    mesh.border[mesh.canon[all.vertices[cluster.vertex_offset + v]]] |= kBorderFixed;
                }
            }
            if (!final_ids.empty()) close_final(final_ids);
        }
        pending.swap(next);
        if (!progress && group_count == 1) break;  // (un solo grupo: repetirlo da lo mismo)
    }
    // Lo mas simple que hay: nada lo sustituye.
    if (!pending.empty()) {
        partition(mesh, all, pending, order, offsets);
        for (std::size_t g = 0; g + 1 < offsets.size(); ++g) {
            close_final(std::vector<std::uint32_t>(order.begin() + offsets[g], order.begin() + offsets[g + 1]));
        }
    }

    // --- Resultado: los nodos por material y de mayor a menor error del padre ---
    std::vector<std::uint32_t> node_order(nodes.size());
    std::iota(node_order.begin(), node_order.end(), 0u);
    std::stable_sort(node_order.begin(), node_order.end(), [&](std::uint32_t a, std::uint32_t b) {
        if (nodes[a].material != nodes[b].material) return nodes[a].material < nodes[b].material;
        return nodes[a].parent_error > nodes[b].parent_error;
    });
    out.clusters.reserve(all.clusters.size());
    out.nodes.reserve(nodes.size());
    std::size_t material_index = 0;
    for (const std::uint32_t n : node_order) {
        const BuildNode& source_node = nodes[n];
        while (out.materials[material_index].material != source_node.material) ++material_index;
        HierarchyMaterial& material = out.materials[material_index];
        if (material.node_count == 0) material.first_node = static_cast<std::uint32_t>(out.nodes.size());
        ++material.node_count;

        HierarchyNode node;
        node.first_cluster = static_cast<std::uint32_t>(out.clusters.size());
        node.cluster_count = source_node.count;
        node.material = source_node.material;
        node.lod_center = source_node.lod_center;
        node.lod_radius = source_node.lod_radius;
        node.parent_error = source_node.parent_error;
        node.min_error = std::numeric_limits<float>::max();
        float min_shape = std::numeric_limits<float>::max();
        std::uint32_t node_triangles = 0;
        Vec3 node_low{INFINITY, INFINITY, INFINITY};
        Vec3 node_high{-INFINITY, -INFINITY, -INFINITY};
        for (std::uint32_t i = 0; i < source_node.count; ++i) {
            const BuildCluster& cluster = all.clusters[node_clusters[source_node.first + i]];
            HierarchyCluster gpu;
            gpu.center = cluster.center;
            gpu.radius = cluster.radius;
            gpu.half_extent = cluster.half_extent;
            gpu.error = cluster.error;
            gpu.lod_center = cluster.lod_center;
            gpu.lod_radius = cluster.lod_radius;
            gpu.vertex_offset = cluster.vertex_offset;
            gpu.triangle_offset = cluster.triangle_offset / 4;
            gpu.cone = cluster.cone;
            gpu.counts = static_cast<std::uint32_t>(cluster.vertex_count) | (static_cast<std::uint32_t>(cluster.triangle_count) << 8) |
                         (static_cast<std::uint32_t>(cluster.level) << 16) | (static_cast<std::uint32_t>(cluster.shape_share) << 24);
            out.clusters.push_back(gpu);
            out.levels = std::max(out.levels, static_cast<std::uint32_t>(cluster.level) + 1);
            node.min_error = std::min(node.min_error, cluster.error);
            min_shape = std::min(min_shape, gpu.shape());
            node_triangles += cluster.triangle_count;
            const Vec3 a = cluster.center - cluster.half_extent, b = cluster.center + cluster.half_extent;
            node_low = Vec3{std::min(node_low.x, a.x), std::min(node_low.y, a.y), std::min(node_low.z, a.z)};
            node_high = Vec3{std::max(node_high.x, b.x), std::max(node_high.y, b.y), std::max(node_high.z, b.z)};
        }
        node.center = (node_low + node_high) * 0.5f;
        node.half_extent = (node_high - node_low) * 0.5f + Vec3(mesh.extent * 1e-6f);
        // (Con el mismo producto que minShape(): que el redondeo no lo suba.)
        const auto counts_with = [&](std::uint32_t low_share) {
            return node_triangles | (low_share << 16) | (static_cast<std::uint32_t>(source_node.parent_share) << 24);
        };
        std::uint32_t low_share =
            node.min_error > 0.0f ? static_cast<std::uint32_t>(std::clamp(min_shape / node.min_error * 256.0f, 0.0f, 255.0f)) : 0u;
        node.counts = counts_with(low_share);
        while (low_share > 0 && node.minShape() > min_shape) node.counts = counts_with(--low_share);
        out.nodes.push_back(node);
    }
    orderForShadows(out);
    out.vertices = std::move(all.vertices);
    out.triangles = std::move(all.triangles);
    out.lod_center = (low + high) * 0.5f;
    for (const HierarchyNode& node : out.nodes) {
        out.lod_radius = std::max(out.lod_radius, core::length(node.lod_center - out.lod_center) + node.lod_radius);
    }
    out.source_triangles = triangle_count;
    out.source_vertices = vertices.size();
    out.build_seconds = std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count();
    return true;
}

// --- Cache ---

std::uint64_t clusterSourceKey(const ClusterSource& source) {
    std::uint64_t key = 0x11e2a11c1u + kBuilderVersion;
    const std::uint32_t limits[3] = {kClusterMaxVertices, kClusterMaxTriangles, kNodeMaxClusters};
    key = hashBytes(limits, sizeof(limits), key);
    key = hashBytes(source.vertices.data(), source.vertices.size() * sizeof(SkinnedVertex), key);
    key = hashBytes(source.indices.data(), source.indices.size() * sizeof(std::uint32_t), key);
    key = hashBytes(source.vertex_colors.data(), source.vertex_colors.size() * sizeof(std::uint32_t), key);
    key = hashBytes(source.lightmap_uvs.data(), source.lightmap_uvs.size() * sizeof(core::Vec2), key);
    key = hashBytes(source.eligible.data(), source.eligible.size(), key);
    for (const SubMesh& submesh : source.submeshes) {
        const std::uint32_t range[3] = {submesh.first_index, submesh.index_count, submesh.material};
        key = hashBytes(range, sizeof(range), key);
    }
    return key != 0 ? key : 1;
}

namespace {

constexpr std::uint32_t kCacheMagic = 0x43565243;  // "CRVC"
// Lo que pueden ocupar todas juntas: al pasarse, fuera las que llevan mas tiempo
// sin usarse.
constexpr std::uintmax_t kCacheLimit = 4ull * 1024 * 1024 * 1024;
constexpr const char* kCacheExtension = ".crclusters";

struct CacheHeader {
    std::uint32_t magic = kCacheMagic;
    std::uint32_t version = kBuilderVersion;
    std::uint64_t key = 0;
    std::uint64_t clusters = 0;
    std::uint64_t nodes = 0;
    std::uint64_t materials = 0;
    std::uint64_t vertices = 0;
    std::uint64_t triangles = 0;
    std::uint64_t source_triangles = 0;
    std::uint64_t source_vertices = 0;
    float lod_center[3] = {};
    float lod_radius = 0.0f;
    std::uint32_t closed = 0;
    std::uint32_t levels = 0;
    float build_seconds = 0.0f;
    std::uint32_t pad = 0;
    std::uint64_t content = 0;  // huella de los datos
};

std::uint64_t contentHash(const ClusterHierarchy& h) {
    std::uint64_t key = hashBytes(h.clusters.data(), h.clusters.size() * sizeof(HierarchyCluster), 0xC1);
    key = hashBytes(h.nodes.data(), h.nodes.size() * sizeof(HierarchyNode), key);
    key = hashBytes(h.materials.data(), h.materials.size() * sizeof(HierarchyMaterial), key);
    key = hashBytes(h.vertices.data(), h.vertices.size() * sizeof(std::uint32_t), key);
    return hashBytes(h.triangles.data(), h.triangles.size(), key);
}

void trimCache(const std::filesystem::path& folder, const std::filesystem::path& keep) {
    struct Entry {
        std::filesystem::file_time_type time;
        std::uintmax_t size = 0;
        std::filesystem::path path;
    };
    std::vector<Entry> entries;
    std::uintmax_t total = 0;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->path().extension() != kCacheExtension) continue;
        std::error_code entry_ec;
        const std::uintmax_t size = it->file_size(entry_ec);
        const std::filesystem::file_time_type time = it->last_write_time(entry_ec);
        if (entry_ec) continue;
        total += size;
        if (it->path() != keep) entries.push_back(Entry{time, size, it->path()});
    }
    if (total <= kCacheLimit) return;
    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) { return a.time < b.time; });
    for (const Entry& entry : entries) {
        if (total <= kCacheLimit) break;
        std::error_code remove_ec;
        if (std::filesystem::remove(entry.path, remove_ec)) total -= entry.size;
    }
}

}  // namespace

std::filesystem::path clusterCachePath(std::uint64_t key) {
    std::filesystem::path folder;
    if (textureCacheWritable()) {
        folder = textureCacheFolder().parent_path() / "Clusters";
    } else if (const char* local = std::getenv("LOCALAPPDATA"); local != nullptr && *local != '\0') {
        folder = std::filesystem::path(local) / "Cramion" / "Cache" / "Clusters";
    }
    if (folder.empty()) return {};
    char name[32];
    std::snprintf(name, sizeof(name), "%016llx", static_cast<unsigned long long>(key));
    return folder / (std::string(name) + kCacheExtension);
}

bool readClusterHierarchy(const std::filesystem::path& file, std::uint64_t key, ClusterHierarchy& out) {
    out = ClusterHierarchy{};
    if (file.empty()) return false;
    std::error_code ec;
    const std::uintmax_t size = std::filesystem::file_size(file, ec);
    if (ec || size < sizeof(CacheHeader)) return false;
    std::ifstream in(file, std::ios::binary);
    CacheHeader header;
    in.read(reinterpret_cast<char*>(&header), sizeof(header));
    if (!in || header.magic != kCacheMagic || header.version != kBuilderVersion || header.key != key) return false;
    const std::uint64_t limit = size;  // (ninguna lista puede tener mas elementos que bytes el archivo)
    if (header.clusters > limit || header.nodes > limit || header.materials > limit || header.vertices > limit ||
        header.triangles > limit) {
        return false;
    }
    const std::uint64_t expected = sizeof(header) + header.clusters * sizeof(HierarchyCluster) +
                                   header.nodes * sizeof(HierarchyNode) + header.materials * sizeof(HierarchyMaterial) +
                                   header.vertices * sizeof(std::uint32_t) + header.triangles;
    if (expected != size) return false;
    const auto read = [&](auto& list, std::uint64_t count) {
        list.resize(static_cast<std::size_t>(count));
        in.read(reinterpret_cast<char*>(list.data()), static_cast<std::streamsize>(list.size() * sizeof(list[0])));
        return static_cast<bool>(in);
    };
    ClusterHierarchy result;
    if (!read(result.clusters, header.clusters) || !read(result.nodes, header.nodes) ||
        !read(result.materials, header.materials) || !read(result.vertices, header.vertices) ||
        !read(result.triangles, header.triangles) || contentHash(result) != header.content) {
        return false;
    }
    in.close();
    for (const HierarchyMaterial& material : result.materials) {
        if (material.first_node > result.nodes.size() || material.node_count > result.nodes.size() - material.first_node) return false;
    }
    orderForShadows(result);
    result.lod_center = Vec3{header.lod_center[0], header.lod_center[1], header.lod_center[2]};
    result.lod_radius = header.lod_radius;
    result.closed = header.closed != 0;
    result.levels = header.levels;
    result.source_triangles = header.source_triangles;
    result.source_vertices = header.source_vertices;
    result.build_seconds = header.build_seconds;
    out = std::move(result);
    // Usada ahora: la limpieza quita antes las que nadie lee.
    std::filesystem::last_write_time(file, std::filesystem::file_time_type::clock::now(), ec);
    return !out.empty();
}

bool writeClusterHierarchy(const std::filesystem::path& file, std::uint64_t key, const ClusterHierarchy& hierarchy) {
    if (file.empty() || hierarchy.empty()) return false;
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    // A un archivo aparte y luego el cambio de nombre: otro proceso nunca lee uno
    // a medias.
    std::filesystem::path temporary = file;
    temporary += ".tmp" + std::to_string(std::hash<std::thread::id>{}(std::this_thread::get_id()) & 0xFFFFFu);
    {
        std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
        if (!stream) return false;
        CacheHeader header;
        header.key = key;
        header.clusters = hierarchy.clusters.size();
        header.nodes = hierarchy.nodes.size();
        header.materials = hierarchy.materials.size();
        header.vertices = hierarchy.vertices.size();
        header.triangles = hierarchy.triangles.size();
        header.source_triangles = hierarchy.source_triangles;
        header.source_vertices = hierarchy.source_vertices;
        header.lod_center[0] = hierarchy.lod_center.x;
        header.lod_center[1] = hierarchy.lod_center.y;
        header.lod_center[2] = hierarchy.lod_center.z;
        header.lod_radius = hierarchy.lod_radius;
        header.closed = hierarchy.closed ? 1 : 0;
        header.levels = hierarchy.levels;
        header.build_seconds = hierarchy.build_seconds;
        header.content = contentHash(hierarchy);
        const auto write = [&](const void* data, std::size_t bytes) {
            stream.write(static_cast<const char*>(data), static_cast<std::streamsize>(bytes));
        };
        write(&header, sizeof(header));
        write(hierarchy.clusters.data(), hierarchy.clusters.size() * sizeof(HierarchyCluster));
        write(hierarchy.nodes.data(), hierarchy.nodes.size() * sizeof(HierarchyNode));
        write(hierarchy.materials.data(), hierarchy.materials.size() * sizeof(HierarchyMaterial));
        write(hierarchy.vertices.data(), hierarchy.vertices.size() * sizeof(std::uint32_t));
        write(hierarchy.triangles.data(), hierarchy.triangles.size());
        stream.close();
        if (!stream) {
            std::filesystem::remove(temporary, ec);
            return false;
        }
    }
    std::filesystem::rename(temporary, file, ec);
    if (ec) {
        std::error_code remove_ec;
        std::filesystem::remove(temporary, remove_ec);
        return false;
    }
    trimCache(file.parent_path(), file);
    return true;
}

}  // namespace cramion::asset
