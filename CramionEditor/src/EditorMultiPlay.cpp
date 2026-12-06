// Jugar en red: servidor dedicado + N jugadores en procesos aparte (ver
// EditorMultiPlay.h). Aqui solo lo que no depende del editor: el mosaico, los
// argumentos y los procesos (lanzar, vigilar y cerrar).

#include "EditorMultiPlay.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <fstream>
#include <iostream>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <sys/prctl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

namespace cramion::editor {

namespace {

#if defined(_WIN32)
constexpr const char* kExeExt = ".exe";
#else
constexpr const char* kExeExt = "";
#endif

std::string utf8(const std::filesystem::path& p) {
    const std::u8string text = p.u8string();
    return std::string(text.begin(), text.end());
}

std::string codeText(int code) {
#if defined(_WIN32)
    char text[32];
    std::snprintf(text, sizeof(text), "0x%08X", static_cast<unsigned>(code));
    return text;
#else
    return std::to_string(code);
#endif
}

// El final de un archivo (el registro del servidor).
std::string readTail(const std::filesystem::path& file, std::size_t max_bytes) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return {};
    in.seekg(0, std::ios::end);
    const std::streamoff size = in.tellg();
    if (size <= 0) return {};
    const std::streamoff from = size > static_cast<std::streamoff>(max_bytes) ? size - static_cast<std::streamoff>(max_bytes) : 0;
    in.seekg(from);
    std::string out(static_cast<std::size_t>(size - from), '\0');
    in.read(out.data(), static_cast<std::streamsize>(out.size()));
    out.resize(static_cast<std::size_t>(std::max<std::streamsize>(in.gcount(), 0)));
    return out;
}

#if defined(_WIN32)
std::wstring widen(const std::string& text) {
    if (text.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), n);
    return out;
}

// El entorno del editor con CRAMION_NO_ACTIVATE=1 (dm::Window abre la ventana
// sin activarla), ordenado por nombre como lo espera CreateProcess.
std::wstring environmentNoActivate() {
    std::vector<std::wstring> vars;
    if (wchar_t* block = GetEnvironmentStringsW()) {
        for (const wchar_t* p = block; *p != L'\0'; p += std::wcslen(p) + 1) {
            if (_wcsnicmp(p, L"CRAMION_NO_ACTIVATE=", 20) == 0) continue;
            vars.emplace_back(p);
        }
        FreeEnvironmentStringsW(block);
    }
    vars.emplace_back(L"CRAMION_NO_ACTIVATE=1");
    std::sort(vars.begin(), vars.end(), [](const std::wstring& a, const std::wstring& b) { return _wcsicmp(a.c_str(), b.c_str()) < 0; });
    std::wstring out;
    for (const std::wstring& v : vars) {
        out += v;
        out.push_back(L'\0');
    }
    out.push_back(L'\0');
    return out;
}
#endif

}  // namespace

// --- Sin procesos (se prueban en consola) -------------------------------------------

std::vector<std::array<int, 4>> tileWindows(int n, const std::array<int, 4>& area) {
    std::vector<std::array<int, 4>> out;
    if (n <= 0) return out;
    const int cols = std::max(1, static_cast<int>(std::ceil(std::sqrt(static_cast<double>(n)) - 1e-9)));
    const int rows = (n + cols - 1) / cols;
    const int w = std::max(area[2] / cols, 320);
    const int h = std::max(area[3] / rows, 240);
    out.reserve(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        const int col = i % cols;
        const int row = i / cols;
        out.push_back({area[0] + col * w, area[1] + row * h, w, h});
    }
    return out;
}

std::vector<std::string> multiPlayServerArgs(const MultiPlayLaunch& launch, const MultiPlayOptions& options) {
    std::vector<std::string> args{"--project", utf8(launch.project), "--scene", launch.scene,
                                  "--port", std::to_string(std::clamp(options.port, 1, 65535)),
                                  // Los jugadores y el servidor (el de la partida cuenta como uno).
                                  "--max-players", std::to_string(std::max(std::clamp(options.clients, 1, 8) + 1, 2))};
    if (!launch.scripts_dll.empty()) {
        args.push_back("--scripts");
        args.push_back(utf8(launch.scripts_dll));
    }
    return args;
}

std::vector<std::string> multiPlayClientArgs(const MultiPlayLaunch& launch, const MultiPlayOptions& options, int index,
                                             const std::array<int, 4>& rect) {
    std::vector<std::string> args{"--project", utf8(launch.project), "--scene", launch.scene,
                                  "--connect", "127.0.0.1:" + std::to_string(std::clamp(options.port, 1, 65535)),
                                  "--window",
                                  std::to_string(rect[0]) + "," + std::to_string(rect[1]) + "," + std::to_string(rect[2]) + "," +
                                      std::to_string(rect[3]),
                                  "--instance", std::to_string(index)};
    if (!launch.scripts_dll.empty()) {
        args.push_back("--scripts");
        args.push_back(utf8(launch.scripts_dll));
    }
    if (options.sound_first_only && index > 1) args.push_back("--mute");
    return args;
}

std::string quoteCommandLine(const std::vector<std::string>& argv) {
    std::string out;
    for (std::size_t i = 0; i < argv.size(); ++i) {
        if (i > 0) out.push_back(' ');
        const std::string& a = argv[i];
        if (!a.empty() && a.find_first_of(" \t\n\v\"") == std::string::npos) {
            out += a;
            continue;
        }
        // Entre comillas: las barras antes de una comilla (o del final) se doblan.
        out.push_back('"');
        std::size_t backslashes = 0;
        for (const char c : a) {
            if (c == '\\') {
                ++backslashes;
                continue;
            }
            if (c == '"') {
                out.append(backslashes * 2 + 1, '\\');
            } else {
                out.append(backslashes, '\\');
            }
            out.push_back(c);
            backslashes = 0;
        }
        out.append(backslashes * 2, '\\');
        out.push_back('"');
    }
    return out;
}

bool serverLogReady(const std::string& log) {
    // CramionServer: "[Servidor] Escena <archivo> lista (N objetos)".
    for (std::size_t at = log.find("[Servidor] Escena "); at != std::string::npos; at = log.find("[Servidor] Escena ", at + 1)) {
        const std::size_t end = log.find('\n', at);
        const std::string line = log.substr(at, end == std::string::npos ? std::string::npos : end - at);
        if (line.find(" lista") != std::string::npos) return true;
    }
    return false;
}

std::array<int, 4> multiPlayTileArea(void* editor_window) {
#if defined(_WIN32)
    const HMONITOR editor_monitor = editor_window != nullptr
                                        ? MonitorFromWindow(static_cast<HWND>(editor_window), MONITOR_DEFAULTTOPRIMARY)
                                        : MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    struct Search {
        HMONITOR editor = nullptr;
        HMONITOR other = nullptr;
    } search{editor_monitor, nullptr};
    EnumDisplayMonitors(
        nullptr, nullptr,
        [](HMONITOR monitor, HDC, LPRECT, LPARAM data) -> BOOL {
            auto* s = reinterpret_cast<Search*>(data);
            if (monitor != s->editor && s->other == nullptr) s->other = monitor;
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&search));
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (GetMonitorInfoW(search.other != nullptr ? search.other : editor_monitor, &info)) {
        return {info.rcWork.left, info.rcWork.top, info.rcWork.right - info.rcWork.left, info.rcWork.bottom - info.rcWork.top};
    }
#else
    (void)editor_window;
#endif
    return {0, 0, 1920, 1080};
}

// --- Procesos --------------------------------------------------------------------------

MultiPlay::MultiPlay() = default;

MultiPlay::~MultiPlay() {
    stop();
#if defined(_WIN32)
    if (job_ != nullptr) CloseHandle(static_cast<HANDLE>(job_));
#endif
}

bool MultiPlay::running() const { return !children_.empty(); }

bool MultiPlay::start(const MultiPlayLaunch& launch, std::string* error) {
    stop();
    const auto fail = [&](const std::string& why) {
        message_ = why;
        if (error != nullptr) *error = why;
        return false;
    };
    options_.clients = std::clamp(options_.clients, 1, 8);
    options_.port = std::clamp(options_.port, 1, 65535);
    const std::filesystem::path server_exe = launch.bin_folder / (std::string("CramionServer") + kExeExt);
    const std::filesystem::path player_exe = launch.bin_folder / (std::string("CramionPlayer") + kExeExt);
    std::error_code ec;
    if (!std::filesystem::exists(server_exe, ec)) {
        return fail("falta " + utf8(server_exe.filename()) + " junto al editor (compila el objetivo CramionServer)");
    }
    if (!std::filesystem::exists(player_exe, ec)) {
        return fail("falta " + utf8(player_exe.filename()) + " junto al editor (compila el objetivo CramionPlayer)");
    }
    if (launch.project.empty() || !std::filesystem::exists(launch.project, ec)) return fail("no hay proyecto abierto");
    if (launch.scene.empty()) return fail("guarda la escena primero: el servidor y los jugadores la leen del disco");
    launch_ = launch;
    std::filesystem::create_directories(launch.log_folder, ec);
    server_log_ = launch.log_folder / "servidor.log";
    std::string why;
    if (!spawn(server_exe, multiPlayServerArgs(launch_, options_), "Servidor", server_log_, true, &why)) {
        return fail("no se pudo lanzar el servidor: " + why);
    }
    phase_ = Phase::WaitingServer;
    started_ = last_check_ = std::chrono::steady_clock::now();
    message_ = "Esperando a que el servidor tenga la escena lista";
    std::cout << "[Red] Jugar en red: servidor en el puerto " << options_.port << " (registro: " << utf8(server_log_)
              << "); los " << options_.clients << " jugadores entran cuando tenga la escena lista\n";
    return true;
}

void MultiPlay::stop() {
    if (children_.empty()) {
        phase_ = Phase::Idle;
        return;
    }
    for (Child& child : children_) closeChild(child);
    children_.clear();
    phase_ = Phase::Idle;
    message_ = "Parados el servidor y los jugadores";
    std::cout << "[Red] " << message_ << "\n";
}

void MultiPlay::poll() {
    if (children_.empty()) {
        phase_ = Phase::Idle;
        return;
    }
    bool server_alive = false;
    bool client_closed = false;
    for (auto it = children_.begin(); it != children_.end();) {
        int code = 0;
        if (alive(*it, &code)) {
            server_alive = server_alive || it->server;
            ++it;
            continue;
        }
        if (it->server) {
            message_ = "El servidor se cerro (codigo " + codeText(code) + "): mira " + utf8(server_log_);
        } else {
            client_closed = true;
        }
        std::cout << "[Red] " << it->name << " se cerro (codigo " << codeText(code) << ")\n";
        it = children_.erase(it);
    }
    if (phase_ == Phase::WaitingServer) {
        if (!server_alive) {
            // Se cayo antes de tener la escena: no se lanza nadie.
            for (Child& child : children_) closeChild(child);
            children_.clear();
            phase_ = Phase::Idle;
            std::cout << "[Red] " << message_ << "\n";
            return;
        }
        const auto now = std::chrono::steady_clock::now();
        if (now - last_check_ < std::chrono::milliseconds(250)) return;
        last_check_ = now;
        const bool ready = serverLogReady(readTail(server_log_, 64 * 1024));
        const bool late = now - started_ > std::chrono::seconds(90);
        if (ready || late) {
            if (!ready) std::cout << "[Red] El servidor no dijo que estuviera listo en 90 s: los jugadores entran igualmente\n";
            launchClients();
            phase_ = Phase::Running;
        }
        return;
    }
    // Ya jugando: cerradas todas las ventanas de los jugadores, el servidor sobra.
    if (phase_ == Phase::Running && client_closed &&
        std::none_of(children_.begin(), children_.end(), [](const Child& c) { return !c.server; })) {
        for (Child& child : children_) closeChild(child);
        children_.clear();
        phase_ = Phase::Idle;
        message_ = "Se cerraron los jugadores: servidor parado";
        std::cout << "[Red] " << message_ << "\n";
    }
    if (children_.empty()) phase_ = Phase::Idle;
}

std::string MultiPlay::status() const { return message_; }

void MultiPlay::launchClients() {
    const std::filesystem::path player_exe = launch_.bin_folder / (std::string("CramionPlayer") + kExeExt);
    const std::vector<std::array<int, 4>> tiles = tileWindows(options_.clients, launch_.area);
    int launched = 0;
    for (int i = 1; i <= options_.clients; ++i) {
        std::string why;
        if (spawn(player_exe, multiPlayClientArgs(launch_, options_, i, tiles[static_cast<std::size_t>(i - 1)]),
                  "Jugador " + std::to_string(i), {}, false, &why)) {
            ++launched;
        } else {
            std::cout << "[Red] No se pudo lanzar el jugador " << i << ": " << why << "\n";
        }
    }
    message_ = "Servidor + " + std::to_string(launched) + (launched == 1 ? " jugador" : " jugadores") + " (puerto " +
               std::to_string(options_.port) + ")";
    std::cout << "[Red] " << message_ << "\n";
}

bool MultiPlay::spawn(const std::filesystem::path& exe, const std::vector<std::string>& args, const std::string& name,
                      const std::filesystem::path& output, bool server, std::string* error) {
    std::vector<std::string> argv{utf8(exe)};
    argv.insert(argv.end(), args.begin(), args.end());
#if defined(_WIN32)
    if (job_ == nullptr) {
        // Los procesos mueren con el editor (aunque se caiga).
        if (HANDLE job = CreateJobObjectW(nullptr, nullptr)) {
            JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
            limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
            SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
            job_ = job;
        }
    }
    std::wstring command = widen(quoteCommandLine(argv));
    std::wstring environment = environmentNoActivate();
    const std::wstring folder = launch_.bin_folder.wstring();
    HANDLE out = INVALID_HANDLE_VALUE;
    if (!output.empty()) {
        SECURITY_ATTRIBUTES inherit{};
        inherit.nLength = sizeof(inherit);
        inherit.bInheritHandle = TRUE;
        out = CreateFileW(output.wstring().c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                          &inherit, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (out == INVALID_HANDLE_VALUE) {
            if (error != nullptr) *error = "no se pudo crear " + utf8(output);
            return false;
        }
    }
    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof(si.StartupInfo);  // sizeof(si) solo con EXTENDED_STARTUPINFO_PRESENT
    DWORD flags = CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | CREATE_SUSPENDED;
    BOOL inherit_handles = FALSE;
    std::vector<unsigned char> attributes;
    if (out != INVALID_HANDLE_VALUE) {
        // Solo hereda el archivo del registro (no los sockets ni archivos del editor).
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        attributes.resize(size);
        auto* list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributes.data());
        if (size > 0 && InitializeProcThreadAttributeList(list, 1, 0, &size)) {
            if (UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, &out, sizeof(out), nullptr, nullptr)) {
                si.lpAttributeList = list;
                si.StartupInfo.cb = sizeof(si);
                flags |= EXTENDED_STARTUPINFO_PRESENT;
                si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
                si.StartupInfo.hStdInput = nullptr;
                si.StartupInfo.hStdOutput = out;
                si.StartupInfo.hStdError = out;
                inherit_handles = TRUE;
            } else {
                DeleteProcThreadAttributeList(list);
            }
        }
    }
    PROCESS_INFORMATION pi{};
    const std::wstring exe_wide = exe.wstring();
    const BOOL ok = CreateProcessW(exe_wide.c_str(), command.data(), nullptr, nullptr, inherit_handles, flags,
                                   environment.data(), folder.empty() ? nullptr : folder.c_str(), &si.StartupInfo, &pi);
    const DWORD launch_error = ok ? 0 : GetLastError();
    if (si.lpAttributeList != nullptr) DeleteProcThreadAttributeList(si.lpAttributeList);
    if (out != INVALID_HANDLE_VALUE) CloseHandle(out);
    if (!ok) {
        if (error != nullptr) *error = "CreateProcess fallo (error " + std::to_string(launch_error) + ")";
        return false;
    }
    if (job_ != nullptr) AssignProcessToJobObject(static_cast<HANDLE>(job_), pi.hProcess);
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    children_.push_back(Child{name, reinterpret_cast<std::uintptr_t>(pi.hProcess), server});
    return true;
#else
    // Todo preparado antes de fork: en el hijo solo llamadas seguras hasta execve.
    std::vector<std::string> env_strings;
    for (char** e = environ; e != nullptr && *e != nullptr; ++e) {
        if (std::strncmp(*e, "CRAMION_NO_ACTIVATE=", 20) != 0) env_strings.emplace_back(*e);
    }
    env_strings.emplace_back("CRAMION_NO_ACTIVATE=1");
    std::vector<char*> envp;
    for (std::string& s : env_strings) envp.push_back(s.data());
    envp.push_back(nullptr);
    std::vector<char*> argv_c;
    for (std::string& s : argv) argv_c.push_back(s.data());
    argv_c.push_back(nullptr);
    const std::string exe_text = exe.string();
    const std::string out_text = output.string();
    const std::string dir_text = launch_.bin_folder.string();
    const pid_t parent = getpid();
    const pid_t pid = fork();
    if (pid < 0) {
        if (error != nullptr) *error = std::string("fork fallo: ") + std::strerror(errno);
        return false;
    }
    if (pid == 0) {
        // Muere con el editor (aunque se caiga).
        prctl(PR_SET_PDEATHSIG, SIGTERM);
        if (getppid() != parent) _exit(1);
        if (!out_text.empty()) {
            const int fd = ::open(out_text.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
            if (fd >= 0) {
                dup2(fd, 1);
                dup2(fd, 2);
            }
        }
        if (!dir_text.empty()) (void)!chdir(dir_text.c_str());
        execve(exe_text.c_str(), argv_c.data(), envp.data());
        _exit(127);
    }
    children_.push_back(Child{name, static_cast<std::uintptr_t>(pid), server});
    return true;
#endif
}

bool MultiPlay::alive(Child& child, int* exit_code) {
    if (child.process == 0) return false;
#if defined(_WIN32)
    const HANDLE process = reinterpret_cast<HANDLE>(child.process);
    if (WaitForSingleObject(process, 0) == WAIT_TIMEOUT) return true;
    DWORD code = 0;
    GetExitCodeProcess(process, &code);
    if (exit_code != nullptr) *exit_code = static_cast<int>(code);
    CloseHandle(process);
#else
    int status = 0;
    const pid_t done = waitpid(static_cast<pid_t>(child.process), &status, WNOHANG);
    if (done == 0) return true;
    if (exit_code != nullptr) {
        *exit_code = done < 0 ? -1 : WIFEXITED(status) ? WEXITSTATUS(status) : WIFSIGNALED(status) ? 128 + WTERMSIG(status) : -1;
    }
#endif
    child.process = 0;
    return false;
}

void MultiPlay::closeChild(Child& child) {
    if (child.process == 0) return;
#if defined(_WIN32)
    const HANDLE process = reinterpret_cast<HANDLE>(child.process);
    TerminateProcess(process, 0);
    WaitForSingleObject(process, 2000);
    CloseHandle(process);
#else
    const pid_t pid = static_cast<pid_t>(child.process);
    ::kill(pid, SIGTERM);
    // El servidor cierra ordenadamente con SIGTERM; hasta 2 s y si no, SIGKILL.
    for (int i = 0; i < 100; ++i) {
        if (waitpid(pid, nullptr, WNOHANG) != 0) {
            child.process = 0;
            return;
        }
        usleep(20000);
    }
    ::kill(pid, SIGKILL);
    waitpid(pid, nullptr, 0);
#endif
    child.process = 0;
}

}  // namespace cramion::editor
