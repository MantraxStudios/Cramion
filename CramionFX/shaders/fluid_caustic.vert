#version 450
#extension GL_GOOGLE_include_directive : require

// Liquidos realistas: la malla de rayos de sol (fluid_light.comp) donde cayo
// cada uno, en la vista del sol. Dos triangulos por cuatro rayos vecinos.

#include "fluid_surface_common.glsl"

layout(std430, set = 0, binding = 16) readonly buffer LightRays { vec4 rays[]; };

layout(push_constant) uniform Push { uint side; } push;  // rayos por lado

layout(location = 0) out vec2 v_origin;  // de donde salio (en rayos)
layout(location = 1) out vec3 v_kept;

const ivec2 kCorners[6] = ivec2[](ivec2(0, 0), ivec2(1, 0), ivec2(1, 1), ivec2(0, 0), ivec2(1, 1), ivec2(0, 1));

void main() {
    int cells = int(push.side) - 1;
    int cell = gl_VertexIndex / 6;
    ivec2 c = ivec2(cell % cells, cell / cells) + kCorners[gl_VertexIndex % 6];
    uint at = uint(c.x + c.y * int(push.side));
    vec4 landed = rays[at * 2u];
    v_origin = vec2(c);
    v_kept = rays[at * 2u + 1u].rgb;
    gl_Position = vec4(landed.xy, 0.5, 1.0);
}
