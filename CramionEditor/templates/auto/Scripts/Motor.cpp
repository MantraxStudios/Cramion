// Motor.cpp: el sonido del motor por capas. Cada hijo es un bucle grabado a
// unas vueltas fijas, con gas o en retencion; aqui se mezclan los dos vecinos
// de las vueltas de ahora y se afina su tono. Tambien la rodadura y el viento.
#include "Comun.h"

using namespace cramion;
using coche::estado;
using coche::Vista;

class Motor : public Script {
public:
    Property<float> volumen{this, "volumen", 0.9f, Range(0, 1)};

    void start() override {
        for (Capa& c : capas_) c.fuente = entity().find(c.nombre);
        rodadura_ = entity().find("Rodadura");
        viento_ = entity().find("Viento");
        entity().find("Arranque").asEntity().playSound();
    }

    void update(float dt) override {
        tiempo_ += dt;
        vueltas_ += (Mathf::max(estado.vueltas, 900.0f) - vueltas_) * coche::suave(16.0f, dt);
        gas_ = Mathf::moveTowards(gas_, estado.acelerador, dt * 7.0f);
        // Los bucles entran cuando el motor ya ha arrancado; la foto los calla.
        const float encendido = Mathf::smoothstep(0.0f, 1.0f, (tiempo_ - 1.1f) / 0.9f) * (estado.vista == Vista::Foto ? 0.0f : 1.0f);
        const float con_gas = (0.42f + 0.58f * gas_) * std::sqrt(gas_) * encendido * volumen;
        const float sin_gas = 0.50f * std::sqrt(1.0f - gas_) * encendido * volumen;
        const bool dentro = estado.vista == Vista::Interior;
        for (Capa& c : capas_) {
            const float v = con_gas * peso(c, kConGas) + sin_gas * peso(c, kSinGas);
            poner(c, v * (dentro ? 0.75f : 1.0f), Mathf::clamp(vueltas_ / c.vueltas, 0.4f, 2.2f));
            if (dentro != dentro_) c.fuente.setSoundEffect("lowpass", dentro, 1500.0f);
        }
        dentro_ = dentro;
        const float rapidez = Mathf::clamp01(estado.velocidad / 220.0f) * (estado.vista == Vista::Foto ? 0.0f : 1.0f);
        rodadura_.setField("AudioSource", "volume", 0.55f * std::pow(rapidez, 0.8f));
        rodadura_.setField("AudioSource", "pitch", 0.75f + 0.6f * rapidez);
        viento_.setField("AudioSource", "volume", 0.75f * rapidez * rapidez * (dentro ? 0.5f : 1.0f));
    }

private:
    struct Capa {
        const char* nombre;
        float vueltas;
        int listas;  // en cual de las dos mezclas entra (1 con gas, 2 en retencion)
        Entity fuente{};
        float volumen = -1.0f, tono = 1.0f;
    };
    static constexpr int kConGas = 1, kSinGas = 2;

    // El ralenti (1000) vale para las dos.
    std::array<Capa, 8> capas_{{{"MotorGas1000", 1000.0f, kConGas | kSinGas},
                                {"MotorGas2200", 2200.0f, kConGas},
                                {"MotorGas3800", 3800.0f, kConGas},
                                {"MotorGas5600", 5600.0f, kConGas},
                                {"MotorGas7800", 7800.0f, kConGas},
                                {"MotorRetencion2000", 2000.0f, kSinGas},
                                {"MotorRetencion4200", 4200.0f, kSinGas},
                                {"MotorRetencion6800", 6800.0f, kSinGas}}};
    Entity rodadura_, viento_;
    float tiempo_ = 0.0f, vueltas_ = 1000.0f, gas_ = 0.0f;
    bool dentro_ = false;

    // Peso de una capa a las vueltas de ahora: cruce de potencia constante con
    // la vecina de arriba o la de abajo.
    float peso(const Capa& c, int lista) const {
        if ((c.listas & lista) == 0) return 0.0f;
        float abajo = 0.0f, arriba = Mathf::infinity;
        for (const Capa& o : capas_) {
            if ((o.listas & lista) == 0) continue;
            if (o.vueltas < c.vueltas) abajo = Mathf::max(abajo, o.vueltas);
            if (o.vueltas > c.vueltas) arriba = Mathf::min(arriba, o.vueltas);
        }
        const float v = vueltas_;
        if (v < c.vueltas) return abajo > 0.0f ? std::sin(Mathf::clamp01(std::log(v / abajo) / std::log(c.vueltas / abajo)) * 1.5708f) : 1.0f;
        return arriba < Mathf::infinity ? std::cos(Mathf::clamp01(std::log(v / c.vueltas) / std::log(arriba / c.vueltas)) * 1.5708f) : 1.0f;
    }
    static void poner(Capa& c, float volumen, float tono) {
        if (std::fabs(volumen - c.volumen) > 0.004f || (volumen == 0.0f && c.volumen != 0.0f)) {
            c.volumen = volumen;
            c.fuente.setField("AudioSource", "volume", volumen);
        }
        if (c.volumen > 0.0f && std::fabs(tono - c.tono) > 0.002f) {
            c.tono = tono;
            c.fuente.setField("AudioSource", "pitch", tono);
        }
    }
};

CRAMION_SCRIPT(Motor)
