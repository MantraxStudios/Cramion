// Lo comun del jugador en primera y en tercera persona: mandos, vida, pasos,
// moverse con su Character Controller, usar cosas y las armas. JugadorFps.cpp y
// JugadorTps.cpp ponen lo suyo encima: la camara y como se ve el arma.
#pragma once

#include "Arma.h"

namespace juego {

class JugadorBase : public Script, public Protagonista {
public:
    Property<float> andar{this, "andar", 3.5f, Range(1, 8), Header("Movimiento"), Tooltip("Metros por segundo")};
    Property<float> correr{this, "correr", 6.1f, Range(2, 12)};
    Property<float> agachado{this, "agachado", 1.9f, Range(0.5, 5)};
    Property<float> salto{this, "salto", 0.95f, Range(0, 3), Tooltip("Altura del salto (m)")};
    Property<float> gravedad{this, "gravedad", 16.0f, Range(4, 40)};
    Property<float> vidaMaxima{this, "vidaMaxima", 100.0f, Range(1, 1000), Header("Vida")};
    Property<float> seRepone{this, "seRepone", 40.0f, Range(0, 1000), Tooltip("Hasta aqui sube la vida sola pasados unos segundos; el resto, con botiquines")};

    void awake() override {
        mundo.jugador = this;
        mundo.blancos[entity().id()] = this;
        vida_ = vidaMaxima;
        sitio_ = entity().position();
        yaw_ = entity().rotation().y;
        ajustes();
        // Pruebas y escenas: mirar a un punto, recibir dano.
        on("Mirar", [this](const Value& v) { mira(v.asVec3()); });
        on("Herir", [this](const Value& v) {
            Golpe g;
            g.danio = v.asFloat();
            g.punto = pecho();
            g.origen = pecho() + Vec3{0, 0, -5};
            recibe(g);
        });
        on("Inmune", [this](const Value& v) { inmune_ = v.asBool(); });
        on("Curar", [this](const Value& v) { vida_ = std::min(vida_ + v.asFloat(), vidaMaxima.get()); });
    }
    void onDestroy() override {
        if (mundo.jugador == this) mundo.jugador = nullptr;
        mundo.blancos.erase(entity().id());
    }

    // --- Protagonista ---
    bool vivo() const override { return vida_ > 0.0f; }
    Vec3 pies() const override { return sitio_; }
    Vec3 pecho() const override { return sitio_ + Vec3{0, ojos_ - 0.42f, 0}; }
    Vec3 cabeza() const override { return sitio_ + Vec3{0, ojos_ + 0.02f, 0}; }
    Vec3 velocidad() const override { return velocidad_; }
    float seOye() const override { return seOye_; }
    float seVe() const override { return de_cuclillas_ ? 0.55f : 1.0f; }
    void controla(bool si) override { obedece_ = si; }
    void ajustes() override {
        sensibilidad_ = Prefs::getFloat("sensibilidad", 1.0f).asFloat(1.0f);
        invertir_ = Prefs::getInt("invertir", 0).asInt() != 0;
    }
    bool cura(float cuanto) override {
        if (!vivo() || vida_ >= vidaMaxima - 0.5f) return false;
        vida_ = std::min(vida_ + cuanto, vidaMaxima.get());
        suena("botiquin", 0, 0.8f);
        return true;
    }
    bool municion(int balas) override {
        bool falta = false;
        for (Arma& a : armas_) {
            if (a.reserva >= a.ficha->reserva) continue;
            falta = true;
            a.reserva = balas > 0 ? std::min(a.reserva + balas, a.ficha->reserva) : a.ficha->reserva;
            if (balas > 0) break;  // las de un fusil caido, para el fusil
        }
        if (falta) suena("recoge", 0, 0.8f);
        return falta;
    }
    Respuesta recibe(const Golpe& g) override {
        if (!vivo() || inmune_ || !vulnerable_ || !obedece_) return {};  // acabada la mision, ya nada le hace dano
        vida_ -= g.danio;
        sin_dano_ = 0.0f;
        suena("imp_carne", 3, 0.7f);
        suena("herido", 0, 0.55f);
        if (mundo.marcador) mundo.marcador->herida(g.origen);
        const Vec3 de = (g.origen - sitio_).normalized();
        golpeCamara_.empuja(Vec3{azar(20.0f, 45.0f), azar(-30.0f, 30.0f), Vec3::dot(de, derecha()) * 60.0f});
        if (vida_ <= 0.0f) {
            vida_ = 0.0f;
            muere(g);
            if (mundo.arbitro) mundo.arbitro->muereJugador();
        }
        return {g.cabeza, vida_ <= 0.0f};
    }
    void pasaBala(const Vec3& desde, const Vec3& hasta) override {
        const Vec3 d = (hasta - desde).normalized();
        const float a = Vec3::dot(cabeza() - desde, d);
        if (a < 2.0f || a > Vec3::distance(desde, hasta) + 1.0f || Time::time() - silbo_ < 0.07f) return;
        const Vec3 cerca = desde + d * a;
        const float lejos = Vec3::distance(cerca, cabeza());
        if (lejos > 2.2f) return;
        silbo_ = Time::time();
        suena("silbido", 3, cerca, Mathf::lerp(1.0f, 0.4f, lejos / 2.2f));
        golpeCamara_.empuja(Vec3{azar(-7.0f, 7.0f), azar(-7.0f, 7.0f), azar(-10.0f, 10.0f)});
    }

protected:
    virtual void muere(const Golpe& g) = 0;
    virtual void mira(const Vec3& punto) {  // gira la vista hacia un punto
        const Vec3 d = (punto - (sitio_ + Vec3{0, ojos_, 0})).normalized();
        yaw_ = std::atan2(-d.x, -d.z) * Mathf::rad2deg;
        pitch_ = std::asin(Mathf::clamp(d.y, -1.0f, 1.0f)) * Mathf::rad2deg;
    }

    Vec3 adelante() const { return {-std::sin(yaw_ * Mathf::deg2rad), 0.0f, -std::cos(yaw_ * Mathf::deg2rad)}; }
    Vec3 derecha() const { return {std::cos(yaw_ * Mathf::deg2rad), 0.0f, -std::sin(yaw_ * Mathf::deg2rad)}; }

    Mandos leeMandos(float dt) {
        Mandos m;
        if (obedece_ && !mundo.pausa && vivo()) {
            if (mundo.piloto) mundo.piloto(m);
            else m = pulsado(dt);
        }
        mundo.usa = m.usar;
        return m;
    }

    // Teclado, raton y mando en un solo sitio.
    Mandos pulsado(float dt) {
        Mandos m;
        m.mover = Vec2{Input::axis("Horizontal"), Input::axis("Vertical")};
        const Input::MouseState raton = Input::mouse();
        const float k = 0.075f * sensibilidad_;
        m.mirar = Vec2{-raton.dx * k, -raton.dy * k * (invertir_ ? -1.0f : 1.0f)};
        m.correr = Input::key("LeftShift");
        const bool ctrl = Input::key("LeftControl");
        const bool c = Input::keyDown("C");
        m.agachar = ctrl;
        m.agachar_pulsa = c || (ctrl && !ctrl_antes_);
        if (c) cuclillas_fijas_ = !cuclillas_fijas_;
        if (ctrl && !ctrl_antes_) cuclillas_fijas_ = false;
        ctrl_antes_ = ctrl;
        m.agachar = m.agachar || cuclillas_fijas_;
        m.saltar = Input::keyDown("Space");
        m.voltereta = Input::keyDown("LeftAlt");
        m.disparar = Input::mouseButton(0, 0);
        m.disparar_pulsa = Input::mouseButton(0, 1);
        m.apuntar = Input::mouseButton(1, 0);
        m.recargar = Input::keyDown("R");
        m.usar = Input::key("E");
        m.usar_pulsa = Input::keyDown("E");
        m.modo = Input::keyDown("B");
        m.hombro = Input::keyDown("Q");
        m.cubrirse = Input::keyDown("F");
        if (Input::keyDown("1")) m.arma = 1;
        if (Input::keyDown("2")) m.arma = 2;
        if (std::fabs(raton.wheel) > 0.01f) m.arma = -1;
        // Mando: se mira de vez en cuando si hay uno.
        mando_mira_ -= dt;
        if (mando_mira_ <= 0.0f) {
            mando_mira_ = 1.0f;
            hay_mando_ = Input::isGamepadConnected().asBool();
        }
        if (hay_mando_) {
            const auto eje = [](const char* n) { return Input::getGamepadAxis(n).asFloat(); };
            const auto pulsa = [](const char* n) { return Input::getGamepadButtonDown(n).asBool(); };
            const float gx = eje("rightx"), gy = eje("righty");
            const float ritmo = 190.0f * sensibilidad_ * dt;
            m.mirar.x -= gx * std::fabs(gx) * ritmo;
            m.mirar.y -= gy * std::fabs(gy) * ritmo * 0.7f * (invertir_ ? -1.0f : 1.0f);
            const bool gatillo = eje("rt") > 0.4f;
            m.disparar = m.disparar || gatillo;
            m.disparar_pulsa = m.disparar_pulsa || (gatillo && !gatillo_antes_);
            gatillo_antes_ = gatillo;
            m.apuntar = m.apuntar || eje("lt") > 0.35f;
            m.correr = m.correr || Input::getGamepadButton("ls").asBool();
            if (pulsa("b")) {
                cuclillas_fijas_ = !cuclillas_fijas_;
                m.agachar = cuclillas_fijas_;
                m.agachar_pulsa = true;
            }
            m.saltar = m.saltar || pulsa("a");
            const bool x = Input::getGamepadButton("x").asBool();
            m.recargar = m.recargar || pulsa("x");
            m.usar = m.usar || x;
            m.usar_pulsa = m.usar_pulsa || pulsa("x");
            if (pulsa("y")) m.arma = -1;
            m.hombro = m.hombro || pulsa("rs");
            m.voltereta = m.voltereta || pulsa("lb");
            m.cubrirse = m.cubrirse || pulsa("rb");
        }
        return m;
    }

    // Mueve la capsula con esta velocidad (la vertical la lleva la gravedad).
    // Devuelve true si toca el suelo.
    void muevete(const Vec3& horizontal, float dt) {
        if (dt <= 0.0f) return;
        caida_ -= gravedad * dt;
        caida_ = std::max(caida_, -40.0f);
        const float abajo = suelo_ && caida_ <= 0.0f ? -2.0f : caida_;
        const std::uint32_t toca = entity().move(Vec3{horizontal.x, abajo, horizontal.z} * dt);
        const Vec3 antes = sitio_;
        sitio_ = entity().position();
        Vec3 real = (sitio_ - antes) / dt;
        real.y = 0.0f;
        velocidad_ = real.length() < horizontal.length() + 0.5f ? real : horizontal;
        const bool antes_suelo = suelo_;
        suelo_ = (toca & kCollidedBelow) != 0;
        if (suelo_) {
            if (!antes_suelo && caida_ < -3.0f) aterriza(-caida_);
            if (caida_ < 0.0f) caida_ = 0.0f;
            en_el_aire_ = 0.0f;
        } else {
            if ((toca & kCollidedAbove) != 0 && caida_ > 0.0f) caida_ = 0.0f;
            en_el_aire_ += dt;
        }
    }
    virtual void aterriza(float velocidad) {
        suena("aterriza", 0, Mathf::clamp(velocidad / 8.0f, 0.25f, 1.0f) * 0.6f);
        if (velocidad > 11.0f) {  // una caida de verdad
            Golpe g;
            g.danio = (velocidad - 11.0f) * 9.0f;
            g.punto = sitio_;
            g.origen = sitio_;
            recibe(g);
        }
    }
    bool puedeSaltar() const { return en_el_aire_ < 0.12f && caida_ <= 0.01f; }
    void salta() {
        caida_ = std::sqrt(2.0f * gravedad * salto);
        suelo_ = false;
        en_el_aire_ = 1.0f;
        suena("ropa", 2, 0.5f);
    }

    // Un paso cada tantos metros, con el sonido del suelo que pisa.
    void pasos(float dt) {
        const float v = velocidad_.length();
        seOye_ = 0.0f;
        if (!suelo_ || v < 0.6f) {
            paso_ = std::max(paso_, 0.55f);
            return;
        }
        const bool corre = v > andar + 0.8f;
        seOye_ = de_cuclillas_ ? 1.5f : corre ? 11.0f : 4.5f;
        const float zancada = corre ? 1.25f : de_cuclillas_ ? 0.85f : 0.95f;
        paso_ += v * dt / zancada;
        if (paso_ < 1.0f) return;
        paso_ -= 1.0f;
        pie_ = -pie_;
        RaycastHit h;
        if (!rayo(sitio_ + Vec3{0, 0.3f, 0}, Vec3::down(), 0.9f, &h, kSolido)) return;
        const FichaSuperficie& f = ficha(superficieDe(h.entity));
        suena(f.paso, f.pasos, sitio_ + derecha() * (0.12f * pie_), corre ? 0.55f : de_cuclillas_ ? 0.14f : 0.32f);
        if (corre && azarEntero(2) == 0) suena("ropa", 2, 0.22f);
    }

    void reponte(float dt) {
        sin_dano_ += dt;
        if (vivo() && sin_dano_ > 5.0f && vida_ < seRepone) vida_ = std::min(vida_ + 8.0f * dt, seRepone.get());
        if (vivo() && vida_ < 30.0f) {
            latido_ -= dt;
            if (latido_ <= 0.0f) {
                latido_ = Mathf::lerp(0.75f, 1.1f, vida_ / 30.0f);
                suena("latido", 0, 0.7f);
            }
        }
    }

    // Los numeros del arma en la interfaz (solo cuando cambian).
    void cuentaBalas(bool todo = false) {
        if (!mundo.marcador || armas_.empty()) return;
        const Arma& a = armas_[static_cast<std::size_t>(arma_)];
        if (todo) mundo.marcador->arma(a.ficha->nombre, a.ficha->icono, a.automatica);
        const int firma = a.balas * 1000 + a.reserva;
        if (todo || firma != firma_) mundo.marcador->municion(a.balas, a.ficha->cargador, a.reserva);
        firma_ = firma;
    }

    std::vector<Arma> armas_;
    int arma_ = 0;
    Vec3 sitio_, velocidad_;
    float yaw_ = 0.0f, pitch_ = 0.0f, ojos_ = 1.66f;
    float caida_ = 0.0f, en_el_aire_ = 0.0f;
    bool suelo_ = true, de_cuclillas_ = false, vulnerable_ = true, inmune_ = false, obedece_ = true;
    float vida_ = 100.0f, sin_dano_ = 100.0f, latido_ = 0.0f;
    float sensibilidad_ = 1.0f;
    bool invertir_ = false;
    Muelle golpeCamara_{{}, {}, 130.0f, 15.0f};
    float seOye_ = 0.0f;

private:
    float paso_ = 0.5f, pie_ = 1.0f, silbo_ = -1.0f, mando_mira_ = 0.0f;
    bool cuclillas_fijas_ = false, ctrl_antes_ = false, hay_mando_ = false, gatillo_antes_ = false;
    int firma_ = -1;

protected:
    void levantate() { cuclillas_fijas_ = false; }
};

}  // namespace juego
