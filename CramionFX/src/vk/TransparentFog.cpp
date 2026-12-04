#include "CramionFX/vk/VulkanCompat.h"
#include "CramionFX/vk/TransparentFog.h"

#include "CramionFX/vk/VulkanDevice.h"

#include <array>
#include <exception>

namespace cramion::gfx {

namespace {

void imageBarrier(const vk::raii::CommandBuffer& cmd, vk::Image image, vk::ImageLayout from, vk::ImageLayout to,
                  vk::PipelineStageFlags2 src_stage, vk::AccessFlags2 src_access, vk::PipelineStageFlags2 dst_stage,
                  vk::AccessFlags2 dst_access) {
    vk::ImageMemoryBarrier2 barrier{};
    barrier.srcStageMask = src_stage;
    barrier.srcAccessMask = src_access;
    barrier.dstStageMask = dst_stage;
    barrier.dstAccessMask = dst_access;
    barrier.oldLayout = from;
    barrier.newLayout = to;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
    vk::DependencyInfo dependency{};
    dependency.setImageMemoryBarriers(barrier);
    compat::pipelineBarrier(cmd, dependency);
}

// Los tipos de los bindings 0-9 de volumetric.frag (VulkanRenderer.cpp,
// volumetric_bindings) y el volumen de salida.
constexpr std::array<vk::DescriptorType, TransparentFog::kFroxelImageBinding + 1> kFroxelBindings = {
    vk::DescriptorType::eUniformBuffer,        vk::DescriptorType::eUniformBuffer,
    vk::DescriptorType::eUniformBuffer,        vk::DescriptorType::eCombinedImageSampler,
    vk::DescriptorType::eCombinedImageSampler, vk::DescriptorType::eCombinedImageSampler,
    vk::DescriptorType::eCombinedImageSampler, vk::DescriptorType::eUniformBuffer,
    vk::DescriptorType::eStorageBuffer,        vk::DescriptorType::eUniformBuffer,
    vk::DescriptorType::eStorageImage};

}  // namespace

vk::raii::DescriptorSetLayout TransparentFog::createSetLayout(const VulkanDevice& device) {
    const auto stage = vk::ShaderStageFlagBits::eFragment;
    const std::array<vk::DescriptorSetLayoutBinding, 3> bindings = {{
        {kFogBinding, vk::DescriptorType::eUniformBuffer, 1, stage},
        {kSkyBinding, vk::DescriptorType::eUniformBuffer, 1, stage},
        {kFroxelBinding, vk::DescriptorType::eCombinedImageSampler, 1, stage},
    }};
    vk::DescriptorSetLayoutCreateInfo info{};
    info.bindingCount = bindingCount(device.compatMode());
    info.pBindings = bindings.data();
    return vk::raii::DescriptorSetLayout(device.handle(), info);
}

TransparentFog::Volume TransparentFog::createVolume(const VulkanDevice& device, std::uint32_t width,
                                                    std::uint32_t height, std::uint32_t depth) const {
    Volume volume;
    vk::ImageCreateInfo info{};
    info.imageType = vk::ImageType::e3D;
    info.format = kFroxelFormat;
    info.extent = vk::Extent3D{width, height, depth};
    info.mipLevels = 1;
    info.arrayLayers = 1;
    info.samples = vk::SampleCountFlagBits::e1;
    info.tiling = vk::ImageTiling::eOptimal;
    info.usage = vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled |
                 vk::ImageUsageFlagBits::eTransferDst;
    info.initialLayout = vk::ImageLayout::eUndefined;
    volume.image = vk::raii::Image(device.handle(), info);

    const vk::MemoryRequirements requirements = volume.image.getMemoryRequirements();
    vk::MemoryAllocateInfo allocate_info{};
    allocate_info.allocationSize = requirements.size;
    allocate_info.memoryTypeIndex =
        device.findMemoryType(requirements.memoryTypeBits, vk::MemoryPropertyFlagBits::eDeviceLocal);
    volume.memory = vk::raii::DeviceMemory(device.handle(), allocate_info);
    volume.image.bindMemory(*volume.memory, 0);

    vk::ImageViewCreateInfo view_info{};
    view_info.image = *volume.image;
    view_info.viewType = vk::ImageViewType::e3D;
    view_info.format = kFroxelFormat;
    view_info.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
    volume.view = vk::raii::ImageView(device.handle(), view_info);

    // Vacio (nada dispersado, transmitancia 1) y en General: lo escribe el
    // compute y lo leen los fragment shaders sin cambiar de layout.
    const vk::Image image = *volume.image;
    device.submitOneTime([&](const vk::raii::CommandBuffer& cmd) {
        imageBarrier(cmd, image, vk::ImageLayout::eUndefined, vk::ImageLayout::eGeneral,
                     vk::PipelineStageFlagBits2::eTopOfPipe, vk::AccessFlagBits2::eNone,
                     vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferWrite);
        const vk::ImageSubresourceRange range{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
        cmd.clearColorImage(image, vk::ImageLayout::eGeneral, vk::ClearColorValue{0.0f, 0.0f, 0.0f, 1.0f}, range);
        imageBarrier(cmd, image, vk::ImageLayout::eGeneral, vk::ImageLayout::eGeneral,
                     vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferWrite,
                     vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eComputeShader,
                     vk::AccessFlagBits2::eShaderSampledRead | vk::AccessFlagBits2::eShaderStorageWrite);
    });
    return volume;
}

void TransparentFog::create(const VulkanDevice& device, std::uint32_t frames_in_flight) {
    destroy();
    compat_ = device.compatMode();
    set_layout_ = createSetLayout(device);

    const std::array<vk::DescriptorPoolSize, 2> sizes = {{
        {vk::DescriptorType::eUniformBuffer, 2 * frames_in_flight},
        {vk::DescriptorType::eCombinedImageSampler, frames_in_flight},
    }};
    vk::DescriptorPoolCreateInfo pool_info{};
    pool_info.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet;
    pool_info.maxSets = frames_in_flight;
    pool_info.poolSizeCount = compat_ ? 1u : 2u;
    pool_info.pPoolSizes = sizes.data();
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

    if (!compat_) {
        vk::SamplerCreateInfo sampler_info{};
        sampler_info.magFilter = vk::Filter::eLinear;
        sampler_info.minFilter = vk::Filter::eLinear;
        sampler_info.mipmapMode = vk::SamplerMipmapMode::eNearest;
        sampler_info.addressModeU = vk::SamplerAddressMode::eClampToEdge;
        sampler_info.addressModeV = vk::SamplerAddressMode::eClampToEdge;
        sampler_info.addressModeW = vk::SamplerAddressMode::eClampToEdge;
        sampler_ = vk::raii::Sampler(device.handle(), sampler_info);
        empty_volume_ = createVolume(device, 1, 1, 1);
        writeVolumeDescriptors(device);
    }
}

void TransparentFog::destroy() {
    froxel_sets_.clear();
    froxel_pool_ = nullptr;
    froxel_pass_.destroy();
    // Vista, imagen y memoria, en ese orden (asignar un Volume vacio liberaria
    // antes la memoria, que es su primer miembro).
    for (Volume* volume : {&froxels_, &empty_volume_}) {
        volume->view = nullptr;
        volume->image = nullptr;
        volume->memory = nullptr;
    }
    froxel_ready_ = false;
    sampler_ = nullptr;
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

void TransparentFog::writeVolumeDescriptors(const VulkanDevice& device) const {
    if (compat_) return;
    const Volume& volume = froxel_ready_ ? froxels_ : empty_volume_;
    for (const vk::raii::DescriptorSet& set : sets_) {
        const vk::DescriptorImageInfo info{*sampler_, *volume.view, vk::ImageLayout::eGeneral};
        vk::WriteDescriptorSet write{};
        write.dstSet = *set;
        write.dstBinding = kFroxelBinding;
        write.descriptorType = vk::DescriptorType::eCombinedImageSampler;
        write.setImageInfo(info);
        device.handle().updateDescriptorSets(write, nullptr);
    }
}

bool TransparentFog::ensureFroxels(const VulkanDevice& device) {
    if (froxel_ready_) return true;
    if (compat_ || sets_.empty()) return false;
    try {
        ComputePassDesc desc{};
        desc.shader = "volumetric_froxels.comp.spv";
        desc.bindings = kFroxelBindings;
        desc.push_constant_size = sizeof(GpuFroxelPush);
        froxel_pass_.create(device, desc);
    } catch (const std::exception&) {
        // Instalacion sin el shader: se queda en la niebla analitica.
        froxel_pass_.destroy();
        return false;
    }
    const std::uint32_t frames = static_cast<std::uint32_t>(sets_.size());
    const std::array<vk::DescriptorPoolSize, 4> sizes = {{
        {vk::DescriptorType::eUniformBuffer, 5 * frames},
        {vk::DescriptorType::eCombinedImageSampler, 4 * frames},
        {vk::DescriptorType::eStorageBuffer, frames},
        {vk::DescriptorType::eStorageImage, frames},
    }};
    vk::DescriptorPoolCreateInfo pool_info{};
    pool_info.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet;
    pool_info.maxSets = frames;
    pool_info.setPoolSizes(sizes);
    froxel_pool_ = vk::raii::DescriptorPool(device.handle(), pool_info);
    const std::vector<vk::DescriptorSetLayout> layouts(frames, *froxel_pass_.descriptorSetLayout());
    vk::DescriptorSetAllocateInfo alloc{};
    alloc.descriptorPool = *froxel_pool_;
    alloc.setSetLayouts(layouts);
    vk::raii::DescriptorSets sets(device.handle(), alloc);
    froxel_sets_.clear();
    for (auto& s : sets) froxel_sets_.push_back(std::move(s));

    froxels_ = createVolume(device, kFroxelWidth, kFroxelHeight, kFroxelSlices);
    device.setObjectName(*froxels_.image, "Froxels de la niebla");
    for (const vk::raii::DescriptorSet& set : froxel_sets_) {
        const vk::DescriptorImageInfo info{vk::Sampler{}, *froxels_.view, vk::ImageLayout::eGeneral};
        vk::WriteDescriptorSet write{};
        write.dstSet = *set;
        write.dstBinding = kFroxelImageBinding;
        write.descriptorType = vk::DescriptorType::eStorageImage;
        write.setImageInfo(info);
        device.handle().updateDescriptorSets(write, nullptr);
    }
    froxel_ready_ = true;
    writeVolumeDescriptors(device);
    return true;
}

void TransparentFog::recordFroxels(const VulkanDevice& device, const vk::raii::CommandBuffer& cmd,
                                   std::uint32_t frame, vk::DescriptorSet volumetric_set,
                                   const GpuFroxelPush& push) const {
    if (!froxel_ready_ || frame >= froxel_sets_.size() || !volumetric_set) return;
    // Las mismas luces, sombras y volumenes que la luz volumetrica de este
    // frame: se copian del set de volumetric.frag (hueco ya libre: su fence
    // se espero al empezar el frame).
    std::array<vk::CopyDescriptorSet, TransparentFog::kFroxelImageBinding> copies{};
    for (std::uint32_t b = 0; b < kFroxelImageBinding; ++b) {
        copies[b].srcSet = volumetric_set;
        copies[b].srcBinding = b;
        copies[b].dstSet = *froxel_sets_[frame];
        copies[b].dstBinding = b;
        copies[b].descriptorCount = 1;
    }
    device.handle().updateDescriptorSets(nullptr, copies);

    const vk::Image image = *froxels_.image;
    {
        // Lo que lee el compute y escribieron otros antes: los mapas de
        // sombras (depth) y los armonicos del cielo (IblProbe, compute). Sus
        // barreras solo los dejan visibles a los fragment shaders (las de las
        // sombras locales, con el cambio de layout): con el fragment shader
        // en el origen esta barrera se encadena a ellas.
        vk::MemoryBarrier2 inputs{};
        inputs.srcStageMask = vk::PipelineStageFlagBits2::eEarlyFragmentTests |
                              vk::PipelineStageFlagBits2::eLateFragmentTests |
                              vk::PipelineStageFlagBits2::eFragmentShader |
                              vk::PipelineStageFlagBits2::eComputeShader;
        inputs.srcAccessMask =
            vk::AccessFlagBits2::eDepthStencilAttachmentWrite | vk::AccessFlagBits2::eShaderStorageWrite;
        inputs.dstStageMask = vk::PipelineStageFlagBits2::eComputeShader;
        inputs.dstAccessMask = vk::AccessFlagBits2::eShaderSampledRead | vk::AccessFlagBits2::eShaderStorageRead;
        // El volumen: lo leyeron los transparentes de la vista anterior.
        vk::ImageMemoryBarrier2 volume{};
        volume.srcStageMask = vk::PipelineStageFlagBits2::eFragmentShader;
        volume.srcAccessMask = vk::AccessFlagBits2::eShaderSampledRead;
        volume.dstStageMask = vk::PipelineStageFlagBits2::eComputeShader;
        volume.dstAccessMask = vk::AccessFlagBits2::eShaderStorageWrite;
        volume.oldLayout = vk::ImageLayout::eGeneral;
        volume.newLayout = vk::ImageLayout::eGeneral;
        volume.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        volume.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        volume.image = image;
        volume.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
        vk::DependencyInfo dependency{};
        dependency.setMemoryBarriers(inputs);
        dependency.setImageMemoryBarriers(volume);
        compat::pipelineBarrier(cmd, dependency);
    }
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *froxel_pass_.pipeline());
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *froxel_pass_.layout(), 0, *froxel_sets_[frame], nullptr);
    cmd.pushConstants<GpuFroxelPush>(*froxel_pass_.layout(), vk::ShaderStageFlagBits::eCompute, 0, push);
    cmd.dispatch((kFroxelWidth + 7) / 8, (kFroxelHeight + 7) / 8, 1);
    imageBarrier(cmd, image, vk::ImageLayout::eGeneral, vk::ImageLayout::eGeneral,
                 vk::PipelineStageFlagBits2::eComputeShader, vk::AccessFlagBits2::eShaderStorageWrite,
                 vk::PipelineStageFlagBits2::eFragmentShader, vk::AccessFlagBits2::eShaderSampledRead);
}

}  // namespace cramion::gfx
