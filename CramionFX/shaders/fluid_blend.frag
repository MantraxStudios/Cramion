#version 450
#extension GL_GOOGLE_include_directive : require

// Liquidos realistas: la superficie lisa. Cada pixel promedia las elipses que
// lo cubren en la cara de delante (cada una con su plano tangente), con un
// peso que cae a cero en su borde: ni bolas ni aristas, y sin desenfocar la
// imagen (no cambia al moverse la camara).

#include "fluid_surface_common.glsl"

layout(set = 0, binding = 23) uniform sampler2D fluid_front;

layout(location = 0) in vec3 v_world;
layout(location = 1) flat in vec4 v_center;
layout(location = 2) flat in vec4 v_normal;
layout(location = 3) flat in vec4 v_velocity;
layout(location = 4) flat in vec3 v_m0;
layout(location = 5) flat in vec3 v_m1;
layout(location = 6) flat in vec4 v_depth;

layout(location = 0) out vec4 out_normal;  // normal * peso, peso
layout(location = 1) out vec4 out_shape;   // (profundidad - la de delante) (m), cuerda (m), redondez, cuerpo; por peso
layout(location = 2) out vec4 out_motion;  // velocidad (m/s), aire o temperatura; por peso

float viewDepth(float depth) {
    return (ff.projection[3][2] - depth * ff.projection[3][3]) / (ff.projection[2][2] - depth * ff.projection[2][3]);
}

const float kGrow = 1.45;  // el mismo que el del cuadrado (FluidSurface.cpp)

void main() {
    float front = texelFetch(fluid_front, ivec2(gl_FragCoord.xy), 0).r;
    mat3 to_sphere = mat3(v_m0, vec3(v_m0.y, v_m1.x, v_m1.y), vec3(v_m0.z, v_m1.y, v_m1.z));
    vec3 ray = normalize(v_world - ff.camera.xyz);
    vec3 forward = -vec3(ff.view[0][2], ff.view[1][2], ff.view[2][2]);
    float front_z = viewDepth(front);
    float base_z = dot(v_world - ff.camera.xyz, forward);
    float per_metre = dot(ray, forward);

    // Elipse (gotas e hilos).
    vec3 o = to_sphere * (v_world - v_center.xyz);
    vec3 r = to_sphere * ray;
    float a = dot(r, r);
    float b = dot(o, r);
    float disc = b * b - a * (dot(o, o) - 1.0);
    float round_weight = 0.0;
    float round_z = 0.0;
    float chord = 0.0;
    vec3 round_normal = v_normal.xyz;
    if (disc > 0.0) {
        float s = sqrt(disc);
        float t = (-b - s) / a;
        chord = 2.0 * s / a;
        vec3 on_sphere = o + r * t;
        round_normal = normalize(to_sphere * on_sphere);
        round_z = base_z + t * per_metre;
        // Casi todo el peso: el borde de una gota es suyo.
        round_weight = 0.05 + 0.95 * clamp(disc / a * 1.5, 0.0, 1.0);
    }

    // Plano tangente (laminas y cuerpo).
    vec3 n = v_normal.xyz;
    float flat_weight = 0.0;
    float flat_z = 0.0;
    float cosine = dot(n, ray);
    if (cosine < -0.04) {
        vec3 surface_point = v_center.xyz + n * v_depth.x;
        float t = dot(n, surface_point - v_world) / cosine;
        vec3 q = v_world + ray * t - surface_point;
        q -= n * dot(n, q);
        vec3 p = to_sphere * q;
        float rho = dot(p, p) / (kGrow * kGrow);
        flat_weight = max(1.0 - rho, 0.0);
        flat_weight *= flat_weight;
        flat_z = base_z + t * per_metre;
    }

    float roundness = v_center.w;
    float flat_share = flat_weight * (1.0 - roundness);
    float round_share = round_weight * roundness;
    float weight = flat_share + round_share;
    if (weight < 1.0e-4) discard;
    float z = (flat_z * flat_share + round_z * round_share) / weight;
    vec3 normal = normalize(n * flat_share + round_normal * round_share + 1.0e-6 * n);

    // Solo la cara de delante: lo que queda mas atras no se mezcla.
    float reach = 0.75 * v_depth.z / clamp(-cosine, 0.3, 1.0);
    float apart = abs(z - front_z) / reach;
    if (apart >= 1.0) discard;
    weight *= (1.0 - apart * apart);
    if (chord <= 0.0) chord = v_depth.x;

    out_normal = vec4(normal, 1.0) * weight;
    out_shape = vec4(z - front_z, chord, roundness, v_normal.w) * weight;
    out_motion = v_velocity * weight;
}
