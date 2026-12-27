#ifndef CRAMION_ASSET_MESH_LIMIT_H
#define CRAMION_ASSET_MESH_LIMIT_H

// Una malla con un tope de triangulos: el recuento de los modelos de una consola
// de 1994 (unos 500 un personaje) sin tener que rehacerlos. Lo usa el pipeline
// PSX (PsxSettings::triangles).
//
// Al reves que los niveles de detalle (generateLods), que quitan lo que no se
// nota, aqui manda el numero: se quita lo que haga falta para llegar, lo que
// menos se nota primero.

#include "CramionFX/asset/Model.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace cramion::asset {

// Lo que hace falta del modelo. La geometria va compartida (core::SharedVector):
// se puede llevar a otro hilo sin copiarla y aunque el modelo cambie o se borre.
struct MeshLimitSource {
    core::SharedVector<SkinnedVertex> vertices;
    core::SharedVector<std::uint32_t> indices;
    core::SharedVector<std::uint32_t> lod_indices;
    std::vector<SubMesh> submeshes;
    std::vector<MeshLod> lods;
    std::vector<core::Vec3> joints;      // cada hueso en la pose de union (vacio = rigido)
    // Por material: 0 opaco, 1 recortado por alfa (hojas, rejas: cartas con la
    // forma en la textura), 2 transparente (no entra: va en otra pasada).
    std::vector<std::uint8_t> kinds;
    // Con luz horneada (UV de lightmap) no se cruzan sus costuras: la de una
    // pared acabaria en otra. Puede quedarse por encima del tope.
    bool lightmapped = false;
};
MeshLimitSource meshLimitSource(const ModelData& model, std::vector<std::uint8_t> kinds);

struct LimitedMesh {
    std::vector<std::uint32_t> indices;  // sobre los vertices del modelo
    std::vector<SubMesh> submeshes;      // por material, con su caja
    std::size_t triangles = 0;
};

// Triangulos que dibuja el modelo, sin lo transparente.
std::size_t opaqueTriangles(const MeshLimitSource& source);

// La malla con como mucho `max_triangles` (0 = sin tope), repartidos entre sus
// materiales por lo que cada uno ocupa y lo que tiene. Vacia si no pasa del
// tope. Puede quedarse algo por encima: cada material conserva un par, y lo que
// mueven huesos distintos no se suelda.
LimitedMesh limitTriangles(const MeshLimitSource& source, std::size_t max_triangles);

}  // namespace cramion::asset

#endif  // CRAMION_ASSET_MESH_LIMIT_H
