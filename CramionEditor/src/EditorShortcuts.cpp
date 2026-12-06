// Atajos configurables del editor (ver EditorShortcuts.h). El archivo (file,
// loadFile, saveFile) va en EditorPreferencesWindow.cpp (usa las carpetas
// del editor); aqui, el texto y el teclado de ImGui.

#include "EditorShortcuts.h"

#include "ConsoleModel.h"  // foldForSearch

#include <imgui.h>

#include <algorithm>
#include <cctype>

namespace cramion::editor::shortcuts {

namespace {

// Teclas con nombre: el que se escribe (el primero) y otros que tambien se
// entienden al leer (en ingles, sin tildes, el simbolo).
struct KeyName {
    ImGuiKey key;
    const char* names[4];
};

const KeyName kNamedKeys[] = {
    {ImGuiKey_Tab, {"Tab", "Tabulador"}},
    {ImGuiKey_LeftArrow, {"Izquierda", "Left", "FlechaIzquierda"}},
    {ImGuiKey_RightArrow, {"Derecha", "Right", "FlechaDerecha"}},
    {ImGuiKey_UpArrow, {"Arriba", "Up", "FlechaArriba"}},
    {ImGuiKey_DownArrow, {"Abajo", "Down", "FlechaAbajo"}},
    {ImGuiKey_PageUp, {"RePág", "RePag", "PageUp", "PgUp"}},
    {ImGuiKey_PageDown, {"AvPág", "AvPag", "PageDown", "PgDn"}},
    {ImGuiKey_Home, {"Inicio", "Home"}},
    {ImGuiKey_End, {"Fin", "End"}},
    {ImGuiKey_Insert, {"Insert", "Ins", "Insertar"}},
    {ImGuiKey_Delete, {"Supr", "Delete", "Del", "Suprimir"}},
    {ImGuiKey_Backspace, {"Retroceso", "Backspace"}},
    {ImGuiKey_Space, {"Espacio", "Space"}},
    {ImGuiKey_Enter, {"Intro", "Enter", "Return"}},
    {ImGuiKey_Escape, {"Esc", "Escape"}},
    {ImGuiKey_Apostrophe, {"Apóstrofo", "Apostrofo", "'"}},
    {ImGuiKey_Comma, {"Coma", "Comma", ","}},
    {ImGuiKey_Minus, {"Menos", "Minus", "-"}},
    {ImGuiKey_Period, {"Punto", "Period", "."}},
    {ImGuiKey_Slash, {"Barra", "Slash", "/"}},
    {ImGuiKey_Semicolon, {"PuntoYComa", "Semicolon", ";"}},
    {ImGuiKey_Equal, {"Igual", "Equal", "="}},
    {ImGuiKey_LeftBracket, {"CorcheteIzq", "LeftBracket", "["}},
    {ImGuiKey_Backslash, {"BarraInv", "Backslash", "\\"}},
    {ImGuiKey_RightBracket, {"CorcheteDer", "RightBracket", "]"}},
    {ImGuiKey_GraveAccent, {"Acento", "GraveAccent", "`"}},
    {ImGuiKey_KeypadDecimal, {"Num.", "NumDecimal"}},
    {ImGuiKey_KeypadDivide, {"Num/", "NumDivide"}},
    {ImGuiKey_KeypadMultiply, {"Num*", "NumMultiply"}},
    {ImGuiKey_KeypadSubtract, {"Num-", "NumSubtract"}},
    {ImGuiKey_KeypadAdd, {"Num+", "NumAdd"}},
    {ImGuiKey_KeypadEnter, {"NumIntro", "NumEnter"}},
};

bool sameName(std::string_view a, std::string_view b) {
    return console::foldForSearch(a) == console::foldForSearch(b);
}

std::string_view trim(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    return s;
}

// Las de siempre. Los nombres (id) no cambian nunca: estan en los archivos.
const ActionInfo kActions[] = {
    {Action::SaveScene, "escena.guardar", "Guardar la escena", "Archivo y escena", "Ctrl+S"},
    {Action::SaveSceneAs, "escena.guardar_como", "Guardar la escena como...", "Archivo y escena", "Ctrl+Mayús+S"},
    {Action::NewScene, "escena.nueva", "Escena nueva", "Archivo y escena", "Ctrl+N"},
    {Action::Undo, "edicion.deshacer", "Deshacer", "Edición", "Ctrl+Z", true},
    {Action::Redo, "edicion.rehacer", "Rehacer", "Edición", "Ctrl+Y", true},
    {Action::Delete, "edicion.borrar", "Borrar", "Edición", "Supr", true},
    {Action::Duplicate, "edicion.duplicar", "Duplicar", "Edición", "Ctrl+D"},
    {Action::Copy, "edicion.copiar", "Copiar", "Edición", "Ctrl+C"},
    {Action::Paste, "edicion.pegar", "Pegar", "Edición", "Ctrl+V"},
    {Action::Rename, "edicion.renombrar", "Renombrar (Jerarquía)", "Edición", "F2"},
    {Action::Play, "play.jugar", "Play / parar", "Play", "Ctrl+P"},
    {Action::Pause, "play.pausa", "Pausa", "Play", "Ctrl+Mayús+P"},
    {Action::ToolNone, "vista.seleccionar", "Herramienta: seleccionar (sin gizmo)", "Vista de Escena", "Q"},
    {Action::ToolMove, "vista.mover", "Herramienta: mover", "Vista de Escena", "W"},
    {Action::ToolRotate, "vista.rotar", "Herramienta: rotar", "Vista de Escena", "E"},
    {Action::ToolScale, "vista.escalar", "Herramienta: escalar", "Vista de Escena", "R"},
    {Action::ToggleSpace, "vista.espacio", "Gizmo local / global", "Vista de Escena", "X"},
    {Action::TogglePivot, "vista.pivote", "Pivote: centro / cada objeto", "Vista de Escena", "Z"},
    {Action::ToggleGizmos, "vista.gizmos", "Mostrar gizmos e iconos", "Vista de Escena", "G"},
    {Action::StampMode, "vista.estampar", "Estampar decals", "Vista de Escena", "T"},
    {Action::PaintMode, "vista.pintar", "Pintar prefabs", "Vista de Escena", "B"},
    {Action::Focus, "vista.enfocar", "Enfocar la selección", "Vista de Escena", "F"},
    {Action::VertexSnap, "ajuste.vertice", "Ajuste a vértice (mantener)", "Ajustes y colocación", "V", false, true},
    {Action::SurfaceSnap, "ajuste.superficie", "Ajuste a superficie (mantener al arrastrar)", "Ajustes y colocación", "Ctrl+Mayús", false, true},
    {Action::DropToGround, "objeto.bajar_al_suelo", "Bajar al suelo", "Ajustes y colocación", "Fin"},
    {Action::InsertKeys, "animacion.insertar_claves", "Insertar claves (posición, rotación, escala)", "Animación", "I"},
    {Action::RemoveKeys, "animacion.quitar_claves", "Quitar claves", "Animación", "Alt+I"},
    {Action::Manual, "ayuda.manual", "Abrir el manual", "Ayuda", "F1"},
};
static_assert(sizeof(kActions) / sizeof(kActions[0]) == kActionCount, "una entrada por accion, en el orden de Action");

Chord defaultChord(Action action) {
    return parseChord(info(action).chord).value_or(Chord{});
}

}  // namespace

// -----------------------------------------------------------------------------
// Nombres
// -----------------------------------------------------------------------------

std::string keyName(int key) {
    if (key >= ImGuiKey_A && key <= ImGuiKey_Z) return std::string(1, static_cast<char>('A' + (key - ImGuiKey_A)));
    if (key >= ImGuiKey_0 && key <= ImGuiKey_9) return std::string(1, static_cast<char>('0' + (key - ImGuiKey_0)));
    if (key >= ImGuiKey_F1 && key <= ImGuiKey_F12) return "F" + std::to_string(key - ImGuiKey_F1 + 1);
    if (key >= ImGuiKey_Keypad0 && key <= ImGuiKey_Keypad9) return "Num" + std::to_string(key - ImGuiKey_Keypad0);
    for (const KeyName& k : kNamedKeys) {
        if (k.key == key) return k.names[0];
    }
    return {};
}

int keyFromName(std::string_view name) {
    name = trim(name);
    if (name.empty()) return 0;
    if (name.size() == 1) {
        const char c = static_cast<char>(std::toupper(static_cast<unsigned char>(name[0])));
        if (c >= 'A' && c <= 'Z') return ImGuiKey_A + (c - 'A');
        if (c >= '0' && c <= '9') return ImGuiKey_0 + (c - '0');
    }
    if ((name[0] == 'F' || name[0] == 'f') && name.size() <= 3) {
        int n = 0;
        bool digits = true;
        for (std::size_t i = 1; i < name.size(); ++i) {
            if (!std::isdigit(static_cast<unsigned char>(name[i]))) digits = false;
            else n = n * 10 + (name[i] - '0');
        }
        if (digits && name.size() > 1 && n >= 1 && n <= 12) return ImGuiKey_F1 + (n - 1);
    }
    if (name.size() == 4 && sameName(name.substr(0, 3), "num") && std::isdigit(static_cast<unsigned char>(name[3]))) {
        return ImGuiKey_Keypad0 + (name[3] - '0');
    }
    for (const KeyName& k : kNamedKeys) {
        for (const char* n : k.names) {
            if (n != nullptr && sameName(name, n)) return k.key;
        }
    }
    return 0;
}

std::optional<Chord> parseChord(std::string_view text) {
    text = trim(text);
    Chord chord;
    if (text.empty() || sameName(text, "ninguno") || sameName(text, "none") || sameName(text, "-")) return chord;
    // Partes separadas por '+'; "Num+" lleva el suyo (queda una parte vacia al final).
    std::vector<std::string> parts;
    std::string current;
    for (const char c : text) {
        if (c == '+') {
            parts.push_back(current);
            current.clear();
        } else {
            current.push_back(c);
        }
    }
    parts.push_back(current);
    if (parts.size() >= 2 && trim(parts.back()).empty() && sameName(trim(parts[parts.size() - 2]), "num")) {
        parts.pop_back();
        parts.back() += "+";
    }
    for (const std::string& raw : parts) {
        const std::string_view part = trim(raw);
        if (part.empty()) return std::nullopt;
        if (sameName(part, "ctrl") || sameName(part, "control") || sameName(part, "ctl")) {
            chord.ctrl = true;
        } else if (sameName(part, "mayús") || sameName(part, "mayus") || sameName(part, "shift") ||
                   sameName(part, "mayúsculas")) {
            chord.shift = true;
        } else if (sameName(part, "alt")) {
            chord.alt = true;
        } else {
            if (chord.key != 0) return std::nullopt;  // dos teclas
            chord.key = keyFromName(part);
            if (chord.key == 0) return std::nullopt;
        }
    }
    return chord;
}

std::string formatChord(const Chord& chord) {
    if (chord.empty()) return "Ninguno";
    std::string out;
    const auto add = [&](std::string_view part) {
        if (!out.empty()) out += '+';
        out += part;
    };
    if (chord.ctrl) add("Ctrl");
    if (chord.shift) add("Mayús");
    if (chord.alt) add("Alt");
    if (chord.key != 0) add(keyName(chord.key));
    return out;
}

// -----------------------------------------------------------------------------
// Acciones
// -----------------------------------------------------------------------------

std::span<const ActionInfo> actions() {
    return kActions;
}

const ActionInfo& info(Action action) {
    return kActions[std::clamp<std::size_t>(static_cast<std::size_t>(action), 0, kActionCount - 1)];
}

std::optional<Action> actionFromId(std::string_view id) {
    id = trim(id);
    for (const ActionInfo& a : kActions) {
        if (id == a.id) return a.action;
    }
    return std::nullopt;
}

Map::Map() {
    resetAll();
}

void Map::reset(Action action) {
    chords_[static_cast<std::size_t>(action)] = defaultChord(action);
}

void Map::resetAll() {
    for (const ActionInfo& a : kActions) reset(a.action);
}

bool Map::isDefault(Action action) const {
    return chord(action) == defaultChord(action);
}

void Map::load(std::string_view text, std::vector<std::string>* errors) {
    int number = 0;
    while (!text.empty()) {
        const std::size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1);
        ++number;
        if (const std::size_t hash = line.find('#'); hash != std::string_view::npos) line = line.substr(0, hash);
        line = trim(line);
        if (line.empty()) continue;
        const std::size_t eq = line.find('=');
        const auto fail = [&](const std::string& why) {
            if (errors != nullptr) errors->push_back("linea " + std::to_string(number) + ": " + why);
        };
        if (eq == std::string_view::npos) {
            fail("falta '=' (accion = atajo)");
            continue;
        }
        const std::string_view id = trim(line.substr(0, eq));
        const std::string_view value = trim(line.substr(eq + 1));
        const std::optional<Action> action = actionFromId(id);
        if (!action) {
            fail("accion desconocida \"" + std::string(id) + "\"");
            continue;
        }
        const std::optional<Chord> chord = parseChord(value);
        if (!chord) {
            fail("atajo que no se entiende \"" + std::string(value) + "\"");
            continue;
        }
        // Las de pulsar necesitan una tecla; solo modificadores, solo las de mantener.
        if (chord->key == 0 && !chord->empty() && !info(*action).hold) {
            fail("\"" + std::string(value) + "\" no tiene tecla");
            continue;
        }
        set(*action, *chord);
    }
}

std::string Map::save() const {
    std::string out =
        "# Atajos del editor de Cramion (Editar > Preferencias > Atajos).\n"
        "# accion = atajo   (Ctrl, Mayus, Alt y una tecla: Ctrl+Mayus+S, Supr, F2, Fin...; Ninguno = sin atajo)\n";
    const char* group = "";
    for (const ActionInfo& a : kActions) {
        if (std::string_view(group) != a.group) {
            group = a.group;
            out += "\n# --- ";
            out += group;
            out += " ---\n";
        }
        // Las de siempre, comentadas: el de siempre puede cambiar en otra version.
        if (isDefault(a.action)) out += "# ";
        out += a.id;
        out += " = ";
        out += formatChord(chord(a.action));
        out += "    # ";
        out += a.label;
        if (!isDefault(a.action)) {
            out += " (de siempre: ";
            out += formatChord(defaultChord(a.action));
            out += ")";
        }
        out += '\n';
    }
    return out;
}

std::vector<std::pair<Action, Action>> Map::conflicts() const {
    std::vector<std::pair<Action, Action>> out;
    for (std::size_t i = 0; i < kActionCount; ++i) {
        if (chords_[i].empty()) continue;
        for (std::size_t j = i + 1; j < kActionCount; ++j) {
            if (chords_[i] == chords_[j]) out.emplace_back(static_cast<Action>(i), static_cast<Action>(j));
        }
    }
    return out;
}

Map& current() {
    static Map map;
    return map;
}

namespace {
bool g_suspended = false;
}  // namespace

void setSuspended(bool suspended) {
    g_suspended = suspended;
}

// -----------------------------------------------------------------------------
// Con el teclado de ImGui
// -----------------------------------------------------------------------------

namespace {

bool modifiersAre(const Chord& chord) {
    const ImGuiIO& io = ImGui::GetIO();
    return io.KeyCtrl == chord.ctrl && io.KeyShift == chord.shift && io.KeyAlt == chord.alt;
}

}  // namespace

bool pressed(Action action) {
    if (g_suspended) return false;
    const Chord& chord = current().chord(action);
    if (chord.key == 0 || !modifiersAre(chord)) return false;
    return ImGui::IsKeyPressed(static_cast<ImGuiKey>(chord.key), info(action).repeat);
}

bool held(Action action) {
    if (g_suspended) return false;
    const Chord& chord = current().chord(action);
    if (chord.empty() || !modifiersAre(chord)) return false;
    return chord.key == 0 || ImGui::IsKeyDown(static_cast<ImGuiKey>(chord.key));
}

std::string label(Action action) {
    const Chord& chord = current().chord(action);
    return chord.empty() ? std::string() : formatChord(chord);
}

std::optional<Chord> capture() {
    const ImGuiIO& io = ImGui::GetIO();
    for (int key = ImGuiKey_NamedKey_BEGIN; key < ImGuiKey_NamedKey_END; ++key) {
        if (keyName(key).empty()) continue;  // modificadores, raton, mando...
        if (!ImGui::IsKeyPressed(static_cast<ImGuiKey>(key), false)) continue;
        Chord chord;
        chord.key = key;
        chord.ctrl = io.KeyCtrl;
        chord.shift = io.KeyShift;
        chord.alt = io.KeyAlt;
        return chord;
    }
    return std::nullopt;
}

}  // namespace cramion::editor::shortcuts
