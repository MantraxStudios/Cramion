#ifndef CRAMION_VK_ACTOR_LIST_H
#define CRAMION_VK_ACTOR_LIST_H

// Privado de VulkanRenderer.cpp (updateActors) y VulkanRendererActors.cpp: la
// lista de dibujo de un frame por tramos y lo que los dos caminos comparten.

#include "CramionFX/vk/VulkanRenderer.h"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <vector>

namespace cramion::gfx {

// v31-hilos: la lista de actores por tramos (updateActors). Lo de cada tramo
// se reutiliza de un frame a otro (sin reservar memoria en cada uno).
struct VulkanRenderer::ActorListScratch {
    static constexpr std::size_t kChunk = 256;  // actores por tramo
    // Primer paso (en serie): quien entra y lo que depende de los de antes.
    struct Prep {
        std::uint32_t actor = 0;            // en scene.actors()
        std::uint32_t before = UINT32_MAX;  // su registro del frame anterior
        std::uint64_t identity = 0;
        std::uint32_t morph = UINT32_MAX;   // addMorphInstance (en orden)
    };
    // Un cambio de lod_fades_ (se aplica al juntar, en orden).
    struct Fade {
        std::uint64_t identity = 0;
        bool erase = false;
        LodFade value{};
    };
    // Un cluster (o la marca de "con recorte" del nivel que entra de un
    // fundido): su lote se busca o se crea al juntar.
    struct Cluster {
        enum Kind : std::uint8_t { kDraw, kFadeOut, kFadeInMark };
        GpuCluster cluster{};  // instance: del tramo
        std::uint32_t model = 0;
        std::uint32_t group = 0;
        std::uint32_t lod = 0;      // kDraw y kFadeOut: para sus meshlets
        std::uint32_t submesh = 0;  // kDraw y kFadeOut: en lodSubmeshes(lod)
        Kind kind = kDraw;
        bool closed = false;          // kDraw y kFadeOut: model.closed(lod)
        bool tint_dissolve = false;   // kDraw: tinte con alfa < 1
        bool mesh_candidate = false;  // kDraw: si crea el lote, por mesh shaders
    };
    struct Chunk {
        std::vector<core::Mat4> bones;
        std::vector<core::Aabb> submesh_bounds;
        std::vector<core::Aabb> lod_bounds;
        std::vector<Cluster> clusters;
        std::vector<Fade> fades;
        std::vector<core::Vec4> moved_spheres;
        std::vector<bool> moved_animated;
        std::vector<std::uint32_t> viewmodel_shadows;  // dibujos con sombra del arma
        std::size_t set_changes = 0;
        std::uint32_t viewmodel_draws = 0;
        std::uint32_t culled_small = 0;
        std::uint32_t culled_detail_shadows = 0;
        std::uint32_t lod_actors = 0;
        std::uint64_t lod_triangles = 0;
        // Donde empiezan sus huesos y sus cajas en las listas del frame.
        std::size_t bone_base = 0;
        std::size_t box_base = 0;
        std::size_t lod_box_base = 0;
        void clear() {
            bones.clear();
            submesh_bounds.clear();
            lod_bounds.clear();
            clusters.clear();
            fades.clear();
            moved_spheres.clear();
            moved_animated.clear();
            viewmodel_shadows.clear();
            set_changes = 0;
            viewmodel_draws = 0;
            culled_small = 0;
            culled_detail_shadows = 0;
            lod_actors = 0;
            lod_triangles = 0;
        }
    };
    std::vector<Prep> prep;
    std::vector<Chunk> chunks;
};

// CRAMION_CHECK_ACTORS=1: la lista conservada se compara en cada frame con una
// hecha desde cero (muy lento; para las pruebas).
inline bool actorCheckWanted() {
    static const bool wanted = [] {
        const char* value = std::getenv("CRAMION_CHECK_ACTORS");
        return value != nullptr && value[0] != '0';
    }();
    return wanted;
}

// v42: lo que updateActors ya sabe de la vista de este frame, para la lista que
// se conserva (VulkanRendererActors.cpp).
struct VulkanRenderer::ActorListView {
    using Chunk = ActorListScratch::Chunk;
    using Prep = ActorListScratch::Prep;
    // El codigo de siempre para un actor: su dibujo y su registro de movimiento
    // (el del frame anterior en `before`; sus cajas, en las listas que siguen)
    // y, en las listas del tramo, sus huesos, cajas y clusteres.
    using Build = std::function<void(Chunk& out, const Prep& prep, ActorDraw& draw, ActorMotion* motion,
                                     const ActorMotion* before, const std::vector<core::Aabb>& boxes_before,
                                     const std::vector<core::Aabb>& lod_boxes_before, std::uint32_t index)>;
    const Build* build = nullptr;
    core::Vec3 camera_position{};
    float pixels_per_unit = 0.0f;
    float texel_pixels_per_meter = 0.0f;
    float cull_pixels = 0.0f;  // por debajo, diminuto
    bool orthographic = false;
    std::uint64_t key = 0;     // lo que cambia el dibujo de todos (capas, arma, pipelines)
};

}  // namespace cramion::gfx

#endif  // CRAMION_VK_ACTOR_LIST_H
