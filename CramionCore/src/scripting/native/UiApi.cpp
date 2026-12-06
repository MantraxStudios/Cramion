// Interfaz 3.0 en los scripts: tweens (Tween.*), la navegacion con teclado y
// mando (UI.select, UI.selected, UI.navigate), el ultimo evento del puntero
// (UI.pointerEvent, para los Visual Scripts) y propiedades de los elementos
// (Entity.uiRotation, uiScale, fillAmount, groupAlpha).
//
// Cada frame (fase Input) pasa a la interfaz la navegacion por defecto
// (flechas/WASD, Enter/Espacio, Escape; cruceta/stick, A/B) y la de las
// acciones UINavigate / UISubmit / UICancel (o Navigate / Submit / Cancel)
// si el proyecto las tiene; solo hace algo en los Canvas con navegacion.

#include "Modules.h"

#include "CramionCore/cvar/CVar.h"
#include "CramionCore/ui/Tween.h"
#include "CramionCore/ui/UI.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <memory>
#include <string>

namespace cramion::scripting::native {

namespace {

cvar::CVar<bool> g_nav_input("ui.NavigationInput", true,
                             "Interfaz: el teclado y el mando mueven la seleccion de los Canvas con navegacion (flechas, "
                             "Enter, Escape; cruceta, stick, A, B y las acciones UINavigate/UISubmit/UICancel)",
                             cvar::Saved);
cvar::CVar<bool> g_nav_wasd("ui.NavWasd", true, "Interfaz: WASD tambien navega (ademas de las flechas)", cvar::Saved);

struct UiApiState {
    ui::TweenSystem tweens;
    ui::UiNavRepeat repeat;
    std::chrono::steady_clock::time_point last{};
    bool has_last = false;
    float real_dt = 0.0f;
};

// Un metodo con nombre (onComplete = "OnLlego"): el Custom Event de los
// Visual Scripts del objeto y el mensaje de sus scripts de C++. Siempre a los
// dos: call_method_to_cpp es para los eventos de la interfaz, que el editor y
// el juego entregan a C++ por su cuenta (estos no pasan por ahi).
void sendMethod(Runtime& rt, ecs::Entity target, const std::string& method) {
    if (!target.valid() || method.empty()) return;
    const api::Value arg = rt.entityValue(target);
    for (const auto& fn : rt.hooks.event) fn(target, method, arg);
    if (rt.message_listener) {
        rt.message_listener(target, method,
                            rt.native.toJson(arg).dump(-1, ' ', false, nlohmann::json::error_handler_t::replace));
    }
}

// Lo que se llama al terminar: una funcion o el nombre de un metodo (del
// objeto `target` de las opciones o del que se anima).
std::function<void()> completion(Runtime& rt, const api::Value& fn, entt::entity owner) {
    if (fn.isFunction()) {
        return [&rt, fn] { rt.native.invoke(fn, {}); };
    }
    if (fn.isString() && !fn.asString().empty()) {
        const std::string method = fn.asString();
        return [&rt, method, owner] {
            if (rt.world != nullptr && owner != entt::null && rt.world->registry().valid(owner)) {
                sendMethod(rt, rt.world->wrap(owner), method);
            }
        };
    }
    return {};
}

struct Options {
    ui::TweenOptions tween;
    api::Value on_complete;
    entt::entity method_target = entt::null;
    api::Value from;
};

Options readOptions(const api::Value& v) {
    Options o;
    if (!v.isObject()) return o;
    if (const api::Value& ease = v["ease"]; ease.isString()) {
        if (!ui::easeFromName(ease.asString(), o.tween.ease)) {
            throw api::Error("Tween: no hay curva '" + ease.asString() + "' (linear, inQuad, outBack, inOutElastic...)");
        }
    }
    o.tween.delay = static_cast<float>(std::max(v["delay"].asNumber(0.0), 0.0));
    if (const api::Value& loops = v["loops"]; loops.isNumber()) {
        const double n = loops.asNumber();
        o.tween.loops = n < 0.0 ? -1 : std::max(1, static_cast<int>(std::lround(n)));
    }
    if (const api::Value& type = v["loopType"]; type.isString()) {
        const std::string t = lowerText(type.asString());
        o.tween.loop_type = t == "yoyo" || t == "pingpong" ? ui::TweenLoop::Yoyo : ui::TweenLoop::Restart;
    }
    o.tween.realtime = v["realtime"].truthy();
    o.tween.relative = v["relative"].truthy();
    o.on_complete = v["onComplete"];
    o.method_target = v["target"].asEntity();
    o.from = v["from"];
    return o;
}

// Un valor de los scripts como destino (o inicio) de una propiedad.
core::Vec4 targetValue(const api::Value& v, ui::TweenTarget what, bool ui_element) {
    using ui::TweenTarget;
    if (v.isVec3()) {
        const core::Vec3 p = v.asVec3();
        // Giro de la interfaz: el eje z de un Vec3 (los grados de la pantalla).
        if (what == TweenTarget::UiRotation) return core::Vec4{p.z, 0.0f, 0.0f, 0.0f};
        return core::Vec4{p.x, p.y, p.z, 0.0f};
    }
    if (v.isNumber()) {
        const auto n = static_cast<float>(v.asNumber());
        switch (what) {
            case TweenTarget::UiScale:
            case TweenTarget::Scale: return core::Vec4{n, n, n, 0.0f};  // uniforme
            case TweenTarget::Rotation: return core::Vec4{0.0f, n, 0.0f, 0.0f};  // 3D: un numero es el giro en Y
            case TweenTarget::Color: return core::Vec4{n, n, n, 0.0f};
            default: return core::Vec4{n, 0.0f, 0.0f, 0.0f};
        }
    }
    (void)ui_element;
    throw api::Error("Tween: el valor tiene que ser un numero o un Vec3");
}

}  // namespace

void registerUiApi(Runtime& rt) {
    auto state = std::make_shared<UiApiState>();
    api::NativeApi& n = rt.native;

    // --- Tweens ---
    // Uno de una propiedad de una entidad (interfaz si tiene RectTransform).
    const auto add_tween = [&rt, state](api::Call& c, ui::TweenTarget ui_what, ui::TweenTarget world_what) -> api::Value {
        const ecs::Entity e = rt.entityArg(c, 0);
        if (!e.valid()) throw api::Error("Tween: falta la entidad");
        const bool ui_element = e.has<ui::RectTransform>();
        const ui::TweenTarget what = ui_element ? ui_what : world_what;
        Options o = readOptions(c.arg(3));
        if (!o.from.isNil()) {
            o.tween.has_from = true;
            o.tween.from = targetValue(o.from, what, ui_element);
        }
        const core::Vec4 to = targetValue(c.arg(1), what, ui_element);
        const ui::TweenId id = state->tweens.tween(e.handle(), what, to, static_cast<float>(c.number(2, 0.3)), o.tween);
        const entt::entity owner = o.method_target != entt::null ? o.method_target : e.handle();
        if (auto done = completion(rt, o.on_complete, owner)) state->tweens.onComplete(id, std::move(done));
        return api::Value(static_cast<double>(id));
    };
    const std::string options_doc =
        "opciones: {ease = \"outQuad\", delay, loops (-1 sin fin), loopType = \"yoyo\", realtime, relative, from, "
        "onComplete = function o \"Metodo\", target}";
    n.function("Tween.move",
               [add_tween](api::Call& c) { return add_tween(c, ui::TweenTarget::UiPosition, ui::TweenTarget::Position); },
               {"entidad, destino, segundos, opciones",
                "mueve un elemento de la interfaz (su posicion del RectTransform: Vec3(x, y, 0)) o un objeto (posicion "
                "local) en esos segundos (0.3 por defecto); " + options_doc,
                "id"});
    n.function("Tween.scale",
               [add_tween](api::Call& c) { return add_tween(c, ui::TweenTarget::UiScale, ui::TweenTarget::Scale); },
               {"entidad, destino, segundos, opciones",
                "escala (un numero = uniforme, o Vec3) de un elemento de la interfaz o de un objeto: "
                "Tween.scale(boton, 1.2, 0.2, {loops = 2, loopType = \"yoyo\"})", "id"});
    n.function("Tween.rotate",
               [add_tween](api::Call& c) { return add_tween(c, ui::TweenTarget::UiRotation, ui::TweenTarget::Rotation); },
               {"entidad, destino, segundos, opciones",
                "gira: la interfaz en grados (o Vec3.z); un objeto, a esos angulos (Vec3; un numero = Y)", "id"});
    n.function("Tween.size",
               [add_tween](api::Call& c) { return add_tween(c, ui::TweenTarget::UiSize, ui::TweenTarget::UiSize); },
               {"entidad, destino, segundos, opciones", "tamano del RectTransform: Vec3(ancho, alto, 0)", "id"});
    n.function("Tween.alpha",
               [add_tween](api::Call& c) { return add_tween(c, ui::TweenTarget::Alpha, ui::TweenTarget::Alpha); },
               {"entidad, destino, segundos, opciones",
                "opacidad (0..1): la de su UICanvasGroup (todo lo de dentro) o la de su UIImage/UIText (a un elemento "
                "de la interfaz o un Canvas sin ninguno le pone un grupo)",
                "id"});
    n.function("Tween.color",
               [add_tween](api::Call& c) { return add_tween(c, ui::TweenTarget::Color, ui::TweenTarget::Color); },
               {"entidad, color, segundos, opciones", "color de su UIImage o UIText: Vec3(r, g, b)", "id"});
    n.function(
        "Tween.value",
        [&rt, state](api::Call& c) -> api::Value {
            Options o = readOptions(c.arg(4));
            const api::Value fn = c.arg(3);
            if (!fn.isFunction()) throw api::Error("Tween.value: falta la funcion que recibe el valor");
            const entt::entity owner = o.method_target;
            const ui::TweenId id = state->tweens.value(
                static_cast<float>(c.number(0)), static_cast<float>(c.number(1)), static_cast<float>(c.number(2, 0.3)),
                [&rt, fn](float v) { rt.native.invoke(fn, {api::Value(v)}); }, o.tween, owner);
            if (auto done = completion(rt, o.on_complete, owner)) state->tweens.onComplete(id, std::move(done));
            return api::Value(static_cast<double>(id));
        },
        {"desde, hasta, segundos, function(v) end, opciones",
         "un numero de un valor a otro (la funcion lo recibe cada frame); con target, se para si ese objeto se destruye",
         "id"});
    n.function(
        "Tween.sequence",
        [state](api::Call& c) -> api::Value {
            const Options o = readOptions(c.arg(0));
            return api::Value(static_cast<double>(state->tweens.sequence(o.tween)));
        },
        {"opciones",
         "secuencia vacia (retraso, bucles y tiempo real del conjunto, p. ej. {loops = -1, loopType = \"yoyo\"}): "
         "append/join/insert/interval/callback",
         "id"});
    const auto id_arg = [](const api::Call& c, std::size_t i) { return static_cast<ui::TweenId>(std::max(c.integer(i, 0), 0LL)); };
    n.function(
        "Tween.append",
        [state, id_arg](api::Call& c) { return api::Value(state->tweens.append(id_arg(c, 0), id_arg(c, 1))); },
        {"secuencia, tween", "el tween va despues de todo lo anterior", "bool"});
    n.function(
        "Tween.join", [state, id_arg](api::Call& c) { return api::Value(state->tweens.join(id_arg(c, 0), id_arg(c, 1))); },
        {"secuencia, tween", "el tween va a la vez que lo ultimo anadido", "bool"});
    n.function(
        "Tween.insert",
        [state, id_arg](api::Call& c) {
            return api::Value(state->tweens.insert(id_arg(c, 0), static_cast<float>(c.number(1)), id_arg(c, 2)));
        },
        {"secuencia, segundo, tween", "el tween empieza en ese segundo de la secuencia", "bool"});
    n.function(
        "Tween.interval",
        [state, id_arg](api::Call& c) {
            return api::Value(state->tweens.appendInterval(id_arg(c, 0), static_cast<float>(c.number(1))));
        },
        {"secuencia, segundos", "una espera al final de la secuencia", "bool"});
    n.function(
        "Tween.callback",
        [&rt, state, id_arg](api::Call& c) {
            auto fn = completion(rt, c.arg(1), c.entity(2));
            if (!fn) throw api::Error("Tween.callback: falta la funcion");
            return api::Value(state->tweens.appendCallback(id_arg(c, 0), std::move(fn)));
        },
        {"secuencia, function() end, objeto", "una llamada en ese punto de la secuencia (o \"Metodo\" de ese objeto)",
         "bool"});
    n.function(
        "Tween.onComplete",
        [&rt, state, id_arg](api::Call& c) {
            auto fn = completion(rt, c.arg(1), c.entity(2));
            if (!fn) throw api::Error("Tween.onComplete: falta la funcion");
            return api::Value(state->tweens.onComplete(id_arg(c, 0), std::move(fn)));
        },
        {"id, function() end, objeto",
         "al terminar (o \"Metodo\" de ese objeto; no si se para con kill o porque su objeto se destruye)", "bool"});
    n.function(
        "Tween.kill",
        [&rt, state, id_arg](api::Call& c) {
            return api::Value(state->tweens.kill(id_arg(c, 0), c.boolean(1, false), rt.world));
        },
        {"id, completar", "lo para (completar = true: salta al final y llama a onComplete)", "bool"});
    n.function(
        "Tween.killAll",
        [&rt, state](api::Call& c) {
            const entt::entity e = c.has(0) ? rt.entityArg(c, 0).handle() : entt::entity{entt::null};
            return api::Value(state->tweens.killAll(e));
        },
        {"entidad", "para los tweens de esa entidad (sin entidad: todos)", "numero"});
    n.function(
        "Tween.pause", [state, id_arg](api::Call& c) { return api::Value(state->tweens.pause(id_arg(c, 0))); },
        {"id", "lo pausa (uno de una secuencia: la secuencia)", "bool"});
    n.function(
        "Tween.resume", [state, id_arg](api::Call& c) { return api::Value(state->tweens.resume(id_arg(c, 0))); },
        {"id", "sigue tras pause", "bool"});
    n.function(
        "Tween.isPlaying", [state, id_arg](api::Call& c) { return api::Value(state->tweens.isPlaying(id_arg(c, 0))); },
        {"id", "existe y no esta en pausa", "bool"});
    n.function(
        "Tween.count", [state](api::Call&) { return api::Value(static_cast<double>(state->tweens.count())); },
        {"", "tweens y secuencias vivos", "numero"});
    n.function(
        "Tween.evaluate",
        [](api::Call& c) {
            ui::Ease e = ui::Ease::Linear;
            if (!ui::easeFromName(c.string(0), e)) throw api::Error("Tween.evaluate: no hay curva '" + c.string(0) + "'");
            return api::Value(ui::ease(e, static_cast<float>(c.number(1))));
        },
        {"curva, t", "la curva (\"outBounce\", \"inOutSine\"...) en t (0..1): para animar a mano", "numero"});
    // Avanzan despues de los Update de los scripts (con el tiempo del juego o el real).
    rt.onFrame(Phase::Update, [&rt, state](float dt) {
        if (rt.world == nullptr || state->tweens.count() == 0) return;
        state->tweens.update(*rt.world, dt, state->real_dt);
    });
    rt.onStop([state](bool) { state->tweens.clear(); });

    // --- Navegacion con teclado y mando ---
    n.function(
        "UI.select",
        [&rt](api::Call& c) {
            if (rt.ui == nullptr || rt.world == nullptr) return api::Value(false);
            const ecs::Entity e = rt.entityArg(c, 0);
            return api::Value(rt.ui->select(*rt.world, e.valid() ? e.handle() : entt::entity{entt::null}));
        },
        {"control",
         "selecciona un control para el teclado y el mando (se ve su contorno; si su Canvas se acaba de activar, en el "
         "siguiente frame de la interfaz); nil quita la seleccion",
         "bool"});
    n.function(
        "UI.selected",
        [&rt](api::Call&) {
            const entt::entity e = rt.ui != nullptr ? rt.ui->selected() : entt::entity{entt::null};
            return e != entt::null ? rt.entityValue(e) : api::Value{};
        },
        {"", "el elemento seleccionado con el teclado o el mando", "Entity o nil"});
    n.function(
        "UI.navigate",
        [&rt](api::Call& c) {
            if (rt.ui == nullptr) return api::Value(false);
            const std::string d = lowerText(c.string(0));
            ui::UiNavInput nav;
            if (d == "up" || d == "arriba") nav.up = true;
            else if (d == "down" || d == "abajo") nav.down = true;
            else if (d == "left" || d == "izquierda") nav.left = true;
            else if (d == "right" || d == "derecha") nav.right = true;
            else if (d == "submit" || d == "enviar") nav.submit = true;
            else if (d == "cancel" || d == "cancelar") nav.cancel = true;
            else return api::Value(false);
            rt.ui->setNavigationInput(nav);
            return api::Value(true);
        },
        {"direccion",
         "como pulsar \"up\", \"down\", \"left\", \"right\", \"submit\" o \"cancel\" (en el siguiente frame de la "
         "interfaz)",
         "bool"});
    n.function(
        "UI.pointerEvent",
        [&rt](api::Call&) -> api::Value {
            const ui::UiEvent* ev = rt.ui != nullptr ? rt.ui->lastPointerEvent() : nullptr;
            if (ev == nullptr) return {};
            api::Value out = api::Value::object();
            out.set("entity", rt.entityValue(ev->source));
            out.set("method", ev->method);
            out.set("position", core::Vec3{ev->position.x, ev->position.y, 0.0f});
            out.set("button", ev->button);
            out.set("wheel", ev->number);
            out.set("other", ev->other.valid() ? rt.entityValue(ev->other) : api::Value{});
            return out;
        },
        {"",
         "el evento de UIEventTrigger que se esta entregando (fuera de uno, el ultimo): {entity, method, position, button, "
         "wheel, other} (Visual Scripts)",
         "objeto o nil"});
    // Mientras se entrega un evento de la interfaz, UI.pointerEvent da ese (en
    // un frame llegan varios: soltar y clic, salir de uno y entrar en otro).
    // Delante de todos: el de los Visual Scripts se registra antes.
    rt.hooks.event.insert(rt.hooks.event.begin(),
                          [&rt](ecs::Entity target, const std::string& method, const api::Value& arg) {
                              if (rt.ui != nullptr) rt.ui->markPointerEvent(target.handle(), method, arg.asEntity());
                          });
    // La navegacion por defecto y la de las acciones, a la interfaz.
    rt.onFrame(Phase::Input, [&rt, state](float) {
        const auto now = std::chrono::steady_clock::now();
        state->real_dt =
            state->has_last ? std::clamp(std::chrono::duration<float>(now - state->last).count(), 0.0f, 0.25f) : 0.0f;
        state->last = now;
        state->has_last = true;
        if (rt.ui == nullptr || rt.input == nullptr || !g_nav_input.get()) return;
        // Sin Canvas con navegacion no se lee nada (ni acciones ni mando); una
        // direccion mantenida empieza de cero cuando aparezca uno.
        if (!rt.ui->hasNavigation()) {
            state->repeat = ui::UiNavRepeat{};
            return;
        }
        ui::UiNavInput extra;
        for (const char* name : {"UINavigate", "Navigate"}) {
            if (const input::ActionState* s = rt.actions.state(name)) {
                extra.right = extra.right || s->value.x > 0.5f;
                extra.left = extra.left || s->value.x < -0.5f;
                extra.up = extra.up || s->value.y > 0.5f;
                extra.down = extra.down || s->value.y < -0.5f;
            }
        }
        for (const char* name : {"UISubmit", "Submit"}) {
            if (const input::ActionState* s = rt.actions.state(name)) extra.submit = extra.submit || (s->events & input::EventStarted) != 0;
        }
        for (const char* name : {"UICancel", "Cancel"}) {
            if (const input::ActionState* s = rt.actions.state(name)) extra.cancel = extra.cancel || (s->events & input::EventStarted) != 0;
        }
        const ui::UiNavInput nav = ui::navigationFromInput(*rt.input, state->repeat, state->real_dt, g_nav_wasd.get(), extra);
        if (nav.any()) rt.ui->setNavigationInput(nav);
    });

    // --- Propiedades de los elementos ---
    n.property(
        "Entity", "uiRotation",
        [&rt](api::Call& c) -> api::Value {
            const auto* t = rt.selfEntity(c).tryGet<ui::RectTransform>();
            return t != nullptr ? t->rotation : 0.0f;
        },
        [&rt](api::Call& c) -> api::Value {
            if (auto* t = rt.selfEntity(c).tryGet<ui::RectTransform>()) t->rotation = static_cast<float>(c.number(0));
            return {};
        },
        {"", "giro del RectTransform (grados, sobre el pivote; lo heredan los hijos)", "numero"}, true);
    n.property(
        "Entity", "uiScale",
        [&rt](api::Call& c) -> api::Value {
            const auto* t = rt.selfEntity(c).tryGet<ui::RectTransform>();
            return t != nullptr ? core::Vec3{t->scale.x, t->scale.y, 1.0f} : core::Vec3{1.0f, 1.0f, 1.0f};
        },
        [&rt](api::Call& c) -> api::Value {
            if (auto* t = rt.selfEntity(c).tryGet<ui::RectTransform>()) {
                const api::Value& v = c.arg(0);
                if (v.isNumber()) {
                    const auto k = static_cast<float>(v.asNumber());
                    t->scale = core::Vec2{k, k};
                } else {
                    const core::Vec3 s = c.vec3(0);
                    t->scale = core::Vec2{s.x, s.y};
                }
            }
            return {};
        },
        {"", "escala del RectTransform (Vec3: x, y; un numero = uniforme)", "Vec3"}, true);
    n.property(
        "Entity", "fillAmount",
        [&rt](api::Call& c) -> api::Value {
            const auto* i = rt.selfEntity(c).tryGet<ui::Image>();
            return i != nullptr ? i->fill_amount : 1.0f;
        },
        [&rt](api::Call& c) -> api::Value {
            if (auto* i = rt.selfEntity(c).tryGet<ui::Image>()) {
                i->fill_amount = std::clamp(static_cast<float>(c.number(0)), 0.0f, 1.0f);
            }
            return {};
        },
        {"", "relleno de su UIImage (0..1; con Relleno horizontal, vertical o radial)", "numero"}, true);
    n.property(
        "Entity", "groupAlpha",
        [&rt](api::Call& c) -> api::Value {
            const auto* g = rt.selfEntity(c).tryGet<ui::CanvasGroup>();
            return g != nullptr ? g->alpha : 1.0f;
        },
        [&rt](api::Call& c) -> api::Value {
            ecs::Entity e = rt.selfEntity(c);
            const float a = std::clamp(static_cast<float>(c.number(0)), 0.0f, 1.0f);
            if (auto* g = e.tryGet<ui::CanvasGroup>()) {
                g->alpha = a;
            } else if (a < 1.0f && (e.has<ui::RectTransform>() || e.has<ui::Canvas>())) {
                e.add<ui::CanvasGroup>().alpha = a;  // solo a la interfaz (no a un objeto 3D)
            }
            return {};
        },
        {"", "opacidad de su UICanvasGroup (todo lo de dentro; a un elemento de la interfaz o un Canvas sin grupo se le pone)",
         "numero"},
        true);
}

}  // namespace cramion::scripting::native
