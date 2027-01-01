// VulkanRenderer: la lista de dibujo que se conserva entre frames (v42). Aparte
// para no engordar VulkanRenderer.cpp.
//
// Hasta la 4.1, updateActors rehacia en cada frame el dibujo, los huesos, las
// cajas y los clusteres de TODOS los objetos y lo copiaba todo a la GPU, aunque en
// una ciudad casi ninguno cambie de un frame a otro. Aqui cada objeto de la vista
// principal conserva lo suyo:
//
//   - su dibujo (actor_draws_), su registro de movimiento (actor_motion_) y sus
//     tramos de huesos, cajas y clusteres no cambian de sitio mientras siga;
//   - en cada frame se mira en paralelo quien cambio: su version
//     (scene::Actor::revision), su modelo, su nivel de detalle o si es diminuto.
//     Solo esos se rehacen, y con el codigo de siempre (ActorListView::Build, el
//     de updateActors): mismo resultado;
//   - los lotes llevan la cuenta de lo que tienen. Lo que entra, sale o cambia de
//     nivel suma y resta lo suyo; lo demas no se toca;
//   - a la GPU solo se copian los trozos que cambiaron desde la ultima vez que se
//     uso el buffer de ese frame (DirtyBlocks).
//
// Las otras vistas (segunda vista del editor, Render Textures), la VR, los moviles
// y quien rellena la escena sin llevar las versiones siguen por el camino de la
// 4.1, en VulkanRenderer.cpp. CVar render.PersistentDraws (RenderSync).
//
// CRAMION_CHECK_ACTORS=1: en cada frame rehace ademas todos los dibujos desde cero
// y los compara con los conservados (y los buffers de la GPU con lo que deben
// llevar). Muy lento; para las pruebas.

#include "CramionFX/vk/VulkanCompat.h"
#include "CramionFX/vk/VulkanRenderer.h"

#include "CramionFX/core/CpuZones.h"
#include "CramionFX/core/Parallel.h"
#include "CramionFX/scene/Scene.h"

#include "ActorList.h"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <iostream>
#include <optional>
#include <unordered_map>
#include <utility>

namespace cramion::gfx {
namespace {

using core::Vec3;
using core::Vec4;

constexpr std::uint32_t kNone = UINT32_MAX;

// Tramos de una lista que se reparten y se devuelven. Los libres, por su tamano
// exacto: se repiten siempre los mismos (2 matrices un escenario, 3 con un fundido,
// las de cada esqueleto), asi que no hace falta partir ni juntar.
class RangePool {
public:
    std::uint32_t take(std::uint32_t count) {
        if (count == 0) return 0;
        used_ += count;
        std::vector<std::uint32_t>& free = list(count);
        if (!free.empty()) {
            const std::uint32_t first = free.back();
            free.pop_back();
            return first;
        }
        const std::uint32_t first = end_;
        end_ += count;
        return first;
    }
    void give(std::uint32_t first, std::uint32_t count) {
        if (count == 0) return;
        used_ -= count;
        list(count).push_back(first);
    }
    std::uint32_t end() const { return end_; }
    // Mas de la mitad son huecos: merece la pena juntarlo.
    bool sparse(std::uint32_t minimum) const { return end_ > minimum && used_ < end_ / 2; }

private:
    static constexpr std::uint32_t kSmall = 512;
    std::vector<std::uint32_t>& list(std::uint32_t count) {
        if (count >= kSmall) return large_[count];
        if (small_.size() <= count) small_.resize(count + 1);
        return small_[count];
    }
    std::vector<std::vector<std::uint32_t>> small_;
    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> large_;
    std::uint32_t end_ = 0;
    std::uint32_t used_ = 0;
};

// Un tramo por copiar (elementos).
struct Run {
    std::uint32_t first = 0;
    std::uint32_t count = 0;
};

// Que trozos de una lista de elementos de 64 bytes (matrices, clusteres, registros)
// le faltan al buffer de cada frame en vuelo: un bit por cada 16 elementos (1 KB).
class DirtyBlocks {
public:
    static constexpr std::uint32_t kBlock = 16;

    void mark(std::uint32_t first, std::uint32_t count) {
        if (count == 0) return;
        const std::uint32_t last = (first + count - 1) / kBlock;
        for (std::vector<std::uint64_t>& words : words_) {
            if (words.size() <= last / 64) words.resize(last / 64 + 1 + words.size() / 2, 0);
            for (std::uint32_t b = first / kBlock; b <= last; ++b) words[b / 64] |= std::uint64_t{1} << (b % 64);
        }
    }
    void markAll() { all_.fill(true); }
    void markAll(std::uint32_t frame) { all_[frame] = true; }
    // Lo que falta en el buffer de `frame`, en tramos; queda al dia.
    void take(std::uint32_t frame, std::uint32_t elements, std::vector<Run>& runs) {
        runs.clear();
        std::vector<std::uint64_t>& words = words_[frame];
        if (all_[frame]) {
            all_[frame] = false;
            std::fill(words.begin(), words.end(), 0);
            if (elements > 0) runs.push_back(Run{0, elements});
            return;
        }
        for (std::size_t w = 0; w < words.size(); ++w) {
            std::uint64_t bits = words[w];
            if (bits == 0) continue;
            words[w] = 0;
            while (bits != 0) {
                const int low = std::countr_zero(bits);
                const int length = std::countr_one(bits >> low);
                const auto first = static_cast<std::uint32_t>((w * 64 + static_cast<std::size_t>(low)) * kBlock);
                const std::uint32_t end = std::min(elements, first + static_cast<std::uint32_t>(length) * kBlock);
                if (first < end) {
                    if (!runs.empty() && runs.back().first + runs.back().count == first) {
                        runs.back().count += end - first;
                    } else {
                        runs.push_back(Run{first, end - first});
                    }
                }
                bits &= length + low >= 64 ? 0 : ~std::uint64_t{0} << (low + length);
            }
        }
    }

private:
    std::array<std::vector<std::uint64_t>, kScreenFramesInFlight> words_;
    std::array<bool, kScreenFramesInFlight> all_ = [] {
        std::array<bool, kScreenFramesInFlight> all{};
        all.fill(true);
        return all;
    }();
};

// Copia esos tramos con write(primero, cuantos). Lo grande, en trozos de 256 KB
// entre los hilos. Devuelve los bytes.
template <typename Write>
std::uint64_t copyRuns(std::vector<Run>& runs, std::vector<Run>& pieces, const Write& write) {
    constexpr std::uint32_t kPiece = 4096;  // elementos
    std::uint64_t elements = 0;
    for (const Run& run : runs) elements += run.count;
    if (elements <= kPiece) {
        for (const Run& run : runs) write(run.first, run.count);
        return elements * 64;
    }
    pieces.clear();
    for (const Run& run : runs) {
        for (std::uint32_t done = 0; done < run.count; done += kPiece) {
            pieces.push_back(Run{run.first + done, std::min(kPiece, run.count - done)});
        }
    }
    core::parallelFor(pieces.size(), 1, [&](std::size_t begin, std::size_t end) {
        for (std::size_t i = begin; i < end; ++i) write(pieces[i].first, pieces[i].count);
    });
    return elements * 64;
}

// Un hueco sin cluster: una caja al reves que cull.comp deja siempre fuera.
GpuCluster emptyCluster() {
    GpuCluster cluster{};
    cluster.bounds_min = Vec4{1.0e30f, 1.0e30f, 1.0e30f, 0.0f};
    cluster.bounds_max = Vec4{-1.0e30f, -1.0e30f, -1.0e30f, 0.0f};
    return cluster;
}

// Escribe solo si cambia (y lo dice).
template <typename T>
bool store(T* target, const T* source, std::size_t count) {
    if (count == 0 || std::memcmp(target, source, sizeof(T) * count) == 0) return false;
    std::memcpy(target, source, sizeof(T) * count);
    return true;
}

std::uint64_t mix(std::uint64_t hash, std::uint64_t value) {
    hash = (hash ^ value) * 0x9FB21C651E98DF25ull;
    return hash ^ (hash >> 32);
}
std::uint64_t mix(std::uint64_t hash, const Vec4& v) {
    hash = mix(hash, static_cast<std::uint64_t>(std::bit_cast<std::uint32_t>(v.x)) << 32 | std::bit_cast<std::uint32_t>(v.y));
    return mix(hash, static_cast<std::uint64_t>(std::bit_cast<std::uint32_t>(v.z)) << 32 | std::bit_cast<std::uint32_t>(v.w));
}

}  // namespace

struct VulkanRenderer::PersistentActors {
    static constexpr float kNever = std::numeric_limits<float>::max();
    // De cada dibujo, lo que se mira en todos los frames (una linea de cache).
    struct Slot {
        std::uint64_t id = 0;
        std::uint64_t revision = 0;  // scene::Actor::revision con que se hizo
        Vec3 center{};
        float radius = 0.0f;
        float scale = 1.0f;  // ActorDraw::max_scale
        std::uint32_t scene_actor = kNone;
        std::uint32_t model = 0;
        std::uint32_t epoch = 0;  // model_epoch de su modelo
        float rest_at = kNever;  // cuando vuelve con lo quieto en las sombras (ActorDraw::mobile)
        BoxShape shape{};        // ActorDraw::shape
        std::uint8_t lod = 0;
        bool tiny = false;
        bool always = false;    // se rehace en cada frame: animado, arma, fundido, formas
        bool settle = false;    // se movio: sus matrices "de antes" aun no son las de ahora
        bool is_virtual = false;
    };
    static_assert(sizeof(Slot) == 64);
    // Sus tramos en las listas y lo que suma a las cuentas del frame.
    struct Extent {
        std::uint32_t bones = 0;
        std::uint32_t bone_count = 0;
        std::uint32_t boxes = 0;
        std::uint32_t box_count = 0;
        std::uint32_t lod_boxes = 0;
        std::uint32_t lod_box_count = 0;
        std::uint32_t clusters = 0;
        std::uint32_t cluster_count = 0;
        std::uint64_t record_key = 0;  // con que se hicieron sus registros
        std::uint32_t triangles = 0;
        std::uint32_t submeshes = 0;  // las de su modelo
        bool small = false;
        bool simplified = false;
        bool detail_shadow = false;
    };
    // De cada cluster: que suma a su lote.
    enum ClusterBits : std::uint8_t {
        kLive = 1,        // (0: un hueco)
        kDrawn = 2,       // del nivel elegido (si no, el que sale de un fundido)
        kOpen = 4,        // su malla no es cerrada
        kDissolve = 8,    // recorta: opacidad < 1 o un fundido
        kCandidate = 16,  // puede ir por mesh shaders
    };
    // De cada lote (draw_batches_): sus cuentas.
    struct BatchState {
        std::uint32_t live = 0;
        std::uint32_t drawn = 0;
        std::uint32_t open = 0;
        std::uint32_t dissolve = 0;
        std::uint32_t candidates = 0;
        std::uint32_t reserved = 0;  // huecos de comando (potencia de dos)
        bool used = false;           // si no, el indice esta libre
        bool touched = false;
        bool relocated = false;      // sus clusteres de antes llevan el first_slot viejo
        bool loose = false;          // algo se fue o se movio: su caja puede encoger
    };
    // Un objeto que hay que (re)hacer en este frame.
    struct Item {
        std::uint32_t actor = 0;
        std::uint32_t draw = 0;
        std::uint32_t morph = kNone;
        std::uint32_t chunk = 0;
        // Donde esta lo suyo en las listas de su tramo.
        std::uint32_t bones = 0;
        std::uint32_t boxes = 0;
        std::uint32_t lod_boxes = 0;
        std::uint32_t clusters = 0;
        Extent extent;  // cuantos (los sitios, al repartir)
        bool fresh = false;
        bool settle = false;
        bool same_clusters = false;  // los mismos, en los mismos lotes: solo se mueven
        bool now_changed = false;
        bool before_changed = false;
        bool clusters_changed = false;
        bool records_changed = false;
    };
    // Lo que encuentra cada tramo al mirar los actores.
    struct Scan {
        std::vector<std::uint32_t> changed;   // en scene.actors()
        std::vector<std::uint32_t> entering;  // en scene.actors(): sin dibujo conocido
        std::vector<std::uint32_t> settled;   // dibujos
        std::vector<float> pixels;            // lo grande que se ve cada modelo
        std::vector<float> texels;
        std::uint32_t matched = 0;
    };
    // Lo que hace cada tramo de objetos por rehacer.
    struct Built {
        ActorListScratch::Chunk list;
        std::vector<core::Mat4> world;   // (como list.bones) en el mundo, ahora
        std::vector<core::Mat4> before;  // y en el frame anterior
        std::vector<std::uint8_t> bits;      // (como list.clusters) ClusterBits
        std::vector<std::uint32_t> batches;  // y su lote
        std::int64_t triangles = 0;  // diferencias con lo que habia
        std::int64_t submeshes = 0;
        std::int32_t small = 0;
        std::int32_t simplified = 0;
        std::int32_t detail_shadows = 0;
    };

    // --- Por dibujo (como actor_draws_ y actor_motion_) ---
    std::vector<Slot> slots;
    std::vector<Extent> extents;
    std::vector<std::uint32_t> draw_of_actor;  // por actor de la escena
    // --- Listas con tramos ---
    RangePool bone_pool;
    RangePool box_pool;
    RangePool lod_box_pool;
    RangePool cluster_pool;
    RangePool slot_pool;  // huecos de comando de los lotes
    std::uint32_t bone_capacity = 0;       // bone_staging_ = ahora [0, C) y antes [C, 2C)
    std::vector<core::Mat4> world_bones;   // en el mundo, las de ahora (las "de antes" del siguiente)
    std::vector<std::uint8_t> cluster_bits;  // como gpu_clusters_
    // --- Lotes (como draw_batches_) ---
    std::vector<BatchState> batches;
    std::vector<std::uint32_t> free_batches;
    std::vector<std::vector<std::uint32_t>> group_batches;  // [modelo][grupo] -> lote
    std::vector<std::uint32_t> touched;
    std::vector<std::uint32_t> new_batches;
    std::uint32_t loose_batches = 0;
    // --- Modelos ---
    std::vector<std::uint64_t> model_signature;
    std::vector<std::uint32_t> model_epoch;
    std::vector<std::uint32_t> stale_models;  // cambiaron: sus lotes se rehacen
    // --- Cuentas ---
    std::uint64_t triangles = 0;
    std::uint32_t small = 0;
    std::uint32_t simplified = 0;
    std::uint32_t detail_shadows = 0;
    std::uint32_t virtual_draws = 0;
    std::uint32_t submeshes = 0;
    PersistentActorStats stats;
    std::uint64_t key = 0;
    std::uint64_t frame = 0;
    bool drop = false;  // los modelos o las coordenadas son otros: se empieza de cero
    // --- A la GPU ---
    DirtyBlocks dirty_now;
    DirtyBlocks dirty_before;
    DirtyBlocks dirty_records;
    DirtyBlocks dirty_clusters;
    std::uint64_t culling_generation = 0;
    // --- Reutilizado entre frames ---
    std::vector<Scan> scans;
    std::vector<Item> items;
    std::vector<ActorDraw> new_draws;     // como items
    std::vector<ActorMotion> new_motion;  // como items
    std::vector<Built> built;
    std::vector<std::uint32_t> entering;
    std::vector<std::uint32_t> unseen;
    std::unordered_map<std::uint64_t, std::uint32_t> lookup;
    std::vector<std::vector<Run>> patched;
    std::vector<std::vector<core::Aabb>> chunk_bounds;
    std::vector<Run> runs;
    std::vector<Run> pieces;

    // Las listas de las otras vistas mientras las conservadas estan en los miembros
    // (y las conservadas, mientras estan las otras).
    struct Lists {
        std::vector<ActorDraw> draws;
        std::vector<DrawLite> lites;
        std::vector<ActorMotion> motion;
        std::vector<core::Mat4> bones;
        std::vector<core::Aabb> boxes;
        std::vector<core::Aabb> lod_boxes;
        std::vector<GpuCluster> clusters;
        std::vector<DrawBatch> batches;
        std::vector<std::uint32_t> batch_order;
        std::vector<GpuLightmapRecord> records;
        std::uint32_t slot_count = 0;
        std::uint32_t motion_offset = 0;
    } other;
    void swapLists(VulkanRenderer& r) {
        std::swap(other.draws, r.actor_draws_);
        std::swap(other.lites, r.draw_lites_);
        std::swap(other.motion, r.actor_motion_);
        std::swap(other.bones, r.bone_staging_);
        std::swap(other.boxes, r.submesh_bounds_);
        std::swap(other.lod_boxes, r.lod_bounds_);
        std::swap(other.clusters, r.gpu_clusters_);
        std::swap(other.batches, r.draw_batches_);
        std::swap(other.batch_order, r.draw_batch_order_);
        std::swap(other.records, r.lightmap_record_staging_);
        std::swap(other.slot_count, r.draw_slot_count_);
        std::swap(other.motion_offset, r.motion_offset_);
    }

    // Lo de antes de la actualizacion, para comprobar (CRAMION_CHECK_ACTORS).
    struct Check {
        std::vector<ActorDraw> draws;
        std::vector<ActorMotion> motion;
        std::vector<Extent> extents;
        std::vector<core::Aabb> boxes;
        std::vector<core::Aabb> lod_boxes;
        std::vector<core::Mat4> world;
        std::unordered_map<std::uint64_t, LodFade> fades;
        std::unordered_map<std::uint64_t, std::uint32_t> by_id;
        ActorListScratch::Chunk chunk;
        std::uint64_t frames = 0;
        std::uint64_t draws_checked = 0;
        std::uint64_t errors = 0;
    } check;

    void mark(const Item& item, const Extent& e) {
        if (item.now_changed) dirty_now.mark(e.bones, e.bone_count);
        if (item.before_changed) dirty_before.mark(e.bones, e.bone_count);
        if (item.records_changed) dirty_records.mark(e.bones, e.bone_count);
        if (item.clusters_changed) dirty_clusters.mark(e.clusters, e.cluster_count);
    }
    void touch(std::uint32_t batch) {
        if (batches[batch].touched) return;
        batches[batch].touched = true;
        touched.push_back(batch);
    }
    void loosen(std::uint32_t batch) {
        if (batches[batch].loose) return;
        batches[batch].loose = true;
        ++loose_batches;
    }
};

void VulkanRenderer::destroyPersistentActors(PersistentActors* actors) { delete actors; }

VulkanRenderer::PersistentActorStats VulkanRenderer::persistentActorStats() const {
    return persistent_actors_ ? persistent_actors_->stats : PersistentActorStats{};
}

bool VulkanRenderer::enterActorLists(const scene::Scene& scene, bool main_view) {
    // Solo la vista que se presenta, en un PC con culling en la GPU, y si quien
    // rellena la escena lleva las versiones de sus actores (RenderSync).
    const bool tracked = scene.actors().empty() || scene.actors().front().revision != 0;
    const bool wanted = persistent_actors_on_ && main_view && tiny_hysteresis_view_ && !device_.compatMode() &&
                        mobile_level_ < 0 && tracked;
    if (!wanted) {
        if (persistent_actors_ && actor_lists_persistent_) persistent_actors_->swapLists(*this);
        actor_lists_persistent_ = false;
        if (main_view && persistent_actors_) {
            // La principal vuelve al camino de siempre (VR, CVar): empieza de cero.
            persistent_actors_.reset();
            actor_motion_.clear();
            previous_actor_motion_.clear();
            last_bone_ranges_.clear();
        }
        return false;
    }
    if (!persistent_actors_) {
        persistent_actors_.reset(new PersistentActors());
        // Lo que lleve el otro camino ya no es "el frame anterior" de nadie.
        previous_actor_motion_.clear();
        stashed_submesh_bounds_.clear();
        stashed_lod_bounds_.clear();
        actor_boxes_stashed_ = false;
    }
    if (!actor_lists_persistent_) {
        persistent_actors_->swapLists(*this);
        actor_lists_persistent_ = true;
    }
    if (persistent_actors_->drop || actor_motion_.size() != actor_draws_.size()) resetPersistentActors();
    return true;
}

// Todo fuera (las listas conservadas estan en los miembros): los objetos entran
// como nuevos en este frame.
void VulkanRenderer::resetPersistentActors() {
    PersistentActors& old = *persistent_actors_;
    std::unique_ptr<PersistentActors, void (*)(PersistentActors*)> fresh{new PersistentActors(),
                                                                         &VulkanRenderer::destroyPersistentActors};
    std::swap(fresh->other, old.other);  // (las de las otras vistas siguen)
    fresh->check.frames = old.check.frames;
    fresh->check.draws_checked = old.check.draws_checked;
    fresh->check.errors = old.check.errors;
    persistent_actors_ = std::move(fresh);
    actor_draws_.clear();
    draw_lites_.clear();
    actor_motion_.clear();
    bone_staging_.clear();
    submesh_bounds_.clear();
    lod_bounds_.clear();
    gpu_clusters_.clear();
    draw_batches_.clear();
    draw_batch_order_.clear();
    lightmap_record_staging_.clear();
    draw_slot_count_ = 0;
    motion_offset_ = 0;
}

void VulkanRenderer::dropPersistentActors() {
    if (persistent_actors_) persistent_actors_->drop = true;
}

void VulkanRenderer::forgetPersistentUploads(std::uint32_t frame_index) {
    if (!persistent_actors_ || frame_index >= kScreenFramesInFlight) return;
    persistent_actors_->dirty_now.markAll(frame_index);
    persistent_actors_->dirty_before.markAll(frame_index);
    persistent_actors_->dirty_records.markAll(frame_index);
    persistent_actors_->dirty_clusters.markAll(frame_index);
}

// Junta los tramos de cada lista cuando mas de la mitad son huecos (se fue media
// escena): cada dibujo, a un sitio nuevo seguido del anterior.
void VulkanRenderer::compactPersistentActors() {
    PersistentActors& p = *persistent_actors_;
    if (p.bone_pool.sparse(8192) || p.cluster_pool.sparse(8192) || p.box_pool.sparse(8192) || p.lod_box_pool.sparse(8192)) {
        RangePool bones, boxes, lod_boxes, clusters;
        std::uint32_t total = 0;
        for (const PersistentActors::Extent& e : p.extents) total += e.bone_count;
        const std::uint32_t capacity = total + total / 2 + 1024;
        std::vector<core::Mat4> staging(static_cast<std::size_t>(capacity) * 2, core::Mat4::identity());
        std::vector<core::Mat4> world(capacity, core::Mat4::identity());
        std::vector<GpuLightmapRecord> records(capacity);
        std::vector<core::Aabb> new_boxes, new_lod_boxes;
        std::vector<GpuCluster> new_clusters;
        std::vector<std::uint8_t> bits;
        for (std::size_t d = 0; d < p.extents.size(); ++d) {
            PersistentActors::Extent& e = p.extents[d];
            ActorDraw& draw = actor_draws_[d];
            const std::uint32_t bone = bones.take(e.bone_count);
            for (std::uint32_t k = 0; k < e.bone_count; ++k) {
                staging[bone + k] = bone_staging_[e.bones + k];
                staging[capacity + bone + k] = bone_staging_[static_cast<std::size_t>(p.bone_capacity) + e.bones + k];
                world[bone + k] = p.world_bones[e.bones + k];
                records[bone + k] = lightmap_record_staging_[e.bones + k];
            }
            const std::uint32_t cluster = clusters.take(e.cluster_count);
            for (std::uint32_t k = 0; k < e.cluster_count; ++k) {
                GpuCluster moved = gpu_clusters_[e.clusters + k];
                if (p.cluster_bits[e.clusters + k] != 0) moved.instance = moved.instance - e.bones + bone;
                new_clusters.push_back(moved);
                bits.push_back(p.cluster_bits[e.clusters + k]);
            }
            const std::uint32_t box = boxes.take(e.box_count);
            new_boxes.insert(new_boxes.end(), submesh_bounds_.begin() + e.boxes, submesh_bounds_.begin() + e.boxes + e.box_count);
            const std::uint32_t lod_box = lod_boxes.take(e.lod_box_count);
            new_lod_boxes.insert(new_lod_boxes.end(), lod_bounds_.begin() + e.lod_boxes,
                                 lod_bounds_.begin() + e.lod_boxes + e.lod_box_count);
            draw.bone_offset = bone;
            if (draw.lod_fade_slot != kNone) draw.lod_fade_slot = draw.lod_fade_slot - e.bones + bone;
            if (draw.lod0_bounds) draw.first_bounds = box;
            if (draw.per_submesh && draw.lod > 0) draw.first_lod_bounds = lod_box;
            actor_motion_[d].first_bounds = draw.first_bounds;
            actor_motion_[d].first_lod_bounds = draw.first_lod_bounds;
            e.bones = bone;
            e.boxes = box;
            e.lod_boxes = lod_box;
            e.clusters = cluster;
        }
        bone_staging_ = std::move(staging);
        p.world_bones = std::move(world);
        lightmap_record_staging_ = std::move(records);
        submesh_bounds_ = std::move(new_boxes);
        lod_bounds_ = std::move(new_lod_boxes);
        gpu_clusters_ = std::move(new_clusters);
        p.cluster_bits = std::move(bits);
        p.bone_pool = std::move(bones);
        p.box_pool = std::move(boxes);
        p.lod_box_pool = std::move(lod_boxes);
        p.cluster_pool = std::move(clusters);
        p.bone_capacity = capacity;
        motion_offset_ = capacity;
        p.dirty_now.markAll();
        p.dirty_before.markAll();
        p.dirty_records.markAll();
        p.dirty_clusters.markAll();
    }
    if (p.slot_pool.sparse(8192)) {
        RangePool slots;
        for (std::size_t b = 0; b < draw_batches_.size(); ++b) {
            PersistentActors::BatchState& state = p.batches[b];
            if (!state.used) continue;
            state.reserved = state.live > 0 ? std::bit_ceil(std::max(state.live, 4u)) : 0u;
            draw_batches_[b].first_slot = slots.take(state.reserved);
        }
        p.slot_pool = std::move(slots);
        for (std::size_t c = 0; c < gpu_clusters_.size(); ++c) {
            if (p.cluster_bits[c] != 0) gpu_clusters_[c].first_slot = draw_batches_[gpu_clusters_[c].group].first_slot;
        }
        p.dirty_clusters.markAll();
    }
}

void VulkanRenderer::updatePersistentActors(const scene::Scene& scene, const ActorListView& view,
                                            std::size_t& set_changes) {
    using Chunk = ActorListScratch::Chunk;
    using Cluster = ActorListScratch::Cluster;
    using Slot = PersistentActors::Slot;
    using Extent = PersistentActors::Extent;
    using Item = PersistentActors::Item;
    using Scan = PersistentActors::Scan;
    using Built = PersistentActors::Built;
    using BatchState = PersistentActors::BatchState;
    PersistentActors& p = *persistent_actors_;
    const std::vector<scene::Actor>& actors = scene.actors();
    const auto actor_count = static_cast<std::uint32_t>(actors.size());
    const auto model_count = static_cast<std::uint32_t>(skinned_models_.size());
    const auto identity_of = [&](std::uint32_t i) { return actors[i].id != 0 ? actors[i].id : (kIndexIdentity | i); };
    ++p.frame;
    p.stats = PersistentActorStats{};

    std::optional<core::CpuZone> zone;
    zone.emplace("Lista: que cambio (hilos)");

    // Sin las posiciones de las formas de mezcla (reserveMorphPrevious las pone
    // detras en cada frame).
    bone_staging_.resize(static_cast<std::size_t>(p.bone_capacity) * 2);
    compactPersistentActors();

    // Cambio algo que decide el dibujo de todos: se rehacen todos.
    const bool all = p.key != view.key;
    p.key = view.key;

    // --- Modelos que cambiaron (otra version, un material, su geometria
    // virtualizada): sus objetos se rehacen y sus lotes empiezan de cero ---
    if (p.model_signature.size() < model_count) {
        p.model_signature.resize(model_count, 0);
        p.model_epoch.resize(model_count, 0);
        p.group_batches.resize(model_count);
    }
    for (std::uint32_t m = 0; m < model_count; ++m) {
        std::uint64_t signature = mix(1, modelRevision(m));
        if (m < model_material_revision_.size()) signature = mix(signature, model_material_revision_[m]);
        if (m < virtual_models_.size() && virtual_models_[m].any) {
            const VirtualModel& state = virtual_models_[m];
            signature = mix(signature, state.all ? 3u : 2u);
            for (const std::uint8_t drawn : state.by_material) signature = mix(signature, drawn);
        }
        if (p.model_signature[m] == signature) continue;
        p.model_signature[m] = signature;
        ++p.model_epoch[m];
        p.stale_models.push_back(m);
    }

    // --- Quien cambio, en paralelo ---
    const auto clock = static_cast<float>(actor_clock_);
    const auto changed = [&](const scene::Actor& actor, const Slot& slot) {
        if (all || slot.always || actor.revision != slot.revision || actor.model != slot.model ||
            p.model_epoch[slot.model] != slot.epoch || clock > slot.rest_at) {
            return true;
        }
        // Quieto, pero la camara se mueve: su nivel de detalle y si es diminuto
        // (las mismas cuentas que al hacerlo).
        if (chooseLodScaled(skinned_models_[slot.model], slot.scale, slot.center, slot.radius, view.camera_position,
                            view.pixels_per_unit, 0.0f, slot.lod, slot.shape) != slot.lod) {
            return true;
        }
        const float distance = core::length(slot.center - view.camera_position);
        const bool far_enough = distance > slot.radius;
        const float pixels = far_enough ? slot.radius * view.pixels_per_unit / distance : 0.0f;
        return (far_enough && tinyObject(pixels, view.cull_pixels, slot.tiny)) != slot.tiny;
    };
    p.draw_of_actor.resize(actor_count, kNone);
    constexpr std::uint32_t kScan = 1024;  // actores por tramo
    const std::uint32_t scan_count = (actor_count + kScan - 1) / kScan;
    if (p.scans.size() < scan_count) p.scans.resize(scan_count);
    core::parallelFor(scan_count, 1, [&](std::size_t begin, std::size_t end) {
        for (std::size_t c = begin; c < end; ++c) {
            Scan& out = p.scans[c];
            out.changed.clear();
            out.entering.clear();
            out.settled.clear();
            out.pixels.assign(model_count, 0.0f);
            out.texels.assign(texture_streaming_ ? model_count : 0u, 0.0f);
            out.matched = 0;
            const auto first = static_cast<std::uint32_t>(c) * kScan;
            const std::uint32_t last = std::min(actor_count, first + kScan);
            for (std::uint32_t i = first; i < last; ++i) {
                const scene::Actor& actor = actors[i];
                std::uint32_t& mine = p.draw_of_actor[i];
                if (actor.model >= model_count) {
                    mine = kNone;  // Modelo sin subir a la GPU.
                    continue;
                }
                // Lo grande que se ve (decide si el modelo sigue en la GPU) y los
                // mips que pide: con todos, esten o no en la GPU.
                if (model_streaming_ || scene.variantBaseOnly(actor.model)) {
                    const float distance = std::max(core::length(actor.bounds_center - view.camera_position), 0.01f);
                    float& pixels = out.pixels[actor.model];
                    pixels = std::max(pixels, actor.bounds_radius * view.pixels_per_unit / distance);
                }
                if (texture_streaming_) {
                    float& need = out.texels[actor.model];
                    need = std::max(need, texelNeed(actor, view.camera_position, view.texel_pixels_per_meter,
                                                    view.orthographic));
                }
                if (!modelResident(actor.model)) {
                    mine = kNone;  // Fuera de la GPU (streaming): vuelve en cuanto se acerque.
                    continue;
                }
                if (mine == kNone || p.slots[mine].id != identity_of(i)) {
                    mine = kNone;
                    out.entering.push_back(i);
                    continue;
                }
                ++out.matched;
                const Slot& slot = p.slots[mine];
                if (changed(actor, slot)) {
                    out.changed.push_back(i);
                } else if (slot.settle) {
                    out.settled.push_back(mine);
                }
            }
        }
    });

    zone.reset();
    zone.emplace("Lista: entran y salen");
    // Uno que se movio en el frame anterior y en este no: sus matrices "de antes" ya
    // son las de ahora (sin vectores de movimiento).
    const auto settle = [&](std::uint32_t d) {
        const Extent& e = p.extents[d];
        std::copy_n(p.world_bones.begin() + e.bones, e.bone_count,
                    bone_staging_.begin() + static_cast<std::ptrdiff_t>(p.bone_capacity) + e.bones);
        p.dirty_before.mark(e.bones, e.bone_count);
        p.slots[d].settle = false;
    };
    p.items.clear();
    p.entering.clear();
    std::size_t matched = 0;
    for (std::uint32_t c = 0; c < scan_count; ++c) {
        const Scan& out = p.scans[c];
        matched += out.matched;
        for (const std::uint32_t i : out.changed) p.items.emplace_back().actor = i;
        for (const std::uint32_t d : out.settled) settle(d);
        p.entering.insert(p.entering.end(), out.entering.begin(), out.entering.end());
        if (model_pixels_.size() < model_count) model_pixels_.resize(model_count, 0.0f);
        for (std::uint32_t m = 0; m < model_count; ++m) model_pixels_[m] = std::max(model_pixels_[m], out.pixels[m]);
        if (!out.texels.empty()) {
            if (model_texel_need_.size() < model_count) model_texel_need_.resize(model_count, 0.0f);
            for (std::uint32_t m = 0; m < model_count; ++m) {
                model_texel_need_[m] = std::max(model_texel_need_[m], out.texels[m]);
            }
        }
    }

    // --- Lo que un dibujo suma a sus lotes, fuera ---
    const auto remove_clusters = [&](const Extent& e) {
        for (std::uint32_t c = e.clusters; c < e.clusters + e.cluster_count; ++c) {
            const std::uint8_t bits = p.cluster_bits[c];
            if (bits == 0) continue;
            const std::uint32_t batch = gpu_clusters_[c].group;
            BatchState& state = p.batches[batch];
            --state.live;
            if (bits & PersistentActors::kDrawn) --state.drawn;
            if (bits & PersistentActors::kOpen) --state.open;
            if (bits & PersistentActors::kDissolve) --state.dissolve;
            if (bits & PersistentActors::kCandidate) --state.candidates;
            p.touch(batch);
            p.loosen(batch);
            p.cluster_bits[c] = 0;
            gpu_clusters_[c] = emptyCluster();
        }
        p.dirty_clusters.mark(e.clusters, e.cluster_count);
    };
    const auto release = [&](const Extent& e) {
        remove_clusters(e);
        p.cluster_pool.give(e.clusters, e.cluster_count);
        p.bone_pool.give(e.bones, e.bone_count);
        p.box_pool.give(e.boxes, e.box_count);
        p.lod_box_pool.give(e.lod_boxes, e.lod_box_count);
        p.triangles -= e.triangles;
        p.submeshes -= e.submeshes;
        p.small -= e.small ? 1u : 0u;
        p.simplified -= e.simplified ? 1u : 0u;
        p.detail_shadows -= e.detail_shadow ? 1u : 0u;
    };

    // --- Los que no se encontraron: salieron, o estan en otro sitio de la lista ---
    if (matched != p.slots.size()) {
        const auto seen = [&](std::uint32_t d) {
            const std::uint32_t i = p.slots[d].scene_actor;
            return i < actor_count && p.draw_of_actor[i] == d;
        };
        p.unseen.clear();
        for (std::uint32_t d = 0; d < p.slots.size(); ++d) {
            if (!seen(d)) p.unseen.push_back(d);
        }
        if (!p.entering.empty() && !p.unseen.empty()) {
            p.lookup.clear();
            for (const std::uint32_t d : p.unseen) p.lookup.try_emplace(p.slots[d].id, d);
            std::size_t kept = 0;
            for (const std::uint32_t i : p.entering) {
                const auto found = p.lookup.find(identity_of(i));
                if (found == p.lookup.end()) {
                    p.entering[kept++] = i;
                    continue;
                }
                const std::uint32_t d = found->second;
                p.lookup.erase(found);
                p.slots[d].scene_actor = i;
                p.draw_of_actor[i] = d;
                actor_draws_[d].scene_actor = i;
                if (changed(actors[i], p.slots[d])) {
                    p.items.emplace_back().actor = i;
                } else if (p.slots[d].settle) {
                    settle(d);
                }
            }
            p.entering.resize(kept);
        }
        // De atras adelante: el hueco lo ocupa el ultimo, que ya se sabe que sigue.
        for (std::size_t k = p.unseen.size(); k-- > 0;) {
            const std::uint32_t d = p.unseen[k];
            if (seen(d)) continue;
            // Salio (ya no esta, o su modelo no esta en la GPU): su esfera.
            ++set_changes;
            ++p.stats.left;
            const ActorMotion& gone = actor_motion_[d];
            if (gone.cast_shadows) {
                moved_spheres_.push_back(Vec4{gone.center.x, gone.center.y, gone.center.z, gone.radius});
                moved_sphere_animated_.push_back(gone.animated || gone.mobile);
            }
            release(p.extents[d]);
            p.virtual_draws -= p.slots[d].is_virtual ? 1u : 0u;
            const auto last = static_cast<std::uint32_t>(p.slots.size() - 1);
            if (d != last) {
                p.slots[d] = p.slots[last];
                p.extents[d] = p.extents[last];
                actor_draws_[d] = actor_draws_[last];
                draw_lites_[d] = draw_lites_[last];
                actor_motion_[d] = actor_motion_[last];
                p.draw_of_actor[p.slots[d].scene_actor] = d;
            }
            p.slots.pop_back();
            p.extents.pop_back();
            actor_draws_.pop_back();
            draw_lites_.pop_back();
            actor_motion_.pop_back();
        }
    }
    // --- Los que entran ---
    for (const std::uint32_t i : p.entering) {
        const auto d = static_cast<std::uint32_t>(p.slots.size());
        Slot& slot = p.slots.emplace_back();
        slot.id = identity_of(i);
        slot.scene_actor = i;
        p.extents.emplace_back();
        actor_draws_.emplace_back();
        draw_lites_.emplace_back();
        actor_motion_.emplace_back();
        p.draw_of_actor[i] = d;
        Item& item = p.items.emplace_back();
        item.actor = i;
        item.fresh = true;
    }
    p.stats.entered = static_cast<std::uint32_t>(p.entering.size());
    entering_few_ = p.entering.size() <= 256;
    for (Item& item : p.items) {
        item.draw = p.draw_of_actor[item.actor];
        // Formas de mezcla: en serie (sus instancias van en una lista comun).
        const scene::Actor& actor = actors[item.actor];
        if (!actor.blend_weights.empty()) item.morph = addMorphInstance(scene, actor, p.slots[item.draw].id, true);
    }

    // --- Lo que cambio, otra vez, en paralelo y aparte (nadie lee a medias) ---
    zone.reset();
    zone.emplace("Lista: rehacer (hilos)");
    const std::size_t item_count = p.items.size();
    if (p.new_draws.size() < item_count) {
        p.new_draws.resize(item_count + item_count / 2);
        p.new_motion.resize(p.new_draws.size());
    }
    constexpr std::size_t kBuild = 32;  // objetos por tramo
    const std::size_t build_count = (item_count + kBuild - 1) / kBuild;
    if (p.built.size() < build_count) p.built.resize(build_count);
    core::parallelFor(build_count, 1, [&](std::size_t begin, std::size_t end) {
        for (std::size_t c = begin; c < end; ++c) {
            Built& out = p.built[c];
            Chunk& list = out.list;
            list.clear();
            out.world.clear();
            out.before.clear();
            out.bits.clear();
            out.triangles = out.submeshes = 0;
            out.small = out.simplified = out.detail_shadows = 0;
            const std::size_t last = std::min(item_count, (c + 1) * kBuild);
            for (std::size_t k = c * kBuild; k < last; ++k) {
                Item& item = p.items[k];
                const Slot& slot = p.slots[item.draw];
                const Extent& old = p.extents[item.draw];
                item.chunk = static_cast<std::uint32_t>(c);
                item.bones = static_cast<std::uint32_t>(list.bones.size());
                item.boxes = static_cast<std::uint32_t>(list.submesh_bounds.size());
                item.lod_boxes = static_cast<std::uint32_t>(list.lod_bounds.size());
                item.clusters = static_cast<std::uint32_t>(list.clusters.size());
                const std::uint64_t triangles = list.lod_triangles;
                const std::uint32_t small = list.culled_small;
                const std::uint32_t simplified = list.lod_actors;
                const std::uint32_t detail = list.culled_detail_shadows;
                ActorDraw& draw = p.new_draws[k];
                (*view.build)(list, ActorListView::Prep{item.actor, kNone, slot.id, item.morph}, draw, &p.new_motion[k],
                              item.fresh ? nullptr : &actor_motion_[item.draw], submesh_bounds_, lod_bounds_,
                              static_cast<std::uint32_t>(k));
                Extent& e = item.extent;
                e.bone_count = static_cast<std::uint32_t>(list.bones.size()) - item.bones;
                e.box_count = static_cast<std::uint32_t>(list.submesh_bounds.size()) - item.boxes;
                e.lod_box_count = static_cast<std::uint32_t>(list.lod_bounds.size()) - item.lod_boxes;
                e.triangles = static_cast<std::uint32_t>(list.lod_triangles - triangles);
                e.submeshes = static_cast<std::uint32_t>(skinned_models_[draw.model].submeshes().size());
                e.small = list.culled_small != small;
                e.simplified = list.lod_actors != simplified;
                e.detail_shadow = list.culled_detail_shadows != detail;
                out.triangles += static_cast<std::int64_t>(e.triangles) - old.triangles;
                out.submeshes += static_cast<std::int64_t>(e.submeshes) - old.submeshes;
                out.small += (e.small ? 1 : 0) - (old.small ? 1 : 0);
                out.simplified += (e.simplified ? 1 : 0) - (old.simplified ? 1 : 0);
                out.detail_shadows += (e.detail_shadow ? 1 : 0) - (old.detail_shadow ? 1 : 0);

                // Sus matrices en el mundo y las del frame anterior (vectores de
                // movimiento). Uno nuevo, o con otro modelo, no se movio.
                out.world.resize(list.bones.size());
                out.before.resize(list.bones.size());
                const core::Mat4* bones = list.bones.data() + item.bones;
                core::Mat4* world = out.world.data() + item.bones;
                core::Mat4* before = out.before.data() + item.bones;
                const std::uint32_t only = draw.bone_entries - (draw.per_submesh ? 1u : 0u);
                for (std::uint32_t b = 0; b < only; ++b) world[b] = draw.transform * bones[b];
                for (std::uint32_t b = only; b < e.bone_count; ++b) world[b] = bones[b];  // la instancia (y la que sale)
                const ActorDraw& was = actor_draws_[item.draw];
                const bool same_object = !item.fresh && was.model == draw.model && was.bone_entries == draw.bone_entries;
                std::memcpy(before, same_object ? p.world_bones.data() + old.bones : world,
                            sizeof(core::Mat4) * draw.bone_entries);
                // Fundido: el nivel que sale se mueve como la instancia.
                if (e.bone_count > draw.bone_entries) before[draw.bone_entries] = before[draw.bone_entries - 1];
                item.settle = std::memcmp(before, world, sizeof(core::Mat4) * e.bone_count) != 0;

                // Sus clusteres (las marcas de recorte de un fundido van al final:
                // aqui las lleva cada cluster del nivel que entra). Si son los
                // mismos, en los mismos lotes, solo cambian de sitio.
                bool same = !item.fresh && !all && slot.model == draw.model && slot.epoch == p.model_epoch[draw.model];
                std::uint32_t stored = 0;
                for (std::size_t j = item.clusters; j < list.clusters.size(); ++j) {
                    const Cluster& cluster = list.clusters[j];
                    if (cluster.kind == Cluster::kFadeInMark) break;
                    std::uint8_t bits = PersistentActors::kLive;
                    if (!cluster.closed) bits |= PersistentActors::kOpen;
                    if (cluster.kind == Cluster::kDraw) {
                        bits |= PersistentActors::kDrawn;
                        if (cluster.tint_dissolve || draw.lod_fade < 1.0f) bits |= PersistentActors::kDissolve;
                        if (cluster.mesh_candidate) bits |= PersistentActors::kCandidate;
                    } else {
                        bits |= PersistentActors::kDissolve;
                    }
                    out.bits.push_back(bits);
                    if (same) {
                        same = stored < old.cluster_count && p.cluster_bits[old.clusters + stored] == bits;
                        if (same) {
                            const GpuCluster& had = gpu_clusters_[old.clusters + stored];
                            const DrawBatch& batch = draw_batches_[had.group];
                            same = batch.model == cluster.model && batch.group == cluster.group &&
                                   had.first_index == cluster.cluster.first_index &&
                                   had.index_count == cluster.cluster.index_count;
                        }
                    }
                    ++stored;
                }
                list.clusters.resize(item.clusters + stored);
                e.cluster_count = stored;
                item.same_clusters = same && stored == old.cluster_count;
            }
            out.batches.assign(list.clusters.size(), kNone);
        }
    });

    // --- Los lotes: primero sale lo de antes de todos ---
    zone.reset();
    zone.emplace("Lista: lotes");
    for (const Item& item : p.items) {
        if (item.fresh) continue;
        const Extent& old = p.extents[item.draw];
        if (!item.same_clusters) {
            remove_clusters(old);
            if (item.extent.cluster_count != old.cluster_count) p.cluster_pool.give(old.clusters, old.cluster_count);
        }
        if (item.extent.bone_count != old.bone_count) p.bone_pool.give(old.bones, old.bone_count);
        if (item.extent.box_count != old.box_count) p.box_pool.give(old.boxes, old.box_count);
        if (item.extent.lod_box_count != old.lod_box_count) p.lod_box_pool.give(old.lod_boxes, old.lod_box_count);
    }
    // Los de los modelos que cambiaron ya no tienen nada: fuera (sus grupos pueden
    // ser otros, y si van por mesh shaders se decide otra vez).
    const auto drop_model_batches = [&](std::uint32_t model) {
        for (std::uint32_t& batch : p.group_batches[model]) {
            if (batch == kNone) continue;
            BatchState& state = p.batches[batch];
            if (state.live != 0) {
                // (No puede pasar: todos sus objetos se rehacen en este frame.)
                p.drop = true;
                continue;
            }
            p.slot_pool.give(draw_batches_[batch].first_slot, state.reserved);
            if (state.loose) --p.loose_batches;
            const bool touched = state.touched;
            state = BatchState{};
            state.touched = touched;
            draw_batches_[batch] = DrawBatch{};
            p.free_batches.push_back(batch);
            batch = kNone;
        }
        p.group_batches[model].clear();
    };
    if (all) {
        for (std::uint32_t m = 0; m < model_count; ++m) drop_model_batches(m);
    } else {
        for (const std::uint32_t m : p.stale_models) drop_model_batches(m);
    }
    if (all || !p.stale_models.empty()) {
        std::erase_if(draw_batch_order_, [&](std::uint32_t b) { return !p.batches[b].used; });
    }
    p.stale_models.clear();

    // Y entra lo nuevo. Los clusteres del nivel elegido, antes que los que salen de
    // un fundido: quien crea el lote decide si va por mesh shaders.
    const auto batch_for = [&](const Cluster& cluster) -> std::uint32_t {
        std::vector<std::uint32_t>& groups = p.group_batches[cluster.model];
        if (groups.empty()) groups.assign(skinned_models_[cluster.model].drawGroups().size(), kNone);
        std::uint32_t& batch = groups[cluster.group];
        if (batch == kNone) {
            if (!p.free_batches.empty()) {
                batch = p.free_batches.back();
                p.free_batches.pop_back();
            } else {
                batch = static_cast<std::uint32_t>(draw_batches_.size());
                draw_batches_.emplace_back();
                p.batches.emplace_back();
            }
            draw_batches_[batch] = DrawBatch{cluster.model, cluster.group};
            p.batches[batch].used = true;
            p.new_batches.push_back(batch);
        }
        if (p.batches[batch].live == 0) {
            DrawBatch& created = draw_batches_[batch];
            created.mesh = cluster.kind == Cluster::kDraw && cluster.mesh_candidate;
            created.lod = cluster.lod;
            created.bounded = false;
        }
        return batch;
    };
    for (const bool leaving : {false, true}) {
        for (const Item& item : p.items) {
            if (item.same_clusters) continue;
            Built& out = p.built[item.chunk];
            for (std::uint32_t j = item.clusters; j < item.clusters + item.extent.cluster_count; ++j) {
                const Cluster& cluster = out.list.clusters[j];
                if ((cluster.kind == Cluster::kFadeOut) != leaving) continue;
                const std::uint32_t batch = batch_for(cluster);
                // El que sale, en un lote por mesh shaders, va con sus meshlets.
                if (leaving && draw_batches_[batch].mesh &&
                    skinned_models_[cluster.model].meshletRanges(cluster.lod)[cluster.submesh].count == 0) {
                    out.bits[j] = 0;
                    continue;
                }
                BatchState& state = p.batches[batch];
                const std::uint8_t bits = out.bits[j];
                ++state.live;
                if (bits & PersistentActors::kDrawn) ++state.drawn;
                if (bits & PersistentActors::kOpen) ++state.open;
                if (bits & PersistentActors::kDissolve) ++state.dissolve;
                if (bits & PersistentActors::kCandidate) ++state.candidates;
                p.touch(batch);
                out.batches[j] = batch;
            }
        }
    }
    // Lo que queda en cada lote tocado, y sus huecos de comando.
    bool relocated = false;
    for (const std::uint32_t b : p.touched) {
        BatchState& state = p.batches[b];
        state.touched = false;
        if (!state.used) continue;
        DrawBatch& batch = draw_batches_[b];
        batch.capacity = state.live;
        batch.closed = batch.mesh && state.open == 0;
        batch.dissolve = state.dissolve > 0;
        if (state.live > state.reserved) {
            p.slot_pool.give(batch.first_slot, state.reserved);
            state.relocated = state.reserved > 0;
            relocated = relocated || state.relocated;
            state.reserved = std::bit_ceil(std::max(state.live, 4u));
            batch.first_slot = p.slot_pool.take(state.reserved);
        }
        // Lo creo uno que no podia ir por mesh shaders (el nivel que salia de un
        // fundido, una malla abierta) y ya solo quedan de los que si: en el frame
        // que viene, su modelo entero otra vez.
        if (!batch.mesh && state.drawn > 0 && state.candidates == state.drawn &&
            (p.stale_models.empty() || p.stale_models.back() != batch.model)) {
            p.stale_models.push_back(batch.model);
        }
    }
    p.touched.clear();
    if (!p.stale_models.empty()) {
        std::sort(p.stale_models.begin(), p.stale_models.end());
        p.stale_models.erase(std::unique(p.stale_models.begin(), p.stale_models.end()), p.stale_models.end());
        for (const std::uint32_t m : p.stale_models) ++p.model_epoch[m];
    }

    // --- Sitio para lo que cambio de tamano ---
    for (Item& item : p.items) {
        const Extent& old = p.extents[item.draw];
        Extent& e = item.extent;
        e.bones = item.fresh || e.bone_count != old.bone_count ? p.bone_pool.take(e.bone_count) : old.bones;
        e.boxes = item.fresh || e.box_count != old.box_count ? p.box_pool.take(e.box_count) : old.boxes;
        e.lod_boxes = item.fresh || e.lod_box_count != old.lod_box_count ? p.lod_box_pool.take(e.lod_box_count) : old.lod_boxes;
        e.clusters = item.fresh || e.cluster_count != old.cluster_count ? p.cluster_pool.take(e.cluster_count) : old.clusters;
        e.record_key = item.fresh || e.bones != old.bones || e.bone_count != old.bone_count ? 0 : old.record_key;
        item.now_changed = item.before_changed = e.record_key == 0;  // (sitio nuevo: se escribe todo)
    }
    if (p.bone_pool.end() > p.bone_capacity) {
        // Las "de antes" van detras de todas las de ahora: se corren.
        const std::size_t had = p.bone_capacity;
        const std::uint32_t capacity = std::max(p.bone_pool.end() + p.bone_pool.end() / 2, 1024u);
        bone_staging_.resize(static_cast<std::size_t>(capacity) * 2, core::Mat4::identity());
        std::memmove(bone_staging_.data() + capacity, bone_staging_.data() + had, sizeof(core::Mat4) * had);
        p.world_bones.resize(capacity, core::Mat4::identity());
        lightmap_record_staging_.resize(capacity);
        p.bone_capacity = capacity;
        motion_offset_ = capacity;
        p.dirty_now.markAll();
        p.dirty_before.markAll();
        p.dirty_records.markAll();
    }
    if (submesh_bounds_.size() < p.box_pool.end()) submesh_bounds_.resize(p.box_pool.end());
    if (lod_bounds_.size() < p.lod_box_pool.end()) lod_bounds_.resize(p.lod_box_pool.end());
    if (gpu_clusters_.size() < p.cluster_pool.end()) {
        gpu_clusters_.resize(p.cluster_pool.end(), emptyCluster());
        p.cluster_bits.resize(p.cluster_pool.end(), 0);
    }

    // --- Cada uno a su sitio, en paralelo ---
    zone.reset();
    zone.emplace("Lista: a su sitio (hilos)");
    const bool lightmaps = drawRecordLightmaps();
    core::parallelFor(item_count, kBuild, [&](std::size_t begin, std::size_t end) {
        for (std::size_t k = begin; k < end; ++k) {
            Item& item = p.items[k];
            const Built& out = p.built[item.chunk];
            const scene::Actor& actor = actors[item.actor];
            Extent& e = item.extent;
            ActorDraw& draw = p.new_draws[k];
            ActorMotion& motion = p.new_motion[k];
            draw.bone_offset = e.bones;
            if (draw.lod_fade_slot != kNone) draw.lod_fade_slot = e.bones + draw.bone_entries;
            if (draw.lod0_bounds) draw.first_bounds = e.boxes;
            if (draw.per_submesh && draw.lod > 0) draw.first_lod_bounds = e.lod_boxes;
            motion.first_bounds = draw.first_bounds;
            motion.first_lod_bounds = draw.first_lod_bounds;

            const std::size_t bones = e.bone_count;
            if (store(bone_staging_.data() + e.bones, out.list.bones.data() + item.bones, bones)) item.now_changed = true;
            if (store(bone_staging_.data() + p.bone_capacity + e.bones, out.before.data() + item.bones, bones)) {
                item.before_changed = true;
            }
            store(p.world_bones.data() + e.bones, out.world.data() + item.bones, bones);
            store(submesh_bounds_.data() + e.boxes, out.list.submesh_bounds.data() + item.boxes, e.box_count);
            store(lod_bounds_.data() + e.lod_boxes, out.list.lod_bounds.data() + item.lod_boxes, e.lod_box_count);

            for (std::uint32_t j = 0; j < e.cluster_count; ++j) {
                const Cluster& from = out.list.clusters[item.clusters + j];
                GpuCluster cluster = from.cluster;
                cluster.instance = cluster.instance - item.bones + e.bones;  // (era el hueco de su tramo)
                GpuCluster& to = gpu_clusters_[e.clusters + j];
                if (item.same_clusters) {
                    cluster.group = to.group;
                    cluster.first_slot = to.first_slot;  // (si su lote se mudo, abajo)
                    cluster.first_meshlet = to.first_meshlet;
                    cluster.meshlet_count = to.meshlet_count;
                    cluster.mesh = to.mesh;
                } else {
                    p.cluster_bits[e.clusters + j] = out.bits[item.clusters + j];
                    const std::uint32_t batch = out.batches[item.clusters + j];
                    if (batch == kNone) {
                        cluster = emptyCluster();
                    } else {
                        cluster.group = batch;
                        cluster.first_slot = draw_batches_[batch].first_slot;
                        if (draw_batches_[batch].mesh) {
                            const SkinnedModel::MeshletRange range =
                                skinned_models_[from.model].meshletRanges(from.lod)[from.submesh];
                            cluster.first_meshlet = range.first;
                            cluster.meshlet_count = range.count;
                            cluster.mesh = 1;
                        }
                    }
                }
                if (store(&to, &cluster, 1)) item.clusters_changed = true;
            }

            // Su registro (tinte, lightmap, fundido), solo si cambia algo de el.
            std::uint64_t key = mix(1, actor.tint);
            key = mix(key, actor.lightmap_scale_offset);
            key = mix(mix(key, actor.instance_data[0]), actor.instance_data[1]);
            key = mix(key, static_cast<std::uint64_t>(std::bit_cast<std::uint32_t>(actor.emission_scale)) << 32 |
                               static_cast<std::uint32_t>(actor.lightmap_layer));
            key = mix(key, static_cast<std::uint64_t>(std::bit_cast<std::uint32_t>(draw.lod_fade)) << 32 |
                               (actor.receive_decals ? 1u : 0u) | (actor.vertex_color ? 2u : 0u) |
                               (draw.lod_fade_flip ? 4u : 0u) | (draw.per_submesh ? 8u : 0u) | (lightmaps ? 16u : 0u));
            key = mix(key, static_cast<std::uint64_t>(p.model_epoch[draw.model]) << 32 | draw.bone_entries);
            key |= 1;  // (0: sin hacer)
            if (all || key != e.record_key) {
                fillDrawRecords(draw, actor, lightmaps);
                item.records_changed = true;
                e.record_key = key;
            }

            Slot& slot = p.slots[item.draw];
            slot.revision = actor.revision;
            slot.center = draw.bounds_center;
            slot.radius = draw.bounds_radius;
            slot.scale = draw.max_scale;
            slot.model = draw.model;
            slot.epoch = p.model_epoch[draw.model];
            slot.lod = static_cast<std::uint8_t>(draw.lod);
            slot.shape = draw.shape;
            slot.tiny = draw.tiny;
            slot.settle = item.settle;
            slot.rest_at = draw.mobile ? static_cast<float>(motion.moved_at + movingRest(motion.parks)) : PersistentActors::kNever;
            slot.always = actor.revision == 0 || !draw.per_submesh || draw.viewmodel || draw.lod_fade < 1.0f ||
                          draw.morph != kNone || !actor.blend_weights.empty();
            p.extents[item.draw] = e;
            actor_draws_[item.draw] = draw;
            draw_lites_[item.draw] = liteOf(draw);
            actor_motion_[item.draw] = motion;
        }
    });
    // (Los modelos que se rehacen en el frame que viene: sus objetos, con la cuenta
    // de antes para que salgan todos.)
    for (const std::uint32_t m : p.stale_models) {
        for (Slot& slot : p.slots) {
            if (slot.model == m) slot.epoch = p.model_epoch[m] - 1;
        }
    }

    // --- Lo que queda, en serie ---
    zone.reset();
    zone.emplace("Lista: juntar");
    for (std::size_t k = 0; k < item_count; ++k) {
        const Item& item = p.items[k];
        const Extent& e = p.extents[item.draw];
        p.mark(item, e);
        Slot& slot = p.slots[item.draw];
        if (slot.is_virtual != p.new_draws[k].virtual_drawn) {
            slot.is_virtual = p.new_draws[k].virtual_drawn;
            p.virtual_draws += slot.is_virtual ? 1u : 0xFFFFFFFFu;
        }
        if (item.same_clusters) ++p.stats.moved_in_place;
        if (!item.clusters_changed) continue;
        // La caja de cada lote, con la de sus clusteres (drawGpuClusters).
        for (std::uint32_t c = e.clusters; c < e.clusters + e.cluster_count; ++c) {
            if (p.cluster_bits[c] == 0) continue;
            const GpuCluster& cluster = gpu_clusters_[c];
            const Vec3 low{cluster.bounds_min.x, cluster.bounds_min.y, cluster.bounds_min.z};
            const Vec3 high{cluster.bounds_max.x, cluster.bounds_max.y, cluster.bounds_max.z};
            DrawBatch& batch = draw_batches_[cluster.group];
            if (!batch.bounded) {
                batch.bounds = core::Aabb{low, high};
                batch.bounded = true;
            } else {
                batch.bounds.min = Vec3{std::min(batch.bounds.min.x, low.x), std::min(batch.bounds.min.y, low.y),
                                        std::min(batch.bounds.min.z, low.z)};
                batch.bounds.max = Vec3{std::max(batch.bounds.max.x, high.x), std::max(batch.bounds.max.y, high.y),
                                        std::max(batch.bounds.max.z, high.z)};
            }
            if (item.same_clusters) p.loosen(cluster.group);  // se movio: la de antes sobra
        }
    }
    for (std::size_t c = 0; c < build_count; ++c) {
        const Built& out = p.built[c];
        const Chunk& list = out.list;
        for (const ActorListScratch::Fade& fade : list.fades) {
            if (fade.erase) {
                lod_fades_.erase(fade.identity);
            } else {
                lod_fades_.insert_or_assign(fade.identity, fade.value);
            }
        }
        moved_spheres_.insert(moved_spheres_.end(), list.moved_spheres.begin(), list.moved_spheres.end());
        moved_sphere_animated_.insert(moved_sphere_animated_.end(), list.moved_animated.begin(), list.moved_animated.end());
        set_changes += list.set_changes;
        viewmodel_draws_ += list.viewmodel_draws;
        p.triangles += static_cast<std::uint64_t>(out.triangles);
        p.submeshes += static_cast<std::uint32_t>(out.submeshes);
        p.small += static_cast<std::uint32_t>(out.small);
        p.simplified += static_cast<std::uint32_t>(out.simplified);
        p.detail_shadows += static_cast<std::uint32_t>(out.detail_shadows);
        // Sombra del arma en primera persona: una copia con su transform real (ver
        // updateActors).
        for (const std::uint32_t k : list.viewmodel_shadows) {
            const scene::Actor& actor = actors[p.items[k].actor];
            ActorDraw shadow = p.new_draws[k];
            shadow.transform = actor.transform;
            shadow.bounds_center = actor.bounds_center;
            shadow.bounds_radius = actor.bounds_radius;
            shadow.per_submesh = false;
            shadow.viewmodel = false;
            shadow.cast_shadows = true;
            shadow.shadows_only = true;
            shadow.lod_fade_slot = kNone;
            shadow.shadow_lod = shadow.lod;
            viewmodel_shadow_draws_.push_back(shadow);
        }
    }
    lod_triangles_ = p.triangles;
    lod_actors_ = p.simplified;
    culled_small_ = p.small;
    culled_detail_shadows_ = p.detail_shadows;
    p.stats.draws = static_cast<std::uint32_t>(p.slots.size());
    p.stats.rebuilt = static_cast<std::uint32_t>(item_count);
    p.stats.submeshes = p.submeshes;

    // Lotes que se mudaron a otros huecos de comando: los clusteres que ya tenian.
    if (relocated) {
        constexpr std::size_t kClusters = 4096;
        const std::size_t count = gpu_clusters_.size();
        const std::size_t chunks = (count + kClusters - 1) / kClusters;
        if (p.patched.size() < chunks) p.patched.resize(chunks);
        core::parallelFor(chunks, 1, [&](std::size_t begin, std::size_t end) {
            for (std::size_t c = begin; c < end; ++c) {
                std::vector<Run>& runs = p.patched[c];
                runs.clear();
                const std::size_t last = std::min(count, (c + 1) * kClusters);
                for (std::size_t i = c * kClusters; i < last; ++i) {
                    if (p.cluster_bits[i] == 0) continue;
                    GpuCluster& cluster = gpu_clusters_[i];
                    if (!p.batches[cluster.group].relocated) continue;
                    cluster.first_slot = draw_batches_[cluster.group].first_slot;
                    if (!runs.empty() && runs.back().first + runs.back().count == i) {
                        ++runs.back().count;
                    } else {
                        runs.push_back(Run{static_cast<std::uint32_t>(i), 1});
                    }
                }
            }
        });
        for (std::size_t c = 0; c < chunks; ++c) {
            for (const Run& run : p.patched[c]) p.dirty_clusters.mark(run.first, run.count);
        }
        for (BatchState& state : p.batches) state.relocated = false;
    }

    // --- El orden de dibujo: por modelo y material (menos cambios de buffers) ---
    const auto drawn_first = [&](std::uint32_t a, std::uint32_t b) {
        const DrawBatch& x = draw_batches_[a];
        const DrawBatch& y = draw_batches_[b];
        return x.model != y.model ? x.model < y.model : x.group < y.group;
    };
    if (p.frame % 64 == 0) {
        // Los que llevan vacios un rato, fuera (drawGpuClusters los salta).
        std::erase_if(draw_batch_order_, [&](std::uint32_t b) {
            BatchState& state = p.batches[b];
            if (state.live != 0) return false;
            p.slot_pool.give(draw_batches_[b].first_slot, state.reserved);
            if (state.loose) --p.loose_batches;
            p.group_batches[draw_batches_[b].model][draw_batches_[b].group] = kNone;
            state = BatchState{};
            draw_batches_[b] = DrawBatch{};
            p.free_batches.push_back(b);
            return true;
        });
    }
    if (!p.new_batches.empty()) {
        std::sort(p.new_batches.begin(), p.new_batches.end(), drawn_first);
        const auto middle = static_cast<std::ptrdiff_t>(draw_batch_order_.size());
        draw_batch_order_.insert(draw_batch_order_.end(), p.new_batches.begin(), p.new_batches.end());
        std::inplace_merge(draw_batch_order_.begin(), draw_batch_order_.begin() + middle, draw_batch_order_.end(),
                           drawn_first);
        p.new_batches.clear();
    }

    // Las cajas de los lotes solo crecen: de vez en cuando, las de los que
    // perdieron algo o lo movieron, de nuevo.
    if (p.loose_batches > 0 && p.frame % 32 == 0) {
        const std::size_t count = gpu_clusters_.size();
        const std::size_t size = std::max<std::size_t>(4096, (count + 7) / 8);
        const std::size_t chunks = (count + size - 1) / size;
        if (p.chunk_bounds.size() < chunks) p.chunk_bounds.resize(chunks);
        const core::Aabb none{Vec3{1.0e30f, 1.0e30f, 1.0e30f}, Vec3{-1.0e30f, -1.0e30f, -1.0e30f}};
        core::parallelFor(chunks, 1, [&](std::size_t begin, std::size_t end) {
            for (std::size_t c = begin; c < end; ++c) {
                std::vector<core::Aabb>& bounds = p.chunk_bounds[c];
                bounds.assign(draw_batches_.size(), none);
                const std::size_t last = std::min(count, (c + 1) * size);
                for (std::size_t i = c * size; i < last; ++i) {
                    if (p.cluster_bits[i] == 0) continue;
                    const GpuCluster& cluster = gpu_clusters_[i];
                    if (!p.batches[cluster.group].loose) continue;
                    core::Aabb& box = bounds[cluster.group];
                    box.min = Vec3{std::min(box.min.x, cluster.bounds_min.x), std::min(box.min.y, cluster.bounds_min.y),
                                   std::min(box.min.z, cluster.bounds_min.z)};
                    box.max = Vec3{std::max(box.max.x, cluster.bounds_max.x), std::max(box.max.y, cluster.bounds_max.y),
                                   std::max(box.max.z, cluster.bounds_max.z)};
                }
            }
        });
        for (std::size_t b = 0; b < draw_batches_.size(); ++b) {
            if (!p.batches[b].loose) continue;
            p.batches[b].loose = false;
            if (p.batches[b].live == 0) continue;
            core::Aabb box = none;
            for (std::size_t c = 0; c < chunks; ++c) {
                const core::Aabb& part = p.chunk_bounds[c][b];
                box.min = Vec3{std::min(box.min.x, part.min.x), std::min(box.min.y, part.min.y), std::min(box.min.z, part.min.z)};
                box.max = Vec3{std::max(box.max.x, part.max.x), std::max(box.max.y, part.max.y), std::max(box.max.z, part.max.z)};
            }
            draw_batches_[b].bounds = box;
        }
        p.loose_batches = 0;
    }
    draw_slot_count_ = p.slot_pool.end();
}

// Los dibujos de la geometria virtualizada (collectVirtualDraws) sin recorrer los
// demas: en una ciudad son unos pocos.
bool VulkanRenderer::persistentVirtualDraws(std::vector<std::uint32_t>& draws) const {
    if (!actor_lists_persistent_) return false;
    const PersistentActors& p = *persistent_actors_;
    draws.clear();
    if (p.virtual_draws == 0) return true;
    for (std::uint32_t d = 0; d < p.slots.size(); ++d) {
        if (p.slots[d].is_virtual) draws.push_back(d);
    }
    return true;
}

void VulkanRenderer::uploadPersistentClusters(std::uint32_t frame_index) {
    PersistentActors& p = *persistent_actors_;
    const auto start = std::chrono::steady_clock::now();
    const auto count = static_cast<std::uint32_t>(gpu_clusters_.size());
    gpu_culling_.prepareClusters(device_, frame_index, count, static_cast<std::uint32_t>(draw_batches_.size()),
                                 draw_slot_count_, camera_buffers_);
    if (p.culling_generation != gpu_culling_.generation()) {
        p.culling_generation = gpu_culling_.generation();
        p.dirty_clusters.markAll();  // crecieron: los de todos los frames son nuevos
    }
    p.dirty_clusters.take(frame_index, count, p.runs);
    p.stats.uploaded_bytes += copyRuns(p.runs, p.pieces, [&](std::uint32_t first, std::uint32_t elements) {
        gpu_culling_.writeClusters(frame_index, gpu_clusters_.data(), first, elements);
    });
    frame_timings_.culling_ms +=
        std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - start).count();
}

void VulkanRenderer::uploadPersistentBones(std::uint32_t frame_index) {
    PersistentActors& p = *persistent_actors_;
    // (Detras van las posiciones de antes de las formas de mezcla: las escribe
    // morph.comp, no hay nada que copiar.)
    if (ensureBoneCapacity(frame_index, bone_staging_.size())) {
        p.dirty_now.markAll(frame_index);
        p.dirty_before.markAll(frame_index);
    }
    const VulkanBuffer& bones = bone_buffers_[frame_index];
    const std::uint32_t used = p.bone_pool.end();
    for (const std::uint32_t half : {0u, p.bone_capacity}) {
        (half == 0 ? p.dirty_now : p.dirty_before).take(frame_index, used, p.runs);
        p.stats.uploaded_bytes += copyRuns(p.runs, p.pieces, [&](std::uint32_t first, std::uint32_t count) {
            bones.write(bone_staging_.data() + half + first, sizeof(core::Mat4) * count,
                        sizeof(core::Mat4) * (static_cast<vk::DeviceSize>(half) + first));
        });
        if (p.bone_capacity == 0) break;
    }
    if (frame_index < lightmap_record_buffers_.size()) {
        if (ensureLightmapRecordCapacity(frame_index, p.bone_capacity)) p.dirty_records.markAll(frame_index);
        const VulkanBuffer& records = lightmap_record_buffers_[frame_index];
        p.dirty_records.take(frame_index, used, p.runs);
        p.stats.uploaded_bytes += copyRuns(p.runs, p.pieces, [&](std::uint32_t first, std::uint32_t count) {
            records.write(lightmap_record_staging_.data() + first, sizeof(GpuLightmapRecord) * count,
                          sizeof(GpuLightmapRecord) * static_cast<vk::DeviceSize>(first));
        });
    }
}

// CRAMION_CHECK_ACTORS: antes de actualizar (frame_index = UINT32_MAX) guarda lo que
// habia; despues, rehace todos los dibujos desde cero con ello y los compara.
void VulkanRenderer::checkPersistentActors(const scene::Scene& scene, std::uint32_t frame_index, const ActorListView& view) {
    PersistentActors& p = *persistent_actors_;
    PersistentActors::Check& check = p.check;
    if (frame_index == UINT32_MAX) {
        check.draws = actor_draws_;
        check.motion = actor_motion_;
        check.extents = p.extents;
        check.boxes = submesh_bounds_;
        check.lod_boxes = lod_bounds_;
        check.world = p.world_bones;
        check.fades = lod_fades_;
        check.by_id.clear();
        for (std::uint32_t d = 0; d < check.draws.size(); ++d) check.by_id.try_emplace(check.draws[d].id, d);
        return;
    }
    ++check.frames;
    const auto fail = [&](const char* what, std::uint64_t a = 0, std::uint64_t b = 0) {
        if (++check.errors <= 40) {
            std::cerr << "[Actores] MAL en el frame " << p.frame << ": " << what << " (" << a << ", " << b << ")\n";
        }
    };
    const auto same = [](const auto& a, const auto& b) { return std::memcmp(&a, &b, sizeof(a)) == 0; };
    const std::vector<scene::Actor>& actors = scene.actors();

    // La lista: cada actor con su modelo en la GPU, una vez.
    std::uint32_t expected = 0;
    std::vector<float> pixels(skinned_models_.size(), 0.0f);
    std::vector<float> texels(skinned_models_.size(), 0.0f);
    for (std::uint32_t i = 0; i < actors.size(); ++i) {
        const scene::Actor& actor = actors[i];
        if (actor.model >= skinned_models_.size()) continue;
        if (model_streaming_ || scene.variantBaseOnly(actor.model)) {
            const float distance = std::max(core::length(actor.bounds_center - view.camera_position), 0.01f);
            pixels[actor.model] = std::max(pixels[actor.model], actor.bounds_radius * view.pixels_per_unit / distance);
        }
        if (texture_streaming_) {
            texels[actor.model] = std::max(texels[actor.model], texelNeed(actor, view.camera_position,
                                                                          view.texel_pixels_per_meter, view.orthographic));
        }
        if (!modelResident(actor.model)) continue;
        ++expected;
        const std::uint32_t d = i < p.draw_of_actor.size() ? p.draw_of_actor[i] : kNone;
        if (d >= actor_draws_.size()) {
            fail("un actor sin dibujo", i, d);
        } else if (actor_draws_[d].scene_actor != i || p.slots[d].scene_actor != i ||
                   actor_draws_[d].id != (actor.id != 0 ? actor.id : (kIndexIdentity | i))) {
            fail("un dibujo de otro actor", i, d);
        }
    }
    if (expected != actor_draws_.size() || p.slots.size() != actor_draws_.size() ||
        actor_motion_.size() != actor_draws_.size() || p.extents.size() != actor_draws_.size() ||
        draw_lites_.size() != actor_draws_.size()) {
        fail("otro numero de dibujos", expected, actor_draws_.size());
        return;
    }
    for (std::size_t m = 0; m < skinned_models_.size(); ++m) {
        if (pixels[m] > (m < model_pixels_.size() ? model_pixels_[m] : 0.0f)) fail("pixeles de un modelo", m);
        if (texels[m] > (m < model_texel_need_.size() ? model_texel_need_[m] : 0.0f)) fail("texeles de un modelo", m);
    }

    // Cada dibujo, desde cero (con los fundidos como estaban antes de este frame).
    std::swap(lod_fades_, check.fades);
    ActorListScratch::Chunk& out = check.chunk;
    std::vector<std::uint8_t> owned_bones(p.bone_capacity, 0);
    std::vector<std::uint8_t> owned_clusters(gpu_clusters_.size(), 0);
    std::uint64_t triangles = 0;
    std::uint32_t small = 0, simplified = 0, detail = 0, virtual_draws = 0, submeshes = 0;
    std::size_t spheres = 0;
    for (std::uint32_t d = 0; d < actor_draws_.size(); ++d) {
        const ActorDraw& have = actor_draws_[d];
        const PersistentActors::Extent& e = p.extents[d];
        const scene::Actor& actor = actors[have.scene_actor];
        const auto found = check.by_id.find(have.id);
        const ActorMotion* before = found != check.by_id.end() ? &check.motion[found->second] : nullptr;
        out.clear();
        ActorDraw want;
        ActorMotion motion;
        (*view.build)(out, ActorListView::Prep{have.scene_actor, kNone, have.id, have.morph}, want, &motion, before, check.boxes,
                      check.lod_boxes, d);
        ++check.draws_checked;
        if (want.per_submesh != have.per_submesh || want.model != have.model || !same(want.transform, have.transform) ||
            !same(want.bounds_center, have.bounds_center) || want.bounds_radius != have.bounds_radius) {
            fail("sitio o modelo", d, have.scene_actor);
        }
        if (!same(want.world_box, have.world_box)) fail("caja en el mundo", d, have.lod);
        if (!same(liteOf(want), draw_lites_[d])) fail("la ficha corta", d, have.scene_actor);
        submeshes += static_cast<std::uint32_t>(skinned_models_[have.model].submeshes().size());
        if (want.cast_shadows != have.cast_shadows || want.shadows_only != have.shadows_only || want.dissolve != have.dissolve ||
            want.smooth_fade != have.smooth_fade || want.opacity != have.opacity || want.layers != have.layers ||
            want.viewmodel != have.viewmodel || want.actor_shadows_only != have.actor_shadows_only) {
            fail("sombras, opacidad o capas", d, have.scene_actor);
        }
        if (want.lod != have.lod || want.shadow_lod != have.shadow_lod || want.tiny != have.tiny ||
            want.max_scale != have.max_scale) {
            fail("nivel de detalle", want.lod, have.lod);
        }
        if (want.lod_fade != have.lod_fade || want.lod_fade_from != have.lod_fade_from ||
            want.lod_fade_flip != have.lod_fade_flip || (want.lod_fade_slot != kNone) != (have.lod_fade_slot != kNone)) {
            fail("fundido", d, have.scene_actor);
        }
        if (want.virtual_drawn != have.virtual_drawn || want.virtual_shadow != have.virtual_shadow) fail("virtualizada", d);
        if (want.bone_entries != have.bone_entries || out.bones.size() != e.bone_count || have.bone_offset != e.bones ||
            e.bones + e.bone_count > p.bone_capacity) {
            fail("cuantos huesos", out.bones.size(), e.bone_count);
            continue;
        }
        // Huesos de ahora, en el mundo y los de antes.
        const std::uint32_t only = want.bone_entries - (want.per_submesh ? 1u : 0u);
        const bool known = before != nullptr && check.draws[found->second].model == want.model &&
                           check.draws[found->second].bone_entries == want.bone_entries;
        for (std::uint32_t b = 0; b < e.bone_count; ++b) {
            if (owned_bones[e.bones + b]++ != 0) fail("dos dibujos en el mismo hueco", d, e.bones + b);
            if (!same(out.bones[b], bone_staging_[e.bones + b])) fail("un hueso", d, b);
            const core::Mat4 world = b < only ? want.transform * out.bones[b] : out.bones[b];
            if (!same(world, p.world_bones[e.bones + b])) fail("un hueso en el mundo", d, b);
            const std::uint32_t from = std::min(b, want.bone_entries - 1);  // (el que sale de un fundido, el de la instancia)
            const core::Mat4 previous = known ? check.world[check.extents[found->second].bones + from] : world;
            if (!same(previous, bone_staging_[static_cast<std::size_t>(p.bone_capacity) + e.bones + b])) {
                fail("un hueso del frame anterior", d, b);
            }
        }
        // Cajas.
        if (want.lod0_bounds != have.lod0_bounds || out.submesh_bounds.size() != e.box_count ||
            out.lod_bounds.size() != e.lod_box_count) {
            fail("cuantas cajas", d);
        } else {
            for (std::uint32_t b = 0; b < e.box_count; ++b) {
                if (!same(out.submesh_bounds[b], submesh_bounds_[have.first_bounds + b])) fail("una caja", d, b);
            }
            for (std::uint32_t b = 0; b < e.lod_box_count; ++b) {
                if (!same(out.lod_bounds[b], lod_bounds_[have.first_lod_bounds + b])) fail("una caja de un LOD", d, b);
            }
        }
        // Clusteres.
        std::uint32_t c = 0;
        for (const ActorListScratch::Cluster& cluster : out.clusters) {
            if (cluster.kind == ActorListScratch::Cluster::kFadeInMark) continue;
            if (c >= e.cluster_count) {
                fail("faltan clusteres", d, out.clusters.size());
                break;
            }
            const std::uint32_t at = e.clusters + c++;
            if (owned_clusters[at]++ != 0) fail("dos dibujos en el mismo cluster", d, at);
            const GpuCluster& have_cluster = gpu_clusters_[at];
            if (p.cluster_bits[at] == 0) {
                // Sin meshlets en un lote por mesh shaders: no se dibuja.
                if (cluster.kind != ActorListScratch::Cluster::kFadeOut || have_cluster.index_count != 0) fail("un cluster vacio", d, at);
                continue;
            }
            const DrawBatch& batch = draw_batches_[have_cluster.group];
            const bool dissolve = cluster.kind == ActorListScratch::Cluster::kFadeOut || cluster.tint_dissolve || want.lod_fade < 1.0f;
            if (batch.model != cluster.model || batch.group != cluster.group || have_cluster.first_slot != batch.first_slot ||
                have_cluster.first_index != cluster.cluster.first_index || have_cluster.index_count != cluster.cluster.index_count ||
                have_cluster.instance != cluster.cluster.instance + e.bones ||
                !same(have_cluster.bounds_min, cluster.cluster.bounds_min) ||
                !same(have_cluster.bounds_max, cluster.cluster.bounds_max) || (have_cluster.mesh != 0) != batch.mesh ||
                (dissolve && !batch.dissolve) || (batch.closed && !cluster.closed)) {
                fail("un cluster", d, at);
            }
            if (batch.mesh) {
                const SkinnedModel::MeshletRange range = skinned_models_[cluster.model].meshletRanges(cluster.lod)[cluster.submesh];
                if (have_cluster.first_meshlet != range.first || have_cluster.meshlet_count != range.count) fail("los meshlets", d, at);
            }
        }
        if (c != e.cluster_count) fail("sobran clusteres", d, e.cluster_count);
        // Registros por instancia: los de ahora, hechos otra vez en su sitio.
        std::vector<GpuLightmapRecord> records(lightmap_record_staging_.begin() + e.bones,
                                               lightmap_record_staging_.begin() + e.bones + e.bone_count);
        fillDrawRecords(have, actor, drawRecordLightmaps());
        if (std::memcmp(records.data(), lightmap_record_staging_.data() + e.bones, sizeof(GpuLightmapRecord) * e.bone_count) != 0) {
            fail("un registro", d, have.scene_actor);
        }
        if (p.slots[d].is_virtual != have.virtual_drawn) fail("la marca de virtualizada", d);
        virtual_draws += have.virtual_drawn ? 1u : 0u;
        triangles += out.lod_triangles;
        small += out.culled_small;
        simplified += out.lod_actors;
        detail += out.culled_detail_shadows;
        spheres += out.moved_spheres.size();
    }
    std::swap(lod_fades_, check.fades);
    std::unordered_map<std::uint64_t, std::uint32_t> here;
    for (std::uint32_t d = 0; d < actor_draws_.size(); ++d) here.try_emplace(actor_draws_[d].id, d);
    for (const ActorMotion& gone : check.motion) {
        if (gone.cast_shadows && !here.contains(gone.id)) ++spheres;
    }
    if (spheres != moved_spheres_.size()) fail("las esferas que se movieron", spheres, moved_spheres_.size());
    if (triangles != lod_triangles_ || small != culled_small_ || simplified != lod_actors_ || detail != culled_detail_shadows_ ||
        virtual_draws != p.virtual_draws || submeshes != p.submeshes) {
        fail("las cuentas del frame", triangles, lod_triangles_);
    }
    // Los lotes: lo que dicen tener, contado otra vez.
    std::vector<PersistentActors::BatchState> counted(draw_batches_.size());
    for (std::uint32_t c = 0; c < gpu_clusters_.size(); ++c) {
        const std::uint8_t bits = p.cluster_bits[c];
        const GpuCluster& cluster = gpu_clusters_[c];
        if (bits == 0) {
            if (cluster.index_count != 0 || cluster.bounds_min.x < cluster.bounds_max.x) fail("un hueco con algo", c);
            continue;
        }
        if (owned_clusters[c] == 0) fail("un cluster sin dueno", c);
        if (cluster.group >= draw_batches_.size() || !p.batches[cluster.group].used) {
            fail("un cluster sin lote", c, cluster.group);
            continue;
        }
        ++counted[cluster.group].live;
        counted[cluster.group].drawn += (bits & PersistentActors::kDrawn) ? 1u : 0u;
        counted[cluster.group].open += (bits & PersistentActors::kOpen) ? 1u : 0u;
        counted[cluster.group].dissolve += (bits & PersistentActors::kDissolve) ? 1u : 0u;
        counted[cluster.group].candidates += (bits & PersistentActors::kCandidate) ? 1u : 0u;
        const core::Aabb& box = draw_batches_[cluster.group].bounds;
        if (cluster.bounds_min.x < box.min.x || cluster.bounds_min.y < box.min.y || cluster.bounds_min.z < box.min.z ||
            cluster.bounds_max.x > box.max.x || cluster.bounds_max.y > box.max.y || cluster.bounds_max.z > box.max.z ||
            !draw_batches_[cluster.group].bounded) {
            fail("un cluster fuera de la caja de su lote", c, cluster.group);
        }
    }
    std::vector<std::uint8_t> owned_slots(draw_slot_count_, 0);
    std::vector<std::uint8_t> ordered(draw_batches_.size(), 0);
    for (std::size_t k = 0; k < draw_batch_order_.size(); ++k) {
        const std::uint32_t b = draw_batch_order_[k];
        if (ordered[b]++ != 0 || !p.batches[b].used) fail("el orden de los lotes", b);
        if (k == 0) continue;
        const DrawBatch& x = draw_batches_[draw_batch_order_[k - 1]];
        const DrawBatch& y = draw_batches_[b];
        if (y.model < x.model || (y.model == x.model && y.group <= x.group)) fail("lotes sin ordenar", x.model, y.model);
    }
    for (std::uint32_t b = 0; b < draw_batches_.size(); ++b) {
        const PersistentActors::BatchState& state = p.batches[b];
        const DrawBatch& batch = draw_batches_[b];
        if (!state.used) {
            if (counted[b].live != 0 || ordered[b] != 0) fail("un lote libre con algo", b);
            continue;
        }
        if (ordered[b] == 0) fail("un lote que no se dibuja", b);
        if (state.live != counted[b].live || state.drawn != counted[b].drawn || state.open != counted[b].open ||
            state.dissolve != counted[b].dissolve || state.candidates != counted[b].candidates || batch.capacity != state.live ||
            batch.dissolve != (state.dissolve > 0) || (state.live > 0 && batch.closed != (batch.mesh && state.open == 0))) {
            fail("las cuentas de un lote", b, state.live);
        }
        if (state.live > state.reserved || batch.first_slot + state.reserved > draw_slot_count_) {
            fail("los huecos de un lote", b, state.reserved);
            continue;
        }
        for (std::uint32_t s = batch.first_slot; s < batch.first_slot + state.reserved; ++s) {
            if (owned_slots[s]++ != 0) fail("dos lotes en el mismo hueco", b, s);
        }
    }
    if (check.frames % 30 == 0) {
        std::cout << "[Actores] comprobados " << check.draws_checked << " dibujos en " << check.frames << " frames ("
                  << p.stats.draws << " en la lista, " << p.stats.rebuilt << " rehechos, " << p.stats.entered << " entran, "
                  << p.stats.left << " salen, " << draw_batch_order_.size() << " lotes, " << gpu_clusters_.size()
                  << " clusteres): " << check.errors << " diferencias" << std::endl;
    }
}

// La otra mitad de la comprobacion: los buffers de este frame, leidos de vuelta.
void VulkanRenderer::checkPersistentUploads(std::uint32_t frame_index) {
    PersistentActors& p = *persistent_actors_;
    const std::uint32_t used = p.bone_pool.end();
    const auto compare = [&](const char* what, const VulkanBuffer& buffer, const void* source, std::size_t first, std::size_t count) {
        const auto* mapped = static_cast<const std::byte*>(buffer.mapped());
        if (mapped == nullptr || count == 0) return;
        // (Memoria sin cache para la CPU: de una vez a una copia.)
        std::vector<std::byte> copy(count * 64);
        std::memcpy(copy.data(), mapped + first * 64, copy.size());
        if (std::memcmp(copy.data(), source, copy.size()) == 0) return;
        std::size_t bad = 0;
        std::size_t where = 0;
        for (std::size_t i = 0; i < count; ++i) {
            if (std::memcmp(copy.data() + i * 64, static_cast<const std::byte*>(source) + i * 64, 64) == 0) continue;
            if (bad++ == 0) where = i;
        }
        p.check.errors += bad;
        std::cerr << "[Actores] MAL en la GPU en el frame " << p.frame << ": " << bad << " de " << count << " " << what
                  << " (el primero, " << where << ")\n";
    };
    compare("matrices", bone_buffers_[frame_index], bone_staging_.data(), 0, used);
    compare("matrices de antes", bone_buffers_[frame_index], bone_staging_.data() + p.bone_capacity, p.bone_capacity, used);
    if (frame_index < lightmap_record_buffers_.size()) {
        compare("registros", lightmap_record_buffers_[frame_index], lightmap_record_staging_.data(), 0, used);
    }
    compare("clusteres", gpu_culling_.clusterBuffer(frame_index), gpu_clusters_.data(), 0, gpu_clusters_.size());
}

}  // namespace cramion::gfx
