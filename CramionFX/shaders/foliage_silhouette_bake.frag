#version 450

// Lo que tapa esta capa de hojas (el alfa medio en el texel) o la rama: la mezcla
// lo va restando de la luz que queda. Y a que distancia del rectangulo esta: queda
// la mas cercana al sol (FoliageSilhouettes).

layout(set = 0, binding = 2) uniform sampler2DArray tree_albedo;

layout(location = 0) in vec3 v_uv_layer;
layout(location = 1) in float v_leaf;
layout(location = 2) in float v_toward_sun;

layout(location = 0) out vec4 out_cover;
layout(location = 1) out vec4 out_relief;

void main() {
    float cover = v_leaf > 0.5 ? texture(tree_albedo, v_uv_layer).a : 1.0;
    out_cover = vec4(cover);
    out_relief = vec4(cover > 0.4 ? v_toward_sun : -1.0e3);
}
