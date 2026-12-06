#ifndef CRAMION_EDITOR_EDITOR_UX_STATE_H
#define CRAMION_EDITOR_EDITOR_UX_STATE_H

// Estado de la tanda de UX del editor (ROADMAP 3.4), comun a
// EditorSceneTools.cpp (recuadro, ajustes, bajar al suelo y filtro de la
// Jerarquia), EditorConsole.cpp (la Consola) y EditorPreferencesWindow.cpp
// (Preferencias, disposiciones y escala de la interfaz). Lo crea
// EditorApp::ux() la primera vez.

#include "ConsoleModel.h"
#include "EditorShortcuts.h"
#include "HierarchyFilter.h"

#include <CramionFX/core/Math.h>

#include <imgui.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace cramion::editor {

struct EditorUxState {
    // --- Vista de Escena ---
    // Recuadro: clic empezado en un sitio libre (pending) y ya arrastrando
    // (active), desde box_start.
    bool box_pending = false;
    bool box_active = false;
    ImVec2 box_start{};
    // Ajuste a vertice (mantener V): el vertice de la seleccion que se lleva
    // (en el mundo), arrastrando, si se movio y a que vertice va.
    bool vertex_has_source = false;
    core::Vec3 vertex_source{};
    bool vertex_dragging = false;
    bool vertex_moved = false;
    bool vertex_target_found = false;
    core::Vec3 vertex_target{};
    // El clic lo empezo una herramienta: al soltar no se selecciona lo de debajo.
    bool swallow_click = false;
    // Ajuste a superficie: el punto tocado el ultimo frame (para dibujarlo).
    bool surface_hit = false;
    core::Vec3 surface_point{};
    core::Vec3 surface_normal{};
    // Frame de ImGui en que se miraron las herramientas por ultima vez: si la
    // Escena no se dibujo algun frame (pestana oculta a mitad de un arrastre),
    // lo que iba a medias se cierra sin elegir nada; el ajuste a vertice que
    // ya movio algo deja su paso de deshacer (stale_commit).
    int tools_frame = -1;
    bool stale_commit = false;

    // --- Consola ---
    console::Model console{5000, 1000};
    std::uint64_t console_clears = 0;  // EditorLog::clears() ya visto
    std::uint64_t console_selected = ~0ull;  // seq de la linea elegida (~0: ninguna)
    std::string console_status;              // "Ir al objeto": lo que no encontro

    // --- Jerarquia ---
    hierarchy::Filter hierarchy_filter;

    // --- Preferencias ---
    bool show_preferences = false;
    bool loaded = false;  // preferencias y atajos leidos del disco
    std::optional<shortcuts::Action> capturing;  // esperando la combinacion nueva
    std::vector<std::string> shortcut_errors;     // del archivo de atajos
    std::string layout_name;
    std::string layout_status;
    std::string pending_layout;  // disposicion que se carga entre frames
    bool pending_layout_set = false;
    bool style_captured = false;
    ImGuiStyle base_style;  // el de ImGuiLayer (tema y DPI), sin la escala del usuario
    float applied_scale = 1.0f;
};

}  // namespace cramion::editor

#endif  // CRAMION_EDITOR_EDITOR_UX_STATE_H
