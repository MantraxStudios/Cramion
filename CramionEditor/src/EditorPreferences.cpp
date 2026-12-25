// Preferencias del editor: el texto (ver EditorPreferences.h). El disco y la
// ventana van en EditorPreferencesWindow.cpp.

#include "EditorPreferences.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace cramion::editor::prefs {

namespace {

std::string_view trim(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    return s;
}

bool readFloat(std::string_view value, float lo, float hi, float& out) {
    const std::string text(value);
    char* end = nullptr;
    const float v = std::strtof(text.c_str(), &end);
    if (end == text.c_str() || !std::isfinite(v)) return false;
    out = std::clamp(v, lo, hi);
    return true;
}

bool readInt(std::string_view value, int lo, int hi, int& out) {
    const std::string text(value);
    char* end = nullptr;
    const long v = std::strtol(text.c_str(), &end, 10);
    if (end == text.c_str()) return false;
    out = static_cast<int>(std::clamp<long>(v, lo, hi));
    return true;
}

bool readBool(std::string_view value, bool& out) {
    if (value == "1" || value == "true" || value == "si" || value == "sí") {
        out = true;
        return true;
    }
    if (value == "0" || value == "false" || value == "no") {
        out = false;
        return true;
    }
    return false;
}

}  // namespace

Preferences parse(std::string_view text) {
    Preferences p;
    while (!text.empty()) {
        const std::size_t end = text.find('\n');
        std::string_view line = trim(text.substr(0, end));
        text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1);
        if (line.empty() || line.front() == '#' || line.front() == ';') continue;
        const std::size_t eq = line.find('=');
        if (eq == std::string_view::npos) continue;
        const std::string_view key = trim(line.substr(0, eq));
        const std::string_view value = trim(line.substr(eq + 1));
        if (key == "EscalaInterfaz") readFloat(value, 0.5f, 3.0f, p.ui_scale);
        else if (key == "ModoInterfaz") parseUiMode(value, p.ui_mode);
        else if (key == "RecuadroModo") readInt(value, 0, 2, p.box_mode);
        else if (key == "RecuadroRaiz") readBool(value, p.box_roots);
        else if (key == "AjusteVerticeRadio") readFloat(value, 4.0f, 200.0f, p.vertex_snap_radius);
        else if (key == "ConsolaHora") readBool(value, p.console_time);
        else if (key == "ConsolaInfo") readBool(value, p.console_info);
        else if (key == "ConsolaAvisos") readBool(value, p.console_warnings);
        else if (key == "ConsolaErrores") readBool(value, p.console_errors);
        else if (key == "ConsolaAgrupar") readBool(value, p.console_collapse);
        else if (key == "Recuadro") readBool(value, p.box_select);
    }
    return p;
}

std::string format(const Preferences& p) {
    char scale[32];
    std::snprintf(scale, sizeof(scale), "%.2f", static_cast<double>(p.ui_scale));
    char radius[32];
    std::snprintf(radius, sizeof(radius), "%.0f", static_cast<double>(p.vertex_snap_radius));
    std::string out = "# Preferencias del editor de Cramion en este PC (Editar > Preferencias)\n";
    out += "EscalaInterfaz=" + std::string(scale) + "\n";
    out += "ModoInterfaz=" + std::string(uiModeId(p.ui_mode)) + "\n";
    out += "RecuadroModo=" + std::to_string(p.box_mode) + "\n";
    out += "RecuadroRaiz=" + std::string(p.box_roots ? "1" : "0") + "\n";
    out += "AjusteVerticeRadio=" + std::string(radius) + "\n";
    out += "ConsolaHora=" + std::string(p.console_time ? "1" : "0") + "\n";
    out += "ConsolaInfo=" + std::string(p.console_info ? "1" : "0") + "\n";
    out += "ConsolaAvisos=" + std::string(p.console_warnings ? "1" : "0") + "\n";
    out += "ConsolaErrores=" + std::string(p.console_errors ? "1" : "0") + "\n";
    out += "ConsolaAgrupar=" + std::string(p.console_collapse ? "1" : "0") + "\n";
    out += "Recuadro=" + std::string(p.box_select ? "1" : "0") + "\n";
    return out;
}

namespace {

// Las secciones ("[Tipo][Nombre]" y sus lineas) que cumplen `wanted`, que
// recibe la linea de su cabecera. Lo que va antes de la primera, fuera.
template <class Wanted>
std::string sections(std::string_view ini, const Wanted& wanted) {
    std::string out;
    bool keep = false;
    while (!ini.empty()) {
        const std::size_t end = ini.find('\n');
        std::string_view line = ini.substr(0, end);
        ini = end == std::string_view::npos ? std::string_view() : ini.substr(end + 1);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (!line.empty() && line.front() == '[') keep = wanted(line);
        if (!keep) continue;
        out += line;
        out += '\n';
    }
    return out;
}

bool isLayoutSection(std::string_view header) {
    return header.starts_with("[Window][") || header.starts_with("[Docking][");
}

bool isModeSection(std::string_view header) {
    return isLayoutSection(header) || header.starts_with("[CramionVentanas][");
}

}  // namespace

std::string layoutSections(std::string_view ini) {
    return sections(ini, isLayoutSection);
}

std::string iniForMode(std::string_view current, std::string_view target) {
    std::string out = sections(current, [](std::string_view header) { return !isModeSection(header); });
    out += sections(target, isModeSection);
    return out;
}

std::string sanitizeLayoutName(std::string_view name) {
    std::string out;
    for (const char c : name) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (u < 0x20 || c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' ||
            c == '|') {
            continue;
        }
        out.push_back(c);
    }
    std::string result(trim(out));
    if (result.size() > 64) {
        // Sin cortar una letra de UTF-8 por la mitad: si el primer byte que
        // sobra es de continuacion, se corta donde empieza esa letra.
        std::size_t cut = 64;
        if ((static_cast<unsigned char>(result[cut]) & 0xC0) == 0x80) {
            while (cut > 0 && (static_cast<unsigned char>(result[cut]) & 0xC0) == 0x80) --cut;
        }
        result.resize(cut);
    }
    // Sin puntos ni espacios al final (Windows los quita; tambien los que deja
    // el corte) ni nombres de solo puntos.
    while (!result.empty() && (result.back() == '.' || result.back() == ' ')) result.pop_back();
    // Ni nombres de dispositivo de Windows ("CON.ini", "nul.ini" o "COM1.ini" no
    // son archivos): lo que va antes del primer punto lleva un "_" detras.
    std::size_t base = std::min(result.find('.'), result.size());
    while (base > 0 && result[base - 1] == ' ') --base;
    std::string upper = result.substr(0, base);
    for (char& c : upper) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    const bool port = upper.starts_with("COM") || upper.starts_with("LPT");
    const bool numbered = port && ((upper.size() == 4 && std::isdigit(static_cast<unsigned char>(upper[3])) != 0) ||
                                   upper == upper.substr(0, 3) + "\xC2\xB9" || upper == upper.substr(0, 3) + "\xC2\xB2" ||
                                   upper == upper.substr(0, 3) + "\xC2\xB3");
    if (upper == "CON" || upper == "PRN" || upper == "AUX" || upper == "NUL" || numbered) result.insert(base, "_");
    return result;
}


std::string layoutFile(std::string_view imgui_ini, const std::vector<std::pair<std::string, bool>>& windows) {
    const char newline = '\x0A';
    std::string out = "; Disposicion del editor de Cramion (Ventana > Disposiciones)";
    out += newline;
    if (!windows.empty()) {
        out += "[CramionLayout][Ventanas]";
        out += newline;
        for (const auto& [name, open] : windows) {
            out += name;
            out += open ? "=1" : "=0";
            out += newline;
        }
        out += newline;
    }
    out += layoutSections(imgui_ini);
    return out;
}

std::vector<std::pair<std::string, bool>> layoutWindows(std::string_view layout) {
    std::vector<std::pair<std::string, bool>> out;
    bool inside = false;
    while (!layout.empty()) {
        const std::size_t end = layout.find('\x0A');
        std::string_view line = trim(layout.substr(0, end));
        layout = end == std::string_view::npos ? std::string_view() : layout.substr(end + 1);
        if (line.empty() || line.front() == ';') continue;
        if (line.front() == '[') {
            inside = line == "[CramionLayout][Ventanas]";
            continue;
        }
        if (!inside) continue;
        const std::size_t eq = line.find('=');
        if (eq == std::string_view::npos) continue;
        bool open = false;
        if (!readBool(trim(line.substr(eq + 1)), open)) continue;
        out.emplace_back(std::string(trim(line.substr(0, eq))), open);
    }
    return out;
}

}  // namespace cramion::editor::prefs
