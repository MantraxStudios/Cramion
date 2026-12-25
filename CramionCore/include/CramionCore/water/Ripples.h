#ifndef CRAMION_CORE_WATER_RIPPLES_H
#define CRAMION_CORE_WATER_RIPPLES_H

// Ondas de lo que se mueve por el agua: un cuerpo aparta agua, y de ahi salen
// los anillos y la estela. Son de centimetros, como en la vida real: se notan
// por el brillo de la superficie, no por su altura.
//
//   rippleSource      cuanta agua aparta un cuerpo entre dos instantes, segun
//                     lo que ocupa y su velocidad (la calcula RenderSync).
//   RippleSimulation  la rejilla de alturas. La que se ve la mueve la GPU
//                     (CramionFX, water_ripples.comp); esta es la MISMA cuenta
//                     en la CPU, para probarla sin pantalla.
//
// Cada onda va a su velocidad (las cortas, mas despacio): la fuerza que
// devuelve el agua a su sitio es g * raiz(-laplaciana), en un nucleo de 13 x 13
// celdas que ni crea ni pierde agua. Lo solido no deja pasar nada: las ondas
// chocan y rebotan; donde hay poco fondo se frenan y se apagan.
//
// La ola que llega de fuera (el oleaje, `incoming`) tampoco atraviesa lo solido: lo
// que empujaria a traves de la pared se queda delante, sube, rebota y la rodea. La
// rejilla lleva solo esa diferencia: el agua que se ve es el oleaje mas las ondas.

#include <CramionFX/core/Math.h>

#include <cstdint>
#include <functional>
#include <vector>

namespace cramion::water {

// Un cuerpo que cruza la superficie, entre un instante y el siguiente.
struct RippleBody {
    core::Vec2 from{};              // centro en planta (x, z) antes
    core::Vec2 to{};                // y ahora
    core::Vec2 axis{1.0f, 0.0f};    // eje "u" (unitario); "v" es su perpendicular
    float half_u = 0.5f;            // medios lados (m)
    float half_v = -1.0f;           // < 0: redondo, de radio half_u
    float submerged_before = 0.0f;  // m de cuerpo bajo el agua antes
    float submerged = 0.0f;         // y ahora
    float seconds = 1.0f / 60.0f;   // entre los dos
    float speed = -1.0f;            // m/s en planta, suavizada (< 0: la de este tramo)
    bool walker = false;            // un personaje: empuja a pasos
    float walked = 0.0f;            // m que lleva andados (el ritmo de los pasos)
};

// Lo que mueve el agua (gfx::WaterRippleSource).
struct RippleSource {
    core::Vec2 from{};
    core::Vec2 to{};
    core::Vec2 axis{1.0f, 0.0f};
    float half_u = 0.5f;
    float half_v = -1.0f;
    float draft = 0.0f;   // agua que empuja por delante al avanzar (m)
    float sink = 0.0f;    // agua que aparta al hundirse (m; al salir, negativo)
    float foam = 0.0f;    // salpicaduras (0..1)
    float wake = 0.0f;    // estela: la espuma que se queda detras (0..1)
    float long_waves = 0.0f;  // parte de sus olas que tambien va a la rejilla lejana (0..1)
    bool coarse = false;  // cuerpo grande: rejilla de celdas de 20 cm
    bool any() const { return draft != 0.0f || sink != 0.0f || foam > 0.0f || wake > 0.0f; }
};
// `strength`: 1 = como en la vida real (WaterBody::ripple_strength).
RippleSource rippleSource(const RippleBody& body, float strength = 1.0f);

// Lo que queda de una estela de densidad `foam` (0..1) a los `seconds` s de pasar, con
// `life` = WaterBody::wake_seconds (la misma cuenta que water_ripples.comp, sin sus manchas):
// lo espeso se va en unos segundos y los hilos aguantan hasta borrarse.
float wakeLeft(float foam, float seconds, float life);

// Algo quieto que atraviesa la superficie (poste, roca, pilar).
struct RippleObstacle {
    float x = 0.0f, z = 0.0f;            // centro
    float axis_x = 1.0f, axis_z = 0.0f;  // eje "u" (unitario)
    float half_u = 0.5f, half_v = 0.5f;  // medios lados (m)
    bool round = false;                  // circulo de radio max(half_u, half_v)
};

class RippleSimulation {
public:
    static constexpr float kFineCell = 0.05f;   // m: las de un cuerpo
    static constexpr float kCoarseCell = 0.2f;  // las de una barca o algo mayor

    explicit RippleSimulation(int size = 160, float cell = kFineCell);

    // Hondura del agua (m) en (x, z); vacia = todo hondo.
    std::function<float(float x, float z)> depth;

    // Altura (m) de la ola que llega en (x, z) a los `t` segundos, como si no hubiera nada
    // en medio; vacia = sin oleaje.
    std::function<float(float x, float z, float t)> incoming;

    // Avanza justo `delta_seconds` (en pasos de 1/60 s como mucho, como cada frame
    // en la GPU); las fuentes van de `from` a `to` en ese tiempo. La rejilla esta centrada en `center` (sigue a la
    // camara a saltos de una celda: las ondas se quedan quietas en el mundo).
    void update(const core::Vec3& center, float delta_seconds, const std::vector<RippleSource>& sources,
                const std::vector<RippleObstacle>& obstacles = {});
    void clear();

    // Altura en un punto del mundo (0 fuera de la rejilla), interpolada.
    float heightAt(float x, float z) const;
    float highest() const { return highest_; }  // la mayor altura (m, sin signo)
    bool active() const { return active_; }     // hay ondas

private:
    void shift(int dx, int dz);
    void rasterize(const std::vector<RippleObstacle>& obstacles);
    void step(const std::vector<RippleSource>& sources, float seconds, float part_from, float part_to);
    std::size_t at(int x, int z) const { return static_cast<std::size_t>(z) * static_cast<std::size_t>(size_) + static_cast<std::size_t>(x); }

    int size_;
    float cell_;
    std::vector<float> height_;
    std::vector<float> speed_;
    std::vector<float> next_height_;
    std::vector<float> next_speed_;
    std::vector<float> passage_;  // lo que deja pasar el fondo: 0 solido .. 1 hondo
    std::vector<float> wall_;     // 1 = algo que asoma de golpe (la ola choca)
    std::vector<float> wave_;     // la ola que llega, en este paso
    int cell_x_ = 0;  // celda del mundo de la esquina
    int cell_z_ = 0;
    bool placed_ = false;
    bool active_ = false;
    float highest_ = 0.0f;
    float time_ = 0.0f;
};

}  // namespace cramion::water

#endif  // CRAMION_CORE_WATER_RIPPLES_H
