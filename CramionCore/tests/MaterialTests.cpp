// Pruebas de los materiales (consola, sin GPU): el .crmat, crear uno a partir
// de una imagen con sus companeras, que cambia la "estructura" y los huecos y
// sombras del MeshRenderer en la escena. Devuelve 0 si todo va.

#include "CramionCore/asset/AssetDatabase.h"
#include "CramionCore/asset/AssetManager.h"
#include "CramionCore/asset/Importer.h"
#include "CramionCore/asset/MaterialAsset.h"
#include "CramionCore/asset/ModelMaterials.h"
#include "CramionCore/asset/RenderTextureAsset.h"
#include "CramionCore/asset/SurfaceShader.h"
#include "CramionCore/ecs/Components.h"
#include "CramionCore/ecs/RenderSync.h"
#include "CramionCore/ecs/SceneSerializer.h"
#include "CramionCore/ecs/World.h"

#include <CramionFX/asset/ImageFile.h>
#include <CramionFX/vk/ShaderCompiler.h>

#include <cstdint>
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

using namespace cramion;

namespace {

int failures = 0;
int checks = 0;

void check(bool condition, const char* what) {
    ++checks;
    std::printf("  %s %s\n", condition ? "OK   " : "FALLO", what);
    if (!condition) ++failures;
}

void touch(const std::filesystem::path& file) {
    std::filesystem::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << "x";
}

void testAsset() {
    std::printf("Material (.crmat)\n");
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "cramion_material_assets";
    std::filesystem::remove_all(root);

    assets::MaterialAsset m;
    m.base_color = core::Vec4{0.5f, 0.25f, 0.1f, 1.0f};
    m.roughness = 0.3f;
    m.metallic = 1.0f;
    m.tiling = core::Vec2{4.0f, 2.0f};
    m.albedo = "Textures/ladrillo.png";
    m.mode = assets::MaterialMode::Transparent;
    const std::filesystem::path file = root / "Materials" / "Ladrillo.crmat";
    check(assets::saveMaterial(m, file) && m.uuid.valid(), "guardar le da un UUID");
    assets::MaterialAsset loaded;
    check(assets::loadMaterial(file, loaded) && loaded.uuid == m.uuid && loaded.roughness == 0.3f &&
              loaded.tiling.x == 4.0f && loaded.albedo == m.albedo && loaded.mode == assets::MaterialMode::Transparent,
          "leerlo igual");
    {
        // E19: un numero suelto en shader_values vale como [x] (antes se
        // ignoraba sin avisar); lo que no es numero ni lista se ignora con aviso.
        const std::filesystem::path loose = root / "Materials" / "Suelto.crmat";
        std::ofstream(loose, std::ios::binary)
            << R"({"uuid":"","shader":"S.crshader","shader_values":{"brillo":0.5,"tinte":[1,0.5,0.25],"malo":"x"}})";
        assets::MaterialAsset s;
        check(assets::loadMaterial(loose, s) && s.shader_values.count("brillo") && s.shader_values["brillo"].x == 0.5f &&
                  s.shader_values["tinte"].y == 0.5f && !s.shader_values.count("malo"),
              "shader_values: un numero suelto es [x]");
    }

    assets::AssetDatabase database;
    database.open(root);
    const auto info = database.find(m.uuid);
    check(info && info->type == assets::AssetType::Material && info->name == "Ladrillo",
          "la base de datos lo encuentra como Material");

    // Solo factores: misma estructura (se cambia en vivo). Textura o tiling: otra.
    const std::uint64_t base = assets::materialStructureHash(m);
    {
        // El detalle de cerca: se guarda solo si no es el de siempre.
        assets::MaterialAsset poster = m;
        assets::MaterialAsset read;
        const auto poster_path = std::filesystem::temp_directory_path() / "cramion_cartel.crmat";
        poster.close_detail = 0.0f;
        check(assets::saveMaterial(poster, poster_path) && assets::loadMaterial(poster_path, read) &&
                  read.close_detail == 0.0f && assets::toMaterialData(read, "cartel").close_detail == 0.0f,
              "close_detail se guarda y llega al renderizador");
        poster.close_detail = 1.0f;
        std::string text;
        if (assets::saveMaterial(poster, poster_path)) {
            std::ifstream in(poster_path, std::ios::binary);
            text.assign(std::istreambuf_iterator<char>(in), {});
        }
        check(!text.empty() && text.find("close_detail") == std::string::npos, "con el valor de siempre, el .crmat no cambia");
        std::error_code ignored;
        std::filesystem::remove(poster_path, ignored);
    }
    assets::MaterialAsset factors = m;
    factors.base_color.x = 1.0f;
    factors.roughness = 0.9f;
    check(assets::materialStructureHash(factors) == base, "color y rugosidad no cambian la estructura");
    assets::MaterialAsset tiled = m;
    tiled.tiling.x = 8.0f;
    assets::MaterialAsset textured = m;
    textured.normal = "Textures/ladrillo_normal.png";
    check(assets::materialStructureHash(tiled) != base && assets::materialStructureHash(textured) != base,
          "tiling y texturas si");

    const asset::MaterialData data = assets::toMaterialData(m, "Pared");
    check(data.name == "Pared" && data.metallic == 1.0f && data.transparent && data.albedo_texture == -1,
          "a MaterialData (factores, sin texturas)");

    // Pack PBR: piedra_albedo + companeras.
    touch(root / "Textures" / "piedra_albedo.png");
    touch(root / "Textures" / "piedra_normal.png");
    touch(root / "Textures" / "piedra_roughness.png");
    touch(root / "Textures" / "piedra_ao.png");
    touch(root / "Textures" / "otra_normal.png");
    const assets::MaterialAsset pack = assets::materialFromImage(root, "Textures/piedra_albedo.png");
    check(pack.albedo == "Textures/piedra_albedo.png" && pack.normal == "Textures/piedra_normal.png" &&
              pack.roughness_map == "Textures/piedra_roughness.png" && pack.occlusion == "Textures/piedra_ao.png" &&
              pack.metallic_map.empty(),
          "desde una imagen encuentra normal, rugosidad y AO");
    check(pack.roughness == 1.0f, "con mapa de rugosidad, el factor queda en 1");
    std::filesystem::remove_all(root);
}

void testMeshRenderer() {
    std::printf("Mesh Renderer\n");
    ecs::World world;
    ecs::Entity e = world.create("Caja");
    ecs::MeshRenderer& mr = e.add<ecs::MeshRenderer>();
    mr.cast_shadows = ecs::ShadowCasting::ShadowsOnly;
    const Uuid a = Uuid::generate();
    mr.materials.resize(3);
    mr.materials[0] = assets::AssetRef{a, assets::AssetType::Material};
    mr.materials[2] = assets::AssetRef{a, assets::AssetType::Material};

    ecs::World copy;
    ecs::deserializeWorld(copy, ecs::serializeWorld(world));
    const ecs::Entity c = copy.findByName("Caja");
    const ecs::MeshRenderer* read = c.valid() ? c.tryGet<ecs::MeshRenderer>() : nullptr;
    check(read != nullptr && read->cast_shadows == ecs::ShadowCasting::ShadowsOnly, "modo de sombras en la escena");
    check(read != nullptr && read->materials.size() == 3 && read->materials[0].uuid == a &&
              !read->materials[1].valid() && read->materials[2].uuid == a,
          "huecos de material en la escena (vacios incluidos)");

    ecs::Entity light = world.create("Foco");
    ecs::Light& l = light.add<ecs::Light>();
    l.type = ecs::LightType::Spot;
    l.cast_shadows = false;
    ecs::World copy2;
    ecs::deserializeWorld(copy2, ecs::serializeWorld(world));
    const ecs::Entity lc = copy2.findByName("Foco");
    check(lc.valid() && lc.has<ecs::Light>() && !lc.get<ecs::Light>().cast_shadows, "luz sin sombras en la escena");
}

// Render Texture (.crrt) y el Target Texture de la camara.
void testRenderTexture() {
    std::printf("Render Texture\n");
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "cramion_rt_test";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "Texturas");
    assets::RenderTextureAsset t;
    t.width = 640;
    t.height = 360;
    const std::filesystem::path file = root / "Texturas" / "Monitor.crrt";
    check(assets::saveRenderTexture(t, file) && t.uuid.valid(), "guardar le da un UUID");
    assets::RenderTextureAsset loaded;
    check(assets::loadRenderTexture(file, loaded) && loaded.uuid == t.uuid && loaded.width == 640 && loaded.height == 360,
          "leerla igual");
    assets::RenderTextureAsset big;
    big.width = 100000;
    big.height = 0;
    check(assets::saveRenderTexture(big, root / "Grande.crrt") && big.width == 8192 && big.height == 1,
          "el tamano se limita (1..8192)");
    assets::AssetDatabase database;
    database.open(root);
    const auto info = database.find(t.uuid);
    check(info && info->type == assets::AssetType::RenderTexture && info->name == "Monitor",
          "la base de datos la encuentra como Render Texture");

    ecs::World world;
    ecs::Entity cam = world.create("Seguridad");
    cam.add<ecs::Camera>().target_texture = assets::AssetRef{t.uuid, assets::AssetType::RenderTexture};
    ecs::World copy;
    ecs::deserializeWorld(copy, ecs::serializeWorld(world));
    const ecs::Entity c = copy.findByName("Seguridad");
    check(c.valid() && c.has<ecs::Camera>() && c.get<ecs::Camera>().target_texture.uuid == t.uuid,
          "el Target Texture de la camara se guarda en la escena");
    std::filesystem::remove_all(root);
}

void writeImage(const std::filesystem::path& file, std::uint8_t r, std::uint8_t g, std::uint8_t b) {
    asset::ImageRgba8 image;
    image.width = 4;
    image.height = 4;
    for (int i = 0; i < 16; ++i) image.pixels.insert(image.pixels.end(), {r, g, b, 255});
    asset::saveImagePng(file, image);
}

// "Crear materiales y asignarlos": un OBJ sin texturas cuyas imagenes estan
// en Assets (Madera) y junto al archivo original, fuera (Piedra).
void testModelMaterialsSearch() {
    std::printf("Crear materiales de un modelo (texturas por nombre)\n");
    const std::filesystem::path base = std::filesystem::temp_directory_path() / "cramion_model_materials";
    std::filesystem::remove_all(base);
    const std::filesystem::path root = base / "Assets";
    const std::filesystem::path source = base / "Descargas" / "Mueble";

    writeImage(root / "Textures" / "Madera_BaseColor.png", 150, 90, 40);
    writeImage(root / "Textures" / "Madera_Normal.png", 128, 128, 255);
    writeImage(root / "Textures" / "Metal_BaseColor.png", 200, 200, 200);  // de otro material
    writeImage(source / "Textures" / "Piedra_Albedo.png", 120, 120, 120);
    writeImage(source / "Textures" / "Piedra_Roughness.png", 200, 200, 200);

    std::filesystem::create_directories(source);
    std::ofstream(source / "mueble.mtl") << "newmtl Madera\nKd 0.8 0.8 0.8\n\nnewmtl Piedra\nKd 0.8 0.8 0.8\n";
    std::ofstream(source / "mueble.obj")
        << "mtllib mueble.mtl\n"
           "v 0 0 0\nv 1 0 0\nv 1 1 0\nv 0 1 0\nv 2 0 0\nv 3 0 0\nv 3 1 0\nv 2 1 0\n"
           "vt 0 0\nvt 1 0\nvt 1 1\nvt 0 1\n"
           "usemtl Madera\nf 1/1 2/2 3/3\nf 1/1 3/3 4/4\n"
           "usemtl Piedra\nf 5/1 6/2 7/3\nf 5/1 7/3 8/4\n";

    const assets::ImportResult imported = assets::importModel(source / "mueble.obj", root / "Models");
    check(imported.ok, "importar el OBJ");
    if (!imported.ok) return;
    assets::AssetDatabase database;
    database.open(root);
    const auto info = database.find(imported.info.uuid);
    check(info.has_value(), "el modelo esta en la base de datos");
    if (!info) return;

    const assets::ExtractMaterialsResult r = assets::extractModelMaterials(*info, root);
    check(r.ok && r.created == 2 && r.map.size() == 2 && r.textures_found == 2 && r.without_color.empty(),
          "dos materiales, los dos con textura encontrada");
    assets::MaterialAsset madera;
    assets::MaterialAsset piedra;
    const bool both = r.map.count("Madera") && r.map.count("Piedra") &&
                      assets::loadMaterial(r.material_folder / "Madera.crmat", madera) &&
                      assets::loadMaterial(r.material_folder / "Piedra.crmat", piedra);
    check(both, "Madera.crmat y Piedra.crmat en Materials/<modelo>");
    check(madera.albedo == "Textures/Madera_BaseColor.png" && madera.normal == "Textures/Madera_Normal.png",
          "Madera: su color y su normal del proyecto (no los de Metal)");
    check(madera.base_color.x == 1.0f, "con textura, el gris del archivo no la oscurece");
    check(!piedra.albedo.empty() && std::filesystem::exists(root / piedra.albedo) && piedra.albedo.find("Models/Textures/") == 0 &&
              !piedra.roughness_map.empty(),
          "Piedra: su juego de texturas se copia de junto al original a Textures/<modelo>");

    const assets::ExtractMaterialsResult again = assets::extractModelMaterials(*info, root);
    check(again.ok && again.created == 0 && again.reused == 2 && again.map == r.map,
          "otra vez: reutiliza los .crmat (no pisa los editados)");

    const std::filesystem::path settings = base / "ProjectSettings";
    check(assets::saveModelMaterialMap(settings, info->uuid, r.map) &&
              assets::loadModelMaterialMap(settings, info->uuid) == r.map &&
              assets::loadModelMaterialMap(settings, Uuid::generate()).empty(),
          "el mapa del modelo se guarda y se lee por su UUID");
}

// Nombres genericos y palabras completas: "lambert1" no coge la textura
// "lambert1" de otro pack, "Ore" no casa con "Forest" (antes bastaban 3
// letras), "Gear" si con "OrcGear" y no se busca fuera de la carpeta del
// modelo y de las Textures de sus carpetas padre.
void testModelMaterialsGenericNames() {
    std::printf("Crear materiales de un modelo (nombres genericos y palabras)\n");
    const std::filesystem::path base = std::filesystem::temp_directory_path() / "cramion_model_materials_generic";
    std::filesystem::remove_all(base);
    const std::filesystem::path root = base / "Assets";
    const std::filesystem::path source = base / "Descargas" / "Silla";

    writeImage(root / "Textures" / "lambert1_BaseColor.png", 10, 10, 10);  // de otro pack
    writeImage(root / "Textures" / "Forest_BaseColor.png", 20, 90, 20);    // "ore" dentro de "Forest"
    writeImage(root / "Textures" / "OrcGear_BaseColor.png", 90, 60, 30);   // "Gear" como palabra
    writeImage(root / "Lejos" / "Ore_BaseColor.png", 140, 70, 30);         // fuera del alcance

    std::filesystem::create_directories(source);
    std::ofstream(source / "silla.mtl") << "newmtl lambert1\nKd 0.8 0.8 0.8\n\nnewmtl Gear\nKd 0.8 0.8 0.8\n\n"
                                           "newmtl Ore\nKd 0.8 0.8 0.8\n";
    std::ofstream(source / "silla.obj")
        << "mtllib silla.mtl\n"
           "v 0 0 0\nv 1 0 0\nv 1 1 0\nv 0 1 0\nv 2 0 0\nv 3 0 0\nv 3 1 0\nv 2 1 0\n"
           "v 4 0 0\nv 5 0 0\nv 5 1 0\nv 4 1 0\n"
           "vt 0 0\nvt 1 0\nvt 1 1\nvt 0 1\n"
           "usemtl lambert1\nf 1/1 2/2 3/3\nf 1/1 3/3 4/4\n"
           "usemtl Gear\nf 5/1 6/2 7/3\nf 5/1 7/3 8/4\n"
           "usemtl Ore\nf 9/1 10/2 11/3\nf 9/1 11/3 12/4\n";

    const assets::ImportResult imported = assets::importModel(source / "silla.obj", root / "Models" / "Silla");
    check(imported.ok, "importar el OBJ");
    if (!imported.ok) return;
    assets::AssetDatabase database;
    database.open(root);
    const auto info = database.find(imported.info.uuid);
    if (!info) return;
    const assets::ExtractMaterialsResult r = assets::extractModelMaterials(*info, root);
    assets::MaterialAsset gear;
    const bool read = r.map.count("Gear") && assets::loadMaterial(r.material_folder / "Gear.crmat", gear);
    check(r.ok && read && gear.albedo == "Textures/OrcGear_BaseColor.png", "Gear: la de OrcGear (palabra completa)");
    const auto missing = [&](const char* name) {
        return std::find(r.without_color.begin(), r.without_color.end(), name) != r.without_color.end();
    };
    check(missing("lambert1"), "lambert1 (generico): sin textura, no la de otro pack");
    check(missing("Ore"), "Ore: ni Forest (subcadena) ni Lejos/Ore (fuera de la carpeta y de sus Textures)");
    std::filesystem::remove_all(base);
}

// Un glTF con las texturas dentro (DamagedHelmet): se sacan a imagenes y el
// metal/rugosidad empaquetado se parte en dos mapas.
void testModelMaterialsEmbedded() {
    std::printf("Crear materiales de un modelo (texturas incrustadas)\n");
    std::filesystem::path helmet;
    for (const char* candidate : {"../assets/DamagedHelmet.glb", "assets/DamagedHelmet.glb",
                                  "../../build/assets/DamagedHelmet.glb", "../build/assets/DamagedHelmet.glb"}) {
        if (std::filesystem::exists(candidate)) {
            helmet = candidate;
            break;
        }
    }
    if (helmet.empty()) {
        std::printf("  (sin DamagedHelmet.glb: se salta)\n");
        return;
    }
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "cramion_model_materials_glb" / "Assets";
    std::filesystem::remove_all(root.parent_path());
    const assets::ImportResult imported = assets::importModel(helmet, root / "Casco");
    check(imported.ok, "importar DamagedHelmet.glb");
    if (!imported.ok) return;
    assets::AssetDatabase database;
    database.open(root);
    const auto info = database.find(imported.info.uuid);
    if (!info) return;
    const assets::ExtractMaterialsResult r = assets::extractModelMaterials(*info, root);
    check(r.ok && r.created >= 1 && r.textures_extracted >= 4, "un material y sus texturas extraidas");
    assets::MaterialAsset m;
    const bool read = !r.map.empty() && assets::loadMaterial(
        r.material_folder / (r.map.begin()->first + ".crmat"), m);
    check(read && !m.albedo.empty() && std::filesystem::exists(root / m.albedo) && !m.normal.empty() &&
              !m.roughness_map.empty() && !m.metallic_map.empty() && !m.emissive_map.empty() && !m.occlusion.empty(),
          "color, normal, rugosidad, metal, emision y oclusion en archivos de Assets");
}

// Nombres de packs de Unity y otros: separadores distintos y mapas empaquetados.
void testCompanionNames() {
    std::printf("Companeras por nombre (packs de Unity)\n");
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "cramion_companions";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    for (const char* name : {"low_door_mat_AlbedoTransparency.png", "low_door_mat_Normal.png",
                             "low_door_mat_Occlusion.png", "low_door_mat_MetallicSmoothness.png",
                             "low_door2_mat_Normal.png", "Rock-BaseColor.png", "RockNormalGL.png", "Rock-ORM.png",
                             "Rockn.png"}) {
        std::ofstream(dir / name) << "x";
    }
    const assets::CompanionMaps door = assets::findCompanionMaps(dir / "low_door_mat_AlbedoTransparency.png");
    check(door.normal.filename() == "low_door_mat_Normal.png" && door.occlusion.filename() == "low_door_mat_Occlusion.png" &&
              door.metallic_smoothness.filename() == "low_door_mat_MetallicSmoothness.png" && door.metallic.empty(),
          "AlbedoTransparency: su Normal, Occlusion y MetallicSmoothness (no los de door2)");
    const assets::CompanionMaps rock = assets::findCompanionMaps(dir / "Rock-BaseColor.png");
    check(rock.normal.filename() == "RockNormalGL.png" && rock.orm.filename() == "Rock-ORM.png",
          "sin separador o con '-': NormalGL y ORM");
    std::filesystem::remove_all(dir);
}

// Variantes de material (.crmat en un MeshRenderer): comparten vertices e
// indices con el modelo original (core::SharedVector), tambien con tiling,
// que va en el material (uv_scale / uv_offset) y no en las UV.
void testVariantSharesMesh() {
    std::printf("Variantes de material: malla compartida\n");
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "cramion_variant_mesh";
    std::filesystem::remove_all(root);

    assets::MaterialAsset plain;
    plain.base_color = core::Vec4{0.8f, 0.2f, 0.2f, 1.0f};
    const std::filesystem::path plain_file = root / "Materials" / "Liso.crmat";
    assets::MaterialAsset tiled;
    tiled.tiling = core::Vec2{4.0f, 2.0f};
    tiled.offset = core::Vec2{0.5f, 0.25f};
    const std::filesystem::path tiled_file = root / "Materials" / "Repetido.crmat";
    check(assets::saveMaterial(plain, plain_file) && assets::saveMaterial(tiled, tiled_file), "guardar los dos .crmat");

    assets::AssetDatabase database;
    database.open(root);
    assets::AssetManager manager(database);
    ecs::RenderSync sync(manager);

    asset::ModelData base;
    base.name = "Triangulo";
    std::vector<asset::SkinnedVertex> vertices(3);
    vertices[0].position = core::Vec3{0.0f, 0.0f, 0.0f};
    vertices[1].position = core::Vec3{1.0f, 0.0f, 0.0f};
    vertices[2].position = core::Vec3{0.0f, 1.0f, 0.0f};
    vertices[1].uv = core::Vec2{1.0f, 0.0f};
    vertices[2].uv = core::Vec2{0.0f, 1.0f};
    base.vertices = std::move(vertices);
    base.indices = std::vector<std::uint32_t>{0, 1, 2};
    asset::SubMesh submesh;
    submesh.first_index = 0;
    submesh.index_count = 3;
    submesh.material = 0;
    base.submeshes.push_back(submesh);
    asset::MaterialData material;
    material.name = "Original";
    base.materials.push_back(material);

    const asset::ModelData plain_variant = sync.buildMaterialVariant(base, {plain.uuid});
    check(plain_variant.materials.size() == 1 && plain_variant.materials[0].base_color.x == 0.8f,
          "la variante sin tiling lleva el material del .crmat");
    check(plain_variant.vertices.sharesWith(base.vertices) && plain_variant.indices.sharesWith(base.indices),
          "la variante sin tiling comparte vertices e indices con su original");
    check(plain_variant.materials[0].uv_scale.x == 1.0f && plain_variant.materials[0].uv_scale.y == 1.0f &&
              plain_variant.materials[0].uv_offset.x == 0.0f && plain_variant.materials[0].uv_offset.y == 0.0f,
          "sin tiling: UV del material sin cambiar");

    const asset::ModelData tiled_variant = sync.buildMaterialVariant(base, {tiled.uuid});
    check(tiled_variant.vertices.sharesWith(base.vertices) && tiled_variant.indices.sharesWith(base.indices),
          "con tiling tambien la comparte (va en el material, no en las UV)");
    check(tiled_variant.materials.size() == 1 && tiled_variant.materials[0].uv_scale.x == 4.0f &&
              tiled_variant.materials[0].uv_scale.y == 2.0f && tiled_variant.materials[0].uv_offset.x == 0.5f &&
              tiled_variant.materials[0].uv_offset.y == 0.25f,
          "el tiling y el desplazamiento quedan en el material");
    check(tiled_variant.vertices[1].uv.x == 1.0f && tiled_variant.vertices[2].uv.y == 1.0f,
          "las UV de los vertices no cambian");
    check(base.materials[0].uv_scale.x == 1.0f, "el original no se toca");
}

// Un .crshader usado antes de que exista el renderizador (el editor abre con
// la escena cargada): antes se quedaba con el error "sin renderizador" y el
// material en blanco hasta tocar el archivo. Ahora espera a instalarse.
void testSurfaceShaderBeforeRenderer() {
    std::printf("Shader de superficie antes del renderizador\n");
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "cramion_shader_no_renderer";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "Shaders");
    {
        std::ofstream out(root / "Shaders" / "Agua.crshader", std::ios::binary);
        out << "domain transparent\n"
               "property range desvio = 0.05 (0, 0.2)\n"
               "void surface(inout Surface s) {\n"
               "    s.albedo = vec3(0.0);\n"
               "    s.alpha = 0.1;\n"
               "    s.refraction = desvio;\n"
               "}\n";
    }
    assets::MaterialAsset water;
    water.shader = "Shaders/Agua.crshader";
    check(assets::saveMaterial(water, root / "Materials" / "Agua.crmat"), "guardar el .crmat con shader");

    assets::AssetDatabase database;
    database.open(root);
    assets::AssetManager manager(database);
    ecs::RenderSync sync(manager);

    const assets::SurfaceShaderSource* source = sync.surfaceShaderSource(water.shader);
    check(source != nullptr && source->domain == assets::SurfaceDomain::Transparent,
          "sin renderizador el shader se lee (propiedades y dominio)");
    const std::string error = sync.surfaceShaderError(water.shader);
    check(error != "sin renderizador", "sin renderizador no es un error");
    const bool templates = std::filesystem::exists(assets::surfaceTemplateDirectory() / "surface_forward.frag");
    if (gfx::shaders::compilerAvailable() && templates) {
        check(error.empty() && sync.surfaceShaderAwaitingRenderer(water.shader),
              "compilado: espera al renderizador (s.refraction compila)");
    } else {
        std::printf("  (sin compilador o sin plantillas: no se comprueba la espera)\n");
    }

    // Mientras espera, el material conserva el dominio del shader (no opaco).
    asset::ModelData base;
    base.vertices = std::vector<asset::SkinnedVertex>(3);
    base.indices = std::vector<std::uint32_t>{0, 1, 2};
    asset::SubMesh submesh;
    submesh.index_count = 3;
    base.submeshes.push_back(submesh);
    base.materials.push_back(asset::MaterialData{});
    const asset::ModelData variant = sync.buildMaterialVariant(base, {water.uuid});
    check(variant.materials.size() == 1 && variant.materials[0].surface_shader == -1 &&
              variant.materials[0].transparent,
          "a la espera: shader estandar, pero transparente");
    std::filesystem::remove_all(root);
}

}  // namespace

int main() {
    testAsset();
    testMeshRenderer();
    testRenderTexture();
    testModelMaterialsSearch();
    testModelMaterialsGenericNames();
    testModelMaterialsEmbedded();
    testCompanionNames();
    testVariantSharesMesh();
    testSurfaceShaderBeforeRenderer();
    std::printf("\n%d comprobaciones, %d fallos\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
