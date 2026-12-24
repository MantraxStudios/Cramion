#version 450

// Mapa de lo mas cercano para la profundidad de campo (camera_fx.frag): una
// imagen diminuta, con un cuadro por cada radio maximo de desenfoque. Cada uno
// guarda la distancia (m) de lo mas cercano en el y en sus ocho vecinos. Asi
// cada pixel sabe hasta donde puede llegarle algo desenfocado, y donde todo
// esta enfocado no lee ninguna muestra.

layout(set = 0, binding = 0) uniform sampler2D depth_map;

layout(push_constant) uniform Push {  // el mismo bloque que camera_fx.frag
    mat4 reproject;
    vec4 params;
    vec4 dof;
    vec4 camera;        // x, y = proyeccion [3][2] y [2][2]
    vec4 projection_w;  // x, y = proyeccion [2][3] y [3][3] (perspectiva -1, 0; ortografica 0, 1)
} push;

layout(location = 0) in vec2 v_uv;
layout(location = 0) out float out_nearest;

void main() {
    vec2 size = vec2(textureSize(depth_map, 0));
    vec2 tile = v_uv / gl_FragCoord.xy;  // lado de un cuadro
    ivec2 first = ivec2(floor(clamp((gl_FragCoord.xy - 1.5) * tile, 0.0, 1.0) * size));
    ivec2 last = ivec2(ceil(clamp((gl_FragCoord.xy + 1.5) * tile, 0.0, 1.0) * size));
    // En la esquina de cuatro texeles: cada lectura trae los cuatro.
    float nearest = 1.0;
    for (int y = first.y + 1; y <= last.y; y += 2) {
        for (int x = first.x + 1; x <= last.x; x += 2) {
            vec4 d = textureGather(depth_map, vec2(x, y) / size);
            nearest = min(nearest, min(min(d.x, d.y), min(d.z, d.w)));
        }
    }
    out_nearest = (push.camera.x - nearest * push.projection_w.y) / (push.camera.y - nearest * push.projection_w.x);
}
