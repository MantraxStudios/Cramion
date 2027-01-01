#include "CramionCore/project/Pack.h"

#include "PackInternal.h"

#include <zstd.h>

#include <cstring>
#include <fstream>
#include <algorithm>
#include <thread>
#include <mutex>
#include <chrono>
#include <atomic>
#include <memory>
#include <cstdio>
#include <iterator>
#include <unordered_map>
#include <unordered_set>

namespace cramion::project {

namespace {

constexpr char kMagic[4] = {'C', 'R', 'P', 'K'};
constexpr std::uint32_t kVersion = 1;
constexpr std::size_t kHeaderSize = 4 + 4 + 4 + 8;
constexpr std::size_t kChunk = 1u << 20;
// Sumas (CRPX, 3.0): van detras del indice, asi que el paquete sigue siendo
// la version 1 y los lectores de antes no las ven.
constexpr char kSumsMagic[4] = {'C', 'R', 'P', 'X'};
constexpr std::uint32_t kSumsVersion = 1;
constexpr std::uint32_t kHashBlock = 1u << 20;  // una suma por cada MiB del original
// Carpeta descomprimida: el id del paquete y el manifiesto de sus archivos.
constexpr char kManifestMagic[4] = {'C', 'R', 'P', 'M'};
constexpr std::uint32_t kManifestVersion = 1;
constexpr const char* kIdFile = ".crpack_id";
constexpr const char* kManifestFile = ".crpack_manifest";

template <typename T>
void put(std::ostream& out, T value) {
    out.write(reinterpret_cast<const char*>(&value), sizeof(T));
}

template <typename T>
bool get(std::istream& in, T& value) {
    in.read(reinterpret_cast<char*>(&value), sizeof(T));
    return static_cast<bool>(in);
}

template <typename T>
void append(std::string& out, T value) {
    out.append(reinterpret_cast<const char*>(&value), sizeof(T));
}

void fail(std::string* error, const std::string& text) {
    if (error != nullptr) *error = text;
}

std::string utf8(const std::filesystem::path& path) {
    const std::u8string text = path.u8string();
    return std::string(text.begin(), text.end());
}

std::filesystem::path fromUtf8(const std::string& text) {
    return std::filesystem::path(std::u8string(text.begin(), text.end()));
}

struct CCtxDeleter {
    void operator()(ZSTD_CCtx* c) const { ZSTD_freeCCtx(c); }
};
struct DCtxDeleter {
    void operator()(ZSTD_DCtx* d) const { ZSTD_freeDCtx(d); }
};

// UTF-8 bien formado (sin secuencias cortadas, largas ni sustitutos): asi
// std::filesystem::path no lanza al convertir rutas que vienen de un paquete.
bool validUtf8(const std::string& text) {
    std::size_t i = 0;
    const std::size_t n = text.size();
    while (i < n) {
        const auto c = static_cast<unsigned char>(text[i]);
        std::size_t len = 0;
        std::uint32_t cp = 0;
        if (c < 0x80) { ++i; continue; }
        if ((c & 0xE0) == 0xC0) { len = 2; cp = c & 0x1F; }
        else if ((c & 0xF0) == 0xE0) { len = 3; cp = c & 0x0F; }
        else if ((c & 0xF8) == 0xF0) { len = 4; cp = c & 0x07; }
        else return false;
        if (i + len > n) return false;
        for (std::size_t k = 1; k < len; ++k) {
            const auto d = static_cast<unsigned char>(text[i + k]);
            if ((d & 0xC0) != 0x80) return false;
            cp = (cp << 6) | (d & 0x3F);
        }
        if ((len == 2 && cp < 0x80) || (len == 3 && cp < 0x800) || (len == 4 && (cp < 0x10000 || cp > 0x10FFFF)) ||
            (cp >= 0xD800 && cp <= 0xDFFF))
            return false;
        i += len;
    }
    return true;
}

// Ruta segura dentro del paquete: relativa y sin "..".
bool safeRelative(const std::string& path) {
    if (path.empty() || path.size() > 4096 || !validUtf8(path)) return false;
    // UTF-8 no valido (paquete danado): std::filesystem::path lanza
    // std::system_error al convertirlo (fuzzing, ROADMAP 3.6).
    std::filesystem::path p;
    try {
        p = fromUtf8(path);
    } catch (const std::exception&) {
        return false;
    }
    if (p.is_absolute() || p.has_root_name() || p.has_root_directory()) return false;
    for (const auto& part : p) {
        if (part == "..") return false;
    }
    return true;
}

// --- XXH64 (xxHash de 64 bits, el que usa zstd para su checksum) ---------------
// Lee los bytes en little-endian, como el resto del formato.

constexpr std::uint64_t kPrime1 = 11400714785074694791ull;
constexpr std::uint64_t kPrime2 = 14029467366897019727ull;
constexpr std::uint64_t kPrime3 = 1609587929392839161ull;
constexpr std::uint64_t kPrime4 = 9650029242287828579ull;
constexpr std::uint64_t kPrime5 = 2870177450012600261ull;

std::uint64_t rotl64(std::uint64_t x, int r) {
    return (x << r) | (x >> (64 - r));
}

std::uint64_t read64(const unsigned char* p) {
    std::uint64_t v = 0;
    std::memcpy(&v, p, 8);
    return v;
}

std::uint32_t read32(const unsigned char* p) {
    std::uint32_t v = 0;
    std::memcpy(&v, p, 4);
    return v;
}

std::uint64_t xxhRound(std::uint64_t acc, std::uint64_t input) {
    acc += input * kPrime2;
    acc = rotl64(acc, 31);
    return acc * kPrime1;
}

std::uint64_t xxhMerge(std::uint64_t acc, std::uint64_t value) {
    acc ^= xxhRound(0, value);
    return acc * kPrime1 + kPrime4;
}

// Los ultimos bytes (menos de 32) y la mezcla final.
std::uint64_t xxhFinish(std::uint64_t h, const unsigned char* p, std::size_t n) {
    while (n >= 8) {
        h ^= xxhRound(0, read64(p));
        h = rotl64(h, 27) * kPrime1 + kPrime4;
        p += 8;
        n -= 8;
    }
    if (n >= 4) {
        h ^= static_cast<std::uint64_t>(read32(p)) * kPrime1;
        h = rotl64(h, 23) * kPrime2 + kPrime3;
        p += 4;
        n -= 4;
    }
    while (n > 0) {
        h ^= static_cast<std::uint64_t>(*p) * kPrime5;
        h = rotl64(h, 11) * kPrime1;
        ++p;
        --n;
    }
    h ^= h >> 33;
    h *= kPrime2;
    h ^= h >> 29;
    h *= kPrime3;
    h ^= h >> 32;
    return h;
}

}  // namespace

void Xxh64::reset(std::uint64_t seed) {
    seed_ = seed;
    v_[0] = seed + kPrime1 + kPrime2;
    v_[1] = seed + kPrime2;
    v_[2] = seed;
    v_[3] = seed - kPrime1;
    total_ = 0;
    buffered_ = 0;
}

void Xxh64::update(const void* data, std::size_t size) {
    const auto* p = static_cast<const unsigned char*>(data);
    total_ += size;
    if (buffered_ + size < 32) {
        if (size > 0) std::memcpy(buffer_ + buffered_, p, size);
        buffered_ += size;
        return;
    }
    if (buffered_ > 0) {
        const std::size_t fill = 32 - buffered_;
        std::memcpy(buffer_ + buffered_, p, fill);
        for (int i = 0; i < 4; ++i) v_[i] = xxhRound(v_[i], read64(buffer_ + 8 * i));
        p += fill;
        size -= fill;
        buffered_ = 0;
    }
    while (size >= 32) {
        for (int i = 0; i < 4; ++i) v_[i] = xxhRound(v_[i], read64(p + 8 * i));
        p += 32;
        size -= 32;
    }
    if (size > 0) std::memcpy(buffer_, p, size);
    buffered_ = size;
}

std::uint64_t Xxh64::digest() const {
    std::uint64_t h = 0;
    if (total_ >= 32) {
        h = rotl64(v_[0], 1) + rotl64(v_[1], 7) + rotl64(v_[2], 12) + rotl64(v_[3], 18);
        for (int i = 0; i < 4; ++i) h = xxhMerge(h, v_[i]);
    } else {
        h = seed_ + kPrime5;
    }
    h += total_;
    return xxhFinish(h, buffer_, buffered_);
}

std::uint64_t xxh64(const void* data, std::size_t size, std::uint64_t seed) {
    Xxh64 h(seed);
    h.update(data, size);
    return h.digest();
}

namespace {

// Al escribir: la suma de cada bloque del original y la del archivo.
struct EntrySums {
    Xxh64 file;
    Xxh64 block;
    std::uint64_t in_block = 0;
    std::vector<std::uint64_t> blocks;

    void add(const char* data, std::size_t n) {
        file.update(data, n);
        while (n > 0) {
            const auto take = static_cast<std::size_t>(std::min<std::uint64_t>(n, kHashBlock - in_block));
            block.update(data, take);
            in_block += take;
            data += take;
            n -= take;
            if (in_block == kHashBlock) {
                blocks.push_back(block.digest());
                block.reset();
                in_block = 0;
            }
        }
    }

    void finish(PackEntry& entry) {
        if (in_block > 0) blocks.push_back(block.digest());
        entry.hash_block = kHashBlock;
        entry.hash = file.digest();
        entry.block_hashes = std::move(blocks);
    }
};

// Al descomprimir: la comprobacion de cada bloque (PackInternal.h, tambien
// la usa el paquete montado).
using detail::EntryCheck;

}  // namespace

bool writePack(const std::filesystem::path& file, const std::vector<PackInput>& inputs, int level,
               const PackProgress& progress, std::string* error) {
    std::filesystem::path temp = file;
    temp += ".tmp";
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    if (!out) {
        fail(error, "No se pudo crear " + utf8(file));
        return false;
    }
    out.write(kMagic, 4);
    put<std::uint32_t>(out, kVersion);
    put<std::uint32_t>(out, 0);  // archivos (al final)
    put<std::uint64_t>(out, 0);  // indice (al final)

    std::unique_ptr<ZSTD_CCtx, CCtxDeleter> cctx(ZSTD_createCCtx());
    ZSTD_CCtx_setParameter(cctx.get(), ZSTD_c_compressionLevel, level);
    ZSTD_CCtx_setParameter(cctx.get(), ZSTD_c_checksumFlag, 1);
    std::vector<char> in_buffer(kChunk);
    std::vector<char> out_buffer(ZSTD_CStreamOutSize());
    std::vector<PackEntry> entries;
    entries.reserve(inputs.size());
    std::uint64_t done = 0;
    bool ok = true;

    for (const PackInput& input : inputs) {
        if (!safeRelative(input.path)) {
            fail(error, "Ruta no valida en el paquete: " + input.path);
            ok = false;
            break;
        }
        if (progress && !progress(done, input.path)) {
            fail(error, "Cancelado");
            ok = false;
            break;
        }
        std::ifstream src(input.source, std::ios::binary);
        if (!src) {
            fail(error, "No se pudo leer " + utf8(input.source));
            ok = false;
            break;
        }
        PackEntry entry;
        entry.path = input.path;
        entry.offset = static_cast<std::uint64_t>(out.tellp());
        EntrySums sums;
        ZSTD_CCtx_reset(cctx.get(), ZSTD_reset_session_only);
        // Nivel por entrada (videos a 1); entre frames se puede cambiar.
        ZSTD_CCtx_setParameter(cctx.get(), ZSTD_c_compressionLevel, input.level > 0 ? input.level : level);
        const std::uint64_t source_size = std::filesystem::file_size(input.source, ec);
        if (!ec) ZSTD_CCtx_setPledgedSrcSize(cctx.get(), source_size);
        bool last = false;
        while (!last) {
            src.read(in_buffer.data(), static_cast<std::streamsize>(in_buffer.size()));
            const std::size_t n = static_cast<std::size_t>(src.gcount());
            last = n < in_buffer.size();
            entry.size += n;
            sums.add(in_buffer.data(), n);
            ZSTD_inBuffer zin{in_buffer.data(), n, 0};
            const ZSTD_EndDirective mode = last ? ZSTD_e_end : ZSTD_e_continue;
            bool finished = false;
            while (!finished) {
                ZSTD_outBuffer zout{out_buffer.data(), out_buffer.size(), 0};
                const std::size_t remaining = ZSTD_compressStream2(cctx.get(), &zout, &zin, mode);
                if (ZSTD_isError(remaining)) {
                    fail(error, std::string("zstd: ") + ZSTD_getErrorName(remaining));
                    return false;
                }
                out.write(out_buffer.data(), static_cast<std::streamsize>(zout.pos));
                finished = last ? remaining == 0 : zin.pos == zin.size;
            }
            done += n;
            if (!last && progress && !progress(done, input.path)) {
                fail(error, "Cancelado");
                ok = false;
                break;
            }
        }
        if (!ok) break;
        entry.compressed = static_cast<std::uint64_t>(out.tellp()) - entry.offset;
        sums.finish(entry);
        entries.push_back(std::move(entry));
        if (!out) {
            fail(error, "No se pudo escribir " + utf8(file) + " (disco lleno?)");
            ok = false;
            break;
        }
    }

    if (ok) {
        const std::uint64_t index = static_cast<std::uint64_t>(out.tellp());
        std::string table;
        for (const PackEntry& e : entries) {
            append<std::uint16_t>(table, static_cast<std::uint16_t>(e.path.size()));
            table += e.path;
            append<std::uint64_t>(table, e.offset);
            append<std::uint64_t>(table, e.compressed);
            append<std::uint64_t>(table, e.size);
        }
        // Sumas (CRPX) detras del indice; la ultima cubre el indice y la
        // propia extension.
        std::string sums(kSumsMagic, 4);
        append<std::uint32_t>(sums, kSumsVersion);
        append<std::uint32_t>(sums, kHashBlock);
        append<std::uint32_t>(sums, static_cast<std::uint32_t>(entries.size()));
        for (const PackEntry& e : entries) {
            append<std::uint64_t>(sums, e.hash);
            if (!e.block_hashes.empty())
                sums.append(reinterpret_cast<const char*>(e.block_hashes.data()),
                            e.block_hashes.size() * sizeof(std::uint64_t));
        }
        Xxh64 check;
        check.update(table.data(), table.size());
        check.update(sums.data(), sums.size());
        append<std::uint64_t>(sums, check.digest());
        out.write(table.data(), static_cast<std::streamsize>(table.size()));
        out.write(sums.data(), static_cast<std::streamsize>(sums.size()));
        out.seekp(8);
        put<std::uint32_t>(out, static_cast<std::uint32_t>(entries.size()));
        put<std::uint64_t>(out, index);
        out.close();
        ok = static_cast<bool>(out);
        if (!ok) fail(error, "No se pudo escribir " + utf8(file));
    }
    if (!ok) {
        out.close();
        std::filesystem::remove(temp, ec);
        return false;
    }
    std::filesystem::rename(temp, file, ec);
    if (ec) {
        std::filesystem::remove(file, ec);
        std::filesystem::rename(temp, file, ec);
    }
    if (ec) {
        fail(error, "No se pudo reemplazar " + utf8(file) + ": " + ec.message());
        return false;
    }
    if (progress) progress(done, {});
    return true;
}

bool readPackIndex(const std::filesystem::path& file, std::vector<PackEntry>& entries, std::string* error,
                   std::uint64_t base, std::uint64_t length) {
    entries.clear();
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        fail(error, "No se pudo abrir " + utf8(file));
        return false;
    }
    in.seekg(static_cast<std::streamoff>(base));
    char magic[4] = {};
    std::uint32_t version = 0;
    std::uint32_t count = 0;
    std::uint64_t index = 0;
    in.read(magic, 4);
    if (!in || std::memcmp(magic, kMagic, 4) != 0 || !get(in, version) || !get(in, count) || !get(in, index)) {
        fail(error, utf8(file) + " no es un paquete .crpack");
        return false;
    }
    if (version != kVersion) {
        fail(error, "Version de .crpack no soportada");
        return false;
    }
    std::error_code ec;
    std::uint64_t file_size = length;
    if (file_size == 0) {
        in.seekg(0, std::ios::end);
        const std::streamoff end = in.tellg();
        if (end < 0 || static_cast<std::uint64_t>(end) < base) ec = std::make_error_code(std::errc::io_error);
        else file_size = static_cast<std::uint64_t>(end) - base;
    }
    if (ec || index < kHeaderSize || index > file_size) {
        fail(error, "Paquete danado (indice)");
        return false;
    }
    // Cada entrada del indice ocupa al menos 26 bytes (u16 + 3 x u64): un
    // numero de archivos que no cabe en lo que queda es un paquete danado y
    // no se reserva memoria para el (fuzzing, ROADMAP 3.6).
    if (count > (file_size - index) / 26) {
        fail(error, "Paquete danado (indice incompleto)");
        return false;
    }
    in.seekg(static_cast<std::streamoff>(base + index));
    entries.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        std::uint16_t length = 0;
        PackEntry e;
        if (!get(in, length)) break;
        e.path.resize(length);
        in.read(e.path.data(), length);
        if (!get(in, e.offset) || !get(in, e.compressed) || !get(in, e.size)) break;
        if (e.offset < kHeaderSize || e.offset + e.compressed > index || !safeRelative(e.path)) {
            fail(error, "Paquete danado (" + e.path + ")");
            return false;
        }
        entries.push_back(std::move(e));
    }
    if (entries.size() != count) {
        fail(error, "Paquete danado (indice incompleto)");
        return false;
    }

    // Sumas (CRPX, 3.0) justo detras del indice. Sin ellas (paquetes de
    // antes, o una version de la extension que este lector no conoce) solo
    // queda el checksum de zstd de cada archivo.
    const std::streamoff index_end_pos = in.tellg();
    if (index_end_pos < 0 || static_cast<std::uint64_t>(index_end_pos) < base + index) return true;
    const std::uint64_t index_end = static_cast<std::uint64_t>(index_end_pos) - base;
    if (index_end > file_size || file_size - index_end < 16 + 8) return true;
    char sums_magic[4] = {};
    std::uint32_t sums_version = 0;
    std::uint32_t block = 0;
    std::uint32_t sums_count = 0;
    in.read(sums_magic, 4);
    if (!in || std::memcmp(sums_magic, kSumsMagic, 4) != 0 || !get(in, sums_version) || !get(in, block) ||
        !get(in, sums_count) || sums_version != kSumsVersion)
        return true;
    const auto damaged = [&] {
        fail(error, "Paquete danado (sumas)");
        entries.clear();
        return false;
    };
    if (block < 4096 || block > (1u << 30) || sums_count != count) return damaged();
    // La ultima suma cubre el indice (se vuelve a leer) y la extension.
    Xxh64 check;
    {
        std::vector<char> buffer(64u << 10);
        in.seekg(static_cast<std::streamoff>(base + index));
        for (std::uint64_t rest = index_end - index; rest > 0;) {
            const auto n = static_cast<std::size_t>(std::min<std::uint64_t>(rest, buffer.size()));
            in.read(buffer.data(), static_cast<std::streamsize>(n));
            if (!in) return damaged();
            check.update(buffer.data(), n);
            rest -= n;
        }
    }
    check.update(sums_magic, 4);
    check.update(&sums_version, 4);
    check.update(&block, 4);
    check.update(&sums_count, 4);
    in.seekg(static_cast<std::streamoff>(base + index_end + 16));
    std::uint64_t left = file_size - index_end - 16;
    for (PackEntry& e : entries) {
        std::uint64_t hash = 0;
        if (left < 16 || !get(in, hash)) return damaged();
        left -= 8;
        // Las sumas de bloque que dice el tamano tienen que caber en lo que
        // queda (sin reservar memoria de mas con un tamano enorme).
        const std::uint64_t blocks = e.size / block + (e.size % block != 0 ? 1 : 0);
        if (blocks > (left - 8) / 8) return damaged();
        check.update(&hash, 8);
        e.block_hashes.resize(static_cast<std::size_t>(blocks));
        if (blocks > 0) {
            in.read(reinterpret_cast<char*>(e.block_hashes.data()), static_cast<std::streamsize>(blocks * 8));
            if (!in) return damaged();
            check.update(e.block_hashes.data(), static_cast<std::size_t>(blocks * 8));
        }
        left -= blocks * 8;
        e.hash = hash;
        e.hash_block = block;
    }
    std::uint64_t expected = 0;
    if (left < 8 || !get(in, expected) || expected != check.digest()) return damaged();
    return true;
}

namespace {

// Un archivo del paquete a disco (cada hilo con su lector y su descompresor).
// `hash`: el XXH64 de lo escrito.
bool extractEntry(std::ifstream& in, ZSTD_DCtx* dctx, std::vector<char>& in_buffer, std::vector<char>& out_buffer,
                  const PackEntry& e, std::uint64_t base, const std::filesystem::path& folder,
                  std::atomic<std::uint64_t>& done, std::string& error, std::uint64_t& hash) {
    std::error_code ec;
    const std::filesystem::path target = folder / fromUtf8(e.path);
    std::filesystem::create_directories(target.parent_path(), ec);
    std::ofstream out(target, std::ios::binary | std::ios::trunc);
    if (!out) {
        error = "No se pudo escribir " + utf8(target);
        return false;
    }
    EntryCheck check(e);
    ZSTD_DCtx_reset(dctx, ZSTD_reset_session_only);
    in.clear();
    in.seekg(static_cast<std::streamoff>(base + e.offset));
    std::uint64_t left = e.compressed;
    std::uint64_t written = 0;
    std::size_t last_result = 1;
    while (left > 0) {
        const std::size_t n = static_cast<std::size_t>(std::min<std::uint64_t>(left, in_buffer.size()));
        in.read(in_buffer.data(), static_cast<std::streamsize>(n));
        if (!in) {
            error = "Paquete danado (" + e.path + ")";
            return false;
        }
        left -= n;
        ZSTD_inBuffer zin{in_buffer.data(), n, 0};
        while (zin.pos < zin.size) {
            ZSTD_outBuffer zout{out_buffer.data(), out_buffer.size(), 0};
            last_result = ZSTD_decompressStream(dctx, &zout, &zin);
            if (ZSTD_isError(last_result)) {
                error = "Paquete danado (" + e.path + "): " + ZSTD_getErrorName(last_result);
                return false;
            }
            out.write(out_buffer.data(), static_cast<std::streamsize>(zout.pos));
            written += zout.pos;
            done += zout.pos;
            // Mas de lo que dice el indice: danado (no se llena el disco).
            if (written > e.size) {
                error = "Paquete danado (" + e.path + ", tamano)";
                return false;
            }
            if (!check.add(out_buffer.data(), zout.pos, error)) return false;
        }
    }
    // Lo que quede en el descompresor (sin mas entrada).
    while (last_result != 0) {
        ZSTD_inBuffer zin{nullptr, 0, 0};
        ZSTD_outBuffer zout{out_buffer.data(), out_buffer.size(), 0};
        last_result = ZSTD_decompressStream(dctx, &zout, &zin);
        if (ZSTD_isError(last_result) || zout.pos == 0) {
            error = "Paquete danado (" + e.path + ", incompleto)";
            return false;
        }
        out.write(out_buffer.data(), static_cast<std::streamsize>(zout.pos));
        written += zout.pos;
        done += zout.pos;
        if (!check.add(out_buffer.data(), zout.pos, error)) return false;
    }
    if (written != e.size || !out) {
        error = "Paquete danado (" + e.path + ", tamano)";
        return false;
    }
    if (!check.finish(error)) return false;
    hash = check.hash();
    return true;
}

// Descomprime `entries` en `folder`, en paralelo (las ordena: los grandes
// primero, asi los hilos acaban a la vez). `hashes`: el XXH64 de cada una,
// en ese mismo orden.
bool extractEntries(const std::filesystem::path& file, const std::filesystem::path& folder,
                    std::vector<PackEntry>& entries, const PackProgress& progress, std::string* error,
                    std::uint64_t base, std::vector<std::uint64_t>& hashes) {
    std::sort(entries.begin(), entries.end(), [](const PackEntry& a, const PackEntry& b) { return a.size > b.size; });
    hashes.assign(entries.size(), 0);
    detail::PackWork work;
    const auto worker = [&] {
        std::ifstream in(file, std::ios::binary);
        std::unique_ptr<ZSTD_DCtx, DCtxDeleter> dctx(ZSTD_createDCtx());
        std::vector<char> in_buffer(ZSTD_DStreamInSize());
        std::vector<char> out_buffer(ZSTD_DStreamOutSize());
        if (!in || !dctx) {
            work.fail("No se pudo abrir " + utf8(file));
            return;
        }
        while (!work.stop) {
            const std::size_t i = work.next++;
            if (i >= entries.size()) break;
            std::string entry_error;
            if (!extractEntry(in, dctx.get(), in_buffer, out_buffer, entries[i], base, folder, work.done, entry_error,
                              hashes[i])) {
                work.fail(entry_error);
            }
        }
    };
    return work.run(entries.size(), worker, progress, error);
}

}  // namespace

void detail::PackWork::fail(const std::string& why) {
    const std::lock_guard lock(mutex_);
    if (error_.empty()) error_ = why;
    stop = true;
}

bool detail::PackWork::run(std::size_t jobs, const std::function<void()>& worker, const PackProgress& progress,
                           std::string* error) {
    const unsigned cores = std::max(1u, std::thread::hardware_concurrency());
    const std::size_t count = std::min<std::size_t>({cores, 8u, std::max<std::size_t>(jobs, 1)});
    const std::size_t helpers = progress ? count : count - 1;
    std::atomic<std::size_t> active{helpers};
    std::vector<std::thread> threads;
    for (std::size_t t = 0; t < helpers; ++t) {
        threads.emplace_back([&] {
            worker();
            --active;
        });
    }
    if (!progress) {
        worker();
    } else {
        // (Pantalla de carga: este hilo solo vigila.)
        while (true) {
            const bool finished = active.load() == 0;
            if (!progress(done.load(), {})) fail("Cancelado");
            if (finished) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
        }
    }
    for (std::thread& t : threads) t.join();
    if (!error_.empty()) {
        project::fail(error, error_);
        return false;
    }
    if (progress) progress(done.load(), {});
    return true;
}

bool readPackFile(const std::filesystem::path& file, const std::string& path, std::string& data,
                  std::string* error) {
    std::vector<PackEntry> entries;
    if (!readPackIndex(file, entries, error)) return false;
    const auto it = std::find_if(entries.begin(), entries.end(), [&](const PackEntry& e) { return e.path == path; });
    if (it == entries.end()) {
        fail(error, "El paquete no tiene " + path);
        return false;
    }
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        fail(error, "No se pudo abrir " + utf8(file));
        return false;
    }
    std::unique_ptr<ZSTD_DCtx, DCtxDeleter> dctx(ZSTD_createDCtx());
    std::vector<char> in_buffer(ZSTD_DStreamInSize());
    std::vector<char> out_buffer(ZSTD_DStreamOutSize());
    EntryCheck check(*it);
    std::string check_error;
    data.clear();
    // El tamano viene del indice (de fuera): se reserva como mucho 64 MiB y
    // se corta si lo descomprimido pasa de lo que dice (fuzzing, ROADMAP 3.6).
    data.reserve(static_cast<std::size_t>(std::min<std::uint64_t>(it->size, 64ull << 20)));
    in.seekg(static_cast<std::streamoff>(it->offset));
    std::uint64_t left = it->compressed;
    std::size_t last_result = 1;
    while (left > 0) {
        const std::size_t n = static_cast<std::size_t>(std::min<std::uint64_t>(left, in_buffer.size()));
        in.read(in_buffer.data(), static_cast<std::streamsize>(n));
        if (!in) {
            fail(error, "Paquete danado (" + path + ")");
            return false;
        }
        left -= n;
        ZSTD_inBuffer zin{in_buffer.data(), n, 0};
        while (zin.pos < zin.size) {
            ZSTD_outBuffer zout{out_buffer.data(), out_buffer.size(), 0};
            last_result = ZSTD_decompressStream(dctx.get(), &zout, &zin);
            if (ZSTD_isError(last_result)) {
                fail(error, "Paquete danado (" + path + "): " + ZSTD_getErrorName(last_result));
                return false;
            }
            data.append(out_buffer.data(), zout.pos);
            if (data.size() > it->size) {
                fail(error, "Paquete danado (" + path + ", tamano)");
                return false;
            }
            if (!check.add(out_buffer.data(), zout.pos, check_error)) {
                fail(error, check_error);
                return false;
            }
        }
    }
    if (data.size() != it->size) {
        fail(error, "Paquete danado (" + path + ", tamano)");
        return false;
    }
    if (!check.finish(check_error)) {
        fail(error, check_error);
        return false;
    }
    return true;
}

bool extractPack(const std::filesystem::path& file, const std::filesystem::path& folder,
                 const PackProgress& progress, std::string* error, std::uint64_t base, std::uint64_t length) {
    std::vector<PackEntry> entries;
    if (!readPackIndex(file, entries, error, base, length)) return false;
    std::vector<std::uint64_t> hashes;
    return extractEntries(file, folder, entries, progress, error, base, hashes);
}

std::string packId(const std::filesystem::path& file) {
    std::vector<PackEntry> entries;
    if (!readPackIndex(file, entries, nullptr)) return {};
    std::error_code ec;
    const std::uint64_t size = std::filesystem::file_size(file, ec);
    return detail::packIdOf(entries, size);
}

std::string detail::packIdOf(const std::vector<PackEntry>& entries, std::uint64_t size) {
    // FNV-1a de las rutas, tamanos y posiciones, mas el tamano del archivo.
    std::uint64_t hash = 1469598103934665603ull;
    const auto mix = [&](const void* data, std::size_t n) {
        const auto* bytes = static_cast<const unsigned char*>(data);
        for (std::size_t i = 0; i < n; ++i) {
            hash ^= bytes[i];
            hash *= 1099511628211ull;
        }
    };
    mix(&size, sizeof(size));
    for (const PackEntry& e : entries) {
        mix(e.path.data(), e.path.size());
        mix(&e.offset, sizeof(e.offset));
        mix(&e.compressed, sizeof(e.compressed));
        mix(&e.size, sizeof(e.size));
        // Con sumas, tambien el contenido (los paquetes de antes dan el mismo id que antes).
        if (e.hash_block != 0) mix(&e.hash, sizeof(e.hash));
    }
    char text[17];
    std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(hash));
    return text;
}

// --- Carpeta descomprimida: id + manifiesto (ROADMAP 3.5) ------------------------

namespace {

// (ruta, tamano, fecha de escritura con el reloj del sistema de archivos y
// XXH64; PackInternal.h: tambien la usa el paquete montado)
using ManifestFile = detail::ManifestFile;

struct DiskFile {
    std::uint64_t size = 0;
    std::int64_t time = 0;
};

// La ruta del paquete tal como la da scanFolder.
std::string diskKey(const std::string& path) {
    const std::u8string key = fromUtf8(path).lexically_normal().generic_u8string();
    return std::string(key.begin(), key.end());
}

// Tamano y fecha de cada archivo de la carpeta (ruta relativa con '/'). En
// Windows salen de la propia enumeracion del directorio, sin abrir ningun
// archivo: es lo barato de la comprobacion al arrancar.
std::unordered_map<std::string, DiskFile> scanFolder(const std::filesystem::path& folder) {
    std::unordered_map<std::string, DiskFile> files;
    std::error_code ec;
    for (std::filesystem::recursive_directory_iterator
             it(folder, std::filesystem::directory_options::skip_permission_denied, ec), end;
         !ec && it != end; it.increment(ec)) {
        try {
            std::error_code fe;
            if (!it->is_regular_file(fe) || fe) continue;
#if defined(_LIBCPP_VERSION) && !defined(_WIN32)
            // libc++ (Android): sin refresh, file_size y last_write_time hacen
            // un stat cada uno; con el, uno solo para los dos (esto corre en
            // cada arranque del juego).
            std::filesystem::directory_entry entry = *it;
            entry.refresh(fe);
            if (fe) continue;
#else
            // Windows (STL de MSVC): el tamano y la fecha ya vienen de la
            // enumeracion. libstdc++ (Linux) no los guarda: un stat por
            // llamada, con o sin refresh.
            const std::filesystem::directory_entry& entry = *it;
#endif
            DiskFile f;
            f.size = entry.file_size(fe);
            if (fe) continue;
            f.time = static_cast<std::int64_t>(entry.last_write_time(fe).time_since_epoch().count());
            if (fe) continue;
            const std::u8string key = it->path().lexically_relative(folder).generic_u8string();
            files[std::string(key.begin(), key.end())] = f;
        } catch (const std::exception&) {
            // Un nombre que no se puede pasar a UTF-8: no es de los del paquete.
        }
    }
    return files;
}

bool hashFile(const std::filesystem::path& path, std::vector<char>& buffer, std::uint64_t& hash) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    Xxh64 h;
    while (in) {
        in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        h.update(buffer.data(), static_cast<std::size_t>(in.gcount()));
    }
    if (in.bad()) return false;
    hash = h.digest();
    return true;
}

// "CRPM" u32 version u32 archivos, por archivo u16 largo + ruta, u64 tamano,
// i64 fecha, u64 XXH64; al final el XXH64 de todo lo anterior.
bool readManifest(const std::filesystem::path& folder, std::vector<ManifestFile>& files) {
    files.clear();
    const std::filesystem::path path = folder / kManifestFile;
    std::error_code ec;
    const std::uint64_t size = std::filesystem::file_size(path, ec);
    if (ec || size < 12 + 8 || size > (256ull << 20)) return false;
    std::ifstream in(path, std::ios::binary);
    std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (data.size() != size) return false;
    const std::size_t body = data.size() - 8;
    std::uint64_t sum = 0;
    std::memcpy(&sum, data.data() + body, 8);
    if (sum != xxh64(data.data(), body) || std::memcmp(data.data(), kManifestMagic, 4) != 0) return false;
    std::uint32_t version = 0;
    std::uint32_t count = 0;
    std::memcpy(&version, data.data() + 4, 4);
    std::memcpy(&count, data.data() + 8, 4);
    if (version != kManifestVersion || count > body / 26) return false;
    std::size_t pos = 12;
    files.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        std::uint16_t len = 0;
        if (body - pos < 2) return false;
        std::memcpy(&len, data.data() + pos, 2);
        pos += 2;
        if (body - pos < static_cast<std::size_t>(len) + 24) return false;
        ManifestFile f;
        f.path.assign(data.data() + pos, len);
        pos += len;
        std::memcpy(&f.size, data.data() + pos, 8);
        std::memcpy(&f.time, data.data() + pos + 8, 8);
        std::memcpy(&f.hash, data.data() + pos + 16, 8);
        pos += 24;
        if (!safeRelative(f.path)) return false;
        files.push_back(std::move(f));
    }
    return pos == body;
}

bool writeManifest(const std::filesystem::path& folder, const std::vector<ManifestFile>& files) {
    std::string data(kManifestMagic, 4);
    append<std::uint32_t>(data, kManifestVersion);
    append<std::uint32_t>(data, static_cast<std::uint32_t>(files.size()));
    for (const ManifestFile& f : files) {
        append<std::uint16_t>(data, static_cast<std::uint16_t>(f.path.size()));
        data += f.path;
        append<std::uint64_t>(data, f.size);
        append<std::int64_t>(data, f.time);
        append<std::uint64_t>(data, f.hash);
    }
    append<std::uint64_t>(data, xxh64(data.data(), data.size()));
    const std::filesystem::path target = folder / kManifestFile;
    std::filesystem::path temp = target;
    temp += ".tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        out.write(data.data(), static_cast<std::streamsize>(data.size()));
        out.close();
        if (!out) return false;
    }
    std::error_code ec;
    std::filesystem::rename(temp, target, ec);
    if (ec) {
        std::filesystem::remove(target, ec);
        std::filesystem::rename(temp, target, ec);
    }
    return !ec;
}

// Apunta en el manifiesto lo recien descomprimido, con el tamano y la fecha
// tal como los ve scanFolder (la misma fuente que la comprobacion al
// arrancar). Lo que no aparezca (dos rutas que solo cambian en mayusculas en
// un disco que no las distingue...) se queda fuera: no se comprueba.
void recordFiles(const std::filesystem::path& folder, const std::vector<PackEntry>& entries,
                 const std::vector<std::uint64_t>& hashes, std::vector<ManifestFile>& files) {
    const std::unordered_map<std::string, DiskFile> disk = scanFolder(folder);
    std::unordered_map<std::string, std::size_t> where;
    for (std::size_t i = 0; i < files.size(); ++i) where[files[i].path] = i;
    std::vector<bool> drop(files.size(), false);
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const PackEntry& e = entries[i];
        const auto found = disk.find(diskKey(e.path));
        const auto known = where.find(e.path);
        if (found == disk.end() || found->second.size != e.size) {
            if (known != where.end()) drop[known->second] = true;
            continue;
        }
        ManifestFile f{e.path, found->second.size, found->second.time, hashes[i]};
        if (known != where.end()) {
            files[known->second] = std::move(f);
            drop[known->second] = false;
        } else {
            where[f.path] = files.size();
            files.push_back(std::move(f));
            drop.push_back(false);
        }
    }
    std::size_t kept = 0;
    for (std::size_t i = 0; i < files.size(); ++i) {
        if (drop[i]) continue;
        if (kept != i) files[kept] = std::move(files[i]);
        ++kept;
    }
    files.resize(kept);
}

// De lo descomprimido de otra version del paquete, lo que este lleva igual: pasa de
// `entries` a `files`. El resto de la carpeta se borra (lo que cambia, lo que ya no esta y
// lo que escribio el juego). Devuelve los bytes que se quedan. Sin manifiesto de antes o
// sin sumas en el paquete no hay con que comparar: se borra todo.
std::uint64_t keepUnchanged(const std::filesystem::path& folder, std::vector<PackEntry>& entries,
                            std::vector<ManifestFile>& files) {
    std::error_code ec;
    std::vector<ManifestFile> before;
    if (!readManifest(folder, before) ||
        std::any_of(entries.begin(), entries.end(), [](const PackEntry& e) { return e.hash_block == 0; })) {
        std::filesystem::remove_all(folder, ec);
        return 0;
    }
    std::unordered_map<std::string, const ManifestFile*> known;
    for (const ManifestFile& f : before) known.emplace(f.path, &f);
    const std::unordered_map<std::string, DiskFile> disk = scanFolder(folder);
    std::unordered_set<std::string> stay{kManifestFile};  // (el de antes, hasta que se escriba el nuevo)
    std::vector<PackEntry> rest;
    std::uint64_t bytes = 0;
    for (PackEntry& e : entries) {
        const auto was = known.find(e.path);
        const auto now = disk.find(diskKey(e.path));
        const bool same = was != known.end() && now != disk.end() && was->second->size == e.size && was->second->hash == e.hash &&
                          now->second.size == e.size && now->second.time == was->second->time;
        if (!same || !stay.insert(now->first).second) {
            rest.push_back(std::move(e));
            continue;
        }
        files.push_back(*was->second);
        bytes += e.size;
    }
    entries = std::move(rest);
    for (const auto& [path, f] : disk) {
        if (!stay.contains(path)) std::filesystem::remove(folder / fromUtf8(path), ec);
    }
    // Y las carpetas que se quedan vacias: donde habia una puede ir ahora un archivo. El
    // recorrido da cada una antes que las de dentro; al reves, de dentro a fuera.
    std::vector<std::filesystem::path> folders;
    ec.clear();
    for (std::filesystem::recursive_directory_iterator
             it(folder, std::filesystem::directory_options::skip_permission_denied, ec), end;
         !ec && it != end; it.increment(ec)) {
        std::error_code fe;
        if (it->is_directory(fe)) folders.push_back(it->path());
    }
    for (auto it = folders.rbegin(); it != folders.rend(); ++it) std::filesystem::remove(*it, ec);  // (con algo dentro no se borra)
    return bytes;
}

}  // namespace

PackCheck packCheckFromText(const std::string& text) {
    if (text == "none" || text == "off" || text == "0") return PackCheck::None;
    if (text == "full" || text == "2") return PackCheck::Full;
    return PackCheck::Quick;
}

PackFolderCheck checkPackFolder(const std::filesystem::path& folder, const std::string& id, PackCheck check) {
    PackFolderCheck result;
    std::string current;
    std::ifstream(folder / kIdFile) >> current;
    if (id.empty() || current != id) {
        result.full = true;
        return result;
    }
    if (check == PackCheck::None) return result;
    std::vector<ManifestFile> files;
    if (!readManifest(folder, files)) {
        // Descomprimida por una version de antes (sin manifiesto) o danado.
        result.full = true;
        return result;
    }
    const std::unordered_map<std::string, DiskFile> disk = scanFolder(folder);
    std::vector<char> buffer;
    if (check == PackCheck::Full) buffer.resize(kChunk);
    for (const ManifestFile& f : files) {
        const auto it = disk.find(diskKey(f.path));
        bool changed = it == disk.end() || it->second.size != f.size || it->second.time != f.time;
        if (!changed && check == PackCheck::Full) {
            std::uint64_t hash = 0;
            changed = !hashFile(folder / fromUtf8(f.path), buffer, hash) || hash != f.hash;
        }
        if (changed) {
            result.repair.push_back(f.path);
            result.repair_bytes += f.size;
        }
    }
    return result;
}

bool extractPackFolder(const std::filesystem::path& file, const std::filesystem::path& folder, const std::string& id,
                       const PackProgress& progress, std::string* error, std::uint64_t base, std::uint64_t length,
                       PackUnpack* how) {
    std::vector<PackEntry> entries;
    if (!readPackIndex(file, entries, error, base, length)) return false;
    std::error_code ec;
    // Sin el id la carpeta no vale: si esto se corta a medias, la proxima vez se vuelve a
    // mirar (y lo que se saco ya no tiene la fecha del manifiesto: se saca otra vez).
    std::filesystem::remove(folder / kIdFile, ec);
    std::vector<ManifestFile> files;
    std::uint64_t ready = 0;  // bytes en su sitio
    if (how == nullptr || how->keep) {
        ready = keepUnchanged(folder, entries, files);
    } else {
        std::filesystem::remove_all(folder, ec);
    }
    std::filesystem::create_directories(folder, ec);
    PackProgress shifted;
    if (progress) shifted = [&](std::uint64_t done, const std::string& current) { return progress(ready + done, current); };
    // Lo primero, el proyecto y sus ajustes.
    const auto bulk = std::stable_partition(entries.begin(), entries.end(), [](const PackEntry& e) {
        return e.path.find('/') == std::string::npos || e.path.starts_with("ProjectSettings/");
    });
    std::vector<PackEntry> rest(std::make_move_iterator(bulk), std::make_move_iterator(entries.end()));
    entries.erase(bulk, entries.end());
    std::vector<std::uint64_t> hashes;
    if (!extractEntries(file, folder, entries, shifted, error, base, hashes)) return false;
    std::uint64_t unpacked = 0;
    for (const PackEntry& e : entries) unpacked += e.size;
    ready += unpacked;
    if (how != nullptr && how->settings_ready) how->settings_ready();
    std::vector<std::uint64_t> rest_hashes;
    if (!extractEntries(file, folder, rest, shifted, error, base, rest_hashes)) return false;
    for (const PackEntry& e : rest) unpacked += e.size;
    if (how != nullptr) how->unpacked = unpacked;
    entries.insert(entries.end(), std::make_move_iterator(rest.begin()), std::make_move_iterator(rest.end()));
    hashes.insert(hashes.end(), rest_hashes.begin(), rest_hashes.end());
    // Sin manifiesto (no se pudo escribir) la siguiente comprobacion la
    // descomprime entera otra vez, como si fuera otro paquete.
    recordFiles(folder, entries, hashes, files);
    writeManifest(folder, files);
    // El id, lo ultimo: marca la carpeta como completa.
    std::ofstream(folder / kIdFile, std::ios::binary | std::ios::trunc) << id;
    return true;
}

bool repairPackFolder(const std::filesystem::path& file, const std::filesystem::path& folder,
                      const std::vector<std::string>& paths, const PackProgress& progress, std::string* error,
                      std::uint64_t base, std::uint64_t length) {
    std::vector<ManifestFile> files;
    if (!readManifest(folder, files)) {
        fail(error, "La carpeta no tiene manifiesto: " + utf8(folder));
        return false;
    }
    std::vector<PackEntry> all;
    if (!readPackIndex(file, all, error, base, length)) return false;
    const std::unordered_set<std::string> wanted(paths.begin(), paths.end());
    std::vector<PackEntry> entries;
    for (PackEntry& e : all) {
        if (wanted.count(e.path) != 0) entries.push_back(std::move(e));
    }
    std::vector<std::uint64_t> hashes;
    if (!extractEntries(file, folder, entries, progress, error, base, hashes)) return false;
    recordFiles(folder, entries, hashes, files);
    writeManifest(folder, files);
    return true;
}

// --- Para PackMount.cpp (PackInternal.h) ---------------------------------------

std::string detail::utf8(const std::filesystem::path& path) { return project::utf8(path); }

std::filesystem::path detail::fromUtf8(const std::string& text) { return project::fromUtf8(text); }

bool detail::safeRelative(const std::string& path) { return project::safeRelative(path); }

bool detail::readFolderManifest(const std::filesystem::path& folder, std::vector<ManifestFile>& files) {
    return project::readManifest(folder, files);
}

bool detail::writeFolderManifest(const std::filesystem::path& folder, const std::vector<ManifestFile>& files) {
    return project::writeManifest(folder, files);
}

}  // namespace cramion::project
