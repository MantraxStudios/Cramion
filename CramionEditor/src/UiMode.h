#ifndef CRAMION_EDITOR_UI_MODE_H
#define CRAMION_EDITOR_UI_MODE_H

// Modo de la interfaz del editor: como se ven y se mueven sus ventanas.
//
//  - Blender: un editor por area, sin pestanas; el editor de cada area se
//             elige en el boton de su cabecera (el de siempre).
//  - Unreal:  paneles con pestanas que se arrastran y se acoplan, barra de
//             herramientas debajo de los menus, y la disposicion, los nombres
//             y los colores de Unreal.
//  - Unity:   lo mismo con la disposicion, los nombres y los colores de Unity.
//
// Se elige en Ventana > Modo de la interfaz o en Editar > Preferencias. Al
// cambiar, el editor pregunta, guarda todo y se reinicia (EditorUiModes.cpp).
// Cada modo tiene su propio .ini de ventanas: cambiar de modo no estropea la
// disposicion de los otros.
//
// Sin ImGui ni disco: lo usan tambien las preferencias (EditorPreferences) y
// sus pruebas.

#include <string_view>

namespace cramion::editor {

enum class UiMode : int { Blender = 0, Unreal = 1, Unity = 2 };
inline constexpr int kUiModeCount = 3;

// Como se escribe en EditorPreferences.ini (ModoInterfaz=...) y en --ui-mode.
constexpr const char* uiModeId(UiMode mode) {
    switch (mode) {
        case UiMode::Unreal: return "unreal";
        case UiMode::Unity: return "unity";
        default: return "blender";
    }
}

constexpr const char* uiModeName(UiMode mode) {
    switch (mode) {
        case UiMode::Unreal: return "Unreal";
        case UiMode::Unity: return "Unity";
        default: return "Blender";
    }
}

// Las ventanas de cada modo, junto al ejecutable. El de Blender es el de
// siempre: quien no cambia de modo no nota nada.
constexpr const char* uiModeIniFile(UiMode mode) {
    switch (mode) {
        case UiMode::Unreal: return "CramionEditor_unreal.ini";
        case UiMode::Unity: return "CramionEditor_unity.ini";
        default: return "CramionEditor.ini";
    }
}

// false (y `out` como estaba) si no es ninguno.
constexpr bool parseUiMode(std::string_view text, UiMode& out) {
    for (int i = 0; i < kUiModeCount; ++i) {
        const UiMode mode = static_cast<UiMode>(i);
        if (text == uiModeId(mode)) {
            out = mode;
            return true;
        }
    }
    return false;
}

// Paneles con pestanas que se acoplan donde se sueltan.
constexpr bool uiModeHasTabs(UiMode mode) { return mode != UiMode::Blender; }

}  // namespace cramion::editor

#endif  // CRAMION_EDITOR_UI_MODE_H
