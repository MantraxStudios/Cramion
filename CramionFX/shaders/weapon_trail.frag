#version 450
#extension GL_GOOGLE_include_directive : require
#include "weapon_trail_common.glsl"

// La estela por capas: el barrido de la hoja (lo que deja en la exposicion, justo detras de ella), el hilo de la punta y el
// aire que arrastra, en hebras que siguen el arco y se deshacen por ruido. Color premultiplicado: tapa con el alfa y suma lo
// que brilla.

layout(location = 0) in vec4 v_color_across;
layout(location = 1) in vec4 v_path;
layout(location = 2) in vec2 v_age_seed;

layout(location = 0) out vec4 out_color;

void main() {
    float across = v_color_across.w;
    float along = v_path.x;
    float strength = v_path.y;
    int style = int(v_path.z + 0.5);
    float age = v_age_seed.x;
    float seed = v_age_seed.y;
    float time = push.light.w;
    float fresh = 1.0 - age;

    // Al envejecer se estrecha hacia la punta, que es la que mas aire mueve.
    float inner = mix(0.05, 0.72, age);
    float body = smoothstep(inner, inner + 0.40, across) * (1.0 - smoothstep(0.965, 1.0, across));
    // Hebras: largas en el sentido del golpe y finas a lo ancho.
    float strands = trailFbm(vec2(across * 26.0 + seed, along * 1.6 + seed * 3.0));
    float clumps = trailFbm(vec2(across * 6.0 - seed, along * 3.1 - time * 0.6));
    float left = smoothstep(age * 1.05 - 0.22, age * 1.05 + 0.18, strands * 0.6 + clumps * 0.4 + 0.12);
    float sweep = exp(-age * 16.0);
    float tip_line = exp(-pow((across - 0.955) / mix(0.016, 0.007, age), 2.0));

    vec3 color = vec3(0.0);
    float alpha = 0.0;
    vec3 glow = vec3(0.0);
    vec3 tint = v_color_across.rgb;
    if (style == 0) {
        // Acero: recoge la luz de la escena; no brilla solo.
        vec3 lit = (push.light.rgb * 1.5 + 0.02) * tint;
        float air = body * left * fresh * fresh * (0.05 + 0.30 * strands * strands);
        float blade = sweep * smoothstep(0.0, 0.12, across) * (1.0 - smoothstep(0.98, 1.0, across)) * 0.30;
        float edge = tip_line * fresh * fresh * 0.75;
        alpha = clamp(air + blade + edge, 0.0, 0.85);
        color = lit * (0.75 + 0.9 * edge);
    } else if (style == 1) {
        float hot = sweep * smoothstep(0.02, 0.25, across) * (0.45 + 0.75 * strands);
        float air = body * left * fresh * (0.25 + 1.2 * strands * strands);
        glow = tint * vec3(0.16, 0.50, 1.0) * (air * 1.5 + tip_line * fresh * 4.0) + tint * mix(vec3(0.16, 0.50, 1.0), vec3(1.0), sweep * 0.55) * hot * hot * 1.5;
        alpha = clamp(air * 0.35 + hot * 0.4, 0.0, 0.6);
        color = tint * vec3(0.02, 0.05, 0.12);
    } else if (style == 2) {
        // Fuego: lenguas que suben y se rompen, de blanco a rojo, y humo al final.
        float tongues = trailFbm(vec2(across * 7.0 + seed - time * 1.3, along * 4.2 - time * 2.6));
        float heat = body * (1.25 - age * 1.35) * smoothstep(age * 0.85 - 0.08, age * 0.85 + 0.26, tongues) * 0.85 + sweep * 0.35 * across * strands;
        heat = clamp(heat, 0.0, 1.15);
        glow = tint * vec3(1.0, 0.30 * heat, 0.05 * heat * heat) * heat * heat * 3.2;
        float smoke = body * smoothstep(0.35, 0.7, age) * (1.0 - smoothstep(0.75, 1.0, age)) * clumps * 0.45;
        alpha = clamp(smoke + heat * 0.25, 0.0, 0.7);
        color = push.light.rgb * 0.10;
    } else {
        // Hielo: vaho frio con agujas de escarcha.
        // (Puntos sueltos, cada uno en su sitio de una rejilla, y no un ruido umbralizado, que da gusanos.)
        vec2 grid = vec2(across * 34.0, along * 30.0);
        vec2 cell = floor(grid);
        vec2 spot = vec2(trailHash(cell + seed), trailHash(cell + seed + 17.3)) * 0.7 + 0.15;
        float chance = trailHash(cell + seed + 41.7);
        float needles = step(0.72, chance) * exp(-dot(fract(grid) - spot, fract(grid) - spot) * mix(220.0, 60.0, chance)) * left;
        float air = body * left * fresh * (0.25 + 0.65 * clumps);
        alpha = clamp(air * 0.6 + sweep * 0.3 * across, 0.0, 0.75);
        color = (push.light.rgb * 1.3 + 0.03) * tint * vec3(0.72, 0.90, 1.0);
        glow = tint * vec3(0.45, 0.80, 1.0) * (needles * body * fresh * 5.0 + tip_line * fresh * 1.4 + sweep * across * strands * 0.8);
    }
    alpha *= strength;
    glow *= strength;
    if (alpha < 0.002 && max(glow.r, max(glow.g, glow.b)) < 0.002) discard;
    out_color = vec4(color * alpha + glow, clamp(max(alpha, min(max(glow.r, max(glow.g, glow.b)) * 0.25, 0.8) * 0.5), 0.0, 1.0));
}
