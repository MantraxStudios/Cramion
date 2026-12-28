#ifndef CRAMION_CORE_CPP_SCRIPTS_H
#define CRAMION_CORE_CPP_SCRIPTS_H

// Scripts en C++ (como los MonoBehaviour de Unity, pero en C++), aislados en
// otro proceso:
//
//   Assets/**/*.cpp  --(clang incluido, o el del sistema)-->  Library/CppScripts/scripts_N.dll
//   CramionScriptHost.exe carga la DLL y ejecuta los eventos de cada script.
//
// El motor no carga la DLL: si un script falla (puntero nulo, excepcion, pila
// llena) solo cae su llamada o, como mucho, el proceso de los scripts; el
// motor lo detecta, muestra el error (archivo:linea), desactiva ese script y
// arranca el proceso otra vez para los demas. Un bucle infinito se corta con
// un tiempo maximo por llamada (script.cpp.TimeoutMs) y la memoria del proceso
// tiene un tope (script.cpp.MemoryLimitMB, un Job Object de Windows).
//
// Al compilar, la DLL se describe (en un proceso aparte): las clases, el
// archivo de cada una y sus Property<T> con su tipo, rango, opciones... El
// Inspector del componente "C++ Script" las muestra con su control (como los
// campos publicos de Unity) y sus valores llegan al script al crearlo.
//
// Los scripts tienen toda la API del motor a traves de un puente
// (ScriptSystem::bridgeCall) y llamadas propias rapidas (transformaciones,
// fisica, entrada...) que se envian en lote.
//
// Solo se envian los eventos que la clase sobrescribe (el SDK los dice al
// cargar): un update() vacio no cuesta nada (script.cpp.SkipEmptyEvents).
//
// El juego exportado puede cargar la DLL en su propio proceso (setInProcess,
// script.cpp.InProcess): los mismos mensajes, llamados directamente.
//
// Solo Windows (en Android los scripts de C++ no se ejecutan).

#include "CramionCore/ecs/Reflection.h"
#include "CramionCore/ecs/World.h"
#include "CramionCore/scripting/Scripting.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace cramion::dm {
class Input;
}
namespace cramion::physics {
class PhysicsSystem;
}

namespace cramion::scripting {

// Un valor puesto en el Inspector (JSON: numero, texto, [x,y,z], lista, la
// referencia a una entidad {"$uuid":...} o a un asset {"uuid":...}).
struct CppScriptValue {
    std::string name;
    std::string json;
};

struct CppScript {
    std::string script;      // el .cpp dentro de Assets (arrastrado)
    std::string class_name;  // la de CRAMION_SCRIPT(...) en ese archivo
    bool enabled = true;
    std::vector<CppScriptValue> values;

    void reflect(ecs::PropertyVisitor& v);
    const CppScriptValue* value(const std::string& name) const;
    void setValue(const std::string& name, const std::string& json);
};

void registerCppScriptComponents();

// --- Lo que declaran las clases (al compilar) ---
struct CppPropertyInfo {
    std::string name, label, tooltip, header;
    std::string kind;     // bool, int, float, string, vec2, vec3, color, entity, asset, file, enum, list
    std::string element;  // listas: el tipo de cada elemento
    std::string type;     // asset: AssetType (numero); file: 0 imagen, 1 audio, 2 codigo, 3 shader, 4 cualquiera; entity: componente requerido
    bool has_range = false;
    double min = 0.0, max = 0.0;
    std::vector<std::string> options;
    std::string default_json;
};

struct CppClassInfo {
    std::string name;
    std::string file;  // dentro de Assets
    std::vector<CppPropertyInfo> properties;
    // kExecutionOrder de la clase al describirla (nullopt: schema.json de antes).
    std::optional<int> execution_order;
};

// Las clases de la ultima DLL compilada (las comparte el editor y el Inspector).
const std::vector<CppClassInfo>& cppScriptClasses();
const CppClassInfo* findCppScriptClass(const std::string& name);
std::vector<const CppClassInfo*> cppScriptClassesInFile(const std::string& relative_file);

// Plantilla de un script nuevo (clase = nombre del archivo): Clase.h con la
// declaracion y las propiedades, y Clase.cpp con los metodos y CRAMION_SCRIPT.
std::string cppScriptHeaderTemplate(const std::string& class_name);
std::string cppScriptTemplate(const std::string& class_name);

struct CppCompileResult {
    bool ok = false;
    bool nothing_to_compile = false;  // no hay ningun .cpp en Assets
    std::vector<ScriptError> errors;
    std::string log;  // la salida entera del compilador
    std::filesystem::path dll;
    std::string compiler;
    double seconds = 0.0;
    std::vector<CppClassInfo> classes;  // descritas tras compilar
    // Recarga rapida (3.1, CppBuild.h): los .cpp compilados ahora y los que
    // salieron de la cache (Library/CppScripts/obj), los procesos a la vez,
    // el nivel -O y la carpeta de los objetos.
    int compiled = 0;
    int reused = 0;
    int jobs = 0;
    int optimization = 2;
    std::string config;
    bool unchanged = false;  // nada cambio: sigue la DLL de antes (sin recargar ni describir)
    bool cancelled = false;  // cancelCompile() (o el tiempo maximo de la compilacion)
};

class CppScriptSystem {
public:
    CppScriptSystem();
    ~CppScriptSystem();
    CppScriptSystem(const CppScriptSystem&) = delete;
    CppScriptSystem& operator=(const CppScriptSystem&) = delete;

    void setAssetsRoot(const std::filesystem::path& folder);
    void setBuildFolder(const std::filesystem::path& folder);  // Library/CppScripts del proyecto
    void setSdkFolder(const std::filesystem::path& folder);    // la que contiene cramion/Script.h
    void setHostExecutable(const std::filesystem::path& exe);  // CramionScriptHost.exe
    void setPhysics(physics::PhysicsSystem* physics);
    void setInput(const dm::Input* input);
    // Toda la API para los scripts (el ScriptSystem del juego, en Play).
    void setScriptSystem(ScriptSystem* scripts);
    // Ruta (dentro de Assets) de un asset por su UUID (las propiedades de tipo asset).
    void setAssetPathResolver(std::function<std::string(const Uuid&)> resolver);

    // --- Compilar ---
    // El compilador: el incluido (toolchain/ junto al ejecutable), el de
    // script.cpp.Compiler, clang++ del sistema o Visual Studio. kind:
    // "clang (incluido)", "clang++" o "MSVC". Vacio si no hay.
    static std::string findCompiler(std::string* kind = nullptr);
    // clangd para el IntelliSense (el incluido o el del sistema).
    static std::filesystem::path findClangd();
    // clang-format (el incluido o el del sistema) y formatear un texto de C++.
    // style: "LLVM", "Google", "file" (el .clang-format del proyecto) o
    // "{BasedOnStyle: ..., IndentWidth: 4}". cursor (byte) se mantiene en su sitio.
    static std::filesystem::path findClangFormat();
    static bool formatSource(const std::string& text, const std::filesystem::path& file, const std::string& style,
                             std::string& out, int* cursor = nullptr, std::string* error = nullptr);
    // Otra carpeta del compilador incluido (por defecto, toolchain/ junto al ejecutable).
    static void setToolchainRoot(const std::filesystem::path& folder);
    // Argumentos de compilacion de un .cpp (para clangd: compile_commands.json).
    std::vector<std::string> compileArguments(const std::filesystem::path& source) const;
    // Escribe <proyecto>/compile_commands.json con todos los .cpp de Assets.
    void writeCompileCommands() const;
    bool hasSources() const;
    // Los .cpp de Assets (lo que se compila) y la carpeta del SDK.
    std::vector<std::filesystem::path> sources() const;
    const std::filesystem::path& sdkFolder() const;
    bool upToDate() const;  // la DLL es mas nueva que todas las fuentes
    // La firma de "algo cambio" (para no recompilar lo que ya fallo igual): la
    // fecha del .cpp/.h cambiado mas tarde mas unos ticks que dependen de
    // cuantos archivos hay y de sus rutas (3.1: borrar o renombrar uno tambien
    // cuenta). Solo para comparar con la anterior, no es una fecha de verdad.
    std::filesystem::file_time_type newestSourceTime() const;
    CppCompileResult compile();
    void compileAsync();
    bool compiling() const;
    std::optional<CppCompileResult> takeCompileResult();
    // El juego exportado: la DLL ya compilada (sin compilador).
    void usePrebuilt(const std::filesystem::path& dll);
    // El juego exportado: cargar la DLL en este mismo proceso (sin
    // CramionScriptHost ni cambios de contexto) si script.cpp.InProcess (por
    // defecto si). Sin aislamiento: un fallo de hardware de un script cierra el
    // juego y un bucle infinito lo cuelga. Si la DLL no carga asi, se usa el
    // proceso aparte. El editor no lo llama (aislamiento y recarga en caliente).
    void setInProcess(bool in_process);
    bool inProcess() const;  // la DLL esta cargada en este proceso ahora
    const std::filesystem::path& dll() const;
    std::vector<std::string> classes() const;
    // La prioridad que da la propia clase (static constexpr int kExecutionOrder)
    // en la ultima carga de la DLL; sin cargar aun (antes de Play), la de la
    // ultima compilacion; nullopt si no se conoce.
    std::optional<int> classExecutionOrder(const std::string& cls) const;

    // --- Recarga rapida (3.1, CppBuild.h) ---
    // Corta la compilacion en marcha: sus procesos mueren y sigue la DLL de
    // antes (el resultado llega con cancelled). No espera.
    void cancelCompile();
    // Lo que lleva la compilacion en marcha (el editor pinta "Compilando 12/54").
    struct CompileProgress {
        int total = 0;    // objetos (los .cpp y ScriptMain.cpp del SDK)
        int done = 0;     // terminados (compilados o de la cache)
        int running = 0;  // procesos del compilador en marcha
        int reused = 0;   // de la cache
        bool linking = false;
    };
    CompileProgress compileProgress() const;
    // El nivel -O de las compilaciones del editor: 0 con script.cpp.Debug o con
    // script.cpp.Optimize apagada; si no, script.cpp.EditorOptimization.
    static int editorOptimization();
    // La DLL del juego exportado: siempre -O2 (sin modo Depurar) en su propia
    // carpeta (vacia: Library/CppScripts/export), sin tocar la DLL ni las
    // clases del editor. Los objetos -O2 se reutilizan de una vez a otra.
    // Bloquea hasta terminar (como compile()).
    // portable_paths: sin rutas de este PC en la DLL (cppbuild::Request).
    CppCompileResult compileForExport(const std::filesystem::path& folder = {}, bool portable_paths = false);

    // --- Depurar (3.1) ---
    // El proceso donde corren los scripts: CramionScriptHost o, con la DLL
    // dentro (setInProcess), este mismo. 0 si no hay (fuera de Play).
    std::uint32_t scriptProcessId() const;
    // Hay un depurador conectado a ese proceso. Mientras lo este, una llamada
    // a un script no tiene tiempo maximo (script.cpp.TimeoutMs).
    bool debuggerAttached() const;

    // --- Inspector en vivo (3.1) ---
    // Los Property<T> del script de `entity` tal como estan ahora en Play, en
    // el formato del Inspector ({"$uuid"} para entidades, {"uuid"} para
    // assets). Lee del proceso como mucho script.cpp.LiveInspectorHz veces por
    // segundo (si no, lo ultimo leido): solo cuesta algo si el editor lo pide
    // (el objeto seleccionado). nullopt fuera de Play, sin instancia, con la
    // CVar a 0 o con una DLL anterior a la 3.1 (sin cramion_properties).
    std::optional<std::vector<CppScriptValue>> liveValues(ecs::Entity entity);
    // Cambia propiedades del script en marcha (lo editado en el Inspector en
    // Play; json en el formato del Inspector, null = su valor por defecto).
    bool setLiveValues(ecs::Entity entity, const std::vector<CppScriptValue>& values);

    // --- Play ---
    void start(ecs::World& world);
    void stop();
    bool running() const;
    // Otra DLL (recien compilada) en Play: recarga en caliente. Cada script
    // guarda sus Property<T> y lo que devuelva onBeforeReload(), se cambia el
    // proceso y la DLL, y las instancias nuevas lo recuperan (onAfterReload)
    // sin volver a llamar a awake()/start() (script.cpp.HotReloadKeepState).
    void reload();
    void fixedUpdate(ecs::World& world, float step, int steps);
    void update(ecs::World& world, float delta_seconds);

    const std::vector<ScriptError>& errors() const;
    void clearErrors();
    // Un mensaje por nombre al script de C++ de un objeto (la UI: on_click
    // "OnJugar", on_change...). value_json: el valor (numero, texto, true...).
    void sendMessage(ecs::Entity target, const std::string& method, const std::string& value_json);
    // Mundos grandes: el origen se movio (todos reciben onOriginShift(offset)).
    void shiftOrigin(const core::Vec3& offset);
    // El JSON de una entidad para sendMessage ({"$e": id}).
    std::string entityJson(ecs::Entity e) const;

    struct Stats {
        bool host_running = false;
        std::uint64_t host_memory = 0;  // bytes (memoria privada del proceso)
        int instances = 0;
        int faulted = 0;
        int restarts = 0;
        int reloads = 0;  // recargas en caliente en esta sesion de Play
        std::uint64_t rpcs = 0;  // mensajes con el proceso en el ultimo frame
        // Viajes motor -> proceso en el ultimo update (Create, Call, CallMany...): con
        // script.cpp.BatchCalls, uno por fase en vez de uno por script y evento.
        std::uint64_t requests = 0;
        std::uint64_t calls = 0;  // llamadas al motor en el ultimo frame (con las del lote)
        double frame_ms = 0.0;    // tiempo de los scripts en el ultimo frame
    };
    Stats stats() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Codigo de un paquete sin permiso (ROADMAP 3.5, ver CramionEditor/src/PackageCode.h):
// una carpeta de Assets con este archivo (Assets/Packages/<paquete>/, lo pone
// el Package Manager) no se compila: sus .cpp y .h no entran en la DLL de los
// scripts, ni en el editor ni al exportar, hasta que el usuario lo permita.
inline constexpr const char* kCppBlockedMarker = ".cramion-codigo-bloqueado";

// --- Inspector en vivo (3.1): piezas sin ventana (las usan las pruebas) ---
// Un valor que da un script (Property<T>::current(): {"$e": id} para
// entidades, {"uuid", "path"} para assets, listas...) en el formato que
// guarda el Inspector: {"$uuid": "..."} (o null si no hay entidad) y
// {"uuid": "..."}. entity_uuid: el UUID de una entidad por su id (vacio si no existe).
std::string cppLiveValueToInspector(const std::string& script_json,
                                    const std::function<std::string(std::uint64_t)>& entity_uuid);
// Los nombres de los valores distintos de `before` a `after` (lo que se
// edito en el Inspector), comparando el JSON ya leido (no el texto).
std::vector<std::string> cppChangedValues(const std::vector<CppScriptValue>& before, const std::vector<CppScriptValue>& after);

// --- Depurar (3.1): .vscode/launch.json para conectar un depurador ---
struct CppDebugTarget {
    std::uint32_t pid = 0;          // el proceso de los scripts (scriptProcessId)
    std::string process_name;       // CramionScriptHost.exe, o el editor/juego con la DLL dentro
    std::filesystem::path symbols;  // la carpeta de la DLL y sus .pdb (Library/CppScripts)
};
// El launch.json con las configuraciones de Cramion ("Cramion: ...", lldb de
// CodeLLDB y cppvsdbg de Microsoft) puestas al dia y las demas como estaban.
// existing: el texto que habia (vacio si no habia; con comentarios // vale).
// Si no se puede leer, devuelve uno nuevo y avisa en `warning`.
std::string cppDebugLaunchJson(const std::string& existing, const CppDebugTarget& target, std::string* warning = nullptr);
// Lo escribe en <project_root>/.vscode/launch.json (si el que habia no se podia
// leer, se guarda antes como launch.json.bak). message: que se hizo o el error.
bool writeCppDebugLaunch(const std::filesystem::path& project_root, const CppDebugTarget& target, std::string& message);

}  // namespace cramion::scripting

#endif  // CRAMION_CORE_CPP_SCRIPTS_H
