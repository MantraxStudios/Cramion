// Plantilla "Accion en tercera persona": Terminal Sur (ver TemplateShooter.h).

#include "TemplateShooter.h"

#include <CramionCore/audio/Audio.h>

namespace cramion::editor::templates {

namespace {

// El protagonista: la capsula la mueve su Character Controller y el cuerpo
// cuelga de ella (gira aparte). La camara va suelta: la lleva JugadorTps.cpp.
void player(ShooterKit& kit) {
    ecs::World& world = kit.b.world;
    const nlohmann::json& start = kit.point("Inicio");
    const Vec3 at = ShooterKit::vec(start.at("p"));
    ecs::Entity body = world.create("Jugador");
    body.setTag("Player");
    body.get<ecs::EntityInfo>().layer = kLayerPlayer;
    body.setLocalPosition(at);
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
    Builder::attach(body, "JugadorTps.cpp",
                    {{"andar", Builder::number(3.3)}, {"correr", Builder::number(5.6)}, {"agachado", Builder::number(1.6)}});

    ecs::Entity soldier = kit.soldier("Modelos/Personajes/Heroe.crdata", "Cuerpo");
    soldier.setParent(body);
    soldier.setLocalPosition(Vec3{});
    soldier.setLocalEulerDegrees(Vec3{});
    soldier.get<ecs::EntityInfo>().layer = kLayerPlayer;
    soldier.get<ecs::MeshRenderer>().receive_decals = false;
    soldier.add<ecs::Ragdoll>().mass = 84.0f;

    ecs::Entity camera = ecs::createCamera(world);
    camera.setLocalPosition(at + Vec3{0.46f, 1.6f, 2.45f});
    ecs::Camera& eye = camera.get<ecs::Camera>();
    eye.fov = 56.0f;
    eye.near_plane = 0.08f;
    eye.far_plane = 700.0f;
    camera.add<audio::AudioListener>();
}

void buildTps(project::ProjectInfo& project) {
    Builder b(project);
    b.world.setSceneUuid(Uuid::generate());
    ShooterKit kit(b, "tps");
    kit.copyAssets();
    kit.projectSettings();
    player(kit);
    kit.level();
    kit.effects();
    kit.enemies();
    kit.game("TERMINAL SUR", "Patio de contenedores  ·  19:25");
    using Objective = ShooterKit::Objective;
    for (int i = 1; i <= 3; ++i) {
        const nlohmann::json& point = kit.point("Generador " + std::to_string(i));
        kit.objective({.name = "Generador " + std::to_string(i),
                       .order = 1,
                       .type = Objective::kUse,
                       .text = "Apaga los tres generadores",
                       .prompt = "Mantén para apagar el generador",
                       .position = ShooterKit::vec(point.at("p")),
                       .radius = point.at("radio").get<float>(),
                       .seconds = 4.0f,
                       .wave = i == 1 ? 1 : 0});
    }
    kit.objective({.name = "Salida",
                   .order = 2,
                   .type = Objective::kReach,
                   .text = "Escapa por la verja norte",
                   .position = ShooterKit::vec(kit.point("Salida").at("p")),
                   .radius = kit.point("Salida").at("radio").get<float>(),
                   .wave = 2,
                   .siren = true});
    kit.hud();
    kit.menu("TERMINAL SUR", {{"W A S D", "Moverse"},
                              {"Mayús", "Correr"},
                              {"Ctrl  /  C", "Agacharse"},
                              {"Espacio", "Saltar"},
                              {"Alt izquierdo", "Voltereta"},
                              {"F", "Cubrirse; apuntando, asomarse"},
                              {"Clic izquierdo", "Disparar"},
                              {"Clic derecho", "Apuntar"},
                              {"Q", "Cambiar de hombro"},
                              {"R", "Recargar"},
                              {"B", "Automático o tiro a tiro"},
                              {"E", "Usar"},
                              {"Esc", "Pausa"}});
    b.graphics(60);
    b.save("Main");
}

}  // namespace

BuiltInTemplate tpsTemplate() {
    return {ProjectTemplate{"tps", "Acción en tercera persona", "Integradas",
                            "Un patio de contenedores al atardecer: un soldado animado con cámara al hombro, coberturas, voltereta "
                            "y tres generadores que apagar antes de salir.",
                            {"Cámara al hombro que no atraviesa paredes", "Piernas y torso por separado, con IK", "Coberturas, enemigos con NavMesh e interfaz"},
                            rgba(196, 92, 48), TemplateArt::Photo, {}},
            buildTps};
}

}  // namespace cramion::editor::templates
