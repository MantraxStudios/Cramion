// Graficos.cpp: el suavizado de bordes, el path tracing en tiempo real (T) y su
// calidad: la de conducir (la de ProjectSettings/Graphics.ini) y la de foto.
#include "Comun.h"

using namespace cramion;
using coche::estado;
using coche::Vista;

class Graficos : public Script {
public:
    Property<Entity> rotulo{this, "rotulo", {}, Tooltip("El texto donde se dice como esta")};

    void start() override {
        // Un coche son curvas largas y brillos finos: sin acumular fotogramas
        // tiemblan. Si el jugador no ha elegido nada, a la resolucion de la
        // pantalla y con el mejor suavizado que tenga su tarjeta.
        if (Graphics::get("upscaler").asString() == "off") {
            const bool dlss = Graphics::get("dlss_supported").asBool();
            Graphics::set("upscaler", dlss ? "dlss" : "taa");
            Graphics::set("resolution", "native");
        }
        en_estudio_ = Scene::find("Plataforma").valid();
        contar();
        on("OnTrazado", [this](const Value&) { alternarTrazado(); });
    }

    void update(float dt) override {
        if (Input::keyDown("t")) alternarTrazado();
        // Con el coche quieto o en un plano de detalle hay tiempo para cuatro
        // caminos por pixel y todos los rebotes, a la resolucion de la pantalla.
        const int foto = en_estudio_ || estado.vista == Vista::Foto || (estado.vista == Vista::Detalle && !estado.paseo) ? 1 : 0;
        if (foto != foto_) calidad(foto);
        reloj_ += dt;
        if (reloj_ > 1.0f) {
            reloj_ = 0.0f;
            contar();
        }
    }

    void alternarTrazado() {
        const bool puesto = Graphics::get("path_tracing_realtime").asBool();
        // set() devuelve false, y dice por que en la consola, si la tarjeta no puede.
        if (Graphics::set("path_tracing_realtime", !puesto).asBool()) Graphics::save();
        foto_ = -1;
        contar();
    }

private:
    float reloj_ = 0.0f;
    bool en_estudio_ = false;
    int foto_ = -1;

    void calidad(int foto) {
        foto_ = foto;
        if (!Graphics::get("path_tracing_realtime").asBool()) return;
        Graphics::set("path_tracing_realtime_samples", foto ? 4 : 2);
        Graphics::set("path_tracing_realtime_bounces", foto ? 8 : 4);
        Graphics::set("resolution", foto ? "native" : "quality");
    }

    void contar() {
        const Entity r = rotulo.get();
        if (!r) return;
        const bool puede = Graphics::get("path_tracing_realtime_supported").asBool();
        const bool puesto = Graphics::get("path_tracing_realtime").asBool();
        r.set("text", !puede ? "Path tracing: esta tarjeta no puede" : puesto ? "Path tracing: sí" : "Path tracing: no");
    }
};

CRAMION_SCRIPT(Graficos)
