// Lo que comparten las pasadas del fuego y el humo simulados (FireVolumes.h):
// los datos de cada volumen, sus texturas 3D y las cuentas de la rejilla.
//
// Cada volumen es una caja alineada con el mundo con dos rejillas: la de la
// velocidad (celdas de lado `h`, con cada componente en su cara, "MAC") y la de
// lo que se ve, al doble de resolucion:
//   r = temperatura (1 = llama viva), g = humo (1 = denso), b = vida de la llama
//   (1 = recien salida, 0 = se apaga), a = edad del humo (0 = nuevo .. 1 = viejo)
//
// Antes de incluirlo, FIRE_SET0 y FIRE_SET1 dicen en que set va cada cosa
// (0 y 1 en los de computo).

#ifndef FIRE_VOLUME_GLSL
#define FIRE_VOLUME_GLSL

const int kFireFloor = 1;    // la caja tiene suelo: por debajo no entra aire
const int kFireTiled = 2;    // la caja se repite en x y z (las llamas de un incendio)
const int kFireZone = 4;     // la fuente es el mapa de un incendio (FirePass)
const int kFireLevels = 4;   // niveles de la presion (cada uno, la mitad de celdas)

// GpuFireVolume (FireVolumes.h), std430.
struct FireVolumeGpu {
    vec4 box_min;      // xyz = esquina (m, escena), w = lado de una celda de velocidad (m)
    vec4 box_size;     // xyz = medidas (m), w = altura del suelo (m, escena)
    ivec4 grid;        // xyz = celdas de velocidad, w = marcas (kFire...)
    vec4 source;       // xyz = centro de la fuente (m, escena), w = forma (0 disco, 1 esfera, 2 caja); de un incendio, y = altura de referencia de su mapa
    vec4 source_size;  // xyz = radios o medias medidas (m), w = ancho del borde (m); de un incendio: xy = hacia donde se deshace el humo, zw = cuanto se tumba la llama por m
    vec4 emit;         // x = llama (0..1), y = humo (por s), z = calor sin llama, w = velocidad de salida (m/s)
    vec4 motion;       // x = flotacion (m/s2 con temperatura 1), y = arrastre del viento (1/s), z = remolinos (1/s), w = turbulencia (m/s2)
    vec4 decay;        // x = 1 / vida de la llama (1/s), y = enfriamiento (1/s), z = enfriamiento de lo muy caliente (1/s), w = disipacion del humo (1/s)
    vec4 burn;         // x = cuanto se expande la llama (1/s), y = hollin que deja (por s), z = baldosas de turbulencia por m, w = expansion de la explosion (1/s, de todo lo que arde)
    vec4 tongues;      // x = baldosas por m de las manchas de la fuente, y = baldosas por s, z = pliegues de la llama, w = segundos de cada fase de los pliegues
    vec4 flow;         // x = a que velocidad sube la llama (m/s), y = cuanto se estiran los pliegues, z = 1 / altura de la llama, w = libre
    vec4 flame;        // rgb = tinte de la llama, w = intensidad
    vec4 heat;         // x = opacidad de la llama (1/m), y = temperatura de los bordes (K), z = del nucleo (K), w = brasa del humo (0..1)
    vec4 smoke;        // rgb = color (albedo), w = extincion con densidad 1 (1/m)
    vec4 wind;         // xyz = viento arriba de la caja (m/s; junto al suelo hay menos), w = semilla (0..1)
    vec4 detail;       // x = fuerza del detalle del humo, y = baldosas por m, z = del detalle de la llama, w = segundos de cada fase
    vec4 fade;         // x = desde donde se deshace arriba (0..1 de la altura), y = borde de los lados (m), z = presencia (0..1), w = metros por paso
    ivec4 extra;       // x = primer obstaculo, y = cuantos, z = capa del incendio (FirePass), w = volumen de su alfombra de llamas (-1 = aun no hay)
    vec4 zone;         // de un incendio: xy = esquina (x, z), z = lado (m), w = altura de la llama (m); de los demas: xy = hacia donde se deshace el humo con el viento (0..1)
    vec4 shape;        // xy = coseno y seno del giro de la fuente, z = cuanto manda el tinte sobre el color natural (0..1), w = parte del mapa que usa un incendio
};

// GpuFireShape (FireVolumes.h): lo que se cruza con el fuego.
struct FireShapeGpu {
    vec4 a;         // xyz = centro o punto 0, w = tipo (0 esfera, 1 caja, 2 capsula, 3 plano)
    vec4 b;         // xyz = medias medidas, punto 1 o (d, 0, 0), w = radio
    vec4 rotation;  // cuaternion de la caja
    vec4 velocity;  // m/s
};

#ifndef FIRE_SET0
#define FIRE_SET0 0
#endif
#ifndef FIRE_SET1
#define FIRE_SET1 1
#endif

// --- Set 0: un volumen (dos sets por volumen: cual se lee y cual se escribe) ---
layout(set = FIRE_SET0, binding = 0) uniform sampler3D velocity_in;
layout(set = FIRE_SET0, binding = 1, rgba16f) uniform image3D velocity_next;
layout(set = FIRE_SET0, binding = 2) uniform sampler3D center_in;  // velocidad en el centro, a = hueco libre
layout(set = FIRE_SET0, binding = 3, rgba16f) uniform writeonly image3D center_out;
layout(set = FIRE_SET0, binding = 4) uniform sampler3D curl_in;    // remolino, a = cuanto gira
layout(set = FIRE_SET0, binding = 5, rgba16f) uniform writeonly image3D curl_out;
layout(set = FIRE_SET0, binding = 6) uniform sampler3D scalars_in;
layout(set = FIRE_SET0, binding = 7, rgba16f) uniform writeonly image3D scalars_next;
layout(set = FIRE_SET0, binding = 8) buffer FireSolver { uint data[]; } solver;
layout(set = FIRE_SET0, binding = 9) uniform sampler3D glow_in;    // rgb = luz que da la llama por m, a = extincion (1/m); 4 mips
layout(set = FIRE_SET0, binding = 10, rgba16f) uniform writeonly image3D glow_out[4];
layout(set = FIRE_SET0, binding = 11) uniform sampler3D bricks_in;  // r = hay humo, g = hay llama
layout(set = FIRE_SET0, binding = 12, rgba8) uniform writeonly image3D bricks_out;
layout(set = FIRE_SET0, binding = 13) uniform sampler3D light_in;   // rgb = luz de todas partes, a = camino optico hasta el sol
layout(set = FIRE_SET0, binding = 14, rgba16f) uniform writeonly image3D light_out;

// --- Set 1: el cuadro ---
layout(std140, set = FIRE_SET1, binding = 0) uniform CameraBuffer {
    mat4 view;
    mat4 projection;
    mat4 view_projection;
    mat4 inverse_view_projection;
    vec4 position;
    mat4 unjittered_view_projection;
    mat4 previous_view_projection;
    vec4 jitter;  // xy = desplazamiento de este cuadro en NDC
} camera;

// GpuFireFrame (FireVolumes.h).
const int kFireLights = 8;
layout(std140, set = FIRE_SET1, binding = 1) uniform FireFrame {
    vec4 to_sun;        // xyz = hacia el sol o la luna, w = segundos (reloj del fuego)
    vec4 sun;           // rgb = su radiancia, w = cuadro del ruido
    vec4 cloud_shadow;  // lights.cloud_shadow
    vec4 ground;        // rgb = luz que devuelve el suelo, w = cuanto cielo llega
    vec4 sizes;         // xy = texeles que se trazan, zw = texeles del resultado
    vec4 pattern;       // xy = texel que toca de cada bloque, z = texeles por rayo (1, 2 a tresbolillo o 4), w = 1 si hay historia
    vec4 options;       // x = pasos por rayo, y = s desde el cuadro anterior, z = exposicion con la que se ve, w = lo mas clara que sale una llama (fireFilm)
    ivec4 counts;       // x = luces locales, y = volumenes, zw = libres
    vec4 light_position[kFireLights];  // xyz, w = alcance (m)
    vec4 light_color[kFireLights];     // rgb = color * intensidad
} fire;
layout(std430, set = FIRE_SET1, binding = 2) readonly buffer FireVolumes { FireVolumeGpu volumes[]; };
layout(std430, set = FIRE_SET1, binding = 3) readonly buffer FireShapes { FireShapeGpu shapes[]; };
layout(set = FIRE_SET1, binding = 4) uniform sampler3D fire_noise;  // el de las nubes (CloudNoise): r = Perlin-Worley, gba = burbujas
layout(set = FIRE_SET1, binding = 5) uniform sampler2D blue_noise;
layout(set = FIRE_SET1, binding = 6) uniform sampler2D scene_depth;

layout(set = FIRE_SET1, binding = 17) uniform sampler2DArray zone_map;     // incendios (FirePass): r = carbonizado, g = calor, b = humo, a = humo ancho
layout(set = FIRE_SET1, binding = 18) uniform sampler2DArray zone_height;  // su suelo, desde la altura de referencia (m)

// Lo que hay que saber de cada pasada.
layout(push_constant) uniform FirePush {
    ivec4 info;   // x = volumen, y = que hacer, z = nivel, w = color / paso
    vec4 step;    // x = s de este paso, y = reloj, zw = libres
    vec4 shift;   // xyz = lo que se ha movido la caja desde el paso anterior (m), w = 1 si hay algo que leer
    ivec4 rect;   // trazado: xy = primer texel, zw = cuantos
} push;

#define FIRE_VOLUME volumes[push.info.x]

// De los rayos de este cuadro a los texeles del resultado.
ivec2 fireBlock() {
    int rays = int(fire.pattern.z);
    return ivec2(rays > 1 ? 2 : 1, rays > 2 ? 2 : 1);
}
ivec2 fireTexel(ivec2 cell) {
    ivec2 offset = ivec2(fire.pattern.xy);
    if (int(fire.pattern.z) == 2) offset.x = (offset.x + cell.y) & 1;
    return cell * fireBlock() + offset;
}
// Por donde pasa en su texel el rayo de este cuadro (de -0,5 a 0,5): todos por el mismo
// sitio y cada cuadro por otro. Los bordes salen lisos y sin grano aunque no haya TAA.
vec2 fireAim() {
    return fire.pattern.w > 0.5 ? fract(fire.sun.w * vec2(0.75487767, 0.56984029) + 0.5) - 0.5 : vec2(0.0);
}

bool fireFlag(FireVolumeGpu v, int flag) { return (v.grid.w & flag) != 0; }

// Ruido de media 0 y desviacion 0,5 (el Perlin-Worley de las nubes tiene 0,668 de
// media y 0,064 de desviacion: con otra media, la llama se iria siempre al mismo lado).
float fireNoise(vec3 p) { return (textureLod(fire_noise, p, 0.0).r - 0.668) * 7.8; }
vec3 fireNoise3(vec3 p) {
    return vec3(fireNoise(p), fireNoise(p.yzx + vec3(0.37, 0.71, 0.13)), fireNoise(p.zxy + vec3(0.83, 0.29, 0.57)));
}

// Coordenada (0..1) de lectura: en las cajas que se repiten da la vuelta; en las
// demas no se sale (el muestreador repite y al otro lado hay otra cosa).
vec3 fireWrap(vec3 texel, vec3 size, bool tiled) {
    vec3 limited = clamp(texel, vec3(0.5), size - 0.5);
    if (tiled) limited.xz = texel.xz;
    return limited / size;
}

// Fuera de la caja (en celdas): 1 fuera, 0 dentro.
bool fireOutside(vec3 g, vec3 n, bool tiled) {
    if (g.y >= n.y || g.y < 0.0) return true;
    return !tiled && (g.x < 0.0 || g.z < 0.0 || g.x > n.x || g.z > n.z);
}

// Interpolacion de Catmull-Rom con 7 lecturas (la del centro y una por cara) y
// acotada por las 8 vecinas: mueve la llama sin emborronarla ni inventar picos.
vec4 fireSharp(sampler3D map, vec3 p, vec3 size, bool tiled) {
    vec3 c = floor(p - 0.5) + 0.5;
    vec3 f = p - c;
    vec3 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
    vec3 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
    vec3 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
    vec3 w3 = f * f * (-0.5 + 0.5 * f);
    vec3 w12 = w1 + w2;
    vec3 t0 = fireWrap(c - 1.0, size, tiled);
    vec3 t3 = fireWrap(c + 2.0, size, tiled);
    vec3 t = fireWrap(c + w2 / w12, size, tiled);
    float k = w12.x * w12.y * w12.z;
    vec4 sum = textureLod(map, t, 0.0) * k;
    float total = k;
    k = w0.x * w12.y * w12.z;
    sum += textureLod(map, vec3(t0.x, t.yz), 0.0) * k;
    total += k;
    k = w3.x * w12.y * w12.z;
    sum += textureLod(map, vec3(t3.x, t.yz), 0.0) * k;
    total += k;
    k = w12.x * w0.y * w12.z;
    sum += textureLod(map, vec3(t.x, t0.y, t.z), 0.0) * k;
    total += k;
    k = w12.x * w3.y * w12.z;
    sum += textureLod(map, vec3(t.x, t3.y, t.z), 0.0) * k;
    total += k;
    k = w12.x * w12.y * w0.z;
    sum += textureLod(map, vec3(t.xy, t0.z), 0.0) * k;
    total += k;
    k = w12.x * w12.y * w3.z;
    sum += textureLod(map, vec3(t.xy, t3.z), 0.0) * k;
    total += k;
    sum /= total;

    ivec3 base = ivec3(c - 0.5);
    ivec3 last = ivec3(size) - 1;
    vec4 low = vec4(1.0e30);
    vec4 high = vec4(-1.0e30);
    for (int i = 0; i < 8; ++i) {
        ivec3 q = base + ivec3(i & 1, (i >> 1) & 1, i >> 2);
        ivec3 inside = clamp(q, ivec3(0), last);
        if (tiled) inside.xz = (q.xz + 4 * ivec2(size.xz)) % ivec2(size.xz);
        vec4 value = texelFetch(map, inside, 0);
        low = min(low, value);
        high = max(high, value);
    }
    return clamp(sum, low, high);
}

// Velocidad en un punto (en celdas) desde la rejilla de caras.
vec3 fireVelocity(vec3 g, vec3 n, bool tiled) {
    return vec3(textureLod(velocity_in, fireWrap(g + vec3(0.5, 0.0, 0.0), n, tiled), 0.0).x,
                textureLod(velocity_in, fireWrap(g + vec3(0.0, 0.5, 0.0), n, tiled), 0.0).y,
                textureLod(velocity_in, fireWrap(g + vec3(0.0, 0.0, 0.5), n, tiled), 0.0).z);
}

// El viento a esa altura: el suelo lo frena (perfil logaritmico).
vec3 fireWind(FireVolumeGpu v, float y) {
    if (!fireFlag(v, kFireFloor)) return v.wind.xyz;
    float rough = 0.3;
    float up = max(y - v.box_size.w, 0.0);
    return v.wind.xyz * clamp(log(1.0 + up / rough) / log(1.0 + v.box_size.y / rough), 0.0, 1.0);
}

// --- Los incendios (componente Fire): lo que arde es un mapa del suelo ---
vec3 fireZoneUv(FireVolumeGpu v, vec2 xz) {
    const float kHalf = 0.5 / 256.0;
    return vec3(clamp((xz - v.zone.xy) / v.zone.z * v.shape.w, vec2(kHalf), vec2(v.shape.w - kHalf)), float(v.extra.z));
}
// g = calor, b = humo, a = humo ancho (0 fuera).
vec4 fireZoneAt(FireVolumeGpu v, vec2 xz) {
    vec2 uv = (xz - v.zone.xy) / v.zone.z;
    vec2 edge = min(uv, 1.0 - uv);
    float inside = smoothstep(0.0, 0.03, min(edge.x, edge.y));
    return inside > 0.0 ? textureLod(zone_map, fireZoneUv(v, xz), 0.0) * inside : vec4(0.0);
}
// La media de un cuadrado de `side` metros.
vec4 fireZoneMean(FireVolumeGpu v, vec2 xz, float side) {
    vec2 q = vec2(0.25, -0.25) * side;
    return 0.25 * (fireZoneAt(v, xz + q.xx) + fireZoneAt(v, xz + q.xy) + fireZoneAt(v, xz + q.yx) + fireZoneAt(v, xz + q.yy));
}
float fireZoneGround(FireVolumeGpu v, vec2 xz) { return v.source.y + textureLod(zone_height, fireZoneUv(v, xz), 0.0).r; }

// --- Obstaculos ---
vec3 fireRotate(vec4 q, vec3 v) { return v + 2.0 * cross(q.xyz, cross(q.xyz, v) + q.w * v); }

// Distancia (m) a un obstaculo; negativa dentro.
float fireShapeDistance(FireShapeGpu s, vec3 p) {
    int type = int(s.a.w + 0.5);
    if (type == 0) return length(p - s.a.xyz) - s.b.w;
    if (type == 1) {
        vec3 q = abs(fireRotate(vec4(-s.rotation.xyz, s.rotation.w), p - s.a.xyz)) - s.b.xyz;
        return length(max(q, vec3(0.0))) + min(max(q.x, max(q.y, q.z)), 0.0);
    }
    if (type == 2) {
        vec3 pa = p - s.a.xyz;
        vec3 ba = s.b.xyz - s.a.xyz;
        float t = clamp(dot(pa, ba) / max(dot(ba, ba), 1.0e-6), 0.0, 1.0);
        return length(pa - ba * t) - s.b.w;
    }
    return dot(p, s.a.xyz) - s.b.x;
}

// Cuanto hay de la fuente en un punto (0..1), sin las irregularidades.
float fireSourceShape(FireVolumeGpu v, vec3 p) {
    vec3 d = p - v.source.xyz;
    d.xz = vec2(d.x * v.shape.x + d.z * v.shape.y, d.z * v.shape.x - d.x * v.shape.y);
    int shape = int(v.source.w + 0.5);
    float edge = max(v.source_size.w, 1.0e-3);
    float outside;
    if (shape == 1) {
        outside = (length(d / v.source_size.xyz) - 1.0) * min(v.source_size.x, min(v.source_size.y, v.source_size.z));
    } else if (shape == 2) {
        vec3 q = abs(d) - v.source_size.xyz;
        outside = max(q.x, max(q.y, q.z));
    } else {
        float across = (length(d.xz / v.source_size.xz) - 1.0) * min(v.source_size.x, v.source_size.z);
        outside = max(across, abs(d.y) - v.source_size.y);
    }
    return 1.0 - smoothstep(-edge, edge * 0.5, outside);
}

// --- Rejillas de la presion: dentro de `solver`, cada nivel con su presion, su
// lado derecho y lo abiertas que estan sus caras (3 x 8 bits, y el hueco de la celda
// en los otros 8). Se guarda como enteros: leidos como numeros, esos bits son un NaN y
// la GPU puede cambiarlos. ---
// Lo que pesa una cara abierta del borde en cada nivel: la presion es 0 en el mismo
// sitio en todos (media celda fina fuera). Con 1 en todos, el nivel grueso corrige de
// mas junto a los bordes y la presion no converge nunca.
float solverEdge(int level) {
    float cells = float(1 << level);
    return 2.0 * cells / (cells + 1.0);
}
float solverRead(int i) { return uintBitsToFloat(solver.data[i]); }
void solverWrite(int i, float value) { solver.data[i] = floatBitsToUint(value); }
ivec3 fireLevelSize(ivec3 n, int level) { return n >> level; }
int fireLevelOffset(ivec3 n, int level) {
    int offset = 0;
    for (int i = 0; i < level; ++i) {
        ivec3 s = n >> i;
        offset += 3 * s.x * s.y * s.z;
    }
    return offset;
}

// Lo que queda del humo (0..1) en un punto (en celdas): arriba y en los lados el volumen
// se acaba, y con viento por donde se lo lleva; antes de llegar, se deshace.
float fireKept(FireVolumeGpu v, vec3 g, vec3 size) {
    float height = g.y / size.y;
    float rim = min(min(g.x, size.x - g.x), min(g.z, size.z - g.z)) * v.box_min.w;
    float kept = (1.0 - smoothstep(v.fade.x, 1.0, height)) * smoothstep(0.0, v.fade.y, rim) * v.fade.z;
    vec2 away = fireFlag(v, kFireZone) ? v.source_size.xy : v.zone.xy;
    float leeward = length(away);
    if (leeward > 0.0) kept *= 1.0 - leeward * smoothstep(0.35, 0.98, dot(g.xz / size.xz * 2.0 - 1.0, away / leeward));
    return kept;
}

// La densidad que dejan los bultos de media (fireCarve sin el ruido).
float fireThinned(float smoke, float strength) {
    float body = 1.0 - exp(-2.2 * smoke);
    float bite = 0.5 * strength;
    float carved = clamp((body - bite) / max(1.0 - bite, 0.05) * (1.0 + 1.8 * strength), 0.0, 1.0);
    return smoke * carved / max(body, 1.0e-4);
}

// --- La llama ---
// Color de un cuerpo caliente (sRGB lineal, con el rojo a 1), de 1000 a 6600 K
// (ajuste de Tanner Helland al lugar de Planck).
vec3 fireBlackbody(float kelvin) {
    float t = clamp(kelvin, 1000.0, 6600.0) * 0.01;
    float g = clamp(0.390081578769 * log(t) - 0.631841443788, 0.0, 1.0);
    float b = t <= 19.0 ? 0.0 : clamp(0.543206789110 * log(t - 10.0) - 1.19625408914, 0.0, 1.0);
    return vec3(1.0, pow(g, 2.2), pow(b, 2.2));
}

// Con el tinte del fuego: uno suave lo matiza; uno vivo (azul, verde) pone el suyo.
vec3 fireTint(FireVolumeGpu v, vec3 color) {
    return mix(color * v.flame.rgb, v.flame.rgb * (dot(color, vec3(0.2126, 0.7152, 0.0722)) * 1.7), v.shape.z);
}

// Luz (rgb) y opacidad (a, 1/m) de la llama con esa vida y esa temperatura. Arde en
// laminas: por fuera, donde el gas encuentra aire (vida baja), se apaga y enrojece; un
// poco mas adentro esta lo mas caliente, y el corazon es gas que aun no ha ardido, que
// apenas brilla. Vista de lado, se ven los pliegues de la lamina.
vec4 fireFlame(FireVolumeGpu v, float life, float temperature) {
    float body = smoothstep(0.05, 0.20, life);
    if (body <= 0.0) return vec4(0.0);
    float raw = smoothstep(0.55, 1.0, life);
    float warm = smoothstep(0.02, 0.42, life) * mix(1.0, 0.72, raw) * mix(0.35, 1.0, smoothstep(0.35, 0.9, temperature));
    float kelvin = mix(v.heat.y, v.heat.z, warm);
    // Planck a 600 nm respecto del nucleo, con dos tercios del contraste del de
    // verdad: entero, los bordes no se verian con la exposicion de un juego.
    float power = 1.6 * exp(-16500.0 * (1.0 / kelvin - 1.0 / v.heat.z));
    // El hollin que brilla se quema en el borde: ahi la llama es casi transparente.
    float opacity = v.heat.x * body * mix(1.0, 0.35, raw) * mix(0.30, 1.0, warm);
    return vec4(fireTint(v, fireBlackbody(kelvin * 1.15)) * (v.flame.w * power), opacity);
}

// Como la ve una camara: con la exposicion que haya, cada canal se satura por su
// cuenta. Por eso la misma llama es naranja de dia y casi blanca, con el borde rojo, de
// noche (los tonos de pantalla del motor guardan el matiz y la dejarian rosa).
vec3 fireFilm(vec3 light) {
    float top = max(fire.options.w, 1.0e-4);
    return top * (1.0 - exp(-light / top));
}

// Luz del humo con tau de humo hasta el sol (las cuentas de las nubes,
// cloud_light.glsl) para un color de humo: un rebote con su fase y los demas, que
// cada vez pierden mas color y salen mas parejos.
float fireHg(float c, float g) {
    float k = 1.0 + g * g - 2.0 * g * c;
    return (1.0 - g * g) / max(k * sqrt(k), 1.0e-4);
}
vec3 fireSunScatter(vec3 albedo, float cosine, float tau, float inside) {
    float one = mix(fireHg(cosine, 0.72), fireHg(cosine, -0.25), 0.25);
    float few = mix(fireHg(cosine, 0.45), fireHg(cosine, -0.2), 0.35);
    float many = mix(fireHg(cosine, 0.2), 1.0, 0.5);
    vec3 light = albedo * (one * exp(-tau) * 0.55);
    vec3 deep = albedo * albedo * (0.60 * few * exp(-0.30 * tau) + 0.34 * many * exp(-0.09 * tau));
    deep += albedo * albedo * albedo * (0.30 * exp(-0.03 * tau) / (1.0 + 0.10 * tau));
    return light + deep * mix(0.62, 1.0, 1.0 - exp(-tau - inside));
}

#endif
