#include "CramionFX/asset/LodCache.h"

#include "../core/CacheFolder.h"
#include "CramionFX/core/ContentHash.h"
#include "LodStore.h"

#include <meshoptimizer.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstring>
#include <type_traits>
#include <utility>
#include <vector>

namespace cramion::asset {
namespace {

// Subirlo al cambiar lo que sale de generateLods (MeshLod, RigidLod, BlockLod) o el
// formato de abajo: los archivos de antes dejan de valer. Lo vigila CramionMeshTests,
// que compara los niveles de un modelo fijo con los de esta version.
constexpr std::uint32_t kLodVersion = 1;
constexpr std::uint32_t kMagic = 0x444C5243;  // "CRLD"
constexpr const char* kExtension = ".crlods";
// Lo que pueden ocupar todos los de una carpeta: al pasarse, fuera los que llevan mas
// tiempo sin usarse.
constexpr std::uintmax_t kCacheLimit = 1ull << 30;
// Cada cuantos archivos nuevos se mira.
constexpr std::uint32_t kTrimEvery = 256;

static_assert(std::is_trivially_copyable_v<SkinnedVertex> && sizeof(SkinnedVertex) == 80);

core::CacheFolders& folders() {
    static core::CacheFolders f("CRAMION_LOD_CACHE");
    return f;
}

std::atomic<std::uint32_t> g_shipped{0};
std::atomic<std::uint32_t> g_cached{0};
std::atomic<std::uint32_t> g_built{0};
std::atomic<std::uint64_t> g_microseconds{0};

std::filesystem::path lodFile(const std::filesystem::path& folder, std::uint64_t key) {
    return core::cacheFileName(folder, key, kExtension);
}

// --- El archivo ---
//
// Cabecera, niveles, submallas y, comprimidos con los codificadores de meshoptimizer,
// los indices de todos los niveles y los vertices que anaden (con su color y su UV de
// lightmap si el modelo los lleva). Todo en little endian, como en memoria.

struct Header {
    std::uint32_t magic = kMagic;
    std::uint32_t version = kLodVersion;
    std::uint64_t geometry = 0;  // lodGeometryKey
    std::uint64_t key = 0;       // lodKey (0 en los del paquete)
    std::uint64_t content = 0;   // huella del archivo entero con este campo a 0
    std::uint64_t base_vertices = 0;
    std::uint64_t vertices = 0;  // los que se anaden
    std::uint64_t indices = 0;
    std::uint32_t levels = 0;
    std::uint32_t submeshes = 0;
    std::uint32_t colors = 0;    // 1: los anadidos llevan color
    std::uint32_t lightmap = 0;  // 1: y UV de lightmap
    std::uint64_t index_bytes = 0;
    std::uint64_t vertex_bytes = 0;
    std::uint64_t color_bytes = 0;
    std::uint64_t lightmap_bytes = 0;
};

struct LevelRecord {
    std::uint32_t submeshes = 0;
    float error = 0.0f;
};

struct SubMeshRecord {
    std::uint32_t first_index = 0;
    std::uint32_t index_count = 0;
    std::uint32_t material = 0;
    std::int32_t node = -1;
    core::Vec3 bounds_min{0.0f, 0.0f, 0.0f};
    core::Vec3 bounds_max{0.0f, 0.0f, 0.0f};
};

static_assert(sizeof(Header) == 104 && sizeof(LevelRecord) == 8 && sizeof(SubMeshRecord) == 40);

std::uint64_t contentOf(std::vector<std::uint8_t>& bytes) {
    std::uint64_t kept = 0;
    std::uint8_t* field = bytes.data() + offsetof(Header, content);
    std::memcpy(&kept, field, sizeof(kept));
    std::memset(field, 0, sizeof(kept));
    const std::uint64_t content = core::hashBytes(bytes.data(), bytes.size(), 0x10d5eedULL);
    std::memcpy(field, &kept, sizeof(kept));
    return content;
}

// Las listas que cambian con los vertices anadidos, desde `first`.
template <typename T>
std::vector<std::uint8_t> encodeVertices(const std::vector<T>& list, std::size_t first) {
    const std::size_t count = list.size() - first;
    std::vector<std::uint8_t> out;
    if (count == 0) return out;
    out.resize(meshopt_encodeVertexBufferBound(count, sizeof(T)));
    out.resize(meshopt_encodeVertexBuffer(out.data(), out.size(), list.data() + first, count, sizeof(T)));
    return out;
}

// El archivo entero. Vacio si algo no cabe en el formato.
std::vector<std::uint8_t> encodeLods(const ModelData& model, std::uint64_t geometry, std::uint64_t key) {
    const std::size_t base = model.lod0VertexCount();
    Header header;
    header.geometry = geometry;
    header.key = key;
    header.base_vertices = base;
    header.vertices = model.vertices.size() - base;
    header.indices = model.lod_indices.size();
    header.levels = static_cast<std::uint32_t>(model.lods.size());
    header.colors = model.vertex_colors.size() == model.vertices.size() ? 1 : 0;
    header.lightmap = model.lightmap_uvs.size() == model.vertices.size() ? 1 : 0;
    std::vector<LevelRecord> levels;
    std::vector<SubMeshRecord> submeshes;
    for (const MeshLod& lod : model.lods) {
        levels.push_back(LevelRecord{static_cast<std::uint32_t>(lod.submeshes.size()), lod.error});
        for (const SubMesh& s : lod.submeshes) {
            submeshes.push_back(SubMeshRecord{s.first_index, s.index_count, s.material, s.node, s.bounds_min, s.bounds_max});
        }
    }
    header.submeshes = static_cast<std::uint32_t>(submeshes.size());

    std::vector<std::uint8_t> indices;
    if (header.indices > 0) {
        if (header.indices % 3 != 0) return {};
        const std::vector<std::uint32_t>& list = model.lod_indices.get();
        indices.resize(meshopt_encodeIndexBufferBound(list.size(), model.vertices.size()));
        indices.resize(meshopt_encodeIndexBuffer(indices.data(), indices.size(), list.data(), list.size()));
        if (indices.empty()) return {};
    }
    const std::vector<std::uint8_t> vertices = encodeVertices(model.vertices.get(), base);
    const std::vector<std::uint8_t> colors =
        header.colors != 0 ? encodeVertices(model.vertex_colors.get(), base) : std::vector<std::uint8_t>{};
    const std::vector<std::uint8_t> lightmap =
        header.lightmap != 0 ? encodeVertices(model.lightmap_uvs, base) : std::vector<std::uint8_t>{};
    header.index_bytes = indices.size();
    header.vertex_bytes = vertices.size();
    header.color_bytes = colors.size();
    header.lightmap_bytes = lightmap.size();

    std::vector<std::uint8_t> out;
    out.reserve(sizeof(Header) + levels.size() * sizeof(LevelRecord) + submeshes.size() * sizeof(SubMeshRecord) +
                indices.size() + vertices.size() + colors.size() + lightmap.size());
    const auto put = [&](const void* data, std::size_t bytes) {
        const auto* from = static_cast<const std::uint8_t*>(data);
        out.insert(out.end(), from, from + bytes);
    };
    put(&header, sizeof(header));
    put(levels.data(), levels.size() * sizeof(LevelRecord));
    put(submeshes.data(), submeshes.size() * sizeof(SubMeshRecord));
    put(indices.data(), indices.size());
    put(vertices.data(), vertices.size());
    put(colors.data(), colors.size());
    put(lightmap.data(), lightmap.size());
    const std::uint64_t content = contentOf(out);
    std::memcpy(out.data() + offsetof(Header, content), &content, sizeof(content));
    return out;
}

// `key` = 0: vale cualquiera (los del paquete).
bool readLods(const std::filesystem::path& file, std::uint64_t geometry, std::uint64_t key, ModelData& model) {
    std::vector<std::uint8_t> bytes;
    if (!core::readCacheFile(file, sizeof(Header), bytes)) return false;
    Header h;
    std::memcpy(&h, bytes.data(), sizeof(h));
    if (h.magic != kMagic || h.version != kLodVersion || h.geometry != geometry || (key != 0 && h.key != key)) return false;
    if (contentOf(bytes) != h.content) return false;  // a medias o danado
    // (desde aqui, lo que se escribio: lo que se mira es que sea para este modelo)
    const std::size_t base = model.vertices.size();
    const bool colors = model.vertex_colors.size() == base;
    const bool lightmap = model.lightmap_uvs.size() == base;
    if (h.base_vertices != base || (h.colors != 0) != colors || (h.lightmap != 0) != lightmap) return false;
    const std::uint64_t expected = sizeof(Header) + std::uint64_t{h.levels} * sizeof(LevelRecord) +
                                   std::uint64_t{h.submeshes} * sizeof(SubMeshRecord) + h.index_bytes + h.vertex_bytes +
                                   h.color_bytes + h.lightmap_bytes;
    if (expected != bytes.size()) return false;

    const std::uint8_t* at = bytes.data() + sizeof(Header);
    std::vector<LevelRecord> levels(h.levels);
    std::memcpy(levels.data(), at, levels.size() * sizeof(LevelRecord));
    at += levels.size() * sizeof(LevelRecord);
    std::vector<SubMeshRecord> submeshes(h.submeshes);
    std::memcpy(submeshes.data(), at, submeshes.size() * sizeof(SubMeshRecord));
    at += submeshes.size() * sizeof(SubMeshRecord);

    std::vector<MeshLod> lods;
    std::size_t next = 0;
    for (const LevelRecord& level : levels) {
        if (level.submeshes > submeshes.size() - next) return false;
        MeshLod lod{};
        lod.error = level.error;
        for (std::uint32_t i = 0; i < level.submeshes; ++i) {
            const SubMeshRecord& s = submeshes[next++];
            if (s.first_index > h.indices || s.index_count > h.indices - s.first_index) return false;
            SubMesh submesh{};
            submesh.first_index = s.first_index;
            submesh.index_count = s.index_count;
            submesh.material = s.material;
            submesh.node = s.node;
            submesh.bounds_min = s.bounds_min;
            submesh.bounds_max = s.bounds_max;
            lod.submeshes.push_back(submesh);
        }
        lods.push_back(std::move(lod));
    }

    std::vector<std::uint32_t> indices(static_cast<std::size_t>(h.indices));
    if (!indices.empty() && meshopt_decodeIndexBuffer(indices.data(), indices.size(), sizeof(std::uint32_t), at,
                                                      static_cast<std::size_t>(h.index_bytes)) != 0) {
        return false;
    }
    at += h.index_bytes;
    const std::uint64_t total = base + h.vertices;
    for (const std::uint32_t i : indices) {
        if (i >= total) return false;
    }
    // Los vertices anadidos, aparte hasta saber que estan todos bien.
    const auto count = static_cast<std::size_t>(h.vertices);
    std::vector<SkinnedVertex> added(count);
    std::vector<std::uint32_t> added_colors(colors ? count : 0);
    std::vector<core::Vec2> added_lightmap(lightmap ? count : 0);
    const auto decode = [&](auto& list, std::uint64_t size) {
        const bool ok = list.empty() || meshopt_decodeVertexBuffer(list.data(), list.size(), sizeof(list[0]), at,
                                                                   static_cast<std::size_t>(size)) == 0;
        at += size;
        return ok;
    };
    if (!decode(added, h.vertex_bytes) || !decode(added_colors, h.color_bytes) || !decode(added_lightmap, h.lightmap_bytes)) {
        return false;
    }

    if (count > 0) {
        model.lod0_vertices = static_cast<std::uint32_t>(base);
        std::vector<SkinnedVertex>& vertices = model.vertices.mut();
        vertices.insert(vertices.end(), added.begin(), added.end());
        if (colors) {
            std::vector<std::uint32_t>& list = model.vertex_colors.mut();
            list.insert(list.end(), added_colors.begin(), added_colors.end());
        }
        if (lightmap) model.lightmap_uvs.insert(model.lightmap_uvs.end(), added_lightmap.begin(), added_lightmap.end());
    }
    model.lod_indices = std::move(indices);
    model.lods = std::move(lods);
    return true;
}

}  // namespace

void setLodCacheFolder(const std::filesystem::path& folder) {
    restartLodQueue();  // (lo que esperaba era para la de antes)
    folders().setOwn(folder);
}

void setShippedLodFolder(const std::filesystem::path& folder) { folders().setShipped(folder); }

LodCacheStats lodCacheStats() {
    LodCacheStats s;
    s.shipped = g_shipped.load();
    s.cached = g_cached.load();
    s.built = g_built.load();
    s.later = lodsLeftForLater();
    s.seconds = static_cast<float>(g_microseconds.load()) * 1e-6f;
    return s;
}

std::uint32_t lodCacheVersion() { return kLodVersion; }

ShippedLods shipLods(const ModelData& model, const std::filesystem::path& folder) {
    ShippedLods out;
    if (!model.automatic_detail || !lodsWorthStoring(model)) return out;
    const std::uint64_t geometry = lodGeometryKey(model, lodModes());
    const std::vector<std::uint8_t> bytes = encodeLods(model, geometry, 0);
    if (bytes.empty()) return out;
    out.file = lodFile(folder, geometry);
    if (!core::writeCacheFile(out.file, bytes)) return ShippedLods{};
    std::memcpy(&out.content, bytes.data() + offsetof(Header, content), sizeof(out.content));
    out.key = geometry;
    return out;
}

bool lodCacheActive() { return !folders().own().empty() || !folders().shipped().empty(); }

std::uint64_t lodGeometryKey(const ModelData& model, std::uint64_t modes) {
    const std::size_t count = model.lod0VertexCount();
    const std::size_t total = model.vertices.size();
    const bool colors = model.vertex_colors.size() == total;
    const bool lightmap = model.lightmap_uvs.size() == total;
    const std::uint64_t start[] = {kLodVersion, modes, count, model.indices.size(), colors ? 1u : 0u, lightmap ? 1u : 0u};
    std::uint64_t key = core::hashBytes(start, sizeof(start), 0x10d5u);
    key = core::hashBytes(model.vertices.get().data(), count * sizeof(SkinnedVertex), key);
    key = core::hashBytes(model.indices.get().data(), model.indices.size() * sizeof(std::uint32_t), key);
    if (colors) key = core::hashBytes(model.vertex_colors.get().data(), count * sizeof(std::uint32_t), key);
    if (lightmap) key = core::hashBytes(model.lightmap_uvs.data(), count * sizeof(core::Vec2), key);
    for (const SubMesh& submesh : model.submeshes) {
        const std::uint32_t range[3] = {submesh.first_index, submesh.index_count, submesh.material};
        key = core::hashBytes(range, sizeof(range), key);
    }
    for (const MaterialData& material : model.materials) {
        const std::uint8_t transparent = material.transparent ? 1 : 0;
        key = core::hashBytes(&transparent, 1, key);
    }
    if (model.bones.size() > 1) {
        for (const Bone& bone : model.bones) key = core::hashBytes(&bone.offset, sizeof(bone.offset), key);
    }
    return key != 0 ? key : 1;
}

std::uint64_t lodKey(std::uint64_t geometry, const std::vector<std::uint8_t>& cutout) {
    const std::uint64_t key = core::hashBytes(cutout.data(), cutout.size(), geometry);
    return key != 0 ? key : 1;
}

bool readShippedLods(ModelData& model, std::uint64_t geometry) {
    const std::filesystem::path folder = folders().shipped();
    if (folder.empty() || !readLods(lodFile(folder, geometry), geometry, 0, model)) return false;
    ++g_shipped;
    return true;
}

bool readCachedLods(ModelData& model, std::uint64_t geometry, std::uint64_t key) {
    const std::filesystem::path folder = folders().own();
    if (folder.empty()) return false;
    const std::filesystem::path file = lodFile(folder, key);
    if (!readLods(file, geometry, key, model)) return false;
    ++g_cached;
    core::touchCacheFile(file);
    return true;
}

void storeLods(const ModelData& model, std::uint64_t geometry, std::uint64_t key, float seconds) {
    ++g_built;
    g_microseconds += static_cast<std::uint64_t>(std::max(seconds, 0.0f) * 1e6f);
    const std::filesystem::path folder = folders().own();
    if (folder.empty()) return;
    const std::vector<std::uint8_t> bytes = encodeLods(model, geometry, key);
    if (bytes.empty()) return;
    const std::filesystem::path file = lodFile(folder, key);
    if (!core::writeCacheFile(file, bytes)) return;
    static std::atomic<std::uint32_t> written{0};
    if (written++ % kTrimEvery == 0) core::trimCacheFolder(folder, kExtension, kCacheLimit, file);
}

}  // namespace cramion::asset
