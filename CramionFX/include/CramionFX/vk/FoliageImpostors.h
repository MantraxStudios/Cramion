#ifndef CRAMION_VK_FOLIAGE_IMPOSTORS_H
#define CRAMION_VK_FOLIAGE_IMPOSTORS_H

#include "CramionFX/asset/TreeGenerator.h"
#include "CramionFX/core/Math.h"
#include "CramionFX/vk/GBuffer.h"
#include "CramionFX/vk/GpuMemoryStats.h"
#include "CramionFX/vk/VulkanBuffer.h"
#include "CramionFX/vk/VulkanCommon.h"

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace cramion::gfx {

class VulkanDevice;

// Los arboles lejanos con un rectangulo en vez de su malla.
//
// En un valle con cuarenta mil arboles a la vista, casi todos estan en el ultimo nivel de
// detalle: unos cientos de triangulos cada uno, mas pequenos que un pixel, y juntos la
// mitad del frame. Aqui se dibuja una vez cada arbol (cada individuo de cada especie) desde
// kYaws rumbos y kRows alturas, con su sombreado de siempre, y se guarda en un atlas su
// color, su normal, su oclusion, su translucidez y a que distancia queda cada hoja. En el
// G-buffer, cada arbol lejano pone un rectangulo y cada pixel busca su punto de la copa en
// la vista mas cercana (foliage_impostor.frag): la luz, las sombras, la niebla y los
// reflejos ven lo mismo que con la malla.
//
// Los atlas van comprimidos (BC7 y BC5, hechos en la propia tarjeta): 1,2 MB por arbol. Se
// hornean de pocas en pocas filas por frame; mientras, ese arbol sale con su malla. Solo
// los arboles realistas (los clasicos y el modo compatible, con la suya).
class FoliageImpostors {
public:
    // (foliage_impostor_common.glsl)
    static constexpr std::uint32_t kYaws = 12;
    static constexpr std::uint32_t kRows = 3;  // a 0, 35 y 70 grados
    static constexpr float kRowStep = 0.61086524f;
    static constexpr std::uint32_t kTileWidth = 64;  // texeles de cada vista
    static constexpr std::uint32_t kTileHeight = 96;
    static constexpr std::uint32_t kLayerRows = 5;  // vistas de altura (de unos arboles y otros) en cada capa del atlas
    static constexpr std::uint32_t kMips = 4;
    static constexpr std::uint32_t kSamples = 4;  // al hornear, por texel y lado
    static constexpr std::uint32_t kMaxTrees = 48;

    // El cilindro que envuelve un arbol (a escala 1, sin girar).
    struct Box {
        core::Vec3 center{};  // desde el pie
        float radius = 0.0f;
        float half_height = 0.0f;
    };
    static Box boxOf(const asset::TreeMeshData& mesh);
    // Ese cilindro visto en paralelo desde un rumbo y una altura: los ejes de la vista, su
    // medio ancho y medio alto, y lo que sobresale hacia quien mira.
    struct View {
        core::Vec3 toward{};
        core::Vec3 right{};
        core::Vec3 up{};
        float half_width = 0.0f;
        float half_height = 0.0f;
        float reach = 0.0f;
    };
    static View viewOf(const Box& box, float azimuth, float elevation);

    struct Mesh {
        std::uint32_t first_index = 0;
        std::uint32_t index_count = 0;
        std::int32_t vertex_offset = 0;
    };
    // Un arbol de las listas de FoliagePass. Sin malla no hay impostor; con menos
    // individuos que sitios, varios son el mismo (y comparten el suyo).
    struct Tree {
        asset::TreeSpecies species;
        std::uint32_t individual = 0;
        Box box;
        Mesh mesh;  // con la que se hornea
    };

    // `frame_layout`, `tree_layout` y `push_bytes`: los de FoliagePass; `vertices`, los de
    // sus mallas.
    void create(const VulkanDevice& device, const vk::raii::DescriptorSetLayout& frame_layout,
                const vk::raii::DescriptorSetLayout& tree_layout, const vk::PipelineVertexInputStateCreateInfo& vertices,
                std::array<vk::Format, GBuffer::kColorAttachmentCount> gbuffer_formats, vk::Format depth_format,
                std::uint32_t push_bytes);
    // La version PSX (dentro de un compat::SpecializationScope con kPsxConstant).
    void createPsx();
    void destroy();
    bool available() const { return *draw_pipeline_ != nullptr; }

    // Los arboles de ahora (vacio: ninguno). Los que ya estaban siguen horneados.
    void setTrees(std::span<const Tree> trees);

    // Fuera de un render pass y antes de dibujar: hornea lo que falte de los arboles de
    // `used` (un bit por arbol) con las mallas y texturas de ahora. Devuelve los que se
    // pueden dibujar ya, en este mismo command buffer. `bake` = false (vistas aisladas): sin
    // hornear nada.
    std::uint64_t update(const vk::raii::CommandBuffer& cmd, const VulkanBuffer& vertices, const VulkanBuffer& indices,
                         const vk::raii::DescriptorSet& tree_set, std::uint64_t used, bool bake);

    // Dentro del G-buffer. Despues, el que llama dibuja seis indices (0 1 2 2 1 3) por arbol.
    void bind(const vk::raii::CommandBuffer& cmd, const vk::raii::DescriptorSet& frame_set,
              const vk::raii::DescriptorSet& tree_set, const void* push, bool psx) const;

    std::uint64_t memoryBytes() const;

private:
    struct Target {
        vk::raii::DeviceMemory memory{nullptr};
        vk::raii::Image image{nullptr};
        vk::raii::ImageView view{nullptr};
        GpuMemoryTicket ticket;
    };
    static constexpr std::size_t kMaps = 4;  // color, normal, luz y profundidad
    // El atlas, con su propio set: al cambiarlo, los frames en vuelo siguen con el de antes.
    struct Atlas {
        std::array<Target, kMaps> maps;
        VulkanBuffer trees;  // ImpostorTree por arbol de las listas
        std::uint32_t layers = 0;
        vk::raii::DescriptorPool pool{nullptr};
        vk::raii::DescriptorSet set{nullptr};
    };
    // Lo que solo hace falta mientras se hornea (unos 22 MB).
    struct Oven {
        std::array<Target, kMaps> targets;  // color, normal, luz y profundidad, con todas sus muestras
        VulkanBuffer texels;
        VulkanBuffer blocks;
        vk::raii::DescriptorPool pool{nullptr};
        vk::raii::DescriptorSet set{nullptr};
    };
    // Un hueco del atlas (kRows franjas seguidas): que arbol guarda y cuantas lleva hechas.
    struct Slot {
        asset::TreeSpecies species;
        std::uint32_t individual = 0;
        Box box;
        Mesh mesh;
        std::uint32_t rows = 0;
        bool used = false;
    };

    Target makeTarget(vk::Format format, vk::Extent2D size, std::uint32_t mips, std::uint32_t layers, vk::ImageUsageFlags usage,
                      vk::ImageAspectFlags aspect, const char* name) const;
    void ensureAtlas(const vk::raii::CommandBuffer& cmd);
    void ensureOven();
    void leave(std::shared_ptr<const void> resource);
    void bakeRow(const vk::raii::CommandBuffer& cmd, std::uint32_t slot, std::uint32_t row, const VulkanBuffer& vertices,
                 const VulkanBuffer& indices, const vk::raii::DescriptorSet& tree_set) const;
    vk::raii::Pipeline makeDrawPipeline() const;
    std::uint64_t ready() const;

    const VulkanDevice* device_ = nullptr;
    std::array<vk::Format, GBuffer::kColorAttachmentCount> gbuffer_formats_{};
    vk::Format depth_format_ = vk::Format::eUndefined;
    std::uint32_t push_bytes_ = 0;
    vk::raii::Sampler sampler_{nullptr};
    vk::raii::DescriptorSetLayout set_layout_{nullptr};
    vk::raii::PipelineLayout draw_layout_{nullptr};
    vk::raii::Pipeline draw_pipeline_{nullptr};
    vk::raii::Pipeline psx_pipeline_{nullptr};
    vk::raii::PipelineLayout bake_layout_{nullptr};
    vk::raii::Pipeline bake_pipeline_{nullptr};
    vk::raii::DescriptorSetLayout pack_set_layout_{nullptr};
    vk::raii::PipelineLayout pack_layout_{nullptr};
    vk::raii::Pipeline pack_pipeline_{nullptr};

    std::unique_ptr<Atlas> atlas_;
    std::unique_ptr<Oven> oven_;
    struct Leaving {
        std::shared_ptr<const void> resource;
        std::uint32_t updates = 0;  // las que faltan para retirarlo
    };
    std::vector<Leaving> leaving_;
    std::vector<Slot> slots_;
    static constexpr std::uint8_t kNoSlot = 0xFF;
    std::array<std::uint8_t, kMaxTrees> slot_of_ = noSlots();
    static constexpr std::array<std::uint8_t, kMaxTrees> noSlots() {
        std::array<std::uint8_t, kMaxTrees> none{};
        none.fill(kNoSlot);
        return none;
    }
    bool changed_ = false;  // el atlas y su lista de arboles van por detras de slots_
    std::uint32_t baked_rows_ = 0;  // desde la ultima vez que se acabo
};

}  // namespace cramion::gfx

#endif  // CRAMION_VK_FOLIAGE_IMPOSTORS_H
