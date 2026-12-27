// Los ruidos de los arboles: los usan sus mallas (foliage_fragment.glsl) y sus
// impostores (foliage_impostor.frag).

// Ruido de valor 2D (manchas de color de la copa).
float hash21(vec2 p) {
    p = fract(p * vec2(123.34, 456.21));
    p += dot(p, p + 45.32);
    return fract(p.x * p.y);
}

float valueNoise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    float a = hash21(i);
    float b = hash21(i + vec2(1.0, 0.0));
    float c = hash21(i + vec2(0.0, 1.0));
    float d = hash21(i + vec2(1.0, 1.0));
    return mix(mix(a, b, u.x), mix(c, d, u.x), u.y);
}

// Ruido de gradiente entrelazado (Jimenez 2014): uniforme en pantalla y el
// TAA lo funde (con el jitter cambia cada frame).
float interleavedNoise(vec2 pixel) {
    return fract(52.9829189 * fract(dot(pixel, vec2(0.06711056, 0.00583715))));
}

// Tres numeros al azar de una casilla (pcg3d: Jarzynski y Olano 2020), de -1 a 1.
vec3 cellNoise(vec2 cell, uint card) {
    uvec3 v = uvec3(uint(int(cell.x)), uint(int(cell.y)), card) * 1664525u + 1013904223u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    v ^= v >> 16u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    return vec3(v) * (2.0 / 4294967295.0) - 1.0;
}

// Lo mismo, en casillas del espacio.
vec3 cellNoise(ivec3 cell, uint seed) {
    return cellNoise(vec2(cell.xy), uint(cell.z) * 6151u + seed);
}
