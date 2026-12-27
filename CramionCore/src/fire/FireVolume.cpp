#include "CramionCore/fire/FireVolume.h"

#include "CramionCore/ecs/Components.h"
#include "CramionCore/ecs/MathUtil.h"
#include "CramionCore/ecs/World.h"
#include "CramionCore/physics/PhysicsComponents.h"

#include <CramionFX/vk/VulkanRenderer.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <unordered_map>

namespace cramion::fire {

using core::Vec2;
using core::Vec3;

namespace {

constexpr std::array<const char*, static_cast<std::size_t>(gfx::FirePreset::Count)> kPresetNames = {
    "Hoguera", "Antorcha", "Chimenea", "Humo de chimenea", "Humo negro", "Coche ardiendo", "Explosión"};
constexpr std::array<const char*, static_cast<std::size_t>(gfx::FirePreset::Count)> kPresetEnglish = {
    "campfire", "torch", "fireplace", "chimney smoke", "black smoke", "burning car", "explosion"};

constexpr float kSkyWind = 0.35f;  // el viento del Cielo es el de las nubes: abajo hay menos

float toLinear(float c) { return std::pow(std::max(c, 0.0f), 2.2f); }
float toDisplay(float c) { return std::pow(std::max(c, 0.0f), 1.0f / 2.2f); }
Vec3 toLinear(const Vec3& c) { return Vec3{toLinear(c.x), toLinear(c.y), toLinear(c.z)}; }
Vec3 toDisplay(const Vec3& c) { return Vec3{toDisplay(c.x), toDisplay(c.y), toDisplay(c.z)}; }

// Lo que manda el viento a una altura (perfil logaritmico, 1 a 10 m).
float windAt(float height) { return std::log(1.0f + std::max(height, 0.0f) / 0.3f) / std::log(1.0f + 10.0f / 0.3f); }

std::uint64_t nextId() {
    static std::atomic<std::uint64_t> last{0};
    return ++last;
}

}  // namespace

struct FireVolumeState {
    entt::entity owner = entt::null;
    std::uint64_t id = 0;     // el de su simulacion: otro nuevo = aire limpio
    FireMode mode = FireMode::Edit;
    bool started = false;     // se ha encendido alguna vez
    bool playing = false;
    bool finished = false;    // ya no queda ni llama ni humo
    float time = 0.0f;        // s desde que se encendio
    float level = 0.0f;       // cuanto arde (0..1)
    float quiet = 0.0f;       // s desde que dejo de arder
    float pending = 0.0f;     // s de juego que aun no ha visto el renderizador
    float clock = 0.0f;
    gfx::FireVolumes::Lamp light{};
    // Lo que tiene cerca
    std::vector<entt::entity> around{};
    float around_age = 1.0e9f;
    std::unordered_map<entt::entity, Vec3> last{};
    // El mapa con el que lo dibuja FirePass donde no hay simulacion
    std::shared_ptr<const std::vector<std::uint8_t>> cells{};
    std::shared_ptr<const std::vector<float>> heights{};
    float cells_level = -1.0f;
};

namespace {

FireVolumeState& ensureState(FireVolume& f, entt::entity owner) {
    if (!f.state || f.state->owner != owner) {
        f.state = std::make_shared<FireVolumeState>();
        f.state->owner = owner;
    }
    return *f.state;
}

FireVolumeState* stateOf(ecs::Entity e) {
    FireVolume* f = e.valid() ? e.tryGet<FireVolume>() : nullptr;
    return f != nullptr && f->state && f->state->owner == e.handle() ? f->state.get() : nullptr;
}

void ignite(FireVolumeState& s, const FireVolume& f, bool fresh) {
    if (fresh || s.id == 0) {
        s.id = nextId();
        s.level = 0.0f;
        s.light = gfx::FireVolumes::Lamp{};
        s.last.clear();
    }
    s.started = true;
    s.playing = true;
    s.finished = false;
    s.time = 0.0f;
    s.quiet = 0.0f;
    if (f.fade_in <= 0.0f) s.level = 1.0f;
}

// Lo que tarda en irse del todo cuando deja de arder.
float lingering(const FireVolume& f) {
    const bool smokes = f.smoke > 0.0f || f.smoke_source > 0.0f;
    return std::max(f.fade_out, 0.0f) + 2.0f + (smokes ? std::min(1.6f * f.smoke_life, 40.0f) : 0.0f);
}

}  // namespace

// --- El componente ---------------------------------------------------------

gfx::FirePreset firePresetNamed(std::string_view name) {
    const std::string wanted = ecs::plainName(name);
    for (std::size_t i = 0; i < kPresetNames.size(); ++i) {
        if (wanted == ecs::plainName(kPresetNames[i]) || wanted == kPresetEnglish[i]) return static_cast<gfx::FirePreset>(i);
    }
    return gfx::FirePreset::Count;
}

const char* firePresetName(gfx::FirePreset preset) {
    const auto i = static_cast<std::size_t>(preset);
    return i < kPresetNames.size() ? kPresetNames[i] : "";
}

void FireVolume::prepare(gfx::FirePreset preset) {
    const gfx::FireVolumeDesc d = gfx::FireVolumes::preset(preset);
    source_shape = static_cast<int>(d.source);
    source_size = d.source_size * 2.0f;
    ground = d.floor;
    flame = d.flame;
    flame_height = d.flame_height;
    flame_intensity = d.flame_intensity;
    flame_temperature = d.flame_temperature;
    flame_color = Vec3{1.0f, 1.0f, 1.0f};
    flame_life = d.flame_life;
    exit_speed = d.exit_speed;
    smoke = d.soot;
    smoke_density = d.smoke_density;
    smoke_color = toDisplay(d.smoke_color);
    smoke_life = d.smoke_life;
    smoke_height = d.size.y;
    smoke_detail = d.detail;
    smoke_source = d.smoke_source;
    smoke_heat = d.smoke_heat;
    ember = d.ember;
    buoyancy = d.buoyancy;
    turbulence = d.turbulence;
    swirl = d.swirl;
    cooling = d.cooling;
    blast = d.blast;
    const bool explodes = preset == gfx::FirePreset::Explosion;
    // La bola de fuego se abre mucho mas de lo que mide lo que arde.
    width = explodes ? d.size.x : 0.0f;
    blast_time = 0.32f;
    duration = explodes ? 0.10f : 0.0f;
    fade_in = explodes ? 0.0f : 0.8f;
    fade_out = explodes ? 0.0f : 1.5f;
    loop = false;
}

void FireVolume::reflect(ecs::PropertyVisitor& v) {
    static constexpr std::array<const char*, 3> kShapes = {"Disco", "Esfera", "Caja"};
    const auto open = [&](const char* label, bool shown) { return v.wantsAllFields() || v.beginGroup(label, shown); };
    const auto close = [&] {
        if (!v.wantsAllFields()) v.endGroup();
    };
    v.field({"enabled", "Activo"}, enabled);
    if (!v.writer()) {
        int chosen = -1;
        if (v.choices({"preset", "Preparar con", "Pone todos los ajustes de uno de fábrica, y después cambia los que quieras"}, chosen,
                      kPresetNames) &&
            chosen >= 0 && chosen < static_cast<int>(kPresetNames.size())) {
            prepare(static_cast<gfx::FirePreset>(chosen));
        }
    }
    if (open("Lo que arde", true)) {
        v.enumeration({"source_shape", "Forma", "De donde sale el fuego (o el humo)"}, source_shape, kShapes);
        v.field({"source_size", "Tamaño", "Ancho, alto y fondo de lo que arde, en metros (la escala del objeto lo agranda todo)"}, source_size,
                ecs::Vec3Kind::Position);
        v.field({"ground", "En el suelo", "Con suelo debajo el aire solo entra por los lados. Quítalo en una antorcha o en la boca de una chimenea"},
                ground);
        close();
    }
    if (open("Llama", true)) {
        v.field({"flame", "Cuánto arde", "0 = solo humo"}, flame, ecs::FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
        v.field({"flame_height", "Altura", "Metros que sube sin viento"}, flame_height, ecs::FloatRange{0.05f, 30.0f, 0.01f, "%.2f m"});
        v.field({"flame_intensity", "Brillo"}, flame_intensity, ecs::FloatRange{0.0f, 20.0f, 0.01f, "%.2f"});
        v.field({"flame_temperature", "Temperatura", "Del centro. De 1500 K (roja) a 2400 K (amarilla clara)"}, flame_temperature,
                ecs::FloatRange{1100.0f, 6000.0f, 5.0f, "%.0f K"});
        v.field({"flame_color", "Color", "Blanco = el natural. Uno vivo la tiñe entera: azul, verde..."}, flame_color, ecs::Vec3Kind::Color);
        v.field({"flame_life", "Duración de cada lengua", "Segundos (0 = la que toca a esa altura)"}, flame_life,
                ecs::FloatRange{0.0f, 10.0f, 0.01f, "%.2f s"});
        v.field({"exit_speed", "Velocidad de salida", "Con la que sale hacia arriba"}, exit_speed, ecs::FloatRange{0.0f, 40.0f, 0.01f, "%.2f m/s"});
        close();
    }
    if (open("Humo", true)) {
        v.field({"smoke", "Humo de la llama", "El hollín que deja al apagarse"}, smoke, ecs::FloatRange{0.0f, 20.0f, 0.01f, "%.2f"});
        v.field({"smoke_source", "Humo sin llama", "El que echa por sí solo: una chimenea, brasas, niebla de máquina"}, smoke_source,
                ecs::FloatRange{0.0f, 40.0f, 0.01f, "%.2f"});
        v.field({"smoke_heat", "Calor del humo", "Lo caliente que sale el humo sin llama: cuanto más, más sube"}, smoke_heat,
                ecs::FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
        v.field({"smoke_density", "Densidad", "Lo que tapa"}, smoke_density, ecs::FloatRange{0.0f, 10.0f, 0.01f, "%.2f"});
        v.field({"smoke_color", "Color"}, smoke_color, ecs::Vec3Kind::Color);
        v.field({"smoke_life", "Duración", "Segundos hasta deshacerse"}, smoke_life, ecs::FloatRange{0.1f, 120.0f, 0.05f, "%.1f s"});
        v.field({"smoke_height", "Altura", "Hasta donde se le ve subir. Más alto = celdas más grandes"}, smoke_height,
                ecs::FloatRange{0.2f, 200.0f, 0.05f, "%.1f m"});
        v.field({"smoke_detail", "Bultos", "Los pequeños, que no caben en la simulación"}, smoke_detail,
                ecs::FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
        v.field({"ember", "Al rojo", "Cuánto brilla el humo recién salido de la llama"}, ember, ecs::FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
        v.field({"smoke_shadows", "Da sombra", "En el suelo y en las cosas"}, smoke_shadows);
        close();
    }
    if (open("Aire", true)) {
        v.field({"sky_wind", "Viento del cielo", "El del Cielo, con la fuerza que tiene a esa altura"}, sky_wind);
        if (!sky_wind || v.wantsAllFields()) {
            v.field({"wind_speed", "Viento"}, wind_speed, ecs::FloatRange{0.0f, 30.0f, 0.05f, "%.1f m/s"});
            v.field({"wind_direction", "Dirección del viento", "0 = hacia +X"}, wind_direction, ecs::FloatRange{0.0f, 360.0f, 1.0f, "%.0f°"});
        }
        v.field({"buoyancy", "Subida", "Fuerza con la que sube lo caliente (1 = la de verdad)"}, buoyancy, ecs::FloatRange{0.0f, 4.0f, 0.01f, "%.2f"});
        v.field({"turbulence", "Turbulencia"}, turbulence, ecs::FloatRange{0.0f, 4.0f, 0.01f, "%.2f"});
        v.field({"swirl", "Remolinos"}, swirl, ecs::FloatRange{0.0f, 4.0f, 0.01f, "%.2f"});
        v.field({"cooling", "Enfriamiento", "Menos = el humo sigue subiendo más tiempo"}, cooling, ecs::FloatRange{0.0f, 4.0f, 0.01f, "%.2f"});
        v.field({"obstacles", "Rodea los objetos", "Los que tienen Collider y los personajes; al moverse, lo apartan"}, obstacles);
        close();
    }
    if (open("Explosión", blast > 0.0f)) {
        v.field({"blast", "Fuerza", "Lo que se hincha la bola de fuego (0 = no explota)"}, blast, ecs::FloatRange{0.0f, 40.0f, 0.05f, "%.1f"});
        v.field({"blast_time", "Durante", "Segundos que se hincha"}, blast_time, ecs::FloatRange{0.02f, 3.0f, 0.01f, "%.2f s"});
        close();
    }
    if (open("Luz", true)) {
        v.field({"light", "Alumbra", "Una luz puntual que sigue y parpadea con la llama que se ve"}, light);
        if (light || v.wantsAllFields()) {
            v.field({"light_intensity", "Intensidad"}, light_intensity, ecs::FloatRange{0.0f, 20.0f, 0.01f, "%.2f"});
            v.field({"light_range", "Alcance", "0 = según la llama"}, light_range, ecs::FloatRange{0.0f, 200.0f, 0.1f, "%.1f m"});
            v.field({"light_shadows", "Con sombras"}, light_shadows);
        }
        close();
    }
    if (open("En marcha", true)) {
        v.field({"play_on_start", "Encender al empezar", "Si no, se enciende con Fire.play"}, play_on_start);
        v.field({"duration", "Arde durante", "Segundos (0 = siempre)"}, duration, ecs::FloatRange{0.0f, 3600.0f, 0.05f, "%.2f s"});
        v.field({"loop", "Repetir", "Al acabar vuelve a empezar"}, loop);
        v.field({"fade_in", "Prende en"}, fade_in, ecs::FloatRange{0.0f, 60.0f, 0.05f, "%.2f s"});
        v.field({"fade_out", "Se apaga en"}, fade_out, ecs::FloatRange{0.0f, 60.0f, 0.05f, "%.2f s"});
        v.field({"destroy_when_done", "Borrar al acabar", "Borra el objeto cuando ya no queda ni humo"}, destroy_when_done);
        v.field({"simulate_in_editor", "Ver en el editor", "Sin darle a Play"}, simulate_in_editor);
        close();
    }
    if (open("Detalle", false)) {
        v.field({"width", "Ancho de la caja", "Metros que puede ocupar (0 = automático). El viento la ensancha solo"}, width,
                ecs::FloatRange{0.0f, 200.0f, 0.05f, "%.1f m"});
        v.field({"quality", "Finura", "Celdas por lado: 0.5 = la mitad (ocho veces menos trabajo)"}, quality,
                ecs::FloatRange{0.25f, 2.0f, 0.01f, "%.2f", true});
        close();
    }
}

void registerFireVolumeComponents() {
    ecs::ComponentRegistry& registry = ecs::ComponentRegistry::instance();
    if (registry.find("FireVolume") == nullptr) {
        registry.registerComponent<FireVolume>("FireVolume", "Fuego y humo (hoguera, antorcha, explosión...)", "Entorno");
    }
}

// --- En marcha -------------------------------------------------------------

void updateFireVolumes(ecs::World& world, float delta_seconds, FireMode mode) {
    auto view = world.registry().view<FireVolume>();
    if (view.begin() == view.end()) return;
    const float dt = std::isfinite(delta_seconds) ? std::clamp(delta_seconds, 0.0f, 0.25f) : 0.0f;
    std::vector<ecs::Entity> done;
    for (const entt::entity handle : view) {
        const ecs::Entity e = world.wrap(handle);
        FireVolume& f = view.get<FireVolume>(handle);
        if (!f.enabled || !e.activeInHierarchy()) {
            f.state.reset();  // al volver, de cero
            continue;
        }
        const bool first = !f.state || f.state->owner != handle;
        FireVolumeState& s = ensureState(f, handle);
        const bool editing = mode == FireMode::Edit;
        // Al empezar y al darle a Play (o pararlo), de cero.
        if (first || (s.mode == FireMode::Edit) != editing) {
            const bool on = editing ? f.simulate_in_editor : f.play_on_start;
            if (!first) s = FireVolumeState{.owner = handle};
            if (on) ignite(s, f, true);
        }
        s.mode = mode;
        if (editing && s.playing != f.simulate_in_editor && !(f.simulate_in_editor && s.started)) {
            if (f.simulate_in_editor) {
                ignite(s, f, true);
            } else {
                s = FireVolumeState{.owner = handle, .mode = mode};
            }
        }
        if (mode == FireMode::Paused || !s.started) continue;
        s.pending = std::min(s.pending + dt, 0.25f);
        s.clock += dt;
        s.time += dt;
        if (s.playing && f.duration > 0.0f && s.time >= f.duration) {
            s.playing = false;
        }
        const float target = s.playing ? 1.0f : 0.0f;
        const float over = s.playing ? f.fade_in : f.fade_out;
        const float move = over > 0.0f ? dt / over : 1.0f;
        s.level = target > s.level ? std::min(s.level + move, target) : std::max(s.level - move, target);
        if (s.playing) continue;
        s.quiet += dt;
        // En bucle (y una explosion que se esta mirando en el editor) vuelve a empezar.
        const bool again = f.duration > 0.0f && (f.loop || (editing && f.simulate_in_editor));
        const float pause = f.blast > 0.0f ? std::max(f.smoke_life * 0.6f, 2.0f) : f.fade_out + 0.5f;
        if (again && s.quiet >= pause) {
            ignite(s, f, false);
            continue;
        }
        if (!again && s.quiet >= lingering(f)) {
            s.finished = true;
            if (f.destroy_when_done && mode == FireMode::Play) done.push_back(e);
        }
    }
    for (const ecs::Entity e : done) {
        if (e.valid()) world.destroy(e);
    }
}

gfx::FireVolumeDesc describe(const FireVolume& f, const Vec3& position, const Vec3& scale, float yaw, const Vec3& wind) {
    gfx::FireVolumeDesc d;
    const Vec3 sides{std::max(std::abs(scale.x), 1.0e-3f), std::max(std::abs(scale.y), 1.0e-3f), std::max(std::abs(scale.z), 1.0e-3f)};
    const float grow = std::clamp(std::cbrt(sides.x * sides.y * sides.z), 0.01f, 100.0f);
    d.source = static_cast<gfx::FireVolumeDesc::Source>(std::clamp(f.source_shape, 0, 2));
    d.source_size = Vec3{std::max(std::abs(f.source_size.x), 0.02f) * sides.x, std::max(std::abs(f.source_size.y), 0.02f) * sides.y,
                         std::max(std::abs(f.source_size.z), 0.02f) * sides.z} * 0.5f;
    d.yaw = yaw;
    // El objeto esta en la base (la esfera, en su centro).
    d.position = position;
    if (d.source == gfx::FireVolumeDesc::Source::Box) d.position.y += d.source_size.y;
    d.floor = f.ground;
    d.floor_height = position.y;
    d.flame = std::clamp(f.flame, 0.0f, 1.0f);
    d.flame_height = std::max(f.flame_height, 0.05f) * grow;
    d.flame_intensity = std::max(f.flame_intensity, 0.0f);
    d.flame_temperature = f.flame_temperature;
    d.flame_tint = toLinear(f.flame_color);
    d.flame_life = f.flame_life > 0.0f ? f.flame_life * std::sqrt(grow) : 0.0f;
    d.exit_speed = std::max(f.exit_speed, 0.0f) * std::sqrt(grow);
    d.soot = std::max(f.smoke, 0.0f);
    d.smoke_source = std::max(f.smoke_source, 0.0f);
    d.smoke_heat = std::clamp(f.smoke_heat, 0.0f, 1.0f);
    d.smoke_density = std::max(f.smoke_density, 0.0f);
    d.smoke_color = toLinear(f.smoke_color);
    d.smoke_life = std::max(f.smoke_life, 0.1f) * std::sqrt(grow);
    d.detail = std::clamp(f.smoke_detail, 0.0f, 1.0f);
    d.ember = std::clamp(f.ember, 0.0f, 1.0f);
    d.buoyancy = std::clamp(f.buoyancy, 0.0f, 4.0f);
    d.turbulence = std::max(f.turbulence, 0.0f);
    d.swirl = std::max(f.swirl, 0.0f);
    d.cooling = std::max(f.cooling, 0.0f);
    d.blast = std::max(f.blast, 0.0f);
    d.quality = std::clamp(f.quality, 0.25f, 2.0f);
    d.casts_shadow = f.smoke_shadows;
    // La caja: lo que sube el humo y lo que se abre al subir.
    const float tall = std::max(std::max(f.smoke_height, 0.2f) * grow, 1.5f * d.flame_height * (d.flame > 0.0f ? 1.0f : 0.0f));
    const float reach = std::hypot(d.source_size.x, d.source_size.z);
    const float across = f.width > 0.0f ? f.width * grow : 2.0f * (d.source == gfx::FireVolumeDesc::Source::Box ? reach : std::max(d.source_size.x, d.source_size.z)) + 0.32f * tall;
    d.size = Vec3{across, tall, across};
    d.wind = wind;
    gfx::FireVolumes::fitWind(d);
    return d;
}

namespace {

// --- Lo que se cruza con el fuego -------------------------------------------

struct Region {
    Vec3 low{}, high{};
};

float reachOf(const Vec3& v) { return core::length(v); }

// Radio (m, sin escala) de una esfera alrededor de la entidad con sus colliders dentro.
float colliderReach(const ecs::Entity& e, const FireBounds& bounds) {
    float reach = -1.0f;
    if (const auto* box = e.tryGet<physics::BoxCollider>()) reach = std::max(reach, reachOf(box->center) + 0.5f * reachOf(box->size));
    if (const auto* sphere = e.tryGet<physics::SphereCollider>()) reach = std::max(reach, reachOf(sphere->center) + std::abs(sphere->radius));
    if (const auto* capsule = e.tryGet<physics::CapsuleCollider>()) {
        reach = std::max(reach, reachOf(capsule->center) + std::max(0.5f * std::abs(capsule->height), std::abs(capsule->radius)));
    }
    if (const auto* character = e.tryGet<physics::CharacterController>()) {
        reach = std::max(reach, reachOf(character->center) + std::max(0.5f * character->height, character->radius));
    }
    if (const auto* mesh = e.tryGet<physics::MeshCollider>()) {
        const auto* body = e.tryGet<physics::Rigidbody>();
        const bool solid = mesh->convex || (body != nullptr && body->type != physics::BodyType::Static);
        Vec3 low{};
        Vec3 high{};
        if (solid && bounds && bounds(e, low, high)) reach = std::max(reach, 0.5f * reachOf(low + high) + 0.5f * reachOf(high - low));
    }
    return reach;
}

// Los objetos que pueden tocar la caja (de vez en cuando: hay escenas con miles).
void findNear(ecs::World& world, const FireBounds& bounds, const Region& region, std::vector<entt::entity>& out) {
    out.clear();
    entt::registry& registry = world.registry();
    const auto consider = [&](entt::entity handle) {
        const ecs::Entity e = world.wrap(handle);
        const core::Mat4& m = e.worldMatrix();
        const Vec3 at{m.m[3][0], m.m[3][1], m.m[3][2]};
        const Vec3 closest{std::clamp(at.x, region.low.x, region.high.x), std::clamp(at.y, region.low.y, region.high.y),
                           std::clamp(at.z, region.low.z, region.high.z)};
        // (Dos metros de mas: puede moverse antes de volver a mirar.)
        const float away = core::length(at - closest) - 2.0f;
        const float reach = colliderReach(e, bounds);
        if (reach < 0.0f || away > reach * ecs::maxAxisScale(m)) return;
        if (e.activeInHierarchy()) out.push_back(handle);
    };
    for (const entt::entity h : registry.view<physics::BoxCollider>()) consider(h);
    for (const entt::entity h : registry.view<physics::SphereCollider>()) consider(h);
    for (const entt::entity h : registry.view<physics::CapsuleCollider>()) consider(h);
    for (const entt::entity h : registry.view<physics::CharacterController>()) consider(h);
    for (const entt::entity h : registry.view<physics::MeshCollider>()) consider(h);
    std::ranges::sort(out);
    out.erase(std::unique(out.begin(), out.end()), out.end());
}

// ¿Tiene dentro el centro de lo que arde? Entonces es lo que arde, no un obstaculo.
bool holds(const gfx::FireShape& s, const Vec3& p) {
    switch (s.type) {
        case gfx::FireShape::Type::Sphere: return core::length(p - s.a) < s.radius;
        case gfx::FireShape::Type::Box: {
            const Vec3 q = ecs::quatRotate(ecs::quatConjugate(s.rotation), p - s.a);
            return std::abs(q.x) < s.b.x && std::abs(q.y) < s.b.y && std::abs(q.z) < s.b.z;
        }
        case gfx::FireShape::Type::Capsule: {
            const Vec3 along = s.b - s.a;
            const float t = std::clamp(core::dot(p - s.a, along) / std::max(core::dot(along, along), 1.0e-6f), 0.0f, 1.0f);
            return core::length(p - s.a - along * t) < s.radius;
        }
        case gfx::FireShape::Type::Plane: break;
    }
    return false;
}

void addShapes(ecs::World& world, FireVolumeState& s, const FireBounds& bounds, float dt, gfx::FireVolumeDesc& d) {
    const Vec3 half{0.5f * d.size.x, 0.0f, 0.5f * d.size.z};
    const Vec3 middle = d.position + d.offset;
    const Region region{middle - half - Vec3{0.0f, 0.2f * d.size.y, 0.0f}, middle + half + Vec3{0.0f, d.size.y, 0.0f}};
    s.around_age += dt;
    if (s.around_age > 0.25f) {
        findNear(world, bounds, region, s.around);
        s.around_age = 0.0f;
    }
    std::unordered_map<entt::entity, Vec3> now;
    for (const entt::entity handle : s.around) {
        if (!world.valid(handle) || d.shapes.size() >= gfx::FireVolumes::kMaxShapes) continue;
        const ecs::Entity e = world.wrap(handle);
        if (!e.activeInHierarchy()) continue;
        const core::Mat4& m = e.worldMatrix();
        Vec3 at{};
        core::Quat rotation{};
        Vec3 scale{};
        ecs::decomposeMatrix(m, at, rotation, scale);
        scale = Vec3{std::abs(scale.x), std::abs(scale.y), std::abs(scale.z)};
        // A que velocidad va: lo que se ha movido desde la ultima vez.
        Vec3 speed{};
        if (const auto before = s.last.find(handle); before != s.last.end() && dt > 1.0e-4f) {
            speed = (at - before->second) * (1.0f / dt);
            const float fast = core::length(speed);
            // (Mas de 40 m/s es un salto, no un movimiento.)
            if (!(fast < 40.0f)) speed = Vec3{};
        }
        now[handle] = dt > 1.0e-4f || !s.last.contains(handle) ? at : s.last[handle];
        const auto add = [&](gfx::FireShape shape) {
            shape.velocity = speed;
            if (holds(shape, d.position) || d.shapes.size() >= gfx::FireVolumes::kMaxShapes) return;
            d.shapes.push_back(shape);
        };
        if (const auto* box = e.tryGet<physics::BoxCollider>(); box != nullptr && !box->material.is_trigger) {
            gfx::FireShape shape;
            shape.type = gfx::FireShape::Type::Box;
            shape.a = ecs::transformPoint(m, box->center);
            shape.b = Vec3{std::abs(box->size.x) * scale.x, std::abs(box->size.y) * scale.y, std::abs(box->size.z) * scale.z} * 0.5f;
            shape.rotation = rotation;
            add(shape);
        }
        if (const auto* sphere = e.tryGet<physics::SphereCollider>(); sphere != nullptr && !sphere->material.is_trigger) {
            gfx::FireShape shape;
            shape.type = gfx::FireShape::Type::Sphere;
            shape.a = ecs::transformPoint(m, sphere->center);
            shape.radius = std::abs(sphere->radius) * std::max({scale.x, scale.y, scale.z});
            add(shape);
        }
        if (const auto* capsule = e.tryGet<physics::CapsuleCollider>(); capsule != nullptr && !capsule->material.is_trigger) {
            const int axis = capsule->axis == physics::CapsuleAxis::X ? 0 : (capsule->axis == physics::CapsuleAxis::Z ? 2 : 1);
            const Vec3 local{axis == 0 ? 1.0f : 0.0f, axis == 1 ? 1.0f : 0.0f, axis == 2 ? 1.0f : 0.0f};
            const float along = axis == 0 ? scale.x : (axis == 1 ? scale.y : scale.z);
            const float aside = axis == 0 ? std::max(scale.y, scale.z) : (axis == 1 ? std::max(scale.x, scale.z) : std::max(scale.x, scale.y));
            gfx::FireShape shape;
            shape.type = gfx::FireShape::Type::Capsule;
            shape.radius = std::abs(capsule->radius) * aside;
            const float reach = std::max(0.5f * std::abs(capsule->height) * along - shape.radius, 0.0f);
            const Vec3 center = ecs::transformPoint(m, capsule->center);
            const Vec3 up = ecs::quatRotate(rotation, local);
            shape.a = center - up * reach;
            shape.b = center + up * reach;
            add(shape);
        }
        if (const auto* character = e.tryGet<physics::CharacterController>()) {
            gfx::FireShape shape;
            shape.type = gfx::FireShape::Type::Capsule;
            shape.radius = character->radius * std::max(scale.x, scale.z);
            const float reach = std::max(0.5f * character->height * scale.y - shape.radius, 0.0f);
            const Vec3 center = ecs::transformPoint(m, character->center);
            shape.a = center - Vec3{0.0f, reach, 0.0f};
            shape.b = center + Vec3{0.0f, reach, 0.0f};
            add(shape);
        }
        if (const auto* mesh = e.tryGet<physics::MeshCollider>(); mesh != nullptr && !mesh->material.is_trigger && bounds) {
            const auto* body = e.tryGet<physics::Rigidbody>();
            Vec3 low{};
            Vec3 high{};
            // (La caja de un nivel entero no dejaria sitio al aire.)
            if ((mesh->convex || (body != nullptr && body->type != physics::BodyType::Static)) && bounds(e, low, high)) {
                gfx::FireShape shape;
                shape.type = gfx::FireShape::Type::Box;
                shape.a = ecs::transformPoint(m, (low + high) * 0.5f);
                shape.b = Vec3{(high.x - low.x) * scale.x, (high.y - low.y) * scale.y, (high.z - low.z) * scale.z} * 0.5f;
                shape.rotation = rotation;
                add(shape);
            }
        }
    }
    s.last = std::move(now);
}

// --- Sin simular (moviles, calidad Baja) --------------------------------------

// Una zona pequena de FirePass con un redondel que arde.
gfx::FireZone zoneFor(const gfx::FireVolumeDesc& d, FireVolumeState& s, float level) {
    constexpr int kSide = 24;
    const float rounded = std::round(level * 16.0f) / 16.0f;
    if (!s.cells || s.cells_level != rounded) {
        auto cells = std::make_shared<std::vector<std::uint8_t>>(static_cast<std::size_t>(kSide) * kSide * 4);
        const float side = d.size.x;
        for (int z = 0; z < kSide; ++z) {
            for (int x = 0; x < kSide; ++x) {
                const float px = ((static_cast<float>(x) + 0.5f) / kSide - 0.5f) * side;
                const float pz = ((static_cast<float>(z) + 0.5f) / kSide - 0.5f) * side;
                const float away = std::hypot(px / std::max(d.source_size.x, 0.06f * side), pz / std::max(d.source_size.z, 0.06f * side));
                const float heat = std::clamp(1.6f - away, 0.0f, 1.0f) * rounded;
                const float smoke = std::clamp(1.8f - away, 0.0f, 1.0f) * rounded * std::clamp(0.3f * d.soot + 0.15f * d.smoke_source, 0.0f, 1.0f);
                std::uint8_t* c = cells->data() + 4 * static_cast<std::size_t>(x + kSide * z);
                c[1] = static_cast<std::uint8_t>(255.0f * heat * d.flame);
                c[2] = static_cast<std::uint8_t>(255.0f * smoke);
                c[3] = static_cast<std::uint8_t>(255.0f * smoke * 0.7f);
            }
        }
        s.cells = std::move(cells);
        if (!s.heights) s.heights = std::make_shared<std::vector<float>>(static_cast<std::size_t>(kSide) * kSide, 0.0f);
        s.cells_level = rounded;
    }
    gfx::FireZone z;
    z.origin = Vec3{d.position.x - 0.5f * d.size.x, d.position.y, d.position.z - 0.5f * d.size.x};
    z.size = d.size.x;
    z.resolution = kSide;
    z.cells = s.cells;
    z.heights = s.heights;
    z.ground_min = z.ground_max = d.position.y;
    z.flame_height = d.flame_height;
    z.flame_intensity = d.flame_intensity;
    z.smoke_height = d.size.y;
    z.smoke_density = std::min(d.smoke_density, 2.0f);
    z.smoke_rise = 1.5f;
    z.smoke_color = d.smoke_color;
    z.wind = Vec2{d.wind.x, d.wind.z};
    // Las llamas de un incendio son de unos 3 m; estas, las mismas a su tamano.
    z.scale = std::clamp(std::max(d.flame > 0.0f ? d.flame_height : 0.0f, 2.0f * std::max(d.source_size.x, d.source_size.z)) / 3.0f, 0.05f, 0.99f);
    return z;
}

}  // namespace

void collectFireVolumes(ecs::World& world, const gfx::VulkanRenderer& renderer, const Vec3& eye, const FireBounds& bounds,
                        std::vector<gfx::FireVolumeDesc>& volumes, std::vector<gfx::FireZone>& zones,
                        std::vector<scene::PointLight>& lights) {
    auto view = world.registry().view<FireVolume>();
    if (view.begin() == view.end()) return;
    Vec3 sky_wind{};
    for (const entt::entity handle : world.registry().view<ecs::Sky>()) {
        const ecs::Entity e = world.wrap(handle);
        if (!e.activeInHierarchy()) continue;
        const ecs::Sky& sky = e.get<ecs::Sky>();
        const float a = sky.wind_direction * core::kPi / 180.0f;
        sky_wind = Vec3{std::cos(a), 0.0f, std::sin(a)} * (std::max(sky.wind_speed, 0.0f) * kSkyWind);
        break;
    }
    struct Item {
        float size = 0.0f;  // lo grande que se ve
        float rank = 0.0f;  // quien va primero
        FireVolume* fire = nullptr;
        FireVolumeState* state = nullptr;
        gfx::FireVolumeDesc desc;
        float delta = 0.0f;
    };
    std::vector<Item> items;
    const bool simulated = renderer.fireSimulated();
    for (const entt::entity handle : view) {
        const ecs::Entity e = world.wrap(handle);
        FireVolume& f = view.get<FireVolume>(handle);
        if (!f.enabled || !f.state || f.state->owner != handle || !f.state->started || !e.activeInHierarchy()) continue;
        FireVolumeState& s = *f.state;
        const float dt = std::exchange(s.pending, 0.0f);
        if (s.finished) continue;
        Vec3 position{};
        core::Quat rotation{};
        Vec3 scale{};
        ecs::decomposeMatrix(e.worldMatrix(), position, rotation, scale);
        const Vec3 aside = ecs::quatRotate(rotation, Vec3{1.0f, 0.0f, 0.0f});
        const float yaw = std::atan2(-aside.z, aside.x);
        Vec3 wind{};
        if (f.sky_wind) {
            // Lo que hay arriba de la caja (junto al suelo ya lo frena la simulacion). Lo
            // que no esta en el suelo suele ir en la mano o en una pared: menos.
            const float grow = std::clamp(std::cbrt(std::abs(scale.x * scale.y * scale.z)), 0.01f, 100.0f);
            const float top = f.smoke_height * grow;
            wind = sky_wind * (f.ground ? windAt(top) : (top < 4.0f ? 0.35f : windAt(4.0f + 0.5f * top)));
        } else {
            const float a = f.wind_direction * core::kPi / 180.0f;
            wind = Vec3{std::cos(a), 0.0f, std::sin(a)} * std::max(f.wind_speed, 0.0f);
        }
        Item item;
        item.fire = &f;
        item.state = &s;
        item.delta = dt;
        item.desc = describe(f, position, scale, yaw, wind);
        gfx::FireVolumeDesc& d = item.desc;
        d.id = s.id;
        d.seed = static_cast<float>(s.id % 1024u) * 0.6180340f;
        d.seed -= std::floor(d.seed);
        d.delta = dt;
        d.flame *= s.level;
        d.smoke_source *= s.level;
        d.blast = s.time < f.blast_time ? d.blast : 0.0f;
        // Rachas: el viento no sopla parejo (la caja no cambia con ellas).
        const float phase = static_cast<float>(s.id % 97u);
        d.wind = d.wind * (1.0f + 0.22f * std::sin(0.61f * s.clock + phase) + 0.13f * std::sin(1.47f * s.clock + 2.1f * phase));
        const float away = std::max(core::length(position + d.offset - eye) - 0.5f * d.size.x, 0.3f);
        item.size = std::max(d.size.x, 0.5f * d.size.y) / away;
        // Sin simular solo se dibujan cuatro: antes la hoguera de al lado que el humo del fondo.
        const float flames = d.flame > 0.0f ? std::max(d.flame_height, 2.0f * d.source_size.x) : 0.0f;
        const float puffs = 0.1f * d.size.x * std::clamp(0.3f * d.soot + 0.15f * d.smoke_source, 0.0f, 1.0f);
        item.rank = simulated ? item.size : std::max(flames, puffs) / away;
        items.push_back(std::move(item));
    }
    std::ranges::sort(items, [](const Item& a, const Item& b) { return a.rank != b.rank ? a.rank > b.rank : a.desc.id < b.desc.id; });

    for (Item& item : items) {
        const FireVolume& f = *item.fire;
        FireVolumeState& s = *item.state;
        gfx::FireVolumeDesc& d = item.desc;

        // --- La luz ---
        scene::PointLight light;
        gfx::FireVolumes::Emission emission;
        const bool known = simulated && renderer.fireVolumeEmission(s.id, emission);
        if (f.light && f.light_intensity > 0.0f && f.flame > 0.0f &&
            gfx::FireVolumes::lamp(known ? &emission : nullptr, d, s.clock, item.delta, s.light, light)) {
            light.intensity *= f.light_intensity;
            light.range = f.light_range > 0.0f ? f.light_range : std::min(light.range * std::sqrt(f.light_intensity), 120.0f);
            light.cast_shadows = f.light_shadows;
            lights.push_back(light);
        }

        // --- Lo que se ve ---
        if (item.size < 0.003f) continue;  // menos de un pixel
        if (!simulated) {
            if (zones.size() < gfx::kFireZoneSlots) zones.push_back(zoneFor(d, s, s.level));
            continue;
        }
        if (volumes.size() >= gfx::FireVolumes::kMaxVolumes) continue;
        if (f.obstacles && item.size > 0.02f) addShapes(world, s, bounds, item.delta, d);
        volumes.push_back(std::move(d));
    }
}

// --- Acciones ----------------------------------------------------------------

void play(ecs::Entity entity) {
    FireVolume* f = entity.valid() ? entity.tryGet<FireVolume>() : nullptr;
    if (f == nullptr) return;
    FireVolumeState& s = ensureState(*f, entity.handle());
    if (s.playing && f->duration <= 0.0f) return;
    if (s.mode == FireMode::Edit && !s.started) s.mode = FireMode::Play;
    ignite(s, *f, s.finished || s.id == 0);
}

void stop(ecs::Entity entity, bool now) {
    FireVolume* f = entity.valid() ? entity.tryGet<FireVolume>() : nullptr;
    if (f == nullptr) return;
    FireVolumeState& s = ensureState(*f, entity.handle());
    if (s.mode == FireMode::Edit && !s.started) s.mode = FireMode::Play;
    s.started = true;
    s.playing = false;
    if (now) {
        s.level = 0.0f;
        s.finished = true;
    }
}

bool isBurning(ecs::Entity entity) {
    const FireVolumeState* s = stateOf(entity);
    return s != nullptr && s->started && !s->finished && s->level > 0.02f && entity.get<FireVolume>().flame > 0.0f;
}

bool isPlaying(ecs::Entity entity) {
    const FireVolume* f = entity.valid() ? entity.tryGet<FireVolume>() : nullptr;
    if (f == nullptr || !f->enabled) return false;
    const FireVolumeState* s = stateOf(entity);
    // (Recien creado: se enciende en el siguiente cuadro.)
    if (s == nullptr || (!s->started && !s->finished)) return f->play_on_start;
    return s->playing && !s->finished;
}

FireVolumeInfo info(ecs::Entity entity) {
    FireVolumeInfo out;
    if (const FireVolumeState* s = stateOf(entity)) {
        out.started = s->started;
        out.playing = s->started && s->playing;
        out.finished = s->finished;
        out.time = s->time;
        out.level = s->level;
        out.id = s->id;
        out.light_position = s->light.position;
        out.light_intensity = s->light.power;
    }
    return out;
}

ecs::Entity spawn(ecs::World& world, gfx::FirePreset preset, const Vec3& position, float scale, float seconds) {
    if (preset >= gfx::FirePreset::Count) preset = gfx::FirePreset::Campfire;
    ecs::Entity e = world.create(firePresetName(preset));
    e.setWorldPosition(position);
    const float grow = std::isfinite(scale) ? std::clamp(scale, 0.05f, 50.0f) : 1.0f;
    e.setLocalScale(Vec3{grow, grow, grow});
    FireVolume& f = e.add<FireVolume>();
    f.prepare(preset);
    f.play_on_start = true;
    if (seconds > 0.0f && preset != gfx::FirePreset::Explosion) f.duration = seconds;
    f.destroy_when_done = f.duration > 0.0f;
    return e;
}

float flameHeatAt(ecs::World& world, const Vec3& position) {
    float best = 0.0f;
    for (const entt::entity handle : world.registry().view<FireVolume>()) {
        const ecs::Entity e = world.wrap(handle);
        const FireVolumeState* s = stateOf(e);
        const FireVolume& f = e.get<FireVolume>();
        if (s == nullptr || !s->started || s->finished || f.flame <= 0.0f) continue;
        Vec3 at{};
        core::Quat rotation{};
        Vec3 scale{};
        ecs::decomposeMatrix(e.worldMatrix(), at, rotation, scale);
        const gfx::FireVolumeDesc d = describe(f, at, scale, 0.0f, Vec3{});
        // Una bola de fuego mide bastante mas que lo que explota.
        const float swell = f.blast > 0.0f ? 1.0f + 0.25f * f.blast * std::min(s->time, f.blast_time) : 1.0f;
        const float level = f.blast > 0.0f && s->time < 1.2f ? 1.0f : s->level * f.flame;
        const Vec3 away = position - d.position;
        const float aside = std::hypot(away.x / std::max(d.source_size.x * swell, 0.02f), away.z / std::max(d.source_size.z * swell, 0.02f));
        const float up = away.y / std::max(d.flame_height * (f.blast > 0.0f ? 1.0f : 0.85f), 0.05f);
        if (up < -0.35f || up > 1.4f) continue;
        const float inside = std::clamp(1.9f - aside, 0.0f, 1.0f) * std::clamp((1.4f - up) / 0.6f, 0.0f, 1.0f);
        best = std::max(best, inside * level);
    }
    return best;
}

}  // namespace cramion::fire
