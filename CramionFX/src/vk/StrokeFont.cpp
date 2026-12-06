// Letra de trazos del texto de depuracion en el mundo (StrokeFont.h).

#include "CramionFX/vk/StrokeFont.h"

#include <algorithm>
#include <cstdint>
#include <utility>

namespace cramion::gfx {

namespace {

// Rejilla de 4 x 8 (x, y con y hacia arriba): cada polilinea es una lista de
// puntos "xy" seguidos; las polilineas se separan con un espacio.
struct Glyph {
    char c;
    const char* strokes;
};

constexpr Glyph kGlyphs[] = {
    {'0', "0040480800 0048"},
    {'1', "162820 1030"},
    {'2', "06182846450040"},
    {'3', "08484000 1444"},
    {'4', "30380242"},
    {'5', "480804444000"},
    {'6', "480800404404"},
    {'7', "084810"},
    {'8', "0040480800 0444"},
    {'9', "004048080444"},
    {'A', "0006284640 0444"},
    {'B', "00083847453404 3443413000"},
    {'C', "48080040"},
    {'D', "00082846422000"},
    {'E', "48080040 0434"},
    {'F', "480800 0434"},
    {'G', "480800404424"},
    {'H', "0008 4048 0444"},
    {'I', "1838 2820 1030"},
    {'J', "48400002"},
    {'K', "0008 480440"},
    {'L', "080040"},
    {'M', "0008244840"},
    {'N', "00084048"},
    {'O', "0040480800"},
    {'P', "0008484404"},
    {'Q', "0040480800 2240"},
    {'R', "0008484404 2440"},
    {'S', "480804444000"},
    {'T', "0848 2820"},
    {'U', "08004048"},
    {'V', "082048"},
    {'W', "0810243048"},
    {'X', "0048 0840"},
    {'Y', "082448 2420"},
    {'Z', "08480040"},
    {'.', "2021"},
    {',', "2110"},
    {':', "2223 2526"},
    {';', "2526 2310"},
    {'-', "0444"},
    {'+', "0444 2226"},
    {'=', "0343 0545"},
    {'_', "0040"},
    {'/', "0048"},
    {'\\', "0840"},
    {'(', "38161230"},
    {')', "18363210"},
    {'[', "38181030"},
    {']', "18383010"},
    {'{', "38161230"},
    {'}', "18363210"},
    {'<', "460442"},
    {'>', "064402"},
    {'|', "2028"},
    {'!', "2823 2021"},
    {'?', "060848452422 2021"},
    {'\'', "2826"},
    {'"', "1816 3836"},
    {'%', "0048 0807 4041"},
    {'#', "1018 3038 0343 0545"},
    {'*', "0444 2226 1335 1533"},
    {'$', "480804444000 2028"},
    {'^', "062846"},
    {'~', "05162534"},
    {'@', "4202 0008 0848 4824 2444"},
    {'&', "40081828170040"},
    {'`', "1827"},
    {'\x01', "1838372717"},  // grado (interno: el codigo de '\xB0')
};

constexpr int kAdvance = 6;      // unidades por letra (4 de letra + 2 de hueco)
constexpr int kLineHeight = 12;  // unidades por linea (8 de letra + 4 de hueco)

// La marca de una letra con tilde, enie o dieresis (se dibuja encima).
enum Mark : char { kNoMark = 0, kAcute, kTilde, kDiaeresis };

// Lee un caracter UTF-8 y devuelve el que se dibuja (ASCII: la letra base, en
// minuscula si lo era) con su marca, o '?' si no se sabe.
char nextChar(std::string_view text, std::size_t& i, Mark& mark) {
    mark = kNoMark;
    const auto b0 = static_cast<unsigned char>(text[i++]);
    if (b0 < 0x80) return static_cast<char>(b0);
    std::uint32_t cp = 0;
    int extra = 0;
    if ((b0 & 0xE0) == 0xC0) {
        cp = b0 & 0x1Fu;
        extra = 1;
    } else if ((b0 & 0xF0) == 0xE0) {
        cp = b0 & 0x0Fu;
        extra = 2;
    } else if ((b0 & 0xF8) == 0xF0) {
        cp = b0 & 0x07u;
        extra = 3;
    } else {
        return '?';
    }
    for (int k = 0; k < extra; ++k) {
        if (i >= text.size() || (static_cast<unsigned char>(text[i]) & 0xC0) != 0x80) return '?';
        cp = (cp << 6) | (static_cast<unsigned char>(text[i++]) & 0x3Fu);
    }
    // Latin-1: las vocales (con su marca), la enie y la cedilla; 0xE0.. son las minusculas.
    if ((cp >= 0xC0 && cp <= 0xDC) || (cp >= 0xE0 && cp <= 0xFC)) {
        const bool lower = cp >= 0xE0;
        const std::uint32_t up = lower ? cp - 0x20 : cp;
        char base = 0;
        switch (up) {
            case 0xC0: case 0xC1: case 0xC2: case 0xC3: case 0xC4: base = 'A'; break;
            case 0xC8: case 0xC9: case 0xCA: case 0xCB: base = 'E'; break;
            case 0xCC: case 0xCD: case 0xCE: case 0xCF: base = 'I'; break;
            case 0xD2: case 0xD3: case 0xD4: case 0xD5: case 0xD6: base = 'O'; break;
            case 0xD9: case 0xDA: case 0xDB: case 0xDC: base = 'U'; break;
            case 0xD1: base = 'N'; break;
            case 0xC7: base = 'C'; break;
            default: break;
        }
        if (base != 0) {
            switch (up) {
                case 0xC0: case 0xC1: case 0xC2: case 0xC8: case 0xC9: case 0xCA: case 0xCC: case 0xCD: case 0xCE:
                case 0xD2: case 0xD3: case 0xD4: case 0xD9: case 0xDA: case 0xDB: mark = kAcute; break;
                case 0xC3: case 0xD1: case 0xD5: mark = kTilde; break;
                case 0xC4: case 0xCB: case 0xCF: case 0xD6: case 0xDC: mark = kDiaeresis; break;
                default: break;
            }
            return lower ? static_cast<char>(base - 'A' + 'a') : base;
        }
    }
    switch (cp) {
        case 0xBF: return '?';
        case 0xA1: return '!';
        case 0xB0: return '\x01';
        default: return '?';
    }
}

// Las letras ya traducidas de `text` (con su marca) y donde empieza cada linea
// (la ultima entrada es el final): lo que miden strokeText y strokeTextSize.
void layoutText(std::string_view text, std::size_t max_chars, std::vector<char>& chars, std::vector<Mark>& marks,
                std::vector<std::size_t>& line_start) {
    chars.reserve(text.size());
    marks.reserve(text.size());
    line_start.assign(1, 0);
    std::size_t count = 0;
    for (std::size_t i = 0; i < text.size() && count < max_chars;) {
        Mark mark = kNoMark;
        const char c = nextChar(text, i, mark);
        if (c == '\r') continue;
        if (c == '\n') {
            line_start.push_back(chars.size());
            continue;
        }
        chars.push_back(c == '\t' ? ' ' : c);
        marks.push_back(mark);
        ++count;
    }
    line_start.push_back(chars.size());
}

}  // namespace

const char* strokeGlyph(char c) {
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    for (const Glyph& g : kGlyphs) {
        if (g.c == c) return g.strokes;
    }
    return nullptr;
}

std::size_t strokeText(std::string_view text, float height, std::vector<StrokeSegment>& out, std::size_t max_chars) {
    if (text.empty() || !(height > 0.0f)) return 0;
    // Las lineas (en caracteres ya traducidos) para medirlas y centrarlas.
    std::vector<char> chars;
    std::vector<Mark> marks;
    std::vector<std::size_t> line_start;
    layoutText(text, max_chars, chars, marks, line_start);
    const std::size_t line_count = line_start.size() - 1;
    const float unit = height / 8.0f;
    const float total_h = static_cast<float>(line_count * 8 + (line_count - 1) * (kLineHeight - 8));
    const std::size_t before = out.size();
    for (std::size_t l = 0; l < line_count; ++l) {
        const std::size_t first = line_start[l];
        const std::size_t last = line_start[l + 1];
        const std::size_t n = last - first;
        if (n == 0) continue;
        const float width = static_cast<float>(n * kAdvance - (kAdvance - 4));
        const float base_x = -width * 0.5f;
        const float base_y = total_h * 0.5f - 8.0f - static_cast<float>(l * kLineHeight);
        for (std::size_t k = 0; k < n; ++k) {
            const char ch = chars[first + k];
            const char* strokes = strokeGlyph(ch);
            if (ch == ' ') continue;
            if (strokes == nullptr) strokes = strokeGlyph('?');
            const float ox = base_x + static_cast<float>(k * kAdvance);
            // Las minusculas, en versalitas: la misma letra, mas baja y un poco
            // mas estrecha (se distinguen de las mayusculas).
            const bool small = ch >= 'a' && ch <= 'z';
            const float sx = small ? 0.85f : 1.0f, sy = small ? 0.7f : 1.0f, dx = small ? 0.3f : 0.0f;
            const auto at = [&](float gx, float gy) { return std::pair<float, float>{ox + dx + gx * sx, base_y + gy * sy}; };
            const auto segment = [&](float ax, float ay, float bx, float by) {
                const auto [x0, y0] = at(ax, ay);
                const auto [x1, y1] = at(bx, by);
                out.push_back(StrokeSegment{x0 * unit, y0 * unit, x1 * unit, y1 * unit});
            };
            // La marca encima (en unidades de la rejilla, sobre el alto de la letra).
            const float top = 8.0f + (small ? 1.0f : 0.6f) / sy;
            switch (marks[first + k]) {
                case kAcute: segment(1.6f, top, 2.6f, top + 1.0f / sy); break;
                case kTilde:
                    segment(0.6f, top, 1.4f, top + 0.7f / sy);
                    segment(1.4f, top + 0.7f / sy, 2.6f, top);
                    segment(2.6f, top, 3.4f, top + 0.7f / sy);
                    break;
                case kDiaeresis:
                    segment(1.2f, top, 1.2f, top + 0.6f / sy);
                    segment(2.8f, top, 2.8f, top + 0.6f / sy);
                    break;
                default: break;
            }
            // Cada polilinea: puntos de dos cifras seguidos.
            bool have_prev = false;
            float px = 0.0f, py = 0.0f;
            for (const char* s = strokes;; ++s) {
                if (*s == '\0' || *s == ' ') {
                    have_prev = false;
                    if (*s == '\0') break;
                    continue;
                }
                if (s[1] == '\0') break;  // punto a medias: mal escrito
                const auto [x, y] = at(static_cast<float>(s[0] - '0'), static_cast<float>(s[1] - '0'));
                ++s;
                if (have_prev) out.push_back(StrokeSegment{px * unit, py * unit, x * unit, y * unit});
                px = x;
                py = y;
                have_prev = true;
            }
        }
    }
    return out.size() - before;
}

StrokeSize strokeTextSize(std::string_view text, float height, std::size_t max_chars) {
    if (text.empty() || !(height > 0.0f)) return {};
    std::vector<char> chars;
    std::vector<Mark> marks;
    std::vector<std::size_t> line_start;
    layoutText(text, max_chars, chars, marks, line_start);
    const std::size_t line_count = line_start.size() - 1;
    std::size_t widest = 0;
    for (std::size_t l = 0; l < line_count; ++l) widest = std::max(widest, line_start[l + 1] - line_start[l]);
    if (widest == 0) return {};
    // Las mismas medidas que strokeText (ancho de cada linea y alto del bloque).
    const float unit = height / 8.0f;
    const float width = static_cast<float>(widest * kAdvance - (kAdvance - 4));
    const float total_h = static_cast<float>(line_count * 8 + (line_count - 1) * (kLineHeight - 8));
    return StrokeSize{width * unit, total_h * unit};
}

}  // namespace cramion::gfx
