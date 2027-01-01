#include "CramionCore/project/PackMount.h"

#include "PackInternal.h"

#include "CramionCore/cvar/CVar.h"

#include <nlohmann/json.hpp>
#include <zstd.h>

#if defined(_WIN32)
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string_view>
#include <thread>
#include <unordered_set>

namespace cramion::project {

namespace {

// El modo del juego exportado (3.1). "directo": los assets se leen del
// .crpack sin descomprimirlo; "extraer": como hasta la 3.0, todo a disco al
// primer arranque. Se guarda en ProjectSettings/CVars.json y viaja dentro del
// paquete (el juego la lee de alli antes de montar nada).
cvar::CVar<std::string> g_pack_mode("pack.Mode", "directo",
                                    "Juego exportado: directo (lee los assets del .crpack sin descomprimirlo) o "
                                    "extraer (lo descomprime todo al primer arranque, como hasta la 3.0)",
                                    cvar::Saved | cvar::RequiresRestart);

constexpr const char* kDirectFile = ".crpack_direct";
constexpr const char* kIdFile = ".crpack_id";
constexpr std::size_t kStreamInput = 256u << 10;      // lo que se lee del paquete de una vez al ir por trozos
constexpr std::uint64_t kOneShotLimit = 64ull << 20;  // comprimido hasta esto: se lee entero y se descomprime de una vez
constexpr std::uint32_t kDefaultBlock = 1u << 20;     // bloque al ir por trozos (paquetes sin sumas)

using detail::fromUtf8;
using detail::utf8;

struct DCtxDeleter {
    void operator()(ZSTD_DCtx* d) const { ZSTD_freeDCtx(d); }
};

void setError(std::string* error, const std::string& text) {
    if (error != nullptr) *error = text;
}

std::string lowerAscii(std::string text) {
    for (char& c : text) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
    }
    return text;
}

std::string trimText(const std::string& text) {
    std::size_t a = 0;
    std::size_t b = text.size();
    while (a < b && static_cast<unsigned char>(text[a]) <= ' ') ++a;
    while (b > a && static_cast<unsigned char>(text[b - 1]) <= ' ') --b;
    return text.substr(a, b - a);
}

// Variable de entorno (vacia si no existe). _dupenv_s: getenv esta marcada
// como insegura en el CRT de Windows.
std::string environmentVariable(const char* name) {
#if defined(_WIN32)
    char* value = nullptr;
    std::size_t size = 0;
    std::string result;
    if (_dupenv_s(&value, &size, name) == 0 && value != nullptr) result = value;
    std::free(value);
    return result;
#else
    const char* value = std::getenv(name);
    return value != nullptr ? std::string(value) : std::string();
#endif
}

std::int64_t diskTime(const std::filesystem::path& path, std::uint64_t& size) {
    std::error_code ec;
    const std::filesystem::directory_entry entry(path, ec);
    if (ec) return -1;
    size = entry.file_size(ec);
    if (ec) return -1;
    const auto time = entry.last_write_time(ec);
    if (ec) return -1;
    return static_cast<std::int64_t>(time.time_since_epoch().count());
}

// --- Por trozos ----------------------------------------------------------------------

// Un archivo del paquete leido por bloques (los de las sumas, 1 MiB): cada
// bloque se descomprime entero y se comprueba con su suma antes de darlo.
// Se puede buscar: hacia delante descomprime (y comprueba) lo que salta;
// hacia atras vuelve a empezar. Buscar no descomprime nada hasta leer (asi
// "ir al final para saber el tamano y volver" no cuesta).
class PackStreamBuf : public std::streambuf {
public:
    PackStreamBuf(std::shared_ptr<const PackArchive> archive, const PackEntry& entry,
                  std::function<void(const std::string&)> on_error)
        : archive_(std::move(archive)), entry_(entry), on_error_(std::move(on_error)) {
        block_size_ = entry_.hash_block != 0 ? entry_.hash_block : kDefaultBlock;
        dctx_.reset(ZSTD_createDCtx());
    }

    bool failed() const { return failed_; }
    const std::string& error() const { return error_; }
    // Se leyo hasta el final y todo cuadro (tamano, sumas, checksum de zstd).
    bool complete() const { return finished_ && !failed_; }

protected:
    int_type underflow() override {
        if (gptr() != nullptr && gptr() < egptr()) return traits_type::to_int_type(*gptr());
        if (failed_) return traits_type::eof();
        const std::uint64_t target = has_pending_ ? pending_ : block_start_ + block_len_;
        if (target >= entry_.size) {
            // Al final: con lo leido hasta aqui, cerrar el frame (checksum).
            if (target == entry_.size && decoded() == entry_.size && !finished_) finish();
            return traits_type::eof();
        }
        if (!moveTo(target)) return traits_type::eof();
        return traits_type::to_int_type(*gptr());
    }

    std::streamsize xsgetn(char* out, std::streamsize count) override {
        std::streamsize done = 0;
        while (done < count) {
            std::streamsize available = egptr() - gptr();
            if (available <= 0) {
                if (traits_type::eq_int_type(underflow(), traits_type::eof())) break;
                available = egptr() - gptr();
            }
            const std::streamsize n = std::min(available, count - done);
            std::memcpy(out + done, gptr(), static_cast<std::size_t>(n));
            gbump(static_cast<int>(n));
            done += n;
        }
        // Leido justo hasta el final: comprobar el cierre ya (quien lee el
        // archivo entero con read() no vuelve a llamar).
        if (!failed_ && !finished_ && position() == entry_.size && decoded() == entry_.size) finish();
        return done;
    }

    std::streamsize showmanyc() override {
        const std::uint64_t pos = position();
        return pos < entry_.size ? static_cast<std::streamsize>(entry_.size - pos) : -1;
    }

    pos_type seekoff(off_type off, std::ios_base::seekdir dir, std::ios_base::openmode which) override {
        if ((which & std::ios_base::in) == 0) return pos_type(off_type(-1));
        const std::uint64_t current = position();
        if (dir == std::ios_base::cur && off == 0) return pos_type(static_cast<off_type>(current));
        off_type base = 0;
        if (dir == std::ios_base::cur) base = static_cast<off_type>(current);
        else if (dir == std::ios_base::end) base = static_cast<off_type>(entry_.size);
        const off_type target = base + off;
        if (target < 0 || static_cast<std::uint64_t>(target) > entry_.size) return pos_type(off_type(-1));
        place(static_cast<std::uint64_t>(target));
        return pos_type(target);
    }

    pos_type seekpos(pos_type pos, std::ios_base::openmode which) override {
        return seekoff(off_type(pos), std::ios_base::beg, which);
    }

private:
    std::uint64_t decoded() const { return block_start_ + block_len_; }

    std::uint64_t position() const {
        if (has_pending_) return pending_;
        if (gptr() == nullptr) return 0;
        return block_start_ + static_cast<std::uint64_t>(gptr() - eback());
    }

    // La posicion de lectura: dentro del bloque que ya esta, o pendiente
    // (se descomprime al leer).
    void place(std::uint64_t target) {
        if (block_len_ > 0 && target >= block_start_ && target < block_start_ + block_len_) {
            char* begin = block_.data();
            setg(begin, begin + (target - block_start_), begin + block_len_);
            has_pending_ = false;
            return;
        }
        char* begin = block_.empty() ? nullptr : block_.data();
        setg(begin, begin, begin);
        pending_ = target;
        has_pending_ = true;
    }

    bool moveTo(std::uint64_t target) {
        if (target < block_start_) restart();
        while (target >= decoded()) {
            if (!nextBlock()) return false;
        }
        char* begin = block_.data();
        setg(begin, begin + (target - block_start_), begin + block_len_);
        has_pending_ = false;
        return true;
    }

    void restart() {
        ZSTD_DCtx_reset(dctx_.get(), ZSTD_reset_session_only);
        compressed_pos_ = 0;
        in_pos_ = 0;
        in_len_ = 0;
        block_start_ = 0;
        block_len_ = 0;
        block_index_ = 0;
        last_result_ = 1;
        file_.reset();
        finished_ = false;
    }

    bool damaged(const std::string& text) {
        failed_ = true;
        error_ = text;
        char* begin = block_.empty() ? nullptr : block_.data();
        setg(begin, begin, begin);
        has_pending_ = false;
        if (on_error_) on_error_(text);
        return false;
    }

    // Mas datos comprimidos (false si no queda nada o no se pudo leer).
    bool refill(bool& io_error) {
        io_error = false;
        if (compressed_pos_ >= entry_.compressed) return false;
        if (input_.empty()) input_.resize(kStreamInput);
        const auto n = static_cast<std::size_t>(std::min<std::uint64_t>(input_.size(), entry_.compressed - compressed_pos_));
        if (!archive_->readAt(entry_.offset + compressed_pos_, input_.data(), n)) {
            io_error = true;
            return false;
        }
        compressed_pos_ += n;
        in_pos_ = 0;
        in_len_ = n;
        return true;
    }

    // Descomprime el bloque siguiente entero y lo comprueba.
    bool nextBlock() {
        if (!dctx_) return damaged("Sin memoria para descomprimir " + entry_.path);
        const std::uint64_t start = decoded();
        const auto want = static_cast<std::size_t>(std::min<std::uint64_t>(block_size_, entry_.size - start));
        if (block_.size() < block_size_) block_.resize(block_size_);
        block_start_ = start;
        block_len_ = 0;
        std::size_t produced = 0;
        while (produced < want) {
            if (in_pos_ >= in_len_) {
                bool io_error = false;
                if (!refill(io_error)) {
                    return damaged(io_error ? "No se pudo leer el paquete (" + entry_.path + ")"
                                            : "Paquete danado (" + entry_.path + ", incompleto)");
                }
            }
            ZSTD_inBuffer zin{input_.data(), in_len_, in_pos_};
            ZSTD_outBuffer zout{block_.data(), want, produced};
            last_result_ = ZSTD_decompressStream(dctx_.get(), &zout, &zin);
            if (ZSTD_isError(last_result_)) {
                return damaged("Paquete danado (" + entry_.path + "): " + ZSTD_getErrorName(last_result_));
            }
            in_pos_ = zin.pos;
            produced = zout.pos;
            if (last_result_ == 0 && produced < want) {
                return damaged("Paquete danado (" + entry_.path + ", tamano)");
            }
        }
        if (entry_.hash_block != 0) {
            if (block_index_ >= entry_.block_hashes.size() ||
                xxh64(block_.data(), want) != entry_.block_hashes[block_index_]) {
                return damaged("Paquete danado (" + entry_.path + ", bloque " + std::to_string(block_index_ + 1) + ")");
            }
        }
        file_.update(block_.data(), want);
        ++block_index_;
        block_len_ = want;
        if (decoded() == entry_.size && !finish()) return false;
        return true;
    }

    // Todo descomprimido: el frame tiene que acabar aqui (y su checksum
    // cuadrar), y la suma del archivo tambien.
    bool finish() {
        if (finished_) return !failed_;
        char spare[64];
        while (last_result_ != 0) {
            if (in_pos_ >= in_len_) {
                bool io_error = false;
                if (!refill(io_error)) {
                    return damaged(io_error ? "No se pudo leer el paquete (" + entry_.path + ")"
                                            : "Paquete danado (" + entry_.path + ", incompleto)");
                }
            }
            ZSTD_inBuffer zin{input_.data(), in_len_, in_pos_};
            ZSTD_outBuffer zout{spare, sizeof(spare), 0};
            last_result_ = ZSTD_decompressStream(dctx_.get(), &zout, &zin);
            if (ZSTD_isError(last_result_)) {
                return damaged("Paquete danado (" + entry_.path + "): " + ZSTD_getErrorName(last_result_));
            }
            if (zout.pos > 0) return damaged("Paquete danado (" + entry_.path + ", tamano)");
            if (zin.pos == in_pos_ && last_result_ != 0 && compressed_pos_ >= entry_.compressed && zin.pos >= in_len_) {
                return damaged("Paquete danado (" + entry_.path + ", incompleto)");
            }
            in_pos_ = zin.pos;
        }
        if (entry_.hash_block != 0 && (block_index_ != entry_.block_hashes.size() || file_.digest() != entry_.hash)) {
            return damaged("Paquete danado (" + entry_.path + ", suma)");
        }
        finished_ = true;
        return true;
    }

    std::shared_ptr<const PackArchive> archive_;
    const PackEntry& entry_;
    std::function<void(const std::string&)> on_error_;
    std::unique_ptr<ZSTD_DCtx, DCtxDeleter> dctx_;
    std::uint32_t block_size_ = kDefaultBlock;
    std::vector<char> input_;
    std::size_t in_pos_ = 0;
    std::size_t in_len_ = 0;
    std::uint64_t compressed_pos_ = 0;
    std::vector<char> block_;
    std::uint64_t block_start_ = 0;
    std::size_t block_len_ = 0;
    std::size_t block_index_ = 0;
    std::size_t last_result_ = 1;
    Xxh64 file_;
    bool finished_ = false;
    bool failed_ = false;
    std::string error_;
    std::uint64_t pending_ = 0;
    bool has_pending_ = false;
};

ZSTD_DCtx* threadDCtx() {
    thread_local std::unique_ptr<ZSTD_DCtx, DCtxDeleter> dctx(ZSTD_createDCtx());
    return dctx.get();
}

}  // namespace

// --- Modo -------------------------------------------------------------------------------

PackMode packModeFromText(const std::string& text, PackMode fallback) {
    const std::string t = lowerAscii(trimText(text));
    if (t == "directo" || t == "direct" || t == "0") return PackMode::Direct;
    if (t == "extraer" || t == "extract" || t == "1") return PackMode::Extract;
    return fallback;
}

const char* packModeName(PackMode mode) { return mode == PackMode::Direct ? "directo" : "extraer"; }

PackMode packModeSetting() { return packModeFromText(g_pack_mode.get(), PackMode::Direct); }

std::vector<std::string> packLooseFromText(const std::string& text) {
    std::vector<std::string> loose;
    for (std::size_t at = 0; at <= text.size();) {
        const std::size_t end = std::min(text.find(';', at), text.size());
        std::string item = trimText(text.substr(at, end - at));
        at = end + 1;
        std::replace(item.begin(), item.end(), '\\', '/');
        if (lowerAscii(item.substr(0, 7)) == "assets/") item.erase(0, 7);
        while (!item.empty() && item.back() == '/') item.pop_back();
        if (!item.empty()) loose.push_back(std::move(item));
    }
    return loose;
}

bool packLooseMatches(const std::vector<std::string>& loose, const std::string& path) {
    const std::string whole = vfs::foldCase(path);
    const std::string assets = vfs::foldCase("Assets/");
    if (!whole.starts_with(assets)) return false;
    const std::string_view file = std::string_view(whole).substr(assets.size());
    return std::any_of(loose.begin(), loose.end(), [&](const std::string& item) {
        const std::string pattern = vfs::foldCase(item);
        if (pattern.find('*') == std::string::npos) {
            return file == pattern || (file.size() > pattern.size() && file.starts_with(pattern) && file[pattern.size()] == '/');
        }
        // '*' vale por lo que haga falta: se vuelve al ultimo cada vez que algo no encaja.
        std::size_t p = 0;
        std::size_t f = 0;
        std::size_t star = std::string::npos;
        std::size_t from = 0;
        while (f < file.size()) {
            if (p < pattern.size() && pattern[p] == '*') {
                star = p++;
                from = f;
            } else if (p < pattern.size() && pattern[p] == file[f]) {
                ++p;
                ++f;
            } else if (star != std::string::npos) {
                p = star + 1;
                f = ++from;
            } else {
                return false;
            }
        }
        return pattern.find_first_not_of('*', p) == std::string::npos;
    });
}

// --- PackArchive ----------------------------------------------------------------------

std::shared_ptr<PackArchive> PackArchive::open(const std::filesystem::path& file, std::uint64_t base,
                                               std::uint64_t length, std::string* error) {
    std::shared_ptr<PackArchive> archive(new PackArchive());
    archive->file_ = file;
    archive->base_ = base;
    if (!readPackIndex(file, archive->entries_, error, base, length)) return nullptr;
#if defined(_WIN32)
    // FILE_FLAG_OVERLAPPED: cada lectura lleva su posicion y varias a la vez
    // van en paralelo (con un HANDLE sincrono Windows las pone en fila).
    HANDLE handle = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                                OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OVERLAPPED, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        setError(error, "No se pudo abrir " + utf8(file) + " (" + std::to_string(GetLastError()) + ")");
        return nullptr;
    }
    archive->handle_ = handle;
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(handle, &size) || size.QuadPart < 0 || static_cast<std::uint64_t>(size.QuadPart) < base) {
        setError(error, "No se pudo leer " + utf8(file));
        return nullptr;
    }
    const std::uint64_t total = static_cast<std::uint64_t>(size.QuadPart);
#else
    const int fd = ::open(file.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        setError(error, "No se pudo abrir " + utf8(file) + " (" + std::to_string(errno) + ")");
        return nullptr;
    }
    archive->fd_ = fd;
#if defined(__ANDROID__)
    const off64_t end = ::lseek64(fd, 0, SEEK_END);  // 64 bits tambien en armeabi-v7a
#else
    const off_t end = ::lseek(fd, 0, SEEK_END);
#endif
    if (end < 0 || static_cast<std::uint64_t>(end) < base) {
        setError(error, "No se pudo leer " + utf8(file));
        return nullptr;
    }
    const std::uint64_t total = static_cast<std::uint64_t>(end);
#endif
    archive->size_ = length != 0 ? length : total - base;
    if (base + archive->size_ > total) {
        setError(error, "Paquete danado (tamano)");
        return nullptr;
    }
    std::error_code ec;
    archive->time_ = std::filesystem::last_write_time(file, ec);
    if (ec) archive->time_ = std::filesystem::file_time_type::clock::now();
    archive->by_path_.reserve(archive->entries_.size());
    for (std::size_t i = 0; i < archive->entries_.size(); ++i) {
        const PackEntry& e = archive->entries_[i];
        archive->original_bytes_ += e.size;
        archive->by_path_[e.path] = i;
        if (e.hash_block != 0) archive->has_sums_ = true;
    }
    return archive;
}

PackArchive::~PackArchive() {
#if defined(_WIN32)
    if (handle_ != nullptr) CloseHandle(static_cast<HANDLE>(handle_));
#else
    if (fd_ >= 0) ::close(fd_);
#endif
}

const PackEntry* PackArchive::find(const std::string& path) const {
    const auto it = by_path_.find(path);
    return it != by_path_.end() ? &entries_[it->second] : nullptr;
}

bool PackArchive::readAt(std::uint64_t offset, void* data, std::size_t size) const {
    if (offset > size_ || size > size_ - offset) return false;
    auto* out = static_cast<char*>(data);
    std::uint64_t at = base_ + offset;
#if defined(_WIN32)
    // El evento de cada hilo para esperar su lectura (el HANDLE es OVERLAPPED).
    struct ThreadEvent {
        HANDLE handle = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        ~ThreadEvent() {
            if (handle != nullptr) CloseHandle(handle);
        }
    };
    thread_local ThreadEvent event;
    if (event.handle == nullptr) return false;
#endif
    while (size > 0) {
#if defined(_WIN32)
        const DWORD n = static_cast<DWORD>(std::min<std::size_t>(size, 1u << 30));
        OVERLAPPED overlapped{};
        overlapped.Offset = static_cast<DWORD>(at & 0xFFFFFFFFull);
        overlapped.OffsetHigh = static_cast<DWORD>(at >> 32);
        overlapped.hEvent = event.handle;
        DWORD got = 0;
        if (!ReadFile(static_cast<HANDLE>(handle_), out, n, nullptr, &overlapped) && GetLastError() != ERROR_IO_PENDING) {
            return false;
        }
        if (!GetOverlappedResult(static_cast<HANDLE>(handle_), &overlapped, &got, TRUE) || got == 0) return false;
#else
#if defined(__ANDROID__)
        // pread64: en armeabi-v7a off_t es de 32 bits (un .obb o un APK de mas de 2 GB).
        const ssize_t got = ::pread64(fd_, out, std::min<std::size_t>(size, 1u << 30), static_cast<off64_t>(at));
#else
        const ssize_t got = ::pread(fd_, out, std::min<std::size_t>(size, 1u << 30), static_cast<off_t>(at));
#endif
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) return false;
#endif
        out += got;
        at += static_cast<std::uint64_t>(got);
        size -= static_cast<std::size_t>(got);
    }
    return true;
}

bool PackArchive::read(const PackEntry& entry, char* out, std::string* error) const {
    if (entry.size == 0 && entry.compressed == 0) return true;
    if (entry.compressed > kOneShotLimit) {
        // Grande: por trozos, directamente al destino.
        PackStreamBuf stream(shared_from_this(), entry, {});
        const std::streamsize got = stream.sgetn(out, static_cast<std::streamsize>(entry.size));
        if (stream.failed() || static_cast<std::uint64_t>(got) != entry.size || !stream.complete()) {
            setError(error, stream.failed() ? stream.error() : "Paquete danado (" + entry.path + ", tamano)");
            return false;
        }
        return true;
    }
    // Comprimido entero en memoria y de una vez (lo mas rapido). Cada hilo
    // con su descompresor y su memoria.
    thread_local std::vector<char> scratch;
    ZSTD_DCtx* dctx = threadDCtx();
    if (dctx == nullptr) {
        setError(error, "Sin memoria para descomprimir " + entry.path);
        return false;
    }
    const auto compressed = static_cast<std::size_t>(entry.compressed);
    if (scratch.size() < compressed) scratch.resize(compressed);
    struct Trim {
        std::vector<char>& buffer;
        ~Trim() {
            // Que un archivo enorme no deje 64 MB por hilo para siempre.
            if (buffer.size() > (8u << 20)) std::vector<char>().swap(buffer);
        }
    } trim{scratch};
    if (!readAt(entry.offset, scratch.data(), compressed)) {
        setError(error, "No se pudo leer el paquete (" + entry.path + ")");
        return false;
    }
    char dummy = 0;
    char* target = entry.size > 0 ? out : &dummy;
    const std::size_t result =
        ZSTD_decompressDCtx(dctx, target, static_cast<std::size_t>(entry.size), scratch.data(), compressed);
    if (ZSTD_isError(result)) {
        setError(error, "Paquete danado (" + entry.path + "): " + ZSTD_getErrorName(result));
        return false;
    }
    if (result != entry.size) {
        setError(error, "Paquete danado (" + entry.path + ", tamano)");
        return false;
    }
    detail::EntryCheck check(entry);
    std::string check_error;
    if (!check.add(target, static_cast<std::size_t>(entry.size), check_error) || !check.finish(check_error)) {
        setError(error, check_error);
        return false;
    }
    return true;
}

bool PackArchive::read(const PackEntry& entry, std::string& out, std::string* error) const {
    try {
        out.resize(static_cast<std::size_t>(entry.size));
    } catch (const std::exception&) {
        setError(error, "Sin memoria para " + entry.path);
        return false;
    }
    return read(entry, out.data(), error);
}

std::unique_ptr<std::streambuf> PackArchive::stream(const PackEntry& entry,
                                                    std::function<void(const std::string&)> on_error) const {
    return std::make_unique<PackStreamBuf>(shared_from_this(), entry, std::move(on_error));
}

bool PackArchive::extract(const PackEntry& entry, const std::filesystem::path& target, std::uint64_t* hash,
                          std::string* error) const {
    std::error_code ec;
    std::filesystem::create_directories(target.parent_path(), ec);
    std::filesystem::path temp = target;
    temp += ".crpack-tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (!out) {
            setError(error, "No se pudo escribir " + utf8(temp));
            return false;
        }
        PackStreamBuf stream(shared_from_this(), entry, {});
        std::vector<char> buffer(1u << 20);
        Xxh64 written;
        std::uint64_t total = 0;
        while (true) {
            const std::streamsize got = stream.sgetn(buffer.data(), static_cast<std::streamsize>(buffer.size()));
            if (got <= 0) break;
            out.write(buffer.data(), got);
            written.update(buffer.data(), static_cast<std::size_t>(got));
            total += static_cast<std::uint64_t>(got);
        }
        // Un archivo vacio: el frame tambien tiene que estar bien.
        if (entry.size == 0) stream.sgetn(buffer.data(), 0);
        out.close();
        if (stream.failed() || total != entry.size || (!stream.complete() && entry.size > 0) || !out) {
            std::filesystem::remove(temp, ec);
            setError(error, stream.failed() ? stream.error()
                                            : (!out ? "No se pudo escribir " + utf8(temp)
                                                    : "Paquete danado (" + entry.path + ", tamano)"));
            return false;
        }
        if (hash != nullptr) *hash = written.digest();
    }
    std::filesystem::rename(temp, target, ec);
    if (ec) {
        std::filesystem::remove(target, ec);
        std::filesystem::rename(temp, target, ec);
    }
    if (ec) {
        std::filesystem::remove(temp, ec);
        setError(error, "No se pudo escribir " + utf8(target));
        return false;
    }
    return true;
}

// --- PackMount ------------------------------------------------------------------------

std::shared_ptr<PackMount> PackMount::create(std::shared_ptr<PackArchive> archive, const std::filesystem::path& folder,
                                             const std::string& id, std::string* error) {
    if (!archive) {
        setError(error, "Sin paquete");
        return nullptr;
    }
    std::shared_ptr<PackMount> mount(new PackMount());
    mount->archive_ = std::move(archive);
    mount->folder_ = folder;
    mount->id_ = id;

    // El arbol: archivos y carpetas (sin mayusculas en Windows).
    const std::vector<PackEntry>& entries = mount->archive_->entries();
    mount->files_.reserve(entries.size());
    std::unordered_set<std::string> listed;
    mount->directories_[std::string()];
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const PackEntry& e = entries[i];
        const std::string key = vfs::foldCase(e.path);
        const bool again = mount->files_.count(key) != 0;
        mount->files_[key] = i;
        if (again) {
            // Dos rutas que solo cambian en mayusculas: gana la ultima (al
            // descomprimir en Windows pasaba lo mismo). Su tamano, el suyo.
            const std::size_t slash = key.rfind('/');
            const std::string parent = slash == std::string::npos ? std::string() : key.substr(0, slash);
            for (Child& c : mount->directories_[parent]) {
                if (vfs::foldCase(c.name) == key.substr(slash == std::string::npos ? 0 : slash + 1)) c.size = e.size;
            }
            continue;
        }
        std::size_t start = 0;
        std::string parent;
        while (true) {
            const std::size_t slash = e.path.find('/', start);
            const bool last = slash == std::string::npos;
            const std::string name = e.path.substr(start, last ? std::string::npos : slash - start);
            const std::string child_key = (parent.empty() ? std::string() : parent + "/") + vfs::foldCase(name);
            if (listed.insert(child_key).second) {
                Child child;
                child.name = name;
                child.kind = last ? Kind::File : Kind::Directory;
                child.size = last ? e.size : 0;
                mount->directories_[parent].push_back(std::move(child));
            }
            if (last) break;
            mount->directories_[child_key];
            parent = child_key;
            start = slash + 1;
        }
    }

    // La carpeta: la de siempre del juego. Lo que no sea de este paquete en
    // modo directo (lo descomprimido por el modo extraer, otro paquete) se
    // aparta y se borra en segundo plano.
    std::error_code ec;
    std::string current;
    {
        std::ifstream in(folder / kDirectFile);
        in >> current;
    }
    const bool direct = !current.empty() && !std::filesystem::exists(folder / kIdFile, ec);
    const bool reuse = !id.empty() && current == id && direct;
    std::vector<std::filesystem::path> trash;
    if (!reuse && std::filesystem::exists(folder, ec)) {
        std::filesystem::path aside = folder;
        aside += ".old-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
        std::filesystem::rename(folder, aside, ec);
        if (ec) {
            setError(error, "No se pudo apartar " + utf8(folder) + ": " + ec.message());
            return nullptr;
        }
        trash.push_back(aside);
    }
    // Lo apartado en otros arranques que no se llego a borrar.
    if (folder.has_parent_path()) {
        const std::string prefix = utf8(folder.filename()) + ".old-";
        for (std::filesystem::directory_iterator it(folder.parent_path(), ec), end; !ec && it != end; it.increment(ec)) {
            try {
                const std::string name = utf8(it->path().filename());
                if (name.rfind(prefix, 0) == 0 && std::find(trash.begin(), trash.end(), it->path()) == trash.end())
                    trash.push_back(it->path());
            } catch (const std::exception&) {
            }
        }
        ec.clear();
    }
    std::filesystem::create_directories(folder, ec);
    if (!reuse) {
        std::ofstream out(folder / kDirectFile, std::ios::binary | std::ios::trunc);
        out << id << "\n";
        out.close();
        if (!out) {
            setError(error, "No se pudo escribir en " + utf8(folder));
            return nullptr;
        }
    }

    // Archivos sacados a disco en otros arranques (localFile, extractLoose): valen si siguen
    // como se dejaron. De otra version del paquete, los que esta lleva iguales (la misma
    // huella) se traen de la carpeta apartada.
    const std::filesystem::path before = reuse ? folder : direct && !trash.empty() ? trash.front() : std::filesystem::path();
    std::vector<detail::ManifestFile> files;
    if (!before.empty() && detail::readFolderManifest(before, files)) {
        for (const detail::ManifestFile& f : files) {
            const PackEntry* e = mount->archive_->find(f.path);
            if (e == nullptr || e->size != f.size || (!reuse && (e->hash_block == 0 || e->hash != f.hash))) continue;
            std::uint64_t size = 0;
            if (diskTime(before / fromUtf8(f.path), size) != f.time || size != f.size) continue;
            if (!reuse) {
                const std::filesystem::path target = folder / fromUtf8(f.path);
                std::filesystem::create_directories(target.parent_path(), ec);
                std::filesystem::rename(before / fromUtf8(f.path), target, ec);
                if (ec) continue;
            }
            mount->local_[f.path] = f.hash;
        }
        if (!reuse && !mount->local_.empty()) mount->writeLocalManifest();
    }
    // Lo apartado, fuera (sin esperarlo).
    if (!trash.empty()) {
        std::thread([trash] {
            for (const std::filesystem::path& p : trash) {
                std::error_code e;
                std::filesystem::remove_all(p, e);
            }
        }).detach();
    }
    return mount;
}

void PackMount::setFailureHandler(std::function<void(const std::string& path, const std::string& error)> handler) {
    std::lock_guard lock(failure_mutex_);
    on_failure_ = std::move(handler);
}

std::size_t PackMount::localFiles() const {
    std::lock_guard lock(local_mutex_);
    return local_.size();
}

const PackEntry* PackMount::entry(const std::string& relative) const {
    const auto it = files_.find(relative);
    return it != files_.end() ? &archive_->entries()[it->second] : nullptr;
}

void PackMount::fail(const PackEntry& entry, const std::string& error) const {
    const std::size_t count = ++failures_;
    std::function<void(const std::string&, const std::string&)> handler;
    {
        std::lock_guard lock(failure_mutex_);
        handler = on_failure_;
    }
    if (handler) {
        handler(entry.path, error);
        return;
    }
    // Por defecto: al registro (las primeras) y el siguiente arranque, en
    // modo extraer.
    if (count <= 20) {
        std::cerr << "[Paquete] No se pudo leer " << entry.path << ": " << error
                  << " (el siguiente arranque descomprimira el paquete)" << std::endl;
    }
    if (count == 1) writePackFallback(folder_, id_);
}

vfs::Provider::Info PackMount::stat(const std::string& relative) const {
    Info info;
    if (const PackEntry* e = entry(relative)) {
        info.kind = Kind::File;
        info.size = e->size;
    } else if (directories_.count(relative) != 0) {
        info.kind = Kind::Directory;
    }
    return info;
}

bool PackMount::list(const std::string& relative, std::vector<Child>& out) const {
    const auto it = directories_.find(relative);
    if (it == directories_.end()) return false;
    out = it->second;
    return true;
}

bool PackMount::read(const std::string& relative, const Allocate& allocate, std::string* error) const {
    const PackEntry* e = entry(relative);
    if (e == nullptr) {
        setError(error, "El paquete no tiene " + relative);
        return false;
    }
    char* out = allocate(static_cast<std::size_t>(e->size));
    if (out == nullptr && e->size > 0) {
        setError(error, "Sin memoria para " + e->path);
        return false;
    }
    std::string first;
    if (archive_->read(*e, out, &first)) return true;
    // Otra vez (un error de lectura pasajero) y, si no, se apunta el fallo.
    std::string second;
    if (archive_->read(*e, out, &second)) return true;
    fail(*e, second);
    setError(error, second);
    return false;
}

std::unique_ptr<std::streambuf> PackMount::open(const std::string& relative, std::string* error) const {
    const PackEntry* e = entry(relative);
    if (e == nullptr) {
        setError(error, "El paquete no tiene " + relative);
        return nullptr;
    }
    if (e->size <= kWholeReadLimit) {
        std::string data;
        if (!read(relative,
                  [&data](std::size_t size) {
                      data.resize(size);
                      return data.data();
                  },
                  error))
            return nullptr;
        return std::make_unique<vfs::MemoryBuffer>(std::move(data));
    }
    std::weak_ptr<const PackMount> self = weak_from_this();
    const PackEntry* failed_entry = e;
    return archive_->stream(*e, [self, failed_entry](const std::string& text) {
        if (const auto mount = self.lock()) mount->fail(*failed_entry, text);
    });
}

bool PackMount::alreadyLocal(const PackEntry& e) const {
    if (local_.count(e.path) == 0) return false;
    std::uint64_t size = 0;
    if (diskTime(folder_ / fromUtf8(e.path), size) >= 0 && size == e.size) return true;
    local_.erase(e.path);
    return false;
}

std::filesystem::path PackMount::local(const PackEntry& e, bool create, std::string* error) const {
    const std::filesystem::path target = folder_ / fromUtf8(e.path);
    std::lock_guard lock(local_mutex_);
    if (alreadyLocal(e)) return target;
    if (!create) return {};
    std::uint64_t hash = 0;
    std::string why;
    if (!archive_->extract(e, target, &hash, &why)) {
        // Otra vez, por si fue algo pasajero.
        if (!archive_->extract(e, target, &hash, &why)) {
            fail(e, why);
            setError(error, why);
            return {};
        }
    }
    local_[e.path] = hash;
    writeLocalManifest();
    return target;
}

// El siguiente arranque lo reutiliza.
void PackMount::writeLocalManifest() const {
    std::vector<detail::ManifestFile> files;
    files.reserve(local_.size());
    for (const auto& [path, h] : local_) {
        detail::ManifestFile f;
        f.path = path;
        f.hash = h;
        f.time = diskTime(folder_ / fromUtf8(path), f.size);
        if (f.time < 0) continue;
        files.push_back(std::move(f));
    }
    std::sort(files.begin(), files.end(),
              [](const detail::ManifestFile& a, const detail::ManifestFile& b) { return a.path < b.path; });
    detail::writeFolderManifest(folder_, files);
}

bool PackMount::extractLoose(const std::vector<std::string>& loose, const PackProgress& progress, Loose* result,
                             std::string* error) const {
    const std::lock_guard lock(local_mutex_);
    Loose found;
    std::vector<const PackEntry*> missing;
    for (const auto& [key, index] : files_) {
        const PackEntry& e = archive_->entries()[index];
        if (!packLooseMatches(loose, e.path)) continue;
        ++found.files;
        found.bytes += e.size;
        if (!alreadyLocal(e)) missing.push_back(&e);
    }
    // Los grandes primero: los hilos acaban a la vez.
    std::sort(missing.begin(), missing.end(), [](const PackEntry* a, const PackEntry* b) { return a->size > b->size; });
    for (const PackEntry* e : missing) found.unpacked += e->size;
    if (result != nullptr) *result = found;
    if (missing.empty()) return true;
    std::vector<std::uint64_t> hashes(missing.size());
    std::vector<char> ready(missing.size());
    detail::PackWork work;
    const auto worker = [&] {
        while (!work.stop) {
            const std::size_t i = work.next++;
            if (i >= missing.size()) break;
            const PackEntry& e = *missing[i];
            std::string why;
            if (!archive_->extract(e, folder_ / fromUtf8(e.path), &hashes[i], &why)) {
                work.fail(why);
                break;
            }
            ready[i] = 1;
            work.done += e.size;
        }
    };
    const std::uint64_t there = found.bytes - found.unpacked;
    PackProgress shifted;
    if (progress) shifted = [&](std::uint64_t done, const std::string& current) { return progress(there + done, current); };
    const bool ok = work.run(missing.size(), worker, shifted, error);
    for (std::size_t i = 0; i < missing.size(); ++i) {
        if (ready[i] != 0) local_[missing[i]->path] = hashes[i];
    }
    writeLocalManifest();
    return ok;
}

std::filesystem::path PackMount::localFile(const std::string& relative, std::string* error) const {
    const PackEntry* e = entry(relative);
    if (e == nullptr) {
        setError(error, "El paquete no tiene " + relative);
        return {};
    }
    return local(*e, true, error);
}

// --- Vuelta al modo extraer -------------------------------------------------------------

std::filesystem::path packFallbackFile(const std::filesystem::path& folder) {
    std::filesystem::path file = folder;
    file += ".crpack_fallback";
    return file;
}

bool packFallbackActive(const std::filesystem::path& folder, const std::string& id) {
    std::ifstream in(packFallbackFile(folder));
    std::string current;
    in >> current;
    return !current.empty() && current == id;
}

void writePackFallback(const std::filesystem::path& folder, const std::string& id) {
    std::error_code ec;
    if (folder.has_parent_path()) std::filesystem::create_directories(folder.parent_path(), ec);
    std::ofstream out(packFallbackFile(folder), std::ios::binary | std::ios::trunc);
    out << id << "\n";
}

PackMode choosePackMode(const PackArchive* archive, const std::string& ini_mode, const std::filesystem::path& folder,
                        const std::string& id, std::string* reason) {
    PackMode mode = packModeSetting();
    std::string why = "pack.Mode por defecto";
    // Lo del proyecto (ProjectSettings/CVars.json, dentro del paquete): solo
    // esta CVar; las demas se cargan como siempre, con el proyecto abierto.
    if (archive != nullptr) {
        if (const PackEntry* e = archive->find("ProjectSettings/CVars.json"); e != nullptr && e->size < (4u << 20)) {
            std::string text;
            if (archive->read(*e, text, nullptr)) {
                const nlohmann::json j = nlohmann::json::parse(text, nullptr, false);
                if (j.is_object()) {
                    for (const auto& [name, value] : j.items()) {
                        if (lowerAscii(name) != "pack.mode" || !value.is_string()) continue;
                        mode = packModeFromText(value.get<std::string>(), mode);
                        why = "pack.Mode del proyecto";
                    }
                }
            }
        }
    }
    if (!trimText(ini_mode).empty()) {
        mode = packModeFromText(ini_mode, mode);
        why = "pack_mode de game.ini";
    }
    if (const std::string env = environmentVariable("CRAMION_PACK_MODE"); !trimText(env).empty()) {
        mode = packModeFromText(env, mode);
        why = "CRAMION_PACK_MODE";
    }
    if (mode == PackMode::Direct && packFallbackActive(folder, id)) {
        mode = PackMode::Extract;
        why = "este paquete fallo en modo directo";
    }
    if (reason != nullptr) *reason = why;
    return mode;
}

}  // namespace cramion::project
