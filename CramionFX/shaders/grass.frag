#version 450
#extension GL_GOOGLE_include_directive : require

// Hierba en el G-buffer. Para que el prado se lea como un campo de hojas (una
// superficie de hebras) y no como tiras de papel:
//   - Normal: la cara de la hoja vuelta hacia la camara (sin suponer el
//     sentido de los triangulos), doblada por el nervio y con sus venas. Lejos
//     y cerca de la raiz se inclina hacia la del suelo: el campo entero se ve
//     como una sola superficie, y una ladera responde al sol como ladera.
//   - Auto-sombra del sol y oclusion dentro del cesped, analiticas (la hierba
//     no esta en el mapa de sombras): cuanto cesped hay entre el punto y el
//     sol o el cielo (extincion de grass.sun.w).
//   - Modelo de sombreado 7 (hierba, disney_brdf.glsl): difuso envolvente,
//     brillo de hebra a lo largo de la hoja y translucidez de hoja fina (a
//     contraluz se ilumina, como la de verdad).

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

#define GRASS_SET 1
#include "grass_common.glsl"

layout(location = 0) in vec4 v_position;
layout(location = 1) in vec4 v_normal;
layout(location = 2) in vec4 v_color;
layout(location = 3) in vec4 v_across;
layout(location = 4) in vec4 v_strand;
layout(location = 5) in vec4 v_current_clip;
layout(location = 6) in vec4 v_previous_clip;
layout(location = 7) flat in vec4 v_blade;

#include "gbuffer_surface.glsl"
const float kPi = 3.14159265;
#include "disney_brdf.glsl"  // solo shadingEncodeAngle

// Pipeline PSX (psx_common.glsl): el color de la brizna con la luz del suelo.
void psxSurface() {
    vec3 ground = vec3(v_blade.x, 0.0, v_blade.y);
    ground.y = sqrt(max(1.0 - dot(ground.xz, ground.xz), 0.05));
    ground = normalize(ground);
    surface_psx_light = v_current_clip;
    writeSurface(vec4(v_color.rgb, 1.0), ground, ground, vec3(0.0, 0.0, 1.0), ground, 0.0, 1.0,
                 mix(0.55, 1.0, clamp(v_position.w, 0.0, 1.0)), vec3(0.0), 0.0, v_position.xyz);
    writeVelocity(v_current_clip, v_previous_clip);
}

void main() {
    if (kPsx) {
        psxSurface();
        return;
    }
    vec3 world_position = v_position.xyz;
    float t = v_position.w;
    float side = clamp(v_normal.w, -1.0, 1.0);
    float hidden = clamp(v_across.w, 0.0, 1.0);
    float view_distance = distance(camera.position.xyz, world_position);
    float above = v_strand.w;
    uint kind = uint(v_blade.z);
    float lit = fract(v_blade.z) * (1.5 / 0.9);
    // Las venas y el grano solo mientras caben en un pixel.
    float detail = 1.0 - smoothstep(0.25, 0.8, fwidth(side));

    // --- Normal ---
    // Primero la cara que se ve (hacia la camara), luego el redondeo: asi el
    // "hacia arriba" y el nervio son los mismos por las dos caras.
    vec3 to_camera = normalize(camera.position.xyz - world_position);
    vec3 face = normalize(v_normal.xyz);
    if (dot(face, to_camera) < 0.0) face = -face;
    vec3 across = dot(v_across.xyz, v_across.xyz) > 1e-8 ? normalize(v_across.xyz) : vec3(1.0, 0.0, 0.0);
    vec3 ground = vec3(v_blade.x, 0.0, v_blade.y);
    ground.y = sqrt(max(1.0 - dot(ground.xz, ground.xz), 0.05));
    ground = normalize(ground);
    float veins = sin(side * 17.0 + v_blade.w * 9.0) * detail;
    float fold = side * (kind == kBladeSpike ? 0.9 : 0.55) + veins * 0.09;
    vec3 n = normalize(face + across * fold + ground * 0.3);
    // El campo se lee como una sola superficie: hacia la normal del suelo con
    // la distancia y cerca de la raiz.
    float settle = mix(0.45, 0.92, smoothstep(1.5, 12.0, view_distance)) * mix(1.0, 0.92, t);
#ifdef CRAMION_COMPAT
    // Sin el modelo de la hierba (no se guarda) una hoja de espaldas al sol se
    // queda negra: manda la normal del campo.
    settle = max(settle, 0.8);
#endif
    n = normalize(mix(n, ground, settle));

    // --- Auto-sombra del sol y oclusion dentro del cesped ---
    // Cuanto cesped queda por encima de este punto (m) y lo que deja pasar:
    // hacia el sol, mas cuanto mas bajo esta el sol (atraviesa mas hierba).
    float sigma = grass.sun.w;
    float depth_in = v_color.w;
    float occlusion = grassSky(sigma, depth_in);
    float sun_t = grassSunlight(sigma, depth_in, grass.sun.y);
    // Huecos de luz: en unos sitios el sol entra mas hondo que en otros (rayas
    // en la direccion del sol, como las que deja un tallo sobre los demas).
    vec2 sun_dir = grass.sun.xz / max(length(grass.sun.xz), 1e-3);
    bool coarse = grass.plant_info.z > 0;  // calidad baja: sin el grano fino
    float gap = 0.5;
    if (!coarse && view_distance < 30.0) {
        vec2 gap_uv = vec2(dot(world_position.xz, vec2(-sun_dir.y, sun_dir.x)) * 42.0,
                           dot(world_position.xz, sun_dir) * 5.0 + above * 6.0);
        gap = mix(0.5, grassNoise(gap_uv), 1.0 - smoothstep(8.0, 30.0, view_distance));
    }
    float same_side = dot(to_camera, grass.sun.xyz);
    float mu_v = max(dot(to_camera, ground), 0.03);
    // A contraluz, algo mas y del color de la hoja que atraviesa (con el doble, el
    // prado de cerca salia blanquecino, y mas claro que el de lejos).
    float through = smoothstep(0.1, 0.8, -same_side);
    float tips = grassTips(same_side) * mix(1.0, 1.3, through);
    sun_t = tips * pow(sun_t, mix(0.3, 1.7, gap) * (1.0 - 0.7 * mu_v)) *
            mix(lit, 1.0, 0.35 * smoothstep(0.55, 1.0, t));
    // Lo que taparia la hierba que no se pinta: la luz media del prado.
    float mu_s = max(dot(grass.sun.xyz, ground), 0.05);
    vec2 mean_light = sigma > 0.0 ? grassMeanLight(mu_s, mu_v, same_side) : vec2(1.0);
    // (Lejos cada brizna hace de un manojo: unos al sol y otros en sombra.)
    float bunch = 1.0 + (fract(v_blade.w * 7.31 + v_blade.z * 3.7 + v_blade.x * 91.0) - 0.5) * 0.9 * (0.3 + 0.7 * t);
    // (Con la calidad baja hay pocas y el suelo de al lado ya es prado: con el
    // pie en sombra parecian palitos negros.)
    float average = coarse ? mix(0.65, 1.0, hidden) : hidden;
    sun_t = mix(sun_t, mean_light.x * lit * bunch, average);
    occlusion = mix(occlusion, mean_light.y * mix(1.0, bunch, 0.4), average);
#ifdef CRAMION_COMPAT
    sun_t *= 1.25;  // (lo que atraviesa la hoja)
#endif

    // --- Color: el nervio mas claro, los bordes mas oscuros, venas finas y
    // alguna mancha a lo largo ---
    float s = abs(side);
    vec3 color = v_color.rgb * 0.95;
    if (kind == kBladeSpike) {
        // El grano: filas de granos al tresbolillo.
        float head = smoothstep(0.78, 0.83, t);
        float row = t * 78.0;
        float col = (side * 0.5 + 0.5) * 3.0 + fract(floor(row) * 0.5);
        vec2 grain = vec2(fract(col) - 0.5, fract(row) - 0.45);
        color *= mix(1.0, 0.62 + 0.62 * (1.0 - smoothstep(0.2, 0.65, length(grain))), head * detail);
        color *= mix(1.0, 0.9, s * s);
    } else {
        float rib = 1.0 - smoothstep(0.04, 0.17, s);
        color *= mix(1.05, 0.84, s * s) * (1.0 + (0.12 * rib + 0.045 * veins) * detail);
        if (!coarse) color *= 0.93 + 0.14 * grassNoise(vec2(t * 9.0 + v_blade.w * 40.0, side * 1.5 + v_blade.w * 11.0));
    }
    color *= mix(vec3(1.0), vec3(1.0, 1.03, 0.82), through * t * min(sun_t / tips, 1.0));
    surface_sun_shadow = grassStoredSun(sun_t, color);

    // --- Modelo 7 (hierba): g = translucidez, b = direccion de la hebra,
    // a = brillo (0 ancho, 1 concentrado). La hebra es la subida de la hoja
    // sobre el plano de la normal; se guarda la tangente T = S x n para que
    // decodeShading devuelva bitangent = n x T = S.
    vec3 strand = v_strand.xyz - n * dot(n, v_strand.xyz);
    strand = dot(strand, strand) > 1e-8 ? normalize(strand) : normalize(cross(across, n) + vec3(0.0, 1e-4, 0.0));
    float translucency = mix(0.6, 0.95, t) * mix(0.3, 1.0, min(sun_t / tips, 1.0));
    if (kind == kBladeSpike) translucency *= 0.6;
    float shine = mix(0.2, 0.45, t) * (kind == kBladeGrass ? 1.0 : 0.6);
    surface_shading = vec4(7.0 / 255.0, translucency, shadingEncodeAngle(n, cross(strand, n)), shine);
    // Decals: los de la raiz de la brizna (la caja del suelo), mirando hacia
    // arriba: un circulo o una marca en el suelo tine la hierba que lo cubre
    // en vez de quedar tapado por ella.
    surface_decal_root = vec4(world_position - vec3(0.0, max(above, 0.0), 0.0), 1.0);
    // aa_normal = la cara sin redondear: el redondeo por pixel no debe subir
    // la rugosidad del antialiasing especular.
    // Mate: la hoja tiene nervios y pelusa. Con 0.58, donde el viento la peinaba a
    // contraluz el prado se ponia blanco a franjas (lejos ya era mate). La lluvia la
    // baja y entonces si brilla.
    float roughness = mix(kind == kBladeGrass ? 0.8 : 0.86, 0.94, max(hidden, smoothstep(6.0, 30.0, view_distance)));
    writeSurface(vec4(clamp(color, 0.0, 1.0), 1.0), n, n, vec3(0.0, 0.0, 1.0), face, 0.0, roughness, occlusion,
                 vec3(0.0), 0.03, world_position);
    writeVelocity(v_current_clip, v_previous_clip);
}
