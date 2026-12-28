#version 450
#extension GL_GOOGLE_include_directive : require

// Liquidos realistas: las elipses de la superficie vistas desde el sol (rayos
// paralelos). De ahi salen la sombra coloreada y las causticas (fluid_light.comp).

#include "fluid_surface_common.glsl"

layout(std430, set = 0, binding = 9) readonly buffer Shapes { vec4 shapes[]; };

layout(location = 0) out vec3 v_world;
layout(location = 1) flat out vec4 v_center;  // xyz, w redondez
layout(location = 2) flat out vec4 v_normal;  // xyz, w cuerpo
layout(location = 3) flat out vec3 v_m0;
layout(location = 4) flat out vec3 v_m1;
layout(location = 5) flat out vec2 v_depth;   // x semieje corto (m), y material

const vec2 kCorners[6] = vec2[](vec2(-1.0, -1.0), vec2(1.0, -1.0), vec2(1.0, 1.0),
                                vec2(-1.0, -1.0), vec2(1.0, 1.0), vec2(-1.0, 1.0));

void main() {
    uint o = (uint(gl_VertexIndex) / 6u) * 5u;
    vec4 s0 = shapes[o];
    vec4 s1 = shapes[o + 1u];
    vec4 s2 = shapes[o + 2u];
    vec4 s3 = shapes[o + 3u];
    vec3 toward = fw.light_toward.xyz;
    mat3 shape = mat3(s1.x, s1.w, s2.x, s1.w, s1.y, s2.y, s2.x, s2.y, s1.z);
    mat3 to_sphere = inverse(shape);
    v_center = s0;
    v_normal = vec4(s3.w < 0.5 && dot(s3.xyz, toward) < 0.0 ? -s3.xyz : s3.xyz, s3.w);
    v_m0 = to_sphere[0];
    v_m1 = vec3(to_sphere[1].y, to_sphere[1].z, to_sphere[2].z);
    v_depth = vec2(s2.z, s2.w);

    vec3 a = shape * fw.light_right.xyz;
    vec3 b = shape * fw.light_up.xyz;
    vec2 half_size = vec2(length(a), length(b));  // la caja que la contiene
    vec2 corner = kCorners[uint(gl_VertexIndex) % 6u] * half_size * 1.02;
    v_world = s0.xyz + fw.light_right.xyz * corner.x + fw.light_up.xyz * corner.y + toward * length(shape * toward);
    vec2 at = vec2(dot(fw.light_right.xyz, v_world) - fw.light_right.w, dot(fw.light_up.xyz, v_world) - fw.light_up.w);
    gl_Position = vec4(at * fw.light_map.xy, (fw.light_toward.w - dot(toward, v_world)) * lightDepthScale(), 1.0);
    // Las de la cara de abajo no reciben el sol.
    if (s3.w >= 0.5 && dot(s3.xyz, toward) < 0.02) gl_Position = vec4(0.0, 0.0, 2.0, 1.0);
}
