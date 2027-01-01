#ifndef CRAMION_VK_WATER_FIELD_H
#define CRAMION_VK_WATER_FIELD_H

// Lo que rodea al agua cerca de la camara, para que no atraviese nada y para
// que se mueva como agua (lo usa WaterPass):
//
//   - Mapa del fondo (water_maps.comp): el agua vista desde arriba en tres
//     ventanas (32 m, 256 m y 2 km): hondura, distancia a lo que corta la
//     superficie y huecos secos (barcas). Junta el suelo que manda la CPU
//     (terreno y bloques, water::GroundMap) con los objetos, que dibuja el
//     renderizador (VulkanRendererWaterMap.cpp) en `solid`.
//   - Ondas de lo que se mueve (water_ripples.comp): tres rejillas de alturas
//     con la velocidad de verdad de cada onda; chocan con lo solido. El oleaje
//     tambien: lo que no cabe por una pared rebota en ella y la rodea. Llevan
//     ademas la estela: la espuma que deja detras lo que cruza el agua. La
//     tercera (300 m) solo trabaja mientras quede alguna estela.
//   - La lamina de las olas de orilla (water_wash.comp): lo que sube y baja por
//     la arena, una vez por frame y casilla. Solo donde hay olas de orilla.
//   - Textura de espuma: encaje, burbujas y causticas (se hace una vez, en un
//     hilo, al arrancar).

#include "CramionFX/core/Math.h"
#include "CramionFX/vk/ComputePass.h"
#include "CramionFX/vk/VulkanBuffer.h"
#include "CramionFX/vk/VulkanCommon.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <future>
#include <memory>
#include <vector>

namespace cramion::gfx {

class VulkanDevice;

// Algo que mueve el agua en este frame (RenderSync::updateRipples). En planta:
// un rectangulo orientado, o un circulo (half_v < 0) de radio half_u.
struct WaterRippleSource {
    core::Vec2 from{};       // centro (x, z) al empezar
    core::Vec2 to{};         // y ahora
    core::Vec2 axis{1.0f, 0.0f};
    float half_u = 0.5f;
    float half_v = -1.0f;
    float draft = 0.0f;      // agua que empuja por delante al avanzar (m)
    float sink = 0.0f;       // agua que aparta al hundirse (m, en todo el frame)
    float foam = 0.0f;       // salpicaduras (0..1, en todo el frame)
    float wake = 0.0f;       // espuma de la estela, la que se queda detras (0..1)
    float long_waves = 0.0f; // parte de sus olas que va tambien a la rejilla de 80 cm (0..1)
    bool coarse = false;     // cuerpo grande: la rejilla de 20 cm
};

// Algo que corta la superficie y puede llevar un hueco seco dentro (una barca).
struct WaterHull {
    core::Vec2 center{};
    core::Vec2 axis{1.0f, 0.0f};
    float half_u = 0.5f;
    float half_v = -1.0f;
    float bottom = 0.0f;  // su base sobre la superficie del agua alli (negativa)
    float lift = 0.0f;    // y la superficie alli sobre el nivel en reposo: lo que lo levantan las olas
};

// Alturas del suelo por niveles (water::GroundMap de CramionCore): 256 x 256
// celdas de 0.5, 2 y 8 m en anillo (celda absoluta & 255), sin copiar.
inline constexpr std::uint32_t kWaterGroundLevels = 3;
inline constexpr std::uint32_t kWaterGroundSize = 256;
struct WaterGroundLevel {
    const float* heights = nullptr;  // < -9000: sin suelo
    std::int32_t corner_x = 0;
    std::int32_t corner_z = 0;
    std::uint64_t version = 0;  // cambia con sus datos
};

// Un nivel del mapa de llegada de las olas de orilla (water::ShoreLevel de CramionCore): dos capas de 256 x 256.
inline constexpr std::uint32_t kWaterShoreLevels = 2;
inline constexpr std::uint32_t kWaterShoreSize = 256;
inline constexpr std::uint32_t kWaterShoreBlocks = 16;
struct WaterShoreLevel {
    std::shared_ptr<const void> keep;        // de quien son los datos
    const std::uint16_t* texels = nullptr;   // rgba16f: llegada (s), pie (x, z), pendiente; hondura (m), mar abierto, los extremos de alrededor
    core::Vec4 window{};                     // esquina (x, z) desde el origen del agua, celda (m), 1 si vale
    std::uint64_t version = 0;
    const std::uint16_t* coast = nullptr;    // de sus 16 x 16 bloques, en cuales hay orilla con olas (nulo = puede haberla en todos)
};

struct WaterFieldDesc {
    // El agua de alrededor de la camara: altura = x * X + y * Z + z (un rio
    // baja) y su cuerpo (indice en setBodies; -1 = no hay agua cerca).
    int body = -1;
    core::Vec3 level{};
    float camera_above = 1000.0f;  // m de la camara sobre la superficie (negativo: debajo)
    float distance = 0.0f;         // m de la camara a esa agua (lejos, el mapa cercano sobra)
    bool blocks = false;           // agua de bloques: el suelo va por celdas de 1 m, sin rampas
    core::Vec2 drift{};            // corriente ahi (m/s): las ondas van con ella
    std::uint32_t steps = 0;       // pasos de las ondas en este frame
    float step_seconds = 1.0f / 60.0f;  // y lo que dura cada uno (s)
    std::vector<WaterRippleSource> sources;
    std::vector<WaterHull> hulls;
    std::array<WaterGroundLevel, kWaterGroundLevels> ground{};
    // Olas de orilla: periodo (s), altura (m), variedad y su agua (indice en setBodies; -1 = no hay).
    core::Vec4 shore{6.0f, 0.0f, 1.0f, -1.0f};
    core::Vec4 shore_more{1.0f, 1.0f, 0.0f, 0.0f};  // fuerza de la rotura y hacia donde va el oleaje (x, z)
    core::Vec2 shore_origin{};  // el origen de esa agua (x, z): de ahi salen las ventanas del mapa
    std::array<WaterShoreLevel, kWaterShoreLevels> shore_map{};
    float wake_seconds = 20.0f;  // lo que tarda en borrarse una estela (s)
};

// Lo suyo del uniforme de water_common.glsl.
struct WaterFieldUniform {
    core::Vec4 ripple{};
    std::array<core::Vec4, 3> ripple_window{};
    std::array<core::Vec4, 3> bed_window{};
    std::array<core::Vec4, 3> bed_plane{};
    core::Vec4 level{0.0f, 0.0f, 0.0f, -1.0f};
    core::Vec4 lens{};
    core::Vec4 shore{};
    core::Vec4 shore_more{};
    std::array<core::Vec4, kWaterShoreLevels> shore_window{};
    std::array<core::Vec4, kWaterShoreLevels> wash_window{};
};

class WaterField {
public:
    static constexpr std::uint32_t kMapSize = 512;
    static constexpr std::uint32_t kMapLayers = 3;
    static constexpr std::uint32_t kSolidLayers = 2;  // las dos cercanas llevan objetos
    static constexpr std::uint32_t kRippleSize = 384;
    static constexpr std::uint32_t kRippleLevels = 3;  // 5, 20 y 80 cm; la ultima, solo con estelas
    static constexpr std::uint32_t kWashSize = 256;    // la lamina de la arena: dos rejillas, de 30 cm y 1,2 m
    static constexpr std::uint32_t kWashLayers = 3;    // capas de cada una (water_wash.comp)
    static constexpr vk::Format kSolidFormat = vk::Format::eR16G16B16A16Sfloat;

    void create(const VulkanDevice& device, std::uint32_t frames);
    void destroy();
    bool ready() const { return device_ != nullptr; }

    void set(WaterFieldDesc desc) { desc_ = std::move(desc); fresh_ = true; }
    const WaterFieldDesc& desc() const { return desc_; }
    // 0 = alta, 1 = baja (el mapa cada tres frames y ondas mas sencillas), 2 = sin nada.
    void setQuality(int quality) { quality_ = quality; }
    // El oleaje que choca con lo solido: los datos del agua de cada frame (WaterPass) y el
    // desplazamiento del oceano. Una vez, tras create.
    void connectWaves(const std::vector<vk::DescriptorBufferInfo>& water, const vk::DescriptorImageInfo& ocean);
    // Altura (m) de las olas de esa agua: con ellas las ondas siguen vivas aunque nada se mueva.
    void setWaves(float height) { waves_ = height; }
    // m (en planta) de la camara a la orilla con olas mas cercana que entra en la vista; kNoCoast = no se ve ninguna, y no hay
    // nada de la orilla que calcular. Lo de alrededor de la camara cuenta aunque quede detras. `level` = la altura de esa agua.
    static constexpr float kNoCoast = 1.0e9f;
    static constexpr float kWashReach = 230.0f;  // hasta donde llega la lamina de la arena (la esquina de su rejilla grande)
    float coastInView(const core::Vec3& camera, const core::Mat4& view_projection, float level) const;
    // Los cuatro lados de una vista, como planos (a, b, c, d): dentro, a x + b y + c z + d > 0.
    static std::array<core::Vec4, 4> viewSides(const core::Mat4& view_projection);
    void setCoast(float distance) { coast_ = distance; }  // la de este frame (antes de plan)
    // Nadie ve el agua (WaterPass::setUnseen, antes de plan): las ondas se duermen al
    // cabo de unos segundos y el mapa cercano se rehace poco (lo lee la roca mojada).
    void setUnseen(bool unseen) { unseen_ = unseen; }

    // --- Cada frame, en este orden ---
    // Que ventanas del mapa tocan y como se ven desde arriba (solo las cercanas llevan objetos).
    struct MapView {
        std::uint32_t layer = 0;
        core::Mat4 view_projection = core::Mat4::identity();
        core::Vec4 range{};  // x = metros por encima del nivel, y = metros en total
        core::Vec4 window{};
        core::Vec4 plane{};
        bool objects = false;  // lo pone quien dibuja
    };
    void plan(const core::Vec3& camera, const core::Vec3& forward);
    std::vector<MapView>& views() { return views_; }
    void prepare(std::uint32_t frame);  // sube los datos de este frame (tras plan)
    vk::Image solidImage() const { return *solid_.image; }
    vk::ImageView solidView(std::uint32_t layer) const { return *solid_.layers[layer]; }
    void recordMaps(const vk::raii::CommandBuffer& cmd, std::uint32_t frame);
    void recordRipples(const vk::raii::CommandBuffer& cmd, std::uint32_t frame);

    WaterFieldUniform uniform() const;
    vk::DescriptorImageInfo rippleInfo() const;
    vk::DescriptorImageInfo bedInfo() const;
    vk::DescriptorImageInfo foamInfo() const;
    vk::DescriptorImageInfo shoreInfo() const;
    vk::DescriptorImageInfo washInfo() const;
    // La textura de espuma acaba de quedar lista: hay que volver a escribir los sets.
    bool foamJustReady();

private:
    struct Image {
        vk::raii::DeviceMemory memory{nullptr};
        vk::raii::Image image{nullptr};
        vk::raii::ImageView sampled{nullptr};
        vk::raii::ImageView storage{nullptr};
        std::vector<vk::raii::ImageView> layers;
    };
    void createImage(Image& out, vk::Format format, std::uint32_t size, std::uint32_t layers, std::uint32_t mips,
                     vk::ImageUsageFlags usage, bool array = true) const;
    void createFoam(const std::vector<std::uint8_t>& pixels, std::uint32_t size);
    void createShore();
    void recordShore(const vk::raii::CommandBuffer& cmd, std::uint32_t frame);
    void recordWash(const vk::raii::CommandBuffer& cmd, std::uint32_t frame);

    const VulkanDevice* device_ = nullptr;
    std::uint32_t frames_ = 0;
    int quality_ = 0;
    WaterFieldDesc desc_;
    bool fresh_ = false;  // desc_ es de este frame (una vista repetida no avanza las ondas)

    Image solid_;    // rgba16f, 2 capas (water_solid.frag)
    Image scratch_;  // rgba16f, 2 capas
    Image bed_;      // rgba16f, 3 capas
    Image state_;    // rgba32f, 2 capas por nivel de ondas
    Image ripples_;  // rgba16f, 2 capas con mipmaps
    Image foam_;     // rgba8 con mipmaps
    Image shore_;    // rgba16f, 2 capas por nivel del mapa de llegada
    Image wash_;     // rgba16f, 3 capas por rejilla: la lamina que sube por la arena, vista desde arriba
    std::array<core::Vec4, kWaterShoreLevels> wash_window_{};  // esquina desde el origen del agua, casilla (m), 1 si toca
    vk::raii::Sampler nearest_{nullptr};  // (solo se lee texel a texel)
    std::vector<VulkanBuffer> shore_buffers_;
    std::array<std::uint64_t, kWaterShoreLevels> shore_uploaded_{};
    std::array<bool, kWaterShoreLevels> shore_copy_{};  // toca copiarlo en este frame
    vk::raii::Sampler clamp_{nullptr};
    vk::raii::Sampler repeat_{nullptr};
    std::future<std::vector<std::uint8_t>> foam_job_;
    bool foam_new_ = false;

    ComputePass maps_pass_;
    ComputePass ripples_pass_;
    ComputePass wash_pass_;
    vk::raii::DescriptorPool pool_{nullptr};
    std::vector<vk::raii::DescriptorSet> maps_sets_;
    std::vector<vk::raii::DescriptorSet> ripples_sets_;
    std::vector<vk::raii::DescriptorSet> wash_sets_;
    std::vector<VulkanBuffer> field_buffers_;
    std::vector<VulkanBuffer> ground_buffers_;
    std::vector<std::array<std::uint64_t, kWaterGroundLevels>> ground_uploaded_;

    // Mapa del fondo.
    struct Window {
        core::Vec4 window{};  // esquina (x, z), metros por texel
        core::Vec4 plane{};
        bool valid = false;
        float age = 0.0f;  // s desde que se dibujo
        std::uint64_t ground = 0;
    };
    std::array<Window, kMapLayers> windows_{};
    std::vector<MapView> views_;
    int map_body_ = -1;

    // Ondas.
    struct Grid {
        std::int32_t corner_x = 0;
        std::int32_t corner_z = 0;
        std::uint32_t current = 0;  // capa con lo ultimo (0 o 1)
        bool placed = false;
        std::int32_t shift_x = 0;
        std::int32_t shift_z = 0;
    };
    std::array<Grid, kRippleLevels> grids_{};
    core::Vec2 drift_{};
    float calm_ = 1000.0f;  // s sin que nada mueva el agua
    float far_calm_ = 1000.0f;  // y sin que nada deje estela
    bool far_active_ = false;   // la rejilla lejana trabaja
    float waves_ = 0.0f;    // altura del oleaje (m)
    float coast_ = 0.0f;    // setCoast
    bool ripples_active_ = false;
    bool unseen_ = false;      // setUnseen
    float unseen_for_ = 0.0f;  // y desde hace cuanto (s)
    std::chrono::steady_clock::time_point planned_{};
    int ripple_body_ = -1;
    bool pending_step_ = false;
};

}  // namespace cramion::gfx

#endif  // CRAMION_VK_WATER_FIELD_H
