#ifndef CRAMION_VK_SKINNED_MODEL_H
#define CRAMION_VK_SKINNED_MODEL_H

#include "CramionFX/asset/Meshlets.h"
#include "CramionFX/asset/Model.h"
#include "CramionFX/core/Frustum.h"
#include "CramionFX/asset/TextureDetail.h"
#include "CramionFX/core/Math.h"
#include "CramionFX/vk/VulkanBuffer.h"
#include "CramionFX/vk/VulkanCommon.h"
#include "CramionFX/vk/VulkanTexture.h"

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace cramion::gfx {

class SkinnedPass;
class UploadBatch;
class UploadFence;
class VulkanDevice;

// Recarga en caliente: el archivo `path` (ruta absoluta o relativa, como
// aparece en TextureData::source_path o en una receta) cambio en disco. Las
// texturas perezosas que lo usan dejan de compartirse con las ya subidas: el
// siguiente SkinnedModel::create lo vuelve a leer. Cualquier hilo.
void invalidateSharedTextureFile(const std::string& path);

// Modelo con esqueleto ya en la GPU: vertices e indices, las texturas y un
// descriptor set por material. Lo comparten todas sus instancias; lo que
// cambia de una a otra (transformacion y huesos) va aparte.
class SkinnedModel {
public:
    struct Material {
        core::Vec4 base_color{1.0f, 1.0f, 1.0f, 1.0f};
        // rgb = emision; w = relieve del parallax (0 = sin mapa de alturas).
        core::Vec4 emissive{0.0f, 0.0f, 0.0f, 0.0f};
        // Bits de GpuSkinnedPush::flags del material (kFlagSpecularMap...).
        std::uint32_t shader_flags = 0;
        // Modelo de sombreado de Disney empaquetado para push.pick_id (bits
        // 0-3 modelo, 4-7 mezcla, sin luz y color de vertice, 8-31 tres
        // parametros de 8 bits; ver shadingBits).
        std::uint32_t shading = 0;
        // x = metalicidad, y = rugosidad, z = fuerza de la oclusion, w = escala
        // del normal map.
        core::Vec4 params{0.0f, 0.8f, 1.0f, 1.0f};
        // F0 de la parte no metalica.
        float reflectance = 0.04f;
        bool transparent = false;
        // Texturas en textures() (ya con las de por defecto): color base,
        // metal/rugosidad y emision. Las leen los shaders de rayos.
        std::uint32_t albedo_texture = 0;
        std::uint32_t metallic_roughness_texture = 0;
        std::uint32_t emissive_texture = 0;
        // El color base tiene alfa: recortado por alfa (follaje, rejas). Los
        // rayos tienen que probarlo en cada candidato. Tambien si el alfa del
        // color base (el factor) baja de 0.5: el pase principal lo recorta.
        bool alpha_masked = false;
        // La textura del color base tiene alfa (para rehacer alpha_masked si
        // el factor cambia en vivo).
        bool texture_alpha = false;
        // El color base no tiene recortes (sin alfa en su textura ni Render
        // Texture de alfa desconocido): con base_color.w = 1 se dibuja con
        // la pipeline sin recorte (SkinnedPass::geometryOpaquePipeline, early-Z).
        bool opaque_albedo = false;
        // Shader de superficie del usuario (-1 = el estandar) y sus
        // propiedades; editables en vivo como el color.
        std::int32_t surface_shader = -1;
        std::array<core::Vec4, asset::kSurfaceParamCount> surface_params{};
        // Tiling de las UV: xy = repeticion, zw = desplazamiento (lo mismo que
        // el binding SkinnedPass::kMaterialUvBinding de su set). Lo leen los
        // rayos.
        core::Vec4 uv_transform{1.0f, 1.0f, 0.0f, 0.0f};
    };

    // Submallas opacas de un mismo material: el culling en GPU escribe sus
    // comandos de dibujo en huecos consecutivos y se dibujan con una sola
    // llamada indirecta.
    struct DrawGroup {
        std::uint32_t material = 0;
        std::uint32_t first_slot = 0;  // dentro de los huecos de este modelo
        std::uint32_t capacity = 0;    // submallas del grupo
    };
    static constexpr std::uint32_t kNoGroup = UINT32_MAX;  // transparente: no se dibuja

    // `texture_lod`: mips grandes que no se suben (0 = todo; 1 = la mitad de
    // lado, 2 = un cuarto...): streaming de texturas por distancia.
    // Todas las copias del modelo (mallas, texturas, meshlets) van en un solo
    // lote (UploadBatch: un command buffer y una fence; con cola de
    // transferencia si la GPU la tiene). `wait_for_gpu`: esperar aqui a que
    // termine (como antes); false = no bloquear y mirar uploadReady() antes de
    // dibujarlo (hilos del streaming).
    // `texel_need` > 0: el detalle sale de ahi (los pixeles que mide su radio en
    // pantalla, asset::textureLodFor), con `texture_lod` como tope: para los que
    // aun no se han subido y no se sabe cuantos texeles tienen.
    void create(const VulkanDevice& device, const asset::ModelData& model, const SkinnedPass& pass, int texture_lod = 0,
                bool wait_for_gpu = true, float texel_need = 0.0f);
    int textureLod() const { return texture_lod_; }
    // Los texeles de sus texturas, su caja y su radio (asset::textureDetail).
    const asset::TextureDetail& textureDetail() const { return texture_detail_; }
    // Lo que cambiaria la VRAM (bytes, aprox.) al pasar sus texturas al detalle `lod`: lo
    // nuevo (nada si otro modelo ya tiene esa imagen a ese detalle) menos lo suyo que
    // quedaria libre. `rays`: la escena de rayos tiene tambien sus texturas.
    std::int64_t textureLodCost(const VulkanDevice& device, const asset::ModelData& model, int lod, bool rays) const;
    // La GPU termino de copiar todo lo suyo (y lo compartido que subio otro
    // modelo). No bloquea. Un modelo vacio o ya esperado: true.
    bool uploadReady() const;
    // Bloquea hasta uploadReady().
    void waitUpload() const;

    // Bits del relieve en GpuSkinnedPush::flags (parallax o teselado,
    // auto-sombra y teselacion maxima) sobre `flags`. `has_height`: el
    // material tiene mapa de alturas; `tessellation`: la GPU tesela.
    static std::uint32_t reliefFlags(std::uint32_t flags, const asset::MaterialData& material, bool has_height,
                                     bool tessellation);
    // El modelo de Disney del material, como lo leen skinned.frag y glass.frag.
    // Bits 0-3: modelo (8 = sin luz, opaco); 4-5: mezcla de lo transparente
    // (glass.frag: 0 vidrio, 1 alfa, 2 aditivo); 6: transparente sin luz; 7: el
    // color de vertice multiplica al color base; 8-31: los tres parametros.
    static constexpr int kShadingUnlit = 8;
    static constexpr std::uint32_t kBlendShift = 4;
    static constexpr std::uint32_t kShadingUnlitBit = 1u << 6;
    static constexpr std::uint32_t kShadingVertexColorBit = 1u << 7;
    static std::uint32_t shadingBits(const asset::MaterialData& material);
    void destroy();

    const VulkanBuffer& vertices() const { return vertices_ ? *vertices_ : emptyBuffer(); }
    // El mismo, compartido (nulo sin geometria): la geometria virtualizada lee esos
    // vertices y lo mantiene vivo.
    const std::shared_ptr<VulkanBuffer>& sharedVertices() const { return vertices_; }
    // Los del modelo y sus LODs. El nivel recortado (setLimited) tiene los suyos.
    const VulkanBuffer& indices(std::uint32_t lod = 0) const {
        if (lod > lods_.size() && limited_indices_) return *limited_indices_;
        return indices_ ? *indices_ : emptyBuffer();
    }
    std::uint32_t indexCount() const { return index_count_; }

    const std::vector<asset::SubMesh>& submeshes() const { return submeshes_; }
    // La caja de todas (LOD0), en el espacio del modelo.
    const core::Aabb& box() const { return box_; }

    // LODs automaticos (asset::generateLods): nivel 0 = submeshes(). Sus
    // indices van en el mismo buffer, detras de los de LOD0.
    struct Lod {
        std::vector<asset::SubMesh> submeshes;
        std::vector<std::uint32_t> groups;  // grupo de dibujo de cada una (kNoGroup: transparente)
        float error = 0.0f;                 // unidades del modelo
    };
    std::uint32_t lodCount() const { return static_cast<std::uint32_t>(lods_.size()) + 1; }
    const std::vector<Lod>& lods() const { return lods_; }
    const std::vector<asset::SubMesh>& lodSubmeshes(std::uint32_t lod) const {
        return lod == 0 ? submeshes_ : lodLevel(lod).submeshes;
    }
    std::uint32_t lodSubmeshGroup(std::uint32_t lod, std::uint32_t submesh) const {
        return lod == 0 ? submesh_groups_[submesh] : lodLevel(lod).groups[submesh];
    }

    // --- Un nivel de mas, con tope de triangulos (pipeline PSX) ---
    // La malla de asset::limitTriangles, con sus indices ya copiados a la GPU:
    // un nivel detras de los LODs (limitedLod()), que se dibuja como ellos pero
    // con otro buffer de indices (indices(lod)) y sin meshlets. Nulo = quitarlo.
    // Devuelve el que habia (para retirarlo cuando la GPU acabe con el).
    std::shared_ptr<VulkanBuffer> setLimited(std::shared_ptr<VulkanBuffer> indices,
                                             std::vector<asset::SubMesh> submeshes);
    bool hasLimited() const { return limited_indices_ != nullptr; }
    std::uint32_t limitedLod() const { return lodCount(); }

    // Sin animaciones: la pose no cambia y las cajas de las submallas valen.
    bool rigid() const { return rigid_; }
    // Tiene UV de lightmap (set 1, binding 10; sus materiales llevan
    // GpuSkinnedPush::kFlagLightmap).
    bool hasLightmapUvs() const { return lightmap_uvs_ != nullptr; }
    bool hasVertexColors() const { return vertex_colors_ != nullptr; }
    const std::vector<Material>& materials() const { return materials_; }
    // Editable en vivo: color, emision y parametros se leen al dibujar
    // (push constants), asi que un cambio se ve en el frame siguiente.
    std::vector<Material>& materials() { return materials_; }
    const vk::raii::DescriptorSet& materialSet(std::uint32_t material) const {
        return material_sets_[material];
    }

    const std::vector<DrawGroup>& drawGroups() const { return draw_groups_; }
    // Grupo de cada submalla (kNoGroup si es transparente).
    std::uint32_t submeshGroup(std::uint32_t submesh) const { return submesh_groups_[submesh]; }
    std::uint32_t slotCount() const { return slot_count_; }

    // Todas las texturas del modelo, con las tres de por defecto al final.
    const std::vector<std::shared_ptr<VulkanTexture>>& textures() const { return textures_; }

    // Huecos de material que leen un Render Texture (material, binding, id).
    struct RenderTextureRef {
        std::uint32_t material = 0;
        std::uint32_t binding = 0;
        std::int32_t texture = -1;
    };
    const std::vector<RenderTextureRef>& renderTextureRefs() const { return render_texture_refs_; }
    // Cambia la imagen de un hueco (nullptr = la de por defecto: blanca en el
    // color, negra en la emision). Sin frames en vuelo que usen el set.
    void setMaterialImage(const VulkanDevice& device, const SkinnedPass& pass, std::uint32_t material,
                          std::uint32_t binding, vk::ImageView view);
    // Vuelve a escribir todos los sets de material con el sampler actual de la
    // pasada (otro filtrado de texturas: SkinnedPass::setTextureFiltering). Sin
    // frames en vuelo que usen los sets.
    void refreshSampler(const VulkanDevice& device, const SkinnedPass& pass);
    // La revision del sampler de la pasada con la que se escribieron los sets
    // (SkinnedPass::samplerRevision; uno creado en otro hilo antes de cambiar
    // el filtrado trae la de antes: installModel lo rehace).
    std::uint64_t materialSamplerRevision() const { return material_sampler_revision_; }

    // --- Meshlets (mesh shaders) ---
    // Cada submalla (cluster) de cada LOD partida en meshlets de hasta 64
    // vertices y 124 triangulos (meshoptimizer), con su esfera y su cono de
    // normales. Vacio sin mesh shaders o en modelos animados.
    // (asset/Meshlets.h: se hacen una vez y se guardan.)
    using MeshletRange = asset::MeshletRange;
    bool hasMeshlets() const { return meshlets_ != nullptr; }
    // Rango de cada submalla de un LOD (count 0: transparente).
    const std::vector<MeshletRange>& meshletRanges(std::uint32_t lod) const { return meshlets_->ranges[lod]; }
    // Malla cerrada (cada arista entre exactamente dos triangulos): se pueden
    // descartar los meshlets que miran hacia atras.
    bool closed(std::uint32_t lod) const { return meshlets_ && meshlets_->closed && lod < meshlets_->ranges.size(); }
    // Cada meshlet se mueve con un solo hueso (peso 1): la matriz se lee una vez
    // (gbuffer_meshlet.mesh). false = un personaje sin animaciones, con pesos.
    bool oneBoneMeshlets() const { return meshlets_ && meshlets_->one_bone; }
    const vk::raii::DescriptorSet& meshletSet() const { return meshlets_->sets[0]; }
    // Meshlets del cluster mas grande (el task shader del G-buffer lleva hasta 256).
    std::uint32_t maxClusterMeshlets() const { return meshlets_ ? meshlets_->max_cluster : 0; }

    // --- Formas de mezcla (morph targets) ---
    // El modelo tiene formas que mueven algun vertice: sus instancias con algun
    // peso distinto de 0 se deforman (VulkanRendererMorph.cpp). Con compute,
    // morphSet() es el set 0 de morph.comp (vertices, tramos y entradas en la
    // GPU); sin el (modo compatible), morphPacked() es la copia en la CPU.
    bool hasMorph() const { return morph_targets_ > 0 && (!morph_sets_.empty() || morph_packed_ != nullptr); }
    // Cuanto puede salirse un vertice de la malla base con esos pesos de destino
    // (asset::blendShapeReach, unidades del modelo): la esfera del actor crece
    // eso (culling y sombras).
    float morphReach(const std::vector<float>& target_weights) const {
        return asset::blendShapeReach(morph_reach_, target_weights);
    }
    std::uint32_t morphTargetCount() const { return morph_targets_; }
    const asset::PackedBlendShapes* morphPacked() const { return morph_packed_.get(); }
    const vk::raii::DescriptorSet* morphSet() const { return morph_sets_.empty() ? nullptr : &morph_sets_[0]; }
    // Vertices del modelo con el que se empaquetaron (los que leen morph.comp
    // y la copia de la CPU). Al recargar un modelo la escena ya tiene los datos
    // nuevos mientras la subida va en otro hilo (reuploadModelAsync): si no
    // casan, no se deforma (morph.comp leeria fuera de sus buffers).
    std::uint32_t morphVertexCount() const { return morph_vertex_count_; }

private:
    std::uint32_t morph_targets_ = 0;
    std::uint32_t morph_vertex_count_ = 0;
    std::vector<float> morph_reach_;  // por destino (PackedBlendShapes::reach)
    std::shared_ptr<const asset::PackedBlendShapes> morph_packed_;
    std::shared_ptr<VulkanBuffer> morph_offsets_;
    std::shared_ptr<VulkanBuffer> morph_entries_;
    vk::raii::DescriptorPool morph_pool_{nullptr};
    std::vector<vk::raii::DescriptorSet> morph_sets_;
    // Solo dependen de la malla y de que huecos son transparentes: las variantes de
    // material los comparten, como los vertices. (Hacerlos es lo que mas cuesta de subir
    // un modelo, y se repetian en cada variante.)
    struct MeshletSet {
        std::shared_ptr<VulkanBuffer> mesh;  // los vertices del modelo (los lee el set)
        std::shared_ptr<VulkanBuffer> buffer;
        std::shared_ptr<VulkanBuffer> vertices;
        std::shared_ptr<VulkanBuffer> triangles;
        std::vector<std::vector<MeshletRange>> ranges;  // [lod][submalla]
        bool closed = false;
        bool one_bone = false;
        std::uint32_t max_cluster = 0;
        vk::raii::DescriptorPool pool{nullptr};
        std::vector<vk::raii::DescriptorSet> sets;
    };
    // `mesh_key`: la clave de los vertices y los indices.
    void shareMeshlets(const VulkanDevice& device, const asset::ModelData& model, const SkinnedPass& pass,
                       UploadBatch& batch, std::uint64_t mesh_key);
    std::shared_ptr<const MeshletSet> uploadMeshlets(const VulkanDevice& device, const asset::ModelData& model,
                                                     const SkinnedPass& pass, UploadBatch& batch,
                                                     const std::vector<bool>& transparent) const;
    static const VulkanBuffer& emptyBuffer();
    // lod >= 1: un LOD, o el nivel recortado.
    const Lod& lodLevel(std::uint32_t lod) const { return lod <= lods_.size() ? lods_[lod - 1] : limited_; }

    // Fin de las copias del modelo (nulo: ya terminaron). Se suelta al
    // comprobarlo (mutable: uploadReady es const).
    mutable std::shared_ptr<UploadFence> upload_;

    // Compartidos entre modelos con la misma geometria (cache por contenido en
    // SkinnedModel.cpp): las variantes de material (.crmat) de un modelo usan
    // los mismos vertices e indices que el original. Antes cada variante subia
    // su copia y una escena con materiales propios ocupaba el doble de VRAM.
    std::shared_ptr<VulkanBuffer> vertices_;
    std::shared_ptr<VulkanBuffer> indices_;
    std::shared_ptr<VulkanBuffer> lightmap_uvs_;  // unorm16x2 por vertice (o nada)
    std::shared_ptr<VulkanBuffer> vertex_colors_;  // RGBA8 por vertice (o nada)
    std::uint32_t index_count_ = 0;
    bool rigid_ = false;

    std::vector<asset::SubMesh> submeshes_;
    core::Aabb box_{};
    std::vector<Lod> lods_;
    std::shared_ptr<VulkanBuffer> limited_indices_;  // nulo: sin nivel recortado
    Lod limited_;
    std::vector<Material> materials_;
    std::vector<DrawGroup> draw_groups_;
    std::vector<std::uint32_t> submesh_groups_;
    std::uint32_t slot_count_ = 0;

    // Texturas del modelo; al final, tres texeles por defecto para los mapas
    // que falten (blanco, normal plana y negro), asi el shader no necesita
    // ramas aparte. Compartidas: los modelos que usan la misma imagen (las
    // casas de un pueblo con sus materiales comunes) la tienen una sola vez
    // en la GPU (cache por contenido en SkinnedModel.cpp).
    std::vector<std::shared_ptr<VulkanTexture>> textures_;
    int texture_lod_ = 0;
    asset::TextureDetail texture_detail_;
    std::vector<int> texture_levels_;  // los que se quitaron a cada una
    std::size_t white_index_ = 0;
    std::size_t black_index_ = 0;
    std::vector<RenderTextureRef> render_texture_refs_;

    // Tiling de las UV de cada material (un vec4 alineado por material; el de
    // identidad, compartido por todos los modelos sin tiling).
    std::shared_ptr<VulkanBuffer> uv_buffer_;
    // El pool debe sobrevivir a los sets: se declara antes.
    vk::raii::DescriptorPool pool_{nullptr};
    std::vector<vk::raii::DescriptorSet> material_sets_;
    // La imagen de cada hueco de cada set (para reescribirlos con otro sampler).
    std::vector<std::vector<vk::ImageView>> material_views_;
    std::uint64_t material_sampler_revision_ = 0;

    std::shared_ptr<const MeshletSet> meshlets_;  // nulo: sin mesh shaders, animado o todo transparente
};

}  // namespace cramion::gfx

#endif  // CRAMION_VK_SKINNED_MODEL_H
