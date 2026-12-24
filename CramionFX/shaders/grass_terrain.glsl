// El terreno (set 0 de TerrainPass) para los compute de la hierba y las
// plantas: alturas, normal, pesos de las capas y agujeros.

layout(set = 0, binding = 0) uniform sampler2D heightmap;
layout(set = 0, binding = 1) uniform TerrainParams {
    vec4 origin_size;
    vec4 info;  // x altura maxima, y resolucion, z 1/resolucion, w capas
    vec4 layer_params[8];
    vec4 layer_tint[8];
    vec4 layer_extra[8];
    vec4 grass_floor;
    vec4 grass_floor_color;
    vec4 layer_blend[8];
    vec4 surface_flags;  // x = tiene agujeros
} terrain;
layout(set = 0, binding = 2) uniform sampler2D splat0;
layout(set = 0, binding = 3) uniform sampler2D splat1;
// Agujeros del terreno (terrain_holes.glsl): ahi no crece nada.
layout(set = 0, binding = 6) uniform sampler2D hole_mask;

#include "terrain_holes.glsl"

vec2 terrainTexel(vec2 uv) {
    float res = terrain.info.y;
    return (clamp(uv, 0.0, 1.0) * (res - 1.0) + 0.5) / res;
}

// Altura del mundo del suelo.
float terrainHeight(vec2 uv) {
    return terrain.origin_size.y + textureLod(heightmap, terrainTexel(uv), 0.0).r * terrain.info.x;
}

float terrainHeightNormal(vec2 uv, out vec3 normal) {
    float step_uv = 1.0 / (terrain.info.y - 1.0);
    float cell = terrain.origin_size.w * step_uv;
    float here = terrainHeight(uv);
    vec2 side = vec2(uv.x > 0.5 ? -1.0 : 1.0, uv.y > 0.5 ? -1.0 : 1.0);  // siempre hacia dentro
    float hx = terrainHeight(uv + vec2(step_uv * side.x, 0.0));
    float hz = terrainHeight(uv + vec2(0.0, step_uv * side.y));
    normal = normalize(vec3((here - hx) * side.x, cell, (here - hz) * side.y));
    return here;
}

float terrainLayer(vec2 uv, int layer) {
    if (layer < 0) return 0.0;
    vec4 w = layer < 4 ? textureLod(splat0, uv, 0.0) : textureLod(splat1, uv, 0.0);
    return w[layer & 3];
}
