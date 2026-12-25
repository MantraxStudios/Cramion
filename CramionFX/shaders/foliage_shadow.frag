#version 450

// Sombras de los arboles: las hojas proyectan la sombra de las hojas, no la
// de sus tarjetas (recorte por el alfa de la textura).

layout(set = 1, binding = 2) uniform sampler2DArray tree_albedo;

layout(push_constant) uniform FoliagePush {
    mat4 light_view_projection;
    vec4 params;  // x segundos, y sombra (0/1), z viento, w mapa lejano (0/1)
    vec4 offset;
    vec4 sun;
    vec4 look;
} push;

layout(location = 5) in vec3 v_uv_layer;
layout(location = 6) in float v_leaf;

void main() {
    if (v_leaf <= 0.5) return;
    // En los mapas lejanos un texel mide decimetros: de cada racimo queda un
    // alfa medio y, recortado a la mitad, la copa salia llena de agujeros (los
    // arboles lejanos tienen menos tarjetas) y su sombra, clara y fina.
    float cut = 0.5;
    if (push.params.w > 0.5) {
        cut = mix(0.5, 0.2, smoothstep(6.0, 8.5, textureQueryLod(tree_albedo, v_uv_layer.xy).y));
    }
    if (texture(tree_albedo, v_uv_layer).a < cut) discard;
}
