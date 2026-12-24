#version 450
#extension GL_GOOGLE_include_directive : require

// Agua: la malla a su sitio en el mundo, desplazada por el oleaje.
//   Oceano: clipmap centrado en la camara (instancia = nivel; cada nivel con
//           el doble de separacion que el anterior), oleaje FFT.
//   Lago:   la misma malla, recogida en el borde de su rectangulo (cerca de la
//           camara, celdas de 10 cm: las ondas pequenas tambien tienen forma),
//           Gerstner.
//   Rio:    la cinta que llega hecha de la CPU, Gerstner suave.
// El fondo manda: cada ola se achica con la hondura que tiene debajo y muere
// en la orilla; cerca de la playa, las olas de orilla (shoreWave).

layout(set = 0, binding = 0) uniform CameraBuffer {
    mat4 view;
    mat4 projection;
    mat4 view_projection;
    mat4 inverse_view_projection;
    vec4 position;
} camera;

#include "water_common.glsl"

layout(location = 0) in vec3 in_position;
layout(location = 1) in vec2 in_uv;
layout(location = 2) in vec2 in_flow;
layout(location = 3) in vec3 in_slope;  // rio: desnivel, agua blanca, curva

layout(location = 0) out vec3 v_world_position;
layout(location = 1) out vec3 v_normal;
layout(location = 2) out vec2 v_uv;
layout(location = 3) out vec2 v_flow;
layout(location = 4) out vec2 v_grid;       // xz sin desplazar, relativo al agua (ruido que no se estira)
layout(location = 5) out float v_jacobian;  // < 1: crestas que rompen (espuma)
layout(location = 6) out float v_height;    // sobre el nivel del agua
layout(location = 7) flat out vec4 v_hole;  // xy = centro del nivel interior, z = medio lado (0 = no hay)
layout(location = 8) out float v_slope;     // rio: desnivel
layout(location = 9) out vec2 v_bed;        // x = nivel en reposo (y del mundo), y = hondura suave (m)
layout(location = 10) out vec2 v_river;     // rio: x = agua blanca (0..1), y = hacia que orilla empuja la curva (-1..1)

void main() {
    WaterBody b = water.bodies[push.body];
    float t = water.time_count.x;

    vec3 base;
    v_hole = vec4(0.0);
    float spacing = 1.0;
    if (push.mesh < 2u) {
        // Clipmap: el nivel `level` va pegado a una rejilla del doble de su
        // separacion (asi el siguiente nivel encaja); en su borde exterior los
        // vertices impares se funden con los pares (la malla del siguiente
        // nivel, sin grietas ni saltos).
        bool lake = push.mesh == 0u;
        int levels = lake ? int(push.levels) : int(water.ocean.z);
        int level = gl_InstanceIndex;
        float distance_out = 0.0;
        if (lake) {
            vec2 out_of = max(abs(lakeLocal(b, camera.position.xz)) - b.extent.xy, vec2(0.0));
            distance_out = length(out_of) * 0.5;
        }
        float s = oceanBaseSpacing(max(abs(camera.position.y - b.origin.y), distance_out)) * exp2(float(level));
        vec2 center = floor(camera.position.xz / (2.0 * s) + 0.5) * 2.0 * s;
        vec2 grid = in_position.xz;
        float r = max(abs(grid.x), abs(grid.y)) / 64.0;
        float morph = level < levels - 1 ? clamp((r - 0.72) / 0.2, 0.0, 1.0) : 0.0;
        vec2 odd = grid - 2.0 * floor(grid * 0.5);
        vec2 xz = center + (grid - odd * morph) * s;
        spacing = s * (1.0 + morph);
        if (level == levels - 1 && r > 0.999) {
            // Falda: el borde del ultimo nivel hasta el horizonte.
            xz = center + grid * s * 40.0;
            spacing = s * 4096.0;
        }
        if (lake) {
            // Lo que cae fuera se recoge en el borde del rectangulo.
            vec2 local = clamp(lakeLocal(b, xz), -b.extent.xy, b.extent.xy);
            float c = cos(b.origin.w);
            float si = sin(b.origin.w);
            xz = b.origin.xz + vec2(c * local.x + si * local.y, -si * local.x + c * local.y);
        }
        base = vec3(xz.x, b.origin.y, xz.y);
        if (level > 0) {
            float inner = s * 0.5;
            vec2 inner_center = floor(camera.position.xz / (2.0 * inner) + 0.5) * 2.0 * inner;
            v_hole = vec4(inner_center, 64.0 * inner, 0.0);
        }
    } else {
        base = in_position;
    }

    vec3 normal = vec3(0.0, 1.0, 0.0);
    float jacobian = 1.0;
    vec3 offset;
    vec2 p = base.xz - b.origin.xz;  // relativo al origen: no salta cuando el mundo se desplaza (origen flotante)
    float depth = push.mesh == 2u ? kDeepWater : waterDepthSmooth(base.xz, base.y);
    bool fft = push.mesh == 1u && oceanAvailable();
    if (fft) {
        // Con la camara a ras, la misma cuenta exacta que lensAbove.
        offset = water.lens.y > 0.5 && spacing < 0.25 ? oceanDisplacementExact(p, spacing, oceanShoal(depth))
                                                      : oceanDisplacementAt(p, spacing, oceanShoal(depth)).xyz;
    } else {
        float distance_to_camera = length(camera.position.xz - base.xz);
        offset = gerstnerWaves(b, p, t, max(distance_to_camera, 1.0), depth, normal, jacobian);
    }
    if (push.mesh < 2u) {
        vec2 params = shoreParams(b, push.mesh == 1u);
        if (depth < params.y * 7.0) {
            offset.y += shoreWave(p, depth, depthGradient(base.xz, base.y, depth), t, params.x, params.y,
                                  vec2(cos(b.wind.x), sin(b.wind.x))).height;
        }
    }
    vec3 world = base + offset;
    // Ondas de lo que cae o se mueve por el agua. El rio (vertices cada metro
    // y medio) solo las lleva en la normal.
    if (push.mesh < 2u) world.y += rippleAt(world.xz, base.y, spacing).x;

    v_world_position = world;
    v_normal = normal;
    v_uv = in_uv;
    v_flow = in_flow;
    v_grid = p;
    v_jacobian = jacobian;
    v_height = offset.y;
    v_slope = in_slope.x;
    v_river = in_slope.yz;
    v_bed = vec2(base.y, min(depth, kDeepWater));
    gl_Position = camera.view_projection * vec4(world, 1.0);
}
