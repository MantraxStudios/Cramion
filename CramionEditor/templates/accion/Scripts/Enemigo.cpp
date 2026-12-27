// Un soldado enemigo.
//
//   Ronda      anda entre los puntos de `patrulla` y se para a mirar.
//   Sospecha   ha oido algo o ha visto algo a medias: va a mirar.
//   Combate    corre a una cobertura, se esconde, se asoma y dispara a rafagas;
//              recarga a cubierto y, si te pierde de vista, avanza o te rodea.
//
// Ve en un cono, con paredes de por medio no, y tarda en descubrirte segun lo
// lejos que estes y si vas agachado. Oye los disparos y las carreras, y avisa a
// los companeros de cerca. Piensa unas 7 veces por segundo; andar, girarse,
// apuntar y animarse van en cada frame.
//
// Se mueve con su Nav Agent (la malla de navegacion de la escena) y las piernas
// las pone el Animator Controller con la velocidad real. Los brazos siguen al
// arma por el clip; el torso se inclina hacia donde apunta.
#include "Comun.h"

using namespace cramion;
using namespace juego;

class Enemigo : public Script, public Rival {
public:
    Property<std::vector<Vec3>> patrulla{this, "patrulla", {}, Tooltip("Puntos de la ronda (en el mundo). Vacia: se queda donde esta")};
    Property<float> vida{this, "vida", 100.0f, Range(1, 1000)};
    Property<float> punteria{this, "punteria", 1.0f, Range(0.2, 4), Tooltip("Mas = falla menos")};
    Property<float> danio{this, "danio", 7.0f, Range(0, 100)};
    Property<float> alcanceVista{this, "alcanceVista", 42.0f, Range(5, 200)};
    Property<bool> alerta{this, "alerta", false, Tooltip("Sale ya buscando al jugador (refuerzos)")};

    void awake() override {
        mundo.rivales.push_back(this);
        mundo.blancos[entity().id()] = this;
        vida_ = vida;
        sitio_ = entity().position();
        puesto_inicial_ = sitio_;
        yaw_ = meta_yaw_ = entity().rotation().y;
        arma_ = entity().find("Fusil").asEntity();
        suelta_ = entity().find("Fusil suelto").asEntity();
        boca_ = entity().find("Boca").asEntity();
        for (int k = 0; k < 3; ++k) fogonazo_[k] = entity().find("Fogonazo " + std::to_string(k + 1)).asEntity();
        luz_ = entity().find("Luz").asEntity();
        piensa_ = azar(0.0f, 0.15f);
        balas_ = 30;
        lado_ = azarEntero(2) == 0 ? 1.0f : -1.0f;
        espera_ = azar(0.5f, 3.0f);
    }
    void start() override {
        apagaFogonazo();
        postura("Relajado", 0.0f);
        velocidadMaxima(1.45f);
        if (alerta && mundo.jugador) {
            ultima_vez_ = mundo.jugador->pies();
            entraEnCombate(false);
        }
    }
    void onDestroy() override {
        if (!muerto_) sueltaPuesto();
        for (std::size_t i = 0; i < mundo.rivales.size(); ++i) {
            if (mundo.rivales[i] == this) {
                mundo.rivales.erase(mundo.rivales.begin() + static_cast<std::ptrdiff_t>(i));
                break;
            }
        }
        mundo.blancos.erase(entity().id());
    }

    // --- Rival ---
    bool vivo() const override { return !muerto_; }
    Vec3 sitio() const override { return sitio_; }
    Vec3 cabeza() const override {
        const Value hueso = entity().getBonePosition("Head");
        return hueso.isNil() ? sitio_ + Vec3{0, agachado_ ? 1.12f : 1.68f, 0} : hueso.asVec3() + Vec3{0, 0.09f, 0};
    }
    void avisa(const Vec3& donde, bool seguro) override {
        if (muerto_) return;
        ultima_vez_ = donde;
        if (seguro) {
            if (fase_ != Fase::Combate) invoke([this] { entraEnCombate(false); }, azar(0.25f, 0.9f));
        } else if (fase_ == Fase::Ronda || fase_ == Fase::Sospecha) {
            sospecha_ = std::max(sospecha_, 0.55f);
            investiga(donde);
        }
    }
    Respuesta recibe(const Golpe& g) override {
        if (muerto_) return {};
        float cuanto = g.danio;
        if (g.cabeza) cuanto *= 3.2f;
        else if (g.punto.y < sitio_.y + 0.75f) cuanto *= 0.7f;
        vida_ -= cuanto;
        if (mundo.efectos) mundo.efectos->sangre(g.punto, g.direccion, g.cabeza);
        suena("imp_carne", 3, g.punto, 0.9f);
        ultima_vez_ = g.origen;
        const Vec3 lado{std::cos(yaw_ * Mathf::deg2rad), 0.0f, -std::sin(yaw_ * Mathf::deg2rad)};
        sacudida_.empuja(Vec3{Vec3::dot(g.direccion, frente()) * 260.0f, azar(-120.0f, 120.0f), -Vec3::dot(g.direccion, lado) * 260.0f});
        if (vida_ <= 0.0f) {
            muere(g);
            return {g.cabeza, true};
        }
        aturdido_ = std::max(aturdido_, cuanto > 45.0f ? 0.55f : 0.28f);
        presion_ = std::min(presion_ + 0.5f, 1.5f);
        if (fase_ != Fase::Combate) entraEnCombate(true);
        else if (hace_ == Hace::Asomado && azarEntero(2) == 0) escondete();
        return {g.cabeza, false};
    }

    void update(float dt) override {
        if (muerto_ || dt <= 0.0f) return;
        sitio_ = entity().position();
        const Vec3 va = entity().navVelocity().asVec3();
        velocidad_ = hacia(velocidad_, va, 12.0f, dt);
        reloj_ += dt;
        aturdido_ -= dt;
        presion_ = std::max(0.0f, presion_ - 0.35f * dt);

        piensa_ -= dt;
        if (piensa_ <= 0.0f) {
            const float paso = fase_ == Fase::Combate ? 0.14f : 0.18f;
            piensa_ += paso;
            mira(paso);
            switch (fase_) {
                case Fase::Ronda: ronda(paso); break;
                case Fase::Sospecha: sospechando(paso); break;
                case Fase::Combate: combate(paso); break;
            }
        }
        dispara(dt);
        cuerpo(dt);
    }

private:
    enum class Fase { Ronda, Sospecha, Combate };
    enum class Hace { Decide, Corre, Escondido, Asomado, Avanza };

    Vec3 frente() const { return {-std::sin(yaw_ * Mathf::deg2rad), 0.0f, -std::cos(yaw_ * Mathf::deg2rad)}; }
    Vec3 ojos() const { return sitio_ + Vec3{0, agachado_ ? 1.05f : 1.62f, 0}; }
    static float rumbo(const Vec3& d) { return std::atan2(-d.x, -d.z) * Mathf::rad2deg; }

    // --- Sentidos ------------------------------------------------------------------
    void mira(float dt) {
        Protagonista* j = mundo.jugador;
        lo_ve_ = false;
        if (j == nullptr || !j->vivo() || (mundo.arbitro != nullptr && !mundo.arbitro->jugando())) {
            sospecha_ = 0.0f;
            return;
        }
        const Vec3 d = j->pecho() - ojos();
        const float lejos = d.length();
        const float vista = alcanceVista * (fase_ == Fase::Combate ? 1.6f : 1.0f);
        const float angulo = Vec3::angle(frente(), Vec3{d.x, 0.0f, d.z});
        const float cono = fase_ == Fase::Combate ? 105.0f : 58.0f;
        if (lejos < vista && (angulo < cono || lejos < 2.2f)) {
            lo_ve_ = despejado(ojos(), j->cabeza()) || despejado(ojos(), j->pecho());
        }
        if (lo_ve_) {
            sin_verlo_ = 0.0f;
            ultima_vez_ = j->pies();
            if (fase_ != Fase::Combate) {
                // De frente y cerca, enseguida; de reojo, lejos o agachado, tarda.
                const float cerca = 1.0f - Mathf::clamp01((lejos - 4.0f) / (vista - 4.0f));
                const float ritmo = Mathf::lerp(0.35f, 3.2f, cerca * cerca) * j->seVe() * (angulo < 25.0f ? 1.3f : 0.7f);
                sospecha_ += ritmo * dt;
                if (mundo.marcador) mundo.marcador->sospecha(std::min(sospecha_, 1.0f), sitio_);
                if (sospecha_ >= 1.0f) entraEnCombate(true);
                else if (sospecha_ > 0.4f && fase_ == Fase::Ronda) investiga(j->pies());
            }
        } else {
            sin_verlo_ += dt;
            if (fase_ != Fase::Combate) sospecha_ = std::max(0.0f, sospecha_ - 0.16f * dt);
            if (fase_ != Fase::Combate && j->seOye() > 0.0f && lejos < j->seOye()) avisa(j->pies(), false);
        }
    }

    void entraEnCombate(bool grita) {
        if (muerto_ || fase_ == Fase::Combate) return;
        fase_ = Fase::Combate;
        sospecha_ = 1.0f;
        hace_ = Hace::Decide;
        sin_verlo_ = 0.0f;
        reaccion_ = azar(0.35f, 0.7f);
        if (mundo.marcador && lo_ve_) mundo.marcador->sospecha(1.0f, sitio_);
        if (!grita) return;
        suena("radio", 0, sitio_ + Vec3{0, 1.4f, 0}, 0.9f);
        for (Rival* r : mundo.rivales) {
            if (r != this && Vec3::distance(r->sitio(), sitio_) < 24.0f) r->avisa(ultima_vez_, true);
        }
    }

    // --- Ronda y sospecha -------------------------------------------------------------
    void ronda(float dt) {
        if (patrulla.get().empty()) {
            if (Vec3::distance(sitio_, puesto_inicial_) > 1.0f && !entity().isMoving().asBool()) ve(puesto_inicial_, 1.45f);
            otea(dt);
            return;
        }
        if (entity().isMoving().asBool()) return;
        espera_ -= dt;
        otea(dt);
        if (espera_ > 0.0f) return;
        punto_ = (punto_ + 1) % static_cast<int>(patrulla.get().size());
        ve(patrulla.get()[static_cast<std::size_t>(punto_)], 1.45f);
        espera_ = azar(1.5f, 4.5f);
    }
    // Parado, mira a un lado y a otro.
    void otea(float dt) {
        otea_ -= dt;
        if (otea_ > 0.0f) return;
        otea_ = azar(2.0f, 4.5f);
        meta_yaw_ = yaw_ + azar(-70.0f, 70.0f);
    }
    void investiga(const Vec3& donde) {
        if (fase_ != Fase::Sospecha) {
            fase_ = Fase::Sospecha;
            espera_ = azar(0.6f, 1.2f);
            entity().stopMoving();
            meta_yaw_ = rumbo(donde - sitio_);
            fue_ = false;
            postura("Apuntar", 0.3f);
        }
        pista_ = donde;
    }
    void sospechando(float dt) {
        if (lo_ve_) {
            meta_yaw_ = rumbo(ultima_vez_ - sitio_);
            pista_ = ultima_vez_;
        }
        espera_ -= dt;
        if (espera_ > 0.0f) return;
        if (!fue_) {
            fue_ = true;
            ve(pista_, 1.9f);
            espera_ = 0.4f;
            return;
        }
        if (entity().isMoving().asBool()) return;
        otea(dt * 2.0f);
        buscando_ += dt;
        if (buscando_ < 5.0f) return;
        buscando_ = 0.0f;
        sospecha_ = 0.0f;
        fase_ = Fase::Ronda;
        postura("Relajado", 0.4f);
    }

    // --- Combate ---------------------------------------------------------------------
    void combate(float dt) {
        Protagonista* j = mundo.jugador;
        if (j == nullptr || !j->vivo()) {
            if (hace_ != Hace::Escondido) escondete();
            return;
        }
        const float lejos = Vec3::distance(sitio_, j->pies());
        reaccion_ -= dt;
        espera_ -= dt;
        if (recarga_ > 0.0f) {
            recarga_ -= dt;
            if (recarga_ <= 0.0f) balas_ = 30;
        } else if (balas_ <= 0) {
            recarga_ = 2.4f;
            entity().crossFadeLayer("Torso", "Recarga", 0.15f);
            suena("cargador_fuera", 0, sitio_ + Vec3{0, 1.2f, 0}, 0.7f);
            invoke([this] { if (!muerto_) suena("cargador_dentro", 0, sitio_ + Vec3{0, 1.2f, 0}, 0.8f); }, 1.6f);
            if (hace_ == Hace::Asomado) escondete();
        }

        switch (hace_) {
            case Hace::Decide:
                if (buscaPuesto()) {
                    hace_ = Hace::Corre;
                    corriendo_ = 0.0f;
                    const float metros = Vec3::distance(sitio_, puesto_->sitio);
                    ve(puesto_->sitio, metros > 7.0f ? 5.0f : 3.3f);
                } else {
                    avanza();
                }
                break;
            case Hace::Corre:
                corriendo_ += dt;
                if (!entity().isMoving().asBool() || corriendo_ > 8.0f) escondete();
                // Si te tiene encima, dispara sin esperar a llegar.
                else if (lo_ve_ && lejos < 7.0f && reaccion_ <= 0.0f) plantate();
                break;
            case Hace::Escondido:
                meta_yaw_ = rumbo(ultima_vez_ - sitio_);
                if (lo_ve_ && lejos < 6.0f && recarga_ <= 0.0f) {
                    plantate();
                    break;
                }
                if (espera_ > 0.0f || recarga_ > 0.0f) break;
                if (sin_verlo_ > 9.0f || asomadas_ >= 3) {
                    // Aqui ya no hace nada: otra cobertura, o a buscarlo.
                    asomadas_ = 0;
                    sueltaPuesto();
                    if (azarEntero(3) == 0) avanza();
                    else hace_ = Hace::Decide;
                    break;
                }
                if (mundo.asomados < 3) asomate();
                else espera_ = azar(0.3f, 0.8f);
                break;
            case Hace::Asomado:
                meta_yaw_ = rumbo(ultima_vez_ - sitio_);
                if (espera_ <= 0.0f || (presion_ > 0.9f && azarEntero(4) == 0)) escondete();
                break;
            case Hace::Avanza:
                if (lo_ve_) {
                    entity().stopMoving();
                    plantate();
                } else if (!entity().isMoving().asBool()) {
                    if (sin_verlo_ > 14.0f) {
                        // Lo ha perdido: da vueltas por donde lo vio.
                        const Value p = Navigation::randomPoint(ultima_vez_, 9.0f);
                        if (!p.isNil()) ve(p.asVec3(), 1.9f);
                    } else if (espera_ <= 0.0f) {
                        hace_ = Hace::Decide;
                    }
                }
                break;
        }
    }

    // La mejor cobertura cercana que tape del jugador y no este cogida.
    bool buscaPuesto() {
        sueltaPuesto();
        Protagonista* j = mundo.jugador;
        const Vec3 de = lo_ve_ ? j->pies() : ultima_vez_;
        Puesto* mejor = nullptr;
        float nota = -1e9f;
        for (Puesto* p : mundo.puestos) {
            if (p->ocupa != nullptr) continue;
            const float mio = Vec3::distance(p->sitio, sitio_);
            const float suyo = Vec3::distance(p->sitio, de);
            if (mio > 18.0f || suyo < 5.0f || suyo > 34.0f || std::fabs(p->sitio.y - sitio_.y) > 1.5f) continue;
            const Vec3 d = (Vec3{de.x, 0, de.z} - Vec3{p->sitio.x, 0, p->sitio.z}).normalized();
            const float tapa = Vec3::dot(d, p->peligro);
            if (tapa < 0.45f) continue;
            float n = tapa * 5.0f - mio * 0.45f - std::fabs(suyo - 13.0f) * 0.22f + azar(0.0f, 2.5f);
            if (p == anterior_) n -= 6.0f;
            if (n > nota) {
                nota = n;
                mejor = p;
            }
        }
        if (mejor == nullptr) return false;
        // De verdad tapa: agachado no se le ve.
        if (!lo_ve_ || !despejado(mejor->sitio + Vec3{0, mejor->alto ? 1.4f : 0.7f, 0}, j->cabeza())) {
            puesto_ = mejor;
            puesto_->ocupa = this;
            return true;
        }
        anterior_ = mejor;
        return false;
    }
    void sueltaPuesto() {
        if (puesto_ != nullptr && puesto_->ocupa == this) puesto_->ocupa = nullptr;
        if (puesto_ != nullptr) anterior_ = puesto_;
        puesto_ = nullptr;
        turno(false);
    }
    void turno(bool si) {
        if (si == tiene_turno_) return;
        tiene_turno_ = si;
        mundo.asomados += si ? 1 : -1;
    }

    void escondete() {
        hace_ = Hace::Escondido;
        turno(false);
        rafaga_ = 0;
        espera_ = azar(0.9f, 2.4f) + presion_;
        if (puesto_ != nullptr && puesto_->alto) {
            ve(puesto_->sitio, 1.9f);
            postura("Apuntar", 0.25f);
        } else {
            entity().stopMoving();
            postura(puesto_ != nullptr ? "Cubierto" : "AgachadoApuntar", 0.3f);
        }
    }
    void asomate() {
        ++asomadas_;
        hace_ = Hace::Asomado;
        turno(true);
        reaccion_ = azar(0.25f, 0.5f);
        espera_ = azar(1.8f, 3.6f);
        postura("Apuntar", 0.28f);
        velocidadMaxima(1.7f);
        if (puesto_ == nullptr || !puesto_->alto) return;
        // De pie contra una esquina: un paso al lado por el que se le ve.
        const Vec3 lado = Vec3::cross(puesto_->peligro, Vec3::up());
        const Vec3 quien = ultima_vez_ + Vec3{0, 1.3f, 0};
        for (int k = 0; k < 2; ++k) {
            const Vec3 q = puesto_->sitio + lado * (0.85f * lado_);
            if (despejado(q + Vec3{0, 1.5f, 0}, quien)) {
                ve(q, 1.7f);
                return;
            }
            lado_ = -lado_;
        }
    }
    // En medio de ninguna parte: se planta y dispara, o anda de lado apuntando.
    void plantate() {
        hace_ = Hace::Asomado;
        turno(true);
        postura("Apuntar", 0.2f);
        espera_ = azar(1.4f, 2.6f);
        const Vec3 lado{frente().z, 0.0f, -frente().x};
        const Value p = Navigation::projectPoint(sitio_ + lado * (azar(1.2f, 2.5f) * lado_), 1.0f);
        lado_ = -lado_;
        if (!p.isNil() && azarEntero(3) != 0) ve(p.asVec3(), 1.7f);
        else entity().stopMoving();
    }
    // Hacia donde lo vio por ultima vez, a veces rodeando.
    void avanza() {
        hace_ = Hace::Avanza;
        turno(false);
        espera_ = azar(1.0f, 2.0f);
        Vec3 meta = ultima_vez_;
        const Vec3 d = (ultima_vez_ - sitio_).normalized();
        const Vec3 rodeo = ultima_vez_ - d * 6.0f + Vec3::cross(d, Vec3::up()) * (azar(3.0f, 7.0f) * lado_);
        const Value p = Navigation::projectPoint(rodeo, 3.0f);
        if (!p.isNil() && Vec3::distance(sitio_, ultima_vez_) > 9.0f) meta = p.asVec3();
        postura("Apuntar", 0.3f);
        ve(meta, Vec3::distance(sitio_, meta) > 10.0f ? 3.3f : 1.9f);
    }

    // --- Disparar ----------------------------------------------------------------------
    void dispara(float dt) {
        if (fogonazo_queda_ > 0.0f) {
            fogonazo_queda_ -= dt;
            if (fogonazo_queda_ <= 0.0f) apagaFogonazo();
        }
        cadencia_ -= dt;
        Protagonista* j = mundo.jugador;
        const bool puede = fase_ == Fase::Combate && hace_ == Hace::Asomado && reaccion_ <= 0.0f && aturdido_ <= 0.0f && recarga_ <= 0.0f &&
                           balas_ > 0 && j != nullptr && j->vivo() && (lo_ve_ || sin_verlo_ < 0.9f) && apunta_peso_ > 0.85f;
        if (!puede) {
            rafaga_ = 0;
            return;
        }
        if (rafaga_ <= 0) {
            pausa_ -= dt;
            if (pausa_ > 0.0f) return;
            const float lejos = Vec3::distance(sitio_, j->pies());
            rafaga_ = lejos < 9.0f ? 4 + azarEntero(4) : 3 + azarEntero(2);
            pausa_ = azar(0.6f, 1.2f);
        }
        if (cadencia_ > 0.0f) return;
        // Solo si ya mira hacia alli.
        const Vec3 d = j->pecho() - ojos();
        if (std::fabs(Mathf::deltaAngle(yaw_, rumbo(d))) > 14.0f) return;
        cadencia_ = 0.098f;
        --rafaga_;
        --balas_;

        const float lejos = d.length();
        const Vec3 desde = boca();
        // Cuantas dan: menos de lejos, si te mueves, si le estan disparando y en la
        // primera rafaga. Las que no, pasan cerca: se oyen y levantan polvo.
        float acierta = Mathf::lerp(0.52f, 0.18f, Mathf::clamp01((lejos - 4.0f) / 28.0f)) * punteria;
        acierta *= Mathf::lerp(1.0f, 0.55f, Mathf::clamp01(j->velocidad().length() / 6.0f)) / (1.0f + presion_ * 0.6f);
        if (reloj_ - visto_ < 1.6f) acierta *= 0.35f;
        Vec3 a = j->pecho() + Vec3{0, 0.08f, 0};
        if (azar(0.0f, 1.0f) > acierta) {
            const Vec3 lado = Vec3::cross(d, Vec3::up()).normalized();
            const float g = azar(-0.4f, Mathf::pi + 0.4f);  // casi nunca al suelo
            a += (lado * std::cos(g) + Vec3{0, std::sin(g), 0}) * azar(0.5f, 1.2f);
        }
        Bala b;
        b.origen = b.boca = desde;
        b.direccion = enCono((a - desde).normalized(), 0.2f);
        b.danio = danio;
        juego::dispara(b);

        suena("enemigo", 4, desde, 1.0f);
        if (lejos > 22.0f) suena("lejos", 3, desde, 0.5f);
        fogonazo_[azarEntero(3)].setActive(true);
        luz_.setActive(true);
        fogonazo_queda_ = 0.045f;
        retroceso_.empuja(Vec3{55.0f, azar(-20.0f, 20.0f), 0.0f});
        if (mundo.efectos) mundo.efectos->humo(desde, frente() * 1.4f, 0.8f);
    }
    // La boca del arma (sin esqueleto, donde estaria).
    Vec3 boca() const {
        const Vec3 p = boca_.position();
        if (p.y - sitio_.y > 0.5f && Vec3::distance(p, sitio_) < 2.5f) return p;
        return sitio_ + Vec3{0, agachado_ ? 0.95f : 1.42f, 0} + frente() * 0.75f;
    }
    void apagaFogonazo() {
        for (const Entity& e : fogonazo_) e.setActive(false);
        luz_.setActive(false);
    }

    // --- El cuerpo -------------------------------------------------------------------------
    void ve(const Vec3& donde, float rapidez) {
        velocidadMaxima(rapidez);
        entity().moveTo(donde);
    }
    void velocidadMaxima(float v) {
        if (std::fabs(v - tope_) < 0.01f) return;
        tope_ = v;
        entity().setFloat("NavAgent", "speed", v);
    }
    void postura(const char* nombre, float fundido) {
        if (postura_ == nombre) return;
        postura_ = nombre;
        entity().crossFade(nombre, fundido, true);
        const bool abajo = postura_ == "Cubierto" || postura_ == "AgachadoApuntar" || postura_ == "Agachado";
        if (abajo != agachado_) {
            agachado_ = abajo;
            entity().setComponent("CapsuleCollider", Value{{"height", abajo ? 1.25f : 1.80f}, {"center", Vec3{0, abajo ? 0.625f : 0.90f, 0}}});
        }
    }

    void cuerpo(float dt) {
        const float rapidez = velocidad_.length();
        const bool corriendo = rapidez > 2.4f && tope_ > 2.5f;
        const bool apuntando = fase_ != Fase::Ronda && !corriendo;
        // Se gira hacia donde va, salvo que este apuntando a algo.
        if (rapidez > 0.4f && (corriendo || fase_ == Fase::Ronda || (fase_ == Fase::Sospecha && !lo_ve_) || (hace_ == Hace::Avanza && !lo_ve_))) {
            meta_yaw_ = rumbo(velocidad_);
        } else if (fase_ == Fase::Combate && lo_ve_ && mundo.jugador != nullptr) {
            meta_yaw_ = rumbo(mundo.jugador->pies() - sitio_);
        }
        const float gira = Mathf::deltaAngle(yaw_, meta_yaw_);
        const float tope = (fase_ == Fase::Ronda ? 170.0f : 420.0f) * dt;
        yaw_ += Mathf::clamp(gira * std::min(1.0f, 9.0f * dt), -tope, tope);
        entity().setRotation(Vec3{0.0f, yaw_, 0.0f});

        // Las piernas: la velocidad en sus ejes. Al correr, su propio clip.
        const Vec3 f = frente(), l{-f.z, 0.0f, f.x};
        entity().setAnimatorFloat("lado", Vec3::dot(velocidad_, l));
        entity().setAnimatorFloat("frente", Vec3::dot(velocidad_, f));
        if (corriendo != corria_) {
            corria_ = corriendo;
            if (corriendo) {
                postura("Correr", 0.2f);
            } else if (postura_ == "Correr") {
                postura("Apuntar", 0.25f);
            }
        }

        // El torso apunta: el arriba y abajo se reparte entre tres vertebras.
        float sube = 0.0f;
        if (apuntando && fase_ == Fase::Combate && mundo.jugador != nullptr) {
            const Vec3 d = mundo.jugador->pecho() - (sitio_ + Vec3{0, agachado_ ? 1.0f : 1.45f, 0});
            sube = std::atan2(d.y, std::sqrt(d.x * d.x + d.z * d.z)) * Mathf::rad2deg;
        }
        cabeceo_ = hacia(cabeceo_, Mathf::clamp(sube, -45.0f, 45.0f), 8.0f, dt);
        apunta_peso_ = Mathf::moveTowards(apunta_peso_, apuntando && postura_ != "Cubierto" ? 1.0f : 0.0f, dt / 0.35f);
        sacudida_.avanza(dt);
        retroceso_.avanza(dt);
        const Vec3 suma = sacudida_.valor * 0.35f + retroceso_.valor * 0.4f;
        const bool mueve = std::fabs(cabeceo_) + suma.length() > 0.15f;
        if (mueve || movia_) {
            const Vec3 parte{(cabeceo_ + suma.x) / 3.0f, suma.y / 3.0f, suma.z / 3.0f};
            entity().setBoneRotation("Spine", parte);
            entity().setBoneRotation("Spine1", parte);
            entity().setBoneRotation("Spine2", parte);
        }
        movia_ = mueve;

        // Recargar es una capa encima, solo de cintura para arriba.
        const float quiere = recarga_ > 0.12f ? 1.0f : 0.0f;
        if (std::fabs(capa_ - quiere) > 0.001f) {
            capa_ = Mathf::moveTowards(capa_, quiere, dt / 0.2f);
            entity().setLayerWeight("Torso", capa_);
        }

        // Pasos (los de cerca).
        if (rapidez > 0.5f && mundo.jugador != nullptr) {
            paso_ += rapidez * dt / (corriendo ? 1.25f : 0.8f);
            if (paso_ >= 1.0f) {
                paso_ -= 1.0f;
                if (Vec3::distance(sitio_, mundo.camara.sitio) < 26.0f) {
                    RaycastHit h;
                    if (rayo(sitio_ + Vec3{0, 0.3f, 0}, Vec3::down(), 0.9f, &h, kSolido)) {
                        const FichaSuperficie& s = ficha(superficieDe(h.entity));
                        suena(s.paso, s.pasos, sitio_, corriendo ? 0.8f : 0.45f);
                    }
                }
            }
        }
        if (lo_ve_ && !lo_veia_) visto_ = reloj_;
        lo_veia_ = lo_ve_;
    }

    // --- Morir -------------------------------------------------------------------------------
    void muere(const Golpe& g) {
        muerto_ = true;
        sueltaPuesto();
        cancelInvoke();
        apagaFogonazo();
        const Entity yo = entity();
        yo.stopMoving();
        yo.removeComponent("NavAgent");
        yo.removeComponent("CapsuleCollider");
        yo.setIKWeight("left_hand", 0.0f);
        yo.setIKWeight("feet", 0.0f);
        yo.setLayerWeight("Torso", 0.0f);
        yo.resetBones();
        // Cae como un cuerpo de verdad, empujado por la bala.
        yo.set("ragdoll", true);
        const char* hueso = g.cabeza ? "Head" : g.punto.y > sitio_.y + 1.0f ? "Spine2" : "Hips";
        const Vec3 empuje = g.direccion * (g.cabeza ? 20.0f : 42.0f) + velocidad_ * 10.0f;
        invoke([yo, empuje, hueso] { yo.addRagdollForce(empuje, hueso); }, 0.02f);
        // El arma se le cae ("Fusil suelto": otro objeto, con su propio cuerpo).
        if (suelta_.id() != 0) {
            suelta_.setParent(Entity{});
            suelta_.setPosition(arma_.position());
            suelta_.setQuaternion(Quat::lookRotation(arma_.forward(), arma_.up()));
            arma_.setActive(false);
            suelta_.setActive(true);
            suelta_.setVelocity(velocidad_ + g.direccion * 1.2f + Vec3{azar(-0.5f, 0.5f), 1.0f, azar(-0.5f, 0.5f)});
        }
        invoke([this] { suena("caida", 2, sitio_, 0.9f); }, 0.45f);
        invoke([this] {
            const Value cadera = entity().getBonePosition("Hips");
            if (mundo.efectos) mundo.efectos->charco(cadera.isNil() ? sitio_ : cadera.asVec3());
        }, 1.6f);
        for (std::size_t i = 0; i < mundo.rivales.size(); ++i) {
            if (mundo.rivales[i] == this) {
                mundo.rivales.erase(mundo.rivales.begin() + static_cast<std::ptrdiff_t>(i));
                break;
            }
        }
        mundo.blancos.erase(entity().id());
        // Los que lo ven caer se enteran.
        for (Rival* r : mundo.rivales) {
            if (Vec3::distance(r->sitio(), sitio_) < 14.0f) r->avisa(g.origen, true);
        }
        if (mundo.arbitro) mundo.arbitro->cae(this, g.cabeza);
    }

    Fase fase_ = Fase::Ronda;
    Hace hace_ = Hace::Decide;
    Entity arma_, suelta_, boca_, luz_, fogonazo_[3];
    Puesto* puesto_ = nullptr;
    Puesto* anterior_ = nullptr;
    Vec3 sitio_, velocidad_, puesto_inicial_, ultima_vez_, pista_;
    std::string postura_;
    Muelle sacudida_{{}, {}, 120.0f, 13.0f}, retroceso_{{}, {}, 260.0f, 24.0f};
    float vida_ = 100.0f, yaw_ = 0.0f, meta_yaw_ = 0.0f, cabeceo_ = 0.0f, apunta_peso_ = 0.0f, capa_ = 0.0f;
    float piensa_ = 0.0f, espera_ = 0.0f, otea_ = 2.0f, sospecha_ = 0.0f, sin_verlo_ = 100.0f, reaccion_ = 0.0f, buscando_ = 0.0f;
    float recarga_ = 0.0f, cadencia_ = 0.0f, pausa_ = 0.0f, aturdido_ = 0.0f, presion_ = 0.0f, corriendo_ = 0.0f;
    float fogonazo_queda_ = 0.0f, tope_ = 0.0f, paso_ = 0.0f, reloj_ = 0.0f, visto_ = -10.0f, lado_ = 1.0f;
    int balas_ = 30, rafaga_ = 0, punto_ = -1, asomadas_ = 0;
    bool lo_ve_ = false, lo_veia_ = false, muerto_ = false, agachado_ = false, tiene_turno_ = false, corria_ = false, movia_ = false, fue_ = false;
};

CRAMION_SCRIPT(Enemigo)
