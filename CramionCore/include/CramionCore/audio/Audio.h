#ifndef CRAMION_CORE_AUDIO_H
#define CRAMION_CORE_AUDIO_H

// Audio como el de Unity (miniaudio por debajo):
//
//   AudioSource    un sonido en una entidad: clip (WAV, MP3, FLAC u OGG en
//                  Assets), volumen, tono, bucle, sonar al empezar y 2D o 3D.
//                  En 3D se atenua con la distancia (min/max, logaritmica o
//                  lineal), se situa a izquierda/derecha y tiene efecto Doppler.
//   AudioListener  los oidos (normalmente en la camara). Sin ninguno, la
//                  camara que se esta viendo. Activa la OCLUSION: un sonido
//                  con paredes (colliders) entre el y el oyente se oye tapado
//                  (mas bajo y sin agudos), como detras de una puerta cerrada
//                  o dentro de una casa. Tambien un paso bajo general (bajo
//                  el agua, menus) y el volumen general.
//   Efectos        cada AudioSource: paso bajo, paso alto, eco y cuanto
//                  manda a la reverberacion.
//   AudioReverbZone  una esfera (como la de Unity): con el oyente dentro,
//                  los sonidos reverberan como en esa sala o cueva.
//   AudioSystem    lo reproduce en Play; los scripts lo usan (play, stop,
//                  playOneShot) y el editor para escuchar un clip.

#include "CramionCore/ecs/Reflection.h"
#include "CramionCore/ecs/World.h"

#include <CramionFX/core/Math.h>

#include <filesystem>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace cramion::audio {

enum class Rolloff : int { Logarithmic = 0, Linear = 1 };

struct AudioSource {
    std::string clip;  // ruta dentro de Assets
    float volume = 1.0f;
    float pitch = 1.0f;
    bool loop = false;
    bool play_on_awake = true;
    bool mute = false;
    bool spatial = true;       // 3D (false = 2D: musica, interfaz)
    float pan = 0.0f;          // 2D: -1 izquierda .. 1 derecha
    float min_distance = 1.0f;   // 3D: hasta aqui, volumen completo
    float max_distance = 50.0f;  // 3D: desde aqui ya no baja mas
    Rolloff rolloff = Rolloff::Logarithmic;
    float doppler = 1.0f;
    // --- Efectos ---
    bool occlusion = true;         // se tapa con paredes (si el AudioListener tiene la oclusion)
    bool low_pass = false;         // paso bajo: quita agudos (radio, telefono, lejos)
    float low_pass_cutoff = 5000.0f;   // Hz
    bool high_pass = false;        // paso alto: quita graves (radio pequena, altavoz)
    float high_pass_cutoff = 300.0f;   // Hz
    bool echo = false;             // eco
    float echo_delay = 0.35f;      // segundos (hasta 2)
    float echo_decay = 0.45f;      // cada repeticion (0..0.95)
    float echo_wet = 0.5f;         // cuanto eco se oye
    float reverb_send = 1.0f;      // cuanto va a la reverberacion de las AudioReverbZone
    // Bus del mezclador por el que sale (vacio = "Efectos"; ver AudioSystem::setBusVolume).
    std::string bus;

    void reflect(ecs::PropertyVisitor& v);
};

// --- Buses (el mezclador: AudioMixer de Unity, Submix de Unreal, AudioServer de Godot) ---
// Arbol de buses con volumen y silencio; el volumen que llega es el producto
// del bus y de sus padres (y del ducking). Siempre existen estos; el juego
// puede anadir los suyos (addBus, o usando un nombre nuevo en AudioSource::bus).
//   Master
//   +- Musica   +- Efectos (las AudioSource sin bus y los sonidos sueltos)
//   +- Ambiente (lluvia, viento y truenos del clima)   +- Voces   +- UI
namespace mixer {
inline constexpr const char* kMaster = "Master";
inline constexpr const char* kMusic = "Musica";
inline constexpr const char* kEffects = "Efectos";
inline constexpr const char* kAmbient = "Ambiente";
inline constexpr const char* kVoices = "Voces";
inline constexpr const char* kUi = "UI";
}  // namespace mixer

struct AudioBusInfo {
    std::string name;
    std::string parent;  // vacio en Master
    float volume = 1.0f;  // lineal (el suyo)
    bool mute = false;
    float duck = 1.0f;    // lo que le quita el ducking ahora (1 = nada)
    float gain = 1.0f;    // el que llega: con los padres, el silencio y el ducking
    bool builtin = false;
};

// Decibelios <-> lineal (-80 dB o menos = 0).
float linearToDb(float linear);
float dbToLinear(float db);

struct AudioListener {
    float volume = 1.0f;  // volumen general
    // Oclusion: paredes entre el sonido y el oyente (raycast de fisica).
    bool occlusion = true;
    float occlusion_cutoff = 900.0f;   // Hz: agudos que quedan con una pared
    float occlusion_volume = 0.45f;    // volumen que pasa por cada pared (0..1)
    int occlusion_max_walls = 3;       // mas paredes no tapan mas
    float occlusion_speed = 8.0f;      // rapidez del cambio (abrir/cerrar una puerta)
    // Paso bajo de todo lo que se oye (bajo el agua, menu de pausa).
    bool low_pass = false;
    float low_pass_cutoff = 800.0f;
    void reflect(ecs::PropertyVisitor& v);
};

// Reverberacion por zonas: dentro de min_distance, entera; hasta
// max_distance se mezcla con lo de fuera.
enum class ReverbPreset : int { Custom = 0, Room, Bathroom, Hall, Cave, Arena, Forest, Underwater };

struct AudioReverbZone {
    float min_distance = 5.0f;
    float max_distance = 12.0f;
    ReverbPreset preset = ReverbPreset::Room;
    float room_size = 0.6f;  // 0..1 (Custom): largo de la cola
    float damping = 0.5f;    // 0..1 (Custom): cuanto se apagan los agudos
    float level = 0.5f;      // 0..1: cuanta reverberacion se oye

    void reflect(ecs::PropertyVisitor& v);
};
// Tamano, amortiguacion y nivel de un preset (Custom = los de la zona).
void reverbPresetValues(const AudioReverbZone& zone, float& room_size, float& damping, float& level);

// Voz de streaming (audio de un video, AudioStream.h).
class AudioStream;
struct StreamVoice {
    ecs::Entity emitter;              // donde suena (su Transform)
    bool use_source_settings = false; // modo AudioSource: volumen/3D/efectos/oclusion del AudioSource del emisor
    bool spatial = true;              // espacial: se mezcla a mono antes del espacializador
    float min_distance = 1.0f, max_distance = 30.0f;
    float volume = 1.0f;              // se multiplica por el del AudioSource si use_source_settings
    float pitch = 1.0f;               // velocidad de reproduccion
    bool master = false;              // su lector marca el reloj del video (el escritor lo respeta)
};

class AudioSystem {
public:
    // Cuantas paredes hay entre `from` (oyente) y `to` (sonido). La pone el
    // juego/editor con la fisica (physicsOcclusionQuery); sin ella, ninguna.
    using OcclusionQuery = std::function<float(const core::Vec3& from, const core::Vec3& to, ecs::Entity source,
                                               ecs::Entity listener)>;
    AudioSystem();
    // Pruebas: sin altavoces; el sonido se saca con renderOffline.
    struct Offline {};
    explicit AudioSystem(Offline);
    ~AudioSystem();
    // Solo sin dispositivo: mezcla `frames` frames (entrelazados, 2 canales).
    void renderOffline(float* out, std::uint32_t frames);
    AudioSystem(const AudioSystem&) = delete;
    AudioSystem& operator=(const AudioSystem&) = delete;

    // Hay dispositivo de audio (si no, todo funciona en silencio).
    bool available() const;
    void setAssetsRoot(const std::filesystem::path& root);

    // Play: suenan los que tienen play_on_awake.
    void start(ecs::World& world);
    // Cada frame: posiciones, oyente, fuentes nuevas o quitadas y los ajustes
    // del Inspector. Sin AudioListener, el oyente es la camara dada.
    void update(ecs::World& world, float delta_seconds, const core::Vec3& camera_position,
                const core::Vec3& camera_forward);
    // Origen flotante (ecs/FloatingOrigin.h): el mundo se desplazo -offset;
    // la ultima posicion de cada fuente y del oyente (si no, el efecto Doppler veria un salto de un kilometro).
    void shiftOrigin(const core::Vec3& offset);
    // Fin del Play: silencio. Cada fuente y sonido suelto se para y se libera,
    // el ambiente (lluvia, viento, truenos) se calla, la reverberacion se
    // vacia y el volumen y el paso bajo del oyente vuelven a lo normal.
    void stop();
    bool running() const;
    // Pausa del Play (editor): lo que suena se queda callado donde iba (las
    // fuentes, los sonidos sueltos y el ambiente) y sigue al quitarla.
    void setPaused(bool paused);
    bool paused() const;

    void play(ecs::Entity entity);
    void stop(ecs::Entity entity);
    void pause(ecs::Entity entity);
    bool isPlaying(ecs::Entity entity) const;
    // Un sonido suelto (disparo, golpe): en `position` (3D) o sin posicion (2D).
    // `bus`: el del mezclador (vacio = Efectos; las lineas de dialogo van por Voces).
    void playOneShot(const std::string& clip, const core::Vec3& position, float volume = 1.0f, bool spatial = true,
                     const std::string& bus = {});

    void setOcclusionQuery(OcclusionQuery query);
    // Paredes (suavizado) que tapan el sonido de la entidad ahora; -1 si no suena.
    float occlusionOf(ecs::Entity entity) const;
    // Reverberacion que se oye ahora (0 fuera de toda zona).
    float reverbLevel() const;

    // Editor: escuchar un archivo (2D) sin Play.
    void preview(const std::filesystem::path& file);
    void stopPreview();
    bool previewing() const;

    // Voz de streaming (video). No se virtualiza ni la toca la recarga por clip;
    // stop() las suelta todas y setPaused() las pausa. Con use_source_settings,
    // el clip propio de esa fuente se calla mientras este enganchada. El handle
    // lleva generacion: updateStream/detachStream ignoran los obsoletos.
    int attachStream(std::shared_ptr<AudioStream> stream, const StreamVoice& voice);  // -1 sin audio
    void updateStream(int handle, const StreamVoice& voice);
    void detachStream(int handle);
    // Formato del engine (el stream usa el nativo de la pista; miniaudio convierte).
    std::uint32_t sampleRate() const;
    std::uint32_t channelCount() const;
    // Latencia de salida del dispositivo (para el reloj del video); 0 sin dispositivo.
    double outputLatencySeconds() const;

    // --- Buses del mezclador (ver AudioBusInfo) ---
    // Los nombres no distinguen mayusculas y aceptan los de Unity/Unreal en
    // ingles ("Music", "SFX", "Ambient", "Voice"...). Los cambios duran lo que
    // el AudioSystem (no los toca stop(): son las opciones del juego);
    // resetBuses() lo deja todo como al empezar. Con los valores por defecto
    // (todo a 1, sin silencio ni ducking) se oye exactamente igual que sin buses.
    bool addBus(const std::string& name, const std::string& parent = mixer::kMaster);  // false si ya existe o el padre no
    bool hasBus(const std::string& name) const;
    bool setBusParent(const std::string& name, const std::string& parent);  // no con Master ni haciendo un ciclo
    void setBusVolume(const std::string& name, float linear);  // 0..4
    float busVolume(const std::string& name) const;            // -1 si no existe
    void setBusVolumeDb(const std::string& name, float db);
    float busVolumeDb(const std::string& name) const;
    void setBusMute(const std::string& name, bool mute);
    bool busMuted(const std::string& name) const;
    float busGain(const std::string& name) const;  // el que llega ahora (padres, silencio, ducking)
    std::vector<AudioBusInfo> buses() const;       // en orden de creacion (Master primero)
    void resetBuses();                              // los de serie a 1, sin los del juego, ducking ni instantaneas

    // Ducking (sidechain): mientras suena algo por `trigger` (lo que llega
    // pasa de `threshold`), `target` baja `amount_db` decibelios en
    // `attack` segundos y vuelve en `release`. Devuelve su id (-1 si un bus no
    // existe, o si uno cuelga del otro: se bajaria a si mismo y oscilaria).
    int addDucking(const std::string& trigger, const std::string& target, float amount_db = -12.0f,
                   float attack = 0.08f, float release = 0.6f, float threshold = 0.01f);
    void removeDucking(int id);
    void clearDucking();

    // Instantaneas (Snapshots del AudioMixer): volumenes de varios buses con
    // un nombre; transitionToSnapshot los lleva alli en `seconds` (en dB, sin
    // saltos). saveSnapshot guarda los de ahora.
    void setSnapshot(const std::string& name, const std::vector<std::pair<std::string, float>>& volumes);
    void saveSnapshot(const std::string& name);
    bool transitionToSnapshot(const std::string& name, float seconds);
    std::vector<std::string> snapshots() const;
    // Avanza fundidos, ducking e instantaneas sin el resto de update() (pruebas).
    void updateBuses(float delta_seconds);

    // Memoria baja (MemoryPressure.h): suelta los sonidos de las fuentes que
    // no estan sonando (ni virtuales ni en la pausa del Play): su audio
    // decodificado sale de la memoria y se vuelve a leer en el siguiente
    // play(). Devuelve los bytes decodificados que tenian (aprox.; si otra
    // voz usa el mismo archivo, miniaudio lo guarda hasta que la suelte).
    std::uint64_t releaseIdleVoices();
    // Lo que ocupan ahora los sonidos decodificados (aprox.).
    std::uint64_t decodedBytes() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Extensiones de audio que se pueden reproducir.
bool isAudioFile(const std::filesystem::path& file);

// Aviso de cada AudioSystem::playOneShot (las repeticiones lo graban). Uno
// solo para todo el programa; vacio = ninguno.
using OneShotListener =
    std::function<void(const std::string& clip, const core::Vec3& position, float volume, bool spatial)>;
void setOneShotListener(OneShotListener listener);

void registerAudioComponents();

}  // namespace cramion::audio

namespace cramion::physics {
class PhysicsSystem;
}

namespace cramion::audio {

// Oclusion con los colliders de la fisica: cada cuerpo solido que corta la
// linea oyente-sonido es una pared (sin contar el propio sonido, el oyente ni
// sus padres o hijos: el cuerpo del jugador, la carcasa de la radio).
AudioSystem::OcclusionQuery physicsOcclusionQuery(const physics::PhysicsSystem& physics);

}  // namespace cramion::audio

#endif  // CRAMION_CORE_AUDIO_H
