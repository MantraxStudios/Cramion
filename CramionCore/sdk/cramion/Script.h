// Cramion C++ scripting: lo que incluyen los scripts del juego.
//
//   // Assets/Scripts/Jugador.cpp
//   #include <cramion/Script.h>
//   using namespace cramion;
//
//   class Jugador : public Script {
//   public:
//       // Propiedades: salen en el Inspector con su tipo (como en Unity).
//       Property<float> velocidad{this, "velocidad", 5.0f, Range(0, 20), Tooltip("Metros por segundo")};
//       Property<Prefab> bala{this, "bala"};                 // arrastrar un prefab
//       Property<Entity> objetivo{this, "objetivo"};          // arrastrar un objeto de la escena
//       Property<Entity> luz{this, "luz", {}, Requires("Light")};  // un objeto con Light
//       Property<AudioClip> disparo{this, "disparo"};
//       Property<Color> tinte{this, "tinte", Color(1, 0.5f, 0)};
//       Property<int> modo{this, "modo", 0, Options{"Andar", "Correr", "Volar"}};
//       Property<std::vector<Entity>> puntos{this, "puntos"};
//
//       void update(float dt) override {
//           Vec3 mover{Input::axis("Horizontal"), 0.0f, -Input::axis("Vertical")};
//           entity().translate(mover * (velocidad * dt));
//           if (Input::keyDown("Space")) Scene::instantiate(bala, entity().position());
//           Audio::playOneShot(disparo);                       // toda la API del motor, en C++
//       }
//   };
//   CRAMION_SCRIPT(Jugador)
//
// Corren en un proceso aparte (CramionScriptHost): si un script falla
// (puntero nulo, excepcion, recursion infinita, bucle sin fin) el motor
// sigue, muestra el error con el archivo y la linea y desactiva ese script.
//
// API: lo escrito aqui (Entity, Scene, Input, Physics, Time, Debug, CVars)
// mas TODA la API del motor generada en Api.gen.h (Audio, UI, Navigation,
// Network, Graphics, Prefs, Voxel, Mesh, Animator...), con Value como tipo
// de los argumentos y del resultado. Api::call llama a cualquier cosa de la
// API por su nombre. Pruebas automaticas: cramion/Test.h.
#pragma once

#include "Coroutine.h"
#include "CppProtocol.h"
#include "Types.h"
#include "Value.h"

#include <cstdint>
#include <cstdlib>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace cramion {

class Script;

namespace detail {
extern const cppproto::Api* g_api;
extern cppproto::EventArgs g_event;

// Las llamadas sin respuesta se juntan y van en un solo mensaje (antes de la
// siguiente que si espera respuesta y al terminar el evento).
void queue(cppproto::Rpc op, const cppproto::Writer& w);
void flush();

// La API solo funciona en el hilo que ejecuta los scripts (awake, update,
// callbacks...): el canal con el motor va por turnos y una llamada desde otro
// hilo cruzaria las respuestas. Desde otro hilo no se envia nada, se devuelve
// un valor vacio y el error sale en la Consola (desde el hilo de los scripts,
// en el siguiente evento). true si es otro hilo.
bool offScriptThread(cppproto::Rpc op);
bool offScriptThread(std::string_view what);

// Una llamada al motor: los argumentos y un lector de la respuesta.
inline cppproto::Reader rpc(cppproto::Rpc op, const cppproto::Writer& w = {}) {
    if (offScriptThread(op)) return cppproto::Reader(nullptr, 0);
    flush();
    const void* reply = nullptr;
    std::uint32_t size = 0;
    if (g_api != nullptr) size = g_api->rpc(static_cast<std::uint32_t>(op), w.bytes.data(), static_cast<std::uint32_t>(w.bytes.size()), &reply);
    return cppproto::Reader(reply, reply != nullptr ? size : 0);
}

// Puente a la API del motor en JSON
// ({"op":"call|get|set","fn":"Audio.playOneShot","self":v,"key":"x","args":[...],"value":v})
// y su resultado (nil si fallo: el error sale en la Consola). Lo usa
// apiFast cuando el motor no da ids (fuera de Play) y Api::send.
Value apiRequest(const Value& request);
// La API por indice y en binario (Api.gen.h la usa por las de abajo): cada
// clave ("Audio.playOneShot", el metodo "translate" de una entidad...) se
// resuelve una vez por sesion y despues va su id con los valores en binario,
// sin JSON. Los set de propiedades y las funciones que no devuelven nada (su
// documentacion no dice "Devuelve") van en el lote, sin esperar al motor: se
// envian antes de la siguiente llamada que si espera respuesta y al terminar
// el evento, en orden. self: nullptr en las tablas. Nil si fallo (el error sale
// en la Consola; los de las que van en lote, en la del motor).
Value apiFast(cppproto::ApiOp op, std::string_view key, const Value* self, const Value* args, std::size_t count);
// Los argumentos opcionales que no se pasan llegan como nil: los del final no se envian.
inline Values trimNils(Values args) {
    while (!args.empty() && args.back().isNil()) args.pop_back();
    return args;
}
// Una funcion de la API ("Audio.playOneShot").
inline Value api(std::string_view fn, Values args) {
    args = trimNils(std::move(args));
    return apiFast(cppproto::ApiOp::Call, fn, nullptr, args.data(), args.size());
}
// Un metodo de un objeto del motor (entidad o handle: "translate", "apply").
inline Value apiMethod(const Value& self, std::string_view fn, Values args) {
    args = trimNils(std::move(args));
    return apiFast(cppproto::ApiOp::Call, fn, &self, args.data(), args.size());
}
// Una propiedad de una tabla ("Time.timeScale").
inline Value apiGet(std::string_view fn) { return apiFast(cppproto::ApiOp::Get, fn, nullptr, nullptr, 0); }
inline void apiSet(std::string_view fn, const Value& v) { apiFast(cppproto::ApiOp::Set, fn, nullptr, &v, 1); }
// Una propiedad de un objeto del motor.
inline Value apiGetField(const Value& self, std::string_view key) { return apiFast(cppproto::ApiOp::Get, key, &self, nullptr, 0); }
inline void apiSetField(const Value& self, std::string_view key, const Value& v) {
    apiFast(cppproto::ApiOp::Set, key, &self, &v, 1);
}
// Un Writer para armar mensajes del hilo de los scripts sin reservar memoria
// en cada llamada (vacio; comprobar antes offScriptThread).
inline cppproto::Writer& scratchWriter() {
    static cppproto::Writer w;
    w.bytes.clear();
    return w;
}
}  // namespace detail

namespace detail {
// Un color con su alfa para la API (una lista: el Vec3 del lote no lleva alfa).
inline Value drawColor(const Color& c) { return Value(Values{Value(c.r), Value(c.g), Value(c.b), Value(c.a)}); }
// Debug.drawEnabled, preguntado como mucho cada 30 frames: en un juego sin
// debug.draw.InGame, Debug::draw* no manda nada (antes iba en el lote y el
// motor lo tiraba). Un cambio de la CVar se nota en medio segundo.
inline bool drawOn() {
    static std::uint64_t asked = ~0ull;
    static bool on = true;
    const std::uint64_t frame = g_event.frame;
    if (asked == ~0ull || frame < asked || frame - asked >= 30) {
        asked = frame;
        on = apiGet("Debug.drawEnabled").asBool(true);
    }
    return on;
}
}  // namespace detail

// --- Debug ---
namespace Debug {
/// Escribe en la Consola (y en la Consola C++).
inline void log(std::string_view text) {
    cppproto::Writer w;
    w.u32(0).str(text);
    detail::rpc(cppproto::Rpc::Log, w);  // al momento: si el script falla despues, el mensaje ya salio
}
/// Aviso (amarillo) en la Consola.
inline void warning(std::string_view text) {
    cppproto::Writer w;
    w.u32(1).str(text);
    detail::rpc(cppproto::Rpc::Log, w);
}
/// Error (rojo) en la Consola.
inline void error(std::string_view text) {
    cppproto::Writer w;
    w.u32(2).str(text);
    detail::rpc(cppproto::Rpc::Log, w);
}

// --- Dibujo de depuracion en el mundo (Debug.drawLine... de la API) ---
// Se ve en el Play del editor (vistas de Escena y Juego) y, en el juego
// exportado, con la CVar debug.draw.InGame. duration: segundos del juego
// (0 = un frame); depthTest false: se ve a traves de la geometria. Van en el
// lote (sin esperar al motor).
/// Linea de depuracion de `from` a `to`.
inline void drawLine(const Vec3& from, const Vec3& to, const Color& color = Color(1, 1, 1), float duration = 0.0f,
                     bool depthTest = true) {
    if (!detail::drawOn()) return;
    detail::api("Debug.drawLine", Values{Value(from), Value(to), detail::drawColor(color), Value(duration), Value(depthTest)});
}
/// Rayo de depuracion: de origin a origin + direction.
inline void drawRay(const Vec3& origin, const Vec3& direction, const Color& color = Color(1, 1, 1), float duration = 0.0f,
                    bool depthTest = true) {
    if (!detail::drawOn()) return;
    detail::api("Debug.drawRay", Values{Value(origin), Value(direction), detail::drawColor(color), Value(duration), Value(depthTest)});
}
/// Esfera de alambre de depuracion.
inline void drawSphere(const Vec3& center, float radius, const Color& color = Color(1, 1, 1), float duration = 0.0f,
                       bool depthTest = true) {
    if (!detail::drawOn()) return;
    detail::api("Debug.drawSphere", Values{Value(center), Value(radius), detail::drawColor(color), Value(duration), Value(depthTest)});
}
/// Caja de alambre de depuracion (size: tamano entero; rotation: su giro).
inline void drawBox(const Vec3& center, const Vec3& size, const Quat& rotation = Quat{}, const Color& color = Color(1, 1, 1),
                    float duration = 0.0f, bool depthTest = true) {
    if (!detail::drawOn()) return;
    detail::api("Debug.drawBox", Values{Value(center), Value(size), Value(rotation), detail::drawColor(color), Value(duration),
                                        Value(depthTest)});
}
/// Flecha de depuracion de `from` a `to` (head: largo de la punta en metros; <= 0, automatico).
inline void drawArrow(const Vec3& from, const Vec3& to, const Color& color = Color(1, 1, 1), float duration = 0.0f,
                      bool depthTest = true, float head = -1.0f) {
    if (!detail::drawOn()) return;
    detail::api("Debug.drawArrow", Values{Value(from), Value(to), detail::drawColor(color), Value(duration), Value(depthTest),
                                          Value(head)});
}
/// Texto de depuracion en el mundo, centrado en `position` (size: alto en pixeles).
/// Por defecto se lee a traves de todo (depthTest false).
inline void drawText(const Vec3& position, std::string_view text, const Color& color = Color(1, 1, 1), float duration = 0.0f,
                     float size = 14.0f, bool depthTest = false) {
    if (!detail::drawOn()) return;
    detail::api("Debug.drawText", Values{Value(position), Value(text), detail::drawColor(color), Value(duration), Value(depthTest),
                                         Value(size)});
}
}  // namespace Debug

enum class ForceMode : std::uint32_t { Force = 0, Acceleration = 1, Impulse = 2, VelocityChange = 3 };

// --- Entity ---
class Entity {
public:
    Entity() = default;
    explicit Entity(std::uint64_t id) : id_(id) {}
    /// Identificador de la entidad (0 = ninguna).
    std::uint64_t id() const { return id_; }
    /// Existe todavia (no se ha destruido).
    bool valid() const { return id_ != 0 && u32(cppproto::Rpc::Valid) != 0; }
    explicit operator bool() const { return valid(); }
    bool operator==(const Entity& o) const { return id_ == o.id_; }
    bool operator!=(const Entity& o) const { return id_ != o.id_; }

    /// Nombre del objeto (el de la Jerarquia).
    std::string name() const { return str(cppproto::Rpc::GetName); }
    /// Cambia el nombre del objeto.
    void setName(std::string_view n) const {
        cppproto::Writer w;
        w.u64(id_).str(n);
        detail::queue(cppproto::Rpc::SetName, w);
    }
    /// Su etiqueta (Tag).
    std::string tag() const { return str(cppproto::Rpc::GetTag); }

    /// Posicion en el mundo.
    Vec3 position() const { return vec(cppproto::VecGet::WorldPosition); }
    /// Posicion respecto a su padre.
    Vec3 localPosition() const { return vec(cppproto::VecGet::LocalPosition); }
    /// Giro local en grados (X, Y, Z), como en el Inspector.
    Vec3 rotation() const { return vec(cppproto::VecGet::Euler); }  // grados (locales)
    /// Escala local.
    Vec3 scale() const { return vec(cppproto::VecGet::Scale); }
    /// Su delante en el mundo (-Z local).
    Vec3 forward() const { return vec(cppproto::VecGet::Forward); }
    /// Su derecha en el mundo (+X local).
    Vec3 right() const { return vec(cppproto::VecGet::Right); }
    /// Su arriba en el mundo (+Y local).
    Vec3 up() const { return vec(cppproto::VecGet::Up); }
    /// Pone la posicion en el mundo.
    void setPosition(const Vec3& v) const { set(cppproto::VecSet::WorldPosition, v); }
    /// Pone la posicion respecto a su padre.
    void setLocalPosition(const Vec3& v) const { set(cppproto::VecSet::LocalPosition, v); }
    /// Pone el giro local en grados (X, Y, Z).
    void setRotation(const Vec3& degrees) const { set(cppproto::VecSet::Euler, degrees); }
    /// Pone la escala local.
    void setScale(const Vec3& v) const { set(cppproto::VecSet::Scale, v); }
    /// Mueve d metros (en el mundo).
    void translate(const Vec3& d) const { set(cppproto::VecSet::Translate, d); }
    /// Gira estos grados (X, Y, Z).
    void rotate(const Vec3& degrees) const { set(cppproto::VecSet::Rotate, degrees); }
    /// Gira para mirar a un punto del mundo.
    void lookAt(const Vec3& target) const { set(cppproto::VecSet::LookAt, target); }
    /// Pone el giro local como cuaternion (un Quat; va en el lote, sin esperar al motor).
    void setQuaternion(const Value& q) const {
        if (q.type() != Value::Type::Quat) {
            set("quaternion", q);  // otro tipo: por la API (da el error si no vale)
            return;
        }
        if (detail::offScriptThread(cppproto::Rpc::SetTransforms)) return;
        const Quat r = q.asQuat();
        cppproto::Writer& w = detail::scratchWriter();
        w.u32(1).u32(cppproto::TransformRotation).u64(id_).f32(r.x).f32(r.y).f32(r.z).f32(r.w);
        detail::queue(cppproto::Rpc::SetTransforms, w);
    }

    /// Esta activo en la escena.
    bool active() const { return u32(cppproto::Rpc::GetActive) != 0; }
    /// Activa o desactiva el objeto (y sus hijos).
    void setActive(bool on) const {
        cppproto::Writer w;
        w.u64(id_).u32(on ? 1 : 0);
        detail::queue(cppproto::Rpc::SetActive, w);
    }
    /// Su padre en la Jerarquia (no valida si no tiene).
    Entity parent() const {
        cppproto::Writer w;
        w.u64(id_);
        auto r = detail::rpc(cppproto::Rpc::Parent, w);
        return Entity(r.u64());
    }
    /// Lo pone como hijo de p conservando su posicion en el mundo (Entity{} = a la raiz).
    void setParent(const Entity& p) const { set("parent", p.id() != 0 ? Value(p) : Value()); }
    /// Lo borra de la escena (al final del frame).
    void destroy() const {
        cppproto::Writer w;
        w.u64(id_);
        detail::queue(cppproto::Rpc::Destroy, w);
    }

    // Componentes por su nombre ("Light", "Rigidbody", "AudioSource"...).
    /// Tiene ese componente ("Light", "Rigidbody", "AudioSource"...).
    bool has(std::string_view component) const { return strU32(cppproto::Rpc::HasComponent, component) != 0; }
    /// Le pone un componente por su nombre.
    bool add(std::string_view component) const { return strU32(cppproto::Rpc::AddComponent, component) != 0; }
    /// Todos los campos de un componente (objeto JSON).
    Value component(std::string_view type) const {
        cppproto::Writer w;
        w.u64(id_).str(type);
        auto r = detail::rpc(cppproto::Rpc::GetComponent, w);
        return Value::parse(r.str());
    }
    /// Cambia varios campos de un componente a la vez.
    bool setComponent(std::string_view type, const Value& fields) const {
        cppproto::Writer w;
        w.u64(id_).str(type).str(fields.toJson());
        auto r = detail::rpc(cppproto::Rpc::SetComponent, w);
        return r.u32() != 0;
    }
    // Un campo ("intensity", "material.friction", "chains[1].pull").
    /// Un campo de un componente: field("Light", "intensity").
    Value field(std::string_view component, std::string_view path) const {
        cppproto::Writer w;
        w.u64(id_).str(component).str(path);
        auto r = detail::rpc(cppproto::Rpc::GetField, w);
        const bool ok = r.u32() != 0;
        const std::string text = r.str();
        if (!ok) return {};
        const Value v = Value::parse(text);
        return v.isNil() && !text.empty() && text != "null" ? Value(text) : v;  // texto sin comillas
    }
    /// Cambia un campo: setField("Light", "intensity", 2.0f).
    bool setField(std::string_view component, std::string_view path, const Value& value) const {
        cppproto::Writer w;
        w.u64(id_).str(component).str(path).str(value.toJson());
        auto r = detail::rpc(cppproto::Rpc::SetField, w);
        return r.u32() != 0;
    }
    /// Un campo numerico de un componente.
    float getFloat(std::string_view component, std::string_view path) const { return field(component, path).asFloat(); }
    /// Un campo verdadero/falso de un componente.
    bool getBool(std::string_view component, std::string_view path) const { return field(component, path).asBool(); }
    /// Cambia un campo numerico de un componente.
    bool setFloat(std::string_view component, std::string_view path, float v) const { return setField(component, path, v); }
    /// Cambia un campo verdadero/falso de un componente.
    bool setBool(std::string_view component, std::string_view path, bool v) const { return setField(component, path, v); }

    // Fisica (Rigidbody o Character Controller).
    /// Velocidad (Rigidbody o Character Controller), m/s.
    Vec3 velocity() const { return vec(cppproto::VecGet::Velocity); }
    /// Pone la velocidad del Rigidbody.
    void setVelocity(const Vec3& v) const { set(cppproto::VecSet::Velocity, v); }
    /// Velocidad de giro del Rigidbody.
    Vec3 angularVelocity() const { return vec(cppproto::VecGet::AngularVelocity); }
    /// Pone la velocidad de giro del Rigidbody.
    void setAngularVelocity(const Vec3& v) const { set(cppproto::VecSet::AngularVelocity, v); }
    /// Empuja el Rigidbody (fuerza, aceleracion, impulso o cambio de velocidad).
    void addForce(const Vec3& f, ForceMode mode = ForceMode::Force) const {
        float v[3] = {f.x, f.y, f.z};
        cppproto::Writer w;
        w.u64(id_).vec3(v).u32(static_cast<std::uint32_t>(mode));
        detail::queue(cppproto::Rpc::AddForce, w);
    }

    // Character Controller.
    /// Character Controller: mueve chocando con el mundo; devuelve con que choco (bits).
    std::uint32_t move(const Vec3& d) const {
        float v[3] = {d.x, d.y, d.z};
        cppproto::Writer w;
        w.u64(id_).vec3(v);
        auto r = detail::rpc(cppproto::Rpc::CharMove, w);
        return r.u32();
    }
    /// Character Controller: esta en el suelo.
    bool isGrounded() const { return u32(cppproto::Rpc::CharGrounded) != 0; }
    /// Character Controller: hacia donde andar (con su velocidad, gravedad y escalones).
    void setMoveInput(const Vec3& dir, bool run = false) const {
        float v[3] = {dir.x, dir.y, dir.z};
        cppproto::Writer w;
        w.u64(id_).vec3(v).u32(run ? 1 : 0);
        detail::queue(cppproto::Rpc::CharInput, w);
    }
    /// Character Controller: salta (altura en metros; -1 = la del componente).
    bool jump(float height = -1.0f) const {
        cppproto::Writer w;
        w.u64(id_).f32(height);
        auto r = detail::rpc(cppproto::Rpc::CharJump, w);
        return r.u32() != 0;
    }
    /// Character Controller: agacharse o levantarse.
    void setCrouch(bool on) const {
        cppproto::Writer w;
        w.u64(id_).u32(on ? 1 : 0);
        detail::queue(cppproto::Rpc::CharCrouch, w);
    }

    // Cualquier metodo o propiedad de la entidad en la API (Entity:metodo, Entity.campo).
    /// Cualquier metodo de la API de la entidad: call("playSound", {"Audio/x.wav"}).
    Value call(std::string_view method, Values args = {}) const { return detail::apiMethod(Value(*this), method, std::move(args)); }
    /// Cualquier propiedad de la API de la entidad.
    Value get(std::string_view field_name) const { return detail::apiGetField(Value(*this), field_name); }
    /// Cambia una propiedad de la API de la entidad.
    void set(std::string_view field_name, const Value& v) const { detail::apiSetField(Value(*this), field_name, v); }

    /// El script de C++ de tipo T de este objeto (nullptr si no tiene): como GetComponent<T>() de Unity.
    /// auto* marcador = Scene::find("Marcador").script<Marcador>();
    template <class T>
    T* script() const;

    // Metodos y propiedades de la API generados (entity().playSound(...), entity().moveTo(...)...).
#include "EntityApi.gen.inc"

private:
    std::uint32_t u32(cppproto::Rpc op) const {
        cppproto::Writer w;
        w.u64(id_);
        auto r = detail::rpc(op, w);
        return r.u32();
    }
    std::uint32_t strU32(cppproto::Rpc op, std::string_view s) const {
        cppproto::Writer w;
        w.u64(id_).str(s);
        auto r = detail::rpc(op, w);
        return r.u32();
    }
    std::string str(cppproto::Rpc op) const {
        cppproto::Writer w;
        w.u64(id_);
        auto r = detail::rpc(op, w);
        return r.str();
    }
    Vec3 vec(cppproto::VecGet which) const {
        cppproto::Writer w;
        w.u64(id_).u32(static_cast<std::uint32_t>(which));
        auto r = detail::rpc(cppproto::Rpc::GetVec, w);
        float v[3] = {0, 0, 0};
        r.vec3(v);
        return {v[0], v[1], v[2]};
    }
    void set(cppproto::VecSet which, const Vec3& value) const {
        float v[3] = {value.x, value.y, value.z};
        cppproto::Writer w;
        w.u64(id_).u32(static_cast<std::uint32_t>(which)).vec3(v);
        detail::queue(cppproto::Rpc::SetVec, w);
    }
    std::uint64_t id_ = 0;
};

inline Value::Value(const Entity& e) : type_(Type::Entity), id_(e.id()) {}
inline Entity Value::asEntity() const { return Entity(type_ == Type::Entity ? id_ : 0); }
inline Value::operator Entity() const { return asEntity(); }
inline Value Value::call(std::string_view method, Values args) const { return detail::apiMethod(*this, method, std::move(args)); }
inline Value Value::get(std::string_view field) const { return detail::apiGetField(*this, field); }
inline void Value::setField(std::string_view field, const Value& v) const { detail::apiSetField(*this, field, v); }

// Bits de Entity::move (lo que toco).
constexpr std::uint32_t kCollidedSides = 1, kCollidedAbove = 2, kCollidedBelow = 4;

struct Collision {
    Entity other;
    Vec3 point;
    Vec3 normal;
    Vec3 relativeVelocity;
};

/// Navegacion: el NavAgent del objeto cruza un NavMeshLink (onNavLinkStart / onNavLinkEnd).
struct NavLinkEvent {
    Entity link;       // la entidad del NavMeshLink
    Vec3 from;         // donde empieza el tramo (en el sentido en que lo cruza)
    Vec3 to;           // donde acaba
    std::string area;  // "Suelo", "Evitar" o una del proyecto
};

// --- Referencias a assets (se arrastran en el Inspector) ---
enum class AssetKind : int { Model = 1, Environment = 2, Scene = 3, AnimatorController = 4, AnimationClip = 5, Material = 6,
                             Prefab = 7, RenderTexture = 8, StateMachine = 9 };
template <AssetKind K>
struct AssetRef {
    std::string uuid;
    std::string path;  // dentro de Assets
    /// Existe todavia (no se ha destruido).
    bool valid() const { return !uuid.empty() || !path.empty(); }
    explicit operator bool() const { return valid(); }
    operator Value() const { return Value(path.empty() ? uuid : path); }  // lo que aceptan las funciones de la API
};
using Model = AssetRef<AssetKind::Model>;
using Material = AssetRef<AssetKind::Material>;
using Prefab = AssetRef<AssetKind::Prefab>;
using SceneAsset = AssetRef<AssetKind::Scene>;
using AnimatorController = AssetRef<AssetKind::AnimatorController>;
using AnimationClip = AssetRef<AssetKind::AnimationClip>;
using RenderTexture = AssetRef<AssetKind::RenderTexture>;
using EnvironmentAsset = AssetRef<AssetKind::Environment>;
using StateMachineAsset = AssetRef<AssetKind::StateMachine>;

// Archivos sueltos de Assets (imagenes, sonidos, codigo, shaders...).
enum class FileKind : int { Texture = 0, Audio = 1, Source = 2, Shader = 3, Any = 4 };
template <FileKind K>
struct FileRef {
    std::string path;
    /// Existe todavia (no se ha destruido).
    bool valid() const { return !path.empty(); }
    explicit operator bool() const { return valid(); }
    operator Value() const { return Value(path); }
};
using Texture = FileRef<FileKind::Texture>;
using AudioClip = FileRef<FileKind::Audio>;
using SourceFile = FileRef<FileKind::Source>;  // un .cpp / .h del proyecto
using ShaderFile = FileRef<FileKind::Shader>;
using AnyFile = FileRef<FileKind::Any>;

// --- Opciones de las propiedades ---
struct Range {
    double min, max;
    Range(double a, double b) : min(a), max(b) {}
};
struct Tooltip {
    const char* text;
    explicit Tooltip(const char* t) : text(t) {}
};
struct Header {
    const char* text;
    explicit Header(const char* t) : text(t) {}
};
struct Label {
    const char* text;
    explicit Label(const char* t) : text(t) {}
};
struct Options {
    std::vector<std::string> names;
    Options(std::initializer_list<const char*> list) {
        for (const char* n : list) names.emplace_back(n);
    }
};
// Una entidad que tenga ese componente ("Light", "Rigidbody"...).
struct Requires {
    const char* component;
    explicit Requires(const char* c) : component(c) {}
};

namespace detail {

struct PropInfo {
    std::string name, label, tooltip, header;
    std::string kind;     // bool, int, float, string, vec2, vec3, color, entity, asset, file, enum, list
    std::string element;  // listas: el tipo de cada elemento
    std::string type;     // asset: tipo; file: clase; entity: componente requerido
    bool has_range = false;
    double min = 0.0, max = 0.0;
    std::vector<std::string> options;
    Value default_value;
};

class PropertyBase {
public:
    PropertyBase(Script* owner, const char* name);
    virtual ~PropertyBase() = default;
    virtual void load(const Value& v) = 0;
    virtual PropInfo info() const = 0;
    // El valor actual (recarga en caliente: se guarda y se vuelve a poner).
    virtual Value current() const = 0;
    const std::string& name() const { return name_; }

protected:
    std::string name_;
    std::string label_, tooltip_, header_, requires_;
    bool has_range_ = false;
    double min_ = 0.0, max_ = 0.0;
    std::vector<std::string> options_;

    void option(const Range& r) {
        has_range_ = true;
        min_ = r.min;
        max_ = r.max;
    }
    void option(const Tooltip& t) { tooltip_ = t.text; }
    void option(const Header& h) { header_ = h.text; }
    void option(const Label& l) { label_ = l.text; }
    void option(const Options& o) { options_ = o.names; }
    void option(const Requires& r) { requires_ = r.component; }
};

// Como se describe y se lee cada tipo.
template <typename T>
struct PropType;
template <>
struct PropType<bool> {
    static const char* kind() { return "bool"; }
    static bool load(const Value& v, bool fb) { return v.isNil() ? fb : v.asBool(); }
    static Value save(bool v) { return v; }
};
template <typename T>
struct PropTypeNumber {
    static const char* kind() { return std::is_integral_v<T> ? "int" : "float"; }
    static T load(const Value& v, T fb) { return v.isNil() ? fb : static_cast<T>(v.asNumber()); }
    static Value save(T v) { return static_cast<double>(v); }
};
template <> struct PropType<int> : PropTypeNumber<int> {};
template <> struct PropType<long long> : PropTypeNumber<long long> {};
template <> struct PropType<unsigned> : PropTypeNumber<unsigned> {};
template <> struct PropType<float> : PropTypeNumber<float> {};
template <> struct PropType<double> : PropTypeNumber<double> {};
template <>
struct PropType<std::string> {
    static const char* kind() { return "string"; }
    static std::string load(const Value& v, const std::string& fb) { return v.isNil() ? fb : v.asString(); }
    static Value save(const std::string& v) { return v; }
};
template <>
struct PropType<Vec2> {
    static const char* kind() { return "vec2"; }
    static Vec2 load(const Value& v, Vec2 fb) { return v.isNil() ? fb : v.asVec2(); }
    static Value save(Vec2 v) { return Vec3{v.x, v.y, 0.0f}; }
};
template <>
struct PropType<Vec3> {
    static const char* kind() { return "vec3"; }
    static Vec3 load(const Value& v, Vec3 fb) { return v.isNil() ? fb : v.asVec3(); }
    static Value save(Vec3 v) { return v; }
};
template <>
struct PropType<Color> {
    static const char* kind() { return "color"; }
    static Color load(const Value& v, Color fb) { return v.isNil() ? fb : v.asColor(); }
    static Value save(Color v) { return v; }
};
template <>
struct PropType<Entity> {
    static const char* kind() { return "entity"; }
    static Entity load(const Value& v, Entity fb) { return v.isNil() ? fb : v.asEntity(); }
    static Value save(Entity) { return {}; }
};
template <AssetKind K>
struct PropType<AssetRef<K>> {
    static const char* kind() { return "asset"; }
    static std::string type() { return std::to_string(static_cast<int>(K)); }
    static AssetRef<K> load(const Value& v, const AssetRef<K>& fb) {
        if (v.isNil()) return fb;
        return AssetRef<K>{v["uuid"].asString(), v["path"].asString()};
    }
    static Value save(const AssetRef<K>& a) { return Value{{"uuid", a.uuid}, {"path", a.path}}; }
};
template <FileKind K>
struct PropType<FileRef<K>> {
    static const char* kind() { return "file"; }
    static std::string type() { return std::to_string(static_cast<int>(K)); }
    static FileRef<K> load(const Value& v, const FileRef<K>& fb) { return v.isNil() ? fb : FileRef<K>{v.asString()}; }
    static Value save(const FileRef<K>& f) { return f.path; }
};
template <typename E>
struct PropTypeEnum {
    static const char* kind() { return "enum"; }
    static E load(const Value& v, E fb) { return v.isNil() ? fb : static_cast<E>(v.asInt()); }
    static Value save(E v) { return static_cast<int>(v); }
};
template <typename U>
struct PropType<std::vector<U>> {
    static const char* kind() { return "list"; }
    static std::vector<U> load(const Value& v, const std::vector<U>& fb) {
        if (!v.isArray()) return fb;
        std::vector<U> out;
        for (const Value& item : v.items()) out.push_back(PropType<U>::load(item, U{}));
        return out;
    }
    static Value save(const std::vector<U>& list) {
        Value out = Value::array();
        for (const U& item : list) out.push(PropType<U>::save(item));
        return out;
    }
};

template <typename T>
struct IsAssetOrFile : std::false_type {};
template <AssetKind K>
struct IsAssetOrFile<AssetRef<K>> : std::true_type {};
template <FileKind K>
struct IsAssetOrFile<FileRef<K>> : std::true_type {};

template <typename T>
using PropTypeOf =std::conditional_t<std::is_enum_v<T>, PropTypeEnum<T>, PropType<T>>;

template <typename T, typename = void>
struct HasTypeName : std::false_type {};
template <typename T>
struct HasTypeName<T, std::void_t<decltype(PropTypeOf<T>::type())>> : std::true_type {};

}  // namespace detail

// Una propiedad del script: sale en el Inspector y el valor que se ponga ahi
// llega al script antes de awake().
template <typename T>
class Property : public detail::PropertyBase {
public:
    template <typename... Opts>
    Property(Script* owner, const char* name, T default_value = T{}, Opts&&... opts)
        : PropertyBase(owner, name), value_(default_value), default_(default_value) {
        (option(std::forward<Opts>(opts)), ...);
    }
    const T& get() const { return value_; }
    T& get() { return value_; }
    operator const T&() const { return value_; }
    const T* operator->() const { return &value_; }
    T* operator->() { return &value_; }
    // Assets y archivos directos a la API: Audio::playOneShot(disparo), Scene::instantiate(bala, ...).
    template <typename U = T, typename = std::enable_if_t<detail::IsAssetOrFile<U>::value>>
    operator Value() const {
        return Value(value_);
    }
    Property& operator=(const T& v) {
        value_ = v;
        return *this;
    }
    // Comodidades para listas.
    template <typename U = T>
    auto operator[](std::size_t i) const -> decltype(std::declval<const U&>()[i]) {
        return value_[i];
    }

    void load(const Value& v) override { value_ = detail::PropTypeOf<T>::load(v, default_); }
    Value current() const override {
        // Las entidades se guardan con su id (save() las deja vacias: el Inspector usa UUID).
        if constexpr (std::is_same_v<T, Entity>) {
            return Value(value_);
        } else if constexpr (std::is_same_v<T, std::vector<Entity>>) {
            Value out = Value::array();
            for (const Entity& e : value_) out.push(Value(e));
            return out;
        } else {
            return detail::PropTypeOf<T>::save(value_);
        }
    }
    detail::PropInfo info() const override {
        detail::PropInfo p;
        p.name = name_;
        p.label = label_;
        p.tooltip = tooltip_;
        p.header = header_;
        p.kind = detail::PropTypeOf<T>::kind();
        if constexpr (std::is_integral_v<T> && !std::is_same_v<T, bool>) {
            if (!options_.empty()) p.kind = "enum";
        }
        if constexpr (detail::HasTypeName<T>::value) p.type = detail::PropTypeOf<T>::type();
        if constexpr (std::is_same_v<T, Entity>) p.type = requires_;
        if constexpr (requires { typename T::value_type; } && !std::is_same_v<T, std::string>) {
            using U = typename T::value_type;
            p.element = detail::PropTypeOf<U>::kind();
            if constexpr (detail::HasTypeName<U>::value) p.type = detail::PropTypeOf<U>::type();
            if constexpr (std::is_same_v<U, Entity>) p.type = requires_;
        }
        p.has_range = has_range_;
        p.min = min_;
        p.max = max_;
        p.options = options_;
        p.default_value = detail::PropTypeOf<T>::save(default_);
        return p;
    }

private:
    T value_;
    T default_;
};

// Atajo: CR_PROPERTY(float, velocidad, 5.0f, Range(0, 10))
#define CR_PROPERTY(Type, name, ...) ::cramion::Property<Type> name{this, #name, __VA_ARGS__}

// --- Scene ---
namespace Scene {
/// El primer objeto con ese nombre (no valida si no hay).
inline Entity find(std::string_view name) {
    cppproto::Writer w;
    w.str(name);
    auto r = detail::rpc(cppproto::Rpc::FindEntity, w);
    return Entity(r.u64());
}
/// El primer objeto con esa etiqueta.
inline Entity findWithTag(std::string_view tag) {
    cppproto::Writer w;
    w.str(tag);
    auto r = detail::rpc(cppproto::Rpc::FindWithTag, w);
    return Entity(r.u64());
}
/// Crea un objeto vacio.
inline Entity create(std::string_view name = "Nuevo") {
    cppproto::Writer w;
    w.str(name);
    auto r = detail::rpc(cppproto::Rpc::CreateEntity, w);
    return Entity(r.u64());
}
// En lote (un solo mensaje para muchas entidades).
/// Las posiciones de muchos objetos en una llamada (rapido).
inline std::vector<Vec3> getPositions(const std::vector<Entity>& entities) {
    cppproto::Writer w;
    w.u32(static_cast<std::uint32_t>(entities.size()));
    for (const Entity& e : entities) w.u64(e.id());
    auto r = detail::rpc(cppproto::Rpc::GetPositions, w);
    std::vector<Vec3> out(entities.size());
    for (Vec3& p : out) {
        float v[3];
        r.vec3(v);
        p = {v[0], v[1], v[2]};
    }
    return out;
}
/// Mueve muchos objetos en una llamada (rapido).
inline void setPositions(const std::vector<Entity>& entities, const std::vector<Vec3>& positions) {
    cppproto::Writer w;
    const std::size_t n = entities.size() < positions.size() ? entities.size() : positions.size();
    w.u32(static_cast<std::uint32_t>(n));
    for (std::size_t i = 0; i < n; ++i) {
        const float v[3] = {positions[i].x, positions[i].y, positions[i].z};
        w.u64(entities[i].id()).vec3(v);
    }
    detail::queue(cppproto::Rpc::SetPositions, w);
}
/// Posicion, giro y escala de muchos objetos en una llamada (va en el lote, sin esperar al motor).
/// La posicion es del mundo (local = true: respecto al padre); el giro (Quat) y la escala, locales.
/// Una lista vacia no se toca: setTransforms(balas, posiciones, giros) no cambia la escala.
/// Si una lista es mas corta que entities, solo se mueven los que tienen todos sus datos.
inline void setTransforms(const std::vector<Entity>& entities, const std::vector<Vec3>& positions,
                          const std::vector<Quat>& rotations = {}, const std::vector<Vec3>& scales = {}, bool local = false) {
    if (detail::offScriptThread(cppproto::Rpc::SetTransforms)) return;
    std::uint32_t mask = 0;
    std::size_t n = entities.size();
    if (!positions.empty()) {
        mask |= cppproto::TransformPosition | (local ? cppproto::TransformLocalPosition : 0u);
        n = n < positions.size() ? n : positions.size();
    }
    if (!rotations.empty()) {
        mask |= cppproto::TransformRotation;
        n = n < rotations.size() ? n : rotations.size();
    }
    if (!scales.empty()) {
        mask |= cppproto::TransformScale;
        n = n < scales.size() ? n : scales.size();
    }
    if (mask == 0 || n == 0) return;
    // En trozos: cada mensaje al motor tiene un tope (4 MB).
    constexpr std::size_t kChunk = 16384;
    for (std::size_t first = 0; first < n; first += kChunk) {
        const std::size_t count = n - first < kChunk ? n - first : kChunk;
        cppproto::Writer& w = detail::scratchWriter();
        w.u32(static_cast<std::uint32_t>(count)).u32(mask);
        for (std::size_t i = first; i < first + count; ++i) {
            w.u64(entities[i].id());
            if (!positions.empty()) w.f32(positions[i].x).f32(positions[i].y).f32(positions[i].z);
            if (!rotations.empty()) w.f32(rotations[i].x).f32(rotations[i].y).f32(rotations[i].z).f32(rotations[i].w);
            if (!scales.empty()) w.f32(scales[i].x).f32(scales[i].y).f32(scales[i].z);
        }
        detail::queue(cppproto::Rpc::SetTransforms, w);
    }
}
}  // namespace Scene

// --- Input ---
namespace Input {
inline bool keyMode(std::string_view key, std::uint32_t mode) {
    cppproto::Writer w;
    w.str(key).u32(mode);
    auto r = detail::rpc(cppproto::Rpc::Key, w);
    return r.u32() != 0;
}
/// Tecla mantenida ("W", "Space", "LeftShift"...).
inline bool key(std::string_view k) { return keyMode(k, 0); }      // mantenida ("W", "Space", "LeftShift"...)
/// Tecla pulsada este frame.
inline bool keyDown(std::string_view k) { return keyMode(k, 1); }  // este frame
/// Tecla soltada este frame.
inline bool keyUp(std::string_view k) { return keyMode(k, 2); }
/// Boton del raton (0 izq., 1 der., 2 centro); mode 0 mantenido, 1 pulsado, 2 soltado.
inline bool mouseButton(int button, std::uint32_t mode = 0) {
    cppproto::Writer w;
    w.u32(static_cast<std::uint32_t>(button)).u32(mode);
    auto r = detail::rpc(cppproto::Rpc::MouseButton, w);
    return r.u32() != 0;
}
// "Horizontal" y "Vertical" (teclado, mando y joystick tactil), "Mouse X", "Mouse Y".
/// Eje: "Horizontal", "Vertical" (WASD/flechas/stick), "Mouse X", "Mouse Y".
inline float axis(std::string_view name) {
    cppproto::Writer w;
    w.str(name);
    auto r = detail::rpc(cppproto::Rpc::Axis, w);
    return r.f32();
}
struct MouseState {
    float x, y, dx, dy, wheel;
};
/// Posicion y movimiento del raton.
inline MouseState mouse() {
    auto r = detail::rpc(cppproto::Rpc::Mouse);
    MouseState m{};
    m.x = r.f32();
    m.y = r.f32();
    m.dx = r.f32();
    m.dy = r.f32();
    m.wheel = r.f32();
    return m;
}
}  // namespace Input

// --- Interfaz: eventos del puntero (componente UIEventTrigger) ---
/// Lo que llega en on("Metodo", fn) por on_hover, on_exit, on_right_click, on_double_click,
/// on_drag_begin, on_drag, on_drag_end y on_drop de un UIEventTrigger:
///   on("OnSoltar", [this](const Value& v) { UiPointerEvent e(v); mover(e.other, e.entity); });
struct UiPointerEvent {
    Entity entity;   ///< el elemento (el que tiene el UIEventTrigger)
    Vec3 position;   ///< el raton, en pixeles de la vista (z = 0)
    int button = 0;  ///< 0 izquierdo, 1 derecho
    Entity other;    ///< on_drop: lo que se arrastraba; on_drag_end: donde se solto (o ninguna)
    UiPointerEvent() = default;
    explicit UiPointerEvent(const Value& v)
        : entity(v["entity"].asEntity()), position(v["position"].asVec3()), button(v["button"].asInt()), other(v["other"].asEntity()) {}
};

// --- Physics ---
struct RaycastHit {
    Entity entity;
    Vec3 point;
    Vec3 normal;
    float distance = 0.0f;
};
namespace Physics {
/// Lanza un rayo; true si choca (hit: punto, normal, distancia y objeto).
inline bool raycast(const Vec3& origin, const Vec3& direction, float max_distance, RaycastHit* hit, Entity ignore = {}) {
    float o[3] = {origin.x, origin.y, origin.z};
    float d[3] = {direction.x, direction.y, direction.z};
    cppproto::Writer w;
    w.vec3(o).vec3(d).f32(max_distance).u64(ignore.id());
    auto r = detail::rpc(cppproto::Rpc::Raycast, w);
    const bool touched = r.u32() != 0;
    if (touched && hit != nullptr) {
        hit->entity = Entity(r.u64());
        float p[3], n[3];
        r.vec3(p);
        r.vec3(n);
        hit->point = {p[0], p[1], p[2]};
        hit->normal = {n[0], n[1], n[2]};
        hit->distance = r.f32();
    }
    return touched;
}
/// Mascara de capas por defecto de las consultas: todas menos "Ignore Raycast" (capa 2).
inline constexpr std::uint32_t kDefaultLayers = ~(1u << 2);
/// Todas las capas.
inline constexpr std::uint32_t kAllLayers = 0xFFFFFFFFu;
/// (interno) Un resultado de la API {entity, point, normal, distance} a RaycastHit.
inline bool hitFromValue(const Value& r, RaycastHit* hit) {
    if (!r.isObject()) return false;
    if (hit != nullptr) {
        hit->entity = r["entity"].asEntity();
        hit->point = r["point"].asVec3();
        hit->normal = r["normal"].asVec3();
        hit->distance = r["distance"].asFloat();
    }
    return true;
}
/// Si una consulta toca los triggers: UseGlobal = Project Settings > Physics (queries_hit_triggers).
enum class QueryTriggers { UseGlobal = 0, Collide = 1, Ignore = 2 };
/// (interno) QueryTriggers al argumento de la API (nil, true o false).
inline Value triggersValue(QueryTriggers triggers) {
    return triggers == QueryTriggers::UseGlobal ? Value() : Value(triggers == QueryTriggers::Collide);
}
/// Rayo solo contra las capas de layer_mask (bit i = capa i; Physics::layerMask("Default", "Terreno")); triggers: si los toca.
inline bool raycast(const Vec3& origin, const Vec3& direction, float max_distance, RaycastHit* hit, std::uint32_t layer_mask,
                    Entity ignore = {}, QueryTriggers triggers = QueryTriggers::UseGlobal) {
    const Value r = cramion::detail::api("Physics.raycast", Values{Value(origin), Value(direction), Value(max_distance),
                                                                    Value(static_cast<double>(layer_mask)),
                                                                    ignore.id() != 0 ? Value(ignore) : Value(),
                                                                    triggersValue(triggers)});
    return hitFromValue(r, hit);
}
/// Rayo con las capas por defecto que toca o ignora los triggers (QueryTriggers::Ignore: solo colliders solidos).
inline bool raycast(const Vec3& origin, const Vec3& direction, float max_distance, RaycastHit* hit, QueryTriggers triggers,
                    Entity ignore = {}) {
    return raycast(origin, direction, max_distance, hit, kDefaultLayers, ignore, triggers);
}
/// Esfera de `radius` que avanza desde origin (colision de camara con grosor, ataques); true si choca.
inline bool sphereCast(const Vec3& origin, float radius, const Vec3& direction, float max_distance, RaycastHit* hit,
                       std::uint32_t layer_mask = kDefaultLayers, Entity ignore = {},
                       QueryTriggers triggers = QueryTriggers::UseGlobal) {
    const Value r = cramion::detail::api("Physics.sphereCast", Values{Value(origin), Value(radius), Value(direction), Value(max_distance),
                                                                       Value(static_cast<double>(layer_mask)),
                                                                       ignore.id() != 0 ? Value(ignore) : Value(),
                                                                       triggersValue(triggers)});
    return hitFromValue(r, hit);
}
/// (interno) Mascara, ignorar y triggers: la cola de argumentos de las consultas.
inline void queryTail(Values& args, std::uint32_t layer_mask, Entity ignore, QueryTriggers triggers) {
    args.push_back(Value(static_cast<double>(layer_mask)));
    args.push_back(ignore.id() != 0 ? Value(ignore) : Value());
    args.push_back(triggersValue(triggers));
}
/// (interno) Una lista de la API a impactos.
inline std::vector<RaycastHit> hitsFromValue(const Value& r) {
    std::vector<RaycastHit> out;
    for (std::size_t i = 0; i < r.size(); ++i) {
        RaycastHit h;
        if (hitFromValue(r[i], &h)) out.push_back(h);
    }
    return out;
}
/// Caja (centro, semiejes = mitad de cada medida, giro) que avanza; true si choca.
inline bool boxCast(const Vec3& center, const Vec3& half_extents, const Quat& rotation, const Vec3& direction,
                    float max_distance, RaycastHit* hit, std::uint32_t layer_mask = kDefaultLayers, Entity ignore = {},
                    QueryTriggers triggers = QueryTriggers::UseGlobal) {
    Values args{Value(center), Value(half_extents), Value(rotation), Value(direction), Value(max_distance)};
    queryTail(args, layer_mask, ignore, triggers);
    return hitFromValue(cramion::detail::api("Physics.boxCast", std::move(args)), hit);
}
/// Capsula (centros de sus dos semiesferas y radio) que avanza; true si choca.
inline bool capsuleCast(const Vec3& point1, const Vec3& point2, float radius, const Vec3& direction, float max_distance,
                        RaycastHit* hit, std::uint32_t layer_mask = kDefaultLayers, Entity ignore = {},
                        QueryTriggers triggers = QueryTriggers::UseGlobal) {
    Values args{Value(point1), Value(point2), Value(radius), Value(direction), Value(max_distance)};
    queryTail(args, layer_mask, ignore, triggers);
    return hitFromValue(cramion::detail::api("Physics.capsuleCast", std::move(args)), hit);
}
/// Todos los que toca un rayo (uno por objeto, del mas cercano al mas lejano).
inline std::vector<RaycastHit> raycastAll(const Vec3& origin, const Vec3& direction, float max_distance,
                                          std::uint32_t layer_mask = kDefaultLayers, Entity ignore = {},
                                          QueryTriggers triggers = QueryTriggers::UseGlobal) {
    Values args{Value(origin), Value(direction), Value(max_distance)};
    queryTail(args, layer_mask, ignore, triggers);
    return hitsFromValue(cramion::detail::api("Physics.raycastAll", std::move(args)));
}
/// Todos los que toca una esfera que avanza.
inline std::vector<RaycastHit> sphereCastAll(const Vec3& origin, float radius, const Vec3& direction, float max_distance,
                                             std::uint32_t layer_mask = kDefaultLayers, Entity ignore = {},
                                             QueryTriggers triggers = QueryTriggers::UseGlobal) {
    Values args{Value(origin), Value(radius), Value(direction), Value(max_distance)};
    queryTail(args, layer_mask, ignore, triggers);
    return hitsFromValue(cramion::detail::api("Physics.sphereCastAll", std::move(args)));
}
/// Todos los que toca una caja que avanza.
inline std::vector<RaycastHit> boxCastAll(const Vec3& center, const Vec3& half_extents, const Quat& rotation,
                                          const Vec3& direction, float max_distance, std::uint32_t layer_mask = kDefaultLayers,
                                          Entity ignore = {}, QueryTriggers triggers = QueryTriggers::UseGlobal) {
    Values args{Value(center), Value(half_extents), Value(rotation), Value(direction), Value(max_distance)};
    queryTail(args, layer_mask, ignore, triggers);
    return hitsFromValue(cramion::detail::api("Physics.boxCastAll", std::move(args)));
}
/// Todos los que toca una capsula que avanza.
inline std::vector<RaycastHit> capsuleCastAll(const Vec3& point1, const Vec3& point2, float radius, const Vec3& direction,
                                              float max_distance, std::uint32_t layer_mask = kDefaultLayers,
                                              Entity ignore = {}, QueryTriggers triggers = QueryTriggers::UseGlobal) {
    Values args{Value(point1), Value(point2), Value(radius), Value(direction), Value(max_distance)};
    queryTail(args, layer_mask, ignore, triggers);
    return hitsFromValue(cramion::detail::api("Physics.capsuleCastAll", std::move(args)));
}
}  // namespace Physics

// --- Time ---
namespace Time {
/// Segundos desde el frame anterior.
inline float deltaTime() { return detail::g_event.delta_time; }
/// Segundos desde que empezo el juego.
inline float time() { return detail::g_event.time; }
/// Paso fijo de la fisica (segundos).
inline float fixedDeltaTime() { return detail::g_event.fixed_delta; }
/// Frames desde que empezo el juego.
inline std::uint64_t frameCount() { return detail::g_event.frame; }
/// Escala del tiempo del juego: 0 pausa, 0.5 camara lenta, 1 normal (deltaTime,
/// waitSeconds, invoke, la fisica y la animacion la siguen; waitSecondsRealtime no).
inline float timeScale() { return detail::apiGet("Time.timeScale").asFloat(1.0f); }
/// Cambia la escala del tiempo del juego (0 a 100; 1 = normal). Vale desde el frame
/// siguiente; el editor la vuelve a 1 al entrar y salir de Play.
inline void setTimeScale(float scale) { detail::apiSet("Time.timeScale", Value(static_cast<double>(scale))); }
/// Segundos reales desde el frame anterior (sin timeScale).
inline float unscaledDeltaTime() { return detail::apiGet("Time.unscaledDeltaTime").asFloat(); }
/// Segundos reales desde que empezo el juego (en el editor, desde el Play; sin timeScale).
inline double unscaledTime() { return detail::apiGet("Time.unscaledTime").asNumber(); }
}  // namespace Time

// --- Api: cualquier cosa de la API del motor por su nombre ---
namespace Api {
/// Llama a cualquier funcion de la API por su nombre: Api::call("Audio.playOneShot", {"x.wav"}).
inline Value call(std::string_view fn, Values args = {}) { return detail::api(fn, std::move(args)); }
/// Lee cualquier propiedad de la API ("Time.timeScale", "Network.isServer").
inline Value get(std::string_view path) { return detail::apiGet(path); }
/// Cambia una propiedad de la API: Api::set("Graphics.vsync", false).
inline void set(std::string_view path, const Value& v) { detail::apiSet(path, v); }
/// Como call, sin esperar la respuesta (va en el lote: mas rapido).
void send(std::string_view fn, Values args = {});
}  // namespace Api

// --- CVars ---
namespace detail {
struct CVarDecl {
    std::string name;
    std::uint32_t type;
    std::string default_value;
    std::string description;
    std::uint32_t flags;
};
std::vector<CVarDecl>& pendingCVars();
void registerCVar(const CVarDecl& decl);
}  // namespace detail

enum CVarFlags : std::uint32_t { CVarNone = 0, CVarReadOnly = 1, CVarSaved = 2, CVarCheat = 4 };

// Lee y escribe cualquier CVar del motor (las del motor y las de los scripts).
namespace CVars {
/// El valor de una CVar del motor o del juego, como texto.
inline std::string get(std::string_view name, std::string_view fallback = {}) {
    cppproto::Writer w;
    w.str(name);
    auto r = detail::rpc(cppproto::Rpc::CVarGet, w);
    const bool exists = r.u32() != 0;
    std::string v = r.str();
    return exists ? v : std::string(fallback);
}
/// Cambia una CVar ("r.Shadows 0").
inline bool set(std::string_view name, std::string_view value, std::string* error = nullptr) {
    cppproto::Writer w;
    w.str(name).str(value);
    auto r = detail::rpc(cppproto::Rpc::CVarSet, w);
    const bool ok = r.u32() != 0;
    std::string e = r.str();
    if (!ok && error != nullptr) *error = e;
    return ok;
}
}  // namespace CVars

// Una variable propia del juego: se declara (global o estatica) y se ve en
// la ventana Variables del editor. bool, int, float, double o std::string.
template <typename T>
class CVar {
public:
    CVar(const char* name, T default_value, const char* description = "", std::uint32_t flags = CVarNone)
        : name_(name), default_(default_value) {
        detail::CVarDecl decl{name, typeCode(), format(default_value), description != nullptr ? description : "", flags};
        if (detail::g_api != nullptr) detail::registerCVar(decl);
        else detail::pendingCVars().push_back(decl);  // al cargar la DLL
    }
    T get() const {
        const std::string v = CVars::get(name_, format(default_));
        if constexpr (std::is_same_v<T, std::string>) return v;
        else if constexpr (std::is_same_v<T, bool>) return v == "true" || v == "1";
        else if constexpr (std::is_integral_v<T>) return static_cast<T>(std::atoll(v.c_str()));
        else return static_cast<T>(std::atof(v.c_str()));
    }
    operator T() const { return get(); }
    bool set(const T& value) const { return CVars::set(name_, format(value)); }
    CVar& operator=(const T& value) {
        set(value);
        return *this;
    }
    const char* name() const { return name_; }

private:
    static std::uint32_t typeCode() {
        if constexpr (std::is_same_v<T, bool>) return 0;
        else if constexpr (std::is_integral_v<T>) return 1;
        else if constexpr (std::is_floating_point_v<T>) return 2;
        else return 3;
    }
    static std::string format(const T& v) {
        if constexpr (std::is_same_v<T, std::string>) return v;
        else if constexpr (std::is_same_v<T, bool>) return v ? "true" : "false";
        else return std::to_string(v);
    }
    const char* name_;
    T default_;
};

// --- Script ---
class Script {
public:
    virtual ~Script() = default;
    Entity entity() const { return entity_; }

    // Lo que puso el Inspector, por nombre (las Property<T> ya lo tienen).
    Value property(const std::string& name) const {
        const auto it = values_.find(name);
        return it != values_.end() ? it->second : Value();
    }
    template <typename T>
    T property(const std::string& name, T fallback) const {
        const Value v = property(name);
        if (v.isNil()) return fallback;
        if constexpr (std::is_same_v<T, const char*>) return fallback;
        else return static_cast<T>(v);
    }
    std::string property(const std::string& name, const char* fallback) const {
        const Value v = property(name);
        return v.isNil() ? std::string(fallback) : v.asString();
    }

    /// Al crearse el script (antes de onEnable y de start).
    virtual void awake() {}
    /// Al activarse: tras awake() y cada vez que se reactiva el script (enabled) o su objeto
    /// (setActive). Orden: awake, onEnable, start (una vez), update... Pool de objetos: reinicia aqui.
    virtual void onEnable() {}
    /// Al desactivarse el script o su objeto: deja de recibir start/update/fixedUpdate/lateUpdate y
    /// colisiones, pero la instancia sigue viva (sus variables se conservan). Tambien antes de onDestroy si
    /// estaba activo. Los mensajes (onMessage) y los callbacks de la API si le siguen llegando.
    virtual void onDisable() {}
    /// Una vez, antes del primer update.
    virtual void start() {}
    /// Cada frame (dt = segundos desde el anterior).
    virtual void update(float /*dt*/) {}
    /// Cada paso de la fisica.
    virtual void fixedUpdate(float /*dt*/) {}
    /// Cada frame, despues de todos los update (camaras).
    virtual void lateUpdate(float /*dt*/) {}
    /// Al destruirse el objeto, quitar el componente o parar el juego (desactivar no destruye: onDisable).
    virtual void onDestroy() {}
    /// Empieza un choque con otro objeto.
    virtual void onCollisionEnter(const Collision&) {}
    /// Sigue el choque.
    virtual void onCollisionStay(const Collision&) {}
    /// Termina el choque.
    virtual void onCollisionExit(const Collision&) {}
    /// Otro objeto entra en un trigger.
    virtual void onTriggerEnter(Entity /*other*/) {}
    /// Otro objeto sigue dentro del trigger.
    virtual void onTriggerStay(Entity /*other*/) {}
    /// Otro objeto sale del trigger.
    virtual void onTriggerExit(Entity /*other*/) {}

    /// Un mensaje por su nombre: los botones (on_click "OnJugar"), sliders, casillas y campos de la UI
    /// lo envian al script del objeto. Por defecto llama al de on(...).
    virtual void onMessage(const std::string& name, const Value& value) {
        if (name == "OnOriginShift") onOriginShift(value);
        if (name == "OnNetVar") onNetVar(value["key"].asString(), value["value"]);
        if (name == "OnAnimationEvent") onAnimationEvent(value["name"].asString(), value["clip"].asString(), value["params"]);
        if (name == "OnAnimatorMove") onAnimatorMove(value["deltaPosition"].asVec3(), value["deltaRotation"].asFloat());
        if (name == "OnNavLinkStart" || name == "OnNavLinkEnd") {
            const NavLinkEvent e{value["link"].asEntity(), value["from"].asVec3(), value["to"].asVec3(), value["area"].asString()};
            if (name == "OnNavLinkStart") onNavLinkStart(e);
            else onNavLinkEnd(e);
        }
        if (name == "OnNetRpc") {
            const std::string rpc = value["name"].asString();
            onNetRpc(rpc, value["args"], static_cast<std::uint32_t>(value["from"].asNumber()));
            const auto handler = handlers_.find("OnNetRpc:" + rpc);
            if (handler != handlers_.end()) handler->second(value);
        }
        const auto it = handlers_.find(name);
        if (it != handlers_.end()) it->second(value);
    }
    /// Mundos grandes: el motor recoloco el origen y todo se movio -offset (resta offset a las posiciones guardadas).
    virtual void onOriginShift(const Vec3& /*offset*/) {}
    /// Objeto de red: llego un cambio de una variable sincronizada (setNetVar del dueno o del servidor).
    virtual void onNetVar(const std::string& /*key*/, const Value& /*value*/) {}
    /// Evento (notify) de un clip que suena: el fotograma del golpe, un paso... (ventana de clips del
    /// editor). Llega una sola vez aunque el clip salte o de vueltas. `params`: texto o JSON del evento.
    virtual void onAnimationEvent(const std::string& /*name*/, const std::string& /*clip*/, const Value& /*params*/) {}
    /// Root motion del Animator en modo Script: lo que la animacion avanzo (mundo) y giro en Y (grados)
    /// este frame. Aplicalo tu (move, Transform...), como OnAnimatorMove de Unity.
    virtual void onAnimatorMove(const Vec3& /*delta_position*/, float /*delta_yaw_degrees*/) {}
    /// Su NavAgent empieza a cruzar un NavMeshLink (salta el hueco, sube la escalera...): pon aqui la
    /// animacion. Mientras dura, entity().isOnNavLink() es true.
    virtual void onNavLinkStart(const NavLinkEvent& /*link*/) {}
    /// Su NavAgent acaba de cruzar el NavMeshLink (ya esta en `to`).
    virtual void onNavLinkEnd(const NavLinkEvent& /*link*/) {}
    /// Objeto de red: llego un RPC (entity().rpc(nombre, destino, fiable, ...) de este u otro jugador,
    /// ya validado por el servidor). `args`: la lista de argumentos; `from`: quien lo pidio (1 = servidor).
    virtual void onNetRpc(const std::string& /*name*/, const Value& /*args*/, std::uint32_t /*from*/) {}
    /// Recarga en caliente (guardaste el .cpp en Play): lo que devuelvas aqui llega a onAfterReload
    /// de la instancia nueva. Las Property<T> se conservan solas; guarda aqui el resto (variables privadas).
    /// Las corrutinas vivas (co_await) NO se conservan: su trama y su codigo son de la DLL anterior.
    /// Guarda aqui su progreso (paso del recorrido, tiempo que falta...) para retomarlo despues.
    virtual Value onBeforeReload() { return {}; }
    /// Recarga en caliente: la instancia nueva ya tiene sus Property<T>; no se llama awake() ni start().
    /// Vuelve a registrar aqui los callbacks (Input.bindAction, Network.on...) del proceso anterior
    /// y vuelve a lanzar las corrutinas que tenias (empiezan de cero: usa el progreso de onBeforeReload).
    /// Conexiones WebSocket: siguen abiertas, pero sus escuchas se pierden; guarda el nombre y usa
    /// WsClient::attach(nombre) aqui (y vuelve a poner onMessage...).
    virtual void onAfterReload(const Value& /*state*/) {}
    /// Que hacer con un mensaje (en el constructor o en awake):
    /// on("OnJugar", [this](const Value&) { Scene::load("Nivel1"); });
    /// on("OnVolumen", [this](const Value& v) { Prefs::setFloat("volumen", v); });
    void on(const std::string& name, std::function<void(const Value&)> fn) { handlers_[name] = std::move(fn); }
    /// Que hacer con un RPC de red de este objeto (en el constructor o en awake):
    /// onRpc("Golpe", [this](const Value& args, std::uint32_t from) { vida -= args[0].asFloat(); });
    /// Se pide con entity().rpc("Golpe", "Todos", true, 10).
    void onRpc(const std::string& name, std::function<void(const Value& args, std::uint32_t from)> fn) {
        handlers_["OnNetRpc:" + name] = [fn = std::move(fn)](const Value& v) {
            fn(v["args"], static_cast<std::uint32_t>(v["from"].asNumber()));
        };
    }

    // --- Corrutinas y temporizadores (cramion/Coroutine.h; como Unity) ---
    // Se paran solos en onDisable (desactivar el script o su objeto) y en onDestroy.
    /// Empieza una corrutina: corre ya hasta su primera espera (co_await waitSeconds/nextFrame...).
    Coroutine startCoroutine(Task<> task) {
        Task<>::Handle h = task.release();
        return h ? Coroutine(detail::coStart(this, h, &h.promise())) : Coroutine();
    }
    /// Para una corrutina (si es la que corre, al llegar a su siguiente espera).
    void stopCoroutine(const Coroutine& c) {
        if (c.id() != 0) detail::coStop(c.id());
    }
    /// Para todas las corrutinas de este script (no los invoke: cancelInvoke).
    void stopAllCoroutines() { detail::coStopOwned(this, true, false); }
    /// Llama a fn dentro de `delay` segundos del juego (una vez).
    Timer invoke(std::function<void()> fn, float delay = 0.0f) {
        return Timer(detail::timerStart(this, std::move(fn), delay, -1.0f));
    }
    /// Llama a fn dentro de `delay` segundos y despues cada `interval` segundos.
    Timer invokeRepeating(std::function<void()> fn, float delay, float interval) {
        return Timer(detail::timerStart(this, std::move(fn), delay, interval > 0.0f ? interval : 0.0f));
    }
    /// Cancela un invoke / invokeRepeating.
    void cancelInvoke(const Timer& t) { t.cancel(); }
    /// Cancela todos los invoke de este script.
    void cancelInvoke() { detail::coStopOwned(this, false, true); }
    /// Hay algun invoke pendiente en este script.
    bool isInvoking() const { return detail::timerAny(this); }
    /// co_await waitSeconds(1.5f): segundos del juego.
    static detail::CoWaiter waitSeconds(float seconds) { return co::waitSeconds(seconds); }
    /// co_await waitSecondsRealtime(1.5f): segundos reales (sigue en pausa).
    static detail::CoWaiter waitSecondsRealtime(float seconds) { return co::waitSecondsRealtime(seconds); }
    /// co_await waitFrames(3): frames del juego.
    static detail::CoWaiter waitFrames(int frames) { return co::waitFrames(frames); }
    /// co_await nextFrame(): el siguiente frame.
    static detail::CoWaiter nextFrame() { return co::nextFrame(); }
    /// co_await waitUntil([&] { return listo; }): cada frame hasta que sea verdad.
    template <class F>
    static detail::CoWaiter waitUntil(F condition) {
        return co::waitUntil(std::move(condition));
    }
    /// co_await waitWhile([&] { return cargando; }): cada frame mientras sea verdad.
    template <class F>
    static detail::CoWaiter waitWhile(F condition) {
        return co::waitWhile(std::move(condition));
    }

private:
    friend struct ScriptAccess;
    friend class detail::PropertyBase;
    Entity entity_;
    std::map<std::string, Value> values_;
    std::vector<detail::PropertyBase*> properties_;
    std::map<std::string, std::function<void(const Value&)>> handlers_;
};

namespace detail {
// Los scripts vivos de este proceso (para Entity::script<T>()).
inline std::vector<Script*>& liveScripts() {
    static std::vector<Script*> list;
    return list;
}
}  // namespace detail

template <class T>
T* Entity::script() const {
    for (Script* s : detail::liveScripts()) {
        if (s->entity().id() != id_) continue;
        if (T* t = dynamic_cast<T*>(s)) return t;
    }
    return nullptr;
}

inline detail::PropertyBase::PropertyBase(Script* owner, const char* name) : name_(name) {
    if (owner != nullptr) owner->properties_.push_back(this);
}

namespace detail {
using Factory = Script* (*)();
void registerClass(const char* name, const char* file, Factory factory);
// events: los eventos que la clase sobrescribe (bit 1 << cppproto::Event); el
// motor no envia los demas (un update() vacio no cuesta un viaje al proceso).
void registerClass(const char* name, const char* file, Factory factory, std::uint32_t events);
// Con su prioridad en el orden de ejecucion (kExecutionOrder; menor = antes).
void registerClass(const char* name, const char* file, Factory factory, std::uint32_t events, int order);

// La prioridad de T: `static constexpr int kExecutionOrder = -100;` en la clase
// (como [DefaultExecutionOrder] de Unity); 0 si no la tiene. Los ajustes del
// proyecto (CVar script.ExecutionOrder) la pisan.
template <typename T>
constexpr int executionOrderOf() {
    if constexpr (requires { requires std::is_integral_v<std::remove_cvref_t<decltype(T::kExecutionOrder)>>; }) {
        return static_cast<int>(T::kExecutionOrder);
    } else {
        return 0;
    }
}

// 1 si T (o una base suya que no es Script) sobrescribe `fn`. &T::fn tiene el
// tipo de puntero a miembro de la clase que lo declara: si es Script, nadie lo
// sobrescribio. Si no se puede saber (sobrecargas en T, metodo privado...), se
// da por sobrescrito: como mucho se envia una llamada de mas.
template <typename F>
using ScriptMember = F Script::*;
#define CRAMION_DETAIL_OVERRIDES(fn, Sig) \
    (requires { requires std::is_same_v<decltype(&T::fn), ScriptMember<Sig>>; } ? 0u : 1u)

template <typename T>
constexpr std::uint32_t eventMask() {
    using E = cppproto::Event;
    const auto bit = [](E e, std::uint32_t on) { return on << static_cast<std::uint32_t>(e); };
    std::uint32_t mask = 0;
    mask |= bit(E::Awake, CRAMION_DETAIL_OVERRIDES(awake, void()));
    mask |= bit(E::Start, CRAMION_DETAIL_OVERRIDES(start, void()));
    mask |= bit(E::Update, CRAMION_DETAIL_OVERRIDES(update, void(float)));
    mask |= bit(E::FixedUpdate, CRAMION_DETAIL_OVERRIDES(fixedUpdate, void(float)));
    mask |= bit(E::LateUpdate, CRAMION_DETAIL_OVERRIDES(lateUpdate, void(float)));
    mask |= bit(E::Destroy, CRAMION_DETAIL_OVERRIDES(onDestroy, void()));
    mask |= bit(E::CollisionEnter, CRAMION_DETAIL_OVERRIDES(onCollisionEnter, void(const Collision&)));
    mask |= bit(E::CollisionStay, CRAMION_DETAIL_OVERRIDES(onCollisionStay, void(const Collision&)));
    mask |= bit(E::CollisionExit, CRAMION_DETAIL_OVERRIDES(onCollisionExit, void(const Collision&)));
    mask |= bit(E::TriggerEnter, CRAMION_DETAIL_OVERRIDES(onTriggerEnter, void(Entity)));
    mask |= bit(E::TriggerStay, CRAMION_DETAIL_OVERRIDES(onTriggerStay, void(Entity)));
    mask |= bit(E::TriggerExit, CRAMION_DETAIL_OVERRIDES(onTriggerExit, void(Entity)));
    mask |= bit(E::Enable, CRAMION_DETAIL_OVERRIDES(onEnable, void()));
    // Siempre: al desactivarse se paran sus corrutinas y temporizadores (Coroutine.h).
    mask |= bit(E::Disable, 1u);
    return mask;
}
#undef CRAMION_DETAIL_OVERRIDES

template <typename T>
struct Registrar {
    Registrar(const char* name, const char* file) {
        registerClass(name, file, []() -> Script* { return new T(); }, eventMask<T>(), executionOrderOf<T>());
    }
};
}  // namespace detail

}  // namespace cramion

// Una por clase, en su .cpp: la hace visible al componente "C++ Script".
#define CRAMION_SCRIPT(Class) static ::cramion::detail::Registrar<Class> cramion_registrar_##Class(#Class, __FILE__);

// Toda la API del motor (Audio, UI, Navigation, Network...) en C++.
#include "Api.gen.h"
#include "WsClient.h"

// --- Escenas en segundo plano (como SceneManager.LoadSceneAsync de Unity) ---
// La escena actual sigue jugando y dibujandose mientras se carga la nueva; el
// motor no pinta nada encima (la pantalla de carga es la del juego):
//   AsyncOperation op = Scene::loadAsync("Nivel2");        // Single: sustituye a la actual al activarse
//   op.allowActivation(false);                               // se queda en 0.9 hasta permitirlo
//   ... cada frame: barra.setField("UISlider", "value", op.progress() / 0.9f);
//   if (op.progress() >= 0.9f && listo) op.allowActivation(true);   // cambio en un frame
//   entity().dontDestroyOnLoad();  // la pantalla de carga sobrevive al cambio (y recibe OnSceneActivated)
// Mensajes (Script::on): OnSceneLoadProgress {id, scene, progress} al objeto
// `notify`; OnSceneActivated / OnSceneUnloaded / OnSceneLoadFailed {id, scene,
// mode} a todos los objetos con scripts.
namespace cramion {

enum class LoadSceneMode { Single = 0, Additive = 1 };

class AsyncOperation {
public:
    AsyncOperation() = default;
    explicit AsyncOperation(int id) : id_(id) {}
    int id() const { return id_; }
    bool valid() const { return id_ > 0; }
    explicit operator bool() const { return valid(); }
    /// 0..0.9 cargando, 0.9 lista (esperando allowActivation), 1 activada; -1 si fallo.
    float progress() const {
        return id_ > 0 ? detail::api("Scene.loadProgress", Values{Value(id_)}).asFloat(-1.0f) : -1.0f;
    }
    /// Termino (activada, descargada o fallida).
    bool isDone() const { return id_ > 0 && detail::api("Scene.loadIsDone", Values{Value(id_)}).asBool(); }
    bool failed() const { return progress() < 0.0f; }
    /// false: se queda en 0.9 sin activarse (allowSceneActivation de Unity).
    void allowActivation(bool allow) {
        allow_ = allow;
        if (id_ > 0) detail::api("Scene.allowActivation", Values{Value(id_), Value(allow)});
    }
    bool allowSceneActivation() const { return allow_; }

private:
    int id_ = 0;
    bool allow_ = true;
};

namespace Scene {
/// Carga una escena (nombre o ruta del .crscene) en segundo plano. Single: al
/// activarse sustituye a la actual y la descarga (salvo lo DontDestroyOnLoad);
/// Additive: se suma a la actual. `notify` recibe OnSceneLoadProgress.
inline AsyncOperation loadAsync(std::string_view name, LoadSceneMode mode = LoadSceneMode::Single, Entity notify = {}) {
    const Value id = detail::api("Scene.loadAsync", Values{Value(name), Value(mode == LoadSceneMode::Additive ? "additive" : "single"),
                                                          notify.valid() ? Value(notify) : Value()});
    return AsyncOperation(id.asInt(0));
}
/// Descarga una escena aditiva (o los objetos de la activa, por su nombre).
inline AsyncOperation unloadAsync(std::string_view name, Entity notify = {}) {
    const Value id = detail::api("Scene.unloadAsync", Values{Value(name), notify.valid() ? Value(notify) : Value()});
    return AsyncOperation(id.asInt(0));
}
}  // namespace Scene

}  // namespace cramion
