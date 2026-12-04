// Jugar en red desde el editor (EditorMultiPlay.h): el lanzamiento con lo del
// editor (proyecto, escena guardada, scripts de C++ ya compilados) y sus
// opciones en el desplegable de Play.

#include "EditorApp.h"
#include "EditorMultiPlay.h"
#include "SystemUtil.h"

#include <imgui.h>
#include <imgui_internal.h>  // MarkIniSettingsDirty

#include <algorithm>
#include <iostream>

namespace cramion::editor {

void EditorApp::startMultiPlay() {
    // Lo que waitCppCompileBeforePlay compilo para este Play ya esta en la DLL.
    cpp_play_wait_ = CppPlayWait::None;
    if (scene_path_.empty()) {
        pushToast("Jugar en red", "Guarda la escena primero: el servidor y los jugadores la leen del disco", 2);
        return;
    }
    // Los procesos leen la escena del disco: con cambios, se guarda antes (como Ctrl+S).
    if (dirty_) {
        if (!saveScene()) {
            pushToast("Jugar en red", "No se pudo guardar la escena", 3);
            return;
        }
        std::cout << "[Red] Escena guardada para el servidor y los jugadores\n";
    }
    MultiPlayLaunch launch;
    launch.bin_folder = sys::executableDir();
    launch.project = project_.folder;
    {
        // La escena relativa a Assets (como --scene de CramionServer y de game.ini).
        const std::filesystem::path relative = scene_path_.lexically_relative(project_.assetsFolder());
        const std::filesystem::path chosen =
            !relative.empty() && relative.begin() != relative.end() && *relative.begin() != ".." ? relative : scene_path_;
        const std::u8string text = chosen.generic_u8string();
        launch.scene.assign(text.begin(), text.end());
    }
    if (!cpp_scripts_.dll().empty()) launch.scripts_dll = cpp_scripts_.dll();
    launch.log_folder = project_.libraryFolder() / "MultiPlay";
#if defined(_WIN32)
    launch.area = multiPlayTileArea(window_.handle());
#else
    launch.area = multiPlayTileArea(nullptr);
#endif
    std::string error;
    if (!multiplay_.start(launch, &error)) {
        pushToast("Jugar en red", error, 3);
        return;
    }
    pushToast("Jugar en red", "Servidor arrancando; los jugadores entran cuando tenga la escena lista", 0);
}

void EditorApp::drawMultiPlayOptions() {
    ImGui::Separator();
    ImGui::TextDisabled("Jugar en red");
    MultiPlayOptions& o = multiplay_.options();
    ImGui::Checkbox("Servidor dedicado + jugadores", &o.enabled);
    ImGui::SetItemTooltip(
        "Play lanza CramionServer y los jugadores (CramionPlayer) en procesos aparte con este proyecto y la escena "
        "guardada; las ventanas se reparten sin quitar el foco. Se apaga al cerrar el editor.");
    ImGui::BeginDisabled(!o.enabled);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8.0f);
    if (ImGui::SliderInt("Jugadores", &o.clients, 1, 8)) ImGui::MarkIniSettingsDirty();
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8.0f);
    if (ImGui::InputInt("Puerto", &o.port, 1, 100)) {
        o.port = std::clamp(o.port, 1, 65535);
        ImGui::MarkIniSettingsDirty();
    }
    if (ImGui::Checkbox("Sonido solo en el jugador 1", &o.sound_first_only)) ImGui::MarkIniSettingsDirty();
    ImGui::EndDisabled();
    if (multiplay_.running() || !multiplay_.status().empty()) {
        ImGui::TextWrapped("%s", multiplay_.status().c_str());
    }
    if (multiplay_.running()) {
        if (ImGui::Button("Parar servidor y jugadores")) multiplay_.stop();
        ImGui::SameLine();
    }
    if (!multiplay_.serverLog().empty() && ImGui::Button("Registro del servidor")) {
        sys::openWithSystem(multiplay_.serverLog());
    }
}

}  // namespace cramion::editor
