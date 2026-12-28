// Comun.h: lo que comparten los scripts del coche.
//
// `estado` vale para toda la partida, tambien al pasar del estudio a la
// carretera. Lo que se elige (pintura, llantas, satinado) ademas se guarda.
// Los scripts no se llaman entre ellos: cada boton de la interfaz avisa al
// objeto que hace el trabajo (su Destino y Al pulsar, en el Inspector).
#pragma once

#include <cramion/Script.h>

#include <array>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace coche {

using namespace cramion;

struct Pintura {
    const char* archivo;  // Assets/Materiales/<archivo>.crmat
    const char* nombre;
};

// Para anadir un color: duplica un .crmat de Pintura*, cambia sus valores y
// escribelo aqui; en la interfaz, copia una de las muestras de "Pinturas".
inline constexpr std::array<Pintura, 8> kPinturas{{
    {"PinturaVerde", "Verde inglés"},
    {"PinturaGrafito", "Grafito"},
    {"PinturaTitanio", "Gris titanio"},
    {"PinturaBlanco", "Blanco perla"},
    {"PinturaNegro", "Negro ónice"},
    {"PinturaAzul", "Azul cobalto"},
    {"PinturaNaranja", "Naranja volcán"},
    {"PinturaRojo", "Rojo lava"},
}};
inline constexpr std::array<const char*, 3> kLlantas{"LlantaA", "LlantaB", "LlantaC"};

// Del buje al suelo con el peso encima (los de TemplateCar.cpp): el neumatico se
// aplasta 7 mm donde pisa.
inline constexpr float kRadioDelante = 0.336f, kRadioDetras = 0.349f;

enum class Vista { Estudio, Persecucion, Capo, Interior, Rueda, Detalle, Foto };

struct Estado {
    // Lo elegido.
    int pintura = 0;
    int llantas = 1;
    bool satinado = false;
    bool leido = false;
    // Lo que pasa ahora: cada script escribe lo suyo y los demas lo leen.
    Vista vista = Vista::Estudio;
    bool paseo = false;           // conduce el piloto automatico
    float acelerador = 0.0f;      // 0..1 (Conduccion)
    float freno = 0.0f;
    bool marcha_atras = false;
    float velocidad = 0.0f;       // km/h
    float vueltas = 1000.0f;      // rpm
    float fraccion = 0.0f;        // 0 = ralenti, 1 = maximo
    int marcha = 0;
    float elevacion_sol = 30.0f;  // grados (Cielo)
    bool luces = false;           // de cruce (Luces)
    float milimetros = 45.0f;     // el objetivo de la camara (Camara)
    bool en_cabina = false;       // la camara esta dentro del coche (Camara)
};
inline Estado estado;

// La primera vez lee lo de la ultima partida.
inline void leer() {
    if (estado.leido) return;
    estado.leido = true;
    estado.pintura = Mathf::clamp(Prefs::getInt("coche.pintura", 0).asInt(), 0, static_cast<int>(kPinturas.size()) - 1);
    estado.llantas = Mathf::clamp(Prefs::getInt("coche.llantas", 1).asInt(), 0, static_cast<int>(kLlantas.size()) - 1);
    estado.satinado = Prefs::getInt("coche.satinado", 0).asInt() != 0;
}
inline void guardar() {
    Prefs::setInt("coche.pintura", estado.pintura);
    Prefs::setInt("coche.llantas", estado.llantas);
    Prefs::setInt("coche.satinado", estado.satinado ? 1 : 0);
}

// Cuanto se acerca algo a su destino en dt con esa rapidez (1/s), igual a
// cualquier tasa de fotogramas.
inline float suave(float rapidez, float dt) { return 1.0f - std::exp(-rapidez * dt); }

// Campo de vision vertical (grados) de un objetivo de tantos milimetros en una
// camara de paso universal recortada a 16:9 (36 x 20.25 mm).
inline float campoDeVision(float milimetros) { return 2.0f * std::atan(10.125f / milimetros) * Mathf::rad2deg; }

// El numero con el que acaba el nombre de un boton ("Pintura 3" -> 2), desde 0.
inline int indiceDe(const Value& boton) {
    const std::string nombre = boton.asEntity().name();
    const std::size_t i = nombre.find_last_not_of("0123456789");
    return i + 1 < nombre.size() ? std::atoi(nombre.c_str() + i + 1) - 1 : 0;
}

inline std::string texto(const char* formato, double valor) {
    char t[48];
    std::snprintf(t, sizeof(t), formato, valor);
    return t;
}

// El eje de la carretera (el Spline de "Trazado"), medido una vez cada pocos
// metros: preguntar por el en cada frame seria mucho mas caro.
class Trazado {
public:
    static constexpr float kPaso = 6.0f;  // metros entre muestras

    void medir(Entity spline) {
        eje_.clear();
        if (!spline) return;
        const float largo = spline.splineLength().asFloat();
        for (float s = 0.0f; s < largo - kPaso * 0.5f; s += kPaso) eje_.push_back(spline.splinePointAt(s).asVec3());
    }
    bool vacio() const { return eje_.size() < 8; }
    const Vec3& punto(int i) const {  // da la vuelta: es un circuito
        const int n = static_cast<int>(eje_.size());
        return eje_[static_cast<std::size_t>(((i % n) + n) % n)];
    }
    int masCerca(const Vec3& p) const {
        int mejor = 0;
        float distancia = Mathf::infinity;
        for (int i = 0; i < static_cast<int>(eje_.size()); ++i) {
            const float d = (eje_[static_cast<std::size_t>(i)] - p).sqrLength();
            if (d < distancia) {
                distancia = d;
                mejor = i;
            }
        }
        return mejor;
    }
    Vec3 rumbo(int i) const { return (punto(i + 1) - punto(i)).normalized(); }
    // `metros` por delante de la muestra i y `lado` metros a la derecha del eje.
    Vec3 al(int i, float metros, float lado) const {
        const float k = metros / kPaso;
        const int j = i + static_cast<int>(std::floor(k));
        const Vec3 derecha = Vec3::cross(rumbo(j), Vec3::up()).normalized();
        return Vec3::lerp(punto(j), punto(j + 1), k - std::floor(k)) + derecha * lado;
    }

private:
    std::vector<Vec3> eje_;
};

}  // namespace coche
