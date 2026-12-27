// Plantilla "Accion en primera persona": Nave 7 (ver TemplateShooter.h).

#include "TemplateShooter.h"

#include <CramionCore/audio/Audio.h>

namespace cramion::editor::templates {

namespace {

constexpr std::uint32_t kWeaponLayer = 1u << kLayerWeapon;

// Los brazos con su arma, colgados de la camara. El punto "Boca" sigue al hueso
// del canon: ahi van el fogonazo y su luz.
void arms(ShooterKit& kit, ecs::Entity camera, const std::string& weapon, const std::string& model_path, float flash_scale) {
    ecs::Entity e = kit.skinned(model_path, "Brazos " + weapon, kit.armsController("Brazos " + weapon), camera);
    e.setLocalPosition(Vec3{0.1f, -0.13f, -0.3f});
    ecs::MeshRenderer& mesh = e.get<ecs::MeshRenderer>();
    mesh.render_layers = kWeaponLayer;
    mesh.cast_shadows = ecs::ShadowCasting::Off;
    mesh.receive_decals = false;
    ecs::Entity muzzle = kit.b.world.create("Boca " + weapon, e);
    muzzle.add<ecs::BoneSocket>().bone = "boca";
    kit.muzzle(muzzle, weapon + " ", 4, flash_scale, kWeaponLayer);
}

void player(ShooterKit& kit) {
    ecs::World& world = kit.b.world;
    const nlohmann::json& start = kit.point("Inicio");
    ecs::Entity body = world.create("Jugador");
    body.setTag("Player");
    body.get<ecs::EntityInfo>().layer = kLayerPlayer;
    body.setLocalPosition(ShooterKit::vec(start.at("p")));
    body.setLocalEulerDegrees(Vec3{0.0f, start.at("r").get<float>(), 0.0f});
    physics::CharacterController& c = body.add<physics::CharacterController>();
    c.height = 1.80f;
    c.radius = 0.30f;
    c.center = Vec3{0.0f, 0.90f, 0.0f};
    c.crouch_height = 1.20f;
    c.step_offset = 0.38f;
    c.movement = physics::CharacterMovement::Manual;
    c.keyboard = false;
    c.rotate_to_movement = false;
    c.push_strength = 120.0f;
    Builder::attach(body, "JugadorFps.cpp");

    ecs::Entity head = world.create("Cabeza", body);
    head.setLocalPosition(Vec3{0.0f, 1.66f, 0.0f});
    ecs::Entity camera = ecs::createCamera(world, head);
    camera.setLocalPosition(Vec3{});
    ecs::Camera& eye = camera.get<ecs::Camera>();
    eye.fov = 74.0f;
    eye.near_plane = 0.06f;
    eye.far_plane = 600.0f;
    eye.viewmodel_layers = kWeaponLayer;
    eye.viewmodel_fov = 52.0f;
    camera.add<audio::AudioListener>();
    arms(kit, camera, "fusil", "Modelos/Armas/BrazosFusil.crdata", 0.34f);
    arms(kit, camera, "pistola", "Modelos/Armas/BrazosPistola.crdata", 0.24f);
}

void buildFps(project::ProjectInfo& project) {
    Builder b(project);
    b.world.setSceneUuid(Uuid::generate());
    ShooterKit kit(b, "fps");
    kit.copyAssets();
    kit.projectSettings();
    player(kit);
    kit.level();
    kit.effects();
    kit.enemies();
    kit.game("NAVE 7", "Polígono del puerto  ·  07:40");
    using Objective = ShooterKit::Objective;
    kit.objective({.name = "Terminal",
                   .order = 1,
                   .type = Objective::kUse,
                   .text = "Llega a la sala de control y descarga los datos",
                   .prompt = "Mantén para descargar los datos",
                   .position = ShooterKit::vec(kit.point("Terminal").at("p")),
                   .radius = 1.9f,
                   .seconds = 8.0f,
                   .wave = 1,
                   .siren = true});
    kit.objective({.name = "Salida",
                   .order = 2,
                   .type = Objective::kReach,
                   .text = "Sal por la verja del patio",
                   .position = ShooterKit::vec(kit.point("Salida").at("p")),
                   .radius = kit.point("Salida").at("radio").get<float>(),
                   .wave = 2});
    kit.hud();
    kit.menu("NAVE 7", {{"W A S D", "Moverse"},
                        {"Mayús", "Correr"},
                        {"Ctrl  /  C", "Agacharse; corriendo, deslizarse"},
                        {"Espacio", "Saltar"},
                        {"Clic izquierdo", "Disparar"},
                        {"Clic derecho", "Apuntar"},
                        {"R", "Recargar"},
                        {"1  2  /  Rueda", "Cambiar de arma"},
                        {"B", "Automático o tiro a tiro"},
                        {"E", "Usar"},
                        {"Esc", "Pausa"}});
    b.graphics(60);
    b.save("Main");
}

}  // namespace

BuiltInTemplate fpsTemplate() {
    return {ProjectTemplate{"fps", "Acción en primera persona", "Integradas",
                            "Un asalto completo a una nave industrial: dos armas con mira, retroceso y recarga, enemigos que "
                            "patrullan, se cubren y flanquean, y un objetivo que cumplir.",
                            {"Fusil y pistola en primera persona", "Enemigos con NavMesh y coberturas", "Interfaz, objetivo y menú de pausa"},
                            rgba(214, 120, 42), TemplateArt::Photo, {}},
            buildFps};
}

}  // namespace cramion::editor::templates
