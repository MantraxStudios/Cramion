#ifndef CRAMION_PROJECT_PACK_INTERNAL_H
#define CRAMION_PROJECT_PACK_INTERNAL_H

// Lo de Pack.cpp que tambien usa PackMount.cpp (paquete montado, 3.1): no
// es API publica.

#include "CramionCore/project/Pack.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace cramion::project::detail {

std::string utf8(const std::filesystem::path& path);
std::filesystem::path fromUtf8(const std::string& text);

// Al descomprimir: el XXH64 de lo que sale (para el manifiesto) y, si el
// paquete trae sumas, la comprobacion de cada bloque en cuanto se completa
// (un bloque danado para la extraccion ahi, sin esperar al final).
class EntryCheck {
public:
    explicit EntryCheck(const PackEntry& entry) : entry_(entry) {}

    bool add(const char* data, std::size_t n, std::string& error) {
        file_.update(data, n);
        if (entry_.hash_block == 0) return true;
        while (n > 0) {
            const auto take = static_cast<std::size_t>(std::min<std::uint64_t>(n, entry_.hash_block - in_block_));
            block_.update(data, take);
            in_block_ += take;
            data += take;
            n -= take;
            if (in_block_ == entry_.hash_block && !closeBlock(error)) return false;
        }
        return true;
    }

    // Al acabar la entrada: el ultimo bloque y la suma del archivo entero.
    bool finish(std::string& error) {
        if (entry_.hash_block == 0) return true;
        if (in_block_ > 0 && !closeBlock(error)) return false;
        if (next_ != entry_.block_hashes.size() || file_.digest() != entry_.hash) {
            error = "Paquete danado (" + entry_.path + ", suma)";
            return false;
        }
        return true;
    }

    std::uint64_t hash() const { return file_.digest(); }

private:
    bool closeBlock(std::string& error) {
        if (next_ >= entry_.block_hashes.size() || block_.digest() != entry_.block_hashes[next_]) {
            error = "Paquete danado (" + entry_.path + ", bloque " + std::to_string(next_ + 1) + ")";
            return false;
        }
        ++next_;
        block_.reset();
        in_block_ = 0;
        return true;
    }

    const PackEntry& entry_;
    Xxh64 file_;
    Xxh64 block_;
    std::uint64_t in_block_ = 0;
    std::size_t next_ = 0;
};

// Sacar archivos en varios hilos: lo que comparten.
struct PackWork {
    std::atomic<std::size_t> next{0};    // el siguiente por hacer
    std::atomic<std::uint64_t> done{0};  // bytes hechos
    std::atomic<bool> stop{false};       // alguno fallo, o se cancelo: no se cogen mas
    void fail(const std::string& why);   // (se queda el primer fallo)

    // Reparte `jobs` trabajos: cada hilo corre `worker`, que los va cogiendo de `next`. El
    // que llama tambien trabaja, salvo que haya que informar del progreso. false (y
    // `error`): alguno fallo o `progress` lo corto.
    bool run(std::size_t jobs, const std::function<void()>& worker, const PackProgress& progress, std::string* error);

private:
    std::mutex mutex_;
    std::string error_;
};

// Ruta segura dentro del paquete: relativa, sin ".." y UTF-8 bien formado.
bool safeRelative(const std::string& path);

// El manifiesto de una carpeta del paquete (.crpack_manifest): ruta, tamano,
// fecha (reloj del sistema de archivos) y XXH64 de cada archivo.
struct ManifestFile {
    std::string path;  // la del paquete
    std::uint64_t size = 0;
    std::int64_t time = 0;
    std::uint64_t hash = 0;
};
bool readFolderManifest(const std::filesystem::path& folder, std::vector<ManifestFile>& files);
bool writeFolderManifest(const std::filesystem::path& folder, const std::vector<ManifestFile>& files);

// El id del paquete (packId) a partir de su indice y su tamano.
std::string packIdOf(const std::vector<PackEntry>& entries, std::uint64_t file_size);

}  // namespace cramion::project::detail

#endif  // CRAMION_PROJECT_PACK_INTERNAL_H
