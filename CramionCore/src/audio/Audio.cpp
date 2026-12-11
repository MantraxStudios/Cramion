#include "CramionCore/cvar/CVar.h"
#include "CramionCore/profiling/Profiler.h"
#include "CramionCore/audio/Audio.h"
#include "CramionCore/audio/AudioStream.h"

#include "CramionCore/environment/Environment.h"
#include "CramionCore/scripting/GameTime.h"
#include "WeatherAudio.h"

#include <CramionFX/core/Vfs.h>
#include <miniaudio.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <memory>
#include <unordered_map>
#include <vector>

namespace cramion::audio {
namespace {
cvar::CVar<int> g_max_voices("audio.MaxVoices", 32,
                             "Fuentes que se mezclan de verdad a la vez: las demas (las que menos se oyen y las que "
                             "estan fuera de su alcance) siguen 'sonando' para el juego pero no gastan CPU",
                             cvar::Saved, 1, 512);

// Sonidos dentro del paquete del juego exportado (3.1, modo directo): miniaudio
// abre los archivos por este ma_vfs, que lee lo del .crpack montado con
// vfs::ifstream (por trozos: la musica en streaming no se descomprime entera)
// y lo demas del disco, como siempre (ma_default_vfs).
struct PackAudioVfs {
    ma_vfs_callbacks cb;  // lo primero: miniaudio usa su direccion como ma_vfs*
    ma_default_vfs disk;
};

struct PackAudioFile {
    std::unique_ptr<vfs::ifstream> stream;  // del paquete
    std::uint64_t size = 0;
    ma_vfs_file disk = nullptr;  // del disco
};

PackAudioVfs* packAudioVfsOf(ma_vfs* v) { return static_cast<PackAudioVfs*>(v); }

ma_result packAudioOpen(ma_vfs* v, const std::filesystem::path& path, const char* narrow, const wchar_t* wide,
                        ma_uint32 mode, ma_vfs_file* out) {
    if (out == nullptr) return MA_INVALID_ARGS;
    *out = nullptr;
    auto file = std::make_unique<PackAudioFile>();
    if ((mode & MA_OPEN_MODE_WRITE) == 0 && vfs::packed(path)) {
        file->stream = std::make_unique<vfs::ifstream>(path, std::ios::binary);
        if (!file->stream->is_open() || !*file->stream) return MA_DOES_NOT_EXIST;
        std::error_code ec;
        file->size = vfs::file_size(path, ec);
        if (ec) return MA_ERROR;
    } else {
        ma_default_vfs* disk = &packAudioVfsOf(v)->disk;
        const ma_result result =
            wide != nullptr ? ma_vfs_open_w(disk, wide, mode, &file->disk) : ma_vfs_open(disk, narrow, mode, &file->disk);
        if (result != MA_SUCCESS) return result;
    }
    *out = file.release();
    return MA_SUCCESS;
}

ma_result packAudioOpenNarrow(ma_vfs* v, const char* path, ma_uint32 mode, ma_vfs_file* out) {
    if (path == nullptr) return MA_INVALID_ARGS;
    const std::string text(path);
    return packAudioOpen(v, std::filesystem::path(std::u8string(text.begin(), text.end())), path, nullptr, mode, out);
}

ma_result packAudioOpenWide(ma_vfs* v, const wchar_t* path, ma_uint32 mode, ma_vfs_file* out) {
    if (path == nullptr) return MA_INVALID_ARGS;
    return packAudioOpen(v, std::filesystem::path(path), nullptr, path, mode, out);
}

ma_result packAudioClose(ma_vfs* v, ma_vfs_file handle) {
    std::unique_ptr<PackAudioFile> file(static_cast<PackAudioFile*>(handle));
    if (!file) return MA_INVALID_ARGS;
    return file->stream ? MA_SUCCESS : ma_vfs_close(&packAudioVfsOf(v)->disk, file->disk);
}

ma_result packAudioRead(ma_vfs* v, ma_vfs_file handle, void* dst, size_t size, size_t* read) {
    auto* file = static_cast<PackAudioFile*>(handle);
    if (read != nullptr) *read = 0;
    if (file == nullptr) return MA_INVALID_ARGS;
    if (!file->stream) return ma_vfs_read(&packAudioVfsOf(v)->disk, file->disk, dst, size, read);
    file->stream->read(static_cast<char*>(dst), static_cast<std::streamsize>(size));
    const auto got = static_cast<size_t>(std::max<std::streamsize>(file->stream->gcount(), 0));
    if (read != nullptr) *read = got;
    if (got < size) {
        const bool at_end = file->stream->eof() && !file->stream->bad();
        file->stream->clear();  // para poder buscar despues
        if (got == 0) return at_end ? MA_AT_END : MA_IO_ERROR;
    }
    return MA_SUCCESS;
}

ma_result packAudioWrite(ma_vfs* v, ma_vfs_file handle, const void* src, size_t size, size_t* written) {
    auto* file = static_cast<PackAudioFile*>(handle);
    if (file == nullptr) return MA_INVALID_ARGS;
    if (file->stream) return MA_ACCESS_DENIED;
    return ma_vfs_write(&packAudioVfsOf(v)->disk, file->disk, src, size, written);
}

ma_result packAudioSeek(ma_vfs* v, ma_vfs_file handle, ma_int64 offset, ma_seek_origin origin) {
    auto* file = static_cast<PackAudioFile*>(handle);
    if (file == nullptr) return MA_INVALID_ARGS;
    if (!file->stream) return ma_vfs_seek(&packAudioVfsOf(v)->disk, file->disk, offset, origin);
    file->stream->clear();
    const std::ios_base::seekdir dir = origin == ma_seek_origin_start     ? std::ios_base::beg
                                       : origin == ma_seek_origin_current ? std::ios_base::cur
                                                                          : std::ios_base::end;
    file->stream->seekg(static_cast<std::streamoff>(offset), dir);
    return *file->stream ? MA_SUCCESS : MA_BAD_SEEK;
}

ma_result packAudioTell(ma_vfs* v, ma_vfs_file handle, ma_int64* cursor) {
    auto* file = static_cast<PackAudioFile*>(handle);
    if (file == nullptr || cursor == nullptr) return MA_INVALID_ARGS;
    if (!file->stream) return ma_vfs_tell(&packAudioVfsOf(v)->disk, file->disk, cursor);
    const std::streamoff at = file->stream->tellg();
    if (at < 0) return MA_ERROR;
    *cursor = static_cast<ma_int64>(at);
    return MA_SUCCESS;
}

ma_result packAudioInfo(ma_vfs* v, ma_vfs_file handle, ma_file_info* info) {
    auto* file = static_cast<PackAudioFile*>(handle);
    if (file == nullptr || info == nullptr) return MA_INVALID_ARGS;
    if (!file->stream) return ma_vfs_info(&packAudioVfsOf(v)->disk, file->disk, info);
    info->sizeInBytes = file->size;
    return MA_SUCCESS;
}

// Uno para todos los motores (no se libera: lo usan hasta cerrar el juego).
ma_vfs* packAudioVfs() {
    static PackAudioVfs* instance = [] {
        auto* v = new PackAudioVfs();
        ma_default_vfs_init(&v->disk, nullptr);
        v->cb.onOpen = packAudioOpenNarrow;
        v->cb.onOpenW = packAudioOpenWide;
        v->cb.onClose = packAudioClose;
        v->cb.onRead = packAudioRead;
        v->cb.onWrite = packAudioWrite;
        v->cb.onSeek = packAudioSeek;
        v->cb.onTell = packAudioTell;
        v->cb.onInfo = packAudioInfo;
        return v;
    }();
    return instance;
}
}  // namespace

using core::Vec3;
using ecs::FloatRange;

void AudioSource::reflect(ecs::PropertyVisitor& v) {
    v.field({"clip", "Clip", "Archivo de audio en Assets (WAV, MP3, FLAC, OGG)"}, clip);
    v.field({"volume", "Volumen"}, volume, FloatRange{0.0f, 2.0f, 0.01f, "%.2f", true});
    v.field({"pitch", "Tono"}, pitch, FloatRange{0.1f, 3.0f, 0.01f, "%.2f", true});
    v.field({"loop", "Bucle"}, loop);
    v.field({"play_on_awake", "Sonar al empezar"}, play_on_awake);
    v.field({"mute", "Silencio"}, mute);
    v.field({"spatial", "3D", "Con posicion (se atenua y se situa); sin, 2D (musica, interfaz)"}, spatial);
    const bool all = v.wantsAllFields();
    if (all || !spatial) {
        v.field({"pan", "Panorama"}, pan, FloatRange{-1.0f, 1.0f, 0.01f, "%.2f", true});
    }
    if (all || spatial) {
        v.field({"min_distance", "Distancia minima"}, min_distance, FloatRange{0.01f, 1000.0f, 0.05f, "%.2f m"});
        v.field({"max_distance", "Distancia maxima"}, max_distance, FloatRange{0.1f, 10000.0f, 0.5f, "%.1f m"});
        static constexpr std::array<const char*, 2> kRolloff = {"Logaritmica", "Lineal"};
        ecs::enumField(v, {"rolloff", "Atenuacion"}, rolloff, kRolloff);
        v.field({"doppler", "Doppler"}, doppler, FloatRange{0.0f, 5.0f, 0.01f, "%.2f", true});
        v.field({"occlusion", "Oclusion", "Con paredes (colliders) entre el sonido y el oyente se oye tapado.\n"
                                          "La oclusion se activa en el Audio Listener."},
                occlusion);
    }
    // Efectos (como los Audio Filters de Unity).
    v.field({"low_pass", "Paso bajo", "Quita los agudos: sonido lejano, apagado, por radio"}, low_pass);
    if (all || low_pass) {
        v.field({"low_pass_cutoff", "  Corte paso bajo"}, low_pass_cutoff, FloatRange{20.0f, 22000.0f, 10.0f, "%.0f Hz", true});
    }
    v.field({"high_pass", "Paso alto", "Quita los graves: altavoz pequeno, telefono"}, high_pass);
    if (all || high_pass) {
        v.field({"high_pass_cutoff", "  Corte paso alto"}, high_pass_cutoff, FloatRange{10.0f, 10000.0f, 5.0f, "%.0f Hz", true});
    }
    v.field({"echo", "Eco"}, echo);
    if (all || echo) {
        v.field({"echo_delay", "  Retardo"}, echo_delay, FloatRange{0.01f, 2.0f, 0.005f, "%.2f s", true});
        v.field({"echo_decay", "  Repeticion"}, echo_decay, FloatRange{0.0f, 0.95f, 0.01f, "%.2f", true});
        v.field({"echo_wet", "  Mezcla del eco"}, echo_wet, FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
    }
    v.field({"reverb_send", "Envio a reverberacion", "Cuanto reverbera en las Audio Reverb Zone (0 = nada)"}, reverb_send,
            FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
    v.field({"bus", "Bus", "Bus del mezclador: Musica, Efectos, Ambiente, Voces, UI o uno del juego.\n"
                           "Vacio = Efectos. Desde un script: Audio.setBusVolume(\"Musica\", 0.5)"},
            bus);
}

float linearToDb(float linear) {
    return linear <= 1e-4f ? -80.0f : std::max(20.0f * std::log10(linear), -80.0f);
}

float dbToLinear(float db) {
    return db <= -80.0f ? 0.0f : std::pow(10.0f, db / 20.0f);
}

void AudioListener::reflect(ecs::PropertyVisitor& v) {
    const bool all = v.wantsAllFields();
    v.field({"volume", "Volumen general"}, volume, FloatRange{0.0f, 2.0f, 0.01f, "%.2f", true});
    v.field({"occlusion", "Oclusion", "Los sonidos con paredes (colliders) en medio se oyen tapados:\n"
                                      "detras de una puerta cerrada, dentro de una casa. Desde un script:\n"
                                      "entidad.audioOcclusion = false / Audio.setOcclusion(true)"},
            occlusion);
    if (all || occlusion) {
        v.field({"occlusion_cutoff", "  Agudos tras una pared"}, occlusion_cutoff, FloatRange{100.0f, 8000.0f, 10.0f, "%.0f Hz", true});
        v.field({"occlusion_volume", "  Volumen por pared"}, occlusion_volume, FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
        v.field({"occlusion_max_walls", "  Paredes como mucho"}, occlusion_max_walls, 1, 8);
        v.field({"occlusion_speed", "  Rapidez del cambio"}, occlusion_speed, FloatRange{0.5f, 30.0f, 0.1f, "%.1f", true});
    }
    v.field({"low_pass", "Paso bajo general", "Todo se oye apagado (bajo el agua, menu de pausa)"}, low_pass);
    if (all || low_pass) {
        v.field({"low_pass_cutoff", "  Corte"}, low_pass_cutoff, FloatRange{50.0f, 22000.0f, 10.0f, "%.0f Hz", true});
    }
}

void AudioReverbZone::reflect(ecs::PropertyVisitor& v) {
    v.field({"min_distance", "Distancia minima", "Hasta aqui, reverberacion completa"}, min_distance,
            FloatRange{0.0f, 1000.0f, 0.1f, "%.1f m"});
    v.field({"max_distance", "Distancia maxima", "Desde aqui, nada"}, max_distance, FloatRange{0.1f, 2000.0f, 0.1f, "%.1f m"});
    static constexpr std::array<const char*, 8> kPresets = {"Personalizado", "Habitacion", "Bano", "Sala grande",
                                                           "Cueva", "Estadio", "Bosque", "Bajo el agua"};
    ecs::enumField(v, {"preset", "Tipo"}, preset, kPresets);
    if (v.wantsAllFields() || preset == ReverbPreset::Custom) {
        v.field({"room_size", "  Tamano"}, room_size, FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
        v.field({"damping", "  Amortiguacion"}, damping, FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
    }
    v.field({"level", "Nivel"}, level, FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
}

void reverbPresetValues(const AudioReverbZone& zone, float& room_size, float& damping, float& level) {
    level = zone.level;
    switch (zone.preset) {
        case ReverbPreset::Room: room_size = 0.45f; damping = 0.55f; break;
        case ReverbPreset::Bathroom: room_size = 0.55f; damping = 0.15f; break;
        case ReverbPreset::Hall: room_size = 0.82f; damping = 0.4f; break;
        case ReverbPreset::Cave: room_size = 0.93f; damping = 0.2f; break;
        case ReverbPreset::Arena: room_size = 0.97f; damping = 0.5f; break;
        case ReverbPreset::Forest: room_size = 0.3f; damping = 0.85f; break;
        case ReverbPreset::Underwater: room_size = 0.75f; damping = 0.95f; break;
        case ReverbPreset::Custom:
        default: room_size = zone.room_size; damping = zone.damping; break;
    }
}

bool isAudioFile(const std::filesystem::path& file) {
    std::string ext = file.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext == ".wav" || ext == ".mp3" || ext == ".flac" || ext == ".ogg";
}

// -----------------------------------------------------------------------------
// Nodos propios del grafo de miniaudio (se procesan en el hilo de audio; los
// ajustes llegan por atomicos).
//
//   sonido -> VoiceFx --(salida 0)--> bus (BusNode) -> bus padre -> ... -> bus Master -> MasterFx -> altavoces
//                     \--(salida 1)--> Reverb -> bus Master
// -----------------------------------------------------------------------------

namespace {

constexpr float kPi = 3.14159265358979f;

// Biquad (RBJ) en forma directa transpuesta II.
struct Biquad {
    float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;
    std::array<float, 8> z1{};
    std::array<float, 8> z2{};

    void set(bool high, float cutoff, float rate) {
        const float w0 = 2.0f * kPi * std::clamp(cutoff, 10.0f, rate * 0.45f) / rate;
        const float cw = std::cos(w0);
        const float alpha = std::sin(w0) / (2.0f * 0.7071f);
        const float a0 = 1.0f + alpha;
        if (high) {
            b0 = (1.0f + cw) * 0.5f / a0;
            b1 = -(1.0f + cw) / a0;
        } else {
            b0 = (1.0f - cw) * 0.5f / a0;
            b1 = (1.0f - cw) / a0;
        }
        b2 = b0;
        a1 = -2.0f * cw / a0;
        a2 = (1.0f - alpha) / a0;
    }
    float process(float x, std::size_t c) {
        const float y = b0 * x + z1[c];
        z1[c] = b1 * x - a1 * y + z2[c];
        z2[c] = b2 * x - a2 * y;
        return y;
    }
    void reset() {
        z1.fill(0.0f);
        z2.fill(0.0f);
    }
};

// Efectos de un sonido.
struct VoiceFx {
    ma_node_base base;  // primero: el grafo lo trata como un ma_node
    ma_uint32 channels = 2;
    float rate = 48000.0f;
    // Ajustes (hilo principal -> hilo de audio). 0 = apagado.
    std::atomic<float> low_pass{0.0f};
    std::atomic<float> high_pass{0.0f};
    std::atomic<float> gain{1.0f};
    std::atomic<float> echo_delay{0.35f};
    std::atomic<float> echo_decay{0.45f};
    std::atomic<float> echo_wet{0.0f};
    std::atomic<float> send{0.0f};
    std::atomic<bool> paused{false};  // pausa del Play: callado y el eco se queda donde iba
    // Estado del hilo de audio.
    Biquad lp;
    Biquad hp;
    float lp_current = 0.0f;
    float hp_current = 0.0f;
    float gain_current = 1.0f;
    float send_current = 0.0f;
    std::vector<float> echo_buffer;  // 2 s
    ma_uint32 echo_pos = 0;
};

void voiceProcess(ma_node* node, const float** frames_in, ma_uint32* count_in, float** frames_out, ma_uint32* count_out) {
    VoiceFx& fx = *reinterpret_cast<VoiceFx*>(node);
    const ma_uint32 frames = *count_out;
    const ma_uint32 available = (frames_in != nullptr && frames_in[0] != nullptr && count_in != nullptr) ? *count_in : 0;
    const float* in = available > 0 ? frames_in[0] : nullptr;
    float* dry = frames_out[0];
    float* wet = frames_out[1];
    if (fx.paused.load(std::memory_order_relaxed)) {
        std::fill(dry, dry + static_cast<std::size_t>(frames) * fx.channels, 0.0f);
        std::fill(wet, wet + static_cast<std::size_t>(frames) * fx.channels, 0.0f);
        return;
    }
    const std::size_t ch = std::min<std::size_t>(fx.channels, 8);

    const float lp_target = fx.low_pass.load(std::memory_order_relaxed);
    const float hp_target = fx.high_pass.load(std::memory_order_relaxed);
    const bool lp_on = lp_target > 0.0f && lp_target < fx.rate * 0.45f;
    const bool hp_on = hp_target > 0.0f;
    if (lp_on && std::abs(lp_target - fx.lp_current) > fx.lp_current * 0.005f) {
        if (fx.lp_current <= 0.0f) fx.lp.reset();
        fx.lp.set(false, lp_target, fx.rate);
        fx.lp_current = lp_target;
    }
    if (!lp_on) fx.lp_current = 0.0f;
    if (hp_on && std::abs(hp_target - fx.hp_current) > fx.hp_current * 0.005f) {
        if (fx.hp_current <= 0.0f) fx.hp.reset();
        fx.hp.set(true, hp_target, fx.rate);
        fx.hp_current = hp_target;
    }
    if (!hp_on) fx.hp_current = 0.0f;

    const float echo_wet = fx.echo_wet.load(std::memory_order_relaxed);
    const float echo_decay = std::clamp(fx.echo_decay.load(std::memory_order_relaxed), 0.0f, 0.95f);
    const ma_uint32 capacity = static_cast<ma_uint32>(fx.echo_buffer.size() / std::max<std::size_t>(ch, 1));
    const ma_uint32 delay_frames =
        std::clamp(static_cast<ma_uint32>(fx.echo_delay.load(std::memory_order_relaxed) * fx.rate), 1u, std::max(capacity, 1u));
    const bool echo_on = echo_wet > 0.0f && capacity > 0;
    if (fx.echo_pos >= delay_frames) fx.echo_pos = 0;

    const float gain_target = fx.gain.load(std::memory_order_relaxed);
    const float send_target = fx.send.load(std::memory_order_relaxed);
    const float gain_step = frames > 0 ? (gain_target - fx.gain_current) / static_cast<float>(frames) : 0.0f;
    const float send_step = frames > 0 ? (send_target - fx.send_current) / static_cast<float>(frames) : 0.0f;

    for (ma_uint32 i = 0; i < frames; ++i) {
        fx.gain_current += gain_step;
        fx.send_current += send_step;
        for (std::size_t c = 0; c < fx.channels; ++c) {
            float x = (in != nullptr && i < available) ? in[i * fx.channels + c] : 0.0f;
            if (c < ch) {
                if (lp_on) x = fx.lp.process(x, c);
                if (hp_on) x = fx.hp.process(x, c);
                if (echo_on) {
                    float& slot = fx.echo_buffer[static_cast<std::size_t>(fx.echo_pos) * ch + c];
                    const float delayed = slot;
                    slot = x + delayed * echo_decay;
                    x += delayed * echo_wet;
                }
            }
            x *= fx.gain_current;
            dry[i * fx.channels + c] = x;
            wet[i * fx.channels + c] = x * fx.send_current;
        }
        if (echo_on) fx.echo_pos = (fx.echo_pos + 1) % delay_frames;
    }
    fx.gain_current = gain_target;
    fx.send_current = send_target;
}

ma_node_vtable kVoiceVtable = {voiceProcess, nullptr, 1, 2,
                               MA_NODE_FLAG_CONTINUOUS_PROCESSING | MA_NODE_FLAG_ALLOW_NULL_INPUT};

// Freeverb de Jezar: 8 filtros peine y 4 pasa-todo por canal (la reverberacion
// de las AudioReverbZone y la que se inserta en un bus).
struct FreeverbCore {
    struct Comb {
        std::vector<float> buffer;
        std::size_t index = 0;
        float store = 0.0f;
    };
    struct AllPass {
        std::vector<float> buffer;
        std::size_t index = 0;
    };
    std::array<std::array<Comb, 8>, 2> combs;
    std::array<std::array<AllPass, 4>, 2> allpasses;

    void setup(float rate) {
        static constexpr std::array<int, 8> kComb = {1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617};
        static constexpr std::array<int, 4> kAllPass = {556, 441, 341, 225};
        const float scale = rate / 44100.0f;
        for (int side = 0; side < 2; ++side) {
            const int spread = side == 0 ? 0 : 23;
            for (std::size_t i = 0; i < 8; ++i) {
                combs[side][i].buffer.assign(static_cast<std::size_t>((kComb[i] + spread) * scale) + 1, 0.0f);
            }
            for (std::size_t i = 0; i < 4; ++i) {
                allpasses[side][i].buffer.assign(static_cast<std::size_t>((kAllPass[i] + spread) * scale) + 1, 0.0f);
            }
        }
    }
    void clear() {
        for (auto& side : combs) {
            for (Comb& comb : side) {
                std::fill(comb.buffer.begin(), comb.buffer.end(), 0.0f);
                comb.store = 0.0f;
            }
        }
        for (auto& side : allpasses) {
            for (AllPass& ap : side) std::fill(ap.buffer.begin(), ap.buffer.end(), 0.0f);
        }
    }
    // Una muestra (ya escalada) -> izquierda y derecha.
    void process(float input, float feedback, float damp, std::array<float, 2>& side_out) {
        for (int side = 0; side < 2; ++side) {
            float sum = 0.0f;
            for (Comb& comb : combs[side]) {
                float& slot = comb.buffer[comb.index];
                const float y = slot;
                comb.store = y * (1.0f - damp) + comb.store * damp;
                slot = input + comb.store * feedback;
                if (++comb.index >= comb.buffer.size()) comb.index = 0;
                sum += y;
            }
            for (AllPass& ap : allpasses[side]) {
                float& slot = ap.buffer[ap.index];
                const float buffered = slot;
                slot = sum + buffered * 0.5f;
                sum = buffered - sum;
                if (++ap.index >= ap.buffer.size()) ap.index = 0;
            }
            side_out[side] = sum;
        }
    }
};

// Reverberacion de las AudioReverbZone (los envios de cada sonido).
struct ReverbFx {
    ma_node_base base;
    ma_uint32 channels = 2;
    std::atomic<float> room{0.5f};
    std::atomic<float> damping{0.5f};
    std::atomic<float> level{0.0f};
    // Vaciar la cola (fin del Play): lo pide el hilo principal, lo hace el de audio.
    std::atomic<std::uint32_t> flush{0};
    std::uint32_t flushed = 0;
    std::atomic<bool> paused{false};  // pausa del Play: la cola se queda donde iba
    float level_current = 0.0f;
    FreeverbCore core;

    void setup(float rate) { core.setup(rate); }
};

void reverbProcess(ma_node* node, const float** frames_in, ma_uint32* count_in, float** frames_out, ma_uint32* count_out) {
    ReverbFx& fx = *reinterpret_cast<ReverbFx*>(node);
    const ma_uint32 frames = *count_out;
    const ma_uint32 available = (frames_in != nullptr && frames_in[0] != nullptr && count_in != nullptr) ? *count_in : 0;
    const float* in = available > 0 ? frames_in[0] : nullptr;
    float* out = frames_out[0];
    if (const std::uint32_t flush = fx.flush.load(std::memory_order_acquire); flush != fx.flushed) {
        // Sin la cola de lo que sonaba (al volver a dar Play no reaparece).
        fx.flushed = flush;
        fx.core.clear();
        fx.level_current = 0.0f;
    }
    if (fx.paused.load(std::memory_order_relaxed)) {
        std::fill(out, out + static_cast<std::size_t>(frames) * fx.channels, 0.0f);
        return;
    }
    const float feedback = std::clamp(fx.room.load(std::memory_order_relaxed), 0.0f, 1.0f) * 0.28f + 0.7f;
    const float damp = std::clamp(fx.damping.load(std::memory_order_relaxed), 0.0f, 1.0f) * 0.4f;
    const float level_target = fx.level.load(std::memory_order_relaxed) * 3.0f;
    const float level_step = frames > 0 ? (level_target - fx.level_current) / static_cast<float>(frames) : 0.0f;
    const ma_uint32 ch = fx.channels;
    for (ma_uint32 i = 0; i < frames; ++i) {
        fx.level_current += level_step;
        float input = 0.0f;
        if (in != nullptr && i < available) {
            for (ma_uint32 c = 0; c < ch; ++c) input += in[i * ch + c];
            input /= static_cast<float>(std::max(ch, 1u));
        }
        input *= 0.015f;
        std::array<float, 2> side_out{};
        fx.core.process(input, feedback, damp, side_out);
        side_out[0] *= fx.level_current;
        side_out[1] *= fx.level_current;
        for (ma_uint32 c = 0; c < ch; ++c) {
            out[i * ch + c] = ch == 1 ? (side_out[0] + side_out[1]) * 0.5f : (c < 2 ? side_out[c] : 0.0f);
        }
    }
    fx.level_current = level_target;
}

ma_node_vtable kReverbVtable = {reverbProcess, nullptr, 1, 1,
                                MA_NODE_FLAG_CONTINUOUS_PROCESSING | MA_NODE_FLAG_ALLOW_NULL_INPUT};

// Todo lo que se oye: paso bajo general del AudioListener.
struct MasterFx {
    ma_node_base base;
    ma_uint32 channels = 2;
    float rate = 48000.0f;
    std::atomic<float> low_pass{0.0f};
    Biquad lp;
    float lp_current = 0.0f;
};

void masterProcess(ma_node* node, const float** frames_in, ma_uint32* count_in, float** frames_out, ma_uint32* count_out) {
    MasterFx& fx = *reinterpret_cast<MasterFx*>(node);
    const ma_uint32 frames = *count_out;
    const ma_uint32 available = (frames_in != nullptr && frames_in[0] != nullptr && count_in != nullptr) ? *count_in : 0;
    const float* in = available > 0 ? frames_in[0] : nullptr;
    float* out = frames_out[0];
    const float target = fx.low_pass.load(std::memory_order_relaxed);
    const bool on = target > 0.0f && target < fx.rate * 0.45f;
    if (on && std::abs(target - fx.lp_current) > fx.lp_current * 0.005f) {
        if (fx.lp_current <= 0.0f) fx.lp.reset();
        fx.lp.set(false, target, fx.rate);
        fx.lp_current = target;
    }
    if (!on) fx.lp_current = 0.0f;
    const std::size_t ch = std::min<std::size_t>(fx.channels, 8);
    for (ma_uint32 i = 0; i < frames; ++i) {
        for (std::size_t c = 0; c < fx.channels; ++c) {
            float x = (in != nullptr && i < available) ? in[i * fx.channels + c] : 0.0f;
            if (on && c < ch) x = fx.lp.process(x, c);
            out[i * fx.channels + c] = x;
        }
    }
}

ma_node_vtable kMasterVtable = {masterProcess, nullptr, 1, 1,
                                MA_NODE_FLAG_CONTINUOUS_PROCESSING | MA_NODE_FLAG_ALLOW_NULL_INPUT};

// Un bus del mezclador en el grafo: suma lo que le llega (voces, buses hijos,
// envios), pasa por sus efectos y su fader (el volumen propio con el silencio
// y el ducking; el de los padres lo ponen ellos) y sale por la salida 0 a su
// padre (Master: al MasterFx). Las salidas 1..4 son los envios. Mide lo que
// sale (pico y suma de cuadrados) para los vumetros.
//
//   voz -> VoiceFx -> bus -> bus padre -> ... -> Master -> MasterFx -> altavoces
//                  \-> Reverb (zonas) -> Master
constexpr ma_uint32 kBusOutputs = 1 + static_cast<ma_uint32>(kMaxBusSends);

struct BusNode {
    ma_node_base base;  // primero: el grafo lo trata como un ma_node
    ma_uint32 channels = 2;
    float rate = 48000.0f;
    bool ok = false;
    std::uint64_t serial = 0;  // para saber a que nodo va conectado cada cosa
    // Ajustes (hilo principal -> hilo de audio).
    std::atomic<float> gain{1.0f};
    std::atomic<float> high_pass{0.0f};  // Hz, 0 = apagado
    std::atomic<float> low_pass{0.0f};
    std::atomic<bool> comp_on{false};
    std::atomic<float> comp_threshold{-18.0f};
    std::atomic<float> comp_ratio{4.0f};
    std::atomic<float> comp_attack{0.01f};
    std::atomic<float> comp_release{0.15f};
    std::atomic<float> comp_makeup{1.0f};  // lineal
    std::atomic<bool> reverb_on{false};
    std::atomic<float> reverb_room{0.6f};
    std::atomic<float> reverb_damping{0.5f};
    std::atomic<float> reverb_wet{0.3f};
    std::atomic<float> reverb_dry{1.0f};
    std::atomic<FreeverbCore*> reverb_core{nullptr};  // se crea en el hilo principal la primera vez
    std::unique_ptr<FreeverbCore> reverb_storage;
    std::atomic<bool> limiter_on{false};
    std::atomic<float> limiter_ceiling{0.89f};  // lineal
    std::atomic<float> limiter_release{0.05f};
    std::array<std::atomic<float>, kMaxBusSends> send_level{};
    std::array<std::atomic<bool>, kMaxBusSends> send_pre{};
    std::atomic<bool> paused{false};
    std::atomic<std::uint32_t> flush{0};
    // Medidor (hilo de audio -> principal; se vacia al leerlo con exchange).
    // Revision: el hilo de audio suma con compare_exchange (antes load + store:
    // si el principal lo vaciaba en medio, un bloque se perdia o contaba dos
    // veces) y la suma de cuadrados va con sus frames en un solo atomico
    // (frames arriba, bits del float abajo): el RMS nunca mezcla dos lecturas.
    std::atomic<float> meter_peak{0.0f};
    std::atomic<std::uint64_t> meter_acc{0};
    // Estado del hilo de audio.
    std::uint32_t flushed = 0;
    Biquad lp;
    Biquad hp;
    float lp_current = 0.0f;
    float hp_current = 0.0f;
    float gain_current = 1.0f;
    float comp_env = 0.0f;
    float limiter_env = 0.0f;
    float reverb_wet_current = 0.0f;
    std::array<float, kMaxBusSends> send_current{};
    // Conexiones de ahora (hilo principal): serial del destino (0 = ninguno).
    std::uint64_t attached_parent = 0;
    std::array<std::uint64_t, kMaxBusSends> attached_sends{};
    // Bus al que sirve ahora (hilo principal; los nodos se reutilizan por indice).
    std::string key;

    BusNode() {
        for (auto& s : send_level) s.store(0.0f, std::memory_order_relaxed);
        for (auto& s : send_pre) s.store(false, std::memory_order_relaxed);
    }
};

void busProcess(ma_node* node, const float** frames_in, ma_uint32* count_in, float** frames_out, ma_uint32* count_out) {
    BusNode& b = *reinterpret_cast<BusNode*>(node);
    const ma_uint32 frames = *count_out;
    const ma_uint32 available = (frames_in != nullptr && frames_in[0] != nullptr && count_in != nullptr) ? *count_in : 0;
    const float* in = available > 0 ? frames_in[0] : nullptr;
    const ma_uint32 channels = b.channels;
    const std::size_t total = static_cast<std::size_t>(frames) * channels;
    FreeverbCore* verb = b.reverb_core.load(std::memory_order_acquire);
    if (const std::uint32_t flush = b.flush.load(std::memory_order_acquire); flush != b.flushed) {
        // Fin del Play (o el nodo pasa a otro bus): sin colas (reverberacion, compresor, filtros).
        b.flushed = flush;
        if (verb != nullptr) verb->clear();
        b.lp.reset();
        b.hp.reset();
        b.comp_env = b.limiter_env = 0.0f;
    }
    if (b.paused.load(std::memory_order_relaxed)) {
        for (ma_uint32 o = 0; o < kBusOutputs; ++o) std::fill(frames_out[o], frames_out[o] + total, 0.0f);
        return;
    }
    const std::size_t ch = std::min<std::size_t>(channels, 8);

    const float lp_target = b.low_pass.load(std::memory_order_relaxed);
    const float hp_target = b.high_pass.load(std::memory_order_relaxed);
    const bool lp_on = lp_target > 0.0f && lp_target < b.rate * 0.45f;
    const bool hp_on = hp_target > 0.0f;
    if (lp_on && std::abs(lp_target - b.lp_current) > b.lp_current * 0.005f) {
        if (b.lp_current <= 0.0f) b.lp.reset();
        b.lp.set(false, lp_target, b.rate);
        b.lp_current = lp_target;
    }
    if (!lp_on) b.lp_current = 0.0f;
    if (hp_on && std::abs(hp_target - b.hp_current) > b.hp_current * 0.005f) {
        if (b.hp_current <= 0.0f) b.hp.reset();
        b.hp.set(true, hp_target, b.rate);
        b.hp_current = hp_target;
    }
    if (!hp_on) b.hp_current = 0.0f;

    const bool comp_on = b.comp_on.load(std::memory_order_relaxed);
    const float comp_threshold = b.comp_threshold.load(std::memory_order_relaxed);
    const float comp_slope = 1.0f - 1.0f / std::clamp(b.comp_ratio.load(std::memory_order_relaxed), 1.0f, 100.0f);
    const float comp_att = std::exp(-1.0f / (std::max(b.comp_attack.load(std::memory_order_relaxed), 1e-4f) * b.rate));
    const float comp_rel = std::exp(-1.0f / (std::max(b.comp_release.load(std::memory_order_relaxed), 1e-3f) * b.rate));
    const float comp_makeup = b.comp_makeup.load(std::memory_order_relaxed);
    const bool verb_on = verb != nullptr && b.reverb_on.load(std::memory_order_relaxed);
    const float verb_feedback = std::clamp(b.reverb_room.load(std::memory_order_relaxed), 0.0f, 1.0f) * 0.28f + 0.7f;
    const float verb_damp = std::clamp(b.reverb_damping.load(std::memory_order_relaxed), 0.0f, 1.0f) * 0.4f;
    const float verb_dry = verb_on ? std::clamp(b.reverb_dry.load(std::memory_order_relaxed), 0.0f, 1.0f) : 1.0f;
    const float verb_wet_target = verb_on ? std::clamp(b.reverb_wet.load(std::memory_order_relaxed), 0.0f, 1.0f) * 3.0f : 0.0f;
    const float verb_wet_step = frames > 0 ? (verb_wet_target - b.reverb_wet_current) / static_cast<float>(frames) : 0.0f;
    const bool lim_on = b.limiter_on.load(std::memory_order_relaxed);
    const float lim_ceiling = std::clamp(b.limiter_ceiling.load(std::memory_order_relaxed), 0.01f, 4.0f);
    const float lim_rel = std::exp(-1.0f / (std::max(b.limiter_release.load(std::memory_order_relaxed), 1e-3f) * b.rate));

    const float gain_target = b.gain.load(std::memory_order_relaxed);
    const float gain_step = frames > 0 ? (gain_target - b.gain_current) / static_cast<float>(frames) : 0.0f;
    std::array<float, kMaxBusSends> send_target{};
    std::array<float, kMaxBusSends> send_step{};
    std::array<bool, kMaxBusSends> send_pre{};
    std::array<bool, kMaxBusSends> send_on{};
    for (std::size_t k = 0; k < kMaxBusSends; ++k) {
        send_target[k] = b.send_level[k].load(std::memory_order_relaxed);
        send_pre[k] = b.send_pre[k].load(std::memory_order_relaxed);
        send_step[k] = frames > 0 ? (send_target[k] - b.send_current[k]) / static_cast<float>(frames) : 0.0f;
        // Revision: un envio sin nivel (lo normal: ninguno) no se calcula muestra
        // a muestra; su salida va en silencio de una vez.
        send_on[k] = send_target[k] > 0.0f || b.send_current[k] > 0.0f;
        if (!send_on[k]) std::fill(frames_out[1 + k], frames_out[1 + k] + total, 0.0f);
    }

    float peak = 0.0f;
    float sum = 0.0f;
    std::array<float, 8> x{};
    for (ma_uint32 i = 0; i < frames; ++i) {
        b.gain_current += gain_step;
        b.reverb_wet_current += verb_wet_step;
        for (std::size_t k = 0; k < kMaxBusSends; ++k) {
            if (send_on[k]) b.send_current[k] += send_step[k];
        }
        const float* src = (in != nullptr && i < available) ? in + static_cast<std::size_t>(i) * channels : nullptr;
        for (std::size_t c = 0; c < ch; ++c) {
            float v = src != nullptr ? src[c] : 0.0f;
            if (hp_on) v = b.hp.process(v, c);
            if (lp_on) v = b.lp.process(v, c);
            x[c] = v;
        }
        if (comp_on) {
            float level = 0.0f;
            for (std::size_t c = 0; c < ch; ++c) level = std::max(level, std::abs(x[c]));
            const float coef = level > b.comp_env ? comp_att : comp_rel;
            b.comp_env = coef * b.comp_env + (1.0f - coef) * level;
            const float over = linearToDb(b.comp_env) - comp_threshold;
            const float g = (over > 0.0f ? dbToLinear(-over * comp_slope) : 1.0f) * comp_makeup;
            for (std::size_t c = 0; c < ch; ++c) x[c] *= g;
        }
        if (verb != nullptr && (verb_on || b.reverb_wet_current > 1e-6f)) {
            float mono = 0.0f;
            for (std::size_t c = 0; c < ch; ++c) mono += x[c];
            mono = mono / static_cast<float>(std::max<std::size_t>(ch, 1)) * 0.015f;
            std::array<float, 2> side{};
            verb->process(mono, verb_feedback, verb_damp, side);
            for (std::size_t c = 0; c < ch; ++c) {
                const float wet = ch == 1 ? (side[0] + side[1]) * 0.5f : (c < 2 ? side[c] : 0.0f);
                x[c] = x[c] * verb_dry + wet * b.reverb_wet_current;
            }
        }
        const std::size_t base_index = static_cast<std::size_t>(i) * channels;
        // Envios antes del fader.
        for (std::size_t k = 0; k < kMaxBusSends; ++k) {
            if (!send_on[k] || !send_pre[k]) continue;
            float* out = frames_out[1 + k] + base_index;
            for (std::size_t c = 0; c < channels; ++c) out[c] = (c < ch ? x[c] : (src != nullptr ? src[c] : 0.0f)) * b.send_current[k];
        }
        float limiter_gain = 1.0f;
        if (lim_on) {
            float level = 0.0f;
            for (std::size_t c = 0; c < ch; ++c) level = std::max(level, std::abs(x[c] * b.gain_current));
            b.limiter_env = level > b.limiter_env ? level : lim_rel * b.limiter_env + (1.0f - lim_rel) * level;
            if (b.limiter_env > lim_ceiling) limiter_gain = lim_ceiling / b.limiter_env;
        }
        float* out0 = frames_out[0] + base_index;
        for (std::size_t c = 0; c < channels; ++c) {
            float v = (c < ch ? x[c] : (src != nullptr ? src[c] : 0.0f)) * b.gain_current;
            if (lim_on) v = std::clamp(v * limiter_gain, -lim_ceiling, lim_ceiling);
            out0[c] = v;
            peak = std::max(peak, std::abs(v));
            sum += v * v;
        }
        // Envios despues del fader (y del limitador).
        for (std::size_t k = 0; k < kMaxBusSends; ++k) {
            if (!send_on[k] || send_pre[k]) continue;
            float* out = frames_out[1 + k] + base_index;
            for (std::size_t c = 0; c < channels; ++c) out[c] = out0[c] * b.send_current[k];
        }
    }
    b.gain_current = gain_target;
    b.reverb_wet_current = verb_wet_target;
    for (std::size_t k = 0; k < kMaxBusSends; ++k) b.send_current[k] = send_on[k] ? send_target[k] : 0.0f;
    // Medidor: acumula hasta que el hilo principal lo lea (y lo vacie).
    float held = b.meter_peak.load(std::memory_order_relaxed);
    while (peak > held && !b.meter_peak.compare_exchange_weak(held, peak, std::memory_order_relaxed)) {}
    std::uint64_t acc = b.meter_acc.load(std::memory_order_relaxed);
    for (;;) {
        const float total_sum = std::bit_cast<float>(static_cast<std::uint32_t>(acc & 0xFFFFFFFFull)) + sum;
        const std::uint64_t total_frames = (acc >> 32) + frames;
        const std::uint64_t next = (std::min<std::uint64_t>(total_frames, 0xFFFFFFFFull) << 32) |
                                   static_cast<std::uint64_t>(std::bit_cast<std::uint32_t>(total_sum));
        if (b.meter_acc.compare_exchange_weak(acc, next, std::memory_order_relaxed)) break;
    }
}

ma_node_vtable kBusVtable = {busProcess, nullptr, 1, static_cast<ma_uint8>(kBusOutputs),
                             MA_NODE_FLAG_CONTINUOUS_PROCESSING | MA_NODE_FLAG_ALLOW_NULL_INPUT};

// Audio de un video como ma_data_source: un lector de un AudioStream. Declara
// la frecuencia y los canales nativos de la pista (o 1 si es espacial: se
// mezcla a mono antes del espacializador); ma_sound convierte y aplica el
// pitch. Nunca termina: si falta audio, silencio. Hilo de audio: sin memoria
// nueva ni mutex.
struct StreamSource {
    ma_data_source_base base;  // primero: miniaudio lo trata como un ma_data_source
    AudioStream* stream = nullptr;
    int reader = -1;
    ma_uint32 channels = 2;  // los que declara
    ma_uint32 rate = 48000;
};

ma_result streamRead(ma_data_source* source, void* frames_out, ma_uint64 frame_count, ma_uint64* frames_read) {
    StreamSource& s = *reinterpret_cast<StreamSource*>(source);
    float* out = static_cast<float*>(frames_out);
    const ma_uint32 src_channels = s.stream != nullptr ? s.stream->channels() : s.channels;
    if (s.stream == nullptr) {
        std::fill(out, out + frame_count * s.channels, 0.0f);
    } else if (src_channels == s.channels) {
        s.stream->read(s.reader, out, static_cast<std::size_t>(frame_count));
    } else {
        // Mezcla a mono por bloques (buffer en la pila).
        std::array<float, 2048> scratch;
        const std::size_t chunk = std::max<std::size_t>(scratch.size() / src_channels, 1);
        ma_uint64 done = 0;
        while (done < frame_count) {
            const std::size_t n = static_cast<std::size_t>(std::min<ma_uint64>(frame_count - done, chunk));
            s.stream->read(s.reader, scratch.data(), n);
            const float scale = 1.0f / static_cast<float>(src_channels);
            for (std::size_t i = 0; i < n; ++i) {
                float sum = 0.0f;
                for (ma_uint32 c = 0; c < src_channels; ++c) sum += scratch[i * src_channels + c];
                out[(done + i) * s.channels] = sum * scale;
                for (ma_uint32 c = 1; c < s.channels; ++c) out[(done + i) * s.channels + c] = sum * scale;
            }
            done += n;
        }
    }
    if (frames_read != nullptr) *frames_read = frame_count;
    return MA_SUCCESS;
}

ma_result streamSeek(ma_data_source*, ma_uint64) { return MA_SUCCESS; }  // un stream no se busca (lo hace el video)

ma_result streamFormat(ma_data_source* source, ma_format* format, ma_uint32* channels, ma_uint32* rate,
                       ma_channel* channel_map, size_t channel_map_cap) {
    const StreamSource& s = *reinterpret_cast<StreamSource*>(source);
    if (format != nullptr) *format = ma_format_f32;
    if (channels != nullptr) *channels = s.channels;
    if (rate != nullptr) *rate = s.rate;
    if (channel_map != nullptr) ma_channel_map_init_standard(ma_standard_channel_map_default, channel_map, channel_map_cap, s.channels);
    return MA_SUCCESS;
}

ma_result streamCursor(ma_data_source*, ma_uint64* cursor) {
    if (cursor != nullptr) *cursor = 0;
    return MA_NOT_IMPLEMENTED;
}

ma_result streamLength(ma_data_source*, ma_uint64* length) {
    if (length != nullptr) *length = 0;  // desconocida
    return MA_NOT_IMPLEMENTED;
}

ma_data_source_vtable kStreamVtable = {streamRead, streamSeek, streamFormat, streamCursor, streamLength, nullptr, 0};

// -----------------------------------------------------------------------------
// Buses del mezclador. El arbol se calcula en el hilo principal; cada bus es
// un nodo del grafo (BusNode) que aplica su fader (volumen, silencio y
// ducking, fundido por bloque), sus efectos y sus envios. Si un nodo no se
// pudo crear, el volumen que llega al bus (gain) va en la ganancia de la voz
// (VoiceFx::gain), como antes. Con todo a 1 y sin efectos se oye igual que sin
// buses.
// -----------------------------------------------------------------------------

std::string lowerAscii(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

// Los nombres de Unity/Unreal en ingles -> el bus de serie (en minusculas); nullptr si no es un alias.
const char* busAlias(const std::string& key) {
    static const std::pair<const char*, const char*> kAliases[] = {
        {"music", "musica"},     {"música", "musica"},  {"sfx", "efectos"},     {"effects", "efectos"},
        {"fx", "efectos"},       {"ambient", "ambiente"}, {"ambience", "ambiente"}, {"environment", "ambiente"},
        {"voice", "voces"},      {"voices", "voces"},   {"dialogue", "voces"},  {"dialog", "voces"},
        {"voz", "voces"},        {"interfaz", "ui"},    {"interface", "ui"},    {"main", "master"}};
    for (const auto& [from, to] : kAliases) {
        if (key == from) return to;
    }
    return nullptr;
}

std::string canonicalBus(const std::string& name) {
    const std::string key = lowerAscii(name);
    const char* alias = busAlias(key);
    return alias != nullptr ? std::string(alias) : key;
}

struct Mixer {
    struct Bus {
        std::string name;
        std::string key;  // en minusculas
        int parent = -1;
        float volume = 1.0f;
        bool mute = false;
        bool builtin = false;
        float duck = 1.0f;   // producto de los ducking que le tocan (suavizado)
        float gain = 1.0f;   // el que llega (calculado en refresh)
        float level = 0.0f;  // lo que suena por el este frame (para el ducking)
        float level_next = 0.0f;
        // Fundido de una instantanea (en dB).
        bool fading = false;
        float fade_from_db = 0.0f, fade_to_db = 0.0f, fade_time = 0.0f, fade_duration = 0.0f;
        // audiofis 2: solo, efectos y envios (al bus `target`).
        bool solo = false;
        bool solo_pass = true;  // lo que va directo a este bus se oye (sin solo, o en un bus en solo o bajo uno)
        AudioBusEffects effects;
        struct Send {
            int target = -1;
            float level = 1.0f;
            bool pre_fader = false;
        };
        std::vector<Send> sends;
        float own_gain = 1.0f;     // el de su fader: volumen, silencio y ducking (sin los padres)
        float below_master = 1.0f; // gain sin el fader de Master (lo que manda a la reverberacion de las zonas)
        AudioBusMeter meter;       // lo ultimo medido (pollMeters)
        // Lo que llega a los altavoces desde este bus por el camino mas fuerte
        // (su padre o un envio): un bus a 0 con un envio antes del fader se
        // sigue oyendo por el envio. Sin envios es `gain`. Para virtualizar voces.
        float reach = 1.0f;
    };
    struct Duck {
        int id = 0;
        int trigger = -1;
        int target = -1;
        float amount_db = -12.0f;
        float attack = 0.08f;
        float release = 0.6f;
        float threshold = 0.01f;
        float current = 1.0f;  // ganancia que aplica ahora
    };
    std::vector<Bus> buses;
    std::vector<Duck> ducks;
    int next_duck = 1;
    std::unordered_map<std::string, std::vector<std::pair<std::string, float>>> snapshots;
    std::uint64_t version = 1;  // sube con cada cambio de estructura (las voces vuelven a buscar su bus)

    Mixer() { reset(); }

    void reset() {
        buses.clear();
        ducks.clear();
        snapshots.clear();
        add(mixer::kMaster, -1, true);
        for (const char* name : {mixer::kMusic, mixer::kEffects, mixer::kAmbient, mixer::kVoices, mixer::kUi}) add(name, 0, true);
        ++version;
        refresh();
    }

    int add(const std::string& name, int parent, bool builtin) {
        Bus b;
        b.name = name;
        b.key = lowerAscii(name);
        b.parent = parent;
        b.builtin = builtin;
        buses.push_back(std::move(b));
        ++version;
        return static_cast<int>(buses.size()) - 1;
    }

    // Nombre del juego -> bus (minusculas, y los nombres de Unity/Unreal en ingles).
    int find(const std::string& name) const {
        if (name.empty()) return -1;
        std::string key = lowerAscii(name);
        for (int pass = 0; pass < 2; ++pass) {
            for (std::size_t i = 0; i < buses.size(); ++i) {
                if (buses[i].key == key) return static_cast<int>(i);
            }
            if (pass == 1) break;
            const char* alias = busAlias(key);
            if (alias == nullptr) break;
            key = alias;
        }
        return -1;
    }

    // El bus de una fuente: vacio = Efectos; uno que no existe se crea bajo
    // Master (los buses propios del juego salen solos al usarlos).
    int resolve(const std::string& name, int fallback) {
        if (name.empty()) return fallback;
        const int found = find(name);
        if (found >= 0) return found;
        std::cerr << "[Audio] Bus nuevo \"" << name << "\" (bajo Master)\n";
        const int index = add(name, 0, false);
        refresh();
        return index;
    }

    bool ancestorOf(int ancestor, int bus) const {
        for (int b = bus; b >= 0; b = buses[static_cast<std::size_t>(b)].parent) {
            if (b == ancestor) return true;
        }
        return false;
    }

    // Se llega de `from` a `to` subiendo por los padres o siguiendo envios.
    bool reaches(int from, int to) const {
        std::vector<char> seen(buses.size(), 0);
        std::vector<int> stack{from};
        while (!stack.empty()) {
            const int b = stack.back();
            stack.pop_back();
            if (b < 0 || b >= static_cast<int>(buses.size()) || seen[static_cast<std::size_t>(b)]) continue;
            if (b == to) return true;
            seen[static_cast<std::size_t>(b)] = 1;
            const Bus& bus = buses[static_cast<std::size_t>(b)];
            stack.push_back(bus.parent);
            for (const Bus::Send& send : bus.sends) stack.push_back(send.target);
        }
        return false;
    }

    // Algun ducking quedaria entre un bus y uno de sus padres (se bajaria a si mismo).
    bool duckingLoops() const {
        for (const Duck& d : ducks) {
            if (d.trigger < 0 || d.target < 0) continue;
            if (ancestorOf(d.target, d.trigger) || ancestorOf(d.trigger, d.target)) return true;
        }
        return false;
    }

    // gain de cada bus: el suyo por el de su padre (los padres van antes en la lista o no).
    void refresh() {
        std::vector<int> state(buses.size(), 0);  // 0 = sin calcular, 1 = calculando, 2 = listo
        const std::function<float(int)> compute = [&](int i) -> float {
            Bus& b = buses[static_cast<std::size_t>(i)];
            if (state[static_cast<std::size_t>(i)] == 2) return b.gain;
            state[static_cast<std::size_t>(i)] = 1;
            float parent_gain = 1.0f;
            if (b.parent >= 0 && state[static_cast<std::size_t>(b.parent)] != 1) parent_gain = compute(b.parent);
            b.own_gain = (b.mute ? 0.0f : std::max(b.volume, 0.0f)) * std::max(b.duck, 0.0f);
            b.gain = b.own_gain * parent_gain;
            state[static_cast<std::size_t>(i)] = 2;
            return b.gain;
        };
        for (std::size_t i = 0; i < buses.size(); ++i) compute(static_cast<int>(i));
        // Lo que manda cada bus a la reverberacion de las zonas, que entra
        // en Master: su gain sin el fader de Master (ese lo pone Master).
        for (Bus& b : buses) {
            float g = 1.0f;
            int guard = 0;
            for (int x = static_cast<int>(&b - buses.data()); x > 0 && guard < 256; x = buses[static_cast<std::size_t>(x)].parent, ++guard) {
                g *= buses[static_cast<std::size_t>(x)].own_gain;
                if (buses[static_cast<std::size_t>(x)].parent < 0) break;
            }
            b.below_master = g;
        }
        // Lo que llega a los altavoces por el camino mas fuerte (padre o envios; sin ciclos).
        std::fill(state.begin(), state.end(), 0);
        const std::function<float(int)> reach_of = [&](int i) -> float {
            Bus& b = buses[static_cast<std::size_t>(i)];
            if (state[static_cast<std::size_t>(i)] == 2) return b.reach;
            if (state[static_cast<std::size_t>(i)] == 1) return 0.0f;  // ciclo (no deberia haberlo)
            state[static_cast<std::size_t>(i)] = 1;
            float r = b.own_gain * (b.parent >= 0 ? reach_of(b.parent) : 1.0f);
            for (const Bus::Send& s : b.sends) {
                if (s.target < 0 || s.target >= static_cast<int>(buses.size())) continue;
                r = std::max(r, (s.pre_fader ? 1.0f : b.own_gain) * std::max(s.level, 0.0f) * reach_of(s.target));
            }
            b.reach = r;
            state[static_cast<std::size_t>(i)] = 2;
            return r;
        };
        for (std::size_t i = 0; i < buses.size(); ++i) reach_of(static_cast<int>(i));
        // Solo: con alguno en solo, solo pasa lo que va por ellos o por debajo.
        bool any_solo = false;
        for (const Bus& b : buses) any_solo = any_solo || b.solo;
        for (Bus& b : buses) {
            bool pass = !any_solo;
            int guard = 0;
            for (int x = static_cast<int>(&b - buses.data()); !pass && x >= 0 && guard < 256; x = buses[static_cast<std::size_t>(x)].parent, ++guard) {
                pass = buses[static_cast<std::size_t>(x)].solo;
            }
            b.solo_pass = pass;
        }
    }

    bool soloPass(int bus) const { return bus < 0 || bus >= static_cast<int>(buses.size()) || buses[static_cast<std::size_t>(bus)].solo_pass; }
    float belowMaster(int bus) const {
        return bus >= 0 && bus < static_cast<int>(buses.size()) ? buses[static_cast<std::size_t>(bus)].below_master : 1.0f;
    }

    float gain(int bus) const { return bus >= 0 && bus < static_cast<int>(buses.size()) ? buses[static_cast<std::size_t>(bus)].gain : 1.0f; }
    float reach(int bus) const { return bus >= 0 && bus < static_cast<int>(buses.size()) ? buses[static_cast<std::size_t>(bus)].reach : 1.0f; }

    // Lo que suena por un bus cuenta tambien para sus padres (ducking por Musica o por Master).
    void report(int bus, float audible) {
        for (int b = bus; b >= 0; b = buses[static_cast<std::size_t>(b)].parent) {
            float& level = buses[static_cast<std::size_t>(b)].level_next;
            level = std::max(level, audible);
        }
    }

    void update(float dt) {
        for (Bus& b : buses) {
            b.level = b.level_next;
            b.level_next = 0.0f;
            if (!b.fading) continue;
            b.fade_time += std::max(dt, 0.0f);
            const float t = b.fade_duration > 1e-5f ? std::clamp(b.fade_time / b.fade_duration, 0.0f, 1.0f) : 1.0f;
            const float db = b.fade_from_db + (b.fade_to_db - b.fade_from_db) * t;
            b.volume = t >= 1.0f ? dbToLinear(b.fade_to_db) : dbToLinear(db);
            if (t >= 1.0f) b.fading = false;
        }
        for (Bus& b : buses) b.duck = 1.0f;
        for (Duck& d : ducks) {
            if (d.trigger < 0 || d.target < 0 || d.trigger >= static_cast<int>(buses.size()) ||
                d.target >= static_cast<int>(buses.size()))
                continue;
            const bool active = buses[static_cast<std::size_t>(d.trigger)].level > std::max(d.threshold, 0.0f);
            const float goal = active ? dbToLinear(std::min(d.amount_db, 0.0f)) : 1.0f;
            const float time = active ? d.attack : d.release;
            // Lineal en dB: `time` segundos para recorrer toda la bajada.
            if (time <= 1e-4f || dt <= 0.0f) {
                d.current = dt > 0.0f || time <= 1e-4f ? goal : d.current;
            } else {
                const float span = std::max(-std::min(d.amount_db, 0.0f), 1.0f);
                const float step = span * dt / time;
                float now_db = linearToDb(d.current);
                const float goal_db = linearToDb(goal);
                now_db = now_db < goal_db ? std::min(now_db + step, goal_db) : std::max(now_db - step, goal_db);
                d.current = (goal >= 1.0f && now_db >= -1e-3f) ? 1.0f : dbToLinear(now_db);
            }
            buses[static_cast<std::size_t>(d.target)].duck *= d.current;
        }
        refresh();
    }
};

}  // namespace

struct AudioSystem::Impl {
    ma_engine engine{};
    bool ok = false;
    bool running = false;
    bool paused = false;
    std::filesystem::path root;
    ma_uint32 channels = 2;
    float rate = 48000.0f;
    MasterFx master;
    ReverbFx reverb;
    bool master_ok = false;
    bool reverb_ok = false;
    OcclusionQuery occlusion_query;

    // Lo que dice el AudioListener este frame.
    AudioListener listener;
    bool listener_found = false;
    ecs::Entity listener_entity;
    Vec3 listener_position{};

    struct Voice {
        ma_sound sound{};
        bool loaded = false;
        VoiceFx fx;
        bool fx_ok = false;
        std::string clip;
        Vec3 last_position{};
        bool has_position = false;
        // Oclusion (paredes suavizadas y el objetivo del ultimo rayo).
        float walls = 0.0f;
        float walls_target = 0.0f;
        float query_timer = 0.0f;
        bool queried = false;
        // Sonidos sueltos: sus ajustes y su sitio.
        AudioSource settings;
        Vec3 position{};
        // Virtualizacion (audio.MaxVoices): sonando para el juego pero sin
        // mezclarse; su tiempo sigue avanzando y vuelve donde tocaria.
        bool virtual_voice = false;
        double virtual_since = 0.0;
        ma_uint64 virtual_cursor = 0;
        float audible = 0.0f;  // volumen que llega al oyente (este frame)
        bool held = false;     // parada por la pausa del Play (vuelve al quitarla)
        bool stream = false;   // voz de streaming (video): no la calla su propio stream
        bool decoded = false;  // entero en memoria (MA_SOUND_FLAG_DECODE): releaseIdleVoices
        // Bus del mezclador (cache del nombre de AudioSource::bus).
        int bus = -1;
        std::uint64_t bus_version = 0;
        std::string bus_name;
        std::uint64_t routed = 0;  // serial del nodo del bus al que va conectada (0 = ninguno)
        ~Voice() {
            if (loaded) ma_sound_uninit(&sound);
            if (fx_ok) ma_node_uninit(&fx.base, nullptr);
        }
    };
    std::unordered_map<entt::entity, std::unique_ptr<Voice>> voices;
    // Buses del mezclador (setBusVolume...).
    Mixer mixer;
    int busOf(Voice& v, const AudioSource& s) {
        if (v.bus_version != mixer.version || v.bus_name != s.bus || v.bus < 0) {
            v.bus_name = s.bus;
            v.bus = mixer.resolve(s.bus, std::max(mixer.find(mixer::kEffects), 0));
            v.bus_version = mixer.version;
        }
        return v.bus;
    }
    double clock = 0.0;  // segundos de juego (para el tiempo de las voces virtuales)
    std::size_t real_voices = 0;
    std::size_t virtual_voices = 0;

    // Lo que se oye de una fuente desde el oyente: volumen por la caida con
    // la distancia (0 fuera de su alcance).
    static float audibility(const AudioSource& s, const Vec3& source, const Vec3& listener) {
        if (s.mute) return 0.0f;
        const float volume = std::max(s.volume, 0.0f);
        if (!s.spatial) return volume;
        const float distance = core::length(source - listener);
        const float min_d = std::max(s.min_distance, 0.01f);
        const float max_d = std::max(s.max_distance, min_d + 0.01f);
        if (distance >= max_d) return 0.0f;
        return volume * std::min(1.0f, min_d / std::max(distance, min_d));
    }

    // Deja sonar de verdad solo las mas audibles; las demas pasan a virtuales.
    void virtualizeVoices() {
        const int max_voices = std::max(g_max_voices.get(), 1);
        std::vector<Voice*> wanted;
        for (auto& [handle, v] : voices) {
            if (!v->loaded) continue;
            if (v->virtual_voice || ma_sound_is_playing(&v->sound)) wanted.push_back(v.get());
        }
        std::sort(wanted.begin(), wanted.end(), [](const Voice* a, const Voice* b) { return a->audible > b->audible; });
        real_voices = virtual_voices = 0;
        for (std::size_t i = 0; i < wanted.size(); ++i) {
            Voice& v = *wanted[i];
            const bool keep_real = static_cast<int>(i) < max_voices && v.audible > 1e-4f;
            if (keep_real) {
                if (v.virtual_voice) devirtualize(v);
                if (!v.virtual_voice) ++real_voices;
            } else {
                if (!v.virtual_voice) {
                    ma_sound_get_cursor_in_pcm_frames(&v.sound, &v.virtual_cursor);
                    ma_sound_stop(&v.sound);
                    v.virtual_voice = true;
                    v.virtual_since = clock;
                }
                ++virtual_voices;
            }
        }
    }

    void devirtualize(Voice& v) {
        ma_uint32 rate = 0;
        ma_sound_get_data_format(&v.sound, nullptr, nullptr, &rate, nullptr, 0);
        ma_uint64 length = 0;
        ma_sound_get_length_in_pcm_frames(&v.sound, &length);
        const double elapsed = std::max(clock - v.virtual_since, 0.0) * static_cast<double>(std::max(rate, 1u));
        ma_uint64 cursor = v.virtual_cursor + static_cast<ma_uint64>(elapsed);
        v.virtual_voice = false;
        if (length > 0 && cursor >= length) {
            if (!ma_sound_is_looping(&v.sound)) return;  // ya habria terminado
            cursor %= length;
        }
        ma_sound_seek_to_pcm_frame(&v.sound, cursor);
        ma_sound_start(&v.sound);
    }
    std::vector<std::unique_ptr<Voice>> one_shots;
    std::unique_ptr<Voice> preview;
    Vec3 listener_last{};
    bool listener_has_last = false;
    float reverb_level = 0.0f;
    // Lluvia, viento y truenos del ambiente (sintetizados, al master).
    WeatherAudio weather_audio;

    // --- Voces de streaming (audio de los videos) ---
    // Aparte de `voices`: no se virtualizan (no se puede buscar en un stream),
    // no cuentan para audio.MaxVoices y no las toca la recarga por clip.
    struct StreamEntry {
        std::shared_ptr<AudioStream> stream;
        int reader = -1;
        StreamVoice config;
        StreamSource source{};
        bool source_ok = false;
        bool spatial = false;  // con el que se creo el sonido (cambiarlo lo vuelve a crear)
        std::unique_ptr<Voice> voice;

        void release() {
            voice.reset();  // ma_sound_uninit: el hilo de audio ya no lee
            if (source_ok) ma_data_source_uninit(&source.base);
            source_ok = false;
        }
        ~StreamEntry() {
            release();
            if (stream && reader >= 0) stream->removeReader(reader);  // despues de ma_sound_uninit
        }
    };
    std::unordered_map<int, std::unique_ptr<StreamEntry>> stream_voices;
    int next_stream_handle = 1;  // nunca se reutiliza: un handle viejo no encuentra nada

    // El clip propio de la fuente se calla mientras un video suena por ella.
    // Mismo mundo y mismo handle (la vista previa del editor puede ir en otro mundo).
    bool ownedByStream(const ecs::Entity& entity) const {
        if (stream_voices.empty() || entity.handle() == entt::null) return false;
        for (const auto& [id, entry] : stream_voices) {
            const ecs::Entity& emitter = entry->config.emitter;
            if (entry->config.use_source_settings && emitter.handle() == entity.handle() &&
                emitter.world() == entity.world())
                return true;
        }
        return false;
    }

    // Ajustes con los que suena: los del AudioSource del emisor (modo
    // AudioSource) o unos de Direct. Siempre sin Doppler y sin bucle, y con el
    // tono del video (el de la fuente desincronizaria el reloj).
    static AudioSource streamSettings(const StreamVoice& config, ecs::Entity emitter) {
        AudioSource s;
        const AudioSource* own =
            (config.use_source_settings && emitter.valid()) ? emitter.tryGet<AudioSource>() : nullptr;
        if (own != nullptr) {
            s = *own;
            s.volume = std::max(own->volume, 0.0f) * std::max(config.volume, 0.0f);
        } else {
            s.volume = std::max(config.volume, 0.0f);
            s.spatial = config.spatial;
            s.min_distance = config.min_distance;
            s.max_distance = config.max_distance;
        }
        s.clip.clear();
        s.pitch = config.pitch;
        s.loop = false;
        s.play_on_awake = false;
        s.doppler = 0.0f;
        return s;
    }

    // (Re)crea el sonido del stream con el mismo lector (el cursor no se pierde).
    bool buildStreamVoice(StreamEntry& entry, bool spatial) {
        entry.release();
        if (!ok || !entry.stream) return false;
        const ma_uint32 stream_channels = std::max<ma_uint32>(entry.stream->channels(), 1);
        entry.source.stream = entry.stream.get();
        entry.source.reader = entry.reader;
        entry.source.channels = spatial ? 1u : stream_channels;
        entry.source.rate = std::max<ma_uint32>(entry.stream->rate(), 1);
        ma_data_source_config config = ma_data_source_config_init();
        config.vtable = &kStreamVtable;
        if (ma_data_source_init(&config, &entry.source.base) != MA_SUCCESS) return false;
        entry.source_ok = true;
        auto voice = std::make_unique<Voice>();
        voice->stream = true;
        const ma_uint32 flags = spatial ? 0u : static_cast<ma_uint32>(MA_SOUND_FLAG_NO_SPATIALIZATION);
        const ma_result result = ma_sound_init_from_data_source(&engine, &entry.source.base, flags, nullptr, &voice->sound);
        if (result != MA_SUCCESS) {
            std::cerr << "[Audio] No se pudo crear la voz del video (" << ma_result_description(result) << ")\n";
            return false;
        }
        voice->loaded = true;
        attachEffects(*voice);
        entry.voice = std::move(voice);
        entry.spatial = spatial;
        return true;
    }

    // Empieza a sonar (o se queda retenida si el Play esta en pausa).
    void startStreamVoice(StreamEntry& entry) {
        if (!entry.voice || !entry.voice->loaded) return;
        if (paused) {
            if (entry.voice->fx_ok) entry.voice->fx.paused.store(true, std::memory_order_relaxed);
            entry.voice->held = true;
            return;
        }
        ma_sound_start(&entry.voice->sound);
    }

    // Posicion, ajustes, oclusion y efectos de una voz de stream. `emitter`
    // invalido: se queda donde estaba.
    void refreshStreamVoice(StreamEntry& entry, ecs::Entity emitter, float dt) {
        if (!entry.voice) return;
        const AudioSource settings = streamSettings(entry.config, emitter);
        if (settings.spatial != entry.spatial) {
            const Vec3 last = entry.voice->last_position;
            const bool had = entry.voice->has_position;
            if (!buildStreamVoice(entry, settings.spatial)) return;
            entry.voice->last_position = last;
            entry.voice->has_position = had;
            startStreamVoice(entry);
        }
        const Vec3 position = emitter.valid() ? emitter.worldPosition()
                                              : (entry.voice->has_position ? entry.voice->last_position : Vec3{});
        apply(*entry.voice, settings, position, dt, emitter);
    }

    ma_node_graph* graph() { return ma_engine_get_node_graph(&engine); }

    // --- Nodos de los buses (BusNode), uno por bus del mezclador, en el mismo orden ---
    std::vector<std::unique_ptr<BusNode>> bus_nodes;
    std::uint64_t next_serial = 1;
    std::uint64_t nodes_version = 0;  // mixer.version con la que se conectaron
    bool weather_via_bus = false;     // el clima entra en el nodo de Ambiente (su volumen ya lo pone el bus)
    // Mezclador del proyecto (resetBuses vuelve a el).
    AudioMixerSettings project_mixer;
    bool has_project_mixer = false;

    BusNode* busNode(int bus) {
        if (bus < 0 || bus >= static_cast<int>(bus_nodes.size())) return nullptr;
        BusNode* node = bus_nodes[static_cast<std::size_t>(bus)].get();
        return node != nullptr && node->ok ? node : nullptr;
    }

    // Crea, quita y conecta los nodos segun los buses (padre y envios).
    void ensureNodes() {
        if (!master_ok || nodes_version == mixer.version) return;
        nodes_version = mixer.version;
        // Los que sobran (buses del juego que ya no estan): ma_node_uninit los
        // desconecta de todo (lo que entraba en ellos se vuelve a conectar al usarse).
        while (bus_nodes.size() > mixer.buses.size()) {
            if (bus_nodes.back() && bus_nodes.back()->ok) ma_node_uninit(&bus_nodes.back()->base, nullptr);
            bus_nodes.pop_back();
        }
        const ma_uint32 io_in[1] = {channels};
        ma_uint32 io_out[kBusOutputs];
        for (ma_uint32& c : io_out) c = channels;
        while (bus_nodes.size() < mixer.buses.size()) {
            auto node = std::make_unique<BusNode>();
            node->channels = channels;
            node->rate = rate;
            node->serial = next_serial++;
            ma_node_config config = ma_node_config_init();
            config.vtable = &kBusVtable;
            config.pInputChannels = io_in;
            config.pOutputChannels = io_out;
            node->ok = ma_node_init(graph(), &config, nullptr, &node->base) == MA_SUCCESS;
            if (!node->ok) std::cerr << "[Audio] No se pudo crear el nodo de un bus\n";
            if (node->ok && paused) node->paused.store(true, std::memory_order_relaxed);
            bus_nodes.push_back(std::move(node));
        }
        constexpr std::uint64_t kMasterSerial = ~0ull;
        for (std::size_t i = 0; i < bus_nodes.size(); ++i) {
            BusNode* node = busNode(static_cast<int>(i));
            if (node == nullptr) continue;
            const Mixer::Bus& bus = mixer.buses[i];
            if (node->key != bus.key) {
                // Revision: otro bus en este nodo (al reaplicar el mezclador se
                // reutilizan por indice): sin la cola de reverberacion, los
                // filtros ni el compresor del que lo usaba antes.
                if (!node->key.empty()) node->flush.fetch_add(1, std::memory_order_release);
                node->key = bus.key;
            }
            BusNode* parent = busNode(bus.parent);
            const std::uint64_t want = parent != nullptr ? parent->serial : kMasterSerial;
            if (node->attached_parent != want) {
                ma_node_attach_output_bus(&node->base, 0,
                                          parent != nullptr ? static_cast<ma_node*>(&parent->base) : static_cast<ma_node*>(&master.base), 0);
                node->attached_parent = want;
            }
            for (std::size_t k = 0; k < static_cast<std::size_t>(kMaxBusSends); ++k) {
                BusNode* target = k < bus.sends.size() ? busNode(bus.sends[k].target) : nullptr;
                const std::uint64_t serial = target != nullptr ? target->serial : 0;
                if (node->attached_sends[k] == serial) continue;
                if (target != nullptr) {
                    ma_node_attach_output_bus(&node->base, static_cast<ma_uint32>(1 + k), &target->base, 0);
                } else {
                    ma_node_detach_output_bus(&node->base, static_cast<ma_uint32>(1 + k));
                }
                node->attached_sends[k] = serial;
            }
        }
    }

    // La salida de una voz al nodo de su bus (si cambio de bus o el nodo es otro).
    void routeVoice(Voice& v, int bus) {
        ensureNodes();
        BusNode* node = busNode(bus);
        ma_node* out = v.fx_ok ? reinterpret_cast<ma_node*>(&v.fx.base) : (v.loaded ? reinterpret_cast<ma_node*>(&v.sound) : nullptr);
        if (out == nullptr) return;
        if (node == nullptr) {
            // Sin nodo para el bus (fallo de miniaudio): directa al MasterFx y
            // el volumen de los buses en la voz (applyEffects), como antes.
            if (v.routed != 0 && master_ok) ma_node_attach_output_bus(out, 0, &master.base, 0);
            v.routed = 0;
            return;
        }
        if (v.routed == node->serial) return;
        ma_node_attach_output_bus(out, 0, &node->base, 0);
        v.routed = node->serial;
    }

    // Ajustes de cada bus a su nodo (fader, efectos y envios).
    void pushBusSettings() {
        ensureNodes();
        for (std::size_t i = 0; i < mixer.buses.size(); ++i) {
            BusNode* node = busNode(static_cast<int>(i));
            if (node == nullptr) continue;
            const Mixer::Bus& bus = mixer.buses[i];
            const AudioBusEffects& fx = bus.effects;
            node->gain.store(bus.own_gain, std::memory_order_relaxed);
            node->high_pass.store(fx.high_pass ? std::max(fx.high_pass_cutoff, 10.0f) : 0.0f, std::memory_order_relaxed);
            node->low_pass.store(fx.low_pass ? std::max(fx.low_pass_cutoff, 10.0f) : 0.0f, std::memory_order_relaxed);
            node->comp_threshold.store(fx.compressor_threshold, std::memory_order_relaxed);
            node->comp_ratio.store(fx.compressor_ratio, std::memory_order_relaxed);
            node->comp_attack.store(fx.compressor_attack, std::memory_order_relaxed);
            node->comp_release.store(fx.compressor_release, std::memory_order_relaxed);
            node->comp_makeup.store(dbToLinear(std::clamp(fx.compressor_makeup, -40.0f, 40.0f)), std::memory_order_relaxed);
            node->comp_on.store(fx.compressor, std::memory_order_relaxed);
            if (fx.reverb && node->reverb_core.load(std::memory_order_relaxed) == nullptr) {
                // La memoria de la cola se reserva aqui (nunca en el hilo de audio) y se queda hasta quitar el nodo.
                node->reverb_storage = std::make_unique<FreeverbCore>();
                node->reverb_storage->setup(rate);
                node->reverb_core.store(node->reverb_storage.get(), std::memory_order_release);
            }
            node->reverb_room.store(fx.reverb_room, std::memory_order_relaxed);
            node->reverb_damping.store(fx.reverb_damping, std::memory_order_relaxed);
            node->reverb_wet.store(fx.reverb_wet, std::memory_order_relaxed);
            node->reverb_dry.store(fx.reverb_dry, std::memory_order_relaxed);
            node->reverb_on.store(fx.reverb, std::memory_order_relaxed);
            node->limiter_ceiling.store(dbToLinear(std::clamp(fx.limiter_ceiling, -60.0f, 12.0f)), std::memory_order_relaxed);
            node->limiter_release.store(fx.limiter_release, std::memory_order_relaxed);
            node->limiter_on.store(fx.limiter, std::memory_order_relaxed);
            for (std::size_t k = 0; k < static_cast<std::size_t>(kMaxBusSends); ++k) {
                const bool on = k < bus.sends.size();
                node->send_level[k].store(on ? std::clamp(bus.sends[k].level, 0.0f, 4.0f) : 0.0f, std::memory_order_relaxed);
                node->send_pre[k].store(on && bus.sends[k].pre_fader, std::memory_order_relaxed);
            }
        }
    }

    // Lo medido desde la ultima vez (pico y RMS), con el pico retenido que cae ~20 dB/s.
    void pollMeters(float dt) {
        for (std::size_t i = 0; i < mixer.buses.size(); ++i) {
            AudioBusMeter& m = mixer.buses[i].meter;
            BusNode* node = busNode(static_cast<int>(i));
            if (node == nullptr) {
                m = AudioBusMeter{};
                continue;
            }
            const float peak = node->meter_peak.exchange(0.0f, std::memory_order_relaxed);
            const std::uint64_t acc = node->meter_acc.exchange(0, std::memory_order_relaxed);
            const float sum = std::bit_cast<float>(static_cast<std::uint32_t>(acc & 0xFFFFFFFFull));
            const auto frames = static_cast<std::uint32_t>(acc >> 32);
            if (frames > 0) {
                m.rms = std::sqrt(sum / static_cast<float>(static_cast<std::uint64_t>(frames) * std::max(node->channels, 1u)));
                // El pico va en otro atomico: si la lectura cae entre los dos, el
                // de un bloque llega en la siguiente (nunca un RMS por encima del pico).
                m.peak = std::max(peak, m.rms);
            } else {
                m.peak = m.rms = 0.0f;  // no se proceso nada (sin dispositivo y sin renderOffline)
            }
            const float fall = dbToLinear(-20.0f * std::max(dt, 0.0f));
            m.peak_hold = std::max(m.peak, m.peak_hold * fall);
        }
    }

    // Lo que hay que hacer tras cambiar el mezclador desde la API (los nodos y sus ajustes al momento).
    void mixerChanged() {
        mixer.refresh();
        pushBusSettings();
    }

    void initBuses() {
        channels = ma_engine_get_channels(&engine);
        rate = static_cast<float>(ma_engine_get_sample_rate(&engine));
        const ma_uint32 io[1] = {channels};
        master.channels = channels;
        master.rate = rate;
        ma_node_config config = ma_node_config_init();
        config.vtable = &kMasterVtable;
        config.pInputChannels = io;
        config.pOutputChannels = io;
        if (ma_node_init(graph(), &config, nullptr, &master.base) == MA_SUCCESS) {
            master_ok = true;
            ma_node_attach_output_bus(&master.base, 0, ma_engine_get_endpoint(&engine), 0);
        }
        reverb.channels = channels;
        reverb.setup(rate);
        config.vtable = &kReverbVtable;
        // Los buses del mezclador (Master va al MasterFx).
        nodes_version = 0;
        pushBusSettings();
        BusNode* master_bus = busNode(0);
        if (ma_node_init(graph(), &config, nullptr, &reverb.base) == MA_SUCCESS) {
            reverb_ok = true;
            // La reverberacion de las zonas entra en Master (su fader, sus efectos y su medidor).
            ma_node* to = master_bus != nullptr ? reinterpret_cast<ma_node*>(&master_bus->base)
                          : master_ok           ? reinterpret_cast<ma_node*>(&master.base)
                                                : ma_engine_get_endpoint(&engine);
            ma_node_attach_output_bus(&reverb.base, 0, to, 0);
        }
        // Lluvia, viento y truenos: por el bus Ambiente.
        BusNode* ambient = busNode(mixer.find(mixer::kAmbient));
        weather_audio.create(graph(),
                             ambient != nullptr ? static_cast<void*>(&ambient->base)
                             : master_ok        ? static_cast<void*>(&master.base)
                                                : static_cast<void*>(ma_engine_get_endpoint(&engine)),
                             channels, rate);
        weather_via_bus = ambient != nullptr;
    }

    void uninitBuses() {
        weather_audio.destroy();
        for (auto it = bus_nodes.rbegin(); it != bus_nodes.rend(); ++it) {
            if (*it && (*it)->ok) ma_node_uninit(&(*it)->base, nullptr);
        }
        bus_nodes.clear();
        if (reverb_ok) ma_node_uninit(&reverb.base, nullptr);
        if (master_ok) ma_node_uninit(&master.base, nullptr);
        reverb_ok = master_ok = false;
    }

    // El sonido pasa por sus efectos y de ahi al master y a la reverberacion.
    void attachEffects(Voice& voice) {
        if (!master_ok) return;
        voice.fx.channels = channels;
        voice.fx.rate = rate;
        voice.fx.echo_buffer.assign(static_cast<std::size_t>(rate * 2.0f) * std::min<ma_uint32>(channels, 8), 0.0f);
        const ma_uint32 in[1] = {channels};
        const ma_uint32 out[2] = {channels, channels};
        ma_node_config config = ma_node_config_init();
        config.vtable = &kVoiceVtable;
        config.pInputChannels = in;
        config.pOutputChannels = out;
        if (ma_node_init(graph(), &config, nullptr, &voice.fx.base) != MA_SUCCESS) return;
        voice.fx_ok = true;
        // Al bus que toque (applyEffects -> routeVoice); hasta entonces, Efectos.
        BusNode* effects = busNode(mixer.find(mixer::kEffects));
        ma_node_attach_output_bus(&voice.fx.base, 0,
                                  effects != nullptr ? reinterpret_cast<ma_node*>(&effects->base) : reinterpret_cast<ma_node*>(&master.base), 0);
        voice.routed = effects != nullptr ? effects->serial : 0;
        if (reverb_ok) ma_node_attach_output_bus(&voice.fx.base, 1, &reverb.base, 0);
        ma_node_attach_output_bus(&voice.sound, 0, &voice.fx.base, 0);
    }

    bool load(Voice& voice, const std::string& clip, bool spatial) {
        if (!ok || clip.empty()) return false;
        const std::filesystem::path file = root / std::filesystem::path(std::u8string(clip.begin(), clip.end()));
        if (!loadFile(voice, file, spatial)) return false;
        voice.clip = clip;
        attachEffects(voice);
        return true;
    }

    bool loadFile(Voice& voice, const std::filesystem::path& file, bool spatial) {
        if (!ok) return false;
        std::error_code error;
        const auto size = vfs::file_size(file, error);
        // Largos (musica): se leen mientras suenan; cortos, enteros en memoria.
        ma_uint32 flags = (!error && size > 2u * 1024u * 1024u) ? MA_SOUND_FLAG_STREAM : MA_SOUND_FLAG_DECODE;
        if (!spatial) flags |= MA_SOUND_FLAG_NO_SPATIALIZATION;
        const ma_result result = ma_sound_init_from_file_w(&engine, file.wstring().c_str(), flags, nullptr, nullptr,
                                                          &voice.sound);
        if (result != MA_SUCCESS) {
            std::cerr << "[Audio] No se pudo abrir " << file.string() << " (" << ma_result_description(result) << ")\n";
            return false;
        }
        voice.loaded = true;
        voice.decoded = (flags & MA_SOUND_FLAG_DECODE) != 0;
        return true;
    }

    // Bytes del audio decodificado de una voz (aprox.: frames x canales x muestra).
    static std::uint64_t decodedBytesOf(Voice& voice) {
        if (!voice.loaded || !voice.decoded) return 0;
        ma_format format = ma_format_unknown;
        ma_uint32 channels = 0;
        if (ma_sound_get_data_format(&voice.sound, &format, &channels, nullptr, nullptr, 0) != MA_SUCCESS) return 0;
        ma_uint64 frames = 0;
        if (ma_sound_get_length_in_pcm_frames(&voice.sound, &frames) != MA_SUCCESS) return 0;
        return static_cast<std::uint64_t>(frames) * channels * ma_get_bytes_per_sample(format);
    }

    void apply(Voice& voice, const AudioSource& source, const Vec3& position, float dt, ecs::Entity entity) {
        ma_sound& s = voice.sound;
        const bool muted = source.mute || (!voice.stream && ownedByStream(entity));
        ma_sound_set_volume(&s, muted ? 0.0f : std::max(source.volume, 0.0f));
        // time.ScaleAudio: el tono sigue a Time.timeScale (si no, 1).
        ma_sound_set_pitch(&s, std::max(source.pitch * gametime::audioPitch(), 0.01f));
        ma_sound_set_looping(&s, source.loop ? MA_TRUE : MA_FALSE);
        ma_sound_set_spatialization_enabled(&s, source.spatial ? MA_TRUE : MA_FALSE);
        if (source.spatial) {
            ma_sound_set_position(&s, position.x, position.y, position.z);
            ma_sound_set_min_distance(&s, std::max(source.min_distance, 0.01f));
            ma_sound_set_max_distance(&s, std::max(source.max_distance, source.min_distance + 0.01f));
            ma_sound_set_attenuation_model(&s, source.rolloff == Rolloff::Linear ? ma_attenuation_model_linear
                                                                                 : ma_attenuation_model_inverse);
            ma_sound_set_doppler_factor(&s, std::max(source.doppler, 0.0f));
            if (voice.has_position && dt > 1e-5f) {
                const Vec3 velocity = (position - voice.last_position) * (1.0f / dt);
                ma_sound_set_velocity(&s, velocity.x, velocity.y, velocity.z);
            }
            voice.last_position = position;
            voice.has_position = true;
        } else {
            ma_sound_set_pan(&s, std::clamp(source.pan, -1.0f, 1.0f));
        }
        applyEffects(voice, source, position, dt, entity);
    }

    // Oclusion y efectos del sonido (el nodo los lee en el hilo de audio).
    void applyEffects(Voice& voice, const AudioSource& source, const Vec3& position, float dt, ecs::Entity entity) {
        // Bus del mezclador: la voz sale por su nodo (tambien sin nodo de
        // efectos: asi el volumen del bus le llega igual).
        const int bus = busOf(voice, source);
        routeVoice(voice, bus);
        if (!voice.fx_ok) return;
        // Sin rayos para los que no se oyen (parados o virtuales): al volver a
        // sonar se mira enseguida (queried = false), sin fundido.
        const bool occlude = listener.occlusion && source.occlusion && source.spatial && occlusion_query &&
                             !voice.virtual_voice && ma_sound_is_playing(&voice.sound);
        if (occlude) {
            voice.query_timer -= dt;
            if (voice.query_timer <= 0.0f || !voice.queried) {
                // Un rayo cada ~0.1 s por sonido (repartidos: no todos en el mismo frame).
                voice.query_timer = 0.08f + static_cast<float>(reinterpret_cast<std::uintptr_t>(&voice) % 7) * 0.006f;
                const float reach = std::max(source.max_distance, source.min_distance) * 1.25f;
                if (core::length(position - listener_position) <= reach) {
                    const float walls = occlusion_query(listener_position, position, entity, listener_entity);
                    voice.walls_target = std::clamp(walls, 0.0f, static_cast<float>(std::max(listener.occlusion_max_walls, 1)));
                }
                if (!voice.queried) voice.walls = voice.walls_target;  // sin fundido al empezar a sonar
                voice.queried = true;
            }
        } else {
            voice.walls_target = 0.0f;
            voice.queried = false;
        }
        const float blend = std::min(1.0f, std::max(listener.occlusion_speed, 0.1f) * dt);
        voice.walls += (voice.walls_target - voice.walls) * (dt > 0.0f ? blend : 1.0f);

        float cutoff = source.low_pass ? source.low_pass_cutoff : 0.0f;
        float gain = 1.0f;
        if (voice.walls > 0.01f) {
            // Una pared: del sonido limpio (20 kHz) al corte del oyente; mas
            // paredes, mas bajo y mas apagado.
            const float t = std::min(voice.walls, 1.0f);
            float occluded = std::exp(std::log(20000.0f) + (std::log(std::max(listener.occlusion_cutoff, 50.0f)) - std::log(20000.0f)) * t);
            occluded /= 1.0f + 0.6f * std::max(voice.walls - 1.0f, 0.0f);
            cutoff = cutoff > 0.0f ? std::min(cutoff, occluded) : occluded;
            gain = std::pow(std::clamp(listener.occlusion_volume, 0.0f, 1.0f), voice.walls);
        }
        // Bus del mezclador: el volumen lo pone su nodo (y los de sus padres);
        // aqui, lo que suena por el (para el ducking) y el solo. Con todo a 1
        // no cambia nada.
        const float bus_gain = mixer.gain(bus);
        const float solo = mixer.soloPass(bus) ? 1.0f : 0.0f;
        if (!voice.virtual_voice && voice.loaded && ma_sound_is_playing(&voice.sound) && !source.mute) {
            mixer.report(bus, audibility(source, position, listener_position) * gain * bus_gain * solo);
        }
        // Sin nodo para el bus (fallo de miniaudio): el volumen va en la voz, como antes.
        const bool routed = voice.routed != 0;
        voice.fx.low_pass.store(cutoff, std::memory_order_relaxed);
        voice.fx.high_pass.store(source.high_pass ? source.high_pass_cutoff : 0.0f, std::memory_order_relaxed);
        voice.fx.gain.store(gain * solo * (routed ? 1.0f : bus_gain), std::memory_order_relaxed);
        voice.fx.echo_wet.store(source.echo ? std::clamp(source.echo_wet, 0.0f, 1.0f) : 0.0f, std::memory_order_relaxed);
        voice.fx.echo_delay.store(std::clamp(source.echo_delay, 0.01f, 2.0f), std::memory_order_relaxed);
        voice.fx.echo_decay.store(source.echo_decay, std::memory_order_relaxed);
        // La reverberacion de las zonas entra en Master: lleva el volumen de
        // los buses de la voz salvo el de Master (ese lo pone Master).
        voice.fx.send.store(std::clamp(source.reverb_send, 0.0f, 1.0f) * (routed ? mixer.belowMaster(bus) : 1.0f),
                            std::memory_order_relaxed);
    }
};

AudioSystem::AudioSystem() : impl_(std::make_unique<Impl>()) {
    ma_engine_config config = ma_engine_config_init();
    config.listenerCount = 1;
    config.pResourceManagerVFS = packAudioVfs();  // tambien del .crpack (modo directo)
    if (ma_engine_init(&config, &impl_->engine) == MA_SUCCESS) {
        impl_->ok = true;
        impl_->initBuses();
    } else {
        std::cerr << "[Audio] Sin dispositivo de audio: el juego sonara en silencio\n";
    }
}

AudioSystem::AudioSystem(Offline) : impl_(std::make_unique<Impl>()) {
    ma_engine_config config = ma_engine_config_init();
    config.listenerCount = 1;
    config.pResourceManagerVFS = packAudioVfs();
    config.noDevice = MA_TRUE;
    config.channels = 2;
    config.sampleRate = 48000;
    if (ma_engine_init(&config, &impl_->engine) == MA_SUCCESS) {
        impl_->ok = true;
        impl_->initBuses();
    }
}

void AudioSystem::renderOffline(float* out, std::uint32_t frames) {
    if (!impl_->ok) return;
    ma_engine_read_pcm_frames(&impl_->engine, out, frames, nullptr);
}

AudioSystem::~AudioSystem() {
    stop();
    stopPreview();
    if (impl_->ok) {
        impl_->uninitBuses();
        ma_engine_uninit(&impl_->engine);
    }
}

bool AudioSystem::available() const { return impl_->ok; }
void AudioSystem::setAssetsRoot(const std::filesystem::path& root) { impl_->root = root; }
bool AudioSystem::running() const { return impl_->running; }
void AudioSystem::setOcclusionQuery(OcclusionQuery query) { impl_->occlusion_query = std::move(query); }
float AudioSystem::reverbLevel() const { return impl_->reverb_level; }

float AudioSystem::occlusionOf(ecs::Entity entity) const {
    const auto it = impl_->voices.find(entity.handle());
    if (it == impl_->voices.end() || !it->second->loaded || !ma_sound_is_playing(&it->second->sound)) return -1.0f;
    return it->second->walls;
}

void AudioSystem::start(ecs::World& world) {
    stop();
    impl_->running = true;
    impl_->listener_has_last = false;
    for (const entt::entity handle : world.registry().view<AudioSource>()) {
        const ecs::Entity e = world.wrap(handle);
        const AudioSource& source = e.get<AudioSource>();
        if (!source.play_on_awake || !e.activeInHierarchy()) continue;
        play(e);
    }
}

void AudioSystem::update(ecs::World& world, float delta_seconds, const Vec3& camera_position, const Vec3& camera_forward) {
    CR_PROFILE_SCOPE("Audio");
    Impl& d = *impl_;
    if (!d.ok) return;

    // --- Oyente: el AudioListener activo o la camara ---
    Vec3 position = camera_position;
    Vec3 forward = camera_forward;
    d.listener = AudioListener{};
    d.listener.occlusion = true;  // sin AudioListener: oclusion con los valores por defecto
    d.listener_found = false;
    d.listener_entity = {};
    for (const entt::entity handle : world.registry().view<AudioListener>()) {
        const ecs::Entity e = world.wrap(handle);
        if (!e.activeInHierarchy()) continue;
        position = e.worldPosition();
        forward = e.forward();
        d.listener = e.get<AudioListener>();
        d.listener_found = true;
        d.listener_entity = e;
        break;
    }
    d.listener_position = position;
    ma_engine_listener_set_position(&d.engine, 0, position.x, position.y, position.z);
    ma_engine_listener_set_direction(&d.engine, 0, forward.x, forward.y, forward.z);
    ma_engine_listener_set_world_up(&d.engine, 0, 0.0f, 1.0f, 0.0f);
    if (d.listener_has_last && delta_seconds > 1e-5f) {
        const Vec3 velocity = (position - d.listener_last) * (1.0f / delta_seconds);
        ma_engine_listener_set_velocity(&d.engine, 0, velocity.x, velocity.y, velocity.z);
    }
    d.listener_last = position;
    d.listener_has_last = true;
    ma_engine_set_volume(&d.engine, std::max(d.listener.volume, 0.0f));
    if (d.master_ok) {
        d.master.low_pass.store(d.listener.low_pass ? d.listener.low_pass_cutoff : 0.0f, std::memory_order_relaxed);
    }
    // Buses: instantaneas, ducking (con lo que sono el frame anterior), el
    // volumen que llega a cada uno, sus nodos y lo que midieron.
    d.mixer.update(delta_seconds);
    d.pushBusSettings();
    d.pollMeters(delta_seconds);
    const int ambient_bus = d.mixer.find(mixer::kAmbient);
    const float ambient_gain = d.mixer.gain(ambient_bus);
    // El clima entra en el nodo de Ambiente (el volumen del bus lo pone el); sin el, como antes.
    const float weather_gain = (d.weather_via_bus ? 1.0f : ambient_gain) * (d.mixer.soloPass(ambient_bus) ? 1.0f : 0.0f);

    // --- Reverberacion: la zona que mas envuelve al oyente ---
    float best = 0.0f;
    float room = 0.5f;
    float damping = 0.5f;
    float level = 0.0f;
    for (const entt::entity handle : world.registry().view<AudioReverbZone>()) {
        const ecs::Entity e = world.wrap(handle);
        if (!e.activeInHierarchy()) continue;
        const AudioReverbZone& zone = e.get<AudioReverbZone>();
        const float distance = core::length(e.worldPosition() - position);
        const float inner = std::max(zone.min_distance, 0.0f);
        const float outer = std::max(zone.max_distance, inner + 0.01f);
        const float weight = distance <= inner ? 1.0f : distance >= outer ? 0.0f : 1.0f - (distance - inner) / (outer - inner);
        if (weight <= best) continue;
        best = weight;
        reverbPresetValues(zone, room, damping, level);
        level *= weight;
    }
    d.reverb_level = level;
    if (d.reverb_ok) {
        d.reverb.room.store(room, std::memory_order_relaxed);
        d.reverb.damping.store(damping, std::memory_order_relaxed);
        d.reverb.level.store(level, std::memory_order_relaxed);
    }

    // --- Ambiente (environment::Environment): lluvia, viento y truenos ---
    // Solo en Play; fuera, en silencio (los truenos pendientes se descartan).
    if (d.weather_audio.valid()) {
        environment::Environment* env = environment::findEnvironment(world);
        if (env != nullptr && env->runtime.initialized) {
            environment::EnvironmentRuntime& rt = env->runtime;
            const bool on = d.running && env->ambient_audio;
            if (on) {
                const environment::WeatherState& s = rt.current;
                d.weather_audio.setLevels(s.rain, std::clamp(rt.wind_speed / 16.0f, 0.0f, 1.5f), s.gusts, s.dust,
                                          std::max(env->audio_volume, 0.0f) * weather_gain);
                // Lo que suena del clima cuenta para el ducking del bus Ambiente.
                const float weather_level = std::max({s.rain, std::clamp(rt.wind_speed / 16.0f, 0.0f, 1.0f), s.dust});
                if (weather_level > 0.0f) {
                    d.mixer.report(d.mixer.find(mixer::kAmbient), weather_level * std::max(env->audio_volume, 0.0f) * ambient_gain);
                }
            } else {
                d.weather_audio.setLevels(0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
            }
            for (auto it = rt.thunder.begin(); it != rt.thunder.end();) {
                if (it->time > rt.elapsed) {
                    ++it;
                    continue;
                }
                // Si se paso hace mucho (pausa, editor), no suena tarde.
                if (on && rt.elapsed - it->time < 2.0) {
                    d.weather_audio.thunder(
                        std::clamp(it->volume * std::max(env->thunder_volume, 0.0f), 0.0f, 2.0f) * weather_gain,
                        it->distance);
                }
                it = rt.thunder.erase(it);
            }
        } else {
            d.weather_audio.setLevels(0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
        }
    }

    // --- Voces de los videos: tambien fuera de Play (vista previa del editor) ---
    for (auto& [id, entry] : d.stream_voices) {
        const entt::entity h = entry->config.emitter.handle();
        const bool same_world = entry->config.emitter.world() == &world && world.registry().valid(h);
        d.refreshStreamVoice(*entry, same_world ? world.wrap(h) : ecs::Entity{}, delta_seconds);
    }

    if (!d.running) return;

    // --- Fuentes: las que siguen, las nuevas (sonar al empezar) y las quitadas ---
    for (auto it = d.voices.begin(); it != d.voices.end();) {
        const ecs::Entity e = world.wrap(it->first);
        const AudioSource* source = world.registry().valid(it->first) ? e.tryGet<AudioSource>() : nullptr;
        if (source == nullptr || !e.activeInHierarchy()) {
            it = d.voices.erase(it);
            continue;
        }
        // Clip cambiado (Inspector o script): se vuelve a cargar.
        if (source->clip != it->second->clip) {
            const bool was_playing = ma_sound_is_playing(&it->second->sound);
            it->second = std::make_unique<Impl::Voice>();
            if (d.load(*it->second, source->clip, source->spatial) && was_playing) ma_sound_start(&it->second->sound);
        }
        if (it->second->loaded) {
            d.apply(*it->second, *source, e.worldPosition(), delta_seconds, e);
            // Callada por un video: no ocupa una voz real (se virtualiza y vuelve donde toque).
            // Con su bus callado (o fuera del solo del mezclador) tampoco ocupa
            // una voz real; un envio antes del fader la sigue dejando oir.
            const int bus = d.busOf(*it->second, *source);
            it->second->audible = d.ownedByStream(e) || !d.mixer.soloPass(bus)
                                      ? 0.0f
                                      : Impl::audibility(*source, e.worldPosition(), d.listener_position) *
                                            (it->second->routed != 0 ? d.mixer.reach(bus) : d.mixer.gain(bus));
        }
        ++it;
    }
    d.clock += delta_seconds;
    if (!d.paused) d.virtualizeVoices();  // en pausa (paso a paso) nada vuelve a sonar
    prof::counter("Voces de audio", static_cast<double>(d.real_voices));
    prof::counter("Voces virtuales", static_cast<double>(d.virtual_voices));
    for (auto it = d.one_shots.begin(); it != d.one_shots.end();) {
        Impl::Voice& shot = **it;
        if (!shot.loaded || ma_sound_at_end(&shot.sound)) {
            it = d.one_shots.erase(it);
        } else {
            d.applyEffects(shot, shot.settings, shot.position, delta_seconds, {});
            ++it;
        }
    }
}

void AudioSystem::shiftOrigin(const core::Vec3& offset) {
    Impl& d = *impl_;
    d.listener_last = d.listener_last - offset;
    d.listener_position = d.listener_position - offset;
    for (auto& [handle, voice] : d.voices) {
        if (voice) voice->last_position = voice->last_position - offset;
    }
    for (auto& [id, entry] : d.stream_voices) {
        if (entry && entry->voice) entry->voice->last_position = entry->voice->last_position - offset;
    }
    // Los sonidos sueltos se colocaron una vez: se mueven con el mundo.
    for (auto& shot : d.one_shots) {
        if (!shot || !shot->loaded) continue;
        const ma_vec3f p = ma_sound_get_position(&shot->sound);
        ma_sound_set_position(&shot->sound, p.x - offset.x, p.y - offset.y, p.z - offset.z);
        shot->position = shot->position - offset;
    }
}

void AudioSystem::setPaused(bool paused) {
    Impl& d = *impl_;
    if (d.paused == paused) return;
    d.paused = paused;
    const auto hold = [&](Impl::Voice& v) {
        if (v.fx_ok) v.fx.paused.store(paused, std::memory_order_relaxed);
        if (!v.loaded) return;
        if (paused && ma_sound_is_playing(&v.sound)) {
            ma_sound_stop(&v.sound);  // se queda donde iba
            v.held = true;
        } else if (!paused && v.held) {
            ma_sound_start(&v.sound);
            v.held = false;
        }
    };
    for (auto& [handle, v] : d.voices) {
        if (v) hold(*v);
    }
    for (auto& shot : d.one_shots) {
        if (shot) hold(*shot);
    }
    // Videos: el ma_sound parado no lee, asi que su lector no avanza.
    for (auto& [id, entry] : d.stream_voices) {
        if (entry && entry->voice) hold(*entry->voice);
    }
    d.weather_audio.setPaused(paused);
    if (d.reverb_ok) d.reverb.paused.store(paused, std::memory_order_relaxed);
    // Los buses: sus colas (reverberacion insertada) se quedan donde iban.
    for (auto& node : d.bus_nodes) {
        if (node && node->ok) node->paused.store(paused, std::memory_order_relaxed);
    }
}

bool AudioSystem::paused() const { return impl_->paused; }

void AudioSystem::stop() {
    Impl& d = *impl_;
    // Cada sonido se para y se libera (ma_sound_uninit: su memoria y su
    // lectura del disco si iba en streaming). Las de los videos tambien: sus
    // handles quedan obsoletos (detachStream/updateStream los ignoran).
    d.stream_voices.clear();
    d.voices.clear();
    d.one_shots.clear();
    d.running = false;
    d.paused = false;
    d.weather_audio.setPaused(false);
    if (d.reverb_ok) d.reverb.paused.store(false, std::memory_order_relaxed);
    d.clock = 0.0;
    d.real_voices = d.virtual_voices = 0;
    d.listener_has_last = false;
    d.reverb_level = 0.0f;
    if (!d.ok) return;
    // Lo que no es una fuente tambien se calla: la lluvia, el viento y los
    // truenos del ambiente (sintetizados: seguian sonando al parar el Play
    // porque fuera de Play nadie bajaba sus niveles) y la cola de la
    // reverberacion. Lo del oyente (volumen general, paso bajo) vuelve a lo
    // normal para escuchar clips en el editor.
    d.weather_audio.silence();
    if (d.reverb_ok) {
        d.reverb.level.store(0.0f, std::memory_order_relaxed);
        d.reverb.flush.fetch_add(1, std::memory_order_release);
    }
    for (auto& node : d.bus_nodes) {
        if (!node || !node->ok) continue;
        node->paused.store(false, std::memory_order_relaxed);
        node->flush.fetch_add(1, std::memory_order_release);  // sin colas de sus efectos
    }
    if (d.master_ok) d.master.low_pass.store(0.0f, std::memory_order_relaxed);
    ma_engine_set_volume(&d.engine, 1.0f);
}

void AudioSystem::play(ecs::Entity entity) {
    Impl& d = *impl_;
    const AudioSource* source = entity.valid() ? entity.tryGet<AudioSource>() : nullptr;
    if (source == nullptr || !d.ok) return;
    auto& voice = d.voices[entity.handle()];
    if (!voice || voice->clip != source->clip) {
        voice = std::make_unique<Impl::Voice>();
        if (!d.load(*voice, source->clip, source->spatial)) return;
    }
    voice->queried = false;  // la oclusion se mira ya, sin fundido
    voice->virtual_voice = false;
    d.apply(*voice, *source, entity.worldPosition(), 0.0f, entity);
    ma_sound_seek_to_pcm_frame(&voice->sound, 0);
    ma_sound_start(&voice->sound);
}

void AudioSystem::stop(ecs::Entity entity) {
    const auto it = impl_->voices.find(entity.handle());
    if (it != impl_->voices.end() && it->second->loaded) {
        it->second->virtual_voice = false;
        ma_sound_stop(&it->second->sound);
        ma_sound_seek_to_pcm_frame(&it->second->sound, 0);
    }
}

void AudioSystem::pause(ecs::Entity entity) {
    const auto it = impl_->voices.find(entity.handle());
    if (it != impl_->voices.end() && it->second->loaded) {
        if (it->second->virtual_voice) {  // pausada: se queda donde iba
            Impl& d = *impl_;
            ma_uint32 rate = 0;
            ma_sound_get_data_format(&it->second->sound, nullptr, nullptr, &rate, nullptr, 0);
            const double elapsed = std::max(d.clock - it->second->virtual_since, 0.0) * static_cast<double>(std::max(rate, 1u));
            ma_sound_seek_to_pcm_frame(&it->second->sound, it->second->virtual_cursor + static_cast<ma_uint64>(elapsed));
            it->second->virtual_voice = false;
        }
        ma_sound_stop(&it->second->sound);
    }
}

std::uint64_t AudioSystem::releaseIdleVoices() {
    Impl& d = *impl_;
    std::uint64_t bytes = 0;
    for (auto it = d.voices.begin(); it != d.voices.end();) {
        Impl::Voice& v = *it->second;
        const bool idle = v.loaded && !v.virtual_voice && !v.held && !v.stream && !ma_sound_is_playing(&v.sound);
        if (!idle) {
            ++it;
            continue;
        }
        bytes += Impl::decodedBytesOf(v);
        it = d.voices.erase(it);  // ~Voice: ma_sound_uninit (y play() la vuelve a cargar)
    }
    return bytes;
}

std::uint64_t AudioSystem::decodedBytes() const {
    Impl& d = *impl_;
    std::uint64_t bytes = 0;
    for (auto& [handle, v] : d.voices) bytes += Impl::decodedBytesOf(*v);
    for (auto& shot : d.one_shots) bytes += Impl::decodedBytesOf(*shot);
    return bytes;
}

bool AudioSystem::isPlaying(ecs::Entity entity) const {
    const auto it = impl_->voices.find(entity.handle());
    return it != impl_->voices.end() && it->second->loaded &&
           (it->second->virtual_voice || ma_sound_is_playing(&it->second->sound));
}

namespace {
OneShotBusListener& oneShotListener() {
    static OneShotBusListener listener;
    return listener;
}
}  // namespace

void setOneShotListener(OneShotListener listener) {
    if (!listener) {
        oneShotListener() = {};
        return;
    }
    oneShotListener() = [listener = std::move(listener)](const std::string& clip, const Vec3& position, float volume,
                                                         bool spatial, const std::string&) {
        listener(clip, position, volume, spatial);
    };
}

void setOneShotBusListener(OneShotBusListener listener) { oneShotListener() = std::move(listener); }

void AudioSystem::playOneShot(const std::string& clip, const Vec3& position, float volume, bool spatial,
                              const std::string& bus) {
    if (const OneShotBusListener& listener = oneShotListener()) listener(clip, position, volume, spatial, bus);
    Impl& d = *impl_;
    auto voice = std::make_unique<Impl::Voice>();
    if (!d.load(*voice, clip, spatial)) return;
    AudioSource source;
    source.volume = volume;
    source.spatial = spatial;
    source.max_distance = 100.0f;
    source.bus = bus;
    voice->settings = source;
    voice->position = position;
    d.apply(*voice, source, position, 0.0f, {});
    ma_sound_start(&voice->sound);
    d.one_shots.push_back(std::move(voice));
}

void AudioSystem::preview(const std::filesystem::path& file) {
    Impl& d = *impl_;
    stopPreview();
    auto voice = std::make_unique<Impl::Voice>();
    if (!d.loadFile(*voice, file, false)) return;
    ma_sound_start(&voice->sound);
    d.preview = std::move(voice);
}

void AudioSystem::stopPreview() { impl_->preview.reset(); }

bool AudioSystem::previewing() const {
    return impl_->preview && impl_->preview->loaded && ma_sound_is_playing(&impl_->preview->sound);
}

int AudioSystem::attachStream(std::shared_ptr<AudioStream> stream, const StreamVoice& voice) {
    Impl& d = *impl_;
    if (!d.ok || !stream) return -1;
    auto entry = std::make_unique<Impl::StreamEntry>();
    entry->stream = std::move(stream);
    entry->config = voice;
    entry->reader = entry->stream->addReader(voice.master);
    if (entry->reader < 0) return -1;  // ya hay 8 lectores
    if (voice.master) entry->stream->setOutputLatency(outputLatencySeconds());
    ecs::Entity emitter = voice.emitter.valid() ? voice.emitter : ecs::Entity{};
    const AudioSource settings = Impl::streamSettings(voice, emitter);
    if (!d.buildStreamVoice(*entry, settings.spatial)) return -1;  // el destructor suelta el lector
    entry->voice->queried = false;
    d.apply(*entry->voice, settings, emitter.valid() ? emitter.worldPosition() : Vec3{}, 0.0f, emitter);
    d.startStreamVoice(*entry);
    const int handle = d.next_stream_handle;
    d.next_stream_handle = d.next_stream_handle >= 0x7FFFFFFF ? 1 : d.next_stream_handle + 1;
    d.stream_voices[handle] = std::move(entry);
    return handle;
}

void AudioSystem::updateStream(int handle, const StreamVoice& voice) {
    Impl& d = *impl_;
    const auto it = d.stream_voices.find(handle);
    if (it == d.stream_voices.end() || !it->second) return;  // obsoleto (stop, escena nueva): nada
    Impl::StreamEntry& entry = *it->second;
    const bool master = entry.config.master;  // el lector se creo con este papel
    entry.config = voice;
    entry.config.master = master;
    d.refreshStreamVoice(entry, voice.emitter.valid() ? voice.emitter : ecs::Entity{}, 0.0f);
}

void AudioSystem::detachStream(int handle) { impl_->stream_voices.erase(handle); }

std::uint32_t AudioSystem::sampleRate() const {
    return impl_->ok ? ma_engine_get_sample_rate(&impl_->engine) : static_cast<std::uint32_t>(impl_->rate);
}

std::uint32_t AudioSystem::channelCount() const {
    return impl_->ok ? ma_engine_get_channels(&impl_->engine) : impl_->channels;
}

double AudioSystem::outputLatencySeconds() const {
    if (!impl_->ok) return 0.0;
    ma_device* device = ma_engine_get_device(&impl_->engine);
    if (device == nullptr) return 0.0;  // sin dispositivo (pruebas): lo leido es lo que se oye
    const double rate = static_cast<double>(device->playback.internalSampleRate);
    const double frames = static_cast<double>(device->playback.internalPeriodSizeInFrames) *
                          static_cast<double>(std::max<ma_uint32>(device->playback.internalPeriods, 1));
    return rate > 0.0 ? frames / rate : 0.0;
}

// --- Buses del mezclador ---------------------------------------------------------

bool AudioSystem::addBus(const std::string& name, const std::string& parent) {
    Mixer& m = impl_->mixer;
    if (name.empty() || m.find(name) >= 0) return false;
    const int p = m.find(parent.empty() ? std::string(mixer::kMaster) : parent);
    if (p < 0) return false;
    m.add(name, p, false);
    impl_->mixerChanged();
    return true;
}

bool AudioSystem::hasBus(const std::string& name) const { return impl_->mixer.find(name) >= 0; }

bool AudioSystem::sameBusName(const std::string& a, const std::string& b) {
    return !a.empty() && !b.empty() && canonicalBus(a) == canonicalBus(b);
}

bool AudioSystem::setBusParent(const std::string& name, const std::string& parent) {
    Mixer& m = impl_->mixer;
    const int b = m.find(name);
    const int p = m.find(parent);
    // Master (0) no tiene padre; sin ciclos (tampoco por los envios: el padre no puede llegar al bus).
    if (b <= 0 || p < 0 || m.ancestorOf(b, p) || m.reaches(p, b)) return false;
    const int before = m.buses[static_cast<std::size_t>(b)].parent;
    m.buses[static_cast<std::size_t>(b)].parent = p;
    // Revision (audiofis 2): como addDucking, sin dejar un ducking entre un bus y su padre.
    if (m.duckingLoops()) {
        m.buses[static_cast<std::size_t>(b)].parent = before;
        return false;
    }
    ++m.version;
    impl_->mixerChanged();
    return true;
}

void AudioSystem::setBusVolume(const std::string& name, float linear) {
    Mixer& m = impl_->mixer;
    const int b = m.find(name);
    if (b < 0) return;
    Mixer::Bus& bus = m.buses[static_cast<std::size_t>(b)];
    bus.volume = std::clamp(std::isfinite(linear) ? linear : 1.0f, 0.0f, 4.0f);
    bus.fading = false;  // un valor puesto a mano manda sobre una instantanea a medias
    impl_->mixerChanged();
}

float AudioSystem::busVolume(const std::string& name) const {
    const int b = impl_->mixer.find(name);
    return b < 0 ? -1.0f : impl_->mixer.buses[static_cast<std::size_t>(b)].volume;
}

void AudioSystem::setBusVolumeDb(const std::string& name, float db) { setBusVolume(name, dbToLinear(db)); }

float AudioSystem::busVolumeDb(const std::string& name) const {
    const float v = busVolume(name);
    return v < 0.0f ? -80.0f : linearToDb(v);
}

void AudioSystem::setBusMute(const std::string& name, bool mute) {
    Mixer& m = impl_->mixer;
    const int b = m.find(name);
    if (b < 0) return;
    m.buses[static_cast<std::size_t>(b)].mute = mute;
    impl_->mixerChanged();
}

bool AudioSystem::busMuted(const std::string& name) const {
    const int b = impl_->mixer.find(name);
    return b >= 0 && impl_->mixer.buses[static_cast<std::size_t>(b)].mute;
}

float AudioSystem::busGain(const std::string& name) const {
    const int b = impl_->mixer.find(name);
    return b < 0 ? 0.0f : impl_->mixer.gain(b);
}

std::vector<AudioBusInfo> AudioSystem::buses() const {
    const Mixer& m = impl_->mixer;
    std::vector<AudioBusInfo> out;
    out.reserve(m.buses.size());
    for (const Mixer::Bus& b : m.buses) {
        AudioBusInfo info;
        info.name = b.name;
        info.parent = b.parent >= 0 ? m.buses[static_cast<std::size_t>(b.parent)].name : std::string();
        info.volume = b.volume;
        info.mute = b.mute;
        info.solo = b.solo;
        info.duck = b.duck;
        info.gain = b.gain;
        info.builtin = b.builtin;
        info.effects = b.effects;
        for (const Mixer::Bus::Send& s : b.sends) {
            if (s.target >= 0 && s.target < static_cast<int>(m.buses.size())) {
                info.sends.push_back(AudioBusSend{m.buses[static_cast<std::size_t>(s.target)].name, s.level, s.pre_fader});
            }
        }
        out.push_back(std::move(info));
    }
    return out;
}

void AudioSystem::resetBuses() {
    Impl& d = *impl_;
    d.mixer.reset();
    if (d.has_project_mixer) {
        const AudioMixerSettings settings = d.project_mixer;
        applyMixerSettings(settings);
        return;
    }
    d.mixerChanged();
}

void AudioSystem::setBusSolo(const std::string& name, bool solo) {
    Mixer& m = impl_->mixer;
    const int b = m.find(name);
    if (b < 0) return;
    m.buses[static_cast<std::size_t>(b)].solo = solo;
    impl_->mixerChanged();
}

bool AudioSystem::busSoloed(const std::string& name) const {
    const int b = impl_->mixer.find(name);
    return b >= 0 && impl_->mixer.buses[static_cast<std::size_t>(b)].solo;
}

bool AudioSystem::setBusEffects(const std::string& name, const AudioBusEffects& effects) {
    Mixer& m = impl_->mixer;
    const int b = m.find(name);
    if (b < 0) return false;
    AudioBusEffects e = effects;
    // Valores con sentido aunque vengan de un script o de un archivo editado a
    // mano. Revision: NaN tambien en todos (std::clamp deja pasar un NaN, y un
    // NaN en el compresor o la reverberacion callaba todo lo que pasa por Master).
    const AudioBusEffects def;
    const auto fix = [](float value, float fallback, float lo, float hi) {
        return std::clamp(std::isfinite(value) ? value : fallback, lo, hi);
    };
    e.high_pass_cutoff = fix(e.high_pass_cutoff, def.high_pass_cutoff, 10.0f, 20000.0f);
    e.low_pass_cutoff = fix(e.low_pass_cutoff, def.low_pass_cutoff, 10.0f, 22000.0f);
    e.compressor_threshold = fix(e.compressor_threshold, def.compressor_threshold, -60.0f, 0.0f);
    e.compressor_ratio = fix(e.compressor_ratio, def.compressor_ratio, 1.0f, 20.0f);
    e.compressor_attack = fix(e.compressor_attack, def.compressor_attack, 0.0001f, 1.0f);
    e.compressor_release = fix(e.compressor_release, def.compressor_release, 0.001f, 5.0f);
    e.compressor_makeup = fix(e.compressor_makeup, def.compressor_makeup, -24.0f, 24.0f);
    e.reverb_room = fix(e.reverb_room, def.reverb_room, 0.0f, 1.0f);
    e.reverb_damping = fix(e.reverb_damping, def.reverb_damping, 0.0f, 1.0f);
    e.reverb_wet = fix(e.reverb_wet, def.reverb_wet, 0.0f, 1.0f);
    e.reverb_dry = fix(e.reverb_dry, def.reverb_dry, 0.0f, 1.0f);
    e.limiter_ceiling = fix(e.limiter_ceiling, def.limiter_ceiling, -40.0f, 0.0f);
    e.limiter_release = fix(e.limiter_release, def.limiter_release, 0.001f, 2.0f);
    m.buses[static_cast<std::size_t>(b)].effects = e;
    impl_->mixerChanged();
    return true;
}

AudioBusEffects AudioSystem::busEffects(const std::string& name) const {
    const int b = impl_->mixer.find(name);
    return b < 0 ? AudioBusEffects{} : impl_->mixer.buses[static_cast<std::size_t>(b)].effects;
}

bool AudioSystem::addBusSend(const std::string& from, const std::string& to, float level, bool pre_fader) {
    Mixer& m = impl_->mixer;
    const int a = m.find(from);
    const int b = m.find(to);
    if (a < 0 || b < 0 || a == b) return false;
    Mixer::Bus& bus = m.buses[static_cast<std::size_t>(a)];
    const float lv = std::clamp(std::isfinite(level) ? level : 1.0f, 0.0f, 4.0f);
    for (Mixer::Bus::Send& s : bus.sends) {
        if (s.target == b) {
            s.level = lv;
            s.pre_fader = pre_fader;
            impl_->mixerChanged();
            return true;
        }
    }
    // Sin ciclos: lo que llega a `to` no puede volver a `from`.
    if (static_cast<int>(bus.sends.size()) >= kMaxBusSends || m.reaches(b, a)) return false;
    bus.sends.push_back(Mixer::Bus::Send{b, lv, pre_fader});
    ++m.version;
    impl_->mixerChanged();
    return true;
}

bool AudioSystem::removeBusSend(const std::string& from, const std::string& to) {
    Mixer& m = impl_->mixer;
    const int a = m.find(from);
    const int b = m.find(to);
    if (a < 0 || b < 0) return false;
    auto& sends = m.buses[static_cast<std::size_t>(a)].sends;
    const auto it = std::find_if(sends.begin(), sends.end(), [b](const Mixer::Bus::Send& s) { return s.target == b; });
    if (it == sends.end()) return false;
    sends.erase(it);
    ++m.version;
    impl_->mixerChanged();
    return true;
}

std::vector<AudioBusSend> AudioSystem::busSends(const std::string& name) const {
    const Mixer& m = impl_->mixer;
    std::vector<AudioBusSend> out;
    const int b = m.find(name);
    if (b < 0) return out;
    for (const Mixer::Bus::Send& s : m.buses[static_cast<std::size_t>(b)].sends) {
        if (s.target >= 0 && s.target < static_cast<int>(m.buses.size())) {
            out.push_back(AudioBusSend{m.buses[static_cast<std::size_t>(s.target)].name, s.level, s.pre_fader});
        }
    }
    return out;
}

AudioBusMeter AudioSystem::busMeter(const std::string& name) const {
    const int b = impl_->mixer.find(name);
    return b < 0 ? AudioBusMeter{} : impl_->mixer.buses[static_cast<std::size_t>(b)].meter;
}

std::vector<AudioDuckingInfo> AudioSystem::duckings() const {
    const Mixer& m = impl_->mixer;
    std::vector<AudioDuckingInfo> out;
    for (const Mixer::Duck& d : m.ducks) {
        if (d.trigger < 0 || d.target < 0) continue;
        AudioDuckingInfo info;
        info.id = d.id;
        info.trigger = m.buses[static_cast<std::size_t>(d.trigger)].name;
        info.target = m.buses[static_cast<std::size_t>(d.target)].name;
        info.amount_db = d.amount_db;
        info.attack = d.attack;
        info.release = d.release;
        info.threshold = d.threshold;
        out.push_back(info);
    }
    return out;
}

void AudioSystem::applyMixerSettings(const AudioMixerSettings& settings) {
    Impl& d = *impl_;
    d.project_mixer = settings;
    d.has_project_mixer = true;
    Mixer& m = d.mixer;
    m.reset();
    // Primero todos los buses (bajo Master), luego los padres: el archivo
    // puede nombrar un hijo antes que su padre.
    for (const AudioMixerSettings::Bus& b : settings.buses) {
        if (!b.name.empty() && m.find(b.name) < 0) m.add(b.name, 0, false);
    }
    for (const AudioMixerSettings::Bus& b : settings.buses) {
        const int index = m.find(b.name);
        if (index < 0) continue;
        if (index > 0 && !b.parent.empty() && !setBusParent(b.name, b.parent)) {
            std::cerr << "[Audio] Mezclador: el bus \"" << b.name << "\" no puede colgar de \"" << b.parent << "\"\n";
        }
        Mixer::Bus& bus = m.buses[static_cast<std::size_t>(index)];
        bus.volume = std::clamp(std::isfinite(b.volume) ? b.volume : 1.0f, 0.0f, 4.0f);
        bus.mute = b.mute;
        setBusEffects(b.name, b.effects);
    }
    for (const AudioMixerSettings::Bus& b : settings.buses) {
        for (const AudioBusSend& s : b.sends) {
            if (!addBusSend(b.name, s.target, s.level, s.pre_fader)) {
                std::cerr << "[Audio] Mezclador: no se puede enviar \"" << b.name << "\" a \"" << s.target << "\"\n";
            }
        }
    }
    for (const AudioDuckingInfo& k : settings.ducking) {
        if (addDucking(k.trigger, k.target, k.amount_db, k.attack, k.release, k.threshold) < 0) {
            std::cerr << "[Audio] Mezclador: ducking de \"" << k.trigger << "\" a \"" << k.target << "\" no valido\n";
        }
    }
    for (const AudioMixerSettings::Snapshot& s : settings.snapshots) setSnapshot(s.name, s.volumes);
    if (!settings.start_snapshot.empty()) transitionToSnapshot(settings.start_snapshot, 0.0f);
    ++m.version;
    d.mixerChanged();
}

AudioMixerSettings AudioSystem::mixerSettings() const {
    const Mixer& m = impl_->mixer;
    AudioMixerSettings out;
    for (const AudioBusInfo& info : buses()) {
        AudioMixerSettings::Bus b;
        b.name = info.name;
        b.parent = info.parent;
        b.volume = info.volume;
        b.mute = info.mute;
        b.effects = info.effects;
        b.sends = info.sends;
        out.buses.push_back(std::move(b));
    }
    out.ducking = duckings();
    for (const auto& [name, volumes] : m.snapshots) out.snapshots.push_back(AudioMixerSettings::Snapshot{name, volumes});
    std::sort(out.snapshots.begin(), out.snapshots.end(),
              [](const AudioMixerSettings::Snapshot& a, const AudioMixerSettings::Snapshot& b) { return a.name < b.name; });
    if (impl_->has_project_mixer) out.start_snapshot = impl_->project_mixer.start_snapshot;
    return out;
}

int AudioSystem::addDucking(const std::string& trigger, const std::string& target, float amount_db, float attack,
                            float release, float threshold) {
    Mixer& m = impl_->mixer;
    Mixer::Duck d;
    d.trigger = m.find(trigger);
    d.target = m.find(target);
    if (d.trigger < 0 || d.target < 0 || d.trigger == d.target) return -1;
    // Revision: si uno cuelga del otro, lo que suena por el disparador ya
    // lleva la bajada (o es el mismo sonido): se bajaria a si mismo y oscilaria.
    if (m.ancestorOf(d.target, d.trigger) || m.ancestorOf(d.trigger, d.target)) return -1;
    // Revision: un NaN (de un script) pasaba std::clamp/std::max y dejaba la
    // bajada en NaN: el bus de destino y todo lo que cuelga de el, mudos.
    const Mixer::Duck def;
    d.amount_db = std::clamp(std::isfinite(amount_db) ? amount_db : def.amount_db, -80.0f, 0.0f);
    d.attack = std::isnan(attack) ? def.attack : std::max(attack, 0.0f);
    d.release = std::isnan(release) ? def.release : std::max(release, 0.0f);
    d.threshold = std::isnan(threshold) ? def.threshold : std::max(threshold, 0.0f);
    d.id = m.next_duck++;
    m.ducks.push_back(d);
    return d.id;
}

void AudioSystem::removeDucking(int id) {
    Mixer& m = impl_->mixer;
    m.ducks.erase(std::remove_if(m.ducks.begin(), m.ducks.end(), [id](const Mixer::Duck& d) { return d.id == id; }),
                  m.ducks.end());
    for (Mixer::Bus& b : m.buses) b.duck = 1.0f;
    for (const Mixer::Duck& d : m.ducks) m.buses[static_cast<std::size_t>(d.target)].duck *= d.current;
    impl_->mixerChanged();
}

void AudioSystem::clearDucking() {
    Mixer& m = impl_->mixer;
    m.ducks.clear();
    for (Mixer::Bus& b : m.buses) b.duck = 1.0f;
    impl_->mixerChanged();
}

void AudioSystem::setSnapshot(const std::string& name, const std::vector<std::pair<std::string, float>>& volumes) {
    if (name.empty()) return;
    // Revision: sin NaN (al aplicarla dejaba el bus, y lo que cuelga de el, mudo).
    std::vector<std::pair<std::string, float>> clean;
    clean.reserve(volumes.size());
    for (const auto& [bus, volume] : volumes) {
        if (std::isnan(volume)) continue;
        clean.emplace_back(bus, std::clamp(volume, 0.0f, 4.0f));
    }
    impl_->mixer.snapshots[name] = std::move(clean);
}

void AudioSystem::saveSnapshot(const std::string& name) {
    if (name.empty()) return;
    std::vector<std::pair<std::string, float>> volumes;
    for (const Mixer::Bus& b : impl_->mixer.buses) volumes.emplace_back(b.name, b.fading ? dbToLinear(b.fade_to_db) : b.volume);
    impl_->mixer.snapshots[name] = std::move(volumes);
}

bool AudioSystem::transitionToSnapshot(const std::string& name, float seconds) {
    Mixer& m = impl_->mixer;
    const auto it = m.snapshots.find(name);
    if (it == m.snapshots.end()) return false;
    for (const auto& [bus_name, volume] : it->second) {
        const int b = m.find(bus_name);
        if (b < 0) continue;
        if (std::isnan(volume)) continue;  // Revision: ver setSnapshot
        Mixer::Bus& bus = m.buses[static_cast<std::size_t>(b)];
        const float target = std::clamp(volume, 0.0f, 4.0f);
        if (!(seconds > 0.0f)) {  // Revision: NaN = sin transicion
            bus.volume = target;
            bus.fading = false;
            continue;
        }
        bus.fading = true;
        bus.fade_from_db = linearToDb(bus.volume);
        bus.fade_to_db = linearToDb(target);
        bus.fade_time = 0.0f;
        bus.fade_duration = seconds;
    }
    impl_->mixerChanged();
    return true;
}

std::vector<std::string> AudioSystem::snapshots() const {
    std::vector<std::string> names;
    for (const auto& [name, volumes] : impl_->mixer.snapshots) names.push_back(name);
    std::sort(names.begin(), names.end());
    return names;
}

void AudioSystem::updateBuses(float delta_seconds) {
    impl_->mixer.update(delta_seconds);
    impl_->pushBusSettings();
    impl_->pollMeters(delta_seconds);
}

void registerAudioComponents() {
    ecs::ComponentRegistry& registry = ecs::ComponentRegistry::instance();
    if (registry.find("AudioSource") == nullptr) {
        registry.registerComponent<AudioSource>("AudioSource", "Audio Source", "Audio");
        registry.registerComponent<AudioListener>("AudioListener", "Audio Listener", "Audio");
    }
    if (registry.find("AudioReverbZone") == nullptr) {
        registry.registerComponent<AudioReverbZone>("AudioReverbZone", "Audio Reverb Zone", "Audio");
    }
}

}  // namespace cramion::audio
