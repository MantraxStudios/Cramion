// Agua: datos compartidos por water.vert, water.frag, water_under.frag, water_line.frag y water_voxel.vert.

struct WaterBody {
    vec4 origin;   // xyz origen, w = giro en Y
    vec4 extent;   // xy = medio tamano (lago) o m que se pisa con otro tramo en cada punta (rio), z = tipo (0 oceano, 1 lago, 2 rio), w = largo del rio (m)
    vec4 shallow;  // rgb dispersion, w = transparencia (m)
    vec4 deep;     // rgb color profundo, w = espuma
    vec4 waves;    // altura, longitud de onda, velocidad, crestas
    vec4 wind;     // viento (rad), dispersion (rad), corriente, ondulacion fina
    vec4 look;     // rugosidad, refraccion, causticas, espuma de orilla (m)
    vec4 extra;    // olas de playa, luz en las crestas, superficie en la camara (rio), -
    vec4 under;    // rayos de sol, particulas, ondas interactivas, espuma de contacto
};

// Las olas las usa tambien la simulacion de las ondas (water_ripples.comp, con WATER_WAVES_ONLY): alli los
// datos van en su propio set y no hay camara ni nada que dibujar.
#ifdef WATER_WAVES_ONLY
#define WATER_DATA_AT set = 0, binding = 4
#define WATER_OCEAN_AT set = 0, binding = 5
#define WATER_SHORE_AT set = 0, binding = 6
#else
#define WATER_DATA_AT set = 1, binding = 0
#define WATER_OCEAN_AT set = 1, binding = 2
#define WATER_SHORE_AT set = 1, binding = 6
#endif

layout(WATER_DATA_AT) uniform WaterBuffer {
    vec4 time_count;     // x = tiempo, y = cuerpos, z = cuerpo con la camara dentro (-1), w = s desde el frame anterior
    vec4 ripple;         // ondas interactivas: x = 1 si hay; w = lo que llueve (0..1)
    vec4 cascade_size;   // oceano FFT: lado de cada cascada (m); 0 = sin espectro
    vec4 cascade_slope;  // varianza de la pendiente de cada cascada
    vec4 ocean;          // x choppiness, y altura significativa, z niveles del clipmap, w calidad Baja (1)
    vec4 ripple_window[3];  // ventana de cada nivel de ondas (z = 0: parado): xy = esquina (x, z), z = 1 / lado (m), w = celdas por lado
    vec4 bed_window[3];     // ventana de cada capa del mapa del fondo: xy = esquina, z = 1 / lado (m), w = 1 si vale
    vec4 bed_plane[3];      // nivel del agua con que se hizo: altura = x * X + y * Z + z
    vec4 level;             // el agua de alrededor de la camara: el mismo plano, w = su cuerpo (-1 = ninguna)
    vec4 lens;              // camara a ras: x = distancia del cristal (m), y = 1 si cerca, z = metros sobre el agua, w = menisco (m)
    vec4 shore;             // olas de orilla: x periodo (s), y altura (m), z variedad, w = su agua (-1 = no hay)
    vec4 shore_more;        // x = fuerza de la rotura, yz = hacia donde va el oleaje
    vec4 shore_window[2];   // los dos niveles del mapa de llegada (water_shore.glsl)
    vec4 wash_window[2];    // la lamina de la arena desde arriba: xy = esquina desde el origen del agua, z = 1 / lado (m), w = 1 si vale
    vec4 breeze;            // rizado de lagos y rios: x capa y y escala del grande, z capa y w escala del pequeno
    vec4 breeze_gain;       // x, y = a cuanto se multiplica cada uno
    WaterBody bodies[16];
} water;

#ifndef WATER_WAVES_ONLY
// Ondas de lo que se mueve por el agua (water_ripples.comp): r altura (m), gb pendiente (x, z), a espuma.
layout(set = 1, binding = 1) uniform sampler2DArray ripple_map;
#endif
// Oceano FFT (water_fft.comp): una capa por cascada, con mipmaps.
// (en escritorio, detras van otras cuatro: el desplazamiento del frame anterior)
layout(WATER_OCEAN_AT) uniform sampler2DArray ocean_displacement;  // xyz desplazamiento, w espuma
// Olas de orilla: cuanto tardan en llegar desde cada sitio y a donde (CramionCore, WaterShore.cpp).
layout(WATER_SHORE_AT) uniform sampler2DArray shore_map;
#ifndef WATER_WAVES_ONLY
layout(set = 1, binding = 3) uniform sampler2DArray ocean_derivatives;   // dY/dx, dY/dz, dX/dx, dZ/dz
// Mapa del fondo visto desde arriba (water_maps.comp), tres ventanas alrededor de la camara:
// r = altura del fondo (o de lo solido) sobre el nivel del agua (m), g = distancia a lo que la
// corta (m), b = hondura suave (m), a = por donde va la chapa de una barca (m).
layout(set = 1, binding = 4) uniform sampler2DArray water_bed;
// Espuma: r encaje (0..1 repartido por igual: con densidad d se ve la fraccion d), g burbujas,
// b red de causticas, a ruido suave.
layout(set = 1, binding = 5) uniform sampler2D foam_map;
// La lamina que sube por la arena, ya calculada (water_wash.comp): tres capas por rejilla (shoreSheetAt).
layout(set = 1, binding = 7) uniform sampler2DArray wash_map;

layout(push_constant) uniform PushConstants {
    uint body;
    uint mesh;  // 0 lago, 1 oceano, 2 rio, 3 bloques (water_voxel.vert)
    uint levels;  // niveles de la malla (lago)
    uint pad;
    vec4 origin;  // bloques: esquina de la seccion
} push;
#endif

const float kWaterPi = 3.14159265358979;
const float kOceanTexels = 128.0;
const float kDeepWater = 1000.0;  // sin datos del fondo: mar abierto

// Ruido de valores con hash entero (PCG), igual en la CPU (Water.cpp).
uint waterPcg(uint v) {
    uint state = v * 747796405u + 2891336453u;
    uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}
float waterHash(ivec2 c) { return float(waterPcg(uint(c.x) ^ waterPcg(uint(c.y) + 0x9E3779B9u))) * (1.0 / 4294967295.0); }
float waterNoise(vec2 p) {
    vec2 cell = floor(p);
    ivec2 i = ivec2(cell);
    vec2 f = p - cell;
    vec2 u = f * f * (3.0 - 2.0 * f);
    return mix(mix(waterHash(i), waterHash(i + ivec2(1, 0)), u.x), mix(waterHash(i + ivec2(0, 1)), waterHash(i + ivec2(1, 1)), u.x),
               u.y);
}

// --- El fondo ---
float waterPlane(vec4 plane, vec2 xz) { return dot(plane.xy, xz) + plane.z; }

bool bedInside(int layer, vec2 xz, float margin, out vec2 uv) {
    vec4 w = water.bed_window[layer];
    uv = (xz - w.xy) * w.z;
    return w.w > 0.5 && all(greaterThan(uv, vec2(margin))) && all(lessThan(uv, vec2(1.0 - margin)));
}

// La hondura suave de una capa, interpolada a mano: el filtro de la GPU
// redondea a 2 mm en estas texturas y la fase de las olas de orilla (y la
// linea del agua en el objetivo) salia a escalones.
float bedSmooth(int layer, vec2 uv) {
    vec2 g = uv * 512.0 - 0.5;
    vec2 corner = floor(g);
    vec2 f = g - corner;
    vec4 b = textureGather(water_bed, vec3((corner + 1.0) / 512.0, float(layer)), 2);  // (0,1) (1,1) (1,0) (0,0)
    return mix(mix(b.w, b.z, f.x), mix(b.x, b.y, f.x), f.y);
}

// Hacia donde sube el suelo y cuanto (m por metro): lo que cambian esas mismas cuatro casillas, sin las caras de la malla.
vec2 bedUphill(vec2 xz) {
    vec2 uv;
    for (int layer = 1; layer < 3; ++layer) {
        if (!bedInside(layer, xz, 0.004, uv)) continue;
        vec2 g = uv * 512.0 - 0.5;
        vec2 corner = floor(g);
        vec2 f = g - corner;
        vec4 b = textureGather(water_bed, vec3((corner + 1.0) / 512.0, float(layer)), 2);  // (0,1) (1,1) (1,0) (0,0)
        return -vec2(mix(b.z - b.w, b.y - b.x, f.y), mix(b.x - b.w, b.y - b.z, f.x)) * (water.bed_window[layer].z * 512.0);
    }
    return vec2(0.0);
}

// Hondura suave (m) en reposo en (x, z), para las olas; `rest` = nivel del agua alli. Negativa en tierra.
float waterDepthSmooth(vec2 xz, float rest) {
    vec2 uv;
    float far = kDeepWater;
    // (59 m o mas = sin fondo a la vista: un agua muy por debajo de la del mapa.)
    if (bedInside(2, xz, 0.002, uv)) {
        float b = bedSmooth(2, uv);
        far = b > 59.0 ? kDeepWater : b + rest - waterPlane(water.bed_plane[2], xz);
    }
    if (bedInside(1, xz, 0.004, uv)) {
        float b = bedSmooth(1, uv);
        float near = b > 59.0 ? min(far, kDeepWater) : b + rest - waterPlane(water.bed_plane[1], xz);
        vec2 e = min(uv, 1.0 - uv);
        return mix(far, near, smoothstep(0.004, 0.08, min(e.x, e.y)));
    }
    return far;
}

// Lo mismo con detalle: x = hondura (m), y = distancia a lo solido que corta la superficie (m), z = altura
// sobre `rest` de la chapa de una barca: con la superficie por encima, ahi se esta dentro y no hay agua.
vec3 waterBedFine(vec2 xz, float rest) {
    vec2 uv;
    for (int layer = 0; layer < 2; ++layer) {
        if (!bedInside(layer, xz, 0.004, uv)) continue;
        float offset = rest - waterPlane(water.bed_plane[layer], xz);
        if (abs(offset) > 0.6) continue;
        vec4 bed = textureLod(water_bed, vec3(uv, float(layer)), 0.0);
        return vec3(offset - bed.r, bed.g, bed.a - offset);
    }
    return vec3(waterDepthSmooth(xz, rest), kDeepWater, 1000.0);
}

// La superficie, a `height` m sobre `rest`, cae dentro de una barca? Primero se
// compara cada casilla y luego se mezcla: con la altura de la chapa ya mezclada,
// junto a un costado casi vertical el corte caia hacia dentro y asomaban tiras de
// agua. De cerca, un poco hacia fuera: cae en el grueso de la madera.
bool insideBoat(vec2 xz, float rest, float height) {
    vec2 uv;
    for (int layer = 0; layer < 2; ++layer) {
        if (!bedInside(layer, xz, 0.004, uv)) continue;
        float offset = rest - waterPlane(water.bed_plane[layer], xz);
        if (abs(offset) > 0.6) continue;
        vec2 g = uv * 512.0 - 0.5;
        vec2 corner = floor(g);
        vec2 f = g - corner;
        vec4 sheet = textureGather(water_bed, vec3((corner + 1.0) / 512.0, float(layer)), 3) - offset;  // (0,1) (1,1) (1,0) (0,0)
        vec4 dry = mix(clamp(height - sheet, -0.25, 0.25), vec4(layer == 0 ? -0.09 : -0.25), step(vec4(6.5), sheet));
        return mix(mix(dry.w, dry.z, f.x), mix(dry.x, dry.y, f.x), f.y) > 0.0;
    }
    return false;
}

// Cuanto queda de una ola de numero de onda `k` con `depth` m de agua (como la tanh(k h) del oleaje).
float waterShoal(float k, float depth) {
    float x = k * max(depth, 0.0);
    return x * inversesqrt(1.0 + x * x);
}
// La de cada cascada del oceano (unas 8 olas por lado).
vec4 oceanShoal(float depth) {
    vec4 x = (2.0 * kWaterPi * 8.0 * max(depth, 0.0)) / max(water.cascade_size, vec4(0.01));
    return x * inversesqrt(vec4(1.0) + x * x);
}

#ifndef WATER_WAVES_ONLY
// --- Ondas de lo que se mueve ---
// `spacing` = metros entre muestras de quien pregunta (la malla o el pixel).
vec4 rippleAt(vec2 xz, float rest, float spacing) {
    if (water.ripple.x < 0.5 || abs(rest - waterPlane(water.level, xz)) > 0.75) return vec4(0.0);
    vec4 r = vec4(0.0);
    for (int l = 0; l < 3; ++l) {
        vec4 w = water.ripple_window[l];
        if (w.z <= 0.0) continue;
        vec2 uv = (xz - w.xy) * w.z;
        if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) continue;
        // Las olas de cada nivel se suman; la espuma es la misma en todos (cada uno, con su detalle).
        vec4 here = textureLod(ripple_map, vec3(uv, float(l)), max(log2(max(spacing, 1e-4) * w.z * w.w), 0.0));
        r = vec4(r.xyz + here.xyz, max(r.w, here.w));
    }
    return r;
}
#endif

// --- Oceano FFT ---
bool oceanAvailable() { return water.cascade_size.x > 0.0; }

// Coordenada de textura de la cascada `c` para el punto `p` (m, relativo al
// origen del agua). El texel n guarda el valor en x = n * L / N (la CPU usa
// lo mismo): de ahi el medio texel.
vec3 oceanUv(vec2 p, int c) { return vec3(p / water.cascade_size[c] + 0.5 / kOceanTexels, float(c)); }

// Desplazamiento (xyz) y espuma (w) filtrados para vertices separados
// `spacing` m: las olas mas cortas que dos vertices se promedian (mipmap).
// `shoal` = lo que deja pasar el fondo de cada cascada (oceanShoal).
vec4 oceanDisplacementAt(vec2 p, float spacing, vec4 shoal) {
    vec4 d = vec4(0.0);
    for (int c = 0; c < 4; ++c) {
        float lod = max(log2(spacing * 2.0 * kOceanTexels / water.cascade_size[c]), 0.0);
        d += textureLod(ocean_displacement, oceanUv(p, c), lod) * shoal[c];
    }
    return d;
}

// Donde estaba en el cuadro anterior (WaterPass guarda ese oleaje en las capas 4 a 7).
vec3 oceanDisplacementBefore(vec2 p, float spacing, vec4 shoal) {
    vec3 d = vec3(0.0);
    for (int c = 0; c < 4; ++c) {
        float lod = max(log2(spacing * 2.0 * kOceanTexels / water.cascade_size[c]), 0.0);
        d += textureLod(ocean_displacement, oceanUv(p, c) + vec3(0.0, 0.0, 4.0), lod).xyz * shoal[c];
    }
    return d;
}

// Lo mismo, interpolado a mano en las cascadas grandes: el filtro de la GPU
// solo da 256 pasos entre dos texels (metros), y con el agua pegada al
// objetivo cada paso se veia como un escalon.
vec3 oceanDisplacementExact(vec2 p, float spacing, vec4 shoal) {
    vec3 d = vec3(0.0);
    for (int c = 0; c < 4; ++c) {
        float lod = max(log2(spacing * 2.0 * kOceanTexels / water.cascade_size[c]), 0.0);
        if (water.cascade_size[c] < 24.0 || lod > 0.0) {
            d += textureLod(ocean_displacement, oceanUv(p, c), lod).xyz * shoal[c];
            continue;
        }
        vec2 g = fract(p / water.cascade_size[c]) * kOceanTexels;
        ivec2 i = ivec2(floor(g));
        vec2 f = g - vec2(i);
        const int wrap = int(kOceanTexels) - 1;
        vec3 a = texelFetch(ocean_displacement, ivec3(i & wrap, c), 0).xyz;
        vec3 b = texelFetch(ocean_displacement, ivec3((i + ivec2(1, 0)) & wrap, c), 0).xyz;
        vec3 e = texelFetch(ocean_displacement, ivec3((i + ivec2(0, 1)) & wrap, c), 0).xyz;
        vec3 h = texelFetch(ocean_displacement, ivec3((i + ivec2(1, 1)) & wrap, c), 0).xyz;
        d += mix(mix(a, b, f.x), mix(e, h, f.x), f.y) * shoal[c];
    }
    return d;
}

// Altura del oceano en el punto `p` (relativo al origen): el que la ola
// lleva hasta alli (se deshace el desplazamiento horizontal).
float oceanHeight(vec2 p, vec4 shoal) {
    vec2 q = p;
    for (int i = 0; i < 3; ++i) q = p - oceanDisplacementExact(q, 0.1, shoal).xz;
    return oceanDisplacementExact(q, 0.1, shoal).y;
}

// Separacion de la malla en el nivel 0: mas grande cuanto mas alta (o mas
// lejos) la camara: a ras de agua, 10 cm; desde un avion, metros.
float oceanBaseSpacing(float camera_height) {
    return 0.1 * exp2(floor(log2(max(abs(camera_height), 1.0) / 4.0 + 1.0)));
}

// --- Olas de orilla ---
// Como se arman, rompen y suben por la arena: la misma cuenta que la CPU (WaterShore.cpp).
#include "water_shore.glsl"
vec4 shoreTexel(int layer, int x, int y) {
    return texelFetch(shore_map, ivec3(clamp(ivec2(x, y), ivec2(0), ivec2(kShoreCells - 1)), layer), 0);
}
// El cuerpo `body` las tiene?
bool shoreHere(int body) { return water.shore.y > 0.004 && water.shore.w > -0.5 && int(water.shore.w + 0.5) == body; }
// `grain` = metros que abarca quien pregunta (la malla o el pixel).
ShoreSea shoreSea(float t, float lip, float grain) {
    return ShoreSea(t, water.shore.x, water.shore.y, water.shore.z, water.shore_more.x, lip, grain, water.shore_more.yz);
}
ShoreSite shoreSiteAt(vec2 p) { return shoreSite(water.shore_window[0], water.shore_window[1], p); }
// Solo cuanto mar abierto tiene delante (0..1), con cuatro lecturas.
float shoreOpenAt(vec2 p) {
    float open = 0.0;
    float left = 1.0;
    for (int l = 0; l < 2 && left > 0.0; ++l) {
        vec4 w = water.shore_window[l];
        if (w.w < 0.5) continue;
        vec2 g = (p - w.xy) / w.z;
        vec2 e = min(g, vec2(float(kShoreCells - 1)) - g);
        float inside = smoothstep(2.0, l == 0 ? 18.0 : 12.0, min(e.x, e.y));
        if (inside <= 0.0) continue;
        ivec2 c = ivec2(floor(g));
        vec2 f = g - vec2(c);
        int layer = l * 2 + 1;
        float here = mix(mix(shoreTexel(layer, c.x, c.y).y, shoreTexel(layer, c.x + 1, c.y).y, f.x),
                         mix(shoreTexel(layer, c.x, c.y + 1).y, shoreTexel(layer, c.x + 1, c.y + 1).y, f.x), f.y);
        open += here * inside * left;
        left *= 1.0 - inside;
    }
    return clamp(open, 0.0, 1.0);
}
// Coordenadas (m) de la espuma del rodillo: van con la ola y ruedan hacia delante. Se miden por la cara de la ola (lo que
// baja cuenta igual que lo que avanza): en planta, los bultos de la cara de delante salian estirados en dientes.
vec2 shoreFroth(ShoreSite at, ShoreWave w) {
    float fallen = max(w.size - w.height, 0.0) * mix(-0.3, 1.0, smoothstep(-0.2, 0.3, w.ahead / max(w.front, 0.01)));
    return at.foot + at.toward * (w.ahead + fallen - 0.8 * w.age);
}
// Donde hay que mirar si la lamina moja la arena.
bool shoreWashHere(ShoreSea sea, float up) { return up > -0.3 * sea.height - 0.05 && up < 2.6 * sea.height; }
// La lamina de menos de este grosor (m) la pinta la arena (water_wet.frag); la de mas, la malla del agua. Entre los
// dos se cruzan, asi que la orilla no depende de por donde se corten sus triangulos con los del terreno.
const float kShoreThin = 0.008;
const float kShoreThick = 0.035;

#ifndef WATER_WAVES_ONLY
// La lamina de la arena en `p` (m desde el origen del agua), como la deja water_wash.comp.
struct ShoreSheet {
    float over;   // m de agua sobre la arena (-0.05 = nada)
    float wave;   // m de la ola de orilla
    float film;   // 0..1: hay lamina
    float foam;   // 0..1: la espuma que lleva
    float left;   // 0..1: la que se queda en la arena
    float mark;   // m sobre el nivel hasta donde esta mojada
    float shine;  // 0..1: pelicula que aun brilla
    float drag;   // m desde la orilla hasta el trozo de borde con que subio la espuma
    vec2 toward;  // hacia tierra
    float open;   // 0..1: cuanto mar abierto tiene delante (0 = aqui no llegan)
    vec2 seed;    // de que ola es
};
ShoreSheet shoreSheetAt(vec2 p) {
    const float kCells = 256.0;
    vec4 a = vec4(0.0);
    vec4 b = vec4(0.0);
    vec2 toward = vec2(0.0);
    float drag = 0.0;
    float seed = 0.0;
    float got = 0.0;
    for (int l = 0; l < 2 && got < 1.0; ++l) {
        vec4 w = water.wash_window[l];
        if (w.w < 0.5) continue;
        vec2 uv = (p - w.xy) * w.z;
        vec2 e = min(uv, 1.0 - uv);
        float part = smoothstep(0.01, 0.09, min(e.x, e.y)) * (1.0 - got);
        if (part <= 0.0) continue;
        float layer = float(l * 3);
        a += part * textureLod(wash_map, vec3(uv, layer), 0.0);
        b += part * textureLod(wash_map, vec3(uv, layer + 1.0), 0.0);
        toward += part * textureLod(wash_map, vec3(uv, layer + 2.0), 0.0).xy;
        if (got == 0.0) {
            // El dibujo de la espuma es de una ola o de otra: solo se mezclan las casillas de la misma. (Entre dos salia un
            // haz de rayas finas pegadas al borde.)
            vec2 g = uv * kCells - 0.5;
            vec2 corner = floor(g);
            vec2 f = g - corner;
            vec4 seeds = textureGather(wash_map, vec3((corner + 1.0) / kCells, layer + 2.0), 2);  // (0,1) (1,1) (1,0) (0,0)
            vec4 drags = textureGather(wash_map, vec3((corner + 1.0) / kCells, layer + 1.0), 3);
            vec4 share = vec4((1.0 - f.x) * f.y, f.x * f.y, f.x * (1.0 - f.y), (1.0 - f.x) * (1.0 - f.y));
            seed = f.x < 0.5 ? (f.y < 0.5 ? seeds.w : seeds.x) : (f.y < 0.5 ? seeds.z : seeds.y);
            share *= vec4(lessThan(abs(seeds - seed), vec4(1e-4)));
            drag = dot(share, drags) / max(dot(share, vec4(1.0)), 1e-4);
        }
        got += part;
    }
    if (got <= 0.0) return ShoreSheet(-0.05, 0.0, 0.0, 0.0, 0.0, -1.0, 0.0, 0.0, vec2(1.0, 0.0), 0.0, vec2(0.0));
    float open = length(toward);
    return ShoreSheet(a.x - 0.05 * (1.0 - got), a.y, a.z, a.w, b.x, b.y / got, b.z, drag, open > 1e-4 ? toward / open : vec2(1.0, 0.0),
                      clamp(open, 0.0, 1.0), vec2(seed, fract(seed * 57.31)));
}

// Causticas: la luz del sol que las olas concentran en el fondo (0 .. ~8, 1 de media):
// dos redes de luz de verdad (hechas rayo a rayo) que se cruzan al moverse; donde
// coinciden, brilla mas.
// Las usan water.frag (el fondo visto a traves de la superficie) y
// water_under.frag (lo que hay bajo el agua visto desde dentro).
// `soft` = nivel de detalle de la red (0 = rayas finas; cada unidad, el doble de anchas).
float causticSoft(vec2 p, float t, float soft) {
    vec2 a = p * 0.23 + vec2(t * 0.021, t * 0.013);
    vec2 b = vec2(p.x * 0.8 - p.y * 0.6, p.x * 0.6 + p.y * 0.8) * 0.31 - vec2(t * 0.017, -t * 0.024);
    return textureLod(foam_map, a, soft).b * textureLod(foam_map, b, soft).b * 10.0;
}
float caustic(vec2 p, float t) { return causticSoft(p, t, 0.0); }

// --- Espuma ---
// Nada de una imagen puesta encima: el agua se reparte en una rejilla de triangulos y cada vertice coge un trozo al
// azar de la textura (girado) y a los pocos segundos otro, mientras los de al lado lo tapan. Ni se repite ni se queda
// quieta: los hilos nacen, se corren y se deshacen.
struct FoamCells {
    vec3 weight;
    vec2 from[3];  // el trozo de cada uno (en baldosas) ...
    vec2 turn[3];  // ... y su giro (coseno, seno)
};
FoamCells foamCells(vec2 p, float side, float t) {
    vec2 s = mat2(1.0, 0.0, -0.57735027, 1.15470054) * (p / side);
    ivec2 base = ivec2(floor(s));
    vec3 f = vec3(fract(s), 0.0);
    f.z = 1.0 - f.x - f.y;
    ivec2 at[3];
    vec3 w;
    if (f.z > 0.0) {
        w = f.zyx;
        at[0] = base;
        at[1] = base + ivec2(0, 1);
        at[2] = base + ivec2(1, 0);
    } else {
        w = vec3(-f.z, 1.0 - f.yx);
        at[0] = base + ivec2(1, 1);
        at[1] = base + ivec2(1, 0);
        at[2] = base + ivec2(0, 1);
    }
    FoamCells c;
    for (int i = 0; i < 3; ++i) {
        float age = t / 9.0 + waterHash(at[i]);
        int life = int(floor(age));
        age -= float(life);
        uint h = waterPcg(uint(at[i].x) ^ waterPcg(uint(at[i].y) ^ waterPcg(uint(life))));
        c.from[i] = vec2(float(h & 0xFFFu), float((h >> 12u) & 0xFFFu)) * (1.0 / 4096.0);
        c.turn[i] = normalize(vec2(float((h >> 24u) & 0xFu) - 7.5, float(h >> 28u) - 7.5));
        w[i] *= smoothstep(0.0, 0.22, age) * (1.0 - smoothstep(0.78, 1.0, age)) + 1e-3;
    }
    // (los trozos se cruzan en una franja estrecha: casi todo el agua lee uno o dos, no tres)
    w = w * w * w;
    w = w * w;
    c.weight = w / (w.x + w.y + w.z);
    return c;
}
vec2 foamTurn(vec2 turn, vec2 v) { return vec2(turn.x * v.x - turn.y * v.y, turn.y * v.x + turn.x * v.y); }

// Espuma con densidad `density` (0..1) en `p` (m, con el agua: quien llama lo arrastra): x = cuanto tapa,
// y = grosor, z = relieve (> 0 mira al sol), w = burbujas hundidas (blanquean el agua de alrededor, sin dibujo).
// La textura es una red de huecos redondos (WaterField.cpp) y reparte sus valores por igual: el umbral deja ver justo la
// fraccion `density`. Con mucha, un manto con agujeros; segun se va, los huecos se abren, quedan hilos y al final trozos.
// A lo lejos, donde la red no cabe en el pixel, queda su media: la densidad.
// `to_sun` = hacia el sol en las coordenadas de `p`.
vec4 foamLace(vec2 p, vec2 gx, vec2 gy, vec2 to_sun, float density) {
    if (density < 0.004) return vec4(0.0);
    float t = water.time_count.x;
    // El pixel se estira hacia lo lejos: con su lado largo el encaje se volvia una mancha lisa a 20 m.
    float across = length(gx);
    float away = length(gy);
    float pixel = pow(max(across, away), 0.35) * pow(max(min(across, away), 1e-5), 0.65);
    const mat2 kTurn = mat2(0.6, 0.8, -0.8, 0.6);
    // Donde hay mas y donde menos: dos ruidos de tamanos que no casan, que se mueven despacio.
    const float kWide = 1.0 / 21.0;
    const float kNarrow = 1.0 / 6.7;
    float texels = log2(pixel * 512.0);
    float wide = textureLod(foam_map, p * kWide + vec2(t * 0.0021, 0.0), max(texels + log2(kWide), 0.0)).a - 0.53;
    float narrow = textureLod(foam_map, kTurn * p * kNarrow - vec2(0.0, t * 0.0067), max(texels + log2(kNarrow), 0.0)).a - 0.53;
    // (en manchas: donde el ruido es bajo no queda ninguna, por poca que haya alrededor)
    float patchy = max(0.55 + wide * 9.0 + narrow * 6.0, 0.0) * 1.25;
    float local = 1.0 - pow(max(1.0 - min(density, 0.985), 0.0), max(patchy, density * density * 0.9));
    float some = smoothstep(0.0, 0.06, density);
    float far = smoothstep(0.03, 0.16, pixel);
    if (far >= 1.0 || local < 0.006) return vec4(local * 0.77 * some, local * 0.6, 0.0, local * some);

    const float kTile = 1.0 / 4.3;
    // El agua la lleva de un lado a otro un par de palmos. (Con dos metros, como antes, el dibujo se doblaba sobre si mismo:
    // salia retorcido, en jirones.)
    vec2 q = p + vec2(wide - narrow, wide + narrow) * 0.45;
    FoamCells cells = foamCells(q, 2.9, t);
    float value = 0.0;
    float energy = 0.0;
    int most = 0;
    float heaviest = 0.0;
    float most_value = 0.5;
    for (int i = 0; i < 3; ++i) {
        float w = cells.weight[i] - 0.05;  // (los que no llegan a contar, fuera sin saltos)
        if (w <= 0.0) continue;
        vec2 turn = cells.turn[i];
        float v = textureGrad(foam_map, foamTurn(turn, q) * kTile + cells.from[i], foamTurn(turn, gx) * kTile, foamTurn(turn, gy) * kTile).r;
        value += w * (v - 0.5);
        energy += w * w;
        if (w > heaviest) {
            heaviest = w;
            most = i;
            most_value = v;
        }
    }
    value = value / sqrt(max(energy, 1e-4)) + 0.5;  // (mezclar quita contraste: se devuelve)

    // De cerca, las burbujas: la misma red cinco veces mas menuda deshace los bordes, y las pompas de un dedo dan el grano.
    const mat2 kTurnBack = mat2(0.8, -0.6, 0.6, 0.8);
    const float kTileClose = 1.0 / 0.83;
    float close = 1.0 - smoothstep(0.003, 0.02, pixel);
    float bubbles = 0.42;
    if (close > 0.0) {
        vec2 small = textureLod(foam_map, kTurnBack * q * kTileClose, max(texels + log2(kTileClose), 0.0)).rg;
        bubbles = mix(bubbles, small.g, close);
        // (en el borde y donde hay poca, la red menuda manda mas: se deshace en burbujas, no acaba en un filo)
        float loose = 1.0 - smoothstep(0.02, 0.30, value - (1.0 - local));
        value += ((small.r - 0.5) * mix(0.12, 0.34, loose) + (small.g - 0.42) * mix(0.06, 0.16, loose)) * close;
    }
    value = clamp(value, 0.0, 1.0);

    float inside = value - (1.0 - local);  // > 0: dentro de un hilo
    float blur = min(pixel * 6.0, 0.5);
    float edge = smoothstep(-0.015 - blur * 0.5, 0.10 + blur * 0.5, inside);
    float thick = clamp(inside / max(local * 0.9, 0.2), 0.0, 1.0);
    // El hilo fino deja ver el agua entre sus burbujas; donde se amontona, no.
    float cover = edge * (0.26 + 0.74 * sqrt(thick)) * clamp(0.38 + 0.95 * bubbles + 0.75 * thick, 0.0, 1.0);
    float sunk = smoothstep(-0.42, 0.02, inside) * local;

    // El relieve: el escalon hacia el sol.
    float relief = (bubbles - 0.42) * 0.9;
    if (pixel < 0.05) {
        vec2 turn = cells.turn[most];
        float toward = textureLod(foam_map, foamTurn(turn, q + to_sun * (0.03 + pixel)) * kTile + cells.from[most], max(texels + log2(kTile), 0.0)).r;
        relief += (most_value - toward) * 1.5 * (1.0 - smoothstep(0.03, 0.05, pixel));
    }
    relief = clamp(relief, -0.8, 0.8);
    return vec4(mix(cover, local * 0.77, far) * some, mix(thick * (0.80 + 0.45 * bubbles), local * 0.6, far), relief * (1.0 - far), mix(sunk, local, far) * some);
}
// La espuma de la lamina que sube por la arena: el dibujo va con ella (lo pintan igual la malla del agua y la arena).
// Es mas menuda que la del mar: hilos de un par de dedos.
vec4 shoreWashLace(vec2 p, ShoreSheet at, vec2 gx, vec2 gy, vec2 to_sun, float density) {
    const float kFiner = 2.1;
    return foamLace((p - at.toward * at.drag) * kFiner + at.seed * 211.0, gx * kFiner, gy * kFiner, to_sun, density);
}
#endif

// Oleaje de lagos y rios: espectro JONSWAP muestreado en 24 ondas de
// Gerstner. Longitudes de 2 a 0.06 veces la principal; la amplitud de cada una
// sale del espectro y esta normalizada para que la altura sea la ALTURA
// SIGNIFICATIVA. Direcciones repartidas alrededor del viento y fases
// pseudoaleatorias. MISMAS tablas en CramionCore/src/water/Water.cpp.
const int kWaveCount = 24;
const float kWaveLengths[24] = float[](2.000000, 1.717188, 1.474368, 1.265883, 1.086880, 0.933189, 0.801230, 0.687931, 0.590654, 0.507132, 0.435420, 0.373849, 0.320985, 0.275596, 0.236625, 0.203165, 0.174436, 0.149770, 0.128591, 0.110408, 0.094795, 0.081391, 0.069882, 0.060000);
const float kWaveAmplitudes[24] = float[](0.029095, 0.048279, 0.068845, 0.097571, 0.152326, 0.166827, 0.122764, 0.094758, 0.084349, 0.076526, 0.068538, 0.060708, 0.053334, 0.046573, 0.040490, 0.035085, 0.030329, 0.026171, 0.022553, 0.019417, 0.016704, 0.014363, 0.012346, 0.010609);
const float kWaveDirections[24] = float[](-0.083431, 0.569487, 0.071680, -0.290316, 0.415380, -0.021591, -0.618493, 0.222443, -0.215726, 0.735936, 0.037831, -0.551784, 0.467343, -0.104373, -1.029364, 0.192298, -0.424478, 0.817133, -0.002207, -0.904800, 0.451188, -0.257296, 1.281280, 0.120902);
const float kWavePhases[24] = float[](1.193805, 5.936841, 4.396692, 2.856543, 1.316394, 6.059431, 4.519282, 2.979132, 1.438983, 6.182020, 4.641871, 3.101722, 1.561573, 0.021424, 4.764460, 3.224311, 1.684162, 0.144013, 4.887049, 3.346900, 1.806751, 0.266602, 5.009638, 3.469489);

// `fade_distance` > 0 apaga las ondas cortas a lo lejos (sin aliasing en la
// malla). `p` = posicion relativa al origen del cuerpo de agua; `depth` = hondura (m).
vec3 gerstnerWaves(WaterBody b, vec2 p, float t, float fade_distance, float depth, out vec3 normal, out float jacobian) {
    vec3 offset = vec3(0.0);
    vec3 n = vec3(0.0, 1.0, 0.0);
    jacobian = 1.0;
    float peak = max(b.waves.y, 0.05);
    float height = b.waves.x;
    float steep = clamp(b.waves.w, 0.0, 1.0);
    for (int i = 0; i < kWaveCount; ++i) {
        float len = peak * kWaveLengths[i];
        float amplitude = height * kWaveAmplitudes[i];
        float fade = fade_distance > 0.0 ? clamp(1.0 - fade_distance / (len * 60.0), 0.0, 1.0) : 1.0;
        float angle = b.wind.x + kWaveDirections[i] * b.wind.y;
        vec2 d = vec2(cos(angle), sin(angle));
        float k = 2.0 * kWaterPi / len;
        float a = amplitude * fade * waterShoal(k, depth);
        float omega = sqrt(9.81 * k) * b.waves.z;
        // Suma de Q*k*A = steep <= 1: crestas afiladas sin bucles.
        float q = amplitude > 1e-6 ? steep / (k * amplitude * float(kWaveCount)) : 0.0;
        float theta = k * dot(d, p) - omega * t + kWavePhases[i];
        float c = cos(theta);
        float s = sin(theta);
        offset.xz += q * a * d * c;
        offset.y += a * s;
        n.xz -= d * k * a * c;
        n.y -= q * k * a * s;
        jacobian -= q * k * a * s;
    }
    normal = normalize(n);
    return offset;
}

// Lago: coordenadas en su rectangulo (la inversa del giro de water.vert).
vec2 lakeLocal(WaterBody b, vec2 xz) {
    float c = cos(b.origin.w);
    float s = sin(b.origin.w);
    vec2 d = xz - b.origin.xz;
    return vec2(d.x * c - d.y * s, d.x * s + d.y * c);
}
// Lago: dentro de su rectangulo (con margen).
bool insideLake(WaterBody b, vec2 xz, float margin) {
    return all(lessThanEqual(abs(lakeLocal(b, xz)), b.extent.xy + vec2(margin)));
}

#ifndef WATER_WAVES_ONLY
// El agua mas baja en la que acaba esta: un rio, en un lago o en el mar; un lago, en el mar. x = m que le queda por encima
// de ella en calma (1000 = ninguna) y y = su numero. Se cuenta con el nivel, no con las olas: lo que cambia de un agua a
// otra no va y viene con cada una.
vec2 lowerWater(int body, float rest, vec2 xz) {
    vec2 low = vec2(1000.0, -1.0);
    float type = water.bodies[body].extent.z;
    int count = int(water.time_count.y + 0.5);
    for (int i = 0; i < count; ++i) {
        float other = water.bodies[i].extent.z;
        if (i == body || other > type - 0.5) continue;
        float above = rest - water.bodies[i].origin.y;
        if (above < -3.0 || above >= low.x || (other > 0.5 && !insideLake(water.bodies[i], xz, 0.0))) continue;
        low = vec2(above, float(i));
    }
    return low;
}
// Desde que altura (m) sobre ella ya es la misma agua.
float lowerReach() { return 0.30 + 0.25 * water.ocean.y; }

// Altura de la superficie del cuerpo en (x, z) del mundo, con todo lo que la
// mueve (olas, fondo, orilla, ondas): la misma que dibuja water.vert.
// `rest` = la altura del agua en calma alli, `body` = su numero.
float waterSurfaceHeightAt(WaterBody b, int body, vec2 xz, float rest, float t) {
    int type = int(b.extent.z + 0.5);
    float ripple = rippleAt(xz, rest, 0.05).x;
    vec3 n;
    float j;
    if (type == 3) return rest + clamp(ripple, -0.08, 0.08);
    vec2 p = xz - b.origin.xz;
    float depth = type == 2 ? kDeepWater : waterDepthSmooth(xz, rest);
    float height = rest + ripple;
    if (shoreHere(body)) {
        ShoreSite site = shoreSiteAt(p);
        if (site.open > 0.0) height += shoreLevel(shoreSea(t, 0.0, 0.0), site);
    }
    if (type == 0 && oceanAvailable()) return height + oceanHeight(p, oceanShoal(depth));
    // La ola tambien desplaza en horizontal: se busca el punto que acaba
    // bajo `xz` (como sampleWater en la CPU). Con la altura del punto sin
    // desplazar la linea del agua no coincidia con la superficie que se ve.
    vec2 q = p;
    for (int i = 0; i < 3; ++i) q = p - gerstnerWaves(b, q, t, 0.0, depth, n, j).xz;
    return height + gerstnerWaves(b, q, t, 0.0, depth, n, j).y;
}

// La del cuerpo que se dibuja (push.body).
float waterSurfaceHeight(WaterBody b, vec2 xz, float t) {
    int type = int(b.extent.z + 0.5);
    bool here = int(water.level.w + 0.5) == int(push.body) && water.level.w > -0.5;
    return waterSurfaceHeightAt(b, int(push.body), xz, type == 2 && here ? waterPlane(water.level, xz) : (type >= 2 ? b.extra.z : b.origin.y), t);
}

#include "depth_position.glsl"

// --- La camara a medias ---
// El objetivo no es un punto: es un cristal a unos centimetros (water.lens.x).
// Cada pixel empieza a mirar donde su rayo sale del cristal, y ese punto esta
// dentro o fuera del agua. Devuelve los metros sobre (+) o bajo (-) la
// superficie. `scene_z` = metros hasta lo que hay detras (si esta mas cerca
// que el cristal, manda). Lo usan la superficie, la niebla de debajo y la
// linea del agua: los tres con la misma respuesta, y ningun pixel se queda sin.
float lensAbove(WaterBody b, vec2 uv, float scene_z, float t) {
    if (water.lens.y < 0.5) return water.lens.z;
    vec3 to_near = offsetFromDepth(camera.view, camera.projection, uv * 2.0 - 1.0, 0.0);
    float near_z = max(-(mat3(camera.view) * to_near).z, 1e-5);
    vec3 point = camera.position.xyz + to_near * (max(min(water.lens.x, scene_z), near_z) / near_z);
    if (int(b.extent.z + 0.5) == 1 && !insideLake(b, point.xz, 0.02)) return 1.0;
    float rest = int(b.extent.z + 0.5) >= 2 ? b.extra.z : b.origin.y;
    float surface = waterSurfaceHeight(b, point.xz, t);
    if (insideBoat(point.xz, rest, surface - rest)) return 1.0;
    return point.y - surface;
}

// --- Luz bajo el agua (comun a la superficie vista desde abajo y al volumen) ---
// Coeficiente de extincion por canal (1/m): el agua se traga antes el rojo;
// `shallow` (el color de la dispersion) es lo que sobrevive.
vec3 waterExtinction(WaterBody b) {
    float clarity = max(b.shallow.w, 0.05);
    return (vec3(1.05) - clamp(b.shallow.rgb, 0.0, 1.0)) * (2.3 / clarity);
}

// Radiancia del agua "infinita" (lo que se ve mirando a lo hondo) a `depth`
// metros bajo la superficie: luz del cielo y del sol dispersada, cada vez mas
// oscura y azul con la profundidad.
vec3 waterInScatter(WaterBody b, vec3 sun_radiance, float sun_height, vec3 ambient, float depth) {
    vec3 light_left = exp(-waterExtinction(b) * max(depth, 0.0) * 0.35);
    vec3 albedo = mix(b.deep.rgb, b.shallow.rgb, 0.35);
    return albedo * (sun_radiance * sun_height * 0.35 + ambient) * light_left;
}

#ifdef WATER_INSIDE
// --- El agua desde dentro: niebla, rayos de sol y motas ---
// La misma cuenta para lo que hay debajo (water_under.frag) y para la
// superficie vista desde abajo (water.frag). Cada una con la suya, se veia una
// raya recta en el horizonte y las motas salian solo en la mitad de abajo.
float sunShadow(vec3 world_position);  // la de cada sombreador

uint pcg(uint v) {
    uint state = v * 747796405u + 2891336453u;
    uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}
uint cellHash3(ivec3 c) { return pcg(uint(c.x) ^ pcg(uint(c.y) ^ pcg(uint(c.z) + 0x9E3779B9u))); }
vec3 hash3(ivec3 c) {
    uint h = cellHash3(c);
    uint h2 = pcg(h);
    return vec3(float(h & 0x3FFu), float((h >> 10u) & 0x3FFu), float(h2 & 0x3FFu)) * (1.0 / 1023.0);
}

// Henyey-Greenstein: la luz dispersada en el agua va sobre todo hacia delante.
float phaseHg(float cos_theta, float g) {
    float g2 = g * g;
    return (1.0 - g2) / (4.0 * kWaterPi * pow(max(1.0 + g2 - 2.0 * g * cos_theta, 1e-4), 1.5));
}

// Lo que se traga el agua mirando desde dentro, donde los tramos son largos: el
// color que menos se pierde llega igual de lejos que visto desde fuera, y los
// demas mueren bastante antes (en el mar, el rojo).
vec3 insideExtinction(WaterBody b) {
    vec3 lost = vec3(1.05) - clamp(b.shallow.rgb, 0.0, 1.0);
    return waterExtinction(b) * pow(lost / max(min(lost.r, min(lost.g, lost.b)), 0.05), vec3(0.8));
}

// Lo que queda de la luz de fuera a `depth` metros de hondura.
const float kWaterLightLoss = 0.35;  // parte de la extincion que pierde la luz al bajar (el resto solo cambia de direccion)
vec3 waterLightLeft(vec3 extinction, float depth) { return exp(-extinction * kWaterLightLoss * max(depth, 0.0)); }

// El sol dentro del agua: la superficie lo acerca a la vertical (Snell).
vec3 sunInWater(vec3 to_sun) {
    vec2 across = to_sun.xz / 1.333;
    return vec3(across.x, sqrt(max(1.0 - dot(across, across), 0.0)), across.y);
}

// Luz que el agua manda hacia la camara mirando en `ray`: la del sol va sobre
// todo hacia delante (brilla mirando hacia el) y la del cielo entra por el cono
// de arriba (hacia abajo solo se ve la que vuelve: mucho mas oscuro). Con el sol
// bajo entra poca, pero dorada: la raiz la deja verse.
// Al bajar se reparte: cerca de la superficie el sol es un foco, y en lo hondo solo queda
// una claridad que viene de arriba (`mixed`, waterMixed).
float waterMixed(vec3 extinction, float depth) {
    return 1.0 - exp(-0.6 * min(extinction.r, min(extinction.g, extinction.b)) * max(depth, 0.0));
}
vec3 waterGlowSun(vec3 ray, vec3 sun_in_water, vec3 sun_radiance, float sun_height, float mixed) {
    float toward = dot(ray, sun_in_water);
    float beam = 0.9 * phaseHg(toward, 0.5) + 0.1 * phaseHg(toward, 0.85);
    return sun_radiance * (sqrt(sun_height) * 0.3 * 4.0 * kWaterPi * mix(beam, phaseHg(ray.y, 0.35), mixed));
}
vec3 waterGlowSky(vec3 ray, vec3 ambient) { return ambient * (4.0 * kWaterPi * phaseHg(ray.y, 0.4)); }

// Lo que suma cada metro del rayo: a mas hondura, menos luz. `depth` = hondura
// de donde sale el rayo.
vec3 waterPath(vec3 extinction, float depth, vec3 ray, float distance) {
    vec3 fades = extinction * (1.0 - kWaterLightLoss * ray.y);
    return waterLightLeft(extinction, depth) * extinction * (vec3(1.0) - exp(-fades * distance)) / fades;
}
vec3 waterAlbedo(WaterBody b, vec3 extinction) { return mix(b.deep.rgb, b.shallow.rgb, 0.35) * waterExtinction(b) / extinction; }

// El agua sin nada detras, en la direccion `ray`.
vec3 waterFar(WaterBody b, vec3 ray, float depth, vec3 sun_direction, vec3 sun_radiance, vec3 ambient) {
    vec3 extinction = insideExtinction(b);
    return waterAlbedo(b, extinction) * waterPath(extinction, depth, ray, 1000.0) *
           (waterGlowSun(ray, sunInWater(sun_direction), sun_radiance, clamp(sun_direction.y, 0.0, 1.0), waterMixed(extinction, depth)) + waterGlowSky(ray, ambient));
}

// --- Las luces del juego dentro del agua (una linterna, un farol, algo que brilla) ---
// De la luz a lo que alumbra tambien se pierde por el camino (la que solo se desvia, no).
const float kWaterLampLoss = 0.7;
float lampFade(float away, float range) {
    float ratio = away / max(range, 1e-4);
    float window = clamp(1.0 - ratio * ratio * ratio * ratio, 0.0, 1.0);
    return window * window / (away * away + 1.0);  // (la de lighting_body.glsl)
}
int lampCount() { return min(lights.counts.x, 32) + min(lights.counts.y, 8); }
// La luz `i` (las puntuales y detras los focos) en `p`: su radiancia alli, hacia donde queda y a cuanto.
vec3 lampAt(int i, vec3 p, out vec3 to_lamp, out float away) {
    int points = min(lights.counts.x, 32);
    bool spot = i >= points;
    vec4 place = spot ? lights.spots[i - points].position_range : lights.points[i].position_range;
    vec3 d = place.xyz - p;
    away = length(d);
    to_lamp = d / max(away, 1e-4);
    if (away >= place.w) return vec3(0.0);
    float power = lampFade(away, place.w);
    if (!spot) return lights.points[i].color_intensity.rgb * (lights.points[i].color_intensity.a * power);
    SpotLightGpu s = lights.spots[i - points];
    float outer = s.outer_shadow.x;
    float cone = clamp((dot(-to_lamp, normalize(s.direction_intensity.xyz)) - outer) / max(s.color_inner.a - outer, 1e-4), 0.0, 1.0);
    return s.color_inner.rgb * (s.direction_intensity.w * power * cone * cone);
}

// Lo que alumbran en un punto de normal `n`: `dry` sin contar el agua del camino (es como se pinto), y lo que queda de ello.
vec3 lampsOnSurface(vec3 p, vec3 n, vec3 extinction, out vec3 dry) {
    dry = vec3(0.0);
    vec3 wet = vec3(0.0);
    int count = lampCount();
    for (int i = 0; i < count; ++i) {
        vec3 to_lamp;
        float away;
        vec3 light = lampAt(i, p, to_lamp, away) * max(dot(n, to_lamp), 0.0);
        dry += light;
        wet += light * exp(-extinction * (kWaterLampLoss * away));
    }
    return wet;
}

// Y lo que se ve de su luz en el agua misma: el haz. Las muestras se reparten por el angulo que se ve desde la luz
// (Kulla y Fajardo, 2012): junto a ella, donde el agua mas brilla, van juntas, y con pocas sale liso. Sin ruido: uno que
// cambiaba en cada cuadro enganaba al escalador (DLSS, FSR), que dejaba el rastro de lo que se movia y una trama de rayas.
vec3 lampsInWater(vec3 ray, float distance, vec3 extinction, vec3 scatter) {
    const int kSamples = 9;
    vec3 sum = vec3(0.0);
    int points = min(lights.counts.x, 32);
    int count = lampCount();
    for (int i = 0; i < count; ++i) {
        vec4 place = i >= points ? lights.spots[i - points].position_range : lights.points[i].position_range;
        vec3 d = place.xyz - camera.position.xyz;
        float nearest = dot(d, ray);
        float off2 = max(dot(d, d) - nearest * nearest, 0.0);
        float half_chord2 = place.w * place.w - off2;
        if (half_chord2 <= 0.0) continue;
        float half_chord = sqrt(half_chord2);
        float from = max(nearest - half_chord, 0.0);
        float to = min(nearest + half_chord, min(distance, 60.0));
        if (to <= from) continue;
        float off = max(sqrt(off2), 0.15);
        float angle0 = atan((from - nearest) / off);
        float angle1 = atan((to - nearest) / off);
        for (int s = 0; s < kSamples; ++s) {
            float angle = mix(angle0, angle1, (float(s) + 0.5) / float(kSamples));
            float side = off * tan(angle);
            float along = clamp(nearest + side, from, to);
            float metres = (angle1 - angle0) * (off * off + side * side) / off / float(kSamples);
            vec3 to_lamp;
            float away;
            vec3 light = lampAt(i, camera.position.xyz + ray * along, to_lamp, away);
            // Hacia delante mucho mas: mirando a la luz brilla, y de espaldas a ella se ve el haz tenue.
            // (Sin pasarse: una luz junto a la camara lo dejaba todo lechoso.)
            float phase = 4.0 * kWaterPi * (0.55 * phaseHg(dot(ray, to_lamp), 0.4) + 0.45 / (4.0 * kWaterPi)) * (away * away + 1.0) / (away * away + 3.0);
            sum += light * (phase * metres) * exp(-extinction * (along + kWaterLampLoss * away));
        }
    }
    return sum * scatter;
}

// `scene` = lo que se ve al final del rayo, a `distance` metros de la camara.
vec3 waterInside(WaterBody b, vec3 scene, vec3 ray, float distance, vec3 sun_direction, vec3 sun_radiance, vec3 ambient,
                 float t, int steps) {
    int type = int(b.extent.z + 0.5);
    float sun_height = clamp(sun_direction.y, 0.0, 1.0);
    // Agua de bloques en una cueva: poca luz del cielo (extra.w = la de la camara).
    if (type == 3) {
        float sky = b.extra.w * b.extra.w;
        sun_radiance *= sky;
        ambient *= max(sky, 0.03);
    }
    vec3 extinction = insideExtinction(b);
    // Nivel medio del agua (para la luz que baja): el rio y los bloques, el de la camara.
    float level = type >= 2 ? b.extra.z : b.origin.y;

    // --- Niebla del agua (absorcion + luz dispersada) ---
    float depth_below = max(-water.lens.z, 0.0);
    vec3 sun_in_water = sunInWater(sun_direction);
    vec3 scattered = waterAlbedo(b, extinction) * waterPath(extinction, depth_below, ray, distance);
    vec3 from_sun = scattered * waterGlowSun(ray, sun_in_water, sun_radiance, sun_height, waterMixed(extinction, depth_below));
    vec3 color = scene * exp(-extinction * distance) + scattered * waterGlowSky(ray, ambient);
    // (Lo que lleva el agua en suspension devuelve la luz de una linterna aunque el agua sea clara.)
    vec3 lamp_scatter = (waterAlbedo(b, extinction) * extinction + vec3(0.005 * b.under.y)) * 0.09;
    color += lampsInWater(ray, distance, extinction, lamp_scatter);

    if (steps < 1) return color + from_sun;  // (encima va otra cosa: solo la niebla)

    // --- Rayos de sol: la luz del sol que se dispersa, a haces (los de las olas) y con la sombra de lo que hay encima ---
    // Las muestras van mas juntas cerca de la camara, de donde llega casi toda la luz
    // (al ritmo del color que menos se pierde): con pocas basta.
    if (sun_direction.y > 0.02) {
        float fade = max(min(extinction.r, min(extinction.g, extinction.b)), 0.02);
        float reach = 1.0 - exp(-fade * min(distance, 40.0));
        float jitter = fract(52.9829189 * fract(dot(gl_FragCoord.xy + 5.588238 * mod(floor(t * 60.0), 64.0),
                                                        vec2(0.06711056, 0.00583715))));
        vec3 shafts = vec3(0.0);
        vec3 weights = vec3(1e-4);
        for (int i = 0; i < steps; ++i) {
            float along = -log(1.0 - (float(i) + jitter) / float(steps) * reach) / fade;
            vec3 p = camera.position.xyz + ray * along;
            float below_surface = max(level - p.y, 0.0);
            // Patron de las olas proyectado por el sol: haces paralelos a el. Se forman al
            // bajar (justo bajo la superficie la luz aun no se ha juntado) y se borran en lo hondo.
            vec2 entry = p.xz + sun_in_water.xz / sun_in_water.y * below_surface;
            float focus = clamp(b.under.x * (1.0 - exp(-below_surface * 1.5)) * exp(-below_surface * 0.05), 0.0, 1.0);
            float pattern = mix(1.0, min(caustic((entry - b.origin.xz) * 0.35, t * 0.7), 3.0) * 1.15, focus);
            vec3 back = exp((vec3(fade) - extinction * (1.0 - kWaterLightLoss * ray.y)) * along);
            shafts += pattern * sunShadow(p) * back;
            weights += back;
        }
        color += from_sun * shafts / weights;
    } else {
        color += from_sun;
    }

    // --- Particulas en suspension ---
    if (b.under.y > 0.0) {
        float motes = 0.0;
        float cell = 0.45;
        for (int layer = 0; layer < 3; ++layer) {
            float d = 1.1 * exp2(float(layer));
            if (d > distance) break;
            // Las motas derivan despacio con el agua.
            vec3 drift = vec3(0.05, -0.015, 0.03) * t;
            vec3 p = camera.position.xyz + ray * d + drift;
            ivec3 c = ivec3(floor(p / cell));
            vec3 center = (vec3(c) + 0.2 + 0.6 * hash3(c)) * cell;
            vec3 h = hash3(c + ivec3(17, 31, 7));
            if (h.x > 0.35) {
                cell *= 2.0;
                continue;
            }
            // Distancia del centro de la mota al rayo (sin depender de `d`).
            vec3 to_center = center - drift - camera.position.xyz;
            float along = dot(to_center, ray);
            if (along > 0.0 && along < distance) {
                float off_ray = length(to_center - ray * along);
                float radius = 0.0016 * along + 0.0012;
                float twinkle = 0.6 + 0.4 * sin(t * (1.0 + h.y * 2.0) + h.z * 6.283);
                motes += (1.0 - smoothstep(radius * 0.3, radius, off_ray)) * twinkle * exp(-along * 0.15);
            }
            cell *= 2.0;
        }
        vec3 mote_light = (sun_radiance * sun_height * 0.10 + ambient * 0.12) * waterLightLeft(extinction, depth_below);
        color += mote_light * motes * b.under.y;
    }
    return color;
}
#endif
#endif  // WATER_WAVES_ONLY
