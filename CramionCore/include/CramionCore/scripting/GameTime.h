#ifndef CRAMION_CORE_SCRIPTING_GAME_TIME_H
#define CRAMION_CORE_SCRIPTING_GAME_TIME_H

// La escala del tiempo del juego (Time.timeScale de Unity): camara lenta,
// pausa por codigo (0) o tiempo acelerado. Una sola para todo el motor.
//
// Cada bucle (el Play del editor, CramionPlayer, el servidor dedicado) llama
// una vez por frame a beginFrame(dt_real) y pasa lo que devuelve (dt * escala)
// a lo que es "del juego": fisica (y fixedUpdate, que sale de sus pasos),
// scripts (Time.deltaTime, Delay, waitSeconds, invoke), animacion (RenderSync),
// particulas, efectos, navegacion, cinematicas... Lo que no es del juego (la
// interfaz del editor, la camara orbital, el Profiler, el reloj de waitSecondsRealtime)
// sigue con el tiempo real.
//
// El audio no cambia salvo con la CVar time.ScaleAudio (el tono de las
// voces x la escala, como un disco mas lento).
//
// Por defecto 1: nada cambia. El editor la vuelve a 1 al entrar y salir de
// Play (como Unity).

#include <cstdint>

namespace cramion::gametime {

// La escala actual (>= 0; 1 por defecto).
float scale();
// Cambia la escala (lo negativo o no finito queda en 0; como mucho 100).
void setScale(float s);
// Vuelve a 1 (y la cuenta del tiempo sin escalar a 0).
void reset();

// Un frame: guarda el delta real (unscaledDeltaTime) y devuelve el del juego (delta * escala).
float beginFrame(float real_delta);
// El delta real del ultimo frame y el tiempo real acumulado desde reset() (Time.unscaledDeltaTime / unscaledTime).
float unscaledDelta();
double unscaledTime();
// Cuantas veces se llamo a beginFrame (un numero por frame del bucle).
std::uint64_t frameIndex();

// El tono del audio: la escala con time.ScaleAudio (minimo 0,01), si no 1.
float audioPitch();

}  // namespace cramion::gametime

#endif  // CRAMION_CORE_SCRIPTING_GAME_TIME_H
