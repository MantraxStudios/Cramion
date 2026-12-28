// Luces.cpp: las del coche. Cada una es una pieza de la malla con dos
// materiales, encendida y apagada: los reflejos por rayos leen el material, y
// solo con la emision del objeto un piloto apagado seguiria brillando en el
// suelo. Las de cruce llevan ademas dos focos que alumbran la carretera; se
// encienden solas al caer el sol y, con L, a mano. Z, los intermitentes.
#include "Comun.h"

using namespace cramion;
using coche::estado;

class Luces : public Script {
public:
    Property<float> foco{this, "foco", 13.0f, Range(0, 400), Tooltip("Intensidad de cada faro")};

    void start() override {
        const Entity coche = entity().parent();
        for (Pieza& p : piezas_) p.malla = coche.find(p.nombre);
        faros_[0] = coche.find("Faro I");
        faros_[1] = coche.find("Faro D");
        estado.luces = false;
        on("OnLuces", [this](const Value&) { alternar(); });
    }

    void update(float) override {
        const float dt = Time::unscaledDeltaTime();  // en el modo foto el tiempo esta parado y se cambia la hora
        if (Input::keyDown("l")) alternar();
        if (!a_mano_) estado.luces = estado.elevacion_sol < 5.0f;
        if (Input::keyDown("z")) avisos_ = !avisos_;

        // Un LED no se enciende de golpe: el ojo ve una rampa de una decima.
        cruce_ = Mathf::moveTowards(cruce_, estado.luces ? 1.0f : 0.0f, dt * 7.0f);
        freno_ = Mathf::moveTowards(freno_, estado.freno > 0.03f ? 1.0f : 0.0f, dt * 14.0f);
        reloj_ += dt;
        const float aviso = avisos_ && std::fmod(reloj_, 0.72f) < 0.38f ? 1.0f : 0.0f;
        encender(0, 1.0f - 0.55f * cruce_);
        encender(1, cruce_);
        encender(2, 0.55f + 0.45f * cruce_);
        encender(3, freno_);
        encender(4, aviso);
        for (const Entity& f : faros_) {
            if (!f.valid()) continue;
            if (cruce_ > 0.0f || faros_vivos_) f.setField("Light", "intensity", foco * cruce_);
            if ((cruce_ > 0.0f) != faros_vivos_) f.setActive(cruce_ > 0.0f);
        }
        faros_vivos_ = cruce_ > 0.0f;
    }

    void alternar() {
        a_mano_ = true;
        estado.luces = !estado.luces;
    }

private:
    struct Pieza {
        const char* nombre;
        const char* encendida;  // Assets/Materiales
        const char* apagada;
        Entity malla{};
        float cuanto = -1.0f;
    };
    std::array<Pieza, 5> piezas_{{{"LucesDia", "LedBlanco", "LedApagado"},
                                  {"LucesCruce", "LedCruce", "LedApagado"},
                                  {"Pilotos", "LedRojo", "LedRojoApagado"},
                                  {"LucesFreno", "LedFreno", "LedRojoApagado"},
                                  {"Intermitentes", "LedAmbar", "LedAmbarApagado"}}};
    Entity faros_[2];
    float cruce_ = 0.0f, freno_ = 0.0f, reloj_ = 0.0f;
    bool a_mano_ = false, avisos_ = false, faros_vivos_ = true;

    void encender(std::size_t i, float cuanto) {
        Pieza& p = piezas_[i];
        if (std::fabs(cuanto - p.cuanto) < 0.004f) return;
        if (p.cuanto < 0.0f || (cuanto > 0.0f) != (p.cuanto > 0.0f)) {
            p.malla.setMaterial(0, std::string("Materiales/") + (cuanto > 0.0f ? p.encendida : p.apagada) + ".crmat");
        }
        p.cuanto = cuanto;
        p.malla.setMaterialParam("emission", cuanto);
    }
};

CRAMION_SCRIPT(Luces)
