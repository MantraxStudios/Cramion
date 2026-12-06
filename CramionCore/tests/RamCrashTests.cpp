// Pruebas de la RAM de los modelos y del envio de informes de cierre (consola,
// sin GPU ni red):
//
//   - AssetManager: lo que ocupa cada modelo, presupuesto con expulsion LRU
//     (solo lo que nadie mas usa; lo recien usado se respeta), trim por nivel
//     y que lo soltado se vuelve a leer al pedirlo.
//   - MemoryPressure: avisos del sistema (el mayor gana, una vez), niveles de
//     onTrimMemory -> que se suelta, presupuesto por gama, CVars y
//     tickAssetRam (presupuesto y aviso pendiente).
//   - CrashUpload: el JSON (UTF-8 valido, recortado), direcciones permitidas,
//     la cola (sin repetidos, como mucho 8) y el envio con un "servidor" falso
//     (lo enviado sale de la cola, lo que falla se reintenta y se abandona al
//     tercer intento). Nada sale a la red.
//   - (2.8.x) Clientes de RAM (addRamClient): cuentan en la cifra y en el
//     presupuesto, sueltan antes que el AssetManager (presupuesto y aviso);
//     enforceRamBudget con lo de fuera; audio decodificado que se suelta
//     (AudioSystem sin altavoces); RenderSync vacio; permiso del jugador para
//     enviar informes (archivo, "nunca" vacia la cola, la API del jugador).
//   - (RM2) La cifra de la escena con variantes (geometria compartida una
//     vez); texturas de los modelos sin instancias soltadas con un aviso
//     (RenderSync::releaseIdleTextures, renderizador sin inicializar); el
//     permiso en memoria (se lee al arrancar).
//   - (Revision RM2) RenderSync::sync de verdad sin GPU: un modelo sin
//     instancias deja de guardarse (releaseUnusedModels), el AssetManager lo
//     suelta y al volver a dibujarse sale de la escena sin leerlo; lo que
//     suelta un cliente en la pasada del presupuesto ya no cuenta (el
//     AssetManager no suelta de mas).

#include <CramionCore/asset/AssetManager.h>
#include <CramionCore/asset/AssetTypes.h>
#include <CramionCore/audio/Audio.h>
#include <CramionCore/cvar/CVar.h>
#include <CramionCore/ecs/RenderSync.h>
#include <CramionCore/ecs/World.h>
#include <CramionFX/scene/Scene.h>
#include <CramionFX/vk/VulkanRenderer.h>
#include <CramionCore/platform/CrashUpload.h>
#include <CramionCore/platform/MemoryPressure.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace {

int g_failures = 0;

void check(bool ok, const std::string& what) {
    std::cout << (ok ? "  OK    " : "  FALLO ") << what << "\n";
    if (!ok) ++g_failures;
}

using namespace cramion;

void writeFile(const std::filesystem::path& file, const std::string& text) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out << text;
}

// Un WAV PCM de 16 bits mono de `frames` muestras (un tono).
void writeWav(const std::filesystem::path& file, std::uint32_t frames) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    const auto u32 = [&](std::uint32_t v) { out.write(reinterpret_cast<const char*>(&v), 4); };
    const auto u16 = [&](std::uint16_t v) { out.write(reinterpret_cast<const char*>(&v), 2); };
    out.write("RIFF", 4);
    u32(36 + frames * 2);
    out.write("WAVEfmt ", 8);
    u32(16);
    u16(1);
    u16(1);
    u32(44100);
    u32(44100 * 2);
    u16(2);
    u16(16);
    out.write("data", 4);
    u32(frames * 2);
    for (std::uint32_t i = 0; i < frames; ++i) u16(static_cast<std::uint16_t>((i % 100) * 300));
}

}  // namespace

int main() {
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "cramion_ram_crash_tests";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "Assets");

    std::cout << "RAM de los modelos (AssetManager)\n";
    {
        assets::AssetDatabase database;
        database.open(root / "Assets");
        assets::AssetManager manager(database);
        const Uuid ids[] = {assets::builtin::kCube, assets::builtin::kSphere, assets::builtin::kPlane,
                            assets::builtin::kCylinder, assets::builtin::kCapsule};
        std::shared_ptr<const assets::ModelAsset> held;
        for (const Uuid& id : ids) {
            auto model = manager.loadModel(id);
            if (id == assets::builtin::kSphere) held = model;  // la usa "alguien" (como RenderSync)
        }
        assets::AssetRamStats stats = manager.ramStats();
        check(stats.models == 5 && stats.bytes > 0, "5 modelos en memoria (" + std::to_string(stats.bytes) + " bytes)");
        check(stats.evictable == 4, "4 se pueden soltar (la esfera la usa alguien)");
        check(stats.budget == 0 && manager.enforceRamBudget() == 0, "sin presupuesto no se suelta nada (como antes)");

        // Presupuesto minimo: se suelta todo lo que se puede, pero lo usado
        // hace menos de 2 s se respeta.
        manager.setRamBudget(1);
        check(manager.enforceRamBudget() == 0 && manager.ramStats().models == 5, "lo recien usado se respeta");
        // Sin respetar lo reciente: todo lo libre.
        check(manager.enforceRamBudget(0) > 0, "por encima del presupuesto se suelta");
        stats = manager.ramStats();
        check(stats.models == 1 && manager.isLoaded(assets::builtin::kSphere), "solo queda la esfera (en uso)");
        check(stats.evicted == 4 && stats.evicted_bytes > 0, "cuenta lo soltado");
        check(manager.loadModel(assets::builtin::kCube) != nullptr && manager.isLoaded(assets::builtin::kCube),
              "lo soltado se vuelve a leer al pedirlo");

        // LRU: con presupuesto para uno, se va el usado hace mas tiempo.
        manager.setRamBudget(0);
        manager.loadModel(assets::builtin::kPlane);
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        manager.loadModel(assets::builtin::kCube);  // el mas reciente
        held.reset();
        const std::uint64_t cube = assets::AssetManager::modelBytes(*manager.loadModel(assets::builtin::kCube));
        const std::uint64_t sphere = assets::AssetManager::modelBytes(*manager.loadModel(assets::builtin::kSphere));
        manager.setRamBudget(cube + sphere);
        manager.enforceRamBudget(0);
        check(!manager.isLoaded(assets::builtin::kPlane) && manager.isLoaded(assets::builtin::kCube),
              "LRU: se va el plano (usado hace mas), queda el cubo");

        // trim: moderado respeta lo usado hace poco; bajo suelta todo lo libre.
        manager.setRamBudget(0);
        manager.loadModel(assets::builtin::kCylinder);
        check(manager.trim(assets::TrimLevel::Moderate, 60000) == 0 && manager.ramStats().models >= 2,
              "trim moderado: lo usado en el ultimo minuto se queda");
        check(manager.trim(assets::TrimLevel::Low) > 0 && manager.ramStats().models == 0, "trim bajo: todo lo libre fuera");
        check(manager.ramStats().trims == 2, "cuenta los avisos atendidos");
    }

    std::cout << "Avisos de memoria (MemoryPressure)\n";
    {
        check(memory::takePendingTrim() == 0, "sin avisos al empezar");
        memory::notifyTrimMemory(memory::kTrimRunningModerate);
        memory::notifyTrimMemory(memory::kTrimRunningCritical);
        memory::notifyTrimMemory(memory::kTrimUiHidden);
        check(memory::takePendingTrim() == memory::kTrimUiHidden, "gana el mayor nivel pendiente");
        check(memory::takePendingTrim() == 0, "se recoge una vez");
        memory::notifyLowMemory();
        check(memory::takePendingTrim() == memory::kLowMemory, "onLowMemory");
        check(memory::trimLevelFor(memory::kTrimRunningModerate) == assets::TrimLevel::Moderate &&
                  memory::trimLevelFor(memory::kTrimUiHidden) == assets::TrimLevel::Moderate &&
                  memory::trimLevelFor(memory::kTrimRunningLow) == assets::TrimLevel::Low &&
                  memory::trimLevelFor(memory::kTrimBackground) == assets::TrimLevel::Low &&
                  memory::trimLevelFor(memory::kTrimRunningCritical) == assets::TrimLevel::Critical &&
                  memory::trimLevelFor(memory::kTrimComplete) == assets::TrimLevel::Critical &&
                  memory::trimLevelFor(memory::kLowMemory) == assets::TrimLevel::Critical && !memory::trimLevelFor(0),
              "niveles de onTrimMemory -> que se suelta");
        constexpr std::uint64_t kGb = 1ull << 30;
        check(memory::autoAssetRamBudget(2 * kGb) == 256ull << 20 && memory::autoAssetRamBudget(4 * kGb) == 384ull << 20 &&
                  memory::autoAssetRamBudget(6 * kGb) == 512ull << 20 && memory::autoAssetRamBudget(8 * kGb) == 768ull << 20 &&
                  memory::autoAssetRamBudget(16 * kGb) == 1024ull << 20 && memory::autoAssetRamBudget(0) == 384ull << 20,
              "presupuesto por gama (2/4/6/8/16 GB)");
        check(memory::physicalMemoryBytes() > 0 && memory::processResidentBytes() > 0, "RAM del aparato y del proceso");
        check(memory::configuredAssetRamBudget() == 0, "por defecto: sin presupuesto");

        assets::AssetDatabase database;
        database.open(root / "Assets");
        assets::AssetManager manager(database);
        manager.loadModel(assets::builtin::kCube);
        manager.loadModel(assets::builtin::kSphere);
        memory::tickAssetRam(manager, true);
        check(memory::lastAssetRamStats().models == 2 && manager.ramBudget() == 0, "tick sin presupuesto: nada se suelta");
        check(cvar::Registry::instance().set("memory.AssetRamBudgetMB", "64") && memory::configuredAssetRamBudget() == 64ull << 20,
              "memory.AssetRamBudgetMB = 64");
        memory::tickAssetRam(manager, true);
        check(manager.ramBudget() == 64ull << 20 && memory::lastAssetRamStats().models == 2,
              "tick con 64 MB: cabe todo");
        cvar::Registry::instance().set("memory.AssetRamBudgetAuto", "1");
        check(memory::configuredAssetRamBudget() == memory::autoAssetRamBudget(memory::physicalMemoryBytes()),
              "memory.AssetRamBudgetAuto manda");
        cvar::Registry::instance().set("memory.AssetRamBudgetAuto", "0");
        cvar::Registry::instance().set("memory.AssetRamBudgetMB", "0");
        memory::notifyTrimMemory(memory::kTrimRunningLow);
        const std::uint64_t freed = memory::tickAssetRam(manager);
        check(freed > 0 && manager.ramStats().models == 0, "aviso pendiente: el tick suelta lo libre");
        cvar::Registry::instance().set("memory.TrimOnPressure", "0");
        manager.loadModel(assets::builtin::kCube);
        memory::notifyTrimMemory(memory::kTrimComplete);
        check(memory::tickAssetRam(manager) == 0 && manager.isLoaded(assets::builtin::kCube),
              "memory.TrimOnPressure = 0: el aviso no suelta nada");
        cvar::Registry::instance().set("memory.TrimOnPressure", "1");
    }

    std::cout << "Informes de cierre (CrashUpload, sin red)\n";
    {
        const std::filesystem::path crashes = root / "Crashes";
        std::filesystem::create_directories(crashes);
        crash::UploadConfig config;
        config.app = "MiJuego";
        config.version = "1.2.3";
        config.max_bytes = 64;
        // Texto con un byte suelto que no es UTF-8.
        const std::string text = std::string("Motivo: acceso no valido ") + char(0xE9) + " fin";
        const nlohmann::json body = nlohmann::json::parse(crash::buildUploadBody(config, text, "MiJuego_1.txt"));
        check(body["format"] == "cramion-crash-1" && body["app"] == "MiJuego" && body["version"] == "1.2.3" &&
                  body["platform"] == crash::platformName() && body["report_name"] == "MiJuego_1.txt",
              "JSON con formato, juego, version, plataforma y nombre");
        check(body["report"].get<std::string>().find('?') != std::string::npos, "UTF-8 no valido -> '?'");
        const std::string long_text(500, 'x');
        check(nlohmann::json::parse(crash::buildUploadBody(config, long_text + "FINAL", "a"))["report"].get<std::string>().size() == 64,
              "recortado a max_bytes (lo ultimo)");
        // Sin datos de la persona: su carpeta y su nombre en las rutas.
        check(crash::anonymizeReport("Abriendo C:\\Users\\Juan\\AppData\\x.log y c:/users/juan/Docs/y.png en "
                                     "D:\\Juegos\\Juan\\z",
                                     "C:\\Users\\Juan", "Juan") ==
                  "Abriendo ~\\AppData\\x.log y ~/Docs/y.png en D:\\Juegos\\<usuario>\\z",
              "la carpeta del usuario pasa a ~ y su nombre a <usuario>");
        check(crash::anonymizeReport("Motivo: SIGSEGV en /data/app/libmain.so", "", "") ==
                  "Motivo: SIGSEGV en /data/app/libmain.so",
              "sin carpeta ni nombre: igual");
        // Lo de verdad: la carpeta de este usuario (USERPROFILE / HOME), si es
        // ASCII (_dupenv_s la da en la pagina de codigos; el envio, en UTF-8).
        std::string home;
#if defined(_WIN32)
        char* home_value = nullptr;
        std::size_t home_size = 0;
        if (_dupenv_s(&home_value, &home_size, "USERPROFILE") == 0 && home_value != nullptr) home = home_value;
        std::free(home_value);
#else
        if (const char* home_value = std::getenv("HOME")) home = home_value;
#endif
        const bool ascii_home = std::all_of(home.begin(), home.end(), [](unsigned char c) { return c < 0x80; });
        if (home.size() >= 4 && ascii_home) {
            crash::UploadConfig wide = config;
            wide.max_bytes = 4096;
            const std::string sent = nlohmann::json::parse(
                crash::buildUploadBody(wide, "registro en " + home + "/Cramion/x.txt", "a"))["report"];
            check(sent.find(home) == std::string::npos && sent.find("~/Cramion/x.txt") != std::string::npos,
                  "el envio no lleva la carpeta del usuario (" + sent + ")");
        }

        const std::filesystem::path report1 = crashes / "MiJuego_1.txt";
        const std::filesystem::path report2 = crashes / "MiJuego_2.txt";
        writeFile(report1, "informe uno");
        writeFile(report2, "informe dos");
        net::HttpRequest request;
        std::string error;
        check(!crash::buildUploadRequest(config, report1, request, &error), "sin direccion: no hay peticion");
        config.url = "http://example.com/crash";
        check(!crash::buildUploadRequest(config, report1, request, &error), "http:// a otro equipo: no (" + error + ")");
        config.url = "https://example.com/crash";
        check(crash::buildUploadRequest(config, report1, request, &error) && request.method == "POST" &&
                  request.body.find("informe uno") != std::string::npos,
              "https: POST con el informe (sin enviarla)");

        crash::queueReport(crashes, "MiJuego", report1);
        crash::queueReport(crashes, "MiJuego", report1);
        crash::queueReport(crashes, "MiJuego", report2);
        check(crash::queuedReports(crashes, "MiJuego").size() == 2, "cola sin repetidos");

        // "Servidor" falso: el primero responde 200, el segundo falla siempre.
        int calls = 0;
        const crash::Sender fake = [&](const net::HttpRequest& r) {
            ++calls;
            net::HttpResponse response;
            if (r.body.find("informe uno") != std::string::npos) {
                response.ok = true;
                response.status = 200;
            } else {
                response.status = 503;
            }
            return response;
        };
        check(crash::uploadQueued(config, crashes, "MiJuego", fake) == 1 && calls == 2, "envia la cola: uno llega");
        check(crash::queuedReports(crashes, "MiJuego").size() == 1, "lo enviado sale de la cola");
        crash::uploadQueued(config, crashes, "MiJuego", fake);
        check(crash::queuedReports(crashes, "MiJuego").size() == 1, "lo que falla se reintenta");
        crash::uploadQueued(config, crashes, "MiJuego", fake);
        check(crash::queuedReports(crashes, "MiJuego").empty(), "al tercer fallo se abandona");
        crash::UploadConfig off = config;
        off.url.clear();
        crash::queueReport(crashes, "MiJuego", report1);
        calls = 0;
        check(crash::uploadQueued(off, crashes, "MiJuego", fake) == 0 && calls == 0, "sin direccion no se envia nada");
        for (int i = 0; i < 12; ++i) {
            const std::filesystem::path r = crashes / ("MiJuego_x" + std::to_string(i) + ".txt");
            writeFile(r, "x");
            crash::queueReport(crashes, "MiJuego", r);
        }
        check(crash::queuedReports(crashes, "MiJuego").size() == 8, "como mucho 8 en la cola");
        check(crash::editorReportUrl().empty(), "crash.ReportUrl vacia por defecto");
    }

    std::cout << "Clientes de RAM (escena, audio, render)\n";
    {
        assets::AssetDatabase database;
        assets::AssetManager manager(database);
        cvar::Registry::instance().set("memory.AssetRamBudgetAuto", "false");
        cvar::Registry::instance().set("memory.AssetRamBudgetMB", "0");
        for (const Uuid& uuid : {assets::builtin::kCube, assets::builtin::kPlane}) manager.loadModel(uuid);
        const std::uint64_t one = assets::AssetManager::modelBytes(*manager.loadModel(assets::builtin::kCube));
        std::uint64_t parts = sizeof(assets::ModelAsset);
        for (const auto& part : manager.loadModel(assets::builtin::kCube)->parts) {
            if (part) parts += assets::AssetManager::modelDataBytes(*part);
        }
        check(one >= parts && parts > sizeof(assets::ModelAsset), "modelDataBytes cuadra con modelBytes");
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        manager.setRamBudget(1ull << 40);
        check(manager.enforceRamBudget(0, 1ull << 40) > 0 && manager.ramStats().models == 0,
              "lo de fuera llena el presupuesto: se suelta lo libre");
        manager.setRamBudget(0);
        check(manager.enforceRamBudget(0, 1ull << 40) == 0, "sin presupuesto, nada (aunque lo de fuera pese)");

        int budget_calls = 0;
        int trim_calls = 0;
        std::uint64_t scene_bytes = 3ull << 20;
        assets::TrimLevel last_level = assets::TrimLevel::Moderate;
        {
            const memory::RamClientScope scene(memory::RamClient{
                "Escena", [&] { return scene_bytes; },
                [&](std::optional<assets::TrimLevel> level) -> std::uint64_t {
                    if (level) {
                        ++trim_calls;
                        last_level = *level;
                    } else {
                        ++budget_calls;
                    }
                    return 0;
                },
                true});
            const memory::RamClientScope other(memory::RamClient{"Audio", [] { return 1ull << 20; }, {}, false});
            manager.loadModel(assets::builtin::kCube);
            memory::tickAssetRam(manager, true);
            const assets::AssetRamStats stats = memory::lastAssetRamStats();
            check(stats.scene_bytes == scene_bytes && stats.other_bytes == (1ull << 20) &&
                      stats.total() == stats.bytes + scene_bytes + (1ull << 20),
                  "la escena y lo demas cuentan en la cifra");
            check(budget_calls == 0 && manager.isLoaded(assets::builtin::kCube), "sin presupuesto no se pide soltar nada");
            cvar::Registry::instance().set("memory.AssetRamBudgetMB", "2");  // la escena (3 MB) ya pasa
            std::this_thread::sleep_for(std::chrono::milliseconds(2100));
            memory::tickAssetRam(manager, true);
            check(budget_calls == 1, "por encima del presupuesto: el cliente suelta lo barato");
            check(!manager.isLoaded(assets::builtin::kCube), "y el AssetManager suelta lo libre (la escena llena el presupuesto)");
            cvar::Registry::instance().set("memory.AssetRamBudgetMB", "0");
            memory::notifyTrimMemory(memory::kTrimComplete);
            memory::tickAssetRam(manager);
            check(trim_calls == 1 && last_level == assets::TrimLevel::Critical, "aviso critico: el cliente lo recibe");
        }
        memory::notifyTrimMemory(memory::kTrimRunningLow);
        memory::tickAssetRam(manager);
        check(trim_calls == 1 && memory::lastAssetRamStats().scene_bytes == 0, "fuera del ambito el cliente ya no esta");
        {
            // Lo que suelta el cliente en la pasada del presupuesto ya no
            // cuenta: con la cifra de antes de soltar, el AssetManager
            // soltaba de mas (aqui, el cubo que cabe de sobra).
            std::uint64_t held = 3ull << 20;
            int releases = 0;
            const memory::RamClientScope scene(memory::RamClient{
                "Escena", [&] { return held; },
                [&](std::optional<assets::TrimLevel> level) -> std::uint64_t {
                    if (level) return 0;
                    ++releases;
                    const std::uint64_t freed = held;
                    held = 0;  // como las texturas de la escena que se sueltan
                    return freed;
                },
                true});
            manager.loadModel(assets::builtin::kCube);
            std::this_thread::sleep_for(std::chrono::milliseconds(2100));  // libre desde hace mas de 2 s
            cvar::Registry::instance().set("memory.AssetRamBudgetMB", "2");
            memory::tickAssetRam(manager, true);
            const bool kept = manager.isLoaded(assets::builtin::kCube);
            check(releases == 1 && kept && memory::lastAssetRamStats().scene_bytes == 0,
                  "lo que suelta el cliente ya no cuenta: el AssetManager no suelta de mas");
            cvar::Registry::instance().set("memory.AssetRamBudgetMB", "0");
        }

        ecs::RenderSync sync(manager);
        scene::Scene scene;
        check(sync.releaseUnusedModels() == 0 && sync.sceneModelBytes(scene) == 0, "RenderSync vacio: nada que soltar");

        // La cifra de la escena: la geometria que comparte una variante de
        // material (core::SharedVector) cuenta una vez; sus texturas
        // (copias), cada una.
        const std::filesystem::path images = root / "Texturas";
        std::filesystem::create_directories(images);
        writeFile(images / "piedra.png", "png");  // (solo tiene que existir: se relee al volver)
        asset::ModelData base;
        base.vertices = std::vector<asset::SkinnedVertex>(1000);
        base.indices = std::vector<std::uint32_t>(3000);
        asset::TextureData piedra;
        piedra.name = "piedra";
        piedra.source_path = (images / "piedra.png").string();
        piedra.pixels.assign(64 * 64 * 4, 200);
        base.textures.push_back(piedra);
        asset::TextureData sin_archivo;  // generada: no se puede soltar
        sin_archivo.pixels.assign(16 * 16 * 4, 100);
        base.textures.push_back(sin_archivo);
        asset::ModelData variant = base;
        check(variant.vertices.sharesWith(base.vertices) && variant.indices.sharesWith(base.indices),
              "la variante comparte la geometria");
        scene.addModel(std::move(base));
        scene.addModel(std::move(variant));
        const std::uint64_t model_bytes = assets::AssetManager::modelDataBytes(*scene.models()[0]);
        const std::uint64_t geometry = 1000 * sizeof(asset::SkinnedVertex) + 3000 * sizeof(std::uint32_t);
        check(model_bytes > geometry && sync.sceneModelBytes(scene) == 2 * model_bytes - geometry,
              "geometria compartida una vez, texturas copiadas dos");
        check(scene.models()[0]->vertices.sharesWith(scene.models()[1]->vertices),
              "medir no separa la geometria compartida");

        // Memoria baja: las texturas con archivo de los modelos sin
        // instancias (y fuera de la GPU) se sueltan ya; vuelven perezosas.
        // Sin GPU: el renderizador sin inicializar no tiene ningun modelo
        // (no se destruye: sin inicializar no hace falta).
        auto* renderer = new gfx::VulkanRenderer();
        scene::Actor actor{};
        actor.model = 1;  // la variante tiene una instancia
        scene.actors().push_back(std::move(actor));
        check(sync.releaseIdleTextures(scene, *renderer, 5.0f) == 0, "con espera: la primera vez solo empieza a contar");
        const std::uint64_t released = sync.releaseIdleTextures(scene, *renderer, 0.0f);
        const asset::ModelData& idle = *scene.models()[0];
        const asset::ModelData& drawn = *scene.models()[1];
        check(released == 64 * 64 * 4 && idle.textures[0].pixels.empty() && asset::isLazyTexture(idle.textures[0]) &&
                  idle.textures[0].source_path == (images / "piedra.png").string() && idle.textures[0].name == "piedra",
              "sin instancias: la textura con archivo se suelta (perezosa)");
        check(!idle.textures[1].pixels.empty(), "la que no tiene archivo se queda");
        check(!drawn.textures[0].pixels.empty() && !drawn.textures[1].pixels.empty(), "la que se dibuja se queda");
        check(sync.sceneModelBytes(scene) < 2 * model_bytes - geometry, "la cifra de la escena baja");
        check(sync.releaseIdleTextures(scene, *renderer, 0.0f) == 0, "otra vez: nada mas que soltar");
        cvar::Registry::instance().set("render.streaming.ReleaseCpuTextures", "0");
        scene.actors().clear();
        check(sync.releaseIdleTextures(scene, *renderer, 0.0f) == 0 && !scene.models()[1]->textures[0].pixels.empty(),
              "render.streaming.ReleaseCpuTextures apagada: nada");
        cvar::Registry::instance().set("render.streaming.ReleaseCpuTextures", "1");

        // RenderSync de verdad (sync con el renderizador sin inicializar): un
        // cubo dibujado pasa a la escena y RenderSync guarda su asset; sin
        // instancias, releaseUnusedModels deja de guardarlo y el AssetManager
        // lo puede soltar; si vuelve a dibujarse sale de la escena, sin leer
        // el modelo otra vez.
        {
            assets::AssetDatabase sync_database;
            assets::AssetManager sync_manager(sync_database);
            ecs::RenderSync drawing(sync_manager);
            scene::Scene drawn_scene;
            ecs::World world;
            const Uuid cube = assets::builtin::kCube;
            const assets::AssetRef cube_ref{cube, assets::AssetType::Model};
            ecs::Entity first = world.create("Cubo");
            first.add<ecs::MeshRenderer>().model = cube_ref;
            drawing.sync(world, drawn_scene, *renderer, 0.016f);
            check(drawn_scene.models().size() == 1 && drawn_scene.actors().size() == 1 && sync_manager.isLoaded(cube),
                  "dibujado: la pieza pasa a la escena");
            check(drawing.releaseUnusedModels() == 0 && sync_manager.trim(assets::TrimLevel::Critical) == 0 &&
                      sync_manager.isLoaded(cube),
                  "con instancias: RenderSync lo guarda y el AssetManager no lo suelta");
            world.destroy(first);
            drawing.sync(world, drawn_scene, *renderer, 0.016f);
            check(drawn_scene.actors().empty() && drawing.releaseUnusedModels() == 1, "sin instancias: deja de guardarlo");
            check(drawing.releaseUnusedModels() == 0, "una vez");
            check(sync_manager.trim(assets::TrimLevel::Critical) > 0 && !sync_manager.isLoaded(cube),
                  "y el AssetManager lo suelta (aviso critico)");
            ecs::Entity second = world.create("Otro cubo");
            second.add<ecs::MeshRenderer>().model = cube_ref;
            drawing.sync(world, drawn_scene, *renderer, 0.016f);
            check(drawn_scene.actors().size() == 1 && drawn_scene.models().size() == 1 && !sync_manager.isLoaded(cube),
                  "vuelve a dibujarse con la pieza de la escena (sin leer el modelo otra vez)");
            check(drawing.sceneModelBytes(drawn_scene) > 0 && drawing.releaseUnusedModels() == 0,
                  "la escena lo cuenta; dibujado no hay nada que soltar");
            drawing.reset(drawn_scene);
        }
    }

    std::cout << "Audio decodificado (sin altavoces)\n";
    {
        const std::filesystem::path sounds = root / "Sonidos";
        std::filesystem::create_directories(sounds);
        writeWav(sounds / "tono.wav", 22050);
        audio::AudioSystem audio{audio::AudioSystem::Offline{}};
        audio.setAssetsRoot(sounds);
        ecs::World world;
        ecs::Entity e = world.create("Altavoz");
        audio::AudioSource& source = e.add<audio::AudioSource>();
        source.clip = "tono.wav";
        source.play_on_awake = false;
        source.spatial = false;
        audio.start(world);
        audio.play(e);
        check(audio.decodedBytes() >= 22050u * 2u, "decodificado en memoria (" + std::to_string(audio.decodedBytes()) + " bytes)");
        check(audio.releaseIdleVoices() == 0 && audio.decodedBytes() > 0, "lo que suena no se suelta");
        audio.stop(e);
        check(audio.releaseIdleVoices() > 0 && audio.decodedBytes() == 0, "parado: se suelta");
        audio.play(e);
        check(audio.isPlaying(e) && audio.decodedBytes() > 0, "play() lo vuelve a cargar");
        audio.stop();
    }

    std::cout << "Permiso del jugador para enviar informes\n";
    {
        const std::filesystem::path crashes = root / "Permiso";
        std::filesystem::create_directories(crashes);
        check(crash::readConsent(crashes, "Juego") == crash::Consent::Ask, "sin decidir: preguntar");
        check(crash::writeConsent(crashes, "Juego", crash::Consent::Always) &&
                  crash::readConsent(crashes, "Juego") == crash::Consent::Always,
              "siempre");
        check(crash::writeConsent(crashes, "Juego", crash::Consent::Ask) &&
                  crash::readConsent(crashes, "Juego") == crash::Consent::Ask,
              "vuelta a preguntar");
        check(!crash::playerCrashReportsEnabled() && crash::playerConsent() == crash::Consent::Ask &&
                  !crash::setPlayerConsent(crash::Consent::Always),
              "sin el reproductor: preguntar y no se guarda nada");
        const std::filesystem::path report = crashes / "Juego_1.txt";
        writeFile(report, "Motivo: prueba\n");
        crash::queueReport(crashes, "Juego", report);
        crash::setPlayerConsentStore(crashes, "Juego", true);
        check(crash::playerCrashReportsEnabled(), "con direccion: se puede enviar");
        check(crash::setPlayerConsent(crash::Consent::Never) && crash::playerConsent() == crash::Consent::Never &&
                  crash::queuedReports(crashes, "Juego").empty() && std::filesystem::exists(report),
              "nunca: la cola se vacia (el informe se queda en disco)");
        crash::queueReport(crashes, "Juego", report);
        crash::clearQueue(crashes, "Juego");
        check(crash::queuedReports(crashes, "Juego").empty(), "clearQueue");
        // El archivo se lee al poner el almacen (al arrancar); despues manda lo
        // de memoria (el reproductor lo mira en cada frame mientras pregunta).
        check(crash::writeConsent(crashes, "Juego", crash::Consent::Always), "guardado: siempre");
        crash::setPlayerConsentStore(crashes, "Juego", true);
        check(crash::playerConsent() == crash::Consent::Always, "al arrancar se lee lo guardado");
        crash::writeConsent(crashes, "Juego", crash::Consent::Never);  // (otro proceso)
        check(crash::playerConsent() == crash::Consent::Always, "playerConsent no relee el archivo");
        check(crash::setPlayerConsent(crash::Consent::Ask) && crash::playerConsent() == crash::Consent::Ask &&
                  crash::readConsent(crashes, "Juego") == crash::Consent::Ask,
              "preguntar otra vez: se borra lo guardado");
        crash::setPlayerConsentStore({}, {}, false);
        check(crash::playerConsent() == crash::Consent::Ask, "sin almacen: preguntar");
    }

    std::filesystem::remove_all(root);
    std::cout << (g_failures == 0 ? "TODO OK\n" : "HAY FALLOS\n");
    return g_failures == 0 ? 0 : 1;
}
