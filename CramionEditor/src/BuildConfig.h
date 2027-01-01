#ifndef CRAMION_EDITOR_BUILD_CONFIG_H
#define CRAMION_EDITOR_BUILD_CONFIG_H

// Configuraciones de compilacion (Archivo > Configuraciones de compilacion),
// como los Build Profiles de Unity o el Packaging de Unreal: cada una dice
// como sale el juego exportado. Se guardan en ProjectSettings/BuildConfigs.json
// y viajan con el proyecto.
//
//   Nombre del juego   el .exe, la carpeta, el titulo de la ventana y la
//                      pantalla de carga (vacio = el nombre del proyecto)
//   Version            en el titulo de la ventana si se quiere y en game.ini
//   Icono              PNG/JPG/TGA/BMP o .ico: se escribe dentro del .exe
//                      (Explorador, barra de tareas y ventana)
//   Escena inicial, ventana (maximizada, pantalla completa, ventana),
//   static batching y contador de FPS de desarrollo.
//
//   Plataforma         Windows (.exe) o Android (APK / AAB, con el OBB
//                      aparte si se quiere): paquete, version, orientacion
//                      inicial, permisos, clave de firma y perfil movil
//                      (AndroidBuildSettings). Los controles tactiles son del
//                      proyecto (ProjectSettings/TouchInterface.json).

#include <filesystem>
#include <cstdint>
#include <string>
#include <vector>

namespace cramion::editor {

// Linux: se compila en Linux o WSL (CMakePresets "linux-release"); el editor
// solo guarda la configuracion y explica como hacerlo.
enum class BuildPlatform : int { Windows = 0, Android = 1, Linux = 2 };

// Steam (platform/Steam.h): el juego carga steam_api64.dll si esta.
struct SteamBuildSettings {
    bool enabled = false;
    std::uint32_t app_id = 480;   // 480 = Spacewar (la de pruebas de Valve)
    bool ship_appid_file = true;  // steam_appid.txt junto al .exe (solo para probar fuera de Steam)
    bool restart_if_necessary = false;  // relanzar desde Steam si se abre a mano
    std::string dll;              // ruta de steam_api64.dll del Steamworks SDK (se copia al exportar)
};

struct AndroidBuildSettings {
    std::string package;          // vacio = com.cramion.<juego>
    int version_code = 1;         // sube en cada version que se publique
    int min_sdk = 26;             // Android 8.0 (Vulkan 1.0+: el modo compatible del renderizador)
    int target_sdk = 35;          // Android 15 (lo que pide Google Play)
    int orientation = 0;          // al abrir: 0 horizontal, 1 vertical, 2 libre, 3 horizontal fija, 4 vertical fija
                                  // (despues, Screen::setOrientation desde un script)
    bool make_apk = true;
    bool make_aab = false;        // Google Play
    bool split_obb = false;       // los assets en main.<version>.<paquete>.obb
    bool x86_64 = false;          // tambien para emuladores (si esta compilado)
    bool armeabi_v7a = true;      // moviles de 32 bits (Android Go, gama baja; si esta compilado)
    bool internet = true;
    bool vibrate = true;
    bool record_audio = false;
    std::string icon;             // vacio = el de la configuracion (o el del motor)
    // Firma: vacio = clave de depuracion (valida para probar, no para Play).
    // Las contrasenas no se guardan en el proyecto.
    std::string keystore;
    std::string key_alias;
    std::string store_password;   // solo en memoria
    std::string key_password;     // solo en memoria
    // Perfil movil: calidad inicial (0 Baja..3 Ultra) y FPS objetivo.
    int quality = 0;
    int target_fps = 30;
    // Resolucion de la imagen (lado corto en pixeles; la pantalla la escala):
    // 0 = segun la calidad (720 Baja, 900 Media, 1080 Alta, nativa en Ultra),
    // -1 = la nativa de la pantalla.
    int resolution = 0;
    // Texturas de movil (MobileTextures.h): 0 = como antes (el movil
    // descomprime a RGBA8), 1 = ASTC 4x4, 2 = ASTC 4x4 + ETC2 de respaldo
    // (para las GPU sin ASTC; el paquete pesa mas). Se convierten al exportar
    // (con cache en Library/Cache/MobileTextures).
    int texture_format = 0;
    // android:allowBackup: copia de seguridad de los datos del juego (partidas
    // guardadas, ajustes) en la cuenta de Google y con "adb backup". Apagado
    // por defecto: con ella, cualquiera con el movil y un cable puede sacar y
    // cambiar las partidas (ROADMAP 3.5). Antes de la 3.0 siempre iba encendida.
    bool allow_backup = false;
};

struct BuildConfig {
    std::string name = "Predeterminada";
    std::string game_name;      // vacio = el nombre del proyecto
    std::string version = "1.0.0";
    bool version_in_title = false;
    std::string icon;           // relativa al proyecto (o absoluta); vacia = icono del motor
    std::string startup_scene;  // UUID de la escena; vacio = la escena inicial del proyecto
    int window_mode = 0;        // 0 maximizada, 1 pantalla completa, 2 ventana, 3 ventana sin bordes
    int width = 1600;
    int height = 900;
    bool static_batching = true;
    bool show_fps = false;      // desarrollo: FPS/CPU/GPU en una esquina
    // La barra de progreso del motor al cambiar de escena (Scene.load) y la
    // linea del banner. Apagado: el juego pone su pantalla de carga (Scene.loadAsync).
    bool show_engine_loading = false;
    bool vr = false;            // realidad virtual (OpenXR) si hay casco; solo Windows
    bool dedicated_server = false;  // copia <Juego>Server.exe (servidor sin ventana) junto al juego
    // El codigo fuente de los scripts (.cpp, .h...) dentro del paquete del juego.
    // Encendido (por defecto, como hasta la 3.3.0): el servidor dedicado de Linux
    // los compila al arrancar, y quien tenga el juego puede leerlos. Apagado: el
    // juego lleva solo los scripts compilados, sin fuentes ni rutas del PC donde
    // se exporto (__FILE__ es relativo: "Assets/Scripts/Jugador.cpp").
    bool script_sources = true;
    bool allow_mods = false;        // el juego carga los mods de Mods/ (mods=1 en game.ini)
    // Escritorio: el juego usa tal cual ProjectSettings/Graphics.ini (la del
    // visor del editor) en vez de adaptarla a cada PC (gfx::shippedGraphics:
    // presupuesto siempre activo, objetivo hasta los Hz de la pantalla,
    // sombras y texturas como tope de la gama...). graphics_lock=1 en game.ini.
    bool graphics_lock = false;
    // Informes de cierre: direccion https del servidor del proyecto a la que
    // el juego envia el informe del cierre anterior al arrancar
    // (CrashUpload.h). Vacia = no se envia nada (crash_report_url en game.ini).
    std::string crash_report_url;
    BuildPlatform platform = BuildPlatform::Windows;
    AndroidBuildSettings android;
    SteamBuildSettings steam;
    // Al arrancar, el juego comprueba la carpeta donde descomprime su .crpack
    // (ROADMAP 3.5): 0 solo el id del paquete (como antes de la 3.0), 1 el
    // tamano y la fecha de cada archivo contra el manifiesto (barato, por
    // defecto), 2 ademas el XXH64 de cada archivo (lee todo). Lo que falte o
    // haya cambiado se vuelve a sacar del paquete. verify_assets= en game.ini.
    int verify_assets = 1;
    // Exportar solo lo que se usa de Assets/ (grafo de dependencias,
    // CramionCore/asset/AssetDependencies.h): las escenas de la compilacion,
    // Resources/ (y Mods/, TexturePacks/, Presets/), la lista de siempre, lo
    // que nombran los ajustes del proyecto y los scripts, y todo lo que eso
    // usa. Apagado (por defecto) = Assets/ entero, como siempre.
    bool export_only_used = false;
    std::vector<std::string> build_scenes;    // relativas a Assets; vacia = todas las escenas
    std::vector<std::string> always_include;  // archivos o carpetas (relativas a Assets) que van siempre
    // Como lee el juego su .crpack (3.1, PackMount.h): 0 en su sitio, sin
    // descomprimir (por defecto), salvo que un script de C++ parezca leer por
    // su cuenta la carpeta descomprimida (entonces como 1: exportPackMode,
    // ExportPack.h); 1 descomprimirlo al primer arranque, como antes
    // (pack_mode=extraer en game.ini); 2 en su sitio siempre (sin mirar los
    // scripts).
    int pack_mode = 0;
    // En su sitio, los archivos y carpetas (relativos a Assets, con '*' si hace falta) que los
    // scripts abren por su cuenta: el juego saca a disco solo esos (pack_loose= en game.ini).
    // Con alguno, Directo no pasa a Extraer.
    std::vector<std::string> loose_files;
};

struct BuildConfigs {
    int active = 0;
    std::vector<BuildConfig> configs;

    BuildConfig& current();
};

// Sin archivo (o danado): una configuracion "Predeterminada".
BuildConfigs loadBuildConfigs(const std::filesystem::path& file);
bool saveBuildConfigs(const std::filesystem::path& file, const BuildConfigs& configs);

// Lineas de game.ini para el juego exportado (sin la escena). En Android
// ademas el perfil movil y los controles tactiles.
std::string buildConfigIni(const BuildConfig& config, const std::string& game_name);

// Icono de un .exe (su grupo de iconos 1, el que usan el Explorador y la
// ventana): desde una imagen (se hacen 16..256 px) o un .ico tal cual. Solo
// Windows: en Linux devuelve false (el icono va en el .desktop).
bool setExeIcon(const std::filesystem::path& exe, const std::filesystem::path& image, std::string* error = nullptr);
bool isIconSource(const std::filesystem::path& file);
// El icono como PNG (hasta `size` px; de un .ico, su imagen PNG mas grande):
// el de los .desktop de Linux.
bool writeIconPng(const std::filesystem::path& image, const std::filesystem::path& png, int size = 256,
                  std::string* error = nullptr);

}  // namespace cramion::editor

#endif  // CRAMION_EDITOR_BUILD_CONFIG_H
