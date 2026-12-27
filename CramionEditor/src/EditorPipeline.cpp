// Con que pipeline se dibuja, el realista o el PSX: el menu de la cabecera de la
// Escena (un clic y cambia, tambien en Play) y su seccion en la ventana de
// graficos, con los mandos del PSX.
//
// Se guarda en el Graphics.ini del proyecto, asi que el juego exportado sale con
// el mismo. Lo que se cambie en Play vuelve al parar, como el resto de los
// ajustes graficos.

#include <CramionCore/cvar/CVar.h>
#include <CramionCore/ecs/Components.h>
#include <CramionCore/ecs/RenderPipelineSettings.h>

#include "EditorApp.h"

#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>

namespace cramion::editor {

namespace {

constexpr const char* kRealisticTip = "PBR, iluminación global, trazado de rayos, reflejos, nubes volumétricas...";
constexpr const char* kPsxTip =
    "El aspecto de una consola de 1994 sobre la misma escena: 240 líneas, vértices que tiemblan, texturas sin filtrar\n"
    "y torcidas, luz por vértice, 15 bits con trama y niebla. No hay que preparar nada: cambia en marcha, y la vuelta\n"
    "al realista deja todo como estaba.";

// Los tamaños de textura de entonces, y el de cada una.
bool textureSizeField(cvar::CVarBase& value) {
    static constexpr int kSizes[] = {32, 64, 128, 256, 512, 1024, 0};
    const auto label = [](int size) { return size == 0 ? std::string("El suyo") : std::to_string(size) + " px"; };
    const int current = std::atoi(value.toString().c_str());
    bool changed = false;
    if (ImGui::BeginCombo("Tamaño de las texturas", label(current).c_str())) {
        for (const int size : kSizes) {
            if (ImGui::Selectable(label(size).c_str(), size == current)) {
                value.fromString(std::to_string(size));
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    return changed;
}

// Los mandos que no cambian nada con lo que hay puesto en otros.
bool knobUnused(const ecs::PsxKnob& knob, const gfx::PsxSettings& s) {
    const std::string_view key = knob.key;
    if (key == "psx_vertex_lighting") return s.flat_shading;
    if (key == "psx_fog_color") return s.fog_sky_color || s.fog <= 0.0f;
    if (key == "psx_dither") return s.color_bits >= 8;
    if (key.rfind("psx_fog_", 0) == 0) return s.fog <= 0.0f;
    if (key.rfind("psx_crt_", 0) == 0) return s.crt <= 0.0f;
    return false;
}

// Un mando del PSX. Devuelve si hay que guardar (al soltarlo).
bool knobField(const ecs::PsxKnob& knob) {
    cvar::CVarBase& value = *knob.value;
    const std::string text = value.toString();
    // Un 0 que quiere decir otra cosa se ensena con sus palabras.
    const char* const format = knob.zero != nullptr && std::strtod(text.c_str(), nullptr) == 0.0 ? knob.zero : knob.format;
    bool finished = false;
    ImGui::PushID(knob.key);
    if (value.type() == cvar::Type::Bool) {
        bool on = text == "true";
        if (ImGui::Checkbox(knob.label, &on)) {
            value.fromString(on ? "true" : "false");
            finished = true;
        }
    } else if (knob.color) {
        float color[3] = {};
        ecs::parseHexColor(text, color);
        if (ImGui::ColorEdit3(knob.label, color, ImGuiColorEditFlags_NoInputs)) value.fromString(ecs::hexColor(color));
        finished = ImGui::IsItemDeactivatedAfterEdit();
    } else if (std::string_view(knob.key) == "psx_texture_size") {
        ImGui::SetNextItemWidth(-150.0f);
        finished = textureSizeField(value);
    } else {
        ImGui::SetNextItemWidth(-150.0f);
        if (value.type() == cvar::Type::Int) {
            int number = std::atoi(text.c_str());
            // Los triangulos, de 0 a un millon: con los cientos de entonces faciles de elegir.
            const ImGuiSliderFlags curve = value.rangeMax() > 5000.0 ? ImGuiSliderFlags_Logarithmic : ImGuiSliderFlags_None;
            if (ImGui::SliderInt(knob.label, &number, static_cast<int>(value.rangeMin()), static_cast<int>(value.rangeMax()),
                                 format, ImGuiSliderFlags_AlwaysClamp | curve)) {
                value.fromString(std::to_string(number));
            }
        } else {
            float number = std::strtof(text.c_str(), nullptr);
            // Las distancias, de 0 a miles de metros: con los de cerca faciles de elegir.
            const ImGuiSliderFlags curve = value.rangeMax() > 100.0 ? ImGuiSliderFlags_Logarithmic : ImGuiSliderFlags_None;
            if (ImGui::SliderFloat(knob.label, &number, static_cast<float>(value.rangeMin()),
                                   static_cast<float>(value.rangeMax()), format, ImGuiSliderFlags_AlwaysClamp | curve)) {
                value.fromString(cvar::detail::formatNumber(static_cast<double>(number), false));
            }
        }
        finished = ImGui::IsItemDeactivatedAfterEdit();
    }
    ImGui::SetItemTooltip("%s\n%s\nPor defecto: %s", value.description().c_str(), value.name().c_str(),
                          value.defaultString().c_str());
    ImGui::PopID();
    return finished;
}

}  // namespace

void EditorApp::selectPipeline(gfx::RenderPipeline pipeline) {
    if (ecs::renderPipeline() == pipeline) return;
    ecs::setRenderPipeline(pipeline);
    // En Play es para probarlo: al parar vuelve el de antes (play_graphics_).
    if (!playing()) saveGraphicsSettings();
}

void EditorApp::drawPipelineMenu() {
    const bool psx = ecs::renderPipeline() == gfx::RenderPipeline::Psx;
    // (La primera vez, sus shaders se compilan sin parar el editor.)
    const bool pending = psx && renderer_.renderPipelinePending();
    if (ImGui::BeginMenu(pending ? "PSX, preparando...###vp_pipeline" : psx ? "PSX###vp_pipeline" : "Realista###vp_pipeline")) {
        if (ImGui::MenuItem("Realista", nullptr, !psx)) selectPipeline(gfx::RenderPipeline::Realistic);
        ImGui::SetItemTooltip("%s", kRealisticTip);
        if (ImGui::MenuItem("PSX", nullptr, psx)) selectPipeline(gfx::RenderPipeline::Psx);
        ImGui::SetItemTooltip("%s", kPsxTip);
        ImGui::Separator();
        if (ImGui::MenuItem("Mandos del PSX...")) show_render_settings_ = true;
        ImGui::EndMenu();
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
        ImGui::SetTooltip("Pipeline de dibujo del proyecto, también en Play y en el juego exportado");
    }
}

void EditorApp::drawPipelineSettings() {
    ImGui::SeparatorText("Pipeline");
    const bool psx = ecs::renderPipeline() == gfx::RenderPipeline::Psx;
    if (ImGui::RadioButton("Realista", !psx)) selectPipeline(gfx::RenderPipeline::Realistic);
    ImGui::SetItemTooltip("%s", kRealisticTip);
    ImGui::SameLine();
    if (ImGui::RadioButton("PSX", psx)) selectPipeline(gfx::RenderPipeline::Psx);
    ImGui::SetItemTooltip("%s", kPsxTip);
    if (!psx) return;

    bool changed = false;
    const char* group = nullptr;
    const gfx::PsxSettings settings = ecs::psxSettings();
    for (const ecs::PsxKnob& knob : ecs::psxKnobs()) {
        if (group != knob.group) {
            group = knob.group;
            ImGui::SeparatorText(group);
        }
        ImGui::BeginDisabled(knobUnused(knob, settings));
        if (knobField(knob)) changed = true;
        ImGui::EndDisabled();
    }
    ImGui::Separator();
    if (ImGui::Button("Como la consola")) {
        ecs::setPsxSettings(gfx::PsxSettings{});
        changed = true;
    }
    ImGui::SetItemTooltip("Todos los mandos a sus valores de fábrica");
    // Lo de cada escena, en su componente: se llega desde aqui.
    const auto volumes = world_.registry().view<ecs::PostProcessing>();
    ImGui::BeginDisabled(volumes.begin() == volumes.end());
    ImGui::SameLine();
    if (ImGui::Button("Post-procesado de la escena")) selectOnly(world_.wrap(*volumes.begin()).uuid());
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("Color, ruido, cinta de vídeo, fundidos, ondas y niebla propia van en el componente Post-procesado,\n"
                          "que en PSX enseña sus propias opciones y admite volúmenes. Se abre en el Inspector.");
    ImGui::TextDisabled("El escalado, los rayos, la GI, los reflejos y las nubes son del realista:\n"
                        "en PSX no se calculan y sus ajustes se quedan como están.");
    if (changed && !playing()) saveGraphicsSettings();
}

}  // namespace cramion::editor
