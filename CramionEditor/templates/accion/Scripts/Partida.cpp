// La partida: lleva los objetivos en orden, llama a los refuerzos, cuenta lo
// que pasa y decide cuando se gana o se pierde. La musica de tension sube
// cuando hay enemigos encima. Va en el objeto "Juego", con el menu (Menu.cpp).
#include "Menu.h"
#include "Objetivo.h"

#include <cstdio>

using namespace cramion;
using namespace juego;

class Partida : public Script, public Arbitro {
public:
    static constexpr int kExecutionOrder = -100;
    Property<std::string> titulo{this, "titulo", "NAVE 7"};
    Property<std::string> lugar{this, "lugar", ""};

    void awake() override {
        mundo.arbitro = this;
        mundo.superficies.clear();
        mundo.asomados = 0;
        mundo.pausa = false;
        Time::setTimeScale(1.0f);
    }
    void start() override {
        std::sort(metas.begin(), metas.end(), [](const Meta* a, const Meta* b) { return a->orden < b->orden; });
        tension_ = Scene::find("Tension");
        sirena_ = Scene::find("Sirena");
        if (mundo.marcador) {
            mundo.marcador->telon(0.0f, 1.6f);
            mundo.marcador->cartel(titulo, lugar, 4.5f);
        }
        invoke([this] { siguiente(); }, 0.6f);
        startCoroutine(reflejos());
    }
    void onDestroy() override {
        if (mundo.arbitro == this) mundo.arbitro = nullptr;
        mundo.piloto = nullptr;
    }

    // Los reflejos de dentro se hornean con el telon aun echado (es un tiron de
    // medio segundo) y con algun frame ya dibujado: antes no se puede. Si los
    // horneas en el editor y guardas la escena, quita esto.
    Task<> reflejos() {
        for (int veces = 0; veces < 5; ++veces) {
            for (int i = 0; i < 4; ++i) co_await nextFrame();
            if (Graphics::bakeReflectionProbes().asInt(-1) >= 0) co_return;
        }
    }

    // --- Arbitro ---
    bool jugando() const override { return !acabada_ && tiempo_ > 2.5f; }  // un respiro al empezar
    void tiro(bool acerto) override {
        ++tiros_;
        if (acerto) ++aciertos_;
    }
    void cae(Rival*, bool cabeza) override {
        ++bajas_;
        if (cabeza) ++cabezas_;
    }
    void muereJugador() override {
        if (acabada_) return;
        acabada_ = true;
        if (mundo.marcador) {
            mundo.marcador->aviso("", "", 0.0f);
            mundo.marcador->marcas({});
            mundo.marcador->ver(false);
        }
        invoke([this] {
            suena("ui_mal", 0, 0.8f, "UI");
            if (menu) menu->fin(false, "HAS CAÍDO", resumen());
        }, 1.7f);
    }

    void update(float dt) override {
        if (dt <= 0.0f) return;
        if (!acabada_) tiempo_ += dt;
        musica(dt);
        if (acabada_ || mundo.jugador == nullptr || orden_ == 0) return;
        const Vec3 yo = mundo.jugador->pies();
        bool avisa = false, quedan = false;
        for (Meta* m : metas) {
            if (m->orden != orden_ || m->cumplido) continue;
            quedan = true;
            const Vec3 d = yo - m->sitio;
            const bool cerca = d.x * d.x + d.z * d.z < m->radio * m->radio && std::fabs(d.y) < 2.2f;
            switch (m->tipo) {
                case Meta::Tipo::Llegar:
                    if (cerca) cumple(*m);
                    break;
                case Meta::Tipo::Limpiar:
                    if (mundo.rivales.empty() && pendientes_ == 0) cumple(*m);
                    break;
                case Meta::Tipo::Usar: {
                    if (!cerca || avisa) break;
                    avisa = true;
                    const bool usa = mundo.usa;
                    if (usa && !mundo.pausa) {
                        if (!m->llamo && m->oleada > 0) {
                            m->llamo = true;
                            refuerzos(m->oleada);
                        }
                        m->hecho += dt;
                        pitido_ -= dt;
                        if (pitido_ <= 0.0f) {
                            pitido_ = 1.0f;
                            suena("ui_pasa", 0, 0.5f, "UI");
                        }
                    } else {
                        m->hecho = std::max(0.0f, m->hecho - dt * 0.35f);
                    }
                    if (mundo.marcador) mundo.marcador->aviso("E", m->aviso, m->segundos > 0.0f ? m->hecho / m->segundos : 0.0f);
                    if (m->hecho >= m->segundos && usa) cumple(*m);
                    break;
                }
            }
        }
        if (!avisa && avisaba_ && mundo.marcador) mundo.marcador->aviso("", "", 0.0f);
        avisaba_ = avisa;
        if (!quedan) siguiente();
    }


private:
    void cumple(Meta& m) {
        m.cumplido = true;
        suena("ui_objetivo", 0, 0.8f, "UI");
        ponMarcas();
    }
    void siguiente() {
        int nuevo = 0;
        for (const Meta* m : metas) {
            if (m->cumplido) continue;
            nuevo = m->orden;
            break;
        }
        if (nuevo == 0) {
            if (orden_ != 0) gana();
            return;
        }
        if (nuevo == orden_) return;
        const bool primero = orden_ == 0;
        orden_ = nuevo;
        bool dicho = false;
        for (Meta* m : metas) {
            if (m->orden != orden_) continue;
            if (!dicho && mundo.marcador) {
                mundo.marcador->objetivo(m->texto);
                if (!primero) mundo.marcador->cartel("NUEVO OBJETIVO", m->texto, 3.2f);
            }
            dicho = true;
            // Los de "Usar" llaman a los suyos al empezar; los demas, ya.
            if (m->oleada > 0 && m->tipo != Meta::Tipo::Usar && !m->llamo) {
                m->llamo = true;
                invoke([this, m] { refuerzos(m->oleada); }, primero ? 0.0f : 3.4f);
            }
        }
        ponMarcas();
    }
    void ponMarcas() {
        std::vector<Vec3> sitios;
        for (const Meta* m : metas) {
            if (m->orden == orden_ && !m->cumplido && m->tipo != Meta::Tipo::Limpiar) sitios.push_back(m->sitio + Vec3{0, 0.9f, 0});
        }
        if (mundo.marcador) mundo.marcador->marcas(sitios);
    }
    void refuerzos(int oleada) {
        bool alguno = false;
        for (const Llegada* l : llegadas) {
            if (l->oleada != oleada) continue;
            alguno = true;
            ++pendientes_;
            const Llegada datos = *l;
            invoke([this, datos] {
                --pendientes_;
                if (acabada_) return;
                Scene::instantiate(datos.prefab, datos.sitio, Vec3{0, datos.giro, 0});
                // Llegan sabiendo donde estas.
                invoke([datos] {
                    if (mundo.jugador == nullptr) return;
                    for (Rival* r : mundo.rivales) {
                        if (Vec3::distance(r->sitio(), datos.sitio) < 3.0f) r->avisa(mundo.jugador->pies(), true);
                    }
                }, 0.2f);
            }, datos.retraso);
        }
        if (!alguno) return;
        if (mundo.marcador) mundo.marcador->cartel("REFUERZOS ENEMIGOS", "Vienen hacia aquí", 3.0f);
        if (sirena_.id() != 0) {
            sirena_.playSound();
            invoke([this] { sirena_.stopSound(); }, 12.8f);
        }
    }
    void gana() {
        if (acabada_) return;
        acabada_ = true;
        if (mundo.jugador) mundo.jugador->controla(false);
        if (mundo.marcador) {
            mundo.marcador->marcas({});
            mundo.marcador->aviso("", "", 0.0f);
            mundo.marcador->ver(false);
        }
        suena("ui_objetivo", 0, 1.0f, "UI");
        invoke([this] {
            if (menu) menu->fin(true, "MISIÓN CUMPLIDA", resumen());
        }, 1.2f);
    }
    std::string resumen() const {
        char t[256];
        const int s = static_cast<int>(tiempo_);
        std::snprintf(t, sizeof(t), "Tiempo  %d:%02d\nEnemigos abatidos  %d   (%d en la cabeza)\nPuntería  %d %%", s / 60, s % 60, bajas_, cabezas_,
                      tiros_ > 0 ? aciertos_ * 100 / tiros_ : 0);
        return t;
    }
    void musica(float dt) {
        // Hay tension si te estan disparando o te buscan de cerca.
        float quiere = 0.0f;
        if (!acabada_ && mundo.asomados > 0) quiere = 1.0f;
        caliente_ = quiere > 0.0f ? 7.0f : caliente_ - dt;
        const float meta = caliente_ > 0.0f && !acabada_ ? 0.42f : 0.0f;
        const float antes = volumen_;
        volumen_ = Mathf::moveTowards(volumen_, meta, dt * (meta > volumen_ ? 0.30f : 0.10f));
        if (tension_.id() != 0 && std::fabs(volumen_ - puesto_) > 0.01f) {
            puesto_ = volumen_;
            tension_.setFloat("AudioSource", "volume", volumen_);
        }
        (void)antes;
    }

    Entity tension_, sirena_;
    int orden_ = 0, tiros_ = 0, aciertos_ = 0, bajas_ = 0, cabezas_ = 0, pendientes_ = 0;
    float tiempo_ = 0.0f, pitido_ = 0.0f, caliente_ = 0.0f, volumen_ = 0.0f, puesto_ = -1.0f;
    bool acabada_ = false, avisaba_ = false;
};

CRAMION_SCRIPT(Partida)
