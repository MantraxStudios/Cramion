// Juega solo las plantillas de accion (pruebas y capturas; no va en el proyecto
// que se crea): anda hasta el objetivo por la malla de navegacion, dispara a
// quien ve, recarga y usa lo que haya que usar. Maneja el juego por los mismos
// Mandos que el teclado, asi que lo que hace el lo puede hacer una persona.
#include "Menu.h"
#include "Objetivo.h"

using namespace cramion;
using namespace juego;

// Para mirar una animacion o el arma de cerca, en vez de jugar: 1 quieto, 2 apuntar,
// 3 agachado, 4 agachado y apuntando, 5 apuntar andando de lado, 6 apuntar hacia
// atras, 7 correr en circulo, 8 disparar apuntando, 9 recargar, 10 voltereta, 11
// cubrirse, 12 asomarse, 13 disparar desde la cadera, 14 andar, 15 saltar,
// 16 la otra arma. (Con Miron.cpp se elige desde donde se ve.)
static CVar<int> gesto{"prueba.gesto", 0, "Lo que hace el piloto de pruebas en vez de jugar"};
static CVar<float> alcance{"prueba.alcance", 48.0f, "Metros a los que el piloto de pruebas empieza a disparar"};
static CVar<bool> cadera{"prueba.cadera", false, "El piloto de pruebas dispara sin apuntar"};
static CVar<bool> aguanta{"prueba.aguanta", false, "Al piloto de pruebas se le cura cada segundo"};

class Piloto : public Script {
public:
    Property<bool> quieto{this, "quieto", false, Tooltip("Solo mira y dispara: no anda")};
    Property<float> pulso{this, "pulso", 1.0f, Range(0.1, 5), Tooltip("Mas = apunta mejor")};

    void awake() override {
        mundo.piloto = [this](Mandos& m) { lleva(m); };
    }
    void onDestroy() override { mundo.piloto = nullptr; }

private:
    void lleva(Mandos& m) {
        Protagonista* j = mundo.jugador;
        const float dt = Time::deltaTime();
        if (j == nullptr || !j->vivo() || dt <= 0.0f) return;
        reloj_ += dt;
        cura_ -= dt;
        if (aguanta && cura_ <= 0.0f) {
            cura_ = 1.0f;
            j->cura(100.0f);
        }
        if (gesto != 0) {
            posa(m, dt);
            return;
        }
        antes_ = 0;
        const Vec3 pies = j->pies(), ojos = mundo.camara.sitio;

        busca_ -= dt;
        if (busca_ <= 0.0f) {
            busca_ = 0.2f;
            blanco_ = nullptr;
            float cerca = alcance;
            for (Rival* r : mundo.rivales) {
                const float d = Vec3::distance(r->sitio(), pies);
                if (!r->vivo() || d > cerca || !despejado(ojos, r->cabeza())) continue;
                cerca = d;
                blanco_ = r;
            }
        }
        bool sigue = false;
        for (Rival* r : mundo.rivales) sigue = sigue || r == blanco_;
        if (!sigue || (blanco_ != nullptr && !blanco_->vivo())) blanco_ = nullptr;

        camino(pies, dt);
        Vec3 hacia_donde = quieto || camino_.empty() ? Vec3{} : camino_.front() - pies;
        hacia_donde.y = 0.0f;

        if (blanco_ != nullptr) {
            // Al pecho; si solo asoma la cabeza, a la cabeza.
            const Vec3 pecho = blanco_->cabeza() - Vec3{0.0f, 0.34f, 0.0f};
            const Vec3 punto = despejado(ojos, pecho) ? pecho : blanco_->cabeza();
            const float lejos = Vec3::distance(punto, ojos);
            const float fuera = gira(m, punto, dt, 9.0f * pulso);
            visto_ += dt;
            m.apuntar = lejos > 3.5f && !cadera;
            const bool rafaga = std::fmod(reloj_, 0.85f) < (lejos > 14.0f ? 0.30f : 0.55f);
            m.disparar = fuera < 1.0f + 14.0f / lejos && visto_ > 0.35f && rafaga;
            m.disparar_pulsa = m.disparar && !apretado_;
            const float vaiven = std::sin(reloj_ * 1.7f);
            if (!quieto) m.mover = Vec2{vaiven * 0.7f, lejos > 16.0f ? 0.55f : 0.0f};
            if (!quieto && visto_ > 6.0f && hacia_donde.length() > 0.05f) m.mover = haciaAlli(hacia_donde);  // no se queda ahi para siempre
        } else {
            visto_ = 0.0f;
            const Meta* meta = destino();
            const bool alli = meta != nullptr && Vec3::distance(meta->sitio, pies) < meta->radio * 0.7f;
            if (alli && meta->tipo == Meta::Tipo::Usar) {
                m.usar = true;
                gira(m, meta->sitio + Vec3{0.0f, 1.1f, 0.0f}, dt, 4.0f);
            } else if (hacia_donde.length() > 0.05f) {
                gira(m, ojos + hacia_donde.normalized() * 6.0f - Vec3{0.0f, 0.25f, 0.0f}, dt, 5.0f);
                m.mover = haciaAlli(hacia_donde);
                m.correr = m.mover.y > 0.9f && hacia_donde.length() > 3.0f;
            }
            recarga_ -= dt;
            if (recarga_ <= 0.0f) {  // entre combate y combate, el cargador lleno
                recarga_ = 6.0f;
                m.recargar = true;
            }
        }
        apretado_ = m.disparar;
    }

    // Las teclas que llevan en esa direccion con la vista como esta.
    static Vec2 haciaAlli(const Vec3& hacia_donde) {
        const Vec3 d = hacia_donde.normalized();
        Vec3 f = mundo.camara.adelante;
        f.y = 0.0f;
        f = f.normalized();
        return Vec2{Vec3::dot(d, Vec3{-f.z, 0.0f, f.x}), Vec3::dot(d, f)};
    }

    void posa(Mandos& m, float dt) {
        const int g = gesto;
        const bool nuevo = g != antes_;
        antes_ = g;
        const float vaiven = std::fmod(reloj_, 3.0f) < 1.5f ? 1.0f : -1.0f;
        m.apuntar = g == 2 || g == 4 || g == 5 || g == 6 || g == 8 || g == 12;
        m.agachar = g == 3 || g == 4;
        m.disparar = g == 8 || g == 13;
        m.disparar_pulsa = m.disparar && !apretado_;
        apretado_ = m.disparar;
        if (g == 5) m.mover = Vec2{vaiven, 0.0f};
        if (g == 6) m.mover = Vec2{0.0f, -vaiven};
        if (g == 7) {
            m.mover = Vec2{0.0f, 1.0f};
            m.mirar = Vec2{95.0f * dt, 0.0f};
            m.correr = true;
        }
        if (g == 14) {
            m.mover = Vec2{0.0f, 1.0f};
            m.mirar = Vec2{60.0f * dt, 0.0f};
        }
        if (g == 16 && nuevo) m.arma = -1;
        if (g == 17 && nuevo && menu) menu->pausa(true);
        if (g == 18 && nuevo) {  // que lo maten
            Golpe tiro;
            tiro.danio = 999.0f;
            tiro.punto = mundo.jugador->pecho();
            tiro.direccion = Vec3{0, 0, 1};
            tiro.origen = tiro.punto - tiro.direccion * 6.0f;
            mundo.jugador->recibe(tiro);
        }
        cada_ -= dt;
        if (nuevo) cada_ = 0.0f;
        if (cada_ > 0.0f) return;
        cada_ = 2.6f;
        m.recargar = g == 9;
        m.voltereta = g == 10;
        m.saltar = g == 15;
        m.cubrirse = nuevo && g == 11;
    }

    // Gira la vista hacia un punto; devuelve los grados que faltan.
    float gira(Mandos& m, const Vec3& punto, float dt, float prisa) {
        const Vec3 d = (punto - mundo.camara.sitio).normalized(), f = mundo.camara.adelante;
        const float giro = Mathf::deltaAngle(std::atan2(-f.x, -f.z) * Mathf::rad2deg, std::atan2(-d.x, -d.z) * Mathf::rad2deg);
        const float alza = (std::asin(Mathf::clamp(d.y, -1.0f, 1.0f)) - std::asin(Mathf::clamp(f.y, -1.0f, 1.0f))) * Mathf::rad2deg;
        const float k = 1.0f - std::exp(-prisa * dt), tope = 420.0f * dt;
        m.mirar = Vec2{Mathf::clamp(giro * k, -tope, tope), Mathf::clamp(alza * k, -tope, tope)};
        return Vec3::angle(d, f);
    }

    const Meta* destino() const {
        const Meta* mejor = nullptr;
        for (const Meta* m : metas) {
            if (m->cumplido) continue;
            if (mejor == nullptr || m->orden < mejor->orden ||
                (m->orden == mejor->orden && Vec3::distance(m->sitio, mundo.jugador->pies()) < Vec3::distance(mejor->sitio, mundo.jugador->pies()))) {
                mejor = m;
            }
        }
        return mejor;
    }

    void camino(const Vec3& pies, float dt) {
        while (!camino_.empty()) {
            const Vec3 d = camino_.front() - pies;
            if (d.x * d.x + d.z * d.z > 0.35f * 0.35f) break;
            camino_.erase(camino_.begin());
        }
        traza_ -= dt;
        if (traza_ > 0.0f) return;
        traza_ = 0.6f;
        const Meta* meta = destino();
        if (meta == nullptr) return;
        const Value puntos = Navigation::findPath(pies, meta->sitio);
        camino_.clear();
        for (std::size_t i = 1; i < puntos.size(); ++i) camino_.push_back(puntos[i].asVec3());
    }

    std::vector<Vec3> camino_;
    Rival* blanco_ = nullptr;
    float reloj_ = 0.0f, busca_ = 0.0f, traza_ = 0.0f, visto_ = 0.0f, recarga_ = 3.0f;
    bool apretado_ = false;
    int antes_ = 0;
    float cada_ = 0.0f, cura_ = 0.0f;
};
CRAMION_SCRIPT(Piloto)
