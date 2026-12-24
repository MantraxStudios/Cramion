#version 450

// Un texel del mapa de sombras solo sabe si hay sombra o no. Donde la copa deja
// pasar parte de la luz, un ruido fijo en la silueta (no en la pantalla: no
// tiembla al moverse) decide cuales la dejan, y el filtrado de la sombra lo funde.

layout(set = 1, binding = 0) uniform sampler2DArray silhouettes;  // luz que pasa (1 = toda)
layout(set = 1, binding = 2) uniform sampler2DArray reliefs;      // la primera hoja: m hacia el sol

layout(location = 0) in vec3 v_uv_layer;
layout(location = 1) flat in float v_depth_per_meter;

void main() {
    float light = texture(silhouettes, v_uv_layer).r;
    vec2 cell = floor(v_uv_layer.xy * vec2(textureSize(silhouettes, 0).xy));
    float noise = fract(52.9829189 * fract(dot(cell, vec2(0.06711056, 0.00583715))));
    if (light > 0.5 + (noise - 0.5) * 0.7) discard;
    // (Unos centimetros por detras: que la hoja no se tape a si misma.)
    gl_FragDepth = gl_FragCoord.z + (texture(reliefs, v_uv_layer).r - 0.06) * v_depth_per_meter;
}
