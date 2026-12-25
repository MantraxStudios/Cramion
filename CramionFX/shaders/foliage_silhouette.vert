#version 450
#extension GL_GOOGLE_include_directive : require

// La sombra de un arbol con un rectangulo de cara al sol (FoliageSilhouettes):
// cuatro esquinas (gl_VertexIndex 0..3), sin malla.

#include "foliage_common.glsl"

layout(std430, set = 0, binding = 0) readonly buffer Instances {
    FoliageInstance instances[];
};
layout(std430, set = 0, binding = 1) readonly buffer Visible {
    uint visible[];
};
// Cada silueta, con los ejes y el sol con que se hizo (FoliageSilhouettes::Frame).
struct Silhouette {
    vec4 right;
    vec4 up;
    vec4 sun;  // w: donde queda el rectangulo a lo largo del sol
    vec4 box;  // minimo y maximo (derecha, arriba), a escala 1 desde el pie
};
layout(std430, set = 1, binding = 1) readonly buffer SilhouetteBuffer {
    Silhouette silhouettes[];
};

// El bloque de foliage.vert (DrawPush de FoliagePass).
layout(push_constant) uniform FoliagePush {
    mat4 light_view_projection;
    vec4 params;  // x segundos, z viento
    vec4 offset;  // xyz origen flotante
    vec4 sun;
    vec4 look;    // x arboles realistas (0/1), y rumbos con silueta
} push;

layout(location = 0) out vec3 v_uv_layer;
layout(location = 1) flat out float v_depth_per_meter;  // del relieve de la silueta

void main() {
    FoliageInstance inst = instances[foliageEntryInstance(visible[gl_InstanceIndex])];
    float scale = foliageScale(inst.packed);
    // (Los arboles solo se giran en estos rumbos: FoliageInstance::make.) Una por
    // individuo en los realistas; en los clasicos, por especie.
    uint yaws = uint(push.look.y + 0.5);
    uint crown = push.look.x > 0.5 ? foliageTree(inst.packed) : min(foliageSpecies(inst.packed), 2u);
    uint layer = crown * yaws + (inst.packed & 1023u) / (1024u / yaws);
    Silhouette silhouette = silhouettes[layer];
    vec2 corner = vec2(float(gl_VertexIndex & 1), float((gl_VertexIndex >> 1) & 1));
    vec2 at = mix(silhouette.box.xy, silhouette.box.zw, corner);
    vec3 world = inst.position - push.offset.xyz +
                 (silhouette.right.xyz * at.x + silhouette.up.xyz * at.y + silhouette.sun.xyz * silhouette.sun.w) * scale;
    // La copa entera se mece con su tronco (foliage.vert: a media altura, algo mas
    // de la mitad de lo que se mueve la punta).
    float strength = push.params.z / sqrt(max(scale, 0.25));
    if (strength > 0.0) {
        float tree_phase = dot(inst.position.xz, vec2(0.071, 0.053));
        world.xz += foliageSway(push.params.x, tree_phase, normalize(vec2(0.8, 0.6))) *
                    ((push.look.x > 0.5 ? 0.25 : 0.6) * strength * scale);
    }
    v_uv_layer = vec3(corner, float(layer));
    v_depth_per_meter = dot(vec3(push.light_view_projection[0].z, push.light_view_projection[1].z, push.light_view_projection[2].z),
                            silhouette.sun.xyz) * scale;
    gl_Position = push.light_view_projection * vec4(world, 1.0);
}
