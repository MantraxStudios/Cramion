#version 450
#extension GL_GOOGLE_include_directive : require

// Terreno en el G-buffer: normal de la textura de alturas (por pixel), hasta
// 8 capas mezcladas por los mapas de pesos (splat), cada una con su color o
// textura (con una segunda escala para romper la repeticion), normal map,
// rugosidad y metal. Despues, lluvia, charcos, humedad y decals como
// cualquier suelo (gbuffer_surface.glsl). Donde crece hierba, el suelo pinta
// la que no pintan las briznas de la GPU: hojarasca en sombra debajo de ellas
// y, segun van siendo menos, el prado entero (grass_field.glsl).
//
// Variantes (TerrainPass, constantes de especializacion): la pipeline de
// siempre no lleva nada de esto y no cuesta nada si no se usa.
//   - kTerrainHoles: los agujeros (terrain_holes.glsl) se descartan.
//   - kTerrainLayersPlus: capas triplanares (biplanar en el modo compatible)
//     y mezcla por altura (la capa mas alta asoma sobre las otras).
//   - kTerrainNoRepeat: las fotos de las capas sin repeticion, de cerca y a lo
//     lejos (terrain_layers.glsl); lleva tambien lo de kTerrainLayersPlus.
layout(constant_id = 20) const bool kTerrainHoles = false;
layout(constant_id = 21) const bool kTerrainLayersPlus = false;
layout(constant_id = 22) const bool kTerrainNoRepeat = false;

// La misma que terrain.vert (set 0 del frame: visible en el fragmento).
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

layout(set = 1, binding = 0) uniform sampler2D heightmap;
layout(set = 1, binding = 1) uniform TerrainParams {
    vec4 origin_size;
    vec4 info;               // x altura maxima, y resolucion, z 1/resolucion, w capas
    vec4 layer_params[8];    // x repeticion (m), y rugosidad, z metal, w fuerza normal
    vec4 layer_tint[8];      // rgb tinte, a = tiene textura
    vec4 layer_extra[8];     // x = tiene normal map
    vec4 grass_floor;        // x = capa de la hierba (-1 = sin hierba), y = 1 si hay briznas + 2 si hay rodales bajos + 4 sin el relieve de lejos, z = empiezan a irse, w = distancia maxima
    vec4 grass_floor_color;  // rgb = color de la punta (sRGB), a = umbral de la capa
    vec4 layer_blend[8];     // x = triplanar, y = nitidez, z = escala de la altura, w = desplazamiento
    vec4 surface_flags;      // x = tiene agujeros, y = transicion de la mezcla por altura (0 = sin ella), zw = hacia el sol (x, z)
    // El prado: color de la base y variacion; color seco y su capa; altura (m),
    // extincion (1/m), hasta donde estan todas las briznas (m) y m2 de hoja por
    // m2 de suelo; hacia el sol y variacion de altura.
    vec4 meadow[4];
    // Sin repeticion (terrain_layers.glsl). De cada foto: su media (a = altura) y
    // x = contraste de lejos, y = giro maximo (rad), z = 1 si tiene normal + 2 si
    // tiene rugosidad y oclusion (b y a de la normal), w = 1 / metros.
    vec4 slice_mean[16];
    vec4 slice_shape[16];
    vec4 layer_ground[8];  // x = fuerza (0 = en baldosas), y = estratos, z = relieve de cerca (m), w = triplanar
    vec4 layer_second[8];  // la segunda version: x = su lamina (0 = no hay), z = parte del suelo; y = escala de la altura, w = desplazamiento
    vec4 ground;           // xy = sitio de este terreno en el dibujo (m), z = manchas, w = calidad (0 = una muestra)
    vec4 ground_look;      // x = con relieve de cerca, z = lado de las fotos (pixeles)
} terrain;
layout(set = 1, binding = 2) uniform sampler2D splat0;
layout(set = 1, binding = 3) uniform sampler2D splat1;
layout(set = 1, binding = 4) uniform sampler2DArray layer_albedo;  // a = altura (layer_extra.y)
layout(set = 1, binding = 5) uniform sampler2DArray layer_normal;
layout(set = 1, binding = 6) uniform sampler2D hole_mask;

layout(location = 0) in vec3 v_world_position;
layout(location = 1) in vec2 v_uv;
layout(location = 2) in vec4 v_current_clip;
layout(location = 3) in vec4 v_previous_clip;
layout(location = 4) in float v_skirt;

#include "gbuffer_surface.glsl"
#include "terrain_holes.glsl"
const float kPi = 3.14159265;
#include "disney_brdf.glsl"  // solo shadingEncodeAngle

float heightAt(vec2 uv) {
    float res = terrain.info.y;
    vec2 texel = (clamp(uv, 0.0, 1.0) * (res - 1.0) + 0.5) / res;
    return textureLod(heightmap, texel, 0.0).r * terrain.info.x;
}

float hash12(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

float valueNoise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    return mix(mix(hash12(i), hash12(i + vec2(1, 0)), u.x), mix(hash12(i + vec2(0, 1)), hash12(i + vec2(1, 1)), u.x),
               u.y);
}

// El mismo azar que las briznas: las manchas y las matas caen en su sitio.
#define grassHash hash12
vec2 grassHash2(vec2 p) {
    return vec2(grassHash(p), grassHash(p + vec2(17.13, 31.71)));
}
#include "grass_field.glsl"

// --- Triplanar y mezcla por altura (kTerrainLayersPlus) ---

// Proyeccion `axis` (0 = X, 1 = Y, 2 = Z) de un punto relativo al terreno. En
// las paredes la V baja con la altura: la textura queda de pie.
vec2 projectionUv(int axis, vec3 p) {
    return axis == 0 ? vec2(p.z, -p.y) : (axis == 1 ? p.xz : vec2(p.x, -p.y));
}

// Normal del mundo de un normal map (espacio tangente) en la proyeccion
// `axis` (whiteout): su pendiente se suma a la normal del terreno en los ejes
// de esa cara. En llano, la de arriba (Y) da lo mismo que el camino plano.
vec3 projectionNormal(int axis, vec3 tn, vec3 n) {
    if (axis == 0) return vec3(abs(tn.z) * n.x, n.y + tn.y, n.z + tn.x);
    if (axis == 1) return vec3(n.x + tn.x, abs(tn.z) * n.y, n.z - tn.y);
    return vec3(n.x + tn.x, n.y + tn.y, abs(tn.z) * n.z);
}

// Peso de cada proyeccion (suman 1). Triplanar: |n| elevado a la nitidez.
// Modo compatible: biplanar (Quilez): la componente menor de una normal nunca
// pasa de 1/sqrt(3) y desde ahi se apagan las dos menores, asi que como mucho
// quedan dos (una lectura menos por textura) y no hay costura al cambiar de eje.
vec3 projectionWeights(vec3 n, float sharpness) {
    vec3 m = abs(n);
#ifdef CRAMION_COMPAT
    vec3 w = pow(clamp((m - 0.5773) / (1.0 - 0.5773), 0.0, 1.0), vec3(max(sharpness, 1.0) / 8.0));
    if (w.x + w.y + w.z < 1e-4) w = vec3(0.0, 1.0, 0.0);
#else
    vec3 w = pow(m, vec3(max(sharpness, 1.0)));
#endif
    return w / max(w.x + w.y + w.z, 1e-5);
}

// Color de la capa i en `uv` (rgb) con su alfa (la altura si la lleva). Con
// `two_scales`, la segunda escala que rompe la repeticion (la de siempre).
vec4 layerColorAt(int i, vec2 uv, vec2 uv_dx, vec2 uv_dy, bool two_scales, vec2 pattern_xz) {
    vec4 near_color = textureGrad(layer_albedo, vec3(uv, float(i)), uv_dx, uv_dy);
    if (!two_scales) return near_color;
    vec4 far_color = textureGrad(layer_albedo, vec3(uv * 0.23 + 0.37, float(i)), uv_dx * 0.23, uv_dy * 0.23);
    float mix_amount = smoothstep(0.3, 0.7, valueNoise(pattern_xz * 0.05 + float(i) * 13.0));
    return mix(near_color, far_color, mix_amount * 0.45);
}

vec3 layerNormalAt(int i, vec2 uv, vec2 uv_dx, vec2 uv_dy, float strength) {
    vec2 xy = textureGrad(layer_normal, vec3(uv, float(i)), uv_dx, uv_dy).xy * 2.0 - 1.0;
    xy *= strength;
    return vec3(xy, sqrt(max(1.0 - dot(xy, xy), 0.0)));
}

// Color y altura (alfa) de la capa i: plana, o con sus proyecciones. En llano
// solo pesa la de arriba: cuesta lo mismo que plana.
vec4 layerSample(int i, vec3 p, vec3 p_dx, vec3 p_dy, vec2 pattern_xz, vec3 n) {
    float tiling = terrain.layer_params[i].x;
    vec4 lb = terrain.layer_blend[i];
    if (lb.x < 0.5) return layerColorAt(i, p.xz / tiling, p_dx.xz / tiling, p_dy.xz / tiling, true, pattern_xz);
    vec3 pw = projectionWeights(n, lb.y);
    vec4 color = vec4(0.0);
    float used = 0.0;
    for (int axis = 0; axis < 3; ++axis) {
        if (pw[axis] < 0.003) continue;
        color += layerColorAt(i, projectionUv(axis, p) / tiling, projectionUv(axis, p_dx) / tiling,
                              projectionUv(axis, p_dy) / tiling, axis == 1, pattern_xz) * pw[axis];
        used += pw[axis];
    }
    return color / max(used, 1e-5);
}

// Normal de la capa i en el espacio tangente del terreno (t, b, n), como la
// del camino plano: sus proyecciones (whiteout) llevadas a ese espacio.
vec3 layerNormalTangent(int i, vec3 p, vec3 p_dx, vec3 p_dy, vec3 n, vec3 t, vec3 b) {
    vec4 lp = terrain.layer_params[i];
    vec4 lb = terrain.layer_blend[i];
    if (lb.x < 0.5) return layerNormalAt(i, p.xz / lp.x, p_dx.xz / lp.x, p_dy.xz / lp.x, lp.w);
    vec3 pw = projectionWeights(n, lb.y);
    vec3 world = vec3(0.0);
    for (int axis = 0; axis < 3; ++axis) {
        if (pw[axis] < 0.003) continue;
        vec3 tn = layerNormalAt(i, projectionUv(axis, p) / lp.x, projectionUv(axis, p_dx) / lp.x,
                                projectionUv(axis, p_dy) / lp.x, lp.w);
        world += projectionNormal(axis, tn, n) * pw[axis];
    }
    world = dot(world, world) > 1e-8 ? normalize(world) : n;
    return vec3(dot(world, t), -dot(world, b), dot(world, n));
}

// Las capas con triplanar o mezcla por altura. Primero el color (y la altura,
// en su alfa) de cada capa presente; con la mezcla por altura los pesos
// favorecen la capa mas alta (la formula del TerrainLit de Unity, igual que
// terrain::heightBlendWeights en la CPU); despues lo demas con esos pesos.
void terrainLayersPlus(vec3 p, vec3 p_dx, vec3 p_dy, vec2 pattern_xz, vec3 n, vec3 t, vec3 b, float weights[8],
                       float total, int layers, out vec3 albedo, out vec3 tangent_normal, out float roughness,
                       out float metallic) {
    float transition = terrain.surface_flags.y;  // 0 = sin mezcla por altura
    vec4 colors[8];
    float w[8];
    for (int i = 0; i < 8; ++i) {
        w[i] = i < layers ? weights[i] / total : 0.0;
        colors[i] = vec4(1.0, 1.0, 1.0, 0.5);
        if (w[i] < 0.002) {
            w[i] = 0.0;
            continue;
        }
        bool textured = terrain.layer_tint[i].a > 0.5;
        bool has_height = transition > 0.0 && terrain.layer_extra[i].y > 0.5;
        if (textured || has_height) colors[i] = layerSample(i, p, p_dx, p_dy, pattern_xz, n);
        if (!textured) {
            // Sin textura: su color con una variacion suave (manchas), como siempre.
            float variation = valueNoise(pattern_xz * 0.35) * 0.6 + valueNoise(pattern_xz * 2.1) * 0.4;
            colors[i].rgb = vec3(0.85 + 0.3 * variation);
        }
        if (!has_height) colors[i].a = 0.5;
    }
    if (transition > 0.0) {
        float hw[8];
        float top = 0.0;
        for (int i = 0; i < 8; ++i) {
            vec4 lb = terrain.layer_blend[i];
            hw[i] = clamp(0.5 + (colors[i].a - 0.5) * lb.z + lb.w, 0.0, 1.0) * w[i];
            top = max(top, hw[i]);
        }
        float sum = 0.0;
        for (int i = 0; i < 8; ++i) {
            w[i] = (max(hw[i] - top + transition, 0.0) + 1e-6) * w[i];
            sum += w[i];
        }
        for (int i = 0; i < 8; ++i) w[i] /= max(sum, 1e-6);
    }
    albedo = vec3(0.0);
    tangent_normal = vec3(0.0);
    roughness = 0.0;
    metallic = 0.0;
    for (int i = 0; i < 8; ++i) {
        if (w[i] < 0.002) continue;
        vec4 lp = terrain.layer_params[i];
        albedo += colors[i].rgb * terrain.layer_tint[i].rgb * w[i];
        vec3 tn = terrain.layer_extra[i].x > 0.5 ? layerNormalTangent(i, p, p_dx, p_dy, n, t, b) : vec3(0.0, 0.0, 1.0);
        tangent_normal += tn * w[i];
        roughness += lp.y * w[i];
        metallic += lp.z * w[i];
    }
}

#include "terrain_layers.glsl"

// Pipeline PSX (psx_common.glsl): cada capa con su textura sin filtrar y su
// mapeo afin, mezcladas por su peso, y la luz del vertice. Sin segunda escala,
// relieve ni el prado pintado de lejos.
void psxSurface() {
    bool hole = false;
    if (kTerrainHoles && terrain.surface_flags.x > 0.5) {
        hole = terrainHoleDiscard(hole_mask, v_uv, v_skirt, dFdx(v_uv), dFdy(v_uv), terrain.info.y);
    }
    vec2 pattern_xz = v_world_position.xz - terrain.origin_size.xz;
    vec2 pattern_dx = dFdx(pattern_xz);
    vec2 pattern_dy = dFdy(pattern_xz);
    vec2 affine_xz = v_previous_clip.xy * gl_FragCoord.w;
    vec3 n = vec3(v_previous_clip.z, 0.0, v_previous_clip.w);
    n.y = sqrt(max(1.0 - dot(n.xz, n.xz), 0.0025));
    n = normalize(n);

    vec4 w0 = texture(splat0, v_uv);
    vec4 w1 = texture(splat1, v_uv);
    float weights[8] = float[](w0.r, w0.g, w0.b, w0.a, w1.r, w1.g, w1.b, w1.a);
    int layers = clamp(int(terrain.info.w), 1, 8);
    float total = 0.0;
    for (int i = 0; i < layers; ++i) total += weights[i];
    if (total < 1e-4) {
        weights[0] = 1.0;
        total = 1.0;
    }
    vec3 albedo = vec3(0.0);
    float used = 0.0;
    for (int i = 0; i < layers; ++i) {
        float w = weights[i] / total;
        if (w < 0.02) continue;
        float tiling = max(terrain.layer_params[i].x, 1e-3);
        vec3 color = vec3(1.0);
        if (terrain.layer_tint[i].a > 0.5) {
            vec2 uv = psxUv(pattern_xz / tiling, affine_xz / tiling);
            color = psxTexture(layer_albedo, vec3(uv, float(i)), pattern_dx / tiling, pattern_dy / tiling).rgb;
        }
        albedo += color * terrain.layer_tint[i].rgb * w;
        used += w;
    }
    albedo /= max(used, 1e-4);

    surface_psx_light = v_current_clip;
    surface_psx_face = psxFace(v_world_position, n);
    writeSurface(vec4(clamp(albedo, 0.0, 1.0), 1.0), n, n, vec3(0.0, 0.0, 1.0), n, 0.0, 1.0, 1.0, vec3(0.0), 0.0,
                 v_world_position);
    writeVelocity(v_current_clip, v_previous_clip);
    if (kTerrainHoles && hole) discard;
}

void main() {
    if (kPsx) {
        psxSurface();
        return;
    }
    // Agujeros: se decide aqui (las derivadas, en flujo uniforme) y se
    // descarta al final: un discard antes dejaria sin derivadas a los vecinos
    // del cuadro 2x2, y writeSurface las usa.
    bool hole = false;
    if (kTerrainHoles && terrain.surface_flags.x > 0.5) {
        hole = terrainHoleDiscard(hole_mask, v_uv, v_skirt, dFdx(v_uv), dFdy(v_uv), terrain.info.y);
    }
    // Texturas y ruido relativos a la esquina del terreno: no saltan cuando el
    // mundo se desplaza (origen flotante).
    vec2 pattern_xz = v_world_position.xz - terrain.origin_size.xz;
    // --- Normal del terreno (diferencias centrales en la textura) ---
    float res = terrain.info.y;
    float step_uv = 1.0 / (res - 1.0);
    float cell = terrain.origin_size.w * step_uv;
    float hl = heightAt(v_uv - vec2(step_uv, 0.0));
    float hr = heightAt(v_uv + vec2(step_uv, 0.0));
    float hd = heightAt(v_uv - vec2(0.0, step_uv));
    float hu = heightAt(v_uv + vec2(0.0, step_uv));
    // Se divide por la distancia que de verdad hay entre las muestras: en el
    // borde del terreno heightAt recorta la UV y la diferencia es de un solo
    // lado (una celda, no dos). Con 2 * cell fijo la pendiente salia a la
    // mitad en los bordes y se veia una costura de luz entre trozos.
    vec2 uv_low = clamp(v_uv - vec2(step_uv), 0.0, 1.0);
    vec2 uv_high = clamp(v_uv + vec2(step_uv), 0.0, 1.0);
    vec2 span = max((uv_high - uv_low) * terrain.origin_size.w, vec2(max(cell * 1e-3, 1e-6)));
    vec3 n = normalize(vec3((hl - hr) / span.x, 1.0, (hd - hu) / span.y));

    // --- Pesos de las capas ---
    vec4 w0 = texture(splat0, v_uv);
    vec4 w1 = texture(splat1, v_uv);
    float weights[8] = float[](w0.r, w0.g, w0.b, w0.a, w1.r, w1.g, w1.b, w1.a);
    int layers = int(terrain.info.w);
    // Solo cuentan las capas que existen: el peso que quede en el canal de una
    // capa borrada no debe oscurecer el resto (ni dejar el punto sin normal).
    float total = 0.0;
    for (int i = 0; i < 8; ++i) {
        if (i >= layers) weights[i] = 0.0;
        total += weights[i];
    }
    if (total < 1e-4) {
        weights[0] = 1.0;
        total = 1.0;
    }

    // Base tangente del terreno (X y Z del mundo sobre la superficie).
    vec3 t = normalize(vec3(1.0, 0.0, 0.0) - n * n.x);
    vec3 b = normalize(cross(t, n));
    vec3 albedo = vec3(0.0);
    vec3 tangent_normal = vec3(0.0);
    float roughness = 0.0;
    float metallic = 0.0;
    float ground_occlusion = 1.0;  // la de la foto, y el sol que le quitan sus piedras
    float ground_sun = 1.0;
    // Derivadas del patron FUERA del bucle: dentro, las capas que se saltan
    // (peso casi 0) dejan a los vecinos del cuadro 2x2 sin derivadas y el mip
    // de texture() salia indefinido justo en la mezcla entre capas (brillos y
    // costuras). Cada capa usa textureGrad con estas derivadas a su escala.
    vec2 pattern_dx = dFdx(pattern_xz);
    vec2 pattern_dy = dFdy(pattern_xz);
    vec3 world_dx = dFdx(v_world_position);
    vec3 world_dy = dFdy(v_world_position);
    // Donde el prado lo tapa todo, la textura de debajo no se lee; y entre las
    // briznas, de lejos, basta con el color de su capa.
    bool buried = false;
    float plain = 0.0;
    int grass_index = clamp(int(terrain.grass_floor.x + 0.5), 0, 7);
    if (terrain.grass_floor.x >= 0.0 && grass_index < layers) {
        float threshold = terrain.grass_floor_color.a;
        float grows = clamp((weights[grass_index] - threshold) / max(1.0 - threshold, 1e-3), 0.0, 1.0);
        if (grows > 0.0) {
            vec3 to_eye = camera.position.xyz - v_world_position;
            float d = length(to_eye);
            float mu_v = max(dot(to_eye, n) / max(d, 1e-4), 0.03);
            int grass_flags = int(terrain.grass_floor.y + 0.5);
            bool coarse = (grass_flags & 4) != 0;
            float missing = (grass_flags & 1) != 0
                                ? grassMissing(d, terrain.meadow[2].z, terrain.grass_floor.z, terrain.grass_floor.w)
                                : 1.0;
            buried = 0.55 * terrain.meadow[2].w * grows * missing > 3.6 * mu_v &&
                     (mu_v < 0.0499 || d > (coarse ? 90.0 : 180.0));
            if (weights[grass_index] > 0.995 * total) {
                plain = smoothstep(0.7, 0.8, n.y) * (coarse ? smoothstep(7.0, 10.0, d) : smoothstep(30.0, 45.0, d));
            }
        }
    }
    if (buried || plain >= 1.0) {
        // (Mas abajo.)
    } else if (kTerrainNoRepeat) {
        // Las fotos sin repeticion (con triplanar y mezcla por altura).
        vec3 p = vec3(pattern_xz.x, v_world_position.y - terrain.origin_size.y, pattern_xz.y);
        terrainLayersNoRepeat(p, world_dx, world_dy, camera.position.xyz - v_world_position, n, t, b, weights, albedo, tangent_normal,
                              roughness, metallic, ground_occlusion, ground_sun);
    } else if (kTerrainLayersPlus) {
        // Triplanar y mezcla por altura (solo la pipeline que los lleva).
        vec3 p = vec3(pattern_xz.x, v_world_position.y - terrain.origin_size.y, pattern_xz.y);
        terrainLayersPlus(p, world_dx, world_dy, pattern_xz, n, t, b, weights, total, layers, albedo, tangent_normal,
                          roughness, metallic);
    } else {
        for (int i = 0; i < 8; ++i) {
            float w = weights[i] / total;
            if (w < 0.002 || i >= layers) continue;
            vec4 p = terrain.layer_params[i];
            vec2 uv = pattern_xz / p.x;
            vec2 uv_dx = pattern_dx / p.x;
            vec2 uv_dy = pattern_dy / p.x;
            vec3 color;
            if (terrain.layer_tint[i].a > 0.5) {
                // Dos escalas mezcladas: la repeticion de la textura no se nota.
                vec3 near_color = textureGrad(layer_albedo, vec3(uv, float(i)), uv_dx, uv_dy).rgb;
                vec3 far_color = textureGrad(layer_albedo, vec3(uv * 0.23 + 0.37, float(i)), uv_dx * 0.23, uv_dy * 0.23).rgb;
                float mix_amount = smoothstep(0.3, 0.7, valueNoise(pattern_xz * 0.05 + float(i) * 13.0));
                color = mix(near_color, far_color, mix_amount * 0.45);
            } else {
                // Sin textura: su color con una variacion suave (manchas).
                float variation = valueNoise(pattern_xz * 0.35) * 0.6 + valueNoise(pattern_xz * 2.1) * 0.4;
                color = vec3(0.85 + 0.3 * variation);
            }
            albedo += color * terrain.layer_tint[i].rgb * w;
            vec3 tn = vec3(0.0, 0.0, 1.0);
            if (terrain.layer_extra[i].x > 0.5) {
                vec2 xy = textureGrad(layer_normal, vec3(uv, float(i)), uv_dx, uv_dy).xy * 2.0 - 1.0;
                xy *= p.w;
                tn = vec3(xy, sqrt(max(1.0 - dot(xy, xy), 0.0)));
            }
            tangent_normal += tn * w;
            roughness += p.y * w;
            metallic += p.z * w;
        }
    }
    if (buried || plain > 0.0) {
        vec4 p = terrain.layer_params[grass_index];
        vec3 color = terrain.meadow[0].rgb;
        if (!buried) {
            color = terrain.layer_tint[grass_index].rgb;
            if (terrain.layer_tint[grass_index].a > 0.5) {
                if (kTerrainNoRepeat) {
                    // (Leer la baldosa aqui la dibujaria: su media y las manchas del suelo.)
                    color = terrainMacroColor(color * terrain.slice_mean[grass_index].rgb, terrainMacro(pattern_xz + terrain.ground.xy),
                                              terrain.ground.z * terrain.layer_ground[grass_index].x);
                } else {
                    color *= textureGrad(layer_albedo, vec3(pattern_xz / p.x, float(grass_index)), pattern_dx / p.x, pattern_dy / p.x).rgb;
                }
            }
        }
        float simple = buried ? 1.0 : plain;
        albedo = mix(albedo, color, simple);
        tangent_normal = mix(tangent_normal, vec3(0.0, 0.0, 1.0), simple);
        roughness = mix(roughness, p.y, simple);
        metallic = mix(metallic, p.z, simple);
    }
    // Sin ninguna capa (terreno recien creado) la suma es 0: normal plana.
    tangent_normal = dot(tangent_normal, tangent_normal) > 1e-8 ? normalize(tangent_normal) : vec3(0.0, 0.0, 1.0);
    vec3 normal = normalize(mat3(t, b, n) * vec3(tangent_normal.x, -tangent_normal.y, tangent_normal.z));

    // --- Prado: donde crece la hierba ---
    // Las briznas de la GPU pintan toda la hierba solo cerca; mas lejos, una
    // parte (menos y mas anchas) y al final ninguna. La que falta la pinta el
    // suelo, con las mismas manchas y matas, la misma luz media y el mismo
    // modelo de sombreado: no hay ninguna linea donde cambie. Mirada desde
    // arriba, tambien se dibuja brizna a brizna (grassRelief). Debajo de las
    // briznas queda el suelo de verdad: hojarasca, en sombra.
    float occlusion = ground_occlusion;
    surface_sun_shadow = ground_sun;
    vec3 aa_normal = n;
    float reflectance = 0.04;
    if (terrain.grass_floor.x >= 0.0) {
        int grass_layer = clamp(int(terrain.grass_floor.x + 0.5), 0, 7);
        float threshold = terrain.grass_floor_color.a;
        vec4 raw = grass_layer < 4 ? w0 : w1;
        float grows = clamp((raw[grass_layer & 3] - threshold) / max(1.0 - threshold, 1e-3), 0.0, 1.0);
        if (grows > 0.0) {
            vec2 xz = v_world_position.xz;
            vec3 to_eye = camera.position.xyz - v_world_position;
            float d = length(to_eye);
            to_eye /= max(d, 1e-4);
            vec3 to_sun = terrain.meadow[3].xyz;
            float height = terrain.meadow[2].x;
            float sigma = terrain.meadow[2].y;
            float full = terrain.meadow[2].z;
            float leaf_area = terrain.meadow[2].w * grows;
            float mu_v = max(dot(to_eye, n), 0.03);
            float mu_s = max(dot(to_sun, n), 0.05);
            float footprint = max(length(pattern_dx), length(pattern_dy));
            int grass_flags = int(terrain.grass_floor.y + 0.5);  // 1 = hay briznas, 2 = rodales bajos, 4 = con menos cuentas
            bool coarse = (grass_flags & 4) != 0;
            // Los cambios que no se pueden mezclar, a corros de un palmo y no
            // por pixeles: un tramado de pantalla se queda dibujado en el prado.
            float grain = grassNoise(xz * 3.3);

            // La parte de la hierba que pintan las briznas a esta distancia, y
            // lo que tapa la que falta (mas cuanto mas de lado se mira).
            // (Con la calidad baja las briznas dejan huecos hasta de cerca.)
            float missing = (grass_flags & 1) != 0 ? grassMissing(d, full, terrain.grass_floor.z, terrain.grass_floor.w) : 1.0;
            if (coarse) missing = max(missing, 0.2);
            float cover = 1.0 - exp(-0.55 * leaf_area * missing / mu_v);

            // --- El color: el de las briznas (grass.vert) ---
            // Lo que se ve del cesped esta por encima del suelo: su mata nace
            // algo mas cerca de la camara que el punto donde acaba la mirada.
            float across_eye = max(length(to_eye - n * mu_v), 1e-3);
            float climb = mu_v / across_eye;
            vec2 toward = to_eye.xz / max(length(to_eye.xz), 1e-3);
            float amount = clamp(terrain.meadow[0].a * 4.0, 0.0, 2.0);
            float variation = clamp(terrain.meadow[3].w * 2.0, 0.0, 1.6);
            xz += toward * min(0.4 * height / climb, 1.2);
            float lush = grassLush(xz);
            float low = (grass_flags & 2) != 0 ? grassLow(xz) : 0.0;
            float tone = 0.5;
            float mean_top = max(1.0 + (0.74 * mix(0.8, 1.12, lush) * (1.0 - kGrassLowTurf * low) - 1.0) * variation, 0.15);
            float top = mean_top * (coarse ? mix(0.75, 1.25, grain) : 1.0);  // altura del cesped (en alturas de la hierba)
            float lit = grassLitMean(to_sun.y);
            // Las matas, mientras quepan en un pixel; de lejos, su media.
            float near_tufts = coarse ? 0.0 : 1.0 - smoothstep(0.08, 0.25, footprint);
            if (near_tufts > 0.0) {
                GrassTuft tuft = grassTuft(xz, lush, low, variation);
                tone = mix(0.5, tuft.random.w, near_tufts);
                top = mix(mean_top, tuft.top, near_tufts);
                float near_lit = 1.0 - smoothstep(0.05, 0.14, footprint);
                if (near_lit > 0.0) lit = mix(lit, grassLit(xz, tuft, to_sun, height, lush, low, variation), near_lit);
            }
            float hue = (tone - 0.5) * 2.0;
            float dry = 0.0;
            if (terrain.meadow[1].a >= 0.0) {
                int dry_layer = clamp(int(terrain.meadow[1].a + 0.5), 0, 7);
                dry = clamp((dry_layer < 4 ? w0 : w1)[dry_layer & 3], 0.0, 1.0);
            }
            vec3 base_color = terrain.meadow[0].rgb;
            vec3 dry_color = terrain.meadow[1].rgb;
            vec3 straw = dry_color * vec3(1.0, 0.95, 0.88);
            vec3 meadow = grassMeadowColor(base_color, terrain.grass_floor_color.rgb, dry_color, dry, hue, lush, amount);
            // Ondulaciones: las matas y, encima, desde manojos de un palmo
            // hasta ondas de ocho metros.
            float tufts = (top - mean_top) * 0.5;
            float scale = coarse ? 0.5 : 0.24;
            for (int o = 0; o < (coarse ? 3 : 6); ++o) {
                float visible = 1.0 - smoothstep(0.3, 0.8, footprint / scale);
                if (visible > 0.0) tufts += (valueNoise(xz / scale + float(o) * 17.3) - 0.5) * visible * (o < 2 ? 0.4 : 0.26);
                scale *= coarse ? 4.0 : 2.0;
            }
            // Y brizna a brizna: de cerca finas; mas lejos, manojos (cada celda
            // ocupa siempre unos pocos pixeles).
            vec3 strokes = vec3(grassReliefMean(climb), 0.5, 0.0);
            // (Con la calidad baja, menos celdas y hasta mas cerca.)
            float relief = smoothstep(0.05, 0.14, climb) * (coarse ? 1.0 - smoothstep(40.0, 90.0, d) : 1.0 - smoothstep(70.0, 180.0, d));
            if (relief > 0.0 && missing > 0.0) {
                float wanted = max(max(0.0034 * d, 2.6 * min(length(pattern_dx), length(pattern_dy))) / 0.035, 1.0);
                float cell = 0.035 * exp2(floor(log2(wanted) + 0.5 + (grain - 0.5) * 0.6));
                float left = 1.0 - missing;
                strokes = grassRelief(v_world_position.xz, toward, climb, height * top * mix(0.5, 1.0, grows), cell,
                                      (1.0 - left * left * left) * smoothstep(0.0, 0.4, grows), coarse ? 5 : 9);
                // (Lo que no llego a ninguna ni al suelo, lo que diga la media.)
                if (strokes.z < 1.5) cover = mix(cover, strokes.x < 0.0 ? 0.0 : 1.0, relief);
            }
            // Mas clara la que asoma y la mas hundida en sombra; cada una a su manera.
            float stroke = clamp((1.0 + 1.5 * (max(strokes.x, 0.0) - grassReliefMean(climb))) * (0.74 + 0.52 * strokes.y), 0.15, 2.2);
            stroke = mix(1.0, stroke, relief * (coarse ? 0.75 : 1.0));
            meadow = mix(meadow, straw, relief * smoothstep(0.86, 0.9, strokes.y) * 0.6 * min(amount, 1.0));

            // --- La luz media de lo que se ve de un cesped ---
            vec2 mean_light = grassMeanLight(mu_s, mu_v, dot(to_eye, to_sun));
            float shaded = sigma > 0.0 ? 1.0 : 0.0;
            float meadow_sun = mix(1.0, clamp(mean_light.x * lit * (1.0 + tufts * 1.2) * stroke, 0.03, 1.0), shaded);
            float meadow_sky = mix(1.0, clamp(mean_light.y * (1.0 + tufts * 0.8) * mix(1.0, stroke, 0.5), 0.15, 1.0), shaded);

            // --- El suelo entre las briznas: hojarasca, paja y lo que rebrota, en sombra ---
            xz = v_world_position.xz;
            float thatch = grows * (0.45 + 0.4 * (coarse ? grain : valueNoise(xz * 9.0)));
            vec3 litter = mix(albedo, mix(straw * 0.62, base_color * 0.5, 0.35), thatch);
            // (En los rodales bajos, el verde que tapiza el suelo: musgo, hojas pequenas y brotes.)
            litter = mix(litter, meadow * mix(0.6, 0.72 + 0.4 * (coarse ? grain : valueNoise(xz * 31.0)), low), mix(0.4, 0.8, low) * grows);
            if (!coarse && footprint < 0.02) {
                litter *= 1.0 + (valueNoise(xz * vec2(61.0, 47.0)) - 0.5) * 0.6 * grows * (1.0 - smoothstep(0.004, 0.02, footprint));
            }
            float canopy = height * top * mix(0.4, 1.0, grows);
            float floor_sun = 1.0;
            float floor_sky = 1.0;
            if (sigma > 0.0) {
                floor_sky = mix(1.0, max(grassSky(sigma, canopy * 0.6), 0.5), grows);
                // Hilos de sol que llegan abajo, alargados hacia el sol.
                vec2 sun_dir = to_sun.xz / max(length(to_sun.xz), 1e-3);
                float gap = 0.45;
                if (!coarse && footprint < 0.05) {
                    gap = mix(gap, grassNoise(vec2(dot(xz, vec2(-sun_dir.y, sun_dir.x)) * 26.0, dot(xz, sun_dir) * 4.0)),
                              1.0 - smoothstep(0.01, 0.05, footprint));
                }
                float through = grassSunlight(sigma, canopy, to_sun.y);
                floor_sun = mix(1.0, clamp(pow(through, 0.3) * 0.6 + smoothstep(0.6, 0.9, gap) * 0.35 * lit, 0.0, 1.0), grows);
            }

            albedo = mix(litter, meadow * 0.95, cover);
            roughness = mix(roughness, 0.96, max(grows, cover));
            metallic *= 1.0 - grows;
            occlusion = mix(floor_sky * ground_occlusion, meadow_sky, cover);
            surface_sun_shadow = mix(floor_sun * ground_sun, meadow_sun, cover);
            reflectance = mix(mix(0.04, 0.02, grows), 0.02, cover);

            // --- Normal y modelo: los de un campo de hojas vistas de lado ---
            vec3 facing = normalize(vec3(to_eye.x, 0.0, to_eye.z) + n * 0.45);
            float turned = (strokes.y - 0.5) * 0.7 * relief;  // cada brizna mira a un lado
            vec3 blades = normalize(mix(facing, n, 0.9) +
                                    vec3(tufts * 0.5 * to_eye.x - turned * to_eye.z, 0.0, tufts * 0.5 * to_eye.z + turned * to_eye.x));
            normal = normalize(mix(normalize(mix(normal, n, grows * 0.5)), blades, cover));
            aa_normal = normalize(mix(n, blades, cover));
            tangent_normal = normalize(mix(tangent_normal, vec3(0.0, 0.0, 1.0), cover));
#ifdef CRAMION_COMPAT
            surface_sun_shadow = min(surface_sun_shadow * mix(1.0, 1.2, cover), 1.0);  // (sin el modelo de la hierba: lo que atraviesa la hoja)
#endif
            // El modelo no se puede mezclar: motas de dos dedos, fijas en el
            // suelo. Y con la misma luz a los dos lados: el de la hierba da menos
            // sol que un suelo liso cuando lo mira de frente.
            if (cover > 0.5 || (cover > 0.15 && cover > 0.15 + 0.35 * grassNoise(xz * 37.0))) {
#ifndef CRAMION_COMPAT
                float straight = max(dot(normal, to_sun), 0.05);
                float same = clamp(straight * 1.8225 / (straight + 0.35), 0.8, 1.35);
                albedo = clamp(albedo * pow(mix(same, 1.0, smoothstep(0.25, 0.9, cover)), 1.0 / 2.2), 0.0, 1.0);
#endif
                // La hebra, hacia la camara: la vertical, con la normal casi
                // vertical, salta de lado a lado (se veian contornos claros).
                vec3 strand = vec3(toward.x, 0.0, toward.y);
                strand = normalize(strand - normal * dot(normal, strand) + vec3(0.0, 1e-4, 0.0));
                surface_shading = vec4(7.0 / 255.0, 0.55 * cover * mix(0.35, 1.0, surface_sun_shadow),
                                       shadingEncodeAngle(normal, cross(strand, normal)), 0.35);
            }
            surface_sun_shadow = grassStoredSun(surface_sun_shadow, albedo);
        }
    }

    writeSurface(vec4(clamp(albedo, 0.0, 1.0), 1.0), n, normal, tangent_normal, aa_normal, clamp(metallic, 0.0, 1.0),
                 clamp(roughness, 0.04, 1.0), occlusion, vec3(0.0), reflectance, v_world_position);
    writeVelocity(v_current_clip, v_previous_clip);
    // Con la constante delante: en la pipeline de siempre el discard se cae
    // al especializar sin depender de que el driver siga el valor de `hole`
    // (sin discard, el terreno conserva su early-Z).
    if (kTerrainHoles && hole) discard;
}
