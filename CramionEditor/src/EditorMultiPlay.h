#ifndef CRAMION_EDITOR_EDITOR_MULTI_PLAY_H
#define CRAMION_EDITOR_EDITOR_MULTI_PLAY_H

// "Jugar en red" (desplegable de Play, apagado por defecto): Play lanza el
// servidor dedicado (CramionServer) y N jugadores (CramionPlayer) en procesos
// aparte, con el proyecto tal cual (sin exportar) y la escena abierta (la de
// disco: se guarda antes si tenia cambios), como el "Play As Client" con
// servidor dedicado de Unreal. El editor se queda en modo edicion.
//
//   - Los jugadores se lanzan cuando el servidor tiene la escena lista (lo dice
//     su registro, Library/MultiPlay/servidor.log) y se conectan solos
//     (--connect 127.0.0.1:<puerto>).
//   - Sus ventanas se reparten en mosaico por un monitor (otro que el del
//     editor si lo hay) sin quitar el foco a nadie: CRAMION_NO_ACTIVATE=1 y
//     --window x,y,ancho,alto (SWP_NOACTIVATE). En Linux las coloca el gestor
//     de ventanas.
//   - El boton de Play (o Ctrl+P) los cierra todos; si el editor se cierra o se
//     cae, Windows los cierra con el (job object con KILL_ON_JOB_CLOSE; en
//     Linux, PR_SET_PDEATHSIG).
//
// Lo que no depende del editor (mosaico, argumentos, procesos) esta aqui y se
// prueba en consola (CramionMultiPlayTests); la parte de la interfaz, en
// EditorMultiPlayUi.cpp.

#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace cramion::editor {

struct MultiPlayOptions {
    bool enabled = false;          // Play lanza servidor + jugadores (no el Play del editor); no se guarda
    int clients = 2;               // 1..8
    int port = 7777;               // del servidor (en 127.0.0.1)
    bool sound_first_only = true;  // solo el jugador 1 con sonido (los demas con --mute)
};

// Lo que hace falta para lanzar (lo rellena el editor).
struct MultiPlayLaunch {
    std::filesystem::path bin_folder;          // donde estan CramionServer y CramionPlayer (la del editor)
    std::filesystem::path project;             // carpeta del proyecto
    std::string scene;                         // relativa a Assets, con '/' (o absoluta)
    std::filesystem::path scripts_dll;         // scripts de C++ compilados por el editor (vacio = sin)
    std::filesystem::path log_folder;          // Library/MultiPlay: registro del servidor
    std::array<int, 4> area{0, 0, 1280, 720};  // x, y, ancho, alto donde repartir las ventanas
};

// Mosaico de n ventanas en el area (x, y, ancho, alto): ceil(raiz(n)) columnas
// y las filas que hagan falta; cada una de como poco 320x240.
std::vector<std::array<int, 4>> tileWindows(int n, const std::array<int, 4>& area);

// Argumentos (sin el ejecutable) del servidor y del jugador `index` (1..n).
std::vector<std::string> multiPlayServerArgs(const MultiPlayLaunch& launch, const MultiPlayOptions& options);
std::vector<std::string> multiPlayClientArgs(const MultiPlayLaunch& launch, const MultiPlayOptions& options, int index,
                                             const std::array<int, 4>& rect);

// Linea de ordenes de Windows a partir de argv (comillas y barras invertidas
// como las lee CommandLineToArgvW / el CRT).
std::string quoteCommandLine(const std::vector<std::string>& argv);

// Area de trabajo (sin barra de tareas) donde poner las ventanas: la de otro
// monitor que el de `editor_window` (HWND en Windows) si lo hay; si no, la del
// suyo. En Linux, {0, 0, 1920, 1080} (las coloca el gestor de ventanas).
std::array<int, 4> multiPlayTileArea(void* editor_window);

// El registro del servidor dice que tiene la escena lista ("[Servidor] Escena ... lista").
bool serverLogReady(const std::string& log);

class MultiPlay {
public:
    MultiPlay();
    ~MultiPlay();  // cierra lo que siga abierto
    MultiPlay(const MultiPlay&) = delete;
    MultiPlay& operator=(const MultiPlay&) = delete;

    MultiPlayOptions& options() { return options_; }
    const MultiPlayOptions& options() const { return options_; }

    // Lanza el servidor; los jugadores, cuando el servidor tenga la escena
    // lista (poll). false con el motivo en `error`.
    bool start(const MultiPlayLaunch& launch, std::string* error);
    void stop();  // los cierra todos
    bool running() const;
    // Cada frame: lanza los jugadores cuando toca y quita los que se cerraron.
    void poll();
    // Una linea para el desplegable ("Servidor + 2 jugadores", "Esperando al servidor"...).
    std::string status() const;
    const std::filesystem::path& serverLog() const { return server_log_; }

    struct Child {
        std::string name;              // "Servidor", "Jugador 1"...
        std::uintptr_t process = 0;    // HANDLE (Windows) o pid (Linux)
        bool server = false;
    };

private:
    bool spawn(const std::filesystem::path& exe, const std::vector<std::string>& args, const std::string& name,
               const std::filesystem::path& output, bool server, std::string* error);
    bool alive(Child& child, int* exit_code);
    void closeChild(Child& child);
    void launchClients();

    enum class Phase { Idle, WaitingServer, Running };
    MultiPlayOptions options_;
    MultiPlayLaunch launch_;
    std::vector<Child> children_;
    Phase phase_ = Phase::Idle;
    std::chrono::steady_clock::time_point started_{};
    std::chrono::steady_clock::time_point last_check_{};
    std::filesystem::path server_log_;
    std::string message_;
    void* job_ = nullptr;  // Windows: los procesos mueren con el editor
};

}  // namespace cramion::editor

#endif  // CRAMION_EDITOR_EDITOR_MULTI_PLAY_H
