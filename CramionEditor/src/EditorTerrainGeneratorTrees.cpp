// Generador de terreno: que arboles planta. Una mezcla hecha (bosque mixto, monte
// mediterraneo, ribera...) o las tres especies a mano, cada una con su peso y su
// interruptor. Lo demas del generador, en EditorTerrainGenerator.cpp.

#include "EditorApp.h"

#include <CramionFX/asset/TreeGenerator.h>

#include <imgui.h>

#include <algorithm>
#include <array>
#include <string_view>

namespace cramion::editor {
namespace {

using asset::TreeKind;

struct TreeMix {
    const char* id;    // para el MCP
    const char* name;
    std::array<TreeKind, 3> species;
    std::array<float, 3> weight;
};

// La primera es la de siempre.
constexpr std::array<TreeMix, 7> kMixes = {{
    {"mixto", "Bosque mixto", {TreeKind::Pine, TreeKind::Oak, TreeKind::Birch}, {0.5f, 0.3f, 0.2f}},
    {"montana", "Alta montaña", {TreeKind::Fir, TreeKind::Pine, TreeKind::Birch}, {0.6f, 0.3f, 0.1f}},
    {"mediterraneo", "Monte mediterráneo", {TreeKind::HolmOak, TreeKind::StonePine, TreeKind::Olive}, {0.5f, 0.3f, 0.2f}},
    {"ribera", "Ribera", {TreeKind::Poplar, TreeKind::Willow, TreeKind::Birch}, {0.45f, 0.35f, 0.2f}},
    {"huerta", "Colinas con cipreses", {TreeKind::Olive, TreeKind::Cypress, TreeKind::Oak}, {0.5f, 0.3f, 0.2f}},
    {"costa", "Costa cálida", {TreeKind::Palm, TreeKind::StonePine, TreeKind::Olive}, {0.55f, 0.3f, 0.15f}},
    {"seco", "Tierra quemada", {TreeKind::Dead, TreeKind::HolmOak, TreeKind::Pine}, {0.75f, 0.15f, 0.1f}},
}};

}  // namespace

bool EditorApp::setTerrainGenTreeMix(std::string_view id) {
    for (std::size_t i = 0; i < kMixes.size(); ++i) {
        if (id != kMixes[i].id) continue;
        terrain_gen_tree_kinds_.mix = static_cast<int>(i);
        for (std::size_t s = 0; s < 3; ++s) {
            terrain_gen_tree_kinds_.species[s] = static_cast<int>(kMixes[i].species[s]);
            terrain_gen_tree_kinds_.weight[s] = kMixes[i].weight[s];
            terrain_gen_tree_kinds_.on[s] = true;
        }
        return true;
    }
    return false;
}

void EditorApp::drawTerrainGenTrees() {
    TerrainGenTrees& t = terrain_gen_tree_kinds_;
    const bool custom = t.mix < 0 || t.mix >= static_cast<int>(kMixes.size());
    ImGui::SetNextItemWidth(-150.0f);
    if (ImGui::BeginCombo("Mezcla de árboles", custom ? "A medida" : kMixes[static_cast<std::size_t>(t.mix)].name)) {
        for (const TreeMix& mix : kMixes) {
            if (ImGui::Selectable(mix.name)) setTerrainGenTreeMix(mix.id);
        }
        if (ImGui::Selectable("A medida", custom)) t.mix = -1;
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("Tres especies y cuánto hay de cada una. Se puede cambiar después en el componente Vegetación.");
    if (t.mix < 0) {
        for (std::size_t s = 0; s < 3; ++s) {
            ImGui::PushID(static_cast<int>(s));
            ImGui::Checkbox("##planta", &t.on[s]);
            ImGui::SetItemTooltip("Plantar esta especie");
            ImGui::SameLine();
            ImGui::BeginDisabled(!t.on[s]);
            ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.45f);
            const auto kind = static_cast<TreeKind>(std::clamp(t.species[s], 0, asset::kTreeKindCount - 1));
            if (ImGui::BeginCombo("##especie", asset::treeKindName(kind))) {
                for (int k = 0; k < asset::kTreeKindCount; ++k) {
                    if (ImGui::Selectable(asset::treeKindName(static_cast<TreeKind>(k)), k == t.species[s])) t.species[s] = k;
                }
                ImGui::EndCombo();
            }
            ImGui::SameLine();
            ImGui::SetNextItemWidth(-150.0f);
            ImGui::SliderFloat("Peso", &t.weight[s], 0.0f, 1.0f, "%.2f");
            ImGui::EndDisabled();
            ImGui::PopID();
        }
    }
    ImGui::Checkbox("Árboles realistas", &t.realistic);
    ImGui::SetItemTooltip("Hojas y cortezas de foto y árboles distintos. Apagado: los clásicos.");
}

void EditorApp::applyTerrainGenTrees(foliage::Foliage& forest) const {
    const TerrainGenTrees& t = terrain_gen_tree_kinds_;
    forest.species1 = t.species[0];
    forest.species2 = t.species[1];
    forest.species3 = t.species[2];
    forest.pine = t.weight[0];
    forest.oak = t.weight[1];
    forest.birch = t.weight[2];
    forest.species1_on = t.on[0];
    forest.species2_on = t.on[1];
    forest.species3_on = t.on[2];
    forest.look = static_cast<int>(t.realistic ? asset::TreeLook::Realistic : asset::TreeLook::Classic);
}

}  // namespace cramion::editor
