#version 450
#extension GL_GOOGLE_include_directive : require

// Bajo el agua (la camara dentro de un oceano, lago o rio): lo que se ve por
// debajo de la superficie se tine y se pierde con la distancia (la misma
// absorcion y luz dispersada que la superficie vista desde abajo en
// water.frag). Se decide por pixel donde su rayo sale del cristal del
// objetivo (lensAbove, la misma cuenta que water.frag): si la linea del agua
// cruza la pantalla, cada mitad se ve como toca. La linea (el menisco) la
// dibuja despues water_line.frag.
//
//   - Causticas del sol (con su sombra) en lo que hay bajo la superficie.
//   - Rayos de sol: la luz que entra por las olas, en haces a lo largo de la
//     direccion del sol, con la sombra de lo que hay encima.
//   - Particulas en suspension (motas que brillan con la luz del agua).
//
// Lo que se ve fuera del agua (el cielo detras de la superficie) lo pinta
// despues water.frag con la ventana de Snell: aqui el cielo de la copia de la
// escena se trata como agua lejana, nunca como luz directa (antes el cielo
// HDR sin atenuar salia en blanco).

layout(set = 2, binding = 0) uniform CameraBuffer {
    mat4 view;
    mat4 projection;
    mat4 view_projection;
    mat4 inverse_view_projection;
    vec4 position;
} camera;

struct PointLightGpu {
    vec4 position_range;
    vec4 color_intensity;
    vec4 shadow;
};
struct SpotLightGpu {
    vec4 position_range;
    vec4 direction_intensity;
    vec4 color_inner;
    vec4 outer_shadow;
};
layout(set = 2, binding = 1) uniform LightBuffer {
    vec4 sun_direction_intensity;
    vec4 sun_color_ambient;
    vec4 ambient_color;
    vec4 sky_sun;
    vec4 sky_moon;
    ivec4 counts;
    PointLightGpu points[32];
    SpotLightGpu spots[8];
    vec4 probes[2];
    vec4 clouds;
    vec4 environment;
} lights;
const int kShadowCascadeCount = 4;
layout(set = 2, binding = 2) uniform ShadowBuffer {
    mat4 light_view_projection[kShadowCascadeCount];
    vec4 split_distances;
    vec4 texel_world_sizes;
    vec4 params;
    mat4 far_view_projection[4];  // sombras lejanas (far_shadows.glsl)
    vec4 far_texels;
    vec4 far_params;
} shadows;
layout(set = 2, binding = 3) uniform sampler2DArrayShadow shadow_map;
#define FAR_SHADOW_MAP shadow_map
#include "far_shadows.glsl"
layout(set = 2, binding = 4) uniform sampler2D g_depth;
layout(set = 2, binding = 5) uniform sampler2D scene_color;
layout(set = 2, binding = 6) uniform samplerCube environment_map;

#define WATER_INSIDE
#include "water_common.glsl"

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;

const float kMaxRadiance = 40.0;
const float kMaxViewDistance = 300.0;  // el cielo detras: agua "infinita"

vec3 toLinear(vec3 c) { return pow(c, vec3(2.2)); }

vec3 worldFromDepth(vec2 uv, float depth) {
    vec4 world = camera.inverse_view_projection * vec4(uv * 2.0 - 1.0, depth, 1.0);
    return world.xyz / world.w;
}

// Sombra del sol en un punto (la misma que water.frag).
float sunShadow(vec3 world_position) {
    float view_depth = -(camera.view * vec4(world_position, 1.0)).z;
    int cascade = kShadowCascadeCount - 1;
    for (int i = 0; i < kShadowCascadeCount; ++i) {
        if (view_depth < shadows.split_distances[i]) {
            cascade = i;
            break;
        }
    }
    vec4 light_clip = shadows.light_view_projection[cascade] * vec4(world_position, 1.0);
    vec3 projected = light_clip.xyz / light_clip.w;
    vec2 uv = projected.xy * 0.5 + 0.5;
    float lit = 1.0;
    if (projected.z <= 1.0 && projected.z >= 0.0 && all(greaterThanEqual(uv, vec2(0.0))) && all(lessThanEqual(uv, vec2(1.0)))) {
        lit = texture(shadow_map, vec4(uv, float(cascade), projected.z - 0.0015));
    }
    return mix(1.0, withFarSunShadow(lit, view_depth, world_position), shadows.params.y);
}

void main() {
    WaterBody b = water.bodies[push.body];
    int type = int(b.extent.z + 0.5);
    float t = water.time_count.x;
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    float depth = texelFetch(g_depth, pixel, 0).r;

    // El punto de la escena en este pixel y su normal (por las derivadas de
    // la posicion), y la altura de la linea del agua en el plano cercano:
    // todo antes del discard (despues las derivadas no estan definidas).
    vec3 surface_point = worldFromDepth(v_uv, depth);
    vec3 surface_normal = normalize(cross(dFdx(surface_point), dFdy(surface_point)));
    if (dot(surface_normal, camera.position.xyz - surface_point) < 0.0) surface_normal = -surface_normal;
    float scene_z = -(camera.view * vec4(surface_point, 1.0)).z;
    // > 0: este pixel mira desde fuera del agua (de la superficie se encarga water.frag).
    if (lensAbove(b, v_uv, depth >= 1.0 ? 1e6 : scene_z, t) > 0.0) discard;
    vec3 near_point = worldFromDepth(v_uv, 0.0);
    vec3 scene = texelFetch(scene_color, pixel, 0).rgb;

    vec3 ray = near_point - camera.position.xyz;
    ray = dot(ray, ray) > 1e-12 ? normalize(ray) : normalize(surface_point - camera.position.xyz);
    float distance = depth >= 1.0 ? kMaxViewDistance : length(surface_point - camera.position.xyz);
    scene = min(scene, vec3(kMaxRadiance));

    vec3 sun_direction = normalize(-lights.sun_direction_intensity.xyz);
    float sun_height = clamp(sun_direction.y, 0.0, 1.0);
    vec3 sun_radiance = toLinear(lights.sun_color_ambient.rgb) * lights.sun_direction_intensity.w;
    vec3 ambient = textureLod(environment_map, vec3(0.0, 1.0, 0.0), 6.0).rgb +
                   toLinear(lights.ambient_color.rgb) * lights.sun_color_ambient.a;
    // Nivel medio del agua (para la luz que baja): el rio y los bloques, el de la camara.
    float level = type >= 2 ? b.extra.z : b.origin.y;

    // --- Causticas sobre lo que hay bajo el agua ---
    if (depth < 1.0 && b.look.z > 0.0 && sun_direction.y > 0.0) {
        float water_above = level - surface_point.y;  // metros de agua encima
        if (water_above > 0.0) {
            // Proyectadas desde el sol hasta la superficie (se mueven con el
            // punto de entrada de la luz, no con la camara).
            vec2 entry = surface_point.xz + sun_direction.xz / max(sun_direction.y, 0.2) * water_above;
            float facing = smoothstep(-0.1, 0.6, dot(surface_normal, sun_direction));
            float c = caustic(entry - b.origin.xz, t * 1.3) * b.look.z * sunShadow(surface_point) *
                      sun_height * facing * smoothstep(0.0, 0.4, water_above) * exp(-water_above * 0.35);
            scene *= 1.0 + c;
        }
    }

    // --- Niebla, rayos de sol y motas (water_common.glsl) ---
    // Si el rayo sale del agua antes de llegar a lo que se ve, encima va la superficie
    // (water.frag) con sus propios rayos: aqui solo la niebla.
    bool covered = ray.y * distance > max(-water.lens.z, 0.0) + b.waves.x * 2.0 + 0.5;
    int steps = covered ? 0 : water.ocean.w > 0.5 ? 5 : 6;
    vec3 color = waterInside(b, scene, ray, distance, sun_direction, sun_radiance, ambient, t, steps);

    if (any(isnan(color))) color = vec3(0.0);
    out_color = vec4(min(color, vec3(kMaxRadiance)), 1.0);
}
