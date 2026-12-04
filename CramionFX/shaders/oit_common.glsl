// Weighted blended OIT (McGuire y Bavoil 2013; Cramion 3.0, CVar render.Oit,
// OitPass.h): las particulas y los VFX de mezcla alfa se suman SIN ORDENAR en
// dos destinos y oit_composite.frag los compone sobre la imagen HDR. Los dos
// destinos llevan la MISMA mezcla (no hace falta independentBlend):
//   color ONE + ONE, alfa ZERO + ONE_MINUS_SRC_ALPHA
//   acumulado  RGBA16F, borrado a (0, 0, 0, 1):  rgb = sum(c a w), a = prod(1 - a) (lo que se ve de detras)
//   peso       R16F, borrado a 0:                r = sum(a w)
// El peso w (ecuacion 9 del articulo) favorece lo cercano y esta acotado para
// no desbordar el half float del acumulado. Nunca en el modo compatible.
// Antes de incluirlo: transparent_fog_common.glsl (el punto del fragmento).

float oitWeight(float distance_to_camera, float alpha) {
    float d = distance_to_camera / 200.0;
    return alpha * clamp(0.03 / (1e-5 + d * d * d * d), 1e-2, 30.0);
}

// `premultiplied` = el color ya por su opacidad (lo que sumaria la mezcla).
void oitOutputs(vec3 premultiplied, float alpha, out vec4 accum, out float weight) {
    float a = clamp(alpha, 0.0, 1.0);
    float distance_to_camera = length(transparentFogWorldPosition() - transparent_fog.camera.xyz);
    float w = oitWeight(distance_to_camera, a);
    accum = vec4(clamp(premultiplied, vec3(0.0), vec3(64.0)) * w, a);
    weight = a * w;
}
