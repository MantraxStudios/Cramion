// Pruebas de lo transparente de Cramion 3.0 (v3-transparentes), en consola y
// sin GPU: el orden entre familias (TransparentOrder.h: mezcla de las piezas
// gruesas, huecos de las particulas, reparto estable y tandas de dibujo), el
// reparto de las rebanadas de los froxels y los datos de la niebla
// (TransparentFog.h). Los shaders, en CramionShaderTests.

#include <CramionFX/vk/OitPass.h>
#include <CramionFX/vk/TransparentFog.h>
#include <CramionFX/vk/TransparentOrder.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <limits>
#include <random>
#include <string>
#include <vector>

using namespace cramion;
using gfx::TransparentFamily;
using gfx::TransparentPiece;
using gfx::TransparentRun;

namespace {

int failures = 0;
int checks = 0;

void check(bool condition, const char* what, const std::string& detail = {}) {
    ++checks;
    if (condition) {
        std::printf("  ok   %s\n", what);
    } else {
        ++failures;
        std::printf("  FALLO %s%s%s\n", what, detail.empty() ? "" : ": ", detail.c_str());
    }
}

std::string describe(const std::vector<TransparentPiece>& pieces) {
    static const char* names[] = {"V", "S", "P", "X"};
    std::string out;
    for (const TransparentPiece& p : pieces) {
        out += names[static_cast<int>(p.family)] + std::to_string(p.index) + " ";
    }
    return out;
}

std::string describe(const std::vector<TransparentRun>& runs) {
    static const char* names[] = {"V", "S", "P", "X"};
    std::string out;
    for (const TransparentRun& r : runs) {
        out += std::string(names[static_cast<int>(r.family)]) + "(" + std::to_string(r.first) + "," +
               std::to_string(r.count) + ") ";
    }
    return out;
}

bool samePieces(const std::vector<TransparentPiece>& got,
                std::initializer_list<std::pair<TransparentFamily, int>> want) {
    if (got.size() != want.size()) return false;
    std::size_t i = 0;
    for (const auto& [family, index] : want) {
        if (got[i].family != family || got[i].index != static_cast<std::uint32_t>(index)) return false;
        ++i;
    }
    return true;
}

// La clave de un lote de sprites como SpritePass::batchDistances: la de su
// esquina mas lejana (un quad en z = cz, centrado en cx, cy).
float spriteBatchKey(const gfx::TransparentSortKey& key, float cx, float cy, float half, float cz = 0.0f) {
    float farthest = std::numeric_limits<float>::lowest();
    for (const float sx : {-1.0f, 1.0f}) {
        for (const float sy : {-1.0f, 1.0f}) {
            farthest = std::max(farthest, key(core::Vec3{cx + sx * half, cy + sy * half, cz}));
        }
    }
    return farthest;
}

// El hueco a fuerza bruta: antes de la primera pieza que va por delante.
std::uint32_t bruteGap(const std::vector<TransparentPiece>& pieces, float distance) {
    for (std::size_t j = 0; j < pieces.size(); ++j) {
        if (gfx::transparentDrawsBefore(distance, TransparentFamily::Particles, pieces[j].distance, pieces[j].family)) {
            return static_cast<std::uint32_t>(j);
        }
    }
    return static_cast<std::uint32_t>(pieces.size());
}

}  // namespace

int main() {
    using F = TransparentFamily;

    std::printf("Mezcla de las piezas gruesas\n");
    {
        const std::vector<float> glass = {10.0f, 5.0f};
        const std::vector<float> sprites = {7.0f};
        const std::vector<float> vfx = {12.0f, 3.0f};
        const auto pieces = gfx::mergeTransparentPieces(glass, sprites, vfx);
        check(samePieces(pieces, {{F::Vfx, 0}, {F::Glass, 0}, {F::Sprites, 0}, {F::Glass, 1}, {F::Vfx, 1}}),
              "de atras adelante entre las tres familias", describe(pieces));
    }
    {
        // Orden interno no monotono (VFX con orden manual): se conserva.
        const std::vector<float> glass = {5.0f};
        const std::vector<float> vfx = {2.0f, 9.0f};
        const auto pieces = gfx::mergeTransparentPieces(glass, {}, vfx);
        check(samePieces(pieces, {{F::Glass, 0}, {F::Vfx, 0}, {F::Vfx, 1}}),
              "el orden interno de cada familia no cambia", describe(pieces));
    }
    {
        // Empates (2D: todo en z = 0): el orden de siempre de las familias.
        const std::vector<float> same = {4.0f};
        const auto pieces = gfx::mergeTransparentPieces(same, same, same);
        check(samePieces(pieces, {{F::Glass, 0}, {F::Sprites, 0}, {F::Vfx, 0}}),
              "a igual distancia: vidrio, sprites, VFX (como antes)", describe(pieces));
        check(gfx::mergeTransparentPieces({}, {}, {}).empty(), "sin piezas, nada");
    }

    std::printf("Huecos de las particulas\n");
    {
        const std::vector<float> glass = {10.0f, 5.0f};
        const std::vector<float> sprites = {7.0f};
        const auto pieces = gfx::mergeTransparentPieces(glass, sprites, {});
        const gfx::TransparentGaps gaps(pieces);
        check(gaps.count() == 4, "un hueco mas que piezas");
        check(gaps.gap(12.0f) == 0 && gaps.gap(8.0f) == 1 && gaps.gap(6.0f) == 2 && gaps.gap(1.0f) == 3,
              "cada particula en el hueco de su distancia");
        check(gaps.gap(7.0f) == 2, "a la distancia de un sprite: despues de el (como antes)");
        check(gaps.gap(10.0f) == 1, "a la distancia de un vidrio: despues de el");
    }
    {
        const std::vector<float> vfx = {4.0f};
        const auto pieces = gfx::mergeTransparentPieces({}, {}, vfx);
        const gfx::TransparentGaps gaps(pieces);
        check(gaps.gap(4.0f) == 0, "a la distancia de un VFX: antes de el (como antes)");
    }
    {
        // Secuencia no monotona: el hueco es el de antes de la primera pieza
        // que va por delante (las de detras que vengan luego, encima).
        const std::vector<float> glass = {5.0f};
        const std::vector<float> vfx = {2.0f, 9.0f};
        const auto pieces = gfx::mergeTransparentPieces(glass, {}, vfx);
        const gfx::TransparentGaps gaps(pieces);
        check(gaps.gap(3.0f) == 1 && gaps.gap(6.0f) == 0 && gaps.gap(1.0f) == 3,
              "con piezas fuera de orden: la primera que va por delante");
    }
    {
        // Contra la fuerza bruta con piezas y particulas al azar (con empates).
        std::mt19937 rng(1234);
        std::uniform_int_distribution<int> count(0, 12);
        std::uniform_int_distribution<int> quantized(0, 40);
        bool all = true;
        std::string first_bad;
        for (int round = 0; round < 400 && all; ++round) {
            std::vector<float> lists[3];
            for (auto& list : lists) {
                list.resize(static_cast<std::size_t>(count(rng)));
                for (float& d : list) d = static_cast<float>(quantized(rng)) * 0.5f;
                // Vidrio de atras adelante como lo deja recordGlassPass; el
                // resto en cualquier orden.
            }
            std::sort(lists[0].begin(), lists[0].end(), std::greater<float>());
            const auto pieces = gfx::mergeTransparentPieces(lists[0], lists[1], lists[2]);
            const gfx::TransparentGaps gaps(pieces);
            for (int k = 0; k < 30; ++k) {
                const float d = static_cast<float>(quantized(rng)) * 0.5f;
                if (gaps.gap(d) != bruteGap(pieces, d)) {
                    all = false;
                    first_bad = "ronda " + std::to_string(round) + ", distancia " + std::to_string(d) + ": " +
                                describe(pieces);
                    break;
                }
            }
        }
        check(all, "busqueda binaria = fuerza bruta (400 casos al azar)", first_bad);
    }

    std::printf("Reparto estable por hueco\n");
    {
        const std::vector<std::uint32_t> gap_of = {2, 0, 2, 1, 0};
        std::vector<std::uint32_t> order, first;
        gfx::bucketByGap(gap_of, 3, order, first);
        check(order == std::vector<std::uint32_t>({1, 4, 3, 0, 2}) &&
                  first == std::vector<std::uint32_t>({0, 2, 3, 5}),
              "agrupa por hueco sin desordenar cada grupo");
        const std::vector<std::uint32_t> beyond = {9};
        gfx::bucketByGap(beyond, 3, order, first);
        check(order.size() == 1 && first[3] == 1 && first[2] == 0, "un hueco fuera de rango va al ultimo");
    }
    {
        // Las de mezcla alfa llegan de atras adelante: sus huecos no bajan y
        // el reparto no las mueve.
        const std::vector<float> glass = {9.0f, 4.0f};
        const auto pieces = gfx::mergeTransparentPieces(glass, {}, {});
        const gfx::TransparentGaps gaps(pieces);
        const std::vector<float> smoke = {12.0f, 10.0f, 8.0f, 6.0f, 3.0f, 1.0f};
        std::vector<std::uint32_t> gap_of;
        for (float d : smoke) gap_of.push_back(gaps.gap(d));
        std::vector<std::uint32_t> order, first;
        gfx::bucketByGap(gap_of, gaps.count(), order, first);
        bool identity = true;
        for (std::uint32_t i = 0; i < order.size(); ++i) identity = identity && order[i] == i;
        check(identity && first == std::vector<std::uint32_t>({0, 2, 4, 6}),
              "particulas ordenadas: cada hueco es un tramo seguido");
    }

    std::printf("Tandas de dibujo\n");
    {
        // Humo detras de una ventana y una chispa delante.
        const std::vector<float> glass = {5.0f};
        const auto pieces = gfx::mergeTransparentPieces(glass, {}, {});
        const gfx::TransparentGaps gaps(pieces);
        const std::vector<float> particles = {8.0f, 7.0f, 6.0f, 3.0f};
        std::vector<std::uint32_t> per_gap(gaps.count(), 0);
        for (float d : particles) ++per_gap[gaps.gap(d)];
        const auto runs = gfx::planTransparentRuns(pieces, per_gap);
        check(runs.size() == 3 && runs[0].family == F::Particles && runs[0].first == 0 &&
                  runs[1].family == F::Glass && runs[2].family == F::Particles && runs[2].first == 1,
              "el humo de detras antes que la ventana; la chispa de delante, despues", describe(runs));
    }
    {
        const std::vector<float> glass = {10.0f, 8.0f};
        const std::vector<float> sprites = {7.0f};
        const std::vector<float> vfx = {6.0f};
        const auto pieces = gfx::mergeTransparentPieces(glass, sprites, vfx);
        const std::vector<std::uint32_t> per_gap = {0, 1, 0, 2, 3};
        const auto runs = gfx::planTransparentRuns(pieces, per_gap);
        check(runs.size() == 7 && runs[0].family == F::Glass && runs[0].count == 1 && runs[1].family == F::Particles &&
                  runs[2].family == F::Glass && runs[2].first == 1 && runs[3].family == F::Sprites &&
                  runs[4].family == F::Particles && runs[4].first == 3 && runs[5].family == F::Vfx &&
                  runs[6].family == F::Particles && runs[6].first == 4,
              "piezas y huecos alternados", describe(runs));
    }
    {
        const std::vector<float> glass = {9.0f, 8.0f, 7.0f};
        const auto pieces = gfx::mergeTransparentPieces(glass, {}, {});
        const auto runs = gfx::planTransparentRuns(pieces, {});
        check(runs.size() == 1 && runs[0].family == F::Glass && runs[0].first == 0 && runs[0].count == 3,
              "piezas seguidas de una familia: una sola tanda", describe(runs));
        const std::vector<std::uint32_t> only_particles = {5};
        const auto alone = gfx::planTransparentRuns({}, only_particles);
        check(alone.size() == 1 && alone[0].family == F::Particles && alone[0].first == 0,
              "sin piezas gruesas: una tanda de particulas, como antes");
    }
    {
        // Cota del coste: como mucho 2 x piezas + 1 tandas.
        std::mt19937 rng(99);
        std::uniform_real_distribution<float> distance(0.0f, 50.0f);
        bool bounded = true;
        for (int round = 0; round < 200 && bounded; ++round) {
            std::vector<float> lists[3];
            for (auto& list : lists) {
                list.resize(static_cast<std::size_t>(rng() % 8));
                for (float& d : list) d = distance(rng);
            }
            const auto pieces = gfx::mergeTransparentPieces(lists[0], lists[1], lists[2]);
            const gfx::TransparentGaps gaps(pieces);
            std::vector<std::uint32_t> per_gap(gaps.count(), 0);
            for (int k = 0; k < 40; ++k) ++per_gap[gaps.gap(distance(rng))];
            const auto runs = gfx::planTransparentRuns(pieces, per_gap);
            std::size_t covered = 0;
            for (const TransparentRun& r : runs) covered += r.family == F::Particles ? 0 : r.count;
            bounded = runs.size() <= 2 * pieces.size() + 1 && covered == pieces.size();
        }
        check(bounded, "tandas <= 2 x piezas + 1 y cada pieza una vez (200 casos)");
    }

    // Revision: la clave de orden (TransparentSortKey). En perspectiva la
    // distancia de siempre; con una camara ortografica (2D) la profundidad a lo
    // largo de la vista, para que lo que esta en el mismo plano empate.
    std::printf("Clave de orden (perspectiva y ortografica)\n");
    {
        const core::Vec3 eye{0.0f, 0.0f, 10.0f};
        const core::Vec3 up{0.0f, 1.0f, 0.0f};
        // La camara 2D del editor (Editor2D: mira a -z) y una de juego girada
        // con senos y cosenos (cos(-90 grados) = -4e-8 en float, no 0).
        const core::Mat4 view_2d = core::lookAt(eye, eye + core::Vec3{0.0f, 0.0f, -1.0f}, up);
        const float yaw = -core::kPi * 0.5f;
        const core::Mat4 view_noisy =
            core::lookAt(eye, eye + core::normalize(core::Vec3{std::cos(yaw), 0.0f, std::sin(yaw)}), up);
        const auto ortho = gfx::TransparentSortKey::fromView(eye, view_2d, true);
        const auto ortho_noisy = gfx::TransparentSortKey::fromView(eye, view_noisy, true);
        const auto persp = gfx::TransparentSortKey::fromView(eye, view_2d, false);
        const core::Vec3 plane[] = {{0.0f, 0.0f, 0.0f}, {37.5f, -12.25f, 0.0f}, {-80.0f, 45.0f, 0.0f},
                                    {123.456f, 0.001f, 0.0f}};
        bool ties = true;
        bool ties_noisy = true;
        for (const core::Vec3& p : plane) {
            ties = ties && ortho(p) == ortho(plane[0]);
            ties_noisy = ties_noisy && ortho_noisy(p) == ortho_noisy(plane[0]);
        }
        check(ortho.orthographic && ties && ortho(plane[0]) == 10.0f,
              "ortografica: todo lo del plano z = 0 empata (la profundidad, no la distancia)");
        check(view_noisy.m[0][2] != 0.0f && ties_noisy, "ortografica girada con senos y cosenos: tambien empata",
              std::to_string(ortho_noisy(plane[3]) - ortho_noisy(plane[0])));
        check(ortho(core::Vec3{5.0f, 5.0f, -3.0f}) > ortho(plane[2]) && ortho(core::Vec3{0.0f, 0.0f, 2.0f}) < ortho(plane[0]),
              "ortografica: lo de mas al fondo va antes");
        check(!persp.orthographic && persp(plane[1]) == core::length(plane[1] - eye),
              "perspectiva: la distancia a la camara de siempre");
        check(!gfx::TransparentSortKey::fromView(eye, core::Mat4{}, true).orthographic,
              "vista rota (matriz vacia): vuelve a la distancia");
    }
    {
        // Juego 2D con todo en z = 0 repartido por la pantalla: capas de
        // sprites (fondo, personaje en el centro, primer plano), polvo en un
        // borde y un VFX en una esquina. Antes del orden comun: los sprites por
        // capas, despues las particulas y despues el VFX. Con la profundidad,
        // igual; con la distancia, el polvo y el VFX se colaban entre las capas.
        const core::Vec3 eye{0.0f, 0.0f, 10.0f};
        const core::Mat4 view =
            core::lookAt(eye, eye + core::Vec3{0.0f, 0.0f, -1.0f}, core::Vec3{0.0f, 1.0f, 0.0f});
        const auto plan2d = [&](const gfx::TransparentSortKey& key) {
            const std::vector<float> sprites = {spriteBatchKey(key, 0.0f, 0.0f, 20.0f),     // fondo
                                                spriteBatchKey(key, 2.0f, 1.0f, 0.5f),      // personaje
                                                spriteBatchKey(key, -15.0f, -10.0f, 1.5f)};  // primer plano
            const std::vector<float> vfx = {key(core::Vec3{18.0f, 10.0f, 0.0f})};
            const auto pieces = gfx::mergeTransparentPieces({}, sprites, vfx);
            const gfx::TransparentGaps gaps(pieces);
            std::vector<std::uint32_t> per_gap(gaps.count(), 0);
            for (const core::Vec3& dust : {core::Vec3{15.0f, -8.0f, 0.0f}, core::Vec3{14.0f, -7.5f, 0.0f}}) {
                ++per_gap[gaps.gap(key(dust))];
            }
            return gfx::planTransparentRuns(pieces, per_gap);
        };
        const auto as_before = [](const std::vector<TransparentRun>& runs) {
            return runs.size() == 3 && runs[0].family == F::Sprites && runs[0].first == 0 && runs[0].count == 3 &&
                   runs[1].family == F::Particles && runs[2].family == F::Vfx && runs[2].count == 1;
        };
        const auto runs_ortho = plan2d(gfx::TransparentSortKey::fromView(eye, view, true));
        const auto runs_distance = plan2d(gfx::TransparentSortKey::fromView(eye, view, false));
        check(as_before(runs_ortho), "2D ortografica: capas de sprites, particulas y VFX como antes",
              describe(runs_ortho));
        check(!as_before(runs_distance), "(la misma escena por distancia si cambiaba el orden: la prueba distingue)",
              describe(runs_distance));
    }

    std::printf("Niebla de lo transparente\n");
    {
        check(sizeof(gfx::GpuTransparentFog) == 192, "GpuTransparentFog: 192 bytes (std140)");
        check(sizeof(gfx::GpuFroxelPush) <= 128, "push constants de los froxels dentro de 128 bytes");
        check(gfx::TransparentFog::bindingCount(true) == 2 && gfx::TransparentFog::bindingCount(false) == 3,
              "modo compatible sin el volumen de froxels");
        // Reparto de las rebanadas (transparentFroxels de transparent_fog_common.glsl):
        // el borde lejano de la rebanada k cae en el centro de su texel.
        // (Sin llamarlas near/far: <windows.h> las define como macros vacias.)
        const float froxel_near = gfx::TransparentFog::kFroxelNear;
        const float froxel_far = gfx::TransparentFog::kFroxelFar;
        const float slices = static_cast<float>(gfx::TransparentFog::kFroxelSlices);
        const float inv_log = 1.0f / std::log(froxel_far / froxel_near);
        bool centered = true;
        for (int k = 0; k < static_cast<int>(slices); ++k) {
            const float boundary =
                froxel_near * std::exp(std::log(froxel_far / froxel_near) * static_cast<float>(k + 1) / slices);
            const float u = std::log(boundary / froxel_near) * inv_log * slices;
            const float w = (std::min(u, slices) - 0.5f) / slices;
            const float center = (static_cast<float>(k) + 0.5f) / slices;
            centered = centered && std::fabs(w - center) < 1e-4f;
        }
        check(centered, "el borde de cada rebanada en el centro de su texel");
        const float first_far = froxel_near * std::exp(1.0f / (inv_log * slices));
        check(first_far > froxel_near && first_far < froxel_near * 1.2f,
              "la primera rebanada acaba poco despues de 'cerca'");
    }

    // OIT (render.Oit, OitPass.h): un pixel con la mezcla de los dos destinos
    // (color ONE + ONE, alfa ZERO + ONE_MINUS_SRC_ALPHA) y la composicion de
    // oit_composite.frag, en la CPU.
    std::printf("OIT (weighted blended)\n");
    {
        struct Layer {
            float color;  // un canal basta
            float alpha;
            float distance;
        };
        const auto resolve = [](const std::vector<Layer>& layers, float background) {
            float accum = 0.0f;
            float revealage = 1.0f;  // alfa del acumulado
            float weight_sum = 0.0f;
            for (const Layer& layer : layers) {
                const float w = gfx::oitWeight(layer.distance, layer.alpha);
                accum += std::clamp(layer.color * layer.alpha, 0.0f, gfx::kOitMaxColor) * w;
                revealage *= 1.0f - layer.alpha;
                weight_sum += layer.alpha * w;
            }
            if (revealage >= 0.9999f) return background;  // discard
            const float average = accum / std::max(weight_sum, 1e-5f);
            return average * (1.0f - revealage) + background * revealage;
        };
        const float one = resolve({{0.8f, 0.4f, 12.0f}}, 0.1f);
        check(std::fabs(one - (0.8f * 0.4f + 0.1f * 0.6f)) < 1e-5f, "una capa: igual que la mezcla alfa",
              std::to_string(one));
        const std::vector<Layer> near_far = {{1.0f, 0.5f, 3.0f}, {0.2f, 0.6f, 40.0f}};
        const std::vector<Layer> far_near = {near_far[1], near_far[0]};
        check(std::fabs(resolve(near_far, 0.3f) - resolve(far_near, 0.3f)) < 1e-6f,
              "dos capas: el mismo resultado en cualquier orden");
        // Lo cercano pesa mas: el resultado se acerca al de la mezcla en orden
        // (la cercana encima) mas que al del orden al reves.
        const float sorted = 1.0f * 0.5f + (0.2f * 0.6f + 0.3f * 0.4f) * 0.5f;
        const float reversed = 0.2f * 0.6f + (1.0f * 0.5f + 0.3f * 0.5f) * 0.4f;
        const float oit = resolve(near_far, 0.3f);
        check(std::fabs(oit - sorted) < std::fabs(oit - reversed), "lo cercano pesa mas que lo lejano",
              std::to_string(oit) + " (en orden " + std::to_string(sorted) + ")");
        check(resolve({{5.0f, 0.0f, 2.0f}}, 0.25f) == 0.25f, "opacidad 0: no cambia nada");
        check(gfx::oitWeight(0.5f, 1.0f) == gfx::kOitMaxWeight && gfx::oitWeight(5000.0f, 1.0f) == 1e-2f &&
                  gfx::oitWeight(10.0f, 0.0f) == 0.0f,
              "el peso acotado (cerca, lejos y sin opacidad)");
        check(gfx::kOitMaxColor * gfx::kOitMaxWeight * 30.0f < 65504.0f,
              "30 capas al maximo no desbordan el half float del acumulado");
        // Revision: con muchas mas (200 capas opacas y brillantes, cerca) el
        // acumulado half float si se desborda a infinito; oit_composite.frag
        // lo acota a su maximo: el pixel sale saturado, no negro.
        {
            const float half_max = 65504.0f;
            float accum = 0.0f;
            float weight_sum = 0.0f;
            float revealage = 1.0f;
            for (int i = 0; i < 200; ++i) {
                const float w = gfx::oitWeight(5.0f, 1.0f);
                accum += std::clamp(20.0f * 1.0f, 0.0f, gfx::kOitMaxColor) * w;
                if (accum > half_max) accum = std::numeric_limits<float>::infinity();  // RGBA16F
                weight_sum += 1.0f * w;
                revealage *= 1.0f - 1.0f;
            }
            const float average = std::min(accum, half_max) / std::clamp(weight_sum, 1e-5f, half_max);
            const float result = average * (1.0f - revealage);
            check(std::isinf(accum) && std::isfinite(result) && result > 5.0f && result <= 20.0f,
                  "desbordado (200 capas brillantes): color saturado, no negro", std::to_string(result));
        }
    }

    std::printf("\n%d comprobaciones, %d fallos\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
