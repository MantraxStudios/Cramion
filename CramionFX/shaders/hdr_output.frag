#version 450

// Salida HDR (DisplayOutput.h): compone en la swapchain HDR10 (PQ, BT.2020)
// o scRGB (lineal, 1.0 = 80 nits) lo que en SDR iria directo a la pantalla:
//
//   - La escena ya terminada (composicion + FXAA + la UI en el mundo), en
//     sRGB de 8 bits, al brillo de papel (paper_white nits).
//   - Las luces de la escena por encima del papel: mapa de ganancia por canal
//     (composite.frag con CRAMION_HDR_GAIN): el tonemapper que eligio la
//     escena con el hombro llevado hasta max_nits, entre el mismo en SDR (con
//     la saturacion y la viveza de la escena en los dos). Los medios tonos no
//     cambian (ganancia 1); sin LUT ni vineta el resultado es el tono HDR
//     exacto, y con ellas se conserva la gradacion (la ganancia multiplica la
//     imagen gradada). Por canal de 0 al pico: con la saturacion subida un
//     canal puede bajar (la luz sale mas saturada, como en el tono HDR).
//   - Donde lo que hay en la imagen final ya no es la composicion (la UI en
//     el mundo, los planos de video, los contornos, los gizmos: se dibujan
//     despues), sin ganancia: se compara con una copia de la escena tomada
//     justo despues de la composicion.
//   - La UI de pantalla (ImGui / UiRenderer), dibujada aparte sobre negro
//     transparente (alfa premultiplicado), encima y siempre al brillo de
//     papel (sin ganancia: un texto blanco no deslumbra).

layout(set = 0, binding = 0) uniform sampler2D scene_sdr;       // tras el FXAA
layout(set = 0, binding = 1) uniform sampler2D ui_layer;
layout(set = 0, binding = 2) uniform sampler2D gain_map;        // RGBA16F, 0..pico (1 = sin cambio)
layout(set = 0, binding = 3) uniform sampler2D scene_final;     // ldr_color_ (antes del FXAA)
layout(set = 0, binding = 4) uniform sampler2D scene_composed;  // copia tras la composicion

// Debe coincidir con GpuHdrOutputPush (GpuTypes.h).
layout(push_constant) uniform Push {
    float encoding;         // 1 = HDR10 (PQ), 2 = scRGB
    float paper_white;      // nits
    float max_nits;
    float gain_strength;    // 0..1 (0: este frame no hay mapa)
    float ui_mask;          // 1 = sin ganancia donde se dibujo algo encima de la escena
    float pad0;
    float pad1;
    float pad2;
} push;

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;

vec3 srgbToLinear(vec3 c) {
    c = clamp(c, 0.0, 1.0);
    return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), c));
}

// PQ (SMPTE ST 2084): nits -> 0..1.
vec3 pqEncode(vec3 nits) {
    const float m1 = 2610.0 / 16384.0;
    const float m2 = 2523.0 / 4096.0 * 128.0;
    const float c1 = 3424.0 / 4096.0;
    const float c2 = 2413.0 / 4096.0 * 32.0;
    const float c3 = 2392.0 / 4096.0 * 32.0;
    vec3 y = clamp(nits / 10000.0, 0.0, 1.0);
    vec3 p = pow(y, vec3(m1));
    return pow((c1 + c2 * p) / (1.0 + c3 * p), vec3(m2));
}

// BT.709 / sRGB lineal -> BT.2020 lineal.
const mat3 kRec709ToRec2020 = mat3(vec3(0.6274, 0.0691, 0.0164), vec3(0.3293, 0.9195, 0.0880),
                                   vec3(0.0433, 0.0113, 0.8956));

void main() {
    float paper = max(push.paper_white, 1.0);
    float peak = max(push.max_nits / paper, 1.0);

    vec3 scene = srgbToLinear(texture(scene_sdr, v_uv).rgb);
    vec4 ui = texture(ui_layer, v_uv);
    float ui_alpha = clamp(ui.a, 0.0, 1.0);

    // --- Mapa de ganancia (luces por encima del papel) ---
    vec3 gain = vec3(1.0);
    if (push.gain_strength > 0.0 && peak > 1.001 && ui_alpha < 0.999) {
        gain = clamp(texture(gain_map, v_uv).rgb, vec3(0.0), vec3(peak));
        if (push.ui_mask > 0.5) {
            // Lo dibujado tras la composicion: la imagen ya no es la compuesta
            // (con 1/255 de margen; el ruido de la composicion es el mismo en
            // las dos). Un borde semitransparente cuenta como cubierto.
            vec3 d = abs(texture(scene_final, v_uv).rgb - texture(scene_composed, v_uv).rgb);
            float cover = clamp(max(d.r, max(d.g, d.b)) * 255.0 - 1.0, 0.0, 1.0);
            gain = mix(gain, vec3(1.0), cover);
        }
        gain = mix(vec3(1.0), gain, clamp(push.gain_strength, 0.0, 1.0));
    }
    vec3 color = scene * gain;

    // --- UI encima (alfa premultiplicado en sRGB) ---
    if (ui_alpha > 0.0) {
        vec3 ui_linear = srgbToLinear(ui.rgb / ui_alpha);
        color = ui_linear * ui_alpha + color * (1.0 - ui_alpha);
    }

    // --- Codificacion de la pantalla ---
    vec3 nits = color * paper;
    if (push.encoding > 1.5) {
        // scRGB: lineal BT.709, 1.0 = 80 nits.
        out_color = vec4(min(nits, vec3(push.max_nits)) / 80.0, 1.0);
    } else {
        vec3 rec2020 = max(kRec709ToRec2020 * nits, vec3(0.0));
        out_color = vec4(pqEncode(min(rec2020, vec3(push.max_nits))), 1.0);
    }
}
