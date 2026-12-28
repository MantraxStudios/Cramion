#version 450
#extension GL_GOOGLE_include_directive : require
#include "weapon_trail_common.glsl"

layout(location = 0) in vec4 in_position_age;
layout(location = 1) in vec4 in_color_across;
layout(location = 2) in vec4 in_path;  // m recorridos, fuerza, estilo, aire
layout(location = 3) in float in_seed;

layout(location = 0) out vec4 v_color_across;
layout(location = 1) out vec4 v_path;
layout(location = 2) out vec2 v_age_seed;

void main() {
    gl_Position = push.view_projection * vec4(in_position_age.xyz, 1.0);
    v_color_across = in_color_across;
    v_path = in_path;
    v_age_seed = vec2(in_position_age.w, in_seed);
}
