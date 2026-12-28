#version 450

// Efectos de la camara sobre la imagen HDR (antes del bloom y el tono):
//
//   Modo 0, profundidad de campo: el circulo de confusion de una lente real
//   (focal, numero f y distancia de enfoque; sensor de 24 mm de alto) y un
//   desenfoque de disco (bokeh) por recogida: cada muestra del disco cuenta si
//   SU circulo llega hasta este pixel. Lo de delante se esparce sobre lo
//   enfocado; lo de detras no mancha lo que esta delante y nitido.
//
//   Cada pixel recoge solo hasta donde puede llegarle algo desenfocado (su
//   circulo o el de lo mas cercano de alrededor, dof_tiles.frag). Donde todo
//   esta enfocado no lee ninguna muestra.
//
//   Modo 1, motion blur: muestras a lo largo del vector de movimiento del
//   pixel (el del G-buffer; el cielo con la reproyeccion de la camara),
//   durante la fraccion del frame que el obturador esta abierto. Con prueba de
//   profundidad para que el fondo quieto no se arrastre sobre lo que se mueve
//   delante (McGuire 2012, simplificado).

layout(set = 0, binding = 0) uniform sampler2D source;        // copia de la imagen HDR
layout(set = 0, binding = 1) uniform sampler2D depth_map;
layout(set = 0, binding = 2) uniform sampler2D velocity_map;  // UV actual - UV anterior
layout(set = 0, binding = 3) uniform sampler2D nearest_map;   // lo mas cercano de alrededor (m), dof_tiles.frag

layout(push_constant) uniform Push {
    mat4 reproject;  // clip actual -> clip anterior (cielo)
    vec4 params;     // x = modo, y = intensidad del motion blur, z = rastro maximo, w = frame
    vec4 dof;        // x = enfoque (m, < 0 = auto), y = numero f, z = focal (mm), w = desenfoque maximo
    vec4 camera;     // x, y = proyeccion [3][2] y [2][2], z = ancho / alto, w = 1 / alto
    // x, y = proyeccion [2][3] y [3][3] (perspectiva -1, 0; ortografica 0, 1);
    // z, w = muestras de la profundidad de campo y del motion blur (0 = todas)
    vec4 projection_w;
} push;

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;

const float kSensorHeight = 0.024;  // metros (35 mm de fotografia)
const float kGoldenAngle = 2.39996323;

float linearDepth(float depth) {
    return (push.camera.x - depth * push.projection_w.y) / (push.camera.y - depth * push.projection_w.x);
}

float sceneDepth(vec2 uv) {
    return linearDepth(textureLod(depth_map, uv, 0.0).r);
}

float interleavedGradientNoise(vec2 pixel) {
    return fract(52.9829189 * fract(dot(pixel, vec2(0.06711056, 0.00583715))));
}

// --- Profundidad de campo ---

// Circulo de confusion en fraccion del alto de la imagen, con signo (< 0 =
// mas cerca que el enfoque).
float circleOfConfusion(float z, float focus) {
    float f = push.dof.z * 0.001;             // focal en metros
    float aperture = f / push.dof.y;          // diametro de la pupila
    float coc = aperture * f * (z - focus) / (z * max(focus - f, 1e-4));
    return clamp(coc / kSensorHeight, -push.dof.w, push.dof.w);
}

vec3 depthOfField() {
    float focus = push.dof.x;
    if (focus < 0.0) {
        // Autoenfoque: lo que hay en el centro (5 muestras, la mas cercana).
        focus = sceneDepth(vec2(0.5));
        for (int i = 0; i < 4; ++i) {
            vec2 o = vec2(i < 2 ? (i == 0 ? -0.02 : 0.02) : 0.0, i >= 2 ? (i == 2 ? -0.02 : 0.02) : 0.0);
            focus = min(focus, sceneDepth(vec2(0.5) + o));
        }
        focus = min(focus, 2000.0);
    }

    float center_z = sceneDepth(v_uv);
    float center_coc = circleOfConfusion(center_z, focus);
    vec3 center = textureLod(source, v_uv, 0.0).rgb;

    // Radio del disco: el mayor desenfoque posible (lo de delante puede
    // esparcirse sobre este pixel aunque este enfocado). El circulo de
    // confusion es un diametro: el radio es la mitad (con el diametro entero
    // el desenfoque salia el doble de lo que dicen la focal y el diafragma).
    float widest = 0.5 * push.dof.w;
    float pixel = push.camera.w;  // un pixel en fraccion del alto
    // Hasta donde llega de verdad algo a este pixel: su propio circulo o el de
    // lo mas cercano de alrededor. Mas alla ninguna muestra contaria.
    ivec2 tiles = textureSize(nearest_map, 0);
    float nearest_z = texelFetch(nearest_map, clamp(ivec2(v_uv * vec2(tiles)), ivec2(0), tiles - 1), 0).r;
    float nearest_coc = nearest_z < focus ? abs(circleOfConfusion(nearest_z, focus)) : 0.0;
    float widest_here = 0.5 * max(abs(center_coc), nearest_coc);
    if (widest_here < 0.35 * pixel) {
        return center;  // todo enfocado
    }
    float radius = min(widest, widest_here + pixel);
    // Tope fijo del bucle; el presupuesto adaptativo pide menos (32: el disco
    // entero con la mitad de lecturas, algo mas de ruido que el TAA suaviza).
    // Un disco pequeno lleva menos muestras, pero mucho mas juntas.
    const int kSamples = 64;
    int most = push.projection_w.z > 0.5 ? clamp(int(push.projection_w.z + 0.5), 1, kSamples) : kSamples;
    int samples = min(int(float(most) * radius / widest) + 6, most);
    // Cuantas veces mas juntas que con el disco entero: lo que pesa el centro,
    // para que el desenfoque sea el mismo con cualquier disco.
    float density = float(samples) / float(most) * (widest * widest) / (radius * radius);
    float rotation = interleavedGradientNoise(gl_FragCoord.xy) * 6.2831853;

    vec3 sum = center * density;
    float weight_sum = density;
    // Cuanto del disco lo cubre algo desenfocado de DELANTE: eso tapa el
    // pixel aunque este enfocado (el borde de un objeto cercano se esparce).
    float front = 0.0;
    float counted = 0.0;
    for (int i = 0; i < kSamples; ++i) {
        if (i >= samples) {
            break;
        }
        float t = (float(i) + 0.5) / float(samples);
        float r = sqrt(t) * radius;
        float a = float(i) * kGoldenAngle + rotation;
        vec2 offset = vec2(cos(a) / push.camera.z, sin(a)) * r;
        vec2 uv = v_uv + offset;
        if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) {
            continue;
        }
        counted += 1.0;
        float z = sceneDepth(uv);
        float coc = circleOfConfusion(z, focus);
        // Lo de detras no puede esparcirse sobre algo de delante mas nitido.
        float reach = 0.5 * (z > center_z ? min(abs(coc), abs(center_coc)) : abs(coc));
        // Cuenta si su circulo llega hasta aqui (borde suave de un pixel).
        float w = clamp((reach - r) / pixel + 1.0, 0.0, 1.0);
        // Energia: un circulo grande reparte su luz en mas pixeles; los
        // brillos fuertes pesan algo mas (el bokeh se ve en las luces).
        vec3 c = textureLod(source, uv, 0.0).rgb;
        float luma = dot(c, vec3(0.2126, 0.7152, 0.0722));
        if (z < center_z && abs(coc) > abs(center_coc)) {
            front += w;
        }
        w *= 1.0 + min(luma, 8.0) * 0.1;
        sum += c * w;
        weight_sum += w;
    }
    vec3 blurred = sum / weight_sum;
    // Enfocado y sin nada delante que lo tape: la imagen tal cual.
    float blend = clamp(abs(center_coc) / (2.0 * pixel), 0.0, 1.0);
    float covered = clamp(2.0 * front * (radius * radius) / (max(counted, 1.0) * widest * widest), 0.0, 1.0);
    return mix(center, blurred, max(blend, covered));
}

// --- Motion blur ---

// Saneado: un vector inf o NaN (punto detras de la camara el frame anterior,
// o un G-buffer viejo) llenaba de NaN el rastro y el pixel salia negro. La
// comparacion con NaN es falsa, asi que tambien lo descarta.
vec2 saneVelocity(vec2 velocity) {
    return all(lessThan(abs(velocity), vec2(16.0))) ? velocity : vec2(0.0);
}

vec2 pixelVelocity(vec2 uv, float depth) {
    vec2 written = textureLod(velocity_map, uv, 0.0).xy;
    if (depth >= 1.0 && written == vec2(0.0)) {  // (el agua delante del cielo deja el suyo)
        vec4 previous = push.reproject * vec4(uv * 2.0 - 1.0, 1.0, 1.0);
        if (previous.w <= 1e-6) {
            return vec2(0.0);
        }
        return saneVelocity(uv - (previous.xy / previous.w * 0.5 + 0.5));
    }
    return saneVelocity(written);
}

vec3 motionBlur() {
    vec3 center = textureLod(source, v_uv, 0.0).rgb;
    float center_depth_raw = textureLod(depth_map, v_uv, 0.0).r;
    vec2 velocity = pixelVelocity(v_uv, center_depth_raw) * push.params.y;
    // Tope del rastro (fraccion del alto) medido en pantalla.
    vec2 in_height = vec2(velocity.x * push.camera.z, velocity.y);
    float length_height = length(in_height);
    if (length_height > push.params.z) {
        velocity *= push.params.z / length_height;
        length_height = push.params.z;
    }
    if (length_height < 0.5 * push.camera.w) {
        return center;  // menos de medio pixel
    }

    float center_z = linearDepth(center_depth_raw);
    // Tope fijo del bucle; el presupuesto adaptativo pide menos (12). Un
    // rastro corto no necesita mas de una muestra por pixel.
    const int kSamples = 24;
    int most = push.projection_w.w > 0.5 ? clamp(int(push.projection_w.w + 0.5), 1, kSamples) : kSamples;
    int samples = clamp(int(ceil(length_height / push.camera.w)) + 1, min(4, most), most);
    float jitter = interleavedGradientNoise(gl_FragCoord.xy + push.params.w * 5.588238) - 0.5;
    float center_weight = float(samples) / float(most);  // el centro pesa lo mismo con cualquier numero
    vec3 sum = center * center_weight;
    float weight_sum = center_weight;
    for (int i = 0; i < kSamples; ++i) {
        if (i >= samples) {
            break;
        }
        // De -0.5 a 0.5 del vector (el obturador centrado en el frame).
        float t = (float(i) + 0.5 + jitter) / float(samples) - 0.5;
        if (abs(t) < 1e-3) {
            continue;
        }
        vec2 uv = v_uv + velocity * t;
        if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) {
            continue;
        }
        float raw = textureLod(depth_map, uv, 0.0).r;
        float z = linearDepth(raw);
        vec2 sample_velocity = pixelVelocity(uv, raw) * push.params.y;
        float distance_height = abs(t) * length_height;
        float sample_length = length(vec2(sample_velocity.x * push.camera.z, sample_velocity.y));
        // Delante (algo que se mueve y pasa por aqui): cuenta si su rastro
        // llega hasta este pixel. Detras: cuenta si el rastro de este pixel
        // lo cubre (el fondo se ve a traves del objeto en movimiento).
        bool in_front = z < center_z * 0.98;
        float reach = in_front ? sample_length * 0.5 : length_height * 0.5;
        float w = clamp((reach - distance_height) / push.camera.w + 1.0, 0.0, 1.0);
        sum += textureLod(source, uv, 0.0).rgb * w;
        weight_sum += w;
    }
    return sum / weight_sum;
}

void main() {
    vec3 color = push.params.x < 0.5 ? depthOfField() : motionBlur();
    out_color = vec4(color, 1.0);
}
