// Por aqui entra un enemigo cuando llega su oleada.
#include "Objetivo.h"

using namespace cramion;
using namespace juego;

class Refuerzo : public Script {
public:
    static constexpr int kExecutionOrder = -60;
    Property<int> oleada{this, "oleada", 1, Range(1, 9)};
    Property<float> retraso{this, "retraso", 0.0f, Range(0, 60), Tooltip("Segundos desde que se llama a la oleada")};
    Property<Prefab> enemigo{this, "enemigo"};

    void awake() override {
        llegada_.oleada = oleada;
        llegada_.retraso = retraso;
        llegada_.prefab = Value(enemigo.get()).asString();
        llegada_.sitio = entity().position();
        llegada_.giro = entity().rotation().y;
        llegadas.push_back(&llegada_);
        Scene::preloadPrefab(llegada_.prefab);  // que no se note al llegar
    }
    void onDestroy() override { quita(llegadas, &llegada_); }

private:
    Llegada llegada_;
};

CRAMION_SCRIPT(Refuerzo)
