#version 450

// Siluetas de los arboles (FoliageSilhouettes): la malla de mas detalle de una
// especie, girada a su rumbo y mirada desde el sol, encajada en su rectangulo.

layout(push_constant) uniform BakePush {
    vec4 right;  // xyz eje horizontal de la silueta, w coseno del rumbo
    vec4 up;     // xyz eje vertical, w seno del rumbo
    vec4 box;    // minimo (x derecha, y arriba) y metros -> 0..1
    vec4 sun;    // xyz hacia el sol, w donde queda el rectangulo
} push;

layout(location = 0) in vec3 in_position;
layout(location = 4) in vec2 in_uv;
layout(location = 5) in vec2 in_layer_flutter;  // x = capa de textura, y = temblor (0 = corteza)

layout(location = 0) out vec3 v_uv_layer;
layout(location = 1) out float v_leaf;
layout(location = 2) out float v_toward_sun;  // m desde el rectangulo

void main() {
    float c = push.right.w, s = push.up.w;
    vec3 p = vec3(c * in_position.x + s * in_position.z, in_position.y, -s * in_position.x + c * in_position.z);
    vec2 at = (vec2(dot(p, push.right.xyz), dot(p, push.up.xyz)) - push.box.xy) * push.box.zw;
    v_uv_layer = vec3(in_uv, mod(in_layer_flutter.x, 32.0));  // (foliage.vert: capa + 32 x superficie)
    v_leaf = in_layer_flutter.y > 0.0 ? 1.0 : 0.0;
    v_toward_sun = dot(p, push.sun.xyz) - push.sun.w;
    gl_Position = vec4(at * 2.0 - 1.0, 0.5, 1.0);
}
