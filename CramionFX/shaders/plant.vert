#version 450
#extension GL_GOOGLE_include_directive : require

// Plantas entre la hierba: las mallas de PlantGenerator, colocadas por
// plant_cull.comp. Se mecen con el mismo viento que las briznas (mas cuanto
// mas lejos del pie), tiemblan las puntas de las hojas y se apartan y
// aplastan con lo que las pisa.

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

#define GRASS_SET 1
#include "grass_common.glsl"
#include "plant_common.glsl"
#include "plant_shape.glsl"

layout(set = 0, binding = 3) uniform WeatherBuffer {
    mat4 rain_view_projection;
    vec4 params;
    vec4 flood;
    vec4 decal_info;
    vec4 snow;
    vec4 fire_zones[4];
} weather;
#include "fire_burn.glsl"
#include "psx_common.glsl"

layout(std430, set = 1, binding = 1) readonly buffer Instances {
    PlantInstance items[];
};
layout(std430, set = 1, binding = 3) readonly buffer Order {
    uint order[];
};

layout(location = 0) in vec3 in_position;
layout(location = 1) in vec2 in_normal;  // octaedrica (eje Y arriba)
layout(location = 2) in vec4 in_color;   // sRGB, a = oclusion
layout(location = 3) in vec2 in_uv;      // x -1..1 de borde a borde, y a lo largo
layout(location = 4) in vec4 in_anim;    // flexibilidad, temblor, fase, material / 255
layout(location = 5) in vec4 in_look;    // translucidez, rugosidad, cuanto sigue el tono del prado, cuanto se seca

layout(location = 0) out vec4 v_position;  // xyz mundo, w = metros sobre el pie
layout(location = 1) out vec4 v_normal;    // w = lo tapado por la hierba que no se pinta (0..1)
layout(location = 2) out vec4 v_color;     // sRGB, a = oclusion
layout(location = 3) out vec4 v_uv;        // xy = uv, z = translucidez, w = rugosidad
layout(location = 4) out vec4 v_local;     // desde el pie, xyz; w = metros de cesped por encima
layout(location = 5) out vec4 v_current_clip;
layout(location = 6) out vec4 v_previous_clip;
layout(location = 7) flat out vec4 v_plant;  // x = material + sol de las matas * 0.9, y = azar de la hoja, zw = normal del suelo (x, z)
layout(location = 8) flat out vec4 v_state;  // x = parte de los pixeles que pinta, y = 1: los otros (fundido entre niveles), z = 1: con volumen de mata, w = cuanto cede

vec3 octDecode(vec2 e) {
    vec3 n = vec3(e.x, 1.0 - abs(e.x) - abs(e.y), e.y);
    if (n.y < 0.0) n.xz = (1.0 - abs(n.zx)) * vec2(n.x >= 0.0 ? 1.0 : -1.0, n.z >= 0.0 ? 1.0 : -1.0);
    return normalize(n);
}

void main() {
    PlantInstance item = items[order[gl_InstanceIndex]];
    GrassPlant kind = grass.plants[min((item.ids >> 12u) & 255u, uint(kMaxGrassPlants - 1))];
    vec4 shape = unpackUnorm4x8(item.shape);
    vec4 look = unpackUnorm4x8(item.look);
    vec2 burn = fireBurnAt(item.position, weather.fire_zones);
    PlantPose pose = plantPose(item, kind.size.z, 1.0 - 0.7 * smoothstep(0.05, 0.6, burn.x));
    vec3 ground = pose.ground;
    vec3 p = plantPlaced(pose, in_position, kind.body.x);
    vec3 n = plantTurned(pose, octDecode(in_normal));
    float leaf_phase = fract(in_anim.z + look.x);
    vec3 now = plantSwayed(pose, p, item.position, in_anim.x, leaf_phase, in_anim.y, grass.wind.z, kind.body.x);
    vec3 before = plantSwayed(pose, p, item.position, in_anim.x, leaf_phase, in_anim.y, grass.wind.w, kind.body.x);
    vec3 world = item.position + now;

    // --- Color ---
    // Lo verde sigue el color del prado donde crece (el verde con el que se
    // pintaron las plantas pasa a ser el de la punta de la hierba) y su
    // estacion; lo seco, su color de paja. Los petalos, casi nada.
    vec3 color = in_color.rgb;
    // (Un arbusto pinta mucha pantalla: verde azulado en un prado dorado, cantaba.)
    bool bulky = kind.body.y > 0.5;
    float follow = bulky ? min(in_look.z * 2.3, 0.85) : in_look.z;
    float drying = bulky ? min(in_look.w * 1.6, 0.6) : in_look.w;
    vec3 shift = clamp(grass.tip_color.rgb / vec3(0.40, 0.50, 0.22), vec3(0.55), vec3(1.6));
    color *= mix(vec3(1.0), shift, follow * 0.72);
    float luma = dot(color, vec3(0.3, 0.59, 0.11));
    vec3 straw = grass.dry_color.rgb * (luma / max(dot(grass.dry_color.rgb, vec3(0.3, 0.59, 0.11)), 0.05)) * 1.12;
    color = mix(color, straw, drying * shape.z * 0.62);
    float amount = clamp(grass.base_color.a * 4.0, 0.0, 2.0);
    color = mix(color, grassTone(color, (shape.w - 0.5) * 2.0, look.y, amount), in_look.z);
    color *= kind.tint.rgb * (1.0 + (fract(shape.w * 7.0 + in_anim.z) - 0.5) * 0.16) * mix(1.0, 0.92, in_look.z);
    color = mix(color, vec3(0.05, 0.045, 0.04), smoothstep(0.0, 0.4, burn.x));

    // El cesped que le queda por encima, y lo que de el no pintan las briznas
    // (lejos son menos): lo bajo se va al color del prado, como en grass.vert.
    float canopy = max(look.z * 2.0, 0.02);
    float depth_in = canopy * grassAbove(now.y / canopy);
    vec3 to_camera = camera.position.xyz - world;
    float view_distance = length(to_camera);
    float missing = grassMissing(view_distance, grass.rings.y, grass.lists.w, grass.rings.w);
    float hidden = 1.0 - exp(-0.55 * grass.camera_pos.w / grass.shape.x * missing * depth_in /
                             max(dot(to_camera / max(view_distance, 1e-3), ground), 0.03));
    // Muy lejos cada planta son unos pocos pixeles: su color se acerca al del
    // prado (si no, el campo se llenaba de motas oscuras). Un arbusto se sigue
    // viendo como lo que es, y lo caido no se pone verde.
    float blend = max(hidden * (kind.body.x > 0.0 ? 1.0 : 0.6), 0.45 * smoothstep(18.0, 90.0, view_distance) * in_look.z * (1.0 - 0.7 * kind.body.y));
    vec3 meadow = grassMeadowColor(grass.base_color.rgb, grass.tip_color.rgb, grass.dry_color.rgb, shape.z,
                                   (shape.w - 0.5) * 2.0, look.y, amount);
    color = mix(color, meadow, blend * (1.0 - smoothstep(0.0, 0.4, burn.x)));

    v_position = vec4(world, now.y);
    v_normal = vec4(n, hidden);
    v_color = vec4(clamp(color, 0.0, 1.0), in_color.a);
    v_uv = vec4(in_uv, in_look.xy);
    v_local = vec4(now, depth_in);
    v_plant = vec4(floor(in_anim.w * 255.0 + 0.5) + unpackUnorm4x8(item.light).x * 0.9, fract(in_anim.z + shape.w), ground.xz);
    v_state = vec4(unpackUnorm4x8(item.light).yz, kind.body.y, kind.body.x);
    gl_Position = camera.view_projection * vec4(world, 1.0);
    v_current_clip = camera.unjittered_view_projection * vec4(world, 1.0);
    v_previous_clip = camera.previous_view_projection * vec4(item.position + before, 1.0);
    // Pipeline PSX (psx_common.glsl): la luz del suelo que pisa, por vertice.
    if (kPsx) {
        vec4 behind;
        psxVertexLight(world, ground, false, v_current_clip, behind);
        gl_Position = psxSnap(gl_Position);
    }
}
