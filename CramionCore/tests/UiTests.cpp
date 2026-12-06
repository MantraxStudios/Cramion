// Pruebas de la interfaz del juego (consola): anclas, escalado, controles,
// eventos hacia los scripts (ScriptSystem::callMethod: llegan como mensajes
// a los scripts de C++ y a los Visual Scripts) y las propiedades de la
// interfaz de la API (Entity:text, value...). Devuelve 0 si todo va.
#include "CramionCore/ecs/SceneSerializer.h"
#include "CramionCore/ecs/World.h"
#include "CramionCore/scripting/NativeApi.h"
#include "CramionCore/scripting/Scripting.h"
#include "CramionCore/ui/Tween.h"
#include "CramionCore/ui/UI.h"

#include <CramionDM/Input.h>
#include <nlohmann/json.hpp>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

using namespace cramion;
using scripting::api::Value;

int failures = 0;
void check(bool ok, const char* what) {
    std::printf("  %s %s\n", ok ? "OK   " : "FALLO", what);
    if (!ok) ++failures;
}
bool near(float a, float b) { return std::abs(a - b) < 0.01f; }

// Un mensaje que llego a los scripts del objeto (setMessageListener).
struct Message {
    ecs::Entity target;
    std::string method;
    nlohmann::json arg;
};

// --- 3.0: giro y escala, navegacion, relleno, mascaras con forma, texto,
// grupos, eventos del puntero y tweens -------------------------------------

using EvList = std::vector<ui::UiEvent>;

// Un frame de la interfaz a 1920x1080 (Canvas de referencia: escala 1).
void frame30(ui::UiSystem& sys, ecs::World& w, const ui::UiInput& in, float& t, EvList* evs) {
    sys.update(w, 1920, 1080, in, true, t += 0.016f);
    for (ui::UiEvent& e : sys.takeEvents()) {
        if (evs != nullptr) evs->push_back(std::move(e));
    }
}

// Clic izquierdo (pulsar y soltar) en (x, y).
void click30(ui::UiSystem& sys, ecs::World& w, float x, float y, float& t, EvList* evs) {
    ui::UiInput in;
    in.mouse_x = x; in.mouse_y = y; in.mouse_pressed = true; in.mouse_down = true;
    frame30(sys, w, in, t, evs);
    in.mouse_pressed = false; in.mouse_down = false; in.mouse_released = true;
    frame30(sys, w, in, t, evs);
}

int countEvent(const EvList& evs, const char* method, entt::entity source = entt::null, int button = -1) {
    int n = 0;
    for (const ui::UiEvent& e : evs) {
        if (e.method != method) continue;
        if (source != entt::null && e.source.handle() != source) continue;
        if (button >= 0 && e.button != button) continue;
        ++n;
    }
    return n;
}
bool hasEvent(const EvList& evs, const char* method, entt::entity source = entt::null, int button = -1) {
    return countEvent(evs, method, source, button) > 0;
}

ecs::Entity element30(ecs::World& w, const char* name, ecs::Entity parent, core::Vec2 size, core::Vec2 position) {
    ecs::Entity e = w.create(name, parent);
    ui::RectTransform& rt = e.add<ui::RectTransform>();
    rt.size = size;
    rt.position = position;
    return e;
}

const ui::UiDrawCommand* commandOf(const ui::UiSystem& sys, entt::entity e) {
    for (const ui::UiDrawCommand& c : sys.drawList()) {
        if (c.entity == e) return &c;
    }
    return nullptr;
}

float piecesArea(const std::vector<ui::UiPolygon>& pieces) {
    float a = 0.0f;
    for (const ui::UiPolygon& p : pieces) a += std::abs(ui::polygonArea(p));
    return a;
}
bool piecesContain(const std::vector<ui::UiPolygon>& pieces, float x, float y) {
    for (const ui::UiPolygon& p : pieces) {
        if (ui::pointInConvex(p, x, y)) return true;
    }
    return false;
}

void pruebasGiroEscala() {
    std::printf("3.0: giro y escala del RectTransform (raton, hijos, dibujo, layout)\n");
    ecs::World w;
    ui::UiSystem sys;
    float t = 0.0f;
    ecs::Entity cv = w.create("Canvas");
    cv.add<ui::Canvas>();
    ecs::Entity a = element30(w, "A", cv, core::Vec2{200, 100}, core::Vec2{0, 0});  // (860, 490, 200, 100)
    a.add<ui::Image>();
    ecs::Entity child = element30(w, "Hijo", a, core::Vec2{40, 40}, core::Vec2{50, 0});
    child.add<ui::Image>();
    frame30(sys, w, ui::UiInput{}, t, nullptr);
    check(sys.pick(1050, 540) == a.handle() && sys.pick(960, 450) != a.handle(), "sin giro: como siempre");
    a.get<ui::RectTransform>().rotation = 90.0f;
    frame30(sys, w, ui::UiInput{}, t, nullptr);
    ui::UiRect plain, bounds;
    check(sys.rectOf(a.handle(), plain) && near(plain.x, 860) && near(plain.y, 490) && near(plain.w, 200) && near(plain.h, 100),
          "rectOf: el rectangulo sin girar (el layout no cambia)");
    check(sys.screenBoundsOf(a.handle(), bounds) && near(bounds.x, 910) && near(bounds.y, 440) && near(bounds.w, 100) &&
              near(bounds.h, 200),
          "screenBoundsOf: la caja del elemento girado");
    check(sys.pick(960, 450) == a.handle() && sys.pick(1050, 540) != a.handle(), "giro de 90: el raton dentro del girado y no en el de antes");
    check(sys.pick(960, 490) == child.handle() && sys.pick(1010, 540) != child.handle() && sys.screenBoundsOf(child.handle(), bounds) &&
              near(bounds.x, 940) && near(bounds.y, 470),
          "el hijo gira con el padre (alrededor del pivote del padre; positivo = antihorario)");
    const ui::UiDrawCommand* ca = commandOf(sys, a.handle());
    check(ca != nullptr && !ca->xform.isIdentity() && near(ca->rect.x, 860) && ca->xform.a == 0.0f && near(std::abs(ca->xform.b), 1.0f),
          "dibujo: el rectangulo sin girar y su transformacion (90 exactos)");
    a.get<ui::RectTransform>().rotation = 0.0f;
    a.get<ui::RectTransform>().scale = core::Vec2{2.0f, 0.5f};
    frame30(sys, w, ui::UiInput{}, t, nullptr);
    check(sys.screenBoundsOf(a.handle(), bounds) && near(bounds.x, 760) && near(bounds.w, 400) && near(bounds.y, 515) && near(bounds.h, 50),
          "escala (2, 0,5) alrededor del pivote");
    check(sys.pick(780, 540) == a.handle() && sys.pick(960, 500) != a.handle(), "el raton con escala");
    a.get<ui::RectTransform>().pivot = core::Vec2{0.0f, 0.0f};
    frame30(sys, w, ui::UiInput{}, t, nullptr);
    check(sys.screenBoundsOf(a.handle(), bounds) && near(bounds.x, 960) && near(bounds.y, 540) && near(bounds.w, 400) && near(bounds.h, 50),
          "con pivote (0, 0) escala desde esa esquina");
    a.get<ui::RectTransform>().pivot = core::Vec2{0.5f, 0.5f};
    a.get<ui::RectTransform>().scale = core::Vec2{1.0f, 1.0f};

    // Un boton girado 45 grados: el clic en su punta llega; en la esquina del
    // rectangulo sin girar, no.
    ecs::Entity bt = element30(w, "Boton", cv, core::Vec2{100, 100}, core::Vec2{-600, 0});  // centro (360, 540)
    bt.get<ui::RectTransform>().rotation = 45.0f;
    bt.add<ui::Button>().on_click = "OnGirado";
    EvList evs;
    frame30(sys, w, ui::UiInput{}, t, nullptr);
    click30(sys, w, 360, 475, t, &evs);
    check(hasEvent(evs, "OnGirado", bt.handle()), "boton girado 45: el clic en su punta llega");
    evs.clear();
    click30(sys, w, 405, 495, t, &evs);
    check(!hasEvent(evs, "OnGirado"), "boton girado: en la esquina del rectangulo sin girar no hay clic");

    // Layout Group: el giro y la escala de un hijo no mueven a los demas.
    ecs::Entity col = element30(w, "Columna", cv, core::Vec2{300, 500}, core::Vec2{600, 0});
    col.add<ui::LayoutGroup>();
    ecs::Entity i1 = element30(w, "1", col, core::Vec2{100, 80}, core::Vec2{0, 0});
    ecs::Entity i2 = element30(w, "2", col, core::Vec2{100, 80}, core::Vec2{0, 0});
    i1.add<ui::Image>();
    i2.add<ui::Image>();
    frame30(sys, w, ui::UiInput{}, t, nullptr);
    ui::UiRect before2, after2, after1;
    sys.rectOf(i2.handle(), before2);
    i1.get<ui::RectTransform>().rotation = 30.0f;
    i1.get<ui::RectTransform>().scale = core::Vec2{2.0f, 2.0f};
    frame30(sys, w, ui::UiInput{}, t, nullptr);
    check(sys.rectOf(i2.handle(), after2) && sys.rectOf(i1.handle(), after1) && near(before2.x, after2.x) && near(before2.y, after2.y) &&
              near(after1.h, 80.0f),
          "Layout Group: el giro y la escala de un hijo no cambian el reparto (como Unity)");

    // Se guardan y se leen; un RectTransform viejo: sin giro y escala 1.
    a.get<ui::RectTransform>().rotation = 33.0f;
    a.get<ui::RectTransform>().scale = core::Vec2{1.5f, 0.75f};
    const std::string saved = ecs::serializeWorld(w);
    ecs::World copy;
    const ecs::Entity ac = ecs::deserializeWorld(copy, saved) ? copy.find(a.uuid()) : ecs::Entity{};
    const ui::RectTransform* rc = ac.valid() ? ac.tryGet<ui::RectTransform>() : nullptr;
    check(rc != nullptr && near(rc->rotation, 33.0f) && near(rc->scale.x, 1.5f) && near(rc->scale.y, 0.75f), "giro y escala se guardan y se leen");
    ecs::Entity old = w.create("Viejo", cv);
    check(ecs::componentFromJson(w, old, "RectTransform", "{}") && old.get<ui::RectTransform>().rotation == 0.0f &&
              old.get<ui::RectTransform>().scale.x == 1.0f && old.get<ui::RectTransform>().scale.y == 1.0f,
          "RectTransform de una escena vieja: sin giro y escala 1");
}

void pruebasNavegacion() {
    std::printf("3.0: navegacion con teclado y mando\n");
    ecs::World w;
    ui::UiSystem sys;
    float t = 0.0f;
    ecs::Entity cv = w.create("Menu");
    cv.add<ui::Canvas>().navigation = true;
    // Rejilla de 3x2 botones de 200x80 (columnas en x -300, 0, 300; filas en y -100, 100).
    ecs::Entity grid[2][3];
    for (int r = 0; r < 2; ++r) {
        for (int c = 0; c < 3; ++c) {
            grid[r][c] = element30(w, "B", cv, core::Vec2{200, 80},
                                   core::Vec2{-300.0f + 300.0f * static_cast<float>(c), -100.0f + 200.0f * static_cast<float>(r)});
            grid[r][c].add<ui::Button>().on_click = "OnPulsar";
        }
    }
    cv.get<ui::Canvas>().first_selected = grid[0][1].uuid();
    EvList evs;
    const auto nav = [&](bool up, bool down, bool left, bool right, bool submit = false, bool cancel = false) {
        ui::UiNavInput n;
        n.up = up; n.down = down; n.left = left; n.right = right; n.submit = submit; n.cancel = cancel;
        sys.setNavigationInput(n);
        frame30(sys, w, ui::UiInput{}, t, &evs);
    };
    frame30(sys, w, ui::UiInput{}, t, &evs);
    check(sys.selected() == grid[0][1].handle() && sys.navigationHighlight(), "first_selected: elegido al aparecer el Canvas (con contorno)");
    bool ring = false;
    for (const ui::UiDrawCommand& c : sys.drawList()) {
        ring = ring || (c.type == ui::UiDrawCommand::Type::Line && c.entity == grid[0][1].handle() && near(c.thickness, 3.0f));
    }
    check(ring, "contorno del seleccionado (selection_width = 3)");
    std::vector<entt::entity> path;
    nav(false, false, false, true); path.push_back(sys.selected());  // derecha
    nav(false, true, false, false); path.push_back(sys.selected());  // abajo
    nav(false, false, true, false); path.push_back(sys.selected());  // izquierda
    nav(false, false, true, false); path.push_back(sys.selected());  // izquierda
    nav(true, false, false, false); path.push_back(sys.selected());  // arriba
    nav(false, false, true, false); path.push_back(sys.selected());  // izquierda en el borde
    const std::vector<entt::entity> expected{grid[0][2].handle(), grid[1][2].handle(), grid[1][1].handle(),
                                             grid[1][0].handle(), grid[0][0].handle(), grid[0][0].handle()};
    check(path == expected, "automatica: el vecino mas cercano en cada direccion (en el borde no se mueve)");
    grid[0][0].add<ui::Navigation>().wrap = true;
    nav(false, false, true, false);
    check(sys.selected() == grid[0][2].handle(), "wrap: en el borde da la vuelta (al otro extremo de la fila)");
    {
        ui::Navigation& ex = grid[0][2].add<ui::Navigation>();
        ex.mode = ui::NavigationMode::Explicit;
        ex.down = grid[1][0].uuid();
    }
    nav(false, false, false, true);
    check(sys.selected() == grid[0][2].handle(), "explicita: una direccion sin destino no se mueve");
    nav(false, true, false, false);
    check(sys.selected() == grid[1][0].handle(), "explicita: abajo va al que se eligio");
    cv.add<ui::EventTrigger>().on_cancel = "OnAtras";
    evs.clear();
    nav(false, false, false, false, true);
    check(hasEvent(evs, "OnPulsar", grid[1][0].handle()), "enviar (Enter / A): el clic del boton seleccionado");
    evs.clear();
    nav(false, false, false, false, false, true);
    check(hasEvent(evs, "OnAtras", cv.handle()), "cancelar (Escape / B): sube al Canvas que tiene on_cancel");
    {
        ui::EventTrigger& st = grid[1][1].add<ui::EventTrigger>();
        st.on_select = "OnElegido";
        st.on_deselect = "OnDejado";
    }
    evs.clear();
    nav(false, false, false, true);
    check(sys.selected() == grid[1][1].handle() && hasEvent(evs, "OnElegido", grid[1][1].handle()), "on_select al llegar");
    evs.clear();
    nav(false, false, false, true);
    check(hasEvent(evs, "OnDejado", grid[1][1].handle()), "on_deselect al irse");
    grid[0][1].get<ui::Button>().interactable = false;
    frame30(sys, w, ui::UiInput{}, t, nullptr);
    check(!sys.select(w, grid[0][1].handle()), "un boton que no responde no se puede seleccionar");
    // El raton selecciona sin contorno; el teclado sigue desde ahi.
    ui::UiRect r10;
    sys.rectOf(grid[1][0].handle(), r10);
    evs.clear();
    click30(sys, w, r10.x + 10.0f, r10.y + 10.0f, t, &evs);
    check(sys.selected() == grid[1][0].handle() && !sys.navigationHighlight() && hasEvent(evs, "OnPulsar", grid[1][0].handle()),
          "el raton selecciona sin contorno (y el clic va)");
    nav(false, false, false, true);
    check(sys.selected() == grid[1][1].handle() && sys.navigationHighlight(), "y el teclado sigue desde ahi");
    // Slider: su eje cambia el valor; el otro navega.
    ecs::Entity sl = element30(w, "Volumen", cv, core::Vec2{400, 40}, core::Vec2{0, 300});
    sl.add<ui::Slider>().value = 0.5f;
    frame30(sys, w, ui::UiInput{}, t, nullptr);
    check(sys.select(w, sl.handle()), "(seleccionar el slider)");
    nav(false, false, false, true);
    const bool slider_up = near(sl.get<ui::Slider>().value, 0.6f) && sys.selected() == sl.handle();
    nav(false, false, true, false);
    check(slider_up && near(sl.get<ui::Slider>().value, 0.5f), "slider: derecha e izquierda cambian el valor un 10 %");
    nav(true, false, false, false);
    check(sys.selected() != sl.handle(), "arriba sale del slider");
    // Campo de texto: enviar le da el foco; escribiendo no se navega; cancelar lo quita.
    ecs::Entity fe = element30(w, "Nombre", cv, core::Vec2{300, 50}, core::Vec2{600, 300});
    fe.add<ui::InputField>();
    frame30(sys, w, ui::UiInput{}, t, nullptr);
    sys.select(w, fe.handle());
    nav(false, false, false, false, true);
    const bool focused = sys.typing();
    nav(false, false, true, false);
    check(focused && sys.typing() && sys.selected() == fe.handle(), "campo de texto: enviar da el foco y las flechas son del campo");
    nav(false, false, false, false, false, true);
    check(!sys.typing() && sys.selected() == fe.handle(), "cancelar quita el foco y deja la seleccion");
    // Desplegable: enviar abre; abajo y enviar eligen.
    ecs::Entity dd = element30(w, "Calidad", cv, core::Vec2{300, 50}, core::Vec2{-600, 300});
    dd.add<ui::Dropdown>().options = {"Baja", "Media", "Alta"};
    frame30(sys, w, ui::UiInput{}, t, nullptr);
    sys.select(w, dd.handle());
    nav(false, false, false, false, true);
    const bool opened = dd.get<ui::Dropdown>().open;
    nav(false, true, false, false);
    nav(false, false, false, false, true);
    check(opened && !dd.get<ui::Dropdown>().open && dd.get<ui::Dropdown>().value == 1, "desplegable: enviar abre, abajo y enviar eligen");
    // Teclado de verdad: un paso, espera y repite.
    dm::Input keys;
    dm::Event ev;
    ev.type = dm::EventType::KeyPressed;
    ev.key = dm::Key::Down;
    keys.onEvent(ev);
    ui::UiNavRepeat rep;
    const ui::UiNavInput n1 = ui::navigationFromInput(keys, rep, 0.016f);
    keys.newFrame();
    const ui::UiNavInput n2 = ui::navigationFromInput(keys, rep, 0.2f);
    keys.newFrame();
    const ui::UiNavInput n3 = ui::navigationFromInput(keys, rep, 0.25f);
    check(n1.down && !n2.down && n3.down && !n1.up, "flecha abajo mantenida: un paso, espera (ui.NavRepeatDelay) y repite");
    // Un Canvas sin navegacion: como antes.
    ecs::World w2;
    ui::UiSystem s2;
    ecs::Entity c2 = w2.create("Canvas");
    c2.add<ui::Canvas>();
    element30(w2, "B", c2, core::Vec2{200, 80}, core::Vec2{0, 0}).add<ui::Button>();
    ui::UiNavInput down;
    down.down = true;
    down.submit = true;
    s2.setNavigationInput(down);
    s2.update(w2, 1920, 1080, ui::UiInput{}, true, 0.0f);
    check(s2.selected() == entt::entity{entt::null} && s2.takeEvents().empty(), "Canvas sin navegacion: el teclado no selecciona nada (como antes)");
}

void pruebasRelleno() {
    std::printf("3.0: relleno de UIImage (horizontal, vertical, radial)\n");
    using FM = ui::FillMethod;
    const auto h0 = ui::fillPieces(FM::Horizontal, 0, true, 0.3f);
    const auto h1 = ui::fillPieces(FM::Horizontal, 1, true, 0.3f);
    check(near(piecesArea(h0), 0.3f) && piecesContain(h0, 0.1f, 0.5f) && !piecesContain(h0, 0.5f, 0.5f) && piecesContain(h1, 0.9f, 0.5f) &&
              !piecesContain(h1, 0.1f, 0.5f),
          "horizontal: desde la izquierda (0) o la derecha (1)");
    const auto v0 = ui::fillPieces(FM::Vertical, 0, true, 0.25f);
    const auto v1 = ui::fillPieces(FM::Vertical, 1, true, 0.25f);
    check(near(piecesArea(v0), 0.25f) && piecesContain(v0, 0.5f, 0.9f) && !piecesContain(v0, 0.5f, 0.5f) && piecesContain(v1, 0.5f, 0.1f),
          "vertical: desde abajo (0) o arriba (1)");
    // Radial 360: cada octavo del cuadrado (desde el centro de un lado) es 1/8 del area.
    bool areas = true;
    for (int o = 0; o < 4; ++o) {
        for (const bool cw : {true, false}) {
            for (const float amount : {0.125f, 0.25f, 0.5f, 0.875f}) {
                if (!near(piecesArea(ui::fillPieces(FM::Radial360, o, cw, amount)), amount)) areas = false;
            }
            if (!near(piecesArea(ui::fillPieces(FM::Radial90, o, cw, 0.5f)), 0.5f)) areas = false;
            if (!near(piecesArea(ui::fillPieces(FM::Radial180, o, cw, 0.25f)), 0.125f)) areas = false;
            if (!near(piecesArea(ui::fillPieces(FM::Radial180, o, cw, 0.5f)), 0.5f)) areas = false;
            if (!near(piecesArea(ui::fillPieces(FM::Radial180, o, cw, 0.75f)), 0.875f)) areas = false;
        }
    }
    check(areas, "radial 90/180/360: el area de la geometria en todos los origenes y sentidos");
    const auto top_cw = ui::fillPieces(FM::Radial360, 2, true, 0.25f);
    const auto top_ccw = ui::fillPieces(FM::Radial360, 2, false, 0.25f);
    check(piecesContain(top_cw, 0.75f, 0.25f) && !piecesContain(top_cw, 0.25f, 0.25f) && piecesContain(top_ccw, 0.25f, 0.25f) &&
              !piecesContain(top_ccw, 0.75f, 0.25f),
          "radial 360 desde arriba: horario hacia la derecha, antihorario hacia la izquierda");
    const auto corner = ui::fillPieces(FM::Radial90, 0, true, 0.5f);
    check(piecesContain(corner, 0.2f, 0.3f) && !piecesContain(corner, 0.8f, 0.9f),
          "radial 90 desde abajo a la izquierda (horario: empieza por el lado izquierdo)");
    check(ui::fillPieces(FM::Radial360, 0, true, 0.0f).empty() && near(piecesArea(ui::fillPieces(FM::Radial360, 0, true, 1.0f)), 1.0f) &&
              near(piecesArea(ui::fillPieces(FM::None, 0, true, 0.2f)), 1.0f),
          "0 = nada, 1 = todo; sin relleno, toda la imagen");
    ecs::World w;
    ui::UiSystem sys;
    float t = 0.0f;
    ecs::Entity cv = w.create("Canvas");
    cv.add<ui::Canvas>();
    ecs::Entity img = element30(w, "Barra", cv, core::Vec2{200, 200}, core::Vec2{0, 0});
    ui::Image& im = img.add<ui::Image>();
    im.fill_method = FM::Radial360;
    im.fill_origin = 2;
    im.fill_clockwise = false;
    im.fill_amount = 0.3f;
    frame30(sys, w, ui::UiInput{}, t, nullptr);
    const ui::UiDrawCommand* c = commandOf(sys, img.handle());
    check(c != nullptr && c->fill_method == static_cast<int>(FM::Radial360) && c->fill_origin == 2 && !c->fill_clockwise &&
              near(c->fill_amount, 0.3f),
          "el relleno llega a la lista de dibujo");
}

void pruebasMascaras() {
    std::printf("3.0: mascaras de elipse y de sprite\n");
    const float pi = 3.14159265f;
    const ui::UiPolygon e = ui::ellipsePolygon(ui::UiRect{0, 0, 200, 100});
    check(std::abs(std::abs(ui::polygonArea(e)) - pi * 100.0f * 50.0f) < 0.01f * pi * 100.0f * 50.0f, "elipse: su area con menos de un 1 % de error");
    ecs::World w;
    ui::UiSystem sys;
    float t = 0.0f;
    ecs::Entity cv = w.create("Canvas");
    cv.add<ui::Canvas>();
    ecs::Entity m = element30(w, "Marco", cv, core::Vec2{200, 200}, core::Vec2{0, 0});  // (860, 440, 200, 200)
    m.add<ui::Image>();
    m.add<ui::Mask>().shape = ui::MaskShape::Ellipse;
    ecs::Entity in = w.create("Retrato", m);
    ui::RectTransform& irt = in.add<ui::RectTransform>();
    irt.anchor_min = core::Vec2{0, 0};
    irt.anchor_max = core::Vec2{1, 1};
    irt.size = core::Vec2{0, 0};
    in.add<ui::Image>();
    frame30(sys, w, ui::UiInput{}, t, nullptr);
    check(sys.pick(960, 540) == in.handle() && sys.pick(865, 445) != in.handle() && sys.pick(865, 445) != m.handle(),
          "elipse: el raton solo dentro (en la esquina del rectangulo no hay nada)");
    const ui::UiDrawCommand* ci = commandOf(sys, in.handle());
    check(ci != nullptr && ci->shape != nullptr && ci->shape->contains(960, 540) && !ci->shape->contains(865, 445),
          "dibujo: el hijo lleva la forma de la elipse (recorte en la CPU)");
    m.get<ui::Mask>().shape = ui::MaskShape::Rectangle;
    frame30(sys, w, ui::UiInput{}, t, nullptr);
    ci = commandOf(sys, in.handle());
    check(ci != nullptr && ci->shape == nullptr && ci->clipped, "mascara rectangular: el recorte de siempre (scissor, sin forma)");
    m.get<ui::RectTransform>().rotation = 30.0f;
    frame30(sys, w, ui::UiInput{}, t, nullptr);
    ci = commandOf(sys, in.handle());
    check(ci != nullptr && ci->shape != nullptr && !ci->xform.isIdentity(), "mascara rectangular girada: recorte con forma (no cabe en un scissor)");
    // Sprite (alfa): un cuadrado de 4x4 opaco en una imagen de 8x8.
    std::vector<std::uint8_t> alpha(64, 0);
    for (int y = 2; y < 6; ++y) {
        for (int x = 2; x < 6; ++x) alpha[static_cast<std::size_t>(y * 8 + x)] = 255;
    }
    const std::vector<ui::UiPolygon> pieces = ui::alphaMaskPieces(alpha.data(), 8, 8, 0.4f);
    const float area = piecesArea(pieces);
    check(piecesContain(pieces, 0.5f, 0.5f) && !piecesContain(pieces, 0.05f, 0.05f) && !piecesContain(pieces, 0.5f, 0.1f) && area > 0.15f &&
              area < 0.3f,
          "mascara por sprite: piezas convexas donde el alfa llega al umbral");
}

void pruebasTexto() {
    std::printf("3.0: texto: desbordar, cortar, elipsis, auto-size, iconos y enlaces\n");
    const ui::TextPieceMeasure measure;  // sin fuente: medio tamano por letra
    ui::UiDrawCommand c;
    c.type = ui::UiDrawCommand::Type::Text;
    c.text = "Hola mundo cruel";
    c.font_size = 20.0f;
    c.rect = ui::UiRect{0, 0, 100, 25};
    c.wrap = true;
    c.h_align = 0;
    c.v_align = 0;
    const ui::TextLayout full = ui::layoutCommand(c, measure);
    check(full.lines.size() == 3 && !full.truncated, "desbordar (como antes): tres lineas aunque no quepan");
    c.overflow = static_cast<int>(ui::TextOverflow::Truncate);
    const ui::TextLayout cut = ui::layoutCommand(c, measure);
    check(cut.lines.size() == 1 && cut.truncated && cut.lines[0].pieces.size() == 1 && cut.lines[0].pieces[0].text == "Hola ",
          "cortar: solo las lineas que caben");
    c.overflow = static_cast<int>(ui::TextOverflow::Ellipsis);
    const ui::TextLayout dots = ui::layoutCommand(c, measure);
    check(dots.lines.size() == 1 && dots.lines[0].pieces.size() == 2 && dots.lines[0].pieces[0].text == "Hola" &&
              dots.lines[0].pieces[1].text == "..." && near(dots.lines[0].width, 70.0f),
          "elipsis: \"Hola...\" en la ultima linea que cabe");
    c.text = "abcdefghijklmnop";
    c.wrap = false;
    const ui::TextLayout one = ui::layoutCommand(c, measure);
    check(one.lines.size() == 1 && one.lines[0].pieces.size() == 2 && one.lines[0].pieces[0].text == "abcdefg" && one.lines[0].width <= 100.5f,
          "elipsis en una linea sin ajuste: quita las letras que no caben");
    ui::UiDrawCommand a;
    a.type = ui::UiDrawCommand::Type::Text;
    a.text = "Hola";
    a.font_size = 20.0f;
    a.rect = ui::UiRect{0, 0, 100, 100};
    a.auto_size = true;
    a.size_min = 10.0f;
    a.size_max = 72.0f;
    const bool fit_width = near(ui::layoutCommand(a, measure).size, 50.0f);
    a.rect.h = 30.0f;
    const bool fit_height = near(ui::layoutCommand(a, measure).size, 30.0f);
    a.size_max = 24.0f;
    const bool fit_max = near(ui::layoutCommand(a, measure).size, 24.0f);
    a.rect = ui::UiRect{0, 0, 10, 10};
    const bool fit_min = near(ui::layoutCommand(a, measure).size, 10.0f);
    check(fit_width && fit_height && fit_max && fit_min, "auto-size: el mayor que cabe (ancho y alto), entre el minimo y el maximo");
    bool sprite = false, link = false, after = false;
    for (const ui::RichRun& r :
         ui::parseRichText("Oro <sprite=moneda> y <link=tienda>tienda</link>!", core::Vec4{1, 1, 1, 1}, 20.0f, 1.0f, false, false)) {
        sprite = sprite || r.sprite == "moneda";
        link = link || (r.link == "tienda" && r.text == "tienda");
        after = after || (r.text == "!" && r.link.empty());
    }
    check(sprite && link && after, "<sprite=nombre> y <link=id>...</link> en el texto enriquecido");
    ui::UiDrawCommand rc;
    rc.type = ui::UiDrawCommand::Type::Text;
    rc.rich = true;
    rc.text = "<sprite=moneda> 50";
    rc.font_size = 20.0f;
    rc.rect = ui::UiRect{0, 0, 300, 40};
    rc.h_align = 0;
    rc.v_align = 0;
    const ui::TextLayout icons = ui::layoutCommand(rc, measure);
    check(!icons.lines.empty() && !icons.lines[0].pieces.empty() && icons.lines[0].pieces[0].sprite == "moneda" &&
              near(icons.lines[0].pieces[0].width, 20.0f),
          "icono en linea: un cuadrado del tamano de la letra");
    // Clic en un enlace de un UIText (on_link).
    ecs::World w;
    ui::UiSystem sys;
    float t = 0.0f;
    ecs::Entity cv = w.create("Canvas");
    cv.add<ui::Canvas>();
    ecs::Entity te = element30(w, "Texto", cv, core::Vec2{400, 40}, core::Vec2{0, 0});  // (760, 520, 400, 40)
    ui::Text& tx = te.add<ui::Text>();
    tx.text = "Ver <link=tienda>tienda</link>";
    tx.font_size = 20.0f;
    tx.h_align = ui::HAlign::Left;
    tx.v_align = ui::VAlign::Top;
    tx.on_link = "OnEnlace";
    EvList evs;
    frame30(sys, w, ui::UiInput{}, t, nullptr);
    click30(sys, w, 760.0f + 70.0f, 530.0f, t, &evs);  // "Ver " = 40 px; "tienda" de 40 a 100
    bool got = false;
    for (const ui::UiEvent& e : evs) {
        got = got || (e.kind == ui::UiEvent::Kind::Text && e.method == "OnEnlace" && e.text == "tienda" && e.source.handle() == te.handle());
    }
    check(got, "clic en un enlace: on_link(\"tienda\")");
    evs.clear();
    click30(sys, w, 760.0f + 15.0f, 530.0f, t, &evs);
    check(!hasEvent(evs, "OnEnlace"), "fuera del enlace: nada");
}

void pruebasGrupo() {
    std::printf("3.0: UICanvasGroup (alfa, interactable, blocks_raycasts, ignore_parent_groups)\n");
    ecs::World w;
    ui::UiSystem sys;
    float t = 0.0f;
    ecs::Entity cv = w.create("Canvas");
    cv.add<ui::Canvas>();
    ecs::Entity panel = element30(w, "Panel", cv, core::Vec2{600, 400}, core::Vec2{0, 0});
    panel.add<ui::CanvasGroup>().alpha = 0.5f;
    ecs::Entity img = element30(w, "Imagen", panel, core::Vec2{100, 100}, core::Vec2{-150, 0});
    img.add<ui::Image>().alpha = 0.8f;
    ecs::Entity bt = element30(w, "Boton", panel, core::Vec2{100, 60}, core::Vec2{150, 0});
    bt.add<ui::Button>().on_click = "OnPulsar";
    frame30(sys, w, ui::UiInput{}, t, nullptr);
    const auto alphaOf = [&](entt::entity e) {
        const ui::UiDrawCommand* c = commandOf(sys, e);
        return c != nullptr ? c->color.w : -1.0f;
    };
    check(near(alphaOf(img.handle()), 0.4f), "el alfa del grupo multiplica el de lo de dentro (0,5 x 0,8)");
    panel.get<ui::CanvasGroup>().alpha = 0.0f;
    frame30(sys, w, ui::UiInput{}, t, nullptr);
    check(alphaOf(img.handle()) < 0.0f, "alfa 0: no se pinta");
    panel.get<ui::CanvasGroup>().alpha = 0.5f;
    img.add<ui::CanvasGroup>().ignore_parent_groups = true;
    frame30(sys, w, ui::UiInput{}, t, nullptr);
    check(near(alphaOf(img.handle()), 0.8f), "ignore_parent_groups: no le afecta el grupo del padre");
    img.get<ui::CanvasGroup>().ignore_parent_groups = false;
    panel.get<ui::CanvasGroup>().interactable = false;
    frame30(sys, w, ui::UiInput{}, t, nullptr);
    ui::UiRect br;
    sys.rectOf(bt.handle(), br);
    EvList evs;
    click30(sys, w, br.x + br.w * 0.5f, br.y + br.h * 0.5f, t, &evs);
    check(!hasEvent(evs, "OnPulsar"), "interactable = false: el boton no responde");
    panel.get<ui::CanvasGroup>().interactable = true;
    evs.clear();
    click30(sys, w, br.x + br.w * 0.5f, br.y + br.h * 0.5f, t, &evs);
    check(hasEvent(evs, "OnPulsar"), "interactable = true: responde otra vez");
    ui::UiRect ir;
    sys.rectOf(img.handle(), ir);
    ui::UiInput over;
    over.mouse_x = ir.x + ir.w * 0.5f;
    over.mouse_y = ir.y + ir.h * 0.5f;
    frame30(sys, w, over, t, nullptr);
    const bool blocks = sys.pointerOverUi();
    panel.get<ui::CanvasGroup>().blocks_raycasts = false;
    frame30(sys, w, over, t, nullptr);
    check(blocks && !sys.pointerOverUi(), "blocks_raycasts = false: el raton pasa a traves (llega al juego)");
}

void pruebasPuntero() {
    std::printf("3.0: pulsar, soltar, clic central, pulsacion larga y rueda (UIEventTrigger)\n");
    ecs::World w;
    ui::UiSystem sys;
    ecs::Entity cv = w.create("Canvas");
    cv.add<ui::Canvas>();
    ecs::Entity slot = element30(w, "Casilla", cv, core::Vec2{200, 200}, core::Vec2{0, 0});
    slot.add<ui::Image>();
    {
        ui::EventTrigger& tr = slot.add<ui::EventTrigger>();
        tr.on_pointer_down = "OnAbajo";
        tr.on_pointer_up = "OnArriba";
        tr.on_middle_click = "OnCentral";
        tr.on_long_press = "OnLarga";
        tr.long_press_time = 0.5f;
        tr.on_click = "OnClic";
        tr.on_scroll = "OnRueda";
    }
    EvList evs;
    const auto at = [&](const ui::UiInput& in, float time) {
        sys.update(w, 1920, 1080, in, true, time);
        for (ui::UiEvent& e : sys.takeEvents()) evs.push_back(std::move(e));
    };
    ui::UiInput in;
    in.mouse_x = 960.0f;
    in.mouse_y = 540.0f;
    at(in, 9.0f);
    evs.clear();
    in.mouse_pressed = true;
    in.mouse_down = true;
    at(in, 10.0f);
    in.mouse_pressed = false;
    at(in, 10.3f);
    const bool early = hasEvent(evs, "OnLarga");
    at(in, 10.6f);
    at(in, 10.8f);
    in.mouse_down = false;
    in.mouse_released = true;
    at(in, 10.9f);
    check(hasEvent(evs, "OnAbajo", slot.handle(), 0) && hasEvent(evs, "OnArriba", slot.handle(), 0), "on_pointer_down y on_pointer_up (boton 0)");
    check(!early && countEvent(evs, "OnLarga") == 1 && !hasEvent(evs, "OnClic"),
          "pulsacion larga: una vez tras long_press_time y despues no hay clic");
    evs.clear();
    in = ui::UiInput{};
    in.mouse_x = 960.0f;
    in.mouse_y = 540.0f;
    in.mouse_pressed = true;
    in.mouse_down = true;
    at(in, 11.0f);
    in.mouse_pressed = false;
    in.mouse_down = false;
    in.mouse_released = true;
    at(in, 11.1f);
    check(hasEvent(evs, "OnClic") && !hasEvent(evs, "OnLarga"), "clic corto: on_click y sin pulsacion larga");
    evs.clear();
    in = ui::UiInput{};
    in.mouse_x = 960.0f;
    in.mouse_y = 540.0f;
    in.middle_pressed = true;
    in.middle_down = true;
    at(in, 12.0f);
    in.middle_pressed = false;
    in.middle_down = false;
    in.middle_released = true;
    at(in, 12.1f);
    check(hasEvent(evs, "OnAbajo", slot.handle(), 2) && hasEvent(evs, "OnArriba", slot.handle(), 2) &&
              hasEvent(evs, "OnCentral", slot.handle(), 2) && !hasEvent(evs, "OnClic"),
          "boton central: down/up con button 2 y on_middle_click");
    evs.clear();
    in = ui::UiInput{};
    in.mouse_x = 960.0f;
    in.mouse_y = 540.0f;
    in.wheel = 2.0f;
    at(in, 13.0f);
    bool wheel = false;
    for (const ui::UiEvent& e : evs) wheel = wheel || (e.method == "OnRueda" && near(e.number, 2.0f));
    const ui::UiEvent* last_ev = sys.lastPointerEvent();
    check(wheel && last_ev != nullptr && last_ev->method == "OnRueda" && near(last_ev->number, 2.0f),
          "rueda: on_scroll con el valor y el ultimo evento (UI.pointerEvent)");
}

void pruebasTweens() {
    std::printf("3.0: tweens (curvas, retraso, bucles, secuencias, tiempo real, objetos destruidos)\n");
    bool ends = true;
    for (int i = 0; i < static_cast<int>(ui::Ease::Count); ++i) {
        const auto e = static_cast<ui::Ease>(i);
        if (std::abs(ui::ease(e, 0.0f)) > 1e-4f || std::abs(ui::ease(e, 1.0f) - 1.0f) > 1e-4f) {
            std::printf("    %s: %f %f\n", ui::easeName(e), ui::ease(e, 0.0f), ui::ease(e, 1.0f));
            ends = false;
        }
    }
    check(ends, "todas las curvas valen 0 en 0 y 1 en 1");
    using ui::Ease;
    check(near(ui::ease(Ease::Linear, 0.3f), 0.3f) && near(ui::ease(Ease::InQuad, 0.5f), 0.25f) && near(ui::ease(Ease::OutQuad, 0.5f), 0.75f) &&
              near(ui::ease(Ease::InOutCubic, 0.5f), 0.5f) && near(ui::ease(Ease::InCubic, 0.5f), 0.125f) &&
              near(ui::ease(Ease::InQuart, 0.5f), 0.0625f) && near(ui::ease(Ease::InExpo, 0.5f), 0.03125f),
          "lineal, cuadratica, cubica, cuartica y exponencial");
    check(ui::ease(Ease::OutBack, 0.7f) > 1.05f && ui::ease(Ease::InBack, 0.3f) < 0.0f && ui::ease(Ease::OutElastic, 0.1f) > 1.1f,
          "back y elastic se pasan del destino");
    check(near(ui::ease(Ease::OutBounce, 0.5f), 0.765625f) && near(ui::ease(Ease::InBounce, 0.5f), 0.234375f) &&
              near(ui::ease(Ease::OutSine, 0.5f), std::sin(3.14159265f / 4.0f)),
          "rebote y seno");
    Ease parsed = Ease::Linear;
    check(ui::easeFromName("easeOutBounce", parsed) && parsed == Ease::OutBounce && ui::easeFromName("in_out_quad", parsed) &&
              parsed == Ease::InOutQuad && ui::easeFromName("Linear", parsed) && parsed == Ease::Linear && !ui::easeFromName("rarisima", parsed) &&
              std::string(ui::easeName(Ease::InOutBack)) == "inOutBack",
          "nombres de las curvas (outQuad, easeOutQuad, out_quad)");

    ecs::World w;
    ecs::Entity cv = w.create("Canvas");
    cv.add<ui::Canvas>();
    ecs::Entity box = element30(w, "Caja", cv, core::Vec2{100, 100}, core::Vec2{0, 0});
    box.add<ui::Image>();
    ui::TweenSystem tw;
    ui::TweenOptions lin;
    lin.ease = Ease::Linear;
    using ui::TweenTarget;
    const auto rt = [&]() -> ui::RectTransform& { return box.get<ui::RectTransform>(); };
    int done = 0;
    ui::TweenId id = tw.tween(box.handle(), TweenTarget::UiPosition, core::Vec4{100, 0, 0, 0}, 1.0f, lin);
    tw.onComplete(id, [&] { ++done; });
    tw.update(w, 0.5f, 0.5f);
    check(near(rt().position.x, 50.0f) && near(rt().position.y, 0.0f) && done == 0 && tw.isPlaying(id),
          "mover: a la mitad del tiempo, a la mitad (lineal)");
    tw.update(w, 0.7f, 0.7f);
    check(near(rt().position.x, 100.0f) && done == 1 && !tw.exists(id) && tw.count() == 0,
          "al terminar: el destino exacto, onComplete una vez y se borra");
    // Retraso: empieza desde el valor que tenga al empezar.
    rt().position = core::Vec2{0, 0};
    ui::TweenOptions late = lin;
    late.delay = 0.5f;
    id = tw.tween(box.handle(), TweenTarget::UiPosition, core::Vec4{100, 0, 0, 0}, 1.0f, late);
    rt().position.x = 20.0f;
    tw.update(w, 0.25f, 0.25f);
    const bool waited = near(rt().position.x, 20.0f);
    tw.update(w, 0.75f, 0.75f);
    check(waited && near(rt().position.x, 60.0f), "retraso: quieto hasta su hora y desde el valor de ese momento");
    check(tw.killAll(box.handle()) == 1 && tw.count() == 0, "killAll(objeto)");
    // Bucles.
    rt().position = core::Vec2{0, 0};
    ui::TweenOptions yoyo = lin;
    yoyo.loops = 2;
    yoyo.loop_type = ui::TweenLoop::Yoyo;
    id = tw.tween(box.handle(), TweenTarget::UiPosition, core::Vec4{100, 0, 0, 0}, 1.0f, yoyo);
    tw.update(w, 1.5f, 1.5f);
    const float back = rt().position.x;
    tw.update(w, 1.0f, 1.0f);
    check(near(back, 50.0f) && near(rt().position.x, 0.0f) && !tw.exists(id), "yoyo x2: vuelve por el mismo camino y acaba en el inicio");
    ui::TweenOptions forever = lin;
    forever.loops = -1;
    id = tw.tween(box.handle(), TweenTarget::UiPosition, core::Vec4{100, 0, 0, 0}, 1.0f, forever);
    tw.update(w, 10.25f, 10.25f);
    check(near(rt().position.x, 25.0f) && tw.exists(id), "sin fin (reiniciar): a los 10,25 s va por el 25 %");
    tw.pause(id);
    tw.update(w, 0.5f, 0.5f);
    const bool paused = near(rt().position.x, 25.0f) && !tw.isPlaying(id);
    tw.resume(id);
    tw.update(w, 0.25f, 0.25f);
    check(paused && near(rt().position.x, 50.0f), "pause y resume");
    tw.kill(id, true, &w);
    check(near(rt().position.x, 100.0f) && !tw.exists(id), "kill(completar) de uno sin fin: a su destino (el final de una vuelta)");
    // Tiempo real: avanza con el juego en pausa.
    rt().rotation = 0.0f;
    ui::TweenOptions real = lin;
    real.realtime = true;
    const ui::TweenId rid = tw.tween(box.handle(), TweenTarget::UiRotation, core::Vec4{90, 0, 0, 0}, 1.0f, real);
    const ui::TweenId gid = tw.tween(box.handle(), TweenTarget::UiSize, core::Vec4{200, 200, 0, 0}, 1.0f, lin);
    tw.update(w, 0.0f, 0.5f);
    check(near(rt().rotation, 45.0f) && near(rt().size.x, 100.0f), "tiempo real: avanza con el juego en pausa (el del juego no)");
    tw.kill(rid);
    tw.kill(gid);
    // Relativo, desde un valor, kill completando, color y alfa.
    rt().position = core::Vec2{10, 0};
    ui::TweenOptions rel = lin;
    rel.relative = true;
    tw.tween(box.handle(), TweenTarget::UiPosition, core::Vec4{50, 0, 0, 0}, 1.0f, rel);
    tw.update(w, 1.0f, 1.0f);
    check(near(rt().position.x, 60.0f), "relative: el destino se suma al inicio");
    ui::TweenOptions from = lin;
    from.has_from = true;
    from.from = core::Vec4{0, 0, 0, 0};
    int completed = 0;
    id = tw.tween(box.handle(), TweenTarget::Alpha, core::Vec4{1, 0, 0, 0}, 1.0f, from);
    tw.onComplete(id, [&] { ++completed; });
    tw.update(w, 0.25f, 0.25f);
    const bool from_ok = near(box.get<ui::Image>().alpha, 0.25f);
    tw.kill(id, true, &w);
    check(from_ok && near(box.get<ui::Image>().alpha, 1.0f) && completed == 1, "from (alfa de la UIImage) y kill(completar): salta al final");
    box.get<ui::Image>().color = core::Vec3{1, 1, 1};
    id = tw.tween(box.handle(), TweenTarget::Color, core::Vec4{1, 0, 0, 0}, 1.0f, lin);
    tw.update(w, 0.5f, 0.5f);
    check(near(box.get<ui::Image>().color.y, 0.5f) && near(box.get<ui::Image>().color.x, 1.0f), "color de la UIImage");
    tw.kill(id);
    ecs::Entity panel = element30(w, "Panel", cv, core::Vec2{300, 300}, core::Vec2{0, 0});
    tw.tween(panel.handle(), TweenTarget::Alpha, core::Vec4{0, 0, 0, 0}, 1.0f, lin);
    tw.update(w, 0.5f, 0.5f);
    check(panel.has<ui::CanvasGroup>() && near(panel.get<ui::CanvasGroup>().alpha, 0.5f), "alfa de un elemento sin imagen: le pone un UICanvasGroup");
    tw.killAll(entt::null);
    ecs::Entity cube = w.create("Cubo");
    tw.tween(cube.handle(), TweenTarget::Position, core::Vec4{0, 5, 0, 0}, 1.0f, lin);
    tw.update(w, 0.5f, 0.5f);
    check(near(cube.localPosition().y, 2.5f), "3D: la posicion local de un objeto");
    tw.killAll(entt::null);
    // Secuencias.
    rt().position = core::Vec2{0, 0};
    rt().size = core::Vec2{100, 100};
    rt().rotation = 0.0f;
    rt().scale = core::Vec2{1, 1};
    int calls = 0;
    const ui::TweenId seq = tw.sequence();
    tw.append(seq, tw.tween(box.handle(), TweenTarget::UiPosition, core::Vec4{100, 0, 0, 0}, 1.0f, lin));
    tw.append(seq, tw.tween(box.handle(), TweenTarget::UiSize, core::Vec4{300, 100, 0, 0}, 1.0f, lin));
    tw.appendCallback(seq, [&] { ++calls; });
    const bool length = near(tw.sequenceDuration(seq), 2.0f);
    tw.update(w, 0.5f, 0.5f);
    const bool first = near(rt().position.x, 50.0f) && near(rt().size.x, 100.0f);
    tw.update(w, 1.0f, 1.0f);
    const bool second = near(rt().position.x, 100.0f) && near(rt().size.x, 200.0f) && calls == 0;
    tw.update(w, 0.6f, 0.6f);
    check(length && first && second && near(rt().size.x, 300.0f) && calls == 1 && !tw.exists(seq),
          "secuencia: append uno detras de otro y la llamada al final");
    const ui::TweenId seq2 = tw.sequence();
    tw.append(seq2, tw.tween(box.handle(), TweenTarget::UiRotation, core::Vec4{90, 0, 0, 0}, 1.0f, lin));
    tw.join(seq2, tw.tween(box.handle(), TweenTarget::UiScale, core::Vec4{2, 2, 0, 0}, 1.0f, lin));
    tw.update(w, 0.5f, 0.5f);
    check(near(rt().rotation, 45.0f) && near(rt().scale.x, 1.5f) && near(tw.sequenceDuration(seq2), 1.0f), "join: a la vez que el anterior");
    tw.kill(seq2);
    // Un objeto destruido: sus tweens se paran solos (sin callback).
    ecs::Entity temp = element30(w, "Temporal", cv, core::Vec2{50, 50}, core::Vec2{0, 0});
    int temp_done = 0;
    id = tw.tween(temp.handle(), TweenTarget::UiPosition, core::Vec4{100, 0, 0, 0}, 1.0f, lin);
    tw.onComplete(id, [&] { ++temp_done; });
    float seen = -1.0f;
    const ui::TweenId vid = tw.value(0.0f, 10.0f, 1.0f, [&](float v) { seen = v; }, lin, temp.handle());
    tw.update(w, 0.2f, 0.2f);
    const bool ran = near(seen, 2.0f);
    w.destroy(temp);
    tw.update(w, 0.2f, 0.2f);
    check(ran && !tw.exists(id) && !tw.exists(vid) && temp_done == 0 && near(seen, 2.0f), "objeto destruido: sus tweens se paran sin callback");
}

void pruebasApi30() {
    std::printf("3.0: API de los scripts (Tween.*, UI.select/navigate, Entity.uiRotation...)\n");
    ecs::World w;
    ui::UiSystem sys;
    float t = 0.0f;
    ecs::Entity cv = w.create("Menu");
    cv.add<ui::Canvas>().navigation = true;
    ecs::Entity b1 = element30(w, "Jugar", cv, core::Vec2{300, 80}, core::Vec2{0, -100});
    b1.add<ui::Button>().on_click = "OnJugar";
    ecs::Entity b2 = element30(w, "Salir", cv, core::Vec2{300, 80}, core::Vec2{0, 100});
    b2.add<ui::Button>().on_click = "OnSalir";
    ecs::Entity icon = element30(w, "Icono", cv, core::Vec2{64, 64}, core::Vec2{-600, 0});
    icon.add<ui::Image>();
    scripting::ScriptSystem sc;
    std::vector<Message> msgs;
    sc.setMessageListener([&](ecs::Entity target, const std::string& method, const std::string& arg) {
        msgs.push_back(Message{target, method, nlohmann::json::parse(arg, nullptr, false)});
    });
    sc.start(w);
    sc.setUi(&sys);
    // Como el editor y el juego (los eventos de la interfaz llegan a C++ por
    // su cuenta): los onComplete = "Metodo" de los tweens tienen que llegar igual.
    sc.setCallMethodToCpp(false);
    EvList evs;
    frame30(sys, w, ui::UiInput{}, t, &evs);
    const auto ref = [](ecs::Entity e) {
        return nlohmann::json{{"$e", static_cast<std::uint64_t>(entt::to_integral(e.handle())) + 1}};
    };
    const auto vec = [](float x, float y, float z) {
        nlohmann::json v = nlohmann::json::object();
        v["$v"] = nlohmann::json::array({x, y, z});
        return v;
    };
    const auto call = [&](const char* fn, nlohmann::json args) {
        nlohmann::json req = nlohmann::json::object();
        req["op"] = "call";
        req["fn"] = fn;
        req["args"] = std::move(args);
        return nlohmann::json::parse(sc.bridgeCall(req.dump()));
    };
    const auto args = [](std::initializer_list<nlohmann::json> list) {
        nlohmann::json out = nlohmann::json::array();
        for (const nlohmann::json& j : list) out.push_back(j);
        return out;
    };
    nlohmann::json opts = nlohmann::json::object();
    opts["ease"] = "linear";
    opts["onComplete"] = "OnLlego";
    nlohmann::json lin = nlohmann::json::object();
    lin["ease"] = "linear";
    nlohmann::json bad = nlohmann::json::object();
    bad["ease"] = "rarisima";
    nlohmann::json r = call("Tween.move", args({ref(icon), vec(100, 0, 0), 1.0, opts}));
    check(r["ok"] == true && r["result"].is_number() && r["result"].get<double>() > 0.0, "Tween.move devuelve un id");
    sc.update(w, 0.5f);
    const bool half = near(icon.get<ui::RectTransform>().position.x, -250.0f);
    sc.update(w, 0.6f);
    bool arrived = false;
    for (const Message& m : msgs) arrived = arrived || (m.target == icon && m.method == "OnLlego");
    check(half && near(icon.get<ui::RectTransform>().position.x, 100.0f) && arrived,
          "Tween.move: con el tiempo del juego y onComplete = \"OnLlego\" a su objeto (tambien a sus scripts de C++)");
    call("Tween.alpha", args({ref(icon), 0.0, 1.0, lin}));
    sc.update(w, 0.5f);
    check(near(icon.get<ui::Image>().alpha, 0.5f), "Tween.alpha: el de su UIImage");
    check(near(call("Tween.evaluate", args({"outQuad", 0.5}))["result"].get<float>(), 0.75f), "Tween.evaluate");
    check(call("Tween.move", args({ref(icon), vec(0, 0, 0), 1.0, bad}))["ok"] == false, "una curva que no existe: error");
    call("Tween.rotate", args({ref(icon), 90, 1.0}));
    const double alive = call("Tween.count", nlohmann::json::array())["result"].get<double>();
    const double killed = call("Tween.killAll", args({ref(icon)}))["result"].get<double>();
    check(alive >= 2.0 && killed >= 2.0 && call("Tween.count", nlohmann::json::array())["result"].get<double>() == 0.0,
          "Tween.count y Tween.killAll(entidad)");
    const nlohmann::json seq = call("Tween.sequence", nlohmann::json::array())["result"];
    const nlohmann::json m1 = call("Tween.move", args({ref(icon), vec(0, 0, 0), 1.0, lin}))["result"];
    const nlohmann::json m2 = call("Tween.rotate", args({ref(icon), 90, 1.0, lin}))["result"];
    call("Tween.append", args({seq, m1}));
    call("Tween.append", args({seq, m2}));
    sc.update(w, 1.5f);
    check(near(icon.get<ui::RectTransform>().position.x, 0.0f) && near(icon.get<ui::RectTransform>().rotation, 45.0f),
          "Tween.sequence + Tween.append: uno detras de otro");
    call("Tween.killAll", nlohmann::json::array());
    // Propiedades de los elementos.
    scripting::api::NativeApi& api = sc.nativeApi();
    const Value vb1 = Value::entity(b1.handle());
    api.set("uiRotation", Value(30.0), vb1);
    api.set("uiScale", Value(1.5), vb1);
    check(near(b1.get<ui::RectTransform>().rotation, 30.0f) && near(b1.get<ui::RectTransform>().scale.x, 1.5f) &&
              near(b1.get<ui::RectTransform>().scale.y, 1.5f) && near(static_cast<float>(api.get("uiRotation", vb1).asNumber()), 30.0f),
          "Entity.uiRotation y Entity.uiScale");
    api.set("uiRotation", Value(0.0), vb1);
    api.set("uiScale", Value(core::Vec3{1, 1, 1}), vb1);
    api.set("fillAmount", Value(0.25), Value::entity(icon.handle()));
    api.set("groupAlpha", Value(0.5), Value::entity(b2.handle()));
    check(near(icon.get<ui::Image>().fill_amount, 0.25f) && b2.has<ui::CanvasGroup>() && near(b2.get<ui::CanvasGroup>().alpha, 0.5f),
          "Entity.fillAmount y Entity.groupAlpha (le pone un UICanvasGroup)");
    // Navegacion desde los scripts.
    frame30(sys, w, ui::UiInput{}, t, &evs);
    check(call("UI.select", args({ref(b2)}))["result"] == true && sys.selected() == b2.handle() &&
              call("UI.selected", nlohmann::json::array())["result"] == ref(b2),
          "UI.select y UI.selected");
    check(call("UI.navigate", args({"up"}))["result"] == true, "(UI.navigate)");
    frame30(sys, w, ui::UiInput{}, t, &evs);
    check(sys.selected() == b1.handle(), "UI.navigate(\"up\"): al de arriba en el siguiente frame");
    evs.clear();
    call("UI.navigate", args({"submit"}));
    frame30(sys, w, ui::UiInput{}, t, &evs);
    check(hasEvent(evs, "OnJugar", b1.handle()) && call("UI.navigate", args({"nada"}))["result"] == false,
          "UI.navigate(\"submit\"): el clic del seleccionado");
    // La flecha del teclado llega por la fase Input de los scripts.
    dm::Input keys;
    sc.setInput(&keys);
    dm::Event ev;
    ev.type = dm::EventType::KeyPressed;
    ev.key = dm::Key::Down;
    keys.onEvent(ev);
    sc.update(w, 0.016f);
    frame30(sys, w, ui::UiInput{}, t, &evs);
    check(sys.selected() == b2.handle(), "flecha abajo del teclado: mueve la seleccion (ui.NavigationInput)");
    sc.setInput(nullptr);
    check(call("UI.pointerEvent", nlohmann::json::array())["result"].is_null(), "UI.pointerEvent: nil sin eventos");
    sc.stop();
}

// Lo que se arreglo al revisar el bloque.
void pruebasRevision30() {
    std::printf("3.0 (revision): UI.pointerEvent de cada evento, menus que se abren (Escape, UI.select), alfa en 3D, kill, escala 0\n");
    ecs::World w;
    ui::UiSystem sys;
    float t = 0.0f;
    ecs::Entity cv = w.create("Pausa");
    cv.add<ui::Canvas>();  // sin navegacion: se la activa un script al pulsar Escape
    cv.add<ui::EventTrigger>().on_cancel = "OnReanudar";
    ecs::Entity za = element30(w, "ZonaA", cv, core::Vec2{100, 100}, core::Vec2{600, 0});  // centro (1560, 540)
    za.add<ui::EventTrigger>().on_exit = "OnSalirA";
    ecs::Entity zb = element30(w, "ZonaB", cv, core::Vec2{100, 100}, core::Vec2{750, 0});  // centro (1710, 540)
    zb.add<ui::EventTrigger>().on_hover = "OnEntrarB";
    scripting::ScriptSystem sc;
    sc.start(w);
    sc.setUi(&sys);
    sc.setCallMethodToCpp(false);
    const auto ref = [](ecs::Entity e) {
        return nlohmann::json{{"$e", static_cast<std::uint64_t>(entt::to_integral(e.handle())) + 1}};
    };
    const auto pointer_event = [&]() {
        nlohmann::json req = nlohmann::json::object();
        req["op"] = "call";
        req["fn"] = "UI.pointerEvent";
        req["args"] = nlohmann::json::array();
        return nlohmann::json::parse(sc.bridgeCall(req.dump()))["result"];
    };
    // Salir de una zona y entrar en otra llegan en el mismo frame: cada
    // manejador (un Visual Script) tiene que ver el suyo en UI.pointerEvent,
    // no el ultimo del frame.
    ui::UiInput over;
    over.mouse_x = 1560.0f;
    over.mouse_y = 540.0f;
    frame30(sys, w, over, t, nullptr);
    over.mouse_x = 1710.0f;
    EvList both;
    frame30(sys, w, over, t, &both);
    bool exit_ok = false;
    bool enter_ok = false;
    for (const ui::UiEvent& e : both) {
        sc.callMethod(e.target, e.method, e.source);  // como el editor y el juego
        nlohmann::json pe = pointer_event();  // (no const: [] sobre un nil no falla)
        if (e.method == "OnSalirA") exit_ok = pe["method"] == "OnSalirA" && pe["entity"] == ref(za);
        if (e.method == "OnEntrarB") enter_ok = pe["method"] == "OnEntrarB" && pe["entity"] == ref(zb);
    }
    check(exit_ok && enter_ok, "UI.pointerEvent mientras se entrega un evento: el suyo (salir de uno y entrar en otro a la vez)");

    // Escape abre el menu (un script le activa la navegacion en su Update):
    // esa misma pulsacion no le llega como Cancelar.
    EvList evs;
    frame30(sys, w, ui::UiInput{}, t, &evs);
    const bool none_before = !sys.hasNavigation();
    dm::Input keys;
    sc.setInput(&keys);
    dm::Event key;
    key.type = dm::EventType::KeyPressed;
    key.key = dm::Key::Escape;
    keys.onEvent(key);
    sc.update(w, 0.016f);
    cv.get<ui::Canvas>().navigation = true;
    evs.clear();
    frame30(sys, w, ui::UiInput{}, t, &evs);
    check(none_before && sys.hasNavigation() && !hasEvent(evs, "OnReanudar"),
          "Escape que abre un menu con navegacion: esa pulsacion no le llega como Cancelar");
    keys.newFrame();
    key.type = dm::EventType::KeyReleased;
    keys.onEvent(key);
    keys.newFrame();
    key.type = dm::EventType::KeyPressed;
    keys.onEvent(key);
    sc.update(w, 0.016f);
    frame30(sys, w, ui::UiInput{}, t, &evs);
    check(hasEvent(evs, "OnReanudar"), "con el menu ya abierto, Escape si es Cancelar (on_cancel del Canvas)");
    sc.setInput(nullptr);

    // Alfa: a un objeto 3D no se le pone un UICanvasGroup (no es de la
    // interfaz); a un Canvas si (desvanece todo lo de dentro).
    ecs::Entity cube = w.create("Cubo");
    ui::TweenSystem tw;
    ui::TweenOptions lin;
    lin.ease = ui::Ease::Linear;
    tw.tween(cube.handle(), ui::TweenTarget::Alpha, core::Vec4{0, 0, 0, 0}, 1.0f, lin);
    tw.tween(cv.handle(), ui::TweenTarget::Alpha, core::Vec4{0, 0, 0, 0}, 1.0f, lin);
    tw.update(w, 0.5f, 0.5f);
    sc.nativeApi().set("groupAlpha", Value(0.5), Value::entity(cube.handle()));
    check(!cube.has<ui::CanvasGroup>() && cv.has<ui::CanvasGroup>() && near(cv.get<ui::CanvasGroup>().alpha, 0.5f),
          "Tween.alpha y Entity.groupAlpha: a un objeto 3D no le ponen un UICanvasGroup (a un Canvas si)");
    tw.killAll(entt::null);

    // kill(id, true) desde su propia funcion: llega al final una vez (era una
    // recursion sin fin).
    int calls = 0;
    ui::TweenId self = 0;
    self = tw.value(0.0f, 10.0f, 1.0f,
                    [&](float v) {
                        ++calls;
                        if (v >= 5.0f && calls < 50) tw.kill(self, true, &w);
                    },
                    lin);
    tw.update(w, 0.6f, 0.6f);
    check(calls == 2 && !tw.exists(self) && tw.count() == 0,
          "Tween.kill(id, true) desde su propia funcion: una vez al final, sin recursion");
    sc.stop();

    // Navegacion: un control con escala 0 (escondido con un tween) no se
    // selecciona, como tampoco recibe el raton: de arriba se salta al de abajo.
    ecs::World nw;
    ui::UiSystem ns;
    float nt = 0.0f;
    ecs::Entity menu = nw.create("Menu");
    menu.add<ui::Canvas>().navigation = true;
    ecs::Entity top = element30(nw, "Arriba", menu, core::Vec2{300, 80}, core::Vec2{0, -150});
    top.add<ui::Button>();
    ecs::Entity hidden = element30(nw, "Escondido", menu, core::Vec2{300, 80}, core::Vec2{0, 0});
    hidden.add<ui::Button>();
    hidden.get<ui::RectTransform>().scale = core::Vec2{0, 0};
    ecs::Entity bottom = element30(nw, "Abajo", menu, core::Vec2{300, 80}, core::Vec2{0, 150});
    bottom.add<ui::Button>();
    frame30(ns, nw, ui::UiInput{}, nt, nullptr);
    const bool picked = ns.select(nw, top.handle());
    ui::UiInput down;
    down.nav_down = true;
    frame30(ns, nw, down, nt, nullptr);
    check(picked && ns.selected() == bottom.handle() && !ns.select(nw, hidden.handle()),
          "navegacion: un control con escala 0 no se selecciona (se salta al siguiente)");

    // Abrir la pausa con un HUD con navegacion ya en pantalla: en el mismo
    // Update el script activa el menu y hace UI.select de su boton (aun sin
    // colocar), y la tecla que lo abrio (Escape) no le llega como Cancelar.
    ecs::World hw;
    ui::UiSystem hs;
    float ht = 0.0f;
    ecs::Entity hud = hw.create("HUD");
    hud.add<ui::Canvas>().navigation = true;
    element30(hw, "Mapa", hud, core::Vec2{100, 100}, core::Vec2{-700, -400}).add<ui::Button>();
    ecs::Entity pause = hw.create("Pausa");
    pause.add<ui::Canvas>().navigation = true;
    pause.add<ui::EventTrigger>().on_cancel = "OnReanudar";
    ecs::Entity resume = element30(hw, "Continuar", pause, core::Vec2{300, 80}, core::Vec2{0, -60});
    resume.add<ui::Button>();
    element30(hw, "Salir", pause, core::Vec2{300, 80}, core::Vec2{0, 60}).add<ui::Button>();
    pause.setActive(false);
    EvList hev;
    frame30(hs, hw, ui::UiInput{}, ht, &hev);
    const bool hud_only = hs.hasNavigation() && hs.selected() == entt::entity{entt::null};
    pause.setActive(true);
    ui::UiNavInput esc;
    esc.cancel = true;
    hs.setNavigationInput(esc);  // el Escape de la fase Input de ese frame
    const bool deferred = hs.select(hw, resume.handle());
    frame30(hs, hw, ui::UiInput{}, ht, &hev);
    check(hud_only && deferred && hs.selected() == resume.handle() && hs.navigationHighlight(),
          "UI.select de un boton cuyo Canvas se acaba de activar: queda seleccionado en el siguiente update");
    check(!hasEvent(hev, "OnReanudar"), "con otro Canvas con navegacion en pantalla, la tecla que abre el menu tampoco le llega");
    hs.setNavigationInput(esc);
    frame30(hs, hw, ui::UiInput{}, ht, &hev);
    check(hasEvent(hev, "OnReanudar"), "y en el frame siguiente Escape ya es Cancelar");
    pause.setActive(false);
    frame30(hs, hw, ui::UiInput{}, ht, nullptr);
    check(!hs.select(hw, resume.handle()), "UI.select de un control escondido (su Canvas inactivo): false");
    // Un panel (no un Canvas) que se abre con Escape dentro del HUD, eligiendo
    // su boton con UI.select en el mismo Update: esa tecla tampoco lo cierra.
    ecs::Entity popup = element30(hw, "Popup", hud, core::Vec2{400, 300}, core::Vec2{0, 0});
    popup.add<ui::EventTrigger>().on_cancel = "OnCerrarPopup";
    ecs::Entity accept = element30(hw, "Aceptar", popup, core::Vec2{200, 60}, core::Vec2{0, 0});
    accept.add<ui::Button>();
    popup.setActive(false);
    frame30(hs, hw, ui::UiInput{}, ht, nullptr);
    popup.setActive(true);
    hs.setNavigationInput(esc);
    const bool popup_deferred = hs.select(hw, accept.handle());
    hev.clear();
    frame30(hs, hw, ui::UiInput{}, ht, &hev);
    check(popup_deferred && hs.selected() == accept.handle() && !hasEvent(hev, "OnCerrarPopup"),
          "un panel que se abre con Escape y UI.select de su boton: esa tecla no lo cierra");
}

int main() {
    std::printf("Anclas\n");
    const ui::UiRect parent{0, 0, 1000, 500};
    ui::RectTransform centered;
    centered.size = core::Vec2{200, 100};
    ui::UiRect r = ui::layoutRect(centered, parent);
    check(near(r.x, 400) && near(r.y, 200) && near(r.w, 200), "centrado en el padre");
    ui::RectTransform stretch;
    stretch.anchor_min = core::Vec2{0, 0};
    stretch.anchor_max = core::Vec2{1, 1};
    stretch.size = core::Vec2{-40, -40};
    r = ui::layoutRect(stretch, parent);
    check(near(r.x, 20) && near(r.w, 960) && near(r.h, 460), "estirado con margen de 20");
    ui::RectTransform corner;
    corner.anchor_min = corner.anchor_max = core::Vec2{1, 0};
    corner.pivot = core::Vec2{1, 0};
    corner.position = core::Vec2{-10, 10};
    corner.size = core::Vec2{100, 50};
    r = ui::layoutRect(corner, parent);
    check(near(r.x, 890) && near(r.y, 10), "anclado arriba a la derecha");

    std::printf("Controles y eventos\n");
    ui::registerUiComponents();
    scripting::registerScriptComponents();
    ecs::World world;
    ecs::Entity canvas = world.create("Canvas");
    canvas.add<ui::Canvas>().reference = core::Vec2{1920, 1080};
    ecs::Entity menu = world.create("Menu");
    ecs::Entity button = world.create("Jugar", canvas);
    button.add<ui::RectTransform>().size = core::Vec2{400, 100};
    ui::Button& b = button.add<ui::Button>();
    b.target = menu.uuid();
    b.on_click = "OnJugar";
    ecs::Entity slider = world.create("Volumen", canvas);
    ui::RectTransform& srt = slider.add<ui::RectTransform>();
    srt.size = core::Vec2{400, 40};
    srt.position = core::Vec2{0, 200};
    ui::Slider& s = slider.add<ui::Slider>();
    s.target = menu.uuid();
    s.on_change = "OnVolumen";
    ecs::Entity field = world.create("Nombre", canvas);
    ui::RectTransform& frt = field.add<ui::RectTransform>();
    frt.size = core::Vec2{400, 60};
    frt.position = core::Vec2{0, -200};
    ui::InputField& f = field.add<ui::InputField>();
    f.target = menu.uuid();
    f.on_submit = "OnEnviar";
    ecs::Entity toggle = world.create("Musica", canvas);
    ui::RectTransform& trt = toggle.add<ui::RectTransform>();
    trt.size = core::Vec2{100, 100};
    trt.position = core::Vec2{600, 0};
    ui::Toggle& tg = toggle.add<ui::Toggle>();
    tg.on_change = "OnMusica";  // sin destino: a su propio objeto

    scripting::ScriptSystem scripts;
    std::vector<Message> messages;
    scripts.setMessageListener([&](ecs::Entity target, const std::string& method, const std::string& arg) {
        messages.push_back(Message{target, method, nlohmann::json::parse(arg, nullptr, false)});
    });
    scripts.start(world);
    ui::UiSystem system;
    const auto dispatch = [&] {
        for (const ui::UiEvent& e : system.takeEvents()) {
            if (e.kind == ui::UiEvent::Kind::Click) scripts.callMethod(e.target, e.method, e.source);
            if (e.kind == ui::UiEvent::Kind::Number) scripts.callMethod(e.target, e.method, e.number);
            if (e.kind == ui::UiEvent::Kind::Text) scripts.callMethod(e.target, e.method, e.text);
            if (e.kind == ui::UiEvent::Kind::Bool) scripts.callMethod(e.target, e.method, e.flag);
        }
    };
    // El ultimo mensaje si es `method` para `target`.
    const auto last = [&](ecs::Entity target, const char* method) -> const Message* {
        if (messages.empty() || messages.back().target != target || messages.back().method != method) return nullptr;
        return &messages.back();
    };
    // Vista a la mitad de la referencia: todo escala 0.5.
    ui::UiInput in;
    system.update(world, 960, 540, in, true, 0.0f);
    ui::UiRect br;
    check(system.rectOf(button.handle(), br) && near(br.w, 200) && near(br.x, 380), "escala con la pantalla (960x540)");
    in.mouse_x = 480; in.mouse_y = 270; in.mouse_pressed = true; in.mouse_down = true;
    system.update(world, 960, 540, in, true, 0.0f);
    in.mouse_pressed = false; in.mouse_down = false; in.mouse_released = true;
    system.update(world, 960, 540, in, true, 0.0f);
    dispatch();
    const std::uint64_t button_id = static_cast<std::uint64_t>(entt::to_integral(button.handle())) + 1;
    const Message* m = last(menu, "OnJugar");
    check(m != nullptr && m->arg == nlohmann::json{{"$e", button_id}}, "clic en el boton: OnJugar(boton) al Menu");
    // Slider: arrastrar al 75 %.
    ui::UiRect sr;
    system.rectOf(slider.handle(), sr);
    in = ui::UiInput{};
    in.mouse_x = sr.x + sr.w * 0.75f; in.mouse_y = sr.y + sr.h * 0.5f; in.mouse_pressed = true; in.mouse_down = true;
    system.update(world, 960, 540, in, true, 0.0f);
    dispatch();
    m = last(menu, "OnVolumen");
    check(near(s.value, 0.75f) && m != nullptr && m->arg.is_number() && near(m->arg.get<float>(), 0.75f),
          "slider: valor y OnVolumen(valor)");
    // Campo de texto: clic, escribir, Enter.
    ui::UiRect fr;
    system.rectOf(field.handle(), fr);
    in = ui::UiInput{};
    in.mouse_x = fr.x + 5; in.mouse_y = fr.y + 5; in.mouse_pressed = true; in.mouse_released = true;
    system.update(world, 960, 540, in, true, 0.0f);
    in = ui::UiInput{};
    in.typed = "Hola";
    system.update(world, 960, 540, in, true, 0.0f);
    in = ui::UiInput{};
    in.enter = true;
    system.update(world, 960, 540, in, true, 0.0f);
    dispatch();
    m = last(menu, "OnEnviar");
    check(f.text == "Hola" && m != nullptr && m->arg == "Hola", "campo de texto: escribir y OnEnviar(texto)");
    // Casilla sin destino: el mensaje va a su propio objeto.
    ui::UiRect tr;
    system.rectOf(toggle.handle(), tr);
    in = ui::UiInput{};
    in.mouse_x = tr.x + tr.w * 0.5f; in.mouse_y = tr.y + tr.h * 0.5f; in.mouse_pressed = true; in.mouse_down = true;
    system.update(world, 960, 540, in, true, 0.0f);
    in.mouse_pressed = false; in.mouse_down = false; in.mouse_released = true;
    system.update(world, 960, 540, in, true, 0.0f);
    dispatch();
    m = last(toggle, "OnMusica");
    check(tg.on && m != nullptr && m->arg == true, "casilla: OnMusica(true) a su objeto");
    // Un objeto que ya no existe no recibe nada.
    const std::size_t before = messages.size();
    scripts.callMethod(ecs::Entity{}, "OnNada", 1.0f);
    check(messages.size() == before, "callMethod sin objeto no envia nada");

    std::printf("API de la interfaz\n");
    scripting::api::NativeApi& api = scripts.nativeApi();
    for (const char* name : {"Entity:text", "Entity:value", "Entity:interactable", "Entity:color", "Entity:texture",
                             "Entity:alpha", "Entity:uiPosition", "Entity:uiSize"}) {
        const scripting::api::Entry* e = api.find(name);
        if (e == nullptr || e->kind != scripting::api::Entry::Kind::Property || !e->assign) {
            std::printf("  (falta %s)\n", name);
            check(false, "propiedad de la interfaz registrada");
        }
    }
    const Value vslider = Value::entity(slider.handle());
    api.set("Entity:value", Value(0.2), vslider);
    check(near(s.value, 0.2f) && near(static_cast<float>(api.get("Entity:value", vslider).asNumber()), 0.2f),
          "Entity:value del slider");
    api.set("value", Value(0), Value::entity(toggle.handle()));
    check(!tg.on, "Entity:value de la casilla");
    api.set("text", Value("Ana"), Value::entity(field.handle()));
    check(f.text == "Ana" && api.get("text", Value::entity(field.handle())).asString() == "Ana", "Entity:text del campo");
    api.set("interactable", Value(false), Value::entity(button.handle()));
    check(!b.interactable && !api.get("interactable", Value::entity(button.handle())).truthy(), "Entity:interactable del boton");
    api.set("uiPosition", Value(core::Vec3{50, 60, 0}), Value::entity(button.handle()));
    check(near(button.get<ui::RectTransform>().position.x, 50) && near(button.get<ui::RectTransform>().position.y, 60),
          "Entity:uiPosition");
    // Un boton que no responde no envia el clic.
    messages.clear();
    system.update(world, 960, 540, ui::UiInput{}, true, 0.0f);
    system.rectOf(button.handle(), br);
    in = ui::UiInput{};
    in.mouse_x = br.x + br.w * 0.5f; in.mouse_y = br.y + br.h * 0.5f; in.mouse_pressed = true; in.mouse_down = true;
    system.update(world, 960, 540, in, true, 0.0f);
    in.mouse_pressed = false; in.mouse_down = false; in.mouse_released = true;
    system.update(world, 960, 540, in, true, 0.0f);
    dispatch();
    check(messages.empty(), "interactable = false: sin OnJugar");
    // Por el puente de los scripts de C++ (el mismo JSON que el SDK).
    const nlohmann::json request = {{"op", "get"},
                                    {"self", {{"$e", static_cast<std::uint64_t>(entt::to_integral(field.handle())) + 1}}},
                                    {"key", "text"}};
    const nlohmann::json reply = nlohmann::json::parse(scripts.bridgeCall(request.dump()));
    check(reply["ok"] == true && reply["result"] == "Ana", "puente: Entity:text");

    // Llamada a una funcion de la API por el puente (lo que hace el SDK).
    const auto bridge = [&](const nlohmann::json& req) { return nlohmann::json::parse(scripts.bridgeCall(req.dump())); };
    const auto apiCall = [&](const char* fn, nlohmann::json args = nlohmann::json::array()) {
        return bridge({{"op", "call"}, {"fn", fn}, {"args", args}});
    };

    std::printf("P1: el clic sobre la interfaz no llega al juego\n");
    scripts.setUi(&system);
    {
        // Raton sobre el boton (ya responde otra vez).
        b.interactable = true;
        system.rectOf(button.handle(), br);
        in = ui::UiInput{};
        in.mouse_x = br.x + br.w * 0.5f; in.mouse_y = br.y + br.h * 0.5f;
        system.update(world, 960, 540, in, true, 0.0f);
        check(system.pointerOverUi() && apiCall("UI.pointerOverUi")["result"] == true, "UI.pointerOverUi sobre el boton");
        dm::Input window;
        dm::Event ev;
        ev.type = dm::EventType::MouseButtonPressed;
        ev.button = dm::MouseButton::Left;
        window.onEvent(ev);
        ev.type = dm::EventType::MouseScrolled;
        ev.scrollY = 1.0f;
        window.onEvent(ev);
        dm::Input game = window;
        system.filterGameInput(game);
        check(window.isMouseButtonPressed(dm::MouseButton::Left) && !game.isMouseButtonPressed(dm::MouseButton::Left) &&
                  !game.isMouseButtonDown(dm::MouseButton::Left) && game.scrollY() == 0.0f,
              "pulsar sobre la UI: ni pulsado, ni mantenido, ni rueda para el juego");
        // Mantenido y soltado fuera de la UI: sigue siendo de la interfaz.
        window.newFrame();
        in.mouse_x = 2.0f; in.mouse_y = 2.0f;
        system.update(world, 960, 540, in, true, 0.0f);
        game = window;
        system.filterGameInput(game);
        check(!system.pointerOverUi() && window.isMouseButtonDown(dm::MouseButton::Left) && !game.isMouseButtonDown(dm::MouseButton::Left),
              "el boton sigue siendo de la UI aunque el raton salga");
        window.newFrame();
        ev.type = dm::EventType::MouseButtonReleased;
        ev.button = dm::MouseButton::Left;
        window.onEvent(ev);
        game = window;
        system.filterGameInput(game);
        check(!game.isMouseButtonReleased(dm::MouseButton::Left), "el soltar tampoco llega al juego");
        // Pulsar fuera: es del juego.
        window.newFrame();
        ev.type = dm::EventType::MouseButtonPressed;
        ev.button = dm::MouseButton::Right;
        window.onEvent(ev);
        game = window;
        system.filterGameInput(game);
        check(game.isMouseButtonPressed(dm::MouseButton::Right) && apiCall("UI.pointerOverUi")["result"] == false,
              "pulsar fuera de la UI llega al juego");
        // Una imagen con raycast_target = false (o transparente) no tapa.
        ecs::Entity deco = world.create("Brujula", canvas);
        deco.add<ui::RectTransform>().size = core::Vec2{1920, 1080};
        deco.add<ui::Image>().raycast_target = false;
        system.update(world, 960, 540, in, true, 0.0f);
        check(!system.pointerOverUi(), "imagen con raycast_target = false: no tapa");
        deco.get<ui::Image>().raycast_target = true;
        system.update(world, 960, 540, in, true, 0.0f);
        check(system.pointerOverUi(), "imagen a pantalla completa (raycast_target): tapa");
        deco.get<ui::Image>().alpha = 0.0f;
        system.update(world, 960, 540, in, true, 0.0f);
        check(!system.pointerOverUi(), "imagen transparente: no tapa");
        world.destroy(deco);
        check(apiCall("UI.isTyping")["result"] == false, "UI.isTyping");
    }

    std::printf("P2: eventos del puntero (UIEventTrigger) y uiScreenRect\n");
    {
        system.takeEvents();
        const auto makeSlot = [&](const char* name, core::Vec2 pos) {
            ecs::Entity slot = world.create(name, canvas);
            ui::RectTransform& rt = slot.add<ui::RectTransform>();
            rt.size = core::Vec2{100, 100};
            rt.position = pos;
            slot.add<ui::Image>();
            ui::EventTrigger& t = slot.add<ui::EventTrigger>();
            t.on_hover = "OnEntrar";
            t.on_exit = "OnSalir";
            t.on_right_click = "OnMenu";
            t.on_double_click = "OnDoble";
            t.on_drag_begin = "OnArrastrar";
            t.on_drag = "OnMoviendo";
            t.on_drag_end = "OnFin";
            t.on_drop = "OnSoltar";
            return slot;
        };
        ecs::Entity slot1 = makeSlot("Casilla1", core::Vec2{-600, 0});
        ecs::Entity slot2 = makeSlot("Casilla2", core::Vec2{-600, 300});
        // El icono (hijo, encima) cuenta como la casilla.
        ecs::Entity icon = world.create("Icono", slot1);
        icon.add<ui::RectTransform>().size = core::Vec2{80, 80};
        icon.add<ui::Image>();
        in = ui::UiInput{};
        system.update(world, 960, 540, in, true, 0.0f);
        ui::UiRect r1, r2;
        check(system.rectOf(slot1.handle(), r1) && system.rectOf(slot2.handle(), r2) && near(r1.w, 50.0f) && near(r1.x, 155.0f),
              "rectangulo de las casillas");
        std::vector<ui::UiEvent> evs;
        const auto step = [&](const ui::UiInput& input) {
            system.update(world, 960, 540, input, true, 0.0f);
            for (ui::UiEvent& e : system.takeEvents()) evs.push_back(std::move(e));
        };
        const auto has = [&](const char* method, ecs::Entity source, ecs::Entity other = {}) {
            for (const ui::UiEvent& e : evs) {
                if (e.kind == ui::UiEvent::Kind::Pointer && e.method == method && e.source == source && e.target == source &&
                    e.other == other) {
                    return true;
                }
            }
            return false;
        };
        const float cx1 = r1.x + r1.w * 0.5f, cy1 = r1.y + r1.h * 0.5f;
        in = ui::UiInput{};
        in.mouse_x = cx1; in.mouse_y = cy1;  // sobre el icono
        step(in);
        check(has("OnEntrar", slot1) && system.pointerOverUi(), "on_hover al entrar (el icono cuenta como la casilla)");
        in.mouse_x = 2.0f; in.mouse_y = 2.0f;
        step(in);
        check(has("OnSalir", slot1), "on_exit al salir");
        evs.clear();
        in.mouse_x = cx1; in.mouse_y = cy1;
        in.right_pressed = true; in.right_down = true;
        step(in);
        in.right_pressed = false; in.right_down = false; in.right_released = true;
        step(in);
        bool right_button = false;
        for (const ui::UiEvent& e : evs) right_button = right_button || (e.method == "OnMenu" && e.button == 1);
        check(has("OnMenu", slot1) && right_button, "on_right_click (button = 1)");
        in = ui::UiInput{};
        in.mouse_x = cx1; in.mouse_y = cy1;
        in.mouse_pressed = true; in.mouse_down = true; in.double_click = true;
        step(in);
        in.mouse_pressed = false; in.double_click = false; in.mouse_down = false; in.mouse_released = true;
        step(in);
        check(has("OnDoble", slot1) && !has("OnArrastrar", slot1), "on_double_click (y un clic no arrastra)");
        // Arrastrar la casilla 1 y soltarla en la 2.
        evs.clear();
        in = ui::UiInput{};
        in.mouse_x = cx1; in.mouse_y = cy1; in.mouse_pressed = true; in.mouse_down = true;
        step(in);
        in.mouse_pressed = false;
        in.mouse_y = cy1 + 3.0f;  // menos que el umbral (6 px)
        step(in);
        check(!has("OnArrastrar", slot1) && system.draggedElement() == entt::entity{entt::null}, "por debajo del umbral no arrastra");
        in.mouse_y = cy1 + 20.0f;
        step(in);
        check(has("OnArrastrar", slot1) && system.draggedElement() == slot1.handle() &&
                  apiCall("UI.draggedElement")["result"] == nlohmann::json{{"$e", static_cast<std::uint64_t>(entt::to_integral(slot1.handle())) + 1}},
              "on_drag_begin y UI.draggedElement");
        in.mouse_y = r2.y + r2.h * 0.5f;
        step(in);
        check(has("OnMoviendo", slot1), "on_drag mientras se mueve");
        in.mouse_down = false; in.mouse_released = true;
        step(in);
        check(has("OnSoltar", slot2, slot1) && has("OnFin", slot1, slot2) && system.draggedElement() == entt::entity{entt::null},
              "on_drop en la casilla 2 (other = la 1) y on_drag_end (other = la 2)");
        // Soltar donde no hay nada: on_drag_end sin other.
        evs.clear();
        in = ui::UiInput{};
        in.mouse_x = cx1; in.mouse_y = cy1; in.mouse_pressed = true; in.mouse_down = true;
        step(in);
        in.mouse_pressed = false; in.mouse_x = 900.0f; in.mouse_y = 10.0f;
        step(in);
        in.mouse_down = false; in.mouse_released = true;
        step(in);
        check(has("OnFin", slot1) && !has("OnSoltar", slot2, slot1), "soltar fuera: on_drag_end sin other");
        // A los scripts (como el juego): Visual Scripts con la entidad.
        messages.clear();
        for (const ui::UiEvent& e : evs) {
            if (e.kind == ui::UiEvent::Kind::Pointer) scripts.callMethod(e.target, e.method, e.source);
        }
        check(!messages.empty() && messages.back().method == "OnFin", "callMethod de los eventos del puntero");
        // Entity:uiScreenRect por el puente.
        const nlohmann::json rect = bridge({{"op", "call"},
                                            {"fn", "uiScreenRect"},
                                            {"self", {{"$e", static_cast<std::uint64_t>(entt::to_integral(slot2.handle())) + 1}}},
                                            {"args", nlohmann::json::array()}})["result"];
        check(rect.is_object() && near(rect["x"].get<float>(), r2.x) && near(rect["width"].get<float>(), 50.0f) &&
                  near(rect["height"].get<float>(), 50.0f),
              "Entity:uiScreenRect");
        world.destroy(slot1);
        world.destroy(slot2);
        system.update(world, 960, 540, ui::UiInput{}, true, 0.0f);
        system.takeEvents();
    }

    std::printf("P3: campo de texto con cursor, seleccion, portapapeles y max_length en caracteres\n");
    {
        const nlohmann::json field_id = {{"$e", static_cast<std::uint64_t>(entt::to_integral(field.handle())) + 1}};
        f.text.clear();
        f.on_change.clear();
        f.max_length = 3;
        check(apiCall("UI.focus", nlohmann::json::array({field_id}))["result"] == true && system.typing(), "UI.focus da el foco");
        std::string clipboard;
        const auto key = [&](auto setup) {
            ui::UiInput k;
            k.set_clipboard = [&](const std::string& t) { clipboard = t; };
            setup(k);
            system.update(world, 960, 540, k, true, 0.0f);
            dispatch();
        };
        messages.clear();
        key([](ui::UiInput& k) { k.enter = true; });  // el Enter que dio el foco no envia
        check(system.typing() && messages.empty(), "el Enter del mismo frame que UI.focus no envia");
        key([](ui::UiInput& k) { k.typed = "a\xC3\xB1oX"; });  // "anoX" con enye: 5 bytes, 4 caracteres
        check(f.text == "a\xC3\xB1o", "max_length = 3 caracteres (la enye cuenta 1, no 2)");
        f.max_length = 0;
        key([](ui::UiInput& k) { k.key_left = true; });
        key([](ui::UiInput& k) { k.key_left = true; });
        check(f.caret == 1, "flechas: el cursor salta la enye entera");
        key([](ui::UiInput& k) { k.typed = "-"; });
        check(f.text == "a-\xC3\xB1o" && f.caret == 2, "escribir en medio");
        key([](ui::UiInput& k) { k.key_home = true; });
        key([](ui::UiInput& k) { k.key_right = true; k.shift = true; });
        key([](ui::UiInput& k) { k.key_right = true; k.shift = true; });
        key([](ui::UiInput& k) { k.copy = true; });
        check(clipboard == "a-" && f.anchor == 0 && f.caret == 2, "Mayus+flechas seleccionan y Ctrl+C copia");
        key([](ui::UiInput& k) { k.paste = true; k.clipboard = "X\nY"; });
        check(f.text == "X Y\xC3\xB1o", "Ctrl+V reemplaza la seleccion (saltos de linea = espacio)");
        key([](ui::UiInput& k) { k.backspace = true; });
        key([](ui::UiInput& k) { k.key_delete = true; });
        check(f.text == "X o", "retroceso y suprimir borran un caracter entero");
        key([](ui::UiInput& k) { k.select_all = true; });
        key([](ui::UiInput& k) { k.cut = true; });
        check(f.text.empty() && clipboard == "X o", "Ctrl+A y Ctrl+X");
        f.password = true;
        key([](ui::UiInput& k) { k.typed = "clave"; });
        clipboard.clear();
        key([](ui::UiInput& k) { k.select_all = true; });
        key([](ui::UiInput& k) { k.copy = true; });
        check(clipboard.empty(), "contrasena: no se copia");
        f.password = false;
        // Clic dentro: el cursor donde cae (sin fuente: medio tamano por letra).
        system.rectOf(field.handle(), fr);
        const float letter = 0.5f * f.font_size * 0.5f;  // escala 0.5
        in = ui::UiInput{};
        in.mouse_x = fr.x + 5.0f + letter * 2.0f + 1.0f; in.mouse_y = fr.y + fr.h * 0.5f;
        in.mouse_pressed = true; in.mouse_down = true;
        system.update(world, 960, 540, in, true, 0.0f);
        in.mouse_pressed = false; in.mouse_x += letter * 2.0f;  // arrastrar: selecciona
        system.update(world, 960, 540, in, true, 0.0f);
        check(f.anchor == 2 && f.caret == 4, "clic coloca el cursor y arrastrar selecciona");
        messages.clear();
        key([](ui::UiInput& k) { k.enter = true; });
        check(!system.typing() && last(menu, "OnEnviar") != nullptr && last(menu, "OnEnviar")->arg == "clave",
              "Enter envia y quita el foco");
        // La lista de dibujo: texto, seleccion recortados al campo.
        apiCall("UI.focus", nlohmann::json::array({field_id}));
        system.update(world, 960, 540, ui::UiInput{}, true, 0.25f);
        bool clipped_text = false, caret_rect = false;
        for (const ui::UiDrawCommand& c : system.drawList()) {
            if (c.entity != field.handle()) continue;
            if (c.type == ui::UiDrawCommand::Type::Text && c.text == "clave" && c.clipped) clipped_text = true;
            if (c.type == ui::UiDrawCommand::Type::Rect && c.rect.w < 2.0f) caret_rect = true;
        }
        check(clipped_text && caret_rect, "dibujo: texto recortado y cursor");
        apiCall("UI.focus", nlohmann::json::array({nullptr}));
        check(!system.typing(), "UI.focus(nil) quita el foco");
    }

    std::printf("P5: solo los Canvas (vista de EnTT), con el mismo orden que antes\n");
    {
        ecs::World w2;
        ui::UiSystem ui2;
        // Mucho mundo sin interfaz y tres Canvas raiz (uno dentro de un objeto).
        for (int i = 0; i < 2000; ++i) w2.create("Roca");
        const auto makeCanvas = [&](const char* name, int order, ecs::Entity parent) {
            ecs::Entity c = w2.create(name, parent);
            c.add<ui::Canvas>().sort_order = order;
            ecs::Entity img = w2.create("Imagen", c);
            img.add<ui::RectTransform>().size = core::Vec2{400, 400};
            img.add<ui::Image>();
            return img;
        };
        ecs::Entity holder = w2.create("Ventanas");
        ecs::Entity a = makeCanvas("A", 0, ecs::Entity{});
        ecs::Entity b = makeCanvas("B", 0, holder);
        ecs::Entity c = makeCanvas("C", -5, ecs::Entity{});
        // Un Canvas dentro de otro no es raiz (se pinta con su padre).
        ecs::Entity nested = w2.create("Anidado", a.parent());
        nested.add<ui::Canvas>();
        nested.add<ui::RectTransform>().size = core::Vec2{0, 0};  // (se coloca como un elemento de A)
        ui2.update(w2, 1920, 1080, ui::UiInput{}, false, 0.0f);
        // Recorrido de la Jerarquia: Ventanas > B, luego A: A encima.
        check(ui2.pick(960, 540) == a.handle(), "empate de sort_order: gana el ultimo de la Jerarquia");
        holder.setSiblingIndex(5000);
        ui2.update(w2, 1920, 1080, ui::UiInput{}, false, 0.0f);
        check(ui2.pick(960, 540) == b.handle(), "al mover Ventanas al final de la Jerarquia, gana B");
        c.parent().get<ui::Canvas>().sort_order = 10;
        ui2.update(w2, 1920, 1080, ui::UiInput{}, false, 0.0f);
        check(ui2.pick(960, 540) == c.handle(), "sort_order mayor, encima");
        c.parent().setActive(false);
        ui2.update(w2, 1920, 1080, ui::UiInput{}, false, 0.0f);
        ui::UiRect tmp;
        check(ui2.pick(960, 540) == b.handle() && !ui2.rectOf(c.handle(), tmp), "un Canvas inactivo no se pinta");
    }

    std::printf("P7: UIImage con uv_rect (atlas) y 9-slice; escenas viejas igual\n");
    {
        ecs::Entity icon = world.create("Icono", canvas);
        icon.add<ui::RectTransform>().size = core::Vec2{64, 64};
        ui::Image& img = icon.add<ui::Image>();
        img.texture = "UI/iconos.png";
        system.update(world, 960, 540, ui::UiInput{}, true, 0.0f);
        const auto command = [&]() -> const ui::UiDrawCommand* {
            for (const ui::UiDrawCommand& c : system.drawList()) {
                if (c.entity == icon.handle() && c.type == ui::UiDrawCommand::Type::Image) return &c;
            }
            return nullptr;
        };
        const ui::UiDrawCommand* c0 = command();
        check(c0 != nullptr && c0->uv0.x == 0.0f && c0->uv1.x == 1.0f && c0->uv1.y == 1.0f && c0->slice.x == 0.0f,
              "por defecto: toda la imagen, sin 9-slice");
        // Atlas de 4x4 iconos: el (2, 1) por la API.
        const nlohmann::json icon_id = {{"$e", static_cast<std::uint64_t>(entt::to_integral(icon.handle())) + 1}};
        bridge({{"op", "call"}, {"fn", "setUvRect"}, {"self", icon_id}, {"args", {0.5, 0.25, 0.25, 0.25}}});
        img.slice_left_top = core::Vec2{12, 10};
        img.slice_right_bottom = core::Vec2{12, 14};
        img.slice_scale = 2.0f;
        system.update(world, 960, 540, ui::UiInput{}, true, 0.0f);
        const ui::UiDrawCommand* c1 = command();
        check(c1 != nullptr && near(c1->uv0.x, 0.5f) && near(c1->uv0.y, 0.25f) && near(c1->uv1.x, 0.75f) && near(c1->uv1.y, 0.5f),
              "Entity:setUvRect -> uv de la lista de dibujo");
        check(c1 != nullptr && near(c1->slice.x, 12.0f) && near(c1->slice.w, 14.0f) && near(c1->slice_scale, 1.0f) && c1->slice_fill,
              "9-slice: bordes en pixeles y escala (2 x 0,5 del Canvas)");
        const nlohmann::json uv = bridge({{"op", "call"}, {"fn", "uvRect"}, {"self", icon_id}, {"args", nlohmann::json::array()}})["result"];
        check(uv.is_object() && near(uv["x"].get<float>(), 0.5f) && near(uv["width"].get<float>(), 0.25f), "Entity:uvRect");
        // Guardar y volver a leer: los campos nuevos se conservan.
        const std::string saved = ecs::serializeWorld(world);
        ecs::World copy;
        check(ecs::deserializeWorld(copy, saved), "(serializar el mundo)");
        const ecs::Entity icon_copy = copy.find(icon.uuid());
        const ui::Image* ic = icon_copy.valid() ? icon_copy.tryGet<ui::Image>() : nullptr;
        check(ic != nullptr && near(ic->uv_rect_pos.x, 0.5f) && near(ic->uv_rect_size.y, 0.25f) && near(ic->slice_left_top.y, 10.0f) &&
                  near(ic->slice_scale, 2.0f) && ic->raycast_target,
              "los campos nuevos se guardan y se leen");
        // Un UIImage de antes (sin los campos nuevos) se lee con los valores por defecto.
        ecs::Entity old = world.create("Viejo", canvas);
        check(ecs::componentFromJson(world, old, "UIImage", R"({"texture": "UI/marco.png", "alpha": 0.5, "corner_radius": 4})"),
              "(UIImage de una escena vieja)");
        const ui::Image& oi = old.get<ui::Image>();
        check(oi.texture == "UI/marco.png" && oi.uv_rect_pos.x == 0.0f && oi.uv_rect_size.x == 1.0f && oi.uv_rect_size.y == 1.0f &&
                  oi.slice_left_top.x == 0.0f && oi.slice_right_bottom.y == 0.0f && oi.slice_scale == 1.0f && oi.raycast_target &&
                  oi.slice_fill_center,
              "UIImage viejo: uv_rect, 9-slice y raycast_target por defecto (se ve igual)");
        check(ecs::componentFromJson(world, old, "UIEventTrigger", "{}") && old.get<ui::EventTrigger>().on_drop.empty() &&
                  near(old.get<ui::EventTrigger>().drag_threshold, 6.0f),
              "UIEventTrigger se crea desde JSON (MCP set_component)");
        world.destroy(old);
        world.destroy(icon);
    }

    std::printf("P8: escalado del Canvas (ajuste a la pantalla) y anclas dentro de la pantalla\n");
    {
        // Escala por modo (referencia 1920x1080).
        ui::Canvas cv;
        check(cv.match_mode == ui::ScreenMatchMode::Expand, "por defecto: Expandir (la referencia cabe entera)");
        check(near(ui::canvasScale(cv, 1920, 1080), 1.0f) && near(ui::canvasScale(cv, 960, 540), 0.5f) &&
                  near(ui::canvasScale(cv, 3840, 2160), 2.0f),
              "16:9: igual en todos los modos");
        check(near(ui::canvasScale(cv, 1280, 1024), 1280.0f / 1920.0f) && near(ui::canvasScale(cv, 2560, 1080), 1.0f) &&
                  near(ui::canvasScale(cv, 1080, 1920), 1080.0f / 1920.0f),
              "Expandir: el lado que menos cabe (5:4, 21:9, vertical)");
        cv.match_mode = ui::ScreenMatchMode::Shrink;
        check(near(ui::canvasScale(cv, 2560, 1080), 2560.0f / 1920.0f) && near(ui::canvasScale(cv, 1280, 1024), 1024.0f / 1080.0f),
              "Encoger: el lado que mas cabe");
        cv.match_mode = ui::ScreenMatchMode::MatchWidthOrHeight;
        cv.match = 0.0f;
        check(near(ui::canvasScale(cv, 1280, 1024), 1280.0f / 1920.0f), "Ajustar a ancho (match 0)");
        cv.match = 1.0f;
        check(near(ui::canvasScale(cv, 1280, 1024), 1024.0f / 1080.0f), "Ajustar a alto (match 1)");
        cv.match = 0.5f;
        check(near(ui::canvasScale(cv, 1280, 1024), std::sqrt((1280.0f / 1920.0f) * (1024.0f / 1080.0f))),
              "Ajustar a ancho o alto (match 0,5): media logaritmica");
        cv.scale_mode = ui::ScaleMode::ConstantPixelSize;
        check(near(ui::canvasScale(cv, 1280, 1024), 1.0f), "Pixeles constantes: escala 1");
        ui::Canvas bad;
        bad.reference = core::Vec2{0, 0};
        check(near(ui::canvasScale(bad, 1280, 720), 1.0f) && near(ui::canvasScale(ui::Canvas{}, 0, 0), 1.0f),
              "referencia o vista vacia: escala 1 (sin dividir por cero)");

        // Pivote y anclas estiradas.
        const ui::UiRect view{0, 0, 1000, 600};
        ui::RectTransform pv;
        pv.size = core::Vec2{100, 50};
        pv.pivot = core::Vec2{0, 1};  // abajo a la izquierda en el centro
        ui::UiRect pr = ui::layoutRect(pv, view);
        check(near(pr.x, 500) && near(pr.y, 250), "pivote (0, 1): la esquina de abajo a la izquierda en el ancla");
        ui::RectTransform top;
        top.anchor_min = core::Vec2{0, 0};
        top.anchor_max = core::Vec2{1, 0};
        top.pivot = core::Vec2{0.5f, 1};
        top.position = core::Vec2{0, 50};
        top.size = core::Vec2{-20, 40};
        pr = ui::layoutRect(top, view);
        check(near(pr.x, 10) && near(pr.w, 980) && near(pr.y, 10) && near(pr.h, 40), "barra estirada arriba con margen y pivote");
        ui::RectTransform br4;
        br4.anchor_min = br4.anchor_max = br4.pivot = core::Vec2{1, 1};
        br4.position = core::Vec2{-12, -12};
        br4.size = core::Vec2{62, 32};
        pr = ui::layoutRect(br4, view);
        check(near(pr.x + pr.w, 988) && near(pr.y + pr.h, 588), "anclado abajo a la derecha (pivote = ancla)");

        // La interfaz de un juego hecho a 1920x1080 (como Overthrow Arena):
        // esquinas, panel lateral alto, caja 1920x1080 centrada y una barra
        // estirada; nada se sale de la vista a ninguna resolucion.
        ecs::World w3;
        ui::UiSystem ui3;
        ecs::Entity c3 = w3.create("UI");
        c3.add<ui::Canvas>();
        const auto anchored = [&](ecs::Entity parent, float ax, float ay, float x, float y, float wd, float ht) {
            ecs::Entity e = w3.create("E", parent);
            ui::RectTransform& rt = e.add<ui::RectTransform>();
            rt.anchor_min = rt.anchor_max = rt.pivot = core::Vec2{ax, ay};
            rt.position = core::Vec2{x, y};
            rt.size = core::Vec2{wd, ht};
            e.add<ui::Image>();
            return e;
        };
        std::vector<ecs::Entity> items;
        items.push_back(anchored(c3, 0, 0, 20, 20, 300, 80));      // arriba a la izquierda
        items.push_back(anchored(c3, 1, 0, -40, 26, 560, 60));     // arriba a la derecha
        items.push_back(anchored(c3, 1, 0, -40, 126, 560, 900));   // panel lateral (baja hasta 1026)
        items.push_back(anchored(c3, 0, 1, 16, -16, 256, 256));    // minimapa
        items.push_back(anchored(c3, 1, 1, -14, -130, 600, 700));  // tienda
        items.push_back(anchored(c3, 0.5f, 1, 0, 0, 497, 110));    // consola abajo en el centro
        ecs::Entity screen = anchored(c3, 0.5f, 0.5f, 0, 0, 1920, 1080);
        items.push_back(screen);
        // Hijos de la caja 1920x1080 colocados por su esquina (ui::node).
        const auto node = [&](float x, float y, float wd, float ht) {
            ecs::Entity e = w3.create("N", screen);
            ui::RectTransform& rt = e.add<ui::RectTransform>();
            rt.anchor_min = rt.anchor_max = rt.pivot = core::Vec2{0, 0};
            rt.position = core::Vec2{x, y};
            rt.size = core::Vec2{wd, ht};
            e.add<ui::Image>();
            return e;
        };
        items.push_back(node(0, 0, 40, 40));
        items.push_back(node(1880, 1040, 40, 40));
        items.push_back(node(1500, 20, 400, 60));
        ecs::Entity bar = w3.create("Barra", c3);
        ui::RectTransform& brt = bar.add<ui::RectTransform>();
        brt.anchor_min = core::Vec2{0, 1};
        brt.anchor_max = core::Vec2{1, 1};
        brt.pivot = core::Vec2{0.5f, 1};
        brt.size = core::Vec2{-40, 30};
        brt.position = core::Vec2{0, -10};
        bar.add<ui::Image>();
        items.push_back(bar);
        struct Res {
            float w, h;
        };
        // 16:9, 16:10, 4:3, 5:4, 21:9, 32:9, vertical y vistas Juego del editor acopladas.
        const Res sizes[] = {{1920, 1080}, {1280, 720}, {1920, 1200}, {1024, 768}, {1280, 1024}, {2560, 1080}, {3440, 1440},
                             {5120, 1440}, {1080, 1920}, {800, 600},   {937, 611},   {1366, 768},  {612, 937},   {320, 180}};
        bool all_inside = true;
        for (const Res& rs : sizes) {
            ui3.update(w3, rs.w, rs.h, ui::UiInput{}, false, 0.0f);
            for (const ecs::Entity& e : items) {
                ui::UiRect q;
                const bool ok = ui3.rectOf(e.handle(), q) && q.x >= -0.01f && q.y >= -0.01f && q.x + q.w <= rs.w + 0.01f &&
                                q.y + q.h <= rs.h + 0.01f;
                if (!ok) {
                    std::printf("    se sale a %.0fx%.0f: (%.1f, %.1f, %.1f, %.1f)\n", rs.w, rs.h, q.x, q.y, q.w, q.h);
                    all_inside = false;
                }
            }
        }
        check(all_inside, "Expandir: nada anclado se sale a 14 resoluciones y proporciones");
        // La barra estirada ocupa todo el ancho menos el margen (escalado).
        ui3.update(w3, 2560, 1080, ui::UiInput{}, false, 0.0f);
        ui::UiRect bq;
        check(ui3.rectOf(bar.handle(), bq) && near(bq.x, 20) && near(bq.w, 2520) && near(bq.y + bq.h, 1070),
              "barra estirada a 21:9: todo el ancho de la vista");
        // Con el modo de antes, a 5:4 la caja de 1920x1080 se salia por los lados.
        c3.get<ui::Canvas>().match_mode = ui::ScreenMatchMode::MatchWidthOrHeight;
        ui3.update(w3, 1280, 1024, ui::UiInput{}, false, 0.0f);
        ui::UiRect sq;
        check(ui3.rectOf(screen.handle(), sq) && sq.x < -1.0f, "Ajustar a ancho o alto (match 0,5): la caja de 1920 se sale a 5:4");
        // Guardar y leer el modo; una escena sin el campo usa Expandir.
        c3.get<ui::Canvas>().match_mode = ui::ScreenMatchMode::Shrink;
        const std::string saved = ecs::serializeWorld(w3);
        ecs::World w4;
        check(ecs::deserializeWorld(w4, saved) && w4.find(c3.uuid()).get<ui::Canvas>().match_mode == ui::ScreenMatchMode::Shrink,
              "match_mode se guarda y se lee");
        ecs::Entity oldc = w4.create("Viejo");
        check(ecs::componentFromJson(w4, oldc, "UICanvas", R"({"match": 0.5, "sort_order": 3})") &&
                  oldc.get<ui::Canvas>().match_mode == ui::ScreenMatchMode::Expand && oldc.get<ui::Canvas>().sort_order == 3,
              "UICanvas sin match_mode (escena vieja, setComponent del juego): Expandir");
    }

    std::printf("P9: raycast como uGUI, foco, UI.scale y desplegable por la API\n");
    {
        // Un panel opaco encima tapa al boton; el icono hijo de un boton cuenta como el boton.
        b.interactable = true;
        system.update(world, 960, 540, ui::UiInput{}, true, 0.0f);
        system.rectOf(button.handle(), br);
        ecs::Entity panel = world.create("Panel", canvas);
        panel.add<ui::RectTransform>().size = core::Vec2{1920, 1080};
        panel.add<ui::Image>();  // raycast_target por defecto
        const auto click = [&](float x, float y) {
            ui::UiInput k;
            k.mouse_x = x; k.mouse_y = y; k.mouse_pressed = true; k.mouse_down = true;
            system.update(world, 960, 540, k, true, 0.0f);
            k.mouse_pressed = false; k.mouse_down = false; k.mouse_released = true;
            system.update(world, 960, 540, k, true, 0.0f);
            messages.clear();
            dispatch();
        };
        click(br.x + br.w * 0.5f, br.y + br.h * 0.5f);
        check(last(menu, "OnJugar") == nullptr && system.pointerOverUi(), "un panel opaco encima tapa el boton de debajo");
        panel.get<ui::Image>().raycast_target = false;
        click(br.x + br.w * 0.5f, br.y + br.h * 0.5f);
        check(last(menu, "OnJugar") != nullptr, "panel sin raycast_target: el clic llega al boton");
        world.destroy(panel);
        ecs::Entity icon = world.create("Icono", button);
        icon.add<ui::RectTransform>().size = core::Vec2{40, 40};
        icon.add<ui::Image>();
        click(br.x + br.w * 0.5f, br.y + br.h * 0.5f);
        check(last(menu, "OnJugar") != nullptr, "el icono (hijo) de un boton cuenta como el boton");
        world.destroy(icon);

        // El campo con el foco se oculta: deja de escribir y UI.isTyping vuelve a false.
        check(system.focus(world, field.handle()) && system.typing(), "(foco en el campo)");
        field.setActive(false);
        ui::UiInput k;
        k.typed = "zz";
        const std::string before_text = f.text;
        system.update(world, 960, 540, k, true, 0.0f);
        check(!system.typing() && f.text == before_text && apiCall("UI.isTyping")["result"] == false,
              "campo oculto: pierde el foco y no recibe lo que se escribe");
        field.setActive(true);
        check(system.focus(world, field.handle()), "(foco otra vez)");
        f.interactable = false;
        system.update(world, 960, 540, ui::UiInput{}, true, 0.0f);
        check(!system.typing(), "campo que deja de responder: pierde el foco");
        f.interactable = true;

        // UI.scale: pixeles de la vista por unidad del Canvas (960x540 con referencia 1920x1080).
        const nlohmann::json button_ref = {{"$e", button_id}};
        check(near(apiCall("UI.scale")["result"].get<float>(), 0.5f) &&
                  near(apiCall("UI.scale", nlohmann::json::array({button_ref}))["result"].get<float>(), 0.5f),
              "UI.scale() y UI.scale(elemento)");

        // Desplegable: value (desde 1, como on_change) e interactable por la API.
        ecs::Entity dd = world.create("Calidad", canvas);
        dd.add<ui::RectTransform>();
        ui::Dropdown& d = dd.add<ui::Dropdown>();
        const Value vdd = Value::entity(dd.handle());
        api.set("value", Value(3), vdd);
        check(d.value == 2 && near(static_cast<float>(api.get("value", vdd).asNumber()), 3.0f), "Entity:value del desplegable (desde 1)");
        api.set("value", Value(99), vdd);
        check(d.value == 2, "Entity:value del desplegable: fuera de rango se queda en la ultima");
        d.open = true;
        api.set("interactable", Value(false), vdd);
        check(!d.interactable && !d.open && !api.get("interactable", vdd).truthy(), "Entity:interactable del desplegable (cierra la lista)");
        world.destroy(dd);
        // Slider con enteros: value redondea.
        s.whole_numbers = true;
        s.max = 10.0f;
        api.set("value", Value(3.6), vslider);
        check(near(s.value, 4.0f), "Entity:value de un slider con enteros redondea");
        s.whole_numbers = false;
        s.max = 1.0f;
    }
    scripts.stop();

    // Movil: la lista abierta de un desplegable se arrastra con el dedo (antes
    // solo con la rueda) y elige al soltar sin haberse movido.
    std::printf("Tactil: lista del desplegable\n");
    {
        ecs::World w2;
        ecs::Entity c2 = w2.create("Canvas");
        c2.add<ui::Canvas>().reference = core::Vec2{960, 540};
        ecs::Entity list_entity = w2.create("Lista", c2);
        list_entity.add<ui::RectTransform>().size = core::Vec2{300, 40};
        ui::Dropdown& dd2 = list_entity.add<ui::Dropdown>();
        dd2.options = {"0", "1", "2", "3", "4", "5", "6", "7", "8", "9"};
        dd2.max_visible = 4;
        ui::UiSystem sys2;
        float t = 0.0f;
        ui::UiInput touch;
        sys2.update(w2, 960, 540, touch, true, t);
        ui::UiRect box;
        check(sys2.rectOf(list_entity.handle(), box) && near(box.h, 40.0f), "desplegable de 40 px de alto");
        const auto tap = [&](float x, float y) {
            touch = ui::UiInput{};
            touch.mouse_x = x; touch.mouse_y = y; touch.mouse_pressed = true; touch.mouse_down = true;
            sys2.update(w2, 960, 540, touch, true, t += 0.016f);
            touch.mouse_pressed = false; touch.mouse_down = false; touch.mouse_released = true;
            sys2.update(w2, 960, 540, touch, true, t += 0.016f);
        };
        tap(box.x + 10.0f, box.y + box.h * 0.5f);
        check(dd2.open, "toque: abre la lista");
        const float lx = box.x + 20.0f;
        const float ly = box.y + box.h * 2.5f;  // la segunda opcion visible
        touch = ui::UiInput{};
        touch.mouse_x = lx; touch.mouse_y = ly; touch.mouse_pressed = true; touch.mouse_down = true;
        sys2.update(w2, 960, 540, touch, true, t += 0.016f);
        check(dd2.open && dd2.value == 0, "pulsar en la lista todavia no elige");
        for (int k = 1; k <= 4; ++k) {
            touch = ui::UiInput{};
            touch.mouse_x = lx; touch.mouse_y = ly - static_cast<float>(k) * box.h * 0.5f; touch.mouse_down = true;
            sys2.update(w2, 960, 540, touch, true, t += 0.016f);
        }
        touch = ui::UiInput{};
        touch.mouse_x = lx; touch.mouse_y = ly - 2.0f * box.h; touch.mouse_released = true;
        sys2.update(w2, 960, 540, touch, true, t += 0.016f);
        check(dd2.open && near(dd2.list_scroll, 2.0f) && dd2.value == 0, "arrastrar la lista la baja dos opciones sin elegir");
        tap(lx, box.y + box.h * 1.5f);
        check(!dd2.open && dd2.value == 2, "toque sin mover: elige (la tercera, tras bajar dos)");
    }
    std::printf("3.0: una escena sin lo nuevo se pinta y se lee como antes\n");
    {
        system.update(world, 960, 540, ui::UiInput{}, true, 0.0f);
        bool plain = !system.drawList().empty();
        for (const ui::UiDrawCommand& c : system.drawList()) {
            plain = plain && c.xform.isIdentity() && c.shape == nullptr && c.fill_method == 0 && c.overflow == 0 && !c.auto_size;
        }
        check(plain, "lista de dibujo sin giro, forma, relleno ni desbordamiento (el render va por el camino de siempre)");
        ecs::Entity old = world.create("Viejo", canvas);
        const bool loaded = ecs::componentFromJson(world, old, "RectTransform", "{}") &&
                            ecs::componentFromJson(world, old, "UIText", R"({"text": "Hola"})") &&
                            ecs::componentFromJson(world, old, "UIMask", "{}") &&
                            ecs::componentFromJson(world, old, "UIEventTrigger", R"({"on_click": "OnX"})");
        const ui::Text& otx = old.get<ui::Text>();
        const ui::Mask& om = old.get<ui::Mask>();
        const ui::EventTrigger& oe = old.get<ui::EventTrigger>();
        check(loaded && otx.overflow == ui::TextOverflow::Overflow && !otx.auto_size && otx.on_link.empty() &&
                  om.shape == ui::MaskShape::Rectangle && om.show_graphic && oe.on_long_press.empty() && near(oe.long_press_time, 0.5f),
              "UIText, UIMask y UIEventTrigger viejos: lo nuevo con sus valores por defecto");
        ecs::Entity old_image = world.create("ViejaImagen", canvas);
        ecs::Entity old_canvas = world.create("ViejoCanvas");
        check(ecs::componentFromJson(world, old_image, "UIImage", "{}") && old_image.get<ui::Image>().fill_method == ui::FillMethod::None &&
                  old_image.get<ui::Image>().fill_amount == 1.0f && ecs::componentFromJson(world, old_canvas, "UICanvas", "{}") &&
                  !old_canvas.get<ui::Canvas>().navigation,
              "UIImage y UICanvas viejos: sin relleno ni navegacion");
        world.destroy(old);
        world.destroy(old_image);
        world.destroy(old_canvas);
        ecs::World wa;
        ecs::Entity e = wa.create("E");
        e.add<ui::CanvasGroup>().alpha = 0.25f;
        {
            ui::Navigation& n = e.add<ui::Navigation>();
            n.mode = ui::NavigationMode::Explicit;
            n.up = e.uuid();
            n.wrap = true;
        }
        ecs::World wb;
        const ecs::Entity eb = ecs::deserializeWorld(wb, ecs::serializeWorld(wa)) ? wb.find(e.uuid()) : ecs::Entity{};
        check(eb.valid() && eb.has<ui::CanvasGroup>() && near(eb.get<ui::CanvasGroup>().alpha, 0.25f) && eb.has<ui::Navigation>() &&
                  eb.get<ui::Navigation>().mode == ui::NavigationMode::Explicit && eb.get<ui::Navigation>().up == e.uuid() &&
                  eb.get<ui::Navigation>().wrap,
              "UICanvasGroup y UINavigation se guardan y se leen");
    }
    pruebasGiroEscala();
    pruebasNavegacion();
    pruebasRelleno();
    pruebasMascaras();
    pruebasTexto();
    pruebasGrupo();
    pruebasPuntero();
    pruebasTweens();
    pruebasApi30();
    pruebasRevision30();

    std::printf("\n%d fallos\n", failures);
    return failures == 0 ? 0 : 1;
}
