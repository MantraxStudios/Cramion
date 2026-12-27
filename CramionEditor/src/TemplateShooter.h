#ifndef CRAMION_EDITOR_TEMPLATE_SHOOTER_H
#define CRAMION_EDITOR_TEMPLATE_SHOOTER_H

// Lo comun de las dos plantillas de accion (TemplateFps.cpp y TemplateTps.cpp).
// Las dos salen de tres carpetas de recursos:
//
//   plantillas/accion   lo que comparten: los soldados enemigos y sus clips, el
//                       fusil, los objetos de los niveles, sonidos, efectos,
//                       interfaz y los scripts del juego (Enemigo, Partida...).
//   plantillas/fps|tps  lo suyo: brazos en primera persona o el protagonista,
//                       el nivel (nivel.json y su obra) y los scripts del
//                       jugador.
//
// El proyecto que se crea es autonomo: se copia dentro todo lo que usa, y de lo
// compartido solo lo que usa.
//
// Los niveles no se colocan en C++: los hacen los programas de tools/plantillas
// (nivel_fps.py, nivel_tps.py), que escriben la geometria y nivel.json con los
// objetos, materiales, luces, calcomanias, coberturas y rutas. Aqui se convierte
// en entidades normales de una escena, que despues se editan como cualquiera.

#include "TemplateBuilder.h"

#include <CramionCore/asset/AssetDatabase.h>
#include <CramionCore/asset/AssetManager.h>

#include <map>
#include <set>

namespace cramion::editor::templates {

// Capas de la fisica de las plantillas de accion (ProjectSettings/Physics.json).
enum ShooterLayer : int { kLayerPlayer = 6, kLayerEnemy = 7, kLayerWeapon = 8, kLayerGlass = 9, kLayerProp = 10, kLayerRagdoll = 11 };

class ShooterKit {
public:
    ShooterKit(Builder& builder, std::string id);

    // Copia los recursos y los scripts, y apunta los UUID de lo copiado.
    void copyAssets();
    // Un asset del proyecto por su ruta dentro de Assets. Lanza si no esta.
    assets::AssetRef asset(const std::string& relative) const;
    bool has(const std::string& relative) const { return assets_.contains(relative); }

    // Un modelo de una pieza en una entidad (sin colisionador).
    ecs::Entity model(const std::string& relative, const std::string& name, ecs::Entity parent = {});
    // Un modelo con esqueleto: la entidad lleva el MeshRenderer y el Animator.
    ecs::Entity skinned(const std::string& relative, const std::string& name, const assets::AssetRef& controller,
                        ecs::Entity parent = {});

    // nivel.json: ambiente, materiales, obra, objetos, luces, calcomanias y sondas.
    void level();
    const nlohmann::json& data() const { return level_; }
    static Vec3 vec(const nlohmann::json& j) { return Vec3{j[0].get<float>(), j[1].get<float>(), j[2].get<float>()}; }
    // El punto con nombre de nivel.json (inicio, salida...).
    const nlohmann::json& point(const std::string& name) const;

    // Etiquetas y capas del proyecto.
    void projectSettings();

    // --- Lo que se juega (TemplateShooterGame.cpp) ---
    assets::AssetRef soldierController();                        // Animaciones/Soldado.cranimator
    assets::AssetRef armsController(const std::string& name);    // Animaciones/<name>.cranimator
    // Un soldado con el fusil en las manos (enemigos y protagonista).
    ecs::Entity soldier(const std::string& model_path, const std::string& name);
    // Las variantes del fogonazo y su luz en la boca de un arma ("Fogonazo <suffix>1", "Luz <suffix>").
    void muzzle(ecs::Entity at, const std::string& suffix, int variants, float scale, std::uint32_t render_layers);
    void enemies();   // sus prefabs y uno por cada ruta de nivel.json
    void effects();   // particulas, marcas, trazadoras y vainas
    // "Juego" (Partida.cpp), coberturas, refuerzos, recogibles y sonido ambiente de nivel.json.
    void game(const std::string& title, const std::string& place);
    struct Objective {
        enum Type { kReach = 0, kUse = 1, kClear = 2 };
        std::string name;
        int order = 1;
        Type type = kReach;
        std::string text, prompt;
        Vec3 position{};
        float radius = 2.0f, seconds = 0.0f;
        int wave = 0;
        bool siren = false;
    };
    void objective(const Objective& o);

    // --- Interfaz (TemplateShooterUi.cpp) ---
    void hud();
    void menu(const std::string& title, const std::vector<std::pair<std::string, std::string>>& controls);

    Builder& b;
    const std::string id;

private:
    struct ModelFacts {
        Vec3 min{}, max{};
        std::vector<std::string> slots;     // nombre de cada material
        std::vector<int> node_parts;        // pieza de cada nodo (-1 = ninguna)
        std::vector<std::string> node_names;
    };
    const ModelFacts& facts(const std::string& relative);
    void enemyPrefabs();
    ecs::Entity sound(const std::string& clip_name, const std::string& name, ecs::Entity parent, float volume, bool spatial);
    assets::AssetRef glowMaterial(const std::string& name, const std::string& texture, const Vec3& color, float intensity);
    // Un asset creado aqui (controlador, prefab, efecto, material).
    assets::AssetRef registerAsset(const std::string& relative, const Uuid& uuid, assets::AssetType type);
    void environment();
    void levelMaterials();
    void shell();
    void props();
    void lights();
    void decals();
    void probes();
    std::vector<assets::AssetRef> slotMaterials(const ModelFacts& f, const nlohmann::json& renames) const;

    nlohmann::json level_;
    std::map<std::string, assets::AssetRef> assets_;     // ruta en Assets -> asset
    std::map<std::string, assets::AssetRef> materials_;  // nombre en nivel.json -> .crmat
    std::map<std::string, ModelFacts> facts_;
};

}  // namespace cramion::editor::templates

#endif  // CRAMION_EDITOR_TEMPLATE_SHOOTER_H
