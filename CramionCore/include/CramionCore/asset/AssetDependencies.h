#ifndef CRAMION_CORE_ASSET_DEPENDENCIES_H
#define CRAMION_CORE_ASSET_DEPENDENCIES_H

// Grafo de dependencias de los assets de un proyecto (ROADMAP 3.2), como el
// Reference Viewer de UE5 o AssetDatabase.GetDependencies de Unity:
//
//   - que usa cada archivo de Assets/ (dependencias directas) y quien lo usa
//     (indice inverso), por ruta y, si es un asset con UUID, por UUID;
//   - incremental: el vigilante de carpetas dice que rutas cambiaron y solo
//     esas se vuelven a leer (scanPaths en un hilo de disco, apply en el
//     principal, sin disco);
//   - con cache (Library/AssetDependencies.json): al abrir el proyecto solo
//     se leen los archivos cuya fecha o tamano cambio; lo que cambio con el
//     editor cerrado queda en changesSinceCache().
//
// Las referencias se sacan del contenido (como DataPack::collectDependencies,
// del que sale este codigo):
//   Uuid       el UUID de un asset en un JSON (escena -> prefab, modelo,
//              material, cielo, clip, animator...; prefab -> ...)
//   Path       su ruta dentro de Assets entre comillas ("Audio/golpe.wav",
//              texturas de los .crmat y del terreno, imagenes de UI, scripts,
//              Visual Scripts, .crshader, videos, sprites, .crterrain...)
//   Name       solo el nombre de una escena, prefab o dialogo ("Nivel2"):
//              heuristica (Scene.load("Nivel2"), Dialogue.start("Mercader"));
//              las claves de los JSON no cuentan
//   Folder     una carpeta con '/' (o con datos de mundo dentro: teselas de
//              TerrainGrid, celdas): todo lo de dentro
//   Companion  hermanos por convencion: <escena>.crbake/.crrefl/.crnav, su
//              carpeta <escena>.cells, <prefab>.crgraph (Blueprint),
//              <archivo>.meta y <modelo>.crdata.crclipmeta
//   Code       literales de los scripts de C++ y sus #include (heuristica)
//   Source     el original (FBX, glTF...) de un .crdata si esta en Assets:
//              hace falta para reimportar, no para el juego
//
// Nada de esto cambia ningun archivo: solo lee.

#include "CramionCore/Uuid.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace cramion::assets {

class AssetDatabase;

enum class DependencyKind : std::uint8_t {
    Uuid = 0,
    Path = 1,
    Name = 2,
    Folder = 3,
    Companion = 4,
    Code = 5,
    Source = 6,
};
// "uuid", "ruta", "nombre"... (para la interfaz y el MCP).
const char* dependencyKindName(DependencyKind kind);

// Una arista del grafo (en un sentido u otro): la otra punta y como se encontro.
struct AssetDependency {
    std::string path;  // relativa a Assets con '/', como la guarda el editor
    DependencyKind kind = DependencyKind::Path;
};

// Lo que se sabe de un archivo de Assets.
struct AssetNode {
    std::string path;          // relativa a Assets con '/'
    Uuid uuid{};               // si es un asset con UUID (segun la AssetDatabase)
    std::uint64_t size = 0;
    std::int64_t stamp = 0;    // fecha de modificacion (file_time_type, en su unidad)
    std::uint64_t hash = 0;    // de los archivos de texto leidos (0 = sin calcular)
    bool scanned = false;      // se leyo su contenido (texto, cabecera de .crdata...)
    std::vector<AssetDependency> dependencies;  // directas, sin repetidos
    std::vector<std::string> missing;           // rutas a archivos que no existen (referencias rotas)
};

// Una referencia leida de un archivo, sin resolver (lo que se guarda en la cache).
struct RawReference {
    DependencyKind kind = DependencyKind::Path;  // Uuid, Path, Code o Source
    std::string text;  // el UUID, la ruta candidata (relativa, con '/') o el original
};

// Un archivo leido (cualquier hilo).
struct DependencyFileScan {
    std::string path;  // relativa a Assets con '/'
    std::uint64_t size = 0;
    std::int64_t stamp = 0;
    std::uint64_t hash = 0;
    bool scanned = false;
    std::vector<RawReference> refs;
};

// Lo leido para unas rutas (scanPaths): los archivos que hay ahora dentro de
// cada una (lo que habia y ya no aparece se borra al aplicarlo).
struct DependencyPathScan {
    std::vector<std::string> roots;  // relativas (vacia = Assets entero)
    std::vector<DependencyFileScan> files;
};

// Lo que cambio (rutas relativas a Assets).
struct DependencyChanges {
    std::vector<std::string> added;
    std::vector<std::string> removed;
    std::vector<std::string> modified;  // otra fecha o tamano (y otro contenido si se sabe)
    bool any() const { return !added.empty() || !removed.empty() || !modified.empty(); }
};

// UUID -> archivo de cada asset (lo da la AssetDatabase; se copia para
// construir el grafo en otro hilo).
using AssetUuidList = std::vector<std::pair<Uuid, std::filesystem::path>>;
AssetUuidList assetUuidList(const AssetDatabase& database);

// Alguien de fuera usa algo que se va a borrar.
struct ExternalReference {
    std::string user;    // quien lo usa (relativa)
    std::string target;  // lo que se borra (relativa)
    DependencyKind kind = DependencyKind::Path;
};

class AssetDependencyGraph {
public:
    struct Stats {
        std::size_t files = 0;    // archivos en el grafo
        std::size_t read = 0;     // leidos en la ultima construccion (el resto, de la cache)
        std::size_t cached = 0;   // tomados de la cache
        std::size_t edges = 0;    // dependencias directas
        std::size_t missing = 0;  // referencias rotas
        double milliseconds = 0.0;
    };

    // --- Construir (cualquier hilo: no toca nada compartido) ---
    // Recorre `assets_root` entero. Con `cache_file`, lo que tenga la misma
    // fecha y tamano no se vuelve a leer, y changesSinceCache() dice que
    // cambio desde que se guardo (el editor cerrado).
    void build(const std::filesystem::path& assets_root, const AssetUuidList& uuids,
               const std::filesystem::path& cache_file = {});
    void build(const std::filesystem::path& assets_root, const AssetDatabase& database,
               const std::filesystem::path& cache_file = {});
    void clear();
    bool ready() const { return !root_.empty(); }
    const std::filesystem::path& root() const { return root_; }

    // --- Incremental ---
    // Lee del disco las rutas pedidas (archivos o carpetas, recursivo; relativas
    // a la raiz o absolutas dentro de ella). Cualquier hilo.
    static DependencyPathScan scanPaths(const std::filesystem::path& assets_root,
                                        const std::vector<std::filesystem::path>& paths);
    // Lo pone en el grafo (sin disco) y resuelve otra vez. `uuids`: los de
    // ahora (la base de datos ya actualizada).
    DependencyChanges apply(const DependencyPathScan& scan, const AssetUuidList& uuids);
    DependencyChanges apply(const DependencyPathScan& scan, const AssetDatabase& database);
    // Leer y aplicar a la vez (pruebas, herramientas de consola).
    DependencyChanges update(const std::vector<std::filesystem::path>& paths, const AssetDatabase& database) {
        return apply(scanPaths(root_, paths), database);
    }
    // Lo que cambio en disco desde que se leyo (otra fecha o tamano), lo nuevo
    // y lo que ya no esta, sin leer nada (rutas absolutas para scanPaths). Para
    // no fiarse del vigilante justo antes de exportar: lo recien guardado aun
    // no lo ha avisado. `ok` = false si no se pudo recorrer Assets entero.
    std::vector<std::filesystem::path> changedOnDisk(bool* ok = nullptr) const;

    // --- Cache ---
    bool saveCache(const std::filesystem::path& file) const;
    // Cambio algo desde la ultima vez que se guardo la cache.
    bool dirty() const { return dirty_; }
    void markSaved() { dirty_ = false; }
    // Lo que cambio desde la cache (solo despues de build con cache).
    const DependencyChanges& changesSinceCache() const { return since_cache_; }

    // --- Consultas (rutas relativas a Assets con '/' o absolutas dentro) ---
    // Normaliza una ruta (absoluta o relativa) a la relativa con '/'. Vacia si
    // esta fuera de Assets.
    std::string relative(const std::filesystem::path& path) const;
    const AssetNode* node(const std::string& relative) const;
    const AssetNode* node(const Uuid& uuid) const;
    // Directas: lo que usa y quien lo usa (ordenadas por ruta).
    std::vector<AssetDependency> dependencies(const std::string& relative) const;
    std::vector<AssetDependency> references(const std::string& relative) const;
    // Lo que usa, recursivo (sin los originales Source salvo que se pidan).
    std::vector<std::string> dependenciesRecursive(const std::vector<std::string>& roots, bool include_sources = false) const;
    // Borrado seguro: los archivos de fuera de `deleting` (archivos o carpetas)
    // que usan algo de dentro.
    std::vector<ExternalReference> externalReferences(const std::vector<std::string>& deleting) const;
    // Los archivos que hay dentro de una carpeta (o el archivo, si lo es).
    std::vector<std::string> filesUnder(const std::string& relative) const;
    bool isFolder(const std::string& relative) const;
    std::size_t fileCount() const { return nodes_.size(); }
    const std::vector<AssetNode>& nodes() const { return nodes_; }
    const Stats& stats() const { return stats_; }
    // Sube con cada cambio (el editor rehace sus vistas solo si cambia).
    std::uint64_t version() const { return version_; }

    // Lo que nombra un texto de fuera de Assets (ProjectSettings, el archivo
    // del proyecto...) o un literal suelto: UUIDs y rutas como en un JSON
    // (`code`: como en un script de C++). `missing`: rutas que no existen.
    std::vector<AssetDependency> resolveText(const std::string& text, bool code = false,
                                             std::vector<std::string>* missing = nullptr) const;

private:
    using Edges = std::map<std::size_t, DependencyKind>;  // destino -> la mas fuerte
    static constexpr std::size_t kNoNode = static_cast<std::size_t>(-1);

    std::filesystem::path root_;
    std::vector<AssetNode> nodes_;                          // ordenados por clave
    std::vector<std::vector<RawReference>> raw_;            // las de cada nodo
    std::vector<std::string> keys_;                         // clave de cada nodo (pathKey)
    std::unordered_map<std::string, std::size_t> by_key_;
    std::unordered_map<Uuid, std::size_t> by_uuid_;
    std::vector<std::vector<std::pair<std::size_t, DependencyKind>>> inverse_;
    std::unordered_set<std::string> folders_;               // claves de las carpetas con algo dentro
    std::unordered_set<std::string> data_folders_;          // con .crterrain o .crcell dentro
    std::unordered_map<std::string, std::vector<std::size_t>> by_stem_;  // escenas y prefabs por nombre
    DependencyChanges since_cache_;
    Stats stats_;
    bool dirty_ = false;
    std::uint64_t version_ = 0;

    void setNodes(std::vector<DependencyFileScan> files);
    void resolve(const AssetUuidList& uuids);
    std::size_t find(const std::string& key) const;
    void addEdge(Edges& edges, std::size_t self, std::size_t to, DependencyKind kind) const;
    void addFolderEdges(Edges& edges, std::size_t self, const std::string& folder_key, DependencyKind kind) const;
    bool resolveCandidate(Edges& edges, std::size_t self, const std::string& candidate, DependencyKind kind) const;
    void resolveReference(Edges& edges, std::size_t self, const std::string& folder, const RawReference& ref,
                          std::vector<std::string>* missing) const;
};

// --- Exportar solo lo que se usa (ROADMAP 3.5) ---

// Carpetas que el juego lee enteras por su nombre y siempre van: Resources
// (a cualquier profundidad, como en Unity) y, en la raiz de Assets, Mods,
// TexturePacks y Presets.
bool alwaysExportedFolder(const std::string& relative);

struct ExportRoots {
    // Escenas de la compilacion (relativas a Assets, absolutas o UUID). Vacia =
    // todas las del proyecto.
    std::vector<std::string> scenes;
    // Lista explicita: archivos o carpetas que van siempre (relativas a Assets).
    std::vector<std::string> always;
    // Las rutas que aparecen como literales en los scripts de C++ y en los
    // Visual Scripts (.crgraph) son raices (heuristica: lo que cargan por ruta).
    bool code_literals = true;
    // Los scripts de C++ van siempre (se compilan todos juntos; son pequenos).
    bool include_code = true;
    // Archivos de fuera de Assets que nombran assets (ProjectSettings/*.json,
    // el .crproj): lo que nombran va siempre (iconos de la interfaz tactil,
    // fuentes, la escena inicial...). Ver exportSettingsFiles().
    std::vector<std::filesystem::path> settings_files;
    // Lo que el reproductor carga por un nombre fijo (engineConventionFiles):
    // va si existe; si no, no se avisa (no todos los juegos lo tienen).
    bool engine_files = true;
};

// Los ajustes que pueden nombrar assets que usa el juego, para
// ExportRoots::settings_files: el archivo del proyecto y los textos de
// ProjectSettings/ (tambien Localization/), menos los del editor que nombran
// assets de todo el proyecto: BuildConfigs.json (las escenas y la lista
// Siempre de TODAS las configuraciones; las de la que se exporta van aparte),
// ModelMaterials.json (los materiales de cada modelo importado: el editor ya
// los pone en las instancias y el juego no lo lee), Packages.json, los
// favoritos del Proyecto y las vistas guardadas del editor.
std::vector<std::filesystem::path> exportSettingsFiles(const std::filesystem::path& settings_folder,
                                                       const std::filesystem::path& project_file = {});

// Archivos de Assets que el reproductor carga por un nombre fijo, sin que
// nada los nombre (la interfaz tactil de PlayerMain.cpp: la fuente y las
// piezas de UI/Pixel). Relativos a Assets.
const std::vector<std::string>& engineConventionFiles();

struct ExportSelection {
    std::vector<std::string> roots;     // raices usadas (para el informe)
    std::vector<std::string> included;  // relativas, ordenadas
    std::vector<std::string> excluded;  // relativas, ordenadas
    std::vector<std::uint64_t> excluded_sizes;  // el tamano de cada una de `excluded`
    std::uint64_t included_bytes = 0;
    std::uint64_t excluded_bytes = 0;
    std::vector<std::string> missing;   // "usuario: ruta" de referencias rotas en lo incluido
    // Escenas de la compilacion o entradas de la lista que ya no estan
    // (renombradas o borradas): no arrastran nada y se avisan en el informe.
    std::vector<std::string> missing_roots;
};

ExportSelection selectUsedAssets(const AssetDependencyGraph& graph, const ExportRoots& roots);
// Informe para el registro de la exportacion (lo excluido, de mayor a menor, y el ahorro).
std::string exportSelectionReport(const ExportSelection& selection, std::size_t max_lines = 60);

// --- Recarga en caliente ---

// Que hay que avisar cuando cambia un archivo de Assets (bits).
enum HotReloadTarget : std::uint32_t {
    kReloadNone = 0,
    kReloadModel = 1u << 0,        // .crdata de un modelo (y sus texturas incrustadas)
    kReloadEnvironment = 1u << 1,  // .crdata de un cielo HDR (skybox)
    kReloadMaterialTexture = 1u << 2,  // imagen usada por un .crmat (o un decal)
    kReloadTerrainLayer = 1u << 3,     // imagen de una capa de terreno
    kReloadSprite = 1u << 4,           // imagen de un sprite o tileset (o sus ajustes)
    kReloadUiImage = 1u << 5,          // imagen de la interfaz del juego
    kReloadShader = 1u << 6,           // .crshader
    kReloadVideo = 1u << 7,
    kReloadPrefab = 1u << 8,
    kReloadTerrainData = 1u << 9,      // .crterrain
    kReloadEffect = 1u << 10,          // .crvfx o algo que usa un efecto
};
// Lo que toca recargar por un archivo cambiado: por su extension y por quien
// lo usa segun el grafo (si una imagen solo la usa un .crmat, no se avisa a
// los sprites). Sin grafo (o si nadie la usa aun): todo lo que podria usarla.
std::uint32_t hotReloadTargets(const std::string& relative, const AssetDependencyGraph* graph);

}  // namespace cramion::assets

#endif  // CRAMION_CORE_ASSET_DEPENDENCIES_H
