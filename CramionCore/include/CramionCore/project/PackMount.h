#ifndef CRAMION_PROJECT_PACK_MOUNT_H
#define CRAMION_PROJECT_PACK_MOUNT_H

// El .crpack del juego exportado leido en su sitio, sin descomprimirlo entero
// (3.1, ROADMAP 3.5). Hasta la 3.0 el juego lo descomprimia todo al primer
// arranque en %LOCALAPPDATA%/Cramion/Games/<Juego> (extractPackFolder) y
// despues leia archivos sueltos: el primer arranque esperaba a descomprimir
// y el disco guardaba el paquete y su copia. Ahora (modo directo) esa misma
// carpeta se monta en la capa de archivos virtual (CramionFX/core/Vfs.h) y
// cada archivo sale del paquete cuando alguien lo lee:
//
//   PackArchive  el paquete abierto: su indice, lecturas con desplazamiento
//                (seguras entre hilos), un archivo entero (un frame zstd,
//                verificado con su XXH64 como al descomprimir) o por trozos
//                (verificado bloque a bloque), y sacar un archivo a disco.
//   PackMount    el vfs::Provider del juego: las rutas de siempre dentro de
//                la carpeta, carpetas, tamanos, y los archivos que necesitan
//                existir de verdad (localFile) sacados a esa carpeta,
//                verificados y reutilizados mientras no cambien en el paquete.
//
// Los scripts de C++ que abren archivos por su cuenta (std::ifstream) no pasan por la capa
// virtual: los que lean asi se dicen al exportar (pack_loose= de game.ini, "Datos;Models/*.bin")
// y se sacan a disco al arrancar (extractLoose). El resto sigue en el paquete.
//
// Modo (CVar pack.Mode, "directo" o "extraer"; game.ini pack_mode=; para
// pruebas CRAMION_PACK_MODE): si montar falla, el juego vuelve solo al modo
// extraer (lo de siempre) y lo dice en el registro; si una lectura falla
// (paquete danado, error de disco), ese archivo se intenta sacar a disco y
// el siguiente arranque usa el modo extraer (packFallbackFile). Los paquetes
// de antes de la 3.0 (sin sumas CRPX) se leen igual, con el checksum de zstd.
//
// La carpeta en modo directo lleva .crpack_direct (el id del paquete) y, si
// se saco algun archivo, .crpack_manifest. Sin .crpack_id: el modo extraer
// la ve como "otro paquete" y la descomprime entera, como siempre.

#include "CramionCore/project/Pack.h"

#include <CramionFX/core/Vfs.h>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <streambuf>
#include <string>
#include <unordered_map>
#include <vector>

namespace cramion::project {

enum class PackMode : int { Direct = 0, Extract = 1 };
// "directo"/"direct" o "extraer"/"extract" (sin mayusculas); otra cosa: `fallback`.
PackMode packModeFromText(const std::string& text, PackMode fallback);
const char* packModeName(PackMode mode);  // "directo" / "extraer"
// La CVar pack.Mode tal como esta ahora.
PackMode packModeSetting();

// pack_loose= de game.ini: archivos y carpetas de Assets, separados por ';'.
std::vector<std::string> packLooseFromText(const std::string& text);
// Si una ruta del paquete ("Assets/Datos/mundo.json") es de alguno de ellos: ese archivo, lo
// de dentro de esa carpeta o, con '*' (cualquier cosa, tambien '/'), lo que encaje. Como el
// disco: en Windows, sin distinguir mayusculas.
bool packLooseMatches(const std::vector<std::string>& loose, const std::string& path);

// Un .crpack abierto para leerlo en su sitio. `base`/`length`: el paquete
// esta dentro de otro archivo (Android: dentro del APK) desde `base`.
class PackArchive : public std::enable_shared_from_this<PackArchive> {
public:
    static std::shared_ptr<PackArchive> open(const std::filesystem::path& file, std::uint64_t base, std::uint64_t length,
                                             std::string* error);
    ~PackArchive();
    PackArchive(const PackArchive&) = delete;
    PackArchive& operator=(const PackArchive&) = delete;

    const std::filesystem::path& file() const { return file_; }
    const std::vector<PackEntry>& entries() const { return entries_; }
    // La entrada de una ruta exacta del paquete ("Assets/x.png"), o nullptr.
    const PackEntry* find(const std::string& path) const;
    // El paquete trae las sumas CRPX (3.0+).
    bool hasSums() const { return has_sums_; }
    std::uint64_t size() const { return size_; }
    std::uint64_t originalBytes() const { return original_bytes_; }
    std::filesystem::file_time_type time() const { return time_; }

    // `size` bytes desde `offset` (relativo al paquete). Seguro entre hilos.
    bool readAt(std::uint64_t offset, void* data, std::size_t size) const;
    // El archivo entero en `out` (entry.size bytes), verificado.
    bool read(const PackEntry& entry, char* out, std::string* error) const;
    bool read(const PackEntry& entry, std::string& out, std::string* error) const;
    // Por trozos (archivos grandes): verificado bloque a bloque; un bloque
    // danado corta la lectura ahi (fin de archivo) y llama a `on_error`.
    std::unique_ptr<std::streambuf> stream(const PackEntry& entry,
                                           std::function<void(const std::string&)> on_error = {}) const;
    // A disco (a un temporal y despues el nombre), verificado. `hash`: el
    // XXH64 de lo escrito.
    bool extract(const PackEntry& entry, const std::filesystem::path& target, std::uint64_t* hash,
                 std::string* error) const;

private:
    PackArchive() = default;
    std::filesystem::path file_;
    std::uint64_t base_ = 0;
    std::uint64_t size_ = 0;
    std::uint64_t original_bytes_ = 0;
    bool has_sums_ = false;
    std::filesystem::file_time_type time_{};
    std::vector<PackEntry> entries_;
    std::unordered_map<std::string, std::size_t> by_path_;
#if defined(_WIN32)
    void* handle_ = nullptr;
#else
    int fd_ = -1;
#endif
};

// El paquete del juego montado en su carpeta (vfs::mount(folder, mount)).
class PackMount final : public vfs::Provider, public std::enable_shared_from_this<PackMount> {
public:
    // Prepara `folder` para el modo directo y crea el montaje (no lo monta
    // en la capa virtual: vfs::mount). Lo descomprimido por el modo extraer
    // se aparta y se borra en segundo plano: no ocupa disco y no se confunde
    // con lo del paquete. Lo que saco a disco otra version del paquete, igual,
    // menos lo que esta lleva sin cambios. nullptr (y `error`) si no se puede
    // (el juego vuelve al modo extraer).
    static std::shared_ptr<PackMount> create(std::shared_ptr<PackArchive> archive, const std::filesystem::path& folder,
                                             const std::string& id, std::string* error);
    PackMount(const PackMount&) = delete;
    PackMount& operator=(const PackMount&) = delete;

    // vfs::Provider
    Info stat(const std::string& relative) const override;
    bool list(const std::string& relative, std::vector<Child>& out) const override;
    bool read(const std::string& relative, const Allocate& allocate, std::string* error) const override;
    std::unique_ptr<std::streambuf> open(const std::string& relative, std::string* error) const override;
    std::filesystem::path localFile(const std::string& relative, std::string* error) const override;
    std::filesystem::file_time_type time() const override { return archive_->time(); }

    const PackArchive& archive() const { return *archive_; }
    const std::filesystem::path& folder() const { return folder_; }
    const std::string& id() const { return id_; }
    std::size_t fileCount() const { return archive_->entries().size(); }
    // Los archivos de `loose` (packLooseMatches), a disco y verificados, como localFile pero
    // todos de una vez y en varios hilos. Lo que ya estaba se queda. false (y `error`):
    // alguno no se pudo, o `progress` lo corto.
    struct Loose {
        std::size_t files = 0;
        std::uint64_t bytes = 0;
        std::uint64_t unpacked = 0;  // bytes sacados ahora
    };
    bool extractLoose(const std::vector<std::string>& loose, const PackProgress& progress, Loose* result,
                      std::string* error) const;
    // Archivos sacados a disco (localFile) y lecturas que fallaron.
    std::size_t localFiles() const;
    std::size_t failures() const { return failures_.load(); }
    // Se llama (desde el hilo que leia) con la ruta del paquete y el error,
    // la primera vez que una lectura falla. Por defecto, al registro y
    // packFallbackFile: el siguiente arranque usa el modo extraer.
    void setFailureHandler(std::function<void(const std::string& path, const std::string& error)> handler);

    // Archivos hasta este tamano (un bloque de las sumas) se leen enteros al
    // abrirlos (vfs::ifstream); los mayores, por trozos: leer solo la
    // cabecera de un modelo grande (la base de assets al arrancar) no
    // descomprime mas que su primer bloque.
    static constexpr std::uint64_t kWholeReadLimit = 1ull << 20;

private:
    PackMount() = default;
    const PackEntry* entry(const std::string& relative) const;
    void fail(const PackEntry& entry, const std::string& error) const;
    // El archivo sacado a disco de una entrada (si ya esta y vale), o sacarlo.
    std::filesystem::path local(const PackEntry& entry, bool create, std::string* error) const;
    // Con local_mutex_ cogido: si ya esta en disco y vale, y el manifiesto de lo que hay.
    bool alreadyLocal(const PackEntry& entry) const;
    void writeLocalManifest() const;

    std::shared_ptr<PackArchive> archive_;
    std::filesystem::path folder_;
    std::string id_;
    std::unordered_map<std::string, std::size_t> files_;              // foldCase(ruta) -> entrada
    std::unordered_map<std::string, std::vector<Child>> directories_;  // foldCase(carpeta) -> lo de dentro

    mutable std::mutex local_mutex_;
    mutable std::unordered_map<std::string, std::uint64_t> local_;  // ruta del paquete -> XXH64 (ya en disco)
    mutable std::atomic<std::size_t> failures_{0};
    mutable std::mutex failure_mutex_;
    std::function<void(const std::string&, const std::string&)> on_failure_;
};

// Junto a la carpeta del juego (<carpeta>.crpack_fallback): el id del
// paquete que fallo en modo directo. Con el mismo id, el juego usa el modo
// extraer; un paquete nuevo vuelve a probar el directo.
std::filesystem::path packFallbackFile(const std::filesystem::path& folder);
bool packFallbackActive(const std::filesystem::path& folder, const std::string& id);
void writePackFallback(const std::filesystem::path& folder, const std::string& id);

// El modo de este juego: la CVar pack.Mode (con lo que diga el
// ProjectSettings/CVars.json del paquete, si se pasa `archive`), game.ini
// (`ini_mode`, pack_mode=), CRAMION_PACK_MODE y el aviso de fallo de la
// carpeta. `reason`: de donde sale (para el registro).
PackMode choosePackMode(const PackArchive* archive, const std::string& ini_mode, const std::filesystem::path& folder,
                        const std::string& id, std::string* reason);

}  // namespace cramion::project

#endif  // CRAMION_PROJECT_PACK_MOUNT_H
