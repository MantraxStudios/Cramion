#ifndef CRAMION_VK_VIRTUAL_GEOMETRY_H
#define CRAMION_VK_VIRTUAL_GEOMETRY_H

// Geometria virtualizada en la GPU: las jerarquias de clusteres
// (asset/ClusterHierarchy.h) subidas, y el dibujo en el que cada trozo de un
// modelo elige su detalle por su cuenta.
//
// Por vista (la pantalla, una cara de una sonda, una Render Texture):
//
//   prepare()       CPU. De cada actor, los nodos que pueden hacer falta a su
//                   distancia (los primeros de cada material: van ordenados por
//                   error), en lotes de (modelo x material).
//   recordEarly()   virtual_cull.comp, fase 0: fuera los nodos demasiado finos o
//                   demasiado simples, los que no caen en el campo de vision y los
//                   que tapaba lo del frame anterior (su piramide Hi-Z).
//     dibujo        un vkCmdDrawMeshTasksIndirectEXT por lote: el task shader
//                   decide cluster a cluster y el mesh shader saca sus triangulos.
//   recordLate()    fase 1: lo que parecia tapado, contra la piramide de lo que ya
//                   se ha dibujado en este frame. Y otro dibujo por lote.
//   recordStats()   las cuentas, a un buffer que lee la CPU.
//
// Las jerarquias se leen de la cache o se construyen en un hilo propio de poca
// prioridad; hasta que estan en la GPU el modelo se dibuja con sus LODs de siempre.
// Solo con mesh shaders (created()).

#include "CramionFX/asset/ClusterHierarchy.h"
#include "CramionFX/core/Frustum.h"
#include "CramionFX/core/Math.h"
#include "CramionFX/vk/VulkanBuffer.h"
#include "CramionFX/vk/VulkanCommon.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace cramion::gfx {

class UploadFence;
class VulkanDevice;

// Un actor (y uno de sus materiales) en la vista: VDraw en virtual_common.glsl.
struct GpuVirtualDraw {
    core::Vec4 rows[3];  // modelo -> mundo, por filas
    std::uint32_t instance = 0;
    std::uint32_t batch = 0;
    std::uint32_t list_first = 0;
    std::uint32_t flags = 0;
    float scale = 1.0f;
    std::uint32_t late_first = 0;
    std::uint32_t late_args = 0;
    std::uint32_t pad = 0;

    static constexpr std::uint32_t kCone = 1u;  // descartar lo que da la espalda
};
static_assert(sizeof(GpuVirtualDraw) == 80);

// Hasta 64 nodos seguidos de un actor: un grupo de trabajo de virtual_cull.comp.
struct GpuVirtualChunk {
    std::uint32_t draw = 0;
    std::uint32_t first_node = 0;
    std::uint32_t count = 0;
    std::uint32_t pad = 0;
};
static_assert(sizeof(GpuVirtualChunk) == 16);

// VirtualView en virtual_scene.glsl (std140).
struct GpuVirtualView {
    core::Mat4 view_projection;
    core::Mat4 hiz_view_projection;
    core::Vec4 planes[6];
    core::Vec4 lod_camera;
    core::Vec4 camera;
    float detail = 1.0f;
    float perspective = 1.0f;
    std::uint32_t flags = 0;
    std::uint32_t debug_view = 0;
    std::uint32_t late_region = 0;
    std::uint32_t second_region = 0;
    std::uint32_t draw_args_stride = 0;
    std::uint32_t pad = 0;

    static constexpr std::uint32_t kPreviousHiz = 1u;
    static constexpr std::uint32_t kTwoPhases = 2u;
};
static_assert(sizeof(GpuVirtualView) == 288);

// virtual_shadow.task / .mesh
struct GpuVirtualShadowPush {
    core::Mat4 model_view_projection;
    core::Vec4 light_direction;  // en el espacio del modelo; w = error que se admite (unidades del modelo)
    std::uint32_t first_node = 0;
    std::uint32_t flags = 0;
    std::uint32_t pad[2] = {};
};
static_assert(sizeof(GpuVirtualShadowPush) == 96);

// La jerarquia de una malla en la GPU, y lo que la CPU necesita de ella. La
// comparten los modelos con la misma geometria (las variantes de material).
struct VirtualMesh {
    std::vector<asset::HierarchyMaterial> materials;
    // Error de la version mas simple de cada nodo, de mayor a menor en cada material.
    std::vector<float> parent_errors;
    // Lo mismo contando solo la forma (el orden de las sombras: shadow_nodes).
    std::vector<float> parent_shapes;
    core::Vec3 lod_center{};  // esfera que contiene las de todos los grupos
    float lod_radius = 0.0f;
    bool closed = false;
    std::uint32_t levels = 0;
    std::uint32_t cluster_count = 0;
    std::uint64_t source_triangles = 0;
    std::uint64_t source_vertices = 0;
    std::uint64_t source_bytes = 0;  // sus vertices e indices originales
    std::uint64_t gpu_bytes = 0;

    std::shared_ptr<VulkanBuffer> clusters;
    std::shared_ptr<VulkanBuffer> cluster_vertices;
    std::shared_ptr<VulkanBuffer> triangles;
    std::shared_ptr<VulkanBuffer> nodes;
    std::shared_ptr<VulkanBuffer> shadow_nodes;
    std::shared_ptr<UploadFence> upload;

    bool uploaded() const;
    // Los primeros nodos de `material` que pueden hacer falta si se admite un
    // error de `allowed` (unidades del modelo): los demas tienen todos una version
    // mas simple que basta.
    std::uint32_t nodesNeeded(const asset::HierarchyMaterial& material, float allowed) const;
    // Lo mismo para una sombra: los primeros de shadow_nodes, con un error de forma.
    std::uint32_t shadowNodesNeeded(const asset::HierarchyMaterial& material, float allowed) const;
};

// Un encargo al hilo de las jerarquias. Soltarlo lo cancela.
struct VirtualMeshRequest {
    enum class State : int { Waiting, Ready, Failed };
    std::atomic<State> state{State::Waiting};
    std::shared_ptr<const VirtualMesh> mesh;  // con Ready
    std::atomic<bool> cancel{false};
    asset::ClusterSource source;  // (la suelta el hilo al terminar)
};

// El set de los shaders de una malla (sus vertices, los del modelo) y lo que tiene
// que seguir vivo mientras la GPU lo use.
struct VirtualModelSet {
    std::shared_ptr<const VirtualMesh> mesh;
    std::shared_ptr<VulkanBuffer> vertices;
    vk::raii::DescriptorPool pool{nullptr};
    vk::raii::DescriptorSets sets{nullptr};
    vk::DescriptorSet set() const { return *sets[0]; }
};

class VirtualGeometry {
public:
    struct Formats {
        std::vector<vk::Format> color;  // G-buffer
        vk::Format depth{};
        vk::Format shadow{};
    };

    VirtualGeometry();
    ~VirtualGeometry();
    VirtualGeometry(const VirtualGeometry&) = delete;
    VirtualGeometry& operator=(const VirtualGeometry&) = delete;

    // Sin mesh shaders no crea nada. `frame_set` y `material_set`: los del G-buffer
    // de siempre (SkinnedPass). Las pipelines se crean en el hilo con el primer
    // encargo: una escena sin mallas grandes no paga nada.
    void create(const VulkanDevice& device, vk::DescriptorSetLayout frame_set, vk::DescriptorSetLayout material_set,
                Formats formats);
    // Para el hilo (cancela lo que este haciendo) y suelta todo. La GPU, parada.
    void destroy();
    bool created() const { return device_ != nullptr; }

    // --- Mallas ---
    std::shared_ptr<VirtualMeshRequest> request(asset::ClusterSource source);
    // Encargos sin terminar.
    std::size_t pending() const;
    std::shared_ptr<VirtualModelSet> bind(std::shared_ptr<const VirtualMesh> mesh,
                                          std::shared_ptr<VulkanBuffer> vertices) const;

    // --- Una vista ---
    struct Instance {
        std::uint32_t model = 0;  // los del mismo modelo van seguidos en los lotes
        const VirtualModelSet* set = nullptr;
        const std::vector<std::uint8_t>* drawn = nullptr;  // por material de la malla: 1 = se dibuja asi
        core::Mat4 to_world;
        core::Aabb box;           // en el mundo
        std::uint32_t slot = 0;   // su matriz en el buffer de huesos
        float scale = 1.0f;       // la mayor de los tres ejes
        bool uniform = true;      // los tres iguales (el cono de normales vale)
        bool mirrored = false;    // escala en espejo: sus caras de fuera giran al reves
    };
    struct View {
        core::Mat4 view_projection;  // con el jitter
        core::Vec3 camera{};         // desde donde se ve
        core::Vec3 forward{};
        core::Vec3 lod_camera{};     // desde donde se mide el detalle
        float near_plane = 0.1f;
        bool orthographic = false;
        float pixels_per_unit = 1.0f;  // pixeles de una unidad a 1 de distancia (ortografica: a cualquiera)
        float pixel_error = 1.0f;      // 0 = todo el detalle
        bool two_phases = false;       // oclusion en dos fases
        bool previous_hiz = false;     // la piramide de ahora es de hiz_view_projection
        core::Mat4 hiz_view_projection;
        vk::ImageView hiz_view{};
        vk::Sampler hiz_sampler{};
        std::uint32_t debug_view = 0;
        bool main = true;  // la vista principal: la unica que cuenta en readStats()
    };
    // Un lote: un modelo y uno de sus materiales, todos sus actores.
    struct Batch {
        std::uint32_t model = 0;
        std::uint32_t material = 0;    // en SkinnedModel::materials()
        std::uint32_t list_first = 0;  // primer hueco en la lista de cada fase
        std::uint32_t args = 0;        // su comando (fase 0)
        vk::DescriptorSet set{};
        // En una malla cerrada, lo que da la espalda: queda siempre detras de una cara de
        // delante. Y sin esto se veia alguna astilla doblada, con la luz del otro lado.
        vk::CullModeFlagBits cull = vk::CullModeFlagBits::eNone;
    };
    struct Stats {
        std::uint32_t instances = 0;          // en el campo de vision
        std::uint32_t candidates = 0;         // nodos que ha mirado la GPU
        std::uint32_t nodes = 0;              // los que han pasado
        std::uint32_t nodes_occluded = 0;
        std::uint32_t clusters = 0;           // dibujados
        std::uint32_t clusters_occluded = 0;
        std::uint32_t late_clusters = 0;      // de los dibujados, los de la segunda fase
        std::uint64_t triangles = 0;          // dibujados
        std::uint64_t source_triangles = 0;   // los de las mallas originales de esos actores
    };

    // Prepara la vista en el hueco `slot` (su fence, ya esperada). false: nada que
    // dibujar.
    bool prepare(std::uint32_t slot, const View& view, std::span<const Instance> instances);
    void recordEarly(const vk::raii::CommandBuffer& cmd, std::uint32_t slot) const;
    // Antes de rehacer la piramide Hi-Z y de recordLate(): el task shader la ha leido
    // y ha escrito las listas.
    void recordDrawToLate(const vk::raii::CommandBuffer& cmd) const;
    void recordLate(const vk::raii::CommandBuffer& cmd, std::uint32_t slot) const;
    void recordStats(const vk::raii::CommandBuffer& cmd, std::uint32_t slot);
    // Lo que dibujo la vista principal la ultima vez que uso este hueco (con su fence
    // esperada). Si el hueco lo uso otra vista (una Render Texture), `out` se queda
    // como estaba.
    void readStats(std::uint32_t slot, Stats& out);

    const std::vector<Batch>& batches() const { return batches_; }
    vk::DescriptorSet sceneSet(std::uint32_t slot) const { return *scene_sets_[slot]; }
    vk::Buffer args() const { return *args_.handle(); }
    vk::DeviceSize argsOffset(const Batch& batch, std::uint32_t phase) const {
        return static_cast<vk::DeviceSize>(batch.args + phase * static_cast<std::uint32_t>(batches_.size())) * kArgsStride;
    }
    // Primer hueco del lote en la lista de la fase (push.batch.x).
    std::uint32_t listFirst(const Batch& batch, std::uint32_t phase) const {
        return batch.list_first + phase * candidate_total_;
    }
    static constexpr std::uint32_t kArgsStride = 16;

    vk::Pipeline geometryPipeline() const { return *geometry_pipeline_; }
    vk::PipelineLayout geometryLayout() const { return *geometry_layout_; }
    vk::Pipeline shadowPipeline() const { return *shadow_pipeline_; }
    vk::PipelineLayout shadowLayout() const { return *shadow_layout_; }

private:
    struct Worker;

    void work(Worker& worker);
    void createPipelines();  // (en el hilo)
    std::shared_ptr<const VirtualMesh> makeMesh(VirtualMeshRequest& request, Worker& worker);
    void reserve(std::uint32_t slot, std::size_t draws, std::size_t chunks, std::size_t args, std::size_t entries);
    void writeSceneSet(std::uint32_t slot, const View& view) const;

    const VulkanDevice* device_ = nullptr;
    Formats formats_;
    vk::raii::DescriptorSetLayout scene_layout_{nullptr};
    vk::raii::DescriptorSetLayout model_layout_{nullptr};
    vk::raii::PipelineLayout cull_layout_{nullptr};
    vk::raii::PipelineLayout geometry_layout_{nullptr};
    vk::raii::PipelineLayout shadow_layout_{nullptr};
    vk::raii::Pipeline cull_pipeline_{nullptr};
    vk::raii::Pipeline geometry_pipeline_{nullptr};
    vk::raii::Pipeline shadow_pipeline_{nullptr};
    bool pipelines_failed_ = false;  // (Worker::pipelines)
    std::unique_ptr<Worker> worker_;

    vk::raii::DescriptorPool scene_pool_{nullptr};
    std::vector<vk::raii::DescriptorSet> scene_sets_;  // uno por hueco
    struct Slot {
        VulkanBuffer view;
        VulkanBuffer draws;
        VulkanBuffer chunks;
        VulkanBuffer initial_args;
        VulkanBuffer stats;  // copia de las cuentas de la GPU
        bool stats_written = false;
        bool main = false;  // la ultima vista que lo uso era la principal
        Stats cpu;          // lo que ya sabia la CPU
    };
    std::array<Slot, kMaxFramesInFlight> slots_;
    // Solo de la GPU, compartidos por todos los huecos (van en orden en la cola).
    VulkanBuffer entries_;
    VulkanBuffer args_;
    VulkanBuffer stats_;

    // --- La vista que se esta grabando ---
    struct Group {  // un modelo
        vk::DescriptorSet set{};
        std::uint32_t first_chunk = 0;
        std::uint32_t chunk_count = 0;
        std::uint32_t late_first = 0;
    };
    std::vector<Batch> batches_;
    std::vector<Group> groups_;
    std::uint32_t candidate_total_ = 0;
    std::uint32_t args_total_ = 0;
    bool late_phase_ = false;
    std::vector<GpuVirtualDraw> draws_;
    std::vector<GpuVirtualChunk> chunks_;
    struct Visible {
        std::uint32_t instance = 0;
        float distance = 0.0f;  // al borde de su esfera de detalle, en el mundo
    };
    std::vector<Visible> visible_;
};

}  // namespace cramion::gfx

#endif  // CRAMION_VK_VIRTUAL_GEOMETRY_H
