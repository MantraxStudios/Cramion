// Agujeros del terreno (TerrainData::setHole, TerrainPass): una mascara R8 con
// un texel por vertice del mapa de alturas (1 = agujero). Un triangulo de la
// rejilla desaparece si alguno de sus tres vertices es agujero, con la misma
// diagonal que la colision (HeightFieldShape de Jolt y terrain::holeAtGrid en
// la CPU): en la celda (x, y), si fy >= fx es el triangulo (x,y) (x,y+1)
// (x+1,y+1); si no, (x,y) (x+1,y+1) (x+1,y). Asi lo que se ve coincide con lo
// que choca, a cualquier LOD (se decide por pixel con la mascara completa).
//
// El que incluye declara la mascara (su set y binding) y la pasa.

bool terrainHoleTexel(sampler2D mask, ivec2 p, int last) {
    return texelFetch(mask, clamp(p, ivec2(0), ivec2(last)), 0).r > 0.5;
}

// Si `uv` (0..1 en todo el terreno) cae en un agujero. `res`: resolucion de las alturas.
bool terrainHoleAt(sampler2D mask, vec2 uv, float res) {
    float last = max(res - 1.0, 1.0);
    vec2 g = clamp(uv, 0.0, 1.0) * last;
    vec2 cell = min(floor(g), vec2(last - 1.0));
    vec2 f = g - cell;
    ivec2 c = ivec2(cell);
    int l = int(last + 0.5);
    if (terrainHoleTexel(mask, c, l) || terrainHoleTexel(mask, c + ivec2(1, 1), l)) return true;
    return f.y >= f.x ? terrainHoleTexel(mask, c + ivec2(0, 1), l) : terrainHoleTexel(mask, c + ivec2(1, 0), l);
}

// Faldon de un trozo (cuelga de su borde y tapa el salto con el vecino de
// otro LOD): se quita si a un lado del borde no hay suelo, para que dentro de
// un agujero no quede una pared colgando. En el faldon la uv solo cambia a lo
// largo del borde (es vertical): el eje que no cambia es el que lo cruza.
// `uv_dx`, `uv_dy`: derivadas de la uv (en flujo uniforme).
bool terrainSkirtHoleAt(sampler2D mask, vec2 uv, vec2 uv_dx, vec2 uv_dy, float res) {
    vec2 along = abs(uv_dx) + abs(uv_dy);
    float e = 0.02 / max(res - 1.0, 1.0);
    vec2 across = along.x < along.y ? vec2(e, 0.0) : vec2(0.0, e);
    return terrainHoleAt(mask, uv - across, res) || terrainHoleAt(mask, uv + across, res);
}

// Lo que descartan terrain.frag y terrain_shadow.frag: la superficie por su
// triangulo y el faldon (`skirt` > 0, de terrain.vert) por su borde.
bool terrainHoleDiscard(sampler2D mask, vec2 uv, float skirt, vec2 uv_dx, vec2 uv_dy, float res) {
    return skirt > 1e-4 ? terrainSkirtHoleAt(mask, uv, uv_dx, uv_dy, res) : terrainHoleAt(mask, uv, res);
}
