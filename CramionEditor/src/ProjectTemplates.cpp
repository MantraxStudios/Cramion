// Plantillas de proyecto (ver ProjectTemplates.h). Las integradas construyen su
// escena con el ECS (TemplateBuilder.h), cada una en su archivo, y traen los
// scripts de C++ del juego: el proyecto se juega con Play nada mas crearlo.

#include "ProjectTemplates.h"
#include "SystemUtil.h"
#include "TemplateBuilder.h"

#include <CramionCore/CramionCore.h>

#include <nlohmann/json.hpp>

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <system_error>

namespace cramion::editor {

namespace templates {

std::filesystem::path resource(const std::string& id, const std::filesystem::path& relative) {
    std::error_code error;
    const std::filesystem::path roots[] = {
        sys::executableDir() / "plantillas",
#ifdef CRAMION_EDITOR_TEMPLATE_SOURCE
        CRAMION_EDITOR_TEMPLATE_SOURCE,
#endif
#ifdef CRAMION_EDITOR_TEMPLATE_ASSETS
        CRAMION_EDITOR_TEMPLATE_ASSETS,
#endif
    };
    for (const std::filesystem::path& root : roots) {
        std::filesystem::path path = root / id;
        if (!relative.empty()) path /= relative;
        if (std::filesystem::exists(path, error)) return path;
    }
    return {};
}

std::filesystem::path groundLibrary() {
    std::error_code error;
    const std::filesystem::path installed = sys::executableDir() / "suelos";
    if (std::filesystem::exists(installed / "FUENTES.txt", error)) return installed;
#ifdef CRAMION_EDITOR_GROUND_SOURCE
    const std::filesystem::path source = CRAMION_EDITOR_GROUND_SOURCE;
    if (std::filesystem::exists(source / "FUENTES.txt", error)) return source;
#endif
    throw std::runtime_error("falta la carpeta suelos junto al editor");
}

void copyResource(const std::string& id, const std::filesystem::path& relative, const std::filesystem::path& to) {
    const std::filesystem::path from = resource(id, relative);
    if (from.empty()) {
        throw std::runtime_error("falta plantillas/" + id + "/" + relative.generic_string() + " junto al editor");
    }
    std::error_code error;
    std::filesystem::create_directories(to.parent_path(), error);
    std::filesystem::copy(from, to,
                          std::filesystem::copy_options::recursive | std::filesystem::copy_options::overwrite_existing, error);
    if (error) throw std::runtime_error("no se pudo copiar " + from.string() + ": " + error.message());
}

}  // namespace templates

namespace {

using templates::Builder;
using templates::BuiltInTemplate;
using templates::rgba;
using core::Vec3;

void buildBlank(project::ProjectInfo& project) {
    Builder b(project);
    b.world.setSceneUuid(Uuid::generate());
    ecs::populateDefaultScene(b.world);
    const assets::AssetRef floor = b.material("Suelo", Vec3{0.62f, 0.63f, 0.65f}, 0.85f);
    b.box("Suelo", Vec3{0.0f, -0.5f, 0.0f}, Vec3{40.0f, 1.0f, 40.0f}, floor);
    b.save("Main");
}

BuiltInTemplate blankTemplate() {
    return {ProjectTemplate{
                "blank", "Vacío", "Integradas",
                "Un proyecto limpio: cielo, sol, cámara y un suelo. Para empezar desde cero.",
                {"Cielo físico y sol", "Suelo con collider", "Post-proceso global"}, rgba(0, 143, 242), TemplateArt::Blank, {}},
            buildBlank};
}

// Las integradas, en el orden del Hub.
std::vector<BuiltInTemplate> builtIn() {
    return {
        blankTemplate(),
        templates::fpsTemplate(),
        templates::tpsTemplate(),
        templates::worldTemplate(),
        templates::carTemplate(),
    };
}

void copyFolder(const std::filesystem::path& from, const std::filesystem::path& to) {
    std::error_code error;
    if (!std::filesystem::is_directory(from, error)) return;
    std::filesystem::create_directories(to, error);
    std::filesystem::copy(from, to,
                          std::filesystem::copy_options::recursive | std::filesystem::copy_options::overwrite_existing,
                          error);
    if (error) throw std::runtime_error("no se pudo copiar " + from.string() + ": " + error.message());
}

std::string safeFolderName(const std::string& name) {
    std::string out;
    for (const char c : name) {
        out += (std::string("<>:\"/\\|?*").find(c) != std::string::npos || static_cast<unsigned char>(c) < 32) ? '_' : c;
    }
    while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
    return out.empty() ? "Plantilla" : out;
}

std::filesystem::path fromUtf8(const std::string& s) { return std::filesystem::path(std::u8string(s.begin(), s.end())); }

}  // namespace

// ================================================================================

std::filesystem::path userTemplatesFolder() {
    std::filesystem::path base;
#if defined(_WIN32)
    char* local = nullptr;
    std::size_t length = 0;
    if (_dupenv_s(&local, &length, "LOCALAPPDATA") == 0 && local != nullptr && *local != '\0') {
        base = local;
        std::free(local);
    } else {
        std::free(local);
        std::error_code error;
        base = std::filesystem::temp_directory_path(error);
    }
#else
    // LOCALAPPDATA si esta (las pruebas la cambian), si no $XDG_DATA_HOME o
    // ~/.local/share.
    const auto nonEmpty = [](const char* name) {
        const char* value = std::getenv(name);
        return value != nullptr && *value != '\0' ? value : nullptr;
    };
    if (const char* local = nonEmpty("LOCALAPPDATA")) {
        base = local;
    } else if (const char* xdg = nonEmpty("XDG_DATA_HOME")) {
        base = xdg;
    } else if (const char* home = nonEmpty("HOME")) {
        base = std::filesystem::path(home) / ".local" / "share";
    } else {
        std::error_code error;
        base = std::filesystem::temp_directory_path(error);
    }
#endif
    return base / "Cramion" / "Templates";
}

std::vector<ProjectTemplate> availableTemplates() {
    std::vector<ProjectTemplate> list;
    for (BuiltInTemplate& t : builtIn()) list.push_back(std::move(t.info));

    // Del usuario.
    std::error_code error;
    const std::filesystem::path root = userTemplatesFolder();
    for (std::filesystem::directory_iterator it(root, error); !error && it != std::filesystem::directory_iterator();
         it.increment(error)) {
        const std::filesystem::path json_file = it->path() / "template.json";
        std::ifstream in(json_file, std::ios::binary);
        if (!in) continue;
        const nlohmann::json json = nlohmann::json::parse(in, nullptr, false);
        if (json.is_discarded() || !json.is_object()) continue;
        ProjectTemplate t;
        const std::u8string folder_name = it->path().filename().u8string();
        t.id = "user:" + std::string(folder_name.begin(), folder_name.end());
        t.name = json.value("name", std::string(folder_name.begin(), folder_name.end()));
        t.description = json.value("description", std::string("Plantilla guardada desde un proyecto."));
        t.category = "Mis plantillas";
        if (json.contains("features") && json["features"].is_array()) {
            for (const auto& f : json["features"]) {
                if (f.is_string()) t.features.push_back(f.get<std::string>());
            }
        }
        t.accent = json.value("accent", rgba(170, 110, 240));
        t.art = TemplateArt::User;
        t.folder = it->path();
        list.push_back(std::move(t));
    }
    return list;
}

project::ProjectInfo createProjectFromTemplate(const ProjectTemplate& t, const std::filesystem::path& parent,
                                               const std::string& name) {
    std::filesystem::create_directories(parent);
    project::ProjectInfo info = project::createProject(parent, name);
    try {
        if (t.art == TemplateArt::User) {
            copyFolder(t.folder / "Assets", info.assetsFolder());
            copyFolder(t.folder / "ProjectSettings", info.settingsFolder());
            std::ifstream in(t.folder / "template.json", std::ios::binary);
            const nlohmann::json json = nlohmann::json::parse(in, nullptr, false);
            if (!json.is_discarded() && json.contains("startup_scene") && json["startup_scene"].is_string()) {
                info.startup_scene = Uuid::parse(json["startup_scene"].get<std::string>());
            }
        } else {
            void (*build)(project::ProjectInfo&) = buildBlank;
            for (const BuiltInTemplate& b : builtIn()) {
                if (b.info.id == t.id) build = b.build;
            }
            build(info);
        }
        project::saveProject(info);
    } catch (...) {
        // Nada a medias: la carpeta la acaba de crear createProject.
        std::error_code error;
        std::filesystem::remove_all(info.folder, error);
        throw;
    }
    return info;
}

bool saveProjectAsTemplate(const project::ProjectInfo& project, const std::string& name,
                           const std::string& description, std::string* error) {
    try {
        const std::filesystem::path folder = userTemplatesFolder() / fromUtf8(safeFolderName(name));
        std::error_code ec;
        std::filesystem::remove_all(folder, ec);
        std::filesystem::create_directories(folder);
        copyFolder(project.assetsFolder(), folder / "Assets");
        copyFolder(project.settingsFolder(), folder / "ProjectSettings");
        nlohmann::json json;
        json["name"] = name;
        json["description"] = description.empty() ? "Plantilla creada desde \"" + project.name + "\"." : description;
        json["startup_scene"] = project.startup_scene.valid() ? project.startup_scene.toString() : std::string();
        json["accent"] = rgba(170, 110, 240);
        std::ofstream out(folder / "template.json", std::ios::binary | std::ios::trunc);
        out << json.dump(2);
        if (!out) throw std::runtime_error("no se pudo escribir template.json");
        return true;
    } catch (const std::exception& e) {
        if (error != nullptr) *error = e.what();
        return false;
    }
}

}  // namespace cramion::editor
