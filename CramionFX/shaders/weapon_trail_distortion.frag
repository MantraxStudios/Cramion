#version 450
#extension GL_GOOGLE_include_directive : require
#include "weapon_trail_common.glsl"

// El aire que corta el arma: desplaza la lectura de la escena (buffer de distorsion, en UV) en el sentido del golpe.

layout(location = 0) in vec4 v_color_across;
layout(location = 1) in vec4 v_path;
layout(location = 2) in vec2 v_age_seed;

layout(location = 0) out vec2 out_offset;

void main() {
    // Hacia donde crece el camino de la punta, en pixeles (antes de cualquier discard).
    vec2 way = vec2(dFdx(v_path.x), dFdy(v_path.x));
    float across = v_color_across.w;
    float age = v_age_seed.x;
    float body = smoothstep(0.05, 0.55, across) * (1.0 - smoothstep(0.90, 1.0, across));
    float wave = trailFbm(vec2(across * 9.0 + v_age_seed.y, v_path.x * 3.0)) - 0.5;
    float size = length(way);
    float fresh = 1.0 - age;
    float pixels = 13.0 * v_path.w * v_path.y * body * fresh * fresh * (0.45 + 1.8 * wave);
    if (size < 1e-7 || abs(pixels) < 0.02) discard;
    out_offset = way / size * pixels / 1080.0 * vec2(push.screen.x, 1.0);
}
