// Pruebas del sistema de scripts y del audio (consola). Devuelve 0 si todo va.
//
// La API (Graphics, huesos, IK, ragdoll, getField/setField...) tiene sus
// pruebas en tests/native (una por modulo). Aqui: las escenas de antes de la
// 2.9 con el componente Script (se abren sin el), la plantilla de script nuevo
// y el audio.

#include "CramionCore/audio/Audio.h"
#include "CramionCore/environment/Environment.h"
#include "CramionCore/ecs/Components.h"
#include "CramionCore/ecs/SceneSerializer.h"
#include "CramionCore/ecs/World.h"
#include "CramionCore/physics/PhysicsComponents.h"
#include "CramionCore/physics/PhysicsSystem.h"
#include "CramionCore/replay/Replay.h"
#include "CramionCore/scripting/Scripting.h"

#include <CramionDM/Input.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <fstream>
#include <limits>
#include <string>
#include <thread>
#include <vector>

using namespace cramion;
using core::Vec3;

namespace {

int failures = 0;
int checks = 0;

void check(bool condition, const char* what) {
    ++checks;
    std::printf("  %s %s\n", condition ? "OK   " : "FALLO", what);
    if (!condition) ++failures;
}

const std::filesystem::path kRoot = std::filesystem::temp_directory_path() / "cramion_script_assets";

void testScripts() {
    std::printf("Scripts: escenas de antes de la 2.4.5 y plantilla\n");
    scripting::registerScriptComponents();
    // Una escena con el componente Script de antes (ya no existe): se abre
    // igual, sin el componente y con lo demas.
    ecs::World world;
    world.create("Mover").setLocalPosition(Vec3{1, 2, 3});
    nlohmann::json scene = nlohmann::json::parse(ecs::serializeWorld(world));
    bool injected = false;
    for (auto& record : scene["entities"]) {
        if (record.value("name", std::string()) != "Mover") continue;
        record["components"]["Script"] = {{"file", "Scripts/Mover.script"}, {"enabled", true}};
        injected = true;
    }
    ecs::World copy;
    const bool loaded = ecs::deserializeWorld(copy, scene.dump());
    const ecs::Entity c = copy.findByName("Mover");
    check(injected && loaded && c.valid() && core::length(c.worldPosition() - Vec3{1, 2, 3}) < 1e-4f,
          "una escena con el componente Script de antes se abre (sin el)");
    check(scripting::scriptTemplate("MiJugador").find("void MiJugador::update(float dt)") != std::string::npos,
          "plantilla de script nuevo (C++)");
}

// WAV de 0.5 s (seno 440 Hz, 16 bits mono).
void writeWav(const std::filesystem::path& file, double frequency = 440.0) {
    const std::uint32_t rate = 22050;
    const std::uint32_t samples = rate / 2;
    std::vector<std::int16_t> data(samples);
    for (std::uint32_t i = 0; i < samples; ++i) {
        data[i] = static_cast<std::int16_t>(std::sin(2.0 * 3.14159265 * frequency * i / rate) * 12000.0);
    }
    std::filesystem::create_directories(file.parent_path());
    std::ofstream out(file, std::ios::binary);
    const auto u32 = [&](std::uint32_t v) { out.write(reinterpret_cast<const char*>(&v), 4); };
    const auto u16 = [&](std::uint16_t v) { out.write(reinterpret_cast<const char*>(&v), 2); };
    out.write("RIFF", 4);
    u32(36 + samples * 2);
    out.write("WAVEfmt ", 8);
    u32(16);
    u16(1);
    u16(1);
    u32(rate);
    u32(rate * 2);
    u16(2);
    u16(16);
    out.write("data", 4);
    u32(samples * 2);
    out.write(reinterpret_cast<const char*>(data.data()), samples * 2);
}

void testAudio() {
    std::printf("Audio\n");
    writeWav(kRoot / "Audio" / "tono.wav");
    check(audio::isAudioFile("x/musica.OGG") && audio::isAudioFile("a.mp3") && !audio::isAudioFile("a.png"),
          "extensiones de audio");
    audio::registerAudioComponents();
    ecs::World world;
    ecs::Entity e = world.create("Altavoz");
    e.setWorldPosition(Vec3{3.0f, 0.0f, 0.0f});
    audio::AudioSource& source = e.add<audio::AudioSource>();
    source.clip = "Audio/tono.wav";
    source.loop = true;
    ecs::World copy;
    ecs::deserializeWorld(copy, ecs::serializeWorld(world));
    check(copy.findByName("Altavoz").valid() && copy.findByName("Altavoz").get<audio::AudioSource>().loop,
          "AudioSource en la escena");

    // CRAMION_TESTS_SILENT (CTest): sin crear el dispositivo de audio (no se
    // abren los altavoces), nada suena.
    if (std::getenv("CRAMION_TESTS_SILENT") != nullptr) {
        std::printf("  (CRAMION_TESTS_SILENT: se saltan las pruebas de reproduccion)\n");
        return;
    }
    audio::AudioSystem system;
    system.setAssetsRoot(kRoot);
    if (!system.available()) {
        std::printf("  (sin dispositivo de audio: se saltan las pruebas de reproduccion)\n");
        return;
    }
    system.start(world);
    system.update(world, 0.016f, Vec3{}, Vec3{0, 0, -1});
    check(system.isPlaying(e), "suena al empezar (play_on_awake), en 3D");
    system.stop(e);
    check(!system.isPlaying(e), "stop");
    system.play(e);
    check(system.isPlaying(e), "play");
    system.stop();
    check(!system.isPlaying(e), "fin del Play: silencio");
}

// Oclusion: una puerta (BoxCollider) entre el oyente y un sonido lo tapa;
// abrirla (moverla) o apagar la oclusion en el AudioListener lo destapa.
void testAudioOcclusion() {
    std::printf("Audio: oclusion, efectos y reverberacion\n");
    ecs::World world;
    ecs::Entity ears = world.create("Camara");
    audio::AudioListener& listener = ears.add<audio::AudioListener>();
    ears.add<physics::CapsuleCollider>();  // el cuerpo del jugador no cuenta como pared
    ecs::Entity radio = world.create("Radio");
    radio.setWorldPosition(Vec3{6.0f, 0.0f, 0.0f});
    radio.add<physics::BoxCollider>().size = Vec3{0.5f, 0.5f, 0.5f};  // su carcasa tampoco
    audio::AudioSource& source = radio.add<audio::AudioSource>();
    source.clip = "Audio/tono.wav";
    source.loop = true;
    source.echo = true;
    source.low_pass = true;
    ecs::Entity door = world.create("Puerta");
    door.setWorldPosition(Vec3{3.0f, 0.0f, 0.0f});
    door.add<physics::BoxCollider>().size = Vec3{0.2f, 3.0f, 3.0f};
    ecs::Entity wall = world.create("Pared");
    wall.setWorldPosition(Vec3{4.5f, 0.0f, 0.0f});
    wall.add<physics::BoxCollider>().size = Vec3{0.2f, 3.0f, 3.0f};
    wall.setActive(false);

    physics::PhysicsSystem physics;
    physics.start(world);
    physics.update(world, 0.0f, false);
    const audio::AudioSystem::OcclusionQuery query = audio::physicsOcclusionQuery(physics);
    check(query(Vec3{}, radio.worldPosition(), radio, ears) == 1.0f, "la puerta cerrada es una pared");
    wall.setActive(true);
    physics.update(world, 0.0f, false);
    check(query(Vec3{}, radio.worldPosition(), radio, ears) == 2.0f, "puerta y pared: dos");
    wall.setActive(false);
    physics.update(world, 0.0f, false);

    // CRAMION_TESTS_SILENT (CTest): sin crear el dispositivo de audio (no se
    // abren los altavoces), nada suena.
    if (std::getenv("CRAMION_TESTS_SILENT") != nullptr) {
        std::printf("  (CRAMION_TESTS_SILENT: se saltan las pruebas de reproduccion)\n");
        return;
    }
    audio::AudioSystem system;
    system.setAssetsRoot(kRoot);
    if (!system.available()) {
        std::printf("  (sin dispositivo de audio: se saltan las pruebas de reproduccion)\n");
        return;
    }
    system.setOcclusionQuery(query);
    system.start(world);
    const auto run = [&](int frames) {
        for (int i = 0; i < frames; ++i) {
            physics.update(world, 1.0f / 60.0f, false);
            system.update(world, 1.0f / 60.0f, Vec3{}, Vec3{0, 0, -1});
        }
    };
    run(5);
    check(system.isPlaying(radio) && system.occlusionOf(radio) > 0.95f, "con la puerta cerrada suena tapado");
    door.setWorldPosition(Vec3{3.0f, 0.0f, 10.0f});  // se abre
    run(60);
    check(system.occlusionOf(radio) < 0.05f, "al abrir la puerta se destapa (con fundido)");
    door.setWorldPosition(Vec3{3.0f, 0.0f, 0.0f});
    run(60);
    check(system.occlusionOf(radio) > 0.95f, "al cerrarla vuelve a sonar tapado");
    world.findByName("Camara").get<audio::AudioListener>().occlusion = false;
    run(60);
    check(system.occlusionOf(radio) < 0.05f, "apagar la oclusion en el Audio Listener");
    (void)listener;

    // Reverberacion: dentro de la zona, fuera nada.
    ecs::Entity cave = world.create("Cueva");
    audio::AudioReverbZone& zone = cave.add<audio::AudioReverbZone>();
    zone.preset = audio::ReverbPreset::Cave;
    zone.level = 0.8f;
    run(1);
    check(system.reverbLevel() > 0.79f, "dentro de una Audio Reverb Zone reverbera");
    cave.setWorldPosition(Vec3{100.0f, 0.0f, 0.0f});
    run(1);
    check(system.reverbLevel() == 0.0f, "fuera de la zona, sin reverberacion");
    ecs::World copy;
    ecs::deserializeWorld(copy, ecs::serializeWorld(world));
    const ecs::Entity saved = copy.findByName("Radio");
    check(saved.valid() && saved.get<audio::AudioSource>().echo && copy.findByName("Cueva").has<audio::AudioReverbZone>(),
          "efectos y zona se guardan con la escena");
    system.stop();
}

// Lo que se oye de verdad (mezcla sin altavoces): la puerta y el paso bajo
// quitan la mayor parte de un tono agudo.
void testAudioRendered() {
    std::printf("Audio: senal mezclada (sin dispositivo)\n");
    writeWav(kRoot / "Audio" / "agudo.wav", 4000.0);
    ecs::World world;
    ecs::Entity ears = world.create("Camara");
    ears.add<audio::AudioListener>();
    ecs::Entity radio = world.create("Radio");
    radio.setWorldPosition(Vec3{0.0f, 0.0f, -4.0f});
    audio::AudioSource& source = radio.add<audio::AudioSource>();
    source.clip = "Audio/agudo.wav";
    source.loop = true;
    source.min_distance = 10.0f;  // sin atenuacion por distancia
    float walls = 0.0f;
    audio::AudioSystem system{audio::AudioSystem::Offline{}};
    system.setAssetsRoot(kRoot);
    system.setOcclusionQuery([&](const Vec3&, const Vec3&, ecs::Entity, ecs::Entity) { return walls; });
    system.start(world);
    std::vector<float> block(800 * 2);
    const auto rms = [&](int frames_of_warmup) {
        for (int i = 0; i < frames_of_warmup; ++i) {
            system.update(world, 1.0f / 60.0f, Vec3{}, Vec3{0, 0, -1});
            system.renderOffline(block.data(), 800);
        }
        double sum = 0.0;
        for (int i = 0; i < 6; ++i) {
            system.update(world, 1.0f / 60.0f, Vec3{}, Vec3{0, 0, -1});
            system.renderOffline(block.data(), 800);
            for (const float v : block) sum += static_cast<double>(v) * v;
        }
        return std::sqrt(sum / (6.0 * block.size()));
    };
    const double open = rms(30);
    walls = 1.0f;
    const double closed = rms(60);
    walls = 0.0f;
    const double reopened = rms(60);
    source.low_pass = true;
    source.low_pass_cutoff = 500.0f;
    const double filtered = rms(30);
    std::printf("  RMS: libre %.4f, tras la puerta %.4f, abierta %.4f, paso bajo 500 Hz %.4f\n", open, closed, reopened, filtered);
    check(open > 0.01, "el tono suena");
    check(closed < open * 0.3, "tras una pared se oye mucho mas bajo y apagado");
    check(std::abs(reopened - open) < open * 0.1, "al abrir vuelve a oirse igual");
    check(filtered < open * 0.2, "el paso bajo del Audio Source quita los agudos");
    system.stop();
}

// Al parar el Play no queda nada sonando: ni las fuentes, ni la lluvia y el
// viento sintetizados del ambiente (seguian sonando para siempre: fuera del
// Play nadie bajaba sus niveles), ni la cola de la reverberacion. Y la pausa
// del Play calla todo y lo deja seguir.
void testAudioStop() {
    std::printf("Audio: parar y pausar el Play\n");
    writeWav(kRoot / "Audio" / "agudo.wav", 4000.0);
    ecs::World world;
    world.create("Camara").add<audio::AudioListener>();
    ecs::Entity radio = world.create("Radio");
    audio::AudioSource& source = radio.add<audio::AudioSource>();
    source.clip = "Audio/agudo.wav";
    source.loop = true;
    source.min_distance = 10.0f;
    environment::Environment& env = world.create("Ambiente").add<environment::Environment>();
    env.runtime.initialized = true;
    env.runtime.current.rain = 1.0f;
    env.runtime.wind_speed = 14.0f;
    audio::AudioReverbZone& cave = world.create("Cueva").add<audio::AudioReverbZone>();
    cave.preset = audio::ReverbPreset::Cave;
    cave.level = 0.9f;
    audio::AudioSystem system{audio::AudioSystem::Offline{}};
    system.setAssetsRoot(kRoot);
    std::vector<float> block(800 * 2);  // 1/60 s a 48 kHz
    // `update`: como en Play (el editor solo llama a update() en Play).
    const auto rms = [&](bool update, int blocks) {
        double sum = 0.0;
        for (int i = 0; i < blocks; ++i) {
            if (update) system.update(world, 1.0f / 60.0f, Vec3{}, Vec3{0, 0, -1});
            system.renderOffline(block.data(), 800);
            for (const float v : block) sum += static_cast<double>(v) * v;
        }
        return std::sqrt(sum / (static_cast<double>(blocks) * block.size()));
    };
    system.start(world);
    rms(true, 60);  // la lluvia y el viento suben en ~0.35 s
    const double playing = rms(true, 6);
    source.mute = true;
    rms(true, 30);
    const double ambience = rms(true, 6);
    system.stop();
    rms(false, 2);  // el fundido (15 ms)
    const double stopped = rms(false, 60);
    std::printf("  RMS: en Play %.4f, solo el ambiente %.4f, tras parar %.6f\n", playing, ambience, stopped);
    check(playing > 0.01 && ambience > 0.005, "en Play suenan la radio, la lluvia y el viento");
    check(stopped < 1e-4, "al parar no queda nada sonando (fuentes, ambiente ni reverberacion)");
    check(!system.isPlaying(radio), "la fuente ya no suena (se libero)");

    // Pausa: todo callado; al quitarla sigue sonando.
    source.mute = false;
    system.start(world);
    rms(true, 60);
    system.setPaused(true);
    rms(false, 2);
    const double paused = rms(false, 30);
    system.setPaused(false);
    rms(true, 10);
    const double resumed = rms(true, 6);
    std::printf("  RMS: en pausa %.6f, al seguir %.4f\n", paused, resumed);
    check(paused < 1e-4, "en pausa no suena nada");
    check(resumed > 0.01 && system.isPlaying(radio), "al quitar la pausa sigue sonando");
    system.stop();
}


// Buses del mezclador: con los valores por defecto se oye igual que antes;
// volumen, silencio, padres, ducking e instantaneas cambian lo que llega.
void testAudioBuses() {
    std::printf("Audio: buses del mezclador (Master, Musica, Efectos...)\n");
    writeWav(kRoot / "Audio" / "agudo.wav", 4000.0);
    writeWav(kRoot / "Audio" / "voz.wav", 1000.0);
    ecs::World world;
    world.create("Camara").add<audio::AudioListener>();
    ecs::Entity radio = world.create("Radio");
    audio::AudioSource& source = radio.add<audio::AudioSource>();
    source.clip = "Audio/agudo.wav";
    source.loop = true;
    source.min_distance = 10.0f;
    audio::AudioSystem system{audio::AudioSystem::Offline{}};
    system.setAssetsRoot(kRoot);
    std::vector<float> block(800 * 2);
    const auto rms = [&](int warmup) {
        for (int i = 0; i < warmup; ++i) {
            system.update(world, 1.0f / 60.0f, Vec3{}, Vec3{0, 0, -1});
            system.renderOffline(block.data(), 800);
        }
        double sum = 0.0;
        for (int i = 0; i < 6; ++i) {
            system.update(world, 1.0f / 60.0f, Vec3{}, Vec3{0, 0, -1});
            system.renderOffline(block.data(), 800);
            for (const float v : block) sum += static_cast<double>(v) * v;
        }
        return std::sqrt(sum / (6.0 * block.size()));
    };

    // Los de serie y sus padres.
    const std::vector<audio::AudioBusInfo> buses = system.buses();
    bool tree_ok = buses.size() == 6 && buses[0].name == "Master" && buses[0].parent.empty();
    for (std::size_t i = 1; i < buses.size(); ++i) tree_ok = tree_ok && buses[i].parent == "Master" && buses[i].gain == 1.0f;
    check(tree_ok, "Master, Musica, Efectos, Ambiente, Voces y UI; todos a 1 bajo Master");
    check(system.hasBus("music") && system.hasBus("SFX") && system.hasBus("efectos") && !system.hasBus("Nada"),
          "nombres sin mayusculas y alias en ingles (Music, SFX)");
    check(std::abs(audio::linearToDb(0.5f) + 6.0206f) < 0.01f && std::abs(audio::dbToLinear(-6.0206f) - 0.5f) < 0.001f &&
              audio::dbToLinear(-80.0f) == 0.0f,
          "lineal <-> dB");

    system.start(world);
    const double base = rms(30);
    system.setBusVolume("Musica", 0.0f);  // otro bus: no cambia nada
    system.setBusVolume("Musica", 1.0f);
    const double same = rms(10);
    system.setBusVolume("Efectos", 0.5f);
    const double half = rms(10);
    system.setBusVolumeDb("Efectos", 0.0f);
    system.setBusVolume("Master", 0.25f);
    const double master = rms(10);
    system.setBusVolume("Master", 1.0f);
    system.setBusMute("Efectos", true);
    const double muted = rms(10);
    system.setBusMute("Efectos", false);
    const double back = rms(10);
    std::printf("  RMS: por defecto %.4f, Efectos 0.5 %.4f, Master 0.25 %.4f, callado %.6f, de vuelta %.4f\n", base, half, master,
                muted, back);
    check(base > 0.01 && std::abs(same - base) < base * 0.02, "con los valores por defecto suena como antes (y otro bus no le toca)");
    check(std::abs(half / base - 0.5) < 0.05, "Efectos a 0.5: la mitad (una fuente sin bus va por Efectos)");
    check(std::abs(master / base - 0.25) < 0.05, "Master multiplica a todos sus hijos");
    check(muted < base * 0.01 && system.isPlaying(radio), "un bus callado no se oye (la fuente sigue sonando para el juego)");
    check(std::abs(back - base) < base * 0.05, "al quitar el silencio vuelve igual");

    // Bus del juego: se crea al usarlo y cuelga de Master; se puede mover bajo otro.
    source.bus = "Radios";
    rms(5);
    check(system.hasBus("Radios") && system.busGain("Radios") == 1.0f, "un bus nuevo en AudioSource::bus se crea solo");
    check(system.setBusParent("Radios", "Musica") && !system.setBusParent("Master", "Musica") &&
              !system.setBusParent("Musica", "Radios"),
          "cambiar el padre (sin ciclos ni mover Master)");
    system.setBusVolume("Musica", 0.5f);
    const double child = rms(10);
    check(std::abs(child / base - 0.5) < 0.05 && std::abs(system.busGain("Radios") - 0.5f) < 1e-4f,
          "el volumen del padre llega a sus hijos");
    check(system.addBus("Pasos", "Efectos") && !system.addBus("Pasos") && !system.addBus("Otro", "NoExiste"),
          "addBus (sin repetir ni padres que no existen)");

    // Ducking: la voz baja la musica mientras suena (ataque y liberacion).
    system.setBusVolume("Musica", 1.0f);
    const int duck = system.addDucking("Voces", "Musica", -12.0f, 0.05f, 0.3f);
    check(duck > 0 && system.addDucking("Voces", "NoExiste") == -1, "addDucking devuelve su id (-1 con un bus que no existe)");
    check(system.addDucking("Voces", "Master") == -1 && system.addDucking("Master", "Musica") == -1,
          "addDucking rechaza un bus y su padre (se bajaria a si mismo)");
    rms(10);
    const double music_alone = rms(5);
    ecs::Entity speaker = world.create("Voz");
    audio::AudioSource& voice = speaker.add<audio::AudioSource>();
    voice.clip = "Audio/voz.wav";
    voice.loop = true;
    voice.min_distance = 10.0f;
    voice.bus = "Voces";
    system.play(speaker);
    rms(20);
    const float ducked_gain = system.busGain("Musica");
    voice.mute = true;
    rms(40);
    const float released_gain = system.busGain("Musica");
    std::printf("  ducking: Musica %.3f con voz, %.3f tras callarla (antes %.4f RMS)\n", ducked_gain, released_gain, music_alone);
    check(std::abs(ducked_gain - audio::dbToLinear(-12.0f)) < 0.02f, "con la voz sonando la musica baja 12 dB");
    check(released_gain > 0.99f, "al callar la voz vuelve (liberacion)");
    system.removeDucking(duck);

    // Instantaneas: transicion en dB, a mitad entre las dos.
    system.saveSnapshot("Normal");
    system.setSnapshot("Pausa", {{"Musica", 0.1f}, {"Efectos", 0.0f}});
    check(system.snapshots().size() == 2, "dos instantaneas");
    check(system.transitionToSnapshot("Pausa", 1.0f) && !system.transitionToSnapshot("NoExiste", 1.0f),
          "transitionToSnapshot (false si no existe)");
    system.updateBuses(0.5f);
    const float mid = system.busVolume("Musica");
    system.updateBuses(0.6f);
    check(std::abs(mid - audio::dbToLinear(-10.0f)) < 0.01f && std::abs(system.busVolume("Musica") - 0.1f) < 1e-4f &&
              system.busVolume("Efectos") == 0.0f,
          "a mitad -10 dB (fundido en dB) y al final los de la instantanea");
    system.transitionToSnapshot("Normal", 0.0f);
    check(system.busVolume("Musica") == 1.0f && system.busVolume("Efectos") == 1.0f, "volver a la normal al momento");

    // El clima va por Ambiente.
    system.stop();
    system.resetBuses();
    check(!system.hasBus("Radios") && system.buses().size() == 6 && system.snapshots().empty(),
          "resetBuses lo deja como al empezar");
    source.mute = true;
    voice.mute = true;
    environment::Environment& env = world.create("Clima").add<environment::Environment>();
    env.runtime.initialized = true;
    env.runtime.current.rain = 1.0f;
    env.runtime.wind_speed = 14.0f;
    system.start(world);
    const double weather = rms(60);
    system.setBusVolume("Ambiente", 0.0f);
    const double weather_off = rms(150);  // el ambiente se funde en ~0,35 s
    system.setBusVolume("Ambiente", 1.0f);
    std::printf("  RMS: clima %.4f, Ambiente a 0 %.6f\n", weather, weather_off);
    check(weather > 0.005 && weather_off < weather * 0.05, "la lluvia y el viento van por el bus Ambiente");
    system.stop();

    // Revision: un sonido suelto puede ir por otro bus (los dialogos van por Voces).
    world.findByName("Clima").remove<environment::Environment>();
    system.resetBuses();
    system.start(world);
    system.setBusMute("Efectos", true);
    system.setBusMute("Ambiente", true);
    system.playOneShot("Audio/voz.wav", Vec3{}, 1.0f, false, "Voces");
    const double shot = rms(0);
    system.setBusMute("Voces", true);
    const double shot_muted = rms(5);
    std::printf("  sonido suelto por Voces: %.4f, Voces callado %.6f\n", shot, shot_muted);
    check(shot > 0.01 && shot_muted < shot * 0.05, "playOneShot con bus: suena con Efectos callado y calla con su bus");
    system.stop();
    system.resetBuses();

    // Se guarda con la escena; sin el campo (escenas viejas) queda vacio = Efectos.
    source.bus = "Musica";
    ecs::World copy;
    ecs::deserializeWorld(copy, ecs::serializeWorld(world));
    check(copy.findByName("Radio").get<audio::AudioSource>().bus == "Musica", "el bus se guarda con la escena");
    nlohmann::json old = nlohmann::json::parse(ecs::serializeWorld(world));
    bool erased = false;
    std::function<void(nlohmann::json&)> strip = [&](nlohmann::json& j) {
        if (j.is_object()) {
            if (j.contains("bus") && j.contains("clip")) {
                j.erase("bus");
                erased = true;
            }
            for (auto& [k, v] : j.items()) strip(v);
        } else if (j.is_array()) {
            for (auto& v : j) strip(v);
        }
    };
    strip(old);
    ecs::World legacy;
    ecs::deserializeWorld(legacy, old.dump());
    check(erased && legacy.findByName("Radio").valid() && legacy.findByName("Radio").get<audio::AudioSource>().bus.empty(),
          "una escena sin el campo bus se abre (Efectos)");
}

// audiofis 2: los buses como nodos del grafo (medidores, efectos, envios,
// solo), el mezclador del proyecto (AudioMixer.json), setBusParent contra el
// ducking y el bus de los sonidos sueltos en el oyente y las repeticiones.
void testAudioMixer2() {
    std::printf("Audio: mezclador 2 (medidores, efectos, envios, solo, AudioMixer.json)\n");
    writeWav(kRoot / "Audio" / "agudo.wav", 4000.0);
    writeWav(kRoot / "Audio" / "voz.wav", 1000.0);
    ecs::World world;
    world.create("Camara").add<audio::AudioListener>();
    ecs::Entity radio = world.create("Radio");
    audio::AudioSource& source = radio.add<audio::AudioSource>();
    source.clip = "Audio/agudo.wav";
    source.loop = true;
    source.min_distance = 10.0f;
    audio::AudioSystem system{audio::AudioSystem::Offline{}};
    system.setAssetsRoot(kRoot);
    std::vector<float> block(800 * 2);
    float last_peak = 0.0f;
    const auto rms = [&](int warmup) {
        for (int i = 0; i < warmup; ++i) {
            system.update(world, 1.0f / 60.0f, Vec3{}, Vec3{0, 0, -1});
            system.renderOffline(block.data(), 800);
        }
        double sum = 0.0;
        last_peak = 0.0f;
        for (int i = 0; i < 6; ++i) {
            system.update(world, 1.0f / 60.0f, Vec3{}, Vec3{0, 0, -1});
            system.renderOffline(block.data(), 800);
            for (const float v : block) {
                sum += static_cast<double>(v) * v;
                last_peak = std::max(last_peak, std::abs(v));
            }
        }
        system.updateBuses(1.0f / 60.0f);  // medidores de lo ultimo
        return std::sqrt(sum / (6.0 * block.size()));
    };
    system.start(world);
    const double base = rms(30);
    // Medidores: lo que sale de cada bus.
    const audio::AudioBusMeter fx_meter = system.busMeter("Efectos");
    const audio::AudioBusMeter master_meter = system.busMeter("Master");
    std::printf("  RMS %.4f; medidor Efectos rms %.4f pico %.4f, Master rms %.4f, Musica %.6f\n", base, fx_meter.rms, fx_meter.peak,
                master_meter.rms, system.busMeter("Musica").rms);
    check(base > 0.01 && std::abs(fx_meter.rms / base - 1.0) < 0.15 && fx_meter.peak >= fx_meter.rms &&
              fx_meter.peak_hold >= fx_meter.peak,
          "el medidor de Efectos da el RMS y el pico de lo que suena por el");
    check(std::abs(master_meter.rms / base - 1.0) < 0.15 && system.busMeter("Musica").rms == 0.0f &&
              system.busMeter("NoExiste").peak == 0.0f,
          "Master mide todo; un bus sin sonido, 0");

    // Efectos por bus.
    audio::AudioBusEffects fx;
    fx.low_pass = true;
    fx.low_pass_cutoff = 300.0f;
    check(system.setBusEffects("Efectos", fx) && !system.setBusEffects("NoExiste", fx), "setBusEffects (false si no existe)");
    const double low = rms(10);
    fx = {};
    fx.high_pass = true;
    fx.high_pass_cutoff = 10000.0f;
    system.setBusEffects("Efectos", fx);
    const double high = rms(10);
    fx = {};
    fx.compressor = true;
    fx.compressor_threshold = -30.0f;
    fx.compressor_ratio = 10.0f;
    fx.compressor_attack = 0.001f;
    system.setBusEffects("Efectos", fx);
    const double compressed = rms(20);
    system.setBusEffects("Efectos", {});
    audio::AudioBusEffects lim;
    lim.limiter = true;
    lim.limiter_ceiling = -20.0f;
    system.setBusEffects("Master", lim);
    rms(10);
    const float limited_peak = last_peak;
    system.setBusEffects("Master", {});
    const double clean = rms(10);
    std::printf("  paso bajo %.4f, paso alto %.4f, compresor %.4f, pico con limitador %.4f, sin efectos %.4f\n", low, high,
                compressed, limited_peak, clean);
    check(low < base * 0.1, "paso bajo del bus a 300 Hz: un tono de 4 kHz casi no pasa");
    check(high < base * 0.35, "paso alto del bus a 10 kHz: lo baja");
    check(compressed < base * 0.4 && compressed > base * 0.02, "compresor (-30 dB, 10:1): baja lo fuerte");
    check(limited_peak <= audio::dbToLinear(-20.0f) * 1.01f && limited_peak > 0.05f, "limitador en Master: nada pasa del techo");
    check(std::abs(clean / base - 1.0) < 0.05, "sin efectos vuelve igual");

    // Reverberacion insertada: con todo mojado suena, y la cola sigue al callar la fuente.
    fx = {};
    fx.reverb = true;
    fx.reverb_room = 0.9f;
    fx.reverb_wet = 1.0f;
    fx.reverb_dry = 0.0f;
    system.setBusEffects("Efectos", fx);
    const double wet = rms(20);
    source.mute = true;
    rms(0);
    const double tail = rms(0);
    std::printf("  reverberacion del bus: %.4f, cola %.5f\n", wet, tail);
    check(wet > 0.002 && tail > 1e-4, "reverberacion en el bus (y su cola al callar)");
    system.setBusEffects("Efectos", {});
    source.mute = false;

    // Envios: Efectos -> Eco. Despues del fader no llega con Efectos a 0; antes si.
    check(system.addBus("Eco"), "bus Eco");
    check(system.addBusSend("Efectos", "Eco", 1.0f, false) && system.busSends("Efectos").size() == 1, "addBusSend");
    system.setBusVolume("Efectos", 0.0f);
    const double post = rms(10);
    check(system.addBusSend("Efectos", "Eco", 1.0f, true) && system.busSends("Efectos").size() == 1 &&
              system.busSends("Efectos")[0].pre_fader,
          "el mismo destino cambia el envio (antes del fader)");
    const double pre = rms(10);
    std::printf("  envio con Efectos a 0: despues del fader %.6f, antes %.4f (Eco mide %.4f)\n", post, pre, system.busMeter("Eco").rms);
    check(post < base * 0.01 && std::abs(pre / base - 1.0) < 0.1 && system.busMeter("Eco").rms > 0.01f,
          "envio despues del fader calla con el bus; antes del fader llega a Eco");
    check(!system.addBusSend("Eco", "Efectos") && !system.addBusSend("Efectos", "Efectos") && !system.setBusParent("Eco", "Efectos"),
          "sin ciclos (envio de vuelta, a si mismo o un padre que llega por un envio)");
    system.addBus("A");
    system.addBus("B");
    system.addBus("C");
    system.addBus("D");
    check(system.addBusSend("Efectos", "A") && system.addBusSend("Efectos", "B") && system.addBusSend("Efectos", "C") &&
              !system.addBusSend("Efectos", "D"),
          "hasta 4 envios por bus");
    check(system.removeBusSend("Efectos", "Eco") && !system.removeBusSend("Efectos", "Eco"), "removeBusSend");
    system.removeBusSend("Efectos", "A");
    system.removeBusSend("Efectos", "B");
    system.removeBusSend("Efectos", "C");
    system.setBusVolume("Efectos", 1.0f);

    // Solo.
    system.setBusSolo("Musica", true);
    const double solo_other = rms(10);
    system.setBusSolo("Musica", false);
    system.setBusSolo("Efectos", true);
    const double solo_mine = rms(10);
    system.setBusSolo("Efectos", false);
    check(system.busSoloed("Musica") == false && solo_other < base * 0.01 && std::abs(solo_mine / base - 1.0) < 0.05,
          "solo: con Musica en solo no suena Efectos; con Efectos en solo, si");

    // Revision 1: setBusParent rechaza dejar un ducking entre un bus y su padre.
    const int duck = system.addDucking("Voces", "Musica");
    check(duck > 0 && !system.setBusParent("Voces", "Musica") && !system.setBusParent("Musica", "Voces"),
          "setBusParent no deja un ducking padre/hijo (como addDucking)");
    system.removeDucking(duck);
    check(system.setBusParent("Voces", "Musica"), "sin el ducking si se puede");

    // Revision 3: un NaN (de un script) en los efectos, un ducking o una
    // instantanea no calla la mezcla (std::clamp y std::max dejan pasar un NaN).
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const audio::AudioBusEffects def;
    audio::AudioBusEffects broken;
    broken.high_pass = broken.low_pass = broken.compressor = broken.reverb = broken.limiter = true;
    for (float* v : {&broken.high_pass_cutoff, &broken.low_pass_cutoff, &broken.compressor_threshold, &broken.compressor_ratio,
                     &broken.compressor_attack, &broken.compressor_release, &broken.compressor_makeup, &broken.reverb_room,
                     &broken.reverb_damping, &broken.reverb_wet, &broken.reverb_dry, &broken.limiter_ceiling,
                     &broken.limiter_release}) {
        *v = nan;
    }
    system.setBusEffects("Efectos", broken);
    const audio::AudioBusEffects kept = system.busEffects("Efectos");
    const double with_nan = rms(10);
    system.setBusEffects("Efectos", {});
    const double after_nan = rms(10);
    const int nan_duck = system.addDucking("Efectos", "Musica", nan, nan, nan, nan);
    const int nan_duck_music = system.addDucking("Voces", "Efectos", nan, nan, nan, nan);
    const double ducked_nan = rms(10);
    audio::AudioDuckingInfo duck_kept;
    for (const audio::AudioDuckingInfo& k : system.duckings()) {
        if (k.id == nan_duck_music) duck_kept = k;
    }
    system.removeDucking(nan_duck);
    system.removeDucking(nan_duck_music);
    system.setSnapshot("Rota", {{"Efectos", nan}, {"Musica", 0.5f}});
    const bool snap_ok = system.transitionToSnapshot("Rota", nan);
    const float music_now = system.busVolume("Musica");
    const double snap_rms = rms(10);
    std::printf("  con NaN: efectos %.4f (sin ellos %.4f), ducking %.4f, instantanea %.4f (Musica %.2f)\n", with_nan, after_nan,
                ducked_nan, snap_rms, music_now);
    check(std::isfinite(with_nan) && with_nan > base * 0.05 && std::abs(after_nan / base - 1.0) < 0.05 &&
              kept.high_pass_cutoff == def.high_pass_cutoff && kept.low_pass_cutoff == def.low_pass_cutoff &&
              kept.compressor_threshold == def.compressor_threshold && kept.compressor_ratio == def.compressor_ratio &&
              kept.compressor_attack == def.compressor_attack && kept.compressor_release == def.compressor_release &&
              kept.compressor_makeup == def.compressor_makeup && kept.reverb_room == def.reverb_room &&
              kept.reverb_damping == def.reverb_damping && kept.reverb_wet == def.reverb_wet && kept.reverb_dry == def.reverb_dry &&
              kept.limiter_ceiling == def.limiter_ceiling && kept.limiter_release == def.limiter_release,
          "setBusEffects con NaN: los valores por defecto y la mezcla sigue sonando");
    check(nan_duck > 0 && nan_duck_music > 0 && std::isfinite(ducked_nan) && std::abs(ducked_nan / base - 1.0) < 0.05 &&
              duck_kept.id == nan_duck_music && duck_kept.amount_db == -12.0f && std::isfinite(duck_kept.attack) &&
              std::isfinite(duck_kept.release) && std::isfinite(duck_kept.threshold),
          "addDucking con NaN: valores por defecto (sin bajar el bus de destino a NaN)");
    check(snap_ok && std::abs(music_now - 0.5f) < 1e-5f && system.busVolume("Efectos") == 1.0f &&
              std::abs(snap_rms / base - 1.0) < 0.05,
          "instantanea con NaN: ese bus no se toca y un tiempo NaN la aplica ya");
    system.setBusVolume("Musica", 1.0f);

    // Revision 3: al reaplicar el mezclador los nodos se reutilizan por indice;
    // el que pasa a otro bus empieza limpio (sin la cola del que estaba antes).
    audio::AudioMixerSettings hall;
    audio::AudioMixerSettings::Bus room;
    room.name = "Sala";
    room.effects.reverb = true;
    room.effects.reverb_room = 0.95f;
    room.effects.reverb_wet = 1.0f;
    room.effects.reverb_dry = 0.0f;
    audio::AudioMixerSettings::Bus effects_send;
    effects_send.name = "Efectos";
    effects_send.sends.push_back(audio::AudioBusSend{"Sala", 1.0f, false});
    hall.buses = {room, effects_send};
    system.applyMixerSettings(hall);
    rms(20);
    const float room_wet = system.busMeter("Sala").rms;
    audio::AudioMixerSettings corridor = hall;
    corridor.buses[0].name = "Pasillo";
    corridor.buses[1].sends.clear();
    system.applyMixerSettings(corridor);
    rms(0);
    const float stale = system.busMeter("Pasillo").rms;
    std::printf("  Sala (reverberacion) %.5f; Pasillo en el mismo nodo, sin nada que le llegue: %.7f\n", room_wet, stale);
    check(room_wet > 1e-4f && system.hasBus("Pasillo") && !system.hasBus("Sala") && stale < 1e-6f,
          "un nodo reutilizado por otro bus empieza sin la cola de reverberacion del anterior");
    system.applyMixerSettings({});
    system.stop();

    // Mezclador del proyecto: se aplica, resetBuses vuelve a el y se guarda/lee igual.
    audio::AudioMixerSettings settings;
    audio::AudioMixerSettings::Bus effects_bus;
    effects_bus.name = "Efectos";
    effects_bus.volume = 0.5f;
    effects_bus.effects.low_pass = true;
    effects_bus.effects.low_pass_cutoff = 1000.0f;
    audio::AudioMixerSettings::Bus steps;
    steps.name = "Pasos";
    steps.parent = "Efectos";
    steps.volume = 0.25f;
    steps.sends.push_back(audio::AudioBusSend{"Voces", 0.3f, false});
    settings.buses = {steps, effects_bus};  // el hijo antes que su padre
    audio::AudioDuckingInfo ducking;
    ducking.trigger = "Voces";
    ducking.target = "Musica";
    ducking.amount_db = -6.0f;
    settings.ducking.push_back(ducking);
    settings.snapshots.push_back(audio::AudioMixerSettings::Snapshot{"Pausa", {{"Musica", 0.2f}}});
    settings.start_snapshot = "Pausa";
    system.applyMixerSettings(settings);
    bool parent_ok = false;
    for (const audio::AudioBusInfo& b : system.buses()) parent_ok = parent_ok || (b.name == "Pasos" && b.parent == "Efectos");
    check(system.busVolume("Efectos") == 0.5f && system.busEffects("Efectos").low_pass && parent_ok &&
              system.busVolume("Pasos") == 0.25f && system.busSends("Pasos").size() == 1 && system.duckings().size() == 1 &&
              std::abs(system.busVolume("Musica") - 0.2f) < 1e-5f,
          "applyMixerSettings: buses, padres (hijo antes que padre), efectos, envios, ducking e instantanea de inicio");
    system.setBusVolume("Efectos", 1.0f);
    system.addBus("DelJuego");
    system.resetBuses();
    check(system.busVolume("Efectos") == 0.5f && system.hasBus("Pasos") && !system.hasBus("DelJuego"),
          "resetBuses vuelve al mezclador del proyecto");
    const std::filesystem::path file = kRoot / "ProjectSettings" / "AudioMixer.json";
    check(audio::saveAudioMixerSettings(file, system.mixerSettings()), "saveAudioMixerSettings");
    audio::AudioMixerSettings loaded;
    check(audio::loadAudioMixerSettings(file, loaded) && loaded.start_snapshot == "Pausa" && loaded.ducking.size() == 1 &&
              loaded.snapshots.size() == 1 && loaded.snapshots[0].volumes.size() == 1,
          "loadAudioMixerSettings: ducking, instantaneas y la de inicio");
    bool steps_ok = false;
    for (const auto& b : loaded.buses) {
        if (b.name == "Pasos") steps_ok = b.parent == "Efectos" && b.volume == 0.25f && b.sends.size() == 1 && b.sends[0].target == "Voces";
    }
    check(steps_ok, "ida y vuelta de un bus con padre y envio");
    {
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out << R"({"buses": [{"name": "Music", "volume": 0.3}, {"name": "Raro", "parent": "NoExiste"}], "otra_cosa": 1})";
    }
    audio::AudioMixerSettings minimal;
    check(audio::loadAudioMixerSettings(file, minimal) && minimal.buses.size() == 2 && !minimal.buses[0].effects.any(),
          "un archivo escrito a mano (lo que falta, por defecto)");
    system.applyMixerSettings(minimal);
    check(std::abs(system.busVolume("Musica") - 0.3f) < 1e-5f && system.hasBus("Raro") && system.buses().size() == 7,
          "nombres en ingles y un padre que no existe (se queda bajo Master)");
    check(!audio::loadAudioMixerSettings(kRoot / "NoExiste.json", minimal), "sin archivo: false");
    system.applyMixerSettings({});
    check(system.buses().size() == 6 && system.busVolume("Musica") == 1.0f, "un mezclador vacio = los de serie");
    check(audio::AudioSystem::sameBusName("music", "Musica") && audio::AudioSystem::sameBusName("SFX", "efectos") &&
              !audio::AudioSystem::sameBusName("Musica", "Voces"),
          "sameBusName (alias en ingles)");

    // Revision 2: el bus de los sonidos sueltos llega al oyente y a las repeticiones.
    std::string heard_bus = "?";
    int old_calls = 0;
    audio::setOneShotBusListener([&](const std::string&, const Vec3&, float, bool, const std::string& bus) { heard_bus = bus; });
    system.playOneShot("Audio/voz.wav", Vec3{}, 1.0f, false, "Voces");
    check(heard_bus == "Voces", "setOneShotBusListener recibe el bus");
    audio::setOneShotListener([&](const std::string&, const Vec3&, float, bool) { ++old_calls; });
    system.playOneShot("Audio/voz.wav", Vec3{}, 1.0f, false, "Voces");
    check(old_calls == 1, "setOneShotListener (sin bus) sigue funcionando");
    audio::setOneShotListener({});
    replay::ReplaySystem recorder;
    ecs::World stage;
    stage.create("Algo");
    check(recorder.startRecording(stage), "grabar una repeticion");
    recorder.update(stage, 1.0f / 30.0f);
    recorder.notifyOneShot("Audio/voz.wav", Vec3{}, 1.0f, false, "Voces");
    recorder.notifyOneShot("Audio/agudo.wav", Vec3{1, 2, 3}, 0.5f, true);
    recorder.update(stage, 1.0f / 30.0f);
    recorder.stopRecording();
    const std::filesystem::path replay_file = kRoot / "mezclador.crreplay";
    std::string error;
    check(recorder.save(replay_file, &error), "guardar la repeticion");
    replay::ReplaySystem reader;
    check(reader.load(replay_file, &error), "leerla");
    int with_bus = 0, without = 0;
    for (const replay::ReplayEvent& e : reader.events()) {
        if (e.kind != replay::ReplayEvent::Kind::OneShot) continue;
        if (e.bus == "Voces" && e.name == "Audio/voz.wav") ++with_bus;
        if (e.bus.empty() && e.name == "Audio/agudo.wav") ++without;
    }
    check(with_bus == 1 && without == 1, "la repeticion guarda el bus de cada sonido suelto (y sin bus, Efectos)");
}

}  // namespace

// Graphics: las opciones van al host; Graphics.post al volumen global.
class FakeGraphics final : public scripting::GraphicsHost {
public:
    std::vector<scripting::GraphicsOption> opts = {
        {"vsync", false, true, "", {}},
        {"texture_quality", std::string("auto"), true, "", {"auto", "low", "high"}},
        {"target_fps", 60.0, true, "", {}},
        {"gpu", std::string("Test GPU"), false, "", {}},
    };
    std::string level = "Personalizada";
    int saves = 0;
    std::vector<scripting::GraphicsOption> options() const override { return opts; }
    bool set(const std::string& key, const scripting::GraphicsValue& v, std::string& error) override {
        for (auto& o : opts) {
            if (o.key != key) continue;
            if (!o.writable) {
                error = "solo lectura";
                return false;
            }
            if (v.index() != o.value.index()) {
                error = "tipo";
                return false;
            }
            o.value = v;
            return true;
        }
        error = "no existe";
        return false;
    }
    std::vector<std::string> qualityLevels() const override { return {"Baja", "Media", "Alta", "Ultra"}; }
    bool setQuality(const std::string& l, std::string&) override {
        level = l;
        return true;
    }
    std::string quality() const override { return level; }
    std::vector<std::pair<int, int>> resolutions() const override { return {{1920, 1080}, {1280, 720}}; }
    bool save(std::string&) override {
        ++saves;
        return true;
    }
};

int main() {
    testScripts();
    testAudio();
    testAudioOcclusion();
    testAudioRendered();
    testAudioStop();
    testAudioBuses();
    testAudioMixer2();
    std::filesystem::remove_all(kRoot);
    std::printf("\n%d comprobaciones, %d fallos\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
