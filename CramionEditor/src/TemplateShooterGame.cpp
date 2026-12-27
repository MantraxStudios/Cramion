// Lo que se juega en las plantillas de accion (ver TemplateShooter.h): las
// maquinas de animacion, los soldados, los efectos y la partida.

#include "TemplateShooter.h"

#include <CramionCore/audio/Audio.h>
#include <CramionCore/ecs/AnimatorController.h>
#include <CramionCore/ecs/Prefab.h>
#include <CramionCore/navigation/Navigation.h>
#include <CramionCore/vfx/VisualEffect.h>

#include <stdexcept>

namespace cramion::editor::templates {

namespace {

using core::Vec4;

ecs::AnimatorState clip(const std::string& name, const std::string& clip_name, bool loop) {
    ecs::AnimatorState s;
    s.name = name;
    s.clip_name = clip_name;
    s.loop = loop;
    return s;
}

ecs::AnimatorTransition atEnd(int from, int to, float duration) {
    ecs::AnimatorTransition t;
    t.from = from;
    t.to = to;
    t.has_exit_time = true;
    t.exit_time = 1.0f;
    t.duration = duration;
    return t;
}

// Un Vec3 en los valores de un script: {"$v": [x, y, z]}.
nlohmann::json vectorValue(const nlohmann::json& xyz) { return nlohmann::json{{"$v", xyz}}; }

// Los estados en filas, para que el grafo se lea en el editor.
void layOut(std::vector<ecs::AnimatorState>& states) {
    for (std::size_t i = 0; i < states.size(); ++i) {
        states[i].position = Vec2{40.0f + 260.0f * static_cast<float>(i % 3), 110.0f * static_cast<float>(i / 3)};
    }
}

vfx::Block block(vfx::BlockKind kind, std::initializer_list<float> values = {}) {
    vfx::Block b = vfx::makeBlock(kind);
    std::size_t i = 0;
    for (const float v : values) b.values[i++] = v;
    return b;
}
vfx::Block onEvent(const char* channel, float type, float count, float inherit) {
    vfx::Block b = block(vfx::BlockKind::OnGpuEvent, {type, count, 1024.0f, inherit, 1.0f, 1.0f});
    b.text = channel;
    return b;
}
vfx::Block overLife(std::initializer_list<vfx::GradientKey> keys) {
    vfx::Block b = vfx::makeBlock(vfx::BlockKind::ColorOverLife);
    b.gradient = keys;
    return b;
}
vfx::Block sizeOverLife(std::initializer_list<vfx::CurveKey> keys) {
    vfx::Block b = vfx::makeBlock(vfx::BlockKind::SizeOverLife);
    b.curve = keys;
    return b;
}

}  // namespace

assets::AssetRef ShooterKit::registerAsset(const std::string& relative, const Uuid& uuid, assets::AssetType type) {
    return assets_[relative] = assets::AssetRef{uuid, type};
}

// --- Animacion -----------------------------------------------------------------------

// Las piernas y el cuerpo de un soldado: arboles de mezcla con la velocidad
// real en sus ejes ("lado" y "frente", en m/s), y encima una capa solo de
// cintura para arriba para recargar andando.
assets::AssetRef ShooterKit::soldierController() {
    const std::string relative = "Animaciones/Soldado.cranimator";
    if (has(relative)) return asset(relative);
    const auto ref = [&](const char* name) { return asset(std::string("Animaciones/") + name + ".cranim"); };
    const auto one = [&](const char* state, const char* name, bool loop) {
        ecs::AnimatorState s;
        s.name = state;
        s.clip = ref(name);
        s.loop = loop;
        return s;
    };
    const auto line = [&](const char* state, std::initializer_list<std::pair<const char*, float>> clips) {
        ecs::AnimatorState s;
        s.name = state;
        s.motion = ecs::AnimatorMotion::BlendTree1D;
        s.blend_parameter = "frente";
        for (const auto& [name, speed] : clips) {
            ecs::BlendTreeChild c;
            c.clip = ref(name);
            c.threshold = speed;
            s.children.push_back(c);
        }
        return s;
    };
    const auto around = [&](const char* state, const std::string& prefix, float forward, float back, float side) {
        ecs::AnimatorState s;
        s.name = state;
        s.motion = ecs::AnimatorMotion::BlendTree2D;
        s.blend_parameter = "lado";
        s.blend_parameter_y = "frente";
        const std::pair<std::string, Vec2> clips[] = {{prefix, Vec2{0.0f, 0.0f}},
                                                      {prefix + "F", Vec2{0.0f, forward}},
                                                      {prefix + "B", Vec2{0.0f, -back}},
                                                      {prefix + "I", Vec2{-side, 0.0f}},
                                                      {prefix + "D", Vec2{side, 0.0f}}};
        for (const auto& [name, at] : clips) {
            ecs::BlendTreeChild c;
            c.clip = ref(name.c_str());
            c.position = at;
            s.children.push_back(c);
        }
        return s;
    };

    ecs::AnimatorController c;
    c.uuid = Uuid::generate();
    c.parameters = {{"lado", ecs::AnimatorParameterType::Float, 0.0f}, {"frente", ecs::AnimatorParameterType::Float, 0.0f}};
    c.base_layer_name = "Cuerpo";
    c.states = {line("Relajado", {{"Quieto", 0.0f}, {"Andar", 1.45f}}),
                line("Correr", {{"Trotar", 3.3f}, {"Esprintar", 5.6f}}),
                around("Apuntar", "Apuntar", 1.9f, 1.7f, 1.7f),
                around("Agachado", "Agachado", 1.6f, 1.4f, 1.5f),
                around("AgachadoApuntar", "AgachadoApuntar", 1.6f, 1.4f, 1.5f),
                one("Cubierto", "Cubierto", true),
                one("SaltoSube", "SaltoSube", false),
                one("SaltoAire", "SaltoAire", true),
                one("SaltoCae", "SaltoCae", false),
                one("Voltereta", "Voltereta", false),
                line("Libre", {{"Quieto", 0.0f}, {"Andar", 1.45f}, {"Trotar", 3.3f}, {"Esprintar", 5.6f}})};
    c.states[9].speed = 1.3f;
    c.transitions = {atEnd(6, 7, 0.2f)};
    layOut(c.states);
    ecs::AnimatorLayer torso;
    torso.name = "Torso";
    torso.weight = 0.0f;  // lo sube el script al recargar
    torso.mask_bones = {{"Spine", true, 1.0f}};
    torso.states = {one("Recarga", "Recarga", false), one("RecargaVacia", "RecargaVacia", false)};
    layOut(torso.states);
    c.layers = {torso};
    std::string error;
    if (!ecs::saveAnimatorController(c, b.project.assetsFolder() / relative, &error)) throw std::runtime_error(relative + ": " + error);
    return registerAsset(relative, c.uuid, assets::AssetType::AnimatorController);
}

// Los brazos en primera persona: cada accion vuelve sola al reposo.
assets::AssetRef ShooterKit::armsController(const std::string& name) {
    const std::string relative = "Animaciones/" + name + ".cranimator";
    ecs::AnimatorController c;
    c.uuid = Uuid::generate();
    c.states = {clip("Reposo", "Reposo", true),
                clip("ReposoVacio", "ReposoVacio", true),
                clip("Disparo", "Disparo", false),
                clip("DisparoUltimo", "DisparoUltimo", false),
                clip("Recarga", "Recarga", false),
                clip("RecargaVacia", "RecargaVacia", false),
                clip("Sacar", "Sacar", false),
                clip("Guardar", "Guardar", false)};
    c.transitions = {atEnd(2, 0, 0.05f), atEnd(3, 1, 0.05f), atEnd(4, 0, 0.12f), atEnd(5, 0, 0.12f), atEnd(6, 0, 0.12f)};
    c.default_state = 6;
    layOut(c.states);
    std::string error;
    if (!ecs::saveAnimatorController(c, b.project.assetsFolder() / relative, &error)) throw std::runtime_error(relative + ": " + error);
    return registerAsset(relative, c.uuid, assets::AssetType::AnimatorController);
}

// --- El fogonazo -----------------------------------------------------------------------

assets::AssetRef ShooterKit::glowMaterial(const std::string& name, const std::string& texture, const Vec3& color, float intensity) {
    const std::string relative = "Materiales/Efectos/" + name + ".crmat";
    if (has(relative)) return asset(relative);
    assets::MaterialAsset m;
    m.mode = assets::MaterialMode::Transparent;
    m.blend = assets::TransparentBlend::Additive;
    m.unlit = true;
    m.albedo = texture;
    m.base_color = Vec4{color.x * intensity, color.y * intensity, color.z * intensity, 1.0f};
    const std::filesystem::path path = b.project.assetsFolder() / relative;
    std::filesystem::create_directories(path.parent_path());
    std::string error;
    if (!assets::saveMaterial(m, path, &error)) throw std::runtime_error("material " + name + ": " + error);
    return registerAsset(relative, m.uuid, assets::AssetType::Material);
}

void ShooterKit::muzzle(ecs::Entity at, const std::string& suffix, int variants, float scale, std::uint32_t render_layers) {
    const std::vector<assets::AssetRef> materials = {
        glowMaterial("Fogonazo", "Texturas/Efectos/fogonazo.png", Vec3{1.0f, 0.74f, 0.42f}, 6.0f),
        glowMaterial("Fogonazo de lado", "Texturas/Efectos/fogonazo_lado.png", Vec3{1.0f, 0.62f, 0.30f}, 6.0f)};
    for (int k = 0; k < variants; ++k) {
        ecs::Entity flash = model("Modelos/Armas/Fogonazo.crdata", "Fogonazo " + suffix + std::to_string(k + 1), at);
        ecs::MeshRenderer& mesh = flash.get<ecs::MeshRenderer>();
        mesh.part = k;
        mesh.materials = materials;
        mesh.cast_shadows = ecs::ShadowCasting::Off;
        mesh.receive_decals = false;
        mesh.render_layers = render_layers;
        flash.setLocalScale(Vec3{scale, scale, scale});
        flash.setActive(false);
    }
    ecs::Entity light = ecs::createLight(b.world, ecs::LightType::Point, at);
    light.setName(suffix.empty() ? "Luz" : "Luz " + suffix.substr(0, suffix.size() - 1));
    light.setLocalPosition(Vec3{0.0f, 0.03f, -0.12f});
    ecs::Light& l = light.get<ecs::Light>();
    l.color = Vec3{1.0f, 0.68f, 0.36f};
    l.intensity = 6.0f;  // a metro y medio de una pared ya la deja casi blanca
    l.range = 9.0f;
    l.cast_shadows = false;
    light.setActive(false);
}

// --- Los soldados -------------------------------------------------------------------------

// Un soldado con su fusil en las manos: el arma va en el hueso de la mano
// derecha y la izquierda la busca con IK (sale igual con cualquier animacion).
ecs::Entity ShooterKit::soldier(const std::string& model_path, const std::string& name) {
    ecs::Entity body = skinned(model_path, name, soldierController());
    ecs::Entity rifle = model("Modelos/Armas/FusilSimple.crdata", "Fusil", body);
    ecs::BoneSocket& socket = rifle.add<ecs::BoneSocket>();
    socket.bone = "RightHand";
    // Medido con los clips (tools/plantillas/soldados.py: "encaje" y "mano_izq").
    socket.position = Vec3{0.02553f, -0.06812f, -0.08517f};
    socket.rotation = Vec3{-55.594f, -0.260f, 4.574f};
    ecs::Entity muzzle_point = b.world.create("Boca", rifle);
    muzzle_point.setLocalPosition(Vec3{0.0f, 0.0f, -0.505f});
    muzzle(muzzle_point, "", 3, 0.42f, 1u);
    ecs::Entity grip = b.world.create("Mano izquierda", rifle);
    grip.setLocalPosition(Vec3{0.00037f, -0.03473f, -0.19314f});
    grip.setLocalEulerDegrees(Vec3{72.510f, -21.275f, 20.669f});
    ecs::InverseKinematics& ik = body.add<ecs::InverseKinematics>();
    ik.left_hand.target = grip.uuid();
    ik.left_hand.match_rotation = true;
    ik.foot_grounding = true;
    ik.max_step = 0.35f;
    return body;
}

void ShooterKit::enemyPrefabs() {
    for (const char* kind : {"A", "B"}) {
        ecs::Entity e = soldier(std::string("Modelos/Personajes/Enemigo") + kind + ".crdata", std::string("Enemigo ") + kind);
        e.setTag("Enemigo");
        e.get<ecs::EntityInfo>().layer = kLayerEnemy;
        physics::CapsuleCollider& capsule = e.add<physics::CapsuleCollider>();
        capsule.radius = 0.30f;
        capsule.height = 1.80f;
        capsule.center = Vec3{0.0f, 0.90f, 0.0f};
        e.add<physics::Rigidbody>().type = physics::BodyType::Kinematic;
        navigation::NavAgent& agent = e.add<navigation::NavAgent>();
        agent.speed = 1.45f;
        agent.acceleration = 13.0f;
        agent.radius = 0.36f;
        agent.stopping_distance = 0.2f;
        agent.rotate_to_movement = false;  // lo gira su script: apunta a un sitio y anda hacia otro
        e.add<ecs::Ragdoll>().mass = 84.0f;
        Builder::attach(e, "Enemigo.cpp");

        // El fusil que se le cae: con cuerpo propio, y con municion que se puede coger.
        ecs::Entity dropped = model("Modelos/Armas/FusilSimple.crdata", "Fusil suelto", e);
        dropped.get<ecs::EntityInfo>().layer = kLayerProp;
        physics::BoxCollider& box = dropped.add<physics::BoxCollider>();
        box.size = Vec3{0.055f, 0.20f, 0.84f};
        box.center = Vec3{0.0f, -0.03f, -0.08f};
        box.material.friction = 0.8f;
        physics::Rigidbody& rigid = dropped.add<physics::Rigidbody>();
        rigid.mass = 3.4f;
        rigid.continuous = true;
        Builder::attach(dropped, "Recogible.cpp",
                        {{"cosa", Builder::number(1)}, {"balas", Builder::number(20)}, {"seQueda", "true"}, {"alcance", Builder::number(1.1)}});
        dropped.setActive(false);

        const std::filesystem::path file = b.project.assetsFolder() / "Prefabs" / (std::string("Enemigo") + kind + ".crprefab");
        std::filesystem::create_directories(file.parent_path());
        std::string error;
        if (!ecs::createPrefab(b.world, e, file, &error)) throw std::runtime_error(file.string() + ": " + error);
        registerAsset(std::string("Prefabs/Enemigo") + kind + ".crprefab", ecs::prefabUuid(ecs::readPrefabFile(file)), assets::AssetType::Prefab);
        b.world.destroy(e);
    }
}

void ShooterKit::enemies() {
    enemyPrefabs();
    ecs::Entity root = b.world.create("Enemigos");
    for (const auto& route : level_.at("rutas")) {
        const std::filesystem::path file =
            b.project.assetsFolder() / "Prefabs" / ("Enemigo" + route.at("tipo").get<std::string>() + ".crprefab");
        ecs::Entity e = ecs::instantiatePrefab(b.world, file, root);
        if (!e.valid()) throw std::runtime_error("no se pudo crear el enemigo de " + route.at("n").get<std::string>());
        e.setName("Enemigo " + route.at("n").get<std::string>());
        const nlohmann::json& points = route.at("puntos");
        e.setLocalPosition(vec(points[0]));
        if (points.size() > 1) {
            const Vec3 d = vec(points[1]) - vec(points[0]);
            e.setLocalEulerDegrees(Vec3{0.0f, std::atan2(-d.x, -d.z) * 57.29578f, 0.0f});
        }
        nlohmann::json patrol = nlohmann::json::array();
        for (const auto& point : points) patrol.push_back(vectorValue(point));
        e.get<scripting::CppScript>().setValue("patrulla", patrol.dump());
        ecs::recordOverrides(b.world, e, ecs::readPrefabFile(file));
    }
}

// --- Efectos -----------------------------------------------------------------------------

void ShooterKit::effects() {
    using vfx::BlockKind;
    ecs::Entity root = b.world.create("Efectos");
    Builder::attach(root, "Efectos.cpp");
    const auto effect = [&](const std::string& name, vfx::VfxGraph g) {
        g.uuid = Uuid::generate();
        const std::string relative = "Efectos/" + name + ".crvfx";
        const std::filesystem::path path = b.project.assetsFolder() / relative;
        std::filesystem::create_directories(path.parent_path());
        std::string error;
        if (!vfx::saveVfxGraph(g, path, &error)) throw std::runtime_error(relative + ": " + error);
        ecs::Entity e = b.world.create(name, root);
        e.add<vfx::VisualEffect>().graph = registerAsset(relative, g.uuid, assets::AssetType::VisualEffect);
    };
    const Vec4 white{1.0f, 1.0f, 1.0f, 1.0f};
    const auto tint = [](const Vec4& a, const Vec4& c) {
        return block(BlockKind::Color, {a.x, a.y, a.z, a.w, c.x, c.y, c.z, c.w});
    };

    {  // La nube de polvo que queda flotando.
        vfx::VfxGraph g;
        g.capacity = 900;
        g.spawn = {onEvent("Polvo", 0.0f, 4.0f, 0.55f)};
        g.initialize = {block(BlockKind::PositionSphere, {0, 0, 0, 0.03f, 1.0f}),
                        block(BlockKind::VelocityRandom, {-0.30f, -0.05f, -0.30f, 0.30f, 0.40f, 0.30f, 1.0f}),
                        block(BlockKind::Lifetime, {0.7f, 1.7f}),
                        block(BlockKind::Size, {0.13f, 0.30f}),
                        tint(Vec4{1, 1, 1, 0.50f}, Vec4{0.9f, 0.9f, 0.9f, 0.30f}),
                        block(BlockKind::Rotation, {0.0f, 360.0f, -35.0f, 35.0f})};
        g.update = {block(BlockKind::Drag, {3.2f, 0.0f}), block(BlockKind::Gravity, {0.0f, -0.10f, 0.0f}),
                    block(BlockKind::Turbulence, {0.35f, 1.3f, 2.0f, 0.3f})};
        g.output_blocks = {overLife({{0.0f, Vec4{1, 1, 1, 0.9f}}, {0.25f, Vec4{1, 1, 1, 0.55f}}, {1.0f, Vec4{1, 1, 1, 0}}}),
                           sizeOverLife({{0.0f, 0.35f}, {0.2f, 1.0f}, {1.0f, 1.9f}})};
        g.output.blend = gfx::VfxBlend::Alpha;
        g.output.lit = true;
        g.output.soft_distance = 0.18f;
        g.output.texture = "Texturas/Efectos/polvo.png";
        g.output.flip_cols = g.output.flip_rows = 6;
        g.output.flip_blend = true;
        effect("Polvo", g);
        // El chorro del impacto: rapido, estrecho y corto.
        g.capacity = 500;
        g.spawn = {onEvent("Polvo", 0.0f, 3.0f, 1.7f)};
        g.initialize = {block(BlockKind::VelocityRandom, {-0.35f, -0.35f, -0.35f, 0.35f, 0.35f, 0.35f, 1.0f}),
                        block(BlockKind::Lifetime, {0.22f, 0.45f}),
                        block(BlockKind::Size, {0.06f, 0.13f}),
                        tint(Vec4{1, 1, 1, 0.85f}, Vec4{0.9f, 0.9f, 0.9f, 0.65f}),
                        block(BlockKind::Rotation, {0.0f, 360.0f, -90.0f, 90.0f})};
        g.update = {block(BlockKind::Drag, {5.0f, 0.0f})};
        g.output_blocks = {overLife({{0.0f, white}, {0.4f, Vec4{1, 1, 1, 0.7f}}, {1.0f, Vec4{1, 1, 1, 0}}}),
                           sizeOverLife({{0.0f, 0.4f}, {1.0f, 2.1f}})};
        effect("Polvo del impacto", g);
    }
    {  // Chispas del metal.
        vfx::VfxGraph g;
        g.capacity = 700;
        g.spawn = {onEvent("Chispas", 0.0f, 11.0f, 0.85f)};
        g.initialize = {block(BlockKind::VelocityRandom, {-2.6f, -1.6f, -2.6f, 2.6f, 2.8f, 2.6f, 1.0f}),
                        block(BlockKind::Lifetime, {0.10f, 0.42f}),
                        block(BlockKind::Size, {0.005f, 0.012f}),
                        tint(Vec4{1.0f, 0.78f, 0.42f, 1.0f}, Vec4{1.0f, 0.52f, 0.18f, 1.0f})};
        g.update = {block(BlockKind::Gravity, {0.0f, -9.8f, 0.0f}), block(BlockKind::Drag, {1.2f, 0.0f}),
                    block(BlockKind::CollideDepth, {0.45f, 0.2f, 0.1f, 1.0f, 0.3f, 0.0f})};
        g.output_blocks = {overLife({{0.0f, white}, {0.6f, Vec4{1, 0.75f, 0.5f, 1}}, {1.0f, Vec4{0.8f, 0.25f, 0.05f, 0}}})};
        g.output.orient = gfx::VfxOrient::Stretched;
        g.output.stretch = 0.022f;
        g.output.intensity = 14.0f;
        g.output.soft_distance = 0.0f;
        effect("Chispas", g);
    }
    for (int glass = 0; glass < 2; ++glass) {  // Esquirlas; las de cristal, mas y mas claras.
        vfx::VfxGraph g;
        g.capacity = glass ? 500 : 600;
        g.spawn = {onEvent("Trozos", static_cast<float>(glass), glass ? 16.0f : 6.0f, glass ? 0.6f : 0.9f)};
        g.initialize = {block(BlockKind::PositionSphere, {0, 0, 0, glass ? 0.05f : 0.015f, 1.0f}),
                        block(BlockKind::VelocityRandom, {-1.1f, -0.4f, -1.1f, 1.1f, 1.6f, 1.1f, 1.0f}),
                        block(BlockKind::Lifetime, {0.5f, 1.2f}),
                        block(BlockKind::Size, {glass ? 0.010f : 0.008f, glass ? 0.030f : 0.024f}),
                        tint(Vec4{1, 1, 1, 1}, Vec4{0.7f, 0.7f, 0.7f, 1}),
                        block(BlockKind::Rotation, {0.0f, 360.0f, -900.0f, 900.0f}),
                        block(BlockKind::FlipbookFrame, {0.0f, 15.0f, 0.0f})};
        g.update = {block(BlockKind::Gravity, {0.0f, -9.8f, 0.0f}), block(BlockKind::Drag, {0.5f, 0.0f}),
                    block(BlockKind::CollideDepth, {0.28f, 0.45f, 0.1f, 1.0f, 0.3f, 0.0f})};
        g.output_blocks = {overLife({{0.0f, white}, {0.85f, white}, {1.0f, Vec4{1, 1, 1, 0}}})};
        g.output.blend = gfx::VfxBlend::Alpha;
        g.output.lit = true;
        g.output.soft_distance = 0.0f;
        g.output.texture = "Texturas/Efectos/trozos.png";
        g.output.flip_cols = g.output.flip_rows = 4;
        g.output.flip_fps = 0.001f;  // el cuadro con el que nace
        effect(glass ? "Cristales" : "Trozos", g);
    }
    {  // Sangre: una nube fina y gotas.
        vfx::VfxGraph g;
        g.capacity = 400;
        g.spawn = {onEvent("Sangre", 0.0f, 5.0f, 0.45f)};
        g.initialize = {block(BlockKind::VelocityRandom, {-0.7f, -0.3f, -0.7f, 0.7f, 0.8f, 0.7f, 1.0f}),
                        block(BlockKind::Lifetime, {0.22f, 0.50f}),
                        block(BlockKind::Size, {0.05f, 0.13f}),
                        tint(Vec4{0.36f, 0.025f, 0.02f, 0.85f}, Vec4{0.24f, 0.012f, 0.01f, 0.65f}),
                        block(BlockKind::Rotation, {0.0f, 360.0f, -120.0f, 120.0f}),
                        block(BlockKind::FlipbookFrame, {0.0f, 15.0f, 0.0f})};
        g.update = {block(BlockKind::Gravity, {0.0f, -4.5f, 0.0f}), block(BlockKind::Drag, {2.5f, 0.0f})};
        g.output_blocks = {overLife({{0.0f, white}, {0.5f, Vec4{1, 1, 1, 0.8f}}, {1.0f, Vec4{1, 1, 1, 0}}}),
                           sizeOverLife({{0.0f, 0.45f}, {1.0f, 1.8f}})};
        g.output.blend = gfx::VfxBlend::Alpha;
        g.output.lit = true;
        g.output.soft_distance = 0.05f;
        g.output.texture = "Texturas/Efectos/sangre.png";
        g.output.flip_cols = g.output.flip_rows = 4;
        g.output.flip_fps = 0.001f;
        effect("Sangre", g);
        g.capacity = 600;
        g.spawn = {onEvent("Sangre", 0.0f, 9.0f, 1.1f)};
        g.initialize = {block(BlockKind::VelocityRandom, {-1.0f, -0.4f, -1.0f, 1.0f, 1.5f, 1.0f, 1.0f}),
                        block(BlockKind::Lifetime, {0.35f, 0.75f}),
                        block(BlockKind::Size, {0.006f, 0.016f}),
                        tint(Vec4{0.30f, 0.015f, 0.012f, 1.0f}, Vec4{0.20f, 0.008f, 0.008f, 1.0f})};
        g.update = {block(BlockKind::Gravity, {0.0f, -9.8f, 0.0f}), block(BlockKind::Drag, {0.6f, 0.0f})};
        g.output_blocks = {overLife({{0.0f, white}, {0.8f, white}, {1.0f, Vec4{1, 1, 1, 0}}})};
        g.output.orient = gfx::VfxOrient::Stretched;
        g.output.stretch = 0.02f;
        g.output.texture.clear();
        g.output.flip_cols = g.output.flip_rows = 1;
        g.output.flip_fps = 0.0f;
        effect("Gotas", g);
    }
    {  // El humo que deja un disparo.
        vfx::VfxGraph g;
        g.capacity = 500;
        g.spawn = {onEvent("Humo", 0.0f, 2.0f, 1.0f)};
        g.initialize = {block(BlockKind::VelocityRandom, {-0.15f, -0.05f, -0.15f, 0.15f, 0.25f, 0.15f, 1.0f}),
                        block(BlockKind::Lifetime, {0.5f, 1.3f}),
                        block(BlockKind::Size, {0.07f, 0.14f}),
                        tint(Vec4{1, 1, 1, 0.16f}, Vec4{1, 1, 1, 0.08f}),
                        block(BlockKind::Rotation, {0.0f, 360.0f, -25.0f, 25.0f})};
        g.update = {block(BlockKind::Drag, {3.4f, 0.0f}), block(BlockKind::Gravity, {0.0f, 0.28f, 0.0f}),
                    block(BlockKind::Turbulence, {0.4f, 1.6f, 2.0f, 0.4f})};
        g.output_blocks = {overLife({{0.0f, Vec4{1, 1, 1, 0.4f}}, {0.12f, white}, {1.0f, Vec4{1, 1, 1, 0}}}),
                           sizeOverLife({{0.0f, 0.4f}, {0.3f, 1.5f}, {1.0f, 3.0f}})};
        g.output.blend = gfx::VfxBlend::Alpha;
        g.output.lit = true;
        g.output.soft_distance = 0.25f;
        g.output.texture = "Texturas/Efectos/humo.png";
        g.output.flip_cols = g.output.flip_rows = 6;
        g.output.flip_blend = true;
        effect("Humo", g);
    }

    // Los originales que copia Efectos.cpp.
    for (const bool blood : {false, true}) {
        ecs::Entity e = b.world.create(blood ? "Mancha" : "Marca", root);
        e.setLocalScale(Vec3{0.08f, 0.1f, 0.08f});
        ecs::Decal& d = e.add<ecs::Decal>();
        d.texture = blood ? "Texturas/Calcos/sangre_1.png" : "Texturas/Calcos/bala_hormigon.png";
        d.edge_softness = 0.02f;
        d.max_angle = 70.0f;
        d.roughness = blood ? 0.22f : 0.9f;
        d.roughness_amount = blood ? 0.85f : 0.0f;
        e.setActive(false);
    }
    ecs::Entity tracer = model("Modelos/Armas/Trazadora.crdata", "Trazadora", root);
    tracer.setLocalScale(Vec3{0.045f, 0.045f, 1.0f});
    tracer.get<ecs::MeshRenderer>().materials = {glowMaterial("Trazadora", "Texturas/Efectos/trazadora.png", Vec3{1.0f, 0.60f, 0.26f}, 7.0f)};
    tracer.get<ecs::MeshRenderer>().cast_shadows = ecs::ShadowCasting::Off;
    tracer.setActive(false);
    const ModelFacts& brass = facts("Modelos/Armas/Vaina.crdata");
    const Vec3 size{brass.max.x - brass.min.x, brass.max.y - brass.min.y, brass.max.z - brass.min.z};
    for (const bool large : {true, false}) {
        ecs::Entity e = model("Modelos/Armas/Vaina.crdata", large ? "Vaina larga" : "Vaina corta", root);
        const float k = large ? 1.0f : 0.62f;
        e.setLocalScale(Vec3{k, k, k});
        e.get<ecs::EntityInfo>().layer = kLayerProp;
        e.get<ecs::MeshRenderer>().cast_shadows = ecs::ShadowCasting::Off;
        physics::CapsuleCollider& capsule = e.add<physics::CapsuleCollider>();
        capsule.axis = size.x > size.y && size.x > size.z ? physics::CapsuleAxis::X
                       : size.y > size.z                  ? physics::CapsuleAxis::Y
                                                          : physics::CapsuleAxis::Z;
        capsule.height = std::max({size.x, size.y, size.z});
        capsule.radius = std::max(std::min({size.x, size.y, size.z}) * 0.5f, 0.0055f);
        capsule.center = Vec3{(brass.max.x + brass.min.x) * 0.5f, (brass.max.y + brass.min.y) * 0.5f, (brass.max.z + brass.min.z) * 0.5f};
        capsule.material.bounciness = 0.35f;
        physics::Rigidbody& rigid = e.add<physics::Rigidbody>();
        rigid.mass = 0.02f;
        rigid.angular_damping = 0.6f;
        rigid.continuous = true;
        e.setActive(false);
    }
}

// --- La partida ---------------------------------------------------------------------------------

ecs::Entity ShooterKit::sound(const std::string& clip_name, const std::string& name, ecs::Entity parent, float volume, bool spatial) {
    ecs::Entity e = b.world.create(name, parent);
    audio::AudioSource& s = e.add<audio::AudioSource>();
    s.clip = "Sonidos/" + clip_name + ".ogg";
    s.volume = volume;
    s.loop = true;
    s.spatial = spatial;
    s.bus = audio::mixer::kAmbient;
    s.doppler = 0.0f;
    return e;
}

void ShooterKit::game(const std::string& title, const std::string& place) {
    ecs::Entity root = b.world.create("Juego");
    Builder::attach(root, "Partida.cpp", {{"titulo", Builder::text(title)}, {"lugar", Builder::text(place)}});
    ecs::Entity tension = sound("tension", "Tension", root, 0.0f, false);
    tension.get<audio::AudioSource>().bus = audio::mixer::kMusic;

    ecs::Entity covers = b.world.create("Coberturas");
    for (const auto& j : level_.at("coberturas")) {
        const Vec3 d = vec(j.at("d"));
        ecs::Entity e = b.world.create(j.at("alto").get<bool>() ? "Cobertura alta" : "Cobertura baja", covers);
        e.setLocalPosition(vec(j.at("p")));
        e.setLocalEulerDegrees(Vec3{0.0f, std::atan2(-d.x, -d.z) * 57.29578f, 0.0f});
        Builder::attach(e, "Cobertura.cpp", {{"alta", j.at("alto").get<bool>() ? "true" : "false"}});
    }

    ecs::Entity arrivals = b.world.create("Refuerzos");
    ecs::Entity pickups = b.world.create("Recogibles");
    int index = 0;
    std::map<int, int> in_wave;
    for (const auto& p : level_.at("puntos")) {
        const std::string name = p.at("n");
        if (p.contains("oleada")) {
            ecs::Entity e = b.world.create(name, arrivals);
            e.setLocalPosition(vec(p.at("p")));
            e.setLocalEulerDegrees(Vec3{0.0f, p.at("r").get<float>(), 0.0f});
            const int wave = p.at("oleada").get<int>();
            const std::string prefab = ++index % 2 == 0 ? "Prefabs/EnemigoB.crprefab" : "Prefabs/EnemigoA.crprefab";
            Builder::attach(e, "Refuerzo.cpp",
                            {{"oleada", Builder::number(wave)},
                             {"retraso", Builder::number(1.5 + 1.6 * in_wave[wave]++)},
                             {"enemigo", nlohmann::json{{"uuid", asset(prefab).uuid.toString()}}.dump()}});
        } else if (p.contains("cosa")) {
            const bool ammo = p.at("cosa") == "municion";
            ecs::Entity e = model(ammo ? "Modelos/Props/ammo_box.crdata" : "Modelos/Props/medical_box.crdata", name, pickups);
            e.setLocalPosition(vec(p.at("p")));
            e.setLocalEulerDegrees(Vec3{0.0f, p.at("r").get<float>(), 0.0f});
            Builder::attach(e, "Recogible.cpp", {{"cosa", Builder::number(ammo ? 1 : 0)}});
        }
    }

    ecs::Entity ambience = b.world.create("Sonido ambiente");
    for (const auto& j : level_.at("sonidos")) {
        const std::string clip_name = j.at("clip");
        ecs::Entity e = sound(clip_name, j.value("n", clip_name), ambience, j.at("v").get<float>(), !j.contains("zona"));
        audio::AudioSource& s = e.get<audio::AudioSource>();
        if (j.contains("zona")) {  // cama: sube y baja segun donde este el oyente
            e.setLocalPosition(vec(j["zona"].at("p")));
            Builder::attach(e, "Ambiente.cpp",
                            {{"medida", vectorValue(j["zona"].at("m")).dump()},
                             {"dentro", Builder::number(j.at("v").get<double>())},
                             {"fuera", Builder::number(j["zona"].at("fuera").get<double>())}});
        } else {
            e.setLocalPosition(vec(j.at("p")));
            s.min_distance = j.at("min").get<float>();
            s.max_distance = j.at("max").get<float>();
        }
    }
    if (level_.contains("eco")) {
        for (const auto& j : level_["eco"]) {
            ecs::Entity e = b.world.create(j.at("n").get<std::string>(), ambience);
            e.setLocalPosition(vec(j.at("p")));
            audio::AudioReverbZone& zone = e.add<audio::AudioReverbZone>();
            zone.preset = audio::ReverbPreset::Custom;
            zone.min_distance = j.at("cerca").get<float>();
            zone.max_distance = j.at("lejos").get<float>();
            zone.room_size = j.at("sala").get<float>();
            zone.damping = j.at("apaga").get<float>();
            zone.level = j.at("nivel").get<float>();
        }
    }
}

void ShooterKit::objective(const Objective& o) {
    ecs::Entity root = b.world.findByName("Objetivos");
    if (!root.valid()) root = b.world.create("Objetivos");
    ecs::Entity e = b.world.create(o.name, root);
    e.setLocalPosition(o.position);
    Builder::attach(e, "Objetivo.cpp",
                    {{"orden", Builder::number(o.order)},
                     {"tipo", Builder::number(o.type)},
                     {"texto", Builder::text(o.text)},
                     {"aviso", Builder::text(o.prompt)},
                     {"radio", Builder::number(o.radius)},
                     {"segundos", Builder::number(o.seconds)},
                     {"oleada", Builder::number(o.wave)}});
    if (o.type == Objective::kUse && o.siren) {
        ecs::Entity siren = sound("sirena", "Sirena", e, 0.55f, true);
        audio::AudioSource& s = siren.get<audio::AudioSource>();
        s.play_on_awake = false;
        s.min_distance = 6.0f;
        s.max_distance = 60.0f;
    }
}

}  // namespace cramion::editor::templates
