// cramion_pack_tool: exporta un proyecto para Windows sin abrir el editor,
// con el mismo paquete que Archivo > Exportar juego (ExportPack.cpp): el
// .crproj, Assets, ProjectSettings, los lotes estaticos y las texturas ya
// comprimidas de la cache del proyecto. Para medir y probar el juego
// exportado (3.1, paquete sin descomprimir) desde una consola.
//
//   cramion_pack_tool <proyecto> <carpeta> [opciones]
//
//   --name <Juego>        nombre del juego (por defecto, el de la
//                         configuracion de compilacion o el del proyecto)
//   --player <carpeta>    donde estan CramionPlayer.exe, shaders/ y las DLL
//                         (por defecto, la de esta herramienta)
//   --scripts <dll>       los scripts de C++ compilados (scripts/game_scripts.dll)
//   --scene <ruta>        escena inicial (dentro de Assets); por defecto la
//                         de la configuracion o la del proyecto
//   --level <n>           nivel de zstd (6, como el editor)
//   --no-batching         sin static batching
//   --no-textures         sin las texturas comprimidas (TextureCache/)
//   --no-lods             sin los niveles de detalle ya hechos (LodCache/)
//   --pack-only           solo Game/<Juego>.crpack y game.ini (sin copiar el reproductor)
//   --ini <linea>         una linea mas para game.ini (por ejemplo pack_mode=extraer)
//
//   cramion_pack_tool --unpack <archivo.crpack> <carpeta>     saca lo que lleva un paquete
//
// Sale <carpeta>/<Juego>/<Juego>.exe con Game/<Juego>.crpack, como la
// exportacion del editor. Usa (y completa) la cache de texturas del proyecto
// (Library/Cache/Textures) y deja los lotes en Library/ExportCache: igual
// que el editor, no toca nada mas del proyecto.

#include "BuildConfig.h"
#include "ExportPack.h"

#include <CramionCore/asset/AssetDatabase.h>
#include <CramionCore/asset/AssetManager.h>
#include <CramionCore/ecs/RenderSync.h>
#include <CramionCore/project/Pack.h>
#include <CramionCore/project/Project.h>
#include <CramionFX/asset/LodCache.h>
#include <CramionFX/asset/Meshlets.h>
#include <CramionFX/vk/ShaderCompiler.h>
#include <CramionFX/asset/TextureCompression.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#endif

using namespace cramion;

namespace {

std::string utf8(const std::filesystem::path& path) {
    const std::u8string text = path.u8string();
    return std::string(text.begin(), text.end());
}

std::filesystem::path fromUtf8(const std::string& text) { return std::filesystem::path(std::u8string(text.begin(), text.end())); }

std::filesystem::path exeFolder() {
#if defined(_WIN32)
    wchar_t buffer[MAX_PATH * 4];
    const DWORD n = GetModuleFileNameW(nullptr, buffer, static_cast<DWORD>(std::size(buffer)));
    return std::filesystem::path(std::wstring(buffer, n)).parent_path();
#else
    return std::filesystem::canonical("/proc/self/exe").parent_path();
#endif
}

std::string safeName(std::string name) {
    for (char& c : name) {
        if (c == '<' || c == '>' || c == ':' || c == '"' || c == '/' || c == '\\' || c == '|' || c == '?' || c == '*') c = '_';
    }
    return name.empty() ? std::string("Juego") : name;
}

bool copyFile(const std::filesystem::path& from, const std::filesystem::path& to) {
    std::error_code e;
    std::filesystem::create_directories(to.parent_path(), e);
    std::filesystem::copy_file(from, to, std::filesystem::copy_options::overwrite_existing, e);
    if (e) std::cerr << "No se pudo copiar " << utf8(from) << ": " << e.message() << '\n';
    return !e;
}

void usage() {
    std::cerr << "Uso: cramion_pack_tool <proyecto> <carpeta> [--name <Juego>] [--player <carpeta>] [--scripts <dll>]\n"
                 "                         [--scene <ruta>] [--level <n>] [--no-batching] [--no-textures] [--no-lods] [--pack-only]\n"
                 "                         [--ini <linea>]\n"
                 "     cramion_pack_tool --unpack <archivo.crpack> <carpeta>\n";
}

// --unpack: los archivos de un paquete, a una carpeta (lo que ya hubiera en ella se queda).
int unpack(const std::filesystem::path& pack, const std::filesystem::path& folder) {
    const auto started = std::chrono::steady_clock::now();
    std::vector<project::PackEntry> entries;
    std::string error;
    if (!project::readPackIndex(pack, entries, &error) || !project::extractPack(pack, folder, {}, &error)) {
        std::cerr << error << '\n';
        return 1;
    }
    std::uint64_t bytes = 0;
    for (const project::PackEntry& e : entries) bytes += e.size;
    std::cout << entries.size() << " archivos, " << (bytes >> 20) << " MB en "
              << std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count() << " s\n";
    return 0;
}

}  // namespace

#if defined(_WIN32)
int wmain(int argc, wchar_t** wargv) {
    SetConsoleOutputCP(CP_UTF8);
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i) args.push_back(utf8(std::filesystem::path(wargv[i])));
#else
int main(int argc, char** argv) {
    std::vector<std::string> args(argv + 1, argv + argc);
#endif
    if (args.size() == 3 && args[0] == "--unpack") return unpack(fromUtf8(args[1]), fromUtf8(args[2]));
    std::vector<std::string> positional;
    std::string name;
    std::string scene;
    std::filesystem::path player = exeFolder();
    std::filesystem::path scripts;
    std::vector<std::string> extra_ini;
    int level = 6;
    bool batching = true;
    bool textures = true;
    bool lods = true;
    bool pack_only = false;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string& a = args[i];
        const bool has_value = i + 1 < args.size();
        if (a == "--name" && has_value) {
            name = args[++i];
        } else if (a == "--player" && has_value) {
            player = fromUtf8(args[++i]);
        } else if (a == "--scripts" && has_value) {
            scripts = fromUtf8(args[++i]);
        } else if (a == "--scene" && has_value) {
            scene = args[++i];
        } else if (a == "--level" && has_value) {
            level = std::atoi(args[++i].c_str());
        } else if (a == "--ini" && has_value) {
            extra_ini.push_back(args[++i]);
        } else if (a == "--no-batching") {
            batching = false;
        } else if (a == "--no-textures") {
            textures = false;
        } else if (a == "--no-lods") {
            lods = false;
        } else if (a == "--pack-only") {
            pack_only = true;
        } else if (!a.empty() && a[0] == '-') {
            usage();
            return 2;
        } else {
            positional.push_back(a);
        }
    }
    if (positional.size() != 2) {
        usage();
        return 2;
    }
    const auto started = std::chrono::steady_clock::now();
    const std::optional<project::ProjectInfo> info = project::openProject(fromUtf8(positional[0]));
    if (!info) {
        std::cerr << "No es un proyecto de Cramion: " << positional[0] << '\n';
        return 1;
    }
    editor::BuildConfigs configs = editor::loadBuildConfigs(info->settingsFolder() / "BuildConfigs.json");
    const editor::BuildConfig config = configs.current();
    if (name.empty()) name = config.game_name.empty() ? info->name : config.game_name;
    const std::string game_name = safeName(name);
    const std::filesystem::path target = fromUtf8(positional[1]) / fromUtf8(game_name);
    const std::filesystem::path game = target / "Game";

    // Base de assets, gestor y cache de texturas: como el editor al abrir el proyecto.
    assets::AssetDatabase database;
    database.open(info->assetsFolder());
    assets::AssetManager manager(database);
    manager.setCacheFolder(info->libraryFolder() / "Cache");
    asset::setTextureCacheFolder(info->libraryFolder() / "Cache" / "Textures");
    asset::setLodCacheFolder(info->libraryFolder() / "Cache" / "Lods");
    asset::setMeshletCacheFolder(info->libraryFolder() / "Cache" / "Meshlets");
    gfx::shaders::setSpirvCacheFolder(info->libraryFolder() / "Cache" / "Spirv");

    // Escena inicial: --scene, la de la configuracion o la del proyecto.
    std::filesystem::path first_scene;
    if (!scene.empty()) {
        first_scene = info->assetsFolder() / fromUtf8(scene);
    } else if (const Uuid chosen = Uuid::parse(config.startup_scene); chosen.valid() && database.find(chosen)) {
        first_scene = database.find(chosen)->path;
    } else if (info->startup_scene.valid() && database.find(info->startup_scene)) {
        first_scene = database.find(info->startup_scene)->path;
    }
    if (first_scene.empty()) {
        std::cerr << "El proyecto no tiene escena inicial: usa --scene <ruta dentro de Assets>\n";
        return 1;
    }
    std::error_code e;
    std::string scene_relative = utf8(std::filesystem::relative(first_scene, info->assetsFolder(), e));
    for (char& c : scene_relative) {
        if (c == '\\') c = '/';
    }

    // El reproductor, sus shaders y DLL, el banner y los scripts (lo que
    // copia el editor para Windows).
    if (!pack_only) {
#if defined(_WIN32)
        const char* player_name = "CramionPlayer.exe";
        const std::string exe_name = game_name + ".exe";
#else
        const char* player_name = "CramionPlayer";
        const std::string exe_name = game_name;
#endif
        if (!std::filesystem::exists(player / player_name)) {
            std::cerr << "Falta " << player_name << " en " << utf8(player) << " (usa --player)\n";
            return 1;
        }
        bool ok = copyFile(player / player_name, target / fromUtf8(exe_name));
        for (auto it = std::filesystem::recursive_directory_iterator(player / "shaders", e);
             !e && it != std::filesystem::recursive_directory_iterator(); it.increment(e)) {
            std::error_code fe;
            if (it->is_regular_file(fe)) {
                ok = copyFile(it->path(), target / "shaders" / std::filesystem::relative(it->path(), player / "shaders", fe)) && ok;
            }
        }
        for (std::filesystem::directory_iterator it(player, e); !e && it != std::filesystem::directory_iterator(); it.increment(e)) {
            std::error_code fe;
            const std::filesystem::path& file = it->path();
            if (it->is_regular_file(fe) && (file.extension() == ".dll" || file.extension() == ".so")) {
                ok = copyFile(file, target / file.filename()) && ok;
            }
        }
        if (std::filesystem::exists(player / "player_banner.png")) ok = copyFile(player / "player_banner.png", game / "banner.png") && ok;
        if (!scripts.empty()) {
#if defined(_WIN32)
            ok = copyFile(player / "CramionScriptHost.exe", target / "CramionScriptHost.exe") && ok;
            ok = copyFile(scripts, target / "scripts" / "game_scripts.dll") && ok;
#else
            ok = copyFile(player / "CramionScriptHost", target / "CramionScriptHost") && ok;
            ok = copyFile(scripts, target / "scripts" / "game_scripts.so") && ok;
#endif
        }
        if (!ok) return 1;
    }

    // El paquete: lo mismo que el hilo de la exportacion.
    editor::ExportPackJob job;
    job.pack_file = game / fromUtf8(game_name + ".crpack");
    job.assets_root = info->assetsFolder();
    job.level = level;
    job.static_batching = batching && config.static_batching;
    job.batch_cache = info->libraryFolder() / "ExportCache" / "StaticBatches";
    job.compress_textures = textures && asset::textureCacheWritable();
    job.ship_lods = lods;
    std::atomic<std::uint64_t> done{0};
    std::atomic<std::uint64_t> total{0};
    std::atomic<bool> cancel{false};
    job.done = &done;
    job.total = &total;
    job.cancel = &cancel;
    std::string last;
    job.status = [&](const std::string& what) {
        // Una linea por fase (no por archivo): "Comprimiendo texturas: X" ->
        // "Comprimiendo texturas", "Comprimiendo Assets/..." -> "Comprimiendo".
        std::string phase = what.substr(0, what.find_first_of(":("));
        if (const std::size_t slash = phase.find_first_of("/\\"); slash != std::string::npos) {
            const std::size_t space = phase.rfind(' ', slash);
            phase.resize(space == std::string::npos ? slash : space);
        }
        while (!phase.empty() && phase.back() == ' ') phase.pop_back();
        if (phase != last) {
            last = phase;
            std::cout << "[Paquete] " << phase << std::endl;
        }
    };
    total += editor::collectProjectPack(info->file, info->assetsFolder(), info->settingsFolder(), nullptr, job.pack,
                                        config.script_sources);
    // Como el editor: con Directo, si un script lee por su cuenta la carpeta de
    // datos del juego, se exporta con Extraer (exportPackMode).
    const editor::ExportPackMode pack_read = editor::exportPackMode(config.pack_mode, info->assetsFolder(), config.loose_files);
    if (!pack_read.warning.empty()) std::cout << "[Paquete] " << pack_read.warning << std::endl;
    if (job.compress_textures) {
        ecs::RenderSync sync(manager);
        job.material_textures = sync.materialTextureSources();
    }
    std::filesystem::create_directories(game, e);
    if (!editor::buildExportPack(job)) {
        std::cerr << "No se pudo escribir el paquete: " << job.error << '\n';
        return 1;
    }
    // game.ini como el editor (la linea build= cambia en cada exportacion).
    std::string ini = "scene=" + scene_relative + "\n" + editor::buildConfigIni(config, name) + pack_read.ini;
    ini += "build=" + std::to_string(std::chrono::system_clock::now().time_since_epoch().count()) + "\n";
    for (const std::string& line : extra_ini) ini += line + "\n";
    std::ofstream(game / "game.ini") << ini;  // en modo texto, como el editor

    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    std::printf("[Paquete] %s: %zu archivos, %.1f MB (%.1f MB sin comprimir), %.1f s\n", utf8(job.pack_file).c_str(),
                job.pack.size(), static_cast<double>(std::filesystem::file_size(job.pack_file, e)) / 1048576.0,
                static_cast<double>(total.load()) / 1048576.0, seconds);
    if (!job.batch_summary.empty()) std::printf("[Paquete] Static batching:%s\n", job.batch_summary.c_str());
    return 0;
}
