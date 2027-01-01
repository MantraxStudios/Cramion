#include "BlockLod.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <tuple>
#include <unordered_map>

namespace cramion::asset {
namespace {

// Mas celdas que estas no compensan (y un edificio de medidas cualquiera con un
// paso minusculo no es "de bloques").
constexpr std::size_t kMaxCells = 6'000'000;
constexpr std::size_t kMaxFaces = 1'500'000;
// Lo que puede separarse un vertice de la rejilla, en bloques.
constexpr float kOffGrid = 0.02f;

// Los otros dos ejes de una cara.
constexpr int kAcross[3][2] = {{1, 2}, {0, 2}, {0, 1}};

const float* axes(const core::Vec3& v) { return &v.x; }

std::uint32_t scramble(std::uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

std::uint32_t cellHash(int x, int y, int z, int side) {
    return scramble(static_cast<std::uint32_t>(x) * 73856093u ^ static_cast<std::uint32_t>(y) * 19349663u ^
                    static_cast<std::uint32_t>(z) * 83492791u ^ static_cast<std::uint32_t>(side + 1) * 2654435761u);
}

// El paso de la rejilla: el menor salto entre coordenadas distintas que vale
// para todas (o una fraccion suya). 0 = no hay.
float latticeStep(std::array<std::vector<float>, 3>& values, const float* origin) {
    float gap = std::numeric_limits<float>::max();
    float extent = 0.0f;
    for (std::vector<float>& v : values) {
        std::sort(v.begin(), v.end());
        v.erase(std::unique(v.begin(), v.end()), v.end());
        if (!v.empty()) extent = std::max(extent, v.back() - v.front());
    }
    if (extent <= 0.0f) return 0.0f;
    const float same = extent * 1e-4f;  // el mismo plano con error de redondeo
    for (const std::vector<float>& v : values) {
        for (std::size_t i = 1; i < v.size(); ++i) {
            const float d = v[i] - v[i - 1];
            if (d > same) gap = std::min(gap, d);
        }
    }
    if (gap == std::numeric_limits<float>::max()) return 0.0f;
    for (const float part : {1.0f, 2.0f, 3.0f, 4.0f}) {
        const float guess = gap / part;
        // El salto menor lleva el error de dos vertices: se afina con todos.
        double sum = 0.0;
        double weight = 0.0;
        for (int a = 0; a < 3; ++a) {
            for (const float v : values[static_cast<std::size_t>(a)]) {
                const double n = std::round(static_cast<double>(v - origin[a]) / guess);
                sum += n * static_cast<double>(v - origin[a]);
                weight += n * n;
            }
        }
        const float step = weight > 0.0 ? static_cast<float>(sum / weight) : guess;
        bool fits = step > 0.0f;
        for (int a = 0; a < 3 && fits; ++a) {
            for (const float v : values[static_cast<std::size_t>(a)]) {
                const float q = (v - origin[a]) / step;
                if (std::abs(q - std::round(q)) > kOffGrid) {
                    fits = false;
                    break;
                }
            }
        }
        if (fits) return step;
    }
    return 0.0f;
}

}  // namespace

bool BlockLod::build(const ModelData& model, const std::vector<bool>& usable) {
    model_ = &model;
    charts_.clear();
    faces_.clear();
    solid_.clear();
    source_triangles_ = 0;
    const std::vector<SkinnedVertex>& vertices = model.vertices.get();
    const std::vector<std::uint32_t>& indices = model.indices.get();
    const bool with_colors = model.vertex_colors.size() == vertices.size() && !vertices.empty();

    // 1. Triangulos planos en un eje, con la normal en ese eje.
    struct Triangle {
        std::uint32_t v[3];
        std::uint32_t material;
        std::uint8_t side;
        bool flip;
    };
    std::vector<Triangle> triangles;
    std::array<std::vector<float>, 3> values;
    float low[3] = {1e30f, 1e30f, 1e30f};
    for (const SubMesh& submesh : model.submeshes) {
        if (submesh.material >= usable.size() || !usable[submesh.material]) continue;
        if (static_cast<std::size_t>(submesh.first_index) + submesh.index_count > indices.size()) return false;
        for (std::uint32_t i = 0; i + 2 < submesh.index_count; i += 3) {
            Triangle t{};
            for (int k = 0; k < 3; ++k) {
                t.v[k] = indices[submesh.first_index + i + static_cast<std::uint32_t>(k)];
                if (t.v[k] >= vertices.size()) return false;
            }
            const core::Vec3& a = vertices[t.v[0]].position;
            const core::Vec3& b = vertices[t.v[1]].position;
            const core::Vec3& c = vertices[t.v[2]].position;
            const core::Vec3 n = core::cross(b - a, c - a);
            const float big = std::max({std::abs(n.x), std::abs(n.y), std::abs(n.z)});
            if (!(big > 0.0f)) continue;  // degenerado: no se ve
            int axis = -1;
            for (int k = 0; k < 3; ++k) {
                if (std::abs(axes(n)[k]) > big * 0.9999f) axis = k;
            }
            const float other = std::abs(n.x) + std::abs(n.y) + std::abs(n.z) - big;
            if (axis < 0 || other > big * 1e-3f) return false;
            const float facing = axes(vertices[t.v[0]].normal)[axis];
            if (std::abs(facing) < 0.99f) return false;
            t.material = submesh.material;
            t.side = static_cast<std::uint8_t>(axis * 2 + (facing > 0.0f ? 1 : 0));
            t.flip = (axes(n)[axis] > 0.0f) != (facing > 0.0f);
            triangles.push_back(t);
            for (const std::uint32_t v : t.v) {
                for (int k = 0; k < 3; ++k) {
                    const float p = axes(vertices[v].position)[k];
                    low[k] = std::min(low[k], p);
                    values[static_cast<std::size_t>(k)].push_back(p);
                }
            }
        }
    }
    if (triangles.empty()) return false;

    // 2. La rejilla.
    std::copy(std::begin(low), std::end(low), std::begin(origin_));
    step_ = latticeStep(values, origin_);
    if (step_ <= 0.0f) return false;
    for (int k = 0; k < 3; ++k) {
        const std::vector<float>& v = values[static_cast<std::size_t>(k)];
        const float span = (v.back() - origin_[k]) / step_;
        if (span > 30000.0f) return false;
        size_[k] = std::max(static_cast<int>(std::lround(span)), 1);
    }
    const auto grid = [&](std::uint32_t v, int axis) {
        return static_cast<int>(std::lround((axes(vertices[v].position)[axis] - origin_[axis]) / step_));
    };
    // Un suelo sin nada debajo (el fondo del mar de un terreno) tiene su bloque
    // fuera de la caja de la malla: una capa mas por ese lado.
    bool before[3] = {false, false, false}, after[3] = {false, false, false};
    for (const Triangle& t : triangles) {
        const int axis = t.side / 2, plane = grid(t.v[0], axis);
        before[axis] = before[axis] || ((t.side & 1) != 0 && plane == 0);
        after[axis] = after[axis] || ((t.side & 1) == 0 && plane == size_[axis]);
    }
    std::size_t cells = 1;
    for (int k = 0; k < 3; ++k) {
        if (before[k]) origin_[k] -= step_;
        size_[k] += (before[k] ? 1 : 0) + (after[k] ? 1 : 0);
        cells *= static_cast<std::size_t>(size_[k]);
        if (cells > kMaxCells) return false;
    }

    // 3. Trozos: los triangulos que comparten arista (por indice), en el mismo
    // plano y con la misma proyeccion de la textura.
    std::vector<std::uint32_t> chart_of(triangles.size());
    {
        std::vector<std::uint32_t> parent(triangles.size());
        for (std::size_t i = 0; i < parent.size(); ++i) parent[i] = static_cast<std::uint32_t>(i);
        const auto find = [&](std::uint32_t i) {
            while (parent[i] != i) {
                parent[i] = parent[parent[i]];
                i = parent[i];
            }
            return i;
        };
        // La UV que da a un punto la proyeccion de un triangulo.
        const auto project = [&](const Triangle& t, const core::Vec3& p) {
            const int* in = kAcross[t.side / 2];
            const SkinnedVertex& a = vertices[t.v[0]];
            const SkinnedVertex& b = vertices[t.v[1]];
            const SkinnedVertex& c = vertices[t.v[2]];
            const float bx = axes(b.position)[in[0]] - axes(a.position)[in[0]];
            const float by = axes(b.position)[in[1]] - axes(a.position)[in[1]];
            const float cx = axes(c.position)[in[0]] - axes(a.position)[in[0]];
            const float cy = axes(c.position)[in[1]] - axes(a.position)[in[1]];
            const float px = axes(p)[in[0]] - axes(a.position)[in[0]];
            const float py = axes(p)[in[1]] - axes(a.position)[in[1]];
            const float area = bx * cy - by * cx;
            const float s = (px * cy - py * cx) / area;
            const float r = (bx * py - by * px) / area;
            return core::Vec2{a.uv.x + s * (b.uv.x - a.uv.x) + r * (c.uv.x - a.uv.x),
                              a.uv.y + s * (b.uv.y - a.uv.y) + r * (c.uv.y - a.uv.y)};
        };
        const auto color = [&](const Triangle& t, int k) { return with_colors ? model.vertex_colors.get()[t.v[k]] : 0u; };
        const auto plain = [&](const Triangle& t) { return color(t, 0) == color(t, 1) && color(t, 0) == color(t, 2); };
        std::unordered_map<std::uint64_t, std::uint32_t> edges;
        edges.reserve(triangles.size() * 2);
        for (std::size_t i = 0; i < triangles.size(); ++i) {
            const Triangle& t = triangles[i];
            for (int k = 0; k < 3; ++k) {
                const std::uint32_t a = t.v[k];
                const std::uint32_t b = t.v[(k + 1) % 3];
                const std::uint64_t key = (static_cast<std::uint64_t>(std::min(a, b)) << 32) | std::max(a, b);
                const auto [it, inserted] = edges.try_emplace(key, static_cast<std::uint32_t>(i));
                if (inserted) continue;
                const Triangle& o = triangles[it->second];
                if (o.side != t.side || o.material != t.material || o.flip != t.flip || !plain(o) || !plain(t) ||
                    color(o, 0) != color(t, 0)) {
                    continue;
                }
                const SkinnedVertex& apex = vertices[t.v[(k + 2) % 3]];
                const core::Vec2 uv = project(o, apex.position);
                if (std::abs(uv.x - apex.uv.x) > 1e-4f || std::abs(uv.y - apex.uv.y) > 1e-4f) continue;
                parent[find(static_cast<std::uint32_t>(i))] = find(it->second);
            }
        }
        std::vector<std::uint32_t> name(triangles.size(), ~0u);
        for (std::size_t i = 0; i < triangles.size(); ++i) {
            const Triangle& t = triangles[i];
            const std::uint32_t root = find(static_cast<std::uint32_t>(i));
            const int axis = t.side / 2;
            if (name[root] == ~0u) {
                name[root] = static_cast<std::uint32_t>(charts_.size());
                Chart c{};
                std::copy(std::begin(t.v), std::end(t.v), std::begin(c.vertex));
                c.material = t.material;
                c.side = t.side;
                c.flip = t.flip;
                c.plane = grid(t.v[0], axis);
                c.low[0] = c.low[1] = std::numeric_limits<int>::max();
                c.high[0] = c.high[1] = std::numeric_limits<int>::min();
                charts_.push_back(c);
            }
            chart_of[i] = name[root];
            Chart& c = charts_[name[root]];
            for (const std::uint32_t v : t.v) {
                for (int a = 0; a < 2; ++a) {
                    const int g = grid(v, kAcross[axis][a]);
                    c.low[a] = std::min(c.low[a], g);
                    c.high[a] = std::max(c.high[a], g);
                }
            }
        }
    }

    // 4. Las caras de cada bloque (los centros que caen en cada triangulo; en la
    // diagonal de un rectangulo, en los dos: da igual repetirla) y, en cada
    // celda, por que lados esta al aire.
    std::vector<std::uint8_t> open(cells, 0);
    for (std::size_t i = 0; i < triangles.size(); ++i) {
        const Triangle& t = triangles[i];
        const int axis = t.side / 2;
        const int* in = kAcross[axis];
        const int plane = grid(t.v[0], axis);
        // La celda solida esta detras de la cara.
        const int behind = (t.side & 1) != 0 ? plane - 1 : plane;
        if (behind < 0 || behind >= size_[axis]) continue;
        int p[3][2];
        for (int k = 0; k < 3; ++k) {
            for (int a = 0; a < 2; ++a) p[k][a] = grid(t.v[k], in[a]);
        }
        const int x0 = std::min({p[0][0], p[1][0], p[2][0]}), x1 = std::max({p[0][0], p[1][0], p[2][0]});
        const int y0 = std::min({p[0][1], p[1][1], p[2][1]}), y1 = std::max({p[0][1], p[1][1], p[2][1]});
        // Con las coordenadas por dos los centros tambien son enteros.
        const auto edge = [&](int a, int b, long long x, long long y) {
            return (2ll * p[b][0] - 2ll * p[a][0]) * (y - 2ll * p[a][1]) -
                   (2ll * p[b][1] - 2ll * p[a][1]) * (x - 2ll * p[a][0]);
        };
        for (int y = y0; y < y1; ++y) {
            for (int x = x0; x < x1; ++x) {
                const long long e0 = edge(0, 1, 2ll * x + 1, 2ll * y + 1);
                const long long e1 = edge(1, 2, 2ll * x + 1, 2ll * y + 1);
                const long long e2 = edge(2, 0, 2ll * x + 1, 2ll * y + 1);
                if (!((e0 >= 0 && e1 >= 0 && e2 >= 0) || (e0 <= 0 && e1 <= 0 && e2 <= 0))) continue;
                int cell[3];
                cell[axis] = behind;
                cell[in[0]] = x;
                cell[in[1]] = y;
                open[index(cell[0], cell[1], cell[2])] |= static_cast<std::uint8_t>(1u << t.side);
                Face f{};
                for (int k = 0; k < 3; ++k) f.cell[k] = static_cast<std::int16_t>(cell[k]);
                f.side = t.side;
                f.chart = chart_of[i];
                faces_.push_back(f);
                if (faces_.size() > kMaxFaces) return false;
            }
        }
    }

    // 5. Lo de dentro: entre una cara que entra y la que sale, en los tres ejes.
    // Una malla sin cerrar (sin la tapa de abajo, con un material aparte) deja
    // algun eje a medias: manda lo que digan dos de los tres.
    std::vector<std::uint8_t> votes(cells, 0);
    for (int axis = 0; axis < 3; ++axis) {
        const int* in = kAcross[axis];
        const auto enter = static_cast<std::uint8_t>(1u << (axis * 2));
        const auto leave = static_cast<std::uint8_t>(1u << (axis * 2 + 1));
        for (int b = 0; b < size_[in[1]]; ++b) {
            for (int a = 0; a < size_[in[0]]; ++a) {
                int from = -1;
                for (int s = 0; s < size_[axis]; ++s) {
                    int cell[3];
                    cell[axis] = s;
                    cell[in[0]] = a;
                    cell[in[1]] = b;
                    const std::uint8_t flags = open[index(cell[0], cell[1], cell[2])];
                    if ((flags & enter) != 0) from = s;
                    if ((flags & leave) == 0) continue;
                    for (int k = from; from >= 0 && k <= s; ++k) {
                        cell[axis] = k;
                        ++votes[index(cell[0], cell[1], cell[2])];
                    }
                    from = -1;
                }
            }
        }
    }
    std::array<std::vector<std::uint8_t>, 3> shade;
    for (int axis = 0; axis < 3; ++axis) {
        shade[static_cast<std::size_t>(axis)].assign(static_cast<std::size_t>(size_[kAcross[axis][0]]) *
                                                         static_cast<std::size_t>(size_[kAcross[axis][1]]),
                                                     0);
    }
    silhouette_ = 0;
    for (int z = 0; z < size_[2]; ++z) {
        for (int y = 0; y < size_[1]; ++y) {
            for (int x = 0; x < size_[0]; ++x) {
                const std::size_t i = index(x, y, z);
                if (open[i] == 0 && votes[i] < 2) continue;
                Cell c{};
                c.at[0] = static_cast<std::int16_t>(x);
                c.at[1] = static_cast<std::int16_t>(y);
                c.at[2] = static_cast<std::int16_t>(z);
                solid_.push_back(c);
                for (int axis = 0; axis < 3; ++axis) {
                    std::uint8_t& s = shade[static_cast<std::size_t>(axis)]
                                           [static_cast<std::size_t>(c.at[kAcross[axis][1]]) *
                                                static_cast<std::size_t>(size_[kAcross[axis][0]]) +
                                            static_cast<std::size_t>(c.at[kAcross[axis][0]])];
                    silhouette_ += s == 0 ? 1 : 0;
                    s = 1;
                }
            }
        }
    }
    source_triangles_ = triangles.size();
    return !faces_.empty() && !solid_.empty();
}

BlockLod::Level BlockLod::level(int k) const {
    Level out;
    if (k < 2 || faces_.empty()) return out;
    const std::vector<SkinnedVertex>& vertices = model_->vertices.get();

    // Un cubo grande: los bloques que tiene y la caja justa que los encierra (un
    // tronco de un bloque sigue midiendo un bloque, no `k`).
    struct Cube {
        std::int16_t low[3] = {32767, 32767, 32767};
        std::int16_t high[3] = {-1, -1, -1};  // exclusiva
        std::uint32_t count = 0;
        bool drawn = false;
    };
    struct Trial {
        int shift[3] = {0, 0, 0};
        int size[3] = {0, 0, 0};
        std::vector<Cube> cubes;
        std::size_t score = ~std::size_t{0};
    };
    const auto at = [](const Trial& t, int x, int y, int z) {
        return (static_cast<std::size_t>(z) * static_cast<std::size_t>(t.size[1]) + static_cast<std::size_t>(y)) *
                   static_cast<std::size_t>(t.size[0]) +
               static_cast<std::size_t>(x);
    };

    std::array<std::vector<std::uint8_t>, 3> shade;
    std::vector<std::uint32_t> order;
    Trial best;
    // (con muchisimos bloques, sin buscar el encaje: la carga no espera)
    const int corners = solid_.size() > 400'000 ? 1 : 8;
    for (int corner = 0; corner < corners; ++corner) {
        Trial t;
        std::size_t total = 1;
        for (int a = 0; a < 3; ++a) {
            t.shift[a] = ((corner >> a) & 1) != 0 ? k / 2 : 0;
            t.size[a] = (size_[a] + t.shift[a] + k - 1) / k;
            total *= static_cast<std::size_t>(t.size[a]);
        }
        t.cubes.assign(total, Cube{});
        for (const Cell& c : solid_) {
            Cube& cube = t.cubes[at(t, (c.at[0] + t.shift[0]) / k, (c.at[1] + t.shift[1]) / k, (c.at[2] + t.shift[2]) / k)];
            for (int a = 0; a < 3; ++a) {
                cube.low[a] = std::min(cube.low[a], c.at[a]);
                cube.high[a] = std::max<std::int16_t>(cube.high[a], static_cast<std::int16_t>(c.at[a] + 1));
            }
            ++cube.count;
        }

        // Los mas llenos primero, hasta tapar lo mismo que el modelo en los tres
        // ejes: de lejos ocupa lo mismo en pantalla. Sin el tope las copas
        // engordaban (un cubo con dos hojas sueltas tapa ocho).
        order.clear();
        for (std::uint32_t i = 0; i < t.cubes.size(); ++i) {
            if (t.cubes[i].count > 0) order.push_back(i);
        }
        std::sort(order.begin(), order.end(), [&](std::uint32_t a, std::uint32_t b) {
            if (t.cubes[a].count != t.cubes[b].count) return t.cubes[a].count > t.cubes[b].count;
            const std::uint32_t ha = scramble(a), hb = scramble(b);
            return ha != hb ? ha < hb : a < b;
        });
        for (int axis = 0; axis < 3; ++axis) {
            shade[static_cast<std::size_t>(axis)].assign(static_cast<std::size_t>(size_[kAcross[axis][0]]) *
                                                             static_cast<std::size_t>(size_[kAcross[axis][1]]),
                                                         0);
        }
        std::size_t covered = 0;
        for (const std::uint32_t i : order) {
            if (covered >= silhouette_) break;
            Cube& cube = t.cubes[i];
            cube.drawn = true;
            for (int axis = 0; axis < 3; ++axis) {
                const int a = kAcross[axis][0], b = kAcross[axis][1];
                std::vector<std::uint8_t>& s = shade[static_cast<std::size_t>(axis)];
                for (int y = cube.low[b]; y < cube.high[b]; ++y) {
                    std::uint8_t* row = &s[static_cast<std::size_t>(y) * static_cast<std::size_t>(size_[a])];
                    for (int x = cube.low[a]; x < cube.high[a]; ++x) {
                        covered += row[x] == 0 ? 1 : 0;
                        row[x] = 1;
                    }
                }
            }
        }

        // Lo fino y largo (el tronco, un poste, la punta de una rama) tiene poco
        // en cada cubo y se iria lo primero. Lo que queda a mas de un cubo de
        // todo lo dibujado vuelve, con lo que lo une al resto.
        const auto around = [&](std::uint32_t i, auto&& test) {
            const int x = static_cast<int>(i % static_cast<std::uint32_t>(t.size[0]));
            const int y = static_cast<int>(i / static_cast<std::uint32_t>(t.size[0]) % static_cast<std::uint32_t>(t.size[1]));
            const int z = static_cast<int>(i / static_cast<std::uint32_t>(t.size[0]) / static_cast<std::uint32_t>(t.size[1]));
            for (int dz = -1; dz <= 1; ++dz) {
                for (int dy = -1; dy <= 1; ++dy) {
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int nx = x + dx, ny = y + dy, nz = z + dz;
                        if (nx < 0 || ny < 0 || nz < 0 || nx >= t.size[0] || ny >= t.size[1] || nz >= t.size[2]) continue;
                        if (test(static_cast<std::uint32_t>(at(t, nx, ny, nz)))) return true;
                    }
                }
            }
            return false;
        };
        std::vector<std::uint32_t> lost;
        for (const std::uint32_t i : order) {
            if (!t.cubes[i].drawn && !around(i, [&](std::uint32_t n) { return t.cubes[n].drawn; })) lost.push_back(i);
        }
        std::vector<std::uint32_t> joined;
        for (const std::uint32_t i : lost) {
            around(i, [&](std::uint32_t n) {
                if (t.cubes[n].count > 0 && !t.cubes[n].drawn) joined.push_back(n);
                return false;
            });
        }
        for (const std::uint32_t i : joined) t.cubes[i].drawn = true;

        // Y lo macizo que sobresale de lo dibujado mas que el error del nivel: el
        // pie de un tronco, una chimenea. Estaba al lado de un cubo dibujado, no
        // volvia, y de lejos el arbol flotaba un cubo entero sobre el suelo. Las
        // hojas sueltas no: engordarian la copa.
        std::vector<std::uint32_t> sticking;
        for (const std::uint32_t i : order) {
            const Cube& c = t.cubes[i];
            if (c.drawn) continue;
            std::size_t box = 1;
            for (int a = 0; a < 3; ++a) box *= static_cast<std::size_t>(c.high[a] - c.low[a]);
            if (static_cast<std::size_t>(c.count) * 2 < box) continue;
            const bool near = around(i, [&](std::uint32_t n) {
                const Cube& d = t.cubes[n];
                if (!d.drawn) return false;
                int out_by = 0;
                for (int a = 0; a < 3; ++a) out_by = std::max({out_by, d.low[a] - c.low[a], c.high[a] - d.high[a]});
                return out_by * 2 <= k;
            });
            if (!near) sticking.push_back(i);
        }
        for (const std::uint32_t i : sticking) t.cubes[i].drawn = true;

        // Entre las ocho formas de encajar los cubos, la que menos se aparta:
        // los bloques que sobran mas los que faltan.
        std::size_t score = 0;
        for (const std::uint32_t i : order) {
            const Cube& c = t.cubes[i];
            const auto box = static_cast<std::size_t>(c.high[0] - c.low[0]) * static_cast<std::size_t>(c.high[1] - c.low[1]) *
                             static_cast<std::size_t>(c.high[2] - c.low[2]);
            score += c.drawn ? box - c.count : c.count;
        }
        t.score = score;
        if (best.score == ~std::size_t{0} || t.score < best.score) best = std::move(t);
    }

    // De que trozo es cada cara grande: uno de los suyos al azar (siempre el
    // mismo), asi que cada color sale tanto como en el modelo.
    struct Pick {
        std::uint32_t hash = ~0u;
        std::uint32_t chart = ~0u;
    };
    std::vector<std::uint32_t> slot(best.cubes.size(), ~0u);
    std::uint32_t slots = 0;
    for (std::size_t i = 0; i < best.cubes.size(); ++i) {
        if (best.cubes[i].count > 0) slot[i] = slots++;
    }
    std::vector<Pick> picks(static_cast<std::size_t>(slots) * 6);
    for (const Face& f : faces_) {
        const std::size_t cube = at(best, (f.cell[0] + best.shift[0]) / k, (f.cell[1] + best.shift[1]) / k,
                                    (f.cell[2] + best.shift[2]) / k);
        Pick& p = picks[static_cast<std::size_t>(slot[cube]) * 6 + f.side];
        const std::uint32_t h = cellHash(f.cell[0], f.cell[1], f.cell[2], f.side) & 0x7fffffffu;
        if (h < p.hash) p = Pick{h, f.chart};
    }

    // Las caras, y las que siguen en el mismo plano con el mismo trozo juntas.
    struct Rect {
        std::uint8_t side;
        int plane;
        std::uint32_t chart;
        int low[2];
        int high[2];
    };
    std::vector<Rect> rects;
    for (int z = 0; z < best.size[2]; ++z) {
        for (int y = 0; y < best.size[1]; ++y) {
            for (int x = 0; x < best.size[0]; ++x) {
                const std::size_t i = at(best, x, y, z);
                const Cube& c = best.cubes[i];
                if (!c.drawn) continue;
                const int here[3] = {x, y, z};
                for (int side = 0; side < 6; ++side) {
                    const int axis = side / 2;
                    const bool up = (side & 1) != 0;
                    const int* in = kAcross[axis];
                    int next[3] = {x, y, z};
                    next[axis] += up ? 1 : -1;
                    const Cube* other = nullptr;
                    if (next[axis] >= 0 && next[axis] < best.size[axis]) {
                        other = &best.cubes[at(best, next[0], next[1], next[2])];
                    }
                    if (other != nullptr && other->drawn) {
                        const int border = (here[axis] + (up ? 1 : 0)) * k - best.shift[axis];
                        const bool touching = up ? c.high[axis] == border && other->low[axis] == border
                                                 : c.low[axis] == border && other->high[axis] == border;
                        if (touching && other->low[in[0]] <= c.low[in[0]] && other->high[in[0]] >= c.high[in[0]] &&
                            other->low[in[1]] <= c.low[in[1]] && other->high[in[1]] >= c.high[in[1]]) {
                            continue;  // tapada por el cubo de al lado
                        }
                    }
                    // Sin ninguna cara del modelo hacia ese lado, en el modelo
                    // tampoco se ve nada desde ahi (el suelo de un edificio).
                    std::uint32_t chart = picks[static_cast<std::size_t>(slot[i]) * 6 + static_cast<std::size_t>(side)].chart;
                    if (chart == ~0u && other != nullptr && !other->drawn && other->count > 0) {
                        chart = picks[static_cast<std::size_t>(slot[static_cast<std::size_t>(other - best.cubes.data())]) * 6 +
                                      static_cast<std::size_t>(side)]
                                    .chart;
                    }
                    if (chart == ~0u) continue;
                    rects.push_back(Rect{static_cast<std::uint8_t>(side),
                                         up ? c.high[axis] : c.low[axis],
                                         chart,
                                         {c.low[in[0]], c.low[in[1]]},
                                         {c.high[in[0]], c.high[in[1]]}});
                }
            }
        }
    }
    for (int pass = 0; pass < 2; ++pass) {
        const int along = pass, fixed = 1 - pass;
        std::sort(rects.begin(), rects.end(), [&](const Rect& a, const Rect& b) {
            return std::tie(a.side, a.plane, a.chart, a.low[fixed], a.high[fixed], a.low[along]) <
                   std::tie(b.side, b.plane, b.chart, b.low[fixed], b.high[fixed], b.low[along]);
        });
        std::size_t kept = 0;
        for (const Rect& r : rects) {
            if (kept > 0) {
                Rect& last = rects[kept - 1];
                if (last.side == r.side && last.plane == r.plane && last.chart == r.chart &&
                    last.low[fixed] == r.low[fixed] && last.high[fixed] == r.high[fixed] && last.high[along] == r.low[along]) {
                    last.high[along] = r.high[along];
                    continue;
                }
            }
            rects[kept++] = r;
        }
        rects.resize(kept);
    }

    const bool with_colors = model_->vertex_colors.size() == vertices.size() && !vertices.empty();
    out.vertices.reserve(rects.size() * 4);
    std::unordered_map<std::uint32_t, std::size_t> part_of;
    for (const Rect& r : rects) {
        const Chart& chart = charts_[r.chart];
        const int axis = r.side / 2;
        const int* in = kAcross[axis];
        const SkinnedVertex& a = vertices[chart.vertex[0]];
        const SkinnedVertex& b = vertices[chart.vertex[1]];
        const SkinnedVertex& c = vertices[chart.vertex[2]];
        const float bx = axes(b.position)[in[0]] - axes(a.position)[in[0]];
        const float by = axes(b.position)[in[1]] - axes(a.position)[in[1]];
        const float cx = axes(c.position)[in[0]] - axes(a.position)[in[0]];
        const float cy = axes(c.position)[in[1]] - axes(a.position)[in[1]];
        const float area = bx * cy - by * cx;
        // La UV, con la proyeccion del trozo y sin salirse de el (al lado, en el
        // atlas, hay otra cosa).
        const auto uv = [&](int x, int y) {
            const float px = origin_[in[0]] + step_ * static_cast<float>(std::clamp(x, chart.low[0], chart.high[0])) -
                             axes(a.position)[in[0]];
            const float py = origin_[in[1]] + step_ * static_cast<float>(std::clamp(y, chart.low[1], chart.high[1])) -
                             axes(a.position)[in[1]];
            const float s = (px * cy - py * cx) / area;
            const float t = (bx * py - by * px) / area;
            return core::Vec2{a.uv.x + s * (b.uv.x - a.uv.x) + t * (c.uv.x - a.uv.x),
                              a.uv.y + s * (b.uv.y - a.uv.y) + t * (c.uv.y - a.uv.y)};
        };
        // Una cara fuera de su trozo (viene del cubo de al lado): el rectangulo
        // se queda sin ancho al recortarlo; el trozo entero.
        int from[2], to[2];
        for (int i = 0; i < 2; ++i) {
            from[i] = std::clamp(r.low[i], chart.low[i], chart.high[i]);
            to[i] = std::clamp(r.high[i], chart.low[i], chart.high[i]);
            if (from[i] == to[i]) {
                from[i] = chart.low[i];
                to[i] = chart.high[i];
            }
        }
        const auto base = static_cast<std::uint32_t>(out.vertices.size());
        for (int i = 0; i < 4; ++i) {
            const int x = (i & 1) != 0 ? 1 : 0, y = (i & 2) != 0 ? 1 : 0;
            SkinnedVertex v = a;
            float* p = &v.position.x;
            p[axis] = origin_[axis] + step_ * static_cast<float>(r.plane);
            p[in[0]] = origin_[in[0]] + step_ * static_cast<float>(x != 0 ? r.high[0] : r.low[0]);
            p[in[1]] = origin_[in[1]] + step_ * static_cast<float>(y != 0 ? r.high[1] : r.low[1]);
            v.uv = uv(x != 0 ? to[0] : from[0], y != 0 ? to[1] : from[1]);
            out.vertices.push_back(v);
            if (with_colors) out.colors.push_back(model_->vertex_colors.get()[chart.vertex[0]]);
        }
        const auto [it, inserted] = part_of.try_emplace(chart.material, out.parts.size());
        if (inserted) out.parts.push_back(Part{chart.material, {}});
        std::vector<std::uint32_t>& indices = out.parts[it->second].indices;
        // (0,1,3) va de +in0 a +in1: su normal es in0 x in1, que es +X, -Y o +Z.
        const bool forward = axis != 1;
        const bool outward = ((r.side & 1) != 0) == forward;
        if (outward != chart.flip) {
            for (const std::uint32_t i : {0u, 1u, 3u, 0u, 3u, 2u}) indices.push_back(base + i);
        } else {
            for (const std::uint32_t i : {0u, 3u, 1u, 0u, 2u, 3u}) indices.push_back(base + i);
        }
        out.triangles += 2;
    }
    out.error = 0.5f * static_cast<float>(k) * step_;
    return out;
}

}  // namespace cramion::asset
