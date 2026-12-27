#version 450
#extension GL_GOOGLE_include_directive : require

// Pasada de geometria de los modelos con esqueleto: skinning en la GPU.
//
// Cada vertice mezcla hasta cuatro matrices de hueso segun sus pesos. Las
// matrices estan en un storage buffer de longitud variable, compartido por
// todas las instancias: `bone_offset` dice donde empiezan las de esta.

layout(set = 0, binding = 0) uniform CameraBuffer {
    mat4 view;
    mat4 projection;
    mat4 view_projection;
    mat4 inverse_view_projection;
    vec4 position;
    mat4 unjittered_view_projection;
    mat4 previous_view_projection;
    vec4 jitter;
    uvec4 motion;  // x = primer hueso del frame anterior
} camera;

// Sin tamano fijo: el numero de huesos solo lo limita la memoria.
layout(std430, set = 0, binding = 1) readonly buffer BoneBuffer {
    mat4 bones[];
};

// Debe coincidir con GpuSkinnedPush (y con skinned.frag).
layout(push_constant) uniform PushConstants {
    mat4 model;
    vec4 base_color;
    vec4 emissive;
    vec4 material;
    uint bone_offset;
    float reflectance;
    uint pick_id;
    uint flags;  // bit 0: instanciado (lotes por material); bit 1: camara sin jitter (contorno)
} push;

layout(location = 0) in vec3 in_position;
layout(location = 1) in vec3 in_normal;
layout(location = 2) in vec2 in_uv;
layout(location = 3) in uvec4 in_joints;
layout(location = 4) in vec4 in_weights;
layout(location = 5) in vec4 in_tangent;

layout(location = 0) out vec3 v_normal;
layout(location = 1) out vec2 v_uv;
layout(location = 2) out vec4 v_tangent;
layout(location = 3) out vec3 v_world_position;  // para la lluvia (skinned.frag)
layout(location = 4) out vec4 v_current_clip;    // vectores de movimiento (sin jitter)
layout(location = 5) out vec4 v_previous_clip;
// Relieve teselado (skinned.tese): la posicion del frame anterior, para
// desplazarla igual que la de este.
layout(location = 6) out vec3 v_previous_world;
// UV de lightmap del modelo (set 1, binding 10; PLAN-LIGHTMAPS 1.6; el 9 es el tiling del material): una por
// vertice, unorm16x2 (u en los 16 bits bajos); 0xFFFFFFFF = sin lightmap.
// Solo con kFlagLightmap (lo estatico rigido con UV2).
layout(std430, set = 1, binding = 10) readonly buffer LightmapUvs {
    uint lightmap_uvs[];
};
layout(location = 7) out vec2 v_lightmap_uv;
layout(location = 8) flat out uint v_lightmap_slot;
const uint kFlagLightmap = 1u << 6;
// Hueco de la instancia en el buffer de huesos: ahi esta su registro con los
// parametros por instancia (tinte, opacidad, emision; lightmap_common.glsl).
layout(location = 9) flat out uint v_instance_slot;
// Color de vertice del modelo (set 1, binding 11: RGBA8 por vertice), solo
// con kFlagVertexColor; si no, blanco.
layout(std430, set = 1, binding = 11) readonly buffer VertexColors {
    uint vertex_colors[];
};
layout(location = 10) out vec4 v_color;
const uint kFlagVertexColor = 1u << 7;
// El punto en el objeto, sin animar: el detalle de cerca va pegado a el
// (close_detail.glsl).
#ifndef CRAMION_COMPAT
layout(location = 11) out vec3 v_local_position;
#endif
// Formas de mezcla (morph.comp, GpuSkinnedPush::kFlagMorphMotion): los
// vertices vienen ya deformados (buffer por instancia) y la posicion del frame
// anterior esta en el buffer de huesos (un vec4 por vertice, a partir de
// gl_InstanceIndex: el dibujo lleva ahi su primer vec4 como firstInstance).
const uint kFlagMorphMotion = 1u << 16;

#include "psx_common.glsl"

vec3 previousPosition() {
    if ((push.flags & kFlagMorphMotion) == 0u) return in_position;
    uint i = uint(gl_InstanceIndex) + uint(gl_VertexIndex);
    return bones[i >> 2u][i & 3u].xyz;
}

void main() {
    // Instanciado: push.model es la identidad y la matriz de mundo del actor
    // (modelo rigido de un hueso, ya multiplicada) esta en bones[instancia].
    uint base = (push.flags & 1u) != 0u ? uint(gl_InstanceIndex) : push.bone_offset;
    mat4 skin = in_weights.x * bones[base + in_joints.x] +
                in_weights.y * bones[base + in_joints.y] +
                in_weights.z * bones[base + in_joints.z] +
                in_weights.w * bones[base + in_joints.w];

    vec4 world_position = push.model * (skin * vec4(in_position, 1.0));

    // La parte 3x3 de modelo x huesos (la normal y la tangente se normalizan
    // en el fragment shader).
    mat3 to_world = mat3(push.model) * mat3(skin);
    // Las normales con la inversa traspuesta: con escala no uniforme (una caja
    // estirada, una esfera achatada, algo girado y escalado) la matriz tal
    // cual las inclinaba hacia el eje estirado y la luz caia mal. Va sobre la
    // matriz entera (modelo x huesos): en lo estatico instanciado el modelo es
    // la identidad y la escala del actor esta en el "hueso". Se usa la
    // matriz de cofactores (la inversa traspuesta por el determinante; la
    // normal se normaliza despues): sin division, y con escala 0 en un eje
    // (algo aplanado a proposito) da la normal de la cara plana. La tangente
    // si va con la matriz directa.
    mat3 normal_to_world = mat3(cross(to_world[1], to_world[2]), cross(to_world[2], to_world[0]),
                                cross(to_world[0], to_world[1]));
    // Sin girarla con determinante < 0 (espejo): los cofactores ya la dejan
    // del lado del orden de los vertices, que con escala negativa sale al
    // reves; el raster no cambia la cara delantera, asi que esa cara se ve
    // como trasera y el fragment (!gl_FrontFacing) la gira hacia fuera. Girarla
    // aqui tambien la dejaba mirando hacia dentro (doble giro).
    v_normal = normal_to_world * in_normal;
    v_tangent = vec4(to_world * in_tangent.xyz, in_tangent.w);
    v_uv = in_uv;
    v_world_position = world_position.xyz;
#ifndef CRAMION_COMPAT
    v_local_position = in_position;
#endif

    gl_Position = ((push.flags & 2u) != 0u ? camera.unjittered_view_projection : camera.view_projection) *
                  world_position;

    // El frame anterior: las mismas entradas, ya en el mundo, tras las de
    // este frame en el buffer de huesos.
    uint previous = camera.motion.x + base;
    mat4 previous_skin = in_weights.x * bones[previous + in_joints.x] +
                         in_weights.y * bones[previous + in_joints.y] +
                         in_weights.z * bones[previous + in_joints.z] +
                         in_weights.w * bones[previous + in_joints.w];
    v_current_clip = camera.unjittered_view_projection * world_position;
    vec4 previous_world = previous_skin * vec4(previousPosition(), 1.0);
    v_previous_clip = camera.previous_view_projection * previous_world;
    v_previous_world = previous_world.xyz;

    // Pipeline PSX (psx_common.glsl): la luz del vertice donde iba la velocidad
    // y, en el hueco de la tangente (aqui no hay normal maps), la UV x w.
    if (kPsx) {
        psxVertexLight(world_position.xyz, v_normal, false, v_current_clip, v_previous_clip);
        gl_Position = psxSnap(gl_Position);
        v_tangent = vec4(in_uv * gl_Position.w, 0.0, 0.0);
    }

    v_instance_slot = base;
    v_color = (push.flags & kFlagVertexColor) != 0u ? unpackUnorm4x8(vertex_colors[gl_VertexIndex]) : vec4(1.0);

    // Lightmap: su UV2 y el hueco de la instancia (el de su matriz en el
    // buffer de huesos: ahi esta su registro, lightmap_common.glsl).
    v_lightmap_uv = vec2(-1.0);
    v_lightmap_slot = 0xFFFFFFFFu;
    if ((push.flags & kFlagLightmap) != 0u) {
        uint packed = lightmap_uvs[gl_VertexIndex];
        if (packed != 0xFFFFFFFFu) {
            v_lightmap_uv = unpackUnorm2x16(packed);
            v_lightmap_slot = (push.flags & 1u) != 0u ? uint(gl_InstanceIndex) : push.bone_offset + 1u;
        }
    }
}
