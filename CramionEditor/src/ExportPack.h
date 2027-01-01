#ifndef CRAMION_EDITOR_EXPORT_PACK_H
#define CRAMION_EDITOR_EXPORT_PACK_H

// El paquete del juego exportado (Game/<Juego>.crpack): que archivos van y
// lo que se prepara para el (lotes estaticos, texturas comprimidas, texturas
// de movil, shaders de Android) antes de escribirlo. Lo usan la exportacion
// del editor (EditorExport.cpp, en su hilo) y cramion_pack_tool (3.1: el
// mismo paquete sin abrir el editor, para medir y probar el modo directo).

#include <CramionCore/project/Pack.h>
#include <CramionFX/asset/Model.h>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <set>
#include <string>
#include <vector>

namespace cramion::editor {

// La lista base: el .crproj, Assets (entero, o solo `used_assets` si se da:
// "exportar solo lo usado") y ProjectSettings. Con script_sources a false, sin
// el codigo fuente de los scripts (isScriptSource): el juego lleva la DLL.
// Devuelve los bytes que suman.
std::uint64_t collectProjectPack(const std::filesystem::path& project_file, const std::filesystem::path& assets_root,
                                 const std::filesystem::path& settings_folder,
                                 const std::vector<std::filesystem::path>* used_assets,
                                 std::vector<project::PackInput>& pack, bool script_sources = true);

// Es codigo fuente de C++ (.cpp, .cc, .cxx, .h, .hpp, .inl)?
bool isScriptSource(const std::filesystem::path& file);

// Las imagenes que nombran los scripts, las escenas y los prefabs del
// proyecto ("UI/....png"): las de la interfaz en BC7 y, en Android, las
// imagenes sueltas en ASTC/ETC2 (sprites, terreno, VFX, interfaz).
std::set<std::filesystem::path> referencedImages(const std::filesystem::path& assets_root,
                                                 const std::atomic<bool>& cancel);

struct ExportPackJob {
    std::vector<project::PackInput> pack;  // collectProjectPack (y lo que se anade aqui)
    std::filesystem::path pack_file;
    std::filesystem::path assets_root;
    int level = 6;  // zstd
    // Static batching: cada .crscene se combina (copia de la escena + su
    // lote en batch_cache, Library/ExportCache/StaticBatches).
    bool static_batching = true;
    std::filesystem::path batch_cache;
    // Texturas ya comprimidas (BC1/BC7, de la cache del editor) en
    // TextureCache/: las de los materiales (RenderSync::materialTextureSources),
    // las de la interfaz y las de los modelos.
    bool compress_textures = false;
    std::vector<asset::TextureData> material_textures;
    // Los niveles de detalle de cada modelo, ya hechos (CramionFX/asset/LodCache.h),
    // en LodCache/: el juego no los calcula en el PC de quien juega.
    // Y sus meshlets (asset/Meshlets.h), en MeshletCache/.
    bool ship_lods = true;
    // Los shaders de los materiales (.crshader) ya compilados, en SpirvCache/: el juego
    // no los compila al cargar. (Android no tiene compilador y los lleva siempre, al lado
    // de cada archivo.)
    bool ship_shaders = true;
    // Android: texturas de movil (0 nada, 1 ASTC, 2 ASTC + ETC2) y los
    // .crshader compilados a SPIR-V.
    bool android = false;
    int mobile_texture_format = 0;
    std::filesystem::path mobile_cache;
    // Progreso: bytes hechos y total (los de la barra de la exportacion), que
    // se esta haciendo y cancelar.
    std::atomic<std::uint64_t>* done = nullptr;
    std::atomic<std::uint64_t>* total = nullptr;
    const std::atomic<bool>* cancel = nullptr;
    std::function<void(const std::string& what)> status;
    // Salida.
    std::string batch_summary;  // una linea por escena combinada
    std::string error;
};

// Prepara lo que falta (lotes, texturas, shaders) y escribe el paquete.
// false si se cancelo o fallo (`job.error`).
bool buildExportPack(ExportPackJob& job);

// Los scripts de C++ del proyecto que parecen leer por su cuenta la carpeta
// de datos del juego exportado (%LOCALAPPDATA%/Cramion/Games/<juego>): nombran
// "Games" y abren o miran archivos con la biblioteca estandar. En modo directo
// (3.1, Leer el paquete: Directo) esa carpeta no tiene los assets. Rutas
// relativas a Assets, como mucho `limit`.
std::vector<std::string> scriptsReadingGameFolder(const std::filesystem::path& assets_root, std::size_t limit = 3);

// Leer el paquete al exportar (BuildConfig::pack_mode). Con Directo (0) y
// algun script de scriptsReadingGameFolder, el juego se exporta con Extraer
// (como hasta la 3.0): un juego ya publicado cuyos scripts leen esa carpeta
// (Horizonz: el editor de texturas) sigue igual al volver a exportarlo. Con
// los archivos que leen apuntados en `loose` (BuildConfig::loose_files) se
// queda en Directo: el juego saca a disco solo esos. Directo siempre (2) no
// cambia nada (solo avisa); Extraer (1) ya escribe su linea en buildConfigIni.
struct ExportPackMode {
    std::string ini;      // linea mas para game.ini ("pack_mode=extraer\n") o vacia
    std::string warning;  // aviso para el resumen de la exportacion (vacio: nada que decir)
};
ExportPackMode exportPackMode(int pack_mode, const std::filesystem::path& assets_root,
                              const std::vector<std::string>& loose = {});

}  // namespace cramion::editor

#endif  // CRAMION_EDITOR_EXPORT_PACK_H
