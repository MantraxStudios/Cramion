#version 450
#extension GL_GOOGLE_include_directive : require

// El impostor de un arbol lejano (FoliageImpostors): un rectangulo de cara a la camara, por
// delante del arbol y que lo tapa entero. La textura no va pegada a el: foliage_impostor.frag
// sigue el rayo de cada pixel hasta la copa. Se dibuja con los indices 0 1 2 2 1 3.

layout(set = 0, binding = 0) uniform CameraBuffer {
    mat4 view;
    mat4 projection;
    mat4 view_projection;
    mat4 inverse_view_projection;
    vec4 position;
    mat4 unjittered_view_projection;
    mat4 previous_view_projection;
    vec4 jitter;
    uvec4 motion;
} camera;

#include "foliage_common.glsl"
#include "foliage_impostor_common.glsl"
#include "psx_common.glsl"

layout(std430, set = 1, binding = 0) readonly buffer Instances {
    FoliageInstance instances[];
};
layout(std430, set = 1, binding = 1) readonly buffer Visible {
    uint visible[];
};
layout(std430, set = 2, binding = 0) readonly buffer Trees {
    ImpostorTree trees[kFoliageTrees];
};

// Igual que en foliage.vert (DrawPush de FoliagePass, 128 bytes).
layout(push_constant) uniform FoliagePush {
    mat4 light_view_projection;
    vec4 params;  // x segundos, y sombra (0/1), z viento, w segundos del frame anterior
    vec4 offset;  // xyz origen flotante, w alfa con ruido en las hojas (0/1)
    vec4 sun;     // xyz hacia el sol (mundo), w distancia de las sombras
    vec4 look;    // x arboles realistas (0/1), y rumbos de las siluetas
} push;

layout(location = 0) out vec3 v_from;            // el punto del rectangulo desde el centro del arbol (m, ejes del mundo)
layout(location = 1) out vec3 v_ray;             // de la camara hacia el (en ortografica, hacia donde mira)
layout(location = 2) out vec2 v_tile;            // 0..1 en el rectangulo
layout(location = 3) flat out vec4 v_center;     // xyz centro (mundo), w giro del arbol
layout(location = 4) flat out vec4 v_size;       // x radio, y media altura, z hueco del atlas, w del pie al centro
layout(location = 5) flat out vec4 v_sway;       // xy cuanto inclina el viento la punta (m), zw en el frame anterior
layout(location = 6) flat out vec4 v_look;       // x rumbo y y altura desde los que se mira (en pasos del atlas), z cambio de nivel, w numero al azar
layout(location = 7) flat out vec4 v_tint;       // tono del arbol: rgb hojas, a corteza

void main() {
    uint entry = visible[gl_InstanceIndex];
    uint index = foliageEntryInstance(entry);
    FoliageInstance inst = instances[index];
    ImpostorTree tree = trees[foliageTree(inst.packed)];
    float yaw = foliageYaw(inst.packed);
    float scale = foliageScale(inst.packed);
    float c = cos(yaw), s = sin(yaw);
    vec3 local = tree.center.xyz * scale;
    vec3 center = inst.position - push.offset.xyz + vec3(c * local.x + s * local.z, local.y, -s * local.x + c * local.z);
    float radius = tree.center.w * scale;
    float half_height = tree.size.x * scale;

    // Desde donde se mira.
    bool parallel = camera.projection[3][3] > 0.5;
    vec3 backward = vec3(camera.view[0][2], camera.view[1][2], camera.view[2][2]);
    vec3 to_camera = parallel ? backward : camera.position.xyz - center;
    vec3 toward = normalize(to_camera);
    float azimuth = dot(toward.xz, toward.xz) > 1e-8 ? atan(toward.z, toward.x) : 0.0;
    float elevation = asin(clamp(toward.y, -1.0, 1.0));
    v_look.x = fract((azimuth + yaw) / 6.2831853) * float(kImpostorYaws);
    v_look.y = clamp(elevation / kImpostorRowStep, 0.0, float(kImpostorRows - 1));
    v_look.z = foliageEntryFade(entry);
    v_look.w = fract(float(index) * 0.61803399);

    // El viento: solo lo que se inclina el tronco (foliage.vert, los realistas; lo demas, de
    // lejos, no llega a un pixel).
    float tree_phase = dot(inst.position.xz, vec2(0.071, 0.053));
    float strength = push.params.z / sqrt(max(scale, 0.25)) * 0.42 * 0.8 * scale;
    vec2 wind = normalize(vec2(0.8, 0.6));
    v_sway = strength > 0.0 ? vec4(foliageSway(push.params.x, tree_phase, wind),
                                   foliageSway(push.params.x - push.params.w, tree_phase, wind)) * strength
                            : vec4(0.0);

    // El tono de cada arbol, el de foliage.vert.
    uint tone = (inst.packed >> 20u) & 255u;
    float light = mix(0.82, 1.12, float(tone & 15u) / 15.0);
    float hue = float(tone >> 4u) / 15.0;
    vec3 green = mix(vec3(0.95, 0.99, 0.99), vec3(1.15, 1.03, 0.86), min(hue / 0.35, 1.0));
    green = mix(green, vec3(1.72, 1.20, 0.74), max(hue - 0.35, 0.0) / 0.65);
    v_tint = vec4(light * green, mix(light, 1.0, 0.4));

    // El rectangulo, pegado a lo que mas sobresale: desde la camara cubre todo lo de detras.
    ImpostorView quad = impostorView(azimuth, elevation, radius, half_height);
    vec2 corner = vec2(float(gl_VertexIndex & 1), float((gl_VertexIndex >> 1) & 1));
    vec2 extent = quad.extent + length(v_sway.xy) + 0.02 * radius;
    v_from = quad.toward * quad.reach + quad.right * ((corner.x * 2.0 - 1.0) * extent.x) +
             quad.up * ((1.0 - corner.y * 2.0) * extent.y);
    v_ray = parallel ? -backward : center + v_from - camera.position.xyz;
    v_tile = corner * extent / quad.extent;
    v_center = vec4(center, yaw);
    v_size = vec4(radius, half_height, tree.size.y, local.y);
    gl_Position = camera.view_projection * vec4(center + v_from, 1.0);
    if (kPsx) gl_Position = psxSnap(gl_Position);
}
