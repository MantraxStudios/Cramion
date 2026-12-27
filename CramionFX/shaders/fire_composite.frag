#version 450
#extension GL_GOOGLE_include_directive : require

// Pone el fuego y el humo ya trazados sobre la escena iluminada, con el aire que
// hay delante de ellos (su reflejo, fire_reflect.frag, va antes). Lo que se pinta despues
// (vidrio, agua, particulas) los lee por su cuenta (transparent_fog_common.glsl), asi
// que quedan bien delante y detras.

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

#define TRANSPARENT_FOG_SET 1
#include "transparent_fog_common.glsl"

layout(push_constant) uniform FireComposite {
    vec4 reach;  // x = donde acaba el ultimo fuego (km), y = lo mas clara que sale una llama
} composite;

// La imagen, a media resolucion, ampliada con una curva (Catmull-Rom, cinco lecturas): la
// llama guarda sus bordes. Sin salirse de lo que hay alrededor mas de la mitad.
vec4 fireSharp(vec2 uv, vec4 plain) {
    vec2 size = vec2(textureSize(fire_map, 0).xy);
    vec2 position = uv * size;
    vec2 center = floor(position - 0.5) + 0.5;
    vec2 f = position - center;
    vec2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
    vec2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
    vec2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
    vec2 w3 = f * f * (-0.5 + 0.5 * f);
    vec2 w12 = w1 + w2;
    vec2 tc12 = (center + w2 / w12) / size;
    vec2 tc0 = (center - 1.0) / size;
    vec2 tc3 = (center + 2.0) / size;
    vec4 sum = textureLod(fire_map, vec3(tc12.x, tc0.y, 0.0), 0.0) * (w12.x * w0.y) +
               textureLod(fire_map, vec3(tc0.x, tc12.y, 0.0), 0.0) * (w0.x * w12.y) +
               textureLod(fire_map, vec3(tc12, 0.0), 0.0) * (w12.x * w12.y) +
               textureLod(fire_map, vec3(tc3.x, tc12.y, 0.0), 0.0) * (w3.x * w12.y) +
               textureLod(fire_map, vec3(tc12.x, tc3.y, 0.0), 0.0) * (w12.x * w3.y);
    sum /= w12.x * w0.y + w0.x * w12.y + w12.x * w12.y + w3.x * w12.y + w12.x * w3.y;
    vec4 room = 0.5 * vec4(plain.rgb, 1.0 - plain.a);
    return clamp(sum, vec4(max(plain.rgb - room.rgb, vec3(0.0)), max(plain.a - room.a, 0.0)),
                 vec4(plain.rgb + room.rgb, min(plain.a + room.a, 1.0)));
}

// El fuego que hay delante de un punto: como cloudLayer, pero de los cuatro texeles de
// alrededor solo valen los que ven lo mismo que este pixel (un tronco dentro de la
// hoguera tiene llama por delante y por detras).
vec4 fireLayer(vec2 uv, float distance_to_point, out float mean) {
    float distance_km = distance_to_point * 0.001;
    ivec2 size = textureSize(fire_map, 0).xy;
    vec2 p = uv * vec2(size) - 0.5;
    ivec2 base = ivec2(floor(p));
    vec2 f = p - vec2(base);
    float own = min(distance_km, composite.reach.x);
    vec4 limits = min(textureGather(fire_map, vec3(uv, 1.0), 2), vec4(composite.reach.x));
    vec4 same = step(abs(limits - own), vec4(0.05 * own));
    vec4 seen = textureLod(fire_map, vec3(uv, 0.0), 0.0);
    vec4 info = textureLod(fire_map, vec3(uv, 1.0), 0.0);
    // Un humo que tapa lo de detras no tiene borde donde lo tiene lo de detras.
    vec4 longer = step(vec4(own), limits);
    same = max(same, longer * step(cloudBack(seen.a, info.xy), own));
    same = max(same, (1.0 - longer) * step(seen.a, 0.04));
    if (same != vec4(1.0)) {
        // Orden de textureGather: (0,1), (1,1), (1,0), (0,0).
        vec4 w = vec4((1.0 - f.x) * f.y, f.x * f.y, f.x * (1.0 - f.y), (1.0 - f.x) * (1.0 - f.y)) + 0.01;
        w *= mix(vec4(1.0e-3), vec4(1.0), same);
        w /= dot(w, vec4(1.0));
        ivec2 last = size - 1;
        const ivec2 kCorner[4] = ivec2[4](ivec2(0, 1), ivec2(1, 1), ivec2(1, 0), ivec2(0, 0));
        seen = vec4(0.0);
        info = vec4(0.0);
        for (int i = 0; i < 4; ++i) {
            ivec2 q = clamp(base + kCorner[i], ivec2(0), last);
            seen += texelFetch(fire_map, ivec3(q, 0), 0) * w[i];
            vec4 one = texelFetch(fire_map, ivec3(q, 1), 0);
            info += vec4(one.xy, min(one.z, kCloudInfinite), one.w) * w[i];
        }
    } else {
        seen = fireSharp(uv, seen);
    }
    mean = min(1000.0 * info.y / max(1.0 - seen.a, 1.0e-3), distance_to_point);
    if (any(greaterThan(same, vec4(0.5))) || distance_km >= info.z) return seen;
    return cloudUntil(seen, info.xy, distance_km, info.z);
}

// Dos salidas para la mezcla: color = luz + escena * lo que deja ver, y el alfa
// (la mascara reactiva del TAA y de los escaladores) se queda con el mayor.
layout(location = 0, index = 0) out vec4 out_light;
layout(location = 0, index = 1) out vec4 out_through;

void main() {
    vec2 uv = gl_FragCoord.xy * transparent_fog.screen.xy;
    float depth = texelFetch(scene_depth, ivec2(gl_FragCoord.xy), 0).r;
    vec3 offset = offsetFromDepth(camera.view, camera.projection, uv * 2.0 - 1.0, min(depth, 0.99999));
    float far_away = length(offset);
    vec3 direction = offset / max(far_away, 1.0e-5);
    float mean = 0.0;
    vec4 seen = fireLayer(uv - camera.jitter.xy * 0.5, depth >= 1.0 ? 1.0e9 : far_away, mean);
    if (seen.a > 0.9995 && max(seen.r, max(seen.g, seen.b)) < 1.0e-4) discard;
    vec4 air = transparentAirTerms(camera.position.xyz + direction * mean);
    vec3 light = seen.rgb * air.a + air.rgb * (1.0 - seen.a);
    out_light = vec4(light, clamp(1.5 * (1.0 - seen.a), 0.0, 0.85));
    out_through = vec4(vec3(seen.a), 1.0);
}
