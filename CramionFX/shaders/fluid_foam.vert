#version 450
#extension GL_GOOGLE_include_directive : require

// Liquidos realistas: cada burbuja de espuma o gota de rocio, un cuadradito
// de cara al ojo (6 vertices, sin buffer de vertices).

#include "fluid_surface_common.glsl"

layout(std430, set = 0, binding = 37) readonly buffer Foam { vec4 foam[]; };

layout(location = 0) out vec2 v_corner;
layout(location = 1) flat out vec4 v_bubble;  // x cuanto tapa, y profundidad de vista, z radio en pixeles, w 1 = rocio

const vec2 kCorners[6] = vec2[](vec2(-1.0, -1.0), vec2(1.0, -1.0), vec2(1.0, 1.0),
                                vec2(-1.0, -1.0), vec2(1.0, 1.0), vec2(-1.0, 1.0));

void main() {
    uint i = uint(gl_VertexIndex) / 6u;
    vec4 a = foam[i * 2u];
    gl_Position = vec4(0.0, 0.0, 2.0, 1.0);
    v_corner = vec2(0.0);
    v_bubble = vec4(0.0);
    if (a.w <= 0.0) return;
    vec4 b = foam[i * 2u + 1u];
    vec3 world = a.xyz + b.xyz * 0.0;
    vec4 clip = ff.view_projection * vec4(world, 1.0);
    if (clip.w < 0.05) return;
    float seed = fract(b.w * 61.7);
    float density = textureLod(fluid_field, volumeUvw(world), 0.0).x;
    float spray = 1.0 - smoothstep(0.10, 0.25, density);
    // La mayoria, de uno o dos milimetros; alguna burbuja grande.
    float radius = mix(0.0009, mix(0.0045, 0.0022, spray), seed * seed * seed);
    float per_metre = abs(ff.projection[1][1]) * 0.5 * ff.viewport.y / clip.w;
    float pixels = radius * per_metre;
    float shown = max(pixels, 0.75);
    float cover = (pixels / shown) * (pixels / shown);
    cover *= smoothstep(0.0, 0.5, a.w);
    // Mas de un palmo dentro del liquido ya no se distinguen (el volumen las
    // cuenta como aire).
    cover *= mix(1.0, 0.25, smoothstep(0.8, 1.0, density));
    v_corner = kCorners[uint(gl_VertexIndex) % 6u];
    v_bubble = vec4(cover, clip.w, shown, spray);
    vec2 half_size = (shown + 0.5) * 2.0 * ff.viewport.zw;
    gl_Position = vec4(clip.xy + v_corner * half_size * clip.w, clip.z, clip.w);
}
