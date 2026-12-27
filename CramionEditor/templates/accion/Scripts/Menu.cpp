// El menu de pausa (Escape), los ajustes y la pantalla del final. Los ajustes
// se guardan entre partidas: sensibilidad, eje Y y volumen en Prefs; la
// calidad, con los de la configuracion grafica del jugador.
#include "Comun.h"
#include "Menu.h"

using namespace cramion;
using namespace juego;

class Menu : public Script, public PantallaMenu {
public:
    void awake() override {
        menu = this;
        panel_ = entity().find("Pausa").asEntity();
        final_ = entity().find("Final").asEntity();
        on("OnContinuar", [this](const Value&) { pausa(false); });
        on("OnReiniciar", [this](const Value&) { reinicia(); });
        on("OnSalir", [](const Value&) { Game::quit(); });
        on("OnSensibilidad", [this](const Value& v) {
            Prefs::setFloat("sensibilidad", v.asFloat(1.0f));
            entity().find("Sensibilidad valor").asEntity().set("text", decimal(v.asFloat(1.0f)));
            if (mundo.jugador) mundo.jugador->ajustes();
        });
        on("OnVolumen", [](const Value& v) {
            Prefs::setFloat("volumen", v.asFloat(1.0f));
            Audio::setVolume(v.asFloat(1.0f));
        });
        on("OnInvertir", [](const Value& v) {
            Prefs::setInt("invertir", v.asBool() ? 1 : 0);
            if (mundo.jugador) mundo.jugador->ajustes();
        });
        on("OnCalidad", [](const Value& v) {
            static const char* niveles[] = {"Baja", "Media", "Alta", "Ultra"};
            Graphics::setQuality(niveles[Mathf::clamp(v.asInt(3) - 1, 0, 3)]);
            Graphics::save();
        });
    }
    void start() override {
        const float s = Prefs::getFloat("sensibilidad", 1.0f).asFloat(1.0f), v = Prefs::getFloat("volumen", 1.0f).asFloat(1.0f);
        entity().find("Sensibilidad").asEntity().set("value", s);
        entity().find("Sensibilidad valor").asEntity().set("text", decimal(s));
        entity().find("Volumen").asEntity().set("value", v);
        entity().find("Invertir").asEntity().set("value", Prefs::getInt("invertir", 0).asInt() != 0 ? 1 : 0);
        Audio::setVolume(v);
        const std::string q = Graphics::getQuality().asString();
        const int i = q == "Baja" ? 1 : q == "Media" ? 2 : q == "Ultra" ? 4 : 3;
        entity().find("Calidad").asEntity().set("dropdownValue", i);
        panel_.setActive(false);
        final_.setActive(false);
        Input::lockCursor(true);
    }
    void onDestroy() override {
        if (menu == this) menu = nullptr;
    }

    void update(float) override {
        if (acabada_) {
            if (Input::keyDown("Enter") || Input::keyDown("R") || Input::getGamepadButtonDown("a").asBool()) reinicia();
            return;
        }
        if (Input::keyDown("Escape") || Input::keyDown("P") || Input::getGamepadButtonDown("start").asBool()) pausa(!mundo.pausa);
    }

    void pausa(bool si) override {
        if (si == mundo.pausa || acabada_) return;
        mundo.pausa = si;
        panel_.setActive(si);
        if (mundo.marcador) mundo.marcador->ver(!si);
        Time::setTimeScale(si ? 0.0f : 1.0f);
        Input::lockCursor(!si);
        Audio::setLowPass(si, 700);
        suena(si ? "ui_pulsa" : "ui_pasa", 0, 0.8f, "UI");
        if (si) UI::select(entity().find("Boton continuar").asEntity());
    }
    void fin(bool ganada, const std::string& titulo, const std::string& texto) override {
        acabada_ = true;
        final_.setActive(true);
        const Entity t = entity().find("Final titulo").asEntity();
        t.set("text", titulo);
        t.set("color", ganada ? Vec3{0.96f, 0.97f, 0.98f} : Vec3{0.93f, 0.24f, 0.17f});
        entity().find("Final texto").asEntity().set("text", texto);
        startCoroutine(aparece(final_));
        Input::lockCursor(false);
        UI::select(entity().find("Boton otra vez").asEntity());
    }

private:
    static std::string decimal(float v) {
        char t[16];
        std::snprintf(t, sizeof(t), "%.2f", static_cast<double>(v));
        return t;
    }
    Task<> aparece(Entity grupo) {
        for (float a = 0.0f; a < 1.0f; a += Time::unscaledDeltaTime() * 1.6f) {
            grupo.set("groupAlpha", a);
            co_await nextFrame();
        }
        grupo.set("groupAlpha", 1.0f);
    }
    void reinicia() {
        Audio::setLowPass(false, 700);
        Time::setTimeScale(1.0f);
        const std::string escena = Scene::name().asString();
        Scene::load(escena.empty() ? std::string("Main") : escena);
    }

    Entity panel_, final_;
    bool acabada_ = false;
};

CRAMION_SCRIPT(Menu)
