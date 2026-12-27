#version 450
#extension GL_GOOGLE_include_directive : require

// Particulas: disco de borde suave (mas denso en el centro), mezclado sobre
// la imagen HDR. Las aditivas suman su color * opacidad; las transparentes
// se mezclan por alfa.

layout(location = 0) in vec4 v_color;
layout(location = 1) in vec2 v_uv;

layout(location = 0) out vec4 out_color;

// Cramion 3.0: la niebla de lo transparente (set 0 del layout de ParticlePass,
// render.FogOnTransparents). La mezcla del pipeline (constante 0): 0 alfa
// (tapa lo de detras: lleva la luz de la niebla), 1 aditiva (solo se apaga).
#define TRANSPARENT_FOG_SET 0
#include "transparent_fog_common.glsl"
layout(constant_id = 0) const int kParticleAdditive = 0;

// Cramion 3.0 (render.Oit): con la constante 1, a los destinos del OIT
// (oit_common.glsl) en vez de mezclarse sobre la imagen HDR. No existe en el
// modo compatible.
#ifndef CRAMION_COMPAT
layout(constant_id = 1) const bool kParticleOit = false;
layout(location = 1) out float out_oit_weight;
#include "oit_common.glsl"
#endif

void main() {
    float r2 = dot(v_uv, v_uv);
    if (r2 >= 1.0) {
        discard;
    }
    float falloff = 1.0 - r2;
    float alpha = v_color.a * falloff * falloff * transparentFogKeep();
    if (alpha <= 0.002) {
        discard;
    }
    vec3 rgb = fogTransparent(v_color.rgb, kParticleAdditive != 0 ? 0.0 : 1.0);
#ifndef CRAMION_COMPAT
    if (kParticleOit) {
        oitOutputs(rgb * alpha, alpha, out_color, out_oit_weight);
        return;
    }
#endif
    out_color = vec4(rgb, alpha);
}
