// Hierba y plantas de los terrenos (TerrainGrass.cpp): lo que comparten
// grass_cull.comp, grass.vert, grass.frag, plant_cull.comp, plant_sort.comp,
// plant.vert, plant.frag y plant_shadow.vert. Debe coincidir con GpuGrassParams
// (TerrainGrass.cpp).

const int kMaxGrassInteractors = 32;
const int kMaxGrassWater = 24;
const int kMaxGrassPlants = 40;
const int kGrassCanopySide = 64;

// Una brizna: 20 bytes.
struct GrassBlade {
    uint xz;     // 16 + 16 bits: 1/128 m desde grass.origin (fijo al mundo)
    float y;     // el pie (mundo)
    uint shape;  // 8 bits cada uno: giro, altura, anchura, inclinacion
    uint look;   // fase 5, tono de la mata 5, frondosa 4, seca 4, cesped de alrededor 4 (/ 2 alturas), sol 4 (/ 1.5), clase 2, azar 4
    uint push;   // snorm8: empuje x, z (en alturas de la brizna / 1.5) y normal del suelo x, z
};
const uint kBladeGrass = 0u;   // hoja
const uint kBladeDead = 1u;    // paja
const uint kBladeSpike = 2u;   // tallo con espiga
const uint kBladeBroken = 3u;  // hoja rota

struct GrassPlant {
    vec4 tint;   // rgb multiplica su color, a = tipo (asset::PlantKind)
    vec4 grow;   // x = parte de las plantas de su clase (0..1), y = tamano, z = en corros (0..1), w = 1 / tamano del corro
    vec4 place;  // x = capa propia (-1 = donde la hierba), y = humedad que le gusta (-1 = cualquiera), z = pendiente maxima (tangente), w = hasta aqui el detalle entero (m)
    vec4 range;  // x, y = altura minima y maxima (mundo), z = fin del nivel medio (m), w = hasta donde se ve (m)
    vec4 size;   // x = rejilla (0 pequenas, 1 grandes, 2 arbustos), y = cuanta agua aguanta sobre el pie (m), z = altura a escala 1, w = radio
    vec4 body;   // x = cuanto cede al viento y a los empujes (1 = como la hierba, 0 = caido en el suelo), y = 1: su luz sigue el volumen de la mata, z = fin del tercer nivel (m; 0 = no tiene cuarto), w = 1: se estira hasta asomar del cesped, 2: va por encima de la hierba
    vec4 site;   // cuanto mas crece ahi (0 = le da igual, -1 = nada): x = bajo las copas de los arboles, y = al borde del bosque, z = en hondonadas y barrancos, w = en las lindes de la hierba (junto al camino, al pie de la roca)
};

layout(std140, set = GRASS_SET, binding = 0) uniform GrassParams {
    vec4 rings;        // x = separacion de la rejilla mas fina (m), y = hasta aqui toda la densidad (m), z = donde la anchura es la pedida (m), w = distancia maxima
    vec4 lists;        // xyz = donde acaba cada lista (m; la cuarta, en rings.w), w = empieza a desvanecerse
    uvec4 capacity;    // briznas que caben en cada una de las 4 listas
    vec4 shape;        // x = altura (m), y = variacion, z = anchura (m), w = curvatura
    vec4 base_color;   // rgb (sRGB), a = variacion de color
    vec4 tip_color;    // rgb, a = viento
    vec4 dry_color;    // rgb, a = interaccion
    vec4 wind;         // xy = direccion, z = segundos, w = segundos del frame anterior
    vec4 camera_pos;   // xyz = camara, w = m2 de hoja por m2 de suelo (de cerca)
    vec4 origin;       // xz = origen de GrassBlade.xz, y = umbral de la capa, w = humedad general
    ivec4 layers;      // x = capa donde crece, y = capa seca (-1 = ninguna), z = interactores, w = tramos de agua
    ivec4 plant_info;  // x = especies, y = plantas que caben, z = nivel minimo de detalle, w = 1: hay rodales bajos (grassLow)
    vec4 plant_cells;  // lado de la celda de cada rejilla (m): x pequenas, y grandes, z arbustos; w = altura del centro de un arbusto (m)
    vec4 plant_rates;  // xyz = plantas por celda a pleno peso; w = radio de la esfera que contiene un arbusto (m)
    vec4 sun;          // xyz = hacia el sol, w = extincion del cesped (1/m): auto-sombra y oclusion
    mat4 view_projection;
    vec4 interactors[kMaxGrassInteractors];  // xyz = centro, w = radio
    vec4 water[kMaxGrassWater * 2];          // rio: a.xyz + media anchura, b.xyz + 0; lago: centro + giro, medias medidas x, z, 0, 1; mar: (0, nivel, 0, 0), w = 2
    GrassPlant plants[kMaxGrassPlants];
    vec4 canopy;                              // copas de los arboles: xz = esquina de su rejilla, y = 1 / celda, w = 1 si hay
    uvec4 canopy_cells[kGrassCanopySide * kGrassCanopySide / 16];  // un byte por celda: cuanto tapan
    vec4 shadow[6];                           // los mapas de sombra de las plantas (plant_shadow.glsl: lights.plant_shadow)
} grass;

// --- Azar ---

float grassHash(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

vec2 grassHash2(vec2 p) {
    return vec2(grassHash(p), grassHash(p + vec2(17.13, 31.71)));
}

#include "grass_field.glsl"

// Viento: una ola que recorre el campo mas un temblor rapido propio (`phase`).
// Metros por metro de altura.
vec2 grassWind(vec2 xz, float phase, float seconds) {
    vec2 dir = grass.wind.xy;
    float along = dot(xz, dir);
    float across = dot(xz, vec2(-dir.y, dir.x));
    float gust = sin(seconds * 1.3 - along * 0.18 + sin(across * 0.11) * 1.4) * 0.5 + 0.5;
    gust = gust * gust * (0.6 + 0.4 * sin(seconds * 0.37 - along * 0.05));
    float flutter = sin(seconds * 4.7 + phase) * 0.12 + sin(seconds * 2.3 + phase * 1.7) * 0.08;
    return (dir * (gust * 0.55 + flutter) + vec2(-dir.y, dir.x) * flutter * 0.45) * grass.tip_color.a;
}

// Lo que empujan los objetos fisicos y los personajes a algo de `height`
// metros en `base`: xy hacia fuera (en alturas), z = aplastado (0..1).
vec3 grassPush(vec3 base, float height) {
    vec3 push = vec3(0.0);
    for (int i = 0; i < grass.layers.z; ++i) {
        vec4 s = grass.interactors[i];
        vec3 d = base - s.xyz;
        float vertical = max(-d.y - height, d.y - s.w);  // por encima de la punta o por debajo del objeto
        if (vertical > 0.0) continue;
        float dist = length(d.xz);
        float reach = s.w + height * 0.6;
        if (dist >= reach) continue;
        float strength = 1.0 - smoothstep(s.w * 0.4, reach, dist);
        vec2 away = dist > 1e-3 ? d.xz / dist : vec2(1.0, 0.0);
        push.xy += away * strength * 1.2;
        push.z = max(push.z, strength);
    }
    float amount = grass.dry_color.a;
    push.xy *= amount;
    float reach = length(push.xy);
    if (reach > 1.45) push.xy *= 1.45 / reach;
    push.z = clamp(push.z * amount, 0.0, 1.0);
    return push;
}

// Lo mas cercano de los rios, los lagos y el mar: x = distancia a la orilla
// (m, < 0 dentro), y = altura del agua ahi. Sin agua cerca, x muy grande.
// `ground`: la altura del suelo (del mar solo se sabe el nivel).
vec2 grassWater(vec2 xz, float ground) {
    vec2 best = vec2(1e6, -1e6);
    for (int i = 0; i < grass.layers.w; ++i) {
        vec4 a = grass.water[i * 2];
        vec4 b = grass.water[i * 2 + 1];
        float d;
        float level;
        if (b.w < 0.5) {
            vec2 ab = b.xz - a.xz;
            float t = clamp(dot(xz - a.xz, ab) / max(dot(ab, ab), 1e-6), 0.0, 1.0);
            d = length(xz - a.xz - ab * t) - a.w;
            level = mix(a.y, b.y, t);
        } else if (b.w > 1.5) {
            d = (ground - a.y) * 5.0;
            level = a.y;
        } else {
            vec2 r = xz - a.xz;
            float c = cos(a.w);
            float s = sin(a.w);
            vec2 q = abs(vec2(r.x * c + r.y * s, r.y * c - r.x * s)) - b.xy;
            d = length(max(q, vec2(0.0))) + min(max(q.x, q.y), 0.0);
            level = a.y;
        }
        if (d < best.x) best = vec2(d, level);
    }
    return best;
}

// Cuanto tapan ese sitio las copas de los arboles (0..1).
float grassCanopy(vec2 xz) {
    if (grass.canopy.w < 0.5) return 0.0;
    vec2 p = (xz - grass.canopy.xz) * grass.canopy.y - 0.5;
    ivec2 i = ivec2(floor(p));
    if (any(lessThan(i, ivec2(0))) || any(greaterThan(i, ivec2(kGrassCanopySide - 2)))) return 0.0;
    vec2 f = p - vec2(i);
    float v[4];
    for (int k = 0; k < 4; ++k) {
        uint n = uint((i.y + (k >> 1)) * kGrassCanopySide + i.x + (k & 1));
        v[k] = float((grass.canopy_cells[n >> 4u][(n >> 2u) & 3u] >> ((n & 3u) * 8u)) & 255u) / 255.0;
    }
    return mix(mix(v[0], v[1], f.x), mix(v[2], v[3], f.x), f.y);
}

// Los rodales bajos, solo al raso: al pie de un arbol, uno parecia un claro
// recortado alrededor del tronco.
float grassLowOpen(vec2 xz, float crown) {
    return grassLow(xz) * (1.0 - smoothstep(0.08, 0.5, crown));
}

// Un plano lateral de la vista: 4 pruebas (sin cerca ni lejos).
bool grassInView(vec3 center, float radius) {
    mat4 m = grass.view_projection;
    vec4 r0 = vec4(m[0][0], m[1][0], m[2][0], m[3][0]);
    vec4 r1 = vec4(m[0][1], m[1][1], m[2][1], m[3][1]);
    vec4 r3 = vec4(m[0][3], m[1][3], m[2][3], m[3][3]);
    vec4 planes[4] = vec4[](r3 + r0, r3 - r0, r3 + r1, r3 - r1);
    for (int i = 0; i < 4; ++i) {
        vec4 p = planes[i];
        if (dot(p.xyz, center) + p.w < -radius * length(p.xyz)) return false;
    }
    return true;
}
