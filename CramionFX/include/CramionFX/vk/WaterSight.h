#ifndef CRAMION_VK_WATER_SIGHT_H
#define CRAMION_VK_WATER_SIGHT_H

// Se ve algo de agua en este cuadro? (Cramion 4.2)
//
// El agua cuesta lo mismo aunque la tape una ciudad entera: copia la escena y
// su profundidad, mueve 300.000 triangulos de mar y simula el oleaje. Aqui la
// GPU mira, en la profundidad recien dibujada, si el rayo de algun pixel llega a
// cruzar el agua (water_seen.comp). Lo del agua se graba siempre, entre begin()
// y end(), y con un cero la propia GPU se lo salta entero
// (VK_EXT_conditional_rendering). Sin cuadros de retraso: al girar hacia el mar,
// el mar sale en ese mismo cuadro.
//
// La CPU se entera dos cuadros despues; con eso se ahorra el oleaje (hidden()).

#include "CramionFX/core/Math.h"
#include "CramionFX/vk/ComputePass.h"
#include "CramionFX/vk/VulkanBuffer.h"
#include "CramionFX/vk/VulkanCommon.h"

#include <cstdint>
#include <span>
#include <vector>

namespace cramion::gfx {

class VulkanDevice;
class VulkanImage;

class WaterSight {
public:
    // Donde puede haber agua (en la escena de ahora).
    struct Box {
        core::Vec4 center{};  // xyz, w = coseno del giro en Y
        core::Vec4 half{};    // medio tamano, w = seno
    };
    static constexpr std::uint32_t kMaxBoxes = 64;
    struct Places {
        static constexpr float kNoSea = -1.0e9f;
        float sea = kNoSea;      // lo que se vea por debajo de esta altura, a traves del mar (m)
        std::vector<Box> boxes;  // lagos y rios
    };
    // Lo que se ensancha una caja a esa distancia de la camara: medio bloque de
    // 4 x 4 pixeles (water_seen.comp los mira de una vez), en diagonal.
    static constexpr float kBlockPixels = 2.9f;

    // No hace nada sin VK_EXT_conditional_rendering: available() = false.
    void create(const VulkanDevice& device, std::uint32_t frames_in_flight);
    void destroy();
    bool available() const { return !sets_.empty(); }

    // Las imagenes del cuadro. Con la GPU parada (al crearlas o cambiar de tamano).
    void setTargets(const VulkanDevice& device, std::span<const vk::Buffer> cameras, vk::DeviceSize camera_size,
                    vk::Sampler sampler, const VulkanImage& depth, const VulkanImage& scene, const VulkanImage& copy);
    bool ready() const { return targets_; }

    // Al empezar el cuadro, con la fence de este hueco ya esperada: lee lo que
    // conto la ultima vez y pone el resultado a cero.
    void start(const vk::raii::CommandBuffer& cmd, std::uint32_t frame);
    // Dos lecturas seguidas sin un pixel de agua.
    bool hidden() const { return hidden_frames_ >= 2; }

    // La mirada, con la profundidad ya como textura.
    void look(const vk::raii::CommandBuffer& cmd, std::uint32_t frame, const Places& places);
    // Lo que se grabe entre medias (dibujos y dispatch), solo si se ve agua.
    void begin(const vk::raii::CommandBuffer& cmd) const;
    void end(const vk::raii::CommandBuffer& cmd) const;
    // La escena a su copia, con `levels` mipmaps. La escena, en solo lectura; la
    // copia, en General.
    void copyScene(const vk::raii::CommandBuffer& cmd, std::uint32_t levels) const;

private:
    static constexpr std::uint32_t kLevels = 7;  // los de la copia (VulkanRenderer::createPostTargets)

    ComputePass look_pass_;
    ComputePass copy_pass_;
    vk::raii::DescriptorPool pool_{nullptr};
    std::vector<vk::raii::DescriptorSet> sets_;       // por cuadro en vuelo
    std::vector<vk::raii::DescriptorSet> copy_sets_;  // las dos pasadas de la copia
    std::vector<vk::raii::ImageView> copy_levels_;
    vk::Image copy_image_{};
    std::vector<VulkanBuffer> boxes_;    // por cuadro en vuelo
    std::vector<VulkanBuffer> answers_;  // para la CPU, por cuadro en vuelo
    std::vector<std::uint8_t> asked_;    // con respuesta por leer
    VulkanBuffer seen_;
    vk::Extent2D extent_{};
    std::uint32_t levels_ = 1;
    std::uint32_t hidden_frames_ = 0;
    bool targets_ = false;
};

}  // namespace cramion::gfx

#endif  // CRAMION_VK_WATER_SIGHT_H
