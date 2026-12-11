#include "CramionFX/core/Vfs.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <fstream>
#include <mutex>
#include <shared_mutex>
#include <unordered_set>

namespace cramion::vfs {

namespace {

struct Mount {
    std::string key;  // la carpeta (normalKey)
    std::shared_ptr<Provider> provider;
};

std::shared_mutex g_mounts_mutex;
std::vector<Mount> g_mounts;  // la mas interior (la clave mas larga) primero
std::atomic<std::size_t> g_mount_count{0};

std::string utf8(const std::filesystem::path& path) {
    const std::u8string text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}

std::filesystem::path fromUtf8(const std::string& text) {
    return std::filesystem::path(std::u8string(text.begin(), text.end()));
}

// La clave de una ruta: absoluta, normalizada, con '/', sin '/' al final y
// plegada (foldCase). Vacia si no se puede (una ruta que no pasa a UTF-8).
std::string normalKey(const std::filesystem::path& path) {
    try {
        std::filesystem::path p = path;
        if (!p.is_absolute()) {
            std::error_code ec;
            std::filesystem::path absolute = std::filesystem::absolute(p, ec);
            if (!ec) p = std::move(absolute);
        }
        std::string text = utf8(p.lexically_normal());
        // Sin la barra final ("C:/" y "/" se quedan como estan).
        while (text.size() > 1 && text.back() == '/' && !(text.size() == 3 && text[1] == ':')) text.pop_back();
        return foldCase(std::move(text));
    } catch (const std::exception&) {
        return {};
    }
}

// `key` cae dentro de la carpeta `root` (las dos normalKey): su ruta dentro.
bool inside(const std::string& key, const std::string& root, std::string& relative) {
    if (key.size() < root.size() || key.compare(0, root.size(), root) != 0) return false;
    if (key.size() == root.size()) {
        relative.clear();
        return true;
    }
    if (root.back() == '/') {  // la raiz de una unidad ("C:/")
        relative = key.substr(root.size());
        return true;
    }
    if (key[root.size()] != '/') return false;
    relative = key.substr(root.size() + 1);
    return true;
}

bool findMount(const std::filesystem::path& path, std::shared_ptr<Provider>& provider, std::string& relative) {
    if (g_mount_count.load(std::memory_order_acquire) == 0) return false;
    const std::string key = normalKey(path);
    if (key.empty()) return false;
    std::shared_lock lock(g_mounts_mutex);
    for (const Mount& m : g_mounts) {
        if (inside(key, m.key, relative)) {
            provider = m.provider;
            return true;
        }
    }
    return false;
}

// Algo montado dentro de `path` o `path` dentro de algo montado: el
// recorrido recursivo tiene que mirar el paquete.
bool touchesMount(const std::filesystem::path& path) {
    if (g_mount_count.load(std::memory_order_acquire) == 0) return false;
    const std::string key = normalKey(path);
    if (key.empty()) return false;
    std::shared_lock lock(g_mounts_mutex);
    std::string relative;
    for (const Mount& m : g_mounts) {
        if (inside(key, m.key, relative) || inside(m.key, key, relative)) return true;
    }
    return false;
}

struct Hit {
    std::shared_ptr<Provider> provider;
    std::string relative;
    Provider::Info info;
};

// La ruta esta en el paquete (archivo o carpeta).
bool packedHit(const std::filesystem::path& path, Hit& hit) {
    if (!findMount(path, hit.provider, hit.relative)) return false;
    hit.info = hit.provider->stat(hit.relative);
    return hit.info.kind != Provider::Kind::None;
}

bool packedHitNoThrow(const std::filesystem::path& path, Hit& hit) noexcept {
    try {
        return packedHit(path, hit);
    } catch (const std::exception&) {
        return false;
    }
}

[[noreturn]] void throwError(const char* what, const std::filesystem::path& path, std::errc code) {
    throw std::filesystem::filesystem_error(what, path, std::make_error_code(code));
}

std::filesystem::file_status statusOf(Provider::Kind kind) {
    return std::filesystem::file_status(kind == Provider::Kind::Directory ? std::filesystem::file_type::directory
                                                                          : std::filesystem::file_type::regular);
}

// Archivo entero (del paquete o del disco) en un buffer de bytes.
template <typename Buffer>
bool readInto(const std::filesystem::path& path, Buffer& out, std::string* error) {
    Hit hit;
    if (packedHitNoThrow(path, hit)) {
        if (hit.info.kind != Provider::Kind::File) {
            if (error != nullptr) *error = utf8(path) + " es una carpeta";
            return false;
        }
        try {
            return hit.provider->read(
                hit.relative,
                [&out](std::size_t size) {
                    out.resize(size);
                    return reinterpret_cast<char*>(out.data());
                },
                error);
        } catch (const std::exception& e) {  // sin memoria para un tamano enorme (paquete danado)
            if (error != nullptr) *error = utf8(path) + ": " + e.what();
            return false;
        }
    }
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) {
        if (error != nullptr) *error = "No se pudo abrir " + utf8(path);
        return false;
    }
    const std::streamoff size = in.tellg();
    if (size < 0) {
        if (error != nullptr) *error = "No se pudo leer " + utf8(path);
        return false;
    }
    try {
        out.resize(static_cast<std::size_t>(size));
    } catch (const std::exception& e) {
        if (error != nullptr) *error = utf8(path) + ": " + e.what();
        return false;
    }
    in.seekg(0);
    if (size > 0) in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(size));
    if (!in) {
        if (error != nullptr) *error = "No se pudo leer " + utf8(path);
        return false;
    }
    return true;
}

}  // namespace

std::string foldCase(std::string text) {
#if defined(_WIN32)
    for (std::size_t i = 0; i < text.size(); ++i) {
        const auto c = static_cast<unsigned char>(text[i]);
        if (c >= 'A' && c <= 'Z') {
            text[i] = static_cast<char>(c + ('a' - 'A'));
        } else if (c == 0xC3 && i + 1 < text.size()) {
            // Latin-1 (U+00C0..U+00DE salvo el signo de multiplicar): la
            // minuscula esta 0x20 mas arriba y ocupa lo mismo en UTF-8.
            const auto d = static_cast<unsigned char>(text[i + 1]);
            if (d >= 0x80 && d <= 0x9E && d != 0x97) text[i + 1] = static_cast<char>(d + 0x20);
            ++i;
        }
    }
#endif
    return text;
}

// --- Lo montado ----------------------------------------------------------------

bool mount(const std::filesystem::path& folder, std::shared_ptr<Provider> provider) {
    if (!provider) return false;
    const std::string key = normalKey(folder);
    if (key.empty()) return false;
    std::vector<std::string> keys{key};
    // Tambien con la ruta canonica (enlaces, mayusculas reales): hay codigo
    // que compara o abre con weakly_canonical.
    std::error_code ec;
    const std::filesystem::path canonical = std::filesystem::weakly_canonical(folder, ec);
    if (!ec) {
        const std::string alias = normalKey(canonical);
        if (!alias.empty() && alias != key) keys.push_back(alias);
    }
    std::unique_lock lock(g_mounts_mutex);
    for (const std::string& k : keys) {
        g_mounts.erase(std::remove_if(g_mounts.begin(), g_mounts.end(), [&](const Mount& m) { return m.key == k; }),
                       g_mounts.end());
        g_mounts.push_back(Mount{k, provider});
    }
    std::stable_sort(g_mounts.begin(), g_mounts.end(),
                     [](const Mount& a, const Mount& b) { return a.key.size() > b.key.size(); });
    g_mount_count.store(g_mounts.size(), std::memory_order_release);
    return true;
}

bool unmount(const std::filesystem::path& folder) {
    const std::string key = normalKey(folder);
    std::unique_lock lock(g_mounts_mutex);
    std::shared_ptr<Provider> provider;
    for (const Mount& m : g_mounts) {
        if (m.key == key) provider = m.provider;
    }
    if (!provider) return false;
    // Con sus alias.
    g_mounts.erase(std::remove_if(g_mounts.begin(), g_mounts.end(), [&](const Mount& m) { return m.provider == provider; }),
                   g_mounts.end());
    g_mount_count.store(g_mounts.size(), std::memory_order_release);
    return true;
}

void unmountAll() {
    std::unique_lock lock(g_mounts_mutex);
    g_mounts.clear();
    g_mount_count.store(0, std::memory_order_release);
}

std::size_t mountCount() {
    std::shared_lock lock(g_mounts_mutex);
    std::vector<const Provider*> distinct;
    for (const Mount& m : g_mounts) {
        if (std::find(distinct.begin(), distinct.end(), m.provider.get()) == distinct.end()) distinct.push_back(m.provider.get());
    }
    return distinct.size();
}

bool resolve(const std::filesystem::path& path, std::shared_ptr<Provider>& provider, std::string& relative) {
    try {
        return findMount(path, provider, relative);
    } catch (const std::exception&) {
        return false;
    }
}

bool packed(const std::filesystem::path& path) {
    Hit hit;
    return packedHitNoThrow(path, hit);
}

// --- Como std::filesystem ------------------------------------------------------

bool exists(const std::filesystem::path& path) {
    Hit hit;
    if (packedHitNoThrow(path, hit)) return true;
    return std::filesystem::exists(path);
}

bool exists(const std::filesystem::path& path, std::error_code& ec) noexcept {
    ec.clear();
    Hit hit;
    if (packedHitNoThrow(path, hit)) return true;
    return std::filesystem::exists(path, ec);
}

bool is_regular_file(const std::filesystem::path& path) {
    Hit hit;
    if (packedHitNoThrow(path, hit)) return hit.info.kind == Provider::Kind::File;
    return std::filesystem::is_regular_file(path);
}

bool is_regular_file(const std::filesystem::path& path, std::error_code& ec) noexcept {
    ec.clear();
    Hit hit;
    if (packedHitNoThrow(path, hit)) return hit.info.kind == Provider::Kind::File;
    return std::filesystem::is_regular_file(path, ec);
}

bool is_directory(const std::filesystem::path& path) {
    Hit hit;
    if (packedHitNoThrow(path, hit)) return hit.info.kind == Provider::Kind::Directory;
    return std::filesystem::is_directory(path);
}

bool is_directory(const std::filesystem::path& path, std::error_code& ec) noexcept {
    ec.clear();
    Hit hit;
    if (packedHitNoThrow(path, hit)) return hit.info.kind == Provider::Kind::Directory;
    return std::filesystem::is_directory(path, ec);
}

bool is_empty(const std::filesystem::path& path) {
    std::error_code ec;
    const bool empty = vfs::is_empty(path, ec);
    if (ec) throw std::filesystem::filesystem_error("is_empty", path, ec);
    return empty;
}

bool is_empty(const std::filesystem::path& path, std::error_code& ec) noexcept {
    ec.clear();
    Hit hit;
    if (packedHitNoThrow(path, hit)) {
        if (hit.info.kind == Provider::Kind::File) return hit.info.size == 0;
        try {
            std::vector<Provider::Child> children;
            if (hit.provider->list(hit.relative, children) && !children.empty()) return false;
        } catch (const std::exception&) {
        }
        std::error_code disk;
        if (std::filesystem::is_directory(path, disk)) return std::filesystem::is_empty(path, ec);
        return true;
    }
    return std::filesystem::is_empty(path, ec);
}

bool equivalent(const std::filesystem::path& a, const std::filesystem::path& b, std::error_code& ec) noexcept {
    ec.clear();
    Hit ha;
    Hit hb;
    const bool pa = packedHitNoThrow(a, ha);
    const bool pb = packedHitNoThrow(b, hb);
    if (pa || pb) return pa && pb && ha.provider == hb.provider && ha.relative == hb.relative;
    return std::filesystem::equivalent(a, b, ec);
}

std::uintmax_t file_size(const std::filesystem::path& path) {
    Hit hit;
    if (packedHitNoThrow(path, hit)) {
        if (hit.info.kind != Provider::Kind::File) throwError("file_size", path, std::errc::is_a_directory);
        return hit.info.size;
    }
    return std::filesystem::file_size(path);
}

std::uintmax_t file_size(const std::filesystem::path& path, std::error_code& ec) noexcept {
    ec.clear();
    Hit hit;
    if (packedHitNoThrow(path, hit)) {
        if (hit.info.kind != Provider::Kind::File) {
            ec = std::make_error_code(std::errc::is_a_directory);
            return static_cast<std::uintmax_t>(-1);
        }
        return hit.info.size;
    }
    return std::filesystem::file_size(path, ec);
}

std::filesystem::file_time_type last_write_time(const std::filesystem::path& path) {
    Hit hit;
    if (packedHitNoThrow(path, hit)) return hit.provider->time();
    return std::filesystem::last_write_time(path);
}

std::filesystem::file_time_type last_write_time(const std::filesystem::path& path, std::error_code& ec) noexcept {
    ec.clear();
    Hit hit;
    if (packedHitNoThrow(path, hit)) return hit.provider->time();
    return std::filesystem::last_write_time(path, ec);
}

std::filesystem::file_status status(const std::filesystem::path& path) {
    Hit hit;
    if (packedHitNoThrow(path, hit)) return statusOf(hit.info.kind);
    return std::filesystem::status(path);
}

std::filesystem::file_status status(const std::filesystem::path& path, std::error_code& ec) noexcept {
    ec.clear();
    Hit hit;
    if (packedHitNoThrow(path, hit)) return statusOf(hit.info.kind);
    return std::filesystem::status(path, ec);
}

// --- Leer ------------------------------------------------------------------------

bool readFile(const std::filesystem::path& path, std::string& out, std::string* error) {
    return readInto(path, out, error);
}

bool readFile(const std::filesystem::path& path, std::vector<std::uint8_t>& out, std::string* error) {
    return readInto(path, out, error);
}

bool readFile(const std::filesystem::path& path, std::vector<char>& out, std::string* error) {
    return readInto(path, out, error);
}

std::filesystem::path localPath(const std::filesystem::path& path, std::string* error) {
    Hit hit;
    if (!packedHitNoThrow(path, hit) || hit.info.kind != Provider::Kind::File) {
        // Del disco: el mismo archivo (vacio si no existe, como dice Vfs.h).
        std::error_code ec;
        if (std::filesystem::is_regular_file(path, ec)) return path;
        if (error != nullptr) *error = "No existe " + utf8(path);
        return {};
    }
    try {
        return hit.provider->localFile(hit.relative, error);
    } catch (const std::exception& e) {
        if (error != nullptr) *error = e.what();
        return {};
    }
}

MemoryBuffer::MemoryBuffer(std::string data) : data_(std::move(data)) {
    char* begin = data_.data();
    setg(begin, begin, begin + data_.size());
}

MemoryBuffer::pos_type MemoryBuffer::seekoff(off_type off, std::ios_base::seekdir dir, std::ios_base::openmode which) {
    if ((which & std::ios_base::in) == 0) return pos_type(off_type(-1));
    const off_type size = static_cast<off_type>(data_.size());
    off_type base = 0;
    if (dir == std::ios_base::cur) {
        base = static_cast<off_type>(gptr() - eback());
    } else if (dir == std::ios_base::end) {
        base = size;
    }
    const off_type target = base + off;
    if (target < 0 || target > size) return pos_type(off_type(-1));
    setg(eback(), eback() + target, egptr());
    return pos_type(target);
}

MemoryBuffer::pos_type MemoryBuffer::seekpos(pos_type pos, std::ios_base::openmode which) {
    return seekoff(off_type(pos), std::ios_base::beg, which);
}

std::streamsize MemoryBuffer::showmanyc() {
    const std::streamsize left = egptr() - gptr();
    return left > 0 ? left : -1;
}

ifstream::ifstream() : std::istream(nullptr) {}

ifstream::ifstream(const std::filesystem::path& path, std::ios_base::openmode mode) : std::istream(nullptr) {
    open(path, mode);
}

ifstream::~ifstream() = default;

void ifstream::open(const std::filesystem::path& path, std::ios_base::openmode mode) {
    close();
    Hit hit;
    if (packedHitNoThrow(path, hit) && hit.info.kind == Provider::Kind::File) {
        std::string error;
        try {
#if defined(_WIN32)
            if ((mode & std::ios_base::binary) == 0) {
                // Modo texto: como std::ifstream en Windows, "\r\n" se lee "\n".
                std::string text;
                if (hit.provider->read(
                        hit.relative,
                        [&text](std::size_t size) {
                            text.resize(size);
                            return text.data();
                        },
                        &error)) {
                    std::size_t w = 0;
                    for (std::size_t r = 0; r < text.size(); ++r) {
                        if (text[r] == '\r' && r + 1 < text.size() && text[r + 1] == '\n') continue;
                        text[w++] = text[r];
                    }
                    text.resize(w);
                    packed_ = std::make_unique<MemoryBuffer>(std::move(text));
                }
            } else
#endif
            {
                packed_ = hit.provider->open(hit.relative, &error);
            }
        } catch (const std::exception&) {
            packed_.reset();
        }
        if (!packed_) {
            std::istream::rdbuf(&file_);
            setstate(std::ios_base::failbit);
            return;
        }
        std::istream::rdbuf(packed_.get());
        if ((mode & std::ios_base::ate) != 0) seekg(0, std::ios_base::end);
        return;
    }
    std::istream::rdbuf(&file_);
    if (file_.open(path, mode | std::ios_base::in) == nullptr) setstate(std::ios_base::failbit);
}

bool ifstream::is_open() const { return packed_ != nullptr || file_.is_open(); }

void ifstream::close() {
    std::istream::rdbuf(&file_);
    packed_.reset();
    if (file_.is_open()) file_.close();
}

// --- Recorrer carpetas -------------------------------------------------------------

bool directory_entry::exists() const {
    if (on_disk_) return disk_.exists();
    return kind_ != Provider::Kind::None;
}

bool directory_entry::exists(std::error_code& ec) const noexcept {
    if (on_disk_) return disk_.exists(ec);
    ec.clear();
    return kind_ != Provider::Kind::None;
}

bool directory_entry::is_regular_file() const {
    if (on_disk_) return disk_.is_regular_file();
    return kind_ == Provider::Kind::File;
}

bool directory_entry::is_regular_file(std::error_code& ec) const noexcept {
    if (on_disk_) return disk_.is_regular_file(ec);
    ec.clear();
    return kind_ == Provider::Kind::File;
}

bool directory_entry::is_directory() const {
    if (on_disk_) return disk_.is_directory();
    return kind_ == Provider::Kind::Directory;
}

bool directory_entry::is_directory(std::error_code& ec) const noexcept {
    if (on_disk_) return disk_.is_directory(ec);
    ec.clear();
    return kind_ == Provider::Kind::Directory;
}

bool directory_entry::is_symlink() const { return on_disk_ && disk_.is_symlink(); }

bool directory_entry::is_symlink(std::error_code& ec) const noexcept {
    if (on_disk_) return disk_.is_symlink(ec);
    ec.clear();
    return false;
}

std::uintmax_t directory_entry::file_size() const {
    if (on_disk_) return disk_.file_size();
    if (kind_ != Provider::Kind::File) throwError("file_size", path_, std::errc::is_a_directory);
    return size_;
}

std::uintmax_t directory_entry::file_size(std::error_code& ec) const noexcept {
    if (on_disk_) return disk_.file_size(ec);
    ec.clear();
    if (kind_ != Provider::Kind::File) {
        ec = std::make_error_code(std::errc::is_a_directory);
        return static_cast<std::uintmax_t>(-1);
    }
    return size_;
}

std::filesystem::file_time_type directory_entry::last_write_time() const {
    if (on_disk_) return disk_.last_write_time();
    return time_;
}

std::filesystem::file_time_type directory_entry::last_write_time(std::error_code& ec) const noexcept {
    if (on_disk_) return disk_.last_write_time(ec);
    ec.clear();
    return time_;
}

std::filesystem::file_status directory_entry::status() const {
    if (on_disk_) return disk_.status();
    return statusOf(kind_);
}

std::filesystem::file_status directory_entry::status(std::error_code& ec) const noexcept {
    if (on_disk_) return disk_.status(ec);
    ec.clear();
    return statusOf(kind_);
}

struct directory_iterator::State {
    // Fuera de lo montado: el del disco, tal cual (perezoso).
    bool lazy = false;
    std::filesystem::directory_iterator disk;
    directory_entry current;
    // Dentro: lo del paquete y despues lo del disco que no este en el.
    std::vector<directory_entry> entries;
    std::size_t index = 0;
};

directory_iterator::directory_iterator(const std::filesystem::path& path) {
    start(path, std::filesystem::directory_options::none, nullptr);
}

directory_iterator::directory_iterator(const std::filesystem::path& path, std::error_code& ec) {
    start(path, std::filesystem::directory_options::none, &ec);
}

directory_iterator::directory_iterator(const std::filesystem::path& path, std::filesystem::directory_options options) {
    start(path, options, nullptr);
}

directory_iterator::directory_iterator(const std::filesystem::path& path, std::filesystem::directory_options options,
                                       std::error_code& ec) {
    start(path, options, &ec);
}

void directory_iterator::start(const std::filesystem::path& path, std::filesystem::directory_options options,
                               std::error_code* ec) {
    if (ec != nullptr) ec->clear();
    std::shared_ptr<Provider> provider;
    std::string relative;
    if (!resolve(path, provider, relative)) {
        auto state = std::make_shared<State>();
        state->lazy = true;
        if (ec != nullptr) {
            state->disk = std::filesystem::directory_iterator(path, options, *ec);
            if (*ec) return;
        } else {
            state->disk = std::filesystem::directory_iterator(path, options);
        }
        if (state->disk == std::filesystem::directory_iterator()) return;
        state->current = directory_entry(*state->disk);
        state_ = std::move(state);
        return;
    }
    std::vector<Provider::Child> children;
    Provider::Info info;
    bool packed_dir = false;
    try {
        info = provider->stat(relative);
        packed_dir = info.kind == Provider::Kind::Directory && provider->list(relative, children);
    } catch (const std::exception&) {
        packed_dir = false;
    }
    std::error_code disk_ec;
    std::filesystem::directory_iterator disk(path, options, disk_ec);
    if (!packed_dir && disk_ec) {
        if (info.kind == Provider::Kind::File) disk_ec = std::make_error_code(std::errc::not_a_directory);
        if (ec != nullptr) {
            *ec = disk_ec;
            return;
        }
        throw std::filesystem::filesystem_error("directory_iterator::directory_iterator", path, disk_ec);
    }
    auto state = std::make_shared<State>();
    std::unordered_set<std::string> seen;
    if (packed_dir) {
        const std::filesystem::file_time_type time = provider->time();
        state->entries.reserve(children.size());
        for (const Provider::Child& child : children) {
            directory_entry entry;
            entry.path_ = path / fromUtf8(child.name);
            entry.kind_ = child.kind;
            entry.size_ = child.size;
            entry.time_ = time;
            seen.insert(foldCase(child.name));
            state->entries.push_back(std::move(entry));
        }
    }
    if (!disk_ec) {
        for (; disk != std::filesystem::directory_iterator(); disk.increment(disk_ec)) {
            if (disk_ec) break;
            std::string name;
            try {
                name = foldCase(utf8(disk->path().filename()));
            } catch (const std::exception&) {
                continue;
            }
            if (seen.count(name) != 0) continue;
            state->entries.emplace_back(*disk);
        }
    }
    if (state->entries.empty()) return;
    state_ = std::move(state);
}

const directory_entry& directory_iterator::operator*() const {
    return state_->lazy ? state_->current : state_->entries[state_->index];
}

directory_iterator& directory_iterator::operator++() {
    std::error_code ec;
    increment(ec);
    if (ec) throw std::filesystem::filesystem_error("directory_iterator::operator++", ec);
    return *this;
}

directory_iterator& directory_iterator::increment(std::error_code& ec) {
    ec.clear();
    if (!state_) return *this;
    if (state_->lazy) {
        state_->disk.increment(ec);
        if (ec || state_->disk == std::filesystem::directory_iterator()) {
            state_.reset();
        } else {
            state_->current = directory_entry(*state_->disk);
        }
        return *this;
    }
    if (++state_->index >= state_->entries.size()) state_.reset();
    return *this;
}

struct recursive_directory_iterator::State {
    std::filesystem::directory_options options = std::filesystem::directory_options::none;
    // Nada montado por aqui: el del disco, tal cual.
    bool lazy = false;
    std::filesystem::recursive_directory_iterator disk;
    directory_entry current;
    // Con algo montado: una pila de directory_iterator.
    std::vector<directory_iterator> stack;
    bool pending = true;
};

recursive_directory_iterator::recursive_directory_iterator(const std::filesystem::path& path) {
    start(path, std::filesystem::directory_options::none, nullptr);
}

recursive_directory_iterator::recursive_directory_iterator(const std::filesystem::path& path, std::error_code& ec) {
    start(path, std::filesystem::directory_options::none, &ec);
}

recursive_directory_iterator::recursive_directory_iterator(const std::filesystem::path& path,
                                                           std::filesystem::directory_options options) {
    start(path, options, nullptr);
}

recursive_directory_iterator::recursive_directory_iterator(const std::filesystem::path& path,
                                                           std::filesystem::directory_options options,
                                                           std::error_code& ec) {
    start(path, options, &ec);
}

void recursive_directory_iterator::start(const std::filesystem::path& path, std::filesystem::directory_options options,
                                         std::error_code* ec) {
    if (ec != nullptr) ec->clear();
    auto state = std::make_shared<State>();
    state->options = options;
    bool generic = false;
    try {
        generic = touchesMount(path);
    } catch (const std::exception&) {
        generic = false;
    }
    if (!generic) {
        state->lazy = true;
        if (ec != nullptr) {
            state->disk = std::filesystem::recursive_directory_iterator(path, options, *ec);
            if (*ec) return;
        } else {
            state->disk = std::filesystem::recursive_directory_iterator(path, options);
        }
        if (state->disk == std::filesystem::recursive_directory_iterator()) return;
        state->current = directory_entry(*state->disk);
        state_ = std::move(state);
        return;
    }
    directory_iterator first;
    if (ec != nullptr) {
        first = directory_iterator(path, options, *ec);
        if (*ec) return;
    } else {
        first = directory_iterator(path, options);
    }
    if (first == directory_iterator()) return;
    state->stack.push_back(std::move(first));
    state_ = std::move(state);
}

const directory_entry& recursive_directory_iterator::operator*() const {
    return state_->lazy ? state_->current : *state_->stack.back();
}

recursive_directory_iterator& recursive_directory_iterator::operator++() {
    std::error_code ec;
    increment(ec);
    if (ec) throw std::filesystem::filesystem_error("recursive_directory_iterator::operator++", ec);
    return *this;
}

recursive_directory_iterator& recursive_directory_iterator::increment(std::error_code& ec) {
    ec.clear();
    if (!state_) return *this;
    State& s = *state_;
    if (s.lazy) {
        s.disk.increment(ec);
        if (ec || s.disk == std::filesystem::recursive_directory_iterator()) {
            state_.reset();
        } else {
            s.current = directory_entry(*s.disk);
        }
        return *this;
    }
    if (s.pending) {
        const directory_entry& current = *s.stack.back();
        std::error_code entry_ec;
        bool dive = current.is_directory(entry_ec) && !entry_ec;
        if (dive && (s.options & std::filesystem::directory_options::follow_directory_symlink) ==
                        std::filesystem::directory_options::none) {
            std::error_code link_ec;
            if (current.is_symlink(link_ec)) dive = false;
        }
        if (dive) {
            // Una carpeta que no se puede abrir (permisos) se salta.
            std::error_code child_ec;
            directory_iterator child(current.path(), s.options, child_ec);
            if (!child_ec && child != directory_iterator()) {
                s.stack.push_back(std::move(child));
                return *this;
            }
        }
    }
    s.pending = true;
    std::error_code step_ec;
    s.stack.back().increment(step_ec);
    while (s.stack.back() == directory_iterator()) {
        s.stack.pop_back();
        if (s.stack.empty()) {
            state_.reset();
            return *this;
        }
        s.stack.back().increment(step_ec);
    }
    return *this;
}

int recursive_directory_iterator::depth() const {
    if (!state_) return 0;
    return state_->lazy ? state_->disk.depth() : static_cast<int>(state_->stack.size()) - 1;
}

bool recursive_directory_iterator::recursion_pending() const {
    if (!state_) return false;
    return state_->lazy ? state_->disk.recursion_pending() : state_->pending;
}

void recursive_directory_iterator::disable_recursion_pending() {
    if (!state_) return;
    if (state_->lazy) {
        state_->disk.disable_recursion_pending();
    } else {
        state_->pending = false;
    }
}

void recursive_directory_iterator::pop() {
    std::error_code ec;
    pop(ec);
    if (ec) throw std::filesystem::filesystem_error("recursive_directory_iterator::pop", ec);
}

void recursive_directory_iterator::pop(std::error_code& ec) {
    ec.clear();
    if (!state_) return;
    State& s = *state_;
    if (s.lazy) {
        s.disk.pop(ec);
        if (ec || s.disk == std::filesystem::recursive_directory_iterator()) {
            state_.reset();
        } else {
            s.current = directory_entry(*s.disk);
        }
        return;
    }
    s.pending = true;
    s.stack.pop_back();
    while (!s.stack.empty()) {
        std::error_code step_ec;
        s.stack.back().increment(step_ec);
        if (s.stack.back() != directory_iterator()) return;
        s.stack.pop_back();
    }
    state_.reset();
}

}  // namespace cramion::vfs
