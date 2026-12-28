// La interfaz de la plantilla del coche: poca, clara y sobre la imagen. Se monta
// en la escena (no por codigo en el juego): en el editor se mueve y se cambia
// como cualquier otra. Interfaz.cpp la hace aparecer, la rellena y la esconde.
#include "TemplateCar.h"

namespace cramion::editor::templates {
namespace {

constexpr const char* kBody = "Fuentes/Barlow-Medium.ttf";
constexpr const char* kStrong = "Fuentes/Barlow-SemiBold.ttf";
constexpr const char* kWide = "Fuentes/Michroma-Regular.ttf";
constexpr Vec3 kWhite{1.0f, 1.0f, 1.0f};
constexpr Vec3 kBlack{0.0f, 0.0f, 0.0f};

// Donde se sujeta un elemento: la misma esquina para el ancla y el pivote.
constexpr Vec2 kTopLeft{0.0f, 0.0f}, kTopRight{1.0f, 0.0f}, kBottomLeft{0.0f, 1.0f}, kBottomRight{1.0f, 1.0f};
constexpr Vec2 kBottom{0.5f, 1.0f}, kLeft{0.0f, 0.5f}, kRight{1.0f, 0.5f}, kCenter{0.5f, 0.5f};

struct Ui {
    Builder& b;

    ecs::Entity rect(ecs::Entity parent, const std::string& name, const Vec2& corner, const Vec2& position, const Vec2& size) {
        ecs::Entity e = b.world.create(name, parent);
        ui::RectTransform& t = e.add<ui::RectTransform>();
        t.anchor_min = t.anchor_max = t.pivot = corner;
        t.position = position;
        t.size = size;
        return e;
    }
    // Un grupo que ocupa toda la pantalla y se funde entero.
    ecs::Entity group(ecs::Entity parent, const std::string& name) {
        ecs::Entity e = rect(parent, name, kTopLeft, Vec2{0.0f, 0.0f}, Vec2{0.0f, 0.0f});
        e.get<ui::RectTransform>().anchor_max = Vec2{1.0f, 1.0f};
        e.add<ui::CanvasGroup>();
        return e;
    }
    ui::Image& image(ecs::Entity e, const Vec3& color, float alpha, float radius, const std::string& texture = {}) {
        ui::Image& i = e.add<ui::Image>();
        i.color = color;
        i.alpha = alpha;
        i.corner_radius = radius;
        i.texture = texture;
        i.raycast_target = false;
        return i;
    }
    ui::Text& text(ecs::Entity e, const std::string& value, const char* font, float size, ui::HAlign align = ui::HAlign::Left,
                   const Vec3& color = kWhite, float alpha = 1.0f) {
        ui::Text& t = e.add<ui::Text>();
        t.text = value;
        t.font = font;
        t.font_size = size;
        t.h_align = align;
        t.color = color;
        t.alpha = alpha;
        return t;
    }
    // La imagen toma el color del estado del boton (por 1.6).
    void press(ecs::Entity e, ecs::Entity target, const std::string& method, float normal, float hover) {
        ui::Button& p = e.add<ui::Button>();
        p.normal = Vec3{normal, normal, normal};
        p.hover = Vec3{hover, hover, hover};
        p.pressed = Vec3{hover * 0.7f, hover * 0.7f, hover * 0.7f};
        p.target = target.uuid();
        p.on_click = method;
    }
    // [tecla] Accion, en una pastilla oscura que se aclara bajo el raton.
    ecs::Entity action(ecs::Entity parent, const std::string& key, const std::string& name, const Vec2& corner, const Vec2& position,
                       ecs::Entity target, const std::string& method, float width = 196.0f) {
        ecs::Entity row = rect(parent, name, corner, position, Vec2{width, 38.0f});
        image(row, kWhite, 0.42f, 12.0f).raycast_target = true;
        press(row, target, method, 0.02f, 0.30f);
        ecs::Entity cap = rect(row, "Tecla", kLeft, Vec2{6.0f, 0.0f}, Vec2{26.0f, 26.0f});
        image(cap, kWhite, 0.16f, 7.0f);
        text(cap, key, kStrong, 16.0f, ui::HAlign::Center);
        text(rect(row, "Rotulo", kLeft, Vec2{44.0f, 0.0f}, Vec2{width - 52.0f, 30.0f}), name, kBody, 19.0f);
        return row;
    }
    // Rotulo a la izquierda, valor a la derecha y el mando debajo.
    void dial(ecs::Entity panel, const std::string& label, const std::string& name, const std::string& value_name, float y, float min,
              float max, float value, ecs::Entity target, const std::string& method) {
        text(rect(panel, "Rotulo " + name, kTopLeft, Vec2{28.0f, y}, Vec2{180.0f, 24.0f}), label, kBody, 18.0f, ui::HAlign::Left, kWhite, 0.72f);
        text(rect(panel, value_name, kTopRight, Vec2{-28.0f, y}, Vec2{150.0f, 24.0f}), "", kStrong, 18.0f, ui::HAlign::Right);
        ecs::Entity bar = rect(panel, name, kTopLeft, Vec2{28.0f, y + 26.0f}, Vec2{304.0f, 18.0f});
        ui::Slider& s = bar.add<ui::Slider>();
        s.min = min;
        s.max = max;
        s.value = value;
        s.track = Vec3{0.34f, 0.34f, 0.36f};
        s.fill = Vec3{0.92f, 0.92f, 0.94f};
        s.handle = kWhite;
        s.target = target.uuid();
        s.on_change = method;
    }
};

void studioPanel(Ui& ui, ecs::Entity canvas, const CarUiTargets& t) {
    ecs::Entity group = ui.group(canvas, "Estudio UI");
    // Lo que se puede hacer, abajo a la izquierda.
    struct Row {
        const char *key, *name, *method;
        ecs::Entity target;
    };
    const Row rows[] = {{"C", "Interior", "OnInterior", t.camera},      {"V", "Recorrido", "OnDetalle", t.camera},
                        {"F", "Modo foto", "OnFoto", t.camera},         {"L", "Luces", "OnLuces", t.lights},
                        {"B", "Luz del estudio", "OnMontaje", t.stage}, {"G", "Girar", "OnGirar", t.stage}};
    constexpr int kRows = static_cast<int>(sizeof(rows) / sizeof(rows[0]));
    for (int i = 0; i < kRows; ++i) {
        ui.action(group, rows[i].key, rows[i].name, kBottomLeft, Vec2{56.0f, -56.0f - 44.0f * static_cast<float>(kRows - 1 - i)},
                  rows[i].target, rows[i].method);
    }

    // Pinturas, llantas y acabado, en una banda abajo.
    constexpr float kSwatch = 44.0f, kStep = 56.0f;
    ecs::Entity band = ui.rect(group, "Pinturas", kBottom, Vec2{0.0f, -48.0f}, Vec2{812.0f, 78.0f});
    ui.image(band, kBlack, 0.40f, 39.0f);
    float x = 44.0f;
    const auto pick = [&](const std::string& name, const std::string& texture, float size, const std::string& method) {
        ecs::Entity e = ui.rect(band, name, kLeft, Vec2{x, 0.0f}, Vec2{size, size});
        e.get<ui::RectTransform>().pivot = kCenter;
        ui.image(e, kWhite, 1.0f, 0.0f, texture).raycast_target = true;
        ui.press(e, t.look, method, 0.56f, 0.64f);
        return e;
    };
    const auto ring = [&](const std::string& name, float size) {
        ecs::Entity e = ui.rect(band, name, kLeft, Vec2{x, 0.0f}, Vec2{size, size});
        e.get<ui::RectTransform>().pivot = kCenter;
        ui.image(e, kWhite, 0.95f, 0.0f, "Interfaz/Anillo.png");
    };
    ring("Anillo pintura", 56.0f);
    for (int i = 1; i <= 8; ++i, x += kStep) {
        pick("Pintura " + std::to_string(i), "Interfaz/Pintura" + std::to_string(i) + ".png", kSwatch, "OnPintura");
    }
    x += 6.0f;
    ui.image(ui.rect(band, "Raya", kLeft, Vec2{x - 26.0f, 0.0f}, Vec2{1.0f, 34.0f}), kWhite, 0.30f, 0.0f);
    x += 8.0f;
    ring("Anillo llantas", 64.0f);
    for (int i = 1; i <= 3; ++i, x += 66.0f) {
        pick("Llanta " + std::to_string(i), "Interfaz/Llanta" + std::to_string(i) + ".png", 54.0f, "OnLlantas");
    }
    ui.image(ui.rect(band, "Raya", kLeft, Vec2{x - 26.0f, 0.0f}, Vec2{1.0f, 34.0f}), kWhite, 0.30f, 0.0f);
    ecs::Entity satin = ui.rect(band, "Satinado", kRight, Vec2{-14.0f, 0.0f}, Vec2{106.0f, 50.0f});
    ui.image(satin, kWhite, 0.30f, 25.0f).raycast_target = true;
    ui.press(satin, t.look, "OnSatinado", 0.02f, 0.40f);
    ui.text(satin, "Satinado", kBody, 19.0f, ui::HAlign::Center);

    ecs::Entity drive = ui.rect(group, "Conducir", kBottomRight, Vec2{-56.0f, -54.0f}, Vec2{208.0f, 64.0f});
    ui.image(drive, kWhite, 1.0f, 32.0f).raycast_target = true;
    ui.press(drive, canvas, "OnConducir", 0.60f, 0.64f);
    ui.text(drive, "Conducir", kStrong, 24.0f, ui::HAlign::Center, Vec3{0.04f, 0.04f, 0.05f});
}

void drivePanel(Ui& ui, ecs::Entity canvas) {
    ecs::Entity group = ui.group(canvas, "Conducir UI");
    ecs::Entity cluster = ui.rect(group, "Cuadro", kBottomRight, Vec2{-64.0f, -56.0f}, Vec2{340.0f, 128.0f});
    const auto shadowed = [](ui::Text& t) { t.shadow = true; };
    shadowed(ui.text(ui.rect(cluster, "Velocidad", kTopRight, Vec2{-68.0f, 0.0f}, Vec2{240.0f, 86.0f}), "0", kWide, 72.0f, ui::HAlign::Right));
    shadowed(ui.text(ui.rect(cluster, "Unidad", kTopRight, Vec2{0.0f, 50.0f}, Vec2{60.0f, 24.0f}), "km/h", kBody, 20.0f, ui::HAlign::Right,
                     kWhite, 0.80f));
    shadowed(ui.text(ui.rect(cluster, "Marcha", kTopRight, Vec2{0.0f, 10.0f}, Vec2{60.0f, 40.0f}), "N", kWide, 30.0f, ui::HAlign::Right));
    ui.image(ui.rect(cluster, "Vueltas fondo", kBottomRight, Vec2{0.0f, -18.0f}, Vec2{340.0f, 5.0f}), kWhite, 0.28f, 2.5f);
    ui::Image& revs = ui.image(ui.rect(cluster, "Vueltas", kBottomRight, Vec2{0.0f, -18.0f}, Vec2{340.0f, 5.0f}), kWhite, 0.96f, 2.5f);
    revs.fill_method = ui::FillMethod::Horizontal;
    revs.fill_amount = 0.04f;
}

void photoPanel(Ui& ui, ecs::Entity canvas, const CarUiTargets& t) {
    ecs::Entity group = ui.group(canvas, "Foto UI");
    const bool hour = t.sun.valid();
    ecs::Entity panel = ui.rect(group, "Mandos de foto", kRight, Vec2{-48.0f, 0.0f}, Vec2{360.0f, hour ? 498.0f : 434.0f});
    ui.image(panel, kBlack, 0.52f, 24.0f).raycast_target = true;
    ui.text(ui.rect(panel, "Titulo", kTopLeft, Vec2{28.0f, 24.0f}, Vec2{260.0f, 34.0f}), "Modo foto", kStrong, 26.0f);
    float y = 78.0f;
    const auto dial = [&](const char* label, const char* name, const char* value_name, float min, float max, float value,
                          ecs::Entity target, const char* method) {
        ui.dial(panel, label, name, value_name, y, min, max, value, target, method);
        y += 62.0f;
    };
    dial("Distancia focal", "Focal", "Valor focal", 20.0f, 110.0f, 45.0f, t.camera, "OnFocal");
    dial("Apertura", "Apertura", "Valor apertura", 1.0f, 8.0f, 4.0f, t.camera, "OnApertura");
    dial("Enfoque", "Enfoque", "Valor enfoque", 0.0f, 20.0f, 0.0f, t.camera, "OnEnfoque");
    dial("Exposición", "Exposicion", "Valor exposicion", -3.0f, 3.0f, 0.0f, t.camera, "OnExposicion");
    if (hour) dial("Hora", "Hora", "Valor hora", 6.4f, 20.6f, 18.6f, t.sun, "OnHora");
    dial("Inclinación", "Inclinacion", "Valor inclinacion", -15.0f, 15.0f, 0.0f, t.camera, "OnInclinacion");
    ui.text(ui.rect(panel, "Teclas", kBottomLeft, Vec2{28.0f, -18.0f}, Vec2{310.0f, 24.0f}), "Arrastra: girar o encuadrar   H: ocultar   F: salir", kBody,
            15.0f, ui::HAlign::Left, kWhite, 0.62f);
}

}  // namespace

// La malla de la pantalla lleva el dibujo fijo (Texturas/Cuadro.png); lo que
// cambia va delante, a tres milimetros, en un Canvas en el mundo con el mismo
// tamano de pixel que la textura (2048 en 34,5 cm) y centrado en la esfera.
void carCluster(Builder& b, ecs::Entity parent) {
    Ui ui{b};
    ecs::Entity face = b.world.create("Cuadro digital", parent);
    face.setLocalPosition(Vec3{-0.36f, 0.854f, -0.2575f});
    ui::Canvas& canvas = face.add<ui::Canvas>();
    canvas.render_mode = ui::RenderMode::WorldSpace;
    canvas.reference = Vec2{600.0f, 600.0f};
    canvas.pixels_per_meter = 5935.0f;
    // La aguja gira con su padre, un punto en el centro: a la izquierda y abajo, el cero.
    ecs::Entity needle = ui.rect(face, "Cuadro aguja", kCenter, Vec2{0.0f, 0.0f}, Vec2{2.0f, 2.0f});
    needle.get<ui::RectTransform>().rotation = 210.0f;
    ui.image(ui.rect(needle, "Trazo", kLeft, Vec2{122.0f, 0.0f}, Vec2{162.0f, 6.0f}), Vec3{0.96f, 0.13f, 0.07f}, 1.0f, 3.0f);
    ui.text(ui.rect(face, "Cuadro km", kCenter, Vec2{0.0f, -8.0f}, Vec2{300.0f, 100.0f}), "0", kWide, 84.0f, ui::HAlign::Center);
    ui.text(ui.rect(face, "Cuadro marcha", kCenter, Vec2{0.0f, -100.0f}, Vec2{80.0f, 44.0f}), "P", kWide, 34.0f, ui::HAlign::Center,
            kWhite, 0.80f);
}

void carInterface(Builder& b, const CarUiTargets& t) {
    Ui ui{b};
    ecs::Entity canvas = b.world.create("Interfaz");
    canvas.add<ui::Canvas>();
    ecs::Entity graphics = b.world.create("Graficos");

    ui.text(ui.rect(canvas, "Marca", kTopLeft, Vec2{58.0f, 50.0f}, Vec2{420.0f, 28.0f}), "CRAMION GT", kWide, 20.0f).shadow = !t.studio;
    ui::Text& paint = ui.text(ui.rect(canvas, "Nombre de la pintura", kTopLeft, Vec2{58.0f, 82.0f}, Vec2{420.0f, 32.0f}), "Verde inglés", kBody, 24.0f,
                              ui::HAlign::Left, kWhite, 0.80f);
    paint.shadow = !t.studio;
    ecs::Entity tracing = ui.action(canvas, "T", "Path tracing: no", kTopRight, Vec2{-56.0f, 46.0f}, graphics, "OnTrazado", 292.0f);

    if (t.studio) studioPanel(ui, canvas, t);
    else drivePanel(ui, canvas);
    photoPanel(ui, canvas, t);

    // Las teclas, unos segundos al empezar.
    ecs::Entity help = ui.group(canvas, "Ayuda");
    ecs::Entity line = ui.rect(help, "Teclas", kBottom, Vec2{0.0f, t.studio ? -146.0f : -64.0f}, Vec2{1200.0f, 40.0f});
    ui::Text& keys = ui.text(line,
                             t.studio ? "Arrastra para rodear el coche. La rueda del ratón te acerca."
                                      : "WASD conducir     Espacio freno de mano     C cámara     P paseo     F foto     O puertas     R volver a la carretera     Esc estudio",
                             kBody, 19.0f, ui::HAlign::Center, kWhite, 0.86f);
    keys.shadow = true;

    // El negro de entrada y de salida: Interfaz.cpp lo pone y lo quita.
    ecs::Entity curtain = ui.group(canvas, "Telon");
    ui.image(curtain, kBlack, 1.0f, 0.0f);
    ui.text(ui.rect(curtain, "Cargando", kBottom, Vec2{0.0f, -64.0f}, Vec2{600.0f, 32.0f}), t.studio ? "Preparando la carretera" : "Volviendo al estudio",
            kBody, 20.0f, ui::HAlign::Center, kWhite, 0.70f);
    curtain.setActive(false);

    Builder::attach(canvas, "Interfaz.cpp",
                    {{"en_estudio", t.studio ? "true" : "false"}, {"toque", Builder::text("Sonidos/Toque.wav")}});
    Builder::attach(graphics, "Graficos.cpp", {{"rotulo", entityValue(tracing.child(1))}});
}

}  // namespace cramion::editor::templates
