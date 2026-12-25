#ifndef CRAMION_EDITOR_EDITOR_PREFERENCES_H
#define CRAMION_EDITOR_EDITOR_PREFERENCES_H

// Preferencias del editor de este PC (ROADMAP 3.4, parte de F2-12): escala
// de la interfaz, la seleccion por recuadro y los ajustes de la vista de
// Escena, la Consola y las disposiciones con nombre. Editar > Preferencias.
//
//   %LOCALAPPDATA%/Cramion/Settings/EditorPreferences.ini   clave=valor
//   %LOCALAPPDATA%/Cramion/Settings/Layouts/<nombre>.ini    disposiciones
//                                        (Layouts/Unreal y Layouts/Unity, las de esos modos)
//   %LOCALAPPDATA%/Cramion/Settings/EditorShortcuts.ini     atajos (EditorShortcuts.h)
//
// Una disposicion es la parte del CramionEditor.ini de ImGui que dice donde
// esta cada ventana: las secciones [Window] y [Docking] (sin las preferencias
// del editor que tambien van en ese archivo). Se aplica entre frames con
// ImGui::LoadIniSettingsFromMemory.
//
// Leer y escribir el texto y filtrar el .ini no usan ImGui ni el disco (se
// prueban en consola); las rutas y el disco van en EditorPreferencesWindow.cpp.

#include "UiMode.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace cramion::editor::prefs {

struct Preferences {
    // Escala de la interfaz sobre la del monitor (0,5 a 3; 1 = como siempre).
    float ui_scale = 1.0f;
    // Como se ven y se mueven las ventanas (UiMode.h). Se lee al arrancar.
    UiMode ui_mode = UiMode::Blender;
    // Seleccion por recuadro: select::BoxMode (0 tocar, 1 entera dentro,
    // 2 segun la direccion) y si elige la raiz de lo tocado (como el clic) o
    // la pieza.
    int box_mode = 0;
    bool box_roots = true;
    // Ajuste a vertice: radio en pixeles alrededor del raton.
    float vertex_snap_radius = 24.0f;
    // Consola: hora, niveles que se ven y agrupar repetidos.
    bool console_time = true;
    bool console_info = true;
    bool console_warnings = true;
    bool console_errors = true;
    bool console_collapse = false;
    // Arrastrar con el boton izquierdo desde un sitio libre de la Escena
    // dibuja el recuadro (apagado: arrastrar no hace nada, como antes).
    bool box_select = true;

    friend bool operator==(const Preferences&, const Preferences&) = default;
};

// clave=valor por linea; lo desconocido o mal escrito se ignora (se queda el
// valor por defecto) y los numeros se recortan a su rango.
Preferences parse(std::string_view text);
std::string format(const Preferences& prefs);

// --- Disposiciones (texto) ---
// Las secciones [Window][...] y [Docking][...] de un .ini de ImGui.
std::string layoutSections(std::string_view imgui_ini);
// Nombre valido para el archivo: sin / \ : * ? " < > | ni de control,
// recortado (como mucho 64 bytes). Vacio si no queda nada.
std::string sanitizeLayoutName(std::string_view name);
// El archivo de una disposicion: que ventanas del editor estaban abiertas
// (seccion [CramionLayout][Ventanas], nombre=0/1, que ImGui no lee) y las
// secciones [Window] y [Docking] del .ini de ImGui.
std::string layoutFile(std::string_view imgui_ini, const std::vector<std::pair<std::string, bool>>& windows);
// Las ventanas de un archivo de disposicion (en su orden; vacio si no tiene).
std::vector<std::pair<std::string, bool>> layoutWindows(std::string_view layout);
// El .ini con el que abre otro modo de la interfaz: las ventanas, el acoplado
// y los paneles abiertos (secciones [Window], [Docking] y [CramionVentanas])
// de `target`, el suyo de la ultima vez (puede estar vacio), y todo lo demas
// de `current`, el del modo de ahora.
std::string iniForMode(std::string_view current, std::string_view target);

// --- Disco (EditorPreferencesWindow.cpp) ---
std::filesystem::path preferencesFile();
std::filesystem::path layoutsFolder();
Preferences& current();  // las de este PC (se leen la primera vez)
bool save();             // escribe current(); false si no se pudo (y lo dice)
// Disposiciones guardadas, por nombre (sin .ini), en orden.
std::vector<std::string> listLayouts();
bool saveLayout(std::string_view name, std::string_view imgui_ini);
std::string readLayout(std::string_view name);  // vacio si no existe
bool deleteLayout(std::string_view name);

}  // namespace cramion::editor::prefs

#endif  // CRAMION_EDITOR_EDITOR_PREFERENCES_H
