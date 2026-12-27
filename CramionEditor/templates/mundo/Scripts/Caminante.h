// Caminante.h: recorrer el valle a pie, en primera persona.
//
// WASD y raton, o el mando. Mayus corre, Espacio salta. En el rio el agua frena
// segun cubre y, donde no se hace pie, se nada.
#pragma once

#include "Valle.h"

#include <algorithm>
#include <string>

class Caminante : public Script {
public:
    Property<float> sensibilidad{this, "sensibilidad", 0.10f, Range(0.01f, 1.0f), Tooltip("Grados por pixel del raton")};
    Property<float> ojos{this, "ojos", 1.66f, Range(1.0f, 2.2f), Tooltip("Altura de la vista (m)")};
    Property<float> balanceo{this, "balanceo", 1.0f, Range(0.0f, 2.0f), Tooltip("Cuanto se mueve la vista al andar")};
    Property<float> suavizado{this, "suavizado", 24.0f, Tooltip("Mas = la vista sigue antes al raton")};

    // El vuelo de camara (Paseo) lo apaga mientras dura.
    void activar(bool si) { activo_ = si; }

    void start() override {
        camara_ = Scene::find("Main Camera");
        giro_ = objetivoGiro_ = entity().rotation().y;
        altura_ = entity().position().y;
        Input::lockCursor(true);
    }

    void update(float dt) override {
        if (!activo_) {
            entity().setMoveInput(Vec3{});
            return;
        }
        if (Input::mouseButton(0, 1)) Input::lockCursor(true);
        const Vec3 raton = Input::mouseDelta().asVec3();
        const float mando = 130.0f * dt;
        objetivoGiro_ -= raton.x * sensibilidad + Input::getGamepadAxis("rightx", 1).asFloat() * mando;
        objetivoMira_ -= raton.y * sensibilidad + Input::getGamepadAxis("righty", 1).asFloat() * mando * 0.7f;
        objetivoMira_ = std::clamp(objetivoMira_, -84.0f, 84.0f);
        const float t = 1.0f - std::exp(-suavizado * dt);
        giro_ += (objetivoGiro_ - giro_) * t;
        mira_ += (objetivoMira_ - mira_) * t;

        const float angulo = giro_ * 3.14159265f / 180.0f;
        const Vec3 adelante{-std::sin(angulo), 0.0f, -std::cos(angulo)};
        const Vec3 derecha{std::cos(angulo), 0.0f, -std::sin(angulo)};
        Vec3 paso = adelante * Input::axis("Vertical") + derecha * Input::axis("Horizontal");
        if (paso.length() > 1.0f) paso = paso.normalized();

        // El agua: hasta la rodilla se anda; a la cintura, despacio; mas, se nada.
        const Vec3 pies = entity().position();
        const float cubre = valle::agua(pies.z) - pies.y;
        const bool nada = cubre > 1.2f;
        if (nada != nada_) {
            nada_ = nada;
            entity().setFloat("CharacterController", "gravity_scale", nada ? 0.0f : 1.0f);
        }
        if (nada) entity().move(Vec3{0.0f, std::clamp(cubre - 1.32f, -1.0f, 1.0f) * 1.6f * dt, 0.0f});
        const float freno = 1.0f - 0.62f * std::clamp(cubre / 1.1f, 0.0f, 1.0f);
        const bool corre = (Input::key("shift") || Input::getGamepadButton("leftstick", 1).asBool()) && cubre < 0.4f;
        entity().setMoveInput(paso * freno, corre);
        if (Input::keyDown("space") && entity().isGrounded() && cubre < 0.9f) entity().jump();

        // Los pasos: por lo que se anda, no por tiempo.
        Vec3 v = entity().velocity();
        v.y = 0.0f;
        rapidez_ = v.length();
        const bool pisa = entity().isGrounded() || nada;
        if (pisa && rapidez_ > 0.25f) {
            const float zancada = nada ? 1.7f : rapidez_ > 3.2f ? 1.25f : 0.78f;
            andado_ += rapidez_ * dt / zancada;
            if (andado_ >= 1.0f) {
                andado_ -= 1.0f;
                izquierda_ = !izquierda_;
                suena(cubre, pies);
            }
        } else {
            andado_ = std::max(andado_ - dt, 0.0f);
        }
    }

    void lateUpdate(float dt) override {
        if (!activo_ || !camara_) return;
        const Vec3 pies = entity().position();
        // Los escalones y las piedras no dan un salto en la vista.
        altura_ += (pies.y - altura_) * (1.0f - std::exp(-14.0f * dt));
        fuerza_ += (std::min(rapidez_ / 1.9f, 1.6f) - fuerza_) * (1.0f - std::exp(-6.0f * dt));
        const float fase = (andado_ + (izquierda_ ? 1.0f : 0.0f)) * 3.14159265f;
        const float sube = -std::abs(std::sin(fase)) * 0.034f * fuerza_ * balanceo;
        const float lado = std::sin(fase) * 0.018f * fuerza_ * balanceo;
        const float angulo = giro_ * 3.14159265f / 180.0f;
        camara_.setPosition(Vec3{pies.x + std::cos(angulo) * lado, altura_ + ojos + sube, pies.z - std::sin(angulo) * lado});
        camara_.setRotation(Vec3{mira_, giro_, -lado * 14.0f});
    }

private:
    void suena(float cubre, const Vec3& pies) {
        const int cual = 1 + static_cast<int>(Random::range(0.0f, 3.999f).asFloat());
        const float sobre = -cubre;  // m sobre el agua
        const char* suelo = cubre > 0.02f ? "agua" : sobre < 0.75f ? "grava" : "hierba";
        const float fuerza = std::clamp(0.35f + 0.13f * rapidez_, 0.35f, 0.9f);
        Audio::playOneShot("Audio/paso_" + std::string(suelo) + "_" + std::to_string(std::min(cual, 4)) + ".wav", pies, fuerza);
    }

    Entity camara_;
    bool activo_ = true;
    bool nada_ = false;
    bool izquierda_ = false;
    float giro_ = 0.0f, objetivoGiro_ = 0.0f;
    float mira_ = 0.0f, objetivoMira_ = 0.0f;
    float altura_ = 0.0f;
    float andado_ = 0.0f;
    float rapidez_ = 0.0f;
    float fuerza_ = 0.0f;
};
