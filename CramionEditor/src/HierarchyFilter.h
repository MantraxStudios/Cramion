#ifndef CRAMION_EDITOR_HIERARCHY_FILTER_H
#define CRAMION_EDITOR_HIERARCHY_FILTER_H

// Filtro de la Jerarquia (ROADMAP 3.4): el texto del buscador con prefijos,
// como el de Unity, y una cache de lo que cumple.
//
//   arbol            nombre que contiene "arbol" (sin mayusculas ni tildes)
//   t:Light          con un componente cuyo nombre (Light) o etiqueta (Luz)
//                    contiene el texto: t:luz, t:rigid, t:"Mesh Renderer"
//   l:3  l:Agua      en la capa 3, o en la capa cuyo nombre contiene "agua"
//   p:Casa  p:       instancias (su raiz) del prefab cuyo nombre contiene
//                    "casa"; p: solo, de cualquier prefab
//   -t:Camera        el guion delante niega el termino
//   "Luz azul"       entre comillas, con espacios
//
// Todos los terminos se cumplen a la vez (Y). Antes cada frame se pasaba a
// minusculas el nombre de todas las entidades; ahora el resultado se guarda
// y solo se rehace si cambia el texto, la estructura del mundo
// (World::structureVersion: crear, borrar, emparentar, anadir o quitar
// componentes) o cada `refresh_seconds` (renombrar o cambiar de capa no
// cambian la estructura).

#include <CramionCore/Uuid.h>
#include <CramionCore/ecs/World.h>

#include <chrono>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace cramion::editor::hierarchy {

struct Term {
    enum class Kind { Name, Component, Layer, Prefab };
    Kind kind = Kind::Name;
    std::string value;  // plegado (console::foldForSearch); vacio vale en p:
    bool negate = false;
};

struct Query {
    std::vector<Term> terms;
    bool empty() const { return terms.empty(); }
};

// Lee el texto del buscador. Lo que no lleva prefijo conocido es nombre.
Query parse(std::string_view text);

// Lo que el filtro mira de una entidad (para probarlo sin un mundo).
struct Candidate {
    std::string_view name;                     // plegado
    std::vector<std::string_view> components;  // nombres y etiquetas, plegados
    int layer = 0;
    std::string_view layer_name;   // plegado
    bool prefab_root = false;      // raiz de una instancia de prefab
    std::string_view prefab_name;  // plegado
};
bool matches(const Query& query, const Candidate& candidate);

// El filtro sobre un mundo, con cache.
class Filter {
public:
    struct Context {
        // Nombre de la capa (vacio si no tiene); por defecto, ninguno.
        std::function<std::string(int)> layer_name;
        // Nombre del prefab de un UUID de asset (vacio si no se sabe).
        std::function<std::string(const Uuid&)> prefab_name;
        // Las que no salen nunca (ayudantes del escenario de un prefab...).
        std::function<bool(const ecs::Entity&)> hidden;
    };

    // Rehace la lista si hace falta (texto, estructura o tiempo); devuelve si
    // la rehizo. `force`: rehacer ya (p. ej. tras deshacer).
    bool update(const ecs::World& world, std::string_view text, const Context& context, bool force = false);
    // Las entidades que cumplen, en el orden de la Jerarquia (en profundidad).
    const std::vector<entt::entity>& results() const { return results_; }
    void invalidate() { valid_ = false; }

    // Rehacer cada tanto aunque no cambie la estructura (renombrar, capas).
    double refresh_seconds = 1.0;

private:
    void evaluate(const ecs::World& world, const Context& context);

    std::string text_;
    Query query_;
    std::uint64_t structure_ = 0;
    const ecs::World* world_ = nullptr;
    std::chrono::steady_clock::time_point when_{};
    bool valid_ = false;
    std::vector<entt::entity> results_;
};

}  // namespace cramion::editor::hierarchy

#endif  // CRAMION_EDITOR_HIERARCHY_FILTER_H
