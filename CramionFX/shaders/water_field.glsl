// Lo que la CPU sabe del agua en este frame (WaterField.cpp): lo leen water_maps.comp y water_ripples.comp.

struct RippleSource {
    vec4 center;  // xy = centro ahora (x, z), zw = centro al empezar el paso
    vec4 shape;   // xy = eje u (x, z), z = medio lado u (o radio), w = medio lado v (-1 = redondo)
    vec4 amount;  // x = calado al avanzar (m), y = agua que aparta al hundirse (m), z = espuma, w = nivel (0 fino, 1 grueso)
    vec4 wake;    // estela: x = espuma que deja detras (0..1), y = parte de sus olas que va a la rejilla lejana (0..1)
};
layout(std430, set = 0, binding = 0) readonly buffer FieldBuffer {
    ivec4 ground_corner[3];  // suelo (terreno y bloques): celda de la esquina de cada nivel, z = 1 si vale
    vec4 counts;             // x = cascos, y = fuentes
    vec4 hulls[48];          // 2 por casco: centro (x, z) y eje; medios lados (z < 0: redondo), base sobre el nivel (m)
    RippleSource sources[64];
} field;

// Distancia con signo (m) de `p` a la forma en planta (< 0 dentro).
float outlineDistance(vec2 p, vec2 center, vec4 shape) {
    vec2 d = p - center;
    if (shape.w < 0.0) return length(d) - shape.z;
    vec2 q = abs(vec2(dot(d, shape.xy), dot(d, vec2(-shape.y, shape.x)))) - shape.zw;
    return length(max(q, vec2(0.0))) + min(max(q.x, q.y), 0.0);
}
