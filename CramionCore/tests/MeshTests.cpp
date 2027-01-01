// Pruebas de las mallas creadas por codigo (consola, sin GPU): primitivas con
// las caras hacia fuera, normales y tangentes, validacion, conversion al
// formato del renderizador, la API de los scripts (Mesh, entity.mesh,
// addComponent) y el MeshCollider con Jolt (tambien al cambiar la malla).
// Devuelve 0 si todo va.

#include <iostream>
#include <CramionFX/asset/Dds.h>
#include <CramionFX/asset/TextureCompression.h>
#include "CramionCore/ecs/Components.h"
#include "CramionCore/ecs/AnimatorController.h"
#include "CramionCore/anim/Inertialization.h"
#include <CramionFX/anim/Animator.h>
#include <iterator>
#include "CramionCore/ecs/RuntimeMesh.h"
#include "CramionCore/ecs/SceneSerializer.h"
#include "CramionCore/ecs/StaticBatching.h"
#include "CramionCore/ecs/Outline.h"
#include "CramionCore/ecs/FloatingOrigin.h"
#include "CramionCore/asset/AssetDatabase.h"
#include "CramionCore/asset/AssetManager.h"
#include "CramionCore/ecs/World.h"
#include "CramionCore/physics/PhysicsComponents.h"
#include "CramionCore/physics/PhysicsSystem.h"
#include "CramionCore/scripting/NativeApi.h"
#include "CramionCore/scripting/Scripting.h"
#include "CramionCore/asset/Importer.h"
#include "CramionCore/asset/LightmapUv.h"
#include "CramionCore/asset/MaterialAsset.h"
#include "CramionCore/ui/UI.h"

#include <CramionFX/asset/CloseDetail.h>
#include <CramionFX/asset/ImageFile.h>
#include <CramionFX/asset/LodCache.h>
#include <CramionFX/asset/Meshlets.h>
#include <CramionFX/asset/MeshLimit.h>
#include <CramionFX/asset/Model.h>
#include <CramionFX/asset/ModelCache.h>
#include <CramionFX/asset/ObjLoader.h>
#include <sstream>
#include <CramionFX/vk/FrameBudget.h>
#include <CramionFX/vk/GraphicsSettings.h>
#include <CramionFX/vk/SkinnedModel.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <array>
#include <atomic>
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <string>
#include <fstream>
#include <thread>

using namespace cramion;
using core::Vec2;
using core::Vec3;

namespace {

int failures = 0;
int checks = 0;

void check(bool condition, const char* what) {
    ++checks;
    std::printf("  %s %s\n", condition ? "OK   " : "FALLO", what);
    if (!condition) ++failures;
}

// Cada triangulo es antihorario visto desde fuera: su normal geometrica va
// hacia donde apuntan las normales de sus vertices.
bool outward(const ecs::Mesh& m) {
    for (int s = 0; s < m.subMeshCount(); ++s) {
        const auto& t = m.triangles(s);
        for (std::size_t i = 0; i + 2 < t.size(); i += 3) {
            const Vec3 a = m.vertices[t[i]], b = m.vertices[t[i + 1]], c = m.vertices[t[i + 2]];
            const Vec3 face = core::cross(b - a, c - a);
            if (core::length(face) < 1e-9f) continue;  // polos de la esfera
            const Vec3 n = m.normals[t[i]] + m.normals[t[i + 1]] + m.normals[t[i + 2]];
            if (core::dot(face, n) <= 0.0f) return false;
        }
    }
    return true;
}

void testPrimitives() {
    std::printf("Primitivas\n");
    const std::shared_ptr<ecs::Mesh> meshes[] = {ecs::Mesh::cube(Vec3{2.0f, 1.0f, 1.0f}), ecs::Mesh::quad(),
                                                 ecs::Mesh::plane(4.0f, 4.0f, 3, 3),       ecs::Mesh::sphere(1.0f, 16, 8),
                                                 ecs::Mesh::cylinder(0.5f, 2.0f, 12),      ecs::Mesh::capsule(0.5f, 2.0f, 12, 4)};
    bool valid = true, faces = true, tangents = true;
    for (const auto& m : meshes) {
        valid = valid && m->validate().empty();
        faces = faces && outward(*m);
        for (std::size_t i = 0; i < m->tangents.size(); ++i) {
            const Vec3 t{m->tangents[i].x, m->tangents[i].y, m->tangents[i].z};
            tangents = tangents && std::abs(core::length(t) - 1.0f) < 1e-3f && std::abs(core::dot(t, m->normals[i])) < 1e-3f;
        }
        if (!outward(*m)) std::printf("  (%s con caras hacia dentro)\n", m->name.c_str());
    }
    check(valid, "todas se pueden dibujar (validate)");
    check(faces, "caras antihorarias vistas desde fuera");
    check(tangents, "tangentes unitarias y perpendiculares a la normal");
    const auto& cube = meshes[0];
    check(cube->vertices.size() == 24 && cube->triangleCount() == 12, "el cubo: 24 vertices (aristas duras) y 12 triangulos");
    check(std::abs(cube->boundsMin().x + 1.0f) < 1e-5f && std::abs(cube->boundsMax().y - 0.5f) < 1e-5f, "limites del cubo");
    const auto& sphere = meshes[3];
    bool on_sphere = true;
    for (const Vec3& p : sphere->vertices) on_sphere = on_sphere && std::abs(core::length(p) - 1.0f) < 1e-4f;
    check(on_sphere, "la esfera tiene sus vertices a su radio");
}

void testEditing() {
    std::printf("Crear y editar\n");
    ecs::Mesh m;
    check(!m.validate().empty(), "una malla vacia no se dibuja");
    m.vertices = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}};
    m.uv = {{0, 1}, {1, 1}, {1, 0}, {0, 0}};
    m.setTriangles({0, 1, 2, 0, 2, 7});
    check(m.validate().find("vertice 7") != std::string::npos, "detecta un indice fuera de rango");
    m.setTriangles({0, 1, 2, 0, 2, 3});
    m.recalculateNormals();
    check(core::length(m.normals[0] - Vec3{0, 0, 1}) < 1e-5f, "recalculateNormals: la normal de un quad en XY es +Z");
    m.recalculateTangents();
    check(core::length(Vec3{m.tangents[0].x, m.tangents[0].y, m.tangents[0].z} - Vec3{1, 0, 0}) < 1e-4f,
          "recalculateTangents sigue a +U");
    const std::uint64_t before = m.version();
    m.markModified();
    check(m.version() > before, "markModified sube la version");
    // Dos submallas con dos materiales.
    m.setTriangles({0, 2, 3}, 1);
    m.setTriangles({0, 1, 2}, 0);
    m.materials.resize(2);
    m.materials[1].color = core::Vec4{1.0f, 0.0f, 0.0f, 1.0f};
    const asset::ModelData data = m.toModelData();
    check(data.submeshes.size() == 2 && data.materials.size() == 2 && data.submeshes[1].material == 1 &&
              data.materials[1].base_color.x > 0.9f && data.materials[1].base_color.y < 0.01f,
          "cada submalla es un hueco de material");
    check(data.bones.size() == 1 && data.vertices.size() == 4 && data.indices.size() == 6, "modelo rigido para el renderizador");
    // Sin normales ni tangentes: se calculan al convertir.
    ecs::Mesh bare;
    bare.vertices = m.vertices;
    bare.setTriangles({0, 1, 2, 0, 2, 3});
    const asset::ModelData filled = bare.toModelData();
    check(core::length(filled.vertices[0].normal - Vec3{0, 0, 1}) < 1e-5f && bare.normals.empty(),
          "las normales que faltan se calculan (sin tocar la malla)");
}

void testApiAndPhysics() {
    std::printf("API de los scripts y MeshCollider\n");
    using scripting::api::Value;
    physics::registerPhysicsComponents();
    ecs::World world;
    physics::PhysicsSystem physics;
    physics.start(world);
    scripting::ScriptSystem scripts;
    scripts.setPhysics(&physics);
    scripts.start(world);
    scripting::api::NativeApi& api = scripts.nativeApi();
    const auto vec3s = [](std::initializer_list<Vec3> list) {
        Value::Array out;
        for (const Vec3& v : list) out.emplace_back(v);
        return Value(std::move(out));
    };
    const auto ints = [](std::initializer_list<int> list) {
        Value::Array out;
        for (const int i : list) out.emplace_back(i);
        return Value(std::move(out));
    };
    const auto material = [](Vec3 color, double roughness) {
        Value m = Value::object();
        m.set("color", Value(color));
        m.set("roughness", Value(roughness));
        return m;
    };

    const Value suelo = api.call("Scene.create", {Value("Suelo"), Value(Vec3{0, 0, 0})});
    const Value m = api.call("Mesh.new", {Value("Rampa")});
    api.set("vertices", vec3s({{-5, 0, -5}, {5, 0, -5}, {5, 0, 5}, {-5, 0, 5}}), m);
    api.set("uv", vec3s({{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}}), m);
    api.set("triangles", ints({0, 2, 1, 0, 3, 2}), m);
    api.call("recalculateNormals", {}, m);
    api.call("setMaterial", {Value(0), material({0.2f, 0.8f, 0.3f}, 0.4)}, m);
    api.set("mesh", m, suelo);
    api.call("Entity:addComponent", {Value("MeshCollider")}, suelo);
    const Value e = api.call("Scene.create", {Value("Bola"), Value(Vec3{0, 3, 0})});
    api.set("mesh", api.call("Mesh.sphere", {Value(0.5)}), e);
    api.call("Entity:addComponent", {Value("SphereCollider")}, e);
    api.call("Entity:addComponent", {Value("Rigidbody")}, e);
    const Value normals = api.get("normals", m);
    const double vertices = api.get("vertexCount", m).asNumber();
    const double triangles = api.get("triangleCount", m).asNumber();
    std::printf("  (%g vertices, %g triangulos)\n", vertices, triangles);
    check(vertices == 4 && triangles == 2 && normals.isArray() && std::abs(normals[0].asVec3().y - 1.0f) < 1e-4f,
          "Mesh.new, vertices, uv, triangles y recalculateNormals desde la API");
    const ecs::Entity floor = world.findByName("Suelo");
    const ecs::Entity ball = world.findByName("Bola");
    check(floor.valid() && floor.has<ecs::MeshRenderer>() && floor.get<ecs::MeshRenderer>().mesh &&
              floor.get<ecs::MeshRenderer>().mesh->materials.size() == 1 && floor.has<physics::MeshCollider>(),
          "entity.mesh anade el MeshRenderer y addComponent el MeshCollider");
    check(ball.valid() && ball.get<ecs::MeshRenderer>().mesh && ball.get<ecs::MeshRenderer>().mesh->vertices.size() > 100,
          "Mesh.sphere desde la API");
    // La bola cae sobre la malla y se para en ella.
    ball.get<physics::Rigidbody>().interpolate = false;
    for (int i = 0; i < 180; ++i) physics.update(world, 1.0f / 60.0f);
    const float rest = ball.worldPosition().y;
    std::printf("  (la bola reposa en y = %.2f)\n", static_cast<double>(rest));
    check(std::abs(rest - 0.5f) < 0.08f, "un Rigidbody choca con la malla creada por codigo");
    // Bajar la malla 2 m: el MeshCollider se rehace y la bola cae hasta ella.
    {
        const Value floor_mesh = api.get("mesh", api.call("Scene.find", {Value("Suelo")}));
        const Value v = api.get("vertices", floor_mesh);
        Value::Array moved;
        for (std::size_t i = 0; i < v.size(); ++i) moved.emplace_back(v[i].asVec3() - Vec3{0, 2, 0});
        api.set("vertices", Value(std::move(moved)), floor_mesh);
    }
    for (int i = 0; i < 120; ++i) physics.update(world, 1.0f / 60.0f);
    std::printf("  (tras bajar la malla, y = %.2f)\n", static_cast<double>(ball.worldPosition().y));
    check(std::abs(ball.worldPosition().y + 1.5f) < 0.15f, "al cambiar la malla se rehace su MeshCollider");
    // Errores claros.
    {
        const Value bad = api.call("Mesh.new");
        api.set("vertices", vec3s({{0, 0, 0}}), bad);
        api.set("triangles", ints({0, 1, 2}), bad);
        check(api.call("validate", {}, bad).asString().find("vertice 1") != std::string::npos,
              "mesh:validate() explica que falla");
    }
    // El ejemplo "Terreno procedural" del manual (docs/manual/ejemplo-terreno.html).
    {
        const Value terreno = api.call("Scene.create", {Value("Terreno")});
        const float tamano = 60.0f, altura = 4.0f;
        const Value malla = api.call("Mesh.plane", {Value(tamano), Value(tamano), Value(80), Value(80)});
        const Value v = api.get("vertices", malla);
        Value::Array out;
        for (std::size_t i = 0; i < v.size(); ++i) {
            Vec3 p = v[i].asVec3();
            p.y = (std::sin(p.x * 0.15f) + std::cos(p.z * 0.12f)) * altura * 0.5f;
            out.emplace_back(p);
        }
        api.set("vertices", Value(std::move(out)), malla);
        api.call("recalculateNormals", {}, malla);
        api.call("recalculateTangents", {}, malla);
        api.call("setMaterial", {Value(0), material({0.35f, 0.6f, 0.25f}, 0.9)}, malla);
        api.set("mesh", malla, terreno);
        api.call("Entity:addComponent", {Value("MeshCollider")}, terreno);
        const std::string summary = std::to_string(static_cast<int>(api.get("vertexCount", malla).asNumber())) + " " +
                                    std::to_string(static_cast<int>(api.get("triangleCount", malla).asNumber())) + " " +
                                    api.call("validate", {}, malla).asString();
        std::printf("  (terreno de la doc: %s)\n", summary.c_str());
        check(summary == "6561 12800 " && world.findByName("Terreno").has<physics::MeshCollider>(),
              "el ejemplo de terreno procedural de la documentacion funciona");
    }
    check(scripts.errors().empty(), "sin errores de los scripts");
    scripts.stop();
    physics.stop();
}

void testMaterials() {
    std::printf("Materiales y efectos\n");
    const auto wire = ecs::Mesh::wireCube(Vec3{1.0f, 1.0f, 1.0f}, 0.02f);
    check(wire->validate().empty() && wire->triangleCount() == 12 * 12 && outward(*wire) &&
              std::abs(wire->boundsMax().x - 0.51f) < 1e-4f,
          "wireCube: 12 barras con las caras hacia fuera");

    // Una textura en Assets, repetida 2 x 3 en la submalla 1.
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "cramion_mesh_tests";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root / "Textures");
    asset::ImageRgba8 img;
    img.width = img.height = 4;
    img.pixels.assign(4 * 4 * 4, 200);
    img.pixels[3] = 0;  // un pixel transparente: recorte por alfa
    asset::saveImagePng(root / "Textures" / "rejilla.png", img);
    ecs::Mesh m = *ecs::Mesh::quad();
    m.setTriangles({0, 1, 2}, 0);
    m.setTriangles({0, 2, 3}, 1);
    m.materials.resize(2);
    m.materials[1].texture = "Textures/rejilla.png";
    m.materials[1].normal_map = "Textures/no_existe.png";
    m.materials[1].tiling = core::Vec2{2.0f, 3.0f};
    asset::ModelData data = m.toModelData(root);
    check(data.textures.size() == 1 && data.materials[1].albedo_texture == 0 && data.materials[1].normal_texture == -1 &&
              data.materials[0].albedo_texture == -1,
          "texturas por submalla desde Assets (las que no existen, sin textura)");
    check(std::abs(data.vertices[3].uv.x - 0.0f) < 1e-6f && std::abs(data.vertices[3].uv.y - 0.0f) < 1e-6f &&
              std::abs(data.vertices[2].uv.x - 2.0f) < 1e-6f,
          "repeticion de la textura en las UV de su submalla");
    asset::finalizeModel(data, "prueba");
    check(data.textures[0].width == 4 && !data.textures[0].pixels.empty(), "se decodifican al subirla");

    // Desde los scripts: solo factores = actualizacion en vivo; texturas = resubir.
    using scripting::api::Value;
    const auto obj = [](std::initializer_list<std::pair<const char*, Value>> fields) {
        Value o = Value::object();
        for (const auto& [key, value] : fields) o.set(key, value);
        return o;
    };
    physics::registerPhysicsComponents();
    ui::registerUiComponents();
    assets::MaterialAsset glow;
    glow.emissive = Vec3{1.0f, 0.5f, 0.1f};
    glow.emissive_intensity = 4.0f;
    std::filesystem::create_directories(root / "Materials");
    assets::saveMaterial(glow, root / "Materials" / "Brillo.crmat");
    ecs::World world;
    scripting::ScriptSystem scripts;
    scripts.setAssetsRoot(root);
    scripts.start(world);
    scripting::api::NativeApi& api = scripts.nativeApi();
    const Value efectos = api.call("Scene.create", {Value("Efectos")});
    api.set("mesh", api.call("Mesh.cube", {Value(1)}), efectos);
    const Value malla = api.get("mesh", efectos);
    const ecs::Entity e = world.findByName("Efectos");
    ecs::Mesh& mesh = *e.get<ecs::MeshRenderer>().mesh;
    api.call("setMaterial",
             {Value(0), obj({{"color", Value(Vec3{1, 0, 0})}, {"emission", Value(Vec3{1, 1, 0})}, {"emissionIntensity", Value(3)}})},
             malla);
    const std::uint64_t v1 = mesh.version(), mv1 = mesh.materialVersion();
    api.call("setMaterial", {Value(0), obj({{"emissionIntensity", Value(5)}})}, malla);  // mismo hueco ya creado
    const std::uint64_t v2 = mesh.version(), mv2 = mesh.materialVersion();
    check(v2 == v1 && mv2 > mv1 && mesh.materials[0].emission_intensity == 5.0f,
          "cambiar el brillo o el color no vuelve a subir la malla (efectos por frame)");
    api.call("setMaterial", {Value(0), obj({{"texture", Value("Textures/rejilla.png")}, {"tiling", Value(Vec3{4, 4, 0})}})}, malla);
    check(mesh.version() > v2 && mesh.materials[0].texture == "Textures/rejilla.png" && mesh.materials[0].tiling.x == 4.0f,
          "cambiar la textura o la repeticion si la vuelve a subir");
    const Value got = api.call("getMaterial", {Value(0)}, malla);
    check(got["texture"].asString() == "Textures/rejilla.png" && got["emissionIntensity"].asNumber() == 5.0,
          "getMaterial devuelve el material");
    // Un .crmat en el hueco 1 del MeshRenderer, y sin sombras.
    const Value found = api.call("Scene.find", {Value("Efectos")});
    api.set("castShadows", Value(false), found);
    const Value set = api.call("Entity:setMaterial", {Value(1), Value("Materials/Brillo")}, found);
    const ecs::MeshRenderer& r = e.get<ecs::MeshRenderer>();
    check(set.truthy() && r.materials.size() == 2 && r.materials[1].uuid == glow.uuid && !r.materials[0].valid() &&
              r.cast_shadows == ecs::ShadowCasting::Off,
          "entity().setMaterial pone un .crmat en un hueco; castShadows");
    // Interfaz: imagen, transparencia, posicion y tamano.
    ecs::Entity icon = world.create("Icono");
    icon.add<ui::RectTransform>();
    icon.add<ui::Image>();
    const Value i = api.call("Scene.find", {Value("Icono")});
    api.set("texture", Value("Voxel/Iconos/stone.png"), i);
    api.set("alpha", Value(0.5), i);
    api.set("uiPosition", Value(Vec3{10, -20, 0}), i);
    api.set("uiSize", Value(Vec3{64, 32, 0}), i);
    check(icon.get<ui::Image>().texture == "Voxel/Iconos/stone.png" && icon.get<ui::Image>().alpha == 0.5f &&
              icon.get<ui::RectTransform>().position.y == -20.0f && icon.get<ui::RectTransform>().size.x == 64.0f,
          "texture, alpha, uiPosition y uiSize de la interfaz");
    // El ejemplo "Varios materiales y efectos" del manual (docs/manual/ejemplo-efectos.html).
    const Value cristal = api.call("Scene.create", {Value("Cristal")});
    const Value cubo = api.call("Mesh.cube", {Value(1)});
    const Value tris = api.get("triangles", cubo);
    Value::Array lados, tapas;
    for (std::size_t t = 0; t < tris.size(); t += 3) {
        Value::Array& destino = (t >= 12 && t < 24) ? tapas : lados;
        for (std::size_t k = 0; k < 3; ++k) destino.push_back(tris[t + k]);
    }
    api.call("setTriangles", {Value(std::move(lados)), Value(0)}, cubo);
    api.call("setTriangles", {Value(std::move(tapas)), Value(1)}, cubo);
    api.call("setMaterial",
             {Value(0), obj({{"texture", Value("Textures/piedra.png")}, {"normalMap", Value("Textures/piedra_n.png")},
                             {"tiling", Value(Vec3{2, 2, 0})}})},
             cubo);
    api.call("setMaterial",
             {Value(1), obj({{"color", Value(Vec3{0.2f, 0.6f, 1})}, {"emission", Value(Vec3{0.2f, 0.6f, 1})},
                             {"emissionIntensity", Value(4)}})},
             cubo);
    api.set("mesh", cubo, cristal);
    const bool doc = api.call("getTriangles", {Value(0)}, cubo).size() == 24 && api.call("getTriangles", {Value(1)}, cubo).size() == 12;
    ecs::Mesh& crystal = *world.findByName("Cristal").get<ecs::MeshRenderer>().mesh;
    const std::uint64_t before_pulse = crystal.version();
    api.call("setMaterial", {Value(1), obj({{"emissionIntensity", Value(3.0 + std::sin(1.3 * 4) * 2)}})}, cubo);
    // Todo lo de la submalla 1 esta en +Y o -Y.
    bool caps = true;
    for (const std::uint32_t k : crystal.triangles(1)) caps = caps && std::abs(std::abs(crystal.vertices[k].y) - 0.5f) < 1e-5f;
    check(doc && crystal.subMeshCount() == 2 && crystal.triangles(0).size() == 24 && crystal.triangles(1).size() == 12 && caps &&
              crystal.version() == before_pulse,
          "el ejemplo de varios materiales y efectos de la documentacion funciona");
    check(scripts.errors().empty(), "sin errores de los scripts");
    scripts.stop();
    std::filesystem::remove_all(root, ec);
}

// Clusteres del importador: el mismo suelo en metros y en centimetros da el
// mismo numero de submallas (antes, en cm, eran celdas de 5 cm: miles).
asset::ModelData gridModel(float unit) {
    constexpr int kSide = 200;  // 200x200 quads = 80000 triangulos
    asset::ModelData m{};
    m.bones.push_back(asset::Bone{"root", 0, core::Mat4::identity()});
    m.materials.push_back(asset::MaterialData{});
    for (int z = 0; z <= kSide; ++z) {
        for (int x = 0; x <= kSide; ++x) {
            asset::SkinnedVertex v{};
            v.position = Vec3{x * 0.5f * unit, 0.0f, z * 0.5f * unit};
            m.vertices.push_back(v);
        }
    }
    asset::SubMesh sub{};
    sub.node = 0;
    for (int z = 0; z < kSide; ++z) {
        for (int x = 0; x < kSide; ++x) {
            const auto i = static_cast<std::uint32_t>(z * (kSide + 1) + x);
            for (const std::uint32_t k : {i, i + kSide + 1, i + 1, i + 1, i + kSide + 1, i + kSide + 2}) {
                m.indices.push_back(k);
            }
        }
    }
    sub.index_count = static_cast<std::uint32_t>(m.indices.size());
    m.submeshes.push_back(sub);
    return m;
}

void testClusters() {
    std::printf("\n[Clusteres]\n");
    asset::ModelData meters = gridModel(1.0f);
    asset::ModelData centimeters = gridModel(100.0f);
    const std::size_t triangles = meters.indices.size() / 3;
    asset::clusterSubmeshes(meters);
    asset::clusterSubmeshes(centimeters);
    std::printf("  metros %zu, centimetros %zu submallas\n", meters.submeshes.size(),
                centimeters.submeshes.size());
    check(meters.submeshes.size() == centimeters.submeshes.size(), "mismos clusteres en m y cm");
    check(centimeters.submeshes.size() > 1 && centimeters.submeshes.size() <= triangles / 1024 + 1,
          "clusteres acotados por triangulos");
    std::size_t indices = 0;
    for (const asset::SubMesh& s : centimeters.submeshes) indices += s.index_count;
    check(indices == centimeters.indices.size(), "no se pierden triangulos");
    check(!asset::isOverClustered(centimeters), "recien agrupado no se reagrupa");

    // Como un .crdata viejo: una submalla por quad.
    asset::ModelData old = gridModel(100.0f);
    old.submeshes.clear();
    for (std::uint32_t first = 0; first < old.indices.size(); first += 6) {
        asset::SubMesh s{};
        s.first_index = first;
        s.index_count = 6;
        s.node = 0;
        old.submeshes.push_back(s);
    }
    check(asset::isOverClustered(old), "detecta un modelo sobre-agrupado");
    asset::clusterSubmeshes(old);
    check(old.submeshes.size() == centimeters.submeshes.size(), "reagrupado como uno nuevo");
}

// El importador informa de su avance (lo lee la barra del editor).
void testImportProgress() {
    std::printf("\n[Progreso de importacion]\n");
    std::error_code ec;
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "CramionImportProgressTest";
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root, ec);
    const std::filesystem::path obj = root / "quad.obj";
    std::ofstream(obj, std::ios::binary) << "v 0 0 0\nv 1 0 0\nv 1 1 0\nv 0 1 0\nf 1 2 3\nf 1 3 4\n";
    assets::ImportProgress progress;
    check(progress.fraction() == 0.0f && progress.stage() == "En cola", "empieza en cola");
    const assets::ImportResult result = assets::importAny(obj, root / "Assets", &progress);
    check(result.ok, "importa el .obj");
    check(progress.fraction() == 1.0f, "termina al 100 %");
    check(progress.stage() == "Terminado", "ultima etapa: Terminado");
    std::filesystem::remove_all(root, ec);
}

// Formas de mezcla (morph targets): bloque BSHP versionado al final de la
// pieza (cache y .crdata), retrocompatible en los dos sentidos.
void testBlendShapeStorage() {
    std::printf("\n[Formas de mezcla: guardado]\n");
    asset::ModelData model{};
    model.name = "Cara";
    std::vector<asset::SkinnedVertex>& vertices = model.vertices.mut();
    for (int i = 0; i < 4; ++i) {
        asset::SkinnedVertex v{};
        v.position = Vec3{static_cast<float>(i), 0.0f, 0.0f};
        v.normal = Vec3{0.0f, 1.0f, 0.0f};
        v.weights[0] = 1.0f;
        vertices.push_back(v);
    }
    model.indices = std::vector<std::uint32_t>{0, 1, 2, 0, 2, 3};
    asset::SubMesh sub{};
    sub.index_count = 6;
    model.submeshes.push_back(sub);
    model.vertex_colors = std::vector<std::uint32_t>{1u, 2u, 3u, 4u};
    model.materials.push_back(asset::MaterialData{});
    asset::BlendShape smile{};
    smile.name = "Smile";
    smile.default_weight = 0.25f;
    smile.vertices = {1, 3};
    smile.position_deltas = {Vec3{0.0f, 1.0f, 0.0f}, Vec3{0.0f, 2.0f, 0.0f}};
    smile.normal_deltas = {Vec3{1.0f, 0.0f, 0.0f}, Vec3{0.0f, 0.0f, 0.0f}};
    model.blend_shapes.push_back(smile);
    asset::AnimationClip clip{};
    clip.name = "Hablar";
    clip.duration = 2.0f;
    asset::BlendShapeTrack track{};
    track.shape = 0;
    track.keys = {{0.0f, 0.0f}, {2.0f, 1.0f}};
    clip.blend_tracks.push_back(track);
    model.animations.push_back(clip);

    std::stringstream stream(std::ios::in | std::ios::out | std::ios::binary);
    asset::writeModelPayload(stream, model);
    const std::string bytes = stream.str();
    std::stringstream in(bytes, std::ios::in | std::ios::binary);
    asset::ModelData read{};
    check(asset::readModelPayload(in, read, false, static_cast<std::streampos>(bytes.size())), "se lee");
    check(read.blend_shapes.size() == 1 && read.blend_shapes[0].name == "Smile", "la forma vuelve");
    if (!read.blend_shapes.empty()) {
        const asset::BlendShape& s = read.blend_shapes[0];
        check(s.vertices == smile.vertices && s.position_deltas.size() == 2 && s.normal_deltas.size() == 2 &&
                  std::abs(s.position_deltas[1].y - 2.0f) < 1e-6f && std::abs(s.default_weight - 0.25f) < 1e-6f,
              "con sus vertices, deltas y peso");
    }
    check(read.vertex_colors.size() == 4, "el color de vertice sigue (va antes)");
    check(read.animations.size() == 1 && read.animations[0].blend_tracks.size() == 1 &&
              read.animations[0].blend_tracks[0].keys.size() == 2,
          "la pista de la toma vuelve");

    // Un lector viejo para en la primera etiqueta que no conoce: aqui, se
    // corta la pieza justo antes de BSHP (lo que veria un .crdata antiguo).
    asset::ModelData no_shapes = model;
    no_shapes.blend_shapes.clear();
    std::stringstream old_stream(std::ios::in | std::ios::out | std::ios::binary);
    asset::writeModelPayload(old_stream, no_shapes);
    const std::string old_bytes = old_stream.str();
    check(bytes.compare(0, old_bytes.size(), old_bytes) == 0, "sin formas, los mismos bytes que antes");
    std::stringstream old_in(old_bytes, std::ios::in | std::ios::binary);
    asset::ModelData old_read{};
    check(asset::readModelPayload(old_in, old_read, false, static_cast<std::streampos>(old_bytes.size())) &&
              old_read.blend_shapes.empty() && old_read.vertex_colors.size() == 4,
          "un .crdata antiguo (sin el bloque) se lee igual");

    // Version futura del bloque y otro bloque detras: se saltan.
    std::string future = bytes;
    const std::size_t tag = old_bytes.size();
    future[tag + 4] = 9;  // version del bloque (u32 tras la etiqueta)
    future += std::string("ZZZZ", 4) + std::string(8, '\0');
    std::stringstream future_in(future, std::ios::in | std::ios::binary);
    asset::ModelData future_read{};
    check(asset::readModelPayload(future_in, future_read, false, static_cast<std::streampos>(future.size())) &&
              future_read.blend_shapes.empty() && future_read.vertex_colors.size() == 4,
          "una version futura del bloque se salta");

    // Bloque danado (indice fuera del modelo): el modelo se lee sin formas.
    asset::ModelData bad = model;
    bad.blend_shapes[0].vertices[1] = 99;
    std::stringstream bad_stream(std::ios::in | std::ios::out | std::ios::binary);
    asset::writeModelPayload(bad_stream, bad);
    const std::string bad_bytes = bad_stream.str();
    std::stringstream bad_in(bad_bytes, std::ios::in | std::ios::binary);
    asset::ModelData bad_read{};
    check(asset::readModelPayload(bad_in, bad_read, false, static_cast<std::streampos>(bad_bytes.size())) &&
              bad_read.blend_shapes.empty() && bad_read.indices.size() == 6,
          "bloque danado: el modelo vale sin formas");

    // Tamano del bloque imposible (u64 tras etiqueta y version) y cuentas
    // gigantes dentro: el modelo se lee sin formas, sin reservar gigas.
    std::string huge = bytes;
    for (int i = 0; i < 8; ++i) huge[tag + 8 + static_cast<std::size_t>(i)] = static_cast<char>(0x7F);
    std::stringstream huge_in(huge, std::ios::in | std::ios::binary);
    asset::ModelData huge_read{};
    check(asset::readModelPayload(huge_in, huge_read, false, static_cast<std::streampos>(huge.size())) &&
              huge_read.blend_shapes.empty() && huge_read.vertex_colors.size() == 4 && huge_read.indices.size() == 6,
          "tamano de bloque imposible: el modelo vale sin formas");
    std::string giant = bytes;
    // Cuenta de vertices de la primera forma: tras etiqueta (4), version (4),
    // tamano (8), numero de formas (8), nombre (8 + 5) y peso (4).
    const std::size_t vertex_count = tag + 4 + 4 + 8 + 8 + 8 + 5 + 4;
    for (int i = 0; i < 8; ++i) giant[vertex_count + static_cast<std::size_t>(i)] = static_cast<char>(0x40);
    std::stringstream giant_in(giant, std::ios::in | std::ios::binary);
    asset::ModelData giant_read{};
    check(asset::readModelPayload(giant_in, giant_read, false, static_cast<std::streampos>(giant.size())) &&
              giant_read.blend_shapes.empty() && giant_read.animations.size() == 1 &&
              giant_read.animations[0].blend_tracks.empty(),
          "cuenta gigante dentro del bloque: sin formas ni pistas");

    // Aplicarlas en la CPU y escalar.
    const std::vector<asset::SkinnedVertex> moved = asset::applyBlendShapes(model, {0.5f});
    check(std::abs(moved[1].position.y - 0.5f) < 1e-6f && std::abs(moved[3].position.y - 1.0f) < 1e-6f &&
              std::abs(moved[0].position.y) < 1e-6f,
          "applyBlendShapes: base + peso * delta");
    check(std::abs(core::length(moved[1].normal) - 1.0f) < 1e-5f && moved[1].normal.x > 0.1f,
          "las normales se mueven y se renormalizan");
    check(std::abs(asset::sampleBlendShapeTrack(track, 1.0f) - 0.5f) < 1e-6f &&
              std::abs(asset::sampleBlendShapeTrack(track, 5.0f) - 1.0f) < 1e-6f,
          "sampleBlendShapeTrack interpola y se queda en el extremo");
    check(asset::findBlendShape(model, "Smile") == 0 && asset::findBlendShape(model, "X") == -1, "findBlendShape");
    asset::scaleModel(model, 2.0f);
    check(std::abs(model.blend_shapes[0].position_deltas[1].y - 4.0f) < 1e-6f, "scaleModel escala las deltas");
}

// Formas de mezcla, segunda tanda (RM2-morph): empaquetado para morph.comp
// (misma cuenta que applyBlendShapes), formas intermedias, extension IBTW del
// bloque BSHP, pesos del Animator (clip, fundido, capas), pesos por entidad
// (MeshRenderer, escena y API de scripts) y pistas en los .cranim.
void testBlendShapeGpu() {
    std::printf("\n[Formas de mezcla: GPU, intermedias, Animator, API y .cranim]\n");
    asset::ModelData model{};
    model.name = "Cara";
    std::vector<asset::SkinnedVertex>& vertices = model.vertices.mut();
    for (int i = 0; i < 5; ++i) {
        asset::SkinnedVertex v{};
        v.position = Vec3{static_cast<float>(i), 0.0f, 0.0f};
        v.normal = Vec3{0.0f, 1.0f, 0.0f};
        v.weights[0] = 1.0f;
        vertices.push_back(v);
    }
    model.indices = std::vector<std::uint32_t>{0, 1, 2, 0, 2, 3, 0, 3, 4};
    asset::SubMesh sub{};
    sub.index_count = 9;
    model.submeshes.push_back(sub);
    model.materials.push_back(asset::MaterialData{});
    model.nodes.push_back(asset::Node{"Cara", -1, core::Mat4::identity()});
    model.bones.push_back(asset::Bone{"Cara", 0, core::Mat4::identity()});
    // "Open": la forma en 1 sube los vertices 1 y 2; su intermedia en 0.5 solo
    // sube el 1 (0.2). "Blink": el 2 y el 4, con normal.
    asset::BlendShape open{};
    open.name = "Open";
    open.vertices = {1, 2};
    open.position_deltas = {Vec3{0.0f, 1.0f, 0.0f}, Vec3{0.0f, 2.0f, 0.0f}};
    asset::BlendShapeInBetween half{};
    half.weight = 0.5f;
    half.vertices = {1};
    half.position_deltas = {Vec3{0.0f, 0.2f, 0.0f}};
    open.in_betweens.push_back(half);
    asset::BlendShape blink{};
    blink.name = "Blink";
    blink.default_weight = 0.0f;
    blink.vertices = {2, 4};
    blink.position_deltas = {Vec3{1.0f, 0.0f, 0.0f}, Vec3{0.0f, 0.0f, 1.0f}};
    blink.normal_deltas = {Vec3{1.0f, 0.0f, 0.0f}, Vec3{0.0f, 0.0f, 0.0f}};
    model.blend_shapes = {open, blink};

    // --- Pesos de los destinos (intermedias) ---
    std::vector<float> targets;
    const float w025[2] = {0.25f, 0.0f};
    check(asset::blendShapeTargetCount(model) == 3, "3 destinos: Open, su intermedia y Blink");
    check(asset::blendShapeTargetWeights(model, w025, 2, targets) && targets.size() == 3 &&
              std::abs(targets[0]) < 1e-6f && std::abs(targets[1] - 0.5f) < 1e-6f && targets[2] == 0.0f,
          "Open 0.25: la intermedia a la mitad, la forma a 0");
    const float w075[2] = {0.75f, 0.0f};
    asset::blendShapeTargetWeights(model, w075, 2, targets);
    check(std::abs(targets[0] - 0.5f) < 1e-6f && std::abs(targets[1] - 0.5f) < 1e-6f,
          "Open 0.75: mitad de la intermedia y mitad de la forma");
    const float w15[2] = {1.5f, 0.0f};
    asset::blendShapeTargetWeights(model, w15, 2, targets);
    check(std::abs(targets[0] - 2.0f) < 1e-6f && std::abs(targets[1] + 1.0f) < 1e-6f,
          "Open 1.5: el ultimo tramo se extrapola (como el FBX SDK)");
    const float zero[2] = {0.0f, 0.0f};
    check(!asset::blendShapeTargetWeights(model, zero, 2, targets), "todo a 0: nada que deformar (coste cero)");
    const std::vector<asset::SkinnedVertex> quarter = asset::applyBlendShapes(model, {0.25f});
    check(std::abs(quarter[1].position.y - 0.1f) < 1e-6f && std::abs(quarter[2].position.y) < 1e-6f,
          "applyBlendShapes con la intermedia (0.25 -> vertice 1 a 0.1, el 2 quieto)");

    // --- Empaquetado de morph.comp: la misma cuenta ---
    const asset::PackedBlendShapes packed = asset::packBlendShapes(model);
    check(packed.targets == 3 && packed.offsets.size() == 6 && packed.offsets[5] == 5 && packed.entries.size() == 40,
          "packBlendShapes: tramos por vertice y 5 entradas de 8 floats");
    bool same = true;
    for (const std::vector<float>& weights : {std::vector<float>{0.25f, 0.0f}, std::vector<float>{0.75f, 0.6f},
                                              std::vector<float>{1.0f, 1.0f}, std::vector<float>{1.3f, -0.4f}}) {
        const std::vector<asset::SkinnedVertex> reference = asset::applyBlendShapes(model, weights);
        asset::blendShapeTargetWeights(model, weights.data(), weights.size(), targets);
        std::vector<asset::SkinnedVertex> gpu(model.vertices.size());
        asset::applyPackedBlendShapes(model, packed, targets.data(), gpu.data());
        for (std::size_t v = 0; v < gpu.size(); ++v) {
            same = same && core::length(gpu[v].position - reference[v].position) < 1e-5f &&
                   core::length(gpu[v].normal - reference[v].normal) < 1e-5f;
        }
    }
    check(same, "applyPackedBlendShapes (lo que hace morph.comp) = applyBlendShapes");
    // --- Lo que crece la esfera: solo las formas con peso ---
    check(packed.reach.size() == 3 && std::abs(packed.reach[0] - 2.0f) < 1e-6f &&
              std::abs(packed.reach[1] - 0.2f) < 1e-6f && std::abs(packed.reach[2] - 1.0f) < 1e-6f,
          "alcance de cada destino: su delta mayor");
    check(asset::blendShapeReach(packed.reach, {0.0f, 0.0f, 0.0f}) == 0.0f &&
              std::abs(asset::blendShapeReach(packed.reach, {0.0f, 0.0f, 0.5f}) - 0.5f) < 1e-6f,
          "las formas a 0 no agrandan la esfera");
    bool inside = true;
    for (const std::vector<float>& weights : {std::vector<float>{0.25f, 0.0f}, std::vector<float>{0.75f, 0.6f},
                                              std::vector<float>{1.0f, 1.0f}, std::vector<float>{1.5f, -0.4f}}) {
        asset::blendShapeTargetWeights(model, weights.data(), weights.size(), targets);
        const float reach = asset::blendShapeReach(packed.reach, targets);
        const std::vector<asset::SkinnedVertex> moved = asset::applyBlendShapes(model, weights);
        for (std::size_t v = 0; v < moved.size(); ++v) {
            inside = inside && core::length(moved[v].position - model.vertices[v].position) <= reach + 1e-5f;
        }
    }
    check(inside, "ningun vertice se sale de lo que crece la esfera");
    asset::ModelData no_shapes = model;
    no_shapes.blend_shapes.clear();
    check(asset::packBlendShapes(no_shapes).empty() && asset::blendShapeTargetCount(no_shapes) == 0,
          "sin formas: nada que subir");

    // --- Extension IBTW del bloque BSHP ---
    {
        std::stringstream stream(std::ios::in | std::ios::out | std::ios::binary);
        asset::writeModelPayload(stream, model);
        const std::string bytes = stream.str();
        std::stringstream in(bytes, std::ios::in | std::ios::binary);
        asset::ModelData read{};
        check(asset::readModelPayload(in, read, false, static_cast<std::streampos>(bytes.size())) &&
                  read.blend_shapes.size() == 2 && read.blend_shapes[0].in_betweens.size() == 1 &&
                  std::abs(read.blend_shapes[0].in_betweens[0].weight - 0.5f) < 1e-6f &&
                  read.blend_shapes[0].in_betweens[0].vertices == std::vector<std::uint32_t>{1} &&
                  read.blend_shapes[1].in_betweens.empty(),
              "las intermedias vuelven del .crdata");
        // Sin intermedias: el bloque es el de la primera tanda (sin la extension).
        asset::ModelData plain = model;
        plain.blend_shapes[0].in_betweens.clear();
        std::stringstream plain_stream(std::ios::in | std::ios::out | std::ios::binary);
        asset::writeModelPayload(plain_stream, plain);
        check(plain_stream.str().find("IBTW") == std::string::npos && bytes.find("IBTW") != std::string::npos,
              "sin intermedias no se escribe la extension");
        // Un lector de la primera tanda salta al final del bloque por su
        // tamano: la extension queda dentro (lo que venga detras sigue igual).
        std::string tail = bytes + std::string("ZZZZ", 4) + std::string(8, '\0');
        std::stringstream tail_in(tail, std::ios::in | std::ios::binary);
        asset::ModelData tail_read{};
        check(asset::readModelPayload(tail_in, tail_read, false, static_cast<std::streampos>(tail.size())) &&
                  tail_read.blend_shapes.size() == 2 && tail_read.blend_shapes[0].in_betweens.size() == 1,
              "la extension va dentro del tamano del bloque");
        // Extension danada (indice fuera del modelo): sin formas, el modelo vale.
        asset::ModelData bad = model;
        bad.blend_shapes[0].in_betweens[0].vertices[0] = 77;
        std::stringstream bad_stream(std::ios::in | std::ios::out | std::ios::binary);
        asset::writeModelPayload(bad_stream, bad);
        const std::string bad_bytes = bad_stream.str();
        std::stringstream bad_in(bad_bytes, std::ios::in | std::ios::binary);
        asset::ModelData bad_read{};
        check(asset::readModelPayload(bad_in, bad_read, false, static_cast<std::streampos>(bad_bytes.size())) &&
                  bad_read.blend_shapes.empty() && bad_read.indices.size() == 9,
              "intermedia danada: el modelo vale sin formas");
        // Peso de intermedia imposible (NaN o fuera de (0, 1), el importador
        // nunca los da): tambien danada.
        bool rejected = true;
        for (const float weight : {std::nanf(""), 1.0f, 0.0f, -0.5f}) {
            asset::ModelData odd = model;
            odd.blend_shapes[0].in_betweens[0].weight = weight;
            std::stringstream odd_stream(std::ios::in | std::ios::out | std::ios::binary);
            asset::writeModelPayload(odd_stream, odd);
            const std::string odd_bytes = odd_stream.str();
            std::stringstream odd_in(odd_bytes, std::ios::in | std::ios::binary);
            asset::ModelData odd_read{};
            rejected = rejected &&
                       asset::readModelPayload(odd_in, odd_read, false, static_cast<std::streampos>(odd_bytes.size())) &&
                       odd_read.blend_shapes.empty() && odd_read.indices.size() == 9;
        }
        check(rejected, "peso de intermedia imposible (NaN, 1, 0, negativo): el modelo vale sin formas");
    }
    asset::ModelData scaled = model;
    asset::scaleModel(scaled, 2.0f);
    check(std::abs(scaled.blend_shapes[0].in_betweens[0].position_deltas[0].y - 0.4f) < 1e-6f,
          "scaleModel escala tambien las intermedias");

    // --- Animator: pistas de peso de los clips ---
    asset::AnimationClip talk{};
    talk.name = "Hablar";
    talk.duration = 2.0f;
    asset::BlendShapeTrack track{};
    track.shape = 1;  // Blink
    track.keys = {{0.0f, 0.0f}, {2.0f, 1.0f}};
    talk.blend_tracks.push_back(track);
    asset::AnimationClip idle{};
    idle.name = "Quieto";
    idle.duration = 2.0f;
    model.animations = {talk, idle};
    model.blend_shapes[1].default_weight = 0.2f;
    anim::Animator animator(model);
    check(animator.blendShapeWeights().size() == 2 && std::abs(animator.blendShapeWeights()[1] - 0.2f) < 1e-6f &&
              animator.blendShapeAnimated()[1] == 0,
          "Animator en reposo: los pesos por defecto, sin animar");
    animator.play(0);
    animator.setTime(1.0f);
    check(std::abs(animator.blendShapeWeights()[1] - 0.5f) < 1e-6f && animator.blendShapeAnimated()[1] == 1 &&
              animator.blendShapeAnimated()[0] == 0,
          "play + evaluate: la pista de Blink a mitad (0.5)");
    const std::vector<anim::ClipSample> fade = {anim::ClipSample{0, 2.0f, 0.5f}, anim::ClipSample{1, 0.0f, 0.5f}};
    animator.evaluateBlend(fade);
    check(std::abs(animator.blendShapeWeights()[1] - 0.6f) < 1e-5f && animator.blendShapeAnimated()[1] == 1,
          "fundido 50/50 con un clip sin pista: (1 + 0.2 por defecto) / 2");
    anim::LayeredPosePlan plan;
    plan.base.push_back(anim::ClipSample{1, 0.0f, 1.0f});
    anim::PoseLayerJob& layer = plan.addLayer();
    layer.samples.push_back(anim::ClipSample{0, 2.0f, 1.0f});
    layer.weight = 0.5f;
    animator.evaluateLayered(plan);
    check(std::abs(animator.blendShapeWeights()[1] - 0.6f) < 1e-5f, "capa override al 50 %: entre 0.2 y 1");
    anim::PoseLayerJob& additive = plan.layers[0];
    additive.mode = anim::LayerBlendMode::Additive;
    additive.weight = 1.0f;  // referencia = el primer fotograma (0): suma 1
    animator.evaluateLayered(plan);
    check(std::abs(animator.blendShapeWeights()[1] - 1.2f) < 1e-5f, "capa aditiva: 0.2 + (1 - 0)");
    asset::ModelData plain_model = no_shapes;
    anim::Animator plain_animator(plain_model);
    check(plain_animator.blendShapeWeights().empty(), "un modelo sin formas no tiene pesos (coste cero)");

    // --- Transicion inercial (la de por defecto): los pesos no saltan ---
    {
        const float dt = 1.0f / 60.0f;
        anim::Inertializer inertial;
        std::vector<core::Mat4> locals(1, core::Mat4::identity());
        std::vector<float> seen = {1.0f, 0.0f};  // se veia Open entera
        std::vector<std::uint8_t> seen_on = {1, 0};
        inertial.apply(locals, dt);
        inertial.applyShapes(seen, seen_on, dt);
        inertial.start(locals, locals, 0.3f, dt);
        const std::vector<float> fresh = {0.0f, 0.0f};  // el estado nuevo no la anima
        inertial.startShapes(fresh);
        std::vector<float> now = fresh;
        std::vector<std::uint8_t> now_on = {0, 0};
        inertial.apply(locals, dt);
        inertial.applyShapes(now, now_on, dt);
        check(now[0] > 0.8f && now[0] < 1.0f && now_on[0] == 1 && now[1] == 0.0f && now_on[1] == 0,
              "transicion inercial: la forma baja desde lo que se veia (sin saltar)");
        for (int f = 0; f < 60; ++f) {
            now = fresh;
            now_on = {0, 0};
            inertial.apply(locals, dt);
            inertial.applyShapes(now, now_on, dt);
        }
        check(now[0] == 0.0f && now_on[0] == 0, "y al acabar, el peso nuevo");
        std::vector<float> none;
        std::vector<std::uint8_t> none_on;
        inertial.applyShapes(none, none_on, dt);
        inertial.startShapes(none);
        check(none.empty(), "sin formas, nada");
    }

    // --- UV2 de lightmap: los vertices que se duplican en las costuras llevan
    // las formas de su original (si no, la malla se abre al deformarla) ---
    {
        asset::ModelData lit = model;
        lighting::LightmapUvLayout layout{};
        layout.source_hash = lighting::lightmapMeshHash(lit);
        layout.source_vertices = static_cast<std::uint32_t>(lit.vertices.size());
        layout.source_indices = static_cast<std::uint32_t>(lit.indices.size());
        layout.duplicates = {2, 3};  // nuevos: 5 (copia del 2) y 6 (del 3)
        layout.patch_corner = {4};   // la esquina del vertice 2 en el segundo triangulo
        layout.patch_vertex = {5};
        layout.uv.assign(lit.vertices.size() + 2, 0u);
        check(lighting::applyLightmapUvs(lit, layout) && lit.vertices.size() == 7, "UV2 aplicada (2 duplicados)");
        const asset::BlendShape& open = lit.blend_shapes[0];
        const asset::BlendShape& blink = lit.blend_shapes[1];
        check(open.vertices == std::vector<std::uint32_t>{1, 2, 5} && open.position_deltas.size() == 3 &&
                  open.position_deltas[2].y == 2.0f && open.in_betweens.size() == 1 &&
                  open.in_betweens[0].vertices == std::vector<std::uint32_t>{1},
              "UV2: la copia del vertice 2 lleva su delta de Open (la intermedia no lo mueve)");
        check(blink.vertices == std::vector<std::uint32_t>{2, 4, 5} && blink.normal_deltas.size() == 3 &&
                  blink.normal_deltas[2].x == 1.0f,
              "UV2: y la de Blink, con su normal (el 3 no tiene formas)");
    }

    // --- MeshRenderer: escena (vacio no se escribe) y API de scripts ---
    {
        ecs::World world;
        ecs::Entity e = world.create("Cara");
        ecs::MeshRenderer& mr = e.add<ecs::MeshRenderer>();
        const std::string without = ecs::serializeWorld(world);
        check(without.find("blend_shapes") == std::string::npos, "sin pesos, la escena no lleva la clave");
        mr.blend_shapes.push_back(ecs::MeshRenderer::BlendShapeWeight{"Blink", 0.75f, -1});
        const std::string with = ecs::serializeWorld(world);
        ecs::World loaded;
        check(ecs::deserializeWorld(loaded, with) && loaded.findByName("Cara").valid() &&
                  loaded.findByName("Cara").get<ecs::MeshRenderer>().blend_shapes.size() == 1 &&
                  loaded.findByName("Cara").get<ecs::MeshRenderer>().blend_shapes[0].name == "Blink" &&
                  std::abs(loaded.findByName("Cara").get<ecs::MeshRenderer>().blend_shapes[0].weight - 0.75f) < 1e-6f,
              "los pesos por nombre vuelven de la escena");
        ecs::World old;
        check(ecs::deserializeWorld(old, without) && old.findByName("Cara").get<ecs::MeshRenderer>().blend_shapes.empty(),
              "una escena de antes se lee sin pesos");
        // Un script en la raiz de un personaje importado (sin MeshRenderer):
        // los pesos van al primer hijo con formas. Sin ninguno, nada.
        ecs::Entity root = world.create("Personaje");
        ecs::Entity body = world.create("Cuerpo", root);
        body.add<ecs::MeshRenderer>();
        world.create("Vacia");

        using scripting::api::Value;
        scripting::ScriptSystem scripts;
        scripts.setSkeletonHost(scripting::ScriptSystem::SkeletonHost{
            nullptr, nullptr, [&](ecs::Entity, float* scale) -> const asset::ModelData* {
                if (scale != nullptr) *scale = 1.0f;
                return &model;
            }});
        scripts.start(world);
        scripting::api::NativeApi& api = scripts.nativeApi();
        const Value cara = api.call("Scene.find", {Value("Cara")});
        check(api.call("Entity:blendShapeCount", {}, cara).asNumber() == 2.0 &&
                  api.call("Entity:blendShapeName", {Value(1)}, cara).asString() == "Blink" &&
                  api.call("Entity:blendShapeName", {Value(7)}, cara).isNil(),
              "blendShapeCount y blendShapeName");
        check(std::abs(api.call("Entity:getBlendShapeWeight", {Value("Blink")}, cara).asNumber() - 0.75) < 1e-6 &&
                  std::abs(api.call("Entity:getBlendShapeWeight", {Value(0)}, cara).asNumber()) < 1e-6,
              "getBlendShapeWeight: el del MeshRenderer o el del modelo");
        check(api.call("Entity:setBlendShapeWeight", {Value(0), Value(0.4)}, cara).truthy() &&
                  api.call("Entity:setBlendShapeWeight", {Value("Blink"), Value(1.0)}, cara).truthy() &&
                  !api.call("Entity:setBlendShapeWeight", {Value(9), Value(1.0)}, cara).truthy(),
              "setBlendShapeWeight por indice y por nombre (indice fuera: false)");
        const ecs::MeshRenderer& after = e.get<ecs::MeshRenderer>();
        check(after.blend_shapes.size() == 2 && after.blend_shapes[0].weight == 1.0f && after.blend_shapes[1].name == "Open" &&
                  std::abs(after.blend_shapes[1].weight - 0.4f) < 1e-6f,
              "los pesos quedan en el MeshRenderer, por nombre");
        const Value personaje = api.call("Scene.find", {Value("Personaje")});
        check(api.call("Entity:blendShapeCount", {}, personaje).asNumber() == 2.0 &&
                  api.call("Entity:setBlendShapeWeight", {Value("Open"), Value(0.3)}, personaje).truthy() &&
                  std::abs(api.call("Entity:getBlendShapeWeight", {Value(0)}, personaje).asNumber() - 0.3) < 1e-6 &&
                  body.get<ecs::MeshRenderer>().blend_shapes.size() == 1 &&
                  body.get<ecs::MeshRenderer>().blend_shapes[0].name == "Open",
              "en la raiz sin MeshRenderer: el MeshRenderer del primer hijo con formas");
        const Value vacia = api.call("Scene.find", {Value("Vacia")});
        check(api.call("Entity:blendShapeCount", {}, vacia).asNumber() == 0.0 &&
                  !api.call("Entity:setBlendShapeWeight", {Value("Open"), Value(1.0)}, vacia).truthy() &&
                  api.call("Entity:getBlendShapeWeight", {Value("Open")}, vacia).asNumber() == 0.0,
              "sin MeshRenderer ni hijos: nada");
        scripts.stop();
    }

    // --- .cranim: las pistas de peso, por nombre de forma ---
    {
        const std::filesystem::path file = std::filesystem::temp_directory_path() / "cramion_morph_test.cranim";
        check(ecs::saveAnimationClip(model, model.animations[0], file), "guardar un .cranim con pesos");
        asset::ModelData other = model;
        std::swap(other.blend_shapes[0], other.blend_shapes[1]);  // otro orden: Blink es la 0
        asset::AnimationClip loaded{};
        check(ecs::loadAnimationClip(file, other, loaded) && loaded.blend_tracks.size() == 1 &&
                  loaded.blend_tracks[0].shape == 0 && loaded.blend_tracks[0].keys.size() == 2,
              "el .cranim trae la pista a la forma con el mismo nombre");
        asset::AnimationClip without_shapes{};
        check(ecs::loadAnimationClip(file, plain_model, without_shapes) && without_shapes.blend_tracks.empty(),
              "en un modelo sin esa forma la pista se descarta");
        // Un clip sin pesos: el .cranim de siempre (sin la clave "blend").
        const std::filesystem::path plain_file = std::filesystem::temp_directory_path() / "cramion_morph_plain.cranim";
        ecs::saveAnimationClip(model, model.animations[1], plain_file);
        std::ifstream plain_in(plain_file, std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(plain_in)), std::istreambuf_iterator<char>());
        check(!text.empty() && text.find("\"blend\"") == std::string::npos, "sin pesos, el .cranim no cambia");
        plain_in.close();
        std::error_code ec;
        std::filesystem::remove(file, ec);
        std::filesystem::remove(plain_file, ec);
    }
}

// v3-material: color por vertice en las mallas de los scripts (Mesh::colors,
// MeshMaterial::vertex_color) y en los OBJ ("v x y z r g b").
void testVertexColors() {
    std::printf("\n[Color de vertice]\n");
    using core::Vec4;
    check(ecs::Mesh::packColor(Vec4{1.0f, 0.0f, 0.0f, 1.0f}) == 0xFF0000FFu &&
              ecs::Mesh::packColor(Vec4{0.0f, 0.5f, 1.0f, 0.0f}) == 0x00FF8000u,
          "packColor: RGBA8 con r en los 8 bits bajos (ModelData::vertex_colors)");
    check(ecs::Mesh::packColor(Vec4{-1.0f, 2.0f, std::nanf(""), 0.25f}) == 0x4000FF00u,
          "packColor: fuera de 0..1 se recorta y NaN vale 0");
    const Vec4 back = ecs::Mesh::unpackColor(ecs::Mesh::packColor(Vec4{0.2f, 0.4f, 0.6f, 0.8f}));
    const float step = 0.5f / 255.0f + 1e-6f;
    check(std::abs(back.x - 0.2f) < step && std::abs(back.y - 0.4f) < step && std::abs(back.z - 0.6f) < step &&
              std::abs(back.w - 0.8f) < step,
          "unpackColor deshace packColor (a 1/255)");

    ecs::Mesh m;
    m.vertices = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}};
    m.setTriangles({0, 1, 2});
    check(m.toModelData().vertex_colors.empty(), "sin colors el modelo no lleva color de vertice (nada que pagar)");
    m.colors = {Vec4{1, 0, 0, 1}, Vec4{0, 1, 0, 1}, Vec4{0, 0, 1, 0.5f}};
    const asset::ModelData colored = m.toModelData();
    check(colored.vertex_colors.size() == 3 && colored.vertex_colors[0] == 0xFF0000FFu &&
              colored.vertex_colors[1] == 0xFF00FF00u && colored.vertex_colors[2] == 0x80FF0000u,
          "colors -> ModelData::vertex_colors");
    check(m.validate().empty(), "validate con colors");
    m.colors.pop_back();
    check(m.validate().find("colors") != std::string::npos && m.toModelData().vertex_colors.empty(),
          "colors con otro tamano: validate lo dice y no se sube a medias");
    m.colors.push_back(Vec4{0, 0, 1, 1});
    m.materials.resize(1);
    check(!m.toModelData().materials[0].vertex_color_albedo, "el material no lo multiplica por defecto");
    m.materials[0].vertex_color = true;
    check(m.toModelData().materials[0].vertex_color_albedo, "MeshMaterial::vertex_color: el material lo multiplica");
    m.clear();
    check(m.colors.empty(), "clear quita los colores");

    // OBJ: "v x y z r g b(a)" (MeshLab, Blender, Houdini), 0..1 o 0..255.
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "CramionObjColorTest";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    const auto load = [&](const char* name, const char* text) {
        const std::filesystem::path file = dir / name;
        std::ofstream(file, std::ios::binary) << text;
        try {
            return asset::loadObj(file);
        } catch (const std::exception& e) {
            std::printf("    %s: %s\n", name, e.what());
            return asset::ModelData{};
        }
    };
    // El color del vertice en esa posicion (0 si no esta).
    const auto colorAt = [](const asset::ModelData& model, const Vec3& p) -> std::uint32_t {
        if (model.vertex_colors.size() != model.vertices.size()) return 0u;
        for (std::size_t i = 0; i < model.vertices.size(); ++i) {
            if (core::length(model.vertices[i].position - p) < 1e-5f) return model.vertex_colors[i];
        }
        return 0u;
    };
    const asset::ModelData rgb = load("rgb.obj", "v 0 0 0 1 0 0\nv 1 0 0 0 1 0\nv 0 1 0 0 0 1 # azul\nf 1 2 3\n");
    check(rgb.vertices.size() == 3 && rgb.vertex_colors.size() == 3 && colorAt(rgb, Vec3{0, 0, 0}) == 0xFF0000FFu &&
              colorAt(rgb, Vec3{1, 0, 0}) == 0xFF00FF00u && colorAt(rgb, Vec3{0, 1, 0}) == 0xFFFF0000u,
          "OBJ con r g b (0..1): un color por vertice");
    const asset::ModelData bytes = load("bytes.obj", "v 0 0 0 255 128 0 64\nv 1 0 0 0 0 0\nv 0 1 0 0 0 0\nf 1 2 3\n");
    // (r en los bits 0-7, g en 8-15, b en 16-23 y a en 24-31.)
    check(colorAt(bytes, Vec3{0, 0, 0}) == 0x400080FFu && colorAt(bytes, Vec3{1, 0, 0}) == 0xFF000000u,
          "OBJ con colores 0..255 y alfa");
    const asset::ModelData mixed = load("mixed.obj", "v 0 0 0\nv 1 0 0 1 0 0\nv 0 1 0\nf 1 2 3\n");
    check(colorAt(mixed, Vec3{1, 0, 0}) == 0xFF0000FFu && colorAt(mixed, Vec3{0, 0, 0}) == 0xFFFFFFFFu &&
              colorAt(mixed, Vec3{0, 1, 0}) == 0xFFFFFFFFu,
          "OBJ con color solo en algunos: blanco los demas");
    const asset::ModelData weighted = load("w.obj", "v 0 0 0 1\nv 1 0 0 1\nv 0 1 0 1\nf 1 2 3\n");
    const asset::ModelData none = load("none.obj", "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n");
    check(weighted.vertices.size() == 3 && weighted.vertex_colors.empty() && none.vertices.size() == 3 &&
              none.vertex_colors.empty(),
          "OBJ sin color (o con w): el modelo no lleva color de vertice");

    // La escala (0..1 o 0..255) la decide el archivo entero, no cada vertice
    // (cada linea de estos archivos suele caer en otro trozo del lector).
    const asset::ModelData hdr = load("hdr.obj", "v 0 0 0 1.2 0.5 0.25\nv 1 0 0 0.2 0.4 0.6\nv 0 1 0 1.00001 1 1\nf 1 2 3\n");
    check(colorAt(hdr, Vec3{0, 0, 0}) == 0xFF4080FFu && colorAt(hdr, Vec3{1, 0, 0}) == 0xFF996633u &&
              colorAt(hdr, Vec3{0, 1, 0}) == 0xFFFFFFFFu,
          "OBJ 0..1 con canales por encima de 1 (HDR, redondeo): se quedan en 1, no salen casi negros");
    const asset::ModelData dark =
        load("dark.obj", "v 0 0 0 200 100 50\nv 1 0 0 1 0 0\nv 0 1 0 0.000000 1.000000 254.999985\nf 1 2 3\n");
    check(colorAt(dark, Vec3{0, 0, 0}) == 0xFF3264C8u && colorAt(dark, Vec3{1, 0, 0}) == 0xFF000001u &&
              colorAt(dark, Vec3{0, 1, 0}) == 0xFFFF0100u,
          "OBJ 0..255: un vertice oscuro (\"1 0 0\") no sale de color vivo; enteros escritos con decimales tambien");
    // ZBrush (polypaint): "#MRGB" con 8 cifras hex por vertice (mascara y
    // color), en el orden de las "v" aunque vaya en varias lineas; la mascara
    // no es alfa y una cifra mala deja ese vertice en blanco.
    const asset::ModelData zbrush = load("zbrush.obj",
                                         "v 0 0 0\nv 1 0 0\nv 0 1 0\nv 1 1 0\n#MRGB ffff0000ff00ff00\n"
                                         "#MRGB 00000080zz000000\nf 1 2 3\nf 2 4 3\n");
    check(zbrush.vertex_colors.size() == zbrush.vertices.size() && colorAt(zbrush, Vec3{0, 0, 0}) == 0xFF0000FFu &&
              colorAt(zbrush, Vec3{1, 0, 0}) == 0xFF00FF00u && colorAt(zbrush, Vec3{0, 1, 0}) == 0xFF800000u &&
              colorAt(zbrush, Vec3{1, 1, 0}) == 0xFFFFFFFFu,
          "OBJ de ZBrush (#MRGB): un color por vertice");

    // Con cache (asset::loadModel): la cache guarda el color, y una de antes
    // del color de vertice (la version del formato a secas, sin la revision
    // del lector de OBJ) ya no vale: se rehace y el color sale.
    {
        const std::filesystem::path file = dir / "cached.obj";
        const std::filesystem::path cache = dir / "cached.obj.cramcache";
        std::ofstream(file, std::ios::binary) << "v 0 0 0 1 0 0\nv 1 0 0 0 1 0\nv 0 1 0 0 0 1\nf 1 2 3\n";
        // Cabecera de la cache (ModelCache.cpp): magia, version e identidad del .obj.
        struct CacheHeader {
            char magic[4];
            std::uint32_t version;
            std::uint64_t size;
            std::int64_t modified;
        };
        const auto header = [&] {
            CacheHeader h{};
            std::ifstream(cache, std::ios::binary).read(reinterpret_cast<char*>(&h), sizeof(h));
            return h;
        };
        const auto loadCached = [&] {
            try {
                return asset::loadModel(file);
            } catch (const std::exception& e) {
                std::printf("    cached.obj: %s\n", e.what());
                return asset::ModelData{};
            }
        };
        const asset::ModelData imported = loadCached();  // importa y escribe la cache
        const CacheHeader fresh = header();
        const asset::ModelData cached = loadCached();  // de la cache
        check(std::string(fresh.magic, 4) == "CRMC" && colorAt(imported, Vec3{0, 0, 0}) == 0xFF0000FFu &&
                  colorAt(cached, Vec3{0, 0, 0}) == 0xFF0000FFu && colorAt(cached, Vec3{0, 1, 0}) == 0xFFFF0000u,
              "OBJ con color por loadModel: la cache lo guarda");
        CacheHeader stale = fresh;
        stale.version = fresh.version & 0xFFFFu;
        asset::ModelData colorless = asset::loadObj(file);
        colorless.vertex_colors = std::vector<std::uint32_t>{};
        {
            std::ofstream out(cache, std::ios::binary | std::ios::trunc);
            out.write(reinterpret_cast<const char*>(&stale), sizeof(stale));
            asset::writeModelPayload(out, colorless);
        }
        const asset::ModelData redone = loadCached();
        const CacheHeader after = header();
        check(stale.version != fresh.version && colorAt(redone, Vec3{1, 0, 0}) == 0xFF00FF00u &&
                  after.version == fresh.version && after.size == fresh.size && after.modified == fresh.modified,
              "la cache de un OBJ de antes del color de vertice se rehace (antes lo perdia hasta tocar el .obj)");
    }
    std::filesystem::remove_all(dir, ec);
}

// Static batching (exportar): cubos Static en un lote, un espejo sigue con
// las caras hacia fuera, lo que se mueve o no es Static no entra.
void testStaticBatching() {
    std::printf("\n[Static batching]\n");
    physics::registerPhysicsComponents();
    std::error_code ec;
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "CramionStaticBatchTest";
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root / "Assets", ec);
    assets::AssetDatabase database;
    database.open(root / "Assets");

    ecs::World world;
    const auto cube = [&](const char* name, const Vec3& position, const Vec3& scale, bool is_static) {
        ecs::Entity e = world.create(name);
        e.setLocalPosition(position);
        e.setLocalScale(scale);
        e.get<ecs::EntityInfo>().is_static = is_static;
        e.add<ecs::MeshRenderer>().model = assets::AssetRef{assets::builtin::kCube, assets::AssetType::Model};
        return e;
    };
    ecs::Entity a = cube("A", Vec3{0.0f, 0.0f, 0.0f}, Vec3{1.0f, 1.0f, 1.0f}, true);
    ecs::Entity b = cube("B", Vec3{5.0f, 0.0f, 0.0f}, Vec3{2.0f, 1.0f, 1.0f}, true);
    ecs::Entity mirror = cube("Espejo", Vec3{0.0f, 0.0f, 5.0f}, Vec3{-1.0f, 1.0f, 1.0f}, true);
    ecs::Entity loose = cube("NoStatic", Vec3{9.0f, 0.0f, 0.0f}, Vec3{1.0f, 1.0f, 1.0f}, false);
    ecs::Entity falling = cube("ConRigidbody", Vec3{0.0f, 5.0f, 0.0f}, Vec3{1.0f, 1.0f, 1.0f}, true);
    falling.add<physics::Rigidbody>();

    const std::filesystem::path file = root / "Assets" / "batch.crdata";
    ecs::StaticBatchReport report;
    const bool ok = ecs::buildStaticBatch(world, database, file, ecs::StaticBatchOptions{}, report);
    std::printf("  %s\n", report.message.c_str());
    check(ok && std::filesystem::exists(file), "escribe el lote");
    check(report.combined == 3 && report.kept_movable == 1, "combina los 3 Static quietos, no el del Rigidbody");
    check(report.draws_before == 1 && report.draws_after == 1, "mismo material: una llamada");
    check(a.get<ecs::EntityInfo>().static_batched && b.get<ecs::EntityInfo>().static_batched &&
              mirror.get<ecs::EntityInfo>().static_batched,
          "marca los originales");
    check(!loose.get<ecs::EntityInfo>().static_batched && !falling.get<ecs::EntityInfo>().static_batched,
          "no toca los que no entran");
    const ecs::Entity batch = world.findByName("Static Batch");
    check(batch.valid() && batch.has<ecs::MeshRenderer>(), "anade la entidad del lote");

    database.refresh();
    const auto info = database.find(batch.get<ecs::MeshRenderer>().model.uuid);
    const auto model = info ? assets::AssetManager::readModel(info->uuid, info->path, info->name) : nullptr;
    check(model && model->parts.size() == 1, "el lote se lee como un modelo");
    if (model && !model->parts.empty()) {
        const asset::ModelData& part = *model->parts[0];
        check(part.indices.size() / 3 == 3 * 12, "36 triangulos (3 cubos)");
        bool faces = true;
        float max_x = -1e9f;
        for (std::size_t i = 0; i + 2 < part.indices.size(); i += 3) {
            const auto& va = part.vertices[part.indices[i]];
            const auto& vb = part.vertices[part.indices[i + 1]];
            const auto& vc = part.vertices[part.indices[i + 2]];
            const Vec3 face = core::cross(vb.position - va.position, vc.position - va.position);
            if (core::dot(face, va.normal + vb.normal + vc.normal) <= 0.0f) faces = false;
            max_x = std::max({max_x, va.position.x, vb.position.x, vc.position.x});
        }
        check(faces, "caras hacia fuera (tambien el espejo)");
        check(std::abs(max_x - 6.0f) < 1e-4f, "vertices en el mundo (B llega a x = 6)");
    }

    // El marcador sobrevive a guardar y abrir la escena.
    ecs::World copy;
    ecs::deserializeWorld(copy, ecs::serializeWorld(world));
    const ecs::Entity a2 = copy.findByName("A");
    check(a2.valid() && a2.get<ecs::EntityInfo>().is_static && a2.get<ecs::EntityInfo>().static_batched,
          "Static y static_batched se guardan en la escena");

    // Repetida y "grande" (copias x vertices por encima del tope): se queda
    // instanciada, no se copia.
    {
        ecs::World repeated;
        for (int i = 0; i < 2; ++i) {
            ecs::Entity e = repeated.create("Copia");
            e.setLocalPosition(Vec3{static_cast<float>(i) * 3.0f, 0.0f, 0.0f});
            e.get<ecs::EntityInfo>().is_static = true;
            e.add<ecs::MeshRenderer>().model = assets::AssetRef{assets::builtin::kCube, assets::AssetType::Model};
        }
        ecs::StaticBatchOptions tight;
        tight.max_copied_vertices = 40;  // 2 cubos x 24 vertices = 48
        ecs::StaticBatchReport r;
        check(!ecs::buildStaticBatch(repeated, database, root / "Assets" / "rep.crdata", tight, r) &&
                  r.kept_instanced == 2,
              "malla repetida y grande: se queda instanciada");
    }

    // Capas de render y contornos de juego (RM-capas): fuera del lote (es de
    // la capa 0 y el contorno va por actor); el hijo de un Outline con
    // "incluir hijos" tambien, el de uno sin el no.
    {
        ecs::World layered;
        const auto add = [&](const char* name, float x, ecs::Entity parent) {
            ecs::Entity e = parent.valid() ? layered.create(name, parent) : layered.create(name);
            e.setLocalPosition(Vec3{x, 0.0f, 0.0f});
            e.get<ecs::EntityInfo>().is_static = true;
            e.add<ecs::MeshRenderer>().model = assets::AssetRef{assets::builtin::kCube, assets::AssetType::Model};
            return e;
        };
        add("Normal1", 0.0f, {});
        add("Normal2", 3.0f, {});
        add("Capa8", 6.0f, {}).get<ecs::MeshRenderer>().render_layers = 1u << 8;
        add("ConContorno", 9.0f, {}).add<ecs::Outline>();
        ecs::Entity root_all = add("RaizHijos", 12.0f, {});
        root_all.add<ecs::Outline>().include_children = true;
        ecs::Entity child_in = add("HijoDentro", 1.0f, root_all);
        ecs::Entity root_own = add("RaizSola", 15.0f, {});
        root_own.add<ecs::Outline>().include_children = false;
        ecs::Entity child_out = add("HijoFuera", 1.0f, root_own);
        ecs::StaticBatchReport r;
        const bool built = ecs::buildStaticBatch(layered, database, root / "Assets" / "capas.crdata",
                                                 ecs::StaticBatchOptions{}, r);
        check(built && r.combined == 3 && r.kept_movable == 5,
              "capas y contornos: fuera del lote (capa 8, Outline, hijo con incluir hijos)");
        check(!child_in.get<ecs::EntityInfo>().static_batched && child_out.get<ecs::EntityInfo>().static_batched,
              "el hijo de un Outline sin incluir hijos si entra");
    }

    // Color de vertice por objeto (v3-material): va en el registro de su
    // instancia, como INSTANCE_DATA, asi que se queda fuera del lote. Y se
    // guarda con la escena.
    {
        ecs::World colored;
        for (int i = 0; i < 4; ++i) {
            ecs::Entity e = colored.create(("Caja" + std::to_string(i)).c_str());
            e.setLocalPosition(Vec3{static_cast<float>(i) * 3.0f, 0.0f, 0.0f});
            e.get<ecs::EntityInfo>().is_static = true;
            e.add<ecs::MeshRenderer>().model = assets::AssetRef{assets::builtin::kCube, assets::AssetType::Model};
            if (i == 3) e.get<ecs::MeshRenderer>().vertex_color = true;
        }
        ecs::World saved;
        ecs::deserializeWorld(saved, ecs::serializeWorld(colored));
        const ecs::Entity on = saved.findByName("Caja3");
        const ecs::Entity off = saved.findByName("Caja0");
        check(on.valid() && on.get<ecs::MeshRenderer>().vertex_color && off.valid() &&
                  !off.get<ecs::MeshRenderer>().vertex_color,
              "MeshRenderer.vertex_color se guarda en la escena (apagado por defecto)");
        ecs::StaticBatchReport r;
        const bool built = ecs::buildStaticBatch(colored, database, root / "Assets" / "color.crdata",
                                                 ecs::StaticBatchOptions{}, r);
        check(built && r.combined == 3 && r.kept_movable == 1, "MeshRenderer con color de vertice: fuera del lote");
    }

    ecs::StaticBatchReport again;
    check(!ecs::buildStaticBatch(copy, database, root / "Assets" / "otra.crdata", ecs::StaticBatchOptions{}, again) &&
              !std::filesystem::exists(root / "Assets" / "otra.crdata"),
          "no se combina dos veces");
    std::filesystem::remove_all(root, ec);
}

// Origen flotante: el mundo se desplaza sin que nada cambie de sitio de
// verdad (entidades, escena guardada, cuerpos de la fisica).
void testFloatingOrigin() {
    std::printf("\n[Origen flotante]\n");
    ecs::World world;
    ecs::Entity far_entity = world.create("Lejos");
    far_entity.setLocalPosition(Vec3{5000.0f, 10.0f, -3000.0f});
    ecs::Entity child = world.create("Hijo", far_entity);
    child.setLocalPosition(Vec3{1.0f, 0.0f, 0.0f});

    check(!ecs::updateFloatingOrigin(world, Vec3{100.0f, 0.0f, 0.0f}), "cerca del origen no se desplaza");
    const std::optional<Vec3> offset = ecs::updateFloatingOrigin(world, Vec3{5000.0f, 10.0f, -3000.0f});
    check(offset && offset->x == 5120.0f && offset->y == 0.0f && offset->z == -3072.0f,
          "se desplaza en pasos de 1024 m");
    const Vec3 local = far_entity.localPosition();
    check(local.x == -120.0f && local.y == 10.0f && local.z == 72.0f, "la raiz queda cerca del origen");
    const ecs::DVec3 real = world.absolute(far_entity.worldPosition());
    check(real.x == 5000.0 && real.y == 10.0 && real.z == -3000.0, "misma posicion real (doble precision)");
    check(child.localPosition().x == 1.0f, "los hijos no cambian (son relativos al padre)");

    // Camara alta (editor volando a 600 m) alejandose en horizontal: la altura
    // no se desplaza (antes el origen quedaba en y = 1024: niebla total, gris).
    {
        ecs::World high;
        const std::optional<Vec3> o = ecs::updateFloatingOrigin(high, Vec3{3000.0f, 600.0f, 100.0f});
        check(o && o->x == 3072.0f && o->y == 0.0f && o->z == 0.0f && high.origin().y == 0.0,
              "solo se desplaza el eje que paso del umbral (la altura no)");
        // Subir a las nubes: hasta 16 km la y local es la altura de verdad (la niebla y las
        // nubes cuentan desde y = 0). Antes, a los 2048 m la camara volvia a caer debajo.
        for (const float up : {2500.0f, 6000.0f, 12000.0f}) {
            check(!ecs::updateFloatingOrigin(high, Vec3{0.0f, up, 0.0f}) && high.origin().y == 0.0, "volar alto no mueve la altura");
        }
        // Un origen alto de antes (escena guardada asi) vuelve a 0 cerca del suelo.
        high.setOrigin(ecs::DVec3{3072.0, 1024.0, 0.0});
        const std::optional<Vec3> back = ecs::updateFloatingOrigin(high, Vec3{0.0f, -950.0f, 0.0f});
        check(back && back->y == -1024.0f && back->x == 0.0f && high.origin().y == 0.0 && high.origin().x == 3072.0,
              "un origen en altura vuelve a y = 0");
        // Cerca del centro real el origen vuelve a 0 (con margen: no oscila en el borde).
        check(!ecs::updateFloatingOrigin(high, Vec3{-1500.0f, 70.0f, 0.0f}), "a 1572 m del centro aun no vuelve");
        const std::optional<Vec3> step = ecs::updateFloatingOrigin(high, Vec3{-2500.0f, 70.0f, 0.0f});
        check(step && step->x == -2048.0f && high.origin().x == 1024.0, "volviendo: un paso");
        const std::optional<Vec3> home = ecs::updateFloatingOrigin(high, Vec3{-500.0f, 70.0f, 0.0f});
        check(home && home->x == -1024.0f && high.origin().x == 0.0 && high.origin().y == 0.0,
              "de vuelta al centro: origen (0, 0, 0)");
        // Muy lejos (1000 km): el origen sigue la camara y la y local sigue siendo la altura.
        high.setOrigin(ecs::DVec3{1000448.0, 0.0, -999424.0});
        const std::optional<Vec3> lejos = ecs::updateFloatingOrigin(high, Vec3{2100.0f, 80.0f, -2100.0f});
        check(lejos && high.origin().x == 1002496.0 && high.origin().y == 0.0 && high.origin().z == -1001472.0,
              "a 1000 km tambien (pasos exactos, y = 0)");
    }

    ecs::World copy;
    ecs::deserializeWorld(copy, ecs::serializeWorld(world));
    const ecs::Entity far_copy = copy.findByName("Lejos");
    check(copy.origin() == world.origin() && far_copy.valid() && far_copy.localPosition().x == -120.0f,
          "la escena guarda el origen y las posiciones relativas");

    // Un cuerpo dinamico que cae: sigue su camino al desplazar el mundo.
    physics::registerPhysicsComponents();
    ecs::World pw;
    ecs::Entity box = pw.create("Caja");
    box.setLocalPosition(Vec3{3000.0f, 50.0f, 0.0f});
    box.add<physics::Rigidbody>();
    box.add<physics::BoxCollider>();
    physics::PhysicsSystem physics;
    physics.start(pw);
    for (int i = 0; i < 30; ++i) physics.update(pw, 1.0f / 60.0f);
    const ecs::DVec3 before = pw.absolute(box.worldPosition());
    const float speed_before = physics.linearVelocity(box).y;
    const std::optional<Vec3> shift = ecs::updateFloatingOrigin(pw, box.worldPosition());
    if (shift) physics.shiftOrigin(*shift);
    physics.update(pw, 1.0f / 60.0f);
    const ecs::DVec3 after = pw.absolute(box.worldPosition());
    check(shift.has_value() && std::abs(box.worldPosition().x) < 1024.0f, "la caja queda cerca del origen");
    check(std::abs(after.x - before.x) < 0.01 && after.y < before.y && before.y - after.y < 0.2,
          "la fisica sigue igual (misma posicion real, sigue cayendo)");
    check(std::abs(physics.linearVelocity(box).y - speed_before) < 0.5f, "conserva la velocidad");
    physics.stop();
}

}  // namespace

// La superficie de los triangulos de un material en un nivel.
float lodArea(const asset::ModelData& model, const std::vector<std::uint32_t>& indices, const std::vector<asset::SubMesh>& submeshes,
              std::uint32_t material) {
    const std::vector<asset::SkinnedVertex>& v = model.vertices.get();
    double area = 0.0;
    for (const asset::SubMesh& submesh : submeshes) {
        if (submesh.material != material) continue;
        for (std::uint32_t i = submesh.first_index; i + 2 < submesh.first_index + submesh.index_count; i += 3) {
            const Vec3 a = v[indices[i]].position, b = v[indices[i + 1]].position, c = v[indices[i + 2]].position;
            area += 0.5 * static_cast<double>(core::length(core::cross(b - a, c - a)));
        }
    }
    return static_cast<float>(area);
}

// Lo que se ve de un modelo desde arriba, con pixeles de `pixel` metros: que material
// hay en cada uno (-1 = nada).
struct TopView {
    int width = 0;
    int height = 0;
    std::vector<int> material;
    double share(int m) const {
        return static_cast<double>(std::count(material.begin(), material.end(), m)) / static_cast<double>(std::max<std::size_t>(material.size(), 1));
    }
};

TopView seenFromAbove(const asset::ModelData& model, const std::vector<std::uint32_t>& indices, const std::vector<asset::SubMesh>& submeshes,
                      const Vec3& low, const Vec3& high, float pixel) {
    TopView view;
    view.width = std::max(static_cast<int>((high.x - low.x) / pixel), 1);
    view.height = std::max(static_cast<int>((high.z - low.z) / pixel), 1);
    view.material.assign(static_cast<std::size_t>(view.width) * static_cast<std::size_t>(view.height), -1);
    std::vector<float> depth(view.material.size(), -1e9f);
    const std::vector<asset::SkinnedVertex>& v = model.vertices.get();
    const float sx = static_cast<float>(view.width) / (high.x - low.x), sz = static_cast<float>(view.height) / (high.z - low.z);
    for (const asset::SubMesh& submesh : submeshes) {
        for (std::uint32_t i = submesh.first_index; i + 2 < submesh.first_index + submesh.index_count; i += 3) {
            Vec3 p[3];
            for (std::uint32_t k = 0; k < 3; ++k) {
                const Vec3 q = v[indices[i + k]].position;
                p[k] = Vec3{(q.x - low.x) * sx, q.y, (q.z - low.z) * sz};
            }
            const float area = (p[1].x - p[0].x) * (p[2].z - p[0].z) - (p[2].x - p[0].x) * (p[1].z - p[0].z);
            if (std::abs(area) < 1e-9f) continue;
            const int x0 = std::max(static_cast<int>(std::floor(std::min(p[0].x, std::min(p[1].x, p[2].x)))), 0);
            const int x1 = std::min(static_cast<int>(std::ceil(std::max(p[0].x, std::max(p[1].x, p[2].x)))), view.width);
            const int z0 = std::max(static_cast<int>(std::floor(std::min(p[0].z, std::min(p[1].z, p[2].z)))), 0);
            const int z1 = std::min(static_cast<int>(std::ceil(std::max(p[0].z, std::max(p[1].z, p[2].z)))), view.height);
            for (int z = z0; z < z1; ++z) {
                for (int x = x0; x < x1; ++x) {
                    const float cx = static_cast<float>(x) + 0.5f, cz = static_cast<float>(z) + 0.5f;
                    const float a = ((p[1].x - cx) * (p[2].z - cz) - (p[2].x - cx) * (p[1].z - cz)) / area;
                    const float b = ((p[2].x - cx) * (p[0].z - cz) - (p[0].x - cx) * (p[2].z - cz)) / area;
                    const float c = 1.0f - a - b;
                    if (a < -1e-5f || b < -1e-5f || c < -1e-5f) continue;
                    const float y = a * p[0].y + b * p[1].y + c * p[2].y;
                    const std::size_t at = static_cast<std::size_t>(z) * static_cast<std::size_t>(view.width) + static_cast<std::size_t>(x);
                    if (y <= depth[at]) continue;
                    depth[at] = y;
                    view.material[at] = static_cast<int>(submesh.material);
                }
            }
        }
    }
    return view;
}

// Un rectangulo de `columns` x `rows` casillas (con sus vertices compartidos), de la
// esquina `at` hacia `u` y `v`, en una submalla suya.
void addSheet(asset::ModelData& model, std::uint32_t material, const Vec3& at, const Vec3& u, const Vec3& v, int columns, int rows,
              const std::function<float(float, float)>& bump = {}) {
    const auto base = static_cast<std::uint32_t>(model.vertices.size());
    const Vec3 normal = core::normalize(core::cross(v, u));
    for (int r = 0; r <= rows; ++r) {
        for (int c = 0; c <= columns; ++c) {
            const float s = static_cast<float>(c) / static_cast<float>(columns), t = static_cast<float>(r) / static_cast<float>(rows);
            asset::SkinnedVertex x{};
            x.position = at + u * s + v * t;
            if (bump) x.position = x.position + normal * bump(x.position.x, x.position.z);
            x.normal = normal;
            x.uv = Vec2{s, t};
            x.weights[0] = 1.0f;
            model.vertices.push_back(x);
        }
    }
    asset::SubMesh submesh{};
    submesh.first_index = static_cast<std::uint32_t>(model.indices.size());
    submesh.material = material;
    const auto row = static_cast<std::uint32_t>(columns + 1);
    for (std::uint32_t r = 0; r < static_cast<std::uint32_t>(rows); ++r) {
        for (std::uint32_t c = 0; c < static_cast<std::uint32_t>(columns); ++c) {
            const std::uint32_t a = base + r * row + c;
            for (const std::uint32_t i : {a, a + row, a + 1, a + 1, a + row, a + row + 1}) model.indices.push_back(i);
        }
    }
    submesh.index_count = static_cast<std::uint32_t>(model.indices.size()) - submesh.first_index;
    model.submeshes.push_back(submesh);
}

asset::ModelData emptyModel(const char* name, std::size_t materials) {
    asset::ModelData model{};
    model.name = name;
    model.bones.resize(1);
    model.materials.resize(materials);
    for (std::size_t m = 0; m < materials; ++m) model.materials[m].name = "material" + std::to_string(m);
    return model;
}

// Los niveles de los modelos rigidos (RigidLod): lo que se ve con un pixel del tamano
// del error de cada nivel tiene que ser lo mismo que con la malla entera.
void testRigidLods() {
    std::printf("\n== LODs de modelos rigidos ==\n");
    const auto box = [](const asset::ModelData& model, Vec3& low, Vec3& high) {
        low = Vec3{1e9f, 1e9f, 1e9f};
        high = Vec3{-1e9f, -1e9f, -1e9f};
        for (const asset::SkinnedVertex& v : model.vertices.get()) {
            low = Vec3{std::min(low.x, v.position.x), std::min(low.y, v.position.y), std::min(low.z, v.position.z)};
            high = Vec3{std::max(high.x, v.position.x), std::max(high.y, v.position.y), std::max(high.z, v.position.z)};
        }
    };
    // Una pista de tenis a 2 cm sobre el cesped: de lejos sigue encima.
    {
        asset::ModelData court = emptyModel("pista", 2);
        const auto hills = [](float x, float z) { return 0.4f * std::sin(x * 0.09f) * std::cos(z * 0.07f); };
        addSheet(court, 0, Vec3{0, 0, 0}, Vec3{100, 0, 0}, Vec3{0, 0, 100}, 40, 40, hills);
        addSheet(court, 1, Vec3{35, 0.02f, 30}, Vec3{24, 0, 0}, Vec3{0, 0, 36}, 12, 18, hills);
        Vec3 low, high;
        box(court, low, high);
        check(asset::generateLods(court) >= 3, "una pista sobre el cesped tiene niveles");
        bool over = true, whole = true;
        for (const asset::MeshLod& lod : court.lods) {
            const float pixel = std::min(lod.error, 4.0f);
            const double was = seenFromAbove(court, court.indices.get(), court.submeshes, low, high, pixel).share(1);
            const TopView now = seenFromAbove(court, court.lod_indices.get(), lod.submeshes, low, high, pixel);
            std::printf("    error %.3f m: la pista ocupa %.1f %% (antes %.1f %%), sin nada %.2f %%\n", lod.error, 100.0 * now.share(1), 100.0 * was,
                        100.0 * now.share(-1));
            over = over && now.share(1) > was * 0.8;
            whole = whole && now.share(-1) < 0.02;
        }
        check(over, "y de lejos la pista sigue encima del cesped");
        check(whole, "sin agujeros");
    }
    // Un terreno hecho de tiras, cada una partida a su manera: por las juntas no se abre.
    {
        asset::ModelData strips = emptyModel("tiras", 1);
        const auto hills = [](float x, float z) { return 1.5f * std::sin(x * 0.05f) * std::cos(z * 0.06f); };
        for (int i = 0; i < 12; ++i) {
            addSheet(strips, 0, Vec3{static_cast<float>(i) * 10.0f, 0, 0}, Vec3{10, 0, 0}, Vec3{0, 0, 120}, 3 + i % 3, 24 + (i % 4) * 8, hills);
        }
        Vec3 low, high;
        box(strips, low, high);
        check(asset::generateLods(strips) >= 2, "un terreno de tiras tiene niveles");
        bool whole = true;
        for (const asset::MeshLod& lod : strips.lods) {
            const float pixel = std::clamp(lod.error, 0.1f, 4.0f);
            const double was = seenFromAbove(strips, strips.indices.get(), strips.submeshes, low, high, pixel).share(-1);
            const double now = seenFromAbove(strips, strips.lod_indices.get(), lod.submeshes, low, high, pixel).share(-1);
            std::printf("    error %.3f m: sin nada %.3f %% (antes %.3f %%)\n", lod.error, 100.0 * now, 100.0 * was);
            whole = whole && now <= was + 0.004;
        }
        check(whole, "y no se le abren las juntas");
    }
    // Un campo de surcos: todos adelgazan a la vez, pero el campo no cambia de color.
    {
        asset::ModelData field = emptyModel("surcos", 2);
        addSheet(field, 0, Vec3{0, 0, 0}, Vec3{80, 0, 0}, Vec3{0, 0, 80}, 8, 8);
        for (int i = 0; i < 40; ++i) {
            const float x = static_cast<float>(i) * 2.0f + 0.5f;
            const auto hump = [x](float px, float) { return 0.35f - std::abs(px - x - 0.5f) * 0.6f; };
            addSheet(field, 1, Vec3{x, 0.01f, 1}, Vec3{1, 0, 0}, Vec3{0, 0, 78}, 4, 20, hump);
        }
        Vec3 low, high;
        box(field, low, high);
        check(asset::generateLods(field) >= 2, "un campo de surcos tiene niveles");
        bool same = true;
        for (const asset::MeshLod& lod : field.lods) {
            // (con un pixel que no caiga siempre en el mismo sitio de cada surco)
            const float pixel = std::min(lod.error, 3.0f) * 0.37f;
            const double was = seenFromAbove(field, field.indices.get(), field.submeshes, low, high, pixel).share(1);
            const double now = seenFromAbove(field, field.lod_indices.get(), lod.submeshes, low, high, pixel).share(1);
            std::printf("    error %.3f m: los surcos ocupan %.1f %% (antes %.1f %%)\n", lod.error, 100.0 * now, 100.0 * was);
            same = same && now > was * 0.6 && now < was * 1.4;
        }
        check(same, "y los surcos ocupan lo mismo en todos");
    }
    // Un tubo de luz de 6 cm en una pared: se ve hasta que es un cuarto de pixel.
    {
        asset::ModelData wall = emptyModel("pared", 2);
        const auto relief = [](float x, float z) { return 0.05f * std::sin(x * 1.7f) * std::sin(z * 1.3f); };
        addSheet(wall, 0, Vec3{0, 0, 0}, Vec3{20, 0, 0}, Vec3{0, 0, 20}, 36, 36, relief);
        addSheet(wall, 1, Vec3{4, 0.12f, 10}, Vec3{12, 0, 0}, Vec3{0, 0, 0.06f}, 30, 1);
        check(asset::generateLods(wall) >= 2, "una pared con un tubo de luz tiene niveles");
        const float was = lodArea(wall, wall.indices.get(), wall.submeshes, 1);
        bool seen = true;
        for (const asset::MeshLod& lod : wall.lods) {
            const float now = lodArea(wall, wall.lod_indices.get(), lod.submeshes, 1);
            std::printf("    error %.3f m: queda el %.0f %% del tubo\n", lod.error, 100.0f * now / was);
            if (lod.error * 0.25f < 0.055f) seen = seen && now > was * 0.5f;
        }
        check(seen, "y el tubo no desaparece mientras se ve");
    }
    // Triangulos finisimos en una junta, con el punto del otro lado en medio de dos de
    // sus lados a la vez: el generador no acababa nunca (un molino de un juego).
    {
        asset::ModelData seam = emptyModel("junta", 1);
        const auto relief = [](float x, float z) { return 0.3f * std::sin(x * 0.8f) * std::sin(z * 0.7f); };
        addSheet(seam, 0, Vec3{0, 0, -40}, Vec3{40, 0, 0}, Vec3{0, 0, 40}, 40, 40, relief);
        addSheet(seam, 0, Vec3{0, 0, 0}, Vec3{40, 0, 0}, Vec3{0, 0, 40}, 25, 40, relief);
        asset::SubMesh slivers{};
        slivers.first_index = static_cast<std::uint32_t>(seam.indices.size());
        for (int i = 0; i < 20; ++i) {
            const float x = static_cast<float>(i) * 2.0f;
            for (const Vec3& p : {Vec3{x, 0, 0}, Vec3{x + 2.0f, 0, 0}, Vec3{x + 2.0f, 0, 2e-4f}}) {
                asset::SkinnedVertex v{};
                v.position = p;
                v.normal = Vec3{0, 1, 0};
                v.weights[0] = 1.0f;
                seam.indices.push_back(static_cast<std::uint32_t>(seam.vertices.size()));
                seam.vertices.push_back(v);
            }
        }
        slivers.index_count = static_cast<std::uint32_t>(seam.indices.size()) - slivers.first_index;
        seam.submeshes.push_back(slivers);
        Vec3 low, high;
        box(seam, low, high);
        check(asset::generateLods(seam) >= 2, "una junta con triangulos finisimos tiene niveles");
        bool whole = true;
        for (const asset::MeshLod& lod : seam.lods) {
            whole = whole && seenFromAbove(seam, seam.lod_indices.get(), lod.submeshes, low, high, std::clamp(lod.error, 0.1f, 2.0f)).share(-1) < 0.01;
        }
        check(whole, "sin agujeros");
    }
}

// Los niveles guardados (LodCache): salen iguales que recien hechos, un archivo danado
// no vale y lo que recorta por alfa no se mezcla con lo que no.
void testLodCache() {
    std::printf("\n== LODs guardados ==\n");
    namespace fs = std::filesystem;
    const auto build = [] {
        asset::ModelData model = emptyModel("guardado", 2);
        const auto hills = [](float x, float z) { return 0.8f * std::sin(x * 0.31f) * std::cos(z * 0.23f) + 0.1f * std::sin(x * 1.9f + z); };
        addSheet(model, 0, Vec3{0, 0, 0}, Vec3{30, 0, 0}, Vec3{0, 0, 30}, 48, 48, hills);
        for (int i = 0; i < 400; ++i) {
            const Vec3 at{static_cast<float>(i % 20) * 1.5f + 0.2f, 1.0f, static_cast<float>(i / 20) * 1.5f + 0.1f};
            const float turn = static_cast<float>(i) * 0.7f;
            addSheet(model, 1, at, Vec3{0.3f * std::cos(turn), 0, 0.3f * std::sin(turn)}, Vec3{0, 0.4f, 0}, 1, 1);
        }
        std::vector<std::uint32_t> colors(model.vertices.size());
        for (std::size_t i = 0; i < colors.size(); ++i) colors[i] = 0xFF000000u | static_cast<std::uint32_t>(i * 2654435761u >> 8);
        model.vertex_colors = std::move(colors);
        asset::clusterSubmeshes(model);
        return model;
    };
    // Los mismos niveles: los triangulos pueden empezar por otra esquina.
    const auto same = [](const asset::ModelData& a, const asset::ModelData& b) {
        if (a.lods.size() != b.lods.size() || a.lod_indices.size() != b.lod_indices.size() || a.lod0_vertices != b.lod0_vertices ||
            a.vertices.size() != b.vertices.size() || a.vertex_colors.get() != b.vertex_colors.get()) {
            return false;
        }
        if (std::memcmp(a.vertices.data(), b.vertices.data(), a.vertices.size() * sizeof(asset::SkinnedVertex)) != 0) return false;
        for (std::size_t l = 0; l < a.lods.size(); ++l) {
            if (a.lods[l].error != b.lods[l].error || a.lods[l].submeshes.size() != b.lods[l].submeshes.size()) return false;
            for (std::size_t s = 0; s < a.lods[l].submeshes.size(); ++s) {
                const asset::SubMesh &x = a.lods[l].submeshes[s], &y = b.lods[l].submeshes[s];
                if (x.first_index != y.first_index || x.index_count != y.index_count || x.material != y.material ||
                    core::length(x.bounds_min - y.bounds_min) > 0.0f || core::length(x.bounds_max - y.bounds_max) > 0.0f) {
                    return false;
                }
            }
        }
        const std::vector<std::uint32_t>&i = a.lod_indices.get(), &j = b.lod_indices.get();
        for (std::size_t t = 0; t + 2 < i.size(); t += 3) {
            bool equal = false;
            for (std::size_t k = 0; k < 3; ++k) {
                equal = equal || (i[t] == j[t + k] && i[t + 1] == j[t + (k + 1) % 3] && i[t + 2] == j[t + (k + 2) % 3]);
            }
            if (!equal) return false;
        }
        return true;
    };
    asset::ModelData fresh = build();
    check(asset::generateLods(fresh) >= 2 && fresh.vertices.size() > fresh.lod0VertexCount(), "el modelo de prueba tiene niveles con vertices suyos");

    // Si cambia lo que sale de generateLods, lo guardado con la version anterior ya no
    // vale: subir kLodVersion (LodCache.cpp) y apuntar aqui la version y la huella.
#if defined(_WIN32) && defined(__clang__) && defined(_M_X64)
    std::uint64_t print = 1469598103934665603ull;
    const auto stir = [&](const void* data, std::size_t size) {
        const auto* p = static_cast<const std::uint8_t*>(data);
        for (std::size_t i = 0; i < size; ++i) print = (print ^ p[i]) * 1099511628211ull;
    };
    stir(fresh.lod_indices.get().data(), fresh.lod_indices.size() * sizeof(std::uint32_t));
    stir(fresh.vertices.get().data(), fresh.vertices.size() * sizeof(asset::SkinnedVertex));
    for (const asset::MeshLod& lod : fresh.lods) stir(&lod.error, sizeof(lod.error));
    constexpr std::uint32_t kKnownVersion = 1;
    constexpr std::uint64_t kKnownPrint = 0xbbb2cfdddf1a2143ull;
    std::printf("    version %u, huella 0x%016llx\n", asset::lodCacheVersion(), static_cast<unsigned long long>(print));
    check(asset::lodCacheVersion() == kKnownVersion && print == kKnownPrint,
          "los niveles son los de esta version de la cache (si no: subir kLodVersion y apuntar la huella)");
#endif

    const fs::path root = fs::temp_directory_path() / "cramion_lod_cache";
    fs::remove_all(root);
    const fs::path own = root / "propia", shipped = root / "juego";
    const auto files = [](const fs::path& folder) {
        std::vector<fs::path> out;
        std::error_code ec;
        for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) out.push_back(it->path());
        return out;
    };
    asset::setLodCacheFolder(own);
    asset::LodCacheStats before = asset::lodCacheStats();
    asset::ModelData first = build();
    asset::generateLods(first);
    asset::LodCacheStats after = asset::lodCacheStats();
    check(after.built == before.built + 1 && files(own).size() == 1 && same(first, fresh), "la primera vez se hacen y se guardan");
    before = after;
    asset::ModelData second = build();
    asset::generateLods(second);
    after = asset::lodCacheStats();
    check(after.cached == before.cached + 1 && after.built == before.built, "la segunda se leen");
    check(same(second, fresh), "y son los mismos");

    // En segundo plano: de momento los rapidos, y la proxima vez los de siempre.
    {
        const fs::path later = root / "despues";
        asset::setLodCacheFolder(later);
        asset::setLodsInBackground(true, 0.0f);
        before = asset::lodCacheStats();
        asset::ModelData quick = build();
        asset::generateLods(quick);
        check(quick.provisional_lods && !quick.lods.empty() && !same(quick, fresh) &&
                  asset::lodCacheStats().later == before.later + 1,
              "en segundo plano: mientras tanto, unos rapidos");
        asset::ModelData now = build();
        {
            const asset::BuildLodsNow at_once;
            asset::generateLods(now);
        }
        check(!now.provisional_lods && same(now, fresh), "quien los necesita ya (exportar) los hace al momento");
        for (int i = 0; i < 6000 && asset::lodsWaiting() > 0; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        before = asset::lodCacheStats();
        asset::ModelData good = build();
        asset::generateLods(good);
        check(asset::lodsWaiting() == 0 && !good.provisional_lods && asset::lodCacheStats().cached == before.cached + 1 &&
                  same(good, fresh),
              "y la proxima vez salen de la cache, los mismos que hechos al momento");
        // Cambiar de carpeta a medias: lo que quedaba se tira y no se escribe nada mas.
        const fs::path cut = root / "cortado";
        asset::setLodCacheFolder(cut);
        asset::ModelData dropped = build();
        asset::generateLods(dropped);
        asset::setLodCacheFolder(own);
        check(dropped.provisional_lods && asset::lodsWaiting() == 0 && files(cut).empty(), "al cerrar el proyecto se dejan sin hacer");
        // Con cupo, al momento.
        asset::setLodCacheFolder(root / "cupo");
        asset::setLodsInBackground(true, 1000.0f);
        asset::ModelData allowed = build();
        asset::generateLods(allowed);
        check(!allowed.provisional_lods && same(allowed, fresh), "los que caben en el cupo, al momento");
        asset::setLodsInBackground(false);
        asset::setLodCacheFolder(own);
    }

    // Un byte cambiado en cualquier sitio: se hacen otra vez.
    bool repaired = true;
    const fs::path file = files(own).empty() ? fs::path() : files(own).front();
    const auto size = fs::file_size(file);
    for (const std::uintmax_t at : {std::uintmax_t{20}, std::uintmax_t{60}, std::uintmax_t{110}, size / 2, size - 1}) {
        {
            std::fstream f(file, std::ios::binary | std::ios::in | std::ios::out);
            f.seekg(static_cast<std::streamoff>(at));
            char byte = 0;
            f.read(&byte, 1);
            byte = static_cast<char>(byte ^ 0x21);
            f.seekp(static_cast<std::streamoff>(at));
            f.write(&byte, 1);
        }
        before = asset::lodCacheStats();
        asset::ModelData again = build();
        asset::generateLods(again);
        repaired = repaired && asset::lodCacheStats().built == before.built + 1 && same(again, fresh);
    }
    fs::resize_file(file, size / 3);
    before = asset::lodCacheStats();
    asset::ModelData cut = build();
    asset::generateLods(cut);
    repaired = repaired && asset::lodCacheStats().built == before.built + 1 && same(cut, fresh) && fs::file_size(file) == size;
    check(repaired, "un archivo danado o a medias no vale: se rehace");

    // Otra cosa recortada por alfa: otros niveles, en otro archivo.
    asset::ModelData leaves = build();
    leaves.materials[1].base_color.w = 0.3f;
    asset::generateLods(leaves);
    check(files(own).size() == 2, "con un material recortado por alfa, en otro archivo");

    // Una textura con canal alfa pero toda opaca no es una hoja.
    {
        asset::ImageRgba8 image{};
        image.width = image.height = 32;
        image.pixels.assign(32u * 32u * 4u, 255);
        const fs::path png = root / "textura.png";
        const auto textured = [&](const char* name, bool embedded) {
            asset::ModelData model = build();
            asset::TextureData texture{};
            texture.name = name;
            if (embedded) {
                std::ifstream in(png, std::ios::binary);
                texture.encoded.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
            } else {
                texture.source_path = png.string();
            }
            model.textures.push_back(texture);
            model.materials[1].albedo_texture = 0;
            return model;
        };
        check(asset::saveImagePng(png, image), "escribe una textura opaca con canal alfa");
        before = asset::lodCacheStats();
        asset::ModelData opaque = textured("opaca", true), lazy = textured("opaca", false);
        asset::generateLods(opaque);
        asset::generateLods(lazy);
        check(asset::lodCacheStats().cached == before.cached + 2 && same(opaque, fresh) && same(lazy, fresh), "con canal alfa pero opaca no es una hoja");
        for (std::size_t i = 3; i < image.pixels.size(); i += 4 * 3) image.pixels[i] = 0;
        fs::remove(png);
        check(asset::saveImagePng(png, image), "escribe una textura con recortes");
        before = asset::lodCacheStats();
        asset::ModelData holes = textured("hojas", true);
        asset::generateLods(holes);
        check(asset::lodCacheStats().cached == before.cached + 1 && same(holes, leaves), "con pixeles transparentes, si");
    }

    // Lo que lleva el juego exportado: se busca solo por la malla y no se escribe nada.
    const asset::ShippedLods packed = asset::shipLods(second, shipped);
    const asset::ShippedLods other = asset::shipLods(leaves, root / "otro");
    check(packed.key != 0 && fs::exists(packed.file) && other.key == packed.key && other.content != packed.content,
          "para el juego: la misma malla con otros niveles se nota");
    asset::setLodCacheFolder({});
    asset::setShippedLodFolder(shipped);
    before = asset::lodCacheStats();
    asset::ModelData game = build();
    asset::generateLods(game);
    check(asset::lodCacheStats().shipped == before.shipped + 1 && same(game, fresh), "el juego exportado usa los suyos");
    asset::setShippedLodFolder({});
    asset::setAutomaticLods(false);
    asset::ModelData server = build();
    check(asset::generateLods(server) == 0 && server.lods.empty(), "un servidor no los hace");
    asset::setAutomaticLods(true);
    fs::remove_all(root);
}

// LODs automaticos: un terreno ondulado (malla cerrada) mas cientos de
// briznas sueltas, como un modelo de hierba.
void testLods() {
    std::printf("\nLODs automaticos\n");
    asset::ModelData model{};
    model.name = "lod_test";
    model.bones.resize(1);
    model.materials.resize(2);
    constexpr int kGrid = 160;
    for (int z = 0; z <= kGrid; ++z) {
        for (int x = 0; x <= kGrid; ++x) {
            asset::SkinnedVertex v{};
            v.position = Vec3{static_cast<float>(x) * 0.1f, std::sin(x * 0.07f) * std::cos(z * 0.05f),
                              static_cast<float>(z) * 0.1f};
            v.normal = Vec3{0, 1, 0};
            v.weights[0] = 1.0f;
            model.vertices.push_back(v);
        }
    }
    for (int z = 0; z < kGrid; ++z) {
        for (int x = 0; x < kGrid; ++x) {
            const auto a = static_cast<std::uint32_t>(z * (kGrid + 1) + x);
            const std::uint32_t b = a + 1;
            const auto c = static_cast<std::uint32_t>(a + kGrid + 1);
            const std::uint32_t d = c + 1;
            for (const std::uint32_t i : {a, c, b, b, c, d}) model.indices.push_back(i);
        }
    }
    const auto terrain_indices = static_cast<std::uint32_t>(model.indices.size());
    // Briznas: 2 triangulos cada una, sin compartir vertices.
    for (int blade = 0; blade < 3000; ++blade) {
        const float bx = static_cast<float>(blade % 60) * 0.26f;
        const float bz = static_cast<float>(blade / 60) * 0.31f;
        const auto base = static_cast<std::uint32_t>(model.vertices.size());
        for (int k = 0; k < 4; ++k) {
            asset::SkinnedVertex v{};
            v.position = Vec3{bx + (k & 1 ? 0.02f : 0.0f), 2.0f + (k & 2 ? 0.3f : 0.0f), bz};
            v.normal = Vec3{0, 0, 1};
            v.weights[0] = 1.0f;
            model.vertices.push_back(v);
        }
        for (const std::uint32_t i : {0u, 2u, 1u, 1u, 2u, 3u}) model.indices.push_back(base + i);
    }
    asset::SubMesh terrain{};
    terrain.index_count = terrain_indices;
    asset::SubMesh grass{};
    grass.first_index = terrain_indices;
    grass.index_count = static_cast<std::uint32_t>(model.indices.size()) - terrain_indices;
    grass.material = 1;
    model.submeshes = {terrain, grass};
    asset::clusterSubmeshes(model);

    const std::size_t levels = asset::generateLods(model);
    check(levels >= 3, "genera al menos 3 niveles");
    std::size_t previous = model.indices.size() / 3;
    bool decreasing = true;
    bool in_range = true;
    bool errors_grow = true;
    bool bounds_ok = true;
    bool both_materials = true;
    float previous_error = 0.0f;
    for (const asset::MeshLod& lod : model.lods) {
        std::size_t triangles = 0;
        bool has[2] = {false, false};
        for (const asset::SubMesh& submesh : lod.submeshes) {
            triangles += submesh.index_count / 3;
            if (submesh.material < 2) has[submesh.material] = true;
            if (submesh.first_index + submesh.index_count > model.lod_indices.size()) in_range = false;
            if (submesh.bounds_min.x > submesh.bounds_max.x) bounds_ok = false;
            for (std::uint32_t i = 0; in_range && i < submesh.index_count; ++i) {
                if (model.lod_indices[submesh.first_index + i] >= model.vertices.size()) in_range = false;
            }
        }
        decreasing = decreasing && triangles < previous;
        errors_grow = errors_grow && lod.error >= previous_error;
        both_materials = both_materials && has[0];
        std::printf("    LOD: %zu triangulos, error %.4f\n", triangles, lod.error);
        previous = triangles;
        previous_error = lod.error;
    }
    check(decreasing, "cada nivel tiene menos triangulos que el anterior");
    check(in_range, "los indices de los LODs estan dentro del buffer y de los vertices");
    check(errors_grow, "el error crece con el nivel");
    check(bounds_ok && both_materials, "cada nivel conserva el terreno con sus cajas");
    check(model.lods.empty() || model.lods[0].submeshes.size() >= 2, "el LOD1 sigue partido en clusteres");

    // Las mismas briznas con recorte por alfa (follaje): de lejos quedan menos y mas
    // grandes, asi que entre todas tapan lo mismo (antes desaparecian enteras).
    {
        asset::ModelData masked = model;
        masked.materials[1].base_color.w = 0.3f;
        asset::generateLods(masked);
        const float whole = lodArea(masked, masked.indices.get(), masked.submeshes, 1);
        bool kept = !masked.lods.empty(), fewer = true;
        std::size_t before = 3000u * 2u;
        for (const asset::MeshLod& lod : masked.lods) {
            std::size_t blades = 0;
            for (const asset::SubMesh& submesh : lod.submeshes) {
                if (submesh.material == 1) blades += submesh.index_count / 3;
            }
            const float area = lodArea(masked, masked.lod_indices.get(), lod.submeshes, 1);
            std::printf("    briznas: %zu triangulos, error %.3f, superficie %.0f %%\n", blades, lod.error, 100.0f * area / whole);
            kept = kept && blades > 0 && area > whole * 0.75f && area < whole * 1.35f;
            fewer = fewer && blades <= before;
            before = blades;
        }
        check(kept, "con recorte por alfa las briznas tapan lo mismo en todos los LODs (y el terreno baja)");
        check(fewer && before < 3000u, "y de lejos hay menos");
    }

    // LODs a mano (_LOD1 del archivo): sus vertices van detras de los de
    // LOD0, su material se empareja por nombre y sustituyen a los automaticos.
    {
        asset::ModelData manual = model;
        asset::ModelData level{};
        level.materials.push_back(manual.materials[0]);
        for (int k = 0; k < 4; ++k) {
            asset::SkinnedVertex v{};
            v.position = Vec3{k & 1 ? 15.0f : 0.0f, 0.0f, k & 2 ? 15.0f : 0.0f};
            v.normal = Vec3{0, 1, 0};
            v.weights[0] = 1.0f;
            level.vertices.push_back(v);
        }
        level.indices = {0, 2, 1, 1, 2, 3};
        asset::SubMesh quad{};
        quad.index_count = 6;
        level.submeshes = {quad};
        const std::size_t base_vertices = manual.vertices.size();
        const std::size_t levels_set = asset::setManualLods(manual, {&level});
        bool ok = levels_set == 1 && manual.lods.size() == 1 && manual.vertices.size() == base_vertices + 4 &&
                  manual.lods[0].error > 0.0f && !manual.lods[0].submeshes.empty();
        for (const asset::SubMesh& submesh : ok ? manual.lods[0].submeshes : std::vector<asset::SubMesh>{}) {
            ok = ok && submesh.material == 0 && submesh.first_index + submesh.index_count <= manual.lod_indices.size();
            for (std::uint32_t i = 0; ok && i < submesh.index_count; ++i) {
                const std::uint32_t v = manual.lod_indices[submesh.first_index + i];
                ok = v >= base_vertices && v < manual.vertices.size();
            }
        }
        check(ok, "los LODs a mano se anaden detras de LOD0 con su material");
    }

    // Calidad de texturas: una imagen de 256 con el limite en 64 se reduce al
    // decodificar (y sin limite queda igual).
    {
        asset::ImageRgba8 image{};
        image.width = image.height = 256;
        image.pixels.assign(256u * 256u * 4u, 0);
        for (std::size_t i = 0; i < image.pixels.size(); i += 4) {
            image.pixels[i] = static_cast<std::uint8_t>((i / 4) % 256);
            image.pixels[i + 3] = 255;
        }
        const std::filesystem::path png = std::filesystem::temp_directory_path() / "cramion_texture_limit.png";
        check(asset::saveImagePng(png, image), "escribe la imagen de prueba");
        const auto decode = [&](std::uint32_t limit) {
            asset::ModelData textured{};
            textured.indices = {0, 1, 2};
            textured.vertices.resize(3);
            asset::TextureData texture{};
            texture.name = "prueba";
            texture.source_path = png.string();
            textured.textures.push_back(texture);
            asset::setMaxTextureSize(limit);
            asset::finalizeModel(textured, "prueba");
            asset::setMaxTextureSize(0);
            return textured.textures[0];
        };
        const asset::TextureData limited = decode(64);
        const asset::TextureData full = decode(0);
        check(limited.width == 64 && limited.height == 64 && limited.pixels.size() == 64u * 64u * 4u,
              "con limite 64 la textura de 256 queda en 64x64");
        check(full.width == 256, "sin limite queda en 256");
        std::filesystem::remove(png);
    }

    // Compresion BC7 con cache (como Unity): la imagen sale en BC7 con todos
    // sus mips, casi igual a la original, opaca; la segunda vez se lee de la
    // cache; y una con recortes se marca con alfa.
    {
        const std::filesystem::path folder = std::filesystem::temp_directory_path() / "cramion_bc7_cache";
        std::filesystem::remove_all(folder);
        asset::ImageRgba8 image{};
        image.width = image.height = 256;
        image.pixels.assign(256u * 256u * 4u, 255);
        for (std::uint32_t y = 0; y < 256; ++y) {
            for (std::uint32_t x = 0; x < 256; ++x) {
                std::uint8_t* p = &image.pixels[(static_cast<std::size_t>(y) * 256 + x) * 4];
                p[0] = static_cast<std::uint8_t>(x);
                p[1] = static_cast<std::uint8_t>(y);
                p[2] = static_cast<std::uint8_t>((x * 7 + y * 13) % 256);
            }
        }
        const std::filesystem::path png = std::filesystem::temp_directory_path() / "cramion_bc7.png";
        check(asset::saveImagePng(png, image), "escribe la imagen para BC7");
        const auto decode = [&] {
            asset::ModelData textured{};
            textured.indices = {0, 1, 2};
            textured.vertices.resize(3);
            asset::TextureData texture{};
            texture.name = "bc7";
            texture.source_path = png.string();
            textured.textures.push_back(texture);
            asset::finalizeModel(textured, "bc7");
            return textured.textures[0];
        };
        asset::setTextureCacheFolder(folder);
        const asset::TextureData first = decode();
        check(first.format == asset::TextureFormat::Bc7 && first.mip_levels == 9, "BC7 con sus 9 mips");
        check(first.alpha == 0, "la imagen opaca no se marca con alfa");
        const std::vector<std::uint8_t> back = asset::decodeBlockCompressed(first);
        double error = 0.0;
        for (std::size_t i = 0; i < back.size() && i < image.pixels.size(); ++i) {
            const double d = static_cast<double>(back[i]) - image.pixels[i];
            error += d * d;
        }
        const double mse = error / static_cast<double>(image.pixels.size());
        const double psnr = mse > 0.0 ? 10.0 * std::log10(255.0 * 255.0 / mse) : 99.0;
        std::cout << "  BC7: PSNR " << psnr << " dB, " << first.pixels.size() << " bytes (RGBA8: "
                  << image.pixels.size() << ")\n";
        check(back.size() == image.pixels.size() && psnr > 40.0, "BC7 casi igual a la original (PSNR > 40 dB)");
        std::size_t cached_files = 0;
        for (const auto& entry : std::filesystem::directory_iterator(folder)) {
            cached_files += entry.path().extension() == ".dds" ? 1 : 0;
        }
        check(cached_files == 1, "queda un .dds en la cache");
        const asset::TextureData second = decode();
        check(second.format == asset::TextureFormat::Bc7 && second.pixels == first.pixels && second.alpha == 0,
              "la segunda vez sale igual de la cache");

        for (std::size_t i = 3; i < image.pixels.size(); i += 4 * 64) image.pixels[i] = 0;
        check(asset::saveImagePng(png, image), "escribe la imagen con recortes");
        check(decode().alpha == 1, "la imagen con recortes se marca con alfa");

        asset::setTextureCacheFolder({});
        check(decode().format == asset::TextureFormat::Rgba8, "sin carpeta de cache no se comprime");
        std::filesystem::remove(png);
        std::filesystem::remove_all(folder);
    }

    // Arrays de capas en BC7 con su cache (arboles y capas del terreno): un
    // degradado pasa (>= 40 dB) y vuelve igual de la cache; el ruido puro no
    // pasa y la cache lo apunta como RGBA8.
    {
        constexpr std::uint32_t kSide = 64;
        const auto chain = [&](bool noise) {
            asset::MipLayers layers(2);
            std::uint32_t seed = 12345;
            for (auto& layer : layers) {
                for (std::uint32_t side = kSide; side >= 1; side /= 2) {
                    std::vector<std::uint8_t> level(static_cast<std::size_t>(side) * side * 4);
                    for (std::uint32_t i = 0; i < side * side; ++i) {
                        for (std::uint32_t c = 0; c < 4; ++c) {
                            seed = seed * 1664525u + 1013904223u;
                            level[i * 4 + c] = noise ? static_cast<std::uint8_t>(seed >> 24)
                                                     : static_cast<std::uint8_t>(c == 3 ? 255 : (i % side) * 255 / side);
                        }
                    }
                    layer.push_back(std::move(level));
                    if (side == 1) break;
                }
            }
            return layers;
        };
        const asset::MipLayers smooth = chain(false);
        const asset::MipLayers noise = chain(true);
        std::atomic<bool> stop{false};
        asset::Bc7ArrayCache cache;
        cache.bc7.assign(2, 0);
        cache.blocks.assign(2, {});
        double psnr[2] = {0.0, 0.0};
        cache.bc7[0] = asset::compressBc7Layers(smooth, kSide, cache.blocks[0], stop, 2, false, psnr[0]) ? 1 : 0;
        cache.bc7[1] = asset::compressBc7Layers(noise, kSide, cache.blocks[1], stop, 2, false, psnr[1]) ? 1 : 0;
        if (!cache.bc7[1]) cache.blocks[1].clear();
        std::printf("    capas en BC7: degradado %.1f dB, ruido %.1f dB\n", psnr[0], psnr[1]);
        check(cache.bc7[0] == 1 && psnr[0] >= asset::kMinUiPsnr, "capas: un degradado pasa a BC7 (>= 40 dB)");
        check(cache.bc7[1] == 0, "capas: el ruido se queda en RGBA8 (pierde nitidez)");
        const std::uint64_t hash = asset::hashMipLayers(noise, asset::hashMipLayers(smooth, kSide));
        check(hash != asset::hashMipLayers(smooth, asset::hashMipLayers(noise, kSide)), "capas: el hash depende del orden");
        const std::filesystem::path file = std::filesystem::temp_directory_path() / "cramion_capas_bc7.bc7";
        check(asset::writeBc7ArrayCache(file, hash, kSide, {&smooth, &noise}, cache), "capas: se escribe la cache");
        asset::Bc7ArrayCache back;
        check(asset::readBc7ArrayCache(file, hash, kSide, {&smooth, &noise}, back) && back.bc7 == cache.bc7 &&
                  back.blocks[0] == cache.blocks[0] && back.blocks[1].empty(),
              "capas: la cache vuelve igual (BC7 y el apunte de RGBA8)");
        check(!asset::readBc7ArrayCache(file, hash + 1, kSide, {&smooth, &noise}, back), "capas: otro hash no vale");
        std::filesystem::remove(file);
    }

    // Un modelo animado (o pequeno) no tiene LODs.
    asset::ModelData small{};
    small.vertices.resize(3);
    small.indices = {0, 1, 2};
    small.submeshes = {asset::SubMesh{0, 3, 0}};
    check(asset::generateLods(small) == 0 && small.lods.empty(), "un modelo pequeno no genera LODs");

    // Orden para la cache de vertices: mismos triangulos en cada submalla,
    // menos vertices transformados por triangulo, y lo transparente igual.
    {
        asset::ModelData grid;
        constexpr std::uint32_t kSide = 64;
        for (std::uint32_t y = 0; y <= kSide; ++y) {
            for (std::uint32_t x = 0; x <= kSide; ++x) {
                asset::SkinnedVertex v{};
                v.position = Vec3{static_cast<float>(x), static_cast<float>(y), 0.0f};
                grid.vertices.push_back(v);
            }
        }
        std::vector<std::array<std::uint32_t, 3>> tris;
        for (std::uint32_t y = 0; y < kSide; ++y) {
            for (std::uint32_t x = 0; x < kSide; ++x) {
                const std::uint32_t a = y * (kSide + 1) + x;
                tris.push_back({a, a + 1, a + kSide + 1});
                tris.push_back({a + 1, a + kSide + 2, a + kSide + 1});
            }
        }
        // Desordenados (como tras los clusteres): un salto fijo por la lista.
        std::vector<std::array<std::uint32_t, 3>> shuffled;
        for (std::size_t i = 0, k = 0; i < tris.size(); ++i, k = (k + 2731) % tris.size()) shuffled.push_back(tris[k]);
        for (const auto& t : shuffled) grid.indices.insert(grid.indices.end(), t.begin(), t.end());
        const std::uint32_t half = static_cast<std::uint32_t>(grid.indices.size() / 2 / 3 * 3);
        grid.materials.resize(2);
        grid.materials[1].transparent = true;
        grid.submeshes = {asset::SubMesh{0, half, 0}, asset::SubMesh{half, static_cast<std::uint32_t>(grid.indices.size()) - half, 1}};
        const std::vector<std::uint32_t> original = grid.indices;
        const asset::VertexCacheStats stats = asset::optimizeVertexCache(grid);
        const auto sorted_tris = [](const std::vector<std::uint32_t>& idx, std::uint32_t first, std::uint32_t count) {
            std::vector<std::array<std::uint32_t, 3>> out;
            for (std::uint32_t i = first; i + 2 < first + count; i += 3) {
                std::array<std::uint32_t, 3> t{idx[i], idx[i + 1], idx[i + 2]};
                std::rotate(t.begin(), std::min_element(t.begin(), t.end()), t.end());  // mismo giro
                out.push_back(t);
            }
            std::sort(out.begin(), out.end());
            return out;
        };
        check(sorted_tris(grid.indices, 0, half) == sorted_tris(original, 0, half),
              "cache de vertices: los mismos triangulos (y con el mismo giro) en la submalla");
        check(std::equal(grid.indices.begin() + half, grid.indices.end(), original.begin() + half),
              "cache de vertices: la submalla transparente no cambia de orden");
        check(stats.acmr_after < stats.acmr_before * 0.7f && stats.acmr_after < 1.0f,
              "cache de vertices: menos vertices transformados por triangulo");
        std::printf("    ACMR de la rejilla desordenada: %.2f -> %.2f\n", stats.acmr_before, stats.acmr_after);
    }

    // Modelos reales (opcional): CRAMION_LOD_FILES="a.crdata;b.crdata".
    if (const char* files = std::getenv("CRAMION_LOD_FILES")) {
        std::string list(files);
        std::size_t start = 0;
        while (start < list.size()) {
            std::size_t end = list.find(';', start);
            if (end == std::string::npos) end = list.size();
            const std::filesystem::path file = list.substr(start, end - start);
            start = end + 1;
            const auto loaded = assets::AssetManager::readModel(Uuid{}, file, file.stem().string(), false);
            check(loaded != nullptr, "carga el modelo real");
        }
    }
}

// Presupuesto adaptativo con una GPU simulada: cada pasada cuesta segun las
// palancas, como en el motor.
// Una esfera de `rings` x `rings` caras dobles, con sus UV y un hueso (con un
// agujero minusculo en cada polo: ahi cada cara tendria su propio vertice y el
// simplificador no los puede mover).
void addBall(asset::ModelData& model, Vec3 center, float radius, int rings, std::uint32_t material, std::uint32_t joint) {
    const auto base = static_cast<std::uint32_t>(model.vertices.size());
    for (int y = 0; y <= rings; ++y) {
        for (int x = 0; x <= rings; ++x) {
            const float u = static_cast<float>(x) / static_cast<float>(rings), v = static_cast<float>(y) / static_cast<float>(rings);
            const float a = u * 6.2831853f, b = 0.01f + v * 3.1215927f;
            asset::SkinnedVertex vertex{};
            vertex.normal = Vec3{std::sin(b) * std::cos(a), std::cos(b), std::sin(b) * std::sin(a)};
            vertex.position = center + vertex.normal * radius;
            vertex.uv = {u, v};
            vertex.joints[0] = joint;
            vertex.weights[0] = 1.0f;
            model.vertices.push_back(vertex);
        }
    }
    asset::SubMesh submesh{};
    submesh.first_index = static_cast<std::uint32_t>(model.indices.size());
    submesh.material = material;
    const auto row = static_cast<std::uint32_t>(rings + 1);
    for (std::uint32_t y = 0; y < static_cast<std::uint32_t>(rings); ++y) {
        for (std::uint32_t x = 0; x < static_cast<std::uint32_t>(rings); ++x) {
            const std::uint32_t a = base + y * row + x;
            for (const std::uint32_t i : {a, a + row, a + 1, a + 1, a + row, a + row + 1}) model.indices.push_back(i);
        }
    }
    submesh.index_count = static_cast<std::uint32_t>(model.indices.size()) - submesh.first_index;
    model.submeshes.push_back(submesh);
}

// Modelos de bloques (voxeles): los niveles se rehacen con cubos mas grandes
// (BlockLod). Un arbol con el tronco de un bloque de grueso y la copa a medio
// llenar, cada cara con su trozo de atlas, como los exporta MagicaVoxel.
void testBlockLods() {
    std::printf("\n== LODs de modelos de bloques ==\n");
    constexpr int kSide = 44;
    constexpr float kStep = 0.15f;
    const Vec3 origin{-3.0f, 0.1f, 2.0f};
    std::vector<std::uint8_t> solid(kSide * kSide * kSide, 0);
    const auto at = [&](int x, int y, int z) -> std::uint8_t& {
        return solid[static_cast<std::size_t>((z * kSide + y) * kSide + x)];
    };
    const auto filled = [&](int x, int y, int z) {
        return x >= 0 && y >= 0 && z >= 0 && x < kSide && y < kSide && z < kSide && at(x, y, z) != 0;
    };
    std::uint32_t seed = 12345;
    const auto random = [&] {
        seed = seed * 1664525u + 1013904223u;
        return static_cast<float>(seed >> 8) / 16777216.0f;
    };
    for (int y = 0; y < 20; ++y) at(21, y, 23) = 1;
    for (int z = 0; z < kSide; ++z) {
        for (int y = 0; y < kSide; ++y) {
            for (int x = 0; x < kSide; ++x) {
                const float dx = static_cast<float>(x) - 21.0f, dy = static_cast<float>(y) - 29.0f, dz = static_cast<float>(z) - 23.0f;
                const float r = std::sqrt(dx * dx + dy * dy * 1.4f + dz * dz);
                if (r < 13.0f && random() < (r < 9.0f ? 0.97f : 0.6f)) at(x, y, z) = 1;
            }
        }
    }
    // Una cara por bloque al aire, con sus cuatro vertices, un texel del atlas y
    // un color de vertice.
    const auto build = [&](const Vec3& offset) {
        asset::ModelData m{};
        m.materials.resize(1);
        m.materials[0].name = "atlas";
        constexpr int kAtlas = 256;
        int texel = 0;
        std::vector<std::uint32_t> colors;
        for (int z = 0; z < kSide; ++z) {
            for (int y = 0; y < kSide; ++y) {
                for (int x = 0; x < kSide; ++x) {
                    if (!filled(x, y, z)) continue;
                    const std::uint32_t green = y < 18 ? 40u : (random() < 0.5f ? 120u : 200u);
                    for (int side = 0; side < 6; ++side) {
                        const int axis = side / 2, up = side & 1;
                        int n[3] = {x, y, z};
                        n[axis] += up != 0 ? 1 : -1;
                        if (filled(n[0], n[1], n[2])) continue;
                        const auto base = static_cast<std::uint32_t>(m.vertices.size());
                        for (int k = 0; k < 4; ++k) {
                            int c[3] = {x, y, z};
                            c[axis] += up;
                            c[(axis + 1) % 3] += k & 1;
                            c[(axis + 2) % 3] += k >> 1;
                            asset::SkinnedVertex v{};
                            v.position = origin + offset + Vec3{static_cast<float>(c[0]), static_cast<float>(c[1]), static_cast<float>(c[2])} * kStep;
                            (&v.normal.x)[axis] = up != 0 ? 1.0f : -1.0f;
                            v.uv = Vec2{(static_cast<float>(texel % kAtlas) + 0.25f + 0.5f * static_cast<float>(k & 1)) / kAtlas,
                                        (static_cast<float>(texel / kAtlas) + 0.25f + 0.5f * static_cast<float>(k >> 1)) / kAtlas};
                            v.weights[0] = 1.0f;
                            m.vertices.push_back(v);
                            colors.push_back(0xFF000000u | (green << 8));
                        }
                        ++texel;
                        // (axis+1) x (axis+2) = +axis
                        if (up != 0) {
                            for (const std::uint32_t i : {0u, 1u, 3u, 0u, 3u, 2u}) m.indices.push_back(base + i);
                        } else {
                            for (const std::uint32_t i : {0u, 3u, 1u, 0u, 2u, 3u}) m.indices.push_back(base + i);
                        }
                    }
                }
            }
        }
        m.vertex_colors = std::move(colors);
        asset::SubMesh all{};
        all.index_count = static_cast<std::uint32_t>(m.indices.size());
        m.submeshes = {all};
        return m;
    };
    asset::ModelData tree = build(Vec3{});
    const std::vector<std::uint32_t> lod0 = tree.indices.get();
    const std::size_t vertices = tree.vertices.size();
    asset::clusterSubmeshes(tree);
    const std::vector<std::uint32_t> clustered = tree.indices.get();
    const std::size_t levels = asset::generateLods(tree);
    check(levels >= 4, "un arbol de bloques tiene al menos 4 niveles");
    check(tree.lod0_vertices == vertices && tree.lod0VertexCount() == vertices && tree.vertices.size() > vertices &&
              tree.vertex_colors.size() == tree.vertices.size(),
          "los vertices de los niveles van detras de los de LOD0 (con su color)");
    check(tree.indices.get() == clustered, "LOD0 queda igual");

    // Lo que tapa de frente (eje Z) y el color medio de sus caras.
    const auto look = [&](const std::vector<std::uint32_t>& indices, std::size_t first, std::size_t count, double& green) {
        std::vector<std::uint8_t> shade(kSide * kSide, 0);
        double area = 0.0;
        green = 0.0;
        for (std::size_t i = first; i + 2 < first + count; i += 3) {
            const asset::SkinnedVertex& a = tree.vertices[indices[i]];
            const Vec3 n = core::cross(tree.vertices[indices[i + 1]].position - a.position, tree.vertices[indices[i + 2]].position - a.position);
            const double size = core::length(n);
            area += size;
            green += size * ((tree.vertex_colors[indices[i]] >> 8) & 255u);
            if (a.normal.z < 0.5f) continue;
            Vec3 lo{1e9f, 1e9f, 0.0f}, hi{-1e9f, -1e9f, 0.0f};
            for (int k = 0; k < 3; ++k) {
                const Vec3 p = (tree.vertices[indices[i + static_cast<std::size_t>(k)]].position - origin) * (1.0f / kStep);
                lo = Vec3{std::min(lo.x, p.x), std::min(lo.y, p.y), 0.0f};
                hi = Vec3{std::max(hi.x, p.x), std::max(hi.y, p.y), 0.0f};
            }
            for (int y = static_cast<int>(lo.y + 0.5f); y < static_cast<int>(hi.y + 0.5f); ++y) {
                for (int x = static_cast<int>(lo.x + 0.5f); x < static_cast<int>(hi.x + 0.5f); ++x) shade[static_cast<std::size_t>(y * kSide + x)] = 1;
            }
        }
        green /= std::max(area, 1e-9);
        return static_cast<double>(std::count(shade.begin(), shade.end(), std::uint8_t{1}));
    };
    double green0 = 0.0;
    const double shade0 = look(tree.indices.get(), 0, tree.indices.size(), green0);
    std::size_t previous = tree.indices.size();
    float previous_error = 0.0f;
    bool less = true, errors = true, range = true, facing = true, uvs = true, trunk = true, box = true, shape = true, color = true;
    for (const asset::MeshLod& lod : tree.lods) {
        std::size_t first = tree.lod_indices.size(), last = 0;
        for (const asset::SubMesh& submesh : lod.submeshes) {
            first = std::min<std::size_t>(first, submesh.first_index);
            last = std::max<std::size_t>(last, submesh.first_index + submesh.index_count);
        }
        const std::size_t count = last - first;
        Vec3 lo{1e9f, 1e9f, 1e9f}, hi{-1e9f, -1e9f, -1e9f};
        for (std::size_t i = first; i + 2 < last; i += 3) {
            const std::uint32_t* t = &tree.lod_indices[i];
            for (int k = 0; k < 3; ++k) {
                range = range && t[k] >= vertices && t[k] < tree.vertices.size();
                if (!range) continue;
                const asset::SkinnedVertex& v = tree.vertices[t[k]];
                lo = Vec3{std::min(lo.x, v.position.x), std::min(lo.y, v.position.y), std::min(lo.z, v.position.z)};
                hi = Vec3{std::max(hi.x, v.position.x), std::max(hi.y, v.position.y), std::max(hi.z, v.position.z)};
                uvs = uvs && v.uv.x > 0.0f && v.uv.x < 1.0f && v.uv.y > 0.0f && v.uv.y < 1.0f;
                // Por debajo de la copa (y del cubo que la empieza) solo esta el
                // tronco: un bloque de ancho.
                const float x = (v.position.x - origin.x) / kStep, y = (v.position.y - origin.y) / kStep;
                if (y < 17.0f - 2.0f * lod.error / kStep) trunk = trunk && x > 20.9f && x < 22.1f;
            }
            if (!range) break;
            const asset::SkinnedVertex& a = tree.vertices[t[0]];
            const Vec3 n = core::cross(tree.vertices[t[1]].position - a.position, tree.vertices[t[2]].position - a.position);
            facing = facing && core::dot(n, a.normal) > 0.0f;
        }
        double green = 0.0;
        const double shade = range ? look(tree.lod_indices.get(), first, count, green) : 0.0;
        std::printf("    LOD: %zu triangulos, error %.3f m, tapa %.0f de %.0f bloques, verde %.1f de %.1f\n", count / 3, lod.error, shade, shade0,
                    green, green0);
        less = less && count * 10 <= previous * 6;
        errors = errors && lod.error > previous_error;
        box = box && lo.y < origin.y + 0.01f && hi.y > origin.y + kStep * 38.0f && hi.y < origin.y + kStep * (kSide + 0.1f);
        shape = shape && shade > shade0 * 0.88 && shade < shade0 * 1.12;
        color = color && std::abs(green - green0) < 14.0;
        previous = count;
        previous_error = lod.error;
    }
    check(less && errors, "cada nivel, con el 60 % de triangulos del anterior o menos y mas error");
    check(range && facing, "sus indices son de sus vertices y las caras miran hacia fuera");
    check(uvs, "las UV siguen dentro del atlas");
    check(trunk, "el tronco sigue midiendo un bloque en todos los niveles");
    check(box, "va del suelo a la punta del modelo en todos los niveles");
    check(shape, "de frente tapa lo mismo que el modelo (12 %)");
    check(color, "el color medio es el del modelo");
    const std::size_t total = tree.vertices.size();
    const std::size_t indices = tree.lod_indices.size();
    asset::generateLods(tree);
    check(tree.vertices.size() == total && tree.lod_indices.size() == indices, "generarlos otra vez no acumula vertices");

    // Una losa con una sola textura: sigue siendo un rectangulo con la suya.
    {
        asset::ModelData slab = build(Vec3{});
        const auto base = static_cast<std::uint32_t>(slab.vertices.size());
        std::vector<std::uint32_t> colors = slab.vertex_colors.get();
        slab.materials.push_back(slab.materials[0]);
        slab.materials[1].name = "losa";
        for (int k = 0; k < 4; ++k) {
            asset::SkinnedVertex v{};
            v.position = origin + Vec3{k & 1 ? 40.0f : 0.0f, 0.0f, k & 2 ? 40.0f : 0.0f} * kStep;
            v.normal = Vec3{0.0f, 1.0f, 0.0f};
            v.uv = Vec2{k & 1 ? 1.0f : 0.0f, k & 2 ? 1.0f : 0.0f};
            slab.vertices.push_back(v);
            colors.push_back(0xFFFFFFFFu);
        }
        // (y otra debajo, mirando abajo, para que tenga un bloque de grueso)
        for (int k = 0; k < 4; ++k) {
            asset::SkinnedVertex v = slab.vertices[base + static_cast<std::uint32_t>(k)];
            v.position.y -= kStep;
            v.normal.y = -1.0f;
            slab.vertices.push_back(v);
            colors.push_back(0xFFFFFFFFu);
        }
        slab.vertex_colors = std::move(colors);
        const auto first = static_cast<std::uint32_t>(slab.indices.size());
        for (const std::uint32_t i : {0u, 3u, 1u, 0u, 2u, 3u}) slab.indices.push_back(base + i);
        for (const std::uint32_t i : {0u, 1u, 3u, 0u, 3u, 2u}) slab.indices.push_back(base + 4 + i);
        asset::SubMesh part{};
        part.first_index = first;
        part.index_count = 12;
        part.material = 1;
        slab.submeshes.push_back(part);
        asset::generateLods(slab);
        bool flat = !slab.lods.empty();
        bool texture = flat;
        for (const asset::MeshLod& lod : slab.lods) {
            std::size_t count = 0;
            for (const asset::SubMesh& submesh : lod.submeshes) {
                if (submesh.material != 1) continue;
                count += submesh.index_count / 3;
                for (std::uint32_t i = 0; i < submesh.index_count; ++i) {
                    const asset::SkinnedVertex& v = slab.vertices[slab.lod_indices[submesh.first_index + i]];
                    const float u = (v.position.x - origin.x) / (40.0f * kStep), w = (v.position.z - origin.z) / (40.0f * kStep);
                    texture = texture && std::abs(v.uv.x - u) < 0.02f && std::abs(v.uv.y - w) < 0.02f;
                }
            }
            std::printf("    losa: %zu triangulos\n", count);
            flat = flat && count >= 2 && count <= 90;
        }
        check(flat, "una losa grande sigue siendo unos pocos rectangulos en todos los niveles");
        check(texture, "y su textura cae donde caia");
    }
    // El vidrio sigue entero; con hojas recortadas por alfa no es de bloques.
    {
        asset::ModelData glass = build(Vec3{});
        glass.materials.push_back(glass.materials[0]);
        glass.materials[1].transparent = true;
        asset::SubMesh pane = glass.submeshes[0];
        pane.index_count = 60;
        pane.material = 1;
        glass.submeshes.push_back(pane);
        asset::generateLods(glass);
        bool kept = !glass.lods.empty();
        for (const asset::MeshLod& lod : glass.lods) {
            std::size_t count = 0;
            for (const asset::SubMesh& submesh : lod.submeshes) count += submesh.material == 1 ? submesh.index_count : 0;
            kept = kept && count == 60;
        }
        check(kept, "lo transparente pasa tal cual a cada nivel");
        asset::ModelData leaves = build(Vec3{});
        leaves.materials[0].base_color.w = 0.3f;
        asset::generateLods(leaves);
        // (los de cubos no usan ningun vertice del modelo)
        const auto rebuilt = [](const asset::ModelData& m) {
            for (const std::uint32_t i : m.lod_indices.get()) {
                if (i < m.lod0VertexCount()) return false;
            }
            return true;
        };
        check(!leaves.lods.empty() && !rebuilt(leaves), "con recorte por alfa no se rehace con cubos");
        // Una malla cualquiera (un vertice fuera de la rejilla).
        asset::ModelData loose = build(Vec3{});
        loose.vertices.mut()[17].position.x += kStep * 0.3f;
        asset::generateLods(loose);
        check(!loose.lods.empty() && !rebuilt(loose), "con un vertice fuera de la rejilla tampoco");
    }
    // Pequeno: tambien tiene niveles (con 256 triangulos o mas).
    {
        for (int z = 0; z < kSide; ++z) {
            for (int y = 0; y < kSide; ++y) {
                for (int x = 0; x < kSide; ++x) at(x, y, z) = y < 20 && x >= 20 && x < 24 && z >= 20 && z < 24 ? 1 : 0;
            }
        }
        asset::ModelData post = build(Vec3{5.0f, -2.0f, 1.0f});
        const std::size_t triangles = post.indices.size() / 3;
        check(triangles < 4096 && asset::generateLods(post) >= 2, "un poste de bloques de 700 triangulos tambien tiene niveles");
    }
}

// Los meshlets (Meshlets.h): cada triangulo una vez, y los mismos recien hechos, de la
// cache y del juego exportado.
void testMeshletCache() {
    std::printf("\n== Meshlets guardados ==\n");
    namespace fs = std::filesystem;
    constexpr std::uint32_t kGlass = 2;
    // Una caja cerrada en rejilla, un suelo abierto y un cristal, con sus niveles.
    const auto build = [](int cells) {
        asset::ModelData model = emptyModel("meshlets", 3);
        const Vec3 x{2, 0, 0}, y{0, 2, 0}, z{0, 0, 2}, o{0, 0, 0};
        addSheet(model, 0, o, y, x, cells, cells);
        addSheet(model, 0, z, x, y, cells, cells);
        addSheet(model, 0, o, z, y, cells, cells);
        addSheet(model, 0, x, y, z, cells, cells);
        addSheet(model, 0, o, x, z, cells, cells);
        addSheet(model, 0, y, z, x, cells, cells);
        addSheet(model, kGlass, Vec3{4, 0, 0}, x, y, cells, cells);
        asset::generateLods(model);
        return model;
    };
    const auto same = [](const asset::MeshletMesh& a, const asset::MeshletMesh& b) {
        if (a.meshlets.size() != b.meshlets.size() || a.vertices != b.vertices || a.triangles != b.triangles ||
            a.ranges.size() != b.ranges.size() || a.closed != b.closed || a.one_bone != b.one_bone) {
            return false;
        }
        for (std::size_t l = 0; l < a.ranges.size(); ++l) {
            if (a.ranges[l].size() != b.ranges[l].size()) return false;
            for (std::size_t s = 0; s < a.ranges[l].size(); ++s) {
                if (a.ranges[l][s].count != b.ranges[l][s].count ||
                    (a.ranges[l][s].count != 0 && a.ranges[l][s].first != b.ranges[l][s].first)) {
                    return false;
                }
            }
        }
        return a.meshlets.empty() ||
               std::memcmp(a.meshlets.data(), b.meshlets.data(), a.meshlets.size() * sizeof(asset::Meshlet)) == 0;
    };
    const auto corners = [](std::uint32_t a, std::uint32_t b, std::uint32_t c) {
        std::array<std::uint32_t, 3> t{a, b, c};
        std::rotate(t.begin(), std::min_element(t.begin(), t.end()), t.end());
        return t;
    };

    asset::setMeshletCacheFolder({});
    asset::setShippedMeshletFolder({});
    const asset::ModelData model = build(40);
    const asset::MeshletMesh fresh = asset::meshletsOf(model);
    bool whole = fresh.ranges.size() == model.lods.size() + 1 && !model.lods.empty();
    bool small = true, inside = true;
    for (std::size_t level = 0; whole && level < fresh.ranges.size(); ++level) {
        const auto& submeshes = level == 0 ? model.submeshes : model.lods[level - 1].submeshes;
        const std::vector<std::uint32_t>& indices = level == 0 ? model.indices.get() : model.lod_indices.get();
        whole = whole && fresh.ranges[level].size() == submeshes.size();
        for (std::size_t s = 0; whole && s < submeshes.size(); ++s) {
            std::vector<std::array<std::uint32_t, 3>> want, have;
            for (std::uint32_t i = 0; i + 2 < submeshes[s].index_count; i += 3) {
                const std::uint32_t* t = &indices[submeshes[s].first_index + i];
                want.push_back(corners(t[0], t[1], t[2]));
            }
            const asset::MeshletRange range = fresh.ranges[level][s];
            for (std::uint32_t m = range.first; m < range.first + range.count; ++m) {
                const asset::Meshlet& meshlet = fresh.meshlets[m];
                small = small && meshlet.vertex_count <= 64 && meshlet.triangle_count <= 124;
                const std::uint32_t* v = &fresh.vertices[meshlet.vertex_offset];
                const std::uint8_t* t = &fresh.triangles[meshlet.triangle_offset];
                for (std::uint32_t k = 0; k < meshlet.triangle_count; ++k) {
                    have.push_back(corners(v[t[k * 3]], v[t[k * 3 + 1]], v[t[k * 3 + 2]]));
                }
                const Vec3 center{meshlet.center_radius.x, meshlet.center_radius.y, meshlet.center_radius.z};
                for (std::uint32_t k = 0; k < meshlet.vertex_count; ++k) {
                    inside = inside && core::length(model.vertices.get()[v[k]].position - center) <= meshlet.center_radius.w * 1.001f + 1e-4f;
                }
            }
            std::sort(want.begin(), want.end());
            std::sort(have.begin(), have.end());
            whole = want == have;
        }
    }
    check(whole, "en todos los niveles, cada triangulo en un meshlet y solo en uno");
    check(small && inside, "como mucho 64 vertices y 124 triangulos, dentro de su esfera");
    check(!fresh.closed && fresh.one_bone, "con el cristal suelto la malla no esta cerrada; un solo hueso");

    // Sin el cristal, como si no estuviera en el modelo.
    std::vector<bool> glass(3, false);
    glass[kGlass] = true;
    asset::ModelData solid = build(40);
    const auto empty = [&](std::vector<asset::SubMesh>& submeshes) {
        for (asset::SubMesh& s : submeshes) {
            if (s.material == kGlass) s.index_count = 0;
        }
    };
    empty(solid.submeshes);
    for (asset::MeshLod& lod : solid.lods) empty(lod.submeshes);
    const asset::MeshletMesh without = asset::meshletsOf(model, glass);
    check(without.closed && same(without, asset::meshletsOf(solid)), "sin los transparentes: los mismos que si no estuvieran, y cerrada");
    check(same(asset::meshletsOf(model, std::vector<bool>(3, false)), fresh) && asset::meshletsOf(model, std::vector<bool>(3, true)).meshlets.empty(),
          "sin quitar nada, todos; quitando todo, ninguno");

    const fs::path root = fs::temp_directory_path() / "cramion_meshlet_cache";
    fs::remove_all(root);
    const fs::path own = root / "propia", shipped = root / "juego";
    const auto files = [](const fs::path& folder) {
        std::vector<fs::path> out;
        std::error_code ec;
        for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) out.push_back(it->path());
        return out;
    };
    asset::setMeshletCacheFolder(own);
    asset::MeshletCacheStats before = asset::meshletCacheStats();
    const asset::MeshletMesh first = asset::meshletsOf(model);
    asset::MeshletCacheStats after = asset::meshletCacheStats();
    check(after.built == before.built + 1 && files(own).size() == 1 && same(first, fresh), "la primera vez se hacen y se guardan");
    before = after;
    const asset::MeshletMesh second = asset::meshletsOf(model);
    after = asset::meshletCacheStats();
    check(after.cached == before.cached + 1 && after.built == before.built && same(second, fresh), "la segunda se leen y son los mismos");
    check(same(asset::meshletsOf(model, glass), without), "y de la cache tambien se quitan los transparentes");

    bool repaired = !files(own).empty();
    if (repaired) {
        const fs::path file = files(own).front();
        const auto size = fs::file_size(file);
        for (const std::uintmax_t at : {std::uintmax_t{20}, std::uintmax_t{40}, std::uintmax_t{80}, size / 2, size - 1}) {
            {
                std::fstream f(file, std::ios::binary | std::ios::in | std::ios::out);
                f.seekg(static_cast<std::streamoff>(at));
                char byte = 0;
                f.read(&byte, 1);
                byte = static_cast<char>(byte ^ 0x21);
                f.seekp(static_cast<std::streamoff>(at));
                f.write(&byte, 1);
            }
            before = asset::meshletCacheStats();
            repaired = repaired && same(asset::meshletsOf(model), fresh) && asset::meshletCacheStats().built == before.built + 1;
        }
        fs::resize_file(file, size / 3);
        before = asset::meshletCacheStats();
        repaired = repaired && same(asset::meshletsOf(model), fresh) && asset::meshletCacheStats().built == before.built + 1 &&
                   fs::file_size(file) == size;
        std::printf("    %zu meshlets en %llu KB (en memoria, %zu)\n", fresh.meshlets.size(),
                    static_cast<unsigned long long>(size >> 10),
                    (fresh.meshlets.size() * sizeof(asset::Meshlet) + fresh.vertices.size() * 4 + fresh.triangles.size()) >> 10);
    }
    check(repaired, "un archivo danado o a medias no vale: se rehace");

    // Otra malla (un triangulo dado la vuelta): otro archivo. Una pequena no se guarda.
    asset::ModelData turned = build(40);
    {
        std::vector<std::uint32_t> indices = turned.indices.get();
        std::swap(indices[0], indices[1]);
        turned.indices = std::move(indices);
    }
    const asset::MeshletMesh other = asset::meshletsOf(turned);
    check(files(own).size() == 2 && !same(other, fresh), "con un triangulo distinto, en otro archivo");
    const asset::ModelData tiny = build(4);
    check(!asset::meshletsOf(tiny).meshlets.empty() && files(own).size() == 2, "una malla pequena se hace y no se guarda");

    const fs::path packed = asset::shipMeshlets(model, shipped);
    asset::ModelData moving = build(40);
    moving.animations.resize(1);
    check(!packed.empty() && fs::exists(packed) && asset::shipMeshlets(moving, shipped).empty() && asset::shipMeshlets(tiny, shipped).empty() &&
              files(shipped).size() == 1,
          "para el juego: los de lo que no se anima y es grande");
    asset::setMeshletCacheFolder({});
    asset::setShippedMeshletFolder(shipped);
    before = asset::meshletCacheStats();
    const asset::MeshletMesh game = asset::meshletsOf(model);
    check(asset::meshletCacheStats().shipped == before.shipped + 1 && same(game, fresh), "el juego exportado usa los suyos");
    asset::setShippedMeshletFolder({});
    fs::remove_all(root);
}

void testTriangleLimit() {
    std::printf("\nTope de triangulos por modelo (pipeline PSX)\n");
    // Un cuerpo de 80000 triangulos, unos ojos de 5000 y un vidrio, con dos
    // brazos muy juntos que van a huesos distintos.
    asset::ModelData model{};
    model.name = "tope";
    model.bones.resize(3);
    for (int i = 0; i < 3; ++i) model.bones[i].offset.m[3][0] = i == 0 ? 0.0f : i == 1 ? -1.3f : -1.62f;
    model.materials.resize(4);
    addBall(model, Vec3{0, 0, 0}, 1.0f, 200, 0, 0);
    addBall(model, Vec3{0.3f, 0.5f, 0.85f}, 0.08f, 50, 1, 0);
    addBall(model, Vec3{0, 0, 0}, 1.2f, 20, 2, 0);
    addBall(model, Vec3{1.3f, 0, 0}, 0.15f, 80, 3, 1);
    addBall(model, Vec3{1.62f, 0, 0}, 0.15f, 80, 3, 2);
    asset::clusterSubmeshes(model);
    asset::generateLods(model);
    const asset::MeshLimitSource source = asset::meshLimitSource(model, {0, 0, 2, 0});
    check(asset::opaqueTriangles(source) == 80000 + 5000 + 2 * 12800, "cuenta los triangulos sin lo transparente");

    for (const std::size_t limit : {500u, 200u, 2000u}) {
        const auto start = std::chrono::steady_clock::now();
        const asset::LimitedMesh mesh = asset::limitTriangles(source, limit);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        std::size_t per_material[4] = {};
        bool in_range = !mesh.indices.empty(), boxes = true, arms_apart = true;
        Vec3 low{1e9f, 1e9f, 1e9f}, high{-1e9f, -1e9f, -1e9f};
        for (const asset::SubMesh& submesh : mesh.submeshes) {
            in_range = in_range && submesh.first_index + submesh.index_count <= mesh.indices.size() && submesh.material < 4;
            boxes = boxes && submesh.bounds_min.x <= submesh.bounds_max.x;
            for (std::uint32_t i = submesh.first_index; in_range && i < submesh.first_index + submesh.index_count; i += 3) {
                ++per_material[submesh.material];
                const std::vector<asset::SkinnedVertex>& v = model.vertices.get();
                for (int k = 0; k < 3; ++k) {
                    in_range = in_range && mesh.indices[i + k] < v.size();
                    if (!in_range) break;
                    const Vec3& p = v[mesh.indices[i + k]].position;
                    if (submesh.material == 0) {
                        low = Vec3{std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
                        high = Vec3{std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
                    }
                    arms_apart = arms_apart && v[mesh.indices[i + k]].joints[0] == v[mesh.indices[i]].joints[0];
                }
            }
        }
        std::printf("    tope %zu: %zu triangulos (cuerpo %zu, ojos %zu, brazos %zu) en %.1f ms\n", limit, mesh.triangles,
                    per_material[0], per_material[1], per_material[3], ms);
        check(mesh.triangles <= limit * 11 / 10 && mesh.triangles >= limit / 2, "el tope se cumple (y se aprovecha)");
        check(in_range && boxes, "los indices y las cajas valen");
        check(per_material[0] >= 20 && per_material[1] >= 2 && per_material[3] >= 4 && per_material[2] == 0,
              "cada material conserva lo suyo; lo transparente no entra");
        check(low.x < -0.9f && low.y < -0.9f && low.z < -0.9f && high.x > 0.9f && high.y > 0.9f && high.z > 0.9f,
              "el cuerpo conserva su tamano");
        check(arms_apart, "no suelda lo que mueven huesos distintos");
    }
    check(asset::limitTriangles(source, 0).indices.empty() && asset::limitTriangles(source, 1000000).indices.empty(),
          "sin tope, o si ya cabe, no hace nada");

    // Una copa de 3000 hojas sueltas: clarea por igual, no se queda en nada.
    asset::ModelData leaves{};
    leaves.bones.resize(1);
    leaves.materials.resize(1);
    for (std::uint32_t leaf = 0; leaf < 3000; ++leaf) {
        const float a = static_cast<float>(leaf) * 2.399963f, r = std::sqrt(static_cast<float>(leaf) / 3000.0f) * 4.0f;
        for (int k = 0; k < 4; ++k) {
            asset::SkinnedVertex v{};
            v.position = Vec3{std::cos(a) * r + (k & 1 ? 0.2f : 0.0f), static_cast<float>(leaf % 17) * 0.2f + (k & 2 ? 0.2f : 0.0f),
                              std::sin(a) * r};
            v.normal = Vec3{0, 0, 1};
            v.weights[0] = 1.0f;
            leaves.vertices.push_back(v);
        }
        for (const std::uint32_t i : {0u, 2u, 1u, 1u, 2u, 3u}) leaves.indices.push_back(leaf * 4 + i);
    }
    asset::SubMesh crown{};
    crown.index_count = static_cast<std::uint32_t>(leaves.indices.size());
    leaves.submeshes = {crown};
    const asset::LimitedMesh thinned = asset::limitTriangles(asset::meshLimitSource(leaves, {1}), 600);
    int quadrants[4] = {};
    for (std::size_t i = 0; i + 2 < thinned.indices.size(); i += 6) {
        const Vec3& p = leaves.vertices[thinned.indices[i]].position;
        ++quadrants[(p.x > 0.0f ? 1 : 0) + (p.z > 0.0f ? 2 : 0)];
    }
    std::printf("    hojas: %zu triangulos de 6000 (%d %d %d %d por cuadrante)\n", thinned.triangles, quadrants[0], quadrants[1],
                quadrants[2], quadrants[3]);
    check(thinned.triangles <= 660 && thinned.triangles >= 540, "las hojas llegan al tope");
    check(*std::min_element(quadrants, quadrants + 4) * 2 > *std::max_element(quadrants, quadrants + 4), "y se reparten por toda la copa");
}

void testFrameBudget() {
    std::printf("\nPresupuesto adaptativo\n");
    using gfx::Lever;
    gfx::FrameBudget budget;
    budget.setStartLevels(gfx::HardwareTier::High);
    budget.setTargetFps(60.0f);  // 16.7 ms
    float load = 1.0f;           // lo pesada que es la escena
    const auto simulate = [&](std::vector<gfx::GpuTiming>& passes) {
        const float res = budget.renderScale() * budget.renderScale();
        const float lod = 1.0f / (1.0f + 0.5f * budget.level(Lever::Lod));
        const float shadow = 1.0f / (1.0f + 0.6f * budget.level(Lever::ShadowDetail));
        passes = {
            {"Sombras (cascadas)", 8.0f * load * shadow * (0.6f + 0.4f * lod)},
            {"Geometria + culling", 5.0f * load * lod * (0.5f + 0.5f * res)},
            {"GI", budget.level(Lever::Gi) > 0 ? 0.0f : 3.4f * res},
            {"Reflejos", budget.level(Lever::Reflections) > 0 ? 0.0f : 0.9f * res},
            {"SSAO", budget.level(Lever::Ssao) > 0 ? 0.0f : 0.3f * res},
            {"Iluminacion", 0.6f * res},
            {"Volumetrica", (budget.level(Lever::Volumetric) > 0 ? 0.2f : 0.4f) * res},
        };
        float total = 0.4f;
        for (const gfx::GpuTiming& t : passes) total += t.milliseconds;
        return total;
    };
    std::vector<gfx::GpuTiming> passes;
    float gpu = 0.0f;
    const float dt = 1.0f / 60.0f;
    float reached = -1.0f;
    int changes_late = 0;
    std::string last;
    for (int frame = 0; frame < 60 * 30; ++frame) {
        gpu = simulate(passes);
        budget.update(dt, gpu, passes);
        const float t = frame * dt;
        if (reached < 0.0f && budget.smoothedGpuMs() <= budget.targetMilliseconds()) reached = t;
        if (t > 20.0f && budget.lastAction() != last) ++changes_late;
        last = budget.lastAction();
    }
    std::printf("    GPU %.2f ms (objetivo %.2f), en objetivo a los %.1f s; LOD %u, sombras %u, GI %u, escala %.2f\n", gpu,
                budget.targetMilliseconds(), reached, budget.level(Lever::Lod), budget.level(Lever::ShadowDetail),
                budget.level(Lever::Gi), budget.renderScale());
    check(reached >= 0.0f && reached < 6.0f, "llega al objetivo en menos de 6 s");
    check(gpu <= budget.targetMilliseconds() * 1.02f, "se queda dentro del presupuesto");
    check(changes_late <= 1, "no oscila (casi sin cambios en los ultimos 10 s)");
    check(budget.level(Lever::Lod) + budget.level(Lever::ShadowDetail) > 0 && budget.level(Lever::Gi) == 0,
          "baja primero lo que mas ahorra y menos se nota (sombras/LOD antes que la GI)");
    check(budget.level(Lever::CameraFx) == 0 && budget.level(Lever::Clouds) == 0,
          "una escena sin desenfoques ni nubes nunca baja esas palancas");
    std::printf("    ahorro medido del primer paso de LOD: %.2f ms\n", budget.learnedSaving(Lever::Lod, 0));
    check(budget.learnedSaving(Lever::Lod, 0) > 0.5f, "mide y recuerda lo que ahorro el paso que dio");

    // La escena se aligera: vuelve a subir la calidad sin pasarse.
    load = 0.3f;
    for (int frame = 0; frame < 60 * 40; ++frame) {
        gpu = simulate(passes);
        budget.update(dt, gpu, passes);
    }
    std::printf("    escena ligera: GPU %.2f ms; LOD %u, sombras %u, escala %.2f\n", gpu, budget.level(Lever::Lod),
                budget.level(Lever::ShadowDetail), budget.renderScale());
    check(budget.level(Lever::ShadowDetail) == 0 && budget.level(Lever::Lod) == 0, "con margen recupera la calidad");
    check(gpu <= budget.targetMilliseconds(), "y sigue dentro del presupuesto");

    // El usuario cambia un ajuste: lo bajado vuelve al punto de partida en el
    // acto (antes seguia bajado hasta reiniciar el motor).
    {
        gfx::FrameBudget b;
        b.setTargetFps(60.0f);
        std::vector<gfx::GpuTiming> heavy = {{"GI", 20.0f}, {"SSAO", 4.0f}, {"Reflejos", 4.0f}};
        for (int frame = 0; frame < 60 * 10; ++frame) b.update(dt, 40.0f, heavy);
        int lowered = 0;
        for (std::size_t i = 0; i < gfx::kLeverCount; ++i) lowered += b.level(static_cast<Lever>(i));
        check(lowered > 0, "con la GPU desbordada baja palancas");
        b.reset();
        int after = 0;
        for (std::size_t i = 0; i < gfx::kLeverCount; ++i) after += b.level(static_cast<Lever>(i));
        check(after == 0 && b.renderScale() == 1.0f, "reset devuelve toda la calidad al instante");
        gfx::PostProcessSettings before{};
        before.global_illumination = false;
        gfx::PostProcessSettings now = before;
        check(!gfx::postQualityRaised(before, now), "sin cambios no se reinicia");
        now.global_illumination = true;
        check(gfx::postQualityRaised(before, now), "prender la GI reinicia el presupuesto");
    }

    // GPU de gama baja (3 veces mas lenta): tiene que bajar hondo, sin oscilar.
    {
        gfx::FrameBudget weak;
        weak.setStartLevels(gfx::HardwareTier::Low);
        weak.setTargetFps(60.0f);
        std::vector<gfx::GpuTiming> p;
        float ms = 0.0f;
        float in_target = -1.0f;
        int late_changes = 0;
        std::string previous;
        for (int frame = 0; frame < 60 * 60; ++frame) {
            const float res = weak.renderScale() * weak.renderScale();
            const float lod = 1.0f / (1.0f + 0.5f * weak.level(Lever::Lod));
            const float shadow = 1.0f / (1.0f + 0.6f * weak.level(Lever::ShadowDetail));
            p = {{"Sombras (cascadas)", 24.0f * shadow * (0.6f + 0.4f * lod)},
                 {"Geometria + culling", 15.0f * lod * (0.5f + 0.5f * res)},
                 {"GI", weak.level(Lever::Gi) > 0 ? 0.0f : 10.0f * res},
                 {"Reflejos", weak.level(Lever::Reflections) > 0 ? 0.0f : 2.7f * res},
                 {"SSAO", weak.level(Lever::Ssao) > 0 ? 0.0f : 1.0f * res},
                 {"Iluminacion", 1.8f * res},
                 {"Volumetrica", (weak.level(Lever::Volumetric) > 0 ? 0.6f : 1.2f) * res}};
            ms = 1.2f * res;
            for (const gfx::GpuTiming& t : p) ms += t.milliseconds;
            weak.update(dt, ms, p);
            if (in_target < 0.0f && weak.smoothedGpuMs() <= weak.targetMilliseconds()) in_target = frame * dt;
            if (frame * dt > 45.0f && weak.lastAction() != previous) ++late_changes;
            previous = weak.lastAction();
        }
        std::printf("    gama baja: GPU %.2f ms, en objetivo a los %.1f s; LOD %u, sombras %u, GI %u, escala %.2f\n", ms,
                    in_target, weak.level(Lever::Lod), weak.level(Lever::ShadowDetail), weak.level(Lever::Gi),
                    weak.renderScale());
        check(in_target >= 0.0f && in_target < 15.0f && ms <= weak.targetMilliseconds() * 1.02f,
              "gama baja: llega a 60 FPS en menos de 15 s");
        check(late_changes <= 1, "gama baja: estable al final");
        const gfx::PostProcessSettings low = weak.apply(gfx::PostProcessSettings{});
        check(weak.level(Lever::Volumetric) == 0 ||
                  (low.volumetric_light && low.volumetric_steps <= 16 && low.volumetric_steps >= 8 && !low.light_shafts),
              "gama baja: el polvo se abarata pero no se apaga (no depende de mirar al sol)");
    }

    // GPU sin timestamps (algunas de movil): solo el tiempo del frame, sin
    // tiempos por pasada. Tiene que bajar igual, y no solo la resolucion (la
    // unica palanca cuyo ahorro se podia estimar sin pasadas).
    {
        gfx::FrameBudget blind;
        blind.setTargetFps(30.0f);
        const std::vector<gfx::GpuTiming> none;
        for (int frame = 0; frame < 60 * 10; ++frame) blind.update(dt, 60.0f, none);
        int effects = 0;
        for (std::size_t i = 0; i < gfx::kLeverCount; ++i) {
            if (static_cast<Lever>(i) != Lever::RenderScale) effects += blind.level(static_cast<Lever>(i));
        }
        std::printf("    sin timestamps: %d pasos de efectos, escala %.2f\n", effects, blind.renderScale());
        check(effects > 0 && blind.renderScale() < 1.0f,
              "sin tiempos por pasada (GPU sin timestamps) baja efectos y resolucion");
    }

    // Con DLSS o FSR 3, una escena que se pasa por poco baja la resolucion
    // interna y deja en paz los modelos, los reflejos y la luz rebotada.
    {
        gfx::FrameBudget sharp;
        sharp.setStartLevels(gfx::HardwareTier::High);
        sharp.setTargetFps(60.0f);
        sharp.setTemporalUpscaler(true);
        float ms = 0.0f;
        for (int frame = 0; frame < 60 * 30; ++frame) {
            const float res = sharp.renderScale() * sharp.renderScale();
            const float lod = 1.0f / (1.0f + 0.2f * sharp.level(Lever::Lod));
            const std::vector<gfx::GpuTiming> p = {
                {"Sombras (cascadas)", 2.0f},
                {"Geometria + culling", 4.5f * lod * (0.5f + 0.5f * res)},
                {"GI", sharp.level(Lever::Gi) > 0 ? 0.0f : 5.0f * res},
                {"Reflejos", sharp.level(Lever::Reflections) > 0 ? 0.0f : 4.0f * res},
                {"Iluminacion", 3.0f * res},
                {"Volumetrica", 2.0f * res}};
            ms = 1.0f;
            for (const gfx::GpuTiming& t : p) ms += t.milliseconds;
            sharp.update(dt, ms, p);
        }
        std::printf("    con DLSS: GPU %.2f ms; LOD %u, reflejos %u, GI %u, escala %.2f\n", ms, sharp.level(Lever::Lod),
                    sharp.level(Lever::Reflections), sharp.level(Lever::Gi), sharp.renderScale());
        check(ms <= sharp.targetMilliseconds() * 1.02f && sharp.renderScale() < 1.0f && sharp.level(Lever::Lod) == 0 &&
                  sharp.level(Lever::Reflections) == 0 && sharp.level(Lever::Gi) == 0,
              "con un escalador temporal baja la resolucion interna antes que el detalle y la luz");
    }
    {
        gfx::FrameBudget high;
        gfx::FrameBudget low;
        high.setStartLevels(gfx::HardwareTier::High);
        low.setStartLevels(gfx::HardwareTier::Low);
        const std::vector<gfx::GpuTiming> heavy = {{"Geometria + culling", 60.0f}};
        for (int frame = 0; frame < 60 * 20; ++frame) {
            high.update(dt, 80.0f, heavy);
            low.update(dt, 80.0f, heavy);
        }
        const gfx::PostProcessSettings full{};
        check(high.level(Lever::Lod) == 3 && high.apply(full).lod_pixel_error <= full.lod_pixel_error * 3.6f &&
                  low.apply(full).lod_pixel_error >= full.lod_pixel_error * 7.9f,
              "en gama alta el detalle de los modelos no baja de 3,5 pixeles de error; en gama baja, de 8");
    }

    // Apagado: nada cambia.
    budget.setEnabled(false);
    gfx::PostProcessSettings user{};
    const gfx::PostProcessSettings applied = budget.apply(user);
    check(applied.global_illumination == user.global_illumination && applied.lod_pixel_error == user.lod_pixel_error &&
              budget.renderScale() == 1.0f,
          "apagado no toca nada");
    check(gfx::tierFor(2048, false) == gfx::HardwareTier::Low && gfx::tierFor(8192, false) == gfx::HardwareTier::High &&
              gfx::tierFor(16384, true) == gfx::HardwareTier::Low && gfx::shadowResolutionFor(gfx::HardwareTier::Low) == 1536,
          "perfiles de hardware y resolucion de sombras");
}

int budgetLevelSum(const gfx::FrameBudget& b) {
    int sum = 0;
    for (std::size_t i = 0; i < gfx::kLeverCount; ++i) sum += b.level(static_cast<gfx::Lever>(i));
    return sum;
}

// Arranque en una GPU lenta (el "media 0" de los logs): el perfilador aun no
// tiene el primer frame (0 ms) y despues todos pasan de 8 ms. Y los tirones.
void testFrameBudgetStartup() {
    std::printf("\nPresupuesto: arranque, tirones y saltos\n");
    using gfx::Lever;
    {
        gfx::FrameBudget b;
        b.setStartLevels(gfx::HardwareTier::Low);
        b.setTargetFps(60.0f);
        const int start_sum = budgetLevelSum(b);
        b.update(1.0f / 60.0f, 0.0f, {});
        const std::vector<gfx::GpuTiming> passes = {{"GI", 10.0f}, {"Iluminacion", 8.0f}, {"Geometria + culling", 12.0f}};
        for (int frame = 0; frame < 15 * 20; ++frame) b.update(1.0f / 15.0f, 70.0f, passes);
        std::printf("    GPU lenta: media %.2f ms, escala %.2f, suma de palancas %d (salida %d)\n", b.smoothedGpuMs(),
                    b.renderScale(), budgetLevelSum(b), start_sum);
        check(b.smoothedGpuMs() > 50.0f, "GPU lenta: la media no se queda en 0 (el 0 del primer frame no cuenta)");
        check(b.level(Lever::RenderScale) >= 3 && budgetLevelSum(b) >= start_sum,
              "GPU lenta: no sube la calidad por encima del arranque Bajo");
    }
    {
        // Un salto que dura es la nueva normalidad, no un tiron.
        gfx::FrameBudget b;
        b.setTargetFps(60.0f);
        for (int frame = 0; frame < 120; ++frame) b.update(1.0f / 60.0f, 3.0f, {});
        for (int frame = 0; frame < 120; ++frame) b.update(1.0f / 60.0f, 30.0f, {});
        std::printf("    salto de 3 a 30 ms: media %.2f ms\n", b.smoothedGpuMs());
        check(b.smoothedGpuMs() > 25.0f, "un salto sostenido se acepta (antes se tiraba para siempre)");
    }
    {
        gfx::FrameBudget b;
        b.setTargetFps(60.0f);
        for (int frame = 0; frame < 120; ++frame) b.update(1.0f / 60.0f, frame == 60 ? 250.0f : 10.0f, {});
        std::printf("    10 ms con un tiron de 250 ms: media %.2f ms\n", b.smoothedGpuMs());
        check(b.smoothedGpuMs() < 12.0f, "un tiron suelto no cuenta");
    }
    {
        gfx::FrameBudget b;
        b.update(1.0f / 60.0f, 0.0f, {});
        b.update(1.0f / 60.0f, std::nanf(""), {});
        b.update(1.0f / 60.0f, 20.0f, {});
        check(std::fabs(b.smoothedGpuMs() - 20.0f) < 1e-3f, "sin medida (0, NaN) no cuenta: siembra el primer dato real");
    }
    {
        // Calentamiento: tras sembrar, medio segundo (y 4 muestras) sin tocar nada.
        gfx::FrameBudget b;
        b.setTargetFps(60.0f);
        const std::vector<gfx::GpuTiming> heavy = {{"GI", 20.0f}, {"SSAO", 4.0f}, {"Reflejos", 4.0f}};
        float first_change = -1.0f;
        for (int frame = 0; frame < 120; ++frame) {
            b.update(1.0f / 60.0f, 40.0f, heavy);
            if (first_change < 0.0f && !b.lastAction().empty()) first_change = static_cast<float>(frame + 1) / 60.0f;
        }
        std::printf("    primer cambio a los %.2f s\n", first_change);
        check(first_change >= 0.5f && first_change < 1.5f, "calentamiento: el primer cambio espera medio segundo");
    }
    {
        // A 4 FPS cada cambio se mide con al menos 6 muestras (antes con 1-2,
        // y la mitad aun eran de antes del cambio).
        gfx::FrameBudget b;
        b.setTargetFps(60.0f);
        const std::vector<gfx::GpuTiming> heavy = {
            {"GI", 100.0f}, {"SSAO", 40.0f}, {"Reflejos", 40.0f}, {"Iluminacion", 60.0f}};
        std::vector<int> changes;
        std::string last;
        for (int frame = 0; frame < 60; ++frame) {
            b.update(0.25f, 250.0f, heavy);
            if (b.lastAction() != last) {
                changes.push_back(frame);
                last = b.lastAction();
            }
        }
        bool spaced = changes.size() >= 2;
        for (std::size_t i = 1; i < changes.size(); ++i) spaced = spaced && changes[i] - changes[i - 1] >= 6;
        std::printf("    a 4 FPS: %zu cambios\n", changes.size());
        check(spaced, "a pocos FPS cada cambio se mide con al menos 6 muestras");
    }
}

// Reinicios que pide la escena (setPostProcess en cada frame con la mezcla de
// volumenes): uno entero cada 10 s como mucho; entre medias, solo la palanca
// de lo que se prendio, para que se vea ya.
void testBudgetResets() {
    std::printf("\nPresupuesto: reinicios por la escena\n");
    using gfx::Lever;
    const gfx::PostProcessSettings before{};
    gfx::PostProcessSettings after = before;
    after.lod_pixel_error = before.lod_pixel_error * 0.8f;
    check(gfx::postLeversRaised(before, after) == 0, "bajar el error de LOD un 20 % no reinicia (antes bastaba un 1 %)");
    after.lod_pixel_error = before.lod_pixel_error * 0.5f;
    check(gfx::postLeversRaised(before, after) == (1u << static_cast<unsigned>(Lever::Lod)),
          "bajarlo a la mitad devuelve la palanca de LOD");
    after = before;
    after.depth_of_field = true;
    check(gfx::postLeversRaised(before, after) == (1u << static_cast<unsigned>(Lever::CameraFx)),
          "prender la profundidad de campo devuelve los desenfoques");

    gfx::FrameBudget b;
    b.setTargetFps(60.0f);
    const std::vector<gfx::GpuTiming> heavy = {{"GI", 20.0f}, {"SSAO", 4.0f}, {"Reflejos", 4.0f}};
    for (int frame = 0; frame < 60 * 12; ++frame) b.update(1.0f / 60.0f, 40.0f, heavy);
    check(b.level(Lever::Gi) == 1 && b.level(Lever::Ssao) == 1, "con la GPU desbordada baja la GI y el SSAO");
    b.qualityRaised(1u << static_cast<unsigned>(Lever::Gi));
    check(budgetLevelSum(b) == 0 && b.lastAction() == "Ajustes cambiados: calidad restablecida",
          "el primer aviso de la escena reinicia entero");
    for (int frame = 0; frame < 60 * 3; ++frame) b.update(1.0f / 60.0f, 40.0f, heavy);
    const bool lowered = b.level(Lever::Gi) == 1 && b.level(Lever::Ssao) == 1;
    b.qualityRaised(1u << static_cast<unsigned>(Lever::Gi));
    check(lowered && b.level(Lever::Gi) == 0 && b.level(Lever::Ssao) == 1,
          "otro aviso antes de 10 s: solo vuelve lo que se prendio");
}

// Palancas nuevas (desenfoques de camara despues del escalado, nubes y la
// volumetrica en tres niveles) y los niveles de salida por gama.
void testFrameBudgetLevers() {
    std::printf("\nPresupuesto: desenfoques, nubes, volumetrica y arranque por gama\n");
    using gfx::Lever;
    const float dt = 1.0f / 60.0f;
    {
        // Caso tipo WhatIs: escena pesada con profundidad de campo y motion
        // blur (6 ms a la resolucion de salida: la escala no los baja).
        gfx::FrameBudget b;
        b.setStartLevels(gfx::HardwareTier::High);
        b.setTargetFps(60.0f);
        static constexpr float kCameraFx[] = {1.0f, 0.5f, 0.0f};
        float first_camera_fx = -1.0f;
        float first_gi = -1.0f;
        float reached = -1.0f;
        float gpu = 0.0f;
        float camera_fx_ms = 0.0f;
        for (int frame = 0; frame < 60 * 30; ++frame) {
            const float res = b.renderScale() * b.renderScale();
            const float lod = 1.0f / (1.0f + 0.5f * b.level(Lever::Lod));
            const float shadow = 1.0f / (1.0f + 0.6f * b.level(Lever::ShadowDetail));
            camera_fx_ms = 6.0f * kCameraFx[std::min<int>(b.level(Lever::CameraFx), 2)];
            const std::vector<gfx::GpuTiming> passes = {
                {"Sombras (cascadas)", 12.0f * shadow * (0.6f + 0.4f * lod)},
                {"Geometria + culling", 7.5f * lod * (0.5f + 0.5f * res)},
                {"GI", b.level(Lever::Gi) > 0 ? 0.0f : 3.4f * res},
                {"Reflejos", b.level(Lever::Reflections) > 0 ? 0.0f : 0.9f * res},
                {"SSAO", b.level(Lever::Ssao) > 0 ? 0.0f : 0.3f * res},
                {"Iluminacion", 0.6f * res},
                {"Motion blur + profundidad de campo", camera_fx_ms},
                {"Bloom", 0.5f},
                {"Composicion", 0.3f}};
            gpu = 0.4f;
            for (const gfx::GpuTiming& t : passes) gpu += t.milliseconds;
            b.update(dt, gpu, passes);
            const float t = static_cast<float>(frame + 1) * dt;
            if (first_camera_fx < 0.0f && b.level(Lever::CameraFx) > 0) first_camera_fx = t;
            if (first_gi < 0.0f && b.level(Lever::Gi) > 0) first_gi = t;
            if (reached < 0.0f && b.smoothedGpuMs() <= b.targetMilliseconds()) reached = t;
        }
        std::printf("    tipo WhatIs: GPU %.2f ms, en objetivo a los %.1f s; desenfoques %u (a los %.1f s), GI %u, escala %.2f\n",
                    gpu, reached, b.level(Lever::CameraFx), first_camera_fx, b.level(Lever::Gi), b.renderScale());
        check(first_camera_fx >= 0.0f && (first_gi < 0.0f || first_camera_fx < first_gi),
              "los desenfoques de camara bajan antes que la GI");
        check(reached >= 0.0f && reached < 10.0f && gpu <= b.targetMilliseconds() * 1.02f,
              "con desenfoques llega al objetivo en menos de 10 s");
    }
    {
        // Nubes y volumetrica pesadas (exterior con muchas luces en una GPU floja).
        gfx::FrameBudget b;
        b.setStartLevels(gfx::HardwareTier::High);
        b.setTargetFps(60.0f);
        static constexpr float kClouds[] = {1.0f, 0.5f, 0.2f};
        static constexpr float kVolumetric[] = {1.0f, 0.55f, 0.3f, 0.1f};
        float clouds_ms = 0.0f;
        float volumetric_ms = 0.0f;
        float gpu = 0.0f;
        std::uint8_t max_clouds = 0;
        std::uint8_t max_volumetric = 0;
        for (int frame = 0; frame < 60 * 30; ++frame) {
            const float res = b.renderScale() * b.renderScale();
            clouds_ms = 10.0f * kClouds[std::min<int>(b.level(Lever::Clouds), 2)] * res;
            volumetric_ms = 8.0f * kVolumetric[std::min<int>(b.level(Lever::Volumetric), 3)] * res;
            const std::vector<gfx::GpuTiming> passes = {
                {"Sombras (cascadas)", 2.0f},
                {"Geometria + culling", 2.0f * (0.5f + 0.5f * res)},
                {"Nubes", clouds_ms},
                {"Volumetrica", volumetric_ms},
                {"Rayos de luz", b.level(Lever::Volumetric) > 0 ? 0.0f : 0.5f},
                {"Iluminacion", 1.0f * res},
                {"GI", b.level(Lever::Gi) > 0 ? 0.0f : 2.0f * res}};
            gpu = 0.4f;
            for (const gfx::GpuTiming& t : passes) gpu += t.milliseconds;
            b.update(dt, gpu, passes);
            max_clouds = std::max(max_clouds, b.level(Lever::Clouds));
            max_volumetric = std::max(max_volumetric, b.level(Lever::Volumetric));
        }
        std::printf("    nubes y volumetrica: GPU %.2f ms; nubes %u (%.2f ms), volumetrica %u (%.2f ms), escala %.2f\n", gpu,
                    b.level(Lever::Clouds), clouds_ms, b.level(Lever::Volumetric), volumetric_ms, b.renderScale());
        check(max_clouds > 0 && max_volumetric > 0, "baja las nubes y la volumetrica");
        check(clouds_ms < 6.0f && volumetric_ms < 4.8f && gpu <= b.targetMilliseconds() * 1.02f,
              "y sus pasadas bajan hasta entrar en el presupuesto");
    }
    {
        // Lo que aplica cada nivel.
        gfx::FrameBudget b;
        gfx::PostProcessSettings user{};
        user.depth_of_field = true;
        user.motion_blur = true;
        const gfx::PostProcessSettings full = b.apply(user);
        check(full.dof_samples == 64 && full.motion_blur_samples == 24 && full.cloud_steps == 128 &&
                  full.cloud_shadow_interval == 1 && full.volumetric_steps == 32 && full.volumetric_local_lights,
              "a tope, la calidad de siempre");
        b.setStartLevel(Lever::CameraFx, 1);
        gfx::PostProcessSettings s = b.apply(user);
        check(s.depth_of_field && s.motion_blur && s.dof_samples == 32 && s.motion_blur_samples == 12,
              "desenfoque de camara 1: 32 y 12 muestras");
        b.setStartLevel(Lever::CameraFx, 2);
        s = b.apply(user);
        check(!s.depth_of_field && !s.motion_blur, "desenfoque de camara 2: sin profundidad de campo ni motion blur");
        b.setStartLevel(Lever::Volumetric, 2);
        s = b.apply(user);
        check(s.volumetric_light && s.volumetric_steps == 8 && s.volumetric_local_lights && !s.light_shafts,
              "volumetrica 2: 8 tramos");
        b.setStartLevel(Lever::Volumetric, 3);
        s = b.apply(user);
        check(s.volumetric_light && s.volumetric_steps == 8 && !s.volumetric_local_lights,
              "volumetrica 3: sin luces locales (solo el sol)");
        b.setStartLevel(Lever::Clouds, 1);
        s = b.apply(user);
        check(s.cloud_steps == 64 && s.cloud_shadow_interval == 1, "nubes 1: 64 pasos");
        b.setStartLevel(Lever::Clouds, 2);
        s = b.apply(user);
        check(s.cloud_steps == 32 && s.cloud_shadow_interval == 4, "nubes 2: 32 pasos y su sombra cada 4 frames");
        check(b.maxLevel(Lever::CameraFx) == 2 && b.maxLevel(Lever::Clouds) == 2 && b.maxLevel(Lever::Volumetric) == 3,
              "niveles de las palancas nuevas");
    }
    {
        // Arranque por gama: Bajo empieza sin lo mas caro (SSAO, reflejos,
        // desenfoques, nubes a 64 pasos); Medio, sin desenfoques completos.
        gfx::FrameBudget low;
        low.setStartLevels(gfx::HardwareTier::Low);
        check(low.level(Lever::Lod) == 0 && low.level(Lever::ShadowDetail) == 2 && low.level(Lever::Volumetric) == 1 &&
                  low.level(Lever::ContactShadows) == 1 && low.level(Lever::Lighting) == 1 && low.level(Lever::Ssao) == 1 &&
                  low.level(Lever::Reflections) == 1 && low.level(Lever::Gi) == 0 &&
                  low.level(Lever::RenderScale) == 3 && low.level(Lever::CameraFx) == 2 && low.level(Lever::Clouds) == 1,
              "arranque Bajo: SSAO, reflejos, desenfoques y nubes incluidos");
        gfx::FrameBudget medium;
        medium.setStartLevels(gfx::HardwareTier::Medium);
        check(medium.level(Lever::Lod) == 0 && medium.level(Lever::ShadowDetail) == 1 &&
                  medium.level(Lever::Volumetric) == 1 && medium.level(Lever::CameraFx) == 1 &&
                  budgetLevelSum(medium) == 3,
              "arranque Medio: sombras, volumetrica y desenfoques");
        // F2-8: el LOD y el alcance de las sombras van por gama (no por la
        // palanca: no se cuentan dos veces).
        check(gfx::lodScaleFor(gfx::HardwareTier::Low) == 2.0f && gfx::lodScaleFor(gfx::HardwareTier::Medium) == 1.5f &&
                  gfx::lodScaleFor(gfx::HardwareTier::High) == 1.0f &&
                  gfx::shadowDistanceFor(gfx::HardwareTier::Low) == 60.0f &&
                  gfx::shadowDistanceFor(gfx::HardwareTier::Medium) == 80.0f &&
                  gfx::shadowDistanceFor(gfx::HardwareTier::Ultra) == 100.0f,
              "sesgo de LOD y alcance de sombras por gama");
        gfx::FrameBudget high;
        high.setStartLevels(gfx::HardwareTier::High);
        check(budgetLevelSum(high) == 0, "arranque Alto: a tope");
    }
}

// Resolucion interna: sin doble reduccion (preset que ya escala), con suelo,
// y un paso cada 3 s como mucho.
void testRenderScaleFloor() {
    std::printf("\nResolucion interna: suelo y sin doble reduccion\n");
    using gfx::Lever;
    check(gfx::renderScaleStartLevel(gfx::HardwareTier::Low, 1.0f / 1.5f) == 0 &&
              gfx::renderScaleStartLevel(gfx::HardwareTier::Low, 1.0f) == 3 &&
              gfx::renderScaleStartLevel(gfx::HardwareTier::High, 1.0f) == 0,
          "con un preset que ya escala, la resolucion no empieza bajada");
    check(std::fabs(gfx::renderScaleFloor(1009, 1.0f) - 540.0f / 1009.0f) < 1e-4f &&
              std::fabs(gfx::renderScaleFloor(2160, 1.0f) - 0.5f) < 1e-4f && gfx::renderScaleFloor(400, 1.0f) == 1.0f &&
              gfx::renderScaleFloor(1080, 0.5f) == 1.0f,
          "suelo: max(540 lineas, la mitad de la salida), nunca por debajo de lo que ya pide el preset");
    {
        // Bajo con FSR 1 Calidad (0.67), como Keryan: antes 0.67 x 0.67 = 0.45 (862x453).
        const float preset = 1.0f / 1.5f;
        gfx::FrameBudget b;
        b.setStartLevels(gfx::HardwareTier::Low);
        b.setStartLevel(Lever::RenderScale, gfx::renderScaleStartLevel(gfx::HardwareTier::Low, preset));
        b.setRenderScaleFloor(gfx::renderScaleFloor(1009, preset));
        const float scale = preset * b.renderScale();
        std::printf("    Bajo + preset 0.67: escala %.3f (%ldx%ld de 1920x1009)\n", scale, std::lround(1920.0f * scale),
                    std::lround(1009.0f * scale));
        check(scale >= 0.58f && std::lround(1009.0f * scale) == 673, "Bajo con un preset de 0.67 arranca a 0.58 o mas");
    }
    {
        const float floor = gfx::renderScaleFloor(1009, 1.0f);
        gfx::FrameBudget b;
        b.setStartLevels(gfx::HardwareTier::High);
        b.setTargetFps(60.0f);
        b.setRenderScaleFloor(floor);
        const std::vector<gfx::GpuTiming> passes = {{"Geometria + culling", 19.0f}};
        float last_change = -100.0f;
        float min_gap = 100.0f;
        std::uint8_t level = b.level(Lever::RenderScale);
        // Por encima del objetivo (sin llegar a 1.5 veces) todo el rato.
        for (int frame = 0; frame < 60 * 30; ++frame) {
            b.update(1.0f / 60.0f, 20.0f, passes);
            if (b.level(Lever::RenderScale) != level) {
                const float t = static_cast<float>(frame + 1) / 60.0f;
                min_gap = std::min(min_gap, t - last_change);
                last_change = t;
                level = b.level(Lever::RenderScale);
            }
        }
        std::printf("    por encima: escala %.3f (suelo %.3f), pasos separados %.1f s como poco\n", b.renderScale(),
                    floor, min_gap);
        check(b.renderScale() >= floor - 1e-4f && !b.renderScaleFloorLifted(),
              "por encima del objetivo (sin llegar a 1.5 veces) no baja del suelo");
        check(min_gap >= 2.99f, "un paso de resolucion cada 3 s como mucho");
        // Una GPU que no llega ni de lejos durante mas de 3 s: baja del suelo.
        for (int frame = 0; frame < 60 * 15; ++frame) b.update(1.0f / 60.0f, 55.0f, passes);
        std::printf("    muy por encima: escala %.3f\n", b.renderScale());
        check(b.renderScaleFloorLifted() && b.renderScale() < floor, "muy por encima durante 3 s: baja del suelo");
        // Con margen vuelve a subir y el suelo vuelve a valer.
        for (int frame = 0; frame < 60 * 40; ++frame) b.update(1.0f / 60.0f, 4.0f, passes);
        std::printf("    con margen: escala %.3f\n", b.renderScale());
        check(!b.renderScaleFloorLifted() && b.renderScale() >= floor - 1e-4f,
              "con margen la resolucion sube y el suelo vuelve");
    }
}

// Objetos diminutos: umbral por gama y con histeresis (sin parpadeo).
void testTinyObjects() {
    std::printf("\nObjetos diminutos por gama\n");
    check(gfx::tinyObjectPixelsFor(gfx::HardwareTier::Low) == 1.5f &&
              gfx::tinyObjectPixelsFor(gfx::HardwareTier::Medium) == 1.0f &&
              gfx::tinyObjectPixelsFor(gfx::HardwareTier::High) == 0.75f &&
              gfx::tinyObjectPixelsFor(gfx::HardwareTier::Ultra) == 0.5f,
          "umbral por gama: 1.5 / 1 / 0.75 / 0.5 px");
    const float t = gfx::tinyObjectPixelsFor(gfx::HardwareTier::Low);
    bool tiny = false;
    tiny = gfx::tinyObject(1.6f, t, tiny);
    const bool a = !tiny;
    tiny = gfx::tinyObject(1.4f, t, tiny);
    const bool b = tiny;
    tiny = gfx::tinyObject(1.7f, t, tiny);
    const bool c = tiny;
    tiny = gfx::tinyObject(1.9f, t, tiny);
    const bool d = !tiny;
    check(a && b && c && d, "histeresis: se oculta por debajo de t y vuelve por encima de 1.25 t");
}

// La imagen del detalle de cerca (CloseDetail.h): con la media en el centro de
// cada canal (en los mips pequenos no queda nada, y de lejos no se nota) y sin
// costura al repetirse. Y la fuerza del material, en sus bits.
void testCloseDetail() {
    std::printf("\nDetalle de cerca: la imagen y la fuerza del material\n");
    const std::uint32_t size = asset::kCloseDetailSize;
    const std::vector<std::uint8_t> image = asset::closeDetailImage();
    check(image.size() == static_cast<std::size_t>(size) * size * 4u, "512 x 512 RGBA8");
    if (image.size() != static_cast<std::size_t>(size) * size * 4u) return;
    const auto at = [&](std::uint32_t x, std::uint32_t y, int c) {
        return static_cast<double>(image[(static_cast<std::size_t>(y) * size + x) * 4u + static_cast<std::size_t>(c)]) / 255.0;
    };
    double worst_mean = 0.0;
    double least_spread = 1.0;
    double worst_seam = 0.0;
    for (int c = 0; c < 4; ++c) {
        double sum = 0.0;
        double squares = 0.0;
        double inside = 0.0;
        double seam = 0.0;
        for (std::uint32_t y = 0; y < size; ++y) {
            for (std::uint32_t x = 0; x < size; ++x) {
                const double v = at(x, y, c);
                sum += v;
                squares += (v - 0.5) * (v - 0.5);
                if (x > 0) inside += std::abs(v - at(x - 1, y, c));
            }
            seam += std::abs(at(0, y, c) - at(size - 1, y, c)) + std::abs(at(y, 0, c) - at(y, size - 1, c));
        }
        const double count = static_cast<double>(size) * size;
        worst_mean = std::max(worst_mean, std::abs(sum / count - 0.5));
        least_spread = std::min(least_spread, std::sqrt(squares / count));
        inside /= static_cast<double>(size) * (size - 1);
        seam /= 2.0 * size;
        worst_seam = std::max(worst_seam, seam / inside);
    }
    std::printf("    media a %.4f del centro, desviacion %.3f, costura %.2f veces un paso normal\n", worst_mean, least_spread,
                worst_seam);
    check(worst_mean < 0.004, "la media de cada canal es 0.5");
    check(least_spread > 0.14 && least_spread < 0.18, "una desviacion ocupa un sexto del rango");
    check(worst_seam < 1.25, "sin costura al repetirse");

    asset::MaterialData material;
    const auto bits = [&](float strength) {
        material.close_detail = strength;
        return (gfx::SkinnedModel::reliefFlags(gfx::GpuSkinnedPush::kFlagSpecularMap, material, false, true) &
                gfx::GpuSkinnedPush::kCloseDetailMask) >>
               gfx::GpuSkinnedPush::kCloseDetailShift;
    };
    check(bits(1.0f) == 8u && bits(0.0f) == 0u && bits(5.0f) == 15u && bits(-1.0f) == 0u,
          "la fuerza del material va en octavos: 1 = 8, 0 = 0 y con tope");
    material.close_detail = 1.0f;
    const std::uint32_t tall = gfx::SkinnedModel::reliefFlags(~0u, material, true, false);
    check((tall & gfx::GpuSkinnedPush::kFlagHeightMap) != 0 &&
              ((tall & gfx::GpuSkinnedPush::kCloseDetailMask) >> gfx::GpuSkinnedPush::kCloseDetailShift) == 8u,
          "con mapa de alturas, los dos");
}

// Juego exportado: los ajustes del visor del editor (Graphics.ini del
// proyecto) adaptados al PC del jugador, salvo con la casilla de bloqueo.
void testShippedGraphics() {
    std::printf("\nJuego exportado: ajustes del proyecto adaptados a cada PC\n");
    gfx::GraphicsSettings project{};
    project.adaptive = false;
    project.target_fps = 240.0f;
    project.shadow_resolution = 6144;
    project.texture_max_size = 16384;
    project.texture_filtering = 16;
    project.texture_lod_bias = -1.0f;
    const gfx::GraphicsSettings low = gfx::shippedGraphics(project, gfx::HardwareTier::Low, 60.0f, false);
    std::printf("    Bajo a 60 Hz: adaptativo %d, objetivo %.0f, sombras %d, texturas %d, filtrado %d, sesgo %.1f\n",
                low.adaptive ? 1 : 0, low.target_fps, low.shadow_resolution, low.texture_max_size, low.texture_filtering,
                low.texture_lod_bias);
    check(low.adaptive && low.target_fps == 60.0f && low.shadow_resolution == 1536 && low.texture_max_size == 2048 &&
              low.texture_filtering == 4 && low.texture_lod_bias == 0.0f,
          "{0, 240, 6144, 16384, 16, -1} en Bajo a 60 Hz da {1, 60, 1536, 2048, 4, 0}");
    check(low.texture_detail == 0.0f && project.texture_detail == 1.0f, "en Bajo, sin el detalle de cerca");
    const gfx::GraphicsSettings locked = gfx::shippedGraphics(project, gfx::HardwareTier::Low, 60.0f, true);
    check(locked == project && !locked.adaptive, "con el bloqueo, tal cual (adaptive sigue en 0)");
    const gfx::GraphicsSettings fast = gfx::shippedGraphics(project, gfx::HardwareTier::Ultra, 240.0f, false);
    check(fast.target_fps == 144.0f && fast.shadow_resolution == 4096 && fast.texture_max_size == 8192 &&
              fast.texture_lod_bias == -1.0f,
          "Ultra a 240 Hz: objetivo 144 como mucho; el sesgo negativo se queda");
    gfx::GraphicsSettings automatic{};  // 0 = segun el PC
    automatic.target_fps = 30.0f;
    const gfx::GraphicsSettings keep = gfx::shippedGraphics(automatic, gfx::HardwareTier::Medium, 0.0f, false);
    check(keep.target_fps == 30.0f && keep.shadow_resolution == 0 && keep.texture_max_size == 0 &&
              keep.texture_filtering == 0,
          "lo automatico (0) y un objetivo de 30 se quedan; Hz desconocidos no cambian nada");
    gfx::GraphicsSettings small = project;
    small.shadow_resolution = 1024;
    small.texture_filtering = 1;
    small.target_fps = 200.0f;
    const gfx::GraphicsSettings capped = gfx::shippedGraphics(small, gfx::HardwareTier::Medium, 0.0f, false);
    check(capped.shadow_resolution == 1024 && capped.texture_filtering == 1 && capped.target_fps == 60.0f,
          "lo que ya es menor que la gama se respeta; sin Hz conocidos, 60 como mucho");
    check(gfx::shippedGraphics(automatic, gfx::HardwareTier::High, 24.0f, false).target_fps == 30.0f,
          "nunca por debajo de 30 FPS");
}

// Marcas de la GPU: el compute del principio y los mapas fijos no bajan con
// la resolucion; el mapa del cielo cuenta en la iluminacion ligera.
void testPassMarks() {
    std::printf("\nPresupuesto: marcas de la GPU\n");
    using gfx::Lever;
    const auto first_lowered = [](const std::vector<gfx::GpuTiming>& passes, float gpu) {
        gfx::FrameBudget b;
        b.setStartLevels(gfx::HardwareTier::High);
        b.setTargetFps(60.0f);
        for (int frame = 0; frame < 120 && b.lastAction().empty(); ++frame) b.update(1.0f / 60.0f, gpu, passes);
        for (std::size_t i = 0; i < gfx::kLeverCount; ++i) {
            if (b.level(static_cast<Lever>(i)) > 0) return static_cast<int>(i);
        }
        return -1;
    };
    // 22 ms de compute (terreno, oceano, liquidos) y 8 de iluminacion: bajar
    // la resolucion apenas ahorra (el compute no depende de ella).
    const int compute = first_lowered({{"Preparacion (compute)", 22.0f}, {"Iluminacion", 8.0f}}, 30.0f);
    std::printf("    con compute: primero %s\n", compute >= 0 ? gfx::FrameBudget::leverName(static_cast<Lever>(compute)) : "nada");
    check(compute == static_cast<int>(Lever::Lighting),
          "el compute del principio no cuenta como coste de la resolucion (baja antes la iluminacion ligera)");
    // Sin la marca (todo era de la resolucion) habria bajado la resolucion.
    const int unnamed = first_lowered({{"Algo", 22.0f}, {"Iluminacion", 8.0f}}, 30.0f);
    check(unnamed == static_cast<int>(Lever::RenderScale), "(sin marca, el mismo coste se cobraba a la resolucion)");
    // La oclusion del cielo la quita la iluminacion ligera.
    const int sky = first_lowered({{"Oclusion del cielo", 6.0f}, {"Iluminacion", 2.0f}, {"Geometria + culling", 6.0f}},
                                  22.0f);
    check(sky == static_cast<int>(Lever::Lighting), "el mapa del cielo desde arriba cuenta en la iluminacion ligera");
}

// Render Textures a un ritmo segun la gama, escalonadas por camara.
void testRenderTextureInterval() {
    std::printf("\nRender Textures por gama\n");
    check(gfx::renderTextureIntervalFor(gfx::HardwareTier::Low) == 3 &&
              gfx::renderTextureIntervalFor(gfx::HardwareTier::Medium) == 2 &&
              gfx::renderTextureIntervalFor(gfx::HardwareTier::High) == 1 &&
              gfx::renderTextureIntervalFor(gfx::HardwareTier::Ultra) == 1,
          "cada 3 frames en Bajo, 2 en Medio, todos en Alto y Ultra");
    // Dos portales (como PortalLab) en Bajo: cada uno un frame de cada 3 y
    // nunca los dos en el mismo frame.
    int drawn[2] = {0, 0};
    int both = 0;
    int views = 0;
    for (std::uint64_t frame = 0; frame < 300; ++frame) {
        const bool a = gfx::renderTextureDue(frame, 0, 3);
        const bool b = gfx::renderTextureDue(frame, 1, 3);
        drawn[0] += a ? 1 : 0;
        drawn[1] += b ? 1 : 0;
        both += a && b ? 1 : 0;
        views += 1 + (a ? 1 : 0) + (b ? 1 : 0);
    }
    std::printf("    dos camaras en Bajo: %d y %d de 300 frames, %.2f vistas por frame\n", drawn[0], drawn[1],
                views / 300.0);
    check(drawn[0] == 100 && drawn[1] == 100 && both == 0, "escalonadas: cada una 1 de cada 3 frames, nunca a la vez");
    bool every = true;
    for (std::uint64_t frame = 0; frame < 10; ++frame) every = every && gfx::renderTextureDue(frame, 1, 1);
    check(every, "con intervalo 1 se dibujan todos los frames (como antes)");
}

// VR: la resolucion de cada ojo no se hunde (presupuesto con tope, tope de
// VRAM segun la memoria, sesgo de mips al escalar).
void testVrResolution() {
    std::printf("\nResolucion en VR\n");
    using gfx::Lever;
    const float dt = 1.0f / 90.0f;
    // GPU de gama baja muy por encima de los 90 Hz del casco: sin tope bajaba
    // la resolucion al 50 %; con el tope de VR se queda en 0.87 y baja lo demas.
    gfx::FrameBudget vr;
    vr.setStartLevels(gfx::HardwareTier::Low);  // empezaba en 67 %
    vr.setLevelCap(Lever::RenderScale, 1);
    vr.setTargetFps(90.0f);
    check(vr.renderScale() >= 0.869f, "VR: la gama baja ya no empieza al 67 % por ojo");
    const std::vector<gfx::GpuTiming> heavy = {{"GI", 10.0f}, {"SSAO", 3.0f}, {"Reflejos", 3.0f},
                                               {"Sombras (cascadas)", 8.0f}, {"Geometria + culling", 6.0f}};
    for (int frame = 0; frame < 90 * 20; ++frame) vr.update(dt, 40.0f, heavy);
    std::printf("    escala %.2f, GI %u, SSAO %u, reflejos %u\n", vr.renderScale(), vr.level(Lever::Gi),
                vr.level(Lever::Ssao), vr.level(Lever::Reflections));
    check(vr.renderScale() >= 0.869f && vr.maxLevel(Lever::RenderScale) == 1,
          "VR: el presupuesto no baja la resolucion por debajo de 0.87");
    check(vr.level(Lever::Gi) > 0 && vr.level(Lever::Ssao) > 0, "VR: baja antes los efectos");
    vr.reset();
    check(vr.renderScale() >= 0.869f, "VR: reset respeta el tope");
    vr.setLevelCap(Lever::RenderScale, 255);
    check(vr.maxLevel(Lever::RenderScale) == 5 && vr.level(Lever::RenderScale) == 3,
          "al salir de VR vuelve al tope normal y al punto de partida");

    // Tope por VRAM (ojo de Quest 3, 2528x2704).
    const float cap8 = gfx::vrVramScaleCap(8192, 2528, 2704);
    const float cap4 = gfx::vrVramScaleCap(4096, 2528, 2704);
    std::printf("    tope VRAM: 4 GB %.3f, 8 GB %.3f\n", cap4, cap8);
    check(cap8 > 0.85f && cap8 < 0.9f, "VR: con 8 GB el ojo de Quest 3 va a ~0.87 (antes 0.67)");
    check(cap4 >= 0.67f && cap4 < 0.7f, "VR: con poca VRAM nunca menos que antes (1.5x 1080p)");
    check(gfx::vrVramScaleCap(12288, 2528, 2704) == 1.0f && gfx::vrVramScaleCap(0, 2528, 2704) == 1.0f &&
              gfx::vrVramScaleCap(8192, 1832, 1920) == 1.0f,
          "VR: sin tope con 12 GB, VRAM desconocida o un ojo que ya cabe");
    // Escritorio: ventana maximizada en un monitor de 5760x3240.
    const float desk8 = gfx::desktopVramScaleCap(8192, 5559, 3144);
    check(desk8 > 0.67f && desk8 < 0.71f, "escritorio: con 8 GB, 5559x3144 se dibuja a ~4K (0.69)");
    check(gfx::desktopVramScaleCap(8192, 3840, 2160) == 1.0f && gfx::desktopVramScaleCap(4096, 2560, 1440) == 1.0f &&
              gfx::desktopVramScaleCap(24576, 7680, 4320) == 1.0f && gfx::desktopVramScaleCap(0, 7680, 4320) == 1.0f,
          "escritorio: sin tope a 4K con 8 GB, 1440p con 4 GB, desde 24 GB o con VRAM desconocida");

    // Sesgo de mips al escalar.
    check(gfx::upscaleMipBias(1.0f, gfx::Upscaler::Taa) == 0.0f && gfx::upscaleMipBias(0.5f, gfx::Upscaler::Off) == 0.0f,
          "sin escalar no hay sesgo");
    check(std::fabs(gfx::upscaleMipBias(0.5f, gfx::Upscaler::Taa) + 1.0f) < 1e-4f &&
              std::fabs(gfx::upscaleMipBias(0.5f, gfx::Upscaler::Fsr1) + 0.5f) < 1e-4f &&
              std::fabs(gfx::upscaleMipBias(1.0f / 3.0f, gfx::Upscaler::Dlss) + 1.585f) < 1e-3f &&
              gfx::upscaleMipBias(0.1f, gfx::Upscaler::Dlss) == -2.0f,
          "sesgo log2(interna/salida), la mitad con FSR 1, entero en Ultra rendimiento y como mucho -2");
}

int main() {
    // Las caches de quien lanza las pruebas no cuentan (apagadas con 0, las de
    // los niveles y los meshlets guardados no tendrian nada que mirar).
    for (const char* variable : {"CRAMION_LOD_CACHE", "CRAMION_MESHLET_CACHE"}) {
#if defined(_WIN32)
        _putenv_s(variable, "");
#else
        unsetenv(variable);
#endif
    }
    testFrameBudget();
    testFrameBudgetStartup();
    testBudgetResets();
    testFrameBudgetLevers();
    testRenderScaleFloor();
    testTinyObjects();
    testShippedGraphics();
    testCloseDetail();
    testPassMarks();
    testRenderTextureInterval();
    testVrResolution();
    testLods();
    testBlockLods();
    testRigidLods();
    testLodCache();
    testMeshletCache();
    testTriangleLimit();
    testPrimitives();
    testEditing();
    testApiAndPhysics();
    testMaterials();
    testClusters();
    testImportProgress();
    testBlendShapeStorage();
    testBlendShapeGpu();
    testVertexColors();
    testStaticBatching();
    testFloatingOrigin();
    std::printf("\n%d comprobaciones, %d fallos\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
