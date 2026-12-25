// Prueba del servidor MCP del editor (consola, sin ventana): contesta lo que
// resuelve poll() y, sobre todo, stop() no espera a nadie. Al cerrar el editor
// ya no hay quien llame a poll(): con una peticion a medias, el proceso se
// quedaba sin ventana hasta 2 minutos. Devuelve 0 si todo va.

#include "McpServer.h"

#include "Dialogs.h"
#include "LoadingScreen.h"

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
using SOCKET = int;
constexpr SOCKET INVALID_SOCKET = -1;
static int closesocket(SOCKET s) { return ::close(s); }
#endif

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <future>
#include <string>
#include <thread>

// Lo unico que el servidor pide al editor: el texto de una ruta y la carpeta
// del token (aqui, una temporal: la del usuario no se toca).
namespace cramion::editor::dialogs {
std::string utf8(const std::filesystem::path& path) { return path.string(); }
}  // namespace cramion::editor::dialogs
namespace cramion::editor {
std::filesystem::path localDataFolder(const std::filesystem::path& sub) {
    const std::filesystem::path base = std::filesystem::temp_directory_path() / "cramion_mcp_test" / sub;
    std::filesystem::create_directories(base);
    return base;
}
}  // namespace cramion::editor

using namespace cramion::editor;
using Clock = std::chrono::steady_clock;

namespace {

int g_failures = 0;

void check(bool ok, const char* what) {
    std::printf("  %s %s\n", ok ? "OK   " : "FALLO", what);
    if (!ok) ++g_failures;
}

SOCKET connectTo(std::uint16_t port) {
    const SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(s, reinterpret_cast<sockaddr*>(&a), sizeof(a)) != 0) {
        closesocket(s);
        return INVALID_SOCKET;
    }
    return s;
}

void sendText(SOCKET s, const std::string& text) { send(s, text.data(), static_cast<int>(text.size()), 0); }

std::string readAll(SOCKET s) {
    std::string all;
    char buffer[2048];
    for (;;) {
        const int n = static_cast<int>(recv(s, buffer, sizeof(buffer), 0));
        if (n <= 0) return all;
        all.append(buffer, static_cast<std::size_t>(n));
    }
}

std::string post(std::uint16_t port, const std::string& token, const std::string& body) {
    const SOCKET s = connectTo(port);
    if (s == INVALID_SOCKET) return "sin conexion";
    sendText(s, "POST /mcp HTTP/1.1\r\nHost: 127.0.0.1\r\nX-Cramion-Token: " + token + "\r\nContent-Length: " +
                    std::to_string(body.size()) + "\r\n\r\n" + body);
    const std::string answer = readAll(s);
    closesocket(s);
    return answer;
}

double seconds(Clock::time_point t0) { return std::chrono::duration<double>(Clock::now() - t0).count(); }

bool waitRequests(const McpServer& server, std::uint64_t n) {
    for (int i = 0; i < 500 && server.requestCount() < n; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    return server.requestCount() >= n;
}

}  // namespace

int main() {
    McpServer server;
    std::uint16_t port = 0;
    for (std::uint16_t p = 17840; p < 17880 && port == 0; ++p) {
        if (server.start(p)) port = p;
    }
    check(port != 0, "arranca en un puerto libre");
    if (port == 0) return 1;

    std::printf("Una peticion normal\n");
    {
        auto client = std::async(std::launch::async, [&] { return post(port, server.token(), "{\"a\":1}"); });
        std::string body;
        for (int i = 0; i < 500 && body.empty(); ++i) {
            server.poll([&](const std::string& b) {
                body = b;
                return std::string("{\"ok\":true}");
            });
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        const std::string answer = client.get();
        check(body == "{\"a\":1}", "llega el cuerpo entero");
        check(answer.find("200 OK") != std::string::npos && answer.find("{\"ok\":true}") != std::string::npos, "y vuelve la respuesta");
        check(post(port, "otro", "{}").find("403") != std::string::npos, "sin el token, 403");
    }

    std::printf("Parar con una peticion que ya nadie va a contestar\n");
    {
        const std::uint64_t before = server.requestCount();
        auto client = std::async(std::launch::async, [&] { return post(port, server.token(), "{}"); });
        check(waitRequests(server, before + 1), "la peticion esta dentro");
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        const auto t0 = Clock::now();
        server.stop();
        const double s = seconds(t0);
        std::printf("    stop(): %.3f s\n", s);
        check(s < 2.0, "stop() vuelve enseguida");
        check(client.get().find("503") != std::string::npos, "y el cliente recibe un 503");
        check(!std::filesystem::exists(McpServer::tokenFile(port)), "el token se borra");
    }

    std::printf("Parar con un cliente que no termina de mandar\n");
    {
        check(server.start(port), "vuelve a arrancar en el mismo puerto");
        const SOCKET half = connectTo(port);
        check(half != INVALID_SOCKET, "se conecta");
        sendText(half, "POST /mcp HTTP/1.1\r\nHost: 127");
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        const auto t0 = Clock::now();
        server.stop();
        const double s = seconds(t0);
        std::printf("    stop(): %.3f s\n", s);
        check(s < 2.0, "stop() tampoco espera sus 10 s");
        closesocket(half);
    }

    std::printf("\n%d fallos\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
