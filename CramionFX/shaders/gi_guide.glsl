#ifndef CRAMION_GI_GUIDE_GLSL
#define CRAMION_GI_GUIDE_GLSL

// Guia de la luz rebotada (gi_guide.comp): lo que el trazado, el filtro y la
// ampliacion a pantalla completa preguntan de la superficie de cada pixel de
// media resolucion, en un solo texel de 64 bits (rgba16ui, formato que tienen
// todas las GPU, tambien las del modo compatible):
//   xy = profundidad lineal (float de 32 bits partido en dos)
//   z  = normal en octaedro (8 + 8 bits; el cero, exacto)
//   w  = pendiente de la profundidad (half)
// Antes cada muestra leia la profundidad y la normal a resolucion completa de
// dos en dos pixeles: dos texturas en vez de una y cuatro veces mas memoria.

// Profundidad de donde no hay superficie (el cielo).
const float kGuideSky = 1.0e30;

uvec4 packGuide(float depth, vec2 octahedral, float slope) {
    uint bits = floatBitsToUint(depth);
    uvec2 n = uvec2(clamp(octahedral, -1.0, 1.0) * 127.0 + 127.5);
    return uvec4(bits & 0xFFFFu, bits >> 16, n.x | (n.y << 8), packHalf2x16(vec2(min(slope, 65000.0), 0.0)) & 0xFFFFu);
}

float guideDepth(uvec4 guide) {
    return uintBitsToFloat(guide.x | (guide.y << 16));
}

float guideSlope(uvec4 guide) {
    return unpackHalf2x16(guide.w).x;
}

vec3 guideNormal(uvec4 guide) {
    vec2 e = vec2(guide.z & 255u, guide.z >> 8) * (1.0 / 127.0) - 1.0;
    vec3 n = vec3(e.x, 1.0 - abs(e.x) - abs(e.y), e.y);
    float t = max(-n.y, 0.0);
    n.x += n.x >= 0.0 ? -t : t;
    n.z += n.z >= 0.0 ? -t : t;
    return normalize(n);
}

#endif
