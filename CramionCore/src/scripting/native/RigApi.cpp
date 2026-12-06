// Huesos, IK, ragdoll y sockets de las entidades (Entity:getBonePosition,
// Entity:setIKTarget, Entity.ragdoll, Entity:attachToBone...), su navegacion
// (Entity:moveTo, Entity.isMoving...) y la tabla Navigation, y el Character
// Controller (tabla CharacterController y Entity:move, isGrounded, jump...).
//
// La pose de los huesos y el esqueleto de un modelo los da el programa
// (rt.skeleton_host); sin el, las funciones de huesos devuelven nil.

#include "Modules.h"

#include "CramionCore/ecs/Components.h"
#include "CramionCore/ecs/MathUtil.h"
#include "CramionCore/ecs/Rigging.h"
#include "CramionCore/navigation/Navigation.h"
#include "CramionCore/physics/PhysicsSystem.h"
#include "CramionCore/physics/Ragdoll.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

namespace cramion::scripting::native {
namespace {

using core::Vec3;

// --- Huesos ---------------------------------------------------------------------------

// Mover huesos encima de la animacion (componente Skeleton): el cambio de
// ese hueso (se crea si no estaba).
ecs::BoneOverride& boneOverride(ecs::Entity x, const std::string& bone) {
    ecs::Skeleton& sk = x.has<ecs::Skeleton>() ? x.get<ecs::Skeleton>() : x.add<ecs::Skeleton>();
    for (ecs::BoneOverride& o : sk.bones) {
        if (o.bone == bone) return o;
    }
    ecs::BoneOverride o;
    o.bone = bone;
    sk.bones.push_back(o);
    return sk.bones.back();
}

// Esqueleto del modelo de la entidad (nullptr si el programa no lo da).
const asset::ModelData* skeletonOf(const Runtime& rt, ecs::Entity x, float* scale) {
    return rt.skeleton_host.skeleton ? rt.skeleton_host.skeleton(x, scale) : nullptr;
}

void registerBones(Runtime& rt) {
    api::NativeApi& api = rt.native;
    api.method("Entity", "getBones", [&rt](api::Call& c) {
        const ecs::Entity x = rt.selfEntity(c);
        api::Value::Array names;
        if (rt.skeleton_host.bone_names) {
            for (const std::string& name : rt.skeleton_host.bone_names(x)) names.emplace_back(name);
        }
        return api::Value(std::move(names));
    }, {"", "Nombres de los huesos", "lista de texto"});
    api.method("Entity", "getBonePosition", [&rt](api::Call& c) {
        const ecs::Entity x = rt.selfEntity(c);
        const std::string bone = c.string(0);
        core::Mat4 m;
        if (!rt.skeleton_host.bone_world || !rt.skeleton_host.bone_world(x, bone, m)) return api::Value{};
        return api::Value(Vec3{m.m[3][0], m.m[3][1], m.m[3][2]});
    }, {"\"Head\"", "Posicion del hueso en el mundo", "Vec3 o nil"});
    api.method("Entity", "getBoneRotation", [&rt](api::Call& c) {
        const ecs::Entity x = rt.selfEntity(c);
        const std::string bone = c.string(0);
        core::Mat4 m;
        if (!rt.skeleton_host.bone_world || !rt.skeleton_host.bone_world(x, bone, m)) return api::Value{};
        Vec3 t{};
        core::Quat r{};
        Vec3 sc{};
        ecs::decomposeMatrix(m, t, r, sc);
        return api::Value(core::normalize(r));
    }, {"\"Head\"", "Giro del hueso en el mundo", "Quat o nil"});
    // Giro en grados (Vec3) o un Quat, y el peso (0..1) encima de la animacion.
    api.method("Entity", "setBoneRotation", [&rt](api::Call& c) {
        const ecs::Entity x = rt.selfEntity(c);
        ecs::BoneOverride& o = boneOverride(x, c.string(0));
        const api::Value& rotation = c.arg(1);
        if (rotation.isQuat()) o.rotation = ecs::quatToEulerDegrees(rotation.asQuat());
        else if (rotation.isVec3()) o.rotation = rotation.asVec3();
        if (c.has(2)) o.weight = static_cast<float>(c.number(2));
        return api::Value{};
    }, {"\"Head\", Vec3 grados, peso", "Gira el hueso encima de la animacion"});
    api.method("Entity", "setBoneOffset", [&rt](api::Call& c) {
        const ecs::Entity x = rt.selfEntity(c);
        const std::string bone = c.string(0);
        const Vec3 offset = c.vec3(1);
        boneOverride(x, bone).position = offset;
        return api::Value{};
    }, {"\"Hips\", Vec3", "Desplaza el hueso"});
    // Escala: un Vec3 o un numero (igual en los tres ejes).
    api.method("Entity", "setBoneScale", [&rt](api::Call& c) {
        const ecs::Entity x = rt.selfEntity(c);
        const std::string bone = c.string(0);
        const api::Value& scale = c.arg(1);
        if (scale.isVec3()) {
            boneOverride(x, bone).scale = scale.asVec3();
        } else if (scale.isNumber()) {
            const float s = static_cast<float>(scale.asNumber());
            boneOverride(x, bone).scale = Vec3{s, s, s};
        }
        return api::Value{};
    }, {"\"Head\", 1.2", "Escala el hueso"});
    api.method("Entity", "resetBone", [&rt](api::Call& c) {
        const ecs::Entity x = rt.selfEntity(c);
        const std::string bone = c.string(0);
        if (ecs::Skeleton* sk = x.tryGet<ecs::Skeleton>()) {
            sk->bones.erase(std::remove_if(sk->bones.begin(), sk->bones.end(),
                                           [&](const ecs::BoneOverride& o) { return o.bone == bone; }),
                            sk->bones.end());
        }
        return api::Value{};
    }, {"\"Head\"", "Quita los cambios del hueso"});
    api.method("Entity", "resetBones", [&rt](api::Call& c) {
        const ecs::Entity x = rt.selfEntity(c);
        if (ecs::Skeleton* sk = x.tryGet<ecs::Skeleton>()) sk->bones.clear();
        return api::Value{};
    }, {"", "Quita los cambios de todos los huesos"});
    api.method("Entity", "showBones", [&rt](api::Call& c) {
        ecs::Entity x = rt.selfEntity(c);
        ecs::Skeleton& sk = x.has<ecs::Skeleton>() ? x.get<ecs::Skeleton>() : x.add<ecs::Skeleton>();
        sk.show_bones = c.boolean(0, true);
        return api::Value{};
    }, {"true", "Dibuja los huesos en la Escena"});
}

// --- IK -------------------------------------------------------------------------------

ecs::InverseKinematics& ikOf(ecs::Entity x) {
    return x.has<ecs::InverseKinematics>() ? x.get<ecs::InverseKinematics>() : x.add<ecs::InverseKinematics>();
}

// Las cuatro extremidades del humanoide por su nombre (nullptr si es otra cosa).
ecs::IKLimb* limbOf(ecs::InverseKinematics& ik, const std::string& name) {
    if (name == "left_hand" || name == "LeftHand") return &ik.left_hand;
    if (name == "right_hand" || name == "RightHand") return &ik.right_hand;
    if (name == "left_foot" || name == "LeftFoot") return &ik.left_foot;
    if (name == "right_foot" || name == "RightFoot") return &ik.right_foot;
    return nullptr;
}

// La cadena que acaba en `bone` (se crea si `create`).
ecs::IKChain* chainOf(ecs::InverseKinematics& ik, const std::string& bone, bool create) {
    for (ecs::IKChain& chain : ik.chains) {
        if (chain.bone == bone) return &chain;
    }
    if (!create) return nullptr;
    ecs::IKChain chain;
    chain.bone = bone;
    ik.chains.push_back(chain);
    return &ik.chains.back();
}

// Objetivo del argumento i: una entidad, un punto (Vec3) o nil (quitarlo).
void assignTarget(const Runtime& rt, const api::Call& c, std::size_t i, Uuid& id, bool& use_position, Vec3& position) {
    const api::Value& target = c.arg(i);
    if (target.isEntity()) {
        const ecs::Entity t = rt.entityArg(c, i);
        id = t.valid() ? t.uuid() : Uuid{};
        use_position = false;
    } else if (target.isVec3()) {
        position = target.asVec3();
        use_position = true;
    } else {
        id = Uuid{};
        use_position = false;
    }
}

// --- Formas de mezcla (morph targets / blend shapes) ---------------------------
// Pesos por entidad en su MeshRenderer (blend_shapes, por nombre). Los nombres
// y los pesos por defecto son los del modelo (rt.skeleton_host.skeleton); sin
// el, solo por nombre. Una pista de la animacion que mueva la forma manda.

// La entidad cuyo MeshRenderer lleva los pesos: ella misma si tiene
// MeshRenderer o, si no (el script en la raiz de un personaje importado), la
// primera de sus descendientes con MeshRenderer y un modelo con formas.
// `data`: el modelo (nullptr si el programa no lo da).
ecs::Entity blendShapeTarget(const Runtime& rt, ecs::Entity x, const asset::ModelData*& data) {
    data = nullptr;
    if (!x.valid()) return {};
    if (x.has<ecs::MeshRenderer>()) {
        data = skeletonOf(rt, x, nullptr);
        return x;
    }
    const ecs::World* world = x.world();
    if (world == nullptr) return {};
    std::vector<entt::entity> stack(x.children().rbegin(), x.children().rend());
    while (!stack.empty()) {
        const ecs::Entity child = world->wrap(stack.back());
        stack.pop_back();
        if (!child.valid()) continue;
        if (child.has<ecs::MeshRenderer>()) {
            const asset::ModelData* found = skeletonOf(rt, child, nullptr);
            if (found != nullptr && !found->blend_shapes.empty()) {
                data = found;
                return child;
            }
        }
        for (auto it = child.children().rbegin(); it != child.children().rend(); ++it) stack.push_back(*it);
    }
    return {};
}

// Nombre de la forma: texto tal cual, o indice en el modelo ("" si no hay).
std::string blendShapeKey(const asset::ModelData* data, const api::Value& key) {
    if (key.isString()) return key.asString();
    if (!key.isNumber() || data == nullptr) return {};
    const double index = key.asNumber(-1.0);
    if (!(index >= 0.0) || index >= static_cast<double>(data->blend_shapes.size())) return {};
    return data->blend_shapes[static_cast<std::size_t>(index)].name;
}

void registerBlendShapes(Runtime& rt) {
    api::NativeApi& api = rt.native;
    api.method("Entity", "setBlendShapeWeight", [&rt](api::Call& c) {
        const asset::ModelData* data = nullptr;
        const ecs::Entity target = blendShapeTarget(rt, rt.selfEntity(c), data);
        ecs::MeshRenderer* r = target.valid() ? target.tryGet<ecs::MeshRenderer>() : nullptr;
        const std::string name = blendShapeKey(data, c.arg(0));
        const float weight = static_cast<float>(c.number(1, 0.0));
        if (r == nullptr || name.empty() || !std::isfinite(weight)) return api::Value(false);
        for (ecs::MeshRenderer::BlendShapeWeight& w : r->blend_shapes) {
            if (w.name == name) {
                w.weight = weight;
                return api::Value(true);
            }
        }
        r->blend_shapes.push_back(ecs::MeshRenderer::BlendShapeWeight{name, weight, -1});
        return api::Value(true);
    }, {"\"Blink\", 1.0", "Peso de una forma de mezcla (nombre o indice; 0..1, puede pasar de 1) en su MeshRenderer "
                          "(o en el del primer hijo con formas). Una animacion que la mueva manda sobre este peso",
        "bool"});
    api.method("Entity", "getBlendShapeWeight", [&rt](api::Call& c) {
        const asset::ModelData* data = nullptr;
        const ecs::Entity target = blendShapeTarget(rt, rt.selfEntity(c), data);
        const ecs::MeshRenderer* r = target.valid() ? target.tryGet<ecs::MeshRenderer>() : nullptr;
        const std::string name = blendShapeKey(data, c.arg(0));
        if (r == nullptr || name.empty()) return api::Value(0.0);
        for (const ecs::MeshRenderer::BlendShapeWeight& w : r->blend_shapes) {
            if (w.name == name) return api::Value(static_cast<double>(w.weight));
        }
        const std::int32_t index = data != nullptr ? asset::findBlendShape(*data, name) : -1;
        return api::Value(index >= 0 ? static_cast<double>(data->blend_shapes[static_cast<std::size_t>(index)].default_weight)
                                     : 0.0);
    }, {"\"Blink\"", "Peso de una forma de mezcla (nombre o indice): el puesto en su MeshRenderer o el de por defecto "
                     "del modelo",
        "numero"});
    api.method("Entity", "blendShapeCount", [&rt](api::Call& c) {
        const asset::ModelData* data = nullptr;
        blendShapeTarget(rt, rt.selfEntity(c), data);
        return api::Value(static_cast<double>(data != nullptr ? data->blend_shapes.size() : 0));
    }, {"", "Cuantas formas de mezcla tiene su modelo", "numero"});
    api.method("Entity", "blendShapeName", [&rt](api::Call& c) {
        const asset::ModelData* data = nullptr;
        blendShapeTarget(rt, rt.selfEntity(c), data);
        const std::string name = c.arg(0).isNumber() ? blendShapeKey(data, c.arg(0)) : std::string{};
        return name.empty() ? api::Value{} : api::Value(name);
    }, {"0", "Nombre de la forma de mezcla de ese indice", "texto o nil"});
}

void registerIK(Runtime& rt) {
    api::NativeApi& api = rt.native;
    // e:setIKTarget("left_hand", objetivo) o e:setIKTarget("Pata_D_Delante", objetivo, 3)
    api.method("Entity", "setIKTarget", [&rt](api::Call& c) {
        const ecs::Entity x = rt.selfEntity(c);
        const std::string name = c.string(0);
        ecs::InverseKinematics& ik = ikOf(x);
        if (ecs::IKLimb* limb = limbOf(ik, name)) {
            assignTarget(rt, c, 1, limb->target, limb->use_position, limb->position);
            return api::Value{};
        }
        ecs::IKChain* chain = chainOf(ik, name, true);
        assignTarget(rt, c, 1, chain->target, chain->use_position, chain->position);
        chain->ground = false;
        if (c.has(2)) chain->length = static_cast<int>(std::clamp<long long>(c.integer(2), 1, 16));
        return api::Value{};
    }, {"\"PieIzq\", objetivo, huesos", "Objetivo de una cadena IK (entidad, Vec3 o nil)"});
    api.method("Entity", "setIKHint", [&rt](api::Call& c) {
        const ecs::Entity x = rt.selfEntity(c);
        const std::string name = c.string(0);
        const ecs::Entity h = c.arg(1).isEntity() ? rt.entityArg(c, 1) : ecs::Entity{};
        const Uuid id = h.valid() ? h.uuid() : Uuid{};
        ecs::InverseKinematics& ik = ikOf(x);
        if (ecs::IKLimb* limb = limbOf(ik, name)) limb->hint = id;
        else if (ecs::IKChain* chain = chainOf(ik, name, false)) chain->hint = id;
        return api::Value{};
    }, {"\"PieIzq\", objetivo", "Pole (hacia donde dobla)"});
    // Tambien "look" (la mirada) y "feet" / "ground" (pies al suelo).
    api.method("Entity", "setIKWeight", [&rt](api::Call& c) {
        const ecs::Entity x = rt.selfEntity(c);
        const std::string name = c.string(0);
        const float weight = std::clamp(static_cast<float>(c.number(1)), 0.0f, 1.0f);
        ecs::InverseKinematics& ik = ikOf(x);
        if (ecs::IKLimb* limb = limbOf(ik, name)) limb->weight = weight;
        else if (name == "look") ik.look_weight = weight;
        else if (name == "feet" || name == "ground") ik.grounding_weight = weight;
        else if (ecs::IKChain* chain = chainOf(ik, name, false)) chain->weight = weight;
        return api::Value{};
    }, {"\"PieIzq\", 1", "Peso 0..1"});
    api.method("Entity", "setLookAt", [&rt](api::Call& c) {
        const ecs::Entity x = rt.selfEntity(c);
        ecs::InverseKinematics& ik = ikOf(x);
        assignTarget(rt, c, 0, ik.look_at, ik.look_use_position, ik.look_position);
        if (c.has(1)) ik.look_weight = std::clamp(static_cast<float>(c.number(1)), 0.0f, 1.0f);
        return api::Value{};
    }, {"objetivo, peso", "Mirar con cabeza y cuello"});
    api.method("Entity", "setFootGrounding", [&rt](api::Call& c) {
        const ecs::Entity x = rt.selfEntity(c);
        const bool on = c.boolean(0);
        ecs::InverseKinematics& ik = ikOf(x);
        ik.foot_grounding = on;
        for (ecs::IKChain& chain : ik.chains) {
            if (chain.ground) chain.weight = on ? std::max(chain.weight, 1.0f) : 0.0f;
        }
        return api::Value{};
    }, {"true", "Patas al suelo"});

    // Configuracion automatica desde el esqueleto.
    api.method("Entity", "setupCreatureIK", [&rt](api::Call& c) {
        const ecs::Entity x = rt.selfEntity(c);
        float scale = 1.0f;
        const asset::ModelData* data = skeletonOf(rt, x, &scale);
        if (data == nullptr) return api::Value(false);
        return api::Value(ecs::suggestCreatureIK(*data, ikOf(x)));
    }, {"", "Configura el IK solo (patas, cuello, cola)", "booleano"});
    api.method("Entity", "setupRagdoll", [&rt](api::Call& c) {
        ecs::Entity x = rt.selfEntity(c);
        float scale = 1.0f;
        const asset::ModelData* data = skeletonOf(rt, x, &scale);
        if (data == nullptr) return api::Value(0);
        ecs::Ragdoll& rag = x.has<ecs::Ragdoll>() ? x.get<ecs::Ragdoll>() : x.add<ecs::Ragdoll>();
        rag.bones = ecs::suggestRagdollBones(*data, scale);
        return api::Value(static_cast<int>(rag.bones.size()));
    }, {"", "Genera los huesos del ragdoll", "numero de huesos"});
    api.method("Entity", "setupPhysBones", [&rt](api::Call& c) {
        ecs::Entity x = rt.selfEntity(c);
        const asset::ModelData* data = skeletonOf(rt, x, nullptr);
        if (data == nullptr) return api::Value(0);
        ecs::PhysBones& pb = x.has<ecs::PhysBones>() ? x.get<ecs::PhysBones>() : x.add<ecs::PhysBones>();
        pb.chains = ecs::suggestPhysBones(*data);
        return api::Value(static_cast<int>(pb.chains.size()));
    }, {"", "Detecta pelo, colas, orejas...", "numero de cadenas"});
}

// --- Ragdoll y Bone Sockets -----------------------------------------------------------

void registerRagdoll(Runtime& rt) {
    api::NativeApi& api = rt.native;
    api.property("Entity", "ragdoll",
        [&rt](api::Call& c) {
            const ecs::Entity x = rt.selfEntity(c);
            const ecs::Ragdoll* r = x.tryGet<ecs::Ragdoll>();
            return api::Value(r != nullptr && r->active);
        },
        [&rt](api::Call& c) {
            ecs::Entity x = rt.selfEntity(c);
            const bool on = c.boolean(0);
            ecs::Ragdoll* r = x.tryGet<ecs::Ragdoll>();
            if (r == nullptr) {
                if (!on) return api::Value{};
                r = &x.add<ecs::Ragdoll>();
            }
            r->active = on;
            return api::Value{};
        },
        {"", "Ragdoll activado (true/false)", "booleano"}, true);
    // e:addRagdollForce(impulso [, "Hueso" | punto]): un golpe al caer.
    api.method("Entity", "addRagdollForce", [&rt](api::Call& c) {
        const ecs::Entity x = rt.selfEntity(c);
        const Vec3 impulse = c.vec3(0);
        ecs::Ragdoll* r = x.tryGet<ecs::Ragdoll>();
        if (r == nullptr || !r->active) return api::Value(false);
        if (!r->runtime.ptr) r->runtime.ptr = std::make_shared<ecs::RagdollRuntime>();
        ecs::RagdollRuntime::Push push;
        push.impulse = impulse;
        const api::Value& where = c.arg(1);
        if (where.isString()) {
            // El hueso por su nombre, con o sin el prefijo ("mixamorig:Spine" vale como "Spine").
            const std::string bone = where.asString();
            for (std::size_t i = 0; i < r->runtime.ptr->bones.size(); ++i) {
                const std::string& n = r->runtime.ptr->bones[i].name;
                if (n == bone || (n.size() > bone.size() && n.compare(n.size() - bone.size(), bone.size(), bone) == 0)) {
                    push.bone = static_cast<int>(i);
                    break;
                }
            }
        } else if (where.isVec3()) {
            push.point = where.asVec3();
            push.at_point = true;
        }
        r->runtime.ptr->pushes.push_back(push);
        return api::Value(true);
    }, {"Vec3, \"Spine\"", "Empujon al ragdoll (en un hueso o un punto)", "booleano"});

    // espada:attachToBone(personaje, "RightHand" [, desplazamiento, giro])
    api.method("Entity", "attachToBone", [&rt](api::Call& c) {
        ecs::Entity x = rt.selfEntity(c);
        const ecs::Entity m = rt.entityArg(c, 0);
        const std::string bone = c.string(1);
        const Vec3 offset = c.vec3(2, Vec3{});
        const Vec3 rotation = c.vec3(3, Vec3{});
        if (!m.valid() || x == m) return api::Value(false);
        if (!m.isAncestorOf(x)) x.setParent(m, true);
        ecs::BoneSocket& s = x.has<ecs::BoneSocket>() ? x.get<ecs::BoneSocket>() : x.add<ecs::BoneSocket>();
        s.bone = bone;
        s.mode = ecs::SocketMode::Follow;
        s.position = offset;
        s.rotation = rotation;
        return api::Value(true);
    }, {"modelo, \"RightHand\", offset, giro", "Sigue a un hueso (Bone Socket)", "booleano"});
    api.method("Entity", "detachFromBone", [&rt](api::Call& c) {
        ecs::Entity x = rt.selfEntity(c);
        if (x.has<ecs::BoneSocket>()) x.remove<ecs::BoneSocket>();
        return api::Value{};
    }, {"", "Deja de seguir al hueso"});
}

// --- Navegacion -----------------------------------------------------------------------

// --- Navegacion 3.0: tipos de agente, areas y enlaces --------------------------------

// Un area por su nombre ("Suelo", "Evitar" o una del proyecto) o su indice; -1 si no existe.
int navAreaArg(const navigation::NavigationSystem& nav, const api::Value& v) {
    if (v.isNumber()) {
        const int i = static_cast<int>(v.asNumber());
        return i >= 0 && i < navigation::kNavAreaCount ? i : -1;
    }
    return v.isString() ? nav.settings().findArea(v.asString()) : -1;
}

// Un tipo de agente por su nombre (nil o "" = el principal) o su indice; -1 si no existe.
int navTypeArg(const navigation::NavigationSystem& nav, const api::Value& v) {
    if (v.isNil()) return 0;
    if (v.isNumber()) {
        const int i = static_cast<int>(v.asNumber());
        return i >= 0 && i < nav.agentTypeCount() ? i : -1;
    }
    return nav.settings().findAgentType(v.asString());
}

// El filtro de las consultas "For": el nombre del tipo de agente o
// {type = "Gigante", avoid = {"Lava"}, costs = {Agua = 5}}.
navigation::NavFilter navFilterArg(const navigation::NavigationSystem& nav, const api::Value& v) {
    navigation::NavFilter f;
    const api::Value& type = v.isObject() ? v["type"] : v;
    f.agent_type = navTypeArg(nav, type);
    if (f.agent_type < 0) throw api::Error("tipo de agente desconocido: " + type.asString());
    if (!v.isObject()) return f;
    const api::Value& avoid = v["avoid"];
    for (std::size_t i = 0; i < avoid.size(); ++i) {
        const int area = navAreaArg(nav, avoid[i]);
        if (area < 0) throw api::Error("area desconocida: " + avoid[i].asString());
        f.area_mask &= ~(1u << static_cast<unsigned>(area));
    }
    for (const auto& [name, cost] : v["costs"].fields()) {
        const int area = nav.settings().findArea(name);
        if (area < 0) throw api::Error("area desconocida: " + name);
        f.area_costs[static_cast<std::size_t>(area)] = static_cast<float>(cost.asNumber(-1.0));
    }
    return f;
}

api::Value navPathValue(const std::vector<Vec3>& path) {
    api::Value::Array out;
    out.reserve(path.size());
    for (const Vec3& p : path) out.emplace_back(p);
    return api::Value(std::move(out));
}

void registerNavigation3(Runtime& rt) {
    api::NativeApi& api = rt.native;
    api.property("Entity", "navAgentType", [&rt](api::Call& c) {
        const ecs::Entity x = rt.selfEntity(c);
        if (rt.navigation == nullptr) return api::Value(std::string());
        return api::Value(rt.navigation->settings().agentType(rt.navigation->agentType(x)).name);
    }, {}, {"", "Tipo de agente de su NavAgent (el nombre)", "texto"}, true);
    api.property("Entity", "isOnNavLink", [&rt](api::Call& c) {
        const ecs::Entity x = rt.selfEntity(c);
        return api::Value(rt.navigation != nullptr && rt.navigation->onLink(x));
    }, {}, {"", "Su NavAgent esta cruzando un NavMeshLink (un salto, una escalera...)", "booleano"}, true);

    api.function("Navigation.agentTypes", [&rt](api::Call&) {
        api::Value::Array out;
        if (rt.navigation != nullptr) {
            const navigation::NavigationSettings& s = rt.navigation->settings();
            for (int i = 0; i < s.agentTypeCount(); ++i) out.emplace_back(s.agentType(i).name);
        }
        return api::Value(std::move(out));
    }, {"", "Los tipos de agente del proyecto (el primero es el principal)", "lista de textos"});
    api.function("Navigation.areas", [&rt](api::Call&) {
        api::Value::Array out;
        if (rt.navigation != nullptr) {
            for (int i = 0; i < navigation::kNavAreaCount; ++i) out.emplace_back(rt.navigation->settings().areaName(i));
        }
        return api::Value(std::move(out));
    }, {"", "Las areas por indice: 0 Suelo, 1 Evitar y las del proyecto (\"\" = hueco sin usar)", "lista de textos"});
    api.function("Navigation.areaCost", [&rt](api::Call& c) {
        if (rt.navigation == nullptr) return api::Value(1.0);
        const int area = navAreaArg(*rt.navigation, c.arg(0));
        if (area < 0) throw api::Error("area desconocida: " + c.arg(0).asString());
        return api::Value(rt.navigation->areaCost(area));
    }, {"area", "Coste por metro de un area (nombre o indice) para todos los agentes", "numero"});
    api.function("Navigation.setAreaCost", [&rt](api::Call& c) {
        if (rt.navigation == nullptr) return api::Value(false);
        const int area = navAreaArg(*rt.navigation, c.arg(0));
        if (area < 0) throw api::Error("area desconocida: " + c.arg(0).asString());
        rt.navigation->setAreaCost(area, static_cast<float>(c.number(1)));
        return api::Value(true);
    }, {"area, coste", "Cambia en el juego el coste de un area para todos los agentes (negativo = el del proyecto)",
        "booleano"});
    api.function("Navigation.isReadyFor", [&rt](api::Call& c) {
        if (rt.navigation == nullptr) return api::Value(false);
        const int type = navTypeArg(*rt.navigation, c.arg(0));
        return api::Value(type >= 0 && rt.navigation->ready(type));
    }, {"tipo", "Hay malla para ese tipo de agente?", "booleano"});
    api.function("Navigation.findPathFor", [&rt](api::Call& c) {
        if (rt.navigation == nullptr) return api::Value{};
        const navigation::NavFilter filter = navFilterArg(*rt.navigation, c.arg(0));
        std::vector<Vec3> path;
        if (!rt.navigation->findPath(c.vec3(1), c.vec3(2), path, filter)) return api::Value{};
        return navPathValue(path);
    }, {"filtro, desde, hasta",
        "Camino para un tipo de agente (\"Gigante\") o con un filtro {type, avoid = {areas}, costs = {area = coste}}",
        "lista de Vec3 o nil"});
    api.function("Navigation.projectPointFor", [&rt](api::Call& c) {
        if (rt.navigation == nullptr) return api::Value{};
        const navigation::NavFilter filter = navFilterArg(*rt.navigation, c.arg(0));
        Vec3 result{};
        if (!rt.navigation->projectPoint(c.vec3(1), result, static_cast<float>(c.number(2, 2.0)), filter)) {
            return api::Value{};
        }
        return api::Value(result);
    }, {"filtro, Vec3, radio", "El punto mas cercano de la malla de un tipo de agente (o con un filtro)", "Vec3 o nil"});
    api.function("Navigation.randomPointFor", [&rt](api::Call& c) {
        if (rt.navigation == nullptr) return api::Value{};
        const navigation::NavFilter filter = navFilterArg(*rt.navigation, c.arg(0));
        Vec3 result{};
        if (!rt.navigation->randomPoint(c.vec3(1), static_cast<float>(c.number(2)), result, filter)) return api::Value{};
        return api::Value(result);
    }, {"filtro, centro, radio", "Un punto al azar de la malla de un tipo de agente (o con un filtro)", "Vec3 o nil"});
    api.function("Navigation.raycastFor", [&rt](api::Call& c) {
        const Vec3 to = c.vec3(2);
        Vec3 hit = to;
        bool clear = false;
        if (rt.navigation != nullptr) {
            const navigation::NavFilter filter = navFilterArg(*rt.navigation, c.arg(0));
            clear = rt.navigation->raycast(c.vec3(1), to, &hit, filter);
        }
        return api::Value(api::Value::Array{api::Value(clear), api::Value(hit)});
    }, {"filtro, desde, hasta", "Linea recta por la malla de un tipo de agente: llega?, punto del choque",
        "lista [booleano, Vec3]"});
    api.function("Navigation.bakeStatus", [&rt](api::Call&) {
        api::Value t = api::Value::object();
        const navigation::NavBakeStatus s =
            rt.navigation != nullptr ? rt.navigation->bakeStatus() : navigation::NavBakeStatus{};
        t.set("loaded", s.loaded);
        t.set("fileTiles", s.file_tiles);
        t.set("reused", s.reused);
        t.set("rebuilt", s.rebuilt);
        t.set("file", s.file);
        return t;
    }, {"", "La malla horneada (.crnav) de la escena: {loaded, fileTiles, reused, rebuilt, file}", "objeto"});

    // OnNavLinkStart / OnNavLinkEnd al objeto del agente: su Custom Event y el
    // nodo On Nav Link de su Visual Script, y onNavLinkStart/onNavLinkEnd de
    // sus scripts de C++.
    rt.onFrame(Phase::Events, [&rt](float) {
        if (rt.navigation == nullptr) return;
        const std::vector<navigation::NavLinkEvent> events = rt.navigation->takeLinkEvents();
        if (events.empty() || rt.world == nullptr) return;
        for (const navigation::NavLinkEvent& ev : events) {
            const ecs::Entity e = rt.entity(ev.agent);
            if (!e.valid()) continue;  // ya no existe
            const char* name = ev.start ? "OnNavLinkStart" : "OnNavLinkEnd";
            api::Value value = api::Value::object();
            value.set("type", ev.start ? "Start" : "End");
            value.set("link", rt.entityValue(rt.world->find(ev.link)));
            value.set("from", ev.from);
            value.set("to", ev.to);
            value.set("area", rt.navigation->settings().areaName(ev.area));
            for (const auto& fn : rt.hooks.event) fn(e, name, value);
            if (rt.message_listener) {
                rt.message_listener(e, name, rt.native.toJson(value).dump(-1, ' ', false, nlohmann::json::error_handler_t::replace));
            }
        }
    });
}

void registerNavigation(Runtime& rt) {
    api::NativeApi& api = rt.native;
    // Entidades con NavAgent: como el MoveTo del AIController de Unreal.
    api.method("Entity", "moveTo", [&rt](api::Call& c) {
        const ecs::Entity x = rt.selfEntity(c);
        const Vec3 target = c.vec3(0);
        return api::Value(rt.navigation != nullptr && rt.navigation->moveTo(x, target));
    }, {"Vec3", "Su NavAgent camina hasta alli por la malla", "booleano"});
    api.method("Entity", "stopMoving", [&rt](api::Call& c) {
        const ecs::Entity x = rt.selfEntity(c);
        if (rt.navigation != nullptr) rt.navigation->stop(x);
        return api::Value{};
    }, {"", "Se para"});
    api.property("Entity", "isMoving", [&rt](api::Call& c) {
        const ecs::Entity x = rt.selfEntity(c);
        return api::Value(rt.navigation != nullptr && rt.navigation->isMoving(x));
    }, {}, {"", "Su NavAgent va hacia un destino", "booleano"}, true);
    api.property("Entity", "remainingDistance", [&rt](api::Call& c) {
        const ecs::Entity x = rt.selfEntity(c);
        return api::Value(rt.navigation != nullptr ? rt.navigation->remainingDistance(x) : 0.0f);
    }, {}, {"", "Metros que le quedan por el camino", "numero"}, true);
    api.property("Entity", "navVelocity", [&rt](api::Call& c) {
        const ecs::Entity x = rt.selfEntity(c);
        return api::Value(rt.navigation != nullptr ? rt.navigation->agentVelocity(x) : Vec3{});
    }, {}, {"", "Velocidad de su NavAgent", "Vec3"}, true);

    // Navigation: consultas de la malla.
    api.function("Navigation.isReady", [&rt](api::Call&) {
        return api::Value(rt.navigation != nullptr && rt.navigation->ready());
    }, {"", "Hay malla de navegacion?", "booleano"});
    api.function("Navigation.findPath", [&rt](api::Call& c) {
        const Vec3 from = c.vec3(0);
        const Vec3 to = c.vec3(1);
        std::vector<Vec3> path;
        if (rt.navigation == nullptr || !rt.navigation->findPath(from, to, path)) return api::Value{};
        api::Value::Array out;
        out.reserve(path.size());
        for (const Vec3& p : path) out.emplace_back(p);
        return api::Value(std::move(out));
    }, {"desde, hasta", "Camino por la malla (los puntos de giro)", "lista de Vec3 o nil"});
    api.function("Navigation.projectPoint", [&rt](api::Call& c) {
        const Vec3 point = c.vec3(0);
        const float extent = static_cast<float>(c.number(1, 2.0));
        Vec3 result{};
        if (rt.navigation == nullptr || !rt.navigation->projectPoint(point, result, extent)) return api::Value{};
        return api::Value(result);
    }, {"Vec3, radio", "El punto de la malla mas cercano", "Vec3 o nil"});
    api.function("Navigation.randomPoint", [&rt](api::Call& c) {
        const Vec3 center = c.vec3(0);
        const float radius = static_cast<float>(c.number(1));
        Vec3 result{};
        if (rt.navigation == nullptr || !rt.navigation->randomPoint(center, radius, result)) return api::Value{};
        return api::Value(result);
    }, {"centro, radio", "Un punto al azar de la malla", "Vec3 o nil"});
    // [true, hasta] si la linea recta por la malla llega; si no, [false, punto del choque].
    api.function("Navigation.raycast", [&rt](api::Call& c) {
        const Vec3 from = c.vec3(0);
        const Vec3 to = c.vec3(1);
        Vec3 hit = to;
        const bool clear = rt.navigation != nullptr && rt.navigation->raycast(from, to, &hit);
        return api::Value(api::Value::Array{api::Value(clear), api::Value(hit)});
    }, {"desde, hasta", "Linea recta por la malla: llega?, punto del choque", "lista [booleano, Vec3]"});
    registerNavigation3(rt);
}

// --- Character Controller -------------------------------------------------------------
//
//   flags = entity().move(Vec3(0, 0, -speed * dt));  // Move de Unity
//   entity().isGrounded() / entity().setMoveInput(dir, corriendo) / entity().jump()
//   entity().characterState()                       // grounded, velocity, ground...
//
// CharacterController.Sides / Above / Below: bits de lo que devuelve move()
// (y de characterState().flags).

void registerCharacter(Runtime& rt) {
    api::NativeApi& api = rt.native;
    const auto constant = [&api](const char* name, std::uint32_t bit, const char* what) {
        api.property("CharacterController", name, [bit](api::Call&) { return api::Value(bit); }, {},
                     {"", what, "numero"});
    };
    constant("Sides", physics::PhysicsSystem::kCollidedSides, "Bit de move(): choco por los lados");
    constant("Above", physics::PhysicsSystem::kCollidedAbove, "Bit de move(): choco por arriba");
    constant("Below", physics::PhysicsSystem::kCollidedBelow, "Bit de move(): toca el suelo");

    api.method("Entity", "move", [&rt](api::Call& c) {
        const ecs::Entity x = rt.selfEntity(c);
        const Vec3 displacement = c.vec3(0);
        if (rt.physics == nullptr) return api::Value(0);
        return api::Value(rt.physics->moveCharacter(rt.requireWorld(), x, displacement));
    }, {"Vec3", "Mueve su CharacterController ya, chocando y deslizando (Move de Unity)",
        "numero (bits de CharacterController.Sides / Above / Below)"});
    api.method("Entity", "isGrounded", [&rt](api::Call& c) {
        const ecs::Entity x = rt.selfEntity(c);
        return api::Value(rt.physics != nullptr && rt.physics->characterState(x).grounded);
    }, {"", "Su CharacterController esta en el suelo?", "booleano"});
    api.method("Entity", "isCrouching", [&rt](api::Call& c) {
        const ecs::Entity x = rt.selfEntity(c);
        return api::Value(rt.physics != nullptr && rt.physics->characterState(x).crouching);
    }, {"", "Su CharacterController esta agachado?", "booleano"});
    api.method("Entity", "setMoveInput", [&rt](api::Call& c) {
        const ecs::Entity x = rt.selfEntity(c);
        const Vec3 direction = c.vec3(0);
        const bool run = c.boolean(1, false);
        if (rt.physics != nullptr) rt.physics->setCharacterInput(x, direction, run);
        return api::Value{};
    }, {"Vec3, corriendo", "Movimiento integrado: direccion en el mundo (0..1) hasta la siguiente llamada"});
    api.method("Entity", "jump", [&rt](api::Call& c) {
        const ecs::Entity x = rt.selfEntity(c);
        const float height = static_cast<float>(c.number(0, -1.0));
        return api::Value(rt.physics != nullptr && rt.physics->characterJump(x, height));
    }, {"altura", "Salta (sin altura: la del componente)", "booleano (false si no puede)"});
    api.method("Entity", "setCrouch", [&rt](api::Call& c) {
        const ecs::Entity x = rt.selfEntity(c);
        const bool crouch = c.boolean(0);
        if (rt.physics != nullptr) rt.physics->setCharacterCrouch(x, crouch);
        return api::Value{};
    }, {"true", "Se agacha (o se levanta si cabe)"});
    api.method("Entity", "addCharacterVelocity", [&rt](api::Call& c) {
        const ecs::Entity x = rt.selfEntity(c);
        const Vec3 velocity = c.vec3(0);
        if (rt.physics != nullptr) rt.physics->addCharacterVelocity(x, velocity);
        return api::Value{};
    }, {"Vec3", "Suma velocidad a su CharacterController (empujones, saltos)"});
    api.method("Entity", "characterState", [&rt](api::Call& c) {
        const ecs::Entity x = rt.selfEntity(c);
        if (rt.physics == nullptr) return api::Value{};
        const physics::PhysicsSystem::CharacterState s = rt.physics->characterState(x);
        if (!s.valid) return api::Value{};
        static constexpr const char* kGround[] = {"OnGround", "OnSteepGround", "NotSupported", "InAir"};
        api::Value t = api::Value::object();
        t.set("grounded", s.grounded);
        t.set("groundState", kGround[static_cast<int>(s.ground_state)]);
        t.set("crouching", s.crouching);
        t.set("velocity", s.velocity);
        t.set("groundNormal", s.ground_normal);
        t.set("groundPoint", s.ground_point);
        t.set("groundVelocity", s.ground_velocity);
        if (s.ground.valid()) t.set("ground", rt.entityValue(s.ground));
        t.set("flags", s.collision_flags);
        t.set("jumps", s.jumps_used);
        return t;
    }, {"", "Estado de su CharacterController",
        "nil o {grounded, groundState, crouching, velocity, groundNormal, groundPoint, groundVelocity, ground, flags, "
        "jumps}"});
}

}  // namespace

void registerRigApi(Runtime& rt) {
    registerBones(rt);
    registerBlendShapes(rt);
    registerIK(rt);
    registerRagdoll(rt);
    registerNavigation(rt);
    registerCharacter(rt);
}

}  // namespace cramion::scripting::native
