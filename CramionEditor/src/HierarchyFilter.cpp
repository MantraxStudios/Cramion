// Filtro de la Jerarquia (ver HierarchyFilter.h).

#include "HierarchyFilter.h"

#include "ConsoleModel.h"  // foldForSearch

#include <CramionCore/ecs/Prefab.h>
#include <CramionCore/ecs/Reflection.h>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <system_error>
#include <unordered_map>

namespace cramion::editor::hierarchy {

using console::containsFolded;
using console::foldForSearch;

namespace {

// Partes del texto separadas por espacios; las comillas juntan ("Luz azul",
// t:"Mesh Renderer"). Las comillas no quedan en la parte.
std::vector<std::string> tokens(std::string_view text) {
    std::vector<std::string> out;
    std::string current;
    bool quoted = false;
    bool any = false;
    for (const char c : text) {
        if (c == '"') {
            quoted = !quoted;
            any = true;
            continue;
        }
        if (!quoted && std::isspace(static_cast<unsigned char>(c))) {
            if (any) out.push_back(std::move(current));
            current.clear();
            any = false;
            continue;
        }
        current.push_back(c);
        any = true;
    }
    if (any) out.push_back(std::move(current));
    return out;
}

bool allDigits(std::string_view s) {
    return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) { return std::isdigit(static_cast<unsigned char>(c)); });
}

// Si la entidad entra: todos los terminos (los negados, al reves).
template <typename Test>
bool combineTerms(const Query& query, Test&& test) {
    for (const Term& term : query.terms) {
        if (test(term) == term.negate) return false;
    }
    return true;
}

bool layerMatches(const Term& term, int layer, std::string_view layer_name) {
    if (allDigits(term.value)) {
        // El numero de la capa (uno que no cabe en un int no es ninguna: con
        // std::atoi se desbordaba).
        int wanted = 0;
        const char* end = term.value.data() + term.value.size();
        const auto [last, error] = std::from_chars(term.value.data(), end, wanted);
        return error == std::errc{} && last == end && layer == wanted;
    }
    return !layer_name.empty() && containsFolded(layer_name, term.value);
}

bool prefabMatches(const Term& term, bool prefab_root, std::string_view prefab_name) {
    return prefab_root && (term.value.empty() || containsFolded(prefab_name, term.value));
}

}  // namespace

Query parse(std::string_view text) {
    Query query;
    for (std::string token : tokens(text)) {
        Term term;
        std::string_view t = token;
        if (t == "-") continue;  // a medio escribir
        if (t.size() > 1 && t.front() == '-') {
            term.negate = true;
            t.remove_prefix(1);
        }
        if (t.size() >= 2 && t[1] == ':') {
            const char p = static_cast<char>(std::tolower(static_cast<unsigned char>(t[0])));
            if (p == 't') term.kind = Term::Kind::Component;
            else if (p == 'l') term.kind = Term::Kind::Layer;
            else if (p == 'p') term.kind = Term::Kind::Prefab;
            if (term.kind != Term::Kind::Name) t.remove_prefix(2);
        }
        term.value = foldForSearch(t);
        // A medio escribir ("t:", "-") no filtra nada; "p:" solo, si (cualquier prefab).
        if (term.value.empty() && term.kind != Term::Kind::Prefab) continue;
        query.terms.push_back(std::move(term));
    }
    return query;
}

bool matches(const Query& query, const Candidate& c) {
    return combineTerms(query, [&](const Term& term) {
        switch (term.kind) {
            case Term::Kind::Name: return containsFolded(c.name, term.value);
            case Term::Kind::Component:
                return std::any_of(c.components.begin(), c.components.end(),
                                   [&](std::string_view comp) { return containsFolded(comp, term.value); });
            case Term::Kind::Layer: return layerMatches(term, c.layer, c.layer_name);
            case Term::Kind::Prefab: return prefabMatches(term, c.prefab_root, c.prefab_name);
        }
        return false;
    });
}

bool Filter::update(const ecs::World& world, std::string_view text, const Context& context, bool force) {
    const auto now = std::chrono::steady_clock::now();
    const bool text_changed = text != text_;
    bool need = force || !valid_ || text_changed || &world != world_ || world.structureVersion() != structure_;
    if (!need && refresh_seconds > 0.0) {
        need = std::chrono::duration<double>(now - when_).count() >= refresh_seconds;
    }
    if (!need) return false;
    if (text_changed || !valid_) {
        text_ = std::string(text);
        query_ = parse(text_);
    }
    world_ = &world;
    structure_ = world.structureVersion();
    valid_ = true;
    evaluate(world, context);
    // Un mundo enorme: no rehacer por tiempo mas a menudo que ~20 veces lo que cuesta.
    const double cost = std::chrono::duration<double>(std::chrono::steady_clock::now() - now).count();
    when_ = now + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                      std::chrono::duration<double>(std::max(0.0, cost * 20.0 - refresh_seconds)));
    return true;
}

void Filter::evaluate(const ecs::World& world, const Context& context) {
    results_.clear();
    if (query_.empty()) return;

    // Los tipos de componente de cada termino t: (por su nombre o su etiqueta).
    const ecs::ComponentRegistry& registry = ecs::ComponentRegistry::instance();
    std::vector<std::vector<const entt::sparse_set*>> pools(query_.terms.size());
    bool needs_name = false;
    bool needs_layer_name = false;
    for (std::size_t i = 0; i < query_.terms.size(); ++i) {
        const Term& term = query_.terms[i];
        if (term.kind == Term::Kind::Name) needs_name = true;
        if (term.kind == Term::Kind::Layer && !allDigits(term.value)) needs_layer_name = true;
        if (term.kind != Term::Kind::Component) continue;
        for (const ecs::ComponentType& type : registry.types()) {
            if (!containsFolded(foldForSearch(type.name), term.value) && !containsFolded(foldForSearch(type.label), term.value)) continue;
            if (type.pool == nullptr) continue;
            if (const entt::sparse_set* pool = type.pool(world)) pools[i].push_back(pool);
        }
    }
    // Nombres de capas y de prefabs: una vez por valor, no por entidad.
    std::unordered_map<int, std::string> layer_names;
    std::unordered_map<Uuid, std::string> prefab_names;
    const auto layerName = [&](int layer) -> const std::string& {
        auto it = layer_names.find(layer);
        if (it == layer_names.end()) {
            it = layer_names.emplace(layer, context.layer_name ? foldForSearch(context.layer_name(layer)) : std::string()).first;
        }
        return it->second;
    };
    const auto prefabName = [&](const Uuid& uuid) -> const std::string& {
        auto it = prefab_names.find(uuid);
        if (it == prefab_names.end()) {
            it = prefab_names.emplace(uuid, context.prefab_name ? foldForSearch(context.prefab_name(uuid)) : std::string()).first;
        }
        return it->second;
    };

    std::string name;
    world.forEachDepthFirst([&](ecs::Entity e) {
        const ecs::EntityInfo* info = e.tryGet<ecs::EntityInfo>();
        if (info != nullptr && info->transient) return;
        if (context.hidden && context.hidden(e)) return;
        if (needs_name) name = foldForSearch(e.name());
        const entt::entity handle = e.handle();
        const bool ok = combineTerms(query_, [&](const Term& term) {
            switch (term.kind) {
                case Term::Kind::Name: return containsFolded(name, term.value);
                case Term::Kind::Component: {
                    const std::size_t index = static_cast<std::size_t>(&term - query_.terms.data());
                    const auto& list = pools[index];
                    return std::any_of(list.begin(), list.end(), [&](const entt::sparse_set* pool) { return pool->contains(handle); });
                }
                case Term::Kind::Layer: {
                    const int layer = info != nullptr ? info->layer : 0;
                    return layerMatches(term, layer, needs_layer_name ? std::string_view(layerName(layer)) : std::string_view());
                }
                case Term::Kind::Prefab: {
                    const ecs::PrefabInstance* instance = e.tryGet<ecs::PrefabInstance>();
                    if (instance == nullptr) return false;
                    return prefabMatches(term, true, term.value.empty() ? std::string_view() : std::string_view(prefabName(instance->prefab.uuid)));
                }
            }
            return false;
        });
        if (ok) results_.push_back(handle);
    });
}

}  // namespace cramion::editor::hierarchy
