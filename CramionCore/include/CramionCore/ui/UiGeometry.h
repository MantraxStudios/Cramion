#ifndef CRAMION_CORE_UI_GEOMETRY_H
#define CRAMION_CORE_UI_GEOMETRY_H

// Geometria de la interfaz del juego (UI 3.0): giro y escala de los
// RectTransform, recortes que no son un rectangulo de la pantalla (mascaras
// giradas, elipticas o por sprite) y el relleno de UIImage.
//
// Tecnica de las mascaras: geometria recortada en la CPU. La UI se pinta con
// listas de ImGui (sin stencil ni shader propio, igual en la pantalla, en los
// Canvas del mundo y en Android); los triangulos de lo que hay dentro de una
// mascara se recortan (Sutherland-Hodgman, interpolando uv y color) contra
// poligonos convexos que no se solapan: un cuadrilatero (rectangulo girado),
// un poligono de 16 a 96 lados (elipse) o las piezas del contorno del alfa de
// un sprite (marching squares sobre una rejilla de hasta 64x64). Coste: cero
// si no se usa; con mascara, CPU proporcional a triangulos x lados de las
// piezas que se tocan (con descarte por cajas), sin cambios de estado de la
// GPU ni pases extra. Los bordes no llevan antialias (como el Mask de uGUI,
// que es de stencil).

#include "CramionCore/ui/UiRect.h"

#include <CramionFX/core/Math.h>

#include <cstdint>
#include <memory>
#include <vector>

namespace cramion::ui {

// Transformacion afin 2D en pixeles de la vista (y hacia abajo):
//   x' = a*x + c*y + tx,  y' = b*x + d*y + ty
struct UiXform {
    float a = 1.0f, b = 0.0f, c = 0.0f, d = 1.0f, tx = 0.0f, ty = 0.0f;

    bool isIdentity() const { return a == 1.0f && b == 0.0f && c == 0.0f && d == 1.0f && tx == 0.0f && ty == 0.0f; }
    // Sin giro (solo escala y traslacion) o girado un multiplo de 90 grados:
    // un rectangulo sigue alineado con la pantalla.
    bool axisAligned() const { return (b == 0.0f && c == 0.0f) || (a == 0.0f && d == 0.0f); }
    float determinant() const { return a * d - b * c; }
    bool invertible() const;
    core::Vec2 apply(float x, float y) const { return core::Vec2{a * x + c * y + tx, b * x + d * y + ty}; }
    core::Vec2 apply(const core::Vec2& p) const { return apply(p.x, p.y); }
    core::Vec2 applyVector(const core::Vec2& v) const { return core::Vec2{a * v.x + c * v.y, b * v.x + d * v.y}; }
    // La inversa (identidad si no se puede invertir: escala 0).
    UiXform inverse() const;
    // Giro (grados; positivo = antihorario en la pantalla, como Unity) y
    // escala alrededor de un pivote (pixeles).
    static UiXform rotateScaleAbout(const core::Vec2& pivot, float degrees, const core::Vec2& scale);
};
// m * n: primero n, despues m.
UiXform operator*(const UiXform& m, const UiXform& n);

// Caja alineada con la pantalla del rectangulo transformado.
UiRect transformedBounds(const UiRect& r, const UiXform& m);

// Poligono convexo (pixeles), en cualquier sentido.
using UiPolygon = std::vector<core::Vec2>;

float polygonArea(const UiPolygon& p);  // con signo (positiva en sentido horario en la pantalla)
bool pointInConvex(const UiPolygon& p, float x, float y);
UiRect polygonBounds(const UiPolygon& p);
// Las 4 esquinas de un rectangulo transformado.
UiPolygon rectPolygon(const UiRect& r, const UiXform& m = {});
// Elipse inscrita en el rectangulo (transformada). segments <= 0: segun su tamano en pixeles (16..96).
UiPolygon ellipsePolygon(const UiRect& r, const UiXform& m = {}, int segments = 0);
// Recorta un poligono convexo con otro convexo (Sutherland-Hodgman). Vacio si no se tocan.
UiPolygon clipConvex(const UiPolygon& subject, const UiPolygon& clip);

// La zona visible de un recorte que no es un rectangulo de la pantalla: la
// union de poligonos convexos que no se solapan. Sin piezas, no se ve nada.
struct UiClipShape {
    std::vector<UiPolygon> pieces;
    std::vector<UiRect> bounds;  // caja de cada pieza
    UiRect box;                  // caja de todas

    void add(UiPolygon piece);
    bool contains(float x, float y) const;
    bool empty() const { return pieces.empty(); }
    float area() const;
};
// Interseccion de dos zonas (a = nullptr: sin recorte previo, da b).
std::shared_ptr<const UiClipShape> intersectShapes(const std::shared_ptr<const UiClipShape>& a, const UiClipShape& b);
// Una zona de un solo poligono.
UiClipShape shapeFromPolygon(UiPolygon polygon);
// Piezas en 0..1 de un rectangulo llevadas a pixeles: (x, y) -> r.x + x*r.w... y despues m.
UiClipShape mapUnitPieces(const std::vector<UiPolygon>& unit, const UiRect& r, const UiXform& m);

// Vertices con uv y color (el formato de ImDrawVert: 20 bytes) para recortar
// la geometria ya hecha de la UI.
struct UiVertex {
    float x = 0.0f, y = 0.0f;
    float u = 0.0f, v = 0.0f;
    std::uint32_t color = 0xFFFFFFFFu;  // RGBA8 (como ImU32)
};
static_assert(sizeof(UiVertex) == 20, "UiVertex debe medir como ImDrawVert");
// Recorta el poligono convexo `in` (triangulo...) con `clip`, interpolando uv
// y color; el resultado va a `out` (vacio si queda fuera). `tmp`: memoria de
// trabajo (asi no se reserva por triangulo).
void clipVertices(const std::vector<UiVertex>& in, const UiPolygon& clip, std::vector<UiVertex>& out,
                  std::vector<UiVertex>& tmp);

// --- Relleno de UIImage (Image Type = Filled de uGUI) ---
// Origen, como en Unity:
//   Horizontal: 0 izquierda, 1 derecha
//   Vertical:   0 abajo, 1 arriba
//   Radial 90:  0 abajo-izq, 1 arriba-izq, 2 arriba-der, 3 abajo-der (la esquina del centro)
//   Radial 180: 0 abajo, 1 izquierda, 2 arriba, 3 derecha (el borde del centro)
//   Radial 360: 0 abajo, 1 derecha, 2 arriba, 3 izquierda (donde empieza)
// clockwise: los radiales crecen en sentido horario. El angulo es
// proporcional a `amount` (0..1), como en Unity.
enum class FillMethod : int { None = 0, Horizontal = 1, Vertical = 2, Radial90 = 3, Radial180 = 4, Radial360 = 5 };
// La zona que se ve, en 0..1 del rectangulo (0,0 = arriba a la izquierda):
// piezas convexas sin solaparse. Vacia con amount <= 0; todo con amount >= 1.
std::vector<UiPolygon> fillPieces(FillMethod method, int origin, bool clockwise, float amount);

// --- Mascara por sprite (alfa) ---
// Piezas convexas (en 0..1) de donde el alfa (0..255) llega al umbral (0..1).
// `width` x `height` muestras (fila de arriba primero). Marching squares con
// interpolacion: bordes suaves; el interior va en rectangulos.
std::vector<UiPolygon> alphaMaskPieces(const std::uint8_t* alpha, int width, int height, float threshold);

}  // namespace cramion::ui

#endif  // CRAMION_CORE_UI_GEOMETRY_H
