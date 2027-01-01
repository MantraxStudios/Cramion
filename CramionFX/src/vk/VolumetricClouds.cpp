#include "CramionFX/vk/VulkanCompat.h"
#include "CramionFX/vk/VolumetricClouds.h"

#include "CramionFX/scene/Atmosphere.h"
#include "CramionFX/vk/GpuTypes.h"
#include "CramionFX/vk/VulkanDevice.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace cramion::gfx {

namespace {

constexpr std::uint32_t kBlueNoiseSize = 64;
constexpr std::uint8_t kBlueNoise[kBlueNoiseSize * kBlueNoiseSize * 2] = {
#include "CloudBlueNoise.inl"
};

// Los bindings de cloud_frame.glsl, iguales en todas las pasadas.
constexpr std::array<vk::DescriptorType, 9> kBindings = {
    vk::DescriptorType::eUniformBuffer,        vk::DescriptorType::eUniformBuffer,
    vk::DescriptorType::eCombinedImageSampler, vk::DescriptorType::eCombinedImageSampler,
    vk::DescriptorType::eCombinedImageSampler, vk::DescriptorType::eCombinedImageSampler,
    vk::DescriptorType::eCombinedImageSampler, vk::DescriptorType::eCombinedImageSampler,
    vk::DescriptorType::eStorageImage};

// Los de cloud_light.comp: los mismos y la luz ambiente.
constexpr std::array<vk::DescriptorType, 10> kLightBindings = {
    kBindings[0], kBindings[1], kBindings[2], kBindings[3], kBindings[4],
    kBindings[5], kBindings[6], kBindings[7], kBindings[8], vk::DescriptorType::eStorageBuffer};

// Pasos por rayo como mucho en el modo compatible (moviles).
constexpr int kLiteSteps = 72;

// Filas por SEGUNDO del cielo en todas direcciones y de la sombra: la vuelta
// entera es un segundo y una octava de segundo. Por cuadro, con el doble de FPS
// costarian el doble por segundo para dejar lo mismo.
constexpr float kDomeRows = 480.0f;
constexpr float kDomeRowsSlow = 120.0f;       // si solo se usa para la luz ambiente
constexpr std::uint32_t kDomeRowsMost = 8;    // en un cuadro
constexpr std::uint32_t kDomeRowsHurry = 64;  // en un cuadro, tras un cambio de golpe
constexpr float kShadowRows = 3840.0f;
constexpr std::uint32_t kRowGroup = 8;        // un grupo del compute: de menos, se paga igual

// Las que tocan en este cuadro: las que se deben, de grupo en grupo.
std::uint32_t rowsDue(float& owed, float per_second, float delta, std::uint32_t most, std::uint32_t left) {
    most = std::max(most / kRowGroup, 1u) * kRowGroup;
    owed = std::min(owed + per_second * std::clamp(delta, 0.0f, 0.1f), static_cast<float>(most));
    const auto rows = std::min(static_cast<std::uint32_t>(owed) / kRowGroup * kRowGroup, left);
    owed -= static_cast<float>(rows);
    return rows;
}

// Segundos en los que la luz ambiente sigue a las nubes.
constexpr float kLightFollow = 1.5f;
constexpr float kLightFollowHurry = 0.15f;

struct ShadowPush {
    std::int32_t region[4] = {0, 0, 0, 0};  // mapa, lado, primera fila, filas
};

struct DomePush {
    std::int32_t region[4] = {0, 0, 0, 0};  // capa (0 = los datos), lado, primera fila, filas
    core::Vec4 from{};                      // xyz = desde donde se mira, w = cuanto manda lo nuevo
};

struct LightPush {
    float follow = 0.0f;
    float shadows = 0.0f;
};

vk::ImageMemoryBarrier2 imageBarrier(vk::Image image, vk::ImageLayout from, vk::ImageLayout to,
                                     vk::PipelineStageFlags2 src_stage, vk::AccessFlags2 src_access,
                                     vk::PipelineStageFlags2 dst_stage, vk::AccessFlags2 dst_access,
                                     vk::ImageAspectFlags aspect = vk::ImageAspectFlagBits::eColor) {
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
    barrier.subresourceRange = vk::ImageSubresourceRange{aspect, 0, 1, 0, VK_REMAINING_ARRAY_LAYERS};
    return barrier;
}

void pipelineBarrier(const vk::raii::CommandBuffer& cmd, vk::ArrayProxy<const vk::ImageMemoryBarrier2> barriers) {
    vk::DependencyInfo dependency{};
    dependency.imageMemoryBarrierCount = barriers.size();
    dependency.pImageMemoryBarriers = barriers.data();
    compat::pipelineBarrier(cmd, dependency);
}

using Stage = vk::PipelineStageFlagBits2;
using Access = vk::AccessFlagBits2;

// De escrita por un compute a leida por quien sea (fragment, compute, rayos).
vk::ImageMemoryBarrier2 writtenToRead(vk::Image image) {
    return imageBarrier(image, VolumetricClouds::kLayout, VolumetricClouds::kLayout, Stage::eComputeShader,
                        Access::eShaderStorageWrite, Stage::eAllCommands,
                        Access::eShaderSampledRead | Access::eTransferRead);
}

// De leida a escrita. Lo que no se vuelva a escribir se queda como estaba (los
// mapas de sombra se rehacen por franjas).
vk::ImageMemoryBarrier2 readToWrite(vk::Image image) {
    return imageBarrier(image, VolumetricClouds::kLayout, VolumetricClouds::kLayout, Stage::eAllCommands,
                        Access::eShaderSampledRead | Access::eTransferRead, Stage::eComputeShader,
                        Access::eShaderStorageWrite);
}

// De escrita a leida (y vuelta a escribir) por la pasada siguiente.
vk::ImageMemoryBarrier2 writtenToNext(vk::Image image) {
    return imageBarrier(image, VolumetricClouds::kLayout, VolumetricClouds::kLayout, Stage::eComputeShader,
                        Access::eShaderStorageWrite, Stage::eComputeShader,
                        Access::eShaderSampledRead | Access::eShaderStorageWrite);
}

float wrap(double value) { return static_cast<float>(std::fmod(value, VolumetricClouds::kPeriod)); }

// La luz del sol a la altura de las nubes. La de la escena es la que llega al
// suelo, y con el sol bajo ha cruzado todo el aire: casi roja, que sumada al azul
// del cielo daba nubes rosas. Arriba nunca es mas roja que la que deja pasar el aire
// que queda (dorada en la base, blanco calido en la cima; roja solo con el sol ya en
// el horizonte). Lo que no es un atardecer (la luna, un rojo puro puesto a
// proposito) se queda como esta, y de dia no cambia nada. `gold` > 1: con menos
// azul de lo que toca, porque el del cielo se suma despues.
core::Vec3 lightAt(const core::Vec3& light, const core::Vec3& to_sun, float altitude, float gold) {
    const float peak = std::max({light.x, light.y, light.z});
    if (!(peak > 0.0f) || to_sun.y <= 0.0f || light.y > light.x || light.z > light.y) return light;
    const core::Vec3 air = scene::atmosphere::transmittance(to_sun, static_cast<double>(altitude) * 0.001);
    const float air_peak = std::max({air.x, air.y, air.z});
    if (!(air_peak > 1.0e-5f)) return light;
    const float red = air.x / air_peak;
    const float blue = std::pow(air.z / air_peak, gold);
    const float green = std::min(air.y / air_peak, blue + 0.55f * (red - blue));  // ni limon ni oliva
    // 0 = rojo, 1 = amarillo.
    const float hue = (light.y - light.z) / std::max(light.x - light.z, 1.0e-4f * peak);
    const float x = std::clamp((hue - 0.03f) / 0.09f, 0.0f, 1.0f);
    const float weight = x * x * (3.0f - 2.0f * x);
    const auto lift = [&](float own, float through) {
        return own + (std::max(own, through * peak) - own) * weight;
    };
    return core::Vec3{lift(light.x, red), lift(light.y, green), lift(light.z, blue)};
}

// La cobertura de la escena, llevada al umbral de la forma: con el mismo numero
// se tapa la misma parte del cielo que con las nubes de antes (medido en cinco
// vistas: .25 -> 5 %, .35 -> 50 %, .42 -> 85 %, .5 -> 97 %).
float coverageCurve(float coverage) {
    const float c = std::clamp(coverage, 0.0f, 1.0f);
    const float x = std::clamp((c - 0.15f) / 0.5f, 0.0f, 1.0f);
    return 0.2f * c + 0.8f * x * x * (3.0f - 2.0f * x);
}

}  // namespace

void VolumetricClouds::create(const VulkanDevice& device, std::uint32_t frames_in_flight) {
    // (Sin destroy(): el renderizador hace las imagenes, resize(), antes que esto.)
    noise_.create(device);
    createBlueNoise(device);

    vk::SamplerCreateInfo sampler_info{};
    sampler_info.magFilter = vk::Filter::eNearest;
    sampler_info.minFilter = vk::Filter::eNearest;
    sampler_info.mipmapMode = vk::SamplerMipmapMode::eNearest;
    sampler_info.addressModeU = vk::SamplerAddressMode::eClampToEdge;
    sampler_info.addressModeV = vk::SamplerAddressMode::eClampToEdge;
    sampler_info.addressModeW = vk::SamplerAddressMode::eClampToEdge;
    point_sampler_ = vk::raii::Sampler(device.handle(), sampler_info);
    sampler_info.addressModeU = vk::SamplerAddressMode::eRepeat;
    sampler_info.addressModeV = vk::SamplerAddressMode::eRepeat;
    repeat_point_sampler_ = vk::raii::Sampler(device.handle(), sampler_info);

    ComputePassDesc desc{};
    desc.bindings = kBindings;
    desc.shader = "cloud_trace.comp.spv";
    trace_pass_.create(device, desc);
    desc.shader = "cloud_resolve.comp.spv";
    resolve_pass_.create(device, desc);
    desc.shader = "cloud_shadow.comp.spv";
    desc.push_constant_size = sizeof(ShadowPush);
    shadow_pass_.create(device, desc);
    const bool dome = !compat::lite();
    if (dome) {
        desc.shader = "cloud_dome.comp.spv";
        desc.push_constant_size = sizeof(DomePush);
        dome_pass_.create(device, desc);
        desc.shader = "cloud_light.comp.spv";
        desc.bindings = kLightBindings;
        desc.push_constant_size = sizeof(LightPush);
        light_pass_.create(device, desc);
    }

    // Un set por pasada y cuadro.
    const std::uint32_t sets = (dome ? 5u : 3u) * frames_in_flight;
    const std::array<vk::DescriptorPoolSize, 4> sizes = {{
        {vk::DescriptorType::eUniformBuffer, 2 * sets},
        {vk::DescriptorType::eCombinedImageSampler, 6 * sets},
        {vk::DescriptorType::eStorageImage, sets},
        {vk::DescriptorType::eStorageBuffer, frames_in_flight},
    }};
    vk::DescriptorPoolCreateInfo pool_info{};
    pool_info.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet;
    pool_info.maxSets = sets;
    pool_info.setPoolSizes(sizes);
    pool_ = vk::raii::DescriptorPool(device.handle(), pool_info);
    const auto allocate = [&](const ComputePass& pass, std::vector<vk::raii::DescriptorSet>& out) {
        const std::vector<vk::DescriptorSetLayout> layouts(frames_in_flight, *pass.descriptorSetLayout());
        vk::DescriptorSetAllocateInfo alloc{};
        alloc.descriptorPool = *pool_;
        alloc.setSetLayouts(layouts);
        vk::raii::DescriptorSets allocated(device.handle(), alloc);
        out.clear();
        for (auto& set : allocated) out.push_back(std::move(set));
    };
    allocate(trace_pass_, trace_sets_);
    allocate(resolve_pass_, resolve_sets_);
    allocate(shadow_pass_, shadow_sets_);
    if (dome) {
        allocate(dome_pass_, dome_sets_);
        allocate(light_pass_, light_sets_);
    }

    buffers_.resize(frames_in_flight);
    const GpuCloudFrame empty{};
    for (VulkanBuffer& buffer : buffers_) {
        buffer.create(device, sizeof(GpuCloudFrame), vk::BufferUsageFlagBits::eUniformBuffer,
                      vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent, "CloudFrame");
        buffer.write(&empty, sizeof(empty));
    }

    // (La ultima, la sombra del humo de los fuegos: FireVolumes.)
    const std::uint32_t layers = dome ? kSmokeShadowLayer + 1u : 2u;
    shadow_.create(device, vk::Extent2D{kShadowSize, kShadowSize}, kFormat,
                   vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled |
                       vk::ImageUsageFlagBits::eTransferDst,
                   vk::ImageAspectFlagBits::eColor, layers, vk::Format::eUndefined, "CloudShadow");
    device.submitOneTime([&](const vk::raii::CommandBuffer& cmd) {
        // Sin sombra y sin nubes que reflejar hasta que se dibujen.
        pipelineBarrier(cmd, imageBarrier(*shadow_.handle(), vk::ImageLayout::eUndefined, kLayout, Stage::eTopOfPipe,
                                          Access::eNone, Stage::eTransfer, Access::eTransferWrite));
        const vk::ImageSubresourceRange range{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 2};
        cmd.clearColorImage(*shadow_.handle(), kLayout, vk::ClearColorValue{1.0f, 0.0f, 0.0f, 1.0f}, range);
        if (dome) {
            cmd.clearColorImage(*shadow_.handle(), kLayout, vk::ClearColorValue{0.0f, 0.0f, 0.0f, 1.0f},
                                vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 2, 2});
            cmd.clearColorImage(*shadow_.handle(), kLayout, vk::ClearColorValue{1.0f, 0.0f, 0.0f, 0.0f},
                                vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, kSmokeShadowLayer, 1});
        }
        pipelineBarrier(cmd, imageBarrier(*shadow_.handle(), kLayout, kLayout, Stage::eTransfer, Access::eTransferWrite,
                                          Stage::eAllCommands, Access::eShaderSampledRead));
    });
}

void VolumetricClouds::createBlueNoise(const VulkanDevice& device) {
    vk::ImageCreateInfo info{};
    info.imageType = vk::ImageType::e2D;
    info.format = vk::Format::eR8G8Unorm;
    info.extent = vk::Extent3D{kBlueNoiseSize, kBlueNoiseSize, 1};
    info.mipLevels = 1;
    info.arrayLayers = 1;
    info.samples = vk::SampleCountFlagBits::e1;
    info.tiling = vk::ImageTiling::eOptimal;
    info.usage = vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst;
    info.initialLayout = vk::ImageLayout::eUndefined;
    blue_noise_.image = vk::raii::Image(device.handle(), info);
    const vk::MemoryRequirements requirements = blue_noise_.image.getMemoryRequirements();
    vk::MemoryAllocateInfo allocate_info{};
    allocate_info.allocationSize = requirements.size;
    allocate_info.memoryTypeIndex =
        device.findMemoryType(requirements.memoryTypeBits, vk::MemoryPropertyFlagBits::eDeviceLocal);
    // Se usa en cada frame: con la memoria de video llena, lo ultimo que puede salir.
    const vk::MemoryPriorityAllocateInfoEXT priority{1.0f};
    if (device.memoryPrioritySupported()) allocate_info.pNext = &priority;
    blue_noise_.memory = vk::raii::DeviceMemory(device.handle(), allocate_info);
    blue_noise_.image.bindMemory(*blue_noise_.memory, 0);
    vk::ImageViewCreateInfo view_info{};
    view_info.image = *blue_noise_.image;
    view_info.viewType = vk::ImageViewType::e2D;
    view_info.format = info.format;
    view_info.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
    blue_noise_.view = vk::raii::ImageView(device.handle(), view_info);

    VulkanBuffer staging;
    staging.create(device, sizeof(kBlueNoise), vk::BufferUsageFlagBits::eTransferSrc,
                   vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
    staging.write(kBlueNoise, sizeof(kBlueNoise));
    const vk::Image image = *blue_noise_.image;
    device.submitOneTime([&](const vk::raii::CommandBuffer& cmd) {
        pipelineBarrier(cmd, imageBarrier(image, vk::ImageLayout::eUndefined, vk::ImageLayout::eTransferDstOptimal,
                                          Stage::eTopOfPipe, Access::eNone, Stage::eTransfer, Access::eTransferWrite));
        vk::BufferImageCopy region{};
        region.imageSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, 0, 0, 1};
        region.imageExtent = info.extent;
        cmd.copyBufferToImage(*staging.handle(), image, vk::ImageLayout::eTransferDstOptimal, region);
        pipelineBarrier(cmd, imageBarrier(image, vk::ImageLayout::eTransferDstOptimal,
                                          vk::ImageLayout::eShaderReadOnlyOptimal, Stage::eTransfer,
                                          Access::eTransferWrite, Stage::eComputeShader, Access::eShaderSampledRead));
    });
}

void VolumetricClouds::destroy() {
    trace_sets_.clear();
    resolve_sets_.clear();
    shadow_sets_.clear();
    dome_sets_.clear();
    light_sets_.clear();
    pool_ = nullptr;
    trace_pass_.destroy();
    resolve_pass_.destroy();
    shadow_pass_.destroy();
    dome_pass_.destroy();
    light_pass_.destroy();
    for (VulkanBuffer& buffer : buffers_) buffer.destroy();
    buffers_.clear();
    traced_.destroy();
    result_.destroy();
    history_.destroy();
    shadow_.destroy();
    repeat_point_sampler_ = nullptr;
    point_sampler_ = nullptr;
    blue_noise_.view = nullptr;
    blue_noise_.image = nullptr;
    blue_noise_.memory = nullptr;
    noise_.destroy();
    history_valid_ = false;
    shadow_valid_ = false;
    dome_valid_ = false;
    dome_drawn_ = false;
    dome_clear_ = false;
    irradiance_ = vk::Buffer{};
    light_on_ = false;
    light_due_ = false;
    light_shown_ = false;
    light_ready_ = false;
}

void VolumetricClouds::resize(const VulkanDevice& device, vk::Extent2D half) {
    // En los moviles, a un tercio de la imagen (la media, por dos tercios).
    if (compat::lite()) half = vk::Extent2D{std::max((half.width * 2u + 2u) / 3u, 1u), std::max((half.height * 2u + 2u) / 3u, 1u)};
    const vk::ImageUsageFlags usage = vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled |
                                      vk::ImageUsageFlagBits::eTransferSrc | vk::ImageUsageFlagBits::eTransferDst;
    traced_.create(device, half, kFormat, usage, vk::ImageAspectFlagBits::eColor, 2, vk::Format::eUndefined, "CloudTraced");
    result_.create(device, half, kFormat, usage, vk::ImageAspectFlagBits::eColor, 2, vk::Format::eUndefined, "Clouds");
    history_.create(device, half, kFormat, usage, vk::ImageAspectFlagBits::eColor, 2, vk::Format::eUndefined, "CloudHistory");
    device.submitOneTime([&](const vk::raii::CommandBuffer& cmd) {
        // Vacias (sin nube delante de nada): los descriptores las leen aunque
        // las nubes esten apagadas.
        for (const VulkanImage* image : {&traced_, &result_, &history_}) {
            pipelineBarrier(cmd, imageBarrier(*image->handle(), vk::ImageLayout::eUndefined, kLayout, Stage::eTopOfPipe,
                                              Access::eNone, Stage::eTransfer, Access::eTransferWrite));
            cmd.clearColorImage(*image->handle(), kLayout, vk::ClearColorValue{0.0f, 0.0f, 0.0f, 1.0f},
                                vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1});
            cmd.clearColorImage(*image->handle(), kLayout, vk::ClearColorValue{0.0f, 0.0f, 65000.0f, 0.0f},
                                vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 1, 1});
            pipelineBarrier(cmd, imageBarrier(*image->handle(), kLayout, kLayout, Stage::eTransfer, Access::eTransferWrite,
                                              Stage::eAllCommands, Access::eShaderSampledRead));
        }
    });
    history_valid_ = false;
}

void VolumetricClouds::bind(const VulkanDevice& device, std::uint32_t frame, vk::Buffer camera, vk::DeviceSize camera_size,
                            const VulkanImage& depth, const VulkanImage& sky_lut, const IblProbe& sky) {
    if (frame >= trace_sets_.size() || !result_.isValid()) return;
    constexpr vk::ImageLayout kRead = vk::ImageLayout::eShaderReadOnlyOptimal;
    const vk::Sampler linear = *resolve_pass_.sampler();
    const vk::DescriptorBufferInfo camera_info{camera, 0, camera_size};
    const vk::DescriptorBufferInfo frame_info{*buffers_[frame].handle(), 0, sizeof(GpuCloudFrame)};
    const std::array<vk::DescriptorImageInfo, 6> images = {{
        {*noise_.sampler(), *noise_.view(), kRead},
        {linear, *sky_lut.view(), kRead},
        {*point_sampler_, *depth.view(), compat::depthReadOnlyLayout()},
        {linear, *traced_.view(), kLayout},
        {linear, *history_.view(), kLayout},
        {*repeat_point_sampler_, *blue_noise_.view, kRead},
    }};
    std::vector<std::pair<const vk::raii::DescriptorSet*, const VulkanImage*>> targets = {
        {&trace_sets_[frame], &traced_}, {&resolve_sets_[frame], &result_}, {&shadow_sets_[frame], &shadow_}};
    if (frame < dome_sets_.size()) {
        targets.emplace_back(&dome_sets_[frame], &shadow_);
        targets.emplace_back(&light_sets_[frame], &shadow_);
    }
    for (const auto& [set, output] : targets) {
        const vk::DescriptorImageInfo output_info{vk::Sampler{}, *output->view(), kLayout};
        std::array<vk::WriteDescriptorSet, kBindings.size()> writes{};
        for (std::uint32_t i = 0; i < writes.size(); ++i) {
            writes[i].dstSet = **set;
            writes[i].dstBinding = i;
            writes[i].descriptorCount = 1;
            writes[i].descriptorType = kBindings[i];
        }
        writes[0].pBufferInfo = &camera_info;
        writes[1].pBufferInfo = &frame_info;
        for (std::uint32_t i = 0; i < images.size(); ++i) writes[2 + i].pImageInfo = &images[i];
        writes[8].pImageInfo = &output_info;
        // El cielo en todas direcciones lee lo que ya tenia, y su luz sale de el.
        const vk::DescriptorImageInfo own_info{linear, *shadow_.view(), kLayout};
        if (output == &shadow_ && set != &shadow_sets_[frame]) writes[6].pImageInfo = &own_info;
        device.handle().updateDescriptorSets(writes, nullptr);
    }
    irradiance_ = *sky.irradianceBuffer().handle();
    irradiance_readers_ = sky.readerStages() | Stage::eComputeShader;
    if (frame < light_sets_.size()) {
        const vk::DescriptorBufferInfo light_info{irradiance_, 0, IblProbe::kIrradianceBytes};
        vk::WriteDescriptorSet write{};
        write.dstSet = *light_sets_[frame];
        write.dstBinding = 9;
        write.descriptorType = vk::DescriptorType::eStorageBuffer;
        write.setBufferInfo(light_info);
        device.handle().updateDescriptorSets(write, nullptr);
    }
}

// Mas de lo que cambian de un cuadro a otro la hora que pasa o el tiempo que gira.
bool VolumetricClouds::jumped(const Look& a, const Look& b) {
    const auto apart = [](const core::Vec3& p, const core::Vec3& q, float tolerance) {
        return std::abs(p.x - q.x) > tolerance || std::abs(p.y - q.y) > tolerance || std::abs(p.z - q.z) > tolerance;
    };
    const float brightest = std::max({a.light.x, a.light.y, a.light.z, b.light.x, b.light.y, b.light.z, 1.0e-4f});
    if (apart(a.to_light, b.to_light, 0.01f) || apart(a.light, b.light, 0.04f * brightest)) return true;
    for (std::size_t i = 0; i < std::size(a.shape); ++i) {
        if (std::abs(a.shape[i] - b.shape[i]) > 0.02f) return true;
    }
    return false;
}

core::Vec4 VolumetricClouds::update(std::uint32_t frame, const CloudSettings& settings, const View& view) {
    active_ = view.active && frame < buffers_.size() && result_.isValid();
    const bool main_view = !view.isolated && !view.second_eye;
    light_on_ = false;
    light_due_ = false;
    if (!active_) {
        if (main_view) {
            history_valid_ = false;
            shadow_valid_ = false;
            dome_valid_ = false;
            dome_clear_ = dome_drawn_;
            light_ready_ = false;
        }
        shadow_active_ = false;
        shadow_rows_ = 0;
        dome_rows_ = 0;
        keep_history_ = false;
        return core::Vec4{};
    }

    GpuCloudFrame data{};
    data.to_light = core::Vec4{view.to_light.x, view.to_light.y, view.to_light.z, static_cast<float>(view.world_origin[1])};
    data.light_coverage = core::Vec4{view.light_radiance.x, view.light_radiance.y, view.light_radiance.z,
                                     coverageCurve(settings.coverage)};
    const float bottom = std::max(settings.bottom, 0.0f);
    const float top = bottom + std::max(settings.thickness, 100.0f);
    const int steps = std::clamp(view.steps, 8, compat::lite() ? kLiteSteps : 160);
    data.layer = core::Vec4{bottom, top, std::clamp(settings.type, 0.0f, 1.0f), static_cast<float>(steps)};
    const core::Vec3 low = lightAt(view.light_radiance, view.to_sun, bottom, 1.6f);
    const core::Vec3 high = lightAt(view.light_radiance, view.to_sun, top, 1.1f);
    data.sun_low = core::Vec4{low.x, low.y, low.z, 0.0f};
    data.sun_high = core::Vec4{high.x, high.y, high.z, 0.0f};
    // Las cimas van por delante con el viento (mas rapido en altura). Sigue al
    // viento poco a poco: con cada racha las cimas irian y vendrian. Un cambio
    // de golpe no es una racha sino otra escena o un ajuste: se pone tal cual (si
    // no, las nubes se deslizaban medio minuto aunque no hubiera viento).
    const float wind_angle = settings.wind_direction * (core::kPi / 180.0f);
    const float slant = std::min(settings.wind_speed * 40.0f, 1500.0f);
    if (main_view) {
        const float target[2] = {std::cos(wind_angle) * slant, std::sin(wind_angle) * slant};
        constexpr float kJump = 80.0f;  // m: lo que cambian 2 m/s de viento
        const bool gust = slant_ready_ && history_valid_ && std::abs(target[0] - slant_target_[0]) < kJump &&
                          std::abs(target[1] - slant_target_[1]) < kJump;
        const float follow = gust ? 1.0f - std::exp(-std::clamp(view.delta, 0.0f, 0.1f) / 12.0f) : 1.0f;
        for (int axis = 0; axis < 2; ++axis) {
            slant_[axis] += (target[axis] - slant_[axis]) * follow;
            slant_target_[axis] = target[axis];
        }
        slant_ready_ = true;
    }
    data.slant = core::Vec4{slant_[0], slant_[1], std::max(view.aerial, 0.0f), std::clamp(settings.shadow_strength, 0.0f, 1.0f)};
    data.flash = core::Vec4{view.flash.x, view.flash.y, view.flash.z, std::max(view.flash.w, 0.0f)};

    // --- Que rayos tocan en este cuadro ---
    const vk::Extent2D half = result_.extent();
    const bool history = main_view && history_valid_;
    // Un texel de cada bloque de 2x2; sin historia de donde sacar los otros
    // tres, todos (la cara de la sonda no: se ve borrosa igual).
    const std::uint32_t block = history || view.probe ? 2u : 1u;
    static constexpr std::array<std::array<float, 2>, 4> kOrder = {{{0.0f, 0.0f}, {1.0f, 1.0f}, {1.0f, 0.0f}, {0.0f, 1.0f}}};
    const std::uint32_t turn = view_index_ % 4u;
    trace_extent_ = vk::Extent2D{(half.width + block - 1u) / block, (half.height + block - 1u) / block};
    data.sizes = core::Vec4{static_cast<float>(trace_extent_.width), static_cast<float>(trace_extent_.height),
                            static_cast<float>(half.width), static_cast<float>(half.height)};
    data.pattern = core::Vec4{history ? kOrder[turn][0] : 0.0f, history ? kOrder[turn][1] : 0.0f,
                              static_cast<float>(block), history ? 1.0f : 0.0f};
    // El ruido cambia cada vez que se vuelve a trazar el mismo texel. (Sin
    // historia que lo promedie, quieto: si no, temblaria.)
    data.params = core::Vec4{history ? static_cast<float>((view_index_ / 4u) % 1024u) : 0.0f,
                             std::max(settings.density, 0.0f),
                             wrap(view.world_origin[0] - view.wind_offset[0]),
                             wrap(view.world_origin[2] - view.wind_offset[1])};
    // Lo que las ha movido el viento desde el cuadro anterior (el contador da
    // la vuelta: el camino corto).
    const double drift_x = std::remainder(view.wind_offset[0] - last_wind_[0], kPeriod);
    const double drift_z = std::remainder(view.wind_offset[1] - last_wind_[1], kPeriod);
    // Peso minimo de lo nuevo: con un rayo iluminando la nube, casi todo.
    const float weight = data.flash.w > 0.0f ? 0.7f : 0.14f;
    data.drift = core::Vec4{static_cast<float>(drift_x), 0.0f, static_cast<float>(drift_z), weight};
    if (main_view) {
        last_wind_[0] = view.wind_offset[0];
        last_wind_[1] = view.wind_offset[1];
        ++view_index_;
    }
    keep_history_ = main_view;

    // --- Mapas de sombra: centrados cerca de la camara, pegados a los texeles
    // del lejano (no tiemblan). Se rehacen por franjas, unas pocas filas por
    // cuadro: en lo que se da la vuelta la nube se ha movido un metro. Enteros,
    // solo la primera vez y cuando la camara se aleja del centro ---
    const float texel = kShadowFar / static_cast<float>(kShadowSize);
    shadow_active_ = settings.shadows && settings.shadow_strength > 0.0f;
    shadow_rows_ = 0;
    if (!shadow_active_) {
        shadow_valid_ = false;
    } else if (!view.second_eye) {
        const bool usable = shadow_valid_ && std::abs(view.camera.x - shadow_drawn_.x) <= texel &&
                            std::abs(view.camera.z - shadow_drawn_.y) <= texel;
        if (!usable) {
            shadow_drawn_ = core::Vec4{std::round(view.camera.x / texel) * texel, std::round(view.camera.z / texel) * texel,
                                       kShadowNear, kShadowFar};
            shadow_first_ = 0;
            shadow_rows_ = kShadowSize;
            // Otra vista los dibuja desde su camara; la principal los rehace despues.
            shadow_valid_ = main_view;
            shadow_next_ = 0;
        } else if (main_view) {
            // (Otra vista cerca de la camara, como la sonda, los lee como esten.)
            const auto interval = static_cast<std::uint32_t>(std::clamp(view.shadow_interval, 1, 4)) *
                                  (compat::lite() ? 2u : 1u);
            shadow_first_ = shadow_next_;
            shadow_rows_ = rowsDue(shadow_owed_, kShadowRows / static_cast<float>(interval), view.delta,
                                   kShadowSize / (8u * interval), kShadowSize - shadow_first_);
            shadow_next_ = (shadow_next_ + shadow_rows_) % kShadowSize;
        }
    }
    data.shadow = shadow_drawn_;

    // --- El cielo en todas direcciones: por franjas, mezcladas con lo que habia.
    // Entero, la primera vez y tras un corte de camara; tras un cambio de golpe
    // (otra hora, otra cobertura), deprisa y sin mezclar. Se mira desde cerca del
    // suelo (lo que refleja el cielo esta debajo de las nubes). Y la luz que da,
    // detras de el, poco a poco ---
    dome_rows_ = 0;
    if (main_view && !dome_sets_.empty()) {
        const double place[2] = {view.world_origin[0] + view.camera.x, view.world_origin[2] + view.camera.z};
        const bool whole = !dome_valid_ || std::abs(place[0] - dome_place_[0]) > 300.0 ||
                           std::abs(place[1] - dome_place_[1]) > 300.0;
        dome_place_[0] = place[0];
        dome_place_[1] = place[1];
        const Look look{view.to_light, view.light_radiance,
                        {data.light_coverage.w, 0.2f * data.params.y, data.layer.z, bottom / 2000.0f, top / 2000.0f}};
        if (whole) {
            dome_hurry_ = 0;
        } else if (jumped(look, look_)) {
            dome_hurry_ = kShadowSize;
        }
        look_ = look;
        const bool hurry = dome_hurry_ > 0;
        dome_first_ = whole ? 0u : dome_next_;
        dome_rows_ = whole   ? kShadowSize
                     : hurry ? std::min(kDomeRowsHurry, kShadowSize - dome_first_)
                             : rowsDue(dome_owed_, view.dome ? kDomeRows : kDomeRowsSlow, view.delta, kDomeRowsMost,
                                       kShadowSize - dome_first_);
        dome_next_ = (dome_first_ + dome_rows_) % kShadowSize;
        dome_hurry_ -= std::min(dome_hurry_, dome_rows_);
        dome_from_ = core::Vec4{view.camera.x, std::min(view.camera.y, 0.25f * bottom - static_cast<float>(view.world_origin[1])),
                                view.camera.z, whole || hurry ? 1.0f : 0.5f};
        dome_valid_ = true;
        dome_drawn_ = true;
        dome_clear_ = false;
        light_follow_ = whole || !light_ready_
                            ? 1.0f
                            : 1.0f - std::exp(-std::clamp(view.delta, 0.0f, 0.1f) / (hurry ? kLightFollowHurry : kLightFollow));
        light_ready_ = true;
    } else {
        light_follow_ = 0.0f;  // otra vista: la misma luz que la principal
    }
    light_shadows_ = settings.shadows ? data.slant.w : 0.0f;
    light_on_ = light_ready_ && irradiance_;
    light_due_ = light_on_ && !view.second_eye;
    buffers_[frame].write(&data, sizeof(data));
    return shadow_active_ ? shadow_drawn_ : core::Vec4{};
}

void VolumetricClouds::record(const vk::raii::CommandBuffer& cmd, std::uint32_t frame, const VulkanImage& depth) {
    if (dome_clear_) {
        // Sin nubes: lo que refleja el cielo deja de verlas.
        dome_clear_ = false;
        dome_drawn_ = false;
        pipelineBarrier(cmd, imageBarrier(*shadow_.handle(), kLayout, kLayout, Stage::eAllCommands, Access::eShaderSampledRead,
                                          Stage::eTransfer, Access::eTransferWrite));
        cmd.clearColorImage(*shadow_.handle(), kLayout, vk::ClearColorValue{0.0f, 0.0f, 0.0f, 1.0f},
                            vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 2, 2});
        pipelineBarrier(cmd, imageBarrier(*shadow_.handle(), kLayout, kLayout, Stage::eTransfer, Access::eTransferWrite,
                                          Stage::eAllCommands, Access::eShaderSampledRead));
    }
    const auto irradiance_barrier = [&](vk::PipelineStageFlags2 src, vk::AccessFlags2 src_access, vk::PipelineStageFlags2 dst,
                                        vk::AccessFlags2 dst_access) {
        vk::MemoryBarrier2 barrier{src, src_access, dst, dst_access};
        vk::DependencyInfo dependency{};
        dependency.setMemoryBarriers(barrier);
        compat::pipelineBarrier(cmd, dependency);
    };
    if (light_shown_ && !light_on_ && irradiance_) {
        // Sin nubes en esta vista: la luz del cielo despejado, tal cual.
        light_shown_ = false;
        irradiance_barrier(irradiance_readers_, Access::eShaderStorageRead | Access::eShaderStorageWrite | Access::eUniformRead,
                           Stage::eTransfer, Access::eTransferRead | Access::eTransferWrite);
        cmd.copyBuffer(irradiance_, irradiance_, vk::BufferCopy{IblProbe::kClearOffset, 0, IblProbe::kShownBytes});
        irradiance_barrier(Stage::eTransfer, Access::eTransferWrite, irradiance_readers_,
                           Access::eShaderStorageRead | Access::eShaderStorageWrite | Access::eUniformRead);
    }
    if (!active_ || frame >= trace_sets_.size()) return;
    const auto bind_pass = [&](const ComputePass& pass, const vk::raii::DescriptorSet& set) {
        cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *pass.pipeline());
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *pass.layout(), 0, *set, nullptr);
    };
    const auto groups = [](std::uint32_t texels) { return (texels + 7u) / 8u; };

    // La profundidad ya es textura para los fragment: tambien para el compute.
    pipelineBarrier(cmd, imageBarrier(*depth.handle(), compat::depthReadOnlyLayout(), compat::depthReadOnlyLayout(),
                                      Stage::eLateFragmentTests | Stage::eFragmentShader,
                                      Access::eDepthStencilAttachmentWrite, Stage::eComputeShader,
                                      Access::eShaderSampledRead, vk::ImageAspectFlagBits::eDepth));

    const bool draw_shadow = shadow_active_ && shadow_rows_ > 0;
    const bool draw_dome = dome_rows_ > 0 && frame < dome_sets_.size();
    if (draw_shadow || draw_dome) pipelineBarrier(cmd, readToWrite(*shadow_.handle()));
    if (draw_shadow) {
        bind_pass(shadow_pass_, shadow_sets_[frame]);
        for (std::int32_t map = 0; map < 2; ++map) {
            const ShadowPush push{{map, static_cast<std::int32_t>(kShadowSize), static_cast<std::int32_t>(shadow_first_),
                                   static_cast<std::int32_t>(shadow_rows_)}};
            cmd.pushConstants<ShadowPush>(*shadow_pass_.layout(), vk::ShaderStageFlagBits::eCompute, 0, push);
            cmd.dispatch(groups(kShadowSize), groups(shadow_rows_), 1);
        }
    }
    if (draw_dome) {
        // La nitida y los datos, y luego la borrosa, que se saca de ella.
        bind_pass(dome_pass_, dome_sets_[frame]);
        const auto dome = [&](std::int32_t layer, std::uint32_t side, std::uint32_t first, std::uint32_t rows) {
            const DomePush push{{layer, static_cast<std::int32_t>(side), static_cast<std::int32_t>(first),
                                 static_cast<std::int32_t>(rows)}, dome_from_};
            cmd.pushConstants<DomePush>(*dome_pass_.layout(), vk::ShaderStageFlagBits::eCompute, 0, push);
            cmd.dispatch(groups(side), groups(rows), 1);
        };
        dome(0, 2, 0, 1);
        dome(2, kShadowSize, dome_first_, dome_rows_);
        pipelineBarrier(cmd, writtenToNext(*shadow_.handle()));
        dome(3, kShadowSize, dome_first_, dome_rows_);
    }
    if (light_due_ && frame < light_sets_.size()) {
        if (draw_dome) pipelineBarrier(cmd, writtenToNext(*shadow_.handle()));
        irradiance_barrier(irradiance_readers_, Access::eShaderStorageRead | Access::eShaderStorageWrite | Access::eUniformRead,
                           Stage::eComputeShader, Access::eShaderStorageRead | Access::eShaderStorageWrite);
        bind_pass(light_pass_, light_sets_[frame]);
        const LightPush push{light_follow_, light_shadows_};
        cmd.pushConstants<LightPush>(*light_pass_.layout(), vk::ShaderStageFlagBits::eCompute, 0, push);
        cmd.dispatch(1, 1, 1);
        irradiance_barrier(Stage::eComputeShader, Access::eShaderStorageWrite, irradiance_readers_,
                           Access::eShaderStorageRead | Access::eShaderStorageWrite | Access::eUniformRead);
        light_shown_ = true;
    }
    if (draw_shadow || draw_dome) pipelineBarrier(cmd, writtenToRead(*shadow_.handle()));

    pipelineBarrier(cmd, {readToWrite(*traced_.handle()), readToWrite(*result_.handle())});
    bind_pass(trace_pass_, trace_sets_[frame]);
    cmd.dispatch(groups(trace_extent_.width), groups(trace_extent_.height), 1);
    pipelineBarrier(cmd, writtenToRead(*traced_.handle()));

    const vk::Extent2D extent = result_.extent();
    bind_pass(resolve_pass_, resolve_sets_[frame]);
    cmd.dispatch(groups(extent.width), groups(extent.height), 1);
    pipelineBarrier(cmd, writtenToRead(*result_.handle()));

    if (!keep_history_) return;
    pipelineBarrier(cmd, imageBarrier(*history_.handle(), kLayout, kLayout, Stage::eComputeShader, Access::eShaderSampledRead,
                                      Stage::eTransfer, Access::eTransferWrite));
    vk::ImageCopy region{};
    region.srcSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, 0, 0, 2};
    region.dstSubresource = region.srcSubresource;
    region.extent = vk::Extent3D{extent.width, extent.height, 1};
    cmd.copyImage(*result_.handle(), kLayout, *history_.handle(), kLayout, region);
    pipelineBarrier(cmd, imageBarrier(*history_.handle(), kLayout, kLayout, Stage::eTransfer, Access::eTransferWrite,
                                      Stage::eComputeShader, Access::eShaderSampledRead));
    history_valid_ = true;
}

}  // namespace cramion::gfx
