// El jugador en tercera persona.
//
// Jerarquia:
//   Jugador (Character Controller, este script)
//     Cuerpo                    el soldado: Animator, IK de pies y mano izquierda
//       Fusil                   en el hueso de la mano derecha
//         Boca                  fogonazo y su luz
//   Main Camera                 suelta: la lleva `camara()` al hombro
//
// Piernas y torso van por separado: las piernas mezclan los clips con la
// velocidad real en los ejes del cuerpo; el torso se inclina hacia donde se
// apunta (tres vertebras) y recarga en su propia capa del Animator.
//
// La bala va del hombro al punto que marca la mira. Si algo lo tapa entre medias
// (una esquina, el borde de la cobertura), la interfaz lo avisa con una cruz.
//
// WASD moverse, Mayus correr, Ctrl (mantener) o C agacharse, Espacio saltar, Alt
// izquierdo voltereta, clic izquierdo disparar, derecho apuntar, Q cambiar de
// hombro, F cubrirse, R recargar, B modo de fuego, E usar.
#include "Jugador.h"

using namespace cramion;
using namespace juego;

class JugadorTps : public JugadorBase {
public:
    Property<float> distancia{this, "distancia", 2.45f, Range(1, 6), Header("Camara"), Tooltip("Metros por detras del hombro")};
    Property<float> distanciaMira{this, "distanciaMira", 1.20f, Range(0.5, 4)};
    Property<float> hombro{this, "hombro", 0.46f, Range(0, 1.2), Tooltip("Cuanto se aparta a un lado")};
    Property<float> fov{this, "fov", 56.0f, Range(35, 100), Tooltip("Campo de vision vertical (grados)")};
    Property<float> fovMira{this, "fovMira", 40.0f, Range(15, 90)};

    void awake() override {
        JugadorBase::awake();
        armas_.resize(1);
        armas_[0].prepara(fusil());
        cuerpo_ = Scene::find("Cuerpo");
        camara_ = Scene::find("Main Camera");
        fusil_ = cuerpo_.find("Fusil").asEntity();
        boca_ = cuerpo_.find("Boca").asEntity();
        luz_ = cuerpo_.find("Luz").asEntity();
        for (int k = 0; k < 3; ++k) fogonazo_[k] = cuerpo_.find("Fogonazo " + std::to_string(k + 1)).asEntity();
        cuerpo_yaw_ = yaw_;
        alto_ = sitio_.y;
        retroceso_.dureza = 220.0f;
        retroceso_.freno = 19.0f;
    }

    void start() override {
        Input::lockCursor(true);
        apagaFogonazo();
        postura("Libre", 0.0f);
        cuentaBalas(true);
        camara(0.0f);
        cuerpo(0.0f);
    }

    void update(float dt) override {
        const Mandos m = leeMandos(dt);
        if (dt <= 0.0f) return;  // en pausa
        if (!vivo()) {
            caido(dt);
            return;
        }
        giraVista(m);
        cubrete(m, dt);
        mueve(m, dt);
        arma(m, dt);
        reponte(dt);
        cuerpo(dt);
        camara(dt);
        if (mundo.marcador) mundo.marcador->vida(vida_);
    }

    // A cubierto se le ve menos y no asoma la cabeza.
    float seVe() const override { return puesto_ != nullptr && !asoma_ ? 0.3f : JugadorBase::seVe(); }

private:
    static constexpr float kVoltereta = 1.12f;  // segundos (el clip va a 1.3x)

    // --- Mirar -------------------------------------------------------------------
    void giraVista(const Mandos& m) {
        const float lento = Mathf::lerp(1.0f, 0.60f, apunta_);
        yaw_ += m.mirar.x * lento;
        pitch_ = Mathf::clamp(pitch_ + m.mirar.y * lento, -68.0f, 72.0f);
        if (m.hombro) lado_ = -lado_;
    }

    // --- Cubrirse ----------------------------------------------------------------
    // Se pega al sitio de cobertura mas cercano (los de Cobertura.cpp, los mismos
    // que usan los enemigos). Apuntando se asoma: por encima si es bajo, por el
    // lado libre si es alto.
    void cubrete(const Mandos& m, float dt) {
        if (m.cubrirse) {
            if (puesto_ != nullptr) sueltate();
            else buscaPuesto();
        }
        if (puesto_ == nullptr) return;
        aparta_ = m.mover.y < -0.5f ? aparta_ + dt : 0.0f;
        if (aparta_ > 0.22f || m.saltar || m.voltereta || (m.correr && m.mover.sqrLength() > 0.2f)) {
            sueltate();
            return;
        }
        asoma_ = (m.apuntar || dispara_queda_ > 0.35f || m.disparar) && armas_[0].fase == FaseArma::Lista;
        // De lado a lado, sin salirse.
        const Vec3 a_lo_largo = Vec3::cross(puesto_->peligro, Vec3::up()).normalized();
        if (!asoma_) {
            const float mueve = m.mover.x * Vec3::dot(derecha(), a_lo_largo);
            corre_puesto_ = Mathf::clamp(corre_puesto_ + mueve * 1.3f * dt, puesto_->alto ? -0.25f : -0.7f, puesto_->alto ? 0.25f : 0.7f);
        }
        meta_ = puesto_->sitio + a_lo_largo * (asoma_ && puesto_->alto ? lado_libre_ * 0.92f : corre_puesto_);
    }
    void buscaPuesto() {
        Puesto* mejor = nullptr;
        float nota = 2.3f;
        for (Puesto* p : mundo.puestos) {
            if (p->ocupa != nullptr || std::fabs(p->sitio.y - sitio_.y) > 0.9f) continue;
            const float lejos = Vec3::distance(p->sitio, sitio_);
            const float n = lejos + (1.0f - Vec3::dot(p->peligro, adelante())) * 0.6f;
            if (lejos < 2.2f && n < nota) {
                nota = n;
                mejor = p;
            }
        }
        if (mejor == nullptr) return;
        puesto_ = mejor;
        puesto_->ocupa = this;
        corre_puesto_ = 0.0f;
        asoma_ = false;
        aparta_ = 0.0f;
        lado_libre_ = 1.0f;
        if (mejor->alto) {  // por que esquina se ve al otro lado
            const Vec3 a_lo_largo = Vec3::cross(mejor->peligro, Vec3::up()).normalized();
            for (const float s : {1.0f, -1.0f}) {
                if (rayo(mejor->sitio + a_lo_largo * (0.92f * s) + Vec3{0, 1.3f, 0}, mejor->peligro, 2.6f, nullptr, kSolido)) continue;
                lado_libre_ = s;
                break;
            }
            lado_ = lado_libre_ * (Vec3::dot(a_lo_largo, derecha()) >= 0.0f ? 1.0f : -1.0f);
        }
        suena("ropa", 2, 0.5f);
    }
    void sueltate() {
        if (puesto_ == nullptr) return;
        puesto_->ocupa = nullptr;
        puesto_ = nullptr;
        asoma_ = false;
    }

    // --- Moverse -----------------------------------------------------------------
    void mueve(const Mandos& m, float dt) {
        Vec3 quiere = Vec3::clampLength(derecha() * m.mover.x + adelante() * m.mover.y, 1.0f);

        if (rueda_ > 0.0f) {
            rueda_ -= dt;
            const float t = 1.0f - rueda_ / kVoltereta;
            marcha_ = rumbo_rueda_ * (Mathf::lerp(5.0f, 1.6f, escalon(0.55f, 1.0f, t)) * escalon(0.0f, 0.12f, t + 0.06f));
            vulnerable_ = t > 0.45f;
            muevete(marcha_, dt);
            if (rueda_ <= 0.0f) vulnerable_ = true;
            return;
        }
        if (m.voltereta && suelo_ && arma().fase != FaseArma::Recarga) {
            sueltate();
            rumbo_rueda_ = quiere.sqrLength() > 0.05f ? quiere.normalized() : Vec3{-std::sin(cuerpo_yaw_ * Mathf::deg2rad), 0.0f, -std::cos(cuerpo_yaw_ * Mathf::deg2rad)};
            rueda_ = kVoltereta;
            agacha(true);
            suena("desliza", 0, 0.55f);
            suena("ropa", 2, 0.7f);
            return;
        }

        const bool escondido = puesto_ != nullptr && !(asoma_ || puesto_->alto);
        agacha(m.agachar || escondido || (puesto_ != nullptr && !asoma_));
        const bool corriendo = m.correr && quiere.sqrLength() > 0.1f && !de_cuclillas_ && !m.apuntar && dispara_queda_ <= 0.0f && arma().fase != FaseArma::Recarga;
        corre_ = hacia(corre_, corriendo && suelo_ ? 1.0f : 0.0f, 9.0f, dt);
        if (puesto_ != nullptr) {
            Vec3 d = meta_ - sitio_;
            d.y = 0.0f;
            marcha_ = Vec3::clampLength(d * 9.0f, 3.2f);
        } else {
            const bool encara = m.apuntar || dispara_queda_ > 0.0f;
            const float tope = de_cuclillas_ ? agachado.get() : corriendo ? correr.get() : encara ? 1.9f : andar.get();
            marcha_ = hacia(marcha_, quiere * tope, suelo_ ? (quiere.sqrLength() > 0.01f ? 8.5f : 11.0f) : 1.6f, dt);
        }
        if (m.saltar && puedeSaltar() && puesto_ == nullptr && !techo()) {
            levantate();
            salta();
            postura("SaltoSube", 0.07f);
            salto_ = 0.0f;
        }
        muevete(marcha_, dt);
        pasos(dt);
        cae_ -= dt;
    }
    void agacha(bool si) {
        if (si != pidio_agachado_) {
            entity().setCrouch(si);
            pidio_agachado_ = si;
            if (rueda_ <= 0.0f) suena("ropa", 2, 0.4f);
        }
        if (si) de_cuclillas_ = true;
        else if (de_cuclillas_) de_cuclillas_ = entity().isCrouching().asBool();
    }
    bool techo() { return de_cuclillas_ && rayo(sitio_ + Vec3{0, 1.0f, 0}, Vec3::up(), 0.95f, nullptr, kSolido); }
    void aterriza(float v) override {
        JugadorBase::aterriza(v);
        golpeCamara_.empuja(Vec3{-v * 5.0f, 0.0f, azar(-6.0f, 6.0f)});
        cae_ = v > 4.5f ? 0.34f : 0.0f;
    }

    // --- El fusil ------------------------------------------------------------------
    Arma& arma() { return armas_[0]; }
    void arma(const Mandos& m, float dt) {
        Arma& a = arma();
        switch (a.avanza(dt)) {
            case SucesoArma::SaleCargador:
                suena("cargador_fuera", 0, sitio_ + Vec3{0, 1.2f, 0}, 0.85f);
                invoke([this] { suena("cargador_suelo", 0, sitio_, 0.5f); }, 0.55f);
                break;
            case SucesoArma::EntraCargador: suena("cargador_dentro", 0, sitio_ + Vec3{0, 1.2f, 0}, 0.9f); break;
            case SucesoArma::Cierra: suena(a.ficha->cierre, 0, sitio_ + Vec3{0, 1.2f, 0}, 0.95f); break;
            default: break;
        }
        if (m.modo) {
            a.automatica = !a.automatica;
            suena("seco", 0, 0.5f);
            cuentaBalas(true);
        }
        if (m.recargar && a.puedeRecargar() && rueda_ <= 0.0f) recarga();

        const bool puede = rueda_ <= 0.0f && (puesto_ == nullptr || asoma_);
        const bool quiere_mira = m.apuntar && puede && a.fase != FaseArma::Recarga;
        if (quiere_mira && !apuntaba_) suena("apuntar", 0, 0.7f);
        apuntaba_ = quiere_mira;
        apunta_ = Mathf::moveTowards(apunta_, quiere_mira ? 1.0f : 0.0f, dt / 0.22f);
        dispara_queda_ -= dt;

        if (m.disparar_pulsa) clic_ = 0.15f;
        clic_ -= dt;
        const bool gatillo = a.automatica ? m.disparar : clic_ > 0.0f;
        if (gatillo && puede) {
            if (a.puedeTirar()) {
                // Desde la cadera, primero se encara: el cuerpo mira hacia la mira.
                dispara_queda_ = 0.9f;
                if (encara_ > 0.75f) {
                    clic_ = 0.0f;
                    tira();
                }
            } else if (a.balas == 0 && a.fase == FaseArma::Lista && a.espera <= 0.0f) {
                if (a.puedeRecargar()) recarga();
                else if (clic_ > 0.0f) suena("seco", 0, 0.7f);
                clic_ = 0.0f;
            }
        }
        cuentaBalas();

        const float abierta = std::tan(grados() * Mathf::deg2rad) / std::tan(fov_ * 0.5f * Mathf::deg2rad) * 540.0f;
        const bool atento = apunta_ > 0.05f || dispara_queda_ > 0.0f;
        if (mundo.marcador) mundo.marcador->mira(abierta, (atento ? 1.0f : 0.45f) * (1.0f - corre_) * (rueda_ > 0.0f ? 0.0f : 1.0f), tapada_ && atento);
    }
    float grados() { return arma().dispersion(apunta_ * 0.82f, Mathf::clamp01(velocidad_.length() / andar), de_cuclillas_, !suelo_); }
    void recarga() {
        Arma& a = arma();
        a.empieza(FaseArma::Recarga);
        cuerpo_.crossFadeLayer("Torso", a.vacia ? "RecargaVacia" : "Recarga", 0.12f);
        suena("ropa", 2, 0.4f);
    }

    Vec3 hombroArma() const {
        const float h = de_cuclillas_ && !(puesto_ != nullptr && asoma_) ? 1.02f : 1.44f;
        return sitio_ + Vec3{0, h, 0} + derecha() * (0.16f * lado_);
    }
    // Lo que hay bajo la mira, mas alla del personaje.
    Vec3 apuntado(const Vec3& direccion) const {
        const Camara& c = mundo.camara;
        const float hasta = std::max(Vec3::dot(sitio_ + Vec3{0, ojos_, 0} - c.sitio, direccion), 0.0f) + 0.35f;
        const Vec3 desde = c.sitio + direccion * hasta;
        RaycastHit h;
        return rayo(desde, direccion, 160.0f, &h, ~(kDecorado | capa(kJugador))) ? h.point : desde + direccion * 160.0f;
    }

    void tira() {
        Arma& a = arma();
        const FichaArma& f = *a.ficha;
        const Camara& c = mundo.camara;
        const Vec3 punto = apuntado(enCono(c.adelante, grados()));
        a.gasta();
        Bala b;
        b.origen = hombroArma();
        const Vec3 d = punto - b.origen;
        b.direccion = d.length() > 0.7f ? d.normalized() : c.adelante;
        b.boca = boca();
        b.danio = f.danio;
        b.pierde_desde = f.pierde_desde;
        b.pierde_hasta = f.pierde_hasta;
        b.del_jugador = true;
        const Tiro t = dispara(b);
        if (t.dio && mundo.marcador) mundo.marcador->acierto(t.cabeza, t.muerto);
        if (mundo.arbitro) mundo.arbitro->tiro(t.dio);
        ruido(sitio_, f.oyen);
        seOye_ = f.oyen;

        suena(f.disparo, f.disparos, b.boca, 1.0f);
        apagaFogonazo();
        const Entity& llama = fogonazo_[azarEntero(3)];
        llama.setActive(true);
        llama.setRotation(Vec3{0.0f, 0.0f, azar(0.0f, 360.0f)});
        luz_.setActive(true);
        fogonazo_queda_ = 0.042f;
        if (mundo.efectos) {
            const Vec3 alza = fusil_.up(), lado = fusil_.right();
            mundo.efectos->humo(b.boca, c.adelante * 1.5f + velocidad_, 0.8f);
            mundo.efectos->vaina(fusil_.position() + alza * 0.03f + lado * 0.05f, lado * azar(1.6f, 2.4f) + Vec3{0, azar(1.2f, 2.0f), 0} + velocidad_, true);
        }
        const float firme = Mathf::lerp(1.0f, 0.75f, apunta_) * (de_cuclillas_ ? 0.8f : 1.0f);
        const float sube = f.sube * firme * azar(0.8f, 1.2f), lado = f.lado * firme * azar(-1.0f, 1.0f);
        pitch_ = std::min(pitch_ + sube * 0.5f, 72.0f);
        yaw_ += lado * 0.55f;
        golpeCamara_.empuja(Vec3{sube * 20.0f, lado * 14.0f, azar(-1.0f, 1.0f) * 7.0f * firme});
        retroceso_.empuja(Vec3{38.0f * firme, azar(-16.0f, 16.0f), 0.0f});
        Input::setGamepadVibration(0.35f, 0.6f, 0.06f);
    }
    Vec3 boca() const {
        const Vec3 p = boca_.position();
        if (p.y - sitio_.y > 0.4f && Vec3::distance(p, sitio_) < 2.5f) return p;
        return hombroArma() + (mundo.camara.adelante * 0.7f);
    }
    void apagaFogonazo() {
        for (const Entity& e : fogonazo_) e.setActive(false);
        luz_.setActive(false);
    }

    // --- El cuerpo -------------------------------------------------------------------
    void postura(const char* nombre, float fundido) {
        if (postura_ == nombre) return;
        postura_ = nombre;
        cuerpo_.crossFade(nombre, fundido, true);
    }
    static float rumbo(const Vec3& d) { return std::atan2(-d.x, -d.z) * Mathf::rad2deg; }

    void cuerpo(float dt) {
        if (fogonazo_queda_ > 0.0f) {
            fogonazo_queda_ -= dt;
            if (fogonazo_queda_ <= 0.0f) apagaFogonazo();
        }
        const float rapidez = velocidad_.length();
        const bool rodando = rueda_ > 0.0f;
        const bool atento = !rodando && (apunta_ > 0.02f || dispara_queda_ > 0.0f);
        const bool escondido = puesto_ != nullptr && !asoma_;

        // Hacia donde mira: a la mira si apunta o va agachado; si no, a donde va.
        if ((frame_++ % 3) == 0) {
            punto_ = apuntado(mundo.camara.adelante);
            const Vec3 h = hombroArma(), d = punto_ - h;
            RaycastHit r;
            const float largo = d.length();
            tapada_ = atento && largo > 1.2f && rayo(h, d / largo, largo - 0.6f, &r, kSolido);
        }
        float meta = cuerpo_yaw_, prisa = 10.0f;
        if (rodando) {
            meta = rumbo(rumbo_rueda_);
            prisa = 18.0f;
        } else if (atento) {
            const Vec3 d = punto_ - sitio_;
            meta = d.x * d.x + d.z * d.z > 4.0f ? rumbo(d) : yaw_;
            prisa = 16.0f;
        } else if (escondido) {
            meta = rumbo(puesto_->peligro);
        } else if (de_cuclillas_ && rapidez > 0.3f) {
            meta = yaw_;
        } else if (rapidez > 0.4f) {
            meta = rumbo(velocidad_);
            prisa = suelo_ ? 9.0f : 2.0f;
        }
        const float gira = Mathf::deltaAngle(cuerpo_yaw_, meta);
        const float tope = 620.0f * dt;
        cuerpo_yaw_ += Mathf::clamp(gira * (1.0f - std::exp(-prisa * dt)), -tope, tope);
        encara_ = atento ? 1.0f - Mathf::clamp01(std::fabs(Mathf::deltaAngle(cuerpo_yaw_, meta)) / 40.0f) : 0.0f;

        // El escalon de una acera no da un tiron.
        alto_ = suelo_ ? hacia(alto_, sitio_.y, 16.0f, dt) : sitio_.y;
        if (std::fabs(alto_ - sitio_.y) > 0.5f) alto_ = sitio_.y;
        cuerpo_.setLocalPosition(Vec3{0.0f, alto_ - sitio_.y, 0.0f});
        cuerpo_.setRotation(Vec3{0.0f, cuerpo_yaw_, 0.0f});

        // Que hacen las piernas.
        if (!suelo_ && en_el_aire_ > 0.15f) {
            salto_ += dt;
            if (postura_ != "SaltoSube") postura("SaltoAire", 0.18f);
        } else if (rodando) {
            postura("Voltereta", 0.08f);
        } else if (cae_ > 0.0f && rapidez < 1.0f) {
            postura("SaltoCae", 0.07f);
        } else if (escondido) {
            postura("Cubierto", 0.22f);
        } else if (de_cuclillas_) {
            postura(atento ? "AgachadoApuntar" : "Agachado", 0.18f);
        } else {
            postura(atento ? "Apuntar" : "Libre", 0.18f);
        }
        const Vec3 f{-std::sin(cuerpo_yaw_ * Mathf::deg2rad), 0.0f, -std::cos(cuerpo_yaw_ * Mathf::deg2rad)}, l{-f.z, 0.0f, f.x};
        lado_v_ = hacia(lado_v_, Vec3::dot(velocidad_, l), 14.0f, dt);
        frente_v_ = hacia(frente_v_, atento || de_cuclillas_ ? Vec3::dot(velocidad_, f) : rapidez, 14.0f, dt);
        cuerpo_.setAnimatorFloat("lado", lado_v_);
        cuerpo_.setAnimatorFloat("frente", frente_v_);

        // El torso apunta arriba y abajo; el resto se queda en las piernas.
        float sube = 0.0f;
        if (atento) {
            const Vec3 d = punto_ - (sitio_ + Vec3{0, de_cuclillas_ ? 1.02f : 1.44f, 0});
            const float plano = std::sqrt(d.x * d.x + d.z * d.z);
            sube = plano > 1.5f ? std::atan2(d.y, plano) * Mathf::rad2deg : pitch_;
        }
        cabeceo_ = hacia(cabeceo_, Mathf::clamp(sube, -52.0f, 56.0f), 14.0f, dt);
        retroceso_.avanza(dt);
        const Vec3 suma = retroceso_.valor * 0.30f;
        const float ladeo = Mathf::clamp(-Mathf::deltaAngle(rapidez > 0.6f ? rumbo(velocidad_) : cuerpo_yaw_, cuerpo_yaw_) * 0.10f, -8.0f, 8.0f) * (atento ? 0.0f : corre_);
        ladeo_ = hacia(ladeo_, ladeo, 7.0f, dt);
        const Vec3 parte{(cabeceo_ + suma.x) / 3.0f, suma.y / 3.0f, ladeo_ / 3.0f};
        if (parte.length() > 0.05f || movia_) {
            cuerpo_.setBoneRotation("Spine", parte);
            cuerpo_.setBoneRotation("Spine1", parte);
            cuerpo_.setBoneRotation("Spine2", parte);
        }
        movia_ = parte.length() > 0.05f;

        // Recargar: su capa, y la mano izquierda suelta el arma mientras.
        const bool recargando = arma().fase == FaseArma::Recarga && arma().falta() > 0.16f;
        const float capa = Mathf::moveTowards(capa_, recargando ? 1.0f : 0.0f, dt / 0.18f);
        const float mano = Mathf::moveTowards(mano_, recargando || rodando || (!suelo_ && en_el_aire_ > 0.2f) ? 0.0f : 1.0f, dt / 0.16f);
        if (capa != capa_ || dt <= 0.0f) cuerpo_.setLayerWeight("Torso", capa_ = capa);
        if (mano != mano_ || dt <= 0.0f) cuerpo_.setIKWeight("left_hand", mano_ = mano);
        const float pies = Mathf::moveTowards(pies_, rodando || !suelo_ ? 0.0f : 1.0f, dt / 0.15f);
        if (pies != pies_ || dt <= 0.0f) cuerpo_.setIKWeight("feet", pies_ = pies);
    }

    // --- La camara ---------------------------------------------------------------------
    // Al hombro y por detras. Cada tramo se comprueba con una esfera: nunca queda
    // al otro lado de una pared. Se acerca de golpe y vuelve despacio.
    void camara(float dt) {
        golpeCamara_.avanza(dt);
        const float suave = Mathf::smoothstep(0.0f, 1.0f, apunta_);
        const bool bajo = de_cuclillas_ && !(puesto_ != nullptr && asoma_);
        ojos_ = hacia(ojos_, rueda_ > 0.0f ? 0.95f : puesto_ != nullptr && !asoma_ && !puesto_->alto ? 0.80f : bajo ? 1.16f : 1.66f, 9.0f, dt);
        const float mira_alto = std::max(ojos_, 0.98f) - 0.06f;
        lado_v2_ = Mathf::moveTowards(lado_v2_, lado_, dt * 7.0f);

        const Vec3 vista{pitch_ + golpeCamara_.valor.x * 0.09f, golpeCamara_.valor.y * 0.09f, golpeCamara_.valor.z * 0.07f};
        const Quat q = Quat::angleAxis(yaw_, Vec3::up()) * Quat::euler(vista);
        const Vec3 atras = -(q * Vec3::forward());
        const Vec3 eje = Vec3{sitio_.x, alto_ + mira_alto, sitio_.z};
        const Vec3 a_un_lado = derecha() * ((escalon(-1.0f, 1.0f, lado_v2_) * 2.0f - 1.0f) * Mathf::lerp(hombro, hombro * 0.92f, suave));
        const Vec3 punto = eje + a_un_lado * tope(eje, a_un_lado, 0.17f);
        const float quiere = Mathf::lerp(distancia + corre_ * 0.35f, distanciaMira.get(), suave);
        const float cabe = quiere * tope(punto, atras * quiere, 0.17f);
        lejos_ = dt <= 0.0f || cabe < lejos_ ? cabe : hacia(lejos_, cabe, 6.0f, dt);
        // Un poco por encima cuando se mira hacia abajo: se ve el suelo por delante.
        const Vec3 sitio = punto + atras * lejos_;

        const float fov_quiere = Mathf::lerp(fov * (1.0f + 0.06f * corre_), fovMira.get(), suave);
        const float nuevo = dt > 0.0f ? hacia(fov_, fov_quiere, 14.0f, dt) : fov.get();
        if (std::fabs(nuevo - fov_) > 0.02f || dt <= 0.0f) camara_.setFloat("Camera", "fov", fov_ = nuevo);
        camara_.setPosition(sitio);
        camara_.setQuaternion(q);
        // Pegada al cuerpo, el personaje taparia la vista: solo queda su sombra.
        const bool tapa = lejos_ < 0.62f;
        if (tapa != oculto_) {
            oculto_ = tapa;
            for (const Entity& e : {cuerpo_, fusil_}) e.setComponent("MeshRenderer", Value{{"cast_shadows", tapa ? 2 : 1}});
        }

        Camara& c = mundo.camara;
        c.sitio = sitio;
        c.adelante = q * Vec3::forward();
        c.derecha = q * Vec3::right();
        c.arriba = q * Vec3::up();
        c.fov = fov_;
    }
    // Cuanto de `tramo` cabe (0..1) para una esfera que sale de `desde`.
    float tope(const Vec3& desde, const Vec3& tramo, float radio) const {
        const float largo = tramo.length();
        if (largo < 0.01f) return 1.0f;
        RaycastHit h;
        if (!Physics::sphereCast(desde, radio, tramo / largo, largo, &h, kSolido, Entity{}, Physics::QueryTriggers::Ignore)) return 1.0f;
        return Mathf::clamp01(std::max(h.distance - 0.02f, 0.0f) / largo);
    }

    // --- Caer ------------------------------------------------------------------------
    void muere(const Golpe& g) override {
        sueltate();
        apagaFogonazo();
        cuerpo_.setIKWeight("left_hand", 0.0f);
        cuerpo_.setIKWeight("feet", 0.0f);
        cuerpo_.setLayerWeight("Torso", 0.0f);
        cuerpo_.resetBones();
        entity().removeComponent("CharacterController");
        cuerpo_.set("ragdoll", true);
        const Entity c = cuerpo_;
        const Vec3 empuje = g.direccion * 45.0f + velocidad_ * 12.0f;
        invoke([c, empuje] { c.addRagdollForce(empuje, "Spine2"); }, 0.02f);
        suena("caida", 2, sitio_, 0.9f);
        if (mundo.marcador) mundo.marcador->vida(0.0f);
    }
    // La camara se aparta despacio y mira al cuerpo.
    void caido(float dt) {
        muerto_ += dt;
        const float t = Mathf::smoothstep(0.0f, 1.0f, muerto_ / 2.5f);
        const Vec3 centro = sitio_ + Vec3{0, Mathf::lerp(1.2f, 0.45f, t), 0};
        yaw_ += 5.0f * dt;
        pitch_ = Mathf::lerp(pitch_, -26.0f, 1.0f - std::exp(-1.6f * dt));
        const Quat q = Quat::angleAxis(yaw_, Vec3::up()) * Quat::euler(Vec3{pitch_, 0.0f, 0.0f});
        const Vec3 atras = -(q * Vec3::forward());
        lejos_ = hacia(lejos_, 3.6f * tope(centro, atras * 3.6f, 0.2f), 2.0f, dt);
        camara_.setPosition(centro + atras * lejos_);
        camara_.setQuaternion(q);
        mundo.camara.sitio = centro + atras * lejos_;
        mundo.camara.adelante = -atras;
    }

    Entity cuerpo_, camara_, fusil_, boca_, luz_, fogonazo_[3];
    std::string postura_;
    Vec3 marcha_, rumbo_rueda_, punto_, meta_;
    Puesto* puesto_ = nullptr;
    Muelle retroceso_;
    bool pidio_agachado_ = false, apuntaba_ = false, asoma_ = false, movia_ = false, tapada_ = false, oculto_ = false;
    float cuerpo_yaw_ = 0.0f, alto_ = 0.0f, corre_ = 0.0f, apunta_ = 0.0f, encara_ = 0.0f, dispara_queda_ = 0.0f, clic_ = 0.0f;
    float rueda_ = 0.0f, salto_ = 0.0f, cae_ = 0.0f, fogonazo_queda_ = 0.0f, lado_ = 1.0f, lado_v2_ = 1.0f, lado_libre_ = 1.0f;
    float corre_puesto_ = 0.0f, aparta_ = 0.0f, lado_v_ = 0.0f, frente_v_ = 0.0f, cabeceo_ = 0.0f, ladeo_ = 0.0f;
    float capa_ = 0.0f, mano_ = 1.0f, pies_ = 1.0f, lejos_ = 2.0f, fov_ = 56.0f, muerto_ = 0.0f;
    unsigned frame_ = 0;
};
CRAMION_SCRIPT(JugadorTps)
