// Dibuja un volumen: un rayo por texel (o uno de cada cuatro, como las nubes) de
// la imagen a media resolucion, de cerca a lejos entre los volumenes que se cruzan.
// Los ladrillos vacios se saltan; en los demas se suma la luz de la llama, la del
// sol que rebota en el humo, la del cielo y el resplandor (fire_light.comp).
//
// Con FIRE_ZONE, un incendio (fire_zone_trace.comp): su humo va en su rejilla, y sus
// llamas, mucho mas pequenas que una celda, salen de la "alfombra": una simulacion de un
// trozo de suelo ardiendo que se repite, cada trozo en otro sitio y con otro giro, donde
// el mapa del incendio dice que arde.

#include "fire_volume.glsl"
#include "fire_density.glsl"
#include "fire_depth.glsl"

// Tres capas: 0 rgb = luz, a = lo que deja ver; 1 como las nubes (cloud_layer.glsl:
// donde empieza y a que distancia esta, por su opacidad, en km; hasta donde llega el
// rayo; cuadros); 2 xy = movimiento en pantalla por su peso, z = peso.
layout(set = 1, binding = 11, rgba16f) uniform image2DArray traced_image;

#ifdef FIRE_ZONE
layout(set = 2, binding = 2) uniform sampler3D carpet_center;
layout(set = 2, binding = 6) uniform sampler3D carpet_scalars;

// La llama del incendio a `above` m del suelo: r = temperatura, g = hollin, b = vida.
// `speed` = hacia donde va.
vec4 zoneFlame(FireVolumeGpu v, FireVolumeGpu c, vec3 world, float above, out vec3 speed) {
    speed = vec3(0.0);
    float tall = v.zone.w;
    vec2 base = world.xz - v.source_size.zw * above;  // de donde sale (el viento la tumba)
    float heat = fireZoneAt(v, base).g;
    if (heat < 0.02) return vec4(0.0);
    float k = tall * c.flow.z;  // cuanto mas grande que la de la alfombra
    vec2 tile = base / (c.box_size.xz * k * 0.72);  // (algo mas estrechas que altas)
    vec3 rough = textureLod(fire_noise, vec3(tile * 0.37, 0.31), 0.0).gba - 0.715;
    // Trozos con el borde torcido; hacia el, la llama se consume: no se ve el corte.
    vec2 bent = tile * 1.35 + rough.xy * 0.9;
    vec2 id = floor(bent);
    vec2 f = bent - id;
    float edge = min(min(f.x, 1.0 - f.x), min(f.y, 1.0 - f.y));
    vec4 r = fract(sin(vec4(dot(id, vec2(127.1, 311.7)), dot(id, vec2(269.5, 183.3)), dot(id, vec2(419.2, 371.9)), dot(id, vec2(73.7, 233.1)))) * 43758.5453);
    vec2 p = r.z > 0.5 ? tile.yx : tile;
    p = p * vec2(r.w > 0.5 ? 1.0 : -1.0, fract(r.w * 2.0) > 0.5 ? 1.0 : -1.0) + r.xy;
    // Mas alta donde mas arde, y no todas igual.
    float grow = (0.40 + 0.60 * heat) * clamp(0.95 + 1.6 * rough.z, 0.55, 1.35);
    vec3 at = vec3(p.x, clamp(above / (tall * grow * c.flow.z * c.box_size.y), 0.5 / float(2 * c.grid.y), 1.0), p.y);
    if (at.y >= 0.98) return vec4(0.0);
    vec4 flame = textureLod(carpet_scalars, at, 0.0);
    flame.b = max(flame.b - 0.45 * (1.0 - heat) - 0.45 * (1.0 - smoothstep(0.0, 0.11, edge)), 0.0);
    if (flame.b > 0.0) {
        float rise = max(textureLod(carpet_center, at, 0.0).y, 0.0) * grow;
        speed = vec3(v.source_size.z * rise, rise, v.source_size.w * rise);
    }
    return flame;
}
#endif

// Lo que lleva sumado el rayo y lo que habia en la ultima muestra.
struct FireMarch {
    float t;          // donde estaba (m)
    float k;          // extincion (1/m)
    vec3 source;      // luz que sale hacia la camara, del humo
    vec3 hot;         // ... y de la llama (aparte: fireFilm)
    vec4 carry;       // hacia donde va la llama, por lo que tapa
    vec3 light;
    vec3 fire_light;
    vec4 carried;
    float seen;
    float front;
    float mean;
    float weight;
};

// De la ultima muestra a esta: entre las dos todo va en rampa. Con un valor por paso, el
// borde dependeria de donde cae la primera y saldria con grano.
void fireSpan(inout FireMarch m, float t, float k, vec3 source, vec3 hot, vec4 carry) {
    float d = max(t - m.t, 0.0);
    float middle = 0.5 * (m.k + k);
    float through = exp(-middle * d);
    if (middle > 0.0) {
        float part = m.seen * (1.0 - through);
        float each = 0.5 * part / middle;
        m.light += each * (m.source + source);
        m.fire_light += each * (m.hot + hot);
        m.carried += each * (m.carry + carry);
        m.mean += part * mix(m.t, t, 0.5 + 0.1667 * (k - m.k) / (k + m.k));
        m.weight += part;
        if (m.front < 0.0 && m.weight > 0.015) m.front = m.t;
        m.seen *= through;
    }
    m.t = t;
    m.k = k;
    m.source = source;
    m.hot = hot;
    m.carry = carry;
}

void main() {
    if (any(greaterThanEqual(ivec2(gl_GlobalInvocationID.xy), push.rect.zw))) return;
    ivec2 cell = push.rect.xy + ivec2(gl_GlobalInvocationID.xy);
    if (any(greaterThanEqual(cell, ivec2(fire.sizes.xy)))) return;
    ivec2 texel = fireTexel(cell);
    vec2 uv = (vec2(texel) + 0.5) / fire.sizes.zw;
    if (push.info.y == 1) {
        // El primero deja el sitio limpio, con lo que se ve detras.
        imageStore(traced_image, ivec3(cell, 0), vec4(0.0, 0.0, 0.0, 1.0));
        imageStore(traced_image, ivec3(cell, 1), vec4(0.0, 0.0, min(sceneLimit(uv) * 0.001, 6.5e4), 1.0));
        imageStore(traced_image, ivec3(cell, 2), vec4(0.0));
        return;
    }
    FireVolumeGpu v = FIRE_VOLUME;
    vec4 before = imageLoad(traced_image, ivec3(cell, 0));
    if (before.a < 0.01) return;
    vec4 info = imageLoad(traced_image, ivec3(cell, 1));
    float limit = info.z * 1000.0;

    vec2 noise = texelFetch(blue_noise, cell & (textureSize(blue_noise, 0) - 1), 0).rg;
    noise = fract(noise + fire.sun.w * vec2(0.61803399, 0.75487767));
    vec2 sub = fireAim();
    vec3 direction = normalize(viewOffset(uv + sub / fire.sizes.zw, 0.5));

    // Entrada y salida de la caja.
    vec3 inverse_direction = 1.0 / (direction + vec3(lessThan(abs(direction), vec3(1.0e-6))) * 1.0e-6);
    vec3 a = (v.box_min.xyz - camera.position.xyz) * inverse_direction;
    vec3 b = (v.box_min.xyz + v.box_size.xyz - camera.position.xyz) * inverse_direction;
    vec3 near_side = min(a, b);
    vec3 far_side = max(a, b);
    float enter = max(max(near_side.x, near_side.y), max(near_side.z, 0.02));
    float leave = min(min(far_side.x, far_side.y), min(far_side.z, limit));
    if (leave <= enter) return;

    float h = v.box_min.w;
    float fine = 0.5 * h;
    vec3 size = vec3(v.grid.xyz);
    vec3 origin = (camera.position.xyz - v.box_min.xyz) / h;  // en celdas de velocidad
    vec3 advance = direction / h;
    // Un paso por celda fina; de lejos, no mas fino que un texel.
    float texel_size = 2.0 / (abs(camera.projection[1][1]) * fire.sizes.w);
    float stride = max(max(fine * v.fade.w, enter * texel_size), (leave - enter) / fire.options.x);

    FireNoisePhase phase = firePhases(v, push.step.y, v.detail.w);
    FireNoisePhase folds = firePhases(v, push.step.y, v.tongues.w);
    float cosine = dot(direction, fire.to_sun.xyz);
    float carve = v.detail.x;
    bool wrinkles = v.detail.z > 0.0 && v.tongues.z > 0.0;
    float thin = 0.04 / size.x;  // un humo que en toda la caja tapa menos del 4 % va sin bultos
    vec3 albedo = v.smoke.rgb;

#ifdef FIRE_ZONE
    FireVolumeGpu c = volumes[max(v.extra.w, 0)];
    bool carpet = v.extra.w >= 0;
    float flame_top = 1.7 * v.zone.w;
    // En las llamas, un paso por cada celda fina de la alfombra.
    float scale = v.zone.w * c.flow.z;
    float flame_stride = max(0.55 * c.box_min.w * scale, enter * texel_size);
    stride = max(ceil(stride / flame_stride), 1.0) * flame_stride;
    folds = firePhases(v, push.step.y, c.tongues.w * sqrt(scale));
    wrinkles = v.tongues.z > 0.0;
    int inside = 0;
#endif

    FireMarch m;
    m.t = enter;
    m.k = 0.0;
    m.source = vec3(0.0);
    m.hot = vec3(0.0);
    m.carry = vec4(0.0);
    m.light = vec3(0.0);
    m.fire_light = vec3(0.0);
    m.carried = vec4(0.0);
    m.seen = 1.0;
    m.front = -1.0;
    m.mean = 0.0;
    m.weight = 0.0;
#ifdef FIRE_ZONE
    float t = enter + flame_stride * noise.x;
#else
    float t = enter + stride * noise.x;
#endif
    ivec3 bricks = (v.grid.xyz + 3) / 4;
    float tight = 1.0;     // en lo espeso, pasos mas cortos
    float seen_to = enter;  // (hasta donde ya se ha mirado: no se vuelve atras dos veces)
    for (int i = 0; i < 512 && t < leave; ++i) {
        vec3 g = origin + advance * t;
        ivec3 brick = clamp(ivec3(floor(g * 0.25)), ivec3(0), bricks - 1);
        vec2 found = texelFetch(bricks_in, brick, 0).rg;
        if (found.x + found.y <= 0.0) {
            // Hasta el borde del ladrillo, sin salirse de la cuadricula de pasos.
            vec3 wall = (vec3(brick) + step(vec3(0.0), advance)) * 4.0;
            vec3 to_wall = (wall - origin) * inverse_direction * h;
            float out_at = min(to_wall.x, min(to_wall.y, to_wall.z));
            if (m.k > 0.0) fireSpan(m, t, 0.0, vec3(0.0), vec3(0.0), vec4(0.0));
            m.t = max(out_at, t);
#ifdef FIRE_ZONE
            t += max(ceil((out_at - t) / flame_stride), 1.0) * flame_stride;
#else
            t += max(ceil((out_at - t) / stride), 1.0) * stride;
#endif
            tight = 1.0;
            continue;
        }
        vec3 world = camera.position.xyz + direction * t;
        vec3 speed = vec3(0.0);
        float pace = stride;
        // De muy cerca, cada celda ocupa muchos texeles y se verian escalones: cada muestra
        // va un poco a un lado, y entre todas la rejilla queda lisa.
        vec3 loose = g;
        float large = fine / (t * texel_size);
        if (large > 4.0) {
            vec3 dice = fract(noise.xyx * vec3(1.0, 1.0, 7.31) + float(i) * vec3(0.8191725, 0.6710436, 0.5497005));
            loose += (dice - 0.5) * (0.5 * smoothstep(4.0, 10.0, large));
        }
#ifdef FIRE_ZONE
        float above = 1.0e6;
        bool in_flames = false;
        if (found.y > 0.0 && carpet) {
            above = world.y - fireZoneGround(v, world.xz);
            in_flames = above < flame_top && above > -0.3;
            if (in_flames) {
                // (Un frente muy hondo: cada vez mas deprisa.)
                if (++inside > 72 && (inside & 15) == 0) flame_stride *= 1.35;
                pace = flame_stride;
            } else if (above > 0.0 && direction.y < 0.35) {
                // Al alejarse de ellas, a pasos mas largos; cada rayo los suyos, que si no
                // caen todos a la misma altura y se ven rayas.
                pace = clamp(0.8 * (above - flame_top), flame_stride, stride) * (0.7 + 0.6 * fract(noise.y + 0.61803399 * float(i)));
            }
        }
        vec4 here = vec4(0.0);
        float veil = 1.0;
        if (in_flames) {
            here = zoneFlame(v, c, world, max(above, 0.0), speed);
            here.g = 0.0;
            // El humo de la columna, por detras de las llamas: cerca del suelo se ve entre ellas.
            veil = smoothstep(0.05, 1.3, above / v.zone.w + 0.5 * fireNoise(world * v.tongues.x * 2.0));
        }
        vec3 drift = textureLod(center_in, clamp(g, vec3(0.5), size - 0.5) / size, 0.0).xyz;  // la del humo
        if (!in_flames) speed = drift;
        float hot_air = 0.0;
        if (veil > 0.0) {
            vec4 column = textureLod(scalars_in, clamp(loose * 2.0, vec3(0.5), size * 2.0 - 0.5) / (size * 2.0), 0.0);
            here.g = column.g * veil;
            hot_air = column.r;
        }
        if (!in_flames) here.r = hot_air;
#else
        if (carve > 0.0 || wrinkles) speed = textureLod(center_in, clamp(g, vec3(0.5), size - 0.5) / size, 0.0).xyz;
        vec3 drift = speed;
        vec4 here = textureLod(scalars_in, clamp(loose * 2.0, vec3(0.5), size * 2.0 - 0.5) / (size * 2.0), 0.0);
        float hot_air = here.r;
#endif
        float strands = 1.0;
        if (wrinkles && here.b > 0.0) {
            // Pliegues de la llama mas finos que la rejilla, estirados hacia arriba y
            // que suben con ella: mueven por donde pasa la lamina que brilla.
#ifdef FIRE_ZONE
            vec3 tiles = c.detail.z / scale * vec3(1.15, v.flow.y * 0.65, 1.15);
#else
            vec3 tiles = v.detail.z * vec3(1.15, v.flow.y * 0.65, 1.15);
#endif
            vec3 wa = textureLod(fire_noise, (world - speed * folds.seconds.x) * tiles + folds.offset_a, 0.0).gba;
            vec3 wb = textureLod(fire_noise, (world - speed * folds.seconds.y) * tiles + folds.offset_b, 0.0).gba;
            float keep = inversesqrt(max(dot(folds.weight, folds.weight), 0.25));
            float fold = (dot(wa * folds.weight.x + wb * folds.weight.y, vec3(0.5, 0.32, 0.18)) - 0.715) * keep;  // desviacion 0,1
            here.b = clamp(here.b + 1.35 * fold * v.tongues.z * smoothstep(0.0, 0.3, here.b), 0.0, 1.0);
            // Y el hollin que brilla va en hebras: entre ellas la llama es casi transparente.
            float strand = clamp(0.5 + 3.2 * fold, 0.0, 1.0);
            strands = mix(0.05, 2.5, strand * strand * (3.0 - 2.0 * strand));
        }
        float smoke = here.g;
        float kept = fireKept(v, g, size);
        smoke *= mix(1.0, kept, 0.5);
        float slope = 0.0;
        float crease = 1.0;
        float crack = 1.0;
        pace *= tight;
        if (carve > 0.0 && smoke * v.smoke.w * h > thin) {
            // (Las burbujas mas pequenas de las tres primeras, a mas de cuatro texeles: caben otras.)
            float near_by = smoothstep(3.0, 7.0, 0.0625 / (v.detail.y * t * texel_size));
            float billows = fireBillows(world, drift, phase, v.detail.y, near_by);
            float carved = fireCarve(smoke, billows, carve);
            // En las rendijas entre bultos entra menos luz de fuera y se ve mejor la de dentro.
            float puff = smoothstep(0.15, 0.85, billows);
            crease = mix(1.0, smoothstep(-0.25, 0.75, billows), 0.75 * carve);
            crack = mix(1.0, 1.9 - 1.6 * puff, carve);
            // El relieve: el mismo humo un poco mas cerca del sol.
            vec3 ahead = world + fire.to_sun.xyz * (0.9 * h);
            float other = textureLod(scalars_in, clamp((g + fire.to_sun.xyz * 0.9) * 2.0, vec3(0.5), size * 2.0 - 0.5) / (size * 2.0), 0.0).g * mix(1.0, kept, 0.5);
            other = fireCarve(other, fireBillows(ahead, drift, phase, v.detail.y, 0.0), carve);
            slope = (other - carved) * v.smoke.w * 0.9 * h;
            smoke = carved;
        }
        float smoke_extinction = smoke * kept * v.smoke.w;
        vec4 flame = fireFlame(v, here.b, here.r);
        flame.a *= v.fade.z * strands;
#ifdef FIRE_ZONE
        // Pegado al suelo aun es gas que apenas brilla.
        if (in_flames) flame.a *= mix(0.25, 1.0, smoothstep(0.0, 0.14, above / v.zone.w));
#endif
        float extinction = smoke_extinction + flame.a;
        // Entrar de golpe en lo espeso con un paso largo deja la orilla a saltos: se vuelve
        // al paso anterior y se sigue a pasos cortos.
        float wanted = clamp(0.6 / max(smoke_extinction * pace / tight, 1.0e-3), 0.34, 1.0);
        if (wanted < 0.7 * tight && t - pace > seen_to) {
            seen_to = t;
            t += pace * (wanted / tight - 1.0);
            tight = wanted;
            continue;
        }
        tight = t < seen_to ? min(tight, wanted) : min(wanted, tight * 1.5);
        vec3 source = vec3(0.0);
        vec3 burning = vec3(0.0);
        if (extinction > 1.0e-4) {
            vec4 lit = textureLod(light_in, clamp(2.0 * loose - g, vec3(0.5), size - 0.5) / size, 0.0);
            // (Lo calido es de la llama; lo demas, del cielo y de lo que haya cerca.)
            vec3 warm = max(lit.rgb - lit.b, 0.0);
            vec3 cool = lit.rgb - warm;
            float tau = max(lit.a + slope, 0.0);
            vec3 scattered = (fire.sun.rgb * fireSunScatter(albedo, cosine, tau, min(smoke_extinction * h, 2.0)) + cool * albedo) * crease;
            // El humo recien salido de la llama aun esta al rojo.
            float ember = v.heat.w * smoothstep(0.30, 0.85, hot_air);
#ifdef FIRE_ZONE
            ember *= exp(-max(above - v.zone.w, 0.0) / v.zone.w);
#endif
            vec3 hot = ember > 0.0 ? fireTint(v, fireBlackbody(mix(1000.0, 1700.0, hot_air))) * (v.flame.w * 0.35 * ember * crack) : vec3(0.0);
            source = smoke_extinction * scattered + flame.a * 0.15 * cool;
            burning = smoke_extinction * (hot + warm * albedo * (crease * crack)) + flame.a * (flame.rgb + 0.15 * warm);
        } else {
            extinction = 0.0;
        }
        fireSpan(m, t, extinction, source, burning, vec4(speed, 1.0) * flame.a);
        if (m.seen < 0.008) break;
        t += pace;
    }
    // Hasta la salida o hasta lo que haya delante.
    if (m.k > 0.0 && m.seen >= 0.008) fireSpan(m, min(leave, t), m.k, m.source, m.hot, m.carry);
    if (m.weight <= 1.0e-5) return;
    vec3 light = m.light + fireFilm(m.fire_light);
    float seen = m.seen < 0.012 ? 0.0 : m.seen;
    float weight = m.weight;
    float mean = m.mean / weight;
    float front = m.front < 0.0 ? max(mean - stride, 0.0) : m.front;

    // Como se mueve lo que se ha visto: la historia va con ello.
    vec3 middle = camera.position.xyz + direction * mean;
    vec3 speed = textureLod(center_in, clamp((middle - v.box_min.xyz) / h, vec3(0.5), size - 0.5) / size, 0.0).xyz;
#ifdef FIRE_ZONE
    if (m.carried.w > 0.0) speed = mix(speed, m.carried.xyz / m.carried.w, clamp(m.carried.w / weight, 0.0, 1.0));
#endif
    vec4 clip = camera.previous_view_projection * vec4(middle - speed * push.step.x, 1.0);
    vec2 moved = clip.w > 1.0e-4 ? uv + sub / fire.sizes.zw - (clip.xy / clip.w * 0.5 + 0.5) : vec2(0.0);

    // Lo de este volumen va detras de los anteriores.
    float opacity = 1.0 - seen;
    float part = before.a * opacity;
    float had = 1.0 - before.a;
    vec4 result = vec4(before.rgb + before.a * min(light, vec3(60000.0)), before.a * seen);
    float total = 1.0 - result.a;
    float first = had > 0.02 ? min(info.x / had, front * 0.001) : front * 0.001;
    info.x = first * total;
    info.y = info.y + part * mean * 0.001;
    imageStore(traced_image, ivec3(cell, 0), result);
    imageStore(traced_image, ivec3(cell, 1), info);
    imageStore(traced_image, ivec3(cell, 2), imageLoad(traced_image, ivec3(cell, 2)) + vec4(moved * part, part, 0.0));
}
