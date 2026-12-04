#version 450
#extension GL_GOOGLE_include_directive : require

// Sombra de un terreno con agujeros (TerrainPass): lo que no tiene suelo no
// hace sombra. Solo la llevan los terrenos con agujeros; los demas siguen
// con la pipeline de solo vertices (sin fragment shader, como siempre).

// El principio de TerrainParams (terrain.vert / terrain.frag).
layout(set = 1, binding = 1) uniform TerrainParams {
    vec4 origin_size;
    vec4 info;  // x altura maxima, y resolucion
} terrain;
layout(set = 1, binding = 6) uniform sampler2D hole_mask;

layout(location = 1) in vec2 v_uv;
layout(location = 4) in float v_skirt;

#include "terrain_holes.glsl"

void main() {
    if (terrainHoleDiscard(hole_mask, v_uv, v_skirt, dFdx(v_uv), dFdy(v_uv), terrain.info.y)) discard;
}
