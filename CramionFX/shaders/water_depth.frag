#version 450

// La profundidad de la escena a la del agua (las olas se tapan entre si y la
// escriben). Dibujada y no copiada: sin agua a la vista la GPU se lo salta
// (WaterSight.h).

layout(set = 2, binding = 4) uniform sampler2D g_depth;

void main() {
    gl_FragDepth = texelFetch(g_depth, ivec2(gl_FragCoord.xy), 0).r;
}
