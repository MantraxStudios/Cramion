// El aire iluminado (volumetric_froxels.comp): la camara, las luces y sus
// sombras. Que hay en el aire, en air_medium.glsl.

// Deben coincidir con lighting.frag (y scene::kMax...).
const int kMaxPointLights = 32;
const int kMaxSpotLights = 8;
const int kShadowCascadeCount = 4;
const int kMaxShadowedSpotLights = 8;
const int kMaxShadowedPointLights = 8;
const int kPointShadowFaceCount = 6;

struct PointLightGpu {
    vec4 position_range;    // xyz = posicion, w = alcance
    vec4 color_intensity;   // rgb = color (lineal), a = intensidad
    vec4 shadow;            // x   = hueco de sombra (-1 = sin sombra)
};

struct SpotLightGpu {
    vec4 position_range;       // xyz = posicion,  w = alcance
    vec4 direction_intensity;  // xyz = direccion, w = intensidad
    vec4 color_inner;          // rgb = color (lineal), a = cos del angulo interior
    vec4 outer_shadow;         // x   = cos del angulo exterior, y = hueco de sombra
};

layout(set = 0, binding = 0) uniform CameraBuffer {
    mat4 view;
    mat4 projection;
    mat4 view_projection;
    mat4 inverse_view_projection;
    vec4 position;
    mat4 unjittered_view_projection;
    mat4 previous_view_projection;
    vec4 jitter;  // xy = desplazamiento del TAA (en NDC)
} camera;

// El principio de GpuLights (lighting.frag), hasta el tinte del cielo.
layout(set = 0, binding = 1) uniform LightBuffer {
    vec4 sun_direction_intensity;  // xyz = direccion de los rayos, w = intensidad
    vec4 sun_color_ambient;        // rgb = color del sol
    vec4 ambient_color;
    vec4 sky_sun;                  // w = luz de dia (0..1)
    vec4 sky_moon;
    ivec4 counts;                  // x = puntuales, y = focos, w = 1 con GI (gi_map)
    PointLightGpu points[kMaxPointLights];
    SpotLightGpu spots[kMaxSpotLights];
    vec4 probes[2];
    vec4 clouds;                   // x = 1 si hay nubes, w = cuanto cubren
    vec4 environment;              // x = 1 si el cielo es una foto (HDR)
    vec4 rain;
    vec4 flood;
    vec4 cloud_shadow;             // xy = centro del mapa de sombra de las nubes (x, z), z = lado (m; 0 = no)
    vec4 rt_shadows;               // z = destello de un rayo
    vec4 sky_map;
    vec4 sky_map_depth;
    vec4 probe_trust;
    vec4 sky_tint;                 // w = peso del degradado del Sky (0 = cielo fisico)
} lights;

layout(set = 0, binding = 2) uniform ShadowBuffer {
    mat4 light_view_projection[kShadowCascadeCount];
    vec4 split_distances;
    vec4 texel_world_sizes;
    vec4 params;  // x = resolucion, y = intensidad de la sombra
    mat4 far_view_projection[4];  // sombras lejanas (far_shadows.glsl)
    vec4 far_texels;
    vec4 far_params;
} shadows;

layout(set = 0, binding = 3) uniform sampler2DArrayShadow shadow_map;
#define FAR_SHADOW_MAP shadow_map
#include "far_shadows.glsl"
layout(set = 0, binding = 4) uniform sampler2D g_depth;

// Sombras de las luces locales (como en lighting.frag): los focos una capa
// cada uno, las puntuales seis (una por cara del cubo).
layout(set = 0, binding = 5) uniform sampler2DArrayShadow spot_shadow_maps;
layout(set = 0, binding = 6) uniform sampler2DArrayShadow point_shadow_maps;
layout(set = 0, binding = 7) uniform LocalShadowBuffer {
    mat4 spot_view_projection[kMaxShadowedSpotLights];
    mat4 point_view_projection[kMaxShadowedPointLights * kPointShadowFaceCount];
    vec4 spot_params[kMaxShadowedSpotLights];
    vec4 point_params[kMaxShadowedPointLights];  // y = fundido
    vec4 params;  // z = intensidad de la sombra
} local_shadows;

// Irradiancia del cielo en armonicos esfericos, ya dividida por pi (la de
// lighting.frag): el coeficiente 0 da la radiancia media.
layout(set = 0, binding = 8) readonly buffer Irradiance {
    vec4 coefficients[9];
} irradiance_sh;

// Volumenes de niebla locales (GpuFogVolumes): cajas o esferas con su
// densidad, color, borde suave y ruido (niebla de un pantano, humo en una
// habitacion, vaho en una cueva, una nube suelta).
const int kMaxFogVolumes = 16;
struct FogVolumeGpu {
    mat4 to_local;        // mundo -> local (caja [-0.5, 0.5]^3, esfera de radio 0.5)
    vec4 color_density;   // rgb = albedo lineal, a = densidad (1/m)
    vec4 params;          // x = forma (0 caja, 1 esfera), y = borde, z = ruido, w = baldosas del ruido por metro
    vec4 shape;           // x = cuanto cae con la altura (0..1), y = lo que mide por dentro (m)
    vec4 noise_offset;    // xyz = desplazamiento del ruido (0..1: origen del mundo y viento)
};
layout(set = 0, binding = 9) uniform FogVolumeBuffer {
    ivec4 count;
    FogVolumeGpu volumes[kMaxFogVolumes];
} fog_volumes;

layout(push_constant) uniform PushConstants {
    // x = densidad del polvo (1/m), y = anisotropia del polvo (g de
    // Henyey-Greenstein), z, w = libres
    vec4 params;
    // x = libre, y = 1 sin luces locales (solo el sol y el cielo: el ultimo
    // nivel del presupuesto), z, w = tramo del rayo con polvo (m desde la
    // camara: desde, hasta)
    vec4 quality;
} push;

const float kPi = 3.14159265;
// Fraccion isotropa de la fase.
const float kIsotropicMix = 0.25;
// Cuanto de la luz del cielo dispersa el polvo (1 = todo; menos porque el
// suelo y los objetos tapan parte del cielo).
const float kSkyScatter = 0.6;

vec3 toLinear(vec3 color) {
    return pow(color, vec3(2.2));
}

float linearDepth(float depth) {
    return (camera.projection[3][2] - depth * camera.projection[3][3]) / (camera.projection[2][2] - depth * camera.projection[2][3]);
}

vec3 viewFromDepth(vec2 uv, float depth) {
    float z = linearDepth(depth);
    vec2 ndc = uv * 2.0 - 1.0;
    // Con el desplazamiento del centro ([2][0], [2][1]): cada ojo de un casco
    // de VR tiene un campo de vision asimetrico (y el TAA mueve el centro con
    // su jitter). Sin el, en VR todo salia desplazado y la luz se ennegrecia.
    // Forma general (perspectiva y ortografica): w del clip = P[2][3] z_v +
    // P[3][3] con z_v = -z. En perspectiva es lo de siempre, (ndc + P[2][.]) z / P[.][.].
    float w = camera.projection[3][3] - camera.projection[2][3] * z;
    return vec3((ndc.x * w + camera.projection[2][0] * z - camera.projection[3][0]) / camera.projection[0][0],
                (ndc.y * w + camera.projection[2][1] * z - camera.projection[3][1]) / camera.projection[1][1], -z);
}

// --- Sol ---

// 1 si al punto le llega el sol, 0 si esta en sombra. Fuera de la cascada
// elegida, la siguiente; fuera de todas, iluminado (como en lighting.frag).
//
// A lo largo del rayo la profundidad de vista y el clip de cada cascada son
// lineales en t: se calculan una vez antes de la marcha (sunRayStart) y en
// cada paso solo se suman (antes, una matriz por paso con indice dinamico).
float ray_view_depth0;
float ray_view_depth_step;
vec4 ray_light_clip0[kShadowCascadeCount];
vec4 ray_light_clip_step[kShadowCascadeCount];
vec3 ray_origin;
vec3 ray_direction;

void sunRayStart(vec3 origin, vec3 direction) {
    ray_origin = origin;
    ray_direction = direction;
    ray_view_depth0 = -(camera.view * vec4(origin, 1.0)).z;
    ray_view_depth_step = -(mat3(camera.view) * direction).z;
    for (int i = 0; i < kShadowCascadeCount; ++i) {
        ray_light_clip0[i] = shadows.light_view_projection[i] * vec4(origin, 1.0);
        ray_light_clip_step[i] = shadows.light_view_projection[i] * vec4(direction, 0.0);
    }
}

float sunVisibility(float t) {
    float view_depth = ray_view_depth0 + ray_view_depth_step * t;
    int cascade = kShadowCascadeCount - 1;
    for (int i = 0; i < kShadowCascadeCount; ++i) {
        if (view_depth < shadows.split_distances[i]) {
            cascade = i;
            break;
        }
    }
    // Fuera de la elegida (se dibujo con el encuadre de hace unos frames: se
    // actualizan por turnos y la camara giro), la siguiente, que cubre mas
    // (como shadowFactor en lighting.frag). Antes contaba como iluminado y el
    // sol se colaba unos frames en los interiores.
    for (; cascade < kShadowCascadeCount; ++cascade) {
        vec4 light_clip = ray_light_clip0[cascade] + ray_light_clip_step[cascade] * t;
        vec3 projected = light_clip.xyz / light_clip.w;
        vec2 uv = projected.xy * 0.5 + 0.5;
        if (projected.z > 1.0 || projected.z < 0.0 || any(lessThan(uv, vec2(0.0))) ||
            any(greaterThan(uv, vec2(1.0)))) {
            continue;
        }
        float lit = texture(shadow_map, vec4(uv, float(cascade), projected.z));
        // Al final de la ultima cascada se funde con las sombras lejanas, como
        // en la superficie (shadowFactor de lighting.frag). Sin esto, las
        // columnas oscuras del aire se cortaban de golpe en un plano a esa
        // distancia.
        return mix(1.0, withFarSunShadow(lit, view_depth, ray_origin + ray_direction * t), shadows.params.y);
    }
    // Ninguna lo cubre: lo que digan las lejanas (sin ellas, iluminado).
    return mix(1.0, farSunShadow(ray_origin + ray_direction * t), shadows.params.y);
}

// --- Luces locales ---

int shadowSlot(float encoded) {
    return int(floor(encoded + 0.5));
}

// Una muestra filtrada por hardware; fuera del frustum de la luz, iluminado.
float localShadowLookup(sampler2DArrayShadow map, vec4 light_clip, float layer) {
    if (light_clip.w <= 0.0) {
        return 1.0;
    }
    vec3 projected = light_clip.xyz / light_clip.w;
    vec2 uv = projected.xy * 0.5 + 0.5;
    if (projected.z > 1.0 || projected.z < 0.0 || any(lessThan(uv, vec2(0.0))) ||
        any(greaterThan(uv, vec2(1.0)))) {
        return 1.0;
    }
    return texture(map, vec4(uv, layer, projected.z));
}

float spotVisibility(int slot, vec3 p) {
    vec4 light_clip = local_shadows.spot_view_projection[slot] * vec4(p, 1.0);
    float lit = localShadowLookup(spot_shadow_maps, light_clip, float(slot));
    return mix(1.0, lit, local_shadows.params.z);
}

// Cara del cubo por el eje dominante (mismo orden que la CPU: +X, -X, +Y,
// -Y, +Z, -Z).
float pointVisibility(int slot, vec3 light_position, vec3 p) {
    vec3 direction = p - light_position;
    vec3 magnitude = abs(direction);
    int face;
    if (magnitude.x >= magnitude.y && magnitude.x >= magnitude.z) {
        face = direction.x > 0.0 ? 0 : 1;
    } else if (magnitude.y >= magnitude.z) {
        face = direction.y > 0.0 ? 2 : 3;
    } else {
        face = direction.z > 0.0 ? 4 : 5;
    }
    int layer = slot * kPointShadowFaceCount + face;
    vec4 light_clip = local_shadows.point_view_projection[layer] * vec4(p, 1.0);
    float lit = localShadowLookup(point_shadow_maps, light_clip, float(layer));
    return mix(1.0, lit, local_shadows.params.z * local_shadows.point_params[slot].y);
}

// Tramo [entrada, salida] del rayo dentro de la esfera de alcance de una
// luz; vacio (x > y) si no la toca.
vec2 sphereSegment(vec3 origin, vec3 direction, vec3 center, float radius, float max_t) {
    vec3 offset = origin - center;
    float b = dot(offset, direction);
    float c = dot(offset, offset) - radius * radius;
    float discriminant = b * b - c;
    if (discriminant <= 0.0) {
        return vec2(1.0, 0.0);
    }
    float s = sqrt(discriminant);
    return vec2(max(-b - s, 0.0), min(-b + s, max_t));
}

// Media de 1 / (d^2 + 1) entre las distancias t0 y t1 del rayo a una luz que
// pasa a `closest` metros de el, con el punto mas cercano en `center`: exacta
// (arco tangente). Con una muestra por rebanada, la que caia junto a la
// lampara contaba por toda la rebanada y el halo temblaba.
float attenuationMean(float t0, float t1, float center, float closest2) {
    float w = sqrt(closest2 + 1.0);
    float a = (t0 - center) / w;
    float b = (t1 - center) / w;
    return (atan(b) - atan(a)) * w / max((t1 - t0) * w * w, 1e-6);
}

// Apagado al llegar al alcance (como attenuation() de lighting.frag, sin el
// 1/d^2, que va aparte).
float rangeWindow(float distance_to_light, float range) {
    float ratio = distance_to_light / max(range, 0.0001);
    float window = clamp(1.0 - ratio * ratio * ratio * ratio, 0.0, 1.0);
    return window * window;
}

// Luz de la puntual `l` en p, sin el 1/d^2 (attenuationMean). `cosine` = 1
// mirando hacia la lampara.
vec3 pointLight(int l, vec3 p, vec3 direction, out float cosine) {
    vec3 from_light = p - lights.points[l].position_range.xyz;
    float d = length(from_light);
    // La luz viaja de la lampara al punto y de ahi a la camara (-direction).
    cosine = dot(from_light / max(d, 1e-4), -direction);
    float window = rangeWindow(d, lights.points[l].position_range.w);
    if (window <= 0.0) return vec3(0.0);
    float visibility = 1.0;
    int slot = shadowSlot(lights.points[l].shadow.x);
    if (slot >= 0 && local_shadows.params.z > 0.0) {
        visibility = pointVisibility(slot, lights.points[l].position_range.xyz, p);
    }
    return lights.points[l].color_intensity.rgb * (lights.points[l].color_intensity.a * window * visibility);
}

// Igual para el foco `l` (con su cono).
vec3 spotLight(int l, vec3 p, vec3 direction, out float cosine) {
    vec3 from_light = p - lights.spots[l].position_range.xyz;
    float d = length(from_light);
    vec3 travel = from_light / max(d, 1e-4);
    cosine = dot(travel, -direction);
    // Cono: 1 dentro del angulo interior, 0 fuera del exterior.
    float cone_cos = dot(travel, normalize(lights.spots[l].direction_intensity.xyz));
    float inner_cos = lights.spots[l].color_inner.a;
    float outer_cos = lights.spots[l].outer_shadow.x;
    float cone = clamp((cone_cos - outer_cos) / max(inner_cos - outer_cos, 0.0001), 0.0, 1.0);
    float window = rangeWindow(d, lights.spots[l].position_range.w);
    if (cone * window <= 0.0) return vec3(0.0);
    float visibility = 1.0;
    int slot = shadowSlot(lights.spots[l].outer_shadow.y);
    if (slot >= 0 && local_shadows.params.z > 0.0) {
        visibility = spotVisibility(slot, p);
    }
    return lights.spots[l].color_inner.rgb *
           (lights.spots[l].direction_intensity.w * cone * cone * window * visibility);
}
