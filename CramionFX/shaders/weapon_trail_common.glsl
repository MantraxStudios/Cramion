// Estela de un arma (WeaponTrailPass): lo que comparten sus sombreadores.
#ifndef WEAPON_TRAIL_COMMON_GLSL
#define WEAPON_TRAIL_COMMON_GLSL

layout(push_constant) uniform Push {
    mat4 view_projection;
    vec4 light;  // rgb = luz del cielo y del sol (HDR lineal), w = segundos
    vec4 screen;  // x = alto / ancho
} push;

float trailHash(vec2 p) {
    vec3 q = fract(vec3(p.xyx) * 0.1031);
    q += dot(q, q.yzx + 33.33);
    return fract((q.x + q.y) * q.z);
}

float trailNoise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    return mix(mix(trailHash(i), trailHash(i + vec2(1.0, 0.0)), u.x),
               mix(trailHash(i + vec2(0.0, 1.0)), trailHash(i + vec2(1.0, 1.0)), u.x), u.y);
}

float trailFbm(vec2 p) {
    return trailNoise(p) * 0.55 + trailNoise(p * 2.13 + 7.1) * 0.29 + trailNoise(p * 4.37 + 3.3) * 0.16;
}

#endif
