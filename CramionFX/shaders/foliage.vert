#version 450
#extension GL_GOOGLE_include_directive : require

// Vegetacion instanciada (FoliagePass): la instancia sale de la lista de
// visibles (gl_InstanceIndex incluye el inicio de la lista), se gira, se
// escala y se mueve con un viento jerarquico (TreeGenerator: TreeVertex):
//   1. el tronco entero se inclina (mas arriba, mas);
//   2. cada rama principal gira sobre su pivote (donde nace del tronco), con
//      su fase y su flexibilidad: la rama, sus ramitas y sus hojas a la vez;
//   3. las hojas tiemblan sobre su normal (mas en la punta de la tarjeta) y
//      su normal gira con el temblor (el brillo y la luz parpadean como en
//      una copa de verdad, no se mueve una lamina rigida).
// Con `shadow` se proyecta con la matriz de la luz (cascadas).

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
#include "psx_common.glsl"

layout(std430, set = 1, binding = 0) readonly buffer Instances {
    FoliageInstance instances[];
};
layout(std430, set = 1, binding = 1) readonly buffer Visible {
    uint visible[];
};

// Igual que en foliage.frag (DrawPush de FoliagePass, 128 bytes).
layout(push_constant) uniform FoliagePush {
    mat4 light_view_projection;
    vec4 params;  // x segundos, y sombra (0/1), z viento, w segundos del frame anterior (en sombra, mapa lejano 0/1)
    vec4 offset;  // xyz origen flotante, w alfa con ruido en las hojas (0/1)
    vec4 sun;     // xyz hacia el sol (mundo), w distancia de las sombras
    vec4 look;    // x arboles realistas (0/1), y rumbos de las siluetas
} push;

layout(location = 0) in vec3 in_position;
layout(location = 1) in vec3 in_normal;
layout(location = 2) in vec4 in_color;  // rgb tinte x 0.5 (0.5 = la textura), a oclusion (copa incluida)
layout(location = 3) in float in_wind;  // balanceo del tronco: 0 = rigido (pie), 1 = punta de la copa
layout(location = 4) in vec2 in_uv;
layout(location = 5) in vec2 in_layer_flutter;  // x = capa de textura + 32 x superficie, y = temblor (0 = corteza)
layout(location = 6) in vec3 in_pivot;          // pivote de la rama principal
layout(location = 7) in vec4 in_anim;           // r fase rama, g flexibilidad, b fase hoja, a extra

layout(location = 0) out vec3 v_world_position;
layout(location = 1) out vec3 v_normal;
layout(location = 2) out vec4 v_color;
layout(location = 3) out vec4 v_current_clip;
layout(location = 4) out vec4 v_previous_clip;
layout(location = 5) out vec3 v_uv_layer;  // xy uv, z capa
layout(location = 6) out float v_leaf;
layout(location = 7) out float v_extra;     // corteza: musgo / pie oscuro; hoja: translucidez
layout(location = 8) out vec3 v_to_camera;
layout(location = 9) out float v_young;     // corteza joven (lisa; en el pino, anaranjada)
layout(location = 10) out float v_crown_sun; // hoja: luz del sol que entra en la copa (1 = toda)
layout(location = 11) flat out float v_fade;    // cambio de nivel de detalle (foliageEntryFade)
layout(location = 12) flat out int v_surface;   // de que es (kTreeSurface* de TreeGenerator.h; 0 = clasico)

// Giro de `v` alrededor del eje unitario `axis` (Rodrigues).
vec3 rotateAxis(vec3 v, vec3 axis, float angle) {
    float c = cos(angle);
    float s = sin(angle);
    return v * c + cross(axis, v) * s + axis * dot(axis, v) * (1.0 - c);
}

// Rafaga y temblor de la hoja en el instante t (los mismos que en animate).
float windPulse(float t, float tree_phase) {
    return 0.25 + 0.75 * foliageGust(t, tree_phase);
}

float leafFlutter(float t, float tree_phase) {
    float lp = in_anim.b * 6.2831853 + tree_phase;
    return sin(t * 7.3 + lp) * 0.6 + sin(t * 11.9 + lp * 1.7) * 0.4;
}

// Normal local de la hoja girada con su temblor: sobre el eje horizontal de
// la tarjeta (unos grados, mas en la punta y con mas viento).
vec3 flutterNormal(vec3 normal, float t, float tree_phase, float strength) {
    float tw = leafFlutter(t, tree_phase) * 0.45 * in_layer_flutter.y * strength * windPulse(t, tree_phase);
    vec3 axis = cross(normal, vec3(0.0, 1.0, 0.0));
    if (dot(axis, axis) <= 1e-4) return normal;
    return rotateAxis(normal, normalize(axis), tw);
}

// Posicion local (a escala 1, sin girar) movida por el viento en el instante t.
vec3 animate(vec3 p, vec3 normal, float t, float tree_phase, float strength, bool leaf, vec2 wind_dir_local) {
    float gust = foliageGust(t, tree_phase);
    float pulse = 0.25 + 0.75 * gust;

    // 3. Temblor de la hoja (antes de mover la rama: la hoja va con ella).
    if (leaf) {
        float lp = in_anim.b * 6.2831853 + tree_phase;
        float f = sin(t * 7.3 + lp) * 0.6 + sin(t * 11.9 + lp * 1.7) * 0.4;
        float side = sin(t * 5.1 + lp * 2.3);
        p += normal * (f * 0.03 * in_layer_flutter.y * strength * pulse);
        p.xz += wind_dir_local * (side * 0.012 * in_layer_flutter.y * strength * pulse);
    }

    // 2. Rama principal: gira sobre su pivote (sube y baja y se aparta del viento).
    float flex = in_anim.g;
    vec3 rel = p - in_pivot;
    float reach = length(rel);
    if (flex > 0.0 && reach > 1e-3) {
        float bp = in_anim.r * 6.2831853 + tree_phase;
        float swing = sin(t * 1.7 + bp) * 0.65 + sin(t * 2.9 + bp * 1.9) * 0.35;
        vec3 dir = rel / reach;
        // Eje horizontal perpendicular a la rama: la punta sube y baja.
        vec3 lift_axis = cross(dir, vec3(0.0, 1.0, 0.0));
        float la = length(lift_axis);
        float angle = flex * strength * (0.035 + 0.05 * gust) * swing;
        if (la > 1e-3) {
            rel = rotateAxis(rel, lift_axis / la, angle);
        }
        // Y se aparta en la direccion del viento (sin estirarse mucho).
        vec3 push_dir = vec3(wind_dir_local.x, 0.0, wind_dir_local.y);
        rel += push_dir * (reach * flex * strength * (0.012 + 0.03 * gust) * (0.6 + 0.4 * swing));
        p = in_pivot + rel;
    }

    // 1. El tronco: se inclina con el viento, mas arriba que abajo.
    vec2 sway = foliageSway(t, tree_phase, wind_dir_local);
    if (push.look.x > 0.5) {
        // Realista: el tronco apenas se mueve; la racha recorre la copa, asi que cada
        // parte llega a su tiempo (una onda de varios metros, de pocos centimetros).
        sway *= 0.42;
        float out_there = min(length(p.xz) * 0.22, 1.0);
        vec3 wave = vec3(dot(p, vec3(0.83, 0.41, 0.57)), dot(p, vec3(-0.52, 0.66, 0.71)), dot(p, vec3(0.61, 0.35, -0.87)));
        p += (sin(wave + t * vec3(1.31, 1.83, 1.57) + tree_phase * vec3(1.0, 1.7, 2.3)) * vec3(0.030, 0.022, 0.030)) *
             (out_there * strength * pulse);
    }
    p.xz += sway * in_wind * strength;
    // Al inclinarse baja un poco (no se estira).
    p.y -= dot(sway, sway) * in_wind * strength * strength * 0.15;
    return p;
}

void main() {
    uint entry = visible[gl_InstanceIndex];
    FoliageInstance inst = instances[foliageEntryInstance(entry)];
    v_fade = foliageEntryFade(entry);
    float yaw = foliageYaw(inst.packed);
    float scale = foliageScale(inst.packed);
    float tint = foliageTint(inst.packed);
    float c = cos(yaw), s = sin(yaw);
    vec3 base = inst.position - push.offset.xyz;
    bool leaf = in_layer_flutter.y > 0.0;

    // Viento en el espacio local del arbol (sin escala): la direccion del
    // mundo girada al reves que el arbol, asi todos se inclinan hacia el mismo lado.
    float t = push.params.x;
    float strength = push.params.z;
    float tree_phase = dot(inst.position.xz, vec2(0.071, 0.053));
    vec2 wind_world = normalize(vec2(0.8, 0.6));
    vec2 wind_local = vec2(c * wind_world.x - s * wind_world.y, s * wind_world.x + c * wind_world.y);
    // Arboles grandes, menos amplitud relativa (el tronco es mas rigido).
    vec3 local = in_position;
    if (strength > 0.0) {
        local = animate(in_position, in_normal, t, tree_phase, strength / sqrt(max(scale, 0.25)), leaf, wind_local);
    }
    local *= scale;
    vec3 rotated = vec3(c * local.x + s * local.z, local.y, -s * local.x + c * local.z);
    vec3 world = base + rotated;

    v_surface = int(in_layer_flutter.x / 32.0);
    v_uv_layer = vec3(in_uv, in_layer_flutter.x - 32.0 * float(v_surface));
    v_leaf = leaf ? 1.0 : 0.0;
    v_extra = in_anim.a;
    v_young = in_anim.b;  // hoja: el numero al azar de su tarjeta (foliage.frag, recorte)

    vec3 n = in_normal;
    if (leaf && strength > 0.0) n = flutterNormal(in_normal, t, tree_phase, strength / sqrt(max(scale, 0.25)));
    v_normal = vec3(c * n.x + s * n.z, n.y, -s * n.x + c * n.z);
    // Tono por arbol: algo mas claro u oscuro y, en las hojas, mas amarillo o
    // mas verde (la corteza varia menos).
    vec3 color = in_color.rgb * 2.0;
    if (v_surface != 0) {
        // Realista: cada arbol con su verde (en un bosque de verdad no hay dos iguales): 4
        // bits de claridad y 4 de matiz, del verde neutro al oliva y al pajizo del seco.
        uint tone = (inst.packed >> 20u) & 255u;
        float light = mix(0.82, 1.12, float(tone & 15u) / 15.0);
        float hue = float(tone >> 4u) / 15.0;
        vec3 green = mix(vec3(0.95, 0.99, 0.99), vec3(1.15, 1.03, 0.86), min(hue / 0.35, 1.0));
        green = mix(green, vec3(1.72, 1.20, 0.74), max(hue - 0.35, 0.0) / 0.65);
        color *= leaf ? light * green : vec3(mix(light, 1.0, 0.4));
    } else if (leaf) {
        color *= mix(0.84, 1.12, tint);
        float hue = fract(tint * 7.13);
        color *= vec3(mix(0.9, 1.14, hue), 1.0, mix(1.06, 0.86, hue));
    } else {
        color *= mix(0.9, 1.08, tint);
    }
    v_color = vec4(color, in_color.a);
    // Auto-sombra de la copa (foliage.frag la pone en surface_sun_shadow): la
    // normal de la hoja es casi la de la copa, asi que la cara que da la
    // espalda al sol queda dentro de su sombra; la oclusion de la copa
    // (in_color.a) dice cuanto follaje hay delante.
    v_crown_sun = mix(in_color.a, 1.0, smoothstep(-0.2, 0.7, dot(v_normal, push.sun.xyz)));
    v_world_position = world;
    v_to_camera = camera.position.xyz - world;
    v_current_clip = camera.unjittered_view_projection * vec4(world, 1.0);
    // La posicion del frame anterior con el viento de entonces (el vector de
    // movimiento del TAA sigue a las hojas y no las emborrona).
    vec3 previous_world = world;
    if (strength > 0.0 && push.params.y < 0.5 && push.params.w > 0.0) {
        vec3 prev_local = animate(in_position, in_normal, t - push.params.w, tree_phase, strength / sqrt(max(scale, 0.25)), leaf,
                                  wind_local) * scale;
        previous_world = base + vec3(c * prev_local.x + s * prev_local.z, prev_local.y, -s * prev_local.x + c * prev_local.z);
    }
    v_previous_clip = camera.previous_view_projection * vec4(previous_world, 1.0);
    gl_Position = push.params.y > 0.5 ? push.light_view_projection * vec4(world, 1.0)
                                      : camera.view_projection * vec4(world, 1.0);
    // Pipeline PSX (psx_common.glsl): la luz del vertice donde iba la velocidad
    // y, en la del frame anterior, la UV x w. Las hojas, las dos caras igual y
    // con algo de la que entra por detras: la copa no se queda negra.
    if (kPsx && push.params.y < 0.5) {
        vec4 behind;
        psxVertexLight(world, v_normal, false, v_current_clip, behind);
        if (leaf) v_current_clip += behind * 0.45;
        gl_Position = psxSnap(gl_Position);
        v_previous_clip = vec4(in_uv * gl_Position.w, 0.0, 0.0);
    }
}
