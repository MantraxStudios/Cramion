// Una cama de sonido (el viento del patio, el zumbido de la nave) que sube al
// entrar en su zona y baja al salir. Va con un AudioSource 2D en bucle; la
// posicion de la entidad es el centro de la zona.
#include "Comun.h"

using namespace cramion;
using namespace juego;

class Ambiente : public Script {
public:
    Property<Vec3> medida{this, "medida", Vec3{20, 8, 20}, Tooltip("Tamano de la zona (m)")};
    Property<float> dentro{this, "dentro", 0.6f, Range(0, 2), Tooltip("Volumen dentro")};
    Property<float> fuera{this, "fuera", 0.1f, Range(0, 2), Tooltip("Volumen fuera")};

    void start() override {
        centro_ = entity().position();
        volumen_ = -1.0f;
    }
    void update(float dt) override {
        espera_ -= dt;
        if (espera_ > 0.0f) return;
        espera_ = 0.1f;
        // Cuanto se sale de la caja: se funde en los tres primeros metros.
        const Vec3 d = mundo.camara.sitio - centro_, m = medida.get() * 0.5f;
        const float sale = std::max({std::fabs(d.x) - m.x, std::fabs(d.y) - m.y, std::fabs(d.z) - m.z, 0.0f});
        const float meta = Mathf::lerp(dentro, fuera, Mathf::clamp01(sale / 3.0f));
        const float nuevo = volumen_ < 0.0f ? meta : Mathf::moveTowards(volumen_, meta, 0.08f);
        if (std::fabs(nuevo - volumen_) < 0.005f) return;
        volumen_ = nuevo;
        entity().setFloat("AudioSource", "volume", nuevo);
    }

private:
    Vec3 centro_;
    float volumen_ = -1.0f, espera_ = 0.0f;
};

CRAMION_SCRIPT(Ambiente)
