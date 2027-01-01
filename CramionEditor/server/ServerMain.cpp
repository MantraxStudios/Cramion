// CramionServer: servidor dedicado sin ventana ni GPU (como el dedicated
// server de Unreal o el "Server Build" de Unity).
//
//   CramionServer.exe [--project <carpeta>] [--scene <Assets/...crscene>]
//                     [--port 7777] [--max-players 16] [--tick 30]
//                     [--scripts <dll>]   (los scripts de C++ que compilo el editor:
//                                          "Jugar en red" lo lanza asi, sin exportar)
//
// Sin --project usa la carpeta Game/ junto al ejecutable (el juego exportado:
// si lleva un .crpack se descomprime en %LOCALAPPDATA%/Cramion/Servers). Carga
// la escena (la de game.ini o la inicial del proyecto), simula la fisica, la
// navegacion y los scripts (de C++ y visuales) a un ritmo fijo, y abre la
// partida en el puerto (Network::host). Los scripts saben que son el servidor
// dedicado con Network::isDedicated(); Network::loadScene cambia de escena.
// Ctrl+C lo cierra ordenadamente (avisa a los jugadores).
// Si se cae, deja un informe (y un minidump en Windows) en la carpeta de datos
// del servidor, Servers/Crashes (ServerCrash.h), y termina sin cuadros.

#include <CramionCore/ai/Crowd.h>
#include <CramionCore/asset/AssetDatabase.h>
#include <CramionCore/asset/AssetManager.h>
#include <CramionFX/asset/LodCache.h>
#include <CramionCore/audio/Audio.h>
#include <CramionCore/cvar/CVar.h>
#include <CramionCore/scripting/GameTime.h>
#include <CramionCore/ecs/Components.h>
#include <CramionCore/ecs/Prefab.h>
#include <CramionCore/ecs/SceneReset.h>
#include <CramionCore/ecs/SceneSerializer.h>
#include <CramionCore/ecs/Tags.h>
#include <CramionCore/ecs/World.h>
#include <CramionCore/fire/Fire.h>
#include <CramionCore/fluid/Fluid.h>
#include <CramionCore/foliage/Foliage.h>
#include <CramionCore/gameplay/Localization.h>
#include <CramionCore/jobs/JobSystem.h>
#include <CramionCore/navigation/Navigation.h>
#include <CramionCore/net/Network.h>
#include <CramionCore/net/NetworkObject.h>
#include <CramionCore/net/WebSocket.h>
#include <CramionCore/physics/PhysicsComponents.h>
#include <CramionCore/physics/PhysicsSettings.h>
#include <CramionCore/physics/PhysicsSystem.h>
#include <CramionCore/project/Pack.h>
#include <CramionCore/project/Project.h>
#include <CramionCore/scripting/CppScripts.h>
#include <CramionCore/video/VideoPlayer.h>
#include <CramionCore/scripting/NativeApi.h>
#include <CramionCore/scripting/Scripting.h>
#include <CramionCore/spline/Spline.h>
#include <CramionCore/terrain/Terrain.h>
#include <CramionCore/terrain/TerrainGrid.h>
#include <CramionCore/ui/UI.h>
#include <CramionCore/voxel/Voxel.h>
#include <CramionCore/water/Water.h>
#include <CramionCore/world/WorldPartition.h>
#include <CramionCore/xr/XrRig.h>

#include "ServerCrash.h"

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <map>
#include <optional>
#include <string>
#include <thread>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>  // CommandLineToArgvW: los argumentos en UTF-8
#endif

using namespace cramion;

namespace {

std::atomic<bool> g_quit{false};

std::filesystem::path path8(const std::string& s) { return std::filesystem::path(std::u8string(s.begin(), s.end())); }

#if defined(_WIN32)
BOOL WINAPI onConsoleEvent(DWORD) {
    g_quit = true;
    return TRUE;
}
#endif
void onSignal(int) { g_quit = true; }

std::string readIniValue(const std::filesystem::path& file, const std::string& key) {
    std::ifstream in(file);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind(key + "=", 0) == 0) return line.substr(key.size() + 1);
    }
    return {};
}

std::filesystem::path exeFolder() {
#if defined(_WIN32)
    wchar_t path[MAX_PATH] = L"";
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    return std::filesystem::path(path).parent_path();
#else
    std::error_code ec;
    return std::filesystem::canonical("/proc/self/exe", ec).parent_path();
#endif
}

std::filesystem::path dataFolder(const std::string& sub) {
    std::filesystem::path base;
#if defined(_WIN32)
    char* local = nullptr;
    std::size_t size = 0;
    if (_dupenv_s(&local, &size, "LOCALAPPDATA") == 0 && local != nullptr) base = local;
    std::free(local);
#else
    if (const char* home = std::getenv("HOME")) base = std::filesystem::path(home) / ".local/share";
#endif
    if (base.empty()) base = std::filesystem::temp_directory_path();
    const std::filesystem::path folder = base / "Cramion" / sub;
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    return folder;
}

// La carpeta del proyecto: la dada, o Game/ (descomprimiendo su .crpack).
std::optional<project::ProjectInfo> openGame(std::filesystem::path folder) {
    std::filesystem::path pack;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(folder, ec); !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
        if (it->path().extension() == ".crpack") pack = it->path();
    }
    if (!pack.empty()) {
        const std::filesystem::path out = dataFolder("Servers") / pack.stem();
        const std::string id = project::packId(pack);
        // Ademas del id, el manifiesto de lo descomprimido (ROADMAP 3.5): lo
        // que falte o haya cambiado se vuelve a sacar del paquete
        // (verify_assets= de game.ini: none, quick o full).
        const project::PackCheck verify = project::packCheckFromText(readIniValue(folder / "game.ini", "verify_assets"));
        const project::PackFolderCheck check = project::checkPackFolder(out, id, verify);
        if (check.full) {
            std::cout << "[Servidor] Descomprimiendo " << pack.filename().string() << "...\n";
            std::string error;
            project::PackUnpack how;
            how.keep = verify != project::PackCheck::Full;
            if (!project::extractPackFolder(pack, out, id, nullptr, &error, 0, 0, &how)) {
                std::cerr << "[Servidor] No se pudo descomprimir: " << error << "\n";
                return std::nullopt;
            }
        } else if (!check.repair.empty()) {
            std::cout << "[Servidor] Assets que faltan o cambiaron: " << check.repair.size()
                      << " (se sacan otra vez del paquete)\n";
            std::string error;
            // Reparar es un extra: si no se puede, se sigue con lo que hay (como
            // antes de la 3.0); el manifiesto no cambia y se intenta otra vez.
            if (!project::repairPackFolder(pack, out, check.repair, nullptr, &error)) {
                std::cerr << "[Servidor] No se pudieron reparar los assets (se sigue con los que hay): " << error << "\n";
            }
        }
        folder = out;
    }
    return project::openProject(folder);
}

}  // namespace

int main(int argc, char** argv) {
#if defined(_WIN32)
    // Los argumentos en UTF-8 (path8): argv llega en la pagina de codigos del
    // sistema y una carpeta con acentos o enes se romperia.
    std::vector<std::string> utf8_args;
    std::vector<char*> utf8_argv;
    {
        int count = 0;
        if (LPWSTR* wide = CommandLineToArgvW(GetCommandLineW(), &count)) {
            for (int i = 0; i < count; ++i) {
                const int n = WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, nullptr, 0, nullptr, nullptr);
                std::string text(static_cast<std::size_t>(std::max(n - 1, 0)), '\0');
                if (n > 1) WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, text.data(), n, nullptr, nullptr);
                utf8_args.push_back(std::move(text));
            }
            LocalFree(wide);
            for (std::string& a : utf8_args) utf8_argv.push_back(a.data());
            utf8_argv.push_back(nullptr);
            argc = count;
            argv = utf8_argv.data();
        }
    }
#endif
    std::filesystem::path project_folder;
    std::string scene_arg;
    int port = 7777;
    int max_players = 16;
    double tick = 30.0;
    int crash_test = -1;  // --crash-test <tipo>: se cae a proposito (prueba del informe)
    std::filesystem::path scripts_arg;  // --scripts <dll>: los scripts de C++ del editor
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        const auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : std::string(); };
        if (a == "--project") project_folder = path8(next());
        else if (a == "--scene") scene_arg = next();
        else if (a == "--port") port = std::atoi(next().c_str());
        else if (a == "--max-players") max_players = std::atoi(next().c_str());
        else if (a == "--tick") tick = std::atof(next().c_str());
        else if (a == "--crash-test") crash_test = std::atoi(next().c_str());
        else if (a == "--scripts") scripts_arg = path8(next());
        else if (a == "--help" || a == "-h") {
            std::cout << "CramionServer [--project <carpeta>] [--scene <Assets/...>] [--port 7777] [--max-players 16] [--tick 30]"
                         " [--scripts <dll>]\n";
            return 0;
        }
    }
    tick = std::clamp(tick, 5.0, 240.0);
    port = std::clamp(port, 1, 65535);
    max_players = std::clamp(max_players, 2, 4096);
#if defined(_WIN32)
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCtrlHandler(&onConsoleEvent, TRUE);
#endif
    std::signal(SIGINT, &onSignal);
    std::signal(SIGTERM, &onSignal);
    // Cierres por error: informe en la carpeta de datos del servidor. El
    // anterior, si lo hubo, se dice al arrancar.
    {
        const std::filesystem::path crash_folder = dataFolder("Servers") / "Crashes";
        server::installServerCrashHandler(crash_folder, "CramionServer");
        if (const std::filesystem::path last = server::takePendingServerCrash(crash_folder, "CramionServer"); !last.empty()) {
            const std::u8string text = last.u8string();
            std::cout << "[Servidor] AVISO: la ultima vez se cerro por un error; informe: "
                      << std::string(text.begin(), text.end()) << "\n";
        }
        if (crash_test >= 0) server::serverTestCrash(crash_test);
    }

    if (project_folder.empty()) project_folder = exeFolder() / "Game";
    const std::optional<project::ProjectInfo> project = openGame(project_folder);
    if (!project) {
        std::cerr << "[Servidor] No hay proyecto en " << project_folder.string() << " (usa --project <carpeta>)\n";
        return 1;
    }
    std::cout << "[Servidor] " << project->name << " | puerto " << port << " | hasta " << max_players << " jugadores | "
              << tick << " ticks/s | " << jobs::workerCount() << " hilos de trabajo\n";
    server::setServerCrashContext("Proyecto", project->name);
    server::setServerCrashContext("Puerto", std::to_string(port));
    server::setServerCrashContext("Jugadores (max)", std::to_string(max_players));
    server::setServerCrashContext("Ticks/s", std::to_string(tick));

    // --- Componentes (los mismos que el juego) ---
    physics::registerPhysicsComponents();
    ecs::registerPrefabComponents();
    terrain::registerTerrainComponents();
    water::registerWaterComponents();
    foliage::registerFoliageComponents();
    fire::registerFireComponents();
    fluid::registerFluidComponents();
    navigation::registerNavigationComponents();
    voxel::registerVoxelComponents();
    audio::registerAudioComponents();
    // Video: solo el componente (las escenas con VideoPlayer cargan); el
    // servidor no decodifica ni crea VideoSystem.
    video::registerVideoComponents();
    scripting::registerScriptComponents();
    ui::registerUiComponents();
    xr::registerXrComponents();
    net::registerNetworkComponents();

    assets::AssetDatabase database;
    database.open(project->assetsFolder());
    assets::AssetManager asset_manager(database);
    asset_manager.setCacheFolder(dataFolder("Servers") / "Cache" / project->name);
    asset::setAutomaticLods(false);  // no dibuja: los modelos son solo para las colisiones
    terrain::TerrainStore terrains;
    terrains.setRoot(project->assetsFolder());

    physics::PhysicsSettings physics_settings;
    physics::loadPhysicsSettings(project->settingsFolder() / "Physics.json", physics_settings);
    physics::setProjectPhysicsSettings(physics_settings);
    std::vector<std::string> tags = ecs::defaultTags();
    ecs::loadTags(project->settingsFolder() / "Tags.json", tags);
    ecs::setProjectTags(tags);
    cvar::Registry::instance().setCheatsAllowed(false);
    cvar::Registry::instance().load(project->settingsFolder() / "CVars.json");

    // Mallas para los colliders: del modelo (sin GPU, sin RenderSync).
    const auto model_data = [&](ecs::Entity entity) -> const asset::ModelData* {
        const ecs::MeshRenderer* mr = entity.tryGet<ecs::MeshRenderer>();
        if (mr == nullptr || !mr->model.valid()) return nullptr;
        const std::shared_ptr<const assets::ModelAsset> model = asset_manager.loadModel(mr->model.uuid);
        if (!model || model->parts.empty()) return nullptr;
        const std::size_t part = static_cast<std::size_t>(std::clamp(mr->part, 0, static_cast<int>(model->parts.size()) - 1));
        return model->parts[part].get();
    };
    physics::PhysicsSystem physics;
    physics.setSettings(physics_settings);
    physics.setAssetManager(&asset_manager);
    physics.setTerrainProvider([&](ecs::Entity entity) -> std::shared_ptr<const terrain::TerrainData> {
        const terrain::Terrain* comp = entity.tryGet<terrain::Terrain>();
        return comp != nullptr ? terrains.get(*comp) : nullptr;
    });
    physics.setMeshProvider(model_data);

    navigation::NavigationSettings nav_settings;
    navigation::loadNavigationSettings(project->settingsFolder() / "Navigation.json", nav_settings);
    navigation::NavigationSystem nav;
    nav.setSettings(nav_settings);
    nav.setMeshProvider(model_data);
    nav.setTerrainProvider([&](ecs::Entity entity) -> std::shared_ptr<const terrain::TerrainData> {
        const terrain::Terrain* comp = entity.tryGet<terrain::Terrain>();
        return comp != nullptr ? terrains.get(*comp) : nullptr;
    });
    nav.setPhysics(&physics);

    scripting::ScriptSystem scripts;
    scripts.setAssetsRoot(project->assetsFolder());
    scripts.setPhysics(&physics);
    scripts.setNavigation(&nav);
    scripts.setTerrainStore(&terrains);  // Terrain.setHole...
    scripts.setPrefsFile(dataFolder("Servers") / (project->name + ".prefs"));
    scripts.setLog([](int level, const std::string& text) {
        (level >= 2 ? std::cerr : std::cout) << (level >= 2 ? "[Script ERROR] " : level == 1 ? "[Script aviso] " : "[Script] ")
                                             << text << "\n";
    });
    // Los scripts de C++ del juego: la DLL que el editor exporta junto al servidor.
    scripting::CppScriptSystem cpp_scripts;
    cpp_scripts.setAssetsRoot(project->assetsFolder());
    cpp_scripts.setPhysics(&physics);
    cpp_scripts.setScriptSystem(&scripts);  // toda la API desde C++
    cpp_scripts.setAssetPathResolver([&database, &project](const Uuid& uuid) -> std::string {
        const std::optional<assets::AssetInfo> info = database.find(uuid);
        if (!info || info->path.empty()) return {};
        const std::filesystem::path rel =
            info->path.is_absolute() ? info->path.lexically_relative(project->assetsFolder()) : info->path;
        const std::u8string text = rel.generic_u8string();
        return std::string(text.begin(), text.end());
    });
#if defined(_WIN32)
    {
        const std::filesystem::path game_dll = !scripts_arg.empty() ? scripts_arg : exeFolder() / "scripts" / "game_scripts.dll";
        std::error_code dll_error;
        if (std::filesystem::exists(game_dll, dll_error)) cpp_scripts.usePrebuilt(game_dll);
    }
#else
    {
        // Linux: no hay DLL de Windows; los scripts de C++ del juego se compilan aqui al arrancar (clang del
        // sistema + sdk/ junto al ejecutable) solo si cambiaron, en la carpeta de datos del servidor.
        std::error_code so_error;
        const std::filesystem::path so_folder = dataFolder("Servers") / (project->name + "_scripts");
        std::filesystem::create_directories(so_folder, so_error);
        cpp_scripts.setBuildFolder(so_folder);
        if (cpp_scripts.hasSources() && (cpp_scripts.dll().empty() || !cpp_scripts.upToDate())) {
            std::cout << "[Servidor] Compilando los scripts de C++ del juego..." << std::endl;
            // Como el juego exportado (-O2, depuracion completa), no con el nivel
            // del editor (3.1: script.cpp.EditorOptimization, -O1 por defecto).
            const scripting::CppCompileResult r = cpp_scripts.compileForExport(so_folder);
            if (r.ok) {
                std::cout << "[Servidor] Scripts compilados en " << r.seconds << " s" << std::endl;
                cpp_scripts.setBuildFolder(so_folder);  // carga la .so mas nueva
            } else {
                for (const auto& e : r.errors)
                    std::cerr << "[Servidor] Error de script: " << e.file << ":" << e.line << " " << e.message << "\n";
            }
        }
        const std::filesystem::path game_so = exeFolder() / "scripts" / "game_scripts.so";
        if (cpp_scripts.dll().empty() && std::filesystem::exists(game_so, so_error)) cpp_scripts.usePrebuilt(game_so);
        if (!scripts_arg.empty()) cpp_scripts.usePrebuilt(scripts_arg);  // --scripts: los del editor mandan
        if (cpp_scripts.dll().empty()) std::cerr << "[Servidor] AVISO: sin scripts de C++ del juego\n";
    }
#endif
    {
        std::string loc_error;
        gameplay::localization().load(project->settingsFolder() / "Localization", &loc_error);
    }
    worldpart::WorldPartitionSystem partition;
    worldpart::setActivePartition(&partition);
    // Teselas de los TerrainGrid alrededor de cada jugador (StreamingSource):
    // la colision del terreno solo donde hay alguien.
    terrain::TerrainStreamer terrain_streamer;
    ai::CrowdSystem crowds;
    crowds.setNavigation(&nav);
    crowds.setPrefabResolver([&database](const Uuid& uuid) -> std::filesystem::path {
        const auto info = database.find(uuid);
        if (!info) return {};
            return info->path.is_absolute() ? info->path : database.root() / info->path;
    });
    ai::setActiveCrowds(&crowds);

    // Escena: la pedida, la de game.ini o la inicial del proyecto.
    std::filesystem::path scene_file;
    if (!scene_arg.empty()) scene_file = project->assetsFolder() / path8(scene_arg);
    if (scene_file.empty()) {
        const std::string s = readIniValue(project_folder / "game.ini", "scene");
        if (!s.empty()) scene_file = project->assetsFolder() / path8(s);
    }
    if (scene_file.empty() && project->startup_scene.valid()) {
        if (const auto info = database.find(project->startup_scene)) scene_file = info->path;
    }
    if (scene_file.empty()) {
        std::cerr << "[Servidor] El proyecto no tiene escena inicial (usa --scene)\n";
        return 1;
    }

    ecs::World world;
    // CIERRE-SEGURO: se destruye antes que el mundo y para los scripts de C++ con
    // el mundo vivo si se sale por una excepcion o un return temprano.
    struct ParadaScripts {
        scripting::ScriptSystem& lua;
        scripting::CppScriptSystem& cpp;
        ~ParadaScripts() {
            try {
                lua.stop();
            } catch (...) {
            }
            try {
                cpp.stop();
            } catch (...) {
            }
        }
    } parada_scripts{scripts, cpp_scripts};
    bool hosted = false;
    // Fuentes de carga del servidor (World Partition y teselas de terreno):
    // una por jugador conectado (donde esta su objeto de red) mas el punto de
    // aparicion, para que el que entra no caiga al vacio. Sin jugadores, solo
    // el punto de aparicion (como antes, (0,0,0) si la escena no tiene).
    core::Vec3 spawn_point{};
    std::map<std::uint32_t, entt::entity> player_sources;  // dueno -> fuente
    entt::entity spawn_source = entt::null;
    const auto find_spawn_point = [&]() {
        spawn_point = core::Vec3{};
        for (const entt::entity h : world.registry().view<physics::CharacterController>()) {
            const ecs::Entity e = world.wrap(h);
            if (e.activeInHierarchy()) {
                spawn_point = e.worldPosition();
                return;
            }
        }
        world.forEachDepthFirst([&](ecs::Entity e) {
            if (spawn_point.x == 0.0f && spawn_point.y == 0.0f && spawn_point.z == 0.0f && e.compareTag("Player")) {
                spawn_point = e.worldPosition();
            }
        });
    };
    const auto make_source = [&](const char* name, const core::Vec3& p) {
        ecs::Entity e = world.create(name);
        e.add<worldpart::StreamingSource>();
        e.setWorldPosition(p);
        return e.handle();
    };
    const auto sync_sources = [&]() {
        // Jugadores: sus objetos de red (el primero de cada dueno). Los que ya
        // llevan StreamingSource cuentan solos.
        struct Player {
            core::Vec3 position{};
            bool own_source = false;  // su objeto ya lleva StreamingSource
        };
        std::map<std::uint32_t, Player> players;
        for (const entt::entity h : world.registry().view<net::NetworkObject>()) {
            const ecs::Entity e = world.wrap(h);
            const net::NetworkObject& n = e.get<net::NetworkObject>();
            if (n.net_id == 0 || n.owner == 0 || n.owner == net::kServerId || !e.activeInHierarchy()) continue;
            Player& pl = players[n.owner];
            if (e.has<worldpart::StreamingSource>()) pl.own_source = true;
            pl.position = e.worldPosition();
        }
        const auto drop = [&](entt::entity source) {
            if (source != entt::null && world.registry().valid(source)) world.destroy(world.wrap(source));
        };
        for (auto it = player_sources.begin(); it != player_sources.end();) {
            const auto p = players.find(it->first);
            if (p == players.end() || p->second.own_source) {
                drop(it->second);
                it = player_sources.erase(it);
            } else {
                ++it;
            }
        }
        for (const auto& [owner, pl] : players) {
            if (pl.own_source) continue;
            const auto it = player_sources.find(owner);
            if (it == player_sources.end() || !world.registry().valid(it->second)) {
                player_sources[owner] = make_source("[Servidor] Fuente de carga (jugador)", pl.position);
            } else {
                world.wrap(it->second).setWorldPosition(pl.position);
            }
        }
        // El punto de aparicion: mientras haya jugadores (sin ellos ya es el
        // `viewer` de reserva de update()).
        const bool want_spawn = !players.empty();
        const bool has_spawn = spawn_source != entt::null && world.registry().valid(spawn_source);
        if (want_spawn && !has_spawn) {
            spawn_source = make_source("[Servidor] Fuente de carga (aparicion)", spawn_point);
        } else if (!want_spawn && has_spawn) {
            world.destroy(world.wrap(spawn_source));
            spawn_source = entt::null;
        }
    };
    const auto load = [&](const std::filesystem::path& file) -> bool {
        if (scripts.running()) scripts.stop();
        cpp_scripts.stop();
        // Cambio de escena: la secuencia comun (SceneReset.h): fisica parada,
        // celdas olvidadas, malla de navegacion vacia (antes se quedaba la del
        // nivel anterior) y las teselas de terreno del nivel anterior fuera
        // ANTES de cargar (antes se quedaban: sus colliders entraban en el
        // primer paso de fisica y su relieve en la malla del nivel nuevo).
        {
            ecs::SceneResetTargets targets;
            targets.terrain_streamer = &terrain_streamer;
            targets.terrain_store = &terrains;
            targets.partition = &partition;
            targets.physics = &physics;
            targets.navigation = &nav;
            ecs::SceneResetOptions options;
            options.save_terrain = false;
            options.discard_terrain_data = true;
            ecs::resetSceneState(world, targets, options);
        }
        nav.resetAgents();
        std::string error;
        if (!ecs::loadScene(world, file, &error)) {
            std::cerr << "[Servidor] No se pudo abrir " << file.string() << ": " << error << "\n";
            return false;
        }
        const std::u8string stem = file.stem().u8string();
        scripts.setSceneName(std::string(stem.begin(), stem.end()));
        server::setServerCrashContext("Escena", std::string(stem.begin(), stem.end()));
        partition.setSceneFile(file, false);  // sus celdas en disco se leen al acercarse un jugador
        player_sources.clear();  // otro mundo: las fuentes de antes ya no existen
        spawn_source = entt::null;
        find_spawn_point();
        partition.begin(world, spawn_point);
        terrain_streamer.loadNow(world, terrains, spawn_point);
        physics.start(world);
        // La colision de las teselas se prepara en otro hilo: lista antes de
        // que entre nadie.
        physics.flushPendingTerrain();
        // La malla horneada (<escena>.crnav): lo que no cambio se carga sin generar.
        if (std::string nav_error; !navigation::loadSceneNavMesh(nav, file, &nav_error)) {
            std::cerr << "[Servidor] " << nav_error << "\n";
        }
        nav.waitForBuild(world, 30.0f);
        crowds.begin(world);
        scripts.start(world);
        if (!cpp_scripts.dll().empty()) cpp_scripts.start(world);
        // Marca de servidor dedicado y la partida abierta (si el script no la abrio).
        scripting::api::NativeApi& api = scripts.nativeApi();
        api.set("Network.dedicated", scripting::api::Value(true));
        if (!hosted) {
            if (!api.call("Network.isServer").truthy())
                api.call("Network.host", {scripting::api::Value(port), scripting::api::Value(max_players)});
            hosted = true;
        }
        std::cout << "[Servidor] Escena " << file.filename().string() << " lista (" << world.entityCount() << " objetos)\n";
        return true;
    };
    if (!load(scene_file)) return 1;

    // --- Bucle a ritmo fijo ---
    using Clock = std::chrono::steady_clock;
    const auto step = std::chrono::duration<double>(1.0 / tick);
    auto next_tick = Clock::now();
    auto last = Clock::now();
    auto last_status = Clock::now();
    std::uint64_t ticks = 0;
    double worst_ms = 0.0;
    while (!g_quit) {
        const auto now = Clock::now();
        const float real_dt = static_cast<float>(std::min(std::chrono::duration<double>(now - last).count(), 0.25));
        const float dt = gametime::beginFrame(real_dt);  // Time.timeScale (GameTime.h; 1 = sin cambios)
        last = now;
        const auto work_start = Clock::now();
        const int steps = physics.update(world, dt, true);
        nav.update(world, dt, true, nav_settings.runtime_generation);
        fire::updateFires(world, dt, fire::FireMode::Play, &terrains);
        spline::updateSplineFollowers(world, dt);
        sync_sources();
        partition.update(world, spawn_point);
        terrain_streamer.update(world, terrains, spawn_point, true, false);
        crowds.update(world, dt, core::Vec3{});
        scripts.fixedUpdate(world, physics_settings.fixed_step, steps);
        cpp_scripts.fixedUpdate(world, physics_settings.fixed_step, steps);
        scripts.update(world, dt);
        cpp_scripts.update(world, dt);
        if (const std::filesystem::path next = scripts.takeSceneRequest(); !next.empty()) {
            load(next);
        } else if (scripts.sceneLoads().busy()) {
            // Scene.loadAsync: se lee en otro hilo y se crea por tandas; el
            // cambio Single para y arranca la fisica y la navegacion.
            ecs::AsyncSceneLoader::Host host;
            host.before_single = [&](const std::filesystem::path&) {
                ecs::SceneResetTargets targets;
                targets.terrain_streamer = &terrain_streamer;
                targets.terrain_store = &terrains;
                targets.partition = &partition;
                targets.physics = &physics;
                targets.navigation = &nav;
                ecs::SceneResetOptions options;
                options.discard_terrain_data = true;
                options.clear_world = false;
                ecs::resetSceneState(world, targets, options);
                nav.resetAgents();
            };
            host.after_single = [&](const std::filesystem::path& file) {
                const std::u8string stem = file.stem().u8string();
                scripts.setSceneName(std::string(stem.begin(), stem.end()));
                partition.setSceneFile(file, false);
                partition.begin(world, spawn_point);
                terrain_streamer.loadNow(world, terrains, spawn_point);
                physics.start(world);
                physics.flushPendingTerrain();
                if (std::string nav_error; !navigation::loadSceneNavMesh(nav, file, &nav_error)) {
                    std::cerr << "[Servidor] " << nav_error << "\n";
                }
                nav.waitForBuild(world, 30.0f);
                crowds.begin(world);
            };
            scripts.updateSceneLoads(world, host);
        }
        if (scripts.takeQuitRequest()) break;
        ++ticks;
        worst_ms = std::max(worst_ms, std::chrono::duration<double, std::milli>(Clock::now() - work_start).count());
        if (now - last_status > std::chrono::seconds(30)) {
            std::cout << "[Servidor] " << scripts.networkStatus() << " | tick peor " << worst_ms << " ms | " << ticks
                      << " ticks\n";
            server::setServerCrashContext("Red", scripts.networkStatus());
            worst_ms = 0.0;
            last_status = now;
        }
        next_tick += std::chrono::duration_cast<Clock::duration>(step);
        if (next_tick < Clock::now()) next_tick = Clock::now();  // se retraso: sin acumular
        std::this_thread::sleep_until(next_tick);
    }
    std::cout << "[Servidor] Cerrando...\n";
    scripts.shutdownNetwork();
    cramion::net::shutdownWebSockets(500);
    cpp_scripts.stop();
    scripts.stop();
    physics.stop();
    jobs::shutdown();
    return 0;
}
