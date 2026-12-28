#version 450
#extension GL_GOOGLE_include_directive : require

// Lo que el agua acaba de mojar: la roca, el muro o la arena por encima de la
// superficie hasta donde llegan las olas, y lo que hay justo debajo, mas oscuro
// y mas liso (Lagarde, "Physically based wet surfaces", como rain_common.glsl).
// Va sobre el G-buffer: lo ven igual la luz, los reflejos y el trazado.
// Solo junto al agua de verdad (el mapa del fondo): una mina por debajo del
// nivel del mar sigue seca.
//
// En la playa (water_shore.glsl) esto pinta tambien la lamina fina que sube y
// baja por la arena, con su espuma: sale de la altura de cada punto del suelo,
// no de otra malla casi pegada a el, asi que no puede cortarse a triangulos.
// La marca de lo mojado sube con cada ola y luego baja despacio.
//
// En el suelo, todo lo que decide donde se moja sale del mapa suave del fondo. La
// cara de cada triangulo del terreno mira a un lado distinto: decidiendo con ella
// (hacia donde esta el agua, cuanta cuesta hay), en las caletas y las charcas unos
// salian mojados enteros y los de al lado, secos.
//
// Dos pasadas (kBeach): las rocas y los muros multiplican el color y la
// rugosidad; la arena de la playa mezcla los suyos (espuma, pelicula lisa).

layout(constant_id = 0) const bool kBeach = false;

layout(set = 2, binding = 0) uniform CameraBuffer {
    mat4 view;
    mat4 projection;
    mat4 view_projection;
    mat4 inverse_view_projection;
    vec4 position;
} camera;
layout(set = 2, binding = 4) uniform sampler2D g_depth;

#include "water_common.glsl"

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_albedo;  // por lo que se multiplica el color; kBeach: se suma, y lo que habia queda por a
layout(location = 1) out vec4 out_normal;  // y la rugosidad (b); kBeach: la normal (rg) y la rugosidad (b), igual

// La normal como va en el G-buffer (octaedro).
vec2 octahedral(vec3 n) {
    n /= abs(n.x) + abs(n.y) + abs(n.z);
    return n.y >= 0.0 ? n.xz : (1.0 - abs(n.zx)) * vec2(n.x >= 0.0 ? 1.0 : -1.0, n.z >= 0.0 ? 1.0 : -1.0);
}

// 0..1: la cara `n` es del suelo (va como el mapa del fondo, que sube hacia `uphill`; la de una roca o un muro, no) y no es una
// pared: `from` y `to` son el coseno de su inclinacion.
float soilFace(vec3 n, vec2 uphill, float from, float to) {
    vec3 lie = normalize(vec3(-uphill.x, 1.0, -uphill.y));
    return smoothstep(0.80, 0.93, dot(n, lie)) * smoothstep(from, to, lie.y);
}

// La mayor hondura (m) a unos `r` m de un sitio. Se mira alrededor y no solo cuesta abajo: cambia poco a poco, sin cortes.
float waterAround(vec2 xz, float rest, float r) {
    const vec2 kSides[8] = vec2[](vec2(1.0, 0.0), vec2(0.7071, 0.7071), vec2(0.0, 1.0), vec2(-0.7071, 0.7071), vec2(-1.0, 0.0),
                                  vec2(-0.7071, -0.7071), vec2(0.0, -1.0), vec2(0.7071, -0.7071));
    float most = waterDepthSmooth(xz, rest);
    for (int i = 0; i < 8; ++i) most = max(most, waterDepthSmooth(xz + kSides[i] * (r * ((i & 1) == 0 ? 1.0 : 0.6)), rest));
    return most;
}

// `h` = altura del punto sobre el agua y `ground` = la del suelo segun el mapa suave.
void wetSand(float sand, vec3 p, vec3 face, vec2 uphill, float h, float ground, float away, float steep_eye, vec2 gx, vec2 gy) {
    float fade = sand * (1.0 - smoothstep(220.0, 320.0, away));
    float reach = water.shore.y;
    int body = int(water.shore.w + 0.5);
    WaterBody b = water.bodies[body];
    out_normal = vec4(0.0, 0.0, 0.0, 1.0);
    if (h < -0.3 * reach - 0.1) {
        // Siempre bajo el agua: solo mas oscura (el color va en gamma: 0,76 es la mitad de luz).
        out_albedo = vec4(vec3(0.0), 1.0 - 0.25 * fade * smoothstep(-3.0, -0.15, h));
        return;
    }
    vec2 q = p.xz - b.origin.xz;
    // (lenguas suaves de uno y de tres metros: ni recta ni recortada)
    float lod = max(log2(max(length(gx), length(gy)) * 512.0 / 23.0), 3.5);
    float blot = textureLod(foam_map, q / 23.0, lod).a - 0.53;
    float grain = textureLod(foam_map, q.yx / 7.1, lod + 0.5).a - 0.53;
    ShoreSheet at = shoreSheetAt(q);
    fade *= smoothstep(0.0, 0.5, at.open);
    if (fade < 0.004) discard;
    if (at.film + at.left > 0.0) {
        // El borde se corre un poco hacia un lado y otro: se lee la lamina algo mas arriba o mas abajo.
        vec2 way = at.toward;
        ShoreSheet moved = shoreSheetAt(q + way * ((grain * 2.4 + blot) * 0.9));
        at.over = moved.over;
        at.film = moved.film;
        at.foam = moved.foam;
        at.left = moved.left;
        at.shine = moved.shine;
    }

    // Hasta donde esta mojada: la marca de las ultimas subidas. De seca a mojada pasa en un metro de arena.
    float slope = max(length(uphill), 0.012);
    float mark = max(at.mark, 0.02 + 0.03 * reach);
    float inside = (mark - ground) / slope + blot * 8.0 + grain * 4.0;  // m desde la marca hacia el mar
    float wet = smoothstep(-0.4, 1.3, inside) * mix(0.72, 1.0, smoothstep(0.5, 4.0, inside));

    // El agua que hay encima en este instante: la gruesa es cosa de la malla.
    float over = at.over;
    if (h < 0.4 * reach + 0.1) {
        float surface = at.wave;
        if (oceanAvailable()) surface += oceanDisplacementAt(q, 0.4, oceanShoal(max(-h, 0.0))).y;
        over = max(over, surface - h);
    }
    float thin = 1.0 - smoothstep(kShoreThin, kShoreThick, over);
    // La pelicula: un espejo mientras hay lamina, y un rato mas en la arena empapada.
    // (en una cuesta, la orilla quieta es un hilo de un palmo: brillando entero, se leia como una raya)
    float film = max(at.film, smoothstep(0.0, 0.012, over) * mix(1.0, 0.3, smoothstep(0.04, 0.16, slope)));
    float gloss = max(film, at.shine * 0.7) * thin;
    wet = max(wet, max(film, at.shine));  // (por donde acaba de pasar el agua no queda arena seca, diga lo que diga el borde)
    float damp = wet * thin * 0.10;

    // La espuma del borde y la que se queda cuando la lamina se va.
    float shore_width = clamp(b.look.w * 2.0, 0.0, 1.0) * clamp(b.deep.w * 1.6, 0.0, 1.0);
    vec4 lace = shoreWashLace(q, at, gx, gy, vec2(0.0), clamp(max(at.foam, at.left), 0.0, 0.97) * shore_width);
    // (sobre la arena es una capa de burbujas: deja ver lo de debajo, mas la que se queda atras)
    float foam = lace.x * mix(0.62, 0.95, lace.y) * mix(0.1, 1.0, thin) * mix(0.62, 1.0, at.film) * fade;
    // La luz que alumbra la arena de debajo es la de su propia cara: la cara lisa de la lamina solo hace falta donde
    // refleja de verdad, mirando de lado (desde arriba el agua refleja un 3 %). Poniendola siempre, una arena con un
    // relieve que la inclina hacia el sol se quedaba casi negra bajo la pelicula, con una raya en el borde.
    float mirror = gloss * (1.0 - smoothstep(0.10, 0.46, steep_eye));
    float dark = 1.0 - (0.26 * wet * (1.0 - 0.4 * mirror) + 0.02 * gloss) * fade;
    out_albedo = vec4(vec3(0.86, 0.875, 0.88) * foam, dark * (1.0 - foam));

    // El agua rellena el grano: la cara lisa de la arena, con el temblor de la lamina que corre.
    vec2 ripple = vec2(0.0);
    if (film > 0.0 && away < 60.0 && mirror > 0.0) {
        vec2 spot = (q - at.toward * at.drag * 0.8) / 2.9;
        float e = 0.02;
        float here = textureGrad(foam_map, spot, gx / 2.9, gy / 2.9).a;
        ripple = vec2(textureGrad(foam_map, spot + vec2(e, 0.0), gx / 2.9, gy / 2.9).a - here,
                      textureGrad(foam_map, spot + vec2(0.0, e), gx / 2.9, gy / 2.9).a - here) * (0.55 * film * (1.0 - smoothstep(20.0, 60.0, away)));
    }
    // (la cuesta de verdad, sin las caras de la malla: con otra, y el sol bajo, la lamina salia negra)
    vec3 smooth_face = normalize(mix(face, normalize(vec3(-uphill.x, 1.0, -uphill.y)), 0.7) - vec3(ripple.x, 0.0, ripple.y));
    float keep = max(mirror, damp) * fade * (1.0 - foam);
    // (o hay lamina, y es un espejo, o la arena solo esta empapada: a medias, con el sol bajo, quemaba en blanco)
    float rough = mix(0.66, 0.09, smoothstep(0.45, 0.95, gloss));
    // (la espuma es mate y tapa la pelicula)
    out_normal = vec4(vec3(octahedral(smooth_face), rough) * keep + vec3(octahedral(vec3(0.0, 1.0, 0.0)), 0.8) * foam,
                      (1.0 - keep) * (1.0 - foam));
}

void main() {
    vec2 size = vec2(textureSize(g_depth, 0));
    float depth = texelFetch(g_depth, ivec2(gl_FragCoord.xy), 0).r;
    // (desde la camara: con la matriz inversa, lejos del origen el punto bailaba mas que un pixel y la normal salia a puntos)
    vec3 seen = offsetFromDepth(camera.view, camera.projection, gl_FragCoord.xy / size * 2.0 - 1.0, depth);
    vec3 p = camera.position.xyz + seen;
    vec3 across = dFdx(seen);
    vec3 along = dFdy(seen);
    if (depth >= 1.0) discard;
    float away = length(seen);
    vec3 n = cross(across, along);
    n = dot(n, n) > 1e-20 ? normalize(n) : vec3(0.0, 1.0, 0.0);
    if (dot(n, seen) > 0.0) n = -n;

    // --- La playa a la que llegan olas ---
    // Es arena si esta a la altura del suelo sin objetos (una roca o un poste sobresalen).
    float sand = 0.0;
    if (water.shore.y > 0.004 && water.shore.w > -0.5 && away < 320.0) {
        vec3 origin = water.bodies[int(water.shore.w + 0.5)].origin.xyz;
        float above = p.y - origin.y;
        if (above > -3.0 && above < 2.6 * water.shore.y + 0.4) {
            float ground = -waterDepthSmooth(p.xz, origin.y);
            vec2 uphill = bedUphill(p.xz);
            sand = soilFace(n, uphill, 0.75, 0.9) * (1.0 - smoothstep(0.14, 0.40, abs(above - ground)));
            if (kBeach && sand > 0.0) {
                wetSand(sand, p, n, uphill, above, ground, away, -seen.y / max(away, 1e-3), across.xz, along.xz);
                return;
            }
            // (una cala a la que no llegan: como cualquier otra orilla)
            if (sand > 0.0 && above > -0.3 * water.shore.y - 0.1) sand *= smoothstep(0.0, 0.5, shoreOpenAt(p.xz - origin.xz));
        }
    }
    if (kBeach || sand >= 1.0 || water.level.w < -0.5) discard;

    // --- Lo demas: rocas, muros y orillas sin olas ---
    // Hasta donde sube el agua: el oleaje y lo que trepa la ola de orilla.
    int body = int(water.level.w + 0.5);
    WaterBody b = water.bodies[body];
    int type = int(b.extent.z + 0.5);
    float rest = waterPlane(water.level, p.xz);
    float reach = 0.06 + b.waves.x * 0.9;
    if (type == 0) reach = 0.10 + 0.40 * water.ocean.y;
    if (shoreHere(body)) reach += 0.55 * water.shore.y;
    reach = clamp(reach, 0.05, 1.8);
    float h = p.y - rest;
    if (h > reach * 1.4 || h < -3.0 || away > 160.0) discard;

    // De ello, lo que es suelo. (De lejos la malla del terreno es mas basta que el mapa.)
    float ground = -waterDepthSmooth(p.xz, rest);
    vec2 uphill = bedUphill(p.xz);
    float slack = 0.25 + 0.005 * away;
    float soil = soilFace(n, uphill, 0.80, 0.93) * (1.0 - smoothstep(slack, 2.2 * slack, abs(h - ground)));

    // En lo llano el borde va en lenguas y se seca en un metro largo.
    vec2 q = p.xz - b.origin.xz;
    float lod = max(log2(max(length(across.xz), length(along.xz)) * 512.0 / 23.0), 3.5);
    float blot = textureLod(foam_map, q / 23.0, lod).a - 0.53;
    float grain = textureLod(foam_map, q.yx / 7.1, lod + 0.5).a - 0.53;

    float wet_soil = 0.0;
    if (soil > 0.0) {
        // En una cala cerrada el agua apenas sube: las olas de la playa no llegan (donde si, las pinta la otra pasada).
        float climb = reach;
        if (type == 0 && shoreHere(body)) climb = mix(0.10 + 0.20 * water.ocean.y, reach, smoothstep(0.35, 0.60, shoreOpenAt(q)));
        float mark = 0.62 * climb;
        float slope = max(length(uphill), 0.012);
        float uneven = clamp(mark / slope * 0.33, 0.25, 1.0);  // (en una franja estrecha, lenguas pequenas)
        float inside = (mark - ground) / slope + (blot * 6.0 + grain * 3.5) * uneven;  // m desde la marca hacia el agua
        wet_soil = smoothstep(-0.3, 1.2, inside) * mix(0.70, 1.0, smoothstep(0.5, 4.0, inside));
        // Con agua de verdad al lado: un llano a la altura del lago, lejos de el, sigue seco.
        float r = clamp(1.6 * max(ground, 0.0) / slope + 1.0, 1.0, 9.0) + (blot * 4.0 + grain * 2.0) * uneven;
        wet_soil *= smoothstep(-0.01, 0.05, waterAround(p.xz, rest, max(r, 0.6)));
        // (en la misma linea del agua, siempre)
        wet_soil = max(wet_soil, 1.0 - smoothstep(0.0, 0.6 * mark, ground));
        if (ground < 0.0) wet_soil = smoothstep(-3.0, -0.15, ground);
    }

    float wet_rock = 0.0;
    float flat_rock = smoothstep(0.80, 0.93, n.y);
    if (soil < 1.0) {
        // Que haya agua al lado: cuesta abajo, hasta la orilla, y alrededor (lo alto de
        // una piedra baja, que la ola pasa por encima).
        float steep = length(n.xz);
        vec2 down = steep > 0.02 ? n.xz / steep : vec2(0.0);
        float run = h > 0.0 ? min(h * max(n.y, 0.0) / max(steep, 0.02), 9.0) : 0.0;
        float water_near = waterBedFine(p.xz + down * (run + 0.35), rest).x;
        if (water_near <= 0.02) {
            float r = 0.45 + max(h, 0.0);
            water_near = max(max(waterBedFine(p.xz + vec2(r, 0.0), rest).x, waterBedFine(p.xz - vec2(r, 0.0), rest).x),
                             max(waterBedFine(p.xz + vec2(0.0, r), rest).x, waterBedFine(p.xz - vec2(0.0, r), rest).x));
        }
        if (water_near > 0.02) {
            // El borde, irregular: cada ola llega a un sitio distinto y la roca lo chupa.
            float ragged = waterNoise(p.xz * 1.3 + p.y * 0.7) * 0.6 + waterNoise(p.xz * 6.0 - p.y * 4.0) * 0.4;
            float top = reach * mix(0.45, 1.35, ragged);
            wet_rock = h > 0.0 ? 1.0 - smoothstep(top * 0.6, top, h) : smoothstep(-3.0, -0.15, h);
            // En lo llano (una losa) ese ruido recortaba islas.
            if (flat_rock > 0.0 && h > 0.0) {
                float slope = max(steep / max(n.y, 0.1), 0.012);
                float inside = (reach * 0.62 - h) / slope + blot * 6.0 + grain * 3.5;
                wet_rock = mix(wet_rock, smoothstep(-0.3, 1.2, inside) * mix(0.70, 1.0, smoothstep(0.5, 4.0, inside)), flat_rock);
            }
        }
    }
    float wet = mix(wet_rock, wet_soil, soil);
    float flat_ground = mix(flat_rock, 1.0, soil);
    wet *= (1.0 - smoothstep(110.0, 160.0, away)) * (1.0 - sand);
    if (wet < 0.01) discard;
    out_albedo = vec4(vec3(1.0 - mix(0.46, 0.27, flat_ground) * wet), 1.0);

    // El brillo es de la pelicula que queda al aire: bajo la superficie de este
    // instante la roca sigue oscura, pero mate (ahi quien refleja es el agua; con
    // el fondo liso se veia de cromo a traves de ella).
    float bare = mix(h, ground, soil) + rest - waterSurfaceHeightAt(b, body, p.xz, rest, water.time_count.x);  // m al aire
    float film = wet * smoothstep(-0.02, 0.03, bare);
    // (la arena se bebe la pelicula: solo brilla la que acaba de quedar al aire)
    film *= mix(1.0, 0.10 + 0.30 * (1.0 - smoothstep(0.0, 0.06, bare)), flat_ground);
    out_normal = vec4(1.0, 1.0, 1.0 - 0.62 * film, 1.0);
}
