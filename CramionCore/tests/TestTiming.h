// Comprobaciones de tiempo de las pruebas (ms por frame, ms por chunk...).
//
// En una ejecucion normal los limites son los de siempre. Solo se dan mas
// margen en dos casos, y nunca en silencio (se imprime el factor):
//
//   - Con sanitizers (build de CRAMION_SANITIZE: ASan + UBSan): el codigo va
//     varias veces mas lento por construccion (hasta ~14 veces en los frames de
//     World Partition con 20000 objetos), asi que el limite se multiplica por
//     kSanitizerTimeScale. Lo que se mide ahi es que no haya errores de
//     memoria, no el rendimiento (eso lo mira el build de Release).
//   - Con la variable de entorno CRAMION_TESTS_TIME_SCALE (> 1): para pasar
//     las pruebas en una maquina cargada (otras compilaciones en marcha) o muy
//     lenta. No la pone nadie por defecto: ni CTest ni la CI.
//
// Ademas, las medidas que se pueden repetir usan la mejor de varias tandas
// (bestOfMs): una pausa del sistema operativo en una tanda no hace fallar la
// prueba, pero un codigo lento de verdad es lento en todas y sigue fallando
// con el mismo limite.

#pragma once

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>

namespace cramion::testing {

#if defined(CRAMION_SANITIZE)
inline constexpr double kSanitizerTimeScale = 16.0;
#else
inline constexpr double kSanitizerTimeScale = 1.0;
#endif

// Factor de los limites de tiempo (1 en una ejecucion normal).
inline double timeScale() {
    static const double scale = [] {
        double s = kSanitizerTimeScale;
        // CRAMION_TESTS_TIME_SCALE (_dupenv_s en Windows, como JobSystem.cpp: getenv esta
        // marcada como obsoleta en su CRT y avisaba en cada prueba que incluye esto).
        double v = 0.0;
#ifdef _WIN32
        char* e = nullptr;
        std::size_t size = 0;
        if (_dupenv_s(&e, &size, "CRAMION_TESTS_TIME_SCALE") == 0 && e != nullptr) v = std::atof(e);
        std::free(e);
#else
        if (const char* e = std::getenv("CRAMION_TESTS_TIME_SCALE")) v = std::atof(e);
#endif
        if (v > 1.0) s *= v;
        if (s > 1.0) std::printf("  (limites de tiempo x%.1f: sanitizers o CRAMION_TESTS_TIME_SCALE)\n", s);
        return s;
    }();
    return scale;
}

// Limite de tiempo en ms con el factor aplicado.
inline double budgetMs(double ms) { return ms * timeScale(); }

// La mejor (la menor) de `tries` medidas de `measure()` (que devuelve ms).
// Deja de repetir en cuanto una medida cabe en `budget_ms` (ya con el factor).
template <typename F>
double bestOfMs(int tries, double budget_ms, F&& measure) {
    double best = measure();
    for (int i = 1; i < tries && best >= budget_ms; ++i) best = std::min(best, measure());
    return best;
}

}  // namespace cramion::testing
