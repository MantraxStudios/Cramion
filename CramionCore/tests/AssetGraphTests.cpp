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
//   - que recargar en caliente segun quien usa cada archivo.
#include "CramionCore/asset/AssetDatabase.h"
#include "CramionCore/asset/AssetDependencies.h"
#include "asset/CrData.h"  // interna de CramionAssets (src/asset)

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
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

    std::filesystem::remove_all(project, ec);
    std::printf("%s (%d fallos)\n", failures == 0 ? "TODO BIEN" : "HAY FALLOS", failures);
    return failures == 0 ? 0 : 1;
}
