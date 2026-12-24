// El campo de hierba visto como un todo: las manchas, las matas y como entra
// la luz en el. Lo usan las briznas, las plantas y el suelo del terreno
// (terrain.frag), que donde ya no se dibujan briznas sigue siendo el mismo
// prado: con las mismas funciones no se nota donde acaba uno y empieza otro.
// El que incluye trae grassHash() y grassHash2().

// Cuatro numeros (0..1) de una celda entera del mundo (pcg4d, Jarzynski y Olano 2020).
vec4 grassRandom(ivec2 cell, uint salt) {
    uvec4 v = uvec4(uvec2(cell), salt, 0x9E3779B9u) * 1664525u + 1013904223u;
    v.x += v.y * v.w;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    v.w += v.y * v.z;
    v ^= v >> 16u;
    v.x += v.y * v.w;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    v.w += v.y * v.z;
    return vec4(v >> 8u) / 16777216.0;
}

// Ruido de valor suave (manchas del campo).
float grassNoise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    float a = grassHash(i);
    float b = grassHash(i + vec2(1.0, 0.0));
    float c = grassHash(i + vec2(0.0, 1.0));
    float d = grassHash(i + vec2(1.0, 1.0));
    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}

// Manchas: 0 = pobre (mas baja, clara y amarilla), 1 = frondosa. Dos escalas.
float grassLush(vec2 xz) {
    return smoothstep(0.2, 0.8, grassNoise(xz / 7.0) * 0.6 + grassNoise(xz / 23.0 + 13.7) * 0.4);
}

// Rodales bajos: donde la hierba es corta y crecen el trebol, el llanten y
// las flores pequenas (con la hierba alta no les llega la luz). 0..1. Bajan
// poco a poco y con el borde roto: con el borde liso parecian recortados.
float grassLow(vec2 xz) {
    return smoothstep(0.52, 0.8, grassNoise(xz / 8.5 + 47.3) * 0.84 + grassNoise(xz / 1.2 + 8.1) * 0.16);
}
const float kGrassLowTurf = 0.5;  // lo que baja el cesped en ellos

// Matas: centros al azar (uno cada ~0.45 m), unas mas grandes que otras y
// alargadas cada una hacia su lado, y cada punto en la que mas pesa ahi.
// xy = centro, z = distancia (0 en el centro, ~0.6 en el borde), `cell` = la
// celda de esa mata.
const float kGrassClump = 0.45;
vec3 grassClump(vec2 xz, out vec2 cell) {
    vec2 base = floor(xz / kGrassClump);
    vec3 best = vec3(xz, 1e9);
    cell = base;
    for (int oy = -1; oy <= 1; ++oy) {
        for (int ox = -1; ox <= 1; ++ox) {
            vec2 c = base + vec2(ox, oy);
            vec2 h = grassHash2(c * 1.73 + 11.0);
            vec2 center = (c + 0.08 + 0.84 * h) * kGrassClump;
            float reach = mix(0.62, 1.4, fract(h.x * 7.31 + h.y * 3.17));
            vec2 d = xz - center;
            float along = dot(d, h - 0.5);
            float d2 = (dot(d, d) + 3.0 * along * along) / (reach * reach);
            if (d2 < best.z) {
                best = vec3(center, d2);
                cell = c;
            }
        }
    }
    best.z = sqrt(best.z) / kGrassClump;
    return best;
}

// El cesped de un sitio: fino, que ondula suave (sin escalones de una mata a
// otra), y entre el, macollas: matas altas en cupula, verdes o secas.
struct GrassTuft {
    vec2 center;   // de su mata (m)
    float edge;    // 0 en el centro, ~0.6 en el borde
    vec4 random;   // de su mata
    float mound;   // cuanto es macolla (0 = cesped fino)
    bool straw;    // seca
    float turf;    // altura del cesped fino ahi, en alturas de la hierba
    float top;     // altura de lo mas alto ahi (idem)
};
GrassTuft grassTuft(vec2 xz, float lush, float low, float variation) {
    GrassTuft t;
    vec2 cell;
    vec3 clump = grassClump(xz, cell);
    t.center = clump.xy;
    t.edge = clump.z;
    t.random = grassRandom(ivec2(cell), 7u);
    float rich = mix(0.8, 1.12, lush);
    t.turf = mix(0.5, 1.0, grassNoise(xz / 0.7 + 3.1) * 0.55 + grassNoise(xz / 2.6 + 19.7) * 0.45) * rich *
             (1.0 - kGrassLowTurf * low);
    t.top = t.turf;
    t.mound = 0.0;
    t.straw = false;
    // Las macollas van en grupos sueltos, con claros entre ellos, y cada una
    // de su tamano: muchas como un punado y pocas grandes.
    if (t.random.x < 0.66 && variation > 0.0) {
        float crowd = grassNoise(t.center / 6.3 + 91.7) * 0.6 + grassNoise(t.center / 1.7 + 33.1) * 0.4;
        if (t.random.x < mix(0.02, 0.66, smoothstep(0.44, 0.7, crowd)) * (1.0 - 0.75 * low)) {
            float size = pow(t.random.y, 1.5);
            float edge = t.edge / mix(0.5, 1.15, size);
            float dome = mix(0.9, 1.75, size) * rich * sqrt(clamp(1.0 - edge * edge * 2.6, 0.0, 1.0));
            t.mound = smoothstep(-0.05, 0.2, dome - t.turf) * min(variation * 2.0, 1.0);
            t.top = max(dome, t.turf);
            t.straw = t.random.z < mix(0.3, 0.12, lush);
        }
    }
    t.turf = max(1.0 + (t.turf - 1.0) * variation, 0.15);
    t.top = max(1.0 + (t.top - 1.0) * variation, 0.15);
    return t;
}

// Cuanto sol le dejan a ese sitio las matas (0..1.5): las que hay hacia el sol
// le dan sombra, una macolla se la da a su propio lado de atras, y el lado que
// mira al sol recibe mas (1 = un cesped llano).
float grassLit(vec2 xz, GrassTuft here, vec3 to_sun, float height, float lush, float low, float variation) {
    float flat_length = max(length(to_sun.xz), 1e-3);
    vec2 dir = to_sun.xz / flat_length;
    float climb = to_sun.y / (flat_length * height);
    float lit = 1.0;
    for (int i = 0; i < 2; ++i) {
        float away = i == 0 ? 0.3 : 0.75;
        GrassTuft other = grassTuft(xz + dir * away, lush, low, variation);
        if (i == 0) lit += clamp((here.top - other.top) * 0.6, -0.4, 0.5);
        lit *= 1.0 - 0.6 * smoothstep(-0.07, 0.3, other.top * 0.9 - here.top * 0.85 - away * climb);
    }
    float side = dot(xz - here.center, dir) * 5.0;
    return min(lit * mix(1.0, mix(0.42, 1.0, smoothstep(-0.9, 0.4, side)), here.mound), 1.5);
}
// Su media (de lejos, donde ya no se ven las matas).
float grassLitMean(float sun_y) {
    float s = 1.0 - clamp(sun_y, 0.0, 1.0);
    return 0.97 - 0.12 * s * s;
}

// La altura del cesped que cuenta para su sombra: la de cada sitio, pero menos
// distinta de la de los demas (los rodales bajos salian lavados y los altos,
// negros). En alturas de la hierba.
float grassShadeHeight(float top) {
    return 0.85 * pow(max(top, 0.0), 0.36);
}

// Que parte de la hoja del cesped queda por encima de una altura (x = 0 en el
// suelo, 1 donde acaba lo mas alto): hay muchas briznas cortas y pocas largas,
// y se afilan, asi que arriba casi nada tapa.
float grassAbove(float x) {
    x = max(x, 0.0);
    float e = max(1.0 - x, 0.0);
    return e * e * (1.0 - 0.35 * min(x, 1.0));
}

// Que parte de la hierba no pintan ya las briznas a `d` metros (0..1): son
// todas hasta `full` y despues van siendo menos (grass_cull.comp). Empieza muy
// poco a poco: si el suelo pasa de golpe de hojarasca a prado, se ve un anillo.
float grassMissing(float d, float full, float fade_start, float end) {
    float x = max(d / full - 0.8, 0.0);
    float left = 1.0 / (1.0 + 0.32 * x * x / (1.0 + 0.32 * x));
    return 1.0 - left * (1.0 - smoothstep(fade_start, end, d));
}

// El tono de la hierba verde en un sitio. `hue` -1..1: el de la mata (mas
// amarilla o mas azulada); `lush`: la mancha; `amount`: cuanta variacion.
vec3 grassTone(vec3 green, float hue, float lush, float amount) {
    float h = hue * amount;
    green *= h > 0.0 ? mix(vec3(1.0), vec3(1.12, 1.04, 0.7), min(h, 1.0) * 0.7)
                     : mix(vec3(1.0), vec3(0.86, 0.98, 1.12), min(-h, 1.0) * 0.7);
    return green * mix(vec3(1.0), mix(vec3(1.13, 1.09, 0.82), vec3(0.87, 0.91, 0.86), lush), min(amount, 1.0));
}

// Color medio de un prado cerrado (lo que se ve de el de lejos): casi todo
// punta, con su paja. Lo usan el suelo y lo bajo de las briznas lejanas.
vec3 grassMeadowColor(vec3 base, vec3 tip, vec3 dry_color, float dry, float hue, float lush, float amount) {
    vec3 green = grassTone(mix(base, tip, 0.72), hue, lush, amount);
    vec3 dead = grassTone(mix(base * 1.25, dry_color, 0.72), hue * 0.7, lush, amount * 0.7);
    vec3 straw = dry_color * vec3(1.0, 0.96, 0.9);
    return mix(mix(green, dead, dry), straw, (0.05 + 0.05 * (1.0 - lush)) * min(amount, 1.0));
}

// El sol que recibe la hierba mas alta: hasta las puntas se tapan unas a
// otras. Con el sol detras (`same_side`: coseno entre la mirada y el sol) todas
// las hojas darian la cara a la vez y el prado se quemaria: algo menos; justo a
// la espalda, algo mas (no se ve ninguna sombra).
float grassTips(float same_side) {
    return 0.86 * (1.0 + 0.09 * smoothstep(-0.8, -0.5, same_side) - 0.18 * smoothstep(-0.45, -0.1, same_side)) *
           (1.0 - 0.4 * smoothstep(-0.1, 0.45, same_side) * (1.0 - 0.52 * smoothstep(0.5, 0.85, same_side)));
}

// El sol que recibe un punto se guarda en 32 niveles con un tramado fijo en la
// pantalla (gbuffer_surface.glsl): en un prado lejano se veia como una rejilla
// de puntos. Se deja ya en uno de los niveles, y lo que falta o sobra se le da
// al color (sRGB). Sin tramado y sin escalones.
float grassStoredSun(float sun, inout vec3 color) {
    float stored = 1.0 - floor((1.0 - clamp(sun, 0.0, 1.0)) * 31.0 + 0.5) / 31.0;
    color = clamp(color * pow(clamp(sun / max(stored, 0.03), 0.7, 1.4), 1.0 / 2.2), 0.0, 1.0);
    return stored - 1e-6;
}

// La luz media de lo que se ve de un cesped cerrado (x = sol, y = cielo). Se
// ve hasta cierta hondura y a cada hondura llega cierto sol; con mu los
// cosenos del sol y de la mirada con la vertical. Medida contra las briznas de
// cerca (sus huecos y sus cantos); desde arriba se ven de plano las echadas.
vec2 grassMeanLight(float mu_s, float mu_v, float same_side) {
    float sun = mu_s / (mu_s + 0.2 * mu_v) * (0.43 + 2.75 * mu_v * (1.0 - 0.75 * mu_v)) * grassTips(same_side) *
                (1.0 - 0.45 * smoothstep(0.2, 0.8, -same_side));
    return vec2(sun, 0.62 + 0.1 * smoothstep(0.1, 0.4, mu_v) - 0.2 * mu_v);
}

// El cesped que ya no pintan las briznas, visto desde arriba, brizna a brizna
// y sin geometria: la mirada baja hacia el suelo cruzando celdas (en cada una,
// una brizna de cara a la camara) y se queda en la primera que toca. `foot`:
// donde llega al suelo; `toward`: hacia la camara, en horizontal; `climb`: lo
// que sube la mirada por metro; `top`: la altura del cesped ahi (m); `chance`:
// que parte de las celdas tiene brizna. Devuelve x = a que altura la toca
// (0..1 de `top`; < 0 = pasa hasta el suelo), y = un numero de esa brizna,
// z = de lado a lado (-1..1).
// (z = 2: se acabaron las `cells` celdas antes de llegar abajo.)
vec3 grassRelief(vec2 foot, vec2 toward, float climb, float top, float cell, float chance, int cells) {
    // Las filas, torcidas: rectas se veia la rejilla. (Con pocas celdas, un solo ruido.)
    float twist = grassNoise(foot / (cell * 11.0) + 3.7);
    foot += (vec2(twist, cells > 6 ? grassNoise(foot / (cell * 11.0) + 57.1) : 1.0 - twist) - 0.5) * cell * 1.3;
    // De muy de lado, empieza ya metida entre las puntas: no hay celdas para todo.
    float from = min(top, 0.45 * top + float(cells) * 0.75 * cell * climb) / climb;
    vec2 p = (foot + toward * from) / cell;
    vec2 at = floor(p);
    vec2 along = vec2(toward.x > 0.0 ? -1.0 : 1.0, toward.y > 0.0 ? -1.0 : 1.0);
    vec2 delta = 1.0 / max(abs(toward), vec2(1e-4));
    vec2 next = (at + max(along, vec2(0.0)) - p) * along * delta;
    float wide = 0.27 + 0.2 * smoothstep(1.0, 4.0, climb);  // desde lo alto se ven echadas
    float height = 0.0;
    for (int i = 0; i < cells; ++i) {
        vec4 r = grassRandom(ivec2(at), 11u);
        vec2 root = (at + 0.15 + 0.7 * r.xy) * cell - foot;
        height = dot(root, toward) * climb / top;
        float t = height / (0.45 + 0.6 * r.z);
        if (r.w < chance && height >= 0.0 && t < 1.0) {
            float side = dot(root, vec2(-toward.y, toward.x)) + (fract(r.z * 17.3) - 0.5) * 0.55 * cell * t * t;
            float half_width = wide * cell * pow(1.0 - t, 0.7);
            if (abs(side) < half_width) return vec3(height, fract(r.x * 13.3 + r.y * 5.1), side / half_width);
        }
        if (next.x < next.y) {
            next.x += delta.x;
            at.x += along.x;
        } else {
            next.y += delta.y;
            at.y += along.y;
        }
    }
    return height > 0.0 ? vec3(0.6 * height, 0.4, 2.0) : vec3(-1.0, 0.4, 0.0);
}
// La altura media donde se queda (para que de cerca y de lejos haya la misma luz).
float grassReliefMean(float climb) {
    return 0.28 + 0.42 * exp(-2.0 * climb);
}

// Lo que le llega del cielo y del sol a un punto con `depth` metros de hierba
// por encima (sigma = extincion, 1/m).
float grassSky(float sigma, float depth) {
    return mix(0.2, 1.0, exp(-2.6 * sigma * depth));
}
float grassSunlight(float sigma, float depth, float sun_y) {
    return exp(-3.2 * sigma * depth / max(sun_y, 0.15));
}
