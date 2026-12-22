// Perspectiva aerea (post-procesado, Luz fisica > aerial_perspective, en
// lights.fog_range.z): el aire de la Tierra entre la camara y lo que se mira.
// Rayleigh azula lo lejano y Mie lo blanquea; los dos con la densidad que baja
// con la altura, con los coeficientes de sky_lut.frag (Hillaire, EGSR 2020;
// la forma analitica de Hoffman y Preetham, GDC 2002).
//
// La luz que el aire dispersa hacia la camara es la del cielo hacia el
// horizonte en esa direccion: la de un rayo muy largo dentro de ese mismo aire.
// Asi lo lejano se funde con el horizonte que se ve detras (al atardecer, mas
// claro y calido hacia el sol por la fase de Mie que ya trae el cielo).
//
// Sin dependencias (todo por parametros): lo incluyen lighting.frag (lo
// opaco), water.frag y transparent_fog.glsl (vidrio y .crshader transparentes).

const vec3 kAerialRayleigh = vec3(5.802, 13.558, 33.1) * 1.0e-6;  // 1/m (sky_lut.frag, en metros)
// Aerosoles (Mie): 8 veces los del cielo de sky_lut.frag, que son los de un
// aire de alta montana (~200 km de visibilidad, espesor optico 0.005). Con 8,
// a densidad 1 el espesor optico es ~0.04 (aire continental limpio) y se ve a
// ~80 km; 2 = un dia normal (~40 km); 4 = calima (~20 km).
const float kAerialMie = 4.440e-6 * 8.0;                            // extincion de Mie, 1/m
const float kAerialRayleighScale = 8000.0;                          // m
const float kAerialMieScale = 1200.0;                               // m

// Media de exp(-altura / escala) en el tramo: la altura va en linea recta de
// h0 a h0 + dh. (1 - e^-x) / x estable cerca de 0; mirando hacia abajo desde
// muy alto (x muy negativo) se acota.
float aerialDensity(float h0, float dh, float scale) {
    float x = max(dh / scale, -30.0);
    float base = exp(-max(h0, 0.0) / scale);
    return abs(x) > 1.0e-3 ? base * (1.0 - exp(-x)) / x : base * (1.0 - 0.5 * x);
}

// Lo que deja pasar el aire (rgb) entre la camara, a `camera_height` m, y un
// punto a `distance_to_point` m en `ray_direction` (unitaria). `density` =
// lights.fog_range.z (0 = sin perspectiva aerea: 1).
vec3 aerialTransmittance(float camera_height, float distance_to_point, vec3 ray_direction, float density) {
    if (density <= 0.0 || distance_to_point <= 0.0) return vec3(1.0);
    float dh = ray_direction.y * distance_to_point;
    vec3 optical = kAerialRayleigh * aerialDensity(camera_height, dh, kAerialRayleighScale) +
                   vec3(kAerialMie * aerialDensity(camera_height, dh, kAerialMieScale));
    return exp(-optical * (distance_to_point * density));
}

// La direccion del cielo cuyo color tiene el aire: el horizonte en la misma
// direccion, algo por encima (por debajo el cielo pinta el suelo).
vec3 aerialSkyDirection(vec3 ray_direction) {
    vec2 across = ray_direction.xz;
    float len = length(across);
    across = len > 1.0e-5 ? across / len : vec2(1.0, 0.0);
    return normalize(vec3(across.x, 0.03, across.y));
}
