// Editar > Preferencias (ROADMAP 3.4): escala de la interfaz, disposiciones
// con nombre, la seleccion por recuadro y los ajustes de la vista de Escena,
// la Consola y los atajos configurables. Todo es de este PC (no del
// proyecto): %LOCALAPPDATA%/Cramion/Settings (EditorPreferences.ini,
// EditorShortcuts.ini y Layouts/<nombre>.ini).
//
// La escala y las disposiciones se aplican entre frames
// (applyInterfaceRequests, desde applyWindowRequests): ImGui no deja cambiar
// el .ini ni el estilo a mitad de un frame.

#include "EditorApp.h"

#include "Dialogs.h"
#include "EditorPreferences.h"
#include "EditorShortcuts.h"
#include "EditorUxState.h"
#include "LoadingScreen.h"
#include "SystemUtil.h"
#include "Theme.h"

#include <imgui.h>
#include <imgui_internal.h>  // MarkIniSettingsDirty
#include <imgui_stdlib.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>

namespace cramion::editor {

namespace {

std::string readText(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return {};
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

bool writeText(const std::filesystem::path& file, const std::string& text) {
    std::error_code error;
    std::filesystem::create_directories(file.parent_path(), error);
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out << text;
    return static_cast<bool>(out);
}

}  // namespace

// -----------------------------------------------------------------------------
// Disco: preferencias, disposiciones y atajos
// -----------------------------------------------------------------------------

namespace prefs {

std::filesystem::path preferencesFile() {
    return localDataFolder("Settings") / "EditorPreferences.ini";
}

// Las de cada modo, aparte: con pestanas y sin ellas no se entienden.
std::filesystem::path layoutsFolder() {
    std::filesystem::path folder = localDataFolder("Settings") / "Layouts";
    if (theme::docking()) folder /= uiModeName(theme::mode());
    std::error_code error;
    std::filesystem::create_directories(folder, error);
    return folder;
}

Preferences& current() {
    static Preferences preferences = parse(readText(preferencesFile()));
    return preferences;
}

bool save() {
    if (writeText(preferencesFile(), format(current()))) return true;
    std::cout << "[Editor] AVISO: no se pudieron guardar las preferencias en " << dialogs::utf8(preferencesFile()) << "\n";
    return false;
}

std::vector<std::string> listLayouts() {
    std::vector<std::string> names;
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator(layoutsFolder(), error)) {
        if (!entry.is_regular_file(error) || entry.path().extension() != ".ini") continue;
        names.push_back(dialogs::utf8(entry.path().stem()));
    }
    std::sort(names.begin(), names.end());
    return names;
}

bool saveLayout(std::string_view name, std::string_view imgui_ini) {
    const std::string clean = sanitizeLayoutName(name);
    if (clean.empty()) return false;
    return writeText(layoutsFolder() / dialogs::fromUtf8(clean + ".ini"), std::string(imgui_ini));
}

std::string readLayout(std::string_view name) {
    const std::string clean = sanitizeLayoutName(name);
    if (clean.empty()) return {};
    return readText(layoutsFolder() / dialogs::fromUtf8(clean + ".ini"));
}

bool deleteLayout(std::string_view name) {
    const std::string clean = sanitizeLayoutName(name);
    if (clean.empty()) return false;
    std::error_code error;
    return std::filesystem::remove(layoutsFolder() / dialogs::fromUtf8(clean + ".ini"), error);
}

}  // namespace prefs

namespace shortcuts {

std::filesystem::path file() {
    return localDataFolder("Settings") / "EditorShortcuts.ini";
}

void loadFile(std::vector<std::string>* errors) {
    Map& map = current();
    map.resetAll();
    std::error_code error;
    if (!std::filesystem::exists(file(), error)) return;
    std::vector<std::string> found;
    map.load(readText(file()), &found);
    for (const std::string& line : found) {
        std::cout << "[Editor] AVISO EditorShortcuts.ini, " << line << " (se queda el de siempre)\n";
    }
    if (errors != nullptr) *errors = std::move(found);
}

bool saveFile() {
    return writeText(file(), current().save());
}

}  // namespace shortcuts

namespace {

// Las ventanas del editor que guarda una disposicion (abierta o cerrada).
struct LayoutWindow {
    const char* name;
    bool EditorApp::*flag;
};

}  // namespace

// -----------------------------------------------------------------------------
// Entre frames: escala de la interfaz y la disposicion pedida
// -----------------------------------------------------------------------------

void EditorApp::applyInterfaceRequests() {
    EditorUxState& u = ux();
    if (!u.loaded) {
        u.loaded = true;
        prefs::current();  // se leen las preferencias la primera vez
        shortcuts::loadFile(&u.shortcut_errors);
    }
    // Lo que se pulso para grabar un atajo ya no hace nada en este frame.
    shortcuts::setSuspended(u.capturing.has_value());
    if (ImGui::GetCurrentContext() == nullptr) return;

    // Escala: sobre el estilo de ImGuiLayer (tema y DPI), guardado la primera vez.
    if (!u.style_captured) {
        u.base_style = ImGui::GetStyle();
        u.style_captured = true;
        u.applied_scale = 1.0f;
    }
    const float scale = std::clamp(prefs::current().ui_scale, 0.5f, 3.0f);
    if (std::abs(scale - u.applied_scale) > 1e-3f) {
        const ImGuiStyle& now = ImGui::GetStyle();
        ImGuiStyle style = u.base_style;
        if (std::abs(scale - 1.0f) > 1e-3f) style.ScaleAllSizes(scale);
        style.FontScaleMain = u.base_style.FontScaleMain * scale;
        style.FontScaleDpi = now.FontScaleDpi;
        style.FontSizeBase = now.FontSizeBase;
        style._NextFrameFontSizeBase = now._NextFrameFontSizeBase;
        ImGui::GetStyle() = style;
        u.applied_scale = scale;
    }

    // Disposicion pedida: el .ini (ventanas y acoplado) y que ventanas se ven.
    if (u.pending_layout_set) {
        u.pending_layout_set = false;
        const std::string text = std::move(u.pending_layout);
        u.pending_layout.clear();
        if (!text.empty()) {
            ImGui::LoadIniSettingsFromMemory(text.data(), text.size());
            ImGui::MarkIniSettingsDirty();
            area_front_.clear();
            static const LayoutWindow kWindows[] = {
                {"Jerarquia", &EditorApp::show_hierarchy_},   {"Inspector", &EditorApp::show_inspector_},
                {"Proyecto", &EditorApp::show_project_},      {"Estadisticas", &EditorApp::show_statistics_},
                {"Consola", &EditorApp::show_console_},       {"ConfiguracionGrafica", &EditorApp::show_render_settings_},
                {"Fisica", &EditorApp::show_physics_},        {"Juego", &EditorApp::show_game_},
                {"Cinematica", &EditorApp::show_cinematic_},  {"Animacion", &EditorApp::show_animation_},
                {"Ambiente", &EditorApp::show_environment_window_},
            };
            for (const auto& [name, open] : prefs::layoutWindows(text)) {
                for (const LayoutWindow& w : kWindows) {
                    if (name == w.name) this->*(w.flag) = open;
                }
            }
        }
    }
}

// -----------------------------------------------------------------------------
// Disposiciones con nombre (Ventana > Disposiciones y Preferencias)
// -----------------------------------------------------------------------------

void EditorApp::drawLayoutsMenu() {
    if (!ImGui::BeginMenu("Disposiciones")) return;
    drawLayoutsItems();
    ImGui::EndMenu();
}

// Las guardadas en este modo de la interfaz, y guardar la de ahora.
void EditorApp::drawLayoutsItems() {
    EditorUxState& u = ux();
    const auto save_current = [&] {
        const std::string name = prefs::sanitizeLayoutName(u.layout_name);
        if (name.empty()) {
            u.layout_status = "Escribe un nombre para la disposicion.";
            return;
        }
        static const std::pair<const char*, bool EditorApp::*> kWindows[] = {
            {"Jerarquia", &EditorApp::show_hierarchy_},   {"Inspector", &EditorApp::show_inspector_},
            {"Proyecto", &EditorApp::show_project_},      {"Estadisticas", &EditorApp::show_statistics_},
            {"Consola", &EditorApp::show_console_},       {"ConfiguracionGrafica", &EditorApp::show_render_settings_},
            {"Fisica", &EditorApp::show_physics_},        {"Juego", &EditorApp::show_game_},
            {"Cinematica", &EditorApp::show_cinematic_},  {"Animacion", &EditorApp::show_animation_},
            {"Ambiente", &EditorApp::show_environment_window_},
        };
        std::vector<std::pair<std::string, bool>> windows;
        for (const auto& [window, flag] : kWindows) windows.emplace_back(window, this->*flag);
        std::size_t size = 0;
        const char* ini = ImGui::SaveIniSettingsToMemory(&size);
        if (prefs::saveLayout(name, prefs::layoutFile(std::string_view(ini, size), windows))) {
            u.layout_status = "Guardada \"" + name + "\".";
            u.layout_name.clear();
        } else {
            u.layout_status = "No se pudo guardar \"" + name + "\".";
        }
    };
    const std::vector<std::string> names = prefs::listLayouts();
    if (names.empty()) ImGui::TextDisabled("Ninguna guardada");
    for (const std::string& name : names) {
        ImGui::PushID(name.c_str());
        if (ImGui::MenuItem(name.c_str())) {
            u.pending_layout = prefs::readLayout(name);
            u.pending_layout_set = true;
        }
        if (ImGui::BeginPopupContextItem("##disposicion")) {
            if (ImGui::MenuItem("Sustituir por la actual")) {
                u.layout_name = name;
                save_current();
            }
            if (ImGui::MenuItem("Borrar")) prefs::deleteLayout(name);
            ImGui::EndPopup();
        }
        ImGui::PopID();
    }
    ImGui::Separator();
    ImGui::SetNextItemWidth(170.0f);
    const bool enter = ImGui::InputTextWithHint("##nombre_disposicion", "Nombre...", &u.layout_name,
                                                ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    if (ImGui::Button("Guardar la actual") || enter) save_current();
    if (!u.layout_status.empty()) ImGui::TextDisabled("%s", u.layout_status.c_str());
    ImGui::TextDisabled("Clic derecho en una: sustituirla o borrarla.");
}

// -----------------------------------------------------------------------------
// Ventana de Preferencias
// -----------------------------------------------------------------------------

void EditorApp::drawPreferencesWindow() {
    EditorUxState& u = ux();
    if (!u.show_preferences) {
        u.capturing.reset();
        return;
    }
    prefs::Preferences& p = prefs::current();
    ImGui::SetNextWindowSize(ImVec2(620.0f, 560.0f), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Preferencias del editor###cramion_preferencias", &u.show_preferences)) {
        ImGui::End();
        return;
    }
    bool changed = false;
    if (ImGui::BeginTabBar("##preferencias")) {
        if (ImGui::BeginTabItem("Interfaz")) {
            theme::sectionHeader("Modo de la interfaz");
            drawUiModeCards();  // Blender, Unreal o Unity (EditorUiModes.cpp)

            theme::sectionHeader("Escala de la interfaz");
            // Se aplica al soltar (cambiar la escala mientras se arrastra mueve el
            // propio control): mientras tanto el control lleva su propio valor.
            static float shown_scale = 1.0f;
            static bool scale_active = false;
            if (!scale_active) shown_scale = p.ui_scale;
            ImGui::SetNextItemWidth(220.0f);
            ImGui::SliderFloat("##escala", &shown_scale, 0.5f, 3.0f, "%.2f");
            scale_active = ImGui::IsItemActive();
            if (ImGui::IsItemDeactivatedAfterEdit()) {
                p.ui_scale = std::clamp(std::round(shown_scale * 20.0f) / 20.0f, 0.5f, 3.0f);
                changed = true;
            }
            for (const float preset : {0.75f, 1.0f, 1.25f, 1.5f, 2.0f}) {
                ImGui::SameLine();
                char label[16];
                std::snprintf(label, sizeof(label), "%d%%", static_cast<int>(std::lround(preset * 100.0f)));
                if (ImGui::SmallButton(label)) {
                    p.ui_scale = preset;
                    changed = true;
                }
            }
            theme::smallText(theme::kTextDim, "Letras y espacios, sobre la escala del monitor (100%% = como siempre).");

            theme::sectionHeader("Disposiciones");
            ImGui::TextDisabled("Donde esta cada ventana. Tambien en Ventana > Disposiciones.");
            const std::vector<std::string> names = prefs::listLayouts();
            if (names.empty()) ImGui::TextDisabled("Ninguna guardada.");
            for (const std::string& name : names) {
                ImGui::PushID(name.c_str());
                ImGui::BulletText("%s", name.c_str());
                ImGui::SameLine();
                if (ImGui::SmallButton("Cargar")) {
                    u.pending_layout = prefs::readLayout(name);
                    u.pending_layout_set = true;
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("Borrar")) prefs::deleteLayout(name);
                ImGui::PopID();
            }
            if (ImGui::Button("Abrir la carpeta de disposiciones")) sys::revealInFileManager(prefs::layoutsFolder());
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Vista de Escena")) {
            theme::sectionHeader("Seleccion por recuadro");
            changed |= ImGui::Checkbox("Seleccionar con un recuadro", &p.box_select);
            ImGui::TextWrapped("Arrastra con el boton izquierdo desde un sitio libre. Mayus suma a la seleccion y Ctrl alterna.");
            const char* modes[] = {"Lo que toca el recuadro", "Lo que queda entero dentro",
                                   "Segun la direccion (a la izquierda toca, a la derecha entero)"};
            ImGui::SetNextItemWidth(360.0f);
            changed |= ImGui::Combo("Elige", &p.box_mode, modes, IM_ARRAYSIZE(modes));
            changed |= ImGui::Checkbox("La raiz de cada objeto (como el primer clic)", &p.box_roots);
            ImGui::SetItemTooltip("Apagado: la pieza que se ve (el hijo con la malla)");

            theme::sectionHeader("Ajustes al mover");
            ImGui::BulletText("Ajuste a vertice: manten %s, pon el raton en un vertice de la seleccion y arrastra hasta el de otro objeto.",
                              shortcuts::label(shortcuts::Action::VertexSnap).c_str());
            ImGui::SetNextItemWidth(220.0f);
            ImGui::SliderFloat("Radio del ajuste a vertice (px)", &p.vertex_snap_radius, 4.0f, 200.0f, "%.0f");
            changed |= ImGui::IsItemDeactivatedAfterEdit();  // se guarda al soltar, no en cada frame
            ImGui::BulletText("Ajuste a superficie: manten %s mientras arrastras el gizmo de mover.",
                              shortcuts::label(shortcuts::Action::SurfaceSnap).c_str());
            ImGui::BulletText("Bajar al suelo: %s (o Editar > Bajar al suelo).",
                              shortcuts::label(shortcuts::Action::DropToGround).c_str());
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Consola")) {
            changed |= ImGui::Checkbox("Hora de cada linea", &p.console_time);
            changed |= ImGui::Checkbox("Info", &p.console_info);
            changed |= ImGui::Checkbox("Avisos", &p.console_warnings);
            changed |= ImGui::Checkbox("Errores", &p.console_errors);
            changed |= ImGui::Checkbox("Agrupar las lineas repetidas", &p.console_collapse);
            theme::smallText(theme::kTextDim, "Doble clic en una linea: el objeto o el script que nombra.");
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Atajos")) {
            shortcuts::Map& map = shortcuts::current();
            bool shortcuts_changed = false;
            ImGui::TextWrapped("Clic en un atajo y pulsa la combinacion nueva (Esc cancela). Clic derecho: sin atajo, "
                               "solo modificadores (para mantener) o el de siempre.");
            for (const auto& [a, b] : map.conflicts()) {
                theme::smallText(theme::kRedText, "Mismo atajo: \"%s\" y \"%s\"", shortcuts::info(a).label, shortcuts::info(b).label);
            }
            if (!u.shortcut_errors.empty()) {
                for (const std::string& error : u.shortcut_errors) theme::smallText(theme::kYellow, "EditorShortcuts.ini, %s", error.c_str());
            }
            // Grabando: la primera tecla (que no sea un modificador) con los modificadores.
            // La tecla que la cierra no vuelve a abrirla: Espacio e Intro tambien
            // pulsan el boton con el foco del teclado (el del atajo que se graba).
            bool capture_ended = false;
            if (u.capturing) {
                shortcuts::setSuspended(true);
                if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
                    u.capturing.reset();
                    capture_ended = true;
                } else if (const std::optional<shortcuts::Chord> chord = shortcuts::capture()) {
                    map.set(*u.capturing, *chord);
                    u.capturing.reset();
                    capture_ended = true;
                    shortcuts_changed = true;
                }
            }
            if (ImGui::BeginTable("##atajos", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_ScrollY,
                                  ImVec2(0.0f, -ImGui::GetFrameHeightWithSpacing()))) {
                ImGui::TableSetupColumn("Accion", ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn("Atajo", ImGuiTableColumnFlags_WidthFixed, 170.0f);
                ImGui::TableSetupColumn("##restablecer", ImGuiTableColumnFlags_WidthFixed, 80.0f);
                ImGui::TableSetupScrollFreeze(0, 1);
                ImGui::TableHeadersRow();
                const char* group = "";
                for (const shortcuts::ActionInfo& info : shortcuts::actions()) {
                    if (std::string_view(group) != info.group) {
                        group = info.group;
                        ImGui::TableNextRow();
                        ImGui::TableNextColumn();
                        theme::smallText(theme::kTextDim, "%s", group);
                    }
                    ImGui::PushID(static_cast<int>(info.action));
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextUnformatted(info.label);
                    ImGui::TableNextColumn();
                    const bool capturing = u.capturing && *u.capturing == info.action;
                    const std::string text = capturing ? std::string("Pulsa...") : shortcuts::formatChord(map.chord(info.action));
                    if (capturing) ImGui::PushStyleColor(ImGuiCol_Button, theme::kAccent);
                    if (ImGui::Button(text.c_str(), ImVec2(-1.0f, 0.0f)) && !capture_ended) u.capturing = info.action;
                    if (capturing) ImGui::PopStyleColor();
                    if (ImGui::BeginPopupContextItem("##opciones")) {
                        if (ImGui::MenuItem("Sin atajo")) {
                            map.set(info.action, shortcuts::Chord{});
                            shortcuts_changed = true;
                        }
                        if (info.hold && ImGui::BeginMenu("Solo modificadores")) {
                            for (const char* mods : {"Ctrl", "Mayús", "Alt", "Ctrl+Mayús", "Ctrl+Alt", "Mayús+Alt"}) {
                                if (ImGui::MenuItem(mods)) {
                                    map.set(info.action, shortcuts::parseChord(mods).value_or(shortcuts::Chord{}));
                                    shortcuts_changed = true;
                                }
                            }
                            ImGui::EndMenu();
                        }
                        if (ImGui::MenuItem("El de siempre", info.chord)) {
                            map.reset(info.action);
                            shortcuts_changed = true;
                        }
                        ImGui::EndPopup();
                    }
                    ImGui::TableNextColumn();
                    if (!map.isDefault(info.action) && ImGui::SmallButton("Restablecer")) {
                        map.reset(info.action);
                        shortcuts_changed = true;
                    }
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
            if (ImGui::Button("Restablecer todos")) {
                map.resetAll();
                shortcuts_changed = true;
            }
            ImGui::SameLine();
            if (ImGui::Button("Abrir el archivo de atajos")) {
                std::error_code error;
                if (!std::filesystem::exists(shortcuts::file(), error)) shortcuts::saveFile();
                sys::revealInFileManager(shortcuts::file());
            }
            ImGui::SameLine();
            if (ImGui::Button("Volver a leer el archivo")) shortcuts::loadFile(&u.shortcut_errors);
            if (shortcuts_changed) {
                u.shortcut_errors.clear();
                if (!shortcuts::saveFile()) std::cout << "[Editor] AVISO: no se pudieron guardar los atajos\n";
            }
            ImGui::EndTabItem();
        } else {
            u.capturing.reset();
        }
        ImGui::EndTabBar();
    }
    if (changed) prefs::save();
    ImGui::End();
}

}  // namespace cramion::editor
