#ifndef CRAMION_CORE_UI_RECT_H
#define CRAMION_CORE_UI_RECT_H

// Rectangulo de la interfaz (x, y arriba a la izquierda; pixeles o unidades
// del Canvas). Aparte de UI.h para que lo use UiGeometry.h.

namespace cramion::ui {

struct UiRect {
    float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f;
    bool contains(float px, float py) const { return px >= x && py >= y && px < x + w && py < y + h; }
};

}  // namespace cramion::ui

#endif  // CRAMION_CORE_UI_RECT_H
