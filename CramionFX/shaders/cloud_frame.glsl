// Lo que comparten las pasadas de las nubes volumetricas (VolumetricClouds):
// la camara, los ajustes del cuadro y las texturas. El mismo set para todas.

#include "depth_position.glsl"

const float kNoLimit = 1.0e9;  // m: el rayo no choca con nada (cielo)

layout(std140, set = 0, binding = 0) uniform CameraBuffer {
    mat4 view;
    mat4 projection;
    mat4 view_projection;
    mat4 inverse_view_projection;
    vec4 position;
    mat4 unjittered_view_projection;
    mat4 previous_view_projection;
    vec4 jitter;  // xy = desplazamiento de este cuadro en NDC
} camera;

// Debe coincidir con GpuCloudFrame (VolumetricClouds.h).
layout(std140, set = 0, binding = 1) uniform CloudFrame {
    vec4 to_light;        // xyz = hacia la luz direccional (sol o luna), w = altura de la escena en y = 0 (m)
    vec4 light_coverage;  // rgb = su radiancia, a = cobertura (0..1)
    vec4 params;          // x = cuadro del ruido, y = densidad, zw = origen del mundo + viento xz (m, mod 168 km)
    vec4 layer;           // x = base (m), y = cima (m), z = tipo (0 estratos .. 1 cumulonimbos), w = pasos por rayo
    vec4 slant;           // xy = cuanto se inclina la cima con el viento (m), z = aire de la perspectiva aerea, w = fuerza de la sombra
    vec4 shadow;          // mapas de sombra: xy = centro (x, z de la escena), z = lado del cercano (m), w = lado del lejano
    vec4 flash;           // rayo (ambiente): xyz = donde cayo, w = brillo del destello (0 = nada)
    vec4 sizes;           // xy = texeles que se trazan, zw = texeles del resultado (media resolucion)
    vec4 pattern;         // xy = texel que toca de cada bloque, z = lado del bloque (2, o 1 = todos), w = 1 si hay historia
    vec4 drift;           // xyz = lo que han andado las nubes desde el cuadro anterior (m), w = peso minimo de lo nuevo
    vec4 sun_low;         // rgb = radiancia de la luz a la altura de la base
    vec4 sun_high;        // rgb = y a la de la cima (con el sol bajo, menos roja: hay menos aire encima)
} clouds;

layout(set = 0, binding = 2) uniform sampler3D cloud_noise;
layout(set = 0, binding = 3) uniform sampler2D sky_lut;
layout(set = 0, binding = 4) uniform sampler2D scene_depth;
layout(set = 0, binding = 5) uniform sampler2DArray cloud_traced;   // capa 0: rgb = luz, a = lo que dejan ver
layout(set = 0, binding = 6) uniform sampler2DArray cloud_history;  // capa 1: ver cloud_layer.glsl
layout(set = 0, binding = 7) uniform sampler2D blue_noise;
layout(set = 0, binding = 8, rgba16f) uniform writeonly image2DArray cloud_output;

#define CLOUD_COVERAGE clouds.light_coverage.a
#define CLOUD_TYPE clouds.layer.z
#define CLOUD_BOTTOM clouds.layer.x
#define CLOUD_TOP clouds.layer.y
#define CLOUD_ORIGIN clouds.params.zw
#define CLOUD_SLANT clouds.slant.xy
#define CLOUD_TO_LIGHT clouds.to_light.xyz
#define CLOUD_LIGHT clouds.light_coverage.rgb
#define CLOUD_LIGHT_LOW clouds.sun_low.rgb
#define CLOUD_LIGHT_HIGH clouds.sun_high.rgb
#define CLOUD_DENSITY clouds.params.y
#define CLOUD_STEPS int(clouds.layer.w)
#define CLOUD_FLASH clouds.flash

// Direccion del mundo del punto `uv` de la pantalla (sin el jitter del TAA:
// el resultado no tiembla con el; quien lo lee descuenta el jitter).
vec3 cloudViewOffset(vec2 uv, float depth) {
    return offsetFromDepth(camera.view, camera.projection, uv * 2.0 - 1.0 + camera.jitter.xy, depth);
}

// Distancia a lo mas lejano que se ve en ese texel (kNoLimit si asoma cielo).
float cloudSceneLimit(vec2 uv) {
    vec4 d = textureGather(scene_depth, uv + camera.jitter.xy * 0.5, 0);
    float farthest = max(max(d.x, d.y), max(d.z, d.w));
    if (farthest >= 1.0) return kNoLimit;
    return length(cloudViewOffset(uv, farthest));
}
