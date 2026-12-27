// Geometria virtualizada: los vertices del modelo (asset::SkinnedVertex, 80
// bytes) y los de cada cluster (set 2 en el G-buffer, 1 en las sombras).
#ifndef VIRTUAL_MODEL_SET
#define VIRTUAL_MODEL_SET 2
#endif

layout(std430, set = VIRTUAL_MODEL_SET, binding = 0) readonly buffer VirtualVertices { float vertex_data[]; };
layout(std430, set = VIRTUAL_MODEL_SET, binding = 2) readonly buffer VirtualClusterVertices { uint cluster_vertices[]; };
// Tres bytes por triangulo (indices locales del cluster).
layout(std430, set = VIRTUAL_MODEL_SET, binding = 3) readonly buffer VirtualTriangles { uint cluster_triangles[]; };

const uint kVertexFloats = 20u;

vec3 vertexPosition(uint v) {
    uint b = v * kVertexFloats;
    return vec3(vertex_data[b], vertex_data[b + 1u], vertex_data[b + 2u]);
}
vec3 vertexNormal(uint v) {
    uint b = v * kVertexFloats + 3u;
    return vec3(vertex_data[b], vertex_data[b + 1u], vertex_data[b + 2u]);
}
vec2 vertexUv(uint v) {
    uint b = v * kVertexFloats + 6u;
    return vec2(vertex_data[b], vertex_data[b + 1u]);
}
vec4 vertexTangent(uint v) {
    uint b = v * kVertexFloats + 8u;
    return vec4(vertex_data[b], vertex_data[b + 1u], vertex_data[b + 2u], vertex_data[b + 3u]);
}

uvec3 clusterTriangle(uint first_word, uint t) {
    uint b = t * 3u;
    uint word = first_word + (b >> 2u);
    uint shift = (b & 3u) * 8u;
    uint low = cluster_triangles[word] >> shift;
    // El triangulo puede caer entre dos palabras.
    if (shift > 8u) low |= cluster_triangles[word + 1u] << (32u - shift);
    return uvec3(low & 0xFFu, (low >> 8u) & 0xFFu, (low >> 16u) & 0xFFu);
}
