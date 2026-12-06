// Pruebas de las CVars y de los scripts de C++ aislados (consola, sin GPU).
// La parte de C++ compila de verdad unos scripts (si hay compilador) que
// fallan a proposito: puntero nulo, excepcion, bucle infinito, recursion
// infinita, memoria agotada y abort(). El proceso de la prueba (el "motor")
// tiene que seguir vivo y los scripts sanos, funcionando.
// Devuelve 0 si todo va.

#include "CramionCore/cvar/CVar.h"
#include "CramionCore/ecs/World.h"
#include "CramionCore/ecs/Components.h"
#include "CramionCore/gameplay/Localization.h"
#include "CramionCore/scripting/CppScripts.h"
#include "CramionCore/scripting/DebugDraw.h"
#include "CramionCore/scripting/GameTime.h"
#include "CramionCore/scripting/NativeApi.h"
#include "CramionCore/scripting/ScriptOrder.h"
#include "CramionCore/scripting/Scripting.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <map>
#include <optional>
#include <thread>
#include <string>

using namespace cramion;

namespace {

int failures = 0;
int checks = 0;

void check(bool condition, const std::string& what) {
    ++checks;
    std::printf("  %s %s\n", condition ? "OK   " : "FALLO", what.c_str());
    if (!condition) ++failures;
}

cvar::CVar<int> t_int("test.Entero", 10, "Un entero", cvar::Saved, 0, 100);
cvar::CVar<float> t_float("test.Real", 0.5f, "Un real", cvar::Saved);
cvar::CVar<bool> t_bool("test.Activo", false, "Un bool");
cvar::CVar<std::string> t_text("test.Texto", "hola", "Un texto", cvar::Saved);
cvar::CVar<int> t_readonly("test.SoloLectura", 7, "No se toca", cvar::ReadOnly);
cvar::CVar<bool> t_cheat("test.Truco", false, "Un truco", cvar::Cheat);

void testCVars() {
    std::printf("CVars\n");
    cvar::Registry& reg = cvar::Registry::instance();
    check(reg.find("TEST.entero") == &t_int, "se encuentran por nombre (sin mayusculas)");
    check(t_int.get() == 10 && t_int == 10, "valor por defecto");
    int changes = 0;
    const int id = t_int.onChanged([&](cvar::CVarBase&) { ++changes; });
    t_int = 50;
    t_int = 50;
    check(t_int.get() == 50 && changes == 1, "cambia y avisa (una vez si no cambia)");
    t_int = 500;
    check(t_int.get() == 100, "se recorta a su limite (0 a 100)");
    t_int.removeCallback(id);
    std::string error;
    check(reg.set("test.Real", "2,5", &error) && std::abs(t_float.get() - 2.5f) < 1e-6f, "se cambia por texto (con coma decimal)");
    check(!reg.set("test.Real", "abc", &error) && !error.empty(), "texto que no es numero: error");
    check(reg.set("test.Activo", "on") && t_bool.get(), "bool por texto (on/off, 1/0, true/false)");
    check(!reg.set("test.SoloLectura", "1", &error) && t_readonly.get() == 7, "solo lectura: no se cambia");
    check(reg.set("test.SoloLectura", "1", nullptr, true) && t_readonly.get() == 1, "con force si");
    reg.setCheatsAllowed(false);
    check(!reg.set("test.Truco", "true"), "truco sin trucos permitidos: no");
    reg.setCheatsAllowed(true);
    check(reg.set("test.Truco", "true") && t_cheat.get(), "truco con trucos permitidos: si");

    bool handled = false;
    check(reg.execute("test.Texto \"adios mundo\"", &handled).find("adios mundo") != std::string::npos && handled &&
              t_text.get() == "adios mundo",
          "consola: nombre valor (con comillas)");
    check(reg.execute("test.Entero", &handled).find("= 100") != std::string::npos, "consola: nombre muestra el valor");
    check(reg.execute("cvars test.", &handled).find("6 variables") != std::string::npos, "consola: cvars filtro");
    reg.execute("reset test.Texto");
    check(t_text.get() == "hola", "consola: reset");
    reg.execute("print(1)", &handled);
    check(!handled, "lo que no es de CVars no se queda (va a la consola)");

    // Guardar y leer: solo las Saved que no estan por defecto.
    t_int = 42;
    t_text = "guardado";
    const std::string saved = reg.saveJson();
    check(saved.find("test.Entero") != std::string::npos && saved.find("test.Activo") == std::string::npos,
          "se guardan solo las Saved cambiadas");
    t_int.reset();
    t_text.reset();
    reg.loadJson(saved);
    check(t_int.get() == 42 && t_text.get() == "guardado", "y se leen");
    // Una guardada que aun no existe (la declara un script despues).
    reg.loadJson(R"({"juego.Vidas": 5})");
    cvar::CVarBase* vidas = reg.createDynamic("juego.Vidas", cvar::Type::Int, "3", "Vidas", cvar::Saved);
    check(vidas != nullptr && vidas->toString() == "5", "la de un script recibe su valor guardado al declararse");
    check(reg.createDynamic("juego.Vidas", cvar::Type::String, "x", "") == nullptr, "mismo nombre con otro tipo: no");
    reg.clearDynamic();
    check(reg.find("juego.Vidas") == nullptr, "al parar se quitan las de los scripts");
    check(reg.saveJson().find("juego.Vidas") != std::string::npos, "pero su valor guardado no se pierde");
    t_int.reset();
    t_text.reset();
}

void write(const std::filesystem::path& file, const std::string& text) {
    std::filesystem::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << text;
}

void testCppScripts() {
    std::printf("Scripts de C++ aislados\n");
    scripting::CppScriptSystem::setToolchainRoot(std::filesystem::path(CRAMION_BIN_DIR) / "toolchain");
    std::string kind;
    const std::string compiler = scripting::CppScriptSystem::findCompiler(&kind);
    if (compiler.empty()) {
        std::printf("  (sin compilador de C++: se salta)\n");
        return;
    }
    std::printf("  compilador: %s (%s)\n", kind.c_str(), compiler.c_str());
#if defined(_WIN32)
    check(kind == "clang (incluido)", "usa el compilador incluido con el motor (toolchain/)");
#endif
    if (!scripting::CppScriptSystem::findClangFormat().empty()) {
        // Formatear (clang-format incluido) conservando el cursor.
        const std::string messy = "class A{public:\nint  f( int x ){return x*2;}\n};\n";
        int cursor = static_cast<int>(messy.find("return"));
        std::string formatted, error;
        const bool ok = scripting::CppScriptSystem::formatSource(messy, "A.h", "{BasedOnStyle: Google, IndentWidth: 4}", formatted, &cursor, &error);
        if (!ok) std::printf("    %s\n", error.c_str());
        check(ok && formatted.find("int f(int x)") != std::string::npos && formatted.find("public:") != std::string::npos,
              "formatea C++ con el clang-format incluido");
        check(ok && cursor >= 0 && formatted.compare(static_cast<std::size_t>(cursor), 6, "return") == 0,
              "el cursor queda en el mismo sitio del codigo");
    }
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "cramion_cpp_scripts_test";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    const std::filesystem::path assets = root / "Assets";
    // Mensajes de la UI (on_click...) y un script que usa otro (script<T>()).
    write(assets / "Scripts" / "Mensajes.cpp", R"(#include <cramion/Script.h>
using namespace cramion;
class Buzon : public Script {
public:
    int recibido = 0;
    void awake() override {
        on("OnMover", [this](const Value& v) { entity().setPosition(Vec3{v.asFloat(), 0.0f, 0.0f}); });
    }
    void onOriginShift(const Vec3& offset) override { entity().setName("origen " + std::to_string(static_cast<int>(offset.x))); }
};
class Preguntador : public Script {
public:
    void update(float) override {
        if (Buzon* b = Scene::find("Buzon").script<Buzon>()) {
            b->recibido = 7;
            entity().setName("encontrado " + std::to_string(b->recibido));
        }
    }
};
CRAMION_SCRIPT(Buzon)
CRAMION_SCRIPT(Preguntador)
)");
    write(assets / "Scripts" / "Mover.cpp", R"(#include <cramion/Script.h>
using namespace cramion;
static CVar<float> g_paso("prueba.Paso", 1.0f, "Metros por frame");
class Mover : public Script {
public:
    Property<float> extra{this, "extra", 0.0f, Range(0, 10), Tooltip("Metros extra por frame")};
    Property<Entity> objetivo{this, "objetivo", {}, Requires("Light")};
    Property<int> modo{this, "modo", 1, Options{"Andar", "Correr"}, Header("Movimiento")};
    Property<Color> tinte{this, "tinte", Color(1, 0, 0)};
    Property<Prefab> bala{this, "bala"};
    Property<AudioClip> sonido{this, "sonido"};
    Property<std::vector<float>> pesos{this, "pesos"};
    int frames = 0;
    void start() override {
        Debug::log("Mover empieza en " + entity().name());
        if (objetivo.get()) objetivo->setName("visto por Mover");
        // Toda la API del motor: un aviso con un callback y una malla (un objeto del motor).
        Api::call("Text.onLanguageChanged", {Value([this](const Values& args) { entity().setName("callback " + args[0].asString()); })});
        Value mesh = Api::call("Mesh.cube", {1.0f});
        entity().set("mesh", mesh);
        Api::call("Debug.log", {"desdeCpp " + std::to_string(static_cast<int>(pesos->size()) + modo)});
    }
    void update(float) override {
        ++frames;
        entity().translate(Vec3{g_paso.get() + extra, 0.0f, 0.0f});
        entity().setField("Light", "intensity", static_cast<float>(frames));
    }
};
CRAMION_SCRIPT(Mover)

class Lote : public Script {
public:
    Property<std::vector<Entity>> cajas{this, "cajas"};
    void update(float) override {
        std::vector<Vec3> p = Scene::getPositions(cajas);
        for (Vec3& q : p) q.y += 1.0f;
        Scene::setPositions(cajas, p);
        for (const Entity& c : cajas.get()) c.rotate(Vec3{0.0f, 1.0f, 0.0f});  // sin respuesta: van juntas
    }
};
CRAMION_SCRIPT(Lote)
)");
    write(assets / "Scripts" / "Fallos.cpp", R"(#include <cramion/Script.h>
#include <stdexcept>
#include <vector>
#include <cstdlib>
using namespace cramion;
class PunteroNulo : public Script {
    int frames = 0;
public:
    void update(float) override {
        if (++frames == 3) {
            int* volatile p = nullptr;
            *p = 42;
        }
    }
};
class Lanza : public Script {
public:
    void start() override { throw std::runtime_error("algo salio mal"); }
};
class Bucle : public Script {
public:
    void update(float) override { volatile bool siempre = true; while (siempre) {} }
};
static int recursion(int n) { volatile char hueco[512]; hueco[0] = static_cast<char>(n); return recursion(n + 1) + hueco[0]; }
class Recursion : public Script {
public:
    void update(float) override { recursion(0); }
};
class Memoria : public Script {
public:
    std::vector<std::vector<char>> bloques;
    void update(float) override { for (int i = 0; i < 64; ++i) bloques.emplace_back(64u << 20, 'x'); }
};
class Aborta : public Script {
    int frames = 0;
public:
    void update(float) override { if (++frames == 2) std::abort(); }
};
CRAMION_SCRIPT(PunteroNulo)
CRAMION_SCRIPT(Lanza)
CRAMION_SCRIPT(Bucle)
CRAMION_SCRIPT(Recursion)
CRAMION_SCRIPT(Memoria)
CRAMION_SCRIPT(Aborta)
)");
    // Ciclo de vida (onEnable/onDisable: desactivar no destruye), la API desde
    // otro hilo y un script vacio para medir el lote de eventos (CallMany).
    write(assets / "Scripts" / "Pool.cpp", R"(#include <cramion/Script.h>
#include <cstdint>
#include <string>
#include <thread>
using namespace cramion;
class Pool : public Script {
public:
    int a = 0, e = 0, s = 0, u = 0, d = 0;
    void awake() override { ++a; show(); }
    void onEnable() override { ++e; show(); }
    void start() override { ++s; show(); }
    void update(float) override { ++u; show(); }
    void onDisable() override { ++d; show(); }
    void onDestroy() override { Scene::find("Padre").setName("destruido d" + std::to_string(d)); }
private:
    void show() {
        entity().setName("a" + std::to_string(a) + " e" + std::to_string(e) + " s" + std::to_string(s) + " u" +
                         std::to_string(u) + " d" + std::to_string(d));
    }
};
class Hilo : public Script {
public:
    void start() override {
        std::uint64_t found = 1;
        std::thread t([&found] {
            Debug::log("desde otro hilo");
            found = Scene::find("Hilo").id();
            Api::call("Debug.log", {"otro hilo"});
        });
        t.join();
        entity().setName(found == 0 ? "hilo vacio" : "hilo " + std::to_string(found));
    }
};
class Vacio : public Script {
public:
    void update(float) override {}
};
CRAMION_SCRIPT(Pool)
CRAMION_SCRIPT(Hilo)
CRAMION_SCRIPT(Vacio)
)");
    // Corrutinas e invoke (Coroutine.h), Debug.draw* desde C++ y el orden de
    // ejecucion (kExecutionOrder + script.ExecutionOrder).
    write(assets / "Scripts" / "Corrutinas.cpp", R"(#include <cramion/Script.h>
#include <string>
using namespace cramion;
class Corre : public Script {
public:
    void start() override {
        startCoroutine(pasos());
        invoke([] { Scene::find("Invocado").setName("invocado"); }, 0.04f);
        Debug::drawLine(Vec3{0, 0, 0}, Vec3{0, 3, 0}, Color(1, 0, 0, 0.5f), 10.0f);
        Debug::drawText(Vec3{0, 3, 0}, "hola", Color(1, 1, 0), 10.0f);
        Debug::drawBox(Vec3{0, 0, 0}, Vec3{1, 1, 1}, Quat{}, Color(0, 1, 0), 10.0f, false);
    }
    Task<int> doble(int x) {
        co_await nextFrame();
        co_return x * 2;
    }
    Task<> pasos() {
        entity().setName("c0");
        co_await nextFrame();
        entity().setName("c1");
        co_await waitFrames(2);
        entity().setName("c3");
        const int n = co_await doble(4);
        entity().setName("c" + std::to_string(n));
        co_await waitSeconds(0.1f);
        entity().setName("fin");
    }
};
class Eterna : public Script {
public:
    int vueltas = 0;
    void start() override { startCoroutine(girar()); }
    Task<> girar() {
        for (;;) {
            ++vueltas;
            entity().setName("v" + std::to_string(vueltas));
            co_await nextFrame();
        }
    }
};
static std::string g_orden;
static void anota(const std::string& quien) {
    if (g_orden.size() >= 5) return;
    g_orden += quien;
    if (g_orden.size() == 5) Scene::find("Registro").setName(g_orden);
}
class OrdenA : public Script {
public:
    static constexpr int kExecutionOrder = 10;
    void update(float) override { anota("A"); }
};
class OrdenB : public Script {
public:
    Property<std::string> marca{this, "marca", "B"};
    void update(float) override { anota(marca); }
};
class OrdenC : public Script {
public:
    static constexpr int kExecutionOrder = -5;
    void update(float) override { anota("C"); }
};
class OrdenD : public Script {
public:
    void update(float) override { anota("D"); }
};
CRAMION_SCRIPT(Corre)
CRAMION_SCRIPT(Eterna)
CRAMION_SCRIPT(OrdenA)
CRAMION_SCRIPT(OrdenB)
CRAMION_SCRIPT(OrdenC)
CRAMION_SCRIPT(OrdenD)
)");
    // Segunda tanda: corrutinas desde un mensaje (nextFrame espera de verdad al
    // frame siguiente), un fallo de hardware dentro de una corrutina (se culpa a
    // su duena), el orden cambiado en mitad del Play y Time.timeScale. En su
    // propio archivo (Mensajes.cpp ya es el de Buzon, Preguntador...).
    write(assets / "Scripts" / "Tanda2.cpp", R"(#include <cramion/Script.h>
#include <string>
using namespace cramion;
class Mensajero : public Script {
public:
    void onMessage(const std::string& name, const Value& value) override {
        if (name == "Empieza") startCoroutine(trasMensaje());
        Script::onMessage(name, value);
    }
    Task<> trasMensaje() {
        entity().setName("m0");
        co_await nextFrame();
        entity().setName("m1");
    }
};
class Primera : public Script {
public:
    static constexpr int kExecutionOrder = -1000;  // recibe el evento Time (la primera del orden)
    int n = 0;
    void update(float) override { entity().setName("p" + std::to_string(++n)); }
};
class Rompe : public Script {
public:
    void start() override { startCoroutine(romper()); }
    Task<> romper() {
        entity().setName("r0");
        co_await nextFrame();
        volatile int* nulo = nullptr;
        *nulo = 1;  // fallo de hardware dentro de la corrutina (en el evento Time de Primera)
        entity().setName("r1");
    }
};
class Sigue : public Script {
public:
    void start() override { startCoroutine(girar()); }
    Task<> girar() {
        for (int i = 1;; ++i) {
            entity().setName("s" + std::to_string(i));
            co_await nextFrame();
        }
    }
};
// Las marcas de este frame, en el nombre de "Orden2" (se busca una vez: su
// nombre cambia con las marcas).
static void marca(const char* m) {
    static std::string marcas;
    static std::uint64_t frame = 0;
    static Entity destino;
    if (!destino) destino = Scene::find("Orden2");
    if (Time::frameCount() != frame) marcas.clear();  // las de este frame
    frame = Time::frameCount();
    marcas += m;
    destino.setName(marcas);
}

class MarcaX : public Script {
public:
    void update(float) override { marca("X"); }
};
class MarcaY : public Script {
public:
    void update(float) override { marca("Y"); }
};
class Escala : public Script {
public:
    void start() override {
        Time::setTimeScale(0.25f);
        entity().setName(std::to_string(static_cast<int>(Time::timeScale() * 100.0f + 0.5f)));
    }
};
// Una corrutina que falla antes de su primera espera: dentro del start() que la empieza.
class RompeYa : public Script {
public:
    void start() override { startCoroutine(romper()); }
    Task<> romper() {
        volatile int* nulo = nullptr;
        *nulo = 2;
        entity().setName("siguio");
        co_return;
    }
};
// Corrutinas empezadas en un callback del motor (Text.onLanguageChanged) y en
// onAfterReload (recarga en caliente): fuera de los eventos con frame.
class Idioma : public Script {
public:
    void start() override {
        Api::call("Text.onLanguageChanged", {Value([this](const Values&) { startCoroutine(trasIdioma()); })});
    }
    Task<> trasIdioma() {
        entity().setName("i0");
        co_await nextFrame();
        entity().setName("i1");
    }
};
class IdiomaRompe : public Script {
public:
    void start() override {
        Api::call("Text.onLanguageChanged", {Value([this](const Values&) { startCoroutine(romper()); })});
    }
    Task<> romper() {
        volatile int* nulo = nullptr;
        *nulo = 3;  // en una corrutina que empezo el callback, antes de su primera espera
        co_return;
    }
};
// Y en un mensaje (on_click, Behavior Trees...).
class MensajeRompe : public Script {
public:
    void onMessage(const std::string& name, const Value&) override {
        if (name == "Rompe") startCoroutine(romper());
    }
    Task<> romper() {
        volatile int* nulo = nullptr;
        *nulo = 4;  // en una corrutina que empezo el mensaje, antes de su primera espera
        co_return;
    }
};
class Recarga : public Script {
public:
    void onAfterReload(const Value&) override {
        entity().setName("f" + std::to_string(Time::frameCount()));
        startCoroutine(tras());
    }
    Task<> tras() {
        co_await nextFrame();
        entity().setName("recargado");
    }
};
CRAMION_SCRIPT(Mensajero)
CRAMION_SCRIPT(Primera)
CRAMION_SCRIPT(Rompe)
CRAMION_SCRIPT(Sigue)
CRAMION_SCRIPT(MarcaX)
CRAMION_SCRIPT(MarcaY)
CRAMION_SCRIPT(Escala)
CRAMION_SCRIPT(RompeYa)
CRAMION_SCRIPT(Idioma)
CRAMION_SCRIPT(IdiomaRompe)
CRAMION_SCRIPT(MensajeRompe)
CRAMION_SCRIPT(Recarga)
)");
    // Pruebas del juego (sdk/cramion/Test.h, las corre el script CramionTests).
    write(assets / "Scripts" / "Pruebas.cpp", R"(#include <cramion/Test.h>
using namespace cramion;

// Con Time.timeScale = 0 no llega nunca: la corta su limite (en tiempo real).
CRAMION_TEST_TIMEOUT(Colgada, 0.25f) {
    co_await Test::waitSeconds(1000.0f);
}
CRAMION_TEST(Rapida) {
    Assert::isTrue(true, "va");
}
)");
    // La plantilla de un script nuevo: Plantilla.h (clase) + Plantilla.cpp (metodos).
    write(assets / "Scripts" / "Plantilla.h", scripting::cppScriptHeaderTemplate("Plantilla"));
    write(assets / "Scripts" / "Plantilla.cpp", scripting::cppScriptTemplate("Plantilla"));
    scripting::CppScriptSystem cpp;
    cpp.setAssetsRoot(assets);
    cpp.setBuildFolder(root / "Library" / "CppScripts");
    cpp.setSdkFolder(CRAMION_SDK_DIR);
    #if defined(_WIN32)
    cpp.setHostExecutable(std::filesystem::path(CRAMION_BIN_DIR) / "CramionScriptHost.exe");
#else
    cpp.setHostExecutable(std::filesystem::path(CRAMION_BIN_DIR) / "CramionScriptHost");
#endif
    check(cpp.hasSources() && !cpp.upToDate(), "hay fuentes y la DLL no esta al dia");
    cpp.compileAsync();
    while (cpp.compiling()) std::this_thread::sleep_for(std::chrono::milliseconds(20));
    const std::optional<scripting::CppCompileResult> taken = cpp.takeCompileResult();
    const scripting::CppCompileResult built = taken.value_or(scripting::CppCompileResult{});
    if (!built.ok) {
        for (const auto& e : built.errors) std::printf("    %s:%d %s\n", e.file.c_str(), e.line, e.message.c_str());
        std::printf("%s\n", built.log.substr(0, 3000).c_str());
    }
    check(built.ok, "compila (" + std::to_string(built.seconds).substr(0, 4) + " s, con la descripcion)");
    if (!built.ok) return;
    check(std::filesystem::exists(root / "compile_commands.json"), "escribe compile_commands.json para clangd");
    {
        std::ifstream in(root / "compile_commands.json", std::ios::binary);
        std::stringstream text;
        text << in.rdbuf();
        check(text.str().find("Plantilla.h") != std::string::npos && text.str().find("c++-header") != std::string::npos,
              "las cabeceras van como C++ (-x c++-header) en compile_commands.json");
    }
    const scripting::CppClassInfo* plantilla = scripting::findCppScriptClass("Plantilla");
    check(plantilla != nullptr && plantilla->file == "Scripts/Plantilla.cpp" && plantilla->properties.size() == 3,
          "la plantilla .h + .cpp compila y se describe (3 propiedades, archivo .cpp)");
    // El kExecutionOrder de cada clase ya sale de la descripcion: la tabla del
    // editor lo ensena antes de Play (sin scripts cargados), y queda en schema.json.
    check(cpp.classExecutionOrder("Primera") == -1000 && cpp.classExecutionOrder("OrdenC") == -5 &&
              cpp.classExecutionOrder("OrdenD") == 0 && !cpp.classExecutionOrder("NoHay").has_value(),
          "kExecutionOrder de cada clase al compilar (antes de cargar los scripts)");
    {
        std::ifstream in(root / "Library" / "CppScripts" / "schema.json", std::ios::binary);
        std::stringstream text;
        text << in.rdbuf();
        check(text.str().find("\"order\": -1000") != std::string::npos, "y se guarda en schema.json");
    }

    // Lo que declara cada clase (el Inspector).
    const scripting::CppClassInfo* mover_info = scripting::findCppScriptClass("Mover");
    check(mover_info != nullptr && mover_info->file == "Scripts/Mover.cpp", "describe la clase y su archivo (Scripts/Mover.cpp)");
    check(scripting::cppScriptClassesInFile("Scripts/Fallos.cpp").size() == 6, "las 6 clases de Fallos.cpp");
    if (mover_info != nullptr) {
        std::map<std::string, const scripting::CppPropertyInfo*> props;
        for (const auto& p : mover_info->properties) props[p.name] = &p;
        check(props.size() == 7, "7 propiedades");
        check(props["extra"] != nullptr && props["extra"]->kind == "float" && props["extra"]->has_range && props["extra"]->max == 10.0 &&
                  props["extra"]->tooltip == "Metros extra por frame",
              "float con rango y tooltip");
        check(props["objetivo"] != nullptr && props["objetivo"]->kind == "entity" && props["objetivo"]->type == "Light",
              "entidad que requiere Light");
        check(props["modo"] != nullptr && props["modo"]->kind == "enum" && props["modo"]->options.size() == 2 &&
                  props["modo"]->header == "Movimiento",
              "enum con opciones y cabecera");
        check(props["tinte"] != nullptr && props["tinte"]->kind == "color", "color");
        check(props["bala"] != nullptr && props["bala"]->kind == "asset" && props["bala"]->type == "7", "asset Prefab (tipo 7)");
        check(props["sonido"] != nullptr && props["sonido"]->kind == "file" && props["sonido"]->type == "1", "archivo de audio");
        check(props["pesos"] != nullptr && props["pesos"]->kind == "list" && props["pesos"]->element == "float", "lista de float");
    }

    // Errores de compilacion: con archivo y linea.
    {
        scripting::CppScriptSystem broken;
        const std::filesystem::path other = root / "Roto";
        write(other / "Assets" / "Malo.cpp", "#include <cramion/Script.h>\nint x = ;\n");
        broken.setAssetsRoot(other / "Assets");
        broken.setBuildFolder(other / "Library");
        broken.setSdkFolder(CRAMION_SDK_DIR);
        const scripting::CppCompileResult r = broken.compile();
        check(!r.ok && !r.errors.empty() && r.errors[0].file == "Malo.cpp" && r.errors[0].line == 2,
              "un error de compilacion da archivo y linea (Malo.cpp:2)");
    }

    ecs::World world;
    const auto make = [&](const char* name, const char* cls) {
        ecs::Entity e = world.create(name);
        scripting::CppScript& s = e.add<scripting::CppScript>();
        s.class_name = cls;
        return e;
    };
    ecs::Entity lampara = world.create("Lampara");
    lampara.add<ecs::Light>();
    ecs::Entity mover = make("Movil", "Mover");
    scripting::CppScript& ms = mover.get<scripting::CppScript>();
    ms.setValue("extra", "0.5");
    ms.setValue("objetivo", "{\"$uuid\":\"" + lampara.uuid().toString() + "\"}");
    ms.setValue("pesos", "[1,2,3]");
    mover.add<ecs::Light>();
    ecs::Entity lote = make("Lote", "Lote");
    std::vector<ecs::Entity> cajas;
    std::string lista = "[";
    for (int i = 0; i < 3; ++i) {
        cajas.push_back(world.create("Caja"));
        lista += std::string(i > 0 ? "," : "") + "{\"$uuid\":\"" + cajas.back().uuid().toString() + "\"}";
    }
    lote.get<scripting::CppScript>().setValue("cajas", lista + "]");
    ecs::Entity buzon = make("Buzon", "Buzon");
    ecs::Entity preguntador = make("Preguntador", "Preguntador");
    for (const char* cls : {"PunteroNulo", "Lanza", "Bucle", "Recursion", "Memoria", "Aborta", "NoExiste"}) make(cls, cls);

    // Los scripts del juego (toda la API para los scripts de C++).
    scripting::ScriptSystem scripts;
    std::vector<std::string> logs;
    scripts.setLog([&logs](int, const std::string& message) { logs.push_back(message); });
    scripts.start(world);
    cpp.setScriptSystem(&scripts);

    cvar::Registry::instance().set("script.cpp.TimeoutMs", "1500");
    cvar::Registry::instance().set("script.cpp.MemoryLimitMB", "256");
    cpp.start(world);
    const auto t0 = std::chrono::steady_clock::now();
    for (int frame = 0; frame < 12; ++frame) cpp.update(world, 1.0f / 60.0f);
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    const auto errors = cpp.errors();
    const auto has = [&](const std::string& who, const std::string& text) {
        for (const auto& e : errors) {
            if (e.message.find(who) != std::string::npos && e.message.find(text) != std::string::npos) return true;
        }
        return false;
    };
    for (const auto& e : errors) std::printf("    [%s:%d] %s\n", e.file.c_str(), e.line, e.message.c_str());
    check(true, "el motor sigue vivo tras todos los fallos (" + std::to_string(seconds).substr(0, 4) + " s)");
    check(has("PunteroNulo", "acceso a memoria invalido") && has("PunteroNulo", "puntero nulo"), "puntero nulo: atrapado y explicado");
    bool line_found = false;
    for (const auto& e : errors) line_found = line_found || (e.file.find("Fallos.cpp") != std::string::npos && e.line == 12);
    check(line_found, "el fallo dice el archivo y la linea (Fallos.cpp:12)");
    check(has("Lanza", "algo salio mal"), "excepcion de C++: su mensaje");
    check(has("Bucle", "bucle infinito"), "bucle infinito: cortado por tiempo");
    check(has("Recursion", "desbordamiento de pila"), "recursion infinita: pila llena atrapada");
    check(has("Memoria", "bad") || has("Memoria", "memoria") || has("Memoria", "excepcion"), "memoria agotada (tope de memoria del proceso)");
    check(has("Aborta", "abort"), "abort(): el proceso cae y se informa");
    check(has("NoExiste", "no hay ninguna clase"), "clase que no existe: aviso con las que hay");
    const float x = mover.worldPosition().x;
    check(x > 10.0f, "el script sano sigue moviendose a pesar de todo (x = " + std::to_string(x) + ")");
    check(lampara.name() == "visto por Mover", "Property<Entity>: la referencia del Inspector llega como entidad");
    check(mover.get<ecs::Light>().intensity > 3.0f, "setField cambia un componente del motor");
    check(cvar::Registry::instance().find("prueba.Paso") != nullptr, "la CVar del script esta en el registro");
    // Puente con la API: un valor calculado en C++ y una malla del motor puesta en la entidad.
    bool logged = false;
    for (const std::string& l : logs) logged = logged || l == "desdeCpp 4";
    check(logged, "Api::call desde C++ (3 pesos de la lista + modo 1 = 4)");
    check(mover.has<ecs::MeshRenderer>() && mover.get<ecs::MeshRenderer>().mesh != nullptr,
          "un objeto del motor (Mesh.cube) como handle, puesto en entity.mesh");
    // Un callback del script llamado por el motor (cambio de idioma).
    gameplay::localization().languages.push_back({"xx", "Prueba"});
    scripts.nativeApi().call("Text.setLanguage", {scripting::api::Value("xx")});
    cpp.update(world, 1.0f / 60.0f);
    check(mover.name() == "callback xx", "callback de C++ llamado por el motor (" + mover.name() + ")");
    // Lote: muchas posiciones en un mensaje.
    check(cajas[0].worldPosition().y > 5.0f && cajas[2].worldPosition().y > 5.0f, "getPositions/setPositions en lote");
    // Un boton de la UI (on_click "OnMover") llega al script de C++.
    cpp.sendMessage(buzon, "OnMover", "5");
    cpp.update(world, 1.0f / 60.0f);
    check(std::abs(buzon.worldPosition().x - 5.0f) < 0.01f, "mensaje de la UI a un script de C++ (Script::on)");
    cpp.shiftOrigin(core::Vec3{100.0f, 0.0f, 0.0f});
    cpp.update(world, 1.0f / 60.0f);
    check(buzon.name() == "origen 100", "onOriginShift llega a los scripts de C++ (" + buzon.name() + ")");
    check(preguntador.name() == "encontrado 7", "un script usa el de otro objeto: script<T>() (" + preguntador.name() + ")");
    const scripting::CppScriptSystem::Stats stats = cpp.stats();
    check(stats.faulted == 7, "7 scripts desactivados (" + std::to_string(stats.faulted) + ")");
    check(stats.restarts >= 2, "el proceso se rearranco tras caer (" + std::to_string(stats.restarts) + " veces)");
    check(stats.calls > stats.rpcs, "las llamadas sin respuesta van en lote (" + std::to_string(stats.calls) + " llamadas en " +
                                         std::to_string(stats.rpcs) + " mensajes)");
    cvar::Registry::instance().set("prueba.Paso", "10");
    const float before = mover.worldPosition().x;
    cpp.update(world, 1.0f / 60.0f);
    check(mover.worldPosition().x - before > 9.0f, "la CVar se cambia desde el motor y el script la ve");
    cpp.stop();
    scripts.stop();
    check(!cpp.running(), "parar cierra el proceso");

    // Desactivar el objeto o el script no destruye la instancia (pool de objetos).
    {
        ecs::World pool_world;
        ecs::Entity padre = pool_world.create("Padre");
        ecs::Entity bala = pool_world.create("Bala", padre);
        bala.add<scripting::CppScript>().class_name = "Pool";
        ecs::Entity hilo = pool_world.create("Hilo");
        hilo.add<scripting::CppScript>().class_name = "Hilo";
        scripting::ScriptSystem pool_scripts;
        pool_scripts.start(pool_world);
        cpp.setScriptSystem(&pool_scripts);
        cpp.start(pool_world);
        const float dt = 1.0f / 60.0f;
        for (int i = 0; i < 3; ++i) cpp.update(pool_world, dt);
        check(bala.name() == "a1 e1 s1 u3 d0", "orden: awake, onEnable, start y update (" + bala.name() + ")");
        padre.setActive(false);
        cpp.update(pool_world, dt);
        cpp.update(pool_world, dt);
        check(bala.name() == "a1 e1 s1 u3 d1", "desactivar el padre: onDisable y sin update (" + bala.name() + ")");
        padre.setActive(true);
        cpp.update(pool_world, dt);
        check(bala.name() == "a1 e2 s1 u4 d1", "reactivar: onEnable sin awake ni start, con sus variables (" + bala.name() + ")");
        bala.get<scripting::CppScript>().enabled = false;
        cpp.update(pool_world, dt);
        bala.get<scripting::CppScript>().enabled = true;
        cpp.update(pool_world, dt);
        check(bala.name() == "a1 e3 s1 u5 d2", "desactivar y activar el componente: onDisable / onEnable (" + bala.name() + ")");
        bala.remove<scripting::CppScript>();
        cpp.update(pool_world, dt);
        check(padre.name() == "destruido d3", "quitar el componente: onDisable y despues onDestroy (" + padre.name() + ")");
        check(hilo.name() == "hilo vacio", "la API desde otro hilo devuelve vacio sin romper el canal (" + hilo.name() + ")");
        check(cpp.stats().faulted == 0 && cpp.running(), "el proceso sigue sano tras las llamadas desde otro hilo");
        cpp.stop();
        pool_scripts.stop();
    }

    // Corrutinas, invoke, Debug.draw* desde C++ y orden de ejecucion.
    {
        ecs::World co_world;
        ecs::Entity registro = co_world.create("Registro");
        ecs::Entity invocado = co_world.create("Invocado");
        ecs::Entity corre = co_world.create("Corre");
        corre.add<scripting::CppScript>().class_name = "Corre";
        ecs::Entity eterna = co_world.create("Eterna");
        eterna.add<scripting::CppScript>().class_name = "Eterna";
        // Creados en este orden: A (10), B1 (0), C (-5), B2 (0), D (0, pero -20 en los ajustes del proyecto).
        const auto orden = [&](const char* name, const char* cls, const char* marca) {
            ecs::Entity e = co_world.create(name);
            scripting::CppScript& sc = e.add<scripting::CppScript>();
            sc.class_name = cls;
            if (marca != nullptr) sc.setValue("marca", std::string("\"") + marca + "\"");
        };
        orden("A", "OrdenA", nullptr);
        orden("B1", "OrdenB", "1");
        orden("C", "OrdenC", nullptr);
        orden("B2", "OrdenB", "2");
        orden("D", "OrdenD", nullptr);
        cvar::Registry::instance().set("script.ExecutionOrder", "OrdenD=-20");
        debugdraw::shared().setEditor(true);
        debugdraw::shared().clear();
        scripting::ScriptSystem co_scripts;
        co_scripts.start(co_world);
        cpp.setScriptSystem(&co_scripts);
        cpp.start(co_world);
        const float dt = 1.0f / 60.0f;
        cpp.update(co_world, dt);  // awake, onEnable, start (la corrutina corre hasta su primera espera) y update
        check(corre.name() == "c0", "startCoroutine corre ya hasta su primera espera (" + corre.name() + ")");
        check(registro.name() == "DC12A",
              "orden de ejecucion: prioridad (script.ExecutionOrder y kExecutionOrder) y despues creacion (" + registro.name() + ")");
        // Debug.draw* desde C++ (con su color y alfa) llega al motor.
        const debugdraw::DebugDraw& dd = debugdraw::shared();
        check(dd.lineCount() == 13 && dd.textCount() == 1, "Debug::drawLine/drawBox/drawText desde C++ (" + std::to_string(dd.lineCount()) +
                                                                 " segmentos, " + std::to_string(dd.textCount()) + " texto)");
        gfx::OverlayGeometry g;
        debugdraw::shared().build(g);
        check(g.lines.size() == 2 && g.top_lines.size() == 24 && ((g.lines[0].color >> 24) & 0xFFu) == 128,
              "con su color y alfa; la caja sin profundidad va encima");
        cpp.update(co_world, dt);
        check(corre.name() == "c1", "nextFrame: sigue en el frame siguiente (" + corre.name() + ")");
        cpp.update(co_world, dt);
        cpp.update(co_world, dt);
        check(corre.name() == "c3", "waitFrames(2) (" + corre.name() + ")");
        check(invocado.name() == "invocado", "invoke(fn, 0,04 s) salto (" + invocado.name() + ")");
        cpp.update(co_world, dt);
        check(corre.name() == "c8", "co_await de una Task<int> con su resultado (" + corre.name() + ")");
        for (int i = 0; i < 8; ++i) cpp.update(co_world, dt);
        check(corre.name() == "fin", "waitSeconds(0,1) y la corrutina termina (" + corre.name() + ")");
        const std::string vueltas = eterna.name();
        eterna.get<scripting::CppScript>().enabled = false;  // onDisable: se para
        cpp.update(co_world, dt);
        cpp.update(co_world, dt);
        check(eterna.name() == vueltas && vueltas.size() > 1, "desactivar el script para su corrutina (" + eterna.name() + ")");
        eterna.get<scripting::CppScript>().enabled = true;
        cpp.update(co_world, dt);
        check(eterna.name() == vueltas, "y al reactivarlo no vuelve sola (como Unity)");
        check(cpp.stats().faulted == 0, "sin scripts desactivados por fallos");
        cpp.stop();
        co_scripts.stop();
        debugdraw::shared().setEditor(false);
        cvar::Registry::instance().find("script.ExecutionOrder")->reset();
    }
    // Segunda tanda: nextFrame desde un mensaje, fallo de hardware en una
    // corrutina, orden cambiado en Play y Time.timeScale desde C++.
    {
        ecs::World w2;
        ecs::Entity orden2 = w2.create("Orden2");
        const auto make = [&](const char* name, const char* cls) {
            ecs::Entity e = w2.create(name);
            e.add<scripting::CppScript>().class_name = cls;
            return e;
        };
        ecs::Entity primera = make("Primera", "Primera");
        ecs::Entity mensajero = make("Mensajero", "Mensajero");
        ecs::Entity rompe = make("Rompe", "Rompe");
        ecs::Entity sigue = make("Sigue", "Sigue");
        make("MarcaX", "MarcaX");
        make("MarcaY", "MarcaY");
        ecs::Entity escala = make("Escala", "Escala");
        cvar::Registry::instance().set("script.ExecutionOrder", "MarcaX=1; MarcaY=2");
        cvar::Registry::instance().set("script.cpp.TimeoutMs", "3000");
        scripting::ScriptSystem w2_scripts;
        w2_scripts.start(w2);
        cpp.setScriptSystem(&w2_scripts);
        cpp.clearErrors();
        cpp.start(w2);
        const float dt = 1.0f / 60.0f;
        // Cada vuelta del bucle del juego: gametime::beginFrame y despues los scripts.
        const auto loop = [&] {
            gametime::beginFrame(dt);
            cpp.update(w2, dt);
        };
        loop();  // awake, start (Rompe y Sigue empiezan sus corrutinas), update
        check(orden2.name() == "XY", "orden de los ajustes del proyecto (" + orden2.name() + ")");
        check(escala.name() == "25" && std::abs(gametime::scale() - 0.25f) < 1e-6f,
              "Time::setTimeScale / timeScale desde C++ (" + escala.name() + ")");
        gametime::reset();
        cvar::Registry::instance().set("script.ExecutionOrder", "MarcaX=2; MarcaY=1");
        loop();
        check(orden2.name() == "YX", "cambiar script.ExecutionOrder en Play reordena lo ya creado (" + orden2.name() + ")");
        // El fallo de hardware de Rompe salto en el Time de este frame (que recibe Primera).
        const std::string p_before = primera.name();
        bool blamed = false, wrong = false;
        for (const auto& e : cpp.errors()) {
            std::printf("    [%s:%d] %s\n", e.file.c_str(), e.line, e.message.c_str());
            blamed = blamed || (e.message.find("Rompe") != std::string::npos && e.message.find("corrutina") != std::string::npos);
            wrong = wrong || e.message.find("Primera") != std::string::npos;
        }
        check(blamed && !wrong, "un fallo de hardware en una corrutina se culpa a su script dueno, no a quien recibio el Time");
        check(rompe.name() == "r0" && cpp.stats().faulted == 1, "solo se desactiva el dueno (Rompe)");
        const std::string s_before = sigue.name();
        loop();
        check(primera.name() != p_before && sigue.name() != s_before,
              "las demas siguen: update y corrutinas tras el fallo (" + primera.name() + ", " + sigue.name() + ")");
        // Un mensaje tras los scripts del frame (la interfaz): nextFrame sigue en el frame siguiente.
        cpp.sendMessage(mensajero, "Empieza", "null");
        check(mensajero.name() == "m0", "startCoroutine desde onMessage corre hasta su primera espera");
        loop();
        check(mensajero.name() == "m1", "mensaje tras el frame: nextFrame sigue en el frame siguiente (" + mensajero.name() + ")");
        // Un mensaje al empezar la vuelta, antes de los scripts de C++ (otro sistema): el frame que empieza.
        gametime::beginFrame(dt);
        cpp.sendMessage(mensajero, "Empieza", "null");
        cpp.update(w2, dt);
        check(mensajero.name() == "m0", "mensaje antes de los scripts del frame: nextFrame no sigue en ese mismo frame (" +
                                            mensajero.name() + ")");
        loop();
        check(mensajero.name() == "m1", "y sigue en el siguiente (" + mensajero.name() + ")");
        cpp.stop();
        w2_scripts.stop();
        gametime::reset();
        cvar::Registry::instance().find("script.ExecutionOrder")->reset();
        cvar::Registry::instance().set("script.cpp.TimeoutMs", "1500");
        cpp.clearErrors();
    }
    // Una corrutina que falla antes de su primera espera, en el mismo start()
    // que la empieza: la culpa es de su duena, que es quien recibio la llamada
    // (con lotes, Op::CallMany, y sin ellos, Op::Call). Las demas siguen.
    for (const bool batched : {true, false}) {
        ecs::World w3;
        const auto make3 = [&](const char* name, const char* cls) {
            ecs::Entity e = w3.create(name);
            e.add<scripting::CppScript>().class_name = cls;
            return e;
        };
        ecs::Entity rompe_ya = make3("RompeYa", "RompeYa");
        ecs::Entity sigue3 = make3("Sigue", "Sigue");
        cvar::Registry::instance().set("script.cpp.BatchCalls", batched ? "true" : "false");
        cvar::Registry::instance().set("script.cpp.TimeoutMs", "3000");
        scripting::ScriptSystem w3_scripts;
        w3_scripts.start(w3);
        cpp.setScriptSystem(&w3_scripts);
        cpp.clearErrors();
        cpp.start(w3);
        const float dt = 1.0f / 60.0f;
        for (int i = 0; i < 3; ++i) {
            gametime::beginFrame(dt);
            cpp.update(w3, dt);
        }
        bool blamed = false;
        for (const auto& e : cpp.errors()) {
            std::printf("    [%s:%d] %s\n", e.file.c_str(), e.line, e.message.c_str());
            blamed = blamed || (e.message.find("RompeYa") != std::string::npos && e.message.find("corrutina") != std::string::npos);
        }
        const std::string mode = batched ? " (con lotes)" : " (sin lotes)";
        check(blamed && cpp.stats().faulted == 1 && rompe_ya.name() == "RompeYa",
              "una corrutina que falla en el start() que la empieza: se culpa y se desactiva su duena" + mode);
        const std::string s3 = sigue3.name();
        check(s3.size() >= 2 && s3[0] == 's' && s3 != "s1", "las demas corrutinas siguen (" + s3 + ")" + mode);
        cpp.stop();
        w3_scripts.stop();
        cpp.clearErrors();
    }
    cvar::Registry::instance().find("script.cpp.BatchCalls")->reset();
    cvar::Registry::instance().set("script.cpp.TimeoutMs", "1500");
    // Test.h (el script CramionTests): el limite de cada prueba va en tiempo
    // real. Con Time.timeScale = 0 la prueba que espera tiempo del juego no
    // sigue nunca, pero su limite (0,25 s) la corta igual y corre la siguiente.
    {
        ecs::World w4;
        w4.create("Pruebas").add<scripting::CppScript>().class_name = "CramionTests";
        scripting::ScriptSystem w4_scripts;
        w4_scripts.start(w4);
        cpp.setScriptSystem(&w4_scripts);
        cpp.clearErrors();
        gametime::reset();
        gametime::setScale(0.0f);
        cpp.start(w4);
        const float dt = 1.0f / 60.0f;
        scripting::api::Value r;
        for (int i = 0; i < 90; ++i) {  // 1,5 s reales como mucho
            cpp.update(w4, gametime::beginFrame(dt));
            r = w4_scripts.nativeApi().call("Test.results", {});
            if (r["done"].truthy()) break;
        }
        const bool done = r["done"].truthy() && r["cases"].size() == 2;
        const std::string failure = done ? r["cases"][0]["failure"].asString() : std::string();
        check(done && r["cases"][0]["name"].asString() == "Colgada" && failure.find("tiempo agotado") != std::string::npos,
              "Test.h: el limite de la prueba va en tiempo real (con Time.timeScale = 0 tambien corta) (" + failure + ")");
        check(done && r["passed"].asNumber() == 1 && r["failed"].asNumber() == 1 && r["cases"][1]["passed"].truthy(),
              "y despues corre la siguiente (Rapida)");
        check(cpp.errors().empty() && cpp.stats().faulted == 0, "el ejecutor de pruebas sin errores");
        cpp.stop();
        w4_scripts.stop();
        gametime::reset();
        cpp.clearErrors();
    }
    // Revision: corrutinas empezadas fuera de los eventos con frame. En un
    // callback (cambio de idioma: llega al empezar el frame, antes de cualquier
    // evento) y en onAfterReload (proceso nuevo: no sabia el frame, Time a 0).
    // Un fallo de hardware en la corrutina de un callback se culpa a su duena.
    {
        ecs::World w5;
        const auto make5 = [&](const char* name, const char* cls) {
            ecs::Entity e = w5.create(name);
            e.add<scripting::CppScript>().class_name = cls;
            return e;
        };
        ecs::Entity idioma = make5("Idioma", "Idioma");
        make5("IdiomaRompe", "IdiomaRompe");
        ecs::Entity mensaje_rompe = make5("MensajeRompe", "MensajeRompe");
        ecs::Entity recarga = make5("Recarga", "Recarga");
        cvar::Registry::instance().set("script.cpp.TimeoutMs", "3000");
        scripting::ScriptSystem w5_scripts;
        w5_scripts.start(w5);
        cpp.setScriptSystem(&w5_scripts);
        cpp.clearErrors();
        cpp.start(w5);
        const float dt = 1.0f / 60.0f;
        const auto loop = [&] {
            gametime::beginFrame(dt);
            cpp.update(w5, dt);
        };
        loop();  // awake y start: Idioma e IdiomaRompe se apuntan al cambio de idioma
        check(cpp.classExecutionOrder("Primera") == -1000 && !cpp.classExecutionOrder("NoHay").has_value(),
              "kExecutionOrder de cada clase de la DLL cargada (tabla de Configuracion del motor)");
        gameplay::localization().languages.push_back({"zz", "Otra"});
        w5_scripts.nativeApi().call("Text.setLanguage", {scripting::api::Value("zz")});
        loop();  // los callbacks, al empezar el frame
        check(idioma.name() == "i0", "nextFrame desde un callback: no sigue en el mismo frame (" + idioma.name() + ")");
        bool blamed = false;
        for (const auto& e : cpp.errors()) {
            std::printf("    [%s:%d] %s\n", e.file.c_str(), e.line, e.message.c_str());
            blamed = blamed || (e.message.find("IdiomaRompe") != std::string::npos && e.message.find("corrutina") != std::string::npos);
        }
        check(blamed && cpp.stats().faulted == 1, "un fallo de hardware en una corrutina que empezo un callback: se culpa y se "
                                                  "desactiva su duena (IdiomaRompe)");
        // Lo mismo en una corrutina que empezo un mensaje (entre dos frames, como un boton de la UI).
        cpp.clearErrors();
        cpp.sendMessage(mensaje_rompe, "Rompe", "null");
        bool blamed_message = false;
        for (const auto& e : cpp.errors()) {
            std::printf("    [%s:%d] %s\n", e.file.c_str(), e.line, e.message.c_str());
            blamed_message = blamed_message || (e.message.find("MensajeRompe") != std::string::npos &&
                                                e.message.find("corrutina") != std::string::npos);
        }
        check(blamed_message && cpp.stats().faulted == 2, "y en una corrutina que empezo un mensaje (MensajeRompe)");
        loop();
        check(idioma.name() == "i1", "y sigue en el frame siguiente (" + idioma.name() + ")");
        cpp.reload();  // recarga en caliente (la misma DLL): onAfterReload en vez de awake/start
        loop();
        const std::string after = recarga.name();
        check(after.size() > 1 && after[0] == 'f' && after != "f0",
              "onAfterReload sabe el frame (Time::frameCount) antes de lanzar sus corrutinas (" + after + ")");
        loop();
        check(recarga.name() == "recargado", "su corrutina (nextFrame) sigue en el frame siguiente, no en el de la recarga (" +
                                                 recarga.name() + ")");
        cpp.stop();
        w5_scripts.stop();
        cvar::Registry::instance().set("script.cpp.TimeoutMs", "1500");
        cpp.clearErrors();
    }
    // El texto de los ajustes del proyecto (script.ExecutionOrder).
    {
        const auto parsed = scripting::parseExecutionOrder(" Jugador = -100; Camara:50,\nEnemigo=+7 ; roto ; Malo=x ;=3");
        check(parsed.size() == 3 && parsed.at("Jugador") == -100 && parsed.at("Camara") == 50 && parsed.at("Enemigo") == 7,
              "script.ExecutionOrder: \"Clase=prioridad\" separados por ; , o lineas (lo que no se entiende se salta)");
        check(scripting::ScriptOrderKey{-1, 9} < scripting::ScriptOrderKey{0, 1} &&
                  scripting::ScriptOrderKey{0, 1} < scripting::ScriptOrderKey{0, 2},
              "orden: prioridad y despues creacion");
    }

    // Un viaje por fase (script.cpp.BatchCalls) frente a uno por script y evento.
    {
        ecs::World bench;
        constexpr int kScripts = 300;
        constexpr int kFrames = 30;
        for (int i = 0; i < kScripts; ++i) bench.create("Vacio").add<scripting::CppScript>().class_name = "Vacio";
        scripting::ScriptSystem bench_scripts;
        bench_scripts.start(bench);
        cpp.setScriptSystem(&bench_scripts);
        const auto run = [&](bool batched, std::uint64_t& requests) {
            cvar::Registry::instance().set("script.cpp.BatchCalls", batched ? "true" : "false");
            cpp.start(bench);
            cpp.update(bench, 1.0f / 60.0f);  // crea las instancias (awake, onEnable, start)
            const auto t = std::chrono::steady_clock::now();
            for (int f = 0; f < kFrames; ++f) cpp.update(bench, 1.0f / 60.0f);
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count() / kFrames;
            requests = cpp.stats().requests;
            cpp.stop();
            return ms;
        };
        // Vacio solo tiene update: con script.cpp.SkipEmptyEvents su lateUpdate
        // ni se envia. El lote se mide con todos los eventos.
        std::uint64_t skip_requests = 0, one_requests = 0, batch_requests = 0;
        run(false, skip_requests);
        cvar::Registry::instance().set("script.cpp.SkipEmptyEvents", "false");
        const double one_ms = run(false, one_requests);
        const double batch_ms = run(true, batch_requests);
        cvar::Registry::instance().set("script.cpp.SkipEmptyEvents", "true");
        check(skip_requests < one_requests, "sin enviar lateUpdate a quien no lo tiene (" + std::to_string(skip_requests) +
                                                " viajes frente a " + std::to_string(one_requests) + ")");
        char text[200];
        std::snprintf(text, sizeof(text), "%d scripts: %.3f ms y %llu viajes por frame uno a uno, %.3f ms y %llu en lote", kScripts,
                      one_ms, static_cast<unsigned long long>(one_requests), batch_ms, static_cast<unsigned long long>(batch_requests));
        std::printf("    %s\n", text);
        check(one_requests >= 2u * kScripts && batch_requests <= 2, std::string("update y lateUpdate en un viaje (") + text + ")");
        check(batch_ms < one_ms, "el lote es mas rapido");
        bench_scripts.stop();
        cvar::Registry::instance().find("script.cpp.BatchCalls")->reset();
    }
    cvar::Registry::instance().clearDynamic();
    cvar::Registry::instance().find("script.cpp.TimeoutMs")->reset();
    cvar::Registry::instance().find("script.cpp.MemoryLimitMB")->reset();
    if (std::getenv("CRAMION_KEEP_TEST") == nullptr) std::filesystem::remove_all(root, ec);
}

}  // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);  // si algo cae, que se vea hasta donde llego
    testCVars();
    testCppScripts();
    std::printf("\n%d comprobaciones, %d fallos\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
