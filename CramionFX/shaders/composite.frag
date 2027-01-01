#version 450

// Composicion final en HDR -> imagen de 8 bits que lee el FXAA. Todo lo
// configurable sale de PostProcessSettings (como el Volume de Unity), en un
// uniform buffer por frame (GpuCompositeSettings).
//
//   1. Aberracion cromatica: el rojo y el azul se leen desplazados hacia
//                 fuera, mas cuanto mas lejos del centro (como una lente).
//   2. Bloom:     se mezcla una fraccion del halo (con su tinte). El umbral
//                 ya se aplico al generarlo (bloom_down.frag).
//   3. Rayos de luz del sol (light_shafts.frag).
//   4. Exposicion: automatica por histograma (exposure_average.comp) o
//                 manual, mas la compensacion en EV.
//   5. Gradacion en HDR, antes del tono (como Unity): balance de blancos en
//                 espacio LMS, contraste en escala logaritmica alrededor del
//                 gris medio, filtro de color y lift / gamma / gain.
//   6. Tono:      Khronos PBR Neutral (por defecto), ACES, AgX / AgX Punchy
//                 o ninguno. (Con CRAMION_HDR_GAIN, la variante de la salida
//                 HDR, aqui termina: escribe el mapa de ganancia, con la
//                 saturacion y la viveza del paso 7.)
//   7. Saturacion y viveza (satura mas lo apagado).
//   7b. LUT 3D (.cube) importada, en sRGB, mezclada por su intensidad.
//   8. Vineta (intensidad, suavidad y color).
//   9. Curva sRGB, grano de pelicula (sobre la imagen codificada) y ruido de
//                 +-1/255 contra el bandeado de los 8 bits.
//
// Antes de todo, la distorsion de la lente (barril o cojin) desplaza donde se
// lee la imagen; y antes de la exposicion se suman los destellos del sol
// (fantasmas, halo y estrella), tan fuertes como se vea el sol en la imagen.

layout(set = 0, binding = 0) uniform sampler2D scene_color;
layout(set = 0, binding = 1) uniform sampler2D bloom;
layout(set = 0, binding = 2) uniform sampler2D light_shafts;
// Buffer de distorsion de las particulas (particle_distortion.frag, resolucion
// interna): cuanto se desplaza donde se lee la escena, en UV. 0 sin ellas.
layout(set = 0, binding = 5) uniform sampler2D distortion_map;
// Profundidad del G-buffer (1 = cielo; resolucion interna, se lee por UV).
// Los destellos solo salen donde el sol se ve: los voxeles, los modelos y el
// terreno escriben aqui; el agua no, pero tiene el fondo detras.
layout(set = 0, binding = 6) uniform sampler2D g_depth;
// LUT 3D de la gradacion (.cube; identidad de 2x2x2 si no hay ninguna).
layout(set = 0, binding = 7) uniform sampler3D color_lut;

layout(set = 0, binding = 3) readonly buffer Exposure {
    float exposure;
    float log_exposure;
    float average_luminance;
    float initialized;
} auto_exposure;

// Debe coincidir con GpuCompositeSettings (GpuTypes.h).
layout(set = 0, binding = 4) uniform Settings {
    vec4 exposure;        // x = manual, y = bloom, z = 1 auto, w = compensacion (EV)
    vec4 tone;            // x = rayos de luz, y = tonemapper, z = saturacion, w = contraste
    vec4 look;            // x = viveza, y = vineta, z = suavidad de la vineta, w = aberracion
    vec4 film;            // x = grano, y = frame, zw = 1 / resolucion
    vec4 white_balance;   // rgb = factores LMS
    vec4 color_filter;
    vec4 lift;
    vec4 gamma;
    vec4 gain;
    vec4 vignette_color;
    vec4 bloom_tint;
    vec4 lens;            // x = distorsion, y = destellos del sol, zw = sol en pantalla (UV)
    vec4 flare;           // x = el sol cuenta (0..1), y = ancho / alto, z = vision nocturna,
                          // w = luminancia de adaptacion con exposicion manual
    vec4 lut_min;         // xyz = DOMAIN_MIN de la LUT, w = intensidad (0 = sin LUT)
    vec4 lut_max;         // xyz = DOMAIN_MAX, w = lado del cubo
    vec4 rain;            // lluvia en la lente: x = cuanta (0 = seca), y = segundos
} settings;

#ifdef CRAMION_HDR_GAIN
// Variante de la salida HDR (composite_hdr_gain.frag.spv, VulkanRendererOutput.cpp):
// en vez de la imagen escribe el mapa de ganancia por canal, lo que la pantalla
// HDR da de mas sobre el SDR con el mismo tonemapper. Debe coincidir con
// GpuHdrGainPush (GpuTypes.h).
layout(push_constant) uniform HdrGainPush {
    vec4 params;  // x = pico (max_nits / paper_white, >= 1)
} hdr_gain;
#endif

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;

// Numero de niveles del bloom (BloomChain::kLevels): la subida los suma todos.
const float kBloomLevels = 6.0;

// sRGB -> AP1 con la transformacion RRT_SAT incluida.
const mat3 kAcesInput = mat3(
    0.59719, 0.07600, 0.02840,
    0.35458, 0.90834, 0.13383,
    0.04823, 0.01566, 0.83777);

// ODT_SAT -> XYZ -> D60->D65 -> sRGB.
const mat3 kAcesOutput = mat3(
     1.60475, -0.10208, -0.00327,
    -0.53108,  1.10813, -0.07276,
    -0.07367, -0.00605,  1.07602);

// sRGB lineal <-> LMS (CAT02), las de Unity. Construidas por filas: se
// multiplican como `v * M`.
const mat3 kLinearToLms = mat3(
    vec3(3.90405e-1, 5.49941e-1, 8.92632e-3),
    vec3(7.08416e-2, 9.63172e-1, 1.35775e-3),
    vec3(2.31082e-2, 1.28021e-1, 9.36245e-1));
const mat3 kLmsToLinear = mat3(
    vec3(2.85847e+0, -1.62879e+0, -2.48910e-2),
    vec3(-2.10182e-1, 1.15820e+0, 3.24281e-4),
    vec3(-4.18120e-2, -1.18169e-1, 1.06867e+0));

vec3 rrtAndOdtFit(vec3 v) {
    vec3 a = v * (v + 0.0245786) - 0.000090537;
    vec3 b = v * (0.983729 * v + 0.4329510) + 0.238081;
    return a / b;
}

vec3 acesFitted(vec3 color) {
    color = kAcesInput * color;
    color = rrtAndOdtFit(color);
    color = kAcesOutput * color;
    return clamp(color, 0.0, 1.0);
}

// Khronos PBR Neutral (2024): https://github.com/KhronosGroup/ToneMapping
vec3 pbrNeutral(vec3 color) {
    const float kStartCompression = 0.8 - 0.04;
    const float kDesaturation = 0.15;

    float x = min(color.r, min(color.g, color.b));
    float offset = x < 0.08 ? x - 6.25 * x * x : 0.04;
    color -= offset;

    float peak = max(color.r, max(color.g, color.b));
    if (peak < kStartCompression) {
        return color;
    }

    const float d = 1.0 - kStartCompression;
    float new_peak = 1.0 - d * d / (peak + d - kStartCompression);
    color *= new_peak / peak;

    float g = 1.0 - 1.0 / (kDesaturation * (peak - new_peak) + 1.0);
    return mix(color, vec3(new_peak), g);
}

// AgX (Troy Sobotka, el de Blender 4; implementacion de Filament / three.js,
// primarios Rec.2020). Respuesta de pelicula: las luces muy fuertes se
// desaturan hacia el blanco como en una camara (un fuego o el sol no se
// vuelven amarillo chillon ni el cielo cian como con ACES) y las sombras
// conservan detalle. Entrada y salida en sRGB lineal.
const mat3 kLinearSrgbToRec2020 = mat3(vec3(0.6274, 0.0691, 0.0164), vec3(0.3293, 0.9195, 0.0880),
                                       vec3(0.0433, 0.0113, 0.8956));
const mat3 kLinearRec2020ToSrgb = mat3(vec3(1.6605, -0.1246, -0.0182), vec3(-0.5876, 1.1329, -0.1006),
                                       vec3(-0.0728, -0.0083, 1.1187));
const mat3 kAgxInset = mat3(vec3(0.856627153315983, 0.137318972929847, 0.11189821299995),
                            vec3(0.0951212405381588, 0.761241990602591, 0.0767994186031903),
                            vec3(0.0482516061458583, 0.101439036467562, 0.811302368396859));
const mat3 kAgxOutset = mat3(vec3(1.1271005818144368, -0.1413297634984383, -0.14132976349843826),
                             vec3(-0.11060664309660323, 1.157823702216272, -0.11060664309660294),
                             vec3(-0.016493938717834573, -0.016493938717834257, 1.2519364065950405));

vec3 agxContrast(vec3 x) {
    vec3 x2 = x * x;
    vec3 x4 = x2 * x2;
    return 15.5 * x4 * x2 - 40.14 * x4 * x + 31.96 * x4 - 6.868 * x2 * x + 0.4298 * x2 + 0.1191 * x - 0.00232;
}

// look: 0 = AgX base (neutro, plano), 1 = "Punchy" suave (CDL de Blender:
// potencia y saturacion en el espacio de AgX, antes del outset).
vec3 agx(vec3 color, float look) {
    const float kMinEv = -12.47393;  // log2(2^-10 * 0.18)
    const float kMaxEv = 4.026069;   // log2(2^6.5 * 0.18)
    color = kAgxInset * (kLinearSrgbToRec2020 * color);
    color = clamp((log2(max(color, vec3(1e-10))) - kMinEv) / (kMaxEv - kMinEv), 0.0, 1.0);
    color = agxContrast(color);
    if (look > 0.0) {
        // Mas suave que el Punchy de Blender (1.35 / 1.4): ese recorta los verdes.
        const float kPower = 1.25;
        const float kSaturation = 1.2;
        color = pow(max(color, vec3(0.0)), vec3(mix(1.0, kPower, look)));
        float l = dot(color, vec3(0.2126, 0.7152, 0.0722));
        color = l + mix(1.0, kSaturation, look) * (color - l);
    }
    color = kAgxOutset * color;
    color = pow(max(color, vec3(0.0)), vec3(2.2));
    return clamp(kLinearRec2020ToSrgb * color, 0.0, 1.0);
}

// Tono elegido (settings.tone.y): escena -> pantalla lineal 0..1.
vec3 applyTone(vec3 color, int tonemapper) {
    if (tonemapper == 1) return acesFitted(color);
    if (tonemapper == 3) return agx(color, 0.0);
    if (tonemapper == 4) return agx(color, 1.0);
    if (tonemapper == 0) return clamp(pbrNeutral(color), 0.0, 1.0);
    return clamp(color, 0.0, 1.0);
}

// Contraste alrededor del gris medio, en escala logaritmica (como el
// "Contrast" de la gradacion de Unity): no toca el gris ni el negro.
vec3 applyContrast(vec3 color, float contrast) {
    const float kMiddleGrey = 0.18;
    return kMiddleGrey * pow(max(color, vec3(0.0)) / kMiddleGrey, vec3(contrast));
}

float luminance(vec3 c) {
    return dot(c, vec3(0.2126, 0.7152, 0.0722));
}

float hash12(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

// --- Vision nocturna (efecto Purkinje) ---
// Con poca luz los conos dejan de ver y ven los bastones: no distinguen
// colores, son mas sensibles al azul-verde (507 nm) y casi ciegos al rojo. Por
// eso de noche el mundo es gris azulado, las flores rojas se ven negras y una
// farola conserva su color alrededor (ahi aun ven los conos).
//
// Luminancia escotopica (la que ven los bastones) de Larson et al. a partir de
// XYZ, normalizada para que el blanco valga lo mismo que en fotopica.
const mat3 kSrgbToXyz = mat3(
    0.4124, 0.2126, 0.0193,
    0.3576, 0.7152, 0.1192,
    0.1805, 0.0722, 0.9505);

float scotopicLuminance(vec3 linear_srgb) {
    vec3 xyz = kSrgbToXyz * max(linear_srgb, vec3(0.0));
    if (xyz.x <= 1e-7) return xyz.y;
    float v = xyz.y * (1.33 * (1.0 + (xyz.y + xyz.z) / xyz.x) - 1.68);
    return max(v, 0.0) / 2.573;
}

// `adaptation`: luz del entorno a la que esta adaptado el ojo (la del cielo
// segun la hora: VulkanRenderer, 0.01 de noche .. 0.31 de dia). De dia no hace nada (aunque haya rincones oscuros: el ojo
// esta adaptado a la luz y ven los conos). De noche, cada pixel pasa a la
// vision de los bastones salvo donde hay bastante luz para los conos.
// Umbrales en las unidades del motor: el dia medio ronda 0.3, el ocaso 0.1 y
// la noche con luna 0.01.
vec3 nightVision(vec3 color, float adaptation, float strength) {
    if (strength <= 0.0 || adaptation <= 0.0) return color;
    float night = 1.0 - smoothstep(log2(0.012), log2(0.09), log2(adaptation));
    float lum = luminance(color);
    // Los conos necesitan una luz absoluta (no relativa al entorno): el suelo
    // a la luz de la luna (~0.01-0.02) ya no les llega; lo que alumbra una
    // farola o una antorcha si, aunque sea poco (conserva su color).
    float cones = smoothstep(0.02, 0.12, lum);
    float rods = night * (1.0 - cones) * strength * 0.9;
    if (rods <= 0.0) return color;
    // Gris azulado de los bastones (tinte de luminancia 1).
    const vec3 kRodTint = vec3(0.88, 1.01, 1.26);
    vec3 rod_color = scotopicLuminance(color) * kRodTint;
    return mix(color, rod_color, rods);
}

// Destellos del sol en la lente: fantasmas sobre la linea sol -> centro, un
// halo alrededor del centro y una estrella en el sol. Su fuerza sale de lo que
// brilla la imagen en el sol (si algo lo tapa, se apagan solos).
#include "lens_rain.glsl"

vec3 lensFlare(vec2 uv) {
    float amount = settings.lens.y * settings.flare.x;
    if (amount <= 0.0) {
        return vec3(0.0);
    }
    vec2 sun = settings.lens.zw;
    vec2 aspect = vec2(settings.flare.y, 1.0);
    // Cuanto se ve el sol: su brillo en la imagen (5 muestras), solo donde la
    // profundidad es la del cielo. Antes solo contaba el brillo, y una pared
    // de voxeles iluminada (al atardecer, con el sol justo detras) bastaba
    // para encender el destello encima de ella. Las nubes no escriben
    // profundidad: las tapa el brillo, como antes.
    // Horizonz: 17 muestras en dos anillos sobre el disco del sol (corregidas
    // por el aspecto) en vez de 5 en una cruz de 0.004: con tan pocas, una
    // rendija entre hojas o el borde de un bloque dejaba pasar el destello
    // entero por encima del terreno. Fuera de la pantalla no hay muestras
    // fiables (se leia el borde, a menudo cielo): se cuenta como tapado.
    float visible = 0.0;
    float sky = 0.0;
    const int kSunSamples = 17;
    for (int i = 0; i < kSunSamples; ++i) {
        float ring_r = i == 0 ? 0.0 : (i <= 8 ? 0.006 : 0.013);
        float ang = float(i) * 0.785398 + (i > 8 ? 0.392699 : 0.0);
        vec2 o = vec2(cos(ang) / max(settings.flare.y, 1e-3), sin(ang)) * ring_r;
        vec2 p = sun + o;
        if (any(lessThan(p, vec2(0.0))) || any(greaterThan(p, vec2(1.0)))) {
            continue;
        }
        float open_sky = textureLod(g_depth, p, 0.0).r >= 1.0 ? 1.0 : 0.0;
        sky += open_sky;
        visible += min(luminance(textureLod(scene_color, p, 0.0).rgb), 40.0) * open_sky;
    }
    float sky_frac = sky / float(kSunSamples);
    // Con el sol medio tapado el destello cae deprisa (al cuadrado).
    visible = clamp(visible / float(kSunSamples) / 20.0, 0.0, 1.0) * sky_frac * sky_frac;
    if (visible <= 0.001) {
        return vec3(0.0);
    }

    vec3 result = vec3(0.0);
    vec2 axis = vec2(0.5) - sun;
    // Fantasmas: discos suaves de colores a lo largo del eje.
    const float kGhostPos[5] = float[](0.4, 0.75, 1.1, 1.45, 1.85);
    const float kGhostSize[5] = float[](0.05, 0.02, 0.08, 0.03, 0.12);
    const vec3 kGhostColor[5] = vec3[](vec3(0.9, 0.6, 0.3), vec3(0.4, 0.8, 1.0), vec3(0.6, 1.0, 0.6),
                                       vec3(1.0, 0.5, 0.8), vec3(0.5, 0.6, 1.0));
    for (int i = 0; i < 5; ++i) {
        vec2 center = sun + axis * kGhostPos[i];
        float d = length((uv - center) * aspect);
        float disc = 1.0 - smoothstep(kGhostSize[i] * 0.7, kGhostSize[i], d);
        result += kGhostColor[i] * disc * 0.06;
    }
    // Halo: un anillo alrededor del centro, hacia el lado del sol.
    vec2 to_center = (uv - vec2(0.5)) * aspect;
    float ring = length(to_center);
    float halo = smoothstep(0.30, 0.34, ring) * (1.0 - smoothstep(0.34, 0.40, ring));
    halo *= max(dot(normalize(to_center + 1e-5), normalize(-axis * aspect + 1e-5)), 0.0);
    result += vec3(0.7, 0.8, 1.0) * halo * 0.035;
    // Estrella en el sol: rayos horizontal y vertical y un brillo. Antes los
    // rayos cruzaban la pantalla entera (exp(-3x)) por encima de todo; ahora
    // se apagan a ~1/4 de pantalla.
    vec2 ds = (uv - sun) * aspect;
    float glow = exp(-length(ds) * 22.0);
    float streak = exp(-abs(ds.y) * 400.0) * exp(-abs(ds.x) * 11.0) + exp(-abs(ds.x) * 400.0) * exp(-abs(ds.y) * 16.0) * 0.4;
    result += vec3(1.0, 0.9, 0.75) * (glow * 0.6 + streak * 0.35);
    return result * amount * visible;
}

void main() {
    // --- Distorsion de la lente (barril > 0, cojin < 0) ---
    // Se amplia un poco para que el barril no deje bordes vacios.
    vec2 uv = v_uv;
    float k = settings.lens.x * 0.25;
    if (k != 0.0) {
        vec2 c = (v_uv - 0.5) * vec2(settings.flare.y, 1.0);
        float r2 = dot(c, c);
        float zoom = k > 0.0 ? 1.0 / (1.0 + k * 0.5 * (settings.flare.y * settings.flare.y + 1.0) * 0.25 * 2.0) : 1.0;
        uv = 0.5 + (v_uv - 0.5) * (1.0 + k * r2) * zoom;
    }
    // --- Distorsion de las particulas (calor, ondas de choque) ---
    // Solo la escena (el bloom y los rayos, ya borrosos, no se desplazan).
    vec2 scene_uv = clamp(uv + textureLod(distortion_map, uv, 0.0).xy, vec2(0.0), vec2(1.0));
    vec2 centered = uv - 0.5;

    // --- Aberracion cromatica (desplazamiento radial de rojo y azul) ---
    vec3 color;
    float aberration = settings.look.w;
    if (aberration > 0.0) {
        vec2 offset = centered * dot(centered, centered) * aberration * 0.08;
        color.r = texture(scene_color, scene_uv - offset).r;
        color.g = texture(scene_color, scene_uv).g;
        color.b = texture(scene_color, scene_uv + offset).b;
    } else {
        color = texture(scene_color, scene_uv).rgb;
    }

    // --- Lluvia en la lente ---
    // Dentro de cada gota, la escena encogida: cuatro muestras, que con una parpadea.
    vec2 halo_uv = uv;
    float drop_shade = 1.0;
    if (settings.rain.x > 0.0) {
        vec4 lens = lensRain(v_uv, settings.flare.y, settings.film.w, settings.rain.x, settings.rain.y);
        if (lens.z > 0.0) {
            vec2 soft = vec2(3.0, 3.0) * settings.film.zw;
            vec3 seen = vec3(0.0);
            for (int i = 0; i < 4; ++i) {
                vec2 at = lens.xy + soft * vec2(i < 2 ? -1.0 : 1.0, (i & 1) == 0 ? -1.0 : 1.0);
                seen += min(textureLod(scene_color, clamp(at, vec2(0.0), vec2(1.0)), 0.0).rgb, vec3(64.0));
            }
            color = mix(color, seen * 0.25, lens.z);
            halo_uv = mix(uv, lens.xy, lens.z);
            drop_shade = mix(1.0, lens.w, lens.z);
        }
    }

    // --- Bloom ---
    // Solo si esta encendido: apagado no se graba (recordBloomPass) y su
    // nivel 0 puede no tener nada valido (mix con basura * 0 puede ser NaN).
    if (settings.exposure.y > 0.0) {
        vec3 halo = textureLod(bloom, halo_uv, 0.0).rgb / kBloomLevels * settings.bloom_tint.rgb;
        color = mix(color, halo, settings.exposure.y);
    }
    color *= drop_shade;

    // --- Rayos de luz ---
    // Solo si se dibujaron este frame: si no, la imagen puede no tener nada
    // valido (y basura * 0 puede ser NaN).
    if (settings.tone.x > 0.0) color += texture(light_shafts, uv).rgb * settings.tone.x;

    // --- Destellos del sol en la lente ---
    // (Tambien leen el bloom: con destellos el bloom se graba aunque este
    // apagado; sin ellos no se toca.)
    if (settings.lens.y * settings.flare.x > 0.0) {
        // Horizonz: con tope. El bloom en el disco del sol vale miles y, sin
        // tope, el halo y los rayos salian blancos y opacos sobre la escena.
        color += lensFlare(uv) * min(luminance(textureLod(bloom, settings.lens.zw, 0.0).rgb / kBloomLevels + vec3(4.0)), 16.0);
    }

    // --- Vision nocturna (antes de la exposicion: depende de la luz real) ---
    // Cuanta noche hay sale de la luz del cielo (la hora), no de lo que se ve:
    // con la luz media de la imagen, mirar una farola "encendia" los conos y
    // al apartar la vista lo que ella iluminaba perdia el color.
    // (La vision nocturna se aplica en lighting.frag, solo a la luz de la luna
    // y del cielo: aqui ya no se toca.)
    bool auto_on = settings.exposure.z > 0.5 && auto_exposure.initialized > 0.5;

    // --- Exposicion ---
    float exposure = auto_on ? auto_exposure.exposure : settings.exposure.x;
    exposure *= exp2(settings.exposure.w);
    color *= exposure;

    // --- Gradacion en HDR ---
    // Balance de blancos: en LMS, cada cono por su factor.
    color = (color * kLinearToLms) * settings.white_balance.rgb * kLmsToLinear;
    color = max(color, vec3(0.0));

    int tonemapper = int(settings.tone.y + 0.5);
    // Igualar el brillo a ACES con la misma auto-exposicion (objetivo 0.36 en
    // exposure_average.comp): el neutro y AgX Punchy dejan los medios mas claros.
    // (AgX base, indice 3, se deja igual: escenas guardadas.)
    if (tonemapper == 0) {
        color *= 0.85;
    } else if (tonemapper == 4) {
        color *= 0.9;
    }
    color = applyContrast(color, settings.tone.w);
    color *= settings.color_filter.rgb;

    // Lift / gamma / gain (como las ruedas de color de Unity).
    color = color * settings.gain.rgb + settings.lift.rgb * (1.0 - clamp(color, 0.0, 1.0));
    color = pow(max(color, vec3(0.0)), 1.0 / max(settings.gamma.rgb, vec3(0.01)));

    // --- Tono ---
#ifdef CRAMION_HDR_GAIN
    {
        // El mismo tono con el hombro llevado hasta el pico de la pantalla
        // (peak * T(x / peak)) donde el SDR ya se acerca a su blanco (por el
        // canal mas alto: el tono del pixel no cambia por canales); medios
        // tonos y sombras, iguales. (DisplayOutput.cpp, hdrGain: lo mismo en
        // C++ para las pruebas.)
        float peak = max(hdr_gain.params.x, 1.0);
        vec3 sdr = applyTone(color, tonemapper);
        vec3 extended = applyTone(color / peak, tonemapper) * peak;
        float w = smoothstep(0.5, 0.95, max(sdr.r, max(sdr.g, sdr.b)));
        vec3 hdr = mix(sdr, max(sdr, extended), w);
        // Lo que sigue al tono y mezcla los canales (saturacion y viveza), con
        // los mismos pesos en los dos: un look en blanco y negro no saca luces
        // de color en HDR. La ganancia es HDR / SDR por canal (0..pico): la
        // salida multiplica por ella la imagen ya gradada (LUT, vineta), y con
        // esas dos neutras el resultado es el tono HDR.
        vec3 s = max(mix(vec3(luminance(sdr)), sdr, settings.tone.z), vec3(0.0));
        vec3 h = max(mix(vec3(luminance(hdr)), hdr, settings.tone.z), vec3(0.0));
        float chroma = max(s.r, max(s.g, s.b)) - min(s.r, min(s.g, s.b));
        float vibrance = 1.0 + settings.look.x * (1.0 - chroma);
        s = min(max(mix(vec3(luminance(s)), s, vibrance), vec3(0.0)), vec3(1.0));
        h = min(max(mix(vec3(luminance(h)), h, vibrance), vec3(0.0)), vec3(peak));
        vec3 gain = vec3(1.0);
        for (int i = 0; i < 3; ++i) {
            gain[i] = s[i] > 1e-4 ? clamp(h[i] / s[i], 0.0, peak) : 1.0;
        }
        // Daltonismo (mezcla los canales despues): una ganancia comun, la de
        // la luminancia, segun la fuerza del filtro.
        if (int(settings.color_filter.w + 0.5) > 0) {
            float lum_gain = clamp(luminance(h) / max(luminance(s), 1e-4), 1.0, peak);
            gain = mix(gain, vec3(lum_gain), clamp(settings.lift.w, 0.0, 1.0));
        }
        out_color = vec4(gain, 1.0);
        return;
    }
#endif
    color = applyTone(color, tonemapper);

    // --- Saturacion y viveza ---
    color = max(mix(vec3(luminance(color)), color, settings.tone.z), vec3(0.0));
    float chroma = max(color.r, max(color.g, color.b)) - min(color.r, min(color.g, color.b));
    color = max(mix(vec3(luminance(color)), color, 1.0 + settings.look.x * (1.0 - chroma)),
                vec3(0.0));
    color = min(color, vec3(1.0));

    // --- LUT 3D (.cube) ---
    // Las LUT de Resolve / Photoshop se hacen sobre la imagen codificada en
    // sRGB: se codifica, se lee (con medio texel de margen en cada borde para
    // que 0 y 1 caigan en el centro de los texels de los extremos) y se
    // vuelve a lineal.
    if (settings.lut_min.w > 0.0) {
        vec3 encoded = mix(color * 12.92, 1.055 * pow(color, vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), color));
        vec3 t = clamp((encoded - settings.lut_min.xyz) / max(settings.lut_max.xyz - settings.lut_min.xyz, vec3(1e-6)),
                       0.0, 1.0);
        float n = max(settings.lut_max.w, 2.0);
        vec3 graded = textureLod(color_lut, t * ((n - 1.0) / n) + 0.5 / n, 0.0).rgb;
        graded = clamp(graded, 0.0, 1.0);
        graded = mix(graded / 12.92, pow((graded + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), graded));
        color = mix(color, graded, clamp(settings.lut_min.w, 0.0, 1.0));
    }

    // --- Accesibilidad: daltonismo (Machado et al. 2009, severidad total) ---
    // color_filter.w = modo, lift.w = fuerza, gamma.w = 1 corregir / 0 simular.
    int cb_mode = int(settings.color_filter.w + 0.5);
    if (cb_mode > 0) {
        vec3 sim;
        if (cb_mode == 1) {
            sim = color * mat3(vec3(0.152286, 1.052583, -0.204868), vec3(0.114503, 0.786281, 0.099216),
                               vec3(-0.003882, -0.048116, 1.051998));
        } else if (cb_mode == 2) {
            sim = color * mat3(vec3(0.367322, 0.860646, -0.227968), vec3(0.280085, 0.672501, 0.047413),
                               vec3(-0.011820, 0.042940, 0.968881));
        } else if (cb_mode == 3) {
            sim = color * mat3(vec3(1.255528, -0.076749, -0.178779), vec3(-0.078411, 0.930809, 0.147602),
                               vec3(0.004733, 0.691367, 0.303900));
        } else {
            sim = vec3(luminance(color));
        }
        vec3 filtered = sim;
        if (settings.gamma.w > 0.5) {
            // Daltonizar: lo que no se distingue se lleva a canales que si.
            vec3 err = color - sim;
            filtered = color + vec3(0.0, err.r * 0.7 + err.g, err.r * 0.7 + err.b);
            if (cb_mode == 3) filtered = color + vec3(err.b * 0.7 + err.r, err.b * 0.7 + err.g, 0.0);
            if (cb_mode == 4) filtered = color;  // no hay color que devolver
        }
        color = clamp(mix(color, filtered, settings.lift.w), 0.0, 1.0);
    }

    // --- Vineta ---
    // Con suavidad 0.5 es la de siempre (lineal con la distancia al
    // cuadrado); menos suavidad = borde mas definido, mas = mas extendida.
    float falloff = clamp(dot(centered, centered) * 2.0, 0.0, 1.0);
    float exponent = exp2((0.5 - settings.look.z) * 2.0);
    float vignette = clamp(1.0 - settings.look.y * 0.5 * pow(falloff, exponent), 0.0, 1.0);
    color = mix(settings.vignette_color.rgb, color, vignette);

    // --- Salida en sRGB (la swapchain es UNORM: la curva va a mano) ---
    // La curva sRGB exacta (tramo lineal cerca del negro), la que espera el
    // monitor. Con una gamma 2.2 pura las sombras salian levantadas y lavadas.
    color = mix(color * 12.92, 1.055 * pow(color, vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), color));

    // --- Grano de pelicula (en la imagen ya codificada, como en una foto) ---
    // Simetrico y con amplitud 0 en el negro: sumado en lineal y recortado en
    // 0, solo sobrevivia la mitad positiva y levantaba los negros (~+10/255).
    if (settings.film.x > 0.0) {
        vec2 pixel = gl_FragCoord.xy + vec2(settings.film.y * 37.0, settings.film.y * 17.0);
        float grain = hash12(pixel) - 0.5;
        float l = luminance(color);
        float response = smoothstep(0.0, 0.1, l) * (1.0 - 0.65 * smoothstep(0.6, 1.0, l));
        color = clamp(color + grain * settings.film.x * 0.25 * response, 0.0, 1.0);
    }
    color += (hash12(gl_FragCoord.xy) - 0.5) / 255.0;

    out_color = vec4(color, 1.0);
}
