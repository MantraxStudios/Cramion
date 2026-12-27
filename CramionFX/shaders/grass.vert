#version 450
#extension GL_GOOGLE_include_directive : require

// Una brizna de hierba sin malla: los vertices salen de gl_VertexIndex (dos
// por fila y la punta; TerrainGrass tiene los indices). Los tramos de cada
// lista los pone TerrainGrass segun el nivel del hardware.
//   - La hoja es una curva de Bezier: sube, se vence hacia su lado y la punta
//     cae; se mece con el viento (rachas que recorren el campo) y se aparta y
//     se aplasta con lo que la pisa (grass_cull.comp).
//   - Cuatro clases: hoja, paja, tallo con espiga y hoja rota.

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

// El principio de WeatherBuffer (gbuffer_surface.glsl): solo hasta las zonas
// de fuego. La hierba quemada se queda en rastrojo negro.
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

layout(std430, set = 1, binding = 1) readonly buffer Blades {
    GrassBlade blades[];
};

layout(push_constant) uniform Push {
    uint segments;  // tramos (sin la punta); del bit 8 en adelante, las briznas del manojo (0 = una)
} push;

layout(location = 0) out vec4 v_position;  // xyz mundo, w = 0 en la base, 1 en la punta
layout(location = 1) out vec4 v_normal;    // cara de la hoja, w = -1..1 de borde a borde (el nervio en 0)
layout(location = 2) out vec4 v_color;     // sRGB, w = metros de hierba por encima
layout(location = 3) out vec4 v_across;    // de lado a lado, w = lo tapado por la hierba que no se pinta (0..1)
layout(location = 4) out vec4 v_strand;    // hacia donde sube la hoja, w = metros por encima del pie
layout(location = 5) out vec4 v_current_clip;
layout(location = 6) out vec4 v_previous_clip;
layout(location = 7) flat out vec4 v_blade;  // xy = normal del suelo (x, z), z = clase + sol de su mata * 0.9, w = azar

struct Shape {
    vec3 base;
    vec2 facing;
    float height;
    float width;
    float lean;
    float droop;
    float phase;
    float twist;
    vec2 push;
    float press;
    uint kind;
};

// Punto de la brizna a la altura t (0..1) y al lado `side` (-1..1).
// `tangent`: hacia donde sube; `face_across`: de lado a lado de la hoja de verdad.
vec3 bladePoint(Shape s, float t, float side, float seconds, vec3 to_camera, float turn_to_camera, out vec3 tangent,
                out vec3 face_across) {
    // Hacia donde se vence, en alturas: su curva + el viento + el empuje.
    vec2 lean = s.facing * s.lean + grassWind(s.base.xz, s.phase, seconds) * (s.kind == kBladeSpike ? 0.8 : 1.0) + s.push;
    float amount = length(lean);
    if (amount > 1.05) {
        lean *= 1.05 / amount;
        amount = 1.05;
    }
    // Bezier: el pie, el codo y la punta (cuanto mas se vence, mas baja cae).
    float flat_down = 1.0 - s.press * 0.78;
    vec2 elbow = lean * 0.28;
    float elbow_y = 0.74 * flat_down;
    float tip_y = max(1.0 - 0.52 * amount * amount - s.droop * amount, 0.12) * flat_down;
    float a = 2.0 * (1.0 - t) * t;
    float b = t * t;
    vec3 point = vec3(elbow.x * a + lean.x * b, elbow_y * a + tip_y * b, elbow.y * a + lean.y * b);
    vec3 slope = vec3(elbow.x, elbow_y, elbow.y) * (1.0 - 2.0 * t) + vec3(lean.x, tip_y, lean.y) * t;
    tangent = normalize(slope + vec3(0.0, 1e-4, 0.0));

    // Perfil: estrecha en la base, lo mas ancho hacia el primer cuarto y
    // afilandose; la espiga, un tallo fino y el grano arriba.
    float w;
    if (s.kind == kBladeSpike) {
        float head = clamp((t - 0.8) / 0.2, 0.0, 1.0);
        w = mix(0.24, 0.16, t) + 0.62 * pow(max(sin(3.14159 * pow(head, 0.75)), 0.0), 0.8);
    } else if (s.kind == kBladeBroken) {
        w = (0.6 + 0.4 * smoothstep(0.0, 0.2, t)) * (1.0 - 0.25 * t);
    } else {
        w = (0.58 + 0.42 * smoothstep(0.0, 0.2, t)) * pow(max(1.0 - t, 0.0), 0.78);
    }

    // De lado a lado, con su giro a lo largo (y algo con el viento). Las que
    // quedan de canto se vuelven un poco hacia la camara, mas cuanto mas
    // lejos: de canto no taparian nada y parpadearian. La luz, la de su cara
    // sin volver: si no, todas miraban igual al sol y el campo quedaba plano.
    vec3 across = vec3(-s.facing.y, 0.0, s.facing.x);
    float spin = (s.twist + sin(seconds * 3.1 + s.phase) * 0.25 * grass.tip_color.a) * t;
    across = across * cos(spin) + cross(tangent, across) * sin(spin);
    face_across = across;
    if (s.kind == kBladeSpike) turn_to_camera = 1.0;
    across -= to_camera * (dot(across, to_camera) * turn_to_camera);
    across = normalize(across - tangent * dot(across, tangent) + vec3(1e-5, 0.0, 0.0));
    face_across = s.kind == kBladeSpike ? across : normalize(mix(face_across - tangent * dot(face_across, tangent), across, 0.25));
    return s.base + point * s.height + across * (side * w * s.width * 0.5);
}

void main() {
    GrassBlade blade = blades[gl_InstanceIndex];
    uint segments = push.segments & 255u;
    uint bunch = push.segments >> 8u;
    uint vid = uint(gl_VertexIndex);
    uint which = 0u;
    if (bunch > 0u) {
        which = vid >> 5u;
        vid &= 31u;
    }
    vec4 shape = unpackUnorm4x8(blade.shape);
    vec4 bent = unpackSnorm4x8(blade.push);
    float tone = float((blade.look >> 5u) & 31u) / 31.0;
    float lush = float((blade.look >> 10u) & 15u) / 15.0;
    float dry_amount = float((blade.look >> 14u) & 15u) / 15.0;
    float canopy = max(float((blade.look >> 18u) & 15u) / 7.5, 0.1) * grass.shape.x;  // el cesped de alrededor (m)
    float lit = float((blade.look >> 22u) & 15u) / 15.0;
    float chance = float(blade.look >> 28u) / 15.0;

    Shape s;
    s.kind = (blade.look >> 26u) & 3u;
    s.base = vec3(grass.origin.x + float(blade.xz & 65535u) / 128.0, blade.y, grass.origin.z + float(blade.xz >> 16u) / 128.0);
    float yaw = shape.x * 6.2831853;
    s.facing = vec2(cos(yaw), sin(yaw));
    s.height = shape.y * grass.shape.x * 2.5;
    s.width = grass.shape.z * shape.z * shape.z * 20.0;
    s.lean = shape.w * grass.shape.w * 1.5;
    s.droop = (0.1 + 0.5 * chance) * min(grass.shape.w * 1.6, 1.2);
    s.phase = float(blade.look & 31u) / 31.0 * 6.2831853;
    s.twist = (fract(chance * 5.3 + shape.x * 7.13) - 0.5) * 1.9;
    s.push = bent.xy * 1.5;
    s.press = clamp(length(s.push) / 1.2, 0.0, 1.0);
    if (bunch > 0u) {
        // Un manojo (calidad baja): unas cuantas briznas finas que nacen
        // juntas, cada una a su aire.
        vec4 r = grassRandom(ivec2(int(blade.xz & 65535u), int(blade.xz >> 16u)), 31u + which);
        vec2 apart = vec2(cos(r.x * 6.2831853), sin(r.x * 6.2831853)) * sqrt(r.y) * (segments > 1u ? 0.05 : 0.11);
        s.base += vec3(apart.x, -dot(bent.zw, apart) / sqrt(max(1.0 - dot(bent.zw, bent.zw), 0.05)), apart.y);
        yaw += (r.z - 0.5) * 3.0;
        s.facing = vec2(cos(yaw), sin(yaw));
        s.height *= mix(0.6, 1.1, r.w);
        s.width *= 1.25 / sqrt(float(bunch));
        s.lean *= mix(0.6, 1.4, r.y);
        chance = fract(chance + r.z * 0.7);
        if (which > 0u && s.kind == kBladeSpike) {
            s.kind = kBladeGrass;
            s.height *= 0.6;
        }
    }

    vec2 burn = fireBurnAt(s.base, weather.fire_zones);
    s.height *= 1.0 - 0.92 * smoothstep(0.05, 0.6, burn.x);

    // Nunca mas fina que ~3/4 de pixel: si no, de lejos parpadea y desaparece.
    // Con la posicion del pie: igual en este frame y en el anterior (los
    // vectores de movimiento no cambian).
    vec3 to_camera = camera.position.xyz - s.base;
    float view_distance = length(to_camera);
    float pixels_high = max(camera.jitter.w, 1.0);
    float meters_per_pixel = camera.projection[3][3] < 0.5
                                 ? 2.0 * view_distance / (abs(camera.projection[1][1]) * pixels_high)  // perspectiva
                                 : 2.0 / (abs(camera.projection[1][1]) * pixels_high);                // ortografica
    s.width = max(s.width, meters_per_pixel * 0.8);
    to_camera = normalize(vec3(to_camera.x, 0.0, to_camera.z) + vec3(1e-5, 0.0, 0.0));
    float turn_to_camera = mix(0.3, 0.92, smoothstep(4.0, 26.0, view_distance));

    // Vertice -> (altura, lado): dos por fila y la punta.
    uint row = vid >> 1u;
    float t = float(row) / float(segments + 1u);
    float side = row > segments ? 0.0 : ((vid & 1u) == 0u ? -1.0 : 1.0);
    if (s.kind == kBladeSpike) {
        t = 1.0 - pow(1.0 - t, 2.1);  // mas filas en la espiga
        if (segments == 0u && row == 0u) t = 0.78;  // de lejos, solo la espiga
    }
    // Desde arriba se ven de punta y taparian poco: algo mas anchas.
    s.width *= 1.0 + 0.7 * clamp((camera.position.y - s.base.y) / max(view_distance, 1e-3), 0.0, 1.0) * smoothstep(5.0, 18.0, view_distance);
    // Un triangulo tapa menos que la hoja que sustituye: mas ancho.
    if (segments == 0u) s.width *= s.kind == kBladeSpike ? 3.0 : 1.7;
    if (segments == 1u) s.width *= 1.15;

    vec3 strand;
    vec3 across;
    vec3 world = bladePoint(s, t, side, grass.wind.z, to_camera, turn_to_camera, strand, across);
    vec3 unused_strand;
    vec3 unused_across;
    vec3 previous = bladePoint(s, t, side, grass.wind.w, to_camera, turn_to_camera, unused_strand, unused_across);

    // --- Color ---
    // La brizna es casi toda de su color (el de la punta); el de la base solo
    // abajo: lo oscuro del pie ya lo pone la oclusion. Variacion como en un
    // prado de verdad (cuanta, "Variacion de color"): el tono de cada mata, las
    // manchas del campo, el brillo de cada brizna, puntas secas y paja.
    float amount = clamp(grass.base_color.a * 4.0, 0.0, 2.0);  // 1 con la variacion por defecto (0.25)
    vec3 green = mix(grass.base_color.rgb, grass.tip_color.rgb, smoothstep(0.0, 0.75, t));
    green = grassTone(green, (tone - 0.5) * 2.0, lush, amount);
    vec3 dry = mix(grass.base_color.rgb * 1.25, grass.dry_color.rgb, smoothstep(0.0, 0.9, t));
    dry = grassTone(dry, (tone - 0.5) * 1.4, lush, amount * 0.7);
    vec3 straw = grass.dry_color.rgb * mix(0.72, 1.12, t) * vec3(1.05, 1.0, 0.93);
    float tip_dry = smoothstep(0.62, 1.0, t) * step(0.55, chance) * 0.55 * min(amount, 1.0);
    if (s.kind == kBladeBroken) tip_dry = smoothstep(0.55, 0.95, t) * 0.8 * min(amount, 1.0);
    vec3 color = mix(green, dry, dry_amount);
    color = mix(color, straw, max(tip_dry, s.kind == kBladeDead ? min(amount, 1.0) * 0.9 : 0.0));
    // La vaina: palida y sin verde junto al suelo.
    color = mix(color, mix(color, straw, 0.45), 1.0 - smoothstep(0.0, 0.16, t));
    if (s.kind == kBladeSpike) {
        vec3 head = mix(grass.dry_color.rgb * vec3(0.93, 0.87, 0.73), grass.dry_color.rgb * vec3(0.76, 0.67, 0.55), tone);
        color = mix(mix(color, straw, 0.5) * 0.9, head, smoothstep(0.78, 0.84, t));
    }
    float brightness = (fract(shape.x * 91.7 + shape.y * 13.1) - 0.5) * grass.base_color.a;
    color = clamp(color * (1.0 + brightness), 0.0, 1.0);
    color = mix(color, vec3(0.05, 0.045, 0.04), smoothstep(0.0, 0.4, burn.x));

    float above = world.y - s.base.y;
    float depth_in = grassShadeHeight(canopy / grass.shape.x) * grass.shape.x * grassAbove(above / canopy);  // cesped por encima (m)
    // Lejos solo se pinta parte de la hierba: lo bajo de una brizna, que
    // taparian las que faltan, se va al color y a la luz del prado entero
    // (igual que el suelo de terrain.frag). Si no, las briznas sueltas se
    // verian enteras hasta el pie, oscuras sobre un prado claro.
    vec3 ground = normalize(vec3(bent.z, sqrt(max(1.0 - dot(bent.zw, bent.zw), 0.05)), bent.w));
    float mu_v = max(dot(normalize(camera.position.xyz - world), ground), 0.03);
    float missing = grassMissing(view_distance, grass.rings.y, grass.lists.w, grass.rings.w);
    float hidden = (1.0 - exp(-0.55 * grass.camera_pos.w / grass.shape.x * missing * depth_in / mu_v)) *
                   smoothstep(1.6 * grass.rings.y, 8.0 * grass.rings.y, view_distance);
    // Muy lejos cada una hace de todo un manojo: ni sus puntas brillan solas
    // (a contraluz el prado se llenaba de motas blancas).
    hidden = max(hidden, 0.75 * smoothstep(28.0, 95.0, view_distance));
    vec3 meadow = grassMeadowColor(grass.base_color.rgb, grass.tip_color.rgb, grass.dry_color.rgb, dry_amount,
                                   (tone - 0.5) * 2.0, lush, amount);
    color = mix(color, meadow, hidden * (1.0 - smoothstep(0.0, 0.4, burn.x)));
    vec3 face = cross(across, strand);
    v_position = vec4(world, t);
    v_normal = vec4(face, side);
    v_color = vec4(color, depth_in);
    v_across = vec4(across, hidden);
    v_strand = vec4(strand, above);
    v_blade = vec4(bent.zw, float(s.kind) + lit * 0.9, chance);
    gl_Position = camera.view_projection * vec4(world, 1.0);
    v_current_clip = camera.unjittered_view_projection * vec4(world, 1.0);
    v_previous_clip = camera.previous_view_projection * vec4(previous, 1.0);
    // Pipeline PSX (psx_common.glsl): la luz del suelo que pisa, por vertice.
    if (kPsx) {
        vec4 behind;
        psxVertexLight(world, ground, false, v_current_clip, behind);
        gl_Position = psxSnap(gl_Position);
    }
}
