// Mezclador de audio para los scripts (audiofis 2: efectos, envios, solo y
// medidores de los buses; lo basico esta en CoreApi.cpp, registerAudioBuses):
//
//   Audio.setBusEffect("Musica", "lowpass", true, {cutoff = 800})
//   Audio.setBusEffect("Master", "limiter", true, {ceiling = -1})
//   Audio.addBusSend("Voces", "Eco", 0.4)          Audio.removeBusSend("Voces", "Eco")
//   Audio.setBusSolo("Musica", true)
//   Audio.getBusMeter("Master") -> {peak, rms, peakHold, peakDb, rmsDb}

#include "Modules.h"

#include "CramionCore/audio/Audio.h"

#include <cctype>
#include <string>

namespace cramion::scripting::native {
namespace {

// Nombre corto del efecto -> que activa en AudioBusEffects.
enum class BusEffect { None, LowPass, HighPass, Compressor, Reverb, Limiter };

BusEffect effectFromName(std::string name) {
    for (char& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (name == "lowpass" || name == "low_pass" || name == "pasobajo" || name == "paso_bajo") return BusEffect::LowPass;
    if (name == "highpass" || name == "high_pass" || name == "pasoalto" || name == "paso_alto") return BusEffect::HighPass;
    if (name == "compressor" || name == "compresor") return BusEffect::Compressor;
    if (name == "reverb" || name == "reverberacion") return BusEffect::Reverb;
    if (name == "limiter" || name == "limitador") return BusEffect::Limiter;
    return BusEffect::None;
}

// Un numero de las opciones (por su clave corta o la del campo) o el de ahora.
float option(const api::Value& options, const char* key, const char* field, float current) {
    if (!options.isObject()) return current;
    for (const char* k : {key, field}) {
        const api::Value& v = options[k];
        if (v.isNumber()) return static_cast<float>(v.asNumber());
    }
    return current;
}

api::Value effectsValue(const audio::AudioBusEffects& e) {
    api::Value out = api::Value::object();
    out.set("high_pass", e.high_pass);
    out.set("high_pass_cutoff", e.high_pass_cutoff);
    out.set("low_pass", e.low_pass);
    out.set("low_pass_cutoff", e.low_pass_cutoff);
    out.set("compressor", e.compressor);
    out.set("compressor_threshold", e.compressor_threshold);
    out.set("compressor_ratio", e.compressor_ratio);
    out.set("compressor_attack", e.compressor_attack);
    out.set("compressor_release", e.compressor_release);
    out.set("compressor_makeup", e.compressor_makeup);
    out.set("reverb", e.reverb);
    out.set("reverb_room", e.reverb_room);
    out.set("reverb_damping", e.reverb_damping);
    out.set("reverb_wet", e.reverb_wet);
    out.set("reverb_dry", e.reverb_dry);
    out.set("limiter", e.limiter);
    out.set("limiter_ceiling", e.limiter_ceiling);
    out.set("limiter_release", e.limiter_release);
    return out;
}

}  // namespace

void registerAudioMixerApi(Runtime& rt) {
    api::NativeApi& n = rt.native;
    n.function("Audio.setBusSolo", [&rt](api::Call& c) {
        if (rt.audio != nullptr) rt.audio->setBusSolo(c.string(0), c.boolean(1, true));
        return api::Value{};
    }, {"\"Musica\", true", "Solo: con algun bus en solo solo se oye lo que va por ellos (y sus hijos)"});
    n.function("Audio.isBusSoloed", [&rt](api::Call& c) {
        return api::Value(rt.audio != nullptr && rt.audio->busSoloed(c.string(0)));
    }, {"\"Musica\"", "Esta en solo ese bus?", "bool"});
    n.function("Audio.setBusEffect", [&rt](api::Call& c) {
        if (rt.audio == nullptr) return api::Value(false);
        const std::string bus = c.string(0);
        const std::string name = c.string(1);
        const BusEffect which = effectFromName(name);
        if (which == BusEffect::None) {
            throw api::Error("Audio.setBusEffect: lowpass, highpass, compressor, reverb o limiter (no \"" + name + "\")");
        }
        if (!rt.audio->hasBus(bus)) return api::Value(false);
        const bool on = c.boolean(2, true);
        const api::Value& o = c.arg(3);
        audio::AudioBusEffects e = rt.audio->busEffects(bus);
        switch (which) {
            case BusEffect::LowPass:
                e.low_pass = on;
                e.low_pass_cutoff = option(o, "cutoff", "low_pass_cutoff", e.low_pass_cutoff);
                break;
            case BusEffect::HighPass:
                e.high_pass = on;
                e.high_pass_cutoff = option(o, "cutoff", "high_pass_cutoff", e.high_pass_cutoff);
                break;
            case BusEffect::Compressor:
                e.compressor = on;
                e.compressor_threshold = option(o, "threshold", "compressor_threshold", e.compressor_threshold);
                e.compressor_ratio = option(o, "ratio", "compressor_ratio", e.compressor_ratio);
                e.compressor_attack = option(o, "attack", "compressor_attack", e.compressor_attack);
                e.compressor_release = option(o, "release", "compressor_release", e.compressor_release);
                e.compressor_makeup = option(o, "makeup", "compressor_makeup", e.compressor_makeup);
                break;
            case BusEffect::Reverb:
                e.reverb = on;
                e.reverb_room = option(o, "room", "reverb_room", e.reverb_room);
                e.reverb_damping = option(o, "damping", "reverb_damping", e.reverb_damping);
                e.reverb_wet = option(o, "wet", "reverb_wet", e.reverb_wet);
                e.reverb_dry = option(o, "dry", "reverb_dry", e.reverb_dry);
                break;
            case BusEffect::Limiter:
                e.limiter = on;
                e.limiter_ceiling = option(o, "ceiling", "limiter_ceiling", e.limiter_ceiling);
                e.limiter_release = option(o, "release", "limiter_release", e.limiter_release);
                break;
            case BusEffect::None: break;
        }
        return api::Value(rt.audio->setBusEffects(bus, e));
    }, {"\"Musica\", \"lowpass\", true, {cutoff = 800}",
        "Efecto de un bus: lowpass {cutoff}, highpass {cutoff}, compressor {threshold, ratio, attack, release, makeup}, "
        "reverb {room, damping, wet, dry} o limiter {ceiling, release}",
        "bool"});
    n.function("Audio.getBusEffects", [&rt](api::Call& c) {
        if (rt.audio == nullptr || !rt.audio->hasBus(c.string(0))) return api::Value{};
        return effectsValue(rt.audio->busEffects(c.string(0)));
    }, {"\"Musica\"", "Los efectos del bus (low_pass, low_pass_cutoff, compressor...); nil si no existe", "objeto"});
    n.function("Audio.addBusSend", [&rt](api::Call& c) {
        return api::Value(rt.audio != nullptr && rt.audio->addBusSend(c.string(0), c.string(1), static_cast<float>(c.number(2, 1.0)),
                                                                      c.boolean(3, false)));
    }, {"\"Voces\", \"Eco\", 0.4, false",
        "Envia una copia del primer bus al segundo (nivel lineal; true = antes del fader). Hasta 4 por bus, sin ciclos", "bool"});
    n.function("Audio.removeBusSend", [&rt](api::Call& c) {
        return api::Value(rt.audio != nullptr && rt.audio->removeBusSend(c.string(0), c.string(1)));
    }, {"\"Voces\", \"Eco\"", "Quita el envio", "bool"});
    n.function("Audio.getBusSends", [&rt](api::Call& c) {
        api::Value::Array out;
        if (rt.audio == nullptr) return api::Value(std::move(out));
        for (const audio::AudioBusSend& s : rt.audio->busSends(c.string(0))) {
            api::Value item = api::Value::object();
            item.set("target", s.target);
            item.set("level", s.level);
            item.set("preFader", s.pre_fader);
            out.push_back(std::move(item));
        }
        return api::Value(std::move(out));
    }, {"\"Voces\"", "Los envios del bus: {target, level, preFader}", "lista de objetos"});
    n.function("Audio.getBusMeter", [&rt](api::Call& c) {
        const audio::AudioBusMeter m = rt.audio != nullptr ? rt.audio->busMeter(c.string(0)) : audio::AudioBusMeter{};
        api::Value out = api::Value::object();
        out.set("peak", m.peak);
        out.set("rms", m.rms);
        out.set("peakHold", m.peak_hold);
        out.set("peakDb", audio::linearToDb(m.peak));
        out.set("rmsDb", audio::linearToDb(m.rms));
        return out;
    }, {"\"Master\"", "Lo que sale del bus ahora: {peak, rms, peakHold (lineal, 1 = 0 dBFS), peakDb, rmsDb}", "objeto"});
    n.function("Audio.getDucking", [&rt](api::Call&) {
        api::Value::Array out;
        if (rt.audio == nullptr) return api::Value(std::move(out));
        for (const audio::AudioDuckingInfo& d : rt.audio->duckings()) {
            api::Value item = api::Value::object();
            item.set("id", d.id);
            item.set("trigger", d.trigger);
            item.set("target", d.target);
            item.set("amountDb", d.amount_db);
            item.set("attack", d.attack);
            item.set("release", d.release);
            item.set("threshold", d.threshold);
            out.push_back(std::move(item));
        }
        return api::Value(std::move(out));
    }, {"", "Los ducking: {id, trigger, target, amountDb, attack, release, threshold}", "lista de objetos"});
}

}  // namespace cramion::scripting::native
