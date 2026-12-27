#version 450

// Salida del pipeline PSX: la imagen virtual (240 lineas, ya compuesta, con su
// post-procesado de psx_post.frag si lo hay, y en sRGB) a la ventana. En el
// orden de la consola:
//
//   1. El fundido, la trama de 4 x 4 y pocos bits por canal, en cada pixel
//      virtual. La matriz es la de su GPU: se suma al color de 8 bits y se
//      quedan los 5 altos. Se ve en los degradados, como en una tele de entonces.
//   2. Pixeles nitidos a cualquier tamano. De 240 a 1080 lineas son 4,5 por
//      pixel: con el vecino mas cercano unos saldrian mas anchos que otros y
//      bailarian al moverse. Aqui cada uno es un cuadro liso y solo el pixel de
//      la pantalla que pisa dos los mezcla.
//   3. Si se pide, la cinta de video en la que se grabo.
//   4. Si se pide, el televisor: tubo curvo, lineas de barrido, franjas de
//      fosforo y el sangrado de la senal compuesta, cada uno con su cantidad.
//
// La interfaz del juego se dibuja despues, a la resolucion de la ventana.

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;

layout(set = 0, binding = 0) uniform sampler2D image;

// GpuPsxPresentPush (GpuTypes.h).
layout(push_constant) uniform PushConstants {
    vec4 size;  // xy = imagen virtual, zw = ventana (pixeles)
    vec4 look;  // x = bits por canal (8 = todos), y = trama (0..1), z = cinta de video (0..1), w = segundos
    vec4 tube;  // televisor: x = cristal curvo, y = lineas de barrido, z = fosforo, w = color corrido
    vec4 fade;  // rgb = color del fundido, w = cuanto
} push;

const vec3 kLuma = vec3(0.299, 0.587, 0.114);

const float kDither[16] = float[](-4.0, 0.0, -3.0, 1.0,
                                  2.0, -2.0, 3.0, -1.0,
                                  -3.0, 1.0, -4.0, 0.0,
                                  3.0, -1.0, 2.0, -2.0);

float hash(vec3 p) {
    p = fract(p * vec3(0.1031, 0.1030, 0.0973));
    p += dot(p, p.yxz + 33.33);
    return fract((p.x + p.y) * p.z);
}

// Un pixel virtual con su trama y sus bits. La trama va a la escala del paso:
// con 5 bits, la tabla tal cual.
vec3 virtualPixel(ivec2 p) {
    p = clamp(p, ivec2(0), ivec2(push.size.xy) - 1);
    vec3 color = mix(texelFetch(image, p, 0).rgb, push.fade.rgb, push.fade.w);
    if (push.look.x > 7.5) return color;
    float levels = exp2(floor(push.look.x + 0.5));
    float width = 256.0 / levels;
    float offset = kDither[(p.y & 3) * 4 + (p.x & 3)] * width / 8.0;
    // (Sin trama, al nivel mas cercano: cortar sin mas oscurecia la imagen.)
    offset = mix(width * 0.5 - 0.5, offset + 0.5, push.look.y);
    vec3 level = floor(clamp(color * 255.0 + offset, 0.0, 255.0) / width);
    return min(level, vec3(levels - 1.0)) / (levels - 1.0);
}

vec3 sharp(vec2 uv) {
    vec2 p = uv * push.size.xy - 0.5;
    vec2 base = floor(p);
    vec2 scale = max(push.size.zw / push.size.xy, vec2(1.0));
    vec2 w = clamp((p - base - 0.5) * scale + 0.5, 0.0, 1.0);
    ivec2 i = ivec2(base);
    return mix(mix(virtualPixel(i), virtualPixel(i + ivec2(1, 0)), w.x),
               mix(virtualPixel(i + ivec2(0, 1)), virtualPixel(i + ivec2(1, 1)), w.x), w.y);
}

// La cinta: guarda la claridad con menos detalle del que tenia y el color, con
// mucho menos y algo tarde; y no hay dos lineas que empiecen en el mismo sitio.
vec3 tape(vec2 uv, float amount) {
    float unit = max(push.size.y / 240.0, 1.0);  // sus medidas son de una imagen de 240 lineas
    float t = push.look.w;
    float tick = floor(t * 30.0);  // el ruido cambia con cada imagen de la cinta
    float line = floor(uv.y * push.size.y);
    float shift = (hash(vec3(line, tick, 1.0)) - 0.5) * 0.8 + 0.8 * sin(uv.y * 10.3 + t * 2.3) * sin(t * 0.61);
    // La franja que sube por la imagen cuando el cabezal no sigue bien la pista.
    float away = abs(fract(uv.y + t * 0.047 + 0.5) - 0.5);
    float band = smoothstep(0.055, 0.0, away) * step(0.35, hash(vec3(floor(t * 0.047), 7.0, 3.0)));
    shift += (hash(vec3(line, tick, 2.0)) - 0.35) * 13.0 * band;
    // Y las ultimas lineas, donde el cabezal cambia de pista.
    float foot = smoothstep(push.size.y - 7.0 * unit, push.size.y - unit, line);
    shift += foot * (9.0 + 7.0 * hash(vec3(line, tick, 4.0)));
    float pixel = unit / push.size.x;
    uv.x += shift * amount * pixel;

    vec3 center = sharp(uv);
    vec3 left = sharp(uv - vec2(1.5 * pixel, 0.0));
    vec3 late = (left + sharp(uv - vec2(3.5 * pixel, 0.0)) + sharp(uv - vec2(5.5 * pixel, 0.0))) / 3.0;
    float light = mix(dot(center, kLuma), 0.5 * (dot(center, kLuma) + dot(left, kLuma)), 0.7 * amount);
    vec3 color = mix(center, late + (light - dot(late, kLuma)), 0.9 * amount);

    vec2 cell = vec2(floor(uv.x * push.size.x), line);
    color += (hash(vec3(cell, tick)) - 0.5) * 0.09 * amount;
    // En la franja, nieve en trazos; y de vez en cuando, una raya blanca donde a
    // la cinta le falta el oxido.
    float streak = hash(vec3(floor(cell.x / 5.0), line, tick + 9.0));
    color = mix(color, vec3(streak), 0.55 * band * amount * step(0.4, streak));
    float scratch = hash(vec3(line, tick, 5.0));
    if (scratch > 1.0 - 0.006 * amount) {
        float from = hash(vec3(line, tick, 6.0));
        float size = 0.03 + 0.2 * hash(vec3(line, tick, 8.0));
        color = mix(color, vec3(0.95), 0.75 * step(from, uv.x) * step(uv.x, from + size));
    }
    return clamp(color, 0.0, 1.0);
}

void main() {
    vec4 tube = max(push.tube, vec4(0.0));
    float recorded = clamp(push.look.z, 0.0, 1.0);
    // El cristal: los bordes se curvan y las esquinas quedan fuera.
    vec2 c = v_uv * 2.0 - 1.0;
    c *= 1.0 + tube.x * vec2(0.026, 0.038) * (c.yx * c.yx);
    vec2 uv = c * 0.5 + 0.5;
    vec3 color = recorded > 0.0 ? tape(uv, recorded) : sharp(uv);
    if (max(max(tube.x, tube.y), max(tube.z, tube.w)) <= 0.0) {
        out_color = vec4(color, 1.0);
        return;
    }
    // --- El televisor ---
    // La senal compuesta: el color llega con menos detalle que la claridad y
    // sangra hacia los lados. (La cinta ya lo trae.)
    if (tube.w > 0.0 && recorded <= 0.0) {
        float reach = 1.5 * tube.w * max(push.size.y / 240.0, 1.0) / push.size.x;
        vec3 wide = (sharp(uv - vec2(reach, 0.0)) + color + sharp(uv + vec2(reach, 0.0))) / 3.0;
        color = mix(color, wide + (dot(color, kLuma) - dot(wide, kLuma)), 0.65 * min(tube.w, 1.0));
    }
    // Las lineas de barrido: cada linea virtual, un haz mas ancho cuanto mas
    // brilla. Solo si caben: con menos de tres pixeles de pantalla por linea
    // harian aguas. Y las franjas rojas, verdes y azules del tubo. Lo que
    // tapan se devuelve en brillo, que un tubo no era una imagen oscura.
    vec3 light = pow(max(color, vec3(0.0)), vec3(2.2));
    float lines = tube.y * smoothstep(2.0, 3.0, push.size.w / push.size.y);
    float beam = abs(fract(uv.y * push.size.y) - 0.5) * 2.0;
    float thin = mix(0.75, 0.35, clamp(max(max(light.r, light.g), light.b), 0.0, 1.0));
    light *= mix(1.0, (1.0 - beam * beam * thin) / (1.0 - thin / 3.0), lines);
    float stripe = mod(floor(gl_FragCoord.x), 3.0);
    vec3 phosphor = vec3(stripe < 0.5 ? 1.0 : 0.72, abs(stripe - 1.0) < 0.5 ? 1.0 : 0.72, stripe > 1.5 ? 1.0 : 0.72);
    light *= mix(vec3(1.0), phosphor / 0.8133, tube.z);
    // Las esquinas, mas apagadas, y negro fuera del cristal.
    if (tube.x > 0.0) {
        vec2 edge = smoothstep(vec2(0.0), vec2(0.006), uv) * smoothstep(vec2(0.0), vec2(0.006), 1.0 - uv);
        light *= edge.x * edge.y * (1.0 - 0.11 * min(tube.x, 1.0) * dot(c, c));
    }
    out_color = vec4(pow(clamp(light, 0.0, 1.0), vec3(1.0 / 2.2)), 1.0);
}
