#ifndef CRAMION_FX_CORE_CPU_ZONES_H
#define CRAMION_FX_CORE_CPU_ZONES_H

// Zonas del perfilador de CPU (Cramion Insights, CramionCore/profiling) desde
// CramionFX. El perfilador vive en CramionCore, que depende de FX (no al
// reves): al arrancar, Core instala aqui sus funciones (Profiler.cpp). En un
// programa que solo enlaza FX (pruebas, herramientas) las zonas no hacen nada.
//
//   CR_FX_ZONE("Actores (render)");   // mide hasta el final del bloque
//   core::cpuZoneRecord("Sombras", inicio, fin);  // una zona ya medida
//
// `name` debe vivir siempre (un literal). Coste sin perfilador: una lectura
// atomica por zona. Solo cabecera (variables inline): no hace falta enlazar
// nada mas.

#include <atomic>
#include <chrono>

namespace cramion::core {

struct CpuZoneHooks {
    void (*begin)(const char* name) = nullptr;
    void (*end)() = nullptr;
    // Una zona ya terminada (con su principio y su fin), hija de la zona
    // abierta en el hilo que llama.
    void (*record)(const char* name, std::chrono::steady_clock::time_point start,
                   std::chrono::steady_clock::time_point end) = nullptr;
};

namespace detail {
inline std::atomic<void (*)(const char*)> g_cpu_zone_begin{nullptr};
inline std::atomic<void (*)()> g_cpu_zone_end{nullptr};
inline std::atomic<void (*)(const char*, std::chrono::steady_clock::time_point, std::chrono::steady_clock::time_point)>
    g_cpu_zone_record{nullptr};
}  // namespace detail

// La instala CramionCore (una vez, al arrancar).
inline void setCpuZoneHooks(const CpuZoneHooks& hooks) {
    // El fin antes que el principio: una zona que se abre ya encuentra con que cerrarse.
    detail::g_cpu_zone_end.store(hooks.end, std::memory_order_relaxed);
    detail::g_cpu_zone_record.store(hooks.record, std::memory_order_relaxed);
    detail::g_cpu_zone_begin.store(hooks.begin, std::memory_order_relaxed);
}

class CpuZone {
public:
    explicit CpuZone(const char* name) {
        if (auto* begin = detail::g_cpu_zone_begin.load(std::memory_order_relaxed)) {
            begin(name);
            active_ = true;
        }
    }
    ~CpuZone() {
        if (!active_) return;
        if (auto* end = detail::g_cpu_zone_end.load(std::memory_order_relaxed)) end();
    }
    CpuZone(const CpuZone&) = delete;
    CpuZone& operator=(const CpuZone&) = delete;

private:
    bool active_ = false;
};

inline void cpuZoneRecord(const char* name, std::chrono::steady_clock::time_point start,
                          std::chrono::steady_clock::time_point end) {
    if (auto* record = detail::g_cpu_zone_record.load(std::memory_order_relaxed)) record(name, start, end);
}

}  // namespace cramion::core

#define CR_FX_ZONE_CONCAT2(a, b) a##b
#define CR_FX_ZONE_CONCAT(a, b) CR_FX_ZONE_CONCAT2(a, b)
#define CR_FX_ZONE(name) ::cramion::core::CpuZone CR_FX_ZONE_CONCAT(cr_fx_zone_, __LINE__)(name)

#endif  // CRAMION_FX_CORE_CPU_ZONES_H
