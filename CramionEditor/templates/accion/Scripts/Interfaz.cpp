// La interfaz del combate (objeto "HUD"): vida, municion, mira que se abre,
// marca de impacto, de donde viene el dano, objetivo con sus marcas en el
// mundo, avisos y carteles. No decide nada: los demas scripts le dicen que
// pintar (mundo.marcador) y ella anima y coloca.
#include "Comun.h"

#include <cstdio>

using namespace cramion;
using namespace juego;

class Interfaz : public Script, public Marcador {
public:
    static constexpr int kExecutionOrder = 100;  // despues de la camara

    void awake() override {
        mundo.marcador = this;
        const auto busca = [this](const char* n) { return entity().find(n).asEntity(); };
        cuerpo_ = busca("Combate");
        mira_ = busca("Mira");
        const char* rayas[4] = {"Mira izquierda", "Mira derecha", "Mira arriba", "Mira abajo"};
        for (int i = 0; i < 4; ++i) raya_[i] = busca(rayas[i]);
        tapada_ = busca("Mira tapada");
        golpe_ = busca("Golpe");
        for (int i = 0; i < 4; ++i) dano_[i].e = busca(("Dano " + std::to_string(i + 1)).c_str());
        vineta_ = busca("Vineta");
        vida_num_ = busca("Vida numero");
        vida_barra_ = busca("Vida barra");
        vida_barra_atras_ = busca("Vida barra perdida");
        balas_num_ = busca("Balas");
        reserva_num_ = busca("Reserva");
        arma_nombre_ = busca("Arma nombre");
        arma_icono_ = busca("Arma icono");
        arma_modo_ = busca("Arma modo");
        objetivo_ = busca("Objetivo texto");
        objetivo_grupo_ = busca("Objetivo");
        for (int i = 0; i < 4; ++i) {
            marca_[i] = busca(("Marca " + std::to_string(i + 1)).c_str());
            marca_texto_[i] = busca(("Marca texto " + std::to_string(i + 1)).c_str());
        }
        aviso_ = busca("Aviso");
        aviso_tecla_ = busca("Aviso tecla");
        aviso_texto_ = busca("Aviso texto");
        aviso_aro_ = busca("Aviso aro");
        cartel_ = busca("Cartel");
        cartel_titulo_ = busca("Cartel titulo");
        cartel_texto_ = busca("Cartel texto");
        ojo_ = busca("Alerta");
        ojo_llena_ = busca("Alerta llena");
        telon_e_ = busca("Telon");
        golpe_.set("alpha", 0.0f);
        cartel_.set("groupAlpha", 0.0f);
        aviso_.setActive(false);
        ojo_.setActive(false);
        tapada_.setActive(false);
        for (Dano& d : dano_) d.e.set("alpha", 0.0f);
        for (const Entity& m : marca_) m.setActive(false);
    }
    void onDestroy() override {
        if (mundo.marcador == this) mundo.marcador = nullptr;
    }

    // --- Marcador ---
    void vida(float v) override { quiere_vida_ = v; }
    void arma(const char* nombre, const char* icono, bool automatica) override {
        arma_nombre_.set("text", nombre);
        arma_icono_.set("texture", std::string("Interfaz/") + icono + ".png");
        arma_modo_.set("text", automatica ? "AUTO" : "TIRO A TIRO");
    }
    void municion(int balas, int cargador, int reserva) override {
        balas_num_.set("text", std::to_string(balas));
        reserva_num_.set("text", "/ " + std::to_string(reserva));
        pocas_ = balas * 4 <= cargador;
        balas_num_.set("color", balas == 0 ? Vec3{0.95f, 0.22f, 0.16f} : pocas_ ? Vec3{1.0f, 0.66f, 0.24f} : Vec3{1, 1, 1});
        late_ = 1.0f;
    }
    void mira(float apertura, float opacidad, bool tapada) override {
        apertura_ = apertura;
        opacidad_ = opacidad;
        quiere_tapada_ = tapada;
    }
    void acierto(bool cabeza, bool muerto) override {
        golpe_t_ = 1.0f;
        golpe_muerte_ = muerto;
        golpe_.set("color", muerto ? Vec3{1.0f, 0.20f, 0.14f} : cabeza ? Vec3{1.0f, 0.78f, 0.30f} : Vec3{1, 1, 1});
        suena(muerto ? "baja" : cabeza ? "golpe_cabeza" : "golpe", 0, muerto ? 0.55f : 0.5f, "UI");
    }
    void herida(const Vec3& desde) override {
        // La misma direccion no gasta otro arco.
        Dano* d = &dano_[0];
        for (Dano& x : dano_) {
            if (x.t > 0.0f && Vec3::distance(x.desde, desde) < 3.0f) {
                d = &x;
                break;
            }
            if (x.t < d->t) d = &x;
        }
        d->t = 1.0f;
        d->desde = desde;
        roja_ = std::min(roja_ + 0.45f, 0.9f);
    }
    void sospecha(float cuanto, const Vec3& desde) override {
        if (cuanto < sospecha_ && sospecha_t_ > 0.15f) return;
        sospecha_ = cuanto;
        sospecha_de_ = desde;
        sospecha_t_ = cuanto >= 1.0f ? 1.1f : 0.35f;
    }
    void aviso(const std::string& tecla, const std::string& texto, float progreso) override {
        if (texto.empty() != aviso_vacio_) {
            aviso_vacio_ = texto.empty();
            aviso_.setActive(!aviso_vacio_);
        }
        if (aviso_vacio_) return;
        if (texto != aviso_puesto_) {
            aviso_puesto_ = texto;
            aviso_texto_.set("text", texto);
            aviso_tecla_.set("text", tecla);
        }
        if (std::fabs(progreso - aviso_progreso_) > 0.004f) {
            aviso_progreso_ = progreso;
            aviso_aro_.set("fillAmount", progreso);
        }
    }
    void objetivo(const std::string& texto) override {
        objetivo_.set("text", texto);
        objetivo_t_ = 0.0f;
    }
    void marcas(const std::vector<Vec3>& sitios) override { sitios_ = sitios; }
    void cartel(const std::string& titulo, const std::string& texto, float segundos) override {
        cartel_titulo_.set("text", titulo);
        cartel_texto_.set("text", texto);
        cartel_queda_ = segundos;
    }
    void ver(bool si) override { cuerpo_ve_ = si; }
    void telon(float opacidad, float segundos) override {
        telon_meta_ = opacidad;
        telon_ritmo_ = segundos > 0.0f ? 1.0f / segundos : 1000.0f;
    }

    void lateUpdate(float) override {
        const float dt = std::min(Time::unscaledDeltaTime(), 0.1f);
        // Tamano de la pantalla en unidades de la interfaz (de vez en cuando).
        medida_ -= dt;
        if (medida_ <= 0.0f) {
            medida_ = 0.5f;
            const float k = std::max(UI::scale(entity()).asFloat(1.0f), 0.01f);
            ancho_ = Screen::width().asFloat(1920.0f) / k;
            alto_ = Screen::height().asFloat(1080.0f) / k;
        }
        pon(cuerpo_, "groupAlpha", ve_ = Mathf::moveTowards(ve_, cuerpo_ve_ ? 1.0f : 0.0f, dt * 4.0f), puesto_cuerpo_);

        // Mira
        const float hueco = 5.0f + apertura_;
        pon(mira_, "groupAlpha", hacia(puesto_mira_, opacidad_ * 0.92f, 22.0f, dt), puesto_mira_);
        if (std::fabs(hueco - hueco_) > 0.15f) {
            hueco_ = hacia(hueco_, hueco, 30.0f, dt);
            raya_[0].set("uiPosition", Vec3{-hueco_, 0, 0});
            raya_[1].set("uiPosition", Vec3{hueco_, 0, 0});
            raya_[2].set("uiPosition", Vec3{0, -hueco_, 0});
            raya_[3].set("uiPosition", Vec3{0, hueco_, 0});
        }
        if (quiere_tapada_ != ve_tapada_) tapada_.setActive(ve_tapada_ = quiere_tapada_);

        // Marca de impacto
        if (golpe_t_ > 0.0f) {
            golpe_t_ = std::max(0.0f, golpe_t_ - dt * (golpe_muerte_ ? 2.2f : 4.5f));
            golpe_.set("alpha", std::min(1.0f, golpe_t_ * 2.0f));
            const float s = 1.0f + 0.45f * golpe_t_ * golpe_t_ + (golpe_muerte_ ? 0.25f : 0.0f);
            golpe_.set("uiScale", s);
        }

        // De donde viene el dano: un arco que gira contigo.
        for (Dano& d : dano_) {
            if (d.t <= 0.0f) continue;
            d.t = std::max(0.0f, d.t - dt * 0.75f);
            d.e.set("alpha", std::min(1.0f, d.t * 1.8f) * 0.85f);
            d.e.set("uiRotation", -angulo(d.desde));
        }
        roja_ = std::max(0.0f, roja_ - dt * 0.55f);
        const float mal = Mathf::clamp01((34.0f - vida_) / 34.0f);
        pulso_ += dt * 5.2f;
        pon(vineta_, "alpha", std::min(0.95f, roja_ + mal * (0.42f + 0.12f * std::sin(pulso_))), puesto_vineta_);

        // Vida: el numero al momento y detras la barra que se vacia despacio.
        vida_ = quiere_vida_;
        const int n = static_cast<int>(std::ceil(vida_));
        if (n != puesto_vida_) {
            puesto_vida_ = n;
            vida_num_.set("text", std::to_string(n));
            vida_num_.set("color", n <= 30 ? Vec3{0.95f, 0.26f, 0.18f} : Vec3{1, 1, 1});
            vida_barra_.set("fillAmount", vida_ / 100.0f);
            vida_barra_.set("color", n <= 30 ? Vec3{0.92f, 0.22f, 0.16f} : Vec3{0.93f, 0.95f, 0.96f});
        }
        pon(vida_barra_atras_, "fillAmount", puesto_atras_ < vida_ / 100.0f ? vida_ / 100.0f : hacia(puesto_atras_, vida_ / 100.0f, 2.5f, dt), puesto_atras_);

        // El numero de balas da un salto al cambiar.
        if (late_ > 0.0f) {
            late_ = std::max(0.0f, late_ - dt * 9.0f);
            balas_num_.set("uiScale", 1.0f + 0.10f * late_);
        }

        // Sospecha de un enemigo.
        if (sospecha_t_ > 0.0f) {
            sospecha_t_ -= dt;
            if (!ve_ojo_) ojo_.setActive(ve_ojo_ = true);
            const float a = angulo(sospecha_de_) * Mathf::deg2rad;
            ojo_.set("uiPosition", Vec3{std::sin(a) * 165.0f, -std::cos(a) * 165.0f, 0});
            ojo_llena_.set("fillAmount", sospecha_);
            ojo_llena_.set("color", sospecha_ >= 1.0f ? Vec3{1.0f, 0.24f, 0.16f} : Vec3{1.0f, 0.80f, 0.32f});
        } else if (ve_ojo_) {
            ojo_.setActive(ve_ojo_ = false);
            sospecha_ = 0.0f;
        }

        // Cartel y objetivo
        cartel_queda_ -= dt;
        pon(cartel_, "groupAlpha", Mathf::moveTowards(puesto_cartel_, cartel_queda_ > 0.0f ? 1.0f : 0.0f, dt * 2.6f), puesto_cartel_);
        if (objetivo_t_ < 1.0f) {
            objetivo_t_ = std::min(1.0f, objetivo_t_ + dt * 2.0f);
            const float t = 1.0f - (1.0f - objetivo_t_) * (1.0f - objetivo_t_);
            objetivo_grupo_.set("groupAlpha", t);
            objetivo_grupo_.set("uiPosition", Vec3{56.0f - 40.0f * (1.0f - t), 52.0f, 0});
        }
        pon(telon_e_, "alpha", Mathf::moveTowards(puesto_telon_, telon_meta_, dt * telon_ritmo_), puesto_telon_);
        colocaMarcas();
    }

private:
    struct Dano {
        Entity e;
        Vec3 desde;
        float t = 0.0f;
    };

    // Solo se manda lo que cambia.
    static void pon(const Entity& e, const char* campo, float v, float& puesto) {
        if (std::fabs(v - puesto) < 0.002f && !(v != puesto && (v == 0.0f || v == 1.0f))) return;
        puesto = v;
        e.set(campo, v);
    }
    // Grados a la derecha de donde se mira.
    static float angulo(const Vec3& punto) {
        const Camara& c = mundo.camara;
        Vec3 d = punto - c.sitio;
        const Vec3 f = Vec3{c.adelante.x, 0, c.adelante.z}.normalized(), r = Vec3{c.derecha.x, 0, c.derecha.z}.normalized();
        return std::atan2(Vec3::dot(d, r), Vec3::dot(d, f)) * Mathf::rad2deg;
    }

    // Las marcas del objetivo: donde se ve en la pantalla o, si queda fuera, en el borde.
    void colocaMarcas() {
        const Camara& c = mundo.camara;
        const float medio = alto_ * 0.5f;
        const float k = medio / std::tan(c.fov * 0.5f * Mathf::deg2rad);
        for (int i = 0; i < 4; ++i) {
            const bool hay = i < static_cast<int>(sitios_.size());
            if (hay != ve_marca_[i]) marca_[i].setActive(ve_marca_[i] = hay);
            if (!hay) continue;
            const Vec3 d = sitios_[static_cast<std::size_t>(i)] - c.sitio;
            const float z = Vec3::dot(d, c.adelante);
            float x = Vec3::dot(d, c.derecha), y = -Vec3::dot(d, c.arriba);
            if (z > 0.1f) {
                x *= k / z;
                y *= k / z;
            }
            const float bx = ancho_ * 0.5f - 90.0f, by = medio - 110.0f;
            const float fuera = std::max(std::fabs(x) / bx, std::fabs(y) / by);
            if (z <= 0.1f || fuera > 1.0f) {
                const float l = std::max(fuera, 1e-3f);
                x /= l;
                y /= l;
            }
            // Cerca del centro no estorba para apuntar.
            const float centro = std::sqrt(x * x + y * y);
            marca_[i].set("uiPosition", Vec3{x, y, 0});
            marca_[i].set("groupAlpha", Mathf::lerp(0.35f, 0.95f, Mathf::inverseLerp(60.0f, 220.0f, centro)));
            const int metros = static_cast<int>(d.length() + 0.5f);
            if (metros != metros_[i]) {
                metros_[i] = metros;
                marca_texto_[i].set("text", std::to_string(metros) + " m");
            }
        }
    }

    Entity cuerpo_, mira_, raya_[4], tapada_, golpe_, vineta_, vida_num_, vida_barra_, vida_barra_atras_, balas_num_, reserva_num_;
    Entity arma_nombre_, arma_icono_, arma_modo_, objetivo_, objetivo_grupo_, marca_[4], marca_texto_[4];
    Entity aviso_, aviso_tecla_, aviso_texto_, aviso_aro_, cartel_, cartel_titulo_, cartel_texto_, ojo_, ojo_llena_, telon_e_;
    Dano dano_[4];
    std::vector<Vec3> sitios_;
    std::string aviso_puesto_;
    Vec3 sospecha_de_;
    int metros_[4] = {-1, -1, -1, -1};
    int puesto_vida_ = -1;
    float vida_ = 100.0f, quiere_vida_ = 100.0f, puesto_atras_ = 1.0f, roja_ = 0.0f, pulso_ = 0.0f, puesto_vineta_ = -1.0f;
    float apertura_ = 20.0f, hueco_ = -1.0f, opacidad_ = 0.0f, puesto_mira_ = 0.0f, golpe_t_ = 0.0f, late_ = 0.0f;
    float sospecha_ = 0.0f, sospecha_t_ = 0.0f, aviso_progreso_ = -1.0f, cartel_queda_ = 0.0f, puesto_cartel_ = 0.0f, objetivo_t_ = 1.0f;
    float ancho_ = 1920.0f, alto_ = 1080.0f, medida_ = 0.0f, ve_ = 0.0f, puesto_cuerpo_ = -1.0f;
    float telon_meta_ = 0.0f, telon_ritmo_ = 1.0f, puesto_telon_ = 1.0f;
    bool pocas_ = false, golpe_muerte_ = false, aviso_vacio_ = true, ve_ojo_ = false, cuerpo_ve_ = true, quiere_tapada_ = false, ve_tapada_ = false;
    bool ve_marca_[4] = {};
};

CRAMION_SCRIPT(Interfaz)
