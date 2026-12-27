#include "CramionFX/vk/VulkanCompat.h"
#include "CramionFX/vk/TransparentFog.h"

#include "CramionFX/vk/VulkanDevice.h"

#include <array>

namespace cramion::gfx {

vk::raii::DescriptorSetLayout TransparentFog::createSetLayout(const VulkanDevice& device) {
    const auto stage = vk::ShaderStageFlagBits::eFragment;
    // Primero los del modo compatible (bindingCount).
    const std::array<vk::DescriptorSetLayoutBinding, 6> bindings = {{
        {kFogBinding, vk::DescriptorType::eUniformBuffer, 1, stage},
        {kSkyBinding, vk::DescriptorType::eUniformBuffer, 1, stage},
        {kCloudBinding, vk::DescriptorType::eCombinedImageSampler, 1, stage},
        {kFroxelBinding, vk::DescriptorType::eCombinedImageSampler, 1, stage},
        {kCloudShadowBinding, vk::DescriptorType::eCombinedImageSampler, 1, stage},
        {kFireBinding, vk::DescriptorType::eCombinedImageSampler, 1, stage},
    }};
    vk::DescriptorSetLayoutCreateInfo info{};
    info.bindingCount = bindingCount(device.compatMode());
    info.pBindings = bindings.data();
    return vk::raii::DescriptorSetLayout(device.handle(), info);
}

void TransparentFog::create(const VulkanDevice& device, std::uint32_t frames_in_flight) {
    destroy();
    compat_ = device.compatMode();
    set_layout_ = createSetLayout(device);

    const std::array<vk::DescriptorPoolSize, 2> sizes = {{
        {vk::DescriptorType::eUniformBuffer, 2 * frames_in_flight},
        {vk::DescriptorType::eCombinedImageSampler, (compat_ ? 1 : 4) * frames_in_flight},
    }};
    vk::DescriptorPoolCreateInfo pool_info{};
    pool_info.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet;
    pool_info.maxSets = frames_in_flight;
    pool_info.setPoolSizes(sizes);
    pool_ = vk::raii::DescriptorPool(device.handle(), pool_info);

    const std::vector<vk::DescriptorSetLayout> layouts(frames_in_flight, *set_layout_);
    vk::DescriptorSetAllocateInfo alloc{};
    alloc.descriptorPool = *pool_;
    alloc.setSetLayouts(layouts);
    vk::raii::DescriptorSets sets(device.handle(), alloc);
    sets_.clear();
    for (auto& s : sets) sets_.push_back(std::move(s));

    // Por frame: lo escribe la CPU en updateUniforms (una vista por hueco).
    buffers_.resize(frames_in_flight);
    const GpuTransparentFog empty{};
    for (std::uint32_t i = 0; i < frames_in_flight; ++i) {
        buffers_[i].create(device, sizeof(GpuTransparentFog), vk::BufferUsageFlagBits::eUniformBuffer,
                           vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
        buffers_[i].write(&empty, sizeof(empty));
        const vk::DescriptorBufferInfo info{*buffers_[i].handle(), 0, sizeof(GpuTransparentFog)};
        vk::WriteDescriptorSet write{};
        write.dstSet = *sets_[i];
        write.dstBinding = kFogBinding;
        write.descriptorType = vk::DescriptorType::eUniformBuffer;
        write.setBufferInfo(info);
        device.handle().updateDescriptorSets(write, nullptr);
    }
}

void TransparentFog::destroy() {
    for (VulkanBuffer& buffer : buffers_) buffer.destroy();
    buffers_.clear();
    sets_.clear();
    pool_ = nullptr;
    set_layout_ = nullptr;
}

void TransparentFog::write(std::uint32_t frame, const GpuTransparentFog& data) const {
    if (frame < buffers_.size() && buffers_[frame].isValid()) buffers_[frame].write(&data, sizeof(data));
}

void TransparentFog::bindSky(const VulkanDevice& device, vk::Buffer irradiance) {
    for (const vk::raii::DescriptorSet& set : sets_) {
        // 9 coeficientes vec4 (std140 = std430 para un vector de vec4).
        const vk::DescriptorBufferInfo info{irradiance, 0, 9 * sizeof(core::Vec4)};
        vk::WriteDescriptorSet write{};
        write.dstSet = *set;
        write.dstBinding = kSkyBinding;
        write.descriptorType = vk::DescriptorType::eUniformBuffer;
        write.setBufferInfo(info);
        device.handle().updateDescriptorSets(write, nullptr);
    }
}

void TransparentFog::bindClouds(const VulkanDevice& device, const vk::raii::Sampler& sampler, vk::ImageView clouds,
                                vk::ImageView shadow) const {
    const vk::DescriptorImageInfo clouds_info{*sampler, clouds, vk::ImageLayout::eGeneral};
    const vk::DescriptorImageInfo shadow_info{*sampler, shadow, vk::ImageLayout::eGeneral};
    for (const vk::raii::DescriptorSet& set : sets_) {
        std::array<vk::WriteDescriptorSet, 2> writes{};
        writes[0].dstBinding = kCloudBinding;
        writes[0].setImageInfo(clouds_info);
        writes[1].dstBinding = kCloudShadowBinding;
        writes[1].setImageInfo(shadow_info);
        for (vk::WriteDescriptorSet& write : writes) {
            write.dstSet = *set;
            write.descriptorType = vk::DescriptorType::eCombinedImageSampler;
        }
        // (Sin la sombra en el modo compatible: su set no la lleva.)
        const vk::ArrayProxy<const vk::WriteDescriptorSet> used(compat_ ? 1u : 2u, writes.data());
        device.handle().updateDescriptorSets(used, nullptr);
    }
}

void TransparentFog::bindFire(const VulkanDevice& device, std::uint32_t frame, vk::Sampler sampler, vk::ImageView fire) const {
    if (compat_ || frame >= sets_.size()) return;
    const vk::DescriptorImageInfo info{sampler, fire, vk::ImageLayout::eGeneral};
    vk::WriteDescriptorSet write{};
    write.dstSet = *sets_[frame];
    write.dstBinding = kFireBinding;
    write.descriptorType = vk::DescriptorType::eCombinedImageSampler;
    write.setImageInfo(info);
    device.handle().updateDescriptorSets(write, nullptr);
}

void TransparentFog::bindVolume(const VulkanDevice& device, const vk::raii::Sampler& sampler,
                                const vk::raii::ImageView& view) {
    if (compat_) return;
    for (const vk::raii::DescriptorSet& set : sets_) {
        const vk::DescriptorImageInfo info{*sampler, *view, vk::ImageLayout::eGeneral};
        vk::WriteDescriptorSet write{};
        write.dstSet = *set;
        write.dstBinding = kFroxelBinding;
        write.descriptorType = vk::DescriptorType::eCombinedImageSampler;
        write.setImageInfo(info);
        device.handle().updateDescriptorSets(write, nullptr);
    }
}

}  // namespace cramion::gfx
