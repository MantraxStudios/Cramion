#include "CramionFX/vk/VulkanCompat.h"
#include "CramionFX/vk/PipelineBatch.h"
#include "CramionFX/vk/SkinnedPass.h"

#include "CramionFX/asset/Model.h"
#include "CramionFX/vk/GBuffer.h"
#include "CramionFX/vk/GpuTypes.h"
#include "CramionFX/vk/TransparentFog.h"
#include "CramionFX/vk/VulkanDevice.h"
#include "CramionFX/vk/VulkanShader.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdlib>
#include <iostream>
#include <string_view>
#include <vector>

namespace cramion::gfx {

namespace {

// Formato de asset::SkinnedVertex. Los indices de hueso son uvec4 de 32 bits:
// con indices de 8 bits el esqueleto quedaria limitado a 256 huesos.
struct VertexLayout {
    vk::VertexInputBindingDescription binding{0, sizeof(asset::SkinnedVertex),
                                              vk::VertexInputRate::eVertex};
    std::array<vk::VertexInputAttributeDescription, 6> attributes = {{
        {0, 0, vk::Format::eR32G32B32Sfloat, offsetof(asset::SkinnedVertex, position)},
        {1, 0, vk::Format::eR32G32B32Sfloat, offsetof(asset::SkinnedVertex, normal)},
        {2, 0, vk::Format::eR32G32Sfloat, offsetof(asset::SkinnedVertex, uv)},
        {3, 0, vk::Format::eR32G32B32A32Uint, offsetof(asset::SkinnedVertex, joints)},
        {4, 0, vk::Format::eR32G32B32A32Sfloat, offsetof(asset::SkinnedVertex, weights)},
        {5, 0, vk::Format::eR32G32B32A32Sfloat, offsetof(asset::SkinnedVertex, tangent)},
    }};
};

vk::PipelineShaderStageCreateInfo stage(vk::ShaderStageFlagBits flag,
                                        const vk::raii::ShaderModule& module) {
    vk::PipelineShaderStageCreateInfo info{};
    info.stage = flag;
    info.module = *module;
    info.pName = "main";
    return info;
}

// Muestreador de las texturas de los materiales: trilineal y repetido, con el
// anisotropico y el sesgo de los mips de la configuracion grafica.
vk::raii::Sampler createMaterialSampler(const VulkanDevice& device, const TextureFiltering& filtering) {
    vk::SamplerCreateInfo sampler_info{};
    sampler_info.magFilter = vk::Filter::eLinear;
    sampler_info.minFilter = vk::Filter::eLinear;
    sampler_info.mipmapMode = vk::SamplerMipmapMode::eLinear;
    sampler_info.addressModeU = vk::SamplerAddressMode::eRepeat;
    sampler_info.addressModeV = vk::SamplerAddressMode::eRepeat;
    sampler_info.addressModeW = vk::SamplerAddressMode::eRepeat;
    sampler_info.maxLod = VK_LOD_CLAMP_NONE;
    applyTextureFiltering(sampler_info, device.physicalDevice(), filtering);
    return vk::raii::Sampler(device.handle(), sampler_info);
}

// Modo compatible (Vulkan 1.0, moviles): texturas y storage buffers por etapa
// de un pipeline layout dentro de los minimos (16 y 4). Si se pasa, el
// driver puede rechazar el pipeline: se avisa (PLAN-LIGHTMAPS 1.4).
void checkCompatBudget(const char* layout, const std::vector<vk::DescriptorSetLayoutBinding>& bindings,
                       std::uint32_t extra_fragment_samplers) {
    if (!compat::lite()) return;
    const std::pair<vk::ShaderStageFlagBits, const char*> stages[] = {{vk::ShaderStageFlagBits::eVertex, "vertices"},
                                                                     {vk::ShaderStageFlagBits::eFragment, "fragmentos"}};
    for (const auto& [stage, name] : stages) {
        std::uint32_t samplers = stage == vk::ShaderStageFlagBits::eFragment ? extra_fragment_samplers : 0u;
        std::uint32_t storage = 0;
        for (const vk::DescriptorSetLayoutBinding& b : bindings) {
            if (!(b.stageFlags & stage)) continue;
            if (b.descriptorType == vk::DescriptorType::eCombinedImageSampler) samplers += b.descriptorCount;
            if (b.descriptorType == vk::DescriptorType::eStorageBuffer) storage += b.descriptorCount;
        }
        if (samplers > 16 || storage > 4) {
            std::cerr << "[Vulkan] Modo compatible: el layout de " << layout << " usa " << samplers << " texturas y "
                      << storage << " storage buffers en " << name << " (minimo de Vulkan: 16 y 4)\n";
        }
    }
}

}  // namespace

bool SkinnedPass::setTextureFiltering(const VulkanDevice& device, const TextureFiltering& filtering) {
    if (filtering == filtering_) return false;
    filtering_ = filtering;
    if (!*sampler_) return false;
    sampler_ = createMaterialSampler(device, filtering_);
    ++sampler_revision_;
    return true;
}

void SkinnedPass::create(const VulkanDevice& device, const GBuffer& gbuffer,
                         vk::Format shadow_format, vk::Format hdr_format) {
    destroy();

    // --- Muestreador de las texturas ---
    sampler_ = createMaterialSampler(device, filtering_);
    ++sampler_revision_;

    // --- Set 0: camara + huesos + lluvia (mapa y parametros) ---
    // Camara y clima tambien en fragmentos y vertices: los shaders de
    // superficie del usuario leen la posicion de la camara y los segundos.
    const vk::ShaderStageFlags both = vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment;
    // Con mesh shaders, la camara y los huesos tambien los leen el task y el mesh shader.
    const char* no_mesh = std::getenv("CRAMION_NO_MESH");
    mesh_shaders_ = device.meshShaderSupported() && (no_mesh == nullptr || std::string_view(no_mesh) == "0");
    const vk::ShaderStageFlags mesh_stages =
        mesh_shaders_ ? vk::ShaderStageFlags(vk::ShaderStageFlagBits::eTaskEXT | vk::ShaderStageFlagBits::eMeshEXT)
                      : vk::ShaderStageFlags{};
    // Relieve teselado: la camara (factores) y la altura (set 1, binding 3)
    // tambien en la teselacion.
    tessellation_ = device.tessellationSupported();
    const vk::ShaderStageFlags tess_stages =
        tessellation_ ? vk::ShaderStageFlags(vk::ShaderStageFlagBits::eTessellationControl |
                                             vk::ShaderStageFlagBits::eTessellationEvaluation)
                      : vk::ShaderStageFlags{};
    geometry_push_stages_ = both | tess_stages;
    // El fragment shader lee el alfa del color base (recorte de la sombra).
    shadow_push_stages_ = vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment | tess_stages;
    std::array<vk::DescriptorSetLayoutBinding, kFrameBindingCount> frame_bindings{};
    frame_bindings[0].binding = 0;
    frame_bindings[0].descriptorType = vk::DescriptorType::eUniformBuffer;
    frame_bindings[0].descriptorCount = 1;
    frame_bindings[0].stageFlags = both | mesh_stages | tess_stages;
    frame_bindings[1].binding = 1;
    frame_bindings[1].descriptorType = vk::DescriptorType::eStorageBuffer;
    frame_bindings[1].descriptorCount = 1;
    frame_bindings[1].stageFlags = vk::ShaderStageFlagBits::eVertex | mesh_stages;
    frame_bindings[2].binding = 2;
    frame_bindings[2].descriptorType = vk::DescriptorType::eCombinedImageSampler;
    frame_bindings[2].descriptorCount = 1;
    frame_bindings[2].stageFlags = vk::ShaderStageFlagBits::eFragment;
    frame_bindings[3].binding = 3;
    frame_bindings[3].descriptorType = vk::DescriptorType::eUniformBuffer;
    frame_bindings[3].descriptorCount = 1;
    frame_bindings[3].stageFlags = both;
    // Atlas de las imagenes de los decals (DecalAtlas: un 2D array).
    frame_bindings[4].binding = 4;
    frame_bindings[4].descriptorType = vk::DescriptorType::eCombinedImageSampler;
    frame_bindings[4].descriptorCount = 1;
    frame_bindings[4].stageFlags = vk::ShaderStageFlagBits::eFragment;
    // Propiedades de los materiales con shader propio (8 vec4 cada uno).
    frame_bindings[5].binding = 5;
    frame_bindings[5].descriptorType = vk::DescriptorType::eStorageBuffer;
    frame_bindings[5].descriptorCount = 1;
    frame_bindings[5].stageFlags = both;
    // Mapa de quemado de las zonas de fuego (FirePass): lo lee la hierba
    // (vertices) y todo lo que escribe el G-buffer.
    frame_bindings[6].binding = 6;
    frame_bindings[6].descriptorType = vk::DescriptorType::eCombinedImageSampler;
    frame_bindings[6].descriptorCount = 1;
    frame_bindings[6].stageFlags = both;
    // Lightmaps horneados (PLAN-LIGHTMAPS 2.5): 7 = el atlas (array 2D RGBA16F,
    // la unica textura nueva: en el modo compatible el vidrio llega a 14 de
    // 16), 8 = los registros de cada instancia (GpuLightmapRecord).
    frame_bindings[7].binding = 7;
    frame_bindings[7].descriptorType = vk::DescriptorType::eCombinedImageSampler;
    frame_bindings[7].descriptorCount = 1;
    frame_bindings[7].stageFlags = vk::ShaderStageFlagBits::eFragment;
    frame_bindings[8].binding = 8;
    frame_bindings[8].descriptorType = vk::DescriptorType::eStorageBuffer;
    frame_bindings[8].descriptorCount = 1;
    frame_bindings[8].stageFlags = vk::ShaderStageFlagBits::eFragment;
    // Tambien en los vertices (INSTANCE_DATA en vertex() de los .crshader:
    // surface.vert y surface_shadow.vert) fuera del modo compatible; en el, los
    // vertices ya llegan al minimo de 4 storage buffers y no hay .crshader.
    if (!compat::lite()) frame_bindings[8].stageFlags |= vk::ShaderStageFlagBits::eVertex;
    // Los decals (GpuDecalBuffer): cabecera, datos y mascaras por tesela.
    frame_bindings[kDecalBufferBinding].binding = kDecalBufferBinding;
    frame_bindings[kDecalBufferBinding].descriptorType = vk::DescriptorType::eStorageBuffer;
    frame_bindings[kDecalBufferBinding].descriptorCount = 1;
    frame_bindings[kDecalBufferBinding].stageFlags = vk::ShaderStageFlagBits::eFragment;
    // El pipeline PSX (GpuPsx, psx_common.glsl): la rejilla, la niebla y las
    // luces de los vertices. Solo lo leen sus pipelines.
    frame_bindings[kPsxBinding].binding = kPsxBinding;
    frame_bindings[kPsxBinding].descriptorType = vk::DescriptorType::eUniformBuffer;
    frame_bindings[kPsxBinding].descriptorCount = 1;
    frame_bindings[kPsxBinding].stageFlags = both;
    // Detalle de cerca (CloseDetail.h): el relieve fino de lo que se ve ampliado.
    frame_bindings[kCloseDetailBinding].binding = kCloseDetailBinding;
    frame_bindings[kCloseDetailBinding].descriptorType = vk::DescriptorType::eCombinedImageSampler;
    frame_bindings[kCloseDetailBinding].descriptorCount = 1;
    frame_bindings[kCloseDetailBinding].stageFlags = vk::ShaderStageFlagBits::eFragment;

    vk::DescriptorSetLayoutCreateInfo frame_layout_info{};
    frame_layout_info.bindingCount = frameBindingCount();
    frame_layout_info.pBindings = frame_bindings.data();
    frame_set_layout_ = vk::raii::DescriptorSetLayout(device.handle(), frame_layout_info);

    // --- Set 1: las texturas PBR del material ---
    // Las 4 ultimas son de los shaders del usuario (tambien en vertices).
    // Y detras, el tiling de las UV (kMaterialUvBinding = 9) y las UV de
    // lightmap (kLightmapUvBinding = 10). En el modo compatible solo hay 5
    // texturas: el 9 va en el indice 5 y el 10 en el 6 (los numeros de binding
    // no cambian, los indices del array si).
    std::vector<vk::DescriptorSetLayoutBinding> material_bindings(materialBindingCount());
    for (std::uint32_t i = 0; i < materialBindingCount(); ++i) {
        material_bindings[i].binding = i;
        material_bindings[i].descriptorType = vk::DescriptorType::eCombinedImageSampler;
        material_bindings[i].descriptorCount = 1;
        material_bindings[i].stageFlags = i < kMaterialTextureCount ? vk::ShaderStageFlags(vk::ShaderStageFlagBits::eFragment)
                                                                    : both;
        // La altura del relieve (G de la oclusion) la lee skinned.tese.
        if (i == 3 && tessellation_) {
            material_bindings[i].stageFlags |= vk::ShaderStageFlagBits::eTessellationEvaluation;
        }
    }
    // 10 = UV de lightmap del modelo (una por vertice, unorm16x2; 0xFFFFFFFF =
    // sin lightmap). Existe siempre (la usan tambien el vidrio y las sombras
    // con este layout); los modelos sin UV2 apuntan a dummyLightmapUvs().
    vk::DescriptorSetLayoutBinding lightmap_uvs{};
    lightmap_uvs.binding = kLightmapUvBinding;
    lightmap_uvs.descriptorType = vk::DescriptorType::eStorageBuffer;
    lightmap_uvs.descriptorCount = 1;
    lightmap_uvs.stageFlags = vk::ShaderStageFlagBits::eVertex | mesh_stages;

    // 9 = el tiling de las UV del material (uniform buffer): lo leen los
    // fragment shaders (skinned.frag, sombras con alfa, vidrio), la
    // teselacion (la altura) y surface.vert.
    vk::DescriptorSetLayoutBinding uv_binding{};
    uv_binding.binding = kMaterialUvBinding;
    uv_binding.descriptorType = vk::DescriptorType::eUniformBuffer;
    uv_binding.descriptorCount = 1;
    uv_binding.stageFlags = both;
    if (tessellation_) uv_binding.stageFlags |= vk::ShaderStageFlagBits::eTessellationEvaluation;
    material_bindings.push_back(uv_binding);
    material_bindings.push_back(lightmap_uvs);
    // 11 = color de vertice del modelo (RGBA8 por vertice). Como el 10: existe
    // siempre y los modelos sin color apuntan al ficticio.
    vk::DescriptorSetLayoutBinding vertex_colors = lightmap_uvs;
    vertex_colors.binding = kVertexColorBinding;
    material_bindings.push_back(vertex_colors);

    vk::DescriptorSetLayoutCreateInfo material_layout_info{};
    material_layout_info.setBindings(material_bindings);
    material_set_layout_ = vk::raii::DescriptorSetLayout(device.handle(), material_layout_info);
    {
        // Geometria (set 0 + set 1) y vidrio (+ sus texturas: los bindings 3.. del set 2).
        std::vector<vk::DescriptorSetLayoutBinding> geometry(frame_bindings.begin(),
                                                             frame_bindings.begin() + frameBindingCount());
        geometry.insert(geometry.end(), material_bindings.begin(), material_bindings.end());
        checkCompatBudget("la geometria", geometry, 0);
        checkCompatBudget("el vidrio", geometry, glassBindingCount() > 3 ? glassBindingCount() - 3 : 0);
    }
    const std::uint32_t no_lightmap = 0xFFFFFFFFu;
    dummy_lightmap_uvs_ = VulkanBuffer::createDeviceLocal(device, &no_lightmap, sizeof(no_lightmap),
                                                          vk::BufferUsageFlagBits::eStorageBuffer);

    hdr_format_ = hdr_format;
    createGeometryPipeline(device, gbuffer);
    createMorphPipeline(device);

    // --- Sombras: set 0 (los huesos) y set 1 (el material, para el alfa) ---
    vk::PushConstantRange shadow_push{};
    shadow_push.stageFlags = shadow_push_stages_;
    // (128: la de los .crshader con vertex(), GpuSurfaceShadowPush, es mayor
    // que GpuSkinnedShadowPush; 128 es el minimo garantizado por Vulkan.)
    shadow_push.size = static_cast<std::uint32_t>(std::max(sizeof(GpuSkinnedShadowPush), sizeof(GpuSurfaceShadowPush)));

    const std::array<vk::DescriptorSetLayout, 2> shadow_set_layouts = {*frame_set_layout_,
                                                                       *material_set_layout_};
    vk::PipelineLayoutCreateInfo shadow_layout_info{};
    shadow_layout_info.setSetLayouts(shadow_set_layouts);
    shadow_layout_info.setPushConstantRanges(shadow_push);
    shadow_layout_ = vk::raii::PipelineLayout(device.handle(), shadow_layout_info);

    const bool clamp = device.depthClampSupported();
    shadow_format_ = shadow_format;
    shadow_clamp_ = clamp;
    PipelineBatch::into(shadow_pipeline_, [&] { return createShadowPipeline(device, shadow_format, clamp, 1.1f, true); });
    PipelineBatch::into(shadow_opaque_pipeline_, [&] {
        return createShadowPipeline(device, shadow_format, clamp, 1.1f, false);
    });
    PipelineBatch::into(local_shadow_pipeline_, [&] { return createShadowPipeline(device, shadow_format, false, 1.5f, true); });
    PipelineBatch::into(local_shadow_opaque_pipeline_, [&] {
        return createShadowPipeline(device, shadow_format, false, 1.5f, false);
    });
    if (tessellation_) {
        PipelineBatch::into(shadow_tess_pipelines_[0], [&] {
            return createShadowPipeline(device, shadow_format, clamp, 1.1f, false, true);
        });
        PipelineBatch::into(shadow_tess_pipelines_[1], [&] {
            return createShadowPipeline(device, shadow_format, clamp, 1.1f, true, true);
        });
        PipelineBatch::into(shadow_tess_pipelines_[2], [&] {
            return createShadowPipeline(device, shadow_format, false, 1.5f, false, true);
        });
        PipelineBatch::into(shadow_tess_pipelines_[3], [&] {
            return createShadowPipeline(device, shadow_format, false, 1.5f, true, true);
        });
    }

    // --- Mesh shaders: set de los meshlets y sombras de las cascadas ---
    if (mesh_shaders_) {
        std::array<vk::DescriptorSetLayoutBinding, 4> meshlet_bindings{};
        for (std::uint32_t i = 0; i < meshlet_bindings.size(); ++i) {
            meshlet_bindings[i].binding = i;
            meshlet_bindings[i].descriptorType = vk::DescriptorType::eStorageBuffer;
            meshlet_bindings[i].descriptorCount = 1;
            meshlet_bindings[i].stageFlags = mesh_stages;
        }
        vk::DescriptorSetLayoutCreateInfo meshlet_layout_info{};
        meshlet_layout_info.setBindings(meshlet_bindings);
        meshlet_set_layout_ = vk::raii::DescriptorSetLayout(device.handle(), meshlet_layout_info);

        vk::PushConstantRange mesh_shadow_push{};
        mesh_shadow_push.stageFlags = mesh_stages;
        mesh_shadow_push.size = sizeof(GpuMeshletShadowPush);
        const std::array<vk::DescriptorSetLayout, 2> mesh_shadow_sets = {*frame_set_layout_, *meshlet_set_layout_};
        vk::PipelineLayoutCreateInfo mesh_shadow_layout_info{};
        mesh_shadow_layout_info.setSetLayouts(mesh_shadow_sets);
        mesh_shadow_layout_info.setPushConstantRanges(mesh_shadow_push);
        mesh_shadow_layout_ = vk::raii::PipelineLayout(device.handle(), mesh_shadow_layout_info);
        PipelineBatch::into(mesh_shadow_pipeline_, [&] { return createMeshShadowPipeline(device, shadow_format, clamp); });

        // G-buffer: set 3 = comandos y contadores de cull.comp (los lee el task shader).
        std::array<vk::DescriptorSetLayoutBinding, 2> draw_bindings{};
        for (std::uint32_t i = 0; i < draw_bindings.size(); ++i) {
            draw_bindings[i].binding = i;
            draw_bindings[i].descriptorType = vk::DescriptorType::eStorageBuffer;
            draw_bindings[i].descriptorCount = 1;
            draw_bindings[i].stageFlags = vk::ShaderStageFlagBits::eTaskEXT;
        }
        vk::DescriptorSetLayoutCreateInfo draw_layout_info{};
        draw_layout_info.setBindings(draw_bindings);
        mesh_draw_set_layout_ = vk::raii::DescriptorSetLayout(device.handle(), draw_layout_info);

        vk::PushConstantRange geometry_push{};
        geometry_push.stageFlags = mesh_stages | vk::ShaderStageFlagBits::eFragment;
        geometry_push.size = sizeof(GpuSkinnedPush);
        const std::array<vk::DescriptorSetLayout, 4> geometry_sets = {*frame_set_layout_, *material_set_layout_,
                                                                      *meshlet_set_layout_, *mesh_draw_set_layout_};
        vk::PipelineLayoutCreateInfo geometry_layout_info{};
        geometry_layout_info.setSetLayouts(geometry_sets);
        geometry_layout_info.setPushConstantRanges(geometry_push);
        mesh_geometry_layout_ = vk::raii::PipelineLayout(device.handle(), geometry_layout_info);
        PipelineBatch::into(mesh_geometry_pipeline_, [&] { return createMeshGeometryPipeline(device); });
        std::cout << "[Vulkan] Mesh shaders activos (geometria y sombras de las cascadas por meshlets)\n";
    }

    createGlassPipeline(device, hdr_format, gbuffer.depthFormat());
    PipelineBatch::into(outline_silhouette_pipeline_, [&] {
        return createOutlinePipeline(device, gbuffer.depthFormat(), false);
    });
    PipelineBatch::into(outline_visible_pipeline_, [&] { return createOutlinePipeline(device, gbuffer.depthFormat(), true); });
    PipelineBatch::into(pick_pipeline_, [&] {
        return createOutlinePipeline(device, gbuffer.depthFormat(), true, /*pick=*/true);
    });
    PipelineBatch::into(game_outline_silhouette_pipeline_, [&] {
        return createOutlinePipeline(device, gbuffer.depthFormat(), false, false, /*game=*/true);
    });
    PipelineBatch::into(game_outline_visible_pipeline_, [&] {
        return createOutlinePipeline(device, gbuffer.depthFormat(), true, false, /*game=*/true);
    });

    std::cout << "[Vulkan] Pipelines de modelos con esqueleto creados (huesos en storage buffer)\n";
}

void SkinnedPass::createGeometryPipeline(const VulkanDevice& device, const GBuffer& gbuffer) {
    vk::PushConstantRange push_range{};
    push_range.stageFlags = geometry_push_stages_;
    push_range.size = sizeof(GpuSkinnedPush);

    const std::array<vk::DescriptorSetLayout, 2> set_layouts = {*frame_set_layout_,
                                                                *material_set_layout_};
    vk::PipelineLayoutCreateInfo layout_info{};
    layout_info.setSetLayouts(set_layouts);
    layout_info.setPushConstantRanges(push_range);
    geometry_layout_ = vk::raii::PipelineLayout(device.handle(), layout_info);

    const auto formats = gbuffer.colorFormats();
    gbuffer_color_formats_.assign(formats.begin(), formats.begin() + GBuffer::activeColorAttachments());
    gbuffer_depth_format_ = gbuffer.depthFormat();

    const vk::raii::ShaderModule vertex_module = shaders::loadModule(device, "skinned.vert.spv");
    const vk::raii::ShaderModule fragment_module = shaders::loadModule(device, "skinned.frag.spv");
    PipelineBatch::into(geometry_pipeline_, [&] { return buildGeometryPipeline(device, vertex_module, fragment_module); });
    PipelineBatch::into(geometry_opaque_pipeline_, [&] {
        return buildGeometryPipeline(device, vertex_module, fragment_module, GeometryVariant::Fill, nullptr, nullptr,
                                     /*alpha_cutout=*/false);
    });
    PipelineBatch::into(geometry_lite_pipeline_, [&] {
        return buildGeometryPipeline(device, vertex_module, fragment_module, GeometryVariant::Fill, nullptr, nullptr,
                                     /*alpha_cutout=*/true, /*lite=*/true);
    });
    PipelineBatch::into(geometry_opaque_lite_pipeline_, [&] {
        return buildGeometryPipeline(device, vertex_module, fragment_module, GeometryVariant::Fill, nullptr, nullptr,
                                     /*alpha_cutout=*/false, /*lite=*/true);
    });
    if (tessellation_) {
        const vk::raii::ShaderModule control_module = shaders::loadModule(device, "skinned.tesc.spv");
        const vk::raii::ShaderModule evaluation_module = shaders::loadModule(device, "skinned.tese.spv");
        PipelineBatch::into(geometry_tess_pipeline_, [&] {
            return buildGeometryPipeline(device, vertex_module, fragment_module, GeometryVariant::Fill, &control_module,
                                         &evaluation_module);
        });
        std::cout << "[Vulkan] Relieve teselado disponible (materiales con teselacion)\n";
    }
    if (device.fillModeNonSolidSupported()) {
        PipelineBatch::into(geometry_wire_pipeline_, [&] {
            return buildGeometryPipeline(device, vertex_module, fragment_module, GeometryVariant::Wire);
        });
        const vk::raii::ShaderModule wire_module = shaders::loadModule(device, "wire.frag.spv");
        PipelineBatch::into(wire_overlay_pipeline_, [&] {
            return buildGeometryPipeline(device, vertex_module, wire_module, GeometryVariant::WireOverlay);
        });
    }
}

void SkinnedPass::preparePsx(const VulkanDevice& device, int part) {
    const auto index = static_cast<std::size_t>(part);
    if (psx_tried_[index] || !*geometry_layout_) return;
    psx_tried_[index] = true;
    PsxPipelines& made = psx_pipelines_;
    try {
        const compat::SpecializationScope scope(compat::kPsxConstant);
        if (part == 0) {
            const vk::raii::ShaderModule vertex_module = shaders::loadModule(device, "skinned.vert.spv");
            const vk::raii::ShaderModule fragment_module = shaders::loadModule(device, "skinned.frag.spv");
            made.geometry = buildGeometryPipeline(device, vertex_module, fragment_module);
            made.opaque = buildGeometryPipeline(device, vertex_module, fragment_module, GeometryVariant::Fill, nullptr, nullptr,
                                                /*alpha_cutout=*/false);
            if (*wire_overlay_pipeline_) {
                const vk::raii::ShaderModule wire_module = shaders::loadModule(device, "wire.frag.spv");
                made.wire_overlay = buildGeometryPipeline(device, vertex_module, wire_module, GeometryVariant::WireOverlay);
            }
        } else if (part == 1) {
            made.glass = buildGlassPipeline(device, hdr_format_, gbuffer_depth_format_);
        } else {
            made.pick = createOutlinePipeline(device, gbuffer_depth_format_, true, /*pick=*/true);
            for (int visible = 0; visible < 2; ++visible) {
                made.outline[visible] = createOutlinePipeline(device, gbuffer_depth_format_, visible != 0);
                made.game_outline[visible] = createOutlinePipeline(device, gbuffer_depth_format_, visible != 0, false, /*game=*/true);
            }
        }
        psx_ready_[index] = true;
    } catch (const std::exception& e) {
        std::cerr << "[Vulkan] Sin el pipeline PSX de los modelos: " << e.what() << "\n";
    }
}

bool SkinnedPass::setPsx(const VulkanDevice& device, bool psx) {
    bool ready = psx;
    for (int part = 0; psx && part < kPsxParts; ++part) {
        preparePsx(device, part);
        ready = ready && psx_ready_[static_cast<std::size_t>(part)];
    }
    psx_ = ready;
    return psx_ == psx;
}

vk::raii::Pipeline SkinnedPass::createSurfacePipeline(const VulkanDevice& device,
                                                      const std::vector<std::uint32_t>& vertex_spirv,
                                                      const std::vector<std::uint32_t>& fragment_spirv,
                                                      bool transparent) const {
    vk::ShaderModuleCreateInfo vertex_info{};
    vertex_info.setCode(vertex_spirv);
    const vk::raii::ShaderModule vertex_module(device.handle(), vertex_info);
    vk::ShaderModuleCreateInfo fragment_info{};
    fragment_info.setCode(fragment_spirv);
    const vk::raii::ShaderModule fragment_module(device.handle(), fragment_info);
    // Nombres de depuracion (la pipeline los toma; RenderSync le pone despues
    // el del .crshader con VulkanRenderer::nameSurfaceShader).
    shaders::nameModule(device, *vertex_module, "surface.vert (.crshader)");
    shaders::nameModule(device, *fragment_module,
                        transparent ? "surface_forward.frag (.crshader)" : "surface.frag (.crshader)");
    if (!transparent) return buildGeometryPipeline(device, vertex_module, fragment_module);

    // --- domain transparent: como el vidrio (createGlassPipeline) ---
    const std::array<vk::PipelineShaderStageCreateInfo, 2> stages = {
        stage(vk::ShaderStageFlagBits::eVertex, vertex_module),
        stage(vk::ShaderStageFlagBits::eFragment, fragment_module)};
    const VertexLayout layout;
    vk::PipelineVertexInputStateCreateInfo vertex_input{};
    vertex_input.setVertexBindingDescriptions(layout.binding);
    vertex_input.setVertexAttributeDescriptions(layout.attributes);
    vk::PipelineInputAssemblyStateCreateInfo input_assembly{};
    input_assembly.topology = vk::PrimitiveTopology::eTriangleList;
    vk::PipelineViewportStateCreateInfo viewport_state{};
    viewport_state.viewportCount = 1;
    viewport_state.scissorCount = 1;
    // Doble cara, como el vidrio y la geometria (escudos, ondas: laminas).
    vk::PipelineRasterizationStateCreateInfo rasterization{};
    rasterization.polygonMode = vk::PolygonMode::eFill;
    rasterization.cullMode = vk::CullModeFlagBits::eNone;
    rasterization.frontFace = vk::FrontFace::eCounterClockwise;
    rasterization.lineWidth = 1.0f;
    vk::PipelineMultisampleStateCreateInfo multisample{};
    multisample.rasterizationSamples = vk::SampleCountFlagBits::e1;
    // Prueba contra lo opaco sin escribir (la profundidad sigue siendo la de
    // lo que ilumino la diferida; sceneDepth la lee).
    vk::PipelineDepthStencilStateCreateInfo depth_stencil{};
    depth_stencil.depthTestEnable = VK_TRUE;
    depth_stencil.depthWriteEnable = VK_FALSE;
    depth_stencil.depthCompareOp = vk::CompareOp::eLessOrEqual;
    // Premultiplicada: color + destino * (1 - alfa). El alfa del destino, la
    // opacidad acumulada ("sobre"): la mascara reactiva del TAA y de FSR 3
    // (en la vista principal empieza a 0; la distancia de las capturas de la
    // sonda no la toca: en ellas no se dibujan los transparentes).
    vk::PipelineColorBlendAttachmentState blend_attachment{};
    blend_attachment.blendEnable = VK_TRUE;
    blend_attachment.srcColorBlendFactor = vk::BlendFactor::eOne;
    blend_attachment.dstColorBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha;
    blend_attachment.colorBlendOp = vk::BlendOp::eAdd;
    blend_attachment.srcAlphaBlendFactor = vk::BlendFactor::eOne;
    blend_attachment.dstAlphaBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha;
    blend_attachment.alphaBlendOp = vk::BlendOp::eAdd;
    blend_attachment.colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                                      vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA;
    vk::PipelineColorBlendStateCreateInfo color_blend{};
    color_blend.setAttachments(blend_attachment);
    const std::array<vk::DynamicState, 2> dynamic_states = {vk::DynamicState::eViewport,
                                                            vk::DynamicState::eScissor};
    vk::PipelineDynamicStateCreateInfo dynamic_state{};
    dynamic_state.setDynamicStates(dynamic_states);
    vk::PipelineRenderingCreateInfo rendering_info{};
    rendering_info.setColorAttachmentFormats(hdr_format_);
    rendering_info.depthAttachmentFormat = gbuffer_depth_format_;

    vk::GraphicsPipelineCreateInfo pipeline_info{};
    pipeline_info.pNext = &rendering_info;
    pipeline_info.setStages(stages);
    pipeline_info.pVertexInputState = &vertex_input;
    pipeline_info.pInputAssemblyState = &input_assembly;
    pipeline_info.pViewportState = &viewport_state;
    pipeline_info.pRasterizationState = &rasterization;
    pipeline_info.pMultisampleState = &multisample;
    pipeline_info.pDepthStencilState = &depth_stencil;
    pipeline_info.pColorBlendState = &color_blend;
    pipeline_info.pDynamicState = &dynamic_state;
    pipeline_info.layout = *glass_layout_;
    return compat::makeGraphicsPipeline(device, pipeline_info);
}

vk::raii::Pipeline SkinnedPass::createSurfaceShadowPipeline(const VulkanDevice& device,
                                                            const std::vector<std::uint32_t>& vertex_spirv,
                                                            bool local) const {
    // Mismos sesgos que shadowPipeline / localShadowPipeline.
    return createShadowPipeline(device, shadow_format_, local ? false : shadow_clamp_, local ? 1.5f : 1.1f,
                                /*alpha_tested=*/true, /*tessellated=*/false, &vertex_spirv);
}

vk::raii::Pipeline SkinnedPass::buildGeometryPipeline(const VulkanDevice& device,
                                                      const vk::raii::ShaderModule& vertex_module,
                                                      const vk::raii::ShaderModule& fragment_module,
                                                      GeometryVariant variant,
                                                      const vk::raii::ShaderModule* tess_control,
                                                      const vk::raii::ShaderModule* tess_evaluation,
                                                      bool alpha_cutout, bool lite) const {
    const bool lines = variant != GeometryVariant::Fill;
    const bool overlay = variant == GeometryVariant::WireOverlay;
    const bool tessellated = tess_control != nullptr && tess_evaluation != nullptr;
    std::vector<vk::PipelineShaderStageCreateInfo> stages = {stage(vk::ShaderStageFlagBits::eVertex, vertex_module)};
    if (tessellated) {
        stages.push_back(stage(vk::ShaderStageFlagBits::eTessellationControl, *tess_control));
        stages.push_back(stage(vk::ShaderStageFlagBits::eTessellationEvaluation, *tess_evaluation));
    }
    stages.push_back(stage(vk::ShaderStageFlagBits::eFragment, fragment_module));
    // skinned.frag: constant_id 0 = kAlphaCutout (false: sin discard) y 9 =
    // kSurfaceLite (gbuffer_surface.glsl, movil en Baja).
    const std::array<VkBool32, 2> spec_values = {alpha_cutout ? VK_TRUE : VK_FALSE, lite ? VK_TRUE : VK_FALSE};
    const std::array<vk::SpecializationMapEntry, 2> spec_entries = {
        vk::SpecializationMapEntry{0, 0, sizeof(VkBool32)}, vk::SpecializationMapEntry{9, sizeof(VkBool32), sizeof(VkBool32)}};
    vk::SpecializationInfo cutout_info{};
    cutout_info.setMapEntries(spec_entries);
    cutout_info.dataSize = sizeof(spec_values);
    cutout_info.pData = spec_values.data();
    if (!alpha_cutout || lite) stages.back().pSpecializationInfo = &cutout_info;
    // Triangulos como parches de 3 puntos de control para la teselacion.
    vk::PipelineTessellationStateCreateInfo tessellation_state{};
    tessellation_state.patchControlPoints = 3;

    const VertexLayout layout;
    vk::PipelineVertexInputStateCreateInfo vertex_input{};
    vertex_input.setVertexBindingDescriptions(layout.binding);
    vertex_input.setVertexAttributeDescriptions(layout.attributes);

    vk::PipelineInputAssemblyStateCreateInfo input_assembly{};
    input_assembly.topology = tessellated ? vk::PrimitiveTopology::ePatchList : vk::PrimitiveTopology::eTriangleList;

    vk::PipelineViewportStateCreateInfo viewport_state{};
    viewport_state.viewportCount = 1;
    viewport_state.scissorCount = 1;

    vk::PipelineRasterizationStateCreateInfo rasterization{};
    rasterization.polygonMode = lines ? vk::PolygonMode::eLine : vk::PolygonMode::eFill;
    // Las lineas encima de la imagen: un poco hacia la camara (si no, se
    // pelean con la superficie que ya esta en el depth).
    if (overlay) {
        rasterization.depthBiasEnable = VK_TRUE;
        rasterization.depthBiasConstantFactor = -2.0f;
        rasterization.depthBiasSlopeFactor = -1.5f;
    }
    // Doble cara: la vegetacion, las telas y muchos objetos de los escenarios
    // son planos de una sola cara. skinned.frag gira la normal de las caras
    // traseras (gl_FrontFacing) para que se iluminen del lado que se ven.
    rasterization.cullMode = vk::CullModeFlagBits::eNone;
    // Assimp entrega los triangulos en sentido antihorario.
    rasterization.frontFace = vk::FrontFace::eCounterClockwise;
    rasterization.lineWidth = 1.0f;

    vk::PipelineMultisampleStateCreateInfo multisample{};
    multisample.rasterizationSamples = vk::SampleCountFlagBits::e1;

    vk::PipelineDepthStencilStateCreateInfo depth_stencil{};
    depth_stencil.depthTestEnable = VK_TRUE;
    depth_stencil.depthWriteEnable = overlay ? VK_FALSE : VK_TRUE;
    depth_stencil.depthCompareOp = overlay ? vk::CompareOp::eLessOrEqual : vk::CompareOp::eLess;

    vk::PipelineColorBlendAttachmentState blend_attachment{};
    blend_attachment.colorWriteMask =
        vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
        vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA;
    std::array<vk::PipelineColorBlendAttachmentState, GBuffer::kColorAttachmentCount>
        blend_attachments{};
    blend_attachments.fill(blend_attachment);

    vk::PipelineColorBlendStateCreateInfo color_blend{};
    color_blend.setAttachments(blend_attachments);
    color_blend.attachmentCount = static_cast<std::uint32_t>(gbuffer_color_formats_.size());
    // Encima de la imagen HDR: mezcla por alfa en el color; su alfa (la
    // distancia de la superficie) se queda como estaba.
    vk::PipelineColorBlendAttachmentState overlay_blend = blend_attachment;
    overlay_blend.blendEnable = VK_TRUE;
    overlay_blend.srcColorBlendFactor = vk::BlendFactor::eSrcAlpha;
    overlay_blend.dstColorBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha;
    overlay_blend.colorBlendOp = vk::BlendOp::eAdd;
    overlay_blend.srcAlphaBlendFactor = vk::BlendFactor::eZero;
    overlay_blend.dstAlphaBlendFactor = vk::BlendFactor::eOne;
    overlay_blend.alphaBlendOp = vk::BlendOp::eAdd;
    if (overlay) color_blend.setAttachments(overlay_blend);

    const std::array<vk::DynamicState, 2> dynamic_states = {vk::DynamicState::eViewport,
                                                            vk::DynamicState::eScissor};
    vk::PipelineDynamicStateCreateInfo dynamic_state{};
    dynamic_state.setDynamicStates(dynamic_states);

    vk::PipelineRenderingCreateInfo rendering_info{};
    rendering_info.setColorAttachmentFormats(gbuffer_color_formats_);
    if (overlay) rendering_info.setColorAttachmentFormats(hdr_format_);
    rendering_info.depthAttachmentFormat = gbuffer_depth_format_;

    vk::GraphicsPipelineCreateInfo pipeline_info{};
    pipeline_info.pNext = &rendering_info;
    pipeline_info.setStages(stages);
    pipeline_info.pVertexInputState = &vertex_input;
    pipeline_info.pInputAssemblyState = &input_assembly;
    if (tessellated) pipeline_info.pTessellationState = &tessellation_state;
    pipeline_info.pViewportState = &viewport_state;
    pipeline_info.pRasterizationState = &rasterization;
    pipeline_info.pMultisampleState = &multisample;
    pipeline_info.pDepthStencilState = &depth_stencil;
    pipeline_info.pColorBlendState = &color_blend;
    pipeline_info.pDynamicState = &dynamic_state;
    pipeline_info.layout = *geometry_layout_;

    return compat::makeGraphicsPipeline(device, pipeline_info);
}

void SkinnedPass::createGlassPipeline(const VulkanDevice& device, vk::Format color_format,
                                      vk::Format depth_format) {
    // --- Set 2: lo que el vidrio necesita para reflejar la escena ---
    using Type = vk::DescriptorType;
    constexpr std::array<Type, kGlassBindingCount> kTypes = {
        Type::eUniformBuffer,        Type::eUniformBuffer,        Type::eUniformBuffer,
        Type::eCombinedImageSampler, Type::eCombinedImageSampler, Type::eCombinedImageSampler,
        Type::eCombinedImageSampler, Type::eCombinedImageSampler, Type::eCombinedImageSampler,
        Type::eCombinedImageSampler, Type::eStorageBuffer,        Type::eStorageBuffer,
        Type::eCombinedImageSampler, Type::eCombinedImageSampler, Type::eCombinedImageSampler};
    std::array<vk::DescriptorSetLayoutBinding, kGlassBindingCount> glass_bindings{};
    for (std::uint32_t i = 0; i < kGlassBindingCount; ++i) {
        glass_bindings[i].binding = i;
        glass_bindings[i].descriptorType = kTypes[i];
        glass_bindings[i].descriptorCount = 1;
        glass_bindings[i].stageFlags = vk::ShaderStageFlagBits::eFragment;
    }
    vk::DescriptorSetLayoutCreateInfo glass_set_info{};
    glass_set_info.setBindings(glass_bindings);
    glass_set_info.bindingCount = glassBindingCount();
    glass_set_layout_ = vk::raii::DescriptorSetLayout(device.handle(), glass_set_info);

    vk::PushConstantRange push_range{};
    push_range.stageFlags = vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment;
    push_range.size = sizeof(GpuSkinnedPush);

    // Set 3: la niebla de lo transparente (Cramion 3.0, transparent_fog.glsl).
    fog_layout_ = TransparentFog::createSetLayout(device);
    const std::array<vk::DescriptorSetLayout, 4> set_layouts = {
        *frame_set_layout_, *material_set_layout_, *glass_set_layout_, *fog_layout_};
    vk::PipelineLayoutCreateInfo layout_info{};
    layout_info.setSetLayouts(set_layouts);
    layout_info.setPushConstantRanges(push_range);
    glass_layout_ = vk::raii::PipelineLayout(device.handle(), layout_info);
    PipelineBatch::into(glass_pipeline_, [&] { return buildGlassPipeline(device, color_format, depth_format); });
}

void SkinnedPass::ensureGlassSurfacePipeline(const VulkanDevice& device) {
    if (*glass_surface_pipeline_ != nullptr || *glass_layout_ == nullptr) return;
    glass_surface_pipeline_ = buildGlassPipeline(device, kGlassSurfaceFormat, gbuffer_depth_format_, true);
}

vk::raii::Pipeline SkinnedPass::buildGlassPipeline(const VulkanDevice& device, vk::Format color_format,
                                                   vk::Format depth_format, bool surface) const {
    const vk::raii::ShaderModule vertex_module = shaders::loadModule(device, "skinned.vert.spv");
    const vk::raii::ShaderModule fragment_module =
        shaders::loadModule(device, surface ? "glass_surface.frag.spv" : "glass.frag.spv");
    const std::array<vk::PipelineShaderStageCreateInfo, 2> stages = {
        stage(vk::ShaderStageFlagBits::eVertex, vertex_module),
        stage(vk::ShaderStageFlagBits::eFragment, fragment_module)};

    const VertexLayout layout;
    vk::PipelineVertexInputStateCreateInfo vertex_input{};
    vertex_input.setVertexBindingDescriptions(layout.binding);
    vertex_input.setVertexAttributeDescriptions(layout.attributes);

    vk::PipelineInputAssemblyStateCreateInfo input_assembly{};
    input_assembly.topology = vk::PrimitiveTopology::eTriangleList;

    vk::PipelineViewportStateCreateInfo viewport_state{};
    viewport_state.viewportCount = 1;
    viewport_state.scissorCount = 1;

    // Los cristales son laminas: se ven por las dos caras.
    vk::PipelineRasterizationStateCreateInfo rasterization{};
    rasterization.polygonMode = vk::PolygonMode::eFill;
    rasterization.cullMode = vk::CullModeFlagBits::eNone;
    rasterization.frontFace = vk::FrontFace::eCounterClockwise;
    rasterization.lineWidth = 1.0f;

    vk::PipelineMultisampleStateCreateInfo multisample{};
    multisample.rasterizationSamples = vk::SampleCountFlagBits::e1;

    // Prueba contra lo opaco, sin escribir: el depth del G-buffer sigue
    // siendo el de las superficies que ilumino la pasada diferida. (La luna de
    // delante, en uno suyo.)
    vk::PipelineDepthStencilStateCreateInfo depth_stencil{};
    depth_stencil.depthTestEnable = VK_TRUE;
    depth_stencil.depthWriteEnable = surface ? VK_TRUE : VK_FALSE;
    depth_stencil.depthCompareOp = vk::CompareOp::eLessOrEqual;

    // resultado = reflejo + destino * transmitancia (alfa del shader). El alfa
    // del destino (distancia, para la sonda) no se toca.
    vk::PipelineColorBlendAttachmentState blend_attachment{};
    blend_attachment.blendEnable = VK_TRUE;
    blend_attachment.srcColorBlendFactor = vk::BlendFactor::eOne;
    blend_attachment.dstColorBlendFactor = vk::BlendFactor::eSrcAlpha;
    blend_attachment.colorBlendOp = vk::BlendOp::eAdd;
    blend_attachment.srcAlphaBlendFactor = vk::BlendFactor::eZero;
    blend_attachment.dstAlphaBlendFactor = vk::BlendFactor::eOne;
    blend_attachment.alphaBlendOp = vk::BlendOp::eAdd;
    blend_attachment.colorWriteMask = vk::ColorComponentFlagBits::eR |
                                      vk::ColorComponentFlagBits::eG |
                                      vk::ColorComponentFlagBits::eB;
    if (surface) {
        blend_attachment.blendEnable = VK_FALSE;
        blend_attachment.colorWriteMask |= vk::ColorComponentFlagBits::eA;
    }

    vk::PipelineColorBlendStateCreateInfo color_blend{};
    color_blend.setAttachments(blend_attachment);

    const std::array<vk::DynamicState, 2> dynamic_states = {vk::DynamicState::eViewport,
                                                            vk::DynamicState::eScissor};
    vk::PipelineDynamicStateCreateInfo dynamic_state{};
    dynamic_state.setDynamicStates(dynamic_states);

    vk::PipelineRenderingCreateInfo rendering_info{};
    rendering_info.setColorAttachmentFormats(color_format);
    rendering_info.depthAttachmentFormat = depth_format;

    vk::GraphicsPipelineCreateInfo pipeline_info{};
    pipeline_info.pNext = &rendering_info;
    pipeline_info.setStages(stages);
    pipeline_info.pVertexInputState = &vertex_input;
    pipeline_info.pInputAssemblyState = &input_assembly;
    pipeline_info.pViewportState = &viewport_state;
    pipeline_info.pRasterizationState = &rasterization;
    pipeline_info.pMultisampleState = &multisample;
    pipeline_info.pDepthStencilState = &depth_stencil;
    pipeline_info.pColorBlendState = &color_blend;
    pipeline_info.pDynamicState = &dynamic_state;
    pipeline_info.layout = *glass_layout_;

    return compat::makeGraphicsPipeline(device, pipeline_info);
}

vk::raii::Pipeline SkinnedPass::createOutlinePipeline(const VulkanDevice& device,
                                                      vk::Format depth_format,
                                                      bool visible_only, bool pick, bool game) const {
    // skinned.vert, igual que el G-buffer: la profundidad de la mascara sale
    // identica a la del G-buffer y la prueba "menor o igual" es exacta.
    const vk::raii::ShaderModule vertex_module = shaders::loadModule(device, "skinned.vert.spv");
    // (El picking usa el mismo pipeline con pick.frag y una imagen de IDs.)
    const vk::raii::ShaderModule fragment_module =
        shaders::loadModule(device, pick ? "pick.frag.spv" : game ? "game_outline_mask.frag.spv" : "outline_mask.frag.spv");
    const std::array<vk::PipelineShaderStageCreateInfo, 2> stages = {
        stage(vk::ShaderStageFlagBits::eVertex, vertex_module),
        stage(vk::ShaderStageFlagBits::eFragment, fragment_module)};

    const VertexLayout layout;
    vk::PipelineVertexInputStateCreateInfo vertex_input{};
    vertex_input.setVertexBindingDescriptions(layout.binding);
    vertex_input.setVertexAttributeDescriptions(layout.attributes);

    vk::PipelineInputAssemblyStateCreateInfo input_assembly{};
    input_assembly.topology = vk::PrimitiveTopology::eTriangleList;

    vk::PipelineViewportStateCreateInfo viewport_state{};
    viewport_state.viewportCount = 1;
    viewport_state.scissorCount = 1;

    vk::PipelineRasterizationStateCreateInfo rasterization{};
    rasterization.polygonMode = vk::PolygonMode::eFill;
    rasterization.cullMode = vk::CullModeFlagBits::eNone;
    rasterization.frontFace = vk::FrontFace::eCounterClockwise;
    rasterization.lineWidth = 1.0f;
    if (game && visible_only) {
        // Contornos de juego (RM-capas): la mascara va sin jitter y, con
        // escalado, contra la profundidad copiada a la resolucion de pantalla;
        // el G-buffer, con jitter. En superficies inclinadas la diferencia
        // daba por "tapados" pixeles que se ven (ruido en el modo Solo
        // tapado): un margen hacia la camara de unos pixeles de pendiente.
        rasterization.depthBiasEnable = VK_TRUE;
        rasterization.depthBiasConstantFactor = -1.0f;
        rasterization.depthBiasSlopeFactor = -2.5f;
    }

    vk::PipelineMultisampleStateCreateInfo multisample{};
    multisample.rasterizationSamples = vk::SampleCountFlagBits::e1;

    vk::PipelineDepthStencilStateCreateInfo depth_stencil{};
    depth_stencil.depthTestEnable = visible_only ? VK_TRUE : VK_FALSE;
    depth_stencil.depthWriteEnable = VK_FALSE;
    depth_stencil.depthCompareOp = vk::CompareOp::eLessOrEqual;

    vk::PipelineColorBlendAttachmentState blend_attachment{};
    blend_attachment.colorWriteMask =
        visible_only && !pick ? vk::ColorComponentFlagBits::eG : vk::ColorComponentFlagBits::eR;

    vk::PipelineColorBlendStateCreateInfo color_blend{};
    color_blend.setAttachments(blend_attachment);

    const std::array<vk::DynamicState, 2> dynamic_states = {vk::DynamicState::eViewport,
                                                            vk::DynamicState::eScissor};
    vk::PipelineDynamicStateCreateInfo dynamic_state{};
    dynamic_state.setDynamicStates(dynamic_states);

    const vk::Format color_format = pick ? kPickFormat : kOutlineMaskFormat;
    vk::PipelineRenderingCreateInfo rendering_info{};
    rendering_info.setColorAttachmentFormats(color_format);
    rendering_info.depthAttachmentFormat = depth_format;

    vk::GraphicsPipelineCreateInfo pipeline_info{};
    pipeline_info.pNext = &rendering_info;
    pipeline_info.setStages(stages);
    pipeline_info.pVertexInputState = &vertex_input;
    pipeline_info.pInputAssemblyState = &input_assembly;
    pipeline_info.pViewportState = &viewport_state;
    pipeline_info.pRasterizationState = &rasterization;
    pipeline_info.pMultisampleState = &multisample;
    pipeline_info.pDepthStencilState = &depth_stencil;
    pipeline_info.pColorBlendState = &color_blend;
    pipeline_info.pDynamicState = &dynamic_state;
    pipeline_info.layout = *geometry_layout_;

    return compat::makeGraphicsPipeline(device, pipeline_info);
}

vk::raii::Pipeline SkinnedPass::createShadowPipeline(const VulkanDevice& device,
                                                     vk::Format depth_format, bool depth_clamp,
                                                     float slope_bias, bool alpha_tested, bool tessellated,
                                                     const std::vector<std::uint32_t>* surface_vertex) const {
    // Con `surface_vertex`: la sombra de un .crshader con vertex()
    // (surface_shadow.vert ya montado y su surface_shadow.frag, que solo
    // recorta si el material lo pide).
    const auto load_vertex = [&]() {
        if (surface_vertex == nullptr) {
            return shaders::loadModule(device, tessellated ? "skinned_shadow_tess.vert.spv" : "skinned_shadow.vert.spv");
        }
        vk::ShaderModuleCreateInfo info{};
        info.setCode(*surface_vertex);
        vk::raii::ShaderModule module(device.handle(), info);
        shaders::nameModule(device, *module, "surface_shadow.vert (.crshader)");
        return module;
    };
    const vk::raii::ShaderModule vertex_module = load_vertex();
    const vk::raii::ShaderModule fragment_module =
        shaders::loadModule(device, surface_vertex != nullptr ? "surface_shadow.frag.spv" : "skinned_shadow.frag.spv");
    std::vector<vk::PipelineShaderStageCreateInfo> shadow_stages = {
        stage(vk::ShaderStageFlagBits::eVertex, vertex_module)};
    // Relieve teselado: la teselacion sube los vertices antes de proyectar.
    vk::raii::ShaderModule control_module{nullptr};
    vk::raii::ShaderModule evaluation_module{nullptr};
    if (tessellated) {
        control_module = shaders::loadModule(device, "skinned_shadow.tesc.spv");
        evaluation_module = shaders::loadModule(device, "skinned_shadow.tese.spv");
        shadow_stages.push_back(stage(vk::ShaderStageFlagBits::eTessellationControl, control_module));
        shadow_stages.push_back(stage(vk::ShaderStageFlagBits::eTessellationEvaluation, evaluation_module));
    }
    // Lo opaco: sin fragment shader (la profundidad la escribe la GPU).
    if (alpha_tested) shadow_stages.push_back(stage(vk::ShaderStageFlagBits::eFragment, fragment_module));
    vk::PipelineTessellationStateCreateInfo tessellation_state{};
    tessellation_state.patchControlPoints = 3;

    const VertexLayout layout;
    vk::PipelineVertexInputStateCreateInfo vertex_input{};
    vertex_input.setVertexBindingDescriptions(layout.binding);
    vertex_input.setVertexAttributeDescriptions(layout.attributes);

    vk::PipelineInputAssemblyStateCreateInfo input_assembly{};
    input_assembly.topology = tessellated ? vk::PrimitiveTopology::ePatchList : vk::PrimitiveTopology::eTriangleList;

    vk::PipelineViewportStateCreateInfo viewport_state{};
    viewport_state.viewportCount = 1;
    viewport_state.scissorCount = 1;

    // Sin descartar caras: la vegetacion y muchos objetos son planos de una
    // sola cara, y sin la cara trasera la luz los atravesaria.
    vk::PipelineRasterizationStateCreateInfo rasterization{};
    rasterization.polygonMode = vk::PolygonMode::eFill;
    rasterization.cullMode = vk::CullModeFlagBits::eNone;
    rasterization.frontFace = vk::FrontFace::eCounterClockwise;
    rasterization.lineWidth = 1.0f;
    rasterization.depthBiasEnable = VK_TRUE;
    rasterization.depthBiasConstantFactor = 0.6f;
    rasterization.depthBiasSlopeFactor = slope_bias;
    rasterization.depthClampEnable = depth_clamp ? VK_TRUE : VK_FALSE;

    vk::PipelineMultisampleStateCreateInfo multisample{};
    multisample.rasterizationSamples = vk::SampleCountFlagBits::e1;

    vk::PipelineDepthStencilStateCreateInfo depth_stencil{};
    depth_stencil.depthTestEnable = VK_TRUE;
    depth_stencil.depthWriteEnable = VK_TRUE;
    depth_stencil.depthCompareOp = vk::CompareOp::eLess;

    vk::PipelineColorBlendStateCreateInfo color_blend{};

    const std::array<vk::DynamicState, 2> dynamic_states = {vk::DynamicState::eViewport,
                                                            vk::DynamicState::eScissor};
    vk::PipelineDynamicStateCreateInfo dynamic_state{};
    dynamic_state.setDynamicStates(dynamic_states);

    vk::PipelineRenderingCreateInfo rendering_info{};
    rendering_info.depthAttachmentFormat = depth_format;

    vk::GraphicsPipelineCreateInfo pipeline_info{};
    pipeline_info.pNext = &rendering_info;
    pipeline_info.setStages(shadow_stages);
    pipeline_info.pVertexInputState = &vertex_input;
    pipeline_info.pInputAssemblyState = &input_assembly;
    if (tessellated) pipeline_info.pTessellationState = &tessellation_state;
    pipeline_info.pViewportState = &viewport_state;
    pipeline_info.pRasterizationState = &rasterization;
    pipeline_info.pMultisampleState = &multisample;
    pipeline_info.pDepthStencilState = &depth_stencil;
    pipeline_info.pColorBlendState = &color_blend;
    pipeline_info.pDynamicState = &dynamic_state;
    pipeline_info.layout = *shadow_layout_;

    return compat::makeGraphicsPipeline(device, pipeline_info);
}

vk::raii::Pipeline SkinnedPass::createWaterSolidPipeline(const VulkanDevice& device, vk::Format format) const {
    const vk::raii::ShaderModule vertex_module = shaders::loadModule(device, "skinned_shadow.vert.spv");
    const vk::raii::ShaderModule fragment_module = shaders::loadModule(device, "water_solid.frag.spv");
    const std::array<vk::PipelineShaderStageCreateInfo, 2> stages = {
        stage(vk::ShaderStageFlagBits::eVertex, vertex_module), stage(vk::ShaderStageFlagBits::eFragment, fragment_module)};
    const VertexLayout layout;
    vk::PipelineVertexInputStateCreateInfo vertex_input{};
    vertex_input.setVertexBindingDescriptions(layout.binding);
    vertex_input.setVertexAttributeDescriptions(layout.attributes);
    vk::PipelineInputAssemblyStateCreateInfo input_assembly{};
    input_assembly.topology = vk::PrimitiveTopology::eTriangleList;
    vk::PipelineViewportStateCreateInfo viewport_state{};
    viewport_state.viewportCount = 1;
    viewport_state.scissorCount = 1;
    // Las dos caras y sin profundidad: se suman (caras hacia arriba menos caras
    // hacia abajo) y, en el alfa, se queda la mas alta de las de debajo.
    vk::PipelineRasterizationStateCreateInfo rasterization{};
    rasterization.polygonMode = vk::PolygonMode::eFill;
    rasterization.cullMode = vk::CullModeFlagBits::eNone;
    rasterization.frontFace = vk::FrontFace::eCounterClockwise;
    rasterization.lineWidth = 1.0f;
    vk::PipelineMultisampleStateCreateInfo multisample{};
    multisample.rasterizationSamples = vk::SampleCountFlagBits::e1;
    vk::PipelineDepthStencilStateCreateInfo depth_stencil{};
    vk::PipelineColorBlendAttachmentState blend{};
    blend.blendEnable = VK_TRUE;
    blend.srcColorBlendFactor = vk::BlendFactor::eOne;
    blend.dstColorBlendFactor = vk::BlendFactor::eOne;
    blend.colorBlendOp = vk::BlendOp::eAdd;
    blend.srcAlphaBlendFactor = vk::BlendFactor::eOne;
    blend.dstAlphaBlendFactor = vk::BlendFactor::eOne;
    blend.alphaBlendOp = vk::BlendOp::eMax;
    blend.colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG | vk::ColorComponentFlagBits::eB |
                           vk::ColorComponentFlagBits::eA;
    vk::PipelineColorBlendStateCreateInfo color_blend{};
    color_blend.setAttachments(blend);
    const std::array<vk::DynamicState, 2> dynamic_states = {vk::DynamicState::eViewport, vk::DynamicState::eScissor};
    vk::PipelineDynamicStateCreateInfo dynamic_state{};
    dynamic_state.setDynamicStates(dynamic_states);
    vk::PipelineRenderingCreateInfo rendering_info{};
    rendering_info.setColorAttachmentFormats(format);
    vk::GraphicsPipelineCreateInfo pipeline_info{};
    pipeline_info.pNext = &rendering_info;
    pipeline_info.setStages(stages);
    pipeline_info.pVertexInputState = &vertex_input;
    pipeline_info.pInputAssemblyState = &input_assembly;
    pipeline_info.pViewportState = &viewport_state;
    pipeline_info.pRasterizationState = &rasterization;
    pipeline_info.pMultisampleState = &multisample;
    pipeline_info.pDepthStencilState = &depth_stencil;
    pipeline_info.pColorBlendState = &color_blend;
    pipeline_info.pDynamicState = &dynamic_state;
    pipeline_info.layout = *shadow_layout_;
    return compat::makeGraphicsPipeline(device, pipeline_info);
}

vk::raii::Pipeline SkinnedPass::createMeshShadowPipeline(const VulkanDevice& device, vk::Format depth_format,
                                                         bool depth_clamp) const {
    const vk::raii::ShaderModule task_module = shaders::loadModule(device, "shadow_meshlet.task.spv");
    const vk::raii::ShaderModule mesh_module = shaders::loadModule(device, "shadow_meshlet.mesh.spv");
    const std::array<vk::PipelineShaderStageCreateInfo, 2> stages = {
        stage(vk::ShaderStageFlagBits::eTaskEXT, task_module), stage(vk::ShaderStageFlagBits::eMeshEXT, mesh_module)};

    vk::PipelineViewportStateCreateInfo viewport_state{};
    viewport_state.viewportCount = 1;
    viewport_state.scissorCount = 1;

    // Igual que la de las cascadas de solo profundidad (createShadowPipeline).
    vk::PipelineRasterizationStateCreateInfo rasterization{};
    rasterization.polygonMode = vk::PolygonMode::eFill;
    rasterization.cullMode = vk::CullModeFlagBits::eNone;
    rasterization.frontFace = vk::FrontFace::eCounterClockwise;
    rasterization.lineWidth = 1.0f;
    rasterization.depthBiasEnable = VK_TRUE;
    rasterization.depthBiasConstantFactor = 0.6f;
    rasterization.depthBiasSlopeFactor = 1.1f;
    rasterization.depthClampEnable = depth_clamp ? VK_TRUE : VK_FALSE;

    vk::PipelineMultisampleStateCreateInfo multisample{};
    multisample.rasterizationSamples = vk::SampleCountFlagBits::e1;

    vk::PipelineDepthStencilStateCreateInfo depth_stencil{};
    depth_stencil.depthTestEnable = VK_TRUE;
    depth_stencil.depthWriteEnable = VK_TRUE;
    depth_stencil.depthCompareOp = vk::CompareOp::eLess;

    vk::PipelineColorBlendStateCreateInfo color_blend{};
    const std::array<vk::DynamicState, 2> dynamic_states = {vk::DynamicState::eViewport, vk::DynamicState::eScissor};
    vk::PipelineDynamicStateCreateInfo dynamic_state{};
    dynamic_state.setDynamicStates(dynamic_states);

    vk::PipelineRenderingCreateInfo rendering_info{};
    rendering_info.depthAttachmentFormat = depth_format;

    // Con mesh shaders no hay entrada de vertices ni ensamblado.
    vk::GraphicsPipelineCreateInfo pipeline_info{};
    pipeline_info.pNext = &rendering_info;
    pipeline_info.setStages(stages);
    pipeline_info.pViewportState = &viewport_state;
    pipeline_info.pRasterizationState = &rasterization;
    pipeline_info.pMultisampleState = &multisample;
    pipeline_info.pDepthStencilState = &depth_stencil;
    pipeline_info.pColorBlendState = &color_blend;
    pipeline_info.pDynamicState = &dynamic_state;
    pipeline_info.layout = *mesh_shadow_layout_;
    return compat::makeGraphicsPipeline(device, pipeline_info);
}

vk::raii::Pipeline SkinnedPass::createMeshGeometryPipeline(const VulkanDevice& device) const {
    const vk::raii::ShaderModule task_module = shaders::loadModule(device, "gbuffer_meshlet.task.spv");
    const vk::raii::ShaderModule mesh_module = shaders::loadModule(device, "gbuffer_meshlet.mesh.spv");
    const vk::raii::ShaderModule fragment_module = shaders::loadModule(device, "skinned.frag.spv");
    const std::array<vk::PipelineShaderStageCreateInfo, 3> stages = {
        stage(vk::ShaderStageFlagBits::eTaskEXT, task_module), stage(vk::ShaderStageFlagBits::eMeshEXT, mesh_module),
        stage(vk::ShaderStageFlagBits::eFragment, fragment_module)};

    vk::PipelineViewportStateCreateInfo viewport_state{};
    viewport_state.viewportCount = 1;
    viewport_state.scissorCount = 1;

    // El mismo estado que buildGeometryPipeline (relleno, doble cara).
    vk::PipelineRasterizationStateCreateInfo rasterization{};
    rasterization.polygonMode = vk::PolygonMode::eFill;
    rasterization.cullMode = vk::CullModeFlagBits::eNone;
    rasterization.frontFace = vk::FrontFace::eCounterClockwise;
    rasterization.lineWidth = 1.0f;

    vk::PipelineMultisampleStateCreateInfo multisample{};
    multisample.rasterizationSamples = vk::SampleCountFlagBits::e1;

    vk::PipelineDepthStencilStateCreateInfo depth_stencil{};
    depth_stencil.depthTestEnable = VK_TRUE;
    depth_stencil.depthWriteEnable = VK_TRUE;
    depth_stencil.depthCompareOp = vk::CompareOp::eLess;

    vk::PipelineColorBlendAttachmentState blend_attachment{};
    blend_attachment.colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                                      vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA;
    std::vector<vk::PipelineColorBlendAttachmentState> blend_attachments(gbuffer_color_formats_.size(),
                                                                         blend_attachment);
    vk::PipelineColorBlendStateCreateInfo color_blend{};
    color_blend.setAttachments(blend_attachments);

    const std::array<vk::DynamicState, 2> dynamic_states = {vk::DynamicState::eViewport, vk::DynamicState::eScissor};
    vk::PipelineDynamicStateCreateInfo dynamic_state{};
    dynamic_state.setDynamicStates(dynamic_states);

    vk::PipelineRenderingCreateInfo rendering_info{};
    rendering_info.setColorAttachmentFormats(gbuffer_color_formats_);
    rendering_info.depthAttachmentFormat = gbuffer_depth_format_;

    vk::GraphicsPipelineCreateInfo pipeline_info{};
    pipeline_info.pNext = &rendering_info;
    pipeline_info.setStages(stages);
    pipeline_info.pViewportState = &viewport_state;
    pipeline_info.pRasterizationState = &rasterization;
    pipeline_info.pMultisampleState = &multisample;
    pipeline_info.pDepthStencilState = &depth_stencil;
    pipeline_info.pColorBlendState = &color_blend;
    pipeline_info.pDynamicState = &dynamic_state;
    pipeline_info.layout = *mesh_geometry_layout_;
    return compat::makeGraphicsPipeline(device, pipeline_info);
}

void SkinnedPass::destroy() {
    psx_pipelines_ = PsxPipelines{};
    psx_ = false;
    psx_tried_ = psx_ready_ = {};
    for (vk::raii::Pipeline& pipeline : shadow_tess_pipelines_) pipeline = nullptr;
    geometry_tess_pipeline_ = nullptr;
    mesh_geometry_pipeline_ = nullptr;
    mesh_geometry_layout_ = nullptr;
    mesh_draw_set_layout_ = nullptr;
    mesh_shadow_pipeline_ = nullptr;
    mesh_shadow_layout_ = nullptr;
    meshlet_set_layout_ = nullptr;
    outline_visible_pipeline_ = nullptr;
    pick_pipeline_ = nullptr;
    game_outline_silhouette_pipeline_ = nullptr;
    game_outline_visible_pipeline_ = nullptr;
    outline_silhouette_pipeline_ = nullptr;
    glass_pipeline_ = nullptr;
    glass_surface_pipeline_ = nullptr;
    glass_layout_ = nullptr;
    glass_set_layout_ = nullptr;
    fog_layout_ = nullptr;
    local_shadow_opaque_pipeline_ = nullptr;
    shadow_opaque_pipeline_ = nullptr;
    local_shadow_pipeline_ = nullptr;
    shadow_pipeline_ = nullptr;
    morph_pipeline_ = nullptr;
    morph_layout_ = nullptr;
    morph_frame_set_layout_ = nullptr;
    morph_model_set_layout_ = nullptr;
    shadow_layout_ = nullptr;
    geometry_pipeline_ = nullptr;
    // La de los opacos sin discard (early-Z) tambien: si queda viva, su
    // destructor la libera al salir de main con el dispositivo ya destruido
    // (lee la tabla de funciones liberada: 0xc0000005 al cerrar el juego).
    geometry_opaque_pipeline_ = nullptr;
    geometry_lite_pipeline_ = nullptr;
    geometry_opaque_lite_pipeline_ = nullptr;
    geometry_wire_pipeline_ = nullptr;
    wire_overlay_pipeline_ = nullptr;
    geometry_layout_ = nullptr;
    material_set_layout_ = nullptr;
    frame_set_layout_ = nullptr;
    dummy_lightmap_uvs_.destroy();
    sampler_ = nullptr;
}

void SkinnedPass::createMorphPipeline(const VulkanDevice& device) {
    // Modo compatible: en la CPU (VulkanRendererMorph.cpp), sin compute.
    if (compat::lite()) return;
    const auto storageLayout = [&](std::uint32_t count) {
        std::vector<vk::DescriptorSetLayoutBinding> bindings(count);
        for (std::uint32_t i = 0; i < count; ++i) {
            bindings[i].binding = i;
            bindings[i].descriptorType = vk::DescriptorType::eStorageBuffer;
            bindings[i].descriptorCount = 1;
            bindings[i].stageFlags = vk::ShaderStageFlagBits::eCompute;
        }
        vk::DescriptorSetLayoutCreateInfo info{};
        info.setBindings(bindings);
        return vk::raii::DescriptorSetLayout(device.handle(), info);
    };
    try {
        morph_model_set_layout_ = storageLayout(3);
        morph_frame_set_layout_ = storageLayout(3);
        const std::array<vk::DescriptorSetLayout, 2> sets = {*morph_model_set_layout_, *morph_frame_set_layout_};
        const vk::PushConstantRange push{vk::ShaderStageFlagBits::eCompute, 0, kMorphPushSize};
        vk::PipelineLayoutCreateInfo layout_info{};
        layout_info.setSetLayouts(sets);
        layout_info.setPushConstantRanges(push);
        morph_layout_ = vk::raii::PipelineLayout(device.handle(), layout_info);
        const vk::raii::ShaderModule module = shaders::loadModule(device, "morph.comp.spv");
        vk::ComputePipelineCreateInfo pipeline_info{};
        pipeline_info.stage.stage = vk::ShaderStageFlagBits::eCompute;
        pipeline_info.stage.module = *module;
        pipeline_info.stage.pName = "main";
        pipeline_info.layout = *morph_layout_;
        const PipelineBatch::Optional optional;
        PipelineBatch::into(morph_pipeline_, [&] { return compat::makeComputePipeline(device, pipeline_info); });
    } catch (const std::exception& e) {
        // Sin el compute las formas van por la CPU (como en el modo compatible).
        std::cerr << "[Vulkan] Formas de mezcla: sin morph.comp (" << e.what() << "); se aplican en la CPU\n";
        morph_pipeline_ = nullptr;
    }
}

std::uint32_t SkinnedPass::frameBindingCount() {
    return compat::lite() ? kCloseDetailBinding : kFrameBindingCount;
}

std::uint32_t SkinnedPass::materialBindingCount() {
    return compat::lite() ? kMaterialTextureCount : kMaterialBindingCount;
}

std::uint32_t SkinnedPass::glassBindingCount() {
    // Modo compatible: hasta el 7 (la unica sonda colocada del frame).
    return compat::lite() ? kGlassSinglePlacedProbeBinding + 1 : kGlassBindingCount;
}

}  // namespace cramion::gfx
