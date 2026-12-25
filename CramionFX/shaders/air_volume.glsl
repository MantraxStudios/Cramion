// Leer el volumen del aire (niebla, polvo y volumenes de niebla;
// volumetric_froxels.comp, AirVolume.h). Lo incluyen lighting.frag (lo opaco y
// el cielo) y transparent_fog_common.glsl (agua, vidrio, particulas, VFX y
// sprites): todos ven el mismo aire.
//
// El volumen son columnas de pantalla x rebanadas. El borde lejano de la
// rebanada k esta a alcance * ((k + 1) / rebanadas)^2 metros: finas cerca y
// mas gruesas lejos. Cada texel guarda lo acumulado desde la camara hasta ese
// borde: rgb = luz dispersada hacia la camara, a = transmitancia. Los dos
// ultimos planos son aparte:
//   fondo - 2: color del aire de mas alla del alcance en esa direccion (la
//              formula lejana, heightFog, lo multiplica por su cantidad)
//   fondo - 1: el rayo entero hasta el infinito, para el cielo

// Filtro B-spline cubico en pantalla (cuatro lecturas bilineales): las
// columnas son de unos 8 pixeles y con el lineal se veian rombos en el borde
// de los rayos de luz. No mezcla lo de delante con lo de detras de una
// silueta: cada pixel lee a su distancia.
struct AirTaps {
    vec4 uv;  // xy = las dos posiciones en x, zw = en y
    vec2 weight;  // peso de la segunda posicion en x y en y
};

AirTaps airTaps(vec2 uv, vec2 size) {
    vec2 p = uv * size - 0.5;
    vec2 i = floor(p);
    vec2 f = p - i;
    vec2 f2 = f * f;
    vec2 f3 = f2 * f;
    vec2 w0 = (1.0 - f) * (1.0 - f) * (1.0 - f) / 6.0;
    vec2 w1 = (4.0 - 6.0 * f2 + 3.0 * f3) / 6.0;
    vec2 w3 = f3 / 6.0;
    vec2 g0 = w0 + w1;
    vec2 g1 = 1.0 - g0;
    vec2 w2 = g1 - w3;
    vec2 h0 = i - 1.0 + w1 / g0 + 0.5;
    vec2 h1 = i + 1.0 + w3 / max(w2 + w3, vec2(1e-6)) + 0.5;
    AirTaps taps;
    taps.uv = vec4(h0.x, h1.x, h0.y, h1.y) / size.xxyy;
    taps.weight = g1;
    return taps;
}

vec4 airPlane(sampler3D air_map, AirTaps taps, float w) {
    vec4 a = mix(textureLod(air_map, vec3(taps.uv.xz, w), 0.0), textureLod(air_map, vec3(taps.uv.yz, w), 0.0), taps.weight.x);
    vec4 b = mix(textureLod(air_map, vec3(taps.uv.xw, w), 0.0), textureLod(air_map, vec3(taps.uv.yw, w), 0.0), taps.weight.x);
    return mix(a, b, taps.weight.y);
}

// El aire entre la camara y un punto a `t` metros por el pixel `uv`.
// `reach` = alcance del volumen (m), `slices` = rebanadas en uso.
vec4 airUntil(sampler3D air_map, vec2 uv, float t, float reach, float slices) {
    vec3 size = vec3(textureSize(air_map, 0));
    AirTaps taps = airTaps(uv, size.xy);
    float u = sqrt(clamp(t / reach, 0.0, 1.0)) * slices;  // en rebanadas: el borde lejano de k es k + 1
    // Antes del primer borde, desde "nada" (transmitancia 1) en linea recta.
    if (u < 1.0) {
        vec4 first = airPlane(air_map, taps, 0.5 / size.z);
        return mix(vec4(0.0, 0.0, 0.0, 1.0), first, u);
    }
    // En profundidad, cubico tambien pero solo dentro del volumen: con el
    // lineal el suelo mostraba una linea en cada borde de rebanada. En los
    // extremos (la primera y la ultima) lineal.
    float p = u - 1.0;
    float i = floor(p);
    float f = p - i;
    if (i < 1.0 || i > slices - 3.0) {
        return airPlane(air_map, taps, (min(p, slices - 1.0) + 0.5) / size.z);
    }
    float f2 = f * f;
    float f3 = f2 * f;
    float w0 = (1.0 - f) * (1.0 - f) * (1.0 - f) / 6.0;
    float w1 = (4.0 - 6.0 * f2 + 3.0 * f3) / 6.0;
    float g0 = w0 + w1;
    float g1 = 1.0 - g0;
    float w3 = f3 / 6.0;
    float z0 = i - 1.0 + w1 / g0 + 0.5;
    float z1 = i + 1.0 + w3 / g1 + 0.5;
    return mix(airPlane(air_map, taps, z0 / size.z), airPlane(air_map, taps, z1 / size.z), g1);
}

// Color del aire de mas alla del volumen.
vec3 airFar(sampler3D air_map, vec2 uv) {
    vec3 size = vec3(textureSize(air_map, 0));
    return airPlane(air_map, airTaps(uv, size.xy), (size.z - 1.5) / size.z).rgb;
}

// El aire hasta el infinito, delante del cielo.
vec4 airSky(sampler3D air_map, vec2 uv) {
    vec3 size = vec3(textureSize(air_map, 0));
    return airPlane(air_map, airTaps(uv, size.xy), (size.z - 0.5) / size.z);
}

// --- Las nubes (cloud_layer.glsl) ---
// Estan a media distancia: llevan delante el aire que hay hasta ellas, no el
// del pixel entero. Antes iban debajo de todo: una nube por encima de la niebla
// salia velada por la que tenia detras, con una raya donde acababa el mar.

// El aire hasta una nube a `t` m. `far_amount` = cuanta niebla por altura hay
// entre el alcance del volumen y ella (heightFog).
vec4 airBefore(sampler3D air_map, vec2 uv, float t, float reach, float slices, float far_amount) {
    vec4 air = airUntil(air_map, uv, min(t, reach), reach, slices);
    if (far_amount > 0.0) {
        air.rgb += airFar(air_map, uv) * (far_amount * air.a);
        air.a *= 1.0 - far_amount;
    }
    return air;
}

// Hacia arriba la niebla las tapa lo mismo que al cielo que las rodea
// (`fog_sky`, con la curva de volumetric_froxels.comp).
vec4 airOverhead(vec4 air, float direction_y, float fog_sky) {
    float part = mix(1.0, fog_sky, smoothstep(0.02, 0.26, direction_y));
    if (part > 0.999 || air.a > 0.999) return air;
    float kept = pow(max(air.a, 1.0e-5), part);
    return vec4(air.rgb * ((1.0 - kept) / (1.0 - air.a)), kept);
}
