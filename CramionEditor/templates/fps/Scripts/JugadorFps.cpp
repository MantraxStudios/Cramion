// El jugador en primera persona.
//
// Jerarquia:
//   Jugador (Character Controller, este script)
//     Cabeza                    altura de los ojos: baja al agacharse y al caer
//       Main Camera             gira con el raton; dibuja la capa Arma con su propio fov
//         Brazos fusil          brazos + arma, con su Animator
//           Boca fusil          hueso "boca": fogonazo y su luz
//         Brazos pistola
//
// El arma se mueve por dos caminos que se suman: los clips (recargar, sacar,
// el cerrojo) y la pose que calcula `brazos()` cada frame con muelles: cadera,
// mira, carrera, balanceo, inercia al girar y retroceso.
//
// WASD moverse, Mayus correr, Ctrl (mantener) o C agacharse, Ctrl corriendo
// deslizarse, Espacio saltar, clic izquierdo disparar, derecho apuntar, R
// recargar, 1/2 o rueda cambiar de arma, B modo de fuego, E usar.
#include "Jugador.h"

using namespace cramion;
using namespace juego;

class JugadorFps : public JugadorBase {
public:
    Property<float> fov{this, "fov", 74.0f, Range(50, 110), Header("Camara"), Tooltip("Campo de vision vertical (grados)")};
    Property<float> fovArma{this, "fovArma", 52.0f, Range(30, 90), Tooltip("El de los brazos: el mismo que el de la camara (viewmodel_fov)")};

    void awake() override {
        JugadorBase::awake();
        armas_.resize(2);
        armas_[0].prepara(fusil());
        armas_[1].prepara(pistola());
        cabeza_ = Scene::find("Cabeza");
        camara_ = Scene::find("Main Camera");
        const char* nombres[2] = {"fusil", "pistola"};
        for (int i = 0; i < 2; ++i) {
            Brazos& b = brazos_[i];
            b.modelo = Scene::find(std::string("Brazos ") + nombres[i]);
            b.boca = Scene::find(std::string("Boca ") + nombres[i]);
            b.luz = Scene::find(std::string("Luz ") + nombres[i]);
            for (int k = 0; k < 4; ++k) b.fogonazo[k] = Scene::find("Fogonazo " + std::string(nombres[i]) + " " + std::to_string(k + 1));
        }
        // Donde queda el arma respecto al ojo (m y grados): cadera, mira, corriendo.
        brazos_[0].cadera = {{0.108f, -0.128f, -0.300f}, {0.0f, 1.2f, 0.0f}};
        brazos_[0].mira = {{0.0f, -0.0722f, -0.250f}, {0.0f, 0.0f, 0.0f}};
        brazos_[0].carrera = {{0.020f, -0.170f, -0.250f}, {-16.0f, 42.0f, 14.0f}};
        brazos_[0].fov_mira = 0.70f;
        brazos_[1].cadera = {{0.072f, -0.122f, -0.480f}, {0.5f, 1.5f, 0.0f}};
        brazos_[1].mira = {{0.0f, -0.0212f, -0.430f}, {0.0f, 0.0f, 0.0f}};
        brazos_[1].carrera = {{0.050f, -0.190f, -0.420f}, {24.0f, 16.0f, -6.0f}};
        brazos_[1].fov_mira = 0.82f;
        retroceso_.dureza = 260.0f;
        retroceso_.freno = 20.0f;
        giro_.dureza = 210.0f;
        giro_.freno = 17.0f;
        inercia_.dureza = 150.0f;
        inercia_.freno = 16.0f;
    }

    void start() override {
        Input::lockCursor(true);
        brazos_[1].modelo.setActive(false);
        for (Brazos& b : brazos_) apagaFogonazo(b);
        armas_[0].empieza(FaseArma::Saca);
        anima("Sacar", 0.0f);
        suena("sacar", 0, 0.7f);
        cuentaBalas(true);
        coloca(0.0f);
    }

    void update(float dt) override {
        const Mandos m = leeMandos(dt);
        if (dt <= 0.0f) return;  // en pausa
        if (!vivo()) {
            caido(dt);
            return;
        }
        giraVista(m);
        mueve(m, dt);
        armas(m, dt);
        reponte(dt);
        coloca(dt);
        if (mundo.marcador) mundo.marcador->vida(vida_);
    }

private:
    struct Pose {
        Vec3 sitio, giro;
    };
    struct Brazos {
        Entity modelo, boca, luz, fogonazo[4];
        Pose cadera, mira, carrera;
        float fov_mira = 0.7f;
    };

    Arma& arma() { return armas_[static_cast<std::size_t>(arma_)]; }
    Brazos& manos() { return brazos_[arma_]; }

    void anima(const char* estado, float fundido) { manos().modelo.crossFade(estado, fundido, false); }

    // --- Mirar -------------------------------------------------------------------
    void giraVista(const Mandos& m) {
        const float lento = Mathf::lerp(1.0f, 0.62f, apunta_);
        yaw_ += m.mirar.x * lento;
        pitch_ = Mathf::clamp(pitch_ + m.mirar.y * lento, -86.0f, 86.0f);
        raton_ = m.mirar * lento;
    }

    // --- Moverse -----------------------------------------------------------------
    void mueve(const Mandos& m, float dt) {
        Vec3 quiere = derecha() * m.mover.x + adelante() * m.mover.y;
        quiere = Vec3::clampLength(quiere, 1.0f);
        const bool avanza = m.mover.y > 0.3f;

        // Deslizarse: agacharse corriendo.
        if (m.agachar_pulsa && corre_ > 0.6f && suelo_ && velocidad_.length() > andar + 0.8f && desliza_ <= 0.0f) {
            desliza_ = 0.95f;
            direccion_desliza_ = velocidad_.normalized();
            impulso_ = std::max(velocidad_.length() + 1.5f, 7.2f);
            suena("desliza", 0, 0.8f);
            golpeCamara_.empuja(Vec3{-26.0f, 0.0f, 0.0f});
        }
        if (desliza_ > 0.0f) {
            desliza_ -= dt;
            if (m.saltar || !suelo_) desliza_ = 0.0f;
        }

        // Agacharse (y no levantarse si hay techo).
        const bool quiere_agachado = m.agachar || desliza_ > 0.0f;
        if (quiere_agachado != pidio_agachado_) {
            entity().setCrouch(quiere_agachado);
            pidio_agachado_ = quiere_agachado;
            if (desliza_ <= 0.0f) suena("ropa", 2, 0.45f);
        }
        if (quiere_agachado) de_cuclillas_ = true;
        else if (de_cuclillas_) de_cuclillas_ = entity().isCrouching().asBool();

        const bool puede_correr = m.correr && avanza && !de_cuclillas_ && !m.apuntar && !m.disparar && arma().fase != FaseArma::Recarga;
        const bool corriendo = puede_correr && desliza_ <= 0.0f;
        corre_ = hacia(corre_, corriendo && suelo_ ? 1.0f : 0.0f, 10.0f, dt);

        float tope = de_cuclillas_ ? agachado.get() : corriendo ? correr.get() : andar.get();
        tope *= Mathf::lerp(1.0f, 0.62f, apunta_);
        if (m.mover.y < -0.1f) tope *= 0.85f;
        const float agarre = suelo_ ? (quiere.sqrLength() > 0.01f ? 11.0f : 13.0f) : 1.8f;
        if (desliza_ > 0.0f) {
            impulso_ = std::max(impulso_ - 6.5f * dt, agachado.get());
            marcha_ = (direccion_desliza_ + derecha() * m.mover.x * 0.18f).normalized() * impulso_;
        } else {
            marcha_ = hacia(marcha_, quiere * tope, agarre, dt);
        }

        if (m.saltar && puedeSaltar() && !(de_cuclillas_ && entity().isCrouching().asBool() && desliza_ <= 0.0f && techo())) {
            levantate();
            salta();
            golpeCamara_.empuja(Vec3{16.0f, 0.0f, 0.0f});
        }
        muevete(marcha_, dt);
        pasos(dt);
    }
    bool techo() { return rayo(sitio_ + Vec3{0, 1.0f, 0}, Vec3::up(), 0.95f, nullptr, kSolido); }

    void aterriza(float v) override {
        JugadorBase::aterriza(v);
        golpeCamara_.empuja(Vec3{-v * 6.0f, 0.0f, azar(-8.0f, 8.0f)});
        retroceso_.empuja(Vec3{0.0f, -v * 0.045f, 0.0f});
    }

    // --- Las armas -----------------------------------------------------------------
    void armas(const Mandos& m, float dt) {
        Arma& a = arma();
        sonidos(a.avanza(dt));

        // Cambiar de arma: se guarda una y se saca la otra.
        int otra = m.arma == -1 ? 1 - arma_ : m.arma > 0 ? m.arma - 1 : arma_;
        if (otra != arma_ && siguiente_ < 0 && a.fase != FaseArma::Guarda) {
            siguiente_ = otra;
            a.empieza(FaseArma::Guarda);
            anima("Guardar", 0.05f);
            suena("sacar", 0, 0.5f);
        }
        if (m.modo && a.ficha->automatica) {
            a.automatica = !a.automatica;
            suena("seco", 0, 0.5f);
            cuentaBalas(true);
        }
        const bool ocupada = a.fase != FaseArma::Lista;
        if (m.recargar && a.puedeRecargar()) recarga();

        // Apuntar por la mira.
        const bool quiere_mira = m.apuntar && !ocupada && corre_ < 0.5f;
        if (quiere_mira && !apuntaba_) suena("apuntar", 0, 0.8f);
        apuntaba_ = quiere_mira;
        apunta_ = Mathf::moveTowards(apunta_, quiere_mira ? 1.0f : 0.0f, dt / (arma_ == 0 ? 0.20f : 0.15f));

        // Disparar: automatica mientras se mantiene, un tiro por clic si no. Un
        // clic un poco antes de tiempo se guarda para que no se pierda.
        if (m.disparar_pulsa) clic_ = 0.12f;
        clic_ -= dt;
        const bool gatillo = a.automatica ? m.disparar : clic_ > 0.0f;
        if (gatillo && corre_ < 0.35f && siguiente_ < 0) {
            if (a.puedeTirar()) {
                clic_ = 0.0f;
                tira();
            } else if (a.balas == 0 && a.fase == FaseArma::Lista && a.espera <= 0.0f) {
                if (a.puedeRecargar()) recarga();
                else if (clic_ > 0.0f) suena("seco", 0, 0.7f);
                clic_ = 0.0f;
            }
        }
        cuentaBalas();

        // La mira de la interfaz se abre con la dispersion.
        const float grados = a.dispersion(apunta_, Mathf::clamp01(velocidad_.length() / andar), de_cuclillas_, !suelo_);
        const float abierta = std::tan(grados * Mathf::deg2rad) / std::tan(fov_ * 0.5f * Mathf::deg2rad) * 540.0f;
        const float se_ve = (1.0f - apunta_) * (1.0f - corre_) * (ocupada ? 0.35f : 1.0f);
        if (mundo.marcador) mundo.marcador->mira(abierta, se_ve, false);
    }

    void recarga() {
        Arma& a = arma();
        a.empieza(FaseArma::Recarga);
        anima(a.vacia ? "RecargaVacia" : "Recarga", 0.08f);
        suena("ropa", 2, 0.4f);
    }

    void sonidos(SucesoArma s) {
        Arma& a = arma();
        switch (s) {
            case SucesoArma::SaleCargador:
                suena("cargador_fuera", 0, 0.85f);
                invoke([this] { suena("cargador_suelo", 0, sitio_ + derecha() * -0.3f, 0.5f); }, 0.55f);
                break;
            case SucesoArma::EntraCargador:
                suena("cargador_dentro", 0, 0.9f);
                retroceso_.empuja(Vec3{0.0f, 0.22f, 0.0f});
                golpeCamara_.empuja(Vec3{7.0f, 0.0f, 3.0f});
                break;
            case SucesoArma::Cierra:
                suena(a.ficha->cierre, 0, 0.95f);
                golpeCamara_.empuja(Vec3{-6.0f, 0.0f, -4.0f});
                break;
            case SucesoArma::Termina:
                if (siguiente_ >= 0) {  // guardada: ahora la otra
                    manos().modelo.setActive(false);
                    arma_ = siguiente_;
                    siguiente_ = -1;
                    manos().modelo.setActive(true);
                    apagaFogonazo(manos());
                    arma().empieza(FaseArma::Saca);
                    anima("Sacar", 0.0f);
                    suena("sacar", 0, 0.7f);
                    cuentaBalas(true);
                } else if (a.balas == 0) {
                    anima("ReposoVacio", 0.1f);
                }
                break;
            default: break;
        }
    }

    void tira() {
        Arma& a = arma();
        const FichaArma& f = *a.ficha;
        const float grados = a.dispersion(apunta_, Mathf::clamp01(velocidad_.length() / andar), de_cuclillas_, !suelo_);
        a.gasta();
        const Camara& c = mundo.camara;
        Bala b;
        b.origen = c.sitio;
        b.direccion = enCono(c.adelante, grados);
        b.boca = bocaVista();
        b.danio = f.danio;
        b.pierde_desde = f.pierde_desde;
        b.pierde_hasta = f.pierde_hasta;
        b.del_jugador = true;
        const Tiro t = dispara(b);
        if (t.dio && mundo.marcador) mundo.marcador->acierto(t.cabeza, t.muerto);
        if (mundo.arbitro) mundo.arbitro->tiro(t.dio);
        ruido(sitio_, f.oyen);
        seOye_ = f.oyen;

        // Se ve y se oye.
        suena(f.disparo, f.disparos, 0.85f);
        anima(a.balas == 0 ? "DisparoUltimo" : "Disparo", 0.0f);
        Brazos& m = manos();
        apagaFogonazo(m);
        const Entity& llama = m.fogonazo[azarEntero(4)];
        llama.setActive(true);
        llama.setRotation(Vec3{0.0f, 0.0f, azar(0.0f, 360.0f)});
        m.luz.setActive(true);
        fogonazo_ = 0.042f;
        if (mundo.efectos) {
            mundo.efectos->humo(b.boca + c.adelante * 0.12f, c.adelante * 1.6f + velocidad_, arma_ == 0 ? 1.0f : 0.7f);
            const Vec3 ventana = c.sitio + c.derecha * 0.13f - c.arriba * 0.07f + c.adelante * 0.32f;
            mundo.efectos->vaina(ventana, c.derecha * azar(1.7f, 2.4f) + c.arriba * azar(1.3f, 2.1f) + c.adelante * azar(-0.5f, 0.3f) + velocidad_, arma_ == 0);
        }

        // Retroceso: la vista sube un poco (parte se queda) y el arma golpea atras.
        const float firme = Mathf::lerp(1.0f, 0.72f, apunta_) * (de_cuclillas_ ? 0.8f : 1.0f);
        const float sube = f.sube * firme * azar(0.8f, 1.2f), lado = f.lado * firme * azar(-1.0f, 1.0f);
        pitch_ = std::min(pitch_ + sube * 0.55f, 86.0f);
        yaw_ += lado * 0.6f;
        golpeCamara_.empuja(Vec3{sube * 26.0f, lado * 18.0f, azar(-1.0f, 1.0f) * 9.0f * firme});
        retroceso_.empuja(Vec3{azar(-0.05f, 0.05f), 0.10f * firme, 1.15f * f.empuja * Mathf::lerp(1.0f, 0.75f, apunta_)});
        giro_.empuja(Vec3{(arma_ == 0 ? 42.0f : 95.0f) * firme, azar(-18.0f, 18.0f), azar(-40.0f, 40.0f)} * Mathf::lerp(1.0f, 0.45f, apunta_));
        Input::setGamepadVibration(0.35f, 0.6f, 0.06f);
    }

    // El arma se dibuja con otro campo de vision: el punto del mundo que cae en
    // el mismo sitio de la pantalla que la boca que se ve.
    Vec3 bocaVista() {
        const Camara& c = mundo.camara;
        const Vec3 d = manos().boca.position() - c.sitio;
        const float k = std::tan(fov_ * 0.5f * Mathf::deg2rad) / std::tan(fovArma * 0.5f * Mathf::deg2rad);
        const float z = std::max(Vec3::dot(d, c.adelante), 0.3f);
        return c.sitio + c.adelante * z + (c.derecha * Vec3::dot(d, c.derecha) + c.arriba * Vec3::dot(d, c.arriba)) * k;
    }
    void apagaFogonazo(Brazos& b) {
        for (Entity& e : b.fogonazo) e.setActive(false);
        b.luz.setActive(false);
    }

    // --- Donde queda todo este frame --------------------------------------------------
    void coloca(float dt) {
        if (fogonazo_ > 0.0f) {
            fogonazo_ -= dt;
            if (fogonazo_ <= 0.0f) apagaFogonazo(manos());
        }
        golpeCamara_.avanza(dt);
        retroceso_.avanza(dt);
        giro_.avanza(dt);

        // Altura de los ojos.
        const float altura = desliza_ > 0.0f ? 0.82f : de_cuclillas_ ? 1.10f : 1.66f;
        ojos_ = hacia(ojos_, altura, 13.0f, dt);

        // Balanceo al andar: un ocho pequeno, al ritmo de los pasos.
        const float v = suelo_ ? velocidad_.length() : 0.0f;
        const float ritmo = corre_ > 0.5f ? 1.25f : 0.95f;
        fase_ += v * dt / ritmo * Mathf::pi;
        andando_ = hacia(andando_, desliza_ > 0.0f ? 0.0f : Mathf::clamp01(v / andar), 9.0f, dt);
        const float bote = andando_ * Mathf::lerp(1.0f, 0.12f, apunta_);
        const float cx = std::sin(fase_) * 0.011f * bote * (1.0f + corre_ * 0.9f);
        const float cy = -std::fabs(std::cos(fase_)) * 0.017f * bote * (1.0f + corre_ * 0.8f);
        const float lado = Vec3::dot(velocidad_, derecha()) / andar;
        ladeo_ = hacia(ladeo_, -lado * 1.1f * (1.0f - apunta_ * 0.7f) + (desliza_ > 0.0f ? 4.5f : 0.0f), 8.0f, dt);

        entity().setRotation(Vec3{0.0f, yaw_, 0.0f});
        cabeza_.setLocalPosition(Vec3{cx, ojos_ + cy, 0.0f});
        const Vec3 vista{pitch_ + golpeCamara_.valor.x * 0.10f + std::fabs(std::cos(fase_)) * 0.10f * bote,
                         golpeCamara_.valor.y * 0.10f, ladeo_ + golpeCamara_.valor.z * 0.10f + std::sin(fase_) * 0.12f * bote};
        camara_.setRotation(vista);

        // Campo de vision: se abre un poco al correr y se cierra al apuntar.
        const float suave = Mathf::smoothstep(0.0f, 1.0f, apunta_);
        const float quiere = fov * Mathf::lerp(1.0f + 0.07f * corre_ + (desliza_ > 0.0f ? 0.06f : 0.0f), manos().fov_mira, suave);
        const float nuevo = dt > 0.0f ? hacia(fov_, quiere, 18.0f, dt) : fov.get();
        if (std::fabs(nuevo - fov_) > 0.02f || dt <= 0.0f) {
            fov_ = nuevo;
            camara_.setFloat("Camera", "fov", fov_);
        }

        // La camara del frame, para los disparos y la interfaz.
        const Quat q = Quat::angleAxis(yaw_, Vec3::up()) * Quat::euler(vista);
        Camara& c = mundo.camara;
        c.sitio = sitio_ + derecha() * cx + Vec3{0.0f, ojos_ + cy, 0.0f};
        c.adelante = q * Vec3::forward();
        c.derecha = q * Vec3::right();
        c.arriba = q * Vec3::up();
        c.fov = fov_;
        brazos(dt, suave, bote, lado);
    }

    void brazos(float dt, float suave, float bote, float lado) {
        const Brazos& b = manos();
        // El arma se queda atras al girar la vista.
        const Vec3 tiron{Mathf::clamp(raton_.y * 0.55f, -5.0f, 5.0f), Mathf::clamp(raton_.x * 0.55f, -6.0f, 6.0f), Mathf::clamp(raton_.x * 0.7f, -7.0f, 7.0f)};
        inercia_.avanza(dt, tiron * -Mathf::lerp(1.0f, 0.22f, suave));

        const float carrera = Mathf::smoothstep(0.0f, 1.0f, corre_) * (arma().fase == FaseArma::Lista ? 1.0f : 0.25f);
        Vec3 p = Vec3::lerp(b.cadera.sitio, b.mira.sitio, suave);
        Vec3 r = Vec3::lerp(b.cadera.giro, b.mira.giro, suave);
        p = Vec3::lerp(p, b.carrera.sitio, carrera);
        r = Vec3::lerp(r, b.carrera.giro, carrera);

        // Respirar, andar, ir de lado, caer.
        reloj_ += dt;
        const float aire = Mathf::lerp(1.0f, 0.18f, suave);
        const float s = std::sin(fase_), c = std::cos(fase_);
        const float zancada = bote * (1.0f + carrera * 1.6f);
        p.x += (std::sin(reloj_ * 0.9f) * 0.0012f) * aire + s * 0.0065f * zancada - lado * 0.006f * (1.0f - suave);
        p.y += (std::sin(reloj_ * 1.7f) * 0.0016f) * aire - std::fabs(c) * 0.0075f * zancada - Mathf::clamp(caida_ * 0.0022f, -0.03f, 0.02f);
        p.z += c * s * 0.004f * zancada;
        r.x += std::sin(reloj_ * 1.7f + 0.6f) * 0.22f * aire - std::fabs(c) * 0.55f * zancada;
        r.y += s * (0.75f + carrera * 4.0f) * zancada;
        r.z += s * 0.9f * zancada - lado * 2.2f * (1.0f - suave) + (de_cuclillas_ ? 3.5f * (1.0f - suave) : 0.0f) + (desliza_ > 0.0f ? 14.0f : 0.0f);

        p += inercia_.valor * 0.0f;
        p.x += inercia_.valor.y * 0.0016f;
        p.y -= inercia_.valor.x * 0.0016f;
        r += inercia_.valor;
        p += Vec3{retroceso_.valor.x, retroceso_.valor.y, retroceso_.valor.z} * 0.55f;
        r += giro_.valor * 0.55f;

        // Cerca de una pared el arma se recoge en vez de atravesarla.
        if ((frame_++ & 3) == 0) {
            RaycastHit h;
            const float largo = arma_ == 0 ? 0.85f : 0.70f;
            const bool toca = rayo(mundo.camara.sitio, mundo.camara.adelante, largo, &h, kSolido);
            pared_ = toca ? 1.0f - h.distance / largo : 0.0f;
        }
        recoge_ = hacia(recoge_, pared_, 12.0f, dt);
        p += Vec3{0.0f, -0.05f, 0.16f} * recoge_;
        r.x += 24.0f * recoge_ * (1.0f - suave);

        manos().modelo.setLocalPosition(p);
        manos().modelo.setRotation(r);
    }

    // --- Caer ---------------------------------------------------------------------
    void muere(const Golpe&) override {
        apagaFogonazo(manos());
        cae_lado_ = azarEntero(2) == 0 ? 1.0f : -1.0f;
        entity().setCrouch(true);
        suena("caida", 2, 0.8f);
        if (mundo.marcador) mundo.marcador->vida(0.0f);
    }
    void caido(float dt) {
        cae_ = Mathf::moveTowards(cae_, 1.0f, dt / 0.75f);
        const float t = 1.0f - (1.0f - cae_) * (1.0f - cae_);
        marcha_ = hacia(marcha_, Vec3{}, 5.0f, dt);
        muevete(marcha_, dt);
        golpeCamara_.avanza(dt);
        cabeza_.setLocalPosition(Vec3{0.25f * cae_lado_ * t, Mathf::lerp(ojos_, 0.24f, t), 0.0f});
        camara_.setRotation(Vec3{Mathf::lerp(pitch_, 6.0f, t), 0.0f, 62.0f * cae_lado_ * t + golpeCamara_.valor.z * 0.1f});
        manos().modelo.setLocalPosition(manos().cadera.sitio + Vec3{0.05f, -0.55f, 0.1f} * t);
        manos().modelo.setRotation(Vec3{-38.0f, 10.0f, 25.0f} * t);
    }

    Entity cabeza_, camara_;
    Brazos brazos_[2];
    Muelle retroceso_, giro_, inercia_;
    Vec3 marcha_, direccion_desliza_;
    Vec2 raton_;
    float corre_ = 0.0f, apunta_ = 0.0f, desliza_ = 0.0f, impulso_ = 0.0f, clic_ = 0.0f;
    float fov_ = 74.0f, fase_ = 0.0f, andando_ = 0.0f, ladeo_ = 0.0f, reloj_ = 0.0f;
    float fogonazo_ = 0.0f, pared_ = 0.0f, recoge_ = 0.0f, cae_ = 0.0f, cae_lado_ = 1.0f;
    int siguiente_ = -1;
    unsigned frame_ = 0;
    bool pidio_agachado_ = false, apuntaba_ = false;
};

CRAMION_SCRIPT(JugadorFps)
