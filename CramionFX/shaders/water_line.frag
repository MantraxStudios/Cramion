#version 450
#extension GL_GOOGLE_include_directive : require

// La linea del agua en el cristal del objetivo cuando la camara esta a medias:
// el agua sube un poco por el cristal (menisco), una banda oscura con un filo
// claro arriba. Va al final, encima de las dos mitades.

layout(set = 2, binding = 0) uniform CameraBuffer {
    mat4 view;
    mat4 projection;
    mat4 view_projection;
    mat4 inverse_view_projection;
    vec4 position;
} camera;
layout(set = 2, binding = 4) uniform sampler2D g_depth;
layout(set = 2, binding = 6) uniform samplerCube environment_map;

#include "water_common.glsl"

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;

void main() {
    WaterBody b = water.bodies[push.body];
    float depth = texelFetch(g_depth, ivec2(gl_FragCoord.xy), 0).r;
    float scene_z = depth >= 1.0 ? 1e6
                                 : (camera.projection[3][2] - depth * camera.projection[3][3]) /
                                       (camera.projection[2][2] - depth * camera.projection[2][3]);
    float above = lensAbove(b, v_uv, scene_z, water.time_count.x);
    float x = above / max(water.lens.w, 1e-4);
    float band = exp(-x * x * 1.1);
    float glint = exp(-(x - 1.25) * (x - 1.25) * 9.0);
    if (band + glint < 0.015) discard;
    vec3 sky = textureLod(environment_map, vec3(0.0, 1.0, 0.0), 5.0).rgb;
    vec3 dark = mix(b.deep.rgb, b.shallow.rgb, 0.2) * sky * 0.5;
    float a = clamp(band * 0.72 + glint * 0.35, 0.0, 0.9);
    out_color = vec4(mix(dark, sky * 0.55, glint * 0.8), a);
}
