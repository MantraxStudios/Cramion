// Sombra del sol de las plantas y la hierba alta (TerrainPass::recordGrassShadow).
//
// No estan en las cascadas ni en la escena de rayos: se reparten cada frame en
// la GPU. Tienen tres mapas de profundidad propios, vistos desde el sol y uno
// dentro de otro alrededor de la camara, y los mira todo lo que calcula la luz
// del sol: la iluminacion, el path tracing y los impactos de la GI y los
// reflejos.
//
// El que incluye declara `plant_shadow_map` (sampler2DArrayShadow: 1 = llega) y
// tiene en `lights.plant_shadow`:
//   [0]     xyz = eje x de los mapas, w = cuanto oscurecen (0 = no hay)
//   [1]     xyz = eje y, w = metros de profundidad que cubren ademas de su ancho
//   [2 + i] xyz = centro del mapa i (mundo), w = 1 / ancho (m)
//   [5]     xyz = 1 / alto de cada uno (m), w = 1 / resolucion

const int kPlantShadowMaps = 3;

// Un mapa. `leaf` 0..1: lo que mira es hoja (de una planta o de la hierba). La
// luz entra en una mata y se va perdiendo: cada muestra deja pasar una capa de
// hojas distinta (de 1 a 30 cm). Lo de fuera queda al sol y hacia dentro oscurece
// poco a poco; sin eso una mata se partia en blanco y negro.
float plantShadowMap(int map, vec2 uv, float depth, vec2 per_meter, float per_depth, float leaf, float turn, int taps) {
    // La penumbra del sol a la altura de una planta y, como poco, algo mas de un texel.
    vec2 radius = max(vec2(lights.plant_shadow[5].w * 1.3), per_meter * mix(0.009, 0.03, leaf));
    float lit = 0.0;
    for (int i = 0; i < taps; ++i) {
        float a = (float(i) + turn) * 2.39996323 + turn * 6.2831853;
        vec2 offset = vec2(cos(a), sin(a)) * sqrt((float(i) + 0.5) / float(taps)) * radius;
        float through = -0.11 * log(1.0 - 0.97 * fract((float(i) + 0.5) * 0.618034)) * leaf;
        lit += texture(plant_shadow_map, vec4(uv + offset, float(map), depth - (0.006 + through) * per_depth));
    }
    return lit / float(taps);
}

// Cuanto sol dejan pasar las plantas en un punto (0..1). `turn`: azar del pixel
// (0..1); `taps`: muestras.
float plantShadow(vec3 p, float leaf, float turn, int taps) {
    float strength = lights.plant_shadow[0].w;
    if (strength <= 0.0) return 1.0;
    vec3 axis_x = lights.plant_shadow[0].xyz;
    vec3 axis_y = lights.plant_shadow[1].xyz;
    vec3 to_sun = cross(axis_x, axis_y);
    float lit = 0.0;
    float left = 1.0;
    for (int i = 0; i < kPlantShadowMaps; ++i) {
        vec4 map = lights.plant_shadow[2 + i];
        vec3 d = p - map.xyz;
        vec2 per_meter = vec2(map.w, lights.plant_shadow[5][i]);
        vec2 at = vec2(dot(d, axis_x), dot(d, axis_y)) * per_meter;  // -0.5..0.5
        // Cada mapa se funde con el siguiente en su borde; el ultimo, con nada.
        float edge = max(max(abs(at.x), abs(at.y)), length(d.xz) * map.w);
        float inside = 1.0 - smoothstep(0.40, 0.48, edge);
        if (inside <= 0.0) continue;
        float per_depth = 1.0 / (1.0 / map.w + lights.plant_shadow[1].w);
        float depth = 0.5 - dot(d, to_sun) * per_depth;
        lit += left * inside * plantShadowMap(i, at + 0.5, depth, per_meter, per_depth, leaf, turn, taps);
        left *= 1.0 - inside;
        if (left < 0.01) break;
    }
    return 1.0 - strength * (1.0 - min(lit + left, 1.0));
}
