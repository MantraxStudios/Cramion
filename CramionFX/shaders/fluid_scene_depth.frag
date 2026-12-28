#version 450

// Liquidos realistas: la profundidad de la escena, en la propia del liquido
// (lo que tapa la escena lo descarta la prueba de profundidad).

layout(set = 0, binding = 22) uniform sampler2D scene_depth;

void main() { gl_FragDepth = texelFetch(scene_depth, ivec2(gl_FragCoord.xy), 0).r; }
