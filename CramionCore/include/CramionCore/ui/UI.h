#ifndef CRAMION_CORE_UI_H
#define CRAMION_CORE_UI_H

// Interfaz del juego (como UMG de Unreal / uGUI de Unity):
//
//   Canvas         raiz de una interfaz: resolucion de referencia y escalado
//                  con la pantalla (se ve igual a cualquier resolucion).
//   RectTransform  el rectangulo de cada elemento: anclas (min/max, 0..1 del
//                  padre, arriba-izquierda = 0,0), pivote, posicion y tamano
//                  (con anclas separadas, el tamano se suma al hueco entre
//                  ellas: se estira con el padre).
//   Image, Text, Button, Slider, InputField, Toggle, Dropdown: los controles.
//   ScrollView     zona con desplazamiento (rueda, arrastre con inercia,
//                  barra) que recorta a sus hijos.
//   LayoutGroup    coloca a los hijos en columna, fila o rejilla (como los
//                  Layout Group de uGUI), y con "Ajustar al contenido" crece
//                  con ellos (Content Size Fitter).
//   Mask           recorta a los hijos a su rectangulo.
//
// Texto enriquecido (como TextMeshPro): <b>, <i>, <u>, <s>, <color=#ff8800>,
// <color=red>, <size=40>, <size=150%>, <br>; fuente propia (.ttf/.otf de
// Assets), contorno y sombra.
//
// UiSystem calcula los rectangulos, la interaccion (raton y teclado) y una
// lista de dibujo que pinta el editor (vista Juego) o el juego exportado; los
// eventos (clic, valor cambiado, texto enviado) llaman a un metodo del script
// del objeto elegido (o del propio control).
//
// Un Canvas en modo Mundo (como World Space de Unity) es un panel en la
// escena: se ve en VR y en cualquier camara, y se usa con rayos (los mandos
// de VR con XR Interactor: el gatillo es el clic). updateWorld() da su lista
// de dibujo a su propia resolucion; la aplicacion la pinta en una textura que
// el render pone en el mundo.
//
// UI 3.0 (todo apagado por defecto: las escenas de antes se ven y van igual):
//   - RectTransform con giro (grados, sobre el pivote) y escala, heredados por
//     los hijos: se pinta transformando los vertices y el raton se prueba con
//     la inversa. Los LayoutGroup los ignoran (como en Unity).
//   - Eventos del puntero (UIEventTrigger): pulsar/soltar con cualquier boton,
//     clic central, pulsacion larga, rueda, arrastre; y los de la navegacion.
//   - Navegacion con teclado y mando (UICanvas.navigation): automatica (el mas
//     cercano en esa direccion) o explicita (UINavigation), primer
//     seleccionado por Canvas, enviar/cancelar y el estado seleccionado.
//   - UIImage con relleno (horizontal, vertical, radial 90/180/360) y
//     mascaras elipticas o por sprite (UIMask.shape), ver UiGeometry.h.
//   - UIText con auto-size, desbordamiento (cortar, elipsis), iconos en linea
//     (<sprite=nombre>) y enlaces (<link=id>texto</link>, evento on_link).
//   - UICanvasGroup (alfa, interactivo, recibe el raton, ignorar los grupos
//     de arriba) y tweens (Tween.h).

#include "CramionCore/ecs/Reflection.h"
#include "CramionCore/ecs/World.h"
#include "CramionCore/ui/UiGeometry.h"
#include "CramionCore/ui/UiRect.h"

#include <CramionFX/core/Math.h>

#include <array>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace cramion::dm {
class Input;
}

namespace cramion::ui {

enum class ScaleMode : int { ConstantPixelSize = 0, ScaleWithScreen = 1 };
// Como el Screen Match Mode del Canvas Scaler de uGUI. Expand: la resolucion
// de referencia cabe entera en la pantalla (lo anclado a 1920x1080 nunca se
// sale; sobra sitio por un lado). MatchWidthOrHeight: media logaritmica con
// `match` (en pantallas de otra proporcion, un lado de la referencia se sale).
// Shrink: la referencia cubre la pantalla (se recorta por un lado).
enum class ScreenMatchMode : int { MatchWidthOrHeight = 0, Expand = 1, Shrink = 2 };
enum class RenderMode : int { ScreenSpace = 0, WorldSpace = 1 };
enum class HAlign : int { Left = 0, Center = 1, Right = 2 };
enum class VAlign : int { Top = 0, Middle = 1, Bottom = 2 };
enum class LayoutType : int { Vertical = 0, Horizontal = 1, Grid = 2 };
// UIText: lo que pasa con el texto que no cabe en su rectangulo.
//   Overflow  se sale (como antes)
//   Truncate  se cortan las lineas que no caben y lo que se sale por los lados
//   Ellipsis  como Truncate, y lo ultimo que se ve termina en "..."
enum class TextOverflow : int { Overflow = 0, Truncate = 1, Ellipsis = 2 };
// UIMask: la forma del recorte.
enum class MaskShape : int { Rectangle = 0, Ellipse = 1, Sprite = 2 };
// UINavigation: como se llega a los vecinos con el teclado o el mando.
enum class NavigationMode : int { Automatic = 0, Horizontal = 1, Vertical = 2, Explicit = 3, None = 4 };

struct Canvas {
    core::Vec2 reference{1920.0f, 1080.0f};
    ScaleMode scale_mode = ScaleMode::ScaleWithScreen;
    ScreenMatchMode match_mode = ScreenMatchMode::Expand;
    float match = 0.5f;  // 0 = ancho, 1 = alto (solo con MatchWidthOrHeight)
    int sort_order = 0;
    // Mundo: un panel de reference / pixels_per_meter metros (por la escala de
    // la entidad), centrado en ella y de cara a su +Z (X derecha, Y arriba).
    RenderMode render_mode = RenderMode::ScreenSpace;
    float pixels_per_meter = 1000.0f;
    // Navegacion con teclado y mando (flechas/WASD, Enter/Espacio, Escape;
    // cruceta/stick, A/B; y las acciones UINavigate/UISubmit/UICancel si el
    // proyecto las tiene). Apagada: el teclado no hace nada en la interfaz.
    bool navigation = false;
    Uuid first_selected{};                           // el que se selecciona al aparecer (vacio = al primer uso)
    core::Vec3 selection_color{1.0f, 0.78f, 0.25f};  // contorno del seleccionado
    float selection_width = 3.0f;                    // unidades del Canvas (0 = sin contorno)
    void reflect(ecs::PropertyVisitor& v);
};

struct RectTransform {
    core::Vec2 anchor_min{0.5f, 0.5f};
    core::Vec2 anchor_max{0.5f, 0.5f};
    core::Vec2 pivot{0.5f, 0.5f};
    core::Vec2 position{0.0f, 0.0f};  // desde el punto de anclaje
    core::Vec2 size{200.0f, 60.0f};   // con anclas separadas: se suma al hueco
    // Giro (grados, positivo = antihorario) y escala sobre el pivote; los
    // heredan los hijos. Solo al pintar y al usar el raton: los LayoutGroup
    // los ignoran (como en Unity).
    float rotation = 0.0f;
    core::Vec2 scale{1.0f, 1.0f};
    void reflect(ecs::PropertyVisitor& v);
};

struct Image {
    core::Vec3 color{1.0f, 1.0f, 1.0f};
    float alpha = 1.0f;
    std::string texture;  // en Assets (vacia = color liso)
    float corner_radius = 0.0f;
    bool preserve_aspect = false;
    // Recibe el raton (como Raycast Target de uGUI): con false no tapa los
    // clics al juego ni a lo de debajo (la imagen fantasma de un arrastre, una
    // brujula decorativa). Las imagenes con opacidad 0 nunca lo tapan.
    bool raycast_target = true;
    // Atlas (como uvRect de RawImage, pero desde arriba a la izquierda): la
    // parte de la textura que se ve, en 0..1. Por defecto, toda.
    core::Vec2 uv_rect_pos{0.0f, 0.0f};
    core::Vec2 uv_rect_size{1.0f, 1.0f};
    // 9-slice: bordes que no se estiran, en pixeles de la imagen (de la parte
    // del atlas): izquierda/arriba y derecha/abajo. Todo 0 = sin 9-slice.
    // slice_scale: unidades del Canvas por pixel de la imagen en los bordes.
    core::Vec2 slice_left_top{0.0f, 0.0f};
    core::Vec2 slice_right_bottom{0.0f, 0.0f};
    float slice_scale = 1.0f;
    bool slice_fill_center = true;
    // Relleno (Image Type = Filled de uGUI): barras de vida y enfriamientos.
    // El origen y el sentido, como en Unity (ver FillMethod en UiGeometry.h).
    FillMethod fill_method = FillMethod::None;
    int fill_origin = 0;
    bool fill_clockwise = true;
    float fill_amount = 1.0f;  // 0..1
    void reflect(ecs::PropertyVisitor& v);
};

struct Text {
    std::string text = "Texto";
    // Clave de la tabla de localizacion (gameplay/Localization.h): si no esta
    // vacia, se muestra su texto en el idioma actual (y cambia con el idioma).
    std::string localization_key;
    float font_size = 32.0f;
    core::Vec3 color{1.0f, 1.0f, 1.0f};
    float alpha = 1.0f;
    HAlign h_align = HAlign::Center;
    VAlign v_align = VAlign::Middle;
    bool wrap = false;
    bool shadow = false;
    bool rich_text = true;   // etiquetas <b>, <color=...>...
    bool bold = false;
    bool italic = false;
    std::string font;        // .ttf / .otf en Assets (vacia = la del motor)
    float outline = 0.0f;    // grosor del contorno (unidades del Canvas)
    core::Vec3 outline_color{0.0f, 0.0f, 0.0f};
    float line_spacing = 1.0f;
    // Auto-size: el mayor tamano entre min y max con el que cabe en su rectangulo.
    bool auto_size = false;
    float font_size_min = 12.0f;
    float font_size_max = 72.0f;
    TextOverflow overflow = TextOverflow::Overflow;
    // <sprite=nombre>: la imagen sprite_folder/nombre (.png si no lleva extension).
    std::string sprite_folder;
    // <link=id>texto</link>: el clic en ese texto llama a on_link(id).
    Uuid link_target{};
    std::string on_link;
    void reflect(ecs::PropertyVisitor& v);
};

struct Button {
    bool interactable = true;
    core::Vec3 normal{0.16f, 0.36f, 0.72f};
    core::Vec3 hover{0.22f, 0.46f, 0.88f};
    core::Vec3 pressed{0.10f, 0.26f, 0.55f};
    core::Vec3 disabled{0.30f, 0.30f, 0.32f};
    float corner_radius = 8.0f;
    Uuid target{};           // objeto cuyo script recibe el clic (vacio = este)
    std::string on_click;    // metodo del script: function X:OnJugar(boton)
    void reflect(ecs::PropertyVisitor& v);
};

struct Slider {
    bool interactable = true;
    float min = 0.0f;
    float max = 1.0f;
    float value = 0.5f;
    bool whole_numbers = false;
    core::Vec3 track{0.18f, 0.18f, 0.21f};
    core::Vec3 fill{0.20f, 0.52f, 0.95f};
    core::Vec3 handle{0.95f, 0.95f, 0.97f};
    Uuid target{};
    std::string on_change;  // function X:OnVolumen(valor)
    void reflect(ecs::PropertyVisitor& v);
};

struct InputField {
    bool interactable = true;
    std::string text;
    std::string placeholder = "Escribe...";
    float font_size = 26.0f;
    int max_length = 0;  // caracteres (UTF-8: "n" con tilde cuenta 1); 0 = sin limite
    bool password = false;
    core::Vec3 background{0.10f, 0.10f, 0.12f};
    core::Vec3 text_color{1.0f, 1.0f, 1.0f};
    Uuid target{};
    std::string on_change;  // function X:OnEscribe(texto)
    std::string on_submit;  // Enter: function X:OnEnviar(texto)
    // En ejecucion (no se guardan): el cursor y el otro extremo de la
    // seleccion, en bytes del texto y siempre al principio de un caracter
    // (-1 = al final; anchor == caret: sin seleccion), y el desplazamiento
    // horizontal del texto (pixeles) para que el cursor se vea.
    int caret = -1;
    int anchor = -1;
    float scroll = 0.0f;
    void reflect(ecs::PropertyVisitor& v);
};

struct Toggle {
    bool interactable = true;
    bool on = false;
    core::Vec3 box{0.15f, 0.15f, 0.18f};
    core::Vec3 check{0.20f, 0.60f, 1.0f};
    Uuid target{};
    std::string on_change;  // function X:OnCasilla(activa)
    void reflect(ecs::PropertyVisitor& v);
};

struct Dropdown {
    bool interactable = true;
    std::vector<std::string> options{"Opcion A", "Opcion B", "Opcion C"};
    int value = 0;  // indice de la opcion elegida
    float font_size = 24.0f;
    core::Vec3 background{0.14f, 0.14f, 0.17f};
    core::Vec3 text_color{1.0f, 1.0f, 1.0f};
    core::Vec3 highlight{0.20f, 0.45f, 0.90f};
    float corner_radius = 6.0f;
    int max_visible = 6;  // opciones a la vez en la lista (el resto con la rueda)
    std::string font;     // .ttf / .otf en Assets (vacia = la del motor)
    Uuid target{};
    std::string on_change;  // function X:OnCalidad(indice)  (desde 1; texto: entity.dropdownText)
    // En ejecucion
    bool open = false;
    float list_scroll = 0.0f;
    void reflect(ecs::PropertyVisitor& v);
};

struct ScrollView {
    bool vertical = true;
    bool horizontal = false;
    core::Vec2 scroll{0.0f, 0.0f};  // desplazamiento del contenido (unidades del Canvas)
    float wheel_speed = 60.0f;
    bool inertia = true;
    float deceleration = 6.0f;      // frenado de la inercia (1/s)
    bool show_scrollbar = true;
    core::Vec3 background{0.08f, 0.08f, 0.10f};
    float background_alpha = 0.0f;
    core::Vec3 scrollbar_color{0.6f, 0.6f, 0.65f};
    // En ejecucion (lo calcula el sistema)
    core::Vec2 content{0.0f, 0.0f};   // tamano del contenido
    core::Vec2 velocity{0.0f, 0.0f};
    void reflect(ecs::PropertyVisitor& v);
};

struct LayoutGroup {
    LayoutType type = LayoutType::Vertical;
    core::Vec2 spacing{8.0f, 8.0f};
    core::Vec2 padding{10.0f, 10.0f};  // x = izquierda/derecha, y = arriba/abajo
    HAlign child_h = HAlign::Left;
    VAlign child_v = VAlign::Top;
    bool expand_width = true;    // los hijos ocupan todo el ancho (columna) o el alto (fila)
    bool expand_height = false;  // reparten el espacio sobrante a lo largo
    core::Vec2 cell_size{120.0f, 120.0f};  // rejilla
    int columns = 0;                      // rejilla: 0 = las que quepan
    bool fit_content = false;  // el rectangulo crece con los hijos (Content Size Fitter)
    void reflect(ecs::PropertyVisitor& v);
};

struct Mask {
    bool enabled = true;
    // Rectangulo (como antes), elipse inscrita o el alfa de un sprite (el de
    // `texture` o, vacio, el de su UIImage). Elipse y sprite recortan tambien
    // su propia imagen y el raton.
    MaskShape shape = MaskShape::Rectangle;
    std::string texture;
    float alpha_threshold = 0.5f;
    bool show_graphic = true;  // false: su UIImage solo da la forma (no se pinta)
    void reflect(ecs::PropertyVisitor& v);
};

// Eventos del puntero de un elemento (como el Event Trigger de uGUI): entrar,
// salir, clic derecho, doble clic, arrastrar y soltar encima. Sirve en
// cualquier elemento (una casilla del inventario: UIImage + esto). El evento
// lo recibe el elemento mas arriba bajo el raton o, si no tiene, su padre mas
// cercano con UIEventTrigger (el icono y el numero de una casilla cuentan como
// la casilla). Al script de C++ le llega on("Metodo", fn) con un objeto
// {entity, position (pixeles de la vista), button, other}: other es lo que se
// arrastra (on_drop) o donde se solto (on_drag_end). A los Visual Scripts, la
// entidad.
struct EventTrigger {
    Uuid target{};               // objeto cuyo script recibe los eventos (vacio = este)
    std::string on_hover;        // el raton entra
    std::string on_exit;         // el raton sale
    std::string on_click;        // pulsar y soltar el boton izquierdo encima (sin arrastrar)
    std::string on_scroll;       // rueda del raton encima (el valor llega en "wheel"; sube a su padre con on_scroll)
    std::string on_right_click;  // pulsar y soltar el boton derecho encima
    std::string on_double_click;
    std::string on_drag_begin;   // se pulsa encima y el raton se mueve drag_threshold pixeles
    std::string on_drag;         // cada frame que se mueve mientras se arrastra
    std::string on_drag_end;     // se suelta (other = el elemento con on_drop de debajo, o nada)
    std::string on_drop;         // le sueltan encima lo que se arrastraba (other = eso)
    float drag_threshold = 6.0f; // pixeles antes de empezar a arrastrar (un clic no arrastra)
    // 3.0: pulsar y soltar con cualquier boton (button: 0 izquierdo, 1
    // derecho, 2 central; el soltar llega al que se pulso), clic central y
    // pulsacion larga (izquierdo quieto long_press_time segundos: despues ya
    // no hay clic). Navegacion: seleccionado, deja de estarlo, enviar
    // (Enter/A) y cancelar (Escape/B); los dos ultimos suben al padre mas
    // cercano que los tenga (un menu recibe el Cancelar de sus botones).
    std::string on_pointer_down;
    std::string on_pointer_up;
    std::string on_middle_click;
    std::string on_long_press;
    float long_press_time = 0.5f;
    std::string on_select;
    std::string on_deselect;
    std::string on_submit;
    std::string on_cancel;
    void reflect(ecs::PropertyVisitor& v);
};

// Grupo (como el CanvasGroup de uGUI): multiplica la opacidad de todo lo de
// dentro y puede hacer que no responda o que no reciba el raton.
struct CanvasGroup {
    float alpha = 1.0f;
    bool interactable = true;
    bool blocks_raycasts = true;
    bool ignore_parent_groups = false;
    void reflect(ecs::PropertyVisitor& v);
};

// Navegacion de un elemento con el teclado o el mando (como la de los
// Selectable de uGUI). Sin el, los controles (boton, casilla, slider, campo,
// desplegable) navegan en automatico; con el, cualquier elemento (una casilla
// de inventario con UIEventTrigger, un Scroll View) es un sitio de parada.
struct Navigation {
    NavigationMode mode = NavigationMode::Automatic;
    Uuid up{};
    Uuid down{};
    Uuid left{};
    Uuid right{};
    bool wrap = false;  // sin vecino en esa direccion: salta al otro extremo
    void reflect(ecs::PropertyVisitor& v);
};

// --- Sistema ---

struct UiDrawCommand {
    enum class Type { Rect, Image, Text, Circle, Line, Triangle } type = Type::Rect;
    UiRect rect;       // en pixeles de la vista
    core::Vec4 color{1.0f, 1.0f, 1.0f, 1.0f};
    float radius = 0.0f;  // esquinas / circulo
    std::string texture;  // Image (ruta en Assets)
    std::string text;
    float font_size = 16.0f;  // ya escalado
    int h_align = 1;
    int v_align = 1;
    bool wrap = false;
    bool shadow = false;
    bool preserve_aspect = false;
    // Image: parte de la textura (uv, 0..1 desde arriba a la izquierda) y
    // 9-slice (bordes en pixeles de la imagen: izquierda, arriba, derecha,
    // abajo; 0 = sin 9-slice) con su escala a pixeles de la vista.
    core::Vec2 uv0{0.0f, 0.0f};
    core::Vec2 uv1{1.0f, 1.0f};
    core::Vec4 slice{0.0f, 0.0f, 0.0f, 0.0f};
    float slice_scale = 1.0f;
    bool slice_fill = true;
    // Texto
    bool rich = false;        // con etiquetas <b>, <color=...>...
    bool bold = false;
    bool italic = false;
    std::string font;         // .ttf en Assets
    float outline = 0.0f;     // pixeles
    core::Vec4 outline_color{0.0f, 0.0f, 0.0f, 1.0f};
    float line_spacing = 1.0f;
    float scale = 1.0f;       // del Canvas (para <size=N>)
    // Recorte (ScrollView, Mask)
    bool clipped = false;
    UiRect clip;
    entt::entity entity = entt::null;
    // --- 3.0 ---
    // Giro y escala (de rect a la pantalla; identidad = como antes) y el
    // recorte que no es un rectangulo de la pantalla (ademas de clip).
    UiXform xform;
    std::shared_ptr<const UiClipShape> shape;
    float thickness = 2.0f;  // Line
    // Image: relleno
    int fill_method = 0;  // FillMethod
    int fill_origin = 0;
    bool fill_clockwise = true;
    float fill_amount = 1.0f;
    // Texto: desbordamiento, auto-size (pixeles) e iconos en linea
    int overflow = 0;  // TextOverflow
    bool auto_size = false;
    float size_min = 0.0f;
    float size_max = 0.0f;
    std::string sprite_folder;
};

struct UiInput {
    float mouse_x = -1.0f, mouse_y = -1.0f;  // pixeles de la vista (-1 = fuera)
    bool mouse_down = false;
    bool mouse_pressed = false;
    bool mouse_released = false;
    // Boton derecho y doble clic del izquierdo (UIEventTrigger).
    bool right_down = false;
    bool right_pressed = false;
    bool right_released = false;
    bool double_click = false;
    std::string typed;  // caracteres escritos este frame
    bool backspace = false;
    bool enter = false;
    float wheel = 0.0f;  // rueda del raton (+ = hacia arriba)
    // Campo de texto con el foco: mover el cursor (con shift, seleccionar),
    // borrar hacia delante, seleccionar todo y el portapapeles.
    bool key_left = false;
    bool key_right = false;
    bool key_home = false;
    bool key_end = false;
    bool key_delete = false;
    bool shift = false;
    bool select_all = false;  // Ctrl+A
    bool copy = false;        // Ctrl+C
    bool cut = false;         // Ctrl+X
    bool paste = false;       // Ctrl+V
    std::string clipboard;    // el texto del portapapeles (con paste)
    std::function<void(const std::string&)> set_clipboard;  // copy / cut
    // Ancho en pixeles de un texto con la fuente de la interfaz a ese tamano
    // (colocar el cursor con el raton y dibujar la seleccion). Sin ella se
    // aproxima (medio tamano por caracter).
    std::function<float(const std::string& text, float font_px)> measure_text;
    // --- 3.0 ---
    bool middle_down = false;  // boton central
    bool middle_pressed = false;
    bool middle_released = false;
    // Navegacion de este frame (ademas de lo que llegue con setNavigationInput).
    bool nav_up = false;
    bool nav_down = false;
    bool nav_left = false;
    bool nav_right = false;
    bool submit = false;
    bool cancel = false;
};

// Navegacion de un frame (pulsaciones, ya con la repeticion al mantener).
struct UiNavInput {
    bool up = false, down = false, left = false, right = false;
    bool submit = false, cancel = false;
    bool any() const { return up || down || left || right || submit || cancel; }
    void merge(const UiNavInput& o) {
        up |= o.up;
        down |= o.down;
        left |= o.left;
        right |= o.right;
        submit |= o.submit;
        cancel |= o.cancel;
    }
};

// Repeticion al mantener una direccion (teclas, cruceta o stick): la primera
// al pulsar, despues de `delay` segundos una cada `rate`.
struct UiNavRepeat {
    std::array<float, 4> held{-1.0f, -1.0f, -1.0f, -1.0f};  // segundos mantenida (-1 = suelta)
    std::array<float, 4> next{0.0f, 0.0f, 0.0f, 0.0f};
    // up, down, left, right mantenidas -> pulsaciones de este frame.
    UiNavInput step(bool up, bool down, bool left, bool right, float dt, float delay, float rate);
};
// La navegacion por defecto de un dm::Input: flechas y WASD (si wasd), Enter
// y Espacio, Escape; cruceta y stick izquierdo, A y B de cualquier mando.
// `extra`: direcciones mantenidas y enviar/cancelar pulsados de otro sitio
// (las acciones del proyecto), con la misma repeticion.
UiNavInput navigationFromInput(const dm::Input& input, UiNavRepeat& repeat, float dt, bool wasd = true,
                               const UiNavInput& extra = {});

// Un rayo que usa la interfaz en el mundo (el de un mando de VR).
struct UiPointer {
    bool valid = false;
    core::Vec3 origin{};
    core::Vec3 direction{0.0f, 0.0f, -1.0f};
    bool down = false;  // gatillo pulsado
};

// Donde corta un rayo a un Canvas en el mundo.
struct UiPointerHit {
    bool hit = false;
    float distance = 0.0f;  // metros por el rayo
    core::Vec3 point{};
    entt::entity canvas = entt::null;
    bool over_control = false;  // sobre un Button, Slider, Toggle o campo
};

// Lo que hay que pintar de un Canvas en el mundo: su lista de dibujo (en
// pixeles de su resolucion de referencia) y donde va el panel.
struct WorldCanvasDraw {
    entt::entity canvas = entt::null;
    float width = 0.0f;   // pixeles
    float height = 0.0f;
    core::Mat4 transform = core::Mat4::identity();  // centro y giro en el mundo (sin escala)
    core::Vec2 size{};                              // metros
    std::vector<UiDrawCommand> commands;
};

struct UiEvent {
    ecs::Entity source;  // el control
    ecs::Entity target;  // quien tiene el script
    std::string method;
    // Pointer: un evento de UIEventTrigger (position, button, other).
    // Text tambien: el id de un enlace de UIText (on_link).
    enum class Kind { Click, Number, Text, Bool, Pointer } kind = Kind::Click;
    float number = 0.0f;
    std::string text;
    bool flag = false;
    core::Vec2 position{};  // Pointer: el raton (pixeles de la vista)
    int button = 0;         // Pointer: 0 izquierdo, 1 derecho, 2 central
    ecs::Entity other;      // Pointer: lo arrastrado (on_drop) o donde se solto (on_drag_end)
};

class UiSystem {
public:
    // Rectangulos, interaccion (si `interactive`) y la lista de dibujo para
    // una vista de width x height pixeles.
    void update(ecs::World& world, float width, float height, const UiInput& input, bool interactive, float time);
    const std::vector<UiDrawCommand>& drawList() const { return draw_; }
    // Eventos de este update (para los scripts).
    std::vector<UiEvent> takeEvents();
    // El raton esta sobre algun control o se esta escribiendo (el juego no
    // deberia usar ese clic/teclado).
    bool capturingMouse() const { return capturing_mouse_; }
    // Lo mismo, con el nombre de la API de los scripts (UI.pointerOverUi): el
    // raton estaba sobre la interfaz en el ultimo update (un control, una
    // imagen que recibe el raton, un ScrollView o una lista abierta).
    bool pointerOverUi() const { return capturing_mouse_; }
    bool typing() const { return focused_ != entt::null; }
    // El campo de texto con el foco (entt::null si no hay).
    entt::entity focusedField() const { return focused_; }
    // Sube los Canvas de pantalla `pixels` (moviles: que el teclado en
    // pantalla no tape el campo con el foco). Dibujo y toques van juntos.
    void setViewOffsetY(float pixels) { view_offset_y_ = pixels; }
    float viewOffsetY() const { return view_offset_y_; }
    // Da el foco a un campo de texto (con el cursor al final) o se lo quita
    // (entt::null). false si no es un UIInputField que responde.
    bool focus(ecs::World& world, entt::entity field);
    // La entrada que ven los scripts, sin los clics de la interfaz: un boton
    // del raton que se pulso con el raton sobre la interfaz no llega al juego
    // (ni pulsado, ni mantenido, ni soltado) hasta que se suelta; uno que se
    // pulso fuera sigue siendo del juego aunque pase por encima. La rueda
    // sobre la interfaz tampoco. Una vez por frame, antes de los scripts, con
    // una copia de la entrada (usa el estado del ultimo update()).
    void filterGameInput(dm::Input& input);
    // Rectangulo (pixeles) de un elemento en el ultimo update (editor y
    // Entity:uiScreenRect de los scripts).
    bool rectOf(entt::entity entity, UiRect& rect) const;
    // UIEventTrigger: el elemento que se esta arrastrando (on_drag_begin..
    // on_drag_end) o entt::null.
    entt::entity draggedElement() const { return drag_active_ ? drag_source_ : entt::entity{entt::null}; }
    float scaleOf(entt::entity entity) const;  // escala de su Canvas
    // UI.scale de los scripts: pixeles de la vista por unidad del Canvas de
    // `entity` (el suyo o, si es un Canvas, el propio; entt::null = el primer
    // Canvas de pantalla), con el tamano de la vista del ultimo update(). 1 si
    // no hay. Para pasar pixeles (Input.mouse, un punto del mundo en
    // pantalla) a unidades del Canvas: pixeles / escala.
    float scaleFor(ecs::World& world, entt::entity entity) const;
    // Elemento visible mas arriba bajo un punto (seleccion en el editor).
    entt::entity pick(float x, float y) const;
    // Hay un control que se puede pulsar (Button, Slider, Toggle, InputField)
    // bajo el punto: en moviles ese dedo va a la interfaz, no al joystick.
    bool interactiveAt(const ecs::World& world, float x, float y) const;
    void reset();

    // --- 3.0 ---
    // Giro y escala (heredados) de un elemento en el ultimo update: de su
    // rectangulo (rectOf) a la pantalla. false si no se ve.
    bool xformOf(entt::entity entity, UiXform& xform) const;
    // Su caja en la pantalla (ya girada y escalada; sin giro, rectOf).
    bool screenBoundsOf(entt::entity entity, UiRect& rect) const;
    // Carpeta Assets: mascaras por sprite (el alfa de la imagen).
    void setAssetsRoot(const std::filesystem::path& root);
    // Navegacion con teclado y mando: el elemento seleccionado (UI.select y
    // UI.selected de los scripts). select(null) lo quita.
    bool select(ecs::World& world, entt::entity entity);
    entt::entity selected() const { return selected_; }
    // Se ve el contorno del seleccionado (se uso el teclado o el mando; un
    // clic del raton lo esconde, sin quitar la seleccion).
    bool navigationHighlight() const { return nav_highlight_ && selected_ != entt::null; }
    // La navegacion de este frame (teclado, mando, acciones o UI.navigate):
    // se junta con la de UiInput en el siguiente update().
    void setNavigationInput(const UiNavInput& nav) { pending_nav_.merge(nav); }
    // El ultimo evento del puntero de UIEventTrigger (position, button,
    // wheel, other) o nullptr: UI.pointerEvent, para los Visual Scripts.
    // Mientras se entrega uno (markPointerEvent), ese.
    const UiEvent* lastPointerEvent() const { return has_last_pointer_ ? &last_pointer_ : nullptr; }
    // Se va a entregar `method` a `target` desde `source` (el gancho de
    // eventos de los scripts, antes que los Visual Scripts): si es uno del
    // puntero de la ultima tanda de takeEvents(), pasa a ser el de
    // lastPointerEvent. En un frame puede haber varios (soltar y clic, salir
    // de uno y entrar en otro) y cada manejador tiene que ver el suyo.
    void markPointerEvent(entt::entity target, const std::string& method, entt::entity source);
    // Algun Canvas con navegacion en el ultimo update(): sin ninguno, la
    // entrada de navegacion no hace falta leerla.
    bool hasNavigation() const { return !frame_nav_canvases_.empty(); }

    // --- Canvas en el mundo (modo Mundo) ---
    static constexpr std::size_t kMaxPointers = 2;
    // Rectangulos, interaccion con los rayos (Button, Toggle, Slider) y la
    // lista de dibujo de cada uno. Los eventos van con los de update().
    void updateWorld(ecs::World& world, const std::array<UiPointer, kMaxPointers>& pointers, bool interactive,
                     float time);
    const std::vector<WorldCanvasDraw>& worldCanvases() const { return world_canvases_; }
    const std::array<UiPointerHit, kMaxPointers>& pointerHits() const { return pointer_hits_; }

private:
    struct Laid {
        entt::entity entity;
        UiRect rect;
        UiRect parent;
        float scale;
        bool clipped = false;
        UiRect clip;  // pixeles
        // 3.0
        bool transformed = false;  // giro o escala (suyo o de un padre)
        UiXform xform;             // de rect a la pantalla
        UiXform inverse;           // de la pantalla a rect
        std::shared_ptr<const UiClipShape> shape;  // recorte no rectangular (pixeles de la pantalla)
        float alpha = 1.0f;        // UICanvasGroup
        bool interactable = true;
        bool blocks = true;        // recibe el raton (blocks_raycasts)
        entt::entity canvas = entt::null;  // su Canvas raiz
    };
    // Lo que hereda un elemento de sus padres al colocarlo.
    struct NodeState {
        bool clipped = false;
        UiRect clip;
        bool transformed = false;
        UiXform xform;
        std::shared_ptr<const UiClipShape> shape;
        float alpha = 1.0f;
        bool interactable = true;
        bool blocks = true;
        entt::entity canvas = entt::null;
    };
    // Que control tiene encima o pulsado cada puntero (el raton es el 0).
    struct DrawState {
        std::array<entt::entity, kMaxPointers> hovered{entt::null, entt::null};
        std::array<entt::entity, kMaxPointers> pressed{entt::null, entt::null};
        entt::entity focused = entt::null;
    };
    void layoutCanvas(ecs::World& world, const ecs::Entity& canvas, const UiRect& root, float scale,
                      std::vector<Laid>& out) const;
    void layoutNode(ecs::World& world, const ecs::Entity& e, const UiRect& rect, float scale, const NodeState& parent,
                    std::vector<Laid>& out) const;
    // El punto (pixeles de la vista) cae en el elemento: su rectangulo (con
    // giro y escala) y sus recortes. hitAt: ademas recibe el raton.
    bool containsPoint(const Laid& l, float x, float y) const {
        if (l.clipped && !l.clip.contains(x, y)) return false;
        if (l.shape != nullptr && !l.shape->contains(x, y)) return false;
        if (!l.transformed) return l.rect.contains(x, y);
        const core::Vec2 p = l.inverse.apply(x, y);
        return l.rect.contains(p.x, p.y);
    }
    bool hitAt(const Laid& l, float x, float y) const { return l.blocks && containsPoint(l, x, y); }
    const Laid* laidOf(entt::entity entity) const;
    // Un punto de la pantalla en el espacio de su rectangulo (sin giro).
    static core::Vec2 localPoint(const Laid* l, float x, float y) {
        return l != nullptr && l->transformed ? l->inverse.apply(x, y) : core::Vec2{x, y};
    }
    // Recorte de una mascara eliptica o por sprite (pixeles de la pantalla),
    // con cache por elemento (no se rehace si no cambia).
    std::shared_ptr<const UiClipShape> maskShape(entt::entity entity, const Mask& mask, const std::string& image,
                                                 const UiRect& px, const UiXform& xform,
                                                 const std::shared_ptr<const UiClipShape>& parent) const;
    struct SpriteMask {
        bool ok = false;
        std::vector<UiPolygon> pieces;  // 0..1
    };
    const SpriteMask& spriteMask(const std::string& image, float threshold) const;
    struct ShapeCache {
        UiRect px;
        UiXform xform;
        std::shared_ptr<const UiClipShape> parent;
        int shape = 0;
        std::string image;
        float threshold = 0.0f;
        std::shared_ptr<const UiClipShape> result;
        std::uint64_t frame = 0;
    };
    mutable std::unordered_map<entt::entity, ShapeCache> shape_cache_;
    mutable std::unordered_map<std::string, SpriteMask> sprite_masks_;
    std::filesystem::path assets_root_;
    std::uint64_t frame_ = 0;
    // Hay algun UICanvasGroup en el mundo (si no, ni se mira si un control
    // responde por su grupo).
    bool any_group_ = false;
    // Los Canvas raiz con navegacion de este update (en orden de dibujo).
    std::vector<entt::entity> frame_nav_canvases_;
    // Lista abierta de un Dropdown: rectangulo de la opcion i (pixeles).
    UiRect dropdownItemRect(const UiRect& box, const Dropdown& d, int i) const;
    float view_width_ = 0.0f;
    float view_height_ = 0.0f;
    float view_offset_y_ = 0.0f;
    float last_time_ = -1.0f;
    entt::entity open_dropdown_ = entt::null;
    entt::entity scroll_drag_ = entt::null;
    core::Vec2 scroll_drag_last_{};
    core::Vec2 scroll_drag_start_{};
    bool scroll_drag_moved_ = false;  // paso el umbral: ya desplaza y no es un clic
    // Lista abierta de un Dropdown pulsada: se arrastra con el dedo y elige al
    // soltar sin haberse movido (al pulsar ya no elige: en el movil no se podia bajar).
    bool list_drag_ = false;
    bool list_drag_moved_ = false;
    float list_drag_start_y_ = 0.0f;
    float list_drag_last_y_ = 0.0f;
    void buildDraw(ecs::World& world, const std::vector<Laid>& laid, const DrawState& state, const UiInput& input,
                   bool interactive, float time, std::vector<UiDrawCommand>& out);
    ecs::Entity targetOf(ecs::World& world, ecs::Entity source, const Uuid& target) const;
    // Clic de un Button o un Toggle; el valor de un Slider (t = 0..1 de su barra).
    void activate(ecs::World& world, ecs::Entity control);
    void setSlider(ecs::World& world, ecs::Entity control, float t);
    // UIEventTrigger: el que recibe el puntero en (x, y) (sin `exclude` ni sus
    // hijos) y un evento suyo.
    entt::entity triggerAt(ecs::World& world, float x, float y, entt::entity exclude) const;
    void pointerEvent(ecs::World& world, entt::entity source, std::string EventTrigger::*method, const UiInput& input,
                      int button, entt::entity other);
    void updatePointerEvents(ecs::World& world, const UiInput& input, entt::entity trigger, bool consumed, float time);
    // Campo de texto: el cursor donde esta el raton (keep_anchor: ampliando la
    // seleccion) y la edicion del que tiene el foco.
    void placeCaret(entt::entity entity, InputField& field, const UiInput& input, bool keep_anchor) const;
    void editField(ecs::World& world, ecs::Entity entity, InputField& field, const UiInput& input, entt::entity hovered);
    bool ignore_enter_ = false;  // focus() desde un script: ese Enter no envia
    entt::entity hover_trigger_ = entt::null;
    entt::entity right_target_ = entt::null;
    entt::entity left_target_ = entt::null;  // on_click: donde se pulso el izquierdo
    entt::entity drag_source_ = entt::null;
    bool drag_active_ = false;
    core::Vec2 drag_start_{};
    core::Vec2 drag_last_{};
    // 3.0: donde se pulso cada boton (on_pointer_up y clic central), la
    // pulsacion larga y el ultimo evento del puntero.
    std::array<entt::entity, 3> down_target_{entt::null, entt::null, entt::null};
    entt::entity long_target_ = entt::null;
    float long_start_ = 0.0f;
    core::Vec2 long_pos_{};
    bool long_fired_ = false;
    UiEvent last_pointer_;
    bool has_last_pointer_ = false;
    // Los del puntero de la ultima tanda de takeEvents() y el primero que aun
    // no se ha entregado (markPointerEvent).
    std::vector<UiEvent> dispatch_pointer_;
    std::size_t dispatch_next_ = 0;
    // Enlaces de UIText: el que se pulso.
    entt::entity link_entity_ = entt::null;
    std::string link_id_;
    std::string linkAt(ecs::World& world, const Laid& l, float x, float y) const;
    void updateLinks(ecs::World& world, const UiInput& input, bool consumed);
    // Navegacion con teclado y mando (UiNavigation.cpp).
    entt::entity selected_ = entt::null;
    bool nav_highlight_ = false;
    UiNavInput pending_nav_;
    std::vector<entt::entity> nav_canvases_;  // los Canvas con navegacion del frame anterior
    int dropdown_nav_ = -1;                   // opcion resaltada con el teclado en la lista abierta
    // UI.select de un control que aun no estaba colocado (su Canvas se activo
    // en el mismo frame): se elige en el siguiente update.
    entt::entity pending_select_ = entt::null;
    void updateNavigation(ecs::World& world, const UiNavInput& nav, bool was_typing);
    bool navigationCanvas(entt::entity canvas) const;
    // Elige la opcion `index` de la lista abierta (con on_change) y la cierra.
    void pickDropdown(ecs::World& world, entt::entity entity, Dropdown& d, int index);
    bool selectable(ecs::World& world, const Laid& l) const;
    entt::entity findNeighbor(ecs::World& world, const Laid& from, int direction) const;
    entt::entity firstSelectable(ecs::World& world, entt::entity canvas) const;
    void setSelected(ecs::World& world, entt::entity entity);
    void bubbleEvent(ecs::World& world, entt::entity from, std::string EventTrigger::*method, const UiInput& input);
    void scrollIntoView(ecs::World& world, entt::entity entity);

    std::vector<Laid> laid_;
    std::vector<UiDrawCommand> draw_;
    std::vector<UiEvent> events_;
    entt::entity pressed_ = entt::null;
    entt::entity dragging_ = entt::null;
    entt::entity focused_ = entt::null;
    bool capturing_mouse_ = false;
    // filterGameInput: botones del raton (izquierdo, derecho, central) que se
    // pulsaron sobre la interfaz y aun no se han soltado.
    std::array<bool, 3> ui_buttons_{false, false, false};

    std::vector<WorldCanvasDraw> world_canvases_;
    std::array<UiPointerHit, kMaxPointers> pointer_hits_{};
    struct PointerState {
        bool was_down = false;
        entt::entity pressed = entt::null;
        entt::entity dragging = entt::null;
    };
    std::array<PointerState, kMaxPointers> pointer_states_{};
};

// Rectangulo de un RectTransform dentro del de su padre (unidades del Canvas).
UiRect layoutRect(const RectTransform& rt, const UiRect& parent);

// Escala de un Canvas de pantalla en una vista de width x height pixeles
// (pixeles por unidad del Canvas). La raiz del Canvas mide width / escala x
// height / escala unidades.
float canvasScale(const Canvas& canvas, float width, float height);

// Texto enriquecido troceado: cada trozo con su estilo. Lo usan el render de
// la UI y quien quiera medir.
struct RichRun {
    std::string text;  // puede llevar saltos de linea
    core::Vec4 color{1.0f, 1.0f, 1.0f, 1.0f};
    float size = 16.0f;
    bool bold = false;
    bool italic = false;
    bool underline = false;
    bool strike = false;
    // 3.0: <sprite=nombre> (un trozo sin texto) y <link=id>...</link>.
    std::string sprite;
    std::string link;
};
std::vector<RichRun> parseRichText(const std::string& text, const core::Vec4& color, float size, float scale,
                                   bool bold, bool italic);
// El texto sin etiquetas.
std::string stripRichText(const std::string& text);

// --- Texto 3.0: lineas, desbordamiento y auto-size (UiText.cpp) ---
// Medida de un trozo de texto (ancho en pixeles) para un tamano.
using TextPieceMeasure = std::function<float(const std::string& text, float size_px, bool bold)>;
// La medida de la interfaz con sus fuentes de verdad (la pone quien pinta,
// UiRenderer); sin ella, medio tamano por caracter. `font`: .ttf de Assets.
using TextMeasure = std::function<float(const std::string& text, float size_px, bool bold, const std::string& font)>;
void setTextMeasure(TextMeasure measure);
float measureUiText(const std::string& text, float size_px, bool bold, const std::string& font);

// Un trozo colocado en su linea (una palabra con sus espacios, un icono...).
struct TextPiece {
    std::string text;
    core::Vec4 color{1.0f, 1.0f, 1.0f, 1.0f};
    float size = 16.0f;
    bool bold = false;
    bool italic = false;
    bool underline = false;
    bool strike = false;
    std::string sprite;  // icono en linea (size x size)
    std::string link;    // id del enlace (vacio = ninguno)
    float x = 0.0f;      // desde el principio de la linea
    float width = 0.0f;
};
struct TextLine {
    std::vector<TextPiece> pieces;
    float width = 0.0f;
    float height = 0.0f;
    float x = 0.0f;  // colocada (placeText): desde la izquierda del rectangulo
    float y = 0.0f;  // desde arriba
};
struct TextLayout {
    std::vector<TextLine> lines;
    float height = 0.0f;  // total (con el interlineado)
    bool truncated = false;
    float size = 0.0f;    // tamano base (layoutCommand: el de auto-size)
};
// Lineas (ajuste de palabras si wrap_width > 0, saltos de linea), como las
// pintaba el render de la UI: cada palabra con sus espacios detras.
TextLayout layoutText(const std::vector<RichRun>& runs, float base_size, float wrap_width, float line_spacing,
                      const TextPieceMeasure& measure);
// Desbordamiento: Truncate deja las lineas que caben en max_height (al menos
// una); Ellipsis ademas termina con "..." la ultima que se ve si sobra texto
// y corta a max_width las lineas mas anchas.
void applyOverflow(TextLayout& layout, TextOverflow mode, float max_width, float max_height, float line_spacing,
                   const TextPieceMeasure& measure);
// Coloca las lineas (alineacion 0/1/2) en un rectangulo de rect_w x rect_h.
void placeText(TextLayout& layout, float rect_w, float rect_h, int h_align, int v_align, float line_spacing);
// Los trozos de un comando de texto (enriquecido o no), con sus iconos y enlaces.
std::vector<RichRun> textRuns(const UiDrawCommand& c);
// Auto-size: el mayor tamano (pixeles enteros) entre min_px y max_px con el
// que el texto cabe en w x h (con ajuste de linea si wrap).
float fitTextSize(const UiDrawCommand& c, float w, float h, float min_px, float max_px, const TextPieceMeasure& measure);
// Todo junto, como lo pinta UiRenderer: tamano (auto-size), lineas,
// desbordamiento y colocacion en c.rect. fit_measure: la medida para buscar
// el tamano de auto-size (vacia = measure; el render mide a un tamano de
// referencia y escala, para no crear letras de todos los tamanos).
TextLayout layoutCommand(const UiDrawCommand& c, const TextPieceMeasure& measure,
                         const TextPieceMeasure& fit_measure = {});
// Los trozos de c con un tamano base distinto (auto-size).
std::vector<RichRun> textRuns(const UiDrawCommand& c, float base_size);

void registerUiComponents();

}  // namespace cramion::ui

#endif  // CRAMION_CORE_UI_H
