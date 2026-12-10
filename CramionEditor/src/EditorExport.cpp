// Exportar el juego (Archivo > Exportar juego): una carpeta que se puede
// copiar a otro PC y jugar, como el Build de Unity:
//
//   <Carpeta>/<Proyecto>/
//     <Proyecto>.exe   CramionPlayer (banner del motor, escena inicial)
//     shaders/         del motor
//     *.dll            las que haya junto al editor
//     Game/            el proyecto sin Library (caches), banner.png y game.ini
//
// La copia va en otro hilo (el editor sigue respondiendo) con su barra de
// progreso y se puede cancelar; al volver a exportar, lo que no cambio no se
// copia otra vez.
//
// Con una configuracion de Android sale <Carpeta>/<Juego>/<Juego>.apk (y/o
// .aab, y el .obb si los assets van aparte): el mismo .crpack, los shaders y
// android/<abi>/libmain.so de junto al editor, empaquetados con AndroidBuild.
//
// En Linux sale la version de Linux: <Juego> (CramionPlayer, sin extension y
// ejecutable), las .so de junto al editor, los scripts como .so y, en vez del
// icono dentro del .exe, <Juego>.png y <Juego>.desktop. Desde Linux no se
// puede exportar para Windows (no hay CramionPlayer.exe de Windows).

#include "EditorApp.h"

#include "Dialogs.h"
#include "EditorAssetGraph.h"
#include "SystemUtil.h"

#include <CramionCore/ecs/SceneSerializer.h>
#include <CramionCore/asset/SurfaceShader.h>
#include <CramionCore/ecs/StaticBatching.h>
#include <CramionCore/asset/BakedLightingFile.h>
#include <CramionCore/lighting/ProbeBaker.h>
#include <CramionFX/asset/TextureCompression.h>
#include <CramionFX/asset/MobileTextures.h>

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <atomic>
#include <iterator>
#include <set>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <thread>
#include <unordered_set>

#if defined(_WIN32)
#include <shellapi.h>
#endif

namespace cramion::editor {

namespace {

std::filesystem::path editorFolder() { return sys::executableDir(); }

// Los ejecutables del juego: CramionPlayer.exe en Windows, CramionPlayer en Linux.
#if defined(_WIN32)
constexpr const char* kExeExt = ".exe";
#else
constexpr const char* kExeExt = "";
#endif

#if !defined(_WIN32)
// Linux: <Juego>.desktop junto al juego (icono y nombre en el escritorio y el
// menu de aplicaciones si se copia a ~/.local/share/applications). Exec e Icon
// llevan la ruta absoluta (el formato no admite relativas).
bool writeDesktopEntry(const std::filesystem::path& exe, const std::filesystem::path& icon_png, std::string* error) {
    const std::filesystem::path file = std::filesystem::path(exe).concat(".desktop");
    const auto quoted = [](const std::string& text) {
        std::string out = "\"";
        for (const char c : text) {
            if (c == '"' || c == '`' || c == '$' || c == '\\') out += '\\';
            out += c;
        }
        return out + "\"";
    };
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out << "[Desktop Entry]\n"
        << "Type=Application\n"
        << "Name=" << dialogs::utf8(exe.filename()) << "\n"
        << "Exec=" << quoted(dialogs::utf8(exe)) << "\n"
        << "Path=" << dialogs::utf8(exe.parent_path()) << "\n";
    if (!icon_png.empty()) out << "Icon=" << dialogs::utf8(icon_png) << "\n";
    out << "Terminal=false\n"
        << "Categories=Game;\n";
    out.close();
    if (!out) {
        if (error) *error = "no se pudo escribir " + dialogs::utf8(file);
        return false;
    }
    // Ejecutable: los escritorios no lanzan un .desktop sin permiso de ejecucion.
    std::error_code e;
    std::filesystem::permissions(file, std::filesystem::perms::owner_exec | std::filesystem::perms::group_exec,
                                 std::filesystem::perm_options::add, e);
    return true;
}
#endif

std::string safeFolderName(std::string name) {
    for (char& c : name) {
        if (c == '<' || c == '>' || c == ':' || c == '"' || c == '/' || c == '\\' || c == '|' || c == '?' || c == '*') c = '_';
    }
    return name.empty() ? std::string("Juego") : name;
}

bool isInside(const std::filesystem::path& child, const std::filesystem::path& parent) {
    std::error_code e;
    const std::filesystem::path c = std::filesystem::weakly_canonical(child, e);
    const std::filesystem::path p = std::filesystem::weakly_canonical(parent, e);
    auto ci = c.begin();
    for (auto pi = p.begin(); pi != p.end(); ++pi, ++ci) {
        if (ci == c.end() || *ci != *pi) return false;
    }
    return true;
}

// Las imagenes que nombran los scripts, las escenas y los prefabs del
// proyecto ("UI/....png"): las de la interfaz en BC7 y, en Android, las
// imagenes sueltas en ASTC/ETC2 (sprites, terreno, VFX, interfaz).
std::set<std::filesystem::path> referencedImages(const std::filesystem::path& assets_root,
                                                 const std::atomic<bool>& cancel) {
    std::set<std::filesystem::path> ui_images;
    // Textos entre comillas (en una linea) que acaban en una
    // extension de imagen. A mano y no con std::regex: la
    // implementacion recursiva de MSVC puede reventar la pila
    // con textos entre comillas muy largos.
    const std::filesystem::path root_normal = assets_root.lexically_normal();
    const auto scanQuoted = [&](const std::string& text) {
        static constexpr const char* kExtensions[] = {".png", ".jpg", ".jpeg", ".tga"};
        std::size_t open = text.find('"');
        while (open != std::string::npos) {
            std::size_t close = open + 1;
            while (close < text.size() && text[close] != '"' && text[close] != '\r' && text[close] != '\n') {
                ++close;
            }
            if (close >= text.size()) break;
            if (text[close] != '"') {  // fin de linea sin cerrar: la siguiente comilla
                open = text.find('"', close);
                continue;
            }
            std::string candidate = text.substr(open + 1, close - open - 1);
            std::string lower = candidate;
            std::transform(lower.begin(), lower.end(), lower.begin(),
                           [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
            bool image = false;
            for (const char* extension : kExtensions) {
                const std::size_t n = std::strlen(extension);
                if (lower.size() > n && lower.compare(lower.size() - n, n, extension) == 0) image = true;
            }
            if (!image) {
                // Como la regex: la comilla de cierre puede abrir el siguiente texto.
                open = close;
                continue;
            }
            // "UI\\icono.png" en un .cpp: la barra escapada.
            for (std::size_t p = candidate.find("\\\\"); p != std::string::npos;
                 p = candidate.find("\\\\", p + 1)) {
                candidate.replace(p, 2, "/");
            }
            const std::filesystem::path relative(std::u8string(candidate.begin(), candidate.end()));
            if (relative.is_relative() && !relative.has_root_name()) {
                const std::filesystem::path file = (assets_root / relative).lexically_normal();
                // Solo lo que queda dentro de los assets del proyecto.
                const std::filesystem::path inside = file.lexically_relative(root_normal);
                std::error_code fe;
                if (!inside.empty() && *inside.begin() != ".." && std::filesystem::is_regular_file(file, fe)) {
                    ui_images.insert(file);
                }
            }
            open = text.find('"', close + 1);
        }
    };
    std::error_code e;
    for (auto it = std::filesystem::recursive_directory_iterator(
             assets_root, std::filesystem::directory_options::skip_permission_denied, e);
         it != std::filesystem::recursive_directory_iterator() && !cancel; it.increment(e)) {
        if (e || !it->is_regular_file(e)) continue;
        std::string ext = dialogs::utf8(it->path().extension());
        std::transform(ext.begin(), ext.end(), ext.begin(),
                       [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        if (ext != ".cpp" && ext != ".h" && ext != ".hpp" && ext != ".crscene" && ext != ".crprefab") continue;
        // (Una escena enorme no se lee entera por unas rutas.)
        std::error_code se;
        const auto file_bytes = it->file_size(se);
        if (se || file_bytes > 64ull * 1024 * 1024) continue;
        std::ifstream in(it->path(), std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        scanQuoted(text);
    }
    return ui_images;
}

std::filesystem::path exportFolderMemory(const project::ProjectInfo& project) {
    return project.libraryFolder() / "export_folder.txt";
}

}  // namespace

// Abre la ventana de exportar (carpeta de destino y boton Exportar). No usa el
// selector de Windows directamente: si se cuelga, el editor no se congela.
void EditorApp::exportGame(bool run_after) {
    if (!has_project_ || export_job_) return;
    if (playing()) {
        export_message_ = "Sal del modo Play antes de exportar.";
        return;
    }
    returnToSceneWorkspace();  // se exporta la escena (no un prefab abierto)
    ensureBuildConfigs();
    export_static_batching_ = build_configs_.current().static_batching;
    export_run_after_ = run_after;
    export_setup_ = true;
    if (build_configs_.current().platform == BuildPlatform::Android && run_after) refreshAndroidDevices();
    if (export_folder_.empty()) {
        std::ifstream in(exportFolderMemory(project_));
        std::getline(in, export_folder_);
        if (export_folder_.empty()) export_folder_ = dialogs::utf8(project_.folder.parent_path() / "Builds");
    }
}

void EditorApp::startExport(const std::filesystem::path& parent) {
    // Lo que no esta guardado no llegaria al juego.
    if (dirty_ || scene_path_.empty()) {
        if (!saveScene()) return;
    }
    std::error_code created;
    std::filesystem::create_directories(parent, created);
    if (!std::filesystem::is_directory(parent, created)) {
        export_message_ = "No se pudo crear la carpeta " + dialogs::utf8(parent) + ".";
        return;
    }
    {
        std::error_code e;
        std::filesystem::create_directories(project_.libraryFolder(), e);
        std::ofstream(exportFolderMemory(project_)) << dialogs::utf8(parent);
    }
    const bool run_after = export_run_after_;
    ensureBuildConfigs();
    const BuildConfig config = build_configs_.current();
    const std::string game_name = safeFolderName(buildGameName());
    const std::filesystem::path target = parent / dialogs::fromUtf8(game_name);
    if (isInside(target, project_.folder)) {
        export_message_ = "Elige una carpeta fuera del proyecto (el juego se copiaria dentro de si mismo).";
        std::cerr << "[Exportar] " << export_message_ << '\n';
        return;
    }
    const std::filesystem::path source = editorFolder();
    const bool android = config.platform == BuildPlatform::Android;
#if defined(_WIN32)
    if (config.platform == BuildPlatform::Linux) {
        export_message_ = "Linux: el reproductor nativo aun no esta disponible. Exporta para Windows: funciona en Linux "
                          "y Steam Deck con Proton (ver Manual > Linux).";
        std::cerr << "[Exportar] " << export_message_ << '\n';
        return;
    }
    if (!android && !std::filesystem::exists(source / "CramionPlayer.exe")) {
        export_message_ = "Falta CramionPlayer.exe junto al editor: compila el proyecto.";
        std::cerr << "[Exportar] " << export_message_ << '\n';
        return;
    }
#else
    if (config.platform == BuildPlatform::Windows) {
        export_message_ = "Windows: desde el editor de Linux no se puede exportar para Windows (no hay un CramionPlayer.exe "
                          "de Windows junto al editor). Elige la plataforma Linux (x64) en Configuraciones de compilacion, "
                          "o exporta desde el editor de Windows.";
        std::cerr << "[Exportar] " << export_message_ << '\n';
        return;
    }
    if (!android && !std::filesystem::exists(source / "CramionPlayer")) {
        export_message_ = "Falta CramionPlayer junto al editor: compila el proyecto.";
        std::cerr << "[Exportar] " << export_message_ << '\n';
        return;
    }
#endif

    // Lista de copias (se decide aqui, se copia en el otro hilo).
    auto job = std::make_unique<ExportJob>();
    job->target = target;
    job->exe = target / dialogs::fromUtf8(game_name + kExeExt);
    if (const std::filesystem::path icon = buildIconPath(config); !icon.empty()) {
        if (std::filesystem::exists(icon) && isIconSource(icon)) {
            job->icon = icon;
        } else {
            std::cerr << "[Exportar] El icono " << dialogs::utf8(icon) << " no existe o no es una imagen: se usa el del motor\n";
        }
    }
#if !defined(_WIN32)
    // Linux: el ejecutable no trae icono; el del .desktop es el del motor si
    // la configuracion no tiene uno.
    if (job->icon.empty() && !android && std::filesystem::exists(source / "editor_icons" / "logo.png")) {
        job->icon = source / "editor_icons" / "logo.png";
    }
#endif
    job->run_after = run_after;
    job->android = android;
    std::error_code error;
    const auto add_file = [&](const std::filesystem::path& from, const std::filesystem::path& to) {
        std::error_code e;
        const auto size = std::filesystem::file_size(from, e);
        if (e) return;
        job->files.push_back(ExportJob::Copy{from, to});
        job->total += size;
    };
    const auto add_folder = [&](const std::filesystem::path& from, const std::filesystem::path& to) {
        std::error_code e;
        std::filesystem::recursive_directory_iterator it(from, std::filesystem::directory_options::skip_permission_denied, e);
        for (; !e && it != std::filesystem::recursive_directory_iterator(); it.increment(e)) {
            std::error_code fe;
            if (it->is_regular_file(fe)) add_file(it->path(), to / std::filesystem::relative(it->path(), from, fe));
        }
    };
    // Android: nada se copia a la carpeta; el juego (Game/ y el paquete) se
    // prepara en _build y se empaqueta en el APK/AAB al final del hilo.
    const std::filesystem::path game = android ? target / "_build" / "Game" : target / "Game";
    if (android) {
        const AndroidBuildSettings& a = config.android;
        job->android_tools = findAndroidToolchain(source, a.target_sdk);
        if (!job->android_tools.ok()) {
            export_message_ = job->android_tools.error;
            std::cerr << "[Exportar] " << export_message_ << '\n';
            return;
        }
        AndroidPackageInput& in = job->android_input;
        in.package = a.package.empty() ? defaultAndroidPackage(game_name) : a.package;
        if (!validAndroidPackage(in.package)) {
            export_message_ = "El nombre de paquete \"" + in.package +
                              "\" no es valido (como com.estudio.juego). Cambialo en Configuraciones de compilacion.";
            return;
        }
        in.label = buildGameName();
        in.version_name = config.version.empty() ? std::string("1.0") : config.version;
        in.version_code = a.version_code;
        in.min_sdk = a.min_sdk;
        in.target_sdk = a.target_sdk;
        in.orientation = a.orientation;
        in.internet = a.internet;
        in.vibrate = a.vibrate;
        in.record_audio = a.record_audio;
        in.allow_backup = a.allow_backup;
        in.make_apk = a.make_apk || !a.make_aab;
        in.make_aab = a.make_aab;
        in.split_obb = a.split_obb;
        std::filesystem::path icon = a.icon.empty() ? buildIconPath(config) : dialogs::fromUtf8(a.icon);
        if (!icon.empty() && icon.is_relative()) icon = project_.folder / icon;
        std::string icon_ext = dialogs::utf8(icon.extension());
        std::transform(icon_ext.begin(), icon_ext.end(), icon_ext.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        if (icon_ext == ".ico") icon.clear();  // un .ico no sirve en Android: el del motor
        in.icon = icon;
        in.fallback_icon = source / "editor_icons" / "logo.png";
        // 64 bits (casi todos), 32 bits (Android Go y gama baja) y x86_64
        // (emuladores): cada movil instala la que le toca.
        for (const char* abi : {"arm64-v8a", "armeabi-v7a", "x86_64"}) {
            if (std::string(abi) == "x86_64" && !a.x86_64) continue;
            if (std::string(abi) == "armeabi-v7a" && !a.armeabi_v7a) continue;
            const std::filesystem::path so = source / "android" / abi / "libmain.so";
            if (std::filesystem::exists(so)) in.libraries.emplace_back(abi, so);
            // Las otras .so junto a libmain.so: lo que necesita al cargarse
            // (las de FFmpeg con CRAMION_WITH_FFMPEG). El proceso de los
            // scripts de C++ va aparte (solo con scripts).
            std::error_code lib_error;
            for (std::filesystem::directory_iterator it(source / "android" / abi, lib_error);
                 !lib_error && it != std::filesystem::directory_iterator(); it.increment(lib_error)) {
                std::error_code fe;
                const std::string name = dialogs::utf8(it->path().filename());
                if (!it->is_regular_file(fe) || it->path().extension() != ".so" || name == "libmain.so" ||
                    name == "libcramion_scripthost.so") {
                    continue;
                }
                in.extra_libraries.emplace_back(abi, it->path());
            }
        }
        const bool has_arm = std::any_of(in.libraries.begin(), in.libraries.end(),
                                         [](const auto& l) { return l.first != "x86_64"; });
        // Aviso que no para la exportacion: sin la libreria de 32 bits, los
        // moviles de 32 bits (Android Go, gama baja) no pueden instalarlo.
        if (a.armeabi_v7a && !std::filesystem::exists(source / "android" / "armeabi-v7a" / "libmain.so")) {
            job->android_notes += "\n\nAviso: falta android/armeabi-v7a/libmain.so junto al editor; el juego no se "
                                  "instalara en moviles de 32 bits. Compila el motor con CRAMION_ANDROID_ABIS="
                                  "\"arm64-v8a;armeabi-v7a\".";
        }
        // Scripts de C++: se compilan con el NDK para cada ABI al empaquetar.
        if (cpp_scripts_.hasSources()) {
            if (job->android_tools.ndk.empty()) {
                export_message_ = "Los scripts de C++ necesitan el Android NDK: instalalo desde el SDK Manager de Android "
                                  "Studio (SDK Tools > NDK) o define ANDROID_NDK_HOME.";
                std::cerr << "[Exportar] " << export_message_ << '\n';
                return;
            }
            in.cpp_scripts.sdk = cpp_scripts_.sdkFolder();
            in.cpp_scripts.assets_root = project_.assetsFolder();
            in.cpp_scripts.sources = cpp_scripts_.sources();
            in.cpp_scripts.host_folder = source / "android";
        }
        if (!has_arm) {
            export_message_ = "Falta android/arm64-v8a/libmain.so junto al editor: compila el motor con el Android NDK "
                              "(CRAMION_ANDROID=ON) para poder exportar a Android.";
            std::cerr << "[Exportar] " << export_message_ << '\n';
            return;
        }
        // Shaders del motor y Game/ (game.ini y banner) como assets del APK.
        // En Android el renderizador va siempre en modo compatible (moviles):
        // solo sus shaders (shaders/compat, SPIR-V 1.0), la mitad de tamano.
        std::error_code se;
        for (std::filesystem::directory_iterator it(source / "shaders" / "compat", se);
             !se && it != std::filesystem::directory_iterator(); it.increment(se)) {
            std::error_code fe;
            if (!it->is_regular_file(fe)) continue;
            const std::u8string rel = std::filesystem::relative(it->path(), source, fe).generic_u8string();
            in.assets.emplace_back(std::string(rel.begin(), rel.end()), it->path());
        }
        if (in.assets.empty()) {
            export_message_ = "Faltan los shaders del modo compatible (shaders/compat) junto al editor: recompila el motor.";
            std::cerr << "[Exportar] " << export_message_ << '\n';
            return;
        }
        in.assets.emplace_back("Game/banner.png", source / "player_banner.png");
        in.assets.emplace_back("Game/game.ini", game / "game.ini");
        in.output_folder = target;
        in.file_stem = game_name;
        in.work_folder = target / "_build" / "work";
        in.pack_name = game_name + ".crpack";
        in.key.keystore = a.keystore.empty() ? std::filesystem::path() : dialogs::fromUtf8(a.keystore);
        if (!in.key.keystore.empty() && in.key.keystore.is_relative()) in.key.keystore = project_.folder / in.key.keystore;
        in.key.alias = a.key_alias;
        in.key.store_password = a.store_password;
        in.key.key_password = a.key_password;
        if (!in.key.keystore.empty() && in.key.store_password.empty()) {
            export_message_ = "Escribe la contrasena del keystore en Configuraciones de compilacion > Android > Firma "
                              "(no se guarda en el proyecto).";
            return;
        }
        if (run_after) {
            if (export_device_.empty()) refreshAndroidDevices();
            job->android_device = export_device_;
            if (job->android_device.empty() || !in.make_apk) {
                export_message_ = in.make_apk ? "No hay ningun dispositivo Android conectado (activa la depuracion USB o abre un emulador)."
                                              : "Para instalar en el dispositivo hace falta el APK (activalo en la configuracion).";
                return;
            }
        }
    } else {
#if defined(_WIN32)
        add_file(source / "CramionPlayer.exe", job->exe);
        add_folder(source / "shaders", target / "shaders");
        for (std::filesystem::directory_iterator it(source, error); !error && it != std::filesystem::directory_iterator();
             it.increment(error)) {
            std::error_code fe;
            if (it->is_regular_file(fe) && it->path().extension() == ".dll") add_file(it->path(), target / it->path().filename());
        }
        // FFmpeg (CRAMION_WITH_FFMPEG): su licencia (LGPL) va con sus DLL;
        // junto al editor al compilarlo, en licencias/ en el zip de la version.
        for (const std::filesystem::path& license : {source / "ffmpeg-LICENSE.txt", source / "licencias" / "FFmpeg-LICENSE.txt"}) {
            std::error_code fe;
            if (std::filesystem::is_regular_file(license, fe)) {
                add_file(license, target / "ffmpeg-LICENSE.txt");
                break;
            }
        }
        add_file(source / "player_banner.png", game / "banner.png");
        // Servidor dedicado: el mismo juego sin ventana (CramionServer).
        if (config.dedicated_server && std::filesystem::exists(source / "CramionServer.exe")) {
            std::filesystem::path server_exe = job->exe;
            server_exe.replace_filename(job->exe.stem().wstring() + L"Server.exe");
            add_file(source / "CramionServer.exe", server_exe);
        }
#else
        add_file(source / "CramionPlayer", job->exe);
        add_folder(source / "shaders", target / "shaders");
        // Las .so que haya junto al editor (libfoo.so o libfoo.so.1).
        for (std::filesystem::directory_iterator it(source, error); !error && it != std::filesystem::directory_iterator();
             it.increment(error)) {
            std::error_code fe;
            const std::string name = dialogs::utf8(it->path().filename());
            const bool shared = it->path().extension() == ".so" || name.find(".so.") != std::string::npos;
            if (it->is_regular_file(fe) && shared) add_file(it->path(), target / it->path().filename());
        }
        // FFmpeg: su licencia con sus .so (la deja la compilacion junto al editor).
        if (std::error_code fe; std::filesystem::is_regular_file(source / "ffmpeg-LICENSE.txt", fe)) {
            add_file(source / "ffmpeg-LICENSE.txt", target / "ffmpeg-LICENSE.txt");
        }
        add_file(source / "player_banner.png", game / "banner.png");
        // Servidor dedicado: el mismo juego sin ventana (CramionServer).
        if (config.dedicated_server && std::filesystem::exists(source / "CramionServer")) {
            add_file(source / "CramionServer", target / dialogs::fromUtf8(game_name + "Server"));
        }
#endif
        // Steam: steam_api64.dll y steam_appid.txt (EditorPlatform.cpp).
        for (const auto& [from, to] : platformExportFiles(config, target)) add_file(from, to);
        // Scripts de C++: el proceso aislado y la DLL con sus simbolos. Siempre
        // -O2 y en su carpeta (Library/CppScripts/export): el editor compila
        // con menos optimizacion (script.cpp.EditorOptimization, modo Depurar)
        // y esa DLL no va al juego. Los objetos -O2 de la vez anterior se
        // reutilizan (CppBuild.h): solo se compila lo que cambio.
        if (cpp_scripts_.hasSources()) {
#if defined(_WIN32)
            while (cpp_scripts_.compiling()) Sleep(20);
#else
            while (cpp_scripts_.compiling()) std::this_thread::sleep_for(std::chrono::milliseconds(20));
#endif
            // (La que estaba en marcha cuenta como terminada para cpp_compile_status.)
            if (std::optional<scripting::CppCompileResult> taken = cpp_scripts_.takeCompileResult()) {
                cpp_last_result_ = std::move(*taken);
                cpp_compile_done_job_ = cpp_compile_job_;
            }
            std::cout << "[C++] Compilando los scripts para el juego exportado (-O2)" << std::endl;
            const scripting::CppCompileResult built = cpp_scripts_.compileForExport();
            if (!built.ok) {
                cpp_compile_errors_ = built.errors;
                for (const scripting::ScriptError& e : built.errors) {
                    std::cerr << "[C++] " << (e.file.empty() ? "" : e.file + ":" + std::to_string(e.line) + ": ") << e.message << std::endl;
                }
                export_message_ = "Los scripts de C++ no compilan (" + std::to_string(built.errors.size()) +
                                  " errores): mira la Consola o Ventana > Variables.";
                return;
            }
            std::cout << "[C++] Scripts del juego exportado: " << built.compiled << " compilados y " << built.reused
                      << " de la cache (-O2, " << std::to_string(built.seconds).substr(0, 4) << " s)" << std::endl;
#if defined(_WIN32)
            add_file(source / "CramionScriptHost.exe", target / "CramionScriptHost.exe");
            add_file(built.dll, target / "scripts" / "game_scripts.dll");
            std::filesystem::path pdb = built.dll;
            pdb.replace_extension(".pdb");
            std::error_code pe;
            if (std::filesystem::exists(pdb, pe)) add_file(pdb, target / "scripts" / pdb.filename());
#else
            // Linux: la .so de los scripts (los simbolos van dentro).
            add_file(source / "CramionScriptHost", target / "CramionScriptHost");
            add_file(built.dll, target / "scripts" / "game_scripts.so");
#endif
        }
    }

    // Los assets del juego, comprimidos en un solo archivo .crpack.
    job->pack_file = game / dialogs::fromUtf8(game_name + ".crpack");
    const auto pack_file = [&](const std::filesystem::path& from, const std::filesystem::path& inside) {
        std::error_code e;
        const auto size = std::filesystem::file_size(from, e);
        if (e) return;
        const std::u8string generic = inside.generic_u8string();  // con '/'
        job->pack.push_back(project::PackInput{from, std::string(generic.begin(), generic.end())});
        job->total += size;
    };
    const auto pack_folder = [&](const std::filesystem::path& from, const std::filesystem::path& inside) {
        std::error_code e;
        std::filesystem::recursive_directory_iterator it(from, std::filesystem::directory_options::skip_permission_denied, e);
        for (; !e && it != std::filesystem::recursive_directory_iterator(); it.increment(e)) {
            std::error_code fe;
            if (it->is_regular_file(fe)) pack_file(it->path(), inside / std::filesystem::relative(it->path(), from, fe));
        }
    };
    pack_file(project_.file, project_.file.filename());
    // Exportar solo lo usado (Configuraciones de compilacion, apagado por
    // defecto): lo que arrastran las escenas de la compilacion, Resources/ y
    // lo demas que se pide (EditorAssetGraph.cpp). Sin grafo: Assets/ entero.
    std::vector<std::filesystem::path> used_assets;
    if (config.export_only_used && exportUsedAssets(config, used_assets, job->assets_summary)) {
        for (const std::filesystem::path& file : used_assets) {
            std::error_code fe;
            pack_file(file, std::filesystem::path("Assets") / std::filesystem::relative(file, project_.assetsFolder(), fe));
        }
    } else {
        pack_folder(project_.assetsFolder(), "Assets");
    }
    pack_folder(project_.settingsFolder(), "ProjectSettings");

    // Escena inicial: la del proyecto o la que esta abierta.
    std::filesystem::path first_scene = scene_path_;
    if (project_.startup_scene.valid()) {
        if (const auto info = database_->find(project_.startup_scene)) first_scene = info->path;
    }
    // La configuracion puede elegir otra.
    if (const Uuid chosen = Uuid::parse(config.startup_scene); chosen.valid()) {
        if (const auto info = database_->find(chosen)) first_scene = info->path;
    }
    job->game_ini = "scene=" + assetRelative(first_scene) + "\n" + buildConfigIni(config, buildGameName());
    // Identificador de esta compilacion: el juego de Android recopia sus
    // archivos del APK cuando cambia.
    job->game_ini += "build=" + std::to_string(std::chrono::system_clock::now().time_since_epoch().count()) + "\n";
    if (android) job->android_input.pack = job->pack_file;
    job->game_folder = game;
    job->scene_name = dialogs::utf8(first_scene.filename());
    job->static_batching = export_static_batching_;
    job->assets_root = project_.assetsFolder();
    job->batch_cache = project_.libraryFolder() / "ExportCache" / "StaticBatches";
    // Las texturas van comprimidas en el paquete (no a Android: casi ningun
    // movil lee BC). Las recetas de los materiales se apuntan aqui (hilo
    // principal); comprimir lo que falte, en el hilo de la exportacion.
    job->compress_textures = !android && sync_ && asset::textureCacheWritable();
    // Android con texturas de movil (opcion de la configuracion, apagada por
    // defecto): ASTC/ETC2 a partir de las BC de la cache del editor.
    job->mobile_texture_format = android && sync_ && asset::textureCacheWritable() ? config.android.texture_format : 0;
    job->mobile_cache = project_.libraryFolder() / "Cache" / "MobileTextures";
    if (job->compress_textures || job->mobile_texture_format > 0) job->material_textures = sync_->materialTextureSources();
    // Solo lo usado: sin las de los materiales que no van (EditorAssetGraph.cpp).
    if (!used_assets.empty()) keepUsedTextures(job->material_textures, project_.assetsFolder(), used_assets);

    // --- El hilo que copia ---
    ExportJob* j = job.get();
    job->thread = std::thread([j] {
        std::vector<char> buffer(4u << 20);
        for (const ExportJob::Copy& copy : j->files) {
            if (j->cancel) break;
            {
                std::lock_guard lock(j->mutex);
                j->current = dialogs::utf8(copy.to.filename());
            }
            std::error_code e;
            const auto size = std::filesystem::file_size(copy.from, e);
            // Ya copiado y sin cambios: se salta.
            std::error_code te;
            if (!e && std::filesystem::exists(copy.to, te) && std::filesystem::file_size(copy.to, te) == size &&
                std::filesystem::last_write_time(copy.to, te) >= std::filesystem::last_write_time(copy.from, te)) {
                j->done += size;
                continue;
            }
            std::filesystem::create_directories(copy.to.parent_path(), e);
            std::ifstream in(copy.from, std::ios::binary);
            std::ofstream out(copy.to, std::ios::binary | std::ios::trunc);
            if (!in || !out) {
                std::lock_guard lock(j->mutex);
                j->error = "No se pudo copiar " + dialogs::utf8(copy.from);
                break;
            }
            while (in && !j->cancel) {
                in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
                const std::streamsize n = in.gcount();
                if (n <= 0) break;
                out.write(buffer.data(), n);
                j->done += static_cast<std::uint64_t>(n);
            }
            if (!out) {
                std::lock_guard lock(j->mutex);
                j->error = "No se pudo escribir " + dialogs::utf8(copy.to) + " (disco lleno?)";
                break;
            }
#if !defined(_WIN32)
            // Los mismos permisos (el reproductor y el servidor siguen siendo ejecutables).
            out.close();
            std::filesystem::permissions(copy.to, std::filesystem::status(copy.from, te).permissions(),
                                         std::filesystem::perm_options::replace, te);
#endif
        }
        // El icono de la configuracion, dentro del .exe (siempre: la copia
        // puede haberse saltado y traer el icono de la exportacion anterior).
        if (!j->cancel && j->error.empty() && !j->icon.empty()) {
            {
                std::lock_guard lock(j->mutex);
                j->current = "Icono del juego";
            }
            std::string icon_error;
#if defined(_WIN32)
            if (setExeIcon(j->exe, j->icon, &icon_error)) {
#else
            // Linux: <Juego>.png y <Juego>.desktop junto al ejecutable.
            const std::filesystem::path png = std::filesystem::path(j->exe).concat(".png");
            if (writeIconPng(j->icon, png, 256, &icon_error) && writeDesktopEntry(j->exe, png, &icon_error)) {
#endif
                std::cout << "[Exportar] Icono: " << dialogs::utf8(j->icon.filename()) << '\n';
            } else {
                std::cerr << "[Exportar] No se pudo poner el icono: " << icon_error << '\n';
                j->batch_summary += "\nIcono: " + icon_error;
            }
        }
        // Static batching: cada escena con objetos Static va al paquete como
        // una copia con sus mallas combinadas (el proyecto no se toca).
        if (j->static_batching && !j->cancel && j->error.empty()) {
            assets::AssetDatabase database;
            database.open(j->assets_root);
            std::error_code e;
            std::filesystem::remove_all(j->batch_cache, e);
            std::filesystem::create_directories(j->batch_cache, e);
            const std::size_t count = j->pack.size();
            for (std::size_t i = 0; i < count && !j->cancel; ++i) {
                std::string extension = dialogs::utf8(j->pack[i].source.extension());
                std::transform(extension.begin(), extension.end(), extension.begin(),
                               [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                if (extension != ".crscene") continue;
                const std::string scene_name = dialogs::utf8(j->pack[i].source.stem());
                {
                    std::lock_guard lock(j->mutex);
                    j->current = "Combinando mallas estaticas: " + scene_name;
                }
                ecs::World world;
                std::string error;
                if (!ecs::loadScene(world, j->pack[i].source, &error)) {
                    std::cerr << "[Exportar] No se pudo abrir " << scene_name << " para combinar: " << error << '\n';
                    continue;
                }
                const std::string id = std::to_string(i) + "_" + safeFolderName(scene_name);
                const std::filesystem::path model = j->batch_cache / dialogs::fromUtf8(id + ".crdata");
                ecs::StaticBatchReport report;
                // Lo que lleva lightmap se queda fuera del lote: el lote pierde su
                // UV2 y crea UUID nuevos (PLAN-LIGHTMAPS 1.2). Solo los registros
                // del .crbake de la escena (LMRC), sin las paginas.
                ecs::StaticBatchOptions options;
                std::vector<gfx::LightmapRecord> lightmap_records;
                lighting::loadLightmapRecords(lighting::bakedLightingFile(j->pack[i].source), lightmap_records);
                if (!lightmap_records.empty()) {
                    auto lightmapped = std::make_shared<std::unordered_set<Uuid>>();
                    for (const gfx::LightmapRecord& r : lightmap_records) {
                        if (r.page != gfx::kLightmapNone) lightmapped->insert(Uuid{r.entity[0], r.entity[1]});
                    }
                    options.keep_out = [lightmapped](const Uuid& entity) { return lightmapped->contains(entity); };
                }
                if (!ecs::buildStaticBatch(world, database, model, options, report)) {
                    std::cout << "[Exportar] " << scene_name << ": " << report.message << '\n';
                    continue;
                }
                const std::filesystem::path scene = j->batch_cache / dialogs::fromUtf8(id + ".crscene");
                if (!ecs::saveScene(world, scene, &error)) {
                    std::cerr << "[Exportar] No se pudo guardar la escena combinada " << scene_name << ": " << error
                              << '\n';
                    std::filesystem::remove(model, e);
                    continue;
                }
                j->total += std::filesystem::file_size(model, e);
                j->pack[i].source = scene;
                j->pack.push_back(project::PackInput{model, "Assets/_StaticBatches/" + id + ".crdata"});
                std::cout << "[Exportar] Static batching en " << scene_name << ": " << report.message << '\n';
                j->batch_summary += "\n" + scene_name + ": " + report.message;
            }
        }
        // Texturas comprimidas (BC1/BC7, las de la cache del editor) en
        // TextureCache/ con la clave que buscara el juego: sus rutas dentro de
        // Assets (las de los materiales) o sus bytes (las de los modelos).
        if (j->compress_textures && !j->cancel && j->error.empty()) {
            std::unordered_set<std::uint64_t> added;
            std::uint64_t bytes = 0;
            const auto add = [&](const asset::TextureData& texture) {
                std::filesystem::path dds;
                const std::uint64_t key = asset::prepareExportTexture(texture, j->assets_root, dds);
                if (key == 0 || !added.insert(key).second) return;
                std::error_code e;
                const auto size = std::filesystem::file_size(dds, e);
                if (e) return;
                char name[48];
                std::snprintf(name, sizeof(name), "TextureCache/%016llx.dds", static_cast<unsigned long long>(key));
                j->pack.push_back(project::PackInput{dds, name});
                j->total += size;
                bytes += size;
            };
            for (std::size_t i = 0; i < j->material_textures.size() && !j->cancel; ++i) {
                {
                    std::lock_guard lock(j->mutex);
                    j->current = "Comprimiendo texturas (" + std::to_string(i + 1) + "/" +
                                 std::to_string(j->material_textures.size()) + "): " + j->material_textures[i].name;
                }
                add(j->material_textures[i]);
            }
            // Imagenes de la interfaz (ImGuiLayer::uiImage): las que nombran
            // los scripts, las escenas y los prefabs del proyecto ("UI/....png"),
            // en BC7 si no pierden nitidez (loadUiTexture mide el PSNR).
            {
                const std::set<std::filesystem::path> ui_images = referencedImages(j->assets_root, j->cancel);
                std::error_code e;
                std::size_t ui_count = 0;
                for (const std::filesystem::path& file : ui_images) {
                    if (j->cancel) break;
                    {
                        std::lock_guard lock(j->mutex);
                        j->current = "Comprimiendo la interfaz: " + dialogs::utf8(file.filename());
                    }
                    std::filesystem::path dds;
                    const std::uint64_t key = asset::prepareExportUiTexture(file, 2048, j->assets_root, dds);
                    if (key == 0 || !added.insert(key).second) continue;
                    const auto size = std::filesystem::file_size(dds, e);
                    if (e) continue;
                    char name[48];
                    std::snprintf(name, sizeof(name), "TextureCache/%016llx.dds", static_cast<unsigned long long>(key));
                    j->pack.push_back(project::PackInput{dds, name});
                    j->total += size;
                    bytes += size;
                    ++ui_count;
                }
                std::cout << "[Exportar] Imagenes de interfaz en BC7: " << ui_count << " de " << ui_images.size() << '\n';
            }
            const std::size_t count = j->pack.size();
            for (std::size_t i = 0; i < count && !j->cancel; ++i) {
                std::string extension = dialogs::utf8(j->pack[i].source.extension());
                std::transform(extension.begin(), extension.end(), extension.begin(),
                               [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                if (extension != ".crdata") continue;
                {
                    std::lock_guard lock(j->mutex);
                    j->current = "Comprimiendo texturas: " + dialogs::utf8(j->pack[i].source.stem());
                }
                for (const asset::TextureData& texture : assets::AssetManager::readModelTextures(j->pack[i].source)) {
                    add(texture);
                }
            }
            std::cout << "[Exportar] Texturas comprimidas: " << added.size() << " (" << (bytes >> 20) << " MB)\n";
        }
        // Android: las texturas en ASTC 4x4 (y ETC2 de respaldo) en TextureCache/
        // con la clave que buscara el juego (MobileTextures.h). Lo convertido
        // queda en Library/Cache/MobileTextures para la proxima vez.
        if (j->android && j->mobile_texture_format > 0 && !j->cancel && j->error.empty()) {
            std::vector<asset::MobileFormat> formats;
            if (asset::astcEncoderAvailable()) formats.push_back(asset::MobileFormat::Astc4x4);
            if (j->mobile_texture_format >= 2 || formats.empty()) formats.push_back(asset::MobileFormat::Etc2Rgba8);
            std::unordered_set<std::string> added;
            std::uint64_t bytes = 0;
            std::size_t converted = 0;
            const auto add = [&](const asset::TextureData& texture) {
                for (const asset::MobileFormat format : formats) {
                    if (j->cancel) return;
                    std::filesystem::path file;
                    const std::uint64_t key =
                        asset::prepareMobileExportTexture(texture, j->assets_root, format, j->mobile_cache, file);
                    if (key == 0) continue;
                    char name[48];
                    std::snprintf(name, sizeof(name), "TextureCache/%016llx%s", static_cast<unsigned long long>(key),
                                  asset::mobileTextureExtension(format));
                    if (!added.insert(name).second) continue;
                    std::error_code e;
                    const auto size = std::filesystem::file_size(file, e);
                    if (e) continue;
                    j->pack.push_back(project::PackInput{file, name});
                    j->total += size;
                    bytes += size;
                    ++converted;
                }
            };
            for (std::size_t i = 0; i < j->material_textures.size() && !j->cancel; ++i) {
                {
                    std::lock_guard lock(j->mutex);
                    j->current = "Texturas de movil (" + std::to_string(i + 1) + "/" +
                                 std::to_string(j->material_textures.size()) + "): " + j->material_textures[i].name;
                }
                add(j->material_textures[i]);
            }
            const std::size_t count = j->pack.size();
            for (std::size_t i = 0; i < count && !j->cancel; ++i) {
                std::string extension = dialogs::utf8(j->pack[i].source.extension());
                std::transform(extension.begin(), extension.end(), extension.begin(),
                               [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                if (extension != ".crdata") continue;
                {
                    std::lock_guard lock(j->mutex);
                    j->current = "Texturas de movil: " + dialogs::utf8(j->pack[i].source.stem());
                }
                for (const asset::TextureData& texture : assets::AssetManager::readModelTextures(j->pack[i].source)) {
                    add(texture);
                }
            }
            // Las imagenes que no pasan por los modelos (interfaz, sprites,
            // terreno, VFX): las que nombran las escenas, los prefabs y los
            // scripts, con su propia clave (asset::mobileImageKey). Solo si no
            // pierden nitidez (como la interfaz en BC7): si no, RGBA8.
            std::size_t images = 0;
            std::size_t blurry = 0;
            for (const std::filesystem::path& image : referencedImages(j->assets_root, j->cancel)) {
                if (j->cancel) break;
                {
                    std::lock_guard lock(j->mutex);
                    j->current = "Texturas de movil (imagenes): " + dialogs::utf8(image.filename());
                }
                for (const asset::MobileFormat format : formats) {
                    std::filesystem::path file;
                    double psnr = 0.0;
                    const std::uint64_t key = asset::prepareMobileExportImage(image, j->assets_root, format,
                                                                              j->mobile_cache, file, 4096, &psnr);
                    if (key == 0) {
                        if (psnr > 0.0) {
                            ++blurry;
                            std::cout << "[Exportar] " << dialogs::utf8(image.filename()) << " sin "
                                      << (format == asset::MobileFormat::Astc4x4 ? "ASTC" : "ETC2") << " (PSNR "
                                      << psnr << " dB < " << asset::kMinUiPsnr << "): RGBA8\n";
                        }
                        continue;
                    }
                    char name[48];
                    std::snprintf(name, sizeof(name), "TextureCache/%016llx%s", static_cast<unsigned long long>(key),
                                  asset::mobileTextureExtension(format));
                    if (!added.insert(name).second) continue;
                    std::error_code e;
                    const auto size = std::filesystem::file_size(file, e);
                    if (e) continue;
                    j->pack.push_back(project::PackInput{file, name});
                    j->total += size;
                    bytes += size;
                    ++converted;
                    ++images;
                }
            }
            std::cout << "[Exportar] Texturas de movil de imagenes sueltas: " << images;
            if (blurry > 0) std::cout << " (" << blurry << " se quedan en RGBA8: perdian nitidez)";
            std::cout << '\n';
            std::cout << "[Exportar] Texturas de movil (" << (formats.front() == asset::MobileFormat::Astc4x4 ? "ASTC 4x4" : "ETC2")
                      << (formats.size() > 1 ? " + ETC2" : "") << "): " << converted << " (" << (bytes >> 20) << " MB)\n";
        }
        // Android no tiene compilador de shaders: cada .crshader va al paquete
        // tambien compilado (<archivo>.vert.spv / .frag.spv al lado).
        if (j->android && !j->cancel && j->error.empty()) {
            const std::filesystem::path spv_cache = j->batch_cache.parent_path() / "AndroidShaders";
            std::error_code e;
            std::filesystem::remove_all(spv_cache, e);
            const std::size_t count = j->pack.size();
            for (std::size_t i = 0; i < count; ++i) {
                std::string extension = dialogs::utf8(j->pack[i].source.extension());
                std::transform(extension.begin(), extension.end(), extension.begin(),
                               [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
                if (extension != ".crshader") continue;
                // Con el mismo montaje que en el editor (RenderSync): domain
                // transparent sale con surface_forward.frag y, con vertex() en
                // lo opaco, tambien su sombra (<archivo>.shadow.vert.spv).
                assets::SurfaceShaderSource shader;
                assets::SurfaceShaderPrograms programs;
                std::string error;
                if (!assets::loadSurfaceShader(j->pack[i].source, shader, &error) ||
                    !assets::compileSurfaceShader(shader, assets::surfaceTemplateDirectory(), programs, &error)) {
                    std::cerr << "[Exportar] El shader " << j->pack[i].path << " no compila (en el movil se vera sin el): " << error
                              << '\n';
                    continue;
                }
                const std::filesystem::path base = spv_cache / std::to_string(i);
                const std::filesystem::path vfile = std::filesystem::path(base).concat(".vert.spv");
                const std::filesystem::path ffile = std::filesystem::path(base).concat(".frag.spv");
                const std::filesystem::path sfile = std::filesystem::path(base).concat(".shadow.vert.spv");
                if (assets::writePrecompiledSurfaceShader(vfile, ffile, programs.vertex, programs.fragment)) {
                    j->pack.push_back(project::PackInput{vfile, j->pack[i].path + ".vert.spv"});
                    j->pack.push_back(project::PackInput{ffile, j->pack[i].path + ".frag.spv"});
                    if (assets::writePrecompiledSurfaceShadow(sfile, programs.shadow_vertex)) {
                        j->pack.push_back(project::PackInput{sfile, j->pack[i].path + ".shadow.vert.spv"});
                    }
                }
            }
        }
        // Los assets al paquete (siempre se rehace: es rapido y asi nunca queda viejo).
        if (!j->cancel && j->error.empty()) {
            // Videos a nivel 1: ya vienen comprimidos (H.264...); a 6 solo
            // gastarian CPU sin ganar nada.
            for (project::PackInput& input : j->pack) {
                if (video::isVideoFile(input.source)) input.level = 1;
            }
            const std::uint64_t base = j->done;
            std::string error;
            const bool ok = project::writePack(j->pack_file, j->pack, 6, [j, base](std::uint64_t done, const std::string& current) {
                j->done = base + done;
                if (!current.empty()) {
                    std::lock_guard lock(j->mutex);
                    j->current = "Comprimiendo " + current;
                }
                return !j->cancel.load();
            }, &error);
            if (!ok && !j->cancel) {
                std::lock_guard lock(j->mutex);
                j->error = error;
            }
        }
        if (!j->cancel && j->error.empty()) {
            // Restos de exportaciones anteriores (assets sueltos).
            std::error_code e;
            std::filesystem::remove_all(j->game_folder / "Assets", e);
            std::filesystem::remove_all(j->game_folder / "ProjectSettings", e);
            std::vector<std::filesystem::path> stale;
            for (std::filesystem::directory_iterator it(j->game_folder, e); !e && it != std::filesystem::directory_iterator(); it.increment(e)) {
                if (it->path().extension() == ".crproj") stale.push_back(it->path());
                // Paquete de otro nombre (se cambio el nombre del juego): el
                // juego cogeria cualquiera.
                if (it->path().extension() == ".crpack" && it->path() != j->pack_file) stale.push_back(it->path());
            }
            for (const std::filesystem::path& file : stale) std::filesystem::remove(file, e);
            std::filesystem::create_directories(j->game_folder, e);
            std::ofstream(j->game_folder / "game.ini") << j->game_ini;
        }
        // Android: el APK/AAB con todo lo anterior.
        if (j->android && !j->cancel && j->error.empty()) {
            std::string error;
            const bool ok = buildAndroidPackage(j->android_tools, j->android_input, [j](float f, const std::string& what) {
                j->phase = f;
                std::lock_guard lock(j->mutex);
                j->current = what;
            }, &j->cancel, j->android_result, &error);
            std::cout << j->android_result.log;
            if (!ok && !j->cancel) {
                std::lock_guard lock(j->mutex);
                j->error = error;
            }
            if (ok && !j->android_device.empty()) {
                {
                    std::lock_guard lock(j->mutex);
                    j->current = "Instalando en " + j->android_device;
                }
                std::string log;
                if (!installAndroidPackage(j->android_tools, j->android_device, j->android_result.apk, j->android_result.obb,
                                           j->android_input.package, log, &error)) {
                    std::lock_guard lock(j->mutex);
                    j->error = "El juego se exporto pero no se pudo instalar: " + error;
                }
                std::cout << log;
            }
            // Los temporales (el paquete ya esta dentro del APK/AAB o en el .obb).
            if (ok) {
                std::error_code e;
                std::filesystem::remove_all(j->target / "_build", e);
            }
        }
        j->finished = true;
    });
    export_job_ = std::move(job);
    export_message_.clear();
}

void EditorApp::drawExportProgress() {
    const bool wanted = export_job_ || export_setup_ || !export_message_.empty();
    if (wanted && !ImGui::IsPopupOpen("Exportar juego")) ImGui::OpenPopup("Exportar juego");
    ImGui::SetNextWindowSize(ImVec2(560.0f, 0.0f), ImGuiCond_Always);
    const ImVec2 center = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal("Exportar juego", nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove)) return;
    if (export_job_) {
        ExportJob& j = *export_job_;
        const double total = std::max<double>(static_cast<double>(j.total.load()), 1.0);
        const double done = static_cast<double>(j.done.load());
        const float fraction = static_cast<float>(std::min(done / total, 1.0));
        std::string current;
        {
            std::lock_guard lock(j.mutex);
            current = j.current;
        }
        const float phase = j.phase.load();
        ImGui::TextUnformatted(j.cancel ? "Cancelando..." : (phase >= 0.0f ? "Empaquetando para Android..." : "Copiando el juego..."));
        char overlay[64];
        if (phase >= 0.0f) {
            std::snprintf(overlay, sizeof(overlay), "%.0f %%", phase * 100.0f);
            ImGui::ProgressBar(phase, ImVec2(-1.0f, 0.0f), overlay);
        } else {
            std::snprintf(overlay, sizeof(overlay), "%.0f %%  (%.1f / %.1f MB)", fraction * 100.0f, done / 1048576.0,
                          total / 1048576.0);
            ImGui::ProgressBar(fraction, ImVec2(-1.0f, 0.0f), overlay);
        }
        ImGui::TextDisabled("%s", current.c_str());
        if (!j.cancel && ImGui::Button("Cancelar", ImVec2(-1.0f, 0.0f))) j.cancel = true;
        if (j.finished) {
            j.thread.join();
            if (j.cancel) {
                export_message_ = "Exportacion cancelada.";
            } else if (!j.error.empty()) {
                export_message_ = j.error;
            } else if (j.android) {
                const AndroidPackageResult& r = j.android_result;
                export_message_ = "Juego exportado para Android en " + dialogs::utf8(j.target) + " (escena inicial: " + j.scene_name + ")";
                if (!r.apk.empty()) export_message_ += "\n  APK: " + dialogs::utf8(r.apk.filename());
                if (!r.aab.empty()) export_message_ += "\n  AAB (Google Play): " + dialogs::utf8(r.aab.filename());
                if (!r.obb.empty()) {
                    export_message_ += "\n  OBB: " + dialogs::utf8(r.obb.filename()) + "  (va en /sdcard/Android/obb/" +
                                       j.android_input.package + "/)";
                }
                export_message_ += "\n  Paquete: " + j.android_input.package;
                if (j.android_input.key.keystore.empty()) {
                    export_message_ += "\n\nFirmado con la clave de depuracion: vale para probar, no para Google Play.";
                }
                if (!j.android_device.empty()) export_message_ += "\n\nInstalado y abierto en " + j.android_device + ".";
                if (!j.batch_summary.empty()) export_message_ += "\n\nStatic batching:" + j.batch_summary;
                if (!j.assets_summary.empty()) export_message_ += "\n\n" + j.assets_summary;
                export_message_ += j.android_notes;
                if (j.android_device.empty()) {
#if defined(_WIN32)
                    ShellExecuteW(nullptr, L"open", j.target.wstring().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#else
                    sys::openWithSystem(j.target);
#endif
                }
            } else {
                export_message_ = "Juego exportado en " + dialogs::utf8(j.target) + " (escena inicial: " + j.scene_name + ")";
                if (!j.batch_summary.empty()) export_message_ += "\n\nStatic batching:" + j.batch_summary;
                if (!j.assets_summary.empty()) export_message_ += "\n\n" + j.assets_summary;
#if defined(_WIN32)
                if (j.run_after) {
                    ShellExecuteW(nullptr, L"open", j.exe.wstring().c_str(), nullptr, j.target.wstring().c_str(), SW_SHOWNORMAL);
                } else {
                    ShellExecuteW(nullptr, L"open", j.target.wstring().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                }
#else
                if (j.run_after) {
                    if (sys::spawnDetached(j.exe, {}, j.target) == 0) export_message_ += "\n\nNo se pudo abrir el juego.";
                } else {
                    sys::openWithSystem(j.target);
                }
#endif
            }
            std::cout << "[Exportar] " << export_message_ << '\n';
            export_job_.reset();
        }
    } else if (export_setup_) {
        // Resultado del selector de Windows (en su hilo).
        const bool picking = export_pick_ && !export_pick_->done;
        if (export_pick_ && export_pick_->done) {
            if (!export_pick_->result.empty()) export_folder_ = dialogs::utf8(export_pick_->result);
            export_pick_.reset();
        }
        ImGui::TextUnformatted("Carpeta de destino");
        ImGui::SetNextItemWidth(-110.0f);
        ImGui::InputText("##carpeta", &export_folder_);
        ImGui::SameLine();
        ImGui::BeginDisabled(picking);
        if (ImGui::Button("Examinar...", ImVec2(-1.0f, 0.0f))) {
            export_pick_ = dialogs::pickFolderAsync(dialogs::fromUtf8(export_folder_));
        }
        ImGui::EndDisabled();
        if (picking) {
            ImGui::TextDisabled("Elige la carpeta en la ventana de Windows (o escribe la ruta arriba).");
        }
        const std::filesystem::path parent = dialogs::fromUtf8(export_folder_);
        // Configuracion de compilacion (nombre, icono, ventana...).
        ensureBuildConfigs();
        ImGui::TextUnformatted("Configuracion");
        ImGui::SetNextItemWidth(-110.0f);
        if (ImGui::BeginCombo("##build_config", build_configs_.current().name.c_str())) {
            for (int i = 0; i < static_cast<int>(build_configs_.configs.size()); ++i) {
                if (ImGui::Selectable(build_configs_.configs[static_cast<std::size_t>(i)].name.c_str(), i == build_configs_.active)) {
                    build_configs_.active = i;
                    export_static_batching_ = build_configs_.current().static_batching;
                    saveBuildConfigsNow();
                }
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        if (ImGui::Button("Editar...", ImVec2(-1.0f, 0.0f))) {
            build_config_selected_ = build_configs_.active;
            show_build_configs_ = true;
        }
        const std::string game_name = safeFolderName(buildGameName());
        const BuildConfig& active = build_configs_.current();
        if (active.platform == BuildPlatform::Android) {
            const std::string file = game_name + (active.android.make_apk || !active.android.make_aab ? ".apk" : ".aab");
            ImGui::TextDisabled("Android: %s", dialogs::utf8(parent / dialogs::fromUtf8(game_name) / dialogs::fromUtf8(file)).c_str());
            ImGui::Checkbox("Instalar y abrir en el dispositivo", &export_run_after_);
            if (export_run_after_) {
                ImGui::SetNextItemWidth(-110.0f);
                if (ImGui::BeginCombo("##device", export_device_.empty() ? "(ninguno conectado)" : export_device_.c_str())) {
                    for (const std::string& d : export_devices_) {
                        if (ImGui::Selectable(d.c_str(), d == export_device_)) export_device_ = d;
                    }
                    ImGui::EndCombo();
                }
                ImGui::SameLine();
                if (ImGui::Button("Buscar", ImVec2(-1.0f, 0.0f))) refreshAndroidDevices();
                ImGui::TextDisabled("Por USB con la depuracion activada, o un emulador abierto.");
            }
        } else {
            ImGui::TextDisabled("Se creara: %s", dialogs::utf8(parent / dialogs::fromUtf8(game_name) / dialogs::fromUtf8(game_name + kExeExt)).c_str());
            ImGui::Checkbox("Ejecutar el juego al terminar", &export_run_after_);
        }
        if (ImGui::Checkbox("Combinar mallas estaticas (static batching)", &export_static_batching_)) {
            build_configs_.current().static_batching = export_static_batching_;
            saveBuildConfigsNow();
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
            ImGui::SetTooltip("Las mallas de los objetos marcados Static se combinan en un lote por escena:\n"
                              "una llamada de dibujo por material, con el culling por zonas intacto.\n"
                              "El proyecto no cambia: solo la copia que va al juego.");
        }
        ImGui::Spacing();
        const float w = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
        ImGui::BeginDisabled(export_folder_.empty() || !parent.is_absolute());
        if (ImGui::Button("Exportar", ImVec2(w, 0.0f))) {
            export_setup_ = false;
            export_pick_.reset();  // si la ventana de Windows sigue abierta, se ignora
            startExport(parent);
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Cancelar", ImVec2(w, 0.0f))) {
            export_setup_ = false;
            export_pick_.reset();
        }
        if (!export_setup_ && !export_job_ && export_message_.empty()) ImGui::CloseCurrentPopup();
    } else {
        ImGui::TextWrapped("%s", export_message_.c_str());
        if (ImGui::Button("Cerrar", ImVec2(-1.0f, 0.0f))) {
            export_message_.clear();
            ImGui::CloseCurrentPopup();
        }
    }
    ImGui::EndPopup();
}

void EditorApp::refreshAndroidDevices() {
    const AndroidToolchain tools = findAndroidToolchain(editorFolder(), 35);
    export_devices_ = androidDevices(tools);
    if (std::find(export_devices_.begin(), export_devices_.end(), export_device_) == export_devices_.end()) {
        export_device_ = export_devices_.empty() ? std::string() : export_devices_.front();
    }
}

void EditorApp::cancelExport() {
    if (!export_job_) return;
    export_job_->cancel = true;
    if (export_job_->thread.joinable()) export_job_->thread.join();
    export_job_.reset();
}

}  // namespace cramion::editor
