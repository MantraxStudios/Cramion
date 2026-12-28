#version 450
#extension GL_GOOGLE_include_directive : require

// Liquidos realistas: el rocio. Una particula suelta es demasiada agua para
// una sola gota (con 4 cm de separacion, medio decilitro): se dibuja como un
// punado de gotas pequenas de tamanos distintos que se van abriendo, algo
// estiradas en el sentido en que vuelan (lo que tarda en cerrar un obturador).
// Mismas salidas que fluid_splat.vert: valen sus mismos fragmentos.

#include "fluid_surface_common.glsl"

layout(std430, set = 0, binding = 9) readonly buffer Shapes { vec4 shapes[]; };

layout(push_constant) uniform Push {
    float grow;
    float forward;
    uint last;  // ultimo vec4 de las elipses: las sueltas van desde el final
} push;

layout(location = 0) out vec3 v_world;
layout(location = 1) flat out vec4 v_center;
layout(location = 2) flat out vec4 v_normal;
layout(location = 3) flat out vec4 v_velocity;
layout(location = 4) flat out vec3 v_m0;
layout(location = 5) flat out vec3 v_m1;
layout(location = 6) flat out vec4 v_depth;

const vec2 kCorners[6] = vec2[](vec2(-1.0, -1.0), vec2(1.0, -1.0), vec2(1.0, 1.0),
                                vec2(-1.0, -1.0), vec2(1.0, 1.0), vec2(-1.0, 1.0));

float unit(uint v) { return float(v >> 8u) * (1.0 / 16777216.0); }

void main() {
    uint drop = uint(gl_VertexIndex) / 6u;
    uint record = drop / kDropsPerParticle;
    uint k = drop % kDropsPerParticle;
    vec4 a = shapes[push.last - record * 2u];        // xyz, w numero al azar + tiempo suelta
    vec4 b = shapes[push.last - record * 2u - 1u];   // velocidad, material
    float d = ff.kernel.z;
    uint h = fluidPcg(uint(a.w) * 977u + k * 131071u + 7u);
    uint h2 = fluidPcg(h);
    uint h3 = fluidPcg(h2);
    uint h4 = fluidPcg(h3);
    float loose = fract(a.w);  // 0 recien suelta .. 1

    float size = unit(h4);
    float radius = d * mix(0.055, k == 0u ? 0.30 : 0.20, size * size * size) * ff.look.x;
    float z = 2.0 * unit(h) - 1.0;
    float turn = 6.2831853 * unit(h2);
    vec3 away = vec3(sqrt(max(1.0 - z * z, 0.0)) * vec2(cos(turn), sin(turn)), z).xzy;
    vec3 center = a.xyz + away * d * mix(0.25, 1.35, loose) * sqrt(unit(h3));

    vec3 v = b.xyz;
    float speed = length(v);
    vec3 along = speed > 1.0e-3 ? v / speed : vec3(0.0, 1.0, 0.0);
    float long_radius = radius + min(speed * 0.0025, radius * 2.0);

    vec3 to_eye = ff.camera.xyz - center;
    float eye_distance = length(to_eye);
    to_eye /= max(eye_distance, 1.0e-5);
    // Mas pequena que un pixel: unas pocas algo mayores en vez de todas a medias.
    float pixel = eye_distance * ff.viewport.w * 2.0 / abs(ff.projection[1][1]);
    float smallest = 0.62 * pixel;
    bool keep = true;
    if (radius < smallest) {
        float share = radius / smallest;
        keep = unit(fluidPcg(h4)) < share * share;
        long_radius *= smallest / radius;
        radius = smallest;
    }

    float ip = 1.0 / radius;
    float il = 1.0 / long_radius - ip;
    v_center = vec4(center, 1.0);
    v_normal = vec4(to_eye, 0.0);
    v_velocity = vec4(v, 0.0);
    v_m0 = vec3(ip + il * along.x * along.x, il * along.x * along.y, il * along.x * along.z);
    v_m1 = vec3(ip + il * along.y * along.y, il * along.y * along.z, ip + il * along.z * along.z);
    v_depth = vec4(radius, b.w, d, 0.0);

    vec3 flat_along = along - to_eye * dot(along, to_eye);
    float turned = length(flat_along);
    vec3 up = turned > 1.0e-3 ? flat_along / turned : normalize(abs(to_eye.y) < 0.99 ? cross(vec3(0.0, 1.0, 0.0), to_eye) : cross(vec3(1.0, 0.0, 0.0), to_eye));
    vec3 right = cross(up, to_eye);
    float half_up = sqrt(turned * turned * long_radius * long_radius + (1.0 - turned * turned) * radius * radius);
    vec2 corner = kCorners[uint(gl_VertexIndex) % 6u] * vec2(radius, half_up) * push.grow * 1.04;
    v_world = center + right * corner.x + up * corner.y + to_eye * (long_radius * push.grow + push.forward);
    gl_Position = ff.view_projection * vec4(v_world, 1.0);
    if (!keep || eye_distance < long_radius * 2.0 + push.forward + 0.02) gl_Position = vec4(0.0, 0.0, 2.0, 1.0);
}
