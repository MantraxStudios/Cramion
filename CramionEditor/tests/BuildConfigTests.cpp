// Prueba de las configuraciones de compilacion (consola): guardar y leer
// perfiles, game.ini y el icono escrito dentro de una copia del .exe.
//
//   CramionBuildConfigTests.exe <CramionPlayer.exe> <icono.png>
//
// En Linux el ejecutable no lleva icono: se prueba el PNG del .desktop.

#include "BuildConfig.h"
#include "ExportPack.h"

#if defined(_WIN32)
#include <windows.h>
#include <shellapi.h>
#endif

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace cramion::editor;

namespace {

int failures = 0;

void check(bool ok, const char* what) {
    std::printf("[%s] %s\n", ok ? "OK" : "FALLO", what);
    if (!ok) ++failures;
}

#if defined(_WIN32)
// Numero de imagenes del grupo de iconos 1 del .exe (-1 si no tiene).
int groupIconCount(const std::filesystem::path& exe) {
    HMODULE module = LoadLibraryExW(exe.c_str(), nullptr, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    if (module == nullptr) return -1;
    int count = -1;
    if (HRSRC res = FindResourceW(module, MAKEINTRESOURCEW(1), RT_GROUP_ICON)) {
        if (HGLOBAL data = LoadResource(module, res)) {
            const auto* bytes = static_cast<const unsigned char*>(LockResource(data));
            if (bytes != nullptr && SizeofResource(module, res) >= 6) count = bytes[4] | (bytes[5] << 8);
        }
    }
    FreeLibrary(module);
    return count;
}
#endif

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::printf("uso: CramionBuildConfigTests <CramionPlayer.exe> <icono.png>\n");
        return 2;
    }
    const std::filesystem::path player = argv[1];
    const std::filesystem::path icon = argv[2];
    const std::filesystem::path folder = std::filesystem::temp_directory_path() / "cramion_buildconfig_test";
    std::error_code e;
    std::filesystem::remove_all(folder, e);
    std::filesystem::create_directories(folder, e);

    // Perfiles: ida y vuelta.
    BuildConfigs configs;
    configs.configs.resize(2);
    configs.configs[1].name = "Shipping";
    configs.configs[1].game_name = "Mi Juego";
    configs.configs[1].version = "2.3.1";
    configs.configs[1].version_in_title = true;
    configs.configs[1].icon = "Assets/icono.png";
    configs.configs[1].window_mode = 1;
    configs.configs[1].show_fps = true;
    configs.configs[1].graphics_lock = true;
    configs.configs[1].android.allow_backup = true;
    configs.configs[1].verify_assets = 2;
    configs.configs[1].export_only_used = true;
    configs.configs[1].build_scenes = {"Escenas/Nivel1.crscene", "Escenas/Menu.crscene"};
    configs.configs[1].always_include = {"Datos"};
    configs.configs[1].pack_mode = 1;
    configs.active = 1;
    const std::filesystem::path file = folder / "ProjectSettings" / "BuildConfigs.json";
    check(saveBuildConfigs(file, configs), "se guardan las configuraciones");
    BuildConfigs loaded = loadBuildConfigs(file);
    check(loaded.configs.size() == 2 && loaded.active == 1, "se leen las dos y la activa");
    const BuildConfig& shipping = loaded.current();
    check(shipping.game_name == "Mi Juego" && shipping.version == "2.3.1" && shipping.icon == "Assets/icono.png" &&
              shipping.window_mode == 1 && shipping.show_fps && shipping.version_in_title,
          "los campos sobreviven");
    check(shipping.graphics_lock && !loaded.configs[0].graphics_lock,
          "la casilla de respetar los ajustes graficos sobrevive (y por defecto va apagada)");
    check(shipping.android.allow_backup && !loaded.configs[0].android.allow_backup,
          "Android: la copia de seguridad (allowBackup) sobrevive y por defecto va apagada");
    check(shipping.export_only_used && shipping.build_scenes.size() == 2 && shipping.build_scenes[1] == "Escenas/Menu.crscene" &&
              shipping.always_include == std::vector<std::string>{"Datos"} && !loaded.configs[0].export_only_used &&
              loaded.configs[0].build_scenes.empty(),
          "exportar solo lo usado, sus escenas y la lista sobreviven (y por defecto va apagado)");
    {
        // Un archivo de antes (sin los campos nuevos): todo Assets, como siempre.
        const std::filesystem::path old_file = folder / "ProjectSettings" / "Viejo.json";
        std::ofstream(old_file, std::ios::binary)
            << R"({"format": "CramionBuildConfigs", "version": 1, "active": 0, "configs": [{"name": "Vieja"}]})";
        const BuildConfigs old_configs = loadBuildConfigs(old_file);
        check(old_configs.configs.size() == 1 && !old_configs.configs[0].export_only_used &&
                  old_configs.configs[0].build_scenes.empty() && old_configs.configs[0].always_include.empty(),
              "configuracion de antes: sin exportar solo lo usado");
    }
    check(loadBuildConfigs(folder / "no_existe.json").configs.size() == 1, "sin archivo: una predeterminada");
    const std::string ini = buildConfigIni(shipping, "Mi Juego");
    check(ini.find("title=Mi Juego 2.3.1\n") != std::string::npos && ini.find("window=1\n") != std::string::npos &&
              ini.find("show_fps=1\n") != std::string::npos,
          "game.ini lleva titulo, ventana y FPS");
    check(ini.find("graphics_lock=1\n") != std::string::npos &&
              buildConfigIni(loaded.configs[0], "Mi Juego").find("graphics_lock") == std::string::npos,
          "game.ini lleva graphics_lock=1 solo con la casilla");
    {
        BuildConfig android = shipping;
        android.platform = BuildPlatform::Android;
        check(buildConfigIni(android, "Mi Juego").find("graphics_lock") == std::string::npos,
              "en Android no (tiene su perfil movil)");
    }
    {
        // Comprobacion de los assets al arrancar (ROADMAP 3.5): la rapida por
        // defecto, sin linea en game.ini (las exportaciones de antes no cambian).
        BuildConfig none = loaded.configs[0];
        none.verify_assets = 0;
        check(shipping.verify_assets == 2 && loaded.configs[0].verify_assets == 1,
              "la comprobacion de assets sobrevive (y por defecto es la rapida)");
        check(ini.find("verify_assets=full\n") != std::string::npos &&
                  buildConfigIni(loaded.configs[0], "Mi Juego").find("verify_assets") == std::string::npos &&
                  buildConfigIni(none, "Mi Juego").find("verify_assets=none\n") != std::string::npos,
              "game.ini lleva verify_assets solo si no es la rapida");
    }
    {
        // Leer el paquete (3.1): directo por defecto, sin linea en game.ini;
        // Extraer escribe pack_mode=extraer.
        check(shipping.pack_mode == 1 && loaded.configs[0].pack_mode == 0, "Leer el paquete sobrevive (y por defecto es directo)");
        check(ini.find("pack_mode=extraer\n") != std::string::npos &&
                  buildConfigIni(loaded.configs[0], "Mi Juego").find("pack_mode") == std::string::npos,
              "game.ini lleva pack_mode=extraer solo con Extraer");
        // El aviso de la exportacion: scripts que leen la carpeta de datos del juego.
        const std::filesystem::path assets = folder / "Assets";
        std::filesystem::create_directories(assets / "Scripts", e);
        std::ofstream(assets / "Scripts" / "Lee.cpp", std::ios::binary)
            << "auto dir = datos / \"Games\" / juego / \"Assets\";\nif (std::filesystem::exists(dir / \"stone.png\")) {}\n";
        std::ofstream(assets / "Scripts" / "Texto.cpp", std::ios::binary) << "const char* t = \"Games\";\n";
        std::ofstream(assets / "Scripts" / "Guarda.h", std::ios::binary) << "std::ifstream f(ruta);\n";
        const std::vector<std::string> readers = scriptsReadingGameFolder(assets);
        check(readers == std::vector<std::string>{"Scripts/Lee.cpp"}, "aviso: el script que lee Games/<juego> (y solo ese)");
        // Revision: con Directo ese juego se exporta con Extraer (un juego ya
        // publicado sigue igual); Directo siempre solo avisa; Extraer ya lleva
        // su linea; sin scripts asi, nada.
        const ExportPackMode direct = exportPackMode(0, assets);
        check(direct.ini == "pack_mode=extraer\n" && direct.warning.find("Scripts/Lee.cpp") != std::string::npos,
              "Directo con un script que lee Games/<juego>: se exporta con Extraer y se dice");
        const ExportPackMode always = exportPackMode(2, assets);
        check(always.ini.empty() && always.warning.find("Scripts/Lee.cpp") != std::string::npos,
              "Directo siempre: sin pack_mode=extraer, con el aviso");
        const ExportPackMode extract = exportPackMode(1, assets);
        check(extract.ini.empty() && extract.warning.empty(), "Extraer: la linea es la de buildConfigIni");
        // Con lo que leen apuntado: Directo, y el juego saca a disco solo eso.
        const ExportPackMode loose = exportPackMode(0, assets, {"Datos", "Modelos/*.bin"});
        check(loose.ini.empty() && loose.warning.find("Datos, Modelos/*.bin") != std::string::npos,
              "Directo con los archivos de los scripts apuntados: sigue en Directo");
        BuildConfig pointed;
        pointed.loose_files = {"Datos", "con;punto", "Modelos/*.bin"};
        check(buildConfigIni(pointed, "J").find("pack_loose=Datos;Modelos/*.bin\n") != std::string::npos &&
                  buildConfigIni(loaded.configs[0], "J").find("pack_loose") == std::string::npos,
              "game.ini lleva pack_loose con esos archivos");
        BuildConfigs saved;
        saved.configs = {pointed};
        check(saveBuildConfigs(folder / "ProjectSettings" / "Sueltos.json", saved) &&
                  loadBuildConfigs(folder / "ProjectSettings" / "Sueltos.json").current().loose_files == pointed.loose_files,
              "los archivos de los scripts sobreviven");
        pointed.pack_mode = 1;
        check(buildConfigIni(pointed, "J").find("pack_loose") == std::string::npos, "con Extraer no hacen falta");
        std::filesystem::remove(assets / "Scripts" / "Lee.cpp", e);
        const ExportPackMode clean = exportPackMode(0, assets);
        check(clean.ini.empty() && clean.warning.empty(), "sin scripts que lean la carpeta: Directo tal cual");
        // Directo siempre sobrevive y no escribe linea; un valor de mas se recorta.
        BuildConfigs modes;
        modes.configs.resize(2);
        modes.configs[0].pack_mode = 2;
        modes.configs[1].pack_mode = 7;
        const std::filesystem::path modes_file = folder / "ProjectSettings" / "Modos.json";
        check(saveBuildConfigs(modes_file, modes), "se guardan los modos");
        const BuildConfigs modes_loaded = loadBuildConfigs(modes_file);
        check(modes_loaded.configs.size() == 2 && modes_loaded.configs[0].pack_mode == 2 &&
                  modes_loaded.configs[1].pack_mode == 2 &&
                  buildConfigIni(modes_loaded.configs[0], "Mi Juego").find("pack_mode") == std::string::npos,
              "Directo siempre sobrevive (sin linea en game.ini) y un valor fuera de rango se recorta");
    }
    {
        // El codigo fuente de los scripts (3.3.1): va por defecto, como siempre
        // (el servidor de Linux lo compila al arrancar); apagado, ni un .cpp ni
        // un .h dentro del juego, y lo demas igual.
        BuildConfigs sources;
        sources.configs.resize(2);
        sources.configs[1].script_sources = false;
        const std::filesystem::path sources_file = folder / "ProjectSettings" / "Fuentes.json";
        check(saveBuildConfigs(sources_file, sources), "se guarda la opcion del codigo fuente");
        const BuildConfigs sources_loaded = loadBuildConfigs(sources_file);
        check(sources_loaded.configs.size() == 2 && sources_loaded.configs[0].script_sources &&
                  !sources_loaded.configs[1].script_sources,
              "Incluir el codigo fuente sobrevive (y por defecto va)");
        const std::filesystem::path assets = folder / "Fuentes" / "Assets";
        const std::filesystem::path settings = folder / "Fuentes" / "ProjectSettings";
        std::filesystem::create_directories(assets / "Scripts", e);
        std::filesystem::create_directories(settings, e);
        std::vector<std::filesystem::path> used;
        for (const char* name : {"Scripts/Comun.h", "Scripts/Jugador.cpp", "Scripts/Tabla.INL", "Scripts/datos.json", "piedra.png"}) {
            std::ofstream(assets / name, std::ios::binary) << "x";
            used.push_back(assets / name);
        }
        const auto packed = [&](const std::vector<std::filesystem::path>* only, bool with_sources) {
            std::vector<cramion::project::PackInput> pack;
            collectProjectPack(folder / "Fuentes" / "Juego.crproj", assets, settings, only, pack, with_sources);
            std::string names;
            for (const cramion::project::PackInput& p : pack) names += p.path + "\n";
            return names;
        };
        const auto count = [](const std::string& names) { return std::count(names.begin(), names.end(), '\n'); };
        const std::string all = packed(nullptr, true);
        check(count(all) == 5 && all.find("Assets/Scripts/Jugador.cpp\n") != std::string::npos, "por defecto el paquete lleva los fuentes");
        for (const std::string& names : {packed(nullptr, false), packed(&used, false)}) {
            check(count(names) == 2 && names.find("Assets/Scripts/datos.json\n") != std::string::npos &&
                      names.find("Assets/piedra.png\n") != std::string::npos,
                  "sin los fuentes: ni .cpp, ni .h, ni .inl, y lo demas igual");
        }
    }

#if defined(_WIN32)
    // Icono dentro de una copia del reproductor.
    const std::filesystem::path exe = folder / "Mi Juego.exe";
    std::filesystem::copy_file(player, exe, std::filesystem::copy_options::overwrite_existing, e);
    check(!e, "copia del reproductor");
    const int before = groupIconCount(exe);
    std::string error;
    const bool ok = setExeIcon(exe, icon, &error);
    if (!ok) std::printf("  error: %s\n", error.c_str());
    check(ok, "se escribe el icono en el .exe");
    const int after = groupIconCount(exe);
    std::printf("  imagenes del icono: antes %d, despues %d\n", before, after);
    check(after >= 5, "el grupo de iconos 1 tiene los tamanos nuevos (16..256)");
    HICON large = nullptr;
    HICON small = nullptr;
    const UINT extracted = ExtractIconExW(exe.c_str(), 0, &large, &small, 1);
    check(extracted > 0 && large != nullptr, "Windows lee el icono del .exe");
    if (large) DestroyIcon(large);
    if (small) DestroyIcon(small);
    // Otra vez (reexportar): sigue valido.
    check(setExeIcon(exe, icon, &error) && groupIconCount(exe) == after, "reescribir el icono no lo duplica");
#else
    // Linux: el icono va en un PNG junto al juego (el del .desktop).
    (void)player;
    std::string error;
    const std::filesystem::path png = folder / "Mi Juego.png";
    const bool ok = writeIconPng(icon, png, 256, &error);
    if (!ok) std::printf("  error: %s\n", error.c_str());
    check(ok && std::filesystem::file_size(png, e) > 8, "se escribe el icono PNG");
    check(!setExeIcon(folder / "no_existe", icon, &error), "el icono dentro del ejecutable es solo de Windows");
#endif

    std::filesystem::remove_all(folder, e);
    std::printf(failures == 0 ? "TODO OK\n" : "%d FALLO(S)\n", failures);
    return failures == 0 ? 0 : 1;
}
