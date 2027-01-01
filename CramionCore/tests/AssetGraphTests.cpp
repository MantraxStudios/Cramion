// Pruebas del grafo de dependencias de los assets (ROADMAP 3.2/3.5, tanda
// 3.0 "v3-assets"), en consola y sin GPU: un proyecto sintetico en una
// carpeta temporal con escenas, prefabs, materiales, texturas, audio,
// scripts, Visual Scripts, terreno por teselas, un cielo .crdata y ajustes.
//
//   - dependencias directas (UUID, ruta, carpeta, hermanos, codigo, nombre,
//     original) y referencias rotas;
//   - indice inverso (quien usa X);
//   - lo que sale al exportar "solo lo usado" y su informe;
//   - borrado peligroso (alguien de fuera usa lo que se borra);
//   - actualizacion incremental (archivo cambiado, nuevo, borrado);
//   - cache: lo que cambio con el editor cerrado (y lo que no);
//   - que recargar en caliente segun quien usa cada archivo;
//   - lo de la revision: carpeta y prefab del mismo nombre, la carpeta
//     "textures" de un mundo de bloques, los .crclipmeta, los ajustes del
//     editor fuera de las raices, los archivos del reproductor, rutas con
//     otras mayusculas y una cache con un campo de otro tipo.
//   - el indice de AssetDatabase (setIndexFile, writeIndex): da lo mismo que
//     abrir los archivos y solo abre los que cambiaron.
#include "CramionCore/asset/AssetDatabase.h"
#include "CramionCore/asset/AssetDependencies.h"
#include "asset/CrData.h"  // interna de CramionAssets (src/asset)

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using namespace cramion;
using namespace cramion::assets;

namespace {

int failures = 0;
void check(bool ok, const std::string& what) {
    std::printf("  %s %s\n", ok ? "OK   " : "FALLO", what.c_str());
    if (!ok) ++failures;
}

std::filesystem::path fromUtf8(const std::string& text) { return std::filesystem::path(std::u8string(text.begin(), text.end())); }

void write(const std::filesystem::path& root, const std::string& relative, const std::string& content) {
    const std::filesystem::path file = root / fromUtf8(relative);
    std::filesystem::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary | std::ios::trunc) << content;
}

// Mueve la fecha del archivo (los cambios "con el editor cerrado" no dependen
// de la resolucion del reloj del sistema de archivos).
void touch(const std::filesystem::path& root, const std::string& relative, int seconds) {
    const std::filesystem::path file = root / fromUtf8(relative);
    std::error_code ec;
    const auto now = std::filesystem::last_write_time(file, ec);
    std::filesystem::last_write_time(file, now + std::chrono::seconds(seconds), ec);
}

bool hasDependency(const std::vector<AssetDependency>& list, const std::string& path, DependencyKind kind) {
    return std::any_of(list.begin(), list.end(), [&](const AssetDependency& d) { return d.path == path && d.kind == kind; });
}
bool hasPath(const std::vector<AssetDependency>& list, const std::string& path) {
    return std::any_of(list.begin(), list.end(), [&](const AssetDependency& d) { return d.path == path; });
}
bool contains(const std::vector<std::string>& list, const std::string& value) {
    return std::find(list.begin(), list.end(), value) != list.end();
}
bool hasExternal(const std::vector<ExternalReference>& list, const std::string& user, const std::string& target) {
    return std::any_of(list.begin(), list.end(),
                       [&](const ExternalReference& r) { return r.user == user && r.target == target; });
}

std::string join(const std::vector<AssetDependency>& list) {
    std::string out;
    for (const AssetDependency& d : list) out += " " + d.path + "(" + dependencyKindName(d.kind) + ")";
    return out;
}

constexpr const char* kScene1 = "4b1c2d3e-0000-4000-8000-000000000001";
constexpr const char* kScene2 = "4b1c2d3e-0000-4000-8000-000000000002";
constexpr const char* kMenu = "4b1c2d3e-0000-4000-8000-000000000003";
constexpr const char* kPrefab = "4b1c2d3e-0000-4000-8000-000000000004";
constexpr const char* kMaterial = "4b1c2d3e-0000-4000-8000-000000000005";
constexpr const char* kSky = "4b1c2d3e-0000-4000-8000-000000000006";
constexpr const char* kMerchant = "4b1c2d3e-0000-4000-8000-000000000007";
constexpr const char* kShop = "4b1c2d3e-0000-4000-8000-000000000008";

void makeProject(const std::filesystem::path& project) {
    const std::filesystem::path a = project / "Assets";
    write(a, "Escenas/Nivel1.crscene",
          std::string("{\n  \"uuid\": \"") + kScene1 + "\",\n"
          "  \"sky\": \"" + kSky + "\",\n"
          "  \"entities\": [\n"
          "    {\"name\": \"Enemigo\", \"prefab\": \"" + kPrefab + "\"},\n"
          "    {\"name\": \"Suelo\", \"components\": {\"MeshRenderer\": {\"material\": \"" + kMaterial + "\"}}},\n"
          "    {\"name\": \"Terreno\", \"components\": {\"TerrainGrid\": {\"folder\": \"Terreno/Mundo\"}}},\n"
          "    {\"name\": \"Oleadas\", \"components\": {\"Spawner\": {\"data_folder\": \"Datos\"}}},\n"
          "    {\"name\": \"Musica\", \"components\": {\"AudioSource\": {\"clip\": \"Audio/musica.ogg\"}}},\n"
          "    {\"name\": \"Voz\", \"components\": {\"AudioSource\": {\"clip\": \"Audio\\\\canci\xC3\xB3n final.wav\"}}},\n"
          "    {\"name\": \"Roto\", \"components\": {\"AudioSource\": {\"clip\": \"Audio/no_existe.wav\"}}}\n"
          "  ]\n}\n");
    write(a, "Escenas/Nivel1.crbake", std::string("CRBAKE\x01\x02\x03", 9));
    write(a, "Escenas/Nivel1.cells/celda_0_0.crcell", "{\"entities\": []}");
    write(a, "Escenas/Nivel2.crscene", std::string("{\"uuid\": \"") + kScene2 + "\", \"entities\": []}\n");
    // Solo nombra Nivel1 como nombre de entidad: no es una referencia.
    write(a, "Escenas/Menu.crscene",
          std::string("{\"uuid\": \"") + kMenu + "\", \"entities\": [{\"name\": \"Nivel1\", \"tag\": \"Enemigo\"}]}\n");
    write(a, "Prefabs/Enemigo.crprefab",
          std::string("{\"uuid\": \"") + kPrefab + "\", \"entities\": [{\"name\": \"Cuerpo\", \"components\": "
          "{\"AudioSource\": {\"clip\": \"Audio/golpe.wav\"}}}]}\n");
    write(a, "Prefabs/Enemigo.crgraph", "{\"nodes\": [{\"type\": \"PlaySound\", \"value\": \"Audio/grito.wav\"}]}\n");
    write(a, "Materiales/Piedra.crmat",
          std::string("{\"uuid\": \"") + kMaterial + "\", \"albedo\": \"Texturas/piedra.png\", \"shader\": \"Shaders/roca.crshader\"}\n");
    write(a, "Shaders/roca.crshader", "#include \"comun.glsl\"\nvoid surface() {}\n");
    write(a, "Shaders/comun.glsl", "float luz() { return 1.0; }\n");
    write(a, "Texturas/piedra.png", std::string(2048, 'p'));
    write(a, "Texturas/piedra.png.meta", "{}");
    write(a, "Texturas/sin_usar.png", std::string(4096, 's'));
    write(a, "Texturas/hoja.png", std::string(1024, 'h'));
    write(a, "Texturas/hoja.png.crsprite", "{\"frames\": []}");
    write(a, "Audio/musica.ogg", std::string(3000, 'm'));
    write(a, "Audio/canci\xC3\xB3n final.wav", std::string(100, 'c'));
    write(a, "Audio/golpe.wav", std::string(100, 'g'));
    write(a, "Audio/grito.wav", std::string(100, 'r'));
    write(a, "Audio/disparo.ogg", std::string(100, 'd'));
    write(a, "Scripts/Jugador.cpp",
          "#include \"Comun.h\"\n#include <cramion/Api.h>\n"
          "void Jugador::start() {\n"
          "    Scene::load(\"Nivel2\");\n"
          "    Audio::play(\"Audio/disparo.ogg\");\n"
          "    sprite = \"Texturas/hoja.png\";\n"
          "    texto = \"Hola, mundo\";\n"
          "    Dialogue::start(\"Mercader\");\n"
          "}\n");
    write(a, "Scripts/Comun.h", "#pragma once\n");
    // Dialogos: el juego los busca por nombre o por ruta sin extension (findDialogue).
    write(a, "Dialogos/Mercader.crdialog",
          std::string("{\"uuid\": \"") + kMerchant + "\", \"nodes\": [{\"text\": \"Hola\", \"next_dialogue\": \"Dialogos/Tienda\"}]}\n");
    write(a, "Dialogos/Tienda.crdialog", std::string("{\"uuid\": \"") + kShop + "\", \"nodes\": []}\n");
    write(a, "Resources/Icono.png", std::string(500, 'i'));
    write(a, "Personajes/Resources/Cara.png", std::string(500, 'f'));
    write(a, "Viejo/basura.wav", std::string(10000, 'b'));
    write(a, "Terreno/Mundo/tile_0_0.crterrain", std::string(700, 't'));
    write(a, "Terreno/Mundo/tile_1_0.crterrain", std::string(700, 'u'));
    write(a, "Originales/cielo.hdr", std::string(800, 'H'));
    write(a, "UI/joystick.png", std::string(300, 'j'));
    write(a, "Datos/oleadas.csv", "enemigo,cantidad\nGoblin,3\n");
    // Un cielo importado (.crdata) cuyo original esta en Assets.
    crdata::Header header{};
    header.uuid = Uuid::parse(kSky);
    header.name = "cielo";
    header.source = crdata::utf8(a / "Originales" / "cielo.hdr");
    std::filesystem::create_directories(a / "Cielos");
    crdata::writeEnvironment(a / "Cielos" / "cielo.crdata", header, ".hdr", std::vector<std::uint8_t>(64, 7));
    // Ajustes del proyecto (fuera de Assets) que nombran un asset.
    write(project, "ProjectSettings/TouchInterface.json", "{\"joystick\": {\"image\": \"Assets/UI/joystick.png\"}}\n");
}

}  // namespace

// Lo mismo, en el mismo orden (sin los integrados).
std::string listed(const AssetDatabase& db, const std::filesystem::path& root) {
    std::string out;
    for (const AssetInfo& a : db.all()) {
        if (a.path.empty()) continue;
        const std::u8string path = a.path.lexically_relative(root).generic_u8string();
        const std::u8string source = a.source.generic_u8string();
        out += a.uuid.toString() + "|" + std::to_string(static_cast<int>(a.type)) + "|" + a.name + "|" +
               std::string(path.begin(), path.end()) + "|" + std::string(source.begin(), source.end()) + "|" +
               std::to_string(a.size_bytes) + "\n";
    }
    return out;
}

void testIndex(const std::filesystem::path& folder) {
    std::printf("El indice de AssetDatabase\n");
    std::error_code ec;
    std::filesystem::remove_all(folder, ec);
    const std::filesystem::path assets = folder / "Assets";
    const auto id = [](int i) { return Uuid{0x1234000000000000ull + static_cast<std::uint64_t>(i), 0x9ull}; };
    for (int i = 0; i < 90; ++i) {
        const std::string n = std::to_string(i);
        if (i % 3 == 0) {
            write(assets, "Materiales/Mat" + n + ".crmat", "{\"uuid\":\"" + id(i).toString() + "\",\"n\":" + n + "}");
        } else if (i % 3 == 1) {
            crdata::Header h;
            h.type = AssetType::Environment;
            h.uuid = id(i);
            h.name = "Cielo " + n;
            h.source = "C:/Cosas/Ca\xC3\xB1on " + n + ".hdr";
            std::filesystem::create_directories(assets / "Cielos");
            crdata::writeEnvironment(assets / "Cielos" / fromUtf8("Ca\xC3\xB1on " + n + ".crdata"), h, ".hdr", {1, 2, 3});
        } else {
            write(assets, "Clips/Clip" + n + ".cranim", "{\"uuid\":\"" + id(i).toString() + "\"}\nresto que no es JSON");
        }
    }
    write(assets, "Roto.crmat", "{\"uuid\":");
    // Una escena de mas de 1 MB: su UUID esta al final y dentro hay otros, comillas
    // escapadas y llaves en los textos.
    std::string big = "{\"entities\":[";
    for (int i = 0; i < 12000; ++i) {
        big += std::string(i > 0 ? "," : "") + "{\"uuid\":\"" + Uuid{7, static_cast<std::uint64_t>(i) + 1}.toString() +
               "\",\"name\":\"Uno \\\"}] \\\\\",\"v\":[1,2.5,{\"uuid\":\"no\"}]}";
    }
    big += "],\"name\":\"uuid\",\"uuid\":\"" + id(1000).toString() + "\",\"version\":3}\n";
    write(assets, "Escenas/Grande.crscene", big);
    write(assets, "Escenas/Cortada.crscene", big.substr(0, big.size() - 12));
    check(big.size() > (1u << 20), "la escena grande pasa de 1 MB");

    AssetDatabase plain;
    plain.open(assets);
    const std::string expected = listed(plain, assets);
    const std::size_t count = static_cast<std::size_t>(std::count(expected.begin(), expected.end(), '\n'));
    check(count == 91, "sin indice: 90 archivos y la escena (" + std::to_string(count) + ")");
    check(plain.find(id(1000)).has_value() && plain.find(id(1000))->name == "Grande", "la escena grande, por su UUID de fuera");

    const std::filesystem::path index = folder / "Library" / "AssetIndex.bin";
    AssetDatabase first;
    first.setIndexFile(index);
    first.open(assets);
    check(listed(first, assets) == expected && first.indexUse().known == 0 && std::filesystem::exists(index),
          "la primera vez se leen todos y se guarda");
    AssetDatabase second;
    second.setIndexFile(index);
    second.open(assets);
    check(listed(second, assets) == expected, "con el indice, lo mismo");
    check(second.indexUse().known == 91 && second.indexUse().read == 2, "y solo se abren los dos danados (" +
                                                                            std::to_string(second.indexUse().read) + ")");

    // Cambiado (mismo tamano, otra fecha), nuevo y borrado.
    write(assets, "Materiales/Mat0.crmat", "{\"uuid\":\"" + id(500).toString() + "\",\"n\":0}");
    touch(assets, "Materiales/Mat0.crmat", 5);
    write(assets, "Materiales/Nuevo.crmat", "{\"uuid\":\"" + id(501).toString() + "\"}");
    std::filesystem::remove(assets / "Materiales" / "Mat3.crmat", ec);
    AssetDatabase third;
    third.setIndexFile(index);
    third.open(assets);
    check(third.find(id(500)) && third.find(id(501)) && !third.find(id(0)) && !third.find(id(3)) &&
              third.indexUse().read == 4,
          "cambiado, nuevo y borrado: se abren los dos que toca");
    third.refresh();
    check(third.indexUse().read == 2, "y quedan apuntados");

    // El de un paquete: sin fechas.
    AssetDatabase now;
    now.open(assets);
    std::vector<std::pair<std::filesystem::path, std::string>> packed;
    for (const auto& e : std::filesystem::recursive_directory_iterator(assets)) {
        if (!e.is_regular_file()) continue;
        const std::u8string path = e.path().lexically_relative(assets).generic_u8string();
        packed.emplace_back(e.path(), std::string(path.begin(), path.end()));
    }
    const std::filesystem::path shipped = folder / "Paquete" / "AssetIndex.bin";
    check(AssetDatabase::writeIndex(shipped, packed), "writeIndex");
    touch(assets, "Materiales/Mat6.crmat", 50);
    const auto written = std::filesystem::last_write_time(shipped, ec);
    AssetDatabase game;
    game.setIndexFile(shipped, true);
    game.open(assets);
    check(listed(game, assets) == listed(now, assets) && game.indexUse().read == 2, "el del paquete vale con otras fechas");
    check(std::filesystem::last_write_time(shipped, ec) == written, "y no se escribe");

    // Danado o cortado: como si no estuviera.
    std::string bytes;
    {
        std::ifstream in(shipped, std::ios::binary);
        bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    for (int kind = 0; kind < 3; ++kind) {
        std::string bad = bytes;
        if (kind == 0) bad[bad.size() / 2] = static_cast<char>(bad[bad.size() / 2] ^ 0x20);
        if (kind == 1) bad.resize(bad.size() / 3);
        if (kind == 2) bad.clear();
        std::ofstream(shipped, std::ios::binary | std::ios::trunc) << bad;
        AssetDatabase again;
        again.setIndexFile(shipped, true);
        again.open(assets);
        check(listed(again, assets) == listed(now, assets) && again.indexUse().known == 0, "danado: se leen todos");
    }
    std::filesystem::remove_all(folder, ec);
}

int main() {
    const std::filesystem::path project = std::filesystem::temp_directory_path() / "cramion_asset_graph_test";
    std::error_code ec;
    std::filesystem::remove_all(project, ec);
    makeProject(project);
    const std::filesystem::path root = project / "Assets";
    const std::filesystem::path cache = project / "Library" / "AssetDependencies.json";

    AssetDatabase database;
    database.open(root);
    check(database.find(Uuid::parse(kSky)).has_value(), "la base de datos ve el cielo .crdata");
    check(database.find(Uuid::parse(kMerchant)).has_value(), "y los dialogos");

    std::printf("Grafo:\n");
    AssetDependencyGraph graph;
    graph.build(root, database, cache);
    check(graph.ready() && graph.fileCount() == 33, "33 archivos en el grafo (" + std::to_string(graph.fileCount()) + ")");
    check(!graph.changesSinceCache().any(), "sin cache: nada que contar como cambiado");
    check(graph.dirty(), "sin cache: hay que guardarla");

    const std::vector<AssetDependency> scene = graph.dependencies("Escenas/Nivel1.crscene");
    std::printf("    Nivel1:%s\n", join(scene).c_str());
    check(hasDependency(scene, "Prefabs/Enemigo.crprefab", DependencyKind::Uuid), "escena -> prefab por UUID");
    check(hasDependency(scene, "Materiales/Piedra.crmat", DependencyKind::Uuid), "escena -> material por UUID");
    check(hasDependency(scene, "Cielos/cielo.crdata", DependencyKind::Uuid), "escena -> cielo .crdata por UUID");
    check(hasDependency(scene, "Audio/musica.ogg", DependencyKind::Path), "escena -> audio por ruta");
    check(hasDependency(scene, "Audio/canci\xC3\xB3n final.wav", DependencyKind::Path), "escena -> audio con acento y '\\\\'");
    check(hasDependency(scene, "Terreno/Mundo/tile_0_0.crterrain", DependencyKind::Folder) &&
              hasDependency(scene, "Terreno/Mundo/tile_1_0.crterrain", DependencyKind::Folder),
          "escena -> teselas de terreno por carpeta");
    check(hasDependency(scene, "Datos/oleadas.csv", DependencyKind::Folder), "escena -> carpeta por su clave (data_folder)");
    check(hasDependency(scene, "Escenas/Nivel1.crbake", DependencyKind::Companion), "escena -> su .crbake");
    check(hasDependency(scene, "Escenas/Nivel1.cells/celda_0_0.crcell", DependencyKind::Companion), "escena -> sus celdas");
    check(!hasPath(scene, "Escenas/Nivel1.crscene"), "sin aristas a si misma");
    const AssetNode* scene_node = graph.node(std::string("Escenas/Nivel1.crscene"));
    check(scene_node != nullptr && scene_node->missing == std::vector<std::string>{"Audio/no_existe.wav"},
          "referencia rota: Audio/no_existe.wav");
    check(scene_node != nullptr && scene_node->uuid == Uuid::parse(kScene1), "la escena con su UUID");
    check(graph.node(Uuid::parse(kPrefab)) != nullptr && graph.node(Uuid::parse(kPrefab))->path == "Prefabs/Enemigo.crprefab",
          "buscar por UUID");

    const std::vector<AssetDependency> prefab = graph.dependencies("Prefabs/Enemigo.crprefab");
    check(hasDependency(prefab, "Audio/golpe.wav", DependencyKind::Path), "prefab -> audio");
    check(hasDependency(prefab, "Prefabs/Enemigo.crgraph", DependencyKind::Companion), "prefab -> su Blueprint .crgraph");
    check(hasDependency(graph.dependencies("Prefabs/Enemigo.crgraph"), "Audio/grito.wav", DependencyKind::Path),
          "Visual Script -> audio");
    const std::vector<AssetDependency> material = graph.dependencies("Materiales/Piedra.crmat");
    check(material.size() == 2 && hasDependency(material, "Texturas/piedra.png", DependencyKind::Path) &&
              hasDependency(material, "Shaders/roca.crshader", DependencyKind::Path),
          "material -> textura y shader");
    check(hasDependency(graph.dependencies("Shaders/roca.crshader"), "Shaders/comun.glsl", DependencyKind::Path),
          "shader -> #include junto a el");
    check(hasDependency(graph.dependencies("Texturas/piedra.png"), "Texturas/piedra.png.meta", DependencyKind::Companion),
          "imagen -> su .meta");
    check(hasDependency(graph.dependencies("Texturas/hoja.png"), "Texturas/hoja.png.crsprite", DependencyKind::Companion),
          "imagen -> sus ajustes de sprite");
    check(hasDependency(graph.dependencies("Cielos/cielo.crdata"), "Originales/cielo.hdr", DependencyKind::Source),
          ".crdata -> su original");
    const std::vector<AssetDependency> code = graph.dependencies("Scripts/Jugador.cpp");
    std::printf("    Jugador.cpp:%s\n", join(code).c_str());
    check(hasDependency(code, "Scripts/Comun.h", DependencyKind::Code), "script -> #include");
    check(hasDependency(code, "Audio/disparo.ogg", DependencyKind::Code), "script -> literal de audio");
    check(hasDependency(code, "Texturas/hoja.png", DependencyKind::Code), "script -> literal de textura");
    check(hasDependency(code, "Escenas/Nivel2.crscene", DependencyKind::Name), "script -> escena por nombre (heuristica)");
    check(hasDependency(code, "Dialogos/Mercader.crdialog", DependencyKind::Name), "script -> dialogo por nombre (heuristica)");
    check(hasDependency(graph.dependencies("Dialogos/Mercader.crdialog"), "Dialogos/Tienda.crdialog", DependencyKind::Path),
          "dialogo -> otro dialogo por su ruta sin extension");
    check(graph.node(std::string("Scripts/Jugador.cpp"))->missing.empty(), "las cabeceras del SDK no son referencias rotas");

    std::printf("Indice inverso:\n");
    const std::vector<AssetDependency> stone = graph.references("Texturas/piedra.png");
    check(stone.size() == 1 && stone[0].path == "Materiales/Piedra.crmat", "piedra.png la usa solo el material");
    check(graph.references("Escenas/Nivel1.crscene").empty(), "\"name\": \"Nivel1\" no cuenta como referencia");
    check(graph.references("Prefabs/Enemigo.crprefab").size() == 1, "el prefab lo usa una escena (\"tag\": \"Enemigo\" no)");
    check(hasDependency(graph.references("Audio/disparo.ogg"), "Scripts/Jugador.cpp", DependencyKind::Code),
          "disparo.ogg lo usa el script");
    check(graph.references("Viejo/basura.wav").empty(), "basura.wav: nadie");
    check(graph.references("escenas/nivel1.crbake").size() == 1 || graph.references("Escenas/Nivel1.crbake").size() == 1,
          ".crbake lo usa su escena");
    const std::vector<std::string> closure = graph.dependenciesRecursive({"Escenas/Nivel1.crscene"});
    check(contains(closure, "Shaders/comun.glsl") && contains(closure, "Audio/grito.wav") && contains(closure, "Texturas/piedra.png"),
          "recursivo: escena -> material -> shader -> include; prefab -> Blueprint -> audio");
    check(!contains(closure, "Originales/cielo.hdr"), "recursivo: sin los originales");
    check(contains(graph.dependenciesRecursive({"Escenas/Nivel1.crscene"}, true), "Originales/cielo.hdr"),
          "recursivo con originales si se piden");
    check(graph.isFolder("Texturas") && !graph.isFolder("Texturas/piedra.png"), "carpetas");
    check(graph.filesUnder("Terreno").size() == 2, "archivos de una carpeta");
    check(graph.relative(root / "Audio" / "golpe.wav") == "Audio/golpe.wav", "ruta absoluta -> relativa");
    check(graph.relative(std::filesystem::path("Assets/Audio/golpe.wav")) == "Audio/golpe.wav", "\"Assets/...\" -> relativa");
    check(graph.relative(project / "ProjectSettings" / "x.json").empty(), "fuera de Assets: vacia");
    {
        std::vector<std::string> missing;
        const std::vector<AssetDependency> text =
            graph.resolveText("{\"a\": \"Assets/UI/joystick.png\", \"b\": \"" + std::string(kMaterial) + "\", \"c\": \"UI/falta.png\"}", false, &missing);
        check(hasPath(text, "UI/joystick.png") && hasPath(text, "Materiales/Piedra.crmat") &&
                  missing == std::vector<std::string>{"UI/falta.png"},
              "resolveText (ajustes de fuera de Assets)");
    }

    std::printf("Exportar solo lo usado:\n");
    check(alwaysExportedFolder("Resources/Icono.png") && alwaysExportedFolder("Personajes/Resources/Cara.png") &&
              alwaysExportedFolder("Mods/a/b.png") && alwaysExportedFolder("TexturePacks/x/y.png") &&
              !alwaysExportedFolder("Recursos/x.png") && !alwaysExportedFolder("UI/Resourcesx/a.png"),
          "carpetas que siempre van");
    ExportRoots roots;
    // Una escena de la lista que ya no existe (renombrada): se avisa, no rompe nada.
    roots.scenes = {"Escenas/Nivel1.crscene", "Escenas/Borrada.crscene"};
    roots.settings_files = {project / "ProjectSettings" / "TouchInterface.json"};
    const ExportSelection used = selectUsedAssets(graph, roots);
    for (const char* path : {"Escenas/Nivel1.crscene", "Escenas/Nivel1.crbake", "Escenas/Nivel1.cells/celda_0_0.crcell",
                             "Prefabs/Enemigo.crprefab", "Prefabs/Enemigo.crgraph", "Audio/grito.wav", "Materiales/Piedra.crmat",
                             "Texturas/piedra.png", "Texturas/piedra.png.meta", "Shaders/comun.glsl", "Cielos/cielo.crdata",
                             "Terreno/Mundo/tile_1_0.crterrain", "Resources/Icono.png", "Personajes/Resources/Cara.png",
                             "Scripts/Jugador.cpp", "Scripts/Comun.h", "Audio/disparo.ogg", "Texturas/hoja.png",
                             "Texturas/hoja.png.crsprite", "Escenas/Nivel2.crscene", "UI/joystick.png", "Datos/oleadas.csv",
                             "Dialogos/Mercader.crdialog", "Dialogos/Tienda.crdialog"}) {
        check(contains(used.included, path), std::string("incluido ") + path);
    }
    check(used.missing_roots == std::vector<std::string>{"Escenas/Borrada.crscene"}, "escena de la lista que ya no existe");
    for (const char* path : {"Viejo/basura.wav", "Texturas/sin_usar.png", "Originales/cielo.hdr", "Escenas/Menu.crscene"}) {
        check(contains(used.excluded, path), std::string("excluido ") + path);
    }
    check(used.included.size() + used.excluded.size() == graph.fileCount(), "todo esta en una lista u otra");
    std::uint64_t excluded_bytes = 0;
    for (const std::uint64_t size : used.excluded_sizes) excluded_bytes += size;
    check(used.excluded_bytes == excluded_bytes && used.excluded_bytes >= 10000 + 4096 + 800, "bytes ahorrados");
    check(contains(used.missing, "Escenas/Nivel1.crscene: Audio/no_existe.wav"), "referencias rotas en lo exportado");
    const std::string report = exportSelectionReport(used);
    check(report.find("Viejo/basura.wav") != std::string::npos && report.find("Solo lo usado") != std::string::npos &&
              report.find("Viejo/basura.wav") < report.find("Texturas/sin_usar.png"),
          "informe (de mayor a menor)");
    check(report.find("Escenas/Borrada.crscene") != std::string::npos, "el informe avisa de la escena que no existe");
    {
        ExportRoots all;  // sin escenas: todas
        const ExportSelection every = selectUsedAssets(graph, all);
        check(contains(every.included, "Escenas/Menu.crscene") && !contains(every.included, "UI/joystick.png"),
              "sin lista de escenas: todas (y sin ajustes, el joystick fuera)");
        ExportRoots by_uuid;
        by_uuid.scenes = {kMenu};
        by_uuid.always = {"Viejo", "Datos/", "NoHay/"};
        by_uuid.code_literals = false;
        by_uuid.include_code = false;
        const ExportSelection menu = selectUsedAssets(graph, by_uuid);
        check(contains(menu.included, "Escenas/Menu.crscene") && contains(menu.included, "Viejo/basura.wav") &&
                  contains(menu.included, "Datos/oleadas.csv") && !contains(menu.included, "Escenas/Nivel1.crscene") &&
                  !contains(menu.included, "Scripts/Jugador.cpp") && !contains(menu.included, "Audio/disparo.ogg") &&
                  !contains(menu.included, "Dialogos/Mercader.crdialog"),
              "escena por UUID, carpetas en la lista, sin codigo");
        check(menu.missing_roots == std::vector<std::string>{"NoHay/"}, "carpeta de la lista que no existe");
    }

    std::printf("Borrado seguro:\n");
    const std::vector<ExternalReference> textures = graph.externalReferences({"Texturas"});
    check(hasExternal(textures, "Materiales/Piedra.crmat", "Texturas/piedra.png") &&
              hasExternal(textures, "Scripts/Jugador.cpp", "Texturas/hoja.png"),
          "borrar Texturas/: la usan el material y el script");
    check(!hasExternal(textures, "Texturas/piedra.png", "Texturas/piedra.png.meta"), "lo de dentro no cuenta");
    check(graph.externalReferences({"Viejo"}).empty(), "borrar Viejo/: nadie lo usa");
    const std::vector<ExternalReference> both = graph.externalReferences({"Materiales/Piedra.crmat", "Texturas/piedra.png"});
    check(both.size() == 1 && both[0].user == "Escenas/Nivel1.crscene" && both[0].target == "Materiales/Piedra.crmat",
          "borrar material + textura: solo avisa la escena");
    check(graph.externalReferences({"Escenas/Nivel1.crscene"}).empty(), "borrar una escena que nadie usa");

    std::printf("Recarga en caliente:\n");
    check(hotReloadTargets("Texturas/piedra.png", &graph) == kReloadMaterialTexture, "imagen de un material: solo materiales");
    check((hotReloadTargets("UI/joystick.png", &graph) & kReloadUiImage) != 0 &&
              (hotReloadTargets("UI/joystick.png", &graph) & kReloadSprite) != 0,
          "imagen que nadie nombra: todo lo que podria usarla");
    check(hotReloadTargets("Texturas/hoja.png.crsprite", &graph) == kReloadSprite, "ajustes de sprite");
    check(hotReloadTargets("Cielos/cielo.crdata", nullptr) == (kReloadModel | kReloadEnvironment), ".crdata: modelo o cielo");
    check(hotReloadTargets("Shaders/comun.glsl", &graph) == kReloadShader, "include de shader");
    check(hotReloadTargets("Terreno/Mundo/tile_0_0.crterrain", &graph) == kReloadTerrainData, "tesela de terreno");
    check(hotReloadTargets("Audio/musica.ogg", &graph) == kReloadNone, "audio: nada que recargar en la GPU");

    std::printf("Incremental:\n");
    {
        const std::uint64_t before = graph.version();
        write(root, "Prefabs/Enemigo.crprefab",
              std::string("{\"uuid\": \"") + kPrefab + "\", \"entities\": [{\"name\": \"Cuerpo\", \"components\": "
              "{\"AudioSource\": {\"clip\": \"Audio/golpe.wav\"}, \"Decal\": {\"image\": \"Texturas/sin_usar.png\"}}}]}\n");
        touch(root, "Prefabs/Enemigo.crprefab", 3);
        const DependencyChanges changes = graph.update({root / "Prefabs" / "Enemigo.crprefab"}, database);
        check(changes.modified == std::vector<std::string>{"Prefabs/Enemigo.crprefab"} && changes.added.empty() &&
                  changes.removed.empty(),
              "prefab cambiado");
        check(hasPath(graph.references("Texturas/sin_usar.png"), "Prefabs/Enemigo.crprefab"), "indice inverso al dia");
        check(graph.version() != before, "version nueva");

        write(root, "Audio/no_existe.wav", std::string(50, 'n'));
        const DependencyChanges added = graph.update({root / "Audio"}, database);
        check(added.added == std::vector<std::string>{"Audio/no_existe.wav"} && added.removed.empty() && added.modified.empty(),
              "archivo nuevo (y los demas de la carpeta, iguales)");
        check(graph.node(std::string("Escenas/Nivel1.crscene"))->missing.empty(), "el archivo nuevo arregla la referencia rota");
        check(hasPath(graph.references("Audio/no_existe.wav"), "Escenas/Nivel1.crscene"), "y ya tiene quien lo usa");

        std::filesystem::remove_all(root / "Viejo", ec);
        const DependencyChanges removed = graph.update({root / "Viejo"}, database);
        check(removed.removed == std::vector<std::string>{"Viejo/basura.wav"} && graph.node(std::string("Viejo/basura.wav")) == nullptr,
              "carpeta borrada");

        std::filesystem::rename(root / "Shaders" / "comun.glsl", root / "Shaders" / "base.glsl", ec);
        const DependencyChanges renamed = graph.update({root / "Shaders" / "comun.glsl", root / "Shaders" / "base.glsl"}, database);
        check(renamed.removed == std::vector<std::string>{"Shaders/comun.glsl"} &&
                  renamed.added == std::vector<std::string>{"Shaders/base.glsl"},
              "renombrado: sale el viejo y entra el nuevo");
        check(graph.node(std::string("Shaders/roca.crshader"))->missing == std::vector<std::string>{"comun.glsl"},
              "el shader queda con su include roto");

        // Sin esperar al vigilante (exportar justo despues de guardar): lo que
        // cambio en disco se ve por fecha y tamano.
        bool ok = false;
        check(graph.changedOnDisk(&ok).empty() && ok, "nada cambiado en disco");
        write(root, "Audio/golpe.wav", std::string(120, 'G'));
        write(root, "Audio/nuevo.ogg", std::string(20, 'n'));
        std::filesystem::remove(root / "Audio" / "disparo.ogg", ec);
        const std::vector<std::filesystem::path> on_disk = graph.changedOnDisk(&ok);
        std::vector<std::string> names;
        for (const std::filesystem::path& path : on_disk) names.push_back(graph.relative(path));
        std::sort(names.begin(), names.end());
        check(ok && names == std::vector<std::string>{"Audio/disparo.ogg", "Audio/golpe.wav", "Audio/nuevo.ogg"},
              "cambiado, nuevo y borrado en disco");
        const DependencyChanges refreshed = graph.apply(AssetDependencyGraph::scanPaths(root, on_disk), database);
        check(refreshed.added == std::vector<std::string>{"Audio/nuevo.ogg"} &&
                  refreshed.removed == std::vector<std::string>{"Audio/disparo.ogg"} &&
                  refreshed.modified == std::vector<std::string>{"Audio/golpe.wav"},
              "y aplicado");
        check(contains(graph.node(std::string("Scripts/Jugador.cpp"))->missing, "Audio/disparo.ogg"),
              "el script queda con su audio roto");
        check(graph.changedOnDisk(&ok).empty() && ok, "al dia otra vez");
        check(graph.dirty(), "hay cambios sin guardar en la cache");
        check(graph.saveCache(cache), "guardar la cache");
        graph.markSaved();
    }

    std::printf("Cache y cambios con el editor cerrado:\n");
    {
        AssetDependencyGraph again;
        again.build(root, database, cache);
        check(again.stats().read == 0 && again.stats().cached == again.fileCount(),
              "abrir otra vez: nada que leer (" + std::to_string(again.stats().read) + " leidos)");
        check(!again.changesSinceCache().any(), "sin cambios desde la cache");
        check(!again.dirty(), "cache al dia");
        check(join(again.dependencies("Escenas/Nivel1.crscene")) == join(graph.dependencies("Escenas/Nivel1.crscene")),
              "las mismas dependencias que antes");

        // Con el editor cerrado: un material cambia, un audio se borra, otro
        // entra, una musica se reescribe (binaria: otra fecha = cambio) y una
        // escena se guarda igual (mismo contenido: no cuenta).
        write(root, "Materiales/Piedra.crmat",
              std::string("{\"uuid\": \"") + kMaterial + "\", \"albedo\": \"Texturas/piedra.png\", \"normal\": \"Texturas/sin_usar.png\"}\n");
        touch(root, "Materiales/Piedra.crmat", 5);
        std::filesystem::remove(root / "Audio" / "grito.wav", ec);
        write(root, "Audio/extra.ogg", std::string(10, 'x'));
        touch(root, "Audio/musica.ogg", 5);
        touch(root, "Escenas/Nivel2.crscene", 5);

        AssetDatabase reopened;
        reopened.open(root);
        AssetDependencyGraph later;
        later.build(root, reopened, cache);
        const DependencyChanges& since = later.changesSinceCache();
        check(since.added == std::vector<std::string>{"Audio/extra.ogg"}, "nuevo: Audio/extra.ogg");
        check(since.removed == std::vector<std::string>{"Audio/grito.wav"}, "borrado: Audio/grito.wav");
        check(contains(since.modified, "Materiales/Piedra.crmat") && contains(since.modified, "Audio/musica.ogg"),
              "cambiados: el material y la musica");
        check(!contains(since.modified, "Escenas/Nivel2.crscene"), "guardado igual: no cuenta");
        check(later.stats().read == 4, "solo se leen los 4 de otra fecha (" + std::to_string(later.stats().read) + ")");
        check(hasPath(later.dependencies("Materiales/Piedra.crmat"), "Texturas/sin_usar.png"), "dependencias nuevas del material");
        check(contains(later.node(std::string("Prefabs/Enemigo.crgraph"))->missing, "Audio/grito.wav"),
              "el Blueprint queda con su audio roto");
        check(later.dirty(), "hay que guardar la cache nueva");

        // Cache danada: se ignora y se lee todo.
        write(project, "Library/AssetDependencies.json", "{ esto no es json");
        AssetDependencyGraph broken;
        broken.build(root, reopened, cache);
        check(broken.stats().read == broken.fileCount() && !broken.changesSinceCache().any(), "cache danada: se lee todo");
    }

    // Lo que encontro la revision de la rama: otro proyecto pequeno.
    std::printf("Revision:\n");
    {
        const std::filesystem::path other = std::filesystem::temp_directory_path() / "cramion_asset_graph_test_rev";
        std::filesystem::remove_all(other, ec);
        const std::filesystem::path a = other / "Assets";
        constexpr const char* kEnemy = "4b1c2d3e-0000-4000-8000-000000000021";
        constexpr const char* kWorld = "4b1c2d3e-0000-4000-8000-000000000022";
        constexpr const char* kExtracted = "4b1c2d3e-0000-4000-8000-000000000023";
        // Un prefab y, al lado, una carpeta que se llama igual (sus texturas).
        write(a, "Prefabs/Enemigo.crprefab", std::string("{\"uuid\": \"") + kEnemy + "\", \"entities\": []}\n");
        write(a, "Prefabs/Enemigo/piel.png", std::string(100, 'e'));
        write(a, "Scripts/Oleada.cpp", "void Oleada::start() { Prefab::spawn(\"Prefabs/Enemigo\"); }\n");
        // Un mundo de bloques: "textures" es su carpeta de texturas, sin '/'.
        write(a, "Escenas/Mundo.crscene",
              std::string("{\"uuid\": \"") + kWorld + "\", \"entities\": [{\"name\": \"Mundo\", \"components\": "
              "{\"VoxelWorld\": {\"textures\": \"Bloques\"}}}]}\n");
        write(a, "Bloques/piedra.png", std::string(100, 'p'));
        write(a, "Bloques/piedra_n.png", std::string(100, 'n'));
        // Eventos de los clips de un modelo: sus parametros pueden nombrar assets.
        write(a, "Modelos/heroe.crdata.crclipmeta",
              "{\"type\": \"clip_meta\", \"clips\": {\"Andar\": {\"events\": [{\"name\": \"Paso\", \"time\": 0.5, "
              "\"params\": {\"sonido\": \"Audio/paso.wav\"}}]}}}\n");
        write(a, "Audio/paso.wav", std::string(100, 'w'));
        // Lo que el reproductor carga por su nombre (interfaz tactil de PlayerMain.cpp).
        write(a, "UI/Pixel/medallon.png", std::string(100, 'm'));
        // Un material extraido de un modelo (solo lo nombra ModelMaterials.json,
        // del editor) y la imagen de un boton de la interfaz tactil (del juego).
        write(a, "Materiales/Extraido.crmat", std::string("{\"uuid\": \"") + kExtracted + "\", \"albedo\": \"Texturas/extraida.png\"}\n");
        write(a, "Texturas/extraida.png", std::string(5000, 'x'));
        write(a, "Texturas/boton.png", std::string(100, 'b'));
        write(other, "Juego.crproj", "{\"name\": \"Juego\"}\n");
        write(other, "ProjectSettings/TouchInterface.json", "{\"boton\": {\"image\": \"Assets/Texturas/boton.png\"}}\n");
        write(other, "ProjectSettings/Localization/es.json", "{\"hola\": \"Hola\"}\n");
        write(other, "ProjectSettings/ModelMaterials.json",
              std::string("{\"4b1c2d3e-0000-4000-8000-0000000000ff\": {\"Piel\": \"") + kExtracted + "\"}}\n");
        write(other, "ProjectSettings/BuildConfigs.json", "{\"configs\": [{\"always_include\": [\"Texturas/\"]}]}\n");
        write(other, "ProjectSettings/Packages.json", "{\"x\": {\"source\": \"Materiales/Extraido.crmat\"}}\n");
        write(other, "ProjectSettings/BrowserFavorites.txt", "\"Texturas/extraida.png\"\n");
        write(other, "ProjectSettings/EditorViews.ini", "vista=\"Materiales/Extraido.crmat\"\n");

        AssetDatabase db;
        db.open(a);
        const std::filesystem::path rev_cache = other / "Library" / "AssetDependencies.json";
        AssetDependencyGraph g;
        g.build(a, db, rev_cache);
        const std::vector<AssetDependency> wave = g.dependencies("Scripts/Oleada.cpp");
        std::printf("    Oleada.cpp:%s\n", join(wave).c_str());
        check(hasDependency(wave, "Prefabs/Enemigo.crprefab", DependencyKind::Code) &&
                  hasDependency(wave, "Prefabs/Enemigo/piel.png", DependencyKind::Folder),
              "\"Prefabs/Enemigo\" con carpeta y prefab del mismo nombre: los dos");
        const std::vector<AssetDependency> world = g.dependencies("Escenas/Mundo.crscene");
        check(hasDependency(world, "Bloques/piedra.png", DependencyKind::Folder) &&
                  hasDependency(world, "Bloques/piedra_n.png", DependencyKind::Folder),
              "VoxelWorld.textures: la carpeta de los bloques (sin '/')");
        check(hasDependency(g.dependencies("Modelos/heroe.crdata.crclipmeta"), "Audio/paso.wav", DependencyKind::Path),
              ".crclipmeta: los parametros de sus eventos");
        check(g.node(std::string("Modelos/heroe.crdata.crclipmeta"))->missing.empty(), ".crclipmeta: sin referencias rotas falsas");

        const std::vector<std::filesystem::path> settings = exportSettingsFiles(other / "ProjectSettings", other / "Juego.crproj");
        std::vector<std::string> names;
        for (const std::filesystem::path& file : settings) names.push_back(file.filename().string());
        check(!settings.empty() && settings.front() == other / "Juego.crproj", "ajustes: el proyecto primero");
        check(contains(names, "TouchInterface.json") && contains(names, "es.json"), "ajustes del juego (tambien Localization/)");
        check(!contains(names, "ModelMaterials.json") && !contains(names, "BuildConfigs.json") && !contains(names, "Packages.json") &&
                  !contains(names, "BrowserFavorites.txt") && !contains(names, "EditorViews.ini"),
              "sin los del editor (ModelMaterials, BuildConfigs, Packages, favoritos, vistas)");

        ExportRoots export_roots;
        export_roots.scenes = {"Escenas/Mundo.crscene"};
        export_roots.settings_files = settings;
        const ExportSelection chosen = selectUsedAssets(g, export_roots);
        for (const char* path : {"Escenas/Mundo.crscene", "Bloques/piedra.png", "Bloques/piedra_n.png", "Prefabs/Enemigo.crprefab",
                                 "Prefabs/Enemigo/piel.png", "Texturas/boton.png", "UI/Pixel/medallon.png"}) {
            check(contains(chosen.included, path), std::string("incluido ") + path);
        }
        check(contains(chosen.excluded, "Materiales/Extraido.crmat") && contains(chosen.excluded, "Texturas/extraida.png"),
              "fuera el material que solo nombra ModelMaterials.json (y su textura)");
        check(chosen.missing_roots.empty(), "los archivos del reproductor que no hay no se avisan");
        ExportRoots no_engine = export_roots;
        no_engine.engine_files = false;
        check(contains(selectUsedAssets(g, no_engine).excluded, "UI/Pixel/medallon.png"), "engine_files=false: medallon.png fuera");

        // Ruta absoluta escrita con otras mayusculas (Windows): la misma.
#if defined(_WIN32)
        std::wstring upper = (a / "Audio" / "paso.wav").wstring();
        std::transform(upper.begin(), upper.end(), upper.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towupper(c)); });
        const std::string relative_upper = g.relative(std::filesystem::path(upper));
        check(!relative_upper.empty() && g.node(relative_upper) != nullptr && g.node(relative_upper)->path == "Audio/paso.wav",
              "relative(): otras mayusculas -> \"" + relative_upper + "\"");
#endif
        // Todo Assets como ruta cambiada: nada distinto.
        const std::size_t files = g.fileCount();
        const DependencyChanges all = g.update({a}, db);
        check(!all.any() && g.fileCount() == files, "poner al dia todo Assets: sin cambios");

        // Cache con un campo de otro tipo (escrita a mano u otra version): se
        // ignora entera y se lee todo, sin excepcion.
        check(g.saveCache(rev_cache), "guardar la cache");
        std::string text;
        {
            std::ifstream in(rev_cache, std::ios::binary);
            text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        }
        const std::size_t at = text.find("\"s\":");
        check(at != std::string::npos, "la cache tiene tamanos");
        if (at != std::string::npos) text.replace(at, 4, "\"s\":\"x\",\"s0\":");
        std::ofstream(rev_cache, std::ios::binary | std::ios::trunc) << text;
        AssetDependencyGraph odd;
        bool threw = false;
        try {
            odd.build(a, db, rev_cache);
        } catch (...) {
            threw = true;
        }
        check(!threw && odd.ready() && odd.stats().read == odd.fileCount(), "cache con un campo de otro tipo: se lee todo");
        std::filesystem::remove_all(other, ec);
    }

    std::filesystem::remove_all(project, ec);
    testIndex(std::filesystem::temp_directory_path() / "cramion_asset_index_tests");
    std::printf("%s (%d fallos)\n", failures == 0 ? "TODO BIEN" : "HAY FALLOS", failures);
    return failures == 0 ? 0 : 1;
}
