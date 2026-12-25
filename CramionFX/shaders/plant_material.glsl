// El dibujo fino de las plantas procedurales (PlantGenerator): nervios, vetas,
// granos y los contornos que se recortan (dientes, lobulos, pinnas), todo a
// partir de las UV del vertice, sin texturas. Los numeros de material son los
// de asset::PlantMaterial. Lo incluye plant.frag.

const int kPlantBlade = 0;
const int kPlantLeaf = 1;
const int kPlantStem = 2;
const int kPlantPetal = 3;
const int kPlantSeed = 4;
const int kPlantWood = 5;
const int kPlantDisc = 6;
const int kPlantClover = 7;
const int kPlantFrond = 8;
const int kPlantFrondCard = 9;
const int kPlantSpiny = 10;
const int kPlantSerrate = 11;
const int kPlantNeedle = 12;
const int kPlantCluster = 13;
const int kPlantIvy = 14;
const int kPlantRock = 15;
const int kPlantDeadLeaf = 16;
const int kPlantCap = 17;
const int kPlantClusterFirst = 32;  // + capa de buildPlantCluster: ramitas con su dibujo

float plantHash(vec2 p) {
    vec3 p3 = fract(vec3(p.x, p.y, p.x) * 0.1031);
    p3 += dot(p3, vec3(p3.y, p3.z, p3.x) + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}
float plantNoise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = p - i;
    f = f * f * (vec2(3.0) - f * 2.0);
    return mix(mix(plantHash(i), plantHash(i + vec2(1.0, 0.0)), f.x),
               mix(plantHash(i + vec2(0.0, 1.0)), plantHash(i + vec2(1.0, 1.0)), f.x), f.y);
}
// 0 en los enteros + 0.5, 1 en los enteros.
float plantTeeth(float x) {
    return abs(fract(x) - 0.5) * 2.0;
}

// Una hoja del racimo (material Cluster) en el punto p (-1..1): x = distancia
// al borde (> 0 dentro), y = numero de la hoja, z = de lado a lado (-1..1).
vec3 plantClusterLeaf(vec2 p, float seed) {
    vec3 best = vec3(-1.0, 0.0, 0.0);
    for (int i = 0; i < 15; ++i) {
        float id = float(i);
        float around = id * 2.39996 + seed * 6.28;
        float out_r = sqrt((id + 0.4) / 15.0) * 0.76;
        vec2 c = vec2(cos(around), sin(around)) * out_r;
        float a = around + (plantHash(vec2(id, seed * 91.0)) - 0.5) * 1.8;
        vec2 d = p - c;
        vec2 q = vec2(d.x * cos(a) + d.y * sin(a), d.y * cos(a) - d.x * sin(a));
        float along = q.x / 0.25;
        if (abs(along) >= 1.0) continue;
        float half_width = 0.125 * pow(1.0 - along * along, 0.8);
        float inside = half_width - abs(q.y);
        if (inside > 0.0) best = vec3(inside / 0.125, id + 1.0, q.y / max(half_width, 1e-3));
    }
    return best;
}

// Contorno recortado: < 0 = fuera (se descarta). `seed` distinto en cada hoja.
float plantCut(int material, vec2 uv, float seed) {
    float side = abs(uv.x);
    float v = uv.y;
    if (material == kPlantFrond) {
        // Lobulos redondeados que se van perdiendo hacia la punta.
        float lobes = plantTeeth(v * 9.0 + 0.5);
        return 1.0 - 0.5 * smoothstep(0.35, 1.0, lobes) * (1.0 - v * 0.7) - side;
    }
    if (material == kPlantFrondCard) {
        float w = v * 15.0 - side * 1.5;
        float gap = plantTeeth(w + 0.5);
        // (Casi se tocan junto al nervio: con huecos finos, a dos pasos se veia medio transparente.)
        float inside = 1.02 * (1.0 - 0.6 * side * side * side) - gap;
        return max(inside, 0.045 - side);
    }
    if (material == kPlantSpiny) {
        // Lobulos en punta, irregulares, casi hasta el nervio.
        float w = v * 6.5 + seed * 3.0 + side * 0.35;
        float depth = 0.52 + 0.2 * plantHash(vec2(floor(w), seed * 37.0));
        float teeth = plantTeeth(w + 0.5);
        float fine = plantTeeth(v * 26.0) * 0.1;
        return 1.0 - depth * pow(teeth, 0.8) - fine - side;
    }
    if (material == kPlantSerrate) {
        return 1.0 - 0.2 * fract(1.0 - v * 13.0) * (1.0 - v * v) - side;
    }
    if (material == kPlantNeedle) {
        float w = v * 24.0 - side * 1.9 + (uv.x > 0.0 ? 0.5 : 0.0);
        float inside = 0.66 * (1.0 - 0.8 * side * side * side) - plantTeeth(w + 0.5);
        return max(inside, 0.1 - side);
    }
    if (material == kPlantCluster) {
        return plantClusterLeaf(vec2(uv.x, v * 2.0 - 1.0), seed).x;
    }
    if (material == kPlantIvy) {
        // Cinco puntas: la de delante, dos a los lados y dos atras, con el rabillo entre ellas.
        vec2 p = vec2(uv.x, v * 2.0 - 0.9);
        float around = abs(atan(p.x, p.y));
        float tip = 0.98 * pow(max(cos(around), 0.0), 2.2);
        float wing = 0.93 * pow(max(cos((around - 1.12) * 1.25), 0.0), 2.6);
        float heel = 0.72 * pow(max(cos((around - 2.2) * 1.3), 0.0), 2.4);
        return max(max(max(tip, wing), heel), 0.42) * (around > 2.85 ? 0.55 : 1.0) - length(p);
    }
    if (material == kPlantDeadLeaf) {
        // Hoja caida: su contorno, algun mordisco y el rabillo.
        float body = pow(max(sin(3.14159265 * pow(clamp(v, 0.0, 1.0), 0.8)), 0.0), 0.75) *
                     (1.0 - 0.25 * smoothstep(0.55, 0.9, plantNoise(vec2(uv.x * 3.0 + seed * 41.0, v * 6.0))));
        return max(body - side, v < 0.16 ? 0.09 - side : -1.0);
    }
    return 1.0;
}

// Color (sRGB) con su dibujo. `detail` 0..1: 0 cuando las vetas ya son mas
// finas que un pixel. `bump`: cuanto se tuerce la normal de lado a lado (x) y
// a lo largo (y). `shine`: resta rugosidad.
vec3 plantColor(int material, vec2 uv, float seed, vec3 color, float detail, out vec2 bump, out float shine) {
    float u = uv.x;
    float side = abs(u);
    float v = uv.y;
    bump = vec2(0.0);
    shine = 0.0;
    float blotch = plantNoise(vec2(u * 2.0 + seed * 71.0, v * 5.0 + seed * 13.0));
    if (material == kPlantBlade) {
        float veins = sin(u * 19.0 + seed * 7.0);
        float rib = 1.0 - smoothstep(0.03, 0.16, side);
        color *= mix(1.0, 0.955 + 0.045 * veins + 0.13 * rib, detail);
        color *= mix(1.05, 0.88, side * side) * (0.9 + 0.2 * blotch);
        bump = vec2(u * 0.55 + veins * 0.1 * detail, 0.0);
        shine = 0.06 * rib;
    } else if (material == kPlantStem) {
        color *= 0.93 + 0.1 * plantNoise(vec2(u * 6.0 + seed * 5.0, v * 7.0)) + 0.04 * sin(u * 25.0) * detail;
    } else if (material == kPlantPetal) {
        float lines = sin(u * 24.0 + seed * 5.0 + sin(v * 9.0) * 0.5);
        color *= 0.96 + 0.045 * lines * detail + 0.05 * (blotch - 0.5);
        color *= mix(0.93, 1.02, v);
        bump = vec2(lines * 0.09 * detail + u * 0.2, 0.0);
    } else if (material == kPlantSeed) {
        // Granos que se montan unos sobre otros, al tresbolillo.
        float row = v * 13.0;
        float shift = fract(floor(row) * 0.5);
        float col = (u * 0.5 + 0.5) * 5.0 + shift;
        float cell_u = fract(col) - 0.5;
        float cell_v = fract(row);
        float grain = 1.0 - smoothstep(0.24, 0.62, length(vec2(cell_u * 1.25, (cell_v - 0.45) * 0.9)));
        float tone = plantHash(vec2(floor(col), floor(row) + seed * 19.0));
        color *= mix(1.0, 0.62 + 0.5 * grain + 0.16 * (tone - 0.5), detail);
        bump = vec2(cell_u, cell_v - 0.5) * (0.7 * detail);
    } else if (material == kPlantWood) {
        float bark = plantNoise(vec2(u * 7.0 + seed * 9.0, v * 26.0)) * 0.6 + plantNoise(vec2(u * 17.0, v * 60.0 + seed * 9.0)) * 0.4;
        color *= mix(1.0, 0.66 + 0.68 * bark, detail);
        bump = vec2((bark - 0.5) * 0.7 * detail, 0.0);
    } else if (material == kPlantDisc) {
        vec2 q = vec2(u, v * 2.0 - 1.0) * 7.0;
        float dots = plantHash(floor(q + vec2(seed * 11.0)));
        vec2 f = fract(q + vec2(seed * 11.0)) - vec2(0.5);
        color *= mix(1.0, (0.72 + 0.4 * dots) * (1.12 - 1.1 * dot(f, f)), detail);
        bump = f * (0.8 * detail);
    } else if (material == kPlantNeedle) {
        float w = v * 24.0 - side * 1.9 + (u > 0.0 ? 0.5 : 0.0);
        color *= 0.76 + 0.34 * side + 0.22 * (plantHash(vec2(floor(w), seed * 31.0 + (u > 0.0 ? 1.0 : 0.0))) - 0.5);
        if (side < 0.1) color = mix(color, vec3(0.30, 0.23, 0.16), 0.7);
        bump = vec2(u * 0.7, 0.0);
    } else if (material == kPlantCluster) {
        vec3 leaf = plantClusterLeaf(vec2(u, v * 2.0 - 1.0), seed);
        float tone = plantHash(vec2(leaf.y, seed * 53.0));
        color *= (0.74 + 0.46 * tone) * (0.72 + 0.28 * smoothstep(0.0, 0.5, leaf.x));
        bump = vec2(leaf.z * 0.45 + (tone - 0.5) * 0.9, (plantHash(vec2(leaf.y, seed * 17.0)) - 0.5) * 0.9);
        shine = 0.05;
    } else if (material == kPlantIvy) {
        // Los nervios, del rabillo a cada punta, claros sobre una hoja oscura.
        vec2 p = vec2(u, v * 2.0 - 0.35);
        float around = abs(atan(p.x, p.y));
        float far = length(p);
        float veins = 1.0 - smoothstep(0.012, 0.05, min(min(around, abs(around - 0.72)), abs(around - 1.35)) * far + 0.012 * far);
        color *= 0.88 + 0.24 * blotch;
        color = mix(color, color * 1.55 + vec3(0.04, 0.045, 0.02), veins * mix(0.3, 0.62, detail));
        bump = vec2(u * 0.35, (v - 0.5) * 0.25);
        shine = 0.1;
    } else if (material == kPlantRock) {
        // Piedra: manchas grandes, grano y algo de liquen por arriba.
        vec2 p = vec2(u * 3.1 + seed * 23.0, v * 4.3 + seed * 7.0);
        float large = plantNoise(p) * 0.6 + plantNoise(p * 2.3 + 5.1) * 0.4;
        float grain = plantNoise(p * 9.0) * 0.55 + plantNoise(p * 23.0) * 0.45;
        color *= 0.80 + 0.32 * large + 0.22 * (grain - 0.5) * detail;
        float lichen = smoothstep(0.60, 0.74, plantNoise(p * 1.7 + 31.0)) * smoothstep(0.65, 0.25, v);
        color = mix(color, color * vec3(0.98, 1.04, 0.86) + vec3(0.05, 0.055, 0.03), 0.6 * lichen);
        bump = vec2(large - 0.5 + (grain - 0.5) * 0.7 * detail, plantNoise(p * 2.0 + 17.0) - 0.5) * 0.55;
    } else if (material == kPlantDeadLeaf) {
        float rib = 1.0 - smoothstep(0.015, 0.05, side);
        float t = plantTeeth(v * 6.0 - side * 1.2 + (u > 0.0 ? 0.5 : 0.0));
        float lateral = smoothstep(0.86, 0.99, t) * (1.0 - side * 0.6);
        color *= 0.78 + 0.42 * blotch;
        color *= mix(1.0, 0.82, smoothstep(0.55, 1.0, side));
        color = mix(color, color * 0.7, clamp(rib * 0.7 + lateral * 0.35 * detail, 0.0, 1.0));
        float spots = smoothstep(0.68, 0.8, plantNoise(vec2(u * 6.0 + seed * 17.0, v * 11.0 + seed * 3.0)));
        color *= 1.0 - 0.35 * spots * detail;
        bump = vec2(u * 0.3 + rib * u * 4.0 * detail, (t - 0.5) * 0.25 * detail);
        shine = 0.05;
    } else if (material == kPlantCap) {
        float fibres = plantNoise(vec2(u * 11.0 + seed * 9.0, v * 11.0)) * 0.6 + plantNoise(vec2(u * 29.0, v * 29.0 + seed * 9.0)) * 0.4;
        color *= 0.88 + 0.24 * mix(0.5, fibres, detail) * (0.6 + 0.8 * blotch);
        bump = vec2(fibres - 0.5, blotch - 0.5) * (0.25 * detail);
        shine = 0.05;
    } else {
        // Hojas anchas: nervio central y laterales que salen hacia la punta.
        float count = material == kPlantFrond ? 9.0 : (material == kPlantSpiny ? 6.5 : 7.5);
        float lean = material == kPlantFrond ? 0.6 : 1.5;
        float w = v * count - side * lean + (material == kPlantFrond || material == kPlantSpiny ? 0.0 : (u > 0.0 ? 0.5 : 0.0));
        float t = plantTeeth(w);
        float lateral = smoothstep(0.86, 0.99, t) * (1.0 - side * 0.6);
        float rib_width = mix(0.085, 0.03, v) * (material == kPlantSpiny ? 1.9 : 1.0);
        float rib = 1.0 - smoothstep(rib_width * 0.4, rib_width * 1.4, side);
        float puff = sin((fract(w) - 0.5) * 6.2831853);
        color *= 0.9 + 0.2 * blotch;
        color *= mix(1.0, 0.95 + 0.05 * (1.0 - t), detail);
        vec3 pale = color * 1.32 + vec3(0.035, 0.03, 0.01);
        color = mix(color, pale, clamp(rib * 0.75 + lateral * 0.32 * detail, 0.0, 1.0));
        color *= mix(1.0, 0.9, smoothstep(0.75, 1.0, side));
        bump = vec2(u * 0.28 + rib * u * 5.0 * detail, puff * 0.2 * detail);
        shine = 0.04;
        if (material == kPlantClover) {
            // La mancha clara en V.
            float chevron = v - 0.40 - 0.24 * side;
            float mark = smoothstep(-0.10, -0.02, chevron) * (1.0 - smoothstep(0.02, 0.13, chevron));
            color = mix(color, color * 1.35 + vec3(0.07, 0.085, 0.055), mark * 0.55);
        }
        if (material == kPlantSpiny) {
            color = mix(color, vec3(0.72, 0.68, 0.48), 0.5 * smoothstep(0.72, 1.0, side));  // los pinchos
        }
    }
    return color;
}
