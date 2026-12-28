// Interfaz.cpp: lo que se ve encima del juego. Tres grupos que aparecen y se
// van con un fundido: el del estudio, el de conducir y el del modo foto.
#include "Comun.h"

using namespace cramion;
using coche::estado;
using coche::Vista;

class Interfaz : public Script {
public:
    Property<bool> en_estudio{this, "en_estudio", false};
    Property<std::string> conducir_en{this, "conducir_en", std::string("Carretera"), Tooltip("La escena del boton Conducir")};
    Property<AudioClip> toque{this, "toque"};
    Property<float> ayuda{this, "ayuda", 10.0f, Range(0, 60), Tooltip("Segundos que se ven las teclas al empezar")};

    void start() override {
        grupos_[0].objeto = hijo("Estudio UI");
        grupos_[1].objeto = hijo("Conducir UI");
        grupos_[2].objeto = hijo("Foto UI");
        grupos_[3].objeto = hijo("Ayuda");
        telon_ = hijo("Telon");
        telon_.setActive(true);
        cargando_ = hijo("Cargando");
        cargando_.setActive(false);
        nombre_ = hijo("Nombre de la pintura");
        anillo_pintura_ = hijo("Anillo pintura");
        anillo_llantas_ = hijo("Anillo llantas");
        velocidad_ = hijo("Velocidad");
        marcha_ = hijo("Marcha");
        vueltas_ = hijo("Vueltas");
        on("OnConducir", [this](const Value&) { irA(conducir_en); });
        on("OnEstudio", [this](const Value&) { irA("Main"); });
    }

    void update(float) override {
        const float dt = Mathf::min(Time::unscaledDeltaTime(), 0.05f);
        tiempo_ += dt;
        const Vista v = estado.vista;
        if (v == Vista::Foto && Input::keyDown("h")) oculta_ = !oculta_;
        if (v != Vista::Foto) oculta_ = false;
        const bool conduciendo = !en_estudio && v != Vista::Foto && v != Vista::Detalle;
        fundir(grupos_[0], en_estudio && (v == Vista::Estudio || v == Vista::Interior), dt);
        fundir(grupos_[1], conduciendo, dt);
        fundir(grupos_[2], v == Vista::Foto && !oculta_, dt);
        fundir(grupos_[3], v != Vista::Foto && v != Vista::Detalle && tiempo_ < ayuda, dt);
        if (Input::mouseButton(0, 1) && toque->valid() && UI::pointerOverUi().asBool()) Audio::playOneShot(toque, Value(), 0.5f, "UI");

        elegidos();
        if (conduciendo) cuadro();
        if (v == Vista::Foto) valoresDeFoto(vista_ != v);
        vista_ = v;
        telon(dt);
    }

private:
    struct Grupo {
        Entity objeto;
        float alfa = -1.0f;
    };
    Grupo grupos_[4];
    Entity telon_, cargando_, nombre_, anillo_pintura_, anillo_llantas_, velocidad_, marcha_, vueltas_;
    std::string destino_;
    Vista vista_ = Vista::Estudio;
    float tiempo_ = 0.0f, negro_ = 1.0f;
    int pintura_ = -1, llantas_ = -1, km_ = -1, puesta_ = -99;
    bool oculta_ = false;

    Entity hijo(const char* nombre) const { return entity().find(nombre); }

    static void fundir(Grupo& g, bool visible, float dt) {
        if (!g.objeto.valid()) return;
        const float alfa = g.alfa < 0.0f ? (visible ? 1.0f : 0.0f) : Mathf::moveTowards(g.alfa, visible ? 1.0f : 0.0f, dt * 5.0f);
        if (alfa == g.alfa) return;
        if ((alfa > 0.0f) != (g.alfa > 0.0f) || g.alfa < 0.0f) g.objeto.setActive(alfa > 0.0f);
        g.alfa = alfa;
        g.objeto.setGroupAlpha(alfa);
    }

    // El negro de entrada y de salida. La escena se cambia cuando ya no se ve nada.
    void irA(const std::string& escena) {
        if (!destino_.empty()) return;
        destino_ = escena;
        cargando_.setActive(true);
    }
    void telon(float dt) {
        if (destino_.empty() && tiempo_ < 0.35f) return;  // un respiro para que entren las texturas
        const float antes = negro_;
        negro_ = Mathf::moveTowards(negro_, destino_.empty() ? 0.0f : 1.0f, dt * (destino_.empty() ? 1.6f : 3.0f));
        if (negro_ != antes) {
            telon_.setActive(negro_ > 0.0f);
            telon_.setGroupAlpha(negro_);
        }
        if (!destino_.empty() && negro_ >= 1.0f) {
            Scene::load(destino_);
            destino_.clear();
            tiempo_ = 0.0f;
        }
    }

    void elegidos() {
        if (estado.pintura != pintura_) {
            pintura_ = estado.pintura;
            nombre_.set("text", coche::kPinturas[static_cast<std::size_t>(pintura_)].nombre);
            alrededor(anillo_pintura_, "Pintura " + std::to_string(pintura_ + 1));
        }
        if (estado.llantas != llantas_) {
            llantas_ = estado.llantas;
            alrededor(anillo_llantas_, "Llanta " + std::to_string(llantas_ + 1));
        }
    }
    void alrededor(const Entity& anillo, const std::string& boton) const {
        const Entity b = hijo(boton.c_str());
        if (anillo.valid() && b.valid()) anillo.set("uiPosition", b.get("uiPosition"));
    }

    void cuadro() {
        const int km = Mathf::roundToInt(estado.velocidad);
        if (km != km_) {
            km_ = km;
            velocidad_.set("text", std::to_string(km));
        }
        if (estado.marcha != puesta_) {
            puesta_ = estado.marcha;
            marcha_.set("text", puesta_ < 0 ? std::string("R") : puesta_ == 0 ? std::string("N") : std::to_string(puesta_));
        }
        vueltas_.set("fillAmount", 0.04f + 0.96f * estado.fraccion);
        const bool corte = estado.fraccion > 0.90f;
        vueltas_.set("color", corte ? Vec3{1.0f, 0.20f, 0.12f} : Vec3{1.0f, 1.0f, 1.0f});
    }

    void valoresDeFoto(bool recien) {
        if (recien) {
            hijo("Focal").set("value", estado.milimetros);
            hijo("Apertura").set("value", 4.0f);
            hijo("Enfoque").set("value", 0.0f);
            hijo("Exposicion").set("value", 0.0f);
            hijo("Inclinacion").set("value", 0.0f);
        }
        const auto numero = [this](const char* mando) { return static_cast<double>(hijo(mando).get("value").asFloat()); };
        const auto escribir = [this](const char* rotulo, const std::string& t) { hijo(rotulo).set("text", t); };
        const double foco = numero("Enfoque");
        const double diafragma = std::pow(2.0, numero("Apertura") * 0.5);
        escribir("Valor focal", coche::texto("%.0f mm", numero("Focal")));
        escribir("Valor apertura", diafragma > 15.0 ? std::string("Todo nítido") : coche::texto("f/%.1f", diafragma));
        escribir("Valor enfoque", foco <= 0.0 ? std::string("Auto") : coche::texto("%.1f m", foco));
        escribir("Valor exposicion", coche::texto("%+.1f EV", numero("Exposicion")));
        escribir("Valor inclinacion", coche::texto("%+.0f°", numero("Inclinacion")));
        if (const Entity h = hijo("Hora"); h.valid()) {
            const int minutos = Mathf::roundToInt(h.get("value").asFloat() * 60.0f);
            char t[16];
            std::snprintf(t, sizeof(t), "%d:%02d", minutos / 60, minutos % 60);
            escribir("Valor hora", t);
        }
    }
};

CRAMION_SCRIPT(Interfaz)
