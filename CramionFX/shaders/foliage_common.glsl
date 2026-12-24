// Vegetacion instanciada: lo comun a foliage_cull.comp y foliage.vert.
//
// Instancia (16 bytes, std430): posicion y un uint con
//   bits 0-9 giro (0..1023 -> 0..2pi), 10-17 escala (0..255 -> 0.25..4),
//   18-19 especie, 20-27 tono (0..255).

struct FoliageInstance {
    vec3 position;
    uint packed;
};

float foliageYaw(uint p) { return float(p & 1023u) * (6.2831853 / 1024.0); }
float foliageScale(uint p) { return 0.25 + float((p >> 10u) & 255u) * (3.75 / 255.0); }
uint foliageSpecies(uint p) { return (p >> 18u) & 3u; }
float foliageTint(uint p) { return float((p >> 20u) & 255u) / 255.0; }

// Las rachas del viento en un arbol (0..1) y lo que inclinan la punta de su
// tronco (a escala 1) hacia `wind` (unitario) y un poco de lado.
float foliageGust(float t, float tree_phase) {
    float gust = sin(t * 0.45 + tree_phase * 0.5) * 0.5 + 0.5;
    return gust * gust * (3.0 - 2.0 * gust);
}
vec2 foliageSway(float t, float tree_phase, vec2 wind) {
    return wind * (0.1 + 0.22 * foliageGust(t, tree_phase)) * (0.75 + 0.25 * sin(t * 1.1 + tree_phase)) +
           vec2(-wind.y, wind.x) * (0.05 * sin(t * 0.83 + tree_phase * 1.3));
}

// La esfera de cada especie (arboles procedurales) la da FoliagePass en
// foliage_cull.comp (binding 3): cambia al regenerar las especies.
