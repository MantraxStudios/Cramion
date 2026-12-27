// El humo y la llama en un punto, con el detalle que la rejilla no llega a tener
// (fire_trace.comp y fire_shadow.comp). El ruido es el de las nubes, llevado por la
// velocidad de cada sitio en dos fases que se turnan: rueda con el humo, no se
// queda quieto ni se estira sin fin.

struct FireNoisePhase {
    vec2 weight;    // lo que pesa cada fase
    vec2 seconds;   // lo que lleva andando cada una
    vec3 offset_a;  // cada vuelta empieza en otro sitio del ruido
    vec3 offset_b;
};

FireNoisePhase firePhases(FireVolumeGpu v, float clock, float period) {
    FireNoisePhase phase;
    float turn = clock / max(period, 0.05);
    float a = fract(turn);
    float b = fract(turn + 0.5);
    phase.seconds = vec2(a, b) * period;
    phase.weight = vec2(1.0 - abs(2.0 * a - 1.0), 1.0 - abs(2.0 * b - 1.0));
    phase.offset_a = fract(floor(turn) * vec3(0.618034, 0.754878, 0.569840) + v.wind.w);
    phase.offset_b = fract(floor(turn + 0.5) * vec3(0.324718, 0.819172, 0.438200) + v.wind.w + 0.37);
    return phase;
}

// Burbujas (0..1, 1 = centro de una) a tres tamanos y, de cerca (`near_by` 0..1), otros
// tres cuatro veces mas pequenos: coliflor a cualquier distancia.
float fireBillows(vec3 world, vec3 speed, FireNoisePhase phase, float tiles, float near_by) {
    vec3 at_a = (world - speed * phase.seconds.x) * tiles + phase.offset_a;
    vec3 at_b = (world - speed * phase.seconds.y) * tiles + phase.offset_b;
    vec3 n = textureLod(fire_noise, at_a, 0.0).gba * phase.weight.x + textureLod(fire_noise, at_b, 0.0).gba * phase.weight.y;
    // Las burbujas de las nubes salen con 0,715 de media y 0,168 de desviacion; y la
    // media de dos fases tiene menos contraste: se le devuelve.
    float mixed = dot(n - 0.715, vec3(0.56, 0.29, 0.15));
    if (near_by > 0.0) {
        n = textureLod(fire_noise, at_a * 4.19 + 0.31, 0.0).gba * phase.weight.x + textureLod(fire_noise, at_b * 4.19 + 0.31, 0.0).gba * phase.weight.y;
        mixed += near_by * dot(n - 0.715, vec3(0.19, 0.12, 0.08));
    }
    float keep = inversesqrt(max(dot(phase.weight, phase.weight), 0.25));
    return clamp(mixed * keep * 2.5 + 0.5, 0.0, 1.0);
}

// La densidad del humo con sus bultos: los bordes se comen por donde el ruido es
// bajo y el corazon se queda como esta. La orilla de una bocanada es nitida: lo que
// queda dentro llega enseguida a su densidad.
float fireCarve(float smoke, float billows, float strength) {
    float body = 1.0 - exp(-2.2 * smoke);
    float bite = (1.0 - billows) * strength;
    float carved = clamp((body - bite) / max(1.0 - bite, 0.05) * (1.0 + 1.8 * strength), 0.0, 1.0);
    return smoke * carved / max(body, 1.0e-4);
}
