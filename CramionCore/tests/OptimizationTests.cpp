// Pruebas de las optimizaciones del roadmap (consola):
//   - Insights: zonas anidadas, estadisticas, percentiles, contadores,
//     capturas .crtrace (JSON valido) y captura automatica de tirones; en el
//     juego, sin los frames de carga, tirones relativos y la captura escrita
//     en otro hilo.
//   - Presupuesto de particulas: emision escalada al pasarse, emisores lejanos
//     sin emitir.
//   - Perfilador de los scripts: zona por fase, contador y aviso al pasarse
//     de scripts.BudgetMs.
//   - JobSystem con excepciones: se registran con el nombre de la tarea, el
//     grupo termina igual, wait y parallelFor las vuelven a lanzar y los
//     hilos siguen vivos.
// Devuelve 0 si todo va.

#include "CramionCore/cvar/CVar.h"
#include "CramionCore/ecs/World.h"
#include "CramionCore/jobs/JobSystem.h"
#include "CramionCore/physics/Particles.h"
#include "CramionCore/physics/PhysicsComponents.h"
#include "CramionCore/physics/PhysicsSystem.h"
#include "CramionCore/profiling/Profiler.h"
#include "CramionCore/scripting/Scripting.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace cramion;

namespace {

int failures = 0;
int checks = 0;

void check(bool condition, const char* what) {
    ++checks;
    std::printf("  %s %s\n", condition ? "OK   " : "FALLO", what);
    if (!condition) ++failures;
}

// Lo peor que el sistema ha parado el hilo dentro de un busy() (lo que se paso del
// tiempo pedido) desde que se puso a 0. Sin carga son microsegundos; con el PC
// cargado (otras compilaciones, la CI) llega a decenas de ms.
double g_busy_late_ms = 0.0;

void busy(double ms) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::microseconds(static_cast<long long>(ms * 1000.0));
    auto now = std::chrono::steady_clock::now();
    while (now < end) {
        now = std::chrono::steady_clock::now();
    }
    g_busy_late_ms = std::max(g_busy_late_ms, std::chrono::duration<double, std::milli>(now - end).count());
}

// Los frames de estas pruebas se hacen con busy(): si el sistema para el hilo (PC
// cargado con otras compilaciones, la CI), un frame dura mucho mas de lo pedido sin
// que el codigo tenga nada que ver y sale un tiron o un p95 que no tocaba. Esos
// escenarios se repiten y cuentan las comprobaciones del ultimo intento:
// - en una ejecucion normal el primero ya pasa (las comprobaciones son las de siempre);
// - un intento con fallos sin que el sistema parara el hilo (ningun busy() se paso
//   2 ms) es un fallo de verdad: con 3 asi, la prueba falla;
// - si el sistema paro el hilo en todos los intentos (12), lo que falla no se puede
//   comprobar con el PC asi: se avisa y no cuenta (sin carga se comprueba siempre).
// Lo que no depende del tiempo de los frames (el arbol de zonas, las llamadas, los
// contadores) va con timing = false: si falla es un fallo de verdad aunque el sistema
// parara el hilo, y nunca sale "sin comprobar".
struct Attempt {
    struct Result {
        bool ok;
        std::string what;
        bool timing;
    };
    std::vector<Result> results;
    void check(bool condition, const char* what, bool timing = true) { results.push_back(Result{condition, what, timing}); }
    bool ok() const {
        for (const auto& r : results) {
            if (!r.ok) return false;
        }
        return true;
    }
    // Falla algo que no depende del tiempo.
    bool failsUntimed() const {
        for (const auto& r : results) {
            if (!r.ok && !r.timing) return true;
        }
        return false;
    }
};

template <class F>
void retried(F&& scenario) {
    constexpr int kTries = 12;
    constexpr int kCleanFailures = 3;
    constexpr double kStallMs = 2.0;
    Attempt last;
    int clean_failures = 0;
    double worst_stall_ms = 0.0;
    for (int i = 1; i <= kTries; ++i) {
        last = Attempt{};
        g_busy_late_ms = 0.0;
        scenario(last);
        if (last.ok()) break;
        const bool stalled = g_busy_late_ms >= kStallMs && !last.failsUntimed();
        worst_stall_ms = std::max(worst_stall_ms, g_busy_late_ms);
        if (!stalled) ++clean_failures;
        if (clean_failures == kCleanFailures || i == kTries) break;
        std::printf("  (intento %d con fallos: se repite; el sistema paro el hilo %.1f ms)\n", i, g_busy_late_ms);
    }
    const bool unknown = !last.ok() && clean_failures == 0;
    if (unknown) {
        std::printf("  (AVISO: el sistema paro el hilo en los %d intentos, hasta %.0f ms: con el PC tan cargado lo que "
                    "falla no se puede comprobar)\n",
                    kTries, worst_stall_ms);
    }
    for (const auto& r : last.results) {
        if (unknown && !r.ok && r.timing) {
            std::printf("  ----  %s (sin comprobar)\n", r.what.c_str());
        } else {
            check(r.ok, r.what.c_str());
        }
    }
}

const prof::ZoneStats* find(const std::vector<prof::ZoneStats>& z, const std::string& path) {
    for (const auto& s : z) {
        if (s.path == path) return &s;
    }
    return nullptr;
}

// Las estadisticas de 50 frames: zonas, tiempo propio, percentiles y contadores.
void profilerStats(Attempt& t) {
    prof::reset();
    prof::setEnabled(true);
    cvar::Registry::instance().set("prof.HitchMs", "0");  // sin capturas en esta parte
    for (int f = 0; f < 50; ++f) {
        prof::beginFrame();
        {
            CR_PROFILE_SCOPE("Fisica");
            busy(0.4);
            {
                CR_PROFILE_SCOPE("Jolt");
                busy(0.6);
            }
        }
        for (int k = 0; k < 3; ++k) {
            CR_PROFILE_SCOPE("Script");
            busy(0.1);
        }
        CR_PROFILE_COUNTER("Cosas", f);
        prof::endFrame();
    }
    const std::vector<prof::ZoneStats> z = prof::stats(50);
    const prof::ZoneStats* fis = find(z, "Fisica");
    const prof::ZoneStats* jolt = find(z, "Fisica/Jolt");
    const prof::ZoneStats* script = find(z, "Script");
    t.check(fis && jolt && script, "arbol de zonas: Fisica, Fisica/Jolt y Script", false);
    if (fis && jolt && script) {
        std::printf("  (Fisica %.2f ms, propio %.2f; Jolt %.2f; Script %.2f ms en %.1f llamadas)\n", fis->avg_ms,
                    fis->self_ms, jolt->avg_ms, script->avg_ms, script->calls);
        t.check(fis->avg_ms > jolt->avg_ms && fis->avg_ms >= 0.95, "lo de dentro cuenta en el padre (inclusivo)");
        t.check(fis->self_ms > 0.3 && fis->self_ms < fis->avg_ms - 0.4, "tiempo propio sin los hijos");
        t.check(jolt->depth == 1 && fis->depth == 0, "profundidad de cada zona", false);
        t.check(script->calls > 2.9 && script->calls < 3.1, "llamadas por frame", false);
        t.check(fis->p95_ms >= fis->avg_ms * 0.9 && fis->max_ms >= fis->p95_ms, "p95 y maximo");
    }
    const auto counters = prof::counters(50);
    t.check(!counters.empty() && counters.front().name == "Cosas" && counters.front().last == 49.0,
            "contadores por frame", false);
    const prof::FrameSummary s = prof::summary(50);
    t.check(s.p50_ms > 1.0 && s.p99_ms >= s.p95_ms && s.p95_ms >= s.p50_ms, "percentiles del frame");
}

// Tiron: un frame largo guarda solo una captura de los de antes. Un tiron tiene que pasar
// de prof.HitchRelative (3) veces la mediana de los frames de antes, asi que el escenario
// hace sus 40 frames normales de 1 ms: con los de profilerStats, si el sistema paraba el
// hilo en ellos (PC cargado), la mediana subia tanto que el frame de 15 ms ya no era un tiron.
void profilerHitch(Attempt& t) {
    prof::reset();
    prof::setEnabled(true);
    cvar::Registry::instance().set("prof.HitchMs", "0");  // los frames normales, sin capturas
    for (int f = 0; f < 40; ++f) {
        prof::beginFrame();
        {
            CR_PROFILE_SCOPE("Juego");
            busy(1.0);
        }
        prof::endFrame();
    }
    cvar::Registry::instance().set("prof.HitchMs", "8");
    cvar::Registry::instance().set("prof.HitchCooldown", "0");
    std::string aviso;
    prof::setLog([&](const std::string& line) { aviso = line; });
    prof::setCaptureFolder(std::filesystem::temp_directory_path() / "cramion_tirones");
    prof::beginFrame();
    {
        CR_PROFILE_SCOPE("Carga");
        busy(15.0);
    }
    prof::endFrame();
    prof::flushCaptures();  // se escribe en un hilo de disco
    const std::filesystem::path hitch = prof::lastHitchCapture();
    std::printf("  (%s)\n", aviso.c_str());
    t.check(!hitch.empty() && std::filesystem::exists(hitch), "un frame de >8 ms guarda una captura del tiron");
    t.check(aviso.find("Carga") != std::string::npos, "el aviso dice que zona se comio el frame");
    prof::setLog({});
    cvar::Registry::instance().set("prof.HitchMs", "50");
    cvar::Registry::instance().set("prof.HitchCooldown", "10");
}

void profiler() {
    std::printf("Insights (perfilador)\n");
    retried(profilerStats);

    // Captura: JSON de Chrome Trace con los frames y las zonas
    const std::filesystem::path file = std::filesystem::temp_directory_path() / "cramion_prueba.crtrace";
    std::string error;
    check(prof::saveTrace(file, 20, &error), "guarda la captura .crtrace");
    std::ifstream in(file);
    nlohmann::json j = nlohmann::json::parse(in, nullptr, false);
    int frames = 0, jolts = 0;
    if (j.is_object() && j.contains("traceEvents")) {
        for (const auto& e : j["traceEvents"]) {
            const std::string n = e.value("name", "");
            if (e.value("cat", "") == "frame") ++frames;
            if (n == "Jolt") ++jolts;
        }
    }
    check(frames == 20 && jolts == 20, "la captura tiene 20 frames con sus zonas (JSON valido)");

    retried(profilerHitch);

    // Apagado: no mide nada
    prof::reset();
    prof::setEnabled(false);
    prof::beginFrame();
    {
        CR_PROFILE_SCOPE("Nada");
    }
    prof::endFrame();
    check(prof::stats(10).empty() && prof::frameTimes().empty(), "con prof.Enabled = false no cuesta nada");
    prof::setEnabled(true);
}

// Insights en el juego exportado: la linea de rendimiento no cuenta la carga,
// en un PC lento no todo frame es un tiron y la captura de un tiron no para el
// frame (se escribe en un hilo de disco).
void profilerLoading(Attempt& t) {
    prof::reset();
    prof::setEnabled(true);
    prof::setCaptureFolder(std::filesystem::temp_directory_path() / "cramion_tirones");
    cvar::Registry::instance().set("prof.HitchMs", "8");
    cvar::Registry::instance().set("prof.HitchCooldown", "0");
    cvar::Registry::instance().set("prof.HitchRelative", "3");

    const auto play = [](int frames) {
        for (int f = 0; f < frames; ++f) {
            prof::beginFrame();
            {
                CR_PROFILE_SCOPE("Juego");
                busy(0.8);
                {
                    CR_PROFILE_SCOPE("Fisica");
                    busy(0.4);
                }
            }
            prof::endFrame();
        }
    };
    play(40);
    // Otra escena: frames de 12 ms marcados como carga (subir modelos: cientos
    // de ms en un juego de verdad). Pasan de prof.HitchMs y de 3 veces lo
    // normal, pero no son tirones del juego. El de "Escena lista"
    // (setLoading(false) a mitad del frame) tambien es de carga.
    prof::setLoading(true);
    for (int f = 0; f < 20; ++f) {
        prof::beginFrame();
        {
            CR_PROFILE_SCOPE("Subir modelos");
            busy(12.0);
        }
        prof::endFrame();
    }
    prof::beginFrame();
    busy(12.0);
    prof::setLoading(false);
    prof::endFrame();
    prof::flushCaptures();
    t.check(prof::lastHitchCapture().empty(), "los frames de carga no guardan capturas de tiron");
    play(60);
    const prof::FrameSummary s = prof::summary(300);
    std::printf("  (sin la carga: p50 %.2f, p95 %.2f, media %.2f ms)\n", s.p50_ms, s.p95_ms, s.avg_ms);
    t.check(s.p95_ms < 6.0 && s.avg_ms < 6.0, "el resumen deja fuera los frames de carga (y el de \"Escena lista\")");
    const std::vector<prof::ZoneCost> zones = prof::topZones(300, 5);
    for (const prof::ZoneCost& z : zones) std::printf("  (zona %s: %.2f ms propios)\n", z.name.c_str(), z.self_ms);
    bool loading_zone = false;
    for (const prof::ZoneCost& z : zones) loading_zone = loading_zone || z.name == "Subir modelos";
    t.check(zones.size() == 2 && zones[0].name == "Juego" && zones[1].name == "Fisica" && zones[0].self_ms > 0.6 &&
                zones[0].self_ms < 2.0 && !loading_zone,
            "zonas mas caras del hilo principal: tiempo propio, sin las de la carga");
}

// PC lento: todos los frames a 10 ms con prof.HitchMs = 8. No son tirones
// (ni capturas cada pocos segundos); uno de 40 ms (4 veces lo normal) si.
void profilerSlowPc(Attempt& t) {
    prof::reset();
    prof::setCaptureFolder(std::filesystem::temp_directory_path() / "cramion_tirones");
    for (int f = 0; f < 40; ++f) {
        prof::beginFrame();
        // Muchas zonas por frame: la captura pesa (como la de un mundo grande).
        for (int k = 0; k < 400; ++k) {
            CR_PROFILE_SCOPE("Paso");
        }
        busy(10.0);
        prof::endFrame();
    }
    prof::flushCaptures();
    const prof::FrameSummary slow = prof::summary(300);
    t.check(slow.hitches == 0 && prof::lastHitchCapture().empty(),
            "PC lento: frames siempre por encima de prof.HitchMs no son tirones");
    std::string aviso;
    prof::setLog([&](const std::string& line) { aviso = line; });
    jobs::ioWorkerCount();  // los hilos de disco ya en marcha (los crea la primera tarea)
    prof::beginFrame();
    {
        CR_PROFILE_SCOPE("Shader nuevo");
        busy(40.0);
    }
    const auto end_start = std::chrono::steady_clock::now();
    prof::endFrame();
    const double end_ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - end_start).count();
    const auto write_start = std::chrono::steady_clock::now();
    prof::flushCaptures();
    const double flush_ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - write_start).count();
    const std::filesystem::path hitch = prof::lastHitchCapture();
    std::printf("  (endFrame con el tiron: %.3f ms; la escritura termino %.1f ms despues; %s)\n", end_ms, flush_ms,
                aviso.c_str());
    if (jobs::ioWorkerCount() > 0) {
        t.check(end_ms < 1.0, "un tiron no bloquea endFrame mas de 1 ms (la captura se escribe en otro hilo)");
    } else {
        std::printf("  (sin hilos de disco: la captura se escribe en el hilo que llama)\n");
    }
    t.check(prof::summary(300).hitches == 1, "uno de 4 veces lo normal si es un tiron");
    std::ifstream in(hitch);
    const nlohmann::json j = nlohmann::json::parse(in, nullptr, false);
    int frames = 0;
    if (j.is_object() && j.contains("traceEvents")) {
        for (const auto& e : j["traceEvents"]) frames += e.value("cat", "") == "frame" ? 1 : 0;
    }
    t.check(!hitch.empty() && frames == 41 && aviso.find("Shader nuevo") != std::string::npos,
            "la captura se escribe entera (41 frames, JSON valido) y el aviso dice que zona fue");
    prof::setLog({});
    prof::setLoading(false);
}

// Las dos partes, cada una con sus reintentos.
void profilerInGame() {
    std::printf("Insights en el juego (carga, tirones relativos, capturas sin parar el frame)\n");
    retried(profilerLoading);
    retried(profilerSlowPc);
    cvar::Registry::instance().set("prof.HitchMs", "50");
    cvar::Registry::instance().set("prof.HitchCooldown", "10");
}

void particles() {
    std::printf("Presupuesto de particulas\n");
    ecs::World world;
    ecs::Entity near = world.create("Cerca");
    near.setWorldPosition(core::Vec3{0.0f, 0.0f, -5.0f});
    physics::ParticleSystem& a = near.add<physics::ParticleSystem>();
    a.rate = 5000.0f;
    a.max_particles = 100000;
    a.lifetime_min = a.lifetime_max = 5.0f;
    a.collision = false;
    ecs::Entity far = world.create("Lejos");
    far.setWorldPosition(core::Vec3{0.0f, 0.0f, -500.0f});
    physics::ParticleSystem& b = far.add<physics::ParticleSystem>();
    b = a;

    cvar::Registry::instance().set("fx.particles.Budget", "2000");
    cvar::Registry::instance().set("fx.particles.CullDistance", "120");
    physics::ParticleWorld pw;
    pw.setViewer(core::Vec3{0.0f, 0.0f, 0.0f}, core::Vec3{0.0f, 0.0f, -1.0f});
    for (int i = 0; i < 120; ++i) pw.update(world, 1.0f / 60.0f, nullptr);  // 2 s
    const std::size_t total = pw.particleCount();
    std::printf("  (%zu particulas; sin presupuesto serian ~10000; escala de emision %.2f)\n", total,
                static_cast<double>(pw.budgetStats().emission_scale));
    check(total <= 2000 && total > 1000, "con presupuesto de 2000 no pasa de 2000 (y sigue emitiendo)");
    check(pw.budgetStats().emission_scale < 1.0f, "la escala de emision baja al pasarse");
    check(pw.budgetStats().culled == 1, "el emisor a 500 m no emite (CullDistance 120)");
    cvar::Registry::instance().set("fx.particles.Budget", "30000");
}

void scriptsProfiler() {
    std::printf("Perfilador de los scripts y presupuesto\n");
    ecs::World world;
    world.create("Algo");
    scripting::ScriptSystem system;
    std::vector<std::string> log;
    system.setLog([&](int, const std::string& m) { log.push_back(m); });
    // Un presupuesto que cualquier frame supera (1 ns): el aviso tiene que
    // salir una sola vez aunque todos los frames se pasen.
    cvar::Registry::instance().set("scripts.BudgetMs", "0.000001");
    prof::reset();
    system.start(world);
    for (int f = 0; f < 8; ++f) {
        prof::beginFrame();
        system.update(world, 1.0f / 60.0f);
        prof::endFrame();
    }
    const std::vector<prof::ZoneStats> z = prof::stats(8);
    const prof::ZoneStats* zone = find(z, "Scripts");
    const prof::ZoneStats* input = find(z, "Scripts/Entrada");
    check(zone != nullptr && input != nullptr && input->depth == zone->depth + 1,
          "zona Scripts con una subzona por fase (Scripts/Entrada)");
    int warnings = 0;
    for (const std::string& m : log) warnings += m.find("Los scripts van lentos") != std::string::npos ? 1 : 0;
    check(warnings == 1, "aviso al pasarse de scripts.BudgetMs (una vez, no cada frame)");
    bool counter = false;
    for (const auto& c : prof::counters(8)) counter = counter || c.name == "Scripts (ms)";
    check(counter, "contador Scripts (ms) por frame");
    // Otro Play: puede volver a avisar.
    system.stop();
    system.start(world);
    system.update(world, 1.0f / 60.0f);
    warnings = 0;
    for (const std::string& m : log) warnings += m.find("Los scripts van lentos") != std::string::npos ? 1 : 0;
    check(warnings == 2, "en el siguiente Play vuelve a avisar");
    system.stop();
    cvar::Registry::instance().set("scripts.BudgetMs", "2");
}

void sueloDelIK() {
    std::printf("Suelo para los pies (IK)\n");
    ecs::World world;
    ecs::Entity suelo = world.create("Suelo");
    ecs::Entity yo = world.create("Yo");
    yo.add<physics::CharacterController>();
    ecs::Entity modelo = world.create("Modelo", yo);
    ecs::Entity otro = world.create("Rival");
    otro.add<physics::CharacterController>();
    ecs::Entity otroModelo = world.create("ModeloRival", otro);
    otroModelo.add<ecs::Ragdoll>();
    ecs::Entity caja = world.create("Caja");
    caja.add<physics::Rigidbody>();  // dinamico por defecto
    ecs::Entity plataforma = world.create("Plataforma");
    plataforma.add<physics::Rigidbody>().type = physics::BodyType::Kinematic;
    check(physics::isFootGround(suelo, modelo), "el suelo vale");
    check(physics::isFootGround(plataforma, modelo), "una plataforma cinematica vale");
    check(!physics::isFootGround(yo, modelo), "la propia capsula no");
    check(!physics::isFootGround(otro, modelo), "la capsula del rival no (los pies no lo pisan)");
    check(!physics::isFootGround(otroModelo, modelo), "un ragdoll no");
    check(!physics::isFootGround(caja, modelo), "un objeto dinamico no");
    // Un collider del mismo personaje en otra rama (el modelo en un hijo y un
    // collider de los pies en otro): tampoco.
    ecs::Entity cuerpo = world.create("Cuerpo");
    cuerpo.add<physics::Rigidbody>().type = physics::BodyType::Kinematic;
    ecs::Entity pies = world.create("Pies", cuerpo);
    ecs::Entity modeloCuerpo = world.create("ModeloCuerpo", cuerpo);
    check(!physics::isFootGround(pies, modeloCuerpo), "un collider del propio personaje en otra rama no");
    check(physics::isFootGround(plataforma, modeloCuerpo), "el escenario si");
}

// El rayo de los pies con la fisica de verdad: suelo, una pared alta y un
// escalon. Si el rayo empieza dentro de la pared o del escalon (el pie metido
// en ellos) no cuenta: antes daba un impacto a distancia 0 y el pie saltaba.
using core::Vec3;

void rayoDeLosPies() {
    std::printf("Rayo de los pies (IK)\n");
    ecs::World world;
    ecs::Entity suelo = world.create("Suelo");
    suelo.add<physics::PlaneCollider>();
    ecs::Entity pared = world.create("Pared");
    pared.setWorldPosition(Vec3{2.0f, 1.0f, 0.0f});
    pared.add<physics::BoxCollider>().size = Vec3{1.0f, 2.0f, 4.0f};
    ecs::Entity yo = world.create("Yo");
    yo.add<physics::Rigidbody>().type = physics::BodyType::Kinematic;
    ecs::Entity modelo = world.create("Modelo", yo);
    ecs::Entity pies = world.create("Collider de los pies", yo);
    pies.setWorldPosition(Vec3{-2.0f, 0.1f, 0.0f});
    pies.add<physics::BoxCollider>().size = Vec3{0.4f, 0.2f, 0.4f};
    physics::PhysicsSystem physics;
    physics.start(world);
    physics.update(world, 0.0f, false);
    Vec3 point{};
    Vec3 normal{};
    const Vec3 down{0.0f, -1.0f, 0.0f};
    const bool open = physics::footGroundRaycast(physics, Vec3{0.0f, 0.5f, 0.0f}, down, 1.0f, point, normal, modelo);
    check(open && std::abs(point.y) < 1e-3f && normal.y > 0.99f, "en el suelo libre toca el suelo");
    // Desde dentro de la pared (su techo esta a 2 m, el rayo sale a 0.5 m).
    const bool inside = physics::footGroundRaycast(physics, Vec3{2.0f, 0.5f, 0.0f}, down, 1.0f, point, normal, modelo);
    std::printf("    (desde dentro de la pared: %s, y = %.3f)\n", inside ? "toca" : "nada", inside ? point.y : 0.0f);
    check(!inside || std::abs(point.y) < 1e-3f, "desde dentro de una pared no la cuenta (ni salta a su techo)");
    // Encima de su propio collider de los pies: no lo pisa, pisa el suelo.
    const bool own = physics::footGroundRaycast(physics, Vec3{-2.0f, 0.5f, 0.0f}, down, 1.0f, point, normal, modelo);
    check(own && std::abs(point.y) < 1e-3f, "no pisa un collider del propio personaje");
    physics.stop();
}

std::mutex g_job_log_mutex;
std::vector<std::string> g_job_log;

void jobLog(const std::string& line, bool) {
    std::lock_guard<std::mutex> lock(g_job_log_mutex);
    g_job_log.push_back(line);
}

bool jobLogHas(const std::string& text) {
    std::lock_guard<std::mutex> lock(g_job_log_mutex);
    for (const std::string& l : g_job_log) {
        if (l.find(text) != std::string::npos) return true;
    }
    return false;
}

void jobExceptions() {
    std::printf("JobSystem con excepciones\n");
    jobs::setFailureReport(&jobLog);
    const std::uint64_t failed_before = jobs::stats().failed;

    // Una tarea sola: wait vuelve a lanzar la excepcion en quien espera.
    const jobs::JobHandle one =
        jobs::schedule([] { throw std::runtime_error("roto a proposito"); }, nullptr, jobs::Priority::Normal, "PruebaRota");
    std::string caught;
    try {
        jobs::wait(one);
    } catch (const std::runtime_error& e) {
        caught = e.what();
    }
    check(caught == "roto a proposito" && one->done() && one->failed(), "wait vuelve a lanzar la excepcion de la tarea");
    check(jobLogHas("PruebaRota") && jobLogHas("roto a proposito"), "el aviso lleva el nombre de la tarea y el motivo");

    // Un grupo con varias que lanzan: el contador llega a 0 (wait no se cuelga).
    jobs::JobHandle group = std::make_shared<jobs::JobCounter>();
    std::atomic<int> ran{0};
    for (int i = 0; i < 16; ++i) {
        jobs::schedule(
            [i, &ran] {
                ran.fetch_add(1);
                if (i % 5 == 0) throw std::logic_error("grupo");
            },
            group, jobs::Priority::Normal, "PruebaGrupo");
    }
    bool group_threw = false;
    try {
        jobs::wait(group);
    } catch (const std::logic_error&) {
        group_threw = true;
    }
    check(group_threw && group->done() && ran.load() == 16, "grupo con 4 fallos: terminan todas y wait lanza una vez");

    // parallelFor: falla un trozo de otro hilo o el propio (el 0); en los dos
    // casos sale la excepcion y ningun trozo sigue corriendo al salir.
    for (const std::size_t bad : {std::size_t{0}, std::size_t{7000}}) {
        std::atomic<int> running{0};
        std::atomic<std::size_t> done_items{0};
        bool threw = false;
        int running_at_catch = -1;
        try {
            jobs::parallelFor(10000, 64, [&](std::size_t begin, std::size_t end) {
                running.fetch_add(1);
                busy(0.2);
                if (bad >= begin && bad < end) {
                    running.fetch_sub(1);
                    throw std::runtime_error("trozo roto");
                }
                done_items.fetch_add(end - begin);
                running.fetch_sub(1);
            });
        } catch (const std::runtime_error&) {
            threw = true;
            running_at_catch = running.load();
        }
        check(threw && running_at_catch == 0 && done_items.load() < 10000,
              bad == 0 ? "parallelFor: el trozo propio lanza y se espera a los demas"
                       : "parallelFor: un trozo de otro hilo lanza y sale en quien llama");
    }

    // Sin nadie que espere (disco): solo el aviso, y el proceso sigue.
    const jobs::JobHandle io =
        jobs::scheduleIo([] { throw 42; }, jobs::Priority::Background, "PruebaDiscoRota");
    while (!io->done()) std::this_thread::yield();
    check(io->failed() && jobLogHas("PruebaDiscoRota") && jobLogHas("desconocida"),
          "tarea de disco que lanza algo que no es std::exception: aviso y sigue");

    // Los hilos siguen vivos tras los fallos.
    std::atomic<int> alive{0};
    jobs::parallelFor(4096, 16, [&](std::size_t b, std::size_t e) { alive.fetch_add(static_cast<int>(e - b)); });
    // 1 + 4 del grupo + 1 trozo de otro hilo + 1 de disco (sin hilos,
    // parallelFor lanza en el que llama y no cuenta como tarea).
    const std::uint64_t expected = jobs::workerCount() > 0 ? 7 : 6;
    check(alive.load() == 4096 && jobs::stats().failed >= failed_before + expected,
          "los trabajadores siguen vivos y stats().failed cuenta los fallos");
    jobs::setFailureReport(nullptr);
}

}  // namespace

int main() {
    profiler();
    profilerInGame();
    particles();
    scriptsProfiler();
    sueloDelIK();
    rayoDeLosPies();
    jobExceptions();
    std::printf("\n%d comprobaciones, %d fallos\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
