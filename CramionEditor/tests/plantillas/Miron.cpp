// Camara de pruebas para mirar de cerca a un personaje (no va en el proyecto que
// se crea). En la consola: prueba.miron = -1 nada, 0, 1... ese enemigo, 100 el
// jugador; prueba.lejos, prueba.giro (grados, respecto a su frente) y prueba.alto.
#include "Comun.h"

using namespace cramion;
using namespace juego;

static CVar<int> cual{"prueba.miron", -1, "A quien mira la camara de pruebas"};
static CVar<float> lejos{"prueba.lejos", 2.6f, "Metros"};
static CVar<float> giro{"prueba.giro", 35.0f, "Grados desde su frente"};
static CVar<float> alto{"prueba.alto", 1.1f, "Altura a la que mira"};

class Miron : public Script {
public:
    bool mirando_ = false;
    void lateUpdate(float) override {
        const int n = cual;
        if (n < 0) {
            if (!mirando_) return;
            mirando_ = false;
            Scene::find("Main Camera").setActive(true);
            Scene::find("Camara Miron").setActive(false);
            return;
        }
        Vec3 sitio;
        float yaw = 0.0f;
        if (n >= 100) {
            if (mundo.jugador == nullptr) return;
            sitio = mundo.jugador->pies();
            const Entity cuerpo = Scene::find("Cuerpo");
            yaw = Scene::find("Jugador").rotation().y + (cuerpo.id() != 0 ? cuerpo.rotation().y : 0.0f);
        } else {
            if (mundo.rivales.empty()) return;
            Rival* r = mundo.rivales[static_cast<std::size_t>(n) % mundo.rivales.size()];
            sitio = r->sitio();
            const Value todos = Scene::findAllWithTag("Enemigo");
            for (std::size_t i = 0; i < todos.size(); ++i) {
                const Entity e = todos[i].asEntity();
                if (Vec3::distance(e.position(), sitio) < 0.2f) yaw = e.rotation().y;
            }
        }
        const float a = (yaw + giro) * Mathf::deg2rad;
        const Vec3 centro = sitio + Vec3{0, alto, 0};
        // Su propia camara (la crean las pruebas): la del juego la mueve el jugador.
        Entity camara = Scene::find("Camara Miron");
        if (!mirando_) {
            mirando_ = true;
            camara.setActive(true);
            Scene::find("Main Camera").setActive(false);
        }
        camara.setPosition(centro + Vec3{-std::sin(a), 0.12f, -std::cos(a)} * lejos.get());
        camara.lookAt(centro);
    }
};
CRAMION_SCRIPT(Miron)
