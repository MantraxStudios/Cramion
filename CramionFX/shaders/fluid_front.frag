#version 450
#extension GL_GOOGLE_include_directive : require

// Liquidos realistas: la cara visible de cada elipse (gana la mas cercana) y
// de que liquido es.

#include "fluid_surface_common.glsl"

layout(location = 0) in vec3 v_world;
layout(location = 1) flat in vec4 v_center;
layout(location = 2) flat in vec4 v_normal;
layout(location = 3) flat in vec4 v_velocity;
layout(location = 4) flat in vec3 v_m0;
layout(location = 5) flat in vec3 v_m1;
layout(location = 6) flat in vec4 v_depth;

layout(depth_greater) out float gl_FragDepth;
layout(location = 0) out uint out_material;

void main() {
    mat3 to_sphere = mat3(v_m0, vec3(v_m0.y, v_m1.x, v_m1.y), vec3(v_m0.z, v_m1.y, v_m1.z));
    vec3 ray = normalize(v_world - ff.camera.xyz);
    // (Desde el cuadrado, no desde el ojo: de lejos no perderia precision.)
    vec3 o = to_sphere * (v_world - v_center.xyz);
    vec3 r = to_sphere * ray;
    float a = dot(r, r);
    float b = dot(o, r);
    float c = dot(o, o) - 1.0;
    float disc = b * b - a * c;
    if (disc < 0.0) discard;
    vec3 hit = v_world + ray * ((-b - sqrt(disc)) / a);
    vec4 clip = ff.view_projection * vec4(hit, 1.0);
    gl_FragDepth = clamp(clip.z / clip.w, 0.0, 1.0);
    out_material = uint(v_depth.y + 0.5) + 1u;
}
