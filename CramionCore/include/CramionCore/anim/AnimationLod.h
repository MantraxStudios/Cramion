#ifndef CRAMION_CORE_ANIM_ANIMATION_LOD_H
#define CRAMION_CORE_ANIM_ANIMATION_LOD_H

// Ritmo de las animaciones (anim.lod.*). Evaluar la pose de un personaje
// cuesta; a lo lejos basta con hacerlo cada varios frames, si entre medias se
// ven las poses intermedias. Aqui se decide cada cuantos y se calculan esas
// poses. Sin mundo, ni escena, ni GPU: se prueba solo (AnimationTests).
//
// Cada cuantos frames NO sale de la distancia en metros sino de lo que se
// notaria: entre dos poses separadas T segundos, ir en linea recta de una a
// otra se aparta del movimiento de verdad como mucho a * T^2 / 8 (a = lo que
// aceleran las extremidades). Se elige el T mas largo cuyo error no llega a
// medio pixel en ninguna de las vistas que se dibujan. Asi cuenta todo lo que
// hace que algo se vea grande: la distancia a su superficie (no a su centro:
// un gigante a 30 m puede llenar la pantalla), el campo de vision (una mira
// telescopica) y la resolucion. Y va en segundos, no en frames: a 30 FPS,
// "uno de cada 4" eran 7 poses por segundo.

#include <CramionFX/core/Math.h>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace cramion::anim {

// Una vista que se dibuja este frame (la del juego, la del editor, la de una
// camara con Render Texture...).
struct LodView {
    core::Vec3 position{};
    core::Vec3 forward{0.0f, 0.0f, -1.0f};
    // Pixeles de pantalla que mide 1 m a 1 m de la camara; con camara
    // ortografica, los que mide a cualquier distancia.
    float pixels_per_meter = 935.0f;
    bool orthographic = false;
};

struct AnimationLodSettings {
    // Topes por distancia (m, a la superficie del objeto): hasta `near_distance`
    // cada frame; hasta `mid`, como mucho uno de cada 2; hasta `far`, uno de
    // cada 4; mas lejos, uno de cada 8.
    float near_distance = 15.0f;
    float mid_distance = 30.0f;
    float far_distance = 60.0f;
    // Entero detras de la camara: como mucho uno de cada tantos (y nunca menos
    // de 10 poses por segundo: su sombra si se puede ver).
    int offscreen_frames = 6;
    // Lo que puede apartarse la pose de la de verdad, en pixeles.
    float pixel_error = 0.5f;
};

// Pixeles que mide en la vista 1 m de la superficie mas cercana de una esfera.
float pixelsPerMeter(const LodView& view, const core::Vec3& center, float radius);

// Cada cuantos frames hay que evaluar la pose (1, 2, 4 u 8; el de fuera de
// pantalla, el que se pida): el menor de los que piden las vistas. Sin vistas, 1.
// `frame_seconds`: lo que dura un frame en tiempo de animacion.
int animationInterval(const LodView* views, std::size_t view_count, const core::Vec3& center, float radius,
                      float frame_seconds, const AnimationLodSettings& settings);

// A quien le toca: cuenta los frames desde la ultima pose evaluada.
class AnimationPace {
public:
    // Un frame mas. true = toca evaluar la pose en este. `seed` reparte a los
    // que empiezan a la vez para que no caigan todos en el mismo frame.
    bool step(int interval, std::uint32_t seed);
    void reset() { *this = AnimationPace{}; }

private:
    int waited_ = 0;
    int interval_ = 0;  // 0 = aun no se evaluo nunca
};

// Las poses de entre medias: al evaluar una nueva se va en linea recta de la
// que se estaba viendo a ella en los `steps` frames hasta la siguiente. Lo que
// se ve va siempre (steps - 1) frames por detras y no da saltos. Sobre las
// matrices finales de los huesos (12 sumas por hueso, sin recorrer el esqueleto).
class PoseBlend {
public:
    // Antes de evaluar la nueva: `current` son las matrices de la ultima
    // evaluada. Con steps <= 1 se ve la nueva tal cual.
    void begin(const std::vector<core::Mat4>& current, int steps);
    // Un frame sin evaluar.
    void advance() {
        if (step_ < steps_) ++step_;
    }
    void reset() {
        step_ = steps_ = 0;
    }
    // Hay que mezclar (si no, se ve la ultima evaluada tal cual).
    bool blending() const { return step_ < steps_; }
    // En marcha, aunque ya haya llegado a la ultima (su pose cambia de un frame a otro).
    bool active() const { return steps_ > 1; }
    float amount() const { return steps_ > 0 ? static_cast<float>(step_) / static_cast<float>(steps_) : 1.0f; }
    // La que se ve: de la de antes a `target` (la ultima evaluada).
    void apply(const std::vector<core::Mat4>& target, std::vector<core::Mat4>& out) const;
    core::Mat4 bone(const std::vector<core::Mat4>& target, std::size_t index) const;

private:
    std::vector<core::Mat4> from_;
    int step_ = 0;
    int steps_ = 0;
};

}  // namespace cramion::anim

#endif  // CRAMION_CORE_ANIM_ANIMATION_LOD_H
