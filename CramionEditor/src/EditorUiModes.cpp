// Modos de la interfaz (UiMode.h): lo que cambia entre Blender, Unreal y
// Unity y no es de un panel concreto.
//
//   - La disposicion de fabrica de Unreal y la de Unity (buildTabbedLayout).
//   - Su barra de herramientas, debajo de los menus, y lo suyo de la barra de
//     estado (drawModeToolbar, drawModeStatus).
//   - Elegir el modo (Ventana > Modo de la interfaz y Editar > Preferencias >
//     Interfaz): pregunta, guarda todo y reabre el editor en la misma escena y
//     con la camara donde estaba.
//   - Que paneles estan abiertos: seccion [CramionVentanas][Editor] del .ini
//     de cada modo.
//   - La red de seguridad del arranque: si un modo con pestanas no llega a
//     dibujarse, el arranque siguiente vuelve al de Blender y lo dice.
//
// Los paneles con pestanas estan en EditorAreas.cpp; la cabecera de la vista
// 3D de cada modo, en EditorViewport.cpp; los colores, en Theme.h.

#include "EditorApp.h"

#include "BlenderUi.h"
#include "Dialogs.h"
#include "EditorLog.h"
#include "EditorPreferences.h"
#include "EditorShortcuts.h"
#include "EditorUxState.h"
#include "LoadingScreen.h"
#include "SystemUtil.h"
#include "Theme.h"

#include <CramionUpdater/Update.h>

#include <imgui.h>
#include <imgui_internal.h>

#if defined(_WIN32)
#include <windows.h>
#else
#include <unistd.h>
#endif

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <iterator>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace cramion::editor {

namespace {

namespace bl = blender;

constexpr int kModeAreaCount = static_cast<int>(AreaEditor::Count);

const char* modeSummary(UiMode mode) {
    switch (mode) {
        case UiMode::Unreal: return "Paneles con pestañas: Outliner y Detalles a la derecha, contenido abajo.";
        case UiMode::Unity: return "Paneles con pestañas: Jerarquía a la izquierda, Inspector a la derecha.";
        default: return "Un editor por área, sin pestañas. El de siempre.";
    }
}

std::string readFile(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return {};
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

bool writeFile(const std::filesystem::path& file, const std::string& text) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out << text;
    out.flush();
    return static_cast<bool>(out);
}

unsigned long currentProcess() {
#if defined(_WIN32)
    return static_cast<unsigned long>(GetCurrentProcessId());
#else
    return static_cast<unsigned long>(getpid());
#endif
}

// --- Red de seguridad del arranque ---
// El archivo existe mientras un modo con pestanas arranca (dentro, el pid):
// si al abrir sigue ahi y ese proceso ya no esta, aquel arranque no llego.
std::filesystem::path startMarker() { return localDataFolder("Settings") / "InterfazArrancando.txt"; }

bool g_marker_written = false;
bool g_fell_back = false;
UiMode g_failed_mode = UiMode::Blender;

// --- Piezas de la barra de herramientas ---

float barHeight() { return std::floor(ImGui::GetFrameHeight() + 2.0f); }

float barButtonWidth(const char* label, bool menu) {
    const float h = barHeight();
    float width = std::floor(h * 0.3f) * 2.0f + ImGui::GetFontSize();
    if (label != nullptr) width += 6.0f + ImGui::CalcTextSize(label).x;
    if (menu) width += 4.0f + std::floor(h * 0.4f);
    return std::floor(width);
}

// Icono y nombre, plano hasta pasar el raton; con `menu`, la flecha de los
// desplegables.
bool barButton(const char* id, bl::Glyph glyph, const char* label, const char* tooltip, bool menu, bool active = false) {
    const float h = barHeight();
    const float pad = std::floor(h * 0.3f);
    const float icon = ImGui::GetFontSize();
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const ImVec2 size(barButtonWidth(label, menu), h);
    const bool pressed = ImGui::InvisibleButton(id, size);
    const bool hovered = ImGui::IsItemHovered();
    const ImVec2 max(min.x + size.x, min.y + size.y);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (active || hovered) {
        const ImU32 bg = ImGui::IsItemActive() ? theme::kBg5 : (hovered ? theme::kBg4 : theme::kAccentActive);
        draw->AddRectFilled(min, max, bg, ImGui::GetStyle().FrameRounding);
    }
    float x = min.x + pad;
    const float cy = std::floor((min.y + max.y) * 0.5f) + 0.5f;
    bl::drawGlyph(draw, glyph, ImVec2(x + icon * 0.5f, cy), icon, theme::kText);
    x += icon;
    if (label != nullptr) {
        x += 6.0f;
        draw->AddText(ImVec2(x, std::floor(cy - ImGui::GetFontSize() * 0.5f)), theme::kText, label);
        x += ImGui::CalcTextSize(label).x;
    }
    if (menu) {
        const float s = std::floor(h * 0.4f);
        bl::drawGlyph(draw, bl::Glyph::ChevronDown, ImVec2(x + 4.0f + s * 0.5f, cy), s, theme::kTextDim);
    }
    if (tooltip != nullptr) ImGui::SetItemTooltip("%s", tooltip);
    return pressed;
}

// Un boton que abre un menu justo debajo.
template <class Body>
void barMenu(const char* id, bl::Glyph glyph, const char* label, const char* tooltip, const Body& body) {
    ImGui::PushID(id);
    if (barButton("##button", glyph, label, tooltip, true, ImGui::IsPopupOpen("##menu"))) ImGui::OpenPopup("##menu");
    ImGui::SetNextWindowPos(ImVec2(ImGui::GetItemRectMin().x, ImGui::GetItemRectMax().y + 2.0f));
    if (ImGui::BeginPopup("##menu")) {
        body();
        ImGui::EndPopup();
    }
    ImGui::PopID();
}

void barSeparator() {
    ImGui::SameLine(0.0f, 8.0f);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float h = barHeight();
    ImGui::GetWindowDrawList()->AddLine(ImVec2(p.x + 0.5f, p.y + 4.0f), ImVec2(p.x + 0.5f, p.y + h - 4.0f), theme::kBg3, 1.0f);
    ImGui::Dummy(ImVec2(1.0f, h));
    ImGui::SameLine(0.0f, 8.0f);
}

// Boton pequeno de la barra de estado.
bool statusButton(const char* id, bl::Glyph glyph, const char* label, bool active, const char* tooltip) {
    const float size = ImGui::GetFontSize();
    const ImVec2 text = ImGui::CalcTextSize(label);
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const float h = size + 4.0f;
    const float width = std::floor(8.0f + size + 5.0f + text.x + 8.0f);
    ImGui::SetCursorScreenPos(ImVec2(min.x, min.y - 2.0f));
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(width, h));
    const ImVec2 a = ImGui::GetItemRectMin();
    const ImVec2 b = ImGui::GetItemRectMax();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (active || ImGui::IsItemHovered()) {
        draw->AddRectFilled(a, b, ImGui::IsItemHovered() ? theme::kBg4 : theme::kBg3, 3.0f);
    }
    const float cy = std::floor((a.y + b.y) * 0.5f) + 0.5f;
    bl::drawGlyph(draw, glyph, ImVec2(a.x + 8.0f + size * 0.5f, cy), size * 0.95f, theme::kText);
    draw->AddText(ImVec2(a.x + 13.0f + size, std::floor(cy - size * 0.5f)), theme::kText, label);
    ImGui::SetItemTooltip("%s", tooltip);
    return pressed;
}

// Dibujo pequeno de como quedan las ventanas en un modo (con sus colores, no
// con los del modo de ahora).
void drawModePreview(ImDrawList* draw, ImVec2 a, ImVec2 b, UiMode mode) {
    struct Colors {
        ImU32 gap, bar, panel, strip, tab, view, accent, line;
    };
    static const Colors kColors[kUiModeCount] = {
        {IM_COL32(24, 24, 27, 255), IM_COL32(32, 32, 36, 255), IM_COL32(40, 40, 45, 255), IM_COL32(44, 44, 49, 255),
         IM_COL32(66, 66, 73, 255), IM_COL32(62, 66, 74, 255), IM_COL32(200, 46, 58, 255), IM_COL32(98, 98, 107, 255)},
        {theme::rgb(0x0C0C0C), theme::rgb(0x151515), theme::rgb(0x242424), theme::rgb(0x151515), theme::rgb(0x2F2F2F),
         theme::rgb(0x3F5163), theme::rgb(0x0070E0), theme::rgb(0x575757)},
        {theme::rgb(0x191919), theme::rgb(0x191919), theme::rgb(0x383838), theme::rgb(0x282828), theme::rgb(0x3C3C3C),
         theme::rgb(0x4B5F74), theme::rgb(0x3A79BB), theme::rgb(0x676767)},
    };
    const Colors& c = kColors[static_cast<int>(mode)];
    const float w = b.x - a.x;
    const float h = b.y - a.y;
    const float g = 2.0f;                     // hueco entre paneles
    const float bar = std::floor(h * 0.08f);  // menus
    const float strip = std::floor(h * 0.075f);
    const bool tabs = uiModeHasTabs(mode);
    draw->PushClipRect(a, b, true);
    draw->AddRectFilled(a, b, c.gap, 3.0f);
    draw->AddRectFilled(a, ImVec2(b.x, a.y + bar), c.bar, 3.0f);
    const auto lines = [&](ImVec2 p, float width, float bottom, int count, int marked) {
        for (int i = 0; i < count; ++i) {
            const float y = p.y + 5.0f + static_cast<float>(i) * 6.0f;
            if (y + 3.0f > bottom) break;
            if (i == marked) draw->AddRectFilled(ImVec2(p.x, y - 1.5f), ImVec2(p.x + width, y + 3.5f), c.accent);
            const float indent = static_cast<float>(i % 3) * 4.0f;
            const float length = width * (0.42f + 0.11f * static_cast<float>((i * 5) % 4));
            draw->AddRectFilled(ImVec2(p.x + 4.0f + indent, y), ImVec2(p.x + 4.0f + indent + length, y + 2.0f),
                                i == marked ? IM_COL32(255, 255, 255, 230) : c.line);
        }
    };
    // Un panel: su cabecera (con pestanas o sin ellas) y su contenido.
    const auto panel = [&](ImVec2 p, ImVec2 q, ImU32 fill, int tab_count) {
        draw->AddRectFilled(p, q, fill, tabs ? 0.0f : 3.0f);
        draw->AddRectFilled(p, ImVec2(q.x, p.y + strip), c.strip, tabs ? 0.0f : 3.0f, ImDrawFlags_RoundCornersTop);
        if (!tabs) {
            draw->AddRectFilled(ImVec2(p.x + 2.0f, p.y + 1.5f), ImVec2(p.x + strip + 3.0f, p.y + strip - 1.5f), c.tab, 1.5f);
            return;
        }
        for (int i = 0; i < tab_count; ++i) {
            const float x = p.x + static_cast<float>(i) * w * 0.1f;
            if (i == 0) {
                draw->AddRectFilled(ImVec2(x, p.y), ImVec2(x + w * 0.095f, p.y + strip), c.tab);
                if (mode == UiMode::Unity) draw->AddRectFilled(ImVec2(x, p.y), ImVec2(x + w * 0.095f, p.y + 1.5f), c.accent);
            }
            draw->AddRectFilled(ImVec2(x + 4.0f, p.y + strip * 0.5f - 1.0f), ImVec2(x + w * 0.07f, p.y + strip * 0.5f + 1.0f), c.line);
        }
    };
    // La vista: un suelo y un cubo.
    const auto view = [&](ImVec2 p, ImVec2 q) {
        const float horizon = p.y + strip + (q.y - p.y - strip) * 0.55f;
        draw->AddRectFilled(ImVec2(p.x, horizon), q, theme::withAlpha(IM_COL32(20, 22, 26, 255), 110));
        const ImVec2 o((p.x + q.x) * 0.5f, horizon + (q.y - horizon) * 0.35f);
        const float s = (q.y - p.y) * 0.16f;
        const ImVec2 top[4] = {{o.x, o.y - s * 1.5f}, {o.x + s, o.y - s}, {o.x, o.y - s * 0.5f}, {o.x - s, o.y - s}};
        const ImVec2 left[4] = {{o.x - s, o.y - s}, {o.x, o.y - s * 0.5f}, {o.x, o.y + s * 0.6f}, {o.x - s, o.y + s * 0.1f}};
        const ImVec2 right[4] = {{o.x + s, o.y - s}, {o.x, o.y - s * 0.5f}, {o.x, o.y + s * 0.6f}, {o.x + s, o.y + s * 0.1f}};
        draw->AddConvexPolyFilled(top, 4, IM_COL32(205, 205, 210, 255));
        draw->AddConvexPolyFilled(left, 4, IM_COL32(150, 150, 156, 255));
        draw->AddConvexPolyFilled(right, 4, IM_COL32(112, 112, 118, 255));
    };
    float y = a.y + bar + g;
    if (tabs) {
        // La barra de herramientas, con su Play.
        const float tool = std::floor(h * 0.09f);
        draw->AddRectFilled(ImVec2(a.x, y - g), ImVec2(b.x, y + tool), mode == UiMode::Unreal ? theme::rgb(0x1A1A1A) : c.bar);
        const float cx = mode == UiMode::Unreal ? a.x + w * 0.3f : (a.x + b.x) * 0.5f;
        const float cy = y + tool * 0.5f - 0.5f;
        const float s = tool * 0.28f;
        draw->AddTriangleFilled(ImVec2(cx - s, cy - s), ImVec2(cx + s, cy), ImVec2(cx - s, cy + s),
                                mode == UiMode::Unreal ? theme::rgb(0x1FE44B) : theme::rgb(0xD2D2D2));
        y += tool + g;
    }
    const float bottom = y + (b.y - y) * 0.68f;
    if (mode == UiMode::Blender) {
        const float x = a.x + w * 0.74f;
        const float split = y + (b.y - y) * 0.36f;
        const float console = a.x + w * 0.48f;
        panel(ImVec2(a.x, y), ImVec2(x - g, bottom - g), c.view, 1);
        view(ImVec2(a.x, y), ImVec2(x - g, bottom - g));
        panel(ImVec2(x, y), ImVec2(b.x, split - g), c.panel, 1);
        lines(ImVec2(x, y + strip), b.x - x, split - g, 5, 2);
        panel(ImVec2(x, split), b, c.panel, 1);
        // La columna de pestanas verticales de Propiedades.
        draw->AddRectFilled(ImVec2(x, split + strip), ImVec2(x + 7.0f, b.y), c.bar);
        for (int i = 0; i < 4; ++i) {
            const float t = split + strip + 3.0f + static_cast<float>(i) * 8.0f;
            draw->AddRectFilled(ImVec2(x + 1.5f, t), ImVec2(x + 5.5f, t + 4.5f), i == 2 ? c.accent : c.line, 1.0f);
        }
        lines(ImVec2(x + 8.0f, split + strip), b.x - x - 8.0f, b.y, 7, -1);
        panel(ImVec2(a.x, bottom), ImVec2(console - g, b.y), c.panel, 1);
        panel(ImVec2(console, bottom), ImVec2(x - g, b.y), c.panel, 1);
        lines(ImVec2(console, bottom + strip), x - g - console, b.y, 4, -1);
    } else if (mode == UiMode::Unreal) {
        const float x = a.x + w * 0.77f;
        const float split = y + (b.y - y) * 0.4f;
        panel(ImVec2(a.x, y), ImVec2(x - g, bottom - g), c.view, 1);
        view(ImVec2(a.x, y), ImVec2(x - g, bottom - g));
        panel(ImVec2(x, y), ImVec2(b.x, split - g), c.panel, 1);
        lines(ImVec2(x, y + strip), b.x - x, split - g, 5, 1);
        panel(ImVec2(x, split), b, c.panel, 1);
        lines(ImVec2(x, split + strip), b.x - x, b.y, 8, -1);
        panel(ImVec2(a.x, bottom), ImVec2(x - g, b.y), c.panel, 2);
    } else {
        const float x = a.x + w * 0.78f;
        const float left = a.x + w * 0.19f;
        panel(ImVec2(a.x, y), ImVec2(left - g, bottom - g), c.panel, 1);
        lines(ImVec2(a.x, y + strip), left - g - a.x, bottom - g, 7, 2);
        panel(ImVec2(left, y), ImVec2(x - g, bottom - g), c.view, 2);
        view(ImVec2(left, y), ImVec2(x - g, bottom - g));
        panel(ImVec2(x, y), b, c.panel, 1);
        lines(ImVec2(x, y + strip), b.x - x, b.y, 11, -1);
        panel(ImVec2(a.x, bottom), ImVec2(x - g, b.y), c.panel, 2);
    }
    // Los assets del panel de abajo.
    const float right = mode == UiMode::Blender ? a.x + w * 0.46f : a.x + w * (mode == UiMode::Unreal ? 0.75f : 0.76f);
    for (float x = a.x + w * 0.05f; x + w * 0.05f < right; x += w * 0.075f) {
        const float t = bottom + strip + (b.y - bottom - strip) * 0.22f;
        draw->AddRectFilled(ImVec2(x, t), ImVec2(x + w * 0.05f, std::min(t + w * 0.05f, b.y - 2.0f)), c.tab, 1.5f);
    }
    draw->PopClipRect();
}

}  // namespace

// -----------------------------------------------------------------------------
// Arranque
// -----------------------------------------------------------------------------

UiMode startUiMode(const char* argument) {
    prefs::Preferences& p = prefs::current();
    UiMode mode = p.ui_mode;
    if (argument != nullptr) parseUiMode(argument, mode);
    std::error_code error;
    const std::filesystem::path marker = startMarker();
    if (std::filesystem::exists(marker, error)) {
        const unsigned long pid = std::strtoul(readFile(marker).c_str(), nullptr, 10);
        // Otro editor que esta arrancando ahora mismo no es un arranque fallido.
        if (pid == 0 || !sys::processAlive(pid)) {
            std::filesystem::remove(marker, error);
            if (uiModeHasTabs(mode)) {
                g_fell_back = true;
                g_failed_mode = mode;
                std::cerr << "[Editor] AVISO: la interfaz " << uiModeName(mode)
                          << " no llego a abrirse la ultima vez. Se abre la de Blender.\n";
                mode = UiMode::Blender;
                p.ui_mode = mode;
                prefs::save();
            }
        }
    }
    if (uiModeHasTabs(mode)) g_marker_written = writeFile(marker, std::to_string(currentProcess()));
    return mode;
}

void uiModeStarted() {
    if (!g_marker_written) return;
    g_marker_written = false;
    std::error_code error;
    std::filesystem::remove(startMarker(), error);
}

// Los paneles abiertos, en el .ini de este modo (con el contexto de ImGui ya
// creado y antes del primer frame, que es cuando se lee).
void EditorApp::registerOpenAreas() {
    for (int i = 0; i < kModeAreaCount; ++i) {
        const auto e = static_cast<AreaEditor>(i);
        if (bool* flag = areaFlag(e)) *flag = openByDefault(e);
    }
    ImGuiSettingsHandler handler;
    handler.TypeName = "CramionVentanas";
    handler.TypeHash = ImHashStr("CramionVentanas");
    handler.UserData = this;
    handler.ReadOpenFn = [](ImGuiContext*, ImGuiSettingsHandler* h, const char* name) -> void* {
        return std::string_view(name) == "Editor" ? h->UserData : nullptr;
    };
    handler.ReadLineFn = [](ImGuiContext*, ImGuiSettingsHandler*, void* entry, const char* line) {
        auto* app = static_cast<EditorApp*>(entry);
        const std::string_view text(line);
        const std::size_t eq = text.find('=');
        if (eq == std::string_view::npos || eq + 1 >= text.size()) return;
        for (int i = 0; i < kModeAreaCount; ++i) {
            const auto e = static_cast<AreaEditor>(i);
            bool* flag = app->areaFlag(e);
            if (flag != nullptr && text.substr(0, eq) == areaKey(e)) *flag = text[eq + 1] != '0';
        }
    };
    handler.WriteAllFn = [](ImGuiContext*, ImGuiSettingsHandler* h, ImGuiTextBuffer* out) {
        auto* app = static_cast<EditorApp*>(h->UserData);
        out->appendf("[%s][Editor]\n", h->TypeName);
        for (int i = 0; i < kModeAreaCount; ++i) {
            const auto e = static_cast<AreaEditor>(i);
            if (const bool* flag = app->areaFlag(e)) out->appendf("%s=%d\n", areaKey(e), *flag ? 1 : 0);
        }
        out->append("\n");
    };
    ImGui::AddSettingsHandler(&handler);
}

// -----------------------------------------------------------------------------
// Disposiciones de fabrica
// -----------------------------------------------------------------------------

void EditorApp::buildTabbedLayout(unsigned int dockspace_id) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::DockBuilderRemoveNode(dockspace_id);
    ImGui::DockBuilderAddNode(dockspace_id, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(dockspace_id, viewport->WorkSize);
    // Los editores de un panel, en el orden de sus pestanas; se ve el primero.
    // Tambien los cerrados: al abrirlos salen en su sitio.
    const auto panel = [&](ImGuiID node, std::initializer_list<AreaEditor> editors) {
        ImGuiID front = 0;
        for (const AreaEditor e : editors) {
            if (!workspaceDrawsArea(e)) continue;
            const std::string title = areaTitle(e);
            ImGui::DockBuilderDockWindow(title.c_str(), node);
            if (front == 0) front = ImHashStr("#TAB", 0, ImHashStr(title.c_str()));
        }
        if (ImGuiDockNode* n = ImGui::DockBuilderGetNode(node)) n->SelectedTabId = front;
    };
    using enum AreaEditor;
    ImGuiID center = dockspace_id;
    if (theme::mode() == UiMode::Unity) {
        // Inspector a todo el alto; Proyecto y Consola debajo de lo demas.
        const ImGuiID right = ImGui::DockBuilderSplitNode(center, ImGuiDir_Right, 0.22f, nullptr, &center);
        const ImGuiID bottom = ImGui::DockBuilderSplitNode(center, ImGuiDir_Down, 0.32f, nullptr, &center);
        const ImGuiID left = ImGui::DockBuilderSplitNode(center, ImGuiDir_Left, 0.22f, nullptr, &center);
        panel(center, {Scene, Game});
        panel(left, {Hierarchy});
        panel(right, {Inspector, Environment, RenderSettings, Physics});
        panel(bottom, {Project, Console, Cinematic, Animation, Statistics});
    } else {
        // Outliner sobre Detalles; el contenido debajo de la vista.
        ImGuiID right = ImGui::DockBuilderSplitNode(center, ImGuiDir_Right, 0.22f, nullptr, &center);
        const ImGuiID outliner = ImGui::DockBuilderSplitNode(right, ImGuiDir_Up, 0.38f, nullptr, &right);
        const ImGuiID bottom = ImGui::DockBuilderSplitNode(center, ImGuiDir_Down, 0.30f, nullptr, &center);
        panel(center, {Scene, Game});
        panel(outliner, {Hierarchy});
        panel(right, {Inspector, Environment, RenderSettings, Physics});
        panel(bottom, {Project, Console, Cinematic, Animation, Statistics});
    }
    ImGui::DockBuilderFinish(dockspace_id);
    area_front_.clear();
}

// -----------------------------------------------------------------------------
// Barra de herramientas
// -----------------------------------------------------------------------------

void EditorApp::drawModeToolbar() {
    if (!theme::docking()) return;
    // Unos cuantos frames con los paneles a la vista: el modo arranco bien.
    if (ui_mode_frames_ < 60 && ++ui_mode_frames_ == 60) uiModeStarted();
    // Un panel que se abre o se cierra se apunta en el .ini sin esperar a salir.
    unsigned int mask = 0;
    for (int i = 0; i < kModeAreaCount; ++i) {
        const bool* flag = areaFlag(static_cast<AreaEditor>(i));
        if (flag == nullptr || *flag) mask |= 1u << static_cast<unsigned int>(i);
    }
    if (mask != open_areas_mask_) {
        if (open_areas_mask_ != 0) ImGui::MarkIniSettingsDirty();
        open_areas_mask_ = mask;
    }

    const float height = barHeight() + 12.0f;
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
                                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking |
                                   ImGuiWindowFlags_NoNavFocus;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 6.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, theme::mode() == UiMode::Unity ? theme::kBg0 : theme::kBg1);
    const bool open = ImGui::BeginViewportSideBar("##modetoolbar", ImGui::GetMainViewport(), ImGuiDir_Up, height, flags);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
    if (open) {
        if (theme::mode() == UiMode::Unity) {
            drawUnityToolbar(height);
        } else {
            drawUnrealToolbar(height);
        }
    }
    ImGui::End();
}

void EditorApp::drawUnrealToolbar(float height) {
    const float top = ImGui::GetCursorPosY();
    const std::string save_tip = "Guardar lo que se edita (" + shortcuts::label(shortcuts::Action::SaveScene) + ")";
    if (barButton("##save", bl::Glyph::Save, nullptr, save_tip.c_str(), false)) saveActiveDocument();
    barSeparator();

    // El modo de la vista 3D (lo del estante de herramientas de Blender).
    const char* mode_name = "Selección";
    bl::Glyph mode_glyph = bl::Glyph::Select;
    if (stamp_mode_) {
        mode_name = "Estampar";
        mode_glyph = bl::Glyph::Stamp;
    } else if (paint_mode_) {
        mode_name = "Pintar prefabs";
        mode_glyph = bl::Glyph::Brush;
    } else if (show_modeling_window_) {
        mode_name = "Modelado";
        mode_glyph = bl::Glyph::Modeling;
    }
    barMenu("##mode", mode_glyph, mode_name, "Qué hace el clic en la vista 3D", [&] {
        const bool select = !stamp_mode_ && !paint_mode_ && !show_modeling_window_;
        if (ImGui::MenuItem("Selección", nullptr, select)) stamp_mode_ = paint_mode_ = show_modeling_window_ = false;
        if (ImGui::MenuItem("Estampar decals, charcos o humedad", "T", stamp_mode_)) {
            stamp_mode_ = !stamp_mode_;
            if (stamp_mode_) paint_mode_ = false;
        }
        if (ImGui::MenuItem("Pintar prefabs con un pincel", "B", paint_mode_)) {
            paint_mode_ = !paint_mode_;
            if (paint_mode_) {
                stamp_mode_ = false;
                show_paint_window_ = true;
            }
        }
        ImGui::MenuItem("Modelado poligonal", nullptr, &show_modeling_window_);
    });
    barSeparator();

    barMenu("##add", bl::Glyph::Plus, "Añadir", "Añadir algo a la escena", [&] { drawAddMenuItems(); });
    ImGui::SameLine(0.0f, 2.0f);
    barMenu("##blueprints", bl::Glyph::Blueprint, "Blueprints", "Crear o abrir un Blueprint de actor", [&] {
        if (ImGui::MenuItem("Nuevo Blueprint de actor...", nullptr, false, !playing())) {
            requestNewBlueprint({}, assets::AssetType::Unknown, {});
        }
        const ecs::Entity active = active_ ? world_.find(active_) : ecs::Entity{};
        const bool prefab = active.valid() && active.has<ecs::PrefabInstance>();
        if (ImGui::MenuItem("Editar el del objeto elegido", nullptr, false, prefab && !playing())) {
            openPrefabWorkspace(active.get<ecs::PrefabInstance>().prefab.uuid);
        }
    });
    ImGui::SameLine(0.0f, 2.0f);
    barMenu("##cinematics", bl::Glyph::Timeline, "Cinemática", "Secuencias y cámaras de cine", [&] {
        if (ImGui::MenuItem("Nueva secuencia")) {
            createCinematic(5);
            openArea(AreaEditor::Cinematic);
        }
        if (ImGui::MenuItem("Nueva cámara virtual")) createCinematic(0);
        ImGui::Separator();
        if (ImGui::MenuItem("Abrir el Secuenciador")) openArea(AreaEditor::Cinematic);
    });
    barSeparator();
    drawPlayControls(height, ImGui::GetCursorPosX());

    // A la derecha, los ajustes.
    const float width = barButtonWidth("Ajustes", true);
    ImGui::SameLine(std::max(ImGui::GetWindowWidth() - width - 8.0f, ImGui::GetCursorPosX()));
    ImGui::SetCursorPosY(top);
    barMenu("##settings", bl::Glyph::Gear, "Ajustes", "Ajustes del mundo, del render, del proyecto y del editor", [&] {
        if (ImGui::MenuItem("Ajustes del mundo")) openArea(AreaEditor::Environment);
        if (ImGui::MenuItem("Render")) openArea(AreaEditor::RenderSettings);
        if (ImGui::MenuItem("Física")) openArea(AreaEditor::Physics);
        ImGui::Separator();
        if (ImGui::MenuItem("Entrada del proyecto...")) show_input_actions_ = true;
        if (ImGui::MenuItem("Configuración del motor...")) show_engine_settings_ = true;
        if (ImGui::MenuItem("Preferencias del editor...")) ux().show_preferences = true;
        ImGui::Separator();
        drawUiModeMenu();
    });
}

void EditorApp::drawUnityToolbar(float height) {
    const float top = ImGui::GetCursorPosY();
    const std::string save_tip = "Guardar lo que se edita (" + shortcuts::label(shortcuts::Action::SaveScene) + ")";
    if (barButton("##save", bl::Glyph::Save, nullptr, save_tip.c_str(), false)) saveActiveDocument();
    ImGui::SameLine(0.0f, 4.0f);
    if (barButton("##store", bl::Glyph::Store, "Cramion Store", "Paquetes de assets y herramientas", false, show_package_manager_)) {
        show_package_manager_ = !show_package_manager_;
    }
    drawPlayControls(height);

    // A la derecha, las capas y las disposiciones.
    const float width = barButtonWidth("Capas", true) + 4.0f + barButtonWidth("Disposición", true);
    ImGui::SameLine(std::max(ImGui::GetWindowWidth() - width - 8.0f, ImGui::GetCursorPosX()));
    ImGui::SetCursorPosY(top);
    barMenu("##layers", bl::Glyph::Layers, "Capas", "Qué capas se ven en la vista Escena", [&] { drawLayerPreviewItems(); });
    ImGui::SameLine(0.0f, 4.0f);
    ImGui::SetCursorPosY(top);
    barMenu("##layout", bl::Glyph::View3D, "Disposición", "Dónde está cada ventana", [&] {
        if (ImGui::MenuItem("La de fábrica")) resetLayout();
        ImGui::Separator();
        drawLayoutsItems();
        ImGui::Separator();
        drawUiModeMenu();
    });
}

// Lo que Unreal y Unity tienen a la izquierda de la barra de estado.
void EditorApp::drawModeStatus() {
    if (theme::mode() == UiMode::Unity) {
        // La ultima linea de la Consola, con el color de su nivel.
        EditorLog::Level level = EditorLog::Level::Info;
        std::string text;
        {
            EditorLog& log = EditorLog::instance();
            const std::lock_guard<std::mutex> lock(log.mutex());
            if (!log.entries().empty()) {
                const EditorLog::Entry& last = log.entries().back();
                level = last.level;
                text = last.text.substr(0, 400);
            }
        }
        const float size = ImGui::GetFontSize();
        const float width = std::max(ImGui::GetWindowWidth() * 0.42f, 120.0f);
        const ImVec2 p = ImGui::GetCursorScreenPos();
        if (ImGui::InvisibleButton("##last_log", ImVec2(width, size + 2.0f))) openArea(AreaEditor::Console);
        ImGui::SetItemTooltip("%s", text.empty() ? "Abrir la Consola" : text.c_str());
        const ImU32 color = level == EditorLog::Level::Error     ? theme::kRedText
                            : level == EditorLog::Level::Warning ? theme::kYellow
                                                                 : theme::kTextDim;
        ImDrawList* draw = ImGui::GetWindowDrawList();
        bl::drawGlyph(draw, bl::Glyph::Console, ImVec2(p.x + size * 0.5f, p.y + size * 0.5f), size, color);
        draw->PushClipRect(p, ImVec2(p.x + width, p.y + size + 4.0f), true);
        draw->AddText(ImVec2(p.x + size + 6.0f, p.y), color, text.c_str());
        draw->PopClipRect();
        return;
    }
    // Unreal: el cajon de contenido (Ctrl+Espacio) y el registro.
    const WorkspaceKind kind = activeWorkspaceKind();
    if (kind != WorkspaceKind::Scene && kind != WorkspaceKind::Prefab) {
        ImGui::Dummy(ImVec2(1.0f, 1.0f));
        return;
    }
    const ImGuiIO& io = ImGui::GetIO();
    const bool drawer_key = io.KeyCtrl && !io.WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Space, false);
    if (statusButton("##drawer", bl::Glyph::FileBrowser, "Cajón de contenido", areaVisible(AreaEditor::Project),
                     "Abrir o cerrar el Navegador de contenido (Ctrl+Espacio)") ||
        drawer_key) {
        toggleArea(AreaEditor::Project);
    }
    ImGui::SameLine(0.0f, 4.0f);
    if (statusButton("##output", bl::Glyph::Console, "Registro de salida", areaVisible(AreaEditor::Console),
                     "Abrir o cerrar el Registro de salida")) {
        toggleArea(AreaEditor::Console);
    }
}

void EditorApp::drawAssetsMenuItems() {
    const std::filesystem::path folder = current_folder_.empty() ? project_.assetsFolder() : current_folder_;
    if (ImGui::BeginMenu("Crear")) {
        drawCreateAssetItems(folder);
        ImGui::EndMenu();
    }
    if (ImGui::MenuItem("Importar...")) {
        const auto files = dialogs::openFiles(
            window_.handle(),
            L"Modelos, cielos, imagenes y audio\0*.obj;*.fbx;*.gltf;*.glb;*.dae;*.hdr;*.png;*.jpg;*.jpeg;*.tga;*.wav;*.ogg;*.mp3\0Todos\0*.*\0");
        startImport(files, folder);
    }
    if (ImGui::MenuItem("Exportar carpeta como paquete...")) {
        show_package_manager_ = true;
        packageOpenExport();
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Ver en el Explorador")) sys::revealInFileManager(folder);
    if (ImGui::MenuItem("Actualizar")) refreshDatabase();
    ImGui::Separator();
    if (ImGui::MenuItem("Cramion Store")) show_package_manager_ = true;
}

void EditorApp::saveActiveDocument() {
    const Workspace* ws = findWorkspace(active_workspace_);
    switch (activeWorkspaceKind()) {
        case WorkspaceKind::Blueprint:
            if (BlueprintEditorState* blueprint = activeBlueprint()) blueprint->save_requested = true;
            return;
        case WorkspaceKind::Graph:
            if (ws != nullptr) saveGraphDoc(ws->graph);
            return;
        case WorkspaceKind::StateMachine: saveStateMachineEditor(); return;
        case WorkspaceKind::Script:
            for (ScriptTab& tab : script_tabs_) {
                if (ws != nullptr && tab.path == ws->path) saveScript(tab);
            }
            return;
        default: saveScene(); return;
    }
}

// -----------------------------------------------------------------------------
// Elegir el modo
// -----------------------------------------------------------------------------

void EditorApp::drawUiModeMenu() {
    if (!ImGui::BeginMenu("Modo de la interfaz")) return;
    for (int i = 0; i < kUiModeCount; ++i) {
        const UiMode mode = static_cast<UiMode>(i);
        if (ImGui::MenuItem(uiModeName(mode), nullptr, mode == theme::mode())) requestUiMode(mode);
        ImGui::SetItemTooltip("%s", modeSummary(mode));
    }
    ImGui::Separator();
    ImGui::TextDisabled("Pregunta, guarda todo y reinicia el editor.");
    ImGui::EndMenu();
}

// Editar > Preferencias > Interfaz: los tres, con un dibujo de cada uno.
void EditorApp::drawUiModeCards() {
    const float gap = ImGui::GetStyle().ItemSpacing.x * 1.5f;
    const float avail = ImGui::GetContentRegionAvail().x;
    const float width = std::floor(std::clamp((avail - gap * 2.0f) / 3.0f, 120.0f, 260.0f));
    const float art = std::floor(width * 0.62f);
    const float line = ImGui::GetTextLineHeight();
    const float note = theme::smallFontSize();
    const float pad = 8.0f;
    ImFont* font = ImGui::GetFont();
    float text_height = 0.0f;
    for (int i = 0; i < kUiModeCount; ++i) {
        text_height = std::max(text_height, font->CalcTextSizeA(note, FLT_MAX, width - pad * 2.0f,
                                                                modeSummary(static_cast<UiMode>(i))).y);
    }
    const float height = std::floor(art + pad + line + 4.0f + text_height + pad);
    for (int i = 0; i < kUiModeCount; ++i) {
        const UiMode mode = static_cast<UiMode>(i);
        const bool current = mode == theme::mode();
        if (i > 0) ImGui::SameLine(0.0f, gap);
        ImGui::PushID(i);
        const ImVec2 a = ImGui::GetCursorScreenPos();
        const ImVec2 b(a.x + width, a.y + height);
        const bool pressed = ImGui::InvisibleButton("##ui_mode", ImVec2(width, height));
        const bool hovered = ImGui::IsItemHovered();
        if (hovered && !current) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(a, b, hovered ? theme::kBg3 : theme::kBg2, 5.0f);
        drawModePreview(draw, ImVec2(a.x + 4.0f, a.y + 4.0f), ImVec2(b.x - 4.0f, a.y + art), mode);
        const float y = a.y + art + pad;
        draw->AddText(theme::boldFont() != nullptr ? theme::boldFont() : font, ImGui::GetFontSize(), ImVec2(a.x + pad, y),
                      theme::kText, uiModeName(mode));
        if (current) {
            const char* badge = "En uso";
            const float w = font->CalcTextSizeA(note, FLT_MAX, 0.0f, badge).x;
            draw->AddText(font, note, ImVec2(b.x - pad - w, y + (line - note) * 0.5f), theme::kAccentHover, badge);
        }
        draw->AddText(font, note, ImVec2(a.x + pad, y + line + 4.0f), theme::kTextDim, modeSummary(mode), nullptr,
                      width - pad * 2.0f);
        draw->AddRect(a, b, current ? theme::kAccent : (hovered ? theme::kBg5 : theme::kBorder), 5.0f, 0, current ? 2.0f : 1.0f);
        ImGui::PopID();
        if (pressed) requestUiMode(mode);
    }
    theme::smallText(theme::kTextDim, "Al elegir otro, el editor pregunta, guarda todo y se reinicia. Cada modo recuerda sus ventanas.");
}

void EditorApp::requestUiMode(UiMode mode) {
    if (mode == theme::mode()) {
        // El de ahora (abierto con --ui-mode): se queda tambien para la proxima.
        if (prefs::current().ui_mode != mode) {
            prefs::current().ui_mode = mode;
            prefs::save();
        }
        return;
    }
    ui_mode_target_ = mode;
    ui_mode_ask_ = true;
    ui_mode_error_.clear();
}

std::string EditorApp::uiModeBlocker() const {
    if (projectLoading() || sceneLoading()) return "Se está cargando la escena: espera a que termine.";
    if (cpp_scripts_.compiling()) return "Se están compilando los scripts: espera a que terminen.";
    if (export_job_) return "Se está exportando el juego: espera a que termine.";
    if (datapack_job_) return "Se está exportando un DataPack: espera a que termine.";
    if (!imports_.empty()) return "Se están importando archivos: espera a que terminen.";
    return {};
}

void EditorApp::drawUiModeDialog() {
    const ImVec2 center = ImGui::GetMainViewport()->GetCenter();
    const float wrap = std::floor(ImGui::GetFontSize() * 30.0f);

    // El modo elegido no llego a abrirse la ultima vez (startUiMode).
    constexpr const char* kFellBack = "La interfaz ha vuelto a la de Blender###cramion_modo_fallo";
    if (g_fell_back) {
        g_fell_back = false;
        ImGui::OpenPopup(kFellBack);
    }
    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal(kFellBack, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::PushTextWrapPos(wrap);
        ImGui::Text("El editor se cerró mientras abría la interfaz de %s, así que esta vez ha arrancado con la de Blender.",
                    uiModeName(g_failed_mode));
        ImGui::TextUnformatted("Puedes volver a elegirla en Ventana > Modo de la interfaz.");
        ImGui::PopTextWrapPos();
        ImGui::Spacing();
        if (theme::primaryButton("Entendido") || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    constexpr const char* kPopup = "Cambiar el modo de la interfaz###cramion_modo_interfaz";
    if (ui_mode_ask_) {
        ui_mode_ask_ = false;
        ImGui::OpenPopup(kPopup);
    }
    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal(kPopup, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    const char* name = uiModeName(ui_mode_target_);
    ImGui::PushTextWrapPos(wrap);
    theme::boldText(("¿Cambiar a la interfaz de " + std::string(name) + "?").c_str());
    ImGui::Spacing();
    if (has_project_) {
        ImGui::Text("El editor guarda todo, se cierra y se vuelve a abrir en la misma escena, con las ventanas de %s.", name);
        std::vector<std::string> items = unsavedWorkSummary();
        if (graphDoc(GraphKind::VisualScript).dirty) items.emplace_back("El Visual Script abierto");
        if (multiplay_.running()) items.emplace_back("Se cierran los jugadores de Jugar en red");
        ImGui::Spacing();
        if (items.empty()) {
            ImGui::TextDisabled("No hay nada sin guardar.");
        } else {
            ImGui::TextUnformatted("Antes de cerrar:");
            for (const std::string& item : items) ImGui::BulletText("%s", item.c_str());
        }
    } else {
        ImGui::Text("El editor se cierra y se vuelve a abrir con las ventanas de %s.", name);
    }
    const std::string blocker = uiModeBlocker();
    if (!blocker.empty()) {
        ImGui::Spacing();
        ImGui::TextColored(theme::vec(theme::kYellow), "%s", blocker.c_str());
    }
    if (!ui_mode_error_.empty()) {
        ImGui::Spacing();
        ImGui::TextColored(theme::vec(theme::kRedText), "%s", ui_mode_error_.c_str());
    }
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    ImGui::BeginDisabled(!blocker.empty());
    if (theme::primaryButton(has_project_ ? "Guardar todo y reiniciar" : "Reiniciar")) {
        std::string error;
        if (restartInUiMode(ui_mode_target_, &error)) {
            ImGui::CloseCurrentPopup();
        } else {
            ui_mode_error_ = "No se ha cambiado: " + error + ".";
            std::cerr << "[Editor] " << ui_mode_error_ << "\n";
        }
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Cancelar") || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

// Guarda todo, apunta el modo y abre otro editor en el mismo sitio; este se
// cierra. Si algo falla no cambia nada: el editor sigue como estaba.
bool EditorApp::restartInUiMode(UiMode mode, std::string* error) {
    const auto fail = [&](const std::string& what) {
        if (error != nullptr) *error = what;
        return false;
    };
    if (multiplay_.running()) multiplay_.stop();
    std::string save_error;
    if (!saveEverythingForUpdate(&save_error)) return fail("no se pudo guardar todo (" + save_error + ")");

    // Las ventanas del otro modo son las suyas; lo demas que guarda el .ini
    // (rejilla, camaras, tablas...) va con el usuario.
    if (const char* ini = ImGui::GetIO().IniFilename; ini != nullptr) {
        const std::filesystem::path target = std::filesystem::path(ini).parent_path() / uiModeIniFile(mode);
        std::size_t size = 0;
        const char* now = ImGui::SaveIniSettingsToMemory(&size);
        if (!writeFile(target, prefs::iniForMode(std::string_view(now, size), readFile(target)))) {
            return fail("no se pudo escribir " + dialogs::utf8(target));
        }
    }
    const UiMode previous = prefs::current().ui_mode;
    prefs::current().ui_mode = mode;
    if (!prefs::save()) {
        prefs::current().ui_mode = previous;
        return fail("no se pudieron guardar las preferencias");
    }

    std::vector<std::string> options = {"--ui-mode", uiModeId(mode), "--wait-pid", std::to_string(currentProcess())};
    if (has_project_ && !scene_path_.empty()) {
        options.emplace_back("--scene");
        options.push_back(world_.sceneUuid().toString());
        const scene::Camera& camera = scene_.camera();
        const ecs::DVec3 p = world_.absolute(camera.position());
        const core::Vec3 f = camera.forward();
        char text[160];
        std::snprintf(text, sizeof(text), "%.3f,%.3f,%.3f,%.5f,%.5f", p.x, p.y, p.z,
                      static_cast<double>(std::atan2(f.z, f.x)), static_cast<double>(std::asin(std::clamp(f.y, -1.0f, 1.0f))));
        options.emplace_back("--camera");
        options.emplace_back(text);
    }
#if defined(_WIN32)
    wchar_t exe[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring args;
    if (has_project_) args = update::quoteArgument(project_.file.wstring());
    for (const std::string& option : options) {
        if (!args.empty()) args += L" ";
        args += update::quoteArgument(update::widen(option));
    }
    const bool launched = update::launch(std::filesystem::path(exe), args) != 0;
#else
    std::vector<std::string> args;
    if (has_project_) {
        const std::u8string project = project_.file.u8string();
        args.emplace_back(project.begin(), project.end());
    }
    args.insert(args.end(), options.begin(), options.end());
    const bool launched = sys::spawnDetached(sys::executablePath(), args) != 0;
#endif
    if (!launched) {
        prefs::current().ui_mode = previous;
        prefs::save();
        return fail("no se pudo volver a abrir el editor");
    }
    std::cout << "[Editor] Interfaz " << uiModeName(mode) << ": se reabre el editor\n";
    quit_ = true;
    return true;
}

}  // namespace cramion::editor
