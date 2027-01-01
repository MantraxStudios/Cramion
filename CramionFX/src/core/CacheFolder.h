// Una carpeta con archivos que se pueden volver a hacer (niveles de detalle, SPIR-V...):
// escribirlos sin que nadie lea uno a medias y no dejar que crezca sin limite.
// Interno de CramionFX.
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <vector>

namespace cramion::core {

// Donde vive una cache: la carpeta propia (se lee y se escribe) y la que trae el juego
// exportado (solo se lee; puede estar dentro del .crpack). Vacias = sin ella. Para
// comparar, una variable de entorno las cambia: "0", sin cache; otra cosa, esa carpeta y
// sin la del juego.
class CacheFolders {
public:
    explicit CacheFolders(const char* variable);
    void setOwn(const std::filesystem::path& folder);
    void setShipped(const std::filesystem::path& folder);
    std::filesystem::path own() const;
    std::filesystem::path shipped() const;

private:
    const char* override_ = nullptr;
    mutable std::mutex mutex_;
    std::filesystem::path own_;
    std::filesystem::path shipped_;
};

// El nombre de una clave en una carpeta: <16 cifras><extension>.
std::filesystem::path cacheFileName(const std::filesystem::path& folder, std::uint64_t key, const char* extension);

// El archivo entero (tambien dentro del .crpack). false si no esta o mide menos de
// `least` bytes.
bool readCacheFile(const std::filesystem::path& file, std::size_t least, std::vector<std::uint8_t>& bytes);

// Crea la carpeta si falta. Lo escribe aparte y luego le cambia el nombre: otro programa
// nunca lo ve a medias.
bool writeCacheFile(const std::filesystem::path& file, const std::vector<std::uint8_t>& bytes);

// Usado: trimCacheFolder quita antes los que nadie lee. (Con un dia de margen: no hace
// falta escribir en el disco en cada carga.)
void touchCacheFile(const std::filesystem::path& file);

// Los de extension `extension` no pasan de `limit` bytes entre todos: fuera los que llevan
// mas tiempo sin usarse (`keep`, el recien escrito, se queda).
void trimCacheFolder(const std::filesystem::path& folder, const char* extension, std::uintmax_t limit,
                     const std::filesystem::path& keep);

}  // namespace cramion::core
