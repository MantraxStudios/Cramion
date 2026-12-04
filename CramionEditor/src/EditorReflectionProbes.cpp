// Sondas de reflexion colocadas en el editor (componente ReflectionProbeBox,
// CramionCore/lighting/ReflectionProbes.h): el estado del horneado y los
// botones Hornear del Inspector, el gizmo de la caja de influencia en la vista
// Escena y las herramientas MCP bake_reflection_probes y reflection_probes.
// El horneado espera a la GPU (una sonda son seis caras y su prefiltrado: unas
// decenas de ms) y guarda <escena>.crrefl.

#include "EditorApp.h"

#include <CramionCore/lighting/ReflectionProbes.h>

#include <imgui.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <string>

namespace cramion::editor {

using nlohmann::json;

namespace {

using lighting::bakedCubeOf;

// Caja de la sonda: azul claro horneada, naranja si se movio desde el
// horneado (hay que volver a hornearla), gris sin hornear.
constexpr ImU32 kProbeColor = IM_COL32(120, 220, 255, 255);
constexpr ImU32 kProbeStaleColor = IM_COL32(255, 180, 70, 255);
constexpr ImU32 kProbeUnbakedColor = IM_COL32(170, 170, 170, 255);

json probeJson(const lighting::ReflectionProbeStatus& p) {
    return json{{"entity", p.entity.toString()},
                {"name", p.name},
                {"active", p.active},
                {"position", {p.position.x, p.position.y, p.position.z}},
                {"size", {p.probe.size.x, p.probe.size.y, p.probe.size.z}},
                {"blend_distance", p.probe.blend_distance},
                {"priority", p.probe.priority},
                {"intensity", p.probe.intensity},
                {"box_projection", p.probe.box_projection},
                {"baked", p.baked},
                {"stale", p.stale()},
                {"moved_since_bake", p.moved_since_bake}};
}

}  // namespace

void EditorApp::drawReflectionProbeInspector(ecs::Entity entity) {
    if (!renderer_.placedProbesSupported()) {
        ImGui::TextDisabled("Esta GPU no usa sondas colocadas (sin arrays de cubos).");
        return;
    }
    const gfx::BakedReflectionCube* cube = bakedCubeOf(renderer_, entity.uuid());
    if (cube == nullptr) {
        ImGui::TextDisabled("Sin hornear: no cambia nada hasta hornearla.");
    } else {
        const float moved = core::length(entity.worldPosition() - cube->position);
        if (moved > lighting::kReflectionProbeMovedLimit) {
            ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.3f, 1.0f), "Horneada en otro sitio (%.2f m): vuelve a hornearla.",
                               moved);
        } else {
            ImGui::TextDisabled("Horneada (%u px, %u niveles).", cube->size, cube->mips);
        }
    }
    if (!renderer_.placedProbesEnabled()) ImGui::TextDisabled("Apagadas con render.probe.Placed = 0.");
    // Modo compatible (Vulkan 1.0): se usan (una por frame), pero no se hornean.
    if (renderer_.device().compatMode()) {
        ImGui::TextDisabled("Modo compatible: una sonda por frame; se hornean en un PC con Vulkan 1.3.");
        return;
    }

    const auto bake = [&](std::vector<Uuid> only) {
        if (playing()) {
            pushToast("Sal de Play para hornear", "En Play las cosas se mueven: se hornearía a medias", 2);
            return;
        }
        const lighting::ReflectionBakeReport report =
            lighting::bakeReflectionProbes(world_, renderer_, scene_, scene_path_, only);
        if (report.baked > 0 && report.error.empty()) {
            pushToast("Sondas de reflexión horneadas", std::to_string(report.baked) + " en " +
                                                           report.file.filename().string());
        } else if (!report.error.empty()) {
            pushToast("No se pudo hornear", report.error, 2);
        }
    };
    const float width = ImGui::GetContentRegionAvail().x;
    if (ImGui::Button("Hornear esta sonda", ImVec2(width * 0.5f - 4.0f, 0.0f))) bake({entity.uuid()});
    ImGui::SameLine();
    if (ImGui::Button("Hornear todas", ImVec2(-1.0f, 0.0f))) bake({});
}

std::string EditorApp::bakeReflectionProbesJson(const std::string& args_json) {
    const json args = json::parse(args_json, nullptr, false);
    std::vector<Uuid> only;
    if (args.is_object() && args.contains("entity") && args["entity"].is_string()) {
        const std::string text = args["entity"].get<std::string>();
        if (!text.empty()) {
            // UUID o, si no, el nombre (la primera con ese nombre).
            const Uuid id = Uuid::parse(text);
            ecs::Entity target = id.valid() ? world_.find(id) : ecs::Entity{};
            if (!target.valid()) target = world_.findByName(text);
            if (!target.valid()) return json{{"error", "no existe la entidad " + text}}.dump();
            if (target.tryGet<lighting::ReflectionProbeBox>() == nullptr) {
                return json{{"error", "la entidad " + text + " no tiene Reflection Probe"}}.dump();
            }
            only.push_back(target.uuid());
        }
    }
    json out;
    if (playing()) {
        out["error"] = "sal de Play para hornear";
    } else {
        const lighting::ReflectionBakeReport report =
            lighting::bakeReflectionProbes(world_, renderer_, scene_, scene_path_, only);
        out["baked"] = report.baked;
        out["failed"] = report.failed;
        out["total"] = report.total;
        out["file"] = report.file.string();
        out["error"] = report.error;
    }
    out["supported"] = renderer_.placedProbesSupported();
    out["enabled"] = renderer_.placedProbesEnabled();
    out["active_last_frame"] = renderer_.activePlacedProbes();
    json probes = json::array();
    for (const lighting::ReflectionProbeStatus& p : lighting::reflectionProbeStatus(world_, renderer_)) {
        probes.push_back(probeJson(p));
    }
    out["probes"] = probes;
    return out.dump();
}

// Gizmo de la caja de influencia (sin giro, centrada en el objeto) y, por
// dentro, donde termina el fundido. La seleccionada en fuerte, las demas
// tenues (con el boton Gizmos, como los volumenes de post-proceso).
void EditorApp::drawReflectionProbeGizmos() {
    for (const entt::entity h : world_.registry().view<lighting::ReflectionProbeBox>()) {
        const ecs::Entity e = world_.wrap(h);
        if (!e.activeInHierarchy()) continue;
        const bool selected = isSelected(e.uuid());
        if (!selected && !show_gizmos_) continue;
        const lighting::ReflectionProbeBox& probe = e.get<lighting::ReflectionProbeBox>();
        const core::Vec3 center = e.worldPosition();
        const gfx::BakedReflectionCube* cube = bakedCubeOf(renderer_, e.uuid());
        ImU32 base = kProbeUnbakedColor;
        if (cube != nullptr) {
            base = core::length(center - cube->position) > lighting::kReflectionProbeMovedLimit ? kProbeStaleColor
                                                                                                 : kProbeColor;
        }
        const std::uint32_t alpha = selected ? 255u : 110u;
        const ImU32 color = (base & 0x00FFFFFFu) | (alpha << 24);
        const ImU32 blend_color = (base & 0x00FFFFFFu) | ((alpha / 3u) << 24);
        // La misma caja que el renderizador (placedProbeOf: tamano absoluto, 0,1 m minimo).
        const gfx::PlacedReflectionProbe placed = lighting::placedProbeOf(probe, e.uuid(), center);
        const core::Vec3 size = placed.box_max - placed.box_min;
        overlayBoxEdges(core::translate(center) * core::scale(size), color);
        if (placed.blend_distance > 0.0f) {
            const core::Vec3 inner{std::max(size.x - 2.0f * placed.blend_distance, 0.0f),
                                   std::max(size.y - 2.0f * placed.blend_distance, 0.0f),
                                   std::max(size.z - 2.0f * placed.blend_distance, 0.0f)};
            overlayBoxEdges(core::translate(center) * core::scale(inner), blend_color);
        }
        // Donde se horneo, si ya no coincide: una linea hasta alli.
        if (cube != nullptr && core::length(center - cube->position) > lighting::kReflectionProbeMovedLimit) {
            overlayLine(center, cube->position, color);
        }
    }
}

std::string EditorApp::reflectionProbesJson(const std::string& /*args_json*/) {
    json out;
    out["supported"] = renderer_.placedProbesSupported();
    out["enabled"] = renderer_.placedProbesEnabled();
    out["active_last_frame"] = renderer_.activePlacedProbes();
    out["file"] = scene_path_.empty() ? std::string() : lighting::reflectionProbesFile(scene_path_).string();
    json probes = json::array();
    int stale = 0;
    int unbaked = 0;
    for (const lighting::ReflectionProbeStatus& p : lighting::reflectionProbeStatus(world_, renderer_)) {
        if (p.stale()) ++stale;
        if (!p.baked) ++unbaked;
        probes.push_back(probeJson(p));
    }
    out["probes"] = probes;
    out["stale"] = stale;
    out["unbaked"] = unbaked;
    return out.dump();
}

}  // namespace cramion::editor
