#version 450
#extension GL_GOOGLE_include_directive : require

// La sombra de una planta: solo su contorno (plant_material.glsl).

#include "plant_material.glsl"

layout(set = 1, binding = 5) uniform sampler2DArray plant_clusters;

layout(location = 0) in vec2 v_uv;
layout(location = 1) flat in vec2 v_leaf;

void main() {
    int material = int(v_leaf.x);
    if (material >= kPlantClusterFirst) {
        // La parte que tapa, como en plant.frag; el grano va con el dibujo (con el
        // pixel, la sombra herviria al moverse la camara).
        float grain = fract(52.9829189 * fract(dot(floor(v_uv * 97.0), vec2(0.06711056, 0.00583715)) + v_leaf.y));
        if (texture(plant_clusters, vec3(v_uv.x * 0.5 + 0.5, v_uv.y, float(material - kPlantClusterFirst))).a < mix(0.04, 0.96, grain)) discard;
        return;
    }
    if (plantCut(material, v_uv, v_leaf.y) < 0.0) discard;
}
