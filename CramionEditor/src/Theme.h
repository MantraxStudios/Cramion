#ifndef CRAMION_EDITOR_THEME_H
#define CRAMION_EDITOR_THEME_H

// Tema del editor de Cramion: gris carbon (negro no tan oscuro), texto
// blanco y un acento rojo para lo seleccionado; areas separadas por huecos
// oscuros como en Blender.
//
// Reglas de color (usarlas igual en todas las ventanas):
//  - Rojo   (kAccent): lo principal y lo elegido. Seleccion, pestana con foco,
//                      boton principal, deslizadores, casillas, barras de
//                      progreso, arrastre de separadores.
//  - Rojo vivo (kRed): errores y lo destructivo (mas claro y anaranjado que
//                      el acento para no confundirlos) (kRedText para texto legible).
//  - Naranja (kYellow): atencion y estado. Avisos, modo Play/Pausa, cambios
//                      sin guardar, overrides de prefab, insignias (nuevo,
//                      actualizacion), foco de teclado y destino al soltar.
//  - Blanco/grises:    contenido (kText) y lo secundario (kTextDim/kTextFaint).
//  - Fondos:           kGap (huecos entre areas) < kBg0 (barra superior,
//                      pestanas) < kBg1 (paneles) < kBg2 (tarjetas, cabeceras)
//                      < kBg3 (campos y botones) < kBg4 (hover).
//  - Ejes X/Y/Z:       rojo/verde/azul (convencion de la industria).
//  - Prefabs:          azul claro (convencion de Unity); kOk solo para "correcto".
// Lo que no significa nada va en grises: el acento solo donde dice algo.
//
// Esos son los colores del modo Blender (el de siempre). En los modos Unreal
// y Unity (UiMode.h) los nombres dicen lo mismo con los colores de cada uno:
// el acento es su azul, los fondos sus grises. setMode() los cambia una vez,
// al arrancar, antes de crear la interfaz: por eso no son constantes (en una
// tabla fija de otro archivo, usar una referencia o leerlos al dibujar).
//
// Este archivo es solo cabecera (lo usa tambien el player con ImGuiLayer);
// los widgets compartidos del editor estan en EditorTheme.cpp.

#include "UiMode.h"

#include <imgui.h>

#include <cstddef>
#include <iterator>
#include <string>

namespace cramion::editor::theme {

// --- Paleta ---------------------------------------------------------------
inline ImU32 kGap = IM_COL32(24, 24, 27, 255);         // #18181b huecos entre areas
inline ImU32 kAreaHeader = IM_COL32(44, 44, 49, 255);  // #2c2c31 cabecera de cada area (tipo de editor y menus)
inline ImU32 kBg0 = IM_COL32(32, 32, 36, 255);         // #202024 barra superior, pestanas
inline ImU32 kBg1 = IM_COL32(40, 40, 45, 255);         // #28282d fondo de las areas
inline ImU32 kBg2 = IM_COL32(52, 52, 58, 255);         // #34343a paneles (tarjetas)
inline ImU32 kBg3 = IM_COL32(66, 66, 73, 255);         // #424249 campos y botones
inline ImU32 kBg4 = IM_COL32(82, 82, 90, 255);         // #52525a hover
inline ImU32 kBg5 = IM_COL32(98, 98, 107, 255);        // #62626b pulsado
inline ImU32 kBorder = IM_COL32(28, 28, 32, 255);      // #1c1c20 contorno de los widgets
inline ImU32 kBorderStrong = IM_COL32(18, 18, 21, 255);
inline ImU32 kText = IM_COL32(242, 242, 244, 255);     // #f2f2f4 blanco
inline ImU32 kTextDim = IM_COL32(168, 168, 175, 255);  // #a8a8af
inline ImU32 kTextFaint = IM_COL32(120, 120, 128, 255);
inline ImU32 kLabel = IM_COL32(208, 208, 213, 255);    // etiquetas de propiedades
inline ImU32 kAccent = IM_COL32(200, 46, 58, 255);        // #c82e3a rojo Cramion
inline ImU32 kAccentHover = IM_COL32(220, 68, 80, 255);   // #dc4450
inline ImU32 kAccentActive = IM_COL32(164, 34, 46, 255);  // #a4222e
inline ImU32 kRed = IM_COL32(255, 92, 72, 255);        // #ff5c48 errores (mas vivo y anaranjado que el acento)
inline ImU32 kRedHover = IM_COL32(255, 116, 98, 255);
inline ImU32 kRedActive = IM_COL32(214, 66, 50, 255);
inline ImU32 kRedText = IM_COL32(255, 128, 110, 255);  // errores en texto
inline ImU32 kYellow = IM_COL32(255, 175, 41, 255);    // #ffaf29 naranja de Blender (activo)
inline ImU32 kYellowDeep = IM_COL32(241, 136, 0, 255); // #f18800
inline ImU32 kOk = IM_COL32(92, 196, 128, 255);
inline ImU32 kPrefab = IM_COL32(110, 170, 255, 255);
inline ImU32 kHeader = IM_COL32(52, 52, 58, 255);      // cabecera de panel (#34343a)
inline ImU32 kHeaderHover = IM_COL32(64, 64, 71, 255);
inline ImU32 kHeaderActive = IM_COL32(76, 76, 84, 255);
inline ImU32 kSelection = IM_COL32(104, 30, 40, 255);      // fila elegida (#681e28)
inline ImU32 kSelectionHover = IM_COL32(200, 46, 58, 255);
inline ImU32 kAxisX = IM_COL32(255, 51, 82, 255);      // ejes de Blender
inline ImU32 kAxisY = IM_COL32(139, 220, 0, 255);
inline ImU32 kAxisZ = IM_COL32(40, 144, 255, 255);
inline ImU32 kPopup = IM_COL32(28, 28, 32, 255);          // #1c1c20 menus y desplegables
inline ImU32 kField = IM_COL32(66, 66, 73, 255);          // campos de texto y de numeros
inline ImU32 kFieldBorder = IM_COL32(28, 28, 32, 255);    // su contorno
inline ImU32 kButton = IM_COL32(66, 66, 73, 255);         // botones
inline ImU32 kButtonHover = IM_COL32(82, 82, 90, 255);
inline ImU32 kButtonActive = IM_COL32(200, 46, 58, 255);
inline ImU32 kTabStrip = IM_COL32(32, 32, 36, 255);       // tira de pestanas de un panel
inline ImU32 kTabHover = IM_COL32(52, 52, 58, 255);
inline ImU32 kTabSelected = IM_COL32(40, 40, 45, 255);
inline ImU32 kRowLine = IM_COL32(46, 46, 52, 255);        // lineas finas de las tablas

constexpr ImU32 withAlpha(ImU32 color, int alpha) {
    return (color & ~IM_COL32_A_MASK) | (static_cast<ImU32>(alpha & 0xFF) << IM_COL32_A_SHIFT);
}

inline ImVec4 vec(ImU32 color) { return ImGui::ColorConvertU32ToFloat4(color); }
inline ImVec4 vec(ImU32 color, float alpha) {
    ImVec4 v = ImGui::ColorConvertU32ToFloat4(color);
    v.w = alpha;
    return v;
}

// --- Modo de la interfaz (UiMode.h) --------------------------------------
inline UiMode g_ui_mode = UiMode::Blender;
inline UiMode mode() { return g_ui_mode; }
// Paneles con pestanas que se acoplan (Unreal y Unity).
inline bool docking() { return uiModeHasTabs(g_ui_mode); }

constexpr ImU32 rgb(unsigned int hex) {
    return IM_COL32((hex >> 16) & 0xFFu, (hex >> 8) & 0xFFu, hex & 0xFFu, 255);
}

// Pone la paleta de un modo. Antes de applyStyle.
inline void setMode(UiMode mode) {
    struct Entry {
        ImU32* color;
        ImU32 unreal;
        ImU32 unity;
    };
    static const Entry kTable[] = {
        {&kGap, rgb(0x151515), rgb(0x191919)},
        {&kAreaHeader, rgb(0x242424), rgb(0x3C3C3C)},
        {&kBg0, rgb(0x151515), rgb(0x191919)},
        {&kBg1, rgb(0x1A1A1A), rgb(0x383838)},
        {&kBg2, rgb(0x242424), rgb(0x3E3E3E)},
        {&kBg3, rgb(0x383838), rgb(0x4D4D4D)},
        {&kBg4, rgb(0x575757), rgb(0x676767)},
        {&kBg5, rgb(0x6A6A6A), rgb(0x787878)},
        {&kBorder, rgb(0x151515), rgb(0x232323)},
        {&kBorderStrong, rgb(0x0C0C0C), rgb(0x191919)},
        {&kText, rgb(0xC8C8C8), rgb(0xD2D2D2)},
        {&kTextDim, rgb(0x8E8E8E), rgb(0xA5A5A5)},
        {&kTextFaint, rgb(0x6A6A6A), rgb(0x7E7E7E)},
        {&kLabel, rgb(0xB4B4B4), rgb(0xC4C4C4)},
        {&kAccent, rgb(0x0070E0), rgb(0x3A79BB)},
        {&kAccentHover, rgb(0x0E86FF), rgb(0x4C8FD6)},
        {&kAccentActive, rgb(0x0050A0), rgb(0x2C5D87)},
        {&kRed, rgb(0xEF3535), rgb(0xFF534A)},
        {&kRedHover, rgb(0xFF5555), rgb(0xFF7067)},
        {&kRedActive, rgb(0xC02020), rgb(0xC73C35)},
        {&kRedText, rgb(0xFF6A6A), rgb(0xFF7B73)},
        {&kYellow, rgb(0xFFB800), rgb(0xFFC107)},
        {&kYellowDeep, rgb(0xFE9B07), rgb(0xF0A30A)},
        {&kOk, rgb(0x1FE44B), rgb(0x7BC67B)},
        {&kPrefab, rgb(0x26BBFF), rgb(0x7BAEFA)},
        {&kHeader, rgb(0x2F2F2F), rgb(0x3E3E3E)},
        {&kHeaderHover, rgb(0x3F3F3F), rgb(0x474747)},
        {&kHeaderActive, rgb(0x4A4A4A), rgb(0x4E4E4E)},
        {&kSelection, rgb(0x0070E0), rgb(0x2C5D87)},
        {&kSelectionHover, rgb(0x0E86FF), rgb(0x3A72B0)},
        {&kPopup, rgb(0x262626), rgb(0x2D2D2D)},
        {&kField, rgb(0x0F0F0F), rgb(0x2A2A2A)},
        {&kFieldBorder, rgb(0x383838), rgb(0x212121)},
        {&kButton, rgb(0x383838), rgb(0x585858)},
        {&kButtonHover, rgb(0x575757), rgb(0x676767)},
        {&kButtonActive, rgb(0x2F2F2F), rgb(0x46607C)},
        {&kTabStrip, rgb(0x151515), rgb(0x282828)},
        {&kTabHover, rgb(0x2F2F2F), rgb(0x303030)},
        {&kTabSelected, rgb(0x242424), rgb(0x3C3C3C)},
        {&kRowLine, rgb(0x2A2A2A), rgb(0x303030)},
    };
    static ImU32 blender[std::size(kTable)] = {};
    static bool saved = false;
    for (std::size_t i = 0; i < std::size(kTable); ++i) {
        if (!saved) blender[i] = *kTable[i].color;
        *kTable[i].color = mode == UiMode::Unreal ? kTable[i].unreal : (mode == UiMode::Unity ? kTable[i].unity : blender[i]);
    }
    saved = true;
    g_ui_mode = mode;
}

// Fuentes (las pone ImGuiLayer al iniciar): seminegrita para titulos.
inline ImFont* g_bold_font = nullptr;
inline ImFont* boldFont() { return g_bold_font; }
// Tamano de la letra pequena (metadatos, insignias, etiquetas de eje).
inline float smallFontSize() { return ImGui::GetStyle().FontSizeBase * 0.84f; }

// Estilo de ImGui con la paleta (sin la escala de DPI).
inline void applyStyle(ImGuiStyle& style) {
    ImGui::StyleColorsDark(&style);

    // Formas como Blender 4: widgets redondeados, areas sin borde separadas
    // por huecos oscuros (el separador de docking hace de hueco).
    style.WindowRounding = 6.0f;
    style.ChildRounding = 4.0f;
    style.FrameRounding = 4.0f;
    style.PopupRounding = 6.0f;
    style.GrabRounding = 3.0f;
    style.TabRounding = 5.0f;
    style.ScrollbarRounding = 6.0f;
    style.WindowBorderSize = 0.0f;
    style.ChildBorderSize = 1.0f;
    style.PopupBorderSize = 1.0f;
    style.FrameBorderSize = 1.0f;
    style.TabBorderSize = 0.0f;
    style.TabBarBorderSize = 0.0f;
    style.TabBarOverlineSize = 0.0f;
    style.WindowPadding = ImVec2(8.0f, 8.0f);
    style.FramePadding = ImVec2(7.0f, 4.0f);
    style.CellPadding = ImVec2(6.0f, 3.0f);
    style.ItemSpacing = ImVec2(6.0f, 4.0f);
    style.ItemInnerSpacing = ImVec2(4.0f, 4.0f);
    style.IndentSpacing = 14.0f;
    style.ScrollbarSize = 10.0f;
    style.GrabMinSize = 9.0f;
    style.SeparatorTextBorderSize = 1.0f;
    style.SeparatorTextPadding = ImVec2(10.0f, 4.0f);
    style.SeparatorTextAlign = ImVec2(0.0f, 0.5f);
    style.DockingSeparatorSize = 4.0f;  // los huecos oscuros entre areas
    style.WindowMenuButtonPosition = ImGuiDir_None;
    style.WindowTitleAlign = ImVec2(0.0f, 0.5f);
    style.TabCloseButtonMinWidthUnselected = 0.0f;
    // Los modos con pestanas: esquinas mas rectas, una linea del acento en la
    // pestana con el foco y separadores mas finos.
    if (docking()) {
        const bool unity = g_ui_mode == UiMode::Unity;
        style.WindowRounding = unity ? 3.0f : 4.0f;
        style.ChildRounding = unity ? 2.0f : 3.0f;
        style.FrameRounding = unity ? 3.0f : 4.0f;
        style.PopupRounding = unity ? 2.0f : 4.0f;
        style.GrabRounding = unity ? 6.0f : 3.0f;
        style.TabRounding = unity ? 2.0f : 4.0f;
        style.ScrollbarRounding = unity ? 3.0f : 4.0f;
        style.WindowBorderSize = 1.0f;  // las flotantes, con su contorno
        style.TabBarOverlineSize = 2.0f;
        style.ItemSpacing = ImVec2(6.0f, unity ? 3.0f : 4.0f);
        style.ScrollbarSize = 11.0f;
        style.DockingSeparatorSize = unity ? 2.0f : 3.0f;
        style.TabCloseButtonMinWidthSelected = -1.0f;  // la x, siempre a la vista en la elegida
        // El menu del panel (los tres puntos de Unity), a la derecha.
        style.WindowMenuButtonPosition = unity ? ImGuiDir_Right : ImGuiDir_None;
    }

    ImVec4* c = style.Colors;
    const ImVec4 accent = vec(kAccent);
    c[ImGuiCol_Text] = vec(kText);
    c[ImGuiCol_TextDisabled] = vec(kTextDim);
    c[ImGuiCol_WindowBg] = vec(kBg1);
    c[ImGuiCol_ChildBg] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
    c[ImGuiCol_PopupBg] = vec(kPopup, docking() ? 1.0f : 0.97f);
    c[ImGuiCol_Border] = vec(kFieldBorder);
    c[ImGuiCol_BorderShadow] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
    c[ImGuiCol_FrameBg] = vec(kField);
    c[ImGuiCol_FrameBgHovered] = vec(docking() ? kField : kBg4);
    c[ImGuiCol_FrameBgActive] = vec(docking() ? kField : kBg5);
    // Cabecera de las areas (tira de pestanas) y barra superior.
    c[ImGuiCol_TitleBg] = vec(kTabStrip);
    c[ImGuiCol_TitleBgActive] = vec(kTabStrip);
    c[ImGuiCol_TitleBgCollapsed] = vec(kTabStrip);
    // Las cabeceras de las areas son barras de menu de su ventana (la barra
    // superior pone kBg0 por su cuenta).
    c[ImGuiCol_MenuBarBg] = vec(kAreaHeader);
    c[ImGuiCol_ScrollbarBg] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
    c[ImGuiCol_ScrollbarGrab] = vec(kBg3, 0.8f);
    c[ImGuiCol_ScrollbarGrabHovered] = vec(kBg4);
    c[ImGuiCol_ScrollbarGrabActive] = vec(kBg5);
    c[ImGuiCol_CheckMark] = vec(g_ui_mode == UiMode::Unreal ? kAccentHover : kText);
    c[ImGuiCol_SliderGrab] = g_ui_mode == UiMode::Unity ? vec(rgb(0x999999)) : accent;
    c[ImGuiCol_SliderGrabActive] = g_ui_mode == UiMode::Unity ? vec(rgb(0xBDBDBD)) : vec(kAccentHover);
    c[ImGuiCol_Button] = vec(kButton);
    c[ImGuiCol_ButtonHovered] = vec(kButtonHover);
    c[ImGuiCol_ButtonActive] = vec(kButtonActive);
    // Cabeceras plegables (paneles de Blender) y filas de menus/listas en gris
    // (ImGui usa el mismo color para las dos cosas); la seleccion roja la
    // ponen las listas principales (Jerarquia, Proyecto) con pushSelectionColors().
    c[ImGuiCol_Header] = vec(kHeader);
    c[ImGuiCol_HeaderHovered] = vec(kHeaderHover);
    c[ImGuiCol_HeaderActive] = vec(kHeaderActive);
    c[ImGuiCol_Separator] = vec(kGap);
    c[ImGuiCol_SeparatorHovered] = vec(kAccent, 0.7f);
    c[ImGuiCol_SeparatorActive] = accent;
    c[ImGuiCol_ResizeGrip] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
    c[ImGuiCol_ResizeGripHovered] = vec(kAccent, 0.45f);
    c[ImGuiCol_ResizeGripActive] = vec(kAccent, 0.8f);
    c[ImGuiCol_InputTextCursor] = vec(kText);
    c[ImGuiCol_Tab] = vec(kTabStrip);
    c[ImGuiCol_TabHovered] = vec(kTabHover);
    c[ImGuiCol_TabSelected] = vec(kTabSelected);
    c[ImGuiCol_TabSelectedOverline] = accent;
    c[ImGuiCol_TabDimmed] = vec(kTabStrip);
    c[ImGuiCol_TabDimmedSelected] = vec(kTabSelected);
    c[ImGuiCol_TabDimmedSelectedOverline] = vec(kTabSelected);
    c[ImGuiCol_DockingPreview] = vec(kAccent, 0.45f);
    c[ImGuiCol_DockingEmptyBg] = vec(kGap);
    c[ImGuiCol_PlotLines] = vec(kAccentHover);
    c[ImGuiCol_PlotLinesHovered] = vec(kYellow);
    c[ImGuiCol_PlotHistogram] = accent;
    c[ImGuiCol_PlotHistogramHovered] = vec(kAccentHover);
    c[ImGuiCol_TableHeaderBg] = vec(kBg2);
    c[ImGuiCol_TableBorderStrong] = vec(kBorder);
    c[ImGuiCol_TableBorderLight] = vec(kRowLine);
    c[ImGuiCol_TableRowBg] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
    c[ImGuiCol_TableRowBgAlt] = ImVec4(1.0f, 1.0f, 1.0f, 0.02f);  // filas alternas del Outliner
    c[ImGuiCol_TextLink] = vec(kAccentHover);
    c[ImGuiCol_TextSelectedBg] = vec(kAccent, 0.55f);
    c[ImGuiCol_TreeLines] = vec(kBg3);
    c[ImGuiCol_DragDropTarget] = vec(kYellow);
    c[ImGuiCol_DragDropTargetBg] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
    c[ImGuiCol_UnsavedMarker] = vec(kYellow);
    c[ImGuiCol_NavCursor] = vec(kYellow);
    c[ImGuiCol_NavWindowingHighlight] = vec(kText, 0.7f);
    c[ImGuiCol_NavWindowingDimBg] = ImVec4(0.0f, 0.0f, 0.0f, 0.5f);
    c[ImGuiCol_ModalWindowDimBg] = ImVec4(0.0f, 0.0f, 0.0f, 0.55f);
}

// Seleccion roja para las listas (como el Outliner) (Selectable/TreeNode con Selected): poner
// antes de dibujar la lista y quitar con ImGui::PopStyleColor(3).
inline void pushSelectionColors() {
    ImGui::PushStyleColor(ImGuiCol_Header, kSelection);
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, kHeaderHover);
    ImGui::PushStyleColor(ImGuiCol_HeaderActive, kSelectionHover);
}

// --- Widgets compartidos (EditorTheme.cpp) -----------------------------------

// Boton principal (relleno rojo, texto blanco): la accion importante de un
// panel o dialogo. Uno por zona como mucho.
bool primaryButton(const char* label, const ImVec2& size = ImVec2(0.0f, 0.0f));
// Boton plano (sin fondo hasta pasar el raton): acciones secundarias.
bool ghostButton(const char* label, const ImVec2& size = ImVec2(0.0f, 0.0f));
// Titulo de seccion: texto en seminegrita y una linea fina hasta el borde.
void sectionHeader(const char* text);
// Insignia pequena con fondo de color (texto oscuro sobre amarillo, blanco
// sobre rojo...). En la linea actual.
void badge(const char* text, ImU32 color);
// Caja de busqueda con lupa y boton de borrar. Devuelve si cambio.
bool searchBox(const char* id, std::string& text, const char* hint, float width = -1.0f);
// Boton "⋮" (tres puntos) de un menu; dibujado en `min` con lado `size`.
bool kebabButton(const char* id, const ImVec2& min, float size);
// Texto en letra pequena (gris) en la linea actual.
void smallText(ImU32 color, const char* fmt, ...) IM_FMTARGS(2);
// Texto en seminegrita.
void boldText(const char* text);

// Tarjeta: fondo y borde detras de lo que se dibuje entre begin y end (con
// su propio separador de capas: se puede anidar con tablas).
// `attached`: pegada debajo de una cabecera (sin hueco ni esquinas arriba).
void beginCard(const char* id, ImU32 background = kBg2, bool attached = false);
void endCard();

}  // namespace cramion::editor::theme

#endif  // CRAMION_EDITOR_THEME_H
