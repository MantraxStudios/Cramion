// Vegetacion instanciada: lo comun a foliage_cull.comp y foliage.vert.
//
// Instancia (16 bytes, std430): posicion y un uint con
//   bits 0-9 giro (0..1023 -> 0..2pi), 10-17 escala (0..255 -> 0.25..4),
//   18-19 especie, 20-27 tono (0..255), 28-30 individuo.

struct FoliageInstance {
    vec3 position;
    uint packed;
};

float foliageYaw(uint p) { return float(p & 1023u) * (6.2831853 / 1024.0); }
float foliageScale(uint p) { return 0.25 + float((p >> 10u) & 255u) * (3.75 / 255.0); }
uint foliageSpecies(uint p) { return (p >> 18u) & 3u; }
// Que arbol es: cada especie tiene hasta seis individuos, con su malla y su sitio en
// las listas (FoliagePass::kTrees). Dos bits de especie, pero solo hay tres.
const uint kFoliageVariants = 6u;
const uint kFoliageTrees = 18u;
uint foliageTree(uint p) {
    return min(foliageSpecies(p), 2u) * kFoliageVariants + min((p >> 28u) & 7u, kFoliageVariants - 1u);
}
float foliageTint(uint p) { return float((p >> 20u) & 255u) / 255.0; }

// Entrada de una lista de visibles: que instancia (23 bits, FoliagePass::kMaxInstances)
// y, mientras cambia de nivel de detalle, cuanto lleva: los dos niveles se dibujan y
// se reparten los pixeles (0 = no esta cambiando).
uint foliageEntry(uint instance, float fade, bool incoming) {
    return instance | (uint(clamp(fade, 0.0, 1.0) * 255.0 + 0.5) << 23u) | (incoming ? 0x80000000u : 0u);
}
uint foliageEntryInstance(uint entry) { return entry & 0x7fffffu; }
// > 0: el nivel que se va, con lo que le falta; < 0: el que llega, con lo que ya tiene.
float foliageEntryFade(uint entry) {
    float fade = float((entry >> 23u) & 255u) / 255.0;
    return (entry >> 31u) != 0u ? -fade : fade;
}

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

// La esfera de cada arbol (arboles procedurales) la da FoliagePass en
// foliage_cull.comp (binding 3): cambia al regenerar las especies.
