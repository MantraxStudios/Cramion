#ifndef CRAMION_EDITOR_SCENE_SELECT_MATH_H
#define CRAMION_EDITOR_SCENE_SELECT_MATH_H

// Matematica de las herramientas de la vista de Escena (ROADMAP 3.4), sin
// ImGui ni el editor: se prueba en consola (tests/EditorUxTests.cpp). La usa
// EditorSceneTools.cpp.
//
//   - Seleccion por recuadro: el rectangulo de pantalla de una caja del mundo
//     (recortada por el plano cercano: lo de detras de la camara no cuenta),
//     si toca o queda dentro del recuadro, y como se combina con la seleccion
//     que habia (Mayus suma, Ctrl alterna, sin nada sustituye).
//   - Ajuste a vertice (V): el vertice proyectado mas cercano al raton.
//   - Ajuste a superficie: cuanto mover una caja para que se apoye en una
//     superficie (punto y normal) con su centro sobre el punto.
//   - Bajar al suelo (Fin): desde donde se lanzan los rayos y a que altura
//     queda la base.
//   - Rayo contra una caja orientada (una pieza de la escena en su espacio).
//
// Pantalla: pixeles con la Y hacia abajo, como ImGui. La matriz
// vista*proyeccion es la del motor (Vulkan: la Y del clip ya va hacia abajo),
// igual que EditorApp::worldToScreen.

#include <CramionCore/Uuid.h>
#include <CramionFX/core/Math.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace cramion::editor::select {

// Rectangulo de pantalla (min <= max).
struct Rect {
    float min_x = 0.0f;
    float min_y = 0.0f;
    float max_x = 0.0f;
    float max_y = 0.0f;

    float width() const { return max_x - min_x; }
    float height() const { return max_y - min_y; }
};

// El recuadro entre dos esquinas cualesquiera (donde empezo y donde esta el raton).
Rect rectFromCorners(float ax, float ay, float bx, float by);
// Se tocan (los bordes cuentan).
bool overlaps(const Rect& a, const Rect& b);
// `inner` entero dentro de `outer`.
bool contains(const Rect& outer, const Rect& inner);
bool containsPoint(const Rect& r, float x, float y);

// La vista: vista*proyeccion y donde esta su imagen en la pantalla.
struct Viewport {
    core::Mat4 view_projection = core::Mat4::identity();
    float x = 0.0f;
    float y = 0.0f;
    float width = 1.0f;
    float height = 1.0f;
};

// Punto del mundo -> pixel; nullopt detras de la camara (w <= 0.01, como
// EditorApp::worldToScreen).
std::optional<core::Vec2> project(const Viewport& view, const core::Vec3& world);

// Rectangulo de pantalla de la caja local [mn, mx] puesta en el mundo con
// `model`: sus 8 esquinas y, si la caja cruza el plano cercano, los puntos
// donde sus aristas lo cortan (lo que queda detras no se proyecta). nullopt
// si la caja entera queda detras de la camara.
std::optional<Rect> projectBox(const Viewport& view, const core::Mat4& model, const core::Vec3& mn, const core::Vec3& mx);

// Que hace falta para que una caja entre en el recuadro.
enum class BoxMode : int {
    Touch = 0,        // basta con tocarlo (Unity, Blender)
    Contain = 1,      // entera dentro
    ByDirection = 2,  // como AutoCAD: hacia la derecha entera dentro, hacia la izquierda basta con tocar
};
// `dragged_left`: el recuadro se arrastro hacia la izquierda (el raton acabo
// a la izquierda de donde empezo).
bool boxHit(const Rect& box, const Rect& selection, BoxMode mode, bool dragged_left);

// Como se combina lo que cae en el recuadro con la seleccion de antes.
enum class Combine : int { Replace = 0, Add = 1, Toggle = 2 };
// Ctrl alterna (tambien con Mayus), Mayus suma, sin nada sustituye: lo mismo
// que la caja del modelado (EditorModeling.cpp).
Combine combineFromModifiers(bool shift, bool ctrl);
// La seleccion nueva, sin repetidos: lo que se queda de antes en su orden y
// detras lo nuevo en el orden de `hits`. La ultima es la activa (la de la
// Jerarquia y el Inspector).
std::vector<Uuid> combine(std::span<const Uuid> current, std::span<const Uuid> hits, Combine mode);

// Ajuste a vertice: el indice del punto mas cercano a (x, y) a menos de
// `radius` pixeles, o -1.
int nearestPoint(std::span<const core::Vec2> points, float x, float y, float radius);

// Posiciones de una malla sin copiarla: `count` vertices de `stride` bytes con
// el Vec3 de la posicion al principio (asset::SkinnedVertex, Vec3 sueltos...).
struct PositionView {
    const unsigned char* data = nullptr;
    std::size_t count = 0;
    std::size_t stride = sizeof(core::Vec3);

    core::Vec3 at(std::size_t i) const;
};

// El vertice de la malla (en su espacio, puesta en el mundo con `model`) cuya
// proyeccion queda mas cerca de (x, y) a menos de `radius` pixeles. Con mas
// de `max_vertices` (> 0) se mira uno de cada N (mallas enormes).
struct VertexPick {
    int index = -1;  // -1: ninguno
    float distance = 0.0f;  // en pixeles
    core::Vec3 world{};
};
VertexPick nearestVertex(const Viewport& view, const core::Mat4& model, const PositionView& positions, float x, float y,
                         float radius, std::size_t max_vertices = 0);

// Cuanto mover la caja del mundo [mn, mx] para que se apoye en la superficie
// (punto y normal): la cara de la caja que mira hacia la superficie la toca y
// el centro queda sobre la recta de la normal que pasa por el punto. Una
// normal nula se toma como (0, 1, 0).
core::Vec3 restOnSurface(const core::Vec3& mn, const core::Vec3& mx, const core::Vec3& point, const core::Vec3& normal);

// Bajar al suelo: los 5 rayos hacia abajo (el centro y las cuatro esquinas,
// metidas un `inset` hacia dentro). Primero desde la mitad de la caja
// (`from_middle`): lo que esta encima de ella, como una taza en una mesa, no
// cuenta, y lo que se hunde algo en el suelo tambien sube. El rayo que no
// toca nada se repite desde un poco por encima de la caja (lo hundido mas de
// la mitad).
std::array<core::Vec3, 5> dropRayOrigins(const core::Vec3& mn, const core::Vec3& mx, bool from_middle, float inset = 0.05f);
// Cuanto subir (+) o bajar (-) la caja para que su base quede a la altura del
// suelo mas alto de los encontrados (el que la sostiene). nullopt sin ninguno.
std::optional<float> dropOffset(float bottom_y, std::span<const std::optional<float>> ground_heights);
// Bajar al suelo sobre un terreno (altura `surface_y` bajo el rayo): si su
// superficie queda entre el origen del rayo de la mitad y lo alto de la caja,
// el objeto esta hundido en parte y esa superficie lo sostiene. Por debajo del
// origen la encuentra el propio rayo; por encima de lo alto, el objeto esta
// enterrado del todo (una cueva, un sotano) y el terreno no cuenta: nullopt.
std::optional<float> sunkTerrainSupport(float surface_y, float ray_origin_y, float top_y);

// Rayo (origen y direccion en el mundo) contra la caja local [mn, mx] puesta
// en el mundo con `model`: distancia en el mundo (en unidades de `direction`),
// punto y normal de la cara (en el mundo). nullopt si no la toca o el origen
// esta dentro.
struct RayHit {
    float distance = 0.0f;
    core::Vec3 point{};
    core::Vec3 normal{};
};
std::optional<RayHit> rayBox(const core::Vec3& origin, const core::Vec3& direction, const core::Mat4& model,
                             const core::Vec3& mn, const core::Vec3& mx);

// Rayo contra los triangulos de una malla (indices de 3 en 3, posiciones en su
// espacio, puesta en el mundo con `model`): el mas cercano, por las dos caras,
// con la normal del triangulo vuelta hacia el rayo. nullopt si no toca ninguno.
// Recorre todos: el que llama decide si la malla es demasiado grande.
std::optional<RayHit> rayTriangles(const core::Vec3& origin, const core::Vec3& direction, const core::Mat4& model,
                                   const PositionView& positions, std::span<const std::uint32_t> indices);

}  // namespace cramion::editor::select

#endif  // CRAMION_EDITOR_SCENE_SELECT_MATH_H
