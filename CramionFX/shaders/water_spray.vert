#version 450
#extension GL_GOOGLE_include_directive : require

// Salpicaduras de las olas de orilla: donde el labio pega contra el agua y
// delante del rodillo saltan gotas, y de las grandes se levanta neblina que se
// lleva el viento.
//
// Sin memoria: cada instancia es una casilla del mundo alrededor de la camara.
// Cada poco nace en ella un punado de gotas, se busca la cresta mas cercana y,
// si alli rompe, vuelan (parabola); lo mismo se ve en cualquier instante.

layout(set = 0, binding = 0) uniform CameraBuffer {
    mat4 view;
    mat4 projection;
    mat4 view_projection;
    mat4 inverse_view_projection;
    vec4 position;
} camera;

#include "water_common.glsl"

layout(location = 0) out vec2 v_corner;  // -1..1
layout(location = 1) out vec4 v_look;    // x = cuanto se ve, y = 1 si es neblina, zw = que trozo del dibujo
layout(location = 2) out vec4 v_place;   // xyz del mundo, w = tamano (m)

const float kCell = 2.4;
const int kSide = 52;

void main() {
    gl_Position = vec4(0.0, 0.0, -1.0, 1.0);  // fuera, mientras no se diga otra cosa
    v_corner = vec2(0.0);
    v_look = vec4(0.0);
    v_place = vec4(0.0, 0.0, 0.0, 1.0);
    WaterBody b = water.bodies[push.body];
    float t = water.time_count.x;

    int slot = gl_InstanceIndex / (kSide * kSide);
    int i = gl_InstanceIndex - slot * kSide * kSide;
    bool mist = slot == 2;
    float life = mist ? 2.6 : 1.25;
    ivec2 cell = ivec2(floor((camera.position.xz - b.origin.xz) / kCell)) - kSide / 2 + ivec2(i % kSide, i / kSide);
    float turns = t / life + shoreHash(cell.x, cell.y + slot * 7919).x;
    int turn = int(floor(turns));
    float age = fract(turns) * life;
    vec2 h1 = shoreHash(cell.x * 3 + turn * 31, cell.y * 5 + slot * 13 + turn * 977);
    vec2 h2 = shoreHash(cell.x * 7 + turn * 53, cell.y * 11 + slot * 29 + turn * 449);
    vec2 h3 = shoreHash(cell.x * 13 + turn * 71, cell.y * 17 + slot * 37 + turn * 211);

    vec2 p = (vec2(cell) + h1) * kCell;
    ShoreSite site = shoreSiteAt(p);
    if (site.open <= 0.05 || site.depth > 4.0 * water.shore.y || site.depth < 0.02) return;
    ShoreSea sea = shoreSea(t - age, 1.0, 0.0);
    ShoreWave w = shoreWave(sea, site);
    if (abs(w.ahead) > 2.0 * kCell || w.over < 0.4) return;
    // A la cresta: detras de donde cae el labio (gotas) o encima de ella (neblina).
    p -= site.toward * (w.ahead - (mist ? (h2.x - 0.3) * 0.5 : 0.2 + h2.x * 1.5) * w.size);
    site = shoreSiteAt(p);
    if (site.open <= 0.05) return;
    w = shoreWave(sea, site);
    float size = w.size;
    float grand = smoothstep(0.65, 1.5, size);  // (de una ola de medio metro no se levanta neblina)
    float strength = mist ? grand * max(w.splash, 0.55 * w.roller) : max(w.splash, 0.42 * w.roller * smoothstep(0.12, 0.4, size));
    strength *= clamp(sea.power, 0.0, 1.5) * clamp(b.look.w * 2.0, 0.0, 1.0);
    if (h2.y > strength) return;

    // Hacia arriba y hacia delante; las gotas caen, la neblina se frena y se la lleva el viento.
    float up = sqrt(19.62 * max(size, 0.05) * (0.12 + 0.75 * h3.x * h3.x) * (0.4 + 0.6 * w.splash));
    float speed = shoreSpeed(site.depth);
    vec3 way = vec3(site.toward.x, 0.0, site.toward.y);
    vec3 side = vec3(-way.z, 0.0, way.x);
    vec3 velocity = way * speed * (mist ? 0.55 : 0.75 + 0.5 * h3.y) + side * (h1.x - 0.5) * 1.6 + vec3(0.0, mist ? up * 0.6 : up, 0.0);
    vec3 at = vec3(p.x + b.origin.x, b.origin.y + w.height, p.y + b.origin.z) + way * w.push;
    float span;
    float seen;
    if (mist) {
        vec3 wind = vec3(cos(b.wind.x), 0.0, sin(b.wind.x)) * 2.2;
        float slow = (1.0 - exp(-age * 2.6)) / 2.6;
        at += (velocity - wind) * slow + wind * age - vec3(0.0, 0.16 * age * age, 0.0);
        span = (0.35 + 0.60 * age) * (0.6 + 0.7 * size);
        seen = smoothstep(0.0, 0.3, age) * (1.0 - smoothstep(0.25 * life, life, age)) * 0.15 * grand;
    } else {
        at += velocity * age - vec3(0.0, 4.9 * age * age, 0.0);
        span = (0.10 + 0.26 * age) * (0.55 + 0.9 * min(size, 1.2)) * (0.6 + 0.8 * h3.y);
        seen = smoothstep(0.0, 0.05, age) * (1.0 - smoothstep(0.55 * life, life, age));
    }
    float away = length(at - camera.position.xyz);
    seen *= 1.0 - smoothstep(35.0, 0.5 * kCell * float(kSide), away);
    if (mist) seen *= smoothstep(3.0, 9.0, away);  // (pegada a la camara era un borron)
    if (seen <= 0.01) return;

    const vec2 kCorners[6] = vec2[](vec2(-1.0, -1.0), vec2(1.0, -1.0), vec2(1.0, 1.0), vec2(-1.0, -1.0), vec2(1.0, 1.0), vec2(-1.0, 1.0));
    v_corner = kCorners[gl_VertexIndex % 6];
    // Estirado en el sentido en que vuela.
    vec3 right = vec3(camera.view[0][0], camera.view[1][0], camera.view[2][0]);
    vec3 above = vec3(camera.view[0][1], camera.view[1][1], camera.view[2][1]);
    vec3 moving = mist ? side * 3.0 + velocity * 0.3 : velocity - vec3(0.0, 9.81 * age, 0.0);  // (la neblina, a lo largo de la cresta)
    vec2 flat_move = vec2(dot(moving, right), dot(moving, above));
    float run = length(flat_move);
    vec2 axis = run > 0.05 ? flat_move / run : vec2(0.0, 1.0);
    float longer = 1.0 + 0.22 * min(run, 4.0);
    vec2 corner = axis * v_corner.y * longer + vec2(axis.y, -axis.x) * v_corner.x;
    vec3 world = at + (right * corner.x + above * corner.y) * span;
    v_look = vec4(seen, mist ? 1.0 : 0.0, h1);
    v_place = vec4(world, span);
    gl_Position = camera.view_projection * vec4(world, 1.0);
}
