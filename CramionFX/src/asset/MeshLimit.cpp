#include "CramionFX/asset/MeshLimit.h"

#include "SimplifyAttributes.h"

#include <meshoptimizer.h>

#include <algorithm>
#include <cmath>
#include <numeric>
#include <unordered_map>
#include <utility>

namespace cramion::asset {
namespace {

constexpr std::uint8_t kCutout = 1;
constexpr std::uint8_t kTransparent = 2;
// Un material no se queda sin nada: sus dos triangulos mas grandes, al menos.
constexpr std::size_t kFewest = 2;

struct Group {
    std::uint32_t material = 0;
    bool cutout = false;
    std::vector<std::uint32_t> indices;
    double area = 0.0;
    std::size_t wanted = 0;  // triangulos
    std::size_t triangles() const { return indices.size() / 3; }
};

double triangleArea(const std::vector<SkinnedVertex>& vertices, const std::uint32_t* t) {
    const core::Vec3& a = vertices[t[0]].position;
    return 0.5 * static_cast<double>(core::length(core::cross(vertices[t[1]].position - a, vertices[t[2]].position - a)));
}

// Cuantos le tocan a cada material: por lo que ocupa y por los que tiene (la
// media de las dos partes). Solo por los que tiene, los ojos y los dientes de un
// personaje se llevarian un tercio; solo por lo que ocupa, una capa lisa. Al que
// le sobran se los deja a los demas.
void share(std::vector<Group>& groups, std::size_t max_triangles) {
    double area = 0.0;
    double triangles = 0.0;
    for (const Group& g : groups) {
        area += g.area;
        triangles += static_cast<double>(g.triangles());
    }
    const auto weight = [&](const Group& g) {
        return std::sqrt(std::max(g.area / std::max(area, 1e-30), 1e-9) * static_cast<double>(g.triangles()) / std::max(triangles, 1.0));
    };
    std::vector<bool> settled(groups.size(), false);
    auto left = static_cast<double>(max_triangles);
    for (bool again = true; again;) {
        again = false;
        double total = 0.0;
        for (std::size_t i = 0; i < groups.size(); ++i) total += settled[i] ? 0.0 : weight(groups[i]);
        const double per_weight = total > 0.0 ? std::max(left, 0.0) / total : 0.0;
        for (std::size_t i = 0; i < groups.size(); ++i) {
            if (settled[i]) continue;
            Group& g = groups[i];
            const double part = per_weight * weight(g);
            if (part >= static_cast<double>(g.triangles())) {
                g.wanted = g.triangles();
                settled[i] = true;
                left -= static_cast<double>(g.triangles());
                again = true;
            } else {
                g.wanted = std::max(static_cast<std::size_t>(part), kFewest);
            }
        }
    }
}

// Las cartas de un follaje no se pueden simplificar mas (dos triangulos cada
// una): se dejan unas si y otras no, repartidas por todo el orden en que estan
// (que suele ser el de las ramas), y asi la copa clarea por igual.
// Solo si de verdad son cartas: de un cuerpo entero con la textura recortada
// desapareceria un trozo.
void thinCards(std::vector<std::uint32_t>& indices, std::size_t vertex_count, std::size_t wanted) {
    constexpr std::size_t kCardTriangles = 16;
    std::vector<std::uint32_t> parent(vertex_count);
    std::iota(parent.begin(), parent.end(), 0u);
    const auto root = [&](std::uint32_t v) {
        while (parent[v] != v) v = parent[v] = parent[parent[v]];
        return v;
    };
    for (std::size_t i = 0; i + 2 < indices.size(); i += 3) {
        const std::uint32_t a = root(indices[i]);
        parent[root(indices[i + 1])] = a;
        parent[root(indices[i + 2])] = a;
    }
    // Las piezas en su orden, con sus triangulos.
    std::unordered_map<std::uint32_t, std::uint32_t> piece_of;
    std::vector<std::size_t> sizes;
    std::vector<std::uint32_t> piece(indices.size() / 3);
    for (std::size_t t = 0; t < piece.size(); ++t) {
        const auto [it, inserted] = piece_of.try_emplace(root(indices[t * 3]), static_cast<std::uint32_t>(sizes.size()));
        if (inserted) sizes.push_back(0);
        piece[t] = it->second;
        ++sizes[it->second];
    }
    if (sizes.size() < 2 || piece.size() > sizes.size() * kCardTriangles) return;
    const double keep = static_cast<double>(wanted) / static_cast<double>(piece.size());
    std::vector<bool> kept(sizes.size(), false);
    double due = 0.5;
    for (std::size_t p = 0; p < sizes.size(); ++p) {
        due += keep;
        if (due >= 1.0) {
            due -= 1.0;
            kept[p] = true;
        }
    }
    std::vector<std::uint32_t> out;
    out.reserve(wanted * 3);
    for (std::size_t t = 0; t < piece.size(); ++t) {
        if (kept[piece[t]]) out.insert(out.end(), indices.begin() + static_cast<std::ptrdiff_t>(t * 3),
                                       indices.begin() + static_cast<std::ptrdiff_t>(t * 3 + 3));
    }
    if (!out.empty()) indices.swap(out);
}

// Sobra poco: no merece otro intento.
bool nearLimit(std::size_t indices, std::size_t triangles) { return indices <= triangles * 3 + triangles * 3 / 10; }

void reduce(Group& group, const std::vector<SkinnedVertex>& vertices, const SimplifyAttributes& attributes, bool rigid,
            bool lightmapped) {
    const std::size_t target = group.wanted * 3;
    constexpr std::size_t kStride = sizeof(SkinnedVertex);
    // El error no importa: manda el numero (y se quita primero lo que menos se nota).
    constexpr float kAnyError = 1e6f;
    std::vector<std::uint32_t> out(group.indices.size());
    const auto keep = [&](std::size_t count) {
        if (count >= 3 && count < group.indices.size()) {
            group.indices.assign(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(count));
        }
    };
    const auto simplify = [&](unsigned int options, float error) {
        keep(meshopt_simplifyWithAttributes(out.data(), group.indices.data(), group.indices.size(), &vertices[0].position.x,
                                            vertices.size(), kStride, attributes.values.data(),
                                            SimplifyAttributes::kStride * sizeof(float), attributes.weights, attributes.count,
                                            nullptr, target, error, meshopt_SimplifySparse | options, nullptr));
    };
    const auto over = [&](double margin) { return static_cast<double>(group.indices.size()) > static_cast<double>(target) * margin; };
    // Las piezas sueltas de menos de un 3 % del tamano (tornillos, botones) se
    // llevarian triangulos que hacen falta en lo grande. Podar siempre con un
    // error tope: sin el, meshoptimizer poda la malla entera.
    if (!group.cutout) simplify(meshopt_SimplifyPrune, 0.03f);
    // Primero respetando las costuras de la textura; si con ellas no llega, se
    // cruzan: a este recuento la textura ya se tuerce sola.
    if (over(1.0)) simplify(0, kAnyError);
    if (!lightmapped && over(1.1)) simplify(meshopt_SimplifyPermissive, kAnyError);
    if (group.cutout) {
        if (over(1.1)) thinCards(group.indices, vertices.size(), group.wanted);
        return;
    }
    // Muchas piezas que ya no se dejan: fuera las mas pequenas, poco a poco.
    for (float error = 0.05f; over(1.1) && error < 0.4f; error *= 1.5f) {
        keep(meshopt_simplifyPrune(out.data(), group.indices.data(), group.indices.size(), &vertices[0].position.x, vertices.size(),
                                   kStride, error));
    }
    // Y si no, se sueldan los vertices por celdas. Con esqueleto no: juntaria un
    // brazo con el torso.
    if (rigid && !lightmapped && over(1.3)) {
        keep(meshopt_simplifySloppy(out.data(), group.indices.data(), group.indices.size(), &vertices[0].position.x, vertices.size(),
                                    kStride, nullptr, target, kAnyError, nullptr));
    }
}

std::uint8_t kindOf(const MeshLimitSource& source, std::uint32_t material) {
    return material < source.kinds.size() ? source.kinds[material] : std::uint8_t{0};
}

std::size_t opaqueCount(const MeshLimitSource& source, const std::vector<SubMesh>& submeshes) {
    std::size_t indices = 0;
    for (const SubMesh& submesh : submeshes) {
        if (kindOf(source, submesh.material) != kTransparent) indices += submesh.index_count;
    }
    return indices / 3;
}

}  // namespace

MeshLimitSource meshLimitSource(const ModelData& model, std::vector<std::uint8_t> kinds) {
    MeshLimitSource source;
    source.vertices = model.vertices;
    source.indices = model.indices;
    source.lod_indices = model.lod_indices;
    source.submeshes = model.submeshes;
    source.lods = model.lods;
    source.joints = bindJoints(model.bones);
    source.kinds = std::move(kinds);
    source.lightmapped = !model.lightmap_uvs.empty();
    return source;
}

std::size_t opaqueTriangles(const MeshLimitSource& source) { return opaqueCount(source, source.submeshes); }

LimitedMesh limitTriangles(const MeshLimitSource& source, std::size_t max_triangles) {
    LimitedMesh out;
    const std::vector<SkinnedVertex>& vertices = source.vertices.get();
    if (max_triangles == 0 || vertices.empty() || opaqueTriangles(source) <= max_triangles) return out;

    // Los niveles de detalle de los que se puede partir: los que aun doblan el
    // tope. Del mas simple primero: de un escaneo de un millon de triangulos ya
    // esta hecho casi todo el camino.
    struct Level {
        const std::vector<std::uint32_t>& indices;
        const std::vector<SubMesh>& submeshes;
    };
    std::vector<Level> levels = {Level{source.indices.get(), source.submeshes}};
    for (const MeshLod& lod : source.lods) {
        if (opaqueCount(source, lod.submeshes) < max_triangles * 2) break;
        levels.push_back(Level{source.lod_indices.get(), lod.submeshes});
    }
    const auto append = [](std::vector<std::uint32_t>& to, const Level& level, const SubMesh& submesh) {
        const std::size_t end = static_cast<std::size_t>(submesh.first_index) + submesh.index_count;
        if (submesh.index_count < 3 || end > level.indices.size()) return;
        to.insert(to.end(), level.indices.begin() + submesh.first_index, level.indices.begin() + static_cast<std::ptrdiff_t>(end));
    };

    std::vector<Group> groups;
    std::unordered_map<std::uint32_t, std::size_t> group_of;
    for (const SubMesh& submesh : levels.back().submeshes) {
        const std::uint8_t kind = kindOf(source, submesh.material);
        if (kind == kTransparent || submesh.index_count < 3) continue;
        const auto [it, inserted] = group_of.try_emplace(submesh.material, groups.size());
        if (inserted) groups.push_back(Group{submesh.material, kind == kCutout, {}, 0.0, 0});
        append(groups[it->second].indices, levels.back(), submesh);
    }
    for (Group& group : groups) {
        for (std::size_t i = 0; i + 2 < group.indices.size(); i += 3) group.area += triangleArea(vertices, &group.indices[i]);
    }
    share(groups, max_triangles);

    const float extent = meshopt_simplifyScale(&vertices[0].position.x, vertices.size(), sizeof(SkinnedVertex));
    const SimplifyAttributes attributes = simplifyAttributes(vertices, source.joints, extent);
    for (Group& group : groups) {
        if (group.triangles() > group.wanted) {
            reduce(group, vertices, attributes, source.joints.empty(), source.lightmapped);
            // Los ultimos niveles pueden venir de soldar vertices por celdas: con
            // las caras cruzadas no se dejan simplificar mas. Desde uno mas fino, si.
            for (std::size_t level = levels.size() - 1; level-- > 0 && !nearLimit(group.indices.size(), group.wanted);) {
                Group finer{group.material, group.cutout, {}, group.area, group.wanted};
                for (const SubMesh& submesh : levels[level].submeshes) {
                    if (submesh.material == group.material) append(finer.indices, levels[level], submesh);
                }
                if (finer.triangles() <= group.wanted) continue;
                reduce(finer, vertices, attributes, source.joints.empty(), source.lightmapped);
                if (!finer.indices.empty() && finer.indices.size() < group.indices.size()) group.indices.swap(finer.indices);
            }
        }
        if (group.indices.empty()) continue;
        SubMesh submesh{};
        submesh.first_index = static_cast<std::uint32_t>(out.indices.size());
        submesh.index_count = static_cast<std::uint32_t>(group.indices.size());
        submesh.material = group.material;
        out.submeshes.push_back(submesh);
        out.indices.insert(out.indices.end(), group.indices.begin(), group.indices.end());
    }
    out.triangles = out.indices.size() / 3;
    clusterIndexRanges(vertices, out.indices, out.submeshes);  // (y sus cajas)
    optimizeVertexCache(out.indices, out.submeshes, {}, vertices.size());
    return out;
}

}  // namespace cramion::asset
