// Componentes de navegacion y ajustes del proyecto (Navigation.json). El
// sistema (Recast/Detour) esta en NavigationSystem.cpp.

#include "CramionCore/navigation/Navigation.h"
#include <CramionFX/core/Vfs.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <fstream>
#include <type_traits>

namespace cramion::navigation {

using ecs::FloatRange;
using ecs::Vec3Kind;

void NavMeshBounds::reflect(ecs::PropertyVisitor& v) {
    v.field({"size", "Tamano", "Medidas del volumen (m); la malla solo se genera dentro"}, size, Vec3Kind::Scale);
}

void NavModifier::reflect(ecs::PropertyVisitor& v) {
    // "Area del proyecto" va al final: los nombres se guardan en la escena.
    static constexpr std::array<const char*, 3> kAreas = {"Bloquear", "Evitar", "Area del proyecto"};
    v.field({"size", "Tamano", "Medidas de la caja (m)"}, size, Vec3Kind::Scale);
    ecs::enumField(v, {"area", "Zona",
                       "Bloquear: sin navegacion. Evitar: mas cara (se rodea si se puede). Area del proyecto: la de "
                       "Area (su coste, y los agentes que no la pisan la rodean)"},
                   area, kAreas);
    if (v.wantsAllFields() || area == NavArea::Custom) {
        v.field({"area_name", "Area", "Nombre del area del proyecto (Ventana > Navegacion > Areas)"}, area_name);
    }
}

void NavAreaOverride::reflect(ecs::PropertyVisitor& v) {
    v.field({"area", "Area", "Suelo, Evitar o una del proyecto"}, area);
    v.field({"walkable", "Se puede pisar", "Desmarcado: el agente nunca la pisa (la rodea o no llega)"}, walkable);
    v.field({"cost", "Coste", "Coste por metro para este agente (-1 = el del proyecto)"}, cost,
            FloatRange{-1.0f, 1000.0f, 0.05f, "%.2f"});
}

void NavAgent::reflect(ecs::PropertyVisitor& v) {
    v.field({"speed", "Velocidad"}, speed, FloatRange{0.0f, 50.0f, 0.05f, "%.2f m/s"});
    v.field({"acceleration", "Aceleracion"}, acceleration, FloatRange{0.1f, 200.0f, 0.1f, "%.1f m/s2"});
    v.field({"stopping_distance", "Distancia de parada"}, stopping_distance, FloatRange{0.0f, 10.0f, 0.01f, "%.2f m"});
    v.field({"rotate_to_movement", "Girar hacia el movimiento"}, rotate_to_movement);
    v.field({"turn_speed", "Velocidad de giro"}, turn_speed, FloatRange{0.0f, 2000.0f, 1.0f, "%.0f°/s"});
    v.field({"base_offset", "Altura del pivote", "Metros del pivote sobre la malla (0 = pies)"}, base_offset,
            FloatRange{-5.0f, 5.0f, 0.01f, "%.2f m"});
    if (v.wantsAllFields() || v.beginGroup("Evitacion", false)) {
        v.field({"avoidance", "Esquivar agentes"}, avoidance);
        v.field({"radius", "Radio"}, radius, FloatRange{0.05f, 5.0f, 0.01f, "%.2f m"});
        v.field({"height", "Altura"}, height, FloatRange{0.1f, 10.0f, 0.01f, "%.2f m"});
        if (!v.wantsAllFields()) v.endGroup();
    }
    if (v.wantsAllFields() || v.beginGroup("Tipo y areas", false)) {
        v.field({"agent_type", "Tipo de agente",
                 "Tipo del proyecto (Ventana > Navegacion > Tipos de agente): usa su malla. Vacio = el principal"},
                agent_type);
        ecs::listField(v, {"areas", "Areas", "Costes propios y areas que no pisa"}, areas,
                       [](NavAreaOverride& o, ecs::PropertyVisitor& visitor) { o.reflect(visitor); });
        if (!v.wantsAllFields()) v.endGroup();
    }
}

void NavMeshLink::reflect(ecs::PropertyVisitor& v) {
    v.field({"start", "Inicio", "Punto de partida (local a la entidad)"}, start, Vec3Kind::Position);
    v.field({"end", "Fin", "Punto de llegada (local a la entidad)"}, end, Vec3Kind::Position);
    v.field({"width", "Ancho", "Se puede cruzar por cualquier punto de un tramo de este ancho (0 = un punto)"}, width,
            FloatRange{0.0f, 50.0f, 0.05f, "%.2f m"});
    v.field({"bidirectional", "En los dos sentidos", "Desmarcado: solo de Inicio a Fin (bajar de un muro)"},
            bidirectional);
    v.field({"area", "Area", "Area del enlace (vacio = Suelo): su coste y la mascara de los agentes"}, area);
    v.field({"cost", "Coste", "Coste por metro del enlace (-1 = el de su area)"}, cost,
            FloatRange{-1.0f, 1000.0f, 0.05f, "%.2f"});
}

void registerNavigationComponents() {
    ecs::ComponentRegistry& registry = ecs::ComponentRegistry::instance();
    if (registry.find("NavMeshBounds") == nullptr) {
        registry.registerComponent<NavMeshBounds>("NavMeshBounds", "Volumen de NavMesh", "Navegacion");
    }
    if (registry.find("NavModifier") == nullptr) {
        registry.registerComponent<NavModifier>("NavModifier", "Modificador de navegacion", "Navegacion");
    }
    if (registry.find("NavAgent") == nullptr) {
        registry.registerComponent<NavAgent>("NavAgent", "Agente de navegacion", "Navegacion");
    }
    if (registry.find("NavMeshLink") == nullptr) {
        registry.registerComponent<NavMeshLink>("NavMeshLink", "Enlace de navegacion", "Navegacion");
    }
}

// --- Ajustes ---------------------------------------------------------------------

namespace {

constexpr const char* kGroundName = "Suelo";
constexpr const char* kAvoidName = "Evitar";

bool sameAgentType(const NavAgentType& a, const NavAgentType& b) {
    return a.name == b.name && a.radius == b.radius && a.height == b.height && a.max_step_height == b.max_step_height &&
           a.max_slope == b.max_slope;
}

}  // namespace

bool NavigationSettings::sameGeometry(const NavigationSettings& o) const {
    if (agent_types.size() != o.agent_types.size() || areas.size() != o.areas.size()) return false;
    for (std::size_t i = 0; i < agent_types.size(); ++i) {
        if (!sameAgentType(agent_types[i], o.agent_types[i])) return false;
    }
    // Los nombres de las areas deciden que indice marca cada modificador.
    for (std::size_t i = 0; i < areas.size(); ++i) {
        if (areas[i].name != o.areas[i].name) return false;
    }
    return agent_radius == o.agent_radius && agent_height == o.agent_height && max_step_height == o.max_step_height &&
           max_slope == o.max_slope && cell_size == o.cell_size && cell_height == o.cell_height &&
           tile_size == o.tile_size && min_region_area == o.min_region_area &&
           detail_sample_distance == o.detail_sample_distance && detail_max_error == o.detail_max_error &&
           agent_name == o.agent_name;
}

NavAgentType NavigationSettings::agentType(int index) const {
    if (index > 0 && index <= static_cast<int>(agent_types.size())) return agent_types[static_cast<std::size_t>(index - 1)];
    NavAgentType t;
    t.name = agent_name;
    t.radius = agent_radius;
    t.height = agent_height;
    t.max_step_height = max_step_height;
    t.max_slope = max_slope;
    return t;
}

int NavigationSettings::findAgentType(std::string_view name) const {
    if (name.empty() || name == agent_name) return 0;
    for (std::size_t i = 0; i < agent_types.size(); ++i) {
        if (agent_types[i].name == name) return static_cast<int>(i) + 1;
    }
    return -1;
}

NavigationSettings NavigationSettings::forAgentType(int index) const {
    NavigationSettings s = *this;
    const NavAgentType t = agentType(index);
    s.agent_radius = t.radius;
    s.agent_height = t.height;
    s.max_step_height = t.max_step_height;
    s.max_slope = t.max_slope;
    return s;
}

int NavigationSettings::findArea(std::string_view name) const {
    if (name.empty() || name == kGroundName) return kNavAreaGround;
    if (name == kAvoidName) return kNavAreaAvoid;
    for (std::size_t i = 0; i < areas.size() && static_cast<int>(i) + kNavFirstProjectArea < kNavAreaCount; ++i) {
        if (!areas[i].name.empty() && areas[i].name == name) return static_cast<int>(i) + kNavFirstProjectArea;
    }
    return -1;
}

std::string NavigationSettings::areaName(int index) const {
    if (index == kNavAreaGround) return kGroundName;
    if (index == kNavAreaAvoid) return kAvoidName;
    const int i = index - kNavFirstProjectArea;
    if (i >= 0 && i < static_cast<int>(areas.size())) return areas[static_cast<std::size_t>(i)].name;
    return {};
}

float NavigationSettings::areaCost(int index) const {
    if (index == kNavAreaGround) return 1.0f;
    if (index == kNavAreaAvoid) return std::max(1.0f, avoid_cost);
    const int i = index - kNavFirstProjectArea;
    if (i >= 0 && i < static_cast<int>(areas.size())) return std::max(0.0f, areas[static_cast<std::size_t>(i)].cost);
    return 1.0f;
}

std::filesystem::path navMeshFile(const std::filesystem::path& scene_file) {
    if (scene_file.empty()) return {};
    std::filesystem::path p = scene_file;
    p.replace_extension(".crnav");
    return p;
}

namespace {

// Nombres del archivo <-> campos (los mismos en load y save).
template <typename Fn>
void forEachField(NavigationSettings& s, Fn&& fn) {
    fn("agent_radius", s.agent_radius);
    fn("agent_height", s.agent_height);
    fn("max_step_height", s.max_step_height);
    fn("max_slope", s.max_slope);
    fn("cell_size", s.cell_size);
    fn("cell_height", s.cell_height);
    fn("tile_size", s.tile_size);
    fn("min_region_area", s.min_region_area);
    fn("detail_sample_distance", s.detail_sample_distance);
    fn("detail_max_error", s.detail_max_error);
    fn("avoid_cost", s.avoid_cost);
    fn("max_agents", s.max_agents);
    fn("runtime_generation", s.runtime_generation);
    fn("build_threads", s.build_threads);
}

float number(const nlohmann::json& j, const char* key, float fallback) {
    const auto it = j.find(key);
    return it != j.end() && it->is_number() ? it->get<float>() : fallback;
}

}  // namespace

bool loadNavigationSettings(const std::filesystem::path& file, NavigationSettings& settings) {
    vfs::ifstream in(file, std::ios::binary);
    if (!in) return false;
    nlohmann::json json = nlohmann::json::parse(in, nullptr, false);
    if (json.is_discarded() || !json.is_object()) return false;
    forEachField(settings, [&](const char* key, auto& value) {
        const auto it = json.find(key);
        if (it == json.end()) return;
        using T = std::remove_reference_t<decltype(value)>;
        if constexpr (std::is_same_v<T, bool>) {
            if (it->is_boolean()) value = it->template get<bool>();
        } else {
            if (it->is_number()) value = it->template get<T>();
        }
    });
    // Valores con sentido aunque el archivo se editara a mano.
    settings.cell_size = std::max(settings.cell_size, 0.02f);
    settings.cell_height = std::max(settings.cell_height, 0.01f);
    settings.tile_size = std::clamp(settings.tile_size, 16, 256);
    settings.agent_radius = std::max(settings.agent_radius, 0.0f);
    settings.agent_height = std::max(settings.agent_height, settings.cell_height * 3.0f);
    settings.max_agents = std::clamp(settings.max_agents, 1, 4096);

    // 3.0: tipos de agente y areas (sin ellos, como antes).
    if (const auto it = json.find("agent_name"); it != json.end() && it->is_string() && !it->get<std::string>().empty()) {
        settings.agent_name = it->get<std::string>();
    }
    settings.agent_types.clear();
    if (const auto it = json.find("agent_types"); it != json.end() && it->is_array()) {
        for (const nlohmann::json& t : *it) {
            if (!t.is_object()) continue;
            NavAgentType type;
            type.name = t.value("name", std::string());
            if (type.name.empty() || settings.findAgentType(type.name) >= 0) continue;  // sin nombre o repetido
            type.radius = std::max(number(t, "radius", type.radius), 0.0f);
            type.height = std::max(number(t, "height", type.height), settings.cell_height * 3.0f);
            type.max_step_height = std::max(number(t, "max_step_height", type.max_step_height), 0.0f);
            type.max_slope = std::clamp(number(t, "max_slope", type.max_slope), 0.0f, 89.0f);
            settings.agent_types.push_back(std::move(type));
        }
    }
    settings.areas.clear();
    if (const auto it = json.find("areas"); it != json.end() && it->is_array()) {
        for (const nlohmann::json& a : *it) {
            if (static_cast<int>(settings.areas.size()) + kNavFirstProjectArea >= kNavAreaCount) break;
            if (!a.is_object()) continue;
            NavAreaType area;
            area.name = a.value("name", std::string());
            area.cost = std::max(number(a, "cost", area.cost), 0.0f);
            settings.areas.push_back(std::move(area));  // un hueco sin nombre se conserva (no mueve los indices)
        }
    }
    return true;
}

bool saveNavigationSettings(const std::filesystem::path& file, const NavigationSettings& settings) {
    nlohmann::json json = nlohmann::json::object();
    NavigationSettings copy = settings;
    forEachField(copy, [&](const char* key, auto& value) { json[key] = value; });
    // 3.0 (solo si se usan: un proyecto sin tipos ni areas guarda lo mismo que antes).
    if (settings.agent_name != NavigationSettings{}.agent_name) json["agent_name"] = settings.agent_name;
    if (!settings.agent_types.empty()) {
        nlohmann::json types = nlohmann::json::array();
        for (const NavAgentType& t : settings.agent_types) {
            types.push_back({{"name", t.name},
                             {"radius", t.radius},
                             {"height", t.height},
                             {"max_step_height", t.max_step_height},
                             {"max_slope", t.max_slope}});
        }
        json["agent_types"] = std::move(types);
    }
    if (!settings.areas.empty()) {
        nlohmann::json areas = nlohmann::json::array();
        for (const NavAreaType& a : settings.areas) areas.push_back({{"name", a.name}, {"cost", a.cost}});
        json["areas"] = std::move(areas);
    }
    std::error_code error;
    std::filesystem::create_directories(file.parent_path(), error);
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out << json.dump(2);
    return static_cast<bool>(out);
}

}  // namespace cramion::navigation
