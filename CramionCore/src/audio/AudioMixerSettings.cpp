// Mezclador del proyecto (Audio.h, AudioMixerSettings): ProjectSettings/AudioMixer.json.
//
//   {"buses": [{"name": "Musica", "parent": "Master", "volume": 0.8, "mute": false,
//               "effects": {"low_pass": true, "low_pass_cutoff": 3000, ...},
//               "sends": [{"target": "Reverb", "level": 0.5, "pre_fader": false}]}],
//    "ducking": [{"trigger": "Voces", "target": "Musica", "amount_db": -12, "attack": 0.08,
//                 "release": 0.6, "threshold": 0.01}],
//    "snapshots": [{"name": "Pausa", "volumes": {"Musica": 0.3, "Efectos": 0}}],
//    "start_snapshot": ""}
//
// Lo que falte se queda por defecto (un archivo viejo o escrito a mano se lee igual).

#include "CramionCore/audio/Audio.h"
#include <CramionFX/core/Vfs.h>

#include <nlohmann/json.hpp>

#include <fstream>
#include <iostream>

namespace cramion::audio {
namespace {

using nlohmann::json;

json effectsToJson(const AudioBusEffects& e) {
    return json{{"high_pass", e.high_pass},
                {"high_pass_cutoff", e.high_pass_cutoff},
                {"low_pass", e.low_pass},
                {"low_pass_cutoff", e.low_pass_cutoff},
                {"compressor", e.compressor},
                {"compressor_threshold", e.compressor_threshold},
                {"compressor_ratio", e.compressor_ratio},
                {"compressor_attack", e.compressor_attack},
                {"compressor_release", e.compressor_release},
                {"compressor_makeup", e.compressor_makeup},
                {"reverb", e.reverb},
                {"reverb_room", e.reverb_room},
                {"reverb_damping", e.reverb_damping},
                {"reverb_wet", e.reverb_wet},
                {"reverb_dry", e.reverb_dry},
                {"limiter", e.limiter},
                {"limiter_ceiling", e.limiter_ceiling},
                {"limiter_release", e.limiter_release}};
}

AudioBusEffects effectsFromJson(const json& j) {
    AudioBusEffects e;
    if (!j.is_object()) return e;
    e.high_pass = j.value("high_pass", e.high_pass);
    e.high_pass_cutoff = j.value("high_pass_cutoff", e.high_pass_cutoff);
    e.low_pass = j.value("low_pass", e.low_pass);
    e.low_pass_cutoff = j.value("low_pass_cutoff", e.low_pass_cutoff);
    e.compressor = j.value("compressor", e.compressor);
    e.compressor_threshold = j.value("compressor_threshold", e.compressor_threshold);
    e.compressor_ratio = j.value("compressor_ratio", e.compressor_ratio);
    e.compressor_attack = j.value("compressor_attack", e.compressor_attack);
    e.compressor_release = j.value("compressor_release", e.compressor_release);
    e.compressor_makeup = j.value("compressor_makeup", e.compressor_makeup);
    e.reverb = j.value("reverb", e.reverb);
    e.reverb_room = j.value("reverb_room", e.reverb_room);
    e.reverb_damping = j.value("reverb_damping", e.reverb_damping);
    e.reverb_wet = j.value("reverb_wet", e.reverb_wet);
    e.reverb_dry = j.value("reverb_dry", e.reverb_dry);
    e.limiter = j.value("limiter", e.limiter);
    e.limiter_ceiling = j.value("limiter_ceiling", e.limiter_ceiling);
    e.limiter_release = j.value("limiter_release", e.limiter_release);
    return e;
}

}  // namespace

bool loadAudioMixerSettings(const std::filesystem::path& file, AudioMixerSettings& settings) {
    vfs::ifstream in(file, std::ios::binary);
    if (!in) return false;
    try {
        const json j = json::parse(in);
        AudioMixerSettings loaded;
        if (const auto it = j.find("buses"); it != j.end() && it->is_array()) {
            for (const json& b : *it) {
                if (!b.is_object()) continue;
                AudioMixerSettings::Bus bus;
                bus.name = b.value("name", std::string());
                if (bus.name.empty()) continue;
                bus.parent = b.value("parent", std::string());
                bus.volume = b.value("volume", 1.0f);
                bus.mute = b.value("mute", false);
                if (const auto e = b.find("effects"); e != b.end()) bus.effects = effectsFromJson(*e);
                if (const auto s = b.find("sends"); s != b.end() && s->is_array()) {
                    for (const json& x : *s) {
                        if (!x.is_object()) continue;
                        AudioBusSend send;
                        send.target = x.value("target", std::string());
                        send.level = x.value("level", 1.0f);
                        send.pre_fader = x.value("pre_fader", false);
                        if (!send.target.empty()) bus.sends.push_back(std::move(send));
                    }
                }
                loaded.buses.push_back(std::move(bus));
            }
        }
        if (const auto it = j.find("ducking"); it != j.end() && it->is_array()) {
            for (const json& d : *it) {
                if (!d.is_object()) continue;
                AudioDuckingInfo k;
                k.trigger = d.value("trigger", std::string());
                k.target = d.value("target", std::string());
                k.amount_db = d.value("amount_db", k.amount_db);
                k.attack = d.value("attack", k.attack);
                k.release = d.value("release", k.release);
                k.threshold = d.value("threshold", k.threshold);
                if (!k.trigger.empty() && !k.target.empty()) loaded.ducking.push_back(std::move(k));
            }
        }
        if (const auto it = j.find("snapshots"); it != j.end() && it->is_array()) {
            for (const json& s : *it) {
                if (!s.is_object()) continue;
                AudioMixerSettings::Snapshot snap;
                snap.name = s.value("name", std::string());
                if (snap.name.empty()) continue;
                if (const auto v = s.find("volumes"); v != s.end() && v->is_object()) {
                    for (const auto& [bus, value] : v->items()) {
                        if (value.is_number()) snap.volumes.emplace_back(bus, value.get<float>());
                    }
                }
                loaded.snapshots.push_back(std::move(snap));
            }
        }
        loaded.start_snapshot = j.value("start_snapshot", std::string());
        settings = std::move(loaded);
        return true;
    } catch (const std::exception& error) {
        std::cerr << "[Audio] No se pudo leer " << file.string() << ": " << error.what() << "\n";
        return false;
    }
}

bool saveAudioMixerSettings(const std::filesystem::path& file, const AudioMixerSettings& settings) {
    json j;
    json buses = json::array();
    for (const AudioMixerSettings::Bus& b : settings.buses) {
        json sends = json::array();
        for (const AudioBusSend& s : b.sends) sends.push_back({{"target", s.target}, {"level", s.level}, {"pre_fader", s.pre_fader}});
        buses.push_back({{"name", b.name},
                         {"parent", b.parent},
                         {"volume", b.volume},
                         {"mute", b.mute},
                         {"effects", effectsToJson(b.effects)},
                         {"sends", std::move(sends)}});
    }
    j["buses"] = std::move(buses);
    json ducking = json::array();
    for (const AudioDuckingInfo& d : settings.ducking) {
        ducking.push_back({{"trigger", d.trigger},
                           {"target", d.target},
                           {"amount_db", d.amount_db},
                           {"attack", d.attack},
                           {"release", d.release},
                           {"threshold", d.threshold}});
    }
    j["ducking"] = std::move(ducking);
    json snapshots = json::array();
    for (const AudioMixerSettings::Snapshot& s : settings.snapshots) {
        json volumes = json::object();
        for (const auto& [bus, value] : s.volumes) volumes[bus] = value;
        snapshots.push_back({{"name", s.name}, {"volumes", std::move(volumes)}});
    }
    j["snapshots"] = std::move(snapshots);
    j["start_snapshot"] = settings.start_snapshot;
    std::error_code error;
    std::filesystem::create_directories(file.parent_path(), error);
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out << j.dump(2);
    return static_cast<bool>(out);
}

}  // namespace cramion::audio
