// Niebla comun de lo transparente (Cramion 3.0, render.FogOnTransparents):
// particulas, VFX, sprites, vidrio, .crshader transparentes y agua leen la
// misma niebla que lo opaco (lighting.frag): la de altura/distancia y, con
// los froxels, la luz volumetrica hasta el propio fragmento.
//
// Antes de incluirlo: #define TRANSPARENT_FOG_SET <n> (el set de
// TransparentFog, el ultimo del layout de la pasada). El set (TransparentFog.h):
//   binding 0  TransparentFogBuffer (GpuTransparentFog)
//   binding 1  irradiancia del cielo (los 9 coeficientes de IblProbe)
//   binding 2  volumen del aire (AirVolume.h; no existe en el modo compatible)
//   binding 3  nubes volumetricas de la vista (cloud_layer.glsl)
//   binding 4  sombra de las nubes (cloudSunlight; tampoco en el compatible)
//
// Mezcla. Con T (transmitancia) y S (luz que pone la niebla) entre la camara
// y el fragmento, lo que se ve es destino' = (color * T + S) * a + destino *
// (1 - a) en la mezcla alfa: el destino ya lleva la niebla de delante. En
// general, rgb' = rgb * T + S * coverage, con coverage = cuanto tapa lo de
// detras: 1 en la mezcla alfa, 0 en la aditiva (solo se apaga), el alfa en
// la premultiplicada y 1 - a en el vidrio (ONE, SRC_ALPHA).

#ifndef TRANSPARENT_FOG_SET
#error "transparent_fog_common.glsl: falta TRANSPARENT_FOG_SET"
#endif

layout(std140, set = TRANSPARENT_FOG_SET, binding = 0) uniform TransparentFogBuffer {
    mat4 inverse_view_projection;  // del frame (con jitter): el punto del fragmento
    vec4 camera;      // xyz = posicion, w = modo (0 apagada, 1 analitica, 2 + volumen del aire)
    vec4 fog;         // x = densidad, y = caida con la altura, z = altura base, w = 1 vista sin niebla
    vec4 sun;         // xyz = hacia el sol, w = desde donde se acumula la niebla (m)
    vec4 sun_halo;    // rgb = halo hacia el sol (ya por intensidad), w = hasta donde (m)
    vec4 night;       // rgb = minimo nocturno
    vec4 screen;      // xy = 1 / tamano de render, zw = tamano
    vec4 froxels;     // x = alcance del volumen (m), y = rebanadas, z = 1 si lleva la niebla por altura
    // x = 1 si el volumen vale en esta vista. Nubes: y = 0 no hay, si no lo mas
    // cerca que puede haber una (m) + 1; zw = jitter del TAA en uv.
    vec4 volumetric;
    vec4 tint;        // rgb = color de la niebla (lineal), w = cuanto tapa las nubes de arriba (fog_sky)
    vec4 forward;     // xyz = hacia donde mira la camara, w = 1 ortografica
} transparent_fog;

layout(std140, set = TRANSPARENT_FOG_SET, binding = 1) uniform TransparentFogSky {
    vec4 coefficients[9];
} transparent_fog_sky;

layout(set = TRANSPARENT_FOG_SET, binding = 3) uniform sampler2DArray transparent_fog_clouds;
#include "cloud_layer.glsl"
#ifndef CRAMION_COMPAT
layout(set = TRANSPARENT_FOG_SET, binding = 2) uniform sampler3D transparent_fog_froxels;
layout(set = TRANSPARENT_FOG_SET, binding = 4) uniform sampler2DArray transparent_fog_cloud_shadow;
// El mismo volumen y la misma lectura que lo opaco (lighting.frag).
#include "air_volume.glsl"
#endif

// 0 = como antes (cada pasada con lo suyo), 1 = analitica, 2 = + froxels.
int transparentFogMode() {
    return int(transparent_fog.camera.w + 0.5);
}

// El punto del mundo del fragmento (su profundidad, la matriz del frame).
vec3 transparentFogWorldPosition() {
    vec2 ndc = gl_FragCoord.xy * transparent_fog.screen.xy * 2.0 - 1.0;
    vec4 world = transparent_fog.inverse_view_projection * vec4(ndc, gl_FragCoord.z, 1.0);
    return world.xyz / world.w;
}

// 1 si la niebla por altura va en el volumen del aire en esta vista: la
// formula solo pone lo de mas alla de su alcance.
bool transparentFogInVolume() {
#ifdef CRAMION_COMPAT
    return false;
#else
    return transparentFogMode() >= 2 && transparent_fog.volumetric.x > 0.5 && transparent_fog.froxels.z > 0.5;
#endif
}

// Fraccion de niebla analitica a `distance_to_point` por `ray_direction`: la
// formula estable de heightFog (lighting.frag), en el tramo [desde, hasta].
float transparentHeightFog(float distance_to_point, vec3 ray_direction) {
    float density = transparent_fog.fog.x;
    if (density <= 0.0) return 0.0;
    float from = transparentFogInVolume() ? max(transparent_fog.sun.w, transparent_fog.froxels.x) : transparent_fog.sun.w;
    float t0 = clamp(from, 0.0, distance_to_point);
    float span = min(distance_to_point, max(transparent_fog.sun_halo.w, t0)) - t0;
    if (span <= 0.0) return 0.0;
    float falloff = transparent_fog.fog.y;
    float b = falloff * ray_direction.y;
    float a0 = -(transparent_fog.camera.y + ray_direction.y * t0 - transparent_fog.fog.z) * falloff;
    float a1 = a0 - b * span;
    float a_max = max(a0, a1);
    float optical = abs(b) > 0.0001
        ? density * exp(min(a_max, 80.0)) * (1.0 - exp(min(a0, a1) - a_max)) / abs(b)
        : density * exp(min(a0, 80.0)) * span;
    return clamp(1.0 - exp(-max(optical, 0.0)), 0.0, 1.0);
}

// Color de la niebla hacia `ray_direction`: la luz media del cielo (como lo
// opaco), el halo hacia el sol y el minimo nocturno. Con el volumen del aire,
// el que deja el para mas alla de su alcance.
vec3 transparentFogSkyColor(vec3 ray_direction) {
#ifndef CRAMION_COMPAT
    if (transparentFogInVolume()) {
        return airFar(transparent_fog_froxels, gl_FragCoord.xy * transparent_fog.screen.xy);
    }
#endif
    vec3 color = max(transparent_fog_sky.coefficients[0].rgb * 0.282095, vec3(0.0));
    float sun_alignment = max(dot(ray_direction, transparent_fog.sun.xyz), 0.0);
    color += transparent_fog.sun_halo.rgb * pow(sun_alignment, 10.0);
    color += transparent_fog.night.rgb;
    return min(color * transparent_fog.tint.rgb, vec3(30.0));
}

#ifndef CRAMION_COMPAT
// El aire de la camara hasta `distance_to_point` (rgb = luz dispersada, a =
// transmitancia), en el pixel `screen_uv` (0..1).
vec4 transparentFroxels(float distance_to_point, vec2 screen_uv) {
    return airUntil(transparent_fog_froxels, screen_uv, distance_to_point, transparent_fog.froxels.x,
                    transparent_fog.froxels.y);
}
#endif

// Las nubes volumetricas que quedan delante del fragmento, a
// `distance_to_point` m, con el aire que hay hasta ellas: rgb = la luz que
// ponen, a = lo que dejan ver. Van encima de todo el aire del fragmento.
vec4 transparentClouds(float distance_to_point, vec3 ray_direction) {
    float nearest = transparent_fog.volumetric.y - 1.0;
    if (nearest >= 0.0 && distance_to_point > nearest && transparent_fog.fog.w < 0.5) {
        vec2 screen_uv = gl_FragCoord.xy * transparent_fog.screen.xy;
        float mean;
        vec4 clouds = cloudLayer(transparent_fog_clouds, screen_uv - transparent_fog.volumetric.zw, distance_to_point, mean);
#ifndef CRAMION_COMPAT
        if (clouds.a < 0.999 && transparentFogMode() >= 2 && transparent_fog.volumetric.x > 0.5) {
            bool carries_fog = transparent_fog.froxels.z > 0.5;
            float beyond = carries_fog && mean > transparent_fog.froxels.x ? transparentHeightFog(mean, ray_direction) : 0.0;
            vec4 air = airBefore(transparent_fog_froxels, screen_uv, mean, transparent_fog.froxels.x,
                                 transparent_fog.froxels.y, beyond);
            if (carries_fog) air = airOverhead(air, ray_direction.y, transparent_fog.tint.w);
            clouds.rgb = clouds.rgb * air.a + air.rgb * (1.0 - clouds.a);
        }
#endif
        return clouds;
    }
    return vec4(0.0, 0.0, 0.0, 1.0);
}

// T y S hasta `world_position`: rgb = S (luz de la niebla), a = T. Primero la
// niebla analitica, luego la volumetrica y encima las nubes, como lighting.frag.
vec4 transparentFogTerms(vec3 world_position) {
    vec4 terms = vec4(0.0, 0.0, 0.0, 1.0);
    // Vistas del editor sin luz (Unlit, Wireframe): nada.
    if (transparent_fog.fog.w > 0.5) return terms;
    // Modo 0: sin niebla (las nubes si tapan).
    vec3 to_point = world_position - transparent_fog.camera.xyz;
    float distance_to_point = length(to_point);
    if (!(distance_to_point > 1e-4)) return terms;
    vec3 ray_direction = to_point / distance_to_point;
    if (transparentFogMode() <= 0) return transparentClouds(distance_to_point, ray_direction);
    float fog = transparentHeightFog(distance_to_point, ray_direction);
    if (fog > 0.0) terms = vec4(transparentFogSkyColor(ray_direction) * fog, 1.0 - fog);
#ifndef CRAMION_COMPAT
    if (transparentFogMode() >= 2 && transparent_fog.volumetric.x > 0.5) {
        // (Con camara ortografica los rayos son paralelos: la profundidad.)
        float along = transparent_fog.forward.w > 0.5 ? dot(to_point, transparent_fog.forward.xyz) : distance_to_point;
        vec4 volume = transparentFroxels(along, gl_FragCoord.xy * transparent_fog.screen.xy);
        terms = vec4(terms.rgb * volume.a + volume.rgb, terms.a * volume.a);
    }
#endif
    vec4 clouds = transparentClouds(distance_to_point, ray_direction);
    return vec4(terms.rgb * clouds.a + clouds.rgb, terms.a * clouds.a);
}

// rgb' = rgb * T + S * coverage (ver arriba).
vec3 fogTransparentAt(vec3 color, float coverage, vec3 world_position) {
    vec4 terms = transparentFogTerms(world_position);
    return color * terms.a + terms.rgb * clamp(coverage, 0.0, 1.0);
}

// Igual, con el punto del fragmento (particulas, sprites, VFX).
vec3 fogTransparent(vec3 color, float coverage) {
    if (transparentFogMode() <= 0 && transparent_fog.volumetric.y <= 0.0) return color;
    return fogTransparentAt(color, coverage, transparentFogWorldPosition());
}
