#ifndef CRAMION_ASSET_CLUSTER_HIERARCHY_H
#define CRAMION_ASSET_CLUSTER_HIERARCHY_H

// Geometria virtualizada: la jerarquia de clusteres de una malla estatica, para
// que cada trozo del modelo elija su detalle por su cuenta (como Nanite).
//
// La malla se parte en clusteres de hasta kClusterMaxTriangles triangulos. Los
// vecinos se juntan en grupos de unos 16, cada grupo se simplifica a la mitad
// SIN mover los vertices que comparte con otros grupos, y lo que queda se vuelve
// a partir en clusteres: el nivel siguiente, que se agrupa de otra manera (asi
// los bordes que estaban fijos dejan de estarlo). Hasta que queda un cluster por
// material. Es un grafo dirigido (DAG), no un arbol: el borde de un grupo no
// coincide con el de ninguno de sus padres.
//
// Que se dibuja: cada grupo tiene un error (cuanto se separa su version
// simplificada de la original, en unidades del modelo) y una esfera que contiene
// las de todo lo que hay debajo. Con ellos se decide si, visto desde la camara,
// basta con la version simplificada: el error en pixeles no pasa del umbral. Un
// cluster se dibuja si basta con el grupo del que SALIO (HierarchyCluster::error)
// y no basta con el grupo en el que esta (HierarchyNode::parent_error).
//
// Por que no deja grietas ni huecos, se elija lo que se elija:
//   - La decision es del grupo entero: todos sus clusteres leen los mismos bits
//     (los mismos numeros copiados), asi que dan lo mismo.
//   - Dos trozos vecinos con distinto detalle se tocan en el borde de un grupo,
//     y ese borde no se movio al simplificarlo: los dos tienen las mismas aristas.
//   - En cualquier punto de la malla la cadena de grupos que lo contienen empieza
//     en "basta" (la malla original, error 0) y acaba en "no basta" (lo ultimo no
//     tiene padre): en algun sitio cambia, y ahi hay un cluster que se dibuja.
//     Nunca falta ninguno. (Con error y esferas monotonos cambia UNA vez: tampoco
//     sobra ninguno.)
//
// Simplificar solo elige vertices que ya estaban: normales, UV, tangentes, color
// de vertice y UV de lightmap siguen valiendo tal cual, y la malla de la GPU es la
// misma. Los rayos, las animaciones, lo transparente y lo recortado por alfa
// siguen con los LODs de siempre (generateLods).

#include "CramionFX/asset/Model.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <memory>
#include <string>
#include <vector>

namespace cramion::asset {

// Tope de cada cluster (virtual_gbuffer.mesh y virtual_shadow.mesh declaran estos
// mismos numeros).
inline constexpr std::uint32_t kClusterMaxVertices = 64;
inline constexpr std::uint32_t kClusterMaxTriangles = 124;
// Clusteres de un nodo (un grupo y un material): los hilos del task shader.
inline constexpr std::uint32_t kNodeMaxClusters = 32;
// Error de "no hay version mas simple": nunca basta.
inline constexpr float kNoParentError = std::numeric_limits<float>::max();

// El error de un grupo mide lo que se nota en la imagen: forma, normales, textura y
// color. Una sombra solo ve la forma: ese error es una parte del otro, `share` + 1 de
// 256 (una potencia de dos: la cuenta es un solo producto, igual aqui y en la GPU).
inline float shapeError(float error, std::uint32_t share) {
    return error * (static_cast<float>(share + 1u) * (1.0f / 256.0f));
}

// Un cluster, tal cual lo lee la GPU (std430, 64 bytes).
struct HierarchyCluster {
    core::Vec3 center;       // centro de su caja (y de su esfera)
    float radius = 0.0f;
    core::Vec3 half_extent;  // media caja
    float error = 0.0f;      // del grupo del que salio (0 = la malla original)
    core::Vec3 lod_center;   // esfera de ese grupo
    float lod_radius = 0.0f;
    std::uint32_t vertex_offset = 0;    // en ClusterHierarchy::vertices
    std::uint32_t triangle_offset = 0;  // en ClusterHierarchy::triangles, en palabras de 4 bytes
    // Cono de normales en snorm8 (x, y, z del eje y el corte); corte 127 = sin cono.
    std::uint32_t cone = 0x7F000000u;
    std::uint32_t counts = 0;  // vertices (0-7), triangulos (8-15), nivel (16-23) y parte de `error` que es forma (24-31)

    std::uint32_t vertexCount() const { return counts & 0xFFu; }
    std::uint32_t triangleCount() const { return (counts >> 8u) & 0xFFu; }
    std::uint32_t level() const { return (counts >> 16u) & 0xFFu; }
    float shape() const { return shapeError(error, counts >> 24u); }
};
static_assert(sizeof(HierarchyCluster) == 64);

// Los clusteres de un grupo con el mismo material: la unidad del recorte por
// computo y un grupo de trabajo del task shader (std430, 64 bytes).
struct HierarchyNode {
    core::Vec3 center;  // caja de todos sus clusteres
    // El menor error de sus clusteres (HierarchyCluster::error): si ni con ese
    // basta, el nodo entero es demasiado simple.
    float min_error = 0.0f;
    core::Vec3 half_extent;
    float parent_error = kNoParentError;  // de la version simplificada del grupo
    core::Vec3 lod_center;                // esfera del grupo
    float lod_radius = 0.0f;
    std::uint32_t first_cluster = 0;
    std::uint32_t cluster_count = 0;
    std::uint32_t material = 0;
    // Triangulos de todos sus clusteres (0-15); parte de `min_error` que seguro que es
    // forma (16-23, de 256; 0 = no se sabe) y de `parent_error` (24-31, shapeError).
    std::uint32_t counts = 0;

    std::uint32_t triangleCount() const { return counts & 0xFFFFu; }
    // El de ningun cluster suyo es menor.
    float minShape() const { return min_error * (static_cast<float>((counts >> 16u) & 0xFFu) * (1.0f / 256.0f)); }
    float parentShape() const { return shapeError(parent_error, counts >> 24u); }
};
static_assert(sizeof(HierarchyNode) == 64);

// Los nodos de un material: seguidos y de mayor a menor parent_error. Para un
// umbral dado solo hacen falta los primeros (los demas tienen todos una version
// mas simple que basta): la CPU los corta con una busqueda binaria.
struct HierarchyMaterial {
    std::uint32_t material = 0;
    std::uint32_t first_node = 0;
    std::uint32_t node_count = 0;
    std::uint32_t source_triangles = 0;
};

struct ClusterHierarchy {
    std::vector<HierarchyCluster> clusters;  // en el orden de los nodos
    std::vector<HierarchyNode> nodes;        // en el orden de `materials`
    std::vector<HierarchyMaterial> materials;
    // Los nodos en el orden de las sombras: los de cada material en su mismo tramo y
    // de mayor a menor parentShape(). (Sale de `nodes`: no se guarda en la cache.)
    std::vector<std::uint32_t> shadow_nodes;
    std::vector<std::uint32_t> vertices;   // por cluster: indices en ModelData::vertices
    std::vector<std::uint8_t> triangles;   // por cluster: 3 indices locales por triangulo
    // Esfera que contiene las de todos los grupos (distancia minima a cualquiera).
    core::Vec3 lod_center;
    float lod_radius = 0.0f;
    // La superficie no tiene bordes y mira hacia fuera: lo que da la espalda queda
    // siempre detras de algo y se puede descartar por el cono de normales.
    bool closed = false;
    std::uint32_t levels = 0;
    std::uint64_t source_triangles = 0;
    std::uint64_t source_vertices = 0;
    float build_seconds = 0.0f;  // (de la primera vez, tambien al leerla de la cache)

    bool empty() const { return clusters.empty(); }
    // Lo que ocupa (y ocupara en la GPU).
    std::size_t bytes() const {
        return clusters.size() * sizeof(HierarchyCluster) + nodes.size() * sizeof(HierarchyNode) +
               (shadow_nodes.size() + vertices.size()) * sizeof(std::uint32_t) + triangles.size();
    }
};

// Lo que hace falta de un modelo para construirla: se puede mandar a otro hilo
// (comparte la geometria sin copiarla; el modelo se puede cambiar mientras).
struct ClusterSource {
    std::string name;
    core::SharedVector<SkinnedVertex> vertices;
    core::SharedVector<std::uint32_t> indices;
    core::SharedVector<std::uint32_t> vertex_colors;
    std::vector<core::Vec2> lightmap_uvs;
    std::vector<SubMesh> submeshes;
    // Por material: 1 = entra en la jerarquia. Los demas (transparentes,
    // recortados por alfa) se dibujan como siempre.
    std::vector<std::uint8_t> eligible;

    std::uint64_t eligibleTriangles() const;
};

struct ClusterBuildOptions {
    unsigned threads = 1;
    // Hilos por debajo de la prioridad normal (en segundo plano, jugando).
    bool low_priority = true;
    const std::atomic<bool>* cancel = nullptr;  // al ponerse, se deja a medias
};

// Con menos triangulos no merece la pena: los LODs de siempre van mejor.
inline constexpr std::uint64_t kMinVirtualTriangles = 20000;

// Lo que se puede virtualizar de un modelo (vacio si nada: animado, con varios
// huesos o formas de mezcla, con LODs a mano, pequeno...). `opaque[m]`: el material m no es
// transparente ni recorta por alfa (lo sabe quien subio las texturas).
ClusterSource virtualizableSource(const ModelData& model, const std::vector<std::uint8_t>& opaque,
                                  std::uint64_t min_triangles = kMinVirtualTriangles);

// Construye la jerarquia. false si se cancelo o no hay nada que hacer. El
// resultado no depende del numero de hilos.
bool buildClusterHierarchy(const ClusterSource& source, const ClusterBuildOptions& options, ClusterHierarchy& out);

// Huella de todo lo que cambia el resultado (geometria, materiales que entran y
// version del constructor): la clave de la cache.
std::uint64_t clusterSourceKey(const ClusterSource& source);

// --- Cache en disco ---
// La del proyecto (Library/Cache, junto a la de texturas) o, sin ella, la del
// usuario (%LOCALAPPDATA%/Cramion/Cache). Vacia si no hay donde.
std::filesystem::path clusterCachePath(std::uint64_t key);
bool readClusterHierarchy(const std::filesystem::path& file, std::uint64_t key, ClusterHierarchy& out);
bool writeClusterHierarchy(const std::filesystem::path& file, std::uint64_t key, const ClusterHierarchy& hierarchy);

// --- La misma decision que toman los shaders (pruebas, y la CPU al elegir nodos) ---
// `scale` = pixeles que ocupa una unidad del modelo a 1 de distancia, entre el
// umbral en pixeles: basta con un grupo si groupIsEnough().
struct ClusterView {
    core::Vec3 camera;           // en el espacio del modelo
    float near_distance = 0.1f;  // en unidades del modelo
    float scale = 1.0f;
};
inline bool groupIsEnough(float error, const core::Vec3& center, float radius, const ClusterView& view) {
    // (Sin raices ni divisiones, igual que groupIsEnough en virtual_common.glsl.)
    const float size = error * view.scale;
    if (size <= view.near_distance) return true;
    const core::Vec3 d = center - view.camera;
    const float reach = size + radius;
    return reach * reach <= core::dot(d, d);
}

}  // namespace cramion::asset

#endif  // CRAMION_ASSET_CLUSTER_HIERARCHY_H
