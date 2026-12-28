#ifndef CRAMION_VK_WEAPON_TRAIL_PASS_H
#define CRAMION_VK_WEAPON_TRAIL_PASS_H

#include "CramionFX/core/Math.h"
#include "CramionFX/vk/VulkanBuffer.h"

#include <vulkan/vulkan_raii.hpp>

#include <cstdint>
#include <vector>

namespace cramion::gfx {

class VulkanDevice;

// Un vertice de la estela de un arma (weapon_trail.vert).
struct WeaponTrailVertex {
    core::Vec3 position{};
    float age = 0.0f;  // 0 = recien cortado, 1 = deshecho
    core::Vec3 color{1.0f, 1.0f, 1.0f};
    float across = 0.0f;    // 0 = empunadura, 1 = punta
    float along = 0.0f;     // m que lleva recorridos la punta
    float strength = 0.0f;  // 0..1
    float style = 0.0f;     // 0 acero, 1 energia, 2 fuego, 3 hielo
    float distortion = 0.0f;
    float seed = 0.0f;
};

// Las estelas de las armas (componente WeaponTrail): sobre la imagen HDR tras la iluminacion, con el depth de la escena en
// solo lectura, y otra vez en el buffer de distorsion, para que el aire cortado tuerza lo de detras.
class WeaponTrailPass {
public:
    void create(const VulkanDevice& device, vk::Format color_format, vk::Format distortion_format, vk::Format depth_format,
                std::uint32_t frames_in_flight);
    void destroy();
    bool isValid() const { return *color_pipeline_ != VK_NULL_HANDLE; }

    void prepare(const VulkanDevice& device, std::uint32_t frame, const std::vector<WeaponTrailVertex>& vertices);
    bool hasDistortion(std::uint32_t frame) const { return frame < frames_.size() && frames_[frame].distorts; }
    void record(const vk::raii::CommandBuffer& cmd, std::uint32_t frame, vk::Extent2D viewport,
                const core::Mat4& view_projection, const core::Vec3& light, float seconds, bool distortion) const;

private:
    vk::raii::Pipeline createPipeline(const VulkanDevice& device, vk::Format format, vk::Format depth_format,
                                      bool distortion) const;

    struct Frame {
        VulkanBuffer buffer;
        std::uint32_t count = 0;
        bool distorts = false;
    };
    vk::raii::PipelineLayout layout_{nullptr};
    vk::raii::Pipeline color_pipeline_{nullptr};
    vk::raii::Pipeline distortion_pipeline_{nullptr};
    std::vector<Frame> frames_;
};

}  // namespace cramion::gfx

#endif  // CRAMION_VK_WEAPON_TRAIL_PASS_H
