// Capas del terreno sin repeticion (terrain.frag, variante kTerrainNoRepeat).
//
// La foto de cada capa no se pega como una baldosa: el suelo se reparte en
// hexagonos y cada uno ensena un trozo distinto de la foto, girado y corrido al
// azar (Mikkelsen, "Practical Real-Time Hex-Tiling", 2022). Donde se juntan
// manda lo que mas sobresale (las piedras quedan enteras) y la mezcla conserva
// el contraste (Heitz y Neyret, 2018): ni se emborrona ni se ve la junta.
//
// El tamano de la foto depende de lo que ocupa un pixel en el suelo: a lo lejos,
// la misma a 4, 16 y 64 veces su tamano (un monte tiene piedra que mirar, no una
// mancha lisa ni una cuadricula) y pegado al suelo, si a la foto le faltan
// pixeles, un grano cuatro veces mas fino. Casi siempre se lee una sola escala.
//
// Una capa puede tener dos versiones (dos fotos del mismo suelo), que se
// alternan por zonas, y relieve de cerca: el punto que se ve se busca en la
// altura de la foto (paralaje) y sus piedras se dan sombra.
//
// Encima, manchas de tono y claridad de 7 a 300 m, y las capas se mezclan por su
// altura con el borde roto por un ruido. Las paredes se pintan de lado (no se
// estiran) y las de roca, en bancos casi horizontales.
//
// Modo compatible y calidad baja (ground.w = 0): un hexagono por capa.

const float kHexCells = 2.2;  // hexagonos por baldosa: cada uno ensena ~0,9 de la foto

// Tres numeros al azar (0..1) de una casilla.
vec3 terrainHash(ivec2 cell, uint salt) {
    uint h = uint(cell.x) * 0x8da6b343u ^ uint(cell.y) * 0xd8163841u ^ salt * 0xcb1ab31fu;
    h = (h ^ (h >> 15u)) * 0x2c1b3c6du;
    h = (h ^ (h >> 12u)) * 0x297a2d39u;
    h ^= h >> 15u;
    return vec3(h & 2047u, (h >> 11u) & 2047u, h >> 22u) * vec3(1.0 / 2048.0, 1.0 / 2048.0, 1.0 / 1024.0);
}

// Ruido suave de -1 a 1 (una celda por unidad). El mismo que terrainNoise en
// TerrainPass.cpp: el color del terreno para los rayos lleva las mismas manchas.
float terrainNoise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = p - i;
    vec2 u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    return mix(mix(hash12(i), hash12(i + vec2(1.0, 0.0)), u.x), mix(hash12(i + vec2(0.0, 1.0)), hash12(i + vec2(1.0, 1.0)), u.x), u.y) *
               2.0 - 1.0;
}

vec2 hexSkew(vec2 p) { return vec2(p.x - 0.57735027 * p.y, 1.15470054 * p.y); }
vec2 hexUnskew(vec2 p) { return vec2(p.x + 0.5 * p.y, 0.8660254 * p.y); }

// Lo que se va sumando de una capa. Cada lectura pesa lo suyo y lo que se aparta
// de la media de su foto se devuelve entero (se divide por la raiz de la suma de
// los pesos al cuadrado): la mezcla no pierde contraste.
struct GroundSum {
    vec4 mean;     // suma de peso * media de su foto (a = altura)
    vec4 detail;   // suma de peso * (lo leido - esa media)
    vec3 slope;    // suma de peso * pendiente, en los ejes del terreno
    vec2 surface;  // suma de peso * (rugosidad, oclusion)
    float weight;
    float power;
};

// La pendiente de una foto (dh/du, dh/dv) puesta en su cara: 0 = arriba, 1 y 2 = de lado.
vec3 groundFaceSlope(int face, vec2 g) {
    return face == 0 ? vec3(g.x, 0.0, g.y) : (face == 1 ? vec3(0.0, -g.y, g.x) : vec3(g.x, -g.y, 0.0));
}
vec2 groundFaceUv(int face, vec3 p) {  // (de lado queda de pie: la V baja con la altura)
    return face == 0 ? p.xz : (face == 1 ? vec2(p.z, -p.y) : vec2(p.x, -p.y));
}

// Escala de la foto, en potencias de 4, para un pixel que mide `footprint`
// baldosas: 0 = a su tamano, hasta que ocupa unos 75 pixeles (con menos, la media
// se come el dibujo); desde ahi, la misma 4 veces mas grande.
float groundLevel(float footprint) { return clamp(0.5 * log2(max(footprint, 1e-6) * 60.0) + 1.0, 0.0, 3.0); }

// Manchas grandes: el suelo de verdad no tiene el mismo color de un lado a otro.
// x = claridad, y = calido, z = seco (-1..1). La misma cuenta que terrainMacro
// en TerrainPass.cpp.
vec3 terrainMacro(vec2 p) {
    const mat2 turn = mat2(0.8, 0.6, -0.6, 0.8);
    vec2 q = turn * p;
    float a = terrainNoise(p / 7.0 + 11.7);
    float b = terrainNoise(q / 19.0 + 3.1);
    float c = terrainNoise(p / 47.0 + 71.3);
    float d = terrainNoise(q / 121.0 + 19.9);
    float e = terrainNoise(p / 300.0 + 5.5);
    return vec3(a * 0.2 + b * 0.3 + c * 0.35 + d * 0.35 + e * 0.2, b * 0.35 - c * 0.45 + d * 0.3 + e * 0.5, c * 0.4 - b * 0.3 - d * 0.5 + e * 0.5);
}

vec3 terrainMacroColor(vec3 color, vec3 macro, float strength) {
    float luma = dot(color, vec3(0.3, 0.59, 0.11));
    color = mix(vec3(luma), color, 1.0 - macro.z * 0.25 * strength);
    return color * (1.0 + macro.x * 0.2 * strength) * (vec3(1.0) + vec3(0.07, 0.0, -0.09) * macro.y * strength);
}

// Bancos de roca casi horizontales, de medio metro a quince: x = claridad
// (-1..1), y = lo que sale hacia fuera por metro. `pixel_y`: lo que mide un
// pixel de alto (los bancos que no caben se apagan).
vec2 terrainStrata(vec3 p, float pixel_y) {
    float y = p.y + terrainNoise(p.xz / 41.0 + 7.7) * 4.0 + terrainNoise(p.xz / 9.0 + 2.3) * 0.7;
    const float heights[3] = float[](0.55, 2.7, 11.0);
    vec2 sum = vec2(0.0);
    for (int i = 0; i < 3; ++i) {
        float visible = 1.0 - smoothstep(0.12, 0.45, pixel_y / heights[i]);
        if (visible <= 0.0) continue;
        float at = y / heights[i] + float(i) * 0.37;
        float bank = floor(at);
        float f = at - bank;
        float here = hash12(vec2(bank, 3.0 + float(i)));
        float above = hash12(vec2(bank + 1.0, 3.0 + float(i)));
        float edge = smoothstep(0.8, 1.0, f);
        float tone = mix(here, above, edge) * 2.0 - 1.0;
        float ledge = (above - here) * edge * (1.0 - edge) * 4.0;
        sum += vec2(tone, ledge) * visible * (i == 0 ? 0.35 : 0.5);
    }
    return sum;
}

// Cuanto toca la segunda version de una capa (0..1): corros de 25, 8 y 2,5 m, y
// los que no caben en un pixel no cuentan.
float groundSecond(vec2 world, float amount, float pixel, float salt) {
    float zone = terrainNoise(world / 25.0 + salt * 7.31) * 0.6;
    zone += terrainNoise(world.yx / 8.0 + salt * 3.17) * 0.4 * (1.0 - smoothstep(1.5, 4.0, pixel));
    zone += terrainNoise(world / 2.5 + salt * 5.71) * 0.3 * (1.0 - smoothstep(0.5, 1.2, pixel));
    return smoothstep(-0.1, 0.1, zone + (amount - 0.5) * 1.5);
}

#ifndef CRAMION_COMPAT
// Que parte del relieve de la capa se levanta: con todo, los costados de las
// piedras, que la foto no trae, salian peinados hacia abajo.
const float kReliefDepth = 0.6;

// Relieve de cerca: el sitio donde la mirada da con las piedras de la foto. `at`
// es el punto en el plano medio y `toward`, lo que se corre el dibujo hacia la
// camara por unidad de altura. Se baja desde lo mas alto hasta tocar el suelo,
// sin dar mas pasos que texeles recorre, y se afina entre los dos ultimos. (Con
// dos tanteos y nada mas, a ras de suelo las piedras salian estiradas.)
// xy = el punto, z = su altura (-0,5..0,5).
vec3 groundReliefHit(vec2 at, vec2 toward, float slice, float lod) {
    float texels = length(toward) * terrain.ground_look.z * exp2(-lod);
    int steps = int(clamp(ceil(texels * 0.7), 3.0, 22.0));
    float part = 1.0 / float(steps);
    float level = 0.5;
    float above = 0.0;  // lo que le faltaba para tocar en el paso de antes
    for (int i = 0; i <= steps; ++i) {
        float gap = level + 0.5 - textureLod(layer_albedo, vec3(at + toward * level, slice), lod).a;
        if (gap <= 0.0) {
            float back = part * gap / min(gap - above, -1e-4);
            float finer = level + back + 0.5 - textureLod(layer_albedo, vec3(at + toward * (level + back), slice), lod).a;
            // Una vuelta mas de la secante, en el lado donde quede el cruce.
            level += finer > 0.0 ? back * gap / min(gap - finer, -1e-4) : back + (part - back) * finer / min(finer - above, -1e-4);
            break;
        }
        above = gap;
        level -= part;
    }
    level = clamp(level, -0.5, 0.5);
    return vec3(at + toward * level, level);
}

// Lo que tapan del sol las piedras de alrededor (0..1) en ese sitio. `to_sun`:
// como `toward`, hacia el sol.
float groundReliefShade(vec3 hit, vec2 to_sun, float slice, float lod) {
    float over = 0.0;
    float left = 0.5 - hit.z;
    for (int i = 1; i <= 6; ++i) {
        float up = left * float(i) * float(i) / 36.0;
        over = max(over, textureLod(layer_albedo, vec3(hit.xy + to_sun * up, slice), lod).a - 0.5 - hit.z - up);
    }
    return smoothstep(0.02, 0.16, over);
}
#endif

// Todas las capas presentes: color, normal en el espacio del terreno (t, b, n,
// como el camino de siempre), rugosidad, metal, oclusion y la parte del sol que
// quitan las piedras de cerca.
//   p: punto desde la esquina del terreno; p_dx, p_dy: sus derivadas; to_eye: de
//   el a la camara.
// Cuesta lo que se ve: solo las tres capas que mas pesan y, de cada una, su
// combinacion principal (version, cara y escala, con los dos hexagonos que
// mandan) y las otras de una en una, si se notan. Siempre de mayor a menor: los
// pixeles vecinos dan las mismas vueltas.
void terrainLayersNoRepeat(vec3 p, vec3 p_dx, vec3 p_dy, vec3 to_eye, vec3 n, vec3 t, vec3 b, float weights[8], out vec3 albedo,
                           out vec3 tangent_normal, out float roughness, out float metallic, out float occlusion, out float sun_left) {
    float transition = terrain.surface_flags.y > 0.0 ? terrain.surface_flags.y : 0.55;
#ifdef CRAMION_COMPAT
    const bool cheap = true;
#else
    bool cheap = terrain.ground.w < 0.5;
#endif
    // Las tres que mas pesan (la cuarta marca lo que ya no se nota).
    vec4 top = vec4(0.0);
    ivec3 pick = ivec3(0);
    for (int i = 0; i < 8; ++i) {
        float w = weights[i];
        if (w > top.x) {
            top = vec4(w, top.xyz);
            pick = ivec3(i, pick.xy);
        } else if (w > top.y) {
            top.yzw = vec3(w, top.yz);
            pick.yz = ivec2(i, pick.y);
        } else if (w > top.z) {
            top.zw = vec2(w, top.z);
            pick.z = i;
        } else {
            top.w = max(top.w, w);
        }
    }
    vec3 share = top.xyz * smoothstep(vec3(0.0), vec3(1.0), clamp((top.xyz / max(top.x, 1e-4) - 0.07) * 9.0, 0.0, 1.0));
    share.z *= clamp((top.z - top.w) * 20.0, 0.0, 1.0);
    float pixel = sqrt(max(length(p_dx) * length(p_dy), 1e-12));
    // Una capa que pesa poco y es de un color muy distinto saldria, de lejos, como
    // confeti (hierba amarilla salpicada en un prado verde): casi toda se funde y
    // el resto asoma por su altura. La nieve no: a corros es como se derrite.
    if (share.y > 0.0) {
        mat3 mean = mat3(terrain.slice_mean[pick.x].rgb * terrain.layer_tint[pick.x].rgb,
                         terrain.slice_mean[pick.y].rgb * terrain.layer_tint[pick.y].rgb,
                         terrain.slice_mean[pick.z].rgb * terrain.layer_tint[pick.z].rgb);
        vec3 around_y = (mean[0] * share.x + mean[2] * share.z) / (share.x + share.z);
        vec3 around_z = (mean[0] * share.x + mean[1] * share.y) / (share.x + share.y);
        vec4 light = vec4(mean[1].r + mean[1].g + mean[1].b, around_y.r + around_y.g + around_y.b, mean[2].r + mean[2].g + mean[2].b,
                          around_z.r + around_z.g + around_z.b) / 3.0;
        vec2 apart = 2.0 * vec2(distance(mean[1], around_y), distance(mean[2], around_z)) / max(light.xz + light.yw, vec2(0.02));
        vec2 melt = smoothstep(0.95, 1.25, apart) * (1.0 - smoothstep(0.5, 1.0, share.yz / share.x)) *
                    (1.0 - smoothstep(0.7, 0.85, max(light.xz, light.yw)));
        // De cerca se queda su dibujo si la capa dice cuanto miden sus piedras (las
        // de foto); en las generadas eran manchas sueltas.
        vec2 plain = vec2(lessThanEqual(vec2(terrain.layer_ground[pick.y].z, terrain.layer_ground[pick.z].z), vec2(0.0)));
        share.yz *= 1.0 - 0.92 * max(plain, vec2(smoothstep(0.0012, 0.005, pixel))) * melt;
    }
    // Lo que no se lee (una capa que pesa poco) cuenta con su color medio: sin el,
    // un prado con un diez por ciento de hierba seca saldria mas verde.
    vec4 rest = vec4(0.0);
    for (int i = 0; i < 8; ++i) {
        float w = weights[i];
        if (i == pick.x) w -= share.x;
        else if (i == pick.y) w -= share.y;
        else if (i == pick.z) w -= share.z;
        if (w > 0.0005) rest += vec4(terrain.slice_mean[i].rgb * terrain.layer_tint[i].rgb, 1.0) * w;
    }
    rest.rgb /= max(rest.a, 1e-5);
    rest.a /= share.x + share.y + share.z + rest.a;  // (su parte del total)
    share /= max(share.x + share.y + share.z, 1e-4);

    vec2 offset = terrain.ground.xy;
    vec2 world = p.xz + offset;
    vec3 macro = terrainMacro(world);
    // El borde entre capas: la altura decide cual queda encima y un ruido lo rompe.
    // `gamma` quita lo que eso favorece a la que manda: de media, cada capa ocupa
    // lo que dicen sus pesos (y el color del conjunto es el de siempre).
    vec2 edge = vec2(0.0);
    if (share.y > 0.0) {
        edge = vec2(terrainNoise(world / 2.3 + 31.0), terrainNoise(world.yx / 0.7 + 9.0)) * vec2(0.16, 0.12);
        edge *= 1.0 - smoothstep(vec2(0.6, 0.2), vec2(1.6, 0.5), vec2(pixel));
    }
    float sharp = min(4.4 / transition, 24.0);
    float gamma = sqrt(1.0 + 0.037 * sharp * sharp);  // (0,037: medido con las fotos y las alturas de siempre)
    vec3 m = abs(n);
    float to_x = smoothstep(-0.08, 0.08, m.x - m.z);
    sun_left = 1.0;
    // Relieve de cerca: lo que se corre el suelo por metro de altura, hacia la
    // camara (xy) y hacia el sol (zw). Se apaga entre 10 y 16 m.
#ifndef CRAMION_COMPAT
    vec4 lean = vec4(0.0);
    float eye = length(to_eye);
    float close = terrain.ground_look.x * (1.0 - smoothstep(10.0, 16.0, eye));
    if (close > 0.0) {
        vec3 sun = terrain.meadow[3].xyz;
        lean = vec4(to_eye.xz / max(to_eye.y, 0.3 * eye), sun.y > 0.05 ? sun.xz / max(sun.y, 0.25) : vec2(0.0)) * close;
    }
#endif
    albedo = vec3(0.0);
    roughness = 0.0;
    metallic = 0.0;
    occlusion = 0.0;
    vec3 slope = vec3(0.0);
    float sum = 0.0;
    for (int j = 0; j < 3; ++j) {
        float w = j == 0 ? share.x : (j == 1 ? share.y : share.z);
        if (w <= 0.0) break;
        int i = j == 0 ? pick.x : (j == 1 ? pick.y : pick.z);
        vec4 lp = terrain.layer_params[i];  // y = rugosidad, z = metal, w = fuerza de la normal
        vec4 lt = terrain.layer_tint[i];    // a = tiene foto
        vec4 lg = terrain.layer_ground[i];  // x = fuerza, y = estratos, z = relieve (m), w = triplanar
        vec4 ls = terrain.layer_second[i];  // x = lamina de la segunda version (0 = no hay), y = escala de la altura, z = su parte, w = desplazamiento
        vec4 color = vec4(1.0, 1.0, 1.0, 0.5);
        vec3 layer_slope = vec3(0.0);
        vec2 surface = vec2(1.0);
        float shade = 0.0;
        if (lt.a > 0.5) {
            // La cara: de arriba, hasta que estira de verdad; despues, de lado.
            float walls = lg.w > 0.5 ? smoothstep(0.84, 0.66, n.y) : smoothstep(0.7, 0.54, n.y);
            int side = to_x > 0.5 ? 1 : 2;
            bool steep = walls > 0.5;
            float corner = walls * min(to_x, 1.0 - to_x);
            int face_main = steep ? side : 0;
            int face_other = steep && corner > 1.0 - walls ? 3 - side : (steep ? 0 : side);
            float other_face = steep ? max(1.0 - walls, corner) : walls;
            // La version: la que manda aqui y la otra.
            float second = ls.x > 0.5 ? groundSecond(world, ls.z, pixel, float(i)) : 0.0;
            int slice_main = second > 0.5 ? int(ls.x + 0.5) : i;
            int slice_other = second > 0.5 ? i : int(ls.x + 0.5);
            float other_version = min(second, 1.0 - second);
            // Y la escala.
            float strength = lg.x;
            float footprint = pixel * terrain.slice_shape[slice_main].w;
            // (Las paredes, antes: la roca se parece a si misma a cualquier tamano y
            // en una pared lisa es donde mas se ve lo que se repite. Un adoquinado,
            // nunca: la baldosa en su sitio.)
            float level = strength > 0.0 ? groundLevel(footprint * (steep ? 2.2 : 1.0)) : 0.0;
            float low = min(floor(level), 2.0);
            float next = smoothstep(0.7, 1.0, level - low);
            float scale_main = next > 0.5 ? low + 1.0 : low;
            float other_scale = min(next, 1.0 - next);
            // Lo que pesa cada combinacion (suman 1) y, aparte, un grano mas fino
            // si a la foto le faltan pixeles.
            float main_share = (1.0 - other_face) * (1.0 - other_version);
            vec4 others = vec4(main_share * other_scale, other_face * (1.0 - other_version), other_version, 0.0);
            main_share *= 1.0 - other_scale;
#ifndef CRAMION_COMPAT
            others.w = strength > 0.0 ? smoothstep(0.7, 0.2, footprint * terrain.ground_look.z) * 0.6 : 0.0;
#endif
            GroundSum s = GroundSum(vec4(0.0), vec4(0.0), vec3(0.0), vec2(0.0), 0.0, 0.0);
            for (int c = 0; c < 5; ++c) {
                float part = c == 0 ? main_share : (c == 1 ? others.x : (c == 2 ? others.y : (c == 3 ? others.z : others.w)));
                if (c > 0 && (cheap || part * w < 0.04)) continue;
                bool grain = c == 4;
                int slice = c == 3 ? slice_other : slice_main;
                int face = c == 2 ? face_other : face_main;
                vec4 mean = terrain.slice_mean[slice];
                vec4 shape = terrain.slice_shape[slice];  // y = giro, z = 1 normal + 2 superficie, w = 1 / metros
                float scale = c == 1 ? (next > 0.5 ? low : low + 1.0) : (c == 3 ? floor(groundLevel(pixel * shape.w * (steep ? 2.2 : 1.0)) + 0.15) : scale_main);
                float k = shape.w * (grain ? 4.0 : exp2(-2.0 * scale));
                float spin = (face == 0 ? shape.y : min(shape.y, 0.14)) * strength;  // (de lado casi no gira)
                vec2 uv = groundFaceUv(face, p) * k;
                vec2 uv_dx = groundFaceUv(face, p_dx) * k;
                vec2 uv_dy = groundFaceUv(face, p_dy) * k;
                uint salt = uint(slice) * 977u + uint(face) * 31u + uint(scale) * 97u + (grain ? 401u : 0u);
                // El triangulo de la rejilla donde cae el punto (contada desde el
                // origen del dibujo: las teselas de un terreno grande siguen la misma).
                vec2 away = hexSkew((face == 0 ? offset : (face == 1 ? vec2(offset.y, 0.0) : vec2(offset.x, 0.0))) * (k * kHexCells));
                vec2 whole = floor(away);
                away -= whole;
                vec2 cell = hexSkew(uv * kHexCells) + away;
                vec2 base = floor(cell);
                vec2 f = cell - base;
                float up = step(1.0, f.x + f.y);
                float sign_up = 2.0 * up - 1.0;
                // Sus tres esquinas, de la que mas pesa a la que menos.
                vec3 hw = max(vec3((f.x + f.y - 1.0) * sign_up, up - f.y * sign_up, up - f.x * sign_up), 0.0);
                if (cheap) hw = max(hw + 0.1 * terrainNoise(uv * 11.0) * vec3(1.0, -1.0, 0.3), 0.0);  // (sin mezcla: el borde, roto)
                vec2 c0 = vec2(up);
                vec2 c1 = vec2(up, 1.0 - up);
                vec2 c2 = vec2(1.0 - up, up);
                if (hw.y > hw.x) {
                    hw.xy = hw.yx;
                    vec2 swap = c0;
                    c0 = c1;
                    c1 = swap;
                }
                if (hw.z > hw.x) {
                    hw.xz = hw.zx;
                    vec2 swap = c0;
                    c0 = c2;
                    c2 = swap;
                }
                if (hw.z > hw.y) {
                    hw.yz = hw.zy;
                    c1 = c2;
                }
                hw *= hw * hw;
                hw *= hw;
                hw /= max(hw.x + hw.y + hw.z, 1e-9);
                float least = max(hw.z, 0.06);
                float neighbour = max(hw.y - least, 0.0);
                neighbour /= max(hw.x - least + neighbour, 1e-4);
                if (cheap || grain || neighbour * part * w < 0.03) neighbour = 0.0;
                for (int h = 0; h < 2; ++h) {
                    float tap = h == 0 ? 1.0 - neighbour : neighbour;
                    if (tap <= 0.0) break;
                    vec2 at_corner = base + (h == 0 ? c0 : c1);
                    vec3 random = terrainHash(ivec2(at_corner + whole), salt);
                    vec2 center = hexUnskew(at_corner - away) / kHexCells;
                    float angle = (random.z * 2.0 - 1.0) * spin;
                    float co = cos(angle);
                    float si = sin(angle);
                    mat2 turn = mat2(co, si, -si, co);
                    vec2 at = turn * (uv - center) + mix(center, random.xy, strength);
                    vec2 gx = turn * uv_dx;
                    vec2 gy = turn * uv_dy;
#ifndef CRAMION_COMPAT
                    if (c == 0 && close > 0.0 && lg.z > 0.0 && face == 0 && scale < 0.5 && w > 0.3) {
                        // (El mip del relieve, entre el lado largo y el corto del pixel.)
                        float lod = max(log2(terrain.ground_look.z * sqrt(max(length(gx) * length(gy), 1e-16))), 0.0);
                        vec3 hit = groundReliefHit(at, turn * (lean.xy * (lg.z * kReliefDepth * k)), float(slice), lod);
                        at = hit.xy;
                        // Y hacia el sol, si algo sobresale mas que el rayo.
                        if (tap > 0.5 && lean.z + lean.w != 0.0) {
                            shade = groundReliefShade(hit, turn * (lean.zw * (lg.z * kReliefDepth * k)), float(slice), lod) *
                                    smoothstep(0.5, 0.8, tap);
                        }
                    }
#endif
                    vec4 seen = textureGrad(layer_albedo, vec3(at, float(slice)), gx, gy);
                    // En la junta manda lo que mas sobresale; de cerca, del todo: las
                    // piedras de un trozo tapan las del otro y no se transparentan.
                    float u = part * tap * (0.15 + seen.a * seen.a);
#ifndef CRAMION_COMPAT
                    u *= exp2(14.0 * close * (seen.a - 0.5));
#endif
                    float counts = grain ? 0.0 : u;
                    if (grain) u = part * sqrt(s.power);
                    s.mean += mean * counts;
                    // Ampliada, sus hojas y piedras no son hojas ni piedras: queda el
                    // dibujo, con poco color y menos relieve (mas en las paredes).
                    vec4 apart = seen - mean;
                    if (scale > 0.5 && !grain) apart.rgb = mix(vec3(dot(apart.rgb, vec3(0.3, 0.59, 0.11))), apart.rgb, face == 0 ? 0.4 : 0.7);
                    s.detail += apart * vec4(vec3(u), counts);
                    if (shape.z > 0.5 && part * tap > 0.12) {
                        vec4 fine = textureGrad(layer_normal, vec3(at, float(slice)), gx, gy);
                        if (shape.z != 2.0) {
                            vec2 xy = fine.xy * 2.0 - 1.0;
                            vec2 g = vec2(-xy.x, xy.y) / max(sqrt(max(1.0 - dot(xy, xy), 0.0)), 0.25);
                            // (v * M = la traspuesta de M por v: gira de vuelta)
                            s.slope += groundFaceSlope(face, g * turn) * (u * (grain ? 1.0 : exp2(scale * (face == 0 ? -0.7 : -0.25))));
                        }
                        s.surface += (shape.z > 1.5 ? fine.zw : vec2(1.0)) * counts;
                    } else {
                        s.surface += (shape.z > 1.5 ? s.surface / max(s.weight, 1e-6) : vec2(1.0)) * counts;
                    }
                    s.weight += counts;
                    s.power += counts * counts;
                }
            }
            float restore = 1.0 / sqrt(max(s.power, 1e-10));
            // (De lejos se le devuelve el contraste que se lleva la media.)
            float contrast = mix(1.0, terrain.slice_shape[slice_main].x, clamp(level - 0.3, 0.0, 1.0) * 0.6);
            vec4 middle = s.mean / max(s.weight, 1e-6);
            vec4 apart = s.detail * vec4(vec3(contrast), 1.0) * restore;
            // (Sin que un canal llegue a cero: el tono de lo oscuro es el de la foto.)
            vec3 room = middle.rgb / max(-apart.rgb, vec3(1e-4));
            apart.rgb *= min(min(room.r, min(room.g, room.b)), 1.0);
            color = clamp(middle + apart, 0.0, 1.0);
            layer_slope = s.slope * (restore * lp.w);
            surface = s.surface / max(s.weight, 1e-6);
            if (lg.y > 0.0 && walls > 0.01) {
                vec2 bank = terrainStrata(vec3(world.x, p.y, world.y), max(abs(p_dx.y), abs(p_dy.y)));
                color.rgb *= 1.0 + bank.x * 0.34 * lg.y * walls;
                layer_slope.y -= bank.y * 0.9 * lg.y * walls * lp.w;
            }
        } else {
            // Sin textura: su color con una variacion suave (manchas), como siempre.
            float variation = valueNoise(p.xz * 0.35) * 0.6 + valueNoise(p.xz * 2.1) * 0.4;
            color.rgb = vec3(0.85 + 0.3 * variation);
        }
        color.rgb = terrainMacroColor(color.rgb * lt.rgb, macro, terrain.ground.z * lg.x);
        float height = clamp(0.5 + (color.a - 0.5) * ls.y + ls.w + dot(edge, cos(vec2(0.0, 1.5708) + float(i) * 2.4)), 0.0, 1.0);
        float k = pow(w, gamma) * exp(height * sharp);
        albedo += color.rgb * k;
        slope += layer_slope * k;
        roughness += lp.y * surface.x * k;
        metallic += lp.z * k;
        occlusion += surface.y * k;
        sun_left -= shade * k;  // (de momento, la suma)
        sum += k;
    }
    sum = 1.0 / max(sum, 1e-6);
    albedo *= sum;
    if (rest.a > 0.002) albedo = mix(albedo, terrainMacroColor(rest.rgb, macro, terrain.ground.z), rest.a);
    slope *= sum;
    roughness *= sum;
    metallic *= sum;
    occlusion *= sum;
    sun_left = 1.0 - (1.0 - sun_left) * sum * 0.75;
    // La pendiente de las fotos sobre la del terreno (Mikkelsen, "Surface
    // Gradient-Based Bump Mapping", 2020).
    vec3 bumped = normalize(n - (slope - n * dot(n, slope)));
    tangent_normal = vec3(dot(bumped, t), -dot(bumped, b), dot(bumped, n));
    // Tierra, arena y roca son asperas: a contraluz se ven las caras en sombra de
    // sus granos y con el sol detras, las que le dan (Oren y Nayar, 1994). Sin
    // esto, un llano mirando al sol sale blanco.
    vec3 sun = terrain.meadow[3].xyz;
    vec3 view = to_eye / max(length(to_eye), 1e-4);
    float n_l = clamp(dot(n, sun), 0.0, 1.0);
    float n_v = clamp(dot(n, view), 0.0, 1.0);
    float around = dot(sun, view) - n_l * n_v;  // > 0: el sol, detras de la camara
    sun_left *= clamp(0.78 + 0.34 * max(around, 0.0) / max(max(n_l, n_v), 0.1), 0.0, 1.0);
}
