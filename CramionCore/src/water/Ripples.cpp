#include "CramionCore/water/Ripples.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace cramion::water {

using core::Vec2;
using core::Vec3;

namespace {
constexpr float kStep = 1.0f / 60.0f;
constexpr int kMaxSteps = 4;  // un frame muy lento no dispara la simulacion
constexpr int kRadius = 6;
constexpr float kGravity = 9.81f;
constexpr float kPi = 3.14159265358979f;
// Nucleo de raiz(-laplaciana) por |dz| * 7 + |dx|: el MISMO de water_ripples.comp.
constexpr std::array<float, 49> kKernel = {0.000000f, -0.127723f, -0.039871f, -0.009083f, -0.003593f, -0.001790f, -0.001022f, -0.127723f, -0.140178f, -0.025601f, -0.007636f, -0.003266f, -0.001685f, -0.000980f, -0.039871f, -0.025601f, -0.011061f, -0.004996f, -0.002532f, -0.001424f, -0.000870f, -0.009083f, -0.007636f, -0.004996f, -0.002986f, -0.001790f, -0.001115f, 0.000000f, -0.003593f, -0.003266f, -0.002532f, -0.001790f, -0.001224f, -0.000837f, 0.000000f, -0.001790f, -0.001685f, -0.001424f, -0.001115f, -0.000837f, 0.000000f, 0.000000f, -0.001022f, -0.000980f, -0.000870f, 0.000000f, 0.000000f, 0.000000f, 0.000000f};

float smoothstep(float a, float b, float x) {
    const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// Distancia con signo de (x, z) a la forma en planta (< 0 dentro), como water_field.glsl.
float outlineDistance(float x, float z, const Vec2& center, const RippleSource& s) {
    const float dx = x - center.x;
    const float dz = z - center.y;
    if (s.half_v < 0.0f) return std::sqrt(dx * dx + dz * dz) - s.half_u;
    const float qx = std::abs(dx * s.axis.x + dz * s.axis.y) - s.half_u;
    const float qy = std::abs(-dx * s.axis.y + dz * s.axis.x) - s.half_v;
    const float ox = std::max(qx, 0.0f);
    const float oy = std::max(qy, 0.0f);
    return std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0f);
}
}  // namespace

// Al avanzar, el agua se amontona delante como mucho la altura de la presion
// dinamica (v^2 / 2g), y solo una parte: el resto rodea el cuerpo. Medido con
// esta misma simulacion (WaterTests): andando salen ondas de 1 a 2 cm, corriendo
// de 3 a 5 cm y al caer de pie desde 2 m, menos de 12 cm.
RippleSource rippleSource(const RippleBody& body, float strength) {
    constexpr float kPressure = 0.075f;  // de v^2 / 2g: andando, 2 cm; se nota por el brillo, no por la altura
    constexpr float kPressureWide = 0.30f;  // lo ancho y romo (una caja, una barca, un titan): el agua no lo rodea tan facil
    constexpr float kWidth = 0.13f;      // tope, del radio del cuerpo
    constexpr float kWidthWide = 0.34f;  // y de lo ancho (menos en lo enorme): una barca de 5 m a 4,5 m/s abre olas de 15 a 25 cm
    constexpr float kSink = 0.04f;       // de lo que baja despacio, lo que sube el agua alrededor
    constexpr float kSinkFast = 0.33f;   // y de golpe (desde 4 m/s)
    RippleSource s;
    s.from = body.from;
    s.to = body.to;
    s.axis = body.axis;
    s.half_u = body.half_u;
    s.half_v = body.half_v;
    const float seconds = std::max(body.seconds, 1e-4f);
    const float small = body.half_v < 0.0f ? body.half_u : std::min(body.half_u, body.half_v);
    s.coarse = std::max(body.half_u, body.half_v) > 0.7f;
    const float dx = body.to.x - body.from.x;
    const float dz = body.to.y - body.from.y;
    const float along = body.speed >= 0.0f ? body.speed : std::sqrt(dx * dx + dz * dz) / seconds;
    const float under = std::max(body.submerged, body.submerged_before);
    const float wide = body.walker ? 0.0f : smoothstep(0.2f, 0.8f, small);
    if (along > 0.03f && under > 0.0f) {
        const float width = kWidth + (kWidthWide * (1.0f - 0.4f * smoothstep(1.0f, 4.0f, small)) - kWidth) * wide;
        s.draft = std::min(under, std::min(width * small, (kPressure + (kPressureWide - kPressure) * wide) * along * along / (2.0f * kGravity))) * strength;
        if (body.walker) s.draft *= 1.0f + 0.35f * std::sin(2.0f * kPi * body.walked / 0.75f);
    }
    // Al hundirse aparta el agua que ocupa; al salir, el hueco se rellena.
    const float sunk = body.submerged - body.submerged_before;
    const float most = 10.0f * small * seconds;
    const float vertical = std::abs(sunk) / seconds;
    s.sink = std::clamp(sunk, -most, most) * (kSink + (kSinkFast - kSink) * std::min(vertical / 4.0f, 1.0f)) * strength;
    s.foam = std::clamp((smoothstep(1.4f, 5.5f - 1.8f * wide, along) * (2.0f + 2.0f * wide) + smoothstep(0.9f, 4.5f, vertical) * 7.0f) * seconds, 0.0f, 1.0f) *
             std::min(strength, 1.0f);
    // La estela: el agua que deja revuelta. Una barca larga la hace con mas velocidad que una
    // caja (la cuenta de Froude, hasta un tope) y quien anda por el agua, poca.
    const float big = std::max(body.half_u, body.half_v);
    const float starts = std::clamp(0.28f * std::sqrt(kGravity * 2.0f * big), 0.7f, 1.6f);
    s.wake = smoothstep(0.55f * starts, 2.4f * starts, along) * (body.walker ? 0.5f : 1.0f) * smoothstep(0.01f, 0.1f, under) *
             std::clamp(strength, 0.0f, 1.0f);
    if (!body.walker) s.long_waves = smoothstep(2.0f, 4.5f, along) * smoothstep(0.8f, 3.0f, big);
    return s;
}

float wakeLeft(float foam, float seconds, float life) {
    // df/dt = -f (3,2 f + 0,8) / life
    const float a = 3.2f / std::max(life, 0.1f);
    const float b = 0.8f / std::max(life, 0.1f);
    if (foam <= 0.0f) return 0.0f;
    return b / ((b / foam + a) * std::exp(b * std::max(seconds, 0.0f)) - a);
}

RippleSimulation::RippleSimulation(int size, float cell) : size_(std::max(size, 32)), cell_(cell) {
    const std::size_t count = static_cast<std::size_t>(size_) * static_cast<std::size_t>(size_);
    height_.assign(count, 0.0f);
    speed_.assign(count, 0.0f);
    next_height_.assign(count, 0.0f);
    next_speed_.assign(count, 0.0f);
    passage_.assign(count, 1.0f);
    wall_.assign(count, 0.0f);
    wave_.assign(count, 0.0f);
}

void RippleSimulation::clear() {
    std::fill(height_.begin(), height_.end(), 0.0f);
    std::fill(speed_.begin(), speed_.end(), 0.0f);
    active_ = false;
    highest_ = 0.0f;
}

// Desplaza el contenido cuando la rejilla se mueve `dx`, `dz` celdas: lo que
// queda fuera se pierde y lo nuevo entra en calma.
void RippleSimulation::shift(int dx, int dz) {
    if (dx == 0 && dz == 0) return;
    const auto move = [&](std::vector<float>& grid, std::vector<float>& scratch) {
        std::fill(scratch.begin(), scratch.end(), 0.0f);
        for (int z = std::max(0, -dz); z < std::min(size_, size_ - dz); ++z) {
            for (int x = std::max(0, -dx); x < std::min(size_, size_ - dx); ++x) scratch[at(x, z)] = grid[at(x + dx, z + dz)];
        }
        grid.swap(scratch);
    };
    move(height_, next_height_);
    move(speed_, next_speed_);
}

// Lo que deja pasar cada celda: nada en los obstaculos y en tierra; poco donde hay poco fondo.
void RippleSimulation::rasterize(const std::vector<RippleObstacle>& obstacles) {
    for (int z = 0; z < size_; ++z) {
        for (int x = 0; x < size_; ++x) {
            const float wx = (static_cast<float>(cell_x_ + x) + 0.5f) * cell_;
            const float wz = (static_cast<float>(cell_z_ + z) + 0.5f) * cell_;
            float pass = 1.0f;
            float wall = 0.0f;
            if (depth) {
                const float k = std::max(depth(wx, wz), 0.0f) * 2.0f * kPi / (cell_ * 12.0f);
                pass = k < 0.05f ? 0.0f : k / std::sqrt(1.0f + k * k);
            }
            for (const RippleObstacle& o : obstacles) {
                const float dx = wx - o.x;
                const float dz = wz - o.z;
                const float radius = std::max(o.half_u, o.half_v);
                const bool inside = o.round ? dx * dx + dz * dz <= radius * radius
                                            : std::abs(dx * o.axis_x + dz * o.axis_z) <= o.half_u &&
                                                  std::abs(-dx * o.axis_z + dz * o.axis_x) <= o.half_v;
                if (inside) {
                    pass = 0.0f;
                    wall = 1.0f;
                }
            }
            passage_[at(x, z)] = pass;
            wall_[at(x, z)] = wall;
        }
    }
}

void RippleSimulation::update(const Vec3& center, float delta_seconds, const std::vector<RippleSource>& sources,
                              const std::vector<RippleObstacle>& obstacles) {
    const int cx = static_cast<int>(std::floor(center.x / cell_)) - size_ / 2;
    const int cz = static_cast<int>(std::floor(center.z / cell_)) - size_ / 2;
    if (placed_) shift(cx - cell_x_, cz - cell_z_);
    cell_x_ = cx;
    cell_z_ = cz;
    placed_ = true;
    if (!active_ && sources.empty() && !incoming) return;  // agua en calma: nada que hacer
    rasterize(obstacles);
    if (delta_seconds <= 0.0f) return;
    const float lasted = std::min(delta_seconds, kStep * kMaxSteps);
    const int steps = std::clamp(static_cast<int>(std::ceil(lasted / kStep - 0.05f)), 1, kMaxSteps);
    for (int i = 0; i < steps; ++i) {
        step(sources, lasted / static_cast<float>(steps), static_cast<float>(i) / static_cast<float>(steps),
             static_cast<float>(i + 1) / static_cast<float>(steps));
    }
}

void RippleSimulation::step(const std::vector<RippleSource>& sources, float seconds, float part_from, float part_to) {
    const float beat = seconds / kStep;  // lo que se quita en cada paso, medido para pasos de 1/60 s
    const bool coarse = cell_ > 0.1f;
    const float damping = coarse ? 0.18f : 0.35f;
    const float limit = coarse ? 0.35f : 0.10f;  // (con olas altas, mas: WaterField.cpp)
    highest_ = 0.0f;
    time_ += seconds;
    if (incoming) {
        for (int z = 0; z < size_; ++z) {
            for (int x = 0; x < size_; ++x) {
                wave_[at(x, z)] = incoming((static_cast<float>(cell_x_ + x) + 0.5f) * cell_, (static_cast<float>(cell_z_ + z) + 0.5f) * cell_, time_);
            }
        }
    }
    for (int z = 0; z < size_; ++z) {
        for (int x = 0; x < size_; ++x) {
            const std::size_t i = at(x, z);
            const float pass = passage_[i];
            const float h = height_[i];
            if (pass <= 0.0f) {
                // Dentro de algo solido, el nivel del agua que lo rodea: al apartarse queda agua, no un hoyo.
                float level = 0.0f;
                float weight = 0.0f;
                for (int dz = -4; dz <= 4; ++dz) {
                    for (int dx = -4; dx <= 4; ++dx) {
                        if (x + dx < 0 || z + dz < 0 || x + dx >= size_ || z + dz >= size_) continue;
                        const float w = passage_[at(x + dx, z + dz)] / static_cast<float>(1 + dx * dx + dz * dz);
                        level += w * height_[at(x + dx, z + dz)];
                        weight += w;
                    }
                }
                next_height_[i] = weight > 0.0f ? level / weight : h * std::pow(0.97f, beat);
                next_speed_[i] = 0.0f;
                continue;
            }
            const auto neighbour = [&](int nx, int nz, float& height, float& open) {
                const bool inside = nx >= 0 && nz >= 0 && nx < size_ && nz < size_;
                height = inside ? height_[at(nx, nz)] : 0.0f;
                open = inside ? passage_[at(nx, nz)] : 1.0f;
            };
            float pull = 0.0f;
            float strike = 0.0f;  // lo que la ola que llega empujaria a traves de la pared
            for (int dz = -kRadius; dz <= kRadius; ++dz) {
                for (int dx = -kRadius; dx <= kRadius; ++dx) {
                    const float k = kKernel[static_cast<std::size_t>(std::abs(dz) * 7 + std::abs(dx))];
                    if (k == 0.0f) continue;
                    float nh = 0.0f;
                    float open = 0.0f;
                    neighbour(x + dx, z + dz, nh, open);
                    pull += k * std::min(open, pass) * (nh - h);
                    if (incoming && x + dx >= 0 && z + dz >= 0 && x + dx < size_ && z + dz < size_) {
                        strike += k * wall_[at(x + dx, z + dz)] * (wave_[at(x + dx, z + dz)] - wave_[i]);
                    }
                }
            }
            strike *= pass * kGravity / cell_;
            const float wx = (static_cast<float>(cell_x_ + x) + 0.5f) * cell_;
            const float wz = (static_cast<float>(cell_z_ + z) + 0.5f) * cell_;
            float added = 0.0f;
            for (const RippleSource& s : sources) {
                if (s.coarse != coarse) continue;
                const float small = s.half_v < 0.0f ? s.half_u : std::min(s.half_u, s.half_v);
                const float soft = std::max(1.5f * cell_, 0.15f * small);
                const Vec2 now{s.from.x + (s.to.x - s.from.x) * part_to, s.from.y + (s.to.y - s.from.y) * part_to};
                const Vec2 before{s.from.x + (s.to.x - s.from.x) * part_from, s.from.y + (s.to.y - s.from.y) * part_from};
                const float d = outlineDistance(wx, wz, now, s);
                if (d > small * 1.6f + 4.0f * soft + core::length(Vec3{now.x - before.x, 0.0f, now.y - before.y})) continue;
                const float inside = 1.0f - smoothstep(0.0f, 2.0f * soft, d);
                if (s.draft > 0.0f) {
                    added += s.draft * (inside - (1.0f - smoothstep(0.0f, 2.0f * soft, outlineDistance(wx, wz, before, s))));
                }
                if (s.sink != 0.0f) {
                    const float ring = (d - 0.25f * small) / std::max(0.35f * small, cell_);
                    added += s.sink * (part_to - part_from) * (std::exp(-ring * ring) - 0.9f * inside);
                }
            }
            const float shallow = 1.0f - pass;
            float speed =
                (speed_[i] + seconds * strike - seconds * kGravity / cell_ * pull) * std::exp(-seconds * (damping + 2.5f * shallow * shallow));
            float curl = 0.0f;
            for (const auto& [dx, dz] : {std::pair{-1, 0}, std::pair{1, 0}, std::pair{0, -1}, std::pair{0, 1}}) {
                float nh = 0.0f;
                float open = 0.0f;
                neighbour(x + dx, z + dz, nh, open);
                curl += open * (nh - h);
            }
            const float border = static_cast<float>(std::min(x, std::min(z, std::min(size_ - 1 - x, size_ - 1 - z)))) / (0.08f * static_cast<float>(size_));
            const float open = smoothstep(0.0f, 1.0f, std::min(border, 1.0f));
            float value = h + added + seconds * speed + 0.012f * beat * curl;
            speed *= std::pow(0.9f + 0.1f * open, beat);
            value *= std::pow(0.95f + 0.05f * open, beat);
            value /= 1.0f + std::max(std::abs(value) / limit - 0.7f, 0.0f) * 0.6f * beat;
            next_height_[i] = value;
            next_speed_[i] = speed;
            highest_ = std::max(highest_, std::abs(value));
        }
    }
    height_.swap(next_height_);
    speed_.swap(next_speed_);
    // Por debajo de dos decimas de milimetro: agua en calma.
    active_ = highest_ > 0.0002f || !sources.empty() || incoming;
    if (!active_) clear();
}

float RippleSimulation::heightAt(float x, float z) const {
    const float gx = x / cell_ - 0.5f - static_cast<float>(cell_x_);
    const float gz = z / cell_ - 0.5f - static_cast<float>(cell_z_);
    if (gx < 0.0f || gz < 0.0f || gx >= static_cast<float>(size_ - 1) || gz >= static_cast<float>(size_ - 1)) return 0.0f;
    const int ix = static_cast<int>(gx);
    const int iz = static_cast<int>(gz);
    const float fx = gx - static_cast<float>(ix);
    const float fz = gz - static_cast<float>(iz);
    const float a = height_[at(ix, iz)] + (height_[at(ix + 1, iz)] - height_[at(ix, iz)]) * fx;
    const float b = height_[at(ix, iz + 1)] + (height_[at(ix + 1, iz + 1)] - height_[at(ix, iz + 1)]) * fx;
    return a + (b - a) * fz;
}

}  // namespace cramion::water
