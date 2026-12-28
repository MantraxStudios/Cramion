#ifndef CRAMION_EDITOR_TEMPLATE_BUILDER_H
#define CRAMION_EDITOR_TEMPLATE_BUILDER_H

// Lo que comparten las plantillas integradas del Hub (ProjectTemplates.cpp):
// cada una vive en su archivo (TemplateFps.cpp, TemplateTps.cpp,
// TemplateWorld.cpp, TemplateCar.cpp) y da su ficha y la funcion que monta el
// proyecto (BuiltInTemplate).
//
//   - Builder: crea la escena con el ECS, sus materiales y la guarda.
//   - Los scripts de C++ del juego son archivos de verdad en
//     CramionEditor/templates/<id>/Scripts, no cadenas dentro del editor: se
//     leen, se comparan y se editan como cualquier otro. Builder::scripts los
//     copia al proyecto.
//   - Los modelos, las texturas y los sonidos van en
//     CramionEditor/assets/plantillas/<id> (con su FUENTES.txt: de donde sale
//     cada uno y con que licencia). Como la biblioteca de suelos, pesan y no
//     estan en el repositorio.
//
// Al compilar, las dos carpetas acaban juntas en plantillas/<id>, al lado del
// ejecutable (CramionEditor/CMakeLists.txt); resource() las encuentra ahi o en
// el codigo fuente.

#include "ProjectTemplates.h"

#include <CramionCore/CramionCore.h>
#include <CramionCore/scripting/CppScripts.h>

#include <nlohmann/json.hpp>

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace cramion::editor::templates {

using core::Vec2;
using core::Vec3;

// Una plantilla integrada: su ficha en el Hub y lo que monta el proyecto (ya
// creado, vacio). Lanza std::runtime_error si no puede.
struct BuiltInTemplate {
    ProjectTemplate info;
    void (*build)(project::ProjectInfo& project) = nullptr;
};

// Las integradas, cada una en su archivo.
BuiltInTemplate fpsTemplate();  // TemplateFps.cpp
BuiltInTemplate tpsTemplate();  // TemplateTps.cpp
BuiltInTemplate worldTemplate();  // TemplateWorld.cpp
BuiltInTemplate carTemplate();  // TemplateCar.cpp

// plantillas/<id>/<relative> (junto al ejecutable o en el codigo fuente).
// Vacio si no esta.
std::filesystem::path resource(const std::string& id, const std::filesystem::path& relative = {});
// Copia plantillas/<id>/<relative> (archivo o carpeta) a `to`. Lanza si falta.
void copyResource(const std::string& id, const std::filesystem::path& relative, const std::filesystem::path& to);

// Las fotos de los suelos del motor (terrain::GroundLibrary). Lanza si faltan.
std::filesystem::path groundLibrary();

inline constexpr std::uint32_t rgba(int r, int g, int b) {
    return static_cast<std::uint32_t>(r) | (static_cast<std::uint32_t>(g) << 8) |
           (static_cast<std::uint32_t>(b) << 16) | 0xFF000000u;
}

// --- Construccion de escenas -------------------------------------------------------

struct Builder {
    project::ProjectInfo& project;
    ecs::World world;

    explicit Builder(project::ProjectInfo& p) : project(p) {}

    assets::AssetRef material(const std::string& name, const Vec3& color, float roughness, float metallic = 0.0f,
                              const Vec3& emissive = Vec3{}, float emissive_intensity = 1.0f) {
        assets::MaterialAsset m;
        // El color del Inspector es sRGB; el del material, lineal.
        m.base_color = core::Vec4{std::pow(color.x, 2.2f), std::pow(color.y, 2.2f), std::pow(color.z, 2.2f), 1.0f};
        m.roughness = roughness;
        m.metallic = metallic;
        m.emissive = emissive;
        m.emissive_intensity = emissive_intensity;
        const std::filesystem::path path = project.assetsFolder() / "Materials" / (name + ".crmat");
        std::filesystem::create_directories(path.parent_path());
        std::string error;
        if (!assets::saveMaterial(m, path, &error)) throw std::runtime_error("material " + name + ": " + error);
        return assets::AssetRef{m.uuid, assets::AssetType::Material};
    }

    // ProjectSettings/Graphics.ini: con que calidad se abre el proyecto. DLSS en
    // modo Calidad, o TAA donde no lo hay, y el presupuesto adaptativo para
    // `target_fps`. Con lo de fabrica (sin escalado temporal) la hierba y las
    // hojas hormiguean, y el presupuesto solo puede bajar la resolucion con
    // FSR 1, que las emborrona. `more`: otras claves del archivo, una por linea.
    void graphics(int target_fps = 60, bool ray_tracing = true, const std::string& more = {}) {
        const std::filesystem::path path = project.settingsFolder() / "Graphics.ini";
        std::filesystem::create_directories(path.parent_path());
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << "version=2\nupscaler=4\nquality=1\nsharpness=0.1\nadaptive=1\ntarget_fps=" << target_fps
            << "\nray_tracing=" << (ray_tracing ? 1 : 0) << "\n" << more;
        if (!out.flush()) throw std::runtime_error("no se pudo escribir " + path.string());
    }

    // Todos los scripts de la plantilla (templates/<id>/Scripts) a Assets/Scripts.
    void scripts(const std::string& id) { copyResource(id, "Scripts", project.assetsFolder() / "Scripts"); }

    // Le pone (o le cambia) el script de C++ de Scripts/<file>; la clase es el
    // nombre del archivo. Los valores van en JSON (ver text() y number()).
    static scripting::CppScript& attach(ecs::Entity e, const std::string& file,
                                        std::vector<scripting::CppScriptValue> values = {}) {
        scripting::CppScript& s = e.has<scripting::CppScript>() ? e.get<scripting::CppScript>() : e.add<scripting::CppScript>();
        s.script = "Scripts/" + file;
        s.class_name = std::filesystem::path(file).stem().string();
        s.values.clear();
        for (const scripting::CppScriptValue& v : values) s.setValue(v.name, v.json);
        return s;
    }
    static std::string text(const std::string& value) { return nlohmann::json(value).dump(); }
    static std::string number(double value) { return nlohmann::json(value).dump(); }

    ecs::Entity box(const std::string& name, const Vec3& position, const Vec3& size, const assets::AssetRef& mat,
                    const Vec3& euler = Vec3{}, ecs::Entity parent = {}) {
        ecs::Entity e = ecs::createPrimitive(world, assets::builtin::kCube, name, parent);
        e.setLocalPosition(position);
        e.setLocalEulerDegrees(euler);
        e.setLocalScale(size);
        e.get<ecs::MeshRenderer>().materials = {mat};
        e.add<physics::BoxCollider>();  // la caja unidad escalada por el Transform
        return e;
    }

    // El texto del marcador arriba a la izquierda; script_file vacio = sin script.
    ecs::Entity hud(const std::string& script_file) {
        ecs::Entity canvas = world.create("HUD");
        canvas.add<ui::Canvas>();
        ecs::Entity text = world.create("Marcador", canvas);
        ui::RectTransform& rt = text.add<ui::RectTransform>();
        rt.anchor_min = Vec2{0.0f, 0.0f};
        rt.anchor_max = Vec2{0.0f, 0.0f};
        rt.pivot = Vec2{0.0f, 0.0f};
        rt.position = Vec2{40.0f, 32.0f};
        rt.size = Vec2{1100.0f, 60.0f};
        ui::Text& t = text.add<ui::Text>();
        t.text = "";
        t.font_size = 38.0f;
        t.h_align = ui::HAlign::Left;
        t.shadow = true;
        if (!script_file.empty()) attach(text, script_file);
        return text;
    }

    void save(const std::string& scene_name) {
        world.setSceneName(scene_name);
        const std::filesystem::path path = project.assetsFolder() / "Scenes" / (scene_name + ".crscene");
        std::filesystem::create_directories(path.parent_path());
        std::string error;
        if (!ecs::saveScene(world, path, &error)) throw std::runtime_error("escena: " + error);
        project.startup_scene = world.sceneUuid();
    }
};

}  // namespace cramion::editor::templates

#endif  // CRAMION_EDITOR_TEMPLATE_BUILDER_H
