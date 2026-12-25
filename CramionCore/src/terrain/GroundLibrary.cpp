#include "CramionCore/terrain/GroundLibrary.h"

#include <algorithm>
#include <filesystem>
#include <iostream>

namespace cramion::terrain {

namespace {

using core::Vec3;

constexpr std::array<const char*, 3> kGroundFiles = {"_Color.jpg", "_Normal.jpg", "_Mapas.jpg"};

GroundLayerPick pick(const char* name, const char* first, const char* second, float amount, Vec3 tint = Vec3{1.0f, 1.0f, 1.0f}) {
    return GroundLayerPick{name, first, second, amount, tint};
}

}  // namespace

const std::vector<GroundMaterial>& groundMaterials() {
    // id, nombre, familia, metros, relieve, normal, estratos, color medio.
    static const std::vector<GroundMaterial> materials = {
        {"Hierba", "Hierba corta", "Hierba", 2.1f, 0.03f, 1.0f, 0.0f, Vec3{0.416f, 0.431f, 0.286f}},
        {"HierbaRala", "Hierba rala", "Hierba", 2.0f, 0.03f, 1.0f, 0.0f, Vec3{0.451f, 0.443f, 0.329f}},
        {"HierbaSeca", "Hierba seca", "Hierba", 2.0f, 0.03f, 1.0f, 0.0f, Vec3{0.569f, 0.498f, 0.365f}},
        {"Hojarasca", "Hojarasca de pino", "Bosque", 1.5f, 0.035f, 1.0f, 0.0f, Vec3{0.42f, 0.325f, 0.235f}},
        {"MusgoHojas", "Musgo con hojas", "Bosque", 2.5f, 0.04f, 1.0f, 0.0f, Vec3{0.337f, 0.325f, 0.196f}},
        {"TierraRamas", "Tierra con ramas y hojas", "Bosque", 2.0f, 0.03f, 1.0f, 0.0f, Vec3{0.451f, 0.373f, 0.267f}},
        {"Tierra", "Tierra suelta", "Tierra", 1.3f, 0.035f, 1.0f, 0.0f, Vec3{0.404f, 0.318f, 0.227f}},
        {"TierraPiedras", "Tierra con piedras", "Tierra", 2.0f, 0.035f, 1.0f, 0.0f, Vec3{0.518f, 0.451f, 0.384f}},
        {"TierraLajas", "Tierra con lajas", "Tierra", 3.15f, 0.04f, 1.0f, 0.0f, Vec3{0.42f, 0.365f, 0.298f}},
        {"Camino", "Camino pisado", "Tierra", 3.0f, 0.012f, 1.0f, 0.0f, Vec3{0.463f, 0.396f, 0.31f}},
        {"Barro", "Barro", "Tierra", 1.3f, 0.035f, 0.75f, 0.0f, Vec3{0.302f, 0.255f, 0.204f}},
        {"TierraSeca", "Tierra clara con piedras", "Tierra", 4.0f, 0.03f, 1.0f, 0.0f, Vec3{0.596f, 0.486f, 0.365f}},
        {"Grava", "Pedrera", "Piedras", 2.0f, 0.06f, 1.0f, 0.0f, Vec3{0.525f, 0.498f, 0.451f}},
        {"Canto", "Canto rodado", "Piedras", 3.6f, 0.05f, 1.0f, 0.0f, Vec3{0.486f, 0.486f, 0.478f}},
        {"Roca", "Roca gris en capas", "Roca", 4.0f, 0.08f, 1.1f, 0.35f, Vec3{0.518f, 0.506f, 0.49f}},
        {"RocaMaciza", "Roca maciza", "Roca", 2.4f, 0.06f, 1.1f, 0.2f, Vec3{0.553f, 0.522f, 0.471f}},
        {"RocaMusgo", "Roca con musgo y liquen", "Roca", 3.0f, 0.05f, 1.1f, 0.2f, Vec3{0.4f, 0.4f, 0.345f}},
        {"RocaClara", "Roca caliza", "Roca", 1.8f, 0.05f, 1.1f, 0.3f, Vec3{0.663f, 0.627f, 0.576f}},
        {"RocaRoja", "Roca roja", "Roca", 2.7f, 0.06f, 1.1f, 0.4f, Vec3{0.522f, 0.404f, 0.322f}},
        {"Arenisca", "Arenisca en bancos", "Roca", 3.2f, 0.12f, 1.1f, 0.5f, Vec3{0.557f, 0.424f, 0.31f}},
        {"RocaOscura", "Roca volcánica", "Roca", 4.0f, 0.08f, 1.1f, 0.3f, Vec3{0.325f, 0.322f, 0.314f}},
        {"Ceniza", "Ceniza volcánica", "Volcán", 1.5f, 0.035f, 1.0f, 0.0f, Vec3{0.31f, 0.294f, 0.282f}},
        {"CenizaPiedras", "Ceniza con escoria", "Volcán", 3.0f, 0.04f, 1.0f, 0.0f, Vec3{0.361f, 0.341f, 0.31f}},
        {"Arena", "Arena lisa", "Arena", 3.5f, 0.012f, 1.0f, 0.0f, Vec3{0.714f, 0.639f, 0.506f}},
        {"ArenaPisada", "Arena pisada", "Arena", 2.0f, 0.02f, 1.0f, 0.0f, Vec3{0.71f, 0.647f, 0.506f}},
        {"ArenaMojada", "Arena mojada", "Arena", 1.8f, 0.01f, 1.0f, 0.0f, Vec3{0.494f, 0.443f, 0.353f}},
        {"Nieve", "Nieve", "Nieve", 2.5f, 0.04f, 1.0f, 0.0f, Vec3{0.902f, 0.914f, 0.929f}},
        {"NieveRota", "Nieve a medio derretir", "Nieve", 2.0f, 0.05f, 1.0f, 0.0f, Vec3{0.698f, 0.698f, 0.682f}},
    };
    return materials;
}

const GroundMaterial* findGroundMaterial(std::string_view id) {
    for (const GroundMaterial& material : groundMaterials()) {
        if (id == material.id) return &material;
    }
    return nullptr;
}

const std::vector<GroundSet>& groundSets() {
    static const std::vector<GroundSet> sets = [] {
        std::vector<GroundSet> list;

        GroundSet s;
        s.id = "templado";
        s.name = "Templado";
        s.help = "Prado, hojarasca, tierra con piedras y roca gris con musgo.";
        s.layers = {pick("Hierba", "Hierba", "HierbaRala", 0.4f),        pick("Hierba seca", "HierbaSeca", "Hojarasca", 0.45f),
                    pick("Tierra", "Tierra", "TierraPiedras", 0.45f),    pick("Roca", "Roca", "RocaMusgo", 0.3f),
                    pick("Arena", "Arena", "ArenaPisada", 0.4f),         pick("Grava", "Grava", "TierraLajas", 0.35f),
                    pick("Nieve", "Nieve", "NieveRota", 0.22f),          pick("Barro", "Barro", "MusgoHojas", 0.35f)};
        list.push_back(s);

        s = GroundSet{};
        s.id = "mediterraneo";
        s.name = "Mediterráneo seco";
        s.help = "Hierba agostada, matorral con ramas, tierra clara y roca caliza.";
        s.layers = {pick("Hierba seca", "HierbaSeca", "HierbaRala", 0.3f),   pick("Matorral", "TierraRamas", "TierraPiedras", 0.4f),
                    pick("Tierra", "TierraSeca", "TierraPiedras", 0.4f),     pick("Roca caliza", "RocaClara", "RocaMaciza", 0.45f),
                    pick("Arena", "Arena", "ArenaPisada", 0.4f),             pick("Grava", "Grava", "TierraLajas", 0.4f),
                    pick("Nieve", "Nieve", "NieveRota", 0.4f),               pick("Barro", "Barro", "Tierra", 0.4f)};
        s.grass_base = Vec3{0.24f, 0.22f, 0.10f};
        s.grass_tip = Vec3{0.46f, 0.41f, 0.21f};
        s.grass_dry = Vec3{0.58f, 0.50f, 0.29f};
        s.grass_amount = 0.6f;
        s.dry = 0.45f;
        list.push_back(s);

        s = GroundSet{};
        s.id = "montana";
        s.name = "Montaña y nieve";
        s.help = "Pasto ralo, lajas sueltas, pedreras, roca gris y nieve.";
        s.layers = {pick("Hierba", "HierbaRala", "MusgoHojas", 0.3f),        pick("Hierba seca", "HierbaSeca", "TierraLajas", 0.45f),
                    pick("Tierra", "TierraLajas", "TierraPiedras", 0.4f),    pick("Roca", "Roca", "RocaMaciza", 0.4f),
                    pick("Arena y canto", "Canto", "Arena", 0.35f),          pick("Grava", "Grava", "Canto", 0.35f),
                    pick("Nieve", "Nieve", "NieveRota", 0.25f),              pick("Barro", "Barro", "MusgoHojas", 0.4f)};
        s.grass_base = Vec3{0.16f, 0.20f, 0.08f};
        s.grass_tip = Vec3{0.32f, 0.37f, 0.16f};
        s.grass_amount = 0.75f;
        list.push_back(s);

        s = GroundSet{};
        s.id = "volcanico";
        s.name = "Volcánico";
        s.help = "Ceniza, escoria, coladas de roca negra y arena oscura. Sin hierba.";
        // (Ceniza y escoria de basalto: mas oscuras que las de las fotos.)
        s.layers = {pick("Ceniza", "Ceniza", "CenizaPiedras", 0.45f, Vec3{0.78f, 0.78f, 0.82f}),
                    pick("Ceniza con piedras", "CenizaPiedras", "MusgoHojas", 0.22f, Vec3{0.78f, 0.77f, 0.79f}),
                    pick("Tierra de ceniza", "CenizaPiedras", "Ceniza", 0.4f, Vec3{0.84f, 0.8f, 0.79f}),
                    pick("Roca negra", "RocaOscura", "RocaMusgo", 0.14f, Vec3{0.78f, 0.78f, 0.81f}),
                    pick("Arena negra", "ArenaPisada", "Arena", 0.35f, Vec3{0.38f, 0.40f, 0.46f}),
                    pick("Grava volcánica", "CenizaPiedras", "Ceniza", 0.3f, Vec3{0.8f, 0.79f, 0.81f}),
                    pick("Nieve", "Nieve", "NieveRota", 0.4f),
                    pick("Barro", "Barro", "Ceniza", 0.45f, Vec3{0.78f, 0.79f, 0.83f})};
        s.grass = false;
        list.push_back(s);

        s = GroundSet{};
        s.id = "desierto";
        s.name = "Desierto";
        s.help = "Arena, llanos de tierra con piedras y paredes de arenisca. Sin hierba ni nieve.";
        s.layers = {pick("Arena", "ArenaPisada", "Arena", 0.45f),            pick("Suelo de piedras", "TierraSeca", "TierraPiedras", 0.35f),
                    pick("Tierra", "TierraSeca", "Camino", 0.4f),            pick("Roca arenisca", "Arenisca", "RocaRoja", 0.45f),
                    pick("Arena de playa", "Arena", "ArenaPisada", 0.4f),    pick("Grava", "TierraPiedras", "Grava", 0.35f),
                    pick("Roca roja", "RocaRoja", "TierraSeca", 0.4f),       pick("Barro", "Camino", "Barro", 0.35f)};
        s.grass = false;
        s.dry = 0.45f;
        list.push_back(s);

        s = GroundSet{};
        s.id = "costa";
        s.name = "Costa";
        s.help = "Hierba de costa, dunas, cantos rodados, roca clara y arena mojada en la orilla.";
        s.layers = {pick("Hierba", "Hierba", "HierbaSeca", 0.35f),           pick("Hierba de dunas", "HierbaRala", "ArenaPisada", 0.4f),
                    pick("Tierra", "TierraPiedras", "Tierra", 0.4f),         pick("Roca", "RocaClara", "Roca", 0.4f),
                    pick("Arena", "Arena", "ArenaPisada", 0.4f),             pick("Grava", "Canto", "Grava", 0.4f),
                    pick("Nieve", "Nieve", "NieveRota", 0.4f),               pick("Arena mojada", "ArenaMojada", "", 0.0f)};
        s.grass_base = Vec3{0.17f, 0.21f, 0.08f};
        s.grass_tip = Vec3{0.36f, 0.40f, 0.17f};
        s.grass_amount = 0.8f;
        s.wet_shore = true;
        list.push_back(s);
        return list;
    }();
    return sets;
}

const GroundSet* findGroundSet(std::string_view id) {
    for (const GroundSet& set : groundSets()) {
        if (id == set.id) return &set;
    }
    return nullptr;
}

void applyGroundMaterial(TerrainLayer& layer, const GroundMaterial& material, const std::string& texture_folder, bool second) {
    const std::string base = texture_folder.empty() ? std::string{} : texture_folder + "/" + material.id;
    const auto file = [&base](std::size_t i) { return base.empty() ? std::string{} : base + kGroundFiles[i]; };
    if (second) {
        layer.second_albedo = file(0);
        layer.second_normal = file(1);
        layer.second_surface = file(2);
        layer.second_tiling = material.tiling;
        return;
    }
    layer.albedo = file(0);
    layer.normal = file(1);
    layer.surface_map = file(2);
    layer.height_map.clear();
    layer.height_from_alpha = false;
    layer.tiling = material.tiling;
    layer.relief = material.relief;
    layer.normal_strength = material.normal;
    layer.roughness = base.empty() ? 0.9f : 1.0f;  // (la de la foto, tal cual)
    layer.metallic = 0.0f;
    layer.triplanar = material.strata > 0.0f;
    layer.strata = material.strata;
}

std::vector<TerrainLayer> groundLayers(const GroundSet& set, const std::string& texture_folder) {
    std::vector<TerrainLayer> layers;
    for (const GroundLayerPick& pick : set.layers) {
        TerrainLayer layer;
        layer.name = pick.name;
        layer.tint = pick.tint;
        if (const GroundMaterial* material = findGroundMaterial(pick.first)) {
            applyGroundMaterial(layer, *material, texture_folder);
            if (texture_folder.empty()) {
                layer.tint = Vec3{pick.tint.x * material->color.x, pick.tint.y * material->color.y, pick.tint.z * material->color.z};
            }
        }
        const GroundMaterial* second = findGroundMaterial(pick.second);
        if (second != nullptr && !texture_folder.empty()) {
            applyGroundMaterial(layer, *second, texture_folder, true);
            layer.second_amount = std::clamp(pick.amount, 0.0f, 1.0f);
        }
        layers.push_back(std::move(layer));
    }
    return layers;
}

bool groundKeepsPattern(const TerrainLayer& layer) {
    if (layer.no_repeat < 1.0f) return false;
    const std::size_t slash = layer.albedo.find_last_of("/\\");
    std::string text = layer.name + " " + (slash == std::string::npos ? layer.albedo : layer.albedo.substr(slash + 1));
    for (char& c : text) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    // (Cortadas donde podria haber una tilde.)
    for (const char* word : {"adoqu", "empedrad", "baldos", "losa", "loseta", "ladrillo", "tablon", "tabl\xc3\xb3n", "tablas", "entablad", "parquet", "tarima", "mosaico",
                             "azulejo", "cobble", "paving", "pavement", "brick", "plank", "mosaic"}) {
        if (text.find(word) != std::string::npos) return true;
    }
    return false;
}

// (En UTF-8: path::string() falla con letras que no estan en la pagina de codigos.)
static std::string shownPath(const std::filesystem::path& file) {
    const std::u8string text = file.u8string();
    return std::string(text.begin(), text.end());
}

bool copyGroundMaterial(const GroundMaterial& material, const std::string& library, const std::string& folder) {
    const auto path = [](const std::string& text) {
        return std::filesystem::path(reinterpret_cast<const char8_t*>(text.c_str()));
    };
    std::error_code ec;
    std::filesystem::create_directories(path(folder), ec);
    bool ok = true;
    for (const char* suffix : kGroundFiles) {
        const std::filesystem::path from = path(library) / (std::string(material.id) + suffix);
        const std::filesystem::path to = path(folder) / (std::string(material.id) + suffix);
        const std::uintmax_t wanted = std::filesystem::file_size(from, ec);
        if (ec) {
            std::cerr << "[Terreno] Falta en la biblioteca de suelos: " << shownPath(from) << "\n";
            return false;
        }
        // (La misma, ya copiada: no se toca y el proyecto no la reimporta.)
        const std::uintmax_t there = std::filesystem::file_size(to, ec);
        if (!ec && there == wanted) continue;
        if (!std::filesystem::copy_file(from, to, std::filesystem::copy_options::overwrite_existing, ec) || ec) {
            std::cerr << "[Terreno] No se pudo copiar " << shownPath(to) << ": " << ec.message() << "\n";
            ok = false;
        }
    }
    return ok;
}

bool copyGroundTextures(const GroundSet& set, const std::string& library, const std::string& folder) {
    std::error_code ec;
    if (library.empty() || !std::filesystem::is_directory(std::filesystem::path(reinterpret_cast<const char8_t*>(library.c_str())), ec)) {
        std::cerr << "[Terreno] No esta la biblioteca de suelos: " << (library.empty() ? "(sin carpeta)" : library) << "\n";
        return false;
    }
    bool ok = true;
    for (const GroundLayerPick& pick : set.layers) {
        for (const std::string* id : {&pick.first, &pick.second}) {
            if (id->empty()) continue;
            const GroundMaterial* material = findGroundMaterial(*id);
            ok = material != nullptr && copyGroundMaterial(*material, library, folder) && ok;
        }
    }
    return ok;
}

}  // namespace cramion::terrain
