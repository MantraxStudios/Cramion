#ifndef CRAMION_CORE_CPP_BUILD_H
#define CRAMION_CORE_CPP_BUILD_H

// Compilacion incremental y en paralelo de los scripts de C++ (Cramion 3.1,
// ROADMAP 3.3 "Recarga en caliente que recompila todo a -O2").
//
// Antes: todos los .cpp del proyecto en UN proceso del compilador, archivo
// tras archivo, cada vez que cambiaba algo (Horizonz: 7-9 minutos). Ahora:
//
//   Assets/**/*.cpp --(un proceso por fuente, en paralelo)--> obj/<config>/X-<id>.o
//                                                          \-> enlace (lld) -> scripts_N.dll
//
// Cada objeto se reutiliza mientras no cambie nada de lo que entra en el:
// el contenido del .cpp y de cada cabecera que incluye (el archivo de
// dependencias que escribe el propio compilador: -MMD -MF en clang y g++,
// /sourceDependencies en MSVC), los flags, el compilador y su version y el
// SDK (cramion/*). Una cabecera cambiada solo recompila los .cpp que la
// incluyen.
//
// Nada viejo se cuela en la DLL:
//  - La lista del enlace sale de las fuentes de ahora (no de la carpeta): un
//    .cpp borrado no entra, y su objeto se borra al terminar.
//  - Un objeto solo vale con su registro (.rec), que se escribe despues de que
//    el compilador termine bien y el objeto este en su sitio (se compila a un
//    temporal y se renombra). Una compilacion cortada (cancelar, tiempo
//    maximo, el editor se cierra) o fallida no deja registro: se recompila.
//  - El registro guarda el tamano y la fecha del objeto: si alguien lo cambia
//    o lo deja a medias, no coincide y se recompila.
//  - Si un archivo que entra en el objeto cambia MIENTRAS se compila, el
//    registro no se escribe (el siguiente intento lo recompila).
//  - Cada juego de flags (nivel de optimizacion, compilador...) tiene su
//    carpeta: cambiar de -O1 (editor) a -O2 (exportar) no pisa la otra.
//
// La cabecera del SDK (cramion/Script.h) se precompila (PCH) por juego de
// flags con clang (-include-pch), y la usan los .cpp cuya primera directiva
// lleva a ella (directamente o por su propia cabecera, como la plantilla de
// un script nuevo): para ellos es lo mismo que incluirla primero. Los demas
// se compilan sin PCH. Con MSVC y g++ no hay PCH (ver NOTAS-V31-cpp.md).
//
// Los compiladores se lanzan con prioridad baja (el editor sigue fluido) y
// en un Job Object de Windows (cancelar los mata a todos, tambien si el
// editor se cierra).

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace cramion::scripting::cppbuild {

// Lo que va haciendo (lo lee otro hilo: el editor pinta "Compilando 12/54").
struct Progress {
    std::atomic<int> total{0};      // objetos de esta compilacion (fuentes + ScriptMain.cpp)
    std::atomic<int> done{0};       // terminados (compilados o reutilizados)
    std::atomic<int> running{0};    // procesos del compilador en marcha
    std::atomic<int> reused{0};     // reutilizados de la cache
    std::atomic<bool> linking{false};

    void reset() {
        total = 0;
        done = 0;
        running = 0;
        reused = 0;
        linking = false;
    }
};

struct Request {
    std::string compiler;  // la ruta (CppScriptSystem::findCompiler): clang++, cl.exe, vcvars64.bat o g++
    std::string kind;      // "clang (incluido)", "clang++", "MSVC" o "g++"
    std::filesystem::path assets_root;
    std::filesystem::path sdk_folder;  // la que contiene cramion/Script.h
    std::vector<std::filesystem::path> sources;  // los .cpp de Assets (ScriptMain.cpp del SDK se anade al final)
    std::vector<std::filesystem::path> headers;  // los .h/.hpp de Assets (cabeceras con el mismo nombre: ver cacheKey)
    std::filesystem::path obj_root;  // <Library/CppScripts>/obj
    std::filesystem::path output;    // la DLL (o .so) nueva
    int optimization = 2;            // 0 (-O0), 1 (-O1) o 2 (-O2)
    // Depuracion solo con lineas (clang -gline-tables-only, g++ -g1): pilas y
    // puntos de ruptura por linea, sin variables. En Horizonz, con -O1/-O2,
    // ~30% menos de CPU y ~40% menos de memoria que -g. MSVC sigue con /Z7.
    bool line_tables_only = false;
    // Sin rutas de este PC en la DLL: __FILE__ es relativo a la carpeta del
    // proyecto ("Assets/Scripts/Jugador.cpp") y la DLL nombra su .pdb sin
    // carpeta. El juego exportado hace lo mismo aqui que en el PC de cualquiera
    // (un script que mire junto a __FILE__ no encuentra el proyecto). clang y g++.
    bool portable_paths = false;
    bool incremental = true;         // false: todo en un solo proceso, como antes de la 3.1 (sin cache)
    bool pch = true;                 // cramion/Script.h precompilada (solo clang)
    int jobs = 0;                    // procesos a la vez (0: defaultJobs())
    int timeout_ms = 1800000;        // tiempo maximo de toda la compilacion (30 min, como antes)
    // Archivos que no se borran al limpiar la carpeta de la DLL (la que esta
    // cargada en Play). Tras enlazar se borran las DLL/.pdb anteriores de esa
    // carpeta menos estas.
    std::vector<std::filesystem::path> keep;
    const std::atomic<bool>* cancel = nullptr;  // true: se para todo (los procesos mueren)
    Progress* progress = nullptr;
};

struct FileReport {
    std::string source;        // ruta generica
    bool reused = false;       // de la cache (sin compilar)
    bool ok = false;
    bool pch = false;          // compilado con la cabecera precompilada
    double seconds = 0.0;      // reloj, compilando (0 si reutilizado)
    double cpu_seconds = 0.0;  // CPU del proceso
    double peak_mb = 0.0;      // memoria maxima del proceso (MB; 0 si no se sabe)
};

struct Result {
    bool ok = false;
    bool cancelled = false;
    bool timed_out = false;
    bool linked = false;  // false con ok: nada cambio y se reutiliza la DLL anterior (output)
    std::string log;      // la salida del compilador de cada archivo, en orden, y la del enlace
    std::filesystem::path output;  // la DLL (la nueva o la reutilizada)
    std::string config;   // "clang-mingw -O1 1a2b3c4d", "clang-mingw -O1 -gl 5e6f7a8b"... (la carpeta de los objetos)
    int compiled = 0;
    int reused = 0;
    int failed = 0;
    int jobs = 1;
    bool pch_built = false;
    int pch_used = 0;     // objetos compilados con la PCH
    double prepare_seconds = 0.0;  // mirar la cache (hashes)
    double compile_seconds = 0.0;  // compilar los objetos (reloj)
    double link_seconds = 0.0;
    double total_seconds = 0.0;
    double cpu_seconds = 0.0;      // CPU de todos los procesos del compilador y el enlazador
    std::vector<FileReport> files;
};

// Compila y enlaza. Bloquea hasta terminar (el editor lo llama en su hilo de
// compilacion). Nunca lanza.
Result build(const Request& request);

// Procesos a la vez por defecto: los nucleos logicos menos uno (al menos 1),
// sin pasar de uno por cada 1,5 GB de memoria fisica (un .cpp grande de
// Horizonz llega a ~1 GB con -O2 -g).
int defaultJobs();

// La carpeta de los objetos de un juego de flags (para pruebas y limpieza):
// "<kind> -O<n> <hash>".
std::string configName(const Request& request);

// --- Piezas (las usan las pruebas) ---

// Las dependencias de un archivo .d de clang/g++ (formato Make: "obj: a b \").
// Espacios escapados (\ ), $$ y lineas partidas con \. Sin el objetivo.
std::vector<std::string> parseDepfile(const std::string& text);
// Las cabeceras de un JSON de /sourceDependencies (MSVC): Data.Includes.
std::vector<std::string> parseMsvcDependencies(const std::string& text);
// true si la primera directiva del archivo lleva a cramion/Script.h: un
// #include <cramion/Script.h> (o "cramion/Script.h"), o una cabecera propia
// (buscada como el compilador: junto al archivo, en el SDK y en Assets) cuya
// primera directiva (tras #pragma once o la guarda #ifndef/#define) lleva a
// ella. Para esos .cpp, la PCH (Script.h incluida antes que nada) no cambia
// nada; para los demas (un #define o <cmath> antes) podria, y no la usan.
bool startsWithSdkHeader(const std::filesystem::path& file, const std::filesystem::path& sdk_folder,
                         const std::filesystem::path& assets_root);

}  // namespace cramion::scripting::cppbuild

#endif  // CRAMION_CORE_CPP_BUILD_H
