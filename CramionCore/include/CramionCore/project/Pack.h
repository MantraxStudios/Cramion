#ifndef CRAMION_PROJECT_PACK_H
#define CRAMION_PROJECT_PACK_H

// Paquetes .crpack: los assets del juego exportado en un solo archivo binario,
// cada uno comprimido con zstd (con checksum).
//
//   "CRPK" u32 version  u32 archivos  u64 posicion del indice
//   datos: un frame zstd por archivo
//   indice: por archivo  u16 largo + ruta UTF-8 (relativa, con '/'),
//           u64 posicion, u64 comprimido, u64 original
//   sumas (3.0, justo despues del indice; los lectores de antes no la
//   leen): "CRPX" u32 version(1) u32 tamano de bloque u32 archivos,
//           por archivo (en el orden del indice) u64 XXH64 del original y
//           un u64 XXH64 por cada bloque del original,
//           u64 XXH64 del indice y de todo lo anterior de la extension
//
// El juego lo descomprime una vez (extractPack) en una carpeta local y lo
// reutiliza mientras el paquete no cambie (packId). Al descomprimir se
// comprueba cada bloque con su suma (ROADMAP 3.5). La carpeta lleva un
// manifiesto (ruta, tamano, fecha y XXH64 de cada archivo) que el juego
// mira al arrancar (checkPackFolder, barato: solo recorre la carpeta) para
// volver a sacar del paquete lo que falte o haya cambiado (repairPackFolder).

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace cramion::project {

struct PackInput {
    std::filesystem::path source;  // archivo en disco
    std::string path;              // ruta dentro del paquete ("Assets/Models/coche.fbx")
    // Nivel de zstd de esta entrada (0 = el de writePack). Los videos van a 1:
    // ya vienen comprimidos y zstd guarda en bruto los bloques que no ganan.
    // No cambia el formato: los .crpack antiguos se siguen leyendo igual.
    int level = 0;
};

struct PackEntry {
    std::string path;
    std::uint64_t offset = 0;
    std::uint64_t compressed = 0;
    std::uint64_t size = 0;
    // Sumas (extension CRPX). hash_block = 0: paquete de antes, sin sumas
    // (solo el checksum de zstd). Si no, el tamano de bloque, el XXH64 del
    // archivo y el de cada bloque del original.
    std::uint32_t hash_block = 0;
    std::uint64_t hash = 0;
    std::vector<std::uint64_t> block_hashes;
};

// Progreso: bytes originales procesados y archivo actual. Devolver false cancela.
using PackProgress = std::function<bool(std::uint64_t done, const std::string& current)>;

// level: 1 (rapido) .. 19 (pequeno), para las entradas con PackInput::level
// = 0. Escribe a un temporal y lo renombra.
bool writePack(const std::filesystem::path& file, const std::vector<PackInput>& inputs, int level,
               const PackProgress& progress, std::string* error);

// `base`/`length`: el paquete esta dentro de otro archivo (Android: dentro
// del APK, sin copiarlo fuera) desde `base` y con `length` bytes (0 = hasta
// el final).
bool readPackIndex(const std::filesystem::path& file, std::vector<PackEntry>& entries, std::string* error,
                   std::uint64_t base = 0, std::uint64_t length = 0);

// Descomprime todo en `folder` (verifica los checksums). Rutas con ".." o
// absolutas se rechazan.
// Descomprime en paralelo (un hilo por nucleo); `progress` se llama siempre
// desde el hilo que llama (puede dibujar una pantalla de carga).
bool extractPack(const std::filesystem::path& file, const std::filesystem::path& folder,
                 const PackProgress& progress, std::string* error, std::uint64_t base = 0, std::uint64_t length = 0);

// Un solo archivo del paquete, descomprimido en memoria (el manifiesto de un
// DataPack sin extraer lo demas). false si no esta o esta danado.
bool readPackFile(const std::filesystem::path& file, const std::string& path, std::string& data,
                  std::string* error);

// Identificador del contenido (hash del indice y el tamano): cambia si el
// paquete cambia.
std::string packId(const std::filesystem::path& file);

// --- Integridad (ROADMAP 3.5) ---------------------------------------------------

// XXH64 (semilla 0 por defecto), de una vez o por trozos.
std::uint64_t xxh64(const void* data, std::size_t size, std::uint64_t seed = 0);
class Xxh64 {
public:
    explicit Xxh64(std::uint64_t seed = 0) { reset(seed); }
    void reset(std::uint64_t seed = 0);
    void update(const void* data, std::size_t size);
    std::uint64_t digest() const;

private:
    std::uint64_t v_[4] = {};
    std::uint64_t seed_ = 0;
    std::uint64_t total_ = 0;
    unsigned char buffer_[32] = {};
    std::size_t buffered_ = 0;
};

// Carpeta descomprimida de un paquete (la del juego exportado): lleva
// .crpack_id (el id del paquete, packId) y .crpack_manifest (ruta, tamano,
// fecha y XXH64 de cada archivo, escrito al descomprimir).
enum class PackCheck : int {
    None = 0,   // solo el id (como antes de la 3.0)
    Quick = 1,  // ademas, tamano y fecha de cada archivo contra el manifiesto (recorre la carpeta, no lee nada)
    Full = 2,   // ademas, el XXH64 de cada archivo (lee todo)
};
// "none", "quick" (o vacio) y "full", como en game.ini (verify_assets=).
PackCheck packCheckFromText(const std::string& text);
struct PackFolderCheck {
    bool full = false;                // descomprimir entera (otro paquete, sin id o sin manifiesto)
    std::vector<std::string> repair;  // archivos que faltan o cambiaron: sacarlos otra vez del paquete
    std::uint64_t repair_bytes = 0;   // lo que ocupan (para la barra de progreso)
};
PackFolderCheck checkPackFolder(const std::filesystem::path& folder, const std::string& id, PackCheck check);
struct PackUnpack {
    // Lo que ya estaba igual (la misma huella en el manifiesto de antes, y el archivo sin
    // tocar) no se vuelve a sacar: una actualizacion del juego solo descomprime lo que
    // cambio. false: todo otra vez (verify_assets=full, que no se fia de tamanos y fechas).
    bool keep = true;
    // Opcional. Se llama una vez, desde el hilo que llama, en cuanto estan en su sitio el
    // proyecto y sus ajustes (lo de la raiz y ProjectSettings/, que sale lo primero): con eso
    // ya se puede ir abriendo el juego mientras sale lo demas.
    std::function<void()> settings_ready;
    std::uint64_t unpacked = 0;  // (resultado) bytes descomprimidos, sin los que ya estaban
};
// Deja en `folder` el paquete entero, y nada mas, y escribe el manifiesto y, al final, el
// id. El progreso cuenta lo que ya estaba como hecho.
bool extractPackFolder(const std::filesystem::path& file, const std::filesystem::path& folder, const std::string& id,
                       const PackProgress& progress, std::string* error, std::uint64_t base = 0,
                       std::uint64_t length = 0, PackUnpack* how = nullptr);
// Vuelve a sacar del paquete esas rutas (las de checkPackFolder) y
// actualiza el manifiesto. Si falla a medias, la siguiente comprobacion las
// vuelve a ver cambiadas.
bool repairPackFolder(const std::filesystem::path& file, const std::filesystem::path& folder,
                      const std::vector<std::string>& paths, const PackProgress& progress, std::string* error,
                      std::uint64_t base = 0, std::uint64_t length = 0);

}  // namespace cramion::project

#endif  // CRAMION_PROJECT_PACK_H
