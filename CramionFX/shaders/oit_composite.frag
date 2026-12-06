#version 450

// Composicion del OIT (Cramion 3.0, render.Oit; oit_common.glsl): la media
// ponderada de lo acumulado con la opacidad total (1 - lo que se ve de
// detras), sobre la imagen HDR con mezcla alfa. El alfa de salida suma la
// cobertura a la mascara reactiva del TAA y de FSR 3, como las particulas.

layout(set = 0, binding = 0) uniform sampler2D oit_accum;   // rgb = sum(c a w), a = prod(1 - a)
layout(set = 0, binding = 1) uniform sampler2D oit_weight;  // r = sum(a w)

layout(location = 0) out vec4 out_color;

void main() {
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    vec4 accum = texelFetch(oit_accum, pixel, 0);
    float revealage = accum.a;
    if (revealage >= 0.9999) {
        discard;  // nada transparente en este pixel
    }
    float weight = texelFetch(oit_weight, pixel, 0).r;
    // Con muchisimas capas muy brillantes el half float del acumulado (o del
    // peso) se desborda a infinito: se acota a su maximo (un color saturado,
    // del orden del de las capas) en vez de dejar el pixel negro.
    vec3 average = min(accum.rgb, vec3(65504.0)) / clamp(weight, 1e-5, 65504.0);
    if (any(isnan(accum.rgb)) || isnan(weight) || any(isnan(average)) || any(isinf(average))) {
        average = vec3(0.0);  // NaN (algun shader lo escribio): negro, como antes
    }
    out_color = vec4(min(average, vec3(65504.0)), clamp(1.0 - revealage, 0.0, 1.0));
}
