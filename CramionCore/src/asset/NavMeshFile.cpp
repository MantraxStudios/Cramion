// <escena>.crnav (navigation/NavMeshFile.h). Aqui (CramionAssets) y no junto
// a la navegacion porque necesita zstd.

#include "CramionCore/navigation/NavMeshFile.h"
#include <CramionFX/core/Vfs.h>

#include <zstd.h>

#include <algorithm>
#include <cstring>
#include <fstream>

namespace cramion::navigation {

namespace {

constexpr char kMagic[4] = {'C', 'R', 'N', 'V'};
constexpr std::uint32_t kTileZstd = 1u << 0;
constexpr std::size_t kHeaderBytes = 64;
constexpr int kLevel = 9;
// Topes de cordura al leer (un archivo roto no reserva gigas).
constexpr std::uint64_t kMaxIndex = 1ull << 28;
constexpr std::uint64_t kMaxData = 1ull << 33;
constexpr std::uint32_t kMaxLayers = 64;
constexpr std::uint32_t kMaxTiles = 1u << 22;
constexpr std::uint32_t kMaxTileBytes = 1u << 28;

std::uint64_t fnv(const std::uint8_t* data, std::size_t size) {
    std::uint64_t hash = 1469598103934665603ull;
    for (std::size_t i = 0; i < size; ++i) {
        hash ^= data[i];
        hash *= 1099511628211ull;
    }
    return hash;
}

struct Bytes {
    std::vector<std::uint8_t> data;
    void raw(const void* p, std::size_t n) {
        const auto* b = static_cast<const std::uint8_t*>(p);
        data.insert(data.end(), b, b + n);
    }
    // Little endian explicito (el mismo archivo en Windows, Linux y Android).
    void u16(std::uint16_t v) {
        for (int i = 0; i < 2; ++i) data.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
    }
    void u32(std::uint32_t v) {
        for (int i = 0; i < 4; ++i) data.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
    }
    void u64(std::uint64_t v) {
        for (int i = 0; i < 8; ++i) data.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
    }
    void f32(float f) {
        std::uint32_t v = 0;
        std::memcpy(&v, &f, sizeof(v));
        u32(v);
    }
    void text16(const std::string& s) {
        const std::size_t n = std::min<std::size_t>(s.size(), 0xFFFF);
        u16(static_cast<std::uint16_t>(n));
        raw(s.data(), n);
    }
    void text32(const std::string& s) {
        u32(static_cast<std::uint32_t>(s.size()));
        raw(s.data(), s.size());
    }
};

struct Cursor {
    const std::uint8_t* p = nullptr;
    std::size_t left = 0;
    bool ok = true;
    bool take(void* out, std::size_t n) {
        if (!ok || n > left) {
            ok = false;
            return false;
        }
        if (n > 0) std::memcpy(out, p, n);
        p += n;
        left -= n;
        return true;
    }
    std::uint16_t u16() {
        std::uint8_t b[2]{};
        take(b, 2);
        return static_cast<std::uint16_t>(b[0] | (b[1] << 8));
    }
    std::uint32_t u32() {
        std::uint8_t b[4]{};
        take(b, 4);
        std::uint32_t v = 0;
        for (int i = 3; i >= 0; --i) v = (v << 8) | b[i];
        return v;
    }
    std::uint64_t u64() {
        std::uint8_t b[8]{};
        take(b, 8);
        std::uint64_t v = 0;
        for (int i = 7; i >= 0; --i) v = (v << 8) | b[i];
        return v;
    }
    float f32() {
        const std::uint32_t v = u32();
        float f = 0.0f;
        std::memcpy(&f, &v, sizeof(f));
        return f;
    }
    std::string text(std::size_t n) {
        if (!ok || n > left) {
            ok = false;
            return {};
        }
        std::string s(reinterpret_cast<const char*>(p), n);
        p += n;
        left -= n;
        return s;
    }
};

// La ruta en UTF-8 (para los mensajes; string() usaria la pagina de codigos).
std::string pathText(const std::filesystem::path& p) {
    const std::u8string text = p.u8string();
    return std::string(text.begin(), text.end());
}

void setError(std::string* error, const std::string& text) {
    if (error != nullptr) *error = text;
}

// Lo que se escribe de una baldosa: comprimida si gana algo.
struct PackedTile {
    std::vector<std::uint8_t> owned;
    const std::uint8_t* bytes = nullptr;
    std::size_t size = 0;
    std::uint32_t flags = 0;
};

PackedTile pack(const NavBakeTile& t) {
    PackedTile out;
    if (t.data.empty()) {
        out.bytes = t.packed.data();
        out.size = t.packed.size();
        out.flags = t.packed_zstd ? kTileZstd : 0;
        return out;
    }
    out.owned.resize(ZSTD_compressBound(t.data.size()));
    const std::size_t size = ZSTD_compress(out.owned.data(), out.owned.size(), t.data.data(), t.data.size(), kLevel);
    if (!ZSTD_isError(size) && size < t.data.size()) {
        out.owned.resize(size);
        out.bytes = out.owned.data();
        out.size = size;
        out.flags = kTileZstd;
    } else {
        out.owned.clear();
        out.bytes = t.data.data();
        out.size = t.data.size();
    }
    return out;
}

}  // namespace

bool writeNavMeshFile(const std::filesystem::path& file, const NavBakeData& data, std::string* error,
                      std::size_t* bytes_written) {
    // Las baldosas primero (el indice apunta a ellas).
    std::vector<PackedTile> packed;
    packed.reserve(data.tiles.size());
    std::uint64_t data_bytes = 0;
    for (const NavBakeTile& t : data.tiles) {
        packed.push_back(pack(t));
        data_bytes += packed.back().size;
    }

    Bytes index;
    index.text32(data.info);
    index.u32(static_cast<std::uint32_t>(data.layers.size()));
    for (const NavBakeLayer& l : data.layers) {
        index.text16(l.name);
        index.u64(l.key);
        index.u64(l.geometry);
        index.f32(l.radius);
        index.f32(l.height);
        index.f32(l.max_step_height);
        index.f32(l.max_slope);
    }
    index.u32(static_cast<std::uint32_t>(data.tiles.size()));
    std::uint64_t offset = 0;
    for (std::size_t i = 0; i < data.tiles.size(); ++i) {
        const NavBakeTile& t = data.tiles[i];
        const PackedTile& p = packed[i];
        const std::uint32_t raw = t.data.empty() ? t.raw_size : static_cast<std::uint32_t>(t.data.size());
        index.u32(t.layer);
        index.u32(static_cast<std::uint32_t>(t.x));
        index.u32(static_cast<std::uint32_t>(t.z));
        index.u64(t.hash);
        index.u32(p.flags);
        index.u32(raw);
        index.u32(static_cast<std::uint32_t>(p.size));
        index.u64(offset);
        index.u64(fnv(p.bytes, p.size));
        offset += p.size;
    }
    std::vector<std::uint8_t> index_packed(ZSTD_compressBound(index.data.size()));
    const std::size_t index_size =
        ZSTD_compress(index_packed.data(), index_packed.size(), index.data.data(), index.data.size(), kLevel);
    if (ZSTD_isError(index_size)) {
        setError(error, "no se pudo comprimir el indice del .crnav");
        return false;
    }
    index_packed.resize(index_size);

    Bytes header;
    header.raw(kMagic, 4);
    header.u32(kNavMeshFileVersion);
    header.u32(0);
    header.u32(0);
    header.u64(data.inputs_hash);
    header.u64(index.data.size());
    header.u64(index_packed.size());
    header.u64(fnv(index_packed.data(), index_packed.size()));
    header.u64(data_bytes);
    header.u64(0);

    std::error_code ec;
    if (!file.parent_path().empty()) std::filesystem::create_directories(file.parent_path(), ec);
    std::filesystem::path temporary = file;
    temporary += ".tmp";
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        if (!out) {
            setError(error, "no se pudo escribir " + pathText(temporary));
            return false;
        }
        out.write(reinterpret_cast<const char*>(header.data.data()), static_cast<std::streamsize>(header.data.size()));
        out.write(reinterpret_cast<const char*>(index_packed.data()), static_cast<std::streamsize>(index_packed.size()));
        for (const PackedTile& p : packed) {
            if (p.size > 0) out.write(reinterpret_cast<const char*>(p.bytes), static_cast<std::streamsize>(p.size));
        }
        if (!out) {
            setError(error, "no se pudo escribir " + pathText(temporary) + " (disco lleno?)");
            out.close();
            std::filesystem::remove(temporary, ec);
            return false;
        }
    }
    std::filesystem::rename(temporary, file, ec);
    if (ec) {
        // Windows: renombrar encima de un archivo abierto falla; se intenta borrando antes.
        std::filesystem::remove(file, ec);
        std::filesystem::rename(temporary, file, ec);
        if (ec) {
            setError(error, "no se pudo guardar " + pathText(file) + ": " + ec.message());
            std::filesystem::remove(temporary, ec);
            return false;
        }
    }
    if (bytes_written != nullptr) {
        *bytes_written = header.data.size() + index_packed.size() + static_cast<std::size_t>(data_bytes);
    }
    return true;
}

bool readNavMeshFile(const std::filesystem::path& file, NavBakeData& data, std::string* error) {
    data = NavBakeData{};
    vfs::ifstream in(file, std::ios::binary);
    if (!in) {
        setError(error, "no existe " + pathText(file));
        return false;
    }
    std::uint8_t head[kHeaderBytes]{};
    in.read(reinterpret_cast<char*>(head), kHeaderBytes);
    if (!in || std::memcmp(head, kMagic, 4) != 0) {
        setError(error, "no es un .crnav: " + pathText(file));
        return false;
    }
    Cursor h{head + 4, kHeaderBytes - 4};
    const std::uint32_t version = h.u32();
    h.u32();  // flags
    h.u32();
    const std::uint64_t inputs_hash = h.u64();
    const std::uint64_t index_raw = h.u64();
    const std::uint64_t index_stored = h.u64();
    const std::uint64_t index_hash = h.u64();
    const std::uint64_t data_bytes = h.u64();
    if (version == 0 || version > kNavMeshFileVersion) {
        setError(error, "el .crnav es de una version mas nueva (" + std::to_string(version) + ")");
        return false;
    }
    if (index_raw > kMaxIndex || index_stored > kMaxIndex || data_bytes > kMaxData) {
        setError(error, ".crnav roto (tamanos imposibles)");
        return false;
    }
    std::vector<std::uint8_t> stored(static_cast<std::size_t>(index_stored));
    if (!stored.empty()) in.read(reinterpret_cast<char*>(stored.data()), static_cast<std::streamsize>(stored.size()));
    if (!in || fnv(stored.data(), stored.size()) != index_hash) {
        setError(error, ".crnav incompleto o roto (no cuadra la huella del indice)");
        return false;
    }
    std::vector<std::uint8_t> raw(static_cast<std::size_t>(index_raw));
    const std::size_t got = ZSTD_decompress(raw.data(), raw.size(), stored.data(), stored.size());
    if (ZSTD_isError(got) || got != raw.size()) {
        setError(error, ".crnav roto (no se pudo descomprimir el indice)");
        return false;
    }
    std::vector<std::uint8_t> blob(static_cast<std::size_t>(data_bytes));
    if (!blob.empty()) in.read(reinterpret_cast<char*>(blob.data()), static_cast<std::streamsize>(blob.size()));
    if (!in) {
        setError(error, ".crnav incompleto (faltan datos)");
        return false;
    }

    Cursor c{raw.data(), raw.size()};
    NavBakeData out;
    out.inputs_hash = inputs_hash;
    out.info = c.text(c.u32());
    const std::uint32_t layers = c.u32();
    if (!c.ok || layers > kMaxLayers) {
        setError(error, ".crnav roto (tipos de agente)");
        return false;
    }
    for (std::uint32_t i = 0; i < layers && c.ok; ++i) {
        NavBakeLayer l;
        l.name = c.text(c.u16());
        l.key = c.u64();
        l.geometry = c.u64();
        l.radius = c.f32();
        l.height = c.f32();
        l.max_step_height = c.f32();
        l.max_slope = c.f32();
        out.layers.push_back(std::move(l));
    }
    const std::uint32_t tiles = c.u32();
    if (!c.ok || tiles > kMaxTiles) {
        setError(error, ".crnav roto (baldosas)");
        return false;
    }
    out.tiles.reserve(tiles);
    for (std::uint32_t i = 0; i < tiles && c.ok; ++i) {
        NavBakeTile t;
        t.layer = c.u32();
        t.x = static_cast<std::int32_t>(c.u32());
        t.z = static_cast<std::int32_t>(c.u32());
        t.hash = c.u64();
        const std::uint32_t flags = c.u32();
        t.raw_size = c.u32();
        const std::uint32_t size = c.u32();
        const std::uint64_t offset = c.u64();
        t.packed_hash = c.u64();
        if (!c.ok || t.layer >= out.layers.size() || t.raw_size > kMaxTileBytes || offset > blob.size() ||
            size > blob.size() - offset) {
            c.ok = false;
            break;
        }
        t.packed_zstd = (flags & kTileZstd) != 0;
        t.packed.assign(blob.begin() + static_cast<std::ptrdiff_t>(offset),
                        blob.begin() + static_cast<std::ptrdiff_t>(offset + size));
        out.tiles.push_back(std::move(t));
    }
    if (!c.ok) {
        setError(error, ".crnav roto (indice cortado)");
        return false;
    }
    data = std::move(out);
    return true;
}

bool navTileData(const NavBakeTile& tile, std::vector<std::uint8_t>& out) {
    out.clear();
    if (!tile.data.empty()) {
        out = tile.data;
        return true;
    }
    if (tile.raw_size == 0) return tile.packed.empty();
    if (fnv(tile.packed.data(), tile.packed.size()) != tile.packed_hash) return false;
    if (!tile.packed_zstd) {
        if (tile.packed.size() != tile.raw_size) return false;
        out = tile.packed;
        return true;
    }
    out.resize(tile.raw_size);
    const std::size_t got = ZSTD_decompress(out.data(), out.size(), tile.packed.data(), tile.packed.size());
    if (ZSTD_isError(got) || got != out.size()) {
        out.clear();
        return false;
    }
    return true;
}

}  // namespace cramion::navigation
