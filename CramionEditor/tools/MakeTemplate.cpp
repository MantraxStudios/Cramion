// Crea un proyecto desde una plantilla, sin abrir el editor:
//
//   cramion_make_template                         las que hay
//   cramion_make_template <id> <carpeta> <nombre>
//
// Para las capturas del manual, las pruebas de rendimiento y los servidores de
// compilacion. El proyecto se abre despues con el editor o con el reproductor
// (CramionPlayer --project <carpeta>/<nombre>).
#include "ProjectTemplates.h"

#include <CramionCore/CramionCore.h>
#include <CramionCore/scripting/CppScripts.h>

#include <chrono>
#include <cstdio>
#include <exception>
#include <string>

int main(int argc, char** argv) {
    using namespace cramion;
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

    const auto fromUtf8 = [](const char* s) { return std::filesystem::path(std::u8string(s, s + std::char_traits<char>::length(s))); };
    const std::vector<editor::ProjectTemplate> all = editor::availableTemplates();
    if (argc < 4) {
        for (const editor::ProjectTemplate& t : all) std::printf("%-12s %s\n", t.id.c_str(), t.name.c_str());
        std::printf("\ncramion_make_template <id> <carpeta> <nombre>\n");
        return argc == 1 ? 0 : 2;
    }
    for (const editor::ProjectTemplate& t : all) {
        if (t.id != argv[1]) continue;
        try {
            const auto began = std::chrono::steady_clock::now();
            const project::ProjectInfo made = editor::createProjectFromTemplate(t, fromUtf8(argv[2]), argv[3]);
            std::printf("%s creado en %.1f s: %s\n", t.id.c_str(),
                        std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count(), made.file.string().c_str());
            return 0;
        } catch (const std::exception& e) {
            std::printf("No se pudo crear: %s\n", e.what());
            return 1;
        }
    }
    std::printf("No hay ninguna plantilla \"%s\"\n", argv[1]);
    return 2;
}
