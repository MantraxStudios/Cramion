// Instrumentos.cpp: lo que cambia en la pantalla del cuadro: la aguja de las
// vueltas, la velocidad y la marcha. Solo mientras la camara esta en la cabina:
// desde fuera no se ve y se ahorra pintarlo.
#include "Comun.h"

using namespace cramion;
using coche::estado;

class Instrumentos : public Script {
public:
    void start() override {
        cara_ = entity().find("Cuadro digital");
        aguja_ = cara_.find("Cuadro aguja");
        km_ = cara_.find("Cuadro km");
        marcha_ = cara_.find("Cuadro marcha");
        arrancado_ = entity().parent().has("Vehicle");  // en el estudio esta parado
        cara_.setActive(false);
    }

    // Despues de Conduccion.cpp: lo de este frame.
    void lateUpdate(float) override {
        if (estado.en_cabina != cara_.active()) cara_.setActive(estado.en_cabina);
        if (!estado.en_cabina) return;
        // La esfera va de 0 a 9000 en 240 grados, desde abajo a la izquierda.
        const float vueltas = arrancado_ ? Mathf::clamp(estado.vueltas, 0.0f, 9000.0f) : 0.0f;
        aguja_.setUiRotation(210.0f - vueltas / 9000.0f * 240.0f);
        const int km = arrancado_ ? Mathf::roundToInt(estado.velocidad) : 0;
        if (km != puesto_) km_.set("text", std::to_string(km));
        puesto_ = km;
        const int marcha = arrancado_ ? estado.marcha : -9;
        if (marcha == puesta_) return;
        puesta_ = marcha;
        marcha_.set("text", marcha == -9 ? std::string("P") : marcha < 0 ? std::string("R") : marcha == 0 ? std::string("N") : std::to_string(marcha));
    }

private:
    Entity cara_, aguja_, km_, marcha_;
    bool arrancado_ = false;
    int puesto_ = -1, puesta_ = -99;
};

CRAMION_SCRIPT(Instrumentos)
