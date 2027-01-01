#version 450
#extension GL_GOOGLE_include_directive : require

// Precipitacion (PrecipitationPass): lluvia, nieve, polvo, salpicaduras y el
// trazo de los rayos. No hay buffer de vertices: cada instancia es una
// particula (o un segmento del rayo) y sus 6 vertices forman un quad.
//
// Las particulas viven en una caja alrededor de la camara pero ancladas al
// mundo: su posicion es un punto al azar de la caja + lo que han caido + lo
// que las ha empujado el viento, envuelto (modulo) en la caja que rodea a la
// camara. Al moverse la camara las que salen por un lado entran por el otro.

#include "precipitation_common.glsl"
// Profundidad de la escena (salpicaduras sobre el suelo que se ve).
layout(set = 0, binding = 2) uniform sampler2D scene_depth;

layout(push_constant) uniform Push {
    int mode;   // 0 lluvia, 1 nieve, 2 polvo, 3 salpicaduras, 4 rayo, 5 cortinas de lluvia a lo lejos, 6 goteo de los bordes
    int count;
} push;

layout(location = 0) out vec4 v_color;
layout(location = 1) out vec2 v_uv;
layout(location = 2) flat out int v_mode;  // (el goteo usa las formas de la lluvia y de las salpicaduras)
layout(location = 3) out float v_age;
layout(location = 4) out vec4 v_sheet;  // cortinas: m a lo ancho y a lo largo, azar, s
layout(location = 5) out vec3 v_world;

const vec2 kCorners[6] = vec2[](vec2(-1.0, -1.0), vec2(1.0, -1.0), vec2(1.0, 1.0),
                                vec2(-1.0, -1.0), vec2(1.0, 1.0), vec2(-1.0, 1.0));

uint hashU(uint x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

vec3 hash3(uint i) {
    return vec3(hashU(i), hashU(i ^ 0x9e3779b9u), hashU(i ^ 0x85ebca6bu)) * (1.0 / 4294967295.0);
}

// Fuera de la pantalla (triangulo degenerado: no se rasteriza).
void hide() {
    gl_Position = vec4(-4.0, -4.0, 0.5, 1.0);
    v_color = vec4(0.0);
}

// Metros que mide un pixel a `distance` de la camara.
float pixelSize(float distance) {
    return 2.0 * distance * frame.right.w / max(frame.drift.w, 1.0);
}

vec3 worldFromDepth(vec2 uv, float depth) {
    vec4 p = frame.inverse_view_projection * vec4(uv * 2.0 - 1.0, depth, 1.0);
    return p.xyz / p.w;
}

// Quad a lo largo de `axis` (largo `len`) y de ancho `width`, de cara a la camara.
void emitRibbon(vec3 center, vec3 axis, float len, float width, vec2 corner) {
    vec3 to_camera = normalize(frame.camera.xyz - center);
    vec3 side = cross(axis, to_camera);
    side = dot(side, side) > 1e-6 ? normalize(side) : frame.right.xyz;
    vec3 world = center + axis * (corner.y * len * 0.5) + side * (corner.x * width * 0.5);
    gl_Position = frame.view_projection * vec4(world, 1.0);
    v_world = world;
}

// Lo que una gota manda hacia la camara: es una lente, asi que a contraluz brilla mucho mas que de frente. Con las farolas y
// los focos cercanos, cada uno con su cono.
vec3 waterLight(vec3 world) {
    vec3 away = normalize(world - frame.camera.xyz);
    vec3 total = frame.light.rgb + vec3(0.8, 0.85, 1.0) * frame.light.w;
    for (int i = 0; i < 12; ++i) {
        float range = frame.lamp_position[i].w;
        if (range <= 0.0) break;
        vec3 d = frame.lamp_position[i].xyz - world;
        float far = length(d);
        if (far >= range) continue;
        vec3 to_lamp = d / max(far, 1e-3);
        float ratio = far / range;
        float window = 1.0 - ratio * ratio * ratio * ratio;
        float power = window * window / (far * far + 1.0);
        float outer = frame.lamp_direction[i].w;
        if (outer > -1.5) {
            float cone = clamp((dot(-to_lamp, frame.lamp_direction[i].xyz) - outer) / max(frame.lamp_color[i].w - outer, 1e-3), 0.0, 1.0);
            power *= cone * cone;
        }
        float through = max(dot(away, to_lamp), 0.0);
        through *= through;
        through *= through;
        total += frame.lamp_color[i].rgb * power * (0.18 + 1.6 * through * through);
    }
    return total;
}

// Gotas de verdad: de 1 a 3,5 mm (muchas mas de las pequenas), cada una con la velocidad de caida de su tamano, y la raya
// que deja en 1/50 s de exposicion (un palmo, no un metro).
void rainDrop(uint id, vec2 corner) {
    vec3 seed = hash3(id * 3u);
    vec3 more = hash3(id * 3u + 91813u);
    const float radius = 14.0;
    const float height = 12.0;
    float t = frame.camera.w;
    float mm = 1.0 + 2.5 * more.x * more.x * more.x;
    float fall = 9.65 - 10.3 * exp(-0.6 * mm);
    vec3 box = vec3(radius * 2.0, height, radius * 2.0);
    vec3 box_min = frame.camera.xyz - vec3(radius, height * 0.45, radius);
    // El viento lleva mas a las pequenas, y ninguna cae igual que la de al lado.
    float carried = mix(1.15, 0.75, (mm - 1.0) / 2.5);
    vec3 stray = vec3(more.y - 0.5, 0.0, more.z - 0.5) * 0.9;
    vec3 velocity = frame.wind.xyz * carried + stray + vec3(0.0, -fall, 0.0);
    // (El empuje acumulado, entero: con el de cada una, al dar la vuelta saltarian.)
    vec3 p = seed * box + frame.drift.xyz + vec3(0.0, -fall * t, 0.0);
    vec3 world = box_min + mod(p - box_min, box);
    vec3 rel = world - frame.camera.xyz;
    float dist = length(rel);
    float fade = (1.0 - smoothstep(radius * 0.65, radius * 0.98, length(rel.xz))) * (1.0 - smoothstep(height * 0.42, height * 0.55, rel.y)) *
                 smoothstep(-height * 0.45, -height * 0.38, rel.y) * smoothstep(0.9, 2.2, dist);  // (pegada a la lente era una raya gruesa)
    if (fade <= 0.002) {
        hide();
        return;
    }
    // Ni bajo techo ni con la punta ya dentro de lo que tiene debajo (un tejado, un coche, el agua).
    vec3 tip = world + velocity * 0.013;
    if (exposure(tip, 0.12) < 0.5) {
        hide();
        return;
    }
    float size = mm * 0.001;
    // Muy cerca, desenfocada: mas ancha y mas tenue. Lejos, un pixel como poco, tambien mas tenue.
    float blurred = size + max(1.3 - dist, 0.0) * 0.006;
    float width = max(blurred, pixelSize(dist) * 1.1);
    float speed = length(velocity);
    float len = speed * 0.026 + width;
    float alpha = min((0.42 + 0.45 * more.x * more.x) * pow(size / width, 0.42), 0.7) * fade;
    emitRibbon(world, velocity / speed, len, width, corner);
    v_color = vec4(waterLight(world) * 1.45, alpha);
}

// La lluvia de 12 m en adelante: planos de cara a la camara, anclados al mundo, con sus rayas finas y un velo (las rayas las
// pinta el fragmento). Pasan a rachas.
void rainSheet(uint id, vec2 corner) {
    vec3 seed = hash3(id * 11u + 4021u);
    const float radius = 58.0;
    float t = frame.camera.w;
    vec3 box = vec3(radius * 2.0, 1.0, radius * 2.0);
    vec3 box_min = frame.camera.xyz - vec3(radius, 0.0, radius);
    vec3 p = seed * box + frame.drift.xyz;
    vec3 world = box_min + mod(p - box_min, box);
    world.y = frame.camera.y + 3.0 + 5.0 * (seed.y - 0.5);
    vec2 flat_rel = world.xz - frame.camera.xz;
    float dist = length(flat_rel);
    float fade = smoothstep(9.0, 18.0, dist) * (1.0 - smoothstep(radius * 0.72, radius * 0.98, dist));
    if (fade <= 0.002) {
        hide();
        return;
    }
    const float wide = 13.0;
    const float tall = 17.0;
    vec3 velocity = frame.wind.xyz + vec3(0.0, -7.0, 0.0);
    emitRibbon(world, normalize(velocity), tall, wide, corner);
    float gust = 0.55 + 0.45 * sin(t * 0.35 + (world.x + world.z) * 0.06 + seed.x * 3.0);
    v_sheet = vec4(corner.x * wide * 0.5, corner.y * tall * 0.5, seed.x * 91.0 + float(id), t);
    v_age = pixelSize(dist);
    v_color = vec4(waterLight(world), fade * gust * (0.35 + 0.65 * frame.amounts.x));
}

void fallingParticle(uint id, vec2 corner) {
    vec3 seed = hash3(id * 3u + uint(push.mode) * 7919u);
    float t = frame.camera.w;
    // Por tipo: radio y alto de la caja, velocidad de caida, tamano, opacidad.
    float radius;
    float height;
    float fall;
    float size;
    float alpha;
    vec3 tint = vec3(1.0);
    if (push.mode == 1) {
        radius = 18.0;
        height = 16.0;
        fall = 0.9 + 0.7 * fract(seed.y * 7.31);
        size = 0.010 + 0.016 * fract(seed.x * 13.7);
        alpha = 0.9;
    } else {
        radius = 26.0;
        height = 14.0;
        fall = 0.4 * seed.y - 0.15;
        size = 0.0035 + 0.004 * seed.x;
        alpha = 0.55;
        tint = vec3(0.85, 0.62, 0.38);
    }
    vec3 box = vec3(radius * 2.0, height, radius * 2.0);
    vec3 box_min = frame.camera.xyz - vec3(radius, height * 0.45, radius);
    vec3 velocity = frame.wind.xyz * (push.mode == 2 ? 1.15 : 1.0) + vec3(0.0, -fall, 0.0);
    vec3 p = seed * box + frame.drift.xyz * (push.mode == 2 ? 1.15 : 1.0) + vec3(0.0, -fall * t, 0.0);
    if (push.mode == 1) {
        // Los copos se mecen.
        float phase = seed.z * 40.0;
        p.x += sin(t * 1.3 + phase) * 0.35;
        p.z += cos(t * 1.1 + phase * 1.7) * 0.35;
        velocity.x += cos(t * 1.3 + phase) * 0.45;
        velocity.z -= sin(t * 1.1 + phase * 1.7) * 0.38;
    }
    vec3 world = box_min + mod(p - box_min, box);

    vec3 rel = world - frame.camera.xyz;
    float dist = length(rel);
    float fade = (1.0 - smoothstep(radius * 0.6, radius * 0.98, length(rel.xz))) *
                 (1.0 - smoothstep(height * 0.45, height * 0.55, rel.y)) *
                 smoothstep(-height * 0.45, -height * 0.35, rel.y) * smoothstep(0.3, 1.2, dist);
    if (fade <= 0.001 || exposure(world, 0.10) < 0.5) {
        hide();
        return;
    }

    // Ancho minimo de ~1 pixel (con menos opacidad: la misma "cantidad").
    float pixel = pixelSize(dist);
    float width = max(size, pixel * 0.85);
    alpha *= mix(1.0, size / width, 0.8);
    float speed = length(velocity);
    vec3 axis = speed > 1e-3 ? velocity / speed : vec3(0.0, -1.0, 0.0);
    // Estela del movimiento durante la exposicion.
    float len = max(width, speed * 0.016);
    alpha *= fade;

    emitRibbon(world, axis, len, width, corner);
    vec3 lit = frame.light.rgb + vec3(0.8, 0.85, 1.0) * frame.light.w;
    v_color = vec4(lit * tint, alpha);
}

// Una gota que revienta: seis piezas por golpe, un vaho pequeno a ras de suelo y cinco gotitas que saltan y caen.
void splash(uint id, vec2 corner) {
    const uint kPieces = 6u;
    uint hit = id / kPieces;
    uint piece = id % kPieces;
    const float kLife = 0.30;
    vec3 h0 = hash3(hit * 5u + 17u);
    float cycle_time = frame.camera.w / kLife + h0.x;
    float cycle = floor(cycle_time);
    float age = fract(cycle_time);
    vec3 h = hash3(hit * 7919u + uint(cycle) * 104729u);
    // Un punto del suelo, fijo en el mundo (con la camara en marcha no se va con ella): se busca su altura en lo que se ve.
    const float radius = 13.0;
    vec2 low = frame.camera.xz - vec2(radius);
    vec2 at = low + mod(h.xy * (radius * 2.0) - low, vec2(radius * 2.0));
    vec3 p = vec3(at.x, frame.camera.y - 1.7, at.y);
    vec2 uv = vec2(0.0);
    for (int i = 0; i < 3; ++i) {
        vec4 clip = frame.view_projection * vec4(p, 1.0);
        if (clip.w <= 0.01) {
            hide();
            return;
        }
        uv = clip.xy / clip.w * 0.5 + 0.5;
        if (any(lessThan(uv, vec2(0.002))) || any(greaterThan(uv, vec2(0.998)))) {
            hide();
            return;
        }
        float depth = textureLod(scene_depth, uv, 0.0).r;
        if (depth >= 1.0) {
            hide();
            return;
        }
        vec3 seen = worldFromDepth(uv, depth);
        if (i == 2) p = seen;
        else p.y = seen.y;
    }
    vec2 texel = vec2(2.0 / max(frame.amounts.w, 1.0), 2.0 / max(frame.drift.w, 1.0));
    vec3 px = worldFromDepth(uv + vec2(texel.x, 0.0), textureLod(scene_depth, uv + vec2(texel.x, 0.0), 0.0).r);
    vec3 py = worldFromDepth(uv + vec2(0.0, texel.y), textureLod(scene_depth, uv + vec2(0.0, texel.y), 0.0).r);
    vec3 n = cross(py - p, px - p);
    n = dot(n, n) > 1e-14 ? normalize(n) : vec3(0.0, 1.0, 0.0);
    if (n.y < 0.0) n = -n;
    float dist = length(p - frame.camera.xyz);
    if (n.y < 0.6 || dist > radius * 1.1 || exposure(p + vec3(0.0, 0.05, 0.0), 0.35) < 0.5) {
        hide();
        return;
    }
    float strength = 0.45 + 0.75 * h.z * h.z;
    float fade = frame.amounts.x * (1.0 - smoothstep(radius * 0.6, radius * 1.05, dist));
    vec3 lit = waterLight(p);
    if (piece == 0u) {
        // El vaho: un penacho de 2 a 5 cm que se abre y se va.
        float size = (0.018 + 0.045 * age) * strength;
        vec3 side = normalize(vec3(frame.right.x, 0.0, frame.right.z) + vec3(1e-4, 0.0, 0.0));
        vec3 world = p + n * 0.004 + side * (corner.x * size) + n * ((corner.y * 0.5 + 0.5) * size * 0.9);
        gl_Position = frame.view_projection * vec4(world, 1.0);
        v_age = age;
        v_color = vec4(lit * 1.2, 0.55 * fade * (1.0 - age) * (1.0 - age));
        return;
    }
    vec3 g = hash3(hit * 131u + piece * 977u + uint(cycle) * 7561u);
    float turn = 6.2831853 * (g.x + float(piece) * 0.2);
    vec3 out_way = vec3(cos(turn), 0.0, sin(turn));
    vec3 v = n * mix(0.6, 1.7, g.y) * strength + out_way * mix(0.25, 0.85, g.z) * strength;
    float s = age * kLife;
    vec3 world = p + v * s + vec3(0.0, -4.905 * s * s, 0.0);
    if (dot(world - p, n) < 0.0) {
        hide();
        return;
    }
    vec3 now = v + vec3(0.0, -9.81 * s, 0.0);
    float speed = max(length(now), 0.05);
    float size = mix(0.0013, 0.0030, g.y);
    float width = max(size, pixelSize(dist) * 1.05);
    emitRibbon(world, now / speed, speed * 0.012 + width, width, corner);
    v_age = -1.0;  // (gotita: como las que caen)
    v_color = vec4(lit * 1.5, 0.95 * fade * pow(size / width, 0.45) * (1.0 - age * age * 0.6));
}

vec3 rainToWorld(vec2 uv, float depth) { return (frame.inverse_rain * vec4(uv * 2.0 - 1.0, depth, 1.0)).xyz; }

// El agua que escurre y gotea por el borde de un tejado, un puente o un toldo: cada punto del mapa de lluvia pegado a una
// caida de mas de medio metro suelta gotas gordas que caen hasta lo que haya debajo y revientan.
void drip(uint id, vec2 corner) {
    if (frame.wind.w <= 0.0) {
        hide();
        return;
    }
    vec3 seed = hash3(id * 7u + 50021u);
    const float radius = 16.0;
    vec2 low = frame.camera.xz - vec2(radius);
    vec2 at = low + mod(seed.xy * (radius * 2.0) - low, vec2(radius * 2.0));
    vec2 uv = (frame.rain_view_projection * vec4(at.x, frame.camera.y, at.y, 1.0)).xy * 0.5 + 0.5;
    if (any(lessThan(uv, vec2(0.01))) || any(greaterThan(uv, vec2(0.99)))) {
        hide();
        return;
    }
    float top = textureLod(rain_map, uv, 0.0).r;
    // El lado por el que cae, a menos de 40 cm.
    vec2 step_uv = 0.4 * length(frame.rain_view_projection[0].xyz) * 0.5 * vec2(1.0);
    vec2 side = vec2(0.0);
    float below = top;
    for (int i = 0; i < 4; ++i) {
        vec2 way = i == 0 ? vec2(1.0, 0.0) : i == 1 ? vec2(-1.0, 0.0) : i == 2 ? vec2(0.0, 1.0) : vec2(0.0, -1.0);
        float d = textureLod(rain_map, uv + way * step_uv, 0.0).r;
        if (d > below) {
            below = d;
            side = way;
        }
    }
    float drop_height = (below - top) * frame.wind.w;
    if (drop_height < 0.5 || top <= 0.0) {
        hide();
        return;
    }
    vec2 in_uv = uv;
    vec2 out_uv = uv + side * step_uv;
    for (int i = 0; i < 4; ++i) {
        vec2 mid = (in_uv + out_uv) * 0.5;
        if ((textureLod(rain_map, mid, 0.0).r - top) * frame.wind.w < 0.25) in_uv = mid;
        else out_uv = mid;
    }
    vec3 edge = rainToWorld(in_uv, textureLod(rain_map, in_uv, 0.0).r);
    vec3 floor_at = rainToWorld(out_uv, below);
    edge.xz = mix(edge.xz, rainToWorld(out_uv, top).xz, 0.9);
    float fall = max(min(edge.y - 0.05 - floor_at.y, 40.0), 0.0);
    float seconds = sqrt(fall / 4.905);
    const float kBurst = 0.22;
    float period = seconds + kBurst + mix(1.6, 0.25, frame.amounts.x) * (0.3 + seed.z);
    float age = fract(frame.camera.w / period + seed.z * 17.0) * period;
    float dist = length(edge.xz - frame.camera.xz);
    float fade = 1.0 - smoothstep(radius * 0.7, radius * 0.98, dist);
    vec2 blown = frame.wind.xz * 0.06;
    if (age < seconds) {
        vec3 world = vec3(edge.x, edge.y - 0.05 - 4.905 * age * age, edge.z);
        world.xz += blown * age * age;
        if (world.y < frame.bolt_info.z) {
            hide();
            return;
        }
        float away = length(world - frame.camera.xyz);
        const float size = 0.0042;
        float width = max(size + max(1.3 - away, 0.0) * 0.005, pixelSize(away) * 1.1);
        v_mode = 0;
        emitRibbon(world, vec3(0.0, -1.0, 0.0), 9.81 * age * 0.018 + width * 2.0, width, corner);
        v_color = vec4(waterLight(world) * 1.5, min(0.9 * pow(size / width, 0.42), 0.85) * fade * smoothstep(0.2, 0.6, away));
        return;
    }
    float burst = (age - seconds) / kBurst;
    if (burst >= 1.0) {
        hide();
        return;
    }
    vec3 world = vec3(edge.x, floor_at.y + 0.004, edge.z);
    world.xz += blown * seconds * seconds;
    if (world.y < frame.bolt_info.z) {
        hide();
        return;
    }
    float size = 0.025 + 0.07 * burst;
    vec3 across = normalize(vec3(frame.right.x, 0.0, frame.right.z) + vec3(1e-4, 0.0, 0.0));
    world += across * (corner.x * size) + vec3(0.0, (corner.y * 0.5 + 0.5) * size, 0.0);
    v_mode = 3;
    v_age = burst;
    v_world = world;
    gl_Position = frame.view_projection * vec4(world, 1.0);
    v_color = vec4(waterLight(world) * 1.2, 0.6 * fade * (1.0 - burst) * (1.0 - burst));
}

void boltSegment(uint id, vec2 corner) {
    if (int(id) >= int(frame.bolt_info.y)) {
        hide();
        return;
    }
    vec4 a = frame.bolt[id * 2u];
    vec4 b = frame.bolt[id * 2u + 1u];
    vec3 center = (a.xyz + b.xyz) * 0.5;
    vec3 d = b.xyz - a.xyz;
    float len = length(d);
    float dist = length(center - frame.camera.xyz);
    // Ancho minimo de 2 pixeles: a kilometros el canal real (cm) no se veria.
    float width = max(a.w, pixelSize(dist) * 2.0) * 3.0;
    emitRibbon(center, d / max(len, 1e-3), len + width * 0.5, width, corner);
    if (gl_Position.w <= 0.0) {
        hide();
        return;
    }
    // En el cielo: detras de toda la geometria, delante del fondo.
    gl_Position.z = gl_Position.w * 0.999995;
    v_color = vec4(vec3(0.75, 0.82, 1.0) * frame.bolt_info.x * b.w * 60.0, 1.0);
}

void main() {
    uint id = uint(gl_InstanceIndex);
    vec2 corner = kCorners[gl_VertexIndex % 6];
    v_uv = corner;
    v_mode = push.mode;
    v_age = 0.0;
    v_sheet = vec4(0.0);
    v_world = vec3(0.0);
    if (push.mode == 4) {
        boltSegment(id, corner);
    } else if (push.mode == 3) {
        splash(id, corner);
    } else if (push.mode == 0) {
        rainDrop(id, corner);
    } else if (push.mode == 5) {
        rainSheet(id, corner);
    } else if (push.mode == 6) {
        drip(id, corner);
    } else {
        fallingParticle(id, corner);
    }
}
