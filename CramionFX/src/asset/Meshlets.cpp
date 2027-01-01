#include "CramionFX/asset/Meshlets.h"

#include "../core/CacheFolder.h"
#include "CramionFX/core/ContentHash.h"

#include <meshoptimizer.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstring>

namespace cramion::asset {
namespace {

constexpr std::size_t kMaxVertices = 64;
constexpr std::size_t kMaxTriangles = 124;
constexpr float kConeWeight = 0.25f;

// Subirlo al cambiar como se hacen (buildMeshlets, isClosedMesh) o el formato de abajo: los
// archivos de antes dejan de valer.
constexpr std::uint32_t kVersion = 1;
constexpr std::uint32_t kMagic = 0x544C4D43;  // "CMLT"
constexpr const char* kExtension = ".crmeshlets";
// Lo que pueden ocupar todos los de una carpeta y cada cuantos archivos nuevos se mira.
constexpr std::uintmax_t kCacheLimit = 1ull << 30;
constexpr std::uint32_t kTrimEvery = 256;
// Con menos triangulos (sumando niveles) se hacen antes que abrir un archivo.
constexpr std::size_t kLeastTriangles = 2000;

core::CacheFolders& folders() {
    static core::CacheFolders f("CRAMION_MESHLET_CACHE");
    return f;
}

std::atomic<std::uint32_t> g_shipped{0};
std::atomic<std::uint32_t> g_cached{0};
std::atomic<std::uint32_t> g_built{0};
std::atomic<std::uint64_t> g_microseconds{0};

// Las submallas de un nivel (0 = la malla entera) y de donde salen sus indices.
const std::vector<SubMesh>& levelSubmeshes(const ModelData& model, std::size_t level) {
    return level == 0 ? model.submeshes : model.lods[level - 1].submeshes;
}

bool leftOut(const SubMesh& submesh, const std::vector<bool>& left_out) {
    return submesh.material < left_out.size() && left_out[submesh.material];
}

std::uint64_t mix(std::uint64_t h, std::uint64_t value) {
    h ^= value + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
    h ^= h >> 33;
    h *= 0xff51afd7ed558ccdULL;
    h ^= h >> 33;
    return h;
}

// ¿Cada arista (con los vertices soldados por posicion) la comparten exactamente dos
// triangulos? (MeshletMesh::closed)
bool isClosedMesh(const ModelData& model, const std::vector<bool>& left_out) {
    const std::vector<std::uint32_t>& indices = model.indices.get();
    std::size_t triangles = 0;
    for (const SubMesh& submesh : model.submeshes) triangles += submesh.index_count / 3;
    if (triangles == 0 || triangles > 2'000'000) return false;  // enorme: no se comprueba (tiempo de carga)

    // Soldado con tolerancia (1/100000 del tamano del modelo): en las costuras
    // de UV las copias de un vertice pueden diferir en el ultimo bit
    // (cos(2 pi) != 1) y la malla parecia abierta.
    const std::vector<SkinnedVertex>& vertices = model.vertices.get();
    core::Vec3 low = vertices[0].position;
    core::Vec3 high = low;
    for (const SkinnedVertex& v : vertices) {
        low = core::Vec3{std::min(low.x, v.position.x), std::min(low.y, v.position.y), std::min(low.z, v.position.z)};
        high = core::Vec3{std::max(high.x, v.position.x), std::max(high.y, v.position.y), std::max(high.z, v.position.z)};
    }
    const float extent = std::max(std::max(high.x - low.x, high.y - low.y), std::max(high.z - low.z, 1e-6f));
    const float cell = extent * 1e-5f;

    // Tablas planas (direccionamiento abierto, al menos el doble de huecos que de datos).
    constexpr std::uint32_t kNone = 0xFFFFFFFFu;
    const auto slots = [](std::size_t count) { return std::bit_ceil(std::max<std::size_t>(count * 2, 16)); };
    struct Place {
        std::uint32_t x, y, z;
        std::uint32_t vertex = 0xFFFFFFFFu;  // el primero que cayo ahi
    };
    std::vector<Place> places(slots(std::min(vertices.size(), triangles * 3)));
    std::vector<std::uint32_t> welded(vertices.size(), kNone);
    const auto weld = [&](std::uint32_t vertex) {
        if (welded[vertex] != kNone) return welded[vertex];
        const core::Vec3& p = vertices[vertex].position;
        const auto x = static_cast<std::uint32_t>(std::lround((p.x - low.x) / cell));
        const auto y = static_cast<std::uint32_t>(std::lround((p.y - low.y) / cell));
        const auto z = static_cast<std::uint32_t>(std::lround((p.z - low.z) / cell));
        const std::size_t mask = places.size() - 1;
        for (std::size_t i = static_cast<std::size_t>(mix((static_cast<std::uint64_t>(x) << 32) | y, z)) & mask;;
             i = (i + 1) & mask) {
            Place& place = places[i];
            if (place.vertex == kNone) place = Place{x, y, z, vertex};
            if (place.x == x && place.y == y && place.z == z) return welded[vertex] = place.vertex;
        }
    };
    struct Edge {
        std::uint64_t key = ~0ull;
        std::uint32_t count = 0;
    };
    std::vector<Edge> edges(slots(triangles * 3 / 2));
    const std::size_t edge_mask = edges.size() - 1;
    std::size_t known = 0;
    std::size_t open = 0;  // las que de momento tienen un solo triangulo
    for (const SubMesh& submesh : model.submeshes) {
        if (leftOut(submesh, left_out)) continue;
        for (std::uint32_t t = 0; t + 2 < submesh.index_count; t += 3) {
            const std::uint32_t v[3] = {weld(indices[submesh.first_index + t]), weld(indices[submesh.first_index + t + 1]),
                                        weld(indices[submesh.first_index + t + 2])};
            if (v[0] == v[1] || v[1] == v[2] || v[0] == v[2]) continue;  // degenerado
            for (int e = 0; e < 3; ++e) {
                const std::uint32_t a = std::min(v[e], v[(e + 1) % 3]);
                const std::uint32_t b = std::max(v[e], v[(e + 1) % 3]);
                const std::uint64_t key = (static_cast<std::uint64_t>(a) << 32) | b;
                std::size_t i = static_cast<std::size_t>(mix(key, 0xED6Eu)) & edge_mask;
                while (edges[i].key != key && edges[i].key != ~0ull) i = (i + 1) & edge_mask;
                if (edges[i].key == ~0ull) {
                    // Una cerrada tiene como mucho tres aristas por cada dos triangulos.
                    if (++known > triangles * 3 / 2) return false;
                    edges[i].key = key;
                }
                const std::uint32_t count = ++edges[i].count;
                if (count > 2) return false;
                count == 1 ? ++open : --open;
            }
        }
    }
    return known > 0 && open == 0;
}

// Todos los grupos de un solo hueso?
bool movesWithOneBone(const ModelData& model, const MeshletMesh& mesh) {
    const std::vector<SkinnedVertex>& vertices = model.vertices.get();
    for (const Meshlet& m : mesh.meshlets) {
        const std::uint32_t bone = vertices[mesh.vertices[m.vertex_offset]].joints[0];
        for (std::uint32_t v = 0; v < m.vertex_count; ++v) {
            const SkinnedVertex& x = vertices[mesh.vertices[m.vertex_offset + v]];
            if (x.joints[0] != bone || x.weights[0] != 1.0f || x.weights[1] != 0.0f || x.weights[2] != 0.0f ||
                x.weights[3] != 0.0f) {
                return false;
            }
        }
    }
    return true;
}

MeshletMesh buildMeshlets(const ModelData& model) {
    MeshletMesh mesh;
    const float* positions = &model.vertices.get()[0].position.x;
    const std::size_t vertex_count = model.vertices.size();
    constexpr std::size_t kStride = sizeof(SkinnedVertex);
    std::vector<meshopt_Meshlet> built;
    std::vector<unsigned int> built_vertices;
    std::vector<unsigned char> built_triangles;
    for (std::size_t level = 0; level <= model.lods.size(); ++level) {
        const std::vector<SubMesh>& submeshes = levelSubmeshes(model, level);
        const std::vector<std::uint32_t>& indices = level == 0 ? model.indices.get() : model.lod_indices.get();
        std::vector<MeshletRange> ranges(submeshes.size());
        for (std::size_t s = 0; s < submeshes.size(); ++s) {
            const SubMesh& submesh = submeshes[s];
            if (submesh.index_count < 3) continue;
            const std::size_t bound = meshopt_buildMeshletsBound(submesh.index_count, kMaxVertices, kMaxTriangles);
            built.resize(bound);
            built_vertices.resize(bound * kMaxVertices);
            built_triangles.resize(bound * kMaxTriangles * 3);
            const std::size_t count = meshopt_buildMeshlets(
                built.data(), built_vertices.data(), built_triangles.data(), indices.data() + submesh.first_index,
                submesh.index_count, positions, vertex_count, kStride, kMaxVertices, kMaxTriangles, kConeWeight);
            ranges[s] = MeshletRange{static_cast<std::uint32_t>(mesh.meshlets.size()), static_cast<std::uint32_t>(count)};
            for (std::size_t i = 0; i < count; ++i) {
                const meshopt_Meshlet& m = built[i];
                const meshopt_Bounds bounds =
                    meshopt_computeMeshletBounds(&built_vertices[m.vertex_offset], &built_triangles[m.triangle_offset],
                                                 m.triangle_count, positions, vertex_count, kStride);
                Meshlet out{};
                out.center_radius = core::Vec4{bounds.center[0], bounds.center[1], bounds.center[2], bounds.radius};
                out.cone_axis_cutoff =
                    core::Vec4{bounds.cone_axis[0], bounds.cone_axis[1], bounds.cone_axis[2], bounds.cone_cutoff};
                out.cone_apex = core::Vec4{bounds.cone_apex[0], bounds.cone_apex[1], bounds.cone_apex[2], 0.0f};
                out.vertex_offset = static_cast<std::uint32_t>(mesh.vertices.size());
                out.triangle_offset = static_cast<std::uint32_t>(mesh.triangles.size());
                out.vertex_count = m.vertex_count;
                out.triangle_count = m.triangle_count;
                mesh.vertices.insert(mesh.vertices.end(), built_vertices.begin() + m.vertex_offset,
                                     built_vertices.begin() + m.vertex_offset + m.vertex_count);
                mesh.triangles.insert(mesh.triangles.end(), built_triangles.begin() + m.triangle_offset,
                                      built_triangles.begin() + m.triangle_offset + m.triangle_count * 3);
                mesh.meshlets.push_back(out);
            }
        }
        mesh.ranges.push_back(std::move(ranges));
    }
    mesh.one_bone = movesWithOneBone(model, mesh);
    // Se mira la malla entera; los niveles heredan (el simplificador no abre mallas cerradas).
    mesh.closed = isClosedMesh(model, {});
    return mesh;
}

// --- El archivo ---
//
// Cabecera; submallas de cada nivel; cuantos meshlets tiene cada una; vertices y triangulos
// de cada meshlet (un byte y otro); sus esferas y conos y los vertices de todos, comprimidos
// con los codificadores de meshoptimizer, y los triangulos tal cual. Los desplazamientos no
// van: todo es seguido. En little endian, como en memoria.

struct Header {
    std::uint32_t magic = kMagic;
    std::uint32_t version = kVersion;
    std::uint64_t key = 0;
    std::uint64_t content = 0;  // huella del archivo entero con este campo a 0
    std::uint32_t levels = 0;
    std::uint32_t submeshes = 0;
    std::uint32_t meshlets = 0;
    std::uint32_t flags = 0;  // 1 cerrada, 2 un solo hueso por meshlet
    std::uint64_t vertices = 0;
    std::uint64_t triangle_bytes = 0;
    std::uint64_t bounds_bytes = 0;
    std::uint64_t vertex_bytes = 0;
};
struct Bounds {
    core::Vec4 center_radius{};
    core::Vec4 cone_axis_cutoff{};
    core::Vec4 cone_apex{};
};
static_assert(sizeof(Header) == 72 && sizeof(Bounds) == 48 && sizeof(Meshlet) == 64);
static_assert(offsetof(Meshlet, vertex_offset) == sizeof(Bounds));
static_assert(kMaxVertices <= 255 && kMaxTriangles <= 255);

std::uint64_t contentOf(std::vector<std::uint8_t>& bytes) {
    std::uint8_t* field = bytes.data() + offsetof(Header, content);
    std::uint64_t kept = 0;
    std::memcpy(&kept, field, sizeof(kept));
    std::memset(field, 0, sizeof(kept));
    const std::uint64_t content = core::hashBytes(bytes.data(), bytes.size(), 0x3E541E75ULL);
    std::memcpy(field, &kept, sizeof(kept));
    return content;
}

// La malla con sus niveles: nada mas decide como salen. Nunca 0.
std::uint64_t keyOf(const ModelData& model) {
    const std::uint64_t start[] = {kVersion, model.vertices.size(), model.indices.size(), model.lod_indices.size(),
                                   model.lods.size()};
    std::uint64_t key = core::hashBytes(start, sizeof(start), 0x3E54u);
    key = core::hashBytes(model.vertices.get().data(), model.vertices.size() * sizeof(SkinnedVertex), key);
    key = core::hashBytes(model.indices.get().data(), model.indices.size() * sizeof(std::uint32_t), key);
    key = core::hashBytes(model.lod_indices.get().data(), model.lod_indices.size() * sizeof(std::uint32_t), key);
    for (std::size_t level = 0; level <= model.lods.size(); ++level) {
        const std::vector<SubMesh>& submeshes = levelSubmeshes(model, level);
        key = mix(key, submeshes.size());
        for (const SubMesh& s : submeshes) key = mix(key, (static_cast<std::uint64_t>(s.first_index) << 32) | s.index_count);
    }
    return key != 0 ? key : 1;
}

bool worthStoring(const ModelData& model) {
    return !model.provisional_lods && model.indices.size() + model.lod_indices.size() >= kLeastTriangles * 3;
}

// El archivo entero. Vacio si algo no cabe en el formato.
std::vector<std::uint8_t> encode(const MeshletMesh& mesh, std::uint64_t key) {
    Header header;
    header.key = key;
    header.levels = static_cast<std::uint32_t>(mesh.ranges.size());
    header.meshlets = static_cast<std::uint32_t>(mesh.meshlets.size());
    header.flags = (mesh.closed ? 1u : 0u) | (mesh.one_bone ? 2u : 0u);
    header.vertices = mesh.vertices.size();
    header.triangle_bytes = mesh.triangles.size();
    std::vector<std::uint32_t> levels;
    std::vector<std::uint32_t> counts;
    std::uint32_t next = 0;
    for (const std::vector<MeshletRange>& level : mesh.ranges) {
        levels.push_back(static_cast<std::uint32_t>(level.size()));
        for (const MeshletRange& range : level) {
            if (range.count != 0 && range.first != next) return {};
            counts.push_back(range.count);
            next += range.count;
        }
    }
    if (next != header.meshlets) return {};
    header.submeshes = static_cast<std::uint32_t>(counts.size());
    std::vector<std::uint8_t> sizes;
    std::vector<Bounds> bounds;
    sizes.reserve(mesh.meshlets.size() * 2);
    bounds.reserve(mesh.meshlets.size());
    std::size_t vertices = 0;
    std::size_t triangles = 0;
    for (const Meshlet& m : mesh.meshlets) {
        if (m.vertex_offset != vertices || m.triangle_offset != triangles) return {};
        vertices += m.vertex_count;
        triangles += m.triangle_count * 3;
        sizes.push_back(static_cast<std::uint8_t>(m.vertex_count));
        sizes.push_back(static_cast<std::uint8_t>(m.triangle_count));
        bounds.push_back(Bounds{m.center_radius, m.cone_axis_cutoff, m.cone_apex});
    }
    if (vertices != mesh.vertices.size() || triangles != mesh.triangles.size()) return {};
    const auto pack = [](const auto& list) {
        using T = typename std::decay_t<decltype(list)>::value_type;
        std::vector<std::uint8_t> out;
        if (list.empty()) return out;
        out.resize(meshopt_encodeVertexBufferBound(list.size(), sizeof(T)));
        out.resize(meshopt_encodeVertexBuffer(out.data(), out.size(), list.data(), list.size(), sizeof(T)));
        return out;
    };
    const std::vector<std::uint8_t> packed_bounds = pack(bounds);
    const std::vector<std::uint8_t> packed_vertices = pack(mesh.vertices);
    header.bounds_bytes = packed_bounds.size();
    header.vertex_bytes = packed_vertices.size();

    std::vector<std::uint8_t> out;
    out.reserve(sizeof(Header) + (levels.size() + counts.size()) * sizeof(std::uint32_t) + sizes.size() +
                packed_bounds.size() + packed_vertices.size() + mesh.triangles.size());
    const auto put = [&](const void* data, std::size_t size) {
        const auto* from = static_cast<const std::uint8_t*>(data);
        out.insert(out.end(), from, from + size);
    };
    put(&header, sizeof(header));
    put(levels.data(), levels.size() * sizeof(std::uint32_t));
    put(counts.data(), counts.size() * sizeof(std::uint32_t));
    put(sizes.data(), sizes.size());
    put(packed_bounds.data(), packed_bounds.size());
    put(packed_vertices.data(), packed_vertices.size());
    put(mesh.triangles.data(), mesh.triangles.size());
    const std::uint64_t content = contentOf(out);
    std::memcpy(out.data() + offsetof(Header, content), &content, sizeof(content));
    return out;
}

bool read(const std::filesystem::path& file, std::uint64_t key, const ModelData& model, MeshletMesh& mesh) {
    std::vector<std::uint8_t> bytes;
    if (!core::readCacheFile(file, sizeof(Header), bytes)) return false;
    Header h;
    std::memcpy(&h, bytes.data(), sizeof(h));
    if (h.magic != kMagic || h.version != kVersion || h.key != key) return false;
    if (contentOf(bytes) != h.content) return false;  // a medias o danado
    // (desde aqui, lo que se escribio: lo que se mira es que sea para este modelo)
    const std::uint64_t expected = sizeof(Header) + (std::uint64_t{h.levels} + h.submeshes) * sizeof(std::uint32_t) +
                                   std::uint64_t{h.meshlets} * 2 + h.bounds_bytes + h.vertex_bytes + h.triangle_bytes;
    if (expected != bytes.size() || h.levels != model.lods.size() + 1) return false;
    const std::uint8_t* at = bytes.data() + sizeof(Header);
    std::vector<std::uint32_t> levels(h.levels);
    std::memcpy(levels.data(), at, levels.size() * sizeof(std::uint32_t));
    at += levels.size() * sizeof(std::uint32_t);
    std::vector<std::uint32_t> counts(h.submeshes);
    std::memcpy(counts.data(), at, counts.size() * sizeof(std::uint32_t));
    at += counts.size() * sizeof(std::uint32_t);
    MeshletMesh out;
    std::size_t used = 0;
    std::uint32_t next = 0;
    for (std::size_t level = 0; level < levels.size(); ++level) {
        if (levels[level] != levelSubmeshes(model, level).size() || levels[level] > counts.size() - used) return false;
        std::vector<MeshletRange> ranges(levels[level]);
        for (MeshletRange& range : ranges) {
            range = MeshletRange{next, counts[used++]};
            if (range.count > h.meshlets - next) return false;
            next += range.count;
        }
        out.ranges.push_back(std::move(ranges));
    }
    if (next != h.meshlets) return false;

    const std::uint8_t* sizes = at;
    at += std::size_t{h.meshlets} * 2;
    std::vector<Bounds> bounds(h.meshlets);
    out.vertices.resize(static_cast<std::size_t>(h.vertices));
    const auto unpack = [&](auto& list, std::uint64_t size) {
        const bool ok = list.empty() || meshopt_decodeVertexBuffer(list.data(), list.size(), sizeof(list[0]), at,
                                                                   static_cast<std::size_t>(size)) == 0;
        at += size;
        return ok;
    };
    if (!unpack(bounds, h.bounds_bytes) || !unpack(out.vertices, h.vertex_bytes)) return false;
    const std::size_t vertex_count = model.vertices.size();
    for (const std::uint32_t v : out.vertices) {
        if (v >= vertex_count) return false;
    }
    out.triangles.assign(at, at + h.triangle_bytes);
    out.meshlets.resize(h.meshlets);
    std::uint64_t vertices = 0;
    std::uint64_t triangles = 0;
    for (std::size_t i = 0; i < out.meshlets.size(); ++i) {
        Meshlet& m = out.meshlets[i];
        m.center_radius = bounds[i].center_radius;
        m.cone_axis_cutoff = bounds[i].cone_axis_cutoff;
        m.cone_apex = bounds[i].cone_apex;
        m.vertex_offset = static_cast<std::uint32_t>(vertices);
        m.triangle_offset = static_cast<std::uint32_t>(triangles);
        m.vertex_count = sizes[i * 2];
        m.triangle_count = sizes[i * 2 + 1];
        vertices += m.vertex_count;
        triangles += m.triangle_count * 3;
    }
    if (vertices != h.vertices || triangles != h.triangle_bytes) return false;
    out.closed = (h.flags & 1u) != 0;
    out.one_bone = (h.flags & 2u) != 0;
    mesh = std::move(out);
    return true;
}

}  // namespace

MeshletMesh meshletsOf(const ModelData& model) {
    MeshletMesh mesh;
    if (model.vertices.empty()) return mesh;
    const bool stored = worthStoring(model);
    const std::filesystem::path shipped = stored ? folders().shipped() : std::filesystem::path();
    const std::filesystem::path own = stored ? folders().own() : std::filesystem::path();
    const std::uint64_t key = shipped.empty() && own.empty() ? 0 : keyOf(model);
    if (!shipped.empty() && read(core::cacheFileName(shipped, key, kExtension), key, model, mesh)) {
        ++g_shipped;
        return mesh;
    }
    const std::filesystem::path file = own.empty() ? std::filesystem::path() : core::cacheFileName(own, key, kExtension);
    if (!file.empty() && read(file, key, model, mesh)) {
        ++g_cached;
        core::touchCacheFile(file);
        return mesh;
    }
    const auto start = std::chrono::steady_clock::now();
    mesh = buildMeshlets(model);
    ++g_built;
    g_microseconds += static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count());
    if (!file.empty()) {
        const std::vector<std::uint8_t> bytes = encode(mesh, key);
        if (!bytes.empty() && core::writeCacheFile(file, bytes)) {
            static std::atomic<std::uint32_t> written{0};
            if (written++ % kTrimEvery == 0) core::trimCacheFolder(own, kExtension, kCacheLimit, file);
        }
    }
    return mesh;
}

MeshletMesh meshletsOf(const ModelData& model, const std::vector<bool>& left_out) {
    MeshletMesh all = meshletsOf(model);
    bool any = false;
    for (std::size_t level = 0; level < all.ranges.size() && !any; ++level) {
        for (const SubMesh& submesh : levelSubmeshes(model, level)) any = any || leftOut(submesh, left_out);
    }
    if (!any) return all;
    MeshletMesh mesh;
    for (std::size_t level = 0; level < all.ranges.size(); ++level) {
        const std::vector<SubMesh>& submeshes = levelSubmeshes(model, level);
        std::vector<MeshletRange> ranges(submeshes.size());
        for (std::size_t s = 0; s < submeshes.size(); ++s) {
            const MeshletRange from = all.ranges[level][s];
            if (from.count == 0 || leftOut(submeshes[s], left_out)) continue;
            ranges[s] = MeshletRange{static_cast<std::uint32_t>(mesh.meshlets.size()), from.count};
            for (std::uint32_t i = from.first; i < from.first + from.count; ++i) {
                Meshlet m = all.meshlets[i];
                const auto vertices = all.vertices.begin() + m.vertex_offset;
                const auto triangles = all.triangles.begin() + m.triangle_offset;
                m.vertex_offset = static_cast<std::uint32_t>(mesh.vertices.size());
                m.triangle_offset = static_cast<std::uint32_t>(mesh.triangles.size());
                mesh.vertices.insert(mesh.vertices.end(), vertices, vertices + m.vertex_count);
                mesh.triangles.insert(mesh.triangles.end(), triangles, triangles + m.triangle_count * 3);
                mesh.meshlets.push_back(m);
            }
        }
        mesh.ranges.push_back(std::move(ranges));
    }
    if (mesh.meshlets.empty()) return mesh;  // (todo fuera)
    mesh.one_bone = all.one_bone || movesWithOneBone(model, mesh);
    mesh.closed = isClosedMesh(model, left_out);
    return mesh;
}

void setMeshletCacheFolder(const std::filesystem::path& folder) { folders().setOwn(folder); }

void setShippedMeshletFolder(const std::filesystem::path& folder) { folders().setShipped(folder); }

std::filesystem::path shipMeshlets(const ModelData& model, const std::filesystem::path& folder) {
    if (model.vertices.empty() || !model.animations.empty() || !worthStoring(model)) return {};
    const std::uint64_t key = keyOf(model);
    const std::filesystem::path file = core::cacheFileName(folder, key, kExtension);
    std::error_code ec;
    if (std::filesystem::exists(file, ec)) return file;  // otra pieza con la misma malla
    const std::vector<std::uint8_t> bytes = encode(meshletsOf(model), key);
    return !bytes.empty() && core::writeCacheFile(file, bytes) ? file : std::filesystem::path();
}

MeshletCacheStats meshletCacheStats() {
    MeshletCacheStats s;
    s.shipped = g_shipped.load();
    s.cached = g_cached.load();
    s.built = g_built.load();
    s.seconds = static_cast<float>(g_microseconds.load()) * 1e-6f;
    return s;
}

}  // namespace cramion::asset
