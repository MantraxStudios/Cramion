#version 450
#extension GL_GOOGLE_include_directive : require

// Precipitacion: forma de cada particula dentro de su quad (v_uv -1..1).

layout(location = 0) in vec4 v_color;
layout(location = 1) in vec2 v_uv;
layout(location = 2) flat in int v_mode;
layout(location = 3) in float v_age;
layout(location = 4) in vec4 v_sheet;
layout(location = 5) in vec3 v_world;

#include "precipitation_common.glsl"

layout(location = 0) out vec4 out_color;

void main() {
    float alpha;
    if (v_mode == 0) {
        // Gota: un hilo de luz con las puntas apagadas (la de arriba, la que ya ha pasado, mas).
        float y = v_uv.y * 0.5 + 0.5;
        alpha = exp(-3.0 * v_uv.x * v_uv.x) * smoothstep(0.0, 0.55, y) * (1.0 - smoothstep(0.86, 1.0, y));
    } else if (v_mode == 2) {
        // Arena con estela.
        float across = 1.0 - v_uv.x * v_uv.x;
        float along = 1.0 - pow(abs(v_uv.y), 3.0);
        alpha = across * along;
    } else if (v_mode == 1) {
        // Copo: disco suave.
        float r2 = dot(v_uv, v_uv);
        if (r2 >= 1.0) discard;
        alpha = (1.0 - r2) * (1.0 - r2 * 0.5);
    } else if (v_mode == 3) {
        if (v_age < 0.0) {
            alpha = exp(-3.0 * v_uv.x * v_uv.x) * (1.0 - v_uv.y * v_uv.y);
        } else {
            // El vaho del golpe: mas denso abajo, deshecho arriba.
            float y = v_uv.y * 0.5 + 0.5;
            float x = v_uv.x / (0.45 + 0.55 * y);
            alpha = max(1.0 - x * x, 0.0) * (1.0 - y) * (1.0 - y) * 1.6;
        }
    } else if (v_mode == 5) {
        // Cortina: rayas finas que caen, cada columna con su ritmo, y un velo entre ellas.
        float edge = (1.0 - v_uv.x * v_uv.x) * (1.0 - v_uv.y * v_uv.y);
        const float column = 0.06;
        float x = v_sheet.x / column;
        float cell = floor(x);
        vec3 h = fract(sin(vec3(cell, cell + 57.3, cell + 113.7) * 12.9898 + v_sheet.z * 7.233) * 43758.5453);
        float off = (fract(x) - 0.5 - (h.x - 0.5) * 0.7) * column;
        float width = max(0.0035, v_age * 0.6);
        float period = 1.1 + 2.2 * h.y;
        float along = fract((v_sheet.y - v_sheet.w * (6.0 + 2.5 * h.z)) / period + h.x * 7.0) * period;
        float len = 0.16 + 0.10 * h.z;
        float streak = exp(-off * off / (width * width)) * smoothstep(0.0, 0.06, along) * (1.0 - smoothstep(len - 0.06, len + 0.02, along));
        // (Una cortina mide 17 m: bajo un puente o una nave, solo lo que queda fuera.)
        if (exposure(v_world, 0.12) < 0.5) discard;
        alpha = edge * (streak * 0.85 * pow(0.0035 / width, 0.35) + 0.022);
    } else {
        // Rayo: nucleo brillante con un halo.
        float x = abs(v_uv.x);
        float core = exp(-x * x * 18.0);
        float glow = exp(-x * x * 3.0) * 0.35;
        out_color = vec4(v_color.rgb * (core + glow), 0.0);
        return;
    }
    alpha *= v_color.a;
    if (alpha <= 0.002) discard;
    out_color = vec4(v_color.rgb, alpha);
}
