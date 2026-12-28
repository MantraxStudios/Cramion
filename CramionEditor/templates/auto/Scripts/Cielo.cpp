// Cielo.cpp: la hora del dia. El sol es la luz direccional de la escena y su
// giro decide todo lo demas: el cielo, la niebla, el mar y el color de la luz
// salen de la atmosfera del motor. A las 13:30, en lo mas alto; se pone a las
// 20:30, sobre el mar del mirador. De noche cerrada no hay nada que ver: el dia
// va de la primera luz a la ultima.
#include "Comun.h"

using namespace cramion;
using coche::estado;

class Cielo : public Script {
public:
    Property<float> hora{this, "hora", 18.6f, Range(6.4, 20.6)};

    void start() override {
        ponerHora(hora);
        on("OnHora", [this](const Value& v) { ponerHora(v.asFloat()); });
    }
    void onDisable() override { estado.elevacion_sol = 30.0f; }
    void onDestroy() override { estado.elevacion_sol = 30.0f; }

    void ponerHora(float h) {
        hora = Mathf::clamp(h, 6.4f, 20.6f);
        const float t = (hora - 6.5f) / 14.0f * Mathf::pi;
        const float elevacion = std::sin(t) * 62.0f;
        // Hacia el sol, en planta: del este (+X) al oeste (-X) por el sur (+Z).
        const float x = std::cos(t), z = std::sin(t) * 0.75f;
        entity().setRotation(Vec3{-elevacion, std::atan2(x, z) * Mathf::rad2deg, 0.0f});
        estado.elevacion_sol = elevacion;
    }
};

CRAMION_SCRIPT(Cielo)
