#ifndef CRAMION_VK_SKINNED_PASS_H
#define CRAMION_VK_SKINNED_PASS_H

#include "CramionFX/asset/Model.h"
#include "CramionFX/core/Math.h"
#include "CramionFX/vk/TextureFiltering.h"
#include "CramionFX/vk/VulkanBuffer.h"
#include "CramionFX/vk/VulkanCommon.h"

#include <array>
#include <cstdint>
#include <vector>

namespace cramion::gfx {

class GBuffer;
class VulkanDevice;

// Sombra de un .crshader con vertex() (surface_shadow.vert/.frag): mismo
// layout que la de siempre (shadowLayout, cuya push constant mide lo mayor de
// esta y GpuSkinnedShadowPush: 128 bytes, el minimo de Vulkan). vertex()
// trabaja en el mundo, asi que la luz y el modelo van por separado (el modelo
// en 3 filas: la cuarta es siempre 0, 0, 0, 1).
struct GpuSurfaceShadowPush {
    core::Mat4 light_view_projection = core::Mat4::identity();
    std::uint32_t bone_offset = 0;
    float alpha_factor = 1.0f;
    std::uint32_t pick_id = 0;  // bloque de propiedades del material
    std::uint32_t flags = kOpacityMask;  // kAlphaTested y la opacidad de la instancia (bits 8-15)
    core::Vec4 model_rows[3]{};
    static constexpr std::uint32_t kAlphaTested = 1u;
    // Opacidad por instancia (MeshRenderer.alpha) en 0..255; 255 = opaco (no
    // cabe un float mas: la push constant ya mide 128). surface_shadow.frag
    // la disuelve con el tramado de skinned_shadow.frag.
    static constexpr std::uint32_t kOpacityShift = 8;
    static constexpr std::uint32_t kOpacityMask = 0xFFu << kOpacityShift;
    // El modelo trae color de vertice (set 1, binding 11): VERTEX_COLOR en el
    // vertex() de la sombra, como en surface.vert.
    static constexpr std::uint32_t kVertexColor = 2u;
};
static_assert(sizeof(GpuSurfaceShadowPush) == 128, "GpuSurfaceShadowPush debe coincidir con surface_shadow.vert");

// Pipelines de los modelos con esqueleto (animacion por skinning en la GPU).
//
// Los huesos van en un STORAGE buffer, no en un uniform buffer:
//
//   layout(std430) readonly buffer Bones { mat4 bones[]; };
//
// Un uniform buffer obliga a fijar el tamano del array en el shader (y tiene
// un limite de 64 KB, unas 1000 matrices en el mejor caso). El storage buffer
// es un array de longitud variable limitado solo por la memoria: un modelo
// puede tener tantos huesos como quiera, y todos los modelos de la escena
// comparten el mismo buffer, cada instancia a partir de su `bone_offset`.
//
// Recursos:
//   set 0, binding 0 -> uniform buffer de camara
//   set 0, binding 1 -> storage buffer de matrices de hueso (por frame)
//   set 1, binding 0 -> albedo (color base)
//   set 1, binding 1 -> metal/rugosidad (glTF: B = metal, G = rugosidad)
//   set 1, binding 2 -> normal map (espacio tangente)
//   set 1, binding 3 -> oclusion ambiental
//   set 1, binding 4 -> emision
//   set 1, 5..8      -> texturas propias de los shaders de superficie (blancas si no)
//   set 1, binding 9 -> uniform: repeticion y desplazamiento de las UV (tiling)
//   set 0, binding 5 -> propiedades de los shaders de superficie (storage, por frame)
//   set 0, binding 7 -> atlas de lightmaps (array 2D), binding 8 -> sus registros
//   set 1, binding 10 -> UV de lightmap del modelo (storage, una por vertice)
//   push constant    -> modelo, color base y primer hueso de la instancia
//
// Hay tres pipelines: la de G-buffer y dos de sombras, una para las cascadas
// (con depth clamp) y otra para las luces locales (sin el). Las de sombras
// recortan por alfa con la textura del material (hojas, rejas).
//
// Y una cuarta para el vidrio (glass.frag): forward, sobre la imagen HDR ya
// iluminada, con el depth del G-buffer solo para la prueba. Su set 2 trae lo
// que necesita para reflejar la escena (ver glassSetLayout).
class SkinnedPass {
public:
    void create(const VulkanDevice& device, const GBuffer& gbuffer, vk::Format shadow_format,
                vk::Format hdr_format);
    void destroy();

    const vk::raii::DescriptorSetLayout& frameSetLayout() const { return frame_set_layout_; }
    // Texturas por material, en el orden de los bindings del set 1: las 5 del
    // PBR y 4 mas para los shaders de superficie del usuario.
    static constexpr std::uint32_t kMaterialTextureCount = 5;
    static constexpr std::uint32_t kCustomTextureCount = 4;
    static constexpr std::uint32_t kMaterialBindingCount = kMaterialTextureCount + kCustomTextureCount;
    // Los que existen de verdad: en el modo compatible (VulkanCompat.h) solo las
    // 5 texturas PBR (sin shaders de superficie del usuario: 16 texturas por
    // shader como mucho).
    static std::uint32_t materialBindingCount();
    // Uniform buffer con la repeticion (xy) y el desplazamiento (zw) de las UV
    // del material (tiling del .crmat): un vec4. Detras de las texturas y con
    // el mismo numero tambien en el modo compatible (alli faltan 5..8).
    static constexpr std::uint32_t kMaterialUvBinding = kMaterialBindingCount;
    // Bindings del set del vidrio: en el modo compatible 0..7 (el 7, la unica
    // sonda colocada del frame), sin el otro cubo de la camara, la luz
    // volumetrica, los clusteres ni el array de cubos.
    static std::uint32_t glassBindingCount();
    // Propiedades (vec4) de un material con shader propio.
    static constexpr std::uint32_t kSurfaceParamCount = static_cast<std::uint32_t>(asset::kSurfaceParamCount);
    // Set 0: 0..6 de siempre, 7 = atlas de lightmaps, 8 = sus registros, 9 =
    // los decals (GpuDecalBuffer; el 4 es su atlas), 10 = el pipeline PSX
    // (GpuPsx), 11 = el detalle de cerca (el ultimo: el modo compatible no lo
    // tiene, frameBindingCount).
    static constexpr std::uint32_t kFrameBindingCount = 12;
    static std::uint32_t frameBindingCount();
    static constexpr std::uint32_t kCloseDetailBinding = 11;
    static constexpr std::uint32_t kPsxBinding = 10;
    static constexpr std::uint32_t kDecalBufferBinding = 9;
    // Set 1: las UV de lightmap del modelo (storage buffer, vertices y mesh shader).
    static constexpr std::uint32_t kLightmapUvBinding = 10;  // (el 9 es el tiling del material: kMaterialUvBinding)
    // Set 1: el color de vertice del modelo (RGBA8 por vertice, storage
    // buffer, vertices y mesh shader). Sin el, el ficticio de las UV de
    // lightmap (no se lee: su material no lleva kFlagVertexColor).
    static constexpr std::uint32_t kVertexColorBinding = 11;
    // Para los modelos sin UV2: un solo 0xFFFFFFFF (el shader no lo lee: su
    // material no lleva kFlagLightmap; el binding tiene que existir).
    const VulkanBuffer& dummyLightmapUvs() const { return dummy_lightmap_uvs_; }

    const vk::raii::DescriptorSetLayout& materialSetLayout() const { return material_set_layout_; }
    const vk::raii::Sampler& sampler() const { return sampler_; }
    // Filtrado de las texturas de los materiales (anisotropico y sesgo de los
    // mips). Con la pasada creada rehace el sampler y devuelve true: los
    // modelos tienen que volver a escribir sus sets (SkinnedModel::refreshSampler),
    // con la GPU parada. Antes de create solo lo guarda.
    bool setTextureFiltering(const VulkanDevice& device, const TextureFiltering& filtering);
    const TextureFiltering& textureFiltering() const { return filtering_; }
    // Sube con cada sampler nuevo (un handle destruido se puede reutilizar:
    // comparar handles no basta para saber si un set es de antes).
    std::uint64_t samplerRevision() const { return sampler_revision_; }

    // --- Pipeline PSX (RenderPipeline.h) ---
    // Con `psx`, las pipelines de aqui abajo (geometria, lineas encima, vidrio,
    // contornos y picking) son su version, que se crea la primera vez. Todas a
    // la vez: con los vertices en la rejilla, la que no lo estuviera no casaria
    // con la profundidad de las demas. false si no se pudieron crear.
    bool setPsx(const VulkanDevice& device, bool psx);
    // Crea las de una parte (0..kPsxParts - 1), si no estaban. Las partes, cada una
    // en su hilo si se quiere, mientras aqui no se dibuje con el PSX.
    static constexpr int kPsxParts = 3;
    void preparePsx(const VulkanDevice& device, int part);
    bool psx() const { return psx_; }

    const vk::raii::Pipeline& geometryPipeline() const { return psx_ ? psx_pipelines_.geometry : geometry_pipeline_; }
    // La misma sin el recorte por alfa (skinned.frag sin discard: early-Z),
    // para los materiales opacos. La de siempre si no se pudo crear.
    const vk::raii::Pipeline& geometryOpaquePipeline() const {
        if (psx_) return psx_pipelines_.opaque;
        return *geometry_opaque_pipeline_ ? geometry_opaque_pipeline_ : geometry_pipeline_;
    }
    // Ligeras (movil en Baja): skinned.frag con kSurfaceLite (gbuffer_surface.glsl:
    // sin lluvia, nieve, fuego ni otono). Las de siempre si no se pudieron crear.
    const vk::raii::Pipeline& geometryLitePipeline() const {
        if (psx_) return psx_pipelines_.geometry;
        return *geometry_lite_pipeline_ ? geometry_lite_pipeline_ : geometry_pipeline_;
    }
    const vk::raii::Pipeline& geometryOpaqueLitePipeline() const {
        if (psx_) return psx_pipelines_.opaque;
        return *geometry_opaque_lite_pipeline_ ? geometry_opaque_lite_pipeline_ : geometryOpaquePipeline();
    }
    // Wireframe: la misma geometria en lineas (G-buffer). Sin soporte de la
    // GPU, la normal.
    const vk::raii::Pipeline& geometryWirePipeline() const {
        return *geometry_wire_pipeline_ ? geometry_wire_pipeline_ : geometry_pipeline_;
    }
    // Lit + Wireframe: lineas negras encima de la imagen HDR ya iluminada.
    const vk::raii::Pipeline& wireOverlayPipeline() const {
        return psx_ ? psx_pipelines_.wire_overlay : wire_overlay_pipeline_;
    }
    // Pipeline de un shader de superficie del usuario (surface.vert/.frag con
    // su codigo, ya en SPIR-V): el mismo layout y estado que la geometria.
    // `transparent` (domain transparent, surface_forward.frag): el layout y el
    // estado del vidrio (glassLayout, imagen HDR, profundidad sin escribir) con
    // mezcla premultiplicada.
    vk::raii::Pipeline createSurfacePipeline(const VulkanDevice& device, const std::vector<std::uint32_t>& vertex_spirv,
                                             const std::vector<std::uint32_t>& fragment_spirv,
                                             bool transparent = false) const;
    // Sombra de un shader de superficie con vertex() (surface_shadow.vert con
    // su codigo y surface_shadow.frag): mismo layout y estado que
    // shadowPipeline (local = el de las luces locales). Push: GpuSurfaceShadowPush.
    vk::raii::Pipeline createSurfaceShadowPipeline(const VulkanDevice& device,
                                                   const std::vector<std::uint32_t>& vertex_spirv, bool local) const;
    const vk::raii::PipelineLayout& geometryLayout() const { return geometry_layout_; }
    // Etapas de la push constant de la geometria (con las de teselacion si
    // la GPU la tiene): todas las llamadas con geometryLayout() las usan.
    vk::ShaderStageFlags geometryPushStages() const { return geometry_push_stages_; }

    // --- Relieve teselado (materiales con kFlagTessellation) ---
    // Sin soporte de la GPU no hay pipelines: esos materiales usan el parallax.
    bool tessellationEnabled() const { return tessellation_; }
    const vk::raii::Pipeline& geometryTessPipeline() const { return geometry_tess_pipeline_; }
    const vk::raii::Pipeline& shadowTessPipeline(bool local, bool alpha_tested) const {
        return shadow_tess_pipelines_[(local ? 2 : 0) + (alpha_tested ? 1 : 0)];
    }
    vk::ShaderStageFlags shadowPushStages() const { return shadow_push_stages_; }

    // Sombras de las cascadas (con depth clamp) y de las luces locales. Cada
    // una en dos versiones: con recorte por alfa (hojas, rejas: lee la
    // textura y descarta) y de solo profundidad, sin fragment shader, para
    // todo lo opaco. La de solo profundidad es mucho mas barata: la GPU
    // escribe el depth sin ejecutar nada por pixel y descarta lo tapado
    // antes (early-z), cosa que el discard impide.
    const vk::raii::Pipeline& shadowPipeline(bool alpha_tested) const {
        return alpha_tested ? shadow_pipeline_ : shadow_opaque_pipeline_;
    }
    const vk::raii::Pipeline& localShadowPipeline(bool alpha_tested) const {
        return alpha_tested ? local_shadow_pipeline_ : local_shadow_opaque_pipeline_;
    }
    const vk::raii::PipelineLayout& shadowLayout() const { return shadow_layout_; }
    // Lo solido visto desde arriba para el agua (water_solid.frag, color
    // `format`): los vertices y el layout de las sombras (shadowLayout).
    vk::raii::Pipeline createWaterSolidPipeline(const VulkanDevice& device, vk::Format format) const;

    // --- Mesh shaders (VK_EXT_mesh_shader) ---
    // Activos si la GPU los tiene (CRAMION_NO_MESH=1 los apaga para comparar).
    bool meshShadersEnabled() const { return mesh_shaders_; }
    // Set de los meshlets de un modelo (meshlet_common.glsl): 0 vertices,
    // 1 meshlets, 2 vertices de cada meshlet, 3 triangulos.
    const vk::raii::DescriptorSetLayout& meshletSetLayout() const { return meshlet_set_layout_; }
    // Sombras de las cascadas con task + mesh shader, solo profundidad (lo
    // opaco de los escenarios): set 0 (huesos) y set 1 (meshlets).
    const vk::raii::Pipeline& meshShadowPipeline() const { return mesh_shadow_pipeline_; }
    const vk::raii::PipelineLayout& meshShadowLayout() const { return mesh_shadow_layout_; }
    // G-buffer con task + mesh shader (gbuffer_meshlet.*) y skinned.frag:
    // set 0 y 1 como la geometria, set 2 los meshlets, set 3 los comandos y
    // contadores del culling (meshDrawSetLayout).
    const vk::raii::DescriptorSetLayout& meshDrawSetLayout() const { return mesh_draw_set_layout_; }
    const vk::raii::Pipeline& meshGeometryPipeline() const { return mesh_geometry_pipeline_; }
    const vk::raii::PipelineLayout& meshGeometryLayout() const { return mesh_geometry_layout_; }

    // Set 2 del vidrio: 0 camara, 1 luces, 2 cascadas (datos), 3 mapa de las
    // cascadas, 4 profundidad, 5 imagen HDR sin vidrio, 6 entorno IBL,
    // 7 y 8 cubos de la sonda de reflexion, 9 luz volumetrica (la usa el agua),
    // 10 y 11 las luces por clusteres (light_clusters.glsl; no en el modo
    // compatible, que se queda en los 8 primeros), 12 el array de cubos de las
    // sondas de reflexion colocadas (placed_probes.glsl; lo escribe
    // VulkanRenderer::writePlacedProbeDescriptors), 13 y 14 el reflejo por
    // rayos de la luna de delante y su profundidad (VulkanRendererGlass.cpp).
    // En el modo compatible el 7 es la unica sonda colocada del frame
    // (VulkanRenderer::bindCompatPlacedProbe).
    static constexpr std::uint32_t kGlassBindingCount = 15;
    static constexpr std::uint32_t kGlassClusterBinding = 10;
    static constexpr std::uint32_t kGlassPlacedProbeBinding = 12;
    static constexpr std::uint32_t kGlassSinglePlacedProbeBinding = 7;
    static constexpr std::uint32_t kGlassTracedBinding = 13;
    const vk::raii::DescriptorSetLayout& glassSetLayout() const { return glass_set_layout_; }
    const vk::raii::Pipeline& glassPipeline() const { return psx_ ? psx_pipelines_.glass : glass_pipeline_; }
    // La luna de delante de cada pixel (glass_surface.frag), de donde salen los
    // rayos de su reflejo. Con el layout del vidrio; se crea la primera vez que
    // hace falta (solo con trazado de rayos).
    static constexpr vk::Format kGlassSurfaceFormat = vk::Format::eR16G16B16A16Sfloat;
    void ensureGlassSurfacePipeline(const VulkanDevice& device);
    const vk::raii::Pipeline& glassSurfacePipeline() const { return glass_surface_pipeline_; }

    // Mascara del contorno de seleccion (outline_mask.frag, formato
    // kOutlineMaskFormat), con el layout de la geometria: `visible_only` =
    // false dibuja la silueta entera en R (sin prueba de profundidad), true
    // solo lo que se ve en G (prueba contra el depth del G-buffer, sin
    // escribirlo).
    static constexpr vk::Format kOutlineMaskFormat = vk::Format::eR8G8Unorm;
    const vk::raii::Pipeline& outlineMaskPipeline(bool visible_only) const {
        if (psx_) return psx_pipelines_.outline[visible_only ? 1 : 0];
        return visible_only ? outline_visible_pipeline_ : outline_silhouette_pipeline_;
    }
    // Contornos de juego (game_outline_mask.frag): igual, pero cada objeto
    // escribe pick_id / 255 (su estilo + 1) en vez de 1 (RM-capas).
    const vk::raii::Pipeline& gameOutlineMaskPipeline(bool visible_only) const {
        if (psx_) return psx_pipelines_.game_outline[visible_only ? 1 : 0];
        return visible_only ? game_outline_visible_pipeline_ : game_outline_silhouette_pipeline_;
    }
    const vk::raii::PipelineLayout& glassLayout() const { return glass_layout_; }

    // Picking por ID (pick.frag): escribe GpuSkinnedPush::pick_id en una
    // imagen kPickFormat donde el objeto es lo que se ve (prueba "menor o
    // igual" contra el depth del G-buffer, con la misma cuenta de vertices).
    static constexpr vk::Format kPickFormat = vk::Format::eR32Uint;
    const vk::raii::Pipeline& pickPipeline() const { return psx_ ? psx_pipelines_.pick : pick_pipeline_; }

    // --- Formas de mezcla (morph.comp) ---
    // Compute que deforma los vertices de una instancia con sus pesos
    // (VulkanRendererMorph.cpp). Set 0 = el del modelo (SkinnedModel::morphSet:
    // vertices de reposo, tramos y entradas), set 1 = el del frame (pesos,
    // vertices por instancia y buffer de huesos). Sin el (modo compatible o
    // si no se pudo crear) las formas se aplican en la CPU.
    bool morphEnabled() const { return *morph_pipeline_ != nullptr; }
    const vk::raii::DescriptorSetLayout& morphModelSetLayout() const { return morph_model_set_layout_; }
    const vk::raii::DescriptorSetLayout& morphFrameSetLayout() const { return morph_frame_set_layout_; }
    const vk::raii::PipelineLayout& morphLayout() const { return morph_layout_; }
    const vk::raii::Pipeline& morphPipeline() const { return morph_pipeline_; }
    // Push constant de morph.comp (6 uint).
    static constexpr std::uint32_t kMorphPushSize = 6 * sizeof(std::uint32_t);

private:
    void createMorphPipeline(const VulkanDevice& device);
    vk::raii::DescriptorSetLayout morph_model_set_layout_{nullptr};
    vk::raii::DescriptorSetLayout morph_frame_set_layout_{nullptr};
    vk::raii::PipelineLayout morph_layout_{nullptr};
    vk::raii::Pipeline morph_pipeline_{nullptr};

    void createGeometryPipeline(const VulkanDevice& device, const GBuffer& gbuffer);
    enum class GeometryVariant { Fill, Wire, WireOverlay };
    vk::raii::Pipeline buildGeometryPipeline(const VulkanDevice& device, const vk::raii::ShaderModule& vertex_module,
                                             const vk::raii::ShaderModule& fragment_module,
                                             GeometryVariant variant = GeometryVariant::Fill,
                                             const vk::raii::ShaderModule* tess_control = nullptr,
                                             const vk::raii::ShaderModule* tess_evaluation = nullptr,
                                             bool alpha_cutout = true, bool lite = false) const;
    void createGlassPipeline(const VulkanDevice& device, vk::Format color_format,
                             vk::Format depth_format);
    // La pipeline del vidrio, con el layout ya creado. `surface`: la que solo
    // guarda la luna de delante (glass_surface.frag), con su profundidad.
    vk::raii::Pipeline buildGlassPipeline(const VulkanDevice& device, vk::Format color_format,
                                          vk::Format depth_format, bool surface = false) const;
    vk::raii::Pipeline createOutlinePipeline(const VulkanDevice& device, vk::Format depth_format,
                                             bool visible_only, bool pick = false, bool game = false) const;
    vk::raii::Pipeline createShadowPipeline(const VulkanDevice& device, vk::Format depth_format,
                                            bool depth_clamp, float slope_bias,
                                            bool alpha_tested, bool tessellated = false,
                                            const std::vector<std::uint32_t>* surface_vertex = nullptr) const;
    vk::raii::Pipeline createMeshShadowPipeline(const VulkanDevice& device, vk::Format depth_format,
                                                bool depth_clamp) const;

    bool mesh_shaders_ = false;
    bool tessellation_ = false;
    vk::ShaderStageFlags geometry_push_stages_{};
    vk::ShaderStageFlags shadow_push_stages_{};
    vk::raii::Pipeline geometry_tess_pipeline_{nullptr};
    // Cascadas / luces locales x opaco / recortado.
    std::array<vk::raii::Pipeline, 4> shadow_tess_pipelines_{nullptr, nullptr, nullptr, nullptr};
    vk::raii::DescriptorSetLayout meshlet_set_layout_{nullptr};
    vk::raii::PipelineLayout mesh_shadow_layout_{nullptr};
    vk::raii::Pipeline mesh_shadow_pipeline_{nullptr};
    vk::raii::DescriptorSetLayout mesh_draw_set_layout_{nullptr};
    vk::raii::PipelineLayout mesh_geometry_layout_{nullptr};
    vk::raii::Pipeline mesh_geometry_pipeline_{nullptr};
    vk::raii::Pipeline createMeshGeometryPipeline(const VulkanDevice& device) const;

    vk::raii::Sampler sampler_{nullptr};
    TextureFiltering filtering_{};
    std::uint64_t sampler_revision_ = 0;
    vk::raii::DescriptorSetLayout frame_set_layout_{nullptr};
    vk::raii::DescriptorSetLayout material_set_layout_{nullptr};
    VulkanBuffer dummy_lightmap_uvs_;

    vk::raii::PipelineLayout geometry_layout_{nullptr};
    vk::raii::Pipeline geometry_pipeline_{nullptr};
    vk::raii::Pipeline geometry_opaque_pipeline_{nullptr};
    vk::raii::Pipeline geometry_lite_pipeline_{nullptr};
    vk::raii::Pipeline geometry_opaque_lite_pipeline_{nullptr};
    vk::raii::Pipeline geometry_wire_pipeline_{nullptr};
    vk::raii::Pipeline wire_overlay_pipeline_{nullptr};
    vk::Format hdr_format_ = vk::Format::eUndefined;
    // Formatos del G-buffer (para las pipelines de los shaders del usuario).
    std::vector<vk::Format> gbuffer_color_formats_;
    vk::Format gbuffer_depth_format_ = vk::Format::eUndefined;

    vk::raii::PipelineLayout shadow_layout_{nullptr};
    vk::Format shadow_format_ = vk::Format::eUndefined;  // (las sombras de los .crshader se crean despues)
    bool shadow_clamp_ = false;
    vk::raii::Pipeline shadow_pipeline_{nullptr};
    vk::raii::Pipeline local_shadow_pipeline_{nullptr};
    vk::raii::Pipeline shadow_opaque_pipeline_{nullptr};
    vk::raii::Pipeline local_shadow_opaque_pipeline_{nullptr};

    vk::raii::DescriptorSetLayout glass_set_layout_{nullptr};
    vk::raii::PipelineLayout glass_layout_{nullptr};
    vk::raii::Pipeline glass_pipeline_{nullptr};
    vk::raii::Pipeline glass_surface_pipeline_{nullptr};

    vk::raii::Pipeline outline_silhouette_pipeline_{nullptr};
    vk::raii::Pipeline outline_visible_pipeline_{nullptr};
    vk::raii::Pipeline pick_pipeline_{nullptr};
    vk::raii::Pipeline game_outline_silhouette_pipeline_{nullptr};
    vk::raii::Pipeline game_outline_visible_pipeline_{nullptr};
    // Las del pipeline PSX (setPsx).
    struct PsxPipelines {
        vk::raii::Pipeline geometry{nullptr};  // con recorte por alfa
        vk::raii::Pipeline opaque{nullptr};
        vk::raii::Pipeline wire_overlay{nullptr};  // nula sin lineas en la GPU
        vk::raii::Pipeline glass{nullptr};
        vk::raii::Pipeline pick{nullptr};
        std::array<vk::raii::Pipeline, 2> outline{nullptr, nullptr};       // silueta entera, solo lo visible
        std::array<vk::raii::Pipeline, 2> game_outline{nullptr, nullptr};  // (igual)
    };
    PsxPipelines psx_pipelines_;
    bool psx_ = false;
    std::array<bool, kPsxParts> psx_tried_{};  // (uno por hilo: sin bits compartidos)
    std::array<bool, kPsxParts> psx_ready_{};
    // Cramion 3.0 (v3-transparentes): set 3 del layout del vidrio y de los
    // .crshader transparentes, la niebla de lo transparente (TransparentFog).
    vk::raii::DescriptorSetLayout fog_layout_{nullptr};
};

}  // namespace cramion::gfx

#endif  // CRAMION_VK_SKINNED_PASS_H
