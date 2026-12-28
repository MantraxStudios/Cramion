#ifndef CRAMION_EDITOR_TEMPLATE_CAR_H
#define CRAMION_EDITOR_TEMPLATE_CAR_H

// Lo que comparten las dos partes de la plantilla del coche: TemplateCar.cpp
// (modelos, materiales, fisica y escenas) y TemplateCarUi.cpp (su interfaz).

#include "TemplateBuilder.h"

namespace cramion::editor::templates {

// A que objeto avisa cada boton: el que lleva el script que hace el trabajo.
struct CarUiTargets {
    bool studio = false;
    ecs::Entity camera;  // Camara.cpp
    ecs::Entity look;    // Aspecto.cpp
    ecs::Entity lights;  // Luces.cpp
    ecs::Entity stage;   // Estudio.cpp (solo en el estudio)
    ecs::Entity sun;     // Cielo.cpp (solo en la carretera)
};

void carInterface(Builder& b, const CarUiTargets& targets);

// La pantalla del cuadro de instrumentos, dentro del coche (la mueve
// Instrumentos.cpp). `parent`, en el origen del coche.
void carCluster(Builder& b, ecs::Entity parent);

inline std::string entityValue(ecs::Entity e) { return nlohmann::json{{"$uuid", e.uuid().toString()}}.dump(); }

}  // namespace cramion::editor::templates

#endif  // CRAMION_EDITOR_TEMPLATE_CAR_H
