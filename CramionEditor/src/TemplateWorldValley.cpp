// La forma del valle de la plantilla "mundo" (ver TemplateWorldValley.h).
#include "TemplateWorldValley.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace cramion::editor::templates {
namespace {

using core::Vec2;

constexpr float kStep = 2.0f;       // m entre puntos del eje
constexpr float kFall = 0.0007f;    // m que baja el rio por metro: un rio de llanura
constexpr float kBendRadius = 95.0f;  // m de radio de una curva cerrada

float smooth(float from, float to, float x) {
    const float t = std::clamp((x - from) / (to - from), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}
float mix(float a, float b, float t) { return a + (b - a) * t; }

std::uint32_t hash(int x, int y) {
    std::uint32_t h = static_cast<std::uint32_t>(x) * 0x8DA6B343u ^ static_cast<std::uint32_t>(y) * 0xD8163841u;
    h ^= h >> 13;
    h *= 0x5BD1E995u;
    return h ^ (h >> 15);
}

// El eje, en X para cada Z: una curva larga, los meandros y algo mas corto.
float axis(float z) {
    return 95.0f * std::sin(z / 560.0f + 0.3f) + 58.0f * std::sin(z / 158.0f + 0.6f) + 26.0f * std::sin(z / 73.0f + 2.1f);
}

}  // namespace

float valleyNoise(float x, float y) {
    const float fx = std::floor(x);
    const float fy = std::floor(y);
    const int ix = static_cast<int>(fx);
    const int iy = static_cast<int>(fy);
    const float u = x - fx;
    const float v = y - fy;
    const auto corner = [&](int cx, int cy) {
        const std::uint32_t h = hash(ix + cx, iy + cy);
        const float angle = static_cast<float>(h & 0xFFFFu) * (6.2831853f / 65536.0f);
        return std::cos(angle) * (u - static_cast<float>(cx)) + std::sin(angle) * (v - static_cast<float>(cy));
    };
    const float su = u * u * u * (u * (u * 6.0f - 15.0f) + 10.0f);
    const float sv = v * v * v * (v * (v * 6.0f - 15.0f) + 10.0f);
    return std::clamp(1.55f * mix(mix(corner(0, 0), corner(1, 0), su), mix(corner(0, 1), corner(1, 1), su), sv), -1.0f, 1.0f);
}

float valleyFbm(float x, float y, int octaves) {
    float sum = 0.0f;
    float amplitude = 1.0f;
    float total = 0.0f;
    for (int i = 0; i < octaves; ++i) {
        sum += amplitude * valleyNoise(x, y);
        total += amplitude;
        amplitude *= 0.5f;
        const float turned = 1.62f * x - 1.18f * y + 7.3f;  // girado: sin el dibujo de la rejilla
        y = 1.18f * x + 1.62f * y - 3.1f;
        x = turned;
    }
    return sum / total;
}

float valleyRidges(float x, float y, int octaves) {
    float sum = 0.0f;
    float amplitude = 1.0f;
    float total = 0.0f;
    for (int i = 0; i < octaves; ++i) {
        const float ridge = 1.0f - std::abs(valleyNoise(x, y));
        sum += amplitude * ridge * ridge;
        total += amplitude;
        amplitude *= 0.5f;
        const float turned = 1.62f * x - 1.18f * y + 5.7f;
        y = 1.18f * x + 1.62f * y + 2.9f;
        x = turned;
    }
    return sum / total;
}

Valley::Valley(float half_length) {
    // Algo mas alla del borde: los del final tambien tienen a sus vecinos.
    first_z_ = -half_length - 60.0f;
    const int count = static_cast<int>((half_length + 60.0f) * 2.0f / kStep) + 1;
    nodes_.resize(static_cast<std::size_t>(count));
    float along = 0.0f;
    for (int i = 0; i < count; ++i) {
        const float z = first_z_ + static_cast<float>(i) * kStep;
        Node& node = nodes_[static_cast<std::size_t>(i)];
        node.position = {axis(z), z};
        const float slope = (axis(z + 0.5f) - axis(z - 0.5f));
        const float length = std::sqrt(1.0f + slope * slope);
        node.tangent = {slope / length, 1.0f / length};
        if (i > 0) along += kStep * length;
        node.along = along;
        // Curvatura: hacia donde gira el eje. La orilla de fuera es la otra.
        const float bent = (axis(z + 6.0f) - 2.0f * axis(z) + axis(z - 6.0f)) / 36.0f;
        node.bend = std::clamp(-bent / (length * length * length) * kBendRadius, -1.0f, 1.0f);
    }
    // La poza no empieza de golpe con la curva: va algo por detras de ella.
    std::vector<float> bends(nodes_.size());
    for (int i = 0; i < count; ++i) {
        float sum = 0.0f;
        int total = 0;
        for (int k = -16; k <= 6; ++k) {
            const int at = std::clamp(i + k, 0, count - 1);
            sum += nodes_[static_cast<std::size_t>(at)].bend;
            ++total;
        }
        bends[static_cast<std::size_t>(i)] = sum / static_cast<float>(total);
    }
    for (int i = 0; i < count; ++i) {
        Node& node = nodes_[static_cast<std::size_t>(i)];
        node.bend = bends[static_cast<std::size_t>(i)];
        node.half = 13.5f + 3.5f * valleyNoise(node.along / 140.0f, 3.7f) + 1.2f * valleyNoise(node.along / 31.0f, 9.1f) -
                    1.5f * std::abs(node.bend);
    }
}

float Valley::waterAt(float z) const { return -kFall * z; }

Valley::Node Valley::nodeAt(float along) const {
    const auto next = std::lower_bound(nodes_.begin(), nodes_.end(), along, [](const Node& n, float a) { return n.along < a; });
    if (next == nodes_.begin()) return nodes_.front();
    if (next == nodes_.end()) return nodes_.back();
    const Node& b = *next;
    const Node& a = *(next - 1);
    const float t = (along - a.along) / std::max(b.along - a.along, 1e-3f);
    Node out = a;
    out.position = {mix(a.position.x, b.position.x, t), mix(a.position.y, b.position.y, t)};
    out.along = along;
    out.bend = mix(a.bend, b.bend, t);
    out.half = mix(a.half, b.half, t);
    return out;
}

Vec2 Valley::place(float along, float side) const {
    const Node n = nodeAt(along);
    return {n.position.x + n.tangent.y * side, n.position.y - n.tangent.x * side};
}

ValleyPoint Valley::at(float x, float z) const {
    // El punto del eje mas cercano: primero a saltos y luego de uno en uno.
    const int count = static_cast<int>(nodes_.size());
    const int home = std::clamp(static_cast<int>((z - first_z_) / kStep), 0, count - 1);
    const float across = std::abs(x - nodes_[static_cast<std::size_t>(home)].position.x);
    const int reach = std::min(8 + static_cast<int>(across / kStep), 220);
    const auto distance = [&](int i) {
        const Vec2& p = nodes_[static_cast<std::size_t>(i)].position;
        return (x - p.x) * (x - p.x) + (z - p.y) * (z - p.y);
    };
    int best = home;
    float nearest = distance(home);
    for (int i = std::max(home - reach, 0); i <= std::min(home + reach, count - 1); i += 6) {
        const float d = distance(i);
        if (d < nearest) {
            nearest = d;
            best = i;
        }
    }
    const int middle = best;
    for (int i = std::max(middle - 6, 0); i <= std::min(middle + 6, count - 1); ++i) {
        const float d = distance(i);
        if (d < nearest) {
            nearest = d;
            best = i;
        }
    }
    const Node& n = nodes_[static_cast<std::size_t>(best)];

    ValleyPoint p;
    const float dx = x - n.position.x;
    const float dz = z - n.position.y;
    const float forward = dx * n.tangent.x + dz * n.tangent.y;  // entre dos puntos del eje
    p.along = n.along + forward;
    p.side = dx * n.tangent.y - dz * n.tangent.x;
    // Lejos del eje, la distancia de verdad (en lo de dentro de una curva se cruzan).
    p.side = std::copysign(std::max(std::abs(p.side), std::sqrt(std::max(nearest, 0.0f)) - kStep), p.side);
    p.water = waterAt(z);
    p.edge = std::abs(p.side) - n.half;
    p.outer = 0.5f + 0.5f * n.bend * (p.side >= 0.0f ? 1.0f : -1.0f);
    // Lejos del rio el punto mas cercano del eje salta de una curva a otra: alli
    // manda el de su misma Z, que no salta.
    const float far = smooth(30.0f, 150.0f, p.edge);
    const Node& same = nodes_[static_cast<std::size_t>(home)];
    const float along = mix(p.along, same.along, far);
    const float hand = (far < 0.5f ? p.side >= 0.0f : x >= same.position.x) ? 40.0f : -40.0f;  // cada orilla, con su ruido
    const float curve = std::abs(n.bend);

    if (p.edge < 0.0f) {
        // --- El cauce: poza por fuera de la curva, playa por dentro, rapido en las rectas ---
        const float deep = mix(0.75f, 3.1f, smooth(0.12f, 0.7f, curve)) + 0.3f * valleyNoise(p.along / 60.0f, 21.0f);
        const float u = p.side / n.half;
        const float middle_u = 0.52f * n.bend;
        const bool toward_outer = (u > middle_u) == (n.bend >= 0.0f);
        const float q = u > middle_u ? (u - middle_u) / (1.0f - middle_u) : (middle_u - u) / (1.0f + middle_u);
        const float shape = mix(1.7f, toward_outer ? 3.0f : 1.25f, smooth(0.1f, 0.6f, curve));
        float bed = -deep * (1.0f - std::pow(std::clamp(q, 0.0f, 1.0f), shape));
        // Bancos de grava y hoyos, mas en los rapidos.
        bed += (0.13f + 0.12f * (1.0f - curve)) * valleyFbm(x / 6.5f, z / 9.0f, 3) * smooth(0.0f, -2.0f, p.edge);
        p.ground = p.water + bed;
        return p;
    }

    // --- Las orillas ---
    const float cut = smooth(0.55f, 0.85f, p.outer);  // el talud que se come el rio
    const float bar = smooth(0.45f, 0.18f, p.outer);  // la playa de dentro
    const float steep = 1.55f * (1.0f - std::exp(-p.edge / 1.5f));
    const float gentle = 1.05f * (1.0f - std::exp(-p.edge / 12.0f));
    const float plain = 1.15f * (1.0f - std::exp(-p.edge / 4.2f));
    float ground = mix(mix(plain, gentle, bar), steep, cut);

    // --- La vega ---
    const float near_bank = 1.0f - far;
    p.plain = (11.0f + 30.0f * (0.5f + 0.5f * valleyNoise(along / 190.0f, hand))) * mix(1.0f, 0.42f, cut * near_bank) +
              9.0f * bar * near_bank;
    const float inland = smooth(1.0f, 14.0f, p.edge);
    ground += 0.016f * std::min(p.edge, 60.0f) * inland + 0.34f * valleyFbm(x / 17.0f, z / 17.0f, 4) * inland;

    // --- Las laderas ---
    const float up = p.edge - p.plain;
    if (up > 0.0f) {
        // Las vaguadas que bajan al rio, cada doscientos metros o asi, algo torcidas.
        const float bent = along + 55.0f * valleyNoise(p.edge / 140.0f, hand + along / 400.0f) + 0.22f * p.edge;
        const float creek = 1.0f - std::abs(valleyNoise(bent / 128.0f, hand * 2.3f));
        const float gully = smooth(0.62f, 1.0f, creek) * smooth(4.0f, 70.0f, up);
        const float ridge = (185.0f + 85.0f * valleyNoise(along / 330.0f, hand * 1.7f)) * (1.0f - 0.50f * gully);
        const float pitch = (0.66f + 0.15f * valleyNoise(along / 165.0f, hand * 0.6f)) * (1.0f - 0.42f * gully);
        const float run = up * up / (up + 13.0f);  // el pie de la ladera, redondeado
        float rise = ridge * (1.0f - std::exp(-pitch * run / ridge));
        rise += std::min(rise * 0.22f, 26.0f) * valleyFbm(x / 150.0f, z / 150.0f, 4);
        rise += 105.0f * smooth(220.0f, 720.0f, p.edge) * (0.30f + valleyFbm(x / 480.0f + 3.0f, z / 480.0f, 4));  // los montes de detras
        ground += std::max(rise, 0.0f);
    }
    p.ground = p.water + ground;
    return p;
}

}  // namespace cramion::editor::templates
