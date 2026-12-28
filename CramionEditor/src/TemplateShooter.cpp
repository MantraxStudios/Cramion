// Lo comun de las plantillas de accion (ver TemplateShooter.h): recursos,
// nivel.json y ajustes del proyecto.

#include "TemplateShooter.h"

#include <CramionCore/lighting/ReflectionProbes.h>
#include <CramionCore/navigation/Navigation.h>
#include <CramionCore/physics/PhysicsSettings.h>

#include <algorithm>
#include <fstream>
#include <stdexcept>

namespace cramion::editor::templates {

namespace {

std::string utf8(const std::filesystem::path& p) {
    const std::u8string s = p.generic_u8string();
    return std::string(s.begin(), s.end());
}

void copyIfThere(const std::string& id, const std::string& relative, const std::filesystem::path& to) {
    if (!resource(id, relative).empty()) copyResource(id, relative, to / relative);
}

float number(const nlohmann::json& j, const char* key, float fallback) {
    return j.contains(key) ? j[key].get<float>() : fallback;
}

}  // namespace

ShooterKit::ShooterKit(Builder& builder, std::string template_id) : b(builder), id(std::move(template_id)) {
    const std::filesystem::path file = resource(id, "nivel.json");
    std::ifstream in(file, std::ios::binary);
    level_ = nlohmann::json::parse(in, nullptr, false);
    if (level_.is_discarded()) throw std::runtime_error("falta plantillas/" + id + "/nivel.json junto al editor");
}

void ShooterKit::copyAssets() {
    const std::filesystem::path to = b.project.assetsFolder();
    // Lo compartido que usan las dos.
    for (const char* folder : {"Scripts", "Modelos/Armas", "Modelos/Personajes", "Animaciones", "Sonidos", "Efectos",
                               "Texturas/Efectos", "Interfaz"}) {
        copyIfThere("accion", folder, to);
    }
    // De la biblioteca de objetos y texturas, solo lo de este nivel.
    const nlohmann::json& used = level_.at("usa");
    for (const auto& prop : used.at("props")) {
        copyResource("accion", "Modelos/Props/" + prop.get<std::string>() + ".crdata",
                     to / "Modelos" / "Props" / (prop.get<std::string>() + ".crdata"));
    }
    for (const char* list : {"texturas", "calcos"}) {
        for (const auto& texture : used.at(list)) copyResource("accion", texture.get<std::string>(), to / texture.get<std::string>());
    }
    // Las marcas que pone el juego (Efectos.cpp), aunque el nivel no las tenga.
    for (const auto& entry : std::filesystem::directory_iterator(resource("accion", "Texturas/Calcos"))) {
        const std::string name = utf8(entry.path().filename());
        if (!name.starts_with("bala_") && !name.starts_with("sangre_") && !name.starts_with("charco_sangre")) continue;
        copyResource("accion", "Texturas/Calcos/" + name, to / "Texturas" / "Calcos" / name);
    }
    // Lo suyo.
    for (const char* folder : {"Scripts", "Shaders", "Modelos", "Animaciones", "Sonidos", "Efectos", "Texturas", "Interfaz", "Scenes"}) {
        copyIfThere(id, folder, to);
    }
    // De donde sale cada cosa: algunas licencias piden que se diga en el juego.
    std::ofstream credits(to / "Creditos.txt", std::ios::binary);
    for (const std::string& from : {std::string("accion"), id}) {
        std::ifstream in(resource(from, "Creditos.txt"), std::ios::binary);
        credits << in.rdbuf() << '\n';
    }
    credits.close();

    assets::AssetDatabase database;
    database.open(to);
    for (const assets::AssetInfo& info : database.all()) {
        if (info.path.empty()) continue;
        assets_[utf8(std::filesystem::relative(info.path, to))] = assets::AssetRef{info.uuid, info.type};
    }
}

assets::AssetRef ShooterKit::asset(const std::string& relative) const {
    const auto it = assets_.find(relative);
    if (it == assets_.end()) throw std::runtime_error("falta el asset " + relative + " en la plantilla " + id);
    return it->second;
}

const ShooterKit::ModelFacts& ShooterKit::facts(const std::string& relative) {
    const auto found = facts_.find(relative);
    if (found != facts_.end()) return found->second;
    const auto model = assets::AssetManager::readModelGeometry(asset(relative).uuid, b.project.assetsFolder() / relative, relative);
    if (!model || model->parts.empty()) throw std::runtime_error("no se pudo leer " + relative);
    ModelFacts f;
    f.min = Vec3{1e9f, 1e9f, 1e9f};
    f.max = Vec3{-1e9f, -1e9f, -1e9f};
    for (const auto& part : model->parts) {
        for (const auto& v : part->vertices) {
            f.min = Vec3{std::min(f.min.x, v.position.x), std::min(f.min.y, v.position.y), std::min(f.min.z, v.position.z)};
            f.max = Vec3{std::max(f.max.x, v.position.x), std::max(f.max.y, v.position.y), std::max(f.max.z, v.position.z)};
        }
    }
    for (const auto& m : model->parts.front()->materials) f.slots.push_back(m.name);
    for (const auto& n : model->nodes) {
        f.node_parts.push_back(n.part);
        f.node_names.push_back(n.name);
    }
    return facts_.emplace(relative, std::move(f)).first->second;
}

ecs::Entity ShooterKit::model(const std::string& relative, const std::string& name, ecs::Entity parent) {
    ecs::Entity e = b.world.create(name, parent);
    e.add<ecs::MeshRenderer>().model = asset(relative);
    return e;
}

ecs::Entity ShooterKit::skinned(const std::string& relative, const std::string& name, const assets::AssetRef& controller,
                                ecs::Entity parent) {
    ecs::Entity e = model(relative, name, parent);
    e.add<ecs::Animator>().controller = controller;
    e.add<ecs::Skeleton>().show_bones = false;
    return e;
}

const nlohmann::json& ShooterKit::point(const std::string& name) const {
    for (const auto& p : level_.at("puntos")) {
        if (p.at("n") == name) return p;
    }
    throw std::runtime_error("falta el punto " + name + " en nivel.json");
}

// --- Nivel -------------------------------------------------------------------------

void ShooterKit::levelMaterials() {
    for (const auto& [name, j] : level_.at("materiales").items()) {
        assets::MaterialAsset m;
        const Vec3 color = j.contains("color") ? vec(j["color"]) : Vec3{1.0f, 1.0f, 1.0f};
        m.base_color = core::Vec4{color.x, color.y, color.z, number(j, "alfa", 1.0f)};
        m.roughness = number(j, "rug", 1.0f);
        m.metallic = number(j, "met", 0.0f);
        m.normal_strength = number(j, "fuerza", 1.0f);
        m.vertex_color = j.value("vc", false);
        m.albedo = j.value("color_t", std::string());
        m.normal = j.value("normal", std::string());
        m.roughness_map = j.value("rug_t", std::string());
        m.emissive_map = j.value("emi_t", std::string());
        if (j.contains("mos")) {  // metros que ocupa la textura: las UV del nivel van en metros
            const Vec2 meters = j["mos"].is_array() ? Vec2{j["mos"][0].get<float>(), j["mos"][1].get<float>()}
                                                    : Vec2{j["mos"].get<float>(), j["mos"].get<float>()};
            m.tiling = Vec2{1.0f / meters.x, 1.0f / meters.y};
        }
        if (j.contains("emision")) {
            m.emissive = vec(j["emision"]);
            m.emissive_intensity = number(j, "ei", 1.0f);
        }
        if (j.contains("shader")) {  // de Shaders/ de la plantilla; le llega tambien la foto
            m.shader = "Shaders/" + j["shader"].get<std::string>() + ".crshader";
            m.shader_textures["pintura"] = m.albedo;
        }
        if (j.value("vidrio", false)) m.mode = assets::MaterialMode::Transparent;
        if (j.value("mezcla", false)) {  // se mezcla por el alfa de su textura
            m.mode = assets::MaterialMode::Transparent;
            m.blend = assets::TransparentBlend::Alpha;
        }
        const std::filesystem::path path = b.project.assetsFolder() / "Materiales" / "Nivel" / (name + ".crmat");
        std::filesystem::create_directories(path.parent_path());
        std::string error;
        if (!assets::saveMaterial(m, path, &error)) throw std::runtime_error("material " + name + ": " + error);
        materials_[name] = assets::AssetRef{m.uuid, assets::AssetType::Material};
    }
}

std::vector<assets::AssetRef> ShooterKit::slotMaterials(const ModelFacts& f, const nlohmann::json& renames) const {
    std::vector<assets::AssetRef> out(f.slots.size(), assets::AssetRef{{}, assets::AssetType::Material});
    bool any = false;
    for (std::size_t i = 0; i < f.slots.size(); ++i) {
        const std::string name = renames.is_object() ? renames.value(f.slots[i], f.slots[i]) : f.slots[i];
        const auto it = materials_.find(name);
        if (it == materials_.end()) continue;
        out[i] = it->second;
        any = true;
    }
    if (!any) out.clear();
    return out;
}

void ShooterKit::shell() {
    const std::string relative = "Modelos/Nivel/Nivel_" + id + ".crdata";
    const auto asset_ref = asset(relative);
    const auto model_asset = assets::AssetManager::readModelGeometry(asset_ref.uuid, b.project.assetsFolder() / relative, relative);
    if (!model_asset) throw std::runtime_error("no se pudo leer " + relative);
    ecs::Entity root = b.world.create("Obra");
    root.get<ecs::EntityInfo>().is_static = true;
    for (const auto& node : model_asset->nodes) {
        if (node.part < 0) continue;
        const nlohmann::json* facts_json = nullptr;
        for (const auto& o : level_.at("obra")) {
            if (o.at("n") == node.name) facts_json = &o;
        }
        ecs::Entity e = b.world.create(node.name.substr(0, node.name.find('@')), root);
        e.get<ecs::EntityInfo>().is_static = true;
        ecs::MeshRenderer& mesh = e.add<ecs::MeshRenderer>();
        mesh.model = asset_ref;
        mesh.part = node.part;
        ModelFacts f;
        for (const auto& m : model_asset->parts[static_cast<std::size_t>(node.part)]->materials) f.slots.push_back(m.name);
        mesh.materials = slotMaterials(f, {});
        if (facts_json == nullptr) continue;
        const std::string surface = facts_json->value("sup", std::string());
        if (!surface.empty()) e.setTag(surface);
        if (!facts_json->value("sombra", true)) mesh.cast_shadows = ecs::ShadowCasting::Off;
        if (facts_json->value("col", true)) e.add<physics::MeshCollider>();
        if (facts_json->value("vidrio", false)) e.get<ecs::EntityInfo>().layer = kLayerGlass;
    }
}

void ShooterKit::props() {
    ecs::Entity root = b.world.create("Objetos");
    ecs::Entity plants = b.world.create("Hierbajos");
    for (const auto& j : level_.at("props")) {
        const std::string name = j.at("m");
        const std::string relative = "Modelos/Props/" + name + ".crdata";
        const ModelFacts& f = facts(relative);
        const bool plant = j.value("planta", false);
        ecs::Entity e = model(relative, j.value("n", name.starts_with("Kit_") ? name.substr(4) : name), plant ? plants : root);
        e.setLocalPosition(vec(j.at("p")));
        e.setLocalEulerDegrees(vec(j.at("r")));
        if (j.contains("s")) e.setLocalScale(vec(j["s"]));
        e.get<ecs::EntityInfo>().is_static = true;
        e.setTag(j.value("sup", std::string("Metal")));
        ecs::MeshRenderer& mesh = e.get<ecs::MeshRenderer>();
        mesh.materials = slotMaterials(f, j.value("mats", nlohmann::json()));
        if (plant) mesh.cast_shadows = ecs::ShadowCasting::Off;
        if (j.contains("lampara") && !j["lampara"].get<bool>()) mesh.emission_scale = 0.0f;
        const std::string collider = j.value("c", std::string("no"));
        if (collider == "caja") {
            physics::BoxCollider& box = e.add<physics::BoxCollider>();
            box.size = Vec3{f.max.x - f.min.x, f.max.y - f.min.y, f.max.z - f.min.z};
            box.center = Vec3{(f.max.x + f.min.x) * 0.5f, (f.max.y + f.min.y) * 0.5f, (f.max.z + f.min.z) * 0.5f};
        } else if (collider != "no") {
            e.add<physics::MeshCollider>().convex = collider != "malla";
        }
    }
    for (const auto& j : level_.at("cajas")) {
        ecs::Entity e = b.world.create(j.at("n").get<std::string>(), root);
        e.setLocalPosition(vec(j.at("p")));
        e.setLocalEulerDegrees(Vec3{number(j, "i", 0.0f), j.at("r").get<float>(), 0.0f});
        e.setTag(j.at("sup").get<std::string>());
        e.get<ecs::EntityInfo>().layer = j.value("capa", 0);
        e.add<physics::BoxCollider>().size = vec(j.at("m"));
    }
}

void ShooterKit::lights() {
    ecs::Entity root = b.world.create("Luces");
    for (const auto& j : level_.at("luces")) {
        const bool spot = j.at("t") == "foco";
        ecs::Entity e = ecs::createLight(b.world, spot ? ecs::LightType::Spot : ecs::LightType::Point, root);
        e.setName(j.value("n", std::string(spot ? "Foco" : "Luz")));
        e.setLocalPosition(vec(j.at("p")));
        ecs::Light& light = e.get<ecs::Light>();
        light.color = vec(j.at("color"));
        light.intensity = j.at("i").get<float>();
        light.range = j.at("a").get<float>();
        light.cast_shadows = j.value("sombra", true);
        light.source_radius = number(j, "radio", 0.05f);
        if (spot) {
            const Vec3 d = vec(j.at("d"));
            const float pitch = std::asin(std::clamp(d.y, -1.0f, 1.0f)) * 57.29578f;
            const float yaw = std::abs(d.x) + std::abs(d.z) > 1e-4f ? std::atan2(-d.x, -d.z) * 57.29578f : 0.0f;
            e.setLocalEulerDegrees(Vec3{pitch, yaw, 0.0f});
            light.inner_angle = j.at("ang")[0].get<float>();
            light.outer_angle = j.at("ang")[1].get<float>();
        }
    }
}

void ShooterKit::decals() {
    if (level_.at("calcos").empty()) return;
    ecs::Entity root = b.world.create("Calcomanias");
    for (const auto& j : level_.at("calcos")) {
        const std::string texture = j.at("t");
        ecs::Entity e = b.world.create(texture.empty() ? std::string("Charco") : std::filesystem::path(texture).stem().string(), root);
        // La caja proyecta hacia abajo por su Y local: Y = normal de la superficie y Z = la vertical de la imagen.
        const Vec3 n = core::normalize(vec(j.at("n")));
        const float turn = j.at("g").get<float>() * 0.01745329f;
        const Vec3 reference = std::abs(n.y) > 0.9f ? Vec3{0.0f, 0.0f, -1.0f} : Vec3{0.0f, 1.0f, 0.0f};
        Vec3 up = core::normalize(reference - n * core::dot(reference, n));
        const Vec3 side = core::cross(up, n);
        up = up * std::cos(turn) + side * std::sin(turn);
        // La parte de arriba de la imagen va en +Z: vista de frente es un eje en
        // espejo (la escala X sale negativa), o los letreros se leerian al reves.
        const Vec3 z = up;
        const Vec3 x = core::cross(up, n);
        const Vec3 position = vec(j.at("p"));
        const float size[3] = {j.at("m")[0].get<float>(), j.at("h").get<float>(), j.at("m")[1].get<float>()};
        const Vec3 axes[3] = {x, n, z};
        core::Mat4 m = core::Mat4::identity();
        for (int c = 0; c < 3; ++c) {
            m.m[c][0] = axes[c].x * size[c];
            m.m[c][1] = axes[c].y * size[c];
            m.m[c][2] = axes[c].z * size[c];
        }
        m.m[3][0] = position.x;
        m.m[3][1] = position.y;
        m.m[3][2] = position.z;
        e.setWorldMatrix(m);
        ecs::Decal& d = e.add<ecs::Decal>();
        d.type = static_cast<ecs::DecalType>(j.value("tipo", 0));
        d.texture = texture;
        d.color = vec(j.at("color"));
        d.opacity = j.at("op").get<float>();
        d.metallic = number(j, "met", 0.0f);
        d.normal_texture = j.value("normal", std::string());
        d.max_angle = number(j, "angulo", d.max_angle);
        d.edge_softness = number(j, "borde", d.edge_softness);
        if (j.contains("rug")) {
            d.roughness = j["rug"].get<float>();
            d.roughness_amount = 1.0f;
        }
    }
}

void ShooterKit::probes() {
    if (level_.at("sondas").empty()) return;
    ecs::Entity root = b.world.create("Sondas de reflejos");
    // Con el mismo UUID siempre: los cubos ya horneados (Scenes/Main.crrefl) son de esas entidades.
    std::uint64_t index = 0;
    for (const auto& j : level_.at("sondas")) {
        ecs::Entity e = b.world.create(j.at("n").get<std::string>(), root, Uuid{0x506c616e74696c6cull, 0x8000000000000000ull | ++index});
        e.setLocalPosition(vec(j.at("p")));
        lighting::ReflectionProbeBox& probe = e.add<lighting::ReflectionProbeBox>();
        probe.size = vec(j.at("m"));
        probe.priority = j.at("pri").get<int>();
        probe.blend_distance = j.at("mez").get<float>();
    }
}

void ShooterKit::environment() {
    // Sol, cielo y post-proceso: los componentes van tal cual en nivel.json, con los campos del Inspector.
    for (const auto& j : level_.at("ambiente")) {
        ecs::Entity e = b.world.create(j.at("n").get<std::string>());
        if (j.contains("p")) e.setLocalPosition(vec(j["p"]));
        if (j.contains("r")) e.setLocalEulerDegrees(vec(j["r"]));
        for (const auto& [component, fields] : j.at("c").items()) {
            std::string error;
            if (!ecs::componentFromJson(b.world, e, component, fields.dump(), &error)) {
                throw std::runtime_error("nivel.json: " + component + " de " + e.name() + ": " + error);
            }
        }
    }
}

void ShooterKit::level() {
    environment();
    levelMaterials();
    shell();
    props();
    lights();
    decals();
    probes();
    if (level_.contains("nav")) {
        ecs::Entity nav = b.world.create("Zona navegable");
        nav.setWorldPosition(vec(level_["nav"].at("p")));
        nav.add<navigation::NavMeshBounds>().size = vec(level_["nav"].at("m"));
    }
}

// --- Ajustes del proyecto -------------------------------------------------------------

void ShooterKit::projectSettings() {
    std::vector<std::string> tags = ecs::defaultTags();
    for (const char* tag : {"Hormigon", "Metal", "Madera", "Tierra", "Cristal", "Plastico", "Goma", "Carne", "Enemigo", "Cobertura"}) {
        if (std::find(tags.begin(), tags.end(), tag) == tags.end()) tags.emplace_back(tag);
    }
    ecs::saveTags(b.project.settingsFolder() / "Tags.json", tags);

    physics::PhysicsSettings settings;
    settings.layer_names[kLayerPlayer] = "Jugador";
    settings.layer_names[kLayerEnemy] = "Enemigos";
    settings.layer_names[kLayerWeapon] = "Arma";
    settings.layer_names[kLayerGlass] = "Cristales";
    settings.layer_names[kLayerProp] = "Sueltos";
    settings.layer_names[kLayerRagdoll] = "Caidos";
    settings.setLayersCollide(kLayerRagdoll, kLayerPlayer, false);  // los caidos no estorban al andar
    settings.setLayersCollide(kLayerRagdoll, kLayerEnemy, false);
    physics::savePhysicsSettings(b.project.settingsFolder() / "Physics.json", settings);

    // Puertas de 1,1 m: con las celdas de 15 cm de siempre no cabia nadie.
    navigation::NavigationSettings nav;
    nav.agent_radius = 0.30f;
    nav.cell_size = 0.10f;
    nav.cell_height = 0.08f;
    nav.tile_size = 96;
    navigation::saveNavigationSettings(b.project.settingsFolder() / "Navigation.json", nav);
}

}  // namespace cramion::editor::templates
