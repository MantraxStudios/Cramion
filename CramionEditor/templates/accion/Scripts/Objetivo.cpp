// Lo que hay que hacer. La partida los cumple por `orden`; los que tienen el
// mismo se pueden hacer en cualquier orden (sabotear tres generadores).
//   Llegar    entrar en el radio
//   Usar      mantener E cerca durante unos segundos
//   Limpiar   que no quede ningun enemigo
#include "Objetivo.h"

using namespace cramion;
using namespace juego;

class Objetivo : public Script {
public:
    static constexpr int kExecutionOrder = -60;
    Property<int> orden{this, "orden", 1, Range(1, 20)};
    Property<Meta::Tipo> tipo{this, "tipo", Meta::Tipo::Llegar, Options{"Llegar", "Usar", "Limpiar"}};
    Property<std::string> texto{this, "texto", "", Tooltip("Lo que dice la interfaz mientras es el actual")};
    Property<std::string> aviso{this, "aviso", "", Tooltip("Usar: lo que hace la E")};
    Property<float> radio{this, "radio", 2.0f, Range(0.3, 30)};
    Property<float> segundos{this, "segundos", 0.0f, Range(0, 60), Tooltip("Usar: cuanto hay que mantener la E")};
    Property<int> oleada{this, "oleada", 0, Range(0, 9), Tooltip("Refuerzos que llegan al empezarlo (Usar: al pulsar la E). 0 = ninguno")};

    void awake() override {
        meta_.orden = orden;
        meta_.tipo = tipo;
        meta_.texto = texto;
        meta_.aviso = aviso;
        meta_.radio = radio;
        meta_.segundos = segundos;
        meta_.oleada = oleada;
        meta_.sitio = entity().position();
        meta_.quien = entity();
        metas.push_back(&meta_);
    }
    void onDestroy() override { quita(metas, &meta_); }

private:
    Meta meta_;
};

CRAMION_SCRIPT(Objetivo)
