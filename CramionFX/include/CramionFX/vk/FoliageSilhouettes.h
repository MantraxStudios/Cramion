#ifndef CRAMION_VK_FOLIAGE_SILHOUETTES_H
#define CRAMION_VK_FOLIAGE_SILHOUETTES_H

#include "CramionFX/asset/TreeGenerator.h"
#include "CramionFX/core/Math.h"
#include "CramionFX/vk/GpuMemoryStats.h"
#include "CramionFX/vk/VulkanBuffer.h"
#include "CramionFX/vk/VulkanCommon.h"

#include <array>
#include <cstdint>
#include <vector>

namespace cramion::gfx {

class VulkanDevice;

// La sombra de los arboles lejanos, y de los que no se ven, con un rectangulo.
//
// Una copa lleva de cinco a nueve capas de hojas y en un bosque un rayo de sol
// cruza cuatro o cinco copas: dibujadas hoja a hoja, cada texel de los mapas de
// sombra se pintaba unas cuarenta veces (12 ms en un pinar). Aqui se dibuja una
// vez cada especie, con su malla de mas detalle, girada en kYaws rumbos y mirada
// desde el sol, y se guarda cuanta luz la cruza y donde esta la primera hoja. En
// los mapas, cada arbol pone un rectangulo de cara al sol con la silueta de su
// rumbo (los arboles solo se giran en esos rumbos: FoliageInstance::make): una capa
// por arbol, con la forma de verdad (los pisos del pino, los claros del abedul) y su
// relieve, asi que las copas que se ven tambien se sombrean a si mismas. El tronco
// va aparte (la corteza de su malla). Se rehacen solas: todas al cambiar las
// especies o saltar el sol, y de dos en dos mientras gira poco a poco.
class FoliageSilhouettes {
public:
    static constexpr std::uint32_t kSpecies = 3;
    static constexpr std::uint32_t kYaws = 16;  // foliage_silhouette.vert
    static constexpr std::uint32_t kLayers = kSpecies * kYaws;
    static constexpr std::uint32_t kSize = 384;
    static constexpr std::uint32_t kMips = 6;

    // El contorno de una copa (a escala 1, desde el pie). Vacio: sin silueta (las
    // palmeras y los arboles sin hojas ya son pocos triangulos).
    struct Crown {
        std::vector<core::Vec3> outline;
        core::Vec3 center{};
    };
    static Crown crownOf(const asset::TreeMeshData& mesh);

    struct Mesh {
        std::uint32_t first_index = 0;
        std::uint32_t index_count = 0;
        std::int32_t vertex_offset = 0;
    };

    // `tree_layout`: el set de dibujo de FoliagePass (instancias, listas y
    // texturas); `vertices`: los de sus mallas. Sin mezcla propia por imagen
    // (algunos moviles) no hay siluetas: has() es falso y van las mallas.
    void create(const VulkanDevice& device, const vk::raii::DescriptorSetLayout& tree_layout,
                const vk::PipelineVertexInputStateCreateInfo& vertices, vk::Format shadow_format,
                std::uint32_t push_bytes);
    void destroy();

    void setCrowns(std::array<Crown, kSpecies> crowns);
    bool has(std::uint32_t species) const { return *draw_pipeline_ != nullptr && !crowns_[species].outline.empty(); }

    // Fuera de un render pass y antes de dibujar sombras: las rehace si hace falta
    // (el sol, las especies o sus texturas, `revision`).
    void update(const vk::raii::CommandBuffer& cmd, const core::Vec3& to_sun, std::uint64_t revision,
                const VulkanBuffer& vertices, const VulkanBuffer& indices, const std::array<Mesh, kSpecies>& meshes,
                const vk::raii::DescriptorSet& tree_set);

    // Dentro del pase de un mapa de sombras. Despues, el que llama dibuja seis
    // indices (0 1 2 2 1 3) por arbol. `push`: el bloque de FoliagePass.
    void bind(const vk::raii::CommandBuffer& cmd, const vk::raii::DescriptorSet& tree_set, const void* push) const;

private:
    // Con que sol se hizo cada una (Silhouette de foliage_silhouette.vert).
    struct Frame {
        core::Vec4 right;  // eje horizontal
        core::Vec4 up;     // eje vertical
        core::Vec4 sun;    // hacia el sol; w donde queda el rectangulo a lo largo de el
        core::Vec4 box;    // minimo y maximo (derecha, arriba), a escala 1 desde el pie
    };
    Frame frameOf(std::uint32_t layer, const core::Vec3& to_sun) const;
    void bake(const vk::raii::CommandBuffer& cmd, std::uint32_t layer, const Mesh& mesh) const;

    // Una textura por silueta (kLayers capas con sus mitades).
    struct Target {
        vk::raii::DeviceMemory memory{nullptr};
        vk::raii::Image image{nullptr};
        vk::raii::ImageView view{nullptr};
        std::vector<vk::raii::ImageView> layers;  // una capa, nivel 0
        GpuMemoryTicket ticket;
    };
    // Con el primer arbol (28 MB que las escenas sin arboles no gastan).
    void createImages();
    void createImage(Target& target, vk::Format format, const char* name);

    const VulkanDevice* device_ = nullptr;
    Target light_;   // cuanta luz cruza la copa (1 = toda)
    Target relief_;  // la primera hoja: metros hacia el sol desde el rectangulo
    VulkanBuffer frames_buffer_;  // frames_ en la GPU
    vk::raii::Sampler sampler_{nullptr};
    vk::raii::DescriptorSetLayout set_layout_{nullptr};
    vk::raii::DescriptorPool pool_{nullptr};
    vk::raii::DescriptorSet set_{nullptr};
    vk::raii::PipelineLayout bake_layout_{nullptr};
    vk::raii::Pipeline bake_pipeline_{nullptr};
    vk::raii::PipelineLayout draw_layout_{nullptr};
    vk::raii::Pipeline draw_pipeline_{nullptr};
    std::uint32_t push_bytes_ = 0;

    std::array<Crown, kSpecies> crowns_{};
    std::array<Frame, kLayers> frames_{};
    bool baked_ = false;
    std::uint64_t baked_revision_ = 0;
};

}  // namespace cramion::gfx

#endif  // CRAMION_VK_FOLIAGE_SILHOUETTES_H
