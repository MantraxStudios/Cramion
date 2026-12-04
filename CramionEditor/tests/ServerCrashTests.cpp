// Pruebas de los informes de cierre del servidor dedicado (server/ServerCrash.h,
// consola, sin GPU ni ventana): el ejecutable se lanza a si mismo como hijo
// (--hijo <tipo> <carpeta>, sin consola nueva), el hijo instala el manejador,
// escribe por std::cout y std::cerr y se cae (acceso nulo, abort(), excepcion
// de C++ sin capturar, std::terminate); el padre mira que el proceso acabo
// con error, el informe (motivo, contexto, pila, ultimas lineas de la
// consola), el minidump en Windows y la marca del siguiente arranque.
// Con sanitizers (ASan toma los cierres antes) solo se prueba la marca.
// Devuelve 0 si todo va.

#include "ServerCrash.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#if defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(undefined_behavior_sanitizer) || __has_feature(thread_sanitizer)
#define CRAMION_CRASH_TEST_SANITIZED 1
#endif
#endif
#if defined(__SANITIZE_ADDRESS__) && !defined(CRAMION_CRASH_TEST_SANITIZED)
#define CRAMION_CRASH_TEST_SANITIZED 1
#endif

namespace fs = std::filesystem;

namespace {

int failures = 0;
int checks = 0;

void check(bool condition, const std::string& what) {
    ++checks;
    std::printf("  %s %s\n", condition ? "OK   " : "FALLO", what.c_str());
    if (!condition) ++failures;
}

std::string readAll(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

bool contains(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

const char* const kApp = "PruebaServidor";

// Hijo: el manejador, algo por la consola y el cierre pedido.
int runChild(int kind, const fs::path& folder) {
    cramion::server::installServerCrashHandler(folder, kApp);
    cramion::server::setServerCrashContext("Proyecto", "Prueba de cierres");
    cramion::server::setServerCrashContext("Puerto", "7777");
    std::cout << "[Servidor] linea antes del cierre " << kind << std::endl;
    std::cerr << "[Servidor] aviso antes del cierre" << std::endl;
    cramion::server::serverCrashBreadcrumb("miga a mano");
    cramion::server::serverTestCrash(kind);
}

#if !defined(CRAMION_CRASH_TEST_SANITIZED)

// Lanza el hijo con la salida a `console`; devuelve si acabo con error.
bool crashChild(int kind, const fs::path& folder, const fs::path& console, std::string& how) {
#if defined(_WIN32)
    wchar_t exe[MAX_PATH] = L"";
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring command = L"\"" + std::wstring(exe) + L"\" --hijo " + std::to_wstring(kind) + L" \"" + folder.wstring() + L"\"";
    SECURITY_ATTRIBUTES inherit{};
    inherit.nLength = sizeof(inherit);
    inherit.bInheritHandle = TRUE;
    HANDLE out = CreateFileW(console.wstring().c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit,
                             CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (out == INVALID_HANDLE_VALUE) {
        how = "no se pudo crear " + console.string();
        return false;
    }
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = out;
    si.hStdError = out;
    PROCESS_INFORMATION pi{};
    // Sin consola nueva (ninguna ventana) y sin el cuadro de errores de Windows.
    const BOOL started = CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr,
                                        &si, &pi);
    CloseHandle(out);
    if (!started) {
        how = "no se pudo lanzar el hijo";
        return false;
    }
    const DWORD waited = WaitForSingleObject(pi.hProcess, 60000);
    DWORD code = 0;
    if (waited != WAIT_OBJECT_0) {
        TerminateProcess(pi.hProcess, 1);
        how = "el hijo no termino en 60 s";
    } else {
        GetExitCodeProcess(pi.hProcess, &code);
        char text[64];
        std::snprintf(text, sizeof(text), "codigo 0x%08lX", code);
        how = text;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return waited == WAIT_OBJECT_0 && code != 0;
#else
    const pid_t child = fork();
    if (child < 0) {
        how = "fork fallo";
        return false;
    }
    if (child == 0) {
        const int fd = ::open(console.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0) {
            dup2(fd, 1);
            dup2(fd, 2);
            ::close(fd);
        }
        const std::string kind_text = std::to_string(kind);
        execl("/proc/self/exe", "CramionServerCrashTests", "--hijo", kind_text.c_str(), folder.c_str(),
              static_cast<char*>(nullptr));
        _exit(127);
    }
    int status = 0;
    while (waitpid(child, &status, 0) < 0) {
    }
    if (WIFSIGNALED(status)) {
        how = "senal " + std::to_string(WTERMSIG(status));
        return true;
    }
    how = "salida " + std::to_string(WEXITSTATUS(status));
    return WIFEXITED(status) && WEXITSTATUS(status) != 0 && WEXITSTATUS(status) != 127;
#endif
}

void testCrash(int kind, const char* name, const char* reason_part, const fs::path& root) {
    std::printf("Cierre: %s\n", name);
    const fs::path folder = root / ("tipo" + std::to_string(kind));
    std::error_code ec;
    fs::remove_all(folder, ec);
    fs::create_directories(folder, ec);
    const fs::path console = root / ("consola" + std::to_string(kind) + ".txt");
    std::string how;
    const bool crashed = crashChild(kind, folder, console, how);  // antes del texto: lleva `how`
    check(crashed, std::string("el proceso acaba con error (") + how + ")");
    std::vector<fs::path> reports;
    std::vector<fs::path> dumps;
    for (fs::directory_iterator it(folder, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
        if (it->path().extension() == ".txt") reports.push_back(it->path());
        if (it->path().extension() == ".dmp") dumps.push_back(it->path());
    }
    check(reports.size() == 1, "un informe .txt en la carpeta del servidor");
    if (reports.empty()) {
        std::printf("    consola del hijo:\n%s\n", readAll(console).c_str());
        return;
    }
    const std::string report = readAll(reports.front());
    check(reports.front().filename().string().rfind(std::string(kApp) + "_", 0) == 0, "nombre <aplicacion>_<fecha>.txt");
    check(contains(report, std::string(kApp) + " se cerro por un error"), "titulo del informe");
    check(contains(report, "Motivo: "), "lleva el motivo");
    check(contains(report, reason_part), std::string("el motivo dice \"") + reason_part + "\"");
    check(contains(report, "Proyecto: Prueba de cierres") && contains(report, "Puerto: 7777"), "lleva el contexto");
    check(contains(report, "--- Pila ---"), "lleva la pila");
    check(contains(report, "[Servidor] linea antes del cierre " + std::to_string(kind)), "ultima linea de std::cout");
    check(contains(report, "[Servidor] aviso antes del cierre"), "ultima linea de std::cerr");
    check(contains(report, "miga a mano"), "miga a mano");
    if (kind == 0) check(contains(report, "puntero nulo"), "acceso: puntero nulo");
#if defined(_WIN32)
    check(dumps.size() == 1 && fs::file_size(dumps.front(), ec) > 0, "minidump .dmp");
#endif
    const std::string out = readAll(console);
    check(contains(out, "[Crash] Informe: "), "la consola dice donde esta el informe");
    // El siguiente arranque lo dice una vez (y borra la marca).
    const fs::path pending = cramion::server::takePendingServerCrash(folder, kApp);
    check(fs::equivalent(pending, reports.front(), ec), "la marca apunta al informe");
    check(cramion::server::takePendingServerCrash(folder, kApp).empty(), "la marca se borra al leerla");
}

#endif

void testPendingMarker(const fs::path& root) {
    std::printf("Marca del siguiente arranque\n");
    const fs::path folder = root / "marca";
    std::error_code ec;
    fs::remove_all(folder, ec);
    fs::create_directories(folder, ec);
    check(cramion::server::takePendingServerCrash(folder, kApp).empty(), "sin marca: nada");
    const fs::path report = folder / "PruebaServidor_20260101_000000.txt";
    std::ofstream(report) << "informe";
    {
        const std::u8string text = report.u8string();
        std::ofstream(folder / "PruebaServidor.pending") << std::string(text.begin(), text.end());
    }
    check(fs::equivalent(cramion::server::takePendingServerCrash(folder, kApp), report, ec), "con marca: el informe");
    check(!fs::exists(folder / "PruebaServidor.pending", ec), "la marca se borra");
    // Una marca de un informe que ya no esta (lo borraron a mano): nada.
    std::ofstream(folder / "PruebaServidor.pending") << "no/existe.txt";
    check(cramion::server::takePendingServerCrash(folder, kApp).empty(), "informe borrado: nada");
}

}  // namespace

int main(int argc, char** argv) {
    if (argc >= 4 && std::string(argv[1]) == "--hijo") {
        // La ruta como llega en argv (en Windows, en la pagina de codigos del sistema, igual que fs::path(char*)).
        return runChild(std::atoi(argv[2]), fs::path(argv[3]));
    }
    std::error_code ec;
    const fs::path root = fs::temp_directory_path(ec) / "cramion_server_crash_tests";
    fs::remove_all(root, ec);
    fs::create_directories(root, ec);
    testPendingMarker(root);
#if defined(CRAMION_CRASH_TEST_SANITIZED)
    std::printf("Con sanitizers: sin cierres de verdad (los toma el sanitizer)\n");
#else
    testCrash(0, "acceso a un puntero nulo", "acceso a memoria no valida", root);
    testCrash(1, "abort()", "abort()", root);
    testCrash(2, "excepcion de C++ sin capturar", "C++", root);
    testCrash(3, "std::terminate", "terminate", root);
#endif
    std::printf("\n%d comprobaciones, %d fallos\n", checks, failures);
    if (failures == 0) fs::remove_all(root, ec);
    return failures == 0 ? 0 : 1;
}
