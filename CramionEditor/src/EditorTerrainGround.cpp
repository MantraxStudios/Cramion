// La biblioteca de suelos en el editor (terrain/GroundLibrary.h): la seccion
// "Suelo" del generador de terreno (un juego de ocho capas con sus dos versiones,
// y cada una cambiable por otra foto) y el boton "Biblioteca..." de las capas de
// un terreno en el inspector.

#include "EditorApp.h"

#include "Dialogs.h"
#include "SystemUtil.h"

#include <CramionCore/terrain/GroundLibrary.h>

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <string>

namespace cramion::editor {

namespace {

constexpr const char* kGroundFolder = "Terrains/Suelos";  // en el proyecto

// Donde pone el generador cada capa (terrain::kGenLayer*).
struct LayerPlace {
    const char* name;
    const char* help;
};
constexpr std::array<LayerPlace, 8> kPlaces = {{{"Llanos", "Lo que cubre casi todo el mapa. Sobre ella crece la hierba en 3D."},
                                                {"Corros", "Manchas en lo seco y lo alto (Reparto de las capas > Segunda capa)."},
                                                {"Laderas", "Cuestas cerca de la roca y claros. También la pintan los caminos y las casas."},
                                                {"Paredes", "Donde la pendiente pasa de \"Roca desde\"."},
                                                {"Playa", "La franja sobre el mar y su fondo."},
                                                {"Pedreras", "Al pie de las paredes y en el lecho de los ríos."},
                                                {"Cumbres", "Por encima de \"Nieve desde\"."},
                                                {"Orillas", "Junto a ríos y lagos o, con \"Arena mojada en la orilla\", la que moja el mar."}}};

}  // namespace

std::filesystem::path EditorApp::groundLibrary() const {
    std::error_code ec;
    const std::filesystem::path installed = sys::executableDir() / "suelos";
    if (std::filesystem::exists(installed / "FUENTES.txt", ec)) return installed;
#ifdef CRAMION_EDITOR_GROUND_SOURCE
    const std::filesystem::path source = CRAMION_EDITOR_GROUND_SOURCE;
    if (std::filesystem::exists(source / "FUENTES.txt", ec)) return source;
#endif
    return {};
}

void EditorApp::chooseGroundSet(const terrain::GroundSet& set) {
    terrain_gen_ground_ = set;
    terrain_gen_.dry_grass = set.dry;
    terrain_gen_.wet_shore = set.wet_shore;
    terrain_gen_grass_ = set.grass;
}

void EditorApp::drawTerrainGroundSection() {
    const std::filesystem::path library = groundLibrary();
    if (library.empty()) {
        ImGui::TextWrapped("Este editor va sin la biblioteca de fotos (carpeta \"suelos\", junto a CramionEditor): se usan las "
                           "texturas generadas.");
    }
    // --- Juegos: una foto de cada uno, tres por fila ---
    const float gap = ImGui::GetStyle().ItemSpacing.x;
    const float width = std::max((ImGui::GetContentRegionAvail().x - gap * 2.0f) / 3.0f, 60.0f);
    const ImVec2 size(width, width * 0.5625f);
    int shown = 0;
    for (const terrain::GroundSet& set : terrain::groundSets()) {
        if (shown++ % 3 != 0) ImGui::SameLine();
        ImGui::PushID(set.id.c_str());
        ImGui::BeginGroup();
        const bool chosen = terrain_gen_ground_.id == set.id;
        const ImVec2 at = ImGui::GetCursorScreenPos();
        if (ImGui::InvisibleButton("juego", size)) chooseGroundSet(set);
        const bool hovered = ImGui::IsItemHovered();
        ImGui::SetItemTooltip("%s", set.help.c_str());
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const ImVec2 end(at.x + size.x, at.y + size.y);
        const ImTextureID picture =
            library.empty() ? ImTextureID{} : imgui_.thumbnail(library / "miniaturas" / ("juego_" + set.id + ".jpg"));
        if (picture != ImTextureID{}) {
            draw->AddImageRounded(picture, at, end, ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), IM_COL32_WHITE, 4.0f);
        } else {
            // Sin foto: los colores de sus capas.
            const float step = size.x / 8.0f;
            for (std::size_t l = 0; l < set.layers.size(); ++l) {
                const terrain::GroundMaterial* m = terrain::findGroundMaterial(set.layers[l].first);
                const core::Vec3 c = m != nullptr ? m->color : core::Vec3{0.5f, 0.5f, 0.5f};
                draw->AddRectFilled(ImVec2(at.x + step * static_cast<float>(l), at.y), ImVec2(at.x + step * static_cast<float>(l + 1), end.y),
                                    ImGui::ColorConvertFloat4ToU32(ImVec4(c.x, c.y, c.z, 1.0f)));
            }
        }
        if (chosen || hovered) {
            draw->AddRect(at, end, ImGui::GetColorU32(chosen ? ImGuiCol_CheckMark : ImGuiCol_ButtonHovered), 4.0f, 0, chosen ? 2.5f : 1.5f);
        }
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + size.x);
        ImGui::TextUnformatted(set.name.c_str());
        ImGui::PopTextWrapPos();
        ImGui::EndGroup();
        ImGui::PopID();
    }
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextDisabled("%s", terrain_gen_ground_.help.c_str());
    ImGui::PopTextWrapPos();

    // --- Sus capas ---
    if (!ImGui::TreeNodeEx("Capas del juego", ImGuiTreeNodeFlags_SpanAvailWidth)) return;
    ImGui::TextWrapped("Cada capa alterna dos fotos por zonas. Cambia cualquiera por otra de la biblioteca.");
    const auto photo = [&](const char* id) {
        return library.empty() || id == nullptr || *id == '\0'
                   ? ImTextureID{}
                   : imgui_.thumbnail(library / "miniaturas" / (std::string(id) + ".jpg"));
    };
    const float side = ImGui::GetFrameHeight() * 2.0f + ImGui::GetStyle().ItemSpacing.y;
    const auto materialCombo = [&](const char* label, std::string& id, bool optional) {
        const terrain::GroundMaterial* current = terrain::findGroundMaterial(id);
        bool changed = false;
        if (!ImGui::BeginCombo(label, current != nullptr ? current->name : "(ninguna)", ImGuiComboFlags_HeightLarge)) return false;
        if (optional && ImGui::Selectable("(ninguna)", id.empty())) {
            id.clear();
            changed = true;
        }
        const char* group = "";
        const float row = ImGui::GetFrameHeight() * 1.4f;
        ImGui::PushStyleVar(ImGuiStyleVar_SelectableTextAlign, ImVec2(0.0f, 0.5f));  // (centrado con su foto)
        for (const terrain::GroundMaterial& m : terrain::groundMaterials()) {
            if (std::strcmp(group, m.group) != 0) {
                group = m.group;
                ImGui::SeparatorText(group);
            }
            ImGui::PushID(m.id);
            if (const ImTextureID t = photo(m.id); t != ImTextureID{}) {
                ImGui::Image(t, ImVec2(row, row));
                ImGui::SameLine();
            }
            if (ImGui::Selectable(m.name, id == m.id, 0, ImVec2(0.0f, row))) {
                id = m.id;
                changed = true;
            }
            ImGui::PopID();
        }
        ImGui::PopStyleVar();
        ImGui::EndCombo();
        return changed;
    };
    for (std::size_t i = 0; i < terrain_gen_ground_.layers.size(); ++i) {
        terrain::GroundLayerPick& pick = terrain_gen_ground_.layers[i];
        ImGui::PushID(static_cast<int>(i));
        ImGui::Separator();
        for (const std::string* id : {&pick.first, &pick.second}) {
            if (const ImTextureID t = photo(id->c_str()); t != ImTextureID{}) {
                ImGui::Image(t, ImVec2(side, side));
            } else {
                const terrain::GroundMaterial* m = terrain::findGroundMaterial(*id);
                const core::Vec3 c = m != nullptr ? m->color : core::Vec3{0.15f, 0.15f, 0.15f};
                ImGui::PushID(id);
                ImGui::ColorButton("##c", ImVec4(c.x, c.y, c.z, 1.0f), ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoPicker, ImVec2(side, side));
                ImGui::PopID();
            }
            ImGui::SameLine();
        }
        ImGui::BeginGroup();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(kPlaces[i].name);
        ImGui::SetItemTooltip("%s", kPlaces[i].help);
        ImGui::SameLine(ImGui::GetFontSize() * 6.0f);
        ImGui::SetNextItemWidth(-1.0f);
        if (materialCombo("##primera", pick.first, false)) {
            // El nombre de la capa, el del material: de el sale si arde y si la pintan los caminos.
            if (const terrain::GroundMaterial* m = terrain::findGroundMaterial(pick.first)) pick.name = m->name;
            pick.tint = core::Vec3{1.0f, 1.0f, 1.0f};
        }
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.62f);
        materialCombo("##segunda", pick.second, true);
        ImGui::SetItemTooltip("Segunda versión: se alterna con la primera por zonas.");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(-1.0f);
        int percent = static_cast<int>(pick.amount * 100.0f + 0.5f);
        ImGui::BeginDisabled(pick.second.empty());
        if (ImGui::SliderInt("##parte", &percent, 0, 100, "%d%%")) pick.amount = static_cast<float>(percent) / 100.0f;
        ImGui::SetItemTooltip("Parte de la capa con la segunda versión.");
        ImGui::EndDisabled();
        ImGui::EndGroup();
        ImGui::PopID();
    }
    ImGui::Separator();
    if (ImGui::Button("Volver a las del juego", ImVec2(-1.0f, 0.0f))) {
        if (const terrain::GroundSet* set = terrain::findGroundSet(terrain_gen_ground_.id)) terrain_gen_ground_ = *set;
    }
    ImGui::TreePop();
}

bool EditorApp::drawGroundMaterialMenu(terrain::TerrainLayer& layer) {
    const std::filesystem::path library = groundLibrary();
    ImGui::BeginDisabled(library.empty() || !has_project_);
    if (ImGui::Button("Biblioteca...", ImVec2(ImGui::GetContentRegionAvail().x, 0.0f))) ImGui::OpenPopup("suelos");
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("Pone una foto de la biblioteca de suelos: color, relieve, rugosidad y su tamaño real.");
    bool changed = false;
    if (!ImGui::BeginPopup("suelos")) return false;
    static bool second = false;
    ImGui::Checkbox("Como segunda versión", &second);
    ImGui::SetItemTooltip("La capa alterna por zonas la foto que ya tiene con la que elijas.");
    const char* group = "";
    int column = 0;
    const float side = ImGui::GetFrameHeight() * 2.6f;
    for (const terrain::GroundMaterial& m : terrain::groundMaterials()) {
        if (std::strcmp(group, m.group) != 0) {
            group = m.group;
            column = 0;
            ImGui::SeparatorText(group);
        }
        if (column++ % 6 != 0) ImGui::SameLine();
        ImGui::PushID(m.id);
        const ImTextureID t = imgui_.thumbnail(library / "miniaturas" / (std::string(m.id) + ".jpg"));
        const bool clicked = t != ImTextureID{} ? ImGui::ImageButton("##foto", t, ImVec2(side, side)) : ImGui::Button(m.name, ImVec2(side, side));
        ImGui::SetItemTooltip("%s (%.1f m)", m.name, m.tiling);
        if (clicked) {
            if (terrain::copyGroundMaterial(m, dialogs::utf8(library), dialogs::utf8(project_.assetsFolder() / kGroundFolder))) {
                terrain::applyGroundMaterial(layer, m, kGroundFolder, second);
                if (!second) layer.tint = core::Vec3{1.0f, 1.0f, 1.0f};
                refreshDatabase();
                changed = true;
                ImGui::CloseCurrentPopup();
            } else {
                pushToast("No se pudo copiar la foto del suelo", m.name, 3);
            }
        }
        ImGui::PopID();
    }
    ImGui::EndPopup();
    return changed;
}

}  // namespace cramion::editor
