#ifndef CRAMION_EDITOR_CONSOLE_MODEL_H
#define CRAMION_EDITOR_CONSOLE_MODEL_H

// Lo que muestra la Consola del editor (ROADMAP 3.4), sin ImGui: las lineas
// copiadas del EditorLog, los contadores por nivel, el filtro (niveles y
// texto) y el agrupado de repetidos, y lo que nombra una linea para "ir al
// objeto". Se prueba en consola (tests/EditorUxTests.cpp).
//
// La Consola antes contaba avisos y errores recorriendo todas las entradas
// con el mutex del log cada frame, y con un filtro de texto dibujaba todas
// las coincidencias (sin clipper). Ahora el modelo copia solo lo nuevo (una
// lectura atomica por frame si no hay nada), lleva los contadores al anadir y
// las filas filtradas ya hechas: el dibujo usa el clipper sobre ellas.

#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace cramion::editor::console {

// Los niveles del EditorLog (mismo orden que EditorLog::Level).
enum class Level : std::uint8_t { Info = 0, Warning = 1, Error = 2 };
constexpr int kLevelCount = 3;

struct Line {
    Level level = Level::Info;
    std::string text;
    std::int64_t time_ms = 0;  // reloj del sistema (ms desde 1970); 0 = sin hora
    std::uint64_t seq = 0;     // numero de la linea en el EditorLog (desde que arranco)
    std::string folded;        // el texto para buscar (foldForSearch)
};

struct Filter {
    bool show[kLevelCount] = {true, true, true};  // info, avisos, errores
    std::string search;                           // sin distinguir mayusculas ni tildes
    bool collapse = false;                        // agrupar las lineas repetidas (contador)

    friend bool operator==(const Filter& a, const Filter& b) {
        return a.show[0] == b.show[0] && a.show[1] == b.show[1] && a.show[2] == b.show[2] && a.search == b.search &&
               a.collapse == b.collapse;
    }
};

// Una fila de la vista: una linea o, agrupando, todas las iguales (mismo
// nivel y texto) en la fila de la primera.
struct Row {
    std::size_t first = 0;     // indice en lines()
    std::size_t last = 0;      // la ultima del grupo (su hora es la que se ve)
    std::uint32_t count = 1;
};

class Model {
public:
    // Guarda hasta `capacity` lineas; al pasarse, quita las `prune` mas viejas
    // de una vez (y rehace las filas): no se rehace nada linea a linea.
    explicit Model(std::size_t capacity = 5000, std::size_t prune = 1000);

    void append(Level level, std::string text, std::int64_t time_ms, std::uint64_t seq);
    void clear();

    // Cambia el filtro: rehace las filas solo si cambio.
    void setFilter(const Filter& filter);
    const Filter& filter() const { return filter_; }

    const std::deque<Line>& lines() const { return lines_; }
    const std::vector<Row>& rows() const { return rows_; }
    // Todas las lineas de cada nivel (sin el filtro), para los contadores.
    std::size_t count(Level level) const { return counts_[static_cast<int>(level)]; }
    // La siguiente linea del EditorLog que falta por copiar (EditorLog::total()).
    std::uint64_t nextSeq() const { return next_seq_; }
    void setNextSeq(std::uint64_t seq) { next_seq_ = seq; }
    // Sube cada vez que cambian las filas (para autodesplazar al final).
    std::uint64_t revision() const { return revision_; }

private:
    bool matches(const Line& line) const;
    void addRow(std::size_t index);
    void rebuild();

    std::size_t capacity_;
    std::size_t prune_;
    std::deque<Line> lines_;
    std::vector<Row> rows_;
    Filter filter_;
    std::string folded_search_;
    std::size_t counts_[kLevelCount] = {0, 0, 0};
    std::uint64_t next_seq_ = 0;
    std::uint64_t revision_ = 0;
    // Agrupando: "nivel + texto" -> fila.
    std::unordered_map<std::string, std::size_t> groups_;
};

// Texto para buscar sin distinguir mayusculas ni tildes: ASCII en minusculas
// y las vocales con tilde, la dieresis y la enie (UTF-8) como su letra base.
std::string foldForSearch(std::string_view text);
// ¿`haystack` (ya plegado) contiene `needle` (ya plegado)? Vacio = si.
bool containsFolded(std::string_view haystack, std::string_view needle);

// "14:03:27" (hora local) de una hora en ms desde 1970; vacio si 0.
std::string formatTime(std::int64_t time_ms);
// Ahora, en ms desde 1970 (para EditorLog::add).
std::int64_t nowMs();

// Lo que nombra una linea, para "ir al objeto" que la genero (las lineas no
// traen la entidad: se busca por lo que dicen).
//   - UUID (8-4-4-4-12): la entidad con ese UUID.
//   - Nombres entre comillas ('Jugador', "Jugador", «Jugador») o entre
//     parentesis "(Jugador)", como "[C++] Clase (Jugador) en update: ...".
//   - Archivos de scripts y grafos (Scripts/Jugador.cpp:12, IA/Guardia.crgraph):
//     los objetos que los usan. Sin la linea (":12"), que va aparte.
struct References {
    std::vector<std::string> uuids;
    std::vector<std::string> names;
    std::vector<std::string> files;
    int line = 0;  // la linea del primer archivo con ":N" (0 = ninguna)
    std::string line_file;  // ese archivo (como en files): la linea es de el

    bool empty() const { return uuids.empty() && names.empty() && files.empty(); }
};
References findReferences(std::string_view text);

}  // namespace cramion::editor::console

#endif  // CRAMION_EDITOR_CONSOLE_MODEL_H
