// Olas de orilla: como llegan, se arman, rompen y suben por la arena.
//
// UN SOLO archivo para la GPU (lo incluye water_common.glsl) y la CPU (lo
// incluye WaterShore.cpp con los tipos de GLSL): lo que se ve y lo que flota
// salen de la misma cuenta. Por eso solo lleva lo que entienden los dos
// lenguajes: sin swizzles, sin `out` y con los decimales acabados en f.
//
// El mapa de llegada (WaterShore.cpp) dice, para cada sitio, cuanto tarda una
// ola en llegar a la orilla y a que punto de ella llega. Con eso cada ola es
// una cresta que viaja por ese mapa a la velocidad que le deja el fondo, se
// dobla con el y tiene en toda su vida la misma altura, el mismo retraso y el
// mismo sitio donde rompe: todo lo que cambia de una ola a otra (y a lo largo
// de la playa) sale de su numero y del punto al que llega.

const float kShoreGravity = 9.81f;
const float kShoreStill = 0.10f;  // m de hondura de mas: a la orilla se llega andando, no parado
const float kShoreFar = 11.0f;    // en alturas de ola: mas hondo, solo hay mar de fondo
const int kShoreCells = 256;      // celdas por lado del mapa de llegada

// El oleaje que llega a una playa.
struct ShoreSea {
    float time;     // s
    float period;   // s entre olas
    float height;   // altura al romper de una ola grande normal (m)
    float variety;  // 0 = todas iguales, 1 = como en la vida real
    float power;    // fuerza de la rotura: 1 = como en la vida real
    float lip;      // 1 = con el labio que vuelca, 0 = sin el (lo que flota)
    float grain;    // m que abarca quien pregunta: la pendiente es la media de ese trozo
    vec2 wind;      // hacia donde va el oleaje
};
// Un sitio de la costa.
struct ShoreSite {
    float travel;  // s que tarda una ola desde aqui a la orilla (negativo: tierra adentro)
    float depth;   // hondura suave (m); negativa en tierra
    float slope;   // pendiente de la playa a la que llega (m por m)
    float open;    // 0..1: el mar abierto que tiene delante
    vec2 foot;     // punto de la orilla al que llega (m, desde el origen del agua)
    vec2 toward;   // hacia donde va la ola aqui (unidad)
};

float shoreSquare(float x) { return x * x; }
// Velocidad de la ola con `depth` m de agua (m/s).
float shoreSpeed(float depth) { return sqrt(kShoreGravity * (max(depth, 0.0f) + kShoreStill)); }

// --- El mapa de llegada ---
// Dos niveles (celdas de 2 y 8 m) de dos capas: a = llegada (s), pie (x, z, desde la celda) y pendiente;
// b = hondura (m), mar abierto y, de las celdas de alrededor, la menor hondura y el mayor mar abierto.
vec4 shoreTexel(int layer, int x, int y);  // la lectura la pone cada lado

struct ShoreLook {
    vec4 a;
    vec4 b;
    vec2 out_to;   // hacia donde crece la llegada (mar adentro)
    float inside;  // 0..1: dentro de la ventana
};
// `window` = esquina (x, z) desde el origen del agua, lado de la celda (m), 1 si vale.
ShoreLook shoreLook(vec4 window, int level, vec2 p, float fade_from, float fade_to) {
    ShoreLook r;
    r.a = vec4(0.0f, p.x, p.y, 0.05f);
    r.b = vec4(60.0f, 0.0f, 60.0f, 0.0f);
    r.out_to = vec2(0.0f, 0.0f);
    r.inside = 0.0f;
    if (window.w < 0.5f) return r;
    float gx = (p.x - window.x) / window.z;
    float gy = (p.y - window.y) / window.z;
    float last = float(kShoreCells - 1);
    float margin = min(min(gx, last - gx), min(gy, last - gy));
    if (margin <= fade_from) return r;
    float cx = floor(gx + 0.5f);
    float cy = floor(gy + 0.5f);
    int x = int(cx);
    int y = int(cy);
    vec4 near_by = shoreTexel(level * 2 + 1, x, y);
    r.b = near_by;
    r.inside = smoothstep(fade_from, fade_to, margin);
    if (near_by.w <= 0.0f && near_by.x > 0.5f) return r;  // aqui no llega ninguna
    // Suavizado (B-spline de segundo grado): ni las crestas ni la linea del agua salen a escalones.
    float fx = gx - cx;
    float fy = gy - cy;
    vec4 a = vec4(0.0f, 0.0f, 0.0f, 0.0f);
    vec4 b = vec4(0.0f, 0.0f, 0.0f, 0.0f);
    vec2 slope = vec2(0.0f, 0.0f);
    for (int j = -1; j <= 1; ++j) {
        float wy = j == 0 ? 0.75f - fy * fy : 0.5f * shoreSquare(0.5f + float(j) * fy);
        float dy = j == 0 ? -2.0f * fy : float(j) * (0.5f + float(j) * fy);
        for (int i = -1; i <= 1; ++i) {
            float wx = i == 0 ? 0.75f - fx * fx : 0.5f * shoreSquare(0.5f + float(i) * fx);
            float dx = i == 0 ? -2.0f * fx : float(i) * (0.5f + float(i) * fx);
            vec4 here = shoreTexel(level * 2, x + i, y + j);
            a += here * (wx * wy);
            b += shoreTexel(level * 2 + 1, x + i, y + j) * (wx * wy);
            slope += vec2(dx * wy, wx * dy) * here.x;
        }
    }
    r.a = vec4(a.x, a.y + p.x, a.z + p.y, a.w);
    r.b = vec4(b.x, b.y, near_by.z, near_by.w);
    r.out_to = slope * (1.0f / window.z);
    return r;
}
ShoreSite shoreSite(vec4 window_near, vec4 window_far, vec2 p) {
    ShoreLook l = shoreLook(window_near, 0, p, 2.0f, 18.0f);
    if (l.inside < 1.0f) {
        ShoreLook f = shoreLook(window_far, 1, p, 2.0f, 12.0f);
        f.b = vec4(f.b.x, f.b.y * f.inside, f.b.z, f.b.w);
        l.a = mix(f.a, l.a, l.inside);
        l.b = mix(f.b, l.b, l.inside);
        l.out_to = mix(f.out_to, l.out_to, l.inside);
    }
    ShoreSite s;
    s.travel = l.a.x;
    s.foot = vec2(l.a.y, l.a.z);
    s.slope = clamp(l.a.w, 0.008f, 0.8f);
    s.depth = l.b.x;
    s.open = clamp(l.b.y, 0.0f, 1.0f);
    float steep = sqrt(dot(l.out_to, l.out_to));
    s.toward = steep > 1e-4f ? l.out_to * (-1.0f / steep) : vec2(1.0f, 0.0f);
    return s;
}

// --- Azar ---
uint shorePcg(uint v) {
    uint state = v * 747796405u + 2891336453u;
    uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}
// Dos numeros al azar (0..1) por el precio de uno.
vec2 shoreHash(int x, int y) {
    uint h = shorePcg(uint(x) ^ shorePcg(uint(y) + 0x9E3779B9u));
    return vec2(float(h & 0xFFFFu), float(h >> 16u)) * (1.0f / 65535.0f);
}
// (los de cuatro esquinas, con la fila de cada dos ya hecha)
vec2 shoreHashRow(int x, uint row) {
    uint h = shorePcg(uint(x) ^ row);
    return vec2(float(h & 0xFFFFu), float(h >> 16u)) * (1.0f / 65535.0f);
}
vec2 shoreNoise(vec2 p) {
    float cx = floor(p.x);
    float cy = floor(p.y);
    int i = int(cx);
    int j = int(cy);
    float u = p.x - cx;
    float v = p.y - cy;
    u = u * u * (3.0f - 2.0f * u);
    v = v * v * (3.0f - 2.0f * v);
    uint low = shorePcg(uint(j) + 0x9E3779B9u);
    uint high = shorePcg(uint(j + 1) + 0x9E3779B9u);
    return mix(mix(shoreHashRow(i, low), shoreHashRow(i + 1, low), u), mix(shoreHashRow(i, high), shoreHashRow(i + 1, high), u), v);
}

// --- Que ola es ---
// Lo suyo de la ola numero `n` en el punto `foot` de la orilla.
struct ShoreCrest {
    float delay;   // periodos que se retrasa (o se adelanta)
    float height;  // m al romper
    float big;     // su tamano entre las demas (0.1 .. 1.5; 0.63 de media)
    vec2 own;      // al azar, 0..1
};
ShoreCrest shoreCrest(ShoreSea sea, vec2 foot, float n) {
    ShoreCrest w;
    w.own = shoreHash(int(n), 911);
    // Vienen en series de 5 a 10, con las grandes en medio, y hay ratos mas tranquilos. El
    // reparto de alturas es el del mar (Rayleigh): muchas medianas y de vez en cuando una grande.
    float group = 0.5f - 0.5f * cos(6.2831853f * (n / 7.3f + 0.18f * sin(n * 0.23f)));
    float calm = 0.82f + 0.18f * clamp(sin(n * 0.067f + 1.3f) + 0.6f * sin(n * 0.171f + 2.0f), -1.0f, 1.0f);
    float rank = clamp(0.10f + 0.50f * group + 0.40f * w.own.x, 0.03f, 0.985f);
    w.big = 0.7071f * sqrt(-log(1.0f - rank)) * calm;
    // La cresta no es una pared: a lo largo de la playa sube, baja y se acaba (tramos de 15 a 60 m, con
    // picos cada pocos metros), y unos trozos llegan antes que otros.
    vec2 along = shoreNoise(foot * 0.037f + w.own * 731.0f);
    vec2 peaks = shoreNoise(foot * 0.16f + w.own * 517.0f);
    float part = (0.38f + 1.10f * smoothstep(0.18f, 0.80f, along.x)) * (0.78f + 0.44f * peaks.x);
    w.height = sea.height * mix(0.72f, w.big * part, sea.variety);
    w.delay = sea.variety * ((w.own.y - 0.5f) * 0.34f + (along.y - 0.5f) * 0.34f + (peaks.y - 0.5f) * 0.055f);
    return w;
}

// Por donde va la fila de olas en la orilla, en periodos: la ola `n` llega cuando pasa de `n` (mas su
// retraso). Entran algo de lado, asi que la rotura corre por la playa.
float shoreClock(ShoreSea sea, vec2 foot) {
    float late = dot(foot, sea.wind) * 0.07f + (shoreNoise(foot * 0.017f + vec2(5.0f, 3.0f)).x - 0.5f) * 2.2f * sea.variety;
    return (sea.time - late) / sea.period;
}

// --- Que forma tiene ---
// Segun lo que le queda de agua a la cresta. El numero de Iribarren (pendiente de la playa entre la
// de la ola) dice como rompe: en una playa tendida se derrama por la cresta, en una mas empinada el
// labio vuela y cae, y si es muy empinada la ola sube sin romper.
struct ShoreForm {
    float size;    // m de la cresta sobre el valle
    float front;   // m que ocupa la cara de delante
    float back;    // y la de atras
    float over;    // 0 = empieza a romper, 1 = el labio toca el agua; mas, es un rodillo
    float lead;    // m que se adelanta al caer
    float reach;   // m que vuela el labio
    float drop;    // m que cae
    float plunge;  // 0 = se derrama, 1 = vuelca
    float breaks;  // 0 = sube sin romper, 1 = rompe
};
float shoreIribarren(ShoreSea sea, float height, float slope) {
    return slope / sqrt(max(height, 0.02f) / (1.56f * sea.period * sea.period));
}
// 0 = rompe, 1 = la playa es tan empinada que sube sin romper.
float shoreSurge(float steep) { return smoothstep(3.3f, 5.5f, steep); }
// Hondura (m) a la que rompe una ola de `height` m.
float shoreLimit(float height, float slope) { return height / (0.78f + 0.45f * (1.0f - exp(-12.0f * slope))); }
// s que tarda en caer el labio de una ola de `height` m.
float shoreFall(float height) { return 0.44f * sqrt(max(height, 0.01f)); }
// Cuanto lleva rota (en caidas del labio) una ola de `height` m donde hay `depth` m de agua.
float shoreOver(float height, float slope, float depth) {
    float limit = shoreLimit(height, slope);
    float speed = sqrt(kShoreGravity * (limit + 0.5f * height));
    return clamp((limit - depth) / (max(slope, 0.012f) * speed * shoreFall(height)), -4.0f, 60.0f);
}
ShoreForm shoreForm(ShoreSea sea, float height, float slope, float depth) {
    ShoreForm f;
    float ratio = max(depth, 0.0f) / max(shoreLimit(height, slope), 1e-4f);
    float steep = shoreIribarren(sea, height, slope);
    float surge = shoreSurge(steep);
    f.plunge = smoothstep(0.30f, 0.95f, steep) * (1.0f - 0.6f * smoothstep(3.0f, 5.0f, steep));
    f.breaks = (1.0f - 0.8f * surge) * min(sea.power * 1.6f, 1.0f);
    f.over = shoreOver(height, slope, depth);
    // Al perder fondo se frena y crece; rota, va perdiendo altura con la hondura.
    float late = smoothstep(0.7f, 2.2f, f.over) * (1.0f - 0.75f * surge);
    float grown = height / sqrt(sqrt(max(ratio, 1.0f)));
    f.size = mix(grown, height * (0.13f + mix(0.80f, 0.60f, f.plunge) * min(ratio, 1.0f)), late);
    // Mar adentro es ancha y suave; al acercarse se afila, y la cara de delante mas que la de atras.
    float deep = max(depth, 0.05f);
    float natural = min(sqrt(1.3333f * deep * deep * deep / max(f.size, 0.01f)), 0.12f * shoreSpeed(depth) * sea.period);
    float sharp = 1.0f - smoothstep(1.0f, 3.2f, ratio);
    f.front = mix(mix(natural, height * mix(0.52f, 1.05f, smoothstep(1.0f, 1.7f, ratio)), sharp), 0.62f * f.size + 0.05f, late);
    f.back = mix(mix(natural, 1.9f * height, sharp), 2.8f * height, late);
    f.reach = height * (0.20f + 1.10f * f.plunge) * sea.power * (1.0f - 0.8f * surge);
    f.drop = f.size * mix(0.10f, 0.80f, f.plunge) * min(sea.power, 1.0f);
    f.lead = 0.8f * f.reach * smoothstep(1.4f, 2.7f, f.over);
    return f;
}

// Donde acaba lo que en calma estaba a `ahead` m por delante de la cresta: x = m hacia la orilla, y = m de
// altura. El labio es agua que sale despedida de lo alto de la cara de delante y cae: cada trozo lleva
// volando un tiempo distinto (la punta, en 0.45 anchos de la cara, el que mas), y debajo queda el hueco.
// Al tocar el agua el hueco se cierra y lo que era labio es la cara del rodillo.
float shoreLip(ShoreForm f, float v) {
    float closed = smoothstep(1.0f, 1.5f, f.over);
    float under = 1.0f - smoothstep(0.45f, 1.25f, v);
    float beyond = 1.0f - smoothstep(0.45f, 1.5f + 4.0f * f.reach / f.front, v);
    return smoothstep(-0.55f, 0.45f, v) * mix(under, beyond, closed) * clamp(f.over, 0.0f, 1.0f) * (1.0f - smoothstep(1.5f, 2.7f, f.over));
}
vec2 shoreProfile(ShoreForm f, float ahead, float lip) {
    float d = ahead - f.lead;
    float e = exp(clamp(d / (d > 0.0f ? f.front : f.back), -12.0f, 12.0f));
    float bell = 2.0f / (e + 1.0f / e);
    float flown = shoreLip(f, d / f.front) * lip;
    return vec2(f.reach * flown, max(f.size * bell * bell - f.drop * flown * flown, 0.0f));
}

// --- La superficie ---
struct ShoreWave {
    float height;   // m sobre el nivel del agua
    float push;     // m que la ola echa el agua hacia la orilla (el labio)
    float rise;     // cuanto suben por metro hacia la orilla: la altura ...
    float stretch;  // ... y el empuje
    float roller;   // 0..1: agua blanca que avanza
    float trail;    // 0..1: red de espuma que queda detras
    float crest;    // 0..1: la cresta, fina (la luz la atraviesa)
    float splash;   // 0..1: el labio cae justo aqui
    float ahead;    // de la ola mas cercana: m que le faltan a su cresta (negativo: ya paso) ...
    float size;     // ... su altura (m) ...
    float front;    // ... el ancho de su cara de delante (m) ...
    float over;     // ... cuanto lleva rota (caidas del labio) ...
    float age;      // ... eso mismo en segundos ...
    vec2 own;       // ... y su azar
    float drift;    // la red de espuma: m que el agua la ha llevado hacia la orilla desde que nacio ...
    vec2 seed;      // ... y de que ola es (cada una, su dibujo)
};
ShoreWave shoreCalm() {
    ShoreWave w;
    w.height = 0.0f;
    w.push = 0.0f;
    w.rise = 0.0f;
    w.stretch = 0.0f;
    w.roller = 0.0f;
    w.trail = 0.0f;
    w.crest = 0.0f;
    w.splash = 0.0f;
    w.ahead = 1000.0f;
    w.size = 0.0f;
    w.front = 1.0f;
    w.over = -4.0f;
    w.age = 0.0f;
    w.own = vec2(0.0f, 0.0f);
    w.drift = 0.0f;
    w.seed = vec2(0.0f, 0.0f);
    return w;
}
// Cuanto queda de ellas en este sitio: mar adentro son el oleaje de siempre.
float shoreLeft(ShoreSea sea, ShoreSite at) {
    if (sea.height < 0.004f) return 0.0f;
    return at.open * (1.0f - smoothstep(0.45f * kShoreFar, kShoreFar, at.depth / sea.height));
}
// s desde que la cresta `n` paso por aqui (negativo: aun no). Las grandes corren mas y alcanzan a las de
// delante cerca de la orilla.
float shoreSince(ShoreSea sea, ShoreSite at, ShoreCrest c, float phase, float n) {
    return (phase - n - c.delay) * sea.period - max(at.travel, 0.0f) * 0.10f * (c.big - 0.63f) * sea.variety;
}
// m que le faltan a la cresta para llegar aqui (negativo: ya paso), segun cuanto hace que paso (s). Cuesta arriba va cada
// vez mas despacio: contando solo la velocidad de aqui, en una playa empinada la cara de delante salia larga y plana.
float shoreAhead(ShoreSite at, float since) {
    float speed = shoreSpeed(at.depth);
    return -0.5f * since * (speed + clamp(speed - 0.5f * kShoreGravity * at.slope * since, 0.99f, 7.0f));
}
// La forma de una ola cuya cresta esta `ahead` m por detras de este sitio.
ShoreForm shoreFormAt(ShoreSea sea, ShoreSite at, float height, float ahead) {
    float reach = 5.0f * height + 1.0f;
    return shoreForm(sea, height, at.slope, at.depth + at.slope * clamp(ahead, -reach, reach));
}
ShoreWave shoreWave(ShoreSea sea, ShoreSite at) {
    ShoreWave w = shoreCalm();
    float left = shoreLeft(sea, at) * clamp(1.0f + at.depth / (0.10f * sea.height + 0.01f), 0.0f, 1.0f);  // (en tierra, ya es la lamina)
    if (left <= 0.0f) return w;
    float speed = shoreSpeed(at.depth);
    float gap = speed * sea.period;  // m entre dos olas
    float phase = shoreClock(sea, at.foot) + at.travel / sea.period;
    float first = floor(phase + 0.5f) - 1.0f;
    float deep = max(at.depth, 0.05f);
    float mean = 0.0f;
    float thickest = 0.0f;
    for (int i = 0; i < 3; ++i) {
        float n = first + float(i);
        ShoreCrest c = shoreCrest(sea, at.foot, n);
        float height = c.height * left;
        if (height < 0.008f) continue;
        float since = shoreSince(sea, at, c, phase, n);
        float ahead = shoreAhead(at, since);
        // El agua de la cresta sale de alrededor: entre ola y ola, un poco por debajo del nivel.
        mean += height * min(0.15f, 2.4f * height / gap) * clamp(at.depth / height, 0.0f, 1.0f) * max(1.0f - abs(phase - n), 0.0f);
        // Lo que deja detras: espeso al principio, luego una red que se abre y se borra.
        float gone = max(since, 0.0f);
        if (since > -0.12f && gone < 1.25f * sea.period && at.depth < 2.0f * height) {
            float broken = (1.0f - 0.8f * shoreSurge(shoreIribarren(sea, height, at.slope))) * min(sea.power * 1.6f, 1.0f) *
                           smoothstep(0.3f, 1.5f, shoreOver(height, at.slope, at.depth));
            float tail = broken * smoothstep(0.03f, 0.22f, height) * (0.62f * exp(-gone / 1.7f) + 0.36f * exp(-gone / 5.0f)) *
                         (1.0f - smoothstep(0.75f, 1.25f, gone / sea.period)) * smoothstep(-0.12f, 0.1f, since);
            w.trail = 1.0f - (1.0f - w.trail) * (1.0f - tail);
            if (tail > thickest) {
                // El agua de detras aun corre un poco con la ola; luego la resaca la devuelve y estira la red.
                thickest = tail;
                // (con lo que mide la ola entera: si dependiera de la hondura de aqui, junto a la orilla se estiraba en rayas)
                // (y despacio: cada sitio lleva un rato distinto, y con mas resaca la red salia estirada)
                w.drift = 1.2f * c.height * (1.0f - exp(-gone / 1.2f)) - 0.32f * sqrt(c.height) * gone * gone / (gone + 2.2f);
                w.seed = c.own;
            }
        }
        bool nearest = abs(ahead) < abs(w.ahead);
        if (nearest) {
            w.ahead = ahead;
            w.size = 0.0f;
            w.over = -4.0f;
            w.age = 0.0f;
            w.own = c.own;
        }
        // Lejos de su cresta ya no hay forma (menos de un milimetro).
        float wide = min(sqrt(1.3333f * deep * deep * deep / (0.55f * height)), 0.12f * gap);
        if (ahead > 4.5f * max(wide, 1.1f * height) + 2.2f * height || -ahead > 4.5f * max(wide, 2.8f * height)) continue;
        ShoreForm f = shoreFormAt(sea, at, height, ahead);
        float e = max(0.04f * f.front + 0.002f, 0.5f * sea.grain);
        vec2 p = shoreProfile(f, ahead, sea.lip);
        vec2 q = (shoreProfile(f, ahead + e, sea.lip) - shoreProfile(f, ahead - e, sea.lip)) * (0.5f / e);
        w.height += p.y;
        w.push += p.x;
        w.rise += q.y;
        w.stretch += q.x;
        // El agua blanca: nace en la punta del labio (o en la cresta, si se derrama), baja por la cara
        // de delante y rueda con la ola.
        float d = ahead - f.lead;
        float v = d / f.front;
        float white = f.breaks * smoothstep(mix(-0.5f, 0.45f, f.plunge), mix(0.7f, 1.15f, f.plunge), f.over);
        float down = smoothstep(0.0f, 1.4f, f.over);
        float cover = d > 0.0f ? 1.0f - smoothstep(mix(0.1f, 0.9f, down), mix(1.0f, 3.0f, down), v)
                               : 1.0f - smoothstep(0.15f, 2.6f, -d / (1.3f * f.size + 0.12f));
        float tip = shoreLip(f, v);
        float fringe = f.breaks * f.plunge * tip * tip * smoothstep(0.25f, 0.8f, f.over);
        w.roller = max(w.roller, max(white * cover, fringe * 0.85f));
        // El golpe del labio contra el agua.
        w.splash = max(w.splash, f.breaks * f.plunge * smoothstep(0.75f, 1.0f, f.over) * (1.0f - smoothstep(1.3f, 2.3f, f.over)) *
                                     exp(-shoreSquare((ahead - f.reach) / (0.7f * height + 0.05f))));
        float bell = clamp((p.y + f.drop * 0.2f) / max(f.size, 0.01f), 0.0f, 1.0f);
        w.crest = max(w.crest, bell * bell * clamp(f.size / max(sea.height, 0.05f) * 1.4f, 0.0f, 1.0f));
        if (nearest) {
            w.size = f.size;
            w.front = f.front;
            w.over = f.over;
            w.age = max(f.over, 0.0f) * shoreFall(height);
        }
    }
    w.height -= mean;
    return w;
}

// Cuanto se tuerce la cresta mas cercana (m que se adelanta por metro a lo largo de ella): no llega entera a la vez.
float shoreAskew(ShoreSea sea, ShoreSite at) {
    const float e = 1.5f;
    float n = floor(shoreClock(sea, at.foot) + at.travel / sea.period + 0.5f);
    vec2 side = vec2(-at.toward.y, at.toward.x) * e;
    vec2 one = at.foot + side;
    vec2 two = at.foot - side;
    float later = (shoreClock(sea, one) - shoreCrest(sea, one, n).delay) - (shoreClock(sea, two) - shoreCrest(sea, two, n).delay);
    return -later * sea.period * shoreSpeed(at.depth) * (0.5f / e);
}

// Cuanto hay que correr un vertice de la malla (m, hacia la orilla) para que se junten alrededor de la
// cresta: donde la ola se afila y vuelca hacen falta cuatro veces mas que en el resto.
float shoreGather(ShoreSea sea, ShoreSite at) {
    float left = shoreLeft(sea, at);
    if (left <= 0.0f) return 0.0f;
    float speed = shoreSpeed(at.depth);
    float phase = shoreClock(sea, at.foot) + at.travel / sea.period;
    float n = floor(phase + 0.5f);
    float move = 0.0f;
    float nearest = 1000.0f;
    for (int i = 0; i < 3; ++i) {
        float k = n + float(i) - 1.0f;
        ShoreCrest c = shoreCrest(sea, at.foot, k);
        float height = c.height * left;
        float ahead = shoreAhead(at, shoreSince(sea, at, c, phase, k));
        if (abs(ahead) >= nearest) continue;
        nearest = abs(ahead);
        ShoreForm f = shoreFormAt(sea, at, height, ahead);
        float d = ahead - f.lead - 0.2f * f.front;
        float wide = min(5.0f * height + 0.3f, 0.22f * speed * sea.period);
        float u = clamp(d / wide, -1.0f, 1.0f);
        float dense = 0.75f * smoothstep(-3.0f, -0.6f, f.over) * smoothstep(0.02f, 0.10f, height);
        move = -d * dense * shoreSquare(1.0f - u * u);
    }
    return move;
}

// --- La lamina que sube por la arena ---
struct ShoreWash {
    float level;   // m sobre el nivel: su superficie (-1000 = no hay)
    float lean;    // cuanto sube esa superficie por metro hacia tierra
    float film;    // 0..1: hay lamina
    float foam;    // 0..1: la espuma que lleva, sobre todo en el borde
    float left;    // 0..1: la que se queda en la arena cuando se va (y el cordon de donde llego)
    float mark;    // m sobre el nivel hasta donde esta mojada la arena (baja al secarse)
    float shine;   // 0..1: pelicula de agua que aun brilla
    float drag;    // el dibujo de la espuma: m, desde la orilla, hasta el trozo de borde con que subio ...
    vec2 seed;     // ... y de que ola es
};
// `up` = altura del suelo sobre el nivel del agua (m); `count` = cuantas olas atras se miran (3 bastan para
// la lamina; para lo mojado, 6).
ShoreWash shoreWash(ShoreSea sea, ShoreSite at, float up, int count) {
    ShoreWash r;
    r.level = -1000.0f;
    r.lean = 0.0f;
    r.film = 0.0f;
    r.foam = 0.0f;
    r.left = 0.0f;
    r.mark = -1000.0f;
    r.shine = 0.0f;
    r.drag = 0.0f;
    r.seed = vec2(0.0f, 0.0f);
    if (sea.height < 0.004f || at.open <= 0.0f) return r;
    float clock = shoreClock(sea, at.foot);
    float last = floor(clock + 0.5f);
    float slope = max(at.slope, 0.012f);
    float usual = sea.height * 0.63f;
    // Lo que se seca por segundo la marca de lo mojado (m de altura): una subida normal, en medio minuto.
    float drying = max(usual * clamp(shoreIribarren(sea, usual, slope), 0.10f, 2.3f), 0.02f) / 30.0f;
    // De la mas vieja a la mas nueva: la que sube se mezcla con la que baja, una sola agua.
    for (int i = count - 1; i >= 0; --i) {
        float n = last - float(i);
        ShoreCrest c = shoreCrest(sea, at.foot, n);
        float height = c.height * at.open;
        float arrived = (clock - n - c.delay) * sea.period;
        if (height < 0.008f || arrived <= 0.0f) continue;
        // Cada una llega a un sitio, con lenguas de unos metros.
        vec2 lobes = shoreNoise(at.foot * 0.21f + c.own * 377.0f);
        float even = height * clamp(shoreIribarren(sea, height, slope), 0.10f, 2.3f) * 0.9f;
        float top = even * mix(1.0f, 0.61f + 0.83f * lobes.x, sea.variety);
        // El dibujo de la espuma va con el agua, pero igual en todas las lenguas: si cada una lo llevara con su propia carrera,
        // entre una y otra la red se estiraba en rayas.
        float level = even / max(top, 1e-4f);
        float rising = clamp(0.85f * sqrt(2.0f * top / kShoreGravity) / slope, 0.6f, 0.45f * sea.period);  // s subiendo
        float x = arrived / rising;
        float tip = x < 1.0f ? top * (1.0f - (1.0f - x) * (1.0f - x)) : top * (1.0f - shoreSquare((x - 1.0f) / 1.7f));
        // La marca: sube con la lamina y luego baja despacio.
        r.mark = max(r.mark, x < 1.0f ? tip : top - (arrived - rising) * drying);
        float behind = (tip - up) / slope;  // m hasta el borde, por la arena
        if (behind > -1.5f && tip > -0.3f * top) {
            float rush = clamp(1.0f - x, 0.0f, 1.0f);
            float edge = mix(0.006f, 0.022f + 0.11f * height, rush);
            float blunt = 0.16f + 0.5f * height * rush;
            float thick = behind > 0.0f ? edge * (1.0f - exp(-behind / blunt)) + 0.02f * (tip - up) : edge * behind / blunt;
            if (up + thick > r.level) {
                r.level = up + thick;
                r.lean = slope - (behind > 0.0f ? edge / blunt * exp(-behind / blunt) : edge / blunt);
            }
            if (behind > 0.0f) {
                float film = smoothstep(0.0f, 0.30f, behind);
                // En el borde, una orla que empieza ancha y acaba en un hilo; sobre el agua de la anterior no hay
                // borde, solo la revuelve. Detras, la red que trae.
                float line = exp(-behind / (0.05f + 0.20f * height + 0.9f * height * rush * rush)) * (1.0f - smoothstep(1.1f, 2.4f, x)) *
                             mix(0.72f, 1.0f, rush) * (1.0f - r.film * mix(0.9f, 0.55f, rush));
                float net = 0.62f * exp(-behind / (0.7f + 3.0f * height)) * exp(-0.55f * x);
                r.foam = max(max(line, net) * film, r.foam * (1.0f - 0.7f * film));
                r.film = max(r.film, film);
                r.left *= 1.0f - film;
                // La espuma sube con el borde; en la bajada casi toda se queda donde llego.
                r.drag = (x < 1.0f ? tip : mix(top, tip, 0.18f)) * level / slope;
                r.seed = c.own;
            }
        }
        if (x > 1.0f && behind <= 0.0f && up < top + 0.02f) {
            float above = clamp(1.0f - up / max(top, 1e-4f), 0.0f, 4.0f);
            float dry = max(arrived - rising * (1.0f + 1.7f * sqrt(above)), 0.0f);  // s desde que quedo al aire
            r.shine = max(r.shine, exp(-dry / 3.0f) * smoothstep(0.0f, 0.5f * top, top - up));
            float stay = 0.46f * exp(-dry / 2.6f) * exp(-0.12f * rising) * smoothstep(-0.02f, 0.02f, top - up);
            float cord = 0.55f * exp(-shoreSquare((top - up) / (0.07f * slope + 0.002f)) - (arrived - rising) / 6.0f);
            float keep = max(stay, cord);
            if (keep > r.left) {
                r.left = keep;
                if (r.film <= 0.0f) {
                    r.drag = mix(top, up, 0.18f) * level / slope;
                    r.seed = c.own;
                }
            }
        }
    }
    r.shine = max(r.shine, r.film);
    return r;
}
// La altura del agua en un sitio (lo que flota, y el objetivo de la camara a ras): la ola o, en la orilla, la lamina
// que sube por la arena.
float shoreLevel(ShoreSea sea, ShoreSite at) {
    float height = shoreWave(sea, at).height;
    float up = -at.depth;
    if (up < -0.30f * sea.height - 0.05f || up > 2.6f * sea.height) return height;
    return max(height, shoreWash(sea, at, up, 3).level);
}
