#ifndef CRAMION_CORE_UI_TWEEN_H
#define CRAMION_CORE_UI_TWEEN_H

// Tweens (como DOTween / LeanTween): animan en el tiempo una propiedad de la
// interfaz o de cualquier objeto con una curva (easing).
//
//   mover   RectTransform.position (UI) o la posicion local (3D)
//   escalar RectTransform.scale (UI) o la escala local (3D)
//   girar   RectTransform.rotation (grados, UI) o los angulos locales (3D)
//   alfa    UICanvasGroup.alpha, o el de su UIImage / UIText
//   color   el de su UIImage / UIText
//   valor   un numero cualquiera (on_update recibe el valor cada frame)
//
// Con retraso, bucles (reiniciar o ida y vuelta), secuencias (encadenar, a la
// vez, insertar en un instante, esperas y llamadas), callback al terminar y
// tiempo del juego o tiempo real. Un tween cuyo objeto se destruye se para
// solo (sin callback). Los usa la API de scripts (Tween.*, UiApi.cpp).

#include "CramionCore/ecs/World.h"

#include <CramionFX/core/Math.h>

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace cramion::ui {

// Curvas habituales (las de easings.net / DOTween).
enum class Ease : int {
    Linear = 0,
    InSine, OutSine, InOutSine,
    InQuad, OutQuad, InOutQuad,
    InCubic, OutCubic, InOutCubic,
    InQuart, OutQuart, InOutQuart,
    InExpo, OutExpo, InOutExpo,
    InBack, OutBack, InOutBack,
    InElastic, OutElastic, InOutElastic,
    InBounce, OutBounce, InOutBounce,
    Count
};
// t en 0..1 -> progreso (0 en 0 y 1 en 1; Back y Elastic se pasan un poco).
float ease(Ease e, float t);
// "outQuad", "OutQuad", "easeOutQuad", "out_quad", "linear"... false si no existe.
bool easeFromName(std::string_view name, Ease& out);
const char* easeName(Ease e);  // "outQuad"

enum class TweenLoop : int { Restart = 0, Yoyo = 1 };

enum class TweenTarget : int {
    UiPosition = 0, UiSize, UiScale, UiRotation,  // RectTransform
    Position, Scale, Rotation,                    // Transform (local)
    Alpha, Color,                                 // UICanvasGroup / UIImage / UIText
    Value,                                        // un numero (on_update)
};

struct TweenOptions {
    float delay = 0.0f;
    Ease ease = Ease::OutQuad;
    int loops = 1;  // veces; -1 = sin fin
    TweenLoop loop_type = TweenLoop::Restart;
    bool realtime = false;  // tiempo real: sin pausa ni escala de tiempo del juego
    bool relative = false;  // el destino se suma al valor de partida
    bool has_from = false;  // empezar desde `from` (si no, desde el valor que tenga al empezar)
    core::Vec4 from{};
};

using TweenId = std::uint32_t;  // 0 = ninguno

class TweenSystem {
public:
    // Un tween de una propiedad de `target` hasta `to` (x, y, z segun la
    // propiedad: UiRotation y Alpha usan x) en `duration` segundos.
    TweenId tween(entt::entity target, TweenTarget what, const core::Vec4& to, float duration, const TweenOptions& options = {});
    // Un numero de `from` a `to`; on_update recibe el valor cada frame. Con
    // `owner` valido, se para si ese objeto se destruye.
    TweenId value(float from, float to, float duration, std::function<void(float)> on_update, const TweenOptions& options = {},
                  entt::entity owner = entt::null);
    bool onComplete(TweenId id, std::function<void()> fn);

    // --- Secuencias: los tweens que se anaden ya no van solos ---
    TweenId sequence(const TweenOptions& options = {});  // retraso, bucles y tiempo real del conjunto
    bool append(TweenId seq, TweenId tween);              // despues de todo lo anterior
    bool join(TweenId seq, TweenId tween);                // a la vez que lo ultimo anadido
    bool insert(TweenId seq, float at, TweenId tween);    // en el segundo `at`
    bool appendInterval(TweenId seq, float seconds);
    bool appendCallback(TweenId seq, std::function<void()> fn);
    float sequenceDuration(TweenId seq) const;  // un ciclo (sin el retraso)

    // --- Control ---
    // complete: salta al final (y llama a su callback); necesita el mundo (o
    // el del ultimo update).
    bool kill(TweenId id, bool complete = false, ecs::World* world = nullptr);
    int killAll(entt::entity target);  // entt::null = todos
    bool pause(TweenId id);
    bool resume(TweenId id);
    bool exists(TweenId id) const;
    bool isPlaying(TweenId id) const;  // existe y no esta en pausa
    std::size_t count() const;

    // Avanza todo: game_dt con la escala de tiempo del juego, real_dt sin ella.
    void update(ecs::World& world, float game_dt, float real_dt);
    void clear();

    // Valor de una propiedad (lo que leeria un tween al empezar).
    static core::Vec4 read(ecs::World& world, entt::entity target, TweenTarget what);
    static void write(ecs::World& world, entt::entity target, TweenTarget what, const core::Vec4& value);

private:
    struct Entry {
        float start = 0.0f;
        float length = 0.0f;
        TweenId tween = 0;
        std::function<void()> callback;
    };
    struct Item {
        TweenId id = 0;
        bool is_sequence = false;
        entt::entity target = entt::null;
        TweenTarget what = TweenTarget::Value;
        core::Vec4 from{};
        core::Vec4 to{};
        float duration = 0.0f;
        TweenOptions options;
        std::function<void(float)> on_update;
        std::function<void()> on_complete;
        float time = 0.0f;     // desde que se creo (con el retraso)
        bool started = false;  // ya tiene su valor de partida
        bool paused = false;
        TweenId owner = 0;     // la secuencia que lo mueve
        bool dead = false;
        // Secuencia
        std::vector<Entry> entries;
        float last_start = 0.0f;  // donde empezo lo ultimo anadido (join)
        float end = 0.0f;
        float last_pos = -1.0f;   // posicion de la secuencia en el frame anterior (callbacks)
        int last_leg = 0;
    };
    Item* find(TweenId id);
    const Item* find(TweenId id) const;
    float length(const Item& item) const;  // retraso + duracion x bucles (un tween sin fin: 1 bucle)
    bool begin(ecs::World& world, Item& item);  // toma el valor de partida; false si el objeto ya no existe
    void apply(ecs::World& world, Item& item, float local_time);  // un tween en su tiempo
    void advanceSequence(ecs::World& world, Item& seq, float pos, int leg, bool forward,
                         std::vector<std::function<void()>>& calls);
    bool targetAlive(ecs::World& world, const Item& item) const;
    void finish(ecs::World& world, Item& item, std::vector<std::function<void()>>& calls);

    std::map<TweenId, Item> items_;
    TweenId next_ = 1;
    ecs::World* world_ = nullptr;  // el del ultimo update (kill con complete)
};

}  // namespace cramion::ui

#endif  // CRAMION_CORE_UI_TWEEN_H
