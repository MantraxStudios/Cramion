#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_GOOGLE_cpp_style_line_directive : enable

// Plantilla de fragmentos de los shaders de superficie del usuario
// (.crshader): calcula la superficie como skinned.frag (texturas y factores
// del material), se la pasa a `surface(inout Surface s)` para que la cambie y
// escribe el G-buffer con el resultado. Asi un shader propio recibe la luz,
// las sombras, los reflejos, la lluvia y los decals como cualquier material.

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

layout(set = 1, binding = 0) uniform sampler2D albedo_map;
layout(set = 1, binding = 1) uniform sampler2D metallic_roughness_map;
layout(set = 1, binding = 2) uniform sampler2D normal_map;
layout(set = 1, binding = 3) uniform sampler2D occlusion_map;
layout(set = 1, binding = 4) uniform sampler2D emissive_map;

// Debe coincidir con GpuSkinnedPush.
layout(push_constant) uniform PushConstants {
    mat4 model;
    vec4 base_color;
    vec4 emissive;
    vec4 material;  // x = metal, y = rugosidad, z = fuerza de la AO, w = escala normal
    uint bone_offset;
    float reflectance;
    uint pick_id;  // aqui: bloque de propiedades del material
    uint flags;
} push;

layout(location = 0) in vec3 v_normal;
layout(location = 1) in vec2 v_uv;
layout(location = 2) in vec4 v_tangent;
layout(location = 3) in vec3 v_world_position;
layout(location = 4) in vec4 v_current_clip;
layout(location = 5) in vec4 v_previous_clip;

const float kEmissiveIntensity = 6.0;

#define CRAMION_LIGHTMAP 1
#include "gbuffer_surface.glsl"
#include "lightmap_common.glsl"
#include "parallax_common.glsl"

const uint kFlagHeightMap = 1u << 3;
const uint kFlagParallaxShadow = 1u << 5;
// Color de vertice del modelo (blanco si no lo trae; lightmap_common.glsl).
#define VERTEX_COLOR v_color
// Datos propios de la instancia (registro de su hueco, lightmap_common.glsl).
#define INSTANCE_DATA(i) instanceData(uint(i))

#define CRAMION_FRAGMENT_STAGE 1
#include "surface_common.glsl"
#include "surface_user.glsl"

void main() {
    // Base tangente, como skinned.frag.
    vec3 n = normalize(v_normal);
    vec3 t = v_tangent.xyz - n * dot(n, v_tangent.xyz);
    vec3 normal = n;
    mat3 tbn = mat3(vec3(1, 0, 0), vec3(0, 1, 0), n);
    bool has_tangent = !kPsx && dot(t, t) > 1e-8;  // (en el PSX la tangente trae la UV x w: sin relieve)
    vec3 b = vec3(0.0);
    if (has_tangent) {
        t = normalize(t);
        b = cross(n, t) * (v_tangent.w < 0.0 ? -1.0 : 1.0);
    }

    // Parallax del mapa de alturas del material (G de occlusion_map), como
    // en el shader estandar: las texturas se leen en la UV desplazada, con
    // las derivadas de la original.
    vec2 uv_dx = dFdx(v_uv);
    vec2 uv_dy = dFdy(v_uv);
    vec3 pos_dx = dFdx(v_world_position);
    vec3 pos_dy = dFdy(v_world_position);
    vec2 uv = kPsx ? psxUv(v_uv, v_tangent.xy * gl_FragCoord.w) : v_uv;
    if ((push.flags & kFlagHeightMap) != 0u && has_tangent) {
        uv = applyParallax(occlusion_map, vec4(0.0, 1.0, 0.0, 0.0), push.emissive.w,
                           (push.flags & kFlagParallaxShadow) != 0u, v_uv, uv_dx, uv_dy, pos_dx, pos_dy,
                           v_world_position, t, b, n, surface_sun_shadow);
    }

    vec4 albedo = surfaceTexture(albedo_map, uv, uv_dx, uv_dy) *
                  vec4(pow(max(push.base_color.rgb, vec3(0.0)), vec3(1.0 / 2.2)), push.base_color.a);

    // Normal map.
    if (has_tangent) {
        vec2 xy = textureGrad(normal_map, uv, uv_dx, uv_dy).xy * 2.0 - 1.0;
        vec3 tangent_normal = vec3(xy, sqrt(max(1.0 - dot(xy, xy), 0.0)));
        float scale = push.material.w;
        tangent_normal.y = scale >= 0.0 ? -tangent_normal.y : tangent_normal.y;
        tangent_normal.xy *= abs(scale);
        tbn = mat3(t, b, n);
        normal = normalize(tbn * tangent_normal);
    }
    if (!gl_FrontFacing) {
        normal = -normal;
        n = -n;
        tbn[2] = -tbn[2];
    }

    vec4 metallic_roughness = surfaceTexture(metallic_roughness_map, uv, uv_dx, uv_dy);
    if (kPsx) surface_psx_light = gl_FrontFacing ? v_current_clip : v_previous_clip;

    Surface s;
    s.albedo = albedo.rgb;
    s.alpha = albedo.a;
    s.normal = normal;
    s.metallic = clamp(push.material.x * metallic_roughness.b, 0.0, 1.0);
    s.roughness = clamp(push.material.y * metallic_roughness.g, 0.0, 1.0);
    s.occlusion = mix(1.0, surfaceTexture(occlusion_map, uv, uv_dx, uv_dy).r, push.material.z);
    s.emission = toLinear(surfaceTexture(emissive_map, uv, uv_dx, uv_dy).rgb) * push.emissive.rgb;
    s.refraction = 0.0;  // (en el G-buffer no hay escena que desviar)
    s.translucency = 0.0;
    s.uv = uv;
    s.worldPosition = v_world_position;
    s.vertexNormal = n;
    s.viewDirection = normalize(camera.position.xyz - v_world_position);

    surface(s);

    // Lamina fina: el modelo de las hojas del follaje (foliage.frag), que deja
    // pasar la luz de la otra cara.
    if (s.translucency > 0.0) {
        surface_shading = vec4(3.0 / 255.0, 0.25, clamp(s.translucency, 0.0, 1.0), 0.1);
    }

    // Parametros por instancia (MeshRenderer) sobre lo que deje el shader:
    // tinte (lineal, al sRGB del albedo), escala de la emision y disolucion
    // por tramado con opacidad < 1.
    vec4 instance_tint = instanceTint();
    s.albedo *= pow(instance_tint.rgb, vec3(1.0 / 2.2));
    // Color de vertice pedido por el MeshRenderer (como en skinned.frag).
    if (instanceVertexColor()) s.albedo *= pow(v_color.rgb, vec3(1.0 / 2.2));
    s.emission *= instanceEmission();
    bool cut_out = s.alpha < 0.5 || instanceDissolve(instance_tint.a, gl_FragCoord.xy, camera.jitter.xy) ||
                   lodFadeDiscard(gl_FragCoord.xy, camera.jitter.xy, (push.flags & (1u << 17)) != 0u);  // fundido de LOD (kFlagLodFadeOut)
    vec3 final_normal = normalize(s.normal);
    // Normal en espacio tangente (para el agua de la lluvia).
    vec3 tangent_normal = has_tangent ? normalize(transpose(tbn) * final_normal) : vec3(0.0, 0.0, 1.0);

#ifdef CRAMION_UNLIT
    // domain unlit: modelo 8 del G-buffer (disney_brdf.glsl, kShadingUnlit);
    // lighting.frag deja el color tal cual mas la emision (y la niebla).
    surface_shading = vec4(8.0 / 255.0, 0.0, 0.0, 0.0);
#endif
    setupLightmap(v_world_position, camera.position.xyz);
    // Para la vista de depuracion del color de vertice (si el modelo lo trae:
    // GpuSkinnedPush::kFlagVertexColor).
    if ((push.flags & (1u << 7)) != 0u) surface_vertex_color = v_color;
    surface_receive_decals = instanceReceivesDecals();
    if (kPsx) surface_psx_face = psxFace(v_world_position, n);
    writeSurface(vec4(clamp(s.albedo, 0.0, 1.0), s.alpha), n, final_normal, tangent_normal, n,
                 clamp(s.metallic, 0.0, 1.0), clamp(s.roughness, 0.04, 1.0), clamp(s.occlusion, 0.0, 1.0),
                 max(s.emission, vec3(0.0)) * kEmissiveIntensity, push.reflectance, v_world_position);
    writeVelocity(v_current_clip, v_previous_clip);
    // El recorte se hace al final: un discard antes dejaba sin definir las
    // derivadas (dFdx/dFdy, texturas con mipmap) de los vecinos del cuadro 2x2
    // en los bordes recortados, y writeSurface las usa (antialiasing
    // especular, decals).
    if (cut_out) discard;
}
