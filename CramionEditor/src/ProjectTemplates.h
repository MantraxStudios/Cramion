#ifndef CRAMION_EDITOR_PROJECT_TEMPLATES_H
#define CRAMION_EDITOR_PROJECT_TEMPLATES_H

// Plantillas de proyecto del Hub (como las de Unreal y Unity):
//
//   - Integradas: cada una en su archivo (TemplateBuilder.h) y con sus scripts
//     de C++ y sus recursos en plantillas/<id>, junto al ejecutable. Vacio
//     (cielo, sol, camara y suelo) y los juegos y escenas de muestra.
//   - Del usuario: carpetas en %LOCALAPPDATA%/Cramion/Templates/<nombre>/
//     con template.json, Assets/ y ProjectSettings/ (se copian tal cual al
//     proyecto nuevo). Se crean desde el editor con Archivo > Guardar
//     proyecto como plantilla.

#include <CramionCore/project/Project.h>

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace cramion::editor {

// Lo que se ve en su tarjeta si no hay portada (plantillas/<id>/portada.jpg).
enum class TemplateArt : int { Blank = 0, User = 1, Photo = 2 };

struct ProjectTemplate {
    std::string id;           // "blank", "fps"... o "user:" y la carpeta del usuario
    std::string name;
    std::string category;     // "Integradas" / "Mis plantillas"
    std::string description;
    std::vector<std::string> features;
    std::uint32_t accent = 0xFFF28F00;  // RGBA8 (IM_COL32)
    TemplateArt art = TemplateArt::Blank;
    std::filesystem::path folder;  // las del usuario
};

// Integradas primero y despues las del usuario.
std::vector<ProjectTemplate> availableTemplates();
std::filesystem::path userTemplatesFolder();

// Crea el proyecto `parent / name` con la plantilla. Lanza std::runtime_error
// si no se puede (la carpeta existe y no esta vacia, plantilla rota...).
project::ProjectInfo createProjectFromTemplate(const ProjectTemplate& t, const std::filesystem::path& parent,
                                               const std::string& name);

// Copia Assets y ProjectSettings del proyecto a una plantilla del usuario.
bool saveProjectAsTemplate(const project::ProjectInfo& project, const std::string& name,
                           const std::string& description, std::string* error = nullptr);

}  // namespace cramion::editor

#endif  // CRAMION_EDITOR_PROJECT_TEMPLATES_H
