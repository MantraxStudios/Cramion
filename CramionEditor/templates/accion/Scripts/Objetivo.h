// Un objetivo de la partida y un punto de refuerzos: los pone la escena
// (Objetivo.cpp, Refuerzo.cpp) y los lleva Partida.cpp.
#pragma once

#include "Comun.h"

namespace juego {

struct Meta {
    enum class Tipo { Llegar, Usar, Limpiar };
    Tipo tipo = Tipo::Llegar;
    int orden = 1;
    std::string texto, aviso;
    float radio = 2.0f, segundos = 0.0f;
    int oleada = 0;           // refuerzos que llegan al empezar a usarlo
    Vec3 sitio;
    Entity quien;
    float hecho = 0.0f;       // segundos usado
    bool cumplido = false, llamo = false;
};
struct Llegada {
    int oleada = 1;
    float retraso = 0.0f;
    std::string prefab;
    Vec3 sitio;
    float giro = 0.0f;
};
inline std::vector<Meta*> metas;
inline std::vector<Llegada*> llegadas;

template <typename T>
void quita(std::vector<T*>& lista, const T* que) {
    for (std::size_t i = 0; i < lista.size(); ++i) {
        if (lista[i] != que) continue;
        lista.erase(lista.begin() + static_cast<std::ptrdiff_t>(i));
        return;
    }
}

}  // namespace juego
