#include "CramionFX/vk/FireVolumes.h"

#include "CramionFX/vk/FirePass.h"
#include "CramionFX/vk/VolumetricClouds.h"
#include "CramionFX/vk/VulkanCompat.h"
#include "CramionFX/vk/VulkanDevice.h"
#include "CramionFX/vk/VulkanShader.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <numeric>

namespace cramion::gfx {
namespace {

using core::Vec3;
using core::Vec4;
using Stage = vk::PipelineStageFlagBits2;
using Access = vk::AccessFlagBits2;

constexpr std::size_t kNone = std::numeric_limits<std::size_t>::max();
constexpr std::uint32_t kGridBindings = 15;
constexpr std::uint32_t kFrameBindings = 20;
constexpr std::uint32_t kShadowTiles = 4;       // casillas de la sombra del humo (cloud_layer.glsl)
constexpr std::uint32_t kShadowTileSize = 256;
// Una llama alumbra lo que la rodea con la luz que de verdad sale de ella por este factor:
// sin el, y con la exposicion de un juego, apenas se notaria en el suelo de al lado.
constexpr float kLampGain = 9.0f;
// Lo que se puede apartar la llama de su lampara sin moverla (m).
float lampPlay(const FireVolumeDesc& d) { return 0.12f * d.flame_height + 0.05f; }
constexpr std::int32_t kFlagFloor = 1;
constexpr std::int32_t kFlagTiled = 2;
constexpr std::int32_t kFlagZone = 4;
constexpr std::uint64_t kZoneIds = 1ull << 62;    // los de los incendios
constexpr std::uint64_t kCarpetId = 1ull << 63;   // el de su alfombra de llamas

// Celdas de velocidad a lo ancho segun la calidad, y cuantas rejillas y celdas
// (de velocidad) puede haber en marcha a la vez.
constexpr std::array<float, 4> kAcross = {24.0f, 40.0f, 64.0f, 88.0f};
constexpr std::array<std::int64_t, 4> kGridCells = {40000, 120000, 270000, 700000};
constexpr std::array<std::int64_t, 4> kTotalCells = {120000, 360000, 1000000, 2800000};
constexpr std::array<std::uint32_t, 4> kGridCount = {3, 5, 8, 12};
constexpr std::array<float, 4> kRaySteps = {48.0f, 72.0f, 110.0f, 160.0f};

Vec4 toVec4(const Vec3& v, float w) { return Vec4{v.x, v.y, v.z, w}; }

std::uint32_t groupsOf(std::int32_t cells, std::int32_t local) {
    return static_cast<std::uint32_t>(std::max((cells + local - 1) / local, 1));
}

vk::Rect2D unite(const vk::Rect2D& a, const vk::Rect2D& b) {
    if (a.extent.width == 0 || a.extent.height == 0) return b;
    if (b.extent.width == 0 || b.extent.height == 0) return a;
    const std::int32_t x0 = std::min(a.offset.x, b.offset.x);
    const std::int32_t y0 = std::min(a.offset.y, b.offset.y);
    const std::int32_t x1 = std::max(a.offset.x + static_cast<std::int32_t>(a.extent.width), b.offset.x + static_cast<std::int32_t>(b.extent.width));
    const std::int32_t y1 = std::max(a.offset.y + static_cast<std::int32_t>(a.extent.height), b.offset.y + static_cast<std::int32_t>(b.extent.height));
    return vk::Rect2D{vk::Offset2D{x0, y0}, vk::Extent2D{static_cast<std::uint32_t>(x1 - x0), static_cast<std::uint32_t>(y1 - y0)}};
}

bool isEmpty(const vk::Rect2D& r) { return r.extent.width == 0 || r.extent.height == 0; }

// Lo de fire_composite.frag y fire_reflect.frag.
struct CompositePush {
    Vec4 reach{};  // x = donde acaba el ultimo fuego (km), y = lo mas clara que sale una llama
};

// Lo mas clara que sale una llama con esa exposicion (fireFilm): de dia, lo que recorta una
// camara, y se queda naranja y amarilla; de noche deslumbra algo mas.
float brightestFlame(float exposure) {
    const float dark = std::clamp(std::log2(exposure / 0.6f) / std::log2(2.0f / 0.6f), 0.0f, 1.0f);
    return (1.3f + 0.5f * dark * dark * (3.0f - 2.0f * dark)) / exposure;
}

// Lo que hace que dos fuegos se puedan ver con la misma simulacion.
std::uint64_t likeness(const FireVolumeDesc& d) {
    std::uint64_t hash = 1469598103934665603ull;
    const auto add = [&](float value, float step) {
        const auto q = static_cast<std::int64_t>(std::lround(value / step));
        hash = (hash ^ static_cast<std::uint64_t>(q)) * 1099511628211ull;
    };
    add(d.size.x, 0.1f);
    add(d.size.y, 0.1f);
    add(d.size.z, 0.1f);
    add(d.floor ? 1.0f : 0.0f, 1.0f);
    add(static_cast<float>(d.source), 1.0f);
    add(d.source_size.x, 0.02f);
    add(d.source_size.z, 0.02f);
    add(d.flame_height, 0.05f);
    add(d.flame > 0.05f ? 1.0f : 0.0f, 1.0f);
    add(d.smoke_source, 0.1f);
    add(d.soot, 0.1f);
    add(d.wind.x, 1.0f);
    add(d.wind.z, 1.0f);
    add(d.blast > 0.0f ? 1.0f : 0.0f, 1.0f);
    add(static_cast<float>(d.zone), 1.0f);
    add(d.tiled ? 1.0f : 0.0f, 1.0f);
    return hash;
}

}  // namespace

// --- Los de fabrica --------------------------------------------------------

FireVolumeDesc FireVolumes::preset(FirePreset preset) {
    FireVolumeDesc d;
    switch (preset) {
        case FirePreset::Torch:
            d.size = Vec3{0.8f, 1.5f, 0.8f};
            d.floor = false;
            d.source = FireVolumeDesc::Source::Sphere;
            d.source_size = Vec3{0.055f, 0.05f, 0.055f};
            d.flame_height = 0.38f;
            d.exit_speed = 0.35f;
            d.soot = 0.16f;
            d.smoke_life = 1.3f;
            d.smoke_density = 0.7f;
            break;
        case FirePreset::Fireplace:
            d.size = Vec3{1.5f, 1.9f, 1.1f};
            d.source = FireVolumeDesc::Source::Box;
            d.source_size = Vec3{0.34f, 0.05f, 0.13f};
            d.flame_height = 0.62f;
            d.exit_speed = 0.4f;
            d.soot = 0.12f;
            d.smoke_life = 1.6f;
            d.smoke_density = 0.6f;
            d.turbulence = 0.8f;
            break;
        case FirePreset::ChimneySmoke:
            d.size = Vec3{6.0f, 16.0f, 6.0f};
            d.floor = false;
            d.source_size = Vec3{0.22f, 0.10f, 0.22f};
            d.flame = 0.0f;
            d.smoke_source = 5.0f;
            d.smoke_heat = 0.16f;
            d.exit_speed = 1.0f;
            d.flame_height = 1.6f;
            d.smoke_color = Vec3{0.80f, 0.80f, 0.82f};
            d.smoke_density = 0.6f;
            d.smoke_life = 9.0f;
            d.cooling = 0.25f;
            d.ember = 0.0f;
            d.detail = 0.7f;
            break;
        case FirePreset::BlackSmoke:
            d.size = Vec3{9.0f, 24.0f, 9.0f};
            d.source_size = Vec3{0.95f, 0.28f, 0.95f};
            d.flame_height = 2.3f;
            d.exit_speed = 1.4f;
            d.soot = 9.0f;
            d.smoke_color = Vec3{0.27f, 0.255f, 0.24f};
            d.smoke_density = 3.2f;
            d.smoke_life = 30.0f;
            d.cooling = 0.45f;
            d.ember = 0.55f;
            d.detail = 0.8f;
            break;
        case FirePreset::Car:
            d.size = Vec3{9.0f, 22.0f, 9.0f};
            d.source = FireVolumeDesc::Source::Box;
            d.source_size = Vec3{0.75f, 0.30f, 1.7f};
            d.flame_height = 2.0f;
            d.exit_speed = 0.8f;
            d.soot = 3.6f;
            d.smoke_color = Vec3{0.28f, 0.265f, 0.25f};
            d.smoke_density = 2.8f;
            d.smoke_life = 25.0f;
            d.cooling = 0.5f;
            d.ember = 0.5f;
            d.detail = 0.8f;
            break;
        case FirePreset::Explosion:
            d.size = Vec3{16.0f, 18.0f, 16.0f};
            d.source = FireVolumeDesc::Source::Sphere;
            d.source_size = Vec3{1.0f, 1.0f, 1.0f};
            d.blast = 13.0f;
            d.flame_height = 5.0f;
            d.flame_life = 1.7f;
            d.exit_speed = 3.0f;
            d.soot = 5.0f;
            d.smoke_color = Vec3{0.34f, 0.315f, 0.29f};
            d.smoke_density = 2.4f;
            d.smoke_life = 8.0f;
            d.cooling = 0.8f;
            d.turbulence = 1.6f;
            d.ember = 0.8f;
            d.detail = 0.8f;
            break;
        case FirePreset::Campfire:
        case FirePreset::Count:
            d.size = Vec3{1.5f, 3.0f, 1.5f};
            d.source_size = Vec3{0.30f, 0.15f, 0.30f};  // arde toda la pila de lena, no solo el suelo
            d.flame_height = 1.15f;
            d.soot = 0.30f;
            d.smoke_life = 3.5f;
            d.smoke_density = 0.8f;
            break;
    }
    return d;
}

// --- Las cuentas -----------------------------------------------------------

std::array<std::int32_t, 3> FireVolumes::gridFor(const Vec3& size, float across, std::int64_t max_cells) {
    const float width = std::max(std::max(size.x, size.z), 0.05f);
    float cell = width / std::max(across, 16.0f);
    const auto cells_for = [&](float h) {
        const auto side = [&](float meters) {
            return std::clamp(static_cast<std::int32_t>(std::lround(meters / h / 8.0f)) * 8, 16, 192);
        };
        return std::array<std::int32_t, 3>{side(size.x), side(size.y), side(size.z)};
    };
    std::array<std::int32_t, 3> n = cells_for(cell);
    // Sin pasarse de memoria (ni de lo que cabe en el nivel grueso de la presion).
    const std::int64_t most = std::min<std::int64_t>(max_cells, 1200 * 512);
    for (int i = 0; i < 80 && static_cast<std::int64_t>(n[0]) * n[1] * n[2] > most; ++i) {
        cell *= 1.08f;
        n = cells_for(cell);
    }
    return n;
}

std::vector<std::array<std::int32_t, 3>> FireVolumes::shareGrids(const std::vector<GridWish>& wishes, std::int64_t each, std::int64_t total) {
    std::vector<std::array<std::int32_t, 3>> grids(wishes.size());
    float share = 1.0f;
    for (int i = 0; i < 32; ++i) {
        std::int64_t used = 0;
        for (std::size_t k = 0; k < wishes.size(); ++k) {
            grids[k] = gridFor(wishes[k].size, std::max(wishes[k].across * share, 16.0f), each);
            used += static_cast<std::int64_t>(grids[k][0]) * grids[k][1] * grids[k][2];
        }
        if (used <= total) break;
        share *= 0.94f;
    }
    return grids;
}

void FireVolumes::fitWind(FireVolumeDesc& d) {
    const float wind = std::sqrt(d.wind.x * d.wind.x + d.wind.z * d.wind.z);
    if (!(wind > 0.05f)) return;
    const Vec3 toward{d.wind.x / wind, 0.0f, d.wind.z / wind};
    // Cuanto se aparta el humo mientras sube toda la caja.
    const float width = std::max(d.size.x, d.size.z);
    const float rise = std::max(0.42f * std::sqrt(42.0f * std::clamp(d.buoyancy, 0.05f, 4.0f) * std::max(d.flame_height, 0.1f)), 0.4f);
    const float grow = std::min(0.55f * wind / rise * d.size.y, 0.8f * width);
    d.size.x += grow * std::abs(toward.x);
    d.size.z += grow * std::abs(toward.z);
    d.offset += toward * (0.5f * grow + std::min(0.12f * width, 0.25f * grow));
}

bool FireVolumes::reaches(const Vec3& position, float range) const {
    return std::ranges::any_of(volumes_, [&](const FireVolumeDesc& d) {
        if (d.tiled) return false;
        const Vec3 low = d.position + d.offset - Vec3{0.5f * d.size.x, 0.2f * d.size.y, 0.5f * d.size.z};
        const Vec3 high = low + Vec3{d.size.x, 1.2f * d.size.y, d.size.z};
        const Vec3 closest{std::clamp(position.x, low.x, high.x), std::clamp(position.y, low.y, high.y), std::clamp(position.z, low.z, high.z)};
        return core::length(position - closest) < range;
    });
}

bool FireVolumes::emission(std::uint64_t id, Emission& out) const {
    if (id == 0) return false;
    for (std::size_t i = 0; i < volumes_.size() && i < assigned_.size(); ++i) {
        if (volumes_[i].id != id || assigned_[i] == kNone || assigned_[i] >= grids_.size()) continue;
        const Grid& g = *grids_[assigned_[i]];
        if (!g.light_known) return false;
        out = g.light_now;
        if (g.owner == id) return true;
        // Se ve con la rejilla de otro igual: la misma luz, en su sitio.
        const auto owner = std::ranges::find_if(volumes_, [&](const FireVolumeDesc& o) { return o.id == g.owner; });
        if (owner == volumes_.end()) return false;
        out.position = out.position + (volumes_[i].position - owner->position);
        return true;
    }
    return false;
}

float FireVolumes::lampShare(const Vec3& position) const {
    for (std::size_t i = 0; i < volumes_.size() && i < assigned_.size(); ++i) {
        Emission seen;
        if (volumes_[i].tiled || volumes_[i].zone >= 0 || !emission(volumes_[i].id, seen)) continue;
        if (core::length(position - seen.position) < 2.0f * lampPlay(volumes_[i])) return 1.0f / kLampGain;
    }
    return 1.0f;
}

bool FireVolumes::lamp(const Emission* seen, const FireVolumeDesc& d, float clock, float delta, Lamp& state, scene::PointLight& out) {
    Vec3 color{1.0f, 0.42f, 0.11f};
    Vec3 at = d.position + Vec3{0.0f, 0.38f * d.flame_height, 0.0f};
    float power = 0.0f;
    float radius = 0.4f * std::max(d.source_size.x, d.source_size.z);
    if (seen != nullptr) {
        power = std::max({seen->color.x, seen->color.y, seen->color.z});
        if (power > 1.0e-6f) color = seen->color * (1.0f / power);
        at = seen->position;
        radius = seen->radius;
    } else {
        const float volume = core::kPi * d.source_size.x * d.source_size.z * d.flame_height;
        const float beat = 0.80f + 0.12f * std::sin(clock * 9.1f + d.seed * 40.0f) + 0.08f * std::sin(clock * 23.7f + d.seed * 90.0f);
        power = 1.1f * std::pow(std::max(volume, 0.0f), 0.75f) * d.flame_intensity * d.flame * beat;
        color = Vec3{color.x * d.flame_tint.x, color.y * d.flame_tint.y, color.z * d.flame_tint.z};
    }
    power *= kLampGain;
    // Los mapas de sombra de una luz quieta no se rehacen: la llama se menea sin mover la
    // luz hasta que se aparta de verdad.
    if (!state.placed || core::length(at - state.position) > lampPlay(d)) state.position = at;
    state.power = state.placed ? state.power + (power - state.power) * (1.0f - std::exp(-std::max(delta, 0.004f) * 30.0f)) : power;
    state.placed = true;
    if (!(state.power > 0.003f)) return false;
    // (Los colores de las luces van como en pantalla: el renderizador los pasa a lineal.)
    const auto shown = [](float c) { return std::pow(std::max(c, 0.0f), 1.0f / 2.2f); };
    out.position = state.position;
    out.color = Vec3{shown(color.x), shown(color.y), shown(color.z)};
    out.intensity = state.power;
    out.range = std::clamp(std::sqrt(state.power / 0.012f), 1.5f, 90.0f);
    out.source_radius = std::clamp(0.7f * radius, 0.03f, 1.5f);
    out.cast_shadows = true;
    return true;
}

GpuFireVolume FireVolumes::tune(const FireVolumeDesc& d, const std::array<std::int32_t, 3>& cells, float cell,
                                const Vec3& box_min) {
    GpuFireVolume g{};
    const auto positive = [](float v, float least) { return std::isfinite(v) ? std::max(v, least) : least; };
    const Vec3 source{positive(d.source_size.x, 0.01f), positive(d.source_size.y, 0.01f), positive(d.source_size.z, 0.01f)};
    const bool zone = d.zone >= 0;
    // El grueso de la llama (en la alfombra y en los incendios, el de una lengua).
    const float radius = zone || d.tiled ? std::max(0.22f * d.flame_height, 0.02f) : std::max(std::min(source.x, source.z), 0.02f);
    const float wide = zone || d.tiled ? radius : std::max(source.x, source.z);
    const float lift = 21.0f * std::clamp(d.buoyancy, 0.0f, 4.0f);  // m/s2 con la llama a tope
    const float height = positive(d.flame_height, 0.05f);
    // Lo que tarda en subir esa altura acelerando con la mitad de la flotacion (y algo mas:
    // por los bordes arde antes, fire_scalars.comp).
    const float life = d.flame_life > 0.0f ? d.flame_life
                                           : std::clamp(1.80f * std::sqrt(2.0f * height / std::max(lift, 2.0f)), 0.10f, 6.0f);
    // Velocidad de lo que sube, para el ruido y la turbulencia.
    const float speed = std::max(0.55f * std::sqrt(2.0f * std::max(lift, 0.5f) * height), 0.3f);

    g.box_min = toVec4(box_min, cell);
    g.box_size = Vec4{static_cast<float>(cells[0]) * cell, static_cast<float>(cells[1]) * cell,
                      static_cast<float>(cells[2]) * cell, d.floor ? d.floor_height : -1.0e6f};
    for (int i = 0; i < 3; ++i) g.grid[i] = cells[static_cast<std::size_t>(i)];
    // (A la caja que se repite le entra por abajo el aire que en un frente de verdad llega
    // por los lados: con suelo, lo caliente no podria subir.)
    g.grid[3] = (d.floor && !d.tiled ? kFlagFloor : 0) | (d.tiled ? kFlagTiled : 0) | (zone ? kFlagZone : 0);
    Vec3 center = d.position;
    if (d.source == FireVolumeDesc::Source::Disc) center.y += source.y;
    g.source = toVec4(center, static_cast<float>(d.source));
    // Un borde de al menos una celda: si no, la fuente se ve a escalones.
    g.source_size = toVec4(Vec3{std::max(source.x, 0.75f * cell), std::max(source.y, 0.5f * cell), std::max(source.z, 0.75f * cell)},
                           std::max(0.30f * radius, 0.6f * cell));
    g.emit = Vec4{std::clamp(d.flame, 0.0f, 1.0f), std::max(d.smoke_source, 0.0f), std::clamp(d.smoke_heat, 0.0f, 1.0f),
                  std::max(d.exit_speed, 0.0f)};
    g.motion = Vec4{lift, 0.7f, 0.12f * std::max(d.swirl, 0.0f), 0.55f * std::max(d.turbulence, 0.0f) * speed / std::max(life, 0.1f)};
    g.decay = Vec4{1.0f / life, 0.9f * std::max(d.cooling, 0.0f), 2.4f * std::max(d.cooling, 0.0f) / std::max(std::sqrt(height), 0.4f),
                   1.0f / positive(d.smoke_life, 0.1f)};
    g.burn = Vec4{std::max(d.expansion, 0.0f), std::max(d.soot, 0.0f) * 2.6f / life, 1.0f / std::max(5.0f * radius, 16.0f * cell),
                  std::max(d.blast, 0.0f)};
    // Un fuego late 1,5 / raiz(diametro) veces por segundo (Pagni): a ese ritmo cambian
    // las manchas de la fuente, de medio fuego de ancho.
    const float beat = 1.5f / std::sqrt(2.0f * std::max(radius, 0.02f));
    g.tongues = Vec4{0.25f / std::max(radius, 0.02f), 0.25f * beat, 3.0f, std::clamp(0.17f * std::sqrt(height), 0.07f, 0.7f)};
    g.flow = Vec4{speed, 0.45f, 1.0f / height, 0.0f};
    g.flame = toVec4(d.flame_tint, 12.0f * std::max(d.flame_intensity, 0.0f));
    const float opacity = d.flame_opacity > 0.0f ? d.flame_opacity : std::clamp(0.6f / radius, 0.25f, 16.0f);
    const float core_kelvin = std::clamp(d.flame_temperature, 1100.0f, 6000.0f);
    g.heat = Vec4{opacity, std::max(core_kelvin * 0.66f, 1000.0f), core_kelvin, std::clamp(d.ember, 0.0f, 1.0f)};
    // Lo que tapa: con la misma densidad, un humo tres veces mas ancho se ve igual de espeso.
    const float extinction = 1.7f * std::max(d.smoke_density, 0.0f) / std::pow(std::max(wide, 0.05f), 0.85f);
    g.smoke = toVec4(d.smoke_color, extinction);
    g.wind = toVec4(d.wind, d.seed - std::floor(d.seed));
    // Bultos de un tercio de la columna; con la rejilla ya fina, menos falta hacen.
    const float bump = std::max(2.6f * wide, 9.0f * cell);
    g.detail = Vec4{std::clamp(d.detail, 0.0f, 1.0f), 1.0f / bump, 1.0f / std::max(9.0f * cell, 0.02f),
                    std::clamp(0.8f * bump / speed, 0.35f, 5.0f)};
    // Con viento el humo se va por un lado: se deshace antes de llegar al borde.
    const float blown = std::sqrt(d.wind.x * d.wind.x + d.wind.z * d.wind.z);
    if (blown > 1.0e-3f) {
        const float much = std::clamp(1.6f * blown / speed, 0.0f, 1.0f);
        g.zone = Vec4{much * d.wind.x / blown, much * d.wind.z / blown, 0.0f, 0.0f};
    }
    const float most = std::max({d.flame_tint.x, d.flame_tint.y, d.flame_tint.z, 1.0e-4f});
    const float vivid = 1.0f - std::min({d.flame_tint.x, d.flame_tint.y, d.flame_tint.z}) / most;
    g.shape = Vec4{std::cos(d.yaw), std::sin(d.yaw), std::clamp((vivid - 0.35f) / 0.4f, 0.0f, 1.0f), 0.0f};
    if (d.tiled) {
        // Lo que se repite tiene que caer entero en la caja.
        const float side = g.box_size.x;
        g.source_size.w = 0.6f * cell;
        g.tongues.x = 1.0f / side;
        g.burn.z = std::max(std::round(side / std::max(5.0f * radius, 12.0f * cell)), 1.0f) / side;
        g.zone = Vec4{};
    }
    if (zone) {
        g.source.y = d.zone_base;
        const auto at_height = [&](float up) { return std::log(1.0f + up / 0.3f) / std::log(1.0f + g.box_size.y / 0.3f); };
        // La llama (que sube a su aire) se tumba con el viento que hay a su altura.
        const float flame_speed = 0.55f * std::sqrt(42.0f * height);
        const float lean = std::min(at_height(0.7f * height) / flame_speed, 1.2f / std::max(blown, 1.0e-3f));
        g.source_size = Vec4{g.zone.x, g.zone.y, lean * d.wind.x, lean * d.wind.z};
        g.zone = Vec4{d.zone_rect.x, d.zone_rect.y, std::max(d.zone_rect.z, 0.1f), height};
        g.shape.w = d.zone_rect.w;
        g.extra[2] = d.zone;
        g.extra[3] = -1;
        g.tongues.x = 1.0f / std::max(14.0f * cell, 6.0f * height);
        g.burn.z = 1.0f / (16.0f * cell);
        g.heat.x = d.flame_opacity > 0.0f ? d.flame_opacity : std::clamp(1.3f / height, 0.08f, 4.0f);
        // (Bocanadas de uno o dos metros con su sombra, como en un incendio de verdad: con
        // menos el humo es un algodon por el que pasa la luz.)
        g.smoke.w = 1.9f * std::max(d.smoke_density, 0.0f);
        const float puff = 10.0f * cell;
        g.detail.y = 1.0f / puff;
        g.detail.w = std::clamp(0.8f * puff / speed, 0.5f, 8.0f);
    }
    g.fade = Vec4{0.70f, 3.0f * cell, std::clamp(d.presence, 0.0f, 1.0f), 1.0f};
    return g;
}

// --- Crear y soltar --------------------------------------------------------

void FireVolumes::create(const VulkanDevice& device, std::uint32_t frames_in_flight, vk::Format color_format,
                         const vk::raii::DescriptorSetLayout& fog_layout) {
    destroy();
    if (compat::lite() || device.physicalDevice().getFeatures().dualSrcBlend != VK_TRUE) return;
    device_ = &device;
    frames_ = frames_in_flight;

    vk::SamplerCreateInfo sampler{};
    sampler.magFilter = vk::Filter::eLinear;
    sampler.minFilter = vk::Filter::eLinear;
    sampler.mipmapMode = vk::SamplerMipmapMode::eLinear;
    sampler.addressModeU = vk::SamplerAddressMode::eClampToEdge;
    sampler.addressModeV = vk::SamplerAddressMode::eClampToEdge;
    sampler.addressModeW = vk::SamplerAddressMode::eClampToEdge;
    sampler.maxLod = VK_LOD_CLAMP_NONE;
    linear_sampler_ = vk::raii::Sampler(device.handle(), sampler);
    sampler.addressModeU = vk::SamplerAddressMode::eRepeat;
    sampler.addressModeW = vk::SamplerAddressMode::eRepeat;
    repeat_sampler_ = vk::raii::Sampler(device.handle(), sampler);
    sampler.magFilter = vk::Filter::eNearest;
    sampler.minFilter = vk::Filter::eNearest;
    sampler.mipmapMode = vk::SamplerMipmapMode::eNearest;
    sampler.addressModeU = vk::SamplerAddressMode::eClampToEdge;
    sampler.addressModeW = vk::SamplerAddressMode::eClampToEdge;
    point_sampler_ = vk::raii::Sampler(device.handle(), sampler);

    // Set 0: un volumen (fire_volume.glsl).
    const auto sampled = vk::DescriptorType::eCombinedImageSampler;
    const auto storage = vk::DescriptorType::eStorageImage;
    const std::array<vk::DescriptorType, kGridBindings> grid_types = {
        sampled, storage, sampled, storage, sampled, storage, sampled, storage, vk::DescriptorType::eStorageBuffer,
        sampled, storage, sampled, storage, sampled, storage};
    std::array<vk::DescriptorSetLayoutBinding, kGridBindings> grid_bindings{};
    for (std::uint32_t i = 0; i < kGridBindings; ++i) {
        grid_bindings[i] = vk::DescriptorSetLayoutBinding{i, grid_types[i], i == 10 ? 4u : 1u, vk::ShaderStageFlagBits::eCompute};
    }
    vk::DescriptorSetLayoutCreateInfo layout_info{};
    layout_info.setBindings(grid_bindings);
    grid_layout_ = vk::raii::DescriptorSetLayout(device.handle(), layout_info);

    // Set 1: el cuadro.
    const auto uniform = vk::DescriptorType::eUniformBuffer;
    const auto buffer = vk::DescriptorType::eStorageBuffer;
    const std::array<vk::DescriptorType, kFrameBindings> frame_types = {
        uniform, uniform, buffer, buffer, sampled, sampled, sampled, uniform, sampled, sampled, buffer, storage, sampled, sampled, storage, buffer, storage, sampled, sampled, storage};
    std::array<vk::DescriptorSetLayoutBinding, kFrameBindings> frame_bindings{};
    for (std::uint32_t i = 0; i < kFrameBindings; ++i) {
        frame_bindings[i] = vk::DescriptorSetLayoutBinding{i, frame_types[i], 1, vk::ShaderStageFlagBits::eCompute};
    }
    layout_info.setBindings(frame_bindings);
    frame_layout_ = vk::raii::DescriptorSetLayout(device.handle(), layout_info);

    const std::array<vk::DescriptorSetLayoutBinding, 7> composite_bindings = {{
        {0, uniform, 1, vk::ShaderStageFlagBits::eFragment},
        {1, sampled, 1, vk::ShaderStageFlagBits::eFragment},
        {2, sampled, 1, vk::ShaderStageFlagBits::eFragment},
        {3, sampled, 1, vk::ShaderStageFlagBits::eFragment},
        {4, sampled, 1, vk::ShaderStageFlagBits::eFragment},
        {5, sampled, 1, vk::ShaderStageFlagBits::eFragment},
        {6, sampled, 1, vk::ShaderStageFlagBits::eFragment},
    }};
    layout_info.setBindings(composite_bindings);
    composite_layout_ = vk::raii::DescriptorSetLayout(device.handle(), layout_info);

    const std::array<vk::DescriptorSetLayout, 2> layouts = {*grid_layout_, *frame_layout_};
    const vk::PushConstantRange push{vk::ShaderStageFlagBits::eCompute, 0, sizeof(Push)};
    vk::PipelineLayoutCreateInfo pipeline_layout{};
    pipeline_layout.setSetLayouts(layouts);
    pipeline_layout.setPushConstantRanges(push);
    pipeline_layout_ = vk::raii::PipelineLayout(device.handle(), pipeline_layout);
    const std::array<vk::DescriptorSetLayout, 2> composite_layouts = {*composite_layout_, *fog_layout};
    vk::PipelineLayoutCreateInfo composite_info{};
    composite_info.setSetLayouts(composite_layouts);
    const vk::PushConstantRange composite_push{vk::ShaderStageFlagBits::eFragment, 0, sizeof(CompositePush)};
    composite_info.setPushConstantRanges(composite_push);
    composite_pipeline_layout_ = vk::raii::PipelineLayout(device.handle(), composite_info);

    const auto compute = [&](vk::raii::Pipeline& pipeline, const char* shader) {
        const vk::raii::ShaderModule module = shaders::loadModule(device, shader);
        vk::ComputePipelineCreateInfo info{};
        info.stage.stage = vk::ShaderStageFlagBits::eCompute;
        info.stage.module = *module;
        info.stage.pName = "main";
        info.layout = *pipeline_layout_;
        pipeline = vk::raii::Pipeline(device.handle(), device.pipelineCache(), info);
        device.setObjectName(*pipeline, shader);
    };
    compute(velocity_, "fire_velocity.comp.spv");
    compute(divergence_, "fire_divergence.comp.spv");
    compute(pressure_, "fire_pressure.comp.spv");
    compute(coarse_, "fire_coarse.comp.spv");
    compute(project_, "fire_project.comp.spv");
    compute(center_, "fire_center.comp.spv");
    compute(scalars_, "fire_scalars.comp.spv");
    compute(glow_, "fire_glow.comp.spv");
    compute(bricks_, "fire_bricks.comp.spv");
    compute(light_, "fire_light.comp.spv");
    compute(emission_, "fire_emission.comp.spv");
    compute(shadow_, "fire_shadow.comp.spv");
    compute(trace_, "fire_trace.comp.spv");
    {
        const std::array<vk::DescriptorSetLayout, 3> with_carpet = {*grid_layout_, *frame_layout_, *grid_layout_};
        vk::PipelineLayoutCreateInfo zone_info{};
        zone_info.setSetLayouts(with_carpet);
        zone_info.setPushConstantRanges(push);
        zone_layout_ = vk::raii::PipelineLayout(device.handle(), zone_info);
        const vk::raii::ShaderModule module = shaders::loadModule(device, "fire_zone_trace.comp.spv");
        vk::ComputePipelineCreateInfo info{};
        info.stage.stage = vk::ShaderStageFlagBits::eCompute;
        info.stage.module = *module;
        info.stage.pName = "main";
        info.layout = *zone_layout_;
        zone_trace_ = vk::raii::Pipeline(device.handle(), device.pipelineCache(), info);
        device.setObjectName(*zone_trace_, "fire_zone_trace.comp.spv");
    }
    compute(resolve_, "fire_resolve.comp.spv");
    compute(soften_, "fire_soften.comp.spv");

    // Sobre la escena: color = luz + escena * lo que deja ver; el alfa, el mayor.
    const auto over_scene = [&](vk::raii::Pipeline& pipeline, const char* fragment) {
        const vk::raii::ShaderModule vertex_module = shaders::loadModule(device, "fire_composite.vert.spv");
        const vk::raii::ShaderModule fragment_module = shaders::loadModule(device, fragment);
        std::array<vk::PipelineShaderStageCreateInfo, 2> stages{};
        stages[0].stage = vk::ShaderStageFlagBits::eVertex;
        stages[0].module = *vertex_module;
        stages[0].pName = "main";
        stages[1].stage = vk::ShaderStageFlagBits::eFragment;
        stages[1].module = *fragment_module;
        stages[1].pName = "main";
        const vk::PipelineVertexInputStateCreateInfo vertex_input{};
        vk::PipelineInputAssemblyStateCreateInfo input_assembly{};
        input_assembly.topology = vk::PrimitiveTopology::eTriangleList;
        vk::PipelineViewportStateCreateInfo viewport{};
        viewport.viewportCount = 1;
        viewport.scissorCount = 1;
        vk::PipelineRasterizationStateCreateInfo raster{};
        raster.polygonMode = vk::PolygonMode::eFill;
        raster.cullMode = vk::CullModeFlagBits::eNone;
        raster.frontFace = vk::FrontFace::eCounterClockwise;
        raster.lineWidth = 1.0f;
        vk::PipelineMultisampleStateCreateInfo multisample{};
        multisample.rasterizationSamples = vk::SampleCountFlagBits::e1;
        const vk::PipelineDepthStencilStateCreateInfo depth_stencil{};
        vk::PipelineColorBlendAttachmentState blend{};
        blend.blendEnable = VK_TRUE;
        blend.srcColorBlendFactor = vk::BlendFactor::eOne;
        blend.dstColorBlendFactor = vk::BlendFactor::eSrc1Color;
        blend.colorBlendOp = vk::BlendOp::eAdd;
        blend.srcAlphaBlendFactor = vk::BlendFactor::eOne;
        blend.dstAlphaBlendFactor = vk::BlendFactor::eOne;
        blend.alphaBlendOp = vk::BlendOp::eMax;
        blend.colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                               vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA;
        vk::PipelineColorBlendStateCreateInfo color_blend{};
        color_blend.setAttachments(blend);
        const std::array<vk::DynamicState, 2> dynamic_states = {vk::DynamicState::eViewport, vk::DynamicState::eScissor};
        vk::PipelineDynamicStateCreateInfo dynamic_state{};
        dynamic_state.setDynamicStates(dynamic_states);
        vk::PipelineRenderingCreateInfo rendering{};
        rendering.setColorAttachmentFormats(color_format);
        vk::GraphicsPipelineCreateInfo info{};
        info.pNext = &rendering;
        info.setStages(stages);
        info.pVertexInputState = &vertex_input;
        info.pInputAssemblyState = &input_assembly;
        info.pViewportState = &viewport;
        info.pRasterizationState = &raster;
        info.pMultisampleState = &multisample;
        info.pDepthStencilState = &depth_stencil;
        info.pColorBlendState = &color_blend;
        info.pDynamicState = &dynamic_state;
        info.layout = *composite_pipeline_layout_;
        pipeline = compat::makeGraphicsPipeline(device, info);
        device.setObjectName(*pipeline, fragment);
    };
    over_scene(composite_, "fire_composite.frag.spv");
    over_scene(reflect_, "fire_reflect.frag.spv");

    const std::array<vk::DescriptorPoolSize, 4> sizes = {{
        {uniform, 4 * frames_},
        {buffer, 4 * frames_},
        {sampled, 15 * frames_},
        {storage, 4 * frames_},
    }};
    vk::DescriptorPoolCreateInfo pool_info{};
    pool_info.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet;
    pool_info.maxSets = 2 * frames_;
    pool_info.setPoolSizes(sizes);
    pool_ = vk::raii::DescriptorPool(device.handle(), pool_info);
    const auto allocate = [&](const vk::raii::DescriptorSetLayout& layout, std::vector<vk::raii::DescriptorSet>& out) {
        const std::vector<vk::DescriptorSetLayout> all(frames_, *layout);
        vk::DescriptorSetAllocateInfo alloc{};
        alloc.descriptorPool = *pool_;
        alloc.setSetLayouts(all);
        vk::raii::DescriptorSets sets(device.handle(), alloc);
        out.clear();
        for (auto& set : sets) out.push_back(std::move(set));
    };
    allocate(frame_layout_, frame_sets_);
    allocate(composite_layout_, composite_sets_);

    const vk::MemoryPropertyFlags host = vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent;
    frame_buffers_.resize(frames_);
    volume_buffers_.resize(frames_);
    shape_buffers_.resize(frames_);
    emission_buffers_.resize(frames_);
    emission_owners_.assign(frames_, {});
    for (std::uint32_t i = 0; i < frames_; ++i) {
        frame_buffers_[i].create(device, sizeof(GpuFireFrame), vk::BufferUsageFlagBits::eUniformBuffer, host, "FireFrame");
        volume_buffers_[i].create(device, sizeof(GpuFireVolume) * kMaxVolumes, vk::BufferUsageFlagBits::eStorageBuffer, host, "FireVolumes");
        shape_buffers_[i].create(device, sizeof(GpuFireShape) * kMaxShapes * kMaxGrids, vk::BufferUsageFlagBits::eStorageBuffer, host, "FireShapes");
        emission_buffers_[i].create(device, 2 * sizeof(Vec4) * kMaxGrids, vk::BufferUsageFlagBits::eStorageBuffer, host, "FireEmission");
    }

    // Lo que leen los demas mientras no hay fuego: nada delante de nada.
    empty_.create(device, vk::Extent2D{1, 1}, kFormat, vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst,
                  vk::ImageAspectFlagBits::eColor, 2, vk::Format::eUndefined, "FireNone");
    const vk::Image image = *empty_.handle();
    device.submitOneTime([&](const vk::raii::CommandBuffer& cmd) {
        vk::ImageMemoryBarrier2 b{};
        b.srcStageMask = Stage::eTopOfPipe;
        b.dstStageMask = Stage::eTransfer;
        b.dstAccessMask = Access::eTransferWrite;
        b.oldLayout = vk::ImageLayout::eUndefined;
        b.newLayout = kLayout;
        b.image = image;
        b.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 2};
        compat::pipelineBarrier(cmd, vk::DependencyInfo{}.setImageMemoryBarriers(b));
        cmd.clearColorImage(image, kLayout, vk::ClearColorValue{0.0f, 0.0f, 0.0f, 1.0f},
                            vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1});
        cmd.clearColorImage(image, kLayout, vk::ClearColorValue{0.0f, 0.0f, 65000.0f, 0.0f},
                            vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 1, 1});
        b.srcStageMask = Stage::eTransfer;
        b.srcAccessMask = Access::eTransferWrite;
        b.dstStageMask = Stage::eAllCommands;
        b.dstAccessMask = Access::eShaderSampledRead;
        b.oldLayout = kLayout;
        compat::pipelineBarrier(cmd, vk::DependencyInfo{}.setImageMemoryBarriers(b));
    });
}

void FireVolumes::destroy() {
    volumes_.clear();
    grids_.clear();
    gpu_.clear();
    gpu_shapes_.clear();
    draws_.clear();
    assigned_.clear();
    for (vk::raii::Pipeline* p : {&velocity_, &divergence_, &pressure_, &coarse_, &project_, &center_, &scalars_, &glow_, &bricks_,
                                  &light_, &emission_, &shadow_, &trace_, &zone_trace_, &resolve_, &soften_, &composite_, &reflect_}) {
        *p = nullptr;
    }
    frame_sets_.clear();
    composite_sets_.clear();
    pool_ = nullptr;
    pipeline_layout_ = nullptr;
    zone_layout_ = nullptr;
    local_.clear();
    zones_ = {};
    composite_pipeline_layout_ = nullptr;
    grid_layout_ = nullptr;
    frame_layout_ = nullptr;
    composite_layout_ = nullptr;
    frame_buffers_.clear();
    volume_buffers_.clear();
    shape_buffers_.clear();
    emission_buffers_.clear();
    emission_owners_.clear();
    empty_.destroy();
    traced_.destroy();
    result_.destroy();
    history_.destroy();
    soft_.destroy();
    linear_sampler_ = nullptr;
    repeat_sampler_ = nullptr;
    point_sampler_ = nullptr;
    extent_ = vk::Extent2D{};
    dirty_ = vk::Rect2D{};
    visible_ = false;
    history_valid_ = false;
    images_fresh_ = false;
    stats_ = Stats{};
    device_ = nullptr;
}

vk::ImageView FireVolumes::result() const { return result_.isValid() ? *result_.view() : *empty_.view(); }

FireVolumes::Texture3D FireVolumes::makeTexture(vk::Extent3D extent, vk::Format format, std::uint32_t mips) const {
    Texture3D t;
    t.extent = extent;
    vk::ImageCreateInfo info{};
    info.imageType = vk::ImageType::e3D;
    info.format = format;
    info.extent = extent;
    info.mipLevels = mips;
    info.arrayLayers = 1;
    info.samples = vk::SampleCountFlagBits::e1;
    info.tiling = vk::ImageTiling::eOptimal;
    info.usage = vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst |
                 vk::ImageUsageFlagBits::eTransferSrc;
    info.initialLayout = vk::ImageLayout::eUndefined;
    t.image = vk::raii::Image(device_->handle(), info);
    return t;
}

std::shared_ptr<FireVolumes::Grid> FireVolumes::makeGrid(const std::array<std::int32_t, 3>& cells) {
    auto grid = std::make_shared<Grid>();
    grid->cells = cells;
    const auto u = [](std::int32_t v) { return static_cast<std::uint32_t>(v); };
    const vk::Extent3D coarse{u(cells[0]), u(cells[1]), u(cells[2])};
    const vk::Extent3D fine{coarse.width * 2, coarse.height * 2, coarse.depth * 2};
    const vk::Extent3D bricks{(coarse.width + 3) / 4, (coarse.height + 3) / 4, (coarse.depth + 3) / 4};
    for (Texture3D& t : grid->velocity) t = makeTexture(coarse, kFormat, 1);
    for (Texture3D& t : grid->scalars) t = makeTexture(fine, kFormat, 1);
    grid->center = makeTexture(coarse, kFormat, 1);
    grid->curl = makeTexture(coarse, kFormat, 1);
    grid->glow = makeTexture(coarse, kFormat, 4);
    grid->bricks = makeTexture(bricks, vk::Format::eR8G8B8A8Unorm, 1);
    grid->light = makeTexture(coarse, kFormat, 1);

    // Una sola reserva para todas.
    const std::array<Texture3D*, 9> all = {&grid->velocity[0], &grid->velocity[1], &grid->scalars[0], &grid->scalars[1], &grid->center,
                                           &grid->curl,        &grid->glow,        &grid->bricks,     &grid->light};
    vk::DeviceSize total = 0;
    std::uint32_t types = ~0u;
    for (Texture3D* t : all) {
        const vk::MemoryRequirements need = t->image.getMemoryRequirements();
        total = (total + need.alignment - 1) / need.alignment * need.alignment;
        t->offset = total;
        total += need.size;
        types &= need.memoryTypeBits;
    }
    vk::MemoryAllocateInfo allocate{};
    allocate.allocationSize = total;
    allocate.memoryTypeIndex = device_->findMemoryType(types, vk::MemoryPropertyFlagBits::eDeviceLocal);
    grid->memory = vk::raii::DeviceMemory(device_->handle(), allocate);
    grid->ticket = GpuMemoryTicket(GpuMemoryKind::Image, total);
    for (Texture3D* t : all) {
        t->image.bindMemory(*grid->memory, t->offset);
        const vk::Format format = t == &grid->bricks ? vk::Format::eR8G8B8A8Unorm : kFormat;
        const std::uint32_t mips = t == &grid->glow ? 4u : 1u;
        vk::ImageViewCreateInfo view{};
        view.image = *t->image;
        view.viewType = vk::ImageViewType::e3D;
        view.format = format;
        view.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, mips, 0, 1};
        t->view = vk::raii::ImageView(device_->handle(), view);
        for (std::uint32_t m = 0; m < mips; ++m) {
            view.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, m, 1, 0, 1};
            t->mips.push_back(vk::raii::ImageView(device_->handle(), view));
        }
        device_->setObjectName(*t->image, "FireGrid");
    }

    // La presion: tres numeros por celda en cada nivel.
    std::uint64_t numbers = 0;
    for (std::uint32_t level = 0; level < kLevels; ++level) {
        numbers += 3ull * (coarse.width >> level) * (coarse.height >> level) * (coarse.depth >> level);
    }
    grid->solver.create(*device_, numbers * sizeof(float), vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eTransferDst,
                        vk::MemoryPropertyFlagBits::eDeviceLocal, "FireSolver");

    const std::array<vk::DescriptorPoolSize, 3> sizes = {{
        {vk::DescriptorType::eCombinedImageSampler, 2 * 7},
        {vk::DescriptorType::eStorageImage, 2 * 10},
        {vk::DescriptorType::eStorageBuffer, 2},
    }};
    vk::DescriptorPoolCreateInfo pool_info{};
    pool_info.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet;
    pool_info.maxSets = 2;
    pool_info.setPoolSizes(sizes);
    grid->pool = vk::raii::DescriptorPool(device_->handle(), pool_info);
    const std::array<vk::DescriptorSetLayout, 2> layouts = {*grid_layout_, *grid_layout_};
    vk::DescriptorSetAllocateInfo alloc{};
    alloc.descriptorPool = *grid->pool;
    alloc.setSetLayouts(layouts);
    vk::raii::DescriptorSets sets(device_->handle(), alloc);
    for (auto& set : sets) grid->sets.push_back(std::move(set));

    for (std::uint32_t p = 0; p < 2; ++p) {
        const vk::Sampler s = *repeat_sampler_;
        std::array<vk::DescriptorImageInfo, kGridBindings> images{};
        images[0] = {s, *grid->velocity[p].view, kLayout};
        images[1] = {{}, *grid->velocity[1 - p].view, kLayout};
        images[2] = {s, *grid->center.view, kLayout};
        images[3] = {{}, *grid->center.view, kLayout};
        images[4] = {s, *grid->curl.view, kLayout};
        images[5] = {{}, *grid->curl.view, kLayout};
        images[6] = {s, *grid->scalars[p].view, kLayout};
        images[7] = {{}, *grid->scalars[1 - p].view, kLayout};
        images[9] = {s, *grid->glow.view, kLayout};
        images[11] = {s, *grid->bricks.view, kLayout};
        images[12] = {{}, *grid->bricks.view, kLayout};
        images[13] = {s, *grid->light.view, kLayout};
        images[14] = {{}, *grid->light.view, kLayout};
        std::array<vk::DescriptorImageInfo, 4> glow{};
        for (std::uint32_t m = 0; m < 4; ++m) glow[m] = {{}, *grid->glow.mips[m], kLayout};
        const vk::DescriptorBufferInfo solver{*grid->solver.handle(), 0, VK_WHOLE_SIZE};
        std::array<vk::WriteDescriptorSet, kGridBindings> writes{};
        for (std::uint32_t i = 0; i < kGridBindings; ++i) {
            writes[i].dstSet = *grid->sets[p];
            writes[i].dstBinding = i;
            if (i == 8) {
                writes[i].descriptorType = vk::DescriptorType::eStorageBuffer;
                writes[i].setBufferInfo(solver);
            } else if (i == 10) {
                writes[i].descriptorType = vk::DescriptorType::eStorageImage;
                writes[i].setImageInfo(glow);
            } else {
                const bool reads = i == 0 || i == 2 || i == 4 || i == 6 || i == 9 || i == 11 || i == 13;
                writes[i].descriptorType = reads ? vk::DescriptorType::eCombinedImageSampler : vk::DescriptorType::eStorageImage;
                writes[i].setImageInfo(images[i]);
            }
        }
        device_->handle().updateDescriptorSets(writes, nullptr);
    }
    return grid;
}

void FireVolumes::resize(vk::Extent2D extent) {
    if (extent == extent_ && result_.isValid()) return;
    // Las de antes pueden estar en uso en un cuadro que aun no ha acabado.
    if (result_.isValid()) {
        device_->retireAfterGpu({VulkanDevice::keepAlive(std::move(traced_)), VulkanDevice::keepAlive(std::move(result_)),
                                 VulkanDevice::keepAlive(std::move(history_)), VulkanDevice::keepAlive(std::move(soft_))});
    }
    const vk::ImageUsageFlags usage = vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled |
                                      vk::ImageUsageFlagBits::eTransferSrc | vk::ImageUsageFlagBits::eTransferDst;
    traced_ = VulkanImage{};
    result_ = VulkanImage{};
    history_ = VulkanImage{};
    soft_ = VulkanImage{};
    traced_.create(*device_, extent, kFormat, usage, vk::ImageAspectFlagBits::eColor, 3, vk::Format::eUndefined, "FireTraced");
    result_.create(*device_, extent, kFormat, usage, vk::ImageAspectFlagBits::eColor, 2, vk::Format::eUndefined, "Fire");
    history_.create(*device_, extent, kFormat, usage, vk::ImageAspectFlagBits::eColor, 2, vk::Format::eUndefined, "FireHistory");
    soft_.create(*device_, vk::Extent2D{std::max((extent.width + 3) / 4, 1u), std::max((extent.height + 3) / 4, 1u)}, kFormat, usage,
                 vk::ImageAspectFlagBits::eColor, 2, vk::Format::eUndefined, "FireSoft");
    extent_ = extent;
    dirty_ = vk::Rect2D{};
    images_fresh_ = true;
    history_valid_ = false;
}

// --- Cada cuadro -----------------------------------------------------------

void FireVolumes::setVolumes(std::vector<FireVolumeDesc> volumes) {
    if (device_ == nullptr) return;
    std::erase_if(volumes, [](const FireVolumeDesc& d) {
        return d.id == 0 || d.presence <= 0.0f || !std::isfinite(d.position.x + d.position.y + d.position.z) || !(d.size.x > 0.0f) ||
               !(d.size.y > 0.0f) || !(d.size.z > 0.0f);
    });
    local_ = std::move(volumes);
}

void FireVolumes::setZones(const std::vector<FireZone>& zones) {
    if (device_ == nullptr) return;
    for (std::size_t slot = 0; slot < zones_.size(); ++slot) {
        Zone& s = zones_[slot];
        const FireZone* z = slot < zones.size() ? &zones[slot] : nullptr;
        if (z == nullptr || !z->cells || z->resolution == 0 || z->resolution > kFireMapSize || !(z->size > 0.0f) ||
            z->cells->size() < static_cast<std::size_t>(z->resolution) * z->resolution * 4) {
            s = Zone{};
            continue;
        }
        // Otro incendio en el mismo hueco: aire limpio.
        const Vec3 moved = z->origin - s.origin;
        if (s.id == 0 || std::abs(moved.x) + std::abs(moved.z) > std::max(s.size, z->size)) {
            s = Zone{};
            s.id = kZoneIds + ++zone_ids_;
        }
        if (s.cells != z->cells.get() || s.size != z->size || s.origin.x != z->origin.x || s.origin.z != z->origin.z) {
            s.cells = z->cells.get();
            s.size = z->size;
            s.origin = z->origin;
            // Que trozo arde (o humea): la simulacion va solo ahi.
            const std::uint32_t n = z->resolution;
            std::uint32_t x0 = n, x1 = 0, y0 = n, y1 = 0;
            s.flames = false;
            const std::uint8_t* cell = z->cells->data();
            for (std::uint32_t y = 0; y < n; ++y) {
                for (std::uint32_t x = 0; x < n; ++x, cell += 4) {
                    if (cell[1] < 6 && cell[2] < 10) continue;
                    s.flames = s.flames || cell[1] >= 6;
                    x0 = std::min(x0, x);
                    x1 = std::max(x1, x + 1);
                    y0 = std::min(y0, y);
                    y1 = std::max(y1, y + 1);
                }
            }
            s.active = x1 > x0;
            const float step = z->size / static_cast<float>(n);
            s.found_low = core::Vec2{z->origin.x + step * static_cast<float>(x0), z->origin.z + step * static_cast<float>(y0)};
            s.found_high = core::Vec2{z->origin.x + step * static_cast<float>(x1), z->origin.z + step * static_cast<float>(y1)};
        }
        if (!s.active) continue;
        // La caja crece a saltos: cada cambio es otra rejilla.
        const float across = std::max({s.found_high.x - s.found_low.x, s.found_high.y - s.found_low.y, 2.0f});
        const auto inside = [&] {
            return s.low.x <= s.found_low.x && s.low.y <= s.found_low.y && s.high.x >= s.found_high.x && s.high.y >= s.found_high.y;
        };
        const float spare = std::max(s.high.x - s.low.x, s.high.y - s.low.y);
        if (!inside() || spare > 1.6f * across + 4.0f) {
            const float margin = 0.12f * across + 0.5f;
            s.low = core::Vec2{s.found_low.x - margin, s.found_low.y - margin};
            s.high = core::Vec2{s.found_high.x + margin, s.found_high.y + margin};
        }

        FireVolumeDesc d;
        d.id = s.id;
        d.zone = static_cast<int>(slot);
        d.zone_rect = Vec4{z->origin.x, z->origin.z, z->size, static_cast<float>(z->resolution) / static_cast<float>(kFireMapSize)};
        d.zone_base = z->origin.y;
        const float height = std::max(z->flame_height, 0.3f);
        const float tall = std::max(z->smoke_height, 3.0f * height);
        const float relief = std::max(z->ground_max - z->ground_min, 0.0f);
        const float pad = height + 0.12f * tall;  // la columna se ensancha
        d.position = Vec3{0.5f * (s.low.x + s.high.x), z->ground_min, 0.5f * (s.low.y + s.high.y)};
        d.size = Vec3{s.high.x - s.low.x + 2.0f * pad, relief + tall + height, s.high.y - s.low.y + 2.0f * pad};
        d.floor = true;
        d.floor_height = z->ground_min;
        d.source = FireVolumeDesc::Source::Box;
        d.source_size = Vec3{0.5f * (s.high.x - s.low.x), height, 0.5f * (s.high.y - s.low.y)};
        d.flame = 1.0f;
        d.flame_height = height;
        d.flame_intensity = z->flame_intensity;
        // (Al mezclarse con el aire pierde empuje: abajo va mas deprisa que arriba.)
        const float rise = 1.5f * std::max(z->smoke_rise, 0.3f);
        d.buoyancy = std::clamp(rise * rise / (12.7f * height), 0.05f, 3.0f);
        d.exit_speed = 0.0f;
        d.smoke_source = 9.0f;
        d.smoke_density = std::max(z->smoke_density, 0.0f);
        d.smoke_color = z->smoke_color;
        d.smoke_life = std::clamp(2.5f * tall / std::max(z->smoke_rise, 0.3f), 4.0f, 90.0f);
        d.cooling = 0.12f;
        d.turbulence = 1.3f;
        d.swirl = 1.3f;
        d.detail = 0.85f;
        d.ember = 0.12f;
        d.wind = Vec3{z->wind.x, 0.0f, z->wind.y};
        d.delta = z->delta;
        d.quality = 1.25f;
        d.seed = 0.137f * static_cast<float>(slot);
        fitWind(d);
        s.desc = std::move(d);
    }
}

void FireVolumes::gather(float delta) {
    volumes_ = local_;
    float tallest = 0.0f;
    float intensity = 1.0f;
    float passed = delta;
    for (const Zone& z : zones_) {
        if (!z.active) continue;
        volumes_.push_back(z.desc);
        FireVolumeDesc& d = volumes_.back();
        if (d.delta < 0.0f) d.delta = delta;
        if (z.flames && tallest <= 0.0f) {
            tallest = d.flame_height;
            intensity = d.flame_intensity;
            passed = d.delta;
        }
    }
    if (tallest <= 0.0f || intensity <= 0.0f) return;
    // Un trozo de suelo ardiendo, que se repite: de ahi salen las llamas de todos.
    FireVolumeDesc d;
    d.id = kCarpetId;
    d.tiled = true;
    d.size = Vec3{4.6f * tallest, 2.3f * tallest, 4.6f * tallest};
    d.floor = true;
    d.floor_height = 0.0f;
    d.source = FireVolumeDesc::Source::Box;
    d.source_size = Vec3{5.0f * tallest, 0.05f * tallest, 5.0f * tallest};
    d.position = Vec3{0.0f, 0.05f * tallest, 0.0f};
    d.flame = 1.0f;
    d.flame_height = tallest;
    d.soot = 0.0f;
    d.smoke_density = 0.0f;
    d.casts_shadow = false;
    d.turbulence = 1.0f;
    d.wind = Vec3{};
    d.delta = passed;
    d.seed = 0.41f;
    volumes_.push_back(std::move(d));
}

void FireVolumes::shiftOrigin(const Vec3& offset) {
    for (const std::shared_ptr<Grid>& g : grids_) {
        if (!g->tiled) g->box_min = g->box_min + offset;
    }
    for (Zone& z : zones_) {
        const core::Vec2 flat{offset.x, offset.z};
        z.origin = z.origin + offset;
        for (core::Vec2* corner : {&z.found_low, &z.found_high, &z.low, &z.high}) *corner = core::Vec2{corner->x + flat.x, corner->y + flat.y};
        z.desc.position = z.desc.position + offset;
    }
}

void FireVolumes::resetSimulation() {
    for (const std::shared_ptr<Grid>& g : grids_) g->filled = false;
    history_valid_ = false;
}

vk::Rect2D FireVolumes::screenRect(const Vec3& low, const Vec3& high, const View& view) const {
    const vk::Rect2D all{vk::Offset2D{0, 0}, extent_};
    float x0 = 1.0e9f, y0 = 1.0e9f, x1 = -1.0e9f, y1 = -1.0e9f;
    int behind = 0;
    for (int i = 0; i < 8; ++i) {
        const Vec4 p{(i & 1) != 0 ? high.x : low.x, (i & 2) != 0 ? high.y : low.y, (i & 4) != 0 ? high.z : low.z, 1.0f};
        const Vec4 clip = view.view_projection * p;
        if (clip.w <= 0.05f) {
            ++behind;
            continue;
        }
        x0 = std::min(x0, clip.x / clip.w);
        x1 = std::max(x1, clip.x / clip.w);
        y0 = std::min(y0, clip.y / clip.w);
        y1 = std::max(y1, clip.y / clip.w);
    }
    if (behind == 8) return vk::Rect2D{};
    if (behind > 0) return all;  // la camara esta dentro o al lado
    const auto width = static_cast<float>(extent_.width);
    const auto height = static_cast<float>(extent_.height);
    const auto left = static_cast<std::int32_t>(std::floor(std::clamp(x0 * 0.5f + 0.5f, 0.0f, 1.0f) * width)) - 1;
    const auto top = static_cast<std::int32_t>(std::floor(std::clamp(y0 * 0.5f + 0.5f, 0.0f, 1.0f) * height)) - 1;
    const auto right = static_cast<std::int32_t>(std::ceil(std::clamp(x1 * 0.5f + 0.5f, 0.0f, 1.0f) * width)) + 1;
    const auto bottom = static_cast<std::int32_t>(std::ceil(std::clamp(y1 * 0.5f + 0.5f, 0.0f, 1.0f) * height)) + 1;
    if (x1 < -1.0f || x0 > 1.0f || y1 < -1.0f || y0 > 1.0f) return vk::Rect2D{};
    const std::int32_t l = std::max(left, 0);
    const std::int32_t t = std::max(top, 0);
    const std::int32_t r = std::min(right, static_cast<std::int32_t>(extent_.width));
    const std::int32_t b = std::min(bottom, static_cast<std::int32_t>(extent_.height));
    if (r <= l || b <= t) return vk::Rect2D{};
    return vk::Rect2D{vk::Offset2D{l, t}, vk::Extent2D{static_cast<std::uint32_t>(r - l), static_cast<std::uint32_t>(b - t)}};
}

// Cada fuego con su rejilla mientras haya sitio; los que no caben (veinte antorchas
// iguales) se ven con la de otro igual.
void FireVolumes::assignGrids(const View& view) {
    const auto quality = static_cast<std::size_t>(std::clamp(view.quality, 0, 3));
    assigned_.assign(volumes_.size(), kNone);
    for (const std::shared_ptr<Grid>& g : grids_) {
        g->steps = 0;
        g->lit = false;
    }

    // Los que mas se ven, primero.
    std::vector<std::size_t> order(volumes_.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::vector<float> pixels(volumes_.size());
    std::vector<bool> seen(volumes_.size());
    for (std::size_t i = 0; i < volumes_.size(); ++i) {
        const FireVolumeDesc& d = volumes_[i];
        const Vec3 middle = d.position + d.offset + Vec3{0.0f, 0.5f * d.size.y, 0.0f};
        const float away = std::max(core::length(middle - view.camera) - 0.5f * std::max(d.size.x, d.size.z), 0.5f);
        pixels[i] = std::max(d.size.x, d.size.z) * view.projection_y * static_cast<float>(view.extent.height) / away;
        const Vec3 half{0.5f * d.size.x, 0.0f, 0.5f * d.size.z};
        const Vec3 low = d.position + d.offset - half;
        seen[i] = !isEmpty(screenRect(low, low + d.size, view));
    }
    for (std::size_t i = 0; i < volumes_.size(); ++i) {
        if (!volumes_[i].tiled) continue;
        // La alfombra va con el incendio que mas se nota.
        pixels[i] = 0.0f;
        seen[i] = false;
        for (std::size_t k = 0; k < volumes_.size(); ++k) {
            if (volumes_[k].zone < 0) continue;
            pixels[i] = std::max(pixels[i], pixels[k] + 1.0f);
            seen[i] = seen[i] || seen[k];
        }
    }
    std::ranges::sort(order, [&](std::size_t a, std::size_t b) {
        // (Los incendios, y su alfombra, delante de lo pequeno.)
        const auto weight = [&](std::size_t i) {
            const bool large = volumes_[i].zone >= 0 || volumes_[i].tiled;
            return pixels[i] * (seen[i] ? 1.0f : 0.35f) * (volumes_[i].blast > 0.0f || large ? 2.0f : 1.0f);
        };
        const float pa = weight(a);
        const float pb = weight(b);
        return pa != pb ? pa > pb : volumes_[a].id < volumes_[b].id;
    });
    order_ = order;

    const auto count = [](const std::array<std::int32_t, 3>& n) { return static_cast<std::int64_t>(n[0]) * n[1] * n[2]; };
    const std::size_t simulated = std::min<std::size_t>(order.size(), kGridCount[quality]);
    std::vector<GridWish> wishes(simulated);
    for (std::size_t k = 0; k < simulated; ++k) {
        const FireVolumeDesc& d = volumes_[order[k]];
        // Una celda fina no mas pequena que tres pixeles. A lo que no se ve le basta con menos.
        const float across = std::clamp(pixels[order[k]] / 6.0f, 16.0f, kAcross[quality]) * std::clamp(d.quality, 0.25f, 2.0f);
        wishes[k] = GridWish{d.size, seen[order[k]] ? across : 0.6f * across};
    }
    const std::vector<std::array<std::int32_t, 3>> shares = shareGrids(wishes, kGridCells[quality], kTotalCells[quality]);
    // Lo que ocuparian sin cambiar ninguna de las que ya hay.
    std::int64_t held = 0;
    for (std::size_t k = 0; k < simulated; ++k) {
        const auto g = std::ranges::find_if(grids_, [&](const std::shared_ptr<Grid>& p) { return p->owner == volumes_[order[k]].id; });
        held += g != grids_.end() ? count((*g)->cells) : count(shares[k]);
    }
    const bool tight = held > kTotalCells[quality] * 6 / 5;
    std::vector<bool> taken(grids_.size(), false);
    for (std::size_t k = 0; k < simulated; ++k) {
        const std::size_t i = order[k];
        const FireVolumeDesc& d = volumes_[i];
        const std::array<std::int32_t, 3>& wanted = shares[k];
        const std::int64_t cost = count(wanted);
        std::size_t mine = kNone;
        for (std::size_t g = 0; g < grids_.size(); ++g) {
            if (grids_[g]->owner == d.id && !taken[g]) mine = g;
        }
        if (mine != kNone) {
            // Otra resolucion solo si cambia de verdad (sin bailar entre dos).
            const std::int64_t have = count(grids_[mine]->cells);
            const Vec3 grown = d.size - grids_[mine]->size;
            const bool reshaped = std::max({std::abs(grown.x), std::abs(grown.y), std::abs(grown.z)}) > 0.08f * std::max(d.size.x, d.size.z);
            const bool too_big = tight && cost * 6 / 5 < have;
            const bool resize_it = cost > have * 9 / 5 || cost * 9 / 5 < have || reshaped || too_big;
            if (resize_it && grids_[mine]->filled && (seen[i] || reshaped || too_big)) {
                std::shared_ptr<Grid> fresh;
                for (std::size_t g = 0; g < grids_.size() && !fresh; ++g) {
                    if (grids_[g]->owner == 0 && !taken[g] && grids_[g]->cells == wanted && grids_[g] != grids_[mine]) {
                        fresh = grids_[g];
                        grids_.erase(grids_.begin() + static_cast<std::ptrdiff_t>(g));
                        taken.erase(taken.begin() + static_cast<std::ptrdiff_t>(g));
                        if (g < mine) --mine;
                        for (std::size_t& a : assigned_) {
                            if (a != kNone && a > g) --a;
                        }
                    }
                }
                if (!fresh) fresh = makeGrid(wanted);
                fresh->owner = d.id;
                fresh->clock = grids_[mine]->clock;
                fresh->pending = grids_[mine]->pending;
                fresh->filled = false;
                fresh->light_now = grids_[mine]->light_now;
                fresh->light_known = grids_[mine]->light_known;
                fresh->size = d.size;
                fresh->from = grids_[mine];
                fresh->lights = 0;
                fresh->idle = 0.0f;
                // El viejo se queda libre (vivo hasta que la GPU lo haya copiado).
                fresh->from->owner = 0;
                grids_.push_back(fresh);
                taken.push_back(true);
                mine = grids_.size() - 1;
            }
        } else {
            for (std::size_t g = 0; g < grids_.size(); ++g) {
                if (grids_[g]->owner == 0 && !taken[g] && grids_[g]->cells == wanted) {
                    mine = g;
                    break;
                }
            }
            if (mine == kNone) {
                grids_.push_back(makeGrid(wanted));
                taken.push_back(false);
                mine = grids_.size() - 1;
            }
            Grid& g = *grids_[mine];
            g.owner = d.id;
            g.size = d.size;
            g.light_known = false;
            g.filled = false;
            g.lights = 0;
            g.pending = 0.0f;
            g.clock = 7.0 * static_cast<double>(d.seed);
            g.from.reset();
        }
        taken[mine] = true;
        assigned_[i] = mine;
    }
    // Los demas, con la de uno igual (o el que mas se le parezca).
    for (const std::size_t i : order) {
        if (assigned_[i] != kNone) continue;
        const std::uint64_t kind = likeness(volumes_[i]);
        for (const std::size_t k : order) {
            if (assigned_[k] != kNone && taken[assigned_[k]] && grids_[assigned_[k]]->owner == volumes_[k].id && likeness(volumes_[k]) == kind) {
                assigned_[i] = assigned_[k];
                break;
            }
        }
    }

    // Los pasos de cada una.
    for (std::size_t i = 0; i < volumes_.size(); ++i) {
        if (assigned_[i] == kNone || grids_[assigned_[i]]->owner != volumes_[i].id) continue;
        const FireVolumeDesc& d = volumes_[i];
        Grid& g = *grids_[assigned_[i]];
        g.idle = 0.0f;
        // (La celda se queda como se hizo: si cambia la caja, se hace otra rejilla.)
        const float width = std::max(g.size.x, g.size.z);
        const float cell = width / static_cast<float>(std::max(g.cells[0], g.cells[2]));
        // La caja va pegada a su rejilla: al moverse, salta celdas enteras.
        const Vec3 corner = d.position + d.offset - Vec3{0.5f * static_cast<float>(g.cells[0]) * cell, 0.0f, 0.5f * static_cast<float>(g.cells[2]) * cell};
        const auto snap = [&](float v) { return std::floor(v / cell + 0.5f) * cell; };
        const float bottom = d.floor ? std::floor(d.floor_height / cell) * cell
                                     : snap(d.position.y - 0.14f * d.size.y);
        const Vec3 box{snap(corner.x), bottom, snap(corner.z)};
        g.shift = g.filled ? box - g.box_min : Vec3{};
        // Un salto grande (un teletransporte): se empieza de nuevo.
        if (core::length(g.shift) > 0.75f * width) g.filled = false;
        if (g.from && core::length(box - g.from->box_min) > 1.5f * width) g.from.reset();
        g.box_min = box;
        g.cell = cell;
        g.pending = std::min(g.pending + std::clamp(d.delta, 0.0f, 0.1f), 0.12f);
        const float lift = 21.0f * std::clamp(d.buoyancy, 0.05f, 4.0f);
        const float fast = std::max(0.6f * std::sqrt(2.0f * lift * std::max(d.flame_height, 0.1f)), 0.5f) + core::length(d.wind);
        const float longest = std::clamp(3.0f * cell / fast, 1.0f / 90.0f, 1.0f / 24.0f);
        // Lo que no se ve va a saltos; a mas de cien cuadros por segundo, uno de cada dos.
        const float least = seen[i] ? 1.0f / 110.0f : 1.0f / 22.0f;
        const float far_away = core::length(d.position - view.camera);
        const bool sleeping = !seen[i] && far_away > 40.0f + 6.0f * width && g.filled;
        if (g.pending >= least && !sleeping) {
            const std::uint32_t most = quality >= 2 ? 3u : 2u;
            g.steps = std::clamp(static_cast<std::uint32_t>(std::ceil(g.pending / longest - 0.05f)), 1u, most);
            g.step_seconds = std::min(g.pending / static_cast<float>(g.steps), 1.6f * longest);
            g.pending = 0.0f;
        } else if (!g.filled && d.delta >= 0.0f) {
            g.steps = 1;  // recien puesto, aunque este en pausa
            g.step_seconds = 1.0f / 60.0f;
        }
        if (sleeping) g.pending = 0.0f;
        g.seen = seen[i];
        g.tiled = d.tiled;
        g.zone = d.zone >= 0;
        g.lit = g.steps > 0 || (frame_index_ & 3u) == 0u;
    }
}

float FireVolumes::update(std::uint32_t frame, const View& view, const Inputs& inputs) {
    visible_ = false;
    simulate_ = false;
    draws_.clear();
    if (device_ == nullptr || frame >= frame_sets_.size()) return -1.0f;
    const bool main_view = !view.isolated && !view.second_eye;
    frame_ = frame;
    isolated_ = view.isolated;
    if (main_view) {
        ++frame_index_;
        clock_ += view.delta;
        for (const std::shared_ptr<Grid>& g : grids_) g->idle += view.delta;
        if (volumes_.empty()) {
            // Sin fuegos: a los pocos segundos se suelta la memoria.
            shadow_count_ = 0;
            shadow_tiles_.clear();
            quiet_ += view.delta;
            stats_ = Stats{};
            history_valid_ = false;
            if (quiet_ > 6.0f && !grids_.empty()) {
                std::vector<std::shared_ptr<const void>> old(grids_.begin(), grids_.end());
                device_->retireAfterGpu(std::move(old));
                grids_.clear();
            }
            return -1.0f;
        }
        quiet_ = 0.0f;
    }
    if (volumes_.empty() || !view.active || view.extent.width == 0 || view.extent.height == 0) return -1.0f;
    if (main_view) resize(view.extent);
    if (!result_.isValid()) return -1.0f;
    if (main_view) {
        // La luz de las llamas del ultimo cuadro que uso estos buffers (ya acabado).
        if (const auto* seen = static_cast<const Vec4*>(emission_buffers_[frame].mapped())) {
            const std::vector<std::pair<std::uint64_t, Vec3>>& owners = emission_owners_[frame];
            for (std::size_t i = 0; i < owners.size(); ++i) {
                const auto g = std::ranges::find_if(grids_, [&](const std::shared_ptr<Grid>& p) { return p->owner == owners[i].first; });
                const Vec4 light = seen[2 * i];
                const Vec4 place = seen[2 * i + 1];
                if (g == grids_.end() || light.w != 1.0f || !std::isfinite(light.x + light.y + light.z + place.x + place.y + place.z + place.w)) continue;
                (*g)->light_now.color = Vec3{light.x, light.y, light.z} * (1.0f / core::kPi);
                (*g)->light_now.position = owners[i].second + Vec3{place.x, place.y, place.z};
                (*g)->light_now.radius = place.w;
                (*g)->light_known = true;
            }
        }
        emission_owners_[frame].clear();
        assignGrids(view);
        // Las que llevan un rato sin dueno, fuera.
        for (std::size_t g = grids_.size(); g-- > 0;) {
            const bool owned = std::ranges::any_of(volumes_, [&](const FireVolumeDesc& d) { return d.id == grids_[g]->owner; });
            if (owned) continue;
            grids_[g]->owner = 0;
            if (grids_[g]->idle > 8.0f) {
                device_->retireAfterGpu({grids_[g]});
                grids_.erase(grids_.begin() + static_cast<std::ptrdiff_t>(g));
                for (std::size_t& a : assigned_) {
                    if (a != kNone && a > g) --a;
                }
            }
        }
        simulate_ = true;
    }
    if (assigned_.size() != volumes_.size()) return -1.0f;

    // --- Los datos de cada uno ---
    std::vector<std::uint32_t> slots(volumes_.size(), kMaxVolumes);
    gpu_.clear();
    gpu_shapes_.clear();
    float nearest = 1.0e9f;
    reach_ = 0.0f;
    std::uint32_t simulated = 0;
    std::uint64_t cells = 0;
    std::uint64_t memory = 0;
    for (const std::shared_ptr<Grid>& g : grids_) {
        memory += g->ticket.bytes() + g->solver.size();
        if (g->owner == 0) continue;
        ++simulated;
        cells += 8ull * static_cast<std::uint64_t>(g->cells[0]) * static_cast<std::uint64_t>(g->cells[1]) * static_cast<std::uint64_t>(g->cells[2]);
    }
    for (std::size_t i = 0; i < volumes_.size() && gpu_.size() < kMaxVolumes; ++i) {
        if (assigned_[i] == kNone) continue;
        const FireVolumeDesc& d = volumes_[i];
        Grid& g = *grids_[assigned_[i]];
        const bool own = g.owner == d.id;
        // El que va con la rejilla de otro pone la caja donde le toca.
        Vec3 box = g.box_min;
        if (!own) {
            const auto owner = std::ranges::find_if(volumes_, [&](const FireVolumeDesc& o) { return o.id == g.owner; });
            if (owner == volumes_.end()) continue;
            box = g.box_min + (d.position - owner->position);
        }
        GpuFireVolume gpu = tune(d, g.cells, g.cell, box);
        gpu.extra[0] = static_cast<std::int32_t>(gpu_shapes_.size());
        if (own) {
            g.slot = static_cast<std::uint32_t>(gpu_.size());
            for (const FireShape& s : d.shapes) {
                if (gpu.extra[1] >= static_cast<std::int32_t>(kMaxShapes) || gpu_shapes_.size() >= kMaxShapes * kMaxGrids) break;
                GpuFireShape& out = gpu_shapes_.emplace_back();
                out.a = toVec4(s.a, static_cast<float>(s.type));
                out.b = toVec4(s.b, s.radius);
                out.rotation = Vec4{s.rotation.x, s.rotation.y, s.rotation.z, s.rotation.w};
                out.velocity = toVec4(s.velocity, 0.0f);
                ++gpu.extra[1];
            }
        }
        slots[i] = static_cast<std::uint32_t>(gpu_.size());
        const Vec3 low = box;
        const Vec3 high = box + Vec3{gpu.box_size.x, gpu.box_size.y, gpu.box_size.z};
        const vk::Rect2D rect = screenRect(low, high, view);
        if (!isEmpty(rect) && (g.filled || g.steps > 0) && !d.tiled) {
            const Vec3 closest{std::clamp(view.camera.x, low.x, high.x), std::clamp(view.camera.y, low.y, high.y),
                               std::clamp(view.camera.z, low.z, high.z)};
            Draw draw;
            draw.slot = static_cast<std::uint32_t>(gpu_.size());
            draw.grid = assigned_[i];
            draw.distance = core::length(0.5f * (low + high) - view.camera);
            draw.rect = rect;
            draws_.push_back(draw);
            nearest = std::min(nearest, core::length(closest - view.camera));
            const Vec3 farthest{std::max(std::abs(low.x - view.camera.x), std::abs(high.x - view.camera.x)),
                                std::max(std::abs(low.y - view.camera.y), std::abs(high.y - view.camera.y)),
                                std::max(std::abs(low.z - view.camera.z), std::abs(high.z - view.camera.z))};
            reach_ = std::max(reach_, 0.001f * core::length(farthest));
        }
        gpu_.push_back(gpu);
    }
    // Que alfombra tienen los incendios.
    carpet_ = kNone;
    for (std::size_t i = 0; i < volumes_.size(); ++i) {
        if (volumes_[i].tiled && slots[i] < kMaxVolumes && (grids_[assigned_[i]]->filled || grids_[assigned_[i]]->steps > 0)) carpet_ = i;
    }
    const std::int32_t carpet_slot = carpet_ != kNone ? static_cast<std::int32_t>(slots[carpet_]) : -1;
    if (carpet_ != kNone) carpet_ = assigned_[carpet_];
    for (GpuFireVolume& g : gpu_) {
        if ((g.grid[3] & kFlagZone) != 0) g.extra[3] = carpet_slot;
    }
    std::ranges::sort(draws_, [](const Draw& a, const Draw& b) { return a.distance < b.distance; });
    trace_rect_ = vk::Rect2D{};
    for (const Draw& d : draws_) trace_rect_ = unite(trace_rect_, d.rect);
    visible_ = !draws_.empty();
    mirrors_ = view.mirrors && !view.isolated;

    // --- Los que dan sombra ---
    if (main_view) {
        shadow_tiles_.clear();
        const bool sun = view.sun_radiance.x + view.sun_radiance.y + view.sun_radiance.z > 1.0e-3f && view.to_sun.y > 0.02f;
        for (const std::size_t i : order_) {
            if (!sun || !inputs.smoke_layer || shadow_tiles_.size() >= kShadowTiles) break;
            const FireVolumeDesc& d = volumes_[i];
            if (slots[i] >= kMaxVolumes || d.tiled || !d.casts_shadow || (d.smoke_density <= 0.0f && d.flame <= 0.0f)) continue;
            const Grid& g = *grids_[assigned_[i]];
            if (!g.filled && g.steps == 0) continue;
            shadow_tiles_.push_back(ShadowTile{slots[i], assigned_[i]});
        }
        shadow_count_ = static_cast<std::uint32_t>(shadow_tiles_.size());
        shadow_image_ = inputs.cloud_shadow_image;
    }

    // --- Que rayos tocan ---
    const bool history = main_view && history_valid_;
    const std::uint64_t area = static_cast<std::uint64_t>(trace_rect_.extent.width) * trace_rect_.extent.height;
    // Si ocupan mucho, un rayo de cada dos o de cada cuatro texeles (los otros, de los
    // cuadros de antes).
    const std::array<std::uint64_t, 4> dense = {20000, 45000, 80000, 200000};
    const std::uint64_t most = dense[static_cast<std::size_t>(std::clamp(view.quality, 0, 3))];
    rays_ = !history || area <= most ? 1u : (area <= 3 * most ? 2u : 4u);
    static constexpr std::array<std::array<float, 2>, 4> kOrder = {{{0.0f, 0.0f}, {1.0f, 1.0f}, {1.0f, 0.0f}, {0.0f, 1.0f}}};
    const std::uint32_t turn = frame_index_ % 4u;
    data_ = GpuFireFrame{};
    data_.to_sun = toVec4(view.to_sun, static_cast<float>(std::fmod(clock_, 3600.0)));
    data_.sun = toVec4(view.sun_radiance, history ? static_cast<float>((frame_index_ / rays_) % 1024u) : 0.0f);
    data_.cloud_shadow = view.cloud_shadow;
    data_.ground = toVec4(view.ground_light, view.sky);
    const std::uint32_t across = rays_ > 1 ? 2u : 1u;
    const std::uint32_t down = rays_ > 2 ? 2u : 1u;
    data_.sizes = Vec4{static_cast<float>((extent_.width + across - 1) / across), static_cast<float>((extent_.height + down - 1) / down),
                       static_cast<float>(extent_.width), static_cast<float>(extent_.height)};
    data_.pattern = Vec4{rays_ == 4 ? kOrder[turn][0] : (rays_ == 2 ? static_cast<float>(frame_index_ & 1u) : 0.0f),
                         rays_ == 4 ? kOrder[turn][1] : 0.0f, static_cast<float>(rays_),
                         history ? 1.0f : 0.0f};
    data_.options = Vec4{kRaySteps[static_cast<std::size_t>(std::clamp(view.quality, 0, 3))], view.delta,
                         std::isfinite(view.exposure) ? std::clamp(view.exposure, 1.0e-3f, 1.0e4f) : 1.0f, 0.0f};
    data_.options.w = brightestFlame(data_.options.z);
    data_.counts[0] = static_cast<std::int32_t>(std::min<std::size_t>(view.lights.size(), kFireLights));
    data_.counts[1] = static_cast<std::int32_t>(gpu_.size());
    for (std::int32_t i = 0; i < data_.counts[0]; ++i) {
        const Light& l = view.lights[static_cast<std::size_t>(i)];
        data_.light_position[i] = toVec4(l.position, std::max(l.range, 0.1f));
        data_.light_color[i] = toVec4(l.color, 0.0f);
    }
    frame_buffers_[frame].write(&data_, sizeof(data_));
    if (!gpu_.empty()) volume_buffers_[frame].write(gpu_.data(), gpu_.size() * sizeof(GpuFireVolume));
    if (!gpu_shapes_.empty()) shape_buffers_[frame].write(gpu_shapes_.data(), gpu_shapes_.size() * sizeof(GpuFireShape));
    writeFrameSet(frame, inputs);

    if (main_view) {
        stats_ = Stats{};
        stats_.volumes = static_cast<std::uint32_t>(volumes_.size());
        stats_.drawn = static_cast<std::uint32_t>(draws_.size());
        stats_.simulated = simulated;
        stats_.cells = cells;
        stats_.memory_bytes = memory;
        for (const std::shared_ptr<Grid>& g : grids_) stats_.steps = std::max(stats_.steps, g->steps);
    }
    return visible_ ? nearest : -1.0f;
}

void FireVolumes::writeFrameSet(std::uint32_t frame, const Inputs& in) {
    const vk::DescriptorBufferInfo camera{in.camera, 0, in.camera_size};
    const vk::DescriptorBufferInfo data{*frame_buffers_[frame].handle(), 0, sizeof(GpuFireFrame)};
    const vk::DescriptorBufferInfo volumes{*volume_buffers_[frame].handle(), 0, VK_WHOLE_SIZE};
    const vk::DescriptorBufferInfo shapes{*shape_buffers_[frame].handle(), 0, VK_WHOLE_SIZE};
    const vk::DescriptorBufferInfo emission{*emission_buffers_[frame].handle(), 0, VK_WHOLE_SIZE};
    const vk::DescriptorBufferInfo shadows{in.shadows, 0, in.shadows_size};
    const vk::DescriptorBufferInfo irradiance{in.irradiance, 0, 9 * sizeof(Vec4)};
    const vk::DescriptorImageInfo noise{in.noise_sampler, in.noise, vk::ImageLayout::eShaderReadOnlyOptimal};
    const vk::DescriptorImageInfo blue{*point_sampler_, in.blue_noise, vk::ImageLayout::eShaderReadOnlyOptimal};
    const vk::DescriptorImageInfo depth{*point_sampler_, in.depth, compat::depthReadOnlyLayout()};
    const vk::DescriptorImageInfo shadow_map{in.shadow_sampler, in.shadow_map, in.shadow_layout};
    const vk::DescriptorImageInfo cloud_shadow{*linear_sampler_, in.cloud_shadow, vk::ImageLayout::eGeneral};
    const vk::DescriptorImageInfo smoke_shadow{{}, in.cloud_shadow, vk::ImageLayout::eGeneral};
    const vk::DescriptorImageInfo zone_map{in.zone_sampler, in.zone_map, vk::ImageLayout::eShaderReadOnlyOptimal};
    const vk::DescriptorImageInfo zone_height{in.zone_sampler, in.zone_height, vk::ImageLayout::eShaderReadOnlyOptimal};
    const vk::DescriptorImageInfo traced_out{{}, *traced_.view(), kLayout};
    const vk::DescriptorImageInfo traced_in{*linear_sampler_, *traced_.view(), kLayout};
    const vk::DescriptorImageInfo history{*linear_sampler_, *history_.view(), kLayout};
    const vk::DescriptorImageInfo result{{}, *result_.view(), kLayout};
    const vk::DescriptorImageInfo result_in{*linear_sampler_, *result_.view(), kLayout};
    std::vector<vk::WriteDescriptorSet> writes;
    writes.reserve(kFrameBindings + 6);
    const auto add_buffer = [&](vk::DescriptorSet set, std::uint32_t binding, vk::DescriptorType type, const vk::DescriptorBufferInfo& info) {
        vk::WriteDescriptorSet& w = writes.emplace_back();
        w.dstSet = set;
        w.dstBinding = binding;
        w.descriptorType = type;
        w.setBufferInfo(info);
    };
    const auto add_image = [&](vk::DescriptorSet set, std::uint32_t binding, vk::DescriptorType type, const vk::DescriptorImageInfo& info) {
        vk::WriteDescriptorSet& w = writes.emplace_back();
        w.dstSet = set;
        w.dstBinding = binding;
        w.descriptorType = type;
        w.setImageInfo(info);
    };
    const auto uniform = vk::DescriptorType::eUniformBuffer;
    const auto buffer = vk::DescriptorType::eStorageBuffer;
    const auto sampled = vk::DescriptorType::eCombinedImageSampler;
    const auto storage = vk::DescriptorType::eStorageImage;
    const vk::DescriptorSet set = *frame_sets_[frame];
    add_buffer(set, 0, uniform, camera);
    add_buffer(set, 1, uniform, data);
    add_buffer(set, 2, buffer, volumes);
    add_buffer(set, 3, buffer, shapes);
    add_image(set, 4, sampled, noise);
    add_image(set, 5, sampled, blue);
    add_image(set, 6, sampled, depth);
    add_buffer(set, 7, uniform, shadows);
    add_image(set, 8, sampled, shadow_map);
    add_image(set, 9, sampled, cloud_shadow);
    add_buffer(set, 10, buffer, irradiance);
    add_image(set, 11, storage, traced_out);
    add_image(set, 12, sampled, traced_in);
    add_image(set, 13, sampled, history);
    add_image(set, 14, storage, result);
    add_buffer(set, 15, buffer, emission);
    add_image(set, 16, storage, smoke_shadow);
    add_image(set, 17, sampled, zone_map);
    add_image(set, 18, sampled, zone_height);
    const vk::DescriptorImageInfo soft{{}, *soft_.view(), kLayout};
    add_image(set, 19, storage, soft);
    const vk::DescriptorSet over = *composite_sets_[frame];
    add_buffer(over, 0, uniform, camera);
    add_image(over, 1, sampled, result_in);
    add_image(over, 2, sampled, depth);
    const vk::DescriptorImageInfo normal{*point_sampler_, in.normal, vk::ImageLayout::eShaderReadOnlyOptimal};
    const vk::DescriptorImageInfo albedo{*point_sampler_, in.albedo, vk::ImageLayout::eShaderReadOnlyOptimal};
    const vk::DescriptorImageInfo material{*point_sampler_, in.material, vk::ImageLayout::eShaderReadOnlyOptimal};
    add_image(over, 3, sampled, normal);
    add_image(over, 4, sampled, albedo);
    add_image(over, 5, sampled, material);
    const vk::DescriptorImageInfo soft_in{*linear_sampler_, *soft_.view(), kLayout};
    add_image(over, 6, sampled, soft_in);
    device_->handle().updateDescriptorSets(writes, nullptr);
}

// --- Grabar ----------------------------------------------------------------

void FireVolumes::barrier(const vk::raii::CommandBuffer& cmd) const {
    vk::MemoryBarrier2 b{};
    b.srcStageMask = Stage::eComputeShader;
    b.srcAccessMask = Access::eShaderStorageWrite;
    b.dstStageMask = Stage::eComputeShader;
    b.dstAccessMask = Access::eShaderStorageRead | Access::eShaderStorageWrite | Access::eShaderSampledRead;
    compat::pipelineBarrier(cmd, vk::DependencyInfo{}.setMemoryBarriers(b));
}

void FireVolumes::bindPass(const vk::raii::CommandBuffer& cmd, const vk::raii::Pipeline& pipeline) const {
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *pipeline);
}

void FireVolumes::dispatch(const vk::raii::CommandBuffer& cmd, const Grid& grid, const Push& push,
                           std::array<std::uint32_t, 3> groups) const {
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *pipeline_layout_, 0, *grid.sets[grid.parity], nullptr);
    cmd.pushConstants<Push>(*pipeline_layout_, vk::ShaderStageFlagBits::eCompute, 0, push);
    cmd.dispatch(groups[0], groups[1], groups[2]);
}

void FireVolumes::recordSimulation(const vk::raii::CommandBuffer& cmd, std::uint32_t frame) {
    if (!simulate_ || device_ == nullptr || frame != frame_) return;
    std::vector<Grid*> running;
    std::uint32_t steps = 0;
    for (const std::shared_ptr<Grid>& g : grids_) {
        if (g->owner == 0 || g->steps == 0) continue;
        running.push_back(g.get());
        steps = std::max(steps, g->steps);
    }
    if (running.empty()) return;

    // --- Las que se estrenan (o cambian de resolucion) ---
    std::vector<vk::ImageMemoryBarrier2> to_clear;
    std::vector<vk::ImageMemoryBarrier2> to_use;
    const auto textures = [](Grid& g) {
        return std::array<Texture3D*, 9>{&g.velocity[0], &g.velocity[1], &g.scalars[0], &g.scalars[1], &g.center, &g.curl, &g.glow, &g.bricks, &g.light};
    };
    const vk::ImageSubresourceRange every{vk::ImageAspectFlagBits::eColor, 0, VK_REMAINING_MIP_LEVELS, 0, 1};
    bool copies = false;
    for (Grid* g : running) {
        copies = copies || g->from != nullptr;
        if (!g->fresh) continue;
        for (Texture3D* t : textures(*g)) {
            vk::ImageMemoryBarrier2 b{};
            b.srcStageMask = Stage::eTopOfPipe;
            b.dstStageMask = Stage::eTransfer;
            b.dstAccessMask = Access::eTransferWrite;
            b.oldLayout = vk::ImageLayout::eUndefined;
            b.newLayout = kLayout;
            b.image = *t->image;
            b.subresourceRange = every;
            to_clear.push_back(b);
            b.srcStageMask = Stage::eTransfer;
            b.srcAccessMask = Access::eTransferWrite;
            b.dstStageMask = Stage::eComputeShader | Stage::eTransfer;
            b.dstAccessMask = Access::eShaderStorageRead | Access::eShaderStorageWrite | Access::eShaderSampledRead | Access::eTransferWrite;
            b.oldLayout = kLayout;
            to_use.push_back(b);
        }
    }
    const bool any_new = std::ranges::any_of(running, [](const Grid* g) { return !g->filled || g->fresh; });
    if (!to_clear.empty()) {
        compat::pipelineBarrier(cmd, vk::DependencyInfo{}.setImageMemoryBarriers(to_clear));
        for (Grid* g : running) {
            if (!g->fresh) continue;
            for (Texture3D* t : textures(*g)) cmd.clearColorImage(*t->image, kLayout, vk::ClearColorValue{0.0f, 0.0f, 0.0f, 0.0f}, every);
            g->fresh = false;
        }
        compat::pipelineBarrier(cmd, vk::DependencyInfo{}.setImageMemoryBarriers(to_use));
    }
    if (any_new) {
        // La presion de la que se parte: ninguna.
        vk::MemoryBarrier2 b{};
        b.srcStageMask = Stage::eComputeShader;
        b.srcAccessMask = Access::eShaderStorageWrite;
        b.dstStageMask = Stage::eTransfer;
        b.dstAccessMask = Access::eTransferWrite;
        compat::pipelineBarrier(cmd, vk::DependencyInfo{}.setMemoryBarriers(b));
        for (Grid* g : running) {
            if (!g->filled || g->from) cmd.fillBuffer(*g->solver.handle(), 0, VK_WHOLE_SIZE, 0u);
        }
        b.srcStageMask = Stage::eTransfer;
        b.srcAccessMask = Access::eTransferWrite;
        b.dstStageMask = Stage::eComputeShader;
        b.dstAccessMask = Access::eShaderStorageRead | Access::eShaderStorageWrite;
        compat::pipelineBarrier(cmd, vk::DependencyInfo{}.setMemoryBarriers(b));
    }
    if (copies) {
        vk::MemoryBarrier2 b{};
        b.srcStageMask = Stage::eComputeShader;
        b.srcAccessMask = Access::eShaderStorageWrite;
        b.dstStageMask = Stage::eTransfer;
        b.dstAccessMask = Access::eTransferRead | Access::eTransferWrite;
        compat::pipelineBarrier(cmd, vk::DependencyInfo{}.setMemoryBarriers(b));
        for (Grid* g : running) {
            if (!g->from) continue;
            const Grid& old = *g->from;
            // Lo que comparten las dos cajas, cada cosa en su sitio.
            const auto part = [](float corner, float cell, std::uint32_t texels, std::int32_t cells, float at) {
                const float t = (at - corner) / (cell * static_cast<float>(cells)) * static_cast<float>(texels);
                return std::clamp(static_cast<std::int32_t>(std::lround(t)), 0, static_cast<std::int32_t>(texels));
            };
            std::array<float, 3> low{};
            std::array<float, 3> high{};
            const auto axis = [](const Vec3& v, int i) { return i == 0 ? v.x : (i == 1 ? v.y : v.z); };
            for (int i = 0; i < 3; ++i) {
                const auto k = static_cast<std::size_t>(i);
                low[k] = std::max(axis(old.box_min, i), axis(g->box_min, i));
                high[k] = std::min(axis(old.box_min, i) + old.cell * static_cast<float>(old.cells[k]), axis(g->box_min, i) + g->cell * static_cast<float>(g->cells[k]));
            }
            const auto blit = [&](const Texture3D& from, const Texture3D& to) {
                cmd.clearColorImage(*to.image, kLayout, vk::ClearColorValue{0.0f, 0.0f, 0.0f, 0.0f}, every);
                vk::ImageBlit region{};
                region.srcSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, 0, 0, 1};
                region.dstSubresource = region.srcSubresource;
                const auto place = [&](const Grid& grid, const Texture3D& t, const std::array<float, 3>& at) {
                    return vk::Offset3D{part(grid.box_min.x, grid.cell, t.extent.width, grid.cells[0], at[0]),
                                        part(grid.box_min.y, grid.cell, t.extent.height, grid.cells[1], at[1]),
                                        part(grid.box_min.z, grid.cell, t.extent.depth, grid.cells[2], at[2])};
                };
                region.srcOffsets[0] = place(old, from, low);
                region.srcOffsets[1] = place(old, from, high);
                region.dstOffsets[0] = place(*g, to, low);
                region.dstOffsets[1] = place(*g, to, high);
                const auto empty = [](const std::array<vk::Offset3D, 2>& o) { return o[1].x <= o[0].x || o[1].y <= o[0].y || o[1].z <= o[0].z; };
                if (empty(region.srcOffsets) || empty(region.dstOffsets)) return;
                vk::MemoryBarrier2 cleared{};
                cleared.srcStageMask = Stage::eTransfer;
                cleared.srcAccessMask = Access::eTransferWrite;
                cleared.dstStageMask = Stage::eTransfer;
                cleared.dstAccessMask = Access::eTransferWrite;
                compat::pipelineBarrier(cmd, vk::DependencyInfo{}.setMemoryBarriers(cleared));
                cmd.blitImage(*from.image, kLayout, *to.image, kLayout, region, vk::Filter::eLinear);
            };
            g->parity = 0;
            blit(old.velocity[old.parity], g->velocity[0]);
            blit(old.scalars[old.parity], g->scalars[0]);
            blit(old.center, g->center);
            blit(old.curl, g->curl);
            g->filled = true;
            device_->retireAfterGpu({g->from});
            g->from.reset();
        }
        b.srcStageMask = Stage::eTransfer;
        b.srcAccessMask = Access::eTransferWrite;
        b.dstStageMask = Stage::eComputeShader;
        b.dstAccessMask = Access::eShaderStorageRead | Access::eShaderStorageWrite | Access::eShaderSampledRead;
        compat::pipelineBarrier(cmd, vk::DependencyInfo{}.setMemoryBarriers(b));
    }

    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *pipeline_layout_, 1, *frame_sets_[frame], nullptr);
    barrier(cmd);
    for (std::uint32_t s = 0; s < steps; ++s) {
        std::vector<Grid*> now;
        for (Grid* g : running) {
            if (g->steps > s) now.push_back(g);
        }
        const auto push_for = [&](const Grid& g, std::int32_t mode, std::int32_t level, std::int32_t color) {
            Push p{};
            p.info[0] = static_cast<std::int32_t>(g.slot);
            p.info[1] = mode;
            p.info[2] = level;
            p.info[3] = color;
            p.step = Vec4{g.step_seconds, static_cast<float>(std::fmod(g.clock, 1800.0)), 0.0f, 0.0f};
            p.shift = toVec4(s == 0 ? g.shift : Vec3{}, g.filled ? 1.0f : 0.0f);
            return p;
        };
        const auto each = [&](const vk::raii::Pipeline& pipeline, std::int32_t mode, std::int32_t level, std::int32_t color, auto&& groups) {
            bindPass(cmd, pipeline);
            for (Grid* g : now) dispatch(cmd, *g, push_for(*g, mode, level, color), groups(*g));
        };
        const auto cells_at = [](std::int32_t level, std::int32_t local) {
            return [level, local](const Grid& g) {
                return std::array<std::uint32_t, 3>{groupsOf(g.cells[0] >> level, local), groupsOf(g.cells[1] >> level, local), groupsOf(g.cells[2] >> level, local)};
            };
        };
        const auto half_at = [](std::int32_t level) {
            return [level](const Grid& g) {
                return std::array<std::uint32_t, 3>{groupsOf((g.cells[0] >> level) / 2, 4), groupsOf(g.cells[1] >> level, 4), groupsOf(g.cells[2] >> level, 4)};
            };
        };
        const auto fine = [](const Grid& g) {
            return std::array<std::uint32_t, 3>{groupsOf(g.cells[0] * 2, 4), groupsOf(g.cells[1] * 2, 4), groupsOf(g.cells[2] * 2, 4)};
        };
        const auto one = [](const Grid&) { return std::array<std::uint32_t, 3>{1, 1, 1}; };

        each(velocity_, 0, 0, 0, cells_at(0, 4));
        barrier(cmd);
        each(divergence_, 0, 0, 0, cells_at(0, 4));
        each(pressure_, 3, 1, 0, cells_at(1, 4));  // los huecos, para el nivel siguiente
        barrier(cmd);
        each(pressure_, 3, 2, 0, cells_at(2, 4));
        const auto smooth = [&](std::int32_t level, int sweeps) {
            for (int k = 0; k < 2 * sweeps; ++k) {
                each(pressure_, 0, level, k & 1, half_at(level));
                barrier(cmd);
            }
        };
        // (El primer suavizado puede ir a la vez que ese hueco: tocan niveles distintos.)
        each(pressure_, 0, 0, 0, half_at(0));
        barrier(cmd);
        each(pressure_, 3, 3, 0, cells_at(3, 4));
        each(pressure_, 0, 0, 1, half_at(0));
        barrier(cmd);
        const auto last = static_cast<std::int32_t>(kLevels) - 1;
        for (std::int32_t level = 0; level < last; ++level) {
            if (level > 0) smooth(level, 1);
            each(pressure_, 1, level + 1, 0, cells_at(level + 1, 4));
            barrier(cmd);
        }
        each(coarse_, 0, last, 0, one);
        barrier(cmd);
        for (std::int32_t level = last - 1; level >= 0; --level) {
            each(pressure_, 2, level, 0, cells_at(level, 4));
            barrier(cmd);
            smooth(level, level == 0 ? 2 : 1);
        }
        each(project_, 0, 0, 0, cells_at(0, 4));
        barrier(cmd);
        each(center_, 0, 0, 0, cells_at(0, 4));
        barrier(cmd);
        each(scalars_, 0, 0, 0, fine);
        barrier(cmd);
        for (Grid* g : now) {
            g->parity = 1 - g->parity;
            g->filled = true;
            g->clock += static_cast<double>(g->step_seconds);
        }
    }
}

void FireVolumes::recordLight(const vk::raii::CommandBuffer& cmd, std::uint32_t frame) {
    if (!simulate_ || device_ == nullptr || frame != frame_) return;
    std::vector<Grid*> due;
    for (const std::shared_ptr<Grid>& g : grids_) {
        if (g->owner != 0 && g->lit && g->filled && !g->tiled) due.push_back(g.get());
    }
    std::vector<std::pair<std::uint64_t, Vec3>>& owners = emission_owners_[frame];
    owners.clear();
    if (due.empty()) return;
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *pipeline_layout_, 1, *frame_sets_[frame], nullptr);
    const auto each = [&](const vk::raii::Pipeline& pipeline, auto&& groups) {
        bindPass(cmd, pipeline);
        for (const Grid* g : due) {
            Push p{};
            p.info[0] = static_cast<std::int32_t>(g->slot);
            p.info[2] = g->lights > 0 ? 1 : 0;
            p.info[3] = static_cast<std::int32_t>(g->lights & 1u);
            dispatch(cmd, *g, p, groups(*g));
        }
    };
    const auto write_emission = [&] {
        bindPass(cmd, emission_);
        for (const Grid* g : due) {
            if (owners.size() >= kMaxGrids) break;
            if (g->zone) continue;  // sus luces las pone el componente Fire
            Push p{};
            p.info[0] = static_cast<std::int32_t>(g->slot);
            p.info[3] = static_cast<std::int32_t>(owners.size());
            owners.emplace_back(g->owner, g->box_min);
            dispatch(cmd, *g, p, {1, 1, 1});
        }
    };
    each(glow_, [](const Grid& g) { return std::array<std::uint32_t, 3>{groupsOf(g.cells[0], 8), groupsOf(g.cells[1], 8), groupsOf(g.cells[2], 8)}; });
    each(bricks_, [](const Grid& g) {
        return std::array<std::uint32_t, 3>{groupsOf((g.cells[0] + 3) / 4, 4), groupsOf((g.cells[1] + 3) / 4, 4), groupsOf((g.cells[2] + 3) / 4, 4)};
    });
    barrier(cmd);
    write_emission();
    each(light_, [](const Grid& g) {
        return g.seen ? std::array<std::uint32_t, 3>{groupsOf(g.cells[0], 4), groupsOf(g.cells[1], 4), groupsOf(g.cells[2], 4)}
                      : std::array<std::uint32_t, 3>{0, 0, 0};
    });
    if (!shadow_tiles_.empty() && shadow_image_) {
        vk::ImageMemoryBarrier2 b{};
        b.srcStageMask = Stage::eAllCommands;
        b.srcAccessMask = Access::eShaderSampledRead;
        b.dstStageMask = Stage::eComputeShader;
        b.dstAccessMask = Access::eShaderStorageWrite;
        b.oldLayout = kLayout;
        b.newLayout = kLayout;
        b.image = shadow_image_;
        b.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, VolumetricClouds::kSmokeShadowLayer, 1};
        compat::pipelineBarrier(cmd, vk::DependencyInfo{}.setImageMemoryBarriers(b));
        bindPass(cmd, shadow_);
        for (std::size_t i = 0; i < shadow_tiles_.size(); ++i) {
            Push p{};
            p.info[0] = static_cast<std::int32_t>(shadow_tiles_[i].slot);
            p.info[1] = static_cast<std::int32_t>(i);
            p.info[2] = static_cast<std::int32_t>(shadow_tiles_.size());
            dispatch(cmd, *grids_[shadow_tiles_[i].grid], p, {kShadowTileSize / 8, kShadowTileSize / 8, 1});
        }
        b.srcStageMask = Stage::eComputeShader;
        b.srcAccessMask = Access::eShaderStorageWrite;
        b.dstStageMask = Stage::eAllCommands;
        b.dstAccessMask = Access::eShaderSampledRead;
        compat::pipelineBarrier(cmd, vk::DependencyInfo{}.setImageMemoryBarriers(b));
    }
    barrier(cmd);
    for (Grid* g : due) {
        if (g->seen) ++g->lights;
    }
    vk::MemoryBarrier2 to_host{};
    to_host.srcStageMask = Stage::eComputeShader;
    to_host.srcAccessMask = Access::eShaderStorageWrite;
    to_host.dstStageMask = Stage::eHost;
    to_host.dstAccessMask = Access::eHostRead;
    compat::pipelineBarrier(cmd, vk::DependencyInfo{}.setMemoryBarriers(to_host));
}

void FireVolumes::recordTrace(const vk::raii::CommandBuffer& cmd, std::uint32_t frame) {
    if (device_ == nullptr || frame != frame_ || !result_.isValid()) return;
    if (images_fresh_) {
        for (const VulkanImage* image : {&traced_, &result_, &history_, &soft_}) {
            const std::uint32_t layers = image == &traced_ ? 3u : 2u;
            vk::ImageMemoryBarrier2 b{};
            b.srcStageMask = Stage::eTopOfPipe;
            b.dstStageMask = Stage::eTransfer;
            b.dstAccessMask = Access::eTransferWrite;
            b.oldLayout = vk::ImageLayout::eUndefined;
            b.newLayout = kLayout;
            b.image = *image->handle();
            b.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, layers};
            compat::pipelineBarrier(cmd, vk::DependencyInfo{}.setImageMemoryBarriers(b));
            cmd.clearColorImage(*image->handle(), kLayout, vk::ClearColorValue{0.0f, 0.0f, 0.0f, 1.0f},
                                vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1});
            cmd.clearColorImage(*image->handle(), kLayout, vk::ClearColorValue{0.0f, 0.0f, 65000.0f, 0.0f},
                                vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 1, 1});
            b.srcStageMask = Stage::eTransfer;
            b.srcAccessMask = Access::eTransferWrite;
            b.dstStageMask = Stage::eAllCommands;
            b.dstAccessMask = Access::eShaderSampledRead | Access::eShaderStorageRead | Access::eShaderStorageWrite;
            b.oldLayout = kLayout;
            compat::pipelineBarrier(cmd, vk::DependencyInfo{}.setImageMemoryBarriers(b));
        }
        images_fresh_ = false;
    }
    if (!visible_ && isEmpty(dirty_)) {
        if (simulate_) history_valid_ = false;
        return;
    }
    // Los que leyeron el resultado del cuadro anterior ya han acabado.
    vk::MemoryBarrier2 start{};
    start.srcStageMask = Stage::eFragmentShader | Stage::eComputeShader;
    start.srcAccessMask = Access::eShaderSampledRead | Access::eShaderStorageWrite;
    start.dstStageMask = Stage::eComputeShader;
    start.dstAccessMask = Access::eShaderStorageRead | Access::eShaderStorageWrite | Access::eShaderSampledRead;
    compat::pipelineBarrier(cmd, vk::DependencyInfo{}.setMemoryBarriers(start));
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *pipeline_layout_, 1, *frame_sets_[frame], nullptr);

    // De texeles del resultado a los que se trazan.
    const auto cells_of = [&](const vk::Rect2D& r) {
        const std::int32_t bx = rays_ > 1 ? 2 : 1;
        const std::int32_t by = rays_ > 2 ? 2 : 1;
        const std::int32_t x0 = r.offset.x / bx;
        const std::int32_t y0 = r.offset.y / by;
        const std::int32_t x1 = std::min((r.offset.x + static_cast<std::int32_t>(r.extent.width) + bx - 1) / bx, static_cast<std::int32_t>(data_.sizes.x));
        const std::int32_t y1 = std::min((r.offset.y + static_cast<std::int32_t>(r.extent.height) + by - 1) / by, static_cast<std::int32_t>(data_.sizes.y));
        return std::array<std::int32_t, 4>{x0, y0, std::max(x1 - x0, 0), std::max(y1 - y0, 0)};
    };
    const std::array<std::int32_t, 4> all = cells_of(trace_rect_);
    if (visible_) {
        bindPass(cmd, trace_);
        Push clean{};
        clean.info[1] = 1;
        std::copy(all.begin(), all.end(), clean.rect);
        dispatch(cmd, *grids_[draws_.front().grid], clean, {groupsOf(all[2], 8), groupsOf(all[3], 8), 1});
        for (const Draw& d : draws_) {
            barrier(cmd);
            const Grid& g = *grids_[d.grid];
            Push p{};
            p.info[0] = static_cast<std::int32_t>(d.slot);
            // Lo que ha avanzado en este cuadro (para saber de donde viene) y su reloj.
            p.step = Vec4{static_cast<float>(g.steps) * g.step_seconds, static_cast<float>(std::fmod(g.clock, 1800.0)), 0.0f, 0.0f};
            const std::array<std::int32_t, 4> cells = cells_of(d.rect);
            std::copy(cells.begin(), cells.end(), p.rect);
            bindPass(cmd, g.zone ? zone_trace_ : trace_);
            if (g.zone) {
                // Sin alfombra (un incendio que solo humea), la suya: no la lee.
                const Grid& carpet = carpet_ != kNone && carpet_ < grids_.size() ? *grids_[carpet_] : g;
                cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *zone_layout_, 2, *carpet.sets[carpet.parity], nullptr);
            }
            dispatch(cmd, *grids_[d.grid], p, {groupsOf(cells[2], 8), groupsOf(cells[3], 8), 1});
        }
        barrier(cmd);
    }

    // El resultado: lo trazado, y vacio donde habia algo en el cuadro anterior.
    const vk::Rect2D region = unite(trace_rect_, dirty_);
    bindPass(cmd, resolve_);
    Push p{};
    p.step = visible_ ? Vec4{static_cast<float>(all[0]), static_cast<float>(all[1]), static_cast<float>(all[0] + all[2]), static_cast<float>(all[1] + all[3])}
                      : Vec4{0.0f, 0.0f, 0.0f, 0.0f};
    p.rect[0] = region.offset.x;
    p.rect[1] = region.offset.y;
    p.rect[2] = static_cast<std::int32_t>(region.extent.width);
    p.rect[3] = static_cast<std::int32_t>(region.extent.height);
    p.shift.x = reach_;
    cmd.pushConstants<Push>(*pipeline_layout_, vk::ShaderStageFlagBits::eCompute, 0, p);
    cmd.dispatch(groupsOf(p.rect[2], 8), groupsOf(p.rect[3], 8), 1);

    vk::MemoryBarrier2 done{};
    done.srcStageMask = Stage::eComputeShader;
    done.srcAccessMask = Access::eShaderStorageWrite;
    done.dstStageMask = Stage::eFragmentShader | Stage::eComputeShader | Stage::eTransfer;
    done.dstAccessMask = Access::eShaderSampledRead | Access::eTransferRead;
    compat::pipelineBarrier(cmd, vk::DependencyInfo{}.setMemoryBarriers(done));
    if (isolated_) {
        // La vista principal lo encontrara pintado con otra cosa: que lo limpie.
        dirty_ = unite(dirty_, trace_rect_);
        return;
    }
    vk::MemoryBarrier2 copy{};
    copy.srcStageMask = Stage::eComputeShader;
    copy.srcAccessMask = Access::eShaderSampledRead;
    copy.dstStageMask = Stage::eTransfer;
    copy.dstAccessMask = Access::eTransferWrite;
    compat::pipelineBarrier(cmd, vk::DependencyInfo{}.setMemoryBarriers(copy));
    vk::ImageCopy area{};
    area.srcSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, 0, 0, 2};
    area.dstSubresource = area.srcSubresource;
    area.srcOffset = vk::Offset3D{region.offset.x, region.offset.y, 0};
    area.dstOffset = area.srcOffset;
    area.extent = vk::Extent3D{region.extent.width, region.extent.height, 1};
    cmd.copyImage(*result_.handle(), kLayout, *history_.handle(), kLayout, area);
    copy.srcStageMask = Stage::eTransfer;
    copy.srcAccessMask = Access::eTransferWrite;
    copy.dstStageMask = Stage::eComputeShader;
    copy.dstAccessMask = Access::eShaderSampledRead;
    compat::pipelineBarrier(cmd, vk::DependencyInfo{}.setMemoryBarriers(copy));
    if (mirrors_ && visible_) {
        cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *soften_);
        cmd.dispatch(groupsOf(static_cast<std::int32_t>((extent_.width + 3) / 4), 8), groupsOf(static_cast<std::int32_t>((extent_.height + 3) / 4), 8), 1);
        copy.srcStageMask = Stage::eComputeShader;
        copy.srcAccessMask = Access::eShaderStorageWrite;
        copy.dstStageMask = Stage::eFragmentShader;
        compat::pipelineBarrier(cmd, vk::DependencyInfo{}.setMemoryBarriers(copy));
    }
    dirty_ = trace_rect_;
    history_valid_ = visible_;
}

bool FireVolumes::snapshot(std::uint64_t id, Snapshot& out) const {
    if (device_ == nullptr || id == 0) return false;
    const auto found = std::ranges::find_if(grids_, [id](const std::shared_ptr<Grid>& g) { return g->owner == id && g->filled; });
    if (found == grids_.end()) return false;
    const Grid& g = **found;
    device_->handle().waitIdle();
    struct Copy {
        const Texture3D* from;
        std::vector<Vec4>* to;
        VulkanBuffer buffer;
    };
    std::array<Copy, 3> copies{};
    copies[0].from = &g.velocity[g.parity];
    copies[0].to = &out.velocity;
    copies[1].from = &g.scalars[g.parity];
    copies[1].to = &out.scalars;
    copies[2].from = &g.light;
    copies[2].to = &out.light;
    for (Copy& c : copies) {
        const vk::DeviceSize bytes = 8ull * c.from->extent.width * c.from->extent.height * c.from->extent.depth;
        c.buffer.create(*device_, bytes, vk::BufferUsageFlagBits::eTransferDst,
                        vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent, "FireSnapshot");
    }
    device_->submitOneTime([&](const vk::raii::CommandBuffer& cmd) {
        for (const Copy& c : copies) {
            vk::BufferImageCopy region{};
            region.imageSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, 0, 0, 1};
            region.imageExtent = c.from->extent;
            cmd.copyImageToBuffer(*c.from->image, kLayout, *c.buffer.handle(), region);
        }
    });
    const auto number = [](std::uint16_t h) {
        const int exponent = (h >> 10) & 31;
        const float mantissa = static_cast<float>(h & 1023) / 1024.0f;
        const float value = exponent == 0 ? std::ldexp(mantissa, -14) : std::ldexp(1.0f + mantissa, exponent - 15);
        return (h & 0x8000) != 0 ? -value : value;
    };
    for (const Copy& c : copies) {
        const auto* texels = static_cast<const std::uint16_t*>(c.buffer.mapped());
        const std::size_t count = static_cast<std::size_t>(c.from->extent.width) * c.from->extent.height * c.from->extent.depth;
        c.to->resize(count);
        for (std::size_t i = 0; i < count; ++i) {
            (*c.to)[i] = Vec4{number(texels[4 * i]), number(texels[4 * i + 1]), number(texels[4 * i + 2]), number(texels[4 * i + 3])};
        }
    }
    out.cells = g.cells;
    out.box_min = g.box_min;
    out.cell = g.cell;
    return true;
}

void FireVolumes::recordComposite(const vk::raii::CommandBuffer& cmd, std::uint32_t frame, vk::DescriptorSet fog_set,
                                  vk::Extent2D extent) const {
    if (!visible_ || device_ == nullptr || frame != frame_ || !fog_set) return;
    const float sx = static_cast<float>(extent.width) / static_cast<float>(std::max(extent_.width, 1u));
    const float sy = static_cast<float>(extent.height) / static_cast<float>(std::max(extent_.height, 1u));
    const auto x0 = static_cast<std::int32_t>(std::floor(static_cast<float>(trace_rect_.offset.x) * sx));
    const auto y0 = static_cast<std::int32_t>(std::floor(static_cast<float>(trace_rect_.offset.y) * sy));
    const auto x1 = static_cast<std::int32_t>(std::ceil(static_cast<float>(trace_rect_.offset.x + static_cast<std::int32_t>(trace_rect_.extent.width)) * sx));
    const auto y1 = static_cast<std::int32_t>(std::ceil(static_cast<float>(trace_rect_.offset.y + static_cast<std::int32_t>(trace_rect_.extent.height)) * sy));
    const std::int32_t l = std::clamp(x0 - 2, 0, static_cast<std::int32_t>(extent.width));
    const std::int32_t t = std::clamp(y0 - 2, 0, static_cast<std::int32_t>(extent.height));
    const std::int32_t r = std::clamp(x1 + 2, 0, static_cast<std::int32_t>(extent.width));
    const std::int32_t b = std::clamp(y1 + 2, 0, static_cast<std::int32_t>(extent.height));
    if (r <= l || b <= t) return;
    const std::array<vk::DescriptorSet, 2> sets = {*composite_sets_[frame], fog_set};
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *composite_pipeline_layout_, 0, sets, nullptr);
    const CompositePush push{Vec4{reach_, data_.options.w, 0.0f, 0.0f}};
    cmd.pushConstants<CompositePush>(*composite_pipeline_layout_, vk::ShaderStageFlagBits::eFragment, 0, push);
    cmd.setViewport(0, vk::Viewport{0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height), 0.0f, 1.0f});
    if (mirrors_) {
        // Su reflejo cae alrededor, y sobre todo debajo.
        const std::int32_t side = std::max((r - l) * 3 / 4, (b - t) / 2);
        const std::int32_t left = std::max(l - side, 0);
        const std::int32_t top = std::max(t - (b - t) / 4, 0);
        const std::int32_t right = std::min(r + side, static_cast<std::int32_t>(extent.width));
        const std::int32_t bottom = std::min(b + (b - t) * 3 / 2, static_cast<std::int32_t>(extent.height));
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *reflect_);
        cmd.setScissor(0, vk::Rect2D{vk::Offset2D{left, top}, vk::Extent2D{static_cast<std::uint32_t>(right - left), static_cast<std::uint32_t>(bottom - top)}});
        cmd.draw(3, 1, 0, 0);
    }
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *composite_);
    cmd.setScissor(0, vk::Rect2D{vk::Offset2D{l, t}, vk::Extent2D{static_cast<std::uint32_t>(r - l), static_cast<std::uint32_t>(b - t)}});
    cmd.draw(3, 1, 0, 0);
}

}  // namespace cramion::gfx
