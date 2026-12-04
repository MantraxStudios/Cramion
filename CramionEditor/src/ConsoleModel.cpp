// Lo que muestra la Consola del editor (ver ConsoleModel.h).

#include "ConsoleModel.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <ctime>

namespace cramion::editor::console {

// -----------------------------------------------------------------------------
// Modelo
// -----------------------------------------------------------------------------

Model::Model(std::size_t capacity, std::size_t prune)
    : capacity_(std::max<std::size_t>(capacity, 1)), prune_(std::clamp<std::size_t>(prune, 1, std::max<std::size_t>(capacity, 1))) {}

void Model::append(Level level, std::string text, std::int64_t time_ms, std::uint64_t seq) {
    Line line;
    line.level = level;
    line.folded = foldForSearch(text);
    line.text = std::move(text);
    line.time_ms = time_ms;
    line.seq = seq;
    lines_.push_back(std::move(line));
    ++counts_[static_cast<int>(level)];
    next_seq_ = std::max(next_seq_, seq + 1);
    if (lines_.size() > capacity_) {
        // Las mas viejas, de una vez (los indices de las filas cambian: se rehacen).
        const std::size_t n = std::min(prune_, lines_.size());
        for (std::size_t i = 0; i < n; ++i) --counts_[static_cast<int>(lines_[i].level)];
        lines_.erase(lines_.begin(), lines_.begin() + static_cast<std::ptrdiff_t>(n));
        rebuild();
        return;
    }
    if (matches(lines_.back())) addRow(lines_.size() - 1);
}

void Model::clear() {
    lines_.clear();
    rows_.clear();
    groups_.clear();
    for (std::size_t& c : counts_) c = 0;
    ++revision_;
}

void Model::setFilter(const Filter& filter) {
    if (filter == filter_) return;
    filter_ = filter;
    folded_search_ = foldForSearch(filter.search);
    rebuild();
}

bool Model::matches(const Line& line) const {
    return filter_.show[static_cast<int>(line.level)] && containsFolded(line.folded, folded_search_);
}

void Model::addRow(std::size_t index) {
    ++revision_;
    if (filter_.collapse) {
        const Line& line = lines_[index];
        std::string key;
        key.reserve(line.text.size() + 1);
        key.push_back(static_cast<char>('0' + static_cast<int>(line.level)));
        key += line.text;
        const auto [it, inserted] = groups_.try_emplace(std::move(key), rows_.size());
        if (!inserted) {
            Row& row = rows_[it->second];
            row.last = index;
            ++row.count;
            return;
        }
    }
    rows_.push_back(Row{index, index, 1});
}

void Model::rebuild() {
    rows_.clear();
    groups_.clear();
    for (std::size_t i = 0; i < lines_.size(); ++i) {
        if (matches(lines_[i])) addRow(i);
    }
    ++revision_;
}

// -----------------------------------------------------------------------------
// Texto
// -----------------------------------------------------------------------------

std::string foldForSearch(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        if (c < 0x80) {
            out.push_back(static_cast<char>(std::tolower(c)));
            continue;
        }
        // Latin-1 en UTF-8 (0xC3 0x80..0xBF): vocales con tilde, dieresis, enie, c cedilla.
        if (c == 0xC3 && i + 1 < text.size()) {
            const unsigned char d = static_cast<unsigned char>(text[i + 1]);
            const unsigned char low = static_cast<unsigned char>(d | 0x20);  // mayuscula (0x80..0x9F) -> minuscula (0xA0..0xBF)
            char base = 0;
            if (low >= 0xA0 && low <= 0xA5) base = 'a';
            else if (low == 0xA7) base = 'c';
            else if (low >= 0xA8 && low <= 0xAB) base = 'e';
            else if (low >= 0xAC && low <= 0xAF) base = 'i';
            else if (low == 0xB1) base = 'n';
            else if (low >= 0xB2 && low <= 0xB6) base = 'o';
            else if (low >= 0xB9 && low <= 0xBC) base = 'u';
            if (base != 0 && d >= 0x80 && d <= 0xBF) {
                out.push_back(base);
                ++i;
                continue;
            }
        }
        out.push_back(static_cast<char>(c));
    }
    return out;
}

bool containsFolded(std::string_view haystack, std::string_view needle) {
    return needle.empty() || haystack.find(needle) != std::string_view::npos;
}

std::string formatTime(std::int64_t time_ms) {
    if (time_ms <= 0) return {};
    const std::time_t t = static_cast<std::time_t>(time_ms / 1000);
    std::tm local{};
#if defined(_WIN32)
    if (localtime_s(&local, &t) != 0) return {};
#else
    if (localtime_r(&t, &local) == nullptr) return {};
#endif
    char text[16];
    std::snprintf(text, sizeof(text), "%02d:%02d:%02d", local.tm_hour, local.tm_min, local.tm_sec);
    return text;
}

std::int64_t nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
        .count();
}

// -----------------------------------------------------------------------------
// Referencias ("ir al objeto")
// -----------------------------------------------------------------------------

namespace {

bool isHex(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

// UUID de 8-4-4-4-12 cifras hexadecimales que empieza en `at`.
bool uuidAt(std::string_view text, std::size_t at) {
    static constexpr int kGroups[5] = {8, 4, 4, 4, 12};
    std::size_t i = at;
    for (int g = 0; g < 5; ++g) {
        for (int k = 0; k < kGroups[g]; ++k, ++i) {
            if (i >= text.size() || !isHex(text[i])) return false;
        }
        if (g < 4) {
            if (i >= text.size() || text[i] != '-') return false;
            ++i;
        }
    }
    // Que no siga con mas cifras (no es parte de algo mas largo).
    return i >= text.size() || !(isHex(text[i]) || text[i] == '-');
}

std::string_view trim(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    return s;
}

// Un nombre posible: corto, en una linea y que empiece por una letra (no
// "(16.6 ms)" ni "(120)").
bool plausibleName(std::string_view s) {
    if (s.empty() || s.size() > 80) return false;
    if (s.find('\n') != std::string_view::npos) return false;
    const unsigned char first = static_cast<unsigned char>(s.front());
    return std::isalpha(first) || first == '_' || first >= 0xC0;  // letra con tilde (UTF-8)
}

void addUnique(std::vector<std::string>& list, std::string_view value) {
    if (std::find(list.begin(), list.end(), value) == list.end()) list.emplace_back(value);
}

bool pathChar(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-' || c == '.' || c == '/' || c == '\\' ||
           (static_cast<unsigned char>(c) >= 0x80);  // letras con tilde (UTF-8)
}

constexpr std::string_view kScriptExtensions[] = {".cpp", ".cc", ".cxx", ".hpp", ".h", ".crgraph", ".crfsm", ".crbt", ".crui"};

}  // namespace

References findReferences(std::string_view text) {
    References refs;
    // UUIDs.
    for (std::size_t i = 0; i + 36 <= text.size(); ++i) {
        if ((i == 0 || !(isHex(text[i - 1]) || text[i - 1] == '-')) && uuidAt(text, i)) {
            addUnique(refs.uuids, text.substr(i, 36));
            i += 35;
        }
    }
    // Entre comillas o parentesis.
    const auto pair = [&](std::string_view open, std::string_view close) {
        std::size_t from = 0;
        while (true) {
            const std::size_t a = text.find(open, from);
            if (a == std::string_view::npos) break;
            const std::size_t start = a + open.size();
            const std::size_t b = text.find(close, start);
            if (b == std::string_view::npos) break;
            const std::string_view inside = trim(text.substr(start, b - start));
            if (plausibleName(inside)) addUnique(refs.names, inside);
            from = b + close.size();
        }
    };
    pair("'", "'");
    pair("\"", "\"");
    pair("\xC2\xAB", "\xC2\xBB");  // « »
    pair("(", ")");
    // Archivos de scripts y grafos.
    for (const std::string_view ext : kScriptExtensions) {
        std::size_t from = 0;
        while (true) {
            const std::size_t at = text.find(ext, from);
            if (at == std::string_view::npos) break;
            from = at + ext.size();
            const std::size_t end = at + ext.size();
            // La extension entera (".h" no vale dentro de ".hpp" ni de ".html").
            if (end < text.size() && (std::isalnum(static_cast<unsigned char>(text[end])) || text[end] == '_')) continue;
            std::size_t begin = at;
            while (begin > 0 && pathChar(text[begin - 1])) --begin;
            if (begin == at) continue;  // ".cpp" suelto
            std::string_view file = text.substr(begin, end - begin);
            while (!file.empty() && (file.front() == '.' || file.front() == '/' || file.front() == '\\')) file.remove_prefix(1);
            if (file.size() <= ext.size()) continue;
            const bool fresh = std::find(refs.files.begin(), refs.files.end(), file) == refs.files.end();
            addUnique(refs.files, file);
            // ":12" detras: la linea (la del primer archivo).
            if (fresh && refs.line == 0 && end + 1 < text.size() && text[end] == ':' &&
                std::isdigit(static_cast<unsigned char>(text[end + 1]))) {
                int line = 0;
                for (std::size_t k = end + 1; k < text.size() && std::isdigit(static_cast<unsigned char>(text[k])); ++k) {
                    line = line * 10 + (text[k] - '0');
                    if (line > 10000000) break;
                }
                refs.line = line;
            }
        }
    }
    return refs;
}

}  // namespace cramion::editor::console
