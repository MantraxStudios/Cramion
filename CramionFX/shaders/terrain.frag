#version 450
#extension GL_GOOGLE_include_directive : require

// Terreno en el G-buffer: normal de la textura de alturas (por pixel), hasta
// 8 capas mezcladas por los mapas de pesos (splat), cada una con su color o
// textura (con una segunda escala para romper la repeticion), normal map,
// rugosidad y metal. Despues, lluvia, charcos, humedad y decals como
// cualquier suelo (gbuffer_surface.glsl). Bajo la hierba de la GPU, el suelo
// toma el color del cesped (oscuro de cerca, el de las puntas de lejos): los
// huecos entre briznas y la hierba lejana se leen como pelo, no como tierra.
//
// Variantes (TerrainPass, constantes de especializacion): la pipeline de
// siempre no lleva nada de esto y no cuesta nada si no se usa.
//   - kTerrainHoles: los agujeros (terrain_holes.glsl) se descartan.
//   - kTerrainLayersPlus: capas triplanares (biplanar en el modo compatible)
//     y mezcla por altura (la capa mas alta asoma sobre las otras).
layout(constant_id = 20) const bool kTerrainHoles = false;
layout(constant_id = 21) const bool kTerrainLayersPlus = false;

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
    vec4 grass_floor;        // x = capa de la hierba (-1 = sin hierba), y = fuerza, z = empieza lo lejano, w = distancia maxima
    vec4 grass_floor_color;  // rgb = color del cesped visto de arriba (sRGB), a = umbral de la capa
    vec4 layer_blend[8];     // x = triplanar, y = nitidez, z = escala de la altura, w = desplazamiento
    vec4 surface_flags;      // x = tiene agujeros, y = transicion de la mezcla por altura (0 = sin ella)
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

void main() {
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
    // Derivadas del patron FUERA del bucle: dentro, las capas que se saltan
    // (peso casi 0) dejan a los vecinos del cuadro 2x2 sin derivadas y el mip
    // de texture() salia indefinido justo en la mezcla entre capas (brillos y
    // costuras). Cada capa usa textureGrad con estas derivadas a su escala.
    vec2 pattern_dx = dFdx(pattern_xz);
    vec2 pattern_dy = dFdy(pattern_xz);
    if (kTerrainLayersPlus) {
        // Triplanar y mezcla por altura (solo la pipeline que los lleva).
        vec3 p = vec3(pattern_xz.x, v_world_position.y - terrain.origin_size.y, pattern_xz.y);
        terrainLayersPlus(p, dFdx(p), dFdy(p), pattern_xz, n, t, b, weights, total, layers, albedo, tangent_normal,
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
    // Sin ninguna capa (terreno recien creado) la suma es 0: normal plana.
    tangent_normal = dot(tangent_normal, tangent_normal) > 1e-8 ? normalize(tangent_normal) : vec3(0.0, 0.0, 1.0);
    vec3 normal = normalize(mat3(t, b, n) * vec3(tangent_normal.x, -tangent_normal.y, tangent_normal.z));

    // --- Suelo del cesped: donde crece la hierba, el color de la hierba ---
    // De cerca, el de debajo de las briznas (oscuro y ocluido); de lejos, el
    // de las puntas: la hierba lejana (pocas briznas) se funde con el suelo.
    float occlusion = 1.0;
    if (terrain.grass_floor.x >= 0.0) {
        int grass_layer = clamp(int(terrain.grass_floor.x + 0.5), 0, 7);
        float threshold = terrain.grass_floor_color.a;
        float grass_weight = smoothstep(threshold, min(threshold + 0.35, 1.0), weights[grass_layer] / total) *
                             terrain.grass_floor.y;
        // Solo donde hay briznas: se apaga igual que ellas (z = empieza el
        // desvanecido, w = distancia maxima). Antes seguia hasta el borde de
        // la tesela: un cuadrado "con mas hierba" lejos y un circulo oscuro cerca.
        float d = distance(camera.position.xz, v_world_position.xz);
        float fade_start = terrain.grass_floor.z;
        float far_mix = smoothstep(fade_start * 0.25, fade_start, d);
        grass_weight *= 1.0 - smoothstep(fade_start, terrain.grass_floor.w, d);
        vec3 top = terrain.grass_floor_color.rgb;
        vec3 under = top * 0.7;
        albedo = mix(albedo, mix(under, top, far_mix), grass_weight);
        roughness = mix(roughness, 0.85, grass_weight);
        occlusion = mix(1.0, mix(0.75, 0.95, far_mix), grass_weight);
    }

    writeSurface(vec4(clamp(albedo, 0.0, 1.0), 1.0), n, normal, tangent_normal, n, clamp(metallic, 0.0, 1.0),
                 clamp(roughness, 0.04, 1.0), occlusion, vec3(0.0), 0.04, v_world_position);
    writeVelocity(v_current_clip, v_previous_clip);
    // Con la constante delante: en la pipeline de siempre el discard se cae
    // al especializar sin depender de que el driver siga el valor de `hole`
    // (sin discard, el terreno conserva su early-Z).
    if (kTerrainHoles && hole) discard;
}
