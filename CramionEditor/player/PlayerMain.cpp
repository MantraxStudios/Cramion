// CramionPlayer: el juego exportado desde el editor (Archivo > Exportar juego).
//
//   <Juego>/
//     <Juego>.exe      este programa
//     shaders/         SPIR-V del motor
//     Game/            el proyecto (Assets, ProjectSettings, .crproj),
//                      game.ini (escena inicial) y banner.png
//
// Al abrir muestra el banner del motor (la unica intro: desde el primer
// momento hasta que la escena inicial esta cargada) y despues juega: render, fisica (Jolt), scripts de C++ y visuales, audio, cinematicas,
// particulas e interfaz (Canvas).
//
// Android (libmain.so en un APK, NativeActivity): el mismo juego. El APK
// lleva assets/shaders, assets/Game (game.ini, banner.png) y el .crpack
// (o va aparte en un .obb). Se copian a los datos internos de la app la
// primera vez (o cuando cambia la compilacion) y el tactil se convierte en
// raton, teclas y ejes con los controles en pantalla (dm::TouchControls).
//
// Linux: el mismo juego que en Windows (ventana de X de CramionDM, sin
// backend de plataforma de ImGui: le llegan los eventos de la ventana).

#include <CramionCore/spline/Spline.h>
#include <CramionCore/terrain/TerrainGrid.h>
#include <CramionCore/world/WorldPartition.h>
#include <CramionCore/gameplay/Accessibility.h>
#include <CramionCore/project/Mods.h>
#include <CramionCore/ai/Crowd.h>
#include <CramionCore/profiling/Profiler.h>
#include <CramionFX/asset/LodCache.h>
#include <CramionFX/asset/Meshlets.h>
#include <CramionFX/vk/ShaderCompiler.h>
#include <CramionFX/asset/TextureCompression.h>
#include <CramionFX/asset/MobileTextures.h>
#include <CramionFX/asset/ImageFile.h>
#include <CramionCore/platform/CrashUpload.h>
#include <CramionCore/platform/MemoryPressure.h>
#include "GraphicsConfig.h"
#include "ImGuiLayer.h"
#include "LoadingScreen.h"
#include "ProfilerOverlay.h"
#include "SplashWindow.h"
#include "UiRenderer.h"

#include <CramionCore/cvar/CVar.h>
#include <CramionCore/scripting/DebugDraw.h>
#include <CramionCore/scripting/GameTime.h>
#include <CramionCore/jobs/JobSystem.h>
#include <CramionCore/scripting/CppScripts.h>
#include <CramionCore/scripting/ModEntry.h>
#include <CramionCore/scripting/NativeApi.h>
#include <CramionCore/CramionCore.h>
#include <CramionCore/ecs/FloatingOrigin.h>
#include <CramionCore/ecs/SceneReset.h>
#include <CramionCore/video/VideoSystem.h>
#include <CramionCore/project/DataPack.h>
#include <CramionCore/project/Pack.h>
#include <CramionCore/project/PackMount.h>
#include <CramionCore/project/TouchInterface.h>
#include <CramionCore/input/InputActions.h>
#include <CramionCore/gameplay/Localization.h>
#include <CramionCore/gameplay/SaveGame.h>
#include <CramionCore/xr/XrRig.h>
#include <CramionCore/fluid/Fluid.h>
#include <CramionCore/platform/Steam.h>
#include <CramionCore/replay/Replay.h>
#include <CramionCore/asset/LightmapUv.h>
#include <CramionCore/lighting/ProbeBaker.h>
#include <CramionCore/lighting/ReflectionProbes.h>
#include <CramionCore/twod/System2D.h>
#include <CramionCore/vfx/VisualEffect.h>
#include <CramionCore/net/WebSocket.h>
#include <CramionDM/CramionDM.h>
#include <CramionFX/CramionFX.h>
#include <CramionFX/core/ContentHash.h>

#include <imgui.h>
#include <nlohmann/json.hpp>
#if defined(_WIN32)
#include <imgui_impl_win32.h>
#elif !defined(__ANDROID__)
#include <cstdio>
#include <cstring>
#include <sys/wait.h>
#include <unistd.h>
#else
#include "AndroidSupport.h"

#include <CramionCore/net/Http.h>
#include <android_native_app_glue.h>

#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <thread>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>  // CommandLineToArgvW: las opciones del editor en UTF-8 (DevCli)
#endif
#include <cmath>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <future>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_set>
#include <unordered_map>
#include <utility>
#include <vector>

#if defined(_WIN32)
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);
#endif

namespace {

using namespace cramion;

// Lo que ve el jugador antes de que el juego tenga sus propios textos (barra de
// carga y ventanas de error), en el idioma del sistema: espanol o, en los demas,
// ingles (antes, un juego en ingles cargaba con los textos en espanol).
bool systemInSpanish() {
    static const bool spanish = gameplay::Localization::systemLanguage() == "es";
    return spanish;
}
const char* inSystemLanguage(const char* spanish, const char* english) { return systemInSpanish() ? spanish : english; }

std::string loadingText(const std::string& text) {
    if (systemInSpanish()) return text;
    static constexpr std::pair<std::string_view, std::string_view> kEnglish[] = {
        {"Cargando modelos", "Loading models"},  // antes que "Cargando", que empieza igual
        {"Cargando", "Loading"},
        {"Abriendo el paquete", "Opening the package"},
        {"Descomprimiendo assets", "Unpacking the assets"},
        {"Preparando los assets", "Preparing the assets"},
        {"Iniciando Vulkan", "Starting Vulkan"},
        {"Buscando el casco de VR", "Looking for the VR headset"},
        {"Compilando shaders", "Compiling shaders"},
        {"Leyendo la escena", "Reading the scene"},
        {"Subiendo modelos y texturas a la GPU", "Uploading models and textures to the GPU"},
        {"Preparando la fisica", "Preparing the physics"},
        {"Preparando la navegacion", "Preparing the navigation"},
        {"Generando los bloques", "Building the blocks"},
        {"Iniciando los scripts", "Starting the scripts"},
        {"Iniciando el juego", "Starting the game"},
        {"Listo", "Ready"},
    };
    for (const auto& [es, en] : kEnglish) {
        if (text.starts_with(es)) return std::string(en) + text.substr(es.size());  // "(3/40)" se queda
    }
    return text;
}

// Lanzado por el editor ("Jugar en red", EditorMultiPlay.cpp): el proyecto sin
// exportar, conectado al servidor dedicado y en su sitio del mosaico.
//   --project <carpeta>        el proyecto tal cual (sin la opcion: Game/ junto al ejecutable)
//   --scene <Assets/...>       la escena inicial (en vez de la de game.ini)
//   --scripts <dll>            los scripts de C++ que compilo el editor
//   --connect <host:puerto>    Network.connect en cuanto la primera escena esta lista
//   --window <x,y,ancho,alto>  en ventana, en ese sitio y de ese tamano, sin activarla
//   --instance <n>             registro, guardados y titulo aparte ("jugador n")
//   --mute                     sin sonido (bus Master en silencio)
//   --cvar <nombre>=<valor>    una CVar (se puede repetir), despues de las del
//                              proyecto (ProjectSettings/CVars.json); sin trucos
//   --profile <archivo>        captura del perfilador (.crtrace, Chrome Trace:
//                              ui.perfetto.dev) de los ultimos frames, una vez,
//   --profile-frames <n>       con n frames (120 por defecto)
//   --profile-at <segundos>    a los segundos de juego (30 por defecto, desde que
//                              aparece el juego)
//   --shot <archivo.png>       la camara del juego a un PNG, una vez (el mismo
//                              drawFrame, a una Render Texture del tamano de la
//                              ventana: tambien en un escritorio oculto),
//   --shot-at <segundos>       a los segundos de juego (35 por defecto, desde que
//                              empieza el juego y con el tiempo del juego)
//   --screen <png>@<segundos>  lo que sale por la pantalla (la vista principal,
//                              con su escalador, su trazado y su post-proceso),
//                              a los segundos de juego; se puede repetir
//   --graphics <clave>=<valor> un ajuste de Graphics (los de Graphics.options()):
//                              manda sobre el del jugador y el de los scripts;
//                              se puede repetir
//   --camera <x,y,z,x,y,z>     la camara fija ahi, mirando al segundo punto
//   --timings-at <segundos>    el tiempo de GPU de cada pasada en los 120 frames
//                              siguientes (en el registro)
//   --quit-at <segundos>       se cierra sola
//   --tour <archivo>           una lista de ordenes seguidas, una por linea, para
//                              comparar ajustes en la misma partida: wait <s>;
//                              graphics <clave>=<valor>; cvar <nombre>=<valor>;
//                              time <escala> (0 = el juego quieto);
//                              component <entidad>|<componente>|<json>;
//                              camera <x,y,z,x,y,z>; screen <png>;
//                              fly <x,y,z,x,y,z> <s> (la camara va hasta ahi en
//                              ese tiempo, sin esperar); burst <x,y,z,x,y,z> <n>
//                              <nombre> (lo mismo en n frames iguales, con cada
//                              uno en nombre_000.png: parpadeos y saltos);
//                              timings <nombre> [frames] (media y maximo); quit
// Sin ninguna, el juego exportado de siempre.
struct DevCli {
    std::filesystem::path project;
    std::string scene;  // UTF-8, relativa a Assets
    std::filesystem::path scripts;
    std::string connect;
    bool has_window = false;
    int window[4] = {0, 0, 0, 0};
    int instance = 0;
    bool mute = false;
    std::vector<std::string> cvars;  // "nombre=valor"
    std::filesystem::path profile;
    int profile_frames = 120;
    float profile_at = 30.0f;
    std::filesystem::path shot;
    float shot_at = 35.0f;
    std::vector<std::pair<std::filesystem::path, float>> screens;
    std::vector<std::string> graphics;  // "clave=valor"
    bool has_camera = false;
    float camera[6] = {};
    float timings_at = -1.0f;
    float quit_at = -1.0f;
    std::filesystem::path tour;
};
DevCli g_dev_cli;

#if !defined(__ANDROID__)
// Las opciones de DevCli de los argumentos (en UTF-8); las demas no las toca.
void parseDevCli(const std::vector<std::string>& args) {
    const auto path = [](const std::string& text) { return std::filesystem::path(std::u8string(text.begin(), text.end())); };
    for (std::size_t i = 1; i < args.size(); ++i) {
        const std::string& a = args[i];
        const bool has_next = i + 1 < args.size();
        if (a == "--project" && has_next) {
            g_dev_cli.project = path(args[++i]);
        } else if (a == "--scene" && has_next) {
            g_dev_cli.scene = args[++i];
        } else if (a == "--scripts" && has_next) {
            g_dev_cli.scripts = path(args[++i]);
        } else if (a == "--connect" && has_next) {
            g_dev_cli.connect = args[++i];
        } else if (a == "--window" && has_next) {
            int v[4] = {0, 0, 0, 0};
            if (std::sscanf(args[++i].c_str(), "%d,%d,%d,%d", &v[0], &v[1], &v[2], &v[3]) == 4 && v[2] > 0 && v[3] > 0) {
                g_dev_cli.has_window = true;
                for (int k = 0; k < 4; ++k) g_dev_cli.window[k] = v[k];
            }
        } else if (a == "--instance" && has_next) {
            g_dev_cli.instance = std::max(0, std::atoi(args[++i].c_str()));
        } else if (a == "--mute") {
            g_dev_cli.mute = true;
        } else if (a == "--cvar" && has_next) {
            g_dev_cli.cvars.push_back(args[++i]);
        } else if (a == "--profile" && has_next) {
            g_dev_cli.profile = path(args[++i]);
        } else if (a == "--profile-frames" && has_next) {
            g_dev_cli.profile_frames = std::clamp(std::atoi(args[++i].c_str()), 1, 600);
        } else if (a == "--profile-at" && has_next) {
            g_dev_cli.profile_at = std::max(0.0f, static_cast<float>(std::atof(args[++i].c_str())));
        } else if (a == "--shot" && has_next) {
            g_dev_cli.shot = path(args[++i]);
        } else if (a == "--shot-at" && has_next) {
            g_dev_cli.shot_at = std::max(0.0f, static_cast<float>(std::atof(args[++i].c_str())));
        } else if (a == "--screen" && has_next) {
            const std::string& value = args[++i];
            const std::size_t at = value.rfind('@');
            if (at != std::string::npos && at > 0) {
                g_dev_cli.screens.emplace_back(path(value.substr(0, at)),
                                               static_cast<float>(std::atof(value.c_str() + at + 1)));
            }
        } else if (a == "--graphics" && has_next) {
            g_dev_cli.graphics.push_back(args[++i]);
        } else if (a == "--camera" && has_next) {
            float* c = g_dev_cli.camera;
            g_dev_cli.has_camera =
                std::sscanf(args[++i].c_str(), "%f,%f,%f,%f,%f,%f", c, c + 1, c + 2, c + 3, c + 4, c + 5) == 6;
        } else if (a == "--timings-at" && has_next) {
            g_dev_cli.timings_at = static_cast<float>(std::atof(args[++i].c_str()));
        } else if (a == "--quit-at" && has_next) {
            g_dev_cli.quit_at = static_cast<float>(std::atof(args[++i].c_str()));
        } else if (a == "--tour" && has_next) {
            g_dev_cli.tour = path(args[++i]);
        }
    }
}

// El nombre del ejecutable con la instancia: registro, guardados e informes de
// cierre aparte para cada jugador de "Jugar en red".
std::filesystem::path devStem(std::filesystem::path stem) {
    if (g_dev_cli.instance > 0) stem += "_" + std::to_string(g_dev_cli.instance);
    return stem;
}
#endif

// Tope de FPS del juego (Graphics "fps_limit"). Cada frame tiene su hora de
// salida (la anterior + 1/tope): si va por delante, espera; si se retrasa mas
// de un frame, la cuenta empieza de nuevo (sin rafagas para recuperar). La
// espera es un temporizador de alta resolucion de Windows (sin el, Sleep
// redondea a 15,6 ms) y el ultimo medio milisegundo, activa.
class FrameLimiter {
public:
    void wait(int fps) {
        using Clock = std::chrono::steady_clock;
        if (fps <= 0) {
            fps_ = 0;
            return;
        }
        const Clock::duration period = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(1.0 / fps));
        Clock::time_point now = Clock::now();
        if (fps != fps_ || now - next_ > period) next_ = now;  // tope nuevo o frame lento: sin deuda
        fps_ = fps;
        next_ += period;
        const auto spin = std::chrono::microseconds(500);
        if (next_ - now > spin) sleepFor(next_ - now - spin);
        while (Clock::now() < next_) std::this_thread::yield();
    }
    ~FrameLimiter() {
#if defined(_WIN32)
        if (timer_ != nullptr) CloseHandle(timer_);
#endif
    }

private:
    void sleepFor(std::chrono::steady_clock::duration d) {
#if defined(_WIN32)
        if (timer_ == nullptr && !timer_failed_) {
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif
            timer_ = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
            timer_failed_ = timer_ == nullptr;  // Windows anterior a 10 1803: sleep_for
        }
        if (timer_ != nullptr) {
            LARGE_INTEGER due{};
            due.QuadPart = -static_cast<LONGLONG>(std::chrono::duration_cast<std::chrono::nanoseconds>(d).count() / 100);
            if (due.QuadPart < 0 && SetWaitableTimer(timer_, &due, 0, nullptr, nullptr, FALSE)) {
                WaitForSingleObject(timer_, INFINITE);
                return;
            }
        }
#endif
        std::this_thread::sleep_for(d);
    }

    std::chrono::steady_clock::time_point next_{};
    int fps_ = 0;
#if defined(_WIN32)
    HANDLE timer_ = nullptr;
    bool timer_failed_ = false;
#endif
};

#if defined(_WIN32)
std::filesystem::path exeFolder() {
    wchar_t buffer[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, buffer, MAX_PATH);
    return std::filesystem::path(buffer).parent_path();
}
#elif !defined(__ANDROID__)
// Linux: este ejecutable (/proc/self/exe) y su carpeta.
std::filesystem::path exePath() {
    std::error_code error;
    const std::filesystem::path self = std::filesystem::read_symlink("/proc/self/exe", error);
    return error ? std::filesystem::path("CramionPlayer") : self;
}
std::filesystem::path exeFolder() { return exePath().parent_path(); }
#endif

std::string readIniValue(const std::filesystem::path& file, const std::string& key) {
    std::ifstream in(file);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();  // escrito en Windows (CRLF), leido en Android
        const std::size_t eq = line.find('=');
        if (eq != std::string::npos && line.substr(0, eq) == key) return line.substr(eq + 1);
    }
    return {};
}

#if defined(_WIN32)
std::wstring widen(const std::string& text) {
    if (text.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), n);
    return out;
}

// <Juego>.exe --run-tests [--junit resultados.xml] (solo Windows: en Android
// la NativeActivity no recibe argumentos). Ver main() y test_step en runPlayer.
struct TestCli {
    bool enabled = false;
    std::filesystem::path junit;
};
TestCli g_test_cli;
// Codigo de salida de las pruebas (-1 = no terminaron): 0 todas bien, 1 alguna
// fallo, 2 no hay pruebas, 3 el juego no llego a ejecutarlas. Atomico: lo lee
// el vigilante del cierre desde su hilo.
std::atomic<int> g_test_exit{-1};

// Sin cuadros de dialogo con --run-tests: en integracion continua nadie los cierra.
void showError(const std::string& message) {
    if (g_test_cli.enabled) {
        std::cerr << "[Juego] Error: " << message << std::endl;
        return;
    }
    MessageBoxA(nullptr, message.c_str(), "Cramion", MB_ICONERROR);
}

// GPU-CUELGUE: la GPU se colgo (o se dio por perdida tras CRAMION_GPU_TIMEOUT_MS). Antes el
// desenrollado se atascaba esperando a la GPU y el juego quedaba congelado para siempre, sin
// mensaje. Ahora: un aviso (una sola vez) que ofrece volver a abrir el juego con la misma linea
// de comandos (la del launcher, con la sesion) y el proceso se termina sin destructores.
std::atomic<bool> g_aviso_gpu{false};
#if defined(_WIN32)
void relanzarJuego() {
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::wstring linea = GetCommandLineW();
    if (CreateProcessW(nullptr, linea.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        std::cout << "[Juego] GPU perdida: el juego se vuelve a abrir" << std::endl;
    }
}
#endif
// true si este hilo mostro el aviso (los demas no lo repiten).
bool avisoGpuPerdida(const std::string& detalle) {
    if (g_aviso_gpu.exchange(true)) return false;
    std::cout.flush();
    std::cerr.flush();
    if (g_test_cli.enabled) {
        std::cerr << "[Juego] Error: la GPU dejo de responder: " << detalle << std::endl;
        return true;
    }
#if defined(_WIN32)
    std::string message = inSystemLanguage(
        "La tarjeta grafica dejo de responder y el juego tiene que reiniciarse.\n\n"
        "Tu progreso guardado se conserva. Pulsa Aceptar para volver a abrir el juego.\n\n"
        "Si se repite a menudo: actualiza el driver de la GPU y cierra superposiciones (OBS, "
        "grabadores, overlays).\n\nDetalle: ",
        "The graphics card stopped responding and the game has to restart.\n\n"
        "Your saved progress is safe. Press OK to open the game again.\n\n"
        "If it happens often: update the graphics driver and close overlays (OBS, screen "
        "recorders).\n\nDetails: ") + detalle;
    const auto report = cramion::gfx::VulkanDevice::deviceLostReport();
    if (!report.file.empty()) message += inSystemLanguage("\nInforme: ", "\nReport: ") + report.file.string();
    const int r = MessageBoxA(nullptr, message.c_str(), "Cramion", MB_OKCANCEL | MB_ICONWARNING | MB_TOPMOST);
    if (r == IDOK) relanzarJuego();
#else
    std::cerr << "[Juego] Error: la GPU dejo de responder: " << detalle << std::endl;
#endif
    return true;
}

// Una linea de las pruebas: al log y a la consola de quien lanzo el juego (o
// al archivo al que redirige la salida). El juego es de ventana (sin consola
// propia) y su log va a %LOCALAPPDATA%, que en integracion continua no se ve.
void testPrint(const std::string& line) {
    std::cout << line << std::endl;
    static const HANDLE out = [] {
        HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
        if ((h == nullptr || h == INVALID_HANDLE_VALUE) && AttachConsole(ATTACH_PARENT_PROCESS)) {
            h = CreateFileW(L"CONOUT$", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        }
        return h;
    }();
    if (out == nullptr || out == INVALID_HANDLE_VALUE) return;
    const std::string text = line + "\r\n";
    DWORD written = 0;
    WriteFile(out, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
}
#elif !defined(__ANDROID__)
// Linux: UTF-8 a UTF-32 (wchar_t), para el titulo de la ventana.
std::wstring widen(const std::string& text) {
    std::wstring out;
    for (std::size_t i = 0; i < text.size();) {
        char32_t c = static_cast<unsigned char>(text[i++]);
        int extra = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
        if (extra > 0) c &= (0x3F >> extra);
        for (; extra > 0 && i < text.size() && (static_cast<unsigned char>(text[i]) & 0xC0) == 0x80; --extra) {
            c = (c << 6) | (static_cast<unsigned char>(text[i++]) & 0x3F);
        }
        out.push_back(static_cast<wchar_t>(c));
    }
    return out;
}

// <Juego> --run-tests [--junit resultados.xml] (como en Windows).
struct TestCli {
    bool enabled = false;
    std::filesystem::path junit;
};
TestCli g_test_cli;
std::atomic<int> g_test_exit{-1};
// La salida estandar original (la de quien lanzo el juego): cout va al log.
int g_console = -1;

void showError(const std::string& message) {
    std::cerr << "[Juego] Error: " << message << std::endl;
    if (g_console >= 0) {
        const std::string text = "[Juego] Error: " + message + "\n";
        (void)!::write(g_console, text.data(), text.size());
    }
    if (g_test_cli.enabled) return;
    // Cuadro de error del escritorio si hay alguno (zenity, kdialog o xmessage).
    if (std::getenv("DISPLAY") == nullptr && std::getenv("WAYLAND_DISPLAY") == nullptr) return;
    const pid_t child = fork();
    if (child == 0) {
        execlp("zenity", "zenity", "--error", "--title=Cramion", "--no-markup", "--text", message.c_str(),
               static_cast<char*>(nullptr));
        execlp("kdialog", "kdialog", "--title", "Cramion", "--error", message.c_str(), static_cast<char*>(nullptr));
        execlp("xmessage", "xmessage", "-center", message.c_str(), static_cast<char*>(nullptr));
        _exit(127);
    }
    if (child > 0) {
        int status = 0;
        waitpid(child, &status, 0);
    }
}

// Una linea de las pruebas: al log y a la consola de quien lanzo el juego.
void testPrint(const std::string& line) {
    std::cout << line << std::endl;
    if (g_console < 0) return;
    const std::string text = line + "\n";
    (void)!::write(g_console, text.data(), text.size());
}
#else
std::wstring widen(const std::string& text) { return std::wstring(text.begin(), text.end()); }

struct TestCli {
    bool enabled = false;
    std::filesystem::path junit;
};
TestCli g_test_cli;  // en Android siempre apagado (no hay linea de comandos)
std::atomic<int> g_test_exit{-1};

void testPrint(const std::string& line) { std::cout << line << std::endl; }

void showError(const std::string& message) { std::cerr << "[Juego] Error: " << message << std::endl; }

// Copia del APK a los datos internos lo que el juego lee de disco: los
// shaders del motor y Game/ (game.ini, banner.png). El .crpack no (es
// grande: se descomprime directo mas tarde). Solo si cambio la compilacion
// (build= de game.ini) o falta algo.
bool installFromApk(const std::filesystem::path& root, std::string* error) {
    const std::filesystem::path stamp = root / ".apk_build";
    std::string apk_ini;
    {
        const std::filesystem::path probe = root / ".game_ini_apk";
        if (!android::extractAsset("Game/game.ini", probe, nullptr, error)) return false;
        apk_ini = readIniValue(probe, "build");
        std::error_code e;
        std::filesystem::remove(probe, e);
    }
    std::string installed;
    std::ifstream(stamp) >> installed;
    std::error_code e;
    if (!apk_ini.empty() && installed == apk_ini && std::filesystem::exists(root / "shaders", e) &&
        std::filesystem::exists(root / "Game" / "game.ini", e)) {
        return true;
    }
    std::filesystem::remove_all(root / "shaders", e);
    for (const std::string& name : android::assetFolder("shaders")) {
        if (!android::extractAsset("shaders/" + name, root / "shaders" / name, nullptr, error)) return false;
    }
    // Los del modo compatible (los que usan los moviles).
    for (const std::string& name : android::assetFolder("shaders/compat")) {
        if (!android::extractAsset("shaders/compat/" + name, root / "shaders" / "compat" / name, nullptr, error)) {
            return false;
        }
    }
    // Fuentes de los shaders de superficie (shaders/source).
    for (const std::string& name : android::assetFolder("shaders/source")) {
        if (!android::extractAsset("shaders/source/" + name, root / "shaders" / "source" / name, nullptr, error)) return false;
    }
    for (const std::string& name : android::assetFolder("Game")) {
        if (name.size() > 7 && name.substr(name.size() - 7) == ".crpack") continue;
        if (!android::extractAsset("Game/" + name, root / "Game" / name, nullptr, error)) return false;
    }
    std::ofstream(stamp) << apk_ini;
    return true;
}
#endif

#if defined(__ANDROID__)
// Pruebas en el movil: <almacenamiento externo de la app>/CVars.json (adb push
// a /sdcard/Android/data/<paquete>/files/CVars.json) pisa las CVars al arrancar
// y en vivo (se relee al cambiar, como mucho una vez por segundo). Sin el
// archivo no hace nada.
std::filesystem::path g_android_cvars_file;
void pollAndroidCVars(bool force) {
    if (g_android_cvars_file.empty()) return;
    static std::filesystem::file_time_type last{};
    static auto next_check = std::chrono::steady_clock::now();
    const auto now = std::chrono::steady_clock::now();
    if (!force && now < next_check) return;
    next_check = now + std::chrono::seconds(1);
    std::error_code e;
    const auto stamp = std::filesystem::last_write_time(g_android_cvars_file, e);
    if (e || stamp == last) return;
    last = stamp;
    std::ifstream in(g_android_cvars_file, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    cvar::Registry::instance().loadJson(text);
    std::cout << "[CVars] " << g_android_cvars_file.string() << ": " << text << std::endl;
}
// En que se va el "Render (CPU)" del movil: las fases de drawFrame sumadas
// entre dos lineas de [Rendimiento] (linea [Render CPU]).
gfx::VulkanRenderer::FrameTimings g_render_cpu;
void addRenderTimings(const gfx::VulkanRenderer::FrameTimings& t) {
    g_render_cpu.fence_wait_ms += t.fence_wait_ms;
    g_render_cpu.actors_ms += t.actors_ms;
    g_render_cpu.acquire_ms += t.acquire_ms;
    g_render_cpu.uniforms_ms += t.uniforms_ms;
    g_render_cpu.record_ms += t.record_ms;
    g_render_cpu.submit_ms += t.submit_ms;
    g_render_cpu.present_ms += t.present_ms;
    g_render_cpu.upload_ms += t.upload_ms;
    g_render_cpu.stream_ms += t.stream_ms;
    g_render_cpu.culling_ms += t.culling_ms;
    for (const auto& [name, ms] : t.passes) {
        auto it = std::find_if(g_render_cpu.passes.begin(), g_render_cpu.passes.end(),
                               [&](const auto& p) { return p.first == name; });
        if (it == g_render_cpu.passes.end()) g_render_cpu.passes.emplace_back(name, ms);
        else it->second += ms;
    }
}
void printRenderTimings(double frames) {
    auto& t = g_render_cpu;
    const auto f = [&](float v) { return static_cast<double>(v) / frames; };
    std::cout << "[Render CPU] ms por frame: espera " << f(t.fence_wait_ms) << ", actores " << f(t.actors_ms)
              << " (streaming " << f(t.stream_ms) << ", culling " << f(t.culling_ms) << "), imagen " << f(t.acquire_ms)
              << ", uniforms " << f(t.uniforms_ms) << ", grabar " << f(t.record_ms) << ", enviar " << f(t.submit_ms) << " (present " << f(t.present_ms) << ")"
              << ", subidas " << f(t.upload_ms) << " | grabar pases:";
    std::sort(t.passes.begin(), t.passes.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
    for (std::size_t i = 0; i < t.passes.size() && i < 8; ++i) std::cout << " " << t.passes[i].first << " " << f(t.passes[i].second);
    std::cout << std::endl;
    t = {};
}
#endif

// Android: usar las texturas ASTC/ETC2 del paquete (si las trae).
cvar::CVar<bool> g_mobile_textures("render.MobileTextures", true,
                                   "Android: subir tal cual las texturas ASTC/ETC2 que trae el paquete (si la GPU las "
                                   "lee); apagado, se descomprimen a RGBA8 como antes",
                                   cvar::RequiresRestart);
// Con CRAMION_PERF_LOG=1, los frames mas lentos que esto se explican en el
// log (como el editor), como mucho uno por segundo.
cvar::CVar<float> g_slow_frame_ms("perf.SlowFrameMs", 150.0f,
                                  "Frames mas lentos que esto (ms) se explican en el log (con CRAMION_PERF_LOG=1)",
                                  cvar::Saved, 5.0f, 10000.0f);

#if defined(_WIN32)
// Hz de la pantalla en la que esta la ventana (0 si no se saben: Windows
// devuelve 0 o 1 para "los del hardware").
float displayRefreshRate(HWND hwnd) {
    MONITORINFOEXW monitor{};
    monitor.cbSize = sizeof(monitor);
    if (!GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &monitor)) return 0.0f;
    DEVMODEW mode{};
    mode.dmSize = sizeof(mode);
    if (!EnumDisplaySettingsW(monitor.szDevice, ENUM_CURRENT_SETTINGS, &mode)) return 0.0f;
    return mode.dmDisplayFrequency > 1 ? static_cast<float>(mode.dmDisplayFrequency) : 0.0f;
}
#elif !defined(__ANDROID__)
// Linux: sin XRandR enlazado no se saben los Hz (0: shippedGraphics usa los
// de siempre).
float displayRefreshRate(HWND) { return 0.0f; }
#endif

std::string xmlEscape(const std::string& text) {
    std::string out;
    for (const char c : text) {
        switch (c) {
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '&': out += "&amp;"; break;
            case '"': out += "&quot;"; break;
            default: out += c;
        }
    }
    return out;
}

// El escalador que se usa de verdad (DLSS sin una RTX acaba en TAA).
const char* upscalerName(gfx::Upscaler upscaler) {
    switch (upscaler) {
        case gfx::Upscaler::Off: return "ninguno";
        case gfx::Upscaler::Taa: return "TAA";
        case gfx::Upscaler::Fsr1: return "FSR 1";
        case gfx::Upscaler::Fsr3: return "FSR 3";
        case gfx::Upscaler::Dlss: return "DLSS";
    }
    return "?";
}

}  // namespace

int runPlayer() {
    using namespace cramion;
#if defined(_WIN32)
    // GPU-CUELGUE: drawFrame avisa aqui (hilo principal) antes de relanzar la excepcion. Si el
    // cierre se atasca (destructores esperando a una GPU colgada), a los 6 s el vigilante avisa,
    // relanza el juego y termina el proceso: nunca se queda congelado.
    gfx::VulkanDevice::setDeviceLostHandler([](const gfx::VulkanDevice::DeviceLostReport& report) {
        std::cout << "[Juego] GPU perdida (" << report.where << "): cerrando" << std::endl;
        std::thread([where = report.where] {
            std::this_thread::sleep_for(std::chrono::seconds(6));
            if (g_aviso_gpu.load()) return;  // el hilo principal llego al aviso (y termina el)
            std::cout << "[Juego] GPU perdida: el cierre se atasco, se termina el proceso" << std::endl;
            if (!avisoGpuPerdida(where)) return;
            std::cout.flush();
            std::cerr.flush();
            TerminateProcess(GetCurrentProcess(), 1);
        }).detach();
    });
#endif
    try {
#if defined(_WIN32)
        ImGui_ImplWin32_EnableDpiAwareness();
        const std::filesystem::path root = exeFolder();
        const std::filesystem::path game = g_dev_cli.project.empty() ? root / "Game" : g_dev_cli.project;
        wchar_t exe_path[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, exe_path, MAX_PATH);
        const std::filesystem::path exe_stem = devStem(std::filesystem::path(exe_path).stem());
        const std::u8string stem_u8 = exe_stem.u8string();
        const std::string game_name(stem_u8.begin(), stem_u8.end());

        // Sin consola: la salida y los crashes van a %LOCALAPPDATA%/Cramion.
        editor::installCrashHandler(game_name);
        static std::ofstream log_file(editor::localDataFolder("Logs") / std::filesystem::path(exe_stem).concat(".log"));
        editor::setCrashLogFile(editor::localDataFolder("Logs") / std::filesystem::path(exe_stem).concat(".log"));
        if (log_file) {
            std::cout.rdbuf(log_file.rdbuf());
            std::cerr.rdbuf(log_file.rdbuf());
        }
#elif !defined(__ANDROID__)
        // Linux: como en Windows; la salida va al log de
        // ~/.local/share/Cramion/Logs (la consola, si la hay, sigue en g_console).
        const std::filesystem::path root = exeFolder();
        const std::filesystem::path game = g_dev_cli.project.empty() ? root / "Game" : g_dev_cli.project;
        const std::filesystem::path exe_stem = devStem(exePath().stem());
        const std::u8string stem_u8 = exe_stem.u8string();
        const std::string game_name(stem_u8.begin(), stem_u8.end());

        editor::installCrashHandler(game_name);
        static std::ofstream log_file(editor::localDataFolder("Logs") / std::filesystem::path(exe_stem).concat(".log"));
        editor::setCrashLogFile(editor::localDataFolder("Logs") / std::filesystem::path(exe_stem).concat(".log"));
        if (log_file) {
            g_console = ::dup(STDOUT_FILENO);
            std::cout.rdbuf(log_file.rdbuf());
            std::cerr.rdbuf(log_file.rdbuf());
        }
#else
        // Android: todo en los datos internos de la app; los logs a logcat.
        const std::filesystem::path root = android::dataRoot();
        const std::filesystem::path game = g_dev_cli.project.empty() ? root / "Game" : g_dev_cli.project;
        const std::filesystem::path exe_stem = "Game";
        const std::string game_name = "Game";
        android::redirectLogs(editor::localDataFolder("Logs") / "Game.log");
        editor::installCrashHandler(game_name);
        editor::setCrashLogFile(editor::localDataFolder("Logs") / "Game.log");
        {
            std::string error;
            if (!installFromApk(root, &error)) {
                showError("No se pudieron preparar los archivos del juego: " + error);
                return EXIT_FAILURE;
            }
        }
        gfx::shaders::setDirectory(root / "shaders");
#endif
        // Desde aqui cuenta el arranque: el banner (al menos kBannerMinSeconds)
        // y las marcas "[Arranque] <fase>: X s" del log, con std::endl (el log
        // va con buffer: sin vaciarlo, las lineas llegaban todas al final).
        const auto launch_time = std::chrono::steady_clock::now();
        const auto startup_mark = [launch_time](const std::string& what) {
            char line[256];
            std::snprintf(line, sizeof(line), "[Arranque] %s: %.2f s", what.c_str(),
                          std::chrono::duration<double>(std::chrono::steady_clock::now() - launch_time).count());
            std::cout << line << std::endl;
        };

        // Configuracion de compilacion (game.ini): titulo, ventana y FPS.
        const std::filesystem::path ini = game / "game.ini";
        // Informe del cierre anterior (Crashes/<juego>.pending) y, si la
        // configuracion de compilacion tiene direccion (crash_report_url=,
        // apagado por defecto), su envio en segundo plano (CrashUpload.h),
        // solo con el permiso del jugador: "siempre" lo envia ya, "nunca"
        // vacia la cola y sin decidir se le pregunta (dialogo, abajo).
        const std::filesystem::path crash_folder = editor::localDataFolder("Crashes");
        crash::UploadConfig crash_upload;
        bool crash_prompt = false;
        {
            const std::string version = readIniValue(ini, "version");
            if (!version.empty()) editor::setCrashContext("Version del juego", version);
            const std::string crash_url = readIniValue(ini, "crash_report_url");
            crash::setPlayerConsentStore(crash_folder, game_name, !crash_url.empty());
            const std::filesystem::path pending = editor::pendingCrashReport(game_name);
            if (!pending.empty()) {
                std::cout << "[Crash] La sesion anterior se cerro por un error; informe en "
                          << std::string(reinterpret_cast<const char*>(pending.u8string().c_str())) << "\n";
                if (!crash_url.empty()) crash::queueReport(crash_folder, game_name, pending);
            }
            if (!crash_url.empty()) {
                crash_upload.url = crash_url;
                crash_upload.app = game_name;
                crash_upload.version = version;
                switch (crash::playerConsent()) {
                    case crash::Consent::Always:
                        crash::uploadQueuedAsync(crash_upload, crash_folder, game_name);
                        break;
                    case crash::Consent::Never:
                        crash::clearQueue(crash_folder, game_name);
                        break;
                    case crash::Consent::Ask:
                        crash_prompt = !crash::queuedReports(crash_folder, game_name).empty();
                        break;
                }
            }
        }
        std::string title = readIniValue(ini, "title");
        if (title.empty()) title = game_name;
        // Jugar en red: el nombre del proyecto y que jugador es.
        if (!g_dev_cli.project.empty() && readIniValue(ini, "title").empty()) {
            const std::u8string folder_name = g_dev_cli.project.filename().u8string();
            if (!folder_name.empty()) title.assign(folder_name.begin(), folder_name.end());
        }
        if (g_dev_cli.instance > 0) title += " - jugador " + std::to_string(g_dev_cli.instance);
        const std::string window_setting = readIniValue(ini, "window");
        int window_mode =
            window_setting.empty() ? 0 : std::clamp(std::atoi(window_setting.c_str()), 0, editor::kWindowModeCount - 1);
        int window_width = std::clamp(std::atoi(readIniValue(ini, "width").c_str()), 0, 16384);
        int window_height = std::clamp(std::atoi(readIniValue(ini, "height").c_str()), 0, 16384);
        // Lo que el jugador eligio y guardo desde el juego (Graphics::save()
        // desde un script) manda sobre la configuracion de compilacion.
        const std::filesystem::path player_graphics =
            editor::localDataFolder("Saves") / std::filesystem::path(exe_stem).concat(".graphics.ini");
        {
            editor::WindowMode saved_mode = static_cast<editor::WindowMode>(window_mode);
            if (editor::readWindowSettings(player_graphics, saved_mode, window_width, window_height)) {
                window_mode = static_cast<int>(saved_mode);
            }
        }
        // Sin tamano (o menor que 320x240): el de siempre, 1600x900.
        if (window_width < 320) window_width = 1600;
        if (window_height < 240) window_height = 900;
        const bool show_fps = readIniValue(ini, "show_fps") == "1";
        // "Mostrar progreso de carga del motor" (configuracion de compilacion,
        // apagado por defecto): la barra del motor al cambiar de escena y la
        // linea de progreso del banner. Sin ella, el juego pone su propia
        // pantalla de carga (Scene.loadAsync) y el motor no dibuja nada encima.
        const bool show_engine_loading = readIniValue(ini, "show_engine_loading") == "1";
        // Realidad virtual (OpenXR): si hay casco, el juego se ve en el; la
        // ventana queda de espejo. Sin runtime o sin casco, sigue sin VR.
        const bool vr_requested = readIniValue(ini, "vr") == "1";
        // vr_runtime=auto|steamvr|meta|system (sin la linea: automatico, que
        // prueba SteamVR si esta abierto, el activo de Windows y Meta).
        const xr::RuntimeChoice vr_runtime = xr::runtimeChoiceFromKey(readIniValue(ini, "vr_runtime"));
        // Una camara por ojo (estereo). vr_mono=1: una sola imagen para los dos
        // ojos (la mitad de coste, sin profundidad).
        const bool vr_stereo = readIniValue(ini, "vr_mono") != "1";

        // Mosaico de "Jugar en red" (--window): en ventana y de ese tamano.
        if (g_dev_cli.has_window) {
            window_mode = static_cast<int>(editor::WindowMode::Windowed);
            window_width = std::max(g_dev_cli.window[2], 320);
            window_height = std::max(g_dev_cli.window[3], 240);
        }
        // El banner del juego (la exportacion deja el del motor en
        // Game/banner.png); sin el (--project desde el editor), el del motor
        // que esta junto al ejecutable.
        std::filesystem::path banner = game / "banner.png";
#if !defined(__ANDROID__)
        {
            std::error_code banner_error;
            const std::filesystem::path engine_banner = root / "player_banner.png";
            if (!std::filesystem::is_regular_file(banner, banner_error) &&
                std::filesystem::is_regular_file(engine_banner, banner_error)) {
                banner = engine_banner;
            }
        }
#endif
        // Ventana de arranque (Windows, SplashWindow.h), como la de Unreal: el
        // banner, el nombre del juego y una barra de progreso en una ventana
        // pequena con SU hilo, que se pinta y responde aunque el juego este
        // ocupado (Vulkan, shaders, la escena, los primeros frames). La del
        // juego nace oculta y aparece cuando ya corre fluido (abajo, "reveal").
        // Sin ella (--window del mosaico de Jugar en red o
        // CRAMION_NO_SPLASH=1): el banner dentro de la ventana, como antes.
        editor::SplashWindow splash;
        bool use_splash = false;
#if defined(_WIN32)
        {
            const char* no_splash = std::getenv("CRAMION_NO_SPLASH");
            const char* no_activate = std::getenv("CRAMION_NO_ACTIVATE");
            if (!g_dev_cli.has_window && (no_splash == nullptr || no_splash[0] == '\0' || no_splash[0] == '0')) {
                editor::SplashWindow::Config splash_config;
                splash_config.image = banner;
                splash_config.title = widen(title);
                if (const std::string version = readIniValue(ini, "version"); !version.empty()) {
                    splash_config.detail = widen(version);
                }
                // CRAMION_NO_ACTIVATE=1 (pruebas): sin quitar el foco a nadie.
                splash_config.activate = no_activate == nullptr || no_activate[0] != '1';
                use_splash = splash.open(splash_config);
                startup_mark(use_splash ? "Ventana de arranque" : "Ventana de arranque (no se pudo abrir)");
            }
        }
#endif
        // Progreso del arranque entero (0..1, nunca hacia atras) y lo que se
        // esta haciendo: la ventana de arranque y el banner del juego (Android,
        // Linux). Con mutex: el aviso del renderizador podria llegar de otro hilo.
        std::mutex startup_mutex;
        float startup_fraction = 0.0f;
        std::string startup_text = loadingText("Cargando");
        const auto startup_progress = [&](float fraction, const std::string& text) {
            std::lock_guard lock(startup_mutex);
            startup_fraction = std::max(startup_fraction, std::clamp(fraction, 0.0f, 1.0f));
            if (!text.empty()) startup_text = loadingText(text);
            if (use_splash) splash.setProgress(startup_fraction, startup_text);
        };
        const auto startup_state = [&](float& fraction, std::string& text) {
            std::lock_guard lock(startup_mutex);
            fraction = startup_fraction;
            text = startup_text;
        };
        // Tramos de la barra: assets, renderizador (shaders) y la escena; el
        // resto, los primeros frames del juego. En Android los assets se
        // preparan despues del renderizador.
#if defined(__ANDROID__)
        constexpr float kRendererStart = 0.02f, kRendererSpan = 0.23f;
        constexpr float kUnpackStart = 0.25f, kUnpackSpan = 0.11f;
#else
        constexpr float kUnpackStart = 0.02f, kUnpackSpan = 0.10f;
        constexpr float kRendererStart = 0.12f, kRendererSpan = 0.24f;
#endif
        constexpr float kSceneStart = 0.38f, kSceneSpan = 0.56f;

        dm::Window window;
        dm::WindowConfig window_config{.title = widen(title),
                                       .width = static_cast<std::uint32_t>(window_width),
                                       .height = static_cast<std::uint32_t>(window_height),
                                       .maximized = window_mode == 0};
#if defined(_WIN32)
        window_config.visible = !use_splash;
#endif
        if (!window.create(window_config)) {
            splash.close();
            showError(inSystemLanguage("No se pudo crear la ventana.", "The window could not be created."));
            return EXIT_FAILURE;
        }
#if defined(__ANDROID__)
        // Resolucion de la imagen del juego (antes del renderizador y la
        // interfaz, que la toman de la ventana): el lado corto como mucho el
        // de la configuracion; 0 = segun la calidad. La pantalla la escala.
        {
            const std::string quality = readIniValue(ini, "android_quality");
            const int level = quality.empty() ? 0 : std::clamp(std::atoi(quality.c_str()), 0, 3);
            const int resolution = std::atoi(readIniValue(ini, "android_resolution").c_str());
            static constexpr std::uint32_t kAutomatic[] = {720, 900, 1080, 0};
            window.setMaxShortSide(resolution > 0   ? static_cast<std::uint32_t>(resolution)
                                   : resolution < 0 ? 0u
                                                    : kAutomatic[level]);
        }
#endif
#if defined(_WIN32)
        if (use_splash) {
            // Oculta, pero ya del tamano con el que va a aparecer: la swapchain
            // y el G-buffer nacen asi y no se rehacen al mostrarla. El modo
            // (maximizada, pantalla completa...) se aplica al mostrarla.
            editor::sizeHiddenWindow(window.handle(), static_cast<editor::WindowMode>(window_mode), window_width,
                                     window_height);
            window.pumpEvents();
        }
#endif
#if !defined(__ANDROID__)
        if (window_mode != static_cast<int>(editor::WindowMode::Maximized) && !g_dev_cli.has_window && !use_splash) {
            // Pantalla completa, sin bordes o ventana: lo mismo que al cambiarlo
            // desde el juego (Graphics.set): la ventana centrada en el monitor y
            // con el tamano de dentro pedido (sin marco si con el no cabe).
            editor::applyWindowMode(window.handle(), static_cast<editor::WindowMode>(window_mode), window_width,
                                    window_height);
            window.pumpEvents();
        }
#endif
#if defined(_WIN32)
        if (g_dev_cli.has_window) {
            // En su sitio del mosaico, delante pero sin activarla (applyWindowMode
            // la activaria): no quita el foco al editor ni a los otros jugadores.
            SetWindowPos(window.handle(), HWND_TOP, g_dev_cli.window[0], g_dev_cli.window[1], g_dev_cli.window[2],
                         g_dev_cli.window[3], SWP_NOACTIVATE | SWP_SHOWWINDOW);
            window.pumpEvents();
        }
#endif
        // El banner del motor desde el primer momento (descomprimir los
        // assets, compilar los shaders y cargar la escena inicial): es la
        // unica intro del juego. Primero lo pinta GDI+ (Vulkan aun no existe)
        // y despues el bucle del juego, igual, hasta que se funde con el juego.
        // Con la ventana de arranque no hace falta: la del juego esta oculta.
        std::unique_ptr<editor::LoadingScreen> loading;
        if (!use_splash) {
            loading = std::make_unique<editor::LoadingScreen>(window.handle(), banner, true);
            loading->show(0.0f, loadingText("Cargando").c_str());
        }
        // Fondo del banner (el color de su borde), el mismo despues con Vulkan.
        std::array<unsigned char, 3> banner_background =
            loading ? loading->background()
                    : std::array<unsigned char, 3>{editor::kBannerBackground[0], editor::kBannerBackground[1],
                                                   editor::kBannerBackground[2]};
        // Descomprimir los assets (la primera vez, o tras una actualizacion) va a la vez que se
        // crea el renderizador, que solo pide el proyecto y sus ajustes. En Android, antes.
        struct Unpacking {
            std::shared_future<void> done;  // vacio: nada que descomprimir; lanza si no se pudo
            std::atomic<float> fraction{1.0f};
            std::atomic<bool> cancel{false};
            ~Unpacking() {
                cancel = true;  // (el arranque se corto antes)
                if (done.valid()) done.wait();
            }
        } unpacking;
        // Progreso de descomprimir los assets: la pantalla de antes y la barra.
        const auto unpack_report = [&](float fraction, const char* text) {
            startup_progress(kUnpackStart + kUnpackSpan * std::clamp(fraction, 0.0f, 1.0f), text);
            if (loading) loading->show(fraction, loadingText(text).c_str());
        };

        const auto unpack_meanwhile = [&unpacking](std::uint64_t total, std::function<void(const project::PackProgress&)> work) {
            unpacking.fraction = 0.0f;
            unpacking.done = std::async(std::launch::async, [&unpacking, total, work = std::move(work)] {
                                 work([&](std::uint64_t done, const std::string&) {
                                     unpacking.fraction =
                                         total > 0 ? static_cast<float>(static_cast<double>(done) / static_cast<double>(total)) : 1.0f;
                                     return !unpacking.cancel;
                                 });
                                 unpacking.fraction = 1.0f;
                             }).share();
        };
        // Casi siempre es el disco lleno: se dice cuanto hace falta y donde.
        const auto unpack_error = [](const std::string& why, std::uint64_t bytes, const std::filesystem::path& folder) {
            const std::string need = std::to_string((bytes >> 30) + 1) + " GB";
            const std::string drive = folder.root_name().string();
            return std::runtime_error(systemInSpanish() ? "No se pudieron descomprimir los assets: " + why +
                                                              "\n\nHacen falta unos " + need + " libres en el disco " + drive
                                                        : "The game files could not be unpacked: " + why + "\n\nAbout " + need +
                                                              " of free space are needed on drive " + drive);
        };
        const auto unpack_report_line = [](const char* what, std::uint64_t unpacked, std::uint64_t total,
                                           std::chrono::steady_clock::time_point start) {
            std::ostringstream line;
            line << what << ": " << (unpacked >> 20) << " de " << (total >> 20) << " MB en "
                 << std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() << " s\n";
            std::cout << line.str();
        };

        // 3.1 (ROADMAP 3.5): el paquete se lee en su sitio (modo directo,
        // PackMount.h), montado en la misma carpeta de siempre y sin
        // descomprimir nada. nullopt: lo de siempre, descomprimirlo (pack.Mode
        // o pack_mode= de game.ini en "extraer", CRAMION_PACK_MODE, un paquete
        // que ya fallo asi, o no se pudo abrir o montar).
        const auto open_direct = [&](const std::filesystem::path& pack, const std::string& apk_pack, const std::string& id,
                                     const std::filesystem::path& data) -> std::optional<project::ProjectInfo> {
            std::filesystem::path file = pack;
            std::uint64_t base = 0;
            std::uint64_t length = 0;
#if defined(__ANDROID__)
            // Dentro del APK va sin comprimir: un trozo del archivo del APK.
            android::AssetRange range;
            const bool in_apk = !apk_pack.empty() && android::openAssetRange(apk_pack, range);
            if (in_apk) {
                file = range.path;
                base = range.offset;
                length = range.length;
            }
#else
            (void)apk_pack;
#endif
            std::string why;
            std::shared_ptr<project::PackArchive> archive =
                file.empty() ? nullptr : project::PackArchive::open(file, base, length, &why);
#if defined(__ANDROID__)
            if (in_apk) android::closeAssetRange(range);  // el paquete abrio su propio descriptor
#endif
            std::string reason;
            if (project::choosePackMode(archive.get(), readIniValue(ini, "pack_mode"), data, id, &reason) ==
                project::PackMode::Extract) {
                std::cout << "[Paquete] Modo extraer (" << reason << ")\n";
                return std::nullopt;
            }
            if (!archive) {
                std::cerr << "[Paquete] No se pudo abrir el paquete en su sitio ("
                          << (why.empty() ? std::string("comprimido dentro del APK") : why) << "): se descomprime\n";
                return std::nullopt;
            }
            unpack_report(0.0f, "Abriendo el paquete");
            const auto mount_start = std::chrono::steady_clock::now();
            std::shared_ptr<project::PackMount> mount = project::PackMount::create(archive, data, id, &why);
            if (!mount || !vfs::mount(data, mount)) {
                std::cerr << "[Paquete] No se pudo montar el paquete (" << why << "): se descomprime\n";
                return std::nullopt;
            }
            std::optional<project::ProjectInfo> info = project::openProject(data);
            if (!info) {
                vfs::unmount(data);
                std::cerr << "[Paquete] El paquete montado no tiene el proyecto: se descomprime\n";
                return std::nullopt;
            }
            unpack_report(1.0f, "Abriendo el paquete");
            std::cout << "[Paquete] Modo directo (" << reason << "): " << archive->entries().size() << " archivos, "
                      << (archive->originalBytes() >> 20) << " MB leidos del paquete en su sitio (montado en "
                      << std::chrono::duration<double>(std::chrono::steady_clock::now() - mount_start).count()
                      << " s, " << (archive->hasSums() ? "con" : "sin") << " sumas por bloque)\n";
            // Lo que los scripts abren por su cuenta (pack_loose=), a disco.
            if (const std::vector<std::string> loose = project::packLooseFromText(readIniValue(ini, "pack_loose")); !loose.empty()) {
                std::uint64_t bytes = 0;
                for (const project::PackEntry& e : archive->entries()) bytes += project::packLooseMatches(loose, e.path) ? e.size : 0;
                const auto take_out = [mount, loose, bytes, data, unpack_error, unpack_report_line](const project::PackProgress& progress) {
                    const auto start = std::chrono::steady_clock::now();
                    project::PackMount::Loose done;
                    std::string error;
                    if (!mount->extractLoose(loose, progress, &done, &error)) throw unpack_error(error, bytes, data);
                    unpack_report_line(("[Paquete] " + std::to_string(done.files) + " archivos sueltos para los scripts").c_str(),
                                       done.unpacked, done.bytes, start);
                };
#if defined(__ANDROID__)
                take_out([&](std::uint64_t done, const std::string&) {
                    unpack_report(bytes > 0 ? static_cast<float>(static_cast<double>(done) / static_cast<double>(bytes)) : 1.0f,
                                  "Descomprimiendo assets");
                    return true;
                });
#else
                unpack_meanwhile(bytes, take_out);
#endif
            }
            return info;
        };

        // Assets: Game/<Juego>.crpack se descomprime una vez en
        // %LOCALAPPDATA%/Cramion/Games/<Juego> (se reutiliza si no cambio).
        // Sin paquete (exportaciones antiguas), la carpeta Game tal cual.
        // Android: el paquete es el .obb (si se exporto aparte) o va dentro
        // del APK (se copia fuera, se descomprime y se borra la copia).
        const auto prepare_project = [&]() -> std::optional<project::ProjectInfo> {
        std::filesystem::path project_folder = game;
        {
            std::filesystem::path pack;
            std::error_code e;
            for (std::filesystem::directory_iterator it(game, e); !e && it != std::filesystem::directory_iterator(); it.increment(e)) {
                if (it->path().extension() == ".crpack") pack = it->path();
            }
            std::string apk_pack;  // ruta dentro del APK
#if defined(__ANDROID__)
            if (const std::string obb = window.obbPath(); !obb.empty()) {
                std::error_code oe;
                for (std::filesystem::directory_iterator it(obb, oe); !oe && it != std::filesystem::directory_iterator(); it.increment(oe)) {
                    const std::string name = it->path().filename().string();
                    if (name.rfind("main.", 0) == 0 && it->path().extension() == ".obb") pack = it->path();
                }
                if (!pack.empty()) std::cout << "[Juego] Assets del OBB: " << pack.string() << "\n";
            }
            if (pack.empty()) {
                for (const std::string& name : android::assetFolder("Game")) {
                    if (name.size() > 7 && name.substr(name.size() - 7) == ".crpack") apk_pack = "Game/" + name;
                }
            }
#endif
            if (!pack.empty() || !apk_pack.empty()) {
                // Dentro del APK no se puede leer el indice sin sacarlo: vale
                // la compilacion (build= de game.ini) y el tamano.
                const std::string id = apk_pack.empty() ? project::packId(pack)
                                                        : "apk-" + readIniValue(ini, "build") + "-" +
#if !defined(__ANDROID__)
                                                              std::string();
#else
                                                              std::to_string(android::assetSize(apk_pack));
#endif
                const std::filesystem::path data = editor::localDataFolder("Games") / exe_stem;
                if (std::optional<project::ProjectInfo> direct = open_direct(pack, apk_pack, id, data)) return direct;
                // Ademas del id, el manifiesto de lo descomprimido (ROADMAP 3.5):
                // lo que falte o haya cambiado se vuelve a sacar del paquete
                // (verify_assets= de game.ini: none, quick por defecto o full).
                const project::PackCheck verify = project::packCheckFromText(readIniValue(ini, "verify_assets"));
                const project::PackFolderCheck check = project::checkPackFolder(data, id, verify);
                if (check.full || !check.repair.empty()) {
                    // Dentro del APK: se lee de alli mismo (va sin comprimir en
                    // el zip, asi que es un trozo del archivo del APK).
                    std::uint64_t pack_base = 0;
                    std::uint64_t pack_length = 0;
                    bool pack_copied = false;
#if defined(__ANDROID__)
                    android::AssetRange range;
                    if (!apk_pack.empty()) {
                        if (android::openAssetRange(apk_pack, range)) {
                            pack = range.path;
                            pack_base = range.offset;
                            pack_length = range.length;
                        } else {
                            // Comprimido dentro del APK (no deberia): se copia fuera.
                            pack = root / "pack.crpack";
                            std::string copy_error;
                            const bool copied = android::extractAsset(apk_pack, pack, [&](std::uint64_t done, std::uint64_t total) {
                                unpack_report(total > 0 ? static_cast<float>(static_cast<double>(done) / static_cast<double>(total)) : 1.0f,
                                              "Preparando los assets");
                            }, &copy_error);
                            if (!copied) throw std::runtime_error("No se pudieron copiar los assets del APK: " + copy_error);
                            pack_copied = true;
                        }
                    }
#endif
                    std::vector<project::PackEntry> entries;
                    std::string error;
                    if (!project::readPackIndex(pack, entries, &error, pack_base, pack_length)) throw std::runtime_error(error);
                    std::uint64_t total = check.full ? 0 : check.repair_bytes;
                    if (check.full) {
                        for (const project::PackEntry& entry : entries) total += entry.size;
                    } else {
                        std::cout << "[Juego] Assets que faltan o cambiaron: " << check.repair.size()
                                  << " (se sacan otra vez del paquete)\n";
                    }
                    const auto unpack_progress = [&](std::uint64_t done, const std::string&) {
                        unpack_report(total > 0 ? static_cast<float>(static_cast<double>(done) / static_cast<double>(total)) : 1.0f,
                                      "Descomprimiendo assets");
                        return true;
                    };
                    const auto unpack_start = std::chrono::steady_clock::now();
                    // Entera: lo que no estuviera ya igual (una actualizacion solo saca lo que
                    // cambio), y el manifiesto y el id. Con copias de todo: puede seguir cuando
                    // esta funcion ya acabo.
                    const auto unpack_all = [pack, data, id, total, verify, pack_base, pack_length, unpack_start, unpack_error,
                                             unpack_report_line](const project::PackProgress& progress,
                                                                 std::function<void()> settings_ready) {
                        project::PackUnpack how;
                        how.keep = verify != project::PackCheck::Full;
                        how.settings_ready = std::move(settings_ready);
                        std::string why;
                        if (!project::extractPackFolder(pack, data, id, progress, &why, pack_base, pack_length, &how)) {
                            throw unpack_error(why, total, data);
                        }
                        unpack_report_line("[Juego] Assets descomprimidos", how.unpacked, total, unpack_start);
                    };
                    if (!check.full) {
                        if (project::repairPackFolder(pack, data, check.repair, unpack_progress, &error, pack_base, pack_length)) {
                            unpack_report_line("[Juego] Assets descomprimidos", total, total, unpack_start);
                        } else {
                            // Reparar es un extra: si no se puede (un archivo abierto por
                            // otro programa...), se sigue con lo que hay, como antes de
                            // la 3.0. El manifiesto no cambia: se intenta otra vez al abrir.
                            std::cerr << "[Juego] No se pudieron reparar los assets (se sigue con los que hay): " << error << "\n";
                        }
                    } else {
#if defined(__ANDROID__)
                        unpack_all(unpack_progress, {});
#else
                        // Aqui solo se esperan el proyecto y sus ajustes, que salen lo primero.
                        const auto settings = std::make_shared<std::promise<void>>();
                        const std::future<void> settings_ready = settings->get_future();
                        unpack_meanwhile(total, [unpack_all, settings](const project::PackProgress& progress) {
                            unpack_all(progress, [&] { settings->set_value(); });
                        });
                        const auto finished = [&] {
                            return unpacking.done.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
                        };
                        while (settings_ready.wait_for(std::chrono::milliseconds(20)) != std::future_status::ready && !finished()) {
                            unpack_report(unpacking.fraction, "Preparando los assets");
                        }
                        if (finished()) unpacking.done.get();  // (lanza si no se pudo)
#endif
                    }
                    if (pack_copied) std::filesystem::remove(pack, e);  // la copia del APK ya no hace falta
#if defined(__ANDROID__)
                    android::closeAssetRange(range);
#endif
                }
                project_folder = data;
            }
        }
        return project::openProject(project_folder);
        };
        std::optional<project::ProjectInfo> project;
#if defined(_WIN32)
        startup_progress(kUnpackStart, "Preparando los assets");
        project = prepare_project();
        if (!project) {
            splash.close();
            showError(inSystemLanguage("No se encontro el juego (carpeta Game).", "The game was not found (Game folder)."));
            return EXIT_FAILURE;
        }
        SetWindowTextW(window.handle(), widen(title).c_str());
        startup_mark(unpacking.done.valid() ? "Proyecto listo (los assets se van descomprimiendo)" : "Assets listos");
#elif !defined(__ANDROID__)
        startup_progress(kUnpackStart, "Preparando los assets");
        project = prepare_project();
        if (!project) {
            showError(inSystemLanguage("No se encontro el juego (carpeta Game).", "The game was not found (Game folder)."));
            return EXIT_FAILURE;
        }
        window.setTitle(widen(title));
        startup_mark(unpacking.done.valid() ? "Proyecto listo (los assets se van descomprimiendo)" : "Assets listos");
#endif

        dm::Input input;
        scene::Scene scene;
        scene.initialize();
        scene.camera().setAspectRatio(static_cast<float>(window.width()) / static_cast<float>(std::max(window.height(), 1u)));

        gfx::VulkanRenderer renderer;
        const std::string app_name = project ? project->name : title;
        const gfx::EngineInfo engine_info{.app_name = app_name.c_str(),
                                          .engine_name = "Cramion Engine",
                                          .enable_validation = false,
                                          .enable_xr = vr_requested,
                                          .xr_runtime = static_cast<int>(vr_runtime)};
        // La barra por aqui: sin lo que falte por descomprimir, que va a la vez.
        const auto renderer_progress = [&](float fraction) {
            return kRendererStart - kUnpackSpan * (1.0f - unpacking.fraction) + kRendererSpan * fraction;
        };
        renderer.setLoadingCallback([&](float fraction, const char* what) {
            startup_progress(renderer_progress(fraction), what != nullptr ? what : "");
            if (loading) loading->show(fraction, what != nullptr ? loadingText(what).c_str() : what);
        });
#if defined(__ANDROID__)
        // Android: hasta ahora la pantalla se quedaba negra mientras se
        // compilaban los shaders (la primera vez, o tras actualizar el driver,
        // lo que mas tarda). El renderizador pinta el banner y la barra en
        // cuanto tiene la swapchain (setSplashImage: solo copias, sin shaders).
        {
            asset::ImageRgba8 image;
            if (asset::loadImageRgba8(banner, image, 1920)) {
                banner_background = editor::bannerEdgeColor(image.pixels.data(), image.width, image.height);
                renderer.setSplashImage(std::move(image.pixels), image.width, image.height,
                                        {banner_background[0], banner_background[1], banner_background[2]});
            }
        }
#endif
        // Lo que no depende de la GPU, a la vez que el renderizador: la lista de
        // assets y la escena inicial (las dos cosas, mas de dos segundos en un
        // mapa grande). Se recogen donde hacen falta.
        assets::AssetDatabase database;
        const auto startup_scene_file = [&]() -> std::filesystem::path {
            const std::string setting = !g_dev_cli.scene.empty() ? g_dev_cli.scene : readIniValue(game / "game.ini", "scene");
            if (!setting.empty()) return project->assetsFolder() / std::filesystem::path(std::u8string(setting.begin(), setting.end()));
            if (project->startup_scene.valid()) {
                if (const auto info = database.find(project->startup_scene)) return info->path;
            }
            return {};
        };
        const auto open_database = [&] {
            // Que es cada archivo, ya apuntado al exportar: sin abrirlos todos.
            std::error_code e;
            if (const std::filesystem::path index = project->folder / "AssetIndex.bin"; vfs::exists(index, e)) {
                database.setIndexFile(index, /*shipped=*/true);
            }
            database.open(project->assetsFolder());
            const assets::AssetDatabase::IndexUse& use = database.indexUse();
            std::cout << "[Assets] " << (use.known + use.read) << " archivos (" << use.known << " del indice del paquete)\n";
        };
#if defined(_WIN32)
        // La lista de resoluciones de la pantalla: el menu del juego la pide nada mas empezar.
        const std::future<void> resolutions_ready = std::async(std::launch::async, [handle = window.handle()] {
            editor::RendererGraphicsHost::warmResolutions(handle);
        });
#endif
        std::future<void> database_ready;
        if (project) {
            database_ready = std::async(std::launch::async, [&, unpacked = unpacking.done] {
                if (unpacked.valid()) {
                    try {
                        unpacked.get();
                    } catch (const std::exception&) {
                        return;  // (lo cuenta el hilo principal)
                    }
                }
                const bool named = !g_dev_cli.scene.empty() || !readIniValue(game / "game.ini", "scene").empty();
                if (named) ecs::readSceneAhead(startup_scene_file());
                open_database();
                if (const std::filesystem::path file = named ? std::filesystem::path() : startup_scene_file(); !file.empty()) {
                    ecs::readSceneAhead(file);
                }
            });
        }
        // Si el arranque falla antes, no se espera a descomprimir lo que quede.
        struct StopUnpacking {
            std::atomic<bool>& cancel;
            ~StopUnpacking() { cancel = true; }
        } const stop_unpacking{unpacking.cancel};
        startup_progress(renderer_progress(0.0f), "Iniciando Vulkan");
#if !defined(__ANDROID__)
        // Los ajustes, en cuanto se sabe que GPU es: lo que depende de ellos (swapchain,
        // sombras, destinos) se crea ya como toca, una sola vez.
        renderer.setSetupCallback([&] {
            editor::loadGraphicsIni(project->settingsFolder() / "Graphics.ini", renderer);
            // Lo del proyecto es lo que el autor tenia en el visor del editor de SU
            // PC (presupuesto apagado, 240 FPS, sombras de 6144...): se adapta a
            // este PC (shippedGraphics) salvo con graphics_lock=1 (configuracion
            // de compilacion). La del jugador va encima: manda lo que el eligio.
            {
                const bool graphics_lock = readIniValue(ini, "graphics_lock") == "1";
                const gfx::HardwareTier tier = renderer.hardwareProfile().tier;
                const float display_hz = displayRefreshRate(window.handle());
                const auto adapt = [&] {
                    renderer.setGraphicsSettings(gfx::shippedGraphics(renderer.graphicsSettings(), tier, display_hz, graphics_lock));
                    if (graphics_lock) return;
                    // Por debajo de Alto, sin trazado de rayos (si la GPU lo expone,
                    // no lo aguanta); en Bajo, sin sonda de reflexion (cada cara es
                    // casi un frame entero), como el preset Baja.
                    if (tier < gfx::HardwareTier::High) {
                        renderer.setRayTracingEnabled(false);
                        renderer.setPathTracingRealtimeEnabled(false);
                    }
                    if (tier == gfx::HardwareTier::Low) renderer.setReflectionProbeEnabled(false);
                };
                adapt();
                const int player_version =
                    editor::loadGraphicsIni(player_graphics, renderer, editor::GraphicsIniSource::Player);
                // Un ini del jugador de antes (sin version=2): Graphics.save() tambien
                // guardaba lo heredado del proyecto (240 FPS, sombras de 6144...), asi
                // que no manda a ciegas: se vuelve a adaptar (solo baja o pone topes).
                if (player_version == 1) adapt();
                const gfx::GraphicsSettings& g = renderer.graphicsSettings();
                const auto size = [](std::int32_t value) { return value > 0 ? std::to_string(value) : std::string("auto"); };
                std::cout << "[Rendimiento] Ajustes del juego: "
                          << (graphics_lock ? "los del proyecto tal cual (graphics_lock=1)" : "adaptados a este PC")
                          << " (gama " << gfx::tierName(tier) << ", pantalla "
                          << (display_hz > 0.0f ? std::to_string(static_cast<int>(display_hz)) + " Hz" : std::string("? Hz"))
                          << ", ini del jugador "
                          << (player_version == 0 ? std::string("no") : "v" + std::to_string(player_version))
                          << "): presupuesto " << (g.adaptive ? "activo" : "apagado") << ", objetivo " << g.target_fps
                          << " FPS, sombras " << size(g.shadow_resolution) << ", texturas " << size(g.texture_max_size)
                          << ", filtrado " << size(g.texture_filtering) << ", trazado de rayos "
                          << (renderer.rayTracingEnabled() && renderer.rayTracingSupported() ? "encendido" : "apagado")
                          << ", sonda " << (renderer.reflectionProbeEnabled() ? "encendida" : "apagada") << "\n";
            }
        });
#endif
        renderer.initialize(engine_info, editor::renderWindow(window.handle()), window.width(), window.height());
        startup_mark("Renderizador listo (" + std::to_string(window.width()) + "x" + std::to_string(window.height()) + ")");
#if !defined(__ANDROID__)
        // Lo que quede por descomprimir.
        if (unpacking.done.valid()) {
            while (unpacking.done.wait_for(std::chrono::milliseconds(30)) != std::future_status::ready) {
                startup_progress(renderer_progress(1.0f), "Descomprimiendo assets");
                if (loading) loading->show(unpacking.fraction, loadingText("Descomprimiendo assets").c_str());
            }
            unpacking.done.get();  // (lanza si no se pudo)
            startup_mark("Assets descomprimidos");
        }
        loading.reset();
        // Texturas ya comprimidas por la exportacion (BC1/BC7, TextureCache/
        // del paquete): se leen tal cual, sin decodificar los PNG, y ocupan
        // de 4 a 8 veces menos VRAM. El juego no comprime nada (solo lectura).
        {
            const std::filesystem::path textures = project->folder / "TextureCache";
            std::error_code e;
            if (vfs::is_directory(textures, e)) {  // vfs: tambien dentro del .crpack (modo directo)
                asset::setTextureCacheFolder(textures);
                asset::setTexturePortableKeys(project->assetsFolder());
            }
        }
#else
        // Texturas de movil (ASTC 4x4 / ETC2) que la exportacion dejo en
        // TextureCache/ (opcion de la configuracion de compilacion): se suben
        // tal cual si la GPU las lee; si no, las de siempre (RGBA8).
        {
            const std::filesystem::path textures = project->folder / "TextureCache";
            std::error_code e;
            const bool astc = renderer.device().textureCompressionAstcSupported();
            const bool etc2 = renderer.device().textureCompressionEtc2Supported();
            if (g_mobile_textures.get() && vfs::is_directory(textures, e) && (astc || etc2)) {
                asset::setMobileTextureCache(textures, project->assetsFolder(), astc, etc2);
                // Lo que el juego comprime en el movil (las capas del terreno en
                // ETC2, en segundo plano) para el arranque siguiente.
                asset::setUserTextureCacheFolder(editor::localDataFolder("Cache") / "Textures");
                std::cout << "[Texturas] Texturas de movil del paquete: ASTC " << (astc ? "si" : "no") << ", ETC2 "
                          << (etc2 ? "si" : "no") << " en esta GPU\n";
            }
        }
#endif
        // Los niveles de detalle, ya hechos al exportar (LodCache/ del paquete); los que
        // falten se hacen una vez en este PC.
        {
            const std::filesystem::path lods = project->folder / "LodCache";
            std::error_code e;
            if (vfs::is_directory(lods, e)) asset::setShippedLodFolder(lods);
            asset::setLodCacheFolder(editor::localDataFolder("Cache") / "Lods");
            asset::setLodsInBackground(true);
            // Y los meshlets (MeshletCache/).
            const std::filesystem::path meshlets = project->folder / "MeshletCache";
            if (vfs::is_directory(meshlets, e)) asset::setShippedMeshletFolder(meshlets);
            asset::setMeshletCacheFolder(editor::localDataFolder("Cache") / "Meshlets");
        }
        // Y los shaders de los materiales, ya compilados (SpirvCache/ del paquete).
        {
            const std::filesystem::path spirv = project->folder / "SpirvCache";
            std::error_code e;
            if (vfs::is_directory(spirv, e)) gfx::shaders::setShippedSpirvFolder(spirv);
            gfx::shaders::setSpirvCacheFolder(editor::localDataFolder("Cache") / "Spirv");
        }
        renderer.setEditorHelpersEnabled(false);
        const bool vr = renderer.xrAvailable();
        if (vr) {
            // El casco marca el ritmo (xrWaitFrame): la ventana sin vsync.
            gfx::GraphicsSettings g = renderer.graphicsSettings();
            g.vsync = false;
            renderer.setGraphicsSettings(g);
            renderer.xr().setStereo(vr_stereo);
            std::cout << "[VR] " << renderer.xr().systemName() << " (" << renderer.xr().runtimeName() << "), "
                      << renderer.xr().eyeExtent().width << "x" << renderer.xr().eyeExtent().height << " por ojo\n";
        } else if (vr_requested) {
            std::cout << "[VR] Sin realidad virtual: " << renderer.xr().error() << "\n";
        }
        xr::XrRig xr_rig;

        editor::ImGuiLayer imgui;
#if defined(__ANDROID__)
        // La interfaz a la escala de la pantalla (un poco menos que la
        // densidad: los moviles tienen mucha y la pantalla es pequena).
        imgui.setContentScale(std::max(window.density() * 0.8f, 1.0f));
        imgui.setDisplaySize(window.width(), window.height());
#endif
        imgui.initialize(window.handle(), renderer);
#if defined(__linux__) && !defined(__ANDROID__)
        imgui.setWindow(&window);  // portapapeles, cursor y tamano (sin backend de plataforma)
#endif

        // El banner del motor (encima de todo): a pantalla completa sobre el
        // color de su borde, como lo pinta LoadingScreen (bannerFillRect: cubre
        // la ventana, tambien maximizada, sin franjas ni recortar el logo).
        // `progress` >= 0: la barra del arranque abajo, de lado a lado, y
        // encima `status` y el porcentaje (como la ventana de arranque).
        const auto draw_banner = [&](const ImVec2& display, float alpha, float progress, const std::string& status) {
            ImDrawList* fg = ImGui::GetForegroundDrawList();
            const int a8 = static_cast<int>(std::clamp(alpha, 0.0f, 1.0f) * 255.0f);
            fg->AddRectFilled(ImVec2(0, 0), display,
                              IM_COL32(banner_background[0], banner_background[1], banner_background[2], a8));
            ImVec2 image_size{};
            if (const ImTextureID texture = imgui.image(banner, &image_size); texture != 0 && image_size.y > 0.0f) {
                const editor::BannerRect r = editor::bannerFillRect(display.x, display.y, image_size.x, image_size.y);
                fg->AddImage(texture, ImVec2(r.x, r.y), ImVec2(r.x + r.w, r.y + r.h), ImVec2(0, 0), ImVec2(1, 1),
                             IM_COL32(255, 255, 255, a8));
            }
            if (progress >= 0.0f) {
                const float h = std::max(3.0f, std::round(display.y * 0.005f));
                fg->AddRectFilled(ImVec2(0.0f, display.y - h), display, IM_COL32(34, 37, 46, a8));
                fg->AddRectFilled(ImVec2(0.0f, display.y - h), ImVec2(display.x * std::clamp(progress, 0.0f, 1.0f), display.y),
                                  IM_COL32(58, 150, 255, a8));
                if (!status.empty()) {
                    const float margin = std::round(ImGui::GetFontSize() * 1.2f);
                    const float y = display.y - h - std::round(ImGui::GetFontSize() * 0.7f) - ImGui::GetFontSize();
                    fg->AddText(ImVec2(margin, y), IM_COL32(214, 219, 228, a8 * 9 / 10), status.c_str());
                    char percent[16];
                    std::snprintf(percent, sizeof(percent), "%d %%", static_cast<int>(std::clamp(progress, 0.0f, 1.0f) * 100.0f + 0.5f));
                    const float percent_w = ImGui::CalcTextSize(percent).x;
                    fg->AddText(ImVec2(display.x - margin - percent_w, y), IM_COL32(168, 176, 192, a8 * 9 / 10), percent);
                }
            }
        };
        // El banner ya en la GPU antes del primer frame: la ventana pasa del
        // que pinto GDI+ al de Vulkan sin un frame vacio en medio.
        {
            std::error_code banner_error;
            const bool has_banner = !use_splash && std::filesystem::is_regular_file(banner, banner_error);
            const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(2);
            while (has_banner && imgui.image(banner) == 0 && std::chrono::steady_clock::now() < until) {
                imgui.updateThumbnails();
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
        }

        // Pantalla de carga de los cambios de escena dentro del juego (encima de todo).
        const auto draw_loading = [&](const ImVec2& display, float fraction, const std::string& text) {
            ImDrawList* fg = ImGui::GetForegroundDrawList();
            fg->AddRectFilled(ImVec2(0, 0), display, IM_COL32(13, 15, 20, 255));
            ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 2.0f);
            const ImVec2 title_size = ImGui::CalcTextSize(title.c_str());
            fg->AddText(ImVec2((display.x - title_size.x) * 0.5f, display.y * 0.5f - 70.0f), IM_COL32(235, 238, 245, 255),
                        title.c_str());
            ImGui::PopFont();
            const float width = std::min(520.0f, display.x - 64.0f);
            const ImVec2 a{(display.x - width) * 0.5f, display.y * 0.5f};
            const ImVec2 b{a.x + width, a.y + 8.0f};
            fg->AddRectFilled(a, b, IM_COL32(40, 44, 54, 255), 4.0f);
            fg->AddRectFilled(a, ImVec2(a.x + width * std::clamp(fraction, 0.0f, 1.0f), b.y), IM_COL32(90, 150, 255, 255), 4.0f);
            char percent[16];
            std::snprintf(percent, sizeof(percent), "%.0f %%", fraction * 100.0f);
            const ImVec2 percent_size = ImGui::CalcTextSize(percent);
            fg->AddText(ImVec2(b.x - percent_size.x, b.y + 10.0f), IM_COL32(150, 160, 180, 255), percent);
            fg->AddText(ImVec2(a.x, b.y + 10.0f), IM_COL32(150, 160, 180, 255), text.c_str());
        };

        bool quit = false;
        // Controles tactiles (moviles): la interfaz tactil del proyecto
        // (ProjectSettings/TouchInterface.json, se disena en el editor).
        dm::TouchControls touch;
        {
            if (project) touch.setLayout(project::loadTouchInterface(project::touchInterfaceFile(project->settingsFolder())));
            touch.setScreen(static_cast<float>(window.width()), static_cast<float>(window.height()),
#if defined(_WIN32)
                            1.0f);
#else
                            window.density());
#endif
        }
        // Lo que sale de los controles tactiles va a Input y a la interfaz
        // (ImGui: en Android no tiene backend de plataforma).
        std::vector<dm::Event> synthesized;
        const auto feed = [&](dm::Event& e) {
            input.onEvent(e);
            // Lo que pulsan los botones tactiles (Atacar = Mouse0...) es del
            // juego: la interfaz no hace clic donde se toco por ultima vez.
            if (e.touchId == dm::kTouchButtonEventId) return;
#if defined(__linux__) && !defined(__ANDROID__)
            imgui.onEvent(e);
#elif !defined(_WIN32)
            ImGuiIO& io = ImGui::GetIO();
            switch (e.type) {
                case dm::EventType::MouseMoved:
                    io.AddMouseSourceEvent(ImGuiMouseSource_TouchScreen);
                    io.AddMousePosEvent(e.mouseX, e.mouseY);
                    break;
                case dm::EventType::MouseButtonPressed:
                case dm::EventType::MouseButtonReleased:
                    io.AddMouseSourceEvent(ImGuiMouseSource_TouchScreen);
                    io.AddMouseButtonEvent(static_cast<int>(e.button), e.type == dm::EventType::MouseButtonPressed);
                    break;
                case dm::EventType::MouseScrolled: io.AddMouseWheelEvent(e.scrollX, e.scrollY); break;
                case dm::EventType::TextInput: io.AddInputCharacter(e.codepoint); break;
                case dm::EventType::KeyPressed:
                case dm::EventType::KeyReleased:
                    if (e.key == dm::Key::Backspace) io.AddKeyEvent(ImGuiKey_Backspace, e.type == dm::EventType::KeyPressed);
                    if (e.key == dm::Key::Enter) io.AddKeyEvent(ImGuiKey_Enter, e.type == dm::EventType::KeyPressed);
                    // Mover el cursor del campo de texto (UIInputField).
                    if (e.key == dm::Key::Left) io.AddKeyEvent(ImGuiKey_LeftArrow, e.type == dm::EventType::KeyPressed);
                    if (e.key == dm::Key::Right) io.AddKeyEvent(ImGuiKey_RightArrow, e.type == dm::EventType::KeyPressed);
                    if (e.key == dm::Key::Home) io.AddKeyEvent(ImGuiKey_Home, e.type == dm::EventType::KeyPressed);
                    if (e.key == dm::Key::End) io.AddKeyEvent(ImGuiKey_End, e.type == dm::EventType::KeyPressed);
                    if (e.key == dm::Key::Delete) io.AddKeyEvent(ImGuiKey_Delete, e.type == dm::EventType::KeyPressed);
                    break;
                default: break;
            }
#endif
        };
#if defined(_WIN32)
        window.setMessageHook([](HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
            return ImGui_ImplWin32_WndProcHandler(hwnd, msg, wparam, lparam) != 0;
        });
#endif
        core::Clock touch_clock;
        double touch_time = 0.0;
        window.setEventCallback([&](dm::Event& e) {
            switch (e.type) {
                case dm::EventType::TouchBegan:
                case dm::EventType::TouchMoved:
                case dm::EventType::TouchEnded:
                    input.onEvent(e);  // Input::getTouch en los scripts
                    synthesized.clear();
                    touch.onEvent(e, touch_time, synthesized);
                    for (dm::Event& s : synthesized) feed(s);
                    return;
                default: break;
            }
            feed(e);
            switch (e.type) {
                case dm::EventType::WindowResize:
                    renderer.onResize(e.width, e.height);
                    if (e.height > 0) scene.camera().setAspectRatio(static_cast<float>(e.width) / static_cast<float>(e.height));
#if defined(__ANDROID__)
                    imgui.setDisplaySize(e.width, e.height);
                    touch.setScreen(static_cast<float>(e.width), static_cast<float>(e.height), window.density());
#endif
                    break;
                case dm::EventType::WindowMinimized: renderer.onResize(0, 0); break;
                case dm::EventType::WindowRestored: renderer.onResize(window.width(), window.height()); break;
                case dm::EventType::WindowClose: quit = true; break;
                // Android: segundo plano y vuelta (la swapchain va y viene).
                case dm::EventType::WindowSurfaceLost: renderer.releaseSurface(); break;
                case dm::EventType::WindowSurfaceCreated:
                    renderer.replaceWindow(editor::renderWindow(window.handle()), e.width, e.height);
                    break;
                case dm::EventType::WindowLostFocus:
                    synthesized.clear();
                    touch.releaseAll(synthesized);
                    for (dm::Event& s : synthesized) feed(s);
                    break;
                default: break;
            }
        });

#if defined(__ANDROID__)
        // Con el renderizador listo, el banner se pinta con el mientras se
        // preparan los assets (la misma intro que despues, sin textos).
        editor::setLoadingPainter([&](float, const char*) {
            window.pumpEvents();
            renderer.applyPendingResize();
            imgui.beginFrame();
            imgui.updateThumbnails();
            float fraction = 0.0f;
            std::string text;
            startup_state(fraction, text);
            draw_banner(ImGui::GetIO().DisplaySize, 1.0f, fraction, text);
            imgui.endFrame();
            renderer.drawFrame(scene);
        });
        unpack_report(0.0f, "Preparando los assets");
        project = prepare_project();
        loading.reset();
        editor::setLoadingPainter(nullptr);
        startup_mark("Assets listos");
        if (!project) {
            showError("No se encontro el juego en el APK.");
            return EXIT_FAILURE;
        }
        touch.setLayout(project::loadTouchInterface(project::touchInterfaceFile(project->settingsFolder())));
        // Perfil movil: la calidad de la configuracion de compilacion (Baja
        // por defecto), sin trazado de rayos y con el presupuesto adaptativo
        // a los FPS objetivo. Encima, lo que el jugador guardo.
        editor::loadGraphicsIni(project->settingsFolder() / "Graphics.ini", renderer);
        {
            const std::string quality = readIniValue(ini, "android_quality");
            const int level = quality.empty() ? 0 : std::clamp(std::atoi(quality.c_str()), 0, 3);
            editor::applyMobileQualityPreset(renderer, level);
            gfx::GraphicsSettings g = renderer.graphicsSettings();
            // El Graphics.ini del proyecto es el del PC del autor (anisotropico
            // 16x, sombras y texturas fijas, sesgo de mips...): en el movil
            // mandaba sobre el perfil movil (en una Mali-G52, 16x y 4 cascadas
            // de 100 m). Lo que depende del hardware vuelve a automatico (el
            // del perfil movil); lo que el jugador guarde va encima.
            g.texture_filtering = 0;
            g.texture_max_size = 0;
            g.shadow_resolution = 0;
            g.shadow_distance = 0.0f;
            g.shadow_height = 0.0f;
            g.texture_lod_bias = 0.0f;
            // Baja y Media: FSR 1 en vez de TAA. Con FSR 1 el post-proceso va a
            // la resolucion interna (cadena corta) y la pantalla solo recibe el
            // escalado: el TAA a 720p costaba 17 ms y la composicion 10.
            if (level <= 1) g.upscaler = gfx::Upscaler::Fsr1;
            const int fps = std::atoi(readIniValue(ini, "android_fps").c_str());
            g.target_fps = static_cast<float>(fps >= 15 ? fps : 30);
            g.adaptive = true;
            g.vsync = true;
            renderer.setGraphicsSettings(g);
        }
        // adaptive=0 solo de un ini del jugador nuevo (version=2), como en Windows.
        editor::loadGraphicsIni(player_graphics, renderer, editor::GraphicsIniSource::Player);
        std::cout << "[Juego] " << project->name << " en " << renderer.device().name() << " (" << window.width() << "x"
                  << window.height() << ", densidad " << window.density() << ")\n";
#endif

        // --- Sistemas del juego ---
        ecs::registerPrefabComponents();
        terrain::registerTerrainComponents();
        water::registerWaterComponents();
        foliage::registerFoliageComponents();
        fire::registerFireComponents();
        fluid::registerFluidComponents();
        navigation::registerNavigationComponents();
        voxel::registerVoxelComponents();
        audio::registerAudioComponents();
        video::registerVideoComponents();
        scripting::registerScriptComponents();
        ui::registerUiComponents();
        xr::registerXrComponents();

        if (database_ready.valid()) {
            database_ready.get();
        } else {
            open_database();  // Android: los assets llegan despues del renderizador
        }
        // Prefabs anidados y variantes: donde esta cada prefab por su UUID
        // (si un enlace no esta en su ruta relativa).
        const auto publish_prefabs = [&database] {
            std::vector<std::pair<Uuid, std::filesystem::path>> list;
            for (const assets::AssetInfo& info : database.all()) {
                if (info.type != assets::AssetType::Prefab || info.path.empty()) continue;
                list.emplace_back(info.uuid, info.path.is_absolute() ? info.path : database.root() / info.path);
            }
            ecs::setPrefabLocations(std::move(list));
        };
        publish_prefabs();
        assets::AssetManager asset_manager(database);
        asset_manager.setCacheFolder(std::filesystem::temp_directory_path() / "Cramion" / project->name);
        ecs::RenderSync sync(asset_manager);
        sync.reset(scene);
        terrain::TerrainStore terrains;
        terrains.setRoot(project->assetsFolder());
        sync.setTerrainStore(&terrains);

        physics::PhysicsSettings physics_settings;
        physics::loadPhysicsSettings(project->settingsFolder() / "Physics.json", physics_settings);
        physics::setProjectPhysicsSettings(physics_settings);
        std::vector<std::string> tags = ecs::defaultTags();
        ecs::loadTags(project->settingsFolder() / "Tags.json", tags);
        ecs::setProjectTags(tags);
        physics::PhysicsSystem physics;
        xr_rig.setPhysics(&physics);  // XrPlayer: jugador VR con CharacterController
        physics.setSettings(physics_settings);
        physics.setAssetManager(&asset_manager);
        physics.setTerrainProvider([&](ecs::Entity entity) -> std::shared_ptr<const terrain::TerrainData> {
            const terrain::Terrain* comp = entity.tryGet<terrain::Terrain>();
            return comp != nullptr ? terrains.get(*comp) : nullptr;
        });
        // La malla que se dibuja o, sin actor (oculta o en el lote estatico),
        // su pieza en la escena o en el AssetManager (RenderSync mueve cada
        // pieza dibujada a la escena y en el AssetManager queda vacia).
        physics.setMeshProvider([&](ecs::Entity entity) -> const asset::ModelData* { return sync.collisionModelData(entity, scene); });
        physics.setMeshPeek([&](ecs::Entity entity) -> const asset::ModelData* { return sync.actorModelData(entity, scene); });
        // Suelo para el IK de los pies (el propio personaje no cuenta).
        sync.setGroundQuery([&](const core::Vec3& origin, const core::Vec3& direction, float max_distance, core::Vec3& point,
                                core::Vec3& normal, ecs::Entity self) {
            return physics::footGroundRaycast(physics, origin, direction, max_distance, point, normal, self);
        });
        // En el aire (Character Controller): los pies no buscan el suelo.
        sync.setSupportQuery([&](ecs::Entity self) { return physics::characterSupport(physics, self); });

        audio::AudioSystem audio;
        audio.setAssetsRoot(project->assetsFolder());
        // Mezclador del proyecto (buses, efectos, envios, ducking e instantaneas); sin el archivo, los de serie.
        if (audio::AudioMixerSettings mixer_settings;
            audio::loadAudioMixerSettings(project->settingsFolder() / "AudioMixer.json", mixer_settings)) {
            audio.applyMixerSettings(mixer_settings);
        }
        audio.setOcclusionQuery(audio::physicsOcclusionQuery(physics));
        if (g_dev_cli.mute) audio.setBusMute(audio::mixer::kMaster, true);  // --mute: Jugar en red, solo suena el jugador 1
        // Video (VideoPlayer): imagen por RenderSync y sonido por el audio.
        // Declarado despues de los dos: se destruye antes. Se para SIEMPRE
        // antes que el audio (suelta sus voces de stream).
        std::unique_ptr<video::VideoOutput> video_output = video::makeRenderVideoOutput(sync, renderer);
        video::VideoSystem video;
        {
            video::VideoSystem::Host host;
            host.audio = &audio;
            host.output = video_output.get();
            host.assets_root = project->assetsFolder();
            video.setHost(host);
        }
        // Una .crrt (camara o video) en una UI Image: su id y tamano en el renderizador.
        editor::setUiRenderTextureResolver([&sync, &renderer](const std::string& relative, ImVec2* size) -> std::int32_t {
            const std::int32_t id = sync.renderTextureIdForAsset(relative);
            if (id >= 0 && size != nullptr) {
                const vk::Extent2D extent = renderer.renderTextureExtent(id);
                *size = ImVec2(static_cast<float>(extent.width), static_cast<float>(extent.height));
            }
            return id;
        });
        scripting::ScriptSystem scripts;
        scripts.setAssetsRoot(project->assetsFolder());
        // DataPack.load: lo montado entra en la base de assets (sus modelos,
        // prefabs y escenas se encuentran por UUID).
        scripts.setAssetsChangedCallback([&database, publish_prefabs] {
            database.refresh();
            publish_prefabs();
        });
        // Se apuntan para limpiarlos si el juego se cerro de golpe con alguno montado.
        project::cleanupDataPackJournal(project->libraryFolder() / "DataPacks.journal", project->assetsFolder());
        scripts.setDataPackJournal(project->libraryFolder() / "DataPacks.journal");
        scripts.setPhysics(&physics);
        scripts.setAudio(&audio);
        scripts.setVideo(&video);
        // CVars del proyecto (sin trucos en el juego) y los scripts de C++:
        // la DLL compilada al exportar, en scripts/ junto al ejecutable.
        cvar::Registry::instance().setCheatsAllowed(false);
        cvar::Registry::instance().load(project->settingsFolder() / "CVars.json");
#if defined(__ANDROID__)
        pollAndroidCVars(true);
#else
        // --cvar nombre=valor: encima de las del proyecto (pruebas, medidas).
        for (const std::string& assignment : g_dev_cli.cvars) {
            const std::size_t eq = assignment.find('=');
            std::string error;
            if (eq == std::string::npos || eq == 0) {
                std::cout << "[CVars] --cvar sin nombre=valor: " << assignment << std::endl;
            } else if (cvar::Registry::instance().set(assignment.substr(0, eq), assignment.substr(eq + 1), &error)) {
                std::cout << "[CVars] --cvar " << assignment << std::endl;
            } else {
                std::cout << "[CVars] --cvar " << assignment << ": " << error << std::endl;
            }
        }
#endif
        scripting::CppScriptSystem cpp_scripts;
        cpp_scripts.setAssetsRoot(project->assetsFolder());
        cpp_scripts.setPhysics(&physics);
        cpp_scripts.setScriptSystem(&scripts);  // toda la API desde C++
        // Los eventos de la interfaz llegan a los scripts de C++ con la posicion del
        // puntero (ver el reparto de takeEvents): callMethod solo a los Visual Scripts.
        scripts.setCallMethodToCpp(false);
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
            wchar_t exe_buffer[MAX_PATH];
            GetModuleFileNameW(nullptr, exe_buffer, MAX_PATH);
            const std::filesystem::path game_dll = !g_dev_cli.scripts.empty()
                                                       ? g_dev_cli.scripts  // --scripts: los que compilo el editor
                                                       : std::filesystem::path(exe_buffer).parent_path() / "scripts" / "game_scripts.dll";
            std::error_code dll_error;
            if (std::filesystem::exists(game_dll, dll_error)) cpp_scripts.usePrebuilt(game_dll);
            // La DLL en el propio juego (sin CramionScriptHost.exe ni cambios de
            // contexto); script.cpp.InProcess = false vuelve al proceso aislado.
            cpp_scripts.setInProcess(true);
        }
#elif !defined(__ANDROID__)
        {
            // Linux: scripts/game_scripts.so junto al ejecutable (y
            // CramionScriptHost, el proceso aislado, al lado), como en Windows.
            const std::filesystem::path game_dll =
                !g_dev_cli.scripts.empty() ? g_dev_cli.scripts : exeFolder() / "scripts" / "game_scripts.so";
            std::error_code dll_error;
            if (std::filesystem::exists(game_dll, dll_error)) cpp_scripts.usePrebuilt(game_dll);
            cpp_scripts.setInProcess(true);
        }
#else
        // Android: los scripts (libgame_scripts.so) y su proceso aislado
        // (libcramion_scripthost.so) van en nativeLibraryDir, junto a esta
        // libmain.so (el APK los extrae al instalar).
        {
            static const int marker = 0;
            Dl_info self{};
            if (dladdr(&marker, &self) != 0 && self.dli_fname != nullptr) {
                const std::filesystem::path libs = std::filesystem::path(self.dli_fname).parent_path();
                std::error_code dll_error;
                if (std::filesystem::exists(libs / "libgame_scripts.so", dll_error) &&
                    std::filesystem::exists(libs / "libcramion_scripthost.so", dll_error)) {
                    cpp_scripts.setHostExecutable(libs / "libcramion_scripthost.so");
                    cpp_scripts.usePrebuilt(libs / "libgame_scripts.so");
                }
            }
            // NOCHE-PERF: la .so de los scripts en el propio juego, como en Windows y
            // Linux. Antes Android usaba siempre el proceso aislado: cada llamada a la
            // API que espera respuesta era un viaje por socket + memoria compartida con
            // dos cambios de contexto (en la Mali-G52/A55, decenas de microsegundos:
            // ~26-34 ms de scripts por frame, contra ~1-1.7 ms en el PC). Si la .so no
            // carga, se usa el proceso aislado; script.cpp.InProcess = false (CVars.json
            // del almacenamiento externo) vuelve a el para comparar.
            cpp_scripts.setInProcess(true);
        }
#endif
        // Navegacion: ajustes del proyecto y la misma geometria que la fisica.
        navigation::NavigationSettings nav_settings;
        navigation::loadNavigationSettings(project->settingsFolder() / "Navigation.json", nav_settings);
        navigation::NavigationSystem nav;
        nav.setSettings(nav_settings);
        nav.setMeshProvider([&](ecs::Entity entity) -> const asset::ModelData* { return sync.collisionModelData(entity, scene); });
        nav.setTerrainProvider([&](ecs::Entity entity) -> std::shared_ptr<const terrain::TerrainData> {
            const terrain::Terrain* comp = entity.tryGet<terrain::Terrain>();
            return comp != nullptr ? terrains.get(*comp) : nullptr;
        });
        nav.setPhysics(&physics);
        scripts.setNavigation(&nav);
        scripts.setCursorLock([&](bool locked) { window.setCursorCaptured(locked); });
        scripts.setTouchControls(&touch);
        // Acciones y contextos de entrada del proyecto (Input.getAction...).
        scripts.setInputActions(input::loadInputActions(input::inputActionsFile(project->settingsFolder())));
        std::string orientation_mode = "auto";
        scripting::ScriptSystem::ScreenHost screen_host;
        screen_host.width = [&] { return static_cast<int>(window.width()); };
        screen_host.height = [&] { return static_cast<int>(window.height()); };
        screen_host.orientation_mode = [&] { return orientation_mode; };
#if defined(__ANDROID__)
        scripts.setVibrate([&](int ms) { window.vibrate(ms); });
        screen_host.set_orientation = [&](const std::string& mode) {
            // ActivityInfo.SCREEN_ORIENTATION_*
            static const std::pair<const char*, int> kModes[] = {{"auto", 10},          {"landscape", 6},
                                                                 {"portrait", 7},       {"landscape_fixed", 0},
                                                                 {"portrait_fixed", 1}};
            for (const auto& [name, value] : kModes) {
                if (mode == name) {
                    window.setOrientation(value);
                    orientation_mode = mode;
                    return true;
                }
            }
            return false;
        };
#endif
        scripts.setScreen(screen_host);
        scripts.setXr(&renderer.xr(), &xr_rig);
        // Mundos de bloques: texturas del juego y partidas en Saves/<juego>/Worlds.
        voxel::VoxelSystem voxels;
        worldpart::WorldPartitionSystem partition;  // celdas cerca del jugador (WorldPartition)
        worldpart::setActivePartition(&partition);
        terrain::TerrainStreamer terrain_streamer;  // teselas de los TerrainGrid cerca del jugador
        ai::CrowdSystem crowds;  // multitudes (CrowdSpawner)
        crowds.setNavigation(&nav);
        crowds.setPrefabResolver([&database](const Uuid& uuid) -> std::filesystem::path {
            const auto info = database.find(uuid);
            if (!info) return {};
            return info->path.is_absolute() ? info->path : database.root() / info->path;
        });
        ai::setActiveCrowds(&crowds);
        // Mods (mods=1 en game.ini): Mods/ junto al juego y en los datos del jugador.
        project::ModManager mods;
        const bool mods_allowed = readIniValue(game / "game.ini", "mods") == "1";
        const std::filesystem::path mods_journal = editor::localDataFolder("Games") / std::filesystem::path(exe_stem).concat(".mods.journal");
        if (mods_allowed) {
#if defined(_WIN32)
            wchar_t exe_dir[MAX_PATH] = L"";
            GetModuleFileNameW(nullptr, exe_dir, MAX_PATH);
            const std::filesystem::path game_dir = std::filesystem::path(exe_dir).parent_path();
#else  // Linux: root es la carpeta del ejecutable; Android: los datos de la app
            const std::filesystem::path game_dir = root;
#endif
            mods.setSearchFolders({game_dir / "Mods", editor::localDataFolder("Mods") / exe_stem});
            mods.setStateFile(editor::localDataFolder("Saves") / std::filesystem::path(exe_stem) / "mods.json");
            project::cleanupDataPackJournal(mods_journal, project->assetsFolder());
            mods.scan();
            std::vector<std::string> mod_errors;
            if (mods.mountEnabled(project->assetsFolder(), mods_journal, &mod_errors) > 0) {
                database.refresh();
                publish_prefabs();
            }
            for (const std::string& e : mod_errors) std::cerr << "[Mods] " << e << "\n";
            project::setActiveMods(&mods);
        }
        // Opciones de accesibilidad del jugador (Accessibility::set / save desde los scripts).
        gameplay::setAccessibilityFile(editor::localDataFolder("Saves") / std::filesystem::path(exe_stem) / "accessibility.json");
        gameplay::loadAccessibility();
        voxels.setAssetsRoot(project->assetsFolder());
        voxels.setSaveRoot(editor::localDataFolder("Saves") / std::filesystem::path(exe_stem) / "Worlds");
        scripts.setVoxels(&voxels);
        scripts.setTerrainStore(&terrains);  // Terrain.setHole...
        // Los scripts: huesos, IK y ragdoll leen la pose de cada frame del RenderSync.
        scripts.setSkeletonHost(scripting::ScriptSystem::SkeletonHost{
        [&sync](ecs::Entity e, const std::string& bone, core::Mat4& m) {
            return e.world() != nullptr && sync.boneWorld(*e.world(), e, bone, m);
        },
        [&sync](ecs::Entity e) {
            std::vector<std::string> names;
            ecs::RenderSync::SkeletonPose pose;
            if (e.world() != nullptr && sync.skeletonPose(*e.world(), e, pose)) names = pose.names;
            return names;
        },
        [&sync](ecs::Entity e, float* scale) -> const asset::ModelData* {
            return e.world() != nullptr ? sync.skeletonData(*e.world(), e, scale) : nullptr;
        }});
        // Graphics (scripts): menu de opciones del juego. Graphics::save() lo
        // guarda para el jugador (se lee al volver a abrir el juego).
        editor::RendererGraphicsHost graphics_host(renderer, window.handle(), nullptr);
        graphics_host.setScene(&scene);  // sondas de reflexion (Graphics.bakeReflectionProbes)
        graphics_host.setWindowState(static_cast<editor::WindowMode>(window_mode), window_width, window_height);
        graphics_host.setFpsLimit(editor::readFpsLimit(player_graphics));  // tope de FPS del jugador (0 = sin tope)
        graphics_host.setSaver([&](std::string& error) {
            if (!editor::saveGraphicsIni(player_graphics, renderer, editor::GraphicsIniSource::Player)) {
                error = "no se pudo escribir " + player_graphics.string();
                return false;
            }
            std::ofstream out(player_graphics, std::ios::app);
            out << "window_mode=" << static_cast<int>(graphics_host.windowMode()) << "\n";
            out << "window_width=" << graphics_host.windowWidth() << "\n";
            out << "window_height=" << graphics_host.windowHeight() << "\n";
            out << "fps_limit=" << graphics_host.fpsLimit() << "\n";
            return static_cast<bool>(out);
        });
        scripts.setGraphics(&graphics_host);
        voxels.setPhysics(&physics);
        cinema::CinematicSystem cinematics;
        anim::KeyframeSystem keyframes;  // animacion por claves (anim/Keyframes.h)
        physics::ParticleWorld particles;
        // Liquidos (fluid::FluidSystem): los scripts los usan con Fluid::*.
        fluid::FluidSystem fluids;
        fluid::setActiveSystem(&fluids);
        fluids.setTerrainStore(&terrains);
        fluids.setBoundsProvider([&sync](ecs::Entity e, core::Vec3& min, core::Vec3& max) {
            const int actor = sync.actorIndex(e);
            return actor >= 0 && sync.actorLocalBounds(static_cast<std::uint32_t>(actor), min, max);
        });
        // VFX Graph (particulas en la GPU), 2D y repeticiones.
        vfx::VfxSystem vfx_system;
        vfx::setActiveSystem(&vfx_system);
        vfx_system.setAssetsRoot(project->assetsFolder());
        vfx_system.setGraphResolver([&database](const Uuid& uuid) -> std::filesystem::path {
            const auto info = database.find(uuid);
            if (!info) return {};
            return info->path.is_absolute() ? info->path : database.root() / info->path;
        });
        // Position Mesh: con las mallas ya dibujadas (estan en la escena).
        vfx_system.setModelProvider([&](const Uuid& uuid) { return sync.completeModel(uuid, scene); });
        twod::System2D twod_system;
        twod_system.setAssetsRoot(project->assetsFolder());
        twod::loadSortingLayers(project->settingsFolder() / "SortingLayers.json");
        replay::ReplaySystem replays;
        replay::setActiveSystem(&replays);
        replays.setFolder(editor::localDataFolder("Saves") / exe_stem / "replays");
        replays.setAudio(&audio);
        replays.setInput(&input);
        audio::setOneShotBusListener([&replays](const std::string& clip, const core::Vec3& position, float volume, bool spatial,
                                                const std::string& bus) {
            if (replays.recording()) replays.notifyOneShot(clip, position, volume, spatial, bus);
        });
        // Steam (Configuraciones de compilacion > Steam): sin Steam el juego sigue igual.
        {
            const std::string app = readIniValue(game / "game.ini", "steam_app_id");
            if (!app.empty()) {
                const std::uint32_t app_id = static_cast<std::uint32_t>(std::strtoul(app.c_str(), nullptr, 10));
                if (readIniValue(game / "game.ini", "steam_restart") == "1" &&
                    platform::Steam::restartAppIfNecessary(app_id, root)) {
                    return 0;  // Steam abre el juego de nuevo
                }
                if (!platform::Steam::instance().init(app_id, root)) {
                    std::cerr << "[Steam] " << platform::Steam::instance().error() << "\n";
                }
            }
        }
        ui::UiSystem game_ui;
        scripts.setUi(&game_ui);  // UI.pointerOverUi, Entity:uiScreenRect...
        // La entrada de los scripts: la de la ventana sin los clics de la
        // interfaz (UiSystem::filterGameInput). Vive tanto como el bucle.
        dm::Input script_input;
        ecs::World world;
        // CIERRE-SEGURO: si algo lanza una excepcion (p. ej. la GPU se pierde en
        // drawFrame) el mundo se destruye antes que cpp_scripts (se declaro
        // despues) y el onDestroy de los scripts pedia entidades de un registro
        // ya destruido (ACCESS_VIOLATION en World::findByName). Este guardian se
        // destruye ANTES que el mundo y para los scripts con el mundo vivo; en el
        // cierre normal ya estan parados y no hace nada. Tambien ScriptSystem: sus
        // ganchos de parada (AiApi: arboles de comportamiento) recorren el mundo
        // si los scripts seguian en marcha (probado con CRAMION_SIMULATE_DEVICE_LOST).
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
        // Un dedo sobre un boton de la interfaz la pulsa aunque caiga en el joystick.
        touch.setUiHitTest([&](float x, float y) { return game_ui.interactiveAt(world, x, y); });

        // Escena inicial: la de game.ini, o la inicial del proyecto.
        const std::filesystem::path scene_file = startup_scene_file();

        // Datos guardados de los scripts (Prefs), por juego.
        scripts.setPrefsFile(editor::localDataFolder("Saves") / std::filesystem::path(exe_stem).concat(".prefs"));
        // PAQUETES-TEXTURAS: los del jugador (%LOCALAPPDATA%/Cramion/Saves/<juego>/TexturePacks) y los que trae el juego.
        voxel::setTexturePackRoots({editor::localDataFolder("Saves") / exe_stem / "TexturePacks", project->assetsFolder() / "TexturePacks"});
        // Partidas (Save.save): %APPDATA%/<juego>/saves en Windows.
        {
            const std::u8string game_u8 = exe_stem.u8string();
            scripts.setSaveFolder(gameplay::SaveSystem::defaultFolder(
                std::string(game_u8.begin(), game_u8.end()), editor::localDataFolder("Saves") / exe_stem / "saves"));
        }
        // Textos en varios idiomas (ProjectSettings/Localization).
        {
            std::string loc_error;
            if (!gameplay::localization().load(project->settingsFolder() / "Localization", &loc_error)) {
                std::cerr << "[Localizacion] " << loc_error << "\n";
            }
        }

        const auto main_camera = [&](core::Vec3& position, core::Vec3& forward) {
            position = scene.camera().position();
            forward = scene.camera().forward();
            world.forEachActiveWith<ecs::Camera>([&](ecs::Entity e) {
                if (const ecs::Camera* c = e.tryGet<ecs::Camera>(); c != nullptr && c->is_main) {
                    position = e.worldPosition();
                    forward = e.forward();
                }
            });
        };

        struct OrbitView {
            bool fitted = false;
            core::Vec3 target{};
            float distance = 10.0f;
            float min_distance = 1.0f;
            float max_distance = 1000.0f;
            float yaw = 0.6f;     // radianes
            float pitch = 0.45f;  // radianes, por encima del horizonte
            float idle = 0.0f;    // segundos desde que el jugador la movio
            float hint = 0.0f;    // segundos que lleva activa (el aviso se desvanece)
        };
        OrbitView orbit;
        editor::ProfilerOverlay profiler_overlay;

        startup_mark("Sistemas del juego creados");

        // --- Carga de escenas por etapas ---
        // La ventana sigue viva (cada frame se dibuja la pantalla de carga con
        // la etapa y el porcentaje) y ningun frame espera mucho: leer los
        // modelos y descomprimir sus texturas va en los hilos del AssetManager
        // (mas de los de siempre mientras dura la carga) y las esperas de la
        // navegacion y de los bloques, unos ms en cada frame. Etapas:
        //   Scene       leer el .crscene (rapido), World Partition y el terreno de
        //               alrededor, y pedir los modelos de lo que queda en el mundo
        //   Models      los hilos leen cada modelo que se va a dibujar
        //   Upload      subirlos a la GPU (un frame con el texto antes; en tandas)
        //   Systems     fisica y 2D
        //   Navigation  la malla de navegacion (como mucho 20 s)
        //   Voxels      los bloques de alrededor (como mucho 20 s)
        //   Scripts     audio, video y los scripts (un frame con el texto antes)
        struct SceneLoad {
            enum class Stage { Idle, Scene, Models, Upload, Systems, Navigation, Voxels, Scripts, Done };
            Stage stage = Stage::Idle;
            std::filesystem::path file;
            std::vector<Uuid> models;
            std::size_t models_done = 0;
            bool shaders_ready = false;  // los de los materiales (Stage::Upload)
            bool synced = false;         // ya se sincronizo la escena entera (Stage::Upload)
            int frames = 0;  // frames en la etapa (para dibujar su texto antes de bloquear)
            std::chrono::steady_clock::time_point stage_start{};
        };
        SceneLoad load;
        // Hasta que el juego aparece, las etapas dejan su marca de tiempo en el log.
        bool startup_phase = true;
        const auto load_mark = [&](const std::string& what) {
            if (startup_phase) startup_mark(what);
        };
        // Hilos que leen los modelos durante una pantalla de carga (no corre
        // nada mas): la mitad de los nucleos, como mucho 8 (4 en Android, por
        // la memoria). Despues, los de siempre (pocos: el juego corre).
        const unsigned scene_load_threads = [] {
            const unsigned cores = std::max(2u, std::thread::hardware_concurrency());
            const unsigned normal = assets::AssetManager::defaultLoadThreads();
#if defined(__ANDROID__)
            const unsigned cap = std::max(4u, normal);
#else
            const unsigned cap = std::max(8u, normal);
#endif
            return std::clamp(cores / 2u, normal, cap);
        }();
        const auto begin_load = [&](const std::filesystem::path& file) {
            load.stage = SceneLoad::Stage::Scene;
            load.file = file;
            load.models.clear();
            load.models_done = 0;
            load.shaders_ready = false;
            load.synced = false;
            load.frames = 0;
            orbit.fitted = false;
            // Hasta "Escena lista", frames de carga: fuera del resumen de la
            // linea de rendimiento y sin capturas de tiron (prof::setLoading).
            prof::setLoading(true);
        };
        const auto scene_loading = [&] { return load.stage != SceneLoad::Stage::Idle && load.stage != SceneLoad::Stage::Done; };
        ecs::RenderSync::Options sync_options;
        sync_options.apply_main_camera = true;

        // Iluminacion horneada de una escena (<escena>.crbake) y las UV de
        // lightmap con las que se leen sus modelos.
        const auto apply_scene_lighting = [&](const std::filesystem::path& file) {
            {
                gfx::BakedLighting baked;
                gfx::LightingMode mode = gfx::LightingMode::Realtime;
                const std::filesystem::path bake_file = lighting::bakedLightingFile(file);
                auto uvs = std::make_shared<lighting::LightmapUvSet>();
                if (!file.empty() && vfs::exists(bake_file)) {
                    std::string bake_error;
                    if (!lighting::loadBakedLighting(bake_file, baked, mode, &bake_error, uvs.get())) {
                        std::cerr << "[Juego] " << bake_error << "\n";
                        uvs->parts.clear();
                    }
                }
                // Las UV de lightmap de esta escena (.crbake v4): los modelos
                // se leen con ellas (antes del hilo de modelos). Los que ya
                // estaban en memoria con las de otra escena, fuera.
                {
                    std::unordered_set<Uuid> models;
                    if (const auto& before = asset_manager.lightmapUvs()) {
                        for (const auto& [key, source] : before->parts) models.insert(key.model);
                    }
                    for (const auto& [key, source] : uvs->parts) models.insert(key.model);
                    asset_manager.setLightmapUvs(uvs->empty() ? nullptr : std::shared_ptr<const lighting::LightmapUvSet>(uvs));
                    for (const Uuid& model : models) asset_manager.unload(model);
                }
                renderer.setBakedLighting(std::move(baked));
                renderer.setLightingMode(mode);
            }
            // Sondas de reflexion colocadas: su <escena>.crrefl (sin el, ninguna).
            lighting::loadSceneReflectionProbes(file, renderer);
        };
        // Malla de navegacion horneada (<escena>.crnav): las baldosas que no
        // cambiaron se cargan sin generar (sin archivo, se genera como siempre).
        const auto apply_scene_navigation = [&](const std::filesystem::path& file) {
            std::string nav_error;
            if (!navigation::loadSceneNavMesh(nav, file, &nav_error)) std::cerr << "[Juego] " << nav_error << std::endl;
        };
        // World Partition: lo lejano sale del mundo antes de la fisica (y, en la
        // carga por etapas, antes de leer los modelos).
        const auto start_partition = [&] {
            core::Vec3 position, forward;
            main_camera(position, forward);
            partition.begin(world, position);
            // El terreno bajo el jugador, cargado antes de la fisica (no cae al vacio).
            terrain_streamer.loadNow(world, terrains, position);
            for (const entt::entity h : world.registry().view<worldpart::StreamingSource>()) {
                terrain_streamer.loadNow(world, terrains, world.wrap(h).worldPosition());
            }
            // Su colision, mientras se carga lo demas.
            physics.prepareTerrain(world);
        };
        // Fisica, navegacion, bloques, audio, video (y los scripts si
        // with_scripts) con la escena ya en el mundo y en la GPU. En tres
        // partes: la carga por etapas espera la navegacion y los bloques frame
        // a frame (la pantalla sigue viva); Scene.loadAsync, todo seguido.
        const auto start_systems_begin = [&] {
            physics.start(world);
            // La colision de las teselas se prepara en otro hilo: lista
            // antes del primer paso (si no, el jugador cae al vacio).
            physics.flushPendingTerrain();
            twod_system.start(world);  // fisica 2D del nivel
        };
        // Con la malla de navegacion lista (antes de que empiecen los scripts).
        const auto start_systems_middle = [&] {
            crowds.begin(world);  // las multitudes, con la malla ya lista
            voxels.start(world);
        };
        // Con los bloques de alrededor listos (no se cae del mundo).
        const auto start_systems_end = [&](bool with_scripts) {
            audio.start(world);
            video.start(world);  // despues del audio (Play On Awake)
            if (with_scripts) {
                scripts.start(world);
                if (!cpp_scripts.dll().empty()) cpp_scripts.start(world);
                // La entrada de cada mod (Visual Script o prefab), tras los scripts del juego.
                for (const project::ModMount& m : mods.mounted()) {
                    std::string error;
                    if (!m.entry_asset.empty() && !project::startModEntry(world, project->assetsFolder(), m, &error))
                        std::cerr << "[Mods] " << m.id << ": " << error << "\n";
                }
            }
            // Todo esta en la GPU: la escena de rayos, en el primer frame
            // de juego (no un segundo despues, ya jugando).
            renderer.flushPendingRayTracingScene();
        };
        const auto start_scene_systems = [&](bool with_scripts) {
            start_partition();
            vfx_system.prepareTextures(world, renderer);  // (las de lo que queda)
            start_systems_begin();
            nav.waitForBuild(world, 20.0f);
            start_systems_middle();
            if (voxels.active()) {
                core::Vec3 position, forward;
                main_camera(position, forward);
                voxels.waitUntilReady(position, 2, 20.0f);
            }
            start_systems_end(with_scripts);
        };

        // Un paso por frame. Devuelve la fraccion y el texto para la pantalla.
        const auto step_load = [&](float& fraction, std::string& text) {
            using Stage = SceneLoad::Stage;
            switch (load.stage) {
                case Stage::Idle:
                case Stage::Done: break;
                case Stage::Scene: {
                    scripts.stop();
                    cpp_scripts.stop();
                    video.stop();  // antes que el audio: sin voces de stream ni eventos de la escena vieja
                    audio.stop();
                    game_ui.reset();
                    physics.stop();
                    particles.clear();
                    fluids.clear();
                    vfx_system.clear();
                    twod_system.stop();
                    if (replays.playing()) replays.stop(world);
                    if (replays.recording()) replays.stopRecording();
                    voxels.stop();
                    // Cambio de escena: la secuencia comun (SceneReset.h). Antes
                    // las teselas de terreno del nivel anterior seguian en el
                    // mundo nuevo (desplazadas si el origen flotante se movio):
                    // la pantalla de carga las subia a la GPU, la fisica les hacia
                    // colliders y la navegacion las metia en la malla del nivel
                    // nuevo, hasta el primer update del streamer. Lo esculpido en
                    // el juego no se guarda (como siempre).
                    const ecs::DVec3 origin_before = world.origin();
                    // DontDestroyOnLoad: los objetos persistentes pasan a la
                    // escena nueva (con sus UUID; sus scripts empiezan otra vez:
                    // para conservar su estado, Scene.loadAsync).
                    std::vector<std::string> persistent;
                    for (const entt::entity r : world.roots()) {
                        const ecs::Entity e = world.wrap(r);
                        if (e.get<ecs::EntityInfo>().dont_destroy_on_load) persistent.push_back(ecs::serializeEntity(world, e));
                    }
                    {
                        ecs::SceneResetTargets targets;
                        targets.terrain_streamer = &terrain_streamer;
                        targets.terrain_store = &terrains;
                        targets.partition = &partition;
                        targets.physics = &physics;
                        targets.navigation = &nav;
                        targets.render = &sync;
                        targets.video = &video;
                        ecs::SceneResetOptions options;
                        options.save_terrain = false;
                        options.discard_terrain_data = true;
                        ecs::resetSceneState(world, targets, options);
                    }
                    nav.resetAgents();
                    std::string error;
                    if (load.file.empty() || !ecs::loadScene(world, load.file, &error)) {
                        std::cerr << "[Juego] No se pudo abrir la escena " << load.file.string() << " " << error << "\n";
                    }
                    for (const std::string& text : persistent) {
                        if (const ecs::Entity e = ecs::restoreEntities(world, text); e.valid()) ecs::setDontDestroyOnLoad(e);
                    }
                    // Lo que el renderizador guarda en coordenadas del mundo
                    // (sondas, bloques, matrices del frame anterior), al origen
                    // nuevo; el origen absoluto se fija despues (setWorldOrigin).
                    if (const ecs::DVec3 now = world.origin(); now != origin_before) {
                        renderer.shiftOrigin(core::Vec3{static_cast<float>(now.x - origin_before.x),
                                                        static_cast<float>(now.y - origin_before.y),
                                                        static_cast<float>(now.z - origin_before.z)});
                    }
                    // Sus celdas en disco (World Partition) se leen al acercarse.
                    partition.setSceneFile(load.file, false);
                    apply_scene_lighting(load.file);
                    apply_scene_navigation(load.file);
                    // Instancias de prefab guardadas con una revision vieja: al dia.
                    ecs::syncOutdatedInstances(world, [&](const Uuid& id) {
                        const auto info = database.find(id);
                        return info && info->type == assets::AssetType::Prefab ? ecs::readPrefabFile(info->path) : std::string{};
                    });
                    renderer.invalidateHistory();
                    // La escena puede estar guardada lejos del origen.
                    renderer.setWorldOrigin(world.origin().x, world.origin().y, world.origin().z);
                    const std::u8string stem = load.file.stem().u8string();
                    scripts.setSceneName(std::string(stem.begin(), stem.end()));
                    // Los modelos que se van a dibujar, una vez cada uno.
                    std::unordered_set<Uuid> seen;
                    const auto each_drawn = [&](const auto& use) {
                        world.forEachDepthFirst([&](ecs::Entity e) {
                            const ecs::MeshRenderer* r = e.tryGet<ecs::MeshRenderer>();
                            if (r == nullptr || r->mesh || !r->model.valid() || !e.activeInHierarchy()) return;
                            if (const ecs::EntityInfo* info = e.tryGet<ecs::EntityInfo>(); info != nullptr && info->static_batched) return;
                            use(*r);
                        });
                    };
                    const auto need_now = [&](const ecs::MeshRenderer& r) {
                        if (seen.insert(r.model.uuid).second) load.models.push_back(r.model.uuid);
                    };
                    // De un mapa con World Partition solo hacen falta ya los de
                    // alrededor: el resto, cada uno con sus materiales, se prepara
                    // mientras se juega.
                    std::vector<ecs::RenderSync::Look> looks;
                    if (!ecs::RenderSync::readsInBackground()) {
                        each_drawn(need_now);
                    } else if (!world.registry().view<worldpart::WorldPartition>().empty()) {
                        std::unordered_set<std::uint64_t> known;
                        each_drawn([&](const ecs::MeshRenderer& r) {
                            std::uint64_t key = core::hashBytes(&r.model.uuid, sizeof(Uuid), static_cast<std::uint64_t>(r.part));
                            for (const assets::AssetRef& m : r.materials) key = core::hashBytes(&m.uuid, sizeof(Uuid), key);
                            if (known.insert(key).second) looks.push_back(ecs::RenderSync::Look{r.model, r.part, r.materials});
                        });
                    }
                    start_partition();
                    each_drawn(need_now);
                    std::unordered_set<Uuid> later;
                    for (const ecs::RenderSync::Look& look : looks) {
                        if (!seen.contains(look.model.uuid)) later.insert(look.model.uuid);
                    }
                    sync.prepareLater(std::move(looks));
                    std::cout << "[Juego] Cargando " << std::string(stem.begin(), stem.end()) << ": " << load.models.size()
                              << " modelos";
                    if (!later.empty()) std::cout << " (otros " << later.size() << " estan lejos: mientras se juega)";
                    std::cout << std::endl;
                    load_mark("Escena leida (" + std::to_string(load.models.size()) + " modelos)");
                    // Los leen los hilos del AssetManager (antes, uno solo y de
                    // uno en uno: 993 modelos eran mas de un minuto), con mas
                    // hilos mientras dura la carga. Lo que ya estaba en memoria
                    // (de otra escena) no se vuelve a leer.
                    asset_manager.setLoadThreads(scene_load_threads);
                    for (const Uuid& id : load.models) asset_manager.requestModel(id);
                    load.stage = Stage::Models;
                    load.stage_start = std::chrono::steady_clock::now();
                    break;
                }
                case Stage::Models: {
                    asset_manager.pollLoads();
                    std::size_t done = 0;
                    for (const Uuid& id : load.models) {
                        if (asset_manager.isLoaded(id) || asset_manager.loadFailed(id)) ++done;
                    }
                    // Nada en camino y aun faltan (los tiro un unload/clear): otra vez.
                    if (done < load.models.size() && asset_manager.loadsInFlight() == 0) {
                        for (const Uuid& id : load.models) {
                            if (!asset_manager.isLoaded(id) && !asset_manager.loadFailed(id)) asset_manager.requestModel(id);
                        }
                    }
                    load.models_done = done;
                    if (done >= load.models.size()) {
                        asset_manager.setLoadThreads(0);
                        std::cout << "[Juego] Modelos leidos en "
                                  << std::chrono::duration<double>(std::chrono::steady_clock::now() - load.stage_start).count()
                                  << " s (" << scene_load_threads << " hilos)";
                        if (const asset::LodCacheStats lods = asset::lodCacheStats();
                            lods.shipped + lods.cached + lods.built + lods.later > 0) {
                            std::cout << "; niveles de detalle: " << lods.shipped << " del juego, " << lods.cached
                                      << " de la cache, " << lods.built << " nuevos (" << lods.seconds << " s de CPU)";
                            if (lods.later > 0) std::cout << ", " << lods.later << " se hacen en segundo plano";
                        }
                        std::cout << std::endl;
                        load_mark("Modelos leidos");
                        // Subir a la GPU tambien con mas hilos (sin nada mas corriendo).
                        renderer.setLoadingBoost(true);
                        load.stage = Stage::Upload;
                        load.frames = 0;
                    }
                    break;
                }
                case Stage::Upload: {
                    // Primero un frame con "Subiendo a la GPU" en pantalla.
                    if (load.frames++ == 0) break;
                    if (!load.synced) vfx_system.prepareTextures(world, renderer);  // (las decodifican otros hilos)
                    // Con el streaming cada sincronizacion sube unos milisegundos:
                    // la pantalla de carga sigue (en tandas de 250 ms) hasta que
                    // todo este en la GPU; despues, lo que se instancie en el
                    // juego llega poco a poco sin tirones.
                    ecs::RenderSync::Options load_options = sync_options;
                    load_options.loading = true;
                    load_options.render_textures = false;  // (aun no se ven)
                    const auto preparing = [&] { return sync.materialVariantsPending() || sync.surfaceShadersPending(); };
                    const auto uploading = [&] { return renderer.uploadedModelCount() < scene.models().size(); };
                    const auto upload_start = std::chrono::steady_clock::now();
                    const auto in_time = [&] {
                        return std::chrono::steady_clock::now() - upload_start < std::chrono::milliseconds(250);
                    };
                    // Todo va en hilos y cada sincronizacion vuelve enseguida: un respiro
                    // entre una y otra. Cuando solo quedan subidas basta con ir metiendo lo
                    // que acaba (repasar la escena entera cada vez era mas de un segundo) y
                    // al final se repasa otra vez, por si algo cambio mientras.
                    bool busy = true;
                    while (busy && in_time()) {
                        if (!load.synced || preparing() || !uploading()) {
                            sync.sync(world, scene, renderer, 0.0f, load_options);
                            load.synced = true;
                            busy = preparing() || uploading();
                        } else {
                            renderer.uploadNewModels(scene);
                        }
                        if (busy) std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    }
                    // (Y las mallas con el tope de triangulos del PSX: si no, los
                    // primeros segundos se veian enteras.)
                    if (!load.shaders_ready && !sync.materialVariantsPending() && !sync.surfaceShadersPending()) {
                        load.shaders_ready = true;
                        if (const gfx::shaders::SpirvCacheStats spirv = gfx::shaders::spirvCacheStats();
                            spirv.shipped + spirv.cached + spirv.compiled > 0) {
                            std::cout << "[Juego] Programas de los shaders de los materiales: " << spirv.shipped
                                      << " del juego, " << spirv.cached << " de la cache, " << spirv.compiled
                                      << " compilados (" << spirv.seconds << " s de CPU)" << std::endl;
                        }
                        load_mark("Materiales listos");
                    }
                    if (busy || renderer.psxMeshesPending()) break;
                    renderer.setLoadingBoost(false);
                    if (const asset::MeshletCacheStats meshlets = asset::meshletCacheStats();
                        meshlets.shipped + meshlets.cached + meshlets.built > 0) {
                        std::cout << "[Juego] Meshlets de las mallas: " << meshlets.shipped << " del juego, " << meshlets.cached
                                  << " de la cache, " << meshlets.built << " hechos ahora (" << meshlets.seconds
                                  << " s de CPU)" << std::endl;
                    }
                    load_mark("Modelos en la GPU");
                    load.stage = Stage::Systems;
                    load.frames = 0;
                    break;
                }
                case Stage::Systems: {
                    if (load.frames++ == 0) break;  // primero un frame con el texto
                    start_systems_begin();
                    load_mark("Fisica");
                    load.stage = Stage::Navigation;
                    load.stage_start = std::chrono::steady_clock::now();
                    break;
                }
                case Stage::Navigation: {
                    // Unos ms por frame hasta que la malla este lista (antes,
                    // hasta 20 s seguidos con la ventana congelada).
                    nav.waitForBuild(world, 0.03f);
                    const bool late = std::chrono::steady_clock::now() - load.stage_start > std::chrono::seconds(20);
                    if (!nav.building() || late) {
                        if (late) std::cerr << "[Juego] La malla de navegacion no termino en 20 s: se sigue" << std::endl;
                        start_systems_middle();
                        load_mark("Navegacion");
                        load.stage = Stage::Voxels;
                        load.stage_start = std::chrono::steady_clock::now();
                    }
                    break;
                }
                case Stage::Voxels: {
                    bool ready = true;
                    if (voxels.active()) {
                        core::Vec3 position, forward;
                        main_camera(position, forward);
                        ready = voxels.waitUntilReady(position, 2, 0.03f);
                    }
                    const bool late = std::chrono::steady_clock::now() - load.stage_start > std::chrono::seconds(20);
                    if (ready || late) {
                        if (!ready) std::cerr << "[Juego] Los bloques de alrededor no terminaron en 20 s: se sigue" << std::endl;
                        if (voxels.active()) load_mark("Bloques");
                        load.stage = Stage::Scripts;
                        load.frames = 0;
                    }
                    break;
                }
                case Stage::Scripts: {
                    if (load.frames++ == 0) break;  // primero un frame con el texto
                    if (renderer.upscalerStarting()) break;  // (el juego empieza ya con DLSS)
                    start_systems_end(/*with_scripts=*/true);
                    load.stage = Stage::Done;
                    std::cout << "[Juego] Escena lista" << std::endl;
                    load_mark("Escena lista");
                    // Lanzado por el editor (--connect): a la partida del servidor dedicado, una vez.
                    if (!g_dev_cli.connect.empty()) {
                        const std::string target = std::exchange(g_dev_cli.connect, std::string());
                        const std::size_t colon = target.rfind(':');
                        const std::string host = colon == std::string::npos ? target : target.substr(0, colon);
                        const int port = colon == std::string::npos ? 7777 : std::atoi(target.c_str() + colon + 1);
                        scripting::api::NativeApi& api = scripts.nativeApi();
                        if (!api.call("Network.isActive").truthy()) {
                            std::cout << "[Juego] Conectando a " << host << ":" << port << " (--connect)\n";
                            api.call("Network.connect", {scripting::api::Value(host), scripting::api::Value(port)});
                        }
                    }
                    prof::setLoading(false);  // este frame aun cuenta como de carga
                    break;
                }
            }
            switch (load.stage) {
                case Stage::Scene: fraction = 0.02f; text = "Leyendo la escena"; break;
                case Stage::Models: {
                    const std::size_t total = std::max<std::size_t>(load.models.size(), 1);
                    const std::size_t done = std::min(load.models_done, total);
                    fraction = 0.05f + 0.75f * static_cast<float>(done) / static_cast<float>(total);
                    text = "Cargando modelos (" + std::to_string(done) + "/" + std::to_string(load.models.size()) + ")";
                    break;
                }
                case Stage::Upload: {
                    const std::size_t total = std::max<std::size_t>(scene.models().size(), 1);
                    const std::size_t uploaded = std::min<std::size_t>(renderer.uploadedModelCount(), total);
                    fraction = 0.80f + 0.06f * static_cast<float>(uploaded) / static_cast<float>(total);
                    text = "Subiendo modelos y texturas a la GPU";
                    break;
                }
                case Stage::Systems: fraction = 0.87f; text = "Preparando la fisica"; break;
                case Stage::Navigation: fraction = 0.90f; text = "Preparando la navegacion"; break;
                case Stage::Voxels: fraction = 0.93f; text = "Generando los bloques"; break;
                case Stage::Scripts: fraction = 0.96f; text = "Iniciando los scripts"; break;
                default: fraction = 1.0f; text.clear(); break;
            }
        };

        // --- Scene.loadAsync (ecs/SceneLoading.h) ---
        // Los modelos de la escena nueva se leen en los hilos del AssetManager
        // mientras se juega; el cambio Single para y arranca los sistemas de
        // la escena (no los scripts: los objetos DontDestroyOnLoad siguen con
        // su estado) en el frame en que se activa.
        ecs::AsyncSceneLoader::Host async_scene_host;
        async_scene_host.model_ready = [&](const Uuid& id) {
            if (asset_manager.isLoaded(id) || asset_manager.loadFailed(id)) return true;
            asset_manager.requestModel(id);
            return asset_manager.isLoaded(id) || asset_manager.loadFailed(id);
        };
        async_scene_host.before_single = [&](const std::filesystem::path&) {
            video.stop();  // antes que el audio
            audio.stop();
            physics.stop();
            particles.clear();
            fluids.clear();
            vfx_system.clear();
            twod_system.stop();
            if (replays.playing()) replays.stop(world);
            if (replays.recording()) replays.stopRecording();
            voxels.stop();
            // Terreno, World Partition, navegacion y GPU de terrenos de la
            // escena vieja fuera; el mundo NO se vacia (los objetos se
            // destruyen uno a uno con sus OnDestroy y los persistentes se quedan).
            sync.prepareLater({});  // (lo lejano de la vieja ya no hace falta)
            ecs::SceneResetTargets targets;
            targets.terrain_streamer = &terrain_streamer;
            targets.terrain_store = &terrains;
            targets.partition = &partition;
            targets.physics = &physics;
            targets.navigation = &nav;
            targets.render = &sync;
            targets.video = &video;
            ecs::SceneResetOptions options;
            options.save_terrain = false;
            options.discard_terrain_data = true;
            options.clear_world = false;
            ecs::resetSceneState(world, targets, options);
            nav.resetAgents();
        };
        async_scene_host.after_single = [&](const std::filesystem::path& file) {
            partition.setSceneFile(file, false);
            apply_scene_lighting(file);
            apply_scene_navigation(file);
            ecs::syncOutdatedInstances(world, [&](const Uuid& id) {
                const auto info = database.find(id);
                return info && info->type == assets::AssetType::Prefab ? ecs::readPrefabFile(info->path) : std::string{};
            });
            renderer.invalidateHistory();
            const std::u8string stem = file.stem().u8string();
            scripts.setSceneName(std::string(stem.begin(), stem.end()));
            orbit.fitted = false;
            start_scene_systems(/*with_scripts=*/false);
            std::cout << "[Juego] Escena activada (Scene.loadAsync): " << std::string(stem.begin(), stem.end()) << std::endl;
        };

        // --- Camara orbital por defecto (como el DefaultPawn de Unreal) ---
        // Si la escena no tiene ninguna Camera activa, el juego no se queda
        // mirando al vacio desde el origen: una vista orbita alrededor de todo
        // lo que se dibuja. Gira sola; arrastrar con el raton la mueve (y la
        // deja quieta un rato) y la rueda acerca. En cuanto un script crea una
        // Camera, manda esa.
        const auto has_camera = [&] {
            bool found = false;
            world.forEachActiveWith<ecs::Camera>([&](ecs::Entity) { found = true; });
            return found;
        };
        // Encuadra lo que se dibuja: caja de las esferas de los actores.
        const auto fit_orbit = [&] {
            core::Vec3 low{1e30f, 1e30f, 1e30f};
            core::Vec3 high{-1e30f, -1e30f, -1e30f};
            for (const scene::Actor& actor : scene.actors()) {
                if (actor.shadows_only || actor.bounds_radius <= 0.0f || !std::isfinite(actor.bounds_radius)) continue;
                const core::Vec3& c = actor.bounds_center;
                const float r = actor.bounds_radius;
                low = core::Vec3{std::min(low.x, c.x - r), std::min(low.y, c.y - r), std::min(low.z, c.z - r)};
                high = core::Vec3{std::max(high.x, c.x + r), std::max(high.y, c.y + r), std::max(high.z, c.z + r)};
            }
            float radius = 5.0f;
            orbit.target = core::Vec3{0.0f, 0.0f, 0.0f};
            if (low.x <= high.x) {
                orbit.target = (low + high) * 0.5f;
                radius = std::max(core::length(high - low) * 0.5f, 0.5f);
            }
            const float half_fov = std::max(scene.camera().fovY() * 0.5f, 0.2f);
            orbit.distance = std::clamp(radius / std::sin(half_fov) * 1.05f, 1.5f, 20000.0f);
            orbit.min_distance = std::max(radius * 0.05f, 0.3f);
            orbit.max_distance = orbit.distance * 4.0f;
            orbit.idle = 1e9f;
            orbit.hint = 0.0f;
            orbit.fitted = true;
        };
        const auto update_orbit = [&](float dt, const ImVec2& display) {
            if (!orbit.fitted) fit_orbit();
            const ImGuiIO& io = ImGui::GetIO();
            const bool mouse_free = !io.WantCaptureMouse;
            orbit.idle += dt;
            orbit.hint += dt;
            if (mouse_free && (ImGui::IsMouseDown(ImGuiMouseButton_Left) || ImGui::IsMouseDown(ImGuiMouseButton_Right))) {
                orbit.yaw -= io.MouseDelta.x * 0.006f;
                orbit.pitch = std::clamp(orbit.pitch + io.MouseDelta.y * 0.006f, -1.2f, 1.45f);
                if (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f) orbit.idle = 0.0f;
            }
            if (mouse_free && io.MouseWheel != 0.0f) {
                orbit.distance = std::clamp(orbit.distance * std::pow(0.88f, io.MouseWheel), orbit.min_distance, orbit.max_distance);
                orbit.idle = 0.0f;
            }
            // Gira sola si nadie la toca (arranca suave tras soltarla).
            if (orbit.idle > 3.0f) orbit.yaw += dt * 0.25f * std::clamp(orbit.idle - 3.0f, 0.0f, 1.0f);
            const float c = std::cos(orbit.pitch);
            const core::Vec3 offset{std::sin(orbit.yaw) * c, std::sin(orbit.pitch), std::cos(orbit.yaw) * c};
            scene.placeCamera(orbit.target + offset * orbit.distance, orbit.target);

            // Aviso los primeros segundos.
            if (orbit.hint < 6.0f) {
                const float alpha = std::clamp(6.0f - orbit.hint, 0.0f, 1.0f);
                const char* hint = "Escena sin camara: vista orbital (arrastra para girar, rueda para acercar)";
                const ImVec2 size = ImGui::CalcTextSize(hint);
                const ImVec2 at{(display.x - size.x) * 0.5f, display.y - size.y - 24.0f};
                ImDrawList* bg = ImGui::GetForegroundDrawList();
                bg->AddRectFilled(ImVec2(at.x - 12.0f, at.y - 6.0f), ImVec2(at.x + size.x + 12.0f, at.y + size.y + 6.0f),
                                  IM_COL32(13, 15, 20, static_cast<int>(170 * alpha)), 6.0f);
                bg->AddText(at, IM_COL32(220, 225, 235, static_cast<int>(255 * alpha)), hint);
            }
        };

        // --- Controles tactiles en pantalla (joystick y botones) ---
        const bool touch_platform =
#if !defined(__ANDROID__)
            false;
#else
            true;
#endif
        const auto draw_touch = [&] {
            const dm::TouchLayout& layout = touch.layout();
            if (!layout.enabled || (!touch_platform && !input.touchScreen())) return;
            ImDrawList* fg = ImGui::GetForegroundDrawList();
            const auto alpha = [&](float k) { return static_cast<int>(std::clamp(layout.opacity * k, 0.0f, 1.0f) * 255.0f); };
            // Las piezas de la interfaz pixelada del juego (Assets/UI/Pixel) y su fuente; mientras cargan (o sin
            // ellas), circulos y la fuente de ImGui.
            const std::filesystem::path ui_root = project ? project->assetsFolder() : std::filesystem::path();
            ImFont* font = ui_root.empty() ? nullptr : imgui.uiFont(ui_root, "UI/Pixel/Fuentes/HorizonzPixel-Bold.ttf");
            if (font == nullptr) font = ImGui::GetFont();
            const auto sprite = [&](const std::string& rel) -> ImTextureID {
                if (ui_root.empty() || rel.empty()) return ImTextureID{};
                return imgui.uiImage(ui_root, rel);
            };
            // Texto con contorno oscuro (legible sobre cualquier fondo).
            const auto outlined = [&](const std::string& t, ImVec2 center, float size, ImU32 col) {
                const ImVec2 ts = font->CalcTextSizeA(size, FLT_MAX, 0.0f, t.c_str());
                const ImVec2 at{std::floor(center.x - ts.x * 0.5f), std::floor(center.y - ts.y * 0.5f)};
                const ImU32 shadow = IM_COL32(0, 0, 0, (col >> IM_COL32_A_SHIFT) & 0xFF);
                const float o = std::max(1.0f, size * 0.07f);
                fg->AddText(font, size, ImVec2(at.x - o, at.y), shadow, t.c_str());
                fg->AddText(font, size, ImVec2(at.x + o, at.y), shadow, t.c_str());
                fg->AddText(font, size, ImVec2(at.x, at.y - o), shadow, t.c_str());
                fg->AddText(font, size, ImVec2(at.x, at.y + o), shadow, t.c_str());
                fg->AddText(font, size, at, col, t.c_str());
            };
            // Medallon: disco oscuro con borde dorado (el de la interfaz del juego).
            const auto medallion = [&](ImVec2 c, float r, ImU32 tint) {
                if (const ImTextureID t = sprite("UI/Pixel/medallon.png"); t != ImTextureID{}) {
                    fg->AddImage(t, ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), ImVec2(0, 0), ImVec2(1, 1), tint);
                } else {
                    fg->AddCircleFilled(c, r, IM_COL32(30, 22, 18, (tint >> IM_COL32_A_SHIFT) & 0xFF), 40);
                    fg->AddCircle(c, r, IM_COL32(205, 160, 70, (tint >> IM_COL32_A_SHIFT) & 0xFF), 40, std::max(2.0f, r * 0.08f));
                }
            };
            // Barrido de recarga: la parte que falta, oscura, desde arriba en el sentido del reloj.
            const auto sweep = [&](ImVec2 c, float r, float frac, ImU32 col) {
                constexpr float kPi = 3.14159265f;
                const float a0 = -kPi * 0.5f;
                const float a1 = a0 + std::clamp(frac, 0.0f, 1.0f) * kPi * 2.0f;
                for (float s0 = a0; s0 < a1 - 1e-3f; s0 += kPi * 0.5f) {
                    const float s1 = std::min(s0 + kPi * 0.5f, a1);
                    fg->PathLineTo(c);
                    fg->PathArcTo(c, r, s0, s1, 10);
                    fg->PathFillConvex(col);
                }
            };
            const bool editing = touch.editMode();
            if (editing) {
                // Editor de la disposicion: el juego oscurecido debajo.
                const ImVec2 d = ImGui::GetIO().DisplaySize;
                fg->AddRectFilled(ImVec2(0, 0), d, IM_COL32(0, 0, 0, 110));
            }
            if (layout.joystick) {
                const dm::TouchControls::StickView s = touch.stick();
                const ImVec2 base{s.base_x, s.base_y};
                const float line = std::max(2.0f, s.radius * 0.05f);
                // Flotante en reposo: solo una pista tenue de donde va el pulgar.
                const float k = s.active || editing || layout.stick_radius_dp <= 0.0f ? 1.0f : 0.5f;
                if (s.active && s.can_sprint) {
                    // Aro de correr: empujar hasta aqui corre (dorado al correr).
                    fg->AddCircle(base, s.sprint_radius,
                                  s.sprint ? IM_COL32(255, 200, 70, alpha(1.4f)) : IM_COL32(240, 220, 170, alpha(0.3f)), 56,
                                  s.sprint ? line * 1.6f : line * 0.6f);
                }
                // Base: disco oscuro translucido con el aro dorado de los orbes; pomo: un medallon.
                fg->AddCircleFilled(base, s.radius * 0.96f, IM_COL32(20, 16, 14, alpha(0.55f * k)), 48);
                if (const ImTextureID ring = sprite("UI/Pixel/orbe_marco.png"); ring != ImTextureID{}) {
                    fg->AddImage(ring, ImVec2(base.x - s.radius, base.y - s.radius), ImVec2(base.x + s.radius, base.y + s.radius),
                                 ImVec2(0, 0), ImVec2(1, 1), IM_COL32(255, 255, 255, alpha(1.2f * k)));
                } else {
                    fg->AddCircle(base, s.radius, IM_COL32(205, 160, 70, alpha(1.0f * k)), 48, line);
                }
                const float kr = s.radius * 0.46f;
                medallion(ImVec2(s.knob_x, s.knob_y), kr,
                          s.sprint ? IM_COL32(255, 225, 150, alpha(1.6f)) : IM_COL32(255, 255, 255, alpha((s.active ? 1.5f : 0.9f) * k)));
            }
            for (std::size_t i = 0; i < layout.buttons.size(); ++i) {
                const dm::TouchButton& b = layout.buttons[i];
                if (!b.visible) continue;
                const ImVec2 c{touch.buttonCenterX(b), touch.buttonCenterY(b)};
                const bool down = touch.buttonDown(i);
                const float r = touch.buttonRadius(b) * (down ? 0.92f : 1.0f);  // se hunde al pulsar
                // Estilos: 0 normal, 1 principal (atacar), 2 menu, 3 contextual (resaltado en oro).
                const float back = b.style == 2 ? 1.1f : 1.4f;
                const int shade = down ? 170 : 255;  // pulsado: mas oscuro
                medallion(c, r, IM_COL32(shade, shade, shade, alpha(back)));
                // Icono: las fichas cuadradas de habilidades algo mayores; los glifos y objetos, dentro del aro.
                const ImTextureID icon = sprite(b.icon);
                if (icon != ImTextureID{}) {
                    const bool tile = b.icon.find("/Habilidades/") != std::string::npos;
                    const float h = r * (tile ? 0.66f : 0.6f);
                    const int v = b.dim ? 110 : (down ? 190 : 255);
                    fg->AddImage(icon, ImVec2(c.x - h, c.y - h), ImVec2(c.x + h, c.y + h), ImVec2(0, 0), ImVec2(1, 1),
                                 IM_COL32(v, v, v, alpha(b.dim ? 1.1f : 1.7f)));
                } else {
                    const std::string& text = b.text.empty() ? b.label : b.text;
                    float size = std::clamp(r * 0.62f, 10.0f, 44.0f);
                    const float w = font->CalcTextSizeA(size, FLT_MAX, 0.0f, text.c_str()).x;
                    if (w > r * 1.5f) size *= r * 1.5f / w;
                    outlined(text, c, size, IM_COL32(245, 230, 190, alpha(1.7f)));
                }
                if (b.cooldown > 0.001f) sweep(c, r * 0.86f, b.cooldown, IM_COL32(0, 0, 0, alpha(1.0f)));
                // Aro: el que pide el juego (color de la clase, rojo sin recurso), o dorado vivo en los principales
                // y contextuales.
                ImU32 ring = 0;
                if (b.ring != 0) {
                    ring = IM_COL32((b.ring >> 24) & 0xFF, (b.ring >> 16) & 0xFF, (b.ring >> 8) & 0xFF, alpha(((b.ring & 0xFF) / 255.0f) * 1.6f));
                } else if (b.style == 1 || b.style == 3) {
                    ring = IM_COL32(255, 205, 90, alpha(b.style == 3 ? 1.6f : 1.2f));
                }
                if (ring != 0) fg->AddCircle(c, r * 0.97f, ring, 48, std::max(2.0f, r * (b.style == 3 ? 0.08f : 0.06f)));
                if (!b.badge.empty()) {
                    // Segundos de recarga (centro) o una cantidad (abajo a la derecha).
                    if (b.cooldown > 0.001f) outlined(b.badge, c, std::clamp(r * 0.62f, 11.0f, 40.0f), IM_COL32(255, 255, 255, alpha(1.8f)));
                    else outlined(b.badge, ImVec2(c.x + r * 0.62f, c.y + r * 0.62f), std::clamp(r * 0.42f, 10.0f, 28.0f),
                                  b.dim ? IM_COL32(255, 110, 90, alpha(1.8f)) : IM_COL32(255, 245, 210, alpha(1.8f)));
                }
                // Contextuales y menus con icono: su nombre corto debajo.
                if (icon != ImTextureID{} && (b.style == 3 || b.style == 2) && !b.text.empty()) {
                    const float size = std::clamp(r * (b.style == 2 ? 0.44f : 0.38f), 10.0f, 26.0f);
                    outlined(b.text, ImVec2(c.x, c.y + r + size * 0.55f), size,
                             b.style == 3 ? IM_COL32(255, 220, 130, alpha(1.8f)) : IM_COL32(235, 225, 200, alpha(1.5f)));
                }
            }
            if (editing) {
                const float u = touch.unit();
                // Lo elegido: aro amarillo (se arrastra; pellizco o - / + cambian el tamano).
                const int sel = touch.editSelected();
                if (sel == dm::TouchControls::kEditStick) {
                    const dm::TouchControls::StickView s = touch.stick();
                    fg->AddCircle(ImVec2(s.base_x, s.base_y), s.radius + 3.0f * u, IM_COL32(255, 220, 60, 255), 56, 3.0f * u);
                } else if (sel >= 0 && static_cast<std::size_t>(sel) < layout.buttons.size()) {
                    const dm::TouchButton& b = layout.buttons[static_cast<std::size_t>(sel)];
                    fg->AddCircle(ImVec2(touch.buttonCenterX(b), touch.buttonCenterY(b)), touch.buttonRadius(b) + 3.0f * u,
                                  IM_COL32(255, 220, 60, 255), 48, 3.0f * u);
                }
                // La barra de arriba (la maneja TouchControls) y una ayuda.
                const float fs = std::clamp(16.0f * u, 13.0f, 40.0f);
                float bottom = 0.0f;
                for (const dm::TouchControls::EditItem& it : touch.editPanel()) {
                    const bool done = it.label == "Done";
                    fg->AddRectFilled(ImVec2(it.x0, it.y0), ImVec2(it.x1, it.y1),
                                      done ? IM_COL32(60, 140, 70, 235) : IM_COL32(25, 28, 36, 235), 8.0f * u);
                    fg->AddRect(ImVec2(it.x0, it.y0), ImVec2(it.x1, it.y1), IM_COL32(255, 255, 255, 200), 8.0f * u, 0, 2.0f);
                    const float size = it.label.size() == 1 ? fs * 1.5f : fs;
                    const ImVec2 ts = font->CalcTextSizeA(size, FLT_MAX, 0.0f, it.label.c_str());
                    fg->AddText(font, size, ImVec2((it.x0 + it.x1 - ts.x) * 0.5f, (it.y0 + it.y1 - ts.y) * 0.5f),
                                IM_COL32(255, 255, 255, 255), it.label.c_str());
                    bottom = it.y1;
                }
                const char* help = sel == -1 ? "Drag a control to move it. Select one to resize it (pinch or - / +)."
                                             : "Drag to move. Pinch with a second finger or use - / + to resize.";
                const ImVec2 hs = font->CalcTextSizeA(fs * 0.85f, FLT_MAX, 0.0f, help);
                const ImVec2 hat{(ImGui::GetIO().DisplaySize.x - hs.x) * 0.5f, bottom + 8.0f * u};
                fg->AddRectFilled(ImVec2(hat.x - 8.0f, hat.y - 4.0f), ImVec2(hat.x + hs.x + 8.0f, hat.y + hs.y + 4.0f),
                                  IM_COL32(0, 0, 0, 170), 6.0f);
                fg->AddText(font, fs * 0.85f, hat, IM_COL32(255, 235, 170, 255), help);
            }
        };

#if defined(__ANDROID__)
        // --- Teclado en pantalla (IME) ---
        // Abierto mientras un campo de texto (UIInputField) tiene el foco y
        // cerrado al perderlo (Intro, clic fuera, el script). Si el jugador lo
        // cierra (Atras), el campo pierde el foco: tocarlo otra vez lo abre. La
        // interfaz sube lo justo para que el teclado no tape el campo.
        struct SoftKeyboard {
            bool shown = false;      // pedido a Android
            bool seen = false;       // ya se vio abierto (alto > 0)
            bool retried = false;    // segundo intento si no aparecio
            float height = 0.0f;     // pixeles de la imagen
            float poll = 0.0f;       // segundos hasta preguntar el alto otra vez
            float since_show = 0.0f;
            float offset = 0.0f;     // lo que sube la interfaz
            bool password = false;   // teclado de contrasena
        } ime;
        const auto update_soft_keyboard = [&](float dt) {
            const bool typing = game_ui.typing();
            bool password = false;
            if (typing && world.registry().valid(game_ui.focusedField())) {
                const ui::InputField* f = world.registry().try_get<ui::InputField>(game_ui.focusedField());
                password = f != nullptr && f->password;
            }
            if (typing != ime.shown || (typing && password != ime.password)) {
                window.showSoftKeyboard(typing, password);
                ime.password = password;
                std::cout << "[Juego] Teclado en pantalla: " << (typing ? "abrir" : "cerrar") << std::endl;
                ime.shown = typing;
                ime.seen = ime.retried = false;
                ime.since_show = 0.0f;
                ime.poll = 0.1f;
            }
            if (ime.shown) {
                ime.since_show += dt;
                ime.poll -= dt;
                if (ime.poll <= 0.0f) {
                    ime.poll = 0.15f;
                    ime.height = window.softKeyboardHeight();
                }
                if (ime.height > 0.0f) {
                    ime.seen = true;
                } else if (ime.seen) {
                    // Lo cerro el jugador: deja de escribir.
                    game_ui.focus(world, entt::null);
                } else if (!ime.retried && ime.since_show > 0.7f) {
                    ime.retried = true;
                    window.showSoftKeyboard(true, ime.password);
                }
            } else if (ime.height > 0.0f) {
                ime.poll -= dt;
                if (ime.poll <= 0.0f) {
                    ime.poll = 0.15f;
                    ime.height = window.softKeyboardHeight();
                }
            }
            float target = 0.0f;
            ui::UiRect r;
            if (typing && ime.height > 0.0f && game_ui.rectOf(game_ui.focusedField(), r)) {
                const float bottom = r.y + r.h + ime.offset;  // sin desplazar
                const float visible = static_cast<float>(window.height()) - ime.height - 16.0f * window.density();
                target = std::max(bottom - visible, 0.0f);
            }
            ime.offset = target;
            game_ui.setViewOffsetY(target);
        };
#endif

        // --- Banner del motor mientras carga la escena inicial ---
        // Sigue el mismo que se ve desde que se abrio la ventana (sin fundido
        // de entrada ni pantalla de titulo): al menos kBannerMinSeconds desde
        // el arranque y hasta que la escena esta cargada; despues se funde
        // con el juego, que ya corre debajo.
        constexpr float kBannerMinSeconds = 2.5f;
        constexpr float kBannerFadeSeconds = 0.6f;
        // Calentamiento: con la escena lista el juego empieza a correr, todavia
        // tapado (ventana oculta o banner opaco). Los primeros frames son los
        // pesados (el primer Update de los scripts, pipelines y texturas que se
        // crean al verlos por primera vez: 3 s solo el primero en
        // PuertoEsmeralda). Se muestra cuando ya va fluido: kWarmupSmoothFrames
        // seguidos de menos de kWarmupSmoothSeconds, o kWarmupMaxSeconds
        // despues del primero como mucho.
        constexpr int kWarmupMinFrames = 3;
        constexpr int kWarmupSmoothFrames = 2;
        constexpr float kWarmupSmoothSeconds = 0.1f;
        constexpr float kWarmupMaxSeconds = 3.0f;
        float banner_fade = 0.0f;
        bool banner_done = false;
        int banner_frames = 0;
        bool loaded = false;
        bool game_started = false;      // el juego corre (aunque aun no se vea)
        bool startup_revealed = false;  // ya se ve: la ventana aparecio o el banner se funde
        int warm_frames = 0;
        int warm_smooth = 0;
        float warm_seconds = 0.0f;
        int reveal_frames = 0;
        // Windows: la ventana del juego aparece (debajo de la de arranque, que
        // queda encima hasta que la del juego ya pinto un par de frames).
        const auto reveal_game_window = [&] {
#if defined(_WIN32)
            splash.keepOnTop();
            // El modo de ahora (un script pudo cambiarlo con Graphics).
            const editor::WindowMode mode = graphics_host.windowMode();
            if (mode == editor::WindowMode::Maximized) {
                window.show(true);
                editor::setRestoreSize(window.handle(), graphics_host.windowWidth(), graphics_host.windowHeight());
            } else {
                editor::applyWindowMode(window.handle(), mode, graphics_host.windowWidth(), graphics_host.windowHeight());
                window.show(false);
            }
            window.pumpEvents();
#endif
        };
        const dm::Input idle_input;
        core::Clock clock;
        float perf_seconds = 0.0f;
        int perf_frames = 0;
        prof::setLog([](const std::string& line) { std::cout << line << std::endl; });
        // CRAMION_PERF_LOG=1: una linea por frame lento (en que se fue el tiempo).
        const bool perf_log = [] {
            const char* v = std::getenv("CRAMION_PERF_LOG");
            return v != nullptr && v[0] != '\0' && v[0] != '0';
        }();
        double last_slow_log = -10.0;
        double run_seconds = 0.0;
#if !defined(__ANDROID__)
        double profile_seconds = 0.0;  // --profile: segundos de juego en pantalla
        double shot_seconds = 0.0;     // --shot: lo mismo
#if !defined(__ANDROID__)
        // --graphics: "clave=valor" con el tipo de cada valor. Los scripts del
        // juego ponen los suyos al empezar (y al abrir su menu): se repite.
        double test_seconds = 0.0;
        double test_graphics_next = 0.0;
        int test_timing_frames = 0;
        int test_timing_wanted = 120;
        std::map<std::string, double> test_timing_ms;
        std::map<std::string, double> test_timing_peak;
        double test_timing_total_peak = 0.0;
        // fly y burst: de donde a donde va la camara de la prueba.
        float fly_from[6] = {};
        float fly_to[6] = {};
        double fly_start = 0.0;
        double fly_seconds = 0.0;
        int burst_total = 0;
        int burst_done = 0;
        std::string burst_name;
        const auto place_test_camera = [&](double t) {
            for (int i = 0; i < 6; ++i) {
                g_dev_cli.camera[i] = fly_from[i] + (fly_to[i] - fly_from[i]) * static_cast<float>(std::clamp(t, 0.0, 1.0));
            }
        };
        std::vector<std::string> test_timing_order;
        double test_timing_total = 0.0;
        const auto apply_test_graphics = [&](bool report) {
            for (const std::string& assignment : g_dev_cli.graphics) {
                const std::size_t eq = assignment.find('=');
                if (eq == std::string::npos || eq == 0) continue;
                const std::string key = assignment.substr(0, eq);
                const std::string text = assignment.substr(eq + 1);
                scripting::GraphicsValue value = text;
                char* end = nullptr;
                const double number = std::strtod(text.c_str(), &end);
                if (text == "true" || text == "false") value = text == "true";
                else if (end != nullptr && end != text.c_str() && *end == '\0') value = number;
                std::string error;
                const bool ok = graphics_host.set(key, value, error);
                if (report) std::cout << "[Pruebas] " << assignment << (ok ? "" : ": " + error) << std::endl;
            }
        };
        // --tour: ordenes seguidas. Los componentes que cambia se vuelven a poner
        // cada segundo, como los ajustes: el juego tambien escribe los suyos.
        std::vector<std::string> tour_lines;
        std::size_t tour_next = 0;
        double tour_wait_until = 0.0;
        std::string tour_timing_name;
        std::string tour_drawn_name;
        std::vector<std::array<std::string, 3>> tour_components;
        if (!g_dev_cli.tour.empty()) {
            std::ifstream in(g_dev_cli.tour, std::ios::binary);
            for (std::string line; std::getline(in, line);) {
                while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
                if (!line.empty() && line.front() != '#') tour_lines.push_back(line);
            }
            std::cout << "[Pruebas] Recorrido de " << tour_lines.size() << " ordenes" << std::endl;
        }
        const auto apply_tour_component = [&](const std::array<std::string, 3>& c, bool report) {
            std::string error;
            const ecs::Entity e = world.findByName(c[0]);
            const bool ok = e.valid() && ecs::componentFromJson(world, e, c[1], c[2], &error);
            if (report) {
                std::cout << "[Pruebas] " << c[0] << " " << c[1] << " " << c[2]
                          << (ok ? "" : e.valid() ? ": " + error : std::string(": no existe esa entidad")) << std::endl;
            }
        };
#endif
#endif
        // Linea de rendimiento: CPU del hilo principal (el frame menos la
        // espera a la GPU, como el componente Profiler) y GPU de todas las
        // vistas del frame (Render Textures incluidas).
        double perf_cpu_ms = 0.0;
        double perf_wait_ms = 0.0;
        double perf_gpu_ms = 0.0;
        double last_fence_total = renderer.fenceWaitTotalMs();
        double last_gpu_total = renderer.gpuTotalMs();
        cvar::CVarBase* upload_mb_cvar = nullptr;
        std::uint64_t upload_mb_version = ~0ull;
        // --- Pruebas automaticas (--run-tests, como el del editor) ---
        // Con la escena inicial ya jugando pone un objeto "Pruebas" con el
        // script CramionTests (sdk/cramion/Test.h; las pruebas CRAMION_TEST van
        // compiladas en los scripts de C++ del juego), las sigue con
        // ScriptSystem::testStep, escribe el resultado (consola, log y JUnit)
        // y cierra el juego con su codigo de salida (g_test_exit).
        struct TestRun {
            enum class Phase { Waiting, Play, Done };
            Phase phase = Phase::Waiting;
            int frames = 0;
            std::string cls;
            entt::entity entity = entt::null;
            float stall = 0.0f;
            std::pair<int, int> progress{-1, -1};
            nlohmann::json cases = nlohmann::json::array();
            std::string last_failure;  // el ultimo caso se quedo a medias (tiempo agotado)
            std::string run_failure;   // la ejecucion entera fallo (no empezo, no responde...)
            std::chrono::steady_clock::time_point started{};
        };
        TestRun test_run;
        // Mismos plazos que el editor (EditorPlatform.cpp): sin ningun caso en
        // 30 s o sin avanzar en 10 min, se da por colgada. La escena inicial
        // tiene 3 min para cargar.
        constexpr float kTestStartSeconds = 30.0f;
        constexpr float kTestStallSeconds = 600.0f;
        constexpr float kTestLoadSeconds = 180.0f;
        const auto test_finish = [&] {
            TestRun& t = test_run;
            t.phase = TestRun::Phase::Done;
            struct Result {
                std::string file, name, message;
                bool passed = false;
                double seconds = 0.0;
            };
            std::vector<Result> results;
            for (std::size_t i = 0; i < t.cases.size(); ++i) {
                const nlohmann::json& c = t.cases[i];
                if (!c.is_object()) continue;
                Result r;
                r.file = c.value("file", std::string());
                if (r.file.empty()) r.file = t.cls.empty() ? std::string("CramionTests") : t.cls;
                r.name = c.value("name", std::string("?"));
                r.passed = c.value("passed", false);
                r.message = c.value("failure", std::string());
                r.seconds = c.value("seconds", 0.0);
                if (i + 1 == t.cases.size() && !t.last_failure.empty()) {
                    r.passed = false;
                    r.message = t.last_failure;
                }
                results.push_back(std::move(r));
            }
            if (!t.run_failure.empty()) {
                Result r;
                r.file = t.cls.empty() ? std::string("CramionTests") : t.cls;
                r.name = "Pruebas";
                r.message = t.run_failure;
                results.push_back(std::move(r));
            }
            int passed = 0, failed = 0;
            for (const Result& r : results) (r.passed ? passed : failed) += 1;
            for (const Result& r : results) {
                testPrint(std::string("[Pruebas] ") + (r.passed ? "OK" : "FALLO") + "  " + r.file + " :: " + r.name +
                          (r.message.empty() ? "" : "  -- " + r.message));
            }
            testPrint("[Pruebas] " + std::to_string(passed) + " bien, " + std::to_string(failed) + " mal");
            if (!g_test_cli.junit.empty()) {
                std::ofstream x(g_test_cli.junit, std::ios::binary | std::ios::trunc);
                const double total =
                    std::chrono::duration<double>(std::chrono::steady_clock::now() - t.started).count();
                x << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<testsuites name=\"Cramion\" tests=\"" << results.size()
                  << "\" failures=\"" << failed << "\" skipped=\"0\" time=\"" << total << "\">\n";
                x << "  <testsuite name=\"" << xmlEscape(title) << "\" tests=\"" << results.size() << "\" failures=\""
                  << failed << "\">\n";
                for (const Result& r : results) {
                    x << "    <testcase classname=\"" << xmlEscape(r.file) << "\" name=\"" << xmlEscape(r.name) << "\" time=\""
                      << r.seconds << "\">";
                    if (!r.passed) x << "<failure message=\"" << xmlEscape(r.message) << "\"/>";
                    x << "</testcase>\n";
                }
                x << "  </testsuite>\n</testsuites>\n";
                if (!x) testPrint("[Pruebas] No se pudo escribir el informe JUnit");
            }
            // Ningun caso (CramionTests sin CRAMION_TEST): como "no hay pruebas".
            g_test_exit = failed > 0 ? 1 : results.empty() ? 2 : 0;
            quit = true;
        };
        // Sin pruebas que ejecutar (codigo 2) o el juego no llego a ellas (3).
        const auto test_abandon = [&](int code, const std::string& why) {
            testPrint("[Pruebas] " + why);
            test_run.phase = TestRun::Phase::Done;
            g_test_exit = code;
            quit = true;
        };
        const auto test_step = [&](float delta, bool game_running) {
            TestRun& t = test_run;
            if (!g_test_cli.enabled || t.phase == TestRun::Phase::Done) return;
            if (t.phase == TestRun::Phase::Waiting) {
                const float since_launch =
                    std::chrono::duration<float>(std::chrono::steady_clock::now() - launch_time).count();
                if (!game_running || load.stage != SceneLoad::Stage::Done || !scripts.running()) {
                    t.frames = 0;
                    if (since_launch > kTestLoadSeconds) {
                        test_abandon(3, "La escena inicial no termino de cargar en " +
                                            std::to_string(static_cast<int>(kTestLoadSeconds)) + " s");
                    }
                    return;
                }
                if (++t.frames < 3) return;  // como el editor: un par de frames de juego antes
                t.started = std::chrono::steady_clock::now();
                if (cpp_scripts.dll().empty()) {
                    test_abandon(2, "No hay pruebas: el juego no tiene scripts de C++ (las pruebas son CRAMION_TEST)");
                    return;
                }
                std::string error;
                if (!scripts.loadTestFile("", &error)) {
                    t.run_failure = "No se pudieron preparar: " + error;
                    test_finish();
                    return;
                }
                t.cls = scripts.testCall("class");
                if (t.cls.empty()) t.cls = "CramionTests";
                // Con el .dll ya compilado no siempre se sabe que clases lleva
                // (sin schema.json): si se sabe y falta, no hay pruebas.
                const std::vector<std::string> classes = cpp_scripts.classes();
                if (!classes.empty() && std::find(classes.begin(), classes.end(), t.cls) == classes.end()) {
                    test_abandon(2, "No hay pruebas: los scripts de C++ del juego no tienen la clase " + t.cls +
                                        " (ninguna prueba incluye <cramion/Test.h>)");
                    return;
                }
                bool in_scene = false;
                for (const entt::entity h : world.registry().view<scripting::CppScript>()) {
                    const scripting::CppScript& s = world.registry().get<scripting::CppScript>(h);
                    in_scene = in_scene || (s.enabled && s.class_name == t.cls);
                }
                if (!in_scene) {
                    scripts.testCall("begin");  // sin resultados de antes
                    ecs::Entity e = world.create("Pruebas");
                    e.add<scripting::CppScript>().class_name = t.cls;
                    t.entity = e.handle();
                }
                testPrint("[Pruebas] Ejecutando " + t.cls + "...");
                t.stall = 0.0f;
                t.progress = {-1, -1};
                t.phase = TestRun::Phase::Play;
                return;
            }
            // Play: el estado que cuenta Test.results (native/TestApi.cpp).
            const nlohmann::json status = nlohmann::json::parse(scripts.testStep(delta), nullptr, false);
            if (!status.is_object()) {
                t.run_failure = "Las pruebas no responden (se cambio de escena o se pararon los scripts?)";
                test_finish();
                return;
            }
            const std::string state = status.value("state", std::string("failed"));
            if (status.contains("cases") && status["cases"].is_array()) t.cases = status["cases"];
            const std::pair<int, int> progress{static_cast<int>(t.cases.size()), status.value("assertions", 0)};
            if (progress != t.progress) {
                t.progress = progress;
                t.stall = 0.0f;
            } else {
                t.stall += delta;
            }
            const float limit = t.cases.empty() ? kTestStartSeconds : kTestStallSeconds;
            if (state == "running" && t.stall < limit) return;
            if (state == "running") {
                scripts.testCall("abort");
                const std::string why = "tiempo agotado (" + std::to_string(static_cast<int>(limit)) + " s sin avanzar)";
                if (!t.cases.empty()) {
                    t.last_failure = why;
                } else {
                    t.run_failure = why + ": ninguna prueba empezo (el juego lleva la clase " + t.cls + "?)";
                }
            } else if (t.cases.empty() && state == "failed") {
                t.run_failure = status.value("message", std::string("fallo"));
            }
            test_finish();
        };

        FrameLimiter frame_limiter;  // Graphics "fps_limit"
        if (graphics_host.fpsLimit() > 0) std::cout << "[Juego] Tope de FPS: " << graphics_host.fpsLimit() << std::endl;
        // RAM fuera del AssetManager (MemoryPressure.h). Mientras carga una
        // escena no se tocan (el hilo de carga usa el AssetManager y la escena).
        //  - La escena: sus mallas cuentan en la cifra de los modelos (y en el
        //    presupuesto) y RenderSync deja de guardar los modelos sin
        //    instancias para que el AssetManager pueda soltarlos (y suelta las
        //    texturas en la RAM de los que no estan en la GPU).
        //  - El audio: los sonidos parados (solo con un aviso del sistema).
        //  - El renderizador: las texturas de los sprites sin usar y, con un
        //    aviso critico, la cache de pipelines (a disco y vacia).
        std::uint64_t scene_ram_bytes = 0;
        const memory::RamClientScope ram_scene(memory::RamClient{
            "Escena",
            [&]() -> std::uint64_t {
                if (loaded && !scene_loading()) scene_ram_bytes = sync.sceneModelBytes(scene);
                return scene_ram_bytes;
            },
            [&](std::optional<assets::TrimLevel> level) -> std::uint64_t {
                if (!loaded || scene_loading()) return 0;
                sync.prepareLater({});       // (ni uno mas por adelantado)
                sync.releaseUnusedModels();  // los suelta el AssetManager (va despues)
                // Las texturas en la RAM de los modelos de la escena sin
                // instancias y fuera de la GPU: con un aviso, ya; pasado el
                // presupuesto, las que llevan 5 s asi.
                return sync.releaseIdleTextures(scene, renderer, level ? 0.0f : 5.0f);
            },
            true});
        const memory::RamClientScope ram_audio(memory::RamClient{
            "Audio",
            [&]() -> std::uint64_t { return audio.decodedBytes(); },
            [&](std::optional<assets::TrimLevel> level) -> std::uint64_t {
                return level ? audio.releaseIdleVoices() : 0;
            },
            false});
        const memory::RamClientScope ram_render(memory::RamClient{
            "Render",
            {},
            [&](std::optional<assets::TrimLevel> level) -> std::uint64_t {
                if (!level || *level == assets::TrimLevel::Moderate) return 0;
                renderer.trimSpriteTextures();
                return *level == assets::TrimLevel::Critical ? renderer.trimPipelineCache() : 0;
            },
            false});
        // Mientras se leen los modelos de la escena no se suelta nada del
        // AssetManager (lo soltado se tendria que volver a leer para subirlo):
        // los avisos de memoria esperan a que acabe (se guarda el mayor).
        const auto models_loading = [&] { return load.stage == SceneLoad::Stage::Models; };
#if defined(__ANDROID__)
        // En segundo plano (sin superficie) pumpEvents espera dentro sin volver
        // al bucle: los avisos de memoria se atienden alli, al momento.
        dm::Window::setBackgroundHandler([&]() {
            if (dm::Window::takeLowMemoryEvents() > 0) memory::notifyLowMemory();
            if (!models_loading()) memory::tickAssetRam(asset_manager, true);
        });
        struct BackgroundHandlerReset {
            ~BackgroundHandlerReset() { dm::Window::setBackgroundHandler({}); }
        } background_handler_reset;
#endif
        // Hasta la escena inicial todo es carga (banner, descomprimir, subir).
        prof::setLoading(true);
        // Hasta que el juego aparece, el presupuesto adaptativo no mide: los
        // frames de la carga (tandas de 250 ms subiendo modelos) y los primeros
        // del juego no son los de verdad, y bajaba la resolucion antes de
        // empezar (1920 -> 1670 -> 1478 en PuertoEsmeralda).
        renderer.setBudgetSuspended(true);
        auto previous_frame_start = std::chrono::steady_clock::now();
        while (!quit) {
            const auto frame_start = std::chrono::steady_clock::now();
            // Lo que tardo de verdad el frame anterior (clock.tick lo recorta a 0,25 s).
            const float real_dt = std::chrono::duration<float>(frame_start - previous_frame_start).count();
            previous_frame_start = frame_start;
            float physics_ms = 0.0f, streaming_ms = 0.0f, sync_ms = 0.0f, render_ms = 0.0f;
            const auto ms_since = [](std::chrono::steady_clock::time_point t) {
                return std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t).count();
            };
            // Bytes por frame para subir terrenos a la GPU (stream.UploadMBPerFrame).
            if (upload_mb_cvar == nullptr) upload_mb_cvar = cvar::Registry::instance().find("stream.UploadMBPerFrame");
            if (upload_mb_cvar != nullptr && upload_mb_cvar->version() != upload_mb_version) {
                upload_mb_version = upload_mb_cvar->version();
                double mb = 16.0;
                if (!cvar::detail::parseNumber(upload_mb_cvar->toString(), mb)) mb = 16.0;
                renderer.setTerrainUploadBudget(static_cast<std::size_t>(std::max(mb, 0.25) * 1024.0 * 1024.0));
            }
            prof::beginFrame();
            const float clock_dt = clock.tick();  // sin recortar (el Profiler mide los frames reales)
            const float dt = std::min(clock_dt, 0.1f);
            // Time.timeScale (GameTime.h): lo del juego va con game_dt; la
            // interfaz, la camara orbital y el banner, con el tiempo real.
            const float game_dt = gametime::beginFrame(dt);
            touch_time += clock_dt;
            // SALIDA: con baja latencia, la espera (Reflex / Anti-Lag 2 /
            // present_wait) va antes de leer la entrada. Apagada no hace nada.
            if (!vr) {
                CR_PROFILE_SCOPE("Baja latencia (espera)");
                renderer.beginLatencyFrame();
            }
            {
                CR_PROFILE_SCOPE("Eventos de la ventana");
                window.pumpEvents();
            }
            // RAM de los modelos (presupuesto, MemoryPressure.h) y avisos de
            // memoria baja del sistema.
#if defined(__ANDROID__)
            if (dm::Window::takeLowMemoryEvents() > 0) memory::notifyLowMemory();
            if (dm::Window::app() != nullptr) {
                // Al momento (clase Java en memoria) y, si no se pudo, cada 2 s.
                static const bool callbacks = android::installMemoryCallbacks(dm::Window::app()->activity->vm,
                                                                              dm::Window::app()->activity->clazz);
                (void)callbacks;
            }
            android::pollMemoryPressure(dm::Window::app() != nullptr ? dm::Window::app()->activity->vm : nullptr);
#endif
            if (!models_loading()) memory::tickAssetRam(asset_manager);  // (no con el hilo de carga leyendo)
            // Lo que un script apago con un dedo encima se suelta.
            synthesized.clear();
            touch.update(synthesized);
            for (dm::Event& s : synthesized) feed(s);
            touch.apply(input);  // el joystick virtual a los ejes
            // VR: espera al casco, poses de la cabeza y los mandos, y sus
            // botones a Input (Input Actions "XR Right Trigger"...).
            if (vr) {
                renderer.xr().beginFrame();
                renderer.xr().applyToInput(input);
                if (renderer.xr().exitRequested()) quit = true;
            }
            renderer.applyPendingResize();
            imgui.beginFrame();
            // SALIDA: el clic izquierdo marca el frame para el indicador de
            // latencia de Reflex (sin Reflex, o con el ajuste latency_flash
            // apagado, que es lo de por defecto, no hace nada).
            if (!vr && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) renderer.latencyTriggerFlash();
            imgui.updateThumbnails();  // sube las imagenes ya decodificadas (banner, UI)
            const ImVec2 display = ImGui::GetIO().DisplaySize;

            // Se empieza a cargar con el banner ya en pantalla (segundo frame).
            if (!loaded && banner_frames++ > 0) {
                loaded = true;
                begin_load(scene_file);
            }
            // Windows: cerrar la ventana de arranque (Alt+F4, la barra de tareas) cierra el juego.
            if (use_splash && !banner_done && splash.closeRequested()) quit = true;
            float load_fraction = 1.0f;
            std::string load_text;
            if (scene_loading()) step_load(load_fraction, load_text);
            const bool scene_ready = loaded && !scene_loading();
            // El banner se dibuja al final del frame (encima de la interfaz
            // del juego y de los controles mientras se funde).
            float banner_alpha = 0.0f;
            float banner_progress = -1.0f;
            std::string banner_status;
            if (!banner_done) {
                const float since_launch =
                    std::chrono::duration<float>(std::chrono::steady_clock::now() - launch_time).count();
                if (!scene_ready) {
                    if (loaded) startup_progress(kSceneStart + kSceneSpan * std::clamp(load_fraction, 0.0f, 1.0f), load_text);
                } else if (!game_started) {
                    // Al menos kBannerMinSeconds de banner (la intro del motor).
                    startup_progress(kSceneStart + kSceneSpan, "Iniciando el juego");
                    if (since_launch >= kBannerMinSeconds) {
                        game_started = true;
                        startup_mark("Empieza el juego (aun tapado)");
                    }
                } else if (!startup_revealed) {
                    // real_dt: lo que tardo el frame anterior, que ya fue de juego.
                    ++warm_frames;
                    if (warm_frames > 1) warm_seconds += real_dt;  // el primero (el mas pesado) no cuenta para el tope
                    warm_smooth = real_dt < kWarmupSmoothSeconds ? warm_smooth + 1 : 0;
                    if (warm_frames <= 8) {
                        startup_mark("Frame " + std::to_string(warm_frames) + " del juego, " +
                                     std::to_string(static_cast<int>(real_dt * 1000.0f)) + " ms");
                    }
                    startup_progress(kSceneStart + kSceneSpan + 0.05f * std::min(1.0f, static_cast<float>(warm_frames) / 4.0f),
                                     "Iniciando el juego");
                    if (warm_frames >= kWarmupMinFrames &&
                        (warm_smooth >= kWarmupSmoothFrames || warm_seconds >= kWarmupMaxSeconds)) {
                        startup_revealed = true;
                        renderer.setBudgetSuspended(false);  // desde aqui mide el juego de verdad
                        startup_progress(1.0f, "Listo");
                        startup_mark(warm_smooth >= kWarmupSmoothFrames ? "El juego ya va fluido: aparece"
                                                                        : "El juego aparece (sin llegar a ir fluido)");
                        if (use_splash) reveal_game_window();
                    }
                }
                if (use_splash) {
                    // La ventana de arranque se va cuando la del juego ya pinto unos frames.
                    if (startup_revealed && ++reveal_frames > 2) {
                        splash.close();
                        banner_done = true;
                        startup_phase = false;
                        startup_mark("Ventana del juego en pantalla");
                    }
                } else {
                    if (startup_revealed) banner_fade += dt;
                    if (banner_fade >= kBannerFadeSeconds) {
                        banner_done = true;
                        startup_phase = false;
                        startup_mark("Banner fundido: el juego en pantalla");
                    } else {
                        banner_alpha = 1.0f - banner_fade / kBannerFadeSeconds;
                        if (!startup_revealed) startup_state(banner_progress, banner_status);
                    }
                }
            } else if (scene_loading() && show_engine_loading) {
                // Cambio de escena desde el juego (Scene.load): la barra del
                // motor solo con "Mostrar progreso de carga del motor". Sin
                // ella se sigue viendo el ultimo frame hasta que la escena
                // nueva esta lista (la pantalla de carga es cosa del juego:
                // Scene.loadAsync).
                draw_loading(display, load_fraction, loadingText(load_text));
            }
            // El juego corre con la escena lista y el banner minimo cumplido,
            // tambien mientras se calienta tapado (sin la entrada del jugador).
            const bool running = scene_ready && game_started;
            // --run-tests: con los segundos reales (clock_dt; dt va recortado a 0.1).
            test_step(clock_dt, running);
            if (running && vr) {
                xr_rig.update(world, renderer.xr());  // camara y mandos antes de la logica
            } else {
                xr_rig.reset();
            }
            if (running) {
                int steps = 0;
                {
                    CR_PROFILE_SCOPE("Fisica");
                    const auto t = std::chrono::steady_clock::now();
                    xr_rig.updateCollisions(world);  // el Jugador VR no choca con lo que se coge
                    steps = physics.update(world, game_dt, true);
                    physics_ms = ms_since(t);
                }
                {
                    CR_PROFILE_SCOPE("Particulas y liquidos");
                    particles.setViewer(scene.camera().position(), scene.camera().forward());
                    particles.update(world, game_dt, &physics);
                    fluids.update(world, game_dt, true, &physics, renderer);
                }
                {
                    CR_PROFILE_SCOPE("2D, fuego y splines");
                    twod_system.update(world, game_dt, twod::System2D::Mode::Play);
                    fire::updateFires(world, game_dt, fire::FireMode::Play, &terrains);
                    spline::updateSplineFollowers(world, game_dt);
                }
                {
                    CR_PROFILE_SCOPE("Streaming (World Partition y teselas)");
                    const auto t = std::chrono::steady_clock::now();
                    partition.update(world, scene.camera().position());
                    terrain_streamer.update(world, terrains, scene.camera().position(), true, false);
                    streaming_ms = ms_since(t);
                }
                {
                    CR_PROFILE_SCOPE("Multitudes");
                    crowds.update(world, game_dt, scene.camera().position());
                }
                {
                    const gameplay::AccessibilitySettings& a = gameplay::accessibility();
                    renderer.setAccessibility({a.colorblind_mode, a.colorblind_strength, a.colorblind_correct, a.reduce_motion});
                }
                {
                    CR_PROFILE_SCOPE("Navegacion");
                    nav.update(world, game_dt, true, nav_settings.runtime_generation);
                }
                // Un clic sobre la interfaz no llega al juego.
                script_input = input;
                game_ui.filterGameInput(script_input);
                scripts.setInput(game_ui.typing() || !startup_revealed ? nullptr : &script_input);
                if (!game_ui.typing()) {
                    const auto down = [&](dm::Key a, dm::Key b) { return input.isKeyDown(a) || input.isKeyDown(b); };
                    physics.driveVehiclesWithKeyboard(world, down(dm::Key::W, dm::Key::Up), down(dm::Key::S, dm::Key::Down),
                                                      down(dm::Key::A, dm::Key::Left), down(dm::Key::D, dm::Key::Right),
                                                      input.isKeyDown(dm::Key::Space));
                    physics::PhysicsSystem::CharacterKeys keys;
                    keys.forward = down(dm::Key::W, dm::Key::Up);
                    keys.back = down(dm::Key::S, dm::Key::Down);
                    keys.left = down(dm::Key::A, dm::Key::Left);
                    keys.right = down(dm::Key::D, dm::Key::Right);
                    keys.run = down(dm::Key::LeftShift, dm::Key::RightShift);
                    keys.jump = input.isKeyDown(dm::Key::Space);
                    keys.crouch = down(dm::Key::C, dm::Key::LeftControl);
                    physics.driveCharactersWithKeyboard(world, keys);
                }
                {
                    CR_PROFILE_SCOPE("Scripts");
                    scripts.fixedUpdate(world, physics_settings.fixed_step, steps);
                    scripts.update(world, game_dt);
                }
                cpp_scripts.setInput(game_ui.typing() || !startup_revealed ? nullptr : &script_input);
                {
                    CR_PROFILE_SCOPE("Scripts C++");
                    cpp_scripts.fixedUpdate(world, physics_settings.fixed_step, steps);
                    cpp_scripts.update(world, game_dt);
                }
                {
                    CR_PROFILE_SCOPE("Claves, cinematicas y repeticiones");
                    keyframes.update(world, game_dt);  // antes de las camaras: pueden seguir a lo animado
                    cinematics.update(world, game_dt, true);
                    replays.update(world, game_dt);  // despues de los scripts
                }
                if (platform::Steam::instance().available()) platform::Steam::instance().update();
                // Origen flotante: si la camara se alejo mucho del (0,0,0), todo
                // se desplaza para que vuelva cerca (nada tiembla a 100 km).
                {
                    core::Vec3 focus, look;
                    main_camera(focus, look);
                    if (const std::optional<core::Vec3> offset = ecs::updateFloatingOrigin(world, focus)) {
                        physics.shiftOrigin(*offset);
                        particles.shiftOrigin(*offset);
                        fluids.shiftOrigin(*offset);
                        vfx_system.shiftOrigin(*offset);
                        nav.shiftOrigin(*offset);
                        voxels.shiftOrigin(*offset);
                        cinematics.shiftOrigin(*offset);
                        audio.shiftOrigin(*offset);
                        partition.shiftOrigin(*offset);
                        scripts.shiftOrigin(*offset);
                        cpp_scripts.shiftOrigin(*offset);
                        renderer.shiftOrigin(*offset);
                        orbit.target = orbit.target - *offset;
                        std::cout << "[Juego] Origen del mundo desplazado; origen = (" << world.origin().x << ", "
                                  << world.origin().y << ", " << world.origin().z << ")\n";
                    }
                }
                // Oyente: AudioListener o la camara principal.
                core::Vec3 position, forward;
                main_camera(position, forward);
                {
                    CR_PROFILE_SCOPE("Audio");
                    audio.update(world, dt, position, forward);
                }
                {
                    CR_PROFILE_SCOPE("Video y voxeles");
                    // Video: reloj, frame a la GPU y audio a sus voces (antes de sync.sync).
                    video.update(world, game_dt, dt);
                    voxels.update(game_dt, position);  // agua y senales de los bloques: con Time.timeScale
                }
#if defined(__ANDROID__)
                pollAndroidCVars(false);
#endif
                // Interfaz: toda la ventana.
                const ui::UiInput ui_input = editor::uiInputFromImGui(ImVec2(0, 0), display, true, game_ui.typing());
                {
                    // Zonas propias de la interfaz en el perfil ([Rendimiento] zonas).
                    prof::Scope ui_zone("Interfaz (UiSystem)");
                    game_ui.setAssetsRoot(project->assetsFolder());  // mascaras por sprite
                    game_ui.update(world, display.x, display.y, ui_input, true, static_cast<float>(ImGui::GetTime()));
                }
#if defined(__ANDROID__)
                update_soft_keyboard(dt);
#endif
                // UI en el mundo (Canvas en modo Mundo): con los rayos de las
                // manos en VR; sus paneles los dibuja el render.
                std::optional<prof::Scope> ui_events_zone;
                ui_events_zone.emplace("Interfaz (mundo y eventos)");
                game_ui.updateWorld(world, xr_rig.uiPointers(), true, static_cast<float>(ImGui::GetTime()));
                xr_rig.setUiHits(game_ui.pointerHits());
                for (const ui::UiEvent& e : game_ui.takeEvents()) {
                    switch (e.kind) {
                        case ui::UiEvent::Kind::Click: scripts.callMethod(e.target, e.method, e.source); break;
                        case ui::UiEvent::Kind::Number: scripts.callMethod(e.target, e.method, e.number); break;
                        case ui::UiEvent::Kind::Text: scripts.callMethod(e.target, e.method, e.text); break;
                        case ui::UiEvent::Kind::Bool: scripts.callMethod(e.target, e.method, e.flag); break;
                        case ui::UiEvent::Kind::Pointer: scripts.callMethod(e.target, e.method, e.source); break;
                    }
                    // Y al script de C++ del objeto (Script::on("OnJugar", ...) / onMessage).
                    switch (e.kind) {
                        case ui::UiEvent::Kind::Click: cpp_scripts.sendMessage(e.target, e.method, cpp_scripts.entityJson(e.source)); break;
                        case ui::UiEvent::Kind::Number: cpp_scripts.sendMessage(e.target, e.method, nlohmann::json(e.number).dump()); break;
                        case ui::UiEvent::Kind::Text: cpp_scripts.sendMessage(e.target, e.method, nlohmann::json(e.text).dump()); break;
                        case ui::UiEvent::Kind::Bool: cpp_scripts.sendMessage(e.target, e.method, e.flag ? "true" : "false"); break;
                        case ui::UiEvent::Kind::Pointer: {
                            // UIEventTrigger: {entity, position, button, other}.
                            const nlohmann::json v{
                                {"entity", nlohmann::json::parse(cpp_scripts.entityJson(e.source))},
                                {"position", {{"$v", {e.position.x, e.position.y, 0.0f}}}},
                                {"button", e.button},
                                {"wheel", e.number},
                                {"other", e.other.valid() ? nlohmann::json::parse(cpp_scripts.entityJson(e.other)) : nlohmann::json()}};
                            cpp_scripts.sendMessage(e.target, e.method, v.dump());
                            break;
                        }
                    }
                }
                renderer.setWorldUi(editor::buildWorldUi(game_ui.worldCanvases(), imgui, project->assetsFolder()));
                ui_events_zone.reset();
                {
                    prof::Scope ui_zone("Interfaz (dibujo)");
                    editor::drawUiList(ImGui::GetBackgroundDrawList(), ImVec2(0, 0), game_ui.drawList(), imgui,
                                       project->assetsFolder());
                }
                // Sin Camera en la escena: vista orbital por defecto.
                if (!has_camera()) update_orbit(dt, display);
                draw_touch();
                // Componente Profiler: FPS, CPU, GPU y memoria en una esquina.
                profiler_overlay.update(clock_dt, renderer);
                static const ecs::Profiler kDevelopmentProfiler{};  // "Mostrar FPS" de la configuracion
                const ecs::Profiler* p = editor::findProfiler(world);
                if (p == nullptr && show_fps) p = &kDevelopmentProfiler;
                if (p != nullptr) {
                    profiler_overlay.draw(ImGui::GetForegroundDrawList(), ImVec2(0, 0), display, *p,
                                          renderer.device().name());
                }
                // Scene::load(...) y Game::quit() desde los scripts.
                if (const std::filesystem::path next = scripts.takeSceneRequest(); !next.empty()) {
                    begin_load(next);
                } else if (scripts.sceneLoads().busy()) {
                    // Scene.loadAsync: la escena actual sigue jugando; el
                    // cambio (si es Single) en un frame, al activarse.
                    scripts.updateSceneLoads(world, async_scene_host);
                }
                if (scripts.takeQuitRequest()) quit = true;
            }
            if (banner_alpha > 0.0f) draw_banner(display, banner_alpha, banner_progress, banner_status);
            // Permiso para enviar el informe del cierre anterior (solo si el
            // juego tiene direccion y el jugador no lo decidio ya), cuando el
            // banner termino.
            if (crash_prompt && banner_done) {
                // Lo decidio un script mientras se preguntaba (Game.setCrashReportConsent;
                // "nunca" ya vacio la cola).
                if (const crash::Consent decided = crash::playerConsent(); decided != crash::Consent::Ask) {
                    crash_prompt = false;
                    if (decided == crash::Consent::Always) crash::uploadQueuedAsync(crash_upload, crash_folder, game_name);
                    if (scripts.cursorLocked()) window.setCursorCaptured(true);  // lo que piden los scripts
                }
            }
            if (crash_prompt && banner_done) {
                // Con el raton capturado (un juego en primera persona que lo
                // bloquea al empezar) el aviso no se podria pulsar: libre
                // mientras se pregunta; al cerrarlo, lo que pidan los scripts.
                if (window.cursorCaptured()) window.setCursorCaptured(false);
                ImGui::SetNextWindowPos(ImVec2(display.x * 0.5f, display.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
                ImGui::SetNextWindowSize(ImVec2(std::min(display.x - 32.0f, 560.0f), 0.0f), ImGuiCond_Always);
                ImGui::Begin("##crash_consent", nullptr,
                             ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                 ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoFocusOnAppearing);
                ImGui::TextWrapped("%s", "La ultima vez el juego se cerro por un error.");
                ImGui::TextWrapped("%s", "Quieres enviar el informe del error a los autores del juego? Lleva lo que "
                                         "hacia el juego al cerrarse (sin datos personales) y les ayuda a arreglarlo.");
                ImGui::Spacing();
                const float w = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * 3.0f) / 4.0f;
                int choice = -1;
                if (ImGui::Button("Enviar", ImVec2(w, 0.0f))) choice = 0;
                ImGui::SameLine();
                if (ImGui::Button("Siempre", ImVec2(w, 0.0f))) choice = 1;
                ImGui::SameLine();
                if (ImGui::Button("No", ImVec2(w, 0.0f))) choice = 2;
                ImGui::SameLine();
                if (ImGui::Button("Nunca", ImVec2(w, 0.0f))) choice = 3;
                ImGui::End();
                if (choice >= 0) {
                    crash_prompt = false;
                    if (scripts.cursorLocked()) window.setCursorCaptured(true);
                    if (choice == 1) crash::setPlayerConsent(crash::Consent::Always);
                    if (choice == 3) crash::setPlayerConsent(crash::Consent::Never);
                    if (choice <= 1) {
                        crash::uploadQueuedAsync(crash_upload, crash_folder, game_name);
                    } else {
                        crash::clearQueue(crash_folder, game_name);  // el informe se queda en disco
                    }
                    std::cout << "[Crash] Informe del cierre anterior: "
                              << (choice <= 1 ? "el jugador lo envia" : "el jugador no lo envia")
                              << (choice == 1 ? " (siempre)" : choice == 3 ? " (nunca)" : "") << "\n";
                }
            }
            {
                CR_PROFILE_SCOPE("ImGui (fin del frame)");
                imgui.endFrame();
            }

            {
                CR_PROFILE_SCOPE("Escena (sol y camara)");
                scene.update(idle_input, dt);
            }
            // Mientras carga no se sincroniza (el hilo usa el AssetManager):
            // se sigue viendo lo anterior, tapado por la pantalla de carga.
            if (loaded && !scene_loading()) {
                const auto t = std::chrono::steady_clock::now();
                sync.sync(world, scene, renderer, running ? game_dt : 0.0f, sync_options);
                // Luces reales de antorchas, farolas... (despues de sync, que rehace la lista).
                voxels.appendBlockLights(scene.camera().position(), scene.lights().points);
                sync_ms = ms_since(t);
                CR_PROFILE_SCOPE("Particulas, VFX y sprites (listas)");
                renderer.setParticles(particles.drawList(scene.camera().position()));
                // Debug.draw* de los scripts: solo con la CVar debug.draw.InGame (si no, ni se recoge).
                if (debugdraw::DebugDraw& debug_draw = debugdraw::shared(); !debug_draw.empty()) {
                    gfx::OverlayGeometry geometry;
                    debug_draw.build(geometry);
                    renderer.setDebugGeometry(std::move(geometry));
                } else if (!renderer.debugGeometry().empty()) {
                    renderer.setDebugGeometry({});
                }
                // La camara (tras sync): distancia y vista de los efectos con tipo.
                vfx_system.setCamera(scene.camera().position(), scene.camera().projection() * scene.camera().view());
                vfx_system.setGroundQuery([&sync](float x, float z, float& h) { return sync.terrainHeight(x, z, h); });
                vfx_system.update(world, running ? game_dt : 0.0f, true, {}, renderer);
                renderer.setSprites(twod_system.drawList(world, scene.camera().position(), scene.camera().forward()));
                voxels.syncRenderer(renderer);
            }
            // VR: los dos ojos al casco; la ventana ve lo de la cabeza.
            if (xr_rig.active()) xr_rig.renderEyes(renderer, scene);
#if !defined(__ANDROID__)
            if (g_dev_cli.has_camera && game_started) {
                // (En coordenadas del mundo: el origen flotante las acerca a 0.)
                const float* c = g_dev_cli.camera;
                const ecs::DVec3 o = world.origin();
                const core::Vec3 origin{static_cast<float>(o.x), static_cast<float>(o.y), static_cast<float>(o.z)};
                scene.placeCamera(core::Vec3{c[0], c[1], c[2]} - origin, core::Vec3{c[3], c[4], c[5]} - origin);
            }
#endif
            {
                CR_PROFILE_SCOPE("Render (CPU)");
                const auto t = std::chrono::steady_clock::now();
                renderer.setFrameRateCap(vr ? 0.0f : static_cast<float>(graphics_host.fpsLimit()));
                renderer.drawFrame(scene);
                render_ms = ms_since(t);
#if defined(__ANDROID__)
                addRenderTimings(renderer.takeFrameTimings());
#endif
            }
            if (vr) renderer.xr().endFrame();
            // Con la ventana del juego oculta (la de arranque delante) nada
            // limita los frames: sin esto el bucle daba vueltas sin parar
            // mientras carga, quitandole un nucleo a los hilos de la carga.
            if (use_splash && !startup_revealed) std::this_thread::sleep_until(frame_start + std::chrono::milliseconds(15));
            run_seconds += clock_dt;
            if (perf_log && running) {
                const float total_ms = ms_since(frame_start);
                if (total_ms > g_slow_frame_ms.get() && run_seconds - last_slow_log > 1.0) {
                    last_slow_log = run_seconds;
                    const terrain::TerrainStreamStats& ts = terrain_streamer.stats();
                    const ecs::RenderSync::TerrainGpuStats& gs = sync.terrainGpuStats();
                    const jobs::JobStats js = jobs::stats();
                    char line[512];
                    std::snprintf(line, sizeof(line),
                                  "[Rendimiento] Frame lento de %.0f ms: fisica %.1f, streaming %.1f ms (World "
                                  "Partition + teselas; %d leyendo, %d preparando GPU, %d adoptadas %.1f ms, %.1f MB "
                                  "subidos; jobs en cola %d), sync %.1f, render %.1f",
                                  static_cast<double>(total_ms), static_cast<double>(physics_ms),
                                  static_cast<double>(streaming_ms) + gs.main_ms, ts.tiles_loading, gs.preparing,
                                  gs.adopted, gs.main_ms, static_cast<double>(gs.bytes) / (1024.0 * 1024.0), js.queued,
                                  static_cast<double>(sync_ms), static_cast<double>(render_ms));
                    std::cout << line << std::endl;
                }
            }
            input.newFrame();

            // Cada 5 s una linea de rendimiento en el log (se vuelca ya: si el
            // juego se cierra mal, queda escrita). Sirve para ver en que se va
            // el frame en el PC de un jugador.
            const double fence_total = renderer.fenceWaitTotalMs();
            const double gpu_total = renderer.gpuTotalMs();
            if (loaded && !scene_loading()) {
                perf_seconds += clock_dt;
                ++perf_frames;
                perf_cpu_ms += std::max(static_cast<double>(clock_dt) * 1000.0 - (fence_total - last_fence_total), 0.0);
                perf_wait_ms += fence_total - last_fence_total;
                perf_gpu_ms += gpu_total - last_gpu_total;
            }
            last_fence_total = fence_total;
            last_gpu_total = gpu_total;
            if (loaded && !scene_loading()) {
                if (perf_seconds >= 5.0f) {
                    const gfx::FrameBudget& budget = renderer.frameBudget();
                    const vk::Extent2D internal = renderer.renderExtent();
                    const vk::Extent2D output = renderer.sceneExtent();
                    {
                        // Entidades que no paran de crecer (un script que crea y
                        // no borra): si suben 50 o mas en estos 5 s, los nombres
                        // que mas se repiten. Sirve para encontrar la fuga.
                        static std::size_t last_entities = 0;
                        const auto& names = world.registry().view<ecs::NameComponent>();
                        const std::size_t total = names.size();
                        if (last_entities > 0 && total >= last_entities + 50) {
                            std::unordered_map<std::string, int> count;
                            for (const entt::entity h : names) ++count[world.registry().get<ecs::NameComponent>(h).name];
                            std::vector<std::pair<std::string, int>> top(count.begin(), count.end());
                            std::sort(top.begin(), top.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
                            std::cout << "[Entidades] " << total << " (+" << (total - last_entities) << " en 5 s); las que mas:";
                            for (std::size_t i = 0; i < top.size() && i < 10; ++i) std::cout << " " << top[i].first << " x" << top[i].second;
                            std::cout << "\n";
                        }
                        last_entities = total;
                    }
                    // Mundo de bloques: lo que dibujo el G-buffer (aparte: la
                    // linea de [Rendimiento] la leen el editor y el MCP).
                    if (const gfx::VoxelStats vs = renderer.voxelStats(); vs.sections > 0) {
                        std::cout << "[Voxeles] " << vs.visible << " de " << vs.sections << " secciones visibles, "
                                  << vs.drawn_quads << " quads dibujados (lejanos " << vs.drawn_far_quads << ") en "
                                  << vs.draw_calls << " llamadas; en memoria " << (vs.quads - vs.far_quads) << " quads (sin los lejanos) por " << vs.block_faces << " caras de bloque"
                                  << "; teselados " << vs.tessellated_quads << "\n";  // TESELADO
                    }
                    // Geometria virtualizada (aparte, por lo mismo).
                    if (const gfx::VulkanRenderer::VirtualGeometryStats vg = renderer.virtualGeometryStats(); vg.meshes > 0) {
                        std::cout << "[Geometria virtual] " << vg.view.triangles << " triangulos dibujados de "
                                  << vg.view.source_triangles << " (" << vg.view.instances << " objetos, " << vg.view.clusters
                                  << " clusteres, " << vg.view.clusters_occluded << " tapados); " << vg.meshes << " mallas, "
                                  << (vg.mesh_bytes >> 20) << " MB";
                        if (vg.pending > 0) std::cout << "; preparando " << vg.pending;
                        std::cout << "\n";
                    }
                    std::cout << "[Rendimiento] " << static_cast<int>(std::lround(perf_frames / perf_seconds))
                              << " FPS | GPU " << renderer.gpuProfiler().totalMilliseconds() << " ms (media "
                              << budget.smoothedGpuMs() << ", objetivo " << budget.targetMilliseconds() << ") | "
                              << internal.width << "x" << internal.height << " -> " << output.width << "x"
                              << output.height << " | " << scene.actors().size() << " actores, "
                              << renderer.lodActors() << " con LOD, " << renderer.culledSmallActors()
                              << " diminutos, " << renderer.culledFarActors() << " lejos"  // NOCHE-PERF
                              << " | sombras " << renderer.shadowResolution() << " (" << renderer.shadowDrawCalls()
                              << " llamadas)";

                    std::uint64_t vram_used = 0;
                    std::uint64_t vram_budget = 0;
                    if (renderer.device().videoMemory(vram_used, vram_budget)) {
                        std::cout << " | VRAM " << (vram_used >> 20) << " / " << (vram_budget >> 20) << " MB";
                    }
                    std::cout << " | pases:";
                    for (const gfx::GpuTiming& t : renderer.gpuProfiler().timings()) {
                        if (t.milliseconds >= 0.3f) std::cout << " " << t.name << " " << t.milliseconds;
                    }
                    if (budget.enabled()) {
                        std::cout << " | palancas:";
                        for (std::size_t i = 0; i < gfx::kLeverCount; ++i) {
                            std::cout << " " << static_cast<int>(budget.level(static_cast<gfx::Lever>(i)));
                        }
                    }
                    const prof::FrameSummary fs = prof::summary(300);
                    std::cout << " | frame p50 " << fs.p50_ms << " / p95 " << fs.p95_ms << " / p99 " << fs.p99_ms
                              << " ms, tirones " << fs.hitches;
                    // Lo nuevo, al final (lo de antes no se mueve: lo leen el
                    // editor, el MCP y las personas): la gama del PC, el
                    // escalador que se usa de verdad, la CPU del hilo principal
                    // por frame (sin la espera a la GPU, que va aparte: la zona
                    // "Render (CPU)" la lleva dentro), la GPU de todas las
                    // vistas por frame ("GPU" es la de una vista) y las zonas de
                    // CPU con mas tiempo propio.
                    const double frames = static_cast<double>(std::max(perf_frames, 1));
                    std::cout << " | gama " << gfx::tierName(renderer.hardwareProfile().tier) << " | escalador "
                              << upscalerName(renderer.activeUpscaler()) << " | CPU (hilo principal) "
                              << perf_cpu_ms / frames << " ms, espera a la GPU " << perf_wait_ms / frames
                              << " ms | GPU del frame " << perf_gpu_ms / frames << " ms";
                    if (renderer.renderTextureDraws() > 0) {
                        std::cout << " | Render Textures " << renderer.renderTextureDraws() << "/s";
                    }
                    std::cout << " | zonas:";
                    for (const prof::ZoneCost& z : prof::topZones(300, 8)) std::cout << " " << z.name << " " << z.self_ms;
                    // SALIDA (al final: lo de antes no se mueve): latencia media
                    // de la entrada a la pantalla (~ = estimada por las fences),
                    // con que se baja y la salida (SDR / HDR10 / scRGB).
                    {
                        const gfx::VulkanRenderer::OutputStatus out = renderer.outputStatus();
                        std::cout << " | latencia " << (out.latency_measured ? "" : "~") << out.latency_ms << " ms ("
                                  << gfx::lowLatencyModeName(out.low_latency) << ", "
                                  << gfx::latencyBackendName(out.backend) << ") | salida "
                                  << gfx::outputEncodingName(out.encoding) << (out.hdr_fell_back ? " (HDR no disponible)" : "");
                    }
                    {
                        // RAM (al final: lo de antes no se mueve): los modelos que
                        // guarda el AssetManager y el proceso entero.
                        // "RAM modelos": los del AssetManager y las mallas de la escena.
                        const assets::AssetRamStats ram = memory::lastAssetRamStats();
                        std::cout << " | RAM modelos " << ((ram.bytes + ram.scene_bytes) >> 20) << " MB (" << ram.models
                                  << " modelos, " << ram.evicted << " soltados, presupuesto "
                                  << (ram.budget > 0 ? std::to_string(ram.budget >> 20) + " MB" : std::string("sin limite"))
                                  << ", escena " << (ram.scene_bytes >> 20) << " MB) | RAM proceso "
                                  << (memory::lastProcessResidentBytes() >> 20) << " MB";
                    }
                    {
                        // RM2-SALIDA (al final: lo de antes no se mueve): con
                        // NVIDIA Reflex, la latencia del PC y por donde se va
                        // (sin Reflex la linea es la de antes).
                        const gfx::LatencyBreakdown b = renderer.outputStatus().breakdown;
                        if (b.samples > 0) {
                            std::cout << " | latencia del PC " << b.pc_latency_ms << " ms (simulacion " << b.simulation_ms
                                      << ", envio " << b.render_submit_ms << ", presentacion " << b.present_ms
                                      << ", driver " << b.driver_ms << ", cola del SO " << b.os_queue_ms << ", GPU "
                                      << b.gpu_ms << ")";
                        }
                    }
                    // Los personajes animados que ven los rayos (al final).
                    if (const auto rt = renderer.rayTracedCharacters(); rt.characters > 0) {
                        std::cout << " | personajes en los rayos " << rt.characters << " (" << rt.refreshed
                                  << " al dia en este frame, " << rt.triangles / 1000 << " mil triangulos)";
                    }
                    std::cout << std::endl;
#if defined(__ANDROID__)
                    printRenderTimings(frames);
#endif
                    perf_seconds = 0.0f;
                    perf_frames = 0;
                    perf_cpu_ms = 0.0;
                    perf_wait_ms = 0.0;
                    perf_gpu_ms = 0.0;
                }
            }
            prof::endFrame();
#if !defined(__ANDROID__)
            // --profile: los ultimos frames a un .crtrace a los N s de juego (una vez).
            if (!g_dev_cli.profile.empty() && startup_revealed) {
                profile_seconds += clock_dt;
                if (profile_seconds >= g_dev_cli.profile_at) {
                    const std::filesystem::path file = std::exchange(g_dev_cli.profile, std::filesystem::path());
                    std::string error;
                    if (prof::saveTrace(file, g_dev_cli.profile_frames, &error)) {
                        std::cout << "[Insights] Captura de " << g_dev_cli.profile_frames << " frames: " << file.string()
                                  << std::endl;
                    } else {
                        std::cout << "[Insights] No se pudo guardar la captura: " << error << std::endl;
                    }
                }
            }
            // Pruebas sin el editor: ajustes, foto de la pantalla, tiempos y cierre.
            if (game_started) {
                test_seconds += dt;
                if (test_seconds >= test_graphics_next) {
                    apply_test_graphics(test_graphics_next == 0.0);
                    for (const auto& c : tour_components) apply_tour_component(c, false);
                    test_graphics_next = test_seconds + 1.0;
                }
                if (fly_seconds > 0.0) {
                    const double t = (test_seconds - fly_start) / fly_seconds;
                    place_test_camera(t);
                    if (t >= 1.0) fly_seconds = 0.0;
                }
                if (burst_done < burst_total) {
                    char number[16];
                    std::snprintf(number, sizeof(number), "_%03d.png", burst_done);
                    const std::string file = burst_name + number;
                    asset::ImageRgba8 image;
                    if (!renderer.readSceneImage(image) || image.pixels.empty() ||
                        !asset::saveImagePng(std::filesystem::path(std::u8string(file.begin(), file.end())), image)) {
                        std::cout << "[Pruebas] No se pudo guardar " << file << std::endl;
                    }
                    place_test_camera(static_cast<double>(++burst_done) / burst_total);
                }
                while (tour_next < tour_lines.size() && test_seconds >= tour_wait_until && tour_timing_name.empty() && tour_drawn_name.empty() &&
                       burst_done >= burst_total) {
                    const std::string& line = tour_lines[tour_next++];
                    const std::size_t space = line.find(' ');
                    const std::string order = line.substr(0, space);
                    const std::string rest = space == std::string::npos ? std::string() : line.substr(space + 1);
                    if (order == "wait") {
                        tour_wait_until = test_seconds + std::atof(rest.c_str());
                    } else if (order == "graphics") {
                        const std::string key = rest.substr(0, rest.find('=') + 1);
                        std::erase_if(g_dev_cli.graphics, [&](const std::string& g) { return g.starts_with(key); });
                        g_dev_cli.graphics.push_back(rest);
                        apply_test_graphics(false);
                    } else if (order == "cvar") {
                        const std::size_t eq = rest.find('=');
                        std::string error;
                        if (eq == std::string::npos || !cvar::Registry::instance().set(rest.substr(0, eq), rest.substr(eq + 1), &error)) {
                            std::cout << "[Pruebas] cvar " << rest << ": " << error << std::endl;
                        }
                    } else if (order == "component") {
                        const std::size_t a = rest.find('|');
                        const std::size_t b = a == std::string::npos ? a : rest.find('|', a + 1);
                        if (b != std::string::npos) {
                            tour_components.push_back({rest.substr(0, a), rest.substr(a + 1, b - a - 1), rest.substr(b + 1)});
                            apply_tour_component(tour_components.back(), true);
                        }
                    } else if (order == "time") {
                        gametime::setScale(static_cast<float>(std::atof(rest.c_str())));
                    } else if (order == "camera") {
                        float* c = g_dev_cli.camera;
                        g_dev_cli.has_camera =
                            std::sscanf(rest.c_str(), "%f,%f,%f,%f,%f,%f", c, c + 1, c + 2, c + 3, c + 4, c + 5) == 6;
                    } else if (order == "fly" || order == "burst") {
                        std::copy(std::begin(g_dev_cli.camera), std::end(g_dev_cli.camera), std::begin(fly_from));
                        float amount = 0.0f;
                        int read = 0;
                        if (g_dev_cli.has_camera &&
                            std::sscanf(rest.c_str(), "%f,%f,%f,%f,%f,%f %f %n", fly_to, fly_to + 1, fly_to + 2, fly_to + 3,
                                        fly_to + 4, fly_to + 5, &amount, &read) == 7 && amount > 0.0f) {
                            if (order == "fly") {
                                fly_start = test_seconds;
                                fly_seconds = amount;
                            } else {
                                burst_name = rest.substr(static_cast<std::size_t>(read));
                                burst_total = static_cast<int>(amount);
                                burst_done = 0;
                                fly_seconds = 0.0;
                                break;  // la primera imagen, la del proximo frame
                            }
                        } else {
                            std::cout << "[Pruebas] " << line << ": falta la camara, el destino o cuanto dura" << std::endl;
                        }
                    } else if (order == "screen") {
                        g_dev_cli.screens.emplace_back(std::filesystem::path(std::u8string(rest.begin(), rest.end())), 0.0f);
                    } else if (order == "drawn") {
                        // Que modelos dibuja la vista (tras el frustum y la oclusion): drawn <nombre>
                        tour_drawn_name = rest.empty() ? std::string("-") : rest;
                        renderer.requestDrawnReport();
                    } else if (order == "timings") {
                        const std::size_t count_at = rest.find(' ');
                        tour_timing_name = rest.empty() ? std::string("-") : rest.substr(0, count_at);
                        test_timing_wanted =
                            count_at == std::string::npos ? 120 : std::max(std::atoi(rest.c_str() + count_at + 1), 1);
                        g_dev_cli.timings_at = 0.0f;
                        test_timing_frames = 0;
                        test_timing_total = 0.0;
                        test_timing_total_peak = 0.0;
                        test_timing_peak.clear();
                        test_timing_ms.clear();
                        test_timing_order.clear();
                    } else if (order == "quit") {
                        g_dev_cli.quit_at = 0.0f;
                    }
                }
                for (auto it = g_dev_cli.screens.begin(); it != g_dev_cli.screens.end();) {
                    if (test_seconds < it->second) {
                        ++it;
                        continue;
                    }
                    asset::ImageRgba8 image;
                    const bool ok = renderer.readSceneImage(image) && !image.pixels.empty() &&
                                    asset::saveImagePng(it->first, image);
                    std::cout << "[Pruebas] Pantalla" << (ok ? ": " : " (no se pudo): ") << it->first.string() << " a los "
                              << test_seconds << " s, trazado: " << renderer.pathTracingRealtimeStatus() << ", escalador: "
                              << renderer.upscalerStatus() << std::endl;
                    it = g_dev_cli.screens.erase(it);
                }
                if (!tour_drawn_name.empty()) {
                    std::vector<gfx::VulkanRenderer::DrawnModel> drawn;
                    if (renderer.drawnReport(drawn)) {
                        std::uint64_t triangles = 0;
                        std::uint32_t objects = 0;
                        for (const auto& d : drawn) {
                            triangles += d.triangles;
                            objects += d.objects;
                        }
                        std::cout << "[Pruebas] == dibujado: " << tour_drawn_name << ": " << triangles << " triangulos, " << objects
                                  << " objetos, " << drawn.size() << " modelos, " << renderer.shownBatches() << " lotes a la vista de "
                                  << renderer.batchCount() << std::endl;
                        for (const auto& d : drawn) {
                            const std::string name = d.model < scene.models().size() ? scene.models()[d.model]->name : std::string("?");
                            std::cout << "[Pruebas]   @ " << d.triangles << " | " << d.objects << " obj | " << d.clusters << " cl | LOD "
                                      << d.lod << "/" << d.lods << (d.mesh ? " | mesh" : " | vert") << " | " << d.nearest << "-"
                                      << d.farthest << " m | r " << d.radius << " | " << name << " | " << d.allowed << " px:";
                            for (const auto& [triangles_of, pixels_off] : d.levels) std::cout << " " << triangles_of << "/" << pixels_off;
                            std::cout << std::endl;
                        }
                        tour_drawn_name.clear();
                    }
                }
                if (g_dev_cli.timings_at >= 0.0f && test_seconds >= g_dev_cli.timings_at && test_timing_frames < test_timing_wanted) {
                    for (const gfx::GpuTiming& t : renderer.gpuProfiler().lastTimings()) {
                        if (!test_timing_ms.contains(t.name)) test_timing_order.push_back(t.name);
                        test_timing_ms[t.name] += t.milliseconds;
                        test_timing_peak[t.name] = std::max(test_timing_peak[t.name], static_cast<double>(t.milliseconds));
                    }
                    const double frame_ms = renderer.gpuProfiler().lastTotalMilliseconds();
                    test_timing_total += frame_ms;
                    test_timing_total_peak = std::max(test_timing_total_peak, frame_ms);
                    if (++test_timing_frames == test_timing_wanted) {
                        if (!tour_timing_name.empty()) std::cout << "[Pruebas] == " << tour_timing_name << std::endl;
                        tour_timing_name.clear();
                        std::cout << "[Pruebas] GPU " << test_timing_total / test_timing_wanted << " ms (maximo "
                                  << test_timing_total_peak << "), interna " << renderer.renderExtent().width << "x"
                                  << renderer.renderExtent().height << std::endl;
                        for (const std::string& name : test_timing_order) {
                            const double ms = test_timing_ms[name] / test_timing_wanted;
                            if (ms >= 0.02 || test_timing_peak[name] >= 0.3) {
                                std::cout << "[Pruebas]   " << name << ": " << ms << " ms (maximo " << test_timing_peak[name]
                                          << ")" << std::endl;
                            }
                        }
                        // (con render.GpuDetail, y render.ParallelRecording apagado: las consultas no cruzan hilos)
                        for (const gfx::GpuCount& c : renderer.gpuProfiler().lastCounts()) {
                            std::cout << "[Pruebas]   # " << c.name << ": " << c.triangles << " triangulos, " << c.drawn
                                      << " en pantalla, " << c.pixels << " pixeles" << std::endl;
                        }
                    }
                }
                if (g_dev_cli.quit_at >= 0.0f && test_seconds >= g_dev_cli.quit_at) quit = true;
            }
            // --shot: la camara del juego a un PNG a los N s de juego (una vez),
            // para comparar la imagen de dos ejecutables o de dos juegos de CVars
            // (PrintWindow no ve la swapchain en un escritorio oculto). Cuenta
            // desde que empieza el juego (aun tapado) y con dt, con el recorte
            // de 100 ms del juego: con FPS distintos, el mismo momento del juego.
            if (!g_dev_cli.shot.empty() && game_started) {
                shot_seconds += dt;
                if (shot_seconds >= g_dev_cli.shot_at) {
                    const std::filesystem::path file = std::exchange(g_dev_cli.shot, std::filesystem::path());
                    const std::int32_t id = renderer.createRenderTexture(static_cast<std::uint32_t>(window.width()),
                                                                         static_cast<std::uint32_t>(window.height()));
                    asset::ImageRgba8 image;
                    const bool drawn = id >= 0 && renderer.renderToTexture(scene, scene.camera(), id) &&
                                       renderer.readRenderTexture(id, image);
                    if (id >= 0) renderer.destroyRenderTexture(id);
                    if (drawn && !image.pixels.empty() && asset::saveImagePng(file, image)) {
                        std::cout << "[Insights] Imagen de la camara: " << file.string() << std::endl;
                    } else {
                        std::cout << "[Insights] No se pudo guardar la imagen de la camara: " << file.string() << std::endl;
                    }
                }
            }
#endif
            // Tope de FPS (Graphics "fps_limit"): espera fuera del frame medido
            // (el Profiler y la CPU del frame no la cuentan; los FPS del log si).
            // Sin tope o en VR (manda el casco), nada. Con Reflex o Anti-Lag 2
            // lo aplica el driver antes de leer la entrada (RM2-SALIDA).
            if (!vr && !renderer.frameRateCapByDriver()) frame_limiter.wait(graphics_host.fpsLimit());
        }
        // Cierre: cada paso queda en el log con lo que tardo y, si algo se
        // atasca, un vigilante cierra el proceso (un juego siempre debe cerrarse).
        std::cout << "[Juego] Cerrando..." << std::endl;
        std::thread([] {
            std::this_thread::sleep_for(std::chrono::seconds(8));
            std::cout << "[Juego] El cierre tardo mas de 8 s: se termina el proceso" << std::endl;
            std::cerr.flush();
#ifdef _WIN32
            // Con --run-tests, su codigo (un cierre colgado no tapa un fallo).
            const int code = g_test_exit.load();
            TerminateProcess(GetCurrentProcess(), static_cast<UINT>(code >= 0 ? code : g_test_cli.enabled ? 3 : 0));
#elif !defined(__ANDROID__)
            const int code = g_test_exit.load();
            std::_Exit(code >= 0 ? code : g_test_cli.enabled ? 3 : 0);
#else
            std::_Exit(0);
#endif
        }).detach();
        const auto paso = [](const char* nombre, auto&& fn) {
            if (std::getenv("CRAMION_TRACE_SHUTDOWN") != nullptr) std::cout << "[Juego] Cierre: " << nombre << "..." << std::endl;
            const auto t0 = std::chrono::steady_clock::now();
            fn();
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            if (ms > 50.0) std::cout << "[Juego] Cierre: " << nombre << " " << static_cast<int>(ms) << " ms" << std::endl;
        };
        // Cerrado a media carga: lo que leen los hilos del AssetManager se
        // tira al destruirlo. La ventana de arranque, fuera ya.
        paso("ventana de arranque", [&] { splash.close(); });
        paso("scripts", [&] { scripts.stop(); });
        paso("C++", [&] { cpp_scripts.stop(); });
        paso("datapacks", [&] { scripts.unmountDataPacks(); });  // lo montado con DataPack.load sale de los assets del juego
        paso("mods", [&] {
            mods.unmountAll(project->assetsFolder(), mods_journal);
            project::setActiveMods(nullptr);
        });
        paso("red", [&] { scripts.shutdownNetwork(); });  // avisa a los demas jugadores
        paso("websocket", [&] { cramion::net::shutdownWebSockets(500); });  // cierre limpio (1001) sin colgarse
        paso("video", [&] { video.stop(); });  // antes que el audio (voces de stream)
        paso("audio", [&] { audio.stop(); });
        paso("fisica", [&] { physics.stop(); });
        paso("voxeles", [&] { voxels.stop(); });  // guarda el mundo con nombre
        paso("GPU", [&] { renderer.waitIdle(); });
        paso("salida de video", [&] {  // sus texturas, antes de cerrar el render
            video.setHost(video::VideoSystem::Host{});
            video_output.reset();
            editor::setUiRenderTextureResolver({});  // apunta a sync y renderer
        });
        paso("escena", [&] { sync.reset(scene); });
        paso("interfaz", [&] { imgui.shutdown(); });
        paso("render", [&] { renderer.shutdown(); });
        std::cout << "[Juego] Cerrado" << std::endl;
    } catch (const std::exception& e) {
        std::string message = e.what();
        std::cerr << "[Juego] Error: " << message << "\n";
        // Sin memoria de video: se explica en vez del codigo de Vulkan.
        if (message.find("OutOfDeviceMemory") != std::string::npos || message.find("OutOfHostMemory") != std::string::npos) {
            message = inSystemLanguage(
                          "La tarjeta grafica se quedo sin memoria de video al cargar la escena.\n\n"
                          "Cierra otros programas que usen la tarjeta grafica y baja la resolucion y la calidad de las "
                          "texturas en las opciones del juego.\n\n"
                          "Si el juego es tuyo: la escena tiene demasiados modelos o texturas para esta GPU. Prueba a "
                          "bajar la resolucion de las texturas, usar menos modelos de alta resolucion (escaneos) o "
                          "partir la escena.\n\nDetalle: ",
                          "The graphics card ran out of video memory while loading the scene.\n\n"
                          "Close other programs that use the graphics card, and lower the resolution and the texture "
                          "quality in the game options.\n\nDetails: ") +
                      std::string(e.what());
        }
        if (message.find("ninguna GPU compatible con Vulkan") != std::string::npos) {
            message = inSystemLanguage(
                "No se encontro ninguna tarjeta grafica compatible con Vulkan.\n\nActualiza el driver de la tarjeta grafica.",
                "No graphics card compatible with Vulkan was found.\n\nUpdate the driver of your graphics card.");
        }
        // CIERRE-SEGURO: la GPU dejo de responder (o se tomo como perdida tras el tope
        // CRAMION_GPU_TIMEOUT_MS): se explica y se dice donde esta el informe.
        if (message.find("DeviceLost") != std::string::npos || message.find("dispositivo perdido") != std::string::npos ||
            message.find("CRAMION_GPU_TIMEOUT_MS") != std::string::npos) {
            const gfx::VulkanDevice::DeviceLostReport report = gfx::VulkanDevice::deviceLostReport();
            message = inSystemLanguage(
                          "La tarjeta grafica dejo de responder y el juego se tuvo que cerrar.\n\n"
                          "Tu progreso guardado se conserva. Prueba a actualizar el driver de la GPU y, si usas OBS u "
                          "otra superposicion (overlay), a cerrarla.\n\nDetalle: ",
                          "The graphics card stopped responding and the game had to close.\n\n"
                          "Your saved progress is safe. Try updating the graphics driver and, if you use OBS or "
                          "another overlay, closing it.\n\nDetails: ") +
                      std::string(e.what());
            if (!report.file.empty()) message += inSystemLanguage("\nInforme: ", "\nReport: ") + report.file.string();
#if defined(_WIN32)
            // GPU-CUELGUE: aviso con "volver a abrir" y fin sin destructores estaticos (con la GPU
            // colgada tambien podian atascarse).
            if (avisoGpuPerdida(e.what())) {
                std::cout.flush();
                std::cerr.flush();
                TerminateProcess(GetCurrentProcess(), 1);
            }
            return EXIT_FAILURE;
#endif
        }
        showError(message);
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}

#if !defined(__ANDROID__)
// <Juego>.exe [--run-tests [--junit resultados.xml]] (Linux: <Juego>)
// --run-tests: ejecuta las pruebas automaticas (CRAMION_TEST) en el juego
// exportado, tal cual se publica (.crpack, scripts ya compilados, shaders del
// paquete), y cierra. Codigo de salida: 0 todas bien, 1 alguna fallo, 2 no hay
// pruebas, 3 el juego no llego a ejecutarlas. El juego es de ventana: desde
// cmd, `start /wait <Juego>.exe --run-tests` para esperar y leer %ERRORLEVEL%.
int main(int argc, char** argv) {
#if defined(_WIN32)
    // Las opciones del editor (DevCli) en UTF-8: argv llega en la pagina de
    // codigos del sistema (una carpeta con acentos o enes se romperia).
    {
        std::vector<std::string> args;
        int count = 0;
        if (LPWSTR* wide = CommandLineToArgvW(GetCommandLineW(), &count)) {
            for (int i = 0; i < count; ++i) {
                const int n = WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, nullptr, 0, nullptr, nullptr);
                std::string text(static_cast<std::size_t>(std::max(n - 1, 0)), '\0');
                if (n > 1) WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, text.data(), n, nullptr, nullptr);
                args.push_back(std::move(text));
            }
            LocalFree(wide);
        }
        parseDevCli(args);
    }
#else
    parseDevCli(std::vector<std::string>(argv, argv + argc));
#endif
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--run-tests") {
            g_test_cli.enabled = true;
        } else if (arg == "--junit" && i + 1 < argc) {
            std::error_code e;
            const std::filesystem::path junit(argv[++i]);
            const std::filesystem::path absolute = std::filesystem::absolute(junit, e);
            g_test_cli.junit = e ? junit : absolute;
        }
    }
    const int code = runPlayer();
    if (!g_test_cli.enabled) return code;
    const int tests = g_test_exit.load();
    return tests >= 0 ? tests : 3;  // cerrado o fallo antes de terminar las pruebas
}
#else
// NativeActivity: la glue llama aqui en su propio hilo.
void android_main(android_app* app) {
    using namespace cramion;
    dm::Window::setApp(app);
    android::setAssetManager(app->activity->assetManager);
    net::setJavaVM(app->activity->vm);
    const std::filesystem::path data = app->activity->internalDataPath != nullptr ? app->activity->internalDataPath : "/data/local/tmp";
    android::setDataRoot(data);
    if (app->activity->externalDataPath != nullptr) {
        g_android_cvars_file = std::filesystem::path(app->activity->externalDataPath) / "CVars.json";
    }
    // temp_directory_path() (caches de modelos) dentro de la app.
    std::error_code e;
    std::filesystem::create_directories(data / "tmp", e);
    setenv("TMPDIR", (data / "tmp").c_str(), 1);
    runPlayer();
    std::cout << std::endl;
    // El proceso puede seguir vivo con la actividad cerrada: sin esto la
    // proxima vez arrancaria con el estado estatico de esta. _exit y no exit:
    // los destructores estaticos con hilos del driver aun vivos (Mali)
    // abortaban el proceso al salir.
    std::fflush(nullptr);
    _exit(0);
}
#endif
