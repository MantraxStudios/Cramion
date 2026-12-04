// Juntas de fisica para los scripts (Joints.h):
//
//   Physics.createJoint(puerta, "Hinge", marco, {anchor = Vec3(0.5, 0, 0), axis = Vec3(0, 1, 0),
//                       use_limits = true, min_angle = -100, max_angle = 0, break_force = 4000})
//   Physics.breakJoint(puerta, "Hinge")      Physics.repairJoint(puerta)
//   Physics.jointState(puerta, "Hinge")  -> {exists, active, broken, force, torque, angle, position}
//   Physics.removeJoint(puerta, "Hinge")
//
// Tambien se crean con addComponent("HingeJoint") + setField, y se ajustan
// en marcha con setField (motor, muelle, limites).
//
// Evento para los scripts (mensaje, fase Events):
//   OnJointBreak {joint = "HingeJoint", force, torque, connected}
//
// Red (audiofis 2, CVar net.ReplicateJoints): en los objetos de red
// (NetworkObject) el dueno manda que juntas tiene rotas (variable de red
// "__joints", un bit por tipo) y los demas las rompen o reparan igual (con su
// OnJointBreak). Manda el dueno: en los demas, una junta que se rompe sola
// (las correcciones de la red con local_physics) se repara sin OnJointBreak.
// El resto de la fisica ya va por la red como siempre (la posicion del dueno;
// con local_physics, prediccion).

#include "Modules.h"

#include "../ComponentFields.h"

#include "CramionCore/cvar/CVar.h"
#include "CramionCore/net/NetworkObject.h"
#include "CramionCore/physics/Joints.h"
#include "CramionCore/physics/PhysicsSystem.h"

#include <algorithm>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace cramion::scripting::native {
namespace {

cvar::CVar<int> g_replicate_joints("net.ReplicateJoints", 1,
                                   "Juntas de los objetos de red: el dueno manda cuales estan rotas y los demas las rompen "
                                   "o reparan igual (0 = cada equipo las suyas)",
                                   cvar::None, 0, 1);

constexpr const char* kJointsVar = "__joints";

struct JointsState {
    physics::PhysicsSystem* physics = nullptr;
    int listener = -1;
    std::vector<physics::JointBreakEvent> breaks;
    std::unordered_map<std::uint32_t, int> sent;  // red: lo ultimo mandado de cada objeto mio
};

// Juntas rotas de la entidad (bit = tipo); `any` si tiene alguna.
int brokenJoints(physics::PhysicsSystem& physics, ecs::Entity e, bool& any) {
    int mask = 0;
    any = false;
    for (int t = 0; t < physics::kJointTypeCount; ++t) {
        const physics::JointState s = physics.jointState(e, static_cast<physics::JointType>(t));
        if (!s.exists) continue;
        any = true;
        if (s.broken) mask |= 1 << t;
    }
    return mask;
}

// Hay alguna junta en el mundo (sin ninguna no se recorren los objetos de red).
bool anyJoints(entt::registry& r) {
    return !r.view<physics::FixedJoint>().empty() || !r.view<physics::HingeJoint>().empty() ||
           !r.view<physics::SliderJoint>().empty() || !r.view<physics::DistanceJoint>().empty() ||
           !r.view<physics::SpringJoint>().empty() || !r.view<physics::ConfigurableJoint>().empty();
}

void replicateJoints(Runtime& rt, JointsState& state) {
    if (g_replicate_joints.get() == 0 || !rt.network || !rt.network->connected() || rt.physics == nullptr ||
        rt.world == nullptr || rt.net_entities.empty() || !anyJoints(rt.world->registry())) {
        return;
    }
    const std::uint32_t me = rt.network->localId();
    for (const auto& [id, handle] : rt.net_entities) {
        if (!rt.world->registry().valid(handle)) continue;
        const ecs::Entity e = rt.world->wrap(handle);
        const net::NetworkObject* n = e.tryGet<net::NetworkObject>();
        if (n == nullptr || n->net_id == 0) continue;
        bool any = false;
        const int mask = brokenJoints(*rt.physics, e, any);
        if (!any) continue;
        if (n->owner == me) {
            // Mio: manda lo que cambio (la primera vez solo si hay algo roto).
            const auto it = state.sent.find(id);
            const int last = it != state.sent.end() ? it->second : 0;
            if (mask != last) rt.network->setVar(n->net_id, kJointsVar, net::NetValue::num(static_cast<double>(mask)));
            state.sent[id] = mask;
            continue;
        }
        // De otro: como diga su dueno (sin la variable, nada roto).
        const net::NetObject* o = rt.network->object(id);
        if (o == nullptr) continue;
        int want = 0;
        if (const auto var = o->vars.find(kJointsVar); var != o->vars.end() && var->second.type == net::NetValue::Type::Number) {
            want = static_cast<int>(var->second.number);
        }
        if (want == mask) continue;
        for (int t = 0; t < physics::kJointTypeCount; ++t) {
            const int bit = 1 << t;
            if ((want & bit) != 0 && (mask & bit) == 0) {
                rt.physics->breakJoint(e, t);  // llega OnJointBreak como en el dueno
            } else if ((want & bit) == 0 && (mask & bit) != 0) {
                // Rota aqui sola (o reparada por su dueno): vuelve a unir, y una
                // rotura local de este frame no llega a los scripts.
                rt.physics->repairJoint(e, t);
                std::erase_if(state.breaks, [&](const physics::JointBreakEvent& b) {
                    return b.entity.handle() == e.handle() && static_cast<int>(b.type) == t;
                });
            }
        }
    }
}

// "Hinge", "HingeJoint"... ; nil = todas (-1).
int jointTypeArg(const api::Call& c, std::size_t i, bool allow_all) {
    if (allow_all && !c.has(i)) return -1;
    physics::JointType type{};
    const std::string name = c.string(i);
    if (!physics::jointTypeFromName(name, type)) {
        throw api::Error("junta: Fixed, Hinge, Slider, Distance, Spring o Configurable (no \"" + name + "\")");
    }
    return static_cast<int>(type);
}

// Del script al campo (como setField: bool, numero, texto, Vec3, entidad o nil).
bool toPostValue(const Runtime& rt, const api::Value& value, PostValue& out) {
    switch (value.type()) {
        case api::Value::Type::Bool:
            out.type = PostValue::Type::Bool;
            out.flag = value.truthy();
            return true;
        case api::Value::Type::Number:
            out.type = PostValue::Type::Number;
            out.number = value.asNumber();
            return true;
        case api::Value::Type::String:
            out.type = PostValue::Type::Text;
            out.text = value.asString();
            return true;
        case api::Value::Type::Vec3:
            out.type = PostValue::Type::Vector;
            out.vector = value.asVec3();
            return true;
        case api::Value::Type::Entity: {
            const ecs::Entity x = rt.entity(value.asEntity());
            out.type = PostValue::Type::Text;
            out.text = x.valid() ? x.uuid().toString() : std::string();
            return true;
        }
        default: return false;
    }
}

void dispatchJointBreaks(Runtime& rt, JointsState& state) {
    if (state.breaks.empty()) return;
    std::vector<physics::JointBreakEvent> queue;
    queue.swap(state.breaks);
    if (!rt.message_listener) return;
    for (const physics::JointBreakEvent& event : queue) {
        if (!event.entity.valid()) continue;
        api::Value arg = api::Value::object();
        arg.set("joint", std::string(physics::jointComponentName(event.type)));
        arg.set("force", event.force);
        arg.set("torque", event.torque);
        arg.set("connected", event.connected.valid() ? rt.entityValue(event.connected) : api::Value{});
        rt.message_listener(event.entity, "OnJointBreak", rt.native.toJson(arg).dump());
    }
}

}  // namespace

void registerJointsApi(Runtime& rt) {
    auto state = std::make_shared<JointsState>();
    api::NativeApi& api = rt.native;

    api.function("Physics.createJoint", [&rt](api::Call& c) {
        const ecs::Entity e = rt.entityArg(c, 0);
        const physics::JointType type = static_cast<physics::JointType>(jointTypeArg(c, 1, false));
        if (!e.valid() || e.world() == nullptr) return api::Value(false);
        const ecs::ComponentType* component = ecs::ComponentRegistry::instance().find(physics::jointComponentName(type));
        if (component == nullptr) return api::Value(false);
        ecs::World& world = *e.world();
        if (!component->has(world, e.handle())) component->add(world, e.handle());
        // Con quien (nil = el mundo).
        PostValue connected;
        connected.type = PostValue::Type::Text;
        if (c.has(2)) {
            const ecs::Entity other = rt.entityArg(c, 2);
            connected.text = other.valid() ? other.uuid().toString() : std::string();
        }
        PostFieldVisitor set_connected(PostFieldVisitor::Mode::Set, "connected_body", connected, false);
        component->reflect(world, e.handle(), set_connected);
        // Los demas campos por su clave (los del Inspector: anchor, axis, use_limits...).
        const api::Value& options = c.arg(3);
        if (options.isObject()) {
            for (const auto& [key, value] : options.fields()) {
                PostValue v;
                if (!toPostValue(rt, value, v)) {
                    rt.write(1, "Physics.createJoint: valor no valido en '" + key + "'");
                    continue;
                }
                PostFieldVisitor visitor(PostFieldVisitor::Mode::Set, key, v, false);
                component->reflect(world, e.handle(), visitor);
                if (!visitor.found()) rt.write(1, std::string("Physics.createJoint: ") + physics::jointComponentName(type) +
                                                      " no tiene '" + key + "'");
            }
        }
        return api::Value(true);
    }, {"entidad, \"Hinge\", conectado, {anchor = Vec3(0, 1, 0), axis = Vec3(0, 1, 0), break_force = 500}",
        "Une la entidad a otra (nil = al mundo) con una junta: Fixed, Hinge, Slider, Distance, Spring o Configurable",
        "bool"});
    api.function("Physics.removeJoint", [&rt](api::Call& c) {
        const ecs::Entity e = rt.entityArg(c, 0);
        const physics::JointType type = static_cast<physics::JointType>(jointTypeArg(c, 1, false));
        const ecs::ComponentType* component = ecs::ComponentRegistry::instance().find(physics::jointComponentName(type));
        if (!e.valid() || e.world() == nullptr || component == nullptr || !component->has(*e.world(), e.handle())) {
            return api::Value(false);
        }
        component->remove(*e.world(), e.handle());
        return api::Value(true);
    }, {"entidad, \"Hinge\"", "Quita la junta (deja de unir sin OnJointBreak)", "bool"});
    api.function("Physics.breakJoint", [&rt](api::Call& c) {
        const ecs::Entity e = rt.entityArg(c, 0);
        const int type = jointTypeArg(c, 1, true);
        return api::Value(rt.physics != nullptr && rt.physics->breakJoint(e, type));
    }, {"entidad, \"Hinge\"", "Rompe ya la junta (sin tipo: todas las de la entidad); llega OnJointBreak", "bool"});
    api.function("Physics.repairJoint", [&rt](api::Call& c) {
        const ecs::Entity e = rt.entityArg(c, 0);
        const int type = jointTypeArg(c, 1, true);
        return api::Value(rt.physics != nullptr && rt.physics->repairJoint(e, type));
    }, {"entidad, \"Hinge\"", "Una junta rota vuelve a unir (con su pose de partida)", "bool"});
    api.function("Physics.jointState", [&rt](api::Call& c) {
        const ecs::Entity e = rt.entityArg(c, 0);
        const physics::JointType type = static_cast<physics::JointType>(jointTypeArg(c, 1, false));
        const physics::JointState s = rt.physics != nullptr ? rt.physics->jointState(e, type) : physics::JointState{};
        api::Value out = api::Value::object();
        out.set("exists", s.exists);
        out.set("active", s.active);
        out.set("broken", s.broken);
        out.set("force", s.force);
        out.set("torque", s.torque);
        out.set("angle", s.angle);
        out.set("position", s.position);
        return out;
    }, {"entidad, \"Hinge\"", "{exists, active, broken, force (N), torque (N m), angle (grados), position (m)}", "objeto"});

    // Roturas: el oyente de la fisica vive mientras corre el juego. Se engancha
    // al empezar y, si la fisica llega despues (setPhysics tras start) o
    // cambia, en el siguiente frame.
    const auto attach = [&rt, state] {
        if (rt.physics == nullptr || (state->listener >= 0 && state->physics == rt.physics)) return;
        const std::weak_ptr<JointsState> weak = state;
        state->physics = rt.physics;
        state->listener = rt.physics->addJointBreakListener([weak](const physics::JointBreakEvent& event) {
            if (const auto s = weak.lock()) s->breaks.push_back(event);
        });
    };
    rt.onStart(attach);
    rt.onStop([&rt, state](bool) {
        if (state->listener >= 0 && state->physics != nullptr && state->physics == rt.physics) {
            state->physics->removeJointBreakListener(state->listener);
        }
        state->physics = nullptr;
        state->listener = -1;
        state->breaks.clear();
        state->sent.clear();
    });
    rt.onFrame(Phase::Events, [&rt, state, attach](float) {
        attach();
        replicateJoints(rt, *state);
        dispatchJointBreaks(rt, *state);
    });
}

}  // namespace cramion::scripting::native
