#ifndef CRAMION_CORE_ECS_WORLD_H
#define CRAMION_CORE_ECS_WORLD_H

// El mundo de una escena: un entt::registry (ECS por sparse sets: cada tipo
// de componente en su propio pool contiguo, sin reservas sueltas por
// entidad) con la capa de Unity encima: UUID, nombre, activo, jerarquia
// ordenada y Transform con matrices en cache.

#include "CramionCore/Uuid.h"
#include "CramionCore/ecs/Components.h"
#include "CramionCore/ecs/Reflection.h"

#include <entt/entity/registry.hpp>

#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace cramion::ecs {

class World;

// Asa ligera a una entidad (se copia por valor). Invalida si la entidad se
// destruye: comprobar valid() antes de usar una guardada.
class Entity {
public:
    Entity() = default;
    Entity(entt::entity handle, World* world) : handle_(handle), world_(world) {}

    bool valid() const;
    explicit operator bool() const { return valid(); }
    entt::entity handle() const { return handle_; }
    World* world() const { return world_; }

    const Uuid& uuid() const;
    const std::string& name() const;
    void setName(std::string name);

    // Tag (como el de Unity; ver Tags.h). Vacio = "Untagged".
    const std::string& tag() const;
    void setTag(std::string tag);
    bool compareTag(std::string_view tag) const;

    bool activeSelf() const;
    bool activeInHierarchy() const;
    void setActive(bool active);

    // --- Jerarquia ---
    Entity parent() const;
    const std::vector<entt::entity>& children() const;
    std::size_t childCount() const { return children().size(); }
    Entity child(std::size_t index) const;
    // Emparenta (Entity{} = raiz). keep_world: conserva la posicion en el
    // mundo (como arrastrar en la Jerarquia de Unity). `index` = posicion
    // entre los hermanos (-1 = al final). Falla si crearia un ciclo.
    bool setParent(Entity parent, bool keep_world = true, int index = -1);
    int siblingIndex() const;
    void setSiblingIndex(int index);
    bool isAncestorOf(Entity other) const;

    // --- Componentes ---
    template <typename T, typename... Args>
    T& add(Args&&... args);
    template <typename T>
    T& get() const;
    template <typename T>
    T* tryGet() const;
    template <typename T>
    bool has() const;
    template <typename T>
    void remove();

    // --- Transform (atajos que mantienen la cache) ---
    Transform& transform() const;
    core::Vec3 localPosition() const;
    void setLocalPosition(const core::Vec3& position);
    core::Quat localRotation() const;
    void setLocalRotation(const core::Quat& rotation);
    core::Vec3 localEulerDegrees() const;
    void setLocalEulerDegrees(const core::Vec3& degrees);
    core::Vec3 localScale() const;
    void setLocalScale(const core::Vec3& scale);
    void setLocalTrs(const core::Vec3& position, const core::Quat& rotation, const core::Vec3& scale);
    const core::Mat4& localMatrix() const;
    const core::Mat4& worldMatrix() const;
    core::Vec3 worldPosition() const;
    void setWorldPosition(const core::Vec3& position);
    // Para los gizmos: fija la matriz de mundo (se pasa a local respecto al padre).
    void setWorldMatrix(const core::Mat4& world);
    core::Vec3 forward() const;  // -Z local en el mundo (como la camara del motor)
    core::Vec3 right() const;    // +X
    core::Vec3 up() const;       // +Y

    friend bool operator==(const Entity& a, const Entity& b) {
        return a.handle_ == b.handle_ && a.world_ == b.world_;
    }

private:
    entt::entity handle_ = entt::null;
    World* world_ = nullptr;
};

// Posicion en doble precision (el origen flotante del mundo).
struct DVec3 {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
    friend bool operator==(const DVec3&, const DVec3&) = default;
};

class World {
public:
    World();
    ~World();
    World(const World&) = delete;
    World& operator=(const World&) = delete;

    // --- Entidades ---
    // Nueva entidad con Id, nombre, EntityInfo, Hierarchy y Transform.
    Entity create(std::string name = "GameObject", Entity parent = {}, const Uuid& uuid = {});
    // Destruye la entidad y todos sus descendientes.
    void destroy(Entity entity);
    // Suelta los UUID de la entidad y de sus descendientes (find ya no los
    // encuentra y otra entidad puede usarlos) sin destruirlos: lo que se va a
    // borrar en varios frames (World Partition en el editor) no choca con lo
    // que vuelve con el mismo UUID (deshacer, recargar la celda).
    void releaseUuids(Entity entity);
    // Copia profunda (componentes e hijos) con UUIDs nuevos, justo despues
    // del original entre sus hermanos.
    Entity duplicate(Entity entity);
    // Cambia las referencias a entidades (PropertyVisitor::entity) de los
    // componentes de `entity` segun `remap` (UUID viejo -> nuevo); las que no
    // esten en el mapa no se tocan. Duplicar, pegar e instanciar prefabs lo
    // usan para que las copias apunten a las copias y no a los originales.
    void remapEntityRefs(Entity entity, const std::unordered_map<Uuid, Uuid>& remap);
    void clear();
    // Como clear() pero las raices transitorias (EntityInfo::transient: las
    // teselas de un TerrainGrid) se quedan: deshacer o parar Play no las
    // vuelve a crear ni a subir a la GPU. El origen pasa a `new_origin` y las
    // raices que se quedan se recolocan para no moverse en el mundo real
    // (local += origen_viejo - origen_nuevo, en doble precision): antes se
    // quedaban con la posicion local del origen viejo y el terreno saltaba
    // (origen_viejo - origen_nuevo) al parar Play o deshacer tras un
    // desplazamiento del origen flotante.
    void clearPersistent(const DVec3& new_origin = DVec3{});

    Entity find(const Uuid& uuid) const;
    Entity findByName(std::string_view name) const;  // la primera
    // La primera con esa etiqueta, este activa o no (findWithTag solo mira las activas).
    Entity firstWithTag(std::string_view tag) const;
    // Por tag (como GameObject.FindWithTag): la primera activa / todas.
    Entity findWithTag(std::string_view tag) const;
    std::vector<Entity> findAllWithTag(std::string_view tag) const;
    Entity wrap(entt::entity handle) const {
        return Entity{handle, const_cast<World*>(this)};
    }
    bool valid(entt::entity handle) const { return registry_.valid(handle); }
    std::size_t entityCount() const { return uuid_map_.size(); }

    // Raices en orden (las entidades sin padre, como en la Jerarquia).
    const std::vector<entt::entity>& roots() const { return roots_; }
    // Borra estas raices con todo lo suyo de una pasada (destroy() recorre la
    // lista de raices entera por cada una: con miles, decimas de segundo).
    void destroyRoots(const std::vector<entt::entity>& roots);
    // Recorre en profundidad (padre antes que hijos, en orden de hermanos).
    template <typename Fn>
    void forEachDepthFirst(Fn&& fn) const;
    // Igual, pero solo lo activo en la jerarquia: no baja a los hijos de una
    // entidad desactivada (celdas en cache, mapas ocultos). `fn` no necesita
    // llamar a activeInHierarchy (que sube por los padres en cada entidad).
    template <typename Fn>
    void forEachActiveDepthFirst(Fn&& fn) const;
    // v42: lo mismo, pero solo las que tienen el componente T y sin recorrer el
    // mundo: con pocas (la camara, el cielo, un Profiler) se miran esas y se
    // ordenan. Buscar la camara en cada frame subia y bajaba por las decenas de
    // miles de entidades de una ciudad.
    template <typename T, typename Fn>
    void forEachActiveWith(Fn&& fn) const;
    // Deja solo las activas en la jerarquia (si `only_active`) y las pone en el
    // orden de forEachDepthFirst subiendo por sus padres. Para pocas.
    void sortDepthFirst(std::vector<entt::entity>& handles, bool only_active) const;

    // --- Transform ---
    void markTransformDirty(entt::entity entity);
    const core::Mat4& worldMatrix(entt::entity entity) const;

    // --- Origen flotante (mundos grandes) ---
    // Los float de 32 bits solo tienen ~7 cifras: lejos del (0,0,0) las
    // posiciones se redondean y todo tiembla (mallas, sombras, fisica). Por
    // eso el mundo se guarda cerca del origen y `origin()` dice donde esta,
    // en doble precision, ese (0,0,0) local: posicion real = origin + local.
    // shiftOrigin() lo mueve (FloatingOrigin.h decide cuando): las raices se
    // desplazan -offset y cada sistema que guarda posiciones del mundo
    // (fisica, particulas, navegacion, bloques...) hace lo mismo con su
    // shiftOrigin(offset). La escena guarda el origen y las posiciones
    // relativas a el, asi que no se pierde precision al guardar.
    const DVec3& origin() const { return origin_; }
    // Solo cambia el numero (las raices no se mueven): para un mundo vacio o
    // recien leido. Con raices que deben seguir en su sitio: rebaseOrigin.
    void setOrigin(const DVec3& origin) { origin_ = origin; }
    // Cambia el origen sin mover nada en el mundo real: cada raiz se recoloca
    // con (origen_viejo - origen_nuevo), calculado en doble precision.
    void rebaseOrigin(const DVec3& origin);
    void shiftOrigin(const core::Vec3& offset);
    // Posicion absoluta (doble precision) de un punto local.
    DVec3 absolute(const core::Vec3& local) const {
        return DVec3{origin_.x + local.x, origin_.y + local.y, origin_.z + local.z};
    }
    // Punto local de una posicion absoluta.
    core::Vec3 local(const DVec3& absolute) const {
        return core::Vec3{static_cast<float>(absolute.x - origin_.x), static_cast<float>(absolute.y - origin_.y),
                          static_cast<float>(absolute.z - origin_.z)};
    }

    // --- Escena ---
    const Uuid& sceneUuid() const { return scene_uuid_; }
    void setSceneUuid(const Uuid& uuid) { scene_uuid_ = uuid; }
    const std::string& sceneName() const { return scene_name_; }
    void setSceneName(std::string name) { scene_name_ = std::move(name); }

    // Sube con cada cambio de estructura (crear, destruir, emparentar): los
    // sistemas lo usan para saber cuando rehacer sus listas.
    std::uint64_t structureVersion() const { return structure_version_; }

    // Generacion de escena: sube con cada cambio de escena de verdad (abrir
    // otra, escena nueva, Scene.load, cambiar de pestana de mundo; ver
    // SceneReset.h y loadScene). Los trabajos en otros hilos (teselas de
    // terreno, colliders, celdas, navegacion, vegetacion) la apuntan al
    // lanzarse y tiran su resultado si ya no coincide: nada de la escena
    // anterior entra en la nueva. Deshacer y parar Play NO la suben (es la
    // misma escena: las teselas se quedan).
    std::uint64_t sceneGeneration() const { return scene_generation_; }
    // v42: sube cada vez que el mundo se vacia (clear: otra escena, deshacer).
    // Despues, entt vuelve a dar los mismos handles y las versiones de los
    // Transform empiezan de nuevo: lo guardado por entidad ya no vale.
    std::uint64_t clearCount() const { return clear_count_; }
    std::uint64_t beginNewSceneGeneration() { return ++scene_generation_; }

    entt::registry& registry() { return registry_; }
    const entt::registry& registry() const { return registry_; }

private:
    friend class Entity;

    void detach(entt::entity entity);
    void attach(entt::entity entity, entt::entity parent, int index);
    void destroyRecursive(entt::entity entity);
    entt::entity duplicateRecursive(entt::entity source, entt::entity parent, int index,
                                    std::unordered_map<Uuid, Uuid>& remap,
                                    std::vector<entt::entity>& copies);
    const core::Mat4& computeWorld(entt::entity entity) const;
    std::vector<entt::entity>& siblingsOf(entt::entity entity);

    entt::registry registry_;
    std::vector<entt::entity> roots_;
    std::unordered_map<Uuid, entt::entity> uuid_map_;
    Uuid scene_uuid_ = Uuid::generate();
    std::string scene_name_ = "Escena";
    std::uint64_t structure_version_ = 0;
    std::uint64_t scene_generation_ = 1;
    std::uint64_t clear_count_ = 0;
    DVec3 origin_{};
};

// --- Plantillas ---------------------------------------------------------------

template <typename T, typename... Args>
T& Entity::add(Args&&... args) {
    T& component = world_->registry_.emplace_or_replace<T>(handle_, std::forward<Args>(args)...);
    ++world_->structure_version_;
    return component;
}

template <typename T>
T& Entity::get() const {
    return world_->registry_.get<T>(handle_);
}

template <typename T>
T* Entity::tryGet() const {
    return world_ != nullptr ? world_->registry_.try_get<T>(handle_) : nullptr;
}

template <typename T>
bool Entity::has() const {
    return world_ != nullptr && world_->registry_.valid(handle_) &&
           world_->registry_.all_of<T>(handle_);
}

template <typename T>
void Entity::remove() {
    world_->registry_.remove<T>(handle_);
    ++world_->structure_version_;
}

template <typename Fn>
void World::forEachDepthFirst(Fn&& fn) const {
    std::vector<entt::entity> stack(roots_.rbegin(), roots_.rend());
    while (!stack.empty()) {
        const entt::entity e = stack.back();
        stack.pop_back();
        fn(wrap(e));
        const Hierarchy& h = registry_.get<Hierarchy>(e);
        stack.insert(stack.end(), h.children.rbegin(), h.children.rend());
    }
}

template <typename Fn>
void World::forEachActiveDepthFirst(Fn&& fn) const {
    std::vector<entt::entity> stack;
    stack.reserve(roots_.size() + 64);
    stack.assign(roots_.rbegin(), roots_.rend());
    while (!stack.empty()) {
        const entt::entity e = stack.back();
        stack.pop_back();
        if (const EntityInfo* info = registry_.try_get<EntityInfo>(e); info != nullptr && !info->active) continue;
        fn(wrap(e));
        const Hierarchy& h = registry_.get<Hierarchy>(e);
        stack.insert(stack.end(), h.children.rbegin(), h.children.rend());
    }
}

template <typename T, typename Fn>
void World::forEachActiveWith(Fn&& fn) const {
    constexpr std::size_t kFew = 16;  // con mas, sale a cuenta el recorrido de siempre
    std::vector<entt::entity> with;
    const auto view = registry_.view<const T>();
    for (const entt::entity e : view) {
        if (with.size() == kFew) {
            forEachActiveDepthFirst([&](Entity x) {
                if (registry_.all_of<T>(x.handle())) fn(x);
            });
            return;
        }
        with.push_back(e);
    }
    sortDepthFirst(with, /*only_active=*/true);
    for (const entt::entity e : with) fn(wrap(e));
}

namespace detail {
template <typename T>
concept HasOnChanged = requires(World& w, entt::entity e) { T::onChanged(w, e); };
}

template <typename T>
void ComponentRegistry::registerComponent(std::string name, std::string label,
                                          std::string category, bool removable, bool addable) {
    if (find(name) != nullptr) {
        return;
    }
    ComponentType type;
    type.name = std::move(name);
    type.label = std::move(label);
    type.category = std::move(category);
    type.removable = removable;
    type.addable = addable;
    type.has = [](const World& w, entt::entity e) { return w.registry().all_of<T>(e); };
    type.add = [](World& w, entt::entity e) {
        if (!w.registry().all_of<T>(e)) {
            w.wrap(e).add<T>();
        }
    };
    type.remove = [](World& w, entt::entity e) {
        if (w.registry().all_of<T>(e)) {
            w.wrap(e).remove<T>();
        }
    };
    type.reflect = [](World& w, entt::entity e, PropertyVisitor& visitor) {
        T* component = w.registry().try_get<T>(e);
        if (component == nullptr) {
            return false;
        }
        const bool changed = [&] {
            // reflect() devuelve void: se mira si algun campo cambio con un
            // visitante que cuenta los cambios.
            struct Counting final : PropertyVisitor {
                PropertyVisitor& inner;
                bool changed = false;
                explicit Counting(PropertyVisitor& v) : inner(v) {}
                bool wantsAllFields() const override { return inner.wantsAllFields(); }
                bool writer() const override { return inner.writer(); }
                bool beginGroup(const char* l, bool o) override { return inner.beginGroup(l, o); }
                void endGroup() override { inner.endGroup(); }
                bool mark(bool c) { changed |= c; return c; }
                bool field(const Meta& m, float& v, const FloatRange& r) override { return mark(inner.field(m, v, r)); }
                bool field(const Meta& m, int& v, int mn, int mx) override { return mark(inner.field(m, v, mn, mx)); }
                bool field(const Meta& m, bool& v) override { return mark(inner.field(m, v)); }
                bool field(const Meta& m, std::string& v) override { return mark(inner.field(m, v)); }
                bool field(const Meta& m, core::Vec3& v, Vec3Kind k) override { return mark(inner.field(m, v, k)); }
                bool field(const Meta& m, core::Vec2& v, float s) override { return mark(inner.field(m, v, s)); }
                bool enumeration(const Meta& m, int& v, std::span<const char* const> n) override { return mark(inner.enumeration(m, v, n)); }
                bool choices(const Meta& m, int& v, std::span<const char* const> n) override { return mark(inner.choices(m, v, n)); }
                bool toggleRow(const Meta& m, bool& on, const Meta& ma, float& a, const FloatRange& ra, const Meta& mb, float& b,
                               const FloatRange& rb) override {
                    return mark(inner.toggleRow(m, on, ma, a, ra, mb, b, rb));
                }
                bool asset(const Meta& m, assets::AssetRef& r, assets::AssetType t) override { return mark(inner.asset(m, r, t)); }
                bool layerMask(const Meta& m, std::uint32_t& v) override { return mark(inner.layerMask(m, v)); }
                bool entity(const Meta& m, Uuid& r) override { return mark(inner.entity(m, r)); }
                bool beginList(const Meta& m, std::size_t& n) override {
                    const std::size_t before = n;
                    const bool open = inner.beginList(m, n);
                    mark(n != before);
                    return open;
                }
                bool beginListItem(std::size_t i) override { return inner.beginListItem(i); }
                void endListItem() override { inner.endListItem(); }
                int endList() override {
                    const int remove = inner.endList();
                    mark(remove >= 0);
                    return remove;
                }
            } counting(visitor);
            component->reflect(counting);
            return counting.changed;
        }();
        if (changed) {
            if constexpr (detail::HasOnChanged<T>) {
                T::onChanged(w, e);
            }
        }
        return changed;
    };
    type.copy = [](World& w, entt::entity from, entt::entity to) {
        if (const T* source = w.registry().try_get<T>(from)) {
            w.registry().emplace_or_replace<T>(to, *source);
            if constexpr (detail::HasOnChanged<T>) {
                T::onChanged(w, to);
            }
        }
    };
    type.pool = [](const World& w) -> const entt::sparse_set* { return w.registry().storage<T>(); };
    type.get = [](World& w, entt::entity e) -> void* { return w.registry().try_get<T>(e); };
    type.size = sizeof(T);
    index_.emplace(type.name, types_.size());
    types_.push_back(std::move(type));
}

}  // namespace cramion::ecs

#endif  // CRAMION_CORE_ECS_WORLD_H
