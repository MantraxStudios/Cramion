#ifndef CRAMION_ASSET_MESHLETS_H
#define CRAMION_ASSET_MESHLETS_H

// Los meshlets de una malla rigida (mesh shaders): sus triangulos en grupos de hasta 64
// vertices y 124 triangulos (meshoptimizer), cada uno con su esfera y su cono de normales
// para descartarlo entero. Hacerlos es casi la mitad de la CPU de subir un modelo y para la
// misma malla salen siempre iguales, asi que se hacen una vez, como los niveles de detalle
// (LodCache.h):
//
//   - En el editor, en la cache del proyecto (Library/Cache/Meshlets).
//   - Al exportar van en el paquete (MeshletCache/).
//   - Lo que no este ahi, en la cache del usuario.
//
// Sin carpetas no se lee ni se guarda nada. Para comparar, CRAMION_MESHLET_CACHE=0 (sin
// cache) o CRAMION_MESHLET_CACHE=<carpeta> (otra, y sin los del paquete).

#include "CramionFX/asset/Model.h"

#include <cstdint>
#include <filesystem>
#include <vector>

namespace cramion::asset {

// Como los lee la GPU (gfx::GpuMeshlet, meshlet_common.glsl).
struct Meshlet {
    core::Vec4 center_radius{};         // en el espacio del modelo
    core::Vec4 cone_axis_cutoff{};      // cutoff 1 = sin cono (no se descarta)
    core::Vec4 cone_apex{};
    std::uint32_t vertex_offset = 0;    // en MeshletMesh::vertices
    std::uint32_t triangle_offset = 0;  // byte en MeshletMesh::triangles
    std::uint32_t vertex_count = 0;
    std::uint32_t triangle_count = 0;
};

struct MeshletRange {
    std::uint32_t first = 0;
    std::uint32_t count = 0;
};

struct MeshletMesh {
    std::vector<Meshlet> meshlets;
    std::vector<std::uint32_t> vertices;            // indices de los vertices del modelo
    std::vector<std::uint8_t> triangles;            // tres por triangulo, dentro de su meshlet
    std::vector<std::vector<MeshletRange>> ranges;  // [nivel][submalla] (nivel 0: la malla entera)
    // Malla cerrada (cada arista entre exactamente dos triangulos): lo de espaldas siempre
    // queda detras de algo que mira hacia delante.
    bool closed = false;
    // Cada meshlet se mueve con un solo hueso (peso 1).
    bool one_bone = true;
};

// Los de todas las submallas de todos los niveles (de la cache, si estan).
MeshletMesh meshletsOf(const ModelData& model);
// Lo mismo sin las submallas de esos materiales: los transparentes no pasan por los mesh
// shaders, y una malla sin su cristal puede no estar cerrada.
MeshletMesh meshletsOf(const ModelData& model, const std::vector<bool>& left_out);

// Donde se buscan y se guardan los que se hacen. Vacia = no se guardan.
void setMeshletCacheFolder(const std::filesystem::path& folder);
// Los que trae el juego exportado (solo lectura). Vacia = ninguno.
void setShippedMeshletFolder(const std::filesystem::path& folder);

// Exportar: deja los de un modelo ya cargado (con sus niveles) en `folder`, con el nombre
// que buscara el juego. Vacia = no hay nada que llevar: se anima, o son pocos triangulos y
// se hacen en menos de lo que se tarda en abrir un archivo.
std::filesystem::path shipMeshlets(const ModelData& model, const std::filesystem::path& folder);

// Cuantas mallas han salido de cada sitio desde que empezo el programa y los segundos (de
// CPU, sumando hilos) que costaron las que hubo que hacer.
struct MeshletCacheStats {
    std::uint32_t shipped = 0;
    std::uint32_t cached = 0;
    std::uint32_t built = 0;
    float seconds = 0.0f;
};
MeshletCacheStats meshletCacheStats();

}  // namespace cramion::asset

#endif  // CRAMION_ASSET_MESHLETS_H
