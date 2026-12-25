// Consola del editor (ROADMAP 3.4): hora de cada linea, filtros por nivel
// con sus contadores, agrupar las repetidas (con cuantas), buscar sin
// mayusculas ni tildes, ir al objeto que nombra una linea y solo las filas
// que se ven (ImGuiListClipper sobre las filas ya filtradas).
//
// Lo que se muestra lo lleva console::Model (ConsoleModel.h, probado en
// consola): las lineas nuevas del EditorLog se copian una vez (con su mutex,
// solo si hay alguna: total() y clears() se leen sin el) y los contadores y
// el filtro se mantienen al anadir, no se recuentan cada frame.

#include "EditorApp.h"

#include "ConsoleModel.h"
#include "Dialogs.h"
#include "EditorLog.h"
#include "EditorPreferences.h"
#include "EditorShortcuts.h"
#include "EditorUxState.h"
#include "Theme.h"

#include <CramionCore/scripting/CppScripts.h>
#include <CramionCore/scripting/VisualScript.h>

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <mutex>
#include <string>
#include <vector>

namespace cramion::editor {

namespace {

ImU32 levelColor(int level) {
    const ImU32 colors[console::kLevelCount] = {theme::kTextDim, theme::kYellow, theme::kRed};
    return colors[level];
}
constexpr const char* kLevelNames[console::kLevelCount] = {"Info", "Avisos", "Errores"};

// Boton de un nivel: su color, cuantas lineas tiene y si se ven.
bool levelToggle(const char* id, int level, std::size_t count, bool& on) {
    char text[64];
    std::snprintf(text, sizeof(text), "%s %zu###%s", kLevelNames[level], count, id);
    const ImU32 color = levelColor(level);
    ImGui::PushStyleColor(ImGuiCol_Button, on ? theme::withAlpha(color, 64) : theme::kBg3);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, on ? theme::withAlpha(color, 100) : theme::kBg4);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, theme::withAlpha(color, 140));
    ImGui::PushStyleColor(ImGuiCol_Text, on ? (count > 0 ? theme::kText : theme::kTextDim) : theme::kTextFaint);
    const bool pressed = ImGui::Button(text);
    ImGui::PopStyleColor(4);
    ImGui::SetItemTooltip(on ? "Ocultar estas lineas" : "Mostrar estas lineas");
    if (pressed) on = !on;
    return pressed;
}

// Rutas comparables: minusculas y con '/'.
std::string normalizedPath(std::string_view path) {
    std::string out;
    out.reserve(path.size());
    for (const char c : path) {
        out.push_back(c == '\\' ? '/' : static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

// La ruta de un script (dentro de Assets) es la que nombra la linea: igual,
// o una acaba en la otra ("Jugador.cpp" y "Scripts/Jugador.cpp").
bool sameScript(std::string_view script, std::string_view reference) {
    if (script.empty() || reference.empty()) return false;
    const std::string a = normalizedPath(script);
    const std::string b = normalizedPath(reference);
    if (a == b) return true;
    const auto endsWith = [](const std::string& text, const std::string& tail) {
        return text.size() > tail.size() && text.compare(text.size() - tail.size(), tail.size(), tail) == 0 &&
               text[text.size() - tail.size() - 1] == '/';
    };
    return endsWith(a, b) || endsWith(b, a);
}

// "Scripts/Arma.h" tambien es la clase de "Scripts/Arma.cpp": mismo nombre sin extension.
std::string withoutExtension(std::string_view path) {
    const std::size_t dot = path.find_last_of('.');
    const std::size_t slash = path.find_last_of("/\\");
    if (dot == std::string_view::npos || (slash != std::string_view::npos && dot < slash)) return std::string(path);
    return std::string(path.substr(0, dot));
}

}  // namespace

void EditorApp::drawConsoleContents() {
    EditorUxState& u = ux();
    console::Model& model = u.console;
    prefs::Preferences& p = prefs::current();
    EditorLog& log = EditorLog::instance();

    // Lo nuevo del EditorLog: sin el mutex si no hay nada (total y clears son atomicos).
    if (log.clears() != u.console_clears) {
        u.console_clears = log.clears();
        model.clear();
    }
    if (log.total() != model.nextSeq()) {
        std::lock_guard lock(log.mutex());
        const auto& entries = log.entries();
        const std::uint64_t total = log.total();
        const std::uint64_t first = total - entries.size();
        for (std::uint64_t i = std::max(model.nextSeq(), first); i < total; ++i) {
            const EditorLog::Entry& e = entries[static_cast<std::size_t>(i - first)];
            model.append(static_cast<console::Level>(e.level), e.text, e.time_ms, i);
        }
        if (model.nextSeq() < total) model.setNextSeq(total);
    }

    // Barra: limpiar, niveles con sus contadores, agrupar, hora y buscar.
    if (ImGui::Button("Limpiar")) {
        log.clear();
        u.console_clears = log.clears();
        model.clear();
        u.console_selected = ~0ull;
        u.console_status.clear();
    }
    ImGui::SameLine();
    ImGui::Checkbox("Auto-desplazar", &console_autoscroll_);
    bool changed = false;
    ImGui::SameLine(0.0f, 10.0f);
    changed |= levelToggle("info", 0, model.count(console::Level::Info), p.console_info);
    ImGui::SameLine(0.0f, 3.0f);
    changed |= levelToggle("avisos", 1, model.count(console::Level::Warning), p.console_warnings);
    ImGui::SameLine(0.0f, 3.0f);
    changed |= levelToggle("errores", 2, model.count(console::Level::Error), p.console_errors);
    ImGui::SameLine(0.0f, 10.0f);
    changed |= ImGui::Checkbox("Agrupar", &p.console_collapse);
    ImGui::SetItemTooltip("Las lineas iguales (mismo texto y nivel) en una fila, con cuantas son");
    ImGui::SameLine();
    changed |= ImGui::Checkbox("Hora", &p.console_time);
    if (changed) prefs::save();
    ImGui::SameLine();
    theme::searchBox("filter", console_filter_, "Buscar...");

    console::Filter filter;
    filter.show[0] = p.console_info;
    filter.show[1] = p.console_warnings;
    filter.show[2] = p.console_errors;
    filter.search = console_filter_;
    filter.collapse = p.console_collapse;
    model.setFilter(filter);

    if (!u.console_status.empty()) {
        theme::smallText(theme::kTextDim, "%s", u.console_status.c_str());
    }
    ImGui::Separator();

    ImGui::BeginChild("log", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
    const std::vector<console::Row>& rows = model.rows();
    const auto& lines = model.lines();  // std::deque<console::Line>
    const float line_height = ImGui::GetTextLineHeight();
    const float time_width = p.console_time ? ImGui::CalcTextSize("00:00:00").x + 10.0f : 0.0f;
    const float visible_right = ImGui::GetWindowPos().x + ImGui::GetWindowWidth() - ImGui::GetStyle().ScrollbarSize - 4.0f;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    std::string open_menu_text;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, 1.0f));
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(rows.size()), line_height + 1.0f);
    while (clipper.Step()) {
        for (int r = clipper.DisplayStart; r < clipper.DisplayEnd; ++r) {
            const console::Row& row = rows[static_cast<std::size_t>(r)];
            const console::Line& line = lines[row.last];
            const int level = static_cast<int>(line.level);
            const ImVec2 at = ImGui::GetCursorScreenPos();
            const float text_width = ImGui::CalcTextSize(line.text.c_str()).x;
            const float width = std::max(ImGui::GetContentRegionAvail().x, 12.0f + time_width + text_width + 40.0f);
            ImGui::PushID(r);
            const bool selected = u.console_selected == line.seq;
            if (ImGui::Selectable("##fila", selected, ImGuiSelectableFlags_AllowDoubleClick, ImVec2(width, line_height))) {
                u.console_selected = line.seq;
                if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) goToLogReferences(line.text);
            }
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
                u.console_selected = line.seq;
                open_menu_text = line.text;
            }
            ImGui::PopID();
            // Avisos y errores: fondo tenue y una marca a la izquierda (como antes).
            const ImVec2 max(at.x + width, at.y + line_height);
            if (level > 0) {
                draw->AddRectFilled(at, ImVec2(std::max(max.x, visible_right), max.y), theme::withAlpha(levelColor(level), 18));
                draw->AddRectFilled(at, ImVec2(at.x + 3.0f, max.y), levelColor(level));
            }
            float x = at.x + 8.0f;
            if (p.console_time) {
                const std::string time = console::formatTime(line.time_ms);
                draw->AddText(ImVec2(x, at.y), theme::kTextFaint, time.c_str());
                x += time_width;
            }
            const ImU32 color = level == 2 ? theme::kRedText : (level == 1 ? theme::kYellow : theme::kLabel);
            draw->AddText(ImVec2(x, at.y), color, line.text.c_str());
            // Agrupadas: cuantas, en el borde derecho de lo que se ve.
            if (row.count > 1) {
                char count[24];
                std::snprintf(count, sizeof(count), "%u", row.count);
                const ImVec2 size = ImGui::CalcTextSize(count);
                const float right = std::min(visible_right, ImGui::GetWindowPos().x + ImGui::GetWindowWidth() - 6.0f);
                const ImVec2 pill_min(right - size.x - 12.0f, at.y);
                draw->AddRectFilled(pill_min, ImVec2(right, at.y + line_height), theme::kBg4, line_height * 0.5f);
                draw->AddText(ImVec2(pill_min.x + 6.0f, at.y), theme::kText, count);
            }
        }
    }
    ImGui::PopStyleVar();
    if (!open_menu_text.empty()) {
        ImGui::OpenPopup("##linea");
        u.console_status.clear();
    }
    if (ImGui::BeginPopup("##linea")) {
        // La linea elegida (puede haber salido del modelo mientras el menu esta abierto).
        const console::Line* chosen = nullptr;
        for (const console::Line& l : lines) {
            if (l.seq == u.console_selected) chosen = &l;
        }
        if (chosen == nullptr) {
            ImGui::TextDisabled("La linea ya no esta");
        } else {
            const console::References refs = console::findReferences(chosen->text);
            if (ImGui::MenuItem("Ir al objeto", "Doble clic", false, !refs.empty())) goToLogReferences(chosen->text);
            if (ImGui::MenuItem("Copiar la linea", shortcuts::label(shortcuts::Action::Copy).c_str())) {
                ImGui::SetClipboardText(chosen->text.c_str());
            }
        }
        if (ImGui::MenuItem("Copiar lo que se ve")) {
            std::string all;
            for (const console::Row& row : rows) {
                const console::Line& l = lines[row.last];
                if (p.console_time) all += console::formatTime(l.time_ms) + " ";
                all += l.text;
                if (row.count > 1) all += "  (x" + std::to_string(row.count) + ")";
                all += '\n';
            }
            ImGui::SetClipboardText(all.c_str());
        }
        ImGui::EndPopup();
    }
    // Copiar la linea elegida con el atajo de copiar (con la Consola enfocada).
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::GetIO().WantTextInput &&
        shortcuts::pressed(shortcuts::Action::Copy)) {
        for (const console::Line& l : lines) {
            if (l.seq == u.console_selected) ImGui::SetClipboardText(l.text.c_str());
        }
    }
    if (console_autoscroll_ && ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 4.0f) {
        ImGui::SetScrollHereY(1.0f);
    }
    ImGui::EndChild();
}

// Ir al objeto que nombra una linea: los UUID, los nombres entre comillas o
// parentesis (los errores de C++ dicen "Clase (Entidad)") y los objetos que
// llevan el script o el grafo nombrado. Sin objetos, abre el script.
bool EditorApp::goToLogReferences(const std::string& text) {
    EditorUxState& u = ux();
    const console::References refs = console::findReferences(text);
    if (refs.empty()) {
        u.console_status = "Esta linea no nombra ningun objeto ni script.";
        return false;
    }
    std::vector<Uuid> found;
    const auto add = [&](const ecs::Entity& e) {
        if (!e.valid() || isStageHelper(e.uuid())) return;
        if (findUuid(found, e.uuid()) == found.end()) found.push_back(e.uuid());
    };
    for (const std::string& text_uuid : refs.uuids) add(world_.find(Uuid::parse(text_uuid)));
    if (!refs.names.empty()) {
        world_.forEachDepthFirst([&](ecs::Entity e) {
            const ecs::EntityInfo* info = e.tryGet<ecs::EntityInfo>();
            if (info != nullptr && info->transient) return;
            for (const std::string& name : refs.names) {
                if (e.name() == name) add(e);
            }
        });
    }
    if (!refs.files.empty()) {
        const auto matches = [&](const std::string& script) {
            for (const std::string& file : refs.files) {
                if (sameScript(script, file) || sameScript(withoutExtension(script), withoutExtension(file))) return true;
            }
            return false;
        };
        for (const entt::entity h : world_.registry().view<scripting::CppScript>()) {
            if (matches(world_.registry().get<scripting::CppScript>(h).script)) add(world_.wrap(h));
        }
        for (const entt::entity h : world_.registry().view<vscript::VisualScript>()) {
            if (matches(world_.registry().get<vscript::VisualScript>(h).graph)) add(world_.wrap(h));
        }
    }
    if (!found.empty()) {
        selection_ = found;
        active_ = found.front();
        inspected_material_ = {};
        inspected_render_texture_ = {};
        revealInHierarchy(active_);
        focusSelection();
        u.console_status = found.size() == 1 ? "" : std::to_string(found.size()) + " objetos con ese nombre o script.";
        return true;
    }
    // Sin objetos: el script en el editor de codigo, si esta en Assets (en la
    // linea que dice el mensaje, "Jugador.cpp:12", si es la de ese archivo).
    for (const std::string& file : refs.files) {
        std::error_code error;
        const std::filesystem::path path = project_.assetsFolder() / dialogs::fromUtf8(file);
        if (!std::filesystem::is_regular_file(path, error)) continue;
        const std::string ext = normalizedPath(dialogs::utf8(path.extension()));
        if (ext == ".cpp" || ext == ".cc" || ext == ".cxx" || ext == ".h" || ext == ".hpp") {
            openScript(path);
            if (refs.line > 0 && file == refs.line_file) {
                if (ScriptTab* tab = scriptTabFor(path)) tab->goto_line = refs.line;
            }
            u.console_status.clear();
            return true;
        }
    }
    u.console_status = "No hay ningun objeto con ese nombre en la escena.";
    return false;
}

}  // namespace cramion::editor
