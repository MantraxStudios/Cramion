#include "CramionCore/ui/UI.h"

#include "CramionCore/ecs/MathUtil.h"
#include "CramionCore/gameplay/Accessibility.h"
#include "CramionCore/gameplay/DialogueUi.h"
#include "CramionCore/gameplay/Localization.h"

#include "CramionCore/cvar/CVar.h"

#include <CramionDM/Input.h>
#include <CramionFX/asset/ImageFile.h>

#include <algorithm>
#include <cctype>
#include <string>
#include <array>
#include <cmath>
#include <limits>
#include <memory>

namespace cramion::ui {

using core::Vec2;
using core::Vec3;
using core::Vec4;
using ecs::FloatRange;
using ecs::Vec3Kind;

namespace {

void targetFields(ecs::PropertyVisitor& v, Uuid& target, std::string& method, const char* key, const char* label,
                  const char* tip) {
    v.entity({"target", "Objeto del script", "Quien recibe el evento (vacio = este objeto)"}, target);
    v.field({key, label, tip}, method);
}

Vec4 rgba(const Vec3& c, float a) { return Vec4{c.x, c.y, c.z, a}; }

// Posicion de una entidad en la jerarquia (indice entre sus hermanos desde la
// raiz): ordena como el recorrido en profundidad de la Jerarquia.
std::vector<int> hierarchyPath(const ecs::Entity& e) {
    std::vector<int> path;
    for (ecs::Entity p = e; p.valid(); p = p.parent()) path.push_back(p.siblingIndex());
    std::reverse(path.begin(), path.end());
    return path;
}

// Los Canvas raiz (sin Canvas por encima), activos, de la pantalla o del mundo,
// por sort_order y, a igualdad, en el orden de la Jerarquia (el de antes). Con
// la vista de EnTT de los Canvas: no se recorre todo el mundo cada frame (en
// una escena de 15.000 entidades eran 15.000 comprobaciones por frame).
std::vector<ecs::Entity> rootCanvases(ecs::World& world, bool world_space) {
    std::vector<ecs::Entity> out;
    for (const entt::entity h : world.registry().view<Canvas>()) {
        const ecs::Entity e = world.wrap(h);
        if ((e.get<Canvas>().render_mode == RenderMode::WorldSpace) != world_space || !e.activeInHierarchy()) continue;
        bool nested = false;
        for (ecs::Entity p = e.parent(); p.valid() && !nested; p = p.parent()) nested = p.has<Canvas>();
        if (!nested) out.push_back(e);
    }
    const auto order = [](const ecs::Entity& a, const ecs::Entity& b) { return a.get<Canvas>().sort_order < b.get<Canvas>().sort_order; };
    std::sort(out.begin(), out.end(), order);
    // El orden de la Jerarquia solo hace falta si hay empates.
    bool ties = false;
    for (std::size_t i = 1; i < out.size() && !ties; ++i) ties = !order(out[i - 1], out[i]);
    if (ties) {
        std::vector<std::pair<std::vector<int>, ecs::Entity>> keyed;
        keyed.reserve(out.size());
        for (const ecs::Entity& e : out) keyed.emplace_back(hierarchyPath(e), e);
        std::sort(keyed.begin(), keyed.end(), [&](const auto& a, const auto& b) {
            const int sa = a.second.template get<Canvas>().sort_order;
            const int sb = b.second.template get<Canvas>().sort_order;
            return sa != sb ? sa < sb : a.first < b.first;
        });
        for (std::size_t i = 0; i < out.size(); ++i) out[i] = keyed[i].second;
    }
    return out;
}

// --- Campo de texto: UTF-8, cursor y medidas ---
bool utf8Continuation(char c) { return (static_cast<unsigned char>(c) & 0xC0) == 0x80; }

int utf8Length(const std::string& s) {
    int n = 0;
    for (const char c : s) n += utf8Continuation(c) ? 0 : 1;
    return n;
}

// Los primeros `count` caracteres de s.
std::string utf8Prefix(const std::string& s, int count) {
    if (count <= 0) return {};
    std::size_t i = 0;
    int n = 0;
    while (i < s.size()) {
        if (!utf8Continuation(s[i])) {
            if (n == count) break;
            ++n;
        }
        ++i;
    }
    return s.substr(0, i);
}

int prevChar(const std::string& s, int i) {
    if (i <= 0) return 0;
    --i;
    while (i > 0 && utf8Continuation(s[static_cast<std::size_t>(i)])) --i;
    return i;
}

int nextChar(const std::string& s, int i) {
    const int n = static_cast<int>(s.size());
    if (i >= n) return n;
    ++i;
    while (i < n && utf8Continuation(s[static_cast<std::size_t>(i)])) ++i;
    return i;
}

// Un cursor valido: dentro del texto y al principio de un caracter (-1 = al final).
int clampCaret(const std::string& s, int i) {
    const int n = static_cast<int>(s.size());
    if (i < 0 || i > n) return n;
    while (i > 0 && i < n && utf8Continuation(s[static_cast<std::size_t>(i)])) --i;
    return i;
}

// Texto de una linea: sin caracteres de control (al pegar, los saltos de
// linea y los tabuladores pasan a ser espacios).
std::string singleLine(const std::string& s, bool spaces) {
    std::string out;
    out.reserve(s.size());
    for (const char c : s) {
        if (static_cast<unsigned char>(c) < 32) {
            if (spaces && (c == '\n' || c == '\t')) out += ' ';
            continue;
        }
        out += c;
    }
    return out;
}

// Lo que se ve de un campo (el texto o un * por caracter) y donde empieza cada
// caracter en el texto y en lo que se ve (n + 1 posiciones).
struct FieldGlyphs {
    std::string display;
    std::vector<int> text_at;
    std::vector<int> display_at;
};

FieldGlyphs fieldGlyphs(const InputField& f) {
    FieldGlyphs g;
    const std::string& t = f.text;
    for (std::size_t i = 0; i <= t.size(); ++i) {
        if (i < t.size() && utf8Continuation(t[i])) continue;
        g.text_at.push_back(static_cast<int>(i));
        g.display_at.push_back(f.password ? static_cast<int>(g.text_at.size() - 1) : static_cast<int>(i));
    }
    g.display = f.password ? std::string(g.text_at.size() - 1, '*') : t;
    return g;
}

float measureText(const UiInput& in, const std::string& s, float px) {
    if (s.empty()) return 0.0f;
    return in.measure_text ? in.measure_text(s, px) : 0.5f * px * static_cast<float>(utf8Length(s));
}

// Ancho de lo que se ve hasta el cursor `caret` (bytes del texto).
float caretOffset(const FieldGlyphs& g, const UiInput& in, int caret, float px) {
    for (std::size_t i = 0; i < g.text_at.size(); ++i) {
        if (g.text_at[i] == caret) return measureText(in, g.display.substr(0, static_cast<std::size_t>(g.display_at[i])), px);
    }
    return measureText(in, g.display, px);
}

cvar::CVar<int> g_sprite_mask_size("ui.MaskSpriteSize", 64,
                                   "Interfaz: lado maximo (pixeles) al que se reduce la imagen de una mascara por sprite "
                                   "(mas = borde mas fiel y mas piezas que recortar)",
                                   cvar::Saved, 8, 256);

std::filesystem::path utf8Path(const std::string& s) { return std::filesystem::path(std::u8string(s.begin(), s.end())); }

// El comando de dibujo de un UIText (buildDraw y los enlaces).
void fillTextCommand(UiDrawCommand& c, const Text& text, float s) {
    c.type = UiDrawCommand::Type::Text;
    c.text = text.localization_key.empty() ? text.text : gameplay::localization().get(text.localization_key);
    const float k = s * gameplay::accessibility().text_scale;
    c.font_size = text.font_size * k;
    c.color = rgba(text.color, text.alpha);
    c.h_align = static_cast<int>(text.h_align);
    c.v_align = static_cast<int>(text.v_align);
    c.wrap = text.wrap;
    c.shadow = text.shadow;
    c.rich = text.rich_text && c.text.find('<') != std::string::npos;
    c.bold = text.bold;
    c.italic = text.italic;
    c.font = text.font;
    c.outline = text.outline * s;
    c.outline_color = rgba(text.outline_color, text.alpha);
    if (gameplay::accessibility().high_contrast_ui) {
        // Alto contraste: contorno oscuro en todo el texto (antes el
        // color del componente lo pisaba justo despues).
        c.outline = std::max(c.outline, 1.5f * s);
        c.outline_color = Vec4{0.0f, 0.0f, 0.0f, text.alpha};
    }
    c.line_spacing = text.line_spacing;
    // 3.0
    c.overflow = static_cast<int>(text.overflow);
    c.auto_size = text.auto_size;
    if (text.auto_size) {
        c.size_min = std::max(text.font_size_min, 1.0f) * k;
        c.size_max = std::max(text.font_size_max, 1.0f) * k;
    }
    c.sprite_folder = text.sprite_folder;
}

// El cursor mas cercano a `x` pixeles desde el principio del texto.
int caretAtX(const InputField& f, const UiInput& in, float px, float x) {
    const FieldGlyphs g = fieldGlyphs(f);
    int best = 0;
    float best_distance = std::numeric_limits<float>::max();
    for (std::size_t i = 0; i < g.text_at.size(); ++i) {
        const float w = measureText(in, g.display.substr(0, static_cast<std::size_t>(g.display_at[i])), px);
        const float d = std::abs(w - x);
        if (d < best_distance) {
            best_distance = d;
            best = g.text_at[i];
        } else if (w > x) {
            break;
        }
    }
    return best;
}

}  // namespace

void Canvas::reflect(ecs::PropertyVisitor& v) {
    static constexpr std::array<const char*, 2> kRender = {"Pantalla", "Mundo (VR)"};
    ecs::enumField(v, {"render_mode", "Modo",
                       "Pantalla: encima de la vista. Mundo: un panel en la escena (VR: se usa con el rayo de los mandos)"},
                   render_mode, kRender);
    v.field({"reference", "Resolucion de referencia"}, reference, 1.0f);
    if (v.wantsAllFields() || render_mode == RenderMode::ScreenSpace) {
        static constexpr std::array<const char*, 2> kModes = {"Pixeles constantes", "Escalar con la pantalla"};
        ecs::enumField(v, {"scale_mode", "Escalado"}, scale_mode, kModes);
        // Los nombres se guardan en la escena: no cambiarlos.
        static constexpr std::array<const char*, 3> kMatch = {"Ajustar a ancho o alto", "Expandir (todo cabe)",
                                                              "Encoger (cubre la pantalla)"};
        if (v.wantsAllFields() || scale_mode == ScaleMode::ScaleWithScreen) {
            ecs::enumField(v, {"match_mode", "Ajuste a la pantalla",
                               "Expandir: la resolucion de referencia cabe entera (lo anclado nunca se sale de la pantalla). "
                               "Ajustar a ancho o alto: con otra proporcion, un lado de la referencia se sale. "
                               "Encoger: la referencia cubre la pantalla"},
                           match_mode, kMatch);
        }
        if (v.wantsAllFields() || match_mode == ScreenMatchMode::MatchWidthOrHeight) {
            v.field({"match", "Ajustar a", "0 = ancho, 1 = alto (con Ajustar a ancho o alto)"}, match,
                    FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
        }
    }
    if (v.wantsAllFields() || render_mode == RenderMode::WorldSpace) {
        v.field({"pixels_per_meter", "Pixeles por metro",
                 "Tamano del panel: resolucion / pixeles por metro (1000: 1920 px = 1,92 m)"},
                pixels_per_meter, FloatRange{50.0f, 10000.0f, 10.0f, "%.0f"});
    }
    v.field({"sort_order", "Orden"}, sort_order, -100, 100);
    v.field({"navigation", "Navegacion (teclado y mando)",
             "Flechas/WASD, Enter/Espacio y Escape; cruceta/stick, A y B (o las acciones UINavigate, UISubmit y UICancel "
             "del proyecto). Apagada: el teclado no mueve nada en este Canvas"},
            navigation);
    if (v.wantsAllFields() || navigation) {
        v.entity({"first_selected", "Primer seleccionado",
                  "El que se selecciona al aparecer el Canvas (vacio = el de arriba a la izquierda al pulsar una direccion)"},
                 first_selected);
        v.field({"selection_color", "Color de la seleccion"}, selection_color, Vec3Kind::Color);
        v.field({"selection_width", "Grosor de la seleccion", "Contorno del seleccionado (unidades del Canvas; 0 = sin contorno)"},
                selection_width, FloatRange{0.0f, 20.0f, 0.1f, "%.1f"});
    }
}

void RectTransform::reflect(ecs::PropertyVisitor& v) {
    v.field({"anchor_min", "Ancla min", "0..1 del padre (0,0 = arriba izquierda)"}, anchor_min, 0.01f);
    v.field({"anchor_max", "Ancla max"}, anchor_max, 0.01f);
    v.field({"pivot", "Pivote"}, pivot, 0.01f);
    v.field({"position", "Posicion"}, position, 1.0f);
    v.field({"size", "Tamano", "Con anclas separadas se suma al hueco entre ellas"}, size, 1.0f);
    v.field({"rotation", "Giro", "Grados sobre el pivote (positivo = antihorario); lo heredan los hijos"}, rotation,
            FloatRange{-36000.0f, 36000.0f, 0.5f, "%.1f"});
    v.field({"scale", "Escala", "Sobre el pivote; la heredan los hijos. Los Layout Group no la ven (como en Unity)"}, scale,
            0.01f);
}

void Image::reflect(ecs::PropertyVisitor& v) {
    v.field({"color", "Color"}, color, Vec3Kind::Color);
    v.field({"alpha", "Opacidad"}, alpha, FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
    v.field({"texture", "Imagen", "Archivo en Assets (vacio = color liso)"}, texture);
    v.field({"corner_radius", "Esquinas"}, corner_radius, FloatRange{0.0f, 200.0f, 0.5f, "%.1f"});
    v.field({"preserve_aspect", "Mantener proporcion"}, preserve_aspect);
    v.field({"raycast_target", "Recibe el raton",
             "Tapa los clics al juego y a lo de debajo (desactivalo en imagenes decorativas o en la que se arrastra)"},
            raycast_target);
    v.field({"uv_rect_pos", "UV: inicio", "Atlas: esquina de arriba a la izquierda de la parte que se ve (0..1)"}, uv_rect_pos,
            0.001f);
    v.field({"uv_rect_size", "UV: tamano", "Atlas: tamano de la parte que se ve (0..1; 1, 1 = toda la imagen)"}, uv_rect_size,
            0.001f);
    v.field({"slice_left_top", "9-slice: izquierda, arriba",
             "Bordes que no se estiran, en pixeles de la imagen (0 = sin 9-slice)"},
            slice_left_top, 0.5f);
    v.field({"slice_right_bottom", "9-slice: derecha, abajo"}, slice_right_bottom, 0.5f);
    v.field({"slice_scale", "9-slice: escala de los bordes", "Unidades del Canvas por pixel de la imagen"}, slice_scale,
            FloatRange{0.01f, 20.0f, 0.01f, "%.2f"});
    v.field({"slice_fill_center", "9-slice: rellenar el centro"}, slice_fill_center);
    // Los nombres se guardan en la escena: no cambiarlos.
    static constexpr std::array<const char*, 6> kFill = {"Ninguno", "Horizontal", "Vertical", "Radial 90", "Radial 180",
                                                         "Radial 360"};
    ecs::enumField(v, {"fill_method", "Relleno", "Como Image Type = Filled de Unity: barras de vida y enfriamientos"},
                   fill_method, kFill);
    if (v.wantsAllFields() || fill_method != FillMethod::None) {
        v.field({"fill_origin", "Origen del relleno",
                 "Horizontal: 0 izquierda, 1 derecha. Vertical: 0 abajo, 1 arriba. Radial 90 (la esquina del centro): 0 "
                 "abajo-izq, 1 arriba-izq, 2 arriba-der, 3 abajo-der. Radial 180 (el borde del centro): 0 abajo, 1 izquierda, "
                 "2 arriba, 3 derecha. Radial 360 (donde empieza): 0 abajo, 1 derecha, 2 arriba, 3 izquierda"},
                fill_origin, 0, 3);
        v.field({"fill_clockwise", "Sentido horario", "Los radiales crecen como las agujas del reloj"}, fill_clockwise);
        v.field({"fill_amount", "Cantidad", "0..1 (Entity.fillAmount desde los scripts)"}, fill_amount,
                FloatRange{0.0f, 1.0f, 0.005f, "%.3f", true});
    }
}

void Text::reflect(ecs::PropertyVisitor& v) {
    v.field({"text", "Texto"}, text);
    v.field({"localization_key", "Clave de localizacion", "Clave de la tabla de idiomas (Proyecto > Localizacion). Vacia = el Texto tal cual"},
            localization_key);
    v.field({"font_size", "Tamano"}, font_size, FloatRange{4.0f, 400.0f, 0.5f, "%.0f"});
    v.field({"color", "Color"}, color, Vec3Kind::Color);
    v.field({"alpha", "Opacidad"}, alpha, FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
    static constexpr std::array<const char*, 3> kH = {"Izquierda", "Centro", "Derecha"};
    static constexpr std::array<const char*, 3> kV = {"Arriba", "Medio", "Abajo"};
    ecs::enumField(v, {"h_align", "Horizontal"}, h_align, kH);
    ecs::enumField(v, {"v_align", "Vertical"}, v_align, kV);
    v.field({"wrap", "Ajustar lineas"}, wrap);
    v.field({"shadow", "Sombra"}, shadow);
    v.field({"rich_text", "Texto enriquecido",
             "<b> <i> <u> <s> <color=#ff8800> <size=40> <br> <sprite=nombre> <link=id>texto</link>"},
            rich_text);
    v.field({"bold", "Negrita"}, bold);
    v.field({"italic", "Cursiva"}, italic);
    v.field({"font", "Fuente", "Archivo .ttf u .otf de Assets (vacio = la del motor)"}, font);
    v.field({"outline", "Contorno"}, outline, FloatRange{0.0f, 20.0f, 0.1f, "%.1f"});
    v.field({"outline_color", "Color del contorno"}, outline_color, Vec3Kind::Color);
    v.field({"line_spacing", "Interlineado"}, line_spacing, FloatRange{0.5f, 3.0f, 0.01f, "%.2f"});
    v.field({"auto_size", "Auto-size", "El mayor tamano entre el minimo y el maximo con el que cabe en su rectangulo"},
            auto_size);
    if (v.wantsAllFields() || auto_size) {
        v.field({"font_size_min", "Tamano minimo"}, font_size_min, FloatRange{1.0f, 400.0f, 0.5f, "%.0f"});
        v.field({"font_size_max", "Tamano maximo"}, font_size_max, FloatRange{1.0f, 400.0f, 0.5f, "%.0f"});
    }
    // Los nombres se guardan en la escena: no cambiarlos.
    static constexpr std::array<const char*, 3> kOverflow = {"Desbordar", "Cortar", "Elipsis"};
    ecs::enumField(v, {"overflow", "Si no cabe",
                       "Desbordar: se sale (como antes). Cortar: las lineas que no caben no se ven (ni lo que se sale por "
                       "los lados). Elipsis: ademas, lo ultimo que se ve termina en ..."},
                   overflow, kOverflow);
    v.field({"sprite_folder", "Carpeta de iconos", "<sprite=moneda>: la imagen Carpeta/moneda.png de Assets (vacia = Assets)"},
            sprite_folder);
    v.entity({"link_target", "Objeto de los enlaces", "Quien recibe on_link (vacio = este objeto)"}, link_target);
    v.field({"on_link", "Al pulsar un enlace", "<link=id>texto</link>: function X:OnEnlace(id)"}, on_link);
}

void Dropdown::reflect(ecs::PropertyVisitor& v) {
    v.field({"interactable", "Interactivo"}, interactable);
    ecs::listField(v, {"options", "Opciones"}, options,
                   [](std::string& o, ecs::PropertyVisitor& iv) { iv.field({"text", "Texto"}, o); });
    v.field({"value", "Elegida", "Indice de la opcion (0 = la primera)"}, value, 0,
            std::max(0, static_cast<int>(options.size()) - 1));
    v.field({"font_size", "Tamano del texto"}, font_size, FloatRange{4.0f, 200.0f, 0.5f, "%.0f"});
    v.field({"background", "Fondo"}, background, Vec3Kind::Color);
    v.field({"text_color", "Color del texto"}, text_color, Vec3Kind::Color);
    v.field({"highlight", "Resaltado"}, highlight, Vec3Kind::Color);
    v.field({"corner_radius", "Esquinas"}, corner_radius, FloatRange{0.0f, 100.0f, 0.5f, "%.1f"});
    v.field({"max_visible", "Opciones visibles"}, max_visible, 1, 50);
    v.field({"font", "Fuente", "Archivo .ttf u .otf de Assets (vacio = la del motor)"}, font);
    targetFields(v, target, on_change, "on_change", "Al cambiar", "function X:OnCalidad(indice) (desde 1; el texto en self.entity.dropdownText)");
}

void ScrollView::reflect(ecs::PropertyVisitor& v) {
    v.field({"vertical", "Vertical"}, vertical);
    v.field({"horizontal", "Horizontal"}, horizontal);
    v.field({"scroll", "Desplazamiento"}, scroll, 1.0f);
    v.field({"wheel_speed", "Velocidad de la rueda"}, wheel_speed, FloatRange{1.0f, 1000.0f, 1.0f, "%.0f"});
    v.field({"inertia", "Inercia"}, inertia);
    v.field({"deceleration", "Frenado"}, deceleration, FloatRange{0.1f, 50.0f, 0.1f, "%.1f"});
    v.field({"show_scrollbar", "Barra de desplazamiento"}, show_scrollbar);
    v.field({"background", "Fondo"}, background, Vec3Kind::Color);
    v.field({"background_alpha", "Opacidad del fondo"}, background_alpha, FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
    v.field({"scrollbar_color", "Color de la barra"}, scrollbar_color, Vec3Kind::Color);
}

void LayoutGroup::reflect(ecs::PropertyVisitor& v) {
    static constexpr std::array<const char*, 3> kTypes = {"Columna (vertical)", "Fila (horizontal)", "Rejilla"};
    static constexpr std::array<const char*, 3> kH = {"Izquierda", "Centro", "Derecha"};
    static constexpr std::array<const char*, 3> kV = {"Arriba", "Medio", "Abajo"};
    ecs::enumField(v, {"type", "Tipo"}, type, kTypes);
    v.field({"spacing", "Separacion"}, spacing, 1.0f);
    v.field({"padding", "Margen", "x = izquierda y derecha, y = arriba y abajo"}, padding, 1.0f);
    ecs::enumField(v, {"child_h", "Alinear (horizontal)"}, child_h, kH);
    ecs::enumField(v, {"child_v", "Alinear (vertical)"}, child_v, kV);
    v.field({"expand_width", "Ocupar el ancho", "Columna: los hijos ocupan todo el ancho; fila: todo el alto"},
            expand_width);
    v.field({"expand_height", "Repartir el sobrante", "Los hijos se estiran para llenar el espacio a lo largo"},
            expand_height);
    v.field({"cell_size", "Celda (rejilla)"}, cell_size, 1.0f);
    v.field({"columns", "Columnas (rejilla)", "0 = las que quepan"}, columns, 0, 64);
    v.field({"fit_content", "Ajustar al contenido", "El rectangulo crece con los hijos (Content Size Fitter)"},
            fit_content);
}

void Mask::reflect(ecs::PropertyVisitor& v) {
    v.field({"enabled", "Recortar a los hijos"}, enabled);
    // Los nombres se guardan en la escena: no cambiarlos.
    static constexpr std::array<const char*, 3> kShapes = {"Rectangulo", "Elipse", "Sprite (alfa)"};
    ecs::enumField(v, {"shape", "Forma",
                       "Rectangulo: como antes. Elipse: la inscrita en el rectangulo. Sprite: donde el alfa de la imagen "
                       "llega al umbral. Elipse y sprite recortan tambien su propia imagen y el raton"},
                   shape, kShapes);
    if (v.wantsAllFields() || shape == MaskShape::Sprite) {
        v.field({"texture", "Imagen de la forma", "Archivo en Assets (vacio = la de su UIImage)"}, texture);
        v.field({"alpha_threshold", "Umbral de alfa"}, alpha_threshold, FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
    }
    v.field({"show_graphic", "Mostrar su imagen", "No: su UIImage solo da la forma"}, show_graphic);
}

void EventTrigger::reflect(ecs::PropertyVisitor& v) {
    v.entity({"target", "Objeto del script", "Quien recibe los eventos (vacio = este objeto)"}, target);
    v.field({"on_hover", "Al entrar el raton", "Script::on(\"Metodo\", fn): {entity, position, button, other}"}, on_hover);
    v.field({"on_exit", "Al salir el raton"}, on_exit);
    v.field({"on_click", "Clic", "Pulsar y soltar el boton izquierdo encima (sin arrastrar)"}, on_click);
    v.field({"on_scroll", "Rueda", "Rueda del raton encima: {wheel} (+ = arriba). Si este no lo tiene, lo recibe su padre mas cercano que si"}, on_scroll);
    v.field({"on_right_click", "Clic derecho"}, on_right_click);
    v.field({"on_double_click", "Doble clic"}, on_double_click);
    v.field({"on_drag_begin", "Empieza a arrastrarse"}, on_drag_begin);
    v.field({"on_drag", "Mientras se arrastra"}, on_drag);
    v.field({"on_drag_end", "Se suelta (other = donde)"}, on_drag_end);
    v.field({"on_drop", "Le sueltan algo encima (other = lo que se arrastraba)"}, on_drop);
    v.field({"drag_threshold", "Umbral de arrastre", "Pixeles que se mueve el raton antes de empezar a arrastrar"},
            drag_threshold, FloatRange{0.0f, 100.0f, 0.5f, "%.1f"});
    v.field({"on_pointer_down", "Al pulsar", "Cualquier boton: {button} (0 izquierdo, 1 derecho, 2 central)"}, on_pointer_down);
    v.field({"on_pointer_up", "Al soltar", "Lo recibe el que se pulso, aunque se suelte fuera (other = donde)"}, on_pointer_up);
    v.field({"on_middle_click", "Clic central"}, on_middle_click);
    v.field({"on_long_press", "Pulsacion larga", "El boton izquierdo quieto el tiempo de abajo (despues ya no hay clic)"},
            on_long_press);
    v.field({"long_press_time", "Tiempo de la pulsacion larga", "Segundos"}, long_press_time,
            FloatRange{0.1f, 10.0f, 0.05f, "%.2f"});
    v.field({"on_select", "Al seleccionarse", "Teclado, mando, clic (en un Canvas con navegacion) o UI.select (other = el anterior)"},
            on_select);
    v.field({"on_deselect", "Al dejar de estar seleccionado", "other = el nuevo"}, on_deselect);
    v.field({"on_submit", "Enviar (Enter / A)", "Del seleccionado o de su padre mas cercano que lo tenga (other = el seleccionado)"},
            on_submit);
    v.field({"on_cancel", "Cancelar (Escape / B)", "Como Enviar: un menu recibe el Cancelar de sus botones"}, on_cancel);
}

void CanvasGroup::reflect(ecs::PropertyVisitor& v) {
    v.field({"alpha", "Opacidad", "Multiplica la de todo lo de dentro (Tween.alpha la anima)"}, alpha,
            FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
    v.field({"interactable", "Interactivo", "No: sus controles no responden y se ven desactivados"}, interactable);
    v.field({"blocks_raycasts", "Recibe el raton", "No: el raton y los toques lo atraviesan (a el y a lo de dentro)"},
            blocks_raycasts);
    v.field({"ignore_parent_groups", "Ignorar los grupos de arriba"}, ignore_parent_groups);
}

void Navigation::reflect(ecs::PropertyVisitor& v) {
    // Los nombres se guardan en la escena: no cambiarlos.
    static constexpr std::array<const char*, 5> kModes = {"Automatica", "Horizontal", "Vertical", "Explicita", "Ninguna"};
    ecs::enumField(v, {"mode", "Modo",
                       "Automatica: el mas cercano en cada direccion. Horizontal / Vertical: solo en ese eje. Explicita: "
                       "los de abajo. Ninguna: no se puede seleccionar"},
                   mode, kModes);
    if (v.wantsAllFields() || mode == NavigationMode::Explicit) {
        v.entity({"up", "Arriba"}, up);
        v.entity({"down", "Abajo"}, down);
        v.entity({"left", "Izquierda"}, left);
        v.entity({"right", "Derecha"}, right);
    }
    v.field({"wrap", "Dar la vuelta", "Sin vecino en esa direccion: salta al otro extremo"}, wrap);
}

void Button::reflect(ecs::PropertyVisitor& v) {
    v.field({"interactable", "Interactivo"}, interactable);
    v.field({"normal", "Normal"}, normal, Vec3Kind::Color);
    v.field({"hover", "Encima"}, hover, Vec3Kind::Color);
    v.field({"pressed", "Pulsado"}, pressed, Vec3Kind::Color);
    v.field({"disabled", "Desactivado"}, disabled, Vec3Kind::Color);
    v.field({"corner_radius", "Esquinas"}, corner_radius, FloatRange{0.0f, 200.0f, 0.5f, "%.1f"});
    targetFields(v, target, on_click, "on_click", "Al hacer clic", "Metodo del script: function X:OnJugar(boton)");
}

void Slider::reflect(ecs::PropertyVisitor& v) {
    v.field({"interactable", "Interactivo"}, interactable);
    v.field({"min", "Minimo"}, min, FloatRange{-100000.0f, 100000.0f, 0.1f, "%.2f"});
    v.field({"max", "Maximo"}, max, FloatRange{-100000.0f, 100000.0f, 0.1f, "%.2f"});
    v.field({"value", "Valor"}, value, FloatRange{-100000.0f, 100000.0f, 0.01f, "%.2f"});
    v.field({"whole_numbers", "Enteros"}, whole_numbers);
    v.field({"track", "Barra"}, track, Vec3Kind::Color);
    v.field({"fill", "Relleno"}, fill, Vec3Kind::Color);
    v.field({"handle", "Asa"}, handle, Vec3Kind::Color);
    targetFields(v, target, on_change, "on_change", "Al cambiar", "function X:OnVolumen(valor)");
}

void InputField::reflect(ecs::PropertyVisitor& v) {
    v.field({"interactable", "Interactivo"}, interactable);
    v.field({"text", "Texto"}, text);
    v.field({"placeholder", "Indicacion"}, placeholder);
    v.field({"font_size", "Tamano"}, font_size, FloatRange{4.0f, 200.0f, 0.5f, "%.0f"});
    v.field({"max_length", "Longitud maxima", "Caracteres (una letra con tilde cuenta 1). 0 = sin limite"}, max_length, 0, 10000);
    v.field({"password", "Contrasena"}, password);
    v.field({"background", "Fondo"}, background, Vec3Kind::Color);
    v.field({"text_color", "Color del texto"}, text_color, Vec3Kind::Color);
    v.entity({"target", "Objeto del script"}, target);
    v.field({"on_change", "Al escribir", "function X:OnEscribe(texto)"}, on_change);
    v.field({"on_submit", "Al pulsar Enter", "function X:OnEnviar(texto)"}, on_submit);
}

void Toggle::reflect(ecs::PropertyVisitor& v) {
    v.field({"interactable", "Interactivo"}, interactable);
    v.field({"on", "Activada"}, on);
    v.field({"box", "Caja"}, box, Vec3Kind::Color);
    v.field({"check", "Marca"}, check, Vec3Kind::Color);
    targetFields(v, target, on_change, "on_change", "Al cambiar", "function X:OnCasilla(activa)");
}

UiRect layoutRect(const RectTransform& rt, const UiRect& parent) {
    UiRect r;
    const float ax0 = parent.x + parent.w * rt.anchor_min.x;
    const float ax1 = parent.x + parent.w * rt.anchor_max.x;
    const float ay0 = parent.y + parent.h * rt.anchor_min.y;
    const float ay1 = parent.y + parent.h * rt.anchor_max.y;
    r.w = std::max((ax1 - ax0) + rt.size.x, 0.0f);
    r.h = std::max((ay1 - ay0) + rt.size.y, 0.0f);
    // El pivote cae en el punto de anclaje (interpolado) mas la posicion.
    const float px = ax0 + (ax1 - ax0) * rt.pivot.x + rt.position.x;
    const float py = ay0 + (ay1 - ay0) * rt.pivot.y + rt.position.y;
    r.x = px - r.w * rt.pivot.x;
    r.y = py - r.h * rt.pivot.y;
    return r;
}

float canvasScale(const Canvas& canvas, float width, float height) {
    if (canvas.scale_mode != ScaleMode::ScaleWithScreen || canvas.reference.x <= 0.0f || canvas.reference.y <= 0.0f ||
        width <= 0.0f || height <= 0.0f) {
        return 1.0f;
    }
    const float sx = width / canvas.reference.x;
    const float sy = height / canvas.reference.y;
    switch (canvas.match_mode) {
        case ScreenMatchMode::Expand: return std::min(sx, sy);  // la referencia cabe entera
        case ScreenMatchMode::Shrink: return std::max(sx, sy);  // la referencia cubre la vista
        case ScreenMatchMode::MatchWidthOrHeight: break;
    }
    // Media logaritmica entre ajustar al ancho y al alto (como uGUI).
    const float lw = std::log2(sx);
    const float lh = std::log2(sy);
    return std::pow(2.0f, lw + (lh - lw) * std::clamp(canvas.match, 0.0f, 1.0f));
}

float UiSystem::scaleFor(ecs::World& world, entt::entity entity) const {
    if (entity != entt::null) {
        for (const Laid& l : laid_) {
            if (l.entity == entity) return l.scale;
        }
    }
    const entt::registry& r = world.registry();
    // Su Canvas (el de mas arriba: los anidados se colocan con el padre).
    const Canvas* canvas = nullptr;
    if (entity != entt::null && r.valid(entity)) {
        for (ecs::Entity p = world.wrap(entity); p.valid(); p = p.parent()) {
            if (const Canvas* c = p.tryGet<Canvas>()) canvas = c;
        }
    }
    if (canvas == nullptr && entity == entt::null) {
        const std::vector<ecs::Entity> roots = rootCanvases(world, false);
        if (!roots.empty()) canvas = &roots.front().get<Canvas>();
    }
    if (canvas == nullptr || canvas->render_mode == RenderMode::WorldSpace) return 1.0f;
    return canvasScale(*canvas, view_width_, view_height_);
}

void UiSystem::reset() {
    laid_.clear();
    draw_.clear();
    events_.clear();
    pressed_ = dragging_ = focused_ = entt::null;
    open_dropdown_ = scroll_drag_ = entt::null;
    list_drag_ = list_drag_moved_ = false;
    last_time_ = -1.0f;
    capturing_mouse_ = false;
    ui_buttons_ = {false, false, false};
    hover_trigger_ = right_target_ = drag_source_ = entt::null;
    drag_active_ = false;
    ignore_enter_ = false;
    down_target_ = {entt::null, entt::null, entt::null};
    long_target_ = link_entity_ = entt::null;
    long_fired_ = false;
    link_id_.clear();
    has_last_pointer_ = false;
    dispatch_pointer_.clear();
    dispatch_next_ = 0;
    selected_ = entt::null;
    nav_highlight_ = false;
    pending_nav_ = UiNavInput{};
    nav_canvases_.clear();
    frame_nav_canvases_.clear();
    dropdown_nav_ = -1;
    pending_select_ = entt::null;
    shape_cache_.clear();
    sprite_masks_.clear();  // al empezar o parar Play se vuelven a leer (por si cambio la imagen)
}

void UiSystem::filterGameInput(dm::Input& input) {
    static constexpr std::array<dm::MouseButton, 3> kButtons = {dm::MouseButton::Left, dm::MouseButton::Right,
                                                                dm::MouseButton::Middle};
    for (std::size_t i = 0; i < kButtons.size(); ++i) {
        const dm::MouseButton b = kButtons[i];
        // Se decide al pulsar (con el raton donde estaba en el ultimo update).
        if (input.isMouseButtonPressed(b)) ui_buttons_[i] = capturing_mouse_;
        const bool down = input.isMouseButtonDown(b);
        if (ui_buttons_[i]) input.suppressMouseButton(b);
        if (!down) ui_buttons_[i] = false;  // soltado (este frame tampoco llega el soltar)
    }
    if (capturing_mouse_) input.suppressScroll();
}

std::vector<UiEvent> UiSystem::takeEvents() {
    std::vector<UiEvent> out;
    out.swap(events_);
    // Los del puntero de esta tanda: mientras se entregan, UI.pointerEvent da
    // el de cada uno (markPointerEvent), no el ultimo del frame.
    dispatch_pointer_.clear();
    dispatch_next_ = 0;
    for (const UiEvent& e : out) {
        if (e.kind == UiEvent::Kind::Pointer) dispatch_pointer_.push_back(e);
    }
    return out;
}

void UiSystem::markPointerEvent(entt::entity target, const std::string& method, entt::entity source) {
    for (std::size_t i = dispatch_next_; i < dispatch_pointer_.size(); ++i) {
        const UiEvent& e = dispatch_pointer_[i];
        if (e.target.handle() != target || e.source.handle() != source || e.method != method) continue;
        last_pointer_ = e;
        has_last_pointer_ = true;
        dispatch_next_ = i + 1;
        return;
    }
}

bool UiSystem::rectOf(entt::entity entity, UiRect& rect) const {
    for (const Laid& l : laid_) {
        if (l.entity == entity) {
            rect = l.rect;
            return true;
        }
    }
    return false;
}

float UiSystem::scaleOf(entt::entity entity) const {
    for (const Laid& l : laid_) {
        if (l.entity == entity) return l.scale;
    }
    return 1.0f;
}

const UiSystem::Laid* UiSystem::laidOf(entt::entity entity) const {
    if (entity == entt::null) return nullptr;
    for (const Laid& l : laid_) {
        if (l.entity == entity) return &l;
    }
    return nullptr;
}

bool UiSystem::xformOf(entt::entity entity, UiXform& xform) const {
    const Laid* l = laidOf(entity);
    if (l == nullptr) return false;
    xform = l->transformed ? l->xform : UiXform{};
    return true;
}

bool UiSystem::screenBoundsOf(entt::entity entity, UiRect& rect) const {
    const Laid* l = laidOf(entity);
    if (l == nullptr) return false;
    rect = l->transformed ? transformedBounds(l->rect, l->xform) : l->rect;
    return true;
}

void UiSystem::setAssetsRoot(const std::filesystem::path& root) {
    if (root == assets_root_) return;
    assets_root_ = root;
    sprite_masks_.clear();
    shape_cache_.clear();
}

const UiSystem::SpriteMask& UiSystem::spriteMask(const std::string& image, float threshold) const {
    const std::string key = image + '|' + std::to_string(std::lround(threshold * 1000.0f));
    if (const auto it = sprite_masks_.find(key); it != sprite_masks_.end()) return it->second;
    SpriteMask mask;
    asset::ImageRgba8 img;
    const auto size = static_cast<std::uint32_t>(std::clamp(g_sprite_mask_size.get(), 8, 256));
    if (!image.empty() && !assets_root_.empty() && asset::loadImageRgba8(assets_root_ / utf8Path(image), img, size) &&
        img.width > 0 && img.height > 0) {
        std::vector<std::uint8_t> alpha(static_cast<std::size_t>(img.width) * img.height);
        for (std::size_t i = 0; i < alpha.size(); ++i) alpha[i] = img.pixels[i * 4 + 3];
        mask.pieces = alphaMaskPieces(alpha.data(), static_cast<int>(img.width), static_cast<int>(img.height), threshold);
        mask.ok = true;
    }
    if (sprite_masks_.size() >= 256) sprite_masks_.clear();
    return sprite_masks_.emplace(key, std::move(mask)).first->second;
}

std::shared_ptr<const UiClipShape> UiSystem::maskShape(entt::entity entity, const Mask& mask, const std::string& image,
                                                       const UiRect& px, const UiXform& xform,
                                                       const std::shared_ptr<const UiClipShape>& parent) const {
    ShapeCache& c = shape_cache_[entity];
    const bool same_rect = c.px.x == px.x && c.px.y == px.y && c.px.w == px.w && c.px.h == px.h;
    const bool same_xform = c.xform.a == xform.a && c.xform.b == xform.b && c.xform.c == xform.c && c.xform.d == xform.d &&
                            c.xform.tx == xform.tx && c.xform.ty == xform.ty;
    if (c.result != nullptr && same_rect && same_xform && c.parent == parent && c.shape == static_cast<int>(mask.shape) &&
        c.image == image && c.threshold == mask.alpha_threshold) {
        c.frame = frame_;
        return c.result;
    }
    UiClipShape own;
    if (mask.shape == MaskShape::Ellipse) {
        own = shapeFromPolygon(ellipsePolygon(px, xform));
    } else {
        const SpriteMask& sprite = spriteMask(image, mask.alpha_threshold);
        // Sin imagen (o sin leer): el rectangulo.
        own = sprite.ok ? mapUnitPieces(sprite.pieces, px, xform) : shapeFromPolygon(rectPolygon(px, xform));
    }
    c.result = intersectShapes(parent, own);
    c.px = px;
    c.xform = xform;
    c.parent = parent;
    c.shape = static_cast<int>(mask.shape);
    c.image = image;
    c.threshold = mask.alpha_threshold;
    c.frame = frame_;
    return c.result;
}

bool UiSystem::interactiveAt(const ecs::World& world, float x, float y) const {
    const entt::registry& r = world.registry();
    for (auto it = laid_.rbegin(); it != laid_.rend(); ++it) {
        if (!hitAt(*it, x, y) || !r.valid(it->entity)) continue;
        const bool group = it->interactable;  // UICanvasGroup
        if (const Button* b = r.try_get<Button>(it->entity); b != nullptr && b->interactable && group) return true;
        if (const Slider* s = r.try_get<Slider>(it->entity); s != nullptr && s->interactable && group) return true;
        if (const Toggle* t = r.try_get<Toggle>(it->entity); t != nullptr && t->interactable && group) return true;
        if (const InputField* f = r.try_get<InputField>(it->entity); f != nullptr && f->interactable && group) return true;
        if (const Dropdown* d = r.try_get<Dropdown>(it->entity); d != nullptr && d->interactable && group) return true;
        if (r.all_of<ScrollView>(it->entity) || r.all_of<EventTrigger>(it->entity)) return true;
    }
    return open_dropdown_ != entt::null;
}

entt::entity UiSystem::pick(float x, float y) const {
    for (auto it = laid_.rbegin(); it != laid_.rend(); ++it) {
        if (containsPoint(*it, x, y)) return it->entity;
    }
    return entt::null;
}

void UiSystem::update(ecs::World& world, float width, float height, const UiInput& input, bool interactive, float time) {
    laid_.clear();
    draw_.clear();
    frame_nav_canvases_.clear();
    if (width <= 0.0f || height <= 0.0f) return;
    view_width_ = width;
    view_height_ = height;
    ++frame_;
    const float dt = last_time_ < 0.0f ? 0.0f : std::clamp(time - last_time_, 0.0f, 0.1f);
    last_time_ = time;
    any_group_ = !world.registry().view<CanvasGroup>().empty();

    // Canvas raiz (sin Canvas por encima) de la pantalla, por orden.
    const std::vector<ecs::Entity> canvases = rootCanvases(world, false);


    for (const ecs::Entity& canvas_entity : canvases) {
        // La raiz es toda la vista en unidades del Canvas: las anclas van a
        // los bordes de la vista (no a los de la resolucion de referencia).
        const Canvas& canvas = canvas_entity.get<Canvas>();
        const float scale = canvasScale(canvas, width, height);
        const UiRect root{0.0f, -view_offset_y_ / scale, width / scale, height / scale};
        layoutCanvas(world, canvas_entity, root, scale, laid_);
        if (canvas.navigation) frame_nav_canvases_.push_back(canvas_entity.handle());
    }
    // Recortes de mascaras de elementos que ya no estan (cada ~2 s).
    if ((frame_ & 127u) == 0u && !shape_cache_.empty()) {
        std::erase_if(shape_cache_, [&](const auto& kv) { return kv.second.frame + 120u < frame_; });
    }
    // El campo con el foco se oculto (setActive(false) suyo o de un padre),
    // se borro o dejo de responder: pierde el foco. Si no, UI.isTyping seguia
    // en true y el teclado no volvia al juego.
    if (focused_ != entt::null) {
        UiRect unused;
        const InputField* f = world.registry().valid(focused_) ? world.registry().try_get<InputField>(focused_) : nullptr;
        if (f == nullptr || !f->interactable || !rectOf(focused_, unused)) {
            focused_ = entt::null;
            ignore_enter_ = false;
        }
    }

    // Navegacion de este frame: la de los scripts y la de UiInput.
    UiNavInput nav = pending_nav_;
    pending_nav_ = UiNavInput{};
    nav.up = nav.up || input.nav_up;
    nav.down = nav.down || input.nav_down;
    nav.left = nav.left || input.nav_left;
    nav.right = nav.right || input.nav_right;
    nav.submit = nav.submit || input.submit;
    nav.cancel = nav.cancel || input.cancel;
    const bool was_typing = focused_ != entt::null;

    // --- Interaccion: el control mas arriba bajo el raton ---
    capturing_mouse_ = false;
    entt::entity hovered = entt::null;
    if (interactive) {
        // Lista abierta de un Dropdown: va por encima de todo.
        bool consumed = false;
        bool over_dropdown_list = false;
        if (open_dropdown_ != entt::null) {
            Dropdown* d = world.registry().valid(open_dropdown_) ? world.registry().try_get<Dropdown>(open_dropdown_) : nullptr;
            const Laid* dl = laidOf(open_dropdown_);
            if (d == nullptr || !d->open || dl == nullptr) {
                if (d != nullptr) d->open = false;
                open_dropdown_ = entt::null;
                list_drag_ = false;
            } else {
                // El raton en el espacio del desplegable (girado o no).
                const UiRect box = dl->rect;
                const Vec2 mouse = localPoint(dl, input.mouse_x, input.mouse_y);
                const int count = static_cast<int>(d->options.size());
                const int visible = std::clamp(d->max_visible, 1, std::max(count, 1));
                const UiRect list{box.x, dropdownItemRect(box, *d, 0).y + d->list_scroll * box.h, box.w,
                                  box.h * static_cast<float>(visible)};
                const bool over_list = list.contains(mouse.x, mouse.y);
                over_dropdown_list = over_list;
                if (over_list) {
                    capturing_mouse_ = true;
                    if (input.wheel != 0.0f) {
                        d->list_scroll = std::clamp(d->list_scroll - input.wheel, 0.0f,
                                                    static_cast<float>(std::max(count - visible, 0)));
                    }
                }
                const float max_scroll = static_cast<float>(std::max(count - visible, 0));
                const float item_h = std::max(box.h, 1.0f);
                // Pulsar en la lista no elige todavia: se arrastra con el dedo (o el
                // raton) y elige al soltar sin haberse movido, como en el movil.
                if (input.mouse_pressed && over_list) {
                    consumed = true;
                    list_drag_ = true;
                    list_drag_moved_ = false;
                    list_drag_start_y_ = list_drag_last_y_ = mouse.y;
                }
                int pick_index = -1;
                if (list_drag_) {
                    consumed = true;
                    capturing_mouse_ = true;
                    const float dy = mouse.y - list_drag_last_y_;
                    list_drag_last_y_ = mouse.y;
                    if (std::abs(mouse.y - list_drag_start_y_) > std::max(item_h * 0.3f, 8.0f)) list_drag_moved_ = true;
                    if (list_drag_moved_ && max_scroll > 0.0f) {
                        d->list_scroll = std::clamp(d->list_scroll - dy / item_h, 0.0f, max_scroll);
                    }
                    if (input.mouse_released || !input.mouse_down) {
                        list_drag_ = false;
                        if (!list_drag_moved_ && over_list) {
                            pick_index = static_cast<int>(std::floor((mouse.y - list.y) / item_h + d->list_scroll));
                            if (pick_index < 0 || pick_index >= count) pick_index = -2;  // fuera: solo cerrar
                        }
                    }
                } else if (input.mouse_pressed) {
                    list_drag_ = false;
                    pick_index = -2;  // pulsar fuera de la lista: cerrarla
                }
                if (pick_index != -1) {
                    consumed = true;
                    const int index = pick_index;
                    if (index >= 0 && index < count) {
                        d->value = index;
                        if (!d->on_change.empty()) {
                            ecs::Entity src = world.wrap(open_dropdown_);
                            UiEvent ev;
                            ev.source = src;
                            ev.target = targetOf(world, src, d->target);
                            ev.method = d->on_change;
                            ev.kind = UiEvent::Kind::Number;
                            ev.number = static_cast<float>(index + 1);
                            ev.text = d->options[static_cast<std::size_t>(index)];
                            events_.push_back(ev);
                        }
                    }
                    list_drag_ = false;
                    d->open = false;
                    open_dropdown_ = entt::null;
                    pressed_ = entt::null;
                }
            }
        }
        // Como el raycast de uGUI: decide el elemento mas arriba que recibe el
        // raton. Si es un control, ese; si no, el control que lo contiene (el
        // icono o el texto de un boton cuentan como el boton); si tampoco, nada:
        // un panel opaco tapa los botones que tiene debajo (antes el clic lo
        // atravesaba y pulsaba lo de abajo).
        const auto is_control = [](const ecs::Entity& x) {
            return x.has<Button>() || x.has<Slider>() || x.has<InputField>() || x.has<Toggle>() || x.has<Dropdown>();
        };
        for (auto it = laid_.rbegin(); it != laid_.rend() && !consumed; ++it) {
            if (!hitAt(*it, input.mouse_x, input.mouse_y)) continue;
            const ecs::Entity e = world.wrap(it->entity);
            const Image* image = e.tryGet<Image>();
            const bool blocks_image = image != nullptr && image->raycast_target && image->alpha > 0.0f;
            // Un texto con enlaces (on_link) tambien recibe el raton.
            const Text* text = e.tryGet<Text>();
            const bool link_text = text != nullptr && !text->on_link.empty();
            if (!is_control(e) && !blocks_image && !link_text && !e.has<ScrollView>() && !e.has<EventTrigger>()) continue;
            capturing_mouse_ = true;
            for (ecs::Entity p = e; p.valid(); p = p.parent()) {
                if (is_control(p)) {
                    hovered = p.handle();
                    break;
                }
                if (p.has<Canvas>()) break;
            }
            break;
        }
        // Un control de un grupo que no responde (UICanvasGroup.interactable) no se pulsa.
        if (hovered != entt::null && any_group_) {
            const Laid* hl = laidOf(hovered);
            if (hl != nullptr && !hl->interactable) hovered = entt::null;
        }
        // UIEventTrigger bajo el raton (o el padre que lo tiene).
        const entt::entity trigger = over_dropdown_list ? entt::entity{entt::null}
                                                        : triggerAt(world, input.mouse_x, input.mouse_y, entt::null);
        const EventTrigger* trigger_events = trigger != entt::null ? world.registry().try_get<EventTrigger>(trigger) : nullptr;
        const bool trigger_drags = trigger_events != nullptr &&
                                   (!trigger_events->on_drag_begin.empty() || !trigger_events->on_drag.empty() ||
                                    !trigger_events->on_drag_end.empty());
        if (drag_active_) capturing_mouse_ = true;
        // ScrollView bajo el raton: rueda y arrastre (con inercia al soltar).
        ScrollView* wheel_target = nullptr;
        entt::entity scroll_under = entt::null;
        for (auto it = laid_.rbegin(); it != laid_.rend(); ++it) {
            if (!hitAt(*it, input.mouse_x, input.mouse_y)) continue;
            if (ScrollView* sv = world.registry().try_get<ScrollView>(it->entity)) {
                wheel_target = sv;
                scroll_under = it->entity;
                break;
            }
        }
        if (wheel_target != nullptr && input.wheel != 0.0f && open_dropdown_ == entt::null) {
            if (wheel_target->vertical) wheel_target->scroll.y -= input.wheel * wheel_target->wheel_speed;
            else if (wheel_target->horizontal) wheel_target->scroll.x -= input.wheel * wheel_target->wheel_speed;
            wheel_target->velocity = Vec2{};
        }
        if (input.mouse_pressed && !consumed && scroll_under != entt::null && !trigger_drags &&
            (hovered == entt::null || !world.wrap(hovered).has<Slider>())) {
            scroll_drag_ = scroll_under;
            scroll_drag_last_ = scroll_drag_start_ = Vec2{input.mouse_x, input.mouse_y};
            scroll_drag_moved_ = false;
            if (ScrollView* sv = world.registry().try_get<ScrollView>(scroll_under)) sv->velocity = Vec2{};  // el dedo la para
        }
        if (scroll_drag_ != entt::null) {
            ScrollView* sv = world.registry().valid(scroll_drag_) ? world.registry().try_get<ScrollView>(scroll_drag_) : nullptr;
            const float sc = std::max(scaleOf(scroll_drag_), 1e-3f);
            if (sv == nullptr || !input.mouse_down) {
                scroll_drag_ = entt::null;
            } else {
                // Umbral de arrastre (pixeles de pantalla, como el "touch slop" de
                // Android): hasta pasarlo es un toque sobre lo de dentro y no
                // desplaza; al pasarlo desplaza y ya no hay clic ni slider.
                if (!scroll_drag_moved_) {
                    const float tx = input.mouse_x - scroll_drag_start_.x;
                    const float ty = input.mouse_y - scroll_drag_start_.y;
                    const float along = sv->vertical && !sv->horizontal ? std::abs(ty)
                                        : sv->horizontal && !sv->vertical ? std::abs(tx)
                                                                          : std::abs(tx) + std::abs(ty);
                    if (along > 10.0f) {
                        scroll_drag_moved_ = true;
                        scroll_drag_last_ = Vec2{input.mouse_x, input.mouse_y};
                        pressed_ = entt::null;
                        dragging_ = entt::null;
                    }
                }
                if (scroll_drag_moved_) {
                    // Girado o escalado: el movimiento en su espacio.
                    Vec2 move{input.mouse_x - scroll_drag_last_.x, input.mouse_y - scroll_drag_last_.y};
                    if (const Laid* sl = laidOf(scroll_drag_); sl != nullptr && sl->transformed) move = sl->inverse.applyVector(move);
                    const Vec2 delta{move.x / sc, move.y / sc};
                    scroll_drag_last_ = Vec2{input.mouse_x, input.mouse_y};
                    if (sv->horizontal) sv->scroll.x -= delta.x;
                    if (sv->vertical) sv->scroll.y -= delta.y;
                    if (dt > 0.0f) {
                        // Suavizada: un frame sin evento de movimiento (el toque llega
                        // a trompicones) ya no deja la inercia a cero al soltar.
                        const Vec2 v{sv->horizontal ? -delta.x / dt : 0.0f, sv->vertical ? -delta.y / dt : 0.0f};
                        sv->velocity = Vec2{sv->velocity.x * 0.4f + v.x * 0.6f, sv->velocity.y * 0.4f + v.y * 0.6f};
                    }
                }
            }
        }
        if (input.mouse_pressed && !consumed) {
            pressed_ = hovered;
            if (hovered == entt::null || !world.wrap(hovered).has<InputField>()) focused_ = entt::null;
            if (hovered != entt::null) {
                ecs::Entity e = world.wrap(hovered);
                if (InputField* field = e.tryGet<InputField>(); field != nullptr && field->interactable) {
                    // El cursor donde se hizo clic (con Mayus, amplia la seleccion).
                    const bool was_focused = focused_ == hovered;
                    focused_ = hovered;
                    placeCaret(hovered, *field, input, input.shift && was_focused);
                }
                if (Slider* slider = e.tryGet<Slider>(); slider != nullptr && slider->interactable) dragging_ = hovered;
            }
            // Navegacion: el clic elige ese control sin ensenar el contorno
            // (el raton no rompe la seleccion: pulsar fuera no la quita).
            if (!frame_nav_canvases_.empty()) {
                const Laid* hl = laidOf(hovered);
                if (hl != nullptr && navigationCanvas(hl->canvas) && selectable(world, *hl)) setSelected(world, hovered);
                nav_highlight_ = false;
            }
        }
        // Arrastrar dentro del campo con el foco: seleccionar.
        if (input.mouse_down && !input.mouse_pressed && pressed_ != entt::null && pressed_ == focused_ &&
            world.registry().valid(pressed_)) {
            if (InputField* field = world.registry().try_get<InputField>(pressed_)) placeCaret(pressed_, *field, input, true);
        }
        // Soltar sobre el mismo control: clic.
        if (input.mouse_released) {
            if (pressed_ != entt::null && pressed_ == hovered && world.registry().valid(pressed_)) {
                activate(world, world.wrap(pressed_));
            }
            pressed_ = entt::null;
            dragging_ = entt::null;
        }
        // Arrastrar un slider.
        if (dragging_ != entt::null && world.registry().valid(dragging_) && input.mouse_down) {
            const Laid* sl = laidOf(dragging_);
            if (sl != nullptr && sl->rect.w > 1.0f) {
                const Vec2 mouse = localPoint(sl, input.mouse_x, input.mouse_y);
                setSlider(world, world.wrap(dragging_), std::clamp((mouse.x - sl->rect.x) / sl->rect.w, 0.0f, 1.0f));
            }
        }
        // UIEventTrigger: entrar/salir, pulsar/soltar, clics, pulsacion larga,
        // arrastrar y soltar; y los enlaces de los UIText.
        updatePointerEvents(world, input, trigger, consumed, time);
        updateLinks(world, input, consumed || over_dropdown_list);
        // Escribir en el campo con el foco.
        if (focused_ != entt::null && world.registry().valid(focused_)) {
            ecs::Entity e = world.wrap(focused_);
            if (InputField* field = e.tryGet<InputField>()) {
                editField(world, e, *field, input, hovered);
                ignore_enter_ = false;
            } else {
                focused_ = entt::null;
            }
        }
        // Teclado y mando (Canvas con navegacion).
        updateNavigation(world, nav, was_typing);
    } else {
        pressed_ = dragging_ = focused_ = entt::null;
        scroll_drag_ = entt::null;
        list_drag_ = false;
        hover_trigger_ = right_target_ = drag_source_ = entt::null;
        drag_active_ = false;
        down_target_ = {entt::null, entt::null, entt::null};
        long_target_ = link_entity_ = entt::null;
        long_fired_ = false;
        selected_ = entt::null;
        nav_highlight_ = false;
        nav_canvases_.clear();
        dropdown_nav_ = -1;
        pending_select_ = entt::null;
    }
    // Inercia de los ScrollView que no se arrastran.
    if (dt > 0.0f) {
        for (const entt::entity h : world.registry().view<ScrollView>()) {
            if (h == scroll_drag_) continue;
            ScrollView& sv = world.registry().get<ScrollView>(h);
            if (!sv.inertia) {
                sv.velocity = Vec2{};
                continue;
            }
            if (std::abs(sv.velocity.x) + std::abs(sv.velocity.y) < 1.0f) continue;
            sv.scroll.x += sv.velocity.x * dt;
            sv.scroll.y += sv.velocity.y * dt;
            const float k = std::exp(-std::max(sv.deceleration, 0.1f) * dt);
            sv.velocity = Vec2{sv.velocity.x * k, sv.velocity.y * k};
        }
    }

    DrawState state;
    state.hovered[0] = hovered;
    state.pressed[0] = pressed_;
    state.focused = focused_;
    buildDraw(world, laid_, state, input, interactive, time, draw_);
}

namespace {

UiRect intersect(const UiRect& a, const UiRect& b) {
    const float x0 = std::max(a.x, b.x);
    const float y0 = std::max(a.y, b.y);
    const float x1 = std::min(a.x + a.w, b.x + b.w);
    const float y1 = std::min(a.y + a.h, b.y + b.h);
    return UiRect{x0, y0, std::max(x1 - x0, 0.0f), std::max(y1 - y0, 0.0f)};
}

UiRect scaled(const UiRect& r, float s) { return UiRect{r.x * s, r.y * s, r.w * s, r.h * s}; }

float alignFactor(int a) { return a == 0 ? 0.0f : (a == 1 ? 0.5f : 1.0f); }

std::vector<ecs::Entity> activeChildren(ecs::World& world, const ecs::Entity& e) {
    std::vector<ecs::Entity> out;
    for (const entt::entity c : e.children()) {
        const ecs::Entity child = world.wrap(c);
        if (child.activeSelf()) out.push_back(child);
    }
    return out;
}

// Coloca hijos de tamano `sizes` en `area` con el LayoutGroup; devuelve el
// tamano del contenido (con margenes).
Vec2 placeChildren(const LayoutGroup& lg, const UiRect& area, const std::vector<Vec2>& sizes, std::vector<UiRect>& out) {
    out.assign(sizes.size(), UiRect{});
    const UiRect inner{area.x + lg.padding.x, area.y + lg.padding.y, std::max(area.w - lg.padding.x * 2.0f, 0.0f),
                       std::max(area.h - lg.padding.y * 2.0f, 0.0f)};
    const std::size_t n = sizes.size();
    if (n == 0) return Vec2{lg.padding.x * 2.0f, lg.padding.y * 2.0f};
    const float ah = alignFactor(static_cast<int>(lg.child_h));
    const float av = alignFactor(static_cast<int>(lg.child_v));
    if (lg.type == LayoutType::Grid) {
        const float cw = std::max(lg.cell_size.x, 1.0f);
        const float ch = std::max(lg.cell_size.y, 1.0f);
        int cols = lg.columns > 0 ? lg.columns
                                  : std::max(1, static_cast<int>(std::floor((inner.w + lg.spacing.x) / (cw + lg.spacing.x))));
        cols = std::min(cols, static_cast<int>(n));
        const int rows = static_cast<int>((n + static_cast<std::size_t>(cols) - 1) / static_cast<std::size_t>(cols));
        const float gw = static_cast<float>(cols) * cw + static_cast<float>(cols - 1) * lg.spacing.x;
        const float gh = static_cast<float>(rows) * ch + static_cast<float>(rows - 1) * lg.spacing.y;
        const float x0 = inner.x + std::max(inner.w - gw, 0.0f) * ah;
        const float y0 = inner.y + std::max(inner.h - gh, 0.0f) * av;
        for (std::size_t i = 0; i < n; ++i) {
            const int c = static_cast<int>(i) % cols;
            const int r = static_cast<int>(i) / cols;
            out[i] = UiRect{x0 + static_cast<float>(c) * (cw + lg.spacing.x), y0 + static_cast<float>(r) * (ch + lg.spacing.y),
                            cw, ch};
        }
        return Vec2{gw + lg.padding.x * 2.0f, gh + lg.padding.y * 2.0f};
    }
    const bool vertical = lg.type == LayoutType::Vertical;
    const float spacing = vertical ? lg.spacing.y : lg.spacing.x;
    float total = spacing * static_cast<float>(n - 1);
    float cross_max = 0.0f;
    for (const Vec2& s : sizes) {
        total += vertical ? s.y : s.x;
        cross_max = std::max(cross_max, vertical ? s.x : s.y);
    }
    const float along_space = vertical ? inner.h : inner.w;
    const float cross_space = vertical ? inner.w : inner.h;
    const float extra = lg.expand_height && total < along_space ? (along_space - total) / static_cast<float>(n) : 0.0f;
    float cursor = (vertical ? inner.y : inner.x);
    if (extra == 0.0f && total < along_space) cursor += (along_space - total) * (vertical ? av : ah);
    for (std::size_t i = 0; i < n; ++i) {
        const float along = (vertical ? sizes[i].y : sizes[i].x) + extra;
        const float cross = lg.expand_width ? cross_space : (vertical ? sizes[i].x : sizes[i].y);
        const float cross_pos = (vertical ? inner.x : inner.y) + (cross_space - cross) * (vertical ? ah : av);
        out[i] = vertical ? UiRect{cross_pos, cursor, cross, along} : UiRect{cursor, cross_pos, along, cross};
        cursor += along + spacing;
    }
    const float cross_content = lg.expand_width ? cross_space : cross_max;
    return vertical ? Vec2{cross_content + lg.padding.x * 2.0f, total + lg.padding.y * 2.0f}
                    : Vec2{total + lg.padding.x * 2.0f, cross_content + lg.padding.y * 2.0f};
}

Vec2 preferredSize(ecs::World& world, const ecs::Entity& e, float width_hint, int depth = 0);

std::vector<Vec2> childSizes(ecs::World& world, const LayoutGroup& lg, const std::vector<ecs::Entity>& kids, float area_w,
                             int depth) {
    std::vector<Vec2> sizes;
    sizes.reserve(kids.size());
    const float inner_w = std::max(area_w - lg.padding.x * 2.0f, 0.0f);
    for (const ecs::Entity& k : kids) {
        const float hint = lg.type == LayoutType::Vertical && lg.expand_width ? inner_w : -1.0f;
        sizes.push_back(preferredSize(world, k, hint, depth + 1));
    }
    return sizes;
}

// Tamano que quiere un elemento: el de su RectTransform o, con un LayoutGroup
// que se ajusta al contenido, el de sus hijos.
Vec2 preferredSize(ecs::World& world, const ecs::Entity& e, float width_hint, int depth) {
    const RectTransform* rt = e.tryGet<RectTransform>();
    Vec2 base = rt != nullptr ? Vec2{std::max(rt->size.x, 0.0f), std::max(rt->size.y, 0.0f)} : Vec2{100.0f, 30.0f};
    if (width_hint > 0.0f) base.x = width_hint;
    const LayoutGroup* lg = e.tryGet<LayoutGroup>();
    if (lg == nullptr || !lg->fit_content || depth > 32) return base;
    const std::vector<ecs::Entity> kids = activeChildren(world, e);
    std::vector<UiRect> rects;
    const Vec2 content = placeChildren(*lg, UiRect{0.0f, 0.0f, base.x, base.y}, childSizes(world, *lg, kids, base.x, depth), rects);
    if (lg->type == LayoutType::Horizontal) return Vec2{content.x, base.y};
    return Vec2{base.x, content.y};
}

}  // namespace

void UiSystem::layoutCanvas(ecs::World& world, const ecs::Entity& canvas, const UiRect& root, float scale,
                            std::vector<Laid>& out) const {
    NodeState state;
    state.canvas = canvas.handle();
    if (const CanvasGroup* g = canvas.tryGet<CanvasGroup>()) {
        state.alpha = std::clamp(g->alpha, 0.0f, 1.0f);
        state.interactable = g->interactable;
        state.blocks = g->blocks_raycasts;
    }
    for (const ecs::Entity& child : activeChildren(world, canvas)) {
        UiRect r = root;
        if (const RectTransform* rt = child.tryGet<RectTransform>()) r = layoutRect(*rt, root);
        if (const LayoutGroup* lg = child.tryGet<LayoutGroup>(); lg != nullptr && lg->fit_content) {
            const Vec2 pref = preferredSize(world, child, r.w);
            if (lg->type == LayoutType::Horizontal) r.w = pref.x;
            else r.h = pref.y;
        }
        layoutNode(world, child, r, scale, state, out);
    }
}

// El elemento (con su rectangulo ya calculado) y, debajo, sus hijos: con su
// LayoutGroup, dentro de su ScrollView (desplazados y recortados) o con sus
// RectTransform. Los rectangulos son siempre sin giro ni escala (los
// LayoutGroup no los ven); el giro y la escala van aparte (xform), heredados.
void UiSystem::layoutNode(ecs::World& world, const ecs::Entity& e, const UiRect& rect_in, float scale, const NodeState& parent,
                          std::vector<Laid>& out) const {
    UiRect rect = rect_in;
    const std::vector<ecs::Entity> kids = activeChildren(world, e);
    const LayoutGroup* lg = e.tryGet<LayoutGroup>();
    std::vector<UiRect> rects;
    Vec2 content{};
    if (lg != nullptr) {
        content = placeChildren(*lg, rect, childSizes(world, *lg, kids, rect.w, 0), rects);
        if (lg->fit_content) {
            if (lg->type == LayoutType::Horizontal) rect.w = content.x;
            else rect.h = content.y;
            content = placeChildren(*lg, rect, childSizes(world, *lg, kids, rect.w, 0), rects);
        }
    } else {
        rects.resize(kids.size());
        for (std::size_t i = 0; i < kids.size(); ++i) {
            UiRect r = rect;
            if (const RectTransform* rt = kids[i].tryGet<RectTransform>()) r = layoutRect(*rt, rect);
            if (const LayoutGroup* klg = kids[i].tryGet<LayoutGroup>(); klg != nullptr && klg->fit_content) {
                const Vec2 pref = preferredSize(world, kids[i], r.w);
                if (klg->type == LayoutType::Horizontal) r.w = pref.x;
                else r.h = pref.y;
            }
            rects[i] = r;
            content.x = std::max(content.x, r.x + r.w - rect.x);
            content.y = std::max(content.y, r.y + r.h - rect.y);
        }
    }
    const UiRect px = scaled(rect, scale);
    NodeState state = parent;
    // Giro y escala propios, sobre su pivote.
    if (const RectTransform* rt = e.tryGet<RectTransform>();
        rt != nullptr && (rt->rotation != 0.0f || rt->scale.x != 1.0f || rt->scale.y != 1.0f)) {
        const Vec2 pivot{px.x + px.w * rt->pivot.x, px.y + px.h * rt->pivot.y};
        const UiXform own = UiXform::rotateScaleAbout(pivot, rt->rotation, rt->scale);
        state.xform = parent.transformed ? parent.xform * own : own;
        state.transformed = true;
    }
    // Grupo (UICanvasGroup).
    if (const CanvasGroup* g = e.tryGet<CanvasGroup>()) {
        const float a = std::clamp(g->alpha, 0.0f, 1.0f);
        if (g->ignore_parent_groups) {
            state.alpha = a;
            state.interactable = g->interactable;
            state.blocks = g->blocks_raycasts;
        } else {
            state.alpha *= a;
            state.interactable = state.interactable && g->interactable;
            state.blocks = state.blocks && g->blocks_raycasts;
        }
    }
    Laid laid;
    laid.entity = e.handle();
    laid.rect = px;
    laid.parent = rect_in;
    laid.scale = scale;
    laid.clipped = parent.clipped;
    laid.clip = parent.clip;
    laid.transformed = state.transformed;
    laid.xform = state.xform;
    laid.alpha = state.alpha;
    laid.interactable = state.interactable;
    laid.blocks = state.blocks;
    laid.canvas = state.canvas;
    laid.shape = parent.shape;
    if (state.transformed) {
        if (state.xform.invertible()) laid.inverse = state.xform.inverse();
        else laid.shape = std::make_shared<UiClipShape>();  // escala 0: ni se ve ni recibe el raton
    }
    // Mascara eliptica o por sprite: recorta tambien su propia imagen.
    const Mask* mask = e.tryGet<Mask>();
    if (mask != nullptr && mask->enabled && mask->shape != MaskShape::Rectangle &&
        (laid.shape == nullptr || !laid.shape->empty())) {
        const Image* image = e.tryGet<Image>();
        const std::string& texture = mask->texture.empty() && image != nullptr ? image->texture : mask->texture;
        laid.shape = maskShape(e.handle(), *mask, texture, px, state.transformed ? state.xform : UiXform{}, laid.shape);
    }
    out.push_back(laid);

    NodeState child = state;
    child.shape = laid.shape;
    ScrollView* sv = e.tryGet<ScrollView>();
    if (sv != nullptr || (mask != nullptr && mask->enabled && mask->shape == MaskShape::Rectangle)) {
        if (!state.transformed || state.xform.axisAligned()) {
            // Sigue siendo un rectangulo de la pantalla: tijera, como antes.
            const UiRect box = state.transformed ? transformedBounds(px, state.xform) : px;
            child.clip = parent.clipped ? intersect(parent.clip, box) : box;
            child.clipped = true;
        } else {
            child.shape = intersectShapes(child.shape, shapeFromPolygon(rectPolygon(px, state.xform)));
        }
    }
    if (sv != nullptr) {
        sv->content = content;
        const float max_x = sv->horizontal ? std::max(content.x - rect.w, 0.0f) : 0.0f;
        const float max_y = sv->vertical ? std::max(content.y - rect.h, 0.0f) : 0.0f;
        sv->scroll.x = std::clamp(sv->scroll.x, 0.0f, max_x);
        sv->scroll.y = std::clamp(sv->scroll.y, 0.0f, max_y);
        for (UiRect& r : rects) {
            r.x -= sv->scroll.x;
            r.y -= sv->scroll.y;
        }
    }
    for (std::size_t i = 0; i < kids.size(); ++i) layoutNode(world, kids[i], rects[i], scale, child, out);
}

UiRect UiSystem::dropdownItemRect(const UiRect& box, const Dropdown& d, int i) const {
    const int count = static_cast<int>(d.options.size());
    const int visible = std::clamp(d.max_visible, 1, std::max(count, 1));
    const float h = box.h;
    const float list_h = h * static_cast<float>(visible);
    // Hacia abajo si cabe; si no, hacia arriba.
    const bool up = view_height_ > 0.0f && box.y + box.h + list_h > view_height_ && box.y - list_h >= 0.0f;
    const float top = up ? box.y - list_h : box.y + box.h;
    return UiRect{box.x, top + (static_cast<float>(i) - d.list_scroll) * h, box.w, h};
}

ecs::Entity UiSystem::targetOf(ecs::World& world, ecs::Entity source, const Uuid& target) const {
    const ecs::Entity t = target.valid() ? world.find(target) : ecs::Entity{};
    return t.valid() ? t : source;
}

void UiSystem::activate(ecs::World& world, ecs::Entity e) {
    if (Dropdown* d = e.tryGet<Dropdown>(); d != nullptr && d->interactable) {
        d->open = !d->open;
        if (d->open) {
            if (open_dropdown_ != entt::null && open_dropdown_ != e.handle() && world.registry().valid(open_dropdown_)) {
                if (Dropdown* other = world.registry().try_get<Dropdown>(open_dropdown_)) other->open = false;
            }
            open_dropdown_ = e.handle();
            const int count = static_cast<int>(d->options.size());
            const int visible = std::clamp(d->max_visible, 1, std::max(count, 1));
            d->list_scroll = static_cast<float>(std::clamp(d->value - visible / 2, 0, std::max(count - visible, 0)));
            dropdown_nav_ = d->value;
        } else if (open_dropdown_ == e.handle()) {
            open_dropdown_ = entt::null;
        }
    }
    if (Button* button = e.tryGet<Button>(); button != nullptr && button->interactable && !button->on_click.empty()) {
        UiEvent ev;
        ev.source = e;
        ev.target = targetOf(world, e, button->target);
        ev.method = button->on_click;
        events_.push_back(ev);
    }
    if (Toggle* toggle = e.tryGet<Toggle>(); toggle != nullptr && toggle->interactable) {
        toggle->on = !toggle->on;
        if (!toggle->on_change.empty()) {
            UiEvent ev;
            ev.source = e;
            ev.target = targetOf(world, e, toggle->target);
            ev.method = toggle->on_change;
            ev.kind = UiEvent::Kind::Bool;
            ev.flag = toggle->on;
            events_.push_back(ev);
        }
    }
}

void UiSystem::setSlider(ecs::World& world, ecs::Entity e, float t) {
    Slider* slider = e.tryGet<Slider>();
    if (slider == nullptr || !slider->interactable) return;
    float value = slider->min + (slider->max - slider->min) * t;
    if (slider->whole_numbers) value = std::round(value);
    if (value == slider->value) return;
    slider->value = value;
    if (!slider->on_change.empty()) {
        UiEvent ev;
        ev.source = e;
        ev.target = targetOf(world, e, slider->target);
        ev.method = slider->on_change;
        ev.kind = UiEvent::Kind::Number;
        ev.number = value;
        events_.push_back(ev);
    }
}

void UiSystem::pickDropdown(ecs::World& world, entt::entity entity, Dropdown& d, int index) {
    const int count = static_cast<int>(d.options.size());
    if (index >= 0 && index < count) {
        d.value = index;
        if (!d.on_change.empty()) {
            ecs::Entity src = world.wrap(entity);
            UiEvent ev;
            ev.source = src;
            ev.target = targetOf(world, src, d.target);
            ev.method = d.on_change;
            ev.kind = UiEvent::Kind::Number;
            ev.number = static_cast<float>(index + 1);
            ev.text = d.options[static_cast<std::size_t>(index)];
            events_.push_back(ev);
        }
    }
    list_drag_ = false;
    d.open = false;
    if (open_dropdown_ == entity) open_dropdown_ = entt::null;
    pressed_ = entt::null;
}

bool UiSystem::focus(ecs::World& world, entt::entity field) {
    if (field == entt::null) {
        focused_ = entt::null;
        return true;
    }
    InputField* f = world.registry().valid(field) ? world.registry().try_get<InputField>(field) : nullptr;
    if (f == nullptr || !f->interactable) return false;
    focused_ = field;
    f->caret = f->anchor = static_cast<int>(f->text.size());
    // El Enter que abrio el chat (el script lo vio antes que la interfaz) no lo envia.
    ignore_enter_ = true;
    return true;
}

void UiSystem::placeCaret(entt::entity entity, InputField& field, const UiInput& input, bool keep_anchor) const {
    const Laid* l = laidOf(entity);
    if (l == nullptr) return;
    const UiRect& r = l->rect;
    const float s = l->scale;
    const float px = field.font_size * s * gameplay::accessibility().text_scale;
    const float x = localPoint(l, input.mouse_x, input.mouse_y).x - (r.x + 10.0f * s) + field.scroll;
    const int previous = clampCaret(field.text, field.caret);
    field.caret = caretAtX(field, input, px, x);
    if (!keep_anchor) field.anchor = field.caret;
    else if (field.anchor < 0) field.anchor = previous;
}

void UiSystem::editField(ecs::World& world, ecs::Entity e, InputField& field, const UiInput& input, entt::entity hovered) {
    std::string& text = field.text;
    int caret = clampCaret(text, field.caret);
    int anchor = field.anchor < 0 ? caret : clampCaret(text, field.anchor);
    bool changed = false;
    const auto lo = [&] { return std::min(caret, anchor); };
    const auto hi = [&] { return std::max(caret, anchor); };
    const auto eraseSelection = [&] {
        if (caret == anchor) return false;
        const int a = lo();
        text.erase(static_cast<std::size_t>(a), static_cast<std::size_t>(hi() - a));
        caret = anchor = a;
        changed = true;
        return true;
    };
    const auto insert = [&](const std::string& raw, bool spaces) {
        std::string s = singleLine(raw, spaces);
        if (s.empty()) return;
        eraseSelection();
        // max_length en caracteres, no en bytes.
        if (field.max_length > 0) s = utf8Prefix(s, std::max(field.max_length - utf8Length(text), 0));
        if (s.empty()) return;
        text.insert(static_cast<std::size_t>(caret), s);
        caret += static_cast<int>(s.size());
        anchor = caret;
        changed = true;
    };
    const auto moveTo = [&](int to) {
        caret = to;
        if (!input.shift) anchor = caret;
    };
    if ((input.double_click && hovered == e.handle()) || input.select_all) {
        anchor = 0;
        caret = static_cast<int>(text.size());
    }
    // Portapapeles (nunca el de una contrasena).
    if ((input.copy || input.cut) && !field.password && caret != anchor && input.set_clipboard) {
        input.set_clipboard(text.substr(static_cast<std::size_t>(lo()), static_cast<std::size_t>(hi() - lo())));
    }
    if (input.cut && !field.password) eraseSelection();
    if (input.paste) insert(input.clipboard, true);
    if (!input.typed.empty()) insert(input.typed, false);
    if (input.backspace && !eraseSelection() && caret > 0) {
        const int p = prevChar(text, caret);  // un caracter UTF-8 entero
        text.erase(static_cast<std::size_t>(p), static_cast<std::size_t>(caret - p));
        caret = anchor = p;
        changed = true;
    }
    if (input.key_delete && !eraseSelection() && caret < static_cast<int>(text.size())) {
        const int n = nextChar(text, caret);
        text.erase(static_cast<std::size_t>(caret), static_cast<std::size_t>(n - caret));
        anchor = caret;
        changed = true;
    }
    if (input.key_left) moveTo(!input.shift && caret != anchor ? lo() : prevChar(text, caret));
    if (input.key_right) moveTo(!input.shift && caret != anchor ? hi() : nextChar(text, caret));
    if (input.key_home) moveTo(0);
    if (input.key_end) moveTo(static_cast<int>(text.size()));
    field.caret = caret;
    field.anchor = anchor;

    if (changed && !field.on_change.empty()) {
        UiEvent ev;
        ev.source = e;
        ev.target = targetOf(world, e, field.target);
        ev.method = field.on_change;
        ev.kind = UiEvent::Kind::Text;
        ev.text = field.text;
        events_.push_back(ev);
    }
    if (input.enter && !ignore_enter_) {
        if (!field.on_submit.empty()) {
            UiEvent ev;
            ev.source = e;
            ev.target = targetOf(world, e, field.target);
            ev.method = field.on_submit;
            ev.kind = UiEvent::Kind::Text;
            ev.text = field.text;
            events_.push_back(ev);
        }
        field.anchor = field.caret;
        focused_ = entt::null;
    }
}

entt::entity UiSystem::triggerAt(ecs::World& world, float x, float y, entt::entity exclude) const {
    const ecs::Entity excluded = exclude != entt::null && world.registry().valid(exclude) ? world.wrap(exclude) : ecs::Entity{};
    for (auto it = laid_.rbegin(); it != laid_.rend(); ++it) {
        if (!hitAt(*it, x, y) || !world.registry().valid(it->entity)) continue;
        const ecs::Entity e = world.wrap(it->entity);
        if (excluded.valid() && (e == excluded || excluded.isAncestorOf(e))) continue;
        // Lo que recibe el raton: un control, una imagen que lo recibe, un
        // ScrollView o un elemento con eventos (los textos no tapan).
        const Image* image = e.tryGet<Image>();
        const bool blocks = e.has<Button>() || e.has<Slider>() || e.has<InputField>() || e.has<Toggle>() ||
                            e.has<Dropdown>() || e.has<ScrollView>() || e.has<EventTrigger>() ||
                            (image != nullptr && image->raycast_target && image->alpha > 0.0f);
        if (!blocks) continue;
        // Ese elemento o su padre mas cercano con eventos (dentro de su Canvas).
        for (ecs::Entity p = e; p.valid(); p = p.parent()) {
            if (p.has<EventTrigger>()) return p.handle();
            if (p.has<Canvas>()) break;
        }
        return entt::null;  // lo tapa algo sin eventos
    }
    return entt::null;
}

void UiSystem::pointerEvent(ecs::World& world, entt::entity source, std::string EventTrigger::*method, const UiInput& input,
                            int button, entt::entity other) {
    if (source == entt::null || !world.registry().valid(source)) return;
    const EventTrigger* t = world.registry().try_get<EventTrigger>(source);
    if (t == nullptr || (t->*method).empty()) return;
    const ecs::Entity src = world.wrap(source);
    UiEvent ev;
    ev.source = src;
    ev.target = targetOf(world, src, t->target);
    ev.method = t->*method;
    ev.kind = UiEvent::Kind::Pointer;
    ev.position = Vec2{input.mouse_x, input.mouse_y};
    ev.button = button;
    if (other != entt::null && world.registry().valid(other)) ev.other = world.wrap(other);
    events_.push_back(std::move(ev));
    last_pointer_ = events_.back();
    has_last_pointer_ = true;
}

void UiSystem::updatePointerEvents(ecs::World& world, const UiInput& input, entt::entity trigger, bool consumed, float time) {
    entt::registry& r = world.registry();
    if (hover_trigger_ != entt::null && !r.valid(hover_trigger_)) hover_trigger_ = entt::null;
    // Entrar y salir.
    if (trigger != hover_trigger_) {
        pointerEvent(world, hover_trigger_, &EventTrigger::on_exit, input, 0, entt::null);
        hover_trigger_ = trigger;
        pointerEvent(world, trigger, &EventTrigger::on_hover, input, 0, entt::null);
    }
    // Rueda: al elemento bajo el raton o a su padre mas cercano con on_scroll (una fila de una lista
    // pasa la rueda a la lista). Los scripts no ven la rueda en Input sobre la UI (filterGameInput).
    if (input.wheel != 0.0f && trigger != entt::null && r.valid(trigger)) {
        for (ecs::Entity p = world.wrap(trigger); p.valid(); p = p.parent()) {
            const EventTrigger* t = p.tryGet<EventTrigger>();
            if (t != nullptr && !t->on_scroll.empty()) {
                pointerEvent(world, p.handle(), &EventTrigger::on_scroll, input, 0, entt::null);
                if (!events_.empty()) events_.back().number = input.wheel;
                last_pointer_.number = input.wheel;
                break;
            }
            if (p.has<Canvas>()) break;
        }
    }
    // Pulsar y soltar con cualquier boton (el soltar, al que se pulso).
    const std::array<bool, 3> pressed{input.mouse_pressed, input.right_pressed, input.middle_pressed};
    const std::array<bool, 3> released{input.mouse_released, input.right_released, input.middle_released};
    for (int b = 0; b < 3; ++b) {
        const std::size_t i = static_cast<std::size_t>(b);
        if (down_target_[i] != entt::null && !r.valid(down_target_[i])) down_target_[i] = entt::null;
        if (pressed[i]) {
            down_target_[i] = consumed ? entt::entity{entt::null} : trigger;
            pointerEvent(world, down_target_[i], &EventTrigger::on_pointer_down, input, b, entt::null);
        }
        if (released[i]) {
            pointerEvent(world, down_target_[i], &EventTrigger::on_pointer_up, input, b, trigger);
            if (b == 2 && down_target_[i] != entt::null && down_target_[i] == trigger) {
                pointerEvent(world, trigger, &EventTrigger::on_middle_click, input, 2, entt::null);
            }
            down_target_[i] = entt::null;
        }
    }
    // Pulsacion larga: el izquierdo quieto long_press_time sobre el mismo.
    if (input.mouse_pressed && !consumed && trigger != entt::null && !r.get<EventTrigger>(trigger).on_long_press.empty()) {
        long_target_ = trigger;
        long_start_ = time;
        long_pos_ = Vec2{input.mouse_x, input.mouse_y};
        long_fired_ = false;
    }
    if (long_target_ != entt::null && input.mouse_down && !long_fired_) {
        const EventTrigger* lt = r.valid(long_target_) ? r.try_get<EventTrigger>(long_target_) : nullptr;
        const float dx = input.mouse_x - long_pos_.x;
        const float dy = input.mouse_y - long_pos_.y;
        const float slop = lt != nullptr ? std::max(lt->drag_threshold, 6.0f) : 6.0f;
        if (lt == nullptr || dx * dx + dy * dy > slop * slop || drag_active_) {
            long_target_ = entt::null;  // se movio: ya no es una pulsacion larga
        } else if (time - long_start_ >= std::max(lt->long_press_time, 0.0f)) {
            pointerEvent(world, long_target_, &EventTrigger::on_long_press, input, 0, entt::null);
            long_fired_ = true;
            pressed_ = entt::null;  // ni el clic del boton
        }
    }
    // Clic izquierdo: pulsar y soltar sobre el mismo, sin haber empezado a
    // arrastrar ni haber sido una pulsacion larga.
    if (input.mouse_pressed) left_target_ = consumed ? entt::entity{entt::null} : trigger;
    if (input.mouse_released) {
        if (left_target_ != entt::null && left_target_ == trigger && !(drag_active_ && drag_source_ == trigger) &&
            !(long_fired_ && left_target_ == long_target_)) {
            pointerEvent(world, trigger, &EventTrigger::on_click, input, 0, entt::null);
        }
        left_target_ = entt::null;
        long_target_ = entt::null;
        long_fired_ = false;
    } else if (!input.mouse_down) {
        long_target_ = entt::null;
        long_fired_ = false;
    }
    // Clic derecho: pulsar y soltar sobre el mismo.
    if (input.right_pressed) right_target_ = consumed ? entt::entity{entt::null} : trigger;
    if (input.right_released) {
        if (right_target_ != entt::null && right_target_ == trigger) {
            pointerEvent(world, trigger, &EventTrigger::on_right_click, input, 1, entt::null);
        }
        right_target_ = entt::null;
    }
    if (input.double_click && !consumed) pointerEvent(world, trigger, &EventTrigger::on_double_click, input, 0, entt::null);

    // Arrastrar: se pulsa encima y el raton se mueve drag_threshold pixeles.
    if (input.mouse_pressed && !consumed && trigger != entt::null) {
        const EventTrigger& t = r.get<EventTrigger>(trigger);
        if (!t.on_drag_begin.empty() || !t.on_drag.empty() || !t.on_drag_end.empty()) {
            drag_source_ = trigger;
            drag_active_ = false;
            drag_start_ = drag_last_ = Vec2{input.mouse_x, input.mouse_y};
        }
    }
    if (drag_source_ == entt::null) return;
    if (!r.valid(drag_source_) || !r.all_of<EventTrigger>(drag_source_)) {
        drag_source_ = entt::null;
        drag_active_ = false;
        return;
    }
    const Vec2 mouse{input.mouse_x, input.mouse_y};
    if (input.mouse_down) {
        if (!drag_active_) {
            const float threshold = std::max(r.get<EventTrigger>(drag_source_).drag_threshold, 0.0f);
            const float dx = mouse.x - drag_start_.x;
            const float dy = mouse.y - drag_start_.y;
            if (dx * dx + dy * dy >= threshold * threshold && (dx != 0.0f || dy != 0.0f)) {
                drag_active_ = true;
                capturing_mouse_ = true;
                // Ya no es un clic ni mueve un ScrollView.
                pressed_ = entt::null;
                scroll_drag_ = entt::null;
                pointerEvent(world, drag_source_, &EventTrigger::on_drag_begin, input, 0, entt::null);
                drag_last_ = mouse;
            }
        } else if (mouse.x != drag_last_.x || mouse.y != drag_last_.y) {
            pointerEvent(world, drag_source_, &EventTrigger::on_drag, input, 0, entt::null);
            drag_last_ = mouse;
        }
        return;
    }
    // Soltar.
    if (drag_active_) {
        entt::entity drop = triggerAt(world, mouse.x, mouse.y, drag_source_);
        if (drop != entt::null && r.get<EventTrigger>(drop).on_drop.empty()) drop = entt::null;
        pointerEvent(world, drop, &EventTrigger::on_drop, input, 0, drag_source_);
        pointerEvent(world, drag_source_, &EventTrigger::on_drag_end, input, 0, drop);
    }
    drag_source_ = entt::null;
    drag_active_ = false;
}

std::string UiSystem::linkAt(ecs::World& world, const Laid& l, float x, float y) const {
    const Text* text = world.registry().try_get<Text>(l.entity);
    if (text == nullptr || text->on_link.empty()) return {};
    UiDrawCommand c;
    c.rect = l.rect;
    c.scale = l.scale;
    fillTextCommand(c, *text, l.scale);
    if (!c.rich) return {};
    const std::string font = c.font;
    const TextPieceMeasure measure = [&font](const std::string& t, float size, bool bold) {
        return measureUiText(t, size, bold, font);
    };
    const TextLayout layout = layoutCommand(c, measure);
    const Vec2 p = localPoint(&l, x, y);
    const float lx = p.x - c.rect.x;
    const float ly = p.y - c.rect.y;
    for (const TextLine& line : layout.lines) {
        if (ly < line.y || ly >= line.y + line.height * std::max(c.line_spacing, 1.0f)) continue;
        for (const TextPiece& piece : line.pieces) {
            const float x0 = line.x + piece.x;
            if (!piece.link.empty() && lx >= x0 && lx < x0 + piece.width) return piece.link;
        }
    }
    return {};
}

void UiSystem::updateLinks(ecs::World& world, const UiInput& input, bool consumed) {
    if (!input.mouse_pressed && !input.mouse_released) return;
    const entt::registry& r = world.registry();
    // El texto con enlaces mas arriba bajo el raton (si no lo tapa nada).
    entt::entity hit = entt::null;
    std::string id;
    for (auto it = laid_.rbegin(); it != laid_.rend(); ++it) {
        if (!hitAt(*it, input.mouse_x, input.mouse_y) || !r.valid(it->entity)) continue;
        if (const Text* t = r.try_get<Text>(it->entity); t != nullptr && !t->on_link.empty()) {
            hit = it->entity;
            id = linkAt(world, *it, input.mouse_x, input.mouse_y);
            break;
        }
        const Image* image = r.try_get<Image>(it->entity);
        if (r.any_of<Button, Slider, InputField, Toggle, Dropdown, ScrollView, EventTrigger>(it->entity) ||
            (image != nullptr && image->raycast_target && image->alpha > 0.0f)) {
            break;
        }
    }
    if (input.mouse_pressed) {
        link_entity_ = consumed || id.empty() ? entt::entity{entt::null} : hit;
        link_id_ = link_entity_ != entt::null ? id : std::string();
    }
    if (input.mouse_released) {
        if (link_entity_ != entt::null && link_entity_ == hit && link_id_ == id && r.valid(hit)) {
            const Text& t = r.get<Text>(hit);
            const ecs::Entity src = world.wrap(hit);
            UiEvent ev;
            ev.source = src;
            ev.target = targetOf(world, src, t.link_target);
            ev.method = t.on_link;
            ev.kind = UiEvent::Kind::Text;
            ev.text = id;
            events_.push_back(std::move(ev));
        }
        link_entity_ = entt::null;
        link_id_.clear();
    }
}

void UiSystem::updateWorld(ecs::World& world, const std::array<UiPointer, kMaxPointers>& pointers, bool interactive,
                           float time) {
    world_canvases_.clear();
    for (UiPointerHit& h : pointer_hits_) h = UiPointerHit{};

    // Canvas raiz en modo Mundo.
    const std::vector<ecs::Entity> canvases = rootCanvases(world, true);

    std::vector<std::vector<Laid>> laid(canvases.size());
    std::vector<core::Quat> rotations(canvases.size());
    for (std::size_t i = 0; i < canvases.size(); ++i) {
        const Canvas& canvas = canvases[i].get<Canvas>();
        WorldCanvasDraw d;
        d.canvas = canvases[i].handle();
        d.width = std::max(canvas.reference.x, 1.0f);
        d.height = std::max(canvas.reference.y, 1.0f);
        Vec3 position, scale;
        core::Quat rotation;
        ecs::decomposeMatrix(canvases[i].worldMatrix(), position, rotation, scale);
        rotations[i] = core::normalize(rotation);
        d.transform = core::composeTrs(position, rotations[i], Vec3{1.0f, 1.0f, 1.0f});
        const float ppm = std::max(canvas.pixels_per_meter, 1.0f);
        d.size = Vec2{d.width / ppm * std::abs(scale.x), d.height / ppm * std::abs(scale.y)};
        layoutCanvas(world, canvases[i], UiRect{0.0f, 0.0f, d.width, d.height}, 1.0f, laid[i]);
        world_canvases_.push_back(std::move(d));
    }

    // Cada rayo: el panel mas cercano que corta, en pixeles de ese panel.
    DrawState state;
    std::array<int, kMaxPointers> hit_canvas{-1, -1};
    std::array<Vec2, kMaxPointers> hit_pixel{};
    for (std::size_t p = 0; p < kMaxPointers; ++p) {
        const UiPointer& pointer = pointers[p];
        if (!pointer.valid) continue;
        const Vec3 direction = core::normalize(pointer.direction);
        float best = std::numeric_limits<float>::max();
        for (std::size_t i = 0; i < world_canvases_.size(); ++i) {
            const WorldCanvasDraw& d = world_canvases_[i];
            const Vec3 center{d.transform.m[3][0], d.transform.m[3][1], d.transform.m[3][2]};
            const Vec3 normal = ecs::quatRotate(rotations[i], Vec3{0.0f, 0.0f, 1.0f});
            const float denom = core::dot(direction, normal);
            if (std::abs(denom) < 1e-5f) continue;
            const float t = core::dot(center - pointer.origin, normal) / denom;
            if (t <= 0.0f || t >= best) continue;
            const Vec3 point = pointer.origin + direction * t;
            const Vec3 local = ecs::quatRotate(ecs::quatConjugate(rotations[i]), point - center);
            const float u = local.x / std::max(d.size.x, 1e-5f) + 0.5f;
            const float v = 0.5f - local.y / std::max(d.size.y, 1e-5f);
            if (u < 0.0f || u > 1.0f || v < 0.0f || v > 1.0f) continue;
            best = t;
            hit_canvas[p] = static_cast<int>(i);
            hit_pixel[p] = Vec2{u * d.width, v * d.height};
            pointer_hits_[p] = UiPointerHit{true, t, point, d.canvas, false};
        }
        // El control mas arriba bajo el rayo.
        if (hit_canvas[p] >= 0) {
            const std::vector<Laid>& items = laid[static_cast<std::size_t>(hit_canvas[p])];
            for (auto it = items.rbegin(); it != items.rend(); ++it) {
                const ecs::Entity e = world.wrap(it->entity);
                const bool control = e.has<Button>() || e.has<Slider>() || e.has<InputField>() || e.has<Toggle>();
                const Vec2 hp = localPoint(&*it, hit_pixel[p].x, hit_pixel[p].y);
                if (control && it->blocks && it->interactable && it->rect.contains(hp.x, hp.y)) {
                    state.hovered[p] = it->entity;
                    pointer_hits_[p].over_control = true;
                    break;
                }
            }
        }
    }

    // Gatillo: pulsar y soltar sobre el mismo control es un clic; un Slider
    // se arrastra mientras se mantiene.
    for (std::size_t p = 0; p < kMaxPointers; ++p) {
        PointerState& ps = pointer_states_[p];
        const bool down = interactive && pointers[p].valid && pointers[p].down;
        if (!interactive) {
            ps = PointerState{};
            continue;
        }
        if (down && !ps.was_down) {
            ps.pressed = state.hovered[p];
            if (ps.pressed != entt::null && world.wrap(ps.pressed).has<Slider>()) ps.dragging = ps.pressed;
        }
        if (!down && ps.was_down) {
            if (ps.pressed != entt::null && ps.pressed == state.hovered[p] && world.registry().valid(ps.pressed)) {
                activate(world, world.wrap(ps.pressed));
            }
            ps.pressed = ps.dragging = entt::null;
        }
        if (down && ps.dragging != entt::null && world.registry().valid(ps.dragging) && hit_canvas[p] >= 0) {
            for (const Laid& l : laid[static_cast<std::size_t>(hit_canvas[p])]) {
                if (l.entity != ps.dragging || l.rect.w <= 1.0f) continue;
                const Vec2 hp = localPoint(&l, hit_pixel[p].x, hit_pixel[p].y);
                setSlider(world, world.wrap(ps.dragging), std::clamp((hp.x - l.rect.x) / l.rect.w, 0.0f, 1.0f));
                break;
            }
        }
        ps.was_down = down;
        state.pressed[p] = ps.pressed;
    }

    const UiInput no_mouse;
    for (std::size_t i = 0; i < world_canvases_.size(); ++i) {
        buildDraw(world, laid[i], state, no_mouse, false, time, world_canvases_[i].commands);
    }
}

// Lista de dibujo (en el orden de la jerarquia: de atras a delante).
void UiSystem::buildDraw(ecs::World& world, const std::vector<Laid>& laid, const DrawState& state, const UiInput& input,
                         bool interactive, float time, std::vector<UiDrawCommand>& out) {
    const auto hovered_by_any = [&](entt::entity e) {
        return std::find(state.hovered.begin(), state.hovered.end(), e) != state.hovered.end();
    };
    const auto pressed_by_any = [&](entt::entity e) {
        for (std::size_t p = 0; p < kMaxPointers; ++p) {
            if (state.pressed[p] == e && state.hovered[p] == e) return true;
        }
        return false;
    };
    std::vector<UiDrawCommand> late;     // barras de desplazamiento (encima de su contenido)
    std::vector<UiDrawCommand> overlay;  // listas abiertas de los Dropdown (encima de todo)
    // 3.0: lo de un elemento con giro o escala se hace en el espacio de su
    // rectangulo (sin giro) y al final se le pone su xform; sus recortes
    // propios pasan a ser poligonos y los de arriba siguen aparte. Tambien el
    // alfa de su grupo. Sin nada de eso, los comandos quedan como antes.
    const auto finish = [&](const Laid& src, std::vector<UiDrawCommand>& list, std::size_t begin, bool inherit_clip) {
        if (begin >= list.size()) return;
        const bool fade = src.alpha < 1.0f;
        if (!src.transformed && src.shape == nullptr && !fade) return;
        if (fade && src.alpha <= 0.0f) {
            list.resize(begin);
            return;
        }
        for (std::size_t i = begin; i < list.size(); ++i) {
            UiDrawCommand& c = list[i];
            if (fade) {
                c.color.w *= src.alpha;
                c.outline_color.w *= src.alpha;
            }
            if (src.transformed) {
                std::shared_ptr<const UiClipShape> shape = inherit_clip ? src.shape : nullptr;
                if (c.clipped) shape = intersectShapes(shape, shapeFromPolygon(rectPolygon(c.clip, src.xform)));
                c.xform = src.xform;
                c.shape = std::move(shape);
                c.clipped = inherit_clip && src.clipped;
                c.clip = inherit_clip ? src.clip : UiRect{};
            } else if (inherit_clip) {
                c.shape = src.shape;
            }
        }
    };
    const Vec2 mouse_px{input.mouse_x, input.mouse_y};
    for (const Laid& item : laid) {
        // Sin nada visible (escala 0 o fuera de su mascara).
        if (item.shape != nullptr && item.shape->empty()) continue;
        Laid local;
        const Laid* lp = &item;
        if (item.transformed) {
            local = item;
            local.clipped = false;
            local.clip = UiRect{};
            lp = &local;
        }
        const Laid& l = *lp;
        const std::size_t out_begin = out.size();
        const std::size_t late_begin = late.size();
        const std::size_t overlay_begin = overlay.size();
        const ecs::Entity e = world.wrap(l.entity);
        const UiRect& r = l.rect;
        const float s = l.scale;
        const bool group_ok = l.interactable;  // UICanvasGroup
        const bool nav_selected = nav_highlight_ && l.entity == selected_;
        float ring_radius = 0.0f;
        UiDrawCommand base;
        base.rect = r;
        base.entity = l.entity;
        base.clipped = l.clipped;
        base.clip = l.clip;
        base.scale = s;
        if (const ScrollView* sv = e.tryGet<ScrollView>()) {
            if (sv->background_alpha > 0.0f) {
                UiDrawCommand bg = base;
                bg.color = rgba(sv->background, sv->background_alpha);
                out.push_back(bg);
            }
            if (sv->show_scrollbar) {
                const float view_h = r.h / std::max(s, 1e-3f);
                const float view_w = r.w / std::max(s, 1e-3f);
                const float thick = 6.0f * s;
                if (sv->vertical && sv->content.y > view_h + 0.5f) {
                    const float frac = view_h / sv->content.y;
                    const float pos = sv->scroll.y / std::max(sv->content.y - view_h, 1.0f);
                    UiDrawCommand bar = base;
                    bar.rect = UiRect{r.x + r.w - thick - 2.0f * s, r.y + (r.h - r.h * frac) * pos, thick, r.h * frac};
                    bar.color = rgba(sv->scrollbar_color, 0.75f);
                    bar.radius = thick * 0.5f;
                    late.push_back(bar);
                }
                if (sv->horizontal && sv->content.x > view_w + 0.5f) {
                    const float frac = view_w / sv->content.x;
                    const float pos = sv->scroll.x / std::max(sv->content.x - view_w, 1.0f);
                    UiDrawCommand bar = base;
                    bar.rect = UiRect{r.x + (r.w - r.w * frac) * pos, r.y + r.h - thick - 2.0f * s, r.w * frac, thick};
                    bar.color = rgba(sv->scrollbar_color, 0.75f);
                    bar.radius = thick * 0.5f;
                    late.push_back(bar);
                }
            }
        }
        if (const Dropdown* d = e.tryGet<Dropdown>()) {
            const bool usable = d->interactable && group_ok;
            UiDrawCommand box = base;
            Vec3 bg = d->background;
            if ((hovered_by_any(l.entity) || nav_selected) && usable) bg = bg * 1.25f;
            box.color = rgba(bg, usable ? 1.0f : 0.5f);
            box.radius = d->corner_radius * s;
            ring_radius = box.radius;
            out.push_back(box);
            UiDrawCommand label = base;
            label.type = UiDrawCommand::Type::Text;
            label.rect = UiRect{r.x + 10.0f * s, r.y, r.w - 10.0f * s - r.h, r.h};
            label.font_size = d->font_size * s * gameplay::accessibility().text_scale;
            label.font = d->font;
            label.h_align = 0;
            label.text = d->value >= 0 && d->value < static_cast<int>(d->options.size())
                             ? d->options[static_cast<std::size_t>(d->value)]
                             : std::string();
            label.color = rgba(d->text_color, usable ? 1.0f : 0.5f);
            out.push_back(label);
            UiDrawCommand arrow = base;
            arrow.type = UiDrawCommand::Type::Triangle;
            const float a = r.h * 0.28f;
            arrow.rect = UiRect{r.x + r.w - r.h * 0.5f - a * 0.5f, r.y + (r.h - a * 0.6f) * 0.5f, a, a * 0.6f};
            arrow.radius = d->open ? 1.0f : 0.0f;  // 1 = hacia arriba
            arrow.color = rgba(d->text_color, 0.9f);
            out.push_back(arrow);
            if (d->open && open_dropdown_ == l.entity) {
                const int count = static_cast<int>(d->options.size());
                const int visible = std::clamp(d->max_visible, 1, std::max(count, 1));
                const UiRect first = dropdownItemRect(r, *d, 0);
                const UiRect list{r.x, first.y + d->list_scroll * r.h, r.w, r.h * static_cast<float>(visible)};
                UiDrawCommand panel;
                panel.rect = UiRect{list.x - 1.0f, list.y - 1.0f, list.w + 2.0f, list.h + 2.0f};
                panel.color = Vec4{0.0f, 0.0f, 0.0f, 0.45f};
                panel.radius = d->corner_radius * s;
                panel.entity = l.entity;
                overlay.push_back(panel);
                UiDrawCommand fill = panel;
                fill.rect = list;
                fill.color = rgba(d->background * 0.85f, 0.98f);
                overlay.push_back(fill);
                // El raton en el espacio del desplegable (girado o no).
                const Vec2 mouse = localPoint(&item, mouse_px.x, mouse_px.y);
                for (int i = 0; i < count; ++i) {
                    const UiRect ir = dropdownItemRect(r, *d, i);
                    if (ir.y + ir.h <= list.y + 0.5f || ir.y >= list.y + list.h - 0.5f) continue;
                    const bool over = ir.contains(mouse.x, mouse.y) || (nav_highlight_ && i == dropdown_nav_);
                    if (over || i == d->value) {
                        UiDrawCommand hl;
                        hl.rect = ir;
                        hl.color = rgba(d->highlight, over ? 0.9f : 0.45f);
                        hl.entity = l.entity;
                        hl.clipped = true;
                        hl.clip = list;
                        overlay.push_back(hl);
                    }
                    UiDrawCommand t;
                    t.type = UiDrawCommand::Type::Text;
                    t.rect = UiRect{ir.x + 10.0f * s, ir.y, ir.w - 20.0f * s, ir.h};
                    t.text = d->options[static_cast<std::size_t>(i)];
                    t.font_size = d->font_size * s * gameplay::accessibility().text_scale;
                    t.font = d->font;
                    t.h_align = 0;
                    t.color = rgba(d->text_color, 1.0f);
                    t.entity = l.entity;
                    t.clipped = true;
                    t.clip = list;
                    overlay.push_back(t);
                }
                // Hay mas opciones que las visibles: barra a la derecha (en el movil
                // no hay rueda y sin ella no se sabe que la lista baja).
                if (count > visible) {
                    const float frac = static_cast<float>(visible) / static_cast<float>(count);
                    const float max_scroll = static_cast<float>(count - visible);
                    const float bar_h = std::max(list.h * frac, 12.0f * s);
                    const float pos = std::clamp(d->list_scroll / std::max(max_scroll, 1e-3f), 0.0f, 1.0f);
                    UiDrawCommand bar;
                    bar.rect = UiRect{list.x + list.w - 5.0f * s, list.y + (list.h - bar_h) * pos, 3.0f * s, bar_h};
                    bar.color = rgba(d->text_color, 0.45f);
                    bar.radius = 1.5f * s;
                    bar.entity = l.entity;
                    overlay.push_back(bar);
                }
            }
        }
        if (const Button* button = e.tryGet<Button>()) {
            Vec3 color = button->normal;
            if (!button->interactable || !group_ok) {
                color = button->disabled;
            } else if (pressed_by_any(l.entity)) {
                color = button->pressed;
            } else if (hovered_by_any(l.entity) || nav_selected) {
                color = button->hover;
            }
            UiDrawCommand c = base;
            c.color = rgba(color, 1.0f);
            c.radius = button->corner_radius * s;
            ring_radius = c.radius;
            out.push_back(c);
        }
        // UIMask con "Mostrar su imagen" apagado: su UIImage solo da la forma.
        const Mask* own_mask = e.tryGet<Mask>();
        const bool hide_graphic = own_mask != nullptr && own_mask->enabled && !own_mask->show_graphic;
        if (hide_graphic && e.has<Button>() && !out.empty() && out.back().entity == l.entity &&
            out.back().type == UiDrawCommand::Type::Rect) {
            out.pop_back();
        }
        if (const Image* image = hide_graphic ? nullptr : e.tryGet<Image>()) {
            UiDrawCommand c = base;
            c.type = image->texture.empty() ? UiDrawCommand::Type::Rect : UiDrawCommand::Type::Image;
            c.texture = image->texture;
            c.color = rgba(image->color, image->alpha);
            c.radius = image->corner_radius * s;
            c.preserve_aspect = image->preserve_aspect;
            c.uv0 = image->uv_rect_pos;
            c.uv1 = Vec2{image->uv_rect_pos.x + image->uv_rect_size.x, image->uv_rect_pos.y + image->uv_rect_size.y};
            c.slice = Vec4{std::max(image->slice_left_top.x, 0.0f), std::max(image->slice_left_top.y, 0.0f),
                           std::max(image->slice_right_bottom.x, 0.0f), std::max(image->slice_right_bottom.y, 0.0f)};
            c.slice_scale = std::max(image->slice_scale, 0.0f) * s;
            c.slice_fill = image->slice_fill_center;
            c.fill_method = static_cast<int>(image->fill_method);
            c.fill_origin = image->fill_origin;
            c.fill_clockwise = image->fill_clockwise;
            c.fill_amount = std::clamp(image->fill_amount, 0.0f, 1.0f);
            if (ring_radius == 0.0f) ring_radius = c.radius;
            // Con Button, la imagen se tine con el color del estado.
            if (e.has<Button>() && !out.empty() && out.back().entity == l.entity && out.back().type == UiDrawCommand::Type::Rect) {
                c.color = Vec4{c.color.x * out.back().color.x * 1.6f, c.color.y * out.back().color.y * 1.6f,
                               c.color.z * out.back().color.z * 1.6f, c.color.w};
                out.pop_back();
            }
            out.push_back(c);
        }
        if (const Slider* slider = e.tryGet<Slider>()) {
            const float t = slider->max != slider->min ? std::clamp((slider->value - slider->min) / (slider->max - slider->min), 0.0f, 1.0f) : 0.0f;
            const float bar_h = std::max(r.h * 0.28f, 3.0f);
            UiDrawCommand track = base;
            track.rect = UiRect{r.x, r.y + (r.h - bar_h) * 0.5f, r.w, bar_h};
            track.color = rgba(slider->track, 1.0f);
            track.radius = bar_h * 0.5f;
            out.push_back(track);
            UiDrawCommand fill = track;
            fill.rect.w = r.w * t;
            fill.color = rgba(slider->fill, 1.0f);
            out.push_back(fill);
            UiDrawCommand handle = base;
            handle.type = UiDrawCommand::Type::Circle;
            const float radius = r.h * 0.42f;
            handle.rect = UiRect{r.x + r.w * t - radius, r.y + r.h * 0.5f - radius, radius * 2.0f, radius * 2.0f};
            handle.color = rgba(slider->handle, slider->interactable && group_ok ? 1.0f : 0.5f);
            out.push_back(handle);
        }
        if (InputField* field = e.tryGet<InputField>()) {
            UiDrawCommand bg = base;
            bg.color = rgba(field->background, 1.0f);
            bg.radius = 6.0f * s;
            out.push_back(bg);
            const bool focused = state.focused == l.entity;
            if (focused) {
                UiDrawCommand outline = bg;
                outline.type = UiDrawCommand::Type::Line;
                outline.color = Vec4{0.25f, 0.55f, 1.0f, 1.0f};
                out.push_back(outline);
            }
            // El texto (desplazado para que el cursor se vea y recortado al
            // campo), la seleccion y el cursor.
            const float px = field->font_size * s * gameplay::accessibility().text_scale;
            const float pad = 10.0f * s;
            const UiRect inner{r.x + pad, r.y, std::max(r.w - 2.0f * pad, 0.0f), r.h};
            const UiRect field_clip = l.clipped ? intersect(l.clip, r) : r;
            const UiRect text_clip = l.clipped ? intersect(l.clip, inner) : inner;
            const bool empty = field->text.empty();
            const bool blink = std::fmod(time, 1.0f) < 0.55f;
            float caret_x = 0.0f;
            if (empty) {
                field->scroll = 0.0f;
                if (!focused) {
                    UiDrawCommand text = base;
                    text.type = UiDrawCommand::Type::Text;
                    text.rect = inner;
                    text.font_size = px;
                    text.h_align = 0;
                    text.text = field->placeholder;
                    text.color = Vec4{0.55f, 0.55f, 0.6f, 1.0f};
                    text.clipped = true;
                    text.clip = text_clip;
                    out.push_back(text);
                }
            } else {
                const FieldGlyphs g = fieldGlyphs(*field);
                const int caret = clampCaret(field->text, field->caret);
                const int anchor = field->anchor < 0 ? caret : clampCaret(field->text, field->anchor);
                const float total = measureText(input, g.display, px);
                caret_x = caretOffset(g, input, caret, px);
                if (focused) {
                    if (caret_x - field->scroll > inner.w) field->scroll = caret_x - inner.w;
                    if (caret_x - field->scroll < 0.0f) field->scroll = caret_x;
                    field->scroll = std::clamp(field->scroll, 0.0f, std::max(total - inner.w, 0.0f) + 2.0f * s);
                } else {
                    field->scroll = 0.0f;
                }
                if (focused && anchor != caret) {
                    const float a = caretOffset(g, input, std::min(caret, anchor), px);
                    const float b = caretOffset(g, input, std::max(caret, anchor), px);
                    UiDrawCommand sel = base;
                    sel.rect = UiRect{inner.x + a - field->scroll, r.y + (r.h - px * 1.2f) * 0.5f, b - a, px * 1.2f};
                    sel.color = Vec4{0.25f, 0.5f, 1.0f, 0.45f};
                    sel.clipped = true;
                    sel.clip = text_clip;
                    out.push_back(sel);
                }
                UiDrawCommand text = base;
                text.type = UiDrawCommand::Type::Text;
                text.rect = UiRect{inner.x - field->scroll, r.y, std::max(total, inner.w) + field->scroll + px, r.h};
                text.font_size = px;
                text.h_align = 0;
                text.text = g.display;
                text.color = rgba(field->text_color, 1.0f);
                text.clipped = true;
                text.clip = text_clip;
                out.push_back(text);
            }
            if (focused && blink) {
                UiDrawCommand cursor = base;
                const float w = std::max(1.5f * s, 1.0f);
                cursor.rect = UiRect{inner.x + caret_x - field->scroll, r.y + (r.h - px * 1.1f) * 0.5f, w, px * 1.1f};
                cursor.color = rgba(field->text_color, 1.0f);
                cursor.clipped = true;
                cursor.clip = field_clip;
                out.push_back(cursor);
            }
        }
        if (const Toggle* toggle = e.tryGet<Toggle>()) {
            const float side = std::min(r.w, r.h);
            UiDrawCommand box = base;
            box.rect = UiRect{r.x, r.y + (r.h - side) * 0.5f, side, side};
            box.color = rgba(toggle->box, 1.0f);
            box.radius = side * 0.2f;
            out.push_back(box);
            if (toggle->on) {
                UiDrawCommand mark = box;
                const float inset = side * 0.22f;
                mark.rect = UiRect{box.rect.x + inset, box.rect.y + inset, side - inset * 2.0f, side - inset * 2.0f};
                mark.color = rgba(toggle->check, 1.0f);
                mark.radius = side * 0.12f;
                out.push_back(mark);
            }
        }
        if (const Text* text = e.tryGet<Text>()) {
            UiDrawCommand c = base;
            fillTextCommand(c, *text, s);
            if (text->overflow != TextOverflow::Overflow) {
                // Cortar / Elipsis: nada fuera de su rectangulo (con margen
                // para el contorno y la sombra).
                const float pad = c.outline + (c.shadow ? std::max(1.0f, std::round(c.font_size * 0.06f)) : 0.0f) + 1.0f;
                const UiRect box{r.x - pad, r.y - pad, r.w + 2.0f * pad, r.h + 2.0f * pad};
                c.clip = l.clipped ? intersect(l.clip, box) : box;
                c.clipped = true;
            }
            out.push_back(c);
        }
        // Caja de dialogo (gameplay/DialogueUi.cpp): el dialogo que corre.
        if (const gameplay::DialogueBox* box = e.tryGet<gameplay::DialogueBox>()) {
            if (gameplay::updateDialogueBox(*box, r, s, input, interactive, l.entity, out)) capturing_mouse_ = true;
        }
        // Navegacion: contorno del seleccionado (encima de su contenido).
        if (nav_selected) {
            const entt::registry& reg = world.registry();
            const Canvas* cv = l.canvas != entt::null && reg.valid(l.canvas) ? reg.try_get<Canvas>(l.canvas) : nullptr;
            if (cv != nullptr && cv->selection_width > 0.0f) {
                const float w = cv->selection_width * s;
                const float grow = w * 0.5f + s;
                UiDrawCommand ring = base;
                ring.type = UiDrawCommand::Type::Line;
                ring.rect = UiRect{r.x - grow, r.y - grow, r.w + 2.0f * grow, r.h + 2.0f * grow};
                ring.color = rgba(cv->selection_color, 1.0f);
                ring.radius = ring_radius > 0.0f ? ring_radius + grow : 0.0f;
                ring.thickness = w;
                late.push_back(ring);
            }
        }
        finish(item, out, out_begin, true);
        finish(item, late, late_begin, true);
        finish(item, overlay, overlay_begin, false);
    }
    out.insert(out.end(), late.begin(), late.end());
    out.insert(out.end(), overlay.begin(), overlay.end());
}

// -----------------------------------------------------------------------------
// Texto enriquecido
// -----------------------------------------------------------------------------

namespace {

bool parseHexColor(const std::string& v, Vec4& out) {
    std::string h = v;
    if (!h.empty() && h[0] == '#') h = h.substr(1);
    if (h.size() != 6 && h.size() != 8 && h.size() != 3) return false;
    if (h.size() == 3) h = std::string{h[0], h[0], h[1], h[1], h[2], h[2]};
    unsigned int value = 0;
    for (const char c : h) {
        value <<= 4;
        if (c >= '0' && c <= '9') value |= static_cast<unsigned>(c - '0');
        else if (c >= 'a' && c <= 'f') value |= static_cast<unsigned>(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') value |= static_cast<unsigned>(c - 'A' + 10);
        else return false;
    }
    if (h.size() == 6) {
        out = Vec4{((value >> 16) & 255u) / 255.0f, ((value >> 8) & 255u) / 255.0f, (value & 255u) / 255.0f, out.w};
    } else {
        out = Vec4{((value >> 24) & 255u) / 255.0f, ((value >> 16) & 255u) / 255.0f, ((value >> 8) & 255u) / 255.0f,
                   (value & 255u) / 255.0f};
    }
    return true;
}

bool namedColor(std::string n, Vec4& out) {
    for (char& c : n) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    struct N {
        const char* name;
        float r, g, b;
    };
    static constexpr N kNames[] = {{"red", 1.0f, 0.2f, 0.2f},    {"rojo", 1.0f, 0.2f, 0.2f},    {"green", 0.3f, 0.9f, 0.3f},
                                   {"verde", 0.3f, 0.9f, 0.3f},  {"blue", 0.3f, 0.5f, 1.0f},    {"azul", 0.3f, 0.5f, 1.0f},
                                   {"yellow", 1.0f, 0.9f, 0.2f}, {"amarillo", 1.0f, 0.9f, 0.2f}, {"orange", 1.0f, 0.6f, 0.1f},
                                   {"naranja", 1.0f, 0.6f, 0.1f}, {"white", 1.0f, 1.0f, 1.0f},  {"blanco", 1.0f, 1.0f, 1.0f},
                                   {"black", 0.0f, 0.0f, 0.0f},  {"negro", 0.0f, 0.0f, 0.0f},   {"gray", 0.55f, 0.55f, 0.55f},
                                   {"grey", 0.55f, 0.55f, 0.55f}, {"gris", 0.55f, 0.55f, 0.55f}, {"cyan", 0.2f, 0.9f, 1.0f},
                                   {"magenta", 1.0f, 0.3f, 1.0f}, {"purple", 0.65f, 0.35f, 1.0f}, {"morado", 0.65f, 0.35f, 1.0f}};
    for (const N& k : kNames) {
        if (n == k.name) {
            out = Vec4{k.r, k.g, k.b, out.w};
            return true;
        }
    }
    return false;
}

}  // namespace

std::vector<RichRun> parseRichText(const std::string& text, const Vec4& color, float size, float scale, bool bold,
                                   bool italic) {
    std::vector<RichRun> runs;
    std::vector<Vec4> colors{color};
    std::vector<float> sizes{size};
    std::vector<std::string> links;
    int b = bold ? 1 : 0, i = italic ? 1 : 0, u = 0, st = 0;
    RichRun cur;
    const auto style = [&]() {
        cur.color = colors.back();
        cur.size = sizes.back();
        cur.bold = b > 0;
        cur.italic = i > 0;
        cur.underline = u > 0;
        cur.strike = st > 0;
        cur.link = links.empty() ? std::string() : links.back();
    };
    const auto flush = [&]() {
        if (!cur.text.empty()) runs.push_back(cur);
        cur.text.clear();
        style();
    };
    style();
    std::size_t pos = 0;
    while (pos < text.size()) {
        const char c = text[pos];
        if (c == '<') {
            const std::size_t close = text.find('>', pos);
            if (close != std::string::npos && close - pos < 64) {
                std::string tag = text.substr(pos + 1, close - pos - 1);
                std::string value;
                const std::size_t eq = tag.find('=');
                if (eq != std::string::npos) {
                    value = tag.substr(eq + 1);
                    tag = tag.substr(0, eq);
                    if (value.size() >= 2 && (value.front() == '"' || value.front() == '\'')) value = value.substr(1, value.size() - 2);
                }
                for (char& ch : tag) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                bool known = true;
                if (tag == "b") { flush(); ++b; }
                else if (tag == "/b") { flush(); b = std::max(b - 1, 0); }
                else if (tag == "i") { flush(); ++i; }
                else if (tag == "/i") { flush(); i = std::max(i - 1, 0); }
                else if (tag == "u") { flush(); ++u; }
                else if (tag == "/u") { flush(); u = std::max(u - 1, 0); }
                else if (tag == "s") { flush(); ++st; }
                else if (tag == "/s") { flush(); st = std::max(st - 1, 0); }
                else if (tag == "br" || tag == "br/") { cur.text += '\n'; }
                else if (tag == "color") {
                    Vec4 col = colors.back();
                    if (parseHexColor(value, col) || namedColor(value, col)) {
                        flush();
                        colors.push_back(col);
                        style();
                    } else {
                        known = false;
                    }
                } else if (tag == "/color") {
                    flush();
                    if (colors.size() > 1) colors.pop_back();
                    style();
                } else if (tag == "size") {
                    float v = 0.0f;
                    const bool percent = !value.empty() && value.back() == '%';
                    try {
                        v = std::stof(percent ? value.substr(0, value.size() - 1) : value);
                    } catch (...) {
                        v = 0.0f;
                    }
                    if (v > 0.0f) {
                        flush();
                        sizes.push_back(percent ? sizes.back() * v / 100.0f : v * scale);
                        style();
                    } else {
                        known = false;
                    }
                } else if (tag == "/size") {
                    flush();
                    if (sizes.size() > 1) sizes.pop_back();
                    style();
                } else if ((tag == "sprite" || tag == "sprite name") && !value.empty()) {
                    // Icono en linea: un trozo sin texto.
                    flush();
                    RichRun icon = cur;
                    icon.text.clear();
                    icon.sprite = value;
                    runs.push_back(std::move(icon));
                } else if (tag == "link" && !value.empty()) {
                    flush();
                    links.push_back(value);
                    style();
                } else if (tag == "/link") {
                    flush();
                    if (!links.empty()) links.pop_back();
                    style();
                } else {
                    known = false;
                }
                if (known) {
                    pos = close + 1;
                    continue;
                }
            }
        }
        cur.text += c;
        ++pos;
    }
    flush();
    return runs;
}

std::string stripRichText(const std::string& text) {
    std::string out;
    for (const RichRun& r : parseRichText(text, Vec4{1.0f, 1.0f, 1.0f, 1.0f}, 16.0f, 1.0f, false, false)) out += r.text;
    return out;
}

void registerUiComponents() {
    ecs::ComponentRegistry& registry = ecs::ComponentRegistry::instance();
    if (registry.find("UICanvas") != nullptr) return;
    registry.registerComponent<Canvas>("UICanvas", "Canvas", "UI");
    registry.registerComponent<RectTransform>("RectTransform", "Rect Transform", "UI");
    registry.registerComponent<Image>("UIImage", "Imagen", "UI");
    registry.registerComponent<Text>("UIText", "Texto", "UI");
    registry.registerComponent<Button>("UIButton", "Boton", "UI");
    registry.registerComponent<Slider>("UISlider", "Slider", "UI");
    registry.registerComponent<InputField>("UIInputField", "Campo de texto", "UI");
    registry.registerComponent<Toggle>("UIToggle", "Casilla", "UI");
    registry.registerComponent<Dropdown>("UIDropdown", "Desplegable (Dropdown)", "UI");
    registry.registerComponent<ScrollView>("UIScrollView", "Scroll View", "UI");
    registry.registerComponent<LayoutGroup>("UILayoutGroup", "Layout Group", "UI");
    registry.registerComponent<Mask>("UIMask", "Mascara (recorte)", "UI");
    registry.registerComponent<EventTrigger>("UIEventTrigger", "Eventos del puntero", "UI");
    registry.registerComponent<CanvasGroup>("UICanvasGroup", "Grupo (Canvas Group)", "UI");
    registry.registerComponent<Navigation>("UINavigation", "Navegacion (teclado y mando)", "UI");
}

}  // namespace cramion::ui
