#ifndef CRAMION_EDITOR_ASSET_GRAPH_H
#define CRAMION_EDITOR_ASSET_GRAPH_H

// Estado del grafo de dependencias de los assets en el editor
// (EditorAssetGraph.cpp, tanda 3.0 "v3-assets"). Lo usan tambien la ventana
// de borrar (EditorProject.cpp) y la exportacion (EditorExport.cpp).

#include <CramionCore/asset/AssetDependencies.h>
#include <CramionCore/jobs/JobSystem.h>

#include <cstdint>
#include <filesystem>
#include <future>
#include <memory>
#include <string>
#include <vector>

namespace cramion::asset {
struct TextureData;
}

namespace cramion::editor {

// Lo que se calcula una vez al pedir borrar (antes la ventana recorria las
// carpetas en cada frame).
struct DeletePlan {
    std::vector<std::filesystem::path> paths;             // para que rutas se calculo
    std::size_t files_inside = 0;                         // archivos dentro de las carpetas
    std::vector<std::filesystem::path> companions;        // el .h de un .cpp (y al reves)
    std::vector<assets::ExternalReference> references;    // quien de fuera usa lo que se borra
    std::vector<assets::ExternalReference> with_companions;  // lo mismo borrando tambien los .h/.cpp
    bool graph_ready = false;                             // false: aun no se sabe quien lo usa
    std::uint64_t graph_version = 0;                      // la del grafo con que se calculo
};

struct AssetGraphState {
    std::filesystem::path root;        // Assets/ del proyecto de este grafo
    std::filesystem::path cache_file;  // Library/AssetDependencies.json

    // El de ahora: solo se cambia entero (los hilos trabajan sobre copias).
    std::shared_ptr<const assets::AssetDependencyGraph> graph;
    // Un trabajo en el hilo de disco: construir (al abrir o al refrescar todo)
    // o poner al dia las rutas que aviso el vigilante.
    jobs::JobHandle job;
    std::shared_ptr<assets::AssetDependencyGraph> result;
    bool job_full = false;
    bool rebuild_wanted = true;
    bool first = true;  // la primera construccion: cuenta lo cambiado con el editor cerrado
    std::vector<std::filesystem::path> pending;  // rutas avisadas que esperan su turno
    bool hold = false;  // freshAssetGraph recoge lo terminado sin lanzar nada nuevo
    // La cache en disco: la version del grafo que tiene guardada.
    std::uint64_t saved_version = 0;
    double save_after = 0.0;
    jobs::JobHandle save_job;
    std::uint64_t saving_version = 0;

    // Lo que cambio con el editor cerrado (al abrir el proyecto).
    assets::DependencyChanges opened_changes;

    // Ventana Referencias de assets (menu del Proyecto > Buscar referencias).
    bool show = false;
    bool focus = false;
    std::string target;  // relativa a Assets
    std::uint64_t view_version = 0;
    std::vector<assets::AssetDependency> uses;
    std::vector<assets::AssetDependency> used_by;
    std::vector<std::string> missing;
    std::size_t closure_files = 0;
    std::uint64_t closure_bytes = 0;
    std::string filter;

    // Borrar.
    DeletePlan delete_plan;

    // Exportar solo lo usado: vista previa de la configuracion (Configuraciones de compilacion).
    std::string export_preview;
    std::uint64_t export_preview_version = 0;

    // Git LFS: si hay repositorio y git-lfs (se mira una vez, en otro hilo).
    struct LfsLock {
        std::string path;  // relativa a la raiz del repositorio, con '/'
        std::string owner;
        std::string id;
    };
    struct LfsResult {
        int code = 0;
        std::string output;
        bool list = false;  // salida de `git lfs locks --json`
        std::string root;   // `git rev-parse --show-toplevel` (la comprobacion)
    };
    int lfs = -1;  // -1 sin mirar, 0 no hay, 1 si
    std::future<LfsResult> lfs_check;
    std::filesystem::path repo_root;
    std::vector<LfsLock> locks;
    bool locks_known = false;
    std::future<LfsResult> lfs_job;
    std::string lfs_job_name;
};

// Exportar solo lo usado: quita de `textures` (las de los materiales, que se
// comprimen a TextureCache/ del paquete) las de los archivos de Assets que no
// van en `used_files`. Las recetas (crpack:, varios mapas en una) se quedan.
void keepUsedTextures(std::vector<asset::TextureData>& textures, const std::filesystem::path& assets_root,
                      const std::vector<std::filesystem::path>& used_files);

}  // namespace cramion::editor

#endif  // CRAMION_EDITOR_ASSET_GRAPH_H
