#version 450
#extension GL_GOOGLE_include_directive : require

// Agua (oceano, lagos y rios), como Crest:
//
//   - Normal: oceano, la del oleaje FFT (derivadas de las 4 cascadas, con
//     mipmaps: lo que no cabe en el pixel pasa a rugosidad); lagos y rios,
//     Gerstner por pixel + el rizado del viento (las cascadas finas del mismo
//     FFT, a su escala), que en el rio corre con la corriente (flow map en dos
//     fases, mas rapida en los rapidos). Todas se achican con el fondo.
//   - Olas de orilla (water_shore.glsl): la forma la pone la malla; aqui, por
//     pixel, su normal, la cresta que deja pasar la luz, el agua blanca que
//     rueda (con volumen), la red que deja detras y la lamina de la arena.
//   - Ondas de lo que se mueve (rippleAt): por la normal y el brillo.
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
    mat4 unjittered_view_projection;
    mat4 previous_view_projection;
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
const float kFogHaze = 42000.0;  // m: el aire que funde la niebla lejana con el horizonte (volumetric_froxels.comp)
const float kVolumetricDistance = 60.0;  // push.params.w de volumetric.frag

// Perspectiva aerea (Luz fisica): la misma que lighting.frag.
#include "aerial_perspective.glsl"

#define WATER_INSIDE
#include "water_common.glsl"
#include "rain_common.glsl"

layout(location = 0) in vec3 v_world_position;
layout(location = 1) in vec3 v_normal;
layout(location = 2) in vec2 v_uv;
layout(location = 2, component = 2) in vec2 v_flow;
layout(location = 3) in vec4 v_wave_look;  // olas de orilla: rodillo, red de espuma, cresta, m que el agua la ha llevado
layout(location = 4) in vec2 v_grid;
layout(location = 4, component = 2) in vec2 v_cell;  // xz de la malla (para el hueco del nivel interior)
layout(location = 5) in float v_jacobian;
layout(location = 5, component = 1) in float v_height;
layout(location = 5, component = 2) in float v_slope;
layout(location = 6) in vec4 v_wave_form;  // altura, cuanto sube y cuanto se estira por metro, m que le faltan a la cresta
layout(location = 7) flat in vec4 v_hole;
layout(location = 8) in vec4 v_wave_size;  // de la cresta mas cercana: altura, ancho de la cara de delante, s que lleva rota
layout(location = 9) in vec2 v_bed;        // nivel en reposo (y del mundo), hondura suave (m)
layout(location = 9, component = 2) in vec2 v_river;  // rio: agua blanca (0..1), hacia que orilla empuja la curva (-1..1)
layout(location = 10) flat in vec4 v_wave_seed;  // su azar (xy), el de la espuma (z) y lo que el agua la ha llevado, sin repartir (w)
layout(location = 11) in vec4 v_shore;      // olas de orilla: llegada, hondura, pendiente, mar abierto (0 = no hay)
layout(location = 12) in vec4 v_shore_way;  // a que punto de la orilla van (xy) y hacia donde (zw)
layout(location = 13) in vec3 v_before;     // donde estaba esta agua en el cuadro anterior

#ifdef CRAMION_COMPAT
layout(location = 0) out vec4 out_color;
#else
layout(location = 0) out vec4 out_color;
// Su movimiento en pantalla (xy, como el del G-buffer; a = 1 donde manda la superficie y 0 donde lo que se ve es el fondo).
// Sin el, el filtro temporal (TAA, DLSS, FSR) usaba el del fondo o el del cielo y arrastraba la espuma en rayas.
layout(location = 1) out vec4 out_motion;

vec2 waterVelocity(vec3 now, vec3 before) {
    vec4 a = camera.unjittered_view_projection * vec4(now, 1.0);
    vec4 c = camera.previous_view_projection * vec4(before, 1.0);
    if (a.w <= 1e-6 || c.w <= 1e-6) return vec2(0.0);
    return clamp((a.xy / a.w - c.xy / c.w) * 0.5, vec2(-16.0), vec2(16.0));
}
#endif

#ifndef CRAMION_COMPAT
// Lo opaco sin luz (G-buffer): el fondo del mar se alumbra aqui, con la que le llega dentro del agua.
layout(set = 1, binding = 8) uniform sampler2D g_albedo;
layout(set = 1, binding = 9) uniform sampler2D g_normal;
vec3 floorNormal(vec2 e) {
    vec3 n = vec3(e.x, 1.0 - abs(e.x) - abs(e.y), e.y);
    float t = max(-n.y, 0.0);
    n.x += n.x >= 0.0 ? -t : t;
    n.z += n.z >= 0.0 ? -t : t;
    return normalize(n);
}
#endif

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
// `small` = cuanto se riza aqui el agua (las rachas del viento; una estela lo apaga) y `detail` el
// rizado mas fino.
vec3 oceanNormal(vec2 p, vec2 gx, vec2 gy, float footprint, float depth, float small, float detail, out float jacobian, out float foam,
                 out float lost_variance) {
    vec4 d = vec4(0.0);
    foam = 0.0;
    lost_variance = 0.0;
    vec4 shoal = oceanShoal(depth) * vec4(1.0, 1.0, mix(1.0, small, 0.5), small);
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
    if (detail > 0.0) {
        // Lo mas menudo (de 2 a 10 cm), que no cabe en la ultima cascada: ella misma, 3,7 veces mas
        // pequena y girada. Sin eso el agua de al lado de la camara parecia de seda.
        const mat2 kTurn = mat2(0.6, 0.8, -0.8, 0.6);
        float side = water.cascade_size.w / 3.7;
        float gain = 0.62 * detail * shoal.w;
        float lod = log2(max(footprint * kOceanTexels / side, 1e-6));
        if (lod < 4.5) {
            vec2 s = textureGrad(ocean_derivatives, vec3(kTurn * p / side, 3.0), kTurn * gx / side, kTurn * gy / side).xy;
            d.xy += transpose(kTurn) * s * gain;
        }
        lost_variance += gain * gain * water.cascade_slope.w * smoothstep(0.0, 4.5, lod);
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

// Rachas: el viento no riza igual en todas partes. Manchas de decenas de metros, unas mates y otras
// casi lisas, que corren con el (0,35 .. 1,7).
float windGusts(vec2 p, vec2 gx, vec2 gy, vec2 wind, float t) {
    const mat2 kTurn = mat2(0.8, 0.6, -0.6, 0.8);
    const float kWide = 1.0 / 330.0;
    const float kNarrow = 1.0 / 95.0;
    float wide = textureGrad(foam_map, (p - wind * t * 5.0) * kWide, gx * kWide, gy * kWide).a;
    float narrow = textureGrad(foam_map, kTurn * (p - wind * t * 3.0) * kNarrow, kTurn * gx * kNarrow, kTurn * gy * kNarrow).a;
    return clamp(1.0 + (wide - 0.5) * 2.6 + (narrow - 0.5) * 1.8, 0.35, 1.7);
}

// Por donde se deshace en hilos el agua blanca (0..1); `lod` = log2(texeles por metro de pixel).
float churnThreads(vec2 p, float lod) {
    return textureLod(foam_map, p / 4.3, max(lod - log2(4.3), 0.0)).r * 0.62 + textureLod(foam_map, p.yx / 1.37, max(lod - log2(1.37), 0.0)).r * 0.38;
}
// El agua blanca que rueda delante de una ola rota: bultos de 30, 11 y 4 cm que hierven. xy = pendiente
// (m por m), z = 0 en los huecos .. 1 en lo alto. `p` va con la ola (shoreFroth); `pixel` = m por pixel; `tall` = altura de
// la ola (m): en una de dos palmos, bultos de un palmo hacian de ella una cuerda trenzada.
vec3 churnRelief(vec2 p, float t, float pixel, float tall) {
    const mat2 kTurn = mat2(0.6, 0.8, -0.8, 0.6);
    const float kTile[3] = float[](17.0, 6.1, 2.3);
    const float kTall[3] = float[](0.125, 0.056, 0.024);
    float big = smoothstep(0.25, 1.0, tall);
    float share[3] = float[](0.5 * big, 0.3 + 0.22 * (1.0 - big), 0.2 + 0.28 * (1.0 - big));
    float rough[3] = float[](mix(0.25, 1.0, big), 1.0, 1.0);
    vec3 r = vec3(0.0);
    vec2 q = p;
    for (int i = 0; i < 3; ++i) {
        float lod = max(log2(pixel * 512.0 / kTile[i]), 0.0);
        float seen = 1.0 - smoothstep(2.6, 3.6, lod);  // (los que no caben en el pixel, su media)
        r.z += (1.0 - seen) * 0.535 * share[i];
        if (seen <= 0.0) continue;
        float e = 0.045 * kTile[i] / 17.0 + pixel;
        // Dos capas que ruedan a distinta velocidad: los bultos salen y se hunden.
        vec2 a = (q + vec2(0.0, t * 0.11)) / kTile[i];
        vec2 b = (kTurn * q - vec2(t * 0.17, 0.0)) / (kTile[i] * 1.31);
        vec3 h = vec3(textureLod(foam_map, a, lod).g, textureLod(foam_map, a + vec2(e, 0.0) / kTile[i], lod).g,
                      textureLod(foam_map, a + vec2(0.0, e) / kTile[i], lod).g);
        vec2 bx = kTurn * vec2(e, 0.0) / (kTile[i] * 1.31);
        vec2 by = kTurn * vec2(0.0, e) / (kTile[i] * 1.31);
        h += vec3(textureLod(foam_map, b, lod).g, textureLod(foam_map, b + bx, lod).g, textureLod(foam_map, b + by, lod).g);
        h = vec3(1.0) - h * 0.5;
        r.xy += vec2(h.y - h.x, h.z - h.x) * (seen * kTall[i] * rough[i] / e);
        r.z += h.x * seen * share[i];
        q = kTurn * q + vec2(3.7, 1.9);
    }
    // (las pendientes de la capa girada y las de cada escala, en su eje: basta con que sean bultos)
    r.z = smoothstep(0.32, 0.72, r.z);
    return r;
}

// El punto de la pantalla que se ve desviado `d` desde `uv`. Cerca del borde se desvia menos: nunca se sale (con la
// coordenada recortada, el ultimo pixel se estiraba en rayas).
vec2 bentUv(vec2 uv, vec2 d) {
    vec2 room = max(mix(vec2(1.0) - uv, uv, lessThan(d, vec2(0.0))) * 0.5, vec2(1e-4));
    return uv + sign(d) * room * (vec2(1.0) - exp(-abs(d) / room));
}

// --- Pantalla ---
float linearDepth(float depth) { return (camera.projection[3][2] - depth * camera.projection[3][3]) / (camera.projection[2][2] - depth * camera.projection[2][3]); }

vec3 worldFromDepth(vec2 uv, float depth) {
    return camera.position.xyz + offsetFromDepth(camera.view, camera.projection, uv * 2.0 - 1.0, depth);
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

#ifndef CRAMION_COMPAT
#include "fire_mirror.glsl"
// El fuego y el humo que refleja el agua por `ray`, con lo que ella devuelve (`fresnel`, que
// se pone luego): rgb = luz, a = lo que dejan ver de lo demas.
vec4 mirroredFire(vec3 from, vec3 ray, float fresnel) {
    vec3 hit;
    float trust = fireMirror(transparent_fog_fire, camera.view_projection, camera.position.xyz, from, ray, transparentFireRange(), hit);
    if (trust <= 0.0) return vec4(0.0, 0.0, 0.0, 1.0);
    vec4 seen = textureLod(transparent_fog_fire, vec3(hit.xy, 0.0), 0.0);
    float keep = fireMirrorEdge(hit.xy) * trust;
    float part = max(fresnel, 0.02);
    return vec4(fireMirrored(seen.rgb, vec3(part), transparentFireTop()) * (keep / part), mix(1.0, seen.a, keep));
}
#endif

// Lo que se ve en ese punto de la pantalla, sin el fuego ni el humo que tenga delante: en
// el reflejo van en otro sitio (fireMirror).
vec3 withoutFire(vec3 color, vec2 uv) {
    if (transparentFireNear(1.0e6)) {
        float depth = textureLod(g_depth, uv, 0.0).r;
        vec3 offset = worldFromDepth(uv, min(depth, 0.99999)) - camera.position.xyz;
        float away = length(offset);
        vec4 fire = transparentFireAt(uv, depth >= 1.0 ? 1.0e6 : away, offset / max(away, 1.0e-4));
        color = max(color - fire.rgb, vec3(0.0)) / max(fire.a, 0.05);
    }
    return min(color, vec3(kMaxRadiance));
}

// Lo que abarca el reflejo de un pixel (radianes, de lado y de alto): lo que
// gira hasta el pixel de al lado y las ondas que no caben en el (`alpha`: su
// pendiente media, Beckmann). A ras del agua, una onda mueve el reflejo de
// arriba abajo mucho mas que de lado: por eso un rio estira lo que refleja.
vec2 reflectionCone(vec3 ray, float alpha, float facing) {
    vec3 side = normalize(vec3(ray.z, 0.0, -ray.x) + vec3(1e-4, 0.0, 0.0));
    vec3 up = cross(ray, side);
    vec3 dx = dFdx(ray);
    vec3 dy = dFdy(ray);
    vec2 turn = vec2(length(vec2(dot(dx, side), dot(dy, side))), length(vec2(dot(dx, up), dot(dy, up))));
    // El reflejo gira el doble que la normal: desviacion alpha * raiz de 2, y
    // una caja de la misma varianza mide raiz de 12 veces eso.
    vec2 lost = vec2(clamp(facing, 0.0, 1.0), 1.0) * (4.9 * alpha);
    return sqrt(turn * turn + lost * lost);
}

// La imagen que cabe en ese cono (`cone`, radianes vistos desde la camara):
// cinco lecturas de arriba abajo, cada una en el mip de lo que le toca. Con un
// solo punto, las copas de los arboles contra el cielo salian a puntos blancos
// y negros.
vec3 sceneCone(vec2 uv, vec2 cone) {
#ifndef CRAMION_COMPAT
    if (water.ocean.w < 0.5) {  // (los mips solo se hacen con el agua en calidad normal)
        float height = float(textureSize(scene_color, 0).y);
        vec2 pixels = min(cone * (0.5 * height * abs(camera.projection[1][1])), vec2(0.12 * height));
        float lod = log2(max(max(pixels.x, pixels.y * 0.2), 1.0));
        if (pixels.y < 1.5) return min(textureLod(scene_color, uv, lod).rgb, vec3(kMaxRadiance));
        vec3 sum = vec3(0.0);
        for (int i = -2; i <= 2; ++i) {
            sum += min(textureLod(scene_color, vec2(uv.x, uv.y + float(i) * 0.2 * pixels.y / height), lod).rgb, vec3(kMaxRadiance));
        }
        return sum * 0.2;
    }
#endif
    return min(textureLod(scene_color, uv, 0.0).rgb, vec3(kMaxRadiance));
}

// Lo que se ve en pantalla en una direccion: el cielo (un punto en el infinito),
// asi el reflejo lleva las nubes volumetricas y el color real del cielo, o lo
// que lo tapa (montes, arboles): mas alla de donde llega traceScreen, o cerca si
// el rayo se le colo entre las hojas (con el cielo ahi, el reflejo de una copa
// salia a puntos claros). `covered`: lo que se ve no es cielo sino algo lejano.
// a = confianza (0 si no esta en pantalla).
vec4 screenFar(vec3 from, vec3 direction, float reached, vec2 cone, out bool covered) {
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
        if (travelled < 0.5) return vec4(0.0);  // junto al agua: lo que se sabe lo dice traceScreen
        clip = camera.view_projection * vec4(from + direction * travelled, 1.0);
        uv = clip.xy / max(clip.w, 1e-4) * 0.5 + 0.5;
        if (!insideScreen(uv)) return vec4(0.0);
        depth = textureLod(g_depth, uv, 0.0).r;
        if (depth < 1.0 && linearDepth(depth) < far_z * 0.5) return vec4(0.0);  // delante hay otra cosa
        covered = depth < 1.0 && travelled > reached * 0.6;
    }
    vec2 edge = min(uv, 1.0 - uv);
    // Se apaga despacio hacia el borde: con un fundido corto, cada ola que cruzaba
    // el borde de la pantalla llevaba dibujado su contorno.
    return vec4(withoutFire(sceneCone(uv, cone), uv), smoothstep(0.0, 0.3, min(edge.x, edge.y)));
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
// El choque en `uv`, a `z` de la camara, tras recorrer `travelled` metros.
ScreenHit hitAt(vec2 uv, float z, float travelled, float reach, vec2 cone) {
    vec2 edge = min(uv, 1.0 - uv);
    float rim = min(edge.x, edge.y);
    return ScreenHit(withoutFire(sceneCone(uv, cone * min(travelled / max(z, 0.1), 4.0)), uv),
                     smoothstep(0.0, 0.16, rim) * (1.0 - smoothstep(0.6, 1.0, travelled / reach)), travelled, rim < 0.16);
}
// `heights` = entre que alturas del mundo puede estar lo que se refleja: por
// encima del agua no se refleja el fondo del mar (que esta en la pantalla,
// detras del agua), ni por debajo lo de fuera. z = lo que baja por metro (un rio).
// `cone`: lo que abarca el reflejo (reflectionCone).
ScreenHit traceScreen(vec3 origin, vec3 ray, int batches, int refine_steps, float reach, vec3 heights, vec2 cone) {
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
    // El primer sitio donde el rayo pasa por detras de algo, a menos de lo que
    // mide una copa: se colo por un hueco entre las hojas. Si luego no da con
    // nada, es ahi donde se queda (una copa tiene fondo; la profundidad solo
    // sabe de su cara de delante).
    vec4 leaves = vec4(0.0);  // uv, z y distancia recorrida (0 = no hay)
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
                if (hit_y <= heights.x - heights.z * high || hit_y >= heights.y) continue;
                if (gap < 0.05 + 0.02 * hit_z) return hitAt(hit_uv, hit_z, high, reach, cone);
                if (leaves.w == 0.0 && gap < 0.1 * hit_z) leaves = vec4(hit_uv, hit_z, high);
            }
        }
        if (dot(outside, vec4(1.0)) > 0.0) {
            if (leaves.w > 0.0) return hitAt(leaves.xy, leaves.z, leaves.w, reach, cone);
            hit.left = true;
            hit.travelled = outside.x > 0.0 ? distances.x : outside.y > 0.0 ? distances.y : outside.z > 0.0 ? distances.z : distances.w;
            return hit;
        }
        last_distance = distances.w;
        last_difference = difference.w;
        distances *= growth2 * growth2;
    }
    if (leaves.w > 0.0) return hitAt(leaves.xy, leaves.z, leaves.w, reach, cone);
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

// Beckmann: las pendientes del mar se reparten asi (Cox y Munk, 1954). El GGX de los materiales
// dejaba un velo claro lejos del camino del sol.
float distributionWaves(float n_dot_h, float alpha) {
    float alpha2 = alpha * alpha;
    float c2 = max(n_dot_h * n_dot_h, 1e-4);
    return exp((c2 - 1.0) / (alpha2 * c2)) / (kWaterPi * alpha2 * c2 * c2);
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

// El cielo en una direccion con sus nubes: el cubo no las lleva (cloud_dome.comp).
vec3 cloudySky(vec3 position, vec3 direction, float lod, float blur) {
    vec3 sky = textureLod(environment_map, direction, lod).rgb;
#ifndef CRAMION_COMPAT
    vec4 clouds = cloudDome(transparent_fog_cloud_shadow, position, direction, blur);
    sky = sky * clouds.a + clouds.rgb;
#endif
    return sky;
}

// Lo mismo, reflejado en agua rizada. Lo que cabe en un pixel lleva ondas mas
// finas que las dibujadas, y cada una mira a un trozo de cielo: el borde de una
// nube se difumina. Con una sola muestra salia una raya clara a su alrededor.
// `spread`: radianes que abarca.
vec3 rippledSky(vec3 position, vec3 direction, float lod, float blur, float spread) {
#ifndef CRAMION_COMPAT
    if (spread > 0.004) {
        vec3 side = normalize(vec3(direction.z, 0.0, -direction.x) + vec3(1e-4, 0.0, 0.0));
        vec3 up = cross(direction, side);
        vec2 pixel = gl_FragCoord.xy + 5.588238 * mod(floor(water.time_count.x * 60.0), 64.0);
        float turn = 6.2831853 * fract(52.9829189 * fract(dot(pixel, vec2(0.06711056, 0.00583715))));
        vec4 clouds = vec4(0.0);
        for (int i = 0; i < 4; ++i) {
            float angle = turn + float(i) * 2.39996323;
            vec3 d = direction + (side * cos(angle) + up * sin(angle)) * (spread * sqrt((float(i) + 0.5) * 0.25));
            clouds += cloudDome(transparent_fog_cloud_shadow, position, normalize(vec3(d.x, max(d.y, 0.02), d.z)), blur);
        }
        clouds *= 0.25;
        return textureLod(environment_map, direction, lod).rgb * clouds.a + clouds.rgb;
    }
#endif
    return cloudySky(position, direction, lod, blur);
}

// Lo que se ve desde abajo al otro lado de la superficie en la direccion
// `direction` (ya refractada): lo de la pantalla si es aire (por encima del
// agua), si no el cielo del cubo.
vec3 airRadiance(vec3 from, vec3 direction, float surface_y) {
    vec3 sky = cloudySky(from, normalize(vec3(direction.x, max(direction.y, 0.02), direction.z)), 1.0, 0.0);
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
    // Un triangulo entre dos olas: lo que el agua ha llevado la espuma salta varios metros de un vertice a otro, y repartido
    // por el triangulo el dibujo salia en rayas finas. Ahi, el de una de las dos.
    bool torn = abs(dFdx(v_wave_look.w)) > 2.0 * length(grid_x) || abs(dFdy(v_wave_look.w)) > 2.0 * length(grid_y);
    // Lo que tapa la escena, fuera cuanto antes: el pase escribe profundidad y
    // con un discard la tarjeta la prueba al final, asi que el mar de debajo de
    // la tierra se calculaba entero (2-3 ms en un lago).
    vec2 size = vec2(textureSize(g_depth, 0));
    vec2 screen_uv = gl_FragCoord.xy / size;
    float scene_depth = texelFetch(g_depth, ivec2(gl_FragCoord.xy), 0).r;
    if (gl_FragCoord.z > scene_depth) discard;
    if (river) {
        // (un rio que llega al mar va dibujado algo por delante de su sitio: water.vert)
        vec4 clip = camera.view_projection * vec4(v_world_position, 1.0);
        if (clip.z > scene_depth * clip.w) discard;
    }
    // Lo que ya cubre el nivel interior de la malla (sin dibujar dos veces el
    // mismo sitio con transparencia).
    if (v_hole.z > 0.0) {
        vec2 local = v_cell + b.origin.xz - v_hole.xy;
        if (max(abs(local.x), abs(local.y)) < v_hole.z) discard;
    }

    // --- Olas de orilla ---
    // (la forma y la espuma vienen de cada vertice: alrededor de la cresta los hay cada pocos centimetros)
    ShoreWave wave = shoreCalm();
    ShoreSea sea = shoreSea(t, 1.0, footprint);
    ShoreSite site = ShoreSite(v_shore.x, v_shore.y, v_shore.z, v_shore.w, v_shore_way.xy, vec2(1.0, 0.0));
    ShoreSheet sheet;
    bool shore = push.mesh < 2u && v_shore.w > 0.0;
    bool washes = false;                    // la lamina que sube por la arena
    float on_sand = 0.0;                    // 0..1: aqui la malla es esa lamina, y no la ola
    vec2 way = vec2(1.0, 0.0);              // hacia donde va la cresta aqui
    vec3 wave_up = vec3(0.0, 1.0, 0.0);     // la normal de la ola, sin rizado
    vec3 wave_along = vec3(1.0, 0.0, 0.0);  // y por su cara, hacia la orilla
    if (shore) {
        way = v_shore_way.zw / max(length(v_shore_way.zw), 1e-4);
        site.toward = way;
        wave.height = v_wave_form.x;
        wave.ahead = v_wave_form.w;
        wave.roller = v_wave_look.x;
        wave.trail = v_wave_look.y;
        wave.crest = v_wave_look.z;
        wave.drift = torn ? v_wave_seed.w : v_wave_look.w;
        wave.size = v_wave_size.x;
        wave.front = max(v_wave_size.y, 0.01);
        wave.age = v_wave_size.z;
        wave.own = v_wave_seed.xy;
        wave.seed = vec2(v_wave_seed.z, fract(v_wave_seed.z * 57.31));
        float rise = v_wave_form.y;
        float level_part = v_wave_form.z;
        float up = -site.depth;
        washes = shoreWashHere(sea, up);
        if (washes) {
            sheet = shoreSheetAt(v_grid);
            float over = smoothstep(-0.012, 0.012, up + sheet.over - wave.height) * smoothstep(-0.045, -0.02, sheet.over);
            if (water.ocean.w < 1.5) on_sand = smoothstep(-0.012, 0.012, up + sheet.over - wave.height) * smoothstep(0.0, 0.10, up) * (1.0 - smoothstep(0.35, 0.45, site.slope));
            rise = mix(rise, site.slope, over);
            level_part = mix(level_part, 1.0, over);
            washes = sheet.film > 0.0;
        }
        wave_up = vec3(-way.x * rise, level_part, -way.y * rise);
        wave_up = dot(wave_up, wave_up) > 1e-6 ? normalize(wave_up) : vec3(0.0, 1.0, 0.0);
        wave_along = normalize(vec3(way.x * wave_up.y, -dot(way, wave_up.xz), way.y * wave_up.y) + vec3(way.x, 0.0, way.y) * 1e-4);
    }
    geometric = dot(geometric, geometric) > 1e-20 ? normalize(geometric) : wave_up;
    if (dot(geometric, wave_up) < 0.0) geometric = -geometric;  // (por debajo del labio, la cara del agua mira hacia abajo)
    if (voxel) geometric = face_normal;  // las caras de los lados y de abajo miran hacia fuera

    bool lowest = water.ocean.w > 1.5;  // movil en Baja: sin detalle fino, ondas, causticas ni cielo de pantalla
    // Ondas de lo que se mueve por el agua y la espuma de su estela. El agua revuelta no se riza:
    // el rastro de una barca se queda liso mucho despues de irse la espuma.
    vec4 ripple = lowest ? vec4(0.0) : rippleAt(v_world_position.xz, rest, footprint);
    float small_waves = 1.0 - 0.75 * smoothstep(0.012, 0.25, ripple.a);
    if (!lowest && !river && !voxel) small_waves *= windGusts(v_grid, grid_x, grid_y, vec2(cos(b.wind.x), sin(b.wind.x)), t);

    float jacobian = 1.0;
    float lost_variance = 0.0;
    float fft_foam = 0.0;
    vec3 wave_normal;
    if (fft_ocean) {
        wave_normal = oceanNormal(v_grid, grid_x, grid_y, footprint, depth_smooth, small_waves, lowest ? 0.0 : b.wind.w, jacobian, fft_foam, lost_variance);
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
    // superficie y el hueco de las barcas (dentro no hay agua). En Baja, sin el.
    vec3 bed = lowest || voxel ? vec3(kDeepWater, kDeepWater, 1000.0) : waterBedFine(v_world_position.xz, rest);
    if (bed.z < 7.35 && insideBoat(v_world_position.xz, rest, v_world_position.y - rest)) discard;

    // --- Un rio que llega al mar o a un lago (y un lago pegado al mar) ---
    // Es una sola agua: segun baja hacia el nivel de la otra coge su color y su transparencia, y al final queda la otra.
    float joined = 0.0;  // 0..1: cuanto se le parece ya
    float handed = 0.0;  // 0..1: cuanto queda en manos de la otra
    if (river || push.mesh == 0u) {
        vec2 low = lowerWater(int(push.body), rest, v_world_position.xz);
        if (low.y > -0.5) {
            float there = smoothstep(0.03, 0.35, bed.x - low.x);  // (si la otra tiene agua aqui)
            float reach = lowerReach();
            joined = (1.0 - smoothstep(reach, reach + 1.5, low.x)) * there;
            handed = (1.0 - smoothstep(0.15 * reach, reach, low.x)) * there;
            WaterBody other = water.bodies[int(low.y + 0.5)];
            b.shallow = mix(b.shallow, other.shallow, joined);
            b.deep = vec4(mix(b.deep.rgb, other.deep.rgb, joined), b.deep.w * (1.0 - 0.85 * joined));
            b.look.xyz = mix(b.look.xyz, other.look.xyz, joined);
            if (handed > 0.996) discard;
        }
    }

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
    float detail_strength = b.wind.w * (river ? 1.0 + rapids * 1.5 : 1.0) * small_waves;
    vec2 slope = vec2(0.0);
    vec2 breeze = vec2(0.0);  // la parte menuda (el rizado del viento)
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
    breeze = slope;
    slope += ripple.yz;  // ondas de lo que se mueve por el agua
    // La lluvia la pica: un anillo por gota, y de lejos, donde ya no se distinguen, el agua mate.
    if (water.ripple.w > 0.01 && !lowest && voxel_top) {
        slope += rainRipples(v_world_position.xz - b.origin.xz, t, water.ripple.w, footprint) * 1.5;
        lost_variance += 0.006 * water.ripple.w * smoothstep(0.003, 0.02, footprint);
    }
    vec3 normal_up;
    if (shore) {
        // El oleaje y el rizado, sobre la cara de la ola de orilla (que al volcar llega a mirar hacia abajo).
        vec2 fine = slope - wave_normal.xz / max(wave_normal.y, 0.2);
        vec3 wave_side = vec3(-way.y, 0.0, way.x);
        normal_up = normalize(wave_up - wave_along * dot(fine, way) - wave_side * dot(fine, vec2(-way.y, way.x)));
    } else {
        normal_up = normalize(vec3(wave_normal.x - slope.x, wave_normal.y, wave_normal.z - slope.y));
    }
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
    float cloud_sun = 1.0;
#ifndef CRAMION_COMPAT
    // La sombra de las nubes, como en el suelo (cloud_layer.glsl).
    cloud_sun = cloudSunlight(transparent_fog_cloud_shadow, lights.cloud_shadow, v_world_position,
                              normalize(-lights.sun_direction_intensity.xyz));
    shadow *= cloud_sun;
#endif
    vec3 sky_light = textureLod(environment_map, vec3(0.0, 1.0, 0.0), 6.0).rgb;
#ifndef CRAMION_COMPAT
    // Con las nubes de todo el cielo: bajo un cielo nublado la espuma es blanca, no azul.
    vec4 sky_clouds = cloudDomeMean(transparent_fog_cloud_shadow);
    sky_light = sky_light * sky_clouds.a + sky_clouds.rgb;
#endif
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
    // El mar se traga antes el rojo: la arena se vuelve verdosa y turquesa segun se hunde, nunca rosa.
    extinction *= mix(vec3(1.0), vec3(1.75, 0.72, 0.62), fft_ocean ? 1.0 : joined);

    // Las olas que no caben en el pixel son su rugosidad: alfa^2 = pendiente^2 media (Beckmann). El sol se
    // abre en un camino de brillos y el reflejo se emborrona, como en el mar de verdad visto de lejos.
    float wave_alpha = sqrt(b.look.x * b.look.x * b.look.x * b.look.x + lost_variance);
    float roughness = clamp(sqrt(wave_alpha), 0.01, 0.7);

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
            // De lejos la ventana no se ve nitida: la luz se desvia por el camino y de la superficie
            // solo queda un claro cada vez mas difuso. En lo hondo no se distingue nada de arriba.
            vec3 lost = insideExtinction(b);
            float clear = exp(-(0.8 * min(lost.r, min(lost.g, lost.b)) + 0.02 * b.under.y) * surface_distance);
            air = mix(ambient * 0.9, air, clear);
        }
        // Reflexion total: lo de debajo del agua, como un espejo que tiembla
        // (trazado en pantalla), y donde no se ve, el propio agua.
        // (en esa direccion: casi en horizontal, el mismo tono que se ve al fondo. Con uno
        // fijo mas oscuro, la cara de abajo de la ola de delante era una cuna de borde recto.)
        vec3 down = reflect(incident, n);
        vec3 mirror = waterFar(b, down, 0.0, sun_direction, sun_radiance, ambient);
        // Lo que el agua deja ver de la superficie: donde ya la tapa no se busca que refleja.
        extinction = insideExtinction(b);
        vec3 seen_through = exp(-extinction * surface_distance);
        float matters = max(seen_through.r, max(seen_through.g, seen_through.b)) * fresnel;
        if (matters > 0.05 && fresnel > 0.15 && water.ocean.w < 1.5) {
            if ((mat3(camera.view) * down).z < 0.35) {
                // Hasta donde deja ver el agua: mas alla no hay nada que buscar.
                float reach = clamp(b.shallow.w * 1.5, 5.0, 25.0);
                ScreenHit seen = traceScreen(v_world_position + n * 0.03, down, water.ocean.w > 0.5 ? 3 : 4, 6, reach,
                                             vec3(-1e6, rest + 0.15, 0.0), vec2(0.0));
                seen.confidence *= smoothstep(0.05, 0.14, matters);
                // Lo reflejado tambien cruza el agua hasta la superficie.
                // (y hasta el ya habia llegado la luz de fuera con menos fuerza).
                vec3 through = exp(-extinction * seen.travelled);
                seen.color *= waterLightLeft(extinction, max(-down.y, 0.0) * seen.travelled);
                mirror = mix(mirror, seen.color * through + mirror * (vec3(1.0) - through), seen.confidence);
            }
        }
        vec3 surface = air * (1.0 - fresnel) + mirror * fresnel;
        // Espuma vista desde abajo: tapa la luz (mas oscura).
        float shade = clamp(fft_foam * 0.6 * b.deep.w + max(wave.roller, wave.trail) * 0.7 + ripple.a * 0.5, 0.0, 0.85);
        surface = mix(surface, mirror * 1.3 + ambient * 0.08, shade);
        // El agua entre la camara y la superficie: la misma cuenta que lo de debajo,
        // con la luz que llega a la camara (y no la del bloque de agua).
        vec3 camera_sun = toLinear(lights.sun_color_ambient.rgb) * lights.sun_direction_intensity.w;
#ifndef CRAMION_COMPAT
        camera_sun *= cloudSunlight(transparent_fog_cloud_shadow, lights.cloud_shadow, camera.position.xyz, sun_direction);
#endif
        vec3 color = waterInside(b, surface, incident, surface_distance, sun_direction, camera_sun,
                                 sky_light + toLinear(lights.ambient_color.rgb) * lights.sun_color_ambient.a, t,
                                 water.ocean.w > 0.5 ? 3 : 4);
        if (any(isnan(color))) color = vec3(0.0);
        out_color = vec4(min(color, vec3(kMaxRadiance)), 1.0);
#ifndef CRAMION_COMPAT
        out_motion = vec4(waterVelocity(v_world_position, v_before), 0.0, 1.0);
#endif
        return;
    }

    // =====================================================================
    // Desde arriba
    // =====================================================================
    // Una cara que mira hacia el otro lado no se ve (la tapa su propia ola): en su sitio se ve otra
    // que mira hacia aqui. Casi de canto reflejaba el horizonte entero y el mar salia lavado, a rayas.
    vec3 normal = normal_up;
    float facing = dot(normal, view_direction);
    if (facing < 0.25) normal = normalize(normal + view_direction * (sqrt(facing * facing + 0.0009) - facing));
    vec3 mean_normal = normal;
    float mean_n_dot_v = max(dot(normal, view_direction), 1e-3);
    // Y de las olas que no caben en el pixel, casi de lado se ven sobre todo las caras vueltas hacia
    // aqui: reflejan menos (la mitad en el horizonte) y mas arriba en el cielo.
    float sigma = sqrt(0.5 * lost_variance);
    if (sigma > 0.004) {
        vec3 sideways = view_direction - normal * mean_n_dot_v;
        float run = max(length(sideways), 1e-3);
        normal = normalize(normal + sideways * (sigma * sigma / ((mean_n_dot_v / run + 0.9 * sigma) * run)));
    }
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
    vec2 bend = vec2(0.0);  // desvio en la pantalla por cada metro de agua
    float bend_reach = 0.0;
    if (!sky_behind || voxel) {
        vec3 up = voxel ? face_normal : vec3(0.0, 1.0, 0.0);
        // Lo mas menudo casi no aparta lo que se ve a traves (cada ojo ve la media): con el
        // rizado entero, el borde de lo que esta debajo salia como papel roto.
        vec3 smooth_normal = voxel ? normal : normalize(normal + vec3(breeze.x, 0.0, breeze.y) * normal.y * 0.65);
        vec3 bent_normal = normalize(mix(up, smooth_normal, clamp(b.look.y * 1.8, 0.0, 1.0)));
        vec3 calm = refract(-view_direction, up, 1.0 / kWaterIor);
        vec3 bent = refract(-view_direction, bent_normal, 1.0 / kWaterIor);
        float reach = min(path_inside, 3.0);
        vec2 calm_uv;
        vec2 bent_uv;
        vec3 view_calm = (camera.view * vec4(v_world_position + calm * reach, 1.0)).xyz;
        vec3 view_bent = (camera.view * vec4(v_world_position + bent * reach, 1.0)).xyz;
        if (reach > 1e-3 && project(view_calm, calm_uv) && project(view_bent, bent_uv)) {
            bend = clamp(bent_uv - calm_uv, vec2(-0.07), vec2(0.07)) / reach;
            bend_reach = reach;
            refract_uv = bentUv(screen_uv, bend * reach);
        }
    }
    float refract_depth = textureLod(g_depth, refract_uv, 0.0).r;
    vec3 refract_floor = worldFromDepth(refract_uv, refract_depth);
    // Lo que se encuentra ahi puede estar mas cerca de la superficie que lo de detras de
    // este pixel (un poste delante del fondo): entonces se desvia menos, lo que toca al
    // agua que tiene ELLO delante. Con el desvio del fondo, el poste salia a trozos
    // alrededor de si mismo y los trozos cambiaban en cada frame.
    for (int i = 0; i < 3 && bend_reach > 0.0; ++i) {
        float inside = refract_depth >= 1.0 ? bend_reach : length(refract_floor - camera.position.xyz) - surface_distance;
        if (!river && !voxel && refract_depth < 1.0 && refract_floor.y > v_world_position.y + 0.02) inside = 0.0;
        if (inside >= bend_reach * 0.97) break;
        bend_reach = max(inside, 0.0);
        refract_uv = bentUv(screen_uv, bend * bend_reach);
        refract_depth = textureLod(g_depth, refract_uv, 0.0).r;
        refract_floor = worldFromDepth(refract_uv, refract_depth);
    }
    // Si el punto desviado esta delante del agua (o asoma por encima), se usa el directo.
    if (refract_depth < 1.0 && (dot(refract_floor - camera.position.xyz, -view_direction) < surface_distance ||
                                (!river && !voxel && refract_floor.y > v_world_position.y + 0.02))) {
        refract_uv = screen_uv;
        refract_depth = scene_depth;
        refract_floor = floor_position;
    }
    vec3 refracted = min(textureLod(scene_color, refract_uv, 0.0).rgb, vec3(kMaxRadiance));
    if (transparentFireNear(surface_distance)) {
        // Esa imagen ya lleva la llama y el humo de delante del agua, que van al final
        // encima de todo: sin quitarlos, contarian dos veces.
        vec4 fire = transparentFireAt(refract_uv, surface_distance, -view_direction);
        refracted = max(refracted - fire.rgb, vec3(0.0)) / max(fire.a, 0.05);
    }
    float thickness = refract_depth >= 1.0 ? 1000.0 : max(length(refract_floor - camera.position.xyz) - surface_distance, 0.0);
    float through_crest = 0.0;  // 0..1: el rayo sale por detras de la cresta ...
    vec3 beyond = vec3(0.0);    // ... y ve esto
    if (shore && wave.height > 0.02) {
        // Una cresta es una pared de agua de un metro: el rayo sale por detras y se ve lo que hay (casi siempre el
        // cielo). De ahi el verde claro de la ola que se levanta.
        float part = clamp(wave.height / max(wave.size, 0.02), 0.02, 1.0);
        float chord = 3.2 * wave.front * log(inversesqrt(part) + sqrt(max(1.0 / part - 1.0, 0.0)) + 0.04);
        float level_run = max(length(view_direction.xz), 0.05);
        chord /= level_run * max(abs(dot(view_direction.xz / level_run, way)), 0.25);
        float out_behind = 1.0 - smoothstep(0.35, 1.1, chord * max(view_direction.y, 0.0) / wave.height);
        // (se mezclan por lo que dejan pasar: a medias entre dos metros y veinte, en metros, salia una raya oscura)
        thickness = min(thickness, 1.0 / mix(1.0 / max(thickness, 0.02), 1.0 / max(chord, 0.02), out_behind));
        // (la copia de la escena no lleva agua: ahi detras no esta la arena del fondo, sino el mar con el cielo encima)
        // (el del horizonte por ese lado: con el de todo el cielo, a contraluz la cresta era una cinta azul lisa)
        vec3 skyline = textureLod(environment_map, normalize(vec3(-view_direction.x, 0.05, -view_direction.z)), 2.0).rgb;
        skyline *= min(1.0, 2.2 * dot(ambient, vec3(0.3333)) / max(dot(skyline, vec3(0.3333)), 1e-4));
        beyond = skyline * 0.62 + b.shallow.rgb * ambient * 0.22;
        // (mirando hacia abajo, lo de detras es el agua de delante de la ola, no el cielo)
        through_crest = 0.8 * out_behind * smoothstep(0.02, 0.10, wave.height) * (1.0 - smoothstep(0.08, 0.40, view_direction.y));
    }

    // --- Espuma: cuanta hay (densidad) ---
    // Hondura de la columna ahora mismo (con la ola): el borde del agua en la arena.
    float column = clamp(bed.x + (v_world_position.y - rest), 0.0, 100.0);
    float foam_amount = b.deep.w;
    float density = 0.0;
    float energy;  // cuanto se mueve el agua aqui (0 = un estanque: sin espuma en sus orillas)
    vec2 foam_position = v_grid;
    vec4 plain_grid = vec4(grid_x, grid_y);
    if (fft_ocean) {
        energy = clamp(water.ocean.y * 0.9, 0.0, 1.0);
        // Borreguitos: la espuma que deja cada ola al romper (jacobiano) y que
        // se va deshaciendo (water_fft.comp), mas la que se forma ahora mismo.
        float fresh = (1.0 - smoothstep(0.05, 0.5, jacobian)) * 0.55 * clamp(foam_amount, 0.0, 1.0);
        density = clamp(fft_foam * 0.95 + fresh, 0.0, 0.97);
        density *= 1.0 - smoothstep(0.0, 0.02, wave.trail);  // (donde ha roto una ola de orilla manda la suya)
        // Estirada con el viento.
        vec2 wind = vec2(cos(b.wind.x), sin(b.wind.x));
        foam_position = vec2(dot(v_grid, wind) * 0.72, dot(v_grid, vec2(-wind.y, wind.x)) * 1.12);
        grid_x = vec2(dot(grid_x, wind) * 0.72, dot(grid_x, vec2(-wind.y, wind.x)) * 1.12);
        grid_y = vec2(dot(grid_y, wind) * 0.72, dot(grid_y, vec2(-wind.y, wind.x)) * 1.12);
    } else if (river) {
        energy = clamp(river_speed * 0.45, 0.0, 1.0);
        // Nace en escalones y estrechamientos y se va deshaciendo corriente
        // abajo (riverFoam), y se junta en la orilla de fuera de las curvas; el
        // resto baja liso.
        float middle = 1.0 - across * across;
        float bank = max(exp(-column / 0.3), smoothstep(0.8, 1.0, across));
        float outer = clamp(v_river.y * (v_uv.x - 0.5) * 2.0, 0.0, 1.0);
        // (en un rio tranquilo, ninguna: solo tras un salto o una piedra)
        float white = smoothstep(0.10, 0.55, v_river.x) * v_river.x;
        density = (white * (0.34 + 0.30 * middle) + outer * bank * 0.45 * energy * smoothstep(0.02, 0.10, v_slope + v_river.x)) * min(foam_amount, 1.5);
    } else {
        energy = smoothstep(0.12, 0.9, b.waves.x);
        float crest_lake = clamp(v_height / max(b.waves.x, 0.05), 0.0, 1.0);
        density = (1.0 - smoothstep(0.1, 0.55, jacobian)) * smoothstep(0.3, 0.8, crest_lake) * 0.6 * smoothstep(0.3, 1.0, b.waves.x) *
                  foam_amount;
    }
    // Orilla: el agua blanca de la ola rota, la red que deja detras y el borde de la lamina que lame la arena.
    float shore_width = clamp(b.look.w * 2.0, 0.0, 1.0) * clamp(foam_amount * 1.6, 0.0, 1.0);  // Espuma de orilla: 0 = nada
    float frayed = shore ? smoothstep(0.012, 0.075, vertical_depth) : 1.0;  // en el borde de la lamina se deshilacha
    float trail = wave.trail * shore_width * mix(0.25, 1.0, frayed);
    float churn = 0.0;
    vec2 froth = vec2(0.0);  // el agua blanca que rueda con la ola ...
    vec2 laid = vec2(0.0);   // ... y la que ya se ha quedado atras, en el agua
    float behind = 0.0;      // 0..1: cuanto es de esta
    if (wave.roller > 0.01) {
        // No es una tira: a lo largo de la cresta hay trozos con mucha agua blanca y otros con poca, y los bordes se
        // deshacen en hilos (como el encaje: con densidad d tapa la fraccion d).
        froth = shoreFroth(site, wave);
        laid = v_grid + wave.own * 173.0;
        behind = smoothstep(0.30, 0.75, -wave.ahead / max(wave.size, 0.05));
        float lod = log2(footprint * 512.0);
        float along = textureLod(foam_map, site.foot / 13.0 + wave.own * 7.0, max(lod - log2(13.0), 0.0)).a;
        float threads = 0.0;
        if (behind < 1.0) threads += (1.0 - behind) * churnThreads(froth, lod);
        if (behind > 0.0) threads += behind * churnThreads(laid, lod);
        float small = 1.0 - smoothstep(0.06, 0.40, wave.size);
        float amount = wave.roller * mix(0.55, 1.0, frayed) * (1.0 - small * 0.35) * mix(1.0, clamp(1.0 + (along - 0.52) * 4.5, 0.25, 1.3), 0.45 + 0.4 * small);
        churn = smoothstep(-0.05, 0.22, amount * 1.12 - (1.0 - threads) * 0.95) * smoothstep(0.02, 0.15, amount) * shore_width;
    }
    float edge = washes ? sheet.foam * shore_width : 0.0;
    bool covered = churn > 0.92;  // el agua blanca tapa lo demas: ni reflejos de pantalla ni encaje debajo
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
    density = 1.0 - (1.0 - clamp(density, 0.0, 1.0)) * (1.0 - clamp(trail, 0.0, 0.97)) * (1.0 - clamp(contact, 0.0, 0.95)) *
                        (1.0 - clamp(splash, 0.0, 0.95));

    // --- Espuma: su dibujo ---
    vec4 lace = vec4(0.0);
    if (density > 0.004 && !covered) {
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
            // La de una ola rota va con el agua que la lleva y es distinta en cada una; la de mar adentro, con el viento.
            if (trail > 0.02) {
                lace = foamLace(v_grid - site.toward * wave.drift + wave.seed * 173.0, vec2(plain_grid.x, plain_grid.y), vec2(plain_grid.z, plain_grid.w),
                                sun_direction.xz, density);
            } else {
                lace = foamLace(foam_position - vec2(t * 0.02 * clamp(water.ocean.y * 6.0, 2.0, 9.0), 0.0), grid_x, grid_y, to_sun, density);
            }
        }
    }
    if (edge > 0.004) {
        // La de la lamina va con ella por la arena (la misma cuenta que water_wet.frag: se continuan).
        vec4 more = shoreWashLace(v_grid, sheet, plain_grid.xy, plain_grid.zw, sun_direction.xz, edge);
        lace = vec4(1.0 - (1.0 - lace.x) * (1.0 - more.x), max(lace.y, more.y), more.x > lace.x ? more.z : lace.z, max(lace.w, more.w));
    }

    // --- Absorcion y dispersion en el volumen de agua (Beer-Lambert) ---
    vec3 transmittance = exp(-extinction * thickness);
    // El sol dentro del agua: la luz que vuelve sale de lo hondo, no de la superficie. Se
    // mira la sombra en varios puntos del rayo (repartidos como la luz que devuelven) y el
    // agua turbia la difumina: con la de la superficie, un poste dejaba una mancha de tinta.
    float inner_sun = shadow;
    float floor_sun = shadow;
    float under = refract_depth < 1.0 ? max(v_world_position.y - refract_floor.y, 0.0) : 1000.0;  // m de agua sobre el fondo
    float mean_extinction = max(dot(extinction, vec3(0.3333)), 0.02);
    vec3 inward = refract(-view_direction, vec3(0.0, 1.0, 0.0), 1.0 / kWaterIor);
    if (dot(inward, inward) < 0.5) inward = -view_direction;
    // (el grano cambia cada frame si hay filtro temporal que lo promedie)
    vec2 grain_pixel = gl_FragCoord.xy + 5.588238 * max(lights.environment.w, 0.0);
    float grain = fract(52.9829189 * fract(dot(grain_pixel, vec2(0.06711056, 0.00583715))));
    bool relit = false;  // el fondo se alumbra aqui
    vec3 bottom = vec3(0.40, 0.345, 0.265);  // ... y este es su color
#ifndef CRAMION_COMPAT
    relit = fft_ocean && !lowest;
    if (relit) {
        // El sol entra por la superficie y baja mas de pie (Snell): la sombra se mira donde entro, no en el fondo. Asi una
        // cuesta del fondo no se tapa a si misma, y la de un monte o un poste se abre con la hondura.
        vec3 inside = sunInWater(sun_direction);
        vec2 aside = inside.xz / inside.y;  // m hacia el sol por metro de hondura
        float seen = min(thickness, 1.3 / mean_extinction);
        inner_sun = shadow * 0.34;
        for (int i = 0; i < 2; ++i) {
            vec3 at = inward * (seen * 0.5 * (float(i) + grain));
            inner_sun += 0.33 * sunShadow(v_world_position + vec3(at.x - at.y * aside.x, 0.0, at.z - at.y * aside.y));
        }
        inner_sun = mix(0.34, 1.0, inner_sun);  // (y la que rebota de lado dentro del agua)
        if (under < 25.0) {
            // Con lo que doblan la luz las olas: medio metro de borde por metro de hondura.
            vec2 spin = vec2(cos(6.2831853 * grain), sin(6.2831853 * grain)) * (0.05 + 0.27 * min(under, 6.0));
            vec3 entry = vec3(refract_floor.x + aside.x * under, v_world_position.y, refract_floor.z + aside.y * under);
            floor_sun = 0.5 * cloud_sun * (sunShadow(entry + vec3(spin.x, 0.0, spin.y)) + sunShadow(entry - vec3(spin.x, 0.0, spin.y)));
            vec4 raw = textureLod(g_albedo, refract_uv, 0.0);
            vec3 floor_color = toLinear(raw.rgb);
            bottom = min(floor_color * 1.3, vec3(0.50, 0.44, 0.35));
            vec3 n = floorNormal(textureLod(g_normal, refract_uv, 0.0).rg);
            float enters = 1.0 - 0.6 * pow(1.0 - sun_height, 5.0);
            vec3 lit = sun_radiance * (sun_height / inside.y * max(dot(n, inside), 0.0) * enters * floor_sun) * exp(-extinction * (under / inside.y)) +
                       ambient * ((0.65 + 0.35 * n.y) * raw.a) * exp(-extinction * (under * 1.2));
            // (lo que brilla mas de lo que daria el sol de fuera es de un farol o de una antorcha: se queda)
            // (y no el reflejo del cielo ni la luz rebotada con que se pinto, como si estuviera al aire: dejaban
            // blanquecino lo medio hundido)
            vec3 lamps_dry;
            vec3 lamps_wet = lampsOnSurface(refract_floor, n, extinction, lamps_dry);
            lit = floor_color * (lit + lamps_wet) +
                  max(refracted - floor_color * ((sun_radiance + ambient) * 1.15 + lamps_dry) - (sun_radiance * sun_height + ambient) * 0.6, vec3(0.0));
            refracted = mix(refracted, lit, smoothstep(0.02, 0.35, under));
        }
    }
#endif
    if (!relit && !lowest && !voxel) {
        float seen = 1.0 - exp(-mean_extinction * min(thickness, 60.0));
        inner_sun = 0.0;
        for (int i = 0; i < 5; ++i) {
            float at = -log(1.0 - (float(i) + grain) * 0.2 * seen * 0.98) / mean_extinction;
            inner_sun += sunShadow(v_world_position + inward * min(at, 25.0));
        }
        inner_sun = mix(0.34, 1.0, inner_sun * 0.2);  // (y la que rebota de lado dentro del agua)
    }
    vec3 inner_light = sun_radiance * sun_height * inner_sun * 0.35 + ambient;
    // (sobre un fondo cercano y claro la luz rebota mas: turquesa)
    vec3 in_scatter = mix(b.deep.rgb, b.shallow.rgb * 0.5, fft_ocean ? exp(-0.5 * under) : 0.0) * inner_light;
    // Agua con burbujas (donde rompe o salpica): dispersa mucho mas, turquesa.
    float aerated = clamp(max(lace.w, churn) * 1.15, 0.0, 1.0) * (1.0 - exp(-thickness * 1.5));
    in_scatter = mix(in_scatter, (b.shallow.rgb * 0.7 + vec3(0.05)) * inner_light * 0.8, aerated * 0.55);
    transmittance *= exp(-vec3(aerated * 1.1));
    // Una sombra bajo el agua no es solo cielo: las olas doblan el sol hacia todos lados y el
    // agua lo reparte, asi que parte entra tambien en lo que esta a la sombra (mas cuanto mas
    // hondo). Sin eso la sombra de una piedra en la arena era una mancha azul de tinta.
    if (!relit && !lowest && !voxel && refract_depth < 1.0 && sun_height > 0.0 && thickness < 30.0) {
        floor_sun = sunShadow(refract_floor);
        // Solo el corazon de la sombra (el borde ya trae su penumbra: alli salia un filo claro).
        float core = floor_sun;
        if (floor_sun < 0.98) {
            float around = 0.12 + 0.12 * min(under, 2.0);
            core = (floor_sun + sunShadow(refract_floor + vec3(around, 0.0, 0.0)) + sunShadow(refract_floor - vec3(around, 0.0, 0.0)) +
                    sunShadow(refract_floor + vec3(0.0, 0.0, around)) + sunShadow(refract_floor - vec3(0.0, 0.0, around))) * 0.2;
        }
        core = (1.0 - core) * (1.0 - core) * (1.0 - exp(-under * 1.6)) * sun_height;
        // El tono, a medio camino entre el del cielo (azul) y el del sol; la luz, bastante menos que fuera.
        const vec3 kLuma = vec3(0.2126, 0.7152, 0.0722);
        vec3 warm = sun_radiance / max(ambient, vec3(0.02));
        float brighter = dot(warm, kLuma);
        vec3 tint = clamp(warm / max(brighter, 1e-3), vec3(0.5), vec3(1.7));
        refracted *= (1.0 + min(brighter * 0.24 * core, 1.4)) * mix(vec3(1.0), tint, 0.6 * smoothstep(0.0, 0.5, core));
    }
    // Causticas en el fondo poco profundo (la luz que las olas concentran).
    if (!lowest && refract_depth < 1.0 && b.look.z > 0.0 && thickness < 14.0) {
        // Perpendicular a la superficie, como vertical_depth (en cuesta, el
        // fondo de detras queda mas alto que el punto).
        float floor_depth = relit ? under : thickness * clamp(dot(view_direction, geometric), 0.0, 1.0);
        vec2 entry = refract_floor.xz + sun_direction.xz / max(sun_direction.y, 0.2) * floor_depth;
        // En el rio las dos fases de la corriente mezcladas, como el resto de
        // lo que arrastra: con una sola el dibujo saltaba en cada ciclo.
        // Con mas hondura las rayas se abren, y a lo lejos, las que no caben en el pixel se promedian.
        float soft = clamp(max(log2(1.0 + floor_depth * 0.3), log2(footprint * 110.0)), 0.0, 6.0);
        float pattern = river ? mix(causticSoft(river_uv0, t * 1.3, soft), causticSoft(river_uv1, t * 1.3, soft), flow_weight)
                              : causticSoft(entry - b.origin.xz, t * 1.3, soft);
        // Las olas juntan la luz en las rayas y la quitan de los huecos (antes solo sumaban: el
        // fondo salia mas claro bajo el agua que fuera).
        float c = (pattern - 0.8) * b.look.z * mix(0.12, 1.0, floor_sun) * sun_height *
                  smoothstep(0.0, 0.4, floor_depth) * exp(-floor_depth * 0.35);
        refracted *= max(1.0 + c, 0.3);
    }
    refracted = mix(refracted, beyond, through_crest);
    vec3 water_color = refracted * transmittance + in_scatter * (vec3(1.0) - transmittance);
#ifndef CRAMION_COMPAT
    if (relit && shore) {
        // Donde rompe, la arena va revuelta en el agua: a nubes, mas cuanto menos hondo y mas ola.
        float cloud = textureLod(foam_map, v_grid / 19.0 + vec2(t * 0.0031, -t * 0.0023), max(log2(footprint * 512.0 / 19.0), 3.5)).a - 0.53;
        float stirred = 1.4 * site.open * min(sea.height * 2.0, 1.15) * exp(-max(depth_smooth, 0.0) / (0.48 * sea.height + 0.12)) *
                        clamp(0.85 + cloud * 2.2, 0.40, 1.35);
        float murky = (1.0 - exp(-stirred * min(thickness, 6.0))) * (1.0 - through_crest * through_crest) * 0.9;
        vec3 silt = mix(vec3(0.40, 0.345, 0.265), bottom, 0.6);
        water_color = mix(water_color, silt * (sun_radiance * sun_height * inner_sun * 0.75 + ambient) * exp(-extinction * min(thickness, 3.0) * 0.5), murky);
    }
#endif

    // Dispersion subsuperficial (modelo de Atlas, GDC 2019; el de Crest): la
    // luz del sol atraviesa las crestas y sale tenida del color del agua
    // (el verde turquesa a contraluz).
    float wave_scale = fft_ocean ? max(water.ocean.y * 0.5, 0.05) : max(b.waves.x, 0.05);
    float crest = clamp(max(v_height / wave_scale, wave.crest), 0.0, 1.0) * (fft_ocean || !river ? 1.0 : 0.4);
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
    float falls = max(-reflected.y, 0.0);  // > 0: lo que refleja es el agua de delante
    reflected.y = max(reflected.y, 0.02);
    reflected = normalize(reflected);
    float toward_camera = smoothstep(0.2, 0.6, (mat3(camera.view) * reflected).z);
    vec2 cone = reflectionCone(reflected, wave_alpha, n_dot_v);
    // water.ocean.w = 2: movil en Baja, sin reflejos por pantalla (solo cielo y entorno).
    // Mirando casi hacia abajo se refleja un 2 %: ahi basta el cielo.
    ScreenHit screen = ScreenHit(vec3(0.0), 0.0, 0.7, true);
    if (!covered && toward_camera < 1.0 && fresnel > 0.03 && water.ocean.w < 1.5) {
        screen = traceScreen(v_world_position + normal * 0.05, reflected, water.ocean.w > 0.5 ? 3 : 5, water.ocean.w > 0.5 ? 3 : 6,
                             120.0, vec3(min(rest, v_world_position.y) - 0.06, 1e6, river ? 0.25 : 0.0), cone);
        screen.confidence *= (1.0 - toward_camera) * smoothstep(0.03, 0.045, fresnel);
    }
    float lod = roughness * 6.0;
    // El cubo filtrado mezcla el suelo de debajo del horizonte (marron) en
    // los reflejos rugosos: la direccion se sube con la rugosidad.
    vec3 env_direction = normalize(vec3(reflected.x, max(reflected.y, 0.02 + roughness * 0.4), reflected.z));
    float ripple_spread = lowest ? 0.0 : 0.07 * clamp(detail_strength, 0.0, 1.0) + min(0.5 * length(fwidth(env_direction)), 0.06);
    vec3 fallback = rippledSky(v_world_position, env_direction, lod, clamp(roughness * 2.0, 0.0, 1.0), ripple_spread);
    // Con olas que no caben en el pixel el reflejo se estira de arriba abajo: la media de varias alturas.
    float stretch = lowest || covered ? 0.0 : smoothstep(0.14, 0.36, roughness);
    if (stretch > 0.0) {
        vec3 low = cloudySky(v_world_position, normalize(vec3(reflected.x, max(reflected.y * 0.4, 0.02), reflected.z)), lod, 1.0);
        vec3 high = cloudySky(v_world_position, normalize(vec3(reflected.x, reflected.y * 2.2 + 0.05, reflected.z)), lod, 1.0);
        fallback = mix(fallback, (low + fallback + high) / 3.0, stretch);
    }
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
    vec4 sky = lowest || covered ? vec4(0.0) : screenFar(v_world_position, reflected, 120.0, cone, far_object);
    if (stretch > 0.0) {
        const float kLift[4] = float[](0.3, 0.65, 1.5, 2.3);
        vec4 sum = vec4(sky.rgb, 1.0) * sky.a;
        for (int i = 0; i < 4; ++i) {
            bool other;
            vec4 s = screenFar(v_world_position, normalize(vec3(reflected.x, max(reflected.y * kLift[i], 0.012), reflected.z)), 120.0, vec2(0.0), other);
            sum += vec4(s.rgb, 1.0) * s.a;
        }
        sky = mix(sky, vec4(sum.rgb / max(sum.a, 1e-4), min(sum.a * 0.25, 1.0)), stretch);
    }
    fallback = mix(fallback, sky.rgb, sky.a);
    // Bajo tierra el cielo no se refleja (solo lo que se ve en pantalla).
    if (voxel) {
        fallback *= max(voxel_sky_light, 0.03);
    } else if (!lowest && !covered && screen.left && fresnel > 0.035 && placed.a < 0.99) {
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
#ifndef CRAMION_COMPAT
    if (!covered && !lowest && transparentFireNear(1.0e6) && toward_camera < 1.0) {
        // Una hoguera en la orilla, un barco que arde.
        vec4 fire = mirroredFire(v_world_position, reflected, fresnel);
        if (stretch > 0.0) {
            vec4 low = mirroredFire(v_world_position, normalize(vec3(reflected.x, max(reflected.y * 0.45, 0.012), reflected.z)), fresnel);
            vec4 high = mirroredFire(v_world_position, normalize(vec3(reflected.x, reflected.y * 1.9 + 0.03, reflected.z)), fresnel);
            fire = mix(fire, (low + fire + high) / 3.0, stretch);
        }
        fire = mix(fire, vec4(0.0, 0.0, 0.0, 1.0), toward_camera);
        reflection = reflection * fire.a + min(fire.rgb, vec3(kMaxRadiance));
    }
#endif
    // La cara de una ola vista desde atras no refleja el cielo, sino el agua que tiene delante: el color de esa y lo poco
    // que ella refleje (con el cielo, cada cresta llevaba una cinta azul).
    if (shore && falls > 0.0) reflection = mix(water_color, reflection, 0.02 + 0.98 * pow(1.0 - min(falls, 1.0), 5.0));

    // Brillo del sol (GGX) con su sombra.
    vec3 specular = vec3(0.0);
    float n_dot_l = dot(mean_normal, sun_direction);
    if (n_dot_l > 0.0) {
        vec3 halfway = normalize(sun_direction + view_direction);
        // El sol mide 0.53 grados: la distribucion se ensancha a su tamano y
        // se normaliza (un disco de brillo, no un punto que parpadea).
        float alpha_water = max(wave_alpha, 0.002);
        const float kSunSize = 0.00465;
        float alpha_sun = min(alpha_water + kSunSize * 0.5, 1.0);
        float d = distributionWaves(max(dot(mean_normal, halfway), 0.0), alpha_sun) * (alpha_water / alpha_sun) * (alpha_water / alpha_sun);
        float v_dot_h = max(dot(view_direction, halfway), 0.0);
        float sun_fresnel = 0.02 + 0.98 * pow(1.0 - v_dot_h, 5.0);
        float brdf = d * visibilitySmith(mean_n_dot_v, n_dot_l, alpha_water) * sun_fresnel;
        specular = sun_radiance * min(brdf * n_dot_l, kSunDiskRadiance * 0.015) * shadow;
    }

    vec3 color = water_color * (1.0 - fresnel) + reflection * fresnel + specular;

    // --- Espuma: su luz ---
    // Difusa: la espuma mira casi hacia arriba aunque la ola se incline; algo de
    // luz la atraviesa y el resto es el cielo. La fina deja ver el agua.
    vec3 foam_normal = normalize(normal + vec3(0.0, 1.1, 0.0));
    float foam_diffuse = max(dot(foam_normal, sun_direction), 0.0) * (0.85 + 0.42 * lace.z) + 0.15 * toward_sun;
    float foam_open = 1.0;  // cuanto cielo ve
    if (churn > 0.004) {
        // El rodillo tiene volumen: bultos con su luz, y sombra en los huecos.
        vec3 lumps = vec3(0.0);
        if (behind < 1.0) lumps += (1.0 - behind) * churnRelief(froth, t, footprint, wave.size);
        if (behind > 0.0) lumps += behind * churnRelief(laid, t, footprint, wave.size);
        vec3 rough_normal = normalize(normalize(normal_up + vec3(0.0, 0.35, 0.0)) - vec3(lumps.x, 0.0, lumps.y) * 0.9);
        float lit = max(dot(rough_normal, sun_direction), 0.0) * mix(0.42, 1.0, lumps.z) + 0.10 * (0.4 + toward_sun);
        foam_diffuse = mix(foam_diffuse, lit, churn);
        foam_open = mix(1.0, mix(0.42, 1.0, lumps.z) * (0.70 + 0.30 * rough_normal.y), churn);
        // De cerca son burbujas, no nieve: grano de dos dedos.
        float fizz = textureLod(foam_map, (behind < 0.5 ? froth : laid) / 0.9, max(log2(footprint * 512.0 / 0.9), 0.0)).g;
        lace = mix(lace, vec4(1.0, clamp(0.36 + 0.50 * lumps.z + 0.30 * (0.62 - fizz), 0.0, 1.0), 0.0, 1.0), churn);
    }
    // `ambient` es el azul del cenit; a la espuma la alumbra el cielo entero, con su
    // horizonte y sus nubes, casi blanco (a la sombra de una barca salia azul claro).
    vec3 foam_ambient = voxel ? ambient : mix(ambient, vec3(dot(ambient, vec3(0.2126, 0.7152, 0.0722))), 0.65) * (1.0 - 0.5 * roof);
    vec3 foam_color = mix(vec3(0.60, 0.67, 0.68), vec3(0.87, 0.89, 0.895), smoothstep(0.0, 0.7, lace.y)) *
                      (sun_radiance * foam_diffuse * shadow + foam_ambient * (1.0 + 0.22 * lace.z) * foam_open);
    float foam_alpha = clamp(lace.x * 0.97, 0.0, 1.0);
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
    // El horizonte del cielo de verdad (un texel, justo encima): en el mip borroso
    // entra lo de debajo y el mar acababa en una raya mas oscura que el cielo.
    vec3 horizon_color = min(textureLod(environment_map, normalize(vec3(ray_direction.x, 0.012 * length(ray_direction.xz), ray_direction.z)), 0.0).rgb, vec3(30.0));
    float sun_alignment = max(dot(ray_direction, sun_direction), 0.0);
    fog_color += sun_radiance * pow(sun_alignment, 10.0) * 0.35 * smoothstep(-0.05, 0.1, sun_direction.y);
    // Muy lejos, el agua se funde con el horizonte (bruma del aire).
    fog = max(fog, 1.0 - exp(-surface_distance * 0.00012));
    // Cramion 3.0: con render.FogOnTransparents, la niebla de todo lo
    // transparente (el color de la de lo opaco), con la misma bruma lejana.
    if (transparentFogMode() > 0) {
        // La niebla que queda a kilometros tambien se ve a traves de ese aire: por
        // tramos (volumetric_froxels.comp hace lo mismo delante del cielo).
        fog = 0.0;
        if (transparent_fog.fog.w < 0.5) {
            float kept = 1.0;
            float haze = 0.0;
            float before = 0.0;
            for (int i = 1; i <= 4; ++i) {
                float reached = surface_distance * float(i * i) / 16.0;
                float through = 1.0 - transparentHeightFog(reached, ray_direction);
                float clear = exp(-0.5 * (before + reached) / kFogHaze);
                fog += (kept - through) * clear;
                haze += (kept - through) * (1.0 - clear);
                kept = through;
                before = reached;
            }
            haze += kept * (1.0 - exp(-surface_distance * 0.00012));
            float together = fog + haze;
            fog_color = together > 1.0e-5 ? (transparentFogSkyColor(ray_direction) * fog + horizon_color * haze) / together
                                          : horizon_color;
            fog = together;
        }
    }
    // Pipeline PSX: solo la niebla recta, como lo opaco.
    bool straight_fog = transparentFogStraight();
    if (straight_fog) {
        fog = transparentStraightFog(surface_distance);
        fog_color = transparentStraightColor(environment_map, ray_direction);
    }
    color = mix(color, fog_color, fog);
    // --- Perspectiva aerea (Luz fisica; aerial_perspective.glsl), como lo opaco ---
    if (lights.fog_range.z > 0.0 && !straight_fog) {
        vec3 air = aerialTransmittance(camera.position.y, surface_distance, ray_direction, lights.fog_range.z);
        vec3 air_light = min(textureLod(environment_map, aerialSkyDirection(ray_direction), 3.0).rgb, vec3(30.0));
        color = color * air + air_light * (1.0 - air);
    }

    // --- Luz volumetrica hasta la superficie ---
    // El mapa esta integrado hasta el fondo que hay detras del agua: se usa
    // solo el tramo camara -> superficie.
#ifndef CRAMION_COMPAT
    if (straight_fog) {
        // (Sin luz volumetrica.)
    } else if (transparentFogMode() >= 2 && transparent_fog.volumetric.x > 0.5) {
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

    // --- Las nubes que quedan delante (la camara por encima o dentro de ellas) ---
    vec4 clouds = transparentClouds(surface_distance, ray_direction);
    color = color * clouds.a + clouds.rgb;
    // --- Y el fuego y el humo de delante ---
    if (transparentFireNear(surface_distance)) {
        vec4 fire = transparentFireAt(screen_uv, surface_distance, ray_direction);
        color = color * fire.a + fire.rgb;
    }

    // Borde suave donde el agua toca el suelo (la espuma aguanta hasta la ultima lamina).
    float alpha = sky_behind ? 1.0 : clamp(vertical_depth / 0.06, 0.0, 1.0);
    alpha = max(alpha, foam_alpha * smoothstep(0.0, 0.012, vertical_depth));
    if (shore && !sky_behind) {
        // En la playa lo decide el grosor de la lamina en cada pixel, para todo por igual: color, reflejo y espuma. La
        // que no llega a un dedo la pinta la propia arena (water_wet.frag).
        alpha = lowest ? smoothstep(0.0, kShoreThick * 0.7, vertical_depth) : smoothstep(kShoreThin, kShoreThick, vertical_depth);
        // Sobre la arena el borde es el de la lamina, el mismo con el que la arena pinta la fina; no el de los triangulos.
        if (on_sand > 0.0) alpha = mix(alpha, smoothstep(kShoreThin, kShoreThick, sheet.over), on_sand);
        if (alpha < 0.004) discard;
    }
    if (push.mesh == 0u || river) {
        alpha *= 1.0 - handed;
        if (river) {
            // Dos tramos que se pisan: este aparece poco a poco encima del otro.
            if (b.extent.x > 0.5) alpha *= smoothstep(0.0, b.extent.x, v_uv.y);
            if (b.extent.y > 0.5) alpha *= smoothstep(0.0, b.extent.y, b.extent.w - v_uv.y);
        }
    }
    if (any(isnan(color))) color = vec3(0.0);
    out_color = vec4(min(color, vec3(kMaxRadiance)), alpha);
#ifndef CRAMION_COMPAT
    // Lo que lleva la corriente: la espuma del rio y el agua que cae de los bloques.
    vec3 before = v_before;
    float white = max(foam_alpha, churn);
    if (river && white > 0.25) before.xz -= river_dir * (river_speed * water.time_count.w);
    if (voxel && !voxel_top && v_slope > 0.5) before.y += 3.5 * water.time_count.w;
    // Con el agua clara y poca espuma, lo que se ve es el fondo: su movimiento ya esta escrito.
    float bottom_seen = sky_behind ? 0.0 : (1.0 - fresnel) * (1.0 - white) * dot(transmittance, vec3(0.3333));
    out_motion = vec4(waterVelocity(v_world_position, before), 0.0, alpha > 0.35 && bottom_seen < 0.5 ? 1.0 : 0.0);
#endif
}
