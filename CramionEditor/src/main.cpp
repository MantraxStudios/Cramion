// -----------------------------------------------------------------------------
// CramionEditor: editor de escenas al estilo de Unity sobre CramionCore (ECS,
// assets, proyectos) y CramionFX, con la interfaz en Dear ImGui (docking).
//
//   CramionEditor.exe                    Hub de proyectos (crear, abrir, recientes)
//   CramionEditor.exe <proyecto.crproj>  abre ese proyecto directamente
//     --ui-mode blender|unreal|unity     como se ven las ventanas (solo esta vez)
//     --scene <uuid>                     otra escena en vez de la inicial
//     --camera x,y,z,yaw,pitch           y la vista de esa escena ahi
//     --wait-pid <pid>                   espera a que se cierre otro editor
// -----------------------------------------------------------------------------

#include <CramionCore/profiling/Profiler.h>
#include "EditorApp.h"
#include "EditorBackground.h"
#include "EditorLog.h"
#include "ImGuiLayer.h"
#include "LoadingScreen.h"
#include "SystemUtil.h"
#include "Theme.h"

#include <CramionDM/CramionDM.h>
#include <CramionFX/CramionFX.h>

#if defined(_WIN32)
#include <imgui_impl_win32.h>
#endif

#include <chrono>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <iostream>
#include <string_view>
#include <thread>

#if defined(_WIN32)
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hwnd, UINT msg, WPARAM wparam,
                                                             LPARAM lparam);
#endif

namespace {

// En segundo plano (otra aplicacion delante, minimizado o tapado) el editor
// baja el ritmo y deja de dibujar la escena segun Editar > Segundo plano
// (EditorBackground.h: Ahorro a 10 fps y la escena cada 2 s por defecto).
// Una IA por MCP en los ultimos kMcpActiveSeconds cuenta como uso: sus
// capturas necesitan frames de la escena.
constexpr float kMcpActiveSeconds = 10.0f;

}  // namespace

int main(int argc, char** argv) {
    using namespace cramion;
    editor::EditorLog::instance().install();
    editor::installCrashHandler("CramionEditor");
    // Archivos que sustituyo la ultima actualizacion y seguian en uso.
    update::cleanupOldFiles();
    int exit_code = EXIT_SUCCESS;  // --run-tests: 0 = todas las pruebas bien
    // El valor de una opcion ("--scene x" -> "x"), o nullptr.
    const auto option = [argc, argv](std::string_view name) -> const char* {
        for (int i = 1; i + 1 < argc; ++i) {
            if (name == argv[i]) return argv[i + 1];
        }
        return nullptr;
    };

    try {
#if defined(_WIN32)
        // Nitidez en pantallas con escalado (antes de crear la ventana).
        ImGui_ImplWin32_EnableDpiAwareness();
#endif

        dm::Window window;
        // Maximizada desde el principio (Hub y editor).
        if (!window.create({.title = L"Cramion Editor", .width = 1600, .height = 900, .maximized = true, .custom_title_bar = true})) {
            std::cerr << "No se pudo crear la ventana.\n";
            return EXIT_FAILURE;
        }
        dm::Input input;

        // La escena de CramionFX solo la usa el renderizador: la rellena
        // RenderSync con el mundo (ECS) del proyecto.
        scene::Scene scene;
        scene.initialize();
        scene.camera().setAspectRatio(static_cast<float>(window.width()) /
                                      static_cast<float>(window.height()));

        gfx::VulkanRenderer renderer;
        const gfx::EngineInfo engine_info{
            .app_name = "Cramion Editor",
            .engine_name = "Cramion Engine",
#if defined(NDEBUG)
            .enable_validation = false,
#else
            .enable_validation = true,
#endif
            // Editar > Play en realidad virtual (con casco conectado).
            .enable_xr = editor::xrPlayPreference(),
            .xr_runtime = editor::xrRuntimePreference(),  // Editar > Runtime de OpenXR
            .xr_session = false,  // el casco solo se toma al dar Play on VR
        };
        {
            // Logo y % de shaders compilados mientras arranca Vulkan.
            editor::LoadingScreen loading(window.handle(), editor::sys::executableDir() / "editor_icons" / "logo.png");
            // Reabierto por el propio editor (cambio de modo): el de antes
            // termina de cerrarse y suelta la GPU, sus archivos y su puerto.
            if (const char* previous = option("--wait-pid")) {
                const unsigned long pid = std::strtoul(previous, nullptr, 10);
                for (int i = 0; i < 1200 && editor::sys::processAlive(pid); ++i) {
                    loading.show(0.0f, "Cerrando el editor anterior...");
                    std::this_thread::sleep_for(std::chrono::milliseconds(50));
                }
            }
            renderer.setLoadingCallback([&](float fraction, const char* what) { loading.show(fraction, what); });
            renderer.initialize(engine_info, editor::renderWindow(window.handle()), window.width(), window.height());
        }

        // Blender, Unreal o Unity: antes de crear la interfaz (EditorUiModes.cpp).
        editor::theme::setMode(editor::startUiMode(option("--ui-mode")));
        editor::ImGuiLayer imgui;
        imgui.initialize(window.handle(), renderer);
#if !defined(_WIN32)
        imgui.setWindow(&window);  // portapapeles, cursor y tamano (sin backend de plataforma)
#endif
        editor::EditorApp app(window, renderer, scene, imgui);
        // Barra de titulo propia: el editor dice que parte de su barra arrastra.
        window.setCaptionHitTest([&app](int x, int y) { return app.isCaptionDragArea(x, y); });
        app.setInput(&input);  // la entrada del juego (scripts) en Play

        if (argc >= 5 && std::string_view(argv[1]) == "--selftest") {
            app.startSelfTest(argv[2], argv[3], argv[4], argc >= 6 ? std::filesystem::path(argv[5]) : std::filesystem::path{});
        } else if (argc >= 3 && std::string_view(argv[1]) == "--run-tests") {
            // CramionEditor.exe --run-tests <proyecto> [--junit resultados.xml]
            std::filesystem::path junit;
            for (int i = 3; i + 1 < argc; ++i) {
                if (std::string_view(argv[i]) == "--junit") junit = std::filesystem::path(argv[i + 1]);
            }
            app.startTestRunFromCli(std::filesystem::path(argv[2]), junit);
        } else if (argc >= 2) {
            // CramionEditor.exe [proyecto] [--play-vr] (boton Play on VR: reabierto con el casco)
            app.startAt(option("--scene"), option("--camera"));
            for (int i = 1; i < argc; ++i) {
                const std::string_view argument(argv[i]);
                if (argument == "--play-vr") {
                    app.requestVrPlayOnStart();
                } else if (argument == "--ui-mode" || argument == "--scene" || argument == "--camera" ||
                           argument == "--wait-pid") {
                    ++i;  // con su valor: ya leidas
                } else {
                    app.openProject(std::filesystem::path(argv[i]));
                }
            }
        }

        // Win32 -> ImGui primero; los eventos van a la entrada de la camara,
        // al tamano del render y al editor (archivos soltados, cerrar).
        // El actualizador (CramionUpdater.exe) pide guardar todo y cerrar.
#if defined(_WIN32)
        const UINT prepare_update = RegisterWindowMessageW(update::kPrepareMessage);
        window.setMessageHook([&app, prepare_update](HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
            if (msg == prepare_update) {
                app.requestUpdateShutdown();
                return true;
            }
            return ImGui_ImplWin32_WndProcHandler(hwnd, msg, wparam, lparam) != 0;
        });
#endif
        window.setEventCallback([&](dm::Event& e) {
#if !defined(_WIN32)
            imgui.onEvent(e);  // Linux: los eventos de X11 -> ImGui primero
#endif
            input.onEvent(e);
            app.onRawInputEvent(e);
            switch (e.type) {
                case dm::EventType::WindowResize:
                    renderer.onResize(e.width, e.height);
                    if (e.height > 0) {
                        scene.camera().setAspectRatio(static_cast<float>(e.width) /
                                                      static_cast<float>(e.height));
                    }
                    break;
                case dm::EventType::WindowMinimized:
                    renderer.onResize(0, 0);
                    break;
                case dm::EventType::WindowRestored:
                    renderer.onResize(window.width(), window.height());
                    break;
                case dm::EventType::WindowClose:
                    // La ventana no se destruye aqui: el editor pregunta si
                    // hay cambios sin guardar y decide.
                    app.requestQuit();
                    break;
                case dm::EventType::FileDropped: {
                    std::vector<std::filesystem::path> files;
                    for (const std::wstring& path : e.paths) files.emplace_back(path);
                    app.onFilesDropped(files, e.mouseX, e.mouseY);
                    break;
                }
                default:
                    break;
            }
        });

        const dm::Input idle_input;  // lo que recibe la camara si no se vuela
        core::Clock clock;
        using FrameClock = std::chrono::steady_clock;
        const auto msSince = [](FrameClock::time_point t) {
            return std::chrono::duration<float, std::milli>(FrameClock::now() - t).count();
        };
        cramion::prof::setLog([](const std::string& line) { std::cout << line << std::endl; });
        auto last_render = FrameClock::now();
        // Presupuesto adaptativo en reposo: con el editor frenado en segundo plano la GPU baja de reloj y cada
        // pasada parece tres veces mas cara, asi que lo bajaba todo y al volver se veia unos segundos en baja.
        FrameClock::time_point last_throttled{};
        bool budget_resting = false;
        bool budget_cinema = false;
        while (!app.quitRequested()) {
            const auto frame_start = FrameClock::now();
            // Una vez por frame: primer plano, detras u oculta, y que hacer.
            // Cargando un proyecto o una escena no se limita (sus tandas van
            // por frame: a 10 fps tardaria seis veces mas).
            const editor::BackgroundDecision background = editor::decideBackground(
                editor::windowPresence(window.handle()),
                app.backgroundThrottleAllowed() && !app.projectLoading() && !app.sceneLoading(),
                app.secondsSinceMcp() <= kMcpActiveSeconds, msSince(last_render));
            if (background.throttle) last_throttled = FrameClock::now();
            // Un segundo mas despues de volver: las medidas llegan con retraso y la GPU tarda en subir de reloj.
            const bool resting = msSince(last_throttled) < 1000.0f;
            if (resting != budget_resting || app.cinemaActive() != budget_cinema) {
                budget_resting = resting;
                budget_cinema = app.cinemaActive();
                renderer.setBudgetSuspended(budget_resting || budget_cinema);
            }
            cramion::prof::beginFrame();
            // En modo cine (grabar por MCP) el tiempo avanza a pasos fijos.
            const float delta_seconds = app.cinemaDelta(clock.tick());
            renderer.setFrameDeltaOverride(app.cinemaActive() ? delta_seconds : -1.0f);
            app.applyWindowRequests();  // modo cine: tamano de la ventana, fuera del frame
            window.pumpEvents();
            app.beginXrFrame(input);  // en Play con casco: poses y botones de los mandos

            // Si la ventana cambio de tamano, las imagenes nuevas se crean
            // ANTES de construir la interfaz (la vista apunta a la del render).
            renderer.applyPendingResize();
            const float window_ms = msSince(frame_start);
            cramion::prof::begin("Editor e interfaz (incluye la logica en Play)");

            auto t = FrameClock::now();
            imgui.beginFrame();
            float imgui_ms = msSince(t);
            app.drawUi(delta_seconds);
            t = FrameClock::now();
            imgui.endFrame();
            imgui_ms += msSince(t);
            cramion::prof::end();

            t = FrameClock::now();
            scene.update(app.sceneWantsInput() ? input : idle_input, delta_seconds);
            const float scene_ms = msSince(t);
            const auto render_start = std::chrono::steady_clock::now();
            const bool skip_render = !background.draw_scene && !app.xrFrameOpen();
            if (!skip_render) {
                last_render = FrameClock::now();
                // Escena y Juego visibles a la vez: las dos se dibujan cada frame
                // (la otra primero, sin presentar), tambien en Play.
                if (app.wantsSecondaryView()) {
                    CR_PROFILE_SCOPE("Vista secundaria");
                    app.syncWorld(delta_seconds, /*secondary=*/true);
                    renderer.drawFrame(scene, /*present=*/false);
                    app.afterRender();
                }
                {
                    CR_PROFILE_SCOPE("Sincronizar mundo");
                    app.syncWorld(delta_seconds);
                }
                app.renderXrEyes();
                {
                    CR_PROFILE_SCOPE("Render (CPU)");
                    renderer.drawFrame(scene);
                }
                app.endXrFrame();
                app.afterRender();
            }  // !skip_render
            app.setRenderCpuTime(std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() -
                                                                            render_start)
                                     .count());
            input.newFrame();
            app.endInputFrame();
            app.reportFrame(msSince(frame_start), window_ms, imgui_ms, scene_ms);
            cramion::prof::endFrame();

            // Limite en segundo plano. No con el casco (al ponertelo la ventana
            // pierde el foco y el casco necesita su ritmo), en modo cine (MCP)
            // ni en pruebas automaticas. Con temporizador de alta resolucion:
            // Sleep redondeaba a ~15 ms y los 10 fps salian a 5-8.
            if (background.throttle) {
                editor::waitUntil(frame_start + std::chrono::duration_cast<FrameClock::duration>(
                                                    std::chrono::duration<float, std::milli>(background.frame_ms)));
            }
        }

        editor::uiModeStarted();  // cerrado a mano: no es un arranque fallido
        exit_code = app.exitCode();
        app.shutdownXr();  // suelta el casco (y espera si se estaba buscando)
        renderer.waitIdle();
        imgui.shutdown();
        renderer.shutdown();
        window.destroy();
    } catch (const std::exception& error) {
        std::cerr << "Error fatal: " << error.what() << "\n";
        // GPU perdida: VulkanRenderer::drawFrame ya escribio el informe (marcas
        // y VK_EXT_device_fault) y llamo a VulkanDevice::setDeviceLostHandler
        // (autoguardado). Aqui solo se dice donde quedo.
        if (cramion::gfx::VulkanDevice::deviceLostOccurred()) {
            const auto report = cramion::gfx::VulkanDevice::deviceLostReport();
            std::cerr << "La GPU dejo de responder (" << report.where << ")."
                      << (report.file.empty() ? std::string{} : " Informe: " + report.file.string()) << "\n";
        }
        editor::EditorLog::instance().uninstall();
        return EXIT_FAILURE;
    }

    editor::EditorLog::instance().uninstall();
    return exit_code;
}
