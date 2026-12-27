#version 450

// Horneado de un impostor (FoliageImpostors): un arbol quieto, a escala 1 y sin girar,
// mirado en paralelo desde un rumbo y una altura. Las salidas, las de foliage.vert.

layout(push_constant) uniform BakePush {
    vec4 right;   // xyz, w = 1 / medio ancho
    vec4 up;      // xyz, w = 1 / medio alto
    vec4 toward;  // xyz hacia quien mira, w = 0.5 / lo que sobresale
    vec4 center;  // xyz centro del arbol desde su pie
} bake;

layout(location = 0) in vec3 in_position;
layout(location = 1) in vec3 in_normal;
layout(location = 2) in vec4 in_color;
layout(location = 3) in float in_wind;
layout(location = 4) in vec2 in_uv;
layout(location = 5) in vec2 in_layer_flutter;
layout(location = 6) in vec3 in_pivot;
layout(location = 7) in vec4 in_anim;

layout(location = 0) out vec3 v_world_position;
layout(location = 1) out vec3 v_normal;
layout(location = 2) out vec4 v_color;
layout(location = 5) out vec3 v_uv_layer;
layout(location = 6) out float v_leaf;
layout(location = 7) out float v_extra;
layout(location = 8) out vec3 v_to_camera;
layout(location = 9) out float v_young;
layout(location = 10) out float v_crown_sun;
layout(location = 11) flat out float v_fade;
layout(location = 12) flat out int v_surface;

void main() {
    v_world_position = in_position;
    v_normal = in_normal;
    v_color = vec4(in_color.rgb * 2.0, in_color.a);
    v_surface = int(in_layer_flutter.x / 32.0);
    v_uv_layer = vec3(in_uv, in_layer_flutter.x - 32.0 * float(v_surface));
    v_leaf = in_layer_flutter.y > 0.0 ? 1.0 : 0.0;
    v_extra = in_anim.a;
    v_to_camera = bake.toward.xyz * 1000.0;  // (de lejos)
    v_young = in_anim.b;
    v_crown_sun = 1.0;
    v_fade = 0.0;
    vec3 p = in_position - bake.center.xyz;
    gl_Position = vec4(dot(p, bake.right.xyz) * bake.right.w, -dot(p, bake.up.xyz) * bake.up.w,
                       0.5 - dot(p, bake.toward.xyz) * bake.toward.w, 1.0);
}
