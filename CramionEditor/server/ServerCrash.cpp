#include "ServerCrash.h"

// Cierres del servidor dedicado: ver ServerCrash.h. Es la misma idea que los
// del editor y el reproductor (LoadingScreen.cpp), sin el cuadro de error: el
// servidor escribe el informe y termina (nadie tiene que cerrar nada).

#include <algorithm>
#include <array>
#include <atomic>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <exception>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <streambuf>
#include <utility>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// clang-format off
#include <dbghelp.h>
#include <psapi.h>
// clang-format on
#else
#include <cerrno>
#include <dlfcn.h>
#include <execinfo.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/types.h>
#include <ucontext.h>
#include <unistd.h>
#endif

namespace cramion::server {

namespace {

std::string g_app_name = "CramionServer";
std::filesystem::path g_folder;

// Ultimas lineas de la consola (migas de pan) y datos del contexto. El
// manejador solo las lee si puede coger el mutex: un cierre con el mutex
// cogido no se queda colgado.
constexpr std::size_t kCrumbs = 120;
std::mutex g_crumb_mutex;
std::array<std::string, kCrumbs> g_crumbs;
std::size_t g_crumb_next = 0;
std::size_t g_crumb_count = 0;
std::mutex g_context_mutex;
std::vector<std::pair<std::string, std::string>> g_context;

void pushCrumb(std::string line) {
    if (line.size() > 400) {
        line.resize(400);
        line += "...";
    }
    std::lock_guard<std::mutex> lock(g_crumb_mutex);
    g_crumbs[g_crumb_next] = std::move(line);
    g_crumb_next = (g_crumb_next + 1) % kCrumbs;
    g_crumb_count = std::min(g_crumb_count + 1, kCrumbs);
}

// std::cout y std::cerr pasan por aqui: salen a la consola como siempre y
// cada linea completa se guarda tambien para el informe.
class TeeBuffer : public std::streambuf {
public:
    explicit TeeBuffer(std::streambuf* target) : target_(target) {}

protected:
    // Cada linea completa se vacia al destino: con la salida redirigida a un
    // archivo (el registro de "Jugar en red" del editor, un servicio) se ve al
    // momento y no a bloques de 4 KB.
    int_type overflow(int_type ch) override {
        if (traits_type::eq_int_type(ch, traits_type::eof())) return traits_type::not_eof(ch);
        const char c = traits_type::to_char_type(ch);
        collect(&c, 1);
        const int_type result = target_->sputc(c);
        if (c == '\n') target_->pubsync();
        return result;
    }
    std::streamsize xsputn(const char* s, std::streamsize n) override {
        collect(s, n);
        const std::streamsize written = target_->sputn(s, n);
        if (n > 0 && std::char_traits<char>::find(s, static_cast<std::size_t>(n), '\n') != nullptr) target_->pubsync();
        return written;
    }
    int sync() override { return target_->pubsync(); }

private:
    void collect(const char* s, std::streamsize n) {
        std::lock_guard<std::mutex> lock(mutex_);
        for (std::streamsize i = 0; i < n; ++i) {
            if (s[i] == '\n') {
                if (!line_.empty() && line_.back() == '\r') line_.pop_back();
                pushCrumb(std::move(line_));
                line_.clear();
            } else if (line_.size() < 2000) {
                line_.push_back(s[i]);
            }
        }
    }

    std::streambuf* target_;
    std::mutex mutex_;
    std::string line_;
};

[[maybe_unused]] std::string utf8(const std::filesystem::path& p) {
    const std::u8string text = p.u8string();
    return std::string(text.begin(), text.end());
}

[[maybe_unused]] std::string timeStamp() {
    const std::time_t now = std::time(nullptr);
    std::tm local{};
#if defined(_WIN32)
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    char stamp[32];
    std::strftime(stamp, sizeof(stamp), "%Y%m%d_%H%M%S", &local);
    return stamp;
}

#if defined(_WIN32)

std::string hex(std::uint64_t v) {
    char b[32];
    std::snprintf(b, sizeof(b), "0x%llx", static_cast<unsigned long long>(v));
    return b;
}

const char* exceptionName(DWORD code) {
    switch (code) {
        case EXCEPTION_ACCESS_VIOLATION: return "acceso a memoria no valida (ACCESS_VIOLATION)";
        case EXCEPTION_STACK_OVERFLOW: return "desbordamiento de pila (STACK_OVERFLOW)";
        case EXCEPTION_INT_DIVIDE_BY_ZERO: return "division entera por cero";
        case EXCEPTION_ILLEGAL_INSTRUCTION: return "instruccion ilegal";
        case EXCEPTION_ARRAY_BOUNDS_EXCEEDED: return "fuera de los limites de un array";
        case EXCEPTION_IN_PAGE_ERROR: return "error de pagina (disco o archivo mapeado)";
        case 0xC0000409: return "fallo rapido (__fastfail / pila corrupta)";
        case 0xE0000001: return "std::terminate (excepcion de C++ sin capturar)";
        case 0xE0000002: return "abort()";
        case 0xE0000003: return "llamada a una funcion virtual pura";
        case 0xE0000004: return "parametro no valido en la biblioteca de C";
        case 0xE06D7363: return "excepcion de C++ sin capturar";
        default: return "excepcion";
    }
}

// Escribe el minidump y el informe; devuelve la ruta del informe.
std::filesystem::path writeReport(EXCEPTION_POINTERS* info, const char* reason) {
    const DWORD code = info->ExceptionRecord->ExceptionCode;
    void* address = info->ExceptionRecord->ExceptionAddress;
    wchar_t module_path[MAX_PATH] = L"?";
    HMODULE module = nullptr;
    std::uintptr_t offset = 0;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           static_cast<LPCWSTR>(address), &module)) {
        GetModuleFileNameW(module, module_path, MAX_PATH);
        offset = reinterpret_cast<std::uintptr_t>(address) - reinterpret_cast<std::uintptr_t>(module);
    }
    const std::string stamp = timeStamp();
    const std::filesystem::path base = g_folder / (g_app_name + "_" + stamp);

    // Minidump (se abre con Visual Studio / WinDbg / lldb).
    std::filesystem::path dump = base;
    dump += ".dmp";
    HANDLE file = CreateFileW(dump.wstring().c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE) {
        MINIDUMP_EXCEPTION_INFORMATION exception{};
        exception.ThreadId = GetCurrentThreadId();
        exception.ExceptionPointers = info;
        exception.ClientPointers = FALSE;
        MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), file,
                          static_cast<MINIDUMP_TYPE>(MiniDumpWithIndirectlyReferencedMemory | MiniDumpWithThreadInfo |
                                                     MiniDumpWithUnloadedModules),
                          &exception, nullptr, nullptr);
        CloseHandle(file);
    }
    const std::filesystem::path module_name = std::filesystem::path(module_path).filename();

    // Pila con nombres de funcion y lineas (el .pdb junto al .exe; sin el,
    // modulo + desplazamiento: llvm-symbolizer --obj=X.exe 0x140000000+desp).
    std::string stack;
    std::string top_function;
    {
        const HANDLE process = GetCurrentProcess();
        SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_FAIL_CRITICAL_ERRORS);
        wchar_t exe[MAX_PATH] = L"";
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        const std::string search = std::filesystem::path(exe).parent_path().string();
        SymInitialize(process, search.c_str(), TRUE);
        CONTEXT context = *info->ContextRecord;
        STACKFRAME64 frame{};
        frame.AddrPC.Offset = context.Rip;
        frame.AddrPC.Mode = AddrModeFlat;
        frame.AddrFrame.Offset = context.Rbp;
        frame.AddrFrame.Mode = AddrModeFlat;
        frame.AddrStack.Offset = context.Rsp;
        frame.AddrStack.Mode = AddrModeFlat;
        alignas(SYMBOL_INFO) char symbol_buffer[sizeof(SYMBOL_INFO) + 512];
        for (int i = 0; i < 48; ++i) {
            if (!StackWalk64(IMAGE_FILE_MACHINE_AMD64, process, GetCurrentThread(), &frame, &context, nullptr,
                             SymFunctionTableAccess64, SymGetModuleBase64, nullptr) ||
                frame.AddrPC.Offset == 0) {
                break;
            }
            HMODULE frame_module = nullptr;
            wchar_t frame_path[MAX_PATH] = L"?";
            std::uintptr_t frame_offset = frame.AddrPC.Offset;
            if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                   reinterpret_cast<LPCWSTR>(frame.AddrPC.Offset), &frame_module)) {
                GetModuleFileNameW(frame_module, frame_path, MAX_PATH);
                frame_offset -= reinterpret_cast<std::uintptr_t>(frame_module);
            }
            std::string function;
            auto* symbol = reinterpret_cast<SYMBOL_INFO*>(symbol_buffer);
            std::memset(symbol_buffer, 0, sizeof(symbol_buffer));
            symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
            symbol->MaxNameLen = 511;
            DWORD64 displacement = 0;
            if (SymFromAddr(process, frame.AddrPC.Offset, &displacement, symbol)) function = symbol->Name;
            std::string where;
            IMAGEHLP_LINE64 line_info{};
            line_info.SizeOfStruct = sizeof(line_info);
            DWORD line_displacement = 0;
            if (SymGetLineFromAddr64(process, frame.AddrPC.Offset, &line_displacement, &line_info) &&
                line_info.FileName != nullptr) {
                where = std::filesystem::path(line_info.FileName).filename().string() + ":" +
                        std::to_string(line_info.LineNumber);
            }
            if (top_function.empty() && !function.empty()) top_function = function + (where.empty() ? "" : " (" + where + ")");
            char line[1024];
            std::snprintf(line, sizeof(line), "  #%-2d %s + 0x%llx  %s%s%s%s\n", i,
                          std::filesystem::path(frame_path).filename().string().c_str(),
                          static_cast<unsigned long long>(frame_offset), function.c_str(), where.empty() ? "" : "  [",
                          where.c_str(), where.empty() ? "" : "]");
            stack += line;
        }
        SymCleanup(process);
    }

    // Sistema: memoria y procesador.
    std::string system;
    {
        MEMORYSTATUSEX mem{};
        mem.dwLength = sizeof(mem);
        GlobalMemoryStatusEx(&mem);
        SYSTEM_INFO si{};
        GetNativeSystemInfo(&si);
        char line[256];
        std::snprintf(line, sizeof(line), "RAM: %.1f GB libres de %.1f GB (%lu%% en uso)\nNucleos: %lu\n",
                      static_cast<double>(mem.ullAvailPhys) / (1024.0 * 1024.0 * 1024.0),
                      static_cast<double>(mem.ullTotalPhys) / (1024.0 * 1024.0 * 1024.0), mem.dwMemoryLoad,
                      si.dwNumberOfProcessors);
        system = line;
        PROCESS_MEMORY_COUNTERS_EX pmc{};
        pmc.cb = sizeof(pmc);
        if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc))) {
            std::snprintf(line, sizeof(line), "Memoria del proceso: %.0f MB (pico %.0f MB)\n",
                          static_cast<double>(pmc.PrivateUsage) / (1024.0 * 1024.0),
                          static_cast<double>(pmc.PeakWorkingSetSize) / (1024.0 * 1024.0));
            system += line;
        }
    }

    std::filesystem::path report = base;
    report += ".txt";
    {
        std::ofstream out(report);
        out << g_app_name << " se cerro por un error\n"
            << "Fecha: " << stamp << "\n"
            << "Motivo: " << (reason != nullptr ? reason : exceptionName(code)) << "\n"
            << "Codigo: " << hex(code) << "\n"
            << "Modulo: " << utf8(module_name) << " + " << hex(offset) << "\n";
        if (!top_function.empty()) out << "Funcion: " << top_function << "\n";
        if (code == EXCEPTION_ACCESS_VIOLATION && info->ExceptionRecord->NumberParameters >= 2) {
            const ULONG_PTR kind = info->ExceptionRecord->ExceptionInformation[0];
            out << "Acceso: " << (kind == 0 ? "lectura" : kind == 1 ? "escritura" : "ejecucion") << " en "
                << hex(info->ExceptionRecord->ExceptionInformation[1])
                << (info->ExceptionRecord->ExceptionInformation[1] < 0x10000 ? " (puntero nulo)" : "") << "\n";
        }
        out << "Minidump: " << utf8(dump) << "\n\n";
        out << "--- Contexto ---\n";
        if (g_context_mutex.try_lock()) {
            for (const auto& [k, v] : g_context) out << k << ": " << v << "\n";
            g_context_mutex.unlock();
        }
        out << system << "\n--- Pila ---\n" << stack << "\n--- Ultimas lineas de la consola ---\n";
        if (g_crumb_mutex.try_lock()) {
            const std::size_t first = (g_crumb_next + kCrumbs - g_crumb_count) % kCrumbs;
            for (std::size_t i = 0; i < g_crumb_count; ++i) out << g_crumbs[(first + i) % kCrumbs] << "\n";
            g_crumb_mutex.unlock();
        }
    }
    // Marca para decirlo en el siguiente arranque.
    {
        std::ofstream marker(g_folder / (g_app_name + ".pending"));
        marker << utf8(report);
    }
    // A la consola (y a su registro, si la salida va a un archivo): sin pasar
    // por std::cerr (su TeeBuffer podria tener el mutex cogido).
    std::fprintf(stderr, "[Crash] %s (%s) en %s + %s%s%s\n[Crash] Informe: %s\n%s",
                 reason != nullptr ? reason : exceptionName(code), hex(code).c_str(), utf8(module_name).c_str(),
                 hex(offset).c_str(), top_function.empty() ? "" : " ", top_function.c_str(), utf8(report).c_str(),
                 stack.c_str());
    std::fflush(stderr);
    return report;
}

std::atomic<LONG> g_entered{0};

LONG WINAPI onCrash(EXCEPTION_POINTERS* info) {
    if (g_entered.exchange(1) != 0) return EXCEPTION_CONTINUE_SEARCH;
    writeReport(info, nullptr);
    // Sin cuadro de Windows: el proceso termina ya con el codigo de la excepcion.
    return EXCEPTION_EXECUTE_HANDLER;
}

// Cierres que no son excepciones de SEH (terminate, abort, virtual pura,
// parametro no valido): informe con el contexto de aqui y fuera.
[[noreturn]] void crashWithCode(DWORD code, const char* reason) {
    if (g_entered.exchange(1) == 0) {
        CONTEXT context{};
        RtlCaptureContext(&context);
        EXCEPTION_RECORD record{};
        record.ExceptionCode = code;
        record.ExceptionAddress = reinterpret_cast<void*>(context.Rip);
        EXCEPTION_POINTERS pointers{&record, &context};
        writeReport(&pointers, reason);
    }
    TerminateProcess(GetCurrentProcess(), code);
    std::abort();
}

void onTerminate() {
    std::string reason = "std::terminate (excepcion de C++ sin capturar)";
    if (const std::exception_ptr current = std::current_exception()) {
        try {
            std::rethrow_exception(current);
        } catch (const std::exception& e) {
            reason += ": ";
            reason += e.what();
        } catch (...) {
        }
    }
    static std::string kept;
    kept = reason;
    crashWithCode(0xE0000001, kept.c_str());
}

void onAbortSignal(int) { crashWithCode(0xE0000002, nullptr); }
void onPureCall() { crashWithCode(0xE0000003, nullptr); }
void onInvalidParameter(const wchar_t*, const wchar_t*, const wchar_t*, unsigned int, uintptr_t) {
    crashWithCode(0xE0000004, nullptr);
}

#else

// Linux: manejador de senales. En la senal solo se usa lo que se puede llamar
// ahi (open/write/backtrace con todo preparado al instalar); las migas y el
// contexto, si se coge el mutex. Sin minidump: el informe lleva la pila
// (backtrace_symbols_fd; addr2line -e <exe> <direccion> da la linea).
constexpr int kCrashSignals[] = {SIGSEGV, SIGABRT, SIGFPE, SIGILL, SIGBUS};
char g_crash_dir[2048] = "";  // g_folder ya en char (sin memoria en la senal)
char g_terminate_reason[512] = "";
std::atomic<int> g_entered{0};

// Escritura sin buffer (de la senal).
void put(int fd, const char* text) {
    if (fd < 0 || text == nullptr) return;
    std::size_t size = std::strlen(text);
    while (size > 0) {
        const ssize_t done = ::write(fd, text, size);
        if (done < 0 && errno == EINTR) continue;
        if (done <= 0) return;
        text += done;
        size -= static_cast<std::size_t>(done);
    }
}

void putHex(int fd, std::uintptr_t v) {
    char b[2 + 16 + 1];
    char* p = b + sizeof(b) - 1;
    *p = '\0';
    do {
        *--p = "0123456789abcdef"[v & 0xF];
        v >>= 4;
    } while (v != 0);
    *--p = 'x';
    *--p = '0';
    put(fd, p);
}

void putNumber(int fd, long long v) {
    char b[24];
    char* p = b + sizeof(b) - 1;
    *p = '\0';
    const bool negative = v < 0;
    unsigned long long u = negative ? 0ull - static_cast<unsigned long long>(v) : static_cast<unsigned long long>(v);
    do {
        *--p = static_cast<char>('0' + u % 10);
        u /= 10;
    } while (u != 0);
    if (negative) *--p = '-';
    put(fd, p);
}

// Copia las lineas de un archivo de /proc que empiezan por alguno de los prefijos.
void putProcLines(int fd, const char* file, std::initializer_list<const char*> prefixes) {
    const int in = ::open(file, O_RDONLY | O_CLOEXEC);
    if (in < 0) return;
    char buffer[4096];
    const ssize_t n = ::read(in, buffer, sizeof(buffer) - 1);
    ::close(in);
    if (n <= 0) return;
    buffer[n] = '\0';
    char* line = buffer;
    while (*line != '\0') {
        char* end = std::strchr(line, '\n');
        if (end != nullptr) *end = '\0';
        for (const char* prefix : prefixes) {
            if (std::strncmp(line, prefix, std::strlen(prefix)) == 0) {
                put(fd, line);
                put(fd, "\n");
            }
        }
        if (end == nullptr) break;
        line = end + 1;
    }
}

const char* signalName(int signal, int code) {
    switch (signal) {
        case SIGSEGV: return "acceso a memoria no valida (SIGSEGV)";
        case SIGBUS: return "error de bus (SIGBUS: archivo mapeado o acceso desalineado)";
        case SIGILL: return "instruccion ilegal (SIGILL)";
        case SIGFPE: return code == FPE_INTDIV ? "division entera por cero (SIGFPE)" : "error aritmetico (SIGFPE)";
        case SIGABRT: return "abort() (SIGABRT)";
        default: return "senal";
    }
}

void onCrashSignal(int signal, siginfo_t* info, void* context) {
    if (g_entered.exchange(1) == 0) {
        void* frames[64];
        const int count = backtrace(frames, 64);
        // Donde fallo: el contador de programa del contexto (si no, el primer marco de la pila).
        void* pc = nullptr;
#if defined(__x86_64__)
        if (context != nullptr) pc = reinterpret_cast<void*>(static_cast<ucontext_t*>(context)->uc_mcontext.gregs[REG_RIP]);
#elif defined(__aarch64__)
        if (context != nullptr) pc = reinterpret_cast<void*>(static_cast<ucontext_t*>(context)->uc_mcontext.pc);
#else
        (void)context;
#endif
        if (pc == nullptr && count > 0) pc = frames[0];
        Dl_info where{};
        const bool has_module = pc != nullptr && dladdr(pc, &where) != 0;

        const std::time_t now = std::time(nullptr);
        std::tm local{};
        localtime_r(&now, &local);
        char stamp[32];
        std::strftime(stamp, sizeof(stamp), "%Y%m%d_%H%M%S", &local);
        char report[2600];
        std::snprintf(report, sizeof(report), "%s/%s_%s.txt", g_crash_dir, g_app_name.c_str(), stamp);
        const char* reason = signal == SIGABRT && g_terminate_reason[0] != '\0'
                                 ? g_terminate_reason
                                 : signalName(signal, info != nullptr ? info->si_code : 0);
        const int fd = ::open(report, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
        if (fd >= 0) {
            put(fd, g_app_name.c_str());
            put(fd, " se cerro por un error\nFecha: ");
            put(fd, stamp);
            put(fd, "\nMotivo: ");
            put(fd, reason);
            put(fd, "\nCodigo: senal ");
            putNumber(fd, signal);
            put(fd, "\nModulo: ");
            if (has_module) {
                put(fd, where.dli_fname != nullptr ? where.dli_fname : "?");
                put(fd, " + ");
                putHex(fd, reinterpret_cast<std::uintptr_t>(pc) - reinterpret_cast<std::uintptr_t>(where.dli_fbase));
                if (where.dli_sname != nullptr) {
                    put(fd, "\nFuncion: ");
                    put(fd, where.dli_sname);
                }
            } else {
                putHex(fd, reinterpret_cast<std::uintptr_t>(pc));
            }
            if ((signal == SIGSEGV || signal == SIGBUS) && info != nullptr) {
                const auto address = reinterpret_cast<std::uintptr_t>(info->si_addr);
                put(fd, "\nAcceso: ");
                putHex(fd, address);
                if (address < 0x10000) put(fd, " (puntero nulo)");
            }
            put(fd, "\n\n--- Contexto ---\n");
            if (g_context_mutex.try_lock()) {
                for (const auto& [k, v] : g_context) {
                    put(fd, k.c_str());
                    put(fd, ": ");
                    put(fd, v.c_str());
                    put(fd, "\n");
                }
                g_context_mutex.unlock();
            }
            putProcLines(fd, "/proc/meminfo", {"MemTotal:", "MemAvailable:"});
            putProcLines(fd, "/proc/self/status", {"VmRSS:", "VmHWM:", "Threads:"});
            put(fd, "\n--- Pila ---\n");
            backtrace_symbols_fd(frames, count, fd);
            put(fd, "\n--- Ultimas lineas de la consola ---\n");
            if (g_crumb_mutex.try_lock()) {
                const std::size_t first = (g_crumb_next + kCrumbs - g_crumb_count) % kCrumbs;
                for (std::size_t i = 0; i < g_crumb_count; ++i) {
                    put(fd, g_crumbs[(first + i) % kCrumbs].c_str());
                    put(fd, "\n");
                }
                g_crumb_mutex.unlock();
            }
            ::close(fd);
            // Marca para decirlo en el siguiente arranque.
            char marker[2600];
            std::snprintf(marker, sizeof(marker), "%s/%s.pending", g_crash_dir, g_app_name.c_str());
            const int mfd = ::open(marker, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
            if (mfd >= 0) {
                put(mfd, report);
                ::close(mfd);
            }
        }
        put(2, "[Crash] ");
        put(2, reason);
        if (has_module && where.dli_sname != nullptr) {
            put(2, " (");
            put(2, where.dli_sname);
            put(2, ")");
        }
        put(2, "\n[Crash] Informe: ");
        put(2, report);
        put(2, "\n");
        backtrace_symbols_fd(frames, count, 2);
    }
    // El del sistema (volcado de memoria si esta activado) con la misma senal.
    struct sigaction fallback {};
    fallback.sa_handler = SIG_DFL;
    sigemptyset(&fallback.sa_mask);
    sigaction(signal, &fallback, nullptr);
    raise(signal);
}

// std::terminate: el motivo (la excepcion) y abort(), que entra por SIGABRT.
void onTerminate() {
    std::string reason = "std::terminate (excepcion de C++ sin capturar)";
    if (const std::exception_ptr current = std::current_exception()) {
        try {
            std::rethrow_exception(current);
        } catch (const std::exception& e) {
            reason += ": ";
            reason += e.what();
        } catch (...) {
        }
    }
    std::snprintf(g_terminate_reason, sizeof(g_terminate_reason), "%s", reason.c_str());
    std::abort();
}

#endif

}  // namespace

void installServerCrashHandler(const std::filesystem::path& folder, const std::string& app_name) {
    g_app_name = app_name.empty() ? std::string("CramionServer") : app_name;
    for (char& c : g_app_name) {
        if (c == '<' || c == '>' || c == ':' || c == '"' || c == '/' || c == '\\' || c == '|' || c == '?' || c == '*') c = '_';
    }
    g_folder = folder;
    std::error_code ec;
    std::filesystem::create_directories(g_folder, ec);
    // La consola tambien a las migas (una vez; nunca se libera: std::cout la
    // usa hasta el final del proceso).
    static bool tee_installed = false;
    if (!tee_installed) {
        tee_installed = true;
        std::cout.rdbuf(new TeeBuffer(std::cout.rdbuf()));
        std::cerr.rdbuf(new TeeBuffer(std::cerr.rdbuf()));
    }
#if defined(_WIN32)
    // Ningun cuadro de Windows (informe de errores, disco no listo...): un
    // servidor sin nadie delante se quedaria colgado esperando un clic.
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    SetUnhandledExceptionFilter(&onCrash);
    std::set_terminate(&onTerminate);
    std::signal(SIGABRT, &onAbortSignal);
    _set_purecall_handler(&onPureCall);
    _set_invalid_parameter_handler(&onInvalidParameter);
    // Reserva pila para el manejador si la pila se desborda.
    ULONG guarantee = 64 * 1024;
    SetThreadStackGuarantee(&guarantee);
#else
    std::snprintf(g_crash_dir, sizeof(g_crash_dir), "%s", g_folder.c_str());
    // backtrace() carga libgcc la primera vez (con memoria): ahora, no en la senal.
    void* warm[4];
    backtrace(warm, 4);
    // Pila aparte para el manejador: un desbordamiento de pila tambien llega.
    static std::vector<char> alternate(256 * 1024);
    stack_t stack{};
    stack.ss_sp = alternate.data();
    stack.ss_size = alternate.size();
    sigaltstack(&stack, nullptr);
    std::set_terminate(&onTerminate);
    struct sigaction action {};
    action.sa_sigaction = &onCrashSignal;
    action.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigemptyset(&action.sa_mask);
    for (const int signal : kCrashSignals) sigaction(signal, &action, nullptr);
#endif
    setServerCrashContext("Aplicacion", g_app_name);
}

void setServerCrashContext(const std::string& key, const std::string& value) {
    std::lock_guard<std::mutex> lock(g_context_mutex);
    for (auto& [k, v] : g_context) {
        if (k == key) {
            v = value;
            return;
        }
    }
    g_context.emplace_back(key, value);
}

void serverCrashBreadcrumb(const std::string& line) { pushCrumb(line); }

std::filesystem::path takePendingServerCrash(const std::filesystem::path& folder, const std::string& app_name) {
    const std::filesystem::path marker = folder / ((app_name.empty() ? g_app_name : app_name) + ".pending");
    std::ifstream in(marker);
    if (!in) return {};
    std::string line;
    std::getline(in, line);
    in.close();
    std::error_code ec;
    std::filesystem::remove(marker, ec);
    const std::filesystem::path report = std::filesystem::path(std::u8string(line.begin(), line.end()));
    return !line.empty() && std::filesystem::exists(report, ec) ? report : std::filesystem::path{};
}

void serverTestCrash(int kind) {
    switch (kind) {
        case 1: std::abort();
        case 2: throw std::runtime_error("prueba de cierre del servidor (--crash-test 2)");
        case 3: std::terminate();
        default: {
            volatile int* p = nullptr;
            *p = 42;  // acceso no valido
            break;
        }
    }
    std::abort();
}

}  // namespace cramion::server
