// Pruebas de la tanda de UX del editor (ROADMAP 3.4; consola, sin GPU ni
// ventana): la matematica de la seleccion por recuadro y de los ajustes
// (SceneSelectMath), la Consola (ConsoleModel: filtro, agrupado, contadores,
// referencias), el filtro de la Jerarquia (HierarchyFilter, tambien sobre un
// ecs::World de verdad), los atajos (EditorShortcuts: leer, escribir,
// conflictos) y las preferencias y disposiciones (EditorPreferences).
// Devuelve 0 si todo va.

#include "ConsoleModel.h"
#include "EditorPreferences.h"
#include "EditorShortcuts.h"
#include "HierarchyFilter.h"
#include "SceneSelectMath.h"

#include "CramionCore/ecs/Components.h"
#include "CramionCore/ecs/Prefab.h"
#include "CramionCore/ecs/World.h"
#include "CramionCore/physics/PhysicsComponents.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <string>
#include <utility>
#include <vector>

using namespace cramion;
using core::Mat4;
using core::Vec2;
using core::Vec3;
namespace sel = editor::select;
namespace con = editor::console;
namespace hier = editor::hierarchy;
namespace sc = editor::shortcuts;
namespace prefs = editor::prefs;

namespace {

int failures = 0;
int checks = 0;

void check(bool condition, const char* what) {
    ++checks;
    std::printf("  %s %s\n", condition ? "OK   " : "FALLO", what);
    if (!condition) ++failures;
}

bool near(float a, float b, float eps = 1e-3f) {
    return std::abs(a - b) <= eps;
}

bool near(const Vec3& a, const Vec3& b, float eps = 1e-3f) {
    return near(a.x, b.x, eps) && near(a.y, b.y, eps) && near(a.z, b.z, eps);
}

// Camara en (0, 0, 10) mirando al origen, 800x600 en la pantalla desde (100, 50).
sel::Viewport testView() {
    sel::Viewport view;
    const Mat4 projection = core::perspective(core::radians(60.0f), 800.0f / 600.0f, 0.1f, 1000.0f);
    const Mat4 v = core::lookAt(Vec3{0.0f, 0.0f, 10.0f}, Vec3{0.0f, 0.0f, 0.0f}, Vec3{0.0f, 1.0f, 0.0f});
    view.view_projection = projection * v;
    view.x = 100.0f;
    view.y = 50.0f;
    view.width = 800.0f;
    view.height = 600.0f;
    return view;
}

Uuid uuidN(std::uint64_t n) {
    Uuid u;
    u.high = 0x1000 + n;
    u.low = n;
    return u;
}

// -----------------------------------------------------------------------------

void rectangles() {
    std::printf("Recuadro: rectangulos y proyeccion\n");
    const sel::Rect r = sel::rectFromCorners(50.0f, 80.0f, 10.0f, 20.0f);
    check(r.min_x == 10.0f && r.min_y == 20.0f && r.max_x == 50.0f && r.max_y == 80.0f, "esquinas en cualquier orden");
    check(sel::overlaps(r, sel::Rect{45, 75, 60, 90}), "se tocan");
    check(sel::overlaps(r, sel::Rect{50, 80, 60, 90}), "el borde cuenta");
    check(!sel::overlaps(r, sel::Rect{51, 20, 60, 30}), "separados");
    check(sel::contains(r, sel::Rect{20, 30, 40, 70}), "dentro");
    check(!sel::contains(r, sel::Rect{20, 30, 60, 70}), "se sale: no esta dentro");
    check(sel::containsPoint(r, 10.0f, 80.0f) && !sel::containsPoint(r, 9.9f, 50.0f), "punto en el recuadro");

    const sel::Viewport view = testView();
    const auto center = sel::project(view, Vec3{0.0f, 0.0f, 0.0f});
    check(center && near(center->x, 500.0f) && near(center->y, 350.0f), "el origen cae en el centro de la vista");
    const auto right = sel::project(view, Vec3{1.0f, 0.0f, 0.0f});
    const auto up = sel::project(view, Vec3{0.0f, 1.0f, 0.0f});
    check(right && right->x > 500.0f, "+X a la derecha");
    check(up && up->y < 350.0f, "+Y hacia arriba (la Y de la pantalla baja)");
    check(!sel::project(view, Vec3{0.0f, 0.0f, 20.0f}), "detras de la camara: nada");

    const auto box = sel::projectBox(view, Mat4::identity(), Vec3{-1, -1, -1}, Vec3{1, 1, 1});
    check(box && box->min_x < 500.0f && box->max_x > 500.0f && box->min_y < 350.0f && box->max_y > 350.0f,
          "caja delante: rodea su centro");
    check(box && box->width() < 800.0f, "y cabe en la vista");
    const Mat4 moved = core::translate(Vec3{3.0f, 0.0f, 0.0f});
    const auto shifted = sel::projectBox(view, moved, Vec3{-1, -1, -1}, Vec3{1, 1, 1});
    check(shifted && box && shifted->min_x > box->min_x, "la matriz del objeto mueve la caja");
    // Caja que envuelve a la camara: cortada por el plano cercano, llega a los bordes.
    const auto around = sel::projectBox(view, Mat4::identity(), Vec3{-2, -2, 5}, Vec3{2, 2, 15});
    check(around && around->min_x < 100.0f && around->max_x > 900.0f, "caja que cruza el plano cercano: hasta los bordes");
    check(around && std::isfinite(around->min_x) && std::isfinite(around->max_y), "sin infinitos");
    check(!sel::projectBox(view, Mat4::identity(), Vec3{-1, -1, 11}, Vec3{1, 1, 12}), "caja entera detras: nada");

    const sel::Rect drag{0, 0, 100, 100};
    const sel::Rect inside{10, 10, 20, 20};
    const sel::Rect crossing{90, 90, 120, 120};
    check(sel::boxHit(crossing, drag, sel::BoxMode::Touch, false), "tocar: basta con cruzar el borde");
    check(!sel::boxHit(crossing, drag, sel::BoxMode::Contain, false), "contener: cruzar no basta");
    check(sel::boxHit(inside, drag, sel::BoxMode::Contain, false), "contener: dentro vale");
    check(!sel::boxHit(crossing, drag, sel::BoxMode::ByDirection, false), "hacia la derecha: entera dentro");
    check(sel::boxHit(crossing, drag, sel::BoxMode::ByDirection, true), "hacia la izquierda: basta con tocar");
}

void combining() {
    std::printf("Recuadro: combinar con la seleccion\n");
    check(sel::combineFromModifiers(false, false) == sel::Combine::Replace, "sin teclas: sustituye");
    check(sel::combineFromModifiers(true, false) == sel::Combine::Add, "Mayus: suma");
    check(sel::combineFromModifiers(false, true) == sel::Combine::Toggle, "Ctrl: alterna");
    check(sel::combineFromModifiers(true, true) == sel::Combine::Toggle, "Ctrl+Mayus: alterna");
    const std::vector<Uuid> current = {uuidN(1), uuidN(2), uuidN(3)};
    const std::vector<Uuid> hits = {uuidN(3), uuidN(4), uuidN(4), Uuid{}};
    const std::vector<Uuid> replaced = sel::combine(current, hits, sel::Combine::Replace);
    check(replaced == std::vector<Uuid>{uuidN(3), uuidN(4)}, "sustituir: lo tocado sin repetir ni invalidos");
    const std::vector<Uuid> added = sel::combine(current, hits, sel::Combine::Add);
    check(added == std::vector<Uuid>{uuidN(1), uuidN(2), uuidN(3), uuidN(4)}, "sumar: lo de antes y despues lo nuevo");
    const std::vector<Uuid> toggled = sel::combine(current, hits, sel::Combine::Toggle);
    check(toggled == std::vector<Uuid>{uuidN(1), uuidN(2), uuidN(4)}, "alternar: sale lo que estaba, entra lo nuevo");
    check(sel::combine({}, {}, sel::Combine::Replace).empty(), "recuadro vacio sin teclas: no queda nada");
    check(sel::combine(current, {}, sel::Combine::Add) == current, "recuadro vacio con Mayus: se queda igual");
}

void snapping() {
    std::printf("Ajustes: vertice, superficie y suelo\n");
    const std::vector<Vec2> points = {{10, 10}, {50, 50}, {52, 49}, {200, 200}};
    check(sel::nearestPoint(points, 51.5f, 49.0f, 10.0f) == 2, "el punto mas cercano");
    check(sel::nearestPoint(points, 120.0f, 120.0f, 10.0f) == -1, "fuera del radio: ninguno");

    const sel::Viewport view = testView();
    // Vertices con otro dato detras (como SkinnedVertex): la vista con su paso.
    struct Vertex {
        Vec3 position;
        float extra[3];
    };
    const Vertex vertices[] = {{{-1, -1, 0}, {}}, {{1, 1, 0}, {}}, {{0, 0, 0}, {}}, {{1, -1, 0}, {}}};
    const sel::PositionView positions{reinterpret_cast<const unsigned char*>(vertices), 4, sizeof(Vertex)};
    check(near(positions.at(3), Vec3{1, -1, 0}), "posicion leida con el paso del vertice");
    const auto target = sel::project(view, Vec3{1, 1, 0});
    const sel::VertexPick pick = sel::nearestVertex(view, Mat4::identity(), positions, target->x + 3.0f, target->y, 20.0f);
    check(pick.index == 1 && near(pick.world, Vec3{1, 1, 0}) && near(pick.distance, 3.0f, 0.05f), "vertice bajo el raton");
    const sel::VertexPick moved = sel::nearestVertex(view, core::translate(Vec3{0, 0, 2}), positions, target->x, target->y, 500.0f);
    check(moved.index >= 0 && near(moved.world.z, 2.0f), "el vertice en el mundo lleva la matriz del objeto");
    const sel::VertexPick none = sel::nearestVertex(view, Mat4::identity(), positions, 0.0f, 0.0f, 5.0f);
    check(none.index == -1, "lejos de todos: ninguno");
    const sel::VertexPick sparse = sel::nearestVertex(view, Mat4::identity(), positions, target->x, target->y, 2000.0f, 2);
    check(sparse.index == 0 || sparse.index == 2, "malla enorme: uno de cada N");

    // Apoyar una caja de 2x2x2 (centro en 5,5,5) en el suelo y = 0, en una pared x = 10 y en un techo.
    const Vec3 mn{4, 4, 4};
    const Vec3 mx{6, 6, 6};
    check(near(sel::restOnSurface(mn, mx, Vec3{1, 0, 2}, Vec3{0, 1, 0}), Vec3{-4, -4, -3}), "suelo: la base toca y el centro sobre el punto");
    check(near(sel::restOnSurface(mn, mx, Vec3{10, 5, 5}, Vec3{-1, 0, 0}), Vec3{4, 0, 0}), "pared: la cara de detras la toca");
    check(near(sel::restOnSurface(mn, mx, Vec3{5, 20, 5}, Vec3{0, -2, 0}), Vec3{0, 14, 0}), "techo (normal sin normalizar)");
    check(near(sel::restOnSurface(mn, mx, Vec3{0, 0, 0}, Vec3{0, 0, 0}), Vec3{-5, -4, -5}), "normal nula: hacia arriba");

    const auto origins = sel::dropRayOrigins(Vec3{0, 1, 0}, Vec3{2, 3, 4}, false);
    check(near(origins[0], Vec3{1, origins[0].y, 2}) && origins[0].y > 3.0f, "el primer rayo en el centro, por encima");
    const auto middle = sel::dropRayOrigins(Vec3{0, 1, 0}, Vec3{2, 3, 4}, true);
    check(near(middle[0], Vec3{1, 2, 2}) && near(middle[4], Vec3{origins[4].x, 2, origins[4].z}),
          "desde la mitad: lo de encima (una taza en la mesa) no cuenta");
    bool corners_inside = true;
    for (std::size_t i = 1; i < origins.size(); ++i) {
        corners_inside = corners_inside && origins[i].x > 0.0f && origins[i].x < 2.0f && origins[i].z > 0.0f && origins[i].z < 4.0f;
    }
    check(corners_inside, "las esquinas, metidas hacia dentro");
    const std::optional<float> heights[] = {std::nullopt, 0.5f, 1.25f, std::nullopt, -3.0f};
    const auto offset = sel::dropOffset(2.0f, heights);
    check(offset && near(*offset, -0.75f), "baja hasta el suelo mas alto debajo");
    const std::optional<float> sunk[] = {3.0f};
    check(near(sel::dropOffset(2.0f, sunk).value_or(0.0f), 1.0f), "hundida: sube");
    const std::optional<float> nothing[] = {std::nullopt, std::nullopt};
    check(!sel::dropOffset(2.0f, nothing), "sin suelo: no se mueve");
    // Terrenos: caja de y = 0 a y = 4 (el rayo de la mitad sale de y = 2).
    check(near(sel::sunkTerrainSupport(3.0f, 2.0f, 4.0f).value_or(0.0f), 3.0f),
          "terreno: hundida mas de la mitad, su superficie la sostiene");
    check(near(sel::sunkTerrainSupport(4.0f, 2.0f, 4.0f).value_or(0.0f), 4.0f), "terreno: a ras de lo alto, aun cuenta");
    check(!sel::sunkTerrainSupport(1.0f, 2.0f, 4.0f), "terreno por debajo de la mitad: lo encuentra el rayo");
    check(!sel::sunkTerrainSupport(9.0f, 2.0f, 4.0f), "enterrada del todo (una cueva): el terreno no cuenta");

    // Rayos contra cajas.
    const auto down = sel::rayBox(Vec3{0, 10, 0}, Vec3{0, -1, 0}, Mat4::identity(), Vec3{-1, -1, -1}, Vec3{1, 1, 1});
    check(down && near(down->distance, 9.0f) && near(down->point, Vec3{0, 1, 0}) && near(down->normal, Vec3{0, 1, 0}),
          "desde arriba: cara de arriba con normal +Y");
    const Mat4 scaled = core::translate(Vec3{5, 0, 0}) * core::scale(Vec3{2, 1, 1});
    const auto side = sel::rayBox(Vec3{0, 0, 0}, Vec3{1, 0, 0}, scaled, Vec3{-1, -1, -1}, Vec3{1, 1, 1});
    check(side && near(side->distance, 3.0f) && near(side->normal, Vec3{-1, 0, 0}), "caja escalada y movida: entra por -X");
    const Mat4 turned = core::composeTrs(Vec3{0, 0, -5}, core::Quat{0.0f, std::sin(core::kPi / 8.0f), 0.0f, std::cos(core::kPi / 8.0f)}, Vec3{1, 1, 1});
    const auto rotated = sel::rayBox(Vec3{0, 0, 0}, Vec3{0, 0, -1}, turned, Vec3{-1, -1, -1}, Vec3{1, 1, 1});
    check(rotated && rotated->distance > 3.5f && rotated->distance < 4.0f, "caja girada 45 grados: la esquina mas cerca");
    check(!sel::rayBox(Vec3{0, 0, 0}, Vec3{0, -1, 0}, Mat4::identity(), Vec3{-1, -1, -1}, Vec3{1, 1, 1}), "desde dentro: nada");
    check(!sel::rayBox(Vec3{5, 10, 0}, Vec3{0, -1, 0}, Mat4::identity(), Vec3{-1, -1, -1}, Vec3{1, 1, 1}), "al lado: nada");
    check(!sel::rayBox(Vec3{0, -10, 0}, Vec3{0, -1, 0}, Mat4::identity(), Vec3{-1, -1, -1}, Vec3{1, 1, 1}), "la caja detras del rayo: nada");

    // Rayos contra triangulos: un cuadrado de 2x2 en y = 0 (dos triangulos).
    const Vec3 quad[] = {{-1, 0, -1}, {1, 0, -1}, {1, 0, 1}, {-1, 0, 1}};
    const std::uint32_t quad_indices[] = {0, 1, 2, 0, 2, 3, 7, 0, 1};  // el ultimo, con un indice fuera
    const sel::PositionView quad_view{reinterpret_cast<const unsigned char*>(quad), 4, sizeof(Vec3)};
    const Mat4 raised = core::translate(Vec3{0, 2, 0}) * core::scale(Vec3{3, 1, 3});
    const auto top = sel::rayTriangles(Vec3{2, 10, 2}, Vec3{0, -1, 0}, raised, quad_view, quad_indices);
    check(top && near(top->distance, 8.0f) && near(top->point, Vec3{2, 2, 2}) && near(top->normal, Vec3{0, 1, 0}),
          "triangulos: desde arriba, en la malla escalada y subida");
    const auto below = sel::rayTriangles(Vec3{0, -5, 0}, Vec3{0, 1, 0}, raised, quad_view, quad_indices);
    check(below && near(below->distance, 7.0f) && near(below->normal, Vec3{0, -1, 0}), "por debajo: la normal mira al rayo");
    check(!sel::rayTriangles(Vec3{4, 10, 0}, Vec3{0, -1, 0}, raised, quad_view, quad_indices), "fuera del cuadrado: nada");
    check(!sel::rayTriangles(Vec3{0, 10, 0}, Vec3{1, 0, 0}, raised, quad_view, quad_indices), "paralelo: nada");
    check(!sel::rayTriangles(Vec3{0, 1, 0}, Vec3{0, -1, 0}, raised, quad_view, quad_indices), "la malla detras: nada");
    const Mat4 tilted = core::composeTrs(Vec3{}, core::Quat{std::sin(core::kPi / 8.0f), 0.0f, 0.0f, std::cos(core::kPi / 8.0f)}, Vec3{1, 1, 1});
    const auto slope = sel::rayTriangles(Vec3{0, 5, 0.5f}, Vec3{0, -1, 0}, tilted, quad_view, quad_indices);
    check(slope && near(slope->normal.y, std::cos(core::kPi / 4.0f), 1e-3f) && near(std::abs(slope->normal.z), std::sin(core::kPi / 4.0f), 1e-3f),
          "rampa de 45 grados: su normal");
}

// -----------------------------------------------------------------------------

void consoleModel() {
    std::printf("Consola: filtro, agrupado y contadores\n");
    check(con::foldForSearch("Cámara ÁRBOL Ñandú Pingüino") == "camara arbol nandu pinguino", "plegar mayusculas y tildes");
    check(con::containsFolded(con::foldForSearch("Error en la Cámara"), con::foldForSearch("CAMARA")), "buscar sin mayusculas ni tildes");

    con::Model model(10, 4);
    model.append(con::Level::Info, "Hola", 1000, 0);
    model.append(con::Level::Warning, "[Vulkan] AVISO de algo", 2000, 1);
    model.append(con::Level::Error, "Error: falta Cámara", 3000, 2);
    model.append(con::Level::Info, "Hola", 4000, 3);
    model.append(con::Level::Info, "Hola", 5000, 4);
    check(model.count(con::Level::Info) == 3 && model.count(con::Level::Warning) == 1 && model.count(con::Level::Error) == 1,
          "contadores al anadir (sin recorrer)");
    check(model.rows().size() == 5 && model.nextSeq() == 5, "sin filtro: una fila por linea");

    con::Filter filter;
    filter.show[0] = false;
    model.setFilter(filter);
    check(model.rows().size() == 2, "sin info: avisos y errores");
    filter = {};
    filter.search = "camara";
    model.setFilter(filter);
    check(model.rows().size() == 1 && model.lines()[model.rows()[0].first].level == con::Level::Error, "buscar sin tilde encuentra la de tilde");
    filter = {};
    filter.collapse = true;
    model.setFilter(filter);
    check(model.rows().size() == 3, "agrupado: las tres \"Hola\" en una fila");
    const con::Row& hola = model.rows()[0];
    check(hola.count == 3 && model.lines()[hola.last].time_ms == 5000, "con su contador y la hora de la ultima");
    const std::uint64_t revision = model.revision();
    model.append(con::Level::Info, "Hola", 6000, 5);
    check(model.rows().size() == 3 && model.rows()[0].count == 4 && model.revision() != revision, "otra igual suma al grupo");
    model.append(con::Level::Warning, "Hola", 6500, 6);
    check(model.rows().size() == 4, "mismo texto con otro nivel: otra fila");
    model.setFilter(filter);  // igual: no rehace nada
    check(model.rows().size() == 4, "el mismo filtro no cambia nada");

    // Pasarse de la capacidad: se quitan las mas viejas de una vez.
    for (int i = 0; i < 5; ++i) model.append(con::Level::Error, "lote " + std::to_string(i), 7000 + i, 7 + static_cast<std::uint64_t>(i));
    check(model.lines().size() <= 10 && model.lines().front().seq > 0, "capacidad: fuera las viejas");
    std::size_t total = 0;
    for (int l = 0; l < con::kLevelCount; ++l) total += model.count(static_cast<con::Level>(l));
    check(total == model.lines().size(), "los contadores siguen a las lineas que quedan");
    model.clear();
    check(model.lines().empty() && model.rows().empty() && model.count(con::Level::Error) == 0, "limpiar");
    check(model.nextSeq() == 12, "limpiar no vuelve a pedir lo ya leido");

    // La hora (local).
    std::tm local{};
    local.tm_year = 2026 - 1900;
    local.tm_mon = 11;
    local.tm_mday = 3;
    local.tm_hour = 14;
    local.tm_min = 3;
    local.tm_sec = 27;
    local.tm_isdst = -1;
    const std::time_t when = std::mktime(&local);
    check(con::formatTime(static_cast<std::int64_t>(when) * 1000 + 250) == "14:03:27", "hora local HH:MM:SS");
    check(con::formatTime(0).empty(), "sin hora: vacio");
    check(con::nowMs() > 1700000000000LL, "ahora en ms desde 1970");
}

void consoleReferences() {
    std::printf("Consola: lo que nombra una linea (ir al objeto)\n");
    const con::References cpp = con::findReferences("[C++] Jugador (Heroe Azul) en update: Scripts/Jugador.cpp:42: division por cero");
    check(cpp.names.size() == 1 && cpp.names[0] == "Heroe Azul", "nombre entre parentesis");
    check(cpp.files.size() == 1 && cpp.files[0] == "Scripts/Jugador.cpp" && cpp.line == 42, "archivo y linea");
    const con::References quoted = con::findReferences("No se encontro 'Puerta Norte' ni \"Llave\" ni «Cofre»");
    check(quoted.names.size() == 3 && quoted.names[0] == "Puerta Norte" && quoted.names[1] == "Llave" && quoted.names[2] == "Cofre",
          "nombres entre comillas");
    const con::References graph = con::findReferences("IA/Guardia.crgraph: nodo 12 (Mover a): sin destino");
    check(graph.files.size() == 1 && graph.files[0] == "IA/Guardia.crgraph", "grafo de Visual Script");
    const con::References header = con::findReferences("ver Scripts/Arma.hpp y Scripts/Bala.h (index.html)");
    check(header.files.size() == 2 && header.files[0] == "Scripts/Arma.hpp" && header.files[1] == "Scripts/Bala.h",
          ".h y .hpp sin confundirse (y .html no es un script)");
    const con::References uuid = con::findReferences("entidad 0123abcd-0000-4000-8000-00000000beef borrada");
    check(uuid.uuids.size() == 1 && uuid.uuids[0] == "0123abcd-0000-4000-8000-00000000beef", "UUID");
    const con::References numbers = con::findReferences("frame (16.6 ms) (120)");
    check(numbers.names.empty(), "un numero entre parentesis no es un nombre");
    check(con::findReferences("nada que ver").empty(), "sin referencias");
    // Revision: la linea va con su archivo (los .cpp se miran antes que los .h).
    const con::References two = con::findReferences("Scripts/Arma.h:10: incluido desde Scripts/Jugador.cpp:20");
    check(two.line == 20 && two.line_file == "Scripts/Jugador.cpp", "la linea y el archivo de esa linea");
    const con::References again = con::findReferences("en Jugador.cpp: ver Jugador.cpp:7");
    check(again.files.size() == 1 && again.line == 7 && again.line_file == "Jugador.cpp", "la linea de la segunda mencion");
    const con::References no_line = con::findReferences("Scripts/Jugador.cpp: no compila");
    check(no_line.line == 0 && no_line.line_file.empty(), "sin \":N\": sin linea");
}

// -----------------------------------------------------------------------------

void hierarchyParse() {
    std::printf("Jerarquia: leer el filtro\n");
    const hier::Query q = hier::parse("t:Luz  l:3 -p:Casa \"Árbol grande\" roca t: -");
    check(q.terms.size() == 5, "terminos (los incompletos no cuentan)");
    check(q.terms[0].kind == hier::Term::Kind::Component && q.terms[0].value == "luz", "t: componente");
    check(q.terms[1].kind == hier::Term::Kind::Layer && q.terms[1].value == "3", "l: capa");
    check(q.terms[2].kind == hier::Term::Kind::Prefab && q.terms[2].negate && q.terms[2].value == "casa", "-p: negado");
    check(q.terms[3].kind == hier::Term::Kind::Name && q.terms[3].value == "arbol grande", "entre comillas, plegado");
    check(q.terms[4].kind == hier::Term::Kind::Name && q.terms[4].value == "roca", "nombre");
    const hier::Query any = hier::parse("p:");
    check(any.terms.size() == 1 && any.terms[0].value.empty(), "p: solo: cualquier prefab");
    check(hier::parse("t:\"Mesh Renderer\"").terms[0].value == "mesh renderer", "t: con comillas");
    check(hier::parse("   ").empty(), "vacio");

    hier::Candidate c;
    c.name = "farola de la plaza";
    c.components = {"light", "luz", "meshrenderer"};
    c.layer = 3;
    c.layer_name = "decorado";
    check(hier::matches(hier::parse("farola"), c), "nombre");
    check(hier::matches(hier::parse("t:luz farola l:3"), c), "todos los terminos (Y)");
    check(!hier::matches(hier::parse("t:luz l:4"), c), "una capa que no es");
    check(hier::matches(hier::parse("l:deco"), c), "capa por nombre");
    check(!hier::matches(hier::parse("l:99999999999999999999"), c) && hier::matches(hier::parse("l:003"), c),
          "capa por numero: uno enorme no es ninguna (sin desbordar)");
    check(!hier::matches(hier::parse("-t:luz"), c), "negado");
    check(!hier::matches(hier::parse("p:"), c), "no es un prefab");
    c.prefab_root = true;
    c.prefab_name = "farola";
    check(hier::matches(hier::parse("p:"), c) && hier::matches(hier::parse("p:far"), c) && !hier::matches(hier::parse("p:casa"), c),
          "prefab por nombre");
}

void hierarchyWorld() {
    std::printf("Jerarquia: filtro sobre un mundo y su cache\n");
    ecs::World world;
    ecs::Entity sol = world.create("Sol");
    sol.add<ecs::Light>();
    ecs::Entity grupo = world.create("Grupo");
    ecs::Entity camara = world.create("Cámara principal", grupo);
    camara.add<ecs::Camera>();
    ecs::Entity caja = world.create("Caja", grupo);
    caja.add<physics::BoxCollider>();
    caja.get<ecs::EntityInfo>().layer = 4;
    ecs::Entity casa = world.create("Casa 1");
    Uuid prefab_uuid;
    prefab_uuid.high = 77;
    prefab_uuid.low = 1;
    casa.add<ecs::PrefabInstance>().prefab.uuid = prefab_uuid;
    ecs::Entity ayudante = world.create("Ayudante del escenario");
    ayudante.add<ecs::Light>();

    hier::Filter filter;
    filter.refresh_seconds = 1000.0;  // en la prueba, solo por texto y estructura
    hier::Filter::Context context;
    context.layer_name = [](int layer) { return layer == 4 ? std::string("Física") : std::string(); };
    context.prefab_name = [&](const Uuid& u) { return u == prefab_uuid ? std::string("Casa de piedra") : std::string(); };
    context.hidden = [&](const ecs::Entity& e) { return e == ayudante; };

    const auto names = [&] {
        std::string out;
        for (const entt::entity h : filter.results()) out += (out.empty() ? "" : ",") + world.wrap(h).name();
        return out;
    };
    check(filter.update(world, "t:light", context), "la primera vez se calcula");
    check(names() == "Sol", "t:light: la luz (sin el ayudante oculto)");
    check(!filter.update(world, "t:light", context), "nada cambio: cache");
    filter.update(world, "t:luz", context);
    check(names() == "Sol", "t:luz: por la etiqueta");
    filter.update(world, "camara", context);
    check(names() == "Cámara principal", "nombre sin tilde");
    filter.update(world, "l:4", context);
    check(names() == "Caja", "l:4");
    filter.update(world, "l:fisica", context);
    check(names() == "Caja", "l: por nombre de capa");
    filter.update(world, "p:piedra", context);
    check(names() == "Casa 1", "p: por el nombre del prefab");
    filter.update(world, "-t:light -p:", context);
    check(names() == "Grupo,Cámara principal,Caja", "negados, en el orden de la Jerarquia");
    // Cambiar la estructura rehace la lista sin tocar el texto.
    ecs::Entity farol = world.create("Farol", grupo);
    farol.add<ecs::Light>();
    check(filter.update(world, "-t:light -p:", context), "la estructura cambio: se rehace");
    check(names() == "Grupo,Cámara principal,Caja", "el farol es una luz: fuera");
    filter.update(world, "t:light", context);
    check(names() == "Sol,Farol", "el farol con las luces");
    // Renombrar no cambia la estructura: hasta que se fuerce (o pase el tiempo).
    farol.setName("Antorcha");
    filter.update(world, "antorcha", context);
    check(names() == "Antorcha", "texto nuevo: se rehace");
    sol.setName("Antorcha del sol");
    check(!filter.update(world, "antorcha", context) && names() == "Antorcha", "renombrar sola no rehace");
    check(filter.update(world, "antorcha", context, true) && names() == "Antorcha del sol,Antorcha", "forzado si");
    filter.refresh_seconds = 0.0;
    filter.update(world, "", context);
    check(filter.results().empty(), "sin texto: nada (se ve el arbol)");
}

// -----------------------------------------------------------------------------

void shortcutText() {
    std::printf("Atajos: leer y escribir\n");
    const auto s = sc::parseChord("Ctrl+Mayús+S");
    check(s && s->ctrl && s->shift && !s->alt && s->key == ImGuiKey_S, "Ctrl+Mayus+S");
    check(sc::parseChord("ctrl + shift + s") == s, "en ingles, minusculas y con espacios");
    check(sc::parseChord("Mayus+Control+S") == s, "en otro orden y sin tilde");
    check(sc::formatChord(*s) == "Ctrl+Mayús+S", "se escribe en orden");
    const auto del = sc::parseChord("Supr");
    check(del && del->key == ImGuiKey_Delete && sc::parseChord("Delete") == del, "Supr / Delete");
    check(sc::parseChord("Fin")->key == ImGuiKey_End && sc::parseChord("end")->key == ImGuiKey_End, "Fin / End");
    check(sc::parseChord("F2")->key == ImGuiKey_F2 && sc::parseChord("F12")->key == ImGuiKey_F12, "F2, F12");
    check(sc::parseChord("F")->key == ImGuiKey_F, "F sola es la letra");
    check(sc::parseChord("Alt+Num+")->key == ImGuiKey_KeypadAdd && sc::parseChord("Alt+Num+")->alt, "Num+ con su signo");
    check(sc::parseChord("Num7")->key == ImGuiKey_Keypad7, "teclado numerico");
    check(sc::parseChord("Ctrl+,")->key == ImGuiKey_Comma, "simbolo");
    check(sc::parseChord("Ninguno")->empty() && sc::parseChord("")->empty(), "sin atajo");
    const auto mods = sc::parseChord("Ctrl+Mayús");
    check(mods && mods->key == 0 && mods->ctrl && mods->shift, "solo modificadores");
    check(!sc::parseChord("Ctrl+Patata"), "tecla desconocida: no se entiende");
    check(!sc::parseChord("A+B"), "dos teclas: no");
    check(!sc::parseChord("Ctrl++"), "parte vacia: no");
    for (int key = ImGuiKey_NamedKey_BEGIN; key < ImGuiKey_NamedKey_END; ++key) {
        const std::string name = sc::keyName(key);
        if (name.empty()) continue;
        if (sc::keyFromName(name) != key) {
            check(false, ("ida y vuelta del nombre de " + name).c_str());
        }
    }
    check(true, "ida y vuelta de todos los nombres de teclas");

    sc::Map map;
    check(map.chord(sc::Action::SaveScene) == *s || map.chord(sc::Action::SaveSceneAs) == *s, "las de siempre");
    check(map.isDefault(sc::Action::Undo) && map.chord(sc::Action::Undo).key == ImGuiKey_Z, "deshacer Ctrl+Z");
    check(map.conflicts().empty(), "las de siempre no chocan");
    check(sc::info(sc::Action::DropToGround).chord == std::string("Fin") && map.chord(sc::Action::DropToGround).key == ImGuiKey_End,
          "bajar al suelo: Fin");
    check(sc::info(sc::Action::VertexSnap).hold && map.chord(sc::Action::VertexSnap).key == ImGuiKey_V, "ajuste a vertice: mantener V");

    std::vector<std::string> errors;
    map.load("# mis atajos\n"
             "vista.mover = M   # mover con M\n"
             "edicion.duplicar = Ninguno\n"
             "objeto.bajar_al_suelo = Ctrl+End\n"
             "accion.que.no.existe = A\n"
             "vista.rotar = Ctrl+Patata\n"
             "vista.escalar M\n"
             "vista.gizmos = Ctrl+Mayús\n"
             "ajuste.superficie = Alt\n"
             "edicion.borrar = M\n",
             &errors);
    check(map.chord(sc::Action::ToolMove).key == ImGuiKey_M, "leida: mover con M");
    check(map.chord(sc::Action::Duplicate).empty(), "leida: duplicar sin atajo");
    check(map.chord(sc::Action::DropToGround).ctrl, "leida: Ctrl+Fin");
    check(map.chord(sc::Action::ToolRotate).key == ImGuiKey_E, "mal escrita: se queda la de siempre");
    check(map.chord(sc::Action::ToggleGizmos).key == ImGuiKey_G, "solo modificadores en una de pulsar: no");
    check(map.chord(sc::Action::SurfaceSnap).alt && map.chord(sc::Action::SurfaceSnap).key == 0, "solo modificadores en una de mantener: si");
    check(errors.size() == 4, "cuatro lineas con error");
    check(!errors.empty() && errors[0].rfind("linea 5", 0) == 0, "el error dice la linea");
    const auto conflicts = map.conflicts();
    const auto conflictIs = [](const std::pair<sc::Action, sc::Action>& c, sc::Action a, sc::Action b) {
        return (c.first == a && c.second == b) || (c.first == b && c.second == a);
    };
    check(conflicts.size() == 1 && conflictIs(conflicts[0], sc::Action::ToolMove, sc::Action::Delete),
          "mover y borrar con M: conflicto");
    check(!map.isDefault(sc::Action::ToolMove), "cambiada");

    sc::Map copy;
    copy.load(map.save());
    bool same = true;
    for (const sc::ActionInfo& a : sc::actions()) same = same && copy.chord(a.action) == map.chord(a.action);
    check(same, "escribir y volver a leer: lo mismo");
    check(map.save().find("de siempre: W") != std::string::npos, "el archivo dice la de siempre de las cambiadas");
    check(map.save().find("\n# vista.rotar = E") != std::string::npos && map.save().find("\nvista.mover = M") != std::string::npos,
          "las de siempre, comentadas; las cambiadas, no");
    map.resetAll();
    check(map.isDefault(sc::Action::ToolMove) && map.conflicts().empty(), "restablecer todas");
    check(sc::actionFromId("vista.mover") == sc::Action::ToolMove && !sc::actionFromId("nada"), "acciones por nombre");
    // La tabla en el orden de Action, cada grupo seguido (Preferencias y el
    // archivo sacan una cabecera por grupo) y ids sin repetir.
    bool in_order = sc::actions().size() == sc::kActionCount;
    bool grouped = true;
    std::vector<std::string> seen_groups;
    std::vector<std::string> ids;
    for (std::size_t i = 0; i < sc::actions().size(); ++i) {
        const sc::ActionInfo& a = sc::actions()[i];
        in_order = in_order && static_cast<std::size_t>(a.action) == i;
        if (seen_groups.empty() || seen_groups.back() != a.group) {
            grouped = grouped && std::find(seen_groups.begin(), seen_groups.end(), a.group) == seen_groups.end();
            seen_groups.push_back(a.group);
        }
        grouped = grouped && std::find(ids.begin(), ids.end(), a.id) == ids.end();
        ids.push_back(a.id);
        grouped = grouped && sc::parseChord(a.chord).has_value();
    }
    check(in_order, "la tabla de acciones en el orden de Action");
    check(grouped, "grupos seguidos, ids unicos y atajos de siempre validos");
}

// -----------------------------------------------------------------------------

void preferencesText() {
    std::printf("Preferencias y disposiciones\n");
    prefs::Preferences p;
    p.ui_scale = 1.25f;
    p.box_mode = 2;
    p.box_roots = false;
    p.vertex_snap_radius = 30.0f;
    p.console_time = false;
    p.console_warnings = false;
    p.console_collapse = true;
    p.box_select = false;
    p.ui_mode = editor::UiMode::Unity;
    check(prefs::parse(prefs::format(p)) == p, "escribir y volver a leer");
    check(prefs::parse("Recuadro=0\n").box_select == false && prefs::Preferences{}.box_select, "recuadro: se puede apagar");
    const prefs::Preferences clamped = prefs::parse("EscalaInterfaz=9\nRecuadroModo=-4\nAjusteVerticeRadio=abc\nOtra=1\nConsolaHora=quizas\n");
    check(clamped.ui_scale == 3.0f && clamped.box_mode == 0, "numeros recortados a su rango");
    check(clamped.vertex_snap_radius == 24.0f && clamped.console_time, "lo mal escrito se queda por defecto");
    check(prefs::parse("") == prefs::Preferences{}, "vacio: por defecto");

    const std::string ini =
        "[Window][Escena]\nPos=0,0\nSize=800,600\nDockId=0x00000001,0\n\n"
        "[Table][0x1234,3]\nColumn 0  Weight=1.0\n\n"
        "[Cramion][Editor]\nPlayFocusGame=1\n\n"
        "[Docking][Data]\r\nDockSpace ID=0x1 Window=0x2 Pos=0,0 Size=800,600 Split=X\r\n\n"
        "[Window][Consola]\nPos=0,600\n";
    const std::string layout = prefs::layoutSections(ini);
    check(layout.find("[Window][Escena]") != std::string::npos && layout.find("[Window][Consola]") != std::string::npos,
          "las ventanas se quedan");
    check(layout.find("DockSpace ID=0x1") != std::string::npos && layout.find('\r') == std::string::npos, "el acoplado se queda (sin \\r)");
    check(layout.find("PlayFocusGame") == std::string::npos && layout.find("[Table]") == std::string::npos,
          "las preferencias y las tablas fuera");
    check(prefs::sanitizeLayoutName("  Mi: disposición/2*  ") == "Mi disposición2", "nombre sin caracteres prohibidos");
    check(prefs::sanitizeLayoutName("...").empty() && prefs::sanitizeLayoutName("a\tb") == "ab", "sin puntos al final ni control");
    std::string long_name(70, 'a');
    long_name[63] = '\xC3';
    long_name[64] = '\xB1';  // ñ partida por el corte de 64
    const std::string cut = prefs::sanitizeLayoutName(long_name);
    check(cut.size() == 63, "nombre largo cortado sin partir una letra");
    std::string spaced(63, 'a');
    spaced += " bbbbbbb";  // el corte de 64 deja un espacio al final
    check(prefs::sanitizeLayoutName(spaced) == std::string(63, 'a'), "sin espacio al final despues del corte");
    check(prefs::sanitizeLayoutName("CON") == "CON_" && prefs::sanitizeLayoutName("nul.x") == "nul_.x" &&
              prefs::sanitizeLayoutName("Com1") == "Com1_" && prefs::sanitizeLayoutName("aux .b") == "aux_ .b",
          "nombres de dispositivo de Windows con \"_\"");
    check(prefs::sanitizeLayoutName("COM10") == "COM10" && prefs::sanitizeLayoutName("Consola") == "Consola" &&
              prefs::sanitizeLayoutName("LPT") == "LPT",
          "los parecidos se quedan como estan");

    const std::string file = prefs::layoutFile(ini, {{"Consola", true}, {"Juego", false}});
    check(file.find("[CramionLayout][Ventanas]") != std::string::npos && file.find("[Window][Escena]") != std::string::npos &&
              file.find("PlayFocusGame") == std::string::npos,
          "archivo de disposicion: ventanas abiertas y el .ini filtrado");
    const auto windows = prefs::layoutWindows(file);
    check(windows.size() == 2 && windows[0].first == "Consola" && windows[0].second && windows[1].first == "Juego" && !windows[1].second,
          "las ventanas abiertas, leidas");
    check(prefs::layoutWindows(prefs::layoutSections(ini)).empty(), "sin la seccion: ninguna");
}

// Los modos de la interfaz (UiMode.h): su nombre en los archivos y el .ini con
// el que abre cada uno.
void interfaceModes() {
    std::printf("Modos de la interfaz\n");
    using editor::UiMode;
    bool names = true;
    std::vector<std::string> files;
    for (int i = 0; i < editor::kUiModeCount; ++i) {
        const UiMode mode = static_cast<UiMode>(i);
        UiMode read = UiMode::Blender;
        names = names && editor::parseUiMode(editor::uiModeId(mode), read) && read == mode;
        const std::string file = editor::uiModeIniFile(mode);
        names = names && std::find(files.begin(), files.end(), file) == files.end();
        files.push_back(file);
    }
    check(names, "cada modo, con su nombre y su archivo de ventanas");
    UiMode kept = UiMode::Unreal;
    check(!editor::parseUiMode("godot", kept) && kept == UiMode::Unreal, "uno que no existe no cambia nada");
    check(prefs::Preferences{}.ui_mode == UiMode::Blender && prefs::parse("ModoInterfaz=raro\n").ui_mode == UiMode::Blender,
          "por defecto, y si esta mal escrito, el de Blender");
    check(prefs::parse("ModoInterfaz=unreal\r\n").ui_mode == UiMode::Unreal, "se lee de las preferencias");
    check(!editor::uiModeHasTabs(UiMode::Blender) && editor::uiModeHasTabs(UiMode::Unreal) && editor::uiModeHasTabs(UiMode::Unity),
          "Blender sin pestanas; Unreal y Unity, con ellas");

    const std::string now =
        "[Window][Escena]\nPos=0,0\n\n"
        "[Table][0x1234,3]\nColumn 0  Weight=1.0\n\n"
        "[Cramion][Editor]\nPlayFocusGame=1\n\n"
        "[Docking][Data]\nDockSpace ID=0x1\n";
    const std::string other =
        "[Window][Escena]\r\nPos=9,9\r\n\r\n"
        "[Cramion][Editor]\nPlayFocusGame=0\n\n"
        "[CramionVentanas][Editor]\nConsola=0\n\n"
        "[Docking][Data]\nDockSpace ID=0x2\n";
    const std::string merged = prefs::iniForMode(now, other);
    const auto has = [](const std::string& text, const char* what) { return text.find(what) != std::string::npos; };
    check(has(merged, "Pos=9,9") && has(merged, "ID=0x2") && has(merged, "Consola=0") && !has(merged, "Pos=0,0") && !has(merged, "ID=0x1"),
          "las ventanas y los paneles abiertos, los del otro modo");
    check(has(merged, "PlayFocusGame=1") && !has(merged, "PlayFocusGame=0") && has(merged, "[Table][0x1234,3]"),
          "los ajustes, los del modo de ahora");
    const std::string first = prefs::iniForMode(now, "");
    check(has(first, "PlayFocusGame=1") && !has(first, "[Window]") && !has(first, "[Docking]"),
          "la primera vez, sin ventanas: su disposicion de fabrica");
    check(prefs::iniForMode(prefs::iniForMode(now, other), now) == prefs::iniForMode(now, now), "ir y volver no pierde nada");
}

}  // namespace

int main() {
    physics::registerPhysicsComponents();
    ecs::registerPrefabComponents();
    rectangles();
    combining();
    snapping();
    consoleModel();
    consoleReferences();
    hierarchyParse();
    hierarchyWorld();
    shortcutText();
    preferencesText();
    interfaceModes();
    std::printf("%d comprobaciones, %d fallos\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
