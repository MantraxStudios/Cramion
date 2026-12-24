#version 450
#extension GL_GOOGLE_include_directive : require

// Agua (oceano, lagos y rios), como Crest:
//
//   - Normal: oceano, la del oleaje FFT (derivadas de las 4 cascadas, con
//     mipmaps: lo que no cabe en el pixel pasa a rugosidad); lagos y rios,
//     Gerstner por pixel + el rizado del viento (las cascadas finas del mismo
//     FFT, a su escala), que en el rio corre con la corriente (flow map en dos
//     fases, mas rapida en los rapidos). Todas se achican con el fondo.
//   - Olas de orilla (shoreWave) y ondas de lo que se mueve (rippleAt): se ven
//     por la normal y el brillo, no por la altura.
//   - Grosor del agua (profundidad de la escena detras): el fondo se ve a
//     traves, cada vez mas tenido y oscuro (absorcion de Beer-Lambert por
//     color y luz dispersada), refractado por la normal, con causticas.
//   - Reflejo: trazado en pantalla y, si no, la sonda o el cielo (con las
//     nubes de la pantalla); Fresnel del agua y el brillo del sol (GGX) con
//     sombra.
//   - Luz a traves de las crestas (subsurface) a contraluz.
//   - Espuma: una DENSIDAD (olas que rompen: el jacobiano del FFT y la orilla;
//     alrededor de lo que corta la superficie; rapidos; salpicaduras) y una
//     textura de encaje: con poca densidad quedan los hilos, con mucha es
//     espesa. Asi se deshace en agujeros, nunca es una mancha plana.
//   - Agua de bloques (push.mesh 3, water_voxel.vert): caras de cubo (arriba
//     a 14/16, lados y escalones), normal de la cara, corriente por bloque
//     (flow map en dos fases), cascadas en los lados que caen, y la luz del
//     cielo y de las antorchas del bloque (oscura en las cuevas).
//   - Desde abajo: ventana de Snell (lo de fuera refractado, Fresnel exacto
//     agua -> aire) y reflexion total fuera de ella (lo de debajo, trazado en
//     pantalla), atenuado por el agua hasta la camara.
//   - Con la camara a ras cada pixel mira por su lado (lensAbove): por debajo
//     solo ve la superficie desde abajo y por encima solo desde arriba.

layout(set = 2, binding = 0) uniform CameraBuffer {
    mat4 view;
    mat4 projection;
    mat4 view_projection;
    mat4 inverse_view_projection;
    vec4 position;
} camera;

#include "placed_probe_types.glsl"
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
    vec4 environment;  // y = 1 si hay luz volumetrica
    // Hasta el final (lo que hay en medio no se lee): las sondas colocadas
    // (tambien en el modo compatible: alli, la unica del frame).
    vec4 rain;
    vec4 flood;
    vec4 cloud_shadow;
    vec4 rt_shadows;
    vec4 sky_map;
    vec4 sky_map_depth;
    vec4 probe_trust;
    vec4 sky_tint;
    vec4 fog_range;  // niebla por altura: x = desde (m), y = hasta (m), z = perspectiva aerea
    uvec4 light_tiles;
    uvec4 point_tiles[576];
    uvec4 placed_info;  // sondas de reflexion colocadas (placed_probes.glsl): x = cuantas
    PlacedProbeGpu placed[kMaxPlacedProbes];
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
// Modo compatible (moviles): sin la sonda de la camara ni luz volumetrica
// (texturas por shader dentro del minimo de Vulkan): el entorno y la unica
// sonda colocada del frame (abajo).
#ifndef CRAMION_COMPAT
layout(set = 2, binding = 7) uniform samplerCube reflection_probe_0;
layout(set = 2, binding = 8) uniform samplerCube reflection_probe_1;
// Sondas de reflexion colocadas (ReflectionProbeBox): el mismo array de cubos
// que el binding 31 de la iluminacion.
layout(set = 2, binding = 12) uniform samplerCubeArray placed_probe_cubes;
#define PLACED_PROBE_ARRAY placed_probe_cubes
#include "placed_probes.glsl"
#else
// Modo compatible: la unica sonda colocada del frame (placed[0]), con su cubo
// en el hueco de la sonda de la camara, como el binding 18 de la iluminacion
// (bindCompatPlacedProbe; 11 de 16 texturas con los sets 0 y 1).
layout(set = 2, binding = 7) uniform samplerCube placed_probe_single;
#define PLACED_PROBE_SINGLE placed_probe_single
#include "placed_probes.glsl"
#endif
// Luz volumetrica (volumetric.frag, media resolucion): rgb = luz dispersada,
// a = transmitancia, integradas hasta lo opaco (o 60 m).
#ifndef CRAMION_COMPAT
layout(set = 2, binding = 9) uniform sampler2D volumetric_map;
#endif
// Cramion 3.0: la niebla comun de lo transparente (set 3 del layout de
// WaterPass, render.FogOnTransparents): la luz del cielo como lo opaco y la
// volumetrica en froxels hasta la superficie.
#define TRANSPARENT_FOG_SET 3
#include "transparent_fog_common.glsl"

// Niebla por altura: MISMOS valores que lighting.frag, para que el agua quede
// dentro de la niebla como todo lo demas (no "por encima").
const float kFogDensity = 0.0018;
const float kFogBaseHeight = 0.0;
const float kFogHeightFalloff = 0.08;
const float kVolumetricDistance = 60.0;  // push.params.w de volumetric.frag

// Perspectiva aerea (Luz fisica): la misma que lighting.frag.
#include "aerial_perspective.glsl"

#define WATER_INSIDE
#include "water_common.glsl"

layout(location = 0) in vec3 v_world_position;
layout(location = 1) in vec3 v_normal;
layout(location = 2) in vec2 v_uv;
layout(location = 3) in vec2 v_flow;
layout(location = 4) in vec2 v_grid;
layout(location = 5) in float v_jacobian;
layout(location = 6) in float v_height;
layout(location = 7) flat in vec4 v_hole;
layout(location = 8) in float v_slope;
layout(location = 9) in vec2 v_bed;  // nivel en reposo (y del mundo), hondura suave (m)
layout(location = 10) in vec2 v_river;  // rio: agua blanca (0..1), hacia que orilla empuja la curva (-1..1)

layout(location = 0) out vec4 out_color;

const float kMaxRadiance = 40.0;
const float kSunDiskRadiance = 900.0;
// Lo que se ve desde abajo por la ventana de Snell: tope de su brillo (el
// cielo HDR entero, con la exposicion de bajo el agua, quemaba en blanco).
const float kWindowRadiance = 12.0;
const float kWaterIor = 1.333;

vec3 toLinear(vec3 c) { return pow(c, vec3(2.2)); }

// Filtro de una onda de longitud `wavelength` para un pixel de `footprint` m:
// 1 si se ve bien, 0 si ya es mas fina que dos pixeles (Nyquist).
float waveKeep(float wavelength, float footprint) {
    return 1.0 - smoothstep(0.5, 1.0, 2.5 * footprint / wavelength);
}

// Oleaje Gerstner por pixel (la misma formula que water_common.glsl). Las
// ondas mas finas que el pixel se quitan y su pendiente pasa a
// `lost_variance` (rugosidad). `jacobian` solo cuenta las olas largas.
vec3 gerstnerNormal(WaterBody b, vec2 p, float t, float footprint, float depth, out float jacobian, out float lost_variance) {
    vec3 n = vec3(0.0, 1.0, 0.0);
    jacobian = 1.0;
    lost_variance = 0.0;
    float peak = max(b.waves.y, 0.05);
    float steep = clamp(b.waves.w, 0.0, 1.0);
    for (int i = 0; i < kWaveCount; ++i) {
        float len = peak * kWaveLengths[i];
        float k = 2.0 * kWaterPi / len;
        float amplitude = b.waves.x * kWaveAmplitudes[i];
        float shoal = waterShoal(k, depth);
        float keep = waveKeep(len, footprint);
        float slope = k * amplitude * shoal;
        lost_variance += 0.5 * slope * slope * (1.0 - keep * keep);
        if (keep <= 0.0) continue;
        float angle = b.wind.x + kWaveDirections[i] * b.wind.y;
        vec2 d = vec2(cos(angle), sin(angle));
        float omega = sqrt(9.81 * k) * b.waves.z;
        float q = amplitude > 1e-6 ? steep / (k * amplitude * float(kWaveCount)) : 0.0;
        float theta = k * dot(d, p) - omega * t + kWavePhases[i];
        float c = cos(theta);
        float s = sin(theta);
        n.xz -= d * slope * keep * c;
        n.y -= q * slope * keep * s;
        if (i < 14) jacobian -= q * slope * s;
    }
    return normalize(n);
}

// Oceano FFT por pixel: normal de la superficie desplazada (pendiente /
// (1 + compresion)), jacobiano (crestas que rompen) y la espuma que dura.
// La pendiente de las ondas que el mipmap promedia pasa a `lost_variance`.
vec3 oceanNormal(vec2 p, vec2 gx, vec2 gy, float footprint, float depth, out float jacobian, out float foam, out float lost_variance) {
    vec4 d = vec4(0.0);
    foam = 0.0;
    lost_variance = 0.0;
    vec4 shoal = oceanShoal(depth);
    for (int c = 0; c < 4; ++c) {
        vec3 uv = oceanUv(p, c);
        float texels = kOceanTexels / water.cascade_size[c];
        d += textureGrad(ocean_derivatives, uv, gx / water.cascade_size[c], gy / water.cascade_size[c]) * shoal[c];
        // Texels de esta cascada por pixel: cada mip pierde la octava de
        // arriba (las tres grandes no tienen energia por encima de ~15 ondas
        // por lado; la ultima llega hasta el final).
        float lod = log2(max(footprint * texels, 1e-6));
        if (c < 3) foam += textureLod(ocean_displacement, uv, max(lod - 1.0, 0.0)).w * shoal[c];  // (el rizado no hace espuma)
        lost_variance += water.cascade_slope[c] * smoothstep(c == 3 ? 0.0 : 1.5, 4.5, lod) * shoal[c] * shoal[c];
    }
    vec2 slope = d.xy / max(vec2(1.0) + d.zw, vec2(0.2));
    jacobian = (1.0 + d.z) * (1.0 + d.w);
    foam = clamp(foam, 0.0, 1.0);
    return normalize(vec3(-slope.x, 1.0, -slope.y));
}

// Rizado del viento de lagos, rios y bloques: dos copias de las cascadas finas
// del oleaje FFT (se mueven como olas de verdad: las cortas, mas lentas) a su
// escala y giradas entre si para que no se repitan a la vista. `strength` 1 =
// brisa. `gx`, `gy` = derivadas de `p` en la pantalla.
vec2 breezeSlope(vec2 p, vec2 gx, vec2 gy, float strength, inout float lost_variance) {
    if (water.breeze_gain.x <= 0.0) return vec2(0.0);
    const mat2 kTurn = mat2(0.8, 0.6, -0.6, 0.8);
    float pixel = max(max(length(gx), length(gy)), 1e-5);
    vec2 slope = vec2(0.0);
    for (int i = 0; i < 2; ++i) {
        float layer = i == 0 ? water.breeze.x : water.breeze.z;
        float scale = i == 0 ? water.breeze.y : water.breeze.w;
        float gain = (i == 0 ? water.breeze_gain.x : water.breeze_gain.y) * strength;
        float tile = scale / water.cascade_size[int(layer)];
        vec2 uv = (i == 0 ? p : kTurn * p) * tile;
        vec2 ux = (i == 0 ? gx : kTurn * gx) * tile;
        vec2 uy = (i == 0 ? gy : kTurn * gy) * tile;
        vec2 s = textureGrad(ocean_derivatives, vec3(uv, layer), ux, uy).xy;
        slope += (i == 0 ? s : transpose(kTurn) * s) * gain;
        float lod = log2(max(pixel * tile * kOceanTexels, 1e-6));
        lost_variance += gain * gain * water.cascade_slope[int(layer)] * smoothstep(0.5, 4.5, lod);
    }
    return slope;
}

// Espuma con densidad `density` (0..1) en `p` (m): x = cuanto tapa, y = grosor,
// z = relieve (> 0 mira al sol). La textura reparte sus valores por igual: el
// umbral deja ver justo la fraccion `density`, primero los hilos gruesos y al
// final toda. Alrededor de los hilos quedan burbujas sueltas, casi transparentes.
// A lo lejos, donde el encaje no cabe en el pixel, queda su media: la densidad.
// `to_sun` = hacia el sol en las coordenadas de `p`.
vec3 foamLace(vec2 p, vec2 gx, vec2 gy, vec2 to_sun, float density) {
    if (density < 0.004) return vec3(0.0);
    float pixel = max(length(gx), length(gy));
    const mat2 kTurn = mat2(0.6, 0.8, -0.8, 0.6);
    const float kTile = 1.0 / 4.3;
    const float kTileWide = 1.0 / 11.7;
    vec2 fine = textureGrad(foam_map, p * kTile, gx * kTile, gy * kTile).rg;
    float wide = textureGrad(foam_map, kTurn * p * kTileWide, kTurn * gx * kTileWide, kTurn * gy * kTileWide).r;
    float far = smoothstep(0.03, 0.16, pixel);
    float relief = 0.0;
    if (far < 0.95) {
        // De cerca, burbujas pequenas y bordes rotos: la misma textura, cinco
        // veces mas menuda. Y el relieve: el escalon hacia el sol.
        const mat2 kTurnBack = mat2(0.8, -0.6, 0.6, 0.8);
        const float kTileClose = 1.0 / 0.83;
        float close = 1.0 - smoothstep(0.003, 0.02, pixel);
        vec2 small = textureGrad(foam_map, kTurnBack * p * kTileClose, kTurnBack * gx * kTileClose, kTurnBack * gy * kTileClose).rg;
        float reach = 0.035 + pixel;
        float toward = textureGrad(foam_map, (p + to_sun * reach) * kTile, gx * kTile, gy * kTile).r;
        relief = clamp((fine.r - toward) * 2.2 + (small.g - 0.5) * 0.7 * close, -1.0, 1.0) * (1.0 - far);
        fine.r = clamp(fine.r + (small.r - 0.5) * 0.36 * close, 0.0, 1.0);
        fine.g = mix(fine.g, fine.g * 0.3 + small.g * 0.7, close);
    }
    // La ancha decide donde hay mas (parches), la fina dibuja los hilos.
    float local = clamp(density + (wide - 0.5) * 1.45 * density * (1.0 - density), 0.0, 1.0);
    float inside = fine.r - (1.0 - local);  // > 0: dentro de un hilo
    float blur = min(pixel * 6.0, 0.5);
    float lace = smoothstep(-0.03 - blur * 0.5, 0.17 + blur * 0.5, inside);
    float film = smoothstep(-0.34, 0.05, inside) * (0.05 + 0.27 * fine.g) * smoothstep(0.02, 0.2, local);
    float thick = clamp(inside / max(local * 0.85, 0.16), 0.0, 1.0) * (0.35 + 0.65 * fine.g);
    return vec3(mix(max(lace, film), local, far) * smoothstep(0.0, 0.06, density), mix(thick, local * 0.6, far), relief);
}

// --- Pantalla ---
float linearDepth(float depth) { return (camera.projection[3][2] - depth * camera.projection[3][3]) / (camera.projection[2][2] - depth * camera.projection[2][3]); }

vec3 worldFromDepth(vec2 uv, float depth) {
    vec4 clip = vec4(uv * 2.0 - 1.0, depth, 1.0);
    vec4 world = camera.inverse_view_projection * clip;
    return world.xyz / world.w;
}

bool project(vec3 view_position, out vec2 uv) {
    vec4 clip = camera.projection * vec4(view_position, 1.0);
    if (clip.w <= 0.0) {
        uv = vec2(-1.0);
        return false;
    }
    uv = clip.xy / clip.w * 0.5 + 0.5;
    return true;
}
bool insideScreen(vec2 uv) { return all(greaterThanEqual(uv, vec2(0.0))) && all(lessThanEqual(uv, vec2(1.0))); }

// Lo que se ve en pantalla en una direccion: el cielo (un punto en el infinito),
// asi el reflejo lleva las nubes volumetricas y el color real del cielo, o lo
// lejano que lo tapa (montes, arboles) mas alla de donde llega traceScreen: antes
// ahi quedaba su silueta con el cielo del cubo, que no lleva nubes.
// a = confianza (0 si no esta en pantalla o lo tapa algo cercano).
vec4 screenFar(vec3 from, vec3 direction, float reached, out bool covered) {
    covered = false;
    vec4 clip = camera.view_projection * vec4(direction, 0.0);
    if (clip.w <= 1e-4) return vec4(0.0);
    vec2 uv = clip.xy / clip.w * 0.5 + 0.5;
    if (!insideScreen(uv)) return vec4(0.0);
    float depth = textureLod(g_depth, uv, 0.0).r;
    if (depth < 1.0) {
        // Donde esta el rayo a la distancia de lo que tapa (el paralaje entre la camara y el agua).
        float far_z = linearDepth(depth);
        float start_z = -(camera.view * vec4(from, 1.0)).z;
        float along_z = -(mat3(camera.view) * direction).z;
        float travelled = (far_z - start_z) / max(along_z, 1e-3);
        if (travelled < reached * 0.6) return vec4(0.0);  // cerca: lo que se sabe lo dice traceScreen
        clip = camera.view_projection * vec4(from + direction * travelled, 1.0);
        uv = clip.xy / max(clip.w, 1e-4) * 0.5 + 0.5;
        if (!insideScreen(uv)) return vec4(0.0);
        depth = textureLod(g_depth, uv, 0.0).r;
        if (depth < 1.0 && linearDepth(depth) < far_z * 0.5) return vec4(0.0);  // delante hay otra cosa
        covered = depth < 1.0;
    }
    vec2 edge = min(uv, 1.0 - uv);
    // Se apaga despacio hacia el borde: con un fundido corto, cada ola que cruzaba
    // el borde de la pantalla llevaba dibujado su contorno.
    return vec4(min(textureLod(scene_color, uv, 0.0).rgb, vec3(kMaxRadiance)), smoothstep(0.0, 0.3, min(edge.x, edge.y)));
}

vec4 linearDepth4(vec4 depth) {
    return (camera.projection[3][2] - depth * camera.projection[3][3]) / (camera.projection[2][2] - depth * camera.projection[2][3]);
}

// Reflejo en pantalla (como el vidrio): cuando el rayo cruza una superficie
// (pasa de delante a detras del depth buffer) se afina el punto con una busqueda
// binaria entre el paso anterior y este, y solo es un choque si el rayo acaba
// pegado a ella: si no, paso por detras de algo (un poste) y se sigue.
// Cuatro muestras por vuelta y sin matrices (sobre el rayo todo es lineal): de
// una en una, cada muestra esperaba a la anterior.
struct ScreenHit {
    vec3 color;
    float confidence;  // 0 = nada
    float travelled;   // m hasta el choque (`reach` si no hay)
    bool left;         // se sale de la pantalla (o choca junto a su borde)
};
// `heights` = entre que alturas del mundo puede estar lo que se refleja: por
// encima del agua no se refleja el fondo del mar (que esta en la pantalla,
// detras del agua), ni por debajo lo de fuera. z = lo que baja por metro (un rio).
ScreenHit traceScreen(vec3 origin, vec3 ray, int batches, int refine_steps, float reach, vec3 heights) {
    ScreenHit hit = ScreenHit(vec3(0.0), 0.0, reach, false);
    const float kFirstStep = 0.08;
    vec2 size = vec2(textureSize(g_depth, 0));
    ivec2 last = ivec2(size) - 1;
    float growth = pow(reach / kFirstStep, 1.0 / float(batches * 4));
    // Ruido que cambia cada frame, si hay filtro temporal que lo promedie; sin
    // el, fijo (el contorno de cada reflejo salia a puntos).
    float jitter = 0.5;
    if (lights.environment.w >= 0.0) {
        vec2 noise_pixel = gl_FragCoord.xy + 5.588238 * lights.environment.w;
        jitter = fract(52.9829189 * fract(dot(noise_pixel, vec2(0.06711056, 0.00583715))));
    }
    vec4 from = camera.view_projection * vec4(origin, 1.0);
    vec4 along_clip = camera.view_projection * vec4(ray, 0.0);
    float z_from = -(camera.view * vec4(origin, 1.0)).z;
    float z_along = -(mat3(camera.view) * ray).z;
    float growth2 = growth * growth;
    vec4 distances = kFirstStep * mix(1.0, growth, jitter) * vec4(1.0, growth, growth2, growth2 * growth);
    float last_distance = 0.0;
    float last_difference = -1.0;  // el origen (la superficie del agua) esta delante de la escena
    for (int i = 0; i < batches; ++i) {
        vec4 w = from.w + along_clip.w * distances;
        vec4 half_w = 0.5 / max(w, vec4(1e-4));
        vec4 u = (from.x + along_clip.x * distances) * half_w + 0.5;
        vec4 v = (from.y + along_clip.y * distances) * half_w + 0.5;
        vec4 outside = step(w, vec4(1e-4)) + step(vec4(0.5), abs(u - 0.5)) + step(vec4(0.5), abs(v - 0.5));
        ivec4 x = clamp(ivec4(clamp(u, 0.0, 1.0) * size.x), 0, last.x);
        ivec4 y = clamp(ivec4(clamp(v, 0.0, 1.0) * size.y), 0, last.y);
        vec4 depths = vec4(texelFetch(g_depth, ivec2(x.x, y.x), 0).r, texelFetch(g_depth, ivec2(x.y, y.y), 0).r,
                           texelFetch(g_depth, ivec2(x.z, y.z), 0).r, texelFetch(g_depth, ivec2(x.w, y.w), 0).r);
        vec4 surface = linearDepth4(depths);
        vec4 difference = z_from + z_along * distances - surface;
        vec4 before = vec4(last_difference, difference.xyz);
        vec4 start = vec4(last_distance, distances.xyz);
        // Grosor supuesto de lo que hay en pantalla: crece con su distancia, no
        // con el paso (que lejos mide metros). Se busca el cruce si la muestra
        // anterior estaba delante, o si esta queda a menos de paso y medio por
        // detras (al salir de detras de otra cosa, la anterior se media contra
        // lo que la tapaba).
        vec4 crosses = (1.0 - step(vec4(1.0), depths)) * step(vec4(1e-6), difference) *
                       max(step(before, vec4(0.0)), step(difference, (distances - start) * 1.5 + 0.05 + 0.02 * surface));
        if (dot(crosses, vec4(1.0)) > 0.0) {
            for (int k = 0; k < 4; ++k) {
                if (outside[k] > 0.0) break;
                if (crosses[k] < 0.5) continue;
                float low = start[k];
                float high = distances[k];
                vec2 hit_uv = vec2(u[k], v[k]);
                float hit_z = surface[k];
                float gap = difference[k];
                for (int r = 0; r < refine_steps; ++r) {
                    float middle = 0.5 * (low + high);
                    vec4 clip = from + along_clip * middle;
                    vec2 uv = clip.xy / clip.w * 0.5 + 0.5;
                    float z = linearDepth(texelFetch(g_depth, clamp(ivec2(uv * size), ivec2(0), last), 0).r);
                    float behind = z_from + z_along * middle - z;
                    if (behind > 0.0) {
                        high = middle;
                        hit_uv = uv;
                        hit_z = z;
                        gap = behind;
                    } else {
                        low = middle;
                    }
                }
                float hit_y = origin.y + ray.y * high;
                if (gap < 0.05 + 0.02 * hit_z && hit_y > heights.x - heights.z * high && hit_y < heights.y) {
                    vec2 edge = min(hit_uv, 1.0 - hit_uv);
                    float rim = min(edge.x, edge.y);
                    hit.color = min(textureLod(scene_color, hit_uv, 0.0).rgb, vec3(kMaxRadiance));
                    hit.confidence = smoothstep(0.0, 0.16, rim) * (1.0 - smoothstep(0.6, 1.0, high / reach));
                    hit.travelled = high;
                    hit.left = rim < 0.16;
                    return hit;
                }
            }
        }
        if (dot(outside, vec4(1.0)) > 0.0) {
            hit.left = true;
            hit.travelled = outside.x > 0.0 ? distances.x : outside.y > 0.0 ? distances.y : outside.z > 0.0 ? distances.z : distances.w;
            return hit;
        }
        last_distance = distances.w;
        last_difference = difference.w;
        distances *= growth2 * growth2;
    }
    return hit;
}

// Lo que tapa el cielo alrededor (terreno y orillas, water_maps.comp) a un
// rayo reflejado que se sale de la pantalla a `start` m: 0 = cielo, 1 = tapado.
// Sin esto un lago entre montes reflejaba cielo en los bordes de la imagen.
float horizonBlocked(vec3 from, vec3 ray, float start) {
    float flat_length = length(ray.xz);
    if (flat_length < 0.5) return 0.0;  // casi hacia arriba: cielo
    vec2 along = ray.xz / flat_length;
    float rise = ray.y / flat_length;
    float blocked = 0.0;
    float d = max(start * flat_length, 0.7);
    for (int i = 0; i < 8; ++i) {
        vec2 xz = from.xz + along * d;
        vec2 uv;
        for (int layer = d < 90.0 ? 1 : 2; layer < 3; ++layer) {
            if (!bedInside(layer, xz, 0.004, uv)) continue;
            float top = textureLod(water_bed, vec3(uv, float(layer)), 0.0).r + waterPlane(water.bed_plane[layer], xz);
            blocked = max(blocked, smoothstep(-0.01, 0.02 + 0.03 * d, top - (from.y + rise * d)));
            break;
        }
        d *= 2.1;
    }
    return blocked;
}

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
    if (projected.z <= 1.0 && projected.z >= 0.0 && insideScreen(uv)) {
        lit = texture(shadow_map, vec4(uv, float(cascade), projected.z - 0.0015));
    }
    return mix(1.0, withFarSunShadow(lit, view_depth, world_position), shadows.params.y);
}

float distributionGgx(float n_dot_h, float alpha) {
    float alpha2 = alpha * alpha;
    float d = n_dot_h * n_dot_h * (alpha2 - 1.0) + 1.0;
    return alpha2 / (kWaterPi * d * d);
}

// Visibilidad de Smith-GGX con correlacion de altura (/ 4 NdotL NdotV), la
// misma que lighting.frag.
float visibilitySmith(float n_dot_v, float n_dot_l, float alpha) {
    float alpha2 = alpha * alpha;
    float ggx_v = n_dot_l * sqrt(n_dot_v * n_dot_v * (1.0 - alpha2) + alpha2);
    float ggx_l = n_dot_v * sqrt(n_dot_l * n_dot_l * (1.0 - alpha2) + alpha2);
    return 0.5 / max(ggx_v + ggx_l, 1e-5);
}

// Fresnel de un dielectrico sin polarizar (exacto): cosenos del rayo que
// llega (indice n1) y del que sale (n2).
float fresnelDielectric(float cos_i, float cos_t, float n1, float n2) {
    float rs = (n1 * cos_i - n2 * cos_t) / max(n1 * cos_i + n2 * cos_t, 1e-5);
    float rp = (n1 * cos_t - n2 * cos_i) / max(n1 * cos_t + n2 * cos_i, 1e-5);
    return clamp(0.5 * (rs * rs + rp * rp), 0.0, 1.0);
}

// Lo que se ve desde abajo al otro lado de la superficie en la direccion
// `direction` (ya refractada): lo de la pantalla si es aire (por encima del
// agua), si no el cielo del cubo.
vec3 airRadiance(vec3 from, vec3 direction, float surface_y) {
    vec3 sky = textureLod(environment_map, normalize(vec3(direction.x, max(direction.y, 0.02), direction.z)), 1.0).rgb;
    vec2 uv;
    vec3 target = (camera.view * vec4(from + direction * 30.0, 1.0)).xyz;
    if (project(target, uv) && insideScreen(uv)) {
        float depth = textureLod(g_depth, uv, 0.0).r;
        vec3 seen = worldFromDepth(uv, depth);
        if (depth >= 1.0 || seen.y > surface_y + 0.05) {
            vec2 edge = min(uv, 1.0 - uv);
            float confidence = smoothstep(0.0, 0.08, min(edge.x, edge.y));
            sky = mix(sky, textureLod(scene_color, uv, 0.0).rgb, confidence);
        }
    }
    return min(sky, vec3(kWindowRadiance));
}

void main() {
    WaterBody b = water.bodies[push.body];
    float t = water.time_count.x;
    bool river = push.mesh == 2u;
    bool fft_ocean = push.mesh == 1u && oceanAvailable();
    // Agua de bloques: la cara (arriba, lados, abajo) y su luz de bloques.
    bool voxel = push.mesh == 3u;
    vec3 face_normal = voxel ? normalize(v_normal) : vec3(0.0, 1.0, 0.0);
    bool voxel_top = !voxel || face_normal.y > 0.5;
    float voxel_sky = voxel ? v_uv.x : 1.0;
    float voxel_torch = voxel ? v_uv.y : 0.0;
    float rest = v_bed.x;
    float depth_smooth = v_bed.y;

    vec3 to_camera = camera.position.xyz - v_world_position;
    float surface_distance = length(to_camera);
    vec3 view_direction = to_camera / max(surface_distance, 1e-4);

    // --- Todo lo que usa derivadas de pantalla, antes de cualquier discard ---
    vec2 grid_x = dFdx(v_grid);
    vec2 grid_y = dFdy(v_grid);
    float footprint = max(max(length(grid_x), length(grid_y)), 1e-4);  // metros por pixel
    // La normal del triangulo (hacia arriba).
    vec3 geometric = cross(dFdx(v_world_position), dFdy(v_world_position));
    // Lo que tapa la escena, fuera cuanto antes: el pase escribe profundidad y
    // con un discard la tarjeta la prueba al final, asi que el mar de debajo de
    // la tierra se calculaba entero (2-3 ms en un lago).
    vec2 size = vec2(textureSize(g_depth, 0));
    vec2 screen_uv = gl_FragCoord.xy / size;
    float scene_depth = texelFetch(g_depth, ivec2(gl_FragCoord.xy), 0).r;
    if (gl_FragCoord.z > scene_depth) discard;
    // Lo que ya cubre el nivel interior de la malla (sin dibujar dos veces el
    // mismo sitio con transparencia).
    if (v_hole.z > 0.0) {
        vec2 local = v_grid + b.origin.xz - v_hole.xy;
        if (max(abs(local.x), abs(local.y)) < v_hole.z) discard;
    }
    geometric = dot(geometric, geometric) > 1e-20 ? normalize(geometric) : vec3(0.0, 1.0, 0.0);
    if (geometric.y < 0.0) geometric = -geometric;
    if (voxel) geometric = face_normal;  // las caras de los lados y de abajo miran hacia fuera

    float jacobian = 1.0;
    float lost_variance = 0.0;
    float fft_foam = 0.0;
    vec3 wave_normal;
    if (fft_ocean) {
        wave_normal = oceanNormal(v_grid, grid_x, grid_y, footprint, depth_smooth, jacobian, fft_foam, lost_variance);
    } else if (voxel && !voxel_top) {
        wave_normal = vec3(0.0, 1.0, 0.0);  // los lados: la normal de la cara (abajo)
    } else {
        wave_normal = gerstnerNormal(b, v_grid, t, footprint, depth_smooth, jacobian, lost_variance);
    }

    // --- De que lado mira este pixel ---
    // La camara en este agua o a ras: lo dice el punto donde el rayo sale del
    // cristal del objetivo (water_common.glsl), no la cara del triangulo. Por
    // debajo solo vale la superficie vista desde abajo y por encima la vista
    // desde arriba: la que no toca se quita, y ningun pixel queda sin agua ni
    // con las dos (antes, a medias, se veia el vacio entre las dos).
    bool camera_in_this = int(water.time_count.z + 0.5) == int(push.body) && water.time_count.z > -0.5;
    bool below = false;
    if (camera_in_this) {
        below = lensAbove(b, screen_uv, linearDepth(scene_depth), t) < 0.0;
        if (below != (dot(geometric, to_camera) < 0.0)) discard;
    }
    // Lo solido cerca: hondura de verdad, distancia a lo que corta la
    // superficie y el hueco de las barcas (dentro no hay agua).
    bool lowest = water.ocean.w > 1.5;  // movil en Baja: sin detalle fino, ondas, causticas ni cielo de pantalla
    vec3 bed = lowest || voxel ? vec3(kDeepWater, kDeepWater, 1000.0) : waterBedFine(v_world_position.xz, rest);
    if (bed.z < 7.35 && insideBoat(v_world_position.xz, rest, v_world_position.y - rest)) discard;

    // --- Rio: coordenadas del rio y corriente ---
    // x = metros a traves, y = metros a lo largo: sigue las curvas.
    float river_width = river ? max(length(v_flow), 0.01) : 1.0;
    vec2 river_dir = river ? v_flow / river_width : vec2(1.0, 0.0);
    vec2 river_side = vec2(-river_dir.y, river_dir.x);
    vec2 river_uv = vec2((v_uv.x - 0.5) * river_width, v_uv.y);
    // Mas rapido en el centro y donde baja (rapidos).
    float across = abs(v_uv.x - 0.5) * 2.0;
    float rapids = river ? smoothstep(0.015, 0.12, v_slope) : 0.0;
    float river_speed = b.wind.z * (1.0 - 0.45 * across * across) * (1.0 + clamp(v_slope * 12.0, 0.0, 3.0));
    // Flow map en dos fases: dos copias del rizado arrastradas por la
    // corriente que se reinician por turnos (la que se reinicia no se ve):
    // la velocidad puede cambiar de un sitio a otro sin estirar el agua.
    const float kFlowCycle = 1.6;
    float cycle = t / kFlowCycle;
    float phase0 = fract(cycle);
    float phase1 = fract(cycle + 0.5);
    float flow_weight = abs(2.0 * phase0 - 1.0);  // peso de la fase 1
    vec2 jump0 = vec2(0.37, 0.61) * floor(cycle);
    vec2 jump1 = vec2(0.53, 0.29) * floor(cycle + 0.5);
    vec2 river_uv0 = river_uv - vec2(0.0, river_speed) * phase0 * kFlowCycle + jump0;
    vec2 river_uv1 = river_uv - vec2(0.0, river_speed) * phase1 * kFlowCycle + jump1;

    // --- Normal (por pixel, filtrada por su tamano en el suelo) ---
    float detail_strength = b.wind.w * (river ? 1.0 + rapids * 1.5 : 1.0);
    vec2 slope = vec2(0.0);
    if (lowest) {
        lost_variance += 0.004 * b.wind.w * b.wind.w;
    } else if (river) {
        // El rizado corre a lo largo (+y del rio).
        float lost0 = 0.0;
        float lost1 = 0.0;
        vec2 rx = vec2(dot(grid_x, river_side), dot(grid_x, river_dir));
        vec2 ry = vec2(dot(grid_y, river_side), dot(grid_y, river_dir));
        vec2 s0 = breezeSlope(river_uv0, rx, ry, detail_strength, lost0);
        vec2 s1 = breezeSlope(river_uv1, rx, ry, detail_strength, lost1);
        slope = mix(s0, s1, flow_weight);
        lost_variance += mix(lost0, lost1, flow_weight);
        slope = river_side * slope.x + river_dir * slope.y;
    } else if (voxel) {
        // Corriente del bloque (arriba) o la cascada (lados con agua encima: el
        // rizado baja); flow map en dos fases como el rio. Quieta, el de siempre.
        vec2 velocity = voxel_top ? v_flow * 1.6 : (v_slope > 0.5 ? vec2(0.0, -3.5) : vec2(0.0));
        if (dot(velocity, velocity) > 1e-4) {
            float lost0 = 0.0;
            float lost1 = 0.0;
            vec2 s0 = breezeSlope(v_grid - velocity * phase0 * kFlowCycle + jump0, grid_x, grid_y, detail_strength * 1.3, lost0);
            vec2 s1 = breezeSlope(v_grid - velocity * phase1 * kFlowCycle + jump1, grid_x, grid_y, detail_strength * 1.3, lost1);
            slope = mix(s0, s1, flow_weight);
            lost_variance += mix(lost0, lost1, flow_weight);
        } else {
            slope = breezeSlope(v_grid, grid_x, grid_y, detail_strength, lost_variance);
        }
    } else if (!fft_ocean) {
        // (El oceano ya lleva su rizado: la cascada fina.)
        slope = breezeSlope(v_grid, grid_x, grid_y, detail_strength * waterShoal(6.0, max(depth_smooth, 0.02)), lost_variance);
    }
    // Olas de orilla.
    ShoreWave shore_wave = ShoreWave(0.0, 0.0, 0.0, 0.0, 0.0);
    vec2 shore_params = vec2(0.0);
    if (push.mesh < 2u) {
        shore_params = shoreParams(b, push.mesh == 1u);
        if (depth_smooth < shore_params.y * 7.0) {
            vec2 gradient = depthGradient(v_grid + b.origin.xz, rest, depth_smooth);
            shore_wave = shoreWave(v_grid, depth_smooth, gradient, t, shore_params.x, shore_params.y,
                                   vec2(cos(b.wind.x), sin(b.wind.x)));
            slope += clamp(gradient * shore_wave.slope, vec2(-0.7), vec2(0.7));
        }
    }
    // Ondas de lo que se mueve por el agua.
    vec4 ripple = lowest ? vec4(0.0) : rippleAt(v_world_position.xz, rest, footprint);
    slope += ripple.yz;
    vec3 normal_up = normalize(vec3(wave_normal.x - slope.x, wave_normal.y, wave_normal.z - slope.y));
    if (voxel && !voxel_top) {
        // Lados y abajo: la cara, inclinada por el rizado en su plano.
        vec3 side_tangent = abs(face_normal.y) > 0.5 ? vec3(1.0, 0.0, 0.0) : vec3(abs(face_normal.x) > 0.5 ? 0.0 : 1.0, 0.0,
                                                                                    abs(face_normal.x) > 0.5 ? 1.0 : 0.0);
        vec3 side_up = abs(face_normal.y) > 0.5 ? vec3(0.0, 0.0, 1.0) : vec3(0.0, 1.0, 0.0);
        normal_up = normalize(face_normal - side_tangent * slope.x - side_up * slope.y);
    }

    // --- Luz ---
    vec3 sun_direction = normalize(-lights.sun_direction_intensity.xyz);
    vec3 sun_radiance = toLinear(lights.sun_color_ambient.rgb) * lights.sun_direction_intensity.w;
    float shadow = sunShadow(v_world_position);
    vec3 sky_light = textureLod(environment_map, vec3(0.0, 1.0, 0.0), 6.0).rgb;
    vec3 ambient = sky_light + toLinear(lights.ambient_color.rgb) * lights.sun_color_ambient.a;
    float sun_height = clamp(sun_direction.y, 0.0, 1.0);
    // Agua de bloques: la luz del cielo que llega al bloque (en una cueva casi
    // nada) y la de las antorchas de alrededor.
    float voxel_sky_light = voxel_sky * voxel_sky;
    if (voxel) {
        sun_radiance *= voxel_sky_light;
        ambient = ambient * max(voxel_sky_light, 0.02) + vec3(1.0, 0.72, 0.42) * (voxel_torch * voxel_torch * 0.8);
    }
    vec3 extinction = waterExtinction(b);

    float roughness = clamp(sqrt(b.look.x * b.look.x + lost_variance * 0.5), 0.01, 0.6);

    // =====================================================================
    // Desde abajo: ventana de Snell
    // =====================================================================
    if (below) {
        vec3 n = -normal_up;  // hacia la camara (abajo)
        float facing = dot(n, view_direction);
        if (facing < 0.05) n = normalize(n + view_direction * (0.05 - facing));
        vec3 incident = -view_direction;  // de la camara hacia la superficie
        float cos_i = clamp(dot(n, view_direction), 0.0, 1.0);
        // Del agua al aire: pasado el angulo critico (~48.6 grados) no sale
        // nada (reflexion total); dentro, el cielo y la orilla comprimidos en
        // un circulo de 97 grados.
        vec3 transmitted = refract(incident, n, kWaterIor);
        float fresnel = 1.0;
        vec3 air = vec3(0.0);
        if (dot(transmitted, transmitted) > 1e-6) {
            transmitted = normalize(transmitted);
            float cos_t = clamp(-dot(transmitted, n), 0.0, 1.0);
            fresnel = fresnelDielectric(cos_i, cos_t, kWaterIor, 1.0);
            air = airRadiance(v_world_position, transmitted, v_world_position.y) * (voxel ? max(voxel_sky_light, 0.03) : 1.0);
            // El sol visto a traves de la superficie (un disco que tiembla).
            float to_sun = max(dot(transmitted, sun_direction), 0.0);
            air += sun_radiance * shadow * pow(to_sun, 900.0) * 6.0;
            air = min(air, vec3(kWindowRadiance));
        }
        // Reflexion total: lo de debajo del agua, como un espejo que tiembla
        // (trazado en pantalla), y donde no se ve, el propio agua.
        // (en esa direccion: casi en horizontal, el mismo tono que se ve al fondo. Con uno
        // fijo mas oscuro, la cara de abajo de la ola de delante era una cuna de borde recto.)
        vec3 down = reflect(incident, n);
        vec3 mirror = waterInScatter(b, sun_radiance, sun_height, ambient, max(-water.lens.z, 0.0)) * mix(0.55, 1.25, down.y * 0.5 + 0.5);
        // Lo que el agua deja ver de la superficie: donde ya la tapa no se busca que refleja.
        vec3 seen_through = exp(-extinction * surface_distance);
        float matters = max(seen_through.r, max(seen_through.g, seen_through.b)) * fresnel;
        if (matters > 0.05 && fresnel > 0.15 && water.ocean.w < 1.5) {
            if ((mat3(camera.view) * down).z < 0.35) {
                // Hasta donde deja ver el agua: mas alla no hay nada que buscar.
                float reach = clamp(b.shallow.w * 1.5, 5.0, 25.0);
                ScreenHit seen = traceScreen(v_world_position + n * 0.03, down, water.ocean.w > 0.5 ? 3 : 4, 6, reach,
                                             vec3(-1e6, rest + 0.15, 0.0));
                seen.confidence *= smoothstep(0.05, 0.14, matters);
                // Lo reflejado tambien cruza el agua hasta la superficie.
                vec3 through = exp(-extinction * seen.travelled);
                mirror = mix(mirror, seen.color * through + mirror * (vec3(1.0) - through), seen.confidence);
            }
        }
        vec3 surface = air * (1.0 - fresnel) + mirror * fresnel;
        // Espuma vista desde abajo: tapa la luz (mas oscura).
        float shade = clamp(fft_foam * 0.6 * b.deep.w + shore_wave.foam * 0.7 + ripple.a * 0.5, 0.0, 0.85);
        surface = mix(surface, mirror * 1.3 + ambient * 0.08, shade);
        // El agua entre la camara y la superficie: la misma cuenta que lo de debajo,
        // con la luz que llega a la camara (y no la del bloque de agua).
        vec3 color = waterInside(b, surface, incident, surface_distance, sun_direction,
                                 toLinear(lights.sun_color_ambient.rgb) * lights.sun_direction_intensity.w,
                                 sky_light + toLinear(lights.ambient_color.rgb) * lights.sun_color_ambient.a, t,
                                 water.ocean.w > 0.5 ? 3 : 4);
        if (any(isnan(color))) color = vec3(0.0);
        out_color = vec4(min(color, vec3(kMaxRadiance)), 1.0);
        return;
    }

    // =====================================================================
    // Desde arriba
    // =====================================================================
    vec3 normal = normal_up;
    float facing = dot(normal, view_direction);
    if (facing < 0.05) normal = normalize(normal + view_direction * (0.05 - facing));
    float n_dot_v = max(dot(normal, view_direction), 1e-3);

    // --- Lo que hay detras (profundidad de la escena) ---
    bool sky_behind = scene_depth >= 1.0;
    vec3 floor_position = worldFromDepth(screen_uv, scene_depth);
    // Hondura del agua aqui, perpendicular a su superficie: el tramo del rayo
    // dentro del agua (hasta el fondo que se ve detras) por el coseno con la
    // normal de la superficie (la del triangulo, sin el rizado). En agua plana
    // vista desde arriba es la diferencia de alturas de siempre. Con la
    // diferencia de alturas, un rio en cuesta mirado hacia arriba se cortaba:
    // el fondo que se ve detras de cada punto esta MAS ALTO que el (la cuesta
    // sigue subiendo), la hondura salia 0 y el agua se volvia orilla (una
    // franja de espuma) y despues transparente, como si desapareciera.
    float path_inside = max(length(floor_position - camera.position.xyz) - surface_distance, 0.0);
    float vertical_depth = sky_behind ? 1000.0 : path_inside * clamp(dot(view_direction, geometric), 0.0, 1.0);
    // Refraccion (Snell): lo que se aparta el rayo por las olas respecto al del
    // agua quieta, en metros dentro del agua y de ahi a la pantalla.
    vec2 refract_uv = screen_uv;
    if (!sky_behind || voxel) {
        vec3 up = voxel ? face_normal : vec3(0.0, 1.0, 0.0);
        vec3 bent_normal = normalize(mix(up, normal, clamp(b.look.y * 1.8, 0.0, 1.0)));
        vec3 calm = refract(-view_direction, up, 1.0 / kWaterIor);
        vec3 bent = refract(-view_direction, bent_normal, 1.0 / kWaterIor);
        float reach = min(path_inside, 3.0);
        vec2 calm_uv;
        vec2 bent_uv;
        vec3 view_calm = (camera.view * vec4(v_world_position + calm * reach, 1.0)).xyz;
        vec3 view_bent = (camera.view * vec4(v_world_position + bent * reach, 1.0)).xyz;
        if (project(view_calm, calm_uv) && project(view_bent, bent_uv)) {
            refract_uv = clamp(screen_uv + clamp(bent_uv - calm_uv, vec2(-0.07), vec2(0.07)), vec2(0.001), vec2(0.999));
        }
    }
    float refract_depth = textureLod(g_depth, refract_uv, 0.0).r;
    vec3 refract_floor = worldFromDepth(refract_uv, refract_depth);
    // Si el punto desviado esta delante del agua (o asoma por encima), se usa el directo.
    if (refract_depth < 1.0 && (dot(refract_floor - camera.position.xyz, -view_direction) < surface_distance ||
                                (!river && !voxel && refract_floor.y > v_world_position.y + 0.02))) {
        refract_uv = screen_uv;
        refract_depth = scene_depth;
        refract_floor = floor_position;
    }
    vec3 refracted = min(textureLod(scene_color, refract_uv, 0.0).rgb, vec3(kMaxRadiance));
    float thickness = refract_depth >= 1.0 ? 1000.0 : max(length(refract_floor - camera.position.xyz) - surface_distance, 0.0);

    // --- Espuma: cuanta hay (densidad) ---
    // Hondura de la columna ahora mismo (con la ola): el borde del agua en la arena.
    float column = clamp(bed.x + (v_world_position.y - rest), 0.0, 100.0);
    float foam_amount = b.deep.w;
    float density = 0.0;
    float energy;  // cuanto se mueve el agua aqui (0 = un estanque: sin espuma en sus orillas)
    vec2 foam_position = v_grid;
    if (fft_ocean) {
        energy = clamp(water.ocean.y * 0.9, 0.0, 1.0);
        // Borreguitos: la espuma que deja cada ola al romper (jacobiano) y que
        // se va deshaciendo (water_fft.comp), mas la que se forma ahora mismo.
        float fresh = (1.0 - smoothstep(0.05, 0.5, jacobian)) * 0.55 * clamp(foam_amount, 0.0, 1.0);
        density = clamp(fft_foam * 0.95 + fresh, 0.0, 0.97);
        // Estirada con el viento.
        vec2 wind = vec2(cos(b.wind.x), sin(b.wind.x));
        foam_position = vec2(dot(v_grid, wind) * 0.72, dot(v_grid, vec2(-wind.y, wind.x)) * 1.12);
        grid_x = vec2(dot(grid_x, wind) * 0.72, dot(grid_x, vec2(-wind.y, wind.x)) * 1.12);
        grid_y = vec2(dot(grid_y, wind) * 0.72, dot(grid_y, vec2(-wind.y, wind.x)) * 1.12);
    } else if (river) {
        energy = clamp(river_speed * 0.45, 0.0, 1.0);
        // Nace en escalones y estrechamientos y se va deshaciendo corriente
        // abajo (riverFoam), y se junta en la orilla de fuera de las curvas; el
        // resto baja liso, con alguna veta larga.
        float middle = 1.0 - across * across;
        float bank = max(exp(-column / 0.3), smoothstep(0.8, 1.0, across));
        float outer = clamp(v_river.y * (v_uv.x - 0.5) * 2.0, 0.0, 1.0);
        vec2 drift = vec2(river_uv.x * 0.16, (river_uv.y - b.wind.z * 0.8 * t) * 0.012);
        float streak = smoothstep(0.62, 0.84, textureLod(foam_map, drift, 0.0).a);
        density = (v_river.x * (0.34 + 0.30 * middle) + outer * bank * 0.55 * energy + streak * 0.12 * energy) * min(foam_amount, 1.5);
    } else {
        energy = smoothstep(0.12, 0.9, b.waves.x);
        float crest_lake = clamp(v_height / max(b.waves.x, 0.05), 0.0, 1.0);
        density = (1.0 - smoothstep(0.1, 0.55, jacobian)) * smoothstep(0.3, 0.8, crest_lake) * 0.6 * smoothstep(0.3, 1.0, b.waves.x) *
                  foam_amount;
    }
    // Orilla: lo que dejan las olas al romper y el borde que lame la arena.
    float shore_width = clamp(b.look.w * 2.0, 0.0, 1.0);  // Espuma de orilla: 0 = nada, desde medio metro toda
    float shore_foam = shore_wave.foam * clamp(foam_amount, 0.0, 1.5) * smoothstep(0.02, 0.25, shore_params.y) * shore_width;
    // El borde: una linea gruesa mientras la ola sube por la arena, un hilo cuando se retira.
    float lip = river ? 0.0 : exp(-column / mix(0.018, 0.055, shore_wave.front)) * smoothstep(0.03, 0.3, shore_params.y) *
                                  mix(0.35, 0.92, shore_wave.front) * shore_width *
                                  smoothstep(-0.2, -0.05, bed.x + v_world_position.y - rest);  // (no sobre algo solido)
    // Alrededor de lo que corta la superficie: rocas, postes, cascos, muros. Una
    // orla de medio metro como mucho, segun se mueva el agua (con el ancho de la
    // espuma de orilla entero, cada poste del mar llevaba una corona de 3 m).
    float reach_out = max(min(b.look.w * mix(0.12, 0.3, energy), mix(0.05, 0.24, energy)), 0.01);
    float wash = 0.65 + 0.35 * sin(t * 1.7 + (v_grid.x + v_grid.y) * 0.6) ;
    float contact = exp(-bed.y / reach_out) * energy * b.under.w * wash * 0.95;
    if (river && energy > 0.02 && bed.y < kDeepWater) {
        // La estela de las piedras, corriente abajo.
        for (int i = 1; i <= 3; ++i) {
            float along = 0.55 * float(i * i);
            float up_stream = waterBedFine(v_world_position.xz - river_dir * along, rest).y;
            contact = max(contact, exp(-up_stream / (0.12 + 0.05 * float(i))) * energy * b.under.w * exp(-along * 0.55) * 0.8);
        }
    }
    float splash = clamp(ripple.a, 0.0, 0.95) * smoothstep(0.0, 0.4, foam_amount);
    // Agua de bloques: la cascada (lados que caen) y la corriente rapida, algo blancas.
    if (voxel) splash += (!voxel_top && v_slope > 0.5) ? 0.55 : 0.18 * length(v_flow);
    density = 1.0 - (1.0 - clamp(density, 0.0, 1.0)) * (1.0 - clamp(shore_foam, 0.0, 0.97)) * (1.0 - clamp(contact, 0.0, 0.95)) *
                        (1.0 - clamp(splash, 0.0, 0.95)) * (1.0 - clamp(lip * foam_amount, 0.0, 0.9));

    // --- Absorcion y dispersion en el volumen de agua (Beer-Lambert) ---
    vec3 transmittance = exp(-extinction * thickness);
    vec3 in_scatter = b.deep.rgb * (sun_radiance * sun_height * shadow * 0.35 + ambient);
    // Agua con burbujas (donde rompe o salpica): dispersa mucho mas, turquesa.
    float aerated = clamp(density * 1.15, 0.0, 1.0) * (1.0 - exp(-thickness * 1.5));
    in_scatter = mix(in_scatter, (b.shallow.rgb * 0.7 + vec3(0.05)) * (sun_radiance * sun_height * shadow * 0.35 + ambient) * 0.8,
                     aerated * 0.55);
    transmittance *= exp(-vec3(aerated * 1.1));
    // Causticas en el fondo poco profundo (la luz que las olas concentran).
    if (!lowest && refract_depth < 1.0 && b.look.z > 0.0 && thickness < 14.0) {
        // Perpendicular a la superficie, como vertical_depth (en cuesta, el
        // fondo de detras queda mas alto que el punto).
        float floor_depth = thickness * clamp(dot(view_direction, geometric), 0.0, 1.0);
        vec2 entry = refract_floor.xz + sun_direction.xz / max(sun_direction.y, 0.2) * floor_depth;
        // En el rio las dos fases de la corriente mezcladas, como el resto de
        // lo que arrastra: con una sola el dibujo saltaba en cada ciclo.
        float pattern = river ? mix(caustic(river_uv0, t * 1.3), caustic(river_uv1, t * 1.3), flow_weight)
                              : caustic(entry - b.origin.xz, t * 1.3);
        float c = pattern * b.look.z * shadow * sun_height *
                  smoothstep(0.0, 0.4, floor_depth) * exp(-floor_depth * 0.35);
        refracted *= 1.0 + c;
    }
    vec3 water_color = refracted * transmittance + in_scatter * (vec3(1.0) - transmittance);

    // Dispersion subsuperficial (modelo de Atlas, GDC 2019; el de Crest): la
    // luz del sol atraviesa las crestas y sale tenida del color del agua
    // (el verde turquesa a contraluz).
    float wave_scale = fft_ocean ? max(water.ocean.y * 0.5, 0.05) : max(b.waves.x, 0.05);
    float crest = clamp(max(v_height / wave_scale, shore_wave.crest), 0.0, 1.0) * (fft_ocean || !river ? 1.0 : 0.4);
    float toward_sun = pow(max(dot(-view_direction, sun_direction) * 0.5 + 0.5, 0.0), 6.0);
    float backlit = pow(max(dot(-view_direction, sun_direction), 0.0), 4.0) *
                    pow(clamp(0.5 - 0.5 * dot(sun_direction, normal), 0.0, 1.0), 3.0);
    float facing_camera = pow(max(dot(view_direction, normal), 0.0), 2.0);
    // La luz entra por la cara iluminada y sale por la fina: mas en las
    // crestas y en las olas empinadas (con el horizonte detras).
    float thin = fft_ocean ? clamp(1.0 - normal.y, 0.0, 0.4) * 2.5 : 0.0;
    float sss = (crest + thin * 0.5) * backlit * 2.2 + (0.5 + crest) * facing_camera * 0.03 + toward_sun * crest * 0.06;
    float deep_enough = clamp(thickness * 0.8, 0.0, 1.0);  // en una lamina de agua no hay cresta que brille
    water_color += b.shallow.rgb * sun_radiance * shadow * sun_height * sss * b.extra.y * deep_enough;
    // Las crestas, mas finas, dejan pasar mas luz del cielo: mas claras y verdes.
    water_color += b.shallow.rgb * ambient * crest * crest * b.extra.y * 0.25 * deep_enough;

    // --- Reflejo ---
    // Fresnel del aire al agua (exacto: a ras se refleja todo).
    float sin_t = sqrt(max(1.0 - n_dot_v * n_dot_v, 0.0)) / kWaterIor;
    float cos_t = sqrt(max(1.0 - sin_t * sin_t, 0.0));
    float fresnel = fresnelDielectric(n_dot_v, cos_t, 1.0, kWaterIor);
    vec3 reflected = reflect(-view_direction, normal);
    reflected.y = max(reflected.y, 0.02);
    reflected = normalize(reflected);
    float toward_camera = smoothstep(0.2, 0.6, (mat3(camera.view) * reflected).z);
    // water.ocean.w = 2: movil en Baja, sin reflejos por pantalla (solo cielo y entorno).
    // Mirando casi hacia abajo se refleja un 2 %: ahi basta el cielo.
    ScreenHit screen = ScreenHit(vec3(0.0), 0.0, 0.7, true);
    if (toward_camera < 1.0 && fresnel > 0.03 && water.ocean.w < 1.5) {
        screen = traceScreen(v_world_position + normal * 0.05, reflected, water.ocean.w > 0.5 ? 3 : 5, water.ocean.w > 0.5 ? 3 : 6,
                             120.0, vec3(min(rest, v_world_position.y) - 0.06, 1e6, river ? 0.25 : 0.0));
        screen.confidence *= (1.0 - toward_camera) * smoothstep(0.03, 0.045, fresnel);
    }
    float lod = roughness * 6.0;
    // El cubo filtrado mezcla el suelo de debajo del horizonte (marron) en
    // los reflejos rugosos: la direccion se sube con la rugosidad.
    vec3 env_direction = normalize(vec3(reflected.x, max(reflected.y, 0.02 + roughness * 0.4), reflected.z));
    vec3 fallback = textureLod(environment_map, env_direction, lod).rgb;
#ifndef CRAMION_COMPAT
    float probe_weight = lights.probes[0].w + lights.probes[1].w;
    if (probe_weight > 0.001) {
        vec3 probe = vec3(0.0);
        if (lights.probes[0].w > 0.001) probe += textureLod(reflection_probe_0, reflected, lod).rgb * lights.probes[0].w;
        if (lights.probes[1].w > 0.001) probe += textureLod(reflection_probe_1, reflected, lod).rgb * lights.probes[1].w;
        fallback = mix(fallback, probe / probe_weight, 0.7);
    }
#endif
    // Las sondas colocadas (caja con su fundido): un estanque o una piscina
    // dentro de su caja refleja las paredes de alrededor (en el modo
    // compatible, con la unica sonda del frame).
    vec4 placed = placedProbeReflection(v_world_position, reflected, lod);
    fallback = fallback * (1.0 - placed.a) + placed.rgb;
    // El cielo de verdad (con nubes) si esa parte se ve en pantalla.
    bool far_object = false;
    vec4 sky = lowest ? vec4(0.0) : screenFar(v_world_position, reflected, 120.0, far_object);
    fallback = mix(fallback, sky.rgb, sky.a * (1.0 - smoothstep(0.1, 0.4, roughness)));
    // Bajo tierra el cielo no se refleja (solo lo que se ve en pantalla).
    if (voxel) {
        fallback *= max(voxel_sky_light, 0.03);
    } else if (!lowest && screen.left && fresnel > 0.035 && placed.a < 0.99) {
        // Fuera de la pantalla no se sabe de que color es lo que tapa el cielo: tierra en penumbra.
        float blocked = horizonBlocked(v_world_position, reflected, screen.travelled) * (1.0 - placed.a) * (far_object ? 1.0 - sky.a : 1.0);
        vec3 ground = (ambient * 0.5 + sun_radiance * sun_height * 0.18) * vec3(0.20, 0.19, 0.155);
        fallback = mix(fallback, ground, blocked * 0.92);
    }
    float roof = 0.0;
    if (!voxel && !lowest) {
        // Con un casco (o algo macizo) justo encima no se refleja el cielo, sino su cara
        // de abajo, en sombra: en pantalla no se ve y salia una franja azul claro.
        float height = v_world_position.y - rest;
        roof = max(1.0 - smoothstep(0.4, 1.4, bed.z - height), 1.0 - smoothstep(-0.45, -0.2, bed.x + height));
        fallback = mix(fallback, (ambient * 0.5 + sun_radiance * sun_height * 0.18) * vec3(0.06, 0.07, 0.075), roof * 0.9);
    }
    vec3 reflection = mix(min(fallback, vec3(kMaxRadiance)), screen.color, screen.confidence);

    // Brillo del sol (GGX) con su sombra.
    vec3 specular = vec3(0.0);
    float n_dot_l = dot(normal, sun_direction);
    if (n_dot_l > 0.0) {
        vec3 halfway = normalize(sun_direction + view_direction);
        // El sol mide 0.53 grados: la distribucion se ensancha a su tamano y
        // se normaliza (un disco de brillo, no un punto que parpadea).
        float alpha = max(roughness * roughness, 0.002);
        const float kSunSize = 0.00465;
        float alpha_sun = min(alpha + kSunSize * 0.5, 1.0);
        float d = distributionGgx(max(dot(normal, halfway), 0.0), alpha_sun) * (alpha / alpha_sun) * (alpha / alpha_sun);
        float v_dot_h = max(dot(view_direction, halfway), 0.0);
        float sun_fresnel = 0.02 + 0.98 * pow(1.0 - v_dot_h, 5.0);
        float brdf = d * visibilitySmith(n_dot_v, n_dot_l, alpha) * sun_fresnel;
        specular = sun_radiance * min(brdf * n_dot_l, kSunDiskRadiance * 0.015) * shadow;
    }

    vec3 color = water_color * (1.0 - fresnel) + reflection * fresnel + specular;

    // --- Espuma: su textura y su luz ---
    vec3 lace = vec3(0.0);
    if (density > 0.004) {
        vec2 to_sun = sun_direction.xz;
        if (river) {
            vec2 rx = vec2(dot(grid_x, river_side), dot(grid_x, river_dir) * 0.6);
            vec2 ry = vec2(dot(grid_y, river_side), dot(grid_y, river_dir) * 0.6);
            to_sun = vec2(dot(to_sun, river_side), dot(to_sun, river_dir));
            lace = mix(foamLace(river_uv0 * vec2(1.0, 0.6), rx, ry, to_sun, density),
                       foamLace(river_uv1 * vec2(1.0, 0.6), rx, ry, to_sun, density), flow_weight);
        } else if (voxel && !voxel_top) {
            lace = foamLace(v_grid * vec2(1.6, 0.5) + vec2(0.0, t * 1.8), grid_x * vec2(1.6, 0.5), grid_y * vec2(1.6, 0.5),
                            vec2(0.0), density);
        } else {
            if (fft_ocean) to_sun = vec2(dot(to_sun, vec2(cos(b.wind.x), sin(b.wind.x))), dot(to_sun, vec2(-sin(b.wind.x), cos(b.wind.x))));
            lace = foamLace(foam_position + vec2(t * 0.03, -t * 0.021), grid_x, grid_y, to_sun, density);
        }
    }
    // Difusa: la espuma mira casi hacia arriba aunque la ola se incline; algo de
    // luz la atraviesa y el resto es el cielo. La fina deja ver el agua.
    vec3 foam_normal = normalize(normal + vec3(0.0, 1.1, 0.0));
    float foam_diffuse = max(dot(foam_normal, sun_direction), 0.0) * (0.85 + 0.42 * lace.z) + 0.15 * toward_sun;
    // `ambient` es el azul del cenit; a la espuma la alumbra el cielo entero, con su
    // horizonte y sus nubes, casi blanco (a la sombra de una barca salia azul claro).
    vec3 foam_ambient = voxel ? ambient : mix(ambient, vec3(dot(ambient, vec3(0.2126, 0.7152, 0.0722))), 0.65) * (1.0 - 0.5 * roof);
    vec3 foam_color = mix(vec3(0.46, 0.55, 0.57), vec3(0.86, 0.88, 0.885), smoothstep(0.0, 0.75, lace.y)) *
                      (sun_radiance * foam_diffuse * shadow + foam_ambient * (1.0 + 0.22 * lace.z));
    float foam_alpha = clamp(lace.x * mix(0.45, 0.97, sqrt(lace.y)), 0.0, 1.0);
    color = mix(color, foam_color, foam_alpha);

    // --- Niebla por altura (la misma formula que lighting.frag) ---
    vec3 ray_direction = -view_direction;
    float fog_falloff = lights.clouds.z > 0.0 ? lights.clouds.z : kFogHeightFalloff;
    // Forma estable (exponentes acotados y densidad 0 = sin niebla): antes
    // exp() se desbordaba y salia 0 * inf = NaN.
    // Solo el tramo [desde, hasta] del post-procesado (lights.fog_range).
    float fog_t0 = clamp(lights.fog_range.x, 0.0, surface_distance);
    float fog_span = max(min(surface_distance, max(lights.fog_range.y, fog_t0)) - fog_t0, 0.0);
    float fog_b = fog_falloff * ray_direction.y;
    float fog_a0 = -(camera.position.y + ray_direction.y * fog_t0 - kFogBaseHeight) * fog_falloff;
    float fog_a1 = fog_a0 - fog_b * fog_span;
    float fog_a_max = max(fog_a0, fog_a1);
    float fog_optical = abs(fog_b) > 0.0001
        ? lights.clouds.y * exp(min(fog_a_max, 80.0)) * (1.0 - exp(min(fog_a0, fog_a1) - fog_a_max)) / abs(fog_b)
        : lights.clouds.y * exp(min(fog_a0, 80.0)) * fog_span;
    float fog = lights.clouds.y > 0.0 && fog_span > 0.0 ? clamp(1.0 - exp(-max(fog_optical, 0.0)), 0.0, 1.0) : 0.0;
    vec3 fog_color = textureLod(environment_map, normalize(vec3(ray_direction.x, max(ray_direction.y, 0.02), ray_direction.z)), 3.0).rgb;
    float sun_alignment = max(dot(ray_direction, sun_direction), 0.0);
    fog_color += sun_radiance * pow(sun_alignment, 10.0) * 0.35 * smoothstep(-0.05, 0.1, sun_direction.y);
    // Muy lejos, el agua se funde con el horizonte (bruma del aire).
    fog = max(fog, 1.0 - exp(-surface_distance * 0.00012));
    // Cramion 3.0: con render.FogOnTransparents, la niebla de todo lo
    // transparente (el color de la de lo opaco), con la misma bruma lejana.
    if (transparentFogMode() > 0) {
        fog = transparent_fog.fog.w > 0.5 ? 0.0
                                          : max(transparentHeightFog(surface_distance, ray_direction),
                                                1.0 - exp(-surface_distance * 0.00012));
        fog_color = transparentFogSkyColor(ray_direction);
    }
    color = mix(color, fog_color, fog);
    // --- Perspectiva aerea (Luz fisica; aerial_perspective.glsl), como lo opaco ---
    if (lights.fog_range.z > 0.0) {
        vec3 air = aerialTransmittance(camera.position.y, surface_distance, ray_direction, lights.fog_range.z);
        vec3 air_light = min(textureLod(environment_map, aerialSkyDirection(ray_direction), 3.0).rgb, vec3(30.0));
        color = color * air + air_light * (1.0 - air);
    }

    // --- Luz volumetrica hasta la superficie ---
    // El mapa esta integrado hasta el fondo que hay detras del agua: se usa
    // solo el tramo camara -> superficie.
#ifndef CRAMION_COMPAT
    if (transparentFogMode() >= 2 && transparent_fog.volumetric.x > 0.5) {
        // Froxels: la integral exacta de la camara a la superficie.
        vec4 volume = transparentFroxels(surface_distance, gl_FragCoord.xy * transparent_fog.screen.xy);
        color = color * volume.a + volume.rgb;
    } else if (lights.environment.y > 0.5) {
        vec4 volume = textureLod(volumetric_map, screen_uv, 0.0);
        float behind = sky_behind ? kVolumetricDistance : min(length(floor_position - camera.position.xyz), kVolumetricDistance);
        float fraction = clamp(min(surface_distance, kVolumetricDistance) / max(behind, 0.001), 0.0, 1.0);
        float transmittance_part = pow(clamp(volume.a, 1e-4, 1.0), fraction);
        vec3 scattered = volume.a < 0.999 ? volume.rgb * (1.0 - transmittance_part) / (1.0 - volume.a)
                                          : volume.rgb * fraction;
        color = color * transmittance_part + scattered;
    }
#endif

    // Borde suave donde el agua toca el suelo (la espuma aguanta hasta la ultima lamina).
    float alpha = sky_behind ? 1.0 : clamp(vertical_depth / 0.06, 0.0, 1.0);
    alpha = max(alpha, foam_alpha * smoothstep(0.0, 0.012, vertical_depth));
    if (any(isnan(color))) color = vec3(0.0);
    out_color = vec4(min(color, vec3(kMaxRadiance)), alpha);
}
