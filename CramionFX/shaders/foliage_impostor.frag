#version 450
#extension GL_GOOGLE_include_directive : require
#ifndef CRAMION_COMPAT
#extension GL_EXT_demote_to_helper_invocation : require
#endif

// Los arboles lejanos en el G-buffer: su impostor (FoliageImpostors) en vez de su malla.
//
// El atlas guarda cada arbol desde doce rumbos y tres alturas, con su color, su normal, su
// oclusion, su translucidez y a que distancia esta cada hoja. Cada pixel toma una vista (las
// dos mas cercanas se reparten los pixeles mientras cambian) y sigue su rayo hasta la copa:
// el punto sale donde esta de verdad y con el la profundidad, asi que recibe la luz, las
// sombras (tambien la que se hace a si mismo), la niebla y los reflejos como su malla.
// Encima va lo que cambia de un arbol a otro, igual que en foliage_fragment.glsl.

layout(set = 0, binding = 0) uniform CameraBuffer {
    mat4 view;
    mat4 projection;
    mat4 view_projection;
    mat4 inverse_view_projection;
    vec4 position;
    mat4 unjittered_view_projection;
    mat4 previous_view_projection;
    vec4 jitter;
    uvec4 motion;
} camera;

layout(set = 2, binding = 1) uniform sampler2DArray impostor_color;   // rgb color (sRGB), a cuanto tapa
layout(set = 2, binding = 2) uniform sampler2DArray impostor_normal;  // octaedrica, en los ejes de su vista
layout(set = 2, binding = 3) uniform sampler2DArray impostor_light;   // r oclusion, g translucidez
layout(set = 2, binding = 4) uniform sampler2DArray impostor_depth;   // r hacia quien mira (0.5 = el centro), g hoja

layout(push_constant) uniform FoliagePush {
    mat4 light_view_projection;
    vec4 params;  // x segundos, y sombra (0/1), z viento, w segundos del frame anterior
    vec4 offset;  // xyz origen flotante, w alfa con ruido en las hojas (0/1)
    vec4 sun;     // xyz hacia el sol (mundo), w distancia de las sombras (0 = sin sombras)
    vec4 look;    // x arboles realistas (0/1)
} push;

layout(location = 0) in vec3 v_from;
layout(location = 1) in vec3 v_ray;
layout(location = 2) in vec2 v_tile;
layout(location = 3) flat in vec4 v_center;  // xyz centro (mundo), w giro
layout(location = 4) flat in vec4 v_size;    // x radio, y media altura, z hueco del atlas, w del pie al centro
layout(location = 5) flat in vec4 v_sway;    // xy cuanto se inclina la punta (m), zw en el frame anterior
layout(location = 6) flat in vec4 v_look;    // x rumbo, y altura (en pasos), z cambio de nivel, w numero al azar
layout(location = 7) flat in vec4 v_tint;    // rgb hojas, a corteza

// El rectangulo va por delante del arbol: la profundidad solo puede crecer, y la
// tarjeta grafica descarta antes de llegar aqui lo que ya esta tapado.
layout(depth_greater) out float gl_FragDepth;

#include "gbuffer_surface.glsl"
#include "foliage_noise.glsl"
#include "foliage_impostor_common.glsl"

// La vista que le toca a este pixel, y donde cae en el atlas.
ImpostorView g_view;
vec3 g_cell;  // columna, fila y capa

// El punto `uv` (0..1) de su recuadro, sin que en ese nivel entre nada del de al lado.
vec3 atlasAt(vec2 uv, float lod) {
    vec2 half_texel = 0.5 * exp2(ceil(lod)) / kImpostorTile;
    return vec3((g_cell.xy + clamp(uv, half_texel, 1.0 - half_texel)) / vec2(float(kImpostorYaws), float(kImpostorLayerRows)),
                g_cell.z);
}

float depthAt(vec2 uv, float lod) {
    return (textureLod(impostor_depth, atlasAt(uv, lod), lod).r * 2.0 - 1.0) * g_view.reach;
}

vec2 tileAt(vec3 p) {
    return vec2(dot(p, g_view.right), -dot(p, g_view.up)) / g_view.extent * 0.5 + 0.5;
}

// Cuanto se inclina el arbol a esa altura (0 el pie, 1 la punta): windAt de TreeRealistic.
float bendAt(float y) {
    return pow(clamp((y + v_size.w) / (v_size.y + v_size.w), 0.0, 1.0), 1.7);
}

void main() {
    vec2 noise_pixel = gl_FragCoord.xy + camera.jitter.xy * 4096.0;
    // Que nivel del atlas: con TAA o DLSS, medio mas fino (cada pixel junta varios frames).
    vec2 across = dFdx(v_tile) * kImpostorTile;
    vec2 down = dFdy(v_tile) * kImpostorTile;
    float footprint = 0.5 * log2(max(max(dot(across, across), dot(down, down)), 1e-8));
    float lod = clamp(footprint - (push.offset.w > 0.5 ? 1.0 : 0.0), 0.0, float(kImpostorMips - 1));
    if (kPsx) lod = psx.texels.z > 0.5 ? clamp(floor(footprint + psx.texels.w), 0.0, float(kImpostorMips - 1)) : 0.0;

    // La vista: la mas cercana y, a mitad de camino entre dos, unos pixeles cada una.
    vec2 pick = vec2(0.5);
    if (!kPsx) {
        pick = mix(vec2(0.42), vec2(0.58),
                   vec2(interleavedNoise(noise_pixel + vec2(71.0, 13.0)), interleavedNoise(noise_pixel + vec2(11.0, 47.0))));
    }
    float column = floor(v_look.x) + step(pick.x, fract(v_look.x));
    float row = min(floor(v_look.y) + step(pick.y, fract(v_look.y)), float(kImpostorRows - 1));
    g_view = impostorView(column * kImpostorYawStep - v_center.w, row * kImpostorRowStep, v_size.x, v_size.y);
    g_cell = impostorCell(v_size.z, column, row);

    // El rayo contra el arbol quieto (el viento, al reves) y sus planos de cara a la vista:
    // primero el del centro y luego el de la copa que sale alli. Con la profundidad a
    // grandes rasgos: la de una hoja y la del hueco de al lado se llevan metros, y con la
    // fina el dibujo se retorcia.
    vec3 from = v_from;
    from.xz -= v_sway.xy * bendAt(from.y);
    float along = min(dot(v_ray, g_view.toward), -0.2 * length(v_ray));
    vec3 per_metre = v_ray / along;
    vec3 middle = from - per_metre * dot(from, g_view.toward);
    vec2 uv_middle = tileAt(middle);
    vec2 uv_metre = tileAt(middle + per_metre) - uv_middle;
    float depth = depthAt(uv_middle, float(kImpostorMips - 1));
    vec2 uv = uv_middle + uv_metre * depth;
    if (kPsx) uv = (floor(uv * kImpostorTile * exp2(-lod)) + 0.5) / (kImpostorTile * exp2(-lod));  // un texel, sin filtrar
    vec3 at = atlasAt(uv, lod);
    vec4 texel = textureLod(impostor_color, at, lod);
    vec2 depth_leaf = textureLod(impostor_depth, at, lod).rg;
    depth = (depth_leaf.r * 2.0 - 1.0) * g_view.reach;
    bool leaf = depth_leaf.g > 0.5;

    // Cuanto tapa la copa en este pixel, con ruido (el TAA lo funde); cada arbol con el
    // suyo: si no, donde no pasa uno no pasa ninguno de los que tiene detras.
    vec3 rest = middle + per_metre * depth;  // el punto, con el arbol quieto
    float metres = 2.0 * v_size.x / kImpostorTile.x * exp2(footprint);  // lo que mide un pixel
    float alpha_cut;
    if (kPsx) {
        alpha_cut = 0.45;
    } else if (push.offset.w > 0.5) {
        alpha_cut = mix(0.25, 0.75, fract(interleavedNoise(noise_pixel) + v_look.w * 43.7));
    } else {
        alpha_cut = mix(0.35, 0.65, hash21(floor(uv * kImpostorTile * exp2(-floor(lod))) + v_look.w * 91.7));
    }
    bool cut_out = texel.a < alpha_cut || any(greaterThan(abs(uv - 0.5), vec2(0.5)));
    // Al llegar desde la malla lejana, los dos se reparten los pixeles (foliage_fragment.glsl).
    if (v_look.z != 0.0) {
        float share = kPsx ? 0.5 : interleavedNoise(noise_pixel + vec2(31.0, 7.0));
        cut_out = cut_out || (v_look.z > 0.0 ? share < v_look.z : share >= -v_look.z);
    }
#ifndef CRAMION_COMPAT
    if (cut_out) demote;
#endif

    vec3 now = v_center.xyz + rest;
    vec3 before = now;
    float bend = bendAt(rest.y);
    now.xz += v_sway.xy * bend;
    before.xz += v_sway.zw * bend;
    vec4 clip = camera.view_projection * vec4(now, 1.0);
    gl_FragDepth = max(clip.z / clip.w, gl_FragCoord.z);

    vec3 packed_normal = impostorDecodeNormal(textureLod(impostor_normal, at, lod).rg);
    vec3 n = normalize(g_view.right * packed_normal.x + g_view.up * packed_normal.y + g_view.toward * packed_normal.z);
    vec2 light = textureLod(impostor_light, at, lod).rg;
    float occlusion = light.r;
    vec3 albedo = texel.rgb * (leaf ? v_tint.rgb : vec3(v_tint.a));

    if (kPsx) {
        float sun = dot(n, psx.sun.xyz);
        surface_psx_light = vec4(0.0, 0.0, 0.0, max(sun, 0.0) + (leaf ? 0.45 * max(-sun, 0.0) : 0.0));
        if (leaf) surface_sun_shadow = mix(1.0, mix(occlusion, 1.0, smoothstep(-0.2, 0.7, dot(n, push.sun.xyz))), 0.6);
        writeSurface(vec4(clamp(albedo, 0.0, 1.0), 1.0), n, n, vec3(0.0, 0.0, 1.0), n, 0.0, 1.0, mix(0.45, 1.0, occlusion),
                     vec3(0.0), 0.0, now);
        out_velocity = vec2(0.0);
        if (cut_out) discard;
        return;
    }

    vec3 normal = n;
    float roughness = 0.85;
    float reflectance = 0.03;
    if (leaf) {
        // Lo que un arbol no comparte con los demas (foliage_fragment.glsl): las manchas de
        // su copa y el grano de sus hojas, en casillas de dos pixeles pegadas a el.
        float size = log2(max(metres * 2.0, 0.02));
        float step_down = floor(size);
        uint card = uint(v_look.w * 65535.0);
        vec3 grain = mix(cellNoise(ivec3(floor(rest * exp2(-step_down))), card),
                         cellNoise(ivec3(floor(rest * exp2(-step_down - 1.0))), card + 7919u), size - step_down);
        float patch_noise = valueNoise(now.xz * 0.6 + now.y * 0.4);
        albedo *= mix(vec3(0.95, 0.97, 1.01), vec3(1.05, 1.03, 0.96), patch_noise);
        albedo = mix(vec3(dot(albedo, vec3(0.2126, 0.7152, 0.0722))), albedo, 0.86);
        albedo *= 1.0 + grain.y * 0.20;
        normal = normalize(n + grain * 0.75);
        // La sombra de la copa sobre si misma, donde ya no llegan los mapas.
        float sun_fade = push.sun.w > 0.0 ? 0.15 + 0.85 * smoothstep(0.5 * push.sun.w, push.sun.w, length(camera.position.xyz - now)) : 1.0;
        float crown_sun = mix(occlusion, 1.0, smoothstep(-0.2, 0.7, dot(n, push.sun.xyz)));
        float shadow_noise = interleavedNoise(noise_pixel + vec2(17.0, 59.0));
        surface_sun_shadow = clamp(mix(1.0, crown_sun, 0.85 * sun_fade) + (shadow_noise - 0.5) / 7.0, 0.0, 1.0);
        surface_shading = vec4(3.0 / 255.0, 0.25, light.g, 15.0 / 255.0);
        reflectance = 0.0135 * mix(0.3, 1.0, occlusion);
        roughness = 0.93;
        occlusion *= 1.0 - 0.42 * abs(grain.x);
    }
    writeSurface(vec4(clamp(albedo, 0.0, 1.0), 1.0), n, normal, vec3(0.0, 0.0, 1.0), n, 0.0, roughness, occlusion, vec3(0.0),
                 reflectance, now);
    writeVelocity(camera.unjittered_view_projection * vec4(now, 1.0), camera.previous_view_projection * vec4(before, 1.0));
#ifdef CRAMION_COMPAT
    if (cut_out) discard;
#endif
}
