#version 450
#extension GL_GOOGLE_include_directive : require

// Agua: la malla a su sitio en el mundo, desplazada por el oleaje.
//   Oceano: clipmap centrado en la camara (instancia = nivel; cada nivel con
//           el doble de separacion que el anterior), oleaje FFT.
//   Lago:   la misma malla, recogida en el borde de su rectangulo (cerca de la
//           camara, celdas de 10 cm: las ondas pequenas tambien tienen forma),
//           Gerstner.
//   Rio:    la cinta que llega hecha de la CPU, Gerstner suave.
// El fondo manda: cada ola se achica con la hondura que tiene debajo y muere
// en la orilla. Cerca de la playa, las olas de orilla (water_shore.glsl): se
// levantan, vuelcan y suben por la arena; los vertices se juntan alrededor de
// cada cresta, que es donde hace falta forma.

layout(set = 0, binding = 0) uniform CameraBuffer {
    mat4 view;
    mat4 projection;
    mat4 view_projection;
    mat4 inverse_view_projection;
    vec4 position;
} camera;

#include "water_common.glsl"

layout(location = 0) in vec3 in_position;
layout(location = 1) in vec2 in_uv;
layout(location = 2) in vec2 in_flow;
layout(location = 3) in vec3 in_slope;  // rio: desnivel, agua blanca, curva

layout(location = 0) out vec3 v_world_position;
layout(location = 1) out vec3 v_normal;
layout(location = 2) out vec2 v_uv;
layout(location = 2, component = 2) out vec2 v_flow;
layout(location = 3) out vec4 v_wave_look;  // olas de orilla: rodillo, red de espuma, cresta, m que el agua la ha llevado
layout(location = 4) out vec2 v_grid;       // xz sin olas, relativo al agua (ruido que no se estira)
layout(location = 4, component = 2) out vec2 v_cell;  // y antes de juntar los vertices (el hueco del nivel interior)
layout(location = 5) out float v_jacobian;  // < 1: crestas que rompen (espuma)
layout(location = 5, component = 1) out float v_height;  // sobre el nivel del agua (sin las olas de orilla)
layout(location = 5, component = 2) out float v_slope;   // rio: desnivel
layout(location = 6) out vec4 v_wave_form;  // olas de orilla: altura, cuanto sube y cuanto se estira por metro, m que le faltan a la cresta
layout(location = 7) flat out vec4 v_hole;  // xy = centro del nivel interior, z = medio lado (0 = no hay)
layout(location = 8) out vec4 v_wave_size;  // ... altura y ancho de la cara de delante de esa cresta, s que lleva rota
layout(location = 9) out vec2 v_bed;        // x = nivel en reposo (y del mundo), y = hondura suave (m)
layout(location = 9, component = 2) out vec2 v_river;  // rio: x = agua blanca (0..1), y = hacia que orilla empuja la curva (-1..1)
layout(location = 10) flat out vec4 v_wave_seed;  // ... y su azar: el de la cresta mas cercana (xy) y el de la espuma (z); w = m que la ha llevado
layout(location = 11) out vec4 v_shore;     // olas de orilla: llegada, hondura, pendiente, mar abierto (0 = no hay)
layout(location = 12) out vec4 v_shore_way; // y a que punto de la orilla van (xy) y hacia donde (zw)
layout(location = 13) out vec3 v_before;    // donde estaba esta agua en el cuadro anterior (vectores de movimiento)

// Fuera de la vista de la camara por mas de `r` metros.
bool outOfSight(vec3 p, float r) {
    mat4 rows = transpose(camera.view_projection);
    vec4 at = vec4(p, 1.0);
    for (int i = 0; i < 4; ++i) {
        vec4 plane = rows[3] + rows[i >> 1] * ((i & 1) == 0 ? 1.0 : -1.0);
        if (dot(plane, at) < -r * length(plane.xyz)) return true;
    }
    return false;
}

void main() {
    WaterBody b = water.bodies[push.body];
    float t = water.time_count.x;

    vec3 base;
    v_hole = vec4(0.0);
    float spacing = 1.0;
    if (push.mesh < 2u) {
        // Clipmap: el nivel `level` va pegado a una rejilla del doble de su
        // separacion (asi el siguiente nivel encaja); en su borde exterior los
        // vertices impares se funden con los pares (la malla del siguiente
        // nivel, sin grietas ni saltos).
        bool lake = push.mesh == 0u;
        int levels = lake ? int(push.levels) : int(water.ocean.z);
        int level = gl_InstanceIndex;
        float distance_out = 0.0;
        if (lake) {
            vec2 out_of = max(abs(lakeLocal(b, camera.position.xz)) - b.extent.xy, vec2(0.0));
            distance_out = length(out_of) * 0.5;
        }
        float s = oceanBaseSpacing(max(abs(camera.position.y - b.origin.y), distance_out)) * exp2(float(level));
        vec2 center = floor(camera.position.xz / (2.0 * s) + 0.5) * 2.0 * s;
        vec2 grid = in_position.xz;
        float r = max(abs(grid.x), abs(grid.y)) / 64.0;
        float morph = level < levels - 1 ? clamp((r - 0.72) / 0.2, 0.0, 1.0) : 0.0;
        vec2 odd = grid - 2.0 * floor(grid * 0.5);
        vec2 xz = center + (grid - odd * morph) * s;
        spacing = s * (1.0 + morph);
        if (level == levels - 1 && r > 0.999) {
            // Falda: el borde del ultimo nivel hasta el horizonte.
            xz = center + grid * s * 40.0;
            spacing = s * 4096.0;
        }
        if (lake) {
            // Lo que cae fuera se recoge en el borde del rectangulo.
            vec2 local = clamp(lakeLocal(b, xz), -b.extent.xy, b.extent.xy);
            float c = cos(b.origin.w);
            float si = sin(b.origin.w);
            xz = b.origin.xz + vec2(c * local.x + si * local.y, -si * local.x + c * local.y);
        }
        base = vec3(xz.x, b.origin.y, xz.y);
        if (level > 0) {
            float inner = s * 0.5;
            vec2 inner_center = floor(camera.position.xz / (2.0 * inner) + 0.5) * 2.0 * inner;
            v_hole = vec4(inner_center, 64.0 * inner, 0.0);
        }
    } else {
        base = in_position;
    }

    vec3 normal = vec3(0.0, 1.0, 0.0);
    float jacobian = 1.0;
    vec3 offset;
    vec2 p = base.xz - b.origin.xz;  // relativo al origen: no salta cuando el mundo se desplaza (origen flotante)
    v_cell = p;
    v_shore = vec4(0.0, 60.0, 0.05, 0.0);
    v_shore_way = vec4(p, 1.0, 0.0);
    v_wave_form = vec4(0.0, 0.0, 1.0, 1000.0);
    v_wave_look = vec4(0.0);
    v_wave_size = vec4(0.0, 1.0, 0.0, 0.0);
    v_wave_seed = vec4(0.0);
    if (push.mesh < 2u) {
        // Lo que ya cubre el nivel de dentro (water.frag lo descarta) no se calcula ni se pinta: cerca de la camara habia
        // hasta nueve mallas una encima de otra. Menos dos celdas junto al borde: ahi los triangulos lo cruzan.
        // Y lo que queda fuera de la vista, tampoco: la malla rodea a la camara. (Con de sobra para lo que mueve una ola
        // y para los triangulos que entran por el borde.)
        vec2 inside = abs(base.xz - v_hole.xy);
        float moved = 2.0 + 3.0 * (push.mesh == 1u ? water.ocean.y : b.waves.x) + 3.0 * water.shore.y;
        if ((v_hole.z > 0.0 && max(inside.x, inside.y) < v_hole.z - 2.5 * spacing) || outOfSight(base, 3.0 * spacing + moved)) {
            v_world_position = base;
            v_before = base;
            v_normal = vec3(0.0, 1.0, 0.0);
            v_uv = in_uv;
            v_flow = in_flow;
            v_grid = p;
            v_jacobian = 1.0;
            v_height = 0.0;
            v_slope = 0.0;
            v_river = vec2(0.0);
            v_bed = vec2(base.y, kDeepWater);
            gl_Position = vec4(uintBitsToFloat(0x7FC00000u));  // (NaN: la tarjeta tira el triangulo)
            return;
        }
    }
    bool surf = false;
    ShoreSea sea;
    ShoreSite site;
    if (push.mesh < 2u && shoreHere(int(push.body))) {
        sea = shoreSea(t, 1.0, 0.0);
        site = shoreSiteAt(p);
        surf = site.open > 0.0;
        float gather = surf && push.mesh == 1u ? shoreGather(sea, site) : 0.0;
        if (gather != 0.0) {
            p += site.toward * gather;
            base.xz = p + b.origin.xz;
            site = shoreSiteAt(p);
        }
    }
    float depth = push.mesh == 2u ? kDeepWater : waterDepthSmooth(base.xz, base.y);
    bool fft = push.mesh == 1u && oceanAvailable();
    float dt = water.time_count.w;
    vec3 moved_by = vec3(0.0);  // lo que se ha movido desde el cuadro anterior
    if (fft) {
        // Con la camara a ras, la misma cuenta exacta que lensAbove.
        offset = water.lens.y > 0.5 && spacing < 0.25 ? oceanDisplacementExact(p, spacing, oceanShoal(depth))
                                                      : oceanDisplacementAt(p, spacing, oceanShoal(depth)).xyz;
        // (Las dos con el mismo filtro: la cuenta exacta contra la otra daba un temblor de centimetros.)
        if (dt > 0.0) moved_by = oceanDisplacementAt(p, spacing, oceanShoal(depth)).xyz - oceanDisplacementBefore(p, spacing, oceanShoal(depth));
    } else {
        float distance_to_camera = length(camera.position.xz - base.xz);
        offset = gerstnerWaves(b, p, t, max(distance_to_camera, 1.0), depth, normal, jacobian);
        if (dt > 0.0) {
            vec3 other_normal;
            float other_jacobian;
            moved_by = offset - gerstnerWaves(b, p, t - dt, max(distance_to_camera, 1.0), depth, other_normal, other_jacobian);
        }
    }
    v_height = offset.y;
    if (surf) {
        sea.grain = (push.mesh == 1u ? 0.2 : 0.6) * spacing;
        ShoreWave wave = shoreWave(sea, site);
        float rise = wave.height;
        float up = -site.depth;
        if (shoreWashHere(sea, up)) {
            // La lamina que sube por la arena, pegada al suelo de verdad (el del mapa de llegada es suave).
            float over = shoreSheetAt(p).over;
            if (over <= -0.045 && up > 0.0 && site.slope < 0.45 && water.ocean.w < 1.5) {
                // Seco, pero con agua en el vertice de al lado: tambien a ras de la arena, y water.frag corta la malla por donde
                // acaba la lamina. (Si se hundia aqui, el borde lo cortaban los triangulos y salia en dientes.)
                if (shoreSheetAt(p - site.toward * 1.5 * spacing).over > 0.0) over = 0.03;
            }
            if (over > -0.045) rise = max(rise, up + over + clamp(-waterBedFine(base.xz, base.y).x - up, -0.25, 0.12));
        }
        offset.xz += site.toward * wave.push;
        offset.y += rise;
        if (wave.roller > 0.01) {
            // El rodillo es agua revuelta: bultos de un palmo.
            vec2 froth = shoreFroth(site, wave);
            float bump = 1.0 - textureLod(foam_map, froth / 17.0, max(log2(spacing * 30.0), 0.0)).g;
            float heap = 1.0 - textureLod(foam_map, froth.yx / 43.0 + 0.31, max(log2(spacing * 12.0), 0.0)).g;  // y montones de un metro
            float tuft = 1.0 - textureLod(foam_map, froth.yx / 7.3 + 0.63, max(log2(spacing * 70.0), 0.0)).g;  // (de un palmo corto)
            // En una ola pequena, bultos pequenos: con los de un metro parecia una cuerda.
            float big = smoothstep(0.25, 1.0, wave.size);
            float lump = ((bump - 0.35) * mix(0.18, 0.42, big) + (heap - 0.40) * 0.55 * big + (tuft - 0.38) * mix(0.42, 0.20, big)) *
                         wave.roller * min(wave.size, 1.2);
            offset.y += max(lump, -0.45 * wave.height);
            offset.xz += site.toward * (lump * 0.6);
        }
        if (dt > 0.0) {
            // El agua blanca que rueda va con su cresta; lo demas sube, baja y va y viene en su sitio, con la red de espuma.
            ShoreSea sea_before = shoreSea(t - dt, 1.0, 0.0);
            sea_before.grain = sea.grain;
            ShoreWave was = shoreWave(sea_before, site);
            float reach = 14.0 * dt + 0.02;  // (mas que eso en un cuadro: es otra ola)
            float advance = was.ahead - wave.ahead;
            // Su dibujo (shoreFroth) avanza con ella, rueda y se mide por la cara: lo que se mueve por el suelo es lo que
            // cambia en este sitio entre lo que cambia por metro.
            float face = mix(-0.3, 1.0, smoothstep(-0.2, 0.3, wave.ahead / max(wave.front, 0.01)));
            float rolled = dot(shoreFroth(site, was) - shoreFroth(site, wave), site.toward) / max(1.0 - face * wave.rise, 0.6);
            bool same = advance > 0.0 && advance < reach && abs(rolled) < 2.0 * reach;
            rolled = same ? rolled : 0.0;
            advance = same ? advance : 0.0;
            float dragged = wave.drift - was.drift;
            dragged = wave.trail > 0.02 && abs(dragged) < reach && all(equal(was.seed, wave.seed)) ? dragged : 0.0;
            float rolling = smoothstep(0.15, 0.5, wave.roller) * (1.0 - smoothstep(0.30, 0.75, -wave.ahead / max(wave.size, 0.05)));
            moved_by.xz += site.toward * mix(clamp(wave.push - was.push, -reach, reach) + dragged, rolled, rolling);
            moved_by.y += mix(clamp(wave.height - was.height, -reach, reach), wave.rise * (rolled - advance), rolling);
        }
        v_shore = vec4(site.travel, site.depth, site.slope, site.open);
        // Unos trozos de la cresta llegan antes que otros: su cara mira algo de lado.
        vec2 way = site.toward;
        if (wave.size > 0.0) way += vec2(-way.y, way.x) * clamp(shoreAskew(sea, site), -0.7, 0.7);
        v_shore_way = vec4(site.foot, normalize(way));
        v_wave_form = vec4(wave.height, wave.rise, 1.0 + wave.stretch, wave.ahead);
        v_wave_look = vec4(wave.roller, wave.trail, wave.crest, wave.drift);
        v_wave_size = vec4(wave.size, wave.front, wave.age, 0.0);
        v_wave_seed = vec4(wave.own, wave.seed.x, wave.drift);
    }
    vec3 world = base + offset;
    // Ondas de lo que cae o se mueve por el agua. El rio (vertices cada metro
    // y medio) solo las lleva en la normal.
    if (push.mesh < 2u) world.y += rippleAt(world.xz, base.y, spacing).x;

    v_world_position = world;
    v_before = world - moved_by;
    v_normal = normal;
    v_uv = in_uv;
    v_flow = in_flow;
    v_grid = p;
    v_jacobian = jacobian;
    v_slope = in_slope.x;
    v_river = in_slope.yz;
    v_bed = vec2(base.y, min(depth, kDeepWater));
    gl_Position = camera.view_projection * vec4(world, 1.0);
    // Donde un rio se pisa con otro tramo o llega al mar, un poco por delante: el que se funde es este (ni se cortan los dos
    // planos ni asoman por el las crestas del mar). Lo que lo tapa se mira aparte, en water.frag.
    float ahead_of = 0.0;
    if (push.mesh == 2u) {
        if ((in_uv.y < b.extent.x + 3.0 || in_uv.y > b.extent.w - b.extent.y - 3.0) && b.extent.x + b.extent.y > 0.5) ahead_of = 0.25;
        float above = lowerWater(int(push.body), base.y, base.xz).x;
        ahead_of = max(ahead_of, (0.5 + water.ocean.y) * (1.0 - smoothstep(1.0, 2.0, above / (1.0 + water.ocean.y))));
    }
    if (ahead_of > 0.0) {
        vec3 back = camera.position.xyz - world;
        vec4 nearer = camera.view_projection * vec4(world + back * min(ahead_of / max(length(back), 1e-3), 0.3), 1.0);
        gl_Position.z = nearer.z / max(nearer.w, 1e-4) * gl_Position.w;
    }
}
