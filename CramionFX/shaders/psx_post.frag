#version 450

// Post-procesado propio del pipeline PSX (PsxPostSettings: el componente
// Post-procesado de la escena y sus volumenes). Va sobre la imagen virtual, ya
// compuesta y en sRGB, y antes de los pocos bits y la trama de
// psx_present.frag: una vineta o un fundido salen a escalones y el ruido, en
// pixeles gordos, como salian entonces.
//
// Escribe en 16 bits: la estela mezcla la imagen con la anterior muchas veces y
// con 8 se quedaria pegada antes de desvanecerse.
//
// Lo que se corre de sitio (ondas, mosaico, colores separados) va primero;
// luego el resplandor, el color, el ruido y, al final, lo que se mezcla con la
// imagen anterior (estela, entrelazado). El fundido va en psx_present.frag:
// con estela, aqui se sumaria a si mismo.

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;

layout(set = 0, binding = 0) uniform sampler2D image;     // la compuesta
layout(set = 0, binding = 1) uniform sampler2D previous;  // la que salio de aqui la ultima vez

// GpuPsxPostPush (GpuTypes.h).
layout(push_constant) uniform PushConstants {
    vec4 size;    // xy = imagen virtual (pixeles), z = segundos, w = semilla del ruido
    vec4 grade;   // brillo, contraste, saturacion, 1 / gamma
    vec4 color;   // x = a dos tintas, y = resplandor, z = desde donde brilla, w = vineta
    vec4 image;   // x = ruido, y = separacion de colores (pixeles), z = estela
    vec4 wave;    // x = pixeles, y = 1 / lineas de una onda, z = fase (vueltas), w = lado del mosaico
    uvec4 inks;   // RGBA8: tinte, tinta oscura, tinta clara, vineta
    uvec4 lines;  // x = entrelazado (0 no; 1 y 2, las lineas pares o las impares)
} push;

const vec3 kLuma = vec3(0.299, 0.587, 0.114);

float hash(vec3 p) {
    p = fract(p * vec3(0.1031, 0.1030, 0.0973));
    p += dot(p, p.yxz + 33.33);
    return fract((p.x + p.y) * p.z);
}

vec3 pixelAt(ivec2 p) {
    return texelFetch(image, clamp(p, ivec2(0), ivec2(push.size.xy) - 1), 0).rgb;
}

// La imagen en un punto, sin filtrar en vertical y repartida entre los dos
// pixeles que pisa en horizontal: medio pixel de separacion tambien se ve.
vec3 rowAt(vec2 p) {
    float x = p.x - 0.5;
    float base = floor(x);
    ivec2 i = ivec2(int(base), int(floor(p.y)));
    return mix(pixelAt(i), pixelAt(i + ivec2(1, 0)), x - base);
}

void main() {
    vec2 at = floor(gl_FragCoord.xy) + 0.5;

    // --- Lo que cambia de sitio ---
    float tile = max(floor(push.wave.w + 0.5), 1.0);
    if (tile > 1.5) at = (floor(at / tile) + 0.5) * tile;
    if (push.wave.x > 0.0) at.x += floor(push.wave.x * sin(6.2831853 * (at.y * push.wave.y + push.wave.z)) + 0.5);
    float apart = push.image.y;
    vec3 color = apart > 0.0 ? vec3(rowAt(at - vec2(apart, 0.0)).r, pixelAt(ivec2(at)).g, rowAt(at + vec2(apart, 0.0)).b)
                             : pixelAt(ivec2(at));

    // --- Resplandor ---
    // Una sola pasada: a esta resolucion, veinticinco lecturas no son nada.
    if (push.color.y > 0.0) {
        vec3 glow = vec3(0.0);
        float total = 0.0;
        for (int y = -2; y <= 2; ++y) {
            for (int x = -2; x <= 2; ++x) {
                float w = exp(-0.35 * float(x * x + y * y));
                vec3 near = pixelAt(ivec2(at) + ivec2(x, y) * 2);
                float light = max(max(near.r, near.g), near.b);
                glow += near * (w * smoothstep(push.color.z, min(push.color.z + 0.35, 1.01), light));
                total += w;
            }
        }
        color += glow / total * (1.6 * push.color.y);
    }

    // --- Color ---
    color *= push.grade.x * unpackUnorm4x8(push.inks.x).rgb;
    color = (color - 0.5) * push.grade.y + 0.5;
    color = max(mix(vec3(dot(color, kLuma)), color, push.grade.z), vec3(0.0));
    color = pow(color, vec3(push.grade.w));
    if (push.color.x > 0.0) {
        float gray = clamp(dot(color, kLuma), 0.0, 1.0);
        color = mix(color, mix(unpackUnorm4x8(push.inks.y).rgb, unpackUnorm4x8(push.inks.z).rgb, gray), push.color.x);
    }
    if (push.color.w > 0.0) {
        // En pantalla ancha, ovalada: que no se coma los lados.
        vec2 c = v_uv * 2.0 - 1.0;
        float corner = smoothstep(1.15 - 0.55 * push.color.w, 1.75, length(c) + 0.25 * dot(c * c, c * c));
        color = mix(color, unpackUnorm4x8(push.inks.w).rgb, clamp(corner * (0.35 + push.color.w), 0.0, 1.0));
    }

    // --- Ruido ---
    if (push.image.x > 0.0) {
        float grain = hash(vec3(gl_FragCoord.xy, push.size.w)) - 0.5;
        color += grain * 0.45 * push.image.x;
    }
    color = clamp(color, 0.0, 1.0);

    // --- La imagen de antes ---
    if (push.image.z > 0.0 || push.lines.x != 0u) {
        vec3 before = texelFetch(previous, ivec2(gl_FragCoord.xy), 0).rgb;
        color = mix(color, before, push.image.z);
        // Entrelazado: la otra mitad de las lineas, hasta la imagen siguiente.
        if (push.lines.x != 0u && (uint(gl_FragCoord.y) & 1u) != push.lines.x - 1u) color = before;
    }
    out_color = vec4(color, 1.0);
}
