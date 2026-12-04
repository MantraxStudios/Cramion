// Texto de la interfaz (UI 3.0): lineas, desbordamiento (cortar, elipsis),
// auto-size, iconos en linea y enlaces. La colocacion es la que tenia el
// render de la UI (UiRenderer.cpp, drawText): las palabras con sus espacios
// detras, la linea salta si no cabe la palabra entera, cada linea tan alta
// como su letra mas grande y alineada por separado. Asi lo de antes se ve
// igual y el nucleo (enlaces, pruebas) mide lo mismo que se pinta.

#include "CramionCore/ui/UI.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <unordered_map>

namespace cramion::ui {

using core::Vec4;

namespace {

TextMeasure& globalMeasure() {
    static TextMeasure measure;
    return measure;
}

bool continuation(char c) { return (static_cast<unsigned char>(c) & 0xC0) == 0x80; }

int charCount(const std::string& s) {
    int n = 0;
    for (const char c : s) n += continuation(c) ? 0 : 1;
    return n;
}

// Los primeros `count` caracteres (UTF-8 enteros).
std::string charPrefix(const std::string& s, int count) {
    if (count <= 0) return {};
    std::size_t i = 0;
    int n = 0;
    while (i < s.size()) {
        if (!continuation(s[i])) {
            if (n == count) break;
            ++n;
        }
        ++i;
    }
    return s.substr(0, i);
}

std::string trimRight(std::string s) {
    while (!s.empty() && s.back() == ' ') s.pop_back();
    return s;
}

float measureWith(const TextPieceMeasure& measure, const std::string& text, float size, bool bold) {
    if (text.empty()) return 0.0f;
    if (measure) return measure(text, size, bold);
    return 0.5f * size * static_cast<float>(charCount(text));
}

void addPiece(TextLayout& layout, TextPiece piece, float wrap_width) {
    // La palabra que no cabe pasa a la linea siguiente (sin partirla).
    if (wrap_width > 0.0f && !layout.lines.back().pieces.empty() &&
        layout.lines.back().width + piece.width > wrap_width + 0.5f) {
        layout.lines.emplace_back();
    }
    TextLine& line = layout.lines.back();
    piece.x = line.width;
    line.width += piece.width;
    line.height = std::max(line.height, piece.size);
    line.pieces.push_back(std::move(piece));
}

void placePieces(TextLine& line) {
    float x = 0.0f;
    for (TextPiece& p : line.pieces) {
        p.x = x;
        x += p.width;
    }
    line.width = x;
}

float totalHeight(const TextLayout& layout, float line_spacing) {
    float h = 0.0f;
    for (const TextLine& line : layout.lines) h += line.height * line_spacing;
    return h;
}

// Termina la linea en "..." sin pasar de max_width (quita lo que sobre).
void ellipsize(TextLine& line, float max_width, const TextPieceMeasure& measure) {
    // Los puntos, con el estilo del ultimo trozo de texto.
    TextPiece dots;
    for (auto it = line.pieces.rbegin(); it != line.pieces.rend(); ++it) {
        if (it->sprite.empty()) {
            dots = *it;
            break;
        }
        dots.color = it->color;
        dots.size = it->size;
    }
    dots.text = "...";
    dots.sprite.clear();
    dots.link.clear();
    dots.underline = dots.strike = false;
    dots.width = measureWith(measure, dots.text, dots.size, dots.bold);
    // Fuera los trozos que empiezan donde ya no caben los puntos.
    while (!line.pieces.empty() && line.pieces.back().x + dots.width > max_width + 0.5f) line.pieces.pop_back();
    if (!line.pieces.empty()) {
        TextPiece& p = line.pieces.back();
        const float room = max_width - p.x - dots.width;
        if (!p.sprite.empty()) {
            if (p.width > room + 0.5f) line.pieces.pop_back();
        } else {
            std::string t = trimRight(p.text);
            float w = measureWith(measure, t, p.size, p.bold);
            if (w > room + 0.5f) {
                // Los caracteres que caben (busqueda binaria: pocas medidas).
                int lo = 0;
                int hi = charCount(t);
                while (lo < hi) {
                    const int mid = (lo + hi + 1) / 2;
                    if (measureWith(measure, charPrefix(t, mid), p.size, p.bold) <= room + 0.5f) lo = mid;
                    else hi = mid - 1;
                }
                t = trimRight(charPrefix(t, lo));
                w = measureWith(measure, t, p.size, p.bold);
            }
            if (t.empty()) {
                line.pieces.pop_back();
            } else {
                p.text = std::move(t);
                p.width = w;
            }
        }
    }
    line.pieces.push_back(std::move(dots));
    placePieces(line);
}

bool fitsIn(const TextLayout& layout, float w, float h) {
    if (layout.height > h + 0.5f) return false;
    for (const TextLine& line : layout.lines) {
        if (line.width > w + 0.5f) return false;
    }
    return true;
}

}  // namespace

void setTextMeasure(TextMeasure measure) { globalMeasure() = std::move(measure); }

float measureUiText(const std::string& text, float size_px, bool bold, const std::string& font) {
    if (text.empty()) return 0.0f;
    if (const TextMeasure& m = globalMeasure()) return m(text, size_px, bold, font);
    return 0.5f * size_px * static_cast<float>(charCount(text));
}

TextLayout layoutText(const std::vector<RichRun>& runs, float base_size, float wrap_width, float line_spacing,
                      const TextPieceMeasure& measure) {
    TextLayout out;
    out.size = base_size;
    out.lines.resize(1);
    for (const RichRun& run : runs) {
        if (!run.sprite.empty()) {
            // Icono en linea: un cuadrado del tamano de la letra.
            TextPiece p;
            p.sprite = run.sprite;
            p.link = run.link;
            p.color = run.color;
            p.size = run.size;
            p.width = run.size;
            addPiece(out, std::move(p), wrap_width);
            continue;
        }
        // Trocea en palabras (con su espacio detras) y saltos de linea.
        const std::string& text = run.text;
        std::size_t i = 0;
        while (i < text.size()) {
            if (text[i] == '\n') {
                out.lines.back().height = std::max(out.lines.back().height, run.size);
                out.lines.emplace_back();
                ++i;
                continue;
            }
            std::size_t j = i;
            while (j < text.size() && text[j] != ' ' && text[j] != '\n') ++j;
            while (j < text.size() && text[j] == ' ') ++j;
            TextPiece p;
            p.text = text.substr(i, j - i);
            p.color = run.color;
            p.size = run.size;
            p.bold = run.bold;
            p.italic = run.italic;
            p.underline = run.underline;
            p.strike = run.strike;
            p.link = run.link;
            p.width = measureWith(measure, p.text, p.size, p.bold);
            addPiece(out, std::move(p), wrap_width);
            i = j;
        }
    }
    for (TextLine& line : out.lines) {
        if (line.height <= 0.0f) line.height = base_size;
        out.height += line.height * line_spacing;
    }
    return out;
}

void applyOverflow(TextLayout& layout, TextOverflow mode, float max_width, float max_height, float line_spacing,
                   const TextPieceMeasure& measure) {
    if (mode == TextOverflow::Overflow || layout.lines.empty()) return;
    // Las lineas que caben enteras (al menos una).
    std::size_t keep = 0;
    float y = 0.0f;
    for (; keep < layout.lines.size(); ++keep) {
        const TextLine& line = layout.lines[keep];
        if (keep > 0 && y + line.height > max_height + 0.5f) break;
        y += line.height * line_spacing;
    }
    const bool cut = keep < layout.lines.size();
    if (cut) {
        layout.lines.resize(keep);
        layout.truncated = true;
    }
    if (mode == TextOverflow::Ellipsis) {
        for (std::size_t i = 0; i < layout.lines.size(); ++i) {
            TextLine& line = layout.lines[i];
            const bool last = i + 1 == layout.lines.size();
            if ((last && cut) || line.width > max_width + 0.5f) {
                ellipsize(line, max_width, measure);
                layout.truncated = true;
            }
        }
    }
    layout.height = totalHeight(layout, line_spacing);
}

void placeText(TextLayout& layout, float rect_w, float rect_h, int h_align, int v_align, float line_spacing) {
    const float total = totalHeight(layout, line_spacing);
    float y = 0.0f;
    if (v_align == 1) y += (rect_h - total) * 0.5f;
    if (v_align == 2) y += rect_h - total;
    for (TextLine& line : layout.lines) {
        line.x = 0.0f;
        if (h_align == 1) line.x = (rect_w - line.width) * 0.5f;
        if (h_align == 2) line.x = rect_w - line.width;
        line.y = y;
        y += line.height * line_spacing;
    }
}

std::vector<RichRun> textRuns(const UiDrawCommand& c, float base_size) {
    if (c.rich) return parseRichText(c.text, c.color, base_size, c.scale, c.bold, c.italic);
    RichRun r;
    r.text = c.text;
    r.color = c.color;
    r.size = base_size;
    r.bold = c.bold;
    r.italic = c.italic;
    return {std::move(r)};
}

std::vector<RichRun> textRuns(const UiDrawCommand& c) { return textRuns(c, std::max(c.font_size, 1.0f)); }

float fitTextSize(const UiDrawCommand& c, float w, float h, float min_px, float max_px, const TextPieceMeasure& measure) {
    const int lo_limit = std::max(1, static_cast<int>(std::ceil(std::min(min_px, max_px))));
    const int hi_limit = std::max(lo_limit, static_cast<int>(std::floor(std::max(min_px, max_px))));
    const auto fits = [&](int size) {
        const float s = static_cast<float>(size);
        return fitsIn(layoutText(textRuns(c, s), s, c.wrap ? w : 0.0f, c.line_spacing, measure), w, h);
    };
    if (fits(hi_limit)) return static_cast<float>(hi_limit);
    if (!fits(lo_limit)) return static_cast<float>(lo_limit);
    int lo = lo_limit;  // cabe
    int hi = hi_limit;  // no cabe
    while (hi - lo > 1) {
        const int mid = (lo + hi) / 2;
        if (fits(mid)) lo = mid;
        else hi = mid;
    }
    return static_cast<float>(lo);
}

TextLayout layoutCommand(const UiDrawCommand& c, const TextPieceMeasure& measure, const TextPieceMeasure& fit_measure) {
    float size = std::max(c.font_size, 1.0f);
    if (c.auto_size && c.size_max > 0.0f) {
        // Cache del tamano: buscarlo cada frame seria medir el texto ~7 veces.
        thread_local std::unordered_map<std::string, float> cache;
        std::string key = c.text;
        key += '\x1f';
        key += c.font;
        for (const float v : {c.rect.w, c.rect.h, c.size_min, c.size_max, c.line_spacing, c.scale}) {
            key += '\x1f';
            key += std::to_string(std::lround(v * 100.0f));
        }
        key += static_cast<char>('0' + (c.wrap ? 1 : 0) + (c.rich ? 2 : 0) + (c.bold ? 4 : 0));
        const auto it = cache.find(key);
        if (it != cache.end()) {
            size = it->second;
        } else {
            size = fitTextSize(c, c.rect.w, c.rect.h, c.size_min, c.size_max, fit_measure ? fit_measure : measure);
            if (cache.size() > 2048) cache.clear();
            cache.emplace(std::move(key), size);
        }
    }
    TextLayout layout = layoutText(textRuns(c, size), size, c.wrap ? c.rect.w : 0.0f, c.line_spacing, measure);
    applyOverflow(layout, static_cast<TextOverflow>(c.overflow), c.rect.w, c.rect.h, c.line_spacing, measure);
    placeText(layout, c.rect.w, c.rect.h, c.h_align, c.v_align, c.line_spacing);
    layout.size = size;
    return layout;
}

}  // namespace cramion::ui
