#version 450
#extension GL_GOOGLE_include_directive : require

// Liquidos realistas: la espuma y el rocio, sobre el liquido ya sombreado (y
// sobre la escena, el que vuela). Muchas burbujas juntas dispersan casi toda la
// luz: blancas, con la del sol y la del cielo.

#include "fluid_surface_common.glsl"

layout(set = 0, binding = 39) uniform sampler2D foam_map;
layout(set = 0, binding = 23) uniform sampler2D fluid_front;
layout(set = 0, binding = 24) uniform usampler2D fluid_material;
layout(set = 0, binding = 25) uniform sampler2D fluid_normal;

layout(set = 1, binding = 1) uniform LightBuffer {
    vec4 sun_direction_intensity;
    vec4 sun_color_ambient;
} lights;
const int kShadowCascadeCount = 4;
layout(set = 1, binding = 2) uniform ShadowBuffer {
    mat4 light_view_projection[kShadowCascadeCount];
    vec4 split_distances;
    vec4 texel_world_sizes;
    vec4 params;
} shadows;
layout(set = 1, binding = 3) uniform sampler2DArrayShadow shadow_map;
layout(set = 1, binding = 6) uniform samplerCube environment_map;

#define TRANSPARENT_FOG_SET 2
#include "transparent_fog_common.glsl"

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;

float sunShadow(vec3 world, float view_depth) {
    int cascade = kShadowCascadeCount - 1;
    for (int i = 0; i < kShadowCascadeCount; ++i) {
        if (view_depth < shadows.split_distances[i]) {
            cascade = i;
            break;
        }
    }
    vec3 p = (shadows.light_view_projection[cascade] * vec4(world, 1.0)).xyz;
    vec2 uv = p.xy * 0.5 + 0.5;
    if (p.z > 1.0 || any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) return 1.0;
    return texture(shadow_map, vec4(uv, float(cascade), p.z - 0.0015));
}

void main() {
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    vec4 foam = texelFetch(foam_map, pixel, 0);
    if (foam.x < 0.004) discard;
    float z = foam.y / foam.x;
    float spray = clamp(foam.z / foam.x, 0.0, 1.0);
    // Al amontonarse se tapan unas a otras.
    float cover = 1.0 - exp(-foam.x * 1.1);

    vec2 uv = gl_FragCoord.xy * ff.viewport.zw;
    vec4 far_view = ff.inverse_projection * vec4(uv * 2.0 - 1.0, 0.5, 1.0);
    vec3 ray = normalize(mat3(ff.inverse_view) * (far_view.xyz / far_view.w));
    vec3 forward = -vec3(ff.view[0][2], ff.view[1][2], ff.view[2][2]);
    vec3 world = ff.camera.xyz + ray * (z / max(dot(ray, forward), 1.0e-3));
    vec3 normal = vec3(0.0, 1.0, 0.0);
    vec4 n4 = texelFetch(fluid_normal, pixel, 0);
    if (texelFetch(fluid_material, pixel, 0).r != 0u && n4.w > 1.0e-3) normal = normalize(mix(normalize(n4.xyz), normal, spray));

    vec3 to_sun = normalize(-lights.sun_direction_intensity.xyz);
    vec3 sun = pow(lights.sun_color_ambient.rgb, vec3(2.2)) * lights.sun_direction_intensity.w;
    if (dot(sun, sun) > 0.0) sun *= mix(1.0, sunShadow(world + normal * 0.01, z), shadows.params.y);
    vec3 ambient = textureLod(environment_map, normal, 5.0).rgb;
    float facing = mix(max(dot(normal, to_sun), 0.0) * 0.8 + 0.2, 0.55, spray);
    vec3 color = vec3(0.90, 0.92, 0.93) * (sun * facing + ambient) + sun * min(foam.w * 3.0 / max(cover, 0.05), 4.0);
    // (Vista a contraluz, el rocio se enciende.)
    color += sun * spray * pow(clamp(dot(ray, to_sun), 0.0, 1.0), 6.0) * 1.5;
    float alpha = cover * mix(0.86, 0.55, spray);
    out_color = vec4(fogTransparentAt(color, 1.0, world), alpha);
}
