#ifndef CRAMION_VK_POST_PROCESS_SETTINGS_H
#define CRAMION_VK_POST_PROCESS_SETTINGS_H

// CONTRATO COMPARTIDO: lo aplica VulkanRenderer::setPostProcess() y lo rellena
// el componente PostProcessing de CramionCore (como el Volume de Unity).

#include "CramionFX/core/Math.h"
#include "CramionFX/vk/RenderPipeline.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>

namespace cramion::gfx {

enum class Tonemapper : std::int32_t {
    Neutral = 0,  // Khronos PBR Neutral (por defecto)
    Aces = 1,     // ACES (ajuste de Stephen Hill)
    None = 2,     // lineal recortado (para depurar)
    // AgX base (Blender 4): respuesta de pelicula, luces fuertes que se
    // desaturan como en camara. Neutro y plano: pensado para gradar encima.
    Agx = 3,
    // AgX + look "Punchy" suave y exposicion igualada a ACES: fotografico.
    AgxPunchy = 4,
};

// El post-procesado propio del pipeline PSX (RenderPipeline.h): lo que lleva la
// escena cuando se dibuja con el, en lugar de la gradacion, la vineta, el bloom
// y la lente del realista. De fabrica no cambia nada. Va en la imagen de pocas
// lineas y antes de los bits y la trama (shaders/psx_post.frag): un degradado
// sale a bandas y el ruido, en pixeles gordos, como salian entonces.
//
// La exposicion y el tonemapping son los de la escena en los dos pipelines, y
// los mandos de la tecnica (lineas, temblor, triangulos, televisor...) son del
// proyecto: PsxSettings.
//
// Lo que se mide en pixeles y en lineas es de una imagen de 240 lineas: con mas,
// se ve igual de grande.
struct PsxPostSettings {
    // --- Color ---
    // Sumar tambien la gradacion, la LUT y la vineta del realista.
    bool scene_grading = false;
    float brightness = 1.0f;  // 1 = sin cambio
    float contrast = 1.0f;
    float saturation = 1.0f;  // 0 = grises
    float gamma = 1.0f;       // mas = medios mas claros
    core::Vec3 tint{1.0f, 1.0f, 1.0f};
    // A dos tintas: la imagen en grises, entre estos dos colores (sRGB).
    float duotone = 0.0f;
    core::Vec3 duotone_dark{0.07f, 0.05f, 0.04f};
    core::Vec3 duotone_light{0.93f, 0.85f, 0.66f};
    // Resplandor de lo brillante.
    float bloom = 0.0f;
    float bloom_threshold = 0.65f;
    float vignette = 0.0f;
    core::Vec3 vignette_color{0.0f, 0.0f, 0.0f};

    // --- Senal ---
    float noise = 0.0f;     // ruido por pixel de la imagen
    float fringe = 0.0f;    // cuanto se separan el rojo y el azul (pixeles)
    float vhs = 0.0f;       // cinta de video: lineas que bailan, color corrido y ruido de cabezal
    bool interlace = false; // cada imagen solo renueva la mitad de las lineas
    // --- Movimiento ---
    // Imagenes por segundo (0 = todas): la imagen se queda quieta entre una y
    // otra; el juego y su interfaz siguen a su ritmo.
    std::int32_t frame_rate = 0;
    // Estela: lo que queda de la imagen anterior al cabo de 1/30 s.
    float ghosting = 0.0f;
    // Ondas: cada linea se corre de lado (bajo el agua, calor, mareo).
    float wave = 0.0f;           // pixeles
    float wave_length = 40.0f;   // lineas de una onda
    float wave_speed = 0.5f;     // ondas por segundo
    // --- Transiciones (para los scripts: Graphics::setPost) ---
    std::int32_t mosaic = 1;     // lado de los cuadros, en pixeles (1 = sin mosaico)
    float fade = 0.0f;           // 0 = la imagen, 1 = todo del color de abajo
    core::Vec3 fade_color{0.0f, 0.0f, 0.0f};

    // --- Niebla y ambiente de la escena ---
    // En vez de los del proyecto (PsxSettings).
    bool own_fog = false;
    float fog = 1.0f;
    float fog_start = 5.0f;
    float fog_end = 40.0f;
    bool fog_sky_color = false;
    core::Vec3 fog_color{0.35f, 0.38f, 0.42f};  // sRGB
    float ambient = 1.0f;  // multiplica la luz del ambiente del proyecto
    // Al mezclar volumenes (los pone blendPostProcess, no se guardan): cuanto
    // cuenta la niebla propia frente a la del proyecto, y cuanto es del color
    // del cielo (0..1; menos de 0 = lo que diga fog_sky_color).
    float own_fog_weight = 1.0f;
    float fog_sky_weight = -1.0f;
};

// La niebla y el ambiente con los que se dibuja: los del proyecto
// (PsxSettings), los de la escena o, a medio camino entre dos volumenes, la
// mezcla de los dos.
struct PsxAir {
    float amount = 0.0f;  // 0..1
    float start = 0.0f;   // m
    float end = 1.0f;
    float sky = 1.0f;     // cuanto es del color del cielo (0..1)
    core::Vec3 color{};   // el suyo, lineal
    float ambient = 1.0f;
};
inline PsxAir psxAir(const PsxSettings& project, const PsxPostSettings& scene) {
    const auto linear = [](float value) { return std::pow(std::max(value, 0.0f), 2.2f); };
    const auto finite = [](float value, float fallback) { return value == value ? value : fallback; };
    PsxAir air;
    air.amount = project.fog;
    air.start = project.fog_start;
    air.end = project.fog_end;
    air.sky = project.fog_sky_color ? 1.0f : 0.0f;
    air.color = core::Vec3{linear(project.fog_color[0]), linear(project.fog_color[1]), linear(project.fog_color[2])};
    air.ambient = project.ambient * std::clamp(finite(scene.ambient, 1.0f), 0.0f, 16.0f);
    const float weight = scene.own_fog ? std::clamp(finite(scene.own_fog_weight, 1.0f), 0.0f, 1.0f) : 0.0f;
    if (weight > 0.0f) {
        const auto blend = [weight](float from, float to) { return from + (to - from) * weight; };
        const float start = std::clamp(finite(scene.fog_start, 5.0f), 0.0f, 100000.0f);
        air.amount = blend(air.amount, std::clamp(finite(scene.fog, 1.0f), 0.0f, 1.0f));
        air.start = blend(air.start, start);
        air.end = blend(air.end, std::max(finite(scene.fog_end, 40.0f), start + 0.1f));
        const float sky = finite(scene.fog_sky_weight, -1.0f);
        air.sky = blend(air.sky, sky < 0.0f ? (scene.fog_sky_color ? 1.0f : 0.0f) : std::min(sky, 1.0f));
        air.color = core::Vec3{blend(air.color.x, linear(scene.fog_color.x)), blend(air.color.y, linear(scene.fog_color.y)),
                               blend(air.color.z, linear(scene.fog_color.z))};
    }
    air.end = std::max(air.end, air.start + 0.1f);
    return air;
}

// true si psx_post.frag dejaria la imagen como esta y no hace falta. (La cinta
// de video y el fundido no cuentan: van en el pase final, psx_present.frag.)
inline bool psxPostNeutral(const PsxPostSettings& p) {
    return p.brightness == 1.0f && p.contrast == 1.0f && p.saturation == 1.0f && p.gamma == 1.0f && p.tint.x == 1.0f &&
           p.tint.y == 1.0f && p.tint.z == 1.0f && p.duotone <= 0.0f && p.bloom <= 0.0f && p.vignette <= 0.0f &&
           p.noise <= 0.0f && p.fringe <= 0.0f && !p.interlace && p.frame_rate <= 0 && p.ghosting <= 0.0f && p.wave <= 0.0f &&
           p.mosaic <= 1;
}

// Todo lo configurable del post-proceso y de los efectos de pantalla. Los
// valores por defecto son los que el motor usaba hasta ahora (asi la imagen
// no cambia si nadie los toca).
struct PostProcessSettings {
    // --- Exposicion ---
    bool auto_exposure = true;
    float exposure_compensation = 0.0f;  // EV (tambien con la manual)
    float manual_exposure = 1.0f;        // multiplicador con auto_exposure = false
    // Limites de seguridad de la auto-exposicion, en EV (log2 del
    // multiplicador). La noche ya no depende del tope: por encima de 0.75 EV
    // solo se adapta una parte (exposure_average.comp), asi que una noche
    // con luna queda en ~x3 y una farola en la vista la baja. 2 = como mucho
    // 4 veces mas claro (noche sin luna); -4 = 16 veces mas oscuro.
    float min_ev = -4.0f;
    float max_ev = 2.0f;
    float adaptation_speed_up = 3.0f;    // hacia una escena mas brillante (por segundo)
    float adaptation_speed_down = 1.2f;  // hacia una escena mas oscura
    // Vision nocturna del ojo (efecto Purkinje): con poca luz ven los
    // bastones, que no distinguen colores y son mas sensibles al azul. La
    // noche se ve gris azulada y lo que ilumina una farola conserva su
    // color. 0 = apagada, 1 = la del ojo.
    float night_vision = 1.0f;

    // --- Tonemapping ---
    Tonemapper tonemapper = Tonemapper::Neutral;

    // --- Bloom ---
    bool bloom = true;
    float bloom_intensity = 0.06f;
    float bloom_threshold = 0.0f;  // luminancia desde la que brilla (0 = todo)
    float bloom_scatter = 1.0f;    // radio del filtro de subida (0.5..2)
    core::Vec3 bloom_tint{1.0f, 1.0f, 1.0f};

    // --- Gradacion de color ---
    float temperature = 0.0f;  // -100 (frio) .. 100 (calido), balance de blancos
    float tint = 0.0f;         // -100 (verde) .. 100 (magenta)
    float contrast = 1.08f;    // 1 = sin cambio
    float saturation = 1.12f;  // 1 = sin cambio, 0 = blanco y negro
    float vibrance = 0.25f;    // satura mas lo apagado
    core::Vec3 color_filter{1.0f, 1.0f, 1.0f};
    core::Vec3 lift{0.0f, 0.0f, 0.0f};   // sombras (suma)
    core::Vec3 gamma{1.0f, 1.0f, 1.0f};  // medios (potencia)
    core::Vec3 gain{1.0f, 1.0f, 1.0f};   // luces (multiplica)
    // LUT 3D (.cube, como la de Resolve o Photoshop) sobre la imagen ya con
    // el tono, en sRGB. Ruta del archivo (RenderSync la pasa absoluta al
    // renderizador); vacia = ninguna. `color_lut_intensity` mezcla con la
    // imagen sin LUT (0 = sin efecto).
    std::string color_lut;
    float color_lut_intensity = 1.0f;

    // --- Vineta ---
    bool vignette = true;
    float vignette_intensity = 0.35f;
    float vignette_smoothness = 0.5f;
    core::Vec3 vignette_color{0.0f, 0.0f, 0.0f};

    // --- Lente ---
    float chromatic_aberration = 0.0f;  // 0..1
    float film_grain = 0.0f;            // 0..1
    // Distorsion de la lente: > 0 barril (gran angular), < 0 cojin (tele).
    float lens_distortion = 0.0f;       // -1..1
    // Destellos del sol en la lente (fantasmas, halo y estrella): 0 = no.
    float lens_flare = 0.0f;            // 0..2
    // Gotas de lluvia en la lente cuando llueve y la camara esta a la intemperie.
    bool rain_on_lens = true;
    float rain_on_lens_amount = 1.0f;   // 0..2

    // --- Motion blur (camara y objetos, con los vectores de movimiento) ---
    bool motion_blur = false;
    // Fraccion del frame que el obturador esta abierto (0.5 = 180 grados).
    float motion_blur_intensity = 0.5f;
    // Tope del rastro, en fraccion del alto de la pantalla.
    float motion_blur_max = 0.05f;

    // --- Profundidad de campo (bokeh con la formula de una lente real) ---
    bool depth_of_field = false;
    bool dof_auto_focus = false;        // enfoca lo que hay en el centro de la pantalla
    float dof_focus_distance = 10.0f;   // metros
    // Autoenfoque: lo rapido que sigue lo que hay en el centro (1/s; el
    // enfoque viaja como el de una lente en vez de saltar). 3 = ~0.4 s.
    float dof_focus_speed = 3.0f;
    float dof_aperture = 5.6f;          // numero f (menos = mas desenfoque)
    float dof_focal_length = 50.0f;     // milimetros (mas = mas desenfoque)

    // --- Rayos de luz del sol (pantalla) ---
    bool light_shafts = true;
    float light_shaft_intensity = 1.0f;

    // --- Antialiasing ---
    bool fxaa = true;
    // Nitidez adaptativa al contraste tras el FXAA (0 = nada, 1 = fuerte).
    float sharpen = 0.0f;

    // --- Efectos de pantalla (on/off y parametros principales) ---
    bool ambient_occlusion = true;
    bool global_illumination = true;
    bool reflections = true;
    bool volumetric_light = true;
    // Sombras de contacto del sol (rayo corto en pantalla): sombras pequenas
    // que las cascadas no resuelven. Largo del rayo en metros.
    bool contact_shadows = true;
    float contact_shadow_length = 0.5f;
    // Hasta donde llegan (m): se funden en el ultimo tercio, y nunca pasan de
    // donde se desvanecen las cascadas.
    float contact_shadow_distance = 60.0f;
    // Polvo del aire (1/m). 0.004 es una bruma ligera (~1 km de visibilidad).
    // El aire limpio real ronda 1e-5..1e-4 /m; en la practica 0.0005..0.001
    // si se quieren seguir viendo los rayos de sol entre los arboles. (Era
    // 0.02: con el cielo iluminando el polvo, a 30 m ya tapaba la mitad de la
    // escena: todo se veia lechoso.)
    float volumetric_density = 0.004f;
    float volumetric_anisotropy = 0.6f;
    // Tramo del rayo con polvo (m desde la camara): antes de `min` el aire
    // esta limpio y mas alla de `max` no se calcula (cada borde se funde en
    // un 10% del tramo, sin corte). Mas lejos = rayos de sol mas largos pero
    // tramos mas gruesos (el rayo sigue teniendo volumetric_steps pasos).
    float volumetric_min_distance = 0.0f;
    float volumetric_max_distance = 60.0f;
    // Niebla por altura: densidad a la altura 0 (1/m) y lo rapido que se
    // aclara al subir (1/m). La de siempre es fina para escenarios pequenos;
    // un mundo abierto de kilometros necesita mucha menos.
    float fog_density = 0.0018f;
    float fog_height_falloff = 0.08f;
    // Tramo del rayo con niebla por altura (m desde la camara): la niebla
    // empieza a acumularse en `min` y deja de hacerlo en `max` (0 = sin
    // limite). Con min se despeja lo cercano sin quitar la del horizonte.
    float fog_min_distance = 0.0f;
    float fog_max_distance = 0.0f;
    // Con la luz volumetrica encendida, la niebla por altura es aire de verdad
    // hasta fog_volume_distance (AirVolume.h): la iluminan el sol, el cielo y
    // las lamparas, con la sombra de lo que los tapa. Lo de aqui abajo cambia
    // como es, no cuanta hay (la cantidad es siempre la de la formula).
    // Altura (m) a la que la niebla tiene su densidad: por debajo es mas
    // espesa y por encima se aclara.
    float fog_base_height = 0.0f;
    // Cuanto se rompe en bancos y jirones: 0 lisa, 1 bancos separados con aire
    // limpio en medio. Y lo que miden (m). De fabrica, suaves: es lo que gana
    // una escena guardada antes de que los hubiera. Las que se crean en el
    // editor llevan la niebla de newSceneFog (ModelInstantiation.h).
    float fog_banks = 0.4f;
    float fog_bank_size = 60.0f;
    // Viento que la arrastra (m/s).
    core::Vec3 fog_wind{1.4f, 0.0f, 0.6f};
    core::Vec3 fog_color{1.0f, 1.0f, 1.0f};  // sRGB
    // Hacia donde dispersa: 0 por igual, cerca de 1 casi toda hacia delante
    // (mirando al sol brilla y de espaldas queda azulada).
    float fog_anisotropy = 0.72f;
    // Cuanto tapa el cielo de arriba (0..1). En el horizonte, entero siempre.
    float fog_sky = 0.2f;
    float fog_volume_distance = 250.0f;
    // Calidad del volumen del aire: 32 = 96 rebanadas, 16 = 64, 8 = 40. El
    // presupuesto adaptativo lo baja en vez de apagarlo: si lo apagaba, solo
    // volvia cuando el frame se abarataba (mirando al cielo o al sol).
    int volumetric_steps = 32;

    // --- Luz fisica (preset Fotorrealista) ---
    // Apagada por defecto: las escenas de antes se ven igual.
    // Sol fisico: el color y la intensidad del sol salen de la luz que la
    // atmosfera deja llegar al suelo (la misma de sky_lut.frag: Rayleigh, Mie
    // y ozono), como el "Atmosphere Sun Light" de Unreal: blanco calido a
    // mediodia, dorado y mas tenue al atardecer, rojo al ponerse. El color y
    // la intensidad de la Luz direccional no cuentan (su direccion, sus
    // sombras y sus capas si); la luna sigue igual.
    bool physical_sun = false;
    // Cielo fisico: el de la atmosfera (con su sol, las nubes volumetricas del
    // Sky y su luz ambiente) en vez de la foto HDR o el degradado del Sky.
    bool physical_sky = false;
    // Perspectiva aerea: el aire entre la camara y lo lejano (Rayleigh azula,
    // Mie blanquea; menos aire cuanto mas alto; aerial_perspective.glsl).
    // 0 = no, 1 = dia muy limpio (se ve a ~80 km), 2 = dia normal (~40 km),
    // 4 = calima (~20 km).
    float aerial_perspective = 0.0f;
    // Cuanto se adapta la auto-exposicion a lo que es mas oscuro que un dia
    // de sol: 1 = todo (un interior o un dia nublado quedan tan claros como
    // el sol, lo de siempre); 0.7 = como el ojo: la sombra y lo cubierto
    // siguen algo mas oscuros que lo soleado.
    float exposure_adaptation = 1.0f;

    // --- Calidad que baja el presupuesto adaptativo (FrameBudget::apply) ---
    // Como volumetric_steps: no se guardan en la escena ni las mezclan los
    // volumenes (siempre parten de estos valores).
    // Luces puntuales y focos dentro de la luz volumetrica (false: solo el sol
    // y el cielo; con muchas luces era casi todo su coste).
    bool volumetric_local_lights = true;
    // Muestras por pixel de la profundidad de campo y del motion blur
    // (camera_fx.frag; como mucho 64 y 24).
    int dof_samples = 64;
    int motion_blur_samples = 24;
    // Nubes volumetricas (cloud_trace.comp): pasos maximos por rayo (de ellos
    // sale lo fino que se mira cada nube) y cada cuantos frames se rehace su
    // mapa de sombra.
    int cloud_steps = 128;
    int cloud_shadow_interval = 1;
    // Fuego y humo (VulkanRenderer::setFireQuality). Simulados (FireVolumes) o, con
    // false, el dibujo de siempre (FirePass): el modo compatible, la calidad Baja...
    bool fire_simulated = true;
    // Simulados: 0 lo minimo .. 3 ultra. Celdas de la rejilla, cuantos fuegos con la
    // suya y pasos por rayo.
    int fire_quality = 2;

    // --- Rendimiento ---
    // LODs automaticos: cada objeto estatico se dibuja (tambien en las
    // sombras) con el nivel mas simple cuyo error en pantalla no pasa de
    // `lod_pixel_error` pixeles. Mas alto = mas rapido y menos detalle lejos.
    bool lods = true;
    float lod_pixel_error = 1.0f;

    // --- Pipeline PSX ---
    PsxPostSettings psx;
};

}  // namespace cramion::gfx

#endif  // CRAMION_VK_POST_PROCESS_SETTINGS_H
