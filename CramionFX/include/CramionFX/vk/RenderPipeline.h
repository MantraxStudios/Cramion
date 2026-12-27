#ifndef CRAMION_VK_RENDER_PIPELINE_H
#define CRAMION_VK_RENDER_PIPELINE_H

// Con que pipeline se dibuja la escena. Se cambia en marcha
// (VulkanRenderer::setRenderPipeline): sin recargar la escena, los modelos ni
// las texturas, y de vuelta el realista queda como estaba.
//
//   Realistic   el de siempre: PBR, GI, trazado de rayos, reflejos, TAA...
//   Psx         el aspecto de una consola de 1994, sobre la misma escena: una
//               imagen de pocas lineas con pixeles nitidos, vertices que caen
//               en la rejilla de pixeles, texturas sin filtrar y sin
//               correccion de perspectiva, luz por vertice, color de 15 bits
//               con su trama y niebla recta. Ver shaders/psx_common.glsl.
//
// Aqui van los mandos de la tecnica, que son de todo el proyecto. Lo que es de
// cada escena (el color, el ruido, los fundidos, una niebla suya) va en el
// post-procesado, con sus volumenes: PsxPostSettings (PostProcessSettings.h).

#include <algorithm>
#include <cstdint>
#include <string_view>

namespace cramion::gfx {

enum class RenderPipeline : std::int32_t { Realistic = 0, Psx = 1 };

// Nombre en los ajustes (Graphics.ini, Graphics::set, --graphics pipeline=...).
inline const char* renderPipelineName(RenderPipeline pipeline) {
    return pipeline == RenderPipeline::Psx ? "psx" : "realistic";
}
inline bool renderPipelineFromName(std::string_view name, RenderPipeline& out) {
    if (name == "psx" || name == "ps1" || name == "1") {
        out = RenderPipeline::Psx;
        return true;
    }
    if (name == "realistic" || name == "0") {
        out = RenderPipeline::Realistic;
        return true;
    }
    return false;
}

// Los mandos del pipeline PSX. De fabrica, como salia en la consola; cada uno
// se puede suavizar por separado.
struct PsxSettings {
    // --- Imagen ---
    // Lineas de la imagen (el ancho sale de la proporcion de la ventana). La
    // consola daba 240; 480 es su modo de alta resolucion. La interfaz del
    // juego va siempre a la resolucion de la ventana.
    std::int32_t lines = 240;
    // Bits por canal (3..8; 8 = todos) y cantidad de trama (0..1).
    std::int32_t color_bits = 5;
    float dither = 1.0f;

    // --- Geometria ---
    // Triangulos que se dibujan como mucho de cada modelo; 0 = todos. Los que
    // tienen mas se simplifican al vuelo a ese numero (asset::limitTriangles): no
    // hace falta rehacer los de un juego hecho. Un personaje de entonces tenia
    // unos 500.
    std::int32_t triangles = 0;
    // Punto fijo: la consola no tenia numeros con decimales, asi que sus
    // vertices solo podian estar en una rejilla. Son dos:
    //   vertex_snap   la de la pantalla, en pixeles de la imagen: 1 = como la
    //                 consola, mas = tiemblan mas, 0 = sin ajustar;
    //   fixed_point   la del espacio de la camara, en metros: lo cercano baila
    //                 mucho mas que lo lejano. 0 = sin ella.
    float vertex_snap = 1.0f;
    float fixed_point = 0.0f;
    // Sin Z-buffer: la consola no guardaba la profundidad de cada pixel.
    // Repartia los poligonos en una tabla de huecos segun lo lejos que estaban
    // y los pintaba de atras a delante. Esto son los metros de cada hueco: lo
    // que cae en el mismo se tapa por el orden en que se dibuja y, al moverse,
    // unos poligonos saltan delante de otros. 0 = Z-buffer, sin ese fallo.
    float depth_sort = 0.0f;
    // Distancia de dibujo (m): mas alla no se dibuja nada; 0 = hasta donde
    // llegue la niebla o la camara.
    float draw_distance = 0.0f;

    // --- Texturas ---
    // Cuanto se tuercen las texturas (mapeo afin): 1 = como la consola, 0 = rectas.
    float affine = 1.0f;
    // Lado maximo de las texturas; 0 = el suyo. Las que son mas grandes usan
    // el mip que cabe: no hace falta reducir las de un juego hecho.
    std::int32_t texture_size = 128;
    // Mips de lejos: menos hormigueo. La consola no tenia.
    bool texture_mips = false;

    // --- Luz ---
    // Luz por vertice (Gouraud) o, sin ella, por pixel.
    bool vertex_lighting = true;
    // Caras planas: un solo tono por triangulo, sin suavizar entre vertices.
    // Los modelos, el suelo y los bloques; las hojas y la hierba, como siempre.
    bool flat_shading = false;
    // Luces locales que cuentan a la vez, las que mas alumbran cerca de la
    // camara. La consola daba 3 por vertice.
    std::int32_t lights = 32;
    // Sombras del sol con los mapas de siempre. La consola no las tenia:
    // apagadas ahorran su coste.
    bool shadows = true;
    // Luz del ambiente (multiplica la del cielo).
    float ambient = 1.0f;

    // --- Niebla ---
    // Niebla recta entre dos distancias (m): cantidad 0..1. Del color del cielo
    // en cada direccion o de uno fijo (sRGB), que tapa tambien el cielo.
    float fog = 1.0f;
    float fog_start = 40.0f;
    float fog_end = 160.0f;
    bool fog_sky_color = true;
    float fog_color[3] = {89.0f / 255.0f, 97.0f / 255.0f, 107.0f / 255.0f};  // #59616B (cabe en 8 bits: se guarda asi)

    // --- Televisor ---
    // Televisor de tubo (0..1): 0 = apagado. Lo de abajo es cuanto pone cada
    // parte, y todas se multiplican por el.
    float crt = 0.0f;
    float crt_curve = 1.0f;      // el cristal curvo
    float crt_scanlines = 1.0f;  // las lineas de barrido
    float crt_phosphor = 1.0f;   // las franjas rojas, verdes y azules
    float crt_bleed = 1.0f;      // el sangrado del color en la senal

    friend bool operator==(const PsxSettings&, const PsxSettings&) = default;
};

// Con los limites que aguanta el pipeline (lo escribe el usuario a mano en un
// .ini, un script o la consola: tambien los NaN).
inline PsxSettings clampPsxSettings(PsxSettings s) {
    const PsxSettings standard;
    const auto within = [](float value, float low, float high, float fallback) {
        return value == value ? std::clamp(value, low, high) : fallback;
    };
    s.lines = std::clamp(s.lines, 120, 1080);
    s.triangles = s.triangles <= 0 ? 0 : std::clamp(s.triangles, 32, 1000000);
    s.vertex_snap = within(s.vertex_snap, 0.0f, 8.0f, standard.vertex_snap);
    s.fixed_point = within(s.fixed_point, 0.0f, 1.0f, standard.fixed_point);
    s.depth_sort = within(s.depth_sort, 0.0f, 10.0f, standard.depth_sort);
    s.draw_distance = within(s.draw_distance, 0.0f, 100000.0f, standard.draw_distance);
    s.lights = std::clamp(s.lights, 0, 32);
    s.affine = within(s.affine, 0.0f, 1.0f, standard.affine);
    s.texture_size = s.texture_size <= 0 ? 0 : std::clamp(s.texture_size, 8, 8192);
    s.color_bits = std::clamp(s.color_bits, 3, 8);
    s.dither = within(s.dither, 0.0f, 1.0f, standard.dither);
    s.fog = within(s.fog, 0.0f, 1.0f, standard.fog);
    s.fog_start = within(s.fog_start, 0.0f, 100000.0f, standard.fog_start);
    s.fog_end = std::max(within(s.fog_end, 0.0f, 100000.0f, standard.fog_end), s.fog_start + 0.01f);
    for (int i = 0; i < 3; ++i) s.fog_color[i] = within(s.fog_color[i], 0.0f, 1.0f, standard.fog_color[i]);
    s.ambient = within(s.ambient, 0.0f, 8.0f, standard.ambient);
    s.crt = within(s.crt, 0.0f, 1.0f, standard.crt);
    s.crt_curve = within(s.crt_curve, 0.0f, 2.0f, standard.crt_curve);
    s.crt_scanlines = within(s.crt_scanlines, 0.0f, 1.0f, standard.crt_scanlines);
    s.crt_phosphor = within(s.crt_phosphor, 0.0f, 1.0f, standard.crt_phosphor);
    s.crt_bleed = within(s.crt_bleed, 0.0f, 2.0f, standard.crt_bleed);
    return s;
}

// La imagen virtual para una salida de `width` x `height`: nunca mas lineas que
// la ventana y al menos un pixel de ancho.
struct PsxExtent {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};
inline PsxExtent psxExtent(const PsxSettings& settings, std::uint32_t width, std::uint32_t height) {
    const std::uint32_t out_w = std::max(width, 1u);
    const std::uint32_t out_h = std::max(height, 1u);
    const std::uint32_t lines = std::min(static_cast<std::uint32_t>(std::max(settings.lines, 1)), out_h);
    const double columns = static_cast<double>(out_w) * static_cast<double>(lines) / static_cast<double>(out_h);
    return PsxExtent{std::max(static_cast<std::uint32_t>(columns + 0.5), 1u), lines};
}

}  // namespace cramion::gfx

#endif  // CRAMION_VK_RENDER_PIPELINE_H
