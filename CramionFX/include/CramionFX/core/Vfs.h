#ifndef CRAMIONFX_CORE_VFS_H
#define CRAMIONFX_CORE_VFS_H

// Capa de archivos virtual (3.1, ROADMAP 3.5 ".crpack descomprimido entero al
// primer arranque"): el juego exportado lee sus assets directamente del
// .crpack, sin sacarlos todos a disco. Una carpeta "montada" (la de siempre,
// %LOCALAPPDATA%/Cramion/Games/<Juego>) existe para el motor aunque sus
// archivos esten dentro del paquete. Todo lo que lee assets del juego usa
// estas funciones en vez de std::ifstream / std::filesystem, con los mismos
// nombres y el mismo comportamiento que las de la biblioteca estandar:
//
//   vfs::ifstream in(ruta, std::ios::binary);         // como std::ifstream
//   vfs::exists(ruta, ec), vfs::is_regular_file, vfs::is_directory,
//   vfs::file_size, vfs::last_write_time, vfs::status, vfs::is_empty
//   for (const auto& e : vfs::directory_iterator(carpeta, ec)) ...
//   vfs::recursive_directory_iterator(carpeta, opciones, ec)
//   vfs::readFile(ruta, bytes)                         // entero, de una vez
//   vfs::localPath(ruta)                               // un archivo de verdad
//
// Sin nada montado (el editor, un proyecto sin paquete, el modo extraer) son
// las de siempre: van directas al disco. Con un paquete montado, lo que esta
// dentro de su carpeta se busca primero en el paquete y despues en el disco
// (lo que el juego escribe alli en marcha: DataPacks, caches). Las escrituras
// (std::ofstream, create_directories...) van siempre al disco. Todo se puede
// usar desde cualquier hilo.
//
// Lo que necesita un archivo de verdad (una libreria que solo acepta rutas,
// el decodificador de video del sistema) pide localPath: del paquete se saca
// ese archivo (verificado) a la misma ruta en disco y se reutiliza mientras
// el paquete no cambie.
//
// El paquete lo pone CramionCore (project/PackMount.h): aqui solo esta el
// contrato (Provider) para que lo usen tambien los cargadores de CramionFX
// (imagenes, texturas comprimidas, LUT, calcas...).

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <istream>
#include <iterator>
#include <memory>
#include <streambuf>
#include <string>
#include <system_error>
#include <vector>

namespace cramion::vfs {

// --- Lo montado ----------------------------------------------------------------

// Lo que hay montado en una carpeta. Las rutas `relative` llegan
// normalizadas: UTF-8, con '/', sin "." ni "..", sin '/' al principio ni al
// final ("" = la propia carpeta) y, en Windows, en minusculas (foldCase: el
// disco de Windows no distingue mayusculas y el juego tampoco debe).
class Provider {
public:
    enum class Kind : std::uint8_t { None = 0, File = 1, Directory = 2 };
    struct Info {
        Kind kind = Kind::None;
        std::uint64_t size = 0;
    };
    struct Child {
        std::string name;  // UTF-8, tal como esta en el paquete
        Kind kind = Kind::None;
        std::uint64_t size = 0;
    };
    // Reserva `size` bytes donde dejar el archivo entero (readFile).
    using Allocate = std::function<char*(std::size_t size)>;

    virtual ~Provider() = default;
    virtual Info stat(const std::string& relative) const = 0;
    // Lo que hay dentro de una carpeta (sin repetir). false si no es carpeta.
    virtual bool list(const std::string& relative, std::vector<Child>& out) const = 0;
    // El archivo entero (verificado).
    virtual bool read(const std::string& relative, const Allocate& allocate, std::string* error) const = 0;
    // Para leer por trozos y buscar (seekg): nullptr si no se pudo.
    virtual std::unique_ptr<std::streambuf> open(const std::string& relative, std::string* error) const = 0;
    // Un archivo de verdad con el mismo contenido (vacio si no se pudo).
    virtual std::filesystem::path localFile(const std::string& relative, std::string* error) const = 0;
    // Fecha de lo montado (la del paquete): cambia si el paquete cambia.
    virtual std::filesystem::file_time_type time() const = 0;
};

// Monta `provider` en `folder` (absoluta). Varias a la vez: manda la mas
// interior. Desmontar no espera a quien este leyendo (cada lectura se queda
// con su Provider hasta acabar).
bool mount(const std::filesystem::path& folder, std::shared_ptr<Provider> provider);
bool unmount(const std::filesystem::path& folder);
void unmountAll();
std::size_t mountCount();
// El Provider de una ruta y su ruta dentro (normalizada), si cae dentro de
// algo montado (exista o no alli).
bool resolve(const std::filesystem::path& path, std::shared_ptr<Provider>& provider, std::string& relative);
// Sale del paquete (y no del disco)?
bool packed(const std::filesystem::path& path);

// Minusculas (ASCII y Latin-1) en Windows; tal cual en el resto.
std::string foldCase(std::string text);

// --- Como std::filesystem ------------------------------------------------------

bool exists(const std::filesystem::path& path);
bool exists(const std::filesystem::path& path, std::error_code& ec) noexcept;
bool is_regular_file(const std::filesystem::path& path);
bool is_regular_file(const std::filesystem::path& path, std::error_code& ec) noexcept;
bool is_directory(const std::filesystem::path& path);
bool is_directory(const std::filesystem::path& path, std::error_code& ec) noexcept;
bool is_empty(const std::filesystem::path& path);
bool is_empty(const std::filesystem::path& path, std::error_code& ec) noexcept;
std::uintmax_t file_size(const std::filesystem::path& path);
std::uintmax_t file_size(const std::filesystem::path& path, std::error_code& ec) noexcept;
std::filesystem::file_time_type last_write_time(const std::filesystem::path& path);
std::filesystem::file_time_type last_write_time(const std::filesystem::path& path, std::error_code& ec) noexcept;
std::filesystem::file_status status(const std::filesystem::path& path);
std::filesystem::file_status status(const std::filesystem::path& path, std::error_code& ec) noexcept;
// Como std::filesystem::equivalent (que pide que los dos existan en disco):
// lo del paquete es lo mismo si es la misma ruta dentro del mismo montaje.
bool equivalent(const std::filesystem::path& a, const std::filesystem::path& b, std::error_code& ec) noexcept;
// Con un file_status ya leido (vfs::status): las de siempre.
inline bool exists(std::filesystem::file_status s) noexcept { return std::filesystem::exists(s); }
inline bool is_regular_file(std::filesystem::file_status s) noexcept { return std::filesystem::is_regular_file(s); }
inline bool is_directory(std::filesystem::file_status s) noexcept { return std::filesystem::is_directory(s); }

// --- Leer ------------------------------------------------------------------------

// El archivo entero. `error` (opcional) dice por que no.
bool readFile(const std::filesystem::path& path, std::string& out, std::string* error = nullptr);
bool readFile(const std::filesystem::path& path, std::vector<std::uint8_t>& out, std::string* error = nullptr);
bool readFile(const std::filesystem::path& path, std::vector<char>& out, std::string* error = nullptr);

// Un archivo de verdad: el mismo si esta en disco; si sale del paquete, su
// copia en disco (se saca la primera vez, verificada). Vacio si no existe o
// no se pudo sacar.
std::filesystem::path localPath(const std::filesystem::path& path, std::string* error = nullptr);

// Un streambuf sobre bytes en memoria (de solo lectura, se puede buscar).
class MemoryBuffer : public std::streambuf {
public:
    explicit MemoryBuffer(std::string data);
    const std::string& data() const { return data_; }

protected:
    pos_type seekoff(off_type off, std::ios_base::seekdir dir, std::ios_base::openmode which) override;
    pos_type seekpos(pos_type pos, std::ios_base::openmode which) override;
    std::streamsize showmanyc() override;

private:
    std::string data_;
};

// Como std::ifstream (solo lectura): del paquete si la ruta esta montada, si
// no del disco. Sin std::ios::binary, en Windows los "\r\n" del paquete se
// leen como "\n" (lo mismo que hace std::ifstream en modo texto).
class ifstream : public std::istream {
public:
    ifstream();
    explicit ifstream(const std::filesystem::path& path, std::ios_base::openmode mode = std::ios_base::in);
    ~ifstream() override;
    ifstream(const ifstream&) = delete;
    ifstream& operator=(const ifstream&) = delete;

    void open(const std::filesystem::path& path, std::ios_base::openmode mode = std::ios_base::in);
    bool is_open() const;
    void close();

private:
    std::filebuf file_;
    std::unique_ptr<std::streambuf> packed_;
};

// --- Recorrer carpetas -------------------------------------------------------------

class directory_entry {
public:
    directory_entry() = default;
    explicit directory_entry(const std::filesystem::directory_entry& disk) : path_(disk.path()), disk_(disk), on_disk_(true) {}

    const std::filesystem::path& path() const noexcept { return path_; }
    operator const std::filesystem::path&() const noexcept { return path_; }

    bool exists() const;
    bool exists(std::error_code& ec) const noexcept;
    bool is_regular_file() const;
    bool is_regular_file(std::error_code& ec) const noexcept;
    bool is_directory() const;
    bool is_directory(std::error_code& ec) const noexcept;
    bool is_symlink() const;
    bool is_symlink(std::error_code& ec) const noexcept;
    std::uintmax_t file_size() const;
    std::uintmax_t file_size(std::error_code& ec) const noexcept;
    std::filesystem::file_time_type last_write_time() const;
    std::filesystem::file_time_type last_write_time(std::error_code& ec) const noexcept;
    std::filesystem::file_status status() const;
    std::filesystem::file_status status(std::error_code& ec) const noexcept;
    void refresh() {}
    void refresh(std::error_code& ec) noexcept { ec.clear(); }

private:
    friend class directory_iterator;
    std::filesystem::path path_;
    std::filesystem::directory_entry disk_;  // si on_disk_
    bool on_disk_ = false;
    Provider::Kind kind_ = Provider::Kind::None;  // si no
    std::uint64_t size_ = 0;
    std::filesystem::file_time_type time_{};
};

class directory_iterator {
public:
    using iterator_category = std::input_iterator_tag;
    using value_type = directory_entry;
    using difference_type = std::ptrdiff_t;
    using pointer = const directory_entry*;
    using reference = const directory_entry&;

    directory_iterator() noexcept = default;
    explicit directory_iterator(const std::filesystem::path& path);
    directory_iterator(const std::filesystem::path& path, std::error_code& ec);
    directory_iterator(const std::filesystem::path& path, std::filesystem::directory_options options);
    directory_iterator(const std::filesystem::path& path, std::filesystem::directory_options options,
                       std::error_code& ec);

    const directory_entry& operator*() const;
    const directory_entry* operator->() const { return &**this; }
    directory_iterator& operator++();
    directory_iterator& increment(std::error_code& ec);
    bool operator==(const directory_iterator& other) const noexcept { return state_ == other.state_; }
    bool operator!=(const directory_iterator& other) const noexcept { return state_ != other.state_; }

private:
    struct State;
    void start(const std::filesystem::path& path, std::filesystem::directory_options options, std::error_code* ec);
    std::shared_ptr<State> state_;  // nullptr = el final
};
inline directory_iterator begin(directory_iterator it) noexcept { return it; }
inline directory_iterator end(const directory_iterator&) noexcept { return directory_iterator(); }

class recursive_directory_iterator {
public:
    using iterator_category = std::input_iterator_tag;
    using value_type = directory_entry;
    using difference_type = std::ptrdiff_t;
    using pointer = const directory_entry*;
    using reference = const directory_entry&;

    recursive_directory_iterator() noexcept = default;
    explicit recursive_directory_iterator(const std::filesystem::path& path);
    recursive_directory_iterator(const std::filesystem::path& path, std::error_code& ec);
    recursive_directory_iterator(const std::filesystem::path& path, std::filesystem::directory_options options);
    recursive_directory_iterator(const std::filesystem::path& path, std::filesystem::directory_options options,
                                 std::error_code& ec);

    const directory_entry& operator*() const;
    const directory_entry* operator->() const { return &**this; }
    recursive_directory_iterator& operator++();
    recursive_directory_iterator& increment(std::error_code& ec);
    int depth() const;
    bool recursion_pending() const;
    void disable_recursion_pending();
    void pop();
    void pop(std::error_code& ec);
    bool operator==(const recursive_directory_iterator& other) const noexcept { return state_ == other.state_; }
    bool operator!=(const recursive_directory_iterator& other) const noexcept { return state_ != other.state_; }

private:
    struct State;
    void start(const std::filesystem::path& path, std::filesystem::directory_options options, std::error_code* ec);
    std::shared_ptr<State> state_;  // nullptr = el final
};
inline recursive_directory_iterator begin(recursive_directory_iterator it) noexcept { return it; }
inline recursive_directory_iterator end(const recursive_directory_iterator&) noexcept {
    return recursive_directory_iterator();
}

}  // namespace cramion::vfs

#endif  // CRAMIONFX_CORE_VFS_H
