// Cuanto tarda cada parte de algo largo (crear el renderizador, montar la escena de
// rayos...): una linea en el registro, solo con CRAMION_TRACE_STARTUP=1. Interno de
// CramionFX.
#pragma once

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <string>

namespace cramion::core {

class PartTimes {
public:
    static bool enabled() { return std::getenv("CRAMION_TRACE_STARTUP") != nullptr; }
    explicit PartTimes(const char* title) : on_(enabled()), title_(title) {}
    ~PartTimes() {
        if (!on_) return;
        char total[32];
        std::snprintf(total, sizeof(total), " %.1f ms", milliseconds(start_, std::chrono::steady_clock::now()));
        std::cout << "[Tiempos] " + std::string(title_) + total + parts_ + "\n";
    }
    PartTimes(const PartTimes&) = delete;
    PartTimes& operator=(const PartTimes&) = delete;

    // Lo que va desde la marca anterior es `part`.
    void mark(const char* part) {
        if (!on_) return;
        const auto now = std::chrono::steady_clock::now();
        char text[32];
        std::snprintf(text, sizeof(text), " %.1f", milliseconds(last_, now));
        parts_ += std::string(parts_.empty() ? ": " : ", ") + part + text;
        last_ = now;
    }

private:
    using Time = std::chrono::steady_clock::time_point;
    static double milliseconds(Time from, Time to) { return std::chrono::duration<double, std::milli>(to - from).count(); }

    bool on_;
    const char* title_;
    std::string parts_;
    Time start_ = std::chrono::steady_clock::now();
    Time last_ = start_;
};

}  // namespace cramion::core
