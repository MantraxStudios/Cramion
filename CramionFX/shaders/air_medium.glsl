// Que hay en el aire de cada punto (volumetric_froxels.comp): la niebla por
// altura del post-procesado, rota en bancos y jirones, los volumenes de niebla
// (FogVolume) y el polvo. Y como dispersan la luz.
//
// Antes de incluirlo: `air` (AirVolumeBuffer), `fog_volumes`, `push` y
// `fog_noise` (fog_noise.comp: cuatro ruidos periodicos repartidos por igual
// entre 0 y 1).

// --- Fase: hacia donde sale la luz que choca con una gota ---
float henyeyGreenstein(float cosine, float g) {
    float g2 = g * g;
    return (1.0 - g2) / (4.0 * kPi * pow(max(1.0 + g2 - 2.0 * g * cosine, 1e-4), 1.5));
}

// Polvo: un lobulo hacia delante y algo de isotropa (kIsotropicMix).
float phaseFunction(float cosine) {
    return mix(henyeyGreenstein(cosine, push.params.y), 1.0 / (4.0 * kPi), kIsotropicMix);
}

// Niebla: las gotas (Mie) mandan casi toda la luz hacia delante y un poco
// hacia atras. Dos lobulos: el de delante, el del ajuste ("Hacia donde
// dispersa"), y uno ancho hacia atras que evita que de espaldas al sol se
// quede sin luz. `cosine` = 1 mirando hacia la luz.
const float kFogBackLobe = -0.3;
const float kFogBackWeight = 0.16;
float fogPhase(float cosine) {
    return mix(henyeyGreenstein(cosine, air.fog_color.w), henyeyGreenstein(cosine, kFogBackLobe), kFogBackWeight);
}

// --- Bancos ---

// Aire con niebla, en media, para un umbral (medido con el ruido de verdad:
// un polinomio de grado 3 con error menor del 1,5 %).
float coverageMean(float threshold) {
    return ((-0.9405 * threshold + 1.3519) * threshold - 1.4365) * threshold + 1.0015;
}

// Cuanta niebla hay en p respecto de la media de su altura (media 1: romperla
// no quita ni pone niebla). `rise` = altura sobre la base en alturas de caida
// (1 = donde queda el 37 %): abajo casi todo es banco y arriba solo quedan
// penachos sueltos, asi que el borde de arriba sale deshilachado. `amount` =
// cuanto se rompe (0 lisa, 1 bancos separados con aire limpio en medio).
float fogBanks(vec3 p, float rise, float amount) {
    if (amount <= 0.0) return 1.0;
    vec3 q = vec3(p.x, p.y * air.banks.w, p.z);
    vec4 large = textureLod(fog_noise, q * air.banks.y + air.noise_large.xyz, 0.0);
    vec4 fine = textureLod(fog_noise, q.zyx * air.banks.z + air.noise_fine.xyz + (large.b - 0.5) * 0.12, 0.0);
    float n = large.r * 0.62 + large.g * 0.16 + fine.r * 0.15 + fine.b * 0.07;
    n = 0.5 + 0.5 * tanh(4.6 * (n - 0.5));  // la suma, otra vez por igual
    float threshold = clamp(0.42 + 0.30 * rise, 0.10, 0.86);
    float cover = smoothstep(threshold - 0.22, threshold + 0.22, n);
    return mix(1.0, cover / coverageMean(threshold), amount);
}

// Lo mismo con una sola lectura, para mirar hacia el sol.
float fogBanksCoarse(vec3 p, float rise, float amount) {
    if (amount <= 0.0) return 1.0;
    vec3 q = vec3(p.x, p.y * air.banks.w, p.z);
    vec4 large = textureLod(fog_noise, q * air.banks.y + air.noise_large.xyz, 0.0);
    float n = 0.5 + 0.5 * tanh(4.0 * (large.r * 0.75 + large.g * 0.25 - 0.5));
    float threshold = clamp(0.42 + 0.30 * rise, 0.10, 0.86);
    return mix(1.0, smoothstep(threshold - 0.3, threshold + 0.3, n) / coverageMean(threshold), amount);
}

// Densidad media de la niebla a la altura de p (1/m): la formula de siempre.
float fogMean(float height) {
    return air.fog.x * exp(min(-(height - air.fog.z) * air.fog.y, 80.0));
}

// --- Polvo ---
// Densidad relativa del polvo (media 1): nubes suaves de ~1.5 m que arrastra
// una corriente de aire lenta.
float dust(vec3 p) {
    return 0.6 + 0.8 * textureLod(fog_noise, p * 0.175 + air.noise_dust.xyz, 0.0).r;
}

// Cuanto polvo hay a la distancia t de la camara (0..1): solo en el tramo
// [desde, hasta] del post-procesado, con cada borde fundido en un 10% del
// tramo (sin un plano de corte visible). Desde 0: sin borde cercano.
float dustWindow(float t) {
    float near_d = push.quality.z;
    float far_d = push.quality.w;
    float fade = max((far_d - near_d) * 0.1, 0.25);
    float w = 1.0 - smoothstep(far_d - fade, far_d, t);
    if (near_d > 0.0) w *= smoothstep(near_d, near_d + fade, t);
    return w;
}

// --- Volumenes de niebla (FogVolume) ---

// Densidad (1/m) del volumen `i` en p. `local` = p en sus ejes.
float fogVolumeDensity(int i, vec3 p, out vec3 local) {
    local = (fog_volumes.volumes[i].to_local * vec4(p, 1.0)).xyz;
    vec4 prm = fog_volumes.volumes[i].params;
    // 0 en el centro, 1 en el borde (caja: el eje mas cercano al borde).
    float edge = prm.x > 0.5 ? length(local) * 2.0 : max(abs(local.x), max(abs(local.y), abs(local.z))) * 2.0;
    if (edge >= 1.0) return 0.0;
    float w = clamp((1.0 - edge) / max(prm.y, 1e-3), 0.0, 1.0);
    w = w * w * (3.0 - 2.0 * w);
    if (prm.z > 0.0) {
        // El ruido se come el volumen desde fuera: en el centro solo lo aclara
        // a ratos y en el borde deja grumos sueltos (una nube puesta a mano no
        // puede acabar en una elipse limpia).
        vec4 a = textureLod(fog_noise, p * prm.w + fog_volumes.volumes[i].noise_offset.xyz, 0.0);
        vec4 b = textureLod(fog_noise, p.zyx * (prm.w * 3.0) + fog_volumes.volumes[i].noise_offset.zyx * 3.0 +
                                           (a.b - 0.5) * 0.12, 0.0);
        // (Las crestas del ruido, del reves: surcos entre bolas.)
        float n = 0.5 + 0.5 * tanh(4.6 * (a.r * 0.48 + (1.0 - b.b) * 0.34 + b.r * 0.18 - 0.5));
        float least = 0.85 * (1.0 - w);
        w = mix(w, smoothstep(least, least + 0.35, n) * min(w * 3.0, 1.0) * 1.3, prm.z);
    }
    // Mas abajo que arriba: 0 = igual en toda la altura, 1 = casi todo abajo.
    float fade = fog_volumes.volumes[i].shape.x;
    if (fade > 0.0) w *= exp(-4.5 * fade * clamp(local.y + 0.5, 0.0, 1.0));
    return fog_volumes.volumes[i].color_density.a * w;
}

// Metros de volumen que quedan entre `local` y el borde yendo hacia el sol
// (`dir` = direccion del sol en los ejes del volumen, por metro).
float fogVolumeExit(int i, vec3 local, vec3 dir) {
    if (fog_volumes.volumes[i].params.x > 0.5) {
        float a = dot(dir, dir);
        float b = dot(local, dir);
        float c = dot(local, local) - 0.25;
        return (-b + sqrt(max(b * b - a * c, 0.0))) / max(a, 1e-8);
    }
    vec3 safe = mix(vec3(1e-6), dir, greaterThan(abs(dir), vec3(1e-6)));
    vec3 exits = (0.5 * sign(safe) - local) / safe;
    return max(min(exits.x, min(exits.y, exits.z)), 0.0);
}
