// Pruebas de las capas de render, el arma en primera persona (viewmodel) y los
// contornos de juego (RM-capas). Consola, sin GPU: la serializacion (y que las
// escenas de antes cargan igual), el culling por capas, la matriz del
// viewmodel, el empaquetado de los estilos del contorno, la recogida de los
// Outline del mundo y las sombras de las luces locales por capas.
// RM2-capas: las capas del resto de cosas (particulas, VFX, terrenos,
// vegetacion, bloques, agua, sprites, tilemaps y decals), la mascara de las
// sondas, el filtrado de listas por capas, la mascara de la TLAS de las
// sombras por rayos y las opciones nuevas del viewmodel.
// Devuelve 0 si todo va.

#include "CramionCore/ecs/Components.h"
#include "CramionCore/ecs/Outline.h"
#include "CramionCore/ecs/RenderLayers.h"
#include "CramionCore/ecs/SceneSerializer.h"
#include "CramionCore/ecs/World.h"
#include "CramionCore/foliage/Foliage.h"
#include "CramionCore/lighting/ReflectionProbes.h"
#include "CramionCore/physics/Particles.h"
#include "CramionCore/physics/PhysicsComponents.h"
#include "CramionCore/physics/PhysicsSettings.h"
#include "CramionCore/terrain/Terrain.h"
#include "CramionCore/terrain/TerrainGrid.h"
#include "CramionCore/twod/Sprite2D.h"
#include "CramionCore/twod/System2D.h"
#include "CramionCore/twod/Tilemap2D.h"
#include "CramionCore/vfx/VisualEffect.h"
#include "CramionCore/voxel/Voxel.h"
#include "CramionCore/water/Water.h"

#include <CramionFX/scene/Camera.h>
#include <CramionFX/scene/Light.h>
#include <CramionFX/scene/LocalLightShadows.h>
#include <CramionFX/scene/RenderLayers.h>
#include <CramionFX/scene/Scene.h>
#include <CramionFX/vk/ParticleGeometry.h>
#include <CramionFX/vk/SpriteGeometry.h>
#include <CramionFX/vk/TerrainPass.h>
#include <CramionFX/vk/VfxPass.h>
#include <CramionFX/vk/VulkanRenderer.h>
#include <CramionFX/vk/WaterPass.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <type_traits>
#include <vector>

// windows.h (por Vulkan, con VulkanRenderer.h) define near/far.
#undef near
#undef far

using namespace cramion;
using core::Vec3;
using core::Vec4;

namespace {

int failures = 0;
int checks = 0;

void check(bool condition, const char* what) {
    ++checks;
    std::printf("  %s %s\n", condition ? "OK   " : "FALLO", what);
    if (!condition) ++failures;
}

bool near(float a, float b, float eps = 1e-3f) { return std::abs(a - b) < eps; }

// Quita una clave de todos los objetos del JSON (una escena "de antes").
void stripKey(nlohmann::json& j, const std::string& key) {
    if (j.is_object()) {
        j.erase(key);
        for (auto& [k, v] : j.items()) stripKey(v, key);
    } else if (j.is_array()) {
        for (auto& v : j) stripKey(v, key);
    }
}

void testDefaults() {
    std::printf("Valores por defecto (sin cambios)\n");
    ecs::MeshRenderer mr;
    ecs::Camera cam;
    ecs::Light light;
    check(mr.render_layers == 1u, "Mesh Renderer en la capa 0");
    check(cam.culling_mask == 0xFFFFFFFFu, "la camara ve todas las capas");
    check(cam.viewmodel_layers == 0u, "sin viewmodel");
    check(light.shadow_layers == 0xFFFFFFFFu, "la luz da sombra a todas las capas");
    scene::Actor actor;
    scene::Camera view;
    check(actor.layers == scene::kDefaultRenderLayers && view.cullingMask() == scene::kAllRenderLayers,
          "actor y camara del render igual");
    check(!view.viewmodel().active(), "camara del render sin viewmodel");
    check(scene::DirectionalLight{}.shadow_layers == scene::kAllRenderLayers &&
              scene::PointLight{}.shadow_layers == scene::kAllRenderLayers &&
              scene::SpotLight{}.shadow_layers == scene::kAllRenderLayers,
          "luces del render con sombra en todas las capas");
    check(scene::layersVisible(actor.layers, view.cullingMask()), "por defecto todo se ve");
}

void testSerialization() {
    std::printf("Guardar y leer\n");
    ecs::World world;
    ecs::Entity arma = world.create("Arma");
    ecs::MeshRenderer& mr = arma.add<ecs::MeshRenderer>();
    mr.render_layers = physics::layerBit(8) | physics::layerBit(31);
    ecs::Entity camara = world.create("Camara");
    ecs::Camera& cam = camara.add<ecs::Camera>();
    cam.culling_mask = ~physics::layerBit(8);
    cam.viewmodel_layers = physics::layerBit(8);
    cam.viewmodel_fov = 55.0f;
    cam.viewmodel_near = 0.02f;
    cam.viewmodel_depth = 0.05f;
    ecs::Entity sol = world.create("Sol");
    ecs::Light& light = sol.add<ecs::Light>();
    light.type = ecs::LightType::Directional;
    light.shadow_layers = ~physics::layerBit(8);
    ecs::Entity heroe = world.create("Heroe");
    ecs::Outline& outline = heroe.add<ecs::Outline>();
    outline.color = Vec3{0.1f, 0.9f, 0.2f};
    outline.mode = ecs::OutlineMode::Occluded;
    outline.width = 3.5f;
    outline.occluded_fill = 0.4f;
    outline.pulse_speed = 1.5f;
    outline.include_children = false;

    const std::string text = ecs::serializeWorld(world);
    ecs::World copy;
    check(ecs::deserializeWorld(copy, text), "la escena se lee");
    const ecs::MeshRenderer* m2 = copy.findByName("Arma").tryGet<ecs::MeshRenderer>();
    check(m2 != nullptr && m2->render_layers == (physics::layerBit(8) | physics::layerBit(31)),
          "capas del Mesh Renderer (incluida la 31: bit alto)");
    const ecs::Camera* c2 = copy.findByName("Camara").tryGet<ecs::Camera>();
    check(c2 != nullptr && c2->culling_mask == ~physics::layerBit(8) && c2->viewmodel_layers == physics::layerBit(8),
          "culling mask y capas del viewmodel");
    check(c2 != nullptr && near(c2->viewmodel_fov, 55.0f) && near(c2->viewmodel_near, 0.02f) &&
              near(c2->viewmodel_depth, 0.05f),
          "campo de vision, plano cercano y profundidad del viewmodel");
    const ecs::Light* l2 = copy.findByName("Sol").tryGet<ecs::Light>();
    check(l2 != nullptr && l2->shadow_layers == ~physics::layerBit(8), "capas con sombra de la luz");
    const ecs::Outline* o2 = copy.findByName("Heroe").tryGet<ecs::Outline>();
    check(o2 != nullptr && o2->mode == ecs::OutlineMode::Occluded && near(o2->width, 3.5f) &&
              near(o2->occluded_fill, 0.4f) && near(o2->pulse_speed, 1.5f) && !o2->include_children &&
              near(o2->color.y, 0.9f),
          "componente Outline");

    // Una escena de antes (sin los campos nuevos): todo como siempre.
    nlohmann::json old = nlohmann::json::parse(text);
    for (const char* key : {"render_layers", "culling_mask", "viewmodel_layers", "viewmodel_fov", "viewmodel_near",
                            "viewmodel_depth", "shadow_layers"}) {
        stripKey(old, key);
    }
    ecs::World legacy;
    check(ecs::deserializeWorld(legacy, old.dump()), "la escena de antes se lee");
    const ecs::MeshRenderer* m3 = legacy.findByName("Arma").tryGet<ecs::MeshRenderer>();
    const ecs::Camera* c3 = legacy.findByName("Camara").tryGet<ecs::Camera>();
    const ecs::Light* l3 = legacy.findByName("Sol").tryGet<ecs::Light>();
    check(m3 != nullptr && m3->render_layers == 1u, "sin capas: la capa 0");
    check(c3 != nullptr && c3->culling_mask == 0xFFFFFFFFu && c3->viewmodel_layers == 0u,
          "sin culling mask: ve todo, sin viewmodel");
    check(l3 != nullptr && l3->shadow_layers == 0xFFFFFFFFu, "sin capas con sombra: todas");
}

void testCameraAndCulling() {
    std::printf("Culling por capas\n");
    ecs::Camera cam;
    cam.culling_mask = ~physics::layerBit(8);
    cam.viewmodel_layers = physics::layerBit(9);
    cam.viewmodel_fov = 50.0f;
    scene::Camera view;
    ecs::applyCameraLayers(cam, view);
    check(view.cullingMask() == ~physics::layerBit(8), "la culling mask llega a la camara del render");
    check(view.viewmodel().active() && view.viewmodel().layers == physics::layerBit(9) &&
              near(view.viewmodel().fov_y, core::radians(50.0f)),
          "y el viewmodel (en radianes)");
    check(!scene::layersVisible(physics::layerBit(8), view.cullingMask()), "la capa 8 no se ve");
    check(scene::layersVisible(physics::layerBit(8) | 1u, view.cullingMask()), "con otra capa visible, si");
    check(!scene::layersVisible(0u, scene::kAllRenderLayers), "sin capas: no lo ve nadie");
    ecs::Camera bad;
    bad.viewmodel_fov = 500.0f;
    bad.viewmodel_depth = 0.0f;
    bad.viewmodel_layers = 1u;
    ecs::applyCameraLayers(bad, view);
    check(view.viewmodel().fov_y <= core::radians(150.0f) + 1e-4f && view.viewmodel().depth_range >= 0.0005f,
          "valores fuera de rango acotados");

    // Nombres de las capas (las del proyecto, como Physics.layerMask).
    physics::PhysicsSettings settings;
    settings.layer_names[8] = "Arma";
    physics::setProjectPhysicsSettings(settings);
    check(ecs::renderLayerMask({"Default", "Arma", "NoExiste"}) == (physics::layerBit(0) | physics::layerBit(8)),
          "mascara por nombres");
    physics::setProjectPhysicsSettings(physics::PhysicsSettings{});
}

// Proyecta un punto (mundo) con la camara: NDC (x, y) y profundidad [0, 1].
Vec3 project(const scene::Camera& camera, const Vec3& p) {
    const Vec4 clip = camera.projection() * (camera.view() * Vec4{p.x, p.y, p.z, 1.0f});
    return Vec3{clip.x / clip.w, clip.y / clip.w, clip.z / clip.w};
}

void testViewmodel() {
    std::printf("Viewmodel\n");
    scene::Camera camera;
    camera.setPosition(Vec3{3.0f, 2.0f, -1.0f});
    camera.setOrientation(core::normalize(Vec3{0.3f, -0.1f, -1.0f}), Vec3{0.0f, 1.0f, 0.0f});
    camera.setAspectRatio(16.0f / 9.0f);
    camera.setFovY(core::radians(90.0f));
    camera.setClipPlanes(0.1f, 1000.0f);
    check(core::Mat4::identity().m[0][0] == scene::viewmodelMatrix(camera).m[0][0] &&
              scene::viewmodelMatrix(camera).m[3][0] == 0.0f,
          "sin viewmodel: identidad");

    scene::Camera::Viewmodel vm{};
    vm.layers = 1u << 9;
    vm.fov_y = core::radians(60.0f);
    vm.near_plane = 0.02f;
    camera.setViewmodel(vm);
    // El arma dibujada con una camara de 60 grados (el resto igual)...
    scene::Camera reference = camera;
    reference.setFovY(core::radians(60.0f));
    const core::Mat4 m = scene::viewmodelMatrix(camera);
    bool same_screen = true;
    bool in_front = true;
    const Vec3 eye = camera.position();
    for (const Vec3& local : {Vec3{0.2f, -0.15f, -0.4f}, Vec3{-0.05f, -0.1f, -0.03f}, Vec3{0.3f, 0.1f, -0.9f}}) {
        // Un punto delante de la camara (en su espacio de vista -> mundo).
        const core::Mat4 to_world = core::inverse(camera.view());
        const Vec4 w = to_world * Vec4{local.x, local.y, local.z, 1.0f};
        const Vec3 world{w.x, w.y, w.z};
        const Vec4 moved4 = m * Vec4{world.x, world.y, world.z, 1.0f};
        const Vec3 moved{moved4.x, moved4.y, moved4.z};
        const Vec3 a = project(camera, moved);
        const Vec3 b = project(reference, world);
        same_screen = same_screen && near(a.x, b.x, 1e-3f) && near(a.y, b.y, 1e-3f);
        // ...queda mas alla del plano cercano de la camara (no se corta).
        const float distance = -(camera.view() * Vec4{moved.x, moved.y, moved.z, 1.0f}).z;
        in_front = in_front && distance >= camera.nearPlane() - 1e-4f;
        (void)eye;
    }
    check(same_screen, "en pantalla, como con el campo de vision del viewmodel");
    check(in_front, "lo mas cercano (viewmodel_near) queda tras el plano cercano");
    check(near(scene::viewmodelDepthScale(0.1f, 0.02f), 5.0f) && near(scene::viewmodelDepthScale(0.1f, 0.5f), 1.0f),
          "escala de profundidad: solo aleja");
    check(near(scene::viewmodelFovScale(core::radians(90.0f), core::radians(90.0f)), 1.0f),
          "mismo campo de vision: sin escala");
    // Sigue a la camara: misma posicion relativa al moverla (vectores de
    // movimiento ~0 para un arma quieta respecto a la camara).
    const Vec3 local_point{0.2f, -0.15f, -0.4f};
    const auto screen_of = [&](const scene::Camera& c) {
        const Vec4 w = core::inverse(c.view()) * Vec4{local_point.x, local_point.y, local_point.z, 1.0f};
        const Vec4 moved = scene::viewmodelMatrix(c) * w;
        return project(c, Vec3{moved.x, moved.y, moved.z});
    };
    const Vec3 before = screen_of(camera);
    camera.setPosition(Vec3{10.0f, 4.0f, 7.0f});
    camera.setOrientation(core::normalize(Vec3{-1.0f, 0.2f, 0.4f}), Vec3{0.0f, 1.0f, 0.0f});
    const Vec3 after = screen_of(camera);
    check(near(before.x, after.x, 1e-3f) && near(before.y, after.y, 1e-3f) && near(before.z, after.z, 1e-4f),
          "pegado a la camara al moverla y girarla");
    scene::Camera ortho = camera;
    ortho.setOrthographic(true);
    check(scene::viewmodelMatrix(ortho).m[3][0] == 0.0f && scene::viewmodelMatrix(ortho).m[0][0] == 1.0f,
          "ortografica: sin viewmodel");
    check(near(scene::viewmodelDepthRange(vm), 0.02f), "rango de profundidad por defecto 0.02");
}

// Lejos del origen del mundo (hasta 2,9 km con el origen flotante): lo que se
// saca de la camara no puede perder la cuenta.
void testFarFromOrigin() {
    std::printf("Camara lejos del origen\n");
    scene::Camera camera;
    camera.setClipPlanes(0.1f, 12000.0f);
    camera.setPosition(Vec3{2050.0f, 60.0f, -2050.0f});
    camera.setOrientation(core::normalize(Vec3{0.6f, -0.1f, 0.75f}), Vec3{0.0f, 1.0f, 0.0f});
    scene::Camera before = camera;
    before.setPosition(Vec3{2049.97f, 60.0f, -2050.02f});
    const core::Mat4 now = camera.projection() * camera.view();
    // Quieta: la reproyeccion es la identidad; en el cielo, ni una centesima de pixel.
    const auto error = [](const core::Mat4& m, const core::Vec2& from, const core::Vec2& to) {
        const Vec4 p = m * Vec4{from.x, from.y, 1.0f, 1.0f};
        return std::max(std::abs(p.x / p.w - to.x) * 960.0f, std::abs(p.y / p.w - to.y) * 540.0f);
    };
    float worst = 0.0f;
    for (const core::Vec2& p : {core::Vec2{0.0f, 0.0f}, core::Vec2{0.9f, 0.8f}, core::Vec2{-0.9f, 0.7f}, core::Vec2{0.4f, -0.9f}}) {
        worst = std::max(worst, error(core::reprojection(now, now), p, p));
        // Tres centimetros mas alla, el cielo (a 12 km) no se mueve.
        worst = std::max(worst, error(core::reprojection(before.projection() * before.view(), now), p, p));
    }
    check(worst < 0.05f, "el cielo se reproyecta en su sitio");
    // Un punto a 30 m: de la vista al mundo y de vuelta.
    const Vec4 seen = core::inverse(camera.view()) * Vec4{3.0f, -1.0f, -30.0f, 1.0f};
    const Vec4 back = camera.view() * seen;
    check(near(back.x, 3.0f, 2e-3f) && near(back.y, -1.0f, 2e-3f) && near(back.z, -30.0f, 2e-3f), "ida y vuelta a 30 m");
    // Una escala minuscula se invierte (no se confunde con una singular)...
    const core::Mat4 tiny = core::scale(Vec3{0.001f, 0.001f, 0.001f});
    check(near(core::inverse(tiny).m[0][0], 1000.0f, 0.01f), "escala de un milimetro");
    // ...y una singular da la identidad.
    check(core::inverse(core::scale(Vec3{1.0f, 0.0f, 1.0f})).m[0][0] == 1.0f && core::reprojection(now, core::Mat4{}).m[1][1] == 1.0f,
          "sin inversa: la identidad");
}

void testOutlineStyles() {
    std::printf("Estilos de contorno\n");
    scene::OutlineStyle s{};
    s.color = Vec3{1.0f, 0.5f, 0.0f};
    s.alpha = 0.5f;
    s.width = 3.25f;
    s.mode = scene::OutlineMode::Occluded;
    s.occluded_fill = 1.0f;
    const auto p = scene::packOutlineStyle(s);
    check((p[0] & 0xFFu) == 255u && ((p[0] >> 8) & 0xFFu) == 128u && ((p[0] >> 24) & 0xFFu) == 128u,
          "color RGBA8");
    check(near(scene::unpackOutlineWidth(p[1]), 3.25f, 1e-3f), "grosor en 1/16 px");
    check(scene::unpackOutlineMode(p[1]) == scene::OutlineMode::Occluded, "modo");
    check(((p[1] >> 16) & 0xFFu) == 255u, "relleno de lo tapado");
    s.width = 100.0f;
    check(scene::unpackOutlineWidth(scene::packOutlineStyle(s)[1]) <= 16.0f, "grosor acotado");

    scene::GameOutlines outlines;
    scene::OutlineStyle a{};
    scene::OutlineStyle b{};
    b.color = Vec3{0.0f, 1.0f, 0.0f};
    check(outlines.addStyle(a) == 0 && outlines.addStyle(b) == 1 && outlines.addStyle(a) == 0,
          "estilos iguales se comparten");
    for (int i = 0; i < 40; ++i) {
        scene::OutlineStyle c{};
        c.color = Vec3{static_cast<float>(i) / 64.0f, 0.3f, 0.3f};
        outlines.addStyle(c);
    }
    check(outlines.styles.size() == scene::kMaxOutlineStyles, "como mucho 15 estilos");
    const auto packed = outlines.pack();
    check(packed[30] == scene::kMaxOutlineStyles && packed[31] == 2u, "cuantos y radio de busqueda");
    check(sizeof(packed) == 128, "caben en 128 bytes de push constants");

    check(near(scene::outlinePulse(0.0f, 0.0f, 0.2f), 1.0f), "sin pulso: 1");
    check(near(scene::outlinePulse(0.0f, 1.0f, 0.2f), 1.0f) && near(scene::outlinePulse(0.5f, 1.0f, 0.2f), 0.2f),
          "pulso de minimo a 1");
}

void testCollectOutlines() {
    std::printf("Outline en el mundo\n");
    ecs::World world;
    ecs::Entity heroe = world.create("Heroe");
    ecs::Entity casco = world.create("Casco", heroe);
    ecs::Entity enemigo = world.create("Enemigo");
    ecs::Entity apagado = world.create("Apagado");
    ecs::Entity inactivo = world.create("Inactivo");
    ecs::Outline& oh = heroe.add<ecs::Outline>();
    oh.mode = ecs::OutlineMode::Occluded;
    oh.occluded_fill = 0.5f;
    ecs::Outline& oe = enemigo.add<ecs::Outline>();
    oe.color = Vec3{1.0f, 0.0f, 0.0f};
    oe.include_children = false;
    oe.pulse_speed = 2.0f;
    oe.pulse_min = 0.0f;
    apagado.add<ecs::Outline>().enabled = false;
    inactivo.add<ecs::Outline>();
    inactivo.setActive(false);
    // Actores falsos: Heroe = 0, Casco = 1, Enemigo = 2, Apagado = 3, Inactivo = 4.
    const auto actors_of = [&](ecs::Entity e, bool children) {
        std::vector<std::uint32_t> out;
        if (e == heroe) {
            out.push_back(0);
            if (children) out.push_back(1);
        } else if (e == enemigo) {
            out.push_back(2);
        } else if (e == apagado) {
            out.push_back(3);
        } else if (e == inactivo) {
            out.push_back(4);
        }
        (void)casco;
        return out;
    };
    const scene::GameOutlines o = ecs::collectOutlines(world, 0.25f, actors_of);
    check(o.actors.size() == 3, "heroe (con su hijo) y enemigo; ni apagado ni inactivo");
    check(o.styles.size() == 2, "dos estilos");
    bool hero_occluded = false;
    bool enemy_red = false;
    for (const scene::OutlinedActor& a : o.actors) {
        const scene::OutlineStyle& st = o.styles[a.style];
        if (a.actor <= 1) hero_occluded = st.mode == scene::OutlineMode::Occluded && near(st.occluded_fill, 0.5f);
        if (a.actor == 2) enemy_red = near(st.color.x, 1.0f) && near(st.color.y, 0.0f) && near(st.alpha, 0.0f, 1e-3f);
    }
    check(hero_occluded, "heroe: solo tapado, con relleno");
    check(enemy_red, "enemigo: rojo, con el pulso en su minimo a 0.25 s (2 Hz)");
    ecs::World empty;
    check(ecs::collectOutlines(empty, 0.0f, actors_of).empty(), "sin Outline: vacio");
}

void testLocalShadowLayers() {
    std::printf("Sombras de luces locales por capas\n");
    scene::LocalLightShadows shadows;
    scene::LightSet lights;
    scene::SpotLight spot{};
    spot.position = Vec3{0.0f, 5.0f, 0.0f};
    spot.shadow_layers = ~(1u << 8);
    lights.spots.push_back(spot);
    scene::PointLight point{};
    point.position = Vec3{2.0f, 3.0f, 0.0f};
    point.shadow_layers = 1u;
    lights.points.push_back(point);
    scene::Camera camera;
    shadows.update(camera, lights, 1024, 512);
    check(shadows.spots()[0].active && shadows.spots()[0].layers == ~(1u << 8), "el foco lleva sus capas");
    check(shadows.points()[0].active() && shadows.points()[0].layers == 1u, "la puntual tambien");
    shadows.update(camera, lights, 1024, 512);
    check(!shadows.spots()[0].dirty && !shadows.points()[0].dirty, "igual: el mapa sigue en cache");
    lights.spots[0].shadow_layers = scene::kAllRenderLayers;
    lights.points[0].shadow_layers = scene::kAllRenderLayers;
    shadows.update(camera, lights, 1024, 512);
    check(shadows.spots()[0].dirty && shadows.points()[0].dirty, "otras capas: se redibuja");
}

// --- RM2-capas ---------------------------------------------------------------

void registerRm2Components() {
    static bool done = false;  // (una vez: no todas miran si ya estan)
    if (done) return;
    done = true;
    physics::registerPhysicsComponents();
    vfx::registerVfxComponents();
    terrain::registerTerrainComponents();
    terrain::registerTerrainGridComponent();
    foliage::registerFoliageComponents();
    voxel::registerVoxelComponents();
    water::registerWaterComponents();
    twod::register2DComponents();
    lighting::registerReflectionProbeComponent();
}

void testRm2Defaults() {
    std::printf("RM2: valores por defecto (la capa 0, como antes)\n");
    check(physics::ParticleSystem{}.render_layers == 1u && vfx::VisualEffect{}.render_layers == 1u,
          "particulas y VFX en la capa 0");
    check(terrain::Terrain{}.render_layers == 1u && terrain::TerrainGrid{}.render_layers == 1u,
          "terreno y terreno por teselas en la capa 0");
    check(foliage::Foliage{}.render_layers == 1u && voxel::VoxelWorld{}.render_layers == 1u,
          "vegetacion y bloques en la capa 0");
    check(water::WaterBody{}.render_layers == 1u && ecs::Decal{}.render_layers == 1u, "agua y decals en la capa 0");
    check(twod::SpriteRenderer{}.render_layers == 1u && twod::Tilemap{}.render_layers == 1u,
          "sprites y tilemaps en la capa 0");
    check(lighting::ReflectionProbeBox{}.culling_mask == 0xFFFFFFFFu, "la sonda colocada ve todas las capas");
    ecs::Camera cam;
    check(!cam.viewmodel_shadows && !cam.viewmodel_vr && !cam.reflection_mask_custom &&
              cam.reflection_mask == 0xFFFFFFFFu,
          "camara: arma sin sombra ni VR, sonda sin capas propias");
    // Lo que llega al renderizador.
    check(gfx::TerrainDesc{}.render_layers == 1u && gfx::WaterBodyDesc{}.render_layers == 1u &&
              gfx::VfxInstanceDesc{}.layers == 1u && gfx::SpriteQuad{}.layers == 1u &&
              gfx::VulkanRenderer::Decal{}.layers == 1u,
          "terreno, agua, VFX, sprites y decals del render en la capa 0");
    check(gfx::VfxView{}.layer_mask == 0xFFFFFFFFu, "la vista del VFX ve todo por defecto");
    const gfx::ParticleDrawList particles;
    check(particles.alpha_layers.empty() && particles.additive_layers.empty() && particles.distortion_layers.empty(),
          "particulas sin listas de capas (todas en la 0)");
    scene::CameraViewmodel vm;
    check(!vm.casts_shadows && !vm.in_vr, "viewmodel del render sin sombra ni VR");
}

void testRm2Serialization() {
    std::printf("RM2: guardar y leer las capas nuevas\n");
    registerRm2Components();
    const std::uint32_t nueve = physics::layerBit(9);
    ecs::World world;
    world.create("Humo").add<physics::ParticleSystem>().render_layers = nueve;
    world.create("Efecto").add<vfx::VisualEffect>().render_layers = nueve;
    world.create("Suelo").add<terrain::Terrain>().render_layers = nueve;
    world.create("Mundo").add<terrain::TerrainGrid>().render_layers = nueve;
    world.create("Bosque").add<foliage::Foliage>().render_layers = nueve;
    world.create("Bloques").add<voxel::VoxelWorld>().render_layers = nueve;
    world.create("Lago").add<water::WaterBody>().render_layers = nueve;
    world.create("Sprite").add<twod::SpriteRenderer>().render_layers = nueve;
    world.create("Mapa").add<twod::Tilemap>().render_layers = nueve;
    world.create("Charco").add<ecs::Decal>().render_layers = nueve;
    world.create("Sonda").add<lighting::ReflectionProbeBox>().culling_mask = ~nueve;
    ecs::Camera& cam = world.create("Camara").add<ecs::Camera>();
    cam.viewmodel_layers = physics::layerBit(8);
    cam.viewmodel_shadows = true;
    cam.viewmodel_vr = true;
    cam.reflection_mask_custom = true;
    cam.reflection_mask = ~nueve;

    const std::string text = ecs::serializeWorld(world);
    ecs::World copy;
    check(ecs::deserializeWorld(copy, text), "la escena se lee");
    const auto layers_of = [](ecs::World& w, const char* name, auto* tag) -> std::uint32_t {
        using T = std::remove_pointer_t<decltype(tag)>;
        const T* c = w.findByName(name).tryGet<T>();
        return c != nullptr ? c->render_layers : 0u;
    };
    check(layers_of(copy, "Humo", static_cast<physics::ParticleSystem*>(nullptr)) == nueve, "particulas");
    check(layers_of(copy, "Efecto", static_cast<vfx::VisualEffect*>(nullptr)) == nueve, "VFX");
    check(layers_of(copy, "Suelo", static_cast<terrain::Terrain*>(nullptr)) == nueve, "terreno");
    check(layers_of(copy, "Mundo", static_cast<terrain::TerrainGrid*>(nullptr)) == nueve, "terreno por teselas");
    check(layers_of(copy, "Bosque", static_cast<foliage::Foliage*>(nullptr)) == nueve, "vegetacion");
    check(layers_of(copy, "Bloques", static_cast<voxel::VoxelWorld*>(nullptr)) == nueve, "bloques");
    check(layers_of(copy, "Lago", static_cast<water::WaterBody*>(nullptr)) == nueve, "agua");
    check(layers_of(copy, "Sprite", static_cast<twod::SpriteRenderer*>(nullptr)) == nueve, "sprite");
    check(layers_of(copy, "Mapa", static_cast<twod::Tilemap*>(nullptr)) == nueve, "tilemap");
    check(layers_of(copy, "Charco", static_cast<ecs::Decal*>(nullptr)) == nueve, "decal");
    const lighting::ReflectionProbeBox* probe = copy.findByName("Sonda").tryGet<lighting::ReflectionProbeBox>();
    check(probe != nullptr && probe->culling_mask == ~nueve, "culling mask de la sonda colocada");
    const ecs::Camera* c2 = copy.findByName("Camara").tryGet<ecs::Camera>();
    check(c2 != nullptr && c2->viewmodel_shadows && c2->viewmodel_vr && c2->reflection_mask_custom &&
              c2->reflection_mask == ~nueve,
          "sombra y VR del arma y capas de la sonda de la camara");

    // Escena de antes: sin las claves nuevas, todo como siempre.
    nlohmann::json old = nlohmann::json::parse(text);
    for (const char* key : {"render_layers", "culling_mask", "viewmodel_shadows", "viewmodel_vr",
                            "reflection_mask_custom", "reflection_mask"}) {
        stripKey(old, key);
    }
    ecs::World legacy;
    check(ecs::deserializeWorld(legacy, old.dump()), "la escena de antes se lee");
    bool all_default = true;
    for (const char* name : {"Humo", "Efecto", "Suelo", "Mundo", "Bosque", "Bloques", "Lago", "Sprite", "Mapa", "Charco"}) {
        const ecs::Entity e = legacy.findByName(name);
        std::uint32_t got = 0;
        if (const auto* c = e.tryGet<physics::ParticleSystem>()) got = c->render_layers;
        if (const auto* c = e.tryGet<vfx::VisualEffect>()) got = c->render_layers;
        if (const auto* c = e.tryGet<terrain::Terrain>()) got = c->render_layers;
        if (const auto* c = e.tryGet<terrain::TerrainGrid>()) got = c->render_layers;
        if (const auto* c = e.tryGet<foliage::Foliage>()) got = c->render_layers;
        if (const auto* c = e.tryGet<voxel::VoxelWorld>()) got = c->render_layers;
        if (const auto* c = e.tryGet<water::WaterBody>()) got = c->render_layers;
        if (const auto* c = e.tryGet<twod::SpriteRenderer>()) got = c->render_layers;
        if (const auto* c = e.tryGet<twod::Tilemap>()) got = c->render_layers;
        if (const auto* c = e.tryGet<ecs::Decal>()) got = c->render_layers;
        all_default = all_default && got == 1u;
    }
    check(all_default, "sin capas: todo en la capa 0");
    const lighting::ReflectionProbeBox* p3 = legacy.findByName("Sonda").tryGet<lighting::ReflectionProbeBox>();
    check(p3 != nullptr && p3->culling_mask == 0xFFFFFFFFu, "sonda de antes: ve todo");
    const ecs::Camera* c3 = legacy.findByName("Camara").tryGet<ecs::Camera>();
    check(c3 != nullptr && !c3->viewmodel_shadows && !c3->viewmodel_vr && !c3->reflection_mask_custom,
          "camara de antes: sin sombra del arma, sin VR, sonda con su culling mask");
}

void testRm2CameraProbeMask() {
    std::printf("RM2: mascara de la sonda de la camara y opciones del arma\n");
    ecs::Camera cam;
    cam.culling_mask = ~physics::layerBit(8);
    scene::Camera view;
    ecs::applyCameraLayers(cam, view);
    check(view.reflectionMask() == ~physics::layerBit(8) && !view.reflectionMaskCustom(),
          "sin capas propias: la sonda ve lo de la culling mask (como antes)");
    cam.reflection_mask_custom = true;
    cam.reflection_mask = physics::layerBit(0) | physics::layerBit(8);
    ecs::applyCameraLayers(cam, view);
    check(view.reflectionMask() == (physics::layerBit(0) | physics::layerBit(8)) && view.reflectionMaskCustom(),
          "con capas propias: las suyas (aunque la camara no vea la 8)");
    cam.viewmodel_layers = physics::layerBit(9);
    cam.viewmodel_shadows = true;
    cam.viewmodel_vr = true;
    ecs::applyCameraLayers(cam, view);
    check(view.viewmodel().casts_shadows && view.viewmodel().in_vr, "sombra y VR del arma llegan al render");
}

void testRm2FilterByLayers() {
    std::printf("RM2: listas filtradas por capas (particulas)\n");
    const std::vector<int> items = {10, 11, 12, 13};
    std::vector<int> out = {99};
    check(!scene::filterByLayers(items, {}, scene::kAllRenderLayers, out) && out.size() == 1,
          "sin capas y viendo todo: nada que quitar (no copia)");
    check(!scene::filterByLayers(items, {}, 1u, out), "sin capas y viendo la 0: nada que quitar");
    check(scene::filterByLayers(items, {}, 2u, out) && out.empty(), "sin capas y sin ver la 0: todo fuera");
    const std::vector<std::uint32_t> layers = {1u, 4u, 1u | 4u, 8u};
    check(scene::filterByLayers(items, layers, 1u, out) && out == std::vector<int>({10, 12}),
          "viendo la capa 0: las de la 0 (y la que tiene 0 y 2)");
    check(scene::filterByLayers(items, layers, 4u | 8u, out) && out == std::vector<int>({11, 12, 13}),
          "viendo las capas 2 y 3");
    check(!scene::filterByLayers(items, layers, scene::kAllRenderLayers, out), "viendo todas: nada que quitar");
    const std::vector<std::uint32_t> short_layers = {4u};
    check(scene::filterByLayers(items, short_layers, 4u, out) && out == std::vector<int>({10}),
          "lista de capas corta: las que faltan, en la capa 0");
}

void testRm2ParticleLayers() {
    std::printf("RM2: las particulas llevan las capas de su emisor\n");
    registerRm2Components();
    ecs::World world;
    physics::ParticleSystem& humo = world.create("Humo").add<physics::ParticleSystem>();
    humo.blend = physics::ParticleBlend::Alpha;
    humo.burst = 5;
    humo.rate = 0.0f;
    humo.collision = false;
    humo.gravity_modifier = 0.0f;
    physics::ParticleSystem& chispas = world.create("Chispas").add<physics::ParticleSystem>();
    chispas.blend = physics::ParticleBlend::Additive;
    chispas.burst = 3;
    chispas.rate = 0.0f;
    chispas.collision = false;
    physics::ParticleWorld particles;
    particles.update(world, 0.016f, nullptr);
    gfx::ParticleDrawList list = particles.drawList(Vec3{0.0f, 0.0f, 10.0f});
    check(list.alpha.size() == 5 && list.additive.size() == 3, "las dos rafagas");
    check(list.alpha_layers.empty() && list.additive_layers.empty(), "todo en la capa 0: sin listas de capas");
    world.findByName("Humo").get<physics::ParticleSystem>().render_layers = physics::layerBit(9);
    particles.update(world, 0.016f, nullptr);
    list = particles.drawList(Vec3{0.0f, 0.0f, 10.0f});
    bool humo_ok = list.alpha_layers.size() == list.alpha.size();
    for (const std::uint32_t l : list.alpha_layers) humo_ok = humo_ok && l == physics::layerBit(9);
    bool chispas_ok = list.additive_layers.size() == list.additive.size();
    for (const std::uint32_t l : list.additive_layers) chispas_ok = chispas_ok && l == 1u;
    check(humo_ok, "el humo, en la capa 9 (tambien las que ya estaban vivas)");
    check(chispas_ok, "las chispas, en la 0");
    std::vector<gfx::ParticleInstance> visible;
    check(scene::filterByLayers(list.alpha, list.alpha_layers, ~physics::layerBit(9), visible) && visible.empty(),
          "una camara sin la capa 9 no dibuja el humo");
}

// Sombras por rayos: que instancias ve cada rayo (TLAS: impacto si la mascara
// de la instancia y la del rayo comparten algun bit).
void testRm2RayTracingMasks() {
    std::printf("RM2: mascara de la TLAS con las capas con sombra\n");
    constexpr std::uint8_t kScenery = 0x01, kTerrain = 0x02, kFoliage = 0x04, kNoShadow = 0x08, kCharacter = 0x10;
    constexpr std::uint32_t kSunRay = 0x01u | 0x02u | 0x80u;  // rt_shadows.comp
    constexpr std::uint32_t kLocalRay = 0xFFu & ~0x08u;
    constexpr std::uint32_t kLayeredLocalRay = kLocalRay & ~(0x40u | 0x80u);
    const auto hits = [](std::uint8_t instance, std::uint32_t ray) { return (instance & ray) != 0u; };

    scene::RtShadowLayers none;
    check(!none.active(), "sin capas propias: inactivo");
    for (const std::uint8_t base : {kScenery, kTerrain, kFoliage, kNoShadow,
                                    static_cast<std::uint8_t>(kScenery | kCharacter)}) {
        if (scene::rtInstanceMask(base, physics::layerBit(9), none) != base) {
            check(false, "sin capas propias, la mascara de siempre");
            return;
        }
    }
    check(true, "sin capas propias, la mascara de siempre (todas las clases)");

    // Sol sin las capas 9 y 11; las locales con capas propias sin la 10 y la 11.
    // (Algo en las capas 9 y 10 a la vez si hace sombra de las dos: cada luz ve
    // una de sus capas. Fuera de las dos solo queda lo que esta en la 11.)
    scene::RtShadowLayers shadows;
    shadows.sun = ~(physics::layerBit(9) | physics::layerBit(11));
    shadows.addLocal(~(physics::layerBit(10) | physics::layerBit(11)));
    shadows.addLocal(~(physics::layerBit(10) | physics::layerBit(11)));  // repetida: una
    shadows.addLocal(scene::kAllRenderLayers);                          // todas: no cuenta
    check(shadows.active() && shadows.local.size() == 1, "mascaras distintas de las locales");

    const std::uint32_t normal = 1u, out_sun = physics::layerBit(9), out_local = physics::layerBit(10),
                        out_both = physics::layerBit(11);
    check(shadows.castsSun(physics::layerBit(9) | physics::layerBit(10)) &&
              shadows.castsLocal(physics::layerBit(9) | physics::layerBit(10)),
          "en las capas 9 y 10 a la vez: sombra del sol y de las locales");
    struct Case {
        std::uint8_t base;
        std::uint32_t layers;
        bool sun, local, layered_local, general;
        const char* what;
    };
    const Case cases[] = {
        {kScenery, normal, true, true, true, true, "escenario normal: lo ven todos los rayos"},
        {kScenery, out_sun, false, true, true, true, "fuera del sol: el sol no lo ve, las locales si"},
        {kScenery, out_local, true, true, false, true, "fuera de las locales con capas: el sol si"},
        {kScenery, out_both, false, true, false, true, "fuera de las dos: solo las locales sin capas"},
        {static_cast<std::uint8_t>(kScenery | kCharacter), out_sun, false, true, true, true,
         "personaje fuera del sol"},
        {kTerrain, out_local, true, true, false, true, "terreno fuera de las locales con capas"},
        {kFoliage, out_sun, false, true, true, true, "arbol: el sol nunca lo traza"},
        {kFoliage, out_local, false, true, false, true, "arbol fuera de las locales con capas"},
        {kNoShadow, normal, false, false, false, true, "sin sombra: igual que antes"},
    };
    for (const Case& c : cases) {
        const std::uint8_t mask = scene::rtInstanceMask(c.base, c.layers, shadows);
        check(hits(mask, kSunRay) == c.sun && hits(mask, kLocalRay) == c.local &&
                  hits(mask, kLayeredLocalRay) == c.layered_local && hits(mask, 0xFFu) == c.general,
              c.what);
    }
    // Sin la capa propia del rayo del sol (0x80) las instancias de siempre no cambian.
    check(scene::rtInstanceMask(kScenery, normal, shadows) == kScenery, "las de siempre, con su mascara");
}

// Las push constants de rt_shadows.comp con las capas (los mismos bits que lee
// el shader: z bits 0-1 lo que se traza, 2 y 3 los bloques, 4..11 los focos; y
// y w, las puntuales). Van en floats: tienen que quedar enteros exactos.
void testRm2RtShadowPush() {
    std::printf("RM2: push constants de las sombras por rayos con capas\n");
    const scene::RtShadowLayerPush none = scene::rtShadowLayerPush(3u, 0u, 0u, false, false);
    check(none.z == 3u && none.y == 0u && none.w == 0u, "sin capas propias: como antes (z = lo que se traza)");
    const scene::RtShadowLayerPush p =
        scene::rtShadowLayerPush(1u, (1u << 0) | (1u << 17) | (1u << 31), (1u << 0) | (1u << 7), true, true);
    check((p.z & 3u) == 1u && (p.z & 4u) != 0u && (p.z & 8u) != 0u, "lo que se traza y los bloques");
    check(((p.z >> 4u) & 0xFFu) == 0x81u, "focos 0 y 7 con capas propias");
    const std::uint32_t points = p.y | (p.w << 16u);
    check(points == ((1u << 0) | (1u << 17) | (1u << 31)), "puntuales 0, 17 y 31 (16 + 16 bits)");
    const scene::RtShadowLayerPush full = scene::rtShadowLayerPush(3u, 0xFFFFFFFFu, 0xFFu, true, true);
    bool exact = true;
    for (const std::uint32_t v : {full.y, full.z, full.w}) {
        exact = exact && static_cast<std::uint32_t>(static_cast<float>(v) + 0.5f) == v;
    }
    check(exact && full.z < (1u << 24) && full.y <= 0xFFFFu && full.w <= 0xFFFFu, "enteros exactos en un float");
    check(scene::rtShadowLayerPush(7u, 0u, 0u, false, false).z == 3u, "solo los bits de lo que se traza");
}

// La firma de la luz de la sonda de la camara: quitar o poner cualquier capa
// tiene que contar como cambio con la tolerancia relativa de signatureChanged
// (VulkanRenderer.cpp: |a - b| > 0.03 * max(1, |b|)).
void testRm2ProbeLayerSignature() {
    std::printf("RM2: la sonda se recaptura al cambiar sus capas\n");
    const auto changed = [](const std::vector<float>& a, const std::vector<float>& b) {
        if (a.size() != b.size()) return true;
        for (std::size_t i = 0; i < a.size(); ++i) {
            if (std::abs(a[i] - b[i]) > 0.03f * std::max(1.0f, std::abs(b[i]))) return true;
        }
        return false;
    };
    const auto signature = [](std::uint32_t mask) {
        std::vector<float> s;
        scene::appendLayerSignature(s, mask);
        return s;
    };
    check(signature(0u).size() == 8 && !changed(signature(0xFFFFFFFFu), signature(0xFFFFFFFFu)),
          "ocho valores; la misma mascara no cambia");
    bool every_layer = true;
    for (const std::uint32_t mask : {0u, 1u, 0xFFFFu, 0xFFFFFFFFu, 0x80000001u, 0x5A5A5A5Au}) {
        for (std::uint32_t bit = 0; bit < 32u; ++bit) {
            every_layer = every_layer && changed(signature(mask ^ (1u << bit)), signature(mask));
        }
    }
    check(every_layer, "cualquier capa que entre o salga cuenta como cambio");
}

// Las luces de una Data Layer oculta en la Escena del editor no iluminan
// (RenderSync::syncLightsAndEnvironment usa ecs::hiddenInEditor).
void testRm2HiddenInEditor() {
    std::printf("RM2: lo oculto en la Escena del editor\n");
    ecs::World world;
    ecs::Entity lamp = world.create("Farol");
    lamp.add<ecs::Light>();
    check(!ecs::hiddenInEditor(lamp), "por defecto se ve (e ilumina)");
    lamp.get<ecs::EntityInfo>().editor_hidden = true;
    check(ecs::hiddenInEditor(lamp), "en una Data Layer oculta: no ilumina");
    check(!ecs::hiddenInEditor(ecs::Entity{}), "entidad vacia: no esta oculta");
}

}  // namespace

int main() {
    testDefaults();
    testSerialization();
    testCameraAndCulling();
    testViewmodel();
    testFarFromOrigin();
    testOutlineStyles();
    testCollectOutlines();
    testLocalShadowLayers();
    testRm2Defaults();
    testRm2Serialization();
    testRm2CameraProbeMask();
    testRm2FilterByLayers();
    testRm2ParticleLayers();
    testRm2RayTracingMasks();
    testRm2RtShadowPush();
    testRm2ProbeLayerSignature();
    testRm2HiddenInEditor();
    std::printf("\n%d comprobaciones, %d fallos\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
