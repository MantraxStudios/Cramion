#ifndef CRAMION_EDITOR_EDITOR_SHORTCUTS_H
#define CRAMION_EDITOR_EDITOR_SHORTCUTS_H

// Atajos configurables del editor (ROADMAP 3.4, parte de F2-12).
//
// Cada accion tiene un nombre estable (el del archivo), una etiqueta y su
// combinacion de siempre. El archivo de atajos es
// %LOCALAPPDATA%/Cramion/Settings/EditorShortcuts.ini (del PC, no del
// proyecto), una linea por accion:
//
//   # comentario
//   escena.guardar = Ctrl+S
//   vista.mover = W
//   ajuste.vertice = V        (mantener)
//   ajuste.superficie = Ctrl+Mayus  (solo modificadores: mantener al arrastrar)
//   objeto.bajar_al_suelo = Fin
//   edicion.duplicar = Ninguno       (sin atajo)
//
// Lo que no esta en el archivo se queda con el de siempre; una linea que no
// se entiende se ignora (y se avisa en la Consola). Al guardar, las que
// siguen con el de siempre van comentadas (#): asi una version nueva puede
// cambiar el de siempre sin que el archivo lo tape. Se editan tambien en
// Editar > Preferencias > Atajos.
//
// La lectura y escritura del texto y los nombres de las teclas no usan ImGui
// (se prueban en consola); pressed/held/label miran el teclado de ImGui.

#include <array>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace cramion::editor::shortcuts {

// Una combinacion: tecla (ImGuiKey; 0 = ninguna) y modificadores. Sin tecla
// pero con modificadores: una accion de "mantener" que son solo modificadores
// (ajuste a superficie: Ctrl+Mayus mientras se arrastra).
struct Chord {
    int key = 0;
    bool ctrl = false;
    bool shift = false;
    bool alt = false;

    bool empty() const { return key == 0 && !ctrl && !shift && !alt; }
    friend bool operator==(const Chord&, const Chord&) = default;
};

// "Ctrl+Mayus+S", "Supr", "F2", "Fin", "Ctrl+Shift+Z" (tambien en ingles y sin
// tildes), "Ninguno" o vacio = sin atajo. nullopt si no se entiende.
std::optional<Chord> parseChord(std::string_view text);
// "Ctrl+Mayús+S"; "Ninguno" si esta vacio.
std::string formatChord(const Chord& chord);
// El nombre de una tecla (ImGuiKey) y al reves; vacio / 0 si no esta en la tabla.
std::string keyName(int key);
int keyFromName(std::string_view name);

enum class Action : int {
    SaveScene,
    SaveSceneAs,
    NewScene,
    Undo,
    Redo,
    Delete,
    Duplicate,
    Copy,
    Paste,
    Rename,
    Play,
    Pause,
    ToolNone,
    ToolMove,
    ToolRotate,
    ToolScale,
    ToggleSpace,
    TogglePivot,
    ToggleGizmos,
    StampMode,
    PaintMode,
    Focus,
    VertexSnap,
    SurfaceSnap,
    DropToGround,
    InsertKeys,
    RemoveKeys,
    Manual,
    Count
};
constexpr std::size_t kActionCount = static_cast<std::size_t>(Action::Count);

struct ActionInfo {
    Action action;
    const char* id;       // en el archivo (no cambiar nunca)
    const char* label;    // en Preferencias
    const char* group;    // seccion en Preferencias
    const char* chord;    // la de siempre
    bool repeat = false;  // se repite al mantener (deshacer, rehacer, borrar)
    bool hold = false;    // se mira si esta pulsada (ajustes), no al pulsar
};
std::span<const ActionInfo> actions();
const ActionInfo& info(Action action);
std::optional<Action> actionFromId(std::string_view id);

class Map {
public:
    Map();  // con las de siempre

    const Chord& chord(Action action) const { return chords_[static_cast<std::size_t>(action)]; }
    void set(Action action, const Chord& chord) { chords_[static_cast<std::size_t>(action)] = chord; }
    void reset(Action action);
    void resetAll();
    bool isDefault(Action action) const;

    // Lee el texto del archivo encima de lo que hay. `errors`: las lineas que
    // no se entendieron ("linea 3: ...").
    void load(std::string_view text, std::vector<std::string>* errors = nullptr);
    // Todas las acciones, con su etiqueta en un comentario; las que tienen el
    // de siempre, comentadas.
    std::string save() const;

    // Parejas de acciones con la misma combinacion (y que no sea vacia).
    std::vector<std::pair<Action, Action>> conflicts() const;

private:
    std::array<Chord, kActionCount> chords_{};
};

// --- Los del editor (uno por proceso) ---
Map& current();
// El disco (EditorPreferencesWindow.cpp): %LOCALAPPDATA%/Cramion/Settings/EditorShortcuts.ini.
std::filesystem::path file();
// Lee el archivo encima de los de siempre (si no existe, los de siempre). Las
// lineas que no se entienden se avisan en la Consola (y en `errors`).
void loadFile(std::vector<std::string>* errors = nullptr);
bool saveFile();
// Sin atajos (pressed/held devuelven false): mientras Preferencias espera la
// combinacion nueva, para que no haga ademas lo que hacia.
void setSuspended(bool suspended);

// --- Con el teclado de ImGui (entre NewFrame y Render) ---
// Se pulso la combinacion (modificadores exactos); con repeticion si la
// accion la tiene.
bool pressed(Action action);
// La tecla y los modificadores estan pulsados (acciones de mantener).
bool held(Action action);
// Para los menus ("Ctrl+S"); vacio sin atajo.
std::string label(Action action);
// La combinacion que se esta pulsando ahora (para capturar una nueva en
// Preferencias): la primera tecla que no es un modificador, con los
// modificadores. nullopt si no hay ninguna.
std::optional<Chord> capture();

}  // namespace cramion::editor::shortcuts

#endif  // CRAMION_EDITOR_EDITOR_SHORTCUTS_H
