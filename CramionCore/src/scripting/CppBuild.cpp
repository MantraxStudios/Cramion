// Compilacion incremental y en paralelo de los scripts de C++ (ver CppBuild.h).

#include "CramionCore/scripting/CppBuild.h"

#include "CramionCore/project/Pack.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <sstream>
#include <thread>
#include <unordered_map>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/file.h>
#include <sys/resource.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

namespace cramion::scripting::cppbuild {

namespace {

namespace fs = std::filesystem;
using json = nlohmann::json;
using Clock = std::chrono::steady_clock;

// Cambia si cambia lo que entra en la clave o el formato del registro: todos
// los objetos anteriores dejan de valer (se recompilan una vez).
constexpr const char* kKeyVersion = "cramion-cpp-obj 1";
constexpr int kRecordVersion = 1;
// Carpetas de objetos (juegos de flags) que se guardan: editor, depurar y exportar.
constexpr std::size_t kKeptConfigs = 3;
constexpr const char* kConfigMarker = ".cramion-obj";

std::string utf8(const fs::path& p) {
    const std::u8string s = p.u8string();
    return std::string(s.begin(), s.end());
}

fs::path fromUtf8(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }

std::string generic(const fs::path& p) {
    std::string s = utf8(p);
    std::replace(s.begin(), s.end(), '\\', '/');
    return s;
}

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string hex64(std::uint64_t v) {
    char text[17];
    std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(v));
    return text;
}

double since(Clock::time_point t) { return std::chrono::duration<double>(Clock::now() - t).count(); }

bool readFile(const fs::path& file, std::string& out) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return false;
    std::ostringstream s;
    s << in.rdbuf();
    out = s.str();
    return true;
}

// Escribe a un temporal y lo pone en su sitio (nunca queda un archivo a medias).
bool writeFileAtomic(const fs::path& file, const std::string& text) {
    const fs::path tmp = file.parent_path() / (file.filename().native() + fs::path(".tmp").native());
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out << text;
        if (!out) return false;
    }
    std::error_code ec;
    fs::rename(tmp, file, ec);
    if (ec) fs::remove(tmp, ec);
    return !ec;
}

void removeQuiet(const fs::path& file) {
    std::error_code ec;
    fs::remove(file, ec);
}

std::int64_t fileTime(const fs::path& file, std::error_code& ec) {
    const auto t = fs::last_write_time(file, ec);
    return ec ? 0 : static_cast<std::int64_t>(t.time_since_epoch().count());
}

// Dos XXH64 con semillas distintas: 128 bits (sin choques que importen).
class KeyBuilder {
public:
    void add(std::string_view text) {
        const std::uint64_t n = text.size();
        a_.update(&n, sizeof(n));
        b_.update(&n, sizeof(n));
        a_.update(text.data(), text.size());
        b_.update(text.data(), text.size());
    }
    std::string hex() const { return hex64(a_.digest()) + hex64(b_.digest()); }

private:
    project::Xxh64 a_{0};
    project::Xxh64 b_{0x9e3779b97f4a7c15ull};
};

// El contenido de cada archivo, leido una vez por compilacion.
class HashCache {
public:
    // Vacio si no existe.
    std::string hash(const std::string& path) {
        std::lock_guard lock(mutex_);
        const auto it = cache_.find(path);
        if (it != cache_.end()) return it->second;
        std::string text;
        std::string h;
        if (readFile(fromUtf8(path), text)) h = hex64(project::xxh64(text.data(), text.size())) + ":" + std::to_string(text.size());
        cache_.emplace(path, h);
        return h;
    }

private:
    std::mutex mutex_;
    std::unordered_map<std::string, std::string> cache_;
};

// --- Archivos de dependencias ---

std::vector<std::string> parseMake(const std::string& text) {
    std::vector<std::string> out;
    std::string token;
    bool target_done = false;
    const auto flush = [&] {
        if (token.empty()) return;
        if (target_done) out.push_back(token);
        token.clear();
    };
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '\\' && i + 1 < text.size()) {
            const char n = text[i + 1];
            if (n == '\n') {  // linea partida
                flush();
                ++i;
                continue;
            }
            if (n == '\r' && i + 2 < text.size() && text[i + 2] == '\n') {
                flush();
                i += 2;
                continue;
            }
            if (n == ' ' || n == '#' || n == '\\') {
                // "\ " espacio dentro de la ruta; "\#" y "\\" (como los escribe clang).
                if (n == '\\' && i + 2 < text.size() && text[i + 2] != ' ' && text[i + 2] != '#') {
                    token += c;  // C:\\dir: barra de Windows doble, se deja
                    continue;
                }
                token += n;
                ++i;
                continue;
            }
            token += c;
            continue;
        }
        if (c == '$' && i + 1 < text.size() && text[i + 1] == '$') {
            token += '$';
            ++i;
            continue;
        }
        if (!target_done && c == ':' && (i + 1 >= text.size() || text[i + 1] == ' ' || text[i + 1] == '\t' ||
                                         text[i + 1] == '\n' || text[i + 1] == '\r' || text[i + 1] == '\\')) {
            // Fin del objetivo ("obj.o:"); "C:/..." no (la letra de unidad va seguida de / o \).
            token.clear();
            target_done = true;
            continue;
        }
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            flush();
            continue;
        }
        token += c;
    }
    flush();
    return out;
}

// --- Compilador ---

enum class Family { MingwClang, MsvcClang, Msvc, PosixClang, Gcc };

struct Toolchain {
    Family family = Family::MingwClang;
    std::string exe;        // el compilador (cl.exe con su ruta completa en MSVC)
    std::string linker;     // MSVC: link.exe (los demas enlazan con el propio driver)
    std::string identity;   // ruta, tamano, fecha y version: entra en la clave
    std::string short_name;  // en el nombre de la carpeta de objetos
    std::string obj_ext = ".o";
    bool pch = false;
#if defined(_WIN32)
    std::wstring environment;  // MSVC: el entorno de vcvars64.bat (bloque de CreateProcessW)
    std::vector<std::string> system_includes;  // MSVC: las carpetas de INCLUDE (no son dependencias)
#endif
};

#if defined(_WIN32)
std::wstring widen(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<std::size_t>(std::max(n, 0)), L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

std::string narrow(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<std::size_t>(std::max(n, 0)), '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

// Las comillas de un argumento como las lee CommandLineToArgvW (y el CRT).
std::wstring quoteArg(const std::wstring& arg) {
    if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos) return arg;
    std::wstring out = L"\"";
    for (std::size_t i = 0;; ++i) {
        std::size_t backslashes = 0;
        while (i < arg.size() && arg[i] == L'\\') {
            ++i;
            ++backslashes;
        }
        if (i >= arg.size()) {
            out.append(backslashes * 2, L'\\');
            break;
        }
        if (arg[i] == L'"') {
            out.append(backslashes * 2 + 1, L'\\');
        } else {
            out.append(backslashes, L'\\');
        }
        out.push_back(arg[i]);
    }
    out.push_back(L'"');
    return out;
}

std::wstring commandLine(const std::vector<std::string>& args) {
    std::wstring line;
    for (const std::string& a : args) {
        if (!line.empty()) line += L' ';
        line += quoteArg(widen(a));
    }
    return line;
}
#endif

// --- Procesos del compilador ---

#if defined(_WIN32)
// Job Object de la compilacion: cancelar o cerrar el editor mata a todos (y a
// lo que lancen: ld.lld bajo el driver de clang).
struct ProcessGroup {
    HANDLE job = nullptr;
    ProcessGroup() {
        job = CreateJobObjectW(nullptr, nullptr);
        if (job != nullptr) {
            JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
            limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
            SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
        }
    }
    ~ProcessGroup() {
        if (job != nullptr) CloseHandle(job);
    }
    ProcessGroup(const ProcessGroup&) = delete;
    ProcessGroup& operator=(const ProcessGroup&) = delete;
};

struct Child {
    HANDLE process = nullptr;
    // Su propio Job Object (anidado en el del grupo): el proceso y lo que lance.
    // El clang++.exe de llvm-mingw es un envoltorio que lanza el clang de
    // verdad: asi la CPU y la memoria son las del compilador, y cancelar lo
    // mata entero (no solo el envoltorio).
    HANDLE job = nullptr;
    HANDLE pipe = nullptr;  // lectura (este lado; no se hereda)
    std::string output;
    Clock::time_point started;
    bool exited = false;
    int code = -1;
    double cpu = 0.0;
    double peak_mb = 0.0;

    Child() = default;
    Child(const Child&) = delete;
    Child& operator=(const Child&) = delete;
    ~Child() { close(); }

    bool start(ProcessGroup& group, const std::vector<std::string>& args, const std::wstring* environment, std::string& error) {
        SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
        HANDLE write = nullptr;
        if (!CreatePipe(&pipe, &write, &sa, 1 << 16)) {
            error = "no se pudo crear la tuberia del compilador (error " + std::to_string(GetLastError()) + ")";
            pipe = nullptr;
            return false;
        }
        SetHandleInformation(pipe, HANDLE_FLAG_INHERIT, 0);
        HANDLE in = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
        // Solo esas dos se heredan: ni las de los otros compiladores en marcha
        // ni las del editor (si no, la tuberia de uno seguiria abierta en otro).
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        std::vector<unsigned char> storage(size);
        auto* list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        bool have_list = size > 0 && InitializeProcThreadAttributeList(list, 1, 0, &size);
        HANDLE inherit[2] = {write, in};
        const DWORD inherit_count = in != INVALID_HANDLE_VALUE ? 2 : 1;
        if (have_list &&
            !UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherit, inherit_count * sizeof(HANDLE), nullptr, nullptr)) {
            DeleteProcThreadAttributeList(list);
            have_list = false;
        }
        STARTUPINFOEXW si{};
        si.StartupInfo.cb = have_list ? sizeof(si) : sizeof(si.StartupInfo);
        si.StartupInfo.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
        si.StartupInfo.wShowWindow = SW_HIDE;
        si.StartupInfo.hStdInput = in != INVALID_HANDLE_VALUE ? in : nullptr;
        si.StartupInfo.hStdOutput = write;
        si.StartupInfo.hStdError = write;
        si.lpAttributeList = have_list ? list : nullptr;
        // Prioridad baja: el editor sigue fluido mientras compila.
        DWORD flags = CREATE_NO_WINDOW | CREATE_SUSPENDED | BELOW_NORMAL_PRIORITY_CLASS;
        if (have_list) flags |= EXTENDED_STARTUPINFO_PRESENT;
        if (environment != nullptr) flags |= CREATE_UNICODE_ENVIRONMENT;
        std::wstring cmd = commandLine(args);
        PROCESS_INFORMATION pi{};
        const BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, flags,
                                       environment != nullptr ? const_cast<wchar_t*>(environment->c_str()) : nullptr, nullptr,
                                       &si.StartupInfo, &pi);
        const DWORD last_error = GetLastError();
        if (have_list) DeleteProcThreadAttributeList(list);
        CloseHandle(write);
        if (in != INVALID_HANDLE_VALUE) CloseHandle(in);
        if (!ok) {
            CloseHandle(pipe);
            pipe = nullptr;
            error = "no se pudo ejecutar " + (args.empty() ? std::string("el compilador") : args[0]) + " (error " +
                    std::to_string(last_error) + ")";
            return false;
        }
        if (group.job != nullptr) AssignProcessToJobObject(group.job, pi.hProcess);
        job = CreateJobObjectW(nullptr, nullptr);
        if (job != nullptr && !AssignProcessToJobObject(job, pi.hProcess)) {
            CloseHandle(job);
            job = nullptr;
        }
        ResumeThread(pi.hThread);
        CloseHandle(pi.hThread);
        process = pi.hProcess;
        started = Clock::now();
        return true;
    }

    // Lo que haya en la tuberia, sin bloquear.
    void pump() {
        DWORD available = 0;
        while (pipe != nullptr && PeekNamedPipe(pipe, nullptr, 0, nullptr, &available, nullptr) && available > 0) {
            char buffer[16384];
            DWORD n = 0;
            if (!ReadFile(pipe, buffer, std::min<DWORD>(available, sizeof(buffer)), &n, nullptr) || n == 0) break;
            output.append(buffer, n);
        }
    }

    // true si ya termino (con toda su salida leida). No se espera al final de
    // la tuberia: otro programa podria tener una copia de su extremo.
    bool poll() {
        if (exited) return true;
        pump();
        if (process == nullptr || WaitForSingleObject(process, 0) != WAIT_OBJECT_0) return false;
        pump();
        DWORD exit_code = 1;
        GetExitCodeProcess(process, &exit_code);
        code = static_cast<int>(exit_code);
        FILETIME creation{}, exit{}, kernel{}, user{};
        if (GetProcessTimes(process, &creation, &exit, &kernel, &user)) {
            const auto ticks = [](const FILETIME& f) {
                return static_cast<double>((static_cast<std::uint64_t>(f.dwHighDateTime) << 32) | f.dwLowDateTime);
            };
            cpu = (ticks(kernel) + ticks(user)) / 1e7;
        }
        PROCESS_MEMORY_COUNTERS counters{};
        if (GetProcessMemoryInfo(process, &counters, sizeof(counters))) {
            peak_mb = static_cast<double>(counters.PeakWorkingSetSize) / (1024.0 * 1024.0);
        }
        if (job != nullptr) {
            // Todo el arbol (tambien los procesos que ya terminaron).
            JOBOBJECT_BASIC_ACCOUNTING_INFORMATION accounting{};
            if (QueryInformationJobObject(job, JobObjectBasicAccountingInformation, &accounting, sizeof(accounting), nullptr)) {
                cpu = std::max(cpu, static_cast<double>(accounting.TotalUserTime.QuadPart + accounting.TotalKernelTime.QuadPart) / 1e7);
            }
            JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
            if (QueryInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits), nullptr)) {
                peak_mb = std::max(peak_mb, static_cast<double>(limits.PeakProcessMemoryUsed) / (1024.0 * 1024.0));
            }
        }
        exited = true;
        return true;
    }

    void kill() {
        if (process == nullptr || exited) return;
        if (job != nullptr) TerminateJobObject(job, 1);
        TerminateProcess(process, 1);
    }

    void close() {
        if (process != nullptr) {
            if (!exited) {
                if (job != nullptr) TerminateJobObject(job, 1);
                TerminateProcess(process, 1);
                WaitForSingleObject(process, 5000);
            }
            CloseHandle(process);
            process = nullptr;
        }
        if (job != nullptr) {
            CloseHandle(job);
            job = nullptr;
        }
        if (pipe != nullptr) {
            CloseHandle(pipe);
            pipe = nullptr;
        }
    }
};

// Espera a que termine alguno (o pasen `ms`).
void waitAny(const std::vector<Child*>& running, int ms) {
    HANDLE handles[MAXIMUM_WAIT_OBJECTS];
    DWORD n = 0;
    for (Child* c : running) {
        if (c->process != nullptr && !c->exited && n < MAXIMUM_WAIT_OBJECTS) handles[n++] = c->process;
    }
    if (n == 0) {
        Sleep(static_cast<DWORD>(ms));
        return;
    }
    WaitForMultipleObjects(n, handles, FALSE, static_cast<DWORD>(ms));
}
#else
struct ProcessGroup {};

#if !(defined(__ANDROID__) && __ANDROID_API__ < 28)
// Un descriptor por encima de 10 y que no pasa a otros programas (como en CppScripts.cpp).
int highFd(int fd) {
    if (fd < 0) return fd;
    const int moved = fcntl(fd, F_DUPFD_CLOEXEC, 10);
    ::close(fd);
    return moved;
}
#endif

struct Child {
    pid_t pid = -1;
    int pipe = -1;
    std::string output;
    Clock::time_point started;
    bool exited = false;
    int code = -1;
    double cpu = 0.0;
    double peak_mb = 0.0;

    Child() = default;
    Child(const Child&) = delete;
    Child& operator=(const Child&) = delete;
    ~Child() { close(); }

    bool start(ProcessGroup&, const std::vector<std::string>& args, const void*, std::string& error) {
#if defined(__ANDROID__) && __ANDROID_API__ < 28
        // En el movil no se compila nada (posix_spawn llega con Android 9).
        error = "no se pueden ejecutar programas en Android (" + (args.empty() ? std::string() : args[0]) + ")";
        return false;
#else
        int fds[2] = {-1, -1};
        if (args.empty() || ::pipe(fds) != 0) {
            error = "no se pudo crear la tuberia del compilador";
            return false;
        }
        const int read_end = highFd(fds[0]);
        const int write_end = highFd(fds[1]);
        fcntl(read_end, F_SETFL, fcntl(read_end, F_GETFL) | O_NONBLOCK);
        posix_spawn_file_actions_t actions;
        posix_spawn_file_actions_init(&actions);
        posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
        posix_spawn_file_actions_adddup2(&actions, write_end, 1);
        posix_spawn_file_actions_adddup2(&actions, write_end, 2);
        // Su propio grupo: cancelar mata tambien lo que lance (el enlazador).
        posix_spawnattr_t attr;
        posix_spawnattr_init(&attr);
        posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETPGROUP);
        posix_spawnattr_setpgroup(&attr, 0);
        std::vector<std::string> copy = args;
        std::vector<char*> argv;
        for (std::string& a : copy) argv.push_back(a.data());
        argv.push_back(nullptr);
        const int rc = posix_spawnp(&pid, argv[0], &actions, &attr, argv.data(), environ);
        posix_spawn_file_actions_destroy(&actions);
        posix_spawnattr_destroy(&attr);
        ::close(write_end);
        if (rc != 0) {
            ::close(read_end);
            pid = -1;
            error = "no se pudo ejecutar " + args[0] + " (" + std::strerror(rc) + ")";
            return false;
        }
        pipe = read_end;
        // Prioridad baja: el editor sigue fluido mientras compila.
        setpriority(PRIO_PROCESS, static_cast<id_t>(pid), 10);
        started = Clock::now();
        return true;
#endif
    }

    void pump() {
        if (pipe < 0) return;
        char buffer[16384];
        while (true) {
            const ssize_t n = ::read(pipe, buffer, sizeof(buffer));
            if (n > 0) {
                output.append(buffer, static_cast<std::size_t>(n));
                continue;
            }
            if (n < 0 && errno == EINTR) continue;
            break;  // EAGAIN (nada mas por ahora) o fin
        }
    }

    bool poll() {
        if (exited) return true;
        pump();
        if (pid <= 0) return false;
        int status = 0;
        rusage usage{};
        const pid_t r = wait4(pid, &status, WNOHANG, &usage);
        if (r != pid) return false;
        pump();
        code = WIFEXITED(status) ? WEXITSTATUS(status) : (WIFSIGNALED(status) ? 128 + WTERMSIG(status) : -1);
        cpu = static_cast<double>(usage.ru_utime.tv_sec + usage.ru_stime.tv_sec) +
              static_cast<double>(usage.ru_utime.tv_usec + usage.ru_stime.tv_usec) / 1e6;
        peak_mb = static_cast<double>(usage.ru_maxrss) / 1024.0;  // KB en Linux
        exited = true;
        pid = -1;
        return true;
    }

    void kill() {
        if (pid > 0 && !exited) {
            ::kill(-pid, SIGKILL);
            ::kill(pid, SIGKILL);
        }
    }

    void close() {
        if (pid > 0 && !exited) {
            kill();
            int status = 0;
            while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
            }
            exited = true;
            pid = -1;
        }
        if (pipe >= 0) {
            ::close(pipe);
            pipe = -1;
        }
    }
};

void waitAny(const std::vector<Child*>& running, int ms) {
    std::vector<pollfd> fds;
    for (Child* c : running) {
        if (c->pipe >= 0 && !c->exited) fds.push_back(pollfd{c->pipe, POLLIN, 0});
    }
    if (fds.empty()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(ms));
        return;
    }
    // La salida despierta; el final del proceso se mira con wait4 (poco despues).
    ::poll(fds.data(), static_cast<nfds_t>(fds.size()), std::min(ms, 10));
}
#endif

// Ejecuta una orden corta (version del compilador, entorno de vcvars) y
// devuelve su salida. -1 si no se pudo.
int runCapture(const std::vector<std::string>& args, std::string& output, int timeout_ms
#if defined(_WIN32)
               ,
               const std::wstring* environment = nullptr
#endif
) {
    ProcessGroup group;
    Child child;
    std::string error;
#if defined(_WIN32)
    if (!child.start(group, args, environment, error)) {
#else
    if (!child.start(group, args, nullptr, error)) {
#endif
        output = error;
        return -1;
    }
    const auto t0 = Clock::now();
    while (!child.poll()) {
        if (since(t0) * 1000.0 > timeout_ms) {
            child.kill();
            child.close();
            output = child.output;
            return -1;
        }
        waitAny({&child}, 20);
    }
    output = child.output;
    return child.code;
}

std::string fileStamp(const fs::path& file) {
    std::error_code ec;
    const auto size = fs::file_size(file, ec);
    const std::int64_t time = fileTime(file, ec);
    return std::to_string(ec ? 0 : size) + "@" + std::to_string(time);
}

#if defined(_WIN32)
// El entorno de vcvars64.bat (cmd /u: en UTF-16, sin depender de la pagina de
// codigos de la consola), una vez por sesion.
bool msvcEnvironment(const std::string& vcvars, std::wstring& block, std::vector<std::string>& path_dirs,
                     std::vector<std::string>& include_dirs, std::string& error) {
    static std::mutex mutex;
    static std::map<std::string, std::tuple<std::wstring, std::vector<std::string>, std::vector<std::string>>> cache;
    std::lock_guard lock(mutex);
    const std::string key = vcvars + "|" + fileStamp(fromUtf8(vcvars));
    if (const auto it = cache.find(key); it != cache.end()) {
        std::tie(block, path_dirs, include_dirs) = it->second;
        return true;
    }
    // Lo que escriba el propio vcvars (tambien sus errores) a nul: por la
    // tuberia solo sale el "set" (en UTF-16 con /u).
    const std::wstring wcmd = L"cmd.exe /u /d /s /c \"\"" + widen(vcvars) + L"\" >nul 2>nul && set\"";
    ProcessGroup group;
    Child child;
    {
        // CreateProcessW con la linea tal cual (las comillas de cmd son especiales).
        SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
        HANDLE write = nullptr;
        if (!CreatePipe(&child.pipe, &write, &sa, 1 << 16)) {
            error = "no se pudo leer el entorno de Visual Studio";
            return false;
        }
        SetHandleInformation(child.pipe, HANDLE_FLAG_INHERIT, 0);
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        si.hStdOutput = write;
        si.hStdError = write;
        PROCESS_INFORMATION pi{};
        std::wstring cmd = wcmd;
        const BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr,
                                       nullptr, &si, &pi);
        CloseHandle(write);
        if (!ok) {
            error = "no se pudo ejecutar vcvars64.bat (error " + std::to_string(GetLastError()) + ")";
            return false;
        }
        if (group.job != nullptr) AssignProcessToJobObject(group.job, pi.hProcess);
        ResumeThread(pi.hThread);
        CloseHandle(pi.hThread);
        child.process = pi.hProcess;
        child.started = Clock::now();
    }
    while (!child.poll()) {
        if (since(child.started) > 60.0) {
            error = "vcvars64.bat tardo mas de 60 s";
            return false;
        }
        waitAny({&child}, 20);
    }
    if (child.code != 0) {
        error = "vcvars64.bat fallo (codigo " + std::to_string(child.code) + ")";
        return false;
    }
    // UTF-16LE: KEY=VALUE por linea.
    std::wstring text(child.output.size() / 2, L'\0');
    std::memcpy(text.data(), child.output.data(), text.size() * 2);
    std::vector<std::wstring> vars;
    std::wstringstream lines(text);
    std::wstring line;
    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        const std::size_t eq = line.find(L'=');
        if (eq == std::wstring::npos || eq == 0) continue;
        vars.push_back(line);
        const std::string name = lower(narrow(line.substr(0, eq)));
        const std::string value = narrow(line.substr(eq + 1));
        if (name == "path" || name == "include") {
            std::vector<std::string>& list = name == "path" ? path_dirs : include_dirs;
            std::size_t start = 0;
            while (start <= value.size()) {
                std::size_t end = value.find(';', start);
                if (end == std::string::npos) end = value.size();
                if (end > start) list.push_back(value.substr(start, end - start));
                start = end + 1;
            }
        }
    }
    if (vars.empty()) {
        error = "vcvars64.bat no dejo ningun entorno";
        return false;
    }
    block.clear();
    for (const std::wstring& v : vars) {
        block += v;
        block.push_back(L'\0');
    }
    block.push_back(L'\0');
    cache[key] = {block, path_dirs, include_dirs};
    return true;
}
#endif

// El compilador: familia, ejecutable e identidad (version incluida), una vez
// por sesion y ejecutable.
bool resolveToolchain(const Request& r, Toolchain& tc, std::string& error) {
    static std::mutex mutex;
    static std::map<std::string, std::string> versions;
    tc = Toolchain{};
    tc.exe = r.compiler;
#if defined(_WIN32)
    if (r.kind == "MSVC") {
        tc.family = Family::Msvc;
        tc.obj_ext = ".obj";
        tc.short_name = "msvc";
        const std::string l = lower(r.compiler);
        if (l.size() > 4 && l.substr(l.size() - 4) == ".bat") {
            std::vector<std::string> path_dirs;
            if (!msvcEnvironment(r.compiler, tc.environment, path_dirs, tc.system_includes, error)) return false;
            tc.exe.clear();
            for (const std::string& dir : path_dirs) {
                std::error_code ec;
                const fs::path cl = fromUtf8(dir) / "cl.exe";
                if (fs::exists(cl, ec)) {
                    tc.exe = utf8(cl);
                    tc.linker = utf8(fromUtf8(dir) / "link.exe");
                    break;
                }
            }
            if (tc.exe.empty()) {
                error = "vcvars64.bat no deja cl.exe en el PATH";
                return false;
            }
        } else {
            // cl.exe directo (script.cpp.Compiler): con el entorno del editor.
            tc.linker = utf8(fromUtf8(r.compiler).parent_path() / "link.exe");
            const DWORD length = GetEnvironmentVariableW(L"INCLUDE", nullptr, 0);
            if (length > 0) {
                std::wstring include(length, L'\0');
                include.resize(GetEnvironmentVariableW(L"INCLUDE", include.data(), length));
                const std::string value = narrow(include);
                std::size_t start = 0;
                while (start <= value.size()) {
                    std::size_t end = value.find(';', start);
                    if (end == std::string::npos) end = value.size();
                    if (end > start) tc.system_includes.push_back(value.substr(start, end - start));
                    start = end + 1;
                }
            }
        }
    } else if (r.kind == "clang (incluido)") {
        tc.family = Family::MingwClang;
        tc.short_name = "clang-mingw";
        tc.pch = true;
    } else {
        tc.family = Family::MsvcClang;
        tc.obj_ext = ".obj";
        tc.short_name = "clang-msvc";
        tc.pch = true;
    }
#else
    (void)error;  // (los errores de Windows: vcvars)
    if (r.kind == "g++") {
        tc.family = Family::Gcc;
        tc.short_name = "gcc";
    } else {
        tc.family = Family::PosixClang;
        tc.short_name = "clang";
        tc.pch = true;
    }
#endif
    // La version (una vez por ejecutable y fecha): un compilador actualizado
    // no reutiliza objetos de otro.
    const std::string stamp = tc.exe + "|" + fileStamp(fromUtf8(tc.exe));
    std::string version;
    {
        std::lock_guard lock(mutex);
        const auto it = versions.find(stamp);
        if (it != versions.end()) version = it->second;
    }
    if (version.empty()) {
        std::string out;
#if defined(_WIN32)
        if (tc.family == Family::Msvc) {
            // cl.exe sin argumentos escribe su version (y el uso) y sale con 0 o 2.
            runCapture({tc.exe}, out, 30000, tc.environment.empty() ? nullptr : &tc.environment);
        } else {
            runCapture({tc.exe, "--version"}, out, 30000);
        }
#else
        runCapture({tc.exe, "--version"}, out, 30000);
#endif
        const std::size_t nl = out.find('\n');
        version = out.substr(0, nl == std::string::npos ? std::min<std::size_t>(out.size(), 200) : nl);
        while (!version.empty() && (version.back() == '\r' || version.back() == ' ')) version.pop_back();
        if (version.empty()) version = "?";
        std::lock_guard lock(mutex);
        versions[stamp] = version;
    }
    tc.identity = stamp + "|" + version;
#if defined(_WIN32)
    // MSVC: las cabeceras de INCLUDE (el SDK de Windows, la STL) se quitan de las
    // dependencias de cada objeto; sus carpetas (con su version en la ruta)
    // entran en la identidad: otro SDK de Windows, otros objetos.
    for (const std::string& dir : tc.system_includes) tc.identity += "|" + dir;
#endif
    return true;
}

std::string optFlag(const Toolchain& tc, int level) {
    if (tc.family == Family::Msvc) return level <= 0 ? "/Od" : "/O2";  // MSVC no tiene un nivel intermedio que compile mas rapido
    return "-O" + std::to_string(std::clamp(level, 0, 2));
}

// Request::portable_paths: __FILE__ relativo a la carpeta del proyecto y al SDK
// (el orden importa: vale el ultimo que encaja). MSVC no tiene un flag asi.
std::vector<std::string> portableFlags(const Toolchain& tc, const Request& r) {
    if (!r.portable_paths || tc.family == Family::Msvc) return {};
    // En Linux los simbolos van dentro de la .so: tambien sin rutas. En Windows
    // van en el .pdb, que las conserva (para leer un cierre) y no viaja.
    const bool symbols_inside = tc.family == Family::PosixClang || tc.family == Family::Gcc;
    const std::string flag = symbols_inside ? "-ffile-prefix-map=" : "-fmacro-prefix-map=";
    return {flag + generic(r.sdk_folder) + "/=sdk/", flag + generic(r.assets_root.parent_path()) + "/="};
}

std::vector<std::string> baseFlags(const Toolchain& tc, const Request& r);

// Los flags de compilar (sin la fuente ni las salidas): entran en la clave.
std::vector<std::string> compileFlags(const Toolchain& tc, const Request& r) {
    std::vector<std::string> flags = baseFlags(tc, r);
    for (std::string& f : portableFlags(tc, r)) flags.push_back(std::move(f));
    return flags;
}

std::vector<std::string> baseFlags(const Toolchain& tc, const Request& r) {
    const std::string opt = optFlag(tc, r.optimization);
    const std::string sdk = generic(r.sdk_folder);
    const std::string assets = generic(r.assets_root);
    // CodeView (el .pdb): "-gcodeview" despues de "-gline-tables-only" volveria a la depuracion completa.
    const std::string g = r.line_tables_only ? "-gcodeview" : "-g";
    const std::string g2 = r.line_tables_only ? "-gline-tables-only" : "-gcodeview";
    const std::string g_posix = r.line_tables_only ? (tc.family == Family::Gcc ? "-g1" : "-gline-tables-only") : "-g";
    switch (tc.family) {
        case Family::MingwClang:
            // llvm-mingw: libc++ y el runtime dentro de la DLL (-static al enlazar).
            return {"--target=x86_64-w64-mingw32", "-std=c++20", opt, g, g2, "-DCRAMION_CPP_SCRIPT", "-Wall",
                    "-Wno-unused-parameter", "-Wno-unused-private-field", "-I" + sdk, "-I" + assets};
        case Family::MsvcClang:
            return {"-std=c++20", opt, "-fms-runtime-lib=dll", g, g2, "-D_CRT_SECURE_NO_WARNINGS", "-DCRAMION_CPP_SCRIPT",
                    "-Wall", "-Wno-unused-parameter", "-Wno-unused-private-field", "-I" + sdk, "-I" + assets};
        case Family::Msvc:
            // /Z7: la depuracion en cada .obj (varios cl.exe a la vez sin pelear por un vc.pdb); el .pdb lo hace el enlace.
            return {"/nologo", "/std:c++20", "/EHsc", "/MD", "/Z7", "/utf-8", "/W3", "/Zc:__cplusplus", opt,
                    "/D_CRT_SECURE_NO_WARNINGS", "/DCRAMION_CPP_SCRIPT", "/I" + sdk, "/I" + assets};
        case Family::PosixClang:
            return {"-std=c++20", opt, g_posix, "-fPIC", "-pthread", "-DCRAMION_CPP_SCRIPT", "-Wall", "-Wno-unused-parameter",
                    "-Wno-unused-private-field", "-I" + sdk, "-I" + assets};
        case Family::Gcc:
            return {"-std=c++20", opt, g_posix, "-fPIC", "-pthread", "-DCRAMION_CPP_SCRIPT", "-Wall", "-Wno-unused-parameter",
                    "-I" + sdk, "-I" + assets};
    }
    return {};
}

std::string joinFlags(const std::vector<std::string>& flags) {
    std::string out;
    for (const std::string& f : flags) out += f + "\n";
    return out;
}

// --- Primera directiva de un archivo (PCH) ---

std::size_t skipBlank(const std::string& s, std::size_t i) {
    while (i < s.size()) {
        const char c = s[i];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v') {
            ++i;
        } else if (c == '/' && i + 1 < s.size() && s[i + 1] == '/') {
            while (i < s.size() && s[i] != '\n') ++i;
        } else if (c == '/' && i + 1 < s.size() && s[i + 1] == '*') {
            const std::size_t end = s.find("*/", i + 2);
            if (end == std::string::npos) return s.size();
            i = end + 2;
        } else {
            break;
        }
    }
    return i;
}

// La linea logica desde i (con las continuaciones \), sin comentarios al final.
std::string logicalLine(const std::string& s, std::size_t& i) {
    std::string out;
    while (i < s.size()) {
        const char c = s[i];
        if (c == '\\' && i + 1 < s.size() && (s[i + 1] == '\n' || s[i + 1] == '\r')) {
            i += s[i + 1] == '\r' && i + 2 < s.size() && s[i + 2] == '\n' ? 3 : 2;
            continue;
        }
        if (c == '\n') {
            ++i;
            break;
        }
        if (c == '/' && i + 1 < s.size() && s[i + 1] == '/') {
            while (i < s.size() && s[i] != '\n') ++i;
            continue;
        }
        if (c == '/' && i + 1 < s.size() && s[i + 1] == '*') {
            const std::size_t end = s.find("*/", i + 2);
            i = end == std::string::npos ? s.size() : end + 2;
            out += ' ';
            continue;
        }
        if (c != '\r') out += c;
        ++i;
    }
    return out;
}

std::string trim(const std::string& s) {
    const std::size_t a = s.find_first_not_of(" \t");
    if (a == std::string::npos) return {};
    const std::size_t b = s.find_last_not_of(" \t");
    return s.substr(a, b - a + 1);
}

bool leadsToSdk(const fs::path& file, const fs::path& sdk, const fs::path& assets, int depth, std::set<std::string>& visited) {
    if (depth > 4 || !visited.insert(lower(generic(file))).second) return false;
    std::string text;
    if (!readFile(file, text)) return false;
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF && static_cast<unsigned char>(text[1]) == 0xBB &&
        static_cast<unsigned char>(text[2]) == 0xBF) {
        text.erase(0, 3);
    }
    std::size_t i = 0;
    std::string guard;  // #ifndef X visto: se acepta su #define X
    bool guard_defined = false;
    while (true) {
        i = skipBlank(text, i);
        if (i >= text.size() || text[i] != '#') return false;
        ++i;
        const std::string line = trim(logicalLine(text, i));
        std::size_t n = 0;
        while (n < line.size() && (std::isalnum(static_cast<unsigned char>(line[n])) || line[n] == '_')) ++n;
        const std::string name = line.substr(0, n);
        const std::string rest = trim(line.substr(n));
        if (name == "pragma" && rest == "once") continue;
        if (name == "ifndef" && guard.empty() && !rest.empty()) {
            guard = rest;
            continue;
        }
        if (name == "define" && !guard.empty() && !guard_defined && rest.rfind(guard, 0) == 0 &&
            (rest.size() == guard.size() || rest[guard.size()] == ' ' || rest[guard.size()] == '\t')) {
            guard_defined = true;
            continue;
        }
        if (name != "include" || rest.size() < 3) return false;
        const char open = rest[0];
        const char close = open == '<' ? '>' : (open == '"' ? '"' : 0);
        if (close == 0) return false;
        const std::size_t end = rest.find(close, 1);
        if (end == std::string::npos) return false;
        const std::string target = rest.substr(1, end - 1);
        if (target == "cramion/Script.h") return true;
        std::vector<fs::path> candidates;
        if (open == '"') candidates.push_back(file.parent_path() / fromUtf8(target));
        candidates.push_back(sdk / fromUtf8(target));
        candidates.push_back(assets / fromUtf8(target));
        for (const fs::path& c : candidates) {
            std::error_code ec;
            if (fs::is_regular_file(c, ec)) {
                // El primero que encontraria el compilador (los del sistema no son del proyecto).
                return leadsToSdk(c, sdk, assets, depth + 1, visited);
            }
        }
        return false;
    }
}

// --- Registro de un objeto ---

struct Record {
    std::string key;
    std::vector<std::string> deps;
    std::uintmax_t size = 0;
    std::int64_t time = 0;
    std::string output;    // avisos del compilador (se repiten en el registro de la compilacion)
    double seconds = 0.0;  // lo que tardo (la siguiente compilacion empieza por los que mas tardan)
};

std::optional<Record> readRecord(const fs::path& file) {
    std::string text;
    if (!readFile(file, text)) return std::nullopt;
    const json j = json::parse(text, nullptr, false);
    if (!j.is_object()) return std::nullopt;
    Record r;
    // value() lanza con otro tipo: un registro asi (tocado a mano) no vale y el
    // objeto se recompila (antes la compilacion fallaba hasta borrar obj/).
    try {
        if (j.value("v", 0) != kRecordVersion) return std::nullopt;
        r.key = j.value("key", std::string());
        r.size = j.value("size", static_cast<std::uintmax_t>(0));
        r.time = j.value("time", static_cast<std::int64_t>(0));
        r.output = j.value("output", std::string());
        r.seconds = j.value("seconds", 0.0);
    } catch (const json::exception&) {
        return std::nullopt;
    }
    if (const auto it = j.find("deps"); it != j.end() && it->is_array()) {
        for (const json& d : *it) {
            if (d.is_string()) r.deps.push_back(d.get<std::string>());
        }
    }
    if (r.key.empty()) return std::nullopt;
    return r;
}

// Un texto de un JSON nuestro (vacio si falta o es de otro tipo: value() lanzaria).
std::string jsonText(const json& j, const char* name) {
    if (!j.is_object()) return {};
    const auto it = j.find(name);
    return it != j.end() && it->is_string() ? it->get<std::string>() : std::string();
}

bool writeRecord(const fs::path& file, const Record& r, const std::string& source, bool pch) {
    json j{{"v", kRecordVersion}, {"key", r.key}, {"source", source}, {"deps", r.deps}, {"size", r.size},
           {"time", r.time}, {"pch", pch}, {"output", r.output}, {"seconds", r.seconds}};
    return writeFileAtomic(file, j.dump(1));
}

// --- Bloqueo entre procesos (dos editores con el mismo proyecto) ---

class DirLock {
public:
    ~DirLock() { release(); }
    bool acquire(const fs::path& file, const std::atomic<bool>* cancel, Clock::time_point deadline) {
        while (true) {
#if defined(_WIN32)
            handle_ = CreateFileW(file.wstring().c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
            if (handle_ != INVALID_HANDLE_VALUE) return true;
            if (GetLastError() != ERROR_SHARING_VIOLATION) return true;  // sin bloqueo (carpeta de solo lectura...): se sigue
#else
            fd_ = ::open(file.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
            if (fd_ < 0) return true;
            if (flock(fd_, LOCK_EX | LOCK_NB) == 0) return true;
            ::close(fd_);
            fd_ = -1;
#endif
            if ((cancel != nullptr && cancel->load()) || Clock::now() > deadline) return false;
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }
    void release() {
#if defined(_WIN32)
        if (handle_ != INVALID_HANDLE_VALUE) CloseHandle(handle_);
        handle_ = INVALID_HANDLE_VALUE;
#else
        if (fd_ >= 0) ::close(fd_);
        fd_ = -1;
#endif
    }

private:
#if defined(_WIN32)
    HANDLE handle_ = INVALID_HANDLE_VALUE;
#else
    int fd_ = -1;
#endif
};

// --- La compilacion ---

struct Task {
    enum class Kind { Pch, Object, Link, Legacy };
    Kind kind = Kind::Object;
    fs::path source;
    std::string source_text;  // generico
    std::string id;
    fs::path obj, tmp_obj, dep, tmp_dep, rec;
    bool want_pch = false;  // la primera directiva lleva a Script.h
    bool use_pch = false;   // se compila con -include-pch
    bool retried = false;   // ya se repitio sin PCH
    double estimate = 0.0;  // lo que se espera que tarde (los mas largos empiezan antes)
    std::vector<std::string> args;
    std::unique_ptr<Child> child;
    Clock::time_point start_wall;
    fs::file_time_type start_file{};
    // Resultado.
    bool reused = false;
    bool finished = false;
    bool ok = false;
    std::string output;
    double seconds = 0.0;
    double cpu = 0.0;
    double peak_mb = 0.0;
};

struct Build {
    const Request& r;
    Result& result;
    Toolchain tc;
    std::vector<std::string> flags;
    std::string base_key;
    fs::path dir;  // obj/<config>
    HashCache hashes;
    std::map<std::string, std::vector<std::string>> headers_by_name;  // nombre (minusculas) -> rutas
    ProcessGroup group;
    Clock::time_point t0 = Clock::now();
    Clock::time_point deadline;

    Build(const Request& request, Result& out) : r(request), result(out) {
        deadline = t0 + std::chrono::milliseconds(std::max(r.timeout_ms, 1000));
    }

    bool cancelled() const { return r.cancel != nullptr && r.cancel->load(); }

    // La clave de un objeto: todo lo que entra en el.
    std::string objectKey(const std::string& source, const std::vector<std::string>& deps) {
        KeyBuilder k;
        k.add(kKeyVersion);
        k.add(base_key);
        k.add(source);
        k.add(hashes.hash(source));
        std::vector<std::string> sorted = deps;
        std::sort(sorted.begin(), sorted.end());
        sorted.erase(std::unique(sorted.begin(), sorted.end()), sorted.end());
        for (const std::string& d : sorted) {
            k.add(d);
            const std::string h = hashes.hash(d);
            k.add(h.empty() ? std::string("<falta>") : h);
            // Una cabecera nueva con el mismo nombre en otra carpeta de Assets
            // podria taparla (#include "X.h" busca en varias): se recompila.
            const std::string name = lower(utf8(fromUtf8(d).filename()));
            if (const auto it = headers_by_name.find(name); it != headers_by_name.end()) {
                for (const std::string& other : it->second) k.add(other);
            }
        }
        return k.hex();
    }

    // La PCH: los flags, la cabecera y lo que incluye (con su fecha: clang
    // rechaza una PCH cuyas cabeceras se tocaron despues).
    std::string pchKey(const std::vector<std::string>& deps) {
        KeyBuilder k;
        k.add(objectKey(generic(r.sdk_folder / "cramion" / "Script.h"), deps));
        for (const std::string& d : deps) k.add(fileStamp(fromUtf8(d)));
        return k.hex();
    }

    // Las dependencias del archivo que dejo el compilador (sin la propia fuente).
    std::vector<std::string> readDeps(const fs::path& file, const std::string& source) {
        std::string text;
        if (!readFile(file, text)) return {};
        std::vector<std::string> deps;
        if (tc.family == Family::Msvc) {
            deps = parseMsvcDependencies(text);
            // Las del sistema (INCLUDE) no: van con la version del compilador.
            std::erase_if(deps, [&](const std::string& d) {
                const std::string l = lower(generic(fromUtf8(d)));
                for (const std::string& dir_text : tc_system_includes()) {
                    std::string prefix = lower(generic(fromUtf8(dir_text)));
                    while (!prefix.empty() && prefix.back() == '/') prefix.pop_back();
                    if (!prefix.empty() && l.rfind(prefix + "/", 0) == 0) return true;
                }
                return false;
            });
        } else {
            deps = parseMake(text);
        }
        const std::string source_lower = lower(source);
        std::vector<std::string> out;
        for (std::string& d : deps) {
            d = generic(fromUtf8(d));
            if (lower(d) == source_lower) continue;
            out.push_back(std::move(d));
        }
        return out;
    }

    const std::vector<std::string>& tc_system_includes() const {
#if defined(_WIN32)
        return tc.system_includes;
#else
        static const std::vector<std::string> none;
        return none;
#endif
    }

    std::vector<std::string> objectArgs(const Task& t) const {
        std::vector<std::string> a;
        a.push_back(tc.exe);
        a.insert(a.end(), flags.begin(), flags.end());
        if (tc.family == Family::Msvc) {
            a.push_back("/c");
            a.push_back(generic(t.source));
            a.push_back("/Fo" + generic(t.tmp_obj));
            a.push_back("/sourceDependencies");
            a.push_back(generic(t.tmp_dep));
        } else {
            if (t.use_pch) {
                a.push_back("-include-pch");
                a.push_back(generic(dir / "pch" / "Script.h.pch"));
            }
            a.push_back("-c");
            a.push_back(generic(t.source));
            a.push_back("-o");
            a.push_back(generic(t.tmp_obj));
            a.push_back("-MMD");
            a.push_back("-MF");
            a.push_back(generic(t.tmp_dep));
        }
        return a;
    }

    std::vector<std::string> pchArgs(const Task& t) const {
        std::vector<std::string> a;
        a.push_back(tc.exe);
        a.insert(a.end(), flags.begin(), flags.end());
        a.insert(a.end(), {"-x", "c++-header", generic(t.source), "-o", generic(t.tmp_obj), "-MMD", "-MF", generic(t.tmp_dep)});
        return a;
    }

    bool startTask(Task& t) {
        t.child = std::make_unique<Child>();
        t.start_wall = Clock::now();
        t.start_file = fs::file_time_type::clock::now();
        std::string error;
#if defined(_WIN32)
        const std::wstring* env = tc.environment.empty() ? nullptr : &tc.environment;
#else
        const void* env = nullptr;
#endif
        if (!t.child->start(group, t.args, env, error)) {
            t.finished = true;
            t.ok = false;
            t.output = error + "\n";
            t.child.reset();
            return false;
        }
        if (r.progress != nullptr) ++r.progress->running;
        return true;
    }

    // Algun archivo que entra en el objeto se guardo mientras se compilaba (el
    // compilador pudo leer la version anterior): el objeto vale para esta DLL
    // pero no se registra (la siguiente compilacion lo repite). Solo cuenta una
    // fecha entre el principio y el final de la compilacion: un archivo con la
    // fecha en el futuro (copiado de otro equipo, reloj adelantado) no cambio
    // ahora y no deja el objeto sin registro para siempre.
    bool changedDuring(const Task& t, const std::vector<std::string>& deps) {
        const fs::file_time_type end = fs::file_time_type::clock::now();
        const auto during = [&](const fs::path& file) {
            std::error_code ec;
            const auto time = fs::last_write_time(file, ec);
            return !ec && time > t.start_file && time <= end;
        };
        for (const std::string& d : deps) {
            if (during(fromUtf8(d))) return true;
        }
        return during(t.source);
    }
};

std::string fileId(const fs::path& source) {
    const std::string key = lower(generic(source));
    return utf8(source.stem()) + "-" + hex64(project::xxh64(key.data(), key.size())).substr(0, 10);
}

// La salida del compilador de una tarea, terminada en salto de linea.
std::string taskLog(const Task& t) { return t.output.empty() ? std::string() : t.output + (t.output.back() == '\n' ? "" : "\n"); }

// Borra los objetos de fuentes que ya no estan y los temporales.
void pruneStale(const fs::path& dir, const std::set<std::string>& live_ids) {
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        const std::string name = utf8(it->path().filename());
        if (name.empty() || name[0] == '.') continue;
        if (name == "link.rec") continue;
        const std::string ext = lower(utf8(it->path().extension()));
        if (ext != ".o" && ext != ".obj" && ext != ".rec" && ext != ".d" && ext != ".json" && ext != ".tmp") continue;
        const std::string id = utf8(fromUtf8(name).stem());
        if (ext == ".tmp" || !live_ids.contains(id)) removeQuiet(it->path());
    }
}

// Solo las kKeptConfigs carpetas de objetos usadas mas recientemente.
void pruneConfigs(const fs::path& obj_root, const fs::path& current) {
    std::error_code ec;
    std::vector<std::pair<fs::file_time_type, fs::path>> dirs;
    for (fs::directory_iterator it(obj_root, ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_directory(ec)) continue;
        std::error_code mec;
        const auto t = fs::last_write_time(it->path() / kConfigMarker, mec);
        if (mec) continue;  // no es nuestra
        dirs.emplace_back(t, it->path());
    }
    std::sort(dirs.begin(), dirs.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    for (std::size_t i = 0; i < dirs.size(); ++i) {
        if (i < kKeptConfigs || dirs[i].second == current) continue;
        std::error_code rec;
        fs::remove_all(dirs[i].second, rec);
    }
}

// Las DLL anteriores de la carpeta de salida (menos la nueva y las que se guardan).
void cleanOutputs(const Request& r, const fs::path& output) {
    std::set<std::string> keep;
    const auto add = [&](const fs::path& p) {
        if (p.empty()) return;
        keep.insert(lower(generic(p.parent_path() / p.stem())));
    };
    add(output);
    for (const fs::path& k : r.keep) add(k);
    std::error_code ec;
    for (fs::directory_iterator it(output.parent_path(), ec), end; !ec && it != end; it.increment(ec)) {
        const std::string ext = lower(utf8(it->path().extension()));
#if defined(_WIN32)
        const bool ours = ext == ".dll" || ext == ".pdb" || ext == ".lib" || ext == ".exp" || ext == ".ilk" || ext == ".a";
#else
        const bool ours = ext == ".so";
#endif
        if (!ours || utf8(it->path().filename()).rfind("scripts_", 0) != 0) continue;
        if (keep.contains(lower(generic(it->path().parent_path() / it->path().stem())))) continue;
        removeQuiet(it->path());
    }
}

fs::path pdbFor(const fs::path& output) { return output.parent_path() / (output.stem().native() + fs::path(".pdb").native()); }

// El enlace escribe la DLL en `output` (un temporal: se mueve a su sitio al
// terminar bien) y sus simbolos en `pdb` (el definitivo, junto a la DLL final).
// portable: la DLL nombra su .pdb sin la carpeta (Request::portable_paths).
std::vector<std::string> linkArgs(const Toolchain& tc, const fs::path& output, const fs::path& pdb_file, const fs::path& rsp,
                                  bool portable) {
    const std::string out = generic(output);
    const std::string pdb = generic(pdb_file);
    if (portable && tc.family == Family::MingwClang) {
        return {tc.exe, "--target=x86_64-w64-mingw32", "-shared", "-static", "-g", "-Wl,--pdb=" + pdb,
                "-Wl,-Xlink=-pdbaltpath:%_PDB%", "@" + generic(rsp), "-o", out};
    }
    if (portable && tc.family == Family::MsvcClang) {
        return {tc.exe, "-shared", "-fuse-ld=lld", "-fms-runtime-lib=dll", "-g", "-Wl,/debug", "-Wl,/pdb:" + pdb,
                "-Wl,/pdbaltpath:%_PDB%", "@" + generic(rsp), "-o", out};
    }
    switch (tc.family) {
        case Family::MingwClang:
            return {tc.exe, "--target=x86_64-w64-mingw32", "-shared", "-static", "-g", "-Wl,--pdb=" + pdb, "@" + generic(rsp), "-o", out};
        case Family::MsvcClang:
            return {tc.exe, "-shared", "-fuse-ld=lld", "-fms-runtime-lib=dll", "-g", "-Wl,/debug", "-Wl,/pdb:" + pdb, "@" + generic(rsp),
                    "-o", out};
        case Family::Msvc:
            return {tc.linker, "/nologo", "/DLL", "/DEBUG", "/PDB:" + pdb, "/OUT:" + out, "@" + generic(rsp)};
        case Family::PosixClang:
        case Family::Gcc: return {tc.exe, "-shared", "-pthread", "-g", "@" + generic(rsp), "-o", out};
    }
    return {};
}

// Ejecuta las tareas con `jobs` procesos a la vez. Las que quieren PCH esperan a
// la tarea de la PCH (si la hay). on_done se llama al terminar cada una.
template <typename OnDone>
void runTasks(Build& b, std::vector<Task*>& queue, Task* pch_task, int jobs, OnDone on_done, bool& pch_ready) {
    std::vector<Task*> running;
    std::size_t next = 0;
    while (true) {
        // Cancelar o tiempo maximo: todos mueren.
        if (b.cancelled() || Clock::now() > b.deadline) {
            for (Task* t : running) {
                if (t->child) t->child->kill();
            }
            for (Task* t : running) {
                if (t->child) {
                    t->child->close();
                    t->child.reset();
                }
                if (b.r.progress != nullptr) --b.r.progress->running;
            }
            if (b.cancelled()) b.result.cancelled = true;
            else b.result.timed_out = true;
            return;
        }
        // Arrancar las que toquen.
        bool pch_pending = pch_task != nullptr && !pch_task->finished;
        while (static_cast<int>(running.size()) < jobs && next < queue.size()) {
            // La siguiente que pueda empezar (las de la PCH esperan a que este).
            std::size_t pick = queue.size();
            for (std::size_t i = next; i < queue.size(); ++i) {
                Task* t = queue[i];
                if (t == nullptr) continue;
                if (t->want_pch && pch_pending && t != pch_task) continue;
                pick = i;
                break;
            }
            if (pick == queue.size()) break;
            Task* t = queue[pick];
            queue[pick] = nullptr;
            while (next < queue.size() && queue[next] == nullptr) ++next;
            if (t->kind == Task::Kind::Object) {
                t->use_pch = t->want_pch && pch_ready && !t->retried;
                t->args = b.objectArgs(*t);
            }
            if (b.startTask(*t)) {
                running.push_back(t);
            } else {
                on_done(*t);
            }
            pch_pending = pch_task != nullptr && !pch_task->finished;
        }
        if (running.empty()) {
            if (next >= queue.size()) return;
            // Nada en marcha y todo lo que queda espera a una PCH que no esta: no deberia pasar.
            if (pch_task != nullptr && pch_task->finished) continue;
            return;
        }
        std::vector<Child*> children;
        for (Task* t : running) children.push_back(t->child.get());
        waitAny(children, 15);
        for (std::size_t i = 0; i < running.size();) {
            Task* t = running[i];
            if (!t->child->poll()) {
                ++i;
                continue;
            }
            t->output = std::move(t->child->output);
            t->cpu = t->child->cpu;
            t->peak_mb = t->child->peak_mb;
            t->seconds = since(t->start_wall);
            const int code = t->child->code;
            t->child->close();
            t->child.reset();
            if (b.r.progress != nullptr) --b.r.progress->running;
            b.result.cpu_seconds += t->cpu;
            t->ok = code == 0;
            t->finished = true;
            running.erase(running.begin() + static_cast<std::ptrdiff_t>(i));
            const bool requeue = on_done(*t);
            if (requeue) {
                // Otra vez (sin PCH): al final de la cola.
                t->finished = false;
                queue.push_back(t);
            }
        }
    }
}

// --- Como antes de la 3.1: todo en un solo proceso ---

Result buildLegacy(const Request& r, Result& result) {
    Build b(r, result);
    std::string error;
    if (!resolveToolchain(r, b.tc, error)) {
        result.log = error + "\n";
        return result;
    }
    const Toolchain& tc = b.tc;
    result.config = tc.short_name + " -O" + std::to_string(r.optimization) + " (un proceso)";
    std::error_code ec;
    fs::create_directories(r.output.parent_path(), ec);
    const fs::path rsp = r.output.parent_path() / "build.rsp";
    const fs::path pdb = pdbFor(r.output);
    {
        std::ofstream f(rsp, std::ios::binary);
        const auto q = [](const fs::path& p) { return "\"" + generic(p) + "\""; };
        const std::string opt = optFlag(tc, r.optimization);
        switch (tc.family) {
            case Family::MingwClang:
                f << "--target=x86_64-w64-mingw32 -std=c++20 " << opt << " -g -gcodeview -shared -static -Wl,--pdb=" << q(pdb)
                  << " -DCRAMION_CPP_SCRIPT -Wall -Wno-unused-parameter -Wno-unused-private-field\n";
                break;
            case Family::MsvcClang:
                f << "-std=c++20 " << opt << " -fms-runtime-lib=dll -g -gcodeview -shared -fuse-ld=lld -Wl,/debug -Wl,/pdb:" << q(pdb)
                  << " -D_CRT_SECURE_NO_WARNINGS -DCRAMION_CPP_SCRIPT -Wall -Wno-unused-parameter -Wno-unused-private-field\n";
                break;
            case Family::Msvc:
                f << "/nologo /std:c++20 /EHsc /MD /Zi /utf-8 /W3 /Zc:__cplusplus " << opt << " /D_CRT_SECURE_NO_WARNINGS /DCRAMION_CPP_SCRIPT\n";
                break;
            case Family::PosixClang:
            case Family::Gcc:
                f << "-std=c++20 " << opt << " -g -fPIC -shared -pthread -DCRAMION_CPP_SCRIPT -Wall -Wno-unused-parameter"
                  << (tc.family == Family::Gcc ? "" : " -Wno-unused-private-field") << "\n";
                break;
        }
        for (const std::string& flag : portableFlags(tc, r)) f << "\"" << flag << "\"\n";
        const char* inc = tc.family == Family::Msvc ? "/I" : "-I";
        f << inc << q(r.sdk_folder) << " " << inc << q(r.assets_root) << "\n";
        for (const fs::path& s : r.sources) f << q(s) << "\n";
        f << q(r.sdk_folder / "cramion" / "ScriptMain.cpp") << "\n";
        if (tc.family == Family::Msvc) {
            f << "/LD /Fe:" << q(r.output) << " /Fo:" << q(r.output.parent_path() / "") << " /Fd:" << q(r.output.parent_path() / "vc.pdb")
              << "\n/link /DEBUG /PDB:" << q(pdb) << "\n";
        } else {
            f << "-o " << q(r.output) << "\n";
        }
    }
    Task t;
    t.kind = Task::Kind::Legacy;
    t.args = {tc.exe, "@" + generic(rsp)};
    const int total = static_cast<int>(r.sources.size()) + 1;
    if (r.progress != nullptr) r.progress->total = total;
    std::vector<Task*> queue{&t};
    bool pch_ready = false;
    runTasks(b, queue, nullptr, 1, [](Task&) { return false; }, pch_ready);
    result.log = t.output;
    result.compiled = total;
    result.compile_seconds = t.seconds;
    result.ok = t.finished && t.ok && fs::exists(r.output, ec);
    if (r.progress != nullptr) r.progress->done = total;
    if (result.ok) {
        result.linked = true;
        result.output = r.output;
        cleanOutputs(r, r.output);
    } else if (t.finished) {
        result.failed = 1;
    }
    FileReport report;
    report.source = "(todos en un proceso)";
    report.ok = t.ok;
    report.seconds = t.seconds;
    report.cpu_seconds = t.cpu;
    report.peak_mb = t.peak_mb;
    result.files.push_back(report);
    result.total_seconds = since(b.t0);
    return result;
}

}  // namespace

std::vector<std::string> parseDepfile(const std::string& text) { return parseMake(text); }

std::vector<std::string> parseMsvcDependencies(const std::string& text) {
    std::vector<std::string> out;
    const json j = json::parse(text, nullptr, false);
    if (!j.is_object()) return out;
    const auto data = j.find("Data");
    if (data == j.end() || !data->is_object()) return out;
    const auto includes = data->find("Includes");
    if (includes == data->end() || !includes->is_array()) return out;
    for (const json& i : *includes) {
        if (i.is_string()) out.push_back(i.get<std::string>());
    }
    return out;
}

bool startsWithSdkHeader(const fs::path& file, const fs::path& sdk_folder, const fs::path& assets_root) {
    std::set<std::string> visited;
    return leadsToSdk(file, sdk_folder, assets_root, 0, visited);
}

int defaultJobs() {
    const unsigned cores = std::thread::hardware_concurrency();
    int jobs = cores > 1 ? static_cast<int>(cores) - 1 : 1;
    std::uint64_t memory = 0;
#if defined(_WIN32)
    MEMORYSTATUSEX status{};
    status.dwLength = sizeof(status);
    if (GlobalMemoryStatusEx(&status)) memory = status.ullTotalPhys;
#else
    const long pages = sysconf(_SC_PHYS_PAGES);
    const long page = sysconf(_SC_PAGE_SIZE);
    if (pages > 0 && page > 0) memory = static_cast<std::uint64_t>(pages) * static_cast<std::uint64_t>(page);
#endif
    if (memory > 0) {
        const int by_memory = static_cast<int>(memory / (1536ull << 20));
        jobs = std::min(jobs, std::max(by_memory, 1));
    }
    return std::clamp(jobs, 1, 60);
}

// La carpeta de los objetos de una configuracion: "clang-mingw -O1 1a2b3c4d"
// (con "-gl": solo lineas de depuracion) y el hash del compilador y los flags.
static std::string configFolder(const Toolchain& tc, const Request& r, const std::string& flags_text) {
    KeyBuilder k;
    k.add(tc.identity);
    k.add(flags_text);
    const bool lines = r.line_tables_only && tc.family != Family::Msvc;
    return tc.short_name + " -O" + std::to_string(std::clamp(r.optimization, 0, 2)) + (lines ? " -gl " : " ") + k.hex().substr(0, 8);
}

std::string configName(const Request& r) {
    Toolchain tc;
    std::string error;
    if (!resolveToolchain(r, tc, error)) return {};
    return configFolder(tc, r, joinFlags(compileFlags(tc, r)));
}

Result build(const Request& r) {
    Result result;
    result.jobs = std::clamp(r.jobs > 0 ? r.jobs : defaultJobs(), 1, 60);
    if (r.progress != nullptr) r.progress->reset();
    if (!r.incremental) {
        result.jobs = 1;
        return buildLegacy(r, result);
    }
    Build b(r, result);
    std::string error;
    if (!resolveToolchain(r, b.tc, error)) {
        result.log = error + "\n";
        result.total_seconds = since(b.t0);
        return result;
    }
    const Toolchain& tc = b.tc;
    b.flags = compileFlags(tc, r);
    const std::string flags_text = joinFlags(b.flags);
    result.config = configFolder(tc, r, flags_text);
    b.dir = r.obj_root / fromUtf8(result.config);
    std::error_code ec;
    fs::create_directories(b.dir / "tmp", ec);
    fs::create_directories(r.output.parent_path(), ec);
    DirLock lock;
    if (!lock.acquire(b.dir / ".lock", r.cancel, b.deadline)) {
        result.cancelled = b.cancelled();
        result.timed_out = !result.cancelled;
        result.log = "otra compilacion de los scripts usa la misma carpeta (" + generic(b.dir) + ")\n";
        result.total_seconds = since(b.t0);
        return result;
    }
    // Marca de uso (las carpetas de flags que no se usan se borran).
    {
        std::ofstream(b.dir / kConfigMarker, std::ios::binary | std::ios::trunc) << tc.identity << "\n" << flags_text;
    }
    pruneConfigs(r.obj_root, b.dir);
    // Temporales de una compilacion anterior cortada.
    for (fs::directory_iterator it(b.dir / "tmp", ec), end; !ec && it != end; it.increment(ec)) removeQuiet(it->path());

    // El SDK entero (cramion/*) entra en todas las claves.
    std::string sdk_hash;
    {
        KeyBuilder k;
        std::vector<fs::path> files;
        for (fs::directory_iterator it(r.sdk_folder / "cramion", ec), end; !ec && it != end; it.increment(ec)) {
            if (it->is_regular_file(ec)) files.push_back(it->path());
        }
        std::sort(files.begin(), files.end());
        for (const fs::path& f : files) {
            k.add(utf8(f.filename()));
            k.add(b.hashes.hash(generic(f)));
        }
        sdk_hash = k.hex();
    }
    {
        KeyBuilder k;
        k.add(tc.identity);
        k.add(flags_text);
        k.add(sdk_hash);
        b.base_key = k.hex();
    }
    for (const fs::path& h : r.headers) b.headers_by_name[lower(utf8(h.filename()))].push_back(generic(h));
    for (auto& [name, list] : b.headers_by_name) std::sort(list.begin(), list.end());

    // Las tareas: una por fuente y ScriptMain.cpp del SDK al final (como antes).
    std::vector<fs::path> sources = r.sources;
    sources.push_back(r.sdk_folder / "cramion" / "ScriptMain.cpp");
    std::vector<std::unique_ptr<Task>> tasks;
    std::set<std::string> live_ids;
    for (const fs::path& s : sources) {
        auto t = std::make_unique<Task>();
        t->kind = Task::Kind::Object;
        t->source = s;
        t->source_text = generic(s);
        t->id = fileId(s);
        // Dos fuentes con el mismo nombre en carpetas distintas: el id lleva el hash de la ruta.
        live_ids.insert(t->id);
        t->obj = b.dir / fromUtf8(t->id + tc.obj_ext);
        t->rec = b.dir / fromUtf8(t->id + ".rec");
        t->dep = b.dir / fromUtf8(t->id + (tc.family == Family::Msvc ? ".json" : ".d"));
        t->tmp_obj = b.dir / "tmp" / fromUtf8(t->id + tc.obj_ext);
        t->tmp_dep = b.dir / "tmp" / fromUtf8(t->id + (tc.family == Family::Msvc ? ".json" : ".d"));
        tasks.push_back(std::move(t));
    }
    const int total = static_cast<int>(tasks.size());
    if (r.progress != nullptr) r.progress->total = total;

    // Que se reutiliza: registro valido, misma clave y el objeto intacto.
    std::vector<Task*> to_compile;
    for (auto& t : tasks) {
        const std::optional<Record> rec = readRecord(t->rec);
        bool valid = false;
        if (rec) {
            std::error_code fe;
            const auto size = fs::file_size(t->obj, fe);
            const std::int64_t time = fe ? 0 : fileTime(t->obj, fe);
            valid = !fe && size == rec->size && time == rec->time && rec->key == b.objectKey(t->source_text, rec->deps);
        }
        if (valid) {
            t->reused = true;
            t->finished = true;
            t->ok = true;
            t->output = rec->output;
            ++result.reused;
            if (r.progress != nullptr) {
                ++r.progress->reused;
                ++r.progress->done;
            }
        } else {
            // Lo que tardo la ultima vez (o, sin registro, por su tamano: ~20 KB
            // por segundo) para empezar por los mas largos: con varios procesos a
            // la vez, un archivo enorme al final lo alargaria todo.
            if (rec && rec->seconds > 0.0) {
                t->estimate = rec->seconds;
            } else {
                std::error_code se;
                const auto size = fs::file_size(t->source, se);
                t->estimate = se ? 1.0 : 1.0 + static_cast<double>(size) / 20000.0;
            }
            // El registro viejo fuera antes de nada: si se corta, el objeto no vale.
            removeQuiet(t->rec);
            to_compile.push_back(t.get());
        }
    }
    std::stable_sort(to_compile.begin(), to_compile.end(), [](const Task* a, const Task* b) { return a->estimate > b->estimate; });

    // La PCH, si algun .cpp por compilar la puede usar.
    std::unique_ptr<Task> pch_task;
    bool pch_ready = false;
    const fs::path pch_file = b.dir / "pch" / "Script.h.pch";
    const fs::path pch_rec = b.dir / "pch" / "Script.h.rec";
    if (tc.pch && r.pch && !to_compile.empty()) {
        for (Task* t : to_compile) {
            if (t->source == sources.back()) continue;  // ScriptMain.cpp
            t->want_pch = startsWithSdkHeader(t->source, r.sdk_folder, r.assets_root);
        }
        const bool wanted = std::any_of(to_compile.begin(), to_compile.end(), [](const Task* t) { return t->want_pch; });
        if (wanted) {
            fs::create_directories(b.dir / "pch", ec);
            const std::optional<Record> rec = readRecord(pch_rec);
            const std::string script_h = generic(r.sdk_folder / "cramion" / "Script.h");
            bool valid = false;
            if (rec) {
                std::error_code fe;
                const auto size = fs::file_size(pch_file, fe);
                const std::int64_t time = fe ? 0 : fileTime(pch_file, fe);
                valid = !fe && size == rec->size && time == rec->time && rec->key == b.pchKey(rec->deps);
            }
            if (valid) {
                pch_ready = true;
            } else {
                removeQuiet(pch_rec);
                pch_task = std::make_unique<Task>();
                pch_task->kind = Task::Kind::Pch;
                pch_task->source = r.sdk_folder / "cramion" / "Script.h";
                pch_task->source_text = script_h;
                pch_task->id = "Script.h";
                pch_task->obj = pch_file;
                pch_task->rec = pch_rec;
                pch_task->tmp_obj = b.dir / "tmp" / "Script.h.pch";
                pch_task->tmp_dep = b.dir / "tmp" / "Script.h.pch.d";
                pch_task->args = b.pchArgs(*pch_task);
            }
        }
    }

    // Enlace: si no hay nada que compilar y el ultimo enlace fue de estos mismos
    // objetos (y su DLL sigue ahi), se reutiliza.
    const fs::path link_rec = b.dir / "link.rec";
    std::string link_key;
    const auto computeLinkKey = [&] {
        KeyBuilder k;
        k.add(tc.identity);
        k.add(joinFlags(linkArgs(tc, fs::path("salida"), fs::path("salida.pdb"), fs::path("objetos"), r.portable_paths)));
        for (const auto& t : tasks) {
            const std::optional<Record> rec = readRecord(t->rec);
            k.add(t->id);
            k.add(rec ? rec->key : std::string("<sin registro>"));
        }
        return k.hex();
    };
    result.prepare_seconds = since(b.t0);
    if (to_compile.empty()) {
        link_key = computeLinkKey();
        std::string text;
        if (readFile(link_rec, text)) {
            const json j = json::parse(text, nullptr, false);
            if (jsonText(j, "key") == link_key) {
                const fs::path previous = fromUtf8(jsonText(j, "output"));
                std::error_code pe;
                // Solo una de la misma carpeta (la del editor no sirve para exportar ni al reves).
                if (!previous.empty() && lower(generic(previous.parent_path())) == lower(generic(r.output.parent_path())) &&
                    fs::exists(previous, pe)) {
                    result.ok = true;
                    result.linked = false;
                    result.output = previous;
                    for (const auto& t : tasks) {
                        result.log += taskLog(*t);
                        FileReport fr;
                        fr.source = t->source_text;
                        fr.reused = true;
                        fr.ok = true;
                        result.files.push_back(fr);
                    }
                    pruneStale(b.dir, live_ids);
                    result.total_seconds = since(b.t0);
                    return result;
                }
            }
        }
    }

    // Compilar: la PCH y, a la vez, los que no la usan; los mas largos primero.
    const auto t_compile = Clock::now();
    std::vector<Task*> queue;
    if (pch_task) queue.push_back(pch_task.get());
    for (Task* t : to_compile) queue.push_back(t);
    const auto on_done = [&](Task& t) -> bool {
        if (t.kind == Task::Kind::Pch) {
            std::error_code fe;
            if (t.ok && fs::exists(t.tmp_obj, fe)) {
                const std::vector<std::string> deps = b.readDeps(t.tmp_dep, t.source_text);
                fs::rename(t.tmp_obj, t.obj, fe);
                if (!fe) {
                    Record rec;
                    rec.deps = deps;
                    rec.key = b.pchKey(deps);
                    rec.size = fs::file_size(t.obj, fe);
                    rec.time = fe ? 0 : fileTime(t.obj, fe);
                    if (!fe && !b.changedDuring(t, deps)) writeRecord(t.rec, rec, t.source_text, false);
                    pch_ready = true;
                    result.pch_built = true;
                }
            }
            if (!pch_ready) {
                // Sin PCH: cada .cpp como siempre (se avisa en el registro).
                result.log += "[C++] la cabecera precompilada (cramion/Script.h) no se pudo crear; se compila sin ella\n" + t.output;
            }
            removeQuiet(t.tmp_dep);
            return false;
        }
        // Un objeto.
        if (r.progress != nullptr) ++r.progress->done;
        std::error_code fe;
        if (t.ok && fs::exists(t.tmp_obj, fe)) {
            const std::vector<std::string> deps = b.readDeps(t.tmp_dep, t.source_text);
            removeQuiet(t.rec);
            fs::rename(t.tmp_obj, t.obj, fe);
            if (fe) {
                t.ok = false;
                t.output += "no se pudo mover " + generic(t.tmp_obj) + " a " + generic(t.obj) + ": " + fe.message() + "\n";
            } else {
                fs::rename(t.tmp_dep, t.dep, fe);
                Record rec;
                rec.deps = deps;
                rec.key = b.objectKey(t.source_text, deps);
                rec.size = fs::file_size(t.obj, fe);
                rec.time = fe ? 0 : fileTime(t.obj, fe);
                rec.output = t.output;
                rec.seconds = t.seconds;
                // Cambio algo mientras compilaba: el objeto sirve para enlazar ahora, pero
                // sin registro (la siguiente compilacion lo repite con lo de ahora).
                if (!fe && !b.changedDuring(t, deps)) writeRecord(t.rec, rec, t.source_text, t.use_pch);
            }
        } else {
            t.ok = false;
            // Fallo con la PCH por la propia PCH (rara vez: otro clang la toco): una vez mas sin ella.
            if (t.use_pch && !t.retried &&
                (t.output.find("precompiled header") != std::string::npos || t.output.find(".pch") != std::string::npos)) {
                t.retried = true;
                // Queda en el registro por que (sin "error:": no es un error del script y la compilacion sigue).
                std::string why;
                std::istringstream lines(t.output);
                for (std::string line; std::getline(lines, line);) {
                    if (line.find("precompiled header") == std::string::npos && line.find(".pch") == std::string::npos) continue;
                    if (!line.empty() && line.back() == '\r') line.pop_back();
                    const std::size_t at = line.rfind("error: ");
                    why = at == std::string::npos ? line : line.substr(at + 7);
                    break;
                }
                result.log += "[C++] " + generic(t.source.filename()) + ": otra vez sin la cabecera precompilada (" + why + ")\n";
                t.output.clear();
                if (r.progress != nullptr) --r.progress->done;
                removeQuiet(t.tmp_obj);
                removeQuiet(t.tmp_dep);
                return true;
            }
        }
        if (!t.ok) {
            removeQuiet(t.tmp_obj);
            removeQuiet(t.tmp_dep);
        }
        if (t.use_pch && t.ok) ++result.pch_used;
        return false;
    };
    runTasks(b, queue, pch_task.get(), result.jobs, on_done, pch_ready);
    result.compile_seconds = since(t_compile);

    // El registro: la salida de cada archivo en orden (reutilizados tambien: sus avisos).
    for (const auto& t : tasks) {
        if (t->reused || t->finished) result.log += taskLog(*t);
        FileReport fr;
        fr.source = t->source_text;
        fr.reused = t->reused;
        fr.ok = t->ok && t->finished;
        fr.pch = t->use_pch;
        fr.seconds = t->seconds;
        fr.cpu_seconds = t->cpu;
        fr.peak_mb = t->peak_mb;
        result.files.push_back(fr);
        if (!t->reused && t->finished) {
            if (t->ok) ++result.compiled;
            else ++result.failed;
        }
    }
    if (result.cancelled || result.timed_out) {
        for (fs::directory_iterator it(b.dir / "tmp", ec), end; !ec && it != end; it.increment(ec)) removeQuiet(it->path());
        result.log += result.cancelled ? "[C++] compilacion cancelada\n"
                                       : "[C++] la compilacion tardo mas de " + std::to_string(r.timeout_ms / 60000) +
                                             " min: se corto\n";
        result.total_seconds = since(b.t0);
        return result;
    }
    if (result.failed > 0) {
        result.total_seconds = since(b.t0);
        return result;
    }

    // Enlazar.
    const auto t_link = Clock::now();
    if (r.progress != nullptr) r.progress->linking = true;
    const fs::path rsp = b.dir / "link.rsp";
    {
        std::ofstream f(rsp, std::ios::binary | std::ios::trunc);
        for (const auto& t : tasks) f << "\"" << generic(t->obj) << "\"\n";
    }
    removeQuiet(r.output);
    // A un temporal y despues a su sitio: si el enlace se corta (el editor se
    // cierra), en la carpeta de la DLL no queda una a medias que parezca la
    // ultima (setBuildFolder carga la mas nueva).
    const fs::path linked = b.dir / "tmp" / r.output.filename();
    removeQuiet(linked);
    Task link;
    link.kind = Task::Kind::Link;
    link.args = linkArgs(tc, linked, pdbFor(r.output), rsp, r.portable_paths);
    std::vector<Task*> link_queue{&link};
    bool no_pch = false;
    runTasks(b, link_queue, nullptr, 1, [](Task&) { return false; }, no_pch);
    if (r.progress != nullptr) r.progress->linking = false;
    result.link_seconds = since(t_link);
    if (!link.output.empty()) result.log += link.output + (link.output.back() == '\n' ? "" : "\n");
    if (result.cancelled || result.timed_out) {
        removeQuiet(linked);
        removeQuiet(r.output);
        result.log += result.cancelled ? "[C++] compilacion cancelada\n" : "[C++] el enlace tardo demasiado: se corto\n";
        result.total_seconds = since(b.t0);
        return result;
    }
    result.ok = link.finished && link.ok && fs::exists(linked, ec);
    if (result.ok) {
        fs::rename(linked, r.output, ec);
        if (ec) {
            result.ok = false;
            result.log += "[C++] no se pudo mover la DLL enlazada a " + generic(r.output) + ": " + ec.message() + "\n";
        }
    }
    removeQuiet(linked);
    if (result.ok) {
        result.linked = true;
        result.output = r.output;
        if (link_key.empty()) link_key = computeLinkKey();
        writeFileAtomic(link_rec, json{{"key", link_key}, {"output", generic(r.output)}}.dump());
        cleanOutputs(r, r.output);
        pruneStale(b.dir, live_ids);
    } else {
        removeQuiet(link_rec);
    }
    result.total_seconds = since(b.t0);
    return result;
}

}  // namespace cramion::scripting::cppbuild
