// Scripts de C++ aislados en CramionScriptHost.exe (ver CppScripts.h).
//
// Este lado: compila la DLL, la describe, arranca el proceso dentro de un Job
// Object (tope de memoria, muere con el motor), le manda los eventos de cada
// script y contesta sus llamadas al motor (RPC) mientras espera. Cada espera
// tiene un tiempo maximo: si se pasa (bucle infinito) o el proceso muere, se
// desactiva el script culpable y el proceso se arranca de nuevo.

#include "CramionCore/scripting/CppScripts.h"

#include "CramionCore/cvar/CVar.h"
#include "CramionCore/ecs/SceneSerializer.h"
#include "CramionCore/physics/PhysicsSystem.h"
#include "CramionCore/scripting/CppBuild.h"
#include "CramionCore/scripting/CppScriptIpc.h"
#include "CramionCore/scripting/GameTime.h"
#include "CramionCore/scripting/NativeApi.h"
#include "CramionCore/scripting/ScriptOrder.h"

#include <CramionDM/Input.h>
#include <CramionDM/KeyCode.h>
#include <cramion/CppProtocol.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <mutex>
#include <regex>
#include <sstream>
#include <thread>
#include <unordered_map>
#include <tuple>
#include <unordered_set>
#include <utility>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#else
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#include <cerrno>
#include <csignal>
#include <dlfcn.h>
extern char** environ;
#endif

namespace cramion::scripting {

namespace proto = cramion::cppproto;
namespace ipc = cramion::cppipc;
using core::Vec3;
using json = nlohmann::json;

namespace {

cvar::CVar<int> g_timeout_ms("script.cpp.TimeoutMs", 2000,
                             "Tiempo maximo de una llamada a un script de C++ (ms). Mas = bucle infinito: se corta",
                             cvar::Saved, 20, 600000);
cvar::CVar<int> g_memory_mb("script.cpp.MemoryLimitMB", 1024,
                            "Memoria maxima del proceso de los scripts de C++ (MB). Al pasarse, las reservas fallan",
                            cvar::Saved, 32, 65536);
cvar::CVar<bool> g_optimize("script.cpp.Optimize", true,
                             "Compilar optimizados los scripts de C++ del editor (con el nivel de script.cpp.EditorOptimization; "
                             "false: -O0). Exportar siempre compila con -O2",
                             cvar::Saved);
cvar::CVar<std::string> g_compiler("script.cpp.Compiler", "",
                                   "Ruta de clang++.exe o cl.exe (vacio = el incluido con el motor, o clang/Visual Studio del sistema)",
                                   cvar::Saved);
cvar::CVar<bool> g_enabled("script.cpp.Enabled", true, "Ejecutar los scripts de C++ en Play", cvar::Saved);
cvar::CVar<bool> g_hot_keep_state("script.cpp.HotReloadKeepState", true,
                                   "Recarga en caliente (guardar un .cpp en Play): conservar propiedades y estado (onBeforeReload/"
                                   "onAfterReload) sin volver a llamar a awake/start",
                                   cvar::Saved);
cvar::CVar<bool> g_batch_calls("script.cpp.BatchCalls", true,
                                "Enviar los eventos de cada fase (fixedUpdate, colisiones, start/update/lateUpdate) de todos "
                                "los scripts en un solo mensaje al proceso (false: un mensaje por script y evento, para comparar)",
                                cvar::Saved);
// Perfil por clase: cada evento por separado y cronometrado; cada 5 s, al log
// ("[Scripts] ...") las clases que mas tiempo se llevan y las fases (solo pruebas:
// sin lotes cuesta algo mas).
cvar::CVar<bool> g_profile("script.cpp.Profile", false,
                           "Pruebas: medir el tiempo de cada clase de script (start/update/lateUpdate) y escribir las que mas "
                           "tardan en el log cada 5 s");
cvar::CVar<int> g_max_restarts("script.cpp.MaxRestarts", 20,
                               "Veces que se rearranca el proceso de scripts en una sesion de Play antes de rendirse",
                               cvar::Saved, 0, 1000);
cvar::CVar<bool> g_skip_empty("script.cpp.SkipEmptyEvents", true,
                              "No enviar los eventos que la clase no sobrescribe (update, fixedUpdate, colisiones...): "
                              "un update() vacio no cuesta un viaje (false: enviarlos todos, para comparar)",
                              cvar::Saved);
cvar::CVar<bool> g_in_process("script.cpp.InProcess", true,
                              "Juego exportado: cargar la DLL de los scripts en el propio juego, sin CramionScriptHost.exe "
                              "(sin cambios de contexto; un fallo de hardware de un script cierra el juego). El editor siempre "
                              "usa el proceso aparte",
                              cvar::Saved);

// Orden de ejecucion determinista (ScriptOrder.h): prioridad por clase y, a
// igual prioridad, el orden de creacion. Antes iban en el orden de una tabla
// hash (distinto en cada maquina y sesion): false vuelve a ese orden.
cvar::CVar<bool> g_stable_order("script.cpp.StableOrder", true,
                                "Ejecutar los scripts de C++ en un orden fijo: por prioridad de su clase (script.ExecutionOrder "
                                "o kExecutionOrder en la clase; menor = antes) y despues por orden de creacion. Igual en el "
                                "editor, el juego y el servidor (false: el orden de antes, sin garantias)",
                                cvar::Saved);
cvar::CVar<std::string> g_execution_order("script.ExecutionOrder", "",
                                          "Prioridad de cada clase de script de C++ (como Script Execution Order de Unity; "
                                          "menor = antes, 0 por defecto): \"Jugador=-100; Camara=50\". Pisa kExecutionOrder "
                                          "de la clase",
                                          cvar::Saved);

// Recarga rapida (3.1, CppBuild.h): un objeto por .cpp con cache, en paralelo,
// con la cabecera del SDK precompilada; el editor con menos optimizacion que
// el juego exportado (siempre -O2).
cvar::CVar<int> g_jobs("script.cpp.Jobs", 0,
                       "Procesos del compilador a la vez al compilar los scripts de C++ (0 = los nucleos menos uno, "
                       "sin pasar de uno por cada 1,5 GB de memoria)",
                       cvar::Saved, 0, 64);
cvar::CVar<bool> g_incremental("script.cpp.Incremental", true,
                               "Compilar cada .cpp en su propio proceso y reutilizar los que no cambiaron (false: todos en un "
                               "proceso y sin cache, como antes de la 3.1)",
                               cvar::Saved);
cvar::CVar<bool> g_pch("script.cpp.PrecompiledHeader", true,
                       "Precompilar cramion/Script.h una vez (con clang) para los .cpp que empiezan por ella",
                       cvar::Saved);
cvar::CVar<int> g_editor_optimization("script.cpp.EditorOptimization", 1,
                                      "Optimizacion de los scripts de C++ en el editor: 0 = -O0, 1 = -O1, 2 = -O2 (exportar "
                                      "siempre usa -O2). Con 1 y 2, la depuracion solo lleva las lineas (pilas y puntos de "
                                      "ruptura, sin variables: para verlas, script.cpp.Debug)",
                                      cvar::Saved, 0, 2);
cvar::CVar<bool> g_debug_mode("script.cpp.Debug", false,
                              "Modo Depurar: los scripts de C++ del editor con -O0 -g (variables y pasos exactos en el "
                              "depurador). Mientras haya un depurador conectado no hay tiempo maximo (script.cpp.TimeoutMs)",
                              cvar::Saved);
cvar::CVar<int> g_live_hz("script.cpp.LiveInspectorHz", 5,
                          "Veces por segundo que el Inspector lee en Play los Property<T> del script seleccionado (0 = no "
                          "los lee: ensena los del Inspector)",
                          cvar::Saved, 0, 30);

// El script del SDK que corre las pruebas (cramion/Test.h): sus pruebas con co_await
// son corrutinas cuyas tramas y codigo viven en la DLL del proceso de scripts.
constexpr const char* kTestRunnerClass = "CramionTests";

std::filesystem::path g_toolchain_override;

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// Un numero de linea de un mensaje (0 si no cabe o no es numero): std::stoi
// lanza con "99999999999" y tumbaria el motor.
int lineNumber(const std::string& text) {
    int v = 0;
    const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), v);
    return ec == std::errc() ? v : 0;
}

std::string utf8(const std::filesystem::path& p) {
    const std::u8string s = p.u8string();
    return std::string(s.begin(), s.end());
}

std::filesystem::path fromUtf8(const std::string& s) {
    return std::filesystem::path(std::u8string(s.begin(), s.end()));
}

std::string generic(const std::filesystem::path& p) {
    std::string s = utf8(p);
    std::replace(s.begin(), s.end(), '\\', '/');
    return s;
}

std::uint64_t idOf(entt::entity h) {
    return h == entt::null ? 0 : static_cast<std::uint64_t>(entt::to_integral(h)) + 1;
}
entt::entity entityOf(std::uint64_t id) {
    return id == 0 ? entt::null : static_cast<entt::entity>(static_cast<std::underlying_type_t<entt::entity>>(id - 1));
}

// Teclas por nombre ("W", "Space", "LeftShift", "Up"...), sin mayusculas.
dm::Key keyByName(const std::string& name) {
    static const std::unordered_map<std::string, dm::Key> table = [] {
        std::unordered_map<std::string, dm::Key> t;
        for (int i = 1; i < static_cast<int>(dm::Key::Count); ++i) {
            const auto k = static_cast<dm::Key>(i);
            const std::string n = lower(dm::keyName(k));
            if (n != "unknown" && !t.contains(n)) t[n] = k;
        }
        t["shift"] = dm::Key::LeftShift;
        t["ctrl"] = t["control"] = dm::Key::LeftControl;
        t["alt"] = dm::Key::LeftAlt;
        t["esc"] = dm::Key::Escape;
        t["return"] = dm::Key::Enter;
        return t;
    }();
    const auto it = table.find(lower(name));
    return it != table.end() ? it->second : static_cast<dm::Key>(0);
}

std::filesystem::path exeFolder() {
#if defined(_WIN32)
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    return std::filesystem::path(exe).parent_path();
#else
    std::error_code ec;
    const std::filesystem::path exe = std::filesystem::read_symlink("/proc/self/exe", ec);
    return ec ? std::filesystem::path{} : exe.parent_path();
#endif
}

#if defined(_WIN32)
constexpr const char* kHostName = "CramionScriptHost.exe";
constexpr const char* kLibraryExt = ".dll";
constexpr const char* kExeExt = ".exe";
#else
constexpr const char* kHostName = "CramionScriptHost";
constexpr const char* kLibraryExt = ".so";
constexpr const char* kExeExt = "";
#endif

std::filesystem::path toolchainRoot() {
    return !g_toolchain_override.empty() ? g_toolchain_override : exeFolder() / "toolchain";
}

#if defined(_WIN32)
std::wstring wide(const std::string& s) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring w(static_cast<std::size_t>(std::max(n, 1)), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), n);
    if (!w.empty() && w.back() == L'\0') w.pop_back();
    return w;
}

// Ejecuta un programa (oculto) y devuelve su salida y su codigo.
// 30 min: un proyecto grande (Horizonz, -O2 -g, ~45 archivos) tarda 7-9 min; con 5 min se mataba el compilador a
// medias (codigo 1 sin errores en el registro) aunque el codigo estuviera bien.
int runProcess(const std::wstring& command, std::string& output, DWORD timeout_ms = 1800000) {
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE read = nullptr, write = nullptr;
    if (!CreatePipe(&read, &write, &sa, 0)) return -1;
    SetHandleInformation(read, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = write;
    si.hStdError = write;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    PROCESS_INFORMATION pi{};
    std::wstring cmd = command;
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        CloseHandle(read);
        CloseHandle(write);
        output = "no se pudo ejecutar el compilador (error " + std::to_string(GetLastError()) + ")";
        return -1;
    }
    CloseHandle(write);
    std::thread reader([&] {
        char buffer[4096];
        DWORD n = 0;
        while (ReadFile(read, buffer, sizeof(buffer), &n, nullptr) && n > 0) output.append(buffer, n);
    });
    if (WaitForSingleObject(pi.hProcess, timeout_ms) == WAIT_TIMEOUT) TerminateProcess(pi.hProcess, 1);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    reader.join();
    CloseHandle(read);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return static_cast<int>(code);
}

std::filesystem::path searchPath(const wchar_t* exe) {
    wchar_t buffer[MAX_PATH];
    if (SearchPathW(nullptr, exe, nullptr, MAX_PATH, buffer, nullptr) > 0) return buffer;
    return {};
}

// vcvars64.bat de la ultima instalacion de Visual Studio con C++.
std::filesystem::path findVcVars() {
    const std::filesystem::path vswhere = "C:/Program Files (x86)/Microsoft Visual Studio/Installer/vswhere.exe";
    std::error_code ec;
    if (!std::filesystem::exists(vswhere, ec)) return {};
    std::string out;
    runProcess(L"\"" + vswhere.wstring() + L"\" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath",
               out, 20000);
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r' || out.back() == ' ')) out.pop_back();
    if (out.empty()) return {};
    const std::filesystem::path bat = fromUtf8(out) / "VC" / "Auxiliary" / "Build" / "vcvars64.bat";
    return std::filesystem::exists(bat, ec) ? bat : std::filesystem::path{};
}
#else
// Un descriptor por encima de 10 y que no pasa a otros programas: el hijo lo
// pone en su sitio (dup2) sin pisar otro.
int highFd(int fd) {
    if (fd < 0) return fd;
    const int moved = fcntl(fd, F_DUPFD_CLOEXEC, 10);
    ::close(fd);
    return moved;
}

// Ejecuta un programa (sin shell) y devuelve su salida (stdout + stderr) y su codigo.
int runProcess(const std::vector<std::string>& args, std::string& output, int timeout_ms = 1800000) {
#if defined(__ANDROID__) && __ANDROID_API__ < 28
    // En el movil no se compila nada (posix_spawn llega con Android 9): la
    // biblioteca de los scripts viene ya compilada en el APK.
    (void)timeout_ms;
    output = "no se pueden ejecutar programas en Android (" + (args.empty() ? std::string() : args[0]) + ")";
    return -1;
#else
    int pipe_fds[2] = {-1, -1};
    if (args.empty() || pipe(pipe_fds) != 0) return -1;
    const int read_end = highFd(pipe_fds[0]);
    const int write_end = highFd(pipe_fds[1]);
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_adddup2(&actions, write_end, 1);
    posix_spawn_file_actions_adddup2(&actions, write_end, 2);
    std::vector<std::string> copy = args;
    std::vector<char*> argv;
    for (std::string& a : copy) argv.push_back(a.data());
    argv.push_back(nullptr);
    pid_t pid = -1;
    const int rc = posix_spawnp(&pid, argv[0], &actions, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    ::close(write_end);
    if (rc != 0) {
        ::close(read_end);
        output = "no se pudo ejecutar " + args[0] + " (" + std::strerror(rc) + ")";
        return -1;
    }
    const auto start = std::chrono::steady_clock::now();
    char buffer[4096];
    while (true) {
        if (std::chrono::steady_clock::now() - start > std::chrono::milliseconds(timeout_ms)) {
            kill(pid, SIGKILL);
            break;
        }
        pollfd p{read_end, POLLIN, 0};
        if (poll(&p, 1, 100) == 0) continue;
        const ssize_t n = read(read_end, buffer, sizeof(buffer));
        if (n > 0) output.append(buffer, static_cast<std::size_t>(n));
        else if (n == 0 || errno != EINTR) break;
    }
    ::close(read_end);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    return WIFSIGNALED(status) ? 128 + WTERMSIG(status) : -1;
#endif
}

// Un programa en el PATH (vacio si no esta).
std::filesystem::path searchPath(const std::string& exe) {
    const char* path = std::getenv("PATH");
    std::string list = path != nullptr ? path : "/usr/local/bin:/usr/bin:/bin";
    std::size_t start = 0;
    while (start <= list.size()) {
        std::size_t end = list.find(':', start);
        if (end == std::string::npos) end = list.size();
        const std::string folder = list.substr(start, end - start);
        if (!folder.empty()) {
            const std::filesystem::path candidate = std::filesystem::path(folder) / exe;
            if (access(candidate.c_str(), X_OK) == 0) return candidate;
        }
        start = end + 1;
    }
    return {};
}

// Una herramienta de LLVM: en el PATH o en /usr/lib/llvm-N/bin (la version mas alta).
std::filesystem::path searchLlvmTool(const std::string& exe) {
    std::filesystem::path found = searchPath(exe);
    if (!found.empty()) return found;
    std::error_code ec;
    int best = -1;
    for (std::filesystem::directory_iterator it("/usr/lib", ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = utf8(it->path().filename());
        if (name.rfind("llvm-", 0) != 0) continue;
        const int version = std::atoi(name.c_str() + 5);
        const std::filesystem::path candidate = it->path() / "bin" / exe;
        if (version > best && access(candidate.c_str(), X_OK) == 0) {
            best = version;
            found = candidate;
        }
    }
    return found;
}
#endif

std::vector<std::filesystem::path> sourcesIn(const std::filesystem::path& root, bool headers) {
    std::vector<std::filesystem::path> out;
    // Carpetas con kCppBlockedMarker (codigo de un paquete sin permiso): su
    // codigo no se compila. La marca sale en la propia enumeracion, sin mirar
    // cada carpeta aparte: un proyecto sin paquetes bloqueados no paga nada
    // (esto se recorre cada 2 s en el editor).
    std::vector<std::filesystem::path> blocked;
    std::error_code ec;
    for (std::filesystem::recursive_directory_iterator it(root, std::filesystem::directory_options::skip_permission_denied, ec), end;
         !ec && it != end; it.increment(ec)) {
        const std::string name = utf8(it->path().filename());
        // La marca antes que las carpetas ocultas (su nombre empieza por
        // punto): archivo o carpeta, bloquea la carpeta que la contiene, lo
        // mismo que ve el Package Manager (packagecode::isBlocked). Solo los
        // nombres con punto delante se comparan (sin copias para los demas).
        if (!name.empty() && name[0] == '.' && lower(name) == kCppBlockedMarker) {
            blocked.push_back(it->path().parent_path());
            if (std::error_code marker_ec; it->is_directory(marker_ec)) it.disable_recursion_pending();
            continue;
        }
        if (it->is_directory(ec) && !name.empty() && name[0] == '.') {
            it.disable_recursion_pending();
            continue;
        }
        const std::string ext = lower(utf8(it->path().extension()));
        if (ext == ".cpp" || ext == ".cc" || ext == ".cxx" || (headers && (ext == ".h" || ext == ".hpp"))) out.push_back(it->path());
    }
    if (!blocked.empty()) {
        std::erase_if(out, [&](const std::filesystem::path& file) {
            for (const std::filesystem::path& folder : blocked) {
                if (std::mismatch(folder.begin(), folder.end(), file.begin(), file.end()).first == folder.end()) return true;
            }
            return false;
        });
    }
    std::sort(out.begin(), out.end());
    return out;
}

// La firma de la lista de .cpp y .h (cuantos y sus rutas dentro de Assets):
// borrar, anadir o renombrar uno la cambia aunque no cambie ninguna fecha.
// Relativa a Assets: mover el proyecto de carpeta no la cambia.
std::string fileListSignature(const std::vector<std::filesystem::path>& files, const std::filesystem::path& root) {
    std::uint64_t h = 1469598103934665603ull;  // FNV-1a
    for (const std::filesystem::path& p : files) {
        for (const char c : generic(p.lexically_relative(root))) h = (h ^ static_cast<unsigned char>(c)) * 1099511628211ull;
        h = (h ^ 0xffu) * 1099511628211ull;  // separador
    }
    char text[48];
    std::snprintf(text, sizeof(text), "%zu:%016llx", files.size(), static_cast<unsigned long long>(h));
    return text;
}

// Los errores de la salida del compilador (clang, g++ o MSVC) y del enlazador,
// con el archivo relativo a Assets (como los ensena la Consola y el Inspector).
void collectCompileErrors(const std::string& log, const std::filesystem::path& assets_root, std::vector<ScriptError>& errors) {
    static const std::regex clang_error(R"(^(.*?):(\d+):\d+: (?:fatal )?error: (.*)$)");
    static const std::regex msvc_error(R"(^(.*?)\((\d+)(?:,\d+)?\)\s*: (?:fatal )?error \w+: (.*)$)");
    std::istringstream lines(log);
    std::string line;
    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::smatch m;
        if (std::regex_match(line, m, clang_error) || std::regex_match(line, m, msvc_error)) {
            std::filesystem::path file = fromUtf8(m[1]);
            std::error_code rel;
            const std::filesystem::path relative = std::filesystem::relative(file, assets_root, rel);
            const bool inside = !rel && !relative.empty() && utf8(relative).rfind("..", 0) != 0;
            errors.push_back({generic(inside ? relative : file.filename()), lineNumber(m[2]), m[3]});
        } else if (line.find("lld-link: error") != std::string::npos || line.find("ld.lld: error") != std::string::npos ||
                   line.find("LINK : fatal error") != std::string::npos || line.find("error LNK") != std::string::npos ||
                   line.find("ld: error") != std::string::npos || line.find("undefined reference") != std::string::npos ||
                   line.find("collect2: error") != std::string::npos) {
            errors.push_back({{}, 0, line});
        }
    }
}

// --- Registro de clases (Inspector) ---
std::vector<CppClassInfo>& classStore() {
    static std::vector<CppClassInfo> store;
    return store;
}

std::vector<CppClassInfo> parseSchema(const std::string& text, const std::filesystem::path& assets_root) {
    std::vector<CppClassInfo> out;
    const json j = json::parse(text, nullptr, false);
    if (!j.is_array()) return out;
    for (const json& c : j) {
        CppClassInfo info;
        info.name = c.value("class", std::string());
        // El archivo, dentro de Assets (el __FILE__ de la compilacion es absoluto).
        std::string file = c.value("file", std::string());
        std::error_code ec;
        const std::filesystem::path rel = std::filesystem::relative(fromUtf8(file), assets_root, ec);
        if (!ec && !rel.empty() && utf8(rel).rfind("..", 0) != 0) file = generic(rel);
        else std::replace(file.begin(), file.end(), '\\', '/');
        info.file = file;
        for (const json& p : c.value("properties", json::array())) {
            CppPropertyInfo prop;
            prop.name = p.value("name", std::string());
            prop.label = p.value("label", std::string());
            prop.tooltip = p.value("tooltip", std::string());
            prop.header = p.value("header", std::string());
            prop.kind = p.value("kind", std::string());
            prop.element = p.value("element", std::string());
            prop.type = p.value("type", std::string());
            prop.has_range = p.value("has_range", false);
            prop.min = p.value("min", 0.0);
            prop.max = p.value("max", 0.0);
            for (const json& o : p.value("options", json::array())) prop.options.push_back(o.is_string() ? o.get<std::string>() : o.dump());
            prop.default_json = p.contains("default") ? p["default"].dump() : "null";
            if (!prop.name.empty()) info.properties.push_back(std::move(prop));
        }
        // Opcional (un schema.json anterior no la trae).
        if (c.contains("order") && c["order"].is_number_integer()) info.execution_order = c["order"].get<int>();
        if (!info.name.empty()) out.push_back(std::move(info));
    }
    return out;
}

}  // namespace

const std::vector<CppClassInfo>& cppScriptClasses() { return classStore(); }

const CppClassInfo* findCppScriptClass(const std::string& name) {
    for (const CppClassInfo& c : classStore()) {
        if (c.name == name) return &c;
    }
    return nullptr;
}

std::vector<const CppClassInfo*> cppScriptClassesInFile(const std::string& relative_file) {
    std::vector<const CppClassInfo*> out;
    const std::string want = lower(relative_file);
    for (const CppClassInfo& c : classStore()) {
        if (lower(c.file) == want) out.push_back(&c);
    }
    return out;
}

// -----------------------------------------------------------------------------
// Componente
// -----------------------------------------------------------------------------

const CppScriptValue* CppScript::value(const std::string& name) const {
    for (const CppScriptValue& v : values) {
        if (v.name == name) return &v;
    }
    return nullptr;
}

void CppScript::setValue(const std::string& name, const std::string& json_text) {
    for (CppScriptValue& v : values) {
        if (v.name == name) {
            v.json = json_text;
            return;
        }
    }
    values.push_back({name, json_text});
}

namespace {

// Un valor de una propiedad en el Inspector, con el control de su tipo.
bool reflectValue(ecs::PropertyVisitor& v, const ecs::Meta& meta, const std::string& kind, const CppPropertyInfo& p,
                  json& value) {
    if (kind == "bool") {
        bool b = value.is_boolean() ? value.get<bool>() : (value.is_number() && value.get<double>() != 0.0);
        if (!v.field(meta, b)) return false;
        value = b;
        return true;
    }
    if (kind == "int") {
        int i = value.is_number() ? static_cast<int>(value.get<double>()) : 0;
        const bool changed = p.has_range ? v.field(meta, i, static_cast<int>(p.min), static_cast<int>(p.max)) : v.field(meta, i);
        if (!changed) return false;
        value = i;
        return true;
    }
    if (kind == "float") {
        float f = value.is_number() ? static_cast<float>(value.get<double>()) : 0.0f;
        ecs::FloatRange range{};
        if (p.has_range) range = ecs::FloatRange{static_cast<float>(p.min), static_cast<float>(p.max), 0.01f, "%.3f", true};
        if (!v.field(meta, f, range)) return false;
        value = f;
        return true;
    }
    if (kind == "string" || kind == "file") {
        std::string s = value.is_string() ? value.get<std::string>() : std::string();
        if (!v.field(meta, s)) return false;
        value = s;
        return true;
    }
    if (kind == "vec2") {
        core::Vec2 w{};
        if (value.is_object() && value.contains("$v")) w = core::Vec2{value["$v"][0].get<float>(), value["$v"][1].get<float>()};
        if (!v.field(meta, w)) return false;
        value = json{{"$v", {w.x, w.y, 0.0f}}};
        return true;
    }
    if (kind == "vec3" || kind == "color") {
        Vec3 w{};
        if (value.is_object() && value.contains("$v")) w = Vec3{value["$v"][0].get<float>(), value["$v"][1].get<float>(), value["$v"][2].get<float>()};
        if (!v.field(meta, w, kind == "color" ? ecs::Vec3Kind::Color : ecs::Vec3Kind::Position)) return false;
        value = json{{"$v", {w.x, w.y, w.z}}};
        return true;
    }
    if (kind == "enum") {
        int i = value.is_number() ? static_cast<int>(value.get<double>()) : 0;
        std::vector<const char*> names;
        for (const std::string& o : p.options) names.push_back(o.c_str());
        if (names.empty()) return false;
        if (!v.enumeration(meta, i, names)) return false;
        value = i;
        return true;
    }
    if (kind == "entity") {
        Uuid ref{};
        if (value.is_object() && value.contains("$uuid") && value["$uuid"].is_string()) ref = Uuid::parse(value["$uuid"].get<std::string>());
        if (!v.entity(meta, ref)) return false;
        value = ref.valid() ? json{{"$uuid", ref.toString()}} : json(nullptr);
        return true;
    }
    if (kind == "asset") {
        const auto type = static_cast<assets::AssetType>(std::atoi(p.type.c_str()));
        assets::AssetRef ref{{}, type};
        if (value.is_object() && value.contains("uuid") && value["uuid"].is_string()) ref.uuid = Uuid::parse(value["uuid"].get<std::string>());
        if (!v.asset(meta, ref, type)) return false;
        value = ref.uuid.valid() ? json{{"uuid", ref.uuid.toString()}} : json(nullptr);
        return true;
    }
    return false;
}

}  // namespace

void CppScript::reflect(ecs::PropertyVisitor& v) {
    if (v.wantsAllFields()) {
        // Guardar / leer: todo, sin depender de que la DLL este compilada.
        v.field({"script", "Script"}, script);
        v.field({"class_name", "Clase"}, class_name);
        v.field({"enabled", "Activo"}, enabled);
        ecs::listField(v, {"values", "Valores"}, values, [](CppScriptValue& p, ecs::PropertyVisitor& iv) {
            iv.field({"name", "Nombre"}, p.name);
            iv.field({"json", "Valor"}, p.json);
        });
        return;
    }
    // Inspector: las propiedades que declara la clase, con su control (el
    // archivo y la clase los pone el editor encima).
    v.field({"enabled", "Activo"}, enabled);
    const CppClassInfo* info = findCppScriptClass(class_name);
    if (info == nullptr) return;
    bool in_group = false;
    int group_index = 0;
    for (const CppPropertyInfo& p : info->properties) {
        if (!p.header.empty()) {
            if (in_group) v.endGroup();
            // La misma cabecera puede salir varias veces en la clase: el
            // sufijo "##gN" (oculto en la UI) hace unico el ID de cada grupo.
            const std::string header = p.header + "##g" + std::to_string(group_index++);
            in_group = v.beginGroup(header.c_str(), true);
            if (!in_group) continue;
        }
        if (p.kind == "file") continue;  // el editor los dibuja (soltar imagenes, sonidos...)
        const CppScriptValue* stored = value(p.name);
        json current = json::parse(stored != nullptr ? stored->json : p.default_json, nullptr, false);
        if (current.is_discarded()) current = nullptr;
        const std::string label = p.label.empty() ? p.name : p.label;
        std::string tooltip = p.tooltip;
        if (p.kind == "entity" && !p.type.empty()) tooltip += (tooltip.empty() ? "" : "\n") + std::string("Un objeto con ") + p.type;
        // Clave solo para la UI (ID de ImGui y ruta de edicion multiple): con
        // el prefijo "p." una propiedad llamada "enabled" no choca con el campo
        // fijo de arriba. Lo guardado sigue usando p.name (setValue/value).
        const std::string ui_key = "p." + p.name;
        const ecs::Meta meta{ui_key.c_str(), label.c_str(), tooltip.empty() ? nullptr : tooltip.c_str()};
        if (p.kind == "list") {
            std::vector<json> items;
            if (current.is_array()) {
                for (const json& item : current) items.push_back(item);
            }
            CppPropertyInfo element = p;
            element.kind = p.element;
            const bool changed = ecs::listField(v, meta, items, [&](json& item, ecs::PropertyVisitor& iv) {
                const ecs::Meta item_meta{"value", "Valor", nullptr};
                reflectValue(iv, item_meta, p.element, element, item);
            });
            // Los elementos editados por dentro tambien cuentan.
            json out = json::array();
            for (const json& item : items) out.push_back(item);
            if (changed || out != current) setValue(p.name, out.dump());
            continue;
        }
        if (reflectValue(v, meta, p.kind, p, current)) setValue(p.name, current.dump());
    }
    if (in_group) v.endGroup();
}

void registerCppScriptComponents() {
    ecs::ComponentRegistry& registry = ecs::ComponentRegistry::instance();
    if (registry.find("CppScript") == nullptr) registry.registerComponent<CppScript>("CppScript", "C++ Script", "Scripting");
}

std::string cppScriptHeaderTemplate(const std::string& name) {
    return "// " + name + ".h: la clase y sus propiedades (salen en el Inspector).\n"
           "#pragma once\n\n"
           "#include <cramion/Script.h>\n\n"
           "using namespace cramion;\n\n"
           "class " + name + " : public Script {\n"
           "public:\n"
           "    Property<float> velocidad{this, \"velocidad\", 45.0f, Range(0, 360), Tooltip(\"Grados por segundo\")};\n"
           "    Property<Color> color{this, \"color\", Color(1, 1, 1)};\n"
           "    Property<Entity> objetivo{this, \"objetivo\"};\n\n"
           "    void start() override;\n"
           "    void update(float dt) override;\n"
           "    void onCollisionEnter(const Collision& c) override;\n"
           "};\n";
}

std::string cppScriptTemplate(const std::string& name) {
    return "// " + name + ".cpp: corre aislado (si falla, el motor sigue y te dice donde).\n"
           "// Arrastralo (o su .h) a un objeto.\n"
           "#include \"" + name + ".h\"\n\n"
           "void " + name + "::start() {\n"
           "    Debug::log(\"Hola desde C++: \" + entity().name());\n"
           "}\n\n"
           "void " + name + "::update(float dt) {\n"
           "    entity().rotate(Vec3{0.0f, velocidad * dt, 0.0f});\n"
           "    if (objetivo.get()) entity().lookAt(objetivo->position());\n"
           "}\n\n"
           "void " + name + "::onCollisionEnter(const Collision& c) {\n"
           "    Debug::log(\"Choque con \" + c.other.name());\n"
           "}\n\n"
           "CRAMION_SCRIPT(" + name + ")\n";
}

// -----------------------------------------------------------------------------
// El proceso de los scripts
// -----------------------------------------------------------------------------

namespace {

enum class Outcome { Ok, ScriptError, Missing, HostDied, Timeout };
using RpcHandler = std::function<void(proto::Rpc, proto::Reader&, proto::Writer&)>;

// --- Scripts en el mismo proceso (juego exportado: setInProcess) ---
// La DLL se carga en el motor y sus exportaciones se llaman directamente, con
// los mismos mensajes que van a CramionScriptHost.exe (CppScriptIpc.h): el
// resto del sistema no cambia, pero no hay cambio de contexto, ni espera, ni
// copia al bloque compartido. Se eligio esto y no un anillo de comandos en
// memoria compartida porque el anillo sigue necesitando el otro proceso y una
// espera por cada llamada que devuelve algo; aqui una llamada a la API cuesta
// lo que una llamada a funcion.
// El precio: no hay aislamiento. Las excepciones de C++ se atrapan (las
// exportaciones del SDK no dejan salir ninguna), pero un fallo de hardware de
// un script cierra el juego (como con IL2CPP en Unity) y un bucle infinito lo
// cuelga (no hay tiempo maximo). Por eso el editor sigue con el proceso aparte.
// La DLL no se descarga nunca (sus hilos o sus estaticos podrian seguir vivos):
// al cerrar se destruyen las instancias y al volver a arrancar se reutiliza.
struct LocalScripts {
    using AbiFn = std::uint32_t (*)();
    using InitFn = void (*)(const proto::Api*, std::uint64_t);
    using CountFn = int (*)();
    using NameFn = const char* (*)(int);
    using EventsFn = std::uint32_t (*)(int);
    using OrderFn = int (*)(int);
    using CreateFn = void* (*)(const char*, std::uint64_t, const char*, char*, int);
    using CallFn = int (*)(void*, std::uint32_t, const proto::EventArgs*, char*, int);
    using DestroyFn = void (*)(void*);
    using CallbackFn = int (*)(std::uint64_t, const char*, char*, int);
    using MessageFn = int (*)(void*, const char*, const char*, char*, int);
    using SnapshotFn = int (*)(void*, char*, int, char*, int);
    using RestoreFn = int (*)(void*, const char*, char*, int);
    using PropertiesFn = int (*)(void*, const char*, char*, int, char*, int);

    void* library = nullptr;
    std::string path;
    InitFn init = nullptr;
    CountFn count = nullptr;
    NameFn name = nullptr;
    EventsFn events = nullptr;  // opcional (DLL anterior: todos los eventos)
    OrderFn order = nullptr;    // opcional (DLL anterior: prioridad 0)
    CreateFn create = nullptr;
    CallFn call = nullptr;
    DestroyFn destroy = nullptr;
    CallbackFn callback = nullptr;
    MessageFn message = nullptr;    // opcional
    SnapshotFn snapshot = nullptr;  // opcional
    RestoreFn restore = nullptr;    // opcional
    PropertiesFn properties = nullptr;  // opcional (Inspector en vivo, 3.1)
    std::unordered_map<std::uint32_t, void*> instances;
    // La peticion en curso: las RPC de la DLL van a su handler. Sin peticion
    // (destructores al cerrar) se contestan vacias.
    const RpcHandler* handler = nullptr;
    std::uint64_t* rpcs = nullptr;
    proto::Writer reply;  // vale hasta la siguiente RPC (como el bloque del proceso)

    void* symbol(const char* s) const {
#if defined(_WIN32)
        return reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(library), s));
#else
        return dlsym(library, s);
#endif
    }

    // Carga la DLL (una vez por proceso). false + error si no se puede.
    bool load(const std::filesystem::path& dll, std::string& error) {
        const std::string wanted = utf8(dll);
        if (library != nullptr) {
            if (path == wanted) return true;
            error = "ya hay otra DLL de scripts cargada en el juego (" + path + ")";
            return false;
        }
#if defined(_WIN32)
        // Sus dependencias, primero en su carpeta (como el proceso aparte, que arranca en ella).
        library = LoadLibraryExW(dll.wstring().c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        if (library == nullptr) {
            error = "no se pudo cargar " + wanted + " (error " + std::to_string(GetLastError()) + ")";
            return false;
        }
#else
        library = dlopen(wanted.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (library == nullptr) {
            const char* why = dlerror();
            error = "no se pudo cargar " + wanted + " (" + (why != nullptr ? why : "?") + ")";
            return false;
        }
#endif
        const auto abi = reinterpret_cast<AbiFn>(symbol("cramion_abi"));
        init = reinterpret_cast<InitFn>(symbol("cramion_init"));
        count = reinterpret_cast<CountFn>(symbol("cramion_class_count"));
        name = reinterpret_cast<NameFn>(symbol("cramion_class_name"));
        events = reinterpret_cast<EventsFn>(symbol("cramion_class_events"));
        order = reinterpret_cast<OrderFn>(symbol("cramion_class_order"));
        create = reinterpret_cast<CreateFn>(symbol("cramion_create"));
        call = reinterpret_cast<CallFn>(symbol("cramion_call"));
        destroy = reinterpret_cast<DestroyFn>(symbol("cramion_destroy"));
        callback = reinterpret_cast<CallbackFn>(symbol("cramion_callback"));
        message = reinterpret_cast<MessageFn>(symbol("cramion_message"));
        snapshot = reinterpret_cast<SnapshotFn>(symbol("cramion_snapshot"));
        restore = reinterpret_cast<RestoreFn>(symbol("cramion_restore"));
        properties = reinterpret_cast<PropertiesFn>(symbol("cramion_properties"));
        if (abi == nullptr || init == nullptr || count == nullptr || name == nullptr || create == nullptr || call == nullptr ||
            destroy == nullptr || callback == nullptr) {
            error = "la DLL no es de scripts de Cramion (faltan exportaciones del SDK)";
        } else if (abi() != proto::kAbiVersion) {
            error = "la DLL se compilo con otra version del SDK: vuelve a exportar el juego";
        } else {
            path = wanted;
            return true;
        }
        // Aun sin instancias: se puede descargar.
#if defined(_WIN32)
        FreeLibrary(static_cast<HMODULE>(library));
#else
        dlclose(library);
#endif
        library = nullptr;
        return false;
    }

    // Destruye las instancias que queden (al cerrar o con Quit).
    void destroyAll() {
        std::unordered_map<std::uint32_t, void*> list;
        list.swap(instances);
        for (const auto& [id, instance] : list) destroy(instance);
    }
};

LocalScripts& localScripts() {
    static LocalScripts scripts;
    return scripts;
}

// La puerta de la DLL al motor (la misma que hostRpc en el proceso aparte).
std::uint32_t localRpc(std::uint32_t op, const void* data, std::uint32_t size, const void** reply) {
    LocalScripts& l = localScripts();
    l.reply.bytes.clear();
    if (l.handler != nullptr && *l.handler) {
        proto::Reader r(data, size);
        (*l.handler)(static_cast<proto::Rpc>(op), r, l.reply);
        if (l.rpcs != nullptr) ++*l.rpcs;
    }
    if (reply != nullptr) *reply = l.reply.bytes.data();
    return static_cast<std::uint32_t>(l.reply.bytes.size());
}

const proto::Api g_local_api{proto::kAbiVersion, &localRpc};

struct HostProcess {
#if defined(_WIN32)
    HANDLE mapping = nullptr;
    ipc::Block* block = nullptr;
    HANDLE to_host = nullptr;
    HANDLE to_engine = nullptr;
    HANDLE job = nullptr;
    HANDLE process = nullptr;
#else
    // El bloque (memfd heredado como descriptor 4) y un socket (el 3 en el
    // proceso): un byte despierta al otro lado; cerrado = el otro se fue.
    ipc::Block* block = nullptr;
    int channel = -1;
    mutable pid_t pid = -1;
    mutable bool reaped = false;
    mutable int status = 0;
#endif
    std::uint32_t serial = 0;
    std::uint64_t rpcs = 0;
    std::uint64_t requests = 0;  // viajes motor -> proceso (Create, Call, CallMany...)
    // Los eventos que sobrescribe cada clase de Load (en el orden de los nombres;
    // ~0u = todos, con un proceso o una DLL que no lo dicen).
    std::vector<std::uint32_t> class_events;
    // La prioridad de cada clase (kExecutionOrder; 0 si no la dice).
    std::vector<int> class_orders;
    // La DLL en el mismo proceso (LocalScripts) en vez de CramionScriptHost.
    bool local = false;
    // Status::CrashOwner de la ultima respuesta (Call, Callback, Message): el id
    // de la instancia duena de la corrutina que fallo (0 = ninguna).
    std::uint32_t fault_owner = 0;
    // Los nombres de las clases de la ultima carga, en el orden de class_orders
    // (la lista del sistema cambia al compilar, antes de cargar la DLL nueva).
    std::vector<std::string> class_names;

    // CallMany: 1 + el indice de la llamada que estaba en curso (0 = ninguna).
    std::uint32_t progress() const { return block != nullptr ? block->progress.load(std::memory_order_acquire) : 0; }

    bool running() const {
        if (local) return localScripts().library != nullptr;
#if defined(_WIN32)
        return process != nullptr && WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
#else
        if (pid <= 0 || reaped) return false;
        int st = 0;
        const pid_t r = waitpid(pid, &st, WNOHANG);
        if (r == pid) {
            reaped = true;
            status = st;
            return false;
        }
        return r == 0;
#endif
    }

#if !defined(_WIN32)
    void wake() const {
        const char byte = 1;
        if (channel >= 0) ::send(channel, &byte, 1, MSG_DONTWAIT | MSG_NOSIGNAL);
    }

    // Espera a que el proceso escriba (como mucho `ms`); vacia los bytes del canal.
    void waitSignal(int ms) const {
        if (channel < 0) return;
        pollfd p{channel, POLLIN, 0};
        if (poll(&p, 1, ms) <= 0) return;
        char buffer[64];
        while (recv(channel, buffer, sizeof(buffer), MSG_DONTWAIT) > 0) {
        }
    }

    static rlimit memoryLimit() {
        const rlim_t bytes = static_cast<rlim_t>(std::max(g_memory_mb.get(), 32)) << 20;
        return rlimit{bytes, bytes};
    }

    // Por que murio el proceso (el texto que dejo en el bloque y la senal).
    std::string deathMessage() const {
        std::string message = block != nullptr && block->crash[0] != 0 ? std::string(block->crash) : "el proceso de scripts se cerro";
        if (reaped && WIFSIGNALED(status)) {
            const int sig = WTERMSIG(status);
            if (sig == SIGABRT && (block == nullptr || block->crash[0] == 0)) message = "abort() o std::terminate (fallo grave del script)";
            const char* name = strsignal(sig);
            message += " [senal " + std::to_string(sig) + (name != nullptr ? std::string(": ") + name : std::string()) + "]";
        } else if (reaped && WIFEXITED(status)) {
            message += " [codigo " + std::to_string(WEXITSTATUS(status)) + "]";
        }
        return message;
    }
#endif

    void close() {
        if (local) {
            // La DLL se queda cargada; las instancias que queden se destruyen
            // (sus llamadas al motor se contestan vacias: ya no hay peticion).
            local = false;
            if (localScripts().library != nullptr) localScripts().destroyAll();
        }
#if defined(_WIN32)
        if (process != nullptr) {
            TerminateProcess(process, 0);
            WaitForSingleObject(process, 2000);
            CloseHandle(process);
            process = nullptr;
        }
        if (job != nullptr) {
            CloseHandle(job);
            job = nullptr;
        }
        if (block != nullptr) {
            UnmapViewOfFile(block);
            block = nullptr;
        }
        for (HANDLE* h : {&mapping, &to_host, &to_engine}) {
            if (*h != nullptr) {
                CloseHandle(*h);
                *h = nullptr;
            }
        }
#else
        if (pid > 0 && !reaped) {
            kill(pid, SIGKILL);
            while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
            }
            reaped = true;
        }
        pid = -1;
        if (block != nullptr) {
            munmap(block, sizeof(ipc::Block));
            block = nullptr;
        }
        if (channel >= 0) {
            ::close(channel);
            channel = -1;
        }
#endif
    }

    void applyMemoryLimit() {
        if (local) return;  // el tope es del proceso aparte
#if defined(_WIN32)
        if (job == nullptr) return;
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags =
            JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_PROCESS_MEMORY | JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION;
        limits.ProcessMemoryLimit = static_cast<SIZE_T>(std::max(g_memory_mb.get(), 32)) << 20;
        SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
#elif defined(__linux__)
        // El tope (RLIMIT_DATA) se pone al arrancar; si cambia en marcha, tambien.
        if (!running()) return;
        const rlimit limit = memoryLimit();
        prlimit(pid, RLIMIT_DATA, &limit, nullptr);
#endif
    }

    // El proceso donde corren los scripts: CramionScriptHost o, con la DLL
    // dentro (setInProcess), este mismo. 0 si no hay.
    std::uint32_t processId() const {
#if defined(_WIN32)
        if (local) return localScripts().library != nullptr ? static_cast<std::uint32_t>(GetCurrentProcessId()) : 0;
        return running() ? static_cast<std::uint32_t>(GetProcessId(process)) : 0;
#else
        if (local) return localScripts().library != nullptr ? static_cast<std::uint32_t>(getpid()) : 0;
        return running() ? static_cast<std::uint32_t>(pid) : 0;
#endif
    }

    // Un depurador conectado a ese proceso (Visual Studio, VS Code, lldb,
    // gdb...): mientras siga, una llamada no tiene tiempo maximo (un punto de
    // ruptura para el script lo que haga falta). Solo se mira al pasarse del
    // tiempo: no cuesta nada en el camino normal.
    bool debuggerAttached() const {
#if defined(_WIN32)
        if (local) return IsDebuggerPresent() != FALSE;
        BOOL present = FALSE;
        return process != nullptr && CheckRemoteDebuggerPresent(process, &present) && present != FALSE;
#elif defined(__linux__)
        const std::uint32_t id = processId();
        if (id == 0) return false;
        // TracerPid de /proc/<pid>/status: quien lo depura (0 = nadie).
        std::ifstream in("/proc/" + std::to_string(id) + "/status");
        std::string line;
        while (std::getline(in, line)) {
            if (line.rfind("TracerPid:", 0) == 0) return std::atoi(line.c_str() + 10) != 0;
        }
        return false;
#else
        return false;
#endif
    }
    // El propio motor (el editor o el juego) en un depurador: parado en un
    // punto de ruptura, el tiempo que pasa no es un script colgado.
    static bool engineDebugged() {
#if defined(_WIN32)
        return IsDebuggerPresent() != FALSE;
#elif defined(__linux__)
        std::ifstream in("/proc/self/status");
        std::string line;
        while (std::getline(in, line)) {
            if (line.rfind("TracerPid:", 0) == 0) return std::atoi(line.c_str() + 10) != 0;
        }
        return false;
#else
        return false;
#endif
    }

    std::uint64_t memory() const {
        if (local) return 0;  // la de los scripts es la del juego
#if defined(_WIN32)
        PROCESS_MEMORY_COUNTERS_EX counters{};
        if (running() && GetProcessMemoryInfo(process, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof(counters))) {
            return counters.PrivateUsage;
        }
#elif defined(__linux__)
        // /proc/<pid>/statm: el sexto numero son las paginas de datos (+ pila).
        if (running()) {
            std::ifstream in("/proc/" + std::to_string(pid) + "/statm");
            std::uint64_t values[6] = {};
            for (std::uint64_t& v : values) in >> v;
            if (in) return values[5] * static_cast<std::uint64_t>(sysconf(_SC_PAGESIZE));
        }
#endif
        return 0;
    }

    // Una peticion; las RPC del script se contestan mientras se espera.
    Outcome request(ipc::Op op, const proto::Writer& w, std::string& message, std::vector<std::uint8_t>* payload,
                    int timeout_ms, const RpcHandler& handler) {
        fault_owner = 0;
        if (local) return requestLocal(op, w, message, payload, handler);
#if defined(_WIN32)
        if (block == nullptr || !running()) {
            message = "el proceso de scripts no esta en marcha";
            return Outcome::HostDied;
        }
        const std::size_t size = std::min<std::size_t>(w.bytes.size(), ipc::kDataSize);
        if (size > 0) std::memcpy(block->data, w.bytes.data(), size);
        block->op = static_cast<std::uint32_t>(op);
        block->size = static_cast<std::uint32_t>(size);
        block->progress.store(0, std::memory_order_relaxed);
        ++requests;
        block->turn.store(1, std::memory_order_release);
        SetEvent(to_host);
        auto start = std::chrono::steady_clock::now();
        const int budget = timeout_ms > 0 ? timeout_ms : g_timeout_ms.get();
        const auto limit = std::chrono::milliseconds(std::max(budget, 20));
        int spin = 0;
        std::uint32_t progress_seen = 0;
        while (true) {
            if (block->turn.load(std::memory_order_acquire) == 2) {
                spin = 0;
                const auto reply_op = static_cast<ipc::Op>(block->op);
                if (reply_op == ipc::Op::Rpc) {
                    const std::vector<std::uint8_t> in(block->data, block->data + block->size);
                    proto::Reader r(in.data(), in.size());
                    const auto rpc_op = static_cast<proto::Rpc>(r.u32());
                    proto::Writer reply;
                    if (handler) handler(rpc_op, r, reply);
                    ++rpcs;
                    const std::size_t n = std::min<std::size_t>(reply.bytes.size(), ipc::kDataSize);
                    if (n > 0) std::memcpy(block->data, reply.bytes.data(), n);
                    block->op = static_cast<std::uint32_t>(ipc::Op::RpcReply);
                    block->size = static_cast<std::uint32_t>(n);
                    block->turn.store(1, std::memory_order_release);
                    SetEvent(to_host);
                    continue;
                }
                if (reply_op == ipc::Op::Done) {
                    proto::Reader r(block->data, block->size);
                    const auto status = static_cast<ipc::Status>(r.u32());
                    message = r.str();
                    fault_owner = 0;
                    if (status == ipc::Status::CrashOwner) {
                        proto::Reader owner = r;
                        fault_owner = owner.u32();
                    }
                    if (payload != nullptr) {
                        const std::size_t used = block->size - r.remaining();
                        payload->assign(block->data + used, block->data + block->size);
                    }
                    block->turn.store(0, std::memory_order_release);
                    switch (status) {
                        case ipc::Status::Ok: return Outcome::Ok;
                        case ipc::Status::Missing: return Outcome::Missing;
                        default: return Outcome::ScriptError;
                    }
                }
            }
            if (++spin < 3000) {
                YieldProcessor();
            } else {
                HANDLE handles[2] = {to_engine, process};
                if (WaitForMultipleObjects(2, handles, FALSE, 1) == WAIT_OBJECT_0 + 1) {
                    DWORD code = 0;
                    GetExitCodeProcess(process, &code);
                    message = block->crash[0] != 0 ? std::string(block->crash) : "el proceso de scripts se cerro";
                    if (code == 0xC0000017 || code == 0xC000012D) message += " (sin memoria: sube script.cpp.MemoryLimitMB)";
                    if (code == 0xC0000409 && block->crash[0] == 0) message = "abort(), __fastfail o pila corrompida (fallo grave del script)";
                    char hex[32];
                    std::snprintf(hex, sizeof(hex), " [codigo 0x%08lX]", static_cast<unsigned long>(code));
                    message += hex;
                    return Outcome::HostDied;
                }
            }
            // CallMany: el tiempo maximo es por llamada; cada una nueva lo reinicia.
            if (const std::uint32_t p = block->progress.load(std::memory_order_relaxed); p != progress_seen) {
                progress_seen = p;
                start = std::chrono::steady_clock::now();
            }
            if (std::chrono::steady_clock::now() - start > limit) {
                // Parado en el depurador (punto de ruptura, paso a paso): se sigue esperando.
                if (debuggerAttached() || engineDebugged()) {
                    start = std::chrono::steady_clock::now();
                    continue;
                }
                TerminateProcess(process, 1);
                message = "tardo mas de " + std::to_string(budget) + " ms (bucle infinito?): se corto (script.cpp.TimeoutMs)";
                return Outcome::Timeout;
            }
        }
#else
        if (block == nullptr || !running()) {
            message = "el proceso de scripts no esta en marcha";
            return Outcome::HostDied;
        }
        const std::size_t size = std::min<std::size_t>(w.bytes.size(), ipc::kDataSize);
        if (size > 0) std::memcpy(block->data, w.bytes.data(), size);
        block->op = static_cast<std::uint32_t>(op);
        block->size = static_cast<std::uint32_t>(size);
        block->progress.store(0, std::memory_order_relaxed);
        ++requests;
        block->turn.store(1, std::memory_order_release);
        wake();
        auto start = std::chrono::steady_clock::now();
        const int budget = timeout_ms > 0 ? timeout_ms : g_timeout_ms.get();
        const auto limit = std::chrono::milliseconds(std::max(budget, 20));
        int spin = 0;
        std::uint32_t progress_seen = 0;
        while (true) {
            if (block->turn.load(std::memory_order_acquire) == 2) {
                spin = 0;
                const auto reply_op = static_cast<ipc::Op>(block->op);
                if (reply_op == ipc::Op::Rpc) {
                    const std::vector<std::uint8_t> in(block->data, block->data + block->size);
                    proto::Reader r(in.data(), in.size());
                    const auto rpc_op = static_cast<proto::Rpc>(r.u32());
                    proto::Writer reply;
                    if (handler) handler(rpc_op, r, reply);
                    ++rpcs;
                    const std::size_t n = std::min<std::size_t>(reply.bytes.size(), ipc::kDataSize);
                    if (n > 0) std::memcpy(block->data, reply.bytes.data(), n);
                    block->op = static_cast<std::uint32_t>(ipc::Op::RpcReply);
                    block->size = static_cast<std::uint32_t>(n);
                    block->turn.store(1, std::memory_order_release);
                    wake();
                    continue;
                }
                if (reply_op == ipc::Op::Done) {
                    proto::Reader r(block->data, block->size);
                    const auto st = static_cast<ipc::Status>(r.u32());
                    message = r.str();
                    fault_owner = 0;
                    if (st == ipc::Status::CrashOwner) {
                        proto::Reader owner = r;
                        fault_owner = owner.u32();
                    }
                    if (payload != nullptr) {
                        const std::size_t used = block->size - r.remaining();
                        payload->assign(block->data + used, block->data + block->size);
                    }
                    block->turn.store(0, std::memory_order_release);
                    switch (st) {
                        case ipc::Status::Ok: return Outcome::Ok;
                        case ipc::Status::Missing: return Outcome::Missing;
                        default: return Outcome::ScriptError;
                    }
                }
            }
            if (++spin < 3000) {
                std::this_thread::yield();
            } else {
                waitSignal(1);
                if (!running()) {
                    message = deathMessage();
                    return Outcome::HostDied;
                }
            }
            // CallMany: el tiempo maximo es por llamada; cada una nueva lo reinicia.
            if (const std::uint32_t p = block->progress.load(std::memory_order_relaxed); p != progress_seen) {
                progress_seen = p;
                start = std::chrono::steady_clock::now();
            }
            if (std::chrono::steady_clock::now() - start > limit) {
                // Parado en el depurador (punto de ruptura, paso a paso): se sigue esperando.
                if (debuggerAttached() || engineDebugged()) {
                    start = std::chrono::steady_clock::now();
                    continue;
                }
                kill(pid, SIGKILL);
                message = "tardo mas de " + std::to_string(budget) + " ms (bucle infinito?): se corto (script.cpp.TimeoutMs)";
                return Outcome::Timeout;
            }
        }
#endif
    }

    // Arranca el proceso y carga la DLL. Las clases, en `classes`.
    bool launch(const std::filesystem::path& host_exe, const std::filesystem::path& dll, std::uint32_t new_serial,
                std::string& error, std::vector<std::string>& classes, const RpcHandler& handler) {
#if defined(_WIN32)
        close();
        serial = new_serial;
        std::error_code ec;
        if (dll.empty() || !std::filesystem::exists(dll, ec)) {
            error = "no hay DLL de scripts de C++ compilada";
            return false;
        }
        if (!std::filesystem::exists(host_exe, ec)) {
            error = "falta " + utf8(host_exe.filename()) + " junto al ejecutable";
            return false;
        }
        const std::string name = ipc::blockName(GetCurrentProcessId(), serial);
        mapping = CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(ipc::Block), name.c_str());
        to_host = CreateEventA(nullptr, FALSE, FALSE, (name + "_h").c_str());
        to_engine = CreateEventA(nullptr, FALSE, FALSE, (name + "_e").c_str());
        if (mapping == nullptr || to_host == nullptr || to_engine == nullptr) {
            error = "no se pudo crear el canal con el proceso de scripts";
            close();
            return false;
        }
        block = static_cast<ipc::Block*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(ipc::Block)));
        block->turn.store(0);
        block->progress.store(0);
        block->host_ready = 0;
        block->crash[0] = 0;
        job = CreateJobObjectW(nullptr, nullptr);
        applyMemoryLimit();
        std::wstring cmd = L"\"" + host_exe.wstring() + L"\" " + wide(name) + L" " + std::to_wstring(GetCurrentProcessId());
        if (g_debug_mode.get()) cmd += L" --depurable";  // modo Depurar (un proceso anterior lo ignora)
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED | CREATE_NO_WINDOW, nullptr,
                            dll.parent_path().wstring().c_str(), &si, &pi)) {
            error = "no se pudo arrancar " + utf8(host_exe.filename()) + " (error " + std::to_string(GetLastError()) + ")";
            close();
            return false;
        }
        AssignProcessToJobObject(job, pi.hProcess);
        ResumeThread(pi.hThread);
        CloseHandle(pi.hThread);
        process = pi.hProcess;
        const auto t0 = std::chrono::steady_clock::now();
        while (block->host_ready == 0) {
            if (!running() || std::chrono::steady_clock::now() - t0 > std::chrono::seconds(10)) {
                error = "el proceso de scripts no arranco";
                close();
                return false;
            }
            WaitForSingleObject(to_engine, 5);
        }
#else
        close();
        serial = new_serial;
        reaped = false;
        status = 0;
        std::error_code ec;
        if (dll.empty() || !std::filesystem::exists(dll, ec)) {
            error = "no hay biblioteca de scripts de C++ compilada";
            return false;
        }
        if (!std::filesystem::exists(host_exe, ec)) {
            error = "falta " + utf8(host_exe.filename()) + " junto al ejecutable";
            return false;
        }
        // El bloque: memoria anonima compartida que el proceso hereda.
        int memory = -1;
#if defined(__ANDROID__)
        // memfd_create llega a la libc con Android 11; la llamada al sistema esta antes.
        memory = static_cast<int>(syscall(__NR_memfd_create, "cramion_scripts", MFD_CLOEXEC));
#elif defined(__linux__)
        memory = memfd_create("cramion_scripts", MFD_CLOEXEC);
#else
        {
            const std::string shm = "/cramion_" + std::to_string(getpid()) + "_" + std::to_string(serial);
            memory = shm_open(shm.c_str(), O_RDWR | O_CREAT | O_EXCL, 0600);
            if (memory >= 0) shm_unlink(shm.c_str());
        }
#endif
        int pair[2] = {-1, -1};
        if (memory < 0 || ftruncate(memory, sizeof(ipc::Block)) != 0 || socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) != 0) {
            if (memory >= 0) ::close(memory);
            error = "no se pudo crear el canal con el proceso de scripts";
            return false;
        }
        void* mapped = mmap(nullptr, sizeof(ipc::Block), PROT_READ | PROT_WRITE, MAP_SHARED, memory, 0);
        if (mapped == MAP_FAILED) {
            ::close(memory);
            ::close(pair[0]);
            ::close(pair[1]);
            error = "no se pudo crear el canal con el proceso de scripts";
            return false;
        }
        block = static_cast<ipc::Block*>(mapped);
        block->turn.store(0);
        block->progress.store(0);
        block->host_ready = 0;
        block->crash[0] = 0;
        channel = pair[0];
        // En el hijo solo hay llamadas seguras despues de fork (el motor tiene hilos).
        const int child_channel = highFd(pair[1]);
        const int child_memory = highFd(memory);
        const std::string exe = utf8(host_exe);
        const std::string folder = utf8(dll.parent_path());
        std::string arg_name = ipc::blockName(static_cast<std::uint32_t>(getpid()), serial);
        std::string arg_pid = std::to_string(getpid());
        std::string arg_exe = exe;
        // Modo Depurar: el proceso deja que un depurador del usuario se le conecte
        // (Linux con Yama ptrace_scope 1 solo deja al padre). Uno anterior lo ignora.
        std::string arg_debug = "--depurable";
        char* argv[] = {arg_exe.data(), arg_name.data(), arg_pid.data(), g_debug_mode.get() ? arg_debug.data() : nullptr, nullptr};
        const rlimit limit = memoryLimit();
        const pid_t child = fork();
        if (child == 0) {
            const int dev_null = open("/dev/null", O_RDONLY);
            if (dev_null >= 0) dup2(dev_null, 0);
            if (dup2(child_channel, 3) < 0 || dup2(child_memory, 4) < 0) _exit(126);
            if (chdir(folder.c_str()) != 0) {
                // sigue en la carpeta del motor
            }
            setrlimit(RLIMIT_DATA, &limit);
            execv(exe.c_str(), argv);
            _exit(127);
        }
        ::close(child_channel);
        ::close(child_memory);
        if (child < 0) {
            error = "no se pudo arrancar " + utf8(host_exe.filename()) + " (" + std::strerror(errno) + ")";
            close();
            return false;
        }
        pid = child;
        const auto t0 = std::chrono::steady_clock::now();
        while (block->host_ready == 0) {
            if (!running() || std::chrono::steady_clock::now() - t0 > std::chrono::seconds(10)) {
                error = "el proceso de scripts no arranco";
                if (reaped && WIFEXITED(status) && WEXITSTATUS(status) == 127) error += " (no se pudo ejecutar " + exe + ")";
                close();
                return false;
            }
            waitSignal(5);
        }
#endif
        proto::Writer w;
        w.str(utf8(dll)).u32(serial);
        std::vector<std::uint8_t> payload;
        std::string message;
        // Cargar (constructores estaticos y simbolos): con mas margen.
        if (request(ipc::Op::Load, w, message, &payload, std::max(g_timeout_ms.get(), 30000), handler) != Outcome::Ok) {
            error = "no se pudo cargar la DLL de scripts: " + message;
            close();
            return false;
        }
        proto::Reader r(payload.data(), payload.size());
        const std::uint32_t n = r.u32();
        classes.clear();
        for (std::uint32_t i = 0; i < n && r.ok(); ++i) classes.push_back(r.str());
        // Los eventos de cada clase (un proceso anterior no los manda: todos).
        class_events.assign(classes.size(), ~0u);
        if (r.ok() && r.remaining() >= sizeof(std::uint32_t)) {
            const std::uint32_t m = r.u32();
            for (std::uint32_t i = 0; i < m && r.ok(); ++i) {
                const std::uint32_t mask = r.u32();
                if (r.ok() && i < class_events.size()) class_events[i] = mask;
            }
        }
        // Y su prioridad (orden de ejecucion; un proceso anterior no la manda: 0).
        class_orders.assign(classes.size(), 0);
        if (r.ok() && r.remaining() >= sizeof(std::uint32_t)) {
            const std::uint32_t m = r.u32();
            for (std::uint32_t i = 0; i < m && r.ok(); ++i) {
                const auto order = static_cast<std::int32_t>(r.u32());
                if (r.ok() && i < class_orders.size()) class_orders[i] = order;
            }
        }
        class_names = classes;
        return true;
    }

    // Como launch(), con la DLL en el mismo proceso (LocalScripts).
    bool launchLocal(const std::filesystem::path& dll, std::uint32_t new_serial, std::string& error,
                     std::vector<std::string>& classes, const RpcHandler& handler) {
        close();
        serial = new_serial;
        std::error_code ec;
        if (dll.empty() || !std::filesystem::exists(dll, ec)) {
            error = "no hay DLL de scripts de C++ compilada";
            return false;
        }
        LocalScripts& l = localScripts();
        std::string why;
        if (!l.load(dll, why)) {
            error = "no se pudo cargar la DLL de scripts: " + why;
            return false;
        }
        l.destroyAll();  // de un uso anterior (no deberia quedar ninguna)
        const RpcHandler* prev_handler = std::exchange(l.handler, &handler);
        std::uint64_t* prev_rpcs = std::exchange(l.rpcs, &rpcs);
        l.init(&g_local_api, serial);  // registra sus CVars (RPC) y empieza la sesion de la API
        l.handler = prev_handler;
        l.rpcs = prev_rpcs;
        const int n = l.count();
        classes.clear();
        class_events.clear();
        class_orders.clear();
        for (int i = 0; i < n; ++i) {
            const char* name = l.name(i);
            classes.push_back(name != nullptr ? name : "");
            class_events.push_back(l.events != nullptr ? l.events(i) : ~0u);
            class_orders.push_back(l.order != nullptr ? l.order(i) : 0);
        }
        class_names = classes;
        local = true;
        return true;
    }

    // request() con la DLL en el mismo proceso: lo mismo que hace
    // CramionScriptHost con cada mensaje (ScriptHost.cpp), llamando directo.
    Outcome requestLocal(ipc::Op op, const proto::Writer& w, std::string& message, std::vector<std::uint8_t>* payload,
                         const RpcHandler& handler) {
        LocalScripts& l = localScripts();
        message.clear();
        if (payload != nullptr) payload->clear();
        if (l.library == nullptr) {
            message = "la DLL de scripts no esta cargada";
            return Outcome::HostDied;
        }
        ++requests;
        // Las RPC de la DLL van a este handler mientras dura (y se deja el anterior).
        struct Scope {
            LocalScripts& l;
            const RpcHandler* prev_handler;
            std::uint64_t* prev_rpcs;
            ~Scope() {
                l.handler = prev_handler;
                l.rpcs = prev_rpcs;
            }
        } scope{l, std::exchange(l.handler, &handler), std::exchange(l.rpcs, &rpcs)};
        proto::Reader r(w.bytes.data(), w.bytes.size());
        char error[2048];
        error[0] = 0;
        const auto find = [&](std::uint32_t id) -> void* {
            const auto it = l.instances.find(id);
            return it != l.instances.end() ? it->second : nullptr;
        };
        switch (op) {
            case ipc::Op::Create: {
                const std::uint32_t id = r.u32();
                const std::string cls = r.str();
                const std::uint64_t entity = r.u64();
                const std::string values = r.str();
                void* created = l.create(cls.c_str(), entity, values.c_str(), error, sizeof(error));
                if (created == nullptr) {
                    if (error[0] != 0) {
                        message = error;
                        return Outcome::ScriptError;
                    }
                    message = "no hay ninguna clase " + cls + " (CRAMION_SCRIPT)";
                    return Outcome::Missing;
                }
                l.instances[id] = created;
                return Outcome::Ok;
            }
            case ipc::Op::Destroy: {
                const auto it = l.instances.find(r.u32());
                if (it == l.instances.end()) return Outcome::Ok;
                void* instance = it->second;
                l.instances.erase(it);
                l.destroy(instance);
                return Outcome::Ok;
            }
            case ipc::Op::Call: {
                const std::uint32_t id = r.u32();
                const std::uint32_t event = r.u32();
                proto::EventArgs args{};
                if (const std::uint8_t* raw = r.bytes(sizeof(args))) std::memcpy(&args, raw, sizeof(args));
                void* instance = find(id);
                if (instance == nullptr) {
                    message = "no existe la instancia";
                    return Outcome::Missing;
                }
                if (l.call(instance, event, &args, error, sizeof(error)) != 0) {
                    message = error;
                    return Outcome::ScriptError;
                }
                return Outcome::Ok;
            }
            case ipc::Op::CallMany: {
                // Como callMany del proceso: tras fallar, las demas llamadas de esa
                // instancia en el lote se saltan; un id que ya no existe, tambien.
                std::vector<std::uint32_t> broken;
                proto::Writer failures;
                std::uint32_t failed = 0;
                const std::uint32_t n = r.u32();
                for (std::uint32_t i = 0; i < n && r.ok(); ++i) {
                    const std::uint32_t id = r.u32();
                    const std::uint32_t event = r.u32();
                    const std::uint8_t* raw = r.bytes(sizeof(proto::EventArgs));
                    if (raw == nullptr) break;
                    if (std::find(broken.begin(), broken.end(), id) != broken.end()) continue;
                    void* instance = find(id);
                    if (instance == nullptr) continue;
                    proto::EventArgs args{};
                    std::memcpy(&args, raw, sizeof(args));
                    error[0] = 0;
                    if (l.call(instance, event, &args, error, sizeof(error)) == 0) continue;
                    broken.push_back(id);
                    failures.u32(i).u32(static_cast<std::uint32_t>(ipc::Status::Exception)).str(error);
                    ++failed;
                }
                if (payload != nullptr) {
                    proto::Writer out;
                    out.u32(failed).raw(failures.bytes.data(), failures.bytes.size());
                    *payload = std::move(out.bytes);
                }
                return Outcome::Ok;
            }
            case ipc::Op::Callback: {
                const std::uint64_t id = r.u64();
                const std::string args = r.str();
                if (l.callback(id, args.c_str(), error, sizeof(error)) != 0) {
                    message = error;
                    return Outcome::ScriptError;
                }
                return Outcome::Ok;
            }
            case ipc::Op::Message: {
                const std::uint32_t id = r.u32();
                const std::string method = r.str();
                const std::string value = r.str();
                void* instance = find(id);
                if (instance == nullptr) {
                    message = "no existe la instancia";
                    return Outcome::Missing;
                }
                if (l.message != nullptr && l.message(instance, method.c_str(), value.c_str(), error, sizeof(error)) != 0) {
                    message = error;
                    return Outcome::ScriptError;
                }
                return Outcome::Ok;
            }
            case ipc::Op::Snapshot: {
                void* instance = find(r.u32());
                std::string text = "{}";
                Outcome result = Outcome::Ok;
                if (instance != nullptr && l.snapshot != nullptr) {
                    // Devuelve el tamano que hace falta: si no llega, otra vez (no
                    // vuelve a llamar a onBeforeReload).
                    std::vector<char> out(1 << 16);
                    for (int attempt = 0; attempt < 2; ++attempt) {
                        const int needed = l.snapshot(instance, out.data(), static_cast<int>(out.size()), error, sizeof(error));
                        if (needed <= static_cast<int>(out.size())) {
                            if (needed > 0) text = out.data();
                            break;
                        }
                        out.resize(static_cast<std::size_t>(needed) + 16);
                    }
                    if (error[0] != 0) {
                        message = error;
                        result = Outcome::ScriptError;
                    }
                }
                if (payload != nullptr) {
                    proto::Writer out;
                    out.str(text);
                    *payload = std::move(out.bytes);
                }
                return result;
            }
            case ipc::Op::Restore: {
                const std::uint32_t id = r.u32();
                const std::string state = r.str();
                void* instance = find(id);
                if (instance == nullptr) {
                    message = "no existe la instancia";
                    return Outcome::Missing;
                }
                if (l.restore != nullptr && l.restore(instance, state.c_str(), error, sizeof(error)) != 0) {
                    message = error;
                    return Outcome::ScriptError;
                }
                return Outcome::Ok;
            }
            case ipc::Op::Properties: {
                const std::uint32_t id = r.u32();
                const std::string set = r.str();
                void* instance = find(id);
                if (instance == nullptr || l.properties == nullptr) {
                    message = instance == nullptr ? "no existe la instancia" : "la DLL no tiene cramion_properties";
                    return Outcome::Missing;
                }
                std::string text = "{}";
                std::vector<char> out(1 << 14);
                const char* apply = set.empty() ? nullptr : set.c_str();
                for (int attempt = 0; attempt < 2; ++attempt) {
                    const int needed = l.properties(instance, apply, out.data(), static_cast<int>(out.size()), error, sizeof(error));
                    if (needed <= static_cast<int>(out.size())) {
                        if (needed > 0) text = out.data();
                        break;
                    }
                    apply = nullptr;
                    out.resize(static_cast<std::size_t>(needed) + 16);
                }
                if (payload != nullptr) {
                    proto::Writer reply_text;
                    reply_text.str(text);
                    *payload = std::move(reply_text.bytes);
                }
                if (error[0] != 0) {
                    message = error;
                    return Outcome::ScriptError;
                }
                return Outcome::Ok;
            }
            case ipc::Op::Quit:
                // Las instancias que queden se destruyen ya (aun con la API).
                l.destroyAll();
                return Outcome::Ok;
            default:
                message = "no disponible con los scripts en el mismo proceso";
                return Outcome::Missing;
        }
    }
};

std::atomic<std::uint32_t> g_next_serial{1};

}  // namespace

// -----------------------------------------------------------------------------
// Estado
// -----------------------------------------------------------------------------

struct CppScriptSystem::Impl {
    std::filesystem::path assets_root;
    std::filesystem::path build_folder;
    std::filesystem::path sdk_folder;
    std::filesystem::path host_exe;
    std::filesystem::path dll_path;
    bool prebuilt = false;
    bool in_process = false;  // setInProcess (y script.cpp.InProcess): la DLL en el juego
    physics::PhysicsSystem* physics = nullptr;
    int physics_listener = -1;
    const dm::Input* input = nullptr;
    ScriptSystem* api = nullptr;
    std::function<std::string(const Uuid&)> asset_path;
    std::vector<ScriptError> errors;
    std::vector<std::string> classes;

    // Compilacion en segundo plano.
    std::thread compile_thread;
    std::atomic<bool> compiling{false};
    std::mutex result_mutex;
    std::optional<CppCompileResult> pending_result;
    // Recarga rapida (3.1): cortar la compilacion, lo que lleva y la DLL que
    // una compilacion sin cambios dio por buena (y desde cuando: upToDate).
    std::atomic<bool> cancel_compile{false};
    cppbuild::Progress progress;
    // (Tambien de una sesion anterior: build.json guarda la hora y la firma.)
    std::mutex verified_mutex;
    std::filesystem::path verified_dll;
    std::filesystem::file_time_type verified_time{};
    std::string verified_files;  // fileListSignature de los .cpp y .h que vio (uno borrado: ya no esta al dia)
    // El nivel -O de la DLL del editor (build.json; -1 si no se sabe): con otro
    // nivel (modo Depurar, script.cpp.EditorOptimization) no esta al dia.
    std::atomic<int> dll_optimization{-1};
    // Inspector en vivo (3.1): lo ultimo leido de cada entidad y cuando.
    struct LiveRead {
        std::chrono::steady_clock::time_point time{};
        std::vector<CppScriptValue> values;
        bool valid = false;
    };
    std::unordered_map<entt::entity, LiveRead> live_reads;
    bool live_unsupported = false;  // la DLL cargada no tiene cramion_properties (SDK anterior)

    // Play.
    struct Instance {
        std::uint32_t id = 0;
        std::string cls;
        bool created = false;
        bool started = false;
        bool wanted = false;   // el script y su objeto estan activos (lo que deberia ver)
        bool enabled = false;  // ya se le llamo a onEnable (y aun no a onDisable)
        std::uint32_t events = ~0u;  // los que sobrescribe su clase (bit 1 << proto::Event), al crearla
        int order = 0;               // prioridad de su clase (orden de ejecucion; menor = antes)
    };
    HostProcess host;
    ecs::World* world = nullptr;
    bool playing = false;
    std::unordered_map<entt::entity, Instance> instances;
    std::vector<std::tuple<entt::entity, std::string, std::string>> net_vars;  // OnNetVar pendientes
    std::vector<std::tuple<entt::entity, std::string, std::string>> bt_messages;  // de los Behavior Trees
    std::unordered_set<entt::entity> faulted;
    std::vector<entt::entity> pending_destroy;
    std::vector<physics::PhysicsEvent> events;
    std::vector<std::pair<std::uint64_t, std::string>> callbacks;
    std::uint32_t next_id = 1;
    int restarts = 0;
    // Recarga en caliente: el estado de cada instancia hasta que se cree con la DLL nueva.
    struct ReloadState {
        std::string json;
        bool started = false;
        bool enabled = false;
    };
    std::unordered_map<entt::entity, ReloadState> reload_state;
    int reloads = 0;
    bool reload_warned = false;  // el aviso de las corrutinas, una vez por Play
    bool load_failed = false;
    std::uint64_t calls = 0;
    double frame_ms = 0.0;
    // script.cpp.Profile: ms por clase y por fase desde el ultimo informe.
    std::unordered_map<std::string, double> profile_ms;
    double profile_phase_ms[4] = {0.0, 0.0, 0.0, 0.0};  // sync, fisica+callbacks, eventos, resto
    int profile_frames = 0;
    double profile_rpcs = 0.0;  // NOCHE-PERF: llamadas a la API que esperan respuesta (por frame en el informe)
    std::chrono::steady_clock::time_point profile_since = std::chrono::steady_clock::now();
    float time = 0.0f;
    std::uint64_t frame = 0;
    float fixed_step = 1.0f / 60.0f;
    float last_delta = 0.0f;                // el delta del ultimo update (evento Frame)
    std::uint64_t sent_frame = 0;           // el frame del ultimo evento enviado a la DLL
    std::uint64_t update_frame_index = 0;   // gametime::frameIndex() del ultimo update
    int memory_listener = -1;
    // Lote de eventos de la fase en curso (Op::CallMany) y vectores que se
    // reutilizan cada frame (sin reservar memoria en el camino de juego).
    struct BatchCall {
        entt::entity h;
        std::uint32_t id;
        proto::Event event;
    };
    std::vector<BatchCall> batch;
    proto::Writer batch_message;
    std::vector<std::uint8_t> batch_reply;
    bool batch_supported = true;  // un proceso que no conoce CallMany: llamada a llamada
    std::uint64_t posted = 0;     // eventos enviados por post() (los no sobrescritos no cuentan)
    std::vector<entt::entity> live;     // liveHandles()
    std::vector<entt::entity> pending;  // sync()
    // Orden de ejecucion (ScriptOrder.h): lo leido de script.ExecutionOrder y un vector que se reutiliza.
    std::string order_text;
    std::uint64_t order_version = 0;  // version de script.ExecutionOrder ya leida
    bool order_read = false;
    std::unordered_map<std::string, int> order_overrides;
    std::vector<std::pair<ScriptOrderKey, entt::entity>> order_scratch;
    static constexpr std::size_t kBatchMax = 16384;  // ~1,3 MB por mensaje (el bloque es de 4 MB)
    // Vivo mientras exista este sistema: el sumidero de callbacks que se da a
    // ScriptSystem lo mira (puede durar mas o menos que nosotros).
    std::shared_ptr<int> alive = std::make_shared<int>(0);

    void error(const std::string& file, int line, const std::string& message) {
        errors.push_back(ScriptError{file, line, message});
        std::cerr << "[C++] " << (file.empty() ? "" : file + (line > 0 ? ":" + std::to_string(line) : "") + ": ") << message
                  << std::endl;
    }

    std::string entityName(entt::entity h) const {
        return world != nullptr && world->valid(h) ? world->wrap(h).name() : std::string("?");
    }

    // Recarga en caliente con pruebas (CramionTests) a medias: la corrutina de la
    // prueba no sobrevive al cambio de DLL, asi que la ejecucion se cierra como
    // fallida (y no queda esperando ni se da por buena). true si habia una a medias.
    bool abortRunningTests(const std::string& why) {
        if (api == nullptr) return false;
        const json reply = json::parse(api->bridgeCall(json{{"fn", "Test.results"}}.dump()), nullptr, false);
        if (!reply.is_object() || !reply.value("ok", false) || !reply.contains("result")) return false;
        const json& results = reply.at("result");
        if (!results.is_object() || results.value("done", true)) return false;
        const auto cases = results.find("cases");
        if (cases == results.end() || !cases->is_array() || cases->empty()) return false;
        api->bridgeCall(json{{"fn", "Test.check"}, {"args", json::array({false, why})}}.dump());
        api->bridgeCall(json{{"fn", "Test.done"}}.dump());
        return true;
    }

    void closeHost() {
        host.close();
        for (auto& [h, inst] : instances) inst.created = inst.started = inst.enabled = false;
        callbacks.clear();
        batch.clear();
        batch_supported = true;
        sent_frame = ~0ull;  // un proceso nuevo aun no sabe el frame (ensureFrame se lo manda)
    }
    // Tras cerrar el proceso para reiniciarlo (fallo o recarga): los callbacks de
    // C++ del motor ya no valen. No en closeHost(): stop() lo llama desde el
    // destructor, cuando `api` puede no existir ya.
    void hostRestarted() {
        if (api != nullptr) api->resetBridgeCallbacks();
    }

    RpcHandler handler() {
        return [this](proto::Rpc op, proto::Reader& r, proto::Writer& out) { handleRpc(op, r, out); };
    }

    bool launch() {
        std::string message;
        live_reads.clear();
        live_unsupported = false;
        // Juego exportado: la DLL en el mismo proceso; si no carga, el proceso aparte.
        if (in_process && g_in_process.get()) {
            if (host.launchLocal(dll_path, g_next_serial++, message, classes, handler())) {
                // NOCHE-PERF: que el log diga que modo se usa (A/B en el movil).
                static bool told = false;
                if (!told) std::cerr << "[C++] Scripts en el mismo proceso (" << utf8(dll_path.filename()) << ")" << std::endl;
                told = true;
                return true;
            }
            std::cerr << "[C++] Scripts en el mismo proceso: " << message << " (se usa " << utf8(host_exe.filename()) << ")"
                      << std::endl;
            message.clear();
        }
        if (!host.launch(host_exe, dll_path, g_next_serial++, message, classes, handler())) {
            error({}, 0, message);
            load_failed = true;
            return false;
        }
        return true;
    }

    // La prioridad de una clase: la de los ajustes del proyecto (script.ExecutionOrder)
    // o la de la clase (kExecutionOrder, de la ultima carga); 0 si ninguna la dice.
    int orderOf(const std::string& cls) {
        refreshOrders();
        return lookupOrder(cls);
    }

    // script.ExecutionOrder cambio (tambien en mitad del Play: la ventana de
    // Configuracion del motor o la consola): todas las instancias, tambien las
    // ya creadas, toman su prioridad nueva desde este frame.
    void refreshOrders() {
        const std::uint64_t version = g_execution_order.version();
        if (order_read && version == order_version) return;
        order_read = true;
        order_version = version;
        std::string text = g_execution_order.get();
        if (text == order_text) return;
        order_text = std::move(text);
        order_overrides = parseExecutionOrder(order_text);
        for (auto& [h, inst] : instances) inst.order = lookupOrder(inst.cls);
    }

    int lookupOrder(const std::string& cls) const {
        if (const auto it = order_overrides.find(cls); it != order_overrides.end()) return it->second;
        return classOrder(cls).value_or(0);
    }

    // kExecutionOrder de la clase en la ultima carga (con los nombres de esa
    // carga: tras compilar, `classes` ya es la lista nueva y las prioridades aun
    // las de la DLL anterior).
    std::optional<int> classOrder(const std::string& cls) const {
        for (std::size_t i = 0; i < host.class_names.size() && i < host.class_orders.size(); ++i) {
            if (host.class_names[i] == cls) return host.class_orders[i];
        }
        return std::nullopt;
    }

    // Ordena instancias por prioridad de su clase y despues por creacion (su id
    // crece con cada instancia nueva). Sin script.cpp.StableOrder, como estaban.
    void sortByOrder(std::vector<entt::entity>& handles) {
        if (!g_stable_order.get() || handles.size() < 2) return;
        order_scratch.clear();
        for (const entt::entity h : handles) {
            const auto it = instances.find(h);
            ScriptOrderKey key;
            if (it != instances.end()) key = ScriptOrderKey{it->second.order, it->second.id};
            order_scratch.emplace_back(key, h);
        }
        std::stable_sort(order_scratch.begin(), order_scratch.end(),
                         [](const auto& a, const auto& b) { return a.first < b.first; });
        for (std::size_t i = 0; i < handles.size(); ++i) handles[i] = order_scratch[i].second;
    }

    // Los eventos que sobrescribe una clase (de la ultima carga; todos si no se sabe).
    std::uint32_t eventsOf(const std::string& cls) const {
        if (!g_skip_empty.get()) return ~0u;
        for (std::size_t i = 0; i < host.class_names.size() && i < host.class_events.size(); ++i) {
            if (host.class_names[i] == cls) return host.class_events[i];
        }
        return ~0u;
    }

    // false: la clase no sobrescribe ese evento y no hace falta enviarlo. Time
    // (solo el tiempo) y los que no conoce el SDK se envian siempre.
    static bool wants(const Instance& inst, proto::Event event) {
        const auto i = static_cast<std::uint32_t>(event);
        return i >= static_cast<std::uint32_t>(proto::Event::Time) || ((inst.events >> i) & 1u) != 0;
    }

    Outcome request(ipc::Op op, const proto::Writer& w, std::string& message, std::vector<std::uint8_t>* payload = nullptr) {
        return host.request(op, w, message, payload, 0, handler());
    }

    bool callEvent(entt::entity h, Instance& inst, proto::Event event, const proto::EventArgs& args) {
        if (!wants(inst, event)) return true;  // metodo vacio (el de Script): nada que llamar
        sent_frame = args.frame;
        proto::Writer w;
        w.u32(inst.id).u32(static_cast<std::uint32_t>(event)).raw(&args, sizeof(args));
        std::string message;
        const Outcome o = request(ipc::Op::Call, w, message);
        if (o == Outcome::Ok) return true;
        // Un fallo de hardware en una corrutina: se desactiva su duena (que
        // puede ser esta misma, si la empezo aqui: entonces esta llamada fallo).
        if (o == Outcome::ScriptError && host.fault_owner != 0) {
            faultOwner(host.fault_owner, message);
            return !faulted.contains(h);
        }
        fault(h, inst, eventName(event), o, message);
        return false;
    }

    // Culpa a la instancia con ese id (la duena de una corrutina que fallo);
    // si ya no esta, solo el error (quien recibio el evento Time no tiene la culpa).
    void faultOwner(std::uint32_t id, const std::string& message) {
        for (auto& [h, inst] : instances) {
            if (inst.id != id || !inst.created) continue;
            if (!faulted.contains(h)) fault(h, inst, "una corrutina o un invoke", Outcome::ScriptError, message);
            return;
        }
        error({}, 0, "una corrutina o un invoke: " + message);
    }

    static const char* eventName(proto::Event e) {
        switch (e) {
            case proto::Event::Awake: return "awake()";
            case proto::Event::Start: return "start()";
            case proto::Event::Update: return "update()";
            case proto::Event::FixedUpdate: return "fixedUpdate()";
            case proto::Event::LateUpdate: return "lateUpdate()";
            case proto::Event::Destroy: return "onDestroy()";
            case proto::Event::CollisionEnter: return "onCollisionEnter()";
            case proto::Event::CollisionStay: return "onCollisionStay()";
            case proto::Event::CollisionExit: return "onCollisionExit()";
            case proto::Event::TriggerEnter: return "onTriggerEnter()";
            case proto::Event::TriggerStay: return "onTriggerStay()";
            case proto::Event::TriggerExit: return "onTriggerExit()";
            case proto::Event::Enable: return "onEnable()";
            case proto::Event::Disable: return "onDisable()";
            case proto::Event::Time: return "Time (fin de frame)";
            case proto::Event::Frame: return "Frame (antes de un callback o un mensaje)";
            default: return "?";
        }
    }

    // El archivo y la linea que da el proceso ("... (Jugador.cpp:12)").
    void reportFault(const std::string& what, const std::string& message) {
        static const std::regex where(R"(\(([^():]+\.(?:cpp|h|hpp|cc|cxx)):(\d+)\))");
        std::smatch m;
        std::string file;
        int line = 0;
        if (std::regex_search(message, m, where)) {
            const std::string name = m[1];
            line = lineNumber(m[2]);
            std::error_code ec;
            for (std::filesystem::recursive_directory_iterator it(assets_root, ec), end; !ec && it != end; it.increment(ec)) {
                if (it->is_regular_file(ec) && utf8(it->path().filename()) == name) {
                    file = generic(std::filesystem::relative(it->path(), assets_root, ec));
                    break;
                }
            }
            if (file.empty()) file = name;
        }
        error(file, line, what + ": " + message);
    }

    // Inspector en vivo: los Property<T> de una instancia como estan ahora
    // (antes se pone `set`, si no esta vacio), en el formato del Inspector.
    bool readLive(entt::entity h, Instance& inst, const std::string& set, LiveRead& out) {
        proto::Writer w;
        w.u32(inst.id).str(set);
        std::string message;
        std::vector<std::uint8_t> payload;
        const Outcome o = request(ipc::Op::Properties, w, message, &payload);
        if (o == Outcome::Missing) {
            // DLL de un SDK anterior (o un proceso que no conoce el mensaje): no se
            // pide mas hasta otra DLL. Una instancia que no esta solo es esta vez
            // (no apaga el Inspector en vivo de los demas objetos).
            if (message.find("no existe la instancia") == std::string::npos) live_unsupported = true;
            return false;
        }
        if (o == Outcome::ScriptError) {
            // (Solo al cambiar algo: leer cada 200 ms no llena la consola.)
            if (!set.empty() && !message.empty()) std::cerr << "[C++] Inspector en vivo: " << message << std::endl;
            return false;
        }
        if (o != Outcome::Ok) {
            fault(h, inst, "leer sus propiedades (Inspector en vivo)", o, message);
            return false;
        }
        std::string text;
        if (!payload.empty()) {
            proto::Reader r(payload.data(), payload.size());
            text = r.str();
        }
        const json props = json::parse(text, nullptr, false);
        if (!props.is_object()) return false;
        const auto uuid_of = [this](std::uint64_t id) {
            const ecs::Entity e = entity(id);
            return e.valid() ? e.uuid().toString() : std::string();
        };
        out.values.clear();
        for (auto it = props.begin(); it != props.end(); ++it) {
            out.values.push_back(CppScriptValue{it.key(), cppLiveValueToInspector(it.value().dump(), uuid_of)});
        }
        out.time = std::chrono::steady_clock::now();
        out.valid = true;
        return true;
    }

    void fault(entt::entity h, Instance& inst, const char* during, Outcome o, const std::string& message) {
        faulted.insert(h);
        const std::string who = inst.cls + " (" + entityName(h) + ") en " + during;
        if (o == Outcome::ScriptError || o == Outcome::Missing) {
            reportFault(who, message + "  -> script desactivado hasta el siguiente Play");
            proto::Writer w;
            w.u32(inst.id);
            std::string ignored;
            if (host.running() && inst.created) request(ipc::Op::Destroy, w, ignored);
            inst.created = false;
            inst.enabled = false;
            return;
        }
        reportFault(who, (o == Outcome::Timeout ? "" : "el proceso de scripts cayo: ") + message +
                             "  -> script desactivado; los demas scripts se reinician");
        closeHost();
        hostRestarted();
        ++restarts;
    }

    // --- RPC: lo que piden los scripts ---
    ecs::Entity entity(std::uint64_t id) const {
        const entt::entity h = entityOf(id);
        return world != nullptr && h != entt::null && world->registry().valid(h) ? world->wrap(h) : ecs::Entity{};
    }
    static void writeVec(proto::Writer& w, const Vec3& v) {
        const float f[3] = {v.x, v.y, v.z};
        w.vec3(f);
    }
    static Vec3 readVec(proto::Reader& r) {
        float f[3] = {0, 0, 0};
        r.vec3(f);
        return Vec3{f[0], f[1], f[2]};
    }

    float axis(const std::string& name_in) const {
        if (input == nullptr) return 0.0f;
        const std::string name = lower(name_in);
        const auto down = [&](dm::Key a, dm::Key b) { return input->isKeyDown(a) || input->isKeyDown(b); };
        if (name == "horizontal") {
            const float v = (down(dm::Key::D, dm::Key::Right) ? 1.0f : 0.0f) - (down(dm::Key::A, dm::Key::Left) ? 1.0f : 0.0f) +
                            input->virtualStickX() + input->gamepadAxis(dm::GamepadAxis::LeftX);
            return std::clamp(v, -1.0f, 1.0f);
        }
        if (name == "vertical") {
            const float v = (down(dm::Key::W, dm::Key::Up) ? 1.0f : 0.0f) - (down(dm::Key::S, dm::Key::Down) ? 1.0f : 0.0f) +
                            input->virtualStickY() + input->gamepadAxis(dm::GamepadAxis::LeftY);
            return std::clamp(v, -1.0f, 1.0f);
        }
        if (name == "mouse x") return input->mouseDeltaX();
        if (name == "mouse y") return -input->mouseDeltaY();
        if (name == "mouse scrollwheel") return input->scrollY();
        return 0.0f;
    }

    // Navega "a.b[2].c" dentro de un JSON.
    static json* walk(json& root, const std::string& path, bool create) {
        json* node = &root;
        std::size_t i = 0;
        while (i < path.size()) {
            if (path[i] == '.') {
                ++i;
                continue;
            }
            if (path[i] == '[') {
                const std::size_t close = path.find(']', i);
                if (close == std::string::npos) return nullptr;
                const int index = std::atoi(path.substr(i + 1, close - i - 1).c_str());
                if (!node->is_array() || index < 0 || static_cast<std::size_t>(index) >= node->size()) return nullptr;
                node = &(*node)[static_cast<std::size_t>(index)];
                i = close + 1;
                continue;
            }
            std::size_t end = path.find_first_of(".[", i);
            if (end == std::string::npos) end = path.size();
            const std::string key = path.substr(i, end - i);
            if (!node->is_object()) return nullptr;
            if (!node->contains(key)) {
                if (!create) return nullptr;
                (*node)[key] = nullptr;
            }
            node = &(*node)[key];
            i = end;
        }
        return node;
    }

    // Las referencias del Inspector a lo que entiende el script: entidades
    // ({"$uuid"} -> {"$e": id}) y assets (con su ruta).
    json resolveValue(const json& v) const {
        if (v.is_array()) {
            json out = json::array();
            for (const json& item : v) out.push_back(resolveValue(item));
            return out;
        }
        if (v.is_object()) {
            if (v.contains("$uuid") && v["$uuid"].is_string()) {
                const ecs::Entity e = world != nullptr ? world->find(Uuid::parse(v["$uuid"].get<std::string>())) : ecs::Entity{};
                return json{{"$e", e.valid() ? idOf(e.handle()) : 0}};
            }
            if (v.contains("uuid") && v["uuid"].is_string() && v.size() <= 2) {
                const std::string uuid = v["uuid"].get<std::string>();
                const std::string path = asset_path ? asset_path(Uuid::parse(uuid)) : std::string();
                return json{{"uuid", uuid}, {"path", path}};
            }
        }
        return v;
    }

    // Al reves, para setComponent/setField: lo que manda el SDK a lo que lee
    // la reflexion. Un Vec3 ({"$v": [x, y, z]}) pasa a [x, y, z] (los Vec2 y
    // Vec3 de los componentes son listas: antes el campo se ignoraba sin
    // aviso, p. ej. setComponent("UIText", {{"color", Vec3{...}}})) y una
    // entidad ({"$e": id}) a su UUID (el "target" de un UIButton).
    void componentValue(json& v) {
        if (v.is_array()) {
            for (json& item : v) componentValue(item);
            return;
        }
        if (!v.is_object()) return;
        if (v.size() == 1 && v.contains("$v") && v["$v"].is_array()) {
            json list = v["$v"];
            v = std::move(list);
            return;
        }
        if (v.size() == 1 && v.contains("$e") && v["$e"].is_number_unsigned()) {
            const ecs::Entity e = entity(v["$e"].get<std::uint64_t>());
            v = e.valid() ? json(e.uuid().toString()) : json(std::string());
            return;
        }
        for (auto it = v.begin(); it != v.end(); ++it) componentValue(it.value());
    }

    // Ninguna excepcion (json, componentes...) sale de aqui: tumbaria el motor
    // por una llamada mala de un script. La respuesta queda vacia (el script lee
    // ceros y textos vacios) y se avisa en la consola.
    void handleRpc(proto::Rpc op, proto::Reader& r, proto::Writer& out) {
        try {
            handleRpcUnchecked(op, r, out);
        } catch (const std::exception& e) {
            out.bytes.clear();
            std::cerr << "[C++] llamada " << static_cast<int>(op) << " al motor fallida: " << e.what() << std::endl;
        } catch (...) {
            out.bytes.clear();
            std::cerr << "[C++] llamada " << static_cast<int>(op) << " al motor fallida" << std::endl;
        }
    }

    void handleRpcUnchecked(proto::Rpc op, proto::Reader& r, proto::Writer& out) {
        // CRAMION_CPP_TRACE=1: cada llamada de los scripts en la consola (depurar).
        static const bool trace = std::getenv("CRAMION_CPP_TRACE") != nullptr;
        if (trace) std::cerr << "[C++ rpc] " << static_cast<int>(op) << " (" << r.remaining() << " bytes)" << std::endl;
        if (world == nullptr) return;
        ecs::World& w = *world;
        ++calls;
        switch (op) {
            case proto::Rpc::Log: {
                const std::uint32_t level = r.u32();
                const std::string text = r.str();
                (level >= 1 ? std::cerr : std::cout) << "[C++] " << (level == 1 ? "Aviso: " : (level >= 2 ? "Error: " : ""))
                                                      << text << std::endl;
                break;
            }
            case proto::Rpc::Batch: {
                const std::uint32_t n = r.u32();
                proto::Writer ignored;
                for (std::uint32_t i = 0; i < n && r.ok(); ++i) {
                    const auto sub_op = static_cast<proto::Rpc>(r.u32());
                    const std::uint32_t size = r.u32();
                    const std::uint8_t* data = r.bytes(size);
                    if (data == nullptr) break;
                    proto::Reader sub(data, size);
                    if (sub_op != proto::Rpc::Batch) handleRpc(sub_op, sub, ignored);
                }
                --calls;
                break;
            }
            case proto::Rpc::Api:
            case proto::Rpc::ApiSend: {
                const std::string request = r.str();
                const std::string reply = api != nullptr ? api->bridgeCall(request)
                                                         : std::string(R"j({"ok":false,"error":"sin API: el juego no esta en marcha"})j");
                if (op == proto::Rpc::Api) {
                    out.str(reply);
                } else if (reply.find("\"ok\":false") != std::string::npos) {
                    std::cerr << "[C++] Api::send: " << reply << std::endl;
                }
                break;
            }
            // La API por indice y en binario (NativeApi::bridgeBinary). Sin
            // juego en marcha: ApiResolve sin respuesta (el SDK usa el JSON,
            // que da el error de siempre) y ApiCall con el error.
            case proto::Rpc::ApiResolve:
            case proto::Rpc::ApiCall:
            case proto::Rpc::ApiCallSend: {
                const std::size_t size = r.remaining();
                const std::uint8_t* data = r.bytes(size);
                if (api == nullptr || !api->running()) {
                    if (op == proto::Rpc::ApiCall) out.u32(static_cast<std::uint32_t>(proto::ApiStatus::Error)).str("el juego no esta en marcha");
                    break;
                }
                using Bridge = scripting::api::NativeApi::BridgeOp;
                const Bridge kind = op == proto::Rpc::ApiResolve ? Bridge::Resolve : (op == proto::Rpc::ApiCall ? Bridge::Call : Bridge::Send);
                const std::string warning = api->nativeApi().bridgeBinary(kind, data, size, out.bytes);
                if (!warning.empty()) std::cerr << "[C++] " << warning << std::endl;
                break;
            }
            // Scene::setTransforms y Entity::setQuaternion (van en el lote).
            case proto::Rpc::SetTransforms: {
                const std::uint32_t n = r.u32();
                const std::uint32_t mask = r.u32();
                const auto finite = [](const Vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); };
                for (std::uint32_t i = 0; i < n && r.ok(); ++i) {
                    ecs::Entity e = entity(r.u64());
                    const Vec3 p = (mask & proto::TransformPosition) != 0 ? readVec(r) : Vec3{};
                    core::Quat q{};
                    if ((mask & proto::TransformRotation) != 0) {
                        q.x = r.f32();
                        q.y = r.f32();
                        q.z = r.f32();
                        q.w = r.f32();
                    }
                    const Vec3 s = (mask & proto::TransformScale) != 0 ? readVec(r) : Vec3{};
                    if (!e.valid() || !r.ok()) continue;
                    const bool has_q = (mask & proto::TransformRotation) != 0 && std::isfinite(q.x) && std::isfinite(q.y) &&
                                       std::isfinite(q.z) && std::isfinite(q.w) && (q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w) > 1e-12f;
                    const bool has_p = (mask & proto::TransformPosition) != 0 && finite(p);
                    const bool has_s = (mask & proto::TransformScale) != 0 && finite(s);
                    const bool local = (mask & proto::TransformLocalPosition) != 0;
                    // Las tres en local: una sola escritura (una marca de sucio).
                    if (has_p && has_q && has_s && local) {
                        e.setLocalTrs(p, core::normalize(q), s);
                        continue;
                    }
                    if (has_q) e.setLocalRotation(core::normalize(q));
                    if (has_s) e.setLocalScale(s);
                    if (has_p) local ? e.setLocalPosition(p) : e.setWorldPosition(p);
                }
                break;
            }
            case proto::Rpc::GetPositions: {
                const std::uint32_t n = r.u32();
                for (std::uint32_t i = 0; i < n && r.ok(); ++i) {
                    const ecs::Entity e = entity(r.u64());
                    writeVec(out, e.valid() ? e.worldPosition() : Vec3{});
                }
                break;
            }
            case proto::Rpc::SetPositions: {
                const std::uint32_t n = r.u32();
                for (std::uint32_t i = 0; i < n && r.ok(); ++i) {
                    ecs::Entity e = entity(r.u64());
                    const Vec3 p = readVec(r);
                    if (e.valid() && std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z)) e.setWorldPosition(p);
                }
                break;
            }
            case proto::Rpc::FindEntity: out.u64(idOf(w.findByName(r.str()).handle())); break;
            case proto::Rpc::FindWithTag: {
                const std::string tag = r.str();
                std::uint64_t found = 0;
                w.forEachDepthFirst([&](ecs::Entity e) {
                    if (found == 0 && e.tag() == tag) found = idOf(e.handle());
                });
                out.u64(found);
                break;
            }
            case proto::Rpc::CreateEntity: out.u64(idOf(w.create(r.str()).handle())); break;
            case proto::Rpc::Destroy: {
                // Por el mismo camino que Entity:destroy (hooks de los modulos y
                // onDestroy con el objeto aun valido); sin ScriptSystem, el propio.
                const ecs::Entity e = entity(r.u64());
                if (!e.valid()) break;
                if (api != nullptr && api->running()) {
                    api->destroyLater(e);
                } else {
                    pending_destroy.push_back(e.handle());
                }
                break;
            }
            case proto::Rpc::Valid: out.u32(entity(r.u64()).valid() ? 1 : 0); break;
            case proto::Rpc::GetName: {
                const ecs::Entity e = entity(r.u64());
                out.str(e.valid() ? e.name() : std::string());
                break;
            }
            case proto::Rpc::SetName: {
                ecs::Entity e = entity(r.u64());
                const std::string n = r.str();
                if (e.valid()) e.setName(n);
                break;
            }
            case proto::Rpc::GetTag: {
                const ecs::Entity e = entity(r.u64());
                out.str(e.valid() ? e.tag() : std::string());
                break;
            }
            case proto::Rpc::GetVec: {
                const ecs::Entity e = entity(r.u64());
                const auto which = static_cast<proto::VecGet>(r.u32());
                Vec3 v{};
                if (e.valid()) {
                    switch (which) {
                        case proto::VecGet::WorldPosition: v = e.worldPosition(); break;
                        case proto::VecGet::LocalPosition: v = e.localPosition(); break;
                        case proto::VecGet::Euler: v = e.localEulerDegrees(); break;
                        case proto::VecGet::Scale: v = e.localScale(); break;
                        case proto::VecGet::Forward: v = e.forward(); break;
                        case proto::VecGet::Right: v = e.right(); break;
                        case proto::VecGet::Up: v = e.up(); break;
                        case proto::VecGet::Velocity: v = physics != nullptr ? physics->linearVelocity(e) : Vec3{}; break;
                        case proto::VecGet::AngularVelocity: v = physics != nullptr ? physics->angularVelocity(e) : Vec3{}; break;
                    }
                }
                writeVec(out, v);
                break;
            }
            case proto::Rpc::SetVec: {
                ecs::Entity e = entity(r.u64());
                const auto which = static_cast<proto::VecSet>(r.u32());
                const Vec3 v = readVec(r);
                if (!e.valid() || !std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z)) break;
                switch (which) {
                    case proto::VecSet::WorldPosition: e.setWorldPosition(v); break;
                    case proto::VecSet::LocalPosition: e.setLocalPosition(v); break;
                    case proto::VecSet::Euler: e.setLocalEulerDegrees(v); break;
                    case proto::VecSet::Scale: e.setLocalScale(v); break;
                    case proto::VecSet::Velocity:
                        if (physics != nullptr) physics->setLinearVelocity(e, v);
                        break;
                    case proto::VecSet::AngularVelocity:
                        if (physics != nullptr) physics->setAngularVelocity(e, v);
                        break;
                    case proto::VecSet::Translate: e.setWorldPosition(e.worldPosition() + v); break;
                    case proto::VecSet::Rotate: e.setLocalEulerDegrees(e.localEulerDegrees() + v); break;
                    case proto::VecSet::LookAt: {
                        const Vec3 d = v - e.worldPosition();
                        const float len = core::length(d);
                        if (len < 1e-5f) break;
                        const Vec3 dir = d * (1.0f / len);
                        constexpr float kDeg = 57.2957795f;
                        e.setLocalEulerDegrees(Vec3{std::asin(std::clamp(dir.y, -1.0f, 1.0f)) * kDeg, std::atan2(-dir.x, -dir.z) * kDeg, 0.0f});
                        break;
                    }
                }
                break;
            }
            case proto::Rpc::GetActive: {
                const ecs::Entity e = entity(r.u64());
                out.u32(e.valid() && e.activeSelf() ? 1 : 0);
                break;
            }
            case proto::Rpc::SetActive: {
                ecs::Entity e = entity(r.u64());
                const bool on = r.u32() != 0;
                if (e.valid()) e.setActive(on);
                break;
            }
            case proto::Rpc::Parent: {
                const ecs::Entity e = entity(r.u64());
                out.u64(e.valid() ? idOf(e.parent().handle()) : 0);
                break;
            }
            case proto::Rpc::HasComponent:
            case proto::Rpc::AddComponent: {
                ecs::Entity e = entity(r.u64());
                const std::string type = r.str();
                const ecs::ComponentType* t = ecs::ComponentRegistry::instance().find(type);
                bool ok = false;
                if (e.valid() && t != nullptr) {
                    if (op == proto::Rpc::AddComponent && !t->has(w, e.handle()) && t->addable) t->add(w, e.handle());
                    ok = t->has(w, e.handle());
                }
                out.u32(ok ? 1 : 0);
                break;
            }
            case proto::Rpc::GetComponent: {
                ecs::Entity e = entity(r.u64());
                const std::string type = r.str();
                const ecs::ComponentType* t = ecs::ComponentRegistry::instance().find(type);
                out.str(e.valid() && t != nullptr && t->has(w, e.handle()) ? ecs::componentToJson(w, e, type) : std::string());
                break;
            }
            case proto::Rpc::SetComponent: {
                ecs::Entity e = entity(r.u64());
                const std::string type = r.str();
                std::string fields = r.str();
                if (fields.find("\"$") != std::string::npos) {  // Vec3 o entidades del SDK
                    json parsed = json::parse(fields, nullptr, false);
                    if (!parsed.is_discarded()) {
                        componentValue(parsed);
                        fields = parsed.dump();
                    }
                }
                std::string err;
                const bool ok = e.valid() && ecs::componentFromJson(w, e, type, fields, &err);
                if (!ok && !err.empty()) std::cerr << "[C++] setComponent(" << type << "): " << err << std::endl;
                out.u32(ok ? 1 : 0);
                break;
            }
            case proto::Rpc::GetField:
            case proto::Rpc::SetField: {
                ecs::Entity e = entity(r.u64());
                const std::string type = r.str();
                const std::string path = r.str();
                const std::string value = op == proto::Rpc::SetField ? r.str() : std::string();
                const ecs::ComponentType* t = ecs::ComponentRegistry::instance().find(type);
                if (!e.valid() || t == nullptr || !t->has(w, e.handle())) {
                    out.u32(0);
                    if (op == proto::Rpc::GetField) out.str({});
                    break;
                }
                json doc = json::parse(ecs::componentToJson(w, e, type), nullptr, false);
                json* node = doc.is_discarded() ? nullptr : walk(doc, path, op == proto::Rpc::SetField);
                if (op == proto::Rpc::GetField) {
                    out.u32(node != nullptr ? 1 : 0);
                    out.str(node != nullptr ? node->dump() : std::string());
                    break;
                }
                bool ok = false;
                if (node != nullptr) {
                    json parsed = json::parse(value, nullptr, false);
                    const json* vec = !parsed.is_discarded() && parsed.is_object() ? &parsed : nullptr;
                    if (vec != nullptr) {
                        const auto v = vec->find("$v");
                        vec = v != vec->end() ? &*v : nullptr;
                    }
                    if (vec != nullptr && node->is_object()) {
                        // Vec3 del script -> {x, y, z} del componente (solo si son 3 numeros).
                        const bool vec3 = vec->is_array() && vec->size() >= 3 && (*vec)[0].is_number() &&
                                          (*vec)[1].is_number() && (*vec)[2].is_number();
                        if (!vec3) {
                            out.u32(0);
                            break;
                        }
                        (*node)["x"] = (*vec)[0];
                        (*node)["y"] = (*vec)[1];
                        (*node)["z"] = (*vec)[2];
                    } else {
                        // Vec3 -> lista (Vec2/Vec3 de la reflexion), entidad -> UUID.
                        if (!parsed.is_discarded()) componentValue(parsed);
                        *node = parsed.is_discarded() ? json(value) : parsed;
                    }
                    ok = ecs::componentFromJson(w, e, type, doc.dump());
                }
                out.u32(ok ? 1 : 0);
                break;
            }
            case proto::Rpc::Key: {
                const dm::Key key = keyByName(r.str());
                const std::uint32_t mode = r.u32();
                bool v = false;
                if (input != nullptr && static_cast<int>(key) != 0) {
                    v = mode == 0 ? input->isKeyDown(key) : (mode == 1 ? input->isKeyPressed(key) : input->isKeyReleased(key));
                }
                out.u32(v ? 1 : 0);
                break;
            }
            case proto::Rpc::MouseButton: {
                const auto button = static_cast<dm::MouseButton>(std::min<std::uint32_t>(r.u32(), 4));
                const std::uint32_t mode = r.u32();
                bool v = false;
                if (input != nullptr) {
                    v = mode == 0 ? input->isMouseButtonDown(button)
                                  : (mode == 1 ? input->isMouseButtonPressed(button) : input->isMouseButtonReleased(button));
                }
                out.u32(v ? 1 : 0);
                break;
            }
            case proto::Rpc::Axis: out.f32(axis(r.str())); break;
            case proto::Rpc::Mouse:
                out.f32(input != nullptr ? input->mouseX() : 0.0f)
                    .f32(input != nullptr ? input->mouseY() : 0.0f)
                    .f32(input != nullptr ? input->mouseDeltaX() : 0.0f)
                    .f32(input != nullptr ? input->mouseDeltaY() : 0.0f)
                    .f32(input != nullptr ? input->scrollY() : 0.0f);
                break;
            case proto::Rpc::Raycast: {
                const Vec3 origin = readVec(r);
                const Vec3 dir = readVec(r);
                const float max = r.f32();
                const ecs::Entity ignore = entity(r.u64());
                physics::RaycastHit hit;
                physics::QueryFilter filter;
                filter.ignore = ignore;
                const bool touched = physics != nullptr && physics->raycast(origin, dir, max, hit, filter);
                out.u32(touched ? 1 : 0);
                if (touched) {
                    out.u64(idOf(hit.entity.handle()));
                    writeVec(out, hit.point);
                    writeVec(out, hit.normal);
                    out.f32(hit.distance);
                }
                break;
            }
            case proto::Rpc::CharMove: {
                ecs::Entity e = entity(r.u64());
                const Vec3 d = readVec(r);
                out.u32(e.valid() && physics != nullptr ? physics->moveCharacter(w, e, d) : 0);
                break;
            }
            case proto::Rpc::CharGrounded: {
                const ecs::Entity e = entity(r.u64());
                out.u32(e.valid() && physics != nullptr && physics->characterState(e).grounded ? 1 : 0);
                break;
            }
            case proto::Rpc::CharInput: {
                const ecs::Entity e = entity(r.u64());
                const Vec3 d = readVec(r);
                const bool run = r.u32() != 0;
                if (e.valid() && physics != nullptr) physics->setCharacterInput(e, d, run);
                break;
            }
            case proto::Rpc::CharJump: {
                const ecs::Entity e = entity(r.u64());
                const float height = r.f32();
                out.u32(e.valid() && physics != nullptr && physics->characterJump(e, height) ? 1 : 0);
                break;
            }
            case proto::Rpc::CharCrouch: {
                const ecs::Entity e = entity(r.u64());
                const bool on = r.u32() != 0;
                if (e.valid() && physics != nullptr) physics->setCharacterCrouch(e, on);
                break;
            }
            case proto::Rpc::AddForce: {
                const ecs::Entity e = entity(r.u64());
                const Vec3 f = readVec(r);
                const std::uint32_t mode = r.u32();
                if (!e.valid() || physics == nullptr) break;
                if (physics->isCharacter(e)) {
                    physics->addCharacterVelocity(e, f);
                } else {
                    physics->addForce(e, f, static_cast<physics::ForceMode>(std::min<std::uint32_t>(mode, 3)));
                }
                break;
            }
            case proto::Rpc::CVarGet: {
                const cvar::CVarBase* c = cvar::Registry::instance().find(r.str());
                out.u32(c != nullptr ? 1 : 0).str(c != nullptr ? c->toString() : std::string());
                break;
            }
            case proto::Rpc::CVarSet: {
                const std::string name = r.str();
                const std::string value = r.str();
                std::string err;
                const bool ok = cvar::Registry::instance().set(name, value, &err);
                out.u32(ok ? 1 : 0).str(err);
                break;
            }
            case proto::Rpc::CVarRegister: {
                const std::string name = r.str();
                const std::uint32_t type = r.u32();
                const std::string def = r.str();
                const std::string desc = r.str();
                const std::uint32_t flags = r.u32();
                const cvar::CVarBase* c = cvar::Registry::instance().createDynamic(
                    name, static_cast<cvar::Type>(std::min<std::uint32_t>(type, 3)), def, desc,
                    (flags & (cvar::ReadOnly | cvar::Saved | cvar::Cheat)) | cvar::Script);
                out.u32(c != nullptr ? 1 : 0);
                break;
            }
            default: break;
        }
    }

    // --- Ciclo de vida ---
    proto::EventArgs args(float dt) const {
        proto::EventArgs a{};
        a.delta_time = dt;
        a.time = time;
        a.fixed_delta = fixed_step;
        a.frame = frame;
        return a;
    }

    // Crea las instancias que falten, destruye las que sobren y avisa de los
    // cambios de estado. Desactivar el script (enabled) o su objeto llama a
    // onDisable() y la instancia sigue viva (pool de objetos: minions,
    // proyectiles...); reactivarlo llama a onEnable(). Solo destruir el objeto,
    // quitar el componente o cambiar de clase la destruye (onDisable si estaba
    // activa + onDestroy). Una instancia se crea la primera vez que esta activa:
    // awake, onEnable y, en el siguiente update, start. false si no hay proceso.
    bool sync(ecs::World& w) {
        auto& registry = w.registry();
        for (auto it = instances.begin(); it != instances.end();) {
            const entt::entity h = it->first;
            const CppScript* s = registry.valid(h) ? registry.try_get<CppScript>(h) : nullptr;
            if (s != nullptr && s->class_name == it->second.cls && !faulted.contains(h)) {
                ++it;
                continue;
            }
            retire(h);  // no toca el mapa (solo los valores)
            reload_state.erase(h);
            it = instances.erase(it);
        }
        // Lo que deberia estar activo: un activeInHierarchy() por script, solo si
        // el componente esta activado.
        bool any = false;
        // La vista de EnTT va del ultimo componente anadido al primero: al reves,
        // las instancias nuevas reciben su id (el orden de creacion del orden de
        // ejecucion) en el orden en que se anadieron sus scripts.
        pending.clear();
        for (const entt::entity h : registry.view<CppScript>()) pending.push_back(h);
        for (auto ph = pending.rbegin(); ph != pending.rend(); ++ph) {
            const entt::entity h = *ph;
            const CppScript& s = registry.get<CppScript>(h);
            if (s.class_name.empty() || faulted.contains(h)) continue;
            const bool active = s.enabled && w.wrap(h).activeInHierarchy();
            auto it = instances.find(h);
            if (it == instances.end()) {
                if (!active) continue;  // se crea al activarse
                Instance inst;
                inst.id = next_id++;
                inst.cls = s.class_name;
                it = instances.emplace(h, std::move(inst)).first;
            }
            it->second.wanted = active;
            any = any || active;
        }
        if (!host.running()) {
            if (!any) return false;
            if (load_failed || restarts > g_max_restarts.get()) return false;
            if (!launch()) return false;
        }
        pending.clear();
        for (auto& [h, inst] : instances) {
            if (!inst.created && inst.wanted) {
                inst.order = orderOf(inst.cls);
                pending.push_back(h);
            }
        }
        sortByOrder(pending);  // awake en el orden de ejecucion
        for (const entt::entity h : pending) {
            auto it = instances.find(h);
            if (it == instances.end() || !host.running()) break;
            Instance& inst = it->second;
            const CppScript& s = registry.get<CppScript>(h);
            json values = json::object();
            for (const CppScriptValue& v : s.values) {
                const json parsed = json::parse(v.json, nullptr, false);
                values[v.name] = parsed.is_discarded() ? json(v.json) : resolveValue(parsed);
            }
            proto::Writer msg;
            msg.u32(inst.id).str(inst.cls).u64(idOf(h)).str(values.dump());
            inst.events = eventsOf(inst.cls);
            inst.order = orderOf(inst.cls);
            std::string message;
            const Outcome o = request(ipc::Op::Create, msg, message);
            if (o != Outcome::Ok) {
                if (o == Outcome::Missing) {
                    std::string known;
                    for (const std::string& c : classes) known += (known.empty() ? "" : ", ") + c;
                    message += known.empty() ? " (la DLL no tiene clases)" : " (hay: " + known + ")";
                }
                fault(h, inst, "crear", o, message);
                continue;
            }
            inst.created = true;
            // Recarga en caliente: el estado de antes en vez de awake()/start().
            // Si estaba desactivada al guardar, ahora recibe onEnable (abajo).
            const auto saved = reload_state.find(h);
            if (saved != reload_state.end()) {
                const bool was_started = saved->second.started;
                const bool was_enabled = saved->second.enabled;
                proto::Writer restore;
                restore.u32(inst.id).str(saved->second.json);
                reload_state.erase(saved);
                // El proceso nuevo aun no sabe el frame ni el tiempo (Time::frameCount()
                // a 0): onAfterReload suele volver a lanzar corrutinas e invoke, que
                // cuentan desde el frame en que empiezan (nextFrame no sigue en este).
                ensureFrame(h);
                if (!host.running() || !inst.created) continue;
                std::string restore_message;
                const Outcome ro = request(ipc::Op::Restore, restore, restore_message);
                if (ro != Outcome::Ok) {
                    fault(h, inst, "onAfterReload()", ro, restore_message);
                    continue;
                }
                inst.started = was_started;
                inst.enabled = was_enabled;
                continue;
            }
            callEvent(h, inst, proto::Event::Awake, args(0.0f));
        }
        // onEnable / onDisable: tras awake y antes de start (que va en update).
        pending.clear();
        for (auto& [h, inst] : instances) {
            if (inst.created && inst.wanted != inst.enabled) pending.push_back(h);
        }
        sortByOrder(pending);
        for (const entt::entity h : pending) {
            auto it = instances.find(h);
            if (it == instances.end() || !host.running()) break;
            Instance& inst = it->second;
            if (!inst.created || inst.wanted == inst.enabled || faulted.contains(h)) continue;
            inst.enabled = inst.wanted;
            callEvent(h, inst, inst.enabled ? proto::Event::Enable : proto::Event::Disable, args(0.0f));
        }
        return host.running();
    }

    // Fin de una instancia: onDisable (si estaba activa), onDestroy y se borra
    // del proceso. Busca la instancia en cada paso: el script puede fallar en
    // medio (fault() la da por borrada o reinicia el proceso).
    void retire(entt::entity h) {
        auto it = instances.find(h);
        if (it == instances.end() || !it->second.created || !host.running() || faulted.contains(h)) return;
        if (it->second.enabled) {
            it->second.enabled = false;
            callEvent(h, it->second, proto::Event::Disable, args(0.0f));
            it = instances.find(h);
            if (it == instances.end() || !it->second.created || !host.running()) return;
        }
        callEvent(h, it->second, proto::Event::Destroy, args(0.0f));
        it = instances.find(h);
        if (it == instances.end() || !it->second.created || !host.running()) return;
        proto::Writer msg;
        msg.u32(it->second.id);
        std::string ignored;
        request(ipc::Op::Destroy, msg, ignored);
        it->second.created = false;
    }

    // Las instancias vivas (creadas y sin fallo), en un vector que se reutiliza.
    // Quien lo recorre vuelve a buscar cada una: un fallo cambia su estado.
    const std::vector<entt::entity>& liveHandles() {
        live.clear();
        if (!g_stable_order.get()) {
            for (const auto& [h, inst] : instances) {
                if (inst.created && !faulted.contains(h)) live.push_back(h);
            }
            return live;
        }
        // Orden de ejecucion (prioridad y creacion), con la clave a mano: sin
        // volver a buscar cada instancia (esto va cada frame).
        order_scratch.clear();
        for (const auto& [h, inst] : instances) {
            if (inst.created && !faulted.contains(h)) order_scratch.emplace_back(ScriptOrderKey{inst.order, inst.id}, h);
        }
        std::sort(order_scratch.begin(), order_scratch.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        for (const auto& [key, h] : order_scratch) live.push_back(h);
        return live;
    }

    // Un evento a la fase en curso: va al lote (Op::CallMany, sale con
    // runBatch o al llenarse) o, con script.cpp.BatchCalls = false, al momento.
    void post(entt::entity h, const Instance& inst, proto::Event event, const proto::EventArgs& a) {
        if (!wants(inst, event)) return;  // la clase no lo sobrescribe: ni lote ni viaje
        ++posted;
        sent_frame = a.frame;
        if (g_profile.get()) {
            auto it = instances.find(h);
            if (it == instances.end() || !it->second.created) return;
            const std::string cls = it->second.cls;
            const auto t = std::chrono::steady_clock::now();
            callEvent(h, it->second, event, a);
            profile_ms[cls] += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
            return;
        }
        if (!g_batch_calls.get() || !batch_supported) {
            auto it = instances.find(h);
            if (it != instances.end() && it->second.created) callEvent(h, it->second, event, a);
            return;
        }
        if (batch.empty()) {
            batch_message.bytes.clear();
            batch_message.u32(0);  // n, al enviar
        }
        batch.push_back(BatchCall{h, inst.id, event});
        batch_message.u32(inst.id).u32(static_cast<std::uint32_t>(event)).raw(&a, sizeof(a));
        if (batch.size() >= kBatchMax) runBatch();
    }

    // Envia el lote en un solo viaje y reparte los fallos a su instancia (como
    // si cada evento hubiera ido solo: el script fallido se desactiva y, si el
    // proceso cae o se corta, se culpa al que estaba en curso).
    void runBatch() {
        if (batch.empty()) return;
        const auto n = static_cast<std::uint32_t>(batch.size());
        std::memcpy(batch_message.bytes.data(), &n, sizeof(n));
        std::string message;
        batch_reply.clear();
        const Outcome o = request(ipc::Op::CallMany, batch_message, message, &batch_reply);
        if (o == Outcome::Ok) {
            proto::Reader r(batch_reply.data(), batch_reply.size());
            const std::uint32_t failed = r.u32();
            for (std::uint32_t i = 0; i < failed && r.ok(); ++i) {
                const std::uint32_t index = r.u32();
                const auto status = static_cast<ipc::Status>(r.u32());
                const std::string text = r.str();
                const std::uint32_t owner = status == ipc::Status::CrashOwner ? r.u32() : 0;
                if (!r.ok() || index >= batch.size()) break;
                // Un fallo de hardware en una corrutina de otra instancia: se desactiva su duena.
                if (owner != 0) {
                    faultOwner(owner, text.empty() ? std::string("fallo de hardware") : text);
                    continue;
                }
                failCall(batch[index], status == ipc::Status::Missing ? Outcome::Missing : Outcome::ScriptError,
                         text.empty() ? std::string("fallo (sin detalle: demasiados fallos en el lote)") : text);
            }
        } else if (o == Outcome::HostDied || o == Outcome::Timeout) {
            const std::uint32_t at = host.progress();
            if (at > 0 && at <= batch.size()) {
                failCall(batch[at - 1], o, message);
            } else {
                reportFault("un lote de eventos", message + "  -> los scripts se reinician");
                closeHost();
                hostRestarted();
                ++restarts;
            }
        } else {
            // Un proceso que no conoce CallMany (otra version): cada evento por separado.
            batch_supported = false;
            std::vector<BatchCall> calls;
            calls.swap(batch);
            const std::size_t stride = 8 + sizeof(proto::EventArgs);
            for (std::size_t i = 0; i < calls.size() && host.running(); ++i) {
                auto it = instances.find(calls[i].h);
                if (it == instances.end() || it->second.id != calls[i].id || !it->second.created || faulted.contains(calls[i].h)) {
                    continue;
                }
                proto::EventArgs a{};
                std::memcpy(&a, batch_message.bytes.data() + 4 + i * stride + 8, sizeof(a));
                callEvent(calls[i].h, it->second, calls[i].event, a);
            }
        }
        batch.clear();
    }

    void failCall(const BatchCall call, Outcome o, const std::string& message) {  // copia: fault() puede vaciar el lote
        auto it = instances.find(call.h);
        if (it != instances.end() && it->second.id == call.id && !faulted.contains(call.h)) {
            fault(call.h, it->second, eventName(call.event), o, message);
            return;
        }
        // La instancia ya no esta (se destruyo durante el lote): solo el proceso.
        if (o == Outcome::HostDied || o == Outcome::Timeout) {
            reportFault(std::string("un evento ") + eventName(call.event), message + "  -> los scripts se reinician");
            closeHost();
            hostRestarted();
            ++restarts;
        } else {
            error({}, 0, std::string(eventName(call.event)) + ": " + message);
        }
    }

    void dispatchPhysics() {
        std::vector<physics::PhysicsEvent> list;
        list.swap(events);
        for (const physics::PhysicsEvent& ev : list) {
            proto::Event kind = proto::Event::CollisionEnter;
            switch (ev.type) {
                case physics::PhysicsEventType::CollisionEnter: kind = proto::Event::CollisionEnter; break;
                case physics::PhysicsEventType::CollisionStay: kind = proto::Event::CollisionStay; break;
                case physics::PhysicsEventType::CollisionExit: kind = proto::Event::CollisionExit; break;
                case physics::PhysicsEventType::TriggerEnter: kind = proto::Event::TriggerEnter; break;
                case physics::PhysicsEventType::TriggerStay: kind = proto::Event::TriggerStay; break;
                case physics::PhysicsEventType::TriggerExit: kind = proto::Event::TriggerExit; break;
                default: continue;
            }
            for (int side = 0; side < 2; ++side) {
                const physics::PhysicsEvent e = side == 0 ? ev : ev.flipped();
                auto it = instances.find(e.a.handle());
                if (it == instances.end() || !it->second.created || !it->second.started || !it->second.enabled ||
                    faulted.contains(e.a.handle()) || !host.running()) {
                    continue;
                }
                proto::EventArgs a = args(0.0f);
                a.other = idOf(e.b.handle());
                const float p[3] = {e.point.x, e.point.y, e.point.z};
                const float n[3] = {e.normal.x, e.normal.y, e.normal.z};
                const float v[3] = {e.relative_velocity.x, e.relative_velocity.y, e.relative_velocity.z};
                std::memcpy(a.point, p, sizeof(p));
                std::memcpy(a.normal, n, sizeof(n));
                std::memcpy(a.relative_velocity, v, sizeof(v));
                post(e.a.handle(), it->second, kind, a);
            }
        }
        runBatch();
    }

    // Antes de un callback o un mensaje: si la DLL aun tiene el frame anterior
    // (no le llego ningun evento de este), un evento Frame con el actual. Asi
    // una corrutina que empieza o espera ahi (nextFrame, invoke) no se reanuda
    // en el Time de este mismo frame. Fuera de update() (otro sistema manda un
    // mensaje antes que los scripts de C++ en el bucle), el frame que empieza.
    // `target`: a quien se envia (cualquiera viva si no se dice).
    void ensureFrame(entt::entity target = entt::null) {
        if (!host.running()) return;
        const std::uint64_t f = gametime::frameIndex() != update_frame_index ? frame + 1 : frame;
        if (sent_frame == f) return;
        auto it = target != entt::null ? instances.find(target) : instances.end();
        if (it == instances.end() || !it->second.created || faulted.contains(it->first)) {
            for (it = instances.begin(); it != instances.end(); ++it) {
                if (it->second.created && !faulted.contains(it->first)) break;
            }
        }
        if (it == instances.end()) return;
        proto::EventArgs a = args(last_delta);
        a.frame = f;
        callEvent(it->first, it->second, proto::Event::Frame, a);
    }

    // Los callbacks que la API llamo (botones, red, acciones...).
    void dispatchCallbacks() {
        std::vector<std::pair<std::uint64_t, std::string>> list;
        list.swap(callbacks);
        if (!list.empty()) ensureFrame();
        for (const auto& [id, args_json] : list) {
            // De un proceso anterior (el SDK guarda el proceso en 31 bits: el 63 es de kLocalCallbackBase).
            if ((id >> 32) != (host.serial & 0x7FFFFFFFu) || !host.running()) continue;
            proto::Writer w;
            w.u64(id).str(args_json);
            std::string message;
            const Outcome o = request(ipc::Op::Callback, w, message);
            if (o == Outcome::ScriptError && host.fault_owner != 0) {
                // Un fallo de hardware en una corrutina que empezo el callback: se desactiva su duena.
                faultOwner(host.fault_owner, "callback: " + message);
            } else if (o == Outcome::ScriptError) {
                error({}, 0, "callback: " + message);
            } else if (o == Outcome::HostDied || o == Outcome::Timeout) {
                reportFault("un callback", message + "  -> los scripts se reinician");
                closeHost();
                hostRestarted();
                ++restarts;
                return;
            }
        }
    }

    template <typename Fn>
    void forEachLive(Fn&& fn) {
        std::vector<entt::entity> handles;
        for (const auto& [h, inst] : instances) handles.push_back(h);
        sortByOrder(handles);
        for (const entt::entity h : handles) {
            if (!host.running()) return;
            auto it = instances.find(h);
            if (it == instances.end() || !it->second.created || faulted.contains(h)) continue;
            fn(h, it->second);
        }
    }

    // onDestroy de la instancia del objeto mientras aun es valido (justo antes
    // de borrarlo); sync() ya no la encuentra al frame siguiente.
    void destroyInstance(entt::entity h) {
        if (!instances.contains(h)) return;
        if (playing) retire(h);  // onDisable (si estaba activa) + onDestroy
        instances.erase(h);
        reload_state.erase(h);
    }

    void flushDestroys(ecs::World& w) {
        std::vector<entt::entity> queue;
        queue.swap(pending_destroy);  // onDestroy puede pedir mas (van al frame siguiente)
        for (const entt::entity handle : queue) {
            if (!w.registry().valid(handle)) continue;
            std::vector<entt::entity> stack{handle};
            while (!stack.empty()) {
                const entt::entity h = stack.back();
                stack.pop_back();
                destroyInstance(h);
                if (!w.registry().valid(h)) continue;
                for (const entt::entity c : w.wrap(h).children()) stack.push_back(c);
            }
            if (w.registry().valid(handle)) w.destroy(w.wrap(handle));
        }
    }

    // Compila los scripts con CppBuild (un objeto por .cpp, cache, en paralelo):
    // la DLL del editor (editor = true: en build_folder, con su nivel -O, y la
    // cargada no se borra) o la del juego exportado (-O2 en su carpeta, sin
    // tocar nada del editor). Lo llama el hilo de compilacion (o exportar).
    CppCompileResult buildScripts(const std::filesystem::path& out_folder, int optimization, bool editor,
                                  bool portable_paths = false) {
        CppCompileResult result;
        result.optimization = optimization;
        const auto t0 = std::chrono::steady_clock::now();
        const auto started = std::filesystem::file_time_type::clock::now();
        const std::vector<std::filesystem::path> sources = sourcesIn(assets_root, false);
        if (sources.empty()) {
            result.ok = true;
            result.nothing_to_compile = true;
            return result;
        }
        std::string kind;
        const std::string compiler = CppScriptSystem::findCompiler(&kind);
        result.compiler = kind;
        if (compiler.empty()) {
#if defined(_WIN32)
            result.errors.push_back({{}, 0,
                                     "no hay compilador de C++: falta toolchain/ junto al editor (o instala LLVM o Visual Studio "
                                     "con C++, o pon la ruta en la CVar script.cpp.Compiler)"});
#else
            result.errors.push_back({{}, 0,
                                     "no hay compilador de C++: falta toolchain/ junto al editor (o instala clang++ o g++, "
                                     "o pon la ruta en la CVar script.cpp.Compiler)"});
#endif
            return result;
        }
        cppbuild::Request request;
        request.compiler = compiler;
        request.kind = kind;
        request.assets_root = assets_root;
        request.sdk_folder = sdk_folder;
        request.sources = sources;
        const std::vector<std::filesystem::path> all_files = sourcesIn(assets_root, true);
        for (const std::filesystem::path& f : all_files) {
            const std::string ext = lower(utf8(f.extension()));
            if (ext == ".h" || ext == ".hpp") request.headers.push_back(f);
        }
        request.obj_root = build_folder / "obj";
        const auto stamp = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        request.output = out_folder / ("scripts_" + std::to_string(stamp) + kLibraryExt);
        request.optimization = optimization;
        // El editor optimizado, con la depuracion solo de lineas (~30% menos de CPU y ~40% menos de
        // memoria por archivo); -O0 (modo Depurar) y el juego exportado, completa (como antes).
        request.line_tables_only = editor && optimization > 0;
        request.portable_paths = portable_paths;
        request.incremental = g_incremental.get();
        request.pch = g_pch.get();
        request.jobs = g_jobs.get();
        // La DLL cargada (en Play o en el proceso de describir) no se borra al limpiar.
        const std::filesystem::path current = dll_path;
        if (editor && !current.empty()) request.keep.push_back(current);
        // Exportar no se cancela (ni pisa lo que ensena el editor de la suya).
        std::atomic<bool> no_cancel{false};
        cppbuild::Progress export_progress;
        request.cancel = editor ? &cancel_compile : &no_cancel;
        request.progress = editor ? &progress : &export_progress;
        const cppbuild::Result built = cppbuild::build(request);
        result.log = built.log;
        result.compiled = built.compiled;
        result.reused = built.reused;
        result.jobs = built.jobs;
        result.config = built.config;
        result.cancelled = built.cancelled || built.timed_out;
        collectCompileErrors(built.log, assets_root, result.errors);
        result.ok = built.ok;
        if (!result.ok && !result.cancelled && result.errors.empty()) {
            const std::string why = built.log.empty() ? std::string("sin salida") : built.log.substr(0, 600);
            result.errors.push_back({{}, 0, "el compilador fallo: " + why});
        }
        if (built.timed_out) result.errors.push_back({{}, 0, "la compilacion tardo demasiado y se corto"});
        if (result.ok) {
            result.dll = built.output;
            std::error_code ec;
            // Nada cambio y es la DLL que ya tiene el editor: ni describir ni recargar.
            result.unchanged = editor && !built.linked && !current.empty() && std::filesystem::equivalent(built.output, current, ec);
            if (!result.unchanged) {
                // Las clases y sus propiedades (para el Inspector).
                std::string message;
                if (!describe(result.dll, result.classes, message) && !message.empty()) {
                    result.errors.push_back({{}, 0, "describir los scripts: " + message});
                }
                if (editor) saveSchema(result.classes);
            }
            if (editor) {
                const std::string signature = fileListSignature(all_files, assets_root);
                {
                    std::lock_guard lock(verified_mutex);
                    verified_dll = result.dll;
                    verified_time = started;
                    verified_files = signature;
                }
                // La DLL, con que nivel se hizo y desde cuando vale (setBuildFolder lo
                // lee al abrir el proyecto: la DLL puede no ser la mas nueva de la
                // carpeta si se reutilizo una anterior, y lo guardado mientras
                // compilaba no entro en ella aunque sea anterior a la DLL).
                std::ofstream(build_folder / "build.json", std::ios::binary | std::ios::trunc)
                    << json{{"dll", utf8(result.dll.filename())},
                            {"optimization", optimization},
                            {"config", result.config},
                            {"started", static_cast<std::int64_t>(started.time_since_epoch().count())},
                            {"files", signature}}
                           .dump(1);
            }
        }
        result.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        return result;
    }

    // Las clases y propiedades de una DLL, en un proceso aparte (los
    // constructores son codigo del usuario: si fallan, no pasa nada aqui).
    bool describe(const std::filesystem::path& dll, std::vector<CppClassInfo>& out, std::string& message) const {
        HostProcess temp;
        std::vector<std::string> names;
        // Solo los mensajes; lo demas se contesta vacio (no hay juego).
        const RpcHandler quiet = [](proto::Rpc op, proto::Reader& r, proto::Writer& reply) {
            if (op == proto::Rpc::Log) {
                r.u32();
                std::cout << "[C++] " << r.str() << std::endl;
            } else if (op == proto::Rpc::Api) {
                reply.str(R"({"ok":false,"error":"el juego no esta en marcha"})");
            }
        };
        if (!temp.launch(host_exe, dll, g_next_serial++, message, names, quiet)) return false;
        // La prioridad de cada clase (kExecutionOrder) llega con la carga: asi
        // el editor la ensena antes de Play.
        const std::vector<std::string> order_names = temp.class_names;
        const std::vector<int> orders = temp.class_orders;
        std::vector<std::uint8_t> payload;
        const Outcome o = temp.request(ipc::Op::Describe, proto::Writer{}, message, &payload, std::max(g_timeout_ms.get(), 10000), quiet);
        std::string text;
        if (!payload.empty()) {
            proto::Reader r(payload.data(), payload.size());
            text = r.str();
        }
        proto::Writer quit;
        std::string ignored;
        if (temp.running()) temp.request(ipc::Op::Quit, quit, ignored, nullptr, 2000, quiet);
        temp.close();
        out = parseSchema(text, assets_root);
        for (CppClassInfo& c : out) {
            for (std::size_t i = 0; i < order_names.size() && i < orders.size(); ++i) {
                if (order_names[i] == c.name) c.execution_order = orders[i];
            }
        }
        return o == Outcome::Ok || !out.empty();
    }

    void saveSchema(const std::vector<CppClassInfo>& list) const {
        json j = json::array();
        for (const CppClassInfo& c : list) {
            json props = json::array();
            for (const CppPropertyInfo& p : c.properties) {
                json opts = json::array();
                for (const std::string& o : p.options) opts.push_back(o);
                props.push_back(json{{"name", p.name}, {"label", p.label}, {"tooltip", p.tooltip}, {"header", p.header},
                                     {"kind", p.kind}, {"element", p.element}, {"type", p.type}, {"has_range", p.has_range},
                                     {"min", p.min}, {"max", p.max}, {"options", opts},
                                     {"default", json::parse(p.default_json, nullptr, false)}});
            }
            json entry{{"class", c.name}, {"file", c.file}, {"properties", props}};
            if (c.execution_order) entry["order"] = *c.execution_order;
            j.push_back(std::move(entry));
        }
        std::error_code ec;
        std::filesystem::create_directories(build_folder, ec);
        std::ofstream(build_folder / "schema.json", std::ios::binary) << j.dump(1);
    }
};

// -----------------------------------------------------------------------------
// CppScriptSystem
// -----------------------------------------------------------------------------

CppScriptSystem::CppScriptSystem() : impl_(std::make_unique<Impl>()) {
    registerCppScriptComponents();
    impl_->host_exe = exeFolder() / kHostName;
    impl_->sdk_folder = exeFolder() / "sdk";
    impl_->memory_listener = g_memory_mb.onChanged([this](cvar::CVarBase&) { impl_->host.applyMemoryLimit(); });
}

CppScriptSystem::~CppScriptSystem() {
    stop();
    // Una compilacion en marcha se corta (antes se esperaba a que acabara: minutos al cerrar el editor).
    impl_->cancel_compile = true;
    if (impl_->compile_thread.joinable()) impl_->compile_thread.join();
    g_memory_mb.removeCallback(impl_->memory_listener);
    setPhysics(nullptr);
    impl_->api = nullptr;  // sin tocarlo: puede que ya no exista (el sumidero mira `alive`)
}

void CppScriptSystem::setAssetsRoot(const std::filesystem::path& folder) { impl_->assets_root = folder; }

void CppScriptSystem::setBuildFolder(const std::filesystem::path& folder) {
    impl_->build_folder = folder;
    impl_->prebuilt = false;
    std::error_code ec;
    // build.json (3.1): la DLL de la ultima compilacion del editor, su nivel -O
    // y desde cuando vale (la hora a la que empezo y la firma de los archivos).
    std::string named_dll;
    json info = json::object();
    {
        std::ifstream build(folder / "build.json", std::ios::binary);
        std::stringstream text;
        text << build.rdbuf();
        info = json::parse(text.str(), nullptr, false);
        if (!info.is_object()) info = json::object();
        if (const auto it = info.find("dll"); it != info.end() && it->is_string()) named_dll = it->get<std::string>();
    }
    impl_->dll_path.clear();
    // Esa DLL si sigue ahi: con la cache, una compilacion sin cambios puede
    // volver a una DLL anterior (otro nivel -O y vuelta), que entonces no es la
    // mas nueva de la carpeta.
    if (!named_dll.empty()) {
        const std::filesystem::path candidate = folder / fromUtf8(named_dll);
        if (candidate.extension() == kLibraryExt && std::filesystem::is_regular_file(candidate, ec)) impl_->dll_path = candidate;
    }
    if (impl_->dll_path.empty()) {
        // Sin build.json (antes de la 3.1) o sin su DLL: la mas nueva.
        std::filesystem::file_time_type newest{};
        for (std::filesystem::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
            if (it->path().extension() != kLibraryExt) continue;
            const auto t = it->last_write_time(ec);
            if (impl_->dll_path.empty() || t > newest) {
                newest = t;
                impl_->dll_path = it->path();
            }
        }
    }
    // El nivel -O de esa DLL: con otro, upToDate pide compilar. Y desde cuando
    // vale: lo guardado mientras se compilaba (aunque sea anterior a la DLL) o
    // un archivo borrado con el editor cerrado no estan en ella.
    impl_->dll_optimization = -1;
    {
        std::lock_guard lock(impl_->verified_mutex);
        impl_->verified_dll.clear();
        impl_->verified_files.clear();
        if (!impl_->dll_path.empty() && named_dll == utf8(impl_->dll_path.filename())) {
            if (const auto it = info.find("optimization"); it != info.end() && it->is_number_integer()) impl_->dll_optimization = it->get<int>();
            const auto started = info.find("started");
            const auto files = info.find("files");
            if (started != info.end() && started->is_number_integer() && files != info.end() && files->is_string()) {
                impl_->verified_dll = impl_->dll_path;
                impl_->verified_time =
                    std::filesystem::file_time_type(std::filesystem::file_time_type::duration(started->get<std::int64_t>()));
                impl_->verified_files = files->get<std::string>();
            }
        }
    }
    // Las clases de la ultima compilacion (sin tener que describir otra vez).
    std::ifstream in(folder / "schema.json", std::ios::binary);
    if (in) {
        std::stringstream s;
        s << in.rdbuf();
        classStore() = parseSchema(s.str(), impl_->assets_root);
        impl_->classes.clear();
        for (const CppClassInfo& c : classStore()) impl_->classes.push_back(c.name);
    } else {
        classStore().clear();
    }
}

void CppScriptSystem::setSdkFolder(const std::filesystem::path& folder) { impl_->sdk_folder = folder; }
void CppScriptSystem::setHostExecutable(const std::filesystem::path& exe) { impl_->host_exe = exe; }
void CppScriptSystem::setInput(const dm::Input* input) { impl_->input = input; }
void CppScriptSystem::setAssetPathResolver(std::function<std::string(const Uuid&)> resolver) { impl_->asset_path = std::move(resolver); }

void CppScriptSystem::setPhysics(physics::PhysicsSystem* physics) {
    if (impl_->physics != nullptr && impl_->physics_listener >= 0) impl_->physics->removeListener(impl_->physics_listener);
    impl_->physics = physics;
    impl_->physics_listener = -1;
    if (physics != nullptr) {
        impl_->physics_listener = physics->addListener([this](const physics::PhysicsEvent& e) {
            if (impl_->playing) impl_->events.push_back(e);
        });
    }
}

void CppScriptSystem::setScriptSystem(ScriptSystem* scripts) {
    impl_->api = scripts;
    if (scripts != nullptr) {
        std::weak_ptr<int> alive = impl_->alive;
        Impl* d = impl_.get();
        scripts->setBridgeCallbackSink([alive, d](std::uint64_t id, const std::string& args) {
            if (!alive.expired()) d->callbacks.emplace_back(id, args);
        });
        // Variables de red (OnNetVar): se guardan y se entregan en el siguiente update.
        scripts->setNetVarListener([alive, d](ecs::Entity e, const std::string& key, const std::string& value) {
            if (!alive.expired()) d->net_vars.emplace_back(e.handle(), key, value);
        });
        // Mensajes de los Behavior Trees (Send Message / Run Script): onMessage.
        scripts->setMessageListener([alive, d](ecs::Entity e, const std::string& method, const std::string& value) {
            if (!alive.expired()) d->bt_messages.emplace_back(e.handle(), method, value);
        });
        // Objetos que se destruyen (Entity:destroy, Scene.destroy, Entity::destroy
        // de C++...): onDestroy ahora, con el objeto aun valido.
        scripts->setDestroyListener([alive, d](ecs::Entity e) {
            if (!alive.expired() && d->playing) d->destroyInstance(e.handle());
        });
    }
}

void CppScriptSystem::setToolchainRoot(const std::filesystem::path& folder) { g_toolchain_override = folder; }

std::string CppScriptSystem::findCompiler(std::string* kind) {
#if defined(_WIN32)
    const std::string chosen = g_compiler.get();
    if (!chosen.empty()) {
        const std::string l = lower(chosen);
        if (kind != nullptr) *kind = l.find("cl.exe") != std::string::npos && l.find("clang") == std::string::npos ? "MSVC" : "clang++";
        return chosen;
    }
    std::error_code ec;
    const std::filesystem::path bundled = toolchainRoot() / "bin" / "clang++.exe";
    if (std::filesystem::exists(bundled, ec)) {
        if (kind != nullptr) *kind = "clang (incluido)";
        return utf8(bundled);
    }
    wchar_t env[MAX_PATH];
    if (GetEnvironmentVariableW(L"CRAMION_CXX", env, MAX_PATH) > 0) {
        if (kind != nullptr) *kind = "clang++";
        return utf8(std::filesystem::path(env));
    }
    std::filesystem::path clang = searchPath(L"clang++.exe");
    if (clang.empty() && std::filesystem::exists("C:/Program Files/LLVM/bin/clang++.exe", ec)) clang = "C:/Program Files/LLVM/bin/clang++.exe";
    if (!clang.empty()) {
        if (kind != nullptr) *kind = "clang++";
        return utf8(clang);
    }
    const std::filesystem::path vcvars = findVcVars();
    if (!vcvars.empty()) {
        if (kind != nullptr) *kind = "MSVC";
        return utf8(vcvars);
    }
#else
    const std::string chosen = g_compiler.get();
    if (!chosen.empty()) {
        // ("clang++" tambien contiene "g++": sin esto, un clang elegido a mano iba como g++, sin PCH.)
        const std::string l = lower(chosen);
        if (kind != nullptr) *kind = l.find("g++") != std::string::npos && l.find("clang") == std::string::npos ? "g++" : "clang++";
        return chosen;
    }
    std::error_code ec;
    const std::filesystem::path bundled = toolchainRoot() / "bin" / "clang++";
    if (std::filesystem::exists(bundled, ec)) {
        if (kind != nullptr) *kind = "clang (incluido)";
        return utf8(bundled);
    }
    if (const char* env = std::getenv("CRAMION_CXX"); env != nullptr && *env != '\0') {
        const std::string l = lower(env);
        if (kind != nullptr) *kind = l.find("g++") != std::string::npos && l.find("clang") == std::string::npos ? "g++" : "clang++";
        return env;
    }
    const std::filesystem::path clang = searchLlvmTool("clang++");
    if (!clang.empty()) {
        if (kind != nullptr) *kind = "clang++";
        return utf8(clang);
    }
    const std::filesystem::path gcc = searchPath("g++");
    if (!gcc.empty()) {
        if (kind != nullptr) *kind = "g++";
        return utf8(gcc);
    }
#endif
    return {};
}

std::filesystem::path CppScriptSystem::findClangd() {
#if defined(_WIN32)
    std::error_code ec;
    const std::filesystem::path bundled = toolchainRoot() / "bin" / "clangd.exe";
    if (std::filesystem::exists(bundled, ec)) return bundled;
    std::filesystem::path found = searchPath(L"clangd.exe");
    if (found.empty() && std::filesystem::exists("C:/Program Files/LLVM/bin/clangd.exe", ec)) found = "C:/Program Files/LLVM/bin/clangd.exe";
    return found;
#else
    std::error_code ec;
    const std::filesystem::path bundled = toolchainRoot() / "bin" / "clangd";
    if (std::filesystem::exists(bundled, ec)) return bundled;
    return searchLlvmTool("clangd");
#endif
}

std::filesystem::path CppScriptSystem::findClangFormat() {
#if defined(_WIN32)
    std::error_code ec;
    const std::filesystem::path bundled = toolchainRoot() / "bin" / "clang-format.exe";
    if (std::filesystem::exists(bundled, ec)) return bundled;
    std::filesystem::path found = searchPath(L"clang-format.exe");
    if (found.empty() && std::filesystem::exists("C:/Program Files/LLVM/bin/clang-format.exe", ec)) found = "C:/Program Files/LLVM/bin/clang-format.exe";
    return found;
#else
    std::error_code ec;
    const std::filesystem::path bundled = toolchainRoot() / "bin" / "clang-format";
    if (std::filesystem::exists(bundled, ec)) return bundled;
    return searchLlvmTool("clang-format");
#endif
}

bool CppScriptSystem::formatSource(const std::string& text, const std::filesystem::path& file, const std::string& style,
                                   std::string& out, int* cursor, std::string* error) {
    const std::filesystem::path exe = findClangFormat();
    if (exe.empty()) {
        if (error != nullptr) *error = std::string("no hay clang-format (falta toolchain/bin/clang-format") + kExeExt + ")";
        return false;
    }
    // El texto va por un archivo temporal (la salida es el texto formateado).
    std::error_code ec;
    static std::atomic<int> counter{0};
#if defined(_WIN32)
    const unsigned long pid = GetCurrentProcessId();
#else
    const unsigned long pid = static_cast<unsigned long>(getpid());
#endif
    const std::filesystem::path temp = std::filesystem::temp_directory_path(ec) /
                                       ("cramion_format_" + std::to_string(pid) + "_" + std::to_string(counter++) + ".cpp");
    {
        std::ofstream o(temp, std::ios::binary);
        o << text;
    }
    std::string output;
#if defined(_WIN32)
    std::wstring style_arg;
    for (const char c : style) style_arg += (c == '"') ? L'\'' : static_cast<wchar_t>(static_cast<unsigned char>(c));
    std::wstring cmd = L"\"" + exe.wstring() + L"\" --style=\"" + style_arg + L"\" --fallback-style=LLVM --assume-filename=\"" +
                       file.wstring() + L"\"";
    if (cursor != nullptr) cmd += L" --cursor=" + std::to_wstring(std::max(*cursor, 0));
    cmd += L" \"" + temp.wstring() + L"\"";
    const int code = runProcess(cmd, output, 20000);
#else
    std::vector<std::string> cmd{utf8(exe), "--style=" + style, "--fallback-style=LLVM", "--assume-filename=" + utf8(file)};
    if (cursor != nullptr) cmd.push_back("--cursor=" + std::to_string(std::max(*cursor, 0)));
    cmd.push_back(utf8(temp));
    const int code = runProcess(cmd, output, 20000);
#endif
    std::filesystem::remove(temp, ec);
    if (code != 0) {
        if (error != nullptr) *error = output.substr(0, 2000);
        return false;
    }
    // Con --cursor la primera linea es JSON: { "Cursor": N, ... }
    if (cursor != nullptr) {
        const std::size_t nl = output.find('\n');
        if (nl == std::string::npos) {
            if (error != nullptr) *error = "salida de clang-format sin cursor";
            return false;
        }
        const json head = json::parse(output.substr(0, nl), nullptr, false);
        if (!head.is_discarded() && head.contains("Cursor")) *cursor = head["Cursor"].get<int>();
        output.erase(0, nl + 1);
    }
    out = std::move(output);
    return true;
}

std::vector<std::string> CppScriptSystem::compileArguments(const std::filesystem::path& source) const {
    std::string kind;
    std::string compiler = findCompiler(&kind);
    if (compiler.empty() || kind == "MSVC") {
        // clangd con el clang incluido si lo hay; si no, sus banderas basicas.
        compiler = "clang++";
    }
    std::vector<std::string> args{generic(fromUtf8(compiler))};
#if defined(_WIN32)
    if (kind == "clang (incluido)") args.push_back("--target=x86_64-w64-mingw32");
#endif
    args.insert(args.end(), {"-std=c++20", "-DCRAMION_CPP_SCRIPT", "-I" + generic(impl_->sdk_folder), "-I" + generic(impl_->assets_root)});
    // Las cabeceras (.h) son de C++ (clang las tomaria por C).
    const std::string ext = lower(utf8(source.extension()));
    if (ext == ".h" || ext == ".hpp") args.insert(args.end(), {"-x", "c++-header"});
    args.insert(args.end(), {"-c", generic(source)});
    return args;
}

void CppScriptSystem::writeCompileCommands() const {
    if (impl_->assets_root.empty()) return;
    json list = json::array();
    std::vector<std::filesystem::path> files = sourcesIn(impl_->assets_root, true);
    for (const auto& f : files) {
        list.push_back(json{{"directory", generic(impl_->assets_root)}, {"file", generic(f)}, {"arguments", compileArguments(f)}});
    }
    // Uno de ejemplo (un .cpp nuevo aun sin guardar tambien tiene las rutas).
    if (files.empty()) {
        const auto f = impl_->assets_root / "Scripts" / "Nuevo.cpp";
        list.push_back(json{{"directory", generic(impl_->assets_root)}, {"file", generic(f)}, {"arguments", compileArguments(f)}});
    }
    const std::string text = list.dump(1);
    const std::filesystem::path out = impl_->assets_root.parent_path() / "compile_commands.json";
    std::ifstream in(out, std::ios::binary);
    std::stringstream old;
    old << in.rdbuf();
    if (in && old.str() == text) return;
    in.close();
    std::ofstream(out, std::ios::binary) << text;
}

bool CppScriptSystem::hasSources() const { return !impl_->assets_root.empty() && !sourcesIn(impl_->assets_root, false).empty(); }

std::vector<std::filesystem::path> CppScriptSystem::sources() const {
    return impl_->assets_root.empty() ? std::vector<std::filesystem::path>{} : sourcesIn(impl_->assets_root, false);
}

const std::filesystem::path& CppScriptSystem::sdkFolder() const { return impl_->sdk_folder; }

std::filesystem::file_time_type CppScriptSystem::newestSourceTime() const {
    std::filesystem::file_time_type newest{};
    if (impl_->assets_root.empty()) return newest;
    std::error_code ec;
    // Es la firma de "algo cambio" (el editor no repite una compilacion que
    // fallo igual): la fecha mas nueva y, en ticks de mas, cuantos archivos
    // hay y un hash de sus rutas, para que borrar uno, anadir uno con fecha
    // vieja o renombrar uno (no cambia ninguna fecha) tambien cuente. (Solo
    // se compara con la anterior: los ticks de mas no importan.)
    long long files = 0;
    std::uint64_t names = 1469598103934665603ull;  // FNV-1a
    for (const auto& p : sourcesIn(impl_->assets_root, true)) {
        newest = std::max(newest, std::filesystem::last_write_time(p, ec));
        ++files;
        for (const char c : generic(p)) names = (names ^ static_cast<unsigned char>(c)) * 1099511628211ull;
        names = (names ^ 0xffu) * 1099511628211ull;  // separador
    }
    // (El numero de archivos va en los 16 bits bajos: anadir o borrar uno siempre cambia la firma.)
    return newest + std::filesystem::file_time_type::duration(files + static_cast<long long>(names % 1024) * 65536);
}

bool CppScriptSystem::upToDate() const {
    if (impl_->prebuilt) return true;
    std::error_code ec;
    if (impl_->dll_path.empty() || !std::filesystem::exists(impl_->dll_path, ec)) return !hasSources();
    // De otro nivel -O (se activo el modo Depurar, otro script.cpp.EditorOptimization...).
    if (const int level = impl_->dll_optimization; level >= 0 && level != editorOptimization()) return false;
    auto built = std::filesystem::last_write_time(impl_->dll_path, ec);
    const std::vector<std::filesystem::path> files = sourcesIn(impl_->assets_root, true);
    {
        // La ultima compilacion de esta DLL miro las fuentes al empezar: vale
        // para lo guardado hasta entonces. Sin cambios (archivos guardados
        // igual), la DLL es mas vieja que esa fecha; y lo guardado mientras
        // compilaba, aunque sea anterior a la DLL, no entro en ella. Un .cpp
        // o .h borrado (o uno nuevo con fecha vieja, copiado) tampoco esta.
        std::lock_guard lock(impl_->verified_mutex);
        if (impl_->verified_dll == impl_->dll_path) {
            built = impl_->verified_time;
            if (fileListSignature(files, impl_->assets_root) != impl_->verified_files) return false;
        }
    }
    for (const auto& p : files) {
        if (std::filesystem::last_write_time(p, ec) > built) return false;
    }
    // Todo el SDK (cramion/*, como la clave de los objetos de CppBuild: antes
    // era una lista fija sin EntityApi.gen.inc ni Test.h).
    for (std::filesystem::directory_iterator it(impl_->sdk_folder / "cramion", ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code fe;
        if (!it->is_regular_file(fe)) continue;
        const auto t = it->last_write_time(fe);
        if (!fe && t > built) return false;
    }
    return true;
}

CppCompileResult CppScriptSystem::compile() {
    // Llamada directa (MCP, exportar, pruebas): una cancelacion de antes no
    // cuenta. Desde compileAsync (compiling) la pone a cero compileAsync.
    if (!impl_->compiling) impl_->cancel_compile = false;
    writeCompileCommands();
    return impl_->buildScripts(impl_->build_folder, editorOptimization(), true);
}

CppCompileResult CppScriptSystem::compileForExport(const std::filesystem::path& folder, bool portable_paths) {
    return impl_->buildScripts(folder.empty() ? impl_->build_folder / "export" : folder, 2, false, portable_paths);
}

int CppScriptSystem::editorOptimization() {
    if (g_debug_mode.get() || !g_optimize.get()) return 0;
    return std::clamp(g_editor_optimization.get(), 0, 2);
}

void CppScriptSystem::cancelCompile() {
    if (impl_->compiling) impl_->cancel_compile = true;
}

CppScriptSystem::CompileProgress CppScriptSystem::compileProgress() const {
    const cppbuild::Progress& p = impl_->progress;
    CompileProgress out;
    out.total = p.total;
    out.done = p.done;
    out.running = p.running;
    out.reused = p.reused;
    out.linking = p.linking;
    return out;
}

void CppScriptSystem::compileAsync() {
    if (impl_->compiling.exchange(true)) return;
    if (impl_->compile_thread.joinable()) impl_->compile_thread.join();
    impl_->cancel_compile = false;
    impl_->compile_thread = std::thread([this] {
        CppCompileResult r;
        // COMPILA-SEGURO: una excepcion dentro del hilo mataba el editor (c0000409); ahora sale como error.
        try {
            r = compile();
        } catch (const std::exception& e) {
            r = CppCompileResult{};
            r.log = std::string("excepcion al compilar: ") + e.what();
            std::cerr << "[C++] " << r.log << std::endl;
        } catch (...) {
            r = CppCompileResult{};
            r.log = "excepcion desconocida al compilar";
            std::cerr << "[C++] " << r.log << std::endl;
        }
        std::lock_guard lock(impl_->result_mutex);
        impl_->pending_result = std::move(r);
        impl_->compiling = false;
    });
}

bool CppScriptSystem::compiling() const { return impl_->compiling; }

std::optional<CppCompileResult> CppScriptSystem::takeCompileResult() {
    std::optional<CppCompileResult> out;
    {
        std::lock_guard lock(impl_->result_mutex);
        out.swap(impl_->pending_result);
    }
    if (out && out->ok && !out->dll.empty()) impl_->dll_optimization = out->optimization;
    // Sin cambios (3.1): la DLL y sus clases ya son las de ahora.
    if (out && out->ok && !out->dll.empty() && !out->unchanged) {
        impl_->dll_path = out->dll;
        impl_->load_failed = false;
        classStore() = out->classes;
        impl_->classes.clear();
        for (const CppClassInfo& c : out->classes) impl_->classes.push_back(c.name);
    }
    return out;
}

void CppScriptSystem::usePrebuilt(const std::filesystem::path& dll) {
    impl_->dll_path = dll;
    impl_->prebuilt = true;
    impl_->dll_optimization = -1;
}

void CppScriptSystem::setInProcess(bool in_process) { impl_->in_process = in_process; }
bool CppScriptSystem::inProcess() const { return impl_->host.local; }

const std::filesystem::path& CppScriptSystem::dll() const { return impl_->dll_path; }
std::vector<std::string> CppScriptSystem::classes() const { return impl_->classes; }
std::optional<int> CppScriptSystem::classExecutionOrder(const std::string& cls) const {
    if (const std::optional<int> loaded = impl_->classOrder(cls)) return loaded;
    // Sin cargar aun (el editor antes de Play): la de la ultima compilacion.
    const CppClassInfo* info = findCppScriptClass(cls);
    return info != nullptr ? info->execution_order : std::nullopt;
}

void CppScriptSystem::start(ecs::World& world) {
    Impl& d = *impl_;
    stop();
    d.world = &world;
    d.playing = g_enabled.get();
    d.faulted.clear();
    d.instances.clear();
    d.events.clear();
    d.callbacks.clear();
    d.pending_destroy.clear();
    d.restarts = 0;
    d.reload_state.clear();
    d.reload_warned = false;
    d.load_failed = false;
    d.time = 0.0f;
    d.frame = 0;
}

void CppScriptSystem::stop() {
    Impl& d = *impl_;
    if (d.playing && d.world != nullptr && d.host.running()) {
        // onDisable de las activas y onDestroy de las empezadas, en un lote.
        const proto::EventArgs a = d.args(0.0f);
        for (const entt::entity h : d.liveHandles()) {
            const auto it = d.instances.find(h);
            if (!d.host.running()) break;
            if (it == d.instances.end()) continue;
            Impl::Instance& inst = it->second;
            if (inst.enabled) {
                inst.enabled = false;
                d.post(h, inst, proto::Event::Disable, a);
            }
            if (inst.started) d.post(h, inst, proto::Event::Destroy, a);
        }
        d.runBatch();
        proto::Writer w;
        std::string ignored;
        if (d.host.running()) d.request(ipc::Op::Quit, w, ignored);
    }
    d.closeHost();
    d.instances.clear();
    d.events.clear();
    d.playing = false;
}

bool CppScriptSystem::running() const { return impl_->host.running(); }

void CppScriptSystem::reload() {
    Impl& d = *impl_;
    if (!d.playing) return;
    // Recarga en caliente: se guarda el estado de cada script vivo (propiedades
    // + onBeforeReload) y se recrean con la DLL nueva sin parar el juego.
    d.reload_state.clear();
    // Las corrutinas (co_await) de los scripts tienen su trama y su codigo en la
    // DLL anterior: no se pueden pasar a la nueva. Se pierden con el proceso
    // viejo (nunca se reanudan con otra DLL) y la instancia nueva empieza sin
    // ellas: hay que avisarlo para que no parezca un fallo del juego.
    int live = 0;
    std::vector<entt::entity> runners;
    d.forEachLive([&](entt::entity h, Impl::Instance& inst) {
        ++live;
        if (inst.cls == kTestRunnerClass) runners.push_back(h);
    });
    // Pruebas a medias: se cierran como fallidas y el CramionTests se destruye de
    // forma controlada (su destructor libera la corrutina de la prueba) mientras
    // la DLL anterior sigue cargada. Con la DLL nueva queda parado: ni sigue una
    // prueba que ya no existe ni vuelve a empezar la lista.
    const bool tests_cut =
        !runners.empty() && d.abortRunningTests("prueba cortada: se recargaron los scripts en caliente y su corrutina "
                                                "(co_await) no sobrevive al cambio de DLL; vuelve a ejecutar las pruebas");
    if (tests_cut) {
        for (const entt::entity h : runners) {
            const auto it = d.instances.find(h);
            if (it == d.instances.end() || !it->second.created || !d.host.running()) continue;
            proto::Writer w;
            w.u32(it->second.id);
            std::string ignored;
            d.request(ipc::Op::Destroy, w, ignored);
            it->second.created = false;
            d.reload_state[h] = Impl::ReloadState{"{}", true, it->second.enabled};
        }
    }
    int kept = 0;
    if (g_hot_keep_state.get() && d.host.running()) {
        d.forEachLive([&](entt::entity h, Impl::Instance& inst) {
            proto::Writer w;
            w.u32(inst.id);
            std::string message;
            std::vector<std::uint8_t> payload;
            const Outcome o = d.request(ipc::Op::Snapshot, w, message, &payload);
            std::string text = "{}";
            if (!payload.empty()) {
                proto::Reader r(payload.data(), payload.size());
                text = r.str();
            }
            if (o != Outcome::Ok) d.error({}, 0, inst.cls + " (" + d.entityName(h) + "): recarga sin su estado: " + message);
            d.reload_state[h] = Impl::ReloadState{text, inst.started, inst.enabled};
            ++kept;
        });
        proto::Writer quit;
        std::string ignored;
        if (d.host.running()) d.request(ipc::Op::Quit, quit, ignored);
    }
    d.closeHost();
    d.hostRestarted();
    d.load_failed = false;
    d.faulted.clear();
    ++d.reloads;
    std::cout << "[C++] Scripts recargados en caliente (" << kept << " con su estado)" << std::endl;
    if (live > 0 && !d.reload_warned) {
        d.reload_warned = true;
        std::cerr << "[C++] Aviso: la recarga en caliente no conserva las corrutinas vivas (co_await): se detuvieron con la DLL "
                     "anterior y la instancia nueva empieza sin ellas. Vuelve a lanzarlas en onAfterReload() (guarda su progreso "
                     "en onBeforeReload) o pon script.cpp.HotReloadKeepState en false para reiniciar los scripts con awake()/start()."
                  << std::endl;
    }
    if (tests_cut) {
        std::cerr << "[C++] Aviso: habia pruebas (CramionTests) a medias: se dieron por fallidas al recargar. Vuelve a "
                     "ejecutarlas (Stop y Play) con los scripts ya recargados."
                  << std::endl;
    }
}

void CppScriptSystem::fixedUpdate(ecs::World& world, float step, int steps) {
    Impl& d = *impl_;
    if (!d.playing || steps <= 0) return;
    d.world = &world;
    d.fixed_step = step;
    d.refreshOrders();
    if (!d.sync(world)) return;
    // Todos los pasos en un lote (entre pasos no se simula: el orden es el mismo).
    const proto::EventArgs a = d.args(step);
    const std::vector<entt::entity>& live = d.liveHandles();
    for (int i = 0; i < steps && d.host.running(); ++i) {
        for (const entt::entity h : live) {
            const auto it = d.instances.find(h);
            if (!d.host.running()) break;
            if (it == d.instances.end()) continue;
            const Impl::Instance& inst = it->second;
            if (inst.created && inst.enabled && inst.started && !d.faulted.contains(h)) d.post(h, inst, proto::Event::FixedUpdate, a);
        }
    }
    d.runBatch();
}

void CppScriptSystem::update(ecs::World& world, float delta_seconds) {
    Impl& d = *impl_;
    if (!d.playing) return;
    const auto t0 = std::chrono::steady_clock::now();
    d.world = &world;
    d.host.rpcs = 0;
    d.host.requests = 0;
    d.calls = 0;
    d.time += delta_seconds;
    ++d.frame;
    d.last_delta = delta_seconds;
    d.update_frame_index = gametime::frameIndex();
    d.refreshOrders();  // script.ExecutionOrder cambiado en Play: reordena las ya creadas
    const bool profiling = g_profile.get();
    const auto since = [](std::chrono::steady_clock::time_point t) {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
    };
    auto tp = std::chrono::steady_clock::now();
    if (d.sync(world)) {
        if (profiling) d.profile_phase_ms[0] += since(tp);
        tp = std::chrono::steady_clock::now();
        d.dispatchPhysics();
        d.dispatchCallbacks();
        if (profiling) d.profile_phase_ms[1] += since(tp);
        tp = std::chrono::steady_clock::now();
        // Variables de red que llegaron (onNetVar).
        auto net_vars = std::move(d.net_vars);
        d.net_vars.clear();
        for (const auto& [h, key, value] : net_vars) {
            if (!world.valid(h)) continue;
            json msg{{"key", key}, {"value", json::parse(value, nullptr, false)}};
            sendMessage(world.wrap(h), "OnNetVar", msg.dump());
        }
        // Mensajes de los Behavior Trees (tareas Run Script / Send Message).
        auto bt_messages = std::move(d.bt_messages);
        d.bt_messages.clear();
        for (const auto& [h, method, value] : bt_messages) {
            if (world.valid(h)) sendMessage(world.wrap(h), method, value);
        }
        // start (las nuevas) + update + lateUpdate de todas en un solo viaje, en
        // el mismo orden que antes: todos los start, luego todos los update...
        // Las desactivadas (onDisable) no reciben nada; su start espera a onEnable.
        const proto::EventArgs a = d.args(delta_seconds);
        const std::vector<entt::entity>& live = d.liveHandles();
        for (const proto::Event phase : {proto::Event::Start, proto::Event::Update, proto::Event::LateUpdate}) {
            // Tras todos los update: un evento Time (a una instancia cualquiera)
            // en el que la DLL reanuda las corrutinas y los invoke de todos los
            // scripts (Coroutine.h), como Unity. Va en el mismo lote: sin viaje.
            // Tambien pone el tiempo del SDK (Time::deltaTime...) cuando ninguna
            // sobrescribe start/update/lateUpdate. Una DLL anterior no hace nada.
            if (phase == proto::Event::LateUpdate && d.host.running()) {
                for (const entt::entity h : live) {
                    const auto it = d.instances.find(h);
                    if (it == d.instances.end() || !it->second.created || d.faulted.contains(h)) continue;
                    d.post(h, it->second, proto::Event::Time, a);
                    break;
                }
            }
            for (const entt::entity h : live) {
                const auto it = d.instances.find(h);
                if (!d.host.running()) break;
                if (it == d.instances.end()) continue;
                Impl::Instance& inst = it->second;
                if (!inst.created || !inst.enabled || d.faulted.contains(h)) continue;
                if (phase == proto::Event::Start) {
                    if (inst.started) continue;
                    inst.started = true;
                } else if (!inst.started) {
                    continue;
                }
                d.post(h, inst, phase, a);
            }
        }
        d.runBatch();
        if (profiling) d.profile_phase_ms[2] += since(tp);
    } else {
        d.events.clear();
        d.callbacks.clear();
    }
    tp = std::chrono::steady_clock::now();
    d.flushDestroys(world);
    d.frame_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    if (profiling) {
        d.profile_phase_ms[3] += since(tp);
        d.profile_rpcs += static_cast<double>(d.host.rpcs);  // NOCHE-PERF
        ++d.profile_frames;
        if (std::chrono::steady_clock::now() - d.profile_since > std::chrono::seconds(5) && d.profile_frames > 0) {
            const double frames = static_cast<double>(d.profile_frames);
            std::vector<std::pair<std::string, double>> top(d.profile_ms.begin(), d.profile_ms.end());
            std::sort(top.begin(), top.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
            std::cout << "[Scripts] ms por frame: sync " << d.profile_phase_ms[0] / frames << ", fisica+callbacks "
                      << d.profile_phase_ms[1] / frames << ", eventos " << d.profile_phase_ms[2] / frames << ", resto "
                      << d.profile_phase_ms[3] / frames
                      // NOCHE-PERF: viajes al motor por frame y donde corren (proceso aparte = cada viaje
                      // cuesta dos cambios de contexto; en un movil, decenas de microsegundos).
                      << ", rpc/frame " << static_cast<long long>(d.profile_rpcs / frames)
                      << (d.host.local ? " (mismo proceso)" : " (proceso aparte)") << " | clases:";
            for (std::size_t i = 0; i < top.size() && i < 15; ++i) std::cout << " " << top[i].first << " " << top[i].second / frames;
            std::cout << std::endl;
            d.profile_ms.clear();
            for (double& v : d.profile_phase_ms) v = 0.0;
            d.profile_frames = 0;
            d.profile_rpcs = 0.0;  // NOCHE-PERF
            d.profile_since = std::chrono::steady_clock::now();
        }
    }
}

const std::vector<ScriptError>& CppScriptSystem::errors() const { return impl_->errors; }
void CppScriptSystem::sendMessage(ecs::Entity target, const std::string& method, const std::string& value_json) {
    Impl& d = *impl_;
    if (!d.playing || !target.valid() || method.empty()) return;
    auto it = d.instances.find(target.handle());
    if (it == d.instances.end() || !it->second.created || !d.host.running()) return;
    // nextFrame() desde onMessage espera de verdad al frame siguiente.
    d.ensureFrame(target.handle());
    it = d.instances.find(target.handle());
    if (it == d.instances.end() || !it->second.created || !d.host.running()) return;
    proto::Writer w;
    w.u32(it->second.id).str(method).str(value_json);
    std::string message;
    const Outcome o = d.request(ipc::Op::Message, w, message);
    if (o == Outcome::ScriptError && d.host.fault_owner != 0) {
        // Un fallo de hardware en una corrutina que empezo el mensaje: la culpa es de su duena.
        d.faultOwner(d.host.fault_owner, method + "(): " + message);
    } else if (o != Outcome::Ok) {
        d.fault(target.handle(), it->second, (method + "()").c_str(), o, message);
    }
}

void CppScriptSystem::shiftOrigin(const core::Vec3& offset) {
    Impl& d = *impl_;
    if (!d.playing || d.world == nullptr) return;
    const std::string value = json{{"$v", {offset.x, offset.y, offset.z}}}.dump();
    std::vector<entt::entity> handles;
    for (const auto& [h, inst] : d.instances) handles.push_back(h);
    for (const entt::entity h : handles) sendMessage(d.world->wrap(h), "OnOriginShift", value);
}

std::string CppScriptSystem::entityJson(ecs::Entity e) const {
    return json{{"$e", e.valid() ? idOf(e.handle()) : 0}}.dump();
}

void CppScriptSystem::clearErrors() { impl_->errors.clear(); }

// --- Depurar (3.1) ---

std::uint32_t CppScriptSystem::scriptProcessId() const { return impl_->host.processId(); }
bool CppScriptSystem::debuggerAttached() const { return impl_->host.debuggerAttached(); }

// --- Inspector en vivo (3.1) ---

std::optional<std::vector<CppScriptValue>> CppScriptSystem::liveValues(ecs::Entity entity) {
    Impl& d = *impl_;
    const int hz = g_live_hz.get();
    if (hz <= 0 || !d.playing || d.world == nullptr || !entity.valid() || d.live_unsupported || !d.host.running()) return std::nullopt;
    const auto it = d.instances.find(entity.handle());
    if (it == d.instances.end() || !it->second.created) return std::nullopt;
    const auto now = std::chrono::steady_clock::now();
    // Solo las leidas hace poco (el Inspector ensena una a la vez).
    if (d.live_reads.size() > 32) {
        std::erase_if(d.live_reads, [&](const auto& entry) { return now - entry.second.time > std::chrono::seconds(2); });
    }
    Impl::LiveRead& cached = d.live_reads[entity.handle()];
    if (cached.time != std::chrono::steady_clock::time_point{} && now - cached.time < std::chrono::microseconds(1000000 / hz)) {
        if (cached.valid) return cached.values;
        return std::nullopt;  // fallo hace poco: no se vuelve a pedir cada frame
    }
    if (!d.readLive(entity.handle(), it->second, std::string(), cached)) {
        // (Por la clave: el fallo pudo reiniciar el proceso.)
        d.live_reads[entity.handle()] = Impl::LiveRead{now, {}, false};
        return std::nullopt;
    }
    return cached.values;
}

bool CppScriptSystem::setLiveValues(ecs::Entity entity, const std::vector<CppScriptValue>& values) {
    Impl& d = *impl_;
    if (values.empty() || !d.playing || d.world == nullptr || !entity.valid() || d.live_unsupported || !d.host.running()) return false;
    const auto it = d.instances.find(entity.handle());
    if (it == d.instances.end() || !it->second.created) return false;
    // Lo que entiende el script (entidades por id, assets con su ruta), como al crearlo.
    json set = json::object();
    for (const CppScriptValue& v : values) {
        const json parsed = json::parse(v.json, nullptr, false);
        set[v.name] = parsed.is_discarded() ? json(v.json) : d.resolveValue(parsed);
    }
    // Se pone y se vuelve a leer en el mismo viaje: el Inspector ve ya lo nuevo.
    Impl::LiveRead& cached = d.live_reads[entity.handle()];
    if (d.readLive(entity.handle(), it->second, set.dump(), cached)) return true;
    d.live_reads.erase(entity.handle());
    return false;
}

std::string cppLiveValueToInspector(const std::string& script_json, const std::function<std::string(std::uint64_t)>& entity_uuid) {
    const json parsed = json::parse(script_json, nullptr, false);
    if (parsed.is_discarded()) return script_json;
    const std::function<json(const json&)> convert = [&](const json& v) -> json {
        if (v.is_array()) {
            json out = json::array();
            for (const json& item : v) out.push_back(convert(item));
            return out;
        }
        if (!v.is_object()) return v;
        // Entidad: {"$e": id} -> {"$uuid": "..."} (sin entidad: null, como el Inspector).
        if (v.size() == 1 && v.contains("$e")) {
            const json& id = v["$e"];
            const std::uint64_t n = id.is_number_unsigned() ? id.get<std::uint64_t>()
                                    : id.is_number()        ? static_cast<std::uint64_t>(std::max(0.0, id.get<double>()))
                                                            : 0;
            const std::string uuid = n != 0 && entity_uuid ? entity_uuid(n) : std::string();
            return uuid.empty() ? json(nullptr) : json{{"$uuid", uuid}};
        }
        // Asset: {"uuid", "path"} -> {"uuid"} (la ruta la pone el motor al crearlo).
        if (v.contains("uuid") && v["uuid"].is_string() && (v.size() == 1 || (v.size() == 2 && v.contains("path")))) {
            const std::string uuid = v["uuid"].get<std::string>();
            return uuid.empty() ? json(nullptr) : json{{"uuid", uuid}};
        }
        return v;
    };
    return convert(parsed).dump();
}

std::vector<std::string> cppChangedValues(const std::vector<CppScriptValue>& before, const std::vector<CppScriptValue>& after) {
    const auto read = [](const std::string& text) {
        json v = json::parse(text, nullptr, false);
        return v.is_discarded() ? json(text) : v;
    };
    std::vector<std::string> changed;
    for (const CppScriptValue& a : after) {
        const auto it = std::find_if(before.begin(), before.end(), [&](const CppScriptValue& b) { return b.name == a.name; });
        if (it == before.end() || read(it->json) != read(a.json)) changed.push_back(a.name);
    }
    return changed;
}

// --- .vscode/launch.json (Depurar, 3.1) ---

std::string cppDebugLaunchJson(const std::string& existing, const CppDebugTarget& target, std::string* warning) {
    json doc = json::object();
    if (!existing.empty()) {
        // VS Code acepta comentarios (// y /* */) y comas finales: se quitan los comentarios al leer.
        const json parsed = json::parse(existing, nullptr, false, true);
        if (parsed.is_object()) {
            doc = parsed;
        } else if (warning != nullptr) {
            *warning = "el launch.json que habia no se pudo leer (se guarda como launch.json.bak)";
        }
    }
    if (!doc.contains("version") || !doc["version"].is_string()) doc["version"] = "0.2.0";
    if (!doc.contains("configurations") || !doc["configurations"].is_array()) doc["configurations"] = json::array();
    // Las de Cramion se rehacen (otro PID cada Play); las demas, como estaban.
    json kept = json::array();
    for (const json& c : doc["configurations"]) {
        const bool ours = c.is_object() && c.contains("name") && c["name"].is_string() && c["name"].get<std::string>().rfind("Cramion: ", 0) == 0;
        if (!ours) kept.push_back(c);
    }
    const std::string symbols = generic(target.symbols);
    const std::string process = target.process_name.empty() ? std::string(kHostName) : target.process_name;
    // CodeLLDB (extension vadimcn.vscode-lldb): lee los .pdb de clang (-gcodeview) y los simbolos DWARF de Linux.
    json lldb{{"name", "Cramion: scripts de C++ (lldb, " + process + " " + std::to_string(target.pid) + ")"},
              {"type", "lldb"},
              {"request", "attach"},
              {"pid", target.pid},
              {"initCommands", json::array({"settings append target.debug-file-search-paths \"" + symbols + "\""})}};
    // C/C++ de Microsoft (ms-vscode.cpptools, solo Windows): el depurador de Visual Studio.
    json vs{{"name", "Cramion: scripts de C++ (Visual Studio, " + process + " " + std::to_string(target.pid) + ")"},
            {"type", "cppvsdbg"},
            {"request", "attach"},
            {"processId", std::to_string(target.pid)},
            {"symbolSearchPath", symbols},
            {"requireExactSource", false}};
    // El PID cambia en cada Play (y al reiniciar el proceso tras un fallo): esta
    // pregunta cual de la lista, sin volver a pulsar el boton del editor.
    json pick{{"name", "Cramion: elegir el proceso (lldb)"},
              {"type", "lldb"},
              {"request", "attach"},
              {"pid", "${command:pickMyProcess}"},
              {"initCommands", json::array({"settings append target.debug-file-search-paths \"" + symbols + "\""})}};
    kept.push_back(std::move(lldb));
    kept.push_back(std::move(vs));
    kept.push_back(std::move(pick));
    doc["configurations"] = std::move(kept);
    return doc.dump(4) + "\n";
}

bool writeCppDebugLaunch(const std::filesystem::path& project_root, const CppDebugTarget& target, std::string& message) {
    const std::filesystem::path folder = project_root / ".vscode";
    const std::filesystem::path file = folder / "launch.json";
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    std::string existing;
    {
        std::ifstream in(file, std::ios::binary);
        if (in) {
            std::stringstream text;
            text << in.rdbuf();
            existing = text.str();
        }
    }
    std::string warning;
    const std::string text = cppDebugLaunchJson(existing, target, &warning);
    if (!warning.empty()) {
        std::filesystem::copy_file(file, folder / "launch.json.bak", std::filesystem::copy_options::overwrite_existing, ec);
    }
    {
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out << text;
        if (!out) {
            message = "no se pudo escribir " + generic(file);
            return false;
        }
    }
    message = generic(file) + (warning.empty() ? std::string() : " (" + warning + ")");
    return true;
}

CppScriptSystem::Stats CppScriptSystem::stats() const {
    const Impl& d = *impl_;
    Stats s;
    s.host_running = d.host.running();
    s.instances = static_cast<int>(d.instances.size());
    s.faulted = static_cast<int>(d.faulted.size());
    s.restarts = d.restarts;
    s.reloads = d.reloads;
    s.rpcs = d.host.rpcs;
    s.requests = d.host.requests;
    s.calls = d.calls;
    s.frame_ms = d.frame_ms;
    s.host_memory = d.host.memory();
    return s;
}

}  // namespace cramion::scripting
