// Pruebas del ECS de CramionCore (consola): jerarquia, transformaciones,
// duplicar, reflexion y serializacion de ida y vuelta. Devuelve 0 si todo va.

#include "CramionCore/ecs/ComponentPresets.h"
#include "CramionCore/ecs/Components.h"
#include "CramionCore/ecs/MathUtil.h"
#include "CramionCore/ecs/ModelInstantiation.h"
#include "CramionCore/ecs/SceneSerializer.h"
#include "CramionCore/ecs/World.h"
#include "CramionFX/core/SharedVector.h"
#include "CramionFX/scene/Atmosphere.h"
#include "CramionFX/scene/FoliageShadow.h"
#include "CramionFX/vk/AutoExposureMath.h"

#include <array>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using namespace cramion;
using namespace cramion::ecs;

namespace {

int failures = 0;
int checks = 0;

void check(bool condition, const char* what) {
    ++checks;
    if (!condition) {
        ++failures;
        std::printf("  FALLO: %s\n", what);
    }
}

bool approx(float a, float b, float eps = 1e-3f) {
    return std::abs(a - b) <= eps;
}

bool approx(const core::Vec3& a, const core::Vec3& b, float eps = 1e-3f) {
    return approx(a.x, b.x, eps) && approx(a.y, b.y, eps) && approx(a.z, b.z, eps);
}

void testHierarchy() {
    std::printf("Jerarquia y transformaciones\n");
    World world;
    Entity root = world.create("Raiz");
    Entity a = world.create("A", root);
    Entity b = world.create("B", root);
    Entity c = world.create("C", a);
    check(world.roots().size() == 1, "una raiz");
    check(root.childCount() == 2 && root.child(0) == a && root.child(1) == b, "hijos en orden");
    check(c.parent() == a && a.parent() == root, "padres");

    root.setLocalPosition({10.0f, 0.0f, 0.0f});
    a.setLocalPosition({0.0f, 5.0f, 0.0f});
    c.setLocalPosition({0.0f, 0.0f, 1.0f});
    check(approx(c.worldPosition(), {10.0f, 5.0f, 1.0f}), "posicion en el mundo compuesta");

    // La cache se invalida al mover un padre.
    root.setLocalPosition({0.0f, 0.0f, 0.0f});
    check(approx(c.worldPosition(), {0.0f, 5.0f, 1.0f}), "cache invalidada al mover el padre");

    // Rotacion: 90 grados en Y lleva +X a -Z.
    root.setLocalEulerDegrees({0.0f, 90.0f, 0.0f});
    b.setLocalPosition({1.0f, 0.0f, 0.0f});
    check(approx(b.worldPosition(), {0.0f, 0.0f, -1.0f}), "rotacion del padre aplicada");
    check(approx(root.localEulerDegrees(), {0.0f, 90.0f, 0.0f}), "euler guardados");

    // Euler <-> cuaternion ida y vuelta (orden YXZ).
    const core::Vec3 euler{30.0f, -45.0f, 60.0f};
    check(approx(quatToEulerDegrees(quatFromEulerDegrees(euler)), euler, 1e-2f), "euler ida y vuelta");

    // Reparentar conservando la posicion en el mundo.
    const core::Vec3 before = c.worldPosition();
    check(c.setParent(b, /*keep_world=*/true), "reparentar");
    check(c.parent() == b && a.childCount() == 0 && b.childCount() == 1, "hijos tras reparentar");
    check(approx(c.worldPosition(), before, 1e-3f), "posicion conservada al reparentar");

    // Ciclo prohibido.
    check(!root.setParent(c), "no se puede emparentar con un descendiente");

    // Orden de hermanos.
    Entity d = world.create("D", root);
    d.setSiblingIndex(0);
    check(root.child(0) == d && d.siblingIndex() == 0, "reordenar hermanos");

    // setWorldMatrix (gizmos).
    core::Mat4 target = core::translate(core::Vec3{3.0f, 4.0f, 5.0f});
    c.setWorldMatrix(target);
    check(approx(c.worldPosition(), {3.0f, 4.0f, 5.0f}), "setWorldMatrix");

    // Activo en la jerarquia.
    a.setActive(false);
    Entity e = world.create("E", a);
    check(!e.activeInHierarchy() && e.activeSelf(), "activo heredado");

    // Destruir es recursivo y limpia el mapa de UUID.
    const Uuid id_e = e.uuid();
    world.destroy(a);
    check(!e.valid() && !world.find(id_e).valid(), "destruccion recursiva");
    check(root.childCount() == 2, "hijos tras destruir");
}

void testDuplicateAndReflection() {
    std::printf("Duplicar y reflexion\n");
    World world;
    Entity lamp = world.create("Farola");
    Light& light = lamp.add<Light>();
    light.type = LightType::Spot;
    light.intensity = 42.0f;
    Entity bulb = world.create("Bombilla", lamp);
    bulb.setLocalPosition({0.0f, 3.0f, 0.0f});

    Entity copy = world.duplicate(lamp);
    check(copy.valid() && copy.uuid() != lamp.uuid(), "copia con uuid nuevo");
    check(copy.has<Light>() && copy.get<Light>().intensity == 42.0f, "componentes copiados");
    check(copy.childCount() == 1 && copy.child(0).uuid() != bulb.uuid(), "hijos copiados");
    check(approx(copy.child(0).worldPosition(), {0.0f, 3.0f, 0.0f}), "transform del hijo copiado");
    check(world.roots().size() == 2 && world.roots()[1] == copy.handle(), "copia junto al original");

    const ComponentType* type = ComponentRegistry::instance().find("Light");
    check(type != nullptr && type->has(world, lamp.handle()), "registro por nombre");
    int count = 0;
    for (const ComponentType& t : ComponentRegistry::instance().types()) {
        count += t.addable ? 1 : 0;
    }
    check(count >= 7, "componentes en Add Component");
}

void testSerialization() {
    std::printf("Serializacion de escenas\n");
    World world;
    world.setSceneName("Prueba");
    populateDefaultScene(world);
    Entity car = world.create("Coche");
    car.setLocalPosition({1.0f, 2.0f, 3.0f});
    car.setLocalEulerDegrees({0.0f, 45.0f, 0.0f});
    MeshRenderer& mr = car.add<MeshRenderer>();
    mr.model = assets::AssetRef{assets::builtin::kCube, assets::AssetType::Model};
    Entity wheel = createPrimitive(world, assets::builtin::kSphere, "Rueda", car);
    wheel.setLocalPosition({0.5f, 0.0f, 0.0f});
    Entity post_entity = world.findByName("Entorno");
    PostProcessing& post = post_entity.get<PostProcessing>();
    post.settings.tonemapper = gfx::Tonemapper::Aces;
    post.settings.vignette_intensity = 0.77f;

    const std::string text = serializeWorld(world);
    World loaded;
    std::string error;
    check(deserializeWorld(loaded, text, &error), "leer la escena");
    check(loaded.sceneName() == "Prueba" && loaded.sceneUuid() == world.sceneUuid(), "cabecera");
    check(loaded.entityCount() == world.entityCount(), "mismo numero de entidades");

    Entity car2 = loaded.find(car.uuid());
    check(car2.valid() && car2.name() == "Coche", "entidad por uuid");
    check(approx(car2.worldPosition(), {1.0f, 2.0f, 3.0f}), "posicion");
    check(approx(car2.localEulerDegrees(), {0.0f, 45.0f, 0.0f}), "rotacion");
    check(car2.has<MeshRenderer>() && car2.get<MeshRenderer>().model.uuid == assets::builtin::kCube,
          "referencia a asset");
    Entity wheel2 = loaded.find(wheel.uuid());
    check(wheel2.valid() && wheel2.parent() == car2, "jerarquia");
    check(approx(wheel2.worldPosition(), wheel.worldPosition(), 1e-3f), "transform del hijo");
    Entity post2 = loaded.find(post_entity.uuid());
    check(post2.valid() && post2.get<PostProcessing>().settings.tonemapper == gfx::Tonemapper::Aces &&
              approx(post2.get<PostProcessing>().settings.vignette_intensity, 0.77f),
          "post-procesado");
    check(serializeWorld(loaded) == text, "ida y vuelta identica");

    // Copiar y pegar (UUIDs nuevos).
    const std::string clip = serializeEntity(world, car);
    Entity pasted = pasteEntities(world, clip);
    check(pasted.valid() && pasted.uuid() != car.uuid() && pasted.childCount() == 1, "pegar");

    // Campos desconocidos y que faltan.
    const std::string odd = R"({"format":"CramionScene","version":1,"name":"X","entities":[
        {"uuid":"12345678-1234-4234-8234-123456789abc","name":"Raro","parent":null,
         "components":{"Transform":{"position":[1,2,3],"campo_nuevo":5},"NoExiste":{}}}]})";
    World odd_world;
    check(deserializeWorld(odd_world, odd), "escena con campos raros");
    Entity raro = odd_world.findByName("Raro");
    {
        // firstWithTag: la primera en el orden de la jerarquia, activa o no.
        World tags;
        const Entity loose = tags.create("Suelta");
        const Entity root = tags.create("Raiz");
        Entity late = tags.create("Tarde");
        late.setTag("Boss");
        Entity child = tags.create("Hijo", root);
        child.setTag("Boss");
        child.setActive(false);
        check(tags.firstWithTag("Boss") == child, "firstWithTag: el hijo de la raiz anterior, aunque este apagado");
        check(tags.findWithTag("Boss") == late, "findWithTag: la primera activa");
        check(tags.firstWithTag("Untagged") == loose && !tags.firstWithTag("Nada").valid() && !tags.firstWithTag("").valid(),
              "firstWithTag: sin etiqueta, desconocida y vacia");
    }
    check(raro.valid() && approx(raro.worldPosition(), {1.0f, 2.0f, 3.0f}), "campos parciales");
}

// Color del cielo (Sky): las escenas de antes (sin los campos) quedan en el
// cielo fisico; los campos nuevos van y vuelven por JSON (escena y MCP).
void testSkyColors() {
    std::printf("Color del cielo\n");
    World world;
    Entity env = world.create("Entorno");
    // Un Sky de antes: solo los campos viejos.
    check(componentFromJson(world, env, "Sky", R"({"use_hdr":false,"clouds":true,"time_of_day":18.0})"),
          "Sky viejo se lee");
    const Sky& old_sky = env.get<Sky>();
    check(old_sky.color_mode == SkyColorMode::Physical && old_sky.color_blend == 1.0f &&
              approx(old_sky.sun_tint, {1.0f, 1.0f, 1.0f}) && !old_sky.time_colors,
          "Sky viejo: cielo fisico y sol sin tinte");

    std::string error;
    check(componentFromJson(world, env, "Sky",
                            R"({"color_mode":"Degradado","zenith_color":[0.1,0.2,0.9],"horizon_color":[1,0.5,0.2],
                                "ground_color":[0.2,0.2,0.2],"gradient_curve":2.0,"sky_intensity":1.5,
                                "sun_tint":[1,0.8,0.6],"time_colors":true,"night_zenith_color":[0,0,0.05],
                                "gradient":[{"elevation":-10,"color":[0.3,0.3,0.3]},{"elevation":45,"color":[0,0,1]}]})",
                            &error),
          "set_component con los campos nuevos");
    const Sky& sky = env.get<Sky>();
    check(sky.color_mode == SkyColorMode::Gradient && approx(sky.zenith_color, {0.1f, 0.2f, 0.9f}) &&
              approx(sky.horizon_color, {1.0f, 0.5f, 0.2f}) && approx(sky.gradient_curve, 2.0f) &&
              approx(sky.sky_intensity, 1.5f) && approx(sky.sun_tint, {1.0f, 0.8f, 0.6f}) && sky.time_colors &&
              approx(sky.night_zenith_color, {0.0f, 0.0f, 0.05f}),
          "campos del degradado");
    check(sky.gradient.size() == 2 && approx(sky.gradient[1].elevation, 45.0f) &&
              approx(sky.gradient[1].color, {0.0f, 0.0f, 1.0f}),
          "paradas del degradado");
    check(componentFromJson(world, env, "Sky", R"({"color_mode":2})") &&
              env.get<Sky>().color_mode == SkyColorMode::GradientStops,
          "modo por indice");

    const std::string text = serializeWorld(world);
    World loaded;
    check(deserializeWorld(loaded, text), "escena con el cielo de colores");
    Entity env2 = loaded.find(env.uuid());
    check(env2.valid() && env2.has<Sky>() && env2.get<Sky>().color_mode == SkyColorMode::GradientStops &&
              approx(env2.get<Sky>().zenith_color, {0.1f, 0.2f, 0.9f}) && env2.get<Sky>().gradient.size() == 2,
          "ida y vuelta del cielo de colores");
}

// Capa de nubes (Sky): una escena de antes se lee igual; la base y el grosor
// llegan a 12000 m y van y vuelven con las claves de siempre. La cima es solo
// una ayuda del Inspector: no se guarda.
void testCloudLayer() {
    std::printf("Altura de las nubes\n");
    World world;
    Entity env = world.create("Entorno");
    check(componentFromJson(world, env, "Sky",
                            R"({"clouds":true,"cloud_coverage":0.42,"cloud_height":2200,"cloud_thickness":2400})") &&
              approx(env.get<Sky>().cloud_height, 2200.0f) && approx(env.get<Sky>().cloud_thickness, 2400.0f) &&
              approx(env.get<Sky>().cloud_coverage, 0.42f),
          "Sky viejo: la misma capa de nubes");
    check(componentFromJson(world, env, "Sky", R"({"cloud_height":9500,"cloud_thickness":11000})") &&
              approx(env.get<Sky>().cloud_height, 9500.0f) && approx(env.get<Sky>().cloud_thickness, 11000.0f),
          "nubes a 9500 m con 11000 de grosor");
    const std::string text = serializeWorld(world);
    check(text.find("cloud_top") == std::string::npos, "la cima no se guarda");
    World loaded;
    check(deserializeWorld(loaded, text), "escena con las nubes altas");
    Entity env2 = loaded.find(env.uuid());
    check(env2.valid() && env2.has<Sky>() && approx(env2.get<Sky>().cloud_height, 9500.0f) &&
              approx(env2.get<Sky>().cloud_thickness, 11000.0f),
          "ida y vuelta de la altura de las nubes");
    check(componentFromJson(world, env, "Sky", R"({"cloud_height":0})") && approx(env.get<Sky>().cloud_height, 0.0f),
          "nubes desde el nivel del suelo");
}

void testModelInstantiation() {
    std::printf("Instanciar modelos\n");
    World world;
    assets::ModelAsset model;
    model.uuid = Uuid::generate();
    model.name = "Coche";
    model.nodes.push_back(assets::ModelNode{"root", -1, core::Mat4::identity(), -1});
    model.nodes.push_back(assets::ModelNode{"Carroceria", 0, core::translate(core::Vec3{0.0f, 1.0f, 0.0f}), 0});
    model.nodes.push_back(assets::ModelNode{"Rueda", 1, core::translate(core::Vec3{1.0f, -0.5f, 0.0f}), 1});
    model.parts.resize(2);
    Entity root = instantiateModel(world, model);
    check(root.name() == "Coche" && root.childCount() == 1, "raiz del modelo");
    Entity body = root.child(0);
    check(body.has<MeshRenderer>() && body.get<MeshRenderer>().part == 0, "pieza 0");
    Entity wheel = body.child(0);
    check(wheel.valid() && wheel.get<MeshRenderer>().part == 1, "pieza 1");
    check(approx(wheel.worldPosition(), {1.0f, 0.5f, 0.0f}), "transforms de los nodos");
}

void testPostVolumes() {
    std::printf("Volumenes de post-proceso\n");
    World world;
    Entity global = world.create("Global");
    PostProcessing& g = global.add<PostProcessing>();
    g.settings.saturation = 1.0f;
    g.settings.vignette_intensity = 0.2f;

    Entity box = world.create("Caja");
    box.setWorldPosition(core::Vec3{10.0f, 0.0f, 0.0f});
    box.setLocalScale(core::Vec3{2.0f, 2.0f, 2.0f});  // caja de 4 x 4 x 4 m
    PostProcessing& b = box.add<PostProcessing>();
    b.shape = PostVolumeShape::Box;
    b.size = core::Vec3{2.0f, 2.0f, 2.0f};
    b.blend_distance = 2.0f;
    b.priority = 1;
    b.overrides = kPostColor;
    b.settings.saturation = 0.0f;
    b.settings.vignette_intensity = 1.0f;  // no la sobrescribe

    const core::Mat4& m = box.worldMatrix();
    check(std::abs(b.influence(m, core::Vec3{10.0f, 0.0f, 0.0f}) - 1.0f) < 1e-4f, "dentro de la caja: 1");
    check(std::abs(b.influence(m, core::Vec3{11.9f, 0.0f, 0.0f}) - 1.0f) < 1e-4f, "caja escalada: el borde a 2 m");
    const float half = b.influence(m, core::Vec3{13.0f, 0.0f, 0.0f});
    check(half > 0.4f && half < 0.6f, "a mitad de la mezcla: ~0.5");
    check(b.influence(m, core::Vec3{14.5f, 0.0f, 0.0f}) == 0.0f, "fuera de la mezcla: 0");

    Entity sphere = world.create("Esfera");
    PostProcessing& sp = sphere.add<PostProcessing>();
    sp.shape = PostVolumeShape::Sphere;
    sp.radius = 3.0f;
    sp.blend_distance = 0.0f;
    check(sp.influence(sphere.worldMatrix(), core::Vec3{0.0f, 2.9f, 0.0f}) == 1.0f &&
              sp.influence(sphere.worldMatrix(), core::Vec3{0.0f, 3.1f, 0.0f}) == 0.0f,
          "esfera sin mezcla: de golpe");

    // Mezcla: el global lo pone todo; la caja solo el color.
    gfx::PostProcessSettings out{};
    blendPostProcess(out, g.settings, 1.0f, kPostAll);
    blendPostProcess(out, b.settings, 0.5f, b.overrides);
    check(std::abs(out.saturation - 0.5f) < 1e-4f, "saturacion a medias entre global y caja");
    check(std::abs(out.vignette_intensity - 0.2f) < 1e-4f, "lo no sobrescrito sale del global");

    // Se guarda y se lee con la escena.
    const std::string text = serializeWorld(world);
    World loaded;
    check(deserializeWorld(loaded, text), "escena con volumenes");
    const Entity again = loaded.findByName("Caja");
    const PostProcessing* read = again.valid() ? again.tryGet<PostProcessing>() : nullptr;
    check(read != nullptr && read->shape == PostVolumeShape::Box && read->overrides == kPostColor &&
              std::abs(read->blend_distance - 2.0f) < 1e-4f,
          "forma, mezcla y sobrescrituras guardadas");
    const Entity old = loaded.findByName("Global");
    check(old.valid() && old.get<PostProcessing>().isGlobal(), "el global sigue global");
}

// La niebla con volumen: sus ajustes y los del volumen de niebla se guardan,
// se leen y se mezclan; una escena de antes, sin ellos, se queda con los de
// siempre (base a 0 y blanca).
void testFogSettings() {
    std::printf("Niebla: ajustes, mezcla y guardado\n");
    World world;
    Entity global = world.create("Global");
    PostProcessing& g = global.add<PostProcessing>();
    g.settings.fog_density = 0.01f;
    g.settings.fog_base_height = -158.0f;
    g.settings.fog_banks = 0.8f;
    g.settings.fog_bank_size = 120.0f;
    g.settings.fog_wind = core::Vec3{3.0f, 0.1f, -2.0f};
    g.settings.fog_color = core::Vec3{0.9f, 0.8f, 0.7f};
    g.settings.fog_anisotropy = 0.6f;
    g.settings.fog_sky = 0.2f;
    g.settings.fog_volume_distance = 300.0f;

    const std::string text = serializeWorld(world);
    World loaded;
    check(deserializeWorld(loaded, text), "escena con niebla");
    const Entity again = loaded.findByName("Global");
    const PostProcessing* read = again.valid() ? again.tryGet<PostProcessing>() : nullptr;
    check(read != nullptr && approx(read->settings.fog_base_height, -158.0f) && approx(read->settings.fog_banks, 0.8f) &&
              approx(read->settings.fog_bank_size, 120.0f) &&
              approx(read->settings.fog_wind, core::Vec3{3.0f, 0.1f, -2.0f}) &&
              approx(read->settings.fog_color, core::Vec3{0.9f, 0.8f, 0.7f}) &&
              approx(read->settings.fog_anisotropy, 0.6f) && approx(read->settings.fog_sky, 0.2f) &&
              approx(read->settings.fog_volume_distance, 300.0f),
          "los ajustes de la niebla se guardan");

    // Una escena guardada antes de estos ajustes: su niebla, tal cual, y lo que
    // no lleva, de fabrica (la base a 0, blanca y bancos suaves).
    const char* old_scene = R"({"format":"CramionScene","version":2,"entities":[{"uuid":"00000000-0000-0000-0000-0000000000a1",
        "name":"Viejo","components":{"PostProcessing":{"fog_density":0.0045,"fog_height_falloff":0.018}}}]})";
    World before;
    check(deserializeWorld(before, old_scene), "escena de antes");
    const Entity old_entity = before.findByName("Viejo");
    const PostProcessing* old_post = old_entity.valid() ? old_entity.tryGet<PostProcessing>() : nullptr;
    const gfx::PostProcessSettings defaults{};
    check(old_post != nullptr && approx(old_post->settings.fog_density, 0.0045f) &&
              approx(old_post->settings.fog_height_falloff, 0.018f) &&
              approx(old_post->settings.fog_banks, defaults.fog_banks) && old_post->settings.fog_base_height == 0.0f &&
              approx(old_post->settings.volumetric_density, defaults.volumetric_density),
          "una escena guardada conserva su niebla");
    check(approx(defaults.fog_density, 0.0018f) && approx(defaults.fog_height_falloff, 0.08f) &&
              defaults.fog_base_height == 0.0f && defaults.fog_color.x == 1.0f && defaults.fog_color.y == 1.0f &&
              defaults.fog_color.z == 1.0f,
          "de fabrica, la densidad y la caida de siempre, con la base a 0 y blanca");
    // Una escena nueva: niebla baja y en bancos.
    World fresh;
    populateDefaultScene(fresh);
    const Entity surroundings = fresh.findByName("Entorno");
    const PostProcessing* fog = surroundings.valid() ? surroundings.tryGet<PostProcessing>() : nullptr;
    check(fog != nullptr && fog->settings.fog_density > defaults.fog_density && fog->settings.fog_banks > defaults.fog_banks,
          "una escena nueva lleva la niebla baja en bancos");

    // Mezcla entre volumenes de post-proceso.
    gfx::PostProcessSettings out{};
    blendPostProcess(out, g.settings, 0.5f, kPostEffects);
    check(approx(out.fog_base_height, -79.0f) && approx(out.fog_color.y, 0.9f) &&
              approx(out.fog_bank_size, 0.5f * (defaults.fog_bank_size + 120.0f)),
          "a medias entre dos volumenes");
    // Encendida y sin polvo: la luz volumetrica sigue (es la de la niebla).
    gfx::PostProcessSettings clean = g.settings;
    clean.volumetric_light = true;
    clean.volumetric_density = 0.0f;
    gfx::PostProcessSettings lit{};
    lit.volumetric_light = false;
    blendPostProcess(lit, clean, 1.0f, kPostEffects);
    check(lit.volumetric_light && lit.volumetric_density == 0.0f, "luz volumetrica sin polvo: encendida");
    clean.volumetric_light = false;
    blendPostProcess(lit, clean, 1.0f, kPostEffects);
    check(!lit.volumetric_light, "y apagada, apagada");
}

void testUltraRealisticPreset() {
    std::printf("Preset Ultra realista\n");
    const std::vector<ComponentPreset> presets = builtinPresets("PostProcessing");
    const ComponentPreset* ultra = nullptr;
    for (const ComponentPreset& p : presets) {
        if (p.name == "Ultra realista") ultra = &p;
    }
    check(ultra != nullptr, "el preset existe");
    if (ultra == nullptr) return;
    World world;
    Entity e = world.create("Post");
    std::string error;
    check(applyPreset(world, e, *ultra, &error), "se aplica");
    const gfx::PostProcessSettings& s = e.get<PostProcessing>().settings;
    check(s.auto_exposure && s.bloom && s.vignette && s.motion_blur && s.depth_of_field && s.dof_auto_focus &&
              s.light_shafts && s.fxaa && s.ambient_occlusion && s.global_illumination && s.reflections &&
              s.contact_shadows && s.volumetric_light && s.lods,
          "todos los efectos prendidos");
    check(s.film_grain > 0.0f && s.chromatic_aberration > 0.0f && s.lens_flare > 0.0f && s.fog_density > 0.0f,
          "lente y niebla activas");
    check(s.tonemapper == gfx::Tonemapper::AgxPunchy && s.lod_pixel_error < 1.0f, "AgX Punchy y LODs finos");
    check(s.volumetric_density <= 0.001f && s.fog_density <= 0.0005f && s.sharpen > 0.0f, "aire limpio y nitidez");
}

// Fotorrealista (Luz fisica): sol y cielo fisicos, perspectiva aerea,
// adaptacion parcial, AgX sin gradacion; y en un volumen local sobrescribe la
// seccion Luz fisica (los demas presets no la tocan).
// Sombra de los arboles con Graphics.set("foliage_shadow_lod"): nunca mas alla
// del alcance de las sombras del sol con su margen (scene/FoliageShadow.h).
void testFoliageShadowReach() {
    std::printf("Sombra de la vegetacion\n");
    using cramion::scene::foliageShadowDistance;
    const float reach = 100.0f * cramion::scene::kFoliageShadowReach;  // sol a 100 m
    check(foliageShadowDistance(35.0f, 450.0f, 3000.0f, 0, reach) == 35.0f, "lod 0: la del Foliage");
    check(std::abs(foliageShadowDistance(35.0f, 450.0f, 3000.0f, 1, reach) - 140.0f) < 1e-3f,
          "lod 1: hasta el alcance del sol (no 450 m)");
    check(std::abs(foliageShadowDistance(35.0f, 450.0f, 3000.0f, 2, reach) - 140.0f) < 1e-3f,
          "lod 2: hasta el alcance del sol (no 3 km)");
    check(foliageShadowDistance(35.0f, 90.0f, 3000.0f, 1, reach) == 90.0f, "lod 1: lod2_distance si queda dentro");
    check(foliageShadowDistance(200.0f, 450.0f, 3000.0f, 2, reach) == 200.0f, "nunca baja lo que pide el Foliage");
    check(std::abs(foliageShadowDistance(35.0f, 450.0f, 3000.0f, 2, 300.0f * 1.4f) - 420.0f) < 1e-3f,
          "sigue al alcance del sol (300 m)");
}

void testPhotorealPreset() {
    std::printf("Preset Fotorrealista\n");
    const ComponentPreset* photo = nullptr;
    const std::vector<ComponentPreset> presets = builtinPresets("PostProcessing");
    for (const ComponentPreset& p : presets) {
        if (p.name == "Fotorrealista") photo = &p;
    }
    check(photo != nullptr, "el preset existe");
    if (photo == nullptr) return;
    World world;
    Entity e = world.create("Post");
    std::string error;
    check(applyPreset(world, e, *photo, &error), "se aplica");
    const gfx::PostProcessSettings& s = e.get<PostProcessing>().settings;
    check(s.physical_sun && s.physical_sky && s.aerial_perspective > 0.5f && s.exposure_adaptation < 1.0f,
          "luz fisica prendida");
    check(s.tonemapper == gfx::Tonemapper::AgxPunchy && approx(s.contrast, 1.0f) && approx(s.saturation, 1.0f) &&
              approx(s.vibrance, 0.0f) && s.color_lut.empty(),
          "AgX sin gradacion encima");
    check(s.bloom && approx(s.bloom_threshold, 0.0f) && s.bloom_intensity <= 0.05f, "bloom de lente (umbral 0, poco)");
    check(approx(s.fog_density, 0.0f), "sin niebla: la pone la perspectiva aerea");
    // El aire de los primeros 60 m no vela lo oscuro (menos de un 2 %).
    check(s.volumetric_density * 60.0f < 0.02f && s.aerial_perspective <= 1.0f, "aire limpio: el negro sigue negro");
    // Por defecto todo apagado (las escenas de antes no cambian).
    const gfx::PostProcessSettings defaults{};
    check(!defaults.physical_sun && !defaults.physical_sky && defaults.aerial_perspective == 0.0f &&
              defaults.exposure_adaptation == 1.0f,
          "por defecto, apagada");
    // Mezcla de la seccion: solo con su bit.
    gfx::PostProcessSettings out{};
    blendPostProcess(out, s, 1.0f, kPostAll & ~kPostPhysical);
    check(!out.physical_sun && out.aerial_perspective == 0.0f, "sin el bit no se mezcla");
    blendPostProcess(out, s, 0.5f, kPostPhysical);
    check(out.physical_sun && out.aerial_perspective > 0.0f && out.aerial_perspective < s.aerial_perspective,
          "con el bit: a mitad de camino");
    // El sol fisico: blanco calido arriba, mas rojo y tenue abajo, nada bajo el horizonte.
    namespace atm = scene::atmosphere;
    const atm::PhysicalSun noon = atm::physicalSun(core::normalize(core::Vec3{0.2f, 1.0f, 0.1f}));
    const atm::PhysicalSun low = atm::physicalSun(core::normalize(core::Vec3{1.0f, 0.05f, 0.0f}));
    const atm::PhysicalSun night = atm::physicalSun(core::normalize(core::Vec3{1.0f, -0.1f, 0.0f}));
    check(noon.intensity > 2.4f && noon.intensity < 3.0f && approx(noon.color.x, 1.0f) && noon.color.z > 0.85f,
          "mediodia: blanco calido");
    check(low.intensity < noon.intensity * 0.8f && low.color.z < 0.5f * noon.color.z, "sol bajo: tenue y dorado");
    check(night.intensity == 0.0f, "bajo el horizonte: nada");
}

void testEpicPreset() {
    std::printf("Preset Epico\n");
    const ComponentPreset* epic = nullptr;
    const std::vector<ComponentPreset> presets = builtinPresets("PostProcessing");
    for (const ComponentPreset& p : presets) {
        if (p.name == "Epico") epic = &p;
    }
    check(epic != nullptr, "el preset existe");
    if (epic == nullptr) return;
    World world;
    Entity e = world.create("Post");
    std::string error;
    check(applyPreset(world, e, *epic, &error), "se aplica");
    const gfx::PostProcessSettings& s = e.get<PostProcessing>().settings;
    check(s.tonemapper == gfx::Tonemapper::Agx && s.bloom_threshold > 1.0f && s.saturation < 1.0f,
          "AgX, bloom solo en lo brillante y colores lavados");
    check(s.fog_min_distance == 40.0f && s.fog_max_distance == 0.0f && s.volumetric_max_distance == 120.0f,
          "tramos de niebla y polvo");
}

// Auto-exposicion (AutoExposureMath.h = exposure_average.comp) con
// histogramas sinteticos: noche con luna, una farola que entra en la vista y
// el dia.
void testAutoExposureMetering() {
    std::printf("Auto-exposicion\n");
    namespace ae = gfx::auto_exposure;
    using Bins = std::array<std::uint32_t, 256>;
    // Partes: {log2(luminancia), pixeles}.
    auto histogram = [](std::initializer_list<std::pair<float, std::uint32_t>> parts) {
        Bins bins{};
        for (const auto& [log_luminance, count] : parts) bins[ae::binFor(std::exp2(log_luminance))] += count;
        return bins;
    };
    const float min_ev = -4.0f, max_ev = 2.0f;  // PostProcessSettings por defecto
    const float ground = -5.6f;                  // suelo con luna (~0.02)
    const float pool = -0.5f;                    // lo que ilumina una farola (~0.7)
    auto night_with_pool = [&](std::uint32_t percent) {
        const Bins b = histogram({{ground, 1000u - 10u * percent}, {pool, 10u * percent}});
        return ae::meterHistogram(b.data(), min_ev, max_ev);
    };

    // Dia: igual que antes (se compensa entera, sin rodilla ni luces).
    const Bins day = histogram({{-2.5f, 300u}, {-1.5f, 500u}, {0.5f, 150u}, {3.5f, 50u}});
    float day_mean = 0.0f;
    check(ae::windowMeanLog(day.data(), ae::kLowPercent, ae::kHighPercent, day_mean), "dia: hay medicion");
    check(approx(ae::meterHistogram(day.data(), min_ev, max_ev), std::log2(ae::kTargetLuminance) - day_mean),
          "dia: objetivo sin cambios");

    // Noche sola: abre la exposicion (~x3) pero sin llegar al tope.
    const float night = night_with_pool(0);
    check(night > 1.3f && night < 1.9f, "noche: ~x3, como la manual");
    check(night < max_ev - 0.05f, "noche: no se clava en max_ev");

    // La farola: cuanto mas ocupa, mas oscuro; sin escalones grandes.
    float previous = night;
    bool monotonic = true, smooth = true;
    for (std::uint32_t percent = 5u; percent <= 40u; percent += 5u) {
        const float t = night_with_pool(percent);
        if (t > previous + 1e-4f) monotonic = false;
        if (previous - t > 0.6f) smooth = false;
        previous = t;
    }
    check(monotonic, "farola: la exposicion nunca sube al crecer la luz");
    check(smooth, "farola: sin saltos de mas de 0.6 EV por cada 5%");
    check(night_with_pool(10u) < night - 0.05f, "farola al 10%: ya oscurece (antes no cambiaba nada)");
    check(night_with_pool(30u) < night - 0.4f, "farola al 30%: bastante mas oscuro");

    // La bombilla en la vista (3%) quita parte de la apertura nocturna.
    const Bins no_bulb = histogram({{ground, 900u}, {pool, 100u}});
    const Bins bulb = histogram({{ground, 870u}, {pool, 100u}, {3.0f, 30u}});
    const float without = ae::meterHistogram(no_bulb.data(), min_ev, max_ev);
    const float with = ae::meterHistogram(bulb.data(), min_ev, max_ev);
    check(with < without - 0.3f, "bombilla en la vista: mas oscuro");
    check(with >= ae::kKnee - 1e-4f, "bombilla: nunca por debajo de la exposicion de dia");

    // Interior de dia (habitacion en penumbra, con la ventana al sol en la
    // vista): sin rodilla ni tiron de la luz fuerte, se compensa entera como
    // antes; de noche, el mismo histograma si se queda en la rodilla.
    const Bins room = histogram({{-4.0f, 600u}, {-3.0f, 330u}, {2.5f, 70u}});
    float room_mean = 0.0f;
    check(ae::windowMeanLog(room.data(), ae::kLowPercent, ae::kHighPercent, room_mean), "interior: hay medicion");
    const float room_day = ae::meterHistogram(room.data(), min_ev, max_ev, 0.0f);
    const float room_full = std::clamp(std::log2(ae::kTargetLuminance) - room_mean, min_ev, max_ev);
    check(approx(room_day, room_full), "interior de dia: se compensa entero");
    const float room_night = ae::meterHistogram(room.data(), min_ev, max_ev, 1.0f);
    check(room_night < room_day - 0.3f, "el mismo interior de noche: rodilla");
    const float room_dusk = ae::meterHistogram(room.data(), min_ev, max_ev, 0.5f);
    check(room_dusk <= room_day + 1e-4f && room_dusk >= room_night - 1e-4f, "atardecer: entre el dia y la noche");

    // Adaptacion parcial (Luz fisica > exposure_adaptation): de dia lo oscuro
    // solo se compensa en parte; lo claro, entero; de noche, como siempre.
    const float room_partial = ae::meterHistogram(room.data(), min_ev, max_ev, 0.0f, 0.75f);
    check(room_full > 0.0f && approx(room_partial, std::clamp(room_full * 0.75f, min_ev, max_ev)),
          "adaptacion 0.75: el interior queda algo mas oscuro");
    const Bins bright = histogram({{1.0f, 700u}, {2.5f, 300u}});
    check(approx(ae::meterHistogram(bright.data(), min_ev, max_ev, 0.0f, 0.5f),
                 ae::meterHistogram(bright.data(), min_ev, max_ev, 0.0f, 1.0f)),
          "adaptacion: lo claro se compensa entero");
    check(approx(ae::meterHistogram(room.data(), min_ev, max_ev, 1.0f, 0.5f), room_night),
          "adaptacion: de noche no cambia");

    // Sin pixeles: exposicion neutra.
    const Bins empty{};
    check(approx(ae::meterHistogram(empty.data(), min_ev, max_ev), 0.0f), "histograma vacio: neutra");

    // Adaptacion temporal.
    check(approx(ae::adapt(std::nanf(""), 1.0f, 0.016f, 3.0f, 1.2f, true), 1.0f), "estado NaN: salta al objetivo");
    check(approx(ae::adapt(INFINITY, 1.0f, 0.016f, 3.0f, 1.2f, true), 1.0f), "estado infinito: salta al objetivo");
    check(approx(ae::adapt(-2.0f, 1.0f, 0.016f, 3.0f, 1.2f, true, true), 1.0f), "corte de camara: sin transicion");
    check(approx(ae::adapt(-2.0f, 1.0f, 0.016f, 3.0f, 1.2f, false), 1.0f), "primer frame: sin transicion");
    // Junto al objetivo va despacio, pero llega: se venga de donde se venga, la
    // misma vista acaba con la misma exposicion.
    float from_dark = -2.0f, from_light = 3.0f;
    for (int i = 0; i < 60 * 15; ++i) {
        from_dark = ae::adapt(from_dark, 0.4f, 1.0f / 60.0f, 3.0f, 1.2f, true);
        from_light = ae::adapt(from_light, 0.4f, 1.0f / 60.0f, 3.0f, 1.2f, true);
    }
    check(std::abs(from_dark - from_light) < 0.004f && approx(from_dark, 0.4f, 0.004f), "la misma exposicion venga de donde venga");
    // Y el ruido de la medida (0,03 EV de un frame a otro) no la hace temblar.
    float steady = 0.4f, off = 0.0f, tremble = 0.0f;
    for (int i = 0; i < 600; ++i) {
        const float before = steady;
        steady = ae::adapt(steady, 0.4f + (i % 2 == 0 ? 0.03f : -0.03f), 1.0f / 60.0f, 3.0f, 1.2f, true);
        tremble = std::max(tremble, std::abs(steady - before));
        off = std::max(off, std::abs(steady - 0.4f));
    }
    check(tremble < 0.001f && off < 0.01f, "el ruido de la medida no la hace temblar");
    const float step = ae::adapt(2.0f, -4.0f, 0.1f, 20.0f, 1.2f, true) - 2.0f;
    check(step < 0.0f && step >= -ae::kMaxEvPerSecond * 0.1f - 1e-4f, "tope de EV por segundo");
    const float up = ae::adapt(0.0f, 2.0f, 0.016f, 3.0f, 1.2f, true);
    check(up > 0.0f && up < 2.0f, "hacia una escena mas oscura: gradual");
}

// core::SharedVector (la geometria de asset::ModelData): copiar comparte, y
// la primera escritura de cualquiera de los dos copia solo el suyo.
void testSharedVector() {
    std::printf("SharedVector (copia al escribir)\n");
    using Ints = core::SharedVector<int>;
    Ints a = std::vector<int>{1, 2, 3};
    Ints b = a;
    check(b.sharesWith(a) && a.sharesWith(b), "copiar comparte los datos");
    check(b.size() == 3 && b.get().data() == a.get().data(), "sin copiar los elementos");

    // Leer por const no separa.
    const Ints& read = b;
    int sum = 0;
    for (const int v : read) sum += v;
    check(sum == 6 && read[1] == 2 && b.sharesWith(a), "leer por const no separa");
    // (Por una referencia const: en uno no const la conversion es la de
    // escritura y separa.)
    const std::vector<int>& as_vector = read;
    check(as_vector.size() == 3 && b.sharesWith(a), "convertir a const std::vector& no separa");

    // Escribir separa el que escribe; el otro queda como estaba.
    b[0] = 10;
    check(!b.sharesWith(a), "escribir separa");
    check(a[0] == 1 && b[0] == 10 && a.size() == 3 && b.size() == 3, "el original no cambia");
    Ints c = a;
    c.push_back(4);
    check(!c.sharesWith(a) && a.size() == 3 && c.size() == 4, "push_back tambien separa");

    // Con un solo dueno no se copia.
    Ints d = std::vector<int>{5, 6};
    const int* before = d.get().data();
    d[1] = 7;
    check(d.get().data() == before && d[1] == 7, "sin compartir escribe en el sitio");

    // Vacio y vaciar: clear suelta su parte sin tocar al otro.
    Ints empty;
    Ints other_empty;
    check(empty.empty() && !empty.sharesWith(other_empty), "dos vacios no comparten");
    Ints e = a;
    e.clear();
    check(e.empty() && a.size() == 3 && !e.sharesWith(a), "clear suelta su parte");

    // insert/erase por posicion sacada mientras estaba compartido.
    Ints f = a;
    f.insert(f.get().begin() + 1, 9);
    check(f.size() == 4 && f[1] == 9 && f[2] == 2 && a.size() == 3 && a[1] == 2, "insert separa y respeta la posicion");
    Ints g = a;
    g.erase(g.get().begin());
    check(g.size() == 2 && g[0] == 2 && a[0] == 1, "erase separa y respeta la posicion");

    // release: saca el vector (copia solo si estaba compartido).
    Ints h = a;
    std::vector<int> out = h.release();
    check(out.size() == 3 && h.empty() && a.size() == 3 && a[2] == 3, "release con datos compartidos copia");
    check(a == std::vector<int>{1, 2, 3} && Ints(std::vector<int>{1, 2, 3}) == a, "comparar por contenido");
}

// Excepciones que salen de un catch (relanzar, lanzar otra o una llamada que
// lanza), como en la consola (guarded) y en VisualScriptRuntime (Suspend).
// Con ASan en Windows y la pila falsa de use-after-return en modo "runtime"
// (el de Clang por defecto) esto tiraba el proceso: el funclet del catch
// ajusta rsp alrededor de sus llamadas sin describirlo en su unwind (ver
// cmake/CramionSanitize.cmake). La funcion tiene un array local cuya
// direccion sale fuera para que ASan le ponga marco, como casi cualquiera.
struct Interrupt {};

[[gnu::noinline]] void touch(volatile char* p) { p[0] = 1; }
[[gnu::noinline]] void throwRuntime(const char* what) { throw std::runtime_error(what); }

[[gnu::noinline]] int throwFromCatch(int kind) {
    char local[16];
    touch(local);
    try {
        try {
            throw Interrupt{};
        } catch (const Interrupt&) {
            if (kind == 0) throw;
            if (kind == 1) throw std::runtime_error("otra");
            throwRuntime("desde una llamada");
        }
    } catch (const Interrupt&) {
        return 0;
    } catch (const std::runtime_error& e) {
        return std::string(e.what()) == (kind == 1 ? "otra" : "desde una llamada") ? kind : -1;
    }
    return -1;
}

void testExceptionsFromCatch() {
    check(throwFromCatch(0) == 0, "excepciones: relanzar desde un catch (throw;)");
    check(throwFromCatch(1) == 1, "excepciones: lanzar otra desde un catch");
    check(throwFromCatch(2) == 2, "excepciones: una llamada que lanza desde un catch");
}

}  // namespace

int main() {
    testHierarchy();
    testDuplicateAndReflection();
    testSerialization();
    testSkyColors();
    testCloudLayer();
    testModelInstantiation();
    testPostVolumes();
    testFogSettings();
    testUltraRealisticPreset();
    testPhotorealPreset();
    testFoliageShadowReach();
    testEpicPreset();
    testAutoExposureMetering();
    testSharedVector();
    testExceptionsFromCatch();
    std::printf("%d comprobaciones, %d fallos\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
