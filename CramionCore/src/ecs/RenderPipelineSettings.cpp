#include "CramionCore/ecs/RenderPipelineSettings.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace cramion::ecs {

namespace {

const gfx::PsxSettings kStandard{};

// Se guarda en el Graphics.ini (del proyecto o del jugador), no en CVars.json:
// un Play del editor no debe dejar el juego exportado con otro pipeline.
cvar::CVar<int> g_pipeline("render.Pipeline", 0,
                           "Pipeline de dibujo: 0 realista, 1 PSX (el aspecto de una consola de 1994 sobre la misma "
                           "escena). Se cambia en marcha, sin recargar nada",
                           cvar::None, 0, 1);
cvar::CVar<int> g_lines("render.psx.Lines", kStandard.lines,
                        "Lineas de la imagen PSX (el ancho sale de la proporcion de la ventana). La consola daba 240; "
                        "480 es su modo de alta resolucion. La interfaz va siempre a la resolucion de la ventana",
                        cvar::None, 120, 1080);
cvar::CVar<int> g_triangles("render.psx.Triangles", kStandard.triangles,
                            "Triangulos de cada modelo como mucho; 0 = todos. Los que tienen mas se simplifican solos en "
                            "segundo plano, tambien los personajes animados. Un personaje de entonces tenia unos 500",
                            cvar::None, 0, 1000000);
cvar::CVar<float> g_vertex_snap("render.psx.VertexSnap", kStandard.vertex_snap,
                                "Punto fijo en la pantalla: la rejilla a la que caen los vertices, en pixeles de esa imagen. "
                                "1 como la consola, que solo daba coordenadas enteras; mas = tiemblan mas, 0 = sin temblor",
                                cvar::None, 0.0f, 8.0f);
cvar::CVar<float> g_fixed_point("render.psx.FixedPoint", kStandard.fixed_point,
                                "Punto fijo en el espacio: la rejilla de los vertices delante de la camara, en metros. Lo "
                                "cercano baila mucho mas que lo lejano. 0,01 se nota, 0,05 es exagerado, 0 = sin ella",
                                cvar::None, 0.0f, 1.0f);
cvar::CVar<float> g_depth_sort("render.psx.DepthSort", kStandard.depth_sort,
                               "Sin Z-buffer: la consola ordenaba los poligonos enteros en huecos de profundidad. Esto son los "
                               "metros de cada hueco: lo que cae en el mismo se tapa por el orden de dibujo y al moverse unos "
                               "poligonos saltan delante de otros. 0,1 se nota en los detalles, 0,5 en todo; 0 = Z-buffer, sin "
                               "ese fallo",
                               cvar::None, 0.0f, 10.0f);
cvar::CVar<float> g_draw_distance("render.psx.DrawDistance", kStandard.draw_distance,
                                  "Distancia de dibujo (m): mas alla no se dibuja nada. 0 = hasta donde llegue la niebla o la "
                                  "camara",
                                  cvar::None, 0.0f, 5000.0f);
cvar::CVar<float> g_affine("render.psx.Affine", kStandard.affine,
                           "Cuanto se tuercen las texturas al no corregir la perspectiva: 1 como la consola, 0 rectas",
                           cvar::None, 0.0f, 1.0f);
cvar::CVar<int> g_texture_size("render.psx.TextureSize", kStandard.texture_size,
                               "Lado maximo de las texturas en texeles (se lee el mip que cabe); 0 = el suyo", cvar::None, 0, 8192);
cvar::CVar<bool> g_texture_mips("render.psx.TextureMips", kStandard.texture_mips,
                                "Mips de lejos: menos hormigueo. La consola no tenia");
cvar::CVar<int> g_color_bits("render.psx.ColorBits", kStandard.color_bits,
                             "Bits por canal de las texturas y de la imagen: 5 como la consola (15 bits), 8 = todos", cvar::None, 3, 8);
cvar::CVar<float> g_dither("render.psx.Dither", kStandard.dither,
                           "Trama de 4 x 4 que disimula los pocos colores: 1 como la consola, 0 sin ella", cvar::None, 0.0f, 1.0f);
cvar::CVar<bool> g_vertex_lighting("render.psx.VertexLighting", kStandard.vertex_lighting,
                                   "Luz por vertice (Gouraud), como la consola; sin ella, por pixel");
cvar::CVar<bool> g_flat_shading("render.psx.FlatShading", kStandard.flat_shading,
                                "Caras planas: un solo tono por triangulo, sin suavizar entre vertices. En los modelos, el "
                                "suelo y los bloques");
cvar::CVar<int> g_lights("render.psx.Lights", kStandard.lights,
                         "Luces locales que cuentan a la vez, las que mas alumbran cerca de la camara. La consola daba 3 por "
                         "vertice",
                         cvar::None, 0, 32);
cvar::CVar<bool> g_shadows("render.psx.Shadows", kStandard.shadows,
                           "Sombras del sol. La consola no las tenia: apagadas ahorran su coste");
cvar::CVar<float> g_fog("render.psx.Fog", kStandard.fog, "Cantidad de niebla (0..1)", cvar::None, 0.0f, 1.0f);
cvar::CVar<float> g_fog_start("render.psx.FogStart", kStandard.fog_start, "Donde empieza la niebla (m)", cvar::None, 0.0f, 5000.0f);
cvar::CVar<float> g_fog_end("render.psx.FogEnd", kStandard.fog_end, "Donde la niebla lo tapa todo (m)", cvar::None, 0.0f, 5000.0f);
cvar::CVar<bool> g_fog_sky_color("render.psx.FogSkyColor", kStandard.fog_sky_color,
                                 "La niebla, del color del cielo en cada direccion: no se ve donde acaba el mundo. Sin "
                                 "esto, de FogColor, que tapa tambien el cielo");
cvar::CVar<std::string> g_fog_color("render.psx.FogColor", hexColor(kStandard.fog_color), "Color propio de la niebla (#RRGGBB)");
cvar::CVar<float> g_ambient("render.psx.Ambient", kStandard.ambient, "Luz del ambiente: multiplica la del cielo", cvar::None, 0.0f, 8.0f);
cvar::CVar<float> g_crt("render.psx.Crt", kStandard.crt,
                        "Televisor de tubo: cristal curvo, lineas de barrido, fosforo y color corrido (0..1). Lo que pone cada "
                        "parte se elige aparte; con esto a 0 no hay televisor",
                        cvar::None, 0.0f, 1.0f);
cvar::CVar<float> g_crt_curve("render.psx.CrtCurve", kStandard.crt_curve, "Televisor: lo curvo que es el cristal", cvar::None, 0.0f, 2.0f);
cvar::CVar<float> g_crt_scanlines("render.psx.CrtScanlines", kStandard.crt_scanlines,
                                  "Televisor: las lineas de barrido (se apagan solas si la ventana es pequena y harian aguas)",
                                  cvar::None, 0.0f, 1.0f);
cvar::CVar<float> g_crt_phosphor("render.psx.CrtPhosphor", kStandard.crt_phosphor,
                                 "Televisor: las franjas rojas, verdes y azules del fosforo", cvar::None, 0.0f, 1.0f);
cvar::CVar<float> g_crt_bleed("render.psx.CrtBleed", kStandard.crt_bleed,
                              "Televisor: lo que se corre el color hacia los lados en el cable de video compuesto", cvar::None, 0.0f, 2.0f);

}  // namespace

gfx::RenderPipeline renderPipeline() {
    return g_pipeline.get() == 1 ? gfx::RenderPipeline::Psx : gfx::RenderPipeline::Realistic;
}

void setRenderPipeline(gfx::RenderPipeline pipeline) { g_pipeline.set(static_cast<int>(pipeline)); }

gfx::PsxSettings psxSettings() {
    gfx::PsxSettings s;
    s.lines = g_lines.get();
    s.triangles = g_triangles.get();
    s.vertex_snap = g_vertex_snap.get();
    s.fixed_point = g_fixed_point.get();
    s.depth_sort = g_depth_sort.get();
    s.draw_distance = g_draw_distance.get();
    s.affine = g_affine.get();
    s.texture_size = g_texture_size.get();
    s.texture_mips = g_texture_mips.get();
    s.color_bits = g_color_bits.get();
    s.dither = g_dither.get();
    s.vertex_lighting = g_vertex_lighting.get();
    s.flat_shading = g_flat_shading.get();
    s.lights = g_lights.get();
    s.shadows = g_shadows.get();
    s.fog = g_fog.get();
    s.fog_start = g_fog_start.get();
    s.fog_end = g_fog_end.get();
    s.fog_sky_color = g_fog_sky_color.get();
    parseHexColor(g_fog_color.get(), s.fog_color);  // (si no es un color, el de fabrica)
    s.ambient = g_ambient.get();
    s.crt = g_crt.get();
    s.crt_curve = g_crt_curve.get();
    s.crt_scanlines = g_crt_scanlines.get();
    s.crt_phosphor = g_crt_phosphor.get();
    s.crt_bleed = g_crt_bleed.get();
    return gfx::clampPsxSettings(s);
}

void setPsxSettings(const gfx::PsxSettings& settings) {
    const gfx::PsxSettings s = gfx::clampPsxSettings(settings);
    g_lines.set(s.lines);
    g_triangles.set(s.triangles);
    g_vertex_snap.set(s.vertex_snap);
    g_fixed_point.set(s.fixed_point);
    g_depth_sort.set(s.depth_sort);
    g_draw_distance.set(s.draw_distance);
    g_affine.set(s.affine);
    g_texture_size.set(s.texture_size);
    g_texture_mips.set(s.texture_mips);
    g_color_bits.set(s.color_bits);
    g_dither.set(s.dither);
    g_vertex_lighting.set(s.vertex_lighting);
    g_flat_shading.set(s.flat_shading);
    g_lights.set(s.lights);
    g_shadows.set(s.shadows);
    g_fog.set(s.fog);
    g_fog_start.set(s.fog_start);
    g_fog_end.set(s.fog_end);
    g_fog_sky_color.set(s.fog_sky_color);
    g_fog_color.set(hexColor(s.fog_color));
    g_ambient.set(s.ambient);
    g_crt.set(s.crt);
    g_crt_curve.set(s.crt_curve);
    g_crt_scanlines.set(s.crt_scanlines);
    g_crt_phosphor.set(s.crt_phosphor);
    g_crt_bleed.set(s.crt_bleed);
}

std::span<const PsxKnob> psxKnobs() {
    static constexpr const char* kImage = "Imagen";
    static constexpr const char* kGeometry = "Geometría";
    static constexpr const char* kTextures = "Texturas";
    static constexpr const char* kLight = "Luz";
    static constexpr const char* kFog = "Niebla";
    static constexpr const char* kTelevision = "Televisor";
    static const std::array<PsxKnob, 26> kKnobs = {{
        {"psx_lines", &g_lines, kImage, "Líneas de la imagen", "%d"},
        {"psx_color_bits", &g_color_bits, kImage, "Bits por canal", "%d"},
        {"psx_dither", &g_dither, kImage, "Trama", "%.2f"},
        {"psx_triangles", &g_triangles, kGeometry, "Triángulos por modelo", "%d", "Todos"},
        {"psx_vertex_snap", &g_vertex_snap, kGeometry, "Punto fijo en pantalla (temblor)", "%.2f px"},
        {"psx_fixed_point", &g_fixed_point, kGeometry, "Punto fijo en el espacio", "%.3f m", "No"},
        {"psx_depth_sort", &g_depth_sort, kGeometry, "Sin Z-buffer: hueco de orden", "%.2f m", "Con Z-buffer"},
        {"psx_draw_distance", &g_draw_distance, kGeometry, "Distancia de dibujo", "%.0f m", "Sin límite"},
        {"psx_texture_size", &g_texture_size, kTextures, "Tamaño de las texturas", "%d"},
        {"psx_affine", &g_affine, kTextures, "Texturas torcidas", "%.2f"},
        {"psx_texture_mips", &g_texture_mips, kTextures, "Mips de lejos", nullptr},
        {"psx_vertex_lighting", &g_vertex_lighting, kLight, "Luz por vértice", nullptr},
        {"psx_flat_shading", &g_flat_shading, kLight, "Caras planas", nullptr},
        {"psx_lights", &g_lights, kLight, "Luces a la vez", "%d"},
        {"psx_shadows", &g_shadows, kLight, "Sombras del sol", nullptr},
        {"psx_ambient", &g_ambient, kLight, "Luz del ambiente", "%.2f"},
        {"psx_fog", &g_fog, kFog, "Cantidad", "%.2f"},
        {"psx_fog_start", &g_fog_start, kFog, "Desde", "%.0f m"},
        {"psx_fog_end", &g_fog_end, kFog, "Hasta", "%.0f m"},
        {"psx_fog_sky_color", &g_fog_sky_color, kFog, "Del color del cielo", nullptr},
        {"psx_fog_color", &g_fog_color, kFog, "Color", nullptr, nullptr, /*color=*/true},
        {"psx_crt", &g_crt, kTelevision, "Televisor de tubo", "%.2f"},
        {"psx_crt_curve", &g_crt_curve, kTelevision, "Cristal curvo", "%.2f"},
        {"psx_crt_scanlines", &g_crt_scanlines, kTelevision, "Líneas de barrido", "%.2f"},
        {"psx_crt_phosphor", &g_crt_phosphor, kTelevision, "Fósforo", "%.2f"},
        {"psx_crt_bleed", &g_crt_bleed, kTelevision, "Color corrido", "%.2f"},
    }};
    return kKnobs;
}

const PsxKnob* findPsxKnob(std::string_view key) {
    const std::span<const PsxKnob> knobs = psxKnobs();
    const auto found = std::find_if(knobs.begin(), knobs.end(), [&](const PsxKnob& k) { return key == k.key; });
    return found != knobs.end() ? &*found : nullptr;
}

bool parseHexColor(std::string_view text, float (&color)[3]) {
    if (!text.empty() && text.front() == '#') text.remove_prefix(1);
    if (text.size() != 6) return false;
    int parsed[3] = {};
    for (std::size_t i = 0; i < 6; ++i) {
        const char c = text[i];
        const int digit = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (digit < 0) return false;
        parsed[i / 2] = parsed[i / 2] * 16 + digit;
    }
    for (int i = 0; i < 3; ++i) color[i] = static_cast<float>(parsed[i]) / 255.0f;
    return true;
}

std::string hexColor(const float (&color)[3]) {
    const auto byte = [](float v) { return static_cast<int>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
    char text[8];
    std::snprintf(text, sizeof(text), "#%02X%02X%02X", byte(color[0]), byte(color[1]), byte(color[2]));
    return text;
}

}  // namespace cramion::ecs
