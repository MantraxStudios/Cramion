// El fuego y el humo reflejados (fire_reflect.frag: suelos pulidos o mojados y metales;
// water.frag: el agua). Los reflejos en pantalla solo ven superficies, y una llama no lo es:
// aqui se busca, por la imagen del fuego, en que punto de la pantalla lo cruza el rayo
// reflejado: donde el rayo esta tan lejos de la camara como el fuego que se ve alli.

// El punto del rayo (de `from`, con `along` = lo que ya se aleja) que esta a `reach` m de la
// camara, en la pantalla; z = a cuantos metros de `from`, w = 0 si no se ve.
vec4 fireMirrorPoint(vec4 clip_from, vec4 clip_ray, float along, float start2, float reach) {
    float inside = along * along - start2 + reach * reach;
    if (inside < 0.0) return vec4(0.0);
    // (Un espejo por detras del fuego: el rayo vuelve hacia la camara y lo cruza al acercarse.)
    float t = reach * reach >= start2 ? sqrt(inside) - along : -along - sqrt(inside);
    vec4 clip = clip_from + clip_ray * t;
    if (t <= 0.0 || clip.w <= 1.0e-3) return vec4(0.0);
    vec2 uv = clip.xy / clip.w * 0.5 + 0.5;
    return vec4(uv, t, all(greaterThan(uv, vec2(0.0))) && all(lessThan(uv, vec2(1.0))) ? 1.0 : 0.0);
}

// Lo que se ve en ese punto: x = donde empieza, y = a que distancia esta (m), z = cuanto tapa.
vec3 fireMirrorDepth(sampler2DArray map, vec2 uv) {
#ifdef FIRE_MIRROR_SOFT
    return textureLod(map, vec3(uv, 1.0), 0.0).xyz * vec3(1000.0, 1000.0, 1.0);
#else
    float opacity = 1.0 - textureLod(map, vec3(uv, 0.0), 0.0).a;
    return vec3(textureLod(map, vec3(uv, 1.0), 0.0).xy * 1000.0 / max(opacity, 1.0e-3), opacity);
#endif
}

// `from` + `ray` * m, con la camara en `eye` y su matriz sin jitter. `near_far` = entre que
// distancias de la camara hay fuego (m). `hit` = en que punto de la pantalla lo cruza y a
// cuantos metros. Devuelve cuanto fiarse (0 = no lo cruza). Lo que no se ve en pantalla no sale.
float fireMirror(sampler2DArray map, mat4 view_projection, vec3 eye, vec3 from, vec3 ray, vec2 near_far, out vec3 hit) {
    const int kTries = 7;
    hit = vec3(0.0);
    vec3 offset = from - eye;
    float along = dot(offset, ray);
    float start2 = dot(offset, offset);
    float first = max(near_far.x, 0.05);
    float last = near_far.y;
    if (last <= first) return 0.0;
    vec4 clip_from = view_projection * vec4(from, 1.0);
    vec4 clip_ray = view_projection * vec4(ray, 0.0);
    // Unas cuantas distancias: la que mas se parece a la de lo que se ve en su punto.
    float grow = pow(last / first, 1.0 / float(kTries - 1));
    float reach = first;
    float best = 1.0e9;
    float there = 0.0;
    for (int i = 0; i < kTries; ++i) {
        vec4 point = fireMirrorPoint(clip_from, clip_ray, along, start2, reach);
        if (point.w > 0.0) {
            vec3 seen = fireMirrorDepth(map, point.xy);
            if (seen.z > 0.004) {
                float off = abs(log(max(seen.y, 0.05) / reach));
                if (off < best) {
                    best = off;
                    there = seen.y;
                }
            }
        }
        reach *= grow;
    }
    if (best > 1.0e8) return 0.0;
    // De ahi a donde esta de verdad: mirar a esa distancia, y otra vez desde lo que se ve alli.
    float trust = 0.0;
    reach = there;
    for (int i = 0; i < 4; ++i) {
        vec4 point = fireMirrorPoint(clip_from, clip_ray, along, start2, reach);
        if (point.w == 0.0) break;
        vec3 seen = fireMirrorDepth(map, point.xy);
        // (Por encima o por un lado de la llama ya no hay nada.)
        if (seen.z <= 0.001) break;
        // Lo hondo que es lo que se ve alli: dentro de eso, vale.
        float thick = max(2.0 * (seen.y - seen.x), 0.06 * seen.y);
        float good = (1.0 - smoothstep(1.0, 3.0, abs(reach - seen.y) / thick)) * smoothstep(0.001, 0.008, seen.z);
        if (good >= trust) {
            trust = good;
            hit = point.xyz;
        }
        reach = mix(reach, seen.y, 0.75);
    }
    return trust;
}

// Se apaga hacia el borde de la pantalla.
float fireMirrorEdge(vec2 uv) {
    vec2 edge = min(uv, 1.0 - uv);
    return smoothstep(0.0, 0.08, min(edge.x, edge.y));
}

// La imagen guarda la llama como la ve una camara (fireFilm: cada canal se satura por su
// cuenta, hasta `top`). Un espejo que solo devuelve una `part` la satura menos: se deshace,
// se refleja y se vuelve a saturar. (Si no, el reflejo de una llama naranja sale amarillo.)
vec3 fireMirrored(vec3 light, vec3 part, float top) {
    vec3 whole = -top * log(1.0 - min(light / top, vec3(0.97)));
    return top * (1.0 - exp(-whole * part / top));
}
