#include "UiRenderer.h"
#include "Theme.h"

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace cramion::editor {

namespace {

UiRenderTextureResolver g_render_texture_resolver;

bool isRenderTexturePath(const std::string& path) {
    if (path.size() < 5) return false;
    std::string ext = path.substr(path.size() - 5);
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return ext == ".crrt";
}

ImU32 toColor(const core::Vec4& c) {
    return ImGui::ColorConvertFloat4ToU32(ImVec4(std::clamp(c.x, 0.0f, 1.0f), std::clamp(c.y, 0.0f, 1.0f),
                                                 std::clamp(c.z, 0.0f, 1.0f), std::clamp(c.w, 0.0f, 1.0f)));
}

void appendUtf8(std::string& out, unsigned int c) {
    if (c < 0x80) {
        out += static_cast<char>(c);
    } else if (c < 0x800) {
        out += static_cast<char>(0xC0 | (c >> 6));
        out += static_cast<char>(0x80 | (c & 0x3F));
    } else if (c < 0x10000) {
        out += static_cast<char>(0xE0 | (c >> 12));
        out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (c & 0x3F));
    }
}

// Un trozo de texto con estilo, ya colocado.
struct Piece {
    std::string text;
    ImFont* font = nullptr;
    float size = 16.0f;
    ImU32 color = IM_COL32_WHITE;
    bool fake_bold = false;
    bool italic = false;
    bool underline = false;
    bool strike = false;
    float x = 0.0f;  // relativo al principio de la linea
    float width = 0.0f;
};

// Inclina los vertices anadidos desde `first` (cursiva).
void shear(ImDrawList* draw, int first, float baseline, float amount) {
    for (int v = first; v < draw->VtxBuffer.Size; ++v) {
        ImDrawVert& vert = draw->VtxBuffer[v];
        vert.pos.x += (baseline - vert.pos.y) * amount;
    }
}

void drawPiece(ImDrawList* draw, const Piece& p, ImVec2 pos, float outline, ImU32 outline_color, bool shadow) {
    // Origen en pixel entero: las fuentes pixel art no se emborronan entre dos pixeles.
    pos = ImVec2(std::floor(pos.x + 0.5f), std::floor(pos.y + 0.5f));
    const char* begin = p.text.c_str();
    const char* end = begin + p.text.size();
    const float baseline = pos.y + p.size * 0.8f;
    const auto emit = [&](ImVec2 at, ImU32 col) {
        const int first = draw->VtxBuffer.Size;
        draw->AddText(p.font, p.size, at, col, begin, end);
        if (p.fake_bold) draw->AddText(p.font, p.size, ImVec2(at.x + std::max(p.size * 0.04f, 0.6f), at.y), col, begin, end);
        if (p.italic) shear(draw, first, baseline + (at.y - pos.y), 0.2f);
    };
    // La sombra se desvanece con el texto (antes quedaba opaca con alpha 0).
    const ImU32 shadow_alpha = ((p.color >> IM_COL32_A_SHIFT) & 0xFFu) * 170u / 255u;
    // Sombra y contorno finos con desplazamientos de pixel entero (un contorno de 1-2 px en circulo caia
    // en medios pixeles en las diagonales y emborronaba las fuentes pixel art).
    if (shadow) {
        const float d = std::max(1.0f, std::round(p.size * 0.06f));
        emit(ImVec2(pos.x + d, pos.y + d), IM_COL32(0, 0, 0, shadow_alpha));
    }
    if (outline > 0.0f && outline <= 2.5f) {
        const float o = std::max(1.0f, std::round(outline));
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                if (dx != 0 || dy != 0) emit(ImVec2(pos.x + dx * o, pos.y + dy * o), outline_color);
            }
        }
    } else if (outline > 0.0f) {
        const int steps = 16;
        for (int k = 0; k < steps; ++k) {
            const float a = static_cast<float>(k) / static_cast<float>(steps) * 6.2831853f;
            emit(ImVec2(pos.x + std::cos(a) * outline, pos.y + std::sin(a) * outline), outline_color);
        }
    }
    emit(pos, p.color);
    if (p.underline) {
        const float y = pos.y + p.size * 0.95f;
        draw->AddLine(ImVec2(pos.x, y), ImVec2(pos.x + p.width, y), p.color, std::max(p.size * 0.06f, 1.0f));
    }
    if (p.strike) {
        const float y = pos.y + p.size * 0.55f;
        draw->AddLine(ImVec2(pos.x, y), ImVec2(pos.x + p.width, y), p.color, std::max(p.size * 0.06f, 1.0f));
    }
}

// Un icono en linea (<sprite=nombre>): la imagen Carpeta/nombre(.png) de
// Assets en un cuadrado del tamano de la letra (sin deformarla).
void drawSprite(ImDrawList* draw, const ui::UiDrawCommand& c, const ui::TextPiece& p, ImVec2 pos, ImGuiLayer& imgui,
                const std::filesystem::path& assets_root) {
    std::string file = c.sprite_folder.empty() ? p.sprite : c.sprite_folder + "/" + p.sprite;
    if (std::filesystem::path(file).extension().empty()) file += ".png";
    ImVec2 size{};
    const ImTextureID texture = imgui.uiImage(assets_root, file, &size);
    if (texture == 0) return;
    float w = p.size;
    float h = p.size;
    if (size.x > 0.0f && size.y > 0.0f) {
        if (size.x >= size.y) h = p.size * size.y / size.x;
        else w = p.size * size.x / size.y;
    }
    const ImVec2 a(pos.x + (p.size - w) * 0.5f, pos.y + (p.size - h) * 0.5f);
    const auto alpha = static_cast<int>(std::lround(255.0f * std::clamp(p.color.w, 0.0f, 1.0f)));
    draw->AddImage(texture, a, ImVec2(a.x + w, a.y + h), ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), IM_COL32(255, 255, 255, alpha));
}

// Texto (enriquecido o no) con ajuste de lineas, alineacion, contorno,
// sombra, desbordamiento, auto-size e iconos. Las lineas las coloca el
// nucleo (ui::layoutCommand, la colocacion de siempre) con las medidas de
// estas fuentes. `regular` y `bold` son las fuentes (bold puede ser nullptr:
// se simula pintando dos veces).
void drawText(ImDrawList* draw, const ui::UiDrawCommand& c, ImVec2 min, ImFont* regular, ImFont* bold, ImGuiLayer& imgui,
              const std::filesystem::path& assets_root) {
    const auto measure = [&](const std::string& text, float size, bool b) {
        ImFont* font = b && bold != nullptr ? bold : regular;
        return font->CalcTextSizeA(size, FLT_MAX, 0.0f, text.c_str(), text.c_str() + text.size()).x;
    };
    // Auto-size: se busca midiendo a un tamano fijo y escalando (asi no se
    // crean letras de cada tamano que se prueba).
    constexpr float kReference = 32.0f;
    const auto fit_measure = [&](const std::string& text, float size, bool b) {
        return measure(text, kReference, b) * size / kReference;
    };
    const ui::TextLayout layout = ui::layoutCommand(c, measure, fit_measure);
    const ImU32 outline_color = toColor(c.outline_color);
    for (const ui::TextLine& line : layout.lines) {
        for (const ui::TextPiece& tp : line.pieces) {
            // Las letras mas pequenas de la linea se apoyan en la misma base.
            const float dy = (line.height - tp.size) * 0.8f;
            const ImVec2 pos(min.x + line.x + tp.x, min.y + line.y + dy);
            if (!tp.sprite.empty()) {
                drawSprite(draw, c, tp, pos, imgui, assets_root);
                continue;
            }
            Piece p;
            p.text = tp.text;
            p.font = tp.bold && bold != nullptr ? bold : regular;
            p.size = tp.size;
            p.color = toColor(tp.color);
            p.fake_bold = tp.bold && bold == nullptr;
            p.italic = tp.italic;
            p.underline = tp.underline;
            p.strike = tp.strike;
            p.width = tp.width;
            drawPiece(draw, p, pos, c.outline, outline_color, c.shadow);
        }
    }
}

// Medida del texto de la interfaz para el nucleo (enlaces de UIText): las
// mismas fuentes con las que se pinta.
ImGuiLayer* g_measure_imgui = nullptr;
std::filesystem::path g_measure_assets;

void registerTextMeasure(ImGuiLayer& imgui, const std::filesystem::path& assets_root) {
    static bool registered = false;
    g_measure_imgui = &imgui;
    if (g_measure_assets != assets_root) g_measure_assets = assets_root;
    if (registered) return;
    registered = true;
    ui::setTextMeasure([](const std::string& text, float size, bool b, const std::string& font_file) {
        if (text.empty() || ImGui::GetCurrentContext() == nullptr) return 0.0f;
        ImFont* regular = ImGui::GetFont();
        ImFont* bold = theme::boldFont();
        if (!font_file.empty() && g_measure_imgui != nullptr) {
            if (ImFont* custom = g_measure_imgui->uiFont(g_measure_assets, font_file)) {
                regular = custom;
                bold = nullptr;
            }
        }
        ImFont* f = b && bold != nullptr ? bold : regular;
        if (f == nullptr) return 0.5f * size * static_cast<float>(text.size());
        return f->CalcTextSizeA(std::max(size, 1.0f), FLT_MAX, 0.0f, text.c_str(), text.c_str() + text.size()).x;
    });
}

// Un comando de la lista en `draw` (sin giro: en origin + c.rect). En
// `drawn`, si no es nullptr, el rectangulo que ocupa de verdad la imagen
// (con "mantener proporcion"): ahi va su relleno.
void drawCommand(ImDrawList* draw, ImVec2 origin, const ui::UiDrawCommand& c, ImGuiLayer& imgui,
                 const std::filesystem::path& assets_root, ui::UiRect* drawn) {
    const ImVec2 min{origin.x + c.rect.x, origin.y + c.rect.y};
    const ImVec2 max{min.x + c.rect.w, min.y + c.rect.h};
    const ImU32 color = toColor(c.color);
    switch (c.type) {
        case ui::UiDrawCommand::Type::Triangle: {
            // radius 1 = hacia arriba, 0 = hacia abajo.
            if (c.radius > 0.5f) {
                draw->AddTriangleFilled(ImVec2(min.x, max.y), ImVec2(max.x, max.y), ImVec2((min.x + max.x) * 0.5f, min.y), color);
            } else {
                draw->AddTriangleFilled(ImVec2(min.x, min.y), ImVec2((min.x + max.x) * 0.5f, max.y), ImVec2(max.x, min.y), color);
            }
            break;
        }
        case ui::UiDrawCommand::Type::Rect:
            draw->AddRectFilled(min, max, color, c.radius);
            break;
        case ui::UiDrawCommand::Type::Line:
            draw->AddRect(min, max, color, c.radius, 0, c.thickness);
            break;
        case ui::UiDrawCommand::Type::Circle:
            draw->AddCircleFilled(ImVec2((min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f), c.rect.w * 0.5f, color, 32);
            break;
        case ui::UiDrawCommand::Type::Image: {
            ImVec2 image_size{};
            ImTextureID texture = 0;
            if (isRenderTexturePath(c.texture)) {
                // Render Texture (camara o video): la imagen del
                // renderizador, que cambia cada frame (no se lee de disco).
                const std::int32_t id =
                    g_render_texture_resolver ? g_render_texture_resolver(c.texture, &image_size) : -1;
                texture = id >= 0 ? imgui.renderTexture(id) : 0;
            } else {
                texture = imgui.uiImage(assets_root, c.texture, &image_size);
            }
            if (texture == 0) {
                draw->AddRectFilled(min, max, (color & 0x00FFFFFFu) | 0x40000000u, c.radius);
                break;
            }
            ImVec2 a = min;
            ImVec2 b = max;
            const ImVec2 uv0{c.uv0.x, c.uv0.y};
            const ImVec2 uv1{c.uv1.x, c.uv1.y};
            // Tamano en pixeles de la parte que se ve (atlas).
            const ImVec2 part{image_size.x * std::abs(uv1.x - uv0.x), image_size.y * std::abs(uv1.y - uv0.y)};
            const bool sliced = c.slice.x > 0.0f || c.slice.y > 0.0f || c.slice.z > 0.0f || c.slice.w > 0.0f;
            if (sliced && image_size.x > 0.0f && image_size.y > 0.0f) {
                // 9-slice: las esquinas no se estiran; los lados, en una
                // direccion; el centro, en las dos.
                float l = c.slice.x * c.slice_scale, t = c.slice.y * c.slice_scale;
                float r = c.slice.z * c.slice_scale, bt = c.slice.w * c.slice_scale;
                if (l + r > c.rect.w && l + r > 0.0f) {
                    const float k = c.rect.w / (l + r);
                    l *= k;
                    r *= k;
                }
                if (t + bt > c.rect.h && t + bt > 0.0f) {
                    const float k = c.rect.h / (t + bt);
                    t *= k;
                    bt *= k;
                }
                const float su = uv1.x >= uv0.x ? 1.0f : -1.0f;  // atlas al reves
                const float sv = uv1.y >= uv0.y ? 1.0f : -1.0f;
                const float xs[4] = {min.x, min.x + l, max.x - r, max.x};
                const float ys[4] = {min.y, min.y + t, max.y - bt, max.y};
                const float us[4] = {uv0.x, uv0.x + su * c.slice.x / image_size.x, uv1.x - su * c.slice.z / image_size.x, uv1.x};
                const float vs[4] = {uv0.y, uv0.y + sv * c.slice.y / image_size.y, uv1.y - sv * c.slice.w / image_size.y, uv1.y};
                for (int j = 0; j < 3; ++j) {
                    for (int i = 0; i < 3; ++i) {
                        if (i == 1 && j == 1 && !c.slice_fill) continue;
                        if (xs[i + 1] - xs[i] <= 0.0f || ys[j + 1] - ys[j] <= 0.0f) continue;
                        draw->AddImage(texture, ImVec2(xs[i], ys[j]), ImVec2(xs[i + 1], ys[j + 1]), ImVec2(us[i], vs[j]),
                                       ImVec2(us[i + 1], vs[j + 1]), color);
                    }
                }
                break;
            }
            if (c.preserve_aspect && part.x > 0.0f && part.y > 0.0f) {
                const float aspect = part.x / part.y;
                float w = c.rect.w;
                float h = c.rect.h;
                if (w / std::max(h, 1.0f) > aspect) w = h * aspect;
                else h = w / aspect;
                a = ImVec2(min.x + (c.rect.w - w) * 0.5f, min.y + (c.rect.h - h) * 0.5f);
                b = ImVec2(a.x + w, a.y + h);
                if (drawn != nullptr) *drawn = ui::UiRect{a.x - origin.x, a.y - origin.y, w, h};
            }
            draw->AddImageRounded(texture, a, b, uv0, uv1, color, c.radius);
            break;
        }
        case ui::UiDrawCommand::Type::Text: {
            if (c.text.empty()) break;
            ImFont* regular = ImGui::GetFont();
            ImFont* bold = theme::boldFont();
            if (!c.font.empty()) {
                if (ImFont* custom = imgui.uiFont(assets_root, c.font)) {
                    regular = custom;
                    bold = nullptr;  // con fuente propia la negrita se simula
                }
            }
            // Varias lineas (ajuste o saltos) centradas o a la derecha: cada
            // linea se alinea sola en drawText (AddText las deja todas a la
            // izquierda del bloque: un texto centrado con wrap salia torcido).
            const bool multiline = c.wrap || c.text.find('\n') != std::string::npos;
            const bool simple = !c.rich && !c.bold && !c.italic && c.outline <= 0.0f && c.line_spacing == 1.0f &&
                                (c.h_align == 0 || !multiline) && c.overflow == 0 && !c.auto_size;
            if (simple) {
                const float size = std::max(c.font_size, 1.0f);
                const float wrap = c.wrap ? c.rect.w : 0.0f;
                const ImVec2 text_size = regular->CalcTextSizeA(size, FLT_MAX, wrap, c.text.c_str());
                float x = min.x;
                float y = min.y;
                if (c.h_align == 1) x += (c.rect.w - text_size.x) * 0.5f;
                if (c.h_align == 2) x += c.rect.w - text_size.x;
                if (c.v_align == 1) y += (c.rect.h - text_size.y) * 0.5f;
                if (c.v_align == 2) y += c.rect.h - text_size.y;
                x = std::floor(x + 0.5f);
                y = std::floor(y + 0.5f);
                if (c.shadow) {
                    const float d = std::max(1.0f, std::round(size * 0.06f));
                    draw->AddText(regular, size, ImVec2(x + d, y + d), IM_COL32(0, 0, 0, static_cast<int>(170.0f * std::clamp(c.color.w, 0.0f, 1.0f))),
                                  c.text.c_str(), nullptr, wrap);
                }
                draw->AddText(regular, size, ImVec2(x, y), color, c.text.c_str(), nullptr, wrap);
            } else {
                drawText(draw, c, min, regular, bold, imgui, assets_root);
            }
            break;
        }
    }
}

// Con giro o escala (c.xform), recorte no rectangular (c.shape) o relleno:
// se pinta en una lista aparte (`scratch`) sin giro y sus triangulos se copian
// transformados y recortados (en la CPU, ver UiGeometry.h), con sus texturas.
void drawShaped(ImDrawList* draw, ImDrawList* scratch, ImVec2 origin, const ui::UiDrawCommand& c, ImGuiLayer& imgui,
                const std::filesystem::path& assets_root, bool fill) {
    scratch->_ResetForNewFrame();
    // Los bordes suavizados y las mallas grandes (VtxOffset) como en la lista de destino.
    scratch->Flags = draw->Flags;
    scratch->PushTexture(ImGui::GetIO().Fonts->TexRef);
    scratch->PushClipRect(ImVec2(-1.0e6f, -1.0e6f), ImVec2(1.0e6f, 1.0e6f));
    ui::UiRect drawn = c.rect;
    drawCommand(scratch, ImVec2(0.0f, 0.0f), c, imgui, assets_root, &drawn);
    // Relleno: piezas en pixeles del rectangulo de la imagen (sin girar).
    thread_local std::vector<ui::UiPolygon> fill_polys;
    fill_polys.clear();
    if (fill) {
        for (const ui::UiPolygon& unit :
             ui::fillPieces(static_cast<ui::FillMethod>(c.fill_method), c.fill_origin, c.fill_clockwise, c.fill_amount)) {
            ui::UiPolygon poly;
            poly.reserve(unit.size());
            for (const core::Vec2& v : unit) poly.push_back(core::Vec2{drawn.x + v.x * drawn.w, drawn.y + v.y * drawn.h});
            fill_polys.push_back(std::move(poly));
        }
        if (fill_polys.empty()) return;
    }
    const ui::UiClipShape* shape = c.shape.get();
    thread_local std::vector<ui::UiVertex> tri(3), piece, moved, clipped, tmp;
    const auto write = [&](const std::vector<ui::UiVertex>& poly) {
        const int n = static_cast<int>(poly.size());
        if (n < 3) return;
        draw->PrimReserve((n - 2) * 3, n);
        const auto first = static_cast<ImDrawIdx>(draw->_VtxCurrentIdx);
        for (const ui::UiVertex& v : poly) draw->PrimWriteVtx(ImVec2(origin.x + v.x, origin.y + v.y), ImVec2(v.u, v.v), v.color);
        for (int k = 1; k + 1 < n; ++k) {
            draw->PrimWriteIdx(first);
            draw->PrimWriteIdx(static_cast<ImDrawIdx>(first + k));
            draw->PrimWriteIdx(static_cast<ImDrawIdx>(first + k + 1));
        }
    };
    // Un trozo (pixeles sin girar): a la pantalla y recortado por la forma.
    const auto emit = [&](const std::vector<ui::UiVertex>& poly) {
        moved = poly;
        float x0 = FLT_MAX, y0 = FLT_MAX, x1 = -FLT_MAX, y1 = -FLT_MAX;
        for (ui::UiVertex& v : moved) {
            const core::Vec2 p = c.xform.apply(v.x, v.y);
            v.x = p.x;
            v.y = p.y;
            x0 = std::min(x0, p.x);
            y0 = std::min(y0, p.y);
            x1 = std::max(x1, p.x);
            y1 = std::max(y1, p.y);
        }
        if (shape == nullptr) {
            write(moved);
            return;
        }
        if (x1 < shape->box.x || y1 < shape->box.y || x0 > shape->box.x + shape->box.w || y0 > shape->box.y + shape->box.h) return;
        for (std::size_t i = 0; i < shape->pieces.size(); ++i) {
            const ui::UiRect& b = shape->bounds[i];
            if (x1 < b.x || y1 < b.y || x0 > b.x + b.w || y0 > b.y + b.h) continue;
            ui::clipVertices(moved, shape->pieces[i], clipped, tmp);
            write(clipped);
        }
    };
    for (const ImDrawCmd& cmd : scratch->CmdBuffer) {
        if (cmd.UserCallback != nullptr || cmd.ElemCount == 0) continue;
        draw->PushTexture(cmd.TexRef);
        for (unsigned int k = 0; k + 2 < cmd.ElemCount; k += 3) {
            for (unsigned int j = 0; j < 3; ++j) {
                const ImDrawVert& v = scratch->VtxBuffer[static_cast<int>(cmd.VtxOffset + scratch->IdxBuffer[static_cast<int>(cmd.IdxOffset + k + j)])];
                tri[j] = ui::UiVertex{v.pos.x, v.pos.y, v.uv.x, v.uv.y, v.col};
            }
            if (!fill) {
                emit(tri);
                continue;
            }
            for (const ui::UiPolygon& f : fill_polys) {
                ui::clipVertices(tri, f, piece, tmp);
                if (piece.size() >= 3) emit(piece);
            }
        }
        draw->PopTexture();
    }
}

}  // namespace

void setUiRenderTextureResolver(UiRenderTextureResolver resolver) { g_render_texture_resolver = std::move(resolver); }

void drawUiList(ImDrawList* draw, ImVec2 origin, const std::vector<ui::UiDrawCommand>& list, ImGuiLayer& imgui,
                const std::filesystem::path& assets_root) {
    registerTextMeasure(imgui, assets_root);
    // La lista aparte de drawShaped: solo si hay algo girado, recortado con
    // forma o rellenado, y solo mientras se pinta (como las de los Canvas del
    // mundo: una que durase mas seguiria registrada en el contexto de ImGui
    // al cerrarlo).
    std::optional<ImDrawList> scratch;
    for (const ui::UiDrawCommand& c : list) {
        // 3.0: relleno de UIImage (vacio: no se ve), forma (fuera: no se ve).
        const bool fill = c.fill_method != 0 && c.fill_amount < 1.0f;
        if (fill && !(c.fill_amount > 0.0f)) continue;
        if (c.shape != nullptr && c.shape->empty()) continue;
        if (c.clipped) {
            if (c.clip.w <= 0.0f || c.clip.h <= 0.0f) continue;
            draw->PushClipRect(ImVec2(origin.x + c.clip.x, origin.y + c.clip.y),
                               ImVec2(origin.x + c.clip.x + c.clip.w, origin.y + c.clip.y + c.clip.h), true);
        }
        if (!fill && c.shape == nullptr && c.xform.isIdentity()) {
            drawCommand(draw, origin, c, imgui, assets_root, nullptr);  // como siempre
        } else {
            if (!scratch) scratch.emplace(ImGui::GetDrawListSharedData());
            drawShaped(draw, &*scratch, origin, c, imgui, assets_root, fill);
        }
        if (c.clipped) draw->PopClipRect();
    }
}

ui::UiInput uiInputFromImGui(ImVec2 origin, ImVec2 size, bool hovered, bool typing) {
    const ImGuiIO& io = ImGui::GetIO();
    ui::UiInput input;
    if (hovered) {
        input.mouse_x = io.MousePos.x - origin.x;
        input.mouse_y = io.MousePos.y - origin.y;
        input.mouse_pressed = ImGui::IsMouseClicked(ImGuiMouseButton_Left);
        input.right_pressed = ImGui::IsMouseClicked(ImGuiMouseButton_Right);
        input.double_click = ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
        input.middle_pressed = ImGui::IsMouseClicked(ImGuiMouseButton_Middle);
    } else {
        input.mouse_x = input.mouse_y = -1.0f;
    }
    (void)size;
    input.mouse_down = ImGui::IsMouseDown(ImGuiMouseButton_Left);
    if (hovered) input.wheel = io.MouseWheel;
    input.mouse_released = ImGui::IsMouseReleased(ImGuiMouseButton_Left);
    input.right_down = ImGui::IsMouseDown(ImGuiMouseButton_Right);
    input.right_released = ImGui::IsMouseReleased(ImGuiMouseButton_Right);
    input.middle_down = ImGui::IsMouseDown(ImGuiMouseButton_Middle);
    input.middle_released = ImGui::IsMouseReleased(ImGuiMouseButton_Middle);
    input.shift = io.KeyShift;
    if (typing) {
        for (const ImWchar c : io.InputQueueCharacters) appendUtf8(input.typed, c);
        input.backspace = ImGui::IsKeyPressed(ImGuiKey_Backspace);
        input.enter = ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false);
        // Cursor, seleccion y portapapeles del campo con el foco.
        input.key_left = ImGui::IsKeyPressed(ImGuiKey_LeftArrow);
        input.key_right = ImGui::IsKeyPressed(ImGuiKey_RightArrow);
        input.key_home = ImGui::IsKeyPressed(ImGuiKey_Home);
        input.key_end = ImGui::IsKeyPressed(ImGuiKey_End);
        input.key_delete = ImGui::IsKeyPressed(ImGuiKey_Delete);
        const bool ctrl = io.KeyCtrl && !io.KeyAlt;  // AltGr = Ctrl+Alt: no es un atajo
        input.select_all = ctrl && ImGui::IsKeyPressed(ImGuiKey_A, false);
        input.copy = ctrl && (ImGui::IsKeyPressed(ImGuiKey_C, false) || ImGui::IsKeyPressed(ImGuiKey_Insert, false));
        input.cut = ctrl && ImGui::IsKeyPressed(ImGuiKey_X, false);
        input.paste = (ctrl && ImGui::IsKeyPressed(ImGuiKey_V, false)) || (io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_Insert, false));
        if (input.paste) {
            if (const char* text = ImGui::GetClipboardText(); text != nullptr) input.clipboard = text;
        }
        input.set_clipboard = [](const std::string& text) { ImGui::SetClipboardText(text.c_str()); };
    }
    // Medir con la fuente con la que drawUiList pinta el texto sin fuente propia.
    input.measure_text = [](const std::string& text, float font_px) {
        ImFont* font = ImGui::GetFont();
        if (font == nullptr || text.empty()) return 0.0f;
        return font->CalcTextSizeA(std::max(font_px, 1.0f), FLT_MAX, 0.0f, text.c_str(), text.c_str() + text.size()).x;
    };
    return input;
}

std::vector<gfx::WorldUiCanvas> buildWorldUi(const std::vector<ui::WorldCanvasDraw>& canvases, ImGuiLayer& imgui,
                                             const std::filesystem::path& assets_root) {
    std::vector<gfx::WorldUiCanvas> out;
    out.reserve(canvases.size());
    for (const ui::WorldCanvasDraw& c : canvases) {
        // Una lista de ImGui propia (como las de las ventanas): las letras del
        // atlas de fuentes y las imagenes de la UI, a pixeles del canvas.
        ImDrawList list(ImGui::GetDrawListSharedData());
        list._ResetForNewFrame();
        list.PushTexture(ImGui::GetIO().Fonts->TexRef);
        list.PushClipRect(ImVec2(0.0f, 0.0f), ImVec2(c.width, c.height));
        drawUiList(&list, ImVec2(0.0f, 0.0f), c.commands, imgui, assets_root);

        gfx::WorldUiCanvas canvas;
        canvas.id = static_cast<std::uint64_t>(entt::to_integral(c.canvas)) + 1u;
        canvas.width = static_cast<std::uint32_t>(std::lround(std::clamp(c.width, 1.0f, 4096.0f)));
        canvas.height = static_cast<std::uint32_t>(std::lround(std::clamp(c.height, 1.0f, 4096.0f)));
        canvas.transform = c.transform;
        canvas.size = c.size;
        canvas.vertices.reserve(static_cast<std::size_t>(list.VtxBuffer.Size));
        for (const ImDrawVert& v : list.VtxBuffer) {
            canvas.vertices.push_back(gfx::WorldUiVertex{v.pos.x, v.pos.y, v.uv.x, v.uv.y, v.col});
        }
        canvas.indices.reserve(static_cast<std::size_t>(list.IdxBuffer.Size));
        for (const ImDrawIdx i : list.IdxBuffer) canvas.indices.push_back(static_cast<std::uint32_t>(i));
        for (const ImDrawCmd& cmd : list.CmdBuffer) {
            if (cmd.UserCallback != nullptr || cmd.ElemCount == 0) continue;
            // La textura aun sin subir (letras nuevas: el frame siguiente).
            const ImTextureID texture = cmd.TexRef._TexData != nullptr ? cmd.TexRef._TexData->TexID : cmd.TexRef._TexID;
            if (texture == ImTextureID_Invalid) continue;
            gfx::WorldUiBatch batch;
            batch.texture = toDescriptorSet(texture);
            batch.first_index = cmd.IdxOffset;
            batch.index_count = cmd.ElemCount;
            batch.vertex_offset = cmd.VtxOffset;
            batch.clip[0] = cmd.ClipRect.x;
            batch.clip[1] = cmd.ClipRect.y;
            batch.clip[2] = cmd.ClipRect.z;
            batch.clip[3] = cmd.ClipRect.w;
            canvas.batches.push_back(batch);
        }
        out.push_back(std::move(canvas));
    }
    return out;
}

}  // namespace cramion::editor
