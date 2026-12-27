#ifndef CRAMION_ASSET_SIMPLIFY_ATTRIBUTES_H
#define CRAMION_ASSET_SIMPLIFY_ATTRIBUTES_H

// Interno de los simplificadores (MeshLod.cpp, MeshLimit.cpp): lo que, ademas de
// la forma, no se puede torcer al quitar triangulos (meshopt_simplifyWithAttributes).
//
//   - la normal (sombreado): 30 grados ~ 0,5 % del tamano;
//   - la UV (la textura resbala: la cara o la barba se desdibujan): 0,005 de UV
//     (10 texeles de 2048) ~ 0,25 % del tamano;
//   - con esqueleto, a que huesos va (la media de las posiciones de sus huesos en
//     la pose de union, por los pesos): juntar un vertice del brazo con uno del
//     pecho los estira al animar; se mide en unidades del modelo.
//
// meshoptimizer lleva las posiciones a un cubo de lado 1 (divide por `extent`)
// pero los atributos solo los multiplica por su peso: los pesos van en fraccion
// del tamano, y los de los huesos (unidades del modelo) ademas divididos por
// `extent`.

#include "CramionFX/asset/Model.h"

#include <cstddef>
#include <vector>

namespace cramion::asset {

struct SimplifyAttributes {
    static constexpr std::size_t kStride = 8;  // floats por vertice
    std::vector<float> values;
    float weights[kStride] = {};
    std::size_t count = 5;  // los que cuentan: sin esqueleto, la normal y la UV
};

// Donde esta cada hueso en la pose de union. Vacio sin esqueleto.
inline std::vector<core::Vec3> bindJoints(const std::vector<Bone>& bones) {
    std::vector<core::Vec3> joints;
    if (bones.size() <= 1) return joints;
    joints.reserve(bones.size());
    for (const Bone& bone : bones) {
        const core::Mat4 bind = core::inverse(bone.offset);
        joints.push_back(core::Vec3{bind.m[3][0], bind.m[3][1], bind.m[3][2]});
    }
    return joints;
}

inline SimplifyAttributes simplifyAttributes(const std::vector<SkinnedVertex>& vertices, const std::vector<core::Vec3>& joints,
                                             float extent) {
    SimplifyAttributes out;
    const bool skinned = !joints.empty();
    out.values.assign(vertices.size() * SimplifyAttributes::kStride, 0.0f);
    for (std::size_t v = 0; v < vertices.size(); ++v) {
        const SkinnedVertex& x = vertices[v];
        float* a = &out.values[v * SimplifyAttributes::kStride];
        a[0] = x.normal.x;
        a[1] = x.normal.y;
        a[2] = x.normal.z;
        a[3] = x.uv.x;
        a[4] = x.uv.y;
        if (!skinned) continue;
        core::Vec3 j{};
        float total = 0.0f;
        for (std::size_t k = 0; k < kMaxBoneInfluences; ++k) {
            if (x.weights[k] <= 0.0f || x.joints[k] >= joints.size()) continue;
            j = j + joints[x.joints[k]] * x.weights[k];
            total += x.weights[k];
        }
        if (total > 0.0f) j = j * (1.0f / total);
        a[5] = j.x;
        a[6] = j.y;
        a[7] = j.z;
    }
    for (std::size_t i = 0; i < 3; ++i) out.weights[i] = 0.01f;
    out.weights[3] = out.weights[4] = 0.5f;
    if (skinned && extent > 0.0f) {
        for (std::size_t i = 5; i < 8; ++i) out.weights[i] = 0.5f / extent;
        out.count = SimplifyAttributes::kStride;
    }
    return out;
}

}  // namespace cramion::asset

#endif  // CRAMION_ASSET_SIMPLIFY_ATTRIBUTES_H
