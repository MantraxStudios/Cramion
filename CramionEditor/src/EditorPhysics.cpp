// Fisica en el editor (Jolt a traves de physics::PhysicsSystem):
//
//   - Play / Pausa / Paso (barra de menus): Play guarda el mundo, la fisica
//     simula y al parar se restaura, como Unity. Fuera de Play el mundo
//     fisico sigue reflejando la escena (sin simular): los raycast del
//     probador y la vista previa de particulas funcionan igual.
//   - Ventana Fisica: capas con nombre y matriz de colisiones, ajustes
//     (gravedad, paso fijo...), registro de eventos (Collision / Trigger
//     Enter-Stay-Exit y ParticleCollision), probador de raycast y
//     estadisticas.
//   - Gizmos 3D (con profundidad): colliders (verde; triggers en azul),
//     asas para editar cajas, esferas y capsulas, emisores de particulas,
//     contactos, velocidades y consultas (rayos, esferas, cajas).

#include <CramionCore/spline/Spline.h>
#include <CramionCore/cvar/CVar.h>
#include <CramionCore/ecs/RenderPipelineSettings.h>
#include <CramionCore/lighting/ReflectionProbes.h>
#include <CramionCore/profiling/Profiler.h>
#include <CramionCore/scripting/DebugDraw.h>
#include <CramionCore/scripting/GameTime.h>
#include <CramionCore/scripting/NativeApi.h>
#include "EditorApp.h"
#include "GraphicsConfig.h"

#include "BlenderUi.h"

#include <CramionDM/Input.h>

#include <imgui.h>
#include <imgui_internal.h>
#include <imgui_stdlib.h>

#include <ImGuizmo.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <string_view>

namespace cramion::editor {

using core::Mat4;
using core::Quat;
using core::Vec3;
using physics::PhysicsEventType;

namespace {

// Parar Play sin rehacer el mundo (UndoHistory::revert): solo vuelven las
// entidades que cambiaron. Apagado por defecto: el estado de ejecucion que no
// entra en la huella (maquina del Animator, malla creada por codigo, arboles
// de comportamiento...) de las entidades que no cambiaron se quedaria tras
// parar. Con el, o si no se puede (Scene.load, origen movido...), el mundo
// entero se lee de la instantanea como siempre.
cvar::CVar<bool> g_incremental_stop("editor.play.IncrementalStop", false,
                                    "Al parar Play solo se restauran las entidades que cambiaron (sin volver a leer "
                                    "la escena entera); 0 = se lee entera",
                                    cvar::Saved);

constexpr ImU32 kColliderColor = IM_COL32(145, 244, 139, 255);  // el verde de Unity
constexpr ImU32 kTriggerColor = IM_COL32(110, 190, 255, 255);
constexpr ImU32 kSleepingColor = IM_COL32(95, 175, 95, 255);  // dormido: verde mas oscuro
constexpr ImU32 kCharacterColor = IM_COL32(255, 196, 80, 255);  // Character Controller: ambar
constexpr ImU32 kEmitterColor = IM_COL32(150, 210, 255, 255);
constexpr ImU32 kContactColor = IM_COL32(255, 90, 60, 255);
constexpr ImU32 kVelocityColor = IM_COL32(255, 220, 60, 255);
constexpr ImU32 kRayMiss = IM_COL32(230, 80, 80, 255);
constexpr ImU32 kRayHit = IM_COL32(90, 235, 110, 255);
constexpr ImU32 kHitPoint = IM_COL32(255, 235, 90, 255);

// Colores de cada tipo de evento (registro).
constexpr ImVec4 kEventColors[physics::kPhysicsEventTypeCount] = {
    ImVec4(1.0f, 0.55f, 0.35f, 1.0f), ImVec4(0.85f, 0.65f, 0.5f, 1.0f), ImVec4(0.75f, 0.45f, 0.35f, 1.0f),
    ImVec4(0.45f, 0.75f, 1.0f, 1.0f), ImVec4(0.55f, 0.7f, 0.85f, 1.0f), ImVec4(0.35f, 0.55f, 0.85f, 1.0f),
    ImVec4(1.0f, 0.85f, 0.35f, 1.0f),
};

ImU32 fade(ImU32 color, float alpha) {
    const auto a = static_cast<std::uint32_t>(std::clamp(alpha, 0.0f, 1.0f) * static_cast<float>((color >> 24) & 0xFF));
    return (color & 0x00FFFFFFu) | (a << 24);
}

Vec3 column(const Mat4& m, int c) {
    return Vec3{m.m[c][0], m.m[c][1], m.m[c][2]};
}

Vec3 safeNormalize(const Vec3& v, const Vec3& fallback) {
    const float l = core::length(v);
    return l > 1e-8f ? v * (1.0f / l) : fallback;
}

// Punto de la recta A (a + s*da) mas cercano a la recta B (b + t*db): devuelve s.
float closestOnLine(const Vec3& a, const Vec3& da, const Vec3& b, const Vec3& db) {
    const Vec3 w = a - b;
    const float aa = core::dot(da, da);
    const float ab = core::dot(da, db);
    const float bb = core::dot(db, db);
    const float d = core::dot(da, w);
    const float e = core::dot(db, w);
    const float denom = aa * bb - ab * ab;
    if (std::abs(denom) < 1e-8f) return 0.0f;
    return (ab * e - bb * d) / denom;
}

// Ejes (unitarios) y escala en el mundo de una matriz.
struct Frame {
    Vec3 origin{};
    Vec3 axes[3] = {Vec3{1, 0, 0}, Vec3{0, 1, 0}, Vec3{0, 0, 1}};
    Vec3 scale{1.0f, 1.0f, 1.0f};
};

Frame frameOf(const Mat4& m) {
    Frame f;
    f.origin = column(m, 3);
    for (int i = 0; i < 3; ++i) {
        const Vec3 c = column(m, i);
        const float l = core::length(c);
        (&f.scale.x)[i] = l;
        if (l > 1e-8f) f.axes[i] = c * (1.0f / l);
    }
    return f;
}

const char* queryName(int query) {
    static constexpr const char* kNames[] = {"Raycast", "RaycastAll", "SphereCast", "OverlapSphere", "OverlapBox"};
    return query >= 0 && query < 5 ? kNames[query] : "?";
}

// Teselas de los TerrainGrid cerca de la camara, de la camara principal y de
// cada StreamingSource, cargadas ya (como el juego exportado antes de la
// fisica): si no, el jugador cae al vacio hasta que llega el streaming.
void loadTerrainAround(ecs::World& world, terrain::TerrainStreamer& streamer, terrain::TerrainStore& store,
                       const Vec3& viewer) {
    streamer.loadNow(world, store, viewer);
    std::vector<Vec3> points;
    world.forEachDepthFirst([&](ecs::Entity e) {
        if (const ecs::Camera* camera = e.tryGet<ecs::Camera>(); camera != nullptr && camera->is_main && e.activeInHierarchy()) {
            points.push_back(e.worldPosition());
        }
    });
    for (const entt::entity h : world.registry().view<worldpart::StreamingSource>()) {
        const ecs::Entity e = world.wrap(h);
        if (e.activeInHierarchy()) points.push_back(e.worldPosition());
    }
    for (const Vec3& p : points) streamer.loadNow(world, store, p);
}

}  // namespace

// -----------------------------------------------------------------------------
// Ajustes del proyecto
// -----------------------------------------------------------------------------

void EditorApp::loadPhysicsSettings() {
    // Tags del proyecto (ProjectSettings/Tags.json; se crea la primera vez).
    std::vector<std::string> tags = ecs::defaultTags();
    const std::filesystem::path tags_file = project_.settingsFolder() / "Tags.json";
    if (!ecs::loadTags(tags_file, tags)) ecs::saveTags(tags_file, tags);
    ecs::setProjectTags(tags);

    physics_settings_ = physics::PhysicsSettings{};
    const std::filesystem::path file = project_.settingsFolder() / "Physics.json";
    if (!physics::loadPhysicsSettings(file, physics_settings_)) {
        savePhysicsSettings();  // primera vez: se crea con los valores por defecto
    }
    applyPhysicsSettings();
}

void EditorApp::savePhysicsSettings() {
    if (!has_project_) return;
    const std::filesystem::path file = project_.settingsFolder() / "Physics.json";
    if (!physics::savePhysicsSettings(file, physics_settings_)) {
        std::cerr << "[Fisica] No se pudo guardar " << file.string() << "\n";
    }
    physics_settings_dirty_ = false;
}

void EditorApp::applyPhysicsSettings() {
    physics::setProjectPhysicsSettings(physics_settings_);
    physics_.setSettings(physics_settings_);
}

// -----------------------------------------------------------------------------
// Play / Pausa / Paso
// -----------------------------------------------------------------------------

void EditorApp::enterPlay() {
    // Buscando el casco (Play on VR) en otro hilo: hasta que acabe, nada de
    // Play (los scripts leerian el XrSystem a medio crear).
    if (!has_project_ || playing() || xrConnecting()) return;
    // Jugar en red con los procesos ya abiertos: Play (o Ctrl+P) los cierra.
    if (multiplay_.running()) {
        multiplay_.stop();
        return;
    }
    // Como el PIE de Unreal: los Blueprints con cambios se compilan y se
    // guardan antes (si no, el juego correria su version vieja).
    saveBlueprintsBeforePlay();
    // Se juega la escena: primero se vuelve a su pestana (el frame que viene).
    if (active_workspace_ != 0 || world_workspace_ != 0) {
        pending_workspace_ = 0;
        pending_play_ = true;
        return;
    }
    // Scripts de C++ sin compilar: se compilan en segundo plano y Play entra
    // al terminar (updateCppScripts). Antes el editor se quedaba parado.
    if (waitCppCompileBeforePlay()) return;
    // Jugar en red (desplegable de Play): servidor dedicado y jugadores en
    // procesos aparte, en vez del Play del editor (EditorMultiPlayUi.cpp).
    if (multiplay_.options().enabled && !play_vr_) {
        startMultiPlay();
        return;
    }
    if (collider_handle_drag_ != 0 || light_handle_drag_ != 0) commit();
    flushCommit();
    collider_handle_drag_ = 0;
    // Regiones cargadas: las celdas a medias se terminan antes de la
    // instantanea y el World Partition del juego toma las descargadas.
    prepareRegionsForPlay();
    // Los registros del historial (ya al dia tras flushCommit): sin volver a
    // serializar el mundo; el texto solo se arma al parar.
    play_snapshot_ = history_.freeze(world_);
    play_dirty_before_ = dirty_;
    play_scene_changed_ = false;
    // Lo que cambien los scripts con Graphics se deshace al parar.
    play_graphics_ = PlayGraphics{renderer_.graphicsSettings(), renderer_.shadowsEnabled(),
                                  renderer_.rayTracingEnabled(), renderer_.reflectionProbeEnabled(),
                                  renderer_.occlusionCullingEnabled(), renderer_.cascadeDebug(),
                                  renderer_.pathTracingRealtimeEnabled(), renderer_.pathTracingRealtimeBounces(),
                                  renderer_.pathTracingSunAngle(), renderer_.pathTracingRealtimeSamples(),
                                  ecs::renderPipeline(), ecs::psxSettings()};
    // Mundo fisico nuevo: velocidades iniciales, sin contactos viejos.
    physics_.stop();
    particles_.clear();
    fluids_.clear();  // la vista previa del editor no pasa al juego
    fluid_preview_ = false;
    // World Partition: lo lejano sale del mundo antes de crear la fisica. Las
    // celdas en disco ya estan en el mundo (se cargan al abrir la escena).
    world_partition_.setSceneFile(scene_path_, true);
    const Vec3 start_eye = viewerCamera(/*starting=*/true).position();
    world_partition_.begin(world_, start_eye);
    // El terreno bajo el jugador antes de la fisica (no cae al vacio).
    loadTerrainAround(world_, terrain_streamer_, terrain_store_, start_eye);
    physics_.start(world_);
    // La colision de las teselas se hace en otro hilo: lista antes del primer paso.
    physics_.flushPendingTerrain();
    effectsEnterPlay();  // VFX, fisica 2D y repeticiones (EditorEffects.cpp)
    nav_.resetAgents();
    crowds_.begin(world_);  // multitudes (CrowdSpawner) antes de los scripts
    startVoxels();  // antes de los scripts (Voxel.* en Awake)
    // La vista previa del Inspector se para (no se decodifica dos veces) ANTES
    // que audio_.start (que llama a stop y soltaria sus voces de stream).
    video_.stopPreview();
    video_preview_entity_ = {};
    // Audio y scripts (despues de la fisica: los scripts la usan en Awake).
    // audiofis: el Play empieza con el Mezclador (y su instantanea de inicio),
    // como el juego exportado, no con lo que dejo un "Probar".
    applyAudioMixer(true);
    if (self_test_step_ > 0) audio_.setBusMute(audio::mixer::kMaster, true);  // --selftest: en silencio
    audio_.start(world_);
    // Video despues del audio (sus voces de stream van por el).
    video_.start(world_);
    scripts_.clearErrors();
    // Interfaz tactil del proyecto (Input::setTouchControls... desde un script).
    touch_layout_file_.clear();
    loadTouchInterface();
    touch_game_.setLayout(touch_layout_);
    touch_game_.setUiHitTest([this](float x, float y) { return ui_.interactiveAt(world_, x, y); });
    touch_sim_input_.reset();
    touch_pending_.clear();
    touch_sim_down_ = false;
    // Acciones y contextos de entrada del proyecto (Input.getAction...).
    input_actions_file_.clear();
    loadInputActions();
    scripts_.setInputActions(input_actions_);
    {
        const std::u8string stem = scene_path_.stem().u8string();
        scripts_.setSceneName(std::string(stem.begin(), stem.end()));
    }
    platformEnterPlay();  // Steam (si el proyecto lo usa) antes de Awake
    // Game.isEditor(): los scripts saben que es el Play del editor (el
    // reproductor y el servidor no lo ponen: herramientas de depuracion fuera).
    scripts_.nativeApi().set("Game.editor", scripting::api::Value(true));
    scripts_.start(world_);
    startCppScripts();  // los de C++, en su proceso aparte
    // VR: el casco marca el ritmo (xrWaitFrame); la ventana sin vsync
    // (play_graphics_ lo devuelve al parar).
    if (play_vr_ && renderer_.xrAvailable()) {
        gfx::GraphicsSettings g = renderer_.graphicsSettings();
        g.vsync = false;
        renderer_.setGraphicsSettings(g);
    }
    cinematics_.reset();
    cinematics_.clearPreview();
    timeline_playing_ = false;
    resetKeyframesForPlay();
    // Como Unity: al dar Play se ve el Juego (salvo "quedarse en la vista actual").
    if (show_game_ && play_focus_game_) {
        focus_game_ = true;
        preferred_view_ = kGameSlot;
        play_switched_view_ = true;  // al parar, vuelve la Escena
    }
    // Pausa pedida sin Play mientras se volvia a la pestana de la escena.
    play_state_ = pending_pause_ ? PlayState::Paused : PlayState::Playing;
    pending_pause_ = false;
    play_time_ = 0.0f;
    step_requests_ = 0;
    event_log_.clear();
    event_counts_.fill(0);
    gametime::reset();  // Time.timeScale = 1 en cada Play (como Unity)
    std::cout << "[Fisica] Play" << std::endl;
}

void EditorApp::exitPlay() {
    if (!playing()) {
        // Parar mientras Play esperaba a compilar: ya no entra.
        if (cpp_play_wait_ == CppPlayWait::Waiting) cpp_play_wait_ = CppPlayWait::None;
        return;
    }
    play_vr_ = false;
    if (play_switched_view_) {
        play_switched_view_ = false;
        focus_scene_ = true;
    }
    const std::uint64_t steps = physics_.stats().steps;
    // Primero los scripts de C++: sus onDestroy (guardar partida, Voxel.setMeta,
    // Prefs...) llaman a la API, que falla si scripts_ ya no esta en marcha.
    stopCppScripts();
    scripts_.stop();
    voxel::setTexturePack("");  // PAQUETES-TEXTURAS: el paquete elegido en Play no se queda en el editor
    scripts_.unmountDataPacks();  // lo montado en Play (DataPack.load) sale del proyecto
    scripts_.shutdownNetwork();  // salir de Play cierra la partida en red
    video_.stop();  // ANTES que el audio: suelta sus voces de stream
    audio_.stop();
    // audiofis: los buses que toco el juego (Master a 0...) no se quedan en el
    // editor: vuelven a los del Mezclador (con lo cambiado en Play y su solo).
    applyAudioMixer(true);
    ui_.reset();
    physics_.stop();
    particles_.clear();
    renderer_.setParticles({});
    fluids_.clear();
    fluid_preview_ = false;
    effectsExitPlay();
    nav_.resetAgents();  // la malla se queda (el mundo vuelve con los mismos UUID)
    nav_.resetAreaCosts();  // lo que cambio el juego (Navigation.setAreaCost) no se queda en el editor
    stopVoxels();        // guarda el mundo con nombre; editando vuelve la vista previa
    play_state_ = PlayState::Edit;
    gametime::reset();  // lo que dejo el juego en Time.timeScale no se queda en el editor
    xr_rig_.reset();
    collider_handle_drag_ = 0;
    world_partition_.end(world_, false);  // el mundo entero vuelve con el snapshot
    // El mundo vuelve a como estaba al darle a Play (la seleccion va por UUID).
    const ecs::DVec3 origin_before = world_.origin();
    // Con editor.play.IncrementalStop: solo las entidades que cambiaron en
    // Play vuelven a su registro (las de siempre conservan su handle y lo
    // subido a la GPU). Si no se puede (la instantanea cambio, otro origen),
    // el mundo entero se lee como siempre.
    bool reverted = false;
    if (!play_scene_changed_ && g_incremental_stop.get()) {
        reverted = history_.revert(world_, play_snapshot_.version);
        if (reverted) alignOriginAfterLoad(origin_before);  // mismo origen: solo el del renderizador
    }
    if (play_scene_changed_) {
        // Scene.load cambio de nivel: volver a la escena del editor es otro
        // cambio de escena (las teselas y lo cargado para el nivel de Play
        // fuera). Lo esculpido sin guardar de la escena del editor se queda.
        play_scene_changed_ = false;
        resetSceneSystems(/*keep_terrain_edits=*/true);
    }
    // Si no, las teselas se quedan (misma escena, sin volver a subirlas) y
    // deserializeWorld las recoloca si el origen flotante se movio en Play.
    if (!reverted) {
        ecs::deserializeWorld(world_, play_snapshot_.text());
        alignOriginAfterLoad(origin_before);
    }
    play_snapshot_.clear();
    dirty_ = play_dirty_before_;
    if (play_graphics_) {
        renderer_.setGraphicsSettings(play_graphics_->settings);
        renderer_.setShadowsEnabled(play_graphics_->shadows);
        if (renderer_.rayTracingSupported()) renderer_.setRayTracingEnabled(play_graphics_->ray_tracing);
        renderer_.setReflectionProbeEnabled(play_graphics_->reflection_probe);
        renderer_.setOcclusionCullingEnabled(play_graphics_->occlusion_culling);
        renderer_.setCascadeDebug(play_graphics_->cascade_debug);
        renderer_.setPathTracingRealtimeEnabled(play_graphics_->path_tracing_realtime);
        renderer_.setPathTracingRealtimeBounces(play_graphics_->path_tracing_realtime_bounces);
        renderer_.setPathTracingRealtimeSamples(play_graphics_->path_tracing_realtime_samples);
        renderer_.setPathTracingSunAngle(play_graphics_->path_tracing_sun_angle);
        ecs::setRenderPipeline(play_graphics_->pipeline);
        ecs::setPsxSettings(play_graphics_->psx);
        play_graphics_.reset();
    }
    // Scene.load cargo la iluminacion horneada de otro nivel: vuelve la de la escena.
    // Graphics.bakeReflectionProbes horneo en memoria: vuelven las sondas del .crrefl.
    const bool probes_baked = graphics_host_ && graphics_host_->takeReflectionProbesBaked();
    if (play_lighting_changed_) {
        play_lighting_changed_ = false;
        loadSceneLighting();
        loadSceneNavigation();  // y la malla horneada de la escena abierta
    } else if (probes_baked) {
        lighting::loadSceneReflectionProbes(scene_path_, renderer_);
    }
    physics_.start(world_);
    cinematics_.reset();
    resetKeyframesForPlay();
    updateTitle();
    std::cout << "[Fisica] Stop (" << steps << " pasos, "
              << event_counts_[static_cast<int>(PhysicsEventType::CollisionEnter)] << " colisiones, "
              << event_counts_[static_cast<int>(PhysicsEventType::TriggerEnter)] << " triggers)" << std::endl;
}

// Scripts (con la entrada solo si no se esta escribiendo en la interfaz) y
// el audio (oyente: el AudioListener o la camara principal).
void EditorApp::updateScriptsAndAudio(float delta_seconds, int physics_steps) {
    const bool typing = ImGui::GetIO().WantTextInput || ui_.typing();
    // Con la pestana Juego, el juego solo oye el teclado y el raton si esa
    // vista tiene el foco (en la Escena son de la camara del editor). Sin
    // ella (se juega en la Escena), como siempre.
    const bool game_input = !show_game_ || game_view_focused_;
    // (Al pasar a la Escena se suelta el raton capturado; al dar Play el foco
    // llega un frame tarde y no se suelta.)
    if (!game_input && preferred_view_ != kGameSlot && scripts_.cursorLocked()) scripts_.releaseCursor();
    const dm::Input* game_in = touchSimulatedInput();  // con "Tactil": el raton es un dedo
    // Un clic sobre la interfaz del juego no llega a los scripts.
    if (game_in != nullptr) {
        script_input_ = *game_in;
        ui_.filterGameInput(script_input_);
        game_in = &script_input_;
    }
    scripts_.setInput(typing || !game_input ? nullptr : game_in);
    // Vehiculos con "Teclado": WASD / flechas y Espacio (freno de mano).
    if (input_ != nullptr && !typing && game_input) {
        const auto down = [&](dm::Key a, dm::Key b) { return input_->isKeyDown(a) || input_->isKeyDown(b); };
        physics_.driveVehiclesWithKeyboard(world_, down(dm::Key::W, dm::Key::Up), down(dm::Key::S, dm::Key::Down),
                                           down(dm::Key::A, dm::Key::Left), down(dm::Key::D, dm::Key::Right),
                                           input_->isKeyDown(dm::Key::Space));
        // Character Controller con "Mover con teclado" (relativo a la camara principal).
        physics::PhysicsSystem::CharacterKeys keys;
        keys.forward = down(dm::Key::W, dm::Key::Up);
        keys.back = down(dm::Key::S, dm::Key::Down);
        keys.left = down(dm::Key::A, dm::Key::Left);
        keys.right = down(dm::Key::D, dm::Key::Right);
        keys.run = down(dm::Key::LeftShift, dm::Key::RightShift);
        keys.jump = input_->isKeyDown(dm::Key::Space);
        keys.crouch = down(dm::Key::C, dm::Key::LeftControl);
        physics_.driveCharactersWithKeyboard(world_, keys);
    }
    {
        CR_PROFILE_SCOPE("Scripts");
        scripts_.fixedUpdate(world_, physics_settings_.fixed_step, physics_steps);
        scripts_.update(world_, delta_seconds);
    }
    cpp_scripts_.setInput(typing || !game_input ? nullptr : game_in);
    {
        CR_PROFILE_SCOPE("Scripts C++");
        cpp_scripts_.fixedUpdate(world_, physics_settings_.fixed_step, physics_steps);
        cpp_scripts_.update(world_, delta_seconds);
    }
    // Scene.load(...) en Play: se carga en el mundo de Play (al parar vuelve
    // la escena que estaba abierta). Game.quit() sale de Play.
    if (const std::filesystem::path next = scripts_.takeSceneRequest(); !next.empty()) {
        scripts_.stop();
        cpp_scripts_.stop();
        video_.stop();  // ANTES que el audio (voces de stream); sin eventos de la escena vieja
        audio_.stop();
        ui_.reset();
        physics_.stop();
        particles_.clear();
        renderer_.setParticles({});
        fluids_.clear();  // otro nivel: sin el liquido del anterior
        std::string error;
        stopVoxels();
        crowds_.end(world_);
        const ecs::DVec3 origin_before = world_.origin();
        // DontDestroyOnLoad: pasan a la escena nueva con sus UUID (sus
        // scripts empiezan otra vez; Scene.loadAsync conserva su estado).
        std::vector<std::string> persistent;
        for (const entt::entity r : world_.roots()) {
            const ecs::Entity e = world_.wrap(r);
            if (e.get<ecs::EntityInfo>().dont_destroy_on_load) persistent.push_back(ecs::serializeEntity(world_, e));
        }
        // Cambio de escena: la secuencia comun (World Partition sin restaurar
        // -al parar vuelve el mundo entero con el snapshot-, navegacion,
        // teselas del nivel anterior, GPU de terrenos y vegetacion, trabajos
        // en otros hilos). Lo esculpido sin guardar de la escena del editor
        // se queda en memoria (vuelve al parar).
        resetSceneSystems(/*keep_terrain_edits=*/true);
        play_scene_changed_ = true;
        if (!ecs::loadScene(world_, next, &error)) {
            std::cerr << "[Scene.load] " << next.string() << ": " << error << "\n";
        }
        for (const std::string& text : persistent) {
            if (const ecs::Entity e = ecs::restoreEntities(world_, text); e.valid()) ecs::setDontDestroyOnLoad(e);
        }
        alignOriginAfterLoad(origin_before);
        ecs::syncOutdatedInstances(world_, [&](const Uuid& id) { return prefabText(id); });
        renderer_.invalidateHistory();
        clearSelection();
        const std::u8string stem = next.stem().u8string();
        scripts_.setSceneName(std::string(stem.begin(), stem.end()));
        // Iluminacion horneada del nivel nuevo (al parar vuelve la de la escena).
        loadSceneLighting(next);
        loadSceneNavigation(next);
        play_lighting_changed_ = true;
        // Celdas en disco del nivel nuevo: no estan en el mundo (como en el
        // juego, begin las registra descargadas y las lee al acercarse).
        world_partition_.setSceneFile(next, false);
        const Vec3 level_eye = viewerCamera(/*starting=*/true).position();
        world_partition_.begin(world_, level_eye);
        loadTerrainAround(world_, terrain_streamer_, terrain_store_, level_eye);
        physics_.start(world_);
        physics_.flushPendingTerrain();  // colision de las teselas del nivel nuevo, ya
        effectsEnterPlay();  // fisica 2D del nivel nuevo
        crowds_.begin(world_);  // multitudes del nivel nuevo antes de los scripts
        startVoxels();
        audio_.start(world_);
        video_.start(world_);
        scripts_.start(world_);
        cpp_scripts_.start(world_);
        std::cout << "[Scene.load] " << dialogs::utf8(next.filename()) << std::endl;
    } else if (scripts_.sceneLoads().busy()) {
        // Scene.loadAsync en Play: la escena sigue jugando mientras se lee y
        // se crea la nueva (oculta); al activarse (modo Single) se paran y
        // arrancan los sistemas de la escena en un frame, sin parar los
        // scripts (los DontDestroyOnLoad siguen con su estado). Al parar Play
        // vuelve la escena del editor (snapshot), como con Scene.load.
        ecs::AsyncSceneLoader::Host host;
        host.model_ready = [this](const Uuid& id) {
            if (!asset_manager_) return true;
            if (asset_manager_->isLoaded(id) || asset_manager_->loadFailed(id)) return true;
            asset_manager_->requestModel(id);
            return asset_manager_->isLoaded(id) || asset_manager_->loadFailed(id);
        };
        host.before_single = [this](const std::filesystem::path&) {
            video_.stop();  // ANTES que el audio
            audio_.stop();
            physics_.stop();
            particles_.clear();
            renderer_.setParticles({});
            fluids_.clear();
            stopVoxels();
            crowds_.end(world_);
            resetSceneSystems(/*keep_terrain_edits=*/true, /*clear_world=*/false);
            play_scene_changed_ = true;
            clearSelection();
        };
        host.after_single = [this](const std::filesystem::path& next) {
            ecs::syncOutdatedInstances(world_, [&](const Uuid& id) { return prefabText(id); });
            renderer_.invalidateHistory();
            const std::u8string stem = next.stem().u8string();
            scripts_.setSceneName(std::string(stem.begin(), stem.end()));
            loadSceneLighting(next);
            loadSceneNavigation(next);
            play_lighting_changed_ = true;
            world_partition_.setSceneFile(next, false);
            const Vec3 level_eye = viewerCamera(/*starting=*/true).position();
            world_partition_.begin(world_, level_eye);
            loadTerrainAround(world_, terrain_streamer_, terrain_store_, level_eye);
            physics_.start(world_);
            physics_.flushPendingTerrain();
            effectsEnterPlay();
            crowds_.begin(world_);
            startVoxels();
            audio_.start(world_);
            video_.start(world_);
            std::cout << "[Scene.loadAsync] " << dialogs::utf8(next.filename()) << std::endl;
        };
        scripts_.updateSceneLoads(world_, host);
    }
    if (scripts_.takeQuitRequest()) quit_play_requested_ = true;
    Vec3 position = scene_.camera().position();
    Vec3 forward = scene_.camera().forward();
    // La camara principal (solo lo activo: no recorre las celdas desactivadas).
    world_.forEachActiveWith<ecs::Camera>([&](ecs::Entity e) {
        if (const ecs::Camera* camera = e.tryGet<ecs::Camera>(); camera != nullptr && camera->is_main) {
            position = e.worldPosition();
            forward = e.forward();
        }
    });
    // El audio con el tiempo real (Time.timeScale no frena sus fundidos; el
    // tono, con time.ScaleAudio). Con escala 1, el delta de siempre.
    const float real_delta = gametime::scale() == 1.0f ? delta_seconds : gametime::unscaledDelta();
    audio_.update(world_, real_delta, position, forward);
    // Video: reloj, frame a la GPU y audio a sus voces (antes de RenderSync::sync).
    video_.update(world_, delta_seconds, real_delta);
}

void EditorApp::togglePause() {
    if (play_state_ == PlayState::Playing) {
        play_state_ = PlayState::Paused;
    } else if (play_state_ == PlayState::Paused) {
        play_state_ = PlayState::Playing;
    } else {
        // Pausa sin Play: se entra en Play (con su snapshot, para deshacer al
        // parar) y se pausa. Si enterPlay lo deja para el frame que viene
        // (otra pestana), se pausa al entrar.
        enterPlay();
        if (playing()) {
            play_state_ = PlayState::Paused;
        } else if (pending_play_) {
            pending_pause_ = true;
        }
    }
}

void EditorApp::updatePhysics(float delta_seconds) {
    // Debug.draw*: el editor recoge solo en Play (antes de los scripts de este
    // frame); en modo edicion nadie lo pintaria y se quedaria guardado.
    debugdraw::shared().setEditor(playing());
    if (!physics_.running()) return;
    console_events_this_frame_ = 0;
    console_events_skipped_ = 0;
    physics_.setRecordQueries(gizmo_queries_);
    const float fixed = physics_settings_.fixed_step;
    const scene::Camera viewer = viewerCamera();
    particles_.setViewer(viewer.position(), viewer.forward());  // presupuesto de particulas
    switch (play_state_) {
        case PlayState::Playing: {
            play_time_ += delta_seconds;
            int steps = 0;
            {
                CR_PROFILE_SCOPE("Fisica");
                xr_rig_.setPhysics(&physics_);
                xr_rig_.updateCollisions(world_);  // el Jugador VR no choca con lo que se coge
                steps = physics_.update(world_, delta_seconds, true);
            }
            // Aviso (como mucho uno cada 5 s) cuando la fisica tira tiempo por
            // max_substeps: el juego va mas lento que el reloj (Time::time()).
            {
                static float dropped_window = 0.0f;  // segundos perdidos desde el ultimo aviso
                static float since_warning = 5.0f;   // segundos reales desde el ultimo aviso
                dropped_window += physics_.takeDroppedTime();
                since_warning += gametime::unscaledDelta();  // sin Time.timeScale (con 0 tambien avanza)
                // Umbral de 0,25 s: un tiron suelto (el primer frame de Play) no avisa.
                if (dropped_window > 0.25f && since_warning >= 5.0f) {
                    std::cout << "AVISO: la fisica se ralentiza: ha perdido " << dropped_window
                              << " s de simulacion (frames lentos, Pasos maximos por frame = "
                              << physics_settings_.max_substeps
                              << "). Sube max_substeps en Ajustes de fisica o mejora los FPS." << std::endl;
                    dropped_window = 0.0f;
                    since_warning = 0.0f;
                }
            }
            particles_.update(world_, delta_seconds, &physics_);
            updateScriptsAndAudio(delta_seconds, steps);
            break;
        }
        case PlayState::Paused:
            if (step_requests_ > 0) {
                --step_requests_;
                play_time_ += fixed;
                physics_.singleStep(world_);
                particles_.update(world_, fixed, &physics_);
                updateScriptsAndAudio(fixed, 1);
            } else {
                // simulate = true con delta 0: no avanza (sin pasos) pero no
                // borra los Character Controller ni los ragdolls (con false se
                // destruirian y al seguir se recrearian desde cero).
                physics_.update(world_, 0.0f, true);
            }
            break;
        case PlayState::Edit: {
            physics_.update(world_, delta_seconds, false);
            // Vista previa de los emisores seleccionados.
            std::vector<entt::entity> preview;
            for (const ecs::Entity e : selectedEntities()) {
                const physics::ParticleSystem* ps = e.tryGet<physics::ParticleSystem>();
                if (ps != nullptr && ps->preview_in_editor) preview.push_back(e.handle());
            }
            if (preview.empty()) {
                particles_.clear();
            } else {
                particles_.update(world_, delta_seconds, &physics_, preview);
            }
            break;
        }
    }
    renderer_.setParticles(particles_.drawList(viewerCamera().position()));
    // Debug.drawLine/drawSphere/drawText... de los scripts: en Play, en las
    // vistas de Escena y Juego (setEditor, al empezar). Sin nada, ni se toca.
    {
        debugdraw::DebugDraw& debug_draw = debugdraw::shared();
        if (playing() && !debug_draw.empty()) {
            gfx::OverlayGeometry geometry;
            debug_draw.build(geometry);
            renderer_.setDebugGeometry(std::move(geometry));
        } else if (!renderer_.debugGeometry().empty()) {
            renderer_.setDebugGeometry({});
        }
    }
    updateFluids(delta_seconds);  // liquidos (EditorFluid.cpp)
    updateEffects(delta_seconds);  // VFX Graph, 2D y repeticiones (EditorEffects.cpp)
    // Incendios (fire::Fire): en Play; en el editor solo los que tienen
    // "Simular en el editor". En pausa no avanzan.
    {
        const fire::FireMode fire_mode = play_state_ == PlayState::Playing  ? fire::FireMode::Play
                                         : play_state_ == PlayState::Paused ? fire::FireMode::Paused
                                                                            : fire::FireMode::Edit;
        fire::updateFires(world_, delta_seconds, fire_mode, &terrain_store_);
    }
    updateTerrainStreaming();  // teselas de los Terrenos grandes cerca de la camara (EditorTerrainGrid.cpp)
    updateDataLayerVisibility();  // Data Layers ocultas en la Escena (EditorWorldPartition.cpp)
    updateEditorRegions();        // regiones cargadas del World Partition (fuera de Play)
    if (play_state_ == PlayState::Playing) {
        spline::updateSplineFollowers(world_, delta_seconds);
        const Vec3 eye = viewerCamera().position();
        world_partition_.update(world_, eye);  // celdas cerca del jugador
        crowds_.update(world_, delta_seconds, eye);
    }
    if (console_events_skipped_ > 0) {
        std::cout << "[Fisica] ... y " << console_events_skipped_ << " eventos mas en este frame (ventana Fisica > Eventos)\n";
    }
}

void EditorApp::onPhysicsEvent(const physics::PhysicsEvent& event) {
    if (!playing()) return;  // la vista previa de particulas no cuenta
    const int type = static_cast<int>(event.type);
    ++event_counts_[static_cast<std::size_t>(type)];
    if (event_log_paused_ || !event_filter_[static_cast<std::size_t>(type)]) return;

    LoggedEvent logged;
    logged.type = event.type;
    logged.a = event.a.valid() ? event.a.name() : std::string("(borrado)");
    logged.b = event.b.valid() ? event.b.name() : std::string("(borrado)");
    logged.a_uuid = event.a.valid() ? event.a.uuid() : Uuid{};
    logged.b_uuid = event.b.valid() ? event.b.uuid() : Uuid{};
    logged.point = event.point;
    logged.step = event.step;
    logged.time = play_time_;
    event_log_.push_back(std::move(logged));
    while (event_log_.size() > 2000) event_log_.pop_front();

    // A la Consola: los Enter/Exit (los Stay y las particulas saturarian).
    const bool noisy = event.type == PhysicsEventType::CollisionStay || event.type == PhysicsEventType::TriggerStay ||
                       event.type == PhysicsEventType::ParticleCollision;
    // Con un tope por frame: cientos de objetos chocando a la vez no deben
    // llenar la Consola (y frenar el frame) linea a linea.
    if (event_log_console_ && !noisy) {
        if (console_events_this_frame_ < kConsoleEventsPerFrame) {
            const LoggedEvent& e = event_log_.back();
            std::cout << "[Fisica] " << physics::eventTypeName(event.type) << ": " << e.a << " / " << e.b << '\n';
        } else {
            ++console_events_skipped_;
        }
        ++console_events_this_frame_;
    }
}

// Centrados en la barra de titulo (Blender) o, en la barra de herramientas de
// los otros modos, con su alto (`bar_height`) y desde `left` (< 0: centrados).
void EditorApp::drawPlayControls(float bar_height, float left) {
    if (!has_project_) return;
    multiplay_.poll();  // Jugar en red: lanza los jugadores cuando toca y quita los cerrados
    namespace bl = blender;
    // Mas bajos que la barra de titulo y centrados en ella: si ocupan toda
    // la altura quedan pegados a los bordes y parecen cortados.
    const float caption = caption_height_ > 0.0f ? caption_height_ : ImGui::GetFrameHeight();
    const float bar = bar_height > 0.0f ? bar_height : caption;
    const float h = std::floor(std::max(bar - 8.0f, ImGui::GetFontSize() + 6.0f));
    const float button = std::floor(h * 1.3f);
    const float gap = 6.0f;  // entre grupos
    const float vr_width = playVrButtonWidth();
    const float options_width = std::floor(h * 0.8f);
    const float total = button * 3.0f + 2.0f + gap + vr_width + gap + options_width;
    const float x = left >= 0.0f ? left : std::floor((ImGui::GetWindowWidth() - total) * 0.5f);
    const float row_y = std::floor((bar - h) * 0.5f);
    ImGui::SetCursorPos(ImVec2(x, row_y));
    // Todos a esa altura: detras de otro boton de la barra, SameLine volveria a
    // la de la linea de ese boton.
    const auto same_row = [row_y](float spacing) {
        ImGui::SameLine(0.0f, spacing);
        ImGui::SetCursorPosY(row_y);
    };
    // Play, pausa y paso unidos, como los de la linea de tiempo de Blender;
    // el modo Play/Pausa en naranja (estado del editor, regla del tema).
    // Unreal: el triangulo verde y el cuadrado rojo de Parar. Unity: el boton
    // pulsado en azul (Play sigue siendo un triangulo; otro clic para).
    const UiMode ui_mode = theme::mode();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const auto play_button = [&](const char* id, bl::Glyph glyph, bool active, ImU32 color, ImDrawFlags corners,
                                 bool enabled) {
        const ImVec2 min = ImGui::GetCursorScreenPos();
        ImGui::BeginDisabled(!enabled);
        const bool pressed = ImGui::InvisibleButton(id, ImVec2(button, h));
        ImGui::EndDisabled();
        const bool hovered = ImGui::IsItemHovered() && enabled;
        const ImVec2 max(min.x + button, min.y + h);
        ImU32 bg = hovered ? theme::kBg4 : theme::kBg3;
        ImU32 ink = active ? IM_COL32(14, 14, 16, 255) : IM_COL32(235, 235, 235, 255);
        if (active) bg = color;
        if (ui_mode == UiMode::Unreal) {
            bg = hovered ? theme::kBg4 : (active && glyph == bl::Glyph::Pause ? theme::kAccentActive : theme::kBg3);
            ink = glyph == bl::Glyph::Play ? theme::kOk : (glyph == bl::Glyph::Stop ? theme::kRed : IM_COL32(235, 235, 235, 255));
        } else if (ui_mode == UiMode::Unity) {
            if (active) bg = theme::kAccent;
            ink = IM_COL32(235, 235, 235, 255);
        }
        if (!enabled) ink = theme::kTextFaint;
        draw->AddRectFilled(min, max, bg, 4.0f, corners);
        bl::drawGlyph(draw, glyph, ImVec2((min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f), h * 0.5f, ink);
        return pressed;
    };
    const bool playing_flat = (playing() && !play_vr_) || multiplay_.running();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(1.0f, ImGui::GetStyle().ItemSpacing.y));
    const bool stop_icon = playing_flat && ui_mode != UiMode::Unity;
    const bool play_pressed = play_button("##play", stop_icon ? bl::Glyph::Stop : bl::Glyph::Play, playing_flat,
                                          theme::kYellow, ImDrawFlags_RoundCornersLeft, !xrConnecting());
    if (play_pressed) {
        if (multiplay_.running() && !playing()) {
            multiplay_.stop();  // Jugar en red: cierra el servidor y los jugadores
        } else if (playing()) {
            exitPlay();
        } else {
            play_vr_ = false;
            enterPlay();
        }
    }
    ImGui::SetItemTooltip(playing() ? "Parar y restaurar la escena (Ctrl+P)" : "Play (Ctrl+P)");
    same_row(-1.0f);
    if (play_button("##pause", bl::Glyph::Pause, play_state_ == PlayState::Paused, theme::kYellowDeep,
                    ImDrawFlags_RoundCornersNone, true)) {
        togglePause();
    }
    ImGui::SetItemTooltip("Pausar / seguir (Ctrl+Mayus+P)");
    same_row(-1.0f);
    if (play_button("##step", bl::Glyph::StepForward, false, 0, ImDrawFlags_RoundCornersRight,
                    play_state_ == PlayState::Paused)) {
        ++step_requests_;
    }
    ImGui::SetItemTooltip("Un paso fijo de fisica (en pausa)");
    ImGui::PopStyleVar();
    same_row(gap);
    drawPlayVrButton(ImVec2(vr_width, h));  // al lado de Play: el juego en el casco (EditorXr.cpp)

    // Como el desplegable de Play de Unity (Play Focused / Unfocused).
    same_row(gap);
    {
        const ImVec2 min = ImGui::GetCursorScreenPos();
        const bool pressed = ImGui::InvisibleButton("##play_options", ImVec2(options_width, h));
        const ImVec2 max(min.x + options_width, min.y + h);
        draw->AddRectFilled(min, max, ImGui::IsItemHovered() ? theme::kBg4 : theme::kBg3, 4.0f);
        const ImVec2 c(std::floor((min.x + max.x) * 0.5f) + 0.5f, std::floor((min.y + max.y) * 0.5f) + 0.5f);
        const float s = std::floor(h * 0.14f) + 1.0f;
        draw->AddTriangleFilled(ImVec2(c.x - s, c.y - s * 0.5f), ImVec2(c.x + s, c.y - s * 0.5f),
                                ImVec2(c.x, c.y + s * 0.6f), IM_COL32(235, 235, 235, 255));
        if (pressed) ImGui::OpenPopup("##play_options_menu");
    }
    ImGui::SetItemTooltip(play_focus_game_ ? "Al dar Play: ir a la pestana Juego" : "Al dar Play: quedarse en la vista actual");
    if (ImGui::BeginPopup("##play_options_menu")) {
        ImGui::TextDisabled("Al dar Play");
        if (ImGui::RadioButton("Ir a la pestaña Juego", play_focus_game_)) {
            play_focus_game_ = true;
            ImGui::MarkIniSettingsDirty();
        }
        if (ImGui::RadioButton("Quedarse en la vista actual", !play_focus_game_)) {
            play_focus_game_ = false;
            ImGui::MarkIniSettingsDirty();
        }
        drawMultiPlayOptions();  // Jugar en red: servidor dedicado + jugadores (EditorMultiPlayUi.cpp)
        ImGui::EndPopup();
    }
}

// Preferencias del editor en CramionEditor.ini (el de ImGui, junto al .exe),
// seccion [Cramion][Editor].
void EditorApp::registerEditorSettings() {
    ImGuiSettingsHandler handler;
    handler.TypeName = "Cramion";
    handler.TypeHash = ImHashStr("Cramion");
    handler.UserData = this;
    handler.ReadOpenFn = [](ImGuiContext*, ImGuiSettingsHandler* h, const char* name) -> void* {
        return std::string_view(name) == "Editor" ? h->UserData : nullptr;
    };
    handler.ReadLineFn = [](ImGuiContext*, ImGuiSettingsHandler*, void* entry, const char* line) {
        auto* app = static_cast<EditorApp*>(entry);
        int value = 0;
        if (std::sscanf(line, "PlayFocusGame=%d", &value) == 1) app->play_focus_game_ = value != 0;
        // Jugar en red: jugadores, puerto y sonido (la opcion en si empieza apagada siempre).
        if (std::sscanf(line, "MultiPlayClients=%d", &value) == 1) app->multiplay_.options().clients = std::clamp(value, 1, 8);
        if (std::sscanf(line, "MultiPlayPort=%d", &value) == 1) app->multiplay_.options().port = std::clamp(value, 1, 65535);
        if (std::sscanf(line, "MultiPlaySoundFirstOnly=%d", &value) == 1) app->multiplay_.options().sound_first_only = value != 0;
    };
    handler.WriteAllFn = [](ImGuiContext*, ImGuiSettingsHandler* h, ImGuiTextBuffer* out) {
        const auto* app = static_cast<const EditorApp*>(h->UserData);
        out->appendf("[Cramion][Editor]\nPlayFocusGame=%d\n", app->play_focus_game_ ? 1 : 0);
        const MultiPlayOptions& mp = app->multiplay_.options();
        out->appendf("MultiPlayClients=%d\nMultiPlayPort=%d\nMultiPlaySoundFirstOnly=%d\n\n", mp.clients, mp.port,
                     mp.sound_first_only ? 1 : 0);
    };
    ImGui::AddSettingsHandler(&handler);
}

// -----------------------------------------------------------------------------
// Capas
// -----------------------------------------------------------------------------

bool EditorApp::layerCombo(const char* label, int& layer) {
    const std::string preview = std::to_string(layer) + ": " + physics_settings_.layerLabel(layer);
    bool changed = false;
    if (ImGui::BeginCombo(label, ("Capa  " + preview).c_str(), ImGuiComboFlags_HeightLarge)) {
        for (int i = 0; i < physics::kLayerCount; ++i) {
            if (physics_settings_.layer_names[static_cast<std::size_t>(i)].empty() && i != layer) continue;
            const std::string item = std::to_string(i) + ": " + physics_settings_.layerLabel(i);
            if (ImGui::Selectable(item.c_str(), i == layer)) {
                layer = i;
                changed = true;
            }
        }
        ImGui::Separator();
        ImGui::TextDisabled("Nombres y matriz: ventana Física > Capas");
        ImGui::EndCombo();
    }
    return changed;
}

bool EditorApp::layerMaskCombo(const char* label, std::uint32_t& mask) {
    std::string preview = mask == 0 ? "Nada" : (mask == physics::kAllLayers ? "Todo" : "");
    if (preview.empty()) {
        int count = 0;
        for (int i = 0; i < physics::kLayerCount; ++i) {
            if ((mask & physics::layerBit(i)) == 0) continue;
            if (++count <= 3) preview += (preview.empty() ? "" : ", ") + physics_settings_.layerLabel(i);
        }
        if (count > 3) preview = "Mixta (" + std::to_string(count) + " capas)";
    }
    bool changed = false;
    if (ImGui::BeginCombo(label, preview.c_str(), ImGuiComboFlags_HeightLarge)) {
        if (ImGui::Selectable("Nada", mask == 0)) {
            mask = 0;
            changed = true;
        }
        if (ImGui::Selectable("Todo", mask == physics::kAllLayers)) {
            mask = physics::kAllLayers;
            changed = true;
        }
        ImGui::Separator();
        for (int i = 0; i < physics::kLayerCount; ++i) {
            if (physics_settings_.layer_names[static_cast<std::size_t>(i)].empty() && (mask & physics::layerBit(i)) == 0) {
                continue;
            }
            bool on = (mask & physics::layerBit(i)) != 0;
            const std::string item = std::to_string(i) + ": " + physics_settings_.layerLabel(i);
            if (ImGui::Checkbox(item.c_str(), &on)) {
                mask = on ? (mask | physics::layerBit(i)) : (mask & ~physics::layerBit(i));
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    return changed;
}

// -----------------------------------------------------------------------------
// Ventana Fisica
// -----------------------------------------------------------------------------

void EditorApp::drawPhysicsWindow() {
    // La primera vez, junto a la Consola (si no, flotaria encima de la Escena).
    if (console_dock_id_ != 0) ImGui::SetNextWindowDockID(console_dock_id_, ImGuiCond_FirstUseEver);
    if (!beginArea(AreaEditor::Physics, &show_physics_)) {
        endArea();
        return;
    }
    bool settings_changed = false;
    bool settings_finished = false;
    const auto track = [&](bool changed) {
        settings_changed |= changed;
        settings_finished |= ImGui::IsItemDeactivatedAfterEdit();
    };

    if (ImGui::BeginTabBar("physics_tabs")) {
        // --- Eventos ---
        if (ImGui::BeginTabItem("Eventos")) {
            for (int i = 0; i < physics::kPhysicsEventTypeCount; ++i) {
                if (i > 0) ImGui::SameLine();
                bool on = event_filter_[static_cast<std::size_t>(i)];
                ImGui::PushStyleColor(ImGuiCol_Text, kEventColors[i]);
                char label[64];
                std::snprintf(label, sizeof(label), "%s %llu##f%d",
                              physics::eventTypeName(static_cast<PhysicsEventType>(i)),
                              static_cast<unsigned long long>(event_counts_[static_cast<std::size_t>(i)]), i);
                if (ImGui::Checkbox(label, &on)) event_filter_[static_cast<std::size_t>(i)] = on;
                ImGui::PopStyleColor();
            }
            ImGui::SetItemTooltip("Marca los tipos que se registran en la lista (el contador cuenta todos)");
            if (ImGui::Button("Limpiar")) {
                event_log_.clear();
                event_counts_.fill(0);
            }
            ImGui::SameLine();
            ImGui::Checkbox("Pausar registro", &event_log_paused_);
            ImGui::SameLine();
            ImGui::Checkbox("Enter/Exit en la Consola", &event_log_console_);
            if (!playing()) {
                ImGui::SameLine();
                ImGui::TextDisabled("(los eventos llegan en Play)");
            }
            if (ImGui::BeginTable("events", 6,
                                  ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
                                      ImGuiTableFlags_Resizable)) {
                ImGui::TableSetupScrollFreeze(0, 1);
                ImGui::TableSetupColumn("Tiempo", ImGuiTableColumnFlags_WidthFixed, 60.0f);
                ImGui::TableSetupColumn("Paso", ImGuiTableColumnFlags_WidthFixed, 50.0f);
                ImGui::TableSetupColumn("Evento", ImGuiTableColumnFlags_WidthFixed, 130.0f);
                ImGui::TableSetupColumn("A (trigger / emisor)");
                ImGui::TableSetupColumn("B (el otro)");
                ImGui::TableSetupColumn("Punto", ImGuiTableColumnFlags_WidthFixed, 150.0f);
                ImGui::TableHeadersRow();
                ImGuiListClipper clipper;
                clipper.Begin(static_cast<int>(event_log_.size()));
                while (clipper.Step()) {
                    for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
                        // Lo mas reciente arriba.
                        const LoggedEvent& e = event_log_[event_log_.size() - 1 - static_cast<std::size_t>(row)];
                        ImGui::TableNextRow();
                        ImGui::TableSetColumnIndex(0);
                        ImGui::Text("%.2f s", e.time);
                        ImGui::TableSetColumnIndex(1);
                        ImGui::Text("%llu", static_cast<unsigned long long>(e.step));
                        ImGui::TableSetColumnIndex(2);
                        ImGui::TextColored(kEventColors[static_cast<int>(e.type)], "%s", physics::eventTypeName(e.type));
                        ImGui::TableSetColumnIndex(3);
                        ImGui::PushID(row);
                        if (ImGui::Selectable(e.a.c_str(), isSelected(e.a_uuid)) && e.a_uuid.valid()) {
                            selectOnly(e.a_uuid);
                            revealInHierarchy(e.a_uuid);
                        }
                        ImGui::TableSetColumnIndex(4);
                        if (ImGui::Selectable((e.b + "##b").c_str(), isSelected(e.b_uuid)) && e.b_uuid.valid()) {
                            selectOnly(e.b_uuid);
                            revealInHierarchy(e.b_uuid);
                        }
                        ImGui::PopID();
                        ImGui::TableSetColumnIndex(5);
                        ImGui::TextDisabled("%.2f %.2f %.2f", e.point.x, e.point.y, e.point.z);
                    }
                }
                ImGui::EndTable();
            }
            ImGui::EndTabItem();
        }

        // --- Raycast ---
        if (ImGui::BeginTabItem("Raycast")) {
            drawRaycastTester();
            ImGui::EndTabItem();
        }

        // --- Tags ---
        if (ImGui::BeginTabItem("Tags")) {
            ImGui::TextDisabled("El tag de cada objeto se elige en la cabecera del Inspector (junto a la capa).");
            static std::string new_tag;
            ImGui::SetNextItemWidth(200.0f);
            const bool enter = ImGui::InputTextWithHint("##new_tag", "Tag nuevo...", &new_tag,
                                                        ImGuiInputTextFlags_EnterReturnsTrue);
            ImGui::SameLine();
            if ((ImGui::Button("Añadir") || enter) && ecs::addProjectTag(new_tag)) {
                ecs::saveTags(project_.settingsFolder() / "Tags.json", ecs::projectTags());
                new_tag.clear();
            }
            std::string remove;
            for (const std::string& tag : ecs::projectTags()) {
                ImGui::PushID(tag.c_str());
                const bool builtin = ecs::isBuiltinTag(tag);
                ImGui::BeginDisabled(builtin);
                if (ImGui::SmallButton("x")) remove = tag;
                ImGui::EndDisabled();
                ImGui::SameLine();
                ImGui::TextUnformatted(tag.c_str());
                if (builtin) {
                    ImGui::SameLine();
                    ImGui::TextDisabled("(integrado)");
                }
                ImGui::PopID();
            }
            if (!remove.empty()) {
                std::vector<std::string> tags = ecs::projectTags();
                tags.erase(std::remove(tags.begin(), tags.end(), remove), tags.end());
                ecs::setProjectTags(tags);
                ecs::saveTags(project_.settingsFolder() / "Tags.json", ecs::projectTags());
            }
            ImGui::EndTabItem();
        }

        // --- Capas ---
        if (ImGui::BeginTabItem("Capas")) {
            ImGui::TextDisabled("La capa de cada objeto se elige en la cabecera del Inspector.");
            if (ImGui::BeginTable("layers", 2, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_ScrollY,
                                  ImVec2(0.0f, 220.0f))) {
                ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, 30.0f);
                ImGui::TableSetupColumn("Nombre");
                for (int i = 0; i < physics::kLayerCount; ++i) {
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    ImGui::Text("%d", i);
                    ImGui::TableSetColumnIndex(1);
                    ImGui::PushID(i);
                    ImGui::SetNextItemWidth(-1.0f);
                    const bool builtin = i == physics::kLayerDefault || i == physics::kLayerTransparentFX ||
                                         i == physics::kLayerIgnoreRaycast || i == physics::kLayerWater ||
                                         i == physics::kLayerUI;
                    ImGui::BeginDisabled(builtin);
                    track(ImGui::InputTextWithHint("##name", "(sin usar)",
                                                   &physics_settings_.layer_names[static_cast<std::size_t>(i)]));
                    ImGui::EndDisabled();
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }

            // Matriz de colisiones (triangular, como la de Unity) de las capas con nombre.
            ImGui::SeparatorText("Matriz de colisiones");
            std::vector<int> named;
            for (int i = 0; i < physics::kLayerCount; ++i) {
                if (!physics_settings_.layer_names[static_cast<std::size_t>(i)].empty()) named.push_back(i);
            }
            const int n = static_cast<int>(named.size());
            if (ImGui::BeginTable("matrix", n + 1,
                                  ImGuiTableFlags_Borders | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_ScrollX)) {
                ImGui::TableSetupColumn("");
                for (int c = n - 1; c >= 0; --c) {
                    ImGui::TableSetupColumn(std::to_string(named[static_cast<std::size_t>(c)]).c_str());
                }
                ImGui::TableHeadersRow();
                for (int r = 0; r < n; ++r) {
                    const int a = named[static_cast<std::size_t>(r)];
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    ImGui::Text("%d: %s", a, physics_settings_.layerLabel(a).c_str());
                    for (int c = n - 1; c >= r; --c) {
                        const int b = named[static_cast<std::size_t>(c)];
                        ImGui::TableSetColumnIndex(n - c);
                        ImGui::PushID(a * 64 + b);
                        bool on = physics_settings_.layersCollide(a, b);
                        if (ImGui::Checkbox("##c", &on)) {
                            physics_settings_.setLayersCollide(a, b, on);
                            settings_changed = true;
                            settings_finished = true;
                        }
                        ImGui::SetItemTooltip("%s <-> %s", physics_settings_.layerLabel(a).c_str(),
                                              physics_settings_.layerLabel(b).c_str());
                        ImGui::PopID();
                    }
                }
                ImGui::EndTable();
            }
            ImGui::EndTabItem();
        }

        // --- Ajustes ---
        if (ImGui::BeginTabItem("Ajustes")) {
            track(ImGui::DragFloat3("Gravedad", &physics_settings_.gravity.x, 0.05f, -100.0f, 100.0f, "%.2f"));
            int rate = static_cast<int>(std::lround(1.0f / physics_settings_.fixed_step));
            if (ImGui::SliderInt("Pasos por segundo", &rate, 10, 240)) {
                physics_settings_.fixed_step = 1.0f / static_cast<float>(std::max(rate, 10));
                settings_changed = true;
            }
            settings_finished |= ImGui::IsItemDeactivatedAfterEdit();
            ImGui::SetItemTooltip("Frecuencia fija de la simulacion (Unity: Fixed Timestep)");
            track(ImGui::SliderInt("Pasos maximos por frame", &physics_settings_.max_substeps, 1, 16));
            track(ImGui::SliderInt("Subpasos de colision", &physics_settings_.collision_steps, 1, 8));
            ImGui::SetItemTooltip("Mas = mas estable con objetos rapidos o pilas altas (mas CPU)");
            track(ImGui::Checkbox("Los raycast tocan triggers", &physics_settings_.queries_hit_triggers));
            track(ImGui::DragFloat("Umbral para dormir", &physics_settings_.sleep_threshold, 0.005f, 0.0f, 2.0f,
                                   "%.3f m/s"));
            ImGui::SeparatorText("Gizmos");
            ImGui::Checkbox("Todos los colliders (no solo la selección)", &gizmo_all_colliders_);
            ImGui::Checkbox("Puntos de contacto (Play)", &gizmo_contacts_);
            ImGui::Checkbox("Velocidades (Play)", &gizmo_velocity_);
            ImGui::Checkbox("Consultas (rayos, esferas, cajas)", &gizmo_queries_);
            ImGui::EndTabItem();
        }

        // --- Estadisticas ---
        if (ImGui::BeginTabItem("Estadísticas")) {
            const physics::PhysicsStats stats = physics_.stats();
            ImGui::Text("Estado: %s", play_state_ == PlayState::Playing ? "Play"
                                      : play_state_ == PlayState::Paused ? "Pausa"
                                                                          : "Edicion (sin simular)");
            ImGui::Text("Tiempo de juego: %.2f s", play_time_);
            ImGui::Text("Cuerpos: %u (activos %u)", stats.bodies, stats.active_bodies);
            ImGui::Text("Contactos: %u parejas, %u en triggers", stats.contact_pairs, stats.trigger_pairs);
            ImGui::Text("Pasos simulados: %llu", static_cast<unsigned long long>(stats.steps));
            ImGui::Text("CPU de la fisica: %.2f ms", stats.step_milliseconds);
            ImGui::Text("Partículas: %zu (choques %llu)", particles_.particleCount(),
                        static_cast<unsigned long long>(particles_.collisionCount()));
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    if (settings_changed) {
        applyPhysicsSettings();
        physics_settings_dirty_ = true;
    }
    if (settings_finished && physics_settings_dirty_) {
        savePhysicsSettings();
    }
    endArea();
}

// -----------------------------------------------------------------------------
// Probador de raycast
// -----------------------------------------------------------------------------

void EditorApp::drawRaycastTester() {
    ImGui::Checkbox("Mostrar y relanzar cada frame", &raycast_.enabled);
    ImGui::SameLine();
    if (ImGui::Button("Lanzar")) {
        raycast_.enabled = true;
        runRaycastTester();
    }
    ImGui::Combo("Consulta", &raycast_.query, "Raycast\0RaycastAll\0SphereCast\0OverlapSphere\0OverlapBox\0");
    ImGui::Combo("Origen", &raycast_.origin,
                 "Cámara (centro de la vista)\0Selección (hacia delante)\0Manual\0Ratón (Alt + clic en la escena)\0");
    if (raycast_.origin == 2) {
        ImGui::DragFloat3("Desde", &raycast_.manual_origin.x, 0.05f);
        ImGui::DragFloat3("Dirección", &raycast_.manual_direction.x, 0.01f, -1.0f, 1.0f);
    }
    ImGui::Checkbox("Alt + clic en la escena lanza desde el ratón", &raycast_.click_from_mouse);
    ImGui::DragFloat("Distancia", &raycast_.distance, 0.5f, 0.1f, 10000.0f, "%.1f m");
    if (raycast_.query >= 2) {
        ImGui::DragFloat(raycast_.query == 4 ? "Semilado" : "Radio", &raycast_.radius, 0.01f, 0.01f, 100.0f, "%.2f m");
    }
    layerMaskCombo("Capas (máscara)", raycast_.mask);
    ImGui::Combo("Triggers", &raycast_.triggers, "Según los ajustes\0Tocarlos\0Ignorarlos\0");

    ImGui::SeparatorText("Resultado");
    if (raycast_.query <= 2) {
        if (raycast_.hits.empty()) {
            ImGui::TextDisabled("Nada (%s de %.1f m)", queryName(raycast_.query), raycast_.distance);
        }
        for (std::size_t i = 0; i < raycast_.hits.size(); ++i) {
            const physics::RaycastHit& h = raycast_.hits[i];
            ImGui::PushID(static_cast<int>(i));
            const std::string name = h.entity.valid() ? h.entity.name() : std::string("?");
            if (ImGui::Selectable(name.c_str(), h.entity.valid() && isSelected(h.entity.uuid())) && h.entity.valid()) {
                selectOnly(h.entity.uuid());
                revealInHierarchy(h.entity.uuid());
            }
            ImGui::PopID();
            ImGui::SameLine(180.0f);
            ImGui::TextDisabled("%.2f m  capa %s%s  normal %.2f %.2f %.2f", h.distance,
                                physics_settings_.layerLabel(h.layer).c_str(), h.trigger ? "  (trigger)" : "",
                                h.normal.x, h.normal.y, h.normal.z);
        }
    } else {
        if (raycast_.overlaps.empty()) ImGui::TextDisabled("Nada solapa");
        for (std::size_t i = 0; i < raycast_.overlaps.size(); ++i) {
            const ecs::Entity e = raycast_.overlaps[i];
            if (!e.valid()) continue;
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::Selectable(e.name().c_str(), isSelected(e.uuid()))) {
                selectOnly(e.uuid());
                revealInHierarchy(e.uuid());
            }
            ImGui::PopID();
        }
    }
}

void EditorApp::runRaycastTester() {
    RaycastTester& t = raycast_;
    physics::QueryFilter filter;
    filter.layer_mask = t.mask;
    filter.triggers = static_cast<physics::QueryTriggers>(t.triggers);
    Vec3 origin{};
    Vec3 direction{0.0f, 0.0f, -1.0f};
    switch (t.origin) {
        case 0:
            origin = scene_.camera().position();
            direction = scene_.camera().forward();
            break;
        case 1: {
            const ecs::Entity e = world_.find(active_);
            if (!e.valid()) return;
            origin = e.worldPosition();
            direction = e.forward();
            filter.ignore = e;  // sin tocarse a si misma
            break;
        }
        case 2:
            origin = t.manual_origin;
            direction = t.manual_direction;
            break;
        default:
            if (!t.has_mouse_ray) return;
            origin = t.mouse_origin;
            direction = t.mouse_direction;
            break;
    }
    direction = safeNormalize(direction, Vec3{0.0f, -1.0f, 0.0f});
    t.from = origin;
    t.to = origin + direction * t.distance;
    t.hits.clear();
    t.overlaps.clear();
    physics::RaycastHit hit;
    switch (t.query) {
        case 0:
            if (physics_.raycast(origin, direction, t.distance, hit, filter)) t.hits.push_back(hit);
            break;
        case 1: t.hits = physics_.raycastAll(origin, direction, t.distance, filter); break;
        case 2:
            if (physics_.sphereCast(origin, t.radius, direction, t.distance, hit, filter)) t.hits.push_back(hit);
            break;
        case 3: {
            // Donde acaba el rayo (o donde toca).
            physics::RaycastHit end;
            const Vec3 center = physics_.raycast(origin, direction, t.distance, end, filter) ? end.point : t.to;
            t.to = center;
            t.overlaps = physics_.overlapSphere(center, t.radius, filter);
            break;
        }
        default: {
            physics::RaycastHit end;
            const Vec3 center = physics_.raycast(origin, direction, t.distance, end, filter) ? end.point : t.to;
            t.to = center;
            t.overlaps = physics_.overlapBox(center, Vec3{t.radius, t.radius, t.radius}, Quat{}, filter);
            break;
        }
    }
    if (!t.hits.empty() && t.query != 1) t.to = origin + direction * t.hits.front().distance;
}

// -----------------------------------------------------------------------------
// Gizmos
// -----------------------------------------------------------------------------

void EditorApp::drawColliderGizmo(ecs::Entity e, bool selected) {
    const Mat4& m = e.worldMatrix();
    const Frame f = frameOf(m);
    const bool sleeping = playing() && physics_.hasBody(e) && e.has<physics::Rigidbody>() &&
                          e.get<physics::Rigidbody>().type == physics::BodyType::Dynamic && physics_.isSleeping(e);
    const float alpha = selected ? 1.0f : 0.7f;
    const auto colorFor = [&](const physics::ColliderMaterial& material) {
        return fade(material.is_trigger ? kTriggerColor : (sleeping ? kSleepingColor : kColliderColor), alpha);
    };
    const Mat4 view = scene_.camera().view();
    const Vec3 cam_right = core::normalize(Vec3{view.m[0][0], view.m[1][0], view.m[2][0]});
    const Vec3 cam_up = core::normalize(Vec3{view.m[0][1], view.m[1][1], view.m[2][1]});
    const auto arc = [&](const Vec3& c, const Vec3& u, const Vec3& v, float r, float a0, float a1, ImU32 color) {
        constexpr int kSegments = 24;
        Vec3 previous = c + u * (std::cos(a0) * r) + v * (std::sin(a0) * r);
        for (int i = 1; i <= kSegments; ++i) {
            const float a = a0 + (a1 - a0) * static_cast<float>(i) / kSegments;
            const Vec3 p = c + u * (std::cos(a) * r) + v * (std::sin(a) * r);
            overlayLine(previous, p, color);
            previous = p;
        }
    };

    if (const physics::BoxCollider* box = e.tryGet<physics::BoxCollider>()) {
        overlayBoxEdges(m * core::translate(box->center) * core::scale(box->size), colorFor(box->material));
    }
    if (const physics::SphereCollider* sphere = e.tryGet<physics::SphereCollider>()) {
        const ImU32 color = colorFor(sphere->material);
        const Vec3 c = ecs::transformPoint(m, sphere->center);
        const float r = sphere->radius * std::max({f.scale.x, f.scale.y, f.scale.z});
        overlayCircle(c, f.axes[0], f.axes[1], r, color);
        overlayCircle(c, f.axes[1], f.axes[2], r, color);
        overlayCircle(c, f.axes[0], f.axes[2], r, color);
        overlayCircle(c, cam_right, cam_up, r, fade(color, 0.5f));  // contorno
    }
    if (const physics::CapsuleCollider* capsule = e.tryGet<physics::CapsuleCollider>()) {
        const ImU32 color = colorFor(capsule->material);
        const int a = static_cast<int>(capsule->axis);
        const Vec3 dir = f.axes[a];
        const Vec3 u = f.axes[(a + 1) % 3];
        const Vec3 v = f.axes[(a + 2) % 3];
        const float s_axis = (&f.scale.x)[a];
        const float s_radius = std::max((&f.scale.x)[(a + 1) % 3], (&f.scale.x)[(a + 2) % 3]);
        const float r = capsule->radius * s_radius;
        const float half = std::max(capsule->height * s_axis * 0.5f - r, 0.0f);
        const Vec3 c = ecs::transformPoint(m, capsule->center);
        const Vec3 top = c + dir * half;
        const Vec3 bottom = c - dir * half;
        overlayCircle(top, u, v, r, color);
        overlayCircle(bottom, u, v, r, color);
        for (const Vec3& side : {u, u * -1.0f, v, v * -1.0f}) {
            overlayLine(top + side * r, bottom + side * r, color);
        }
        arc(top, u, dir, r, 0.0f, core::kPi, color);
        arc(top, v, dir, r, 0.0f, core::kPi, color);
        arc(bottom, u, dir * -1.0f, r, 0.0f, core::kPi, color);
        arc(bottom, v, dir * -1.0f, r, 0.0f, core::kPi, color);
    }
    if (const physics::CharacterController* cc = e.tryGet<physics::CharacterController>()) {
        // Siempre vertical (en el mundo), con la escala de la entidad; agachado, mas baja.
        const ImU32 color = fade(kCharacterColor, alpha);
        const float r = cc->radius * std::max(f.scale.x, f.scale.z);
        const float full = std::max(cc->height * f.scale.y, 2.0f * r);
        const bool crouched = playing() && physics_.characterState(e).crouching;
        const float height = crouched ? std::clamp(cc->crouch_height * f.scale.y, 2.0f * r, full) : full;
        Vec3 c = f.origin + Vec3{cc->center.x * f.scale.x, cc->center.y * f.scale.y, cc->center.z * f.scale.z};
        c.y -= (full - height) * 0.5f;
        const float half = std::max(height * 0.5f - r, 0.0f);
        const Vec3 dir{0.0f, 1.0f, 0.0f}, u{1.0f, 0.0f, 0.0f}, v{0.0f, 0.0f, 1.0f};
        const Vec3 top = c + dir * half;
        const Vec3 bottom = c - dir * half;
        overlayCircle(top, u, v, r, color);
        overlayCircle(bottom, u, v, r, color);
        for (const Vec3& side : {u, u * -1.0f, v, v * -1.0f}) overlayLine(top + side * r, bottom + side * r, color);
        arc(top, u, dir, r, 0.0f, core::kPi, color);
        arc(top, v, dir, r, 0.0f, core::kPi, color);
        arc(bottom, u, dir * -1.0f, r, 0.0f, core::kPi, color);
        arc(bottom, v, dir * -1.0f, r, 0.0f, core::kPi, color);
        // Altura de escalon y hacia donde mira.
        const Vec3 feet = c - dir * (half + r);
        overlayCircle(feet + dir * (cc->step_offset * f.scale.y), u, v, r * 1.1f, fade(color, 0.45f));
        overlayLine(c, c + e.forward() * (r * 1.8f), color);
        // En Play: la velocidad y el suelo que pisa.
        if (playing()) {
            const physics::PhysicsSystem::CharacterState s = physics_.characterState(e);
            if (s.valid) {
                overlayLine(c, c + s.velocity * 0.25f, fade(kCharacterColor, 1.0f));
                if (s.grounded) overlayLine(s.ground_point, s.ground_point + s.ground_normal * 0.5f, fade(kSleepingColor, alpha));
            }
        }
    }
    if (const physics::MeshCollider* mesh = e.tryGet<physics::MeshCollider>()) {
        // La forma que usa Jolt de verdad (malla o envolvente convexa), toda:
        // se guarda por entidad y se rehace si el objeto se mueve o cada
        // medio segundo (el cuerpo pudo reconstruirse).
        ColliderWire& wire = collider_wire_cache_[static_cast<std::uint32_t>(e.handle())];
        const int frame = ImGui::GetFrameCount();
        if (wire.triangles.empty() || frame - wire.frame > 30 ||
            std::memcmp(&wire.matrix, &m, sizeof(Mat4)) != 0) {
            wire.triangles.clear();
            physics_.bodyTriangles(e, wire.triangles, std::size_t{4} << 20);
            wire.matrix = m;
            wire.frame = frame;
        }
        const std::size_t count = wire.triangles.size() / 3;
        if (count > 0) {
            const ImU32 color = fade(colorFor(mesh->material), 0.8f);
            // Si hay demasiados, uno de cada `step` repartidos por toda la
            // malla (antes se cortaba y faltaba un trozo).
            const std::size_t budget = selected ? 60000 : 15000;
            const std::size_t step = (count + budget - 1) / budget;
            for (std::size_t t = 0; t < count; t += step) {
                const Vec3* v = &wire.triangles[t * 3];
                overlayLine(v[0], v[1], color);
                overlayLine(v[1], v[2], color);
                overlayLine(v[2], v[0], color);
            }
        }
    }
    if (const physics::PlaneCollider* plane = e.tryGet<physics::PlaneCollider>()) {
        // Plano infinito: una rejilla de 10 x 10 m y su normal.
        const ImU32 color = colorFor(plane->material);
        const Vec3 x = f.axes[0];
        const Vec3 z = f.axes[2];
        for (int i = -5; i <= 5; ++i) {
            const float k = static_cast<float>(i);
            overlayLine(f.origin + x * k - z * 5.0f, f.origin + x * k + z * 5.0f, fade(color, i == 0 ? 1.0f : 0.5f));
            overlayLine(f.origin + z * k - x * 5.0f, f.origin + z * k + x * 5.0f, fade(color, i == 0 ? 1.0f : 0.5f));
        }
        overlayLine(f.origin, f.origin + f.axes[1] * 1.0f, color);
        overlayCone(f.origin + f.axes[1] * 1.0f, f.axes[1], 0.2f, 0.06f, color);
    }
}

void EditorApp::drawParticleEmitterGizmo(ecs::Entity e) {
    const physics::ParticleSystem* ps = e.tryGet<physics::ParticleSystem>();
    if (ps == nullptr) return;
    const Mat4& m = e.worldMatrix();
    const Frame f = frameOf(m);
    const Vec3 up = f.axes[1];
    const float radius = ps->shape_radius * std::max(f.scale.x, f.scale.z);
    switch (ps->shape) {
        case physics::EmitterShape::Cone: {
            const float length = 1.0f;
            const float top_radius = radius + length * std::tan(core::radians(std::clamp(ps->cone_angle, 0.0f, 89.0f)));
            const Vec3 top = f.origin + up * length;
            overlayCircle(f.origin, f.axes[0], f.axes[2], std::max(radius, 0.01f), kEmitterColor);
            overlayCircle(top, f.axes[0], f.axes[2], top_radius, kEmitterColor);
            for (const Vec3& side : {f.axes[0], f.axes[0] * -1.0f, f.axes[2], f.axes[2] * -1.0f}) {
                overlayLine(f.origin + side * radius, top + side * top_radius, kEmitterColor);
            }
            break;
        }
        case physics::EmitterShape::Sphere:
            overlayCircle(f.origin, f.axes[0], f.axes[1], std::max(radius, 0.01f), kEmitterColor);
            overlayCircle(f.origin, f.axes[1], f.axes[2], std::max(radius, 0.01f), kEmitterColor);
            overlayCircle(f.origin, f.axes[0], f.axes[2], std::max(radius, 0.01f), kEmitterColor);
            break;
        case physics::EmitterShape::Box:
            overlayBoxEdges(m * core::scale(ps->box_size), kEmitterColor);
            break;
        case physics::EmitterShape::Point:
            for (int i = 0; i < 3; ++i) overlayLine(f.origin - f.axes[i] * 0.15f, f.origin + f.axes[i] * 0.15f, kEmitterColor);
            break;
    }
    // Direccion de salida.
    overlayLine(f.origin, f.origin + up * 0.6f, fade(kEmitterColor, 0.6f));
}

void EditorApp::drawPhysicsGizmos() {
    if (!has_project_ || !physics_.running()) return;

    // --- Colliders ---
    std::vector<ecs::Entity> selected = selectedEntities();
    if (gizmo_all_colliders_) {
        std::vector<entt::entity> all;
        const auto gather = [&](auto view) {
            for (const entt::entity h : view) all.push_back(h);
        };
        entt::registry& registry = world_.registry();
        gather(registry.view<physics::BoxCollider>());
        gather(registry.view<physics::SphereCollider>());
        gather(registry.view<physics::CapsuleCollider>());
        gather(registry.view<physics::MeshCollider>());
        gather(registry.view<physics::PlaneCollider>());
        gather(registry.view<physics::CharacterController>());
        std::sort(all.begin(), all.end());
        all.erase(std::unique(all.begin(), all.end()), all.end());
        for (const entt::entity h : all) {
            const ecs::Entity e = world_.wrap(h);
            if (e.activeInHierarchy()) drawColliderGizmo(e, isSelected(e.uuid()));
        }
    } else {
        for (const ecs::Entity e : selected) {
            if (e.activeInHierarchy() && physics::hasCollider(e)) drawColliderGizmo(e, true);
        }
    }
    for (const ecs::Entity e : selected) {
        if (e.activeInHierarchy()) drawParticleEmitterGizmo(e);
    }

    // --- Wheel Colliders: la rueda (en su posicion de reposo, o la de Jolt en
    // Play) y el recorrido de la suspension. Con su coche o ella seleccionados.
    for (const entt::entity h : world_.registry().view<physics::WheelCollider>()) {
        const ecs::Entity wheel = world_.wrap(h);
        if (!wheel.activeInHierarchy()) continue;
        const ecs::Entity car = wheel.parent();
        const bool chosen = isSelected(wheel.uuid()) || (car.valid() && isSelected(car.uuid()));
        if (!chosen && !gizmo_all_colliders_) continue;
        const physics::WheelCollider& collider = wheel.get<physics::WheelCollider>();
        const Mat4& m = wheel.worldMatrix();
        const Frame f = frameOf(m);
        const Mat4& car_matrix = car.valid() ? car.worldMatrix() : m;
        const Vec3 up = frameOf(car_matrix).axes[1];
        const Vec3 forward = frameOf(car_matrix).axes[2];
        const Vec3 axle = frameOf(car_matrix).axes[0];
        const Vec3 attach = f.origin;
        const Vec3 top = attach - up * collider.suspension_min;
        const Vec3 rest = attach - up * collider.suspension_max;
        const ImU32 color = fade(kColliderColor, chosen ? 1.0f : 0.7f);
        overlayLine(top, rest, fade(color, 0.6f));
        overlayLine(top - forward * 0.08f, top + forward * 0.08f, color);
        overlayLine(rest - forward * 0.08f, rest + forward * 0.08f, color);
        overlayCircle(rest, up, forward, collider.radius, color);
        overlayCircle(rest + axle * (collider.width * 0.5f), up, forward, collider.radius, fade(color, 0.5f));
        overlayCircle(rest - axle * (collider.width * 0.5f), up, forward, collider.radius, fade(color, 0.5f));
    }

    // --- Contactos y velocidades (Play) ---
    if (playing() && gizmo_contacts_) {
        for (const physics::ContactDebug& c : physics_.contactPoints()) {
            const ImU32 color = c.trigger ? kTriggerColor : kContactColor;
            const float s = 0.04f;
            overlayLine(c.point - Vec3{s, 0, 0}, c.point + Vec3{s, 0, 0}, color);
            overlayLine(c.point - Vec3{0, s, 0}, c.point + Vec3{0, s, 0}, color);
            overlayLine(c.point - Vec3{0, 0, s}, c.point + Vec3{0, 0, s}, color);
            if (!c.trigger) overlayLine(c.point, c.point + c.normal * 0.3f, fade(color, 0.8f));
        }
    }
    if (playing() && gizmo_velocity_) {
        for (const ecs::Entity e : selected) {
            if (!physics_.hasBody(e) || !e.has<physics::Rigidbody>()) continue;
            const Vec3 v = physics_.linearVelocity(e);
            const float speed = core::length(v);
            if (speed < 0.01f) continue;
            const Vec3 from = physics_.centerOfMass(e);
            const Vec3 to = from + v * 0.25f;
            overlayLine(from, to, kVelocityColor);
            overlayCone(to, v, std::min(0.25f, speed * 0.05f + 0.05f), 0.04f, kVelocityColor);
        }
    }

    // --- Juntas (Joints.h) de lo seleccionado: anclaje, punto conectado, eje y limites ---
    // Arco de `from` a `to` grados alrededor de `axis` empezando en `zero` (radio r).
    const auto arc = [&](const Vec3& c, const Vec3& axis, const Vec3& zero, float r, float from, float to, ImU32 color,
                         bool spokes) {
        const Vec3 u = safeNormalize(zero, Vec3{0, 1, 0});
        const Vec3 v = core::cross(safeNormalize(axis, Vec3{1, 0, 0}), u);
        const int steps = std::max(4, static_cast<int>(std::abs(to - from) / 6.0f));
        Vec3 prev{};
        for (int i = 0; i <= steps; ++i) {
            const float a = (from + (to - from) * static_cast<float>(i) / static_cast<float>(steps)) * 0.017453292f;
            const Vec3 p = c + (u * std::cos(a) + v * std::sin(a)) * r;
            if (i > 0) overlayLine(prev, p, color);
            if (spokes && (i == 0 || i == steps)) overlayLine(c, p, color);
            prev = p;
        }
    };
    const auto dirAt = [](const Vec3& axis, const Vec3& zero, float degrees) {
        const Vec3 u = safeNormalize(zero, Vec3{0, 1, 0});
        const Vec3 v = core::cross(safeNormalize(axis, Vec3{1, 0, 0}), u);
        const float a = degrees * 0.017453292f;
        return u * std::cos(a) + v * std::sin(a);
    };
    for (const physics::JointDebug& j : physics_.jointDebug(world_)) {
        if (std::find(selected.begin(), selected.end(), j.entity) == selected.end()) continue;
        const ImU32 color = j.broken ? kRayMiss : kCharacterColor;
        const ImU32 limit_color = j.broken ? fade(kRayMiss, 0.6f) : IM_COL32(255, 190, 70, 220);
        const float size = gizmoWorldSize(j.anchor) * 0.25f;
        overlayScreenDisc(j.anchor, gizmoWorldSize(j.anchor) * 0.03f, color);
        overlayScreenDisc(j.connected_anchor, gizmoWorldSize(j.connected_anchor) * 0.02f, fade(color, 0.7f));
        overlayLine(j.anchor, j.connected_anchor, color);
        if (j.type != physics::JointType::Distance && j.type != physics::JointType::Spring &&
            j.type != physics::JointType::Fixed) {
            overlayLine(j.anchor - j.axis * size, j.anchor + j.axis * size, fade(color, 0.8f));
            overlayCone(j.anchor + j.axis * size, j.axis, size * 0.25f, size * 0.08f, color);
        }
        switch (j.type) {
            case physics::JointType::Hinge: {
                // Arco de los limites (desde el lado conectado) y el angulo de ahora.
                const float r = size * 0.8f;
                if (j.use_limits) arc(j.anchor, j.ref_axis, j.ref_normal, r, j.limit_min, j.limit_max, limit_color, true);
                else overlayCircle(j.anchor, safeNormalize(j.ref_normal, Vec3{0, 1, 0}),
                                   core::cross(safeNormalize(j.ref_axis, Vec3{1, 0, 0}), safeNormalize(j.ref_normal, Vec3{0, 1, 0})), r,
                                   fade(limit_color, 0.5f));
                overlayLine(j.anchor, j.anchor + dirAt(j.ref_axis, j.ref_normal, j.current) * (r * 1.15f), color);
                break;
            }
            case physics::JointType::Slider: {
                // Recorrido permitido en el eje (tope a tope) y la posicion de ahora.
                if (j.use_limits) {
                    const Vec3 a = j.connected_anchor + j.ref_axis * j.limit_min;
                    const Vec3 b = j.connected_anchor + j.ref_axis * j.limit_max;
                    overlayLine(a, b, limit_color);
                    const Vec3 n = safeNormalize(j.ref_normal, Vec3{0, 1, 0}) * (size * 0.15f);
                    overlayLine(a - n, a + n, limit_color);
                    overlayLine(b - n, b + n, limit_color);
                }
                break;
            }
            case physics::JointType::Distance:
            case physics::JointType::Spring: {
                // Distancias minima y maxima alrededor del punto conectado (en el plano de la vista).
                const Vec3 d = safeNormalize(j.anchor - j.connected_anchor, Vec3{0, 1, 0});
                const Vec3 side = safeNormalize(core::cross(d, std::abs(d.y) < 0.9f ? Vec3{0, 1, 0} : Vec3{1, 0, 0}), Vec3{1, 0, 0});
                if (j.limit_max > 1e-4f) arc(j.connected_anchor, side, d, j.limit_max, -25.0f, 25.0f, limit_color, false);
                if (j.limit_min > 1e-4f && j.limit_min < j.limit_max - 1e-4f) {
                    arc(j.connected_anchor, side, d, j.limit_min, -25.0f, 25.0f, fade(limit_color, 0.6f), false);
                }
                break;
            }
            case physics::JointType::Configurable: {
                // Giro X (twist) alrededor del eje; Y y Z (swing) como abanicos; lo lineal, cajas de segmentos.
                const Vec3 x = safeNormalize(j.ref_axis, Vec3{1, 0, 0});
                const Vec3 y = safeNormalize(j.ref_normal, Vec3{0, 1, 0});
                const Vec3 z = core::cross(x, y);
                const float r = size * 0.8f;
                const Vec3 axes[3] = {x, y, z};
                const Vec3 zeros[3] = {y, z, x};
                for (int k = 0; k < 3; ++k) {
                    const physics::JointMotion m = j.motion[3 + k];
                    if (m == physics::JointMotion::Locked) continue;
                    if (m == physics::JointMotion::Free) {
                        overlayCircle(j.anchor, zeros[k], core::cross(axes[k], zeros[k]), r * (1.0f - 0.12f * static_cast<float>(k)),
                                      fade(limit_color, 0.35f));
                        continue;
                    }
                    const float lo = (&j.angular_min.x)[k];
                    const float hi = (&j.angular_max.x)[k];
                    arc(j.anchor, axes[k], zeros[k], r * (1.0f - 0.12f * static_cast<float>(k)), std::min(lo, hi), std::max(lo, hi),
                        k == 0 ? limit_color : fade(limit_color, 0.75f), true);
                }
                for (int k = 0; k < 3; ++k) {
                    const physics::JointMotion m = j.motion[k];
                    if (m == physics::JointMotion::Locked) continue;
                    const float lo = m == physics::JointMotion::Free ? -size : (&j.linear_min.x)[k];
                    const float hi = m == physics::JointMotion::Free ? size : (&j.linear_max.x)[k];
                    overlayLine(j.connected_anchor + axes[k] * lo, j.connected_anchor + axes[k] * hi,
                                m == physics::JointMotion::Free ? fade(limit_color, 0.35f) : limit_color);
                }
                break;
            }
            case physics::JointType::Fixed:
            case physics::JointType::Count: break;
        }
    }

    // --- Consultas (las del juego y el probador) ---
    const auto drawRay = [&](const Vec3& from, const Vec3& to, bool hit, const Vec3& point, const Vec3& normal) {
        overlayLine(from, to, hit ? kRayHit : kRayMiss);
        if (hit) {
            overlayScreenDisc(point, gizmoWorldSize(point) * 0.04f, kHitPoint);
            overlayLine(point, point + normal * 0.5f, kHitPoint);
            overlayCone(point + normal * 0.5f, normal, 0.1f, 0.035f, kHitPoint);
        }
    };
    const auto drawSphere = [&](const Vec3& c, float r, ImU32 color) {
        overlayCircle(c, Vec3{1, 0, 0}, Vec3{0, 1, 0}, r, color);
        overlayCircle(c, Vec3{0, 1, 0}, Vec3{0, 0, 1}, r, color);
        overlayCircle(c, Vec3{1, 0, 0}, Vec3{0, 0, 1}, r, color);
    };
    if (gizmo_queries_) {
        for (const physics::QueryDebug& q : physics_.recordedQueries()) {
            switch (q.kind) {
                case physics::QueryDebug::Kind::Ray: drawRay(q.origin, q.end, q.hit, q.hit_point, q.hit_normal); break;
                case physics::QueryDebug::Kind::SphereCast:
                    drawRay(q.origin, q.end, q.hit, q.hit_point, q.hit_normal);
                    drawSphere(q.end, q.extents.x, q.hit ? kRayHit : kRayMiss);
                    break;
                case physics::QueryDebug::Kind::OverlapSphere:
                    drawSphere(q.origin, q.extents.x, q.hit ? kRayHit : kRayMiss);
                    break;
                case physics::QueryDebug::Kind::OverlapBox:
                    overlayBoxEdges(core::composeTrs(q.origin, q.rotation, q.extents * 2.0f), q.hit ? kRayHit : kRayMiss);
                    break;
            }
        }
        physics_.clearRecordedQueries();
    }

    // Probador: se relanza cada frame (salvo el del raton, que va por clic).
    if (raycast_.enabled) {
        const bool record = gizmo_queries_;
        physics_.setRecordQueries(false);  // se dibuja aqui mismo
        if (raycast_.origin != 3) runRaycastTester();
        physics_.setRecordQueries(record);
        const RaycastTester& t = raycast_;
        if (t.query <= 2) {
            const bool hit = !t.hits.empty();
            drawRay(t.from, t.query == 1 ? t.from + safeNormalize(t.to - t.from, Vec3{}) * t.distance : t.to, hit,
                    hit ? t.hits.front().point : Vec3{}, hit ? t.hits.front().normal : Vec3{});
            for (std::size_t i = 1; i < t.hits.size(); ++i) {
                overlayScreenDisc(t.hits[i].point, gizmoWorldSize(t.hits[i].point) * 0.03f, kHitPoint);
            }
            if (t.query == 2) {
                drawSphere(t.from, t.radius, fade(kRayHit, 0.5f));
                drawSphere(t.to, t.radius, hit ? kRayHit : kRayMiss);
            }
        } else {
            overlayLine(t.from, t.to, fade(kRayHit, 0.5f));
            const ImU32 color = t.overlaps.empty() ? kRayMiss : kRayHit;
            if (t.query == 3) {
                drawSphere(t.to, t.radius, color);
            } else {
                overlayBoxEdges(core::translate(t.to) * core::scale(Vec3{t.radius, t.radius, t.radius} * 2.0f), color);
            }
            for (const ecs::Entity e : t.overlaps) {
                if (e.valid() && physics::hasCollider(e)) drawColliderGizmo(e, true);
            }
        }
    }
}

// Asas para mover el anclaje de la junta elegida en el Inspector ("Editar
// anclaje"): el anclaje (id 20) y, sin anclaje conectado automatico, el del
// otro lado (21). Se arrastran en el plano de la vista que pasa por el asa.
bool EditorApp::drawJointHandles() {
    ecs::Entity e = world_.find(active_);
    if (!edit_joint_ || !e.valid() || flying_ || playing()) {
        if (collider_handle_drag_ >= 20) collider_handle_drag_ = 0;
        return false;
    }
    const ecs::ComponentType* type =
        ecs::ComponentRegistry::instance().find(physics::jointComponentName(static_cast<physics::JointType>(joint_handle_type_)));
    if (type == nullptr || !type->has(world_, e.handle())) {
        if (collider_handle_drag_ >= 20) collider_handle_drag_ = 0;
        return false;
    }
    physics::JointSettings* joint = nullptr;
    switch (static_cast<physics::JointType>(joint_handle_type_)) {
        case physics::JointType::Fixed: joint = e.tryGet<physics::FixedJoint>(); break;
        case physics::JointType::Hinge: joint = e.tryGet<physics::HingeJoint>(); break;
        case physics::JointType::Slider: joint = e.tryGet<physics::SliderJoint>(); break;
        case physics::JointType::Distance: joint = e.tryGet<physics::DistanceJoint>(); break;
        case physics::JointType::Spring: joint = e.tryGet<physics::SpringJoint>(); break;
        case physics::JointType::Configurable: joint = e.tryGet<physics::ConfigurableJoint>(); break;
        case physics::JointType::Count: break;
    }
    if (joint == nullptr) return false;
    const Mat4& m = e.worldMatrix();
    ecs::Entity other = joint->connected_body.valid() ? world_.find(joint->connected_body) : ecs::Entity{};
    const Vec3 anchor = ecs::transformPoint(m, joint->anchor);
    const bool has_connected = !joint->auto_connected_anchor;
    const Vec3 connected = !has_connected ? anchor
                           : other.valid() ? ecs::transformPoint(other.worldMatrix(), joint->connected_anchor)
                                           : joint->connected_anchor;

    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->PushClipRect(ImVec2(view_x_, view_y_), ImVec2(view_x_ + view_w_, view_y_ + view_h_), true);
    ImGuiIO& io = ImGui::GetIO();
    bool hovered_any = false;
    const auto handle = [&](const Vec3& p, int id, ImU32 color) {
        float x = 0.0f, y = 0.0f;
        if (!worldToScreen(p, x, y)) return;
        const bool over = std::abs(io.MousePos.x - x) < 8.0f && std::abs(io.MousePos.y - y) < 8.0f;
        const bool active = collider_handle_drag_ == id;
        hovered_any = hovered_any || over || active;
        draw->AddCircleFilled(ImVec2(x, y), 6.0f, active || over ? IM_COL32(255, 255, 255, 255) : color);
        draw->AddCircle(ImVec2(x, y), 6.0f, IM_COL32(0, 0, 0, 200), 0, 1.5f);
        if (over && view_hovered_ && collider_handle_drag_ == 0 && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !io.KeyAlt) {
            collider_handle_drag_ = id;
            collider_drag_anchor_ = p;  // el plano de arrastre pasa por aqui
        }
    };
    handle(anchor, 20, IM_COL32(110, 220, 255, 255));
    if (has_connected) handle(connected, 21, IM_COL32(255, 190, 70, 255));

    if (collider_handle_drag_ == 20 || collider_handle_drag_ == 21) {
        Vec3 origin{};
        Vec3 direction{};
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left) && mouseRay(io.MousePos.x, io.MousePos.y, origin, direction)) {
            // Plano perpendicular a la vista por el punto donde empezo el arrastre.
            const Mat4 view = scene_.camera().view();
            const Vec3 forward = safeNormalize(Vec3{-view.m[0][2], -view.m[1][2], -view.m[2][2]}, Vec3{0, 0, -1});
            const float denom = core::dot(direction, forward);
            if (std::abs(denom) > 1e-5f) {
                const float t = core::dot(collider_drag_anchor_ - origin, forward) / denom;
                if (t > 0.0f) {
                    const Vec3 point = origin + direction * t;
                    collider_drag_anchor_ = point;
                    if (collider_handle_drag_ == 20) {
                        joint->anchor = ecs::transformPoint(core::inverse(m), point);
                    } else {
                        joint->connected_anchor = other.valid() ? ecs::transformPoint(core::inverse(other.worldMatrix()), point) : point;
                    }
                    dirty_ = true;
                }
            }
        } else {
            collider_handle_drag_ = 0;
            commit();  // un paso de deshacer por arrastre
        }
    }
    draw->PopClipRect();
    return hovered_any;
}

// Asas para editar la forma del collider seleccionado (caja: sus 6 caras;
// esfera: radio; capsula: radio y altura). true si el raton esta sobre un asa.
bool EditorApp::drawColliderHandles() {
    ecs::Entity e = world_.find(active_);
    if (!edit_collider_ || !e.valid() || flying_) {
        if (collider_handle_drag_ < 20) collider_handle_drag_ = 0;  // 20/21: asas de las juntas
        return false;
    }
    physics::BoxCollider* box = e.tryGet<physics::BoxCollider>();
    physics::SphereCollider* sphere = e.tryGet<physics::SphereCollider>();
    physics::CapsuleCollider* capsule = e.tryGet<physics::CapsuleCollider>();
    if (box == nullptr && sphere == nullptr && capsule == nullptr) {
        if (collider_handle_drag_ < 20) collider_handle_drag_ = 0;  // 20/21: asas de las juntas
        return false;
    }
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->PushClipRect(ImVec2(view_x_, view_y_), ImVec2(view_x_ + view_w_, view_y_ + view_h_), true);
    ImGuiIO& io = ImGui::GetIO();
    bool hovered_any = false;
    const auto handle = [&](const Vec3& p, int id) {
        float x = 0.0f, y = 0.0f;
        if (!worldToScreen(p, x, y)) return;
        const bool over = std::abs(io.MousePos.x - x) < 7.0f && std::abs(io.MousePos.y - y) < 7.0f;
        const bool active = collider_handle_drag_ == id;
        hovered_any = hovered_any || over || active;
        draw->AddRectFilled(ImVec2(x - 4.5f, y - 4.5f), ImVec2(x + 4.5f, y + 4.5f),
                            active || over ? IM_COL32(255, 255, 255, 255) : IM_COL32(145, 244, 139, 255));
        draw->AddRect(ImVec2(x - 4.5f, y - 4.5f), ImVec2(x + 4.5f, y + 4.5f), IM_COL32(0, 0, 0, 200));
        if (over && view_hovered_ && collider_handle_drag_ == 0 && ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
            !io.KeyAlt) {
            collider_handle_drag_ = id;
        }
    };

    const Mat4& m = e.worldMatrix();
    const Frame f = frameOf(m);
    // Caja: el centro de cada cara (1..6 = +X -X +Y -Y +Z -Z).
    if (box != nullptr) {
        const Vec3 c = ecs::transformPoint(m, box->center);
        for (int id = 1; id <= 6; ++id) {
            const int axis = (id - 1) / 2;
            const float sign = (id - 1) % 2 == 0 ? 1.0f : -1.0f;
            const float half = std::abs((&box->size.x)[axis]) * 0.5f * (&f.scale.x)[axis];
            const Vec3 face = c + f.axes[axis] * (sign * half);
            if (collider_handle_drag_ == 0 && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                collider_drag_anchor_ = c - f.axes[axis] * (sign * half);  // la cara de enfrente queda fija
            }
            handle(face, id);
        }
    } else if (sphere != nullptr) {
        const Vec3 c = ecs::transformPoint(m, sphere->center);
        const float r = sphere->radius * std::max({f.scale.x, f.scale.y, f.scale.z});
        const Mat4 view = scene_.camera().view();
        const Vec3 cam_right = core::normalize(Vec3{view.m[0][0], view.m[1][0], view.m[2][0]});
        const Vec3 cam_up = core::normalize(Vec3{view.m[0][1], view.m[1][1], view.m[2][1]});
        for (const Vec3& d : {cam_right, cam_right * -1.0f, cam_up, cam_up * -1.0f}) handle(c + d * r, 7);
    } else if (capsule != nullptr) {
        const int a = static_cast<int>(capsule->axis);
        const Vec3 c = ecs::transformPoint(m, capsule->center);
        const float s_axis = (&f.scale.x)[a];
        const float s_radius = std::max((&f.scale.x)[(a + 1) % 3], (&f.scale.x)[(a + 2) % 3]);
        const float half_total = std::max(capsule->height * 0.5f * s_axis, capsule->radius * s_radius);
        handle(c + f.axes[(a + 1) % 3] * (capsule->radius * s_radius), 7);
        handle(c - f.axes[(a + 1) % 3] * (capsule->radius * s_radius), 7);
        handle(c + f.axes[a] * half_total, 8);
        handle(c - f.axes[a] * half_total, 9);
    }

    // Arrastre (20/21 son las asas de las juntas: las mueve drawJointHandles).
    if (collider_handle_drag_ != 0 && collider_handle_drag_ < 20) {
        Vec3 origin{};
        Vec3 direction{};
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left) && mouseRay(io.MousePos.x, io.MousePos.y, origin, direction)) {
            const int id = collider_handle_drag_;
            if (box != nullptr && id >= 1 && id <= 6) {
                const int axis = (id - 1) / 2;
                const float sign = (id - 1) % 2 == 0 ? 1.0f : -1.0f;
                const Vec3 dir = f.axes[axis] * sign;
                const float scale = std::max((&f.scale.x)[axis], 1e-5f);
                const float world_size = std::max(closestOnLine(collider_drag_anchor_, dir, origin, direction), 0.01f);
                (&box->size.x)[axis] = world_size / scale;
                // El centro nuevo (en el espacio local de la entidad).
                const Vec3 center_world = collider_drag_anchor_ + dir * (world_size * 0.5f);
                box->center = ecs::transformPoint(core::inverse(m), center_world);
            } else if (id == 7 && sphere != nullptr) {
                const Vec3 c = ecs::transformPoint(m, sphere->center);
                const float t = core::dot(c - origin, direction) / std::max(core::dot(direction, direction), 1e-8f);
                const float scale = std::max({f.scale.x, f.scale.y, f.scale.z, 1e-5f});
                sphere->radius = std::max(core::length(origin + direction * t - c) / scale, 0.005f);
            } else if (capsule != nullptr) {
                const int a = static_cast<int>(capsule->axis);
                const Vec3 c = ecs::transformPoint(m, capsule->center);
                if (id == 7) {
                    const float s_radius =
                        std::max({(&f.scale.x)[(a + 1) % 3], (&f.scale.x)[(a + 2) % 3], 1e-5f});
                    capsule->radius =
                        std::max(std::abs(closestOnLine(c, f.axes[(a + 1) % 3], origin, direction)) / s_radius, 0.005f);
                } else {
                    const float s_axis = std::max((&f.scale.x)[a], 1e-5f);
                    const float half = std::abs(closestOnLine(c, f.axes[a], origin, direction));
                    capsule->height = std::max(2.0f * half / s_axis, capsule->radius * 2.0f);
                }
            }
            dirty_ = true;
        } else {
            collider_handle_drag_ = 0;
            commit();  // un paso de deshacer por arrastre
        }
    }
    draw->PopClipRect();
    return hovered_any;
}

}  // namespace cramion::editor
