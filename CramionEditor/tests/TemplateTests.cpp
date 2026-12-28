// Pruebas de las plantillas de proyecto (consola, sin GPU): cada plantilla
// integrada crea un proyecto que se abre, su escena inicial se carga, sus
// scripts de C++ se compilan (como el Play del editor) y se juega un rato
// (fisica, navegacion y los scripts sin errores). Lo que hacen los scripts se
// mira desde fuera: la escena, la interfaz y la consola de la API. Y las
// plantillas del usuario: guardar un proyecto como plantilla y crear otro
// desde ella. Devuelve 0 si todo va.

#include "ProjectTemplates.h"

#include <CramionCore/anim/Creature.h>
#include <CramionCore/anim/Humanoid.h>
#include <CramionCore/ecs/AnimatorController.h>
#include <CramionCore/ecs/Rigging.h>
#include <CramionCore/lighting/ReflectionProbes.h>
#include <CramionCore/net/NetworkObject.h>
#include <CramionCore/twod/System2D.h>

#include <CramionCore/CramionCore.h>
#include <CramionCore/scripting/CppScripts.h>
#include <CramionCore/scripting/GameTime.h>
#include <CramionCore/vfx/VisualEffect.h>
#include <CramionCore/xr/XrRig.h>
#include <CramionDM/Input.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <memory>
#include <thread>
#include <vector>

using namespace cramion;
using core::Vec3;

namespace {

int failures = 0;

// Las partes que se prueban: todas, o las que se pasen como argumentos
// (CramionTemplateTests estados mmo).
std::vector<std::string> only;
bool wanted(const char* part) { return only.empty() || std::find(only.begin(), only.end(), part) != only.end(); }
int checks = 0;

void check(bool condition, const char* what) {
    ++checks;
    std::printf("  %s %s\n", condition ? "OK   " : "FALLO", what);
    if (!condition) ++failures;
}

bool contains(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

const editor::ProjectTemplate* find(const std::vector<editor::ProjectTemplate>& list, const std::string& id) {
    for (const auto& t : list) {
        if (t.id == id) return &t;
    }
    return nullptr;
}

std::filesystem::path scriptHost() {
#if defined(_WIN32)
    return std::filesystem::path(CRAMION_BIN_DIR) / "CramionScriptHost.exe";
#else
    return std::filesystem::path(CRAMION_BIN_DIR) / "CramionScriptHost";
#endif
}

// Un proyecto en Play, como en el editor: fisica, 2D, navegacion, bloques,
// la API (ScriptSystem) y sus scripts de C++ compilados (CppScriptSystem).
struct Game {
    std::optional<project::ProjectInfo> info;
    ecs::World world;
    physics::PhysicsSystem physics;
    navigation::NavigationSystem nav;
    twod::System2D twod;
    voxel::VoxelSystem voxels;
    terrain::TerrainStore terrains;
    assets::AssetDatabase database;                 // las mallas de los MeshCollider
    std::unique_ptr<assets::AssetManager> models;
    dm::Input input;
    scripting::ScriptSystem scripts;
    scripting::CppScriptSystem cpp;
    bool loaded = false;
    bool compiled = false;
    bool running = false;
    bool use_voxels = false;
    bool cursor_locked = false;
    std::filesystem::path save_root;  // mundos de bloques (con use_voxels)
    std::filesystem::path prefs;      // Prefs.* en un archivo (vacio: en memoria)
    std::vector<std::string> logged_errors;
    std::function<void(Game&, float)> each_frame;
    float time = 0.0f;
    std::map<std::string, std::string> asset_paths;                                  // UUID -> ruta en Assets
    std::map<std::string, std::filesystem::path> model_files;                        // UUID -> .crdata
    std::map<std::string, std::shared_ptr<assets::ModelAsset>> model_geometry;       // lo ya leido

    // La geometria de un modelo del proyecto: sin GPU no hay AssetManager, y
    // los MeshCollider y la malla de navegacion la necesitan.
    const asset::ModelData* geometry(ecs::Entity entity) {
        const ecs::MeshRenderer* mesh = entity.tryGet<ecs::MeshRenderer>();
        if (mesh == nullptr || !mesh->model.valid()) return nullptr;
        const std::string id = mesh->model.uuid.toString();
        const auto file = model_files.find(id);
        if (file == model_files.end()) return nullptr;
        std::shared_ptr<assets::ModelAsset>& model = model_geometry[id];
        if (!model) model = assets::AssetManager::readModelGeometry(mesh->model.uuid, file->second, file->second.filename().string());
        if (!model || mesh->part < 0 || mesh->part >= static_cast<int>(model->parts.size())) return nullptr;
        return model->parts[static_cast<std::size_t>(mesh->part)].get();
    }

    // Abre el proyecto y carga su escena inicial (u otra: `scene`).
    bool open(const project::ProjectInfo& created, const std::string& scene = "Main") {
        info = project::openProject(created.file);
        if (!info) return false;
        std::string error;
        loaded = ecs::loadScene(world, info->assetsFolder() / "Scenes" / (scene + ".crscene"), &error) &&
                 (scene != "Main" || world.sceneUuid() == info->startup_scene);
        if (!loaded) std::printf("  (%s)\n", error.c_str());
        return loaded;
    }

    // Compila los scripts de C++ (si hay) y empieza el Play.
    void start() {
        const std::filesystem::path assets = info->assetsFolder();
        navigation::NavigationSettings nav_settings;
        navigation::loadNavigationSettings(info->settingsFolder() / "Navigation.json", nav_settings);
        nav.setSettings(nav_settings);
        terrains.setRoot(assets);
        physics.setTerrainProvider([this](ecs::Entity entity) -> std::shared_ptr<const terrain::TerrainData> {
            const terrain::Terrain* comp = entity.tryGet<terrain::Terrain>();
            return comp != nullptr ? terrains.get(*comp) : nullptr;
        });
        // Como el juego: los ajustes de fisica del proyecto y la malla de cada modelo.
        physics::PhysicsSettings settings;
        physics::loadPhysicsSettings(info->settingsFolder() / "Physics.json", settings);
        physics.setSettings(settings);
        database.open(assets);
        for (const assets::AssetInfo& a : database.all()) {
            if (a.path.empty()) continue;
            if (a.type == assets::AssetType::Model) model_files[a.uuid.toString()] = a.path;
            asset_paths[a.uuid.toString()] = std::filesystem::relative(a.path, assets).generic_string();
        }
        cpp.setAssetPathResolver([this](const Uuid& uuid) {
            const auto it = asset_paths.find(uuid.toString());
            return it != asset_paths.end() ? it->second : std::string();
        });
        models = std::make_unique<cramion::assets::AssetManager>(database);
        physics.setAssetManager(models.get());
        physics.setMeshProvider([this](ecs::Entity e) { return geometry(e); });
        nav.setMeshProvider([this](ecs::Entity e) { return geometry(e); });
        nav.setPhysics(&physics);
        scripts.setAssetsRoot(assets);
        scripts.setPhysics(&physics);
        scripts.setNavigation(&nav);
        scripts.setInput(&input);
        scripts.setCursorLock([this](bool on) { cursor_locked = on; });
        if (!prefs.empty()) scripts.setPrefsFile(prefs);
        scripts.setLog([this](int level, const std::string& message) {
            if (level != 2) return;
            logged_errors.push_back(message);
            std::printf("  [error] %s\n", message.c_str());
        });
        if (use_voxels) {
            voxels.setPhysics(&physics);
            voxels.setAssetsRoot(assets);
            voxels.setSaveRoot(save_root);
            scripts.setVoxels(&voxels);
        }
        twod.setAssetsRoot(assets);

        static bool toolchain = false;
        if (!toolchain) {
            scripting::CppScriptSystem::setToolchainRoot(std::filesystem::path(CRAMION_BIN_DIR) / "toolchain");
            toolchain = true;
        }
        cpp.setAssetsRoot(assets);
        cpp.setBuildFolder(info->folder / "Library" / "CppScripts");
        cpp.setSdkFolder(CRAMION_SDK_DIR);
        cpp.setHostExecutable(scriptHost());
        cpp.setPhysics(&physics);
        cpp.setInput(&input);
        cpp.setScriptSystem(&scripts);
        compiled = !cpp.hasSources();
        if (cpp.hasSources()) {
            const scripting::CppCompileResult built = cpp.compile();
            compiled = built.ok;
            if (built.ok) cpp.usePrebuilt(built.dll);
            std::printf("  (scripts de C++ compilados en %.1f s: %s)\n", built.seconds, built.ok ? "bien" : "con errores");
            for (const scripting::ScriptError& e : built.errors) {
                std::printf("  [compilar] %s:%d %s\n", e.file.c_str(), e.line, e.message.c_str());
            }
            if (!built.ok && built.errors.empty()) std::printf("%s\n", built.log.substr(0, 3000).c_str());
        }

        gametime::reset();
        physics.start(world);
        twod.start(world);
        if (use_voxels) voxels.start(world);
        nav.waitForBuild(world);
        scripts.start(world);
        if (compiled && cpp.hasSources()) cpp.start(world);
        running = true;
    }

    void frame(float real_dt = 1.0f / 60.0f) {
        const float dt = gametime::beginFrame(real_dt);  // Time.timeScale, como el juego
        if (use_voxels) {
            const ecs::Entity camera = world.findByName("Main Camera");
            voxels.update(dt, camera.valid() ? camera.worldPosition() : Vec3{});
        }
        const int steps = physics.update(world, dt, true);
        twod.update(world, dt, twod::System2D::Mode::Play);
        nav.update(world, dt, true);
        scripts.fixedUpdate(world, dt, steps);
        cpp.fixedUpdate(world, dt, steps);
        scripts.update(world, dt);
        cpp.update(world, dt);
        if (each_frame) each_frame(*this, time);
        time += real_dt;
        input.newFrame();
    }
    void frames(int n) {
        for (int i = 0; i < n; ++i) frame();
    }

    void key(dm::Key k, bool down) {
        dm::Event e;
        e.type = down ? dm::EventType::KeyPressed : dm::EventType::KeyReleased;
        e.key = k;
        input.onEvent(e);
    }
    // Pulsar y soltar (un frame cada cosa).
    void press(dm::Key k) {
        key(k, true);
        frame();
        key(k, false);
        frame();
    }
    void mouse(dm::MouseButton button, bool down) {
        dm::Event e;
        e.type = down ? dm::EventType::MouseButtonPressed : dm::EventType::MouseButtonReleased;
        e.button = button;
        input.onEvent(e);
    }
    void click(dm::MouseButton button) {
        mouse(button, true);
        frame();
        mouse(button, false);
        frame();
    }

    // Lo que hace un boton de la interfaz: el mensaje `method` al script de
    // C++ de `target` con el control que lo pulso.
    void button(const std::string& target, const std::string& method, ecs::Entity source) {
        cpp.sendMessage(world.findByName(target), method, cpp.entityJson(source));
    }
    // Lo mismo con un valor (texto, numero...) en JSON.
    void message(const std::string& target, const std::string& method, const std::string& value_json) {
        cpp.sendMessage(world.findByName(target), method, value_json);
    }

    // La consola de la API (Scene.find('X').position = Vec3(...)).
    std::string run(const std::string& code) {
        std::string out;
        if (!scripts.run(code, &out)) std::printf("  (consola: %s -> %s)\n", code.c_str(), out.c_str());
        return out;
    }
    void moveTo(const std::string& name, const Vec3& p) {
        char code[256];
        std::snprintf(code, sizeof(code), "local e = Scene.find('%s'); e.position = Vec3(%f, %f, %f); e.velocity = Vec3()",
                      name.c_str(), static_cast<double>(p.x), static_cast<double>(p.y), static_cast<double>(p.z));
        run(code);
    }
    Vec3 position(const std::string& name) {
        const ecs::Entity e = world.findByName(name);
        return e.valid() ? e.worldPosition() : Vec3{};
    }

    std::string text(const std::string& name) {
        const ecs::Entity e = world.findByName(name);
        return e.valid() && e.has<ui::Text>() ? e.get<ui::Text>().text : std::string();
    }
    // El texto de un hijo (los paneles tienen varios "Nombre", "Texto"...).
    std::string childText(const std::string& parent, const std::string& child) {
        const ecs::Entity p = world.findByName(parent);
        if (!p.valid()) return {};
        std::string found;
        world.forEachDepthFirst([&](ecs::Entity e) {
            if (found.empty() && e.name() == child && e.has<ui::Text>() && isUnder(e, p)) found = e.get<ui::Text>().text;
        });
        return found;
    }
    ecs::Entity child(const std::string& parent, const std::string& name) {
        const ecs::Entity p = world.findByName(parent);
        ecs::Entity found;
        if (!p.valid()) return found;
        world.forEachDepthFirst([&](ecs::Entity e) {
            if (!found.valid() && e.name() == name && isUnder(e, p)) found = e;
        });
        return found;
    }
    static bool isUnder(ecs::Entity e, ecs::Entity parent) {
        for (ecs::Entity p = e.parent(); p.valid(); p = p.parent()) {
            if (p == parent) return true;
        }
        return false;
    }
    bool active(const std::string& name) {
        const ecs::Entity e = world.findByName(name);
        return e.valid() && e.activeSelf();
    }

    int errors() {
        for (const scripting::ScriptError& e : cpp.errors()) std::printf("  [C++] %s:%d %s\n", e.file.c_str(), e.line, e.message.c_str());
        for (const scripting::ScriptError& e : scripts.errors()) std::printf("  [API] %s:%d %s\n", e.file.c_str(), e.line, e.message.c_str());
        return static_cast<int>(cpp.errors().size() + scripts.errors().size()) + (compiled ? 0 : 1);
    }

    void stop() {
        if (!running) return;
        running = false;
        cpp.stop();
        scripts.stop();
        if (use_voxels) voxels.stop();
        twod.stop();
        physics.stop();
    }
    ~Game() { stop(); }
};

struct Played {
    bool loaded = false;
    int script_errors = 0;
    std::unique_ptr<Game> game;  // la partida ya parada (para mirar su escena)
    ecs::World& world() { return game->world; }
};

// La fisica 3D de la partida que se esta jugando (para conducir el coche
// desde `each_frame`).
physics::PhysicsSystem* playing_physics = nullptr;

// Abre el proyecto, carga su escena inicial y la juega `seconds`.
void play(const project::ProjectInfo& created, float seconds, Played& out,
          const std::function<void(ecs::World&, navigation::NavigationSystem&, float)>& each_frame = {}) {
    auto g = std::make_unique<Game>();
    if (!g->open(created)) {
        out.game = std::move(g);
        return;
    }
    out.loaded = true;
    g->start();
    playing_physics = &g->physics;
    if (each_frame) g->each_frame = [&](Game& game, float t) { each_frame(game.world, game.nav, t); };
    for (float t = 0.0f; t < seconds; t += 1.0f / 60.0f) g->frame();
    out.script_errors = g->errors();
    playing_physics = nullptr;
    g->stop();
    // La escena tal como quedo (para mirarla despues).
    out.game = std::move(g);
}

// Las opciones graficas de un programa sin renderizador: las guarda tal cual.
struct FakeGraphics final : scripting::GraphicsHost {
    std::string pipeline = "realistic";
    std::vector<scripting::GraphicsOption> options() const override {
        scripting::GraphicsOption option;
        option.key = "pipeline";
        option.value = pipeline;
        return {option};
    }
    bool set(const std::string& key, const scripting::GraphicsValue& value, std::string& error) override {
        const std::string* name = std::get_if<std::string>(&value);
        if (key != "pipeline" || name == nullptr) {
            error = "no existe " + key;
            return false;
        }
        pipeline = *name;
        return true;
    }
    std::vector<std::string> qualityLevels() const override { return {}; }
    bool setQuality(const std::string&, std::string&) override { return false; }
    std::string quality() const override { return "Personalizada"; }
    std::vector<std::pair<int, int>> resolutions() const override { return {}; }
    bool save(std::string&) override { return true; }
};

// La escena que ha pedido el juego (Scene::load), sin carpeta ni extension.
std::string requestedScene(Game& g) { return g.scripts.takeSceneRequest().stem().string(); }

// Coche: el estudio (pintura, llantas, luces, camaras) y la carretera
// (acelerar, girar, frenar, el paseo automatico y volver).
void testCar(const editor::ProjectTemplate& entry, const std::filesystem::path& root) {
    std::printf("Coche\n");
    const project::ProjectInfo p = editor::createProjectFromTemplate(entry, root, "Coche");
    const auto wears = [&](ecs::Entity e, const std::string& material) {
        assets::MaterialAsset m;
        if (!e.valid() || !assets::loadMaterial(p.assetsFolder() / "Materiales" / (material + ".crmat"), m)) return false;
        const ecs::MeshRenderer* r = e.tryGet<ecs::MeshRenderer>();
        return r != nullptr && !r->materials.empty() && r->materials[0].uuid == m.uuid;
    };
    {
        Game g;
        check(g.open(p), "Coche: el estudio se abre y es la escena inicial");
        g.start();
        g.frames(60);
        const auto part = [&](const char* name) { return g.world.findByName(name); };
        check(g.compiled && part("Coche").valid() && part("Rueda DI").valid() && part("CajaCenital").valid(), "Coche: compila y esta entero");
        check(g.text("Nombre de la pintura") == "Verde inglés" && wears(part("Carroceria"), "PinturaVerde"), "Coche: sale en verde");

        g.press(dm::Key::Num3);
        g.frames(2);
        check(g.text("Nombre de la pintura") == "Gris titanio" && wears(part("Carroceria"), "PinturaTitanio"),
              "Coche: la tecla 3 lo pinta de gris");
        g.button("Aspecto", "OnPintura", part("Pintura 7"));
        g.frames(2);
        check(g.text("Nombre de la pintura") == "Naranja volcán" && wears(part("Carroceria"), "PinturaNaranja"), "Coche: y la muestra 7, de naranja");
        g.button("Aspecto", "OnLlantas", part("Llanta 3"));
        g.frames(2);
        const ecs::Entity wheel = part("Rueda TD");
        const auto rim = [&](const char* name) { return g.child("Rueda TD", name).activeSelf(); };
        check(wheel.valid() && rim("LlantaC") && !rim("LlantaA") && !rim("LlantaB"), "Coche: cambia de llantas");

        const bool dark = !g.active("Faro I") && wears(part("LucesCruce"), "LedApagado");
        g.press(dm::Key::L);
        g.frames(2);
        check(dark && g.active("Faro I") && g.active("Faro D") && wears(part("LucesCruce"), "LedCruce"), "Coche: los faros se encienden");

        const Vec3 outside = g.position("Main Camera");
        g.press(dm::Key::C);
        g.frames(5);
        const Vec3 inside = g.position("Main Camera");
        check(core::length(outside) > 5.0f && core::length(inside) < 1.5f, "Coche: la C mete la camara en el puesto");
        g.press(dm::Key::C);
        g.press(dm::Key::V);
        g.frames(30);
        const Vec3 shot = g.position("Main Camera");
        g.frames(500);
        check(core::length(g.position("Main Camera") - shot) > 0.5f, "Coche: el recorrido cambia de plano");
        g.press(dm::Key::V);
        g.press(dm::Key::F);
        g.message("Main Camera", "OnFocal", "100");
        g.frames(20);
        const float zoomed = part("Main Camera").get<ecs::Camera>().fov;
        check(g.run("return Time.timeScale").rfind("0", 0) == 0 && zoomed > 10.0f && zoomed < 13.0f && g.active("Foto UI"),
              "Coche: el modo foto para el tiempo y cambia de objetivo");
        g.press(dm::Key::F);
        g.frames(20);
        check(g.run("return Time.timeScale").rfind("1", 0) == 0 && !g.active("Foto UI"), "Coche: y al salir sigue");

        g.press(dm::Key::B);
        g.frames(2);
        check(wears(part("Fondo"), "FondoClaro") && wears(part("CajaCenital"), "LuzCenitalBaja"), "Coche: la luz del estudio cambia de montaje");
        const Vec3 before = part("Coche").forward();
        g.frames(120);
        check(core::length(part("Coche").forward() - before) > 0.05f, "Coche: la plataforma gira");
        g.button("Interfaz", "OnConducir", part("Conducir"));
        std::string scene;
        for (int i = 0; i < 90 && scene.empty(); ++i) {
            g.frame();
            scene = requestedScene(g);
        }
        check(scene == "Carretera", "Coche: Conducir lleva a la carretera");
        check(g.errors() == 0, "Coche: el estudio, sin errores");
    }
    {
        Game g;
        check(g.open(p, "Carretera"), "Coche: la carretera se abre");
        g.start();
        g.frames(90);
        const ecs::Entity car = g.world.findByName("Coche");
        const auto state = [&] { return g.physics.vehicleState(car); };
        const float rest = car.worldPosition().y;
        check(state().valid && state().wheels_on_ground == 4 && state().speed_kmh < 1.0f && std::abs(rest - 59.6f) < 0.05f,
              "Coche: descansa sobre el asfalto, quieto");

        // Con el piloto automatico: se queda en su carril, no se sale ni vuelca.
        g.press(dm::Key::P);
        float slowest = 1e9f, lowest = 1.0f;
        for (int i = 0; i < 60 * 25; ++i) {
            g.frame();
            if (i > 60 * 6) slowest = std::min(slowest, state().speed_kmh);
            lowest = std::min(lowest, car.up().y);
        }
        check(slowest > 40.0f && lowest > 0.95f && state().wheels_on_ground >= 3, "Coche: el paseo automatico recorre la carretera");
        // Tocar el acelerador lo quita y vuelve la camara de conducir.
        const float cruise = state().speed_kmh;
        g.key(dm::Key::W, true);
        g.frames(75);
        const float fast = state().speed_kmh;
        const float gap = core::length(g.position("Main Camera") - car.worldPosition());
        check(fast > cruise + 15.0f && gap > 3.0f && gap < 9.0f, "Coche: acelera y la camara lo sigue");
        g.key(dm::Key::W, false);
        // La frenada, en la recta mas larga: en una curva y sin girar acabaria en la barrera.
        g.moveTo("Coche", Vec3{-712.39f, 62.46f, 466.77f});
        g.run("local e = Scene.find('Coche'); e.rotation = Vec3(0, 20.1, 0); e.velocity = Vec3(); e.angularVelocity = Vec3()");
        g.frames(30);
        g.key(dm::Key::W, true);
        for (int i = 0; i < 400 && state().speed_kmh < 110.0f; ++i) g.frame();
        g.key(dm::Key::W, false);
        g.key(dm::Key::S, true);
        int stop = 0;
        while (stop < 600 && state().speed_kmh > 3.0f) {
            g.frame();
            ++stop;
        }
        check(stop > 100 && stop < 220, "Coche: frena hasta pararse");
        g.key(dm::Key::S, false);

        // Girar, en el llano del mirador.
        g.moveTo("Coche", Vec3{-821.74f, 59.62f, 223.64f});
        g.run("local e = Scene.find('Coche'); e.rotation = Vec3(0, 39.1, 0); e.angularVelocity = Vec3()");
        g.frames(60);
        const Vec3 heading = car.forward();
        const Vec3 right = car.right();
        g.key(dm::Key::W, true);
        g.key(dm::Key::D, true);
        g.frames(70);
        check(core::dot(car.forward(), right) > 0.25f && core::dot(car.forward(), heading) < 0.97f, "Coche: con la D gira a la derecha");
        g.key(dm::Key::W, false);
        g.key(dm::Key::D, false);

        g.press(dm::Key::R);
        g.frames(30);
        check(state().speed_kmh < 15.0f && car.up().y > 0.95f, "Coche: la R lo devuelve a la carretera");
        const std::string first = g.text("Velocidad");
        g.key(dm::Key::W, true);
        g.press(dm::Key::C);
        g.press(dm::Key::C);
        g.frames(60);
        const std::string dial = g.text("Cuadro km");
        check(dial == g.text("Velocidad") && std::atoi(dial.c_str()) > 20 && g.text("Cuadro marcha") != "P",
              "Coche: el cuadro de instrumentos marca la velocidad");
        g.key(dm::Key::W, false);
        g.press(dm::Key::C);
        g.press(dm::Key::C);
        for (const dm::Key k : {dm::Key::C, dm::Key::C, dm::Key::C, dm::Key::C, dm::Key::V, dm::Key::V, dm::Key::F, dm::Key::F, dm::Key::L, dm::Key::O}) {
            g.press(k);
            g.frames(8);
        }
        check(!first.empty() && g.errors() == 0, "Coche: la carretera, sin errores");
        g.press(dm::Key::Escape);
        check(requestedScene(g) == "Main", "Coche: Escape vuelve al estudio");
    }
}

std::string hudText(ecs::World& world) {
    const ecs::Entity e = world.findByName("Marcador");
    return e.valid() && e.has<ui::Text>() ? e.get<ui::Text>().text : std::string();
}

// Las plantillas de accion ("fps" y "tps"): los mismos enemigos, interfaz y
// partida; cambia el jugador. Se juega de verdad: andar, disparar, recargar,
// matar, que te disparen, morir, reiniciar y cumplir los objetivos.
struct Shooter {
    Game g;
    std::string id;

    void look(const Vec3& at) {
        char v[96];
        std::snprintf(v, sizeof(v), "{\"$v\":[%f,%f,%f]}", static_cast<double>(at.x), static_cast<double>(at.y), static_cast<double>(at.z));
        g.message("Jugador", "Mirar", v);
        g.frame();
    }
    void hurt(float amount) {
        g.message("Jugador", "Herir", std::to_string(amount));
        g.frame();
    }
    int number(const std::string& name) {
        const std::string t = g.text(name);
        const std::size_t at = t.find_first_of("0123456789");
        return at == std::string::npos ? -1 : std::atoi(t.c_str() + at);
    }
    std::vector<ecs::Entity> enemies() {
        std::vector<ecs::Entity> out;
        g.world.forEachDepthFirst([&](ecs::Entity e) {
            if (e.tag() == "Enemigo" && e.has<navigation::NavAgent>()) out.push_back(e);
        });
        return out;
    }
    // Hasta que pase algo, o se acabe el tiempo.
    bool until(float seconds, const std::function<bool()>& done, const std::function<void()>& each = {}) {
        for (float t = 0.0f; t < seconds; t += 1.0f / 60.0f) {
            if (each) each();
            g.frame();
            if (done()) return true;
        }
        return false;
    }
    void place(const Vec3& p) {
        g.moveTo("Jugador", p);
        g.frames(3);
    }
    Vec3 marker(const char* name) { return g.position(name); }
};

// El piloto (tests/plantillas/Piloto.cpp) en un proyecto ya creado: su script y
// un objeto con el en la escena.
bool addPilot(const project::ProjectInfo& p) {
    const std::filesystem::path scene = p.assetsFolder() / "Scenes" / "Main.crscene";
    std::error_code ec;
    ecs::World world;
    if (!ecs::loadScene(world, scene)) return false;
    for (const char* name : {"Piloto", "Miron"}) {
        const std::string file = std::string("Scripts/") + name + ".cpp";
        std::filesystem::copy_file(std::filesystem::path(CRAMION_TESTS_DIR) / "plantillas" / (std::string(name) + ".cpp"), p.assetsFolder() / file,
                                   std::filesystem::copy_options::overwrite_existing, ec);
        if (ec) return false;
        ecs::Entity e = world.create(name);
        e.add<scripting::CppScript>().script = file;
        e.get<scripting::CppScript>().class_name = name;
    }
    ecs::Entity camera = ecs::createCamera(world);
    camera.setName("Camara Miron");
    camera.get<ecs::Camera>().fov = 45.0f;
    camera.get<ecs::EntityInfo>().active = false;
    return ecs::saveScene(world, scene);
}

// La partida entera, jugada por el piloto con los mandos de siempre: llega a
// los objetivos, se abre paso a tiros y la termina.
void testPlaythrough(const project::ProjectInfo& created, const std::string& id) {
    std::printf("Partida entera (%s)\n", id.c_str());
    if (!addPilot(created)) return check(false, (id + ": se pone el piloto").c_str());
    Shooter s;
    if (!s.g.open(created)) return check(false, (id + ": la escena se carga").c_str());
    s.g.prefs = created.folder / "prefs.json";
    s.g.start();
    if (!s.g.compiled) return check(false, (id + ": compila con el piloto").c_str());
    s.g.frames(30);
    std::size_t before = s.enemies().size();
    int killed = 0, least = 100;
    std::string goal;
    float next = 0.0f, still = 0.0f;
    Vec3 last{};
    bool stuck = false;
    s.until(300.0f, [&] { return stuck || s.g.active("Final"); }, [&] {
        if (s.g.time < next) return;
        next = s.g.time + 0.25f;
        const Vec3 now_at = s.g.position("Jugador");
        still = core::length(now_at - last) > 0.5f ? 0.0f : still + 0.25f;
        if (still == 0.0f) last = now_at;
        if (still > 25.0f) {  // atascado: que tiene alrededor
            stuck = true;
            std::printf("  (atascado en %.2f %.2f %.2f)\n", static_cast<double>(now_at.x), static_cast<double>(now_at.y), static_cast<double>(now_at.z));
            for (const float height : {0.25f, 0.6f, 1.0f, 1.7f}) {
                for (int i = 0; i < 8; ++i) {
                    const float a = static_cast<float>(i) * 0.7854f;
                    const Vec3 d{std::sin(a), 0.0f, -std::cos(a)};
                    physics::RaycastHit hit;
                    if (!s.g.physics.raycast(now_at + Vec3{0.0f, height, 0.0f} + d * 0.32f, d, 0.5f, hit)) continue;
                    std::printf("    a %.2f m, rumbo %d: %s a %.2f\n", static_cast<double>(height), i * 45, hit.entity.valid() ? hit.entity.name().c_str() : "?",
                                static_cast<double>(hit.distance + 0.32f));
                }
            }
            const ecs::Entity goals = s.g.world.findByName("Objetivos");
            for (std::size_t i = 0; goals.valid() && i < goals.childCount(); ++i) {
                std::vector<Vec3> way;
                s.g.nav.findPath(now_at, goals.child(i).worldPosition(), way);
                std::printf("    hacia %s:", goals.child(i).name().c_str());
                for (std::size_t k = 0; k < way.size() && k < 6; ++k) {
                    std::printf(" (%.2f %.2f %.2f)", static_cast<double>(way[k].x), static_cast<double>(way[k].y), static_cast<double>(way[k].z));
                }
                std::printf("\n");
            }
            physics::RaycastHit up;
            if (s.g.physics.raycast(now_at + Vec3{0.0f, 1.85f, 0.0f}, Vec3{0.0f, 1.0f, 0.0f}, 1.0f, up)) {
                std::printf("    encima: %s a %.2f\n", up.entity.valid() ? up.entity.name().c_str() : "?", static_cast<double>(up.distance + 1.85f));
            }
        }
        const std::size_t now = s.enemies().size();
        if (now < before) killed += static_cast<int>(before - now);
        before = now;
        const int life = s.number("Vida numero");
        least = std::min(least, life);
        if (const std::string t = s.g.text("Objetivo texto"); t != goal) {
            goal = t;
            const Vec3 at = s.g.position("Jugador");
            std::printf("  (%.0f s, %.1f %.1f %.1f, vida %d, %d caidos: %s)\n", static_cast<double>(s.g.time), static_cast<double>(at.x),
                        static_cast<double>(at.y), static_cast<double>(at.z), life, killed, t.c_str());
        }
    });
    const Vec3 at = s.g.position("Jugador");
    std::printf("  (fin a los %.0f s en %.1f %.1f %.1f: \"%s\", %d caidos, vida minima %d)\n", static_cast<double>(s.g.time),
                static_cast<double>(at.x), static_cast<double>(at.y), static_cast<double>(at.z), s.g.text("Final titulo").c_str(), killed, least);
    check(killed >= 3, (id + ": se abre paso a tiros").c_str());
    check(s.g.active("Final"), (id + ": la partida llega a su final").c_str());
    check(s.g.errors() == 0 && s.g.logged_errors.empty(), (id + ": sin errores en los scripts (partida entera)").c_str());
}

void testShooter(const project::ProjectInfo& created, const std::string& id) {
    std::printf("Accion (%s)\n", id.c_str());
    const auto label = [&](const std::string& what) { return id + ": " + what; };
    const auto expect = [&](bool ok, const std::string& what) { check(ok, label(what).c_str()); };
    {
        Shooter s;
        s.id = id;
        if (!s.g.open(created)) return expect(false, "la escena inicial se carga");
        s.g.prefs = created.folder / "prefs.json";
        s.g.start();
        expect(s.g.compiled, "los scripts compilan");
        if (!s.g.compiled) return;
        s.g.frames(90);
        const std::size_t squad = s.enemies().size();
        expect(squad >= 5, "hay enemigos en la escena");
        expect(s.number("Balas") == 30 && s.number("Vida numero") == 100, "empieza con el cargador lleno y toda la vida");
        expect(!s.g.text("Objetivo texto").empty(), "hay un objetivo a la vista");

        // A pie se llega del principio a cada objetivo.
        {
            const Vec3 from = s.g.position("Jugador");
            bool joined = true;
            const ecs::Entity goals = s.g.world.findByName("Objetivos");
            for (std::size_t i = 0; goals.valid() && i < goals.childCount(); ++i) {
                const Vec3 to = goals.child(i).worldPosition();
                std::vector<Vec3> way;
                const bool found = s.g.nav.findPath(from, to, way) && !way.empty();
                const Vec3 end = found ? way.back() : from;
                const float left = std::hypot(end.x - to.x, end.z - to.z);
                if (found && left < 1.5f && std::abs(end.y - to.y) < 1.8f) continue;
                joined = false;
                std::printf("  (a %s se llega solo hasta %.1f %.1f %.1f)\n", goals.child(i).name().c_str(), static_cast<double>(end.x),
                            static_cast<double>(end.y), static_cast<double>(end.z));
            }
            expect(joined, "la malla de navegacion une el principio con cada objetivo");
            if (const char* pairs = std::getenv("CAMINOS")) {
                std::istringstream in(pairs);
                Vec3 a, b;
                while (in >> a.x >> a.y >> a.z >> b.x >> b.y >> b.z) {
                    std::vector<Vec3> way;
                    const bool found = s.g.nav.findPath(a, b, way) && !way.empty();
                    const Vec3 end = found ? way.back() : a;
                    std::printf("  camino %.1f %.1f %.1f -> %.1f %.1f %.1f: %s, acaba en %.1f %.1f %.1f\n", double(a.x), double(a.y), double(a.z), double(b.x), double(b.y),
                                double(b.z), found ? "si" : "no", double(end.x), double(end.y), double(end.z));
                }
            }
        }

        // Andar, correr y no atravesar el suelo (sin que lo maten antes de tiempo).
        s.g.message("Jugador", "Inmune", "true");
        const Vec3 start = s.g.position("Jugador");
        s.g.key(dm::Key::W, true);
        s.g.frames(60);
        const Vec3 walked = s.g.position("Jugador");
        s.g.key(dm::Key::LeftShift, true);
        s.g.frames(60);
        const Vec3 ran = s.g.position("Jugador");
        s.g.key(dm::Key::LeftShift, false);
        s.g.key(dm::Key::W, false);
        s.g.frames(30);
        std::printf("  (anda %.2f m/s, corre %.2f m/s, y %.2f)\n", static_cast<double>(core::length(walked - start)),
                    static_cast<double>(core::length(ran - walked)), static_cast<double>(ran.y));
        expect(core::length(walked - start) > 2.0f && core::length(ran - walked) > core::length(walked - start) * 1.3f, "anda y corre");
        expect(std::abs(ran.y - start.y) < 0.4f, "sigue en el suelo");
        s.g.press(dm::Key::Space);
        float top = 0.0f;
        s.until(1.2f, [] { return false; }, [&] { top = std::max(top, s.g.position("Jugador").y - ran.y); });
        expect(top > 0.4f && std::abs(s.g.position("Jugador").y - ran.y) < 0.25f, "salta y vuelve a caer");

        if (id == "tps") {
            const auto flat = [](const Vec3& v) { return std::hypot(v.x, v.z); };
            const auto look = [&](const Vec3& to) {
                char v[96];
                std::snprintf(v, sizeof(v), "{\"$v\":[%f,%f,%f]}", static_cast<double>(to.x), static_cast<double>(to.y), static_cast<double>(to.z));
                s.g.message("Jugador", "Mirar", v);
            };
            // La voltereta avanza varios metros (desde la entrada, sin nada delante).
            const Vec3 stand = s.g.position("Jugador");
            s.place(start + Vec3{0.0f, 0.1f, 0.0f});
            look(start + Vec3{0.0f, 1.6f, -20.0f});
            s.g.frames(20);
            const Vec3 before = s.g.position("Jugador");
            s.g.press(dm::Key::LeftAlt);
            s.g.frames(80);
            const float rolled = flat(s.g.position("Jugador") - before);
            // Q cambia de hombro: la camara pasa al otro lado, igual de cerca.
            const auto beside = [&] { return s.g.position("Main Camera").x - s.g.position("Jugador").x; };
            s.g.frames(40);
            const float right = beside();
            s.g.press(dm::Key::Q);
            s.g.frames(60);
            const float left = beside();
            s.g.press(dm::Key::Q);
            std::printf("  (camara a %.2f m a la derecha y a %.2f tras Q)\n", static_cast<double>(right), static_cast<double>(left));
            expect(right > 0.3f && right < 0.7f && left < -0.3f && left > -0.7f, "Q cambia de hombro");
            // Cubrirse: se pega al sitio, y apuntando se asoma y dispara.
            float left_to_cover = 9.0f;
            bool shot = false;
            const ecs::Entity covers = s.g.world.findByName("Coberturas");
            for (std::size_t i = 0; covers.valid() && i < covers.childCount(); ++i) {
                const ecs::Entity e = covers.child(i);
                if (e.name() != "Cobertura baja" || flat(e.worldPosition() - before) > 14.0f) continue;
                const Vec3 spot = e.worldPosition(), danger = e.forward();
                s.place(spot - danger * 0.8f + Vec3{0.0f, 0.1f, 0.0f});
                look(spot + danger * 9.0f + Vec3{0.0f, 1.2f, 0.0f});
                s.g.frames(6);
                s.g.press(dm::Key::F);
                s.g.frames(50);
                left_to_cover = flat(s.g.position("Jugador") - spot);
                const int rounds = s.number("Balas");
                s.g.mouse(dm::MouseButton::Right, true);
                s.g.frames(40);
                s.g.mouse(dm::MouseButton::Left, true);
                s.g.frames(20);
                s.g.mouse(dm::MouseButton::Left, false);
                s.g.mouse(dm::MouseButton::Right, false);
                shot = s.number("Balas") < rounds;
                s.g.press(dm::Key::F);
                s.g.frames(30);
                break;
            }
            // De espaldas a la tapia del sur, la camara se queda de este lado.
            s.place(Vec3{-12.0f, 0.1f, -0.75f});
            look(Vec3{-12.0f, 1.5f, -20.0f});
            s.g.frames(40);
            const Vec3 eye = s.g.position("Main Camera");
            std::printf("  (voltereta de %.1f m, a %.2f m del sitio al cubrirse, camara en z %.2f con la tapia en 0)\n", static_cast<double>(rolled),
                        static_cast<double>(left_to_cover), static_cast<double>(eye.z));
            expect(rolled > 2.0f && rolled < 6.0f, "la voltereta avanza");
            expect(left_to_cover < 0.35f, "F lo pega a la cobertura");
            expect(shot, "se asoma y dispara desde la cobertura");
            expect(eye.z < -0.05f && core::length(eye - s.g.position("Jugador")) < 3.0f, "la camara no atraviesa la pared");
            s.place(stand + Vec3{0.0f, 0.1f, 0.0f});
            s.g.press(dm::Key::R);
            s.g.frames(190);
        }

        // Disparar gasta balas; recargar las repone de la reserva.
        s.g.mouse(dm::MouseButton::Left, true);
        s.g.frames(40);
        s.g.mouse(dm::MouseButton::Left, false);
        s.g.frames(20);
        const int left = s.number("Balas"), reserve = s.number("Reserva");
        std::printf("  (tras 0,67 s disparando quedan %d balas)\n", left);
        expect(left < 27 && left > 10, "dispara en automatico");
        s.g.press(dm::Key::R);
        s.g.frames(200);
        expect(s.number("Balas") == 30 && s.number("Reserva") == reserve - (30 - left), "recarga y descuenta de la reserva");

        // Matar a uno: se le pone cerca, se le mira y se dispara.
        std::vector<ecs::Entity> alive = s.enemies();
        ecs::Entity victim = alive.front();
        for (const ecs::Entity& e : alive) {
            if (core::length(e.worldPosition() - s.g.position("Jugador")) < core::length(victim.worldPosition() - s.g.position("Jugador"))) victim = e;
        }
        const Uuid victim_id = victim.uuid();
        const auto dead = [&] {
            const ecs::Entity e = s.g.world.find(victim_id);
            return !e.valid() || !e.has<navigation::NavAgent>();
        };
        // Un sitio a unos 6 m desde el que se le ve de verdad (nada en medio).
        const auto clear = [&](const Vec3& from, const Vec3& to) {
            const Vec3 d = to - from;
            const float length = core::length(d);
            physics::RaycastHit hit;
            return !s.g.physics.raycast(from, d * (1.0f / length), std::max(length - 0.6f, 0.05f), hit);
        };
        int look = 0;
        const bool killed = s.until(14.0f, dead, [&] {
            const ecs::Entity e = s.g.world.find(victim_id);
            if (!e.valid()) return;
            const Vec3 at = e.worldPosition(), me = s.g.position("Jugador");
            const Vec3 chest = at + Vec3{0.0f, 1.25f, 0.0f};
            if (look++ % 30 == 0 && (core::length(me - at) > 9.0f || !clear(me + Vec3{0.0f, 1.6f, 0.0f}, chest))) {
                for (int i = 0; i < 16; ++i) {
                    const float a = static_cast<float>(i) * 0.3927f, r = i % 2 == 0 ? 6.0f : 4.0f;
                    const Vec3 to = at + Vec3{std::cos(a) * r, 0.1f, std::sin(a) * r};
                    std::vector<Vec3> way;
                    if (!clear(to + Vec3{0.0f, 1.6f, 0.0f}, chest) || !s.g.nav.findPath(at, to, way) || way.empty()) continue;
                    if (std::hypot(way.back().x - to.x, way.back().z - to.z) > 0.2f) continue;
                    s.g.moveTo("Jugador", to);
                    break;
                }
            }
            char v[96];
            std::snprintf(v, sizeof(v), "{\"$v\":[%f,%f,%f]}", static_cast<double>(chest.x), static_cast<double>(chest.y), static_cast<double>(chest.z));
            s.g.message("Jugador", "Mirar", v);
            s.g.mouse(dm::MouseButton::Left, true);
        });
        s.g.mouse(dm::MouseButton::Left, false);
        s.g.frames(10);
        {
            const ecs::Entity e = s.g.world.find(victim_id);
            const Vec3 at = e.valid() ? e.worldPosition() : Vec3{}, me = s.g.position("Jugador");
            std::printf("  (el jugador en %.1f %.1f %.1f, %s en %.1f %.1f %.1f, balas %d/%d)\n", static_cast<double>(me.x),
                        static_cast<double>(me.y), static_cast<double>(me.z), e.valid() ? e.name().c_str() : "?", static_cast<double>(at.x),
                        static_cast<double>(at.y), static_cast<double>(at.z), s.number("Balas"), s.number("Reserva"));
        }
        expect(killed && s.enemies().size() == squad - 1, "un enemigo cae a tiros");

        // Los demas le disparan si lo tienen delante.
        s.g.message("Jugador", "Inmune", "false");
        bool shot = false;
        for (int attempt = 0; attempt < 3 && !shot; ++attempt) {
            alive = s.enemies();
            if (alive.empty()) break;
            const ecs::Entity e = alive[static_cast<std::size_t>(attempt) % alive.size()];
            s.place(e.worldPosition() + e.forward() * 5.0f + Vec3{0.0f, 0.1f, 0.0f});
            const int before = s.number("Vida numero");
            shot = s.until(10.0f, [&] { return s.number("Vida numero") < before; });
        }
        const int hurt_from = s.number("Vida numero");
        const float hurt_at = s.g.time;
        s.until(12.0f, [&] { return s.number("Vida numero") <= 0; });
        std::printf("  (quieto a 5 m y sin cubrirse, de %d a %d de vida en %.1f s)\n", hurt_from, s.number("Vida numero"),
                    static_cast<double>(s.g.time - hurt_at));
        expect(shot, "los enemigos lo ven y le hacen dano");

        // Morir y volver a empezar.
        if (s.number("Vida numero") > 0) s.hurt(500.0f);
        s.g.frames(150);
        expect(s.g.active("Final") && contains(s.g.text("Final titulo"), "CA"), "al morir sale la pantalla del final");
        s.g.press(dm::Key::R);
        s.g.frames(2);
        const std::filesystem::path request = s.g.scripts.takeSceneRequest();
        expect(!request.empty(), "y se reinicia la escena");
        expect(s.g.errors() == 0 && s.g.logged_errors.empty(), "sin errores en los scripts");
        s.g.stop();
    }
    {
        // Otra partida: los objetivos, de principio a fin, y el botiquin.
        Shooter s;
        s.id = id;
        if (!s.g.open(created)) return;
        s.g.start();
        s.g.frames(90);
        s.hurt(60.0f);
        const int low = s.number("Vida numero");
        s.place(s.marker("Botiquin 1") * Vec3{1.0f, 0.0f, 1.0f} + Vec3{-0.9f, 0.1f, 0.0f});
        s.g.frames(30);
        expect(low < 60 && s.number("Vida numero") > low + 40, "el botiquin cura");
        s.g.press(dm::Key::Escape);
        expect(s.g.active("Pausa"), "Escape abre el menu de pausa");
        s.g.press(dm::Key::Escape);
        expect(!s.g.active("Pausa"), "y lo cierra");

        // Cada objetivo: ir y mantener la E (o solo llegar).
        const std::string first = s.g.text("Objetivo texto");
        bool changed = false, reinforced = false;
        const std::size_t squad = s.enemies().size();
        std::vector<Vec3> goals;
        const ecs::Entity list = s.g.world.findByName("Objetivos");
        for (std::size_t i = 0; list.valid() && i < list.childCount(); ++i) goals.push_back(list.child(i).worldPosition());
        for (const Vec3& goal : goals) {
            s.place(goal + Vec3{0.0f, 0.15f, 0.7f});
            s.g.key(dm::Key::E, true);
            s.until(11.0f, [&] { return s.g.active("Final"); }, [&] {
                s.g.message("Jugador", "Curar", "100");  // que no lo maten mientras
                reinforced = reinforced || s.enemies().size() > squad;
                changed = changed || s.g.text("Objetivo texto") != first;
            });
            s.g.key(dm::Key::E, false);
        }
        s.until(4.0f, [&] { return s.g.active("Final"); });
        expect(changed, "al cumplir un objetivo pasa al siguiente");
        expect(reinforced, "llegan refuerzos");
        expect(s.g.active("Final") && contains(s.g.text("Final titulo"), "CUMPLIDA"), "y se gana al cumplirlos todos");
        expect(s.g.errors() == 0 && s.g.logged_errors.empty(), "sin errores en los scripts (segunda partida)");
    }
}

// CramionTemplateTests --crear <id> <carpeta>: crea <carpeta>/<id> con esa
// plantilla, compila sus scripts y deja la DLL en <carpeta>/<id>.dll. Para
// abrirlo con CramionPlayer --project ... --scripts ... (capturas y medidas).
int createProject(const std::string& id, const std::filesystem::path& folder) {
    const std::vector<editor::ProjectTemplate> list = editor::availableTemplates();
    const editor::ProjectTemplate* t = find(list, id);
    if (t == nullptr) {
        std::printf("No hay plantilla %s\n", id.c_str());
        return 2;
    }
    const auto started = std::chrono::steady_clock::now();
    project::ProjectInfo p;
    try {
        p = editor::createProjectFromTemplate(*t, folder, id);
    } catch (const std::exception& e) {
        std::printf("No se pudo crear %s: %s\n", id.c_str(), e.what());
        return 1;
    }
    std::printf("Creado %s en %.1f s\n", p.folder.string().c_str(),
                std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count());
    if (std::find(only.begin(), only.end(), "--piloto") != only.end() && !addPilot(p)) std::printf("Sin piloto\n");
    scripting::CppScriptSystem cpp;
    scripting::CppScriptSystem::setToolchainRoot(std::filesystem::path(CRAMION_BIN_DIR) / "toolchain");
    cpp.setAssetsRoot(p.assetsFolder());
    cpp.setBuildFolder(p.folder / "Library" / "CppScripts");
    cpp.setSdkFolder(CRAMION_SDK_DIR);
    if (!cpp.hasSources()) return 0;
    const scripting::CppCompileResult built = cpp.compile();
    for (const scripting::ScriptError& e : built.errors) std::printf("  [compilar] %s:%d %s\n", e.file.c_str(), e.line, e.message.c_str());
    if (!built.ok) {
        if (built.errors.empty()) std::printf("%s\n", built.log.substr(0, 4000).c_str());
        return 1;
    }
    std::filesystem::copy_file(built.dll, folder / (id + ".dll"), std::filesystem::copy_options::overwrite_existing);
    std::printf("Scripts compilados en %.1f s\n", built.seconds);
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) only.emplace_back(argv[i]);
    // Sin bufer: si algo aborta, lo ultimo que se escribio queda a la vista.
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    physics::registerPhysicsComponents();
    terrain::registerTerrainComponents();
    water::registerWaterComponents();
    foliage::registerFoliageComponents();
    navigation::registerNavigationComponents();
    audio::registerAudioComponents();
    scripting::registerScriptComponents();
    ui::registerUiComponents();
    voxel::registerVoxelComponents();
    ecs::registerPrefabComponents();
    vfx::registerVfxComponents();
    lighting::registerReflectionProbeComponent();
    if (only.size() >= 3 && only[0] == "--crear") return createProject(only[1], only[2]);

    // Plantillas del usuario en una carpeta temporal (no en la de verdad).
    const std::filesystem::path root = std::filesystem::temp_directory_path() / ("cramion_template_tests" + (only.empty() ? std::string() : "_" + only[0]));
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root / "AppData");
#if defined(_WIN32)
    _putenv_s("LOCALAPPDATA", (root / "AppData").string().c_str());
#else
    setenv("LOCALAPPDATA", (root / "AppData").string().c_str(), 1);
#endif

    std::string kind;
    scripting::CppScriptSystem::setToolchainRoot(std::filesystem::path(CRAMION_BIN_DIR) / "toolchain");
    if (scripting::CppScriptSystem::findCompiler(&kind).empty()) {
        std::printf("Sin compilador de C++: los scripts de las plantillas no se pueden probar\n");
        return 1;
    }
    std::printf("Compilador de los scripts: %s\n", kind.c_str());

    const std::vector<editor::ProjectTemplate> list = editor::availableTemplates();
    std::printf("Plantillas integradas\n");
    check(!list.empty() && list.front().id == "blank", "la primera es la vacia");

    // Todos los scripts de las plantillas son de C++ con su clase.
    {
        bool only_cpp = true;
        bool classes_ok = true;
        for (const editor::ProjectTemplate& t : list) {
            const project::ProjectInfo p = editor::createProjectFromTemplate(t, root, "Cpp_" + t.id);
            for (const auto& f : std::filesystem::recursive_directory_iterator(p.assetsFolder(), ec)) {
                if (f.path().extension() == ".lua") {  // los scripts de antes de la 2.4.5
                    only_cpp = false;
                    std::printf("  (%s: %s)\n", t.id.c_str(), f.path().filename().string().c_str());
                }
            }
            ecs::World w;
            std::string error;
            if (!ecs::loadScene(w, p.assetsFolder() / "Scenes" / "Main.crscene", &error)) continue;
            w.forEachDepthFirst([&](ecs::Entity e) {
                const scripting::CppScript* s = e.tryGet<scripting::CppScript>();
                if (s == nullptr) return;
                const bool ok = std::filesystem::exists(p.assetsFolder() / s->script) &&
                                std::filesystem::path(s->script).stem().string() == s->class_name;
                if (!ok) std::printf("  (%s: %s -> %s)\n", t.id.c_str(), e.name().c_str(), s->script.c_str());
                classes_ok = classes_ok && ok;
            });
        }
        check(only_cpp, "las plantillas solo escriben scripts de C++");
        check(classes_ok, "cada CppScript apunta a su .cpp y a su clase");
    }

    // --- Accion en primera y en tercera persona ---
    for (const char* id : {"fps", "tps"}) {
        if (!wanted(id) || find(list, id) == nullptr) continue;
        testShooter(editor::createProjectFromTemplate(*find(list, id), root, std::string("Accion_") + id), id);
    }
    for (const char* id : {"fps", "tps"}) {
        if (!wanted((std::string(id) + "-partida").c_str()) || find(list, id) == nullptr) continue;
        testPlaythrough(editor::createProjectFromTemplate(*find(list, id), root, std::string("Partida_") + id), id);
    }

    // --- Vacia ---
    if (wanted("vacia")) {
        const project::ProjectInfo p = editor::createProjectFromTemplate(*find(list, "blank"), root, "Vacio");
        Played r;
        play(p, 0.5f, r);
        check(r.loaded && r.world().findByName("Suelo").valid() && r.world().findByName("Main Camera").valid(),
              "Vacia: escena inicial con suelo, camara y luz");
    }

    // --- Mundo: el valle del rio, jugado con el teclado ---
    if (wanted("mundo")) {
        std::printf("Mundo: valle del rio\n");
        const project::ProjectInfo p = editor::createProjectFromTemplate(*find(list, "mundo"), root, "Mundo");
        FakeGraphics graphics;
        Game g;
        const bool opened = g.open(p);
        check(opened, "se abre con su escena inicial");
        if (opened) {
            g.scripts.setGraphics(&graphics);
            g.start();
            check(g.compiled, "sus scripts compilan");
            const auto river = [&](float z) {  // el eje del rio, de su componente
                const std::vector<water::RiverPoint>& points = g.world.findByName("Rio").get<water::WaterBody>().points;
                std::size_t best = 0;
                for (std::size_t i = 1; i < points.size(); ++i) {
                    if (std::abs(points[i].position.z - z) < std::abs(points[best].position.z - z)) best = i;
                }
                return points[best].position;
            };
            const auto flat = [](const Vec3& a, const Vec3& b) { return std::hypot(a.x - b.x, a.z - b.z); };
            // Lo que cubre el rio en su eje, y la poza mas honda de los primeros 300 m.
            const ecs::Entity land = g.world.findByName("Valle");
            const terrain::Terrain& ground = land.get<terrain::Terrain>();
            const std::shared_ptr<const terrain::TerrainData> heights = g.terrains.get(ground);
            const auto covers = [&](const Vec3& at) {
                return at.y - terrain::heightAt(*heights, ground, land.worldPosition(), at.x, at.z);
            };
            Vec3 pool = river(-300.0f);
            for (float z = -300.0f; z < 0.0f; z += 5.0f) {
                if (covers(river(z)) > covers(pool)) pool = river(z);
            }

            // En la playa, de pie y con la vista a la altura de los ojos.
            g.frames(120);
            const Vec3 beach = g.position("Caminante");
            const Vec3 eyes = g.position("Main Camera");
            const float dry = beach.y - river(beach.z).y;
            std::printf("  (pies %.2f m sobre el agua, a %.1f m del eje; ojos a %.2f m)\n", static_cast<double>(dry),
                        static_cast<double>(flat(beach, river(beach.z))), static_cast<double>(eyes.y - beach.y));
            check(dry > 0.0f && dry < 2.5f, "empieza en seco, junto al agua");
            check(std::abs(eyes.y - beach.y - 1.66f) < 0.08f && flat(beach, eyes) < 0.1f, "la camara va en sus ojos");
            check(contains(g.text("Ayuda"), "10:2"), "la ayuda dice la hora");

            // Anda por la orilla.
            // Las rocas chocan: en alguna direccion puede haber una, pero no en casi todas.
            float walked = 0.0f;
            int open_ways = 0;
            for (const dm::Key key : {dm::Key::W, dm::Key::A, dm::Key::D, dm::Key::S}) {
                g.moveTo("Caminante", beach);
                g.frames(20);
                const Vec3 from = g.position("Caminante");
                g.key(key, true);
                g.frames(120);
                g.key(key, false);
                g.frames(20);
                const float way = flat(g.position("Caminante"), from);
                std::printf("  (dos segundos andando: %.2f m)\n", static_cast<double>(way));
                walked = std::max(walked, way);
                open_ways += way > 2.0f ? 1 : 0;
            }
            check(walked > 2.2f && walked < 4.4f, "anda a paso de persona");
            check(open_ways >= 3, "sale andando hacia casi todos los lados");

            // En lo hondo flota con la cabeza fuera, y nada.
            g.moveTo("Caminante", pool - Vec3{0.0f, 1.4f, 0.0f});
            g.frames(240);
            const Vec3 afloat = g.position("Caminante");
            const float under = river(afloat.z).y - afloat.y;
            std::printf("  (en la poza, que cubre %.2f m: los pies a %.2f m bajo el agua)\n", static_cast<double>(covers(pool)),
                        static_cast<double>(under));
            check(under > 1.1f && under < 1.55f, "donde no hace pie, flota");
            g.key(dm::Key::W, true);
            g.frames(120);
            g.key(dm::Key::W, false);
            check(flat(g.position("Caminante"), afloat) > 0.6f, "y nada");

            // El vuelo por el rio; al andar se vuelve a pie.
            const Vec3 before = g.position("Main Camera");
            g.press(dm::Key::C);
            g.frames(480);
            const Vec3 flying = g.position("Main Camera");
            std::printf("  (ocho segundos de vuelo: %.1f m, a %.1f m del eje, %.1f m sobre el agua)\n",
                        static_cast<double>(flying.z - before.z), static_cast<double>(flat(flying, river(flying.z))),
                        static_cast<double>(flying.y - river(flying.z).y));
            check(flying.z - before.z > 35.0f && flying.y > river(flying.z).y + 1.0f && flat(flying, river(flying.z)) < 14.0f,
                  "C vuela rio abajo, sobre el agua");
            g.key(dm::Key::D, true);
            g.frames(30);
            g.key(dm::Key::D, false);
            check(flat(g.position("Main Camera"), g.position("Caminante")) < 0.5f, "al andar, la camara vuelve a sus ojos");

            // El tiempo, la hora y el pipeline.
            const environment::Environment& sky = g.world.findByName("Entorno").get<environment::Environment>();
            g.press(dm::Key::Num4);
            check(sky.weather == environment::WeatherPreset::LightRain, "4 trae la lluvia");
            const float hour = sky.time_of_day;
            g.key(dm::Key::T, true);
            g.frames(60);
            g.key(dm::Key::T, false);
            check(sky.time_of_day > hour + 1.2f && sky.time_of_day < hour + 2.2f, "T adelanta la hora");
            g.press(dm::Key::P);
            const bool retro = graphics.pipeline == "psx";
            g.press(dm::Key::P);
            check(retro && graphics.pipeline == "realistic", "P cambia al pipeline PSX y vuelve");

            check(g.errors() == 0 && g.logged_errors.empty(), "sin errores en la Consola");
            g.stop();
            g.scripts.setGraphics(nullptr);
        }
    }

    // --- Del usuario ---
    if (wanted("usuario")) {
        std::printf("Plantillas del usuario\n");
        // Un proyecto propio: el vacio con un cubo que gira con su script.
        project::ProjectInfo own = editor::createProjectFromTemplate(*find(list, "blank"), root, "Origen");
        {
            std::filesystem::create_directories(own.assetsFolder() / "Scripts", ec);
            std::ofstream(own.assetsFolder() / "Scripts" / "Giro.cpp", std::ios::binary)
                << "#include <cramion/Script.h>\n\nusing namespace cramion;\n\nclass Giro : public Script {\npublic:\n"
                   "    void update(float dt) override { entity().rotate(Vec3{0, 90.0f * dt, 0}); }\n};\n\nCRAMION_SCRIPT(Giro)\n";
            ecs::World w;
            std::string error;
            const std::filesystem::path scene = own.assetsFolder() / "Scenes" / "Main.crscene";
            bool ok = ecs::loadScene(w, scene, &error);
            ecs::Entity cube = ecs::createPrimitive(w, assets::builtin::kCube, "Cubo");
            scripting::CppScript& script = cube.add<scripting::CppScript>();
            script.script = "Scripts/Giro.cpp";
            script.class_name = "Giro";
            ok = ok && ecs::saveScene(w, scene, &error);
            check(ok, "un proyecto con un script propio");
        }
        const auto source = project::openProject(root / "Origen");
        check(source.has_value() && editor::saveProjectAsTemplate(*source, "Mi juego", "Prueba"),
              "guardar un proyecto como plantilla");
        const std::vector<editor::ProjectTemplate> again = editor::availableTemplates();
        const editor::ProjectTemplate* mine = find(again, "user:Mi juego");
        check(again.size() == list.size() + 1 && mine != nullptr && mine->category == "Mis plantillas" && mine->description == "Prueba",
              "aparece en la lista con su descripcion");
        if (mine != nullptr) {
            const project::ProjectInfo p = editor::createProjectFromTemplate(*mine, root, "Copia");
            Played r;
            play(p, 1.0f, r);
            const ecs::Entity cube = r.world().findByName("Cubo");
            const Vec3 forward = cube.valid() ? cube.forward() : Vec3{0.0f, 0.0f, -1.0f};
            check(r.loaded && r.script_errors == 0 && cube.valid() && std::abs(forward.x) > 0.5f &&
                      std::filesystem::exists(p.assetsFolder() / "Scripts" / "Giro.cpp"),
                  "un proyecto nuevo desde ella tiene todo (escena inicial, scripts)");
        }
        bool threw = false;
        try {
            editor::createProjectFromTemplate(*find(again, "blank"), root, "Copia");
        } catch (const std::exception&) {
            threw = true;
        }
        check(threw && std::filesystem::exists(root / "Copia" / "Assets" / "Scripts" / "Giro.cpp"),
              "no pisa un proyecto que ya existe");
    }

    // --- Coche ---
    if (wanted("auto")) {
        if (const editor::ProjectTemplate* car = find(list, "auto")) testCar(*car, root);
        else check(false, "Coche: esta en la lista");
    }

    std::filesystem::remove_all(root, ec);
    std::printf("\n%d comprobaciones, %d fallos\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
