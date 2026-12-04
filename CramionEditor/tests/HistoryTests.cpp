// Pruebas del historial de deshacer por diferencias (EditorHistory.h, consola,
// sin GPU): cambiar un componente, anadir y quitar componentes, borrar y
// recrear con hijos y UUID, reordenar hermanos, cambiar de padre, el texto de
// la escena armado con los registros, el origen flotante y un mundo grande en
// paralelo (solo lo tocado entra en el paso). Cada deshacer se compara con
// serializeWorld del mundo de antes. Devuelve 0 si todo va.

#include "EditorHistory.h"

#include "CramionCore/ecs/Blueprint.h"
#include "CramionCore/ecs/Components.h"
#include "CramionCore/ecs/Prefab.h"
#include "CramionCore/ecs/SceneSerializer.h"
#include "CramionCore/ecs/World.h"
#include "CramionCore/jobs/JobSystem.h"
#include "CramionCore/physics/PhysicsComponents.h"
#include "CramionCore/scripting/Scripting.h"
#include "CramionCore/scripting/VisualScript.h"

#include <chrono>
#include <cstdio>
#include <optional>
#include <string>

using namespace cramion;
using core::Vec3;
using editor::UndoHistory;

namespace {

int failures = 0;
int checks = 0;

void check(bool condition, const char* what) {
    ++checks;
    std::printf("  %s %s\n", condition ? "OK   " : "FALLO", what);
    if (!condition) ++failures;
}

std::string uuidAt(ecs::World& world, std::size_t root_index) {
    return world.wrap(world.roots()[root_index]).uuid().toString();
}

void basics(bool parallel) {
    std::printf("Pasos basicos (%s)\n", parallel ? "en paralelo" : "en un hilo");
    jobs::setWorkerCount(parallel ? 4 : 0);
    ecs::World world;
    world.setSceneName("Pruebas");
    ecs::Entity a = world.create("A");
    a.setLocalPosition(Vec3{1.0f, 2.0f, 3.0f});
    ecs::Entity b = world.create("B");
    ecs::Entity b1 = world.create("B1", b);
    world.create("B2", b);
    ecs::Entity c = world.create("C");
    c.add<physics::BoxCollider>().size = Vec3{2.0f, 1.0f, 1.0f};

    UndoHistory history;
    history.reset(world);
    const std::string s0 = ecs::serializeWorld(world);
    check(!history.commit(world), "sin cambios no hay paso");
    check(!history.canUndo(), "historial vacio");

    // 1. Un campo del Transform.
    a.setLocalPosition(Vec3{5.0f, 0.0f, 0.0f});
    check(history.commit(world), "mover A es un paso");
    check(history.lastStats().recorded == 1, "solo A en el paso");
    const std::string s1 = ecs::serializeWorld(world);
    const entt::entity c_handle = c.handle();
    check(history.undo(world), "deshacer");
    check(ecs::serializeWorld(world) == s0, "deshacer deja el mundo como antes");
    check(world.find(c.uuid()).handle() == c_handle, "lo no tocado conserva su entidad");
    check(history.redo(world), "rehacer");
    check(ecs::serializeWorld(world) == s1, "rehacer deja el mundo como despues");

    // 2. Un componente nuevo y luego uno de sus campos.
    a.add<ecs::Light>().intensity = 3.0f;
    check(history.commit(world), "anadir Light es un paso");
    const std::string s2 = ecs::serializeWorld(world);
    a.get<ecs::Light>().intensity = 7.0f;  // escritura directa, sin avisar a nadie
    check(history.commit(world), "cambiar un campo sin avisar tambien se ve");
    check(history.undo(world), "deshacer el campo");
    check(ecs::serializeWorld(world) == s2, "intensidad de antes");
    check(history.undo(world), "deshacer el componente");
    check(!a.has<ecs::Light>(), "sin Light");
    check(ecs::serializeWorld(world) == s1, "mundo de antes del componente");
    check(history.redo(world) && history.redo(world), "rehacer los dos");
    check(a.has<ecs::Light>() && a.get<ecs::Light>().intensity == 7.0f, "Light con 7");

    // 3. Borrar un padre con hijos y recrearlo.
    const std::string before_delete = ecs::serializeWorld(world);
    const Uuid b_uuid = b.uuid();
    const Uuid b1_uuid = b1.uuid();
    world.destroy(b);
    check(history.commit(world), "borrar B es un paso");
    check(!world.find(b_uuid).valid(), "B ya no esta");
    check(history.undo(world), "deshacer el borrado");
    const ecs::Entity b_again = world.find(b_uuid);
    const ecs::Entity b1_again = world.find(b1_uuid);
    check(b_again.valid() && b1_again.valid(), "B y B1 vuelven con su UUID");
    check(b1_again.valid() && b1_again.parent() == b_again, "B1 sigue colgando de B");
    check(uuidAt(world, 1) == b_uuid.toString(), "B vuelve a su sitio entre las raices");
    check(ecs::serializeWorld(world) == before_delete, "el mundo queda igual que antes de borrar");
    check(history.redo(world), "rehacer el borrado");
    check(!world.find(b_uuid).valid() && !world.find(b1_uuid).valid(), "B y sus hijos se van otra vez");
    check(history.undo(world), "y deshacer otra vez");

    // 4. Orden de hermanos y cambio de padre.
    const std::string before_order = ecs::serializeWorld(world);
    world.find(b1_uuid).setSiblingIndex(1);
    check(history.commit(world), "reordenar es un paso");
    check(history.undo(world), "deshacer el orden");
    check(ecs::serializeWorld(world) == before_order, "orden de antes");
    world.find(b1_uuid).setParent(world.find(c.uuid()), false);
    check(history.commit(world), "cambiar de padre es un paso");
    check(history.undo(world), "deshacer el cambio de padre");
    check(ecs::serializeWorld(world) == before_order, "padre de antes");
    check(history.redo(world), "rehacer el cambio de padre");
    check(world.find(b1_uuid).parent() == world.find(c.uuid()), "B1 bajo C");
    check(history.undo(world), "deshacer otra vez");

    // 5. El texto de la escena con los registros (Play, pestanas).
    const std::string text = history.sceneText(world);
    ecs::World copy;
    check(ecs::deserializeWorld(copy, text), "el texto armado se lee");
    check(ecs::serializeWorld(copy) == ecs::serializeWorld(world), "y es el mismo mundo");

    // 6. Una accion nueva tira lo que se podia rehacer.
    check(history.canRedo(), "hay algo que rehacer");
    a.setLocalPosition(Vec3{9.0f, 9.0f, 9.0f});
    check(history.commit(world), "accion nueva");
    check(!history.canRedo(), "ya no se puede rehacer");

    // 7. Tope de pasos.
    for (int i = 0; i < 10; ++i) {
        a.setLocalPosition(Vec3{static_cast<float>(i), 0.0f, 0.0f});
        history.commit(world);
    }
    const std::size_t dropped = history.trim(4, ~std::size_t{0});
    check(history.undoCount() == 4 && dropped > 0, "trim deja 4 pasos");
}

void floatingOrigin() {
    std::printf("Origen flotante\n");
    jobs::setWorkerCount(0);
    ecs::World world;
    ecs::Entity a = world.create("A");
    a.setLocalPosition(Vec3{100.0f, 0.0f, 0.0f});
    UndoHistory history;
    history.reset(world);
    a.setLocalPosition(Vec3{110.0f, 0.0f, 0.0f});
    check(history.commit(world), "mover A");
    // El origen se desplaza 100 m (las raices bajan 100 m) sin ser un paso.
    world.shiftOrigin(Vec3{100.0f, 0.0f, 0.0f});
    history.sync(world);
    check(history.undoCount() == 1, "el origen no es un paso");
    check(history.undo(world), "deshacer con el origen movido");
    const Vec3 p = a.localPosition();
    check(p.x > -0.01f && p.x < 0.01f, "A vuelve a 100 m del mundo (0 del origen nuevo)");
}

void large() {
    std::printf("Mundo grande\n");
    jobs::setWorkerCount(-1);
    ecs::World world;
    constexpr int kCount = 10000;
    std::vector<ecs::Entity> entities;
    entities.reserve(kCount);
    for (int i = 0; i < kCount; ++i) {
        ecs::Entity e = world.create("E" + std::to_string(i), i % 10 == 0 || entities.empty() ? ecs::Entity{} : entities.back());
        e.setLocalPosition(Vec3{static_cast<float>(i), 0.0f, 0.0f});
        if (i % 3 == 0) e.add<physics::BoxCollider>();
        if (i % 7 == 0) e.add<ecs::Light>();
        entities.push_back(e);
    }
    UndoHistory history;
    history.reset(world);
    entities[5000].setLocalPosition(Vec3{-1.0f, -1.0f, -1.0f});
    const auto start = std::chrono::steady_clock::now();
    check(history.commit(world), "un cambio entre 10000");
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    std::printf("    paso con %d entidades: %.2f ms (%zu en el paso)\n", kCount, ms, history.lastStats().recorded);
    check(history.lastStats().recorded == 1, "solo una entidad en el paso");
    const auto undo_start = std::chrono::steady_clock::now();
    check(history.undo(world), "deshacer");
    const double undo_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - undo_start).count();
    std::printf("    deshacer: %.2f ms\n", undo_ms);
    check(entities[5000].localPosition().x == 5000.0f, "posicion de antes");
}

// Celdas del World Partition en el editor (absorb): lo que entra y sale no es
// un paso, solo se miran las entidades nuevas y lo demas sigue pendiente.
void absorbCells() {
    std::printf("Celdas que entran y salen (absorb)\n");
    jobs::setWorkerCount(0);
    ecs::World world;
    ecs::Entity a = world.create("A");
    ecs::Entity old_cell = world.create("Celda que sale");
    world.create("Pieza vieja", old_cell);
    for (int i = 0; i < 200; ++i) world.create("E" + std::to_string(i));
    UndoHistory history;
    history.reset(world);
    a.setLocalPosition(Vec3{1.0f, 0.0f, 0.0f});
    check(history.commit(world), "mover A");
    // Un cambio aun sin paso (un script, una herramienta)...
    a.setLocalPosition(Vec3{2.0f, 0.0f, 0.0f});
    // ... y entra una celda (una raiz con un hijo) y sale otra (como
    // WorldPartitionSystem::destroyLater: inactiva, transitoria y sin UUID).
    ecs::Entity cell = world.create("Celda que entra");
    world.create("Pieza nueva", cell).setLocalPosition(Vec3{0.0f, 1.0f, 0.0f});
    const Uuid old_uuid = old_cell.uuid();
    old_cell.setActive(false);
    world.registry().get<ecs::EntityInfo>(old_cell.handle()).transient = true;
    world.releaseUuids(old_cell);
    const std::size_t steps = history.undoCount();
    history.absorb(world);
    std::printf("    absorber: %.3f ms, %zu entidades miradas de %zu\n", history.lastStats().ms, history.lastStats().changed,
                history.lastStats().entities);
    check(history.lastStats().changed == 2, "solo se miran las 2 entidades nuevas (no las 202 de siempre)");
    check(history.lastStats().recorded == 4, "2 nuevas y 2 que salieron");
    check(history.undoCount() == steps, "lo que entro y salio no es un paso");
    check(history.commit(world) && history.lastStats().changed == 1 && history.lastStats().recorded == 1,
          "el cambio de A sigue pendiente: su paso, solo con A (las huellas de lo nuevo, como las de hashAll)");
    check(!history.commit(world), "nada mas pendiente");
    // Borrar lo que ya salio (pumpDestroys) no es un paso.
    world.destroy(old_cell);
    check(!history.commit(world), "borrar lo que ya salio no es un paso");
    // Lo que entro se edita y se deshace (su registro es el bueno).
    cell.setLocalPosition(Vec3{0.0f, 5.0f, 0.0f});
    check(history.commit(world), "mover la celda que entro");
    check(history.undo(world) && cell.localPosition().y == 0.0f, "deshacer la celda que entro");
    check(history.undo(world) && history.undo(world) && a.localPosition().x == 0.0f, "deshacer los dos pasos de A");
    check(world.find(cell.uuid()).valid(), "la celda que entro sigue (no era un paso)");
    check(!world.find(old_uuid).valid(), "la que salio no vuelve");
    ecs::World copy;
    check(ecs::deserializeWorld(copy, history.sceneText(world)) && ecs::serializeWorld(copy) == ecs::serializeWorld(world),
          "el texto de la instantanea es el del mundo");

    // Con el origen flotante movido, absorb hace sync (los registros de las
    // raices son de otro origen).
    world.shiftOrigin(Vec3{50.0f, 0.0f, 0.0f});
    world.create("Otra celda");
    history.absorb(world);
    check(history.lastStats().changed > 2, "origen movido: todas las huellas (como sync)");
    check(!history.commit(world), "y sin paso");

    // Un mundo grande: 100 entidades nuevas entre 10000.
    jobs::setWorkerCount(-1);
    ecs::World big;
    for (int i = 0; i < 10000; ++i) {
        ecs::Entity e = big.create("E" + std::to_string(i));
        if (i % 3 == 0) e.add<physics::BoxCollider>();
    }
    UndoHistory big_history;
    big_history.reset(big);
    ecs::Entity big_cell = big.create("Celda");
    for (int i = 0; i < 99; ++i) big.create("P" + std::to_string(i), big_cell).add<physics::BoxCollider>();
    big_history.absorb(big);
    std::printf("    absorber 100 entre 10000: %.2f ms\n", big_history.lastStats().ms);
    check(big_history.lastStats().changed == 100, "solo las 100 nuevas");
    big.create("Otra").add<physics::BoxCollider>();
    const auto sync_start = std::chrono::steady_clock::now();
    big_history.sync(big);
    const double sync_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - sync_start).count();
    std::printf("    sync de 1 entre 10101 (todas las huellas): %.2f ms\n", sync_ms);
    check(!big_history.commit(big), "tras absorber, nada pendiente");
}

// Renombrar un Blueprint: su Event Graph cambia de ruta y deshacer (en esta
// pestana y en las demas) no vuelve a la vieja.
void rewriteGraphPath() {
    std::printf("Renombrar un Blueprint (rewriteRecords)\n");
    jobs::setWorkerCount(0);
    const std::string old_graph = "Blueprints/Puerta.crgraph";
    const std::string new_graph = "Blueprints/Porton.crgraph";
    ecs::World world;
    ecs::Entity a = world.create("A");
    a.add<vscript::VisualScript>().graph = old_graph;
    ecs::Entity b = world.create("B");
    b.add<vscript::VisualScript>().graph = old_graph;
    world.create("C");
    const Uuid a_uuid = a.uuid();
    const Uuid b_uuid = b.uuid();
    UndoHistory history;
    history.reset(world);
    a.setLocalPosition(Vec3{1.0f, 0.0f, 0.0f});
    check(history.commit(world), "mover A");
    world.destroy(b);
    check(history.commit(world), "borrar B");
    // Otra pestana: su mundo en texto y su historial, guardados (y el mundo
    // congelado al dar Play).
    std::string stashed = history.sceneText(world);
    UndoHistory::Frozen play = history.freeze(world);
    UndoHistory other = std::move(history);
    // Se renombra el Blueprint en otra pestana: el grafo se mueve.
    const auto rename = [&](const std::string& record) -> std::optional<std::string> {
        if (record.find("\"graph\"") == std::string::npos) return std::nullopt;
        std::string text = record;
        if (ecs::replaceGraphReferences(text, old_graph, new_graph) == 0) return std::nullopt;
        return text;
    };
    check(ecs::replaceGraphReferences(stashed, old_graph, new_graph) == 1, "el mundo guardado de la pestana (A)");
    check(other.rewriteRecords(rename, &play) == 3, "3 registros con la ruta vieja: A antes y despues de moverlo, y B");
    check(play.text().find(old_graph) == std::string::npos && play.text().find(new_graph) != std::string::npos,
          "el mundo congelado de Play, con la ruta nueva");
    // La pestana vuelve: su mundo del texto y su historial.
    ecs::deserializeWorld(world, stashed);
    history = std::move(other);
    check(!history.commit(world), "la ruta nueva no es un paso");
    check(history.undo(world), "deshacer borrar B");
    const ecs::Entity b2 = world.find(b_uuid);
    check(b2.valid() && b2.get<vscript::VisualScript>().graph == new_graph, "B vuelve con la ruta nueva");
    check(history.undo(world), "deshacer mover A");
    const ecs::Entity a2 = world.find(a_uuid);
    check(a2.valid() && a2.get<vscript::VisualScript>().graph == new_graph && a2.localPosition().x == 0.0f,
          "A en su sitio y con la ruta nueva");
    check(history.redo(world) && history.redo(world) && !world.find(b_uuid).valid(), "rehacer");
    check(history.rewriteRecords(rename) == 0, "otra vez: nada que cambiar");
}

}  // namespace

int main() {
    physics::registerPhysicsComponents();
    ecs::registerPrefabComponents();
    scripting::registerScriptComponents();
    basics(false);
    basics(true);
    floatingOrigin();
    large();
    absorbCells();
    rewriteGraphPath();
    jobs::shutdown();
    std::printf("%d comprobaciones, %d fallos\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
