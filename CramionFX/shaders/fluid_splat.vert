#version 450
#extension GL_GOOGLE_include_directive : require

// Liquidos realistas: el cuadrado que cubre cada elipse de la superficie, de
// cara al ojo y girado con ella (6 vertices, sin buffer de vertices). Va
// delante de su punto mas cercano: asi la profundidad que escribe el
// fragmento nunca queda delante y la prueba de profundidad temprana vale.

#include "fluid_surface_common.glsl"

layout(std430, set = 0, binding = 9) readonly buffer Shapes { vec4 shapes[]; };

layout(push_constant) uniform Push {
    float grow;     // agrandar la elipse (la pasada de mezcla: que se solapen)
    float forward;  // adelantar el cuadrado (m)
} push;

layout(location = 0) out vec3 v_world;
layout(location = 1) flat out vec4 v_center;    // xyz, w redondez
layout(location = 2) flat out vec4 v_normal;    // xyz, w cuerpo
layout(location = 3) flat out vec4 v_velocity;  // xyz, w aire (o temperatura)
layout(location = 4) flat out vec3 v_m0;        // la elipse a la esfera unidad (simetrica)
layout(location = 5) flat out vec3 v_m1;
layout(location = 6) flat out vec4 v_depth;     // x semieje corto (m), y material, z separacion

const vec2 kCorners[6] = vec2[](vec2(-1.0, -1.0), vec2(1.0, -1.0), vec2(1.0, 1.0),
                                vec2(-1.0, -1.0), vec2(1.0, 1.0), vec2(-1.0, 1.0));

void main() {
    uint o = (uint(gl_VertexIndex) / 6u) * 5u;
    vec4 s0 = shapes[o];
    vec4 s1 = shapes[o + 1u];
    vec4 s2 = shapes[o + 2u];
    vec4 s3 = shapes[o + 3u];
    vec3 center = s0.xyz;
    vec3 to_eye = ff.camera.xyz - center;
    float eye_distance = length(to_eye);
    to_eye /= max(eye_distance, 1.0e-5);
    // Las laminas se ven por las dos caras; el cuerpo, solo la de fuera (la de
    // atras la pone el volumen).
    vec3 normal = s3.xyz;
    float facing = dot(normal, to_eye);
    if (s3.w < 0.5 && facing < 0.0) normal = -normal;

    mat3 shape = mat3(s1.x, s1.w, s2.x, s1.w, s1.y, s2.y, s2.x, s2.y, s1.z);
    mat3 to_sphere = inverse(shape);
    v_center = s0;
    v_normal = vec4(normal, s3.w);
    v_velocity = shapes[o + 4u];
    v_m0 = to_sphere[0];
    v_m1 = vec3(to_sphere[1].y, to_sphere[1].z, to_sphere[2].z);
    v_depth = vec4(s2.z, s2.w, ff.kernel.z, 0.0);

    vec3 right = normalize(abs(to_eye.y) < 0.99 ? cross(vec3(0.0, 1.0, 0.0), to_eye) : cross(vec3(1.0, 0.0, 0.0), to_eye));
    vec3 up = cross(to_eye, right);
    // Silueta: la elipse proyectada en (right, up) y sus dos ejes.
    vec3 a = shape * right;
    vec3 b = shape * up;
    float aa = dot(a, a), bb = dot(b, b), ab = dot(a, b);
    float middle = 0.5 * (aa + bb);
    float swing = length(vec2(0.5 * (aa - bb), ab));
    float angle = 0.5 * atan(2.0 * ab, aa - bb);
    vec2 axis = vec2(cos(angle), sin(angle));
    vec2 half_size = sqrt(max(vec2(middle + swing, middle - swing), vec2(1.0e-10))) * push.grow * 1.04;
    float near = length(shape * to_eye) * push.grow + push.forward;

    vec2 corner = kCorners[uint(gl_VertexIndex) % 6u] * half_size;
    vec2 turned = vec2(axis.x * corner.x - axis.y * corner.y, axis.y * corner.x + axis.x * corner.y);
    v_world = center + right * turned.x + up * turned.y + to_eye * near;
    gl_Position = ff.view_projection * vec4(v_world, 1.0);
    if ((s3.w >= 0.5 && facing < -0.35) || eye_distance < near + 0.02) gl_Position = vec4(0.0, 0.0, 2.0, 1.0);
}
