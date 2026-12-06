// Navegacion de la interfaz con teclado y mando (UI 3.0), como la de los
// Selectable de uGUI: un elemento seleccionado por vez; las direcciones
// llevan al vecino (automatico: el mas cercano en esa direccion con la
// puntuacion de Unity, producto escalar / distancia al cuadrado desde el
// borde; o explicito con UINavigation), enviar pulsa y cancelar sube por los
// padres. Solo en los Canvas con `navigation`; sin ellos no cuesta nada.

#include "CramionCore/ui/UI.h"

#include "CramionCore/cvar/CVar.h"

#include <CramionDM/Input.h>

#include <algorithm>
#include <cmath>
#include <limits>

namespace cramion::ui {

using core::Vec2;

namespace {

cvar::CVar<float> g_repeat_delay("ui.NavRepeatDelay", 0.4f,
                                 "Interfaz: segundos manteniendo una direccion (teclas, cruceta o stick) antes de repetir",
                                 cvar::Saved, 0.05f, 3.0f);
cvar::CVar<float> g_repeat_rate("ui.NavRepeatRate", 0.1f, "Interfaz: segundos entre repeticiones al mantener una direccion",
                                cvar::Saved, 0.02f, 1.0f);
cvar::CVar<float> g_stick_threshold("ui.NavStickThreshold", 0.5f,
                                    "Interfaz: cuanto hay que mover el stick izquierdo para navegar (0..1)", cvar::Saved,
                                    0.1f, 0.95f);

// Arriba, abajo, izquierda, derecha en la pantalla (y hacia abajo).
constexpr Vec2 kDirections[4] = {{0.0f, -1.0f}, {0.0f, 1.0f}, {-1.0f, 0.0f}, {1.0f, 0.0f}};

int opposite(int d) { return d ^ 1; }

UiRect boxOf(const UiRect& rect, bool transformed, const UiXform& xform) {
    return transformed ? transformedBounds(rect, xform) : rect;
}

Vec2 centerOf(const UiRect& r) { return Vec2{r.x + r.w * 0.5f, r.y + r.h * 0.5f}; }

}  // namespace

UiNavInput UiNavRepeat::step(bool up, bool down, bool left, bool right, float dt, float delay, float rate) {
    UiNavInput out;
    const bool now[4] = {up, down, left, right};
    bool* fire[4] = {&out.up, &out.down, &out.left, &out.right};
    for (std::size_t i = 0; i < 4; ++i) {
        if (!now[i]) {
            held[i] = -1.0f;
            continue;
        }
        if (held[i] < 0.0f) {
            held[i] = 0.0f;
            next[i] = std::max(delay, 0.0f);
            *fire[i] = true;
            continue;
        }
        held[i] += std::max(dt, 0.0f);
        if (held[i] >= next[i]) {
            *fire[i] = true;
            next[i] += std::max(rate, 0.01f);
            if (next[i] < held[i]) next[i] = held[i] + std::max(rate, 0.01f);  // un tiron: sin rafaga
        }
    }
    return out;
}

UiNavInput navigationFromInput(const dm::Input& input, UiNavRepeat& repeat, float dt, bool wasd, const UiNavInput& extra) {
    using dm::GamepadAxis;
    using dm::GamepadButton;
    using dm::Key;
    const float t = g_stick_threshold.get();
    const float sx = input.gamepadAxis(GamepadAxis::LeftX);
    const float sy = input.gamepadAxis(GamepadAxis::LeftY);  // + = arriba
    const bool up = input.isKeyDown(Key::Up) || (wasd && input.isKeyDown(Key::W)) ||
                    input.isGamepadButtonDown(GamepadButton::DpadUp) || sy > t || extra.up;
    const bool down = input.isKeyDown(Key::Down) || (wasd && input.isKeyDown(Key::S)) ||
                      input.isGamepadButtonDown(GamepadButton::DpadDown) || sy < -t || extra.down;
    const bool left = input.isKeyDown(Key::Left) || (wasd && input.isKeyDown(Key::A)) ||
                      input.isGamepadButtonDown(GamepadButton::DpadLeft) || sx < -t || extra.left;
    const bool right = input.isKeyDown(Key::Right) || (wasd && input.isKeyDown(Key::D)) ||
                       input.isGamepadButtonDown(GamepadButton::DpadRight) || sx > t || extra.right;
    UiNavInput nav = repeat.step(up, down, left, right, dt, g_repeat_delay.get(), g_repeat_rate.get());
    nav.submit = input.isKeyPressed(Key::Enter) || input.isKeyPressed(Key::Space) ||
                 input.isGamepadButtonPressed(GamepadButton::A) || extra.submit;
    nav.cancel = input.isKeyPressed(Key::Escape) || input.isGamepadButtonPressed(GamepadButton::B) || extra.cancel;
    return nav;
}

bool UiSystem::navigationCanvas(entt::entity canvas) const {
    return canvas != entt::null &&
           std::find(frame_nav_canvases_.begin(), frame_nav_canvases_.end(), canvas) != frame_nav_canvases_.end();
}

bool UiSystem::selectable(ecs::World& world, const Laid& l) const {
    const entt::registry& r = world.registry();
    if (!l.interactable || l.rect.w <= 0.0f || l.rect.h <= 0.0f || !r.valid(l.entity)) return false;
    // Escala 0 (suya o de un padre: un menu escondido con un tween): ni se ve
    // ni recibe el raton, asi que tampoco se selecciona.
    if (l.shape != nullptr && l.shape->empty()) return false;
    const Navigation* nav = r.try_get<Navigation>(l.entity);
    if (nav != nullptr && nav->mode == NavigationMode::None) return false;
    if (const Button* b = r.try_get<Button>(l.entity)) return b->interactable;
    if (const Toggle* t = r.try_get<Toggle>(l.entity)) return t->interactable;
    if (const Slider* s = r.try_get<Slider>(l.entity)) return s->interactable;
    if (const InputField* f = r.try_get<InputField>(l.entity)) return f->interactable;
    if (const Dropdown* d = r.try_get<Dropdown>(l.entity)) return d->interactable;
    return nav != nullptr;
}

entt::entity UiSystem::findNeighbor(ecs::World& world, const Laid& from, int direction) const {
    const Navigation* nav = world.registry().try_get<Navigation>(from.entity);
    const NavigationMode mode = nav != nullptr ? nav->mode : NavigationMode::Automatic;
    if (mode == NavigationMode::None || direction < 0 || direction > 3) return entt::null;
    if (mode == NavigationMode::Explicit) {
        const Uuid& id = direction == 0 ? nav->up : direction == 1 ? nav->down : direction == 2 ? nav->left : nav->right;
        if (!id.valid()) return entt::null;
        const ecs::Entity target = world.find(id);
        if (!target.valid()) return entt::null;
        const Laid* tl = laidOf(target.handle());
        return tl != nullptr && selectable(world, *tl) ? target.handle() : entt::entity{entt::null};
    }
    if (mode == NavigationMode::Horizontal && direction < 2) return entt::null;
    if (mode == NavigationMode::Vertical && direction >= 2) return entt::null;
    const Vec2 dir = kDirections[direction];
    const UiRect box = boxOf(from.rect, from.transformed, from.xform);
    const Vec2 center = centerOf(box);
    // Desde el punto del borde en esa direccion (como Selectable.FindSelectable).
    const Vec2 edge{center.x + dir.x * box.w * 0.5f, center.y + dir.y * box.h * 0.5f};
    entt::entity best = entt::null;
    float best_score = 0.0f;
    for (const Laid& l : laid_) {
        if (l.entity == from.entity || l.canvas != from.canvas || !selectable(world, l)) continue;
        const Vec2 c = centerOf(boxOf(l.rect, l.transformed, l.xform));
        const Vec2 v{c.x - edge.x, c.y - edge.y};
        const float dot = v.x * dir.x + v.y * dir.y;
        if (dot <= 0.0f) continue;
        const float score = dot / std::max(v.x * v.x + v.y * v.y, 1e-6f);
        if (score > best_score) {
            best_score = score;
            best = l.entity;
        }
    }
    if (best == entt::null && nav != nullptr && nav->wrap) {
        // Al otro extremo: el mas lejos en la direccion contraria y, a la par,
        // el mas alineado (en una rejilla, el de la misma fila o columna).
        float best_wrap = -std::numeric_limits<float>::max();
        for (const Laid& l : laid_) {
            if (l.entity == from.entity || l.canvas != from.canvas || !selectable(world, l)) continue;
            const Vec2 c = centerOf(boxOf(l.rect, l.transformed, l.xform));
            const Vec2 v{c.x - center.x, c.y - center.y};
            const float along = v.x * dir.x + v.y * dir.y;
            const float across = std::abs(v.x * dir.y - v.y * dir.x);
            const float score = -along - 0.5f * across;
            if (along < 0.0f && score > best_wrap) {
                best_wrap = score;
                best = l.entity;
            }
        }
    }
    return best;
}

entt::entity UiSystem::firstSelectable(ecs::World& world, entt::entity canvas) const {
    const Canvas* cv = world.registry().valid(canvas) ? world.registry().try_get<Canvas>(canvas) : nullptr;
    if (cv == nullptr) return entt::null;
    if (cv->first_selected.valid()) {
        const ecs::Entity first = world.find(cv->first_selected);
        if (first.valid()) {
            const Laid* fl = laidOf(first.handle());
            if (fl != nullptr && fl->canvas == canvas && selectable(world, *fl)) return first.handle();
        }
    }
    // Sin primero (o no se puede elegir): el de arriba a la izquierda.
    entt::entity best = entt::null;
    UiRect best_box;
    for (const Laid& l : laid_) {
        if (l.canvas != canvas || !selectable(world, l)) continue;
        const UiRect b = boxOf(l.rect, l.transformed, l.xform);
        if (best == entt::null || b.y < best_box.y - 1.0f || (std::abs(b.y - best_box.y) <= 1.0f && b.x < best_box.x)) {
            best = l.entity;
            best_box = b;
        }
    }
    return best;
}

void UiSystem::setSelected(ecs::World& world, entt::entity entity) {
    if (entity == selected_) return;
    UiInput none;
    none.mouse_x = none.mouse_y = -1.0f;
    const entt::entity old = selected_;
    selected_ = entity;
    if (old != entt::null && world.registry().valid(old)) pointerEvent(world, old, &EventTrigger::on_deselect, none, 0, entity);
    if (entity != entt::null) pointerEvent(world, entity, &EventTrigger::on_select, none, 0, old);
}

bool UiSystem::select(ecs::World& world, entt::entity entity) {
    if (entity == entt::null) {
        pending_select_ = entt::null;
        setSelected(world, entt::null);
        return true;
    }
    if (!world.registry().valid(entity)) return false;
    const Laid* l = laidOf(entity);
    if (l == nullptr) {
        // Aun sin colocar: su Canvas (o un padre) se acaba de activar, como al
        // abrir un menu y elegir su boton en el mismo Update. Se elige en el
        // siguiente update, si entonces se puede.
        const ecs::Entity e = world.wrap(entity);
        ecs::Entity root;
        for (ecs::Entity p = e; p.valid(); p = p.parent()) {
            if (p.has<Canvas>()) root = p;
        }
        if (!e.has<RectTransform>() || !e.activeInHierarchy() || !root.valid() ||
            root.get<Canvas>().render_mode == RenderMode::WorldSpace) {
            return false;
        }
        pending_select_ = entity;
        return true;
    }
    if (!selectable(world, *l)) return false;
    pending_select_ = entt::null;
    setSelected(world, entity);
    nav_highlight_ = true;
    scrollIntoView(world, entity);
    return true;
}

void UiSystem::bubbleEvent(ecs::World& world, entt::entity from, std::string EventTrigger::*method, const UiInput& input) {
    if (from == entt::null || !world.registry().valid(from)) return;
    for (ecs::Entity p = world.wrap(from); p.valid(); p = p.parent()) {
        const EventTrigger* t = p.tryGet<EventTrigger>();
        if (t != nullptr && !(t->*method).empty()) {
            pointerEvent(world, p.handle(), method, input, 0, from);
            return;
        }
        if (p.has<Canvas>()) break;
    }
}

void UiSystem::scrollIntoView(ecs::World& world, entt::entity entity) {
    const Laid* el = laidOf(entity);
    if (el == nullptr) return;
    for (ecs::Entity p = world.wrap(entity).parent(); p.valid(); p = p.parent()) {
        ScrollView* sv = p.tryGet<ScrollView>();
        if (sv == nullptr) {
            if (p.has<Canvas>()) break;
            continue;
        }
        const Laid* sl = laidOf(p.handle());
        if (sl == nullptr) break;
        // Los dos rectangulos sin giro, en pixeles del Canvas.
        const float s = std::max(sl->scale, 1e-3f);
        const UiRect& v = sl->rect;
        const UiRect& r = el->rect;
        if (sv->vertical) {
            if (r.y < v.y) sv->scroll.y -= (v.y - r.y) / s;
            else if (r.y + r.h > v.y + v.h) sv->scroll.y += std::min(r.y + r.h - (v.y + v.h), r.y - v.y) / s;
        }
        if (sv->horizontal) {
            if (r.x < v.x) sv->scroll.x -= (v.x - r.x) / s;
            else if (r.x + r.w > v.x + v.w) sv->scroll.x += std::min(r.x + r.w - (v.x + v.w), r.x - v.x) / s;
        }
        sv->scroll.x = std::max(sv->scroll.x, 0.0f);
        sv->scroll.y = std::max(sv->scroll.y, 0.0f);
        sv->velocity = Vec2{};
        break;
    }
}

void UiSystem::updateNavigation(ecs::World& world, const UiNavInput& nav, bool was_typing) {
    entt::registry& r = world.registry();
    // Un Canvas con navegacion que aparece: su primer seleccionado.
    bool appeared = false;
    for (const entt::entity c : frame_nav_canvases_) {
        if (std::find(nav_canvases_.begin(), nav_canvases_.end(), c) != nav_canvases_.end()) continue;
        appeared = true;
        if (!r.get<Canvas>(c).first_selected.valid()) continue;
        const entt::entity first = firstSelectable(world, c);
        if (first != entt::null) {
            setSelected(world, first);
            nav_highlight_ = true;
        }
    }
    nav_canvases_ = frame_nav_canvases_;
    // UI.select de un control que aun no estaba colocado (gana al primer
    // seleccionado): ahora, si se puede. Acaba de aparecer, como un Canvas
    // nuevo: este frame no se navega.
    if (pending_select_ != entt::null) {
        const entt::entity p = pending_select_;
        pending_select_ = entt::null;
        const Laid* pl = r.valid(p) ? laidOf(p) : nullptr;
        if (pl != nullptr && selectable(world, *pl)) {
            setSelected(world, p);
            nav_highlight_ = true;
            scrollIntoView(world, p);
            appeared = true;
        }
    }
    // El seleccionado ya no se ve o no responde: el primero del Canvas con
    // navegacion de mas arriba que tenga uno (cerrar un submenu vuelve al menu).
    if (selected_ != entt::null) {
        const Laid* sl = r.valid(selected_) ? laidOf(selected_) : nullptr;
        if (sl == nullptr || !selectable(world, *sl)) {
            entt::entity fallback = entt::null;
            for (auto it = frame_nav_canvases_.rbegin(); it != frame_nav_canvases_.rend() && fallback == entt::null; ++it) {
                if (r.get<Canvas>(*it).first_selected.valid()) fallback = firstSelectable(world, *it);
            }
            setSelected(world, fallback);
        }
    }
    // En el frame en que aparece un Canvas con navegacion (o el control que
    // se eligio con UI.select antes de verse) no se navega: la tecla que lo
    // abrio (el Escape de la pausa, aunque ya hubiera otro Canvas con
    // navegacion) no le llega como Cancelar.
    if (!nav.any() || frame_nav_canvases_.empty() || appeared) return;
    UiInput none;
    none.mouse_x = none.mouse_y = -1.0f;
    // Escribiendo: el teclado es del campo (Escape le quita el foco).
    if (was_typing) {
        if (nav.cancel && focused_ != entt::null) {
            focused_ = entt::null;
            ignore_enter_ = false;
        }
        return;
    }
    nav_highlight_ = true;
    // Lista abierta de un desplegable: arriba/abajo, enviar elige, cancelar cierra.
    if (open_dropdown_ != entt::null) {
        Dropdown* d = r.valid(open_dropdown_) ? r.try_get<Dropdown>(open_dropdown_) : nullptr;
        if (d != nullptr && d->open) {
            const int count = static_cast<int>(d->options.size());
            if (dropdown_nav_ < 0 || dropdown_nav_ >= count) dropdown_nav_ = std::clamp(d->value, 0, std::max(count - 1, 0));
            if (nav.up) dropdown_nav_ = std::max(dropdown_nav_ - 1, 0);
            if (nav.down) dropdown_nav_ = std::min(dropdown_nav_ + 1, std::max(count - 1, 0));
            const int visible = std::clamp(d->max_visible, 1, std::max(count, 1));
            if (static_cast<float>(dropdown_nav_) < d->list_scroll) d->list_scroll = static_cast<float>(dropdown_nav_);
            if (static_cast<float>(dropdown_nav_) >= d->list_scroll + static_cast<float>(visible)) {
                d->list_scroll = static_cast<float>(dropdown_nav_ - visible + 1);
            }
            if (nav.submit && count > 0) {
                pickDropdown(world, open_dropdown_, *d, dropdown_nav_);
            } else if (nav.cancel) {
                d->open = false;
                open_dropdown_ = entt::null;
            }
            return;
        }
        open_dropdown_ = entt::null;
    }
    if (selected_ == entt::null) {
        if (nav.up || nav.down || nav.left || nav.right || nav.submit) {
            for (auto it = frame_nav_canvases_.rbegin(); it != frame_nav_canvases_.rend(); ++it) {
                const entt::entity first = firstSelectable(world, *it);
                if (first == entt::null) continue;
                setSelected(world, first);
                scrollIntoView(world, first);
                break;
            }
        } else if (nav.cancel) {
            bubbleEvent(world, frame_nav_canvases_.back(), &EventTrigger::on_cancel, none);
        }
        return;
    }
    const Laid* sl = laidOf(selected_);
    if (sl == nullptr || !navigationCanvas(sl->canvas)) return;
    const bool dirs[4] = {nav.up, nav.down, nav.left, nav.right};
    bool used[4] = {false, false, false, false};
    // Slider: su eje (girado o no) cambia el valor; el otro, navega.
    if (Slider* s = r.try_get<Slider>(selected_); s != nullptr && s->interactable && s->max != s->min) {
        const Vec2 axis = sl->transformed ? sl->xform.applyVector(Vec2{1.0f, 0.0f}) : Vec2{1.0f, 0.0f};
        const bool horizontal = std::abs(axis.x) >= std::abs(axis.y);
        const int plus = horizontal ? (axis.x >= 0.0f ? 3 : 2) : (axis.y >= 0.0f ? 1 : 0);
        const float range = s->max - s->min;
        const float step = s->whole_numbers ? (range > 0.0f ? 1.0f : -1.0f) : range * 0.1f;
        const ecs::Entity e = world.wrap(selected_);
        if (dirs[plus]) setSlider(world, e, std::clamp((s->value + step - s->min) / range, 0.0f, 1.0f));
        if (dirs[opposite(plus)]) setSlider(world, e, std::clamp((s->value - step - s->min) / range, 0.0f, 1.0f));
        used[plus] = used[opposite(plus)] = true;
    }
    // Scroll View con UINavigation: las flechas lo desplazan mientras se pueda.
    if (ScrollView* sv = r.try_get<ScrollView>(selected_)) {
        const float s = std::max(sl->scale, 1e-3f);
        const float max_x = std::max(sv->content.x - sl->rect.w / s, 0.0f);
        const float max_y = std::max(sv->content.y - sl->rect.h / s, 0.0f);
        const float step = std::max(sv->wheel_speed, 1.0f);
        const auto scroll = [&](bool on, float& value, float delta, float max_value, int d) {
            if (!on || !dirs[d]) return;
            if ((delta < 0.0f && value <= 0.5f) || (delta > 0.0f && value >= max_value - 0.5f)) return;  // ya en el borde
            value = std::clamp(value + delta, 0.0f, max_value);
            used[d] = true;
        };
        scroll(sv->vertical, sv->scroll.y, -step, max_y, 0);
        scroll(sv->vertical, sv->scroll.y, step, max_y, 1);
        scroll(sv->horizontal, sv->scroll.x, -step, max_x, 2);
        scroll(sv->horizontal, sv->scroll.x, step, max_x, 3);
        sv->velocity = Vec2{};
    }
    for (int d = 0; d < 4; ++d) {
        if (!dirs[d] || used[d]) continue;
        const entt::entity next = findNeighbor(world, *sl, d);
        if (next == entt::null) continue;
        setSelected(world, next);
        scrollIntoView(world, next);
        break;  // un paso por frame
    }
    if (nav.submit && selected_ != entt::null && r.valid(selected_)) {
        ecs::Entity e = world.wrap(selected_);
        if (InputField* f = e.tryGet<InputField>(); f != nullptr && f->interactable) {
            focus(world, selected_);  // ese Enter no lo envia
        } else {
            activate(world, e);
        }
        bubbleEvent(world, selected_, &EventTrigger::on_submit, none);
    }
    if (nav.cancel) bubbleEvent(world, selected_, &EventTrigger::on_cancel, none);
}

}  // namespace cramion::ui
