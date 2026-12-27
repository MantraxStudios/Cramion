#version 450
#extension GL_GOOGLE_include_directive : require

// La luna que se ve delante en cada pixel, antes de dibujar el vidrio: su normal
// y su rugosidad (y su profundidad, en el depth de esta pasada). De ahi salen los
// rayos de sus reflejos (rt_reflections.comp con kGlass), que glass.frag pone en
// esa luna. Las que quedan detras de otra se siguen reflejando como sin rayos.

layout(set = 1, binding = 2) uniform sampler2D normal_map;
layout(set = 1, binding = 9) uniform MaterialUv {
    vec4 material_uv;
};

// Debe coincidir con GpuSkinnedPush (y con skinned.vert).
layout(push_constant) uniform PushConstants {
    mat4 model;
    vec4 base_color;
    vec4 emissive;
    vec4 material;
    uint bone_offset;
    float reflectance;
    uint pick_id;  // modelo de sombreado (bits 0-3) y parametros (8-31)
    uint flags;
} push;

layout(set = 2, binding = 0) uniform CameraBuffer {
    mat4 view;
    mat4 projection;
    mat4 view_projection;
    mat4 inverse_view_projection;
    vec4 position;
} camera;
layout(set = 2, binding = 4) uniform sampler2D g_depth;  // lo opaco

layout(location = 0) in vec3 v_normal;
layout(location = 1) in vec2 v_uv;
layout(location = 2) in vec4 v_tangent;
layout(location = 3) in vec3 v_world_position;

layout(location = 0) out vec4 out_surface;  // como g_normal: rg = normal, b = rugosidad

#include "glass_normal.glsl"
#include "glass_traced.glsl"

// La de gbuffer_surface.glsl (la lee decodeNormal de rt_common.glsl).
vec2 encodeNormal(vec3 n) {
    n /= abs(n.x) + abs(n.y) + abs(n.z);
    vec2 wrapped = (1.0 - abs(n.zx)) * vec2(n.x >= 0.0 ? 1.0 : -1.0, n.z >= 0.0 ? 1.0 : -1.0);
    return n.y >= 0.0 ? n.xz : wrapped;
}

void main() {
    // El vidrio esmerilado no: su reflejo es una mancha, y con un rayo por pixel
    // saldria con ruido.
    float roughness = glassRoughness(push.pick_id, push.material.y);
    if (roughness > kTracedGlassRoughness) discard;
    if (gl_FragCoord.z > texelFetch(g_depth, ivec2(gl_FragCoord.xy), 0).r) discard;  // tapado
    vec3 view_direction = normalize(camera.position.xyz - v_world_position);
    out_surface = vec4(encodeNormal(glassNormal(v_uv * material_uv.xy + material_uv.zw, view_direction)), roughness, 0.0);
}
