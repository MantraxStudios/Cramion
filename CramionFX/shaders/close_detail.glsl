// Detalle de cerca (CloseDetail.h). Una textura se acaba cuando la camara se
// acerca: cada texel ocupa varios pixeles y entre texel y texel solo hay un
// degradado, asi que la superficie se ve borrosa aunque el mip sea el mas fino.
// Lo que falta se pone aqui:
//   - nitidez: los texeles que hay, con su contraste recuperado (el filtro
//     bilineal lo aplana);
//   - grano y relieve mas pequenos que un texel, de una imagen comun. Cuanto,
//     lo dice la propia textura (lo que cambia de un texel al siguiente) y la
//     rugosidad: una piedra recibe mucho; una pintura lisa, casi nada.
// Solo en los pixeles donde la textura se queda corta; con un texel o mas por
// pixel no se lee nada.
//
// El grano va pegado al objeto (su posicion sin animar, proyectada desde los
// tres ejes), no a las UV: donde la textura esta estirada, el grano no.
//
// Quien lo incluye tiene ya gbuffer_surface.glsl (weather). En el modo
// compatible no existe: es una textura mas en un set que ya va al limite.
#ifndef CRAMION_COMPAT
layout(set = 0, binding = 11) uniform sampler2D close_detail_map;

const float kCloseDetailTexels = 64.0;  // asset::kCloseDetailTexels
const float kCloseDetailSharpen = 0.75;
const float kCloseDetailGrain = 0.5;
const float kCloseDetailRelief = 0.45;

struct CloseDetail {
    float amount;  // 0 = la textura llega: no se hace nada
    vec3 slope;    // pendiente del relieve fino, en el mundo y sobre la superficie (desviacion 1)
    float height;  // su altura (desviacion 1)
    float wide;    // grano mas ancho (desviacion 1)
};

// Las dos medidas (menor y mayor) de la imagen de un circulo por la matriz de
// columnas `a` y `b`, dadas por sus productos.
vec2 closeDetailAxes(float aa, float bb, float ab) {
    float mean = 0.5 * (aa + bb);
    float spread = sqrt(max(0.25 * (aa - bb) * (aa - bb) + ab * ab, 0.0));
    return sqrt(max(vec2(mean - spread, mean + spread), vec2(0.0)));
}

// La imagen, sobre un plano del objeto. Entre dos tamanos seguidos (cada uno,
// el doble): el del texel cambia de unos triangulos a otros.
vec4 closeDetailPlane(vec2 p, vec2 dx, vec2 dy, float level, float blend) {
    float repeats = exp2(-level);
    vec4 smaller = textureGrad(close_detail_map, p * repeats, dx * repeats, dy * repeats);
    repeats *= 0.5;
    vec4 larger = textureGrad(close_detail_map, p * repeats + 0.37, dx * repeats, dy * repeats);
    // (La mezcla de dos ruidos distintos tiene menos contraste que cada uno.)
    return (mix(smaller, larger, blend) * 6.0 - 3.0) / sqrt((1.0 - blend) * (1.0 - blend) + blend * blend);
}

// `size`: los texeles de la textura mas fina del material. `p` es el punto en
// el objeto; `world_*`, lo mismo en el mundo; `n`, la normal de la malla.
CloseDetail closeDetail(vec2 size, vec2 uv_dx, vec2 uv_dy, vec3 p, vec3 p_dx, vec3 p_dy, vec3 world_dx, vec3 world_dy,
                        vec3 n, float strength) {
    CloseDetail d = CloseDetail(0.0, vec3(0.0), 0.0, 0.0);
    // Las texturas pequenas son paletas y dibujos hechos pixel a pixel: tal cual.
    strength *= weather.detail.x * smoothstep(192.0, 512.0, min(size.x, size.y));
    if (kSurfaceLite || strength <= 0.0) return d;

    // Cuantas octavas se queda corta: 0 = un texel por pixel de la pantalla, 1 =
    // cada texel ocupa dos pixeles, 2 = cuatro... En el eje en el que menos
    // texeles hay (x) y en el otro (y), contando el escalador (weather.detail.y,
    // el sesgo del sampler).
    vec2 tx = uv_dx * size;
    vec2 ty = uv_dy * size;
    vec2 shortage = -log2(max(closeDetailAxes(dot(tx, tx), dot(ty, ty), dot(tx, ty)), vec2(1e-7))) - weather.detail.y;
    // De mas de 32 aumentos no se encarga (una cara con todos los vertices en
    // el mismo texel, un color de paleta, da infinito).
    float amount = strength * smoothstep(-0.25, 1.25, shortage.x) * (1.0 - smoothstep(4.0, 5.0, shortage.y));
    float det = tx.x * ty.y - tx.y * ty.x;
    if (amount <= 0.0 || abs(det) < 1e-10) return d;

    // Lo que mide un texel en el objeto, en el sentido en el que mas hay.
    vec3 along_u = (p_dx * ty.y - p_dy * tx.y) / det;
    vec3 along_v = (p_dy * tx.x - p_dx * ty.x) / det;
    float texel = closeDetailAxes(dot(along_u, along_u), dot(along_v, along_v), dot(along_u, along_v)).x;
    vec3 local_facet = cross(p_dx, p_dy);
    vec3 world_facet = cross(world_dx, world_dy);
    float local_area = length(local_facet);
    float world_area = length(world_facet);
    if (texel <= 0.0 || local_area <= 0.0 || world_area <= 0.0) return d;
    float level = log2(texel * kCloseDetailTexels);
    float blend = fract(level);
    level = floor(level);

    // La normal de la malla, llevada al objeto: lo que se aparta de la cara,
    // en las derivadas de la posicion.
    float metres = sqrt(world_area / local_area);  // por unidad del objeto
    local_facet /= local_area;
    world_facet /= world_area;
    float up = dot(n, world_facet);
    vec3 lean = n - world_facet * up;
    float xx = dot(world_dx, world_dx);
    float yy = dot(world_dy, world_dy);
    float xy = dot(world_dx, world_dy);
    vec2 on = vec2(dot(lean, world_dx), dot(lean, world_dy));
    float gram = max(xx * yy - xy * xy, 1e-20);
    vec3 local_n = local_facet * up + (p_dx * (on.x * yy - on.y * xy) + p_dy * (on.y * xx - on.x * xy)) * (metres / gram);

    vec3 weights = pow(abs(local_n), vec3(6.0));
    weights = max(weights / max(weights.x + weights.y + weights.z, 1e-6) - 0.03, vec3(0.0));
    weights /= max(weights.x + weights.y + weights.z, 1e-6);
    vec3 slope = vec3(0.0);
    vec2 grain = vec2(0.0);
    if (weights.x > 0.0) {
        vec4 s = closeDetailPlane(p.yz, p_dx.yz, p_dy.yz, level, blend) * weights.x;
        slope.yz += s.xy;
        grain += s.zw;
    }
    if (weights.y > 0.0) {
        vec4 s = closeDetailPlane(p.zx + 0.21, p_dx.zx, p_dy.zx, level, blend) * weights.y;
        slope.zx += s.xy;
        grain += s.zw;
    }
    if (weights.z > 0.0) {
        vec4 s = closeDetailPlane(p.xy + 0.43, p_dx.xy, p_dy.xy, level, blend) * weights.z;
        slope.xy += s.xy;
        grain += s.zw;
    }

    // Lo que sube el relieve al avanzar un pixel, y de ahi su pendiente en el
    // mundo (Mikkelsen, "Bump Mapping Unparametrized Surfaces on the GPU").
    vec3 r1 = cross(world_dy, n);
    vec3 r2 = cross(n, world_dx);
    float area = dot(world_dx, r1);
    d.slope = (r1 * dot(slope, p_dx) + r2 * dot(slope, p_dy)) * (metres * sign(area) / max(abs(area), 1e-12));
    d.height = grain.x;
    d.wide = grain.y;
    d.amount = amount;
    return d;
}

// Lo que cambia un canal de un texel a los de al lado. Un borde recto (una
// letra, una junta) cambia en un sentido y no en el otro: ahi, poco grano.
float closeDetailContrast(float across, float along) {
    return 0.5 * (across + along) * mix(0.25, 1.0, 2.0 * min(across, along) / max(across + along, 1e-4));
}

// El color (en sRGB, como sale de la textura).
vec3 closeDetailColor(CloseDetail d, sampler2D map, vec2 uv, vec3 color, float roughness) {
    const vec3 kLuma = vec3(0.2126, 0.7152, 0.0722);
    vec2 texel = 1.0 / vec2(textureSize(map, 0));
    vec3 left = textureLod(map, uv - vec2(texel.x, 0.0), 0.0).rgb;
    vec3 right = textureLod(map, uv + vec2(texel.x, 0.0), 0.0).rgb;
    vec3 up = textureLod(map, uv - vec2(0.0, texel.y), 0.0).rgb;
    vec3 down = textureLod(map, uv + vec2(0.0, texel.y), 0.0).rgb;
    vec3 mean = (left + right + up + down) * 0.25;
    float amount = min(d.amount, 1.5);
    vec3 lowest = min(min(min(left, right), min(up, down)), color);
    vec3 highest = max(max(max(left, right), max(up, down)), color);
    vec3 margin = (highest - lowest) * 0.2;
    vec3 sharp = clamp(color + (color - mean) * kCloseDetailSharpen * amount, lowest - margin, highest + margin);
    float contrast = closeDetailContrast(abs(dot(right - left, kLuma)), abs(dot(down - up, kLuma)));
    float grain = min(contrast / max(dot(mean, kLuma), 0.06), 0.45) + 0.03 * roughness;
    return max(sharp * (1.0 + d.height * grain * kCloseDetailGrain * amount), vec3(0.0));
}

// La nitidez del normal map: lo que se suma a su `xy`. `relief` sale con lo que
// cambia de un texel al siguiente.
vec2 closeDetailNormal(CloseDetail d, sampler2D map, vec2 uv, vec2 xy, out float relief) {
    vec2 texel = 1.0 / vec2(textureSize(map, 0));
    vec2 left = textureLod(map, uv - vec2(texel.x, 0.0), 0.0).xy;
    vec2 right = textureLod(map, uv + vec2(texel.x, 0.0), 0.0).xy;
    vec2 up = textureLod(map, uv - vec2(0.0, texel.y), 0.0).xy;
    vec2 down = textureLod(map, uv + vec2(0.0, texel.y), 0.0).xy;
    vec2 mean = (left + right + up + down) * 0.5 - 1.0;
    relief = min(closeDetailContrast(length(right - left), length(down - up)) * 2.0, 0.6);
    return (xy - mean) * (kCloseDetailSharpen * min(d.amount, 1.5));
}

// Cuanto pesa el relieve fino (CloseDetail::slope) en la normal.
float closeDetailRelief(CloseDetail d, float relief, float roughness) {
    return (relief * kCloseDetailRelief + 0.09 * roughness * roughness) * min(d.amount, 1.5);
}
#endif
