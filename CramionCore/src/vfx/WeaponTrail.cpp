#include "CramionCore/vfx/WeaponTrail.h"

#include "CramionCore/ecs/World.h"

#include <CramionFX/vk/VulkanRenderer.h>
#include <CramionFX/vk/WeaponTrailPass.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace cramion::vfx {

using core::Vec3;

void WeaponTrail::reflect(ecs::PropertyVisitor& v) {
    static constexpr std::array<const char*, 4> kStyles = {"Acero", "Energia", "Fuego", "Hielo"};
    v.field({"enabled", "Activa", "Apagada, lo que ya hay se deshace y no sale mas"}, enabled);
    v.enumeration({"style", "Estilo", "Acero: el aire que corta la hoja, casi transparente. Energia, Fuego y Hielo brillan"}, style,
                  kStyles);
    v.field({"base", "Principio de la hoja", "En el espacio del objeto (m): donde empieza el filo, junto a la empunadura"}, base,
            ecs::Vec3Kind::Position);
    v.field({"tip", "Punta de la hoja", "En el espacio del objeto (m)"}, tip, ecs::Vec3Kind::Position);
    v.field({"color", "Color", "Multiplica al del estilo"}, color, ecs::Vec3Kind::Color);
    v.field({"intensity", "Brillo"}, intensity, ecs::FloatRange{0.0f, 20.0f, 0.01f, "%.2f"});
    v.field({"opacity", "Opacidad"}, opacity, ecs::FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
    v.field({"lifetime", "Duracion", "Lo que tarda en deshacerse (s): 0.15 a 0.25 para una espada"}, lifetime,
            ecs::FloatRange{0.03f, 2.0f, 0.01f, "%.2f s"});
    v.field({"min_speed", "Velocidad minima",
             "Lo rapido que tiene que ir la punta respecto a la empunadura para que se vea (m/s). 0 = siempre"},
            min_speed, ecs::FloatRange{0.0f, 50.0f, 0.1f, "%.1f m/s"});
    v.field({"distortion", "Aire", "Cuanto tuerce el aire lo que hay detras"}, distortion,
            ecs::FloatRange{0.0f, 4.0f, 0.01f, "%.2f"});
}

void registerWeaponTrailComponents() {
    auto& r = ecs::ComponentRegistry::instance();
    if (r.find("WeaponTrail") == nullptr) r.registerComponent<WeaponTrail>("WeaponTrail", "Estela de arma", "Efectos");
}

namespace {

constexpr std::size_t kMaxSamples = 160;
constexpr float kTeleport = 8.0f;  // m en un frame: no es un golpe, es que la han cambiado de sitio

Vec3 transformPoint(const core::Mat4& m, const Vec3& p) {
    return Vec3{m.m[0][0] * p.x + m.m[1][0] * p.y + m.m[2][0] * p.z + m.m[3][0],
                m.m[0][1] * p.x + m.m[1][1] * p.y + m.m[2][1] * p.z + m.m[3][1],
                m.m[0][2] * p.x + m.m[1][2] * p.y + m.m[2][2] * p.z + m.m[3][2]};
}

Vec3 catmullRom(const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& d, float t) {
    const float t2 = t * t;
    const float t3 = t2 * t;
    return (b * 2.0f + (c - a) * t + (a * 2.0f - b * 5.0f + c * 4.0f - d) * t2 + (b * 3.0f - a - c * 3.0f + d) * t3) * 0.5f;
}

// El movimiento de la hoja (rigida) entre dos posturas: un giro alrededor de un centro, mas lo que avance a lo largo del eje.
// Exacto por mucho que gire en un frame; una curva por puntos se quiebra en cuanto el juego da un tiron.
struct BladeTurn {
    bool valid = false;  // casi no gira: vale la curva
    Vec3 axis{};
    Vec3 center{};
    float angle = 0.0f;
    float slide = 0.0f;

    BladeTurn(const Vec3& base0, const Vec3& tip0, const Vec3& base1, const Vec3& tip1) {
        const Vec3 d0 = tip0 - base0;
        const Vec3 d1 = tip1 - base1;
        const Vec3 c = core::cross(d0, d1);
        const float s = core::length(c);
        angle = std::atan2(s, core::dot(d0, d1));
        if (angle < 0.05f || s < 1e-6f) return;
        axis = c * (1.0f / s);
        const Vec3 moved = base1 - base0;
        slide = core::dot(moved, axis);
        const Vec3 flat = moved - axis * slide;
        center = base0 + flat * 0.5f + core::cross(axis, flat) * (0.5f / std::tan(angle * 0.5f));
        valid = true;
    }
    Vec3 at(const Vec3& p, float t) const {
        const float a = angle * t;
        const Vec3 r = p - center;
        return center + r * std::cos(a) + core::cross(axis, r) * std::sin(a) +
               axis * (core::dot(axis, r) * (1.0f - std::cos(a)) + slide * t);
    }
};

}  // namespace

void advanceWeaponTrail(WeaponTrail& trail, const core::Mat4& world, float dt) {
    if (dt <= 0.0f) return;
    const float life = std::max(trail.lifetime, 0.03f);
    for (WeaponTrail::Sample& s : trail.samples) s.age += dt;
    // (Se queda una ya caducada: el ultimo tramo se apaga en ella en vez de desaparecer de golpe.)
    std::size_t dead = 0;
    while (dead + 1 < trail.samples.size() && trail.samples[dead + 1].age >= life) ++dead;
    if (dead + 1 == trail.samples.size() && trail.samples[dead].age >= life) ++dead;
    trail.samples.erase(trail.samples.begin(), trail.samples.begin() + static_cast<std::ptrdiff_t>(dead));

    const Vec3 base = transformPoint(world, trail.base);
    const Vec3 tip = transformPoint(world, trail.tip);
    // Ni media vuelta de golpe: es una animacion que vuelve a empezar, y no hay arco que seguir.
    const Vec3 blade = tip - base;
    const Vec3 last_blade = trail.last_tip - trail.last_base;
    const bool flipped = core::dot(blade, last_blade) < -0.35f * core::length(blade) * core::length(last_blade);
    const bool jumped = trail.has_last && (flipped || core::length(tip - trail.last_tip) > kTeleport);
    if (jumped) trail.samples.clear();
    if (trail.enabled && trail.has_last && !jumped) {
        const Vec3 moved = tip - trail.last_tip;
        const float speed = core::length(moved - (base - trail.last_base)) / dt;
        float strength = trail.min_speed <= 0.0f
                             ? 1.0f
                             : std::clamp((speed - trail.min_speed) / std::max(trail.min_speed, 0.5f), 0.0f, 1.0f);
        const float distance = core::length(moved);
        trail.travelled += distance;
        // Parada no apunta nada, salvo la que cierra el golpe.
        const bool was_on = !trail.samples.empty() && trail.samples.back().strength > 0.0f;
        if ((strength > 0.0f && distance > 1e-4f) || was_on) {
            if (trail.samples.empty()) {
                trail.samples.push_back({trail.last_base, trail.last_tip, dt, 0.0f, trail.travelled - distance});
            } else {
                // Que un frame suelto mas lento no la corte.
                strength = std::max(strength, trail.samples.back().strength - dt / 0.05f);
            }
            trail.samples.push_back({base, tip, 0.0f, std::max(strength, 0.0f), trail.travelled});
            if (trail.samples.size() > kMaxSamples) trail.samples.erase(trail.samples.begin());
        }
    }
    if (trail.samples.empty()) trail.travelled = 0.0f;
    trail.last_base = base;
    trail.last_tip = tip;
    trail.has_last = true;
}

void buildWeaponTrail(const WeaponTrail& trail, float seed, std::vector<gfx::WeaponTrailVertex>& out) {
    const std::vector<WeaponTrail::Sample>& s = trail.samples;
    if (s.size() < 2 || trail.opacity <= 0.0f) return;
    const float life = std::max(trail.lifetime, 0.03f);
    const auto linear = [](float c) { return std::pow(std::max(c, 0.0f), 2.2f); };
    const Vec3 color = Vec3{linear(trail.color.x), linear(trail.color.y), linear(trail.color.z)} * std::max(trail.intensity, 0.0f);

    constexpr int kAcross = 4;  // tramos de la empunadura a la punta (el arco se abre: con uno solo se torceria el dibujo)
    std::array<gfx::WeaponTrailVertex, kAcross + 1> before{};
    std::array<gfx::WeaponTrailVertex, kAcross + 1> now{};
    const auto row = [&](std::array<gfx::WeaponTrailVertex, kAcross + 1>& r, const Vec3& base, const Vec3& tip, float age,
                         float strength, float along) {
        for (int i = 0; i <= kAcross; ++i) {
            const float across = static_cast<float>(i) / kAcross;
            gfx::WeaponTrailVertex& v = r[static_cast<std::size_t>(i)];
            v.position = base + (tip - base) * across;
            v.age = std::clamp(age / life, 0.0f, 1.0f);
            v.color = color;
            v.across = across;
            v.along = along;
            v.strength = strength * std::clamp(trail.opacity, 0.0f, 1.0f);
            v.style = static_cast<float>(std::clamp(trail.style, 0, 3));
            v.distortion = std::max(trail.distortion, 0.0f);
            v.seed = seed;
        }
    };
    row(before, s[0].base, s[0].tip, s[0].age, s[0].strength, s[0].along);
    for (std::size_t i = 0; i + 1 < s.size(); ++i) {
        const WeaponTrail::Sample& a = s[i];
        const WeaponTrail::Sample& b = s[i + 1];
        const WeaponTrail::Sample& previous = s[i > 0 ? i - 1 : 0];
        const WeaponTrail::Sample& next = s[std::min(i + 2, s.size() - 1)];
        const BladeTurn turn(a.base, a.tip, b.base, b.tip);
        const int steps = std::clamp(static_cast<int>(std::ceil(std::max(core::length(b.tip - a.tip) / 0.06f, turn.angle / 0.07f))), 1, 32);
        for (int k = 1; k <= steps; ++k) {
            const float t = static_cast<float>(k) / static_cast<float>(steps);
            const auto mix = [t](float x, float y) { return x + (y - x) * t; };
            row(now, turn.valid ? turn.at(a.base, t) : catmullRom(previous.base, a.base, b.base, next.base, t),
                turn.valid ? turn.at(a.tip, t) : catmullRom(previous.tip, a.tip, b.tip, next.tip, t),
                mix(a.age, b.age), mix(a.strength, b.strength), mix(a.along, b.along));
            for (std::size_t c = 0; c < kAcross; ++c) {
                out.insert(out.end(), {before[c], now[c], now[c + 1], before[c], now[c + 1], before[c + 1]});
            }
            std::swap(before, now);
        }
    }
}

void syncWeaponTrails(ecs::World& world, gfx::VulkanRenderer& renderer, float delta_seconds) {
    std::vector<gfx::WeaponTrailVertex> vertices;
    for (const entt::entity h : world.registry().view<WeaponTrail>()) {
        const ecs::Entity e = world.wrap(h);
        WeaponTrail& trail = e.get<WeaponTrail>();
        if (!e.activeInHierarchy()) {
            trail.samples.clear();
            trail.has_last = false;
            continue;
        }
        advanceWeaponTrail(trail, e.worldMatrix(), delta_seconds);
        buildWeaponTrail(trail, static_cast<float>(static_cast<std::uint32_t>(h) % 61u) * 1.7f, vertices);
    }
    renderer.setWeaponTrails(std::move(vertices));
}

}  // namespace cramion::vfx
