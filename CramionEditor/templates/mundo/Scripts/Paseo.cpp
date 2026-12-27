// Paseo.cpp: la hora, el tiempo que hace y un vuelo por el rio.
//
//   C        vuelo de camara rio abajo (otra vez, o moverse, y se vuelve a pie)
//   T / G    adelanta o atrasa la hora mientras se pulsa
//   1 a 5    despejado, nubes, niebla, lluvia y tormenta
//   P        el mismo valle como en una consola de los 90 (pipeline PSX)
//   H        ensena o esconde la ayuda
#include "Caminante.h"
#include "Valle.h"

#include <algorithm>
#include <cstdio>
#include <string>

class Paseo : public Script {
public:
    Property<float> velocidad{this, "velocidad", 7.0f, Range(1.0f, 40.0f), Tooltip("Del vuelo (m/s)")};
    Property<float> pajaros{this, "pajaros", 1.0f, Range(0.0f, 4.0f), Tooltip("Cuanto cantan (0 = nada)")};

    void start() override {
        caminante_ = Scene::find("Caminante");
        ayuda_ = Scene::find("Ayuda");
        rio_ = Scene::find("Sonido del rio");
        pipeline_ = Graphics::get("pipeline").asString();
        siguiente_ = 2.0f;
    }

    void update(float dt) override {
        const Vec3 aqui = entity().position();

        // --- La hora y el tiempo ---
        const float mueve = (Input::key("t") ? 1.0f : 0.0f) - (Input::key("g") ? 1.0f : 0.0f);
        if (mueve != 0.0f) {
            const float hora = Environment::getTime().asFloat() + mueve * dt * 1.6f;
            Environment::setTime(std::fmod(hora + 24.0f, 24.0f));
            ver_ = 3.0f;
        }
        static constexpr const char* kTiempo[] = {"Clear", "Cloudy", "Foggy", "LightRain", "Storm"};
        for (int i = 0; i < 5; ++i) {
            if (Input::keyDown(std::to_string(i + 1))) Environment::set(kTiempo[i], 9.0f);
        }
        if (Input::keyDown("p")) {
            const bool psx = Graphics::get("pipeline").asString() == "psx";
            Graphics::set("pipeline", psx ? "realistic" : "psx");
        }
        if (Input::keyDown("h")) ver_ = ver_ > 0.0f ? 0.0f : 1e6f;

        // --- El vuelo ---
        if (Input::keyDown("c")) volar(!vuela_);
        const bool anda = std::abs(Input::axis("Horizontal")) + std::abs(Input::axis("Vertical")) > 0.2f;
        if (vuela_ && anda) volar(false);
        if (vuela_) {
            z_ += velocidad * dt;
            if (z_ > 900.0f) z_ = -900.0f;
            // Sube y baja despacio, y mira algo mas alla de la curva.
            const float alto = 3.4f + 1.9f * std::sin(z_ / 61.0f) + 6.0f * std::max(std::sin(z_ / 210.0f), 0.0f);
            const Vec3 sitio = valle::rio(z_, alto);
            const Vec3 destino = valle::rio(z_ + 34.0f, alto * 0.62f);
            suave_ = suave_ + (sitio - suave_) * (1.0f - std::exp(-2.2f * dt));
            mira_ = mira_ + (destino - mira_) * (1.0f - std::exp(-1.7f * dt));
            entity().setPosition(suave_);
            entity().lookAt(mira_);
        }

        // --- Lo que se oye ---
        // El rio suena desde su punto mas cercano, no desde uno fijo.
        if (rio_) {
            float cerca = aqui.z;
            for (int i = 0; i < 4; ++i) {
                const float d = (valle::eje(cerca + 1.0f) - valle::eje(cerca - 1.0f)) * 0.5f;
                cerca -= ((cerca - aqui.z) + (valle::eje(cerca) - aqui.x) * d) / (1.0f + d * d);
            }
            rio_.setPosition(valle::rio(cerca, 0.1f));
        }
        siguiente_ -= dt * pajaros;
        if (siguiente_ <= 0.0f) {
            siguiente_ = azar(1.4f, 6.5f);
            const float hora = Environment::getTime().asFloat();
            const bool canta = hora > 5.2f && hora < 21.0f && Environment::getRain().asFloat() < 0.15f;
            if (canta) {
                const float giro = azar(0.0f, 6.2831853f);
                const float lejos = azar(14.0f, 62.0f);
                const Vec3 rama = aqui + Vec3{std::cos(giro) * lejos, azar(4.0f, 14.0f), std::sin(giro) * lejos};
                Audio::playOneShot("Audio/pajaro_" + std::to_string(1 + static_cast<int>(azar(0.0f, 7.99f))) + ".wav", rama,
                                   azar(0.35f, 0.9f));
            }
        }

        // --- La ayuda, que se va sola ---
        ver_ = std::max(ver_ - dt, 0.0f);
        if (ayuda_) {
            char hora[16];
            const float h = Environment::getTime().asFloat();
            std::snprintf(hora, sizeof hora, "%02d:%02d", static_cast<int>(h), static_cast<int>(h * 60.0f) % 60);
            ayuda_.setText(std::string(hora) +
                           "    WASD andar   Mayús correr   C vuelo por el río   T/G hora   1-5 tiempo   P pipeline PSX   H ayuda");
            ayuda_.setAlpha(std::clamp(ver_ / 1.5f, 0.0f, 1.0f) * 0.9f);
        }
    }

    // Como estaba, para la escena siguiente.
    void onDestroy() override {
        if (!pipeline_.empty()) Graphics::set("pipeline", pipeline_);
    }

private:
    void volar(bool si) {
        vuela_ = si;
        if (Caminante* pie = caminante_ ? caminante_.script<Caminante>() : nullptr) pie->activar(!si);
        if (si) {
            z_ = entity().position().z;
            suave_ = entity().position();
            mira_ = suave_ + entity().forward() * 30.0f;
        }
    }
    static float azar(float a, float b) { return Random::range(a, b).asFloat(); }

    Entity caminante_;
    Entity ayuda_;
    Entity rio_;
    std::string pipeline_;
    bool vuela_ = false;
    float z_ = 0.0f;
    float ver_ = 14.0f;
    float siguiente_ = 0.0f;
    Vec3 suave_;
    Vec3 mira_;
};

CRAMION_SCRIPT(Paseo)
