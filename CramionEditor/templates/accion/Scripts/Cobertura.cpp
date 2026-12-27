// Un sitio para cubrirse. Su delante (-Z) mira hacia el peligro del que tapa.
// Lo usan los enemigos y, en tercera persona, el jugador.
#include "Comun.h"

using namespace cramion;
using namespace juego;

class Cobertura : public Script {
public:
    static constexpr int kExecutionOrder = -60;
    Property<bool> alta{this, "alta", false, Tooltip("Alta: se esta de pie y se asoma de lado. Baja: agachado y se asoma por encima")};

    void awake() override {
        puesto_.sitio = entity().position();
        puesto_.peligro = entity().forward();
        puesto_.alto = alta;
        mundo.puestos.push_back(&puesto_);
    }
    void onDestroy() override {
        for (std::size_t i = 0; i < mundo.puestos.size(); ++i) {
            if (mundo.puestos[i] != &puesto_) continue;
            mundo.puestos.erase(mundo.puestos.begin() + static_cast<std::ptrdiff_t>(i));
            break;
        }
    }

private:
    Puesto puesto_;
};

CRAMION_SCRIPT(Cobertura)
