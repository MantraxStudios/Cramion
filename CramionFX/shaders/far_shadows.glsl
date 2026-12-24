// Sombras lejanas del sol: lo que hay mas alla de la ultima cascada (terreno,
// bosques, casas, titanes a cientos de metros). Van en una capa mas del mapa de
// las cascadas, partida en 2 x 2 cuartos (scene/ShadowCascades.h): tres niveles
// alrededor de la camara, cada uno mas grande que el anterior, con lo que no se
// mueve, y el ultimo cuarto con lo animado.
//
// Antes de incluirlo hacen falta:
//   - el bloque `shadows` con far_view_projection[4], far_texels y far_params
//     (GpuShadows): x = niveles en uso (0 = ninguno), y = hay animados,
//     z = borde de cada cuarto que no se lee, w = capa del mapa;
//   - FAR_SHADOW_MAP: el sampler2DArrayShadow de las cascadas.

const int kFarShadowAnimated = 3;

// Sitio de un punto en un cuarto: xy = uv de la capa, z = profundidad (con
// `bias` metros hacia el sol). `edge` es 0 en el centro y 1 en el borde.
// false = fuera de ese cuarto.
bool farShadowCoord(int tile, vec3 position, float bias, out vec3 coord, out float edge) {
    mat4 m = shadows.far_view_projection[tile];
    vec3 ndc = (m * vec4(position, 1.0)).xyz;  // ortografica: w = 1
    edge = max(abs(ndc.x), abs(ndc.y));
    float depth_per_meter = length(vec3(m[0][2], m[1][2], m[2][2]));
    vec2 local = clamp(ndc.xy * 0.5 + 0.5, vec2(shadows.far_params.z), vec2(1.0 - shadows.far_params.z));
    coord = vec3((vec2(float(tile & 1), float(tile >> 1)) + local) * 0.5,
                 clamp(ndc.z - bias * depth_per_meter, 0.0, 1.0));
    return edge < 1.0 && ndc.z < 1.0;
}

// Una muestra filtrada por hardware, sin normal (el aire, el agua, el vidrio,
// las particulas). 1 = al sol.
float farSunShadow(vec3 position) {
    int levels = int(shadows.far_params.x + 0.5);
    if (levels <= 0) return 1.0;
    float lit = 1.0;
    vec3 coord;
    float edge;
    for (int i = 0; i < levels; ++i) {
        if (!farShadowCoord(i, position, 1.5 * shadows.far_texels[i], coord, edge)) continue;
        lit = texture(FAR_SHADOW_MAP, vec4(coord.xy, shadows.far_params.w, coord.z));
        break;
    }
    if (shadows.far_params.y > 0.5 &&
        farShadowCoord(kFarShadowAnimated, position, 1.5 * shadows.far_texels[kFarShadowAnimated], coord, edge)) {
        lit = min(lit, texture(FAR_SHADOW_MAP, vec4(coord.xy, shadows.far_params.w, coord.z)));
    }
    return lit;
}

// Lo mismo, desde lo que dicen las cascadas: en el ultimo tramo de la ultima se
// funde con las lejanas (antes, con "iluminado").
float withFarSunShadow(float near_lit, float view_depth, vec3 position) {
    float reach = shadows.split_distances.w;
    float fade = clamp((view_depth - reach * 0.85) / max(reach * 0.15, 1e-3), 0.0, 1.0);
    return fade <= 0.0 ? near_lit : mix(near_lit, farSunShadow(position), fade);
}
