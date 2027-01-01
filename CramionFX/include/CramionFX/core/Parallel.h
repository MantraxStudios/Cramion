#ifndef CRAMION_FX_CORE_PARALLEL_H
#define CRAMION_FX_CORE_PARALLEL_H

// Trabajo repartido entre los hilos desde CramionFX. El JobSystem vive en
// CramionCore, que depende de FX (no al reves): al arrancar, Core instala aqui
// jobs::parallelFor (JobSystem.cpp). En un programa que solo enlaza FX
// (pruebas, herramientas) todo va en serie en el hilo que llama.
//
//   core::parallelFor(count, 256, [&](std::size_t begin, std::size_t end) {
//       for (std::size_t i = begin; i < end; ++i) ...   // cada indice una vez
//   });                                                 // espera al final
//
// Como jobs::parallelFor: trozos [begin, end) contiguos de al menos `grain`
// elementos, espera a que terminen todos y relanza la primera excepcion. El
// cuerpo no debe tocar nada compartido sin protegerlo: lo normal es que cada
// trozo escriba solo en lo suyo (su hueco de un vector ya dimensionado, o su
// propia lista que luego se junta en orden en el hilo que llama). Solo
// cabecera (variable inline): no hace falta enlazar nada mas.

#include <atomic>
#include <cstddef>
#include <functional>

namespace cramion::core {

using ParallelForHook = void (*)(std::size_t count, std::size_t grain,
                                 const std::function<void(std::size_t, std::size_t)>& body);

namespace detail {
inline std::atomic<ParallelForHook> g_parallel_for{nullptr};
inline thread_local bool t_serial = false;
}  // namespace detail

// Mientras viva, parallelFor va en serie en este hilo: para los hilos propios de un
// trabajo de segundos, que ocuparia los que el juego necesita en cada frame.
class SerialScope {
public:
    SerialScope() : before_(detail::t_serial) { detail::t_serial = true; }
    ~SerialScope() { detail::t_serial = before_; }
    SerialScope(const SerialScope&) = delete;
    SerialScope& operator=(const SerialScope&) = delete;

private:
    bool before_;
};

// La instala CramionCore (una vez, al arrancar). Nula = en serie.
inline void setParallelForHook(ParallelForHook hook) { detail::g_parallel_for.store(hook, std::memory_order_release); }

// Hay a quien repartir (CramionCore instalo su JobSystem).
inline bool parallelAvailable() { return detail::g_parallel_for.load(std::memory_order_acquire) != nullptr; }

inline void parallelFor(std::size_t count, std::size_t grain,
                        const std::function<void(std::size_t, std::size_t)>& body) {
    if (count == 0) return;
    if (const ParallelForHook hook = detail::g_parallel_for.load(std::memory_order_acquire); hook && !detail::t_serial) {
        hook(count, grain, body);
        return;
    }
    body(0, count);
}

}  // namespace cramion::core

#endif  // CRAMION_FX_CORE_PARALLEL_H
