// Niebla comun de lo transparente (Cramion 3.0, render.FogOnTransparents):
// particulas, VFX, sprites, vidrio, .crshader transparentes y agua leen la
// misma niebla que lo opaco (lighting.frag): la de altura/distancia y, con
// los froxels, la luz volumetrica hasta el propio fragmento.
//
// Antes de incluirlo: #define TRANSPARENT_FOG_SET <n> (el set de
// TransparentFog, el ultimo del layout de la pasada). El set (TransparentFog.h):
//   binding 0  TransparentFogBuffer (GpuTransparentFog)
//   binding 1  irradiancia del cielo (los 9 coeficientes de IblProbe)
//   binding 2  volumen de froxels (no existe en el modo compatible)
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
    vec4 camera;      // xyz = posicion, w = modo (0 apagada, 1 analitica, 2 + froxels)
    vec4 fog;         // x = densidad, y = caida con la altura, z = altura base, w = 1 vista sin niebla
    vec4 sun;         // xyz = hacia el sol
    vec4 sun_halo;    // rgb = halo hacia el sol (ya por intensidad)
    vec4 night;       // rgb = minimo nocturno
    vec4 screen;      // xy = 1 / tamano de render, zw = tamano
    vec4 froxels;     // x = cerca, y = lejos, z = 1 / log(lejos / cerca), w = rebanadas
    vec4 volumetric;  // x = 1 si el volumen vale en esta vista
} transparent_fog;

layout(std140, set = TRANSPARENT_FOG_SET, binding = 1) uniform TransparentFogSky {
    vec4 coefficients[9];
} transparent_fog_sky;

#ifndef CRAMION_COMPAT
layout(set = TRANSPARENT_FOG_SET, binding = 2) uniform sampler3D transparent_fog_froxels;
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

// Fraccion de niebla analitica a `distance_to_point` por `ray_direction`: la
// formula estable de heightFog (lighting.frag).
float transparentHeightFog(float distance_to_point, vec3 ray_direction) {
    float density = transparent_fog.fog.x;
    if (density <= 0.0) return 0.0;
    float falloff = transparent_fog.fog.y;
    float b = falloff * ray_direction.y;
    float a0 = -(transparent_fog.camera.y - transparent_fog.fog.z) * falloff;
    float a1 = a0 - b * distance_to_point;
    float a_max = max(a0, a1);
    float optical = abs(b) > 0.0001
        ? density * exp(min(a_max, 80.0)) * (1.0 - exp(min(a0, a1) - a_max)) / abs(b)
        : density * exp(min(a0, 80.0)) * distance_to_point;
    return clamp(1.0 - exp(-max(optical, 0.0)), 0.0, 1.0);
}

// Color de la niebla hacia `ray_direction`: la luz media del cielo (como lo
// opaco), el halo hacia el sol y el minimo nocturno.
vec3 transparentFogSkyColor(vec3 ray_direction) {
    vec3 color = max(transparent_fog_sky.coefficients[0].rgb * 0.282095, vec3(0.0));
    float sun_alignment = max(dot(ray_direction, transparent_fog.sun.xyz), 0.0);
    color += transparent_fog.sun_halo.rgb * pow(sun_alignment, 10.0);
    color += transparent_fog.night.rgb;
    return min(color, vec3(30.0));
}

#ifndef CRAMION_COMPAT
// Luz volumetrica de la camara hasta `distance_to_point` (rgb = dispersada,
// a = transmitancia). Cada texel guarda la integral hasta el borde lejano de
// su rebanada; antes del primero se acerca a "nada" en linea recta.
vec4 transparentFroxels(float distance_to_point, vec2 screen_uv) {
    float near = transparent_fog.froxels.x;
    float inv_log_range = transparent_fog.froxels.z;
    float slices = transparent_fog.froxels.w;
    float u = log(max(distance_to_point, 1e-4) / near) * inv_log_range * slices;
    if (u <= 1.0) {
        vec4 first = textureLod(transparent_fog_froxels, vec3(screen_uv, 0.5 / slices), 0.0);
        float first_far = near * exp(1.0 / max(inv_log_range * slices, 1e-4));
        float f = clamp(distance_to_point / first_far, 0.0, 1.0);
        return vec4(first.rgb * f, mix(1.0, first.a, f));
    }
    return textureLod(transparent_fog_froxels, vec3(screen_uv, (min(u, slices) - 0.5) / slices), 0.0);
}
#endif

// T y S hasta `world_position`: rgb = S (luz de la niebla), a = T. Primero la
// niebla analitica y despues la volumetrica, como lighting.frag.
vec4 transparentFogTerms(vec3 world_position) {
    vec4 terms = vec4(0.0, 0.0, 0.0, 1.0);
    // Modo 0 o vistas del editor sin luz (Unlit, Wireframe): nada.
    if (transparentFogMode() <= 0 || transparent_fog.fog.w > 0.5) return terms;
    vec3 to_point = world_position - transparent_fog.camera.xyz;
    float distance_to_point = length(to_point);
    if (!(distance_to_point > 1e-4)) return terms;
    vec3 ray_direction = to_point / distance_to_point;
    float fog = transparentHeightFog(distance_to_point, ray_direction);
    if (fog > 0.0) terms = vec4(transparentFogSkyColor(ray_direction) * fog, 1.0 - fog);
#ifndef CRAMION_COMPAT
    if (transparentFogMode() >= 2 && transparent_fog.volumetric.x > 0.5) {
        vec4 volume = transparentFroxels(distance_to_point, gl_FragCoord.xy * transparent_fog.screen.xy);
        terms = vec4(terms.rgb * volume.a + volume.rgb, terms.a * volume.a);
    }
#endif
    return terms;
}

// rgb' = rgb * T + S * coverage (ver arriba).
vec3 fogTransparentAt(vec3 color, float coverage, vec3 world_position) {
    vec4 terms = transparentFogTerms(world_position);
    return color * terms.a + terms.rgb * clamp(coverage, 0.0, 1.0);
}

// Igual, con el punto del fragmento (particulas, sprites, VFX).
vec3 fogTransparent(vec3 color, float coverage) {
    if (transparentFogMode() <= 0) return color;
    return fogTransparentAt(color, coverage, transparentFogWorldPosition());
}
