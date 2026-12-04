// Pruebas de "Jugar en red" (EditorMultiPlay.h, consola, sin GPU ni procesos):
// el mosaico de ventanas, los argumentos del servidor y de los jugadores, la
// linea de ordenes de Windows (de ida y vuelta con CommandLineToArgvW), la
// linea de "escena lista" del registro del servidor y los errores de start()
// sin ejecutables. Devuelve 0 si todo va.

#include "EditorMultiPlay.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#endif

using namespace cramion::editor;

namespace {

int failures = 0;
int checks = 0;

void check(bool condition, const std::string& what) {
    ++checks;
    std::printf("  %s %s\n", condition ? "OK   " : "FALLO", what.c_str());
    if (!condition) ++failures;
}

bool has(const std::vector<std::string>& args, const std::string& key, const std::string& value) {
    for (std::size_t i = 0; i + 1 < args.size(); ++i) {
        if (args[i] == key && args[i + 1] == value) return true;
    }
    return false;
}

bool hasFlag(const std::vector<std::string>& args, const std::string& flag) {
    return std::find(args.begin(), args.end(), flag) != args.end();
}

void testTiles() {
    std::printf("Mosaico\n");
    const std::array<int, 4> area{100, 50, 1920, 1040};
    check(tileWindows(0, area).empty(), "0 ventanas: nada");
    const auto one = tileWindows(1, area);
    check(one.size() == 1 && one[0] == std::array<int, 4>{100, 50, 1920, 1040}, "1 ventana: toda el area");
    const auto two = tileWindows(2, area);
    check(two.size() == 2 && two[0] == std::array<int, 4>{100, 50, 960, 1040} &&
              two[1] == std::array<int, 4>{1060, 50, 960, 1040},
          "2 ventanas: mitades lado a lado");
    const auto three = tileWindows(3, area);
    check(three.size() == 3 && three[2] == std::array<int, 4>{100, 570, 960, 520}, "3 ventanas: rejilla 2x2 (la tercera abajo)");
    const auto four = tileWindows(4, area);
    check(four.size() == 4 && four[3] == std::array<int, 4>{1060, 570, 960, 520}, "4 ventanas: 2x2");
    const auto five = tileWindows(5, area);
    check(five.size() == 5 && five[0][2] == 640 && five[0][3] == 520 && five[4] == std::array<int, 4>{740, 570, 640, 520},
          "5 ventanas: 3 columnas y 2 filas");
    bool inside = true;
    for (int n = 1; n <= 8; ++n) {
        for (const auto& r : tileWindows(n, area)) {
            inside = inside && r[0] >= area[0] && r[1] >= area[1] && r[0] + r[2] <= area[0] + area[2] &&
                     r[1] + r[3] <= area[1] + area[3];
        }
    }
    check(inside, "de 1 a 8 ventanas: todas dentro del area");
    const auto tiny = tileWindows(4, {0, 0, 400, 300});
    check(tiny[0][2] == 320 && tiny[0][3] == 240, "area pequena: como poco 320x240");
}

void testArgs() {
    std::printf("Argumentos\n");
    MultiPlayLaunch launch;
    launch.bin_folder = "bin";
    launch.project = std::filesystem::path(u8"D:/Proyectos/Montaña");
    launch.scene = "Escenas/Nivel 1.crscene";
    MultiPlayOptions options;
    options.clients = 2;
    options.port = 7790;
    const auto server = multiPlayServerArgs(launch, options);
    check(has(server, "--project", "D:/Proyectos/Monta\xC3\xB1" "a"), "servidor: --project en UTF-8");
    check(has(server, "--scene", "Escenas/Nivel 1.crscene"), "servidor: --scene");
    check(has(server, "--port", "7790"), "servidor: --port");
    check(has(server, "--max-players", "3"), "servidor: --max-players = jugadores + 1");
    check(!hasFlag(server, "--scripts"), "servidor: sin scripts de C++, sin --scripts");
    launch.scripts_dll = "Library/Scripts/game_scripts.dll";
    check(has(multiPlayServerArgs(launch, options), "--scripts", "Library/Scripts/game_scripts.dll"), "servidor: --scripts");

    const auto first = multiPlayClientArgs(launch, options, 1, {10, 20, 640, 480});
    check(has(first, "--connect", "127.0.0.1:7790"), "jugador: --connect al servidor");
    check(has(first, "--window", "10,20,640,480"), "jugador: --window x,y,ancho,alto");
    check(has(first, "--instance", "1"), "jugador: --instance");
    check(has(first, "--scripts", "Library/Scripts/game_scripts.dll"), "jugador: --scripts");
    check(!hasFlag(first, "--mute"), "jugador 1: con sonido");
    const auto second = multiPlayClientArgs(launch, options, 2, {650, 20, 640, 480});
    check(hasFlag(second, "--mute"), "jugador 2: --mute (sonido solo en el 1)");
    options.sound_first_only = false;
    check(!hasFlag(multiPlayClientArgs(launch, options, 2, {0, 0, 640, 480}), "--mute"), "sin la opcion: todos con sonido");
}

void testCommandLine() {
    std::printf("Linea de ordenes\n");
    check(quoteCommandLine({"a.exe", "--port", "7777"}) == "a.exe --port 7777", "sin espacios: tal cual");
    check(quoteCommandLine({"C:/Mis juegos/a.exe", "x y"}) == "\"C:/Mis juegos/a.exe\" \"x y\"", "con espacios: entre comillas");
    check(quoteCommandLine({"a", ""}) == "a \"\"", "vacio: \"\"");
    check(quoteCommandLine({"di \"hola\""}) == "\"di \\\"hola\\\"\"", "comillas dentro: \\\"");
    check(quoteCommandLine({"C:\\carpeta con espacio\\"}) == "\"C:\\carpeta con espacio\\\\\"", "barra al final: se dobla");
    check(quoteCommandLine({"C:\\a\\b"}) == "C:\\a\\b", "barras sin comillas: tal cual");
#if defined(_WIN32)
    // De ida y vuelta con el lector de Windows.
    const std::vector<std::string> original{"C:\\Programas\\Cramion\\CramionPlayer.exe",
                                            "--project",
                                            "D:\\Mis proyectos\\Juego\\",
                                            "--scene",
                                            "Escenas/Nivel \"final\".crscene",
                                            "",
                                            "a\\\\b",
                                            "--window",
                                            "0,0,960,1040"};
    const std::string line = quoteCommandLine(original);
    const std::wstring wide(line.begin(), line.end());  // ASCII
    int count = 0;
    LPWSTR* parsed = CommandLineToArgvW(wide.c_str(), &count);
    bool same = parsed != nullptr && count == static_cast<int>(original.size());
    for (int i = 0; same && i < count; ++i) {
        const std::wstring w(parsed[i]);
        same = std::string(w.begin(), w.end()) == original[static_cast<std::size_t>(i)];
    }
    if (parsed != nullptr) LocalFree(parsed);
    check(same, "CommandLineToArgvW devuelve los mismos argumentos");
#endif
}

void testServerLog() {
    std::printf("Registro del servidor\n");
    check(!serverLogReady(""), "vacio: no");
    check(!serverLogReady("[Servidor] Juego | puerto 7777\n[Servidor] Descomprimiendo Juego.crpack...\n"), "arrancando: no");
    check(serverLogReady("[Servidor] Juego | puerto 7777\n[Servidor] Escena Nivel.crscene lista (120 objetos)\n"),
          "\"Escena ... lista\": si");
    check(!serverLogReady("[Servidor] Escena Nivel.crscene\nlista de cosas\n"), "\"lista\" en otra linea: no");
    check(serverLogReady("[Servidor] Escena A.crscene\n[Servidor] Escena B.crscene lista (3 objetos)"), "la segunda escena, sin salto final");
}

void testStartErrors() {
    std::printf("start() sin ejecutables\n");
    std::error_code ec;
    const std::filesystem::path empty = std::filesystem::temp_directory_path(ec) / "cramion_multiplay_tests";
    std::filesystem::create_directories(empty, ec);
    MultiPlay play;
    check(!play.options().enabled, "apagado por defecto");
    MultiPlayLaunch launch;
    launch.bin_folder = empty;
    launch.project = empty;
    launch.scene = "Escena.crscene";
    launch.log_folder = empty / "logs";
    std::string error;
    check(!play.start(launch, &error) && error.find("CramionServer") != std::string::npos, "sin CramionServer: lo dice");
    check(!play.running(), "no queda nada lanzado");
    check(play.status() == error, "status() con el motivo");
    play.poll();
    play.stop();
    check(!play.running(), "poll y stop sin procesos");
    std::filesystem::remove_all(empty, ec);
}

}  // namespace

int main() {
    testTiles();
    testArgs();
    testCommandLine();
    testServerLog();
    testStartErrors();
    std::printf("\n%d comprobaciones, %d fallos\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
