// Sondas de reflexion colocadas (ReflectionProbeSet.h; las mismas cuentas
// que la CPU: placedProbeWeight, boxProjectedDirection, blendPlacedProbes,
// pickSinglePlacedProbe). Lo usan lighting_body.glsl, glass.frag y water.frag.
//
// Antes de incluirlo: `lights` con placed_info y placed[] (placed_probe_types.glsl)
// y uno de estos dos:
//   PLACED_PROBE_ARRAY   nombre del samplerCubeArray con los cubos (una capa
//                        por sonda: placed[i].params.x). Mezcla de 2 sondas.
//   PLACED_PROBE_SINGLE  nombre del samplerCube con la UNICA sonda del frame
//                        (modo compatible: sin imageCubeArray ni texturas
//                        libres; la CPU pone en placed[0] la que manda donde
//                        esta la camara). Una sonda, sin mezcla con otra.
//
// placedProbeReflection(p, r, lod): rgb ya por su peso, a = peso total (0..1);
// lo que falta lo pone la sonda de la camara o el cielo.

// Peso (0..1) de la sonda i en p: 0 fuera de su caja, 1 a mas de su fundido
// de todas las caras, lineal entre medias.
float placedProbeWeight(int i, vec3 p) {
    vec3 lo = p - lights.placed[i].box_min_blend.xyz;
    vec3 hi = lights.placed[i].box_max_priority.xyz - p;
    float inside = min(min(min(lo.x, lo.y), lo.z), min(min(hi.x, hi.y), hi.z));
    if (inside < 0.0) return 0.0;
    float blend = lights.placed[i].box_min_blend.w;
    return blend <= 1e-4 ? 1.0 : clamp(inside / blend, 0.0, 1.0);
}

// Proyeccion de caja (paralaje): el rayo que sale de p (dentro de la caja)
// choca con una de sus paredes; el cubo se lee desde donde se horneo hacia
// ese punto. Sin proyeccion, la direccion tal cual (como un cielo).
vec3 boxProjectedDirection(int i, vec3 p, vec3 r) {
    if (lights.placed[i].params.y < 0.5) return r;
    vec3 safe = vec3(abs(r.x) < 1e-6 ? (r.x < 0.0 ? -1e-6 : 1e-6) : r.x,
                     abs(r.y) < 1e-6 ? (r.y < 0.0 ? -1e-6 : 1e-6) : r.y,
                     abs(r.z) < 1e-6 ? (r.z < 0.0 ? -1e-6 : 1e-6) : r.z);
    vec3 far_plane = mix(lights.placed[i].box_min_blend.xyz, lights.placed[i].box_max_priority.xyz,
                         step(vec3(0.0), safe));
    vec3 t3 = (far_plane - p) / safe;
    float t = max(min(min(t3.x, t3.y), t3.z), 0.0);
    vec3 d = p + r * t - lights.placed[i].center_intensity.xyz;
    float len = length(d);
    return len > 1e-5 ? d / len : r;
}

#if defined(PLACED_PROBE_ARRAY)
vec3 placedProbeSample(int i, vec3 p, vec3 r, float lod) {
    vec3 d = boxProjectedDirection(i, p, r);
    return textureLod(PLACED_PROBE_ARRAY, vec4(d, lights.placed[i].params.x), lod).rgb *
           lights.placed[i].center_intensity.w;
}

// Manda la primera que pesa algo en el orden de la lista (la CPU la ordena
// por prioridad y, a igualdad, con la caja mas pequena delante), con el peso
// de su fundido; de las demas, la que mas pesa rellena lo que deja la
// primera. Asi una habitacion dentro de un edificio entra fundiendose en su
// borde.
vec4 placedProbeReflection(vec3 p, vec3 r, float lod) {
    int count = int(min(lights.placed_info.x, uint(kMaxPlacedProbes)));
    if (count == 0) return vec4(0.0);
    int first = -1;
    int second = -1;
    float w0 = 0.0;
    float w1 = 0.0;
    for (int i = 0; i < count; ++i) {
        float w = placedProbeWeight(i, p);
        if (w <= 0.0) continue;
        if (first < 0) {
            first = i;
            w0 = w;
            if (w >= 0.999) break;  // cubre del todo: no hace falta otra
        } else if (w > w1) {
            second = i;
            w1 = w;
        }
    }
    if (first < 0) return vec4(0.0);
    vec3 color = placedProbeSample(first, p, r, lod) * w0;
    float total = w0;
    if (second >= 0) {
        float w = min(w1, 1.0 - w0);
        if (w > 0.0) {
            color += placedProbeSample(second, p, r, lod) * w;
            total += w;
        }
    }
    return vec4(color, total);
}
#elif defined(PLACED_PROBE_SINGLE)
// Una sola sonda (placed[0]), con su fundido y su proyeccion de caja.
vec4 placedProbeReflection(vec3 p, vec3 r, float lod) {
    if (lights.placed_info.x == 0u) return vec4(0.0);
    float w = placedProbeWeight(0, p);
    if (w <= 0.0) return vec4(0.0);
    vec3 d = boxProjectedDirection(0, p, r);
    return vec4(textureLod(PLACED_PROBE_SINGLE, d, lod).rgb * lights.placed[0].center_intensity.w * w, w);
}
#else
vec4 placedProbeReflection(vec3 p, vec3 r, float lod) { return vec4(0.0); }
#endif
