#version 450
#extension GL_GOOGLE_include_directive : require

// Liquidos realistas: cuanto tapa la espuma cada pixel (se suman todas) y a que
// profundidad esta.

#include "fluid_surface_common.glsl"

layout(set = 0, binding = 23) uniform sampler2D fluid_front;

layout(location = 0) in vec2 v_corner;
layout(location = 1) flat in vec4 v_bubble;
layout(location = 0) out vec4 out_foam;  // x tapa, y profundidad * tapa, z la parte que es rocio, w brillo

float viewDepth(float depth) {
    return (ff.projection[3][2] - depth * ff.projection[3][3]) / (ff.projection[2][2] - depth * ff.projection[2][3]);
}

void main() {
    float front = viewDepth(texelFetch(fluid_front, ivec2(gl_FragCoord.xy), 0).r);
    float d = ff.kernel.z;
    float behind = v_bubble.y - front;
    if (behind > d * 1.6) discard;
    float r = length(v_corner);
    if (r >= 1.0) discard;
    float pixels = v_bubble.z;
    // De cerca, una burbuja es un aro con un punto de luz; de lejos, un punto.
    float disc = 1.0 - smoothstep(max(1.0 - 1.5 / pixels, 0.0), 1.0, r);
    float ring = smoothstep(0.55, 0.92, r) * disc + 0.30 * disc;
    float glint = exp(-dot(v_corner - vec2(-0.35, -0.4), v_corner - vec2(-0.35, -0.4)) * 14.0);
    float close = smoothstep(2.0, 5.0, pixels) * (1.0 - v_bubble.w);
    float cover = v_bubble.x * mix(disc, ring, close);
    cover *= 1.0 - smoothstep(0.4 * d, 1.6 * d, behind);
    out_foam = vec4(cover, cover * v_bubble.y, cover * v_bubble.w, v_bubble.x * glint * close);
}
