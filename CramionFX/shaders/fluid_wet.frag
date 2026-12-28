#version 450
#extension GL_GOOGLE_include_directive : require

// Liquidos realistas: lo que el liquido ha mojado hace poco queda mas oscuro y
// mas liso (Lagarde, "Physically based wet surfaces"), y se va secando. Va
// sobre el G-buffer (multiplica el color y la rugosidad): lo ven igual la luz,
// los reflejos y el trazado. Cada voxel del dominio guarda cuando se mojo por
// ultima vez (fluid_surface.comp, SCATTER).

#include "fluid_surface_common.glsl"

layout(std430, set = 0, binding = 36) readonly buffer WetTimes { uint wet_times[]; };  // ms del liquido + 1; 0 = nunca
layout(set = 1, binding = 4) uniform sampler2D g_depth;

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_albedo;
layout(location = 1) out vec4 out_normal;

float viewDepth(float depth) {
    return (ff.projection[3][2] - depth * ff.projection[3][3]) / (ff.projection[2][2] - depth * ff.projection[2][3]);
}

void main() {
    float depth = texelFetch(g_depth, ivec2(gl_FragCoord.xy), 0).r;
    vec2 uv = gl_FragCoord.xy * ff.viewport.zw;
    vec4 far_view = ff.inverse_projection * vec4(uv * 2.0 - 1.0, 0.5, 1.0);
    vec3 ray = mat3(ff.inverse_view) * (far_view.xyz / far_view.w);
    vec3 forward = -vec3(ff.view[0][2], ff.view[1][2], ff.view[2][2]);
    vec3 seen = ray * (viewDepth(depth) / max(dot(ray, forward), 1.0e-5));
    vec3 face = cross(dFdx(seen), dFdy(seen));
    if (depth >= 1.0) discard;
    face = dot(face, face) > 1.0e-20 ? normalize(face) : vec3(0.0, 1.0, 0.0);
    if (dot(face, seen) > 0.0) face = -face;
    vec3 world = ff.camera.xyz + seen;

    float cell = ff.wet.w;
    vec3 g = (world + face * cell * 0.35 - ff.domain_min.xyz) / cell - 0.5;
    ivec3 dims = ivec3(ff.wet.xyz + 0.5);
    if (any(lessThan(g, vec3(-1.0))) || any(greaterThan(g, vec3(dims)))) discard;
    ivec3 base = ivec3(floor(g));
    vec3 f = g - vec3(base);
    float now = ff.camera.w * 1000.0;
    float soaked = 0.0;  // mojado
    float film = 0.0;    // con agua corriendo por encima
    for (int k = 0; k < 8; ++k) {
        ivec3 o = ivec3(k & 1, (k >> 1) & 1, k >> 2);
        ivec3 c = base + o;
        if (any(lessThan(c, ivec3(0))) || any(greaterThanEqual(c, dims))) continue;
        uint when = wet_times[c.x + dims.x * (c.y + dims.y * c.z)];
        if (when == 0u) continue;
        vec3 w3 = mix(1.0 - f, f, vec3(o));
        float w = w3.x * w3.y * w3.z;
        float age = max(now - float(when - 1u), 0.0) * 0.001;
        soaked += w * exp(-age / max(ff.extras.z, 0.1));
        film += w * exp(-age / 1.2);
    }
    if (soaked < 0.02) discard;
    // Un borde irregular (el agua se extiende por los poros).
    float grain = fluidNoise3(world * 23.0) * 0.6 + fluidNoise3(world * 71.0) * 0.4;
    float wet = smoothstep(0.16, 0.50, soaked + (grain - 0.5) * 0.30);
    float gloss = smoothstep(0.10, 0.6, film + (grain - 0.5) * 0.25);
    if (wet < 0.004) discard;
    // (El color va en gamma: 0,76 es algo mas de la mitad de la luz.)
    out_albedo = vec4(vec3(mix(1.0, 0.74, wet)), 1.0);
    out_normal = vec4(1.0, 1.0, mix(1.0, mix(0.45, 0.14, gloss), wet), 1.0);
}
