// Lluvia en la lente (composite.frag). Cada gota es una lente pequena: dentro se ve
// la escena entera del reves y encogida, con el borde oscuro porque alli la luz se
// va de lado. Dos clases: las quietas, que caen, se quedan y se van secando, y las
// que pesan, que bajan a tirones y dejan detras un rastro de gotitas.
//
// Todo en alturas de pantalla (x por el aspecto), y hacia abajo.

#ifndef LENS_RAIN_GLSL
#define LENS_RAIN_GLSL

vec3 lensHash(vec3 p) {
    p = fract(p * vec3(0.1031, 0.1030, 0.0973));
    p += dot(p, p.yxz + 33.33);
    return fract((p.xxy + p.yxx) * p.zyx);
}

// Suma una gota: `d` = del centro al punto, `r` = radio. xy de `drop` = hacia donde
// se dobla la vista, z = cuanto tapa, w = lo cerca que esta del borde.
void lensAdd(inout vec4 drop, vec2 d, float r, float pixel) {
    if (r <= pixel * 0.8) return;
    float away = length(d) / r;
    float cover = 1.0 - smoothstep(1.0 - min(2.0 * pixel / r, 0.6), 1.0, away);
    if (cover <= drop.z) return;
    drop = vec4(d / r, cover, away);
}

// Contorno: ninguna gota es un circulo (la gravedad la descuelga y el cristal la agarra).
vec2 lensShape(vec2 d, float r, vec3 seed) {
    float turn = atan(d.y, d.x);
    float wobble = 1.0 + 0.10 * sin(turn * 2.0 + seed.x * 6.28) + 0.07 * sin(turn * 3.0 + seed.y * 6.28);
    d.y += 0.18 * (abs(d.y) < r ? d.x * d.x / r : 0.0);
    return d * wobble;
}

// Gotas quietas: una por celda como mucho, cada una con su vida.
void lensStill(inout vec4 drop, vec2 p, float cell, float radius, float amount, float t, float layer, float pixel) {
    vec2 g = p / cell;
    vec2 id = floor(g);
    vec3 own = lensHash(vec3(id, layer));
    float life = mix(5.0, 14.0, own.x);
    float clock = t / life + own.y * 7.0;
    vec3 now = lensHash(vec3(id + floor(clock) * vec2(17.0, 31.0), layer + 3.0));
    float there = amount * 0.62 - now.z;  // (al secarse desaparecen una a una)
    if (there <= 0.0) return;
    float age = fract(clock);
    float r = radius * mix(0.35, 1.0, now.x * now.x) * smoothstep(0.0, 0.08, there) *
              smoothstep(0.0, 0.012, age) * (1.0 - 0.45 * age) * (1.0 - smoothstep(0.9, 1.0, age));
    vec2 middle = (id + mix(vec2(radius / cell), vec2(1.0 - radius / cell), vec2(now.y, fract(now.x * 13.7 + now.z * 5.1)))) * cell;
    lensAdd(drop, lensShape(p - middle, max(r, 1e-5), now), r, pixel);
}

// Las que resbalan: por columnas, agarrandose y soltandose.
void lensSliding(inout vec4 drop, inout float wiped, vec2 p, float width, float amount, float t, float layer, float pixel) {
    const float kTall = 0.9;
    float column = floor(p.x / width);
    vec3 own = lensHash(vec3(column, layer, 7.0));
    float rate = mix(0.05, 0.13, own.x);
    float beat = t * mix(0.5, 0.9, own.y) + own.z * 50.0;
    // (siempre hacia abajo: la derivada no llega a ser negativa)
    float slid = rate * (beat * 1.4 + 0.9 * sin(beat) + 0.25 * sin(beat * 2.3 + own.x * 6.28));
    float y = p.y - slid;
    float row = floor(y / kTall);
    vec3 now = lensHash(vec3(column, row, layer + 11.0));
    float there = amount * 0.55 - now.z;
    if (there <= 0.0) return;
    float r = width * mix(0.13, 0.24, now.x) * smoothstep(0.0, 0.1, there);
    float middle_y = (row + 0.72 + 0.18 * now.y) * kTall;
    // El camino es del cristal, no de la gota: el rastro se queda donde paso.
    float path = (column + 0.5 + 0.22 * (now.y - 0.5)) * width + width * 0.10 * sin(p.y * 17.0 + now.x * 20.0) +
                 width * 0.06 * sin(p.y * 41.0 + now.y * 20.0);
    vec2 d = vec2(p.x - path, y - middle_y);
    float above = -d.y;
    if (above > 0.0) {
        float long_ = kTall * 0.55;
        float fades = 1.0 - smoothstep(0.0, long_, above);
        // Lo que deja: gotitas repartidas por el camino, mas pequenas cuanto mas viejas.
        float step_ = width * 0.20;
        float bead = floor(p.y / step_);
        vec3 b = lensHash(vec3(column, bead, layer + 23.0));
        float small = r * mix(0.12, 0.42, b.x) * fades * step(0.35, b.y) * smoothstep(r, 2.0 * r, above);
        vec2 from = vec2(d.x - (b.z - 0.5) * r * 0.9, p.y - (bead + 0.5) * step_);
        lensAdd(drop, lensShape(from, max(small, 1e-5), b), small, pixel);
        wiped = max(wiped, fades * (1.0 - smoothstep(r * 0.55, r * 1.05, abs(d.x))));
        d.y *= mix(1.0, 0.55, smoothstep(0.0, r, above));  // la cola: alargada hacia arriba
    }
    lensAdd(drop, d, r, pixel);
}

// Donde se mira la escena (xy), cuanto manda la gota (z) y lo que se oscurece (w = factor).
vec4 lensRain(vec2 uv, float aspect, float pixel, float amount, float t) {
    vec2 p = vec2(uv.x * aspect, uv.y);
    vec4 drop = vec4(0.0);
    float wiped = 0.0;
    lensSliding(drop, wiped, p, 0.115, amount, t, 1.0, pixel);
    lensSliding(drop, wiped, p + vec2(0.061, 0.37), 0.072, amount * 0.8, t * 1.15, 2.0, pixel);
    if (drop.z < 0.99) {
        float left = amount * (1.0 - 0.9 * wiped);  // (la que baja se lleva las que encuentra)
        lensStill(drop, p, 0.110, 0.0210, left * 0.75, t, 31.0, pixel);
        lensStill(drop, p + 0.037, 0.046, 0.0085, left, t, 32.0, pixel);
        lensStill(drop, p + 0.013, 0.021, 0.0036, left * 0.9, t, 33.0, pixel);
    }
    if (drop.z <= 0.0) return vec4(uv, 0.0, 1.0);
    float r2 = min(dot(drop.xy, drop.xy), 1.0);
    vec2 bent = uv - drop.xy * vec2(1.0 / aspect, 1.0) * (0.10 + 0.20 * r2);
    bent = 1.0 - abs(1.0 - abs(bent));  // fuera de la pantalla no hay nada: como un espejo
    return vec4(bent, drop.z, 1.0 - 0.55 * smoothstep(0.62, 1.0, drop.w));
}

#endif
