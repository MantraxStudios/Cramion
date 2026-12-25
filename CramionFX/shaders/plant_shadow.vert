#version 450
#extension GL_GOOGLE_include_directive : require

// Las plantas vistas desde el sol, en uno de sus tres mapas de sombra
// (TerrainPass::recordGrassShadow, plant_shadow.glsl): la misma malla en el mismo
// sitio y con el mismo viento que en plant.vert.

#define GRASS_SET 1
#include "grass_common.glsl"
#include "plant_common.glsl"
#include "plant_shape.glsl"

layout(push_constant) uniform ShadowPush {
    uint map;
} pc;

layout(set = 0, binding = 3) uniform WeatherBuffer {
    mat4 rain_view_projection;
    vec4 params;
    vec4 flood;
    vec4 decal_info;
    vec4 snow;
    vec4 fire_zones[4];
} weather;
#include "fire_burn.glsl"

layout(std430, set = 1, binding = 1) readonly buffer Instances {
    PlantInstance items[];
};
layout(std430, set = 1, binding = 3) readonly buffer Order {
    uint order[];
};

layout(location = 0) in vec3 in_position;
layout(location = 3) in vec2 in_uv;
layout(location = 4) in vec4 in_anim;  // flexibilidad, temblor, fase, material / 255

layout(location = 0) out vec2 v_uv;
layout(location = 1) flat out vec2 v_leaf;  // x = material, y = azar de la hoja

void main() {
    PlantInstance item = items[order[gl_InstanceIndex]];
    GrassPlant kind = grass.plants[min((item.ids >> 12u) & 255u, uint(kMaxGrassPlants - 1))];
    vec2 burn = fireBurnAt(item.position, weather.fire_zones);
    PlantPose pose = plantPose(item, kind.size.z, 1.0 - 0.7 * smoothstep(0.05, 0.6, burn.x));
    vec3 p = plantPlaced(pose, in_position, kind.body.x);
    float leaf_phase = fract(in_anim.z + unpackUnorm4x8(item.look).x);
    p = item.position + plantSwayed(pose, p, item.position, in_anim.x, leaf_phase, in_anim.y, grass.wind.z, kind.body.x);

    // Como en plantShadow().
    int map = int(pc.map);
    vec4 place = grass.shadow[2 + map];
    vec3 d = p - place.xyz;
    vec3 to_sun = cross(grass.shadow[0].xyz, grass.shadow[1].xyz);
    gl_Position = vec4(dot(d, grass.shadow[0].xyz) * place.w * 2.0, dot(d, grass.shadow[1].xyz) * grass.shadow[5][map] * 2.0,
                       0.5 - dot(d, to_sun) / (1.0 / place.w + grass.shadow[1].w), 1.0);
    v_uv = in_uv;
    v_leaf = vec2(floor(in_anim.w * 255.0 + 0.5), fract(in_anim.z + unpackUnorm4x8(item.shape).w));
}
