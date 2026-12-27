// MCP (Model Context Protocol) del editor: las herramientas con las que una IA
// trabaja en el motor (escenas, objetos, componentes, scripts, shaders,
// materiales, modelos, prefabs, Play, scripts de C++, consola y capturas). El transporte
// esta en McpServer; aqui el JSON-RPC y cada herramienta, siempre en el hilo
// principal y con deshacer como si lo hiciera el usuario.

#include "EditorApp.h"
#include <CramionFX/asset/ImageFile.h>

#include <CramionCore/terrain/TerrainGenerator.h>
#include <CramionCore/terrain/TerrainGrid.h>
#include <CramionCore/environment/Environment.h>
#include <CramionCore/cvar/CVar.h>
#include <CramionCore/profiling/Profiler.h>
#include <CramionCore/ecs/AnimatorController.h>
#include <CramionCore/ecs/RenderPipelineSettings.h>

#include "CramionCore/project/DataPack.h"

#include "Dialogs.h"
#include "EditorAssetGraph.h"
#include "EditorLog.h"
#include "ProjectTemplates.h"

#include <imgui.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <ctime>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <sstream>

#if !defined(_WIN32)
#include <thread>

namespace {
// Sleep de Win32 (milisegundos).
void Sleep(unsigned milliseconds) { std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds)); }
}  // namespace
#endif

namespace cramion::editor {

// EditorSelfTest.cpp: la ventana tal como se ve, guardada como PNG.
std::vector<std::uint8_t> captureEditorWindow(HWND hwnd, const std::filesystem::path& png);

using json = nlohmann::json;
using core::Vec3;

namespace {

constexpr const char* kProtocolVersions[] = {"2025-06-18", "2025-03-26", "2024-11-05"};

struct ToolError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// Resultado de una compilacion de los scripts de C++ (cpp_compile con sync y
// cpp_compile_status): errores (archivo:linea), fallos en Play y clases.
nlohmann::json cppCompileJson(const scripting::CppCompileResult& r, const scripting::CppScriptSystem& scripts) {
    using json = nlohmann::json;
    json errors = json::array();
    for (const scripting::ScriptError& e : r.errors) errors.push_back(json{{"file", e.file}, {"line", e.line}, {"message", e.message}});
    json runtime = json::array();
    for (const scripting::ScriptError& e : scripts.errors()) runtime.push_back(json{{"file", e.file}, {"line", e.line}, {"message", e.message}});
    return json{{"ok", r.ok}, {"nothing_to_compile", r.nothing_to_compile}, {"compiler", r.compiler}, {"seconds", r.seconds},
                {"errors", errors}, {"runtime_errors", runtime}, {"classes", scripts.classes()},
                {"log", r.ok ? std::string() : r.log.substr(0, 4000)},
                // 3.1 (recarga rapida): compilados ahora, de la cache, sin cambios, cancelada y el nivel -O.
                {"compiled", r.compiled}, {"reused", r.reused}, {"unchanged", r.unchanged}, {"cancelled", r.cancelled},
                {"optimization", r.optimization}};
}

std::string base64(const std::vector<std::uint8_t>& data) {
    static const char* table = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((data.size() + 2) / 3 * 4);
    for (std::size_t i = 0; i < data.size(); i += 3) {
        const std::uint32_t n = (static_cast<std::uint32_t>(data[i]) << 16) |
                                (i + 1 < data.size() ? static_cast<std::uint32_t>(data[i + 1]) << 8 : 0u) |
                                (i + 2 < data.size() ? static_cast<std::uint32_t>(data[i + 2]) : 0u);
        out += table[(n >> 18) & 63];
        out += table[(n >> 12) & 63];
        out += i + 1 < data.size() ? table[(n >> 6) & 63] : '=';
        out += i + 2 < data.size() ? table[n & 63] : '=';
    }
    return out;
}

json vec(const Vec3& v) { return json::array({v.x, v.y, v.z}); }

std::uint64_t vramMb(const gfx::VulkanRenderer& renderer, bool used) {
    std::uint64_t u = 0;
    std::uint64_t b = 0;
    if (!renderer.device().videoMemory(u, b)) return 0;
    return (used ? u : b) >> 20;
}

// Geometria virtualizada (performance_stats): lo que dibujo la vista hace un par de
// frames y lo que ocupan sus jerarquias.
json virtualGeometryJson(const gfx::VulkanRenderer& renderer) {
    const gfx::VulkanRenderer::VirtualGeometryStats s = renderer.virtualGeometryStats();
    return json{{"supported", renderer.virtualGeometrySupported()},
                {"enabled", renderer.virtualGeometryEnabled()},
                {"source_triangles", s.view.source_triangles},
                {"drawn_triangles", s.view.triangles},
                {"instances", s.view.instances},
                {"clusters", s.view.clusters},
                {"clusters_occluded", s.view.clusters_occluded},
                {"nodes", s.view.nodes},
                {"nodes_tested", s.view.candidates},
                {"nodes_occluded", s.view.nodes_occluded},
                {"meshes", s.meshes},
                {"mesh_triangles", s.mesh_triangles},
                {"hierarchy_mb", static_cast<double>(s.mesh_bytes) / (1024.0 * 1024.0)},
                {"source_mb", static_cast<double>(s.source_bytes) / (1024.0 * 1024.0)},
                {"pending", s.pending}};
}

// Estado del presupuesto adaptativo (performance_stats, graphics_settings).
json budgetJson(const gfx::VulkanRenderer& renderer) {
    const gfx::FrameBudget& budget = renderer.frameBudget();
    const gfx::HardwareProfile& hw = renderer.hardwareProfile();
    json levers = json::object();
    for (std::size_t i = 0; i < gfx::kLeverCount; ++i) {
        const auto lever = static_cast<gfx::Lever>(i);
        levers[gfx::FrameBudget::leverName(lever)] =
            std::to_string(budget.level(lever)) + "/" + std::to_string(budget.maxLevel(lever));
    }
    return json{{"enabled", budget.enabled()},
                {"target_fps", budget.targetFps()},
                {"smoothed_gpu_ms", budget.smoothedGpuMs()},
                {"hardware_tier", gfx::tierName(hw.tier)},
                {"gpu", hw.gpu_name},
                {"vram_mb", hw.vram_mb},
                {"levers", levers},
                {"last_action", budget.lastAction()},
                {"texture_size_limit", renderer.textureSizeLimit()},
                {"vram_used_mb", vramMb(renderer, true)},
                {"vram_budget_mb", vramMb(renderer, false)}};
}

Vec3 readVec(const json& j, const char* key, const Vec3& fallback) {
    const auto it = j.find(key);
    if (it == j.end() || !it->is_array() || it->size() < 3) return fallback;
    return Vec3{(*it)[0].get<float>(), (*it)[1].get<float>(), (*it)[2].get<float>()};
}

// Origen flotante: las posiciones del mundo que usan las herramientas son
// LOCALES (relativas a world.origin(); absoluta = origen + local). Con
// "absolute": true en los argumentos, la posicion se lee como absoluta (en
// doble precision) y se pasa a local con world.local().
bool wantsAbsolute(const json& args) {
    const auto it = args.find("absolute");
    return it != args.end() && it->is_boolean() && it->get<bool>();
}

Vec3 readPosition(const json& args, const char* key, const Vec3& fallback, const ecs::World& world) {
    if (!wantsAbsolute(args)) return readVec(args, key, fallback);
    const auto it = args.find(key);
    if (it == args.end() || !it->is_array() || it->size() < 3) return fallback;
    return world.local(ecs::DVec3{(*it)[0].get<double>(), (*it)[1].get<double>(), (*it)[2].get<double>()});
}

json originJson(const ecs::World& world) {
    const ecs::DVec3& o = world.origin();
    return json::array({o.x, o.y, o.z});
}

std::string readText(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::stringstream s;
    s << in.rdbuf();
    return s.str();
}

std::vector<std::uint8_t> readBytes(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(in), {});
}

// Un nombre de archivo seguro a partir de lo que pida la IA.
std::string safeName(std::string name) {
    for (char& c : name) {
        if (c == '<' || c == '>' || c == ':' || c == '"' || c == '/' || c == '\\' || c == '|' || c == '?' || c == '*') c = '_';
    }
    return name.empty() ? std::string("Nuevo") : name;
}

// --- Definicion de las herramientas (tools/list) ------------------------------
json prop(const char* type, const char* description) { return json{{"type", type}, {"description", description}}; }
json vec3Prop(const char* description) {
    return json{{"type", "array"}, {"items", {{"type", "number"}}}, {"minItems", 3}, {"maxItems", 3}, {"description", description}};
}
// Parametro "absolute" de las herramientas que reciben posiciones del mundo.
json absoluteProp() {
    return prop("boolean", "true: las posiciones/coordenadas dadas son ABSOLUTAS y se pasan a locales con el origen "
                           "flotante (como Scene.toLocal). Por defecto false: son LOCALES (relativas al origen actual).");
}

struct ToolDef {
    const char* name;
    const char* description;
    json properties;
    std::vector<std::string> required;
};

const std::vector<ToolDef>& toolDefs() {
    static const std::vector<ToolDef> defs = [] {
        const json entity = prop("string", "La entidad: su UUID, su nombre o una ruta Padre/Hijo");
        std::vector<ToolDef> d;
        d.push_back({"help", "Guia rapida del motor Cramion para la IA: convenciones, formatos (.cpp, .crshader, .crmat) y flujo de trabajo recomendado. Llamala primero.", json::object(), {}});
        d.push_back({"editor_state", "Estado del editor: proyecto abierto, escena, si hay cambios sin guardar, modo Play, seleccion, la camara de la vista del editor (camera_position, camera_forward) y TU camara, la de screenshot (mcp_camera).", json::object(), {}});
        d.push_back({"list_projects", "Proyectos recientes y plantillas disponibles para crear uno.", json::object(), {}});
        d.push_back({"open_project", "Abre un proyecto (.crproj o su carpeta).", {{"path", prop("string", "Ruta del .crproj o de la carpeta del proyecto")}, {"force", prop("boolean", "Descartar cambios sin guardar")}, {"show_loading", prop("boolean", "Abrir como el Hub, con el dialogo de carga (vuelve enseguida)")}}, {"path"}});
        d.push_back({"create_project", "Crea un proyecto nuevo desde una plantilla y lo abre.", {{"name", prop("string", "Nombre del proyecto")}, {"folder", prop("string", "Carpeta donde crearlo (por defecto Documentos/Cramion Projects)")}, {"template", prop("string", "Id de la plantilla (ver list_projects); por defecto 'blank'")}}, {"name"}});
        d.push_back({"list_entities", "Arbol de la escena: cada entidad con su UUID, nombre, componentes e hijos.", {{"root", entity}, {"depth", prop("integer", "Profundidad maxima (por defecto 12)")}}, {}});
        d.push_back({"get_entity", "Todo de una entidad: transformacion y cada componente con sus campos (JSON).", {{"entity", entity}}, {"entity"}});
        d.push_back({"create_entity", "Crea una entidad. type: empty, cube, sphere, plane, cylinder, capsule, directional_light, point_light, spot_light, camera, decal, vehicle, character (Character Controller), terrain, voxel_world, ocean, lake, river. Opcional: posicion, giro (grados), escala, padre y componentes {\"Tipo\": {campos}}. La posicion es LOCAL al origen flotante (absoluta = origen + local; el origen va en la respuesta y en editor_state); con absolute=true se da en coordenadas absolutas.",
                     {{"type", prop("string", "Que crear (por defecto empty)")}, {"name", prop("string", "Nombre")}, {"parent", entity},
                      {"position", vec3Prop("Posicion en el mundo (local al origen flotante salvo absolute=true)")}, {"absolute", absoluteProp()},
                      {"rotation", vec3Prop("Giro local en grados (X, Y, Z)")}, {"scale", vec3Prop("Escala local")},
                      {"components", prop("object", "Componentes a anadir/ajustar: {\"Light\": {\"intensity\": 5}, \"Rigidbody\": {}}")}}, {}});
        d.push_back({"modify_entity", "Cambia nombre, activo, tag, padre, posicion (mundo), posicion local, giro (grados) o escala de una entidad. 'position' es del mundo pero LOCAL al origen flotante (con absolute=true, absoluta); 'local_position' es relativa al padre y no le afecta absolute.",
                     {{"entity", entity}, {"name", prop("string", "Nombre nuevo")}, {"active", prop("boolean", "Activa")}, {"tag", prop("string", "Tag")},
                      {"parent", prop("string", "Nuevo padre (UUID/nombre; vacio = raiz)")}, {"position", vec3Prop("Posicion en el mundo (local al origen flotante salvo absolute=true)")},
                      {"absolute", absoluteProp()},
                      {"local_position", vec3Prop("Posicion relativa al padre")}, {"rotation", vec3Prop("Giro local en grados")}, {"scale", vec3Prop("Escala local")}}, {"entity"}});
        d.push_back({"delete_entity", "Borra una entidad y sus hijos.", {{"entity", entity}}, {"entity"}});
        d.push_back({"cvar_list", "Variables de configuracion (CVars) del motor y del juego: nombre, valor, por defecto, tipo, limites y descripcion.",
                     {{"filter", prop("string", "Solo las que contengan este texto")}}, {}});
        d.push_back({"cvar_set", "Cambia una CVar (o la vuelve a su valor por defecto con reset). Las 'guardadas' se escriben en ProjectSettings/CVars.json.",
                     {{"name", prop("string", "Nombre (p. ej. script.cpp.TimeoutMs)")}, {"value", prop("string", "Valor nuevo")},
                      {"reset", prop("boolean", "Volver al valor por defecto")}}, {"name"}});
        d.push_back({"cpp_compile", "Scripts de C++ (Assets/**/*.cpp, aislados en un proceso aparte): lanza la compilacion EN SEGUNDO PLANO y responde al momento "
                                    "con {status:'compiling', job}; el editor sigue funcionando. El resultado (errores archivo:linea, clases, fallos en Play) "
                                    "se pide con cpp_compile_status hasta status 'done'. Con 'create' crea un script nuevo desde la plantilla (y con 'entity' se lo pone).",
                     {{"create", prop("string", "Nombre de la clase de un script nuevo (Assets/Scripts/<Nombre>.h y .cpp)")}, {"entity", entity},
                      {"ask_name", prop("boolean", "Abrir la ventana del editor que pide el nombre")},
                      {"sync", prop("boolean", "Esperar al resultado (bloquea el editor; mas de 120 s acaba en 504). Por defecto false")}}, {}});
        d.push_back({"cpp_compile_status", "Estado de la compilacion de los scripts de C++: status 'compiling' (con elapsed en s), 'idle' o 'done' "
                                           "(con ok, errors, runtime_errors, classes, seconds y log de la ultima terminada, done_job). "
                                           "play_pending: Play espera a que termine.",
                     json::object(), {}});
        d.push_back({"cpp_intellisense", "IntelliSense de C++ (clangd) en el editor: abre el archivo en el editor de codigo (opcionalmente con otro texto, sin guardar), y devuelve el estado de clangd, los errores/avisos y las sugerencias e informacion en una posicion (linea y columna desde 1).",
                     {{"file", prop("string", "Archivo dentro de Assets (p. ej. Scripts/Jugador.cpp)")}, {"text", prop("string", "Texto a poner en la pestana (sin guardar)")},
                      {"line", prop("integer", "Linea (desde 1) para sugerencias e informacion")}, {"column", prop("integer", "Columna (desde 1)")},
                      {"wait", prop("number", "Segundos maximos de espera (20)")},
                      {"cursor", prop("integer", "Poner el cursor en este caracter (-1 = al final) y activar el campo")},
                      {"type", prop("string", "Teclear este texto en el campo (un caracter por frame, con las sugerencias de verdad)")},
                      {"format", prop("boolean", "Formatear con clang-format (el estilo de Configuracion del motor)")},
                      {"settings", prop("boolean", "Mostrar u ocultar la ventana Configuracion del motor")}}, {"file"}});
        d.push_back({"modeling_create", "Modelado poligonal (como ProBuilder): crea una malla editable con una forma. shape: cube, plane, cylinder, cone, sphere, icosphere, torus, pipe, prism, wedge (rampa), stairs, curved_stairs, arch, door (pared con hueco), room (interior), capsule. La base queda en y = 0 del objeto, centrada en X/Z.",
                     {{"shape", prop("string", "Forma")}, {"name", prop("string", "Nombre")}, {"position", vec3Prop("Posicion de la base en el mundo")},
                      {"size", vec3Prop("Ancho (X), alto (Y), fondo (Z) en metros")}, {"segments", prop("integer", "Lados (cilindros, esferas, arcos...)")},
                      {"rings", prop("integer", "Anillos (esfera, toro, capsula) o subdivisiones de la icoesfera")},
                      {"subdivisions", vec3Prop("Cortes por eje (cubo, plano, habitacion)")}, {"steps", prop("integer", "Peldanos (escaleras)")},
                      {"thickness", prop("number", "Grosor (tubo, arco, losa de escalera) o radio del tubo del toro")},
                      {"inner_radius", prop("number", "Radio interior (escalera curva)")}, {"angle", prop("number", "Grados (arco, escalera curva)")},
                      {"solid", prop("boolean", "Escaleras macizas hasta el suelo (por defecto si)")}, {"smooth", prop("boolean", "Lados suaves")},
                      {"door", prop("array", "Puerta: hueco [fraccion del ancho, fraccion del alto]")}, {"parent", entity},
                      {"color", vec3Prop("Color del hueco 0 (0..1)")}}, {"shape"}});
        d.push_back({"modeling_info", "Malla editable de una entidad: vertices, aristas y caras con su indice, centro, normal (en el objeto) y material. Usalo para elegir que caras/aristas editar con modeling_edit.",
                     {{"entity", entity}, {"max_faces", prop("integer", "Maximo de caras listadas (por defecto 300)")}, {"vertices", prop("boolean", "Listar tambien las posiciones de los vertices")}}, {"entity"}});
        d.push_back({"modeling_edit", "Opera sobre una malla editable. operation: extrude, inset, bevel, subdivide, connect, insert_loop, subdivide_edges, bridge, fill_holes, merge, delete, flip, triangulate, duplicate, detach, weld, collapse, split, move, rotate, scale, relax, noise, smooth (Catmull-Clark), mirror, conform, center_pivot, material, smoothing, uv, boolean, combine. Caras: indices o un selector 'all', 'up', 'down', 'front' (+Z), 'back', 'left', 'right' (por la normal). Aristas: [[a,b],...] o 'border'. Vertices: indices o 'all'.",
                     {{"entity", entity}, {"operation", prop("string", "La operacion")},
                      {"faces", prop("array", "Caras (indices) o un selector en texto")}, {"edges", prop("array", "Aristas [[a,b],...] o 'border'")},
                      {"vertices", prop("array", "Vertices (indices) o 'all'")},
                      {"amount", prop("number", "Distancia / cantidad (extruir, inset, bisel, soldar, relajar, ruido)")},
                      {"individual", prop("boolean", "Extruir/inset cara a cara")}, {"cuts", prop("integer", "Cortes o niveles")},
                      {"t", prop("number", "Donde corta insert_loop (0..1)")}, {"vector", vec3Prop("move: desplazamiento; rotate: grados XYZ; scale: factores")},
                      {"axis", prop("string", "Espejo: x, y o z")}, {"keep", prop("boolean", "Espejo: conservar el original y soldar la costura (por defecto si)")},
                      {"other", entity}, {"op", prop("string", "Booleana: union, subtract, intersect")},
                      {"material", prop("integer", "Hueco de material")}, {"color", vec3Prop("Color del hueco (material)")},
                      {"group", prop("integer", "Grupo de suavizado (0 = duro)")},
                      {"uv", prop("object", "UV: {mode: box|planar, fill: tile|fit|stretch, scale:[u,v], offset:[u,v], rotation, world_space}")},
                      {"bottom", prop("boolean", "center_pivot: a la base")}}, {"entity", "operation"}});
        d.push_back({"modeling_convert", "Convierte un objeto con Mesh Renderer (modelo importado o primitiva) en malla editable (suelda vertices y junta triangulos coplanares en quads).",
                     {{"entity", entity}, {"quad_angle", prop("number", "Grados para juntar triangulos en quads (0 = no juntar; por defecto 2)")}}, {"entity"}});
        d.push_back({"duplicate_entity", "Duplica una entidad con sus hijos.", {{"entity", entity}}, {"entity"}});
        d.push_back({"list_component_types", "Todos los tipos de componente del motor con sus campos y valores por defecto (para set_component).", json::object(), {}});
        d.push_back({"set_component", "Anade un componente (si no lo tiene) y cambia sus campos. Los campos que no se pasen no cambian. Ver list_component_types. Como en Unity, un BoxCollider/SphereCollider/CapsuleCollider nuevo nace con el AABB de la malla del objeto (o de sus hijos).",
                     {{"entity", entity}, {"component", prop("string", "Nombre del tipo, p. ej. Light, Rigidbody, BoxCollider, Script, Camera")}, {"values", prop("object", "Campos a cambiar")}}, {"entity", "component"}});
        d.push_back({"fit_collider", "Ajusta el BoxCollider/SphereCollider/CapsuleCollider de una entidad al AABB de su malla (o de las de sus hijos), como al anadirlo en Unity. Lo anade si no tiene ninguno (shape: box, sphere o capsule; box por defecto).",
                     {{"entity", entity}, {"shape", prop("string", "box, sphere o capsule (si hay que anadirlo)")}}, {"entity"}});
        d.push_back({"remove_component", "Quita un componente de una entidad.", {{"entity", entity}, {"component", prop("string", "Nombre del tipo")}}, {"entity", "component"}});
        d.push_back({"select", "Selecciona una entidad en el editor y encuadra en ella TU camara (la de screenshot), sin mover la vista del usuario.",
                     {{"entity", entity}, {"focus", prop("boolean", "Encuadrarla con tu camara (true por defecto)")},
                      {"focus_editor", prop("boolean", "Centrar tambien la vista del editor, la del usuario (solo si lo pide)")}}, {"entity"}});
        d.push_back({"inspect_asset", "Muestra un asset en el Inspector (material, Render Texture o los ajustes de importacion de un modelo: Scale Factor...), como elegirlo en el Proyecto.", {{"asset", prop("string", "Ruta, nombre o UUID")}}, {"asset"}});
        d.push_back({"set_gizmo", "Cambia el gizmo de la vista de escena: none, move, rotate o scale, si va en ejes locales, y si se ven los iconos y guias.",
                     {{"mode", prop("string", "none | move | rotate | scale")}, {"local", prop("boolean", "Ejes locales (false = mundo)")},
                      {"show_gizmos", prop("boolean", "Mostrar iconos, contornos y volumenes en la vista de escena (false = captura limpia)")}}, {"mode"}});
        d.push_back({"paint_prefabs", "Pinta prefabs con el pincel del editor (arboles, rocas... como el Foliage de Unreal) sobre el suelo alrededor de un punto, o los borra. Usa un grupo .crpaint o una lista de prefabs (misma probabilidad).",
                     {{"center", vec3Prop("Centro del pincel (se busca el suelo debajo)")}, {"radius", prop("number", "Radio en metros (5)")},
                      {"density", prop("number", "Objetos por 100 m2 (8)")}, {"spacing", prop("number", "Separacion minima en metros (1.5)")},
                      {"max_slope", prop("number", "Pendiente maxima en grados (40)")}, {"group", prop("string", "Grupo .crpaint de Assets")},
                      {"prefabs", prop("array", "Nombres, rutas o UUID de prefabs (si no hay grupo)")}, {"align", prop("number", "0 vertical .. 1 sigue el suelo")},
                      {"scale_min", prop("number", "Escala minima (0.9)")}, {"scale_max", prop("number", "Escala maxima (1.1)")},
                      {"erase", prop("boolean", "Borrar en vez de pintar")}}, {"center"}});
        d.push_back({"set_camera", "Coloca TU camara, la de screenshot, aparte de la vista del editor: el usuario puede seguir moviendose mientras trabajas. position y target son LOCALES al origen flotante (ver origin en editor_state); con absolute=true, absolutas.",
                     {{"position", vec3Prop("Posicion")}, {"target", vec3Prop("Punto al que mira")},
                      {"fov", prop("number", "Opcional: campo de vision vertical en grados")}, {"absolute", absoluteProp()},
                      {"editor", prop("boolean", "Mover tambien la vista del editor, la del usuario (solo si lo pide)")}}, {"position", "target"}});
        d.push_back({"set_weather", "Ambiente (como Enviro): cambia el clima con una transicion suave. Crea el componente Environment (con cielo fisico) si la escena no tiene. Climas: Clear, Cloudy, Overcast, Foggy, LightRain, Rain, Storm, LightSnow, Snow, Blizzard, Sandstorm (tambien en espanol).",
                     {{"weather", prop("string", "Clima (p. ej. Storm, Nieve)")}, {"seconds", prop("number", "Segundos de la transicion (0 = al instante, tambien la humedad y la nieve acumulada)")},
                      {"random", prop("boolean", "Clima al azar segun la estacion")}, {"snow_cover", prop("number", "Nieve acumulada 0..1 al instante")},
                      {"wetness", prop("number", "Humedad de las superficies 0..1 al instante")}, {"puddles", prop("number", "Charcos 0..1 al instante")},
                      {"density", prop("number", "Densidad de gotas y copos 0..3")}}, {}});
        d.push_back({"set_time", "Ambiente: hora, fecha, latitud, estacion y velocidad del tiempo (mueve el sol y la luna por su recorrido real).",
                     {{"hours", prop("number", "Hora del dia 0..24")}, {"day", prop("integer", "Dia 1..31")}, {"month", prop("integer", "Mes 1..12")},
                      {"latitude", prop("number", "Latitud en grados (-89..89)")}, {"day_length", prop("number", "Minutos reales por dia (0 = el tiempo no avanza)")},
                      {"season", prop("string", "Spring, Summer, Autumn, Winter o auto (por la fecha)")}}, {}});
        d.push_back({"set_wind", "Ambiente: viento global (nubes, hierba, arboles, lluvia y nieve).",
                     {{"direction", prop("number", "Grados (0 = hacia +X)")}, {"strength", prop("number", "Multiplica el viento del clima (0..4)")},
                      {"wander", prop("boolean", "La direccion cambia despacio")}}, {}});
        d.push_back({"lightning_strike", "Ambiente: lanza un rayo ahora (destello, trazo y trueno con el retraso de la distancia).",
                     {{"distance", prop("number", "Distancia en metros (sin ella, al azar)")}}, {}});
        d.push_back({"get_environment", "Ambiente: estado actual (clima, transicion, hora, fecha, estacion, temperatura, viento, lluvia, nieve, humedad, particulas dibujadas).", json::object(), {}});
        d.push_back({"list_assets", "Assets del proyecto (modelos, materiales, escenas, prefabs, cielos...) y archivos sueltos (scripts .cpp/.h, shaders .crshader, imagenes, audio).",
                     {{"folder", prop("string", "Subcarpeta de Assets (opcional)")}, {"type", prop("string", "Filtro: Model, Material, Scene, Prefab, Environment...")}}, {}});
        d.push_back({"read_file", "Lee un archivo de texto del proyecto (ruta relativa a Assets, p. ej. Scripts/Jugador.cpp).", {{"path", prop("string", "Ruta dentro de Assets")}}, {"path"}});
        d.push_back({"write_file", "Escribe (crea o reemplaza) un archivo de texto en Assets: scripts, shaders, materiales, datos. Se recarga en caliente.",
                     {{"path", prop("string", "Ruta dentro de Assets")}, {"content", prop("string", "Contenido completo")}}, {"path", "content"}});
        d.push_back({"delete_file", "Borra un archivo, asset o carpeta (con todo) de Assets: va a la Papelera de reciclaje y se cierran sus pestanas. Con 'ask' muestra la ventana de confirmar del editor. Si algo de fuera lo usa (escenas, prefabs, materiales, scripts... segun el grafo de dependencias) no se borra: devuelve el error con quien lo usa, salvo con 'force'.",
                     {{"path", prop("string", "Ruta dentro de Assets")}, {"ask", prop("boolean", "Preguntar en el editor en vez de borrar ya")},
                      {"force", prop("boolean", "Borrar aunque algo lo use (sus referencias se romperan)")}}, {"path"}});
        d.push_back({"create_script", "Crea un script de C++ (con la plantilla, Scripts/<name>.h y .cpp, o solo el .cpp con el codigo dado) y opcionalmente lo engancha a una entidad. Compilalo con cpp_compile.",
                     {{"name", prop("string", "Nombre de la clase (sera Scripts/<name>.cpp)")}, {"code", prop("string", "Codigo C++ completo del .cpp (con CRAMION_SCRIPT(<name>) al final)")}, {"attach_to", entity}}, {"name"}});
        d.push_back({"create_shader", "Crea un shader de superficie GLSL (.crshader) y lo compila. Devuelve los errores si los hay.",
                     {{"name", prop("string", "Nombre (sera Shaders/<name>.crshader)")}, {"code", prop("string", "Codigo del shader (ver help)")}}, {"name"}});
        d.push_back({"create_material", "Crea un material (.crmat): color, metalico, rugosidad, emision, texturas y opcionalmente un shader propio con sus valores.",
                     {{"name", prop("string", "Nombre (sera Materials/<name>.crmat)")}, {"color", prop("array", "Color RGBA lineal 0..1")},
                      {"metallic", prop("number", "0..1")}, {"roughness", prop("number", "0..1")}, {"emissive", vec3Prop("Color de emision")},
                      {"emissive_intensity", prop("number", "Intensidad de la emision")}, {"albedo_texture", prop("string", "Imagen de Assets para el color")},
                      {"normal_texture", prop("string", "Imagen de Assets para el normal map")},
                      {"from_image", prop("string", "Imagen de color de Assets: busca sus companeras por sufijo (_Normal, _Roughness, _AO, _Displacement, _Cavity, _Specular, _Gloss, _Bump) como un pack de Megascans")},
                      {"height_texture", prop("string", "Mapa de alturas / displacement (parallax)")}, {"height_scale", prop("number", "Profundidad del relieve en metros (0.03 por defecto)")},
                      {"relief", prop("string", "Uso del mapa de alturas: parallax (por defecto) o tessellation (la malla sube de verdad: silueta y sombras)")},
                      {"tessellation_density", prop("number", "Teselacion maxima por borde, 1..64 (16 por defecto)")},
                      {"parallax_shadows", prop("boolean", "Auto-sombra del relieve hacia el sol (true por defecto)")},
                      {"close_detail", prop("number", "Detalle de cerca: grano y relieve finos donde la textura se ve ampliada, 0 (nada) .. 1.875 (1 por defecto)")},
                      {"shading", prop("string", "Modelo de Disney: standard, clearcoat (barniz), cloth (tela), subsurface (piel/cera/hojas), anisotropic (metal cepillado), transmission (vidrio con refraccion; con transparent), hair (pelo en hair cards)")},
                      {"specular_tint", prop("number", "0..1: el brillo toma el tono del color")},
                      {"clearcoat", prop("number", "0..1 barniz")}, {"clearcoat_roughness", prop("number", "0..1 rugosidad del barniz")},
                      {"sheen", prop("number", "0..1 brillo de tela")}, {"sheen_tint", prop("number", "0..1 tono del sheen")},
                      {"subsurface", prop("number", "0..1")}, {"translucency", prop("number", "0..1 luz a contraluz")},
                      {"subsurface_thickness", prop("number", "Grosor en metros (0.01..0.3)")},
                      {"anisotropy", prop("number", "0..1")}, {"anisotropy_rotation", prop("number", "Grados 0..180")},
                      {"ior", prop("number", "Indice de refraccion 1..2.5 (transmission)")},
                      {"transmission_thickness", prop("number", "Grosor del vidrio en metros 0..0.2")},
                      {"hair_shift", prop("number", "Pelo: desplazamiento de los brillos 0..1")},
                      {"hair_secondary", prop("number", "Pelo: brillo secundario 0..1")},
                      {"roughness_texture", prop("string", "Mapa de rugosidad")}, {"occlusion_texture", prop("string", "Mapa de oclusion (AO)")},
                      {"cavity_texture", prop("string", "Mapa de cavidad")}, {"specular_texture", prop("string", "Mapa specular")}, {"gloss_texture", prop("string", "Mapa de brillo (gloss)")},
                      {"transparent", prop("boolean", "Modo transparente (vidrio)")},
                      {"shader", prop("string", "Ruta del .crshader en Assets")}, {"shader_values", prop("object", "{propiedad: numero o [x,y,z]}")},
                      {"tiling", prop("array", "Repeticion UV [x, y]")}}, {"name"}});
        d.push_back({"assign_material", "Asigna un material a una entidad (y sus hijos si no tiene malla).",
                     {{"entity", entity}, {"material", prop("string", "Ruta, nombre o UUID del .crmat")}, {"slot", prop("integer", "Hueco de material (-1 = todos)")}}, {"entity", "material"}});
        d.push_back({"extract_clips", "Extrae las animaciones de un modelo importado a clips .cranim (los que usan los estados del Animator), como Proyecto > clic derecho > Animaciones > Extraer. Con 'name' el clip se llama asi (si hay varios, name_1, name_2...); sin el, como la animacion.",
                     {{"model", prop("string", "Ruta, nombre o UUID del modelo")}, {"folder", prop("string", "Carpeta dentro de Assets (por defecto la del modelo)")},
                      {"name", prop("string", "Nombre del archivo (opcional)")}}, {"model"}});
        d.push_back({"create_model_materials", "Crea los materiales (.crmat) de uno o varios modelos con todas sus texturas (las que traen y las que se encuentran en el proyecto por nombre: normal, rugosidad, AO, metal/suavidad...) y los guarda como los materiales del modelo (las instancias nuevas ya salen con ellos), como Proyecto > clic derecho > Crear materiales y asignarlos. 'models': lista de rutas/nombres/UUID, o 'folder': todos los modelos de esa carpeta de Assets (y debajo).",
                     {{"models", prop("array", "Modelos (ruta, nombre o UUID)")}, {"folder", prop("string", "Carpeta dentro de Assets")}}, {}});
        d.push_back({"reimport_model", "Reimporta un modelo desde su archivo original combinando sus piezas por material (una palmera con cada hoja suelta pasa a tronco + hojas) y rehace sus instancias en la escena. En segundo plano: mira get_console.",
                     {{"asset", prop("string", "Ruta, nombre o UUID del modelo")}}, {"asset"}});
        d.push_back({"graphics_settings", "Lee o cambia la configuracion grafica: pipeline de dibujo (realista o PSX), presupuesto adaptativo (adaptive, target_fps) y resolucion del mapa de sombras (0 = segun el hardware). Devuelve el estado del presupuesto.",
                     {{"pipeline", prop("string", "Pipeline de dibujo: realistic o psx (el aspecto de una consola de 1994 sobre la misma escena). Se cambia en marcha")},
                      {"psx", prop("object", "Mandos del pipeline PSX, de todo el proyecto: {lines, color_bits, dither; triangles (maximo por modelo, 0 = todos), vertex_snap y fixed_point (temblor en pantalla, px, y en el espacio, m), depth_sort (sin Z-buffer: m de cada hueco de orden, 0 = con el), draw_distance; texture_size, affine, texture_mips; vertex_lighting, flat_shading, lights, shadows, ambient; fog, fog_start, fog_end, fog_sky_color, fog_color (\"#RRGGBB\"); crt, crt_curve, crt_scanlines, crt_phosphor, crt_bleed}. Lo de cada escena (color, ruido, VHS, fundidos, niebla propia) son los campos psx_* del componente PostProcessing (set_component)")},
                      {"adaptive", prop("boolean", "Optimizacion adaptativa")}, {"target_fps", prop("number", "FPS objetivo")},
                      {"upscaler", prop("string", "Escalador: off, taa, fsr1, fsr3 (AMD FSR 3.1, INESTABLE) o dlss (NVIDIA DLSS 4, INESTABLE)")},
                      {"resolution", prop("string", "Resolucion interna: native (DLAA/Native AA), quality, balanced, performance, ultra_performance")},
                      {"sharpness", prop("number", "Nitidez RCAS tras el escalado (0..1)")},
                      {"shadow_resolution", prop("number", "Resolucion por cascada (0 = auto)")},
                      {"shadow_distance", prop("number", "Metros de las cascadas del sol (40-1000; 0 = la de la luz de la escena, csm_distance, o segun el PC)")},
                      {"far_shadows", prop("boolean", "Sombras lejanas: mas alla de las cascadas")},
                      {"virtual_geometry", prop("boolean", "Geometria virtualizada: en las mallas grandes cada trozo elige su detalle (necesita mesh shaders)")},
                      {"virtual_pixel_error", prop("number", "Geometria virtualizada: pixeles que puede desviarse la malla (0.25..8; 1 = no se nota)")},
                      {"texture_max_size", prop("number", "Lado maximo de las texturas (0 = auto)")},
                      {"texture_filtering", prop("number", "Filtrado anisotropico de las texturas: 0 = auto (segun el PC), 1 = apagado, 2, 4, 8 o 16")},
                      {"texture_lod_bias", prop("number", "Sesgo de los mipmaps (-1..2): negativo = mas nitidas, positivo = mas suaves")},
                      {"texture_detail", prop("number", "Detalle de cerca de las texturas ampliadas (0..2; 1 = normal, 0 = apagado)")},
                      {"path_tracing", prop("boolean", "Path tracing en la vista Escena (necesita trazado de rayos)")},
                      {"path_tracing_bounces", prop("number", "Rebotes del path tracing (1-16)")},
                      {"path_tracing_samples", prop("number", "Muestras maximas por pixel del path tracing")},
                      {"path_tracing_realtime", prop("boolean", "Path tracing en tiempo real, para jugar (GPU RTX con DLSS Ray Reconstruction)")},
                      {"path_tracing_realtime_bounces", prop("number", "Rebotes del path tracing en tiempo real (1-8)")},
                      {"path_tracing_realtime_samples", prop("number", "Caminos por pixel del path tracing en tiempo real (1-4)")},
                      {"path_tracing_sun_angle", prop("number", "Diametro del sol en el path tracing, en grados (0.53 el real)")}}, {}});
        d.push_back({"performance_stats", "Rendimiento del ultimo frame: FPS, ms de CPU y GPU, tiempo de GPU por pase, actores, triangulos, lotes y llamadas de sombras.",
                     json::object(), {}});
        d.push_back({"profiler", "Insights (perfilador de CPU): percentiles del frame (p50/p95/p99, tirones), las zonas que mas cuestan (media, propio, p95, max, llamadas) y los contadores (animaciones evaluadas/saltadas por LOD, voces de audio, scripts...). action=capture guarda un .crtrace (Perfetto/chrome://tracing).",
                     {{"action", prop("string", "stats (por defecto) o capture")},
                      {"frames", prop("integer", "Frames que se miran o se capturan (120 / 600)")},
                      {"top", prop("integer", "Cuantas zonas devolver (20)")}}, {}});
        d.push_back({"import_file", "Importa un archivo del disco al proyecto (modelo .fbx/.obj/.gltf/.glb, cielo .hdr).",
                     {{"path", prop("string", "Ruta absoluta del archivo")}, {"folder", prop("string", "Subcarpeta de Assets (por defecto Models)")}}, {"path"}});
        d.push_back({"ground_height", "Altura del suelo (terreno o lo que haya) en un punto x, z del mundo: para colocar camaras u objetos encima. x, z e y son LOCALES al origen flotante (absoluta = origen + local); con absolute=true x, z se dan absolutas y la respuesta trae tambien y_absolute. La respuesta incluye el origen.",
                     {{"x", prop("number", "X del mundo (local salvo absolute=true)")}, {"z", prop("number", "Z del mundo (local salvo absolute=true)")},
                      {"absolute", absoluteProp()}}, {"x", "z"}});
        d.push_back({"fluid_create", "Crea liquidos de particulas (Añadir > Efectos > Liquidos): faucet (grifo de agua), block (bloque de agua que cae), honey (chorro de miel), lava (chorro de lava), world (Mundo de liquidos: dominio y ajustes), drain (desague) o tank (tanque de demostracion con un cubo que flota). Crea un FluidWorld si no hay (con 'Simular en el editor').",
                     {{"kind", prop("string", "faucet, block, honey, lava, world, drain o tank")}, {"position", vec3Prop("Donde (sin: delante de la camara)")},
                      {"fluid", prop("string", "Tipo del emisor: water, oil, honey, lava, mud, blood, acid, custom")},
                      {"emitter_fields", prop("object", "Campos del FluidEmitter {\"speed\": 3, \"nozzle_radius\": 0.1, \"shape\": \"Caja (se llena)\", ...}")},
                      {"world_fields", prop("object", "Campos del FluidWorld {\"size\": [6,5,6], \"particle_radius\": 0.04, \"solid_walls\": true, ...}")}}, {}});
        d.push_back({"fluid_spawn", "Crea una bola de liquido (particulas) en un punto. Sin FluidWorld usa el dominio por defecto (8x6x8 m).",
                     {{"position", vec3Prop("Centro (mundo)")}, {"count", prop("integer", "Particulas (1000)")},
                      {"fluid", prop("string", "water, oil, honey, lava, mud, blood, acid, custom")}, {"velocity", vec3Prop("Velocidad inicial m/s")},
                      {"radius", prop("number", "Radio de la bola (0 = el justo)")}, {"lifetime", prop("number", "Segundos de vida (0 = siempre)")}}, {"position"}});
        d.push_back({"fluid_state", "Estado de los liquidos: particulas (total y por tipo), capacidad, pasos, colliders, emisores, cuerpos que flotan, memoria. Con 'position': densidad, velocidad y altura de la superficie ahi.",
                     {{"position", vec3Prop("Punto a consultar (opcional)")}, {"radius", prop("number", "Radio de la consulta")}}, {}});
        d.push_back({"fluid_clear", "Borra todas las particulas de liquido (los emisores de caja/esfera vuelven a llenarse).", json::object(), {}});
        d.push_back({"fire_create", "Crea una zona de fuego (componente Fire: incendio que se propaga con llamas y humo volumetricos, suelo quemado y luces). Sin position: delante de la camara sobre el suelo. Se simula en el editor; 'fields' ajusta el componente (size, cell_size, spread, limit_to_zone, spread_speed, burn_time, flame_height, smoke_amount, smoke_height, wind_speed, wind_direction, sky_wind...).",
                     {{"position", vec3Prop("Centro de la zona (y = suelo)")}, {"on_ground", prop("boolean", "Posarla en el terreno (true)")},
                      {"size", prop("number", "Lado de la zona en m (120)")}, {"ignite", prop("boolean", "Encender ya en el centro (true)")},
                      {"fields", prop("object", "Campos del componente Fire {\"spread_speed\": 1.0, ...}")}}, {}});
        d.push_back({"fire_ignite", "Enciende fuego en un circulo (mundo) dentro de las zonas de fuego que lo tocan. En el editor activa 'Simular en el editor' de esas zonas.",
                     {{"position", vec3Prop("Centro (mundo)")}, {"radius", prop("number", "Radio en m (2)")}}, {"position"}});
        d.push_back({"fire_extinguish", "Apaga el fuego en un circulo (mundo) o todo con all=true. reset=true ademas borra lo quemado (vuelve a empezar).",
                     {{"position", vec3Prop("Centro (mundo)")}, {"radius", prop("number", "Radio en m (10)")},
                      {"all", prop("boolean", "Todas las zonas")}, {"reset", prop("boolean", "Reiniciar las zonas (nada quemado)")}}, {}});
        d.push_back({"fire_volume_create", "Crea un fuego o humo volumetrico simulado en la GPU (componente FireVolume): hoguera, antorcha, chimenea, humo de chimenea, humo negro, coche ardiendo o explosion. La llama alumbra y parpadea, el humo da sombra, el viento lo tumba y rodea los objetos con Collider. Sin position: delante de la camara. 'fields' ajusta el componente (flame_height, smoke, smoke_color, flame_color, wind_speed, duration, loop...). Con 'entity' se le pone a un objeto que ya existe (una antorcha en la mano, un coche).",
                     {{"preset", prop("string", "Hoguera, Antorcha, Chimenea, Humo de chimenea, Humo negro, Coche ardiendo o Explosion")},
                      {"position", vec3Prop("Base del fuego (la explosion, su centro)")}, {"on_ground", prop("boolean", "Posarlo en el terreno (true)")},
                      {"scale", prop("number", "Agranda el fuego entero (1)")}, {"entity", prop("string", "Objeto al que ponerselo (nombre o uuid)")},
                      {"fields", prop("object", "Campos del componente FireVolume")}}, {"preset"}});
        d.push_back({"fire_volume_control", "Enciende, apaga o reinicia un fuego simulado (FireVolume).",
                     {{"entity", prop("string", "Nombre o uuid")}, {"action", prop("string", "play, stop, clear (sin dejar humo) o restart")}}, {"entity", "action"}});
        d.push_back({"fire_state", "Estado de los fuegos. zones: por incendio, celdas en llamas, con brasas, quemadas, area en llamas, fraccion quemada, viento y segundos simulados. volumes: hogueras, humos y explosiones (encendido, segundos, luz que dan). gpu: celdas, memoria y cuantos se simulan. Con position, calor y quemado en ese punto.",
                     {{"position", vec3Prop("Punto a consultar (opcional)")}}, {}});
        d.push_back({"generate_house", "Crea una casa procedural realista con interior amueblado (Ventana > Generador de casas y pueblos): 14 materiales PBR compartidos con relieve, MeshCollider, la puerta aparte (hijo 'Puerta', gira en Y, BoxCollider ajustado a su malla), luz en el hogar y el terreno aplanado bajo su caja (componente TerrainFlatten). Con 'village' crea una aldea/pueblo de N casas en el terreno (reemplaza 'Aldea').",
                     {{"style", prop("string", "log (troncos), timber (tablas), stone (piedra), farm (casa de campo), halftimbered (entramado medieval, 2-3 plantas) o thatched (cabana de paja)")},
                      {"use", prop("string", "home, tavern (taberna), smithy (herreria) o shop (tienda): cambia el interior")},
                      {"seed", prop("integer", "Semilla: otras medidas y ventanas")}, {"width", prop("number", "Ancho en m")},
                      {"depth", prop("number", "Fondo en m")}, {"floors", prop("integer", "1 a 3")}, {"wall_height", prop("number", "Altura por planta")},
                      {"roof_pitch", prop("number", "Grados")}, {"roof_overhang", prop("number", "Alero en m")}, {"windows", prop("integer", "Ventanas delante (-1 auto)")},
                      {"porch", prop("boolean", "Porche")}, {"chimney", prop("boolean", "Chimenea")}, {"shutters", prop("boolean", "Contraventanas")},
                      {"interior", prop("boolean", "Interior amueblado (true)")}, {"jetty", prop("number", "Entramado: vuelo de la planta alta en m")},
                      {"position", vec3Prop("Donde (la puerta mira a +Z)")}, {"on_ground", prop("boolean", "Posarla en el terreno (true)")},
                      {"flatten", prop("boolean", "Aplanar el terreno bajo su caja (true)")},
                      {"yaw", prop("number", "Giro en grados")}, {"village", prop("integer", "Aldea de N casas en el terreno")}}, {}});
        d.push_back({"generate_settlement", "Genera un pueblo o ciudad medieval completo sobre el terreno: calles que siguen el terreno (allanadas y pintadas), plaza con pozo y mercado, casas con interior mirando a la calle, iglesia con campanario, taberna, herrerias, tiendas, graneros, campos con vallas, molino y objetos; las ciudades llevan murallas con torres, puertas donde entran los caminos y torre del homenaje. Cada edificio aplana el terreno bajo su caja (TerrainFlatten). Reemplaza el anterior del mismo tipo.",
                     {{"type", prop("string", "hamlet (aldea), village (pueblo) o town (ciudad amurallada)")}, {"seed", prop("integer", "Semilla")},
                      {"houses", prop("integer", "Casas (0 = segun el tipo: 10, 28, 75)")}, {"radius", prop("number", "Radio en m (0 = segun el tipo)")},
                      {"main_roads", prop("integer", "Calles principales (0 = segun el tipo)")}, {"walls", prop("boolean", "Murallas (ciudad)")},
                      {"fields", prop("boolean", "Campos y graneros")}, {"market", prop("boolean", "Puestos de mercado")}, {"church", prop("boolean", "Iglesia")},
                      {"props", prop("boolean", "Objetos (barriles, carros, pacas...)")}, {"interiors", prop("boolean", "Interiores amueblados (true)")},
                      {"lights", prop("boolean", "Luz en cada hogar (true)")}, {"max_slope", prop("number", "Diferencia de altura maxima bajo un edificio (4 m)")},
                      {"position", vec3Prop("Centro (sin el: busca el sitio mas llano y seco del terreno)")},
                      {"search", prop("number", "Radio de busqueda del mejor sitio alrededor de position (0 = justo alli)")}}, {}});
        d.push_back({"generate_building", "Crea un edificio u objeto medieval suelto: church (iglesia con campanario e interior), barn (granero), well (pozo), stall (puesto de mercado), keep (torre del homenaje con salon), gatehouse (puerta de muralla), windmill (molino, aspas que giran en Play), barrels, crates, cart, hay, woodpile o bench. Los edificios aplanan el terreno bajo su caja.",
                     {{"type", prop("string", "church, barn, well, stall, keep, gatehouse, windmill, barrels, crates, cart, hay, woodpile o bench")},
                      {"seed", prop("integer", "Semilla")}, {"scale", prop("number", "Tamano (iglesia/torre: 1)")}, {"interior", prop("boolean", "Interior (true)")},
                      {"position", vec3Prop("Donde (la entrada mira a +Z)")}, {"yaw", prop("number", "Giro en grados")},
                      {"flatten", prop("boolean", "Aplanar el terreno bajo su caja (true salvo objetos)")}}, {}});
        d.push_back({"flatten_terrain", "Aplana el terreno bajo el AABB de un objeto (componente TerrainFlatten: plano a la altura de su origen, o de la base de la malla, con talud suave y tierra pintada debajo). En el editor se rehace solo al moverlo y el sitio de antes vuelve a como estaba.",
                     {{"entity", entity}, {"margin", prop("number", "Metros alrededor del AABB (0.4)")}, {"blend", prop("number", "Metros de talud (4)")},
                      {"ground_offset", prop("number", "Altura del suelo respecto al origen (0)")},
                      {"mesh_bottom", prop("boolean", "Suelo en la base de la malla (objetos con el origen en el centro)")},
                      {"paint_layer", prop("integer", "-2 = la capa Tierra, -1 = no pintar, 0..7")}}, {"entity"}});
        d.push_back({"generate_terrain", "Genera un mundo completo (como Ventana > Generador de terreno): relieve con erosion, rios, lagos, oceano, capas con texturas y arboles. Reemplaza el grupo 'Mundo generado'. Tarda unos segundos.",
                     {{"shape", prop("string", "island, archipelago, continent, mountains o canyons")}, {"seed", prop("integer", "Semilla")},
                      {"size", prop("number", "Metros por lado (2048)")}, {"height", prop("number", "Altura maxima en metros (420)")}, {"houses", prop("integer", "Casas de la aldea (8; 0 = sin aldea)")},
                      {"resolution", prop("integer", "Vertices por lado: 257, 513, 1025, 2049")}, {"sea_level", prop("number", "0..1 de la altura bajo el mar")},
                      {"mountains", prop("number", "0..1")}, {"ridges", prop("number", "0..1")}, {"hills", prop("number", "0..1")},
                      {"warp", prop("number", "0..1")}, {"plateaus", prop("number", "0..1")}, {"feature_scale", prop("number", "Escala de las formas (1)")},
                      {"erosion", prop("number", "0..2 lluvia")}, {"erosion_strength", prop("number", "0..1")}, {"thermal", prop("number", "0..1")},
                      {"ocean", prop("boolean", "Mar alrededor")}, {"rivers", prop("integer", "Rios principales")}, {"lakes", prop("boolean", "Lagos")},
                      {"beach_width", prop("number", "Metros de playa")}, {"snow_line", prop("number", "0..1 altura de la nieve")},
                      {"textures", prop("boolean", "Fotos del suelo en las capas (true)")},
                      {"ground", prop("string", "Juego de suelos: templado, mediterraneo, montana, volcanico, desierto o costa")},
                      {"trees", prop("boolean", "Arboles (true)")}, {"tree_density", prop("number", "Arboles por hectarea (120)")},
                      {"tree_mix", prop("string", "Mezcla de arboles: mixto (pino, roble, abedul), montana, mediterraneo, ribera, huerta, costa o seco")},
                      {"grass", prop("boolean", "Hierba en la GPU (true)")}, {"grass_density", prop("number", "Briznas por m2 (500)")},
                      {"plants", prop("string", "Mezcla de plantas y arbustos: todas, ninguna, pradera, bosque, matorral mediterraneo, ribera, montana o seco (sin decirla, la de fabrica)")},
                      {"plants_amount", prop("number", "Cantidad de todas las plantas (1)")},
                      {"species", prop("object", "Especies una a una, encima de la mezcla, como en terrain_plants: {\"zarza\": false, \"boj\": 1.5}")}}, {}});
        d.push_back({"terrain_plants", "Las plantas, arbustos y maleza de un terreno (componente Grass), especie a especie. Sin preset, amount ni species devuelve la lista: clave, nombre, grupo y si esta encendida, con su cantidad y su tamano. Con ellos las cambia sin rehacer el terreno, y devuelve como quedan.",
                     {{"entity", prop("string", "El terreno (por defecto, el elegido o el del mundo generado)")},
                      {"preset", prop("string", "Prepara un paisaje entero: todas, ninguna, pradera, bosque, matorral mediterraneo, ribera, montana, seco o nuevo (la de un terreno nuevo)")},
                      {"species", prop("object", "Las que cambian, por su clave o su nombre; las demas se quedan como estan. true o false la enciende o la apaga, un numero es su cantidad (1 = lo normal, 0 = apagada) y {\"on\": true, \"amount\": 1.2, \"size\": 0.8} todo a la vez. Tambien una lista de nombres para encenderlas")},
                      {"amount", prop("number", "Cantidad de todas a la vez (1)")},
                      {"groves", prop("number", "Arbustos en corros: 1 = en manchas de 10 a 40 m con claros limpios, 0 = repartidos por igual (0.9)")}}, {}});
        d.push_back({"create_model", "Crea un modelo 3D a partir de texto OBJ (y opcionalmente MTL) y lo importa como asset.",
                     {{"name", prop("string", "Nombre del modelo")}, {"obj", prop("string", "Contenido del .obj (v, vt, vn, f...)")}, {"mtl", prop("string", "Contenido del .mtl (opcional)")}}, {"name", "obj"}});
        d.push_back({"instantiate", "Pone en la escena un modelo, prefab o cielo del proyecto.",
                     {{"asset", prop("string", "Ruta, nombre o UUID del asset")}, {"position", vec3Prop("Posicion")}, {"parent", entity}, {"name", prop("string", "Nombre de la instancia")}}, {"asset"}});
        d.push_back({"create_prefab", "Guarda una entidad (con sus hijos) como prefab (.crprefab).", {{"entity", entity}, {"folder", prop("string", "Subcarpeta de Assets (por defecto Prefabs)")}}, {"entity"}});
        // --- Prefabs anidados y variantes (EditorPrefabs.cpp) ---
        d.push_back({"prefab_create_variant", "Crea una variante de un prefab (hereda todo y guarda solo sus diferencias). Con entity (una instancia) la instancia pasa a la variante con sus cambios propios como diferencias.",
                     {{"prefab", prop("string", "Prefab base (nombre, ruta o UUID)")}, {"entity", prop("string", "O una instancia de la escena")}, {"name", prop("string", "Nombre del .crprefab nuevo (por defecto '<base> Variante')")}}, {}});
        d.push_back({"prefab_set_base", "Cambia la base de una variante: da lo mismo que antes; lo que coincide con la nueva base se hereda y lo demas queda como diferencias. Rechaza ciclos.",
                     {{"prefab", prop("string", "La variante")}, {"base", prop("string", "La nueva base")}}, {"prefab", "base"}});
        d.push_back({"prefab_detach_variant", "La variante pasa a ser un prefab normal con lo que tenia (los cambios de la base ya no le llegan).", {{"prefab", prop("string", "La variante")}}, {"prefab"}});
        d.push_back({"prefab_nest", "Anida un prefab dentro de otro como enlace (sus cambios llegan a todos los que lo usan) bajo una de sus entidades. Rechaza ciclos.",
                     {{"prefab", prop("string", "El prefab que lo contiene")}, {"child", prop("string", "El prefab que se anida")}, {"parent", prop("string", "Entidad del prefab (nombre o id); por defecto la raiz")}}, {"prefab", "child"}});
        d.push_back({"prefab_unlink_nested", "El prefab anidado al que pertenece la entidad pasa a ser parte propia del prefab (mismos ids).",
                     {{"prefab", prop("string", "El prefab que lo contiene")}, {"entity", prop("string", "Una entidad del anidado (nombre o id en el prefab)")}}, {"prefab", "entity"}});
        d.push_back({"prefab_overrides", "Cambios propios de una instancia de prefab (o, en la pestana del prefab, sus diferencias en vivo con la base y los anidados): key, kind (field, info, added_component, removed_component, removed_entity) y descripcion.",
                     {{"entity", entity}}, {"entity"}});
        d.push_back({"prefab_override", "Revierte o aplica UN cambio propio por su clave (de prefab_overrides): campos, componentes anadidos o quitados y entidades borradas.",
                     {{"entity", entity}, {"key", prop("string", "Clave del cambio")}, {"action", prop("string", "revert, apply (al prefab) o apply_base (a la base o al anidado)")}}, {"entity", "key", "action"}});
        d.push_back({"prefab_apply", "Aplica la instancia entera a su prefab (todas las demas instancias se actualizan).", {{"entity", entity}}, {"entity"}});
        d.push_back({"prefab_revert", "Revierte la instancia entera: olvida sus cambios propios.", {{"entity", entity}}, {"entity"}});
        d.push_back({"list_scenes", "Escenas del proyecto.", json::object(), {}});
        d.push_back({"new_scene", "Escena nueva (camara, luz y cielo).", {{"force", prop("boolean", "Descartar cambios sin guardar")}}, {}});
        d.push_back({"open_scene", "Abre una escena.", {{"scene", prop("string", "Ruta o nombre de la escena")}, {"force", prop("boolean", "Descartar cambios sin guardar")}}, {"scene"}});
        d.push_back({"export_datapack", "Exporta escenas con TODO lo que usan (modelos, materiales, texturas, prefabs, scripts, sonidos) a un .datapack, sin ejecutable (como un AssetBundle de Unity). El juego lo carga con DataPack.load / DataPack.loadScene.",
                     {{"file", prop("string", "Archivo .datapack de destino (ruta absoluta)")},
                      {"scenes", prop("array", "Escenas y/o prefabs (nombre, ruta o UUID); por defecto la escena abierta")},
                      {"entity", prop("string", "Objeto de la escena a empaquetar (se usa/crea su prefab en Assets/Prefabs)")},
                      {"name", prop("string", "Nombre del paquete (por defecto el de la primera escena)")},
                      {"async", prop("boolean", "true: exporta en segundo plano con la ventana de progreso del editor (el resultado sale en la Consola)")}}, {"file"}});
        d.push_back({"save_scene", "Guarda la escena (en su archivo o en el que se indique).", {{"path", prop("string", "Ruta dentro de Assets (opcional, p. ej. Scenes/Nivel1.crscene)")}}, {}});
        d.push_back({"play", "Entra en modo Play (el juego corre en el editor). No espera: si hay scripts de C++ por compilar responde "
                             "mode 'starting' y Play entra solo al terminar (mira get_editor_state.mode o cpp_compile_status). stop lo cancela.",
                     json::object(), {}});
        d.push_back({"export_game", "Exporta el juego con la configuracion de compilacion activa (en segundo plano: ver export_status). "
                                    "Con platform android sale un APK/AAB; install lo instala y abre en el dispositivo por adb.",
                     {{"folder", prop("string", "Carpeta de destino (fuera del proyecto)")},
                      {"platform", prop("string", "windows o android (cambia la de la configuracion activa)")},
                      {"install", prop("boolean", "Android: instalar y abrir en el dispositivo; Windows: ejecutar al terminar")},
                      {"device", prop("string", "Android: serie del dispositivo de adb (por defecto el primero)")}},
                     {"folder"}});
        d.push_back({"export_status", "Progreso de la exportacion en curso o el resultado de la ultima.", json::object(), {}});
        d.push_back({"stop", "Sale del modo Play (la escena vuelve a como estaba).", json::object(), {}});
        d.push_back({"pause", "Pausa o reanuda el modo Play.", json::object(), {}});
        d.push_back({"run_console", "Ejecuta una linea de la consola de la API (en Play, dentro del juego; fuera, sobre la escena del editor): llamadas y asignaciones como Scene.find('Jugador').position = Vec3(0, 2, 0) o return Prefs.getInt('record'). Devuelve el resultado.",
                     {{"code", prop("string", "Llamadas a la API separadas por ';' (return para obtener un valor)")}}, {"code"}});
        d.push_back({"get_console", "Ultimas lineas de la consola del editor (logs, avisos, errores de scripts y shaders).",
                     {{"lines", prop("integer", "Cuantas (por defecto 60)")}, {"level", prop("string", "all, warnings o errors")}}, {}});
        d.push_back({"screenshot", "Captura PNG para ver el resultado. Por defecto dibuja la escena desde TU camara (set_camera, select), aparte de la vista del editor: no mueve la del usuario. source: camera (la tuya), editor (lo que ve la vista Escena), game (la Camera del juego: en Play, lo que ve el jugador) o window (la ventana entera con los paneles; sin proyecto, siempre esta). Con 'path' la guarda en ese archivo y no devuelve la imagen (para grabar frames).",
                     {{"source", prop("string", "camera (por defecto), editor, game o window")},
                      {"position", vec3Prop("Opcional: antes, mueve tu camara aqui (local al origen flotante salvo absolute=true)")},
                      {"target", vec3Prop("Opcional: antes, tu camara mira a este punto")}, {"absolute", absoluteProp()},
                      {"fov", prop("number", "Opcional: campo de vision vertical de tu camara, en grados")},
                      {"width", prop("integer", "Ancho de la imagen (1280; no con window)")},
                      {"height", prop("integer", "Alto de la imagen (720; no con window)")},
                      {"path", prop("string", "Opcional: ruta absoluta del PNG")}}, {}});
        d.push_back({"cinema", "Modo cine para grabar trailers: la ventana pasa a ser SOLO la imagen de la escena (sin paneles ni gizmos) del tamano pedido, calidad maxima (sin presupuesto adaptativo) y el tiempo del motor (viento, agua, nubes, fisica) se para: solo avanza 1/fps por cada paso de cinema_step.",
                     {{"enabled", prop("boolean", "Activar o salir")}, {"width", prop("integer", "Ancho (1920)")}, {"height", prop("integer", "Alto (1080)")}, {"fps", prop("number", "Frames por segundo del video (30)")}}, {"enabled"}});
        d.push_back({"cinema_step", "En modo cine: coloca la camara (opcional) y avanza el tiempo 'frames' pasos. Devuelve el contador de frames; espera con cinema_state a que pase de ese valor + 3 antes de capturar.",
                     {{"position", vec3Prop("Posicion de la camara")}, {"target", vec3Prop("Punto al que mira")}, {"frames", prop("integer", "Pasos de tiempo (1)")}}, {}});
        d.push_back({"cinema_state", "Estado del modo cine: frames dibujados, pasos pendientes y tamano de la ventana.", json::object(), {}});
        // Maquinas de estados de IA (.crfsm, EditorStateMachine.cpp).
        {
            const json machine = prop("string", "La maquina: ruta dentro de Assets (IA/Enemigo.crfsm), nombre o UUID");
            d.push_back({"create_state_machine", "Crea (o reemplaza, conservando su UUID) una maquina de estados de IA (.crfsm) como los State Graphs de Bolt. 'machine' es el JSON del .crfsm: {variables:[{name,type(bool|int|float|string|entity|vec3),value}], states:[{name, send_update (bool: manda OnStateUpdate cada frame), position:[x,y], color:[r,g,b]}], entry:'Estado', transitions:[{from:'Estado'|'any', to:'Estado', priority, conditions:[{type:'variable', variable, compare(==,!=,>,<,>=,<=,true,false), value (o '$otraVariable')}, {type:'trigger', trigger}, {type:'timer', seconds}, {type:'expression', expression ('vida < 30 and not alerta')}]}]}. La logica de los estados va en un script de C++ del objeto: onMessage recibe 'OnStateEnter' {machine, state, from}, 'OnStateExit' {machine, state, to} y 'OnStateUpdate' {machine, state, dt, time}; desde el script, entity.getStateMachine() con sm.get/set, sm.go('Estado') y sm.trigger('t'). Sin 'machine' crea una vacia; example=true crea el enemigo de ejemplo (Patrullar/Perseguir/Atacar/Huir/Volver).",
                         {{"name", prop("string", "Nombre del archivo (sin extension)")}, {"folder", prop("string", "Carpeta dentro de Assets (por defecto IA)")},
                          {"machine", prop("object", "JSON del .crfsm (ver descripcion)")}, {"example", prop("boolean", "Crear el enemigo de ejemplo")},
                          {"attach_to", entity}, {"open", prop("boolean", "Abrirla en la ventana Maquina de estados")}}, {"name"}});
            d.push_back({"get_state_machine", "Lee una maquina de estados: su JSON completo (variables, estados, transiciones) y los problemas que tenga.",
                         {{"machine", machine}}, {"machine"}});
            d.push_back({"update_state_machine", "Cambia una maquina de estados: 'data' la reemplaza entera (mismo formato que create_state_machine), 'send_update' dice que estados mandan OnStateUpdate {\"Patrullar\": true} y 'entry' cambia el estado de entrada. En Play se recarga en caliente.",
                         {{"machine", machine}, {"data", prop("object", "JSON completo del .crfsm")}, {"send_update", prop("object", "{estado: true/false}")},
                          {"entry", prop("string", "Estado de entrada")}}, {"machine"}});
            d.push_back({"assign_state_machine", "Pone el componente StateMachine con esa maquina en una entidad. 'variables' cambia los valores iniciales de la pizarra solo para ese objeto.",
                         {{"entity", entity}, {"machine", machine}, {"variables", prop("object", "{variable: valor}")},
                          {"start_active", prop("boolean", "Empieza sola (por defecto si)")}, {"debug", prop("boolean", "Cada cambio de estado a la consola")}}, {"entity", "machine"}});
            d.push_back({"state_machine_debug", "Estado en vivo (en Play) de la maquina de una entidad: estado actual, anterior, tiempo, variables e historial de cambios. Opcional: go (ir a un estado), trigger (disparar uno) y set ({variable: valor}).",
                         {{"entity", entity}, {"go", prop("string", "Ir a este estado")}, {"trigger", prop("string", "Disparar este trigger")}, {"set", prop("object", "{variable: valor}")}}, {"entity"}});
        }
        // --- 2.1: pruebas, iluminacion horneada, VFX, Visual Script, Shader Graph, Behavior Trees (EditorMcp21.cpp) ---
        d.push_back({"run_tests", "Ejecuta las pruebas automaticas del proyecto (CRAMION_TEST en los scripts de C++): entra en Play, corre las de edicion y las de Play y vuelve. Mira el resultado con test_results.",
                     {{"mode", prop("string", "all (por defecto), edit o play")}}, {}});
        d.push_back({"test_results", "Resultado de la ultima ejecucion de pruebas: running y cada prueba (file, name, mode, status passed/failed/skipped, message, seconds, assertions).", json::object(), {}});
        d.push_back({"bake_lighting", "Hornea la iluminacion de la escena abierta en volumenes de sondas (Light Probe Volume; si no hay, uno automatico) y en lightmaps por UV2 de los objetos Static (sombras del sol, luces Horneadas y rebote), y la activa. Entran los objetos Static (o hijos de uno Static; si no hay ninguno, todo lo que no se mueve) y el terreno. Las luces con Modo 'Horneada' (Light.bake_mode = 1) hornean tambien su luz directa y sus sombras y dejan de dibujarse en tiempo real; las 'Mixtas' (0) solo su rebote. Corre en segundo plano: mira lighting_state (gather_report dice que entro y por que no).",
                     {{"rays", prop("integer", "Rayos por sonda (256)")}, {"bounces", prop("integer", "Rebotes extra (2)")}, {"spacing", prop("number", "Separacion del volumen automatico en metros (2)")},
                      {"sun_mode", prop("string", "Sol si no hay Light direccional: mixed (por defecto), baked o realtime")},
                      {"surface_texel", prop("number", "Lado del texel del lightmap de superficie en m (0 = apagado; con luces horneadas se enciende a 0.5)")},
                      {"direct_samples", prop("integer", "Rayos de sombra por luz horneada y texel (16)")},
                      {"lightmaps", prop("boolean", "Lightmaps por UV2 en los objetos Static rigidos (por defecto si)")},
                      {"preset", prop("string", "preview, medium (por defecto) o high")},
                      {"texels_per_meter", prop("number", "Texeles de lightmap por metro (20)")},
                      {"max_page_size", prop("integer", "Lado maximo de una pagina: 1024, 2048 (por defecto) o 4096")},
                      {"texel_budget_millions", prop("number", "Presupuesto de texeles en millones (8): si se pasa, baja la densidad")},
                      {"sun_samples", prop("integer", "Rayos de sombra del sol por texel (64)")},
                      {"min_piece_texels", prop("number", "Piezas sueltas mas pequenas (en texeles): sin lightmap, sondas (2)")},
                      {"indirect_samples", prop("integer", "Rayos de luz rebotada por texel (128; 0 = sin rebote en los lightmaps)")},
                      {"denoise", prop("boolean", "Filtrar el ruido de la luz rebotada (por defecto si)")},
                      {"lightmap_ao", prop("number", "SSAO sobre lo horneado (0..1)")}}, {}});
        d.push_back({"set_lighting_mode", "Cambia la iluminacion de la escena entre tiempo real y horneada para comparar (capturas A/B). Devuelve lighting_state.",
                     {{"mode", prop("string", "realtime o baked")},
                      {"persist", prop("boolean", "Guardar el modo en el .crbake (por defecto no)")},
                      {"exposure", prop("number", "Exposicion manual fija mientras se compara (0 = la automatica)")},
                      {"debug_view", prop("string", "Vista de la escena: lightmap, sun_visibility, uv2, vertex_color, virtual_clusters o virtual_levels (geometria virtualizada) o none")}}, {}});
        d.push_back({"generate_lightmap_uvs", "Genera las UV de lightmap (xatlas) de los objetos Static sin hornear y las aplica (vista uv2). Corre en segundo plano: mira lighting_state.uv_generation (parts, cache_hits, charts, utilization, ignored_triangles_percent, max_layout_size, seconds).",
                     {{"texels_per_meter", prop("number", "Densidad (20)")}}, {}});
        d.push_back({"bake_reflection_probes", "Hornea las Reflection Probe (componente ReflectionProbeBox: caja de influencia con fundido, prioridad y proyeccion de caja) de la escena abierta: un cubo por sonda desde su posicion con la escena como se ve ahora, prefiltrado por rugosidad y guardado en <escena>.crrefl (lo cargan el editor y el juego). Sin entity, todas. Espera a la GPU; con trazado de rayos se hornea por rasterizacion. Devuelve baked, failed, total, file, error y probes (cada una con su caja, si esta horneada y si se movio desde el horneado: stale).",
                     {{"entity", prop("string", "Solo esta sonda (nombre o UUID); vacio = todas")}}, {}});
        d.push_back({"reflection_probes", "Consulta las Reflection Probe de la escena abierta sin hornear: supported, enabled, active_last_frame (las que leyo la iluminacion en el ultimo frame), file (.crrefl), stale y unbaked (cuantas), y probes (entity, name, active, position, size, blend_distance, priority, intensity, box_projection, baked, stale, moved_since_bake).", json::object(), {}});
        d.push_back({"lighting_state", "Estado de la iluminacion horneada: baking, progress, mode (baked/realtime), version del .crbake, volumes, probes, probe_coverage, lightmaps (paginas, atlas, registros, objetos con lightmap y con sondas, densidad, texeles no validos, disposiciones UV2, registros desactualizados), sun (bake_mode, shadow_source, direction_matches), timings, debug_view, uv_generation, seconds, last_error y gather_report.", json::object(), {}});
        // --- Package Manager: paquetes .crwpack de la Cramion Store (EditorPackageManager.cpp) ---
        d.push_back({"packages", "Paquetes del proyecto (Ventana > Package Manager): los instalados (en Assets/Packages/<nombre>, con version, origen store/local y dependencias) y, con store=true (o query/category), el catalogo de la Cramion Store con la ultima version de cada paquete y si hay actualizacion.",
                     {{"store", prop("boolean", "Consultar tambien el catalogo de la Store")}, {"query", prop("string", "Buscar en la Store (nombre, etiquetas, autor)")},
                      {"category", prop("string", "Categoria: 3d, 2d, materiales, entornos, personajes, animaciones, audio, vfx, shaders, scripts, ui, herramientas, plantillas u otros")},
                      {"sort", prop("string", "downloads (por defecto), recent, name o featured")}, {"limit", prop("integer", "Cuantos (1-100, 50)")},
                      {"show", prop("boolean", "Abrir la ventana del Package Manager (para ensenarla o capturarla con screenshot source=window)")},
                      {"select", prop("string", "Con show: el paquete elegido en la ventana")}}, {}});
        d.push_back({"package_versions", "Todas las versiones publicadas de un paquete de la Store, de la mas nueva a la mas vieja: tamano, SHA-256, cambios, dependencias, motor, si trae codigo C++ (has_code: package_install pide allow_cpp) y si el autor la retiro; y la version instalada.",
                     {{"name", prop("string", "Identificador del paquete (com.autor.paquete)")}}, {"name"}});
        d.push_back({"package_install", "Instala, actualiza o baja de version un paquete: 'name' y 'version' (sin version o 'latest': la ultima no retirada) desde la Store, o 'file' con un .crwpack del disco. Descarga (o lo toma de Library/PackageCache), comprueba el SHA-256, instala antes sus dependencias y cambia Assets/Packages/<nombre> por la version pedida. Corre en segundo plano: mira package_state.",
                     {{"name", prop("string", "Identificador del paquete")}, {"version", prop("string", "Version exacta (1.2.0) o latest")},
                      {"file", prop("string", "Ruta de un .crwpack (en vez de la Store)")},
                      {"allow_cpp", prop("boolean", "Permitir que se compile el codigo C++ (.cpp/.h) que traiga el paquete. Por defecto false: "
                                                    "el paquete se instala con su codigo bloqueado (no se compila). Ponlo solo si el usuario lo pidio: "
                                                    "ese codigo se ejecuta con sus permisos")}}, {}});
        d.push_back({"package_remove", "Quita un paquete del proyecto: borra Assets/Packages/<nombre> y lo saca de ProjectSettings/Packages.json.",
                     {{"name", prop("string", "Identificador del paquete")}}, {"name"}});
        d.push_back({"package_state", "Estado del Package Manager: busy, status y progreso (done/total en bytes) de la tarea en curso, importing (modelos .fbx/.obj de un paquete que aun se importan: quitar espera a 0), last_result, last_error, export_result, el servidor y los paquetes instalados (con code_files y code_blocked si traen codigo C++).", json::object(), {}});
        d.push_back({"package_registry", "Servidor de paquetes (la API de la Cramion Store). Sin 'url' dice cual se usa; con 'url' lo cambia (save=false: solo hasta cerrar el editor) y reset=true vuelve al de por defecto.",
                     {{"url", prop("string", "https://servidor/api (http solo a localhost, para pruebas)")}, {"save", prop("boolean", "Guardarlo para las proximas veces (por defecto si)")},
                      {"reset", prop("boolean", "Volver al servidor por defecto")}}, {}});
        d.push_back({"package_export", "Exporta una carpeta como paquete .crwpack (multihilo, zstd) para subirlo a la Cramion Store. Corre en segundo plano: package_state.export_result dice el resultado.",
                     {{"folder", prop("string", "Carpeta dentro de Assets (o ruta absoluta)")}, {"output", prop("string", "Ruta del .crwpack que se crea")},
                      {"name", prop("string", "Identificador (com.autor.paquete: minusculas, numeros, '.', '_' o '-')")}, {"version", prop("string", "Version (1.0.0)")},
                      {"display_name", prop("string", "Nombre visible")}, {"description", prop("string", "Descripcion")}, {"author", prop("string", "Autor")},
                      {"dependencies", prop("object", "{identificador: version minima}")}, {"changelog", prop("string", "Cambios de esta version")},
                      {"level", prop("string", "Compresion: fast, normal (por defecto) o max")}}, {"folder", "output", "name", "version"}});
        d.push_back({"create_vfx", "Crea un efecto del VFX Graph (.crvfx) desde una plantilla (Chispas, Fuego, Humo, Chispas que rebotan, Explosion, Magia, Luciernagas, Nieve, Lluvia, Estela, Estela (cinta), Estela de proyectil; o su indice 0..11) o desde 'graph' (el JSON del .crvfx: capacity, world_space, duration, loop, params, spawn/initialize/update/output_blocks [{type, values{campo: valor}, bind{campo: parametro}}], output{type Quads/Ribbon/Mesh, orient, blend, intensity, texture, flip_blend, ribbon_facing Camera/Emitter/CustomFacing/CustomSide, ribbon_vector, ribbon_uv Stretch/Tile(Distance)/Age, ribbon_tile, ribbon_uv_scale, ribbon_uv_offset, ribbon_subdivisions 1..16, ribbon_tension, ribbon_adaptive, ribbon_atlas_cell...; malla: mesh (uuid del modelo), mesh_orient Random/Velocity/Fixed/Camera, mesh_rotation [x,y,z,w] (Fixed), mesh_scale, mesh_scale_jitter [0..1 x3], mesh_variants [uuid, hasta 3], mesh_lod_distance (m por nivel; 0 = bloque MeshIndex), mesh_sprite_distance (m; quad mas lejos), material (uuid .crmat: opaco/transparente, color, emision), mesh_output_texture (true: la textura de la salida con la UV de la malla; sin el y sin material, color y textura base del modelo); blend Additive/Alpha/Premultiplied/Distortion/Opaque, distortion (px a 1080p, 0..5; textura = normal map), distortion_height}; bloque Initialize MeshIndex {min, max}; bloque Update AngularVelocity {acceleration, drag, roll (grados)}; bloque Initialize RibbonAttributes {id, strands, width, twist_min, twist_max, spacing}; bloque Output ParticleLight {lightEnabled, lightRadius, lightIntensity, falloff 0 fisica/1 lineal, exponent, maxLights, priority 0 intensidad x alcance/1 distancia, affectsTranslucent}). output_type: Sprite, Ribbon o Mesh. light: las particulas tambien iluminan (anade o cambia el bloque ParticleLight). attach_to: le pone el componente Visual Effect.",
                     {{"name", prop("string", "Nombre del archivo")}, {"folder", prop("string", "Carpeta dentro de Assets (Efectos)")}, {"preset", prop("string", "Plantilla")},
                      {"graph", prop("object", "JSON del .crvfx")}, {"output_type", prop("string", "Sprite, Ribbon o Mesh")},
                      {"flip_blend", prop("boolean", "Fundir los cuadros del flipbook")},
                      {"effect_type", prop("string", "Tipo para la escalabilidad: Hero, Combat, Impact, Ambient o None (sin limites)")},
                      {"sort_order", prop("integer", "Orden de dibujo entre transparentes (mayor = encima)")},
                      {"light", prop("object", "Luz por particula: {radius (m), intensity, falloff physical/linear, exponent, max_lights, priority intensity/distance, affects_translucent, enabled}")},
                      {"attach_to", entity}}, {}});
        d.push_back({"vfx_control", "Controla el Visual Effect de una entidad (en Play o con vista previa): action play, stop (clear), event (event) o set (param, value: numero, bool, [x,y,z] o [r,g,b,a]). Sin entidad: stats (instancias, particulas y ms por tipo de efecto y la tabla de la calidad), play_at (effect = UUID del .crvfx, position [x,y,z]: efecto suelto del pool) o time_scale (value: 0 pausa, < 1 camara lenta).",
                     {{"entity", entity}, {"action", prop("string", "play, stop, event, set, stats, play_at o time_scale")}, {"event", prop("string", "Evento del bloque Spawn")},
                      {"param", prop("string", "Parametro expuesto")}, {"value", prop("string", "Valor")}, {"clear", prop("boolean", "Borrar las particulas al parar")},
                      {"effect", prop("string", "play_at: UUID del .crvfx")}, {"position", prop("array", "play_at: [x,y,z]")}}, {}});
        d.push_back({"vfx_push_event", "Apunta eventos en un canal de datos del VFX Graph (como Effects.pushEvent): los dibujan el frame siguiente los efectos con el bloque Spawn OnGpuEvent ('Al recibir un evento de la GPU') en ese canal; los bloques Update EmitOnDeath / EmitOnCollision / EmitEvery escriben en el mismo canal desde la GPU. count > 1 repite el evento (pruebas de carga).",
                     {{"channel", prop("string", "Nombre del canal")}, {"type", prop("integer", "Tipo (filtra quien escucha; 0 por defecto)")},
                      {"position", prop("array", "[x, y, z] en el mundo")}, {"velocity", prop("array", "[x, y, z] m/s")},
                      {"color", prop("array", "[r, g, b] o [r, g, b, a]")}, {"value", prop("number", "Valor libre (1 por defecto)")},
                      {"count", prop("integer", "Cuantas veces (1 por defecto)")}}, {"channel"}});
        d.push_back({"create_visual_script", "Crea un Visual Script (.crgraph, Blueprints). 'graph': {variables:[{name,type,value,exposed}], nodes:[{id, kind ('event.start', 'event.update', 'flow.branch', 'var.get', 'call'...), fn ('Debug.log', 'Entity:translate'...), values:{pin: valor}, position:[x,y]}], links:[{from, out (nombre o indice), to, in}]}. Devuelve si compila y los errores por nodo. attach_to: le pone el componente.",
                     {{"name", prop("string", "Nombre del archivo")}, {"folder", prop("string", "Carpeta (Scripts)")}, {"graph", prop("object", "JSON del grafo")}, {"attach_to", entity}}, {}});
        d.push_back({"create_shader_graph", "Crea un Shader Graph (.crshadergraph) y genera su .crshader (los materiales lo eligen como shader). 'graph' es el JSON del grafo (nodes [{id, type, x, y, inputs, name, value...}], links [{from_node, from_pin, to_node, to_pin}]); sin el, el de ejemplo. Devuelve el codigo generado y los errores.",
                     {{"name", prop("string", "Nombre del archivo")}, {"folder", prop("string", "Carpeta (Shaders)")}, {"graph", prop("object", "JSON del grafo")}}, {}});
        d.push_back({"create_behavior_tree", "Crea un Behavior Tree (.crbt): example=true el guardia de ejemplo; 'tree' el JSON (blackboard [{name,type,value}], nodes [{kind, name, children, decorators, services, params, position}]). attach_to: le pone el componente.",
                     {{"name", prop("string", "Nombre del archivo")}, {"folder", prop("string", "Carpeta (IA)")}, {"example", prop("boolean", "El guardia de ejemplo")},
                      {"tree", prop("object", "JSON del arbol")}, {"attach_to", entity}}, {}});
        d.push_back({"bake_navmesh", "Hornea la malla de navegacion de la escena abierta (todos los tipos de agente) en <escena>.crnav: al abrir la escena, en Play, en el juego y en el servidor se cargan las baldosas que no cambiaron (las demas se generan). Hace falta la escena guardada y estar fuera de Play. Devuelve lo de navmesh_state y el mensaje.", json::object(), {}});
        d.push_back({"navmesh_state", "Estado de la navegacion: por tipo de agente (baldosas, poligonos, horneadas, enlaces NavMeshLink enganchados, agentes), las areas del proyecto con su coste y el .crnav de la escena (si existe, cuantas baldosas se cargaron y cuantas se generaron).", json::object(), {}});
        d.push_back({"set_navigation_settings", "Tipos de agente (una malla por tipo: NavAgent.agent_type) y areas del proyecto (NavModifier 'Area del proyecto', NavMeshLink.area, NavAgent.areas) en ProjectSettings/Navigation.json. Lo que se pasa sustituye a lo que habia.",
                     {{"agent_name", prop("string", "Nombre del tipo principal (por defecto Humanoide)")},
                      {"agent_types", prop("array", "Tipos extra: [{name, radius, height, max_step_height, max_slope}] (hasta 15)")},
                      {"areas", prop("array", "Areas: [{name, cost}] (hasta 14; Suelo y Evitar ya existen)")}}, {}});
        d.push_back({"undo", "Deshace la ultima accion.", json::object(), {}});
        d.push_back({"redo", "Rehace.", json::object(), {}});
        // Tanda 3.0 (v3-assets): grafo de dependencias de los assets.
        d.push_back({"asset_dependencies", "Lo que usa un asset o archivo de Assets (escena, prefab, material, modelo .crdata, script, Visual Script, terreno...) segun el grafo de dependencias: cada referencia con su tipo (uuid, ruta, carpeta, hermano, original; nombre y codigo son heuristicas) y las rutas que nombra y no existen. recursive=true: todo lo que arrastra (lo que iria con el al exportar solo lo usado) y su tamano.",
                     {{"path", prop("string", "Ruta dentro de Assets, carpeta o UUID")}, {"recursive", prop("boolean", "Tambien lo que usan sus dependencias")},
                      {"include_sources", prop("boolean", "Con recursive: contar tambien los originales (FBX de los .crdata)")}}, {"path"}});
        d.push_back({"asset_references", "Quien usa un asset o lo de dentro de una carpeta de Assets (escenas, prefabs, materiales, scripts, Visual Scripts...): lo que se romperia al borrarlo o moverlo.",
                     {{"path", prop("string", "Ruta dentro de Assets, carpeta o UUID")}}, {"path"}});
        return d;
    }();
    return defs;
}

const char* kHelp = R"(# Cramion para IA (MCP)

Motor 3D (Vulkan, Windows) con editor tipo Unity. Unidades: metros; Y arriba; "adelante" es -Z;
giros en grados (Euler, orden YXZ como Unity).

## Flujo recomendado
1. editor_state (hay proyecto abierto?). Si no: list_projects y open_project / create_project.
2. list_entities para ver la escena; get_entity para los detalles.
3. Crea/cambia con create_entity, modify_entity, set_component (list_component_types da los campos).
4. Logica: create_script (C++) y engancharlo (attach_to); cpp_compile compila en segundo plano y cpp_compile_status da los errores. Aspecto: create_material / create_shader.
5. Prueba con play, get_console (errores), screenshot (source game: lo que ve el jugador); stop. Guarda con save_scene.
6. Antes de borrar o mover un asset: asset_references (quien lo usa); asset_dependencies (que usa).

## Tu camara (no es la del usuario)
screenshot dibuja desde TU camara, aparte de la vista del editor: el usuario sigue moviendose
mientras trabajas. set_camera la coloca (position, target, fov), select la encuadra en la entidad
y editor_state.mcp_camera dice donde esta; al empezar (y al cambiar de escena) copia la vista del
editor. screenshot acepta tambien position/target/fov/width/height y source: editor (la vista
Escena), game (la Camera del juego) o window (la ventana con los paneles). La vista del usuario
solo se mueve con set_camera editor=true o select focus_editor=true: hazlo solo si te lo pide.
Lo que se carga por distancia (terreno, voxeles) sigue a la vista del editor (en Play, al
jugador): lejos de ella puede faltar detalle.

## Scripts de C++ (Assets/Scripts/*.cpp; la clase se llama como el archivo)
#include <cramion/Script.h>
using namespace cramion;
class Jugador : public Script {
public:
    Property<float> velocidad{this, "velocidad", 5.0f};   // se edita en el Inspector
    void start() override {}
    void update(float dt) override {
        const float x = Input::axis("Horizontal"), z = Input::axis("Vertical");
        entity().translate(Vec3{x, 0, -z} * (velocidad * dt));
    }
    void onCollisionEnter(const Collision& c) override {}
};
CRAMION_SCRIPT(Jugador)   // obligatorio
API: Vec3, Quat, Mathf, Entity (position, setPosition, rotate, lookAt, velocity, addForce, find,
script<T>, destroy...), Scene (find, create, instantiate, load), Input, Time, Physics::raycast,
Audio, Prefs, Game, Debug::log, Navigation, Mesh, Voxel, Graphics. Mensajes de la UI y de otros
scripts: on("OnJugar", [](const Value& v) {...}) en awake().
Manual completo: https://cramion.mantraxstudios.com/manual/index.html

## Shaders de superficie (Assets/Shaders/*.crshader, GLSL)
property color tinte = 1, 0.5, 0.2
property range brillo = 2 (0, 10)
void surface(inout Surface s) {   // s.albedo, s.alpha, s.normal, s.metallic, s.roughness,
    s.emission = tinte * brillo;  // s.occlusion, s.emission; lectura: s.uv, s.worldPosition,
}                                 // s.viewDirection. TIME, noise(), fbm(), fresnel(s, p)
void vertex(inout Vertex v) { }   // opcional: v.position, v.normal, v.uv (mundo)
Se usan desde un material: create_material con shader = "Shaders/X.crshader".

## Componentes frecuentes (set_component)
MeshRenderer, Light (type Directional/Point/Spot, color, intensity, range), Camera, Rigidbody,
BoxCollider, SphereCollider, CapsuleCollider, MeshCollider, CharacterController, CppScript (script = "Scripts/X.cpp", class_name = "X"),
AudioSource, Animator, ParticleSystem, NavAgent, Terrain, WaterBody, Decal, TerrainFlatten.
Nota: primitivas (cube, sphere...) ya traen su collider. Un BoxCollider/SphereCollider/CapsuleCollider
nuevo toma el AABB de la malla (como Unity); fit_collider lo recalcula.

## Pueblos medievales
generate_settlement (type hamlet/village/town: calles, plaza, mercado, iglesia, taberna, herrerias,
murallas con puertas, campos, molino; casas con interior), generate_house (style halftimbered/thatched/
log/timber/stone/farm, use home/tavern/smithy/shop), generate_building (church, keep, windmill...).
Los edificios llevan TerrainFlatten: el terreno se aplana bajo su AABB (flatten_terrain para otros).

## Ambiente (clima y hora)
set_weather (Storm, Snow, Foggy...; seconds = transicion), set_time (hours, day, month, latitude,
day_length, season), set_wind, lightning_strike, get_environment. Desde un script: Weather::set("Rain", 5).
)";

}  // namespace

// Acceso a lo privado del editor para las herramientas.
class McpTools {
public:
    explicit McpTools(EditorApp& app) : a(app) {}

    json call(const std::string& name, const json& args, bool& image, std::string& image_data);

private:
    EditorApp& a;

    void needProject() const {
        if (!a.has_project_) throw ToolError("No hay proyecto abierto: usa list_projects y open_project (o create_project).");
    }
    // Las plantas de un terreno: la mezcla entera (`preset_key`), la cantidad de
    // todas (`amount_key`) y las de "species", por su clave o su nombre.
    void changePlants(foliage::Grass& plants, const json& args, const char* preset_key, const char* amount_key) const {
        foliage::Grass now = plants;
        if (args.contains(preset_key)) {
            const std::string wanted = arg(args, preset_key);
            if (wanted == "nuevo" || wanted == "new") {
                now.prepare(foliage::GrassPreset::None);
                now.species = foliage::newTerrainSpecies();
            } else {
                const auto preset = foliage::findGrassPreset(wanted);
                if (!preset) throw ToolError("mezcla desconocida: " + wanted + " (todas, ninguna, pradera, bosque, matorral mediterraneo, ribera, montana, seco o nuevo)");
                now.prepare(*preset);
            }
        }
        const auto kindOf = [](const std::string& wanted) {
            if (const auto kind = foliage::findGrassSpecies(wanted)) return *kind;
            std::string all;
            for (const asset::PlantKind kind : foliage::grassSpeciesOrder()) {
                all += (all.empty() ? "" : ", ") + std::string(foliage::grassSpeciesInfo(kind).key);
            }
            throw ToolError("especie desconocida: " + wanted + " (hay: " + all + ")");
        };
        if (args.contains("species")) {
            const json& list = args["species"];
            if (list.is_array()) {
                for (const json& one : list) {
                    if (!one.is_string()) throw ToolError("species: una lista de nombres o un objeto");
                    now.setSpecies(kindOf(one.get<std::string>()), true);
                }
            } else if (list.is_object()) {
                for (const auto& [key, value] : list.items()) {
                    const asset::PlantKind kind = kindOf(key);
                    foliage::GrassSpecies s = now.speciesState(kind);
                    if (value.is_boolean()) {
                        s.on = value.get<bool>();
                    } else if (value.is_number()) {
                        s.on = value.get<float>() > 0.0f;
                        if (s.on) s.amount = std::min(value.get<float>(), 5.0f);
                    } else if (value.is_object()) {
                        s.on = value.value("on", true);
                        s.amount = std::clamp(value.value("amount", s.amount), 0.0f, 5.0f);
                        s.size = std::clamp(value.value("size", s.size), 0.2f, 3.0f);
                    } else {
                        throw ToolError("species." + key + ": true, false, un numero o {on, amount, size}");
                    }
                    now.setSpecies(kind, s);
                }
            } else {
                throw ToolError("species: una lista de nombres o un objeto");
            }
        }
        if (args.contains(amount_key) && args[amount_key].is_number()) {
            if (now.mix != foliage::GrassMix::Species) {
                now.species = now.speciesInUse();
                now.mix = foliage::GrassMix::Species;
            }
            now.species_amount = std::clamp(args[amount_key].get<float>(), 0.0f, 4.0f);
        }
        if (args.contains("groves") && args["groves"].is_number()) {
            now.species_groves = std::clamp(args["groves"].get<float>(), 0.0f, 1.0f);
        }
        plants = now;
    }

    std::string arg(const json& args, const char* key, const std::string& fallback = {}) const {
        const auto it = args.find(key);
        return it != args.end() && it->is_string() ? it->get<std::string>() : fallback;
    }

    ecs::Entity entity(const std::string& ref) const {
        if (ref.empty()) throw ToolError("falta la entidad");
        const Uuid uuid = Uuid::parse(ref);
        if (uuid.valid()) {
            if (ecs::Entity e = a.world_.find(uuid); e.valid()) return e;
        }
        if (ref.find('/') != std::string::npos) {
            ecs::Entity current;
            std::stringstream parts(ref);
            std::string part;
            bool first = true;
            while (std::getline(parts, part, '/')) {
                ecs::Entity next;
                if (first) {
                    for (const entt::entity root : a.world_.roots()) {
                        if (a.world_.wrap(root).name() == part) {
                            next = a.world_.wrap(root);
                            break;
                        }
                    }
                } else if (current.valid()) {
                    for (const entt::entity child : current.children()) {
                        if (a.world_.wrap(child).name() == part) {
                            next = a.world_.wrap(child);
                            break;
                        }
                    }
                }
                current = next;
                first = false;
                if (!current.valid()) break;
            }
            if (current.valid()) return current;
        }
        if (ecs::Entity e = a.world_.findByName(ref); e.valid()) return e;
        throw ToolError("no existe la entidad '" + ref + "' (usa list_entities)");
    }

    json summary(ecs::Entity e) const {
        json j;
        j["uuid"] = e.uuid().toString();
        j["name"] = e.name();
        j["active"] = e.activeSelf();
        if (!e.tag().empty() && e.tag() != "Untagged") j["tag"] = e.tag();
        j["position"] = vec(e.worldPosition());
        j["rotation"] = vec(e.localEulerDegrees());
        const Vec3 s = e.localScale();
        if (s.x != 1.0f || s.y != 1.0f || s.z != 1.0f) j["scale"] = vec(s);
        json components = json::array();
        for (const ecs::ComponentType& type : ecs::ComponentRegistry::instance().types()) {
            if (type.name == "EntityInfo" || type.name == "Transform") continue;
            if (type.has(a.world_, e.handle())) components.push_back(type.name);
        }
        j["components"] = components;
        return j;
    }

    // Como va un fuego simulado.
    json fireVolumeJson(ecs::Entity e) const {
        const fire::FireVolume& f = e.get<fire::FireVolume>();
        const fire::FireVolumeInfo i = fire::info(e);
        return json{{"entity", e.name()},
                    {"uuid", e.uuid().toString()},
                    {"position", vec(e.worldPosition())},
                    {"enabled", f.enabled},
                    {"playing", i.playing},
                    {"finished", i.finished},
                    {"seconds", i.time},
                    {"level", i.level},
                    {"flame_height", f.flame_height},
                    {"smoke_height", f.smoke_height},
                    {"light_intensity", i.light_intensity},
                    {"light_position", vec(i.light_position)},
                    {"simulate_in_editor", f.simulate_in_editor}};
    }

    json tree(ecs::Entity e, int depth, int& budget) const {
        json j = summary(e);
        if (e.childCount() > 0) {
            if (depth <= 0 || budget <= 0) {
                j["children_count"] = e.childCount();
            } else {
                json children = json::array();
                for (const entt::entity c : e.children()) {
                    if (--budget <= 0) break;
                    children.push_back(tree(a.world_.wrap(c), depth - 1, budget));
                }
                j["children"] = children;
            }
        }
        return j;
    }

    json fullEntity(ecs::Entity e) const {
        json j = summary(e);
        j["parent"] = e.parent().valid() ? json(e.parent().uuid().toString()) : json(nullptr);
        j["local_position"] = vec(e.localPosition());
        // "position" es local al origen flotante; si el origen se ha movido, tambien la absoluta.
        if (a.world_.origin() != ecs::DVec3{}) {
            const ecs::DVec3 absolute_pos = a.world_.absolute(e.worldPosition());
            j["absolute_position"] = json::array({absolute_pos.x, absolute_pos.y, absolute_pos.z});
            j["origin"] = originJson(a.world_);
        }
        json components = json::object();
        for (const ecs::ComponentType& type : ecs::ComponentRegistry::instance().types()) {
            if (type.name == "EntityInfo" || !type.has(a.world_, e.handle())) continue;
            const std::string text = ecs::componentToJson(a.world_, e, type.name);
            components[type.name] = text.empty() ? json::object() : json::parse(text, nullptr, false);
            if (type.name == "EditableMesh" && components[type.name].is_object()) {
                const modeling::PolyMesh& m = e.get<modeling::EditableMesh>().mesh;
                components[type.name]["data"] = "(" + std::to_string(m.positions.size()) + " vertices, " +
                                                std::to_string(m.faces.size()) + " caras: usa modeling_info)";
            }
        }
        j["components"] = components;
        json children = json::array();
        for (const entt::entity c : e.children()) {
            const ecs::Entity child = a.world_.wrap(c);
            children.push_back(json{{"uuid", child.uuid().toString()}, {"name", child.name()}});
        }
        j["children"] = children;
        return j;
    }

    void applyComponents(ecs::Entity e, const json& components) {
        if (!components.is_object()) return;
        for (const auto& [name, values] : components.items()) {
            std::string error;
            if (!ecs::componentFromJson(a.world_, e, name, values.is_object() ? values.dump() : std::string("{}"), &error)) {
                throw ToolError(error);
            }
        }
    }

    // Ruta dentro de Assets, sin salir de la carpeta del proyecto.
    std::filesystem::path assetPath(const std::string& relative) const {
        needProject();
        if (relative.empty()) throw ToolError("falta la ruta");
        std::string rel = relative;
        if (rel.rfind("Assets/", 0) == 0 || rel.rfind("Assets\\", 0) == 0) rel = rel.substr(7);
        const std::filesystem::path root = std::filesystem::weakly_canonical(a.project_.assetsFolder());
        const std::filesystem::path full = std::filesystem::weakly_canonical(root / dialogs::fromUtf8(rel));
        const auto mismatch = std::mismatch(root.begin(), root.end(), full.begin(), full.end());
        if (mismatch.first != root.end()) throw ToolError("la ruta sale de la carpeta Assets del proyecto");
        return full;
    }

    std::optional<assets::AssetInfo> findAsset(const std::string& ref) const {
        const Uuid uuid = Uuid::parse(ref);
        if (uuid.valid()) {
            if (auto info = a.database_->find(uuid)) return info;
        }
        std::filesystem::path path;
        try {
            path = assetPath(ref);
        } catch (const ToolError&) {
        }
        for (const assets::AssetInfo& info : a.database_->all()) {
            std::error_code ec;
            if (!path.empty() && !info.path.empty() && std::filesystem::equivalent(info.path, path, ec)) return info;
        }
        for (const assets::AssetInfo& info : a.database_->all()) {
            if (info.name == ref || dialogs::utf8(info.path.filename()) == ref || dialogs::utf8(info.path.stem()) == ref) return info;
        }
        return std::nullopt;
    }

    void afterWrite(const std::filesystem::path& file) {
        a.refreshDatabase();
        const std::string rel = a.assetRelative(file);
        const std::string ext = file.extension().string();
        if (ext == ai::kStateMachineExtension) {  // maquina de estados: Play y la ventana abierta
            a.fsm_cache_.clear();
            a.scripts_.reloadFile(rel);
        }
        if (ext == assets::kSurfaceShaderExtension && a.sync_) a.sync_->reloadSurfaceShaders();
        if (ext == ".crmat" && a.sync_) {
            for (const assets::AssetInfo& info : a.database_->all()) {
                std::error_code ec;
                if (std::filesystem::equivalent(info.path, file, ec)) a.sync_->reloadMaterial(info.uuid);
            }
            a.material_edit_uuid_ = {};  // el editor de materiales la vuelve a leer
        }
    }

    bool unsavedBlocks(const json& args) const {
        return a.dirty_ && !args.value("force", false);
    }

    // --- Camara propia del MCP (EditorApp::mcp_camera_) ---
    // La de la IA: screenshot dibuja desde ella y set_camera/select la mueven
    // sin tocar la vista del editor. La primera vez (y en otra escena), donde
    // mira la del editor.
    EditorApp::McpCamera& mcpCamera() {
        EditorApp::McpCamera& c = a.mcp_camera_;
        if (!c.valid || !(c.scene == a.world_.sceneUuid())) {
            const scene::Camera& editor = a.scene_.camera();
            c.position = a.world_.absolute(editor.position());
            c.forward = editor.forward();
            c.fov_y = 0.0f;
            c.scene = a.world_.sceneUuid();
            c.valid = true;
        }
        return c;
    }
    // position, target y fov opcionales de los argumentos (local al origen
    // flotante salvo absolute=true; fov en grados).
    void aimMcpCamera(const json& args) {
        EditorApp::McpCamera& c = mcpCamera();
        if (args.contains("position")) c.position = a.world_.absolute(readPosition(args, "position", {}, a.world_));
        if (args.contains("target")) {
            const Vec3 direction = readPosition(args, "target", {}, a.world_) - a.world_.local(c.position);
            if (core::length(direction) > 1e-4f) c.forward = core::normalize(direction);
        }
        const auto fov = args.find("fov");
        if (fov != args.end() && fov->is_number()) {
            c.fov_y = std::clamp(fov->get<float>(), 5.0f, 150.0f) * (3.14159265f / 180.0f);
        }
    }
    // Encuadra la seleccion con la camara del MCP: lo que hace F en la vista
    // (EditorApp::focusSelection), con su direccion y su campo de vision.
    void frameSelectionWithMcpCamera() {
        Vec3 low{};
        Vec3 high{};
        if (!a.selectionBounds(low, high)) return;
        EditorApp::McpCamera& c = mcpCamera();
        const Vec3 center = (low + high) * 0.5f;
        const float radius = std::max(core::length(high - low) * 0.5f, 0.5f);
        const float fov = c.fov_y > 0.0f ? c.fov_y : a.scene_.camera().fovY();
        c.position = a.world_.absolute(center - c.forward * (radius / std::tan(fov * 0.5f) * 1.1f));
    }
    // La vista desde la camara del MCP: la del editor (planos, proyeccion)
    // con su posicion, direccion y campo de vision, y todas las capas.
    scene::Camera mcpView() {
        const EditorApp::McpCamera& c = mcpCamera();
        scene::Camera view = a.scene_.camera();
        const Vec3 position = a.world_.local(c.position);
        view.setPosition(position);
        view.lookAt(position + c.forward);
        if (c.fov_y > 0.0f) view.setFovY(c.fov_y);
        view.setCullingMask(0xFFFFFFFFu);
        return view;
    }
    // Dibuja `view` en una Render Texture de width x height (fuera de la
    // pantalla: la vista del editor no cambia) y la guarda en `png`. Una
    // textura nueva cada vez: un id guardado podria ser de otra cosa tras
    // cambiar de proyecto.
    void renderPng(const scene::Camera& view, std::uint32_t width, std::uint32_t height,
                   const std::filesystem::path& png) {
        gfx::VulkanRenderer& renderer = a.renderer_;
        const std::int32_t id = renderer.createRenderTexture(width, height);
        if (id < 0) throw ToolError("no se pudo crear la imagen de la captura");
        asset::ImageRgba8 image;
        const bool drawn = renderer.renderToTexture(a.scene_, view, id, /*still=*/true) &&
                           renderer.readRenderTexture(id, image);
        renderer.destroyRenderTexture(id);
        if (!drawn || image.pixels.empty()) {
            throw ToolError("no se pudo dibujar la captura (ventana minimizada?); prueba source=window");
        }
        if (!asset::saveImagePng(png, image)) throw ToolError("no se pudo guardar el PNG: " + dialogs::utf8(png));
    }
};

json McpTools::call(const std::string& name, const json& args, bool& image, std::string& image_data) {
    image = false;
    if (name == "help") return kHelp;

    if (name == "editor_state") {
        json j;
        j["engine"] = "Cramion";
        j["ui_mode"] = uiModeId(theme::mode());  // como se ven las ventanas: blender, unreal o unity
        j["project_open"] = a.has_project_;
        if (a.has_project_) {
            j["project"] = a.project_.name;
            j["project_folder"] = dialogs::utf8(a.project_.folder);
            j["scene"] = a.world_.sceneName();
            j["scene_file"] = a.scene_path_.empty() ? json(nullptr) : json(a.assetRelative(a.scene_path_));
            j["unsaved_changes"] = a.dirty_;
            j["mode"] = a.play_state_ == EditorApp::PlayState::Edit ? "edit" : a.play_state_ == EditorApp::PlayState::Playing ? "play" : "paused";
            j["cpp_compiling"] = a.cpp_scripts_.compiling();
            j["play_pending"] = a.pending_play_ || a.cpp_play_wait_ == EditorApp::CppPlayWait::Waiting;
            j["entities"] = a.world_.entityCount();
            json selection = json::array();
            for (const ecs::Entity e : a.selectedEntities()) selection.push_back(json{{"uuid", e.uuid().toString()}, {"name", e.name()}});
            j["selection"] = selection;
            // Las posiciones del mundo son locales a este origen (absoluta = origin + local).
            j["origin"] = originJson(a.world_);
            j["camera_position"] = vec(a.scene_.camera().position());
            j["camera_forward"] = vec(a.scene_.camera().forward());
            // La camara propia de la IA (screenshot, set_camera, select).
            const EditorApp::McpCamera& camera = mcpCamera();
            const float fov = camera.fov_y > 0.0f ? camera.fov_y : a.scene_.camera().fovY();
            j["mcp_camera"] = json{{"position", vec(a.world_.local(camera.position))},
                                   {"forward", vec(camera.forward)},
                                   {"fov", fov * (180.0f / 3.14159265f)}};
        }
        return j;
    }
    if (name == "list_projects") {
        json recent = json::array();
        for (const project::RecentProject& p : project::recentProjects()) {
            recent.push_back(json{{"name", p.name}, {"path", dialogs::utf8(p.file)}});
        }
        json templates = json::array();
        for (const ProjectTemplate& t : availableTemplates()) {
            templates.push_back(json{{"id", t.id}, {"name", t.name}, {"description", t.description}});
        }
        return json{{"recent", recent}, {"templates", templates}};
    }
    if (name == "open_project") {
        if (a.has_project_ && unsavedBlocks(args)) throw ToolError("hay cambios sin guardar: save_scene o force=true");
        if (a.has_project_ && args.value("force", false)) a.forceDiscardUnsaved(a.scene_path_);
        if (args.value("show_loading", false)) {
            // Como el Hub: por etapas con el dialogo de carga (vuelve enseguida).
            a.beginOpenProject(dialogs::fromUtf8(arg(args, "path")));
            return json{{"loading", true}};
        }
        if (!a.openProject(dialogs::fromUtf8(arg(args, "path")))) throw ToolError("no se pudo abrir el proyecto");
        return json{{"opened", a.project_.name}};
    }
    if (name == "create_project") {
        if (a.has_project_ && unsavedBlocks(args)) throw ToolError("hay cambios sin guardar: save_scene o force=true");
        if (a.has_project_ && args.value("force", false)) a.forceDiscardUnsaved(a.scene_path_);
        const std::string template_id = arg(args, "template", "blank");
        ProjectTemplate chosen;
        bool found = false;
        for (const ProjectTemplate& t : availableTemplates()) {
            if (t.id == template_id) {
                chosen = t;
                found = true;
            }
        }
        if (!found) throw ToolError("plantilla desconocida: " + template_id);
        const std::filesystem::path folder = args.contains("folder") ? dialogs::fromUtf8(arg(args, "folder"))
                                                                     : dialogs::fromUtf8(a.new_project_folder_);
        std::filesystem::create_directories(folder);
        const project::ProjectInfo created = createProjectFromTemplate(chosen, folder, safeName(arg(args, "name")));
        if (!a.openProject(created.file)) throw ToolError("se creo pero no se pudo abrir");
        return json{{"project", created.name}, {"folder", dialogs::utf8(created.folder)}};
    }

    // Tambien en el Hub (sin proyecto): alli solo la ventana.
    if (name == "screenshot") {
        const bool to_file = args.contains("path") && args["path"].is_string() && !arg(args, "path").empty();
        const std::filesystem::path png = to_file ? dialogs::fromUtf8(arg(args, "path"))
                                                  : std::filesystem::temp_directory_path() / "cramion_mcp_screenshot.png";
        // Con proyecto, por defecto la camara propia de la IA: se dibuja
        // aparte y la vista del usuario no se mueve.
        const bool scene_ready = a.has_project_ && !a.projectLoading() && a.sync_ != nullptr;
        const std::string source = arg(args, "source", scene_ready ? "camera" : "window");
        if (source == "window") {
            const std::vector<std::uint8_t> pixels = captureEditorWindow(a.window_.handle(), png);
            if (pixels.empty()) throw ToolError("no se pudo capturar la ventana (minimizada?)");
        } else {
            if (source != "camera" && source != "editor" && source != "game") {
                throw ToolError("source debe ser camera, editor, game o window");
            }
            if (!scene_ready) throw ToolError("sin proyecto abierto (o cargandose) solo vale source=window");
            scene::Camera view = a.scene_.camera();  // editor: la de la vista Escena
            if (source == "camera") {
                aimMcpCamera(args);
                view = mcpView();
            } else if (source == "game" && !a.sync_->gameCameraView(a.world_, view)) {
                throw ToolError("la escena no tiene una Camera de juego activa");
            }
            const int width = std::clamp(args.value("width", 1280), 64, 3840);
            const int height = std::clamp(args.value("height", 720), 64, 2160);
            renderPng(view, static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height), png);
        }
        if (to_file) return json{{"path", arg(args, "path")}};
        image = true;
        image_data = base64(readBytes(png));
        return json{};
    }

    needProject();

    if (name == "list_entities") {
        const int depth = args.value("depth", 12);
        int budget = 3000;
        json out = json::array();
        if (args.contains("root") && !arg(args, "root").empty()) {
            out.push_back(tree(entity(arg(args, "root")), depth, budget));
        } else {
            for (const entt::entity root : a.world_.roots()) {
                if (--budget <= 0) break;
                out.push_back(tree(a.world_.wrap(root), depth, budget));
            }
        }
        return json{{"scene", a.world_.sceneName()}, {"entities", out}};
    }
    if (name == "get_entity") return fullEntity(entity(arg(args, "entity")));

    if (name == "create_entity") {
        static const std::map<std::string, int> kinds = {
            {"empty", 0}, {"cube", 1}, {"sphere", 2}, {"plane", 3}, {"cylinder", 4}, {"capsule", 5},
            {"directional_light", 6}, {"point_light", 7}, {"spot_light", 8}, {"camera", 9}, {"decal", 10}, {"vehicle", 17},
            {"character", 23}};
        const std::string type = arg(args, "type", "empty");
        const ecs::Entity parent = args.contains("parent") && !arg(args, "parent").empty() ? entity(arg(args, "parent")) : ecs::Entity{};
        ecs::Entity e;
        if (const auto it = kinds.find(type); it != kinds.end()) e = a.createEntity(it->second, parent);
        else if (type == "terrain") e = a.createTerrainEntity();
        else if (type == "voxel_world") e = a.createVoxelWorldEntity();
        else if (type == "ocean") e = a.createWaterEntity(0);
        else if (type == "lake") e = a.createWaterEntity(1);
        else if (type == "river") e = a.createWaterEntity(2);
        else throw ToolError("tipo desconocido: " + type);
        if (!e.valid()) throw ToolError("no se pudo crear");
        if (args.contains("name")) e.setName(arg(args, "name"));
        if (parent.valid() && e.parent() != parent) e.setParent(parent, false);
        if (args.contains("position")) e.setWorldPosition(readPosition(args, "position", e.worldPosition(), a.world_));
        if (args.contains("rotation")) e.setLocalEulerDegrees(readVec(args, "rotation", {}));
        if (args.contains("scale")) e.setLocalScale(readVec(args, "scale", Vec3{1, 1, 1}));
        if (args.contains("components")) applyComponents(e, args["components"]);
        a.commit();
        json j = summary(e);
        j["origin"] = originJson(a.world_);
        return j;
    }
    if (name == "modify_entity") {
        ecs::Entity e = entity(arg(args, "entity"));
        if (args.contains("name")) e.setName(arg(args, "name"));
        if (args.contains("active")) e.setActive(args["active"].get<bool>());
        if (args.contains("tag")) e.setTag(arg(args, "tag"));
        if (args.contains("parent")) {
            const std::string p = arg(args, "parent");
            if (!e.setParent(p.empty() ? ecs::Entity{} : entity(p), true)) throw ToolError("no se puede emparentar (crearia un ciclo)");
        }
        if (args.contains("position")) e.setWorldPosition(readPosition(args, "position", e.worldPosition(), a.world_));
        if (args.contains("local_position")) e.setLocalPosition(readVec(args, "local_position", e.localPosition()));
        if (args.contains("rotation")) e.setLocalEulerDegrees(readVec(args, "rotation", e.localEulerDegrees()));
        if (args.contains("scale")) e.setLocalScale(readVec(args, "scale", e.localScale()));
        a.commit();
        json j = summary(e);
        j["origin"] = originJson(a.world_);
        return j;
    }
    if (name == "delete_entity") {
        const ecs::Entity e = entity(arg(args, "entity"));
        const std::string n = e.name();
        a.world_.destroy(e);
        a.clearSelection();
        a.commit();
        return json{{"deleted", n}};
    }
    if (name == "cvar_list") {
        const std::string filter = arg(args, "filter");
        json list = json::array();
        for (const cvar::CVarBase* c : cvar::Registry::instance().all()) {
            if (!filter.empty() && c->name().find(filter) == std::string::npos && c->description().find(filter) == std::string::npos) continue;
            json j{{"name", c->name()}, {"value", c->toString()}, {"default", c->defaultString()}, {"type", cvar::typeName(c->type())},
                   {"description", c->description()}, {"saved", (c->flags() & cvar::Saved) != 0}, {"read_only", (c->flags() & cvar::ReadOnly) != 0}};
            if (c->hasRange()) j["range"] = json::array({c->rangeMin(), c->rangeMax()});
            list.push_back(j);
        }
        return json{{"cvars", list}};
    }
    if (name == "cvar_set") {
        cvar::CVarBase* c = cvar::Registry::instance().find(arg(args, "name"));
        if (c == nullptr) throw ToolError("no existe la CVar '" + arg(args, "name") + "' (usa cvar_list)");
        if (args.value("reset", false)) {
            c->reset();
        } else {
            std::string error;
            const std::string value = args.contains("value") && !args["value"].is_string() ? args["value"].dump() : arg(args, "value");
            if (!cvar::Registry::instance().set(c->name(), value, &error)) throw ToolError(error);
        }
        return json{{"name", c->name()}, {"value", c->toString()}};
    }
    if (name == "cpp_compile") {
        needProject();
        if (args.value("ask_name", false)) {  // la ventana "Nuevo script C++" del editor
            a.createCppScriptAsset({}, {});
            return json{{"asking", true}};
        }
        if (args.contains("create") && !arg(args, "create").empty()) {
            ecs::Entity target = args.contains("entity") && !arg(args, "entity").empty() ? entity(arg(args, "entity")) : ecs::Entity{};
            const std::string cls = arg(args, "create");
            const std::filesystem::path file = a.project_.assetsFolder() / "Scripts" / dialogs::fromUtf8(cls + ".cpp");
            if (std::filesystem::exists(file)) throw ToolError("ya existe " + cls + ".cpp");
            std::filesystem::create_directories(file.parent_path());
            std::ofstream(file.parent_path() / dialogs::fromUtf8(cls + ".h"), std::ios::binary) << scripting::cppScriptHeaderTemplate(cls);
            std::ofstream(file, std::ios::binary) << scripting::cppScriptTemplate(cls);
            a.refreshDatabase();
            if (target.valid()) {
                a.attachScriptFile(target, a.assetRelative(file));
                a.commit();
            }
        }
        // Lo de siempre: en segundo plano, sin parar el editor. La respuesta
        // sale al momento con el numero de la compilacion; el resultado, con
        // cpp_compile_status. Antes esperaba en el hilo principal y una
        // compilacion de mas de 120 s acababa en 504 aunque terminara bien.
        if (!args.value("sync", false)) {
            const bool already = a.cpp_scripts_.compiling();
            if (!already) a.cpp_attempted_ = a.cpp_scripts_.newestSourceTime();
            const std::uint64_t job = a.startCppCompile(" (MCP)");
            return json{{"status", "compiling"}, {"job", job}, {"already_running", already},
                        {"next", "pregunta con cpp_compile_status hasta que status sea 'done' (y done_job >= job)"}};
        }
        while (a.cpp_scripts_.compiling()) Sleep(20);
        a.cpp_scripts_.takeCompileResult();
        const scripting::CppCompileResult r = a.cpp_scripts_.compile();
        a.cpp_last_result_ = r;
        a.cpp_compile_done_job_ = ++a.cpp_compile_job_;
        a.cpp_compile_started_ = -1.0;
        const bool play_after = a.cpp_play_wait_ == EditorApp::CppPlayWait::Waiting;
        a.cpp_compile_errors_ = r.errors;
        a.cpp_attempted_ = a.cpp_scripts_.newestSourceTime();
        a.cpp_status_ = r.nothing_to_compile ? std::string()
                                             : (r.ok ? "Compilado (MCP)" : "Errores de compilacion: " + std::to_string(r.errors.size()));
        for (const scripting::ScriptError& e : r.errors) {
            std::cerr << "[C++] " << (e.file.empty() ? "" : e.file + ":" + std::to_string(e.line) + ": ") << e.message << std::endl;
        }
        if (r.ok && !r.dll.empty()) {
            a.cpp_scripts_.usePrebuilt(r.dll);
            a.cpp_scripts_.setBuildFolder(a.project_.libraryFolder() / "CppScripts");
            if (a.playing() && !r.unchanged) a.cpp_scripts_.reload();
        }
        if (play_after) {  // Play esperaba a la compilacion que se acaba de recoger
            a.cpp_play_wait_ = EditorApp::CppPlayWait::Compiled;
            a.enterPlay();
        }
        json out = cppCompileJson(r, a.cpp_scripts_);
        out["status"] = "done";
        return out;
    }
    if (name == "cpp_compile_status") {
        needProject();
        json out{{"job", a.cpp_compile_job_}, {"done_job", a.cpp_compile_done_job_},
                 {"play_pending", a.cpp_play_wait_ == EditorApp::CppPlayWait::Waiting}};
        // (Terminada pero aun sin recoger: el editor la recoge en este mismo frame.)
        if (a.cpp_scripts_.compiling() || a.cpp_compile_done_job_ < a.cpp_compile_job_) {
            out["status"] = "compiling";
            out["elapsed"] = a.cpp_compile_started_ >= 0.0 ? ImGui::GetTime() - a.cpp_compile_started_ : 0.0;
            return out;
        }
        if (!a.cpp_last_result_) {
            out["status"] = "idle";
            return out;
        }
        json result = cppCompileJson(*a.cpp_last_result_, a.cpp_scripts_);
        result.update(out);
        result["status"] = "done";
        return result;
    }
    if (name == "cpp_intellisense") {
        needProject();
        const std::filesystem::path file = a.project_.assetsFolder() / dialogs::fromUtf8(arg(args, "file"));
        if (!std::filesystem::exists(file)) throw ToolError("no existe " + arg(args, "file"));
        if (a.scriptTabFor(file) == nullptr) a.openScript(file);  // (abierto: no se vuelve a enfocar la ventana)
        EditorApp::ScriptTab* tab = a.scriptTabFor(file);
        if (tab == nullptr) throw ToolError("no se pudo abrir");
        if (args.contains("text") && args["text"].is_string()) tab->text = args["text"].get<std::string>();
        if (args.contains("cursor")) {  // -1 = al final; el campo queda activo para escribir
            const int c = args.value("cursor", -1);
            tab->set_cursor = c < 0 ? static_cast<int>(tab->text.size()) : std::min(c, static_cast<int>(tab->text.size()));
            tab->focus = true;
        }
        if (args.contains("type") && args["type"].is_string()) a.mcp_type_queue_ += args["type"].get<std::string>();
        if (args.value("format", false)) a.formatCppTab(*tab);
        if (args.contains("settings")) a.show_engine_settings_ = args.value("settings", false);
        a.ensureClangd();
        a.syncClangd(*tab);
        const double wait = args.value("wait", 20.0);
        const bool ask = args.contains("line");
        const int line = std::max(0, args.value("line", 1) - 1);
        const int column = std::max(0, args.value("column", 1) - 1);
        bool got_completion = !ask, got_hover = !ask;
        json completions = json::array();
        std::string hover;
        if (ask && a.clangd_.running()) {
            a.clangd_.completion(file, line, column, [&](std::vector<ClangdCompletion> items) {
                for (std::size_t i = 0; i < items.size() && i < 25; ++i) {
                    completions.push_back(json{{"label", items[i].label}, {"insert", items[i].insert}, {"detail", items[i].detail}, {"kind", items[i].kind}});
                }
                got_completion = true;
            });
            a.clangd_.hover(file, line, column, [&](std::string text) {
                hover = std::move(text);
                got_hover = true;
            });
        }
        const std::uint64_t start_version = a.clangd_.diagnosticsVersion();
        const auto t0 = std::chrono::steady_clock::now();
        while (a.clangd_.running() && std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() < wait) {
            a.clangd_.poll();
            if (got_completion && got_hover && a.clangd_.diagnosticsVersion() != start_version) break;
            Sleep(20);
        }
        json diagnostics = json::array();
        for (const ClangdDiagnostic& d : a.clangd_.diagnostics(file)) {
            diagnostics.push_back(json{{"line", d.line + 1}, {"column", d.column + 1}, {"severity", d.severity}, {"message", d.message}});
        }
        return json{{"running", a.clangd_.running()}, {"status", a.clangd_.status()},
                    {"clangd", dialogs::utf8(scripting::CppScriptSystem::findClangd())}, {"cpp_tab", tab->cpp},
                    {"diagnostics", diagnostics}, {"completions", completions}, {"hover", hover},
                    {"answered", json{{"completion", got_completion}, {"hover", got_hover}}},
                    {"tab", json{{"cursor", tab->cursor}, {"line", tab->line}, {"column", tab->column}, {"active", tab->was_active},
                                 {"completion_open", tab->completion_open}, {"completions", tab->completions.size()},
                                 {"first", tab->completions.empty() ? std::string() : tab->completions.front().label},
                                 {"signature_open", tab->signature_open}, {"text_size", tab->text.size()},
                                 {"text_tail", tab->text.substr(tab->text.size() > 400 ? tab->text.size() - 400 : 0)}}}};
    }
    if (name == "modeling_create") {
        needProject();
        modeling::shapes::Kind kind{};
        if (!modeling::shapes::kindFromKey(arg(args, "shape", "cube"), kind)) throw ToolError("forma desconocida: " + arg(args, "shape"));
        modeling::shapes::Params p = modeling::shapes::defaults(kind);
        p.size = readVec(args, "size", p.size);
        p.segments = args.value("segments", p.segments);
        p.rings = args.value("rings", p.rings);
        const Vec3 sub = readVec(args, "subdivisions", Vec3{static_cast<float>(p.subdivisions_x), static_cast<float>(p.subdivisions_y),
                                                          static_cast<float>(p.subdivisions_z)});
        p.subdivisions_x = std::max(1, static_cast<int>(sub.x));
        p.subdivisions_y = std::max(1, static_cast<int>(sub.y));
        p.subdivisions_z = std::max(1, static_cast<int>(sub.z));
        p.steps = args.value("steps", p.steps);
        p.thickness = args.value("thickness", p.thickness);
        p.inner_radius = args.value("inner_radius", p.inner_radius);
        p.angle = args.value("angle", p.angle);
        p.sides = args.value("solid", p.sides);
        p.smooth = args.value("smooth", p.smooth);
        if (args.contains("door") && args["door"].is_array() && args["door"].size() >= 2) {
            p.door = core::Vec2{args["door"][0].get<float>(), args["door"][1].get<float>()};
        }
        ecs::Entity e = a.createModelingShape(kind, p);
        if (args.contains("parent") && !arg(args, "parent").empty()) e.setParent(entity(arg(args, "parent")), true);
        if (args.contains("name")) e.setName(arg(args, "name"));
        if (args.contains("position")) e.setWorldPosition(readVec(args, "position", e.worldPosition()));
        if (args.contains("color")) e.get<modeling::EditableMesh>().slots[0].color = readVec(args, "color", Vec3{0.8f, 0.8f, 0.8f});
        e.get<modeling::EditableMesh>().markModified();
        a.commit();
        json j = summary(e);
        j["faces"] = e.get<modeling::EditableMesh>().mesh.faces.size();
        return j;
    }
    if (name == "modeling_convert") {
        needProject();
        ecs::Entity e = entity(arg(args, "entity"));
        if (!a.convertToEditableMesh(e, args.value("quad_angle", 2.0f)).valid()) throw ToolError("no se pudo convertir (sin Mesh Renderer o sin malla cargada)");
        json j = summary(e);
        j["faces"] = e.get<modeling::EditableMesh>().mesh.faces.size();
        return j;
    }
    if (name == "modeling_info") {
        ecs::Entity e = entity(arg(args, "entity"));
        const modeling::EditableMesh* em = e.tryGet<modeling::EditableMesh>();
        if (em == nullptr) throw ToolError("no es una malla editable (usa modeling_convert)");
        const modeling::PolyMesh& m = em->mesh;
        json faces = json::array();
        const int max_faces = args.value("max_faces", 300);
        for (std::size_t fi = 0; fi < m.faces.size() && static_cast<int>(fi) < max_faces; ++fi) {
            const modeling::Face& f = m.faces[fi];
            faces.push_back(json{{"index", fi}, {"vertices", f.v}, {"center", vec(m.faceCenter(static_cast<int>(fi)))},
                                 {"normal", vec(m.faceNormal(static_cast<int>(fi)))}, {"material", f.material}, {"smoothing", f.smoothing}});
        }
        Vec3 lo{}, hi{};
        m.bounds(lo, hi);
        json j = summary(e);
        j["vertex_count"] = m.positions.size();
        j["face_count"] = m.faces.size();
        j["edge_count"] = m.edges().size();
        j["border_edges"] = m.borderEdges().size();
        j["bounds_min"] = vec(lo);
        j["bounds_max"] = vec(hi);
        j["faces"] = faces;
        if (args.value("vertices", false)) {
            json verts = json::array();
            for (const Vec3& p : m.positions) verts.push_back(vec(p));
            j["positions"] = verts;
        }
        return j;
    }
    if (name == "modeling_edit") {
        needProject();
        ecs::Entity e = entity(arg(args, "entity"));
        modeling::EditableMesh* em = e.tryGet<modeling::EditableMesh>();
        if (em == nullptr) throw ToolError("no es una malla editable (usa modeling_convert)");
        modeling::PolyMesh& m = em->mesh;
        namespace mops = modeling::ops;
        const std::string op = arg(args, "operation");
        // Caras: indices o un selector por la normal.
        const auto faces = [&]() {
            std::vector<int> out;
            const auto it = args.find("faces");
            std::string selector = "all";
            if (it != args.end() && it->is_array()) {
                for (const json& v : *it) {
                    if (v.is_number_integer() && v.get<int>() >= 0 && static_cast<std::size_t>(v.get<int>()) < m.faces.size()) out.push_back(v.get<int>());
                }
                return out;
            }
            if (it != args.end() && it->is_string()) selector = it->get<std::string>();
            Vec3 dir{};
            if (selector == "up") dir = Vec3{0, 1, 0};
            else if (selector == "down") dir = Vec3{0, -1, 0};
            else if (selector == "front") dir = Vec3{0, 0, 1};
            else if (selector == "back") dir = Vec3{0, 0, -1};
            else if (selector == "right") dir = Vec3{1, 0, 0};
            else if (selector == "left") dir = Vec3{-1, 0, 0};
            else if (selector != "all") throw ToolError("selector de caras desconocido: " + selector);
            for (std::size_t fi = 0; fi < m.faces.size(); ++fi) {
                if (selector == "all" || core::dot(m.faceNormal(static_cast<int>(fi)), dir) > 0.9f) out.push_back(static_cast<int>(fi));
            }
            return out;
        };
        const auto edges = [&]() {
            std::vector<modeling::Edge> out;
            const auto it = args.find("edges");
            if (it != args.end() && it->is_string() && it->get<std::string>() == "border") return m.borderEdges();
            if (it != args.end() && it->is_array()) {
                for (const json& pair : *it) {
                    if (pair.is_array() && pair.size() == 2) out.push_back(modeling::Edge(pair[0].get<std::uint32_t>(), pair[1].get<std::uint32_t>()));
                }
            }
            if (out.empty()) throw ToolError("faltan las aristas ([[a,b],...] o 'border'; mira modeling_info)");
            return out;
        };
        const auto vertices = [&]() {
            std::vector<std::uint32_t> out;
            const auto it = args.find("vertices");
            if (it != args.end() && it->is_array()) {
                for (const json& v : *it) out.push_back(v.get<std::uint32_t>());
                return out;
            }
            if (args.contains("faces")) return mops::verticesOfFaces(m, faces());
            if (args.contains("edges")) return mops::verticesOfEdges(edges());
            out.resize(m.positions.size());
            for (std::size_t i = 0; i < out.size(); ++i) out[i] = static_cast<std::uint32_t>(i);
            return out;
        };
        const float amount = args.value("amount", 0.25f);
        json result;
        if (op == "extrude") {
            result["faces"] = mops::extrudeFaces(m, faces(), amount, args.value("individual", false) ? mops::ExtrudeMode::Individual : mops::ExtrudeMode::Group);
        } else if (op == "inset") {
            result["faces"] = mops::insetFaces(m, faces(), amount, args.value("individual", false));
        } else if (op == "bevel") {
            result["faces"] = mops::bevelEdges(m, edges(), amount);
        } else if (op == "subdivide") {
            result["faces"] = mops::subdivideFaces(m, faces());
        } else if (op == "connect") {
            result["edges"] = mops::connectEdges(m, edges()).size();
        } else if (op == "insert_loop") {
            result["edges"] = mops::insertEdgeLoop(m, edges().front(), args.value("t", 0.5f)).size();
        } else if (op == "subdivide_edges") {
            result["vertices"] = mops::subdivideEdges(m, edges(), args.value("cuts", 1));
        } else if (op == "bridge") {
            const std::vector<modeling::Edge> two = edges();
            if (two.size() != 2) throw ToolError("bridge necesita dos aristas de borde");
            result["face"] = mops::bridgeEdges(m, two[0], two[1]);
        } else if (op == "fill_holes") {
            result["faces"] = mops::fillHoles(m, args.contains("edges") ? edges() : std::vector<modeling::Edge>{});
        } else if (op == "merge") {
            result["face"] = mops::mergeFaces(m, faces());
        } else if (op == "delete") {
            mops::deleteFaces(m, faces());
        } else if (op == "flip") {
            mops::flipFaces(m, faces());
        } else if (op == "triangulate") {
            result["faces"] = mops::triangulateFaces(m, faces()).size();
        } else if (op == "duplicate") {
            result["faces"] = mops::duplicateFaces(m, faces());
        } else if (op == "detach") {
            modeling::PolyMesh piece = mops::detachFaces(m, faces(), true);
            ecs::Entity copy = modeling::createEditableEntity(a.world_, std::move(piece), e.name() + " (parte)", e.parent());
            copy.setWorldMatrix(e.worldMatrix());
            result["new_entity"] = summary(copy);
        } else if (op == "weld") {
            result["removed"] = mops::weldVertices(m, args.contains("vertices") || args.contains("faces") ? vertices() : std::vector<std::uint32_t>{}, args.value("amount", 0.01f));
        } else if (op == "collapse") {
            result["vertex"] = mops::collapseVertices(m, vertices());
        } else if (op == "split") {
            mops::splitVertices(m, vertices());
        } else if (op == "move" || op == "rotate" || op == "scale") {
            const std::vector<std::uint32_t> verts = vertices();
            const Vec3 v = readVec(args, "vector", op == "scale" ? Vec3{1, 1, 1} : Vec3{});
            Vec3 pivot{};
            for (const std::uint32_t i : verts) pivot += m.positions[i];
            if (!verts.empty()) pivot = pivot * (1.0f / static_cast<float>(verts.size()));
            core::Mat4 matrix = core::translate(v);
            if (op == "rotate") matrix = core::translate(pivot) * core::composeTrs(Vec3{}, ecs::quatFromEulerDegrees(v), Vec3{1, 1, 1}) * core::translate(-pivot);
            if (op == "scale") matrix = core::translate(pivot) * core::scale(v) * core::translate(-pivot);
            mops::transformVertices(m, verts, matrix);
        } else if (op == "relax") {
            mops::relax(m, args.contains("vertices") || args.contains("faces") ? vertices() : std::vector<std::uint32_t>{}, args.value("amount", 0.5f), args.value("cuts", 3));
        } else if (op == "noise") {
            mops::randomize(m, args.contains("vertices") || args.contains("faces") ? vertices() : std::vector<std::uint32_t>{}, amount, 7);
        } else if (op == "smooth") {
            mops::subdivideSmooth(m, args.value("cuts", 1));
            for (modeling::Face& f : m.faces) f.smoothing = std::max(f.smoothing, 1);
        } else if (op == "mirror") {
            const std::string axis = arg(args, "axis", "x");
            mops::mirror(m, axis == "y" ? 1 : (axis == "z" ? 2 : 0), args.value("keep", true));
        } else if (op == "conform") {
            mops::conformNormals(m);
        } else if (op == "center_pivot") {
            const Vec3 offset = mops::centerPivot(m, args.value("bottom", false));
            e.setWorldPosition(ecs::transformPoint(e.worldMatrix(), offset));
        } else if (op == "material") {
            const int slot = std::clamp(args.value("material", 0), 0, 63);
            while (static_cast<int>(em->slots.size()) <= slot) em->slots.push_back(modeling::SlotMaterial{});
            if (args.contains("color")) em->slots[static_cast<std::size_t>(slot)].color = readVec(args, "color", Vec3{0.8f, 0.8f, 0.8f});
            for (const int f : faces()) m.faces[static_cast<std::size_t>(f)].material = slot;
        } else if (op == "smoothing") {
            for (const int f : faces()) m.faces[static_cast<std::size_t>(f)].smoothing = std::max(args.value("group", 1), 0);
        } else if (op == "uv") {
            const json uv = args.value("uv", json::object());
            for (const int f : faces()) {
                modeling::FaceUv& u = m.faces[static_cast<std::size_t>(f)].uvs;
                const std::string mode = uv.value("mode", std::string(u.mode == modeling::UvMode::Planar ? "planar" : "box"));
                u.mode = mode == "planar" ? modeling::UvMode::Planar : modeling::UvMode::Box;
                const std::string fill = uv.value("fill", std::string("tile"));
                u.fill = fill == "fit" ? modeling::UvFill::Fit : (fill == "stretch" ? modeling::UvFill::Stretch : modeling::UvFill::Tile);
                if (uv.contains("scale") && uv["scale"].is_array() && uv["scale"].size() >= 2) u.scale = core::Vec2{uv["scale"][0].get<float>(), uv["scale"][1].get<float>()};
                if (uv.contains("offset") && uv["offset"].is_array() && uv["offset"].size() >= 2) u.offset = core::Vec2{uv["offset"][0].get<float>(), uv["offset"][1].get<float>()};
                u.rotation = uv.value("rotation", u.rotation);
                u.world_space = uv.value("world_space", u.world_space);
                m.faces[static_cast<std::size_t>(f)].uv.clear();
            }
        } else if (op == "boolean" || op == "combine") {
            ecs::Entity other = entity(arg(args, "other"));
            const modeling::EditableMesh* om = other.tryGet<modeling::EditableMesh>();
            if (om == nullptr) throw ToolError("'other' no es una malla editable");
            if (op == "combine") {
                mops::append(m, om->mesh, core::inverse(e.worldMatrix()) * other.worldMatrix());
                a.world_.destroy(other);
            } else {
                const std::string kind = arg(args, "op", "subtract");
                const mops::BoolOp bop = kind == "union" ? mops::BoolOp::Union : (kind == "intersect" ? mops::BoolOp::Intersect : mops::BoolOp::Subtract);
                m = mops::boolean(m, e.worldMatrix(), om->mesh, other.worldMatrix(), bop);
                other.setActive(false);
            }
        } else {
            throw ToolError("operacion desconocida: " + op);
        }
        const std::string problem = m.validate();
        if (!problem.empty()) throw ToolError("la malla quedo invalida: " + problem);
        em->markModified();
        a.modelingClearSelection();
        modeling::updateEditableMeshes(a.world_);
        a.dirty_ = true;
        a.commit();
        result["vertex_count"] = m.positions.size();
        result["face_count"] = m.faces.size();
        result["border_edges"] = m.borderEdges().size();
        return result;
    }
    if (name == "duplicate_entity") {
        const ecs::Entity e = entity(arg(args, "entity"));
        ecs::Entity copy = a.world_.duplicate(e);
        ecs::detachCopiedLinks(a.world_, copy);
        a.commit();
        return summary(copy);
    }
    if (name == "list_component_types") {
        json out = json::array();
        ecs::World scratch;
        for (const ecs::ComponentType& type : ecs::ComponentRegistry::instance().types()) {
            if (type.name == "EntityInfo" || type.name == "PrefabInstance" || type.name == "PrefabLink") continue;
            ecs::Entity x = scratch.create("x");
            if (!type.has(scratch, x.handle())) type.add(scratch, x.handle());
            const std::string defaults = ecs::componentToJson(scratch, x, type.name);
            out.push_back(json{{"name", type.name}, {"label", type.label}, {"category", type.category},
                               {"fields", defaults.empty() ? json::object() : json::parse(defaults, nullptr, false)}});
            scratch.destroy(x);
        }
        return out;
    }
    if (name == "set_component") {
        ecs::Entity e = entity(arg(args, "entity"));
        const std::string component = arg(args, "component");
        std::string error;
        // Como Unity: un BoxCollider/SphereCollider/CapsuleCollider nuevo nace
        // con la medida de la malla (los campos pasados mandan despues).
        if (const ecs::ComponentType* type = ecs::ComponentRegistry::instance().find(component);
            type != nullptr && physics::isFittableCollider(component) && !type->has(a.world_, e.handle())) {
            type->add(a.world_, e.handle());
            a.physics_.fitColliderToMesh(e, component);
        }
        if (!ecs::componentFromJson(a.world_, e, component, args.contains("values") ? args["values"].dump() : std::string("{}"), &error)) {
            throw ToolError(error);
        }
        a.commit();
        const std::string now = ecs::componentToJson(a.world_, e, component);
        return json{{"entity", e.name()}, {"component", component}, {"values", json::parse(now.empty() ? "{}" : now, nullptr, false)}};
    }
    if (name == "fit_collider") {
        ecs::Entity e = entity(arg(args, "entity"));
        if (!e.has<physics::BoxCollider>() && !e.has<physics::SphereCollider>() && !e.has<physics::CapsuleCollider>()) {
            const std::string shape = args.value("shape", std::string("box"));
            if (shape == "sphere") e.add<physics::SphereCollider>();
            else if (shape == "capsule") e.add<physics::CapsuleCollider>();
            else e.add<physics::BoxCollider>();
        }
        core::Vec3 lo{};
        core::Vec3 hi{};
        if (!a.physics_.localMeshBounds(e, lo, hi)) throw ToolError("la entidad no tiene malla (ni sus hijos)");
        physics::fitColliderToBounds(e, lo, hi);
        a.commit();
        json out{{"entity", e.name()}, {"bounds_min", {lo.x, lo.y, lo.z}}, {"bounds_max", {hi.x, hi.y, hi.z}}};
        for (const char* c : {"BoxCollider", "SphereCollider", "CapsuleCollider"}) {
            const std::string now = ecs::componentToJson(a.world_, e, c);
            if (!now.empty()) out[c] = json::parse(now, nullptr, false);
        }
        return out;
    }
    if (name == "remove_component") {
        ecs::Entity e = entity(arg(args, "entity"));
        const ecs::ComponentType* type = ecs::ComponentRegistry::instance().find(arg(args, "component"));
        if (type == nullptr || !type->has(a.world_, e.handle())) throw ToolError("la entidad no tiene ese componente");
        if (!type->removable) throw ToolError("ese componente no se puede quitar");
        type->remove(a.world_, e.handle());
        a.commit();
        return summary(e);
    }
    if (name == "select") {
        const ecs::Entity e = entity(arg(args, "entity"));
        a.selectOnly(e.uuid());
        a.revealInHierarchy(e.uuid());
        // La camara de la IA; la vista del usuario solo si se pide.
        if (args.value("focus", true)) frameSelectionWithMcpCamera();
        if (args.value("focus_editor", false)) a.focusSelection();
        return summary(e);
    }
    if (name == "set_gizmo") {
        const std::string mode = args.value("mode", std::string("move"));
        if (mode == "none") a.gizmo_ = EditorApp::GizmoOperation::None;
        else if (mode == "move") a.gizmo_ = EditorApp::GizmoOperation::Translate;
        else if (mode == "rotate") a.gizmo_ = EditorApp::GizmoOperation::Rotate;
        else if (mode == "scale") a.gizmo_ = EditorApp::GizmoOperation::Scale;
        else throw ToolError("mode debe ser none, move, rotate o scale");
        if (args.contains("local")) a.gizmo_local_ = args.value("local", false);
        if (args.contains("center")) a.gizmo_center_ = args.value("center", false);
        // Iconos, contornos y volumenes de la vista de escena (capturas limpias).
        if (args.contains("show_gizmos")) a.show_gizmos_ = args.value("show_gizmos", true);
        return json{{"ok", true}, {"show_gizmos", a.show_gizmos_}};
    }
    if (name == "paint_prefabs") {
        if (arg(args, "group").empty() && !args.contains("prefabs")) throw ToolError("pasa group o prefabs");
        if (const std::string group = arg(args, "group"); !group.empty()) {
            if (!a.loadPaintGroup(assetPath(group))) throw ToolError("no se pudo leer el grupo " + group);
        } else {
            EditorApp::PaintGroup temp;
            temp.name = args.value("name", std::string("MCP"));
            for (const json& p : args["prefabs"]) {
                const auto info = findAsset(p.is_string() ? p.get<std::string>() : std::string{});
                if (!info || info->type != assets::AssetType::Prefab) throw ToolError("no es un prefab: " + p.dump());
                EditorApp::PaintItem item;
                item.prefab = info->uuid;
                item.align = args.value("align", item.align);
                item.scale_min = args.value("scale_min", item.scale_min);
                item.scale_max = args.value("scale_max", item.scale_max);
                temp.items.push_back(item);
            }
            a.paint_group_ = std::move(temp);
            a.paint_selected_ = 0;
        }
        EditorApp::PaintBrush& b = a.paint_brush_;
        b.radius = args.value("radius", b.radius);
        b.density = args.value("density", b.density);
        b.spacing = args.value("spacing", b.spacing);
        b.max_slope = args.value("max_slope", b.max_slope);
        b.only_selected = false;
        const Vec3 center = readVec(args, "center", {});
        Vec3 point{};
        Vec3 normal{};
        if (!a.paintRaycast(center + Vec3{0.0f, 200.0f, 0.0f}, Vec3{0.0f, -1.0f, 0.0f}, 400.0f, point, normal)) {
            throw ToolError("no hay suelo con collider (o terreno) debajo del centro");
        }
        const int count = a.paintStamp(point, normal, args.value("erase", false));
        a.commit();
        return json{{args.value("erase", false) ? "removed" : "added", count},
                    {"total", static_cast<int>(a.paintedInstances(false).size())},
                    {"ground", {point.x, point.y, point.z}}};
    }
    if (name == "set_camera") {
        // La camara de la IA (la de screenshot); la vista del usuario solo con editor=true.
        aimMcpCamera(args);
        const bool editor = args.value("editor", false);
        if (editor) {
            a.scene_.placeCamera(readPosition(args, "position", {}, a.world_), readPosition(args, "target", {}, a.world_));
        }
        return json{{"ok", true}, {"moved", editor ? "mcp_camera+editor" : "mcp_camera"}};
    }

    // --- Ambiente (environment::Environment) ---
    if (name == "set_weather" || name == "set_time" || name == "set_wind" || name == "lightning_strike" ||
        name == "get_environment") {
        namespace envns = cramion::environment;
        const auto state = [&](const envns::Environment& env) {
            const envns::EnvironmentRuntime& rt = env.runtime;
            return json{{"weather", envns::presetName(envns::currentPreset(env))},
                        {"target", envns::presetName(env.weather)},
                        {"label", envns::presetLabel(envns::currentPreset(env))},
                        {"transition", rt.initialized ? rt.transition : 1.0f},
                        {"random", env.random_weather},
                        {"hours", env.time_of_day},
                        {"day", env.day},
                        {"month", env.month},
                        {"latitude", env.latitude},
                        {"time_progress", env.time_progress},
                        {"day_length", env.day_length},
                        {"season", envns::seasonName(rt.initialized ? rt.season_now : env.season)},
                        {"temperature", rt.temperature},
                        {"wind", vec(rt.wind)},
                        {"wind_speed", rt.wind_speed},
                        {"wind_direction", rt.wind_direction},
                        {"rain", rt.current.rain},
                        {"snow", rt.current.snow},
                        {"fog", rt.current.fog * env.fog_strength},
                        {"wetness", rt.wetness},
                        {"puddles", rt.puddles},
                        {"snow_cover", rt.snow_cover},
                        {"to_sun", vec(rt.to_sun)},
                        {"particles", a.renderer_.precipitationParticles()}};
        };
        if (name == "get_environment") {
            const envns::Environment* env = envns::findEnvironment(a.world_);
            if (env == nullptr) return json{{"environment", false}};
            json j = state(*env);
            j["environment"] = true;
            return j;
        }
        envns::Environment& env = envns::ensureEnvironment(a.world_);
        if (name == "set_weather") {
            if (args.contains("weather")) {
                envns::WeatherPreset preset{};
                if (!envns::presetFromName(arg(args, "weather"), preset)) {
                    throw ToolError("clima desconocido: usa Clear, Cloudy, Overcast, Foggy, LightRain, Rain, Storm, LightSnow, Snow, Blizzard o Sandstorm");
                }
                envns::setWeather(env, preset, std::max(args.value("seconds", env.transition_time), 0.0f));
            }
            if (args.contains("random")) env.random_weather = args.value("random", false);
            if (args.contains("density")) env.precipitation_density = std::clamp(args.value("density", 1.0f), 0.0f, 3.0f);
            if (args.contains("snow_cover")) envns::setSnowCover(env, args.value("snow_cover", 0.0f));
            if (args.contains("wetness") || args.contains("puddles")) {
                envns::setWetness(env, args.value("wetness", env.runtime.wetness), args.value("puddles", env.runtime.puddles));
            }
        } else if (name == "set_time") {
            if (args.contains("hours")) env.time_of_day = std::clamp(args.value("hours", 12.0f), 0.0f, 24.0f);
            if (args.contains("month")) env.month = std::clamp(args.value("month", 6), 1, 12);
            if (args.contains("day")) env.day = std::clamp(args.value("day", 21), 1, 31);
            if (args.contains("latitude")) env.latitude = std::clamp(args.value("latitude", 40.0f), -89.0f, 89.0f);
            if (args.contains("day_length")) {
                const float minutes = args.value("day_length", 0.0f);
                env.time_progress = minutes > 0.0f;
                if (minutes > 0.0f) env.day_length = std::max(minutes, 0.05f);
            }
            if (args.contains("season")) {
                const std::string season_name = arg(args, "season");
                envns::Season season{};
                if (season_name.empty() || season_name == "auto") {
                    env.season_from_date = true;
                } else if (envns::seasonFromName(season_name, season)) {
                    env.season_from_date = false;
                    env.season = season;
                } else {
                    throw ToolError("estacion desconocida: Spring, Summer, Autumn, Winter o auto");
                }
            }
            env.control_time = true;
        } else if (name == "set_wind") {
            if (args.contains("direction")) env.wind_direction = args.value("direction", 30.0f);
            if (args.contains("strength")) env.wind_strength = std::clamp(args.value("strength", 1.0f), 0.0f, 4.0f);
            if (args.contains("wander")) env.wind_wander = args.value("wander", true);
        } else {
            envns::strikeLightning(env, args.value("distance", -1.0f));
        }
        if (!a.playing()) a.commit();
        return state(env);
    }

    if (name == "list_assets") {
        const std::string type_filter = arg(args, "type");
        std::filesystem::path folder = a.project_.assetsFolder();
        if (args.contains("folder") && !arg(args, "folder").empty()) folder = assetPath(arg(args, "folder"));
        json list = json::array();
        for (const assets::AssetInfo& info : a.database_->all()) {
            if (info.path.empty()) continue;
            const std::string type = assets::assetTypeName(info.type);
            if (!type_filter.empty()) {
                static const std::map<std::string, assets::AssetType> names = {
                    {"Model", assets::AssetType::Model}, {"Environment", assets::AssetType::Environment},
                    {"Scene", assets::AssetType::Scene}, {"Material", assets::AssetType::Material},
                    {"Prefab", assets::AssetType::Prefab}, {"AnimatorController", assets::AssetType::AnimatorController},
                    {"AnimationClip", assets::AssetType::AnimationClip}, {"StateMachine", assets::AssetType::StateMachine}};
                const auto it = names.find(type_filter);
                if (it != names.end() && it->second != info.type) continue;
            }
            const std::string rel = a.assetRelative(info.path);
            // Sin carpeta: todo (assetRelative de la raiz no da "" en todos los proyectos).
            const std::string folder_rel = folder == a.project_.assetsFolder() ? std::string() : a.assetRelative(folder);
            if (!folder_rel.empty() && rel.rfind(folder_rel, 0) != 0) continue;
            list.push_back(json{{"name", info.name}, {"type", type}, {"path", rel}, {"uuid", info.uuid.toString()}});
        }
        json files = json::array();
        std::error_code ec;
        int budget = 800;
        for (auto it = std::filesystem::recursive_directory_iterator(folder, ec);
             !ec && it != std::filesystem::recursive_directory_iterator() && budget > 0; it.increment(ec)) {
            if (!it->is_regular_file(ec)) continue;
            const std::string ext = it->path().extension().string();
            if (ext == ".crdata" || ext == ".crscene" || ext == ".crmat" || ext == ".crprefab" || ext == ".tmp") continue;
            files.push_back(a.assetRelative(it->path()));
            --budget;
        }
        return json{{"assets", list}, {"files", files}};
    }
    if (name == "read_file") {
        const std::filesystem::path file = assetPath(arg(args, "path"));
        std::error_code ec;
        if (!std::filesystem::is_regular_file(file, ec)) throw ToolError("no existe " + arg(args, "path"));
        if (std::filesystem::file_size(file, ec) > (2u << 20)) throw ToolError("archivo demasiado grande (o binario)");
        return readText(file);
    }
    if (name == "write_file") {
        const std::filesystem::path file = assetPath(arg(args, "path"));
        std::filesystem::create_directories(file.parent_path());
        std::ofstream(file, std::ios::binary | std::ios::trunc) << arg(args, "content");
        afterWrite(file);
        json out{{"written", a.assetRelative(file)}};
        if (file.extension() == assets::kSurfaceShaderExtension && a.sync_) {
            a.sync_->surfaceShader(a.assetRelative(file));
            const std::string error = a.sync_->surfaceShaderError(a.assetRelative(file));
            if (!error.empty()) out["shader_error"] = error;
        }
        return out;
    }
    if (name == "delete_file") {
        std::filesystem::path file = assetPath(arg(args, "path"));
        std::error_code ec;
        if (const auto info = findAsset(arg(args, "path")); info && !info->path.empty()) {
            // La ruta del asset tal como la tiene el proyecto (sus pestanas y lo
            // cargado se reconocen por ella); por UUID o por nombre solo si la
            // ruta no existe: una carpeta "Texturas" no se cambia por un
            // Texturas.png de otro sitio.
            std::error_code same;
            if (!std::filesystem::exists(file, ec) || std::filesystem::equivalent(info->path, file, same)) file = info->path;
        }
        if (!std::filesystem::exists(file, ec)) throw ToolError("no existe " + arg(args, "path"));
        // La carpeta Assets entera no ("." o "Assets/" la nombraban).
        if (std::filesystem::equivalent(file, a.project_.assetsFolder(), ec)) throw ToolError("no se borra la carpeta Assets entera");
        if (args.value("ask", false)) {  // la ventana de confirmar del editor (como Supr)
            a.requestDelete({file});
            return json{{"asking", arg(args, "path")}};
        }
        // Borrado seguro: si algo de fuera lo usa, error con la lista (force: igualmente).
        if (!args.value("force", false)) {
            if (const std::shared_ptr<const assets::AssetDependencyGraph> graph = a.freshAssetGraph(/*rescan=*/true)) {
                // (Vacia seria "todo Assets": nada de fuera y se borraba sin mirar.)
                const std::string relative = graph->relative(file);
                if (relative.empty()) throw ToolError("no se pudo ver quien usa " + arg(args, "path") + " (force=true para borrarlo igualmente)");
                const std::vector<assets::ExternalReference> refs = graph->externalReferences({relative});
                if (!refs.empty()) {
                    std::string list;
                    for (std::size_t i = 0; i < refs.size() && i < 12; ++i) {
                        list += "\n  " + refs[i].user + " usa " + refs[i].target + " (" + assets::dependencyKindName(refs[i].kind) + ")";
                    }
                    if (refs.size() > 12) list += "\n  ... y " + std::to_string(refs.size() - 12) + " mas";
                    throw ToolError("no se borra " + arg(args, "path") + ": lo usan " + std::to_string(refs.size()) +
                                    " referencia(s) del proyecto (force=true para borrar igualmente, ask=true para preguntar en el editor):" + list);
                }
            }
        }
        // Lo mismo que Borrar en el editor: cierra sus pestanas, carpetas con todo, a la Papelera.
        a.deletePaths({file});
        if (std::filesystem::exists(file, ec)) throw ToolError("no se pudo borrar " + arg(args, "path"));
        return json{{"deleted", arg(args, "path")}};
    }
    if (name == "create_script") {
        needProject();
        const std::string script = safeName(arg(args, "name"));
        const std::filesystem::path file = a.project_.assetsFolder() / "Scripts" / dialogs::fromUtf8(script + ".cpp");
        std::filesystem::create_directories(file.parent_path());
        if (args.contains("code")) {
            std::ofstream(file, std::ios::binary | std::ios::trunc) << arg(args, "code");
        } else {
            std::ofstream(file.parent_path() / dialogs::fromUtf8(script + ".h"), std::ios::binary | std::ios::trunc)
                << scripting::cppScriptHeaderTemplate(script);
            std::ofstream(file, std::ios::binary | std::ios::trunc) << scripting::cppScriptTemplate(script);
        }
        afterWrite(file);
        a.cpp_last_check_ = -10.0;  // el editor lo compila ya
        json out{{"path", a.assetRelative(file)}};
        if (args.contains("attach_to")) {
            ecs::Entity e = entity(arg(args, "attach_to"));
            a.attachScriptFile(e, a.assetRelative(file));
            a.commit();
            out["attached_to"] = e.name();
        }
        return out;
    }
    if (name == "create_shader") {
        const std::string shader = safeName(arg(args, "name"));
        const std::filesystem::path file =
            a.project_.assetsFolder() / "Shaders" / dialogs::fromUtf8(shader + assets::kSurfaceShaderExtension);
        std::filesystem::create_directories(file.parent_path());
        std::ofstream(file, std::ios::binary | std::ios::trunc)
            << (args.contains("code") ? arg(args, "code") : assets::surfaceShaderTemplate(shader));
        afterWrite(file);
        const std::string rel = a.assetRelative(file);
        json out{{"path", rel}};
        if (a.sync_) {
            a.sync_->surfaceShader(rel);
            const std::string error = a.sync_->surfaceShaderError(rel);
            out["compiled"] = error.empty();
            if (!error.empty()) out["error"] = error;
        }
        return out;
    }
    if (name == "create_material") {
        assets::MaterialAsset m;
        if (const std::string image = arg(args, "from_image"); !image.empty()) {
            m = assets::materialFromImage(a.project_.assetsFolder(), image.rfind("Assets/", 0) == 0 ? image.substr(7) : image);
        }
        if (args.contains("color") && args["color"].is_array() && args["color"].size() >= 3) {
            const json& c = args["color"];
            m.base_color = core::Vec4{c[0].get<float>(), c[1].get<float>(), c[2].get<float>(), c.size() > 3 ? c[3].get<float>() : 1.0f};
        }
        m.metallic = args.value("metallic", m.metallic);
        m.roughness = args.value("roughness", m.roughness);
        if (args.contains("emissive")) m.emissive = readVec(args, "emissive", {});
        m.emissive_intensity = args.value("emissive_intensity", m.emissive_intensity);
        const auto texture = [&](const char* key, std::string& target) {
            if (std::string path = arg(args, key); !path.empty()) {
                if (path.rfind("Assets/", 0) == 0) path = path.substr(7);
                target = path;
            }
        };
        texture("albedo_texture", m.albedo);
        texture("normal_texture", m.normal);
        texture("roughness_texture", m.roughness_map);
        texture("occlusion_texture", m.occlusion);
        texture("height_texture", m.height_map);
        texture("cavity_texture", m.cavity_map);
        texture("specular_texture", m.specular_map);
        texture("gloss_texture", m.gloss_map);
        m.height_scale = args.value("height_scale", m.height_scale);
        if (arg(args, "relief") == "tessellation") m.relief = assets::ReliefMode::Tessellation;
        m.tessellation_density = std::clamp(args.value("tessellation_density", m.tessellation_density), 1.0f, 64.0f);
        m.parallax_shadows = args.value("parallax_shadows", m.parallax_shadows);
        m.close_detail = std::clamp(args.value("close_detail", m.close_detail), 0.0f, 1.875f);
        if (args.contains("shading")) m.shading = assets::shadingModelFromKey(arg(args, "shading"));
        const auto unit = [&](const char* key, float& value, float lo, float hi) {
            if (args.contains(key) && args[key].is_number()) value = std::clamp(args[key].get<float>(), lo, hi);
        };
        unit("specular_tint", m.specular_tint, 0.0f, 1.0f);
        unit("clearcoat", m.clearcoat, 0.0f, 1.0f);
        unit("clearcoat_roughness", m.clearcoat_roughness, 0.0f, 1.0f);
        unit("sheen", m.sheen, 0.0f, 1.0f);
        unit("sheen_tint", m.sheen_tint, 0.0f, 1.0f);
        unit("subsurface", m.subsurface, 0.0f, 1.0f);
        unit("translucency", m.translucency, 0.0f, 1.0f);
        unit("subsurface_thickness", m.subsurface_thickness, 0.01f, 0.3f);
        unit("anisotropy", m.anisotropy, 0.0f, 1.0f);
        unit("anisotropy_rotation", m.anisotropy_rotation, 0.0f, 180.0f);
        unit("ior", m.ior, 1.0f, 2.5f);
        unit("transmission_thickness", m.transmission_thickness, 0.0f, 0.2f);
        unit("hair_shift", m.hair_shift, 0.0f, 1.0f);
        unit("hair_secondary", m.hair_secondary, 0.0f, 1.0f);
        if ((!m.roughness_map.empty() || !m.gloss_map.empty()) && !args.contains("roughness")) m.roughness = 1.0f;
        if (args.value("transparent", false)) m.mode = assets::MaterialMode::Transparent;
        if (args.contains("tiling") && args["tiling"].is_array() && args["tiling"].size() >= 2) {
            m.tiling = core::Vec2{args["tiling"][0].get<float>(), args["tiling"][1].get<float>()};
        }
        m.shader = arg(args, "shader");
        if (m.shader.rfind("Assets/", 0) == 0) m.shader = m.shader.substr(7);
        if (args.contains("shader_values") && args["shader_values"].is_object()) {
            for (const auto& [key, v] : args["shader_values"].items()) {
                core::Vec4 value{};
                if (v.is_number()) value.x = v.get<float>();
                else if (v.is_array()) {
                    float* out = &value.x;
                    for (std::size_t i = 0; i < v.size() && i < 4; ++i) out[i] = v[i].get<float>();
                }
                m.shader_values[key] = value;
            }
        }
        const std::filesystem::path file = a.project_.assetsFolder() / "Materials" / dialogs::fromUtf8(safeName(arg(args, "name")) + ".crmat");
        std::string error;
        if (!assets::saveMaterial(m, file, &error)) throw ToolError(error);
        afterWrite(file);
        json out{{"path", a.assetRelative(file)}, {"uuid", m.uuid.toString()}};
        if (!m.shader.empty() && a.sync_) {
            a.sync_->surfaceShader(m.shader);
            const std::string shader_error = a.sync_->surfaceShaderError(m.shader);
            if (!shader_error.empty()) out["shader_error"] = shader_error;
        }
        return out;
    }
    if (name == "inspect_asset") {
        const auto info = findAsset(arg(args, "asset"));
        if (!info) throw ToolError("no existe el asset " + arg(args, "asset"));
        a.inspected_material_ = {};
        a.inspected_render_texture_ = {};
        a.inspected_model_ = {};
        if (info->type == assets::AssetType::Material) a.inspected_material_ = info->uuid;
        else if (info->type == assets::AssetType::RenderTexture) a.inspected_render_texture_ = info->uuid;
        else if (info->type == assets::AssetType::Model) {
            a.inspected_model_ = info->uuid;  // sus ajustes de importacion
            a.inspected_model_active_ = a.active_;
        } else throw ToolError("el Inspector muestra materiales, Render Textures y modelos (importacion)");
        a.focus_inspector_ = true;
        return json{{"asset", info->name}, {"type", assets::assetTypeName(info->type)}};
    }
    if (name == "assign_material") {
        ecs::Entity e = entity(arg(args, "entity"));
        const auto info = findAsset(arg(args, "material"));
        if (!info || info->type != assets::AssetType::Material) throw ToolError("no existe el material " + arg(args, "material"));
        if (!a.applyMaterial(e, info->uuid, args.value("slot", -1))) throw ToolError("la entidad no tiene malla donde poner el material");
        a.commit();
        return json{{"entity", e.name()}, {"material", info->name}};
    }
    if (name == "extract_clips") {
        const auto info = findAsset(arg(args, "model"));
        if (!info || info->type != assets::AssetType::Model) throw ToolError("no existe el modelo " + arg(args, "model"));
        const auto model = assets::AssetManager::readModel(info->uuid, info->path, info->name);
        const asset::ModelData* animated = nullptr;
        if (model) {
            for (const auto& part : model->parts) {
                if (part && !part->animations.empty()) {
                    animated = part.get();
                    break;
                }
            }
        }
        if (animated == nullptr) throw ToolError(model ? "el modelo no tiene animaciones" : "no se pudo leer el modelo");
        const std::filesystem::path folder = args.contains("folder") ? a.project_.assetsFolder() / dialogs::fromUtf8(arg(args, "folder"))
                                                                      : info->path.parent_path();
        std::error_code ec;
        std::filesystem::create_directories(folder, ec);
        const std::string base = arg(args, "name");
        json clips = json::array();
        for (std::size_t i = 0; i < animated->animations.size(); ++i) {
            const asset::AnimationClip& clip = animated->animations[i];
            std::string file = base.empty() ? clip.name : base;
            if (!base.empty() && animated->animations.size() > 1) file += "_" + std::to_string(i + 1);
            const std::filesystem::path path = folder / dialogs::fromUtf8(file + ".cranim");
            std::string error;
            if (!ecs::saveAnimationClip(*animated, clip, path, &error)) throw ToolError("no se pudo extraer " + clip.name + ": " + error);
            clips.push_back(json{{"path", dialogs::utf8(std::filesystem::relative(path, a.project_.assetsFolder(), ec))},
                                 {"animation", clip.name}, {"duration", clip.duration}});
        }
        a.refreshDatabase();
        return json{{"clips", clips}};
    }
    if (name == "create_model_materials") {
        std::vector<Uuid> models;
        if (args.contains("models") && args["models"].is_array()) {
            for (const json& m : args["models"]) {
                const auto info = findAsset(m.is_string() ? m.get<std::string>() : std::string());
                if (!info || info->type != assets::AssetType::Model) throw ToolError("no existe el modelo " + m.dump());
                models.push_back(info->uuid);
            }
        }
        if (args.contains("folder")) {
            const std::filesystem::path folder = (a.project_.assetsFolder() / dialogs::fromUtf8(arg(args, "folder"))).lexically_normal();
            const std::string prefix = dialogs::utf8(folder);
            for (const assets::AssetInfo& info : a.database_->all()) {
                if (info.type != assets::AssetType::Model || info.path.empty()) continue;
                if (dialogs::utf8(info.path.lexically_normal()).rfind(prefix, 0) == 0) models.push_back(info.uuid);
            }
        }
        if (models.empty()) throw ToolError("ningun modelo (pasa 'models' o 'folder')");
        a.createModelMaterials(models);
        return json{{"models", models.size()}, {"note", "el resumen esta en get_console ([Materiales])"}};
    }
    if (name == "reimport_model") {
        const auto info = findAsset(arg(args, "asset"));
        if (!info || info->type != assets::AssetType::Model) throw ToolError("no existe el modelo " + arg(args, "asset"));
        if (!a.startReimport(info->uuid)) throw ToolError("no se pudo empezar (ya se esta reimportando o no hay proyecto)");
        return json{{"started", true}, {"model", info->name}};
    }
    if (name == "graphics_settings") {
        gfx::GraphicsSettings g = a.renderer_.graphicsSettings();
        bool changed = false;
        if (args.contains("adaptive")) { g.adaptive = args["adaptive"].get<bool>(); changed = true; }
        if (args.contains("target_fps")) { g.target_fps = args["target_fps"].get<float>(); changed = true; }
        if (args.contains("upscaler")) {
            static constexpr const char* kNames[] = {"off", "taa", "fsr1", "fsr3", "dlss"};
            const std::string v = arg(args, "upscaler");
            bool found = false;
            for (int i = 0; i < 5; ++i) {
                if (v == kNames[i]) {
                    g.upscaler = static_cast<gfx::Upscaler>(i);
                    found = true;
                }
            }
            if (!found) throw ToolError("upscaler: off, taa, fsr1, fsr3 o dlss");
            changed = true;
        }
        if (args.contains("resolution")) {
            static constexpr const char* kNames[] = {"native", "quality", "balanced", "performance", "ultra_performance"};
            const std::string v = arg(args, "resolution");
            bool found = false;
            for (int i = 0; i < 5; ++i) {
                if (v == kNames[i]) {
                    g.quality = static_cast<gfx::UpscaleQuality>(i);
                    found = true;
                }
            }
            if (!found) throw ToolError("resolution: native, quality, balanced, performance o ultra_performance");
            changed = true;
        }
        if (args.contains("sharpness")) { g.sharpness = std::clamp(args["sharpness"].get<float>(), 0.0f, 1.0f); changed = true; }
        if (args.contains("shadow_resolution")) { g.shadow_resolution = args["shadow_resolution"].get<int>(); changed = true; }
        if (args.contains("shadow_distance")) {
            const float distance = args["shadow_distance"].get<float>();
            g.shadow_distance = distance > 0.0f ? std::clamp(distance, 40.0f, 1000.0f) : 0.0f;
            changed = true;
        }
        if (args.contains("far_shadows")) { g.far_shadows = args["far_shadows"].get<bool>(); changed = true; }
        if (args.contains("virtual_geometry")) { g.virtual_geometry = args["virtual_geometry"].get<bool>(); changed = true; }
        if (args.contains("virtual_pixel_error")) {
            g.virtual_pixel_error = std::clamp(args["virtual_pixel_error"].get<float>(), 0.25f, 8.0f);
            changed = true;
        }
        if (args.contains("texture_max_size")) { g.texture_max_size = args["texture_max_size"].get<int>(); changed = true; }
        if (args.contains("texture_filtering")) {
            int samples = std::clamp(args["texture_filtering"].get<int>(), 0, 16);
            if (samples > 1) {
                int p = 1;
                while (p * 2 <= samples) p *= 2;  // potencias de dos (lo que dan las GPU)
                samples = p;
            }
            g.texture_filtering = samples;
            changed = true;
        }
        if (args.contains("texture_lod_bias")) {
            g.texture_lod_bias = std::clamp(args["texture_lod_bias"].get<float>(), -1.0f, 2.0f);
            changed = true;
        }
        if (args.contains("texture_detail")) {
            g.texture_detail = std::clamp(args["texture_detail"].get<float>(), 0.0f, 2.0f);
            changed = true;
        }
        if (args.contains("pipeline")) {
            gfx::RenderPipeline pipeline = gfx::RenderPipeline::Realistic;
            if (!gfx::renderPipelineFromName(arg(args, "pipeline"), pipeline)) throw ToolError("pipeline: realistic o psx");
            ecs::setRenderPipeline(pipeline);
            changed = true;
        }
        if (args.contains("psx")) {
            for (const auto& [key, value] : args["psx"].items()) {
                const ecs::PsxKnob* knob = ecs::findPsxKnob("psx_" + key);
                if (knob == nullptr) {
                    std::string known;
                    for (const ecs::PsxKnob& k : ecs::psxKnobs()) known += (known.empty() ? "" : ", ") + std::string(k.key + 4);
                    throw ToolError("psx: no existe '" + key + "'; hay: " + known);
                }
                std::string error;
                if (!knob->value->fromString(value.is_string() ? value.get<std::string>() : value.dump(), &error)) {
                    throw ToolError("psx." + key + ": " + error);
                }
            }
            changed = true;
        }
        if (changed) {
            a.renderer_.setGraphicsSettings(g);
            a.saveGraphicsSettings();
        }
        if (args.contains("path_tracing")) a.renderer_.setPathTracingEnabled(args["path_tracing"].get<bool>());
        if (args.contains("path_tracing_bounces")) {
            a.renderer_.setPathTracingBounces(static_cast<std::uint32_t>(std::max(args["path_tracing_bounces"].get<int>(), 1)));
        }
        if (args.contains("path_tracing_samples")) {
            a.renderer_.setPathTracingMaxSamples(static_cast<std::uint32_t>(std::max(args["path_tracing_samples"].get<int>(), 1)));
        }
        if (args.contains("path_tracing_realtime")) {
            const bool wanted = args["path_tracing_realtime"].get<bool>();
            if (wanted && !a.renderer_.pathTracingRealtimeSupported()) {
                throw ToolError("path tracing en tiempo real no disponible: " + a.renderer_.pathTracingRealtimeStatus());
            }
            a.renderer_.setPathTracingRealtimeEnabled(wanted);
        }
        if (args.contains("path_tracing_realtime_bounces")) {
            a.renderer_.setPathTracingRealtimeBounces(
                static_cast<std::uint32_t>(std::clamp(args["path_tracing_realtime_bounces"].get<int>(), 1, 8)));
        }
        if (args.contains("path_tracing_realtime_samples")) {
            a.renderer_.setPathTracingRealtimeSamples(
                static_cast<std::uint32_t>(std::clamp(args["path_tracing_realtime_samples"].get<int>(), 1, 4)));
        }
        if (args.contains("path_tracing_sun_angle")) {
            a.renderer_.setPathTracingSunAngle(args["path_tracing_sun_angle"].get<float>());
        }
        json j = budgetJson(a.renderer_);
        j["pipeline"] = gfx::renderPipelineName(ecs::renderPipeline());
        for (const ecs::PsxKnob& knob : ecs::psxKnobs()) {
            const std::string text = knob.value->toString();
            j["psx"][knob.key + 4] = knob.value->type() == cvar::Type::String ? json(text) : json::parse(text, nullptr, false);
        }
        j["path_tracing_realtime"] = json{{"enabled", a.renderer_.pathTracingRealtimeEnabled()},
                                          {"active", a.renderer_.pathTracingRealtimeActive()},
                                          {"supported", a.renderer_.pathTracingRealtimeSupported()},
                                          {"status", a.renderer_.pathTracingRealtimeStatus()},
                                          {"bounces", a.renderer_.pathTracingRealtimeBounces()},
                                          {"samples", a.renderer_.pathTracingRealtimeSamples()},
                                          {"sun_angle", a.renderer_.pathTracingSunAngle()}};
        j["path_tracing"] = json{{"enabled", a.renderer_.pathTracingEnabled()},
                                 {"active", a.renderer_.pathTracingActive()},
                                 {"supported", a.renderer_.rayTracingSupported()},
                                 {"samples", a.renderer_.pathTracingSamples()},
                                 {"max_samples", a.renderer_.pathTracingMaxSamples()},
                                 {"bounces", a.renderer_.pathTracingBounces()}};
        j["shadow_resolution"] = a.renderer_.shadowResolution();
        j["shadow_resolution_setting"] = g.shadow_resolution;
        j["shadow_distance_setting"] = g.shadow_distance;
        j["far_shadows"] = g.far_shadows;
        j["virtual_geometry"] = g.virtual_geometry;
        j["virtual_geometry_supported"] = a.renderer_.virtualGeometrySupported();
        j["virtual_pixel_error"] = g.virtual_pixel_error;
        {
            json maps = json::array();
            for (std::uint32_t i = 0; i < scene::kShadowCascadeCount; ++i) {
                const scene::ShadowCascade& c = a.renderer_.shadowCascades().cascade(i);
                maps.push_back(json{{"to", c.split_distance}, {"texel", c.texel_world_size}});
            }
            for (std::uint32_t i = 0; i < a.renderer_.farShadowLevelCount(); ++i) {
                const scene::FarShadowLevel& level = a.renderer_.farShadowLevel(i);
                maps.push_back(json{{"to", level.radius}, {"texel", level.texel_world_size}, {"far", true}});
            }
            j["shadow_maps"] = maps;
        }
        j["texture_filtering_setting"] = g.texture_filtering;
        j["texture_filtering"] = a.renderer_.textureFiltering().anisotropy;
        j["texture_filtering_max"] = a.renderer_.maxTextureAnisotropy();
        j["texture_lod_bias"] = g.texture_lod_bias;
        j["texture_detail"] = g.texture_detail;
        {
            static constexpr const char* kNames[] = {"off", "taa", "fsr1", "fsr3", "dlss"};
            const vk::Extent2D render = a.renderer_.renderExtent();
            const vk::Extent2D output = a.renderer_.sceneExtent();
            j["upscaler"] = kNames[static_cast<int>(a.renderer_.graphicsSettings().upscaler)];
            j["upscaler_active"] = kNames[static_cast<int>(a.renderer_.activeUpscaler())];
            j["upscaler_status"] = a.renderer_.upscalerStatus();
            j["fsr3_supported"] = a.renderer_.fsr3Supported();
            j["dlss_supported"] = a.renderer_.dlssSupported();
            j["render_size"] = json{render.width, render.height};
            j["output_size"] = json{output.width, output.height};
        }
        return j;
    }
    if (name == "profiler") {
        const std::string action = args.value("action", std::string("stats"));
        if (action == "capture") {
            const int frames = args.value("frames", 600);
            const std::filesystem::path file =
                prof::captureFolder() / ("captura_" + std::to_string(prof::frameIndex()) + ".crtrace");
            std::string error;
            if (!prof::saveTrace(file, frames, &error)) throw ToolError(error);
            return json{{"file", dialogs::utf8(file)}, {"frames", frames},
                        {"hint", "Abrelo en ui.perfetto.dev o chrome://tracing"}};
        }
        const int frames = args.value("frames", 120);
        std::vector<prof::ZoneStats> zones = prof::stats(frames);
        std::sort(zones.begin(), zones.end(), [](const auto& x, const auto& y) { return x.avg_ms > y.avg_ms; });
        json zl = json::array();
        const int top = args.value("top", 20);
        for (int i = 0; i < std::min(top, static_cast<int>(zones.size())); ++i) {
            const prof::ZoneStats& z = zones[static_cast<std::size_t>(i)];
            zl.push_back(json{{"zone", z.path}, {"avg_ms", z.avg_ms}, {"self_ms", z.self_ms}, {"p95_ms", z.p95_ms},
                              {"max_ms", z.max_ms}, {"calls", z.calls}, {"thread", z.thread}});
        }
        json cl = json::array();
        for (const prof::CounterStats& c : prof::counters(frames)) {
            cl.push_back(json{{"counter", c.name}, {"last", c.last}, {"avg", c.avg}, {"max", c.max}});
        }
        const prof::FrameSummary s = prof::summary(300);
        return json{{"enabled", prof::enabled()},
                    {"frame", {{"avg_ms", s.avg_ms}, {"p50_ms", s.p50_ms}, {"p95_ms", s.p95_ms}, {"p99_ms", s.p99_ms},
                               {"max_ms", s.max_ms}, {"hitches", s.hitches}}},
                    {"zones", zl},
                    {"counters", cl},
                    {"last_hitch_capture", dialogs::utf8(prof::lastHitchCapture())}};
    }
    if (name == "performance_stats") {
        json passes = json::array();
        for (const gfx::GpuTiming& t : a.renderer_.gpuProfiler().timings()) {
            passes.push_back(json{{"pass", t.name}, {"ms", t.milliseconds}});
        }
        const gfx::VoxelStats vs = a.renderer_.voxelStats();
        const json voxels{{"sections", vs.sections},           {"visible", vs.visible},
                          {"quads", vs.quads},                 {"far_sections", vs.far_sections},
                          {"far_quads", vs.far_quads},         {"enclosed_sections", vs.enclosed_sections},
                          {"enclosed_quads", vs.enclosed_quads}, {"pending_uploads", vs.pending_uploads}};
        return json{{"fps", a.profiler_overlay_.fps()},
                    {"voxels", voxels},
                    {"cpu_ms", a.profiler_overlay_.cpuMilliseconds()},
                    {"gpu_ms", a.renderer_.gpuProfiler().totalMilliseconds()},
                    {"gpu_passes", passes},
                    {"actors", a.scene_.actors().size()},
                    {"models", a.scene_.models().size()},
                    {"entities", a.world_.entityCount()},
                    {"triangles", a.renderer_.triangleCount()},
                    {"visible_submeshes", a.renderer_.visibleSubmeshes()},
                    {"material_batches", a.renderer_.batchCount()},
                    {"shadow_draw_calls", a.renderer_.shadowDrawCalls()},
                    {"lod_triangles", a.renderer_.lodTriangles()},
                    {"lod_actors", a.renderer_.lodActors()},
                    {"virtual_geometry", virtualGeometryJson(a.renderer_)},
                    {"culled_small_actors", a.renderer_.culledSmallActors()},
                    {"shadow_resolution", a.renderer_.shadowResolution()},
                    {"render_extent", json::array({a.renderer_.renderExtent().width, a.renderer_.renderExtent().height})},
                    {"exposure", a.renderer_.currentExposure()},
                    {"scene_luminance", a.renderer_.measuredLuminance()},
                    {"budget", budgetJson(a.renderer_)}};
    }
    if (name == "import_file") {
        const std::filesystem::path source = dialogs::fromUtf8(arg(args, "path"));
        std::error_code ec;
        if (!std::filesystem::is_regular_file(source, ec)) throw ToolError("no existe el archivo " + arg(args, "path"));
        const std::filesystem::path target = assetPath(arg(args, "folder", "Models"));
        std::filesystem::create_directories(target);
        const assets::ImportResult result = assets::importAny(source, target);
        if (!result.ok) throw ToolError("no se pudo importar: " + result.message);
        a.refreshDatabase();
        return json{{"name", result.info.name}, {"uuid", result.info.uuid.toString()}, {"type", assets::assetTypeName(result.info.type)},
                    {"path", a.assetRelative(result.info.path)}};
    }
    if (name == "ground_height") {
        // x, z locales al origen flotante; con absolute=true, absolutas.
        float y = 0.0f;
        const bool absolute = wantsAbsolute(args);
        float x = args.value("x", 0.0f);
        float z = args.value("z", 0.0f);
        if (absolute) {
            const Vec3 local = a.world_.local(ecs::DVec3{args.value("x", 0.0), 0.0, args.value("z", 0.0)});
            x = local.x;
            z = local.z;
        }
        json j{{"found", false}, {"x", x}, {"z", z}, {"origin", originJson(a.world_)}};
        if (!a.groundHeightAt(x, z, y)) return j;
        j["found"] = true;
        j["y"] = y;
        if (absolute) j["y_absolute"] = a.world_.origin().y + static_cast<double>(y);
        return j;
    }
    if (name == "fluid_create") {
        static const std::map<std::string, int> kinds = {{"faucet", 0}, {"block", 1}, {"honey", 2}, {"lava", 3},
                                                         {"world", 4},  {"drain", 5}, {"tank", 6}};
        const auto it = kinds.find(arg(args, "kind", "faucet"));
        if (it == kinds.end()) throw ToolError("kind desconocido: " + arg(args, "kind"));
        bool had_world = false;
        for (const entt::entity h : a.world_.registry().view<fluid::FluidWorld>()) {
            (void)h;
            had_world = true;
            break;
        }
        ecs::Entity e = a.createFluidEntity(it->second);
        if (!e.valid()) throw ToolError("no se pudo crear");
        // Lo creado (y sus hijos) se mueve; si esta llamada creo tambien el
        // FluidWorld, el dominio va con ello (un mundo que ya habia, no).
        if (args.contains("position")) {
            const Vec3 before = e.worldPosition();
            const Vec3 p = readVec(args, "position", before);
            e.setWorldPosition(p);
            if (!had_world && !e.has<fluid::FluidWorld>()) {
                for (const entt::entity h : a.world_.registry().view<fluid::FluidWorld>()) {
                    ecs::Entity w = a.world_.wrap(h);
                    w.setWorldPosition(w.worldPosition() + (p - before));
                    break;
                }
            }
        }
        if (args.contains("fluid") && e.has<fluid::FluidEmitter>()) {
            const int t = fluid::fluidTypeFromName(arg(args, "fluid"));
            if (t < 0) throw ToolError("liquido desconocido: " + arg(args, "fluid"));
            e.get<fluid::FluidEmitter>().fluid = static_cast<fluid::FluidType>(t);
        }
        if (args.contains("emitter_fields") && e.has<fluid::FluidEmitter>()) {
            applyComponents(e, json{{"FluidEmitter", args["emitter_fields"]}});
        }
        if (args.contains("world_fields")) {
            ecs::Entity w = e.has<fluid::FluidWorld>() ? e : ecs::Entity{};
            if (!w.valid()) {
                for (const entt::entity h : a.world_.registry().view<fluid::FluidWorld>()) {
                    w = a.world_.wrap(h);
                    break;
                }
            }
            if (w.valid()) applyComponents(w, json{{"FluidWorld", args["world_fields"]}});
        }
        a.commit();
        json j = summary(e);
        for (const entt::entity h : a.world_.registry().view<fluid::FluidWorld>()) {
            const ecs::Entity w = a.world_.wrap(h);
            j["fluid_world"] = w.name();
            j["domain_center"] = vec(w.worldPosition());
            j["domain_size"] = vec(w.get<fluid::FluidWorld>().size);
            j["simulate_in_editor"] = w.get<fluid::FluidWorld>().simulate_in_editor;
            break;
        }
        return j;
    }
    if (name == "fluid_spawn") {
        fluid::FluidSystem& f = a.fluids_;
        const int t = fluid::fluidTypeFromName(arg(args, "fluid", "water"));
        if (t < 0) throw ToolError("liquido desconocido: " + arg(args, "fluid"));
        const int count = std::clamp(args.value("count", 1000), 1, static_cast<int>(gfx::FluidPass::kMaxParticles));
        f.spawn(readVec(args, "position", {}), count, static_cast<fluid::FluidType>(t), readVec(args, "velocity", {}),
                args.value("radius", 0.0f), args.value("lifetime", 0.0f));
        return json{{"queued", count},
                    {"note", a.playing() || fluid::FluidSystem::previewInEditor(a.world_)
                                 ? "se simula"
                                 : "fuera de Play y sin 'Simular en el editor' el liquido se queda quieto"}};
    }
    if (name == "fluid_state") {
        const fluid::FluidSystem& f = a.fluids_;
        const fluid::FluidSystemStats& s = f.stats();
        json types = json::object();
        for (std::size_t i = 0; i < static_cast<std::size_t>(fluid::FluidType::Count); ++i) {
            const std::uint32_t n = f.particleCount(static_cast<fluid::FluidType>(i));
            if (n > 0) types[fluid::fluidTypeKeys()[i]] = n;
        }
        json j{{"active", s.active},
               {"simulating", s.simulating},
               {"particles", s.particles},
               {"by_type", types},
               {"capacity", s.capacity},
               {"substeps_last_frame", s.substeps},
               {"colliders", s.shapes},
               {"emitters", s.emitters},
               {"floating_bodies", s.floating_bodies},
               {"particle_radius", f.particleRadius()},
               {"gpu_memory_mb", static_cast<double>(s.memory_bytes) / (1024.0 * 1024.0)}};
        if (args.contains("position")) {
            const Vec3 p = readVec(args, "position", {});
            const float r = args.value("radius", 0.0f);
            j["density"] = f.densityAt(p, r);
            j["velocity"] = vec(f.velocityAt(p, r));
            float height = 0.0f;
            j["surface_height"] = f.surfaceHeight(p.x, p.z, height, r) ? json(height) : json(nullptr);
        }
        return j;
    }
    if (name == "fluid_clear") {
        a.fluids_.clear();
        return json{{"cleared", true}};
    }
    if (name == "fire_create") {
        ecs::Entity e;
        if (args.contains("position")) {
            Vec3 p = readVec(args, "position", {});
            float ground = 0.0f;
            if (args.value("on_ground", true) && a.groundHeightAt(p.x, p.z, ground)) p.y = ground;
            e = a.createFireEntity(&p);
        } else {
            e = a.createFireEntity();
        }
        if (!e.valid()) throw ToolError("no se pudo crear");
        fire::Fire& f = e.get<fire::Fire>();
        if (args.contains("size") && args["size"].is_number()) f.size = std::clamp(args["size"].get<float>(), 4.0f, 4000.0f);
        if (args.contains("fields")) applyComponents(e, json{{"Fire", args["fields"]}});
        if (!args.value("ignite", true)) f.ignite_on_start = false;
        a.commit();
        json j = summary(e);
        j["size"] = f.size;
        j["simulate_in_editor"] = f.simulate_in_editor;
        return j;
    }
    if (name == "fire_volume_create") {
        const std::string wanted = args.value("preset", std::string{});
        const gfx::FirePreset preset = fire::firePresetNamed(wanted);
        if (preset == gfx::FirePreset::Count) {
            throw ToolError("no hay ningun fuego '" + wanted + "' (Hoguera, Antorcha, Chimenea, Humo de chimenea, Humo negro, Coche ardiendo, Explosion)");
        }
        const float scale = std::clamp(args.value("scale", 1.0f), 0.05f, 50.0f);
        ecs::Entity e;
        if (args.contains("entity")) {
            e = entity(arg(args, "entity"));
            fire::FireVolume& f = e.has<fire::FireVolume>() ? e.get<fire::FireVolume>() : e.add<fire::FireVolume>();
            f.prepare(preset);
        } else if (args.contains("position")) {
            Vec3 p = readVec(args, "position", {});
            float ground = 0.0f;
            const bool on_floor = preset != gfx::FirePreset::Torch && preset != gfx::FirePreset::ChimneySmoke;
            if (args.value("on_ground", on_floor) && a.groundHeightAt(p.x, p.z, ground)) p.y = ground;
            e = a.createFireVolumeEntity(preset, &p, scale);
        } else {
            e = a.createFireVolumeEntity(preset, nullptr, scale);
        }
        if (!e.valid()) throw ToolError("no se pudo crear");
        if (args.contains("fields")) applyComponents(e, json{{"FireVolume", args["fields"]}});
        a.commit();
        json j = summary(e);
        j["fire"] = fireVolumeJson(e);
        return j;
    }
    if (name == "fire_volume_control") {
        const ecs::Entity e = entity(arg(args, "entity"));
        if (!e.has<fire::FireVolume>()) throw ToolError("'" + e.name() + "' no tiene FireVolume (fire_volume_create)");
        const std::string action = args.value("action", std::string{});
        if (action == "play") {
            fire::play(e);
        } else if (action == "stop") {
            fire::stop(e);
        } else if (action == "clear") {
            fire::stop(e, true);
        } else if (action == "restart") {
            fire::stop(e, true);
            fire::play(e);
        } else {
            throw ToolError("action: play, stop, clear o restart");
        }
        return fireVolumeJson(e);
    }
    if (name == "fire_ignite") {
        const Vec3 p = readVec(args, "position", {});
        const float radius = std::max(args.value("radius", 2.0f), 0.1f);
        if (!a.playing()) {
            // En el editor solo arden las zonas que se simulan.
            for (const entt::entity h : a.world_.registry().view<fire::Fire>()) {
                const ecs::Entity e = a.world_.wrap(h);
                fire::Fire& f = e.get<fire::Fire>();
                const Vec3 local = p - e.worldPosition();
                const float half = f.size * 0.5f + radius;
                if (std::abs(local.x) <= half && std::abs(local.z) <= half) f.simulate_in_editor = true;
            }
        }
        const int zones = fire::ignite(a.world_, p, radius);
        return json{{"zones", zones}, {"note", zones == 0 ? "el punto esta fuera de toda zona de fuego (fire_create)" : ""}};
    }
    if (name == "fire_extinguish") {
        if (args.value("reset", false)) {
            fire::resetAll(a.world_);
            return json{{"reset", true}};
        }
        if (args.value("all", false) || !args.contains("position")) {
            fire::extinguishAll(a.world_);
            return json{{"all", true}};
        }
        const int zones = fire::extinguish(a.world_, readVec(args, "position", {}), std::max(args.value("radius", 10.0f), 0.1f));
        return json{{"zones", zones}};
    }
    if (name == "fire_state") {
        json zones = json::array();
        for (const entt::entity h : a.world_.registry().view<fire::Fire>()) {
            const ecs::Entity e = a.world_.wrap(h);
            const fire::Fire& f = e.get<fire::Fire>();
            const fire::FireStats st = fire::stats(f);
            zones.push_back(json{{"entity", e.name()},
                                 {"uuid", e.uuid().toString()},
                                 {"position", vec(e.worldPosition())},
                                 {"enabled", f.enabled},
                                 {"simulating", st.active},
                                 {"simulate_in_editor", f.simulate_in_editor},
                                 {"size", st.active ? st.size : f.size},
                                 {"resolution", st.resolution},
                                 {"burning_cells", st.burning_cells},
                                 {"smoldering_cells", st.smoldering_cells},
                                 {"burned_cells", st.burned_cells},
                                 {"burnable_cells", st.burnable_cells},
                                 {"burning_area_m2", st.burning_area},
                                 {"burned_fraction", st.burned_fraction},
                                 {"wind", json::array({st.wind.x, st.wind.y})},
                                 {"seconds", st.simulated_seconds}});
        }
        json volumes = json::array();
        for (const entt::entity h : a.world_.registry().view<fire::FireVolume>()) {
            const ecs::Entity e = a.world_.wrap(h);
            volumes.push_back(fireVolumeJson(e));
        }
        json j{{"zones", zones}, {"volumes", volumes}, {"playing", a.playing()}};
        const gfx::FireVolumes::Stats& gpu = a.renderer_.fireVolumeStats();
        j["gpu"] = json{{"supported", a.renderer_.fireVolumesSupported()}, {"visible", gpu.drawn}, {"simulated", gpu.simulated},
                        {"cells", gpu.cells}, {"memory_mb", static_cast<double>(gpu.memory_bytes) / (1024.0 * 1024.0)}};
        if (args.contains("position")) {
            const Vec3 p = readVec(args, "position", {});
            j["heat"] = fire::heatAt(a.world_, p);
            j["burned"] = fire::charAt(a.world_, p);
        }
        return j;
    }
    if (name == "terrain_plants") {
        ecs::Entity e = args.contains("entity") ? entity(arg(args, "entity")) : a.plantsTerrain();
        if (!e.valid()) throw ToolError("no hay ningun terreno en la escena");
        if (!e.has<terrain::Terrain>() && !e.has<terrain::TerrainGrid>()) throw ToolError("'" + e.name() + "' no es un terreno");
        if (args.contains("preset") || args.contains("species") || args.contains("amount") || args.contains("groves")) {
            foliage::Grass plants;
            if (const foliage::Grass* own = e.tryGet<foliage::Grass>()) plants = *own;
            else plants.prepare(foliage::GrassPreset::None);
            changePlants(plants, args, "preset", "amount");  // (con un nombre malo no cambia nada)
            if (!e.has<foliage::Grass>()) e.add<foliage::Grass>();
            e.get<foliage::Grass>() = plants;
            a.commit();
        }
        const foliage::Grass* grass = e.tryGet<foliage::Grass>();
        json species = json::array();
        const foliage::GrassSpeciesSet states = grass != nullptr ? grass->speciesInUse() : foliage::GrassSpeciesSet{};
        for (const asset::PlantKind kind : foliage::grassSpeciesOrder()) {
            const foliage::GrassSpeciesInfo& info = foliage::grassSpeciesInfo(kind);
            const foliage::GrassSpecies& s = states[static_cast<std::size_t>(kind)];
            species.push_back(json{{"key", info.key}, {"name", info.label}, {"group", info.group}, {"on", s.on},
                                   {"amount", s.amount}, {"size", s.size}});
        }
        json out{{"entity", e.name()}, {"has_grass", grass != nullptr}, {"species", species}};
        if (grass != nullptr) {
            out["amount"] = grass->mix == foliage::GrassMix::Species ? grass->species_amount : 1.0f;
            out["groves"] = grass->species_groves;
        }
        return out;
    }
    if (name == "generate_terrain") {
        if (a.playing()) throw ToolError("para el modo Play antes de generar");
        if (a.terrain_gen_job_) throw ToolError("ya se esta generando un terreno");
        terrain::GenSettings gs = a.terrain_gen_;
        static const std::map<std::string, terrain::GenShape> shapes = {
            {"island", terrain::GenShape::Island},       {"archipelago", terrain::GenShape::Archipelago},
            {"continent", terrain::GenShape::Continent}, {"mountains", terrain::GenShape::Mountains},
            {"canyons", terrain::GenShape::Canyons}};
        if (args.contains("shape")) {
            const auto it = shapes.find(arg(args, "shape"));
            if (it == shapes.end()) throw ToolError("forma desconocida: " + arg(args, "shape"));
            gs.shape = it->second;
            if (gs.shape == terrain::GenShape::Mountains || gs.shape == terrain::GenShape::Canyons) gs.ocean = false;
        }
        const auto number = [&](const char* key, float& value, float lo, float hi) {
            if (args.contains(key) && args[key].is_number()) value = std::clamp(args[key].get<float>(), lo, hi);
        };
        if (args.contains("seed") && args["seed"].is_number_integer()) gs.seed = args["seed"].get<std::uint32_t>();
        number("size", gs.size, 256.0f, 16384.0f);
        number("height", gs.height, 20.0f, 3000.0f);
        if (args.contains("resolution") && args["resolution"].is_number_integer()) {
            gs.resolution = std::clamp(args["resolution"].get<int>(), 129, 4097);
            gs.splat_resolution = std::max(gs.resolution - 1, 256);
        }
        number("sea_level", gs.sea_level, 0.0f, 0.9f);
        number("mountains", gs.mountains, 0.0f, 1.0f);
        number("ridges", gs.ridges, 0.0f, 1.0f);
        number("hills", gs.hills, 0.0f, 1.0f);
        number("warp", gs.warp, 0.0f, 1.0f);
        number("plateaus", gs.plateaus, 0.0f, 1.0f);
        number("feature_scale", gs.feature_scale, 0.1f, 8.0f);
        number("erosion", gs.erosion, 0.0f, 2.0f);
        number("erosion_strength", gs.erosion_strength, 0.0f, 1.0f);
        number("thermal", gs.thermal, 0.0f, 1.0f);
        number("beach_width", gs.beach_width, 0.0f, 60.0f);
        number("snow_line", gs.snow_line, 0.1f, 1.0f);
        gs.ocean = args.value("ocean", gs.ocean);
        gs.lakes = args.value("lakes", gs.lakes);
        if (args.contains("rivers") && args["rivers"].is_number_integer()) gs.rivers = std::clamp(args["rivers"].get<int>(), 0, 20);
        a.terrain_gen_ = gs;
        if (args.contains("ground")) {
            const terrain::GroundSet* set = terrain::findGroundSet(arg(args, "ground"));
            if (set == nullptr) throw ToolError("juego de suelos desconocido: " + arg(args, "ground"));
            a.chooseGroundSet(*set);
            gs = a.terrain_gen_;
        }
        a.terrain_gen_textures_ = args.value("textures", a.terrain_gen_textures_);
        a.terrain_gen_trees_ = args.value("trees", a.terrain_gen_trees_);
        number("tree_density", a.terrain_gen_tree_density_, 1.0f, 2000.0f);
        if (args.contains("tree_mix") && args["tree_mix"].is_string() && !a.setTerrainGenTreeMix(args["tree_mix"].get<std::string>())) {
            throw ToolError("tree_mix: mixto, montana, mediterraneo, ribera, huerta, costa o seco");
        }
        a.terrain_gen_grass_ = args.value("grass", a.terrain_gen_grass_);
        number("grass_density", a.terrain_gen_grass_density_, 1.0f, 2000.0f);
        changePlants(a.terrain_gen_plants_, args, "plants", "plants_amount");
        if (args.contains("houses") && args["houses"].is_number_integer()) {
            a.terrain_gen_houses_ = std::clamp(args["houses"].get<int>(), 0, 60);
        }
        terrain::GenResult result;
        if (!terrain::generateTerrain(gs, result)) throw ToolError("no se pudo generar");
        const std::filesystem::path textures = a.project_.assetsFolder() / "Terrains" / "Texturas";
        if (a.terrain_gen_textures_ && a.groundLibrary().empty() && !terrain::generatorTexturesCurrent(dialogs::utf8(textures))) {
            terrain::writeGeneratorTextures(dialogs::utf8(textures), 1024, 7);
        }
        const double seconds = result.seconds;
        const std::size_t rivers = result.rivers.size();
        const std::size_t lakes = result.lakes.size();
        a.applyGeneratedTerrain(result);
        return json{{"seconds", seconds}, {"rivers", rivers}, {"lakes", lakes}, {"group", "Mundo generado"}};
    }
    if (name == "generate_house") {
        const std::string style_name = args.value("style", std::string("log"));
        asset::HouseStyle style = asset::HouseStyle::LogCabin;
        if (style_name == "timber" || style_name == "tablas") style = asset::HouseStyle::TimberCabin;
        else if (style_name == "stone" || style_name == "piedra") style = asset::HouseStyle::StoneCottage;
        else if (style_name == "farm" || style_name == "farmhouse" || style_name == "campo") style = asset::HouseStyle::Farmhouse;
        else if (style_name == "halftimbered" || style_name == "half_timbered" || style_name == "entramado" || style_name == "medieval")
            style = asset::HouseStyle::HalfTimbered;
        else if (style_name == "thatched" || style_name == "paja") style = asset::HouseStyle::Thatched;
        const std::uint32_t seed = args.contains("seed") && args["seed"].is_number_integer() ? args["seed"].get<std::uint32_t>() : 1U;
        if (args.contains("village") && args["village"].is_number_integer()) {
            if (ecs::Entity old = a.world_.findByName("Aldea"); old.valid()) {
                a.world_.destroy(old);
                a.updateTerrainFlatteners();
            }
            std::string error;
            const int made = a.placeVillage(std::clamp(args["village"].get<int>(), 1, 200), seed,
                                            a.world_.findByName("Mundo generado"), &error);
            if (made == 0) throw ToolError(error);
            a.commit();
            return json{{"houses", made}, {"group", "Aldea"}};
        }
        asset::HouseSettings s = asset::housePreset(style, seed);
        const auto number = [&](const char* key, float& value, float lo, float hi) {
            if (args.contains(key) && args[key].is_number()) value = std::clamp(args[key].get<float>(), lo, hi);
        };
        number("width", s.width, 3.0f, 30.0f);
        number("depth", s.depth, 3.0f, 30.0f);
        number("wall_height", s.wall_height, 2.2f, 4.0f);
        number("roof_pitch", s.roof_pitch, 10.0f, 62.0f);
        number("roof_overhang", s.roof_overhang, 0.1f, 2.0f);
        number("jetty", s.jetty, 0.0f, 0.9f);
        if (args.contains("floors") && args["floors"].is_number_integer()) s.floors = std::clamp(args["floors"].get<int>(), 1, 3);
        if (args.contains("windows") && args["windows"].is_number_integer()) s.windows = std::clamp(args["windows"].get<int>(), -1, 10);
        s.porch = args.value("porch", s.porch);
        s.chimney = args.value("chimney", s.chimney);
        s.shutters = args.value("shutters", s.shutters);
        s.interior = args.value("interior", true);
        const std::string use = args.value("use", std::string("home"));
        if (use == "tavern" || use == "taberna") s.use = asset::HouseUse::Tavern;
        else if (use == "smithy" || use == "herreria" || use == "blacksmith") s.use = asset::HouseUse::Smithy;
        else if (use == "shop" || use == "tienda") s.use = asset::HouseUse::Shop;
        std::string error;
        asset::HouseModel model;
        const Uuid uuid = a.writeHouseModel(s, &error, &model);
        if (!uuid.valid()) throw ToolError(error);
        core::Vec3 position{};
        position = readVec(args, "position", position);
        if (!args.contains("position") || args.value("on_ground", true)) {
            float y = 0.0f;
            if (a.groundAt(position.x, position.z, y)) position.y = y;
        }
        ecs::Entity house = a.placeHouse(uuid, position, args.value("yaw", 0.0f), {}, args.value("flatten", true), &model.lights);
        if (!house.valid()) throw ToolError("no se pudo instanciar la casa");
        a.commit();
        return json{{"entity", house.name()}, {"uuid", house.uuid().toString()}, {"model", uuid.toString()},
                    {"position", {position.x, position.y, position.z}}, {"triangles", model.triangles},
                    {"bounds_min", {model.bounds_min.x, model.bounds_min.y, model.bounds_min.z}},
                    {"bounds_max", {model.bounds_max.x, model.bounds_max.y, model.bounds_max.z}}, {"fires", model.lights.size()}};
    }
    if (name == "generate_settlement") {
        if (a.playing()) throw ToolError("para el modo Play antes de generar");
        asset::SettlementSettings s;
        const std::string type = args.value("type", std::string("village"));
        if (type == "hamlet" || type == "aldea") s.type = asset::SettlementType::Hamlet;
        else if (type == "town" || type == "city" || type == "ciudad") s.type = asset::SettlementType::Town;
        else s.type = asset::SettlementType::Village;
        if (args.contains("seed") && args["seed"].is_number_integer()) s.seed = args["seed"].get<std::uint32_t>();
        if (args.contains("houses") && args["houses"].is_number_integer()) s.houses = std::clamp(args["houses"].get<int>(), 0, 400);
        if (args.contains("main_roads") && args["main_roads"].is_number_integer()) s.main_roads = std::clamp(args["main_roads"].get<int>(), 0, 8);
        if (args.contains("radius") && args["radius"].is_number()) s.radius = std::clamp(args["radius"].get<float>(), 0.0f, 600.0f);
        if (args.contains("max_slope") && args["max_slope"].is_number()) s.max_slope = std::clamp(args["max_slope"].get<float>(), 0.5f, 20.0f);
        s.walls = args.value("walls", true);
        s.fields = args.value("fields", true);
        s.market = args.value("market", true);
        s.church = args.value("church", true);
        s.props = args.value("props", true);
        a.settlement_interiors_ = args.value("interiors", true);
        a.settlement_lights_ = args.value("lights", true);
        core::Vec3 center{};
        float search = 0.0f;
        if (args.contains("position")) {
            center = readVec(args, "position", center);
            search = args.value("search", 0.0f);
        } else {
            a.world_.forEachDepthFirst([&](ecs::Entity e) {
                if (search > 0.0f || !e.has<terrain::Terrain>()) return;
                const terrain::Terrain& comp = e.get<terrain::Terrain>();
                center = e.worldPosition() + core::Vec3{comp.size * 0.5f, 0.0f, comp.size * 0.5f};
                search = comp.size * 0.42f;
            });
        }
        if (ecs::Entity old = a.world_.findByName(asset::settlementTypeName(s.type)); old.valid()) {
            a.world_.destroy(old);
            a.updateTerrainFlatteners();
        }
        std::string error;
        int houses = 0;
        const auto t0 = std::chrono::steady_clock::now();
        ecs::Entity group = a.generateSettlement(s, center, search, a.world_.findByName("Mundo generado"), &error, true, &houses);
        if (!group.valid()) throw ToolError(error);
        a.commit();
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        json counts = json::object();
        std::function<void(ecs::Entity)> count_children = [&](ecs::Entity e) {
            for (std::size_t i = 0; i < e.childCount(); ++i) {
                const ecs::Entity c = e.child(i);
                if (c.has<terrain::TerrainFlatten>() || c.name() == "Muralla" || c.name() == "Vallas" ||
                    (c.childCount() > 0 && e != group && e.parent() == group)) {
                    const std::string key = e.name();
                    counts[key] = counts.value(key, 0) + 1;
                } else if (c.childCount() > 0 && !c.has<ecs::MeshRenderer>()) {
                    count_children(c);
                }
            }
        };
        count_children(group);
        const core::Vec3 p = group.worldPosition();
        return json{{"group", group.name()}, {"uuid", group.uuid().toString()}, {"houses", houses}, {"center", {p.x, p.y, p.z}},
                    {"by_group", counts}, {"seconds", seconds}};
    }
    if (name == "generate_building") {
        static const std::map<std::string, asset::MedievalBuilding> kinds = {
            {"church", asset::MedievalBuilding::Church},     {"iglesia", asset::MedievalBuilding::Church},
            {"barn", asset::MedievalBuilding::Barn},         {"granero", asset::MedievalBuilding::Barn},
            {"well", asset::MedievalBuilding::Well},         {"pozo", asset::MedievalBuilding::Well},
            {"stall", asset::MedievalBuilding::MarketStall}, {"puesto", asset::MedievalBuilding::MarketStall},
            {"keep", asset::MedievalBuilding::Keep},         {"torre", asset::MedievalBuilding::Keep},
            {"gatehouse", asset::MedievalBuilding::Gatehouse}, {"puerta", asset::MedievalBuilding::Gatehouse},
            {"windmill", asset::MedievalBuilding::Windmill}, {"molino", asset::MedievalBuilding::Windmill},
            {"barrels", asset::MedievalBuilding::Barrels},   {"crates", asset::MedievalBuilding::Crates},
            {"cart", asset::MedievalBuilding::Cart},         {"hay", asset::MedievalBuilding::HayBales},
            {"woodpile", asset::MedievalBuilding::Woodpile}, {"bench", asset::MedievalBuilding::Bench}};
        const auto it = kinds.find(args.value("type", std::string("church")));
        if (it == kinds.end()) throw ToolError("tipo desconocido: " + args.value("type", std::string()));
        asset::MedievalSettings ms;
        ms.type = it->second;
        if (args.contains("seed") && args["seed"].is_number_integer()) ms.seed = args["seed"].get<std::uint32_t>();
        if (args.contains("scale") && args["scale"].is_number()) ms.scale = std::clamp(args["scale"].get<float>(), 0.5f, 2.5f);
        ms.interior = args.value("interior", true);
        const asset::HouseModel model = asset::buildMedieval(ms);
        char key[96];
        std::snprintf(key, sizeof(key), "%u-%.2f-%d-%.1f", ms.seed, ms.scale, ms.interior ? 1 : 0, ms.wall_height);
        std::uint32_t h = 2166136261U;
        for (const char* c = key; *c != 0; ++c) h = (h ^ static_cast<std::uint8_t>(*c)) * 16777619U;
        char hex[16];
        std::snprintf(hex, sizeof(hex), "%08x", h);
        std::string error;
        const Uuid uuid = a.writeBuildingModel(asset::medievalBuildingName(ms.type), hex, model, &error);
        if (!uuid.valid()) throw ToolError(error);
        core::Vec3 position = readVec(args, "position", core::Vec3{});
        float y = 0.0f;
        if (a.groundAt(position.x, position.z, y)) position.y = y;
        const bool prop_kind = static_cast<int>(ms.type) >= static_cast<int>(asset::MedievalBuilding::Barrels);
        ecs::Entity e = a.placeHouse(uuid, position, args.value("yaw", 0.0f), {}, args.value("flatten", !prop_kind), &model.lights);
        if (!e.valid()) throw ToolError("no se pudo instanciar");
        a.commit();
        return json{{"entity", e.name()}, {"uuid", e.uuid().toString()}, {"triangles", model.triangles},
                    {"bounds_min", {model.bounds_min.x, model.bounds_min.y, model.bounds_min.z}},
                    {"bounds_max", {model.bounds_max.x, model.bounds_max.y, model.bounds_max.z}}};
    }
    if (name == "flatten_terrain") {
        ecs::Entity e = entity(arg(args, "entity"));
        if (!e.has<terrain::TerrainFlatten>()) e.add<terrain::TerrainFlatten>();
        terrain::TerrainFlatten& f = e.get<terrain::TerrainFlatten>();
        if (args.contains("margin") && args["margin"].is_number()) f.margin = std::clamp(args["margin"].get<float>(), 0.0f, 20.0f);
        if (args.contains("blend") && args["blend"].is_number()) f.blend = std::clamp(args["blend"].get<float>(), 0.0f, 50.0f);
        if (args.contains("ground_offset") && args["ground_offset"].is_number()) f.ground_offset = args["ground_offset"].get<float>();
        if (args.contains("mesh_bottom")) f.mesh_bottom = args.value("mesh_bottom", false);
        if (args.contains("paint_layer") && args["paint_layer"].is_number_integer()) f.paint_layer = std::clamp(args["paint_layer"].get<int>(), -2, 7);
        if (!a.flattenUnder(e)) throw ToolError("no se pudo aplanar: la entidad no tiene malla o no hay terreno debajo");
        a.commit();
        const EditorApp::FlattenState& st = a.flatten_states_[e.uuid()];
        return json{{"entity", e.name()},
                    {"center", {st.footprint.center.x, st.footprint.center.y, st.footprint.center.z}},
                    {"half", {st.footprint.half.x, st.footprint.half.y}}, {"yaw", st.footprint.yaw_degrees}};
    }
    if (name == "cinema") {
        const bool on = args.value("enabled", true);
        a.setCinema(on, std::clamp(args.value("width", 1920), 320, 7680), std::clamp(args.value("height", 1080), 180, 4320),
                    args.value("fps", 30.0f));
        return json{{"enabled", on}, {"fps", 1.0f / a.cinema_dt_}};
    }
    if (name == "cinema_step") {
        if (args.contains("position") && args.contains("target")) {
            a.scene_.placeCamera(readVec(args, "position", {}), readVec(args, "target", {}));
        }
        if (a.cinema_) a.cinema_pending_ += std::clamp(args.value("frames", 1), 0, 100000);
        return json{{"frame", a.cinema_frames_}, {"pending", a.cinema_pending_}};
    }
    if (name == "cinema_state") {
#if defined(_WIN32)
        RECT client{};
        GetClientRect(a.window_.handle(), &client);
        return json{{"enabled", a.cinema_}, {"frame", a.cinema_frames_}, {"pending", a.cinema_pending_},
                    {"width", client.right - client.left}, {"height", client.bottom - client.top}};
#else
        return json{{"enabled", a.cinema_}, {"frame", a.cinema_frames_}, {"pending", a.cinema_pending_},
                    {"width", a.window_.width()}, {"height", a.window_.height()}};
#endif
    }
    if (name == "create_model") {
        const std::string model = safeName(arg(args, "name"));
        const std::filesystem::path temp = a.project_.libraryFolder() / "McpModels" / dialogs::fromUtf8(model);
        std::filesystem::create_directories(temp);
        const std::filesystem::path obj = temp / dialogs::fromUtf8(model + ".obj");
        std::string obj_text = arg(args, "obj");
        if (args.contains("mtl")) {
            std::ofstream(temp / dialogs::fromUtf8(model + ".mtl"), std::ios::binary | std::ios::trunc) << arg(args, "mtl");
            if (obj_text.find("mtllib") == std::string::npos) obj_text = "mtllib " + model + ".mtl\n" + obj_text;
        }
        std::ofstream(obj, std::ios::binary | std::ios::trunc) << obj_text;
        const std::filesystem::path target = a.project_.assetsFolder() / "Models";
        std::filesystem::create_directories(target);
        const assets::ImportResult result = assets::importAny(obj, target);
        if (!result.ok) throw ToolError("el OBJ no se pudo importar: " + result.message);
        a.refreshDatabase();
        return json{{"name", result.info.name}, {"uuid", result.info.uuid.toString()}, {"path", a.assetRelative(result.info.path)},
                    {"hint", "usa instantiate con este uuid para ponerlo en la escena"}};
    }
    if (name == "instantiate") {
        const auto info = findAsset(arg(args, "asset"));
        if (!info) throw ToolError("no existe el asset " + arg(args, "asset") + " (usa list_assets)");
        const ecs::Entity parent = args.contains("parent") && !arg(args, "parent").empty() ? entity(arg(args, "parent")) : ecs::Entity{};
        const std::optional<Vec3> position = args.contains("position") ? std::optional<Vec3>(readVec(args, "position", {})) : std::nullopt;
        ecs::Entity e;
        if (info->type == assets::AssetType::Model) e = a.instantiateAsset(info->uuid, parent, position);
        else if (info->type == assets::AssetType::Prefab) e = a.instantiatePrefabAsset(info->uuid, parent, position);
        else if (info->type == assets::AssetType::Environment) {
            a.assignEnvironment(info->uuid);
            return json{{"sky", info->name}};
        } else {
            throw ToolError("ese asset no se instancia (tipo " + std::string(assets::assetTypeName(info->type)) + ")");
        }
        if (!e.valid()) throw ToolError("no se pudo instanciar");
        if (args.contains("name")) {
            e.setName(arg(args, "name"));
            a.commit();
        }
        return summary(e);
    }
    if (name == "create_prefab") {
        const ecs::Entity e = entity(arg(args, "entity"));
        a.selectOnly(e.uuid());
        a.createPrefabsFromSelection(args.contains("folder") ? assetPath(arg(args, "folder")) : std::filesystem::path{});
        if (!e.has<ecs::PrefabInstance>()) throw ToolError("no se pudo crear el prefab (mira get_console)");
        const std::filesystem::path path = a.prefabPath(e.get<ecs::PrefabInstance>().prefab.uuid);
        return json{{"prefab", a.assetRelative(path)}, {"entity", e.name()}};
    }
    if (name == "list_scenes") {
        json out = json::array();
        for (const assets::AssetInfo& info : a.database_->all()) {
            if (info.type == assets::AssetType::Scene) out.push_back(json{{"name", info.name}, {"path", a.assetRelative(info.path)}});
        }
        return json{{"current", a.scene_path_.empty() ? json(nullptr) : json(a.assetRelative(a.scene_path_))}, {"scenes", out}};
    }
    if (name == "new_scene") {
        if (a.playing()) a.exitPlay();
        if (unsavedBlocks(args)) throw ToolError("hay cambios sin guardar: save_scene o force=true");
        if (args.value("force", false)) a.forceDiscardUnsaved({});
        a.newScene();
        return json{{"scene", a.world_.sceneName()}};
    }
    if (name == "open_scene") {
        if (a.playing()) a.exitPlay();
        if (unsavedBlocks(args)) throw ToolError("hay cambios sin guardar: save_scene o force=true");
        const auto info = findAsset(arg(args, "scene"));
        if (!info || info->type != assets::AssetType::Scene) throw ToolError("no existe la escena " + arg(args, "scene"));
        if (args.value("force", false)) a.forceDiscardUnsaved(info->path);  // sin autoguardado ni dialogo de recuperar
        if (!a.openScene(info->path)) throw ToolError("no se pudo abrir la escena");
        return json{{"scene", a.world_.sceneName()}, {"entities", a.world_.entityCount()}};
    }
    if (name == "export_datapack") {
        if (a.playing()) throw ToolError("sal del modo Play (stop) antes de exportar");
        std::vector<std::filesystem::path> scenes;
        if (args.contains("scenes") && args["scenes"].is_array()) {
            for (const json& item : args["scenes"]) {
                const std::string wanted = item.is_string() ? item.get<std::string>() : std::string();
                const auto info = findAsset(wanted);
                if (!info || (info->type != assets::AssetType::Scene && info->type != assets::AssetType::Prefab)) {
                    throw ToolError("no existe la escena o prefab " + wanted);
                }
                scenes.push_back(info->path);
            }
        }
        if (args.contains("entity")) {
            const ecs::Entity target = entity(arg(args, "entity"));
            std::string message;
            const std::filesystem::path prefab = a.prefabForDataPack(target, message);
            if (prefab.empty()) throw ToolError(message);
            scenes.push_back(prefab);
        }
        if (scenes.empty()) {
            if (a.scene_path_.empty()) throw ToolError("la escena abierta no esta guardada");
            if (a.dirty_ && !a.saveScene()) throw ToolError("no se pudo guardar la escena");
            scenes.push_back(a.scene_path_);
        }
        std::filesystem::path file = dialogs::fromUtf8(arg(args, "file"));
        if (file.extension() != project::kDataPackExtension) file += project::kDataPackExtension;
        const std::string pack_name = args.contains("name") ? arg(args, "name") : dialogs::utf8(scenes.front().stem());
        if (args.value("async", false)) {
            if (a.datapack_job_) throw ToolError("ya hay una exportacion de DataPack en marcha");
            a.startDataPackJob(scenes, file, pack_name);
            return json{{"file", dialogs::utf8(file)}, {"started", true}};
        }
        std::string message;
        std::size_t files = 0;
        if (!a.exportDataPack(scenes, file, pack_name, message, &files)) throw ToolError(message);
        return json{{"file", dialogs::utf8(file)}, {"files", files}, {"summary", message}};
    }
    if (name == "save_scene") {
        if (a.playing()) throw ToolError("sal del modo Play (stop) antes de guardar");
        if (args.contains("path") && !arg(args, "path").empty()) {
            std::filesystem::path file = assetPath(arg(args, "path"));
            if (file.extension() != ".crscene") file += ".crscene";
            std::filesystem::create_directories(file.parent_path());
            // Guardar como otra escena: UUID nuevo (si no, choca con la original).
            std::error_code ec;
            if (a.scene_path_.empty() || !std::filesystem::equivalent(file, a.scene_path_, ec)) a.world_.setSceneUuid(Uuid::generate());
            a.scene_path_ = file;
            a.world_.setSceneName(dialogs::utf8(file.stem()));
        } else if (a.scene_path_.empty()) {
            const std::filesystem::path file = a.project_.assetsFolder() / "Scenes" /
                                               dialogs::fromUtf8(safeName(a.world_.sceneName()) + ".crscene");
            std::filesystem::create_directories(file.parent_path());
            a.scene_path_ = file;
        }
        if (!a.saveScene()) throw ToolError("no se pudo guardar (mira get_console)");
        return json{{"saved", a.assetRelative(a.scene_path_)}};
    }
    if (name == "export_game") {
        if (a.export_job_) throw ToolError("ya hay una exportacion en marcha (export_status)");
        a.ensureBuildConfigs();
        BuildConfig& config = a.build_configs_.current();
        if (args.contains("platform")) {
            const std::string platform = arg(args, "platform");
            if (platform != "windows" && platform != "android") throw ToolError("platform: windows o android");
            config.platform = platform == "android" ? BuildPlatform::Android : BuildPlatform::Windows;
            a.saveBuildConfigsNow();
        }
        const bool install = args.value("install", false);
        if (args.contains("device")) {
            a.refreshAndroidDevices();
            const std::string wanted = arg(args, "device");
            for (const std::string& d : a.export_devices_) {
                if (d.rfind(wanted, 0) == 0) a.export_device_ = d;
            }
        }
        a.export_message_.clear();
        a.exportGame(install);
        a.export_setup_ = false;  // sin la ventana: directo
        a.startExport(dialogs::fromUtf8(arg(args, "folder")));
        if (!a.export_job_) throw ToolError(a.export_message_.empty() ? std::string("no se pudo empezar") : a.export_message_);
        return json{{"started", true}, {"platform", config.platform == BuildPlatform::Android ? "android" : "windows"}};
    }
    if (name == "export_status") {
        if (a.export_job_) {
            EditorApp::ExportJob& j = *a.export_job_;
            std::string current;
            {
                std::lock_guard lock(j.mutex);
                current = j.current;
            }
            const float phase = j.phase.load();
            const double total = std::max<double>(static_cast<double>(j.total.load()), 1.0);
            return json{{"running", true},
                        {"step", phase >= 0.0f ? "android" : "copy"},
                        {"progress", phase >= 0.0f ? phase : static_cast<float>(static_cast<double>(j.done.load()) / total)},
                        {"current", current}};
        }
        return json{{"running", false}, {"message", a.export_message_}};
    }
    if (name == "play") {
        // No espera: con scripts de C++ por compilar, Play entra al terminar
        // (mode "starting"; get_editor_state o cpp_compile_status lo dicen).
        if (!a.playing()) a.enterPlay();
        if (a.playing()) return json{{"mode", "play"}};
        if (a.cpp_play_wait_ == EditorApp::CppPlayWait::Waiting) {
            return json{{"mode", "starting"}, {"waiting_for", "cpp_compile"}, {"job", a.cpp_compile_job_},
                        {"next", "Play entra solo al terminar de compilar: mira get_editor_state (mode) o cpp_compile_status"}};
        }
        return json{{"mode", a.pending_play_ ? "starting" : "edit"}};
    }
    if (name == "stop") {
        a.exitPlay();  // (sin Play: cancela el que esperaba a compilar)
        return json{{"mode", "edit"}};
    }
    if (name == "pause") {
        if (!a.playing()) throw ToolError("no esta en modo Play");
        a.togglePause();
        return json{{"mode", a.play_state_ == EditorApp::PlayState::Paused ? "paused" : "play"}};
    }
    if (name == "create_state_machine" || name == "get_state_machine" || name == "update_state_machine" ||
        name == "assign_state_machine" || name == "state_machine_debug") {
        needProject();
        // Las entidades llegan como UUID (aqui se aceptan tambien nombre y ruta).
        json in = args;
        if (args.contains("entity")) in["entity"] = entity(arg(args, "entity")).uuid().toString();
        if (args.contains("attach_to")) in["attach_to"] = entity(arg(args, "attach_to")).uuid().toString();
        std::string error;
        const std::string out = a.stateMachineMcpTool(name, in.dump(), error);
        if (!error.empty()) throw ToolError(error);
        return json::parse(out, nullptr, false);
    }
    if (name == "bake_navmesh" || name == "navmesh_state" || name == "set_navigation_settings") {
        needProject();
        std::string error;
        const std::string out = a.navigationMcpTool(name, args.dump(), error);
        if (!error.empty()) throw ToolError(error);
        return json::parse(out, nullptr, false);
    }
    if (name == "run_tests" || name == "test_results" || name == "bake_lighting" || name == "lighting_state" ||
        name == "set_lighting_mode" || name == "generate_lightmap_uvs" || name == "bake_reflection_probes" ||
        name == "reflection_probes" ||
        name == "create_vfx" || name == "vfx_control" || name == "vfx_push_event" || name == "create_visual_script" ||
        name == "create_shader_graph" ||
        name == "create_behavior_tree") {
        needProject();
        json in = args;
        // Las entidades llegan como UUID (aqui se aceptan tambien nombre y ruta).
        if (args.contains("entity")) in["entity"] = entity(arg(args, "entity")).uuid().toString();
        if (args.contains("attach_to")) in["attach_to"] = entity(arg(args, "attach_to")).uuid().toString();
        std::string error;
        const std::string out = a.mcpTools21(name, in.dump(), error);
        if (!error.empty()) throw ToolError(error);
        return json::parse(out, nullptr, false);
    }
    if (name == "prefab_create_variant" || name == "prefab_set_base" || name == "prefab_detach_variant" || name == "prefab_nest" ||
        name == "prefab_unlink_nested" || name == "prefab_overrides" || name == "prefab_override" || name == "prefab_apply" ||
        name == "prefab_revert") {
        needProject();
        json in = args;
        if (args.contains("entity") && name != "prefab_unlink_nested") in["entity"] = entity(arg(args, "entity")).uuid().toString();
        std::string error;
        const std::string out = a.prefabMcpTool(name, in.dump(), error);
        if (!error.empty()) throw ToolError(error);
        return json::parse(out, nullptr, false);
    }
    if (name == "packages" || name == "package_versions" || name == "package_install" || name == "package_remove" ||
        name == "package_state" || name == "package_registry" || name == "package_export") {
        needProject();
        std::string error;
        const std::string out = a.packageMcpTool(name, args.dump(), error);
        if (!error.empty()) throw ToolError(error);
        return json::parse(out, nullptr, false);
    }
    if (name == "run_console") {
        std::string out;
        const bool ok = a.scripts_.run(arg(args, "code"), &out, &a.world_);
        a.commit();  // fuera de Play, lo que cambio (destroy, parent...) se puede deshacer
        if (!ok) throw ToolError("error: " + out);
        return json{{"result", out}};
    }
    if (name == "get_console") {
        const int lines = std::max(1, args.value("lines", 60));
        const std::string level = arg(args, "level", "all");
        EditorLog& log = EditorLog::instance();
        std::lock_guard<std::mutex> lock(log.mutex());
        std::vector<std::string> picked;
        const auto& entries = log.entries();
        for (auto it = entries.rbegin(); it != entries.rend() && static_cast<int>(picked.size()) < lines; ++it) {
            if (level == "errors" && it->level != EditorLog::Level::Error) continue;
            if (level == "warnings" && it->level == EditorLog::Level::Info) continue;
            const char* tag = it->level == EditorLog::Level::Error ? "[ERROR] " : it->level == EditorLog::Level::Warning ? "[AVISO] " : "";
            picked.push_back(tag + it->text);
        }
        std::string text;
        for (auto it = picked.rbegin(); it != picked.rend(); ++it) text += *it + "\n";
        return text.empty() ? std::string("(consola vacia)") : text;
    }
    if (name == "undo") {
        a.undo();
        return json{{"ok", true}};
    }
    if (name == "redo") {
        a.redo();
        return json{{"ok", true}};
    }
    if (name == "asset_dependencies" || name == "asset_references") {  // EditorAssetGraph.cpp
        needProject();
        std::string error;
        const std::string out = a.assetGraphMcpTool(name, args.dump(), error);
        if (!error.empty()) throw ToolError(error);
        return json::parse(out, nullptr, false);
    }
    throw ToolError("herramienta desconocida: " + name);
}

// --- JSON-RPC ------------------------------------------------------------------

namespace {

json rpcError(const json& id, int code, const std::string& message) {
    return json{{"jsonrpc", "2.0"}, {"id", id}, {"error", {{"code", code}, {"message", message}}}};
}

}  // namespace

std::string EditorApp::handleMcp(const std::string& body) {
    last_mcp_request_ = std::chrono::steady_clock::now();
    const json request = json::parse(body, nullptr, false);
    if (request.is_discarded()) return rpcError(nullptr, -32700, "JSON no valido").dump();

    McpTools tools(*this);
    const auto one = [&](const json& msg) -> json {
        if (!msg.is_object() || !msg.contains("method")) return nullptr;  // respuesta del cliente: nada
        const bool notification = !msg.contains("id");
        const json id = notification ? json(nullptr) : msg["id"];
        const std::string method = msg.value("method", std::string{});
        const json params = msg.contains("params") ? msg["params"] : json::object();
        if (notification) return nullptr;

        if (method == "initialize") {
            std::string version = kProtocolVersions[1];
            const std::string wanted = params.value("protocolVersion", std::string{});
            for (const char* v : kProtocolVersions) {
                if (wanted == v) version = v;
            }
            const std::string client = params.contains("clientInfo") ? params["clientInfo"].value("name", std::string("?")) : "?";
            mcpLog("conectado: " + client);
            return json{{"jsonrpc", "2.0"}, {"id", id},
                        {"result", {{"protocolVersion", version},
                                    {"capabilities", {{"tools", {{"listChanged", false}}}}},
                                    {"serverInfo", {{"name", "cramion-editor"}, {"version", "0.6.0"}}},
                                    {"instructions", "Editor del motor Cramion. Llama a la herramienta 'help' para la guia y a "
                                                     "'editor_state' para ver que hay abierto. Las posiciones del mundo que "
                                                     "reciben y devuelven las herramientas son LOCALES al origen flotante "
                                                     "(absoluta = origin + local; origin en editor_state). create_entity, "
                                                     "modify_entity y ground_height aceptan absolute=true."}}}};
        }
        if (method == "ping") return json{{"jsonrpc", "2.0"}, {"id", id}, {"result", json::object()}};
        if (method == "tools/list") {
            json list = json::array();
            for (const ToolDef& t : toolDefs()) {
                json schema{{"type", "object"}, {"properties", t.properties.is_object() ? t.properties : json::object()}};
                if (!t.required.empty()) schema["required"] = t.required;
                list.push_back(json{{"name", t.name}, {"description", t.description}, {"inputSchema", schema}});
            }
            return json{{"jsonrpc", "2.0"}, {"id", id}, {"result", {{"tools", list}}}};
        }
        if (method == "tools/call") {
            const std::string name = params.value("name", std::string{});
            const json args = params.contains("arguments") && params["arguments"].is_object() ? params["arguments"] : json::object();
            json content = json::array();
            bool is_error = false;
            try {
                bool image = false;
                std::string image_data;
                const json result = tools.call(name, args, image, image_data);
                if (image) {
                    content.push_back(json{{"type", "image"}, {"data", image_data}, {"mimeType", "image/png"}});
                } else {
                    content.push_back(json{{"type", "text"}, {"text", result.is_string() ? result.get<std::string>() : result.dump(2)}});
                }
                mcpLog(name);
            } catch (const std::exception& e) {
                is_error = true;
                content.push_back(json{{"type", "text"}, {"text", std::string("Error: ") + e.what()}});
                mcpLog(name + " -> error: " + e.what());
            }
            return json{{"jsonrpc", "2.0"}, {"id", id}, {"result", {{"content", content}, {"isError", is_error}}}};
        }
        if (method == "resources/list") return json{{"jsonrpc", "2.0"}, {"id", id}, {"result", {{"resources", json::array()}}}};
        if (method == "prompts/list") return json{{"jsonrpc", "2.0"}, {"id", id}, {"result", {{"prompts", json::array()}}}};
        return rpcError(id, -32601, "metodo no soportado: " + method);
    };

    if (request.is_array()) {
        json out = json::array();
        for (const json& msg : request) {
            json r = one(msg);
            if (!r.is_null()) out.push_back(std::move(r));
        }
        return out.empty() ? std::string{} : out.dump();
    }
    const json r = one(request);
    return r.is_null() ? std::string{} : r.dump();
}

// --- Servidor y ventana ------------------------------------------------------------

void EditorApp::mcpLog(const std::string& text) {
    const std::time_t now = std::time(nullptr);
    char stamp[16];
    std::strftime(stamp, sizeof(stamp), "%H:%M:%S", std::localtime(&now));
    mcp_log_.push_back(std::string(stamp) + "  " + text);
    while (mcp_log_.size() > 200) mcp_log_.pop_front();
    std::cout << "[MCP] " << text << "\n";
}

void EditorApp::startMcp() {
    int port = 7777;
    if (const char* env = std::getenv("CRAMION_MCP_PORT"); env != nullptr && std::atoi(env) > 0) port = std::atoi(env);
    mcp_error_.clear();
    mcp_.setRequireToken(safety_prefs_.mcp_require_token);  // "Exigir token MCP" (McpServer.h)
    // Si el puerto esta ocupado (otro editor abierto), los siguientes.
    for (int p = port; p < port + 10; ++p) {
        std::string error;
        if (mcp_.start(static_cast<std::uint16_t>(p), &error)) {
            std::cout << "[MCP] Servidor para IA en http://127.0.0.1:" << p << "/mcp\n";
            return;
        }
        mcp_error_ = error;
    }
    std::cerr << "[MCP] No se pudo abrir el servidor: " << mcp_error_ << "\n";
}

void EditorApp::pollMcp() {
    mcp_.poll([this](const std::string& body) { return handleMcp(body); });
}

void EditorApp::drawMcpWindow() {
    if (!show_mcp_) return;
    ImGui::SetNextWindowSize(ImVec2(620.0f, 520.0f), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("MCP (IA)", &show_mcp_)) {
        ImGui::End();
        return;
    }
    ImGui::TextWrapped("Conecta una IA (Claude, Cursor, VS Code...) al editor: podrá crear escenas, objetos, scripts, "
                       "shaders, materiales y modelos, darle a Play y ver capturas.");
    ImGui::Spacing();
    const std::string url = "http://127.0.0.1:" + std::to_string(mcp_.port()) + "/mcp";
    if (mcp_.running()) {
        ImGui::TextColored(ImVec4(0.4f, 0.9f, 0.5f, 1.0f), "Activo");
        ImGui::SameLine();
        ImGui::TextUnformatted(url.c_str());
        ImGui::SameLine();
        ImGui::TextDisabled("(%llu peticiones, %llu rechazadas)", static_cast<unsigned long long>(mcp_.requestCount()),
                            static_cast<unsigned long long>(mcp_.rejectedCount()));
        if (ImGui::Button("Apagar")) mcp_.stop();
    } else {
        ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.4f, 1.0f), "Apagado");
        if (!mcp_error_.empty()) {
            ImGui::SameLine();
            ImGui::TextDisabled("%s", mcp_error_.c_str());
        }
        if (ImGui::Button("Encender")) startMcp();
    }
    ImGui::TextDisabled("Solo acepta conexiones de este PC.");
    // Token de la sesion: sin el, otro programa del PC no puede mandar
    // ordenes (escribir archivos + compilar C++ + Play = codigo nativo).
    bool require_token = safety_prefs_.mcp_require_token;
    if (ImGui::Checkbox("Exigir token MCP", &require_token)) {
        safety_prefs_.mcp_require_token = require_token;
        saveSafetyPreferences(safety_prefs_);
        mcp_.setRequireToken(require_token);
    }
    ImGui::SetItemTooltip("Cada peticion tiene que traer el token de esta sesion del editor (Authorization: Bearer).\n"
                          "CramionMcp.exe y la Terminal (IA) lo mandan solos; las paginas web siempre se rechazan.\n"
                          "Desactivalo solo para clientes HTTP antiguos que no pueden mandar cabeceras.");
    if (require_token && mcp_.running()) {
        const std::string token_file = dialogs::utf8(McpServer::tokenFile(mcp_.port()));
        ImGui::SameLine();
        if (ImGui::SmallButton("Copiar token")) ImGui::SetClipboardText(mcp_.token().c_str());
        ImGui::TextDisabled("Token en %s (cambia en cada sesion del editor)", token_file.c_str());
    }

    const auto snippet = [](const char* title, const std::string& text) {
        ImGui::SeparatorText(title);
        ImGui::PushID(title);
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextUnformatted(text.c_str());
        ImGui::PopTextWrapPos();
        if (ImGui::SmallButton("Copiar")) ImGui::SetClipboardText(text.c_str());
        ImGui::PopID();
    };
    std::string bridge = dialogs::utf8(gfx::shaders::directory().parent_path() / "CramionMcp.exe");
    std::string escaped;
    for (char c : bridge) {
        escaped += c;
        if (c == '\\') escaped += '\\';
    }
    const std::string port = std::to_string(mcp_.port());
    if (require_token) {
        // Con token: por el puente (lo lee en cada mensaje: sobrevive a reiniciar el editor).
        snippet("Claude Code (terminal)", "claude mcp add cramion -- \"" + bridge + "\" --port " + port);
        snippet("Cursor / VS Code / Windsurf (mcp.json, por stdio)",
                "{\n  \"mcpServers\": {\n    \"cramion\": {\n      \"command\": \"" + escaped + "\",\n      \"args\": [\"--port\", \"" +
                    port + "\"]\n    }\n  }\n}");
        snippet("HTTP directo (solo esta sesion del editor)",
                "claude mcp add --transport http cramion " + url + " --header \"Authorization: Bearer " + mcp_.token() + "\"");
    } else {
        snippet("Claude Code (terminal)", "claude mcp add --transport http cramion " + url);
        snippet("Cursor / VS Code / Windsurf (mcp.json)", "{\n  \"mcpServers\": {\n    \"cramion\": { \"url\": \"" + url + "\" }\n  }\n}");
    }
    snippet("Claude Desktop (claude_desktop_config.json, por stdio)",
            "{\n  \"mcpServers\": {\n    \"cramion\": {\n      \"command\": \"" + escaped + "\",\n      \"args\": [\"--port\", \"" +
                std::to_string(mcp_.port()) + "\"]\n    }\n  }\n}");

    ImGui::SeparatorText("Actividad");
    ImGui::BeginChild("##mcp_log", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders);
    for (const std::string& line : mcp_log_) ImGui::TextUnformatted(line.c_str());
    if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY()) ImGui::SetScrollHereY(1.0f);
    ImGui::EndChild();
    ImGui::End();
}

}  // namespace cramion::editor
