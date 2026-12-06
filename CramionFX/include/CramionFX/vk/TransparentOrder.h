#ifndef CRAMION_VK_TRANSPARENT_ORDER_H
#define CRAMION_VK_TRANSPARENT_ORDER_H

#include "CramionFX/core/Math.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <span>
#include <vector>

namespace cramion::gfx {

// Orden entre familias de lo transparente (Cramion 3.0, CVar
// render.TransparentSort). Antes cada familia iba en su propia pasada y en
// un orden fijo (vidrio, sprites, particulas, VFX): el humo detras de una
// ventana se pintaba ENCIMA del vidrio. Ahora se ordenan juntas de atras
// adelante por su distancia a la camara (con una camara ortografica, por su
// profundidad: TransparentSortKey), a un coste razonable:
//
//   - Piezas "gruesas": cada submalla de vidrio, cada lote de sprites (misma
//     textura seguida) y cada efecto del VFX Graph. Cada familia ya llega en
//     su orden de dibujo (el vidrio de atras adelante, los VFX por su orden y
//     distancia, los sprites por capa); se mezclan (k-way) SIN cambiar ese
//     orden interno, cogiendo siempre la cabeza mas lejana.
//   - Particulas de la CPU: son muchas y finas, asi que no se mezclan una a
//     una: cada una cae en el "hueco" de la secuencia gruesa que le toca (el
//     de antes de la primera pieza que va por delante de ella). Con los
//     minimos acumulados la busqueda es binaria, y el reparto es estable (las
//     de mezcla alfa siguen de atras adelante dentro de su hueco).
//
// Empates (misma clave, como en 2D con todo en z = 0 y la camara
// ortografica): el orden de siempre de las familias (vidrio, sprites,
// particulas, VFX).
//
// Coste: como mucho 2 x (piezas + 1) tandas de particulas (alfa y aditivas)
// mas una tanda por cada cambio de familia de las piezas; sin piezas
// gruesas, exactamente como antes.

enum class TransparentFamily : std::uint8_t {
    Glass = 0,      // vidrio y .crshader transparentes (cada submalla)
    Sprites = 1,    // lotes de sprites y tilemaps 2D
    Particles = 2,  // particulas de la CPU (finas: en los huecos)
    Vfx = 3,        // efectos del VFX Graph (cada uno)
};

// Una pieza gruesa en la secuencia final.
struct TransparentPiece {
    TransparentFamily family = TransparentFamily::Glass;
    std::uint32_t index = 0;  // en la lista de su familia (su orden de dibujo)
    float distance = 0.0f;    // a la camara: mas lejos se dibuja antes
};

// Una tanda de dibujo: `count` piezas seguidas de una familia desde `first`
// (en su lista), o las particulas del hueco `first` (count = 1).
struct TransparentRun {
    TransparentFamily family = TransparentFamily::Glass;
    std::uint32_t first = 0;
    std::uint32_t count = 0;
};

// La clave de orden de un punto (la "distancia" de las piezas y de las
// particulas). En perspectiva, su distancia a la camara (no cambia al girar
// la vista). Con una camara ortografica (2D), su profundidad a lo largo de la
// vista, como el modo por defecto de Unity: con la distancia, un sprite en una
// esquina de la pantalla quedaba "mas lejos" que una particula del centro
// aunque los dos estuvieran en z = 0, y la particula acababa detras de las
// capas de delante. Con la profundidad, lo que esta en un mismo plano frente a
// la camara empata y manda el orden de siempre de las familias.
struct TransparentSortKey {
    core::Vec3 eye{};
    core::Vec3 forward{0.0f, 0.0f, -1.0f};  // hacia donde mira (solo ortografica)
    bool orthographic = false;

    // De la matriz de vista (core::lookAt: la camara mira hacia -z). Las
    // componentes casi nulas de la direccion (el ruido de un seno o un coseno
    // de 90 grados, ~1e-8) se quitan: asi lo coplanar empata exactamente.
    static TransparentSortKey fromView(const core::Vec3& eye, const core::Mat4& view, bool orthographic) {
        TransparentSortKey key;
        key.eye = eye;
        if (!orthographic) return key;
        const auto clean = [](float c) { return std::fabs(c) < 1e-5f ? 0.0f : c; };
        const core::Vec3 f{clean(-view.m[0][2]), clean(-view.m[1][2]), clean(-view.m[2][2])};
        const float norm = core::length(f);
        if (!(norm > 0.5f)) return key;  // vista rota: la distancia
        key.forward = f * (1.0f / norm);
        key.orthographic = true;
        return key;
    }

    float operator()(const core::Vec3& point) const {
        const core::Vec3 d = point - eye;
        return orthographic ? core::dot(forward, d) : core::length(d);
    }
};

// a se dibuja antes que b: mas lejos, o a la misma distancia, la familia que
// iba antes.
inline bool transparentDrawsBefore(float distance_a, TransparentFamily family_a, float distance_b,
                                   TransparentFamily family_b) {
    if (distance_a != distance_b) return distance_a > distance_b;
    return static_cast<int>(family_a) < static_cast<int>(family_b);
}

// Mezcla de las tres listas gruesas (cada una con la distancia de sus piezas
// en su orden de dibujo): siempre la cabeza que va antes. Conserva el orden
// interno de cada lista aunque no sea monotono (VFX con orden manual, capas
// de sprites).
inline std::vector<TransparentPiece> mergeTransparentPieces(std::span<const float> glass,
                                                            std::span<const float> sprites,
                                                            std::span<const float> vfx) {
    std::vector<TransparentPiece> out;
    out.reserve(glass.size() + sprites.size() + vfx.size());
    const std::span<const float> lists[3] = {glass, sprites, vfx};
    const TransparentFamily families[3] = {TransparentFamily::Glass, TransparentFamily::Sprites,
                                           TransparentFamily::Vfx};
    std::size_t heads[3] = {0, 0, 0};
    while (true) {
        int best = -1;
        for (int i = 0; i < 3; ++i) {
            if (heads[i] >= lists[i].size()) continue;
            if (best < 0 || transparentDrawsBefore(lists[i][heads[i]], families[i], lists[best][heads[best]],
                                                   families[best])) {
                best = i;
            }
        }
        if (best < 0) break;
        out.push_back(TransparentPiece{families[best], static_cast<std::uint32_t>(heads[best]),
                                       lists[best][heads[best]]});
        ++heads[best];
    }
    return out;
}

// Huecos de la secuencia gruesa para las particulas: el hueco g va antes de
// la pieza g (0 = antes de todo, size() = despues de todo).
class TransparentGaps {
public:
    explicit TransparentGaps(std::span<const TransparentPiece> pieces) {
        // La pieza que va mas tarde hasta cada posicion (la mas cercana; a
        // igual distancia, la de familia posterior): una sucesion monotona.
        latest_distance_.reserve(pieces.size());
        latest_family_.reserve(pieces.size());
        for (const TransparentPiece& piece : pieces) {
            if (latest_distance_.empty() ||
                transparentDrawsBefore(latest_distance_.back(), latest_family_.back(), piece.distance, piece.family)) {
                latest_distance_.push_back(piece.distance);
                latest_family_.push_back(piece.family);
            } else {
                latest_distance_.push_back(latest_distance_.back());
                latest_family_.push_back(latest_family_.back());
            }
        }
    }

    // Huecos: uno mas que piezas.
    std::uint32_t count() const { return static_cast<std::uint32_t>(latest_distance_.size()) + 1u; }

    // El hueco de una particula a `distance`: antes de la primera pieza que
    // va por delante de ella (busqueda binaria en la sucesion monotona).
    std::uint32_t gap(float distance) const {
        std::size_t low = 0;
        std::size_t high = latest_distance_.size();
        while (low < high) {
            const std::size_t mid = (low + high) / 2;
            if (transparentDrawsBefore(distance, TransparentFamily::Particles, latest_distance_[mid],
                                       latest_family_[mid])) {
                high = mid;
            } else {
                low = mid + 1;
            }
        }
        return static_cast<std::uint32_t>(low);
    }

private:
    std::vector<float> latest_distance_;
    std::vector<TransparentFamily> latest_family_;
};

// Reparto estable por hueco (ordenacion por cuentas): `order` = los indices
// de los elementos agrupados por hueco (cada grupo en su orden original) y
// `first[g]` .. `first[g + 1]` el tramo del hueco g en `order`.
inline void bucketByGap(std::span<const std::uint32_t> gaps, std::uint32_t gap_count,
                        std::vector<std::uint32_t>& order, std::vector<std::uint32_t>& first) {
    first.assign(static_cast<std::size_t>(gap_count) + 1u, 0u);
    for (const std::uint32_t g : gaps) ++first[std::min(g, gap_count - 1u) + 1u];
    for (std::uint32_t g = 0; g < gap_count; ++g) first[g + 1u] += first[g];
    std::vector<std::uint32_t> cursor(first.begin(), first.end() - 1);
    order.assign(gaps.size(), 0u);
    for (std::uint32_t i = 0; i < gaps.size(); ++i) order[cursor[std::min(gaps[i], gap_count - 1u)]++] = i;
}

// La secuencia de dibujo: en cada hueco sus particulas (si tiene alguna) y
// despues su pieza. Las piezas seguidas de una misma familia (sin particulas
// entre medias) van en una sola tanda. `particles_per_gap`: cuantas
// particulas tiene cada hueco (pieces.size() + 1 entradas; si faltan, 0).
inline std::vector<TransparentRun> planTransparentRuns(std::span<const TransparentPiece> pieces,
                                                       std::span<const std::uint32_t> particles_per_gap) {
    std::vector<TransparentRun> runs;
    const auto gap_has_particles = [&](std::size_t g) {
        return g < particles_per_gap.size() && particles_per_gap[g] > 0;
    };
    for (std::size_t g = 0; g <= pieces.size(); ++g) {
        if (gap_has_particles(g)) {
            runs.push_back(TransparentRun{TransparentFamily::Particles, static_cast<std::uint32_t>(g), 1u});
        }
        if (g == pieces.size()) break;
        const TransparentPiece& piece = pieces[g];
        TransparentRun* last = runs.empty() ? nullptr : &runs.back();
        if (last != nullptr && last->family == piece.family && last->first + last->count == piece.index) {
            ++last->count;
        } else {
            runs.push_back(TransparentRun{piece.family, piece.index, 1u});
        }
    }
    return runs;
}

}  // namespace cramion::gfx

#endif  // CRAMION_VK_TRANSPARENT_ORDER_H
