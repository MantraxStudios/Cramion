#include "CramionCore/ui/Tween.h"

#include "CramionCore/ui/UI.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <limits>

namespace cramion::ui {

using core::Vec4;

namespace {

constexpr float kPi = 3.14159265358979323846f;

float outBounce(float t) {
    constexpr float n1 = 7.5625f;
    constexpr float d1 = 2.75f;
    if (t < 1.0f / d1) return n1 * t * t;
    if (t < 2.0f / d1) {
        t -= 1.5f / d1;
        return n1 * t * t + 0.75f;
    }
    if (t < 2.5f / d1) {
        t -= 2.25f / d1;
        return n1 * t * t + 0.9375f;
    }
    t -= 2.625f / d1;
    return n1 * t * t + 0.984375f;
}

struct EaseName {
    Ease ease;
    const char* name;  // como se escribe en los scripts
    const char* key;   // en minusculas, sin "ease" ni separadores
};
constexpr std::array<EaseName, static_cast<std::size_t>(Ease::Count)> kEaseNames = {{
    {Ease::Linear, "linear", "linear"},
    {Ease::InSine, "inSine", "insine"},
    {Ease::OutSine, "outSine", "outsine"},
    {Ease::InOutSine, "inOutSine", "inoutsine"},
    {Ease::InQuad, "inQuad", "inquad"},
    {Ease::OutQuad, "outQuad", "outquad"},
    {Ease::InOutQuad, "inOutQuad", "inoutquad"},
    {Ease::InCubic, "inCubic", "incubic"},
    {Ease::OutCubic, "outCubic", "outcubic"},
    {Ease::InOutCubic, "inOutCubic", "inoutcubic"},
    {Ease::InQuart, "inQuart", "inquart"},
    {Ease::OutQuart, "outQuart", "outquart"},
    {Ease::InOutQuart, "inOutQuart", "inoutquart"},
    {Ease::InExpo, "inExpo", "inexpo"},
    {Ease::OutExpo, "outExpo", "outexpo"},
    {Ease::InOutExpo, "inOutExpo", "inoutexpo"},
    {Ease::InBack, "inBack", "inback"},
    {Ease::OutBack, "outBack", "outback"},
    {Ease::InOutBack, "inOutBack", "inoutback"},
    {Ease::InElastic, "inElastic", "inelastic"},
    {Ease::OutElastic, "outElastic", "outelastic"},
    {Ease::InOutElastic, "inOutElastic", "inoutelastic"},
    {Ease::InBounce, "inBounce", "inbounce"},
    {Ease::OutBounce, "outBounce", "outbounce"},
    {Ease::InOutBounce, "inOutBounce", "inoutbounce"},
}};

int loopCount(const TweenOptions& o) { return o.loops < 0 ? -1 : std::max(o.loops, 1); }

Vec4 lerp4(const Vec4& a, const Vec4& b, float k) {
    return Vec4{a.x + (b.x - a.x) * k, a.y + (b.y - a.y) * k, a.z + (b.z - a.z) * k, a.w + (b.w - a.w) * k};
}

// Pierna (vuelta del bucle) y avance 0..1 dentro de ella, para `lt` segundos
// desde que empezo (sin el retraso). done: se acabaron los bucles.
void legOf(float lt, float duration, int loops, int& leg, float& t, bool& done) {
    done = false;
    if (duration <= 0.0f) {
        leg = loops > 0 ? loops - 1 : 0;
        t = 1.0f;
        done = loops > 0;
        return;
    }
    if (loops > 0 && lt >= duration * static_cast<float>(loops)) {
        leg = loops - 1;
        t = 1.0f;
        done = true;
        return;
    }
    leg = static_cast<int>(std::floor(std::max(lt, 0.0f) / duration));
    t = std::clamp((lt - static_cast<float>(leg) * duration) / duration, 0.0f, 1.0f);
}

}  // namespace

float ease(Ease e, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    constexpr float c1 = 1.70158f;
    constexpr float c2 = c1 * 1.525f;
    constexpr float c3 = c1 + 1.0f;
    constexpr float c4 = (2.0f * kPi) / 3.0f;
    constexpr float c5 = (2.0f * kPi) / 4.5f;
    switch (e) {
        case Ease::Linear: return t;
        case Ease::InSine: return 1.0f - std::cos(t * kPi * 0.5f);
        case Ease::OutSine: return std::sin(t * kPi * 0.5f);
        case Ease::InOutSine: return -(std::cos(kPi * t) - 1.0f) * 0.5f;
        case Ease::InQuad: return t * t;
        case Ease::OutQuad: return 1.0f - (1.0f - t) * (1.0f - t);
        case Ease::InOutQuad: return t < 0.5f ? 2.0f * t * t : 1.0f - std::pow(-2.0f * t + 2.0f, 2.0f) * 0.5f;
        case Ease::InCubic: return t * t * t;
        case Ease::OutCubic: return 1.0f - std::pow(1.0f - t, 3.0f);
        case Ease::InOutCubic: return t < 0.5f ? 4.0f * t * t * t : 1.0f - std::pow(-2.0f * t + 2.0f, 3.0f) * 0.5f;
        case Ease::InQuart: return t * t * t * t;
        case Ease::OutQuart: return 1.0f - std::pow(1.0f - t, 4.0f);
        case Ease::InOutQuart: return t < 0.5f ? 8.0f * t * t * t * t : 1.0f - std::pow(-2.0f * t + 2.0f, 4.0f) * 0.5f;
        case Ease::InExpo: return t <= 0.0f ? 0.0f : std::pow(2.0f, 10.0f * t - 10.0f);
        case Ease::OutExpo: return t >= 1.0f ? 1.0f : 1.0f - std::pow(2.0f, -10.0f * t);
        case Ease::InOutExpo:
            if (t <= 0.0f) return 0.0f;
            if (t >= 1.0f) return 1.0f;
            return t < 0.5f ? std::pow(2.0f, 20.0f * t - 10.0f) * 0.5f : (2.0f - std::pow(2.0f, -20.0f * t + 10.0f)) * 0.5f;
        case Ease::InBack: return c3 * t * t * t - c1 * t * t;
        case Ease::OutBack: return 1.0f + c3 * std::pow(t - 1.0f, 3.0f) + c1 * std::pow(t - 1.0f, 2.0f);
        case Ease::InOutBack:
            return t < 0.5f ? (std::pow(2.0f * t, 2.0f) * ((c2 + 1.0f) * 2.0f * t - c2)) * 0.5f
                            : (std::pow(2.0f * t - 2.0f, 2.0f) * ((c2 + 1.0f) * (t * 2.0f - 2.0f) + c2) + 2.0f) * 0.5f;
        case Ease::InElastic:
            if (t <= 0.0f) return 0.0f;
            if (t >= 1.0f) return 1.0f;
            return -std::pow(2.0f, 10.0f * t - 10.0f) * std::sin((t * 10.0f - 10.75f) * c4);
        case Ease::OutElastic:
            if (t <= 0.0f) return 0.0f;
            if (t >= 1.0f) return 1.0f;
            return std::pow(2.0f, -10.0f * t) * std::sin((t * 10.0f - 0.75f) * c4) + 1.0f;
        case Ease::InOutElastic:
            if (t <= 0.0f) return 0.0f;
            if (t >= 1.0f) return 1.0f;
            return t < 0.5f ? -(std::pow(2.0f, 20.0f * t - 10.0f) * std::sin((20.0f * t - 11.125f) * c5)) * 0.5f
                            : (std::pow(2.0f, -20.0f * t + 10.0f) * std::sin((20.0f * t - 11.125f) * c5)) * 0.5f + 1.0f;
        case Ease::InBounce: return 1.0f - outBounce(1.0f - t);
        case Ease::OutBounce: return outBounce(t);
        case Ease::InOutBounce: return t < 0.5f ? (1.0f - outBounce(1.0f - 2.0f * t)) * 0.5f : (1.0f + outBounce(2.0f * t - 1.0f)) * 0.5f;
        case Ease::Count: break;
    }
    return t;
}

bool easeFromName(std::string_view name, Ease& out) {
    std::string key;
    for (const char c : name) {
        if (c == '_' || c == '-' || c == ' ' || c == '.') continue;
        key += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    if (key.rfind("ease", 0) == 0) key.erase(0, 4);
    if (key.empty()) return false;
    for (const EaseName& e : kEaseNames) {
        if (key == e.key) {
            out = e.ease;
            return true;
        }
    }
    return false;
}

const char* easeName(Ease e) {
    const auto i = static_cast<std::size_t>(e);
    return i < kEaseNames.size() ? kEaseNames[i].name : "linear";
}

// --- Propiedades ---

Vec4 TweenSystem::read(ecs::World& world, entt::entity target, TweenTarget what) {
    if (target == entt::null || !world.registry().valid(target)) return Vec4{};
    const ecs::Entity e = world.wrap(target);
    const RectTransform* rt = e.tryGet<RectTransform>();
    switch (what) {
        case TweenTarget::UiPosition: return rt != nullptr ? Vec4{rt->position.x, rt->position.y, 0.0f, 0.0f} : Vec4{};
        case TweenTarget::UiSize: return rt != nullptr ? Vec4{rt->size.x, rt->size.y, 0.0f, 0.0f} : Vec4{};
        case TweenTarget::UiScale: return rt != nullptr ? Vec4{rt->scale.x, rt->scale.y, 0.0f, 0.0f} : Vec4{1.0f, 1.0f, 0.0f, 0.0f};
        case TweenTarget::UiRotation: return Vec4{rt != nullptr ? rt->rotation : 0.0f, 0.0f, 0.0f, 0.0f};
        case TweenTarget::Position: {
            const core::Vec3 p = e.localPosition();
            return Vec4{p.x, p.y, p.z, 0.0f};
        }
        case TweenTarget::Scale: {
            const core::Vec3 s = e.localScale();
            return Vec4{s.x, s.y, s.z, 0.0f};
        }
        case TweenTarget::Rotation: {
            const core::Vec3 r = e.localEulerDegrees();
            return Vec4{r.x, r.y, r.z, 0.0f};
        }
        case TweenTarget::Alpha:
            if (const CanvasGroup* g = e.tryGet<CanvasGroup>()) return Vec4{g->alpha, 0.0f, 0.0f, 0.0f};
            if (const Image* i = e.tryGet<Image>()) return Vec4{i->alpha, 0.0f, 0.0f, 0.0f};
            if (const Text* t = e.tryGet<Text>()) return Vec4{t->alpha, 0.0f, 0.0f, 0.0f};
            return Vec4{1.0f, 0.0f, 0.0f, 0.0f};
        case TweenTarget::Color:
            if (const Image* i = e.tryGet<Image>()) return Vec4{i->color.x, i->color.y, i->color.z, 0.0f};
            if (const Text* t = e.tryGet<Text>()) return Vec4{t->color.x, t->color.y, t->color.z, 0.0f};
            return Vec4{1.0f, 1.0f, 1.0f, 0.0f};
        case TweenTarget::Value: break;
    }
    return Vec4{};
}

void TweenSystem::write(ecs::World& world, entt::entity target, TweenTarget what, const Vec4& v) {
    if (target == entt::null || !world.registry().valid(target)) return;
    ecs::Entity e = world.wrap(target);
    RectTransform* rt = e.tryGet<RectTransform>();
    switch (what) {
        case TweenTarget::UiPosition:
            if (rt != nullptr) rt->position = core::Vec2{v.x, v.y};
            break;
        case TweenTarget::UiSize:
            if (rt != nullptr) rt->size = core::Vec2{v.x, v.y};
            break;
        case TweenTarget::UiScale:
            if (rt != nullptr) rt->scale = core::Vec2{v.x, v.y};
            break;
        case TweenTarget::UiRotation:
            if (rt != nullptr) rt->rotation = v.x;
            break;
        case TweenTarget::Position: e.setLocalPosition(core::Vec3{v.x, v.y, v.z}); break;
        case TweenTarget::Scale: e.setLocalScale(core::Vec3{v.x, v.y, v.z}); break;
        case TweenTarget::Rotation: e.setLocalEulerDegrees(core::Vec3{v.x, v.y, v.z}); break;
        case TweenTarget::Alpha: {
            // El grupo si lo hay (todo lo de dentro); si no, su imagen y su texto.
            if (CanvasGroup* g = e.tryGet<CanvasGroup>()) {
                g->alpha = std::clamp(v.x, 0.0f, 1.0f);
                break;
            }
            if (Image* i = e.tryGet<Image>()) i->alpha = std::clamp(v.x, 0.0f, 1.0f);
            if (Text* t = e.tryGet<Text>()) t->alpha = std::clamp(v.x, 0.0f, 1.0f);
            break;
        }
        case TweenTarget::Color: {
            const core::Vec3 c{v.x, v.y, v.z};
            if (Image* i = e.tryGet<Image>()) i->color = c;
            if (Text* t = e.tryGet<Text>()) t->color = c;
            break;
        }
        case TweenTarget::Value: break;
    }
}

// --- Creacion ---

TweenId TweenSystem::tween(entt::entity target, TweenTarget what, const Vec4& to, float duration, const TweenOptions& options) {
    Item item;
    item.id = next_++;
    item.target = target;
    item.what = what;
    item.to = to;
    item.duration = std::max(duration, 0.0f);
    item.options = options;
    item.options.delay = std::max(options.delay, 0.0f);
    const TweenId id = item.id;
    items_.emplace(id, std::move(item));
    return id;
}

TweenId TweenSystem::value(float from, float to, float duration, std::function<void(float)> on_update, const TweenOptions& options,
                           entt::entity owner) {
    TweenOptions o = options;
    o.has_from = true;
    o.from = Vec4{from, 0.0f, 0.0f, 0.0f};
    const TweenId id = tween(owner, TweenTarget::Value, Vec4{to, 0.0f, 0.0f, 0.0f}, duration, o);
    find(id)->on_update = std::move(on_update);
    return id;
}

bool TweenSystem::onComplete(TweenId id, std::function<void()> fn) {
    Item* item = find(id);
    if (item == nullptr) return false;
    item->on_complete = std::move(fn);
    return true;
}

TweenId TweenSystem::sequence(const TweenOptions& options) {
    Item item;
    item.id = next_++;
    item.is_sequence = true;
    item.options = options;
    item.options.delay = std::max(options.delay, 0.0f);
    item.started = true;
    const TweenId id = item.id;
    items_.emplace(id, std::move(item));
    return id;
}

bool TweenSystem::insert(TweenId seq, float at, TweenId tween) {
    Item* s = find(seq);
    Item* t = find(tween);
    if (s == nullptr || t == nullptr || !s->is_sequence || seq == tween || t->owner != 0) return false;
    if (t->is_sequence) return false;  // (sin secuencias dentro de secuencias)
    t->owner = seq;
    t->time = 0.0f;
    if (t->options.loops < 0) t->options.loops = 1;  // dentro de una secuencia, un tween sin fin da una vuelta
    Entry e;
    e.start = std::max(at, 0.0f);
    e.length = length(*t);
    e.tween = tween;
    s->entries.push_back(std::move(e));
    s->last_start = std::max(at, 0.0f);
    s->end = std::max(s->end, s->last_start + s->entries.back().length);
    return true;
}

bool TweenSystem::append(TweenId seq, TweenId tween) {
    const Item* s = find(seq);
    return s != nullptr && s->is_sequence && insert(seq, s->end, tween);
}

bool TweenSystem::join(TweenId seq, TweenId tween) {
    const Item* s = find(seq);
    return s != nullptr && s->is_sequence && insert(seq, s->last_start, tween);
}

bool TweenSystem::appendInterval(TweenId seq, float seconds) {
    Item* s = find(seq);
    if (s == nullptr || !s->is_sequence) return false;
    s->last_start = s->end;
    s->end += std::max(seconds, 0.0f);
    return true;
}

bool TweenSystem::appendCallback(TweenId seq, std::function<void()> fn) {
    Item* s = find(seq);
    if (s == nullptr || !s->is_sequence || !fn) return false;
    Entry e;
    e.start = s->end;
    e.callback = std::move(fn);
    s->entries.push_back(std::move(e));
    return true;
}

float TweenSystem::sequenceDuration(TweenId seq) const {
    const Item* s = find(seq);
    return s != nullptr && s->is_sequence ? s->end : 0.0f;
}

// --- Control ---

TweenSystem::Item* TweenSystem::find(TweenId id) {
    const auto it = items_.find(id);
    return it != items_.end() && !it->second.dead ? &it->second : nullptr;
}

const TweenSystem::Item* TweenSystem::find(TweenId id) const {
    const auto it = items_.find(id);
    return it != items_.end() && !it->second.dead ? &it->second : nullptr;
}

bool TweenSystem::kill(TweenId id, bool complete, ecs::World* world) {
    Item* item = find(id);
    if (item == nullptr) return false;
    if (world == nullptr) world = world_;
    if (complete && world != nullptr) {
        // Ya muerto antes de llevarlo al final: un kill(id, true) desde su
        // propia funcion (Tween.value) o la de un hijo no vuelve a entrar (era
        // una recursion sin fin).
        item->dead = true;
        std::vector<std::function<void()>> calls;
        if (item->is_sequence) {
            const int loops = loopCount(item->options);
            const int last = loops > 0 ? loops - 1 : 0;
            const bool forward = item->options.loop_type == TweenLoop::Restart || last % 2 == 0;
            advanceSequence(*world, *item, forward ? item->end : 0.0f, last, forward, calls);
        } else if (loopCount(item->options) < 0) {
            // Sin fin: al destino (el final de una vuelta hacia delante).
            if (item->started || begin(*world, *item)) {
                if (item->what == TweenTarget::Value) {
                    if (item->on_update) item->on_update(item->to.x);
                } else {
                    write(*world, item->target, item->what, item->to);
                }
            }
        } else {
            apply(*world, *item, length(*item));
        }
        finish(*world, *item, calls);
        for (auto& fn : calls) fn();
        return true;
    }
    item->dead = true;
    if (item->is_sequence) {
        for (const Entry& e : item->entries) {
            if (Item* child = find(e.tween)) child->dead = true;
        }
    }
    return true;
}

int TweenSystem::killAll(entt::entity target) {
    int n = 0;
    for (auto& [id, item] : items_) {
        if (item.dead) continue;
        if (target != entt::null && (item.is_sequence || item.target != target)) continue;
        item.dead = true;
        ++n;
    }
    return n;
}

bool TweenSystem::pause(TweenId id) {
    Item* item = find(id);
    if (item == nullptr) return false;
    if (item->owner != 0) item = find(item->owner);
    if (item == nullptr) return false;
    item->paused = true;
    return true;
}

bool TweenSystem::resume(TweenId id) {
    Item* item = find(id);
    if (item == nullptr) return false;
    if (item->owner != 0) item = find(item->owner);
    if (item == nullptr) return false;
    item->paused = false;
    return true;
}

bool TweenSystem::exists(TweenId id) const { return find(id) != nullptr; }

bool TweenSystem::isPlaying(TweenId id) const {
    const Item* item = find(id);
    if (item != nullptr && item->owner != 0) item = find(item->owner);
    return item != nullptr && !item->paused;
}

std::size_t TweenSystem::count() const {
    std::size_t n = 0;
    for (const auto& [id, item] : items_) n += item.dead ? 0 : 1;
    return n;
}

void TweenSystem::clear() {
    items_.clear();
    world_ = nullptr;
}

// --- Avance ---

float TweenSystem::length(const Item& item) const {
    const int loops = loopCount(item.options);
    const float cycle = item.is_sequence ? item.end : item.duration;
    return item.options.delay + cycle * static_cast<float>(loops < 0 ? 1 : loops);
}

bool TweenSystem::targetAlive(ecs::World& world, const Item& item) const {
    if (item.is_sequence) return true;
    if (item.target == entt::null) return item.what == TweenTarget::Value;
    return world.registry().valid(item.target);
}

bool TweenSystem::begin(ecs::World& world, Item& item) {
    if (!targetAlive(world, item)) return false;
    if (item.what == TweenTarget::Alpha) {
        // Sin grupo, imagen ni texto (un panel vacio, un Canvas): un
        // UICanvasGroup, que desvanece todo lo de dentro. Solo en la interfaz:
        // a un objeto 3D no se le pone un componente de UI.
        ecs::Entity e = world.wrap(item.target);
        if (!e.has<CanvasGroup>() && !e.has<Image>() && !e.has<Text>() && (e.has<RectTransform>() || e.has<Canvas>())) {
            e.add<CanvasGroup>();
        }
    }
    item.from = item.options.has_from ? item.options.from : read(world, item.target, item.what);
    if (item.options.relative && item.what != TweenTarget::Value) {
        item.to = Vec4{item.from.x + item.to.x, item.from.y + item.to.y, item.from.z + item.to.z, item.from.w + item.to.w};
    }
    item.started = true;
    return true;
}

void TweenSystem::apply(ecs::World& world, Item& item, float local_time) {
    const float delay = item.options.delay;
    if (local_time < delay && !item.started) return;  // aun esperando
    if (!item.started && !begin(world, item)) {
        item.dead = true;
        return;
    }
    const float lt = std::max(local_time - delay, 0.0f);
    int leg = 0;
    float t = 0.0f;
    bool done = false;
    legOf(lt, item.duration, loopCount(item.options), leg, t, done);
    const bool forward = item.options.loop_type == TweenLoop::Restart || leg % 2 == 0;
    const float k = ease(item.options.ease, forward ? t : 1.0f - t);
    const Vec4 v = lerp4(item.from, item.to, k);
    if (item.what == TweenTarget::Value) {
        if (item.on_update) item.on_update(v.x);
    } else {
        write(world, item.target, item.what, v);
    }
}

void TweenSystem::advanceSequence(ecs::World& world, Item& seq, float pos, int leg, bool forward,
                                  std::vector<std::function<void()>>& calls) {
    if (leg != seq.last_leg) {
        seq.last_leg = leg;
        if (seq.options.loop_type == TweenLoop::Restart) seq.last_pos = -1.0f;  // las llamadas vuelven a sonar
    }
    // Lo que aun no ha empezado en esta posicion vuelve a su valor de partida
    // (del ultimo al primero: gana el primero), y despues lo empezado, en orden.
    for (auto it = seq.entries.rbegin(); it != seq.entries.rend(); ++it) {
        if (it->tween == 0 || it->start <= pos) continue;
        Item* child = find(it->tween);
        if (child != nullptr && child->started) apply(world, *child, 0.0f);
    }
    for (const Entry& e : seq.entries) {
        if (e.tween != 0) {
            if (e.start > pos) continue;
            Item* child = find(e.tween);
            if (child == nullptr) continue;
            apply(world, *child, std::clamp(pos - e.start, 0.0f, length(*child)));
        } else if (e.callback && forward && e.start > seq.last_pos && e.start <= pos) {
            calls.push_back(e.callback);
        }
    }
    if (forward) seq.last_pos = pos;
}

void TweenSystem::finish(ecs::World& world, Item& item, std::vector<std::function<void()>>& calls) {
    (void)world;
    if (item.on_complete) calls.push_back(item.on_complete);
    item.dead = true;
    if (item.is_sequence) {
        for (const Entry& e : item.entries) {
            if (Item* child = find(e.tween)) child->dead = true;
        }
    }
}

void TweenSystem::update(ecs::World& world, float game_dt, float real_dt) {
    world_ = &world;
    if (items_.empty()) return;
    std::vector<TweenId> ids;
    ids.reserve(items_.size());
    for (const auto& [id, item] : items_) {
        if (!item.dead && item.owner == 0) ids.push_back(id);
    }
    std::vector<std::function<void()>> calls;
    for (const TweenId id : ids) {
        Item* item = find(id);
        if (item == nullptr || item->owner != 0) continue;
        if (!targetAlive(world, *item)) {
            kill(id);  // su objeto se destruyo: se para sin callback
            continue;
        }
        if (item->paused) continue;
        item->time += std::max(item->options.realtime ? real_dt : game_dt, 0.0f);
        const int loops = loopCount(item->options);
        if (!item->is_sequence) {
            apply(world, *item, item->time);
            if (!item->dead && loops > 0 && item->time >= length(*item)) finish(world, *item, calls);
            continue;
        }
        if (item->time < item->options.delay) continue;
        const float lt = item->time - item->options.delay;
        int leg = 0;
        float t = 0.0f;
        bool done = false;
        legOf(lt, item->end, loops, leg, t, done);
        const bool forward = item->options.loop_type == TweenLoop::Restart || leg % 2 == 0;
        advanceSequence(world, *item, (forward ? t : 1.0f - t) * item->end, leg, forward, calls);
        if (done) finish(world, *item, calls);
    }
    for (auto it = items_.begin(); it != items_.end();) {
        if (it->second.dead) it = items_.erase(it);
        else ++it;
    }
    for (auto& fn : calls) fn();
}

}  // namespace cramion::ui
