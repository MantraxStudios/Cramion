#version 450
#extension GL_GOOGLE_include_directive : require

// Liquidos realistas: por donde entra el sol en el liquido (profundidad, normal
// y grosor de la elipse mas cercana a el).

#include "fluid_surface_common.glsl"

layout(location = 0) in vec3 v_world;
layout(location = 1) flat in vec4 v_center;
layout(location = 2) flat in vec4 v_normal;
layout(location = 3) flat in vec3 v_m0;
layout(location = 4) flat in vec3 v_m1;
layout(location = 5) flat in vec2 v_depth;

layout(depth_greater) out float gl_FragDepth;
layout(location = 0) out vec4 out_normal;  // xyz, w cuerpo
layout(location = 1) out vec4 out_shape;   // x cuerda (m), y redondez, z material + 1

void main() {
    mat3 to_sphere = mat3(v_m0, vec3(v_m0.y, v_m1.x, v_m1.y), vec3(v_m0.z, v_m1.y, v_m1.z));
    vec3 ray = -fw.light_toward.xyz;
    vec3 o = to_sphere * (v_world - v_center.xyz);
    vec3 r = to_sphere * ray;
    float a = dot(r, r);
    float b = dot(o, r);
    float disc = b * b - a * (dot(o, o) - 1.0);
    if (disc < 0.0) discard;
    float s = sqrt(disc);
    float t = (-b - s) / a;
    vec3 on_sphere = o + r * t;
    vec3 round_normal = normalize(to_sphere * on_sphere);
    vec3 hit = v_world + ray * t;
    gl_FragDepth = clamp((fw.light_toward.w - dot(fw.light_toward.xyz, hit)) * lightDepthScale(), 0.0, 1.0);
    out_normal = vec4(normalize(mix(v_normal.xyz, round_normal, v_center.w)), v_normal.w);
    out_shape = vec4(2.0 * s / a, v_center.w, v_depth.y + 1.0, 0.0);
}
