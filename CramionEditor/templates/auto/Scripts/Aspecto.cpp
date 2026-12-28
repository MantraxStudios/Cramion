// Aspecto.cpp: pintura, acabado, llantas y polvo. Con el teclado: 1 a 8 la
// pintura, N las llantas, M brillante o satinado. La interfaz llama a lo mismo.
#include "Comun.h"

using namespace cramion;
using coche::estado;

class Aspecto : public Script {
public:
    Property<bool> en_estudio{this, "en_estudio", false, Tooltip("La pintura responde a la caja y al aro de luz")};
    Property<float> polvo_inicial{this, "polvo_inicial", 0.0f, Range(0, 0.45f), Tooltip("Con cuanto polvo en los bajos empieza")};
    Property<float> polvo_por_km{this, "polvo_por_km", 0.05f, Range(0, 1), Tooltip("Cuanto se ensucia los bajos al rodar")};

    void start() override {
        coche_ = entity().parent();
        coche::leer();
        polvo_ = polvo_inicial;
        aplicar();
        on("OnPintura", [this](const Value& boton) { pintar(coche::indiceDe(boton)); });
        on("OnLlantas", [this](const Value& boton) { ponerLlantas(coche::indiceDe(boton)); });
        on("OnSatinado", [this](const Value&) { satinar(!estado.satinado); });
    }

    void update(float dt) override {
        for (int i = 0; i < static_cast<int>(coche::kPinturas.size()); ++i) {
            if (Input::keyDown(std::to_string(i + 1))) pintar(i);
        }
        if (Input::keyDown("n")) ponerLlantas((estado.llantas + 1) % static_cast<int>(coche::kLlantas.size()));
        if (Input::keyDown("m")) satinar(!estado.satinado);

        polvo_ = Mathf::min(0.45f, polvo_ + estado.velocidad / 3600.0f * dt * polvo_por_km);
    }
    // Con el coche ya en su sitio: el suelo cambia de altura al rodar.
    void lateUpdate(float) override { acabado(); }

    void pintar(int i) {
        estado.pintura = Mathf::clamp(i, 0, static_cast<int>(coche::kPinturas.size()) - 1);
        aplicar();
        coche::guardar();
    }
    void ponerLlantas(int i) {
        estado.llantas = Mathf::clamp(i, 0, static_cast<int>(coche::kLlantas.size()) - 1);
        aplicar();
        coche::guardar();
    }
    void satinar(bool si) {
        estado.satinado = si;
        acabado();
        coche::guardar();
    }

private:
    Entity coche_;
    float polvo_ = 0.0f;

    void aplicar() {
        const std::string material = std::string("Materiales/") + coche::kPinturas[static_cast<std::size_t>(estado.pintura)].archivo + ".crmat";
        coche_.find("Carroceria").asEntity().setMaterial(0, material);  // la pintura es su hueco 0
        for (const char* sitio : kSitios) {
            const Entity rueda = coche_.find(std::string("Rueda ") + sitio);
            for (std::size_t i = 0; i < coche::kLlantas.size(); ++i) {
                rueda.find(coche::kLlantas[i]).asEntity().setActive(static_cast<int>(i) == estado.llantas);
            }
        }
        acabado();
    }
    // Lo que los .crshader leen de la instancia. PinturaCoche: satinado, polvo,
    // altura del suelo y, en el estudio, 10 + su giro en radianes (la caja de luz
    // gira con el coche). Neumatico: altura del suelo bajo
    // la rueda, cuanto se abomba el flanco y polvo.
    void acabado() {
        if (!chapa_) {
            chapa_ = coche_.find("Carroceria");
            for (int i = 0; i < 4; ++i) {
                bujes_[i] = coche_.find(std::string("Rueda ") + kSitios[i]);
                gomas_[i] = bujes_[i].find("Neumatico");
            }
        }
        float suelo = 0.0f;
        for (int i = 0; i < 4; ++i) {
            const float s = bujes_[i].position().y - (i < 2 ? coche::kRadioDelante : coche::kRadioDetras);
            gomas_[i].setMaterialParam(0, s, 0.0075f, polvo_, 0.0f);
            suelo += s * 0.25f;
        }
        const Vec3 f = coche_.forward();
        chapa_.setMaterialParam(0, estado.satinado ? 0.8f : 0.0f, polvo_, suelo, en_estudio ? 10.0f + std::atan2(-f.x, -f.z) : 0.0f);
    }
    static constexpr const char* kSitios[4] = {"DI", "DD", "TI", "TD"};
    Entity chapa_, bujes_[4], gomas_[4];
};

CRAMION_SCRIPT(Aspecto)
