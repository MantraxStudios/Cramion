#include "CramionFX/vk/VulkanCompat.h"
#include "CramionFX/vk/PipelineBatch.h"
#include "CramionFX/vk/FluidSurface.h"

#include "CramionFX/vk/GBuffer.h"
#include "CramionFX/vk/TransparentFog.h"
#include "CramionFX/vk/VulkanDevice.h"
#include "CramionFX/vk/VulkanShader.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <span>

namespace cramion::gfx {

namespace {

using Type = vk::DescriptorType;
using Stage = vk::PipelineStageFlagBits2;
using Access = vk::AccessFlagBits2;
using Layout = vk::ImageLayout;

constexpr vk::Format kFrontFormat = vk::Format::eD32Sfloat;
constexpr vk::Format kMaterialFormat = vk::Format::eR8Uint;
constexpr vk::Format kBlendFormat = vk::Format::eR16G16B16A16Sfloat;
constexpr vk::Format kVolumeFormat = vk::Format::eR16G16B16A16Sfloat;
constexpr std::uint32_t kSumsPerVoxel = 8;
constexpr double kMaxWetCells = 1500000.0;
// Vista del sol: rayos por lado y lado del mapa de causticas (kMapSide de
// fluid_caustic.frag).
constexpr std::uint32_t kLightRays = 384;
constexpr std::uint32_t kCausticSide = 768;

// Etapas de fluid_surface.comp.
enum SurfaceStage : std::uint32_t { kBounds = 0, kWindow = 1, kScatter = 2, kSlope = 3, kShape = 4 };

// Lo que agranda la elipse la pasada de mezcla (kGrow de fluid_blend.frag).
constexpr float kBlendGrow = 1.45f;

// Set 0: MISMOS bindings que los shaders fluid_surface*, fluid_volume, fluid_splat...
constexpr std::array<Type, 37> kBindings = {
    Type::eUniformBuffer,         // 0 FluidFrame
    Type::eStorageBuffer,         // 1 posiciones
    Type::eStorageBuffer,         // 2 velocidades
    Type::eStorageBuffer,         // 3 vida, densidad, aire, azar y temperatura
    Type::eStorageBuffer,         // 4 inicio de cada celda
    Type::eStorageBuffer,         // 5 cuantas hay en cada celda
    Type::eStorageBuffer,         // 6 estado de la simulacion
    Type::eStorageBuffer,         // 7 FluidWindow
    Type::eStorageBuffer,         // 8 pendientes
    Type::eStorageBuffer,         // 9 elipses
    Type::eStorageBuffer,         // 10 sumas del volumen
    Type::eStorageImage,          // 11 volumen: sin alisar
    Type::eStorageImage,          // 12 densidad, aire y luz
    Type::eStorageImage,          // 13 absorcion
    Type::eStorageImage,          // 14 color y turbidez
    Type::eStorageImage,          // 15 velocidad e indice de refraccion
    Type::eStorageBuffer,         // 16 rayos de sol
    Type::eCombinedImageSampler,  // 17 volumen: sin alisar
    Type::eCombinedImageSampler,  // 18 densidad, aire y luz
    Type::eCombinedImageSampler,  // 19 absorcion
    Type::eCombinedImageSampler,  // 20 color y turbidez
    Type::eCombinedImageSampler,  // 21 velocidad
    Type::eCombinedImageSampler,  // 22 profundidad de la escena
    Type::eCombinedImageSampler,  // 23 cara de delante
    Type::eCombinedImageSampler,  // 24 de que liquido es
    Type::eCombinedImageSampler,  // 25 normal * peso
    Type::eCombinedImageSampler,  // 26 forma * peso
    Type::eCombinedImageSampler,  // 27 movimiento * peso
    Type::eCombinedImageSampler,  // 28 vista del sol: profundidad
    Type::eCombinedImageSampler,  // 29 vista del sol: normal
    Type::eCombinedImageSampler,  // 30 vista del sol: forma
    Type::eCombinedImageSampler,  // 31 mapa de sombras del sol, sin comparar
    Type::eUniformBuffer,         // 32 sus matrices (GpuShadows)
    Type::eCombinedImageSampler,  // 33 causticas
    Type::eCombinedImageSampler,  // 34 G-buffer: color
    Type::eCombinedImageSampler,  // 35 G-buffer: normal
    Type::eStorageBuffer,         // 36 cuando se mojo cada celda
};

// MISMO orden que fluid_common.glsl.
struct MaterialGpu {
    core::Vec4 absorb_visc;
    core::Vec4 scatter_cohes;
    core::Vec4 emission_vort;
    core::Vec4 params;
    core::Vec4 optics;
};
static_assert(sizeof(MaterialGpu) == 80);

// MISMO orden que FluidFrame (fluid_surface_common.glsl).
struct FrameGpu {
    core::Mat4 view;
    core::Mat4 projection;
    core::Mat4 inverse_projection;
    core::Mat4 inverse_view;
    core::Mat4 view_projection;
    core::Mat4 motion_view_projection;
    core::Mat4 previous_view_projection;
    core::Vec4 viewport;
    core::Vec4 camera;
    core::Vec4 kernel;
    std::int32_t grid[4];
    core::Vec4 domain_min;
    core::Vec4 domain_max;
    core::Vec4 look;
    core::Vec4 sun;
    std::int32_t volume[4];
    core::Vec4 extras;
    core::Vec4 wet;
    MaterialGpu materials[kFluidMaterialCount];
};
static_assert(sizeof(FrameGpu) == 7 * 64 + 11 * 16 + 80 * kFluidMaterialCount);

// MISMO tamano que FluidWindow (fluid_surface_common.glsl); el dibujo y el
// dispatch indirectos estan en estos bytes.
constexpr vk::DeviceSize kWindowBytes = 15 * 16;
constexpr vk::DeviceSize kWindowDraw = 8 * 16;
constexpr vk::DeviceSize kWindowGroups = 9 * 16;
constexpr vk::DeviceSize kWindowDrops = 14 * 16;

struct SplatPush {
    float grow = 1.0f;
    float forward = 0.0f;
    std::uint32_t last = 0;  // ultimo vec4 de las elipses (fluid_drops.vert)
};

MaterialGpu toGpu(const FluidMaterial& m) {
    MaterialGpu g{};
    g.absorb_visc = core::Vec4{m.absorption.x, m.absorption.y, m.absorption.z, std::clamp(m.viscosity, 0.0f, 1.0f)};
    g.scatter_cohes = core::Vec4{m.scatter.x, m.scatter.y, m.scatter.z, std::max(m.cohesion, 0.0f)};
    g.emission_vort = core::Vec4{m.emission.x, m.emission.y, m.emission.z, std::max(m.vorticity, 0.0f)};
    g.params = core::Vec4{m.foam, std::clamp(m.roughness, 0.0f, 1.0f), std::max(m.damping, 0.0f), std::clamp(m.crust, 0.0f, 1.0f)};
    g.optics = core::Vec4{std::clamp(m.ior, 1.0f, 3.0f), std::max(m.turbidity, 0.0f), std::clamp(m.anisotropy, -0.95f, 0.95f),
                          std::max(m.adhesion, 0.0f)};
    return g;
}

void globalBarrier(const vk::raii::CommandBuffer& cmd, vk::PipelineStageFlags2 src_stage, vk::AccessFlags2 src_access,
                   vk::PipelineStageFlags2 dst_stage, vk::AccessFlags2 dst_access) {
    vk::MemoryBarrier2 barrier{};
    barrier.srcStageMask = src_stage;
    barrier.srcAccessMask = src_access;
    barrier.dstStageMask = dst_stage;
    barrier.dstAccessMask = dst_access;
    vk::DependencyInfo dependency{};
    dependency.setMemoryBarriers(barrier);
    compat::pipelineBarrier(cmd, dependency);
}

// Entre etapas de computo (buffers, imagenes y argumentos indirectos).
void computeBarrier(const vk::raii::CommandBuffer& cmd) {
    globalBarrier(cmd, Stage::eComputeShader, Access::eShaderStorageWrite, Stage::eComputeShader | Stage::eDrawIndirect,
                  Access::eShaderStorageRead | Access::eShaderStorageWrite | Access::eShaderSampledRead |
                      Access::eIndirectCommandRead);
}

vk::ImageMemoryBarrier2 imageBarrier(vk::Image image, vk::ImageAspectFlags aspect, Layout from, Layout to,
                                     vk::PipelineStageFlags2 src_stage, vk::AccessFlags2 src_access,
                                     vk::PipelineStageFlags2 dst_stage, vk::AccessFlags2 dst_access) {
    vk::ImageMemoryBarrier2 b{};
    b.srcStageMask = src_stage;
    b.srcAccessMask = src_access;
    b.dstStageMask = dst_stage;
    b.dstAccessMask = dst_access;
    b.oldLayout = from;
    b.newLayout = to;
    b.image = image;
    b.subresourceRange = vk::ImageSubresourceRange{aspect, 0, 1, 0, 1};
    return b;
}

void imageTransition(const vk::raii::CommandBuffer& cmd, const vk::ImageMemoryBarrier2& barrier) {
    vk::DependencyInfo dependency{};
    dependency.setImageMemoryBarriers(barrier);
    compat::pipelineBarrier(cmd, dependency);
}

// Destino de color al empezar a dibujar en el (lo que hubiera no importa).
vk::ImageMemoryBarrier2 toTarget(vk::Image image) {
    return imageBarrier(image, vk::ImageAspectFlagBits::eColor, Layout::eUndefined, Layout::eColorAttachmentOptimal,
                        Stage::eFragmentShader | Stage::eComputeShader, Access::eNone, Stage::eColorAttachmentOutput,
                        Access::eColorAttachmentRead | Access::eColorAttachmentWrite);
}
vk::ImageMemoryBarrier2 toTexture(vk::Image image) {
    return imageBarrier(image, vk::ImageAspectFlagBits::eColor, Layout::eColorAttachmentOptimal, Layout::eShaderReadOnlyOptimal,
                        Stage::eColorAttachmentOutput, Access::eColorAttachmentWrite, Stage::eFragmentShader | Stage::eComputeShader,
                        Access::eShaderSampledRead);
}
vk::ImageMemoryBarrier2 toDepthTarget(vk::Image image) {
    return imageBarrier(image, vk::ImageAspectFlagBits::eDepth, Layout::eUndefined, compat::depthAttachmentLayout(),
                        Stage::eFragmentShader | Stage::eComputeShader | Stage::eLateFragmentTests, Access::eDepthStencilAttachmentWrite,
                        Stage::eEarlyFragmentTests | Stage::eLateFragmentTests,
                        Access::eDepthStencilAttachmentRead | Access::eDepthStencilAttachmentWrite);
}
vk::ImageMemoryBarrier2 toDepthTexture(vk::Image image) {
    return imageBarrier(image, vk::ImageAspectFlagBits::eDepth, compat::depthAttachmentLayout(), compat::depthReadOnlyLayout(),
                        Stage::eEarlyFragmentTests | Stage::eLateFragmentTests, Access::eDepthStencilAttachmentWrite,
                        Stage::eEarlyFragmentTests | Stage::eLateFragmentTests | Stage::eFragmentShader | Stage::eComputeShader,
                        Access::eDepthStencilAttachmentRead | Access::eShaderSampledRead);
}

vk::RenderingAttachmentInfo colorTarget(const VulkanImage& image, vk::ClearColorValue clear = {}) {
    vk::RenderingAttachmentInfo info{};
    info.imageView = *image.view();
    info.imageLayout = Layout::eColorAttachmentOptimal;
    info.loadOp = vk::AttachmentLoadOp::eClear;
    info.storeOp = vk::AttachmentStoreOp::eStore;
    info.clearValue.color = clear;
    return info;
}

void beginPass(const vk::raii::CommandBuffer& cmd, vk::Extent2D extent, std::span<const vk::RenderingAttachmentInfo> colors,
               const vk::RenderingAttachmentInfo* depth) {
    vk::RenderingInfo info{};
    info.renderArea = vk::Rect2D{vk::Offset2D{0, 0}, extent};
    info.layerCount = 1;
    info.colorAttachmentCount = static_cast<std::uint32_t>(colors.size());
    info.pColorAttachments = colors.data();
    info.pDepthAttachment = depth;
    compat::beginRendering(cmd, info);
    cmd.setViewport(0, vk::Viewport{0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height), 0.0f, 1.0f});
    cmd.setScissor(0, vk::Rect2D{vk::Offset2D{0, 0}, extent});
}

}  // namespace

std::array<std::int32_t, 3> FluidSurface::wetSize(const core::Vec3& domain, float spacing, float& cell) {
    const double volume = std::max(domain.x, 0.01f) * static_cast<double>(std::max(domain.y, 0.01f)) * std::max(domain.z, 0.01f);
    cell = std::max(1.25f * spacing, static_cast<float>(std::cbrt(volume / kMaxWetCells)) * 1.02f);
    std::array<std::int32_t, 3> size{};
    for (int a = 0; a < 3; ++a) {
        size[static_cast<std::size_t>(a)] = std::max(static_cast<std::int32_t>(std::ceil((&domain.x)[a] / cell)), 1);
    }
    return size;
}

std::array<std::int32_t, 3> FluidSurface::volumeSize(const core::Vec3& domain, float spacing, std::uint32_t budget, bool& whole) {
    const float d = std::max(spacing, 1.0e-4f);
    std::array<double, 3> wanted{};
    double total = 1.0;
    for (int a = 0; a < 3; ++a) {
        wanted[static_cast<std::size_t>(a)] = std::max(8.0, std::ceil(static_cast<double>((&domain.x)[a] / d)) + 3.0);
        total *= wanted[static_cast<std::size_t>(a)];
    }
    const double limit = std::max(budget, 4096u);
    whole = total <= limit && *std::max_element(wanted.begin(), wanted.end()) <= 512.0;
    std::array<std::int32_t, 3> size{};
    // Al recortar un lado al minimo o al maximo, los otros se reparten lo que queda.
    for (int pass = 0; pass < 6 && !whole; ++pass) {
        const double shrink = std::cbrt(limit / total);
        total = 1.0;
        for (double& w : wanted) {
            w = std::clamp(w * shrink, 8.0, 512.0);
            total *= w;
        }
        if (total <= limit * 1.02) break;
    }
    for (std::size_t a = 0; a < 3; ++a) size[a] = static_cast<std::int32_t>(wanted[a]);
    return size;
}

// -----------------------------------------------------------------------------
// Creacion
// -----------------------------------------------------------------------------

void FluidSurface::create(const VulkanDevice& device, const vk::raii::DescriptorSetLayout& scene_layout,
                          vk::Format color_format, vk::Format velocity_format, std::uint32_t frames_in_flight) {
    destroy();
    device_ = &device;
    frames_ = frames_in_flight;

    const vk::ShaderStageFlags all = vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment |
                                     vk::ShaderStageFlagBits::eCompute;
    std::array<vk::DescriptorSetLayoutBinding, kBindings.size()> bindings{};
    std::uint32_t uniforms = 0, storages = 0, images = 0, textures = 0;
    for (std::uint32_t i = 0; i < kBindings.size(); ++i) {
        bindings[i] = vk::DescriptorSetLayoutBinding{i, kBindings[i], 1, all};
        uniforms += kBindings[i] == Type::eUniformBuffer ? 1u : 0u;
        storages += kBindings[i] == Type::eStorageBuffer ? 1u : 0u;
        images += kBindings[i] == Type::eStorageImage ? 1u : 0u;
        textures += kBindings[i] == Type::eCombinedImageSampler ? 1u : 0u;
    }
    vk::DescriptorSetLayoutCreateInfo set_info{};
    set_info.setBindings(bindings);
    set_layout_ = vk::raii::DescriptorSetLayout(device.handle(), set_info);
    const std::array<vk::DescriptorPoolSize, 4> sizes = {{
        {Type::eUniformBuffer, uniforms * frames_},
        {Type::eStorageBuffer, storages * frames_},
        {Type::eStorageImage, images * frames_},
        {Type::eCombinedImageSampler, textures * frames_},
    }};
    vk::DescriptorPoolCreateInfo pool_info{};
    pool_info.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet;
    pool_info.maxSets = frames_;
    pool_info.setPoolSizes(sizes);
    pool_ = vk::raii::DescriptorPool(device.handle(), pool_info);
    const std::vector<vk::DescriptorSetLayout> layouts(frames_, *set_layout_);
    vk::DescriptorSetAllocateInfo alloc{};
    alloc.descriptorPool = *pool_;
    alloc.setSetLayouts(layouts);
    sets_ = vk::raii::DescriptorSets(device.handle(), alloc);

    vk::SamplerCreateInfo sampler{};
    sampler.magFilter = vk::Filter::eLinear;
    sampler.minFilter = vk::Filter::eLinear;
    sampler.mipmapMode = vk::SamplerMipmapMode::eNearest;
    // Fuera del volumen no hay liquido.
    sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = vk::SamplerAddressMode::eClampToBorder;
    sampler.borderColor = vk::BorderColor::eFloatTransparentBlack;
    volume_sampler_ = vk::raii::Sampler(device.handle(), sampler);
    sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = vk::SamplerAddressMode::eClampToEdge;
    linear_sampler_ = vk::raii::Sampler(device.handle(), sampler);
    sampler.magFilter = sampler.minFilter = vk::Filter::eNearest;
    point_sampler_ = vk::raii::Sampler(device.handle(), sampler);

    params_.resize(frames_);
    for (VulkanBuffer& b : params_) {
        b.create(device, sizeof(FrameGpu), vk::BufferUsageFlagBits::eUniformBuffer,
                 vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent, "Liquidos: frame");
    }
    window_.create(device, kWindowBytes,
                   vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eIndirectBuffer | vk::BufferUsageFlagBits::eTransferDst,
                   vk::MemoryPropertyFlagBits::eDeviceLocal, "Liquidos: ventana");
    rays_.create(device, static_cast<vk::DeviceSize>(kLightRays) * kLightRays * 2 * sizeof(core::Vec4),
                 vk::BufferUsageFlagBits::eStorageBuffer, vk::MemoryPropertyFlagBits::eDeviceLocal, "Liquidos: rayos de sol");
    const vk::ImageUsageFlags target = vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled;
    const vk::Extent2D light_extent{kLightRays, kLightRays};
    light_depth_.create(device, light_extent, kFrontFormat,
                        vk::ImageUsageFlagBits::eDepthStencilAttachment | vk::ImageUsageFlagBits::eSampled,
                        vk::ImageAspectFlagBits::eDepth, 1, vk::Format::eUndefined, "Liquidos: vista del sol");
    light_front_[0].create(device, light_extent, kBlendFormat, target, vk::ImageAspectFlagBits::eColor, 1, vk::Format::eUndefined,
                           "Liquidos: vista del sol, normal");
    light_front_[1].create(device, light_extent, kBlendFormat, target, vk::ImageAspectFlagBits::eColor, 1, vk::Format::eUndefined,
                           "Liquidos: vista del sol, forma");
    caustics_.create(device, vk::Extent2D{kCausticSide, kCausticSide}, kBlendFormat, target, vk::ImageAspectFlagBits::eColor, 1,
                     vk::Format::eUndefined, "Liquidos: causticas");
    bound_.assign(frames_, Bound{});
    createPipelines(scene_layout, color_format, velocity_format);
}

void FluidSurface::destroy() {
    sets_.clear();
    for (VulkanBuffer& b : params_) b.destroy();
    params_.clear();
    window_.destroy();
    slopes_.destroy();
    shapes_.destroy();
    sums_.destroy();
    wet_.destroy();
    rays_.destroy();
    for (Volume& v : volumes_) v.reset();
    light_depth_.destroy();
    for (VulkanImage& i : light_front_) i.destroy();
    caustics_.destroy();
    front_.destroy();
    material_.destroy();
    for (VulkanImage& b : blend_) b.destroy();
    surface_pipeline_ = nullptr;
    volume_pipeline_ = nullptr;
    light_pipeline_ = nullptr;
    light_front_pipeline_ = nullptr;
    caustic_pipeline_ = nullptr;
    light_scene_pipeline_ = nullptr;
    wet_pipeline_ = nullptr;
    scene_depth_pipeline_ = nullptr;
    front_pipeline_ = nullptr;
    front_drops_pipeline_ = nullptr;
    blend_drops_pipeline_ = nullptr;
    blend_pipeline_ = nullptr;
    shade_pipeline_ = nullptr;
    compute_layout_ = nullptr;
    splat_layout_ = nullptr;
    scene_layout_ = nullptr;
    shade_layout_ = nullptr;
    volume_sampler_ = nullptr;
    point_sampler_ = nullptr;
    linear_sampler_ = nullptr;
    bound_.clear();
    version_ = 1;
    pool_ = nullptr;
    set_layout_ = nullptr;
    particles_ = FluidParticleBuffers{};
    volume_size_ = {0, 0, 0};
    wet_size_ = {0, 0, 0};
    volumes_fresh_ = false;
    wet_fresh_ = false;
    capacity_ = 0;
    extent_ = vk::Extent2D{};
    targets_ready_ = false;
    memory_bytes_ = 0;
    device_ = nullptr;
}

void FluidSurface::createPipelines(const vk::raii::DescriptorSetLayout& scene_layout, vk::Format color_format,
                                   vk::Format velocity_format) {
    const VulkanDevice& device = *device_;
    {
        const vk::PushConstantRange push{vk::ShaderStageFlagBits::eCompute, 0, sizeof(std::uint32_t)};
        vk::PipelineLayoutCreateInfo info{};
        info.setSetLayouts(*set_layout_);
        info.setPushConstantRanges(push);
        compute_layout_ = vk::raii::PipelineLayout(device.handle(), info);
    }
    {
        const vk::PushConstantRange push{vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment, 0, sizeof(SplatPush)};
        vk::PipelineLayoutCreateInfo info{};
        info.setSetLayouts(*set_layout_);
        info.setPushConstantRanges(push);
        splat_layout_ = vk::raii::PipelineLayout(device.handle(), info);
    }
    {
        const std::array<vk::DescriptorSetLayout, 2> layouts = {*set_layout_, *scene_layout};
        vk::PipelineLayoutCreateInfo info{};
        info.setSetLayouts(layouts);
        scene_layout_ = vk::raii::PipelineLayout(device.handle(), info);
    }
    const vk::raii::DescriptorSetLayout fog_layout = TransparentFog::createSetLayout(device);
    {
        const std::array<vk::DescriptorSetLayout, 3> layouts = {*set_layout_, *scene_layout, *fog_layout};
        vk::PipelineLayoutCreateInfo info{};
        info.setSetLayouts(layouts);
        shade_layout_ = vk::raii::PipelineLayout(device.handle(), info);
    }
    const auto compute = [&](const char* name) {
        const vk::raii::ShaderModule module = shaders::loadModule(device, name);
        vk::ComputePipelineCreateInfo info{};
        info.stage = vk::PipelineShaderStageCreateInfo{{}, vk::ShaderStageFlagBits::eCompute, *module, "main"};
        info.layout = *compute_layout_;
        return compat::makeComputePipeline(device, info);
    };
    PipelineBatch::into(surface_pipeline_, [&] { return compute("fluid_surface.comp.spv"); });
    PipelineBatch::into(volume_pipeline_, [&] { return compute("fluid_volume.comp.spv"); });
    PipelineBatch::into(light_pipeline_, [&] { return compute("fluid_light.comp.spv"); });

    struct Options {
        const char* vertex;
        const char* fragment;
        vk::PipelineLayout layout;
        std::vector<vk::Format> colors;
        vk::Format depth = vk::Format::eUndefined;
        bool depth_write = false;
        vk::CompareOp compare = vk::CompareOp::eAlways;
        enum class Blend { None, Add, Multiply } blend = Blend::None;
        std::vector<vk::ColorComponentFlags> masks{};  // vacio = todo
    };
    using Blend = Options::Blend;
    const auto graphics = [&](const Options& o) {
        const vk::raii::ShaderModule vertex = shaders::loadModule(device, o.vertex);
        const vk::raii::ShaderModule fragment = shaders::loadModule(device, o.fragment);
        const std::array<vk::PipelineShaderStageCreateInfo, 2> stages = {{
            {{}, vk::ShaderStageFlagBits::eVertex, *vertex, "main"},
            {{}, vk::ShaderStageFlagBits::eFragment, *fragment, "main"},
        }};
        const vk::PipelineVertexInputStateCreateInfo vertex_input{};
        vk::PipelineInputAssemblyStateCreateInfo input_assembly{};
        input_assembly.topology = vk::PrimitiveTopology::eTriangleList;
        vk::PipelineViewportStateCreateInfo viewport{};
        viewport.viewportCount = 1;
        viewport.scissorCount = 1;
        vk::PipelineRasterizationStateCreateInfo raster{};
        raster.polygonMode = vk::PolygonMode::eFill;
        raster.cullMode = vk::CullModeFlagBits::eNone;
        raster.lineWidth = 1.0f;
        vk::PipelineMultisampleStateCreateInfo multisample{};
        multisample.rasterizationSamples = vk::SampleCountFlagBits::e1;
        vk::PipelineDepthStencilStateCreateInfo depth{};
        depth.depthTestEnable = o.depth != vk::Format::eUndefined ? VK_TRUE : VK_FALSE;
        depth.depthWriteEnable = o.depth_write ? VK_TRUE : VK_FALSE;
        depth.depthCompareOp = o.compare;
        std::vector<vk::PipelineColorBlendAttachmentState> attachments(o.colors.size());
        for (std::size_t i = 0; i < attachments.size(); ++i) {
            vk::PipelineColorBlendAttachmentState& a = attachments[i];
            a.colorWriteMask = i < o.masks.size() ? o.masks[i]
                                                  : vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                                                        vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA;
            if (o.blend == Blend::None) continue;
            const bool add = o.blend == Blend::Add;
            a.blendEnable = VK_TRUE;
            a.srcColorBlendFactor = add ? vk::BlendFactor::eOne : vk::BlendFactor::eDstColor;
            a.dstColorBlendFactor = add ? vk::BlendFactor::eOne : vk::BlendFactor::eZero;
            a.srcAlphaBlendFactor = add ? vk::BlendFactor::eOne : vk::BlendFactor::eZero;
            a.dstAlphaBlendFactor = vk::BlendFactor::eOne;
            a.colorBlendOp = a.alphaBlendOp = vk::BlendOp::eAdd;
        }
        vk::PipelineColorBlendStateCreateInfo blend{};
        blend.setAttachments(attachments);
        const std::array<vk::DynamicState, 2> dynamic_states = {vk::DynamicState::eViewport, vk::DynamicState::eScissor};
        vk::PipelineDynamicStateCreateInfo dynamic{};
        dynamic.setDynamicStates(dynamic_states);
        vk::PipelineRenderingCreateInfo rendering{};
        rendering.setColorAttachmentFormats(o.colors);
        rendering.depthAttachmentFormat = o.depth;
        vk::GraphicsPipelineCreateInfo info{};
        info.pNext = &rendering;
        info.setStages(stages);
        info.pVertexInputState = &vertex_input;
        info.pInputAssemblyState = &input_assembly;
        info.pViewportState = &viewport;
        info.pRasterizationState = &raster;
        info.pMultisampleState = &multisample;
        info.pDepthStencilState = &depth;
        info.pColorBlendState = &blend;
        info.pDynamicState = &dynamic;
        info.layout = o.layout;
        return compat::makeGraphicsPipeline(device, info);
    };
    PipelineBatch::into(scene_depth_pipeline_, [&] {
        return graphics({.vertex = "fluid_fullscreen.vert.spv",
                         .fragment = "fluid_scene_depth.frag.spv",
                         .layout = *splat_layout_,
                         .colors = {kMaterialFormat},
                         .depth = kFrontFormat,
                         .depth_write = true,
                         .masks = {vk::ColorComponentFlags{}}});
    });
    PipelineBatch::into(front_pipeline_, [&] {
        return graphics({.vertex = "fluid_splat.vert.spv",
                         .fragment = "fluid_front.frag.spv",
                         .layout = *splat_layout_,
                         .colors = {kMaterialFormat},
                         .depth = kFrontFormat,
                         .depth_write = true,
                         .compare = vk::CompareOp::eLess});
    });
    PipelineBatch::into(front_drops_pipeline_, [&] {
        return graphics({.vertex = "fluid_drops.vert.spv",
                         .fragment = "fluid_front.frag.spv",
                         .layout = *splat_layout_,
                         .colors = {kMaterialFormat},
                         .depth = kFrontFormat,
                         .depth_write = true,
                         .compare = vk::CompareOp::eLess});
    });
    PipelineBatch::into(blend_drops_pipeline_, [&] {
        return graphics({.vertex = "fluid_drops.vert.spv",
                         .fragment = "fluid_blend.frag.spv",
                         .layout = *splat_layout_,
                         .colors = {kBlendFormat, kBlendFormat, kBlendFormat},
                         .depth = kFrontFormat,
                         .compare = vk::CompareOp::eLessOrEqual,
                         .blend = Blend::Add});
    });
    PipelineBatch::into(blend_pipeline_, [&] {
        return graphics({.vertex = "fluid_splat.vert.spv",
                         .fragment = "fluid_blend.frag.spv",
                         .layout = *splat_layout_,
                         .colors = {kBlendFormat, kBlendFormat, kBlendFormat},
                         .depth = kFrontFormat,
                         .compare = vk::CompareOp::eLessOrEqual,
                         .blend = Blend::Add});
    });
    PipelineBatch::into(light_front_pipeline_, [&] {
        return graphics({.vertex = "fluid_light_splat.vert.spv",
                         .fragment = "fluid_light_front.frag.spv",
                         .layout = *splat_layout_,
                         .colors = {kBlendFormat, kBlendFormat},
                         .depth = kFrontFormat,
                         .depth_write = true,
                         .compare = vk::CompareOp::eLess});
    });
    PipelineBatch::into(caustic_pipeline_, [&] {
        return graphics({.vertex = "fluid_caustic.vert.spv",
                         .fragment = "fluid_caustic.frag.spv",
                         .layout = *splat_layout_,
                         .colors = {kBlendFormat},
                         .blend = Blend::Add});
    });
    // Multiplican lo que hay: la imagen HDR; y en el G-buffer, el color y la
    // rugosidad (b de la normal).
    const vk::ColorComponentFlags rgb =
        vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG | vk::ColorComponentFlagBits::eB;
    PipelineBatch::into(light_scene_pipeline_, [&] {
        return graphics({.vertex = "fluid_fullscreen.vert.spv",
                         .fragment = "fluid_light_scene.frag.spv",
                         .layout = *scene_layout_,
                         .colors = {color_format},
                         .blend = Blend::Multiply,
                         .masks = {rgb}});
    });
    PipelineBatch::into(wet_pipeline_, [&] {
        return graphics({.vertex = "fluid_fullscreen.vert.spv",
                         .fragment = "fluid_wet.frag.spv",
                         .layout = *scene_layout_,
                         .colors = {GBuffer::kAlbedoFormat, GBuffer::kNormalFormat},
                         .blend = Blend::Multiply,
                         .masks = {rgb, vk::ColorComponentFlagBits::eB}});
    });
    PipelineBatch::into(shade_pipeline_, [&] {
        return graphics({.vertex = "fluid_fullscreen.vert.spv",
                         .fragment = "fluid_surface.frag.spv",
                         .layout = *shade_layout_,
                         .colors = {color_format, velocity_format}});
    });
}

// -----------------------------------------------------------------------------
// Memoria
// -----------------------------------------------------------------------------

void FluidSurface::updateMemory() {
    const auto cells = [](const std::array<std::int32_t, 3>& n) {
        return static_cast<vk::DeviceSize>(n[0]) * static_cast<vk::DeviceSize>(n[1]) * static_cast<vk::DeviceSize>(n[2]);
    };
    memory_bytes_ = cells(volume_size_) * (kSumsPerVoxel * sizeof(std::uint32_t) + kVolumes * 8) +
                    cells(wet_size_) * sizeof(std::uint32_t) + 6 * sizeof(core::Vec4) * static_cast<vk::DeviceSize>(capacity_) +
                    static_cast<vk::DeviceSize>(kLightRays) * kLightRays * (2 * sizeof(core::Vec4) + 20) +
                    static_cast<vk::DeviceSize>(kCausticSide) * kCausticSide * 8 +
                    static_cast<vk::DeviceSize>(extent_.width) * extent_.height * (4 + 1 + 3 * 8);
}

void FluidSurface::setParticles(const FluidParticleBuffers& buffers) {
    if (device_ == nullptr || buffers == particles_) return;
    particles_ = buffers;
    ++version_;
    if (buffers.capacity == capacity_) return;
    device_->waitIdle();
    capacity_ = buffers.capacity;
    const vk::DeviceSize vec4s = sizeof(core::Vec4) * static_cast<vk::DeviceSize>(std::max(capacity_, 1u));
    slopes_.create(*device_, vec4s, vk::BufferUsageFlagBits::eStorageBuffer, vk::MemoryPropertyFlagBits::eDeviceLocal,
                   "Liquidos: pendientes");
    shapes_.create(*device_, 5 * vec4s, vk::BufferUsageFlagBits::eStorageBuffer, vk::MemoryPropertyFlagBits::eDeviceLocal,
                   "Liquidos: elipses");
    updateMemory();
}

void FluidSurface::createVolume(Volume& volume, vk::Extent3D size, vk::Format format, const char* name) const {
    volume.reset();
    vk::ImageCreateInfo info{};
    info.imageType = vk::ImageType::e3D;
    info.format = format;
    info.extent = size;
    info.mipLevels = 1;
    info.arrayLayers = 1;
    info.samples = vk::SampleCountFlagBits::e1;
    info.tiling = vk::ImageTiling::eOptimal;
    info.usage = vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst;
    volume.image = vk::raii::Image(device_->handle(), info);
    const vk::MemoryRequirements requirements = volume.image.getMemoryRequirements();
    vk::MemoryAllocateInfo alloc{};
    alloc.allocationSize = requirements.size;
    alloc.memoryTypeIndex = device_->findMemoryType(requirements.memoryTypeBits, vk::MemoryPropertyFlagBits::eDeviceLocal);
    volume.memory = vk::raii::DeviceMemory(device_->handle(), alloc);
    volume.image.bindMemory(*volume.memory, 0);
    vk::ImageViewCreateInfo view{};
    view.image = *volume.image;
    view.viewType = vk::ImageViewType::e3D;
    view.format = format;
    view.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
    volume.view = vk::raii::ImageView(device_->handle(), view);
    device_->setObjectName(*volume.image, name);
}

void FluidSurface::ensureVolumes(const Frame& data) {
    const core::Vec3 domain = data.sim->domain_max - data.sim->domain_min;
    spacing_ = 2.0f * data.sim->particle_radius;
    float cell = 1.0f;
    const std::array<std::int32_t, 3> wet = wetSize(domain, spacing_, cell);
    if (wet != wet_size_ || cell != wet_cell_) {
        device_->waitIdle();
        wet_size_ = wet;
        wet_cell_ = cell;
        wet_.create(*device_,
                    static_cast<vk::DeviceSize>(wet[0]) * static_cast<vk::DeviceSize>(wet[1]) *
                        static_cast<vk::DeviceSize>(wet[2]) * sizeof(std::uint32_t),
                    vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eTransferDst,
                    vk::MemoryPropertyFlagBits::eDeviceLocal, "Liquidos: lo mojado");
        wet_fresh_ = true;
        ++version_;
        updateMemory();
    }
    bool whole = false;
    const std::array<std::int32_t, 3> size = volumeSize(domain, spacing_, data.look->volume_voxels, whole);
    if (size == volume_size_ && whole == volume_whole_) return;
    device_->waitIdle();
    volume_size_ = size;
    volume_whole_ = whole;
    const vk::Extent3D extent{static_cast<std::uint32_t>(size[0]), static_cast<std::uint32_t>(size[1]),
                              static_cast<std::uint32_t>(size[2])};
    static constexpr std::array<const char*, kVolumes> kNames = {"Liquidos: volumen sin alisar", "Liquidos: volumen",
                                                                 "Liquidos: absorcion", "Liquidos: color", "Liquidos: velocidad"};
    for (std::size_t i = 0; i < kVolumes; ++i) createVolume(volumes_[i], extent, kVolumeFormat, kNames[i]);
    sums_.create(*device_,
                 static_cast<vk::DeviceSize>(extent.width) * extent.height * extent.depth * kSumsPerVoxel * sizeof(std::uint32_t),
                 vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eTransferDst,
                 vk::MemoryPropertyFlagBits::eDeviceLocal, "Liquidos: sumas del volumen");
    volumes_fresh_ = true;
    ++version_;
    updateMemory();
}

void FluidSurface::ensureTargets(vk::Extent2D extent) {
    if (targets_ready_ && extent == extent_) return;
    device_->waitIdle();
    extent_ = extent;
    front_.create(*device_, extent, kFrontFormat,
                  vk::ImageUsageFlagBits::eDepthStencilAttachment | vk::ImageUsageFlagBits::eSampled,
                  vk::ImageAspectFlagBits::eDepth, 1, vk::Format::eUndefined, "Liquidos: cara de delante");
    const vk::ImageUsageFlags target = vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled;
    material_.create(*device_, extent, kMaterialFormat, target, vk::ImageAspectFlagBits::eColor, 1, vk::Format::eUndefined,
                     "Liquidos: material");
    static constexpr std::array<const char*, 3> kNames = {"Liquidos: normal", "Liquidos: forma", "Liquidos: movimiento"};
    for (std::size_t i = 0; i < blend_.size(); ++i) {
        blend_[i].create(*device_, extent, kBlendFormat, target, vk::ImageAspectFlagBits::eColor, 1, vk::Format::eUndefined, kNames[i]);
    }
    targets_ready_ = true;
    ++version_;
    updateMemory();
}

void FluidSurface::writeSet(std::uint32_t frame, const FluidView& view) {
    Bound& bound = bound_[frame];
    if (bound.version == version_ && bound.scene == view.scene) return;
    bound = Bound{view.scene, version_};
    std::vector<vk::WriteDescriptorSet> writes;
    std::array<vk::DescriptorBufferInfo, kBindings.size()> buffers{};
    std::array<vk::DescriptorImageInfo, kBindings.size()> images{};
    writes.reserve(kBindings.size());
    const auto add = [&](std::uint32_t binding) -> vk::WriteDescriptorSet& {
        vk::WriteDescriptorSet w{};
        w.dstSet = *sets_[frame];
        w.dstBinding = binding;
        w.descriptorCount = 1;
        w.descriptorType = kBindings[binding];
        return writes.emplace_back(w);
    };
    const auto buffer = [&](std::uint32_t binding, vk::Buffer handle, vk::DeviceSize size = VK_WHOLE_SIZE) {
        if (!handle) return;
        buffers[binding] = vk::DescriptorBufferInfo{handle, 0, size};
        add(binding).pBufferInfo = &buffers[binding];
    };
    const auto image = [&](std::uint32_t binding, vk::Sampler sampler, vk::ImageView handle, Layout layout) {
        if (!handle) return;
        images[binding] = vk::DescriptorImageInfo{sampler, handle, layout};
        add(binding).pImageInfo = &images[binding];
    };
    buffer(0, *params_[frame].handle(), sizeof(FrameGpu));
    buffer(1, particles_.positions);
    buffer(2, particles_.velocities);
    buffer(3, particles_.infos);
    buffer(4, particles_.cell_start);
    buffer(5, particles_.cell_count);
    buffer(6, particles_.state);
    buffer(7, *window_.handle());
    buffer(8, *slopes_.handle());
    buffer(9, *shapes_.handle());
    buffer(10, *sums_.handle());
    for (std::uint32_t i = 0; i < kVolumes; ++i) {
        image(11 + i, nullptr, *volumes_[i].view, Layout::eGeneral);
        image(17 + i, *volume_sampler_, *volumes_[i].view, Layout::eGeneral);
    }
    buffer(16, *rays_.handle());
    image(22, *point_sampler_, view.scene.depth, compat::depthReadOnlyLayout());
    image(23, *point_sampler_, *front_.view(), compat::depthReadOnlyLayout());
    image(24, *point_sampler_, *material_.view(), Layout::eShaderReadOnlyOptimal);
    for (std::uint32_t i = 0; i < 3; ++i) image(25 + i, *point_sampler_, *blend_[i].view(), Layout::eShaderReadOnlyOptimal);
    image(28, *point_sampler_, *light_depth_.view(), compat::depthReadOnlyLayout());
    image(29, *point_sampler_, *light_front_[0].view(), Layout::eShaderReadOnlyOptimal);
    image(30, *point_sampler_, *light_front_[1].view(), Layout::eShaderReadOnlyOptimal);
    image(31, view.scene.shadow_sampler, view.scene.shadow_map, compat::depthReadOnlyLayout());
    buffer(32, view.scene.shadow_matrices, view.scene.shadow_matrices_size);
    image(33, *linear_sampler_, *caustics_.view(), Layout::eShaderReadOnlyOptimal);
    image(34, *point_sampler_, view.scene.albedo, Layout::eShaderReadOnlyOptimal);
    image(35, *point_sampler_, view.scene.normal, Layout::eShaderReadOnlyOptimal);
    buffer(36, *wet_.handle());
    device_->handle().updateDescriptorSets(writes, nullptr);
}

void FluidSurface::writeFrame(std::uint32_t frame, const Frame& data, const FluidView& view) {
    const FluidSimSettings& sim = *data.sim;
    const FluidRenderSettings& look = *data.look;
    FrameGpu g{};
    g.view = view.view;
    g.projection = view.projection;
    g.inverse_projection = core::inverse(view.projection);
    g.inverse_view = core::inverse(view.view);
    g.view_projection = view.projection * view.view;
    g.motion_view_projection = view.motion_view_projection;
    g.previous_view_projection = view.previous_view_projection;
    const auto w = static_cast<float>(view.extent.width);
    const auto height = static_cast<float>(view.extent.height);
    g.viewport = core::Vec4{w, height, 1.0f / w, 1.0f / height};
    g.camera = core::Vec4{g.inverse_view.m[3][0], g.inverse_view.m[3][1], g.inverse_view.m[3][2], data.time};
    const float h = 4.0f * sim.particle_radius;
    g.kernel = core::Vec4{h, sim.particle_radius, 2.0f * sim.particle_radius, 1.0f / h};
    for (std::size_t a = 0; a < 3; ++a) g.grid[a] = data.grid[a];
    g.domain_min = core::Vec4{sim.domain_min.x, sim.domain_min.y, sim.domain_min.z, sim.solid_walls ? 1.0f : 0.0f};
    g.domain_max = core::Vec4{sim.domain_max.x, sim.domain_max.y, sim.domain_max.z, std::max(data.ahead, 0.0f)};
    g.look = core::Vec4{std::clamp(look.render_radius, 0.5f, 3.0f) / 1.3f, std::clamp(look.smoothing, 0.0f, 3.0f),
                        std::max(look.thickness, 0.0f), std::max(look.refraction, 0.0f)};
    g.sun = core::Vec4{data.toward_sun.x, data.toward_sun.y, data.toward_sun.z, std::max(data.motion_seconds, 0.0f)};
    for (std::size_t a = 0; a < 3; ++a) g.volume[a] = volume_size_[a];
    const std::uint32_t used = data.used_materials & ((1u << kFluidMaterialCount) - 1u);
    const bool mixed = (used & (used - 1u)) != 0u;
    g.volume[3] = (volume_whole_ ? 1 : 0) | (mixed ? 2 : 0);
    g.extras = core::Vec4{std::max(look.foam, 0.0f), sun_lit_ ? std::clamp(look.caustics, 0.0f, 1.0f) : 0.0f,
                          std::max(look.wetness, 0.1f), used != 0u ? static_cast<float>(std::countr_zero(used)) : 0.0f};
    g.wet = core::Vec4{static_cast<float>(wet_size_[0]), static_cast<float>(wet_size_[1]), static_cast<float>(wet_size_[2]), wet_cell_};
    for (std::uint32_t m = 0; m < kFluidMaterialCount; ++m) g.materials[m] = toGpu((*data.materials)[m]);
    params_[frame].write(&g, sizeof(g));
}

// -----------------------------------------------------------------------------
// Grabacion
// -----------------------------------------------------------------------------

void FluidSurface::begin(std::uint32_t frame, const Frame& data, const FluidView& view) {
    if (!ready() || !particles_.positions || view.extent.width == 0 || view.extent.height == 0) return;
    ensureVolumes(data);
    ensureTargets(view.extent);
    sun_lit_ = view.sun && view.scene.shadow_map && view.scene.shadow_matrices && data.look->caustics > 0.0f;
    writeSet(frame, view);
    writeFrame(frame, data, view);
}

void FluidSurface::recordBuild(const vk::raii::CommandBuffer& cmd, std::uint32_t frame) {
    if (!ready() || !particles_.positions || volume_size_[0] == 0) return;
    if (volumes_fresh_) {
        volumes_fresh_ = false;
        std::vector<vk::ImageMemoryBarrier2> barriers;
        for (const Volume& v : volumes_) {
            barriers.push_back(imageBarrier(*v.image, vk::ImageAspectFlagBits::eColor, Layout::eUndefined, Layout::eGeneral,
                                            Stage::eNone, Access::eNone, Stage::eClear, Access::eTransferWrite));
        }
        compat::pipelineBarrier(cmd, vk::DependencyInfo{}.setImageMemoryBarriers(barriers));
        const vk::ImageSubresourceRange range{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
        for (const Volume& v : volumes_) {
            cmd.clearColorImage(*v.image, Layout::eGeneral, vk::ClearColorValue{std::array<float, 4>{0.0f, 0.0f, 0.0f, 0.0f}}, range);
        }
        cmd.fillBuffer(*sums_.handle(), 0, VK_WHOLE_SIZE, 0u);
        cmd.fillBuffer(*window_.handle(), 0, 6 * 16, 0u);
        // (La caja en mm empieza vacia: minimo enorme, maximo muy negativo.)
        cmd.fillBuffer(*window_.handle(), 6 * 16, 16, 0x7FFFFFFFu);
        cmd.fillBuffer(*window_.handle(), 7 * 16, 16, 0x80000001u);
        cmd.fillBuffer(*window_.handle(), 8 * 16, VK_WHOLE_SIZE, 0u);
    }
    if (wet_fresh_) {
        wet_fresh_ = false;
        globalBarrier(cmd, Stage::eComputeShader | Stage::eFragmentShader, Access::eShaderStorageWrite, Stage::eTransfer,
                      Access::eTransferWrite);
        cmd.fillBuffer(*wet_.handle(), 0, VK_WHOLE_SIZE, 0u);
    }

    // Lo que leyo el frame anterior (dibujo, sombreado) antes de rehacerlo, y
    // las particulas recien simuladas antes de leerlas.
    globalBarrier(cmd,
                  Stage::eComputeShader | Stage::eVertexShader | Stage::eFragmentShader | Stage::eDrawIndirect | Stage::eClear |
                      Stage::eTransfer,
                  Access::eShaderStorageWrite | Access::eTransferWrite, Stage::eComputeShader | Stage::eDrawIndirect,
                  Access::eShaderStorageRead | Access::eShaderStorageWrite | Access::eShaderSampledRead |
                      Access::eIndirectCommandRead);
    const auto surface = [&](std::uint32_t stage, bool per_particle) {
        cmd.pushConstants<std::uint32_t>(*compute_layout_, vk::ShaderStageFlagBits::eCompute, 0, stage);
        if (per_particle) {
            cmd.dispatchIndirect(particles_.state, 0);
        } else {
            cmd.dispatch(1, 1, 1);
        }
        computeBarrier(cmd);
    };
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *compute_layout_, 0, *sets_[frame], nullptr);
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *surface_pipeline_);
    surface(kBounds, true);
    surface(kWindow, false);
    surface(kScatter, true);
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *volume_pipeline_);
    for (std::uint32_t stage = 0; stage < 2; ++stage) {
        cmd.pushConstants<std::uint32_t>(*compute_layout_, vk::ShaderStageFlagBits::eCompute, 0, stage);
        cmd.dispatchIndirect(*window_.handle(), kWindowGroups);
        computeBarrier(cmd);
    }
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *surface_pipeline_);
    surface(kSlope, true);
    surface(kShape, true);
    // Para dibujar y sombrear.
    globalBarrier(cmd, Stage::eComputeShader, Access::eShaderStorageWrite,
                  Stage::eVertexShader | Stage::eFragmentShader | Stage::eDrawIndirect,
                  Access::eShaderStorageRead | Access::eShaderSampledRead | Access::eIndirectCommandRead);
}

void FluidSurface::recordWet(const vk::raii::CommandBuffer& cmd, std::uint32_t frame, vk::DescriptorSet scene_set) const {
    if (!drawable() || wet_fresh_) return;
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *wet_pipeline_);
    const std::array<vk::DescriptorSet, 2> sets = {*sets_[frame], scene_set};
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *scene_layout_, 0, sets, nullptr);
    cmd.draw(3, 1, 0, 0);
}

void FluidSurface::recordLight(const vk::raii::CommandBuffer& cmd, std::uint32_t frame) {
    if (!drawable()) return;
    if (!sun_lit_) {
        // (Sin sol el mapa no se lee con peso, pero tiene que ser una textura.)
        imageTransition(cmd, imageBarrier(*caustics_.handle(), vk::ImageAspectFlagBits::eColor, Layout::eUndefined,
                                          Layout::eShaderReadOnlyOptimal, Stage::eFragmentShader, Access::eNone,
                                          Stage::eFragmentShader, Access::eShaderSampledRead));
        return;
    }
    const vk::ShaderStageFlags push_stages = vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment;
    // --- Por donde entra el sol ---
    {
        const std::array<vk::ImageMemoryBarrier2, 3> barriers = {toDepthTarget(*light_depth_.handle()),
                                                                 toTarget(*light_front_[0].handle()),
                                                                 toTarget(*light_front_[1].handle())};
        compat::pipelineBarrier(cmd, vk::DependencyInfo{}.setImageMemoryBarriers(barriers));
        vk::RenderingAttachmentInfo depth{};
        depth.imageView = *light_depth_.view();
        depth.imageLayout = compat::depthAttachmentLayout();
        depth.loadOp = vk::AttachmentLoadOp::eClear;
        depth.storeOp = vk::AttachmentStoreOp::eStore;
        depth.clearValue.depthStencil = vk::ClearDepthStencilValue{1.0f, 0};
        const std::array<vk::RenderingAttachmentInfo, 2> colors = {colorTarget(light_front_[0]), colorTarget(light_front_[1])};
        beginPass(cmd, vk::Extent2D{kLightRays, kLightRays}, colors, &depth);
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *splat_layout_, 0, *sets_[frame], nullptr);
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *light_front_pipeline_);
        cmd.drawIndirect(*window_.handle(), kWindowDraw, 1, 16);
        compat::endRendering(cmd);
        const std::array<vk::ImageMemoryBarrier2, 3> read = {toDepthTexture(*light_depth_.handle()),
                                                             toTexture(*light_front_[0].handle()),
                                                             toTexture(*light_front_[1].handle())};
        compat::pipelineBarrier(cmd, vk::DependencyInfo{}.setImageMemoryBarriers(read));
    }
    // --- Donde cae cada rayo ---
    globalBarrier(cmd, Stage::eVertexShader, Access::eNone, Stage::eComputeShader, Access::eShaderStorageWrite);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *compute_layout_, 0, *sets_[frame], nullptr);
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *light_pipeline_);
    cmd.dispatch((kLightRays + 7) / 8, (kLightRays + 7) / 8, 1);
    globalBarrier(cmd, Stage::eComputeShader, Access::eShaderStorageWrite, Stage::eVertexShader, Access::eShaderStorageRead);
    // --- Y cuanta luz deja ---
    imageTransition(cmd, toTarget(*caustics_.handle()));
    const vk::RenderingAttachmentInfo map = colorTarget(caustics_);
    beginPass(cmd, vk::Extent2D{kCausticSide, kCausticSide}, std::span(&map, 1), nullptr);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *splat_layout_, 0, *sets_[frame], nullptr);
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *caustic_pipeline_);
    cmd.pushConstants<std::uint32_t>(*splat_layout_, push_stages, 0, kLightRays);
    cmd.draw((kLightRays - 1) * (kLightRays - 1) * 6, 1, 0, 0);
    compat::endRendering(cmd);
    imageTransition(cmd, toTexture(*caustics_.handle()));
}

void FluidSurface::recordLightScene(const vk::raii::CommandBuffer& cmd, std::uint32_t frame, vk::DescriptorSet scene_set) const {
    if (!drawable()) return;
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *light_scene_pipeline_);
    const std::array<vk::DescriptorSet, 2> sets = {*sets_[frame], scene_set};
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *scene_layout_, 0, sets, nullptr);
    cmd.draw(3, 1, 0, 0);
}

void FluidSurface::recordSplats(const vk::raii::CommandBuffer& cmd, std::uint32_t frame) {
    if (!drawable()) return;
    const vk::ShaderStageFlags push_stages = vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment;
    {
        const std::array<vk::ImageMemoryBarrier2, 5> barriers = {toDepthTarget(*front_.handle()), toTarget(*material_.handle()),
                                                                 toTarget(*blend_[0].handle()), toTarget(*blend_[1].handle()),
                                                                 toTarget(*blend_[2].handle())};
        compat::pipelineBarrier(cmd, vk::DependencyInfo{}.setImageMemoryBarriers(barriers));
    }
    vk::RenderingAttachmentInfo depth{};
    depth.imageView = *front_.view();
    depth.imageLayout = compat::depthAttachmentLayout();
    depth.loadOp = vk::AttachmentLoadOp::eDontCare;  // la pone entera la escena
    depth.storeOp = vk::AttachmentStoreOp::eStore;
    // --- Cara de delante ---
    const vk::RenderingAttachmentInfo material =
        colorTarget(material_, vk::ClearColorValue{std::array<std::uint32_t, 4>{0, 0, 0, 0}});
    beginPass(cmd, extent_, std::span(&material, 1), &depth);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *splat_layout_, 0, *sets_[frame], nullptr);
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *scene_depth_pipeline_);
    cmd.draw(3, 1, 0, 0);
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *front_pipeline_);
    const std::uint32_t last = 5 * std::max(capacity_, 1u) - 1;
    cmd.pushConstants<SplatPush>(*splat_layout_, push_stages, 0, SplatPush{1.0f, 0.0f, last});
    cmd.drawIndirect(*window_.handle(), kWindowDraw, 1, 16);
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *front_drops_pipeline_);
    cmd.drawIndirect(*window_.handle(), kWindowDrops, 1, 16);
    compat::endRendering(cmd);
    // La profundidad: solo lectura (prueba y textura a la vez).
    imageTransition(cmd, toDepthTexture(*front_.handle()));
    // --- Promedio de las elipses de esa cara ---
    const std::array<vk::RenderingAttachmentInfo, 3> targets = {colorTarget(blend_[0]), colorTarget(blend_[1]), colorTarget(blend_[2])};
    depth.imageLayout = compat::depthReadOnlyLayout();
    depth.loadOp = vk::AttachmentLoadOp::eLoad;
    beginPass(cmd, extent_, targets, &depth);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *splat_layout_, 0, *sets_[frame], nullptr);
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *blend_pipeline_);
    cmd.pushConstants<SplatPush>(*splat_layout_, push_stages, 0, SplatPush{kBlendGrow, spacing_, last});
    cmd.drawIndirect(*window_.handle(), kWindowDraw, 1, 16);
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *blend_drops_pipeline_);
    cmd.pushConstants<SplatPush>(*splat_layout_, push_stages, 0, SplatPush{1.0f, 0.5f * spacing_, last});
    cmd.drawIndirect(*window_.handle(), kWindowDrops, 1, 16);
    compat::endRendering(cmd);
    const std::array<vk::ImageMemoryBarrier2, 4> barriers = {toTexture(*material_.handle()), toTexture(*blend_[0].handle()),
                                                             toTexture(*blend_[1].handle()), toTexture(*blend_[2].handle())};
    compat::pipelineBarrier(cmd, vk::DependencyInfo{}.setImageMemoryBarriers(barriers));
}

void FluidSurface::recordShade(const vk::raii::CommandBuffer& cmd, std::uint32_t frame, vk::DescriptorSet scene_set,
                               vk::DescriptorSet fog_set) const {
    if (!drawable()) return;
    cmd.setViewport(0, vk::Viewport{0.0f, 0.0f, static_cast<float>(extent_.width), static_cast<float>(extent_.height), 0.0f, 1.0f});
    cmd.setScissor(0, vk::Rect2D{vk::Offset2D{0, 0}, extent_});
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *shade_pipeline_);
    const std::array<vk::DescriptorSet, 3> sets = {*sets_[frame], scene_set, fog_set};
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *shade_layout_, 0, sets, nullptr);
    cmd.draw(3, 1, 0, 0);
}

}  // namespace cramion::gfx
