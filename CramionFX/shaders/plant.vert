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

vec3 octDecode(vec2 e) {
    vec3 n = vec3(e.x, 1.0 - abs(e.x) - abs(e.y), e.y);
    if (n.y < 0.0) n.xz = (1.0 - abs(n.zx)) * vec2(n.x >= 0.0 ? 1.0 : -1.0, n.z >= 0.0 ? 1.0 : -1.0);
    return normalize(n);
}

vec3 swayed(vec3 p, vec3 base, float height, float flex, float phase, float leaf_phase, vec2 push, float press,
            float seconds) {
    // Lo alto se vence con el viento y con el empuje (en arco: al ladearse, baja).
    vec2 lean = (grassWind(base.xz, phase, seconds) * 0.55 + push) * height * flex;
    float drop = dot(lean, lean) / max(height * 1.6, 1e-3);
    p.xz += lean;
    p.y -= min(drop, p.y * 0.5);
    p.y *= 1.0 - press * 0.72 * flex;
    // El temblor de cada hoja.
    float flutter = in_anim.y * grass.tip_color.a;
    float w = seconds * (5.2 + 2.6 * leaf_phase) + leaf_phase * 37.0;
    p += vec3(sin(w), 0.55 * sin(w * 1.31 + 1.7), cos(w * 0.87)) * (flutter * 0.006 * flex) * (0.4 + height);
    return p;
}

void main() {
    PlantInstance item = items[order[gl_InstanceIndex]];
    GrassPlant kind = grass.plants[min((item.ids >> 8u) & 255u, uint(kMaxGrassPlants - 1))];
    vec4 shape = unpackUnorm4x8(item.shape);
    vec4 bent = unpackSnorm4x8(item.push);
    vec4 look = unpackUnorm4x8(item.look);
    float scale = shape.y * shape.y * 4.0;
    float yaw = shape.x * 6.2831853;
    vec3 ground = normalize(vec3(bent.z, sqrt(max(1.0 - dot(bent.zw, bent.zw), 0.05)), bent.w));

    vec2 burn = fireBurnAt(item.position, weather.fire_zones);
    scale *= 1.0 - 0.7 * smoothstep(0.05, 0.6, burn.x);

    float c = cos(yaw);
    float s = sin(yaw);
    vec3 p = in_position * scale;
    p = vec3(p.x * c - p.z * s, p.y, p.x * s + p.z * c);
    vec3 n = octDecode(in_normal);
    n = vec3(n.x * c - n.z * s, n.y, n.x * s + n.z * c);
    // En ladera, el pie sigue el suelo (lo rastrero, del todo) y lo alto sube recto.
    float height = max(kind.size.z * scale, 0.02);
    float upright = smoothstep(0.0, 0.35, p.y);
    p.y += -dot(p.xz, ground.xz) / max(ground.y, 0.3) * mix(1.0, 0.35, upright);

    float phase = look.x * 6.2831853;
    float leaf_phase = fract(in_anim.z + look.x);
    vec2 push = bent.xy * 1.5;
    vec3 now = swayed(p, item.position, height, in_anim.x, phase, leaf_phase, push, look.w, grass.wind.z);
    vec3 before = swayed(p, item.position, height, in_anim.x, phase, leaf_phase, push, look.w, grass.wind.w);
    vec3 world = item.position + now;

    // --- Color ---
    // Lo verde sigue el color del prado donde crece (el verde con el que se
    // pintaron las plantas pasa a ser el de la punta de la hierba) y su
    // estacion; lo seco, su color de paja. Los petalos, casi nada.
    vec3 color = in_color.rgb;
    vec3 shift = clamp(grass.tip_color.rgb / vec3(0.40, 0.50, 0.22), vec3(0.55), vec3(1.6));
    color *= mix(vec3(1.0), shift, in_look.z * 0.72);
    float luma = dot(color, vec3(0.3, 0.59, 0.11));
    vec3 straw = grass.dry_color.rgb * (luma / max(dot(grass.dry_color.rgb, vec3(0.3, 0.59, 0.11)), 0.05)) * 1.12;
    color = mix(color, straw, in_look.w * shape.z * 0.62);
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
    // prado (si no, el campo se llenaba de motas oscuras).
    float blend = max(hidden, 0.45 * smoothstep(18.0, 90.0, view_distance) * in_look.z);
    vec3 meadow = grassMeadowColor(grass.base_color.rgb, grass.tip_color.rgb, grass.dry_color.rgb, shape.z,
                                   (shape.w - 0.5) * 2.0, look.y, amount);
    color = mix(color, meadow, blend * (1.0 - smoothstep(0.0, 0.4, burn.x)));

    v_position = vec4(world, now.y);
    v_normal = vec4(n, hidden);
    v_color = vec4(clamp(color, 0.0, 1.0), in_color.a);
    v_uv = vec4(in_uv, in_look.xy);
    v_local = vec4(now, depth_in);
    v_plant = vec4(floor(in_anim.w * 255.0 + 0.5) + unpackUnorm4x8(item.light).x * 0.9, fract(in_anim.z + shape.w), ground.xz);
    gl_Position = camera.view_projection * vec4(world, 1.0);
    v_current_clip = camera.unjittered_view_projection * vec4(world, 1.0);
    v_previous_clip = camera.previous_view_projection * vec4(item.position + before, 1.0);
}
