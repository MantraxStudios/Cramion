// Un botiquin, una caja de municion o el fusil de un caido: se coge al pasar
// cerca si hace falta.
#include "Comun.h"

using namespace cramion;
using namespace juego;

class Recogible : public Script {
public:
    enum class Cosa { Botiquin, Municion };
    Property<Cosa> cosa{this, "cosa", Cosa::Botiquin, Options{"Botiquin", "Municion"}};
    Property<float> cura{this, "cura", 60.0f, Range(1, 200)};
    Property<int> balas{this, "balas", 0, Range(0, 200), Tooltip("Municion: cuantas da (0 = llena la reserva)")};
    Property<bool> seQueda{this, "seQueda", false, Tooltip("El objeto sigue ahi despues de cogerlo (ya vacio)")};
    Property<float> alcance{this, "alcance", 1.5f, Range(0.5, 5)};

    void update(float dt) override {
        mira_ -= dt;
        if (cogido_ || mira_ > 0.0f || mundo.jugador == nullptr) return;
        mira_ = 0.15f;
        const Vec3 d = mundo.jugador->pies() - entity().position();
        if (d.x * d.x + d.z * d.z > alcance * alcance || std::fabs(d.y) > 1.8f) return;
        cogido_ = cosa.get() == Cosa::Botiquin ? mundo.jugador->cura(cura) : mundo.jugador->municion(balas);
        if (cogido_ && !seQueda) entity().setActive(false);
    }

private:
    float mira_ = 0.0f;
    bool cogido_ = false;
};

CRAMION_SCRIPT(Recogible)
