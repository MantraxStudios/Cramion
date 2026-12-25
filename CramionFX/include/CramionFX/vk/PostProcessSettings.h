#ifndef CRAMION_VK_POST_PROCESS_SETTINGS_H
#define CRAMION_VK_POST_PROCESS_SETTINGS_H

// CONTRATO COMPARTIDO: lo aplica VulkanRenderer::setPostProcess() y lo rellena
// el componente PostProcessing de CramionCore (como el Volume de Unity).

#include "CramionFX/core/Math.h"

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

    // --- Rendimiento ---
    // LODs automaticos: cada objeto estatico se dibuja (tambien en las
    // sombras) con el nivel mas simple cuyo error en pantalla no pasa de
    // `lod_pixel_error` pixeles. Mas alto = mas rapido y menos detalle lejos.
    bool lods = true;
    float lod_pixel_error = 1.0f;
};

}  // namespace cramion::gfx

#endif  // CRAMION_VK_POST_PROCESS_SETTINGS_H
