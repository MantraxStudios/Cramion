// Agua: datos compartidos por water.vert, water.frag, water_under.frag, water_line.frag y water_voxel.vert.

struct WaterBody {
    vec4 origin;   // xyz origen, w = giro en Y
    vec4 extent;   // xy = medio tamano (lago), z = tipo (0 oceano, 1 lago, 2 rio)
    vec4 shallow;  // rgb dispersion, w = transparencia (m)
    vec4 deep;     // rgb color profundo, w = espuma
    vec4 waves;    // altura, longitud de onda, velocidad, crestas
    vec4 wind;     // viento (rad), dispersion (rad), corriente, ondulacion fina
    vec4 look;     // rugosidad, refraccion, causticas, espuma de orilla (m)
    vec4 extra;    // olas de playa, luz en las crestas, superficie en la camara (rio), -
    vec4 under;    // rayos de sol, particulas, ondas interactivas, espuma de contacto
};

layout(set = 1, binding = 0) uniform WaterBuffer {
    vec4 time_count;     // x = tiempo, y = cuerpos, z = cuerpo con la camara dentro (-1), w = tiempo del oceano
    vec4 ripple;         // ondas interactivas: x = 1 si hay
    vec4 cascade_size;   // oceano FFT: lado de cada cascada (m); 0 = sin espectro
    vec4 cascade_slope;  // varianza de la pendiente de cada cascada
    vec4 ocean;          // x choppiness, y altura significativa, z niveles del clipmap, w calidad Baja (1)
    vec4 ripple_window[2];  // ventana de cada nivel de ondas: xy = esquina (x, z), z = 1 / lado (m), w = celdas por lado
    vec4 bed_window[3];     // ventana de cada capa del mapa del fondo: xy = esquina, z = 1 / lado (m), w = 1 si vale
    vec4 bed_plane[3];      // nivel del agua con que se hizo: altura = x * X + y * Z + z
    vec4 level;             // el agua de alrededor de la camara: el mismo plano, w = su cuerpo (-1 = ninguna)
    vec4 lens;              // camara a ras: x = distancia del cristal (m), y = 1 si cerca, z = metros sobre el agua, w = menisco (m)
    vec4 shore;             // olas de orilla del oceano: x periodo (s), y altura (m), z pendiente de playa de referencia
    vec4 breeze;            // rizado de lagos y rios: x capa y y escala del grande, z capa y w escala del pequeno
    vec4 breeze_gain;       // x, y = a cuanto se multiplica cada uno
    WaterBody bodies[16];
} water;

// Ondas de lo que se mueve por el agua (water_ripples.comp): r altura (m), gb pendiente (x, z), a espuma.
layout(set = 1, binding = 1) uniform sampler2DArray ripple_map;
// Oceano FFT (water_fft.comp): una capa por cascada, con mipmaps.
layout(set = 1, binding = 2) uniform sampler2DArray ocean_displacement;  // xyz desplazamiento, w espuma
layout(set = 1, binding = 3) uniform sampler2DArray ocean_derivatives;   // dY/dx, dY/dz, dX/dx, dZ/dz
// Mapa del fondo visto desde arriba (water_maps.comp), tres ventanas alrededor de la camara:
// r = altura del fondo (o de lo solido) sobre el nivel del agua (m), g = distancia a lo que la
// corta (m), b = hondura suave (m), a = por donde va la chapa de una barca (m).
layout(set = 1, binding = 4) uniform sampler2DArray water_bed;
// Espuma: r encaje (0..1 repartido por igual: con densidad d se ve la fraccion d), g burbujas,
// b red de causticas, a ruido suave.
layout(set = 1, binding = 5) uniform sampler2D foam_map;

layout(push_constant) uniform PushConstants {
    uint body;
    uint mesh;  // 0 lago, 1 oceano, 2 rio, 3 bloques (water_voxel.vert)
    uint levels;  // niveles de la malla (lago)
    uint pad;
    vec4 origin;  // bloques: esquina de la seccion
} push;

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

// --- Ondas de lo que se mueve ---
// `spacing` = metros entre muestras de quien pregunta (la malla o el pixel).
vec4 rippleAt(vec2 xz, float rest, float spacing) {
    if (water.ripple.x < 0.5 || abs(rest - waterPlane(water.level, xz)) > 0.75) return vec4(0.0);
    vec4 r = vec4(0.0);
    for (int l = 0; l < 2; ++l) {
        vec4 w = water.ripple_window[l];
        vec2 uv = (xz - w.xy) * w.z;
        if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) continue;
        r += textureLod(ripple_map, vec3(uv, float(l)), max(log2(max(spacing, 1e-4) * w.z * w.w), 0.0));
    }
    return r;
}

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
// Donde el fondo sube despacio las olas largas se frenan, se ponen paralelas a
// la orilla, crecen, rompen y suben por la arena. La fase sale solo de la
// hondura (lo que tarda la ola en llegar con velocidad raiz(g h)) y el tamano
// no pasa de 0,78 veces la hondura (rompe). MISMA cuenta en Water.cpp (shoreWave).
struct ShoreWave {
    float height;  // m
    float slope;   // d altura / d hondura
    float foam;    // densidad de espuma 0..1
    float crest;   // 0..1: la cresta (luz que la atraviesa)
    float front;   // 0..1: la ola llega ahora (el borde sube por la arena)
};
ShoreWave shoreWave(vec2 p, float depth, vec2 gradient, float t, float period, float height, vec2 wind) {
    ShoreWave w = ShoreWave(0.0, 0.0, 0.0, 0.0, 0.0);
    float breaking = height / 0.78;  // hondura a la que rompe
    if (height < 0.004 || depth > breaking * 5.0 || depth < -height * 0.6 - 0.05) return w;
    float steep = length(gradient);
    float mask = smoothstep(0.004, 0.016, steep) * (1.0 - smoothstep(0.35, 0.7, steep));
    if (mask <= 0.0) return w;
    vec2 to_shore = -gradient / max(steep, 1e-5);
    mask *= mix(0.4, 1.0, clamp(dot(to_shore, wind) * 0.8 + 0.6, 0.0, 1.0));
    mask *= 1.0 - smoothstep(breaking * 1.6, breaking * 5.0, depth);
    float base = max(depth, 0.0) + 0.02 * height;
    float travel = 2.0 * sqrt(base / 9.81) / water.shore.z;  // s hasta la orilla
    float phase = (t + travel) / period + waterNoise(p * 0.035) * 1.1 + waterNoise(p * 0.13 + 7.3) * 0.22;
    float id = floor(phase + 0.5);
    float u = phase - id;  // < 0: la cresta aun no ha llegado; > 0: ya paso
    // Cada ola, distinta (y distinta a lo largo de la playa).
    float strength = mix(0.35, 1.2, waterNoise(p * 0.05 + vec2(id * 13.7, id * 5.1)));
    float cap = 0.72 * max(depth, 0.0) + 0.09 * height + 0.01;
    float target = height * strength;
    float size = target * cap / (target + cap) * 1.35 * mask;
    float broken = smoothstep(0.55, 1.05, target / max(cap, 1e-4));  // 1 = rompiendo
    float front = mix(0.17, 0.045, broken);
    float back = mix(0.20, 0.30, broken);
    float s = u < 0.0 ? front : back;
    float g = exp(-(u * u) / (s * s));
    w.height = size * (g - 0.27);
    w.slope = size * g * (-2.0 * u / (s * s)) * (1.0 / (sqrt(9.81 * max(base, 0.03)) * water.shore.z * period));
    w.crest = g * mask * clamp(size / max(height, 1e-3) * 1.5, 0.0, 1.0);
    w.front = exp(-(u - 0.04) * (u - 0.04) / 0.014) * mask;
    // Espuma: el rodillo en la cresta y lo que deja detras, que se deshace en
    // segundo y medio: agua clara hasta que llega la siguiente.
    float since = (u < 0.0 ? 1.0 + u : u) * period;
    float roller = u < 0.0 ? exp(-(u * u) / (front * front * 0.5)) : exp(-u * period / 0.45);
    float trail = exp(-since / 1.5) * 0.66;
    w.foam = broken * mask * clamp(strength * 1.15, 0.0, 1.0) * max(roller * 0.95, trail);
    return w;
}
// Periodo y altura (m) de las olas de orilla de un cuerpo.
vec2 shoreParams(WaterBody b, bool ocean) {
    if (ocean) return water.shore.xy * vec2(1.0, b.extra.x);
    return vec2(clamp(sqrt(2.0 * kWaterPi * max(b.waves.y, 0.1) / 9.81), 1.2, 6.0), b.waves.x * 0.45 * b.extra.x);
}
// Hacia donde baja el fondo (m por m).
vec2 depthGradient(vec2 xz, float rest, float depth) {
    float e = 0.75;
    return vec2(waterDepthSmooth(xz + vec2(e, 0.0), rest) - depth, waterDepthSmooth(xz + vec2(0.0, e), rest) - depth) / e;
}

// Causticas: la luz del sol que las olas concentran en el fondo (0 .. ~4):
// dos redes que se mueven; brilla donde coinciden.
// Las usan water.frag (el fondo visto a traves de la superficie) y
// water_under.frag (lo que hay bajo el agua visto desde dentro).
float caustic(vec2 p, float t) {
    vec2 a = p * 0.23 + vec2(t * 0.021, t * 0.013);
    vec2 b = vec2(p.x * 0.8 - p.y * 0.6, p.x * 0.6 + p.y * 0.8) * 0.31 - vec2(t * 0.017, -t * 0.024);
    float c = min(textureLod(foam_map, a, 0.0).b, textureLod(foam_map, b, 0.0).b);
    return c * c * 9.0;
}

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

// Altura de la superficie del cuerpo en (x, z) del mundo, con todo lo que la
// mueve (olas, fondo, orilla, ondas): la misma que dibuja water.vert.
float waterSurfaceHeight(WaterBody b, vec2 xz, float t) {
    int type = int(b.extent.z + 0.5);
    bool here = int(water.level.w + 0.5) == int(push.body) && water.level.w > -0.5;
    float rest = type == 2 && here ? waterPlane(water.level, xz) : (type >= 2 ? b.extra.z : b.origin.y);
    float ripple = rippleAt(xz, rest, 0.05).x;
    vec3 n;
    float j;
    if (type == 3) return rest + clamp(ripple, -0.08, 0.08);
    vec2 p = xz - b.origin.xz;
    float depth = type == 2 ? kDeepWater : waterDepthSmooth(xz, rest);
    float height = rest + ripple;
    if (type != 2) {
        vec2 params = shoreParams(b, type == 0);
        if (depth < params.y * 7.0) {
            height += shoreWave(p, depth, depthGradient(xz, rest, depth), t, params.x, params.y, vec2(cos(b.wind.x), sin(b.wind.x))).height;
        }
    }
    if (type == 0 && oceanAvailable()) return height + oceanHeight(p, oceanShoal(depth));
    // La ola tambien desplaza en horizontal: se busca el punto que acaba
    // bajo `xz` (como sampleWater en la CPU). Con la altura del punto sin
    // desplazar la linea del agua no coincidia con la superficie que se ve.
    vec2 q = p;
    for (int i = 0; i < 3; ++i) q = p - gerstnerWaves(b, q, t, 0.0, depth, n, j).xz;
    return height + gerstnerWaves(b, q, t, 0.0, depth, n, j).y;
}

// --- La camara a medias ---
// El objetivo no es un punto: es un cristal a unos centimetros (water.lens.x).
// Cada pixel empieza a mirar donde su rayo sale del cristal, y ese punto esta
// dentro o fuera del agua. Devuelve los metros sobre (+) o bajo (-) la
// superficie. `scene_z` = metros hasta lo que hay detras (si esta mas cerca
// que el cristal, manda). Lo usan la superficie, la niebla de debajo y la
// linea del agua: los tres con la misma respuesta, y ningun pixel se queda sin.
float lensAbove(WaterBody b, vec2 uv, float scene_z, float t) {
    if (water.lens.y < 0.5) return water.lens.z;
    vec4 near = camera.inverse_view_projection * vec4(uv * 2.0 - 1.0, 0.0, 1.0);
    vec3 to_near = near.xyz / near.w - camera.position.xyz;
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
    vec3 extinction = waterExtinction(b);
    // Nivel medio del agua (para la luz que baja): el rio y los bloques, el de la camara.
    float level = type >= 2 ? b.extra.z : b.origin.y;

    // --- Niebla del agua (absorcion + luz dispersada) ---
    // Mas oscura cuanto mas hondo (la luz llega de arriba).
    float depth_below = max(-water.lens.z, 0.0);
    vec3 in_scatter = waterInScatter(b, sun_radiance, sun_height, ambient, depth_below);
    // Mirando hacia abajo la luz dispersada se oscurece (llega menos) y hacia
    // arriba se aclara un poco (el brillo de la superficie).
    in_scatter *= mix(0.55, 1.25, ray.y * 0.5 + 0.5);
    vec3 transmittance = exp(-extinction * distance);
    vec3 color = scene * transmittance + in_scatter * (vec3(1.0) - transmittance);

    if (steps < 1) return color;  // (encima va otra cosa: solo la niebla)

    // --- Rayos de sol ---
    // Las muestras van mas juntas cerca de la camara, de donde llega casi toda la luz
    // (al ritmo del color que menos se pierde): con pocas basta.
    if (b.under.x > 0.0 && sun_direction.y > 0.02) {
        float fade = max(min(extinction.r, min(extinction.g, extinction.b)), 0.02);
        float reach = 1.0 - exp(-fade * min(distance, 40.0));
        float jitter = fract(52.9829189 * fract(dot(gl_FragCoord.xy + 5.588238 * mod(floor(t * 60.0), 64.0),
                                                        vec2(0.06711056, 0.00583715))));
        vec3 shafts = vec3(0.0);
        for (int i = 0; i < steps; ++i) {
            float along = -log(1.0 - (float(i) + jitter) / float(steps) * reach) / fade;
            vec3 p = camera.position.xyz + ray * along;
            float below_surface = level - p.y;
            if (below_surface <= 0.0) continue;
            // Patron de las olas proyectado por el sol: haces paralelos a el.
            vec2 entry = p.xz + sun_direction.xz / max(sun_direction.y, 0.2) * below_surface;
            float pattern = 0.3 + 0.7 * clamp(caustic((entry - b.origin.xz) * 0.35, t * 0.7) * 0.35, 0.0, 1.0);
            vec3 down = exp(-extinction * (below_surface / max(sun_direction.y, 0.2)));
            vec3 back = exp((vec3(fade) - extinction) * along);
            shafts += pattern * sunShadow(p) * down * back;
        }
        shafts *= reach / (fade * float(steps));
        float phase = phaseHg(dot(ray, sun_direction), 0.6);
        // Coeficiente de dispersion: lo que no absorbe el agua (su color).
        vec3 scattering = clamp(b.shallow.rgb, 0.0, 1.0) * 0.12;
        color += sun_radiance * scattering * shafts * phase * b.under.x * 4.0;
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
                float radius = 0.004 * along + 0.002;
                float twinkle = 0.6 + 0.4 * sin(t * (1.0 + h.y * 2.0) + h.z * 6.283);
                motes += (1.0 - smoothstep(radius * 0.3, radius, off_ray)) * twinkle * exp(-along * 0.15);
            }
            cell *= 2.0;
        }
        vec3 mote_light = waterInScatter(b, sun_radiance, sun_height, ambient, depth_below) * 3.0 +
                          sun_radiance * sun_height * 0.05;
        color += mote_light * motes * b.under.y;
    }
    return color;
}
#endif
