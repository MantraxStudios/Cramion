#version 450
#extension GL_GOOGLE_include_directive : require

// Plantas entre la hierba en el G-buffer: el dibujo fino de cada material
// (plant_material.glsl), la normal vuelta hacia la camara y algo hacia fuera
// de la mata (la planta se lee entera, no hoja a hoja), la sombra del cesped
// que la rodea y el modelo de la hierba (7): hoja fina, sin sombras de
// contacto (entre briznas, el depth es ruido y las dejaba negras).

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
#include "plant_material.glsl"

layout(location = 0) in vec4 v_position;
layout(location = 1) in vec4 v_normal;
layout(location = 2) in vec4 v_color;
layout(location = 3) in vec4 v_uv;
layout(location = 4) in vec4 v_local;
layout(location = 5) in vec4 v_current_clip;
layout(location = 6) in vec4 v_previous_clip;
layout(location = 7) flat in vec4 v_plant;
layout(location = 8) flat in vec4 v_state;

layout(set = 1, binding = 5) uniform sampler2DArray plant_clusters;

#include "gbuffer_surface.glsl"
const float kPi = 3.14159265;
#include "disney_brdf.glsl"  // solo shadingEncodeAngle

// Un numero por pixel que el TAA y el DLSS funden (Jorge Jimenez).
float interleavedNoise(vec2 pixel) {
    return fract(52.9829189 * fract(dot(pixel, vec2(0.06711056, 0.00583715))));
}

void main() {
    int material = int(v_plant.x);
    float lit = fract(v_plant.x) * (1.5 / 0.9);
    float hidden = clamp(v_normal.w, 0.0, 1.0);
    float seed = v_plant.y;
    vec2 uv = v_uv.xy;
    vec3 world_position = v_position.xyz;
    // Derivadas antes de recortar.
    vec2 uv_width = fwidth(uv);
    vec3 dx = dFdx(world_position);
    vec3 dy = dFdy(world_position);
    vec2 uv_dx = dFdx(uv);
    vec2 uv_dy = dFdy(uv);
    // Una ramita de una pieza: su dibujo (PlantGenerator, buildPlantCluster). El
    // borde del recorte, con ruido: funde los niveles del dibujo y no hierve.
    bool cluster = material >= kPlantClusterFirst;
    vec2 noise_pixel = gl_FragCoord.xy + camera.jitter.xy * 4096.0;
    float noise = interleavedNoise(noise_pixel);
    // (Un nivel mas fino de lo que tocaria: lo que sobra lo funden el TAA y el DLSS.)
    vec3 drawing = vec3(uv.x * 0.5 + 0.5, uv.y, float(material - kPlantClusterFirst));
    vec4 drawn = cluster ? texture(plant_clusters, drawing, -1.0) : vec4(0.5, 0.5, 0.5, 1.0);
    // Cuando una hoja ya no llena un texel, su recorte es la parte que tapa: se pinta
    // esa parte de los pixeles. Con un corte fijo, de lejos cada ramita se cerraba en
    // una punta de lanza.
    float porous = cluster ? clamp(textureQueryLod(plant_clusters, drawing.xy).y - 1.0, 0.0, 1.0) : 0.0;
    vec2 cut = mix(vec2(0.35, 0.65), vec2(0.04, 0.96), porous);
    bool cut_out = cluster ? drawn.a < mix(cut.x, cut.y, fract(noise + seed * 7.3)) : plantCut(material, uv, seed) < 0.0;
    // Entre dos niveles se pintan los dos, cada uno en los pixeles que deja el otro.
    if (v_state.x < 0.999) cut_out = cut_out || (v_state.y > 0.5 ? noise < 1.0 - v_state.x : noise >= v_state.x);

    // --- Normal ---
    vec3 to_camera = camera.position.xyz - world_position;
    float view_distance = length(to_camera);
    to_camera /= max(view_distance, 1e-4);
    vec3 face = cross(dx, dy);
    face = dot(face, face) > 1e-20 ? normalize(face) : vec3(0.0, 1.0, 0.0);
    if (dot(face, to_camera) < 0.0) face = -face;
    vec3 n = dot(v_normal.xyz, v_normal.xyz) > 1e-8 ? normalize(v_normal.xyz) : face;
    bool leafy = material != kPlantStem && material != kPlantWood && material != kPlantRock;
    bool volume = v_state.z > 0.5 && leafy;
    bool back_side = dot(n, face) < 0.0;
    if (volume) {
        // La luz de un arbusto es la de su bulto: la misma por las dos caras de
        // cada hoja. Las hojas buscan la luz: miran mas arriba que la copa (sin
        // eso, los lados solo veian medio cielo y salian oscuros). Y se aparta de
        // lo que mira al otro lado de la camara.
        n = normalize(n + vec3(0.0, 0.5, 0.0));
        n = normalize(n + to_camera * max(0.12 - dot(n, to_camera), 0.0));
    } else if (back_side) {
        n = -n;
    }

    float detail = 1.0 - smoothstep(0.12, 0.5, max(uv_width.x * 0.5, uv_width.y * 6.0));
    vec2 bump;
    float shine;
    vec3 color;
    if (cluster) {
        color = v_color.rgb * (drawn.r * 2.0);
        bump = (drawn.gb * 2.0 - 1.0) * 0.8;
        shine = 0.04;
    } else {
        color = plantColor(material, uv, seed, v_color.rgb, detail, bump, shine);
    }
    // De lado a lado y a lo largo de la hoja en el mundo, de las derivadas de las UV.
    vec3 dp2 = cross(dy, n);
    vec3 dp1 = cross(n, dx);
    vec3 across = dp2 * uv_dx.x + dp1 * uv_dy.x;
    vec3 along = dp2 * uv_dx.y + dp1 * uv_dy.y;
    float inverse_length = inversesqrt(max(max(dot(across, across), dot(along, along)), 1e-20));
    vec3 normal = n + (across * bump.x + along * bump.y) * inverse_length;

    // Hacia fuera de la mata y hacia arriba: la planta tiene volumen.
    vec3 ground = normalize(vec3(v_plant.z, 1.0, v_plant.w));
    vec3 outward = normalize(vec3(v_local.x, max(v_local.y, 0.0) * 0.7 + 0.05, v_local.z) + ground * 0.06);
    float dome = (leafy ? 0.3 : 0.12) + 0.25 * smoothstep(10.0, 45.0, view_distance);
#ifdef CRAMION_COMPAT
    outward = normalize(outward + ground);  // (sin el modelo de la hierba: que el enves no quede negro)
    if (leafy) dome = 0.7;
#endif
    if (volume) dome = 0.0;         // (ya la llevan sus vertices)
    if (v_state.w <= 0.0) dome = 0.0;  // lo caido, cada pieza la suya
    normal = normalize(mix(normalize(normal), outward, dome));

    // --- La sombra y la oclusion del cesped que la rodea ---
    float sigma = grass.sun.w;
    float depth_in = v_local.w;
    float occlusion = v_color.a * mix(1.0, grassSky(sigma, depth_in), 0.8);
    // (La luz rebota de hoja en hoja: dentro de la mata no es de noche. En
    // sombra, los arbustos salian como manchas negras.)
    occlusion = mix(occlusion, 1.0, v_state.z > 0.5 ? (leafy ? 0.5 : 0.35) : leafy ? 0.35 : 0.1);
    // (Con el mapa de sombra, lo de dentro de un arbusto ya se tapa solo.)
    float sun_t = grassSunlight(sigma, depth_in * 0.8, grass.sun.y) *
                  mix(volume && grass.shadow[0].w > 0.0 ? 0.72 : 0.35, 1.0, v_color.a);
    // Entre la hierba, la luz de la hierba; lo que asoma, al sol.
    float out_of_grass = smoothstep(0.0, 0.15, v_position.w - 0.75 * depth_in - 0.2);
    if (sigma > 0.0) sun_t *= grassTips(dot(to_camera, grass.sun.xyz)) * mix(lit, 1.1, out_of_grass);
    // Lo que taparia la hierba que no se pinta: la luz media del prado.
    vec2 mean_light = sigma > 0.0 ? grassMeanLight(max(dot(grass.sun.xyz, ground), 0.05), max(dot(to_camera, ground), 0.03),
                                                   dot(to_camera, grass.sun.xyz))
                                  : vec2(1.0);
    sun_t = mix(sun_t, mean_light.x * lit, hidden);
    occlusion = mix(occlusion, mean_light.y, hidden);
    // De lejos no se resuelve la forma de cada hoja: menos brillo de espejo
    // (con el sol de frente, las hojas parecian nevadas).
    float far = smoothstep(3.0, 18.0, view_distance);
    float roughness = clamp(v_uv.w - shine * (1.0 - far) + 0.25 + 0.1 * far, 0.35, 0.95);
    if (volume) roughness = min(roughness + 0.1, 0.95);  // (tantas hojas hacia arriba: el cielo las ponia azuladas)
    if (back_side && leafy && !volume && v_state.w > 0.0 && material != kPlantPetal) {
        // El enves: mas palido y mate.
        float luma = dot(color, vec3(0.2126, 0.7152, 0.0722));
        color = mix(color, vec3(luma) * vec3(1.0, 1.05, 0.80), 0.15);
        roughness = min(roughness + 0.12, 1.0);
    }
    surface_sun_shadow = grassStoredSun(sun_t, color);
    // (Tambien los tallos verdes: a contraluz se quedaban negros. La madera, no.)
    float translucency = material == kPlantWood || material == kPlantRock ? 0.0 : clamp(v_uv.z * mix(0.35, 1.0, sun_t) * (1.0 - 0.3 * far), 0.0, 1.0);
    // La hebra, a lo largo de la hoja o del tallo (brillo ancho).
    vec3 strand = along - normal * dot(normal, along);
    strand = dot(strand, strand) > 1e-20 ? normalize(strand) : normalize(cross(normal, vec3(1.0, 0.0, 0.01)));
    surface_shading = vec4(7.0 / 255.0, translucency, shadingEncodeAngle(normal, cross(strand, normal)), leafy ? 0.05 : 0.3);
    surface_decal_root = vec4(world_position - vec3(0.0, max(v_position.w, 0.0), 0.0), 1.0);
    writeSurface(vec4(clamp(color, 0.0, 1.0), 1.0), normal, normal, vec3(0.0, 0.0, 1.0), n, 0.0, roughness, occlusion,
                 vec3(0.0), mix(0.014, 0.028, v_color.a) * (1.0 - 0.45 * far), world_position);
    writeVelocity(v_current_clip, v_previous_clip);
    if (cut_out) discard;
}
