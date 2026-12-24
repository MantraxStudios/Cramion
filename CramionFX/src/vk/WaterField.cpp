#include "CramionFX/vk/VulkanCompat.h"
#include "CramionFX/vk/WaterField.h"

#include "CramionFX/vk/TextureFiltering.h"
#include "CramionFX/vk/VulkanDevice.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numeric>

namespace cramion::gfx {

namespace {

using Stage = vk::PipelineStageFlagBits2;
using Access = vk::AccessFlagBits2;

constexpr std::array<float, WaterField::kMapLayers> kWindowSize = {32.0f, 256.0f, 2048.0f};  // m
constexpr std::array<float, WaterField::kRippleLevels> kRippleCell = {0.05f, 0.2f};          // m
constexpr std::uint32_t kRippleMips = 4;
constexpr std::uint32_t kMaxHulls = 24;
constexpr std::uint32_t kMaxSources = 64;
constexpr float kMapAbove = 60.0f;  // m por encima del nivel del agua que se miran
constexpr float kMapBelow = 40.0f;  // y por debajo
constexpr float kRippleStep = 1.0f / 60.0f;
// La camara a menos de esto de la superficie: el agua puede cruzar el cristal.
constexpr float kLensRange = 0.35f;
constexpr std::uint32_t kFoamSize = 512;
constexpr std::uint32_t kGroundCells = kWaterGroundSize * kWaterGroundSize;

// Igual que water_field.glsl.
struct GpuRippleSource {
    core::Vec4 center{};
    core::Vec4 shape{};
    core::Vec4 amount{};
};
struct GpuWaterField {
    std::int32_t ground_corner[kWaterGroundLevels][4]{};
    core::Vec4 counts{};
    core::Vec4 hulls[kMaxHulls * 2]{};
    GpuRippleSource sources[kMaxSources]{};
};

struct GpuMapsPush {
    std::uint32_t mode = 0;
    std::uint32_t layer = 0;
    std::int32_t step = 0;
    std::uint32_t read_layer = 0;
    core::Vec4 window{};
    core::Vec4 plane{};
};

struct GpuRipplesPush {
    std::uint32_t mode = 0;
    std::uint32_t level = 0;
    std::uint32_t read_layer = 0;
    std::uint32_t write_layer = 0;
    std::int32_t shift[2] = {0, 0};
    float cell = 0.05f;
    float dt = kRippleStep;
    float corner[2] = {0.0f, 0.0f};
    float bed_corner[2] = {0.0f, 0.0f};
    float bed_scale = 0.0f;
    float bed_layer = 0.0f;
    float damping = 0.3f;
    float limit = 0.12f;
    std::int32_t radius = 6;
    float part_from = 0.0f;
    float part_to = 1.0f;
};

vk::ImageMemoryBarrier2 layoutBarrier(vk::Image image, vk::ImageLayout from, vk::ImageLayout to, vk::PipelineStageFlags2 src_stage,
                                      vk::AccessFlags2 src_access, vk::PipelineStageFlags2 dst_stage, vk::AccessFlags2 dst_access,
                                      std::uint32_t mip, std::uint32_t mips, std::uint32_t layer, std::uint32_t layers) {
    vk::ImageMemoryBarrier2 b{};
    b.srcStageMask = src_stage;
    b.srcAccessMask = src_access;
    b.dstStageMask = dst_stage;
    b.dstAccessMask = dst_access;
    b.oldLayout = from;
    b.newLayout = to;
    b.image = image;
    b.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, mip, mips, layer, layers};
    return b;
}

void submitBarriers(const vk::raii::CommandBuffer& cmd, const std::vector<vk::ImageMemoryBarrier2>& images) {
    vk::DependencyInfo dependency{};
    dependency.setImageMemoryBarriers(images);
    compat::pipelineBarrier(cmd, dependency);
}

void computeBarrier(const vk::raii::CommandBuffer& cmd) {
    vk::MemoryBarrier2 memory{};
    memory.srcStageMask = Stage::eComputeShader;
    memory.srcAccessMask = Access::eShaderStorageWrite;
    memory.dstStageMask = Stage::eComputeShader;
    memory.dstAccessMask = Access::eShaderStorageRead | Access::eShaderStorageWrite;
    vk::DependencyInfo dependency{};
    dependency.setMemoryBarriers(memory);
    compat::pipelineBarrier(cmd, dependency);
}

// --- Textura de espuma ---
// Encaje: huecos redondos de varios tamanos (celdas de Voronoi deformadas con
// radios distintos) en tres escalas; al final los valores se reparten por igual
// (cada uno, su puesto entre todos): con el umbral 1 - d se ve la fraccion d.
std::uint32_t foamHash(std::uint32_t x, std::uint32_t y, std::uint32_t seed) {
    std::uint32_t v = (x * 0x8DA6B343u) ^ (y * 0xD8163841u) ^ (seed * 0xCB1AB31Fu);
    v = v * 747796405u + 2891336453u;
    v = ((v >> ((v >> 28u) + 4u)) ^ v) * 277803737u;
    return (v >> 22u) ^ v;
}
float foamRandom(int x, int y, int seed) {
    return static_cast<float>(foamHash(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y), static_cast<std::uint32_t>(seed))) /
           4294967296.0f;
}
float foamNoise(float u, float v, int n, int seed) {
    const float x = u * static_cast<float>(n);
    const float y = v * static_cast<float>(n);
    const int i = static_cast<int>(std::floor(x));
    const int j = static_cast<int>(std::floor(y));
    float f = x - static_cast<float>(i);
    float g = y - static_cast<float>(j);
    f = f * f * f * (f * (f * 6.0f - 15.0f) + 10.0f);
    g = g * g * g * (g * (g * 6.0f - 15.0f) + 10.0f);
    const auto at = [&](int p, int q) { return foamRandom((i + p) % n, (j + q) % n, seed); };
    return (at(0, 0) * (1.0f - f) + at(1, 0) * f) * (1.0f - g) + (at(0, 1) * (1.0f - f) + at(1, 1) * f) * g;
}
float foamFbm(float u, float v, int n, int seed, int octaves) {
    float sum = 0.0f;
    float a = 0.5f;
    for (int k = 0; k < octaves; ++k) {
        sum += a * (foamNoise(u, v, n << k, seed + k) - 0.5f);
        a *= 0.5f;
    }
    return sum;
}
// Distancia (en radios) a los dos centros mas cercanos.
void foamCells(float u, float v, int n, int seed, bool same_radius, float& first, float& second) {
    const float x = u * static_cast<float>(n);
    const float y = v * static_cast<float>(n);
    const int i = static_cast<int>(std::floor(x));
    const int j = static_cast<int>(std::floor(y));
    first = 9.0f;
    second = 9.0f;
    for (int q = -1; q <= 1; ++q) {
        for (int p = -1; p <= 1; ++p) {
            const int a = (i + p + n) % n;
            const int b = (j + q + n) % n;
            const float cx = static_cast<float>(i + p) + 0.5f + 0.9f * (foamRandom(a, b, seed) - 0.5f);
            const float cy = static_cast<float>(j + q) + 0.5f + 0.9f * (foamRandom(a, b, seed + 7) - 0.5f);
            const float r = same_radius ? 1.0f : 0.62f + 0.75f * std::pow(foamRandom(a, b, seed + 13), 1.6f);
            const float d = std::sqrt((x - cx) * (x - cx) + (y - cy) * (y - cy)) / r;
            if (d < first) {
                second = first;
                first = d;
            } else if (d < second) {
                second = d;
            }
        }
    }
}
std::vector<std::uint8_t> makeFoam() {
    constexpr std::uint32_t n = kFoamSize;
    std::vector<float> lace(n * n);
    std::vector<float> bubbles(n * n);
    std::vector<float> web(n * n);
    std::vector<float> soft(n * n);
    constexpr float kInverse = 1.0f / static_cast<float>(n);
    for (std::uint32_t y = 0; y < n; ++y) {
        for (std::uint32_t x = 0; x < n; ++x) {
            const float u = static_cast<float>(x) * kInverse;
            const float v = static_cast<float>(y) * kInverse;
            const auto wrap = [](float a) { return a - std::floor(a); };
            const float wu = wrap(u + foamFbm(u, v, 5, 1, 5) * 0.075f);
            const float wv = wrap(v + foamFbm(u, v, 5, 31, 5) * 0.075f);
            constexpr int kCells[3] = {9, 23, 57};
            constexpr int kSeeds[3] = {101, 201, 301};
            constexpr float kWeights[3] = {0.46f, 0.32f, 0.22f};
            float sum = 0.0f;
            float smallest = 0.0f;
            for (int s = 0; s < 3; ++s) {
                float f1 = 0.0f;
                float f2 = 0.0f;
                foamCells(wu, wv, kCells[s], kSeeds[s], false, f1, f2);
                const float wall = std::pow(std::clamp(1.0f - (f2 - f1) / 0.55f, 0.0f, 1.0f), 1.5f);
                const float edge = std::pow(std::clamp(f1 / 1.1f, 0.0f, 1.0f), 1.3f);
                const float value = 0.55f * edge + 0.45f * wall;
                sum += kWeights[s] * value;
                smallest = value;
            }
            const std::size_t i = static_cast<std::size_t>(y) * n + x;
            soft[i] = 0.5f + foamFbm(u, v, 4, 71, 5);
            lace[i] = sum + 0.30f * (soft[i] - 0.5f);
            bubbles[i] = std::clamp(smallest * 1.25f, 0.0f, 1.0f);
            // Causticas: el borde fino entre celdas redondeadas.
            const float cu = wrap(u + foamFbm(u, v, 3, 401, 3) * 0.10f);
            const float cv = wrap(v + foamFbm(u, v, 3, 431, 3) * 0.10f);
            float f1 = 0.0f;
            float f2 = 0.0f;
            foamCells(cu, cv, 8, 501, true, f1, f2);
            web[i] = 0.12f + 0.88f * std::exp(-(f2 - f1) * 5.5f);
        }
    }
    std::vector<std::uint32_t> order(n * n);
    std::iota(order.begin(), order.end(), 0u);
    std::sort(order.begin(), order.end(), [&](std::uint32_t a, std::uint32_t b) { return lace[a] < lace[b]; });
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(n) * n * 4);
    const auto byte = [](float a) { return static_cast<std::uint8_t>(std::lround(std::clamp(a, 0.0f, 1.0f) * 255.0f)); };
    for (std::size_t rank = 0; rank < order.size(); ++rank) {
        const std::size_t i = order[rank];
        pixels[i * 4 + 0] = byte((static_cast<float>(rank) + 0.5f) / static_cast<float>(order.size()));
        pixels[i * 4 + 1] = byte(bubbles[i]);
        pixels[i * 4 + 2] = byte(web[i]);
        pixels[i * 4 + 3] = byte(soft[i]);
    }
    return pixels;
}

}  // namespace

void WaterField::createImage(Image& out, vk::Format format, std::uint32_t size, std::uint32_t layers, std::uint32_t mips,
                             vk::ImageUsageFlags usage, bool array) const {
    const VulkanDevice& device = *device_;
    vk::ImageCreateInfo image_info{};
    image_info.imageType = vk::ImageType::e2D;
    image_info.format = format;
    image_info.extent = vk::Extent3D{size, size, 1};
    image_info.mipLevels = mips;
    image_info.arrayLayers = layers;
    image_info.samples = vk::SampleCountFlagBits::e1;
    image_info.tiling = vk::ImageTiling::eOptimal;
    image_info.usage = usage;
    image_info.initialLayout = vk::ImageLayout::eUndefined;
    out.image = vk::raii::Image(device.handle(), image_info);
    const vk::MemoryRequirements requirements = out.image.getMemoryRequirements();
    vk::MemoryAllocateInfo allocate_info{};
    allocate_info.allocationSize = requirements.size;
    allocate_info.memoryTypeIndex = device.findMemoryType(requirements.memoryTypeBits, vk::MemoryPropertyFlagBits::eDeviceLocal);
    out.memory = vk::raii::DeviceMemory(device.handle(), allocate_info);
    out.image.bindMemory(*out.memory, 0);

    vk::ImageViewCreateInfo view_info{};
    view_info.image = *out.image;
    view_info.viewType = array ? vk::ImageViewType::e2DArray : vk::ImageViewType::e2D;
    view_info.format = format;
    view_info.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, mips, 0, layers};
    if (usage & vk::ImageUsageFlagBits::eSampled) out.sampled = vk::raii::ImageView(device.handle(), view_info);
    view_info.subresourceRange.levelCount = 1;
    if (usage & vk::ImageUsageFlagBits::eStorage) out.storage = vk::raii::ImageView(device.handle(), view_info);
    if (usage & vk::ImageUsageFlagBits::eColorAttachment) {
        view_info.viewType = vk::ImageViewType::e2D;
        view_info.subresourceRange.layerCount = 1;
        for (std::uint32_t l = 0; l < layers; ++l) {
            view_info.subresourceRange.baseArrayLayer = l;
            out.layers.emplace_back(device.handle(), view_info);
        }
    }
}

void WaterField::create(const VulkanDevice& device, std::uint32_t frames) {
    destroy();
    device_ = &device;
    frames_ = frames;
    using Usage = vk::ImageUsageFlagBits;
    createImage(solid_, kSolidFormat, kMapSize, kSolidLayers, 1, Usage::eColorAttachment | Usage::eSampled | Usage::eTransferDst);
    createImage(scratch_, vk::Format::eR16G16B16A16Sfloat, kMapSize, 2, 1, Usage::eStorage);
    createImage(bed_, vk::Format::eR16G16B16A16Sfloat, kMapSize, kMapLayers, 1, Usage::eStorage | Usage::eSampled | Usage::eTransferDst);
    createImage(state_, vk::Format::eR32G32B32A32Sfloat, kRippleSize, kRippleLevels * 2, 1, Usage::eStorage | Usage::eTransferDst);
    createImage(ripples_, vk::Format::eR16G16B16A16Sfloat, kRippleSize, kRippleLevels, kRippleMips,
                Usage::eStorage | Usage::eSampled | Usage::eTransferSrc | Usage::eTransferDst);
    // Espuma: un solo texel (sin espuma) hasta que el hilo termine la de verdad.
    createFoam(std::vector<std::uint8_t>{0, 0, 0, 128}, 1);
    foam_job_ = std::async(std::launch::async, makeFoam);
    foam_new_ = false;

    vk::SamplerCreateInfo sampler_info{};
    sampler_info.magFilter = vk::Filter::eLinear;
    sampler_info.minFilter = vk::Filter::eLinear;
    sampler_info.mipmapMode = vk::SamplerMipmapMode::eLinear;
    sampler_info.addressModeU = vk::SamplerAddressMode::eClampToEdge;
    sampler_info.addressModeV = vk::SamplerAddressMode::eClampToEdge;
    sampler_info.addressModeW = vk::SamplerAddressMode::eClampToEdge;
    sampler_info.maxLod = VK_LOD_CLAMP_NONE;
    clamp_ = vk::raii::Sampler(device.handle(), sampler_info);
    sampler_info.addressModeU = vk::SamplerAddressMode::eRepeat;
    sampler_info.addressModeV = vk::SamplerAddressMode::eRepeat;
    applyTextureFiltering(sampler_info, device.physicalDevice(), TextureFiltering{8.0f, 0.0f});
    repeat_ = vk::raii::Sampler(device.handle(), sampler_info);

    // Todo vacio y en su sitio: las de trabajo siempre en General; las que lee el agua, legibles. El
    // mapa del fondo tambien va siempre en General: se rehace una capa mientras las otras se leen, y
    // el descriptor con que se escribe las abarca todas.
    const vk::Image solid = *solid_.image;
    const vk::Image scratch = *scratch_.image;
    const vk::Image bed = *bed_.image;
    const vk::Image state = *state_.image;
    const vk::Image ripples = *ripples_.image;
    device.submitOneTime([&](const vk::raii::CommandBuffer& cmd) {
        constexpr auto kUndefined = vk::ImageLayout::eUndefined;
        constexpr auto kDst = vk::ImageLayout::eTransferDstOptimal;
        constexpr auto kRead = vk::ImageLayout::eShaderReadOnlyOptimal;
        constexpr auto kGeneral = vk::ImageLayout::eGeneral;
        submitBarriers(cmd, {layoutBarrier(solid, kUndefined, kDst, Stage::eNone, Access::eNone, Stage::eClear, Access::eTransferWrite, 0, 1, 0, kSolidLayers),
                             layoutBarrier(bed, kUndefined, kGeneral, Stage::eNone, Access::eNone, Stage::eClear, Access::eTransferWrite, 0, 1, 0, kMapLayers),
                             layoutBarrier(state, kUndefined, kGeneral, Stage::eNone, Access::eNone, Stage::eClear, Access::eTransferWrite, 0, 1, 0, kRippleLevels * 2),
                             layoutBarrier(ripples, kUndefined, kDst, Stage::eNone, Access::eNone, Stage::eClear, Access::eTransferWrite, 0, kRippleMips, 0, kRippleLevels),
                             layoutBarrier(scratch, kUndefined, kGeneral, Stage::eNone, Access::eNone, Stage::eComputeShader, Access::eShaderStorageWrite, 0, 1, 0, 2)});
        const vk::ClearColorValue zero{std::array<float, 4>{0.0f, 0.0f, 0.0f, 0.0f}};
        const vk::ClearColorValue deep{std::array<float, 4>{-200.0f, 1000.0f, 60.0f, 0.0f}};
        const auto range = [](std::uint32_t mips, std::uint32_t layers) {
            return vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, mips, 0, layers};
        };
        cmd.clearColorImage(solid, kDst, zero, range(1, kSolidLayers));
        cmd.clearColorImage(bed, kGeneral, deep, range(1, kMapLayers));
        cmd.clearColorImage(state, kGeneral, zero, range(1, kRippleLevels * 2));
        cmd.clearColorImage(ripples, kDst, zero, range(kRippleMips, kRippleLevels));
        const auto readers = Stage::eVertexShader | Stage::eFragmentShader | Stage::eComputeShader;
        submitBarriers(cmd, {layoutBarrier(solid, kDst, kRead, Stage::eClear, Access::eTransferWrite, readers, Access::eShaderSampledRead, 0, 1, 0, kSolidLayers),
                             layoutBarrier(bed, kGeneral, kGeneral, Stage::eClear, Access::eTransferWrite, readers, Access::eShaderSampledRead, 0, 1, 0, kMapLayers),
                             layoutBarrier(state, kGeneral, kGeneral, Stage::eClear, Access::eTransferWrite, Stage::eComputeShader, Access::eShaderStorageRead, 0, 1, 0, kRippleLevels * 2),
                             layoutBarrier(ripples, kDst, kRead, Stage::eClear, Access::eTransferWrite, readers, Access::eShaderSampledRead, 0, kRippleMips, 0, kRippleLevels)});
    });

    const std::array<vk::DescriptorType, 5> maps_bindings = {vk::DescriptorType::eStorageBuffer, vk::DescriptorType::eStorageBuffer,
                                                             vk::DescriptorType::eCombinedImageSampler, vk::DescriptorType::eStorageImage,
                                                             vk::DescriptorType::eStorageImage};
    ComputePassDesc maps_desc{};
    maps_desc.shader = "water_maps.comp.spv";
    maps_desc.bindings = maps_bindings;
    maps_desc.push_constant_size = sizeof(GpuMapsPush);
    maps_pass_.create(device, maps_desc);
    const std::array<vk::DescriptorType, 4> ripples_bindings = {vk::DescriptorType::eStorageBuffer, vk::DescriptorType::eCombinedImageSampler,
                                                                vk::DescriptorType::eStorageImage, vk::DescriptorType::eStorageImage};
    ComputePassDesc ripples_desc{};
    ripples_desc.shader = "water_ripples.comp.spv";
    ripples_desc.bindings = ripples_bindings;
    ripples_desc.push_constant_size = sizeof(GpuRipplesPush);
    ripples_pass_.create(device, ripples_desc);

    const std::array<vk::DescriptorPoolSize, 3> sizes = {{
        {vk::DescriptorType::eStorageBuffer, frames * 3},
        {vk::DescriptorType::eCombinedImageSampler, frames * 2},
        {vk::DescriptorType::eStorageImage, frames * 4},
    }};
    vk::DescriptorPoolCreateInfo pool_info{};
    pool_info.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet;
    pool_info.maxSets = frames * 2;
    pool_info.setPoolSizes(sizes);
    pool_ = vk::raii::DescriptorPool(device.handle(), pool_info);
    const auto allocate = [&](const ComputePass& pass) {
        const std::vector<vk::DescriptorSetLayout> layouts(frames, *pass.descriptorSetLayout());
        vk::DescriptorSetAllocateInfo alloc{};
        alloc.descriptorPool = *pool_;
        alloc.setSetLayouts(layouts);
        std::vector<vk::raii::DescriptorSet> sets = vk::raii::DescriptorSets(device.handle(), alloc);
        return sets;
    };
    maps_sets_ = allocate(maps_pass_);
    ripples_sets_ = allocate(ripples_pass_);

    field_buffers_.resize(frames);
    ground_buffers_.resize(frames);
    ground_uploaded_.assign(frames, {});
    const auto host = vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent;
    for (std::uint32_t i = 0; i < frames; ++i) {
        field_buffers_[i].create(device, sizeof(GpuWaterField), vk::BufferUsageFlagBits::eStorageBuffer, host, "agua: fuentes y cascos");
        ground_buffers_[i].create(device, sizeof(float) * kGroundCells * kWaterGroundLevels, vk::BufferUsageFlagBits::eStorageBuffer, host,
                                  "agua: suelo");
        const auto buffer = [&](vk::DescriptorSet set, std::uint32_t binding, const VulkanBuffer& b) {
            vk::DescriptorBufferInfo info{};
            info.buffer = *b.handle();
            info.range = VK_WHOLE_SIZE;
            vk::WriteDescriptorSet write{};
            write.dstSet = set;
            write.dstBinding = binding;
            write.descriptorType = vk::DescriptorType::eStorageBuffer;
            write.setBufferInfo(info);
            device.handle().updateDescriptorSets(write, nullptr);
        };
        const auto image = [&](vk::DescriptorSet set, std::uint32_t binding, vk::DescriptorType type, vk::Sampler sampler, vk::ImageView view,
                               vk::ImageLayout layout) {
            const vk::DescriptorImageInfo info{sampler, view, layout};
            vk::WriteDescriptorSet write{};
            write.dstSet = set;
            write.dstBinding = binding;
            write.descriptorType = type;
            write.setImageInfo(info);
            device.handle().updateDescriptorSets(write, nullptr);
        };
        constexpr auto kSampled = vk::DescriptorType::eCombinedImageSampler;
        constexpr auto kStorage = vk::DescriptorType::eStorageImage;
        constexpr auto kRead = vk::ImageLayout::eShaderReadOnlyOptimal;
        constexpr auto kGeneral = vk::ImageLayout::eGeneral;
        buffer(*maps_sets_[i], 0, field_buffers_[i]);
        buffer(*maps_sets_[i], 1, ground_buffers_[i]);
        image(*maps_sets_[i], 2, kSampled, *clamp_, *solid_.sampled, kRead);
        image(*maps_sets_[i], 3, kStorage, nullptr, *scratch_.storage, kGeneral);
        image(*maps_sets_[i], 4, kStorage, nullptr, *bed_.storage, kGeneral);
        buffer(*ripples_sets_[i], 0, field_buffers_[i]);
        image(*ripples_sets_[i], 1, kSampled, *clamp_, *bed_.sampled, kGeneral);
        image(*ripples_sets_[i], 2, kStorage, nullptr, *state_.storage, kGeneral);
        image(*ripples_sets_[i], 3, kStorage, nullptr, *ripples_.storage, kGeneral);
    }
    windows_ = {};
    grids_ = {};
    calm_ = 1000.0f;
    ripples_active_ = false;
}

void WaterField::createFoam(const std::vector<std::uint8_t>& pixels, std::uint32_t size) {
    // Mipmaps en la CPU (media 2 x 2; en mosaico).
    std::vector<std::vector<std::uint8_t>> mips = {pixels};
    for (std::uint32_t s = size; s > 1; s /= 2) {
        const std::vector<std::uint8_t>& from = mips.back();
        const std::uint32_t half = s / 2;
        std::vector<std::uint8_t> to(static_cast<std::size_t>(half) * half * 4);
        for (std::uint32_t y = 0; y < half; ++y) {
            for (std::uint32_t x = 0; x < half; ++x) {
                for (std::uint32_t c = 0; c < 4; ++c) {
                    const auto at = [&](std::uint32_t px, std::uint32_t py) { return static_cast<std::uint32_t>(from[(static_cast<std::size_t>(py) * s + px) * 4 + c]); };
                    to[(static_cast<std::size_t>(y) * half + x) * 4 + c] =
                        static_cast<std::uint8_t>((at(2 * x, 2 * y) + at(2 * x + 1, 2 * y) + at(2 * x, 2 * y + 1) + at(2 * x + 1, 2 * y + 1) + 2) / 4);
                }
            }
        }
        mips.push_back(std::move(to));
    }
    foam_ = Image{};
    const auto levels = static_cast<std::uint32_t>(mips.size());
    createImage(foam_, vk::Format::eR8G8B8A8Unorm, size, 1, levels, vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst, false);
    std::vector<std::uint8_t> all;
    std::vector<vk::BufferImageCopy> regions;
    std::uint32_t s = size;
    for (std::uint32_t m = 0; m < levels; ++m, s = std::max(s / 2, 1u)) {
        vk::BufferImageCopy region{};
        region.bufferOffset = all.size();
        region.imageSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, m, 0, 1};
        region.imageExtent = vk::Extent3D{s, s, 1};
        regions.push_back(region);
        all.insert(all.end(), mips[m].begin(), mips[m].end());
    }
    VulkanBuffer staging;
    staging.create(*device_, all.size(), vk::BufferUsageFlagBits::eTransferSrc,
                   vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
    staging.write(all.data(), all.size());
    const vk::Image image = *foam_.image;
    device_->submitOneTime([&](const vk::raii::CommandBuffer& cmd) {
        submitBarriers(cmd, {layoutBarrier(image, vk::ImageLayout::eUndefined, vk::ImageLayout::eTransferDstOptimal, Stage::eNone, Access::eNone,
                                           Stage::eCopy, Access::eTransferWrite, 0, levels, 0, 1)});
        cmd.copyBufferToImage(*staging.handle(), image, vk::ImageLayout::eTransferDstOptimal, regions);
        submitBarriers(cmd, {layoutBarrier(image, vk::ImageLayout::eTransferDstOptimal, vk::ImageLayout::eShaderReadOnlyOptimal, Stage::eCopy,
                                           Access::eTransferWrite, Stage::eFragmentShader, Access::eShaderSampledRead, 0, levels, 0, 1)});
    });
}

bool WaterField::foamJustReady() {
    if (device_ == nullptr || !foam_job_.valid() || foam_job_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return false;
    const std::vector<std::uint8_t> pixels = foam_job_.get();
    device_->handle().waitIdle();  // la de un texel puede estar en uso
    createFoam(pixels, kFoamSize);
    return true;
}

void WaterField::destroy() {
    if (foam_job_.valid()) foam_job_.wait();
    foam_job_ = {};
    maps_sets_.clear();
    ripples_sets_.clear();
    pool_ = nullptr;
    maps_pass_.destroy();
    ripples_pass_.destroy();
    field_buffers_.clear();
    ground_buffers_.clear();
    ground_uploaded_.clear();
    solid_ = Image{};
    scratch_ = Image{};
    bed_ = Image{};
    state_ = Image{};
    ripples_ = Image{};
    foam_ = Image{};
    clamp_ = nullptr;
    repeat_ = nullptr;
    views_.clear();
    device_ = nullptr;
}

namespace {
// Donde estan las barcas, a pasos de `step` m: si cambia, alguna se ha movido.
float hullMark(const std::vector<WaterHull>& hulls, float step) {
    std::uint32_t mark = 2166136261u;
    const auto mix = [&](float v) { mark = (mark ^ static_cast<std::uint32_t>(static_cast<std::int32_t>(std::lround(v)))) * 16777619u; };
    for (const WaterHull& hull : hulls) {
        if (hull.half_u > 1e5f) continue;
        mix(hull.center.x / step);
        mix(hull.center.y / step);
        mix(hull.axis.x * 40.0f);
        mix(hull.axis.y * 40.0f);
    }
    return static_cast<float>((mark ^ (mark >> 16)) & 0xFFFFu);
}
}  // namespace

void WaterField::plan(const core::Vec3& camera, const core::Vec3& forward) {
    views_.clear();
    if (device_ == nullptr || quality_ >= 2 || desc_.body < 0) {
        for (Window& w : windows_) w.valid = false;
        return;
    }
    core::Vec3 flat{forward.x, 0.0f, forward.z};
    flat = core::length(flat) > 1e-3f ? core::normalize(flat) : core::Vec3{0.0f, 0.0f, 0.0f};
    const core::Vec4 plane{desc_.level.x, desc_.level.y, desc_.level.z, 0.0f};
    std::uint64_t ground = 1469598103934665603ull;
    for (const WaterGroundLevel& level : desc_.ground) ground = (ground ^ (level.heights != nullptr ? level.version : 0u)) * 1099511628211ull;
    constexpr std::array<float, kMapLayers> kSnap = {0.5f, 8.0f, 64.0f};
    constexpr std::array<std::uint32_t, kMapLayers> kMaxAge = {1, 45, 240};
    constexpr std::array<std::uint32_t, kMapLayers> kGroundAge = {1, 12, 30};
    bool slow = false;  // las dos grandes, nunca en el mismo frame (salvo al empezar)
    for (std::uint32_t l = 0; l < kMapLayers; ++l) {
        Window& w = windows_[l];
        ++w.age;
        // Lejos del agua, el mapa cercano no se ve (y por encima, el siguiente tampoco).
        if (desc_.distance > (l == 0 ? 40.0f : l == 1 ? 500.0f : 3000.0f)) {
            w.valid = false;
            continue;
        }
        const float ahead = l == 0 ? 6.0f : 0.0f;
        const float half = kWindowSize[l] * 0.5f;
        const float cx = std::round((camera.x + flat.x * ahead) / kSnap[l]) * kSnap[l] - half;
        const float cz = std::round((camera.z + flat.z * ahead) / kSnap[l]) * kSnap[l] - half;
        const float moved = std::max(std::abs(cx - w.window.x), std::abs(cz - w.window.y));
        // El nivel del agua de antes y el de ahora en el centro.
        const float now = plane.x * camera.x + plane.y * camera.z + plane.z;
        const float then = w.plane.x * camera.x + w.plane.y * camera.z + w.plane.z;
        const bool changed = !w.valid || std::abs(now - then) > (l == 0 ? 0.002f : 0.05f) || map_body_ != desc_.body;
        const std::uint32_t max_age = l == 0 && quality_ > 0 ? 3u : kMaxAge[l];
        // Una barca que se mueve: su hueco seco va con ella (en la w del plano,
        // que nadie mas usa, la huella de donde estaban las barcas).
        const float boats = l < kSolidLayers ? hullMark(desc_.hulls, l == 0 ? 0.05f : 0.25f) : 0.0f;
        const bool sailed = w.plane.w != boats && w.age >= (l == 0 ? 1u : 6u);
        const bool due = changed || sailed || moved >= kSnap[l] * 0.99f || w.age >= max_age || (w.ground != ground && w.age >= kGroundAge[l]);
        if (!due || (l > 0 && slow && !changed)) continue;
        slow = slow || l > 0;
        w.valid = true;
        w.age = 0;
        w.ground = ground;
        w.plane = plane;
        w.plane.w = boats;
        w.window = core::Vec4{cx, cz, kWindowSize[l] / static_cast<float>(kMapSize), 1.0f};
        MapView view;
        view.layer = l;
        view.window = w.window;
        view.plane = plane;
        view.range = core::Vec4{kMapAbove, kMapAbove + kMapBelow, 0.0f, 0.0f};
        // Desde arriba, con la profundidad medida desde el plano del agua (un
        // rio en cuesta sigue siendo "el nivel"): x del mapa = x, y = z.
        core::Mat4 m{};
        std::memset(&m, 0, sizeof(m));
        m.m[0][0] = 2.0f / kWindowSize[l];
        m.m[3][0] = -2.0f * cx / kWindowSize[l] - 1.0f;
        m.m[2][1] = 2.0f / kWindowSize[l];
        m.m[3][1] = -2.0f * cz / kWindowSize[l] - 1.0f;
        m.m[0][2] = plane.x / view.range.y;
        m.m[1][2] = -1.0f / view.range.y;
        m.m[2][2] = plane.y / view.range.y;
        m.m[3][2] = (plane.z + kMapAbove) / view.range.y;
        m.m[3][3] = 1.0f;
        view.view_projection = m;
        views_.push_back(view);
    }
    map_body_ = desc_.body;

    // --- Ondas: donde cae cada rejilla ---
    pending_step_ = fresh_ && desc_.steps > 0;
    fresh_ = false;
    const bool pushing = !desc_.sources.empty();
    calm_ = pushing ? 0.0f : calm_ + static_cast<float>(desc_.steps) * kRippleStep;
    if (ripple_body_ != desc_.body || calm_ > 30.0f) {
        ripples_active_ = false;
        for (Grid& grid : grids_) grid.placed = false;
        ripple_body_ = desc_.body;
    }
    if (pushing) ripples_active_ = true;
    if (ripples_active_ && pending_step_) {
        const float dt = static_cast<float>(desc_.steps) * kRippleStep;
        drift_.x += desc_.drift.x * dt;
        drift_.y += desc_.drift.y * dt;
        // La deriva, siempre pequena (en celdas enteras no cambia nada).
        for (std::uint32_t l = 0; l < kRippleLevels; ++l) {
            grids_[l].shift_x = 0;
            grids_[l].shift_z = 0;
        }
        const float wrap = 64.0f * kRippleCell[1];
        const auto rebase = [&](float& value, std::int32_t Grid::*corner) {
            if (std::abs(value) < wrap) return;
            const float turns = value > 0.0f ? 1.0f : -1.0f;
            value -= turns * wrap;
            for (std::uint32_t l = 0; l < kRippleLevels; ++l) {
                grids_[l].*corner += static_cast<std::int32_t>(std::lround(turns * wrap / kRippleCell[l]));
            }
        };
        rebase(drift_.x, &Grid::corner_x);
        rebase(drift_.y, &Grid::corner_z);
        for (std::uint32_t l = 0; l < kRippleLevels; ++l) {
            Grid& grid = grids_[l];
            const float ahead = l == 0 ? 4.0f : 8.0f;
            const float cell = kRippleCell[l];
            const auto corner = [&](float center, float offset) {
                return static_cast<std::int32_t>(std::lround((center - offset) / (cell * 8.0f))) * 8 - static_cast<std::int32_t>(kRippleSize / 2);
            };
            const std::int32_t x = corner(camera.x + flat.x * ahead, drift_.x);
            const std::int32_t z = corner(camera.z + flat.z * ahead, drift_.y);
            // Recien puesta: todo lo de antes cae fuera (en calma).
            grid.shift_x = grid.placed ? x - grid.corner_x : 1 << 20;
            grid.shift_z = grid.placed ? z - grid.corner_z : 1 << 20;
            grid.corner_x = x;
            grid.corner_z = z;
            grid.placed = true;
        }
    }
}

void WaterField::prepare(std::uint32_t frame) {
    if (device_ == nullptr || frame >= field_buffers_.size()) return;
    static thread_local GpuWaterField data;
    data = GpuWaterField{};
    for (std::uint32_t l = 0; l < kWaterGroundLevels; ++l) {
        const WaterGroundLevel& level = desc_.ground[l];
        if (level.heights == nullptr) continue;
        data.ground_corner[l][0] = level.corner_x;
        data.ground_corner[l][1] = level.corner_z;
        data.ground_corner[l][2] = 1;
        if (!views_.empty() && ground_uploaded_[frame][l] != level.version) {
            ground_buffers_[frame].write(level.heights, sizeof(float) * kGroundCells, sizeof(float) * kGroundCells * l);
            ground_uploaded_[frame][l] = level.version;
        }
    }
    const std::uint32_t hulls = static_cast<std::uint32_t>(std::min<std::size_t>(desc_.hulls.size(), kMaxHulls));
    for (std::uint32_t i = 0; i < hulls; ++i) {
        const WaterHull& h = desc_.hulls[i];
        data.hulls[i * 2] = core::Vec4{h.center.x, h.center.y, h.axis.x, h.axis.y};
        data.hulls[i * 2 + 1] = core::Vec4{h.half_u, h.half_v, h.bottom, h.lift};
    }
    const std::uint32_t sources = static_cast<std::uint32_t>(std::min<std::size_t>(desc_.sources.size(), kMaxSources));
    const float part = 1.0f / static_cast<float>(std::max(desc_.steps, 1u));
    for (std::uint32_t i = 0; i < sources; ++i) {
        const WaterRippleSource& s = desc_.sources[i];
        data.sources[i].center = core::Vec4{s.to.x, s.to.y, s.from.x, s.from.y};
        data.sources[i].shape = core::Vec4{s.axis.x, s.axis.y, s.half_u, s.half_v};
        data.sources[i].amount = core::Vec4{s.draft, s.sink * part, s.foam * part, s.coarse ? 1.0f : 0.0f};
    }
    data.counts = core::Vec4{static_cast<float>(hulls), static_cast<float>(sources), desc_.blocks ? 1.0f : 0.0f, 0.0f};
    field_buffers_[frame].write(&data, sizeof(data));
}

void WaterField::recordMaps(const vk::raii::CommandBuffer& cmd, std::uint32_t frame) {
    if (device_ == nullptr || views_.empty() || frame >= maps_sets_.size()) return;
    const auto readers = Stage::eVertexShader | Stage::eFragmentShader | Stage::eComputeShader;
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *maps_pass_.pipeline());
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *maps_pass_.layout(), 0, *maps_sets_[frame], nullptr);
    for (const MapView& view : views_) {
        GpuMapsPush push{};
        push.layer = view.layer;
        push.window = core::Vec4{view.window.x, view.window.y, view.window.z, view.objects ? 1.0f : 0.0f};
        push.plane = view.plane;
        const auto run = [&](std::uint32_t mode, std::int32_t step) {
            push.mode = mode;
            push.step = step;
            cmd.pushConstants<GpuMapsPush>(*maps_pass_.layout(), vk::ShaderStageFlagBits::eCompute, 0, push);
            cmd.dispatch(kMapSize / 8, kMapSize / 8, 1);
        };
        submitBarriers(cmd, {layoutBarrier(*scratch_.image, vk::ImageLayout::eGeneral, vk::ImageLayout::eGeneral, Stage::eComputeShader,
                                           Access::eShaderStorageRead | Access::eShaderStorageWrite, Stage::eComputeShader,
                                           Access::eShaderStorageRead | Access::eShaderStorageWrite, 0, 1, 0, 2),
                             layoutBarrier(*bed_.image, vk::ImageLayout::eGeneral, vk::ImageLayout::eGeneral, readers,
                                           Access::eShaderSampledRead, Stage::eComputeShader, Access::eShaderStorageWrite, 0, 1, view.layer, 1)});
        run(0, 0);
        push.read_layer = 0;
        const auto next = [&](std::uint32_t mode, std::int32_t step) {
            computeBarrier(cmd);
            run(mode, step);
            push.read_layer = 1u - push.read_layer;
        };
        if (view.layer < kSolidLayers) {
            for (const std::int32_t step : {16, 8, 4, 2, 1}) next(1, step);
        }
        const std::int32_t blur = view.layer == 1 ? 6 : view.layer == 2 ? 2 : 0;
        if (blur > 0) {
            next(2, blur);
            next(3, blur);
        }
        computeBarrier(cmd);
        run(4, 0);
        submitBarriers(cmd, {layoutBarrier(*bed_.image, vk::ImageLayout::eGeneral, vk::ImageLayout::eGeneral, Stage::eComputeShader,
                                           Access::eShaderStorageWrite, readers, Access::eShaderSampledRead, 0, 1, view.layer, 1)});
    }
}

void WaterField::recordRipples(const vk::raii::CommandBuffer& cmd, std::uint32_t frame) {
    if (device_ == nullptr || !ripples_active_ || !pending_step_ || quality_ >= 2 || frame >= ripples_sets_.size()) return;
    pending_step_ = false;
    const auto readers = Stage::eVertexShader | Stage::eFragmentShader;
    const vk::Image out = *ripples_.image;
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *ripples_pass_.pipeline());
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *ripples_pass_.layout(), 0, *ripples_sets_[frame], nullptr);
    submitBarriers(cmd, {layoutBarrier(*state_.image, vk::ImageLayout::eGeneral, vk::ImageLayout::eGeneral, Stage::eComputeShader,
                                       Access::eShaderStorageRead | Access::eShaderStorageWrite, Stage::eComputeShader,
                                       Access::eShaderStorageRead | Access::eShaderStorageWrite, 0, 1, 0, kRippleLevels * 2),
                         layoutBarrier(out, vk::ImageLayout::eShaderReadOnlyOptimal, vk::ImageLayout::eGeneral, readers, Access::eShaderSampledRead,
                                       Stage::eComputeShader, Access::eShaderStorageWrite, 0, 1, 0, kRippleLevels),
                         layoutBarrier(out, vk::ImageLayout::eShaderReadOnlyOptimal, vk::ImageLayout::eTransferDstOptimal, readers,
                                       Access::eShaderSampledRead, Stage::eBlit, Access::eTransferWrite, 1, kRippleMips - 1, 0, kRippleLevels)});
    const std::uint32_t steps = std::clamp(desc_.steps, 1u, 4u);
    for (std::uint32_t step = 0; step <= steps; ++step) {
        if (step > 0) computeBarrier(cmd);
        for (std::uint32_t l = 0; l < kRippleLevels; ++l) {
            Grid& grid = grids_[l];
            GpuRipplesPush push{};
            push.level = l;
            push.cell = kRippleCell[l];
            push.corner[0] = static_cast<float>(grid.corner_x) * push.cell + drift_.x;
            push.corner[1] = static_cast<float>(grid.corner_z) * push.cell + drift_.y;
            // Lo solido: el mapa de 32 m para la fina y el de 256 m para la gruesa.
            const Window& bed = windows_[l];
            if (bed.valid) {
                push.bed_corner[0] = bed.window.x;
                push.bed_corner[1] = bed.window.y;
                push.bed_scale = 1.0f / kWindowSize[l];
                push.bed_layer = static_cast<float>(l);
            }
            push.damping = l == 0 ? 0.35f : 0.18f;
            push.limit = l == 0 ? 0.10f : 0.35f;
            push.radius = quality_ > 0 ? 4 : 6;
            if (step < steps) {
                push.mode = 0;
                push.read_layer = l * 2 + grid.current;
                push.write_layer = l * 2 + (1u - grid.current);
                push.shift[0] = step == 0 ? grid.shift_x : 0;
                push.shift[1] = step == 0 ? grid.shift_z : 0;
                push.part_from = static_cast<float>(step) / static_cast<float>(steps);
                push.part_to = static_cast<float>(step + 1) / static_cast<float>(steps);
                grid.current = 1u - grid.current;
            } else {
                push.mode = 1;
                push.read_layer = l * 2 + grid.current;
            }
            cmd.pushConstants<GpuRipplesPush>(*ripples_pass_.layout(), vk::ShaderStageFlagBits::eCompute, 0, push);
            cmd.dispatch(kRippleSize / 8, kRippleSize / 8, 1);
        }
    }
    // Mipmaps: la malla de lejos lee la media, no una muestra suelta.
    submitBarriers(cmd, {layoutBarrier(out, vk::ImageLayout::eGeneral, vk::ImageLayout::eTransferSrcOptimal, Stage::eComputeShader,
                                       Access::eShaderStorageWrite, Stage::eBlit, Access::eTransferRead, 0, 1, 0, kRippleLevels)});
    for (std::uint32_t m = 1; m < kRippleMips; ++m) {
        const std::int32_t src = static_cast<std::int32_t>(kRippleSize >> (m - 1));
        vk::ImageBlit2 region{};
        region.srcSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, m - 1, 0, kRippleLevels};
        region.srcOffsets[1] = vk::Offset3D{src, src, 1};
        region.dstSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, m, 0, kRippleLevels};
        region.dstOffsets[1] = vk::Offset3D{src / 2, src / 2, 1};
        vk::BlitImageInfo2 blit{};
        blit.srcImage = out;
        blit.srcImageLayout = vk::ImageLayout::eTransferSrcOptimal;
        blit.dstImage = out;
        blit.dstImageLayout = vk::ImageLayout::eTransferDstOptimal;
        blit.filter = vk::Filter::eLinear;
        blit.setRegions(region);
        cmd.blitImage2(blit);
        submitBarriers(cmd, {layoutBarrier(out, vk::ImageLayout::eTransferDstOptimal, vk::ImageLayout::eTransferSrcOptimal, Stage::eBlit,
                                           Access::eTransferWrite, Stage::eBlit, Access::eTransferRead, m, 1, 0, kRippleLevels)});
    }
    submitBarriers(cmd, {layoutBarrier(out, vk::ImageLayout::eTransferSrcOptimal, vk::ImageLayout::eShaderReadOnlyOptimal, Stage::eBlit,
                                       Access::eTransferRead | Access::eTransferWrite, readers, Access::eShaderSampledRead, 0, kRippleMips, 0,
                                       kRippleLevels)});
}

WaterFieldUniform WaterField::uniform() const {
    WaterFieldUniform u;
    if (device_ == nullptr) return u;
    u.shore = desc_.shore;
    const float above = desc_.camera_above;
    // El cristal del objetivo a 13 cm: la mitad de la pantalla bajo el agua dura
    // unos 15 cm de camara, como con una carcasa de verdad.
    u.lens = core::Vec4{0.13f, std::abs(above) < kLensRange ? 1.0f : 0.0f, above, 0.0026f};
    if (desc_.body < 0) return u;
    u.level = core::Vec4{desc_.level.x, desc_.level.y, desc_.level.z, static_cast<float>(desc_.body)};
    for (std::uint32_t l = 0; l < kMapLayers; ++l) {
        const Window& w = windows_[l];
        u.bed_window[l] = core::Vec4{w.window.x, w.window.y, 1.0f / kWindowSize[l], w.valid ? 1.0f : 0.0f};
        u.bed_plane[l] = w.plane;
    }
    u.ripple.x = ripples_active_ && grids_[0].placed ? 1.0f : 0.0f;
    for (std::uint32_t l = 0; l < kRippleLevels; ++l) {
        const float cell = kRippleCell[l];
        u.ripple_window[l] = core::Vec4{static_cast<float>(grids_[l].corner_x) * cell + drift_.x,
                                        static_cast<float>(grids_[l].corner_z) * cell + drift_.y,
                                        1.0f / (cell * static_cast<float>(kRippleSize)), static_cast<float>(kRippleSize)};
    }
    return u;
}

vk::DescriptorImageInfo WaterField::rippleInfo() const {
    return vk::DescriptorImageInfo{*clamp_, *ripples_.sampled, vk::ImageLayout::eShaderReadOnlyOptimal};
}
vk::DescriptorImageInfo WaterField::bedInfo() const {
    return vk::DescriptorImageInfo{*clamp_, *bed_.sampled, vk::ImageLayout::eGeneral};
}
vk::DescriptorImageInfo WaterField::foamInfo() const {
    return vk::DescriptorImageInfo{*repeat_, *foam_.sampled, vk::ImageLayout::eShaderReadOnlyOptimal};
}

}  // namespace cramion::gfx
