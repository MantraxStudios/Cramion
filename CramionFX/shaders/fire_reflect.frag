#version 450
#extension GL_GOOGLE_include_directive : require

// El fuego y el humo reflejados en lo pulido y lo mojado (un charco, el asfalto tras la
// lluvia, una chapa): los reflejos de la escena solo ven superficies. Va antes de pintar los
// de verdad (fire_composite.frag), que quedan delante.

#include "depth_position.glsl"

layout(std140, set = 0, binding = 0) uniform CameraBuffer {
    mat4 view;
    mat4 projection;
    mat4 view_projection;
    mat4 inverse_view_projection;
    vec4 position;
    mat4 unjittered_view_projection;
    mat4 previous_view_projection;
    vec4 jitter;
} camera;
layout(set = 0, binding = 1) uniform sampler2DArray fire_map;
layout(set = 0, binding = 2) uniform sampler2D scene_depth;
layout(set = 0, binding = 3) uniform sampler2D g_normal;    // rg = normal, b = rugosidad
layout(set = 0, binding = 4) uniform sampler2D g_albedo;
layout(set = 0, binding = 5) uniform sampler2D g_material;  // a = metalico (empaquetado)
layout(set = 0, binding = 6) uniform sampler2DArray fire_soft;  // la misma imagen, cuatro veces menor y lisa (fire_soften.comp)

#define TRANSPARENT_FOG_SET 1
#include "transparent_fog_common.glsl"
#define FIRE_MIRROR_SOFT
#include "fire_mirror.glsl"

layout(push_constant) uniform FireComposite {
    vec4 reach;  // x = donde acaba el ultimo fuego (km), y = lo mas clara que sale una llama
} composite;

layout(location = 0, index = 0) out vec4 out_light;
layout(location = 0, index = 1) out vec4 out_through;

void main() {
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    vec4 surface = texelFetch(g_normal, pixel, 0);
    // (Mas rugoso, el reflejo de la llama es el brillo de la luz que pone.)
    float sharp = 1.0 - smoothstep(0.18, 0.42, surface.b);
    if (sharp <= 0.0) discard;
    float depth = texelFetch(scene_depth, pixel, 0).r;
    if (depth >= 1.0) discard;
    vec2 uv = gl_FragCoord.xy * transparent_fog.screen.xy;
    vec3 offset = offsetFromDepth(camera.view, camera.projection, uv * 2.0 - 1.0, depth);
    float away = length(offset);
    vec3 direction = offset / max(away, 1.0e-5);
    vec2 e = surface.rg;
    vec3 n = vec3(e.x, 1.0 - abs(e.x) - abs(e.y), e.y);
    float t = max(-n.y, 0.0);
    n = normalize(n + vec3(n.x >= 0.0 ? -t : t, 0.0, n.z >= 0.0 ? -t : t));
    vec3 hit;
    float trust = fireMirror(fire_soft, camera.unjittered_view_projection, camera.position.xyz, camera.position.xyz + offset + 0.01 * n,
                             reflect(direction, n), vec2(transparentFireRange().x, composite.reach.x * 1000.0), hit);
    if (trust <= 0.0) discard;
    // Cuanto mas rugoso y mas lejos, mas borroso (texeles de la imagen lisa).
    float blur = 1.3 * surface.b * surface.b * hit.z / (away + hit.z) * 0.5 * abs(camera.projection[1][1]) * float(textureSize(fire_soft, 0).y);
    vec4 seen = mix(textureLod(fire_map, vec3(hit.xy, 0.0), 0.0), textureLod(fire_soft, vec3(hit.xy, 0.0), 0.0), clamp(blur, 0.0, 1.0));
    float keep = fireMirrorEdge(hit.xy) * sharp * trust;
    if (keep * max(1.0 - seen.a, max(seen.r, max(seen.g, seen.b))) < 1.0e-3) discard;

    float packed_a = texelFetch(g_material, pixel, 0).a;
    if (packed_a < 0.0) packed_a = -packed_a - 0.5;
    float metallic = clamp(packed_a - 2.0 * floor(packed_a * 0.5), 0.0, 1.0);
    vec3 albedo = pow(texelFetch(g_albedo, pixel, 0).rgb, vec3(2.2));
    vec3 f0 = mix(vec3(0.04), albedo, metallic);
    float facing = clamp(dot(n, -direction), 0.0, 1.0);
    vec3 fresnel = (f0 + (max(vec3(1.0 - surface.b), f0) - f0) * pow(1.0 - facing, 5.0)) * keep;
    vec3 light = fireMirrored(seen.rgb, fresnel, composite.reach.y) * transparentAirTerms(camera.position.xyz + offset).a;
    // Un humo oscuro tapa el cielo que se reflejaba: de lo que tenia la superficie, su parte.
    float most = max(fresnel.r, max(fresnel.g, fresnel.b));
    float rest = 0.35 * dot(albedo, vec3(0.2126, 0.7152, 0.0722)) * (1.0 - metallic);
    // (La mascara reactiva: el reflejo se mueve con la llama, no con el suelo.)
    out_light = vec4(light, 0.6 * (1.0 - exp(-dot(light, vec3(0.2126, 0.7152, 0.0722)) / composite.reach.y * 3.0)));
    out_through = vec4(vec3(1.0 - (1.0 - seen.a) * most / (most + rest + 1.0e-3)), 1.0);
}
