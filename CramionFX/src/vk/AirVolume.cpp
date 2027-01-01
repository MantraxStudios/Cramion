#include "CramionFX/vk/VulkanCompat.h"
#include "CramionFX/vk/PipelineBatch.h"
#include "CramionFX/vk/AirVolume.h"

#include "CramionFX/vk/GpuTypes.h"
#include "CramionFX/vk/VulkanDevice.h"

#include <algorithm>
#include <cmath>
#include <exception>
#include <iostream>

namespace cramion::gfx {

namespace {

constexpr vk::ImageSubresourceRange kWholeVolume{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};

// El volumen vive siempre en General: lo escribe el compute y lo leen los
// fragment shaders sin cambiar de layout.
vk::ImageMemoryBarrier2 volumeBarrier(vk::Image image, vk::ImageLayout from, vk::PipelineStageFlags2 src_stage,
                                      vk::AccessFlags2 src_access, vk::PipelineStageFlags2 dst_stage,
                                      vk::AccessFlags2 dst_access) {
    vk::ImageMemoryBarrier2 barrier{};
    barrier.srcStageMask = src_stage;
    barrier.srcAccessMask = src_access;
    barrier.dstStageMask = dst_stage;
    barrier.dstAccessMask = dst_access;
    barrier.oldLayout = from;
    barrier.newLayout = vk::ImageLayout::eGeneral;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange = kWholeVolume;
    return barrier;
}

constexpr std::array<vk::DescriptorType, 19> kBindings = {
    vk::DescriptorType::eUniformBuffer,         // 0 camara
    vk::DescriptorType::eUniformBuffer,         // 1 luces
    vk::DescriptorType::eUniformBuffer,         // 2 cascadas
    vk::DescriptorType::eCombinedImageSampler,  // 3 su mapa
    vk::DescriptorType::eCombinedImageSampler,  // 4 profundidad
    vk::DescriptorType::eCombinedImageSampler,  // 5 sombras de los focos
    vk::DescriptorType::eCombinedImageSampler,  // 6 sombras de las puntuales
    vk::DescriptorType::eUniformBuffer,         // 7 sus matrices
    vk::DescriptorType::eStorageBuffer,         // 8 armonicos del cielo
    vk::DescriptorType::eUniformBuffer,         // 9 volumenes de niebla
    vk::DescriptorType::eStorageImage,          // 10 integrado
    vk::DescriptorType::eStorageImage,          // 11 historia que se escribe
    vk::DescriptorType::eCombinedImageSampler,  // 12 historia que se lee
    vk::DescriptorType::eCombinedImageSampler,  // 13 ruido
    vk::DescriptorType::eUniformBuffer,         // 14 GpuAirVolume
    vk::DescriptorType::eCombinedImageSampler,  // 15 GI
    vk::DescriptorType::eCombinedImageSampler,  // 16 lo mas lejano de cada columna
    vk::DescriptorType::eCombinedImageSampler,  // 17 cielo en todas direcciones
    vk::DescriptorType::eCombinedImageSampler,  // 18 sombra de las nubes
};
constexpr std::array<vk::DescriptorType, 2> kLimitsBindings = {vk::DescriptorType::eCombinedImageSampler,
                                                               vk::DescriptorType::eStorageImage};

void writeImage(const VulkanDevice& device, vk::DescriptorSet set, std::uint32_t binding, vk::DescriptorType type,
                vk::Sampler sampler, vk::ImageView view) {
    const vk::DescriptorImageInfo info{sampler, view, vk::ImageLayout::eGeneral};
    vk::WriteDescriptorSet write{};
    write.dstSet = set;
    write.dstBinding = binding;
    write.descriptorType = type;
    write.setImageInfo(info);
    device.handle().updateDescriptorSets(write, nullptr);
}

}  // namespace

vk::Extent2D AirVolume::columnsFor(vk::Extent2D render_extent) {
    const float width = static_cast<float>(std::max(render_extent.width, 1u));
    const float height = static_cast<float>(std::max(render_extent.height, 1u));
    // A mas de kMaxColumns, columnas mas grandes en vez de mas columnas: el
    // coste no crece con la resolucion.
    const float cell = std::max(static_cast<float>(kCellPixels), std::max(width, height) / static_cast<float>(kMaxColumns));
    return vk::Extent2D{std::max(static_cast<std::uint32_t>(std::lround(width / cell)), 8u),
                        std::max(static_cast<std::uint32_t>(std::lround(height / cell)), 8u)};
}

AirVolume::Volume AirVolume::createVolume(const VulkanDevice& device, vk::Extent3D extent, vk::Format format,
                                          bool clear) {
    Volume volume;
    vk::ImageCreateInfo info{};
    info.imageType = vk::ImageType::e3D;
    info.format = format;
    info.extent = extent;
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
    // Se usa en cada frame: con la memoria de video llena, lo ultimo que puede salir.
    const vk::MemoryPriorityAllocateInfoEXT priority{1.0f};
    if (device.memoryPrioritySupported()) allocate_info.pNext = &priority;
    volume.memory = vk::raii::DeviceMemory(device.handle(), allocate_info);
    volume.image.bindMemory(*volume.memory, 0);

    vk::ImageViewCreateInfo view_info{};
    view_info.image = *volume.image;
    view_info.viewType = vk::ImageViewType::e3D;
    view_info.format = format;
    view_info.subresourceRange = kWholeVolume;
    volume.view = vk::raii::ImageView(device.handle(), view_info);

    // Vacio (nada dispersado, transmitancia 1).
    const vk::Image image = *volume.image;
    device.submitOneTime([&](const vk::raii::CommandBuffer& cmd) {
        const auto readers = vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eComputeShader;
        const auto access = vk::AccessFlagBits2::eShaderSampledRead | vk::AccessFlagBits2::eShaderStorageWrite;
        vk::DependencyInfo dependency{};
        if (clear) {
            const vk::ImageMemoryBarrier2 before =
                volumeBarrier(image, vk::ImageLayout::eUndefined, vk::PipelineStageFlagBits2::eTopOfPipe,
                              vk::AccessFlagBits2::eNone, vk::PipelineStageFlagBits2::eTransfer,
                              vk::AccessFlagBits2::eTransferWrite);
            dependency.setImageMemoryBarriers(before);
            compat::pipelineBarrier(cmd, dependency);
            cmd.clearColorImage(image, vk::ImageLayout::eGeneral, vk::ClearColorValue{0.0f, 0.0f, 0.0f, 1.0f},
                                kWholeVolume);
            const vk::ImageMemoryBarrier2 after =
                volumeBarrier(image, vk::ImageLayout::eGeneral, vk::PipelineStageFlagBits2::eTransfer,
                              vk::AccessFlagBits2::eTransferWrite, readers, access);
            dependency.setImageMemoryBarriers(after);
            compat::pipelineBarrier(cmd, dependency);
        } else {
            const vk::ImageMemoryBarrier2 to_general =
                volumeBarrier(image, vk::ImageLayout::eUndefined, vk::PipelineStageFlagBits2::eTopOfPipe,
                              vk::AccessFlagBits2::eNone, readers, access);
            dependency.setImageMemoryBarriers(to_general);
            compat::pipelineBarrier(cmd, dependency);
        }
    });
    return volume;
}

void AirVolume::create(const VulkanDevice& device, std::uint32_t frames_in_flight) {
    destroy();
    if (device.compatMode()) return;  // alli no hay luz volumetrica: solo la niebla analitica

    vk::SamplerCreateInfo sampler_info{};
    sampler_info.magFilter = vk::Filter::eLinear;
    sampler_info.minFilter = vk::Filter::eLinear;
    sampler_info.mipmapMode = vk::SamplerMipmapMode::eNearest;
    sampler_info.addressModeU = vk::SamplerAddressMode::eClampToEdge;
    sampler_info.addressModeV = vk::SamplerAddressMode::eClampToEdge;
    sampler_info.addressModeW = vk::SamplerAddressMode::eClampToEdge;
    sampler_ = vk::raii::Sampler(device.handle(), sampler_info);
    sampler_info.addressModeU = vk::SamplerAddressMode::eRepeat;
    sampler_info.addressModeV = vk::SamplerAddressMode::eRepeat;
    sampler_info.addressModeW = vk::SamplerAddressMode::eRepeat;
    noise_sampler_ = vk::raii::Sampler(device.handle(), sampler_info);
    empty_ = createVolume(device, vk::Extent3D{1, 1, 1 + kExtraPlanes}, kFormat, true);

    try {
        const PipelineBatch::Optional optional([this] { giveUp(); });
        ComputePassDesc desc{};
        desc.shader = "volumetric_froxels.comp.spv";
        desc.bindings = kBindings;
        desc.push_constant_size = sizeof(GpuVolumetricPush);
        pass_.create(device, desc);
        ComputePassDesc limits{};
        limits.shader = "air_limits.comp.spv";
        limits.bindings = kLimitsBindings;
        limits_pass_.create(device, limits);
    } catch (const std::exception& e) {
        // Instalacion sin el sombreador: la niebla analitica de siempre.
        std::cerr << "[Vulkan] Sin el volumen del aire (volumetric_froxels.comp): " << e.what() << "\n";
        pass_.destroy();
        limits_pass_.destroy();
        return;
    }

    const std::array<vk::DescriptorPoolSize, 4> sizes = {{
        {vk::DescriptorType::eUniformBuffer, 6 * frames_in_flight},
        {vk::DescriptorType::eCombinedImageSampler, 10 * frames_in_flight + 1},
        {vk::DescriptorType::eStorageBuffer, frames_in_flight},
        {vk::DescriptorType::eStorageImage, 2 * frames_in_flight + 1},
    }};
    vk::DescriptorPoolCreateInfo pool_info{};
    pool_info.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet;
    pool_info.maxSets = frames_in_flight + 1;
    pool_info.setPoolSizes(sizes);
    pool_ = vk::raii::DescriptorPool(device.handle(), pool_info);
    std::vector<vk::DescriptorSetLayout> layouts(frames_in_flight, *pass_.descriptorSetLayout());
    layouts.push_back(*limits_pass_.descriptorSetLayout());
    vk::DescriptorSetAllocateInfo alloc{};
    alloc.descriptorPool = *pool_;
    alloc.setSetLayouts(layouts);
    vk::raii::DescriptorSets sets(device.handle(), alloc);
    limits_set_ = std::move(sets.back());
    sets.pop_back();
    for (auto& s : sets) sets_.push_back(std::move(s));

    params_.resize(frames_in_flight);
    for (std::uint32_t i = 0; i < frames_in_flight; ++i) {
        params_[i].create(device, sizeof(GpuAirVolume), vk::BufferUsageFlagBits::eUniformBuffer,
                          vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
        const vk::DescriptorBufferInfo info{*params_[i].handle(), 0, sizeof(GpuAirVolume)};
        vk::WriteDescriptorSet write{};
        write.dstSet = *sets_[i];
        write.dstBinding = kParamsBinding;
        write.descriptorType = vk::DescriptorType::eUniformBuffer;
        write.setBufferInfo(info);
        device.handle().updateDescriptorSets(write, nullptr);
    }
}

void AirVolume::giveUp() {
    sets_.clear();
    limits_set_ = nullptr;
    pool_ = nullptr;
    pass_.destroy();
    limits_pass_.destroy();
    for (VulkanBuffer& buffer : params_) buffer.destroy();
    params_.clear();
    for (Volume* volume : {&integrated_, &history_[0], &history_[1], &noise_, &limits_}) volume->reset();
    columns_ = vk::Extent2D{0, 0};
    history_index_ = 0;
    ready_ = false;
    noise_ready_ = false;
}

void AirVolume::destroy() {
    giveUp();
    empty_.reset();
    sampler_ = nullptr;
    noise_sampler_ = nullptr;
}

bool AirVolume::ensure(const VulkanDevice& device, vk::Extent2D render_extent) {
    if (!available()) return false;
    if (fits(render_extent)) return true;
    if (!noise_ready_) createNoise(device);
    const vk::Extent2D columns = columnsFor(render_extent);
    const vk::Extent3D extent{columns.width, columns.height, kSlices + kExtraPlanes};
    ready_ = false;
    for (Volume* volume : {&integrated_, &history_[0], &history_[1], &limits_}) volume->reset();
    limits_ = createVolume(device, vk::Extent3D{columns.width, columns.height, 1}, vk::Format::eR32Sfloat, false);
    device.setObjectName(*limits_.image, "Aire: limites");
    integrated_ = createVolume(device, extent, kFormat, true);
    for (Volume& volume : history_) volume = createVolume(device, extent, kFormat, false);
    device.setObjectName(*integrated_.image, "Aire: integrado");
    device.setObjectName(*history_[0].image, "Aire: historia 0");
    device.setObjectName(*history_[1].image, "Aire: historia 1");
    columns_ = columns;
    history_index_ = 0;
    for (const vk::raii::DescriptorSet& set : sets_) {
        writeImage(device, *set, kIntegratedBinding, vk::DescriptorType::eStorageImage, vk::Sampler{}, *integrated_.view);
        writeImage(device, *set, kNoiseBinding, vk::DescriptorType::eCombinedImageSampler, *noise_sampler_, *noise_.view);
        writeImage(device, *set, kLimitsBinding, vk::DescriptorType::eCombinedImageSampler, *sampler_, *limits_.view);
    }
    writeImage(device, *limits_set_, 1, vk::DescriptorType::eStorageImage, vk::Sampler{}, *limits_.view);
    ready_ = true;
    return true;
}

std::uint64_t AirVolume::memoryBytes() const {
    if (!ready_) return 0;
    const std::uint64_t cells = static_cast<std::uint64_t>(columns_.width) * columns_.height * (kSlices + kExtraPlanes);
    return cells * 8 * 3 + static_cast<std::uint64_t>(kNoiseSize) * kNoiseSize * kNoiseSize * 4;
}

void AirVolume::bindDepth(const VulkanDevice& device, vk::Sampler sampler, vk::ImageView depth,
                          vk::ImageLayout layout) {
    if (!available()) return;
    const vk::DescriptorImageInfo info{sampler, depth, layout};
    vk::WriteDescriptorSet write{};
    write.dstSet = *limits_set_;
    write.dstBinding = 0;
    write.descriptorType = vk::DescriptorType::eCombinedImageSampler;
    write.setImageInfo(info);
    device.handle().updateDescriptorSets(write, nullptr);
}

// Ruido de los bancos: una vez.
void AirVolume::createNoise(const VulkanDevice& device) {
    noise_ = createVolume(device, vk::Extent3D{kNoiseSize, kNoiseSize, kNoiseSize}, vk::Format::eR8G8B8A8Unorm, false);
    device.setObjectName(*noise_.image, "Aire: ruido");

    const std::array<vk::DescriptorType, 1> bindings = {vk::DescriptorType::eStorageImage};
    ComputePassDesc desc{};
    desc.shader = "fog_noise.comp.spv";
    desc.bindings = bindings;
    const PipelineBatch::Immediate now;  // (se usa aqui mismo)
    ComputePass pass;
    pass.create(device, desc);
    const vk::DescriptorPoolSize pool_size{vk::DescriptorType::eStorageImage, 1};
    vk::DescriptorPoolCreateInfo pool_info{};
    pool_info.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet;
    pool_info.maxSets = 1;
    pool_info.setPoolSizes(pool_size);
    const vk::raii::DescriptorPool pool(device.handle(), pool_info);
    const vk::DescriptorSetLayout layout = *pass.descriptorSetLayout();
    vk::DescriptorSetAllocateInfo alloc{};
    alloc.descriptorPool = *pool;
    alloc.setSetLayouts(layout);
    vk::raii::DescriptorSets sets(device.handle(), alloc);
    writeImage(device, *sets[0], 0, vk::DescriptorType::eStorageImage, vk::Sampler{}, *noise_.view);

    const vk::Image image = *noise_.image;
    device.submitOneTime([&](const vk::raii::CommandBuffer& cmd) {
        cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *pass.pipeline());
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *pass.layout(), 0, *sets[0], nullptr);
        cmd.dispatch(kNoiseSize / 4, kNoiseSize / 4, kNoiseSize / 4);
        const vk::ImageMemoryBarrier2 barrier =
            volumeBarrier(image, vk::ImageLayout::eGeneral, vk::PipelineStageFlagBits2::eComputeShader,
                          vk::AccessFlagBits2::eShaderStorageWrite, vk::PipelineStageFlagBits2::eComputeShader,
                          vk::AccessFlagBits2::eShaderSampledRead);
        vk::DependencyInfo dependency{};
        dependency.setImageMemoryBarriers(barrier);
        compat::pipelineBarrier(cmd, dependency);
    });
    sets.clear();
    pass.destroy();
    noise_ready_ = true;
}

void AirVolume::record(const VulkanDevice& device, const vk::raii::CommandBuffer& cmd, std::uint32_t frame,
                       const GpuAirVolume& params, const GpuVolumetricPush& push, bool keep_history) {
    if (!ready_ || frame >= sets_.size()) return;
    params_[frame].write(&params, sizeof(params));
    // Las historias se turnan. (El set es de este hueco: su fence ya se espero.)
    const Volume& read = history_[history_index_];
    const Volume& write = history_[1 - history_index_];
    writeImage(device, *sets_[frame], kHistoryInBinding, vk::DescriptorType::eCombinedImageSampler, *sampler_, *read.view);
    writeImage(device, *sets_[frame], kHistoryOutBinding, vk::DescriptorType::eStorageImage, vk::Sampler{}, *write.view);

    {
        // Lo que lee el compute y escribieron otros antes: los mapas de
        // sombras y la profundidad, los armonicos del cielo (IblProbe) y la GI
        // (compute). Sus barreras los dejan visibles a los fragment shaders:
        // con el fragment shader en el origen, esta se encadena a ellas.
        vk::MemoryBarrier2 inputs{};
        inputs.srcStageMask = vk::PipelineStageFlagBits2::eEarlyFragmentTests |
                              vk::PipelineStageFlagBits2::eLateFragmentTests |
                              vk::PipelineStageFlagBits2::eFragmentShader |
                              vk::PipelineStageFlagBits2::eComputeShader | vk::PipelineStageFlagBits2::eTransfer;
        inputs.srcAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentWrite |
                               vk::AccessFlagBits2::eShaderStorageWrite | vk::AccessFlagBits2::eTransferWrite;
        inputs.dstStageMask = vk::PipelineStageFlagBits2::eComputeShader;
        inputs.dstAccessMask = vk::AccessFlagBits2::eShaderSampledRead | vk::AccessFlagBits2::eShaderStorageRead;
        // El volumen: lo leyo la vista anterior.
        const auto touched = vk::AccessFlagBits2::eShaderSampledRead | vk::AccessFlagBits2::eShaderStorageWrite;
        const std::array<vk::ImageMemoryBarrier2, 4> volumes = {
            volumeBarrier(*limits_.image, vk::ImageLayout::eGeneral, vk::PipelineStageFlagBits2::eComputeShader, touched,
                          vk::PipelineStageFlagBits2::eComputeShader, vk::AccessFlagBits2::eShaderStorageWrite),
            volumeBarrier(*integrated_.image, vk::ImageLayout::eGeneral, vk::PipelineStageFlagBits2::eAllCommands, touched,
                          vk::PipelineStageFlagBits2::eComputeShader, vk::AccessFlagBits2::eShaderStorageWrite),
            volumeBarrier(*read.image, vk::ImageLayout::eGeneral, vk::PipelineStageFlagBits2::eComputeShader,
                          vk::AccessFlagBits2::eShaderStorageWrite, vk::PipelineStageFlagBits2::eComputeShader,
                          vk::AccessFlagBits2::eShaderSampledRead),
            volumeBarrier(*write.image, vk::ImageLayout::eGeneral, vk::PipelineStageFlagBits2::eComputeShader, touched,
                          vk::PipelineStageFlagBits2::eComputeShader, vk::AccessFlagBits2::eShaderStorageWrite)};
        vk::DependencyInfo dependency{};
        dependency.setMemoryBarriers(inputs);
        dependency.setImageMemoryBarriers(volumes);
        compat::pipelineBarrier(cmd, dependency);
    }
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *limits_pass_.pipeline());
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *limits_pass_.layout(), 0, *limits_set_, nullptr);
    cmd.dispatch((columns_.width + 7) / 8, (columns_.height + 7) / 8, 1);
    {
        const vk::ImageMemoryBarrier2 limits =
            volumeBarrier(*limits_.image, vk::ImageLayout::eGeneral, vk::PipelineStageFlagBits2::eComputeShader,
                          vk::AccessFlagBits2::eShaderStorageWrite, vk::PipelineStageFlagBits2::eComputeShader,
                          vk::AccessFlagBits2::eShaderSampledRead);
        vk::DependencyInfo dependency{};
        dependency.setImageMemoryBarriers(limits);
        compat::pipelineBarrier(cmd, dependency);
    }
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *pass_.pipeline());
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *pass_.layout(), 0, *sets_[frame], nullptr);
    cmd.pushConstants<GpuVolumetricPush>(*pass_.layout(), vk::ShaderStageFlagBits::eCompute, 0, push);
    cmd.dispatch((columns_.width + 7) / 8, (columns_.height + 7) / 8, 1);

    const vk::ImageMemoryBarrier2 done =
        volumeBarrier(*integrated_.image, vk::ImageLayout::eGeneral, vk::PipelineStageFlagBits2::eComputeShader,
                      vk::AccessFlagBits2::eShaderStorageWrite,
                      vk::PipelineStageFlagBits2::eAllCommands,  // (tambien el path tracing, compute o raygen)
                      vk::AccessFlagBits2::eShaderSampledRead);
    vk::DependencyInfo dependency{};
    dependency.setImageMemoryBarriers(done);
    compat::pipelineBarrier(cmd, dependency);
    if (keep_history) history_index_ = 1 - history_index_;
}

}  // namespace cramion::gfx
