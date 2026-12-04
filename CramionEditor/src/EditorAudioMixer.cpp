// Ventana > Mezclador de audio (como el Audio Mixer de Unity): los buses del
// proyecto en tiras con su fader (dB), silencio (M), solo (S), padre y
// vumetro (pico, RMS y pico retenido); los efectos y envios del bus elegido;
// el ducking y las instantaneas, editables. Se guarda en
// ProjectSettings/AudioMixer.json (lo lee tambien el juego exportado).
//
// Fuera de Play cada cambio se aplica entero al AudioSystem del editor. En
// Play, el volumen, el silencio, el solo y los efectos se cambian al momento
// sin tocar lo demas; lo de estructura (buses, padres, envios, ducking,
// instantaneas) vuelve a aplicar el mezclador entero (lo que el juego
// hubiera cambiado por script se pierde, como en un cambio de escena).

#include "EditorApp.h"

#include "Dialogs.h"

#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <iostream>

namespace cramion::editor {

namespace {

constexpr const char* kBuiltinBuses[] = {audio::mixer::kMaster, audio::mixer::kMusic, audio::mixer::kEffects,
                                         audio::mixer::kAmbient, audio::mixer::kVoices, audio::mixer::kUi};

bool isBuiltinBus(const std::string& name) {
    for (const char* b : kBuiltinBuses) {
        if (name == b) return true;
    }
    return false;
}

// dB del vumetro -> 0..1 de alto (-60 dB abajo, +6 arriba).
float meterFraction(float linear) {
    const float db = audio::linearToDb(linear);
    return std::clamp((db + 60.0f) / 66.0f, 0.0f, 1.0f);
}

// Combo con los buses (y "(ninguno)" si allow_none).
bool busCombo(const char* label, std::string& value, const std::vector<std::string>& names, const std::string& exclude,
              bool allow_none) {
    bool changed = false;
    if (ImGui::BeginCombo(label, value.empty() ? "(ninguno)" : value.c_str())) {
        if (allow_none && ImGui::Selectable("(ninguno)", value.empty())) {
            value.clear();
            changed = true;
        }
        for (const std::string& n : names) {
            if (n == exclude) continue;
            if (ImGui::Selectable(n.c_str(), n == value)) {
                value = n;
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    return changed;
}

}  // namespace

std::filesystem::path EditorApp::audioMixerFile() const { return project_.settingsFolder() / "AudioMixer.json"; }

void EditorApp::loadAudioMixer() {
    audio_mixer_ = audio::AudioMixerSettings{};
    audio_mixer_solo_.clear();
    const bool found = audio::loadAudioMixerSettings(audioMixerFile(), audio_mixer_);
    // Los de serie siempre estan (en el archivo o no), en su orden y primero.
    std::vector<audio::AudioMixerSettings::Bus> ordered;
    for (const char* name : kBuiltinBuses) {
        const auto it = std::find_if(audio_mixer_.buses.begin(), audio_mixer_.buses.end(),
                                     [&](const audio::AudioMixerSettings::Bus& b) { return audio::AudioSystem::sameBusName(b.name, name); });
        audio::AudioMixerSettings::Bus b;
        if (it != audio_mixer_.buses.end()) b = *it;
        b.name = name;
        if (b.name != audio::mixer::kMaster && b.parent.empty()) b.parent = audio::mixer::kMaster;
        if (b.name == audio::mixer::kMaster) b.parent.clear();
        ordered.push_back(std::move(b));
    }
    for (const audio::AudioMixerSettings::Bus& b : audio_mixer_.buses) {
        bool builtin = false;
        for (const char* name : kBuiltinBuses) builtin = builtin || audio::AudioSystem::sameBusName(b.name, name);
        if (!builtin) ordered.push_back(b);
    }
    audio_mixer_.buses = std::move(ordered);
    audio_mixer_selected_ = std::clamp(audio_mixer_selected_, 0, static_cast<int>(audio_mixer_.buses.size()) - 1);
    // Sin archivo el AudioSystem se queda como siempre (no se crea el archivo hasta que se toque algo).
    if (found) audio_.applyMixerSettings(audio_mixer_);
}

void EditorApp::saveAudioMixer() {
    if (!has_project_) return;
    if (!audio::saveAudioMixerSettings(audioMixerFile(), audio_mixer_)) {
        std::cerr << "[Audio] No se pudo guardar " << dialogs::utf8(audioMixerFile()) << "\n";
    }
}

void EditorApp::applyAudioMixer(bool structural) {
    saveAudioMixer();
    if (structural || !playing()) {
        audio_.applyMixerSettings(audio_mixer_);
    } else {
        for (const audio::AudioMixerSettings::Bus& b : audio_mixer_.buses) {
            audio_.setBusVolume(b.name, b.volume);
            audio_.setBusMute(b.name, b.mute);
            audio_.setBusEffects(b.name, b.effects);
        }
    }
    for (const audio::AudioMixerSettings::Bus& b : audio_mixer_.buses) {
        audio_.setBusSolo(b.name, audio_mixer_solo_.contains(b.name));
    }
}

void EditorApp::drawAudioMixerWindow() {
    if (!show_audio_mixer_ || !has_project_) return;
    ImGui::SetNextWindowSize(ImVec2(980.0f, 640.0f), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Mezclador de audio", &show_audio_mixer_)) {
        ImGui::End();
        return;
    }
    bool live = false;        // volumen, silencio, solo o efectos
    bool structural = false;  // buses, padres, envios, ducking o instantaneas
    std::vector<std::string> names;
    for (const auto& b : audio_mixer_.buses) names.push_back(b.name);
    ImGui::TextDisabled("ProjectSettings/AudioMixer.json. Los vumetros se mueven en Play. Desde un script: "
                        "Audio.setBusVolume, Audio.setBusEffect, Audio.transitionToSnapshot...");

    // --- Tiras de los buses ---
    const float strip_w = 96.0f;
    const float strip_h = 300.0f;
    ImGui::BeginChild("##mixer_strips", ImVec2(0.0f, strip_h + 20.0f), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
    for (int i = 0; i < static_cast<int>(audio_mixer_.buses.size()); ++i) {
        audio::AudioMixerSettings::Bus& b = audio_mixer_.buses[static_cast<std::size_t>(i)];
        ImGui::PushID(i);
        if (i > 0) ImGui::SameLine();
        const bool selected = audio_mixer_selected_ == i;
        if (selected) ImGui::PushStyleColor(ImGuiCol_ChildBg, ImGui::GetStyleColorVec4(ImGuiCol_FrameBgActive));
        ImGui::BeginChild("##strip", ImVec2(strip_w, strip_h), ImGuiChildFlags_Borders);
        if (ImGui::Selectable(b.name.c_str(), selected)) audio_mixer_selected_ = i;
        ImGui::SetItemTooltip("%s%s", b.parent.empty() ? "" : "Padre: ", b.parent.c_str());
        // Vumetro: RMS relleno, pico en linea y pico retenido.
        const audio::AudioBusMeter m = audio_.busMeter(b.name);
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float meter_w = 14.0f;
        const float meter_h = strip_h - 110.0f;
        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(p, ImVec2(p.x + meter_w, p.y + meter_h), IM_COL32(20, 20, 24, 255));
        const auto level_y = [&](float linear) { return p.y + meter_h * (1.0f - meterFraction(linear)); };
        const float rms_y = level_y(m.rms);
        const ImU32 fill = m.peak >= 1.0f ? IM_COL32(230, 70, 60, 255) : m.peak > 0.5f ? IM_COL32(230, 200, 60, 255)
                                                                                         : IM_COL32(90, 200, 110, 255);
        draw->AddRectFilled(ImVec2(p.x + 1.0f, rms_y), ImVec2(p.x + meter_w - 1.0f, p.y + meter_h), fill);
        draw->AddLine(ImVec2(p.x, level_y(m.peak)), ImVec2(p.x + meter_w, level_y(m.peak)), IM_COL32(255, 255, 255, 200));
        draw->AddLine(ImVec2(p.x, level_y(m.peak_hold)), ImVec2(p.x + meter_w, level_y(m.peak_hold)), IM_COL32(255, 120, 60, 255), 2.0f);
        draw->AddLine(ImVec2(p.x, level_y(1.0f)), ImVec2(p.x + meter_w + 3.0f, level_y(1.0f)), IM_COL32(200, 60, 60, 160));
        ImGui::Dummy(ImVec2(meter_w, meter_h));
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Pico %.1f dB, RMS %.1f dB", audio::linearToDb(m.peak), audio::linearToDb(m.rms));
        }
        ImGui::SameLine();
        // Fader en dB.
        float db = audio::linearToDb(b.volume);
        if (ImGui::VSliderFloat("##fader", ImVec2(28.0f, meter_h), &db, -80.0f, 12.0f, "")) {
            b.volume = audio::dbToLinear(db);
            live = true;
        }
        if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            b.volume = 1.0f;  // doble clic: 0 dB
            live = true;
        }
        if (b.volume <= 0.0f) ImGui::TextUnformatted("-inf dB");
        else ImGui::Text("%.1f dB", db);
        // Silencio y solo.
        ImGui::PushStyleColor(ImGuiCol_Button, b.mute ? ImVec4(0.75f, 0.25f, 0.2f, 1.0f) : ImGui::GetStyleColorVec4(ImGuiCol_Button));
        if (ImGui::Button("M", ImVec2(36.0f, 0.0f))) {
            b.mute = !b.mute;
            live = true;
        }
        ImGui::PopStyleColor();
        ImGui::SetItemTooltip("Silencio (se guarda)");
        ImGui::SameLine();
        const bool solo = audio_mixer_solo_.contains(b.name);
        ImGui::PushStyleColor(ImGuiCol_Button, solo ? ImVec4(0.85f, 0.7f, 0.15f, 1.0f) : ImGui::GetStyleColorVec4(ImGuiCol_Button));
        if (ImGui::Button("S", ImVec2(36.0f, 0.0f))) {
            if (solo) audio_mixer_solo_.erase(b.name);
            else audio_mixer_solo_.insert(b.name);
            live = true;
        }
        ImGui::PopStyleColor();
        ImGui::SetItemTooltip("Solo: solo se oye este bus (y los que esten en solo). No se guarda");
        if (b.effects.any() || !b.sends.empty()) {
            ImGui::TextDisabled("%s%s", b.effects.any() ? "FX " : "", b.sends.empty() ? "" : "Env");
        }
        ImGui::EndChild();
        if (selected) ImGui::PopStyleColor();
        ImGui::PopID();
    }
    ImGui::EndChild();

    // --- Nuevo bus ---
    ImGui::SetNextItemWidth(160.0f);
    ImGui::InputTextWithHint("##new_bus", "Nombre del bus", audio_mixer_new_bus_, sizeof(audio_mixer_new_bus_));
    ImGui::SameLine();
    if (ImGui::Button("Anadir bus") && audio_mixer_new_bus_[0] != '\0') {
        const std::string name = audio_mixer_new_bus_;
        const bool exists = std::any_of(audio_mixer_.buses.begin(), audio_mixer_.buses.end(),
                                        [&](const auto& b) { return audio::AudioSystem::sameBusName(b.name, name); });
        if (!exists) {
            audio::AudioMixerSettings::Bus b;
            b.name = name;
            b.parent = audio_mixer_selected_ >= 0 && audio_mixer_selected_ < static_cast<int>(audio_mixer_.buses.size())
                           ? audio_mixer_.buses[static_cast<std::size_t>(audio_mixer_selected_)].name
                           : std::string(audio::mixer::kMaster);
            audio_mixer_.buses.push_back(std::move(b));
            audio_mixer_selected_ = static_cast<int>(audio_mixer_.buses.size()) - 1;
            audio_mixer_new_bus_[0] = '\0';
            structural = true;
        }
    }
    ImGui::SetItemTooltip("Bus nuevo colgando del elegido");

    if (ImGui::BeginTabBar("##mixer_tabs")) {
        // --- Bus elegido: padre, efectos y envios ---
        if (ImGui::BeginTabItem("Bus elegido") && audio_mixer_selected_ >= 0 &&
            audio_mixer_selected_ < static_cast<int>(audio_mixer_.buses.size())) {
            audio::AudioMixerSettings::Bus& b = audio_mixer_.buses[static_cast<std::size_t>(audio_mixer_selected_)];
            ImGui::Text("%s", b.name.c_str());
            if (b.name != audio::mixer::kMaster) {
                ImGui::SetNextItemWidth(200.0f);
                std::string parent = b.parent.empty() ? std::string(audio::mixer::kMaster) : b.parent;
                if (busCombo("Padre", parent, names, b.name, false)) {
                    b.parent = parent;
                    structural = true;
                }
            }
            audio::AudioBusEffects& e = b.effects;
            ImGui::SeparatorText("Efectos (en este orden)");
            ImGui::PushItemWidth(220.0f);
            live |= ImGui::Checkbox("Paso alto", &e.high_pass);
            if (e.high_pass) live |= ImGui::SliderFloat("Corte paso alto", &e.high_pass_cutoff, 10.0f, 10000.0f, "%.0f Hz", ImGuiSliderFlags_Logarithmic);
            live |= ImGui::Checkbox("Paso bajo", &e.low_pass);
            if (e.low_pass) live |= ImGui::SliderFloat("Corte paso bajo", &e.low_pass_cutoff, 20.0f, 22000.0f, "%.0f Hz", ImGuiSliderFlags_Logarithmic);
            live |= ImGui::Checkbox("Compresor", &e.compressor);
            if (e.compressor) {
                live |= ImGui::SliderFloat("Umbral", &e.compressor_threshold, -60.0f, 0.0f, "%.1f dB");
                live |= ImGui::SliderFloat("Relacion", &e.compressor_ratio, 1.0f, 20.0f, "%.1f:1");
                live |= ImGui::SliderFloat("Ataque", &e.compressor_attack, 0.0001f, 0.5f, "%.4f s", ImGuiSliderFlags_Logarithmic);
                live |= ImGui::SliderFloat("Liberacion", &e.compressor_release, 0.005f, 2.0f, "%.3f s", ImGuiSliderFlags_Logarithmic);
                live |= ImGui::SliderFloat("Ganancia despues", &e.compressor_makeup, -24.0f, 24.0f, "%.1f dB");
            }
            live |= ImGui::Checkbox("Reverberacion", &e.reverb);
            if (e.reverb) {
                live |= ImGui::SliderFloat("Tamano", &e.reverb_room, 0.0f, 1.0f, "%.2f");
                live |= ImGui::SliderFloat("Amortiguacion", &e.reverb_damping, 0.0f, 1.0f, "%.2f");
                live |= ImGui::SliderFloat("Mojado", &e.reverb_wet, 0.0f, 1.0f, "%.2f");
                live |= ImGui::SliderFloat("Seco", &e.reverb_dry, 0.0f, 1.0f, "%.2f");
            }
            live |= ImGui::Checkbox("Limitador (tras el fader)", &e.limiter);
            if (e.limiter) {
                live |= ImGui::SliderFloat("Techo", &e.limiter_ceiling, -40.0f, 0.0f, "%.1f dB");
                live |= ImGui::SliderFloat("Liberacion del limitador", &e.limiter_release, 0.001f, 1.0f, "%.3f s", ImGuiSliderFlags_Logarithmic);
            }
            ImGui::PopItemWidth();

            ImGui::SeparatorText("Envios (a otros buses, hasta 4)");
            for (int k = 0; k < static_cast<int>(b.sends.size()); ++k) {
                audio::AudioBusSend& s = b.sends[static_cast<std::size_t>(k)];
                ImGui::PushID(k);
                ImGui::SetNextItemWidth(160.0f);
                structural |= busCombo("##target", s.target, names, b.name, false);
                ImGui::SameLine();
                ImGui::SetNextItemWidth(160.0f);
                float level_db = audio::linearToDb(s.level);
                if (ImGui::SliderFloat("##level", &level_db, -80.0f, 12.0f, "%.1f dB")) {
                    s.level = audio::dbToLinear(level_db);
                    structural = true;
                }
                ImGui::SameLine();
                structural |= ImGui::Checkbox("Antes del fader", &s.pre_fader);
                ImGui::SameLine();
                if (ImGui::SmallButton("Quitar")) {
                    b.sends.erase(b.sends.begin() + k);
                    structural = true;
                    ImGui::PopID();
                    break;
                }
                ImGui::PopID();
            }
            if (static_cast<int>(b.sends.size()) < audio::kMaxBusSends && ImGui::Button("Anadir envio")) {
                for (const std::string& n : names) {
                    if (n != b.name && n != audio::mixer::kMaster) {
                        b.sends.push_back(audio::AudioBusSend{n, 0.5f, false});
                        structural = true;
                        break;
                    }
                }
            }
            ImGui::TextDisabled("Un envio que haria un ciclo no se aplica (lo avisa la consola).");
            if (!isBuiltinBus(b.name)) {
                ImGui::Spacing();
                if (ImGui::Button("Borrar este bus")) {
                    const std::string gone = b.name;
                    // Sus hijos pasan a su padre; los envios y ducking a el se quitan.
                    const std::string parent = b.parent.empty() ? std::string(audio::mixer::kMaster) : b.parent;
                    for (auto& other : audio_mixer_.buses) {
                        if (other.parent == gone) other.parent = parent;
                        std::erase_if(other.sends, [&](const audio::AudioBusSend& s) { return s.target == gone; });
                    }
                    std::erase_if(audio_mixer_.ducking, [&](const audio::AudioDuckingInfo& d) { return d.trigger == gone || d.target == gone; });
                    audio_mixer_.buses.erase(audio_mixer_.buses.begin() + audio_mixer_selected_);
                    audio_mixer_solo_.erase(gone);
                    audio_mixer_selected_ = 0;
                    structural = true;
                }
            }
            ImGui::EndTabItem();
        }

        // --- Ducking ---
        if (ImGui::BeginTabItem("Ducking")) {
            ImGui::TextWrapped("Mientras suena el disparador, el objetivo baja esos dB (ataque y liberacion en segundos). "
                               "No puede ser un bus y uno de sus padres.");
            for (int k = 0; k < static_cast<int>(audio_mixer_.ducking.size()); ++k) {
                audio::AudioDuckingInfo& d = audio_mixer_.ducking[static_cast<std::size_t>(k)];
                ImGui::PushID(k);
                ImGui::SetNextItemWidth(120.0f);
                structural |= busCombo("##trigger", d.trigger, names, {}, false);
                ImGui::SameLine();
                ImGui::TextUnformatted("baja");
                ImGui::SameLine();
                ImGui::SetNextItemWidth(120.0f);
                structural |= busCombo("##target", d.target, names, d.trigger, false);
                ImGui::SameLine();
                ImGui::SetNextItemWidth(110.0f);
                structural |= ImGui::SliderFloat("##amount", &d.amount_db, -40.0f, 0.0f, "%.1f dB");
                ImGui::SameLine();
                ImGui::SetNextItemWidth(90.0f);
                structural |= ImGui::DragFloat("##attack", &d.attack, 0.005f, 0.0f, 5.0f, "at %.2f s");
                ImGui::SameLine();
                ImGui::SetNextItemWidth(90.0f);
                structural |= ImGui::DragFloat("##release", &d.release, 0.01f, 0.0f, 10.0f, "lib %.2f s");
                ImGui::SameLine();
                ImGui::SetNextItemWidth(90.0f);
                structural |= ImGui::DragFloat("##threshold", &d.threshold, 0.001f, 0.0f, 1.0f, "umbral %.3f");
                ImGui::SameLine();
                if (ImGui::SmallButton("Quitar")) {
                    audio_mixer_.ducking.erase(audio_mixer_.ducking.begin() + k);
                    structural = true;
                    ImGui::PopID();
                    break;
                }
                ImGui::PopID();
            }
            if (ImGui::Button("Anadir ducking")) {
                audio::AudioDuckingInfo d;
                d.trigger = audio::mixer::kVoices;
                d.target = audio::mixer::kMusic;
                audio_mixer_.ducking.push_back(d);
                structural = true;
            }
            ImGui::EndTabItem();
        }

        // --- Instantaneas ---
        if (ImGui::BeginTabItem("Instantaneas")) {
            auto& snaps = audio_mixer_.snapshots;
            audio_mixer_snapshot_ = std::clamp(audio_mixer_snapshot_, -1, static_cast<int>(snaps.size()) - 1);
            ImGui::BeginChild("##snap_list", ImVec2(200.0f, 0.0f), ImGuiChildFlags_Borders);
            for (int k = 0; k < static_cast<int>(snaps.size()); ++k) {
                const bool start = snaps[static_cast<std::size_t>(k)].name == audio_mixer_.start_snapshot;
                std::string label = snaps[static_cast<std::size_t>(k)].name + (start ? "  (al empezar)" : "");
                if (ImGui::Selectable((label + "##" + std::to_string(k)).c_str(), audio_mixer_snapshot_ == k)) audio_mixer_snapshot_ = k;
            }
            ImGui::Separator();
            ImGui::SetNextItemWidth(-1.0f);
            ImGui::InputTextWithHint("##new_snap", "Nombre", audio_mixer_new_snapshot_, sizeof(audio_mixer_new_snapshot_));
            if (ImGui::Button("Nueva con lo de ahora", ImVec2(-1.0f, 0.0f)) && audio_mixer_new_snapshot_[0] != '\0') {
                audio::AudioMixerSettings::Snapshot s;
                s.name = audio_mixer_new_snapshot_;
                for (const auto& b : audio_mixer_.buses) s.volumes.emplace_back(b.name, b.volume);
                std::erase_if(snaps, [&](const auto& x) { return x.name == s.name; });
                snaps.push_back(std::move(s));
                audio_mixer_snapshot_ = static_cast<int>(snaps.size()) - 1;
                audio_mixer_new_snapshot_[0] = '\0';
                structural = true;
            }
            ImGui::EndChild();
            ImGui::SameLine();
            ImGui::BeginChild("##snap_edit", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders);
            if (audio_mixer_snapshot_ >= 0) {
                audio::AudioMixerSettings::Snapshot& s = snaps[static_cast<std::size_t>(audio_mixer_snapshot_)];
                ImGui::Text("%s", s.name.c_str());
                for (const auto& b : audio_mixer_.buses) {
                    ImGui::PushID(b.name.c_str());
                    auto it = std::find_if(s.volumes.begin(), s.volumes.end(), [&](const auto& v) { return v.first == b.name; });
                    bool included = it != s.volumes.end();
                    if (ImGui::Checkbox("##in", &included)) {
                        if (included) s.volumes.emplace_back(b.name, b.volume);
                        else s.volumes.erase(it);
                        structural = true;
                        ImGui::PopID();
                        break;
                    }
                    ImGui::SetItemTooltip("La instantanea toca este bus");
                    ImGui::SameLine();
                    ImGui::BeginDisabled(!included);
                    float db = included ? audio::linearToDb(it->second) : 0.0f;
                    ImGui::SetNextItemWidth(220.0f);
                    if (ImGui::SliderFloat(b.name.c_str(), &db, -80.0f, 12.0f, "%.1f dB") && included) {
                        it->second = audio::dbToLinear(db);
                        structural = true;
                    }
                    ImGui::EndDisabled();
                    ImGui::PopID();
                }
                ImGui::Spacing();
                ImGui::SetNextItemWidth(120.0f);
                ImGui::DragFloat("##fade", &audio_mixer_fade_, 0.05f, 0.0f, 30.0f, "%.2f s");
                ImGui::SameLine();
                if (ImGui::Button("Probar (fundido)")) {
                    audio_.setSnapshot(s.name, s.volumes);
                    audio_.transitionToSnapshot(s.name, audio_mixer_fade_);
                }
                ImGui::SetItemTooltip("La lleva al AudioSystem (en Play se oye); no cambia los faders guardados");
                ImGui::SameLine();
                const bool is_start = audio_mixer_.start_snapshot == s.name;
                if (ImGui::Button(is_start ? "Quitar de inicio" : "Usar al empezar")) {
                    audio_mixer_.start_snapshot = is_start ? std::string() : s.name;
                    structural = true;
                }
                ImGui::SameLine();
                if (ImGui::Button("Borrar")) {
                    if (audio_mixer_.start_snapshot == s.name) audio_mixer_.start_snapshot.clear();
                    snaps.erase(snaps.begin() + audio_mixer_snapshot_);
                    audio_mixer_snapshot_ = -1;
                    structural = true;
                }
            } else {
                ImGui::TextDisabled("Elige una instantanea o crea una con los faders de ahora.");
            }
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::End();
    if (live || structural) applyAudioMixer(structural);
}

}  // namespace cramion::editor
