// Pruebas de la entrada por acciones (Enhanced Input): valores, modificadores,
// triggers, contextos con prioridad, reasignar teclas y el JSON. Tambien las
// tablas Input y XR de la API de scripting, como las llaman los scripts de
// C++ (el mismo JSON que el SDK). Devuelve 0 si todo va.

#include "CramionCore/ecs/World.h"
#include "CramionCore/input/InputActions.h"
#include "CramionCore/scripting/NativeApi.h"
#include "CramionCore/scripting/Scripting.h"
#include "CramionCore/xr/XrRig.h"

// windows.h (por Vulkan) define near/far.
#undef near
#undef far

#include <CramionDM/Input.h>

// Mandos HID genericos de Windows: solo el mapa (sin Windows ni mando).
#include "../../CramionDM/src/GamepadHid.h"

#include <nlohmann/json.hpp>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <string>

using namespace cramion;
using scripting::api::Value;
using json = nlohmann::json;

namespace {

int failures = 0;
int checks = 0;

void check(bool condition, const char* what) {
    ++checks;
    std::printf("  %s %s\n", condition ? "OK   " : "FALLO", what);
    if (!condition) ++failures;
}

bool near(float a, float b) { return std::fabs(a - b) < 1e-3f; }

void key(dm::Input& in, dm::Key k, bool down) {
    dm::Event e;
    e.type = down ? dm::EventType::KeyPressed : dm::EventType::KeyReleased;
    e.category = dm::EventCategory::Keyboard;
    e.key = k;
    in.onEvent(e);
}

// Un frame: la entrada ya tiene los eventos; update y newFrame.
void frame(input::InputMapper& m, dm::Input& in, float dt = 1.0f / 60.0f) {
    m.update(&in, dt);
    in.newFrame();
}

void testValues() {
    std::printf("Valores y modificadores\n");
    input::InputMapper m;
    m.setSettings(input::defaultInputActions());
    m.resetContexts();
    dm::Input in;
    key(in, dm::Key::W, true);
    frame(m, in);
    const input::ActionState* move = m.state("Move");
    check(move != nullptr && near(move->value.x, 0.0f) && near(move->value.y, 1.0f), "W -> Move (0, 1) con Swizzle");
    check(move->state == input::TriggerState::Triggered && (move->events & input::EventStarted), "Move empieza y se dispara");
    key(in, dm::Key::D, true);
    frame(m, in);
    check(near(move->value.x, 1.0f) && near(move->value.y, 1.0f), "W + D -> (1, 1)");
    key(in, dm::Key::S, true);
    frame(m, in);
    check(near(move->value.y, 0.0f), "W + S se anulan (Negate)");
    key(in, dm::Key::Up, true);
    frame(m, in);
    check(near(move->value.y, 0.0f), "W + Flecha arriba + S: mayor por sentido (no 2)");
    key(in, dm::Key::W, false);
    key(in, dm::Key::S, false);
    key(in, dm::Key::D, false);
    key(in, dm::Key::Up, false);
    frame(m, in);
    check(move->state == input::TriggerState::None && (move->events & input::EventCompleted), "al soltar: Completed");

    input::Modifier dz;
    dz.type = input::ModifierType::DeadZone;
    dz.lower = 0.2f;
    const input::ActionValue small = input::applyModifier(dz, {0.1f, 0.1f, 0.0f}, input::ValueType::Axis2D);
    check(near(small.magnitude(), 0.0f), "Dead Zone radial corta 0.14");
    input::Modifier sw;
    sw.type = input::ModifierType::Swizzle;
    sw.order = input::SwizzleOrder::XZY;
    const input::ActionValue v = input::applyModifier(sw, {0.5f, 1.0f, 0.0f}, input::ValueType::Axis3D);
    check(near(v.x, 0.5f) && near(v.y, 0.0f) && near(v.z, 1.0f), "Swizzle XZY: la Y del stick va a Z");
}

void testTriggers() {
    std::printf("Triggers\n");
    input::InputActionSettings s;
    const auto add = [&](const char* name, input::TriggerType type, float time) {
        input::InputAction a;
        a.name = name;
        input::Trigger t;
        t.type = type;
        t.time = time;
        a.triggers.push_back(t);
        s.actions.push_back(a);
    };
    add("Hold", input::TriggerType::Hold, 0.5f);
    add("Tap", input::TriggerType::Tap, 0.2f);
    add("Pressed", input::TriggerType::Pressed, 0.0f);
    add("Released", input::TriggerType::Released, 0.0f);
    add("Pulse", input::TriggerType::Pulse, 0.25f);
    input::MappingContext c;
    for (const char* n : {"Hold", "Tap", "Pressed", "Released", "Pulse"}) c.mappings.push_back({n, "Space", {}, {}, true});
    s.contexts.push_back(c);
    input::InputMapper m;
    m.setSettings(s);
    m.resetContexts();
    dm::Input in;
    key(in, dm::Key::Space, true);
    frame(m, in, 0.1f);
    check(m.state("Pressed")->state == input::TriggerState::Triggered, "Pressed: el primer frame");
    check(m.state("Hold")->state == input::TriggerState::Ongoing, "Hold: en curso");
    check(m.state("Tap")->state == input::TriggerState::Ongoing, "Tap: en curso");
    check(m.state("Released")->state == input::TriggerState::Ongoing, "Released: en curso mientras se mantiene");
    check(m.state("Pulse")->state == input::TriggerState::Triggered, "Pulse: al empezar");
    int pulses = 1;
    for (int i = 0; i < 6; ++i) {
        frame(m, in, 0.1f);
        if (m.state("Pulse")->state == input::TriggerState::Triggered) ++pulses;
    }
    check(m.state("Pressed")->state == input::TriggerState::None, "Pressed: no se repite");
    check(m.state("Hold")->events & input::EventCompleted || m.state("Hold")->state != input::TriggerState::Ongoing,
          "Hold: se disparo pasados 0.5 s");
    check(m.state("Tap")->events & input::EventCanceled || m.state("Tap")->state == input::TriggerState::None,
          "Tap: se cancela si se mantiene");
    check(pulses == 3, "Pulse: cada 0.25 s (3 en 0.7 s)");
    key(in, dm::Key::Space, false);
    frame(m, in, 0.1f);
    check(m.state("Released")->state == input::TriggerState::Triggered, "Released: al soltar");

    // Tap corto.
    key(in, dm::Key::Space, true);
    frame(m, in, 0.05f);
    key(in, dm::Key::Space, false);
    frame(m, in, 0.05f);
    check(m.state("Tap")->state == input::TriggerState::Triggered, "Tap: pulsar y soltar rapido");
    check(m.state("Hold")->events & input::EventCanceled, "Hold corto: Canceled");
}

void testContexts() {
    std::printf("Contextos, prioridad y reasignar\n");
    input::InputMapper m;
    m.setSettings(input::defaultInputActions());
    m.resetContexts();
    check(m.hasContext("Default") && !m.hasContext("Vuelo"), "Default activo, Vuelo no");
    check(m.addContext("Vuelo"), "anadir Vuelo");
    dm::Input in;
    key(in, dm::Key::W, true);
    key(in, dm::Key::E, true);
    frame(m, in);
    const input::ActionState* fly = m.state("Fly");
    check(near(fly->value.z, 1.0f) && near(fly->value.y, 1.0f), "Fly (Vec3): W -> z, E -> y");
    check(near(m.state("Move")->value.y, 0.0f), "Vuelo (prioridad 1) se queda la W: Move no la recibe");
    check(m.state("Interact")->state == input::TriggerState::None, "E tambien consumida por Vuelo");
    m.removeContext("Vuelo");
    frame(m, in);
    check(near(m.state("Move")->value.y, 1.0f), "sin Vuelo, W vuelve a Move");

    check(m.rebind("Default", "Jump", 0, "F"), "rebind Jump -> F");
    key(in, dm::Key::F, true);
    frame(m, in);
    check(m.state("Jump")->value.x > 0.5f, "Jump con F");
    const std::string saved = m.overridesJson();
    input::InputMapper other;
    other.setSettings(input::defaultInputActions());
    other.applyOverridesJson(saved);
    check(other.bindings("Jump").front().second == "F", "las teclas cambiadas se guardan y cargan");
    m.clearOverrides();
    check(m.bindings("Jump").front().second == "Space", "resetBindings vuelve a Space");
    check(!m.rebind("Default", "Jump", 0, "NoEsTecla"), "tecla invalida: false");
}

void testJson() {
    std::printf("JSON\n");
    const input::InputActionSettings a = input::defaultInputActions();
    const std::filesystem::path file = std::filesystem::temp_directory_path() / "cramion_input_test" / "InputActions.json";
    check(input::saveInputActions(file, a), "se guarda");
    const input::InputActionSettings b = input::loadInputActions(file);
    check(b.actions.size() == a.actions.size() && b.contexts.size() == a.contexts.size(), "mismas acciones y contextos");
    check(input::inputActionsToJson(a) == input::inputActionsToJson(b), "ida y vuelta identica");
    check(b.findAction("Fly")->type == input::ValueType::Axis3D && b.findAction("Zoom")->type == input::ValueType::Axis1D,
          "tipos Vec3 y float");
    input::InputActionSettings bad;
    check(!input::inputActionsFromJson("{ roto", bad), "JSON roto: false");
    check(input::loadInputActions(file.parent_path() / "no_existe.json").actions.size() == a.actions.size(),
          "sin archivo: por defecto");
    check(input::parseSource("gamepad left stick").kind == input::SourceKind::GamepadStick, "nombres sin mayusculas");
}

// La API de entrada por el puente de los scripts
// de C++: bindAction("Jump", "started"), getAction de Move (Vec2) y Jump
// (Bool), getActionState y addMappingContext al pulsar V.
void testScriptApi() {
    std::printf("API de scripting (Input)\n");
    ecs::World world;
    scripting::registerScriptComponents();
    scripting::ScriptSystem scripts;
    dm::Input in;
    scripts.setInput(&in);
    int saltos = 0;
    scripts.setBridgeCallbackSink([&saltos](std::uint64_t id, const std::string&) {
        if (id == 1) ++saltos;
    });
    scripts.start(world);
    const auto call = [&scripts](const std::string& fn, const json& args = json::array()) {
        return json::parse(scripts.bridgeCall(json{{"fn", fn}, {"args", args}}.dump()))["result"];
    };
    call("Input.bindAction", json::array({"Jump", "started", json{{"$f", 1}}}));
    key(in, dm::Key::D, true);
    key(in, dm::Key::Space, true);
    scripts.update(world, 0.016f);
    const json mover = call("Input.getAction", json::array({"Move"}));
    const json salto = call("Input.getAction", json::array({"Jump"}));
    const json estado = call("Input.getActionState", json::array({"Jump"}));
    in.newFrame();
    check(mover.contains("$v") && mover["$v"][0] == 1.0 && mover["$v"][1] == 0.0 && salto == true && estado == "triggered" &&
              saltos == 1,
          "getAction Vec2/Bool, getActionState y bindAction");
    key(in, dm::Key::V, true);
    if (call("Input.getKeyDown", json::array({"V"})) == true) call("Input.addMappingContext", json::array({"Vuelo"}));
    scripts.update(world, 0.016f);
    in.newFrame();
    check(scripts.inputMapper().hasContext("Vuelo"), "Input.addMappingContext desde un script");
    scripts.stop();
}

// Mandos de VR (OpenXR): fuentes "XR ...", las acciones por defecto y la
// tabla XR de la API sin casco.
void testXr() {
    std::printf("Mandos de VR\n");
    check(input::parseSource("XR Right Trigger").kind == input::SourceKind::XrAxis, "XR Right Trigger es un eje");
    check(input::parseSource("xr left stick").kind == input::SourceKind::XrStick &&
              input::parseSource("xr left stick").dimension == input::ValueType::Axis2D,
          "XR Left Stick es Vec2");
    check(input::parseSource("XR Right Primary").kind == input::SourceKind::XrButton, "XR Right Primary es un boton");
    input::InputMapper m;
    m.setSettings(input::defaultInputActions());
    m.resetContexts();
    dm::Input in;
    in.setXrAxis(dm::XrAxis::LeftStickX, 1.0f);
    in.setXrAxis(dm::XrAxis::RightTrigger, 1.0f);
    in.setXrButton(dm::XrButton::RightPrimary, true);
    check(input::pressedSourceName(in) == "XR Right Trigger" || input::pressedSourceName(in) == "XR Right Primary",
          "pulsar un mando VR sale en pressedSourceName");
    frame(m, in);
    const input::ActionState* move = m.state("Move");
    check(move != nullptr && move->value.x > 0.9f && near(move->value.y, 0.0f), "stick izquierdo -> Move");
    check(m.state("Fire") != nullptr && m.state("Fire")->state == input::TriggerState::Triggered, "gatillo derecho -> Fire");
    check(m.state("Jump") != nullptr && (m.state("Jump")->events & input::EventStarted), "A -> Jump");

    // La tabla XR de la API sin casco: los botones llegan por Input y no hay poses.
    ecs::World world;
    scripting::registerScriptComponents();
    scripting::ScriptSystem scripts;
    dm::Input api_in;
    scripts.setInput(&api_in);
    scripts.start(world);
    api_in.setXrButton(dm::XrButton::RightPrimary, true);
    scripts.update(world, 0.016f);
    scripting::api::NativeApi& api = scripts.nativeApi();
    check(!api.call("XR.isAvailable").truthy() && api.call("XR.getButton", {Value("right"), Value("a")}).truthy() &&
              api.call("XR.getButtonDown", {Value("right"), Value("primary")}).truthy() && api.call("XR.getHeadPosition").isNil(),
          "XR desde los scripts sin casco: botones por Input, sin poses");

    // XR Origin desde los scripts: de pie <-> sentado con Entity:getField /
    // Entity:setField (las pone el modulo de las entidades).
    xr::registerXrComponents();
    ecs::Entity rig = world.create("XR Origin");
    rig.add<xr::XrOrigin>();
    if (api.find("Entity:setField") == nullptr) {
        std::printf("  (sin Entity:getField / setField en la API: se omite XrOrigin)\n");
    } else {
        try {
            const Value self = Value::entity(rig.handle());
            api.call("Entity:getField", {Value("XrOrigin"), Value("tracking")}, self);
            api.call("Entity:setField", {Value("XrOrigin"), Value("tracking"), Value("Sentado")}, self);
            api.call("Entity:setField", {Value("XrOrigin"), Value("camera_y_offset"), Value(1.2)}, self);
        } catch (const std::exception& e) {
            std::printf("  error: %s\n", e.what());
        }
        const xr::XrOrigin& o = rig.get<xr::XrOrigin>();
        check(o.tracking == xr::TrackingOrigin::Eyes, "XrOrigin: setField('tracking', 'Sentado')");
        check(near(o.camera_y_offset, 1.2f), "XrOrigin: setField('camera_y_offset')");
    }
    scripts.stop();
}

// Mandos HID genericos (Windows, GamepadHid.h): rangos del descriptor, hat,
// orden de los ejes, mapa por defecto (DirectInput) y mapas de SDL.
void testGenericHid() {
    std::printf("Mandos HID genericos\n");
    namespace hid = dm::gamepad::hid;
    using dm::GamepadAxis;
    using dm::GamepadButton;
    const auto button = [](const dm::gamepad::State& s, GamepadButton b) { return s.buttons[static_cast<size_t>(b)]; };
    const auto axis = [](const dm::gamepad::State& s, GamepadAxis a) { return s.axes[static_cast<size_t>(a)]; };

    check(hid::signExtend(0xFFu, 8) == -1 && hid::signExtend(0x7Fu, 8) == 127 && hid::signExtend(0x800u, 12) == -2048,
          "valores con signo del descriptor (8 y 12 bits)");
    std::int32_t lo = 0, hi = -1;
    const bool signed16 = hid::fixRange(lo, hi, 16);
    std::int32_t slo = -32768, shi = 32767;
    check(!signed16 && hi == 65535 && hid::fixRange(slo, shi, 16) && shi == 32767,
          "maximo de 16 bits escrito como -1: 65535 sin signo");
    check(near(hid::normalizeAxis(0, 0, 255), -1.0f) && near(hid::normalizeAxis(255, 0, 255), 1.0f) &&
              std::fabs(hid::normalizeAxis(128, 0, 255)) < 0.01f && std::fabs(hid::normalizeAxis(0, -32768, 32767)) < 0.01f &&
              hid::normalizeAxis(5, 3, 3) == 0.0f,
          "ejes a [-1, 1] (sin y con signo; rango vacio = 0)");
    check(hid::hatMask(0, 0, 7) == 1 && hid::hatMask(1, 0, 7) == 3 && hid::hatMask(2, 0, 7) == 2 &&
              hid::hatMask(6, 0, 7) == 8 && hid::hatMask(7, 0, 7) == 9 && hid::hatMask(8, 0, 7) == 0 &&
              hid::hatMask(-1, 0, 7) == 0,
          "hat de 8 posiciones (0 arriba, en el sentido del reloj; fuera de rango = suelta)");
    check(hid::hatMask(1, 1, 8) == 1 && hid::hatMask(9, 1, 8) == 0 && hid::hatMask(1, 0, 3) == 2 &&
              hid::hatMask(3, 0, 3) == 8 && hid::hatMask(0, 0, 5) == 0,
          "hat de 1 a 8 y de 4 posiciones; otros tamanos no valen");

    std::vector<hid::AxisInfo> axes = {{hid::kPageSimulation, hid::kUsageAccelerator, 0, 255},
                                       {hid::kPageDesktop, hid::kUsageRz, 0, 255},
                                       {hid::kPageDesktop, hid::kUsageX, 0, 255},
                                       {hid::kPageDesktop, hid::kUsageY, 0, 255},
                                       {hid::kPageDesktop, hid::kUsageZ, 0, 255}};
    hid::sortAxes(axes);
    check(axes.size() == 5 && axes[0].usage == hid::kUsageX && axes[1].usage == hid::kUsageY &&
              axes[2].usage == hid::kUsageZ && axes[3].usage == hid::kUsageRz && axes[4].page == hid::kPageSimulation,
          "orden de los ejes como SDL (X, Y, Z, Rz, luego Simulation)");

    // Mando DirectInput tipico: X/Y y Z/Rz, 12 botones y hat.
    hid::Layout pad;
    pad.axes = {{hid::kPageDesktop, hid::kUsageX, 0, 255},
                {hid::kPageDesktop, hid::kUsageY, 0, 255},
                {hid::kPageDesktop, hid::kUsageZ, 0, 255},
                {hid::kPageDesktop, hid::kUsageRz, 0, 255}};
    pad.buttons = 12;
    pad.hat = true;
    const hid::Mapping def = hid::defaultMapping(pad);
    hid::Report r;
    r.buttons.assign(12, false);
    r.values = {255, 0, 0, 255};
    r.hat = 8;  // suelta
    r.buttons[1] = true;  // 2 = A
    r.buttons[6] = true;  // 7 = LT digital
    r.buttons[9] = true;  // 10 = Start
    dm::gamepad::State s = hid::read(pad, def, r);
    check(near(axis(s, GamepadAxis::LeftX), 1.0f) && near(axis(s, GamepadAxis::LeftY), 1.0f) &&
              near(axis(s, GamepadAxis::RightX), -1.0f) && near(axis(s, GamepadAxis::RightY), -1.0f),
          "por defecto: X/Y stick izquierdo, Z/Rz derecho, Y hacia arriba");
    check(button(s, GamepadButton::A) && !button(s, GamepadButton::X) && button(s, GamepadButton::Start) &&
              near(axis(s, GamepadAxis::LeftTrigger), 1.0f) && near(axis(s, GamepadAxis::RightTrigger), 0.0f) &&
              !button(s, GamepadButton::DpadUp),
          "por defecto: botones de DirectInput (2 = A, 10 = Start) y gatillos digitales 7/8");
    r.hat = 2;
    s = hid::read(pad, def, r);
    check(button(s, GamepadButton::DpadRight) && !button(s, GamepadButton::DpadUp) && !button(s, GamepadButton::DpadDown),
          "cruceta por el hat");

    // Rx/Ry de stick derecho y los dos gatillos en Z.
    hid::Layout xlike;
    xlike.axes = {{hid::kPageDesktop, hid::kUsageX, -32768, 32767},
                  {hid::kPageDesktop, hid::kUsageY, -32768, 32767},
                  {hid::kPageDesktop, hid::kUsageZ, 0, 65535},
                  {hid::kPageDesktop, hid::kUsageRx, -32768, 32767},
                  {hid::kPageDesktop, hid::kUsageRy, -32768, 32767}};
    xlike.buttons = 10;
    const hid::Mapping xmap = hid::defaultMapping(xlike);
    hid::Report xr;
    xr.buttons.assign(10, false);
    xr.values = {0, 0, 65535, 32767, 0};
    s = hid::read(xlike, xmap, xr);
    check(near(axis(s, GamepadAxis::LeftTrigger), 1.0f) && near(axis(s, GamepadAxis::RightTrigger), 0.0f) &&
              near(axis(s, GamepadAxis::RightX), 1.0f) && std::fabs(axis(s, GamepadAxis::LeftX)) < 0.01f,
          "Rx/Ry de stick derecho y Z con los dos gatillos (mitad positiva = LT)");
    xr.values[2] = 0;
    s = hid::read(xlike, xmap, xr);
    check(near(axis(s, GamepadAxis::LeftTrigger), 0.0f) && near(axis(s, GamepadAxis::RightTrigger), 1.0f),
          "Z al minimo = RT");

    // Gatillos por la pagina Simulation (Acelerador/Freno).
    hid::Layout sim = pad;
    sim.axes.push_back({hid::kPageSimulation, hid::kUsageAccelerator, 0, 1023});
    sim.axes.push_back({hid::kPageSimulation, hid::kUsageBrake, 0, 1023});
    hid::sortAxes(sim.axes);
    hid::Report sr = r;
    sr.values = {128, 128, 128, 128, 1023, 0};
    s = hid::read(sim, hid::defaultMapping(sim), sr);
    check(near(axis(s, GamepadAxis::RightTrigger), 1.0f) && near(axis(s, GamepadAxis::LeftTrigger), 0.0f),
          "Acelerador y Freno: gatillos analogicos (sin los digitales)");

    // Mapa del usuario en el formato de SDL (una linea de gamecontrollerdb).
    hid::Mapping user;
    const bool parsed = hid::parseMapping(
        "030000007e0500000920000000000000,Mando de prueba,a:b0,b:b1,x:b2,y:b3,leftx:a0,lefty:a1~,"
        "rightx:a2,lefttrigger:b6,righttrigger:+a3,dpup:h0.1,misc1:b13,guide:b12,start:z9,platform:Windows,",
        user);
    check(parsed && user.buttons[static_cast<size_t>(GamepadButton::A)].kind == hid::Source::Kind::Button &&
              user.buttons[static_cast<size_t>(GamepadButton::Start)].kind == hid::Source::Kind::None &&
              user.axes[static_cast<size_t>(GamepadAxis::RightTrigger)].half == 1 &&
              user.axes[static_cast<size_t>(GamepadAxis::LeftY)].invert &&
              user.buttons[static_cast<size_t>(GamepadButton::DpadUp)].hat_mask == 1,
          "mapa de SDL: botones, ejes (~ y +), hat; lo desconocido o mal escrito se ignora");
    r.values = {128, 0, 128, 255};
    r.buttons.assign(12, false);
    r.buttons[0] = true;
    r.hat = 0;
    s = hid::read(pad, user, r);
    check(button(s, GamepadButton::A) && !button(s, GamepadButton::X) && near(axis(s, GamepadAxis::RightTrigger), 1.0f) &&
              near(axis(s, GamepadAxis::LeftY), -1.0f) && button(s, GamepadButton::DpadUp),
          "mapa de SDL aplicado (b0 = A, +a3 = RT, a1~ invertido)");
    hid::Mapping none;
    check(!hid::parseMapping("", none) && !hid::parseMapping("solo,nombre,platform:Windows", none),
          "mapa vacio o sin controles: no vale");
}

}  // namespace

int main() {
    testValues();
    testTriggers();
    testContexts();
    testJson();
    testScriptApi();
    testXr();
    testGenericHid();
    std::printf("\n%d/%d comprobaciones correctas\n", checks - failures, checks);
    return failures == 0 ? 0 : 1;
}
