// La interfaz de las plantillas de accion (ver TemplateShooter.h): el HUD que
// mueve Interfaz.cpp y el menu de Menu.cpp. Medidas en unidades de un Canvas de
// 1920x1080; +Y hacia abajo desde el ancla.

#include "TemplateShooter.h"

namespace cramion::editor::templates {

namespace {

constexpr const char* kMedium = "Interfaz/Fuentes/BarlowCondensed-Medium.ttf";
constexpr const char* kSemiBold = "Interfaz/Fuentes/BarlowCondensed-SemiBold.ttf";
constexpr const char* kBold = "Interfaz/Fuentes/BarlowCondensed-Bold.ttf";
constexpr Vec3 kWhite{1.0f, 1.0f, 1.0f};
constexpr Vec3 kBlack{0.0f, 0.0f, 0.0f};
constexpr Vec3 kAccent{0.98f, 0.62f, 0.22f};
constexpr Vec3 kDim{0.70f, 0.73f, 0.75f};

struct Paint {
    ecs::World& world;

    // Un rectangulo: ancla y pivote en el mismo punto (0,0 arriba a la izquierda; 1,1 abajo a la derecha).
    ecs::Entity rect(const std::string& name, ecs::Entity parent, Vec2 at, Vec2 position, Vec2 size) {
        ecs::Entity e = world.create(name, parent);
        ui::RectTransform& r = e.add<ui::RectTransform>();
        r.anchor_min = r.anchor_max = r.pivot = at;
        r.position = position;
        r.size = size;
        return e;
    }
    ecs::Entity fill(const std::string& name, ecs::Entity parent) {
        ecs::Entity e = world.create(name, parent);
        ui::RectTransform& r = e.add<ui::RectTransform>();
        r.anchor_min = Vec2{0.0f, 0.0f};
        r.anchor_max = Vec2{1.0f, 1.0f};
        r.size = Vec2{0.0f, 0.0f};
        return e;
    }
    ui::Image& image(ecs::Entity e, const std::string& texture, const Vec3& color = kWhite, float alpha = 1.0f) {
        ui::Image& i = e.add<ui::Image>();
        i.texture = texture.empty() ? texture : "Interfaz/" + texture + ".png";
        i.color = color;
        i.alpha = alpha;
        i.raycast_target = false;
        return i;
    }
    ui::Text& text(ecs::Entity e, const std::string& value, float size, const char* font, ui::HAlign align = ui::HAlign::Left,
                   const Vec3& color = kWhite) {
        ui::Text& t = e.add<ui::Text>();
        t.text = value;
        t.font_size = size;
        t.font = font;
        t.h_align = align;
        t.color = color;
        t.shadow = true;
        return t;
    }
    ecs::Entity picture(const std::string& name, ecs::Entity parent, Vec2 at, Vec2 position, Vec2 size, const std::string& texture,
                        const Vec3& color = kWhite, float alpha = 1.0f) {
        ecs::Entity e = rect(name, parent, at, position, size);
        image(e, texture, color, alpha);
        return e;
    }
    ecs::Entity label(const std::string& name, ecs::Entity parent, Vec2 at, Vec2 position, Vec2 size, const std::string& value,
                      float font_size, const char* font, ui::HAlign align = ui::HAlign::Left, const Vec3& color = kWhite) {
        ecs::Entity e = rect(name, parent, at, position, size);
        text(e, value, font_size, font, align, color);
        return e;
    }
};

constexpr Vec2 kTopLeft{0.0f, 0.0f}, kTop{0.5f, 0.0f}, kBottomLeft{0.0f, 1.0f}, kBottomRight{1.0f, 1.0f}, kCenter{0.5f, 0.5f},
    kLeft{0.0f, 0.5f}, kTopRight{1.0f, 0.0f};

}  // namespace

void ShooterKit::hud() {
    Paint p{b.world};
    ecs::Entity canvas = b.world.create("HUD");
    canvas.add<ui::Canvas>();
    Builder::attach(canvas, "Interfaz.cpp");

    ecs::Entity vignette = p.fill("Vineta", canvas);
    p.image(vignette, "vineta", Vec3{0.42f, 0.015f, 0.01f}, 0.0f);

    ecs::Entity combat = p.fill("Combate", canvas);
    combat.add<ui::CanvasGroup>().alpha = 0.0f;

    // De donde viene el dano: arcos alrededor del centro.
    for (int i = 0; i < 4; ++i) {
        p.picture("Dano " + std::to_string(i + 1), combat, kCenter, {}, Vec2{430.0f, 430.0f}, "dano", Vec3{0.92f, 0.13f, 0.08f}, 0.0f);
    }

    // La mira: cuatro rayas con su borde oscuro y un punto.
    ecs::Entity cross = p.rect("Mira", combat, kCenter, {}, Vec2{10.0f, 10.0f});
    cross.add<ui::CanvasGroup>();
    const struct {
        const char* name;
        Vec2 pivot, size;
    } lines[] = {{"Mira izquierda", {1.0f, 0.5f}, {13.0f, 2.4f}},
                 {"Mira derecha", {0.0f, 0.5f}, {13.0f, 2.4f}},
                 {"Mira arriba", {0.5f, 1.0f}, {2.4f, 13.0f}},
                 {"Mira abajo", {0.5f, 0.0f}, {2.4f, 13.0f}}};
    for (const auto& l : lines) {
        ecs::Entity e = p.rect(l.name, cross, kCenter, {}, l.size);
        e.get<ui::RectTransform>().pivot = l.pivot;
        p.image(p.rect("Borde", e, kCenter, {}, Vec2{l.size.x + 2.0f, l.size.y + 2.0f}), "", kBlack, 0.45f);
        p.image(p.rect("Raya", e, kCenter, {}, l.size), "", kWhite, 0.95f);
    }
    p.picture("Mira punto", cross, kCenter, {}, Vec2{5.0f, 5.0f}, "punto", kWhite, 0.9f);
    p.picture("Mira tapada", combat, kCenter, {}, Vec2{26.0f, 26.0f}, "golpe", Vec3{0.95f, 0.25f, 0.18f}, 0.9f);
    p.picture("Golpe", combat, kCenter, {}, Vec2{46.0f, 46.0f}, "golpe", kWhite, 0.0f);

    // Vida
    ecs::Entity health = p.rect("Vida", combat, kBottomLeft, Vec2{56.0f, -48.0f}, Vec2{380.0f, 86.0f});
    p.picture("Fondo", health, kBottomLeft, Vec2{-56.0f, 14.0f}, Vec2{520.0f, 122.0f}, "banda", kBlack, 0.42f);
    p.picture("Icono", health, kBottomLeft, Vec2{0.0f, -27.0f}, Vec2{34.0f, 34.0f}, "vida", kWhite, 0.92f);
    p.label("Vida numero", health, kBottomLeft, Vec2{46.0f, -14.0f}, Vec2{160.0f, 62.0f}, "100", 58.0f, kSemiBold);
    p.picture("Vida barra fondo", health, kBottomLeft, Vec2{0.0f, 0.0f}, Vec2{300.0f, 6.0f}, "", kBlack, 0.5f);
    for (const bool lost : {true, false}) {
        ecs::Entity bar = p.picture(lost ? "Vida barra perdida" : "Vida barra", health, kBottomLeft, {}, Vec2{300.0f, 6.0f}, "",
                                    lost ? Vec3{0.88f, 0.22f, 0.14f} : Vec3{0.93f, 0.95f, 0.96f}, lost ? 0.8f : 1.0f);
        bar.get<ui::Image>().fill_method = ui::FillMethod::Horizontal;
    }

    // Arma y municion
    ecs::Entity gun = p.rect("Arma", combat, kBottomRight, Vec2{-56.0f, -48.0f}, Vec2{420.0f, 176.0f});
    ecs::Entity shade = p.picture("Fondo", gun, kBottomRight, Vec2{56.0f, 14.0f}, Vec2{520.0f, 160.0f}, "banda", kBlack, 0.42f);
    shade.get<ui::RectTransform>().pivot = kBottomLeft;
    shade.get<ui::RectTransform>().scale = Vec2{-1.0f, 1.0f};
    ecs::Entity icon = p.picture("Arma icono", gun, kBottomRight, Vec2{0.0f, -92.0f}, Vec2{190.0f, 66.0f}, "arma_fusil", kWhite, 0.92f);
    icon.get<ui::Image>().preserve_aspect = true;
    p.label("Balas", gun, kBottomRight, Vec2{-104.0f, -2.0f}, Vec2{160.0f, 88.0f}, "30", 86.0f, kSemiBold, ui::HAlign::Right);
    p.label("Reserva", gun, kBottomRight, Vec2{0.0f, -8.0f}, Vec2{94.0f, 44.0f}, "/ 120", 34.0f, kMedium, ui::HAlign::Left, kDim);
    p.label("Arma nombre", gun, kBottomRight, Vec2{-206.0f, -110.0f}, Vec2{120.0f, 28.0f}, "FA-7", 26.0f, kSemiBold, ui::HAlign::Right);
    p.label("Arma modo", gun, kBottomRight, Vec2{0.0f, -52.0f}, Vec2{94.0f, 22.0f}, "AUTO", 18.0f, kSemiBold, ui::HAlign::Left, kAccent);

    // Objetivo
    ecs::Entity goal = p.rect("Objetivo", combat, kTopLeft, Vec2{56.0f, 52.0f}, Vec2{720.0f, 62.0f});
    goal.add<ui::CanvasGroup>();
    p.picture("Fondo", goal, kTopLeft, Vec2{-56.0f, -14.0f}, Vec2{760.0f, 90.0f}, "banda", kBlack, 0.40f);
    p.picture("Icono", goal, kTopLeft, Vec2{0.0f, 12.0f}, Vec2{34.0f, 34.0f}, "objetivo", kAccent);
    p.label("Rotulo", goal, kTopLeft, Vec2{48.0f, 0.0f}, Vec2{400.0f, 22.0f}, "OBJETIVO", 19.0f, kSemiBold, ui::HAlign::Left, kAccent);
    p.label("Objetivo texto", goal, kTopLeft, Vec2{48.0f, 24.0f}, Vec2{660.0f, 34.0f}, "", 30.0f, kMedium);

    // Las marcas de los objetivos en el mundo.
    for (int i = 1; i <= 4; ++i) {
        const std::string n = std::to_string(i);
        ecs::Entity mark = p.rect("Marca " + n, combat, kCenter, {}, Vec2{70.0f, 70.0f});
        mark.add<ui::CanvasGroup>();
        p.picture("Sombra", mark, kCenter, Vec2{0.0f, -8.0f}, Vec2{58.0f, 58.0f}, "sombra", kBlack, 0.45f);
        p.picture("Icono", mark, kCenter, Vec2{0.0f, -8.0f}, Vec2{30.0f, 30.0f}, "objetivo", kAccent);
        p.label("Marca texto " + n, mark, kCenter, Vec2{0.0f, 20.0f}, Vec2{90.0f, 24.0f}, "", 21.0f, kSemiBold, ui::HAlign::Center);
    }

    // Lo que hace la E
    ecs::Entity prompt = p.rect("Aviso", combat, kCenter, Vec2{0.0f, 190.0f}, Vec2{520.0f, 110.0f});
    p.picture("Sombra", prompt, kCenter, Vec2{0.0f, -18.0f}, Vec2{110.0f, 110.0f}, "sombra", kBlack, 0.55f);
    p.picture("Aro fondo", prompt, kCenter, Vec2{0.0f, -18.0f}, Vec2{66.0f, 66.0f}, "aro", kWhite, 0.25f);
    ui::Image& ring = p.picture("Aviso aro", prompt, kCenter, Vec2{0.0f, -18.0f}, Vec2{66.0f, 66.0f}, "aro", kAccent).get<ui::Image>();
    ring.fill_method = ui::FillMethod::Radial360;
    ring.fill_origin = 2;  // desde arriba
    ring.fill_amount = 0.0f;
    ecs::Entity key = p.picture("Tecla", prompt, kCenter, Vec2{0.0f, -18.0f}, Vec2{38.0f, 38.0f}, "", Vec3{0.93f, 0.94f, 0.95f}, 0.95f);
    key.get<ui::Image>().corner_radius = 6.0f;
    p.label("Aviso tecla", key, kCenter, Vec2{0.0f, -1.0f}, Vec2{38.0f, 38.0f}, "E", 28.0f, kBold, ui::HAlign::Center, Vec3{0.06f, 0.07f, 0.08f})
        .get<ui::Text>().shadow = false;
    p.label("Aviso texto", prompt, kCenter, Vec2{0.0f, 36.0f}, Vec2{520.0f, 32.0f}, "", 27.0f, kMedium, ui::HAlign::Center);

    // Un enemigo sospecha: el icono se llena alrededor de la mira.
    ecs::Entity alert = p.rect("Alerta", combat, kCenter, {}, Vec2{44.0f, 44.0f});
    p.picture("Alerta fondo", alert, kCenter, {}, Vec2{40.0f, 40.0f}, "alerta", kBlack, 0.55f);
    ui::Image& eye = p.picture("Alerta llena", alert, kCenter, {}, Vec2{36.0f, 36.0f}, "alerta", kAccent).get<ui::Image>();
    eye.fill_method = ui::FillMethod::Vertical;

    // Carteles
    ecs::Entity banner = p.rect("Cartel", canvas, kTop, Vec2{0.0f, 176.0f}, Vec2{1100.0f, 150.0f});
    banner.add<ui::CanvasGroup>().alpha = 0.0f;
    p.picture("Fondo", banner, kCenter, {}, Vec2{1100.0f, 150.0f}, "banda_centro", kBlack, 0.45f);
    p.picture("Raya de arriba", banner, kTop, {}, Vec2{620.0f, 2.0f}, "banda_centro", kAccent, 0.9f);
    p.label("Cartel titulo", banner, kTop, Vec2{0.0f, 18.0f}, Vec2{1100.0f, 72.0f}, "", 66.0f, kSemiBold, ui::HAlign::Center);
    p.label("Cartel texto", banner, kTop, Vec2{0.0f, 92.0f}, Vec2{1100.0f, 34.0f}, "", 28.0f, kMedium, ui::HAlign::Center, kDim);
    p.picture("Raya de abajo", banner, Vec2{0.5f, 1.0f}, {}, Vec2{620.0f, 2.0f}, "banda_centro", kAccent, 0.9f);

    p.image(p.fill("Telon", canvas), "", kBlack, 1.0f);
}

void ShooterKit::menu(const std::string& title, const std::vector<std::pair<std::string, std::string>>& controls) {
    Paint p{b.world};
    ecs::Entity canvas = b.world.create("Menu");
    ui::Canvas& c = canvas.add<ui::Canvas>();
    c.sort_order = 10;
    c.navigation = true;
    c.selection_color = kAccent;
    c.selection_width = 2.0f;
    Builder::attach(canvas, "Menu.cpp");
    const Uuid target = canvas.uuid();

    const auto button = [&](const std::string& name, ecs::Entity parent, Vec2 at, Vec2 position, Vec2 size, const std::string& value,
                            const std::string& method, ui::HAlign align) {
        ecs::Entity e = p.rect(name, parent, at, position, size);
        ui::Button& k = e.add<ui::Button>();
        k.normal = Vec3{0.085f, 0.092f, 0.10f};
        k.hover = Vec3{0.72f, 0.40f, 0.12f};
        k.pressed = Vec3{0.52f, 0.27f, 0.07f};
        k.corner_radius = 3.0f;
        k.target = target;
        k.on_click = method;
        p.label("Texto", e, align == ui::HAlign::Left ? kLeft : kCenter, Vec2{align == ui::HAlign::Left ? 24.0f : 0.0f, -1.0f},
                Vec2{size.x - 40.0f, size.y}, value, 30.0f, kSemiBold, align);
        return e;
    };

    // --- Pausa ---
    ecs::Entity pause = p.fill("Pausa", canvas);
    p.image(pause, "", kBlack, 0.55f).raycast_target = true;
    ecs::Entity panel = p.rect("Panel", pause, kTopLeft, {}, Vec2{680.0f, 0.0f});
    panel.get<ui::RectTransform>().anchor_max = Vec2{0.0f, 1.0f};
    p.image(panel, "", Vec3{0.02f, 0.022f, 0.025f}, 0.78f).raycast_target = true;
    ecs::Entity edge = p.rect("Filo", panel, kTopRight, {}, Vec2{3.0f, 0.0f});
    edge.get<ui::RectTransform>().anchor_max = Vec2{1.0f, 1.0f};
    p.image(edge, "", kAccent, 0.9f);
    p.label("Rotulo", panel, kTopLeft, Vec2{96.0f, 104.0f}, Vec2{500.0f, 28.0f}, title, 24.0f, kSemiBold, ui::HAlign::Left, kAccent);
    p.label("Titulo", panel, kTopLeft, Vec2{94.0f, 128.0f}, Vec2{500.0f, 92.0f}, "PAUSA", 88.0f, kBold);
    button("Boton continuar", panel, kTopLeft, Vec2{96.0f, 250.0f}, Vec2{488.0f, 58.0f}, "CONTINUAR", "OnContinuar", ui::HAlign::Left);
    button("Boton reiniciar", panel, kTopLeft, Vec2{96.0f, 318.0f}, Vec2{488.0f, 58.0f}, "REINICIAR LA MISIÓN", "OnReiniciar", ui::HAlign::Left);
    button("Boton salir", panel, kTopLeft, Vec2{96.0f, 386.0f}, Vec2{488.0f, 58.0f}, "SALIR", "OnSalir", ui::HAlign::Left);

    p.label("Rotulo ajustes", panel, kTopLeft, Vec2{96.0f, 498.0f}, Vec2{488.0f, 26.0f}, "AJUSTES", 22.0f, kSemiBold, ui::HAlign::Left, kAccent);
    p.picture("Raya", panel, kTopLeft, Vec2{96.0f, 530.0f}, Vec2{488.0f, 1.0f}, "", kWhite, 0.18f);
    const auto row = [&](float y, const std::string& value) {
        p.label("Rotulo", panel, kTopLeft, Vec2{96.0f, y}, Vec2{260.0f, 40.0f}, value, 27.0f, kMedium, ui::HAlign::Left, Vec3{0.88f, 0.90f, 0.91f});
    };
    const auto slider = [&](const std::string& name, float y, float width, float lo, float hi, float value, const std::string& method) {
        ecs::Entity e = p.rect(name, panel, kTopLeft, Vec2{350.0f, y + 8.0f}, Vec2{width, 24.0f});
        ui::Slider& s = e.add<ui::Slider>();
        s.min = lo;
        s.max = hi;
        s.value = value;
        s.track = Vec3{0.16f, 0.17f, 0.18f};
        s.fill = kAccent;
        s.target = target;
        s.on_change = method;
    };
    row(552.0f, "Sensibilidad");
    slider("Sensibilidad", 552.0f, 170.0f, 0.2f, 3.0f, 1.0f, "OnSensibilidad");
    p.label("Sensibilidad valor", panel, kTopLeft, Vec2{534.0f, 552.0f}, Vec2{50.0f, 40.0f}, "1.00", 24.0f, kMedium, ui::HAlign::Right, kDim);
    row(604.0f, "Volumen");
    slider("Volumen", 604.0f, 234.0f, 0.0f, 1.0f, 1.0f, "OnVolumen");
    row(656.0f, "Invertir el eje vertical");
    ui::Toggle& toggle = p.rect("Invertir", panel, kTopLeft, Vec2{350.0f, 660.0f}, Vec2{32.0f, 32.0f}).add<ui::Toggle>();
    toggle.box = Vec3{0.16f, 0.17f, 0.18f};
    toggle.check = kAccent;
    toggle.target = target;
    toggle.on_change = "OnInvertir";
    row(708.0f, "Calidad gráfica");
    ui::Dropdown& quality = p.rect("Calidad", panel, kTopLeft, Vec2{350.0f, 706.0f}, Vec2{234.0f, 44.0f}).add<ui::Dropdown>();
    quality.options = {"Baja", "Media", "Alta", "Ultra"};
    quality.value = 2;
    quality.background = Vec3{0.12f, 0.13f, 0.14f};
    quality.highlight = Vec3{0.72f, 0.40f, 0.12f};
    quality.corner_radius = 3.0f;
    quality.font = kMedium;
    quality.font_size = 26.0f;
    quality.target = target;
    quality.on_change = "OnCalidad";

    // Los controles, a la derecha.
    const float height = 92.0f + 40.0f * static_cast<float>(controls.size());
    ecs::Entity card = p.rect("Controles", pause, Vec2{1.0f, 0.5f}, Vec2{-110.0f, 0.0f}, Vec2{560.0f, height});
    p.image(card, "", Vec3{0.02f, 0.022f, 0.025f}, 0.66f);
    p.label("Rotulo", card, kTopLeft, Vec2{34.0f, 24.0f}, Vec2{400.0f, 26.0f}, "CONTROLES", 22.0f, kSemiBold, ui::HAlign::Left, kAccent);
    float y = 64.0f;
    for (const auto& [keys, what] : controls) {
        p.label("Teclas", card, kTopLeft, Vec2{34.0f, y}, Vec2{210.0f, 34.0f}, keys, 25.0f, kSemiBold);
        p.label("Que hace", card, kTopLeft, Vec2{250.0f, y}, Vec2{290.0f, 34.0f}, what, 25.0f, kMedium, ui::HAlign::Left, kDim);
        y += 40.0f;
    }

    // --- Final ---
    ecs::Entity end = p.fill("Final", canvas);
    end.add<ui::CanvasGroup>().alpha = 0.0f;
    p.image(end, "", kBlack, 0.72f).raycast_target = true;
    p.label("Rotulo", end, kCenter, Vec2{0.0f, -222.0f}, Vec2{900.0f, 34.0f}, title, 28.0f, kSemiBold, ui::HAlign::Center, kAccent);
    p.label("Final titulo", end, kCenter, Vec2{0.0f, -146.0f}, Vec2{1500.0f, 124.0f}, "", 116.0f, kBold, ui::HAlign::Center);
    p.picture("Raya", end, kCenter, Vec2{0.0f, -72.0f}, Vec2{620.0f, 2.0f}, "banda_centro", kAccent, 0.9f);
    ui::Text& stats = p.label("Final texto", end, kCenter, Vec2{0.0f, 14.0f}, Vec2{900.0f, 140.0f}, "", 32.0f, kMedium, ui::HAlign::Center,
                              Vec3{0.86f, 0.88f, 0.90f}).get<ui::Text>();
    stats.line_spacing = 1.25f;
    button("Boton otra vez", end, kCenter, Vec2{0.0f, 142.0f}, Vec2{400.0f, 60.0f}, "JUGAR OTRA VEZ", "OnReiniciar", ui::HAlign::Center);
    button("Boton salir final", end, kCenter, Vec2{0.0f, 212.0f}, Vec2{400.0f, 60.0f}, "SALIR", "OnSalir", ui::HAlign::Center);
}

}  // namespace cramion::editor::templates
