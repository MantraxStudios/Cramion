// Multijugador: un servidor y dos clientes en el mismo proceso (127.0.0.1).
// Valores, conexion, mensajes (y su reenvio), objetos replicados (spawn,
// posicion solo del dueno, variables), jugadores que entran tarde, salidas y
// cambio de escena. Al final, dos juegos (servidor y cliente) con la API de
// scripting (Network.*, Entity:isMine...) como la usan los scripts de C++.
// 3.0: cuantizacion, replicacion por deltas (ida y vuelta, perdida,
// presupuesto con prioridad, interes), protocolos distintos, RPC (destinos,
// validacion, limites), modos de envio y motores anteriores.

#include "CramionCore/cvar/CVar.h"
#include "CramionCore/ecs/Prefab.h"
#include "CramionCore/ecs/World.h"
#include "CramionCore/net/Network.h"
#include "CramionCore/net/NetworkObject.h"
#include "CramionCore/scripting/NativeApi.h"
#include "CramionCore/scripting/Scripting.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <random>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace cramion;
using net::NetEvent;
using net::NetValue;
using scripting::api::Value;
using json = nlohmann::json;

namespace {

int checks = 0;
int failures = 0;

void check(bool condition, const char* what) {
    ++checks;
    std::printf("  %s %s\n", condition ? "OK   " : "FALLO", what);
    if (!condition) ++failures;
}

struct Peer {
    net::NetworkSession session;
    std::vector<NetEvent> events;
    void pump() {
        session.update();
        for (NetEvent& e : session.takeEvents()) events.push_back(std::move(e));
    }
    const NetEvent* find(NetEvent::Type type, const std::string& text = {}) const {
        for (const NetEvent& e : events) {
            if (e.type == type && (text.empty() || e.text == text)) return &e;
        }
        return nullptr;
    }
};

// Hace girar a todos hasta que se cumpla `done` (max 3 s).
bool until(std::vector<Peer*> peers, const std::function<bool()>& done) {
    for (int i = 0; i < 300; ++i) {
        for (Peer* p : peers) p->pump();
        if (done()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
}


bool hasLog(const std::vector<std::string>& log, const std::string& text) {
    return std::any_of(log.begin(), log.end(), [&](const std::string& l) { return l.find(text) != std::string::npos; });
}

// Un juego con su escena y su ScriptSystem, usado como lo usa un script de
// C++: llamadas a la API (directas o con el JSON del puente) y los callbacks
// que le llegan (id, argumentos), que la prueba atiende como lo haria el script.
struct Game {
    ecs::World world;
    scripting::ScriptSystem scripts;
    std::vector<std::string> log;                            // consola y lo que hacen los "scripts"
    std::vector<std::pair<std::uint64_t, json>> callbacks;   // pendientes de atender
    std::vector<std::string> messages;                       // mensajes a los scripts (OnNetCorrection...)
    bool sent_var = false;

    explicit Game(const std::filesystem::path& root) {
        scripts.setAssetsRoot(root);
        scripts.setLog([this](int, const std::string& m) { log.push_back(m); });
        scripts.setBridgeCallbackSink([this](std::uint64_t id, const std::string& args) {
            callbacks.emplace_back(id, json::parse(args, nullptr, false));
        });
        // Lo que reciben los scripts de C++ del objeto (onNetVar / onMessage).
        scripts.setNetVarListener([this](ecs::Entity, const std::string& key, const std::string& value) {
            const json v = json::parse(value, nullptr, false);
            log.push_back("var " + key + "=" + (v.is_string() ? v.get<std::string>() : v.dump()));
        });
        scripts.setMessageListener([this](ecs::Entity, const std::string& name, const std::string& value) {
            messages.push_back(name + " " + value);
        });
    }

    Value call(const std::string& key, const Value::Array& args = {}, const Value& self = Value::nil()) {
        return scripts.nativeApi().call(key, args, self);
    }
    Value get(const std::string& key, const Value& self) { return scripts.nativeApi().get(key, self); }
    json bridge(const json& request) { return json::parse(scripts.bridgeCall(request.dump())); }
    Value value(const json& j) { return scripts.nativeApi().fromJson(j); }
    void frame() { scripts.update(world, 0.016f); }
    std::vector<std::pair<std::uint64_t, json>> take() { return std::exchange(callbacks, {}); }

    ecs::Entity ball() {
        ecs::Entity found;
        for (const auto h : world.registry().view<net::NetworkObject>()) found = world.wrap(h);
        return found;
    }

    // El script de la bola: el dueno la mueve y pone una variable de red.
    void updateBall(float dt) {
        ecs::Entity b = ball();
        if (!b.valid()) return;
        const Value self = Value::entity(b.handle());
        if (!call("Entity:isMine", {}, self).truthy()) return;
        b.setWorldPosition(b.worldPosition() + core::Vec3{2.0f, 0.0f, 0.0f} * dt);
        if (!sent_var) {
            call("Entity:setNetVar", {Value("color"), Value("rojo")}, self);
            sent_var = true;
        }
    }
};

// Callbacks (ids que elige el "script").
enum : std::uint64_t { kJoined = 1, kChat, kLeft, kConnected = 11, kHello, kDisconnected };

// Dos juegos en el mismo proceso (servidor y cliente), todo con la API de scripting.
void testScripts() {
    std::printf("\nScripts: Network\n");
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "cramion_net_scripts";
    std::filesystem::remove_all(root);
    scripting::registerScriptComponents();
    {
        // El prefab de red: un NetworkObject rapido (y que no se teletransporte).
        ecs::World maker;
        ecs::Entity bola = maker.create("Bola");
        net::NetworkObject& n = bola.add<net::NetworkObject>();
        n.send_rate = 60.0f;
        n.max_speed = 20.0f;
        std::string error;
        check(ecs::createPrefab(maker, bola, root / "Prefabs" / "Bola.crprefab", &error), "crear el prefab de red");
    }

    Game server(root), client(root);
    server.world.create("Servidor");
    client.world.create("Cliente");
    server.scripts.start(server.world);
    client.scripts.start(client.world);

    // Start del servidor y del cliente.
    const json hosted = server.bridge({{"fn", "Network.host"}, {"args", {27781, 4}}});
    server.log.push_back("host " + std::string(hosted["ok"] == true && hosted["result"][0] == true ? "true" : "false"));
    server.call("Network.onPlayerJoined", {Value::function(kJoined)});
    server.call("Network.onPlayerLeft", {Value::function(kLeft)});
    server.call("Network.on", {Value("chat"), Value::function(kChat)});
    client.call("Network.connect", {Value("127.0.0.1"), Value(27781)});
    client.call("Network.onConnected", {Value::function(kConnected)});
    client.call("Network.on", {Value("hola"), Value::function(kHello)});
    check(client.call("Network.isConnecting").truthy(), "el cliente esta conectando");

    // Lo que hace cada script con sus callbacks.
    const auto serverScript = [&] {
        for (const auto& [id, args] : server.take()) {
            if (id == kJoined) {
                const int player = args[0].get<int>();
                server.log.push_back("entra " + std::to_string(player));
                server.call("Network.spawn", {Value("Prefabs/Bola"), Value(core::Vec3{0, 1, 0}), Value(player)});
                server.bridge({{"fn", "Network.send"},
                               {"args", {"hola", {{"texto", "bienvenido"}, {"n", player}, {"pos", {{"$v", {1, 2, 3}}}}}, player}}});
            } else if (id == kChat) {
                const Value d = server.value(args[0]);
                server.log.push_back("chat de " + std::to_string(args[1].get<int>()) + ": " + d["texto"].asString());
            } else if (id == kLeft) {
                server.log.push_back("sale " + std::to_string(args[0].get<int>()));
            }
        }
    };
    const auto clientScript = [&] {
        for (const auto& [id, args] : client.take()) {
            if (id == kConnected) {
                client.log.push_back("dentro " + std::to_string(args[0].get<int>()) +
                                     " servidor=" + (client.call("Network.isServer").truthy() ? "true" : "false"));
                Value chat = Value::object();
                chat.set("texto", "hola a todos");
                client.call("Network.send", {Value("chat"), chat});
            } else if (id == kHello) {
                const Value d = client.value(args[0]);
                char line[160];
                std::snprintf(line, sizeof(line), "hola de %d: %s %s y=%.1f", args[1].get<int>(), d["texto"].asString().c_str(),
                              d["n"].asString().c_str(), d["pos"].asVec3().y);
                client.log.push_back(line);
            } else if (id == kDisconnected) {
                client.log.push_back("fuera: " + args[0].get<std::string>());
            }
        }
    };
    const auto step = [&] {
        server.frame();
        client.frame();
        serverScript();
        clientScript();
        server.updateBall(0.016f);
        client.updateBall(0.016f);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    };

    ecs::Entity client_ball, server_ball;
    for (int i = 0; i < 300; ++i) {
        step();
        client_ball = client.ball();
        server_ball = server.ball();
        if (client_ball.valid() && server_ball.valid() && server_ball.worldPosition().x > 0.5f && hasLog(server.log, "var color")) break;
    }
    if (std::getenv("NET_LOG")) {
        for (auto& l : server.log) std::printf("S: %s\n", l.c_str());
        for (auto& l : client.log) std::printf("C: %s\n", l.c_str());
    }
    check(hasLog(server.log, "host true"), "Network.host (puente)");
    check(hasLog(client.log, "dentro 2 servidor=false"), "onConnected con mi id");
    check(hasLog(server.log, "entra 2"), "onPlayerJoined en el servidor");
    check(hasLog(server.log, "chat de 2: hola a todos"), "Network.send / Network.on con un objeto (y quien lo manda)");
    check(hasLog(client.log, "hola de 1: bienvenido 2 y=2.0"), "mensaje del servidor a un jugador, con numeros y un Vec3");
    check(client_ball.valid() && client_ball.get<net::NetworkObject>().owner == 2, "Network.spawn crea el prefab en el cliente, suyo");
    check(client_ball.valid() && client.get("Entity:netOwner", Value::entity(client_ball.handle())).asNumber() == 2.0 &&
              client.call("Network.find", {client.get("Entity:netId", Value::entity(client_ball.handle()))}).asEntity() ==
                  client_ball.handle(),
          "netId / netOwner / Network.find en el cliente");
    check(client_ball.valid() && client_ball.worldPosition().x > 0.5f, "el cliente mueve su objeto (isMine)");
    check(server_ball.valid() && server_ball.worldPosition().x > 0.3f, "y el servidor lo ve moverse (sincronizado y suavizado)");
    check(server_ball.valid() && !server.call("Entity:isMine", {}, Value::entity(server_ball.handle())).truthy(),
          "en el servidor no es suyo (isMine false)");
    check(hasLog(server.log, "var color=rojo"), "setNetVar del dueno llega como OnNetVar");
    check(server_ball.valid() &&
              server.call("Entity:getNetVar", {Value("color")}, Value::entity(server_ball.handle())).asString() == "rojo",
          "y getNetVar la lee en el servidor");
    const Value players = client.call("Network.players");
    check(players.size() == 2 && client.call("Network.playerCount").asNumber() == 2.0, "el cliente conoce a los 2 jugadores");
    check(client.call("Network.stats")["ping"].isNumber() && server.call("Network.stats")["objects"].asNumber() == 1.0,
          "Network.stats en los dos");
    check(client.scripts.networkStatus().rfind("Cliente 2", 0) == 0 &&
              server.scripts.networkStatus().find("2 jugador") != std::string::npos,
          "estado de la red para el editor");

    // Un movimiento imposible (max_speed): el servidor lo corrige.
    ecs::Entity cheat = client_ball;
    if (cheat.valid()) cheat.setWorldPosition(core::Vec3{500.0f, 1.0f, 0.0f});
    bool corrected = false;
    for (int i = 0; i < 200 && !corrected; ++i) {
        step();
        corrected = hasLog(client.messages, "OnNetCorrection");
    }
    check(corrected, "el servidor corrige un movimiento imposible (OnNetCorrection al script)");
    check(cheat.valid() && cheat.worldPosition().x < 100.0f, "y el objeto vuelve a donde dice el servidor");

    // Cambio de escena: la sesion sigue viva tras stop()/start().
    client.scripts.stop();
    // La escena nueva ya no tiene los objetos de red de la anterior.
    std::vector<entt::entity> old_objects;
    for (const auto h : client.world.registry().view<net::NetworkObject>()) old_objects.push_back(h);
    for (const entt::entity h : old_objects) client.world.destroy(client.world.wrap(h));
    client.scripts.start(client.world);
    check(client.scripts.networkStatus().rfind("Cliente 2", 0) == 0, "stop()/start() (Scene.load) no desconecta");

    // El cliente sale: el servidor lo ve y su objeto desaparece.
    client.call("Network.disconnect");
    check(client.scripts.networkStatus().empty() && !client.call("Network.isActive").truthy(), "Network.disconnect");
    bool left = false;
    for (int i = 0; i < 300 && !(left && !server.ball().valid()); ++i) {
        step();
        left = hasLog(server.log, "sale 2");
    }
    check(left, "onPlayerLeft en el servidor");
    check(!server.ball().valid() && server.call("Network.objects").size() == 0, "y el objeto del que sale desaparece");

    // Vuelve a entrar y el servidor cierra: onDisconnected.
    client.call("Network.onConnected", {Value::function(kConnected)});
    client.call("Network.onDisconnected", {Value::function(kDisconnected)});
    const Value again = client.call("Network.connect", {Value(), Value(27781)});
    check(again.isArray() && again[0].truthy(), "Network.connect devuelve {ok, error} (127.0.0.1 por defecto)");
    bool inside = false;
    for (int i = 0; i < 300 && !inside; ++i) {
        step();
        inside = hasLog(client.log, "dentro 3");
    }
    check(inside, "vuelve a entrar (jugador 3)");
    server.scripts.shutdownNetwork();
    check(server.scripts.networkStatus().empty(), "shutdownNetwork cierra la sesion");
    bool out = false;
    for (int i = 0; i < 300 && !out; ++i) {
        step();
        out = hasLog(client.log, "fuera");
    }
    check(out, "al cerrar el servidor, onDisconnected en el cliente");
    check(!client.call("Network.isConnected").truthy() && !client.ball().valid(), "desconectado y sin objetos de red");
    client.scripts.shutdownNetwork();
    server.scripts.stop();
    client.scripts.stop();
    std::filesystem::remove_all(root);
}

// Cada juego con su origen flotante (el cliente a 100 km del servidor y
// luego desplazandose): los objetos de red estan en el mismo sitio real.
void testFarOrigin() {
    std::printf("\nScripts: lejos del origen (cada uno con su origen flotante)\n");
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "cramion_net_far";
    std::filesystem::remove_all(root);
    scripting::registerScriptComponents();
    {
        ecs::World maker;
        ecs::Entity bola = maker.create("Bola");
        net::NetworkObject& n = bola.add<net::NetworkObject>();
        n.send_rate = 60.0f;
        std::string error;
        check(ecs::createPrefab(maker, bola, root / "Prefabs" / "Bola.crprefab", &error), "crear el prefab de red");
    }
    Game server(root), client(root);
    server.world.create("Servidor");
    client.world.create("Cliente");
    client.world.setOrigin(ecs::DVec3{100000.0, 0.0, -50000.0});  // su (0,0,0) local, a 100 km
    server.scripts.start(server.world);
    client.scripts.start(client.world);
    server.call("Network.host", {Value(27783), Value(4)});
    client.call("Network.connect", {Value("127.0.0.1"), Value(27783)});
    const auto step = [&] {
        server.frame();
        client.frame();
        server.take();
        client.take();
        server.updateBall(0.016f);  // la bola es del servidor: la mueve el
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    };
    bool spawned = false;
    ecs::Entity client_ball;
    for (int i = 0; i < 300 && !client_ball.valid(); ++i) {
        step();
        if (!spawned && server.call("Network.playerCount").asNumber() >= 2.0) {
            server.call("Network.spawn", {Value("Prefabs/Bola"), Value(core::Vec3{3.0f, 1.0f, 0.0f})});
            spawned = true;
        }
        client_ball = client.ball();
    }
    check(client_ball.valid(), "el cliente recibe el objeto del servidor");
    if (client_ball.valid()) {
        const ecs::DVec3 real = client.world.absolute(client_ball.worldPosition());
        check(std::abs(real.x - 3.0) < 0.05 && std::abs(real.y - 1.0) < 0.05 && std::abs(real.z) < 0.05,
              "en el mismo sitio real que en el servidor");
        check(client_ball.worldPosition().x < -99000.0f && client_ball.worldPosition().z > 49000.0f,
              "que en el cliente es otro punto local");
    }
    // El servidor la mueve; el cliente la sigue en coordenadas reales.
    for (int i = 0; i < 60; ++i) step();
    const ecs::Entity server_ball = server.ball();
    const auto gap = [&] {
        if (!server_ball.valid() || !client_ball.valid()) return 1.0e9;
        return std::abs(client.world.absolute(client_ball.worldPosition()).x - server.world.absolute(server_ball.worldPosition()).x);
    };
    check(server_ball.valid() && server_ball.worldPosition().x > 3.5f && gap() < 1.5,
          "se mueve en el servidor y el cliente la sigue (mismo sitio real)");
    // El origen del cliente se desplaza (como hace FloatingOrigin): lo que
    // tiene en el bufer de interpolacion se mueve con el mundo.
    const core::Vec3 shift{1024.0f, 0.0f, 0.0f};
    client.world.shiftOrigin(shift);
    client.scripts.shiftOrigin(shift);
    step();
    step();
    check(gap() < 1.5, "tras desplazar el origen del cliente no salta (1 km)");
    for (int i = 0; i < 30; ++i) step();
    check(gap() < 1.5, "y la sigue despues");
    client.scripts.shutdownNetwork();
    server.scripts.shutdownNetwork();
    server.scripts.stop();
    client.scripts.stop();
    std::filesystem::remove_all(root);
}

// --- 3.0: cuantizacion, replicacion por deltas, presupuesto, RPC, modos -------------
// Puertos 27801..27815 (los de arriba usan 27777..27783).

net::NetSettings deltaSettings() {
    net::NetSettings s;
    s.delta = true;
    s.snapshot_rate = 30.0f;
    s.bandwidth = 0.0f;  // sin limite (salvo en la prueba del presupuesto)
    return s;
}

// Hace girar a todos hasta que se cumpla `done` (max `ms`).
bool untilMs(const std::vector<Peer*>& peers, int ms, const std::function<bool()>& done) {
    for (int i = 0; i < ms / 5; ++i) {
        for (Peer* p : peers) p->pump();
        if (done()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return false;
}

void spin(const std::vector<Peer*>& peers, int ms) { untilMs(peers, ms, [] { return false; }); }

int countRpc(const Peer& p, const std::string& name) {
    int n = 0;
    for (const NetEvent& e : p.events) n += e.type == NetEvent::Type::Rpc && e.text == name ? 1 : 0;
    return n;
}

const NetEvent* findRpc(const Peer& p, const std::string& name) {
    for (const NetEvent& e : p.events) {
        if (e.type == NetEvent::Type::Rpc && e.text == name) return &e;
    }
    return nullptr;
}

bool hasWarning(const Peer& p, const std::string& text) {
    return std::any_of(p.events.begin(), p.events.end(), [&](const NetEvent& e) {
        return e.type == NetEvent::Type::Warning && e.text.find(text) != std::string::npos;
    });
}

NetValue argList(std::vector<NetValue> items) {
    NetValue t;
    t.type = NetValue::Type::Table;
    for (std::size_t i = 0; i < items.size(); ++i) t.entries.emplace_back(NetValue::num(static_cast<double>(i + 1)), std::move(items[i]));
    return t;
}

const NetValue* argAt(const NetValue& t, double key) {
    for (const auto& [k, v] : t.entries) {
        if (k.type == NetValue::Type::Number && k.number == key) return &v;
    }
    return nullptr;
}

float quatDot(const core::Quat& a, const core::Quat& b) { return std::abs(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w); }

core::Quat yaw(float degrees) {
    const float r = degrees * 0.0174532925f * 0.5f;
    return core::Quat{0.0f, std::sin(r), 0.0f, std::cos(r)};
}

net::NetPosition raised(const net::NetPosition& p, double dy) { return net::NetPosition{p.x, p.y + dy, p.z}; }

void testQuantization() {
    std::printf("\nCuantizacion y enteros variables (protocolo 3)\n");
    bool ok = true;
    for (const double v : {0.0, 0.0004, -0.0004, 1.2345678, -987.6543, 2500000.1234, -5.0e9, 1.0e12}) {
        const double back = net::dequantizeCoord(net::quantizeCoord(v, 0.001), 0.001);
        if (std::abs(back - v) > 0.0005 + std::abs(v) * 1e-15) ok = false;
    }
    check(ok, "posicion en pasos de 1 mm: error <= 0,5 mm (tambien a 5 millones de km)");
    check(net::quantizeCoord(1.0, 0.01) == 100 && net::dequantizeCoord(-250, 0.02) == -5.0, "precision configurable (1 cm, 2 cm)");
    check(net::quantizeCoord(std::nan(""), 0.001) == 0 && net::quantizeCoord(1e300, 0.001) > 0 &&
              net::quantizeCoord(-1e300, 0.001) < 0,
          "NaN e infinitos no rompen nada");

    std::mt19937 rng(7);
    std::uniform_real_distribution<float> u(-1.0f, 1.0f);
    float worst10 = 1.0f;
    float worst15 = 1.0f;
    bool fits = true;
    bool same_sign = true;
    for (int i = 0; i < 4000; ++i) {
        const core::Quat q = core::normalize(core::Quat{u(rng), u(rng), u(rng), u(rng)});
        const std::uint64_t p10 = net::packRotation(q, 10);
        worst10 = std::min(worst10, quatDot(q, net::unpackRotation(p10, 10)));
        worst15 = std::min(worst15, quatDot(q, net::unpackRotation(net::packRotation(q, 15), 15)));
        fits = fits && p10 < (std::uint64_t{1} << 32);
        same_sign = same_sign && net::packRotation(core::Quat{-q.x, -q.y, -q.z, -q.w}, 10) == p10;
    }
    // 10 bits: medio paso de 0,0007 por componente, unos 0,3 grados como mucho (producto > 0,999997).
    check(worst10 > 0.99999f, "giro en smallest three de 10 bits: menos de medio grado de error");
    check(worst15 > 0.9999995f, "con 15 bits, casi exacto");
    check(fits && same_sign, "cabe en 4 bytes y q y -q (el mismo giro) dan lo mismo");
    const core::Quat id = net::unpackRotation(net::packRotation(core::Quat{}, 10), 10);
    const core::Quat y90 = net::unpackRotation(net::packRotation(yaw(90.0f), 10), 10);
    check(id.x == 0.0f && id.y == 0.0f && id.z == 0.0f && id.w == 1.0f, "la identidad vuelve exacta");
    check(quatDot(y90, yaw(90.0f)) > 0.99999f && y90.x == 0.0f && y90.z == 0.0f, "un giro de un eje no tuerce los otros");

    std::string bytes;
    const std::uint64_t values[] = {0, 1, 127, 128, 300, 16383, 16384, 0xFFFFFFFFull, 0x8000000000000000ull, ~std::uint64_t{0}};
    for (const std::uint64_t v : values) net::putVarint(bytes, v);
    std::size_t at = 0;
    bool same = true;
    for (const std::uint64_t v : values) {
        std::uint64_t back = 0;
        same = same && net::getVarint(bytes, at, back) && back == v;
    }
    check(same && at == bytes.size(), "enteros variables: ida y vuelta");
    std::string one, two, ten;
    net::putVarint(one, 127);
    net::putVarint(two, 128);
    net::putVarint(ten, ~std::uint64_t{0});
    check(one.size() == 1 && two.size() == 2 && ten.size() == 10, "1 byte hasta 127, 10 el mayor");
    check(net::zigzag(0) == 0 && net::zigzag(-1) == 1 && net::zigzag(1) == 2 && net::zigzag(-2) == 3 &&
              net::unzigzag(net::zigzag(INT64_MIN)) == INT64_MIN && net::unzigzag(net::zigzag(INT64_MAX)) == INT64_MAX,
          "zigzag: los negativos pequenos, cortos");
    std::uint64_t v = 0;
    std::size_t at2 = 0;
    check(!net::getVarint(std::string("\x80", 1), at2, v), "un entero cortado se rechaza");
    at2 = 0;
    check(!net::getVarint(std::string(11, '\x80'), at2, v), "y uno de mas de 10 bytes");
}

void testDeltaReplication() {
    std::printf("\nReplicacion por deltas (protocolo 3)\n");
    const std::uint16_t port = 27801;
    Peer server, a, b;
    std::string error;
    for (Peer* p : {&server, &a, &b}) p->session.configure(deltaSettings());
    check(server.session.host(port, 8, &error) && server.session.protocol() == net::kProtocolDelta,
          "servidor con replicacion por deltas: protocolo 3");
    check(a.session.connect("127.0.0.1", port, &error) && b.session.connect("127.0.0.1", port, &error), "dos clientes con deltas");
    check(untilMs({&server, &a, &b}, 3000, [&] { return a.session.connected() && b.session.connected(); }), "entran");
    const std::uint32_t box = server.session.spawn("Prefabs/Caja", net::NetPosition{10.0, 0.0, 0.0}, core::Quat{}, net::kServerId);
    const std::uint32_t avatar = server.session.spawn("Prefabs/Jugador", net::NetPosition{0.0, 0.0, 0.0}, core::Quat{}, 2);
    check(untilMs({&server, &a, &b}, 3000, [&] {
              return a.session.object(box) && a.session.object(avatar) && b.session.object(box) && b.session.object(avatar);
          }),
          "los objetos aparecen en los dos");
    a.events.clear();
    b.events.clear();
    net::NetPosition box_at{10.0, 0.5, -3.25};
    net::NetPosition avatar_at{};
    core::Quat box_rot{};
    for (int i = 1; i <= 25; ++i) {
        box_at = net::NetPosition{10.0 + i * 0.0137, 0.5, -3.25};
        box_rot = yaw(static_cast<float>(i) * 7.0f);
        avatar_at = net::NetPosition{i * 0.05, 0.0, 1000000.0 + i * 0.25};
        server.session.sendTransform(box, box_at, box_rot);
        a.session.sendTransform(avatar, avatar_at, core::Quat{});
        spin({&server, &a, &b}, 20);
    }
    const auto closeTo = [](const net::NetPosition& p, const net::NetPosition& q) {
        return std::abs(p.x - q.x) <= 0.0006 && std::abs(p.y - q.y) <= 0.0006 && std::abs(p.z - q.z) <= 0.0006;
    };
    check(untilMs({&server, &a, &b}, 3000, [&] {
              const net::NetObject* bb = b.session.object(box);
              const net::NetObject* ba = b.session.object(avatar);
              return bb && ba && closeTo(bb->position, box_at) && closeTo(ba->position, avatar_at);
          }),
          "B ve donde estan de verdad (error < 1 mm, tambien a 1.000 km)");
    const net::NetObject* bb = b.session.object(box);
    check(bb != nullptr && quatDot(bb->rotation, box_rot) > 0.99995f, "y con su giro");
    check(a.session.object(box) != nullptr && closeTo(a.session.object(box)->position, box_at), "A tambien ve la caja del servidor");
    int own = 0;
    for (const NetEvent& e : a.events) own += e.type == NetEvent::Type::Transform && e.net_id == avatar ? 1 : 0;
    check(own == 0, "a A no le vuelve su propio jugador");
    const net::NetStats st = server.session.stats();
    check(st.entries_full > 0 && st.entries_delta > st.entries_full, "el primero va entero, el resto como diferencia");
    const double per_entry =
        static_cast<double>(st.snapshot_bytes) / static_cast<double>(std::max<std::uint64_t>(st.entries_full + st.entries_delta, 1));
    char line[200];
    std::snprintf(line, sizeof(line), "%.1f bytes por objeto con la cabecera (protocolo 2: 31 por posicion)", per_entry);
    check(per_entry < 31.0, line);
    check(b.session.stats().entries_missing_base == 0 && b.session.stats().snapshots_received > 0,
          "sin bases perdidas (sin perdida de paquetes)");
    // Quietos: en cuanto lo confirman, no se manda nada mas.
    spin({&server, &a, &b}, 300);
    const std::uint64_t sent = server.session.stats().snapshots_sent;
    const std::uint64_t unchanged = server.session.stats().entries_unchanged;
    spin({&server, &a, &b}, 400);
    check(server.session.stats().snapshots_sent == sent && server.session.stats().entries_unchanged > unchanged,
          "quietos y confirmados: ninguna instantanea");

    // Con perdida (simulador de red, 35 %): lo que no se confirma se repite y todo converge.
    cvar::Registry::instance().execute("net.SimLossPercent 35");
    for (int i = 1; i <= 40; ++i) {
        box_at = net::NetPosition{12.0 + i * 0.031, 0.5 + i * 0.01, -3.25};
        server.session.sendTransform(box, box_at, yaw(static_cast<float>(i) * 3.0f));
        spin({&server, &a, &b}, 15);
    }
    cvar::Registry::instance().execute("net.SimLossPercent 0");
    check(untilMs({&server, &a, &b}, 4000, [&] {
              const net::NetObject* o = b.session.object(box);
              return o && closeTo(o->position, box_at) && a.session.object(box) && closeTo(a.session.object(box)->position, box_at);
          }),
          "con un 35 % de perdida, los dos acaban en la posicion final");
    server.session.close();
    untilMs({&a, &b}, 2000, [&] { return !a.session.connected() && !b.session.connected(); });
}

void testBudgetAndInterest() {
    std::printf("\nPresupuesto, prioridad e interes (protocolo 3)\n");
    const std::uint16_t port = 27803;
    Peer server, a;
    std::string error;
    net::NetSettings s = deltaSettings();
    s.snapshot_rate = 10.0f;
    s.bandwidth = 600.0f;  // 60 bytes por instantanea (y como mucho 128 ahorrados)
    s.priority_distance = 10.0f;
    server.session.configure(s);
    a.session.configure(deltaSettings());
    check(server.session.host(port, 8, &error), "servidor con 600 bytes/s por jugador");
    check(a.session.connect("127.0.0.1", port, &error), "A conecta");
    check(untilMs({&server, &a}, 3000, [&] { return a.session.connected(); }), "entra");
    const std::uint32_t avatar = server.session.spawn("Prefabs/Jugador", net::NetPosition{0.0, 0.0, 0.0}, core::Quat{}, 2);
    std::vector<std::uint32_t> near_ids, far_ids;
    for (int i = 0; i < 10; ++i) {
        near_ids.push_back(server.session.spawn("Prefabs/Caja", net::NetPosition{2.0 + i, 0.0, 0.0}, core::Quat{}, net::kServerId));
    }
    for (int i = 0; i < 20; ++i) {
        far_ids.push_back(server.session.spawn("Prefabs/Caja", net::NetPosition{1000.0 + i, 0.0, 0.0}, core::Quat{}, net::kServerId));
    }
    check(untilMs({&server, &a}, 3000, [&] { return a.session.objects().size() == 31; }), "A recibe los 31 objetos");
    // Su jugador en el origen: el servidor sabe donde esta A.
    a.session.sendTransform(avatar, net::NetPosition{0.0, 0.0, 0.0}, core::Quat{});
    // Lo inicial va entero y por partes; se espera a que todo este confirmado (sin instantaneas medio segundo).
    std::uint64_t last_sent = ~std::uint64_t{0};
    auto last_change = std::chrono::steady_clock::now();
    const bool settled = untilMs({&server, &a}, 10000, [&] {
        const std::uint64_t now_sent = server.session.stats().snapshots_sent;
        if (now_sent != last_sent) {
            last_sent = now_sent;
            last_change = std::chrono::steady_clock::now();
        }
        return now_sent > 0 && std::chrono::steady_clock::now() - last_change > std::chrono::milliseconds(500);
    });
    check(settled && server.session.stats().entries_deferred > 0, "lo inicial (30 enteros) no cabe de una vez: llega por partes");
    // La cubeta del servidor se llena con el tiempo entre sus vueltas: una
    // justo antes de medir, asi lo que se cuenta empieza en t0.
    server.pump();
    a.events.clear();
    const std::uint64_t deferred = server.session.stats().entries_deferred;
    const std::uint64_t bytes = server.session.stats().snapshot_bytes;
    const auto t0 = std::chrono::steady_clock::now();
    for (const std::uint32_t id : far_ids) server.session.sendTransform(id, raised(server.session.object(id)->position, 1.0), core::Quat{});
    for (const std::uint32_t id : near_ids) server.session.sendTransform(id, raised(server.session.object(id)->position, 1.0), core::Quat{});
    std::set<std::uint32_t> got;
    std::vector<std::uint32_t> order;
    const bool all = untilMs({&server, &a}, 6000, [&] {
        for (const NetEvent& e : a.events) {
            if (e.type == NetEvent::Type::Transform && got.insert(e.net_id).second) order.push_back(e.net_id);
        }
        return got.size() == 30;
    });
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    bool near_first = order.size() >= 10;
    for (std::size_t i = 0; i < 10 && i < order.size(); ++i) {
        near_first = near_first && std::find(near_ids.begin(), near_ids.end(), order[i]) != near_ids.end();
    }
    check(near_first, "lo cercano al jugador va primero");
    check(server.session.stats().entries_deferred > deferred, "lo que no cabe en el presupuesto espera");
    check(all, "y al final llega todo (la prioridad crece mientras espera: nada se queda sin ir)");
    const double used = static_cast<double>(server.session.stats().snapshot_bytes - bytes);
    char line[200];
    std::snprintf(line, sizeof(line), "respeta el presupuesto: %.0f bytes en %.2f s (600 B/s + 128 ahorrados)", used, seconds);
    // Cubeta: lo ahorrado (como mucho 128) + 600 B/s. Margen: 50 ms (30 bytes) por si el sistema para el
    // hilo entre la ultima vuelta del servidor y t0 (las pruebas van con prioridad baja).
    check(used <= 600.0 * seconds + 128.0 + 30.0, line);
    server.session.close();
    spin({&a}, 100);

    // Interes: con radio de 50 m, lo lejano no se manda hasta que el jugador se acerca.
    Peer server2, c;
    net::NetSettings s2 = deltaSettings();
    s2.interest_radius = 50.0f;
    server2.session.configure(s2);
    c.session.configure(deltaSettings());
    check(server2.session.host(27805, 8, &error), "servidor con radio de interes de 50 m");
    check(c.session.connect("127.0.0.1", 27805, &error), "C conecta");
    check(untilMs({&server2, &c}, 3000, [&] { return c.session.connected(); }), "entra");
    const std::uint32_t me = server2.session.spawn("Prefabs/Jugador", net::NetPosition{0.0, 0.0, 0.0}, core::Quat{}, 2);
    const std::uint32_t close_box = server2.session.spawn("Prefabs/Caja", net::NetPosition{5.0, 0.0, 0.0}, core::Quat{}, net::kServerId);
    const std::uint32_t far_box = server2.session.spawn("Prefabs/Caja", net::NetPosition{500.0, 0.0, 0.0}, core::Quat{}, net::kServerId);
    check(untilMs({&server2, &c}, 3000, [&] { return c.session.objects().size() == 3; }), "C recibe los 3 objetos (aparecer va a todos)");
    c.session.sendTransform(me, net::NetPosition{0.0, 0.0, 0.0}, core::Quat{});
    spin({&server2, &c}, 200);
    c.events.clear();
    server2.session.sendTransform(close_box, net::NetPosition{6.0, 0.0, 0.0}, core::Quat{});
    server2.session.sendTransform(far_box, net::NetPosition{501.0, 0.0, 0.0}, core::Quat{});
    const auto moved = [&](std::uint32_t id) {
        return std::any_of(c.events.begin(), c.events.end(),
                           [&](const NetEvent& e) { return e.type == NetEvent::Type::Transform && e.net_id == id; });
    };
    check(untilMs({&server2, &c}, 2000, [&] { return moved(close_box); }), "lo cercano se mueve");
    spin({&server2, &c}, 300);
    check(!moved(far_box) && server2.session.stats().entries_out_of_interest > 0, "lo que esta fuera del radio no se manda");
    c.session.sendTransform(me, net::NetPosition{480.0, 0.0, 0.0}, core::Quat{});
    check(untilMs({&server2, &c}, 2000, [&] { return moved(far_box) && std::abs(c.session.object(far_box)->position.x - 501.0) < 0.001; }),
          "al acercarse el jugador, llega su estado");

    // Una posicion NaN (un cliente puede mandarla de lo suyo): sin distancia, no
    // una prioridad NaN (con ella std::sort no tiene un orden valido).
    std::vector<std::uint32_t> boxes;
    for (int i = 0; i < 24; ++i) {
        boxes.push_back(server2.session.spawn("Prefabs/Caja", net::NetPosition{470.0 + i, 0.0, 0.0}, core::Quat{}, net::kServerId));
    }
    const std::uint32_t broken = server2.session.spawn("Prefabs/Caja", net::NetPosition{480.0, 1.0, 0.0}, core::Quat{}, net::kServerId);
    check(untilMs({&server2, &c}, 3000, [&] { return c.session.objects().size() == 28; }), "25 cajas mas cerca del jugador");
    spin({&server2, &c}, 200);
    c.events.clear();
    server2.session.sendTransform(broken, net::NetPosition{std::nan(""), 1.0, 0.0}, core::Quat{});
    for (const std::uint32_t id : boxes) server2.session.sendTransform(id, raised(server2.session.object(id)->position, 2.0), core::Quat{});
    check(untilMs({&server2, &c}, 3000, [&] { return std::all_of(boxes.begin(), boxes.end(), moved) && moved(broken); }),
          "con una posicion NaN entre ellas, todas siguen llegando");
    check(c.session.object(broken) != nullptr && c.session.object(broken)->position.x == 0.0 &&
              std::abs(c.session.object(broken)->position.y - 1.0) < 0.001,
          "y la rota llega como 0 (la cuantizacion no deja pasar NaN)");
    server2.session.close();
    spin({&c}, 100);
}

void testDeltaVersions() {
    std::printf("\nProtocolos distintos (2 y 3)\n");
    std::string error;
    {
        Peer server, client;
        server.session.configure(net::NetSettings{});  // la de siempre
        client.session.configure(deltaSettings());
        check(server.session.host(27807, 8, &error) && server.session.protocol() == net::kProtocolVersion, "servidor con el protocolo 2");
        check(client.session.connect("127.0.0.1", 27807, &error) && client.session.protocol() == net::kProtocolDelta,
              "un cliente con deltas (3) intenta entrar...");
        const NetEvent* out = nullptr;
        untilMs({&server, &client}, 3000, [&] { return (out = client.find(NetEvent::Type::Disconnected)) != nullptr; });
        check(out != nullptr && out->text.find("net.Replication") != std::string::npos && out->text.find("deltas") != std::string::npos,
              "...y le dice por que (y que CVar tocar)");
        check(hasWarning(server, "otra version") && server.session.players().size() == 1, "el servidor avisa y no cuenta como jugador");
        server.session.close();
    }
    {
        Peer server, client;
        server.session.configure(deltaSettings());
        client.session.configure(net::NetSettings{});
        check(server.session.host(27807, 8, &error) && server.session.protocol() == net::kProtocolDelta, "servidor con deltas (3)");
        check(client.session.connect("127.0.0.1", 27807, &error), "un cliente con el 2 intenta entrar...");
        const NetEvent* out = nullptr;
        untilMs({&server, &client}, 3000, [&] { return (out = client.find(NetEvent::Type::Disconnected)) != nullptr; });
        check(out != nullptr && out->text.find("net.Replication") != std::string::npos, "...y tambien se le explica");
        server.session.close();
    }
    {
        net::NetworkSession s;
        check(s.protocol() == net::NetSettings::fromCVars().protocol() && s.protocol() == net::kProtocolVersion,
              "sin tocar nada: protocolo 2 (los juegos de antes, como Horizonz, igual)");
    }
}

// Un servidor (protocolo 2 con capacidades) y dos clientes: RPC y modos de envio.
void testRpc() {
    std::printf("\nRPC\n");
    const std::uint16_t port = 27809;
    Peer server, a, b;
    std::string error;
    net::NetSettings ss;
    ss.rpc_rate = 20.0f;  // rafaga de 40
    ss.rpc_max_bytes = 512;
    server.session.configure(ss);
    net::NetSettings cs;
    cs.rpc_max_bytes = 1u << 20;  // el cliente deja pasar lo grande: lo para el servidor
    a.session.configure(cs);
    b.session.configure(cs);
    check(server.session.host(port, 8, &error) && server.session.protocol() == net::kProtocolVersion, "servidor (protocolo 2)");
    check(a.session.connect("127.0.0.1", port, &error) && b.session.connect("127.0.0.1", port, &error), "A y B conectan");
    check(untilMs({&server, &a, &b}, 3000, [&] {
              return a.session.connected() && b.session.connected() && server.session.supports(2, net::kFeatureRpc) &&
                     server.session.supports(3, net::kFeatureRpc);
          }),
          "entran y el servidor sabe que entienden RPC (Hello)");
    check(a.session.supports(net::kServerId, net::kFeatureRpc | net::kFeatureSendModes), "y ellos, que el servidor tambien");
    const std::uint32_t door = server.session.spawn("Prefabs/Puerta", net::NetPosition{0.0, 0.0, 0.0}, core::Quat{}, 2);  // de A
    check(untilMs({&server, &a, &b}, 3000, [&] { return a.session.object(door) && b.session.object(door); }), "la puerta (de A) aparece");

    std::string why;
    check(a.session.rpc(door, "Golpe", net::RpcTarget::All, 0, argList({NetValue::num(10), NetValue::str("fuego")}), true, &why),
          "A: Golpe a Todos");
    check(untilMs({&server, &a, &b}, 2000, [&] { return countRpc(server, "Golpe") && countRpc(a, "Golpe") && countRpc(b, "Golpe"); }),
          "llega al servidor, a B y a A (de vuelta: el servidor lo acepto)");
    const NetEvent* golpe = findRpc(b, "Golpe");
    check(golpe != nullptr && golpe->peer == 2 && golpe->net_id == door && argAt(golpe->value, 1) &&
              argAt(golpe->value, 1)->number == 10.0 && argAt(golpe->value, 2) && argAt(golpe->value, 2)->text == "fuego",
          "con sus argumentos, el objeto y quien lo pidio");

    a.session.rpc(door, "Eco", net::RpcTarget::Others, 0, argList({}));
    a.session.rpc(door, "Solo", net::RpcTarget::Server, 0, argList({}));
    check(untilMs({&server, &a, &b}, 2000, [&] { return countRpc(server, "Eco") && countRpc(b, "Eco") && countRpc(server, "Solo"); }),
          "Otros: servidor y B; Servidor: solo el servidor");
    spin({&server, &a, &b}, 100);
    check(countRpc(a, "Eco") == 0 && countRpc(a, "Solo") == 0 && countRpc(b, "Solo") == 0, "a quien no toca no le llega");

    // Validacion en el servidor: B no es el dueno.
    check(b.session.rpc(door, "Robar", net::RpcTarget::All, 0, argList({})), "B pide Robar en la puerta de A...");
    check(untilMs({&server, &a, &b}, 2000, [&] { return hasWarning(server, "Robar"); }), "...el servidor lo rechaza con un aviso");
    spin({&server, &a, &b}, 100);
    check(countRpc(server, "Robar") + countRpc(a, "Robar") + countRpc(b, "Robar") == 0 && server.session.stats().rpc_rejected >= 1,
          "y no se ejecuta en ningun sitio");
    server.session.setRpcPermission("Abrir", net::RpcPermission::Anyone);
    b.session.rpc(door, "Abrir", net::RpcTarget::Owner, 0, argList({}));
    check(untilMs({&server, &a, &b}, 2000, [&] { return countRpc(a, "Abrir") == 1; }), "rpcPermission cualquiera: B abre la puerta de A");
    check(findRpc(a, "Abrir") != nullptr && findRpc(a, "Abrir")->peer == 3 && countRpc(server, "Abrir") == 0,
          "le llega solo al dueno, de parte de B");
    server.session.setPublicRpcs(door, {"Usar"});
    b.session.rpc(door, "Usar", net::RpcTarget::Server, 0, argList({}));
    check(untilMs({&server, &a, &b}, 2000, [&] { return countRpc(server, "Usar") == 1; }), "RPC publico del objeto: cualquiera lo pide");
    server.session.setRpcPermission("Admin", net::RpcPermission::ServerOnly);
    a.session.rpc(door, "Admin", net::RpcTarget::All, 0, argList({}));
    check(untilMs({&server, &a, &b}, 2000, [&] { return hasWarning(server, "Admin"); }), "solo servidor: ni el dueno puede");
    check(server.session.rpc(door, "Privado", net::RpcTarget::Client, 3, argList({NetValue::boolean(true)})),
          "el servidor: Privado al cliente 3");
    check(untilMs({&server, &a, &b}, 2000, [&] { return countRpc(b, "Privado") == 1; }), "llega a B");
    spin({&server, &a, &b}, 100);
    check(countRpc(a, "Privado") == 0 && countRpc(server, "Privado") == 0 && findRpc(b, "Privado")->peer == net::kServerId,
          "y a nadie mas (de parte del servidor)");
    a.session.rpc(door, "MioSolo", net::RpcTarget::Owner, 0, argList({}));
    a.pump();
    check(countRpc(a, "MioSolo") == 1 && countRpc(server, "MioSolo") == 0, "Dueno siendo yo el dueno: aqui mismo, sin red");
    a.session.rpc(door, "Rapido", net::RpcTarget::All, 0, argList({}), false);
    check(untilMs({&server, &a, &b}, 2000, [&] { return countRpc(b, "Rapido") == 1; }), "un RPC no fiable tambien llega");
    check(!a.session.rpc(12345, "X", net::RpcTarget::All, 0, argList({}), true, &why) && why.find("objeto de red") != std::string::npos,
          "en un objeto que no existe: false y el motivo");

    // Tamano: el servidor (512 bytes) rechaza lo que el cliente (1 MB) deja pasar.
    a.session.rpc(door, "Grande", net::RpcTarget::Server, 0, argList({NetValue::str(std::string(2000, 'x'))}));
    check(untilMs({&server, &a, &b}, 2000, [&] { return hasWarning(server, "demasiado grande"); }),
          "el servidor rechaza un RPC demasiado grande");
    check(countRpc(server, "Grande") == 0, "y no lo ejecuta");
    net::NetSettings small = cs;
    small.rpc_max_bytes = 256;
    b.session.configure(small);
    check(b.session.settings().rpc_max_bytes == (1u << 20), "configure con la partida abierta vale para la siguiente");

    // Limite por conexion: 100 de golpe, el servidor acepta la rafaga (40) y corta el resto.
    for (int i = 0; i < 100; ++i) a.session.rpc(door, "Spam", net::RpcTarget::Server, 0, argList({NetValue::num(i)}));
    spin({&server, &a, &b}, 300);
    const int spam = countRpc(server, "Spam");
    char line[200];
    std::snprintf(line, sizeof(line), "limite por conexion: %d de 100 aceptados, %llu cortados", spam,
                  static_cast<unsigned long long>(server.session.stats().rpc_rate_limited));
    check(spam > 0 && spam <= 46 && server.session.stats().rpc_rate_limited >= 50, line);

    std::printf("\nModos de envio\n");
    server.events.clear();
    b.events.clear();
    for (int i = 1; i <= 5; ++i) a.session.send("Pos", NetValue::num(i), net::kEveryone, net::SendMode::Sequenced);
    a.session.send("Ruido", NetValue::str("shh"), net::kEveryone, net::SendMode::Unreliable);
    server.session.send("Tick", NetValue::num(7), 3, net::SendMode::Sequenced);
    check(untilMs({&server, &a, &b}, 2000, [&] {
              const NetEvent* last = nullptr;
              for (const NetEvent& e : b.events) {
                  if (e.type == NetEvent::Type::Message && e.text == "Pos") last = &e;
              }
              return last != nullptr && last->value.number == 5.0 && last->peer == 2 && b.find(NetEvent::Type::Message, "Ruido") &&
                     b.find(NetEvent::Type::Message, "Tick") && server.find(NetEvent::Type::Message, "Pos");
          }),
          "secuenciado y no fiable: llegan a B (de A, por el servidor) y al servidor");
    check(a.find(NetEvent::Type::Message, "Tick") == nullptr, "el del servidor a B no le llega a A");
    server.session.close();
    spin({&a, &b}, 100);

    // Secuenciado: lo viejo que llega tarde se tira (paquetes hechos a mano).
    const auto userEx = [](std::uint16_t seq, const std::string& name, double value) {
        std::string p(1, '\x0d');  // kUserEx
        p.push_back('\x02');       // secuenciado
        const auto put32 = [&p](std::uint32_t v) {
            for (int i = 0; i < 4; ++i) p.push_back(static_cast<char>((v >> (8 * i)) & 0xff));
        };
        put32(1);
        put32(0);
        p.push_back(static_cast<char>(seq & 0xff));
        p.push_back(static_cast<char>(seq >> 8));
        put32(static_cast<std::uint32_t>(name.size()));
        p += name;
        net::encodeValue(p, NetValue::num(value));
        return p;
    };
    net::NetworkSession seq;
    seq.receiveForTest(net::NetRole::Client, net::kServerId, userEx(5, "Pos", 5));
    seq.receiveForTest(net::NetRole::Client, net::kServerId, userEx(3, "Pos", 3));
    seq.receiveForTest(net::NetRole::Client, net::kServerId, userEx(6, "Pos", 6));
    seq.receiveForTest(net::NetRole::Client, net::kServerId, userEx(1, "Otro", 1));
    seq.receiveForTest(net::NetRole::Client, net::kServerId, userEx(2, "Pos", 2));
    std::vector<double> got;
    for (const NetEvent& e : seq.takeEvents()) {
        if (e.type == NetEvent::Type::Message) got.push_back(e.value.number);
    }
    check(got == std::vector<double>({5.0, 6.0, 1.0}) && seq.stats().stale_dropped == 2,
          "secuenciado: llegan 5, 6 y el de otro nombre; 3 y 2 (viejos) se tiran");
    seq.receiveForTest(net::NetRole::Client, net::kServerId, userEx(65535, "Vuelta", 1));
    seq.receiveForTest(net::NetRole::Client, net::kServerId, userEx(2, "Vuelta", 2));  // dio la vuelta: es nuevo
    int wrapped = 0;
    for (const NetEvent& e : seq.takeEvents()) wrapped += e.type == NetEvent::Type::Message ? 1 : 0;
    check(wrapped == 2, "la secuencia de 16 bits puede dar la vuelta");
}

// Motores de antes: un servidor 2.8 (o el de Node de Horizonz) y un cliente 2.8.
void testLegacyPeers() {
    std::printf("\nCon motores anteriores (protocolo 2 sin capacidades)\n");
    std::string error;
    {
        Peer old_server, a;
        old_server.session.simulateLegacy(true);
        check(old_server.session.host(27811, 8, &error), "un servidor 2.8");
        check(a.session.connect("127.0.0.1", 27811, &error), "un cliente 3.0 entra");
        check(untilMs({&old_server, &a}, 3000, [&] { return a.session.connected(); }), "y esta dentro (mismo protocolo 2)");
        check(!a.session.supports(net::kServerId, net::kFeatureRpc), "sabe que ese servidor no entiende RPC");
        const std::uint32_t mine = old_server.session.spawn("Prefabs/Jugador", net::NetPosition{}, core::Quat{}, 2);
        untilMs({&old_server, &a}, 2000, [&] { return a.session.object(mine) != nullptr; });
        std::string why;
        check(!a.session.rpc(mine, "Golpe", net::RpcTarget::All, 0, argList({}), true, &why) &&
                  why.find("version anterior") != std::string::npos,
              "rpc devuelve false: actualiza el servidor");
        a.session.send("Estado", NetValue::num(1), net::kEveryone, net::SendMode::Sequenced);
        a.session.send("Chat", NetValue::str("hola"), net::kEveryone, net::SendMode::Reliable);
        check(untilMs({&old_server, &a}, 2000, [&] {
                  return old_server.find(NetEvent::Type::Message, "Estado") && old_server.find(NetEvent::Type::Message, "Chat");
              }),
              "los mensajes con modo le llegan como los de siempre");
        check(old_server.session.stats().unknown_packets == 0, "y no le llega ningun paquete nuevo (ni el Hello)");
        old_server.session.close();
        spin({&a}, 100);
    }
    {
        Peer server, old_client, a;
        server.session.setHelloTimeout(0.3);
        old_client.session.simulateLegacy(true);
        check(server.session.host(27813, 8, &error), "un servidor 3.0 (protocolo 2)");
        check(old_client.session.connect("127.0.0.1", 27813, &error) && a.session.connect("127.0.0.1", 27813, &error),
              "entran un cliente 2.8 y uno 3.0");
        check(untilMs({&server, &old_client, &a}, 3000, [&] { return old_client.session.connected() && a.session.connected(); }),
              "los dos dentro");
        const std::uint32_t old_id = old_client.session.localId();
        const std::uint32_t a_id = a.session.localId();
        const std::uint32_t box = server.session.spawn("Prefabs/Caja", net::NetPosition{}, core::Quat{}, net::kServerId);
        server.session.rpc(box, "Hola", net::RpcTarget::All, 0, argList({}));
        server.session.send("Estado", NetValue::num(3), old_id, net::SendMode::Sequenced);
        check(untilMs({&server, &old_client, &a}, 3000, [&] {
                  return countRpc(a, "Hola") == 1 && old_client.find(NetEvent::Type::Message, "Estado") != nullptr &&
                         hasWarning(server, "version anterior");
              }),
              "el 3.0 recibe el RPC, el 2.8 el mensaje (como los de siempre) y el servidor avisa de que no recibe RPC");
        check(server.session.supports(a_id, net::kFeatureRpc) && !server.session.supports(old_id, net::kFeatureRpc),
              "el servidor distingue a cada uno");
        check(old_client.session.stats().unknown_packets == 0 && countRpc(old_client, "Hola") == 0,
              "al 2.8 no le llega nada que no entienda");
        server.session.close();
        spin({&old_client, &a}, 100);
    }
}

// Con la API de scripting: Entity:rpc, Network.rpcPermission/configure/settings y modos.
void testScriptRpc() {
    std::printf("\nScripts: RPC y ajustes de red\n");
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "cramion_net_rpc";
    std::filesystem::remove_all(root);
    scripting::registerScriptComponents();
    {
        ecs::World maker;
        ecs::Entity bola = maker.create("Bola");
        net::NetworkObject& n = bola.add<net::NetworkObject>();
        n.public_rpcs = "Tocar, Saludar";
        n.priority = 2.0f;
        std::string error;
        check(ecs::createPrefab(maker, bola, root / "Prefabs" / "Bola.crprefab", &error), "prefab con RPC publicos y prioridad");
    }
    Game server(root), client(root), offline(root);
    server.world.create("Servidor");
    client.world.create("Cliente");
    ecs::Entity alone = offline.world.create("Solo");
    server.scripts.start(server.world);
    client.scripts.start(client.world);
    offline.scripts.start(offline.world);

    // Sin partida: un juego de un jugador ejecuta el RPC aqui (salvo Otros).
    check(offline.call("Entity:rpc", {Value("Saltar"), Value("Todos"), Value(true), Value(3)}, Value::entity(alone.handle())).truthy() &&
              hasLog(offline.messages, "OnNetRpc") && hasLog(offline.messages, "\"Saltar\""),
          "sin red, Entity:rpc llega a los scripts del objeto");
    offline.messages.clear();
    offline.call("Entity:rpc", {Value("Nada"), Value("Otros")}, Value::entity(alone.handle()));
    check(offline.messages.empty(), "y Otros no llega a nadie");
    check(!offline.call("Entity:rpc", {Value("X"), Value("Marte")}, Value::entity(alone.handle())).truthy() &&
              hasLog(offline.log, "destino no valido"),
          "un destino que no existe da error");

    // Ajustes.
    const Value before = offline.call("Network.settings");
    check(!before["replication"].truthy() && before["protocol"].asNumber() == 2.0 && offline.call("Network.protocol").asNumber() == 2.0,
          "Network.settings / protocol: por defecto, la replicacion de siempre (2)");
    Value cfg = Value::object();
    cfg.set("replication", true);
    cfg.set("bandwidth", 32000);
    cfg.set("positionPrecision", 0.01);
    offline.call("Network.configure", {cfg});
    const Value after = offline.call("Network.settings");
    check(after["protocol"].asNumber() == 3.0 && after["bandwidth"].asNumber() == 32000.0 &&
              std::abs(after["positionPrecision"].asNumber() - 0.01) < 1e-9 && after["rotationBits"].asNumber() == 10.0 &&
              offline.call("Network.protocol").asNumber() == 3.0,
          "Network.configure cambia solo lo que se pone");
    Value odd = Value::object();
    odd.set("rotationBits", 1.0e30);
    odd.set("snapshotRate", std::nan(""));
    offline.call("Network.configure", {odd});
    const Value fixed = offline.call("Network.settings");
    check(fixed["rotationBits"].asNumber() == 15.0 && fixed["snapshotRate"].asNumber() == after["snapshotRate"].asNumber(),
          "Network.configure: rotationBits fuera de rango se queda en 6..15 y un NaN no cambia nada");

    // Partida: servidor y cliente con la API.
    server.call("Network.host", {Value(27815), Value(4)});
    server.call("Network.onPlayerJoined", {Value::function(kJoined)});
    server.call("Network.on", {Value("Estado"), Value::function(kChat)});
    check(server.call("Network.rpcPermission", {Value("Abrir"), Value("cualquiera")}).asString() == "cualquiera" &&
              server.call("Network.rpcPermission", {Value("Otro")}).asString() == "dueno",
          "Network.rpcPermission pone y lee (por defecto, dueno)");
    client.call("Network.connect", {Value("127.0.0.1"), Value(27815)});
    const auto step = [&] {
        server.frame();
        client.frame();
        for (const auto& [id, args] : server.take()) {
            if (id == kJoined) {
                server.call("Network.spawn", {Value("Prefabs/Bola"), Value(core::Vec3{0, 1, 0}), Value(args[0].get<int>())});
                server.call("Network.spawn", {Value("Prefabs/Bola"), Value(core::Vec3{5, 1, 0})});
            }
            if (id == kChat) server.log.push_back("estado " + server.value(args[0]).asString());
        }
        client.take();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    };
    const auto byOwner = [](Game& g, std::uint32_t owner) {
        ecs::Entity found;
        for (const auto h : g.world.registry().view<net::NetworkObject>()) {
            if (g.world.registry().get<net::NetworkObject>(h).owner == owner) found = g.world.wrap(h);
        }
        return found;
    };
    ecs::Entity mine, theirs;
    for (int i = 0; i < 300 && !(mine.valid() && theirs.valid() && byOwner(server, 2).valid()); ++i) {
        step();
        mine = byOwner(client, 2);
        theirs = byOwner(client, net::kServerId);
    }
    check(mine.valid() && theirs.valid(), "aparecen la bola del cliente y una del servidor");
    server.messages.clear();
    client.messages.clear();
    const Value self = mine.valid() ? Value::entity(mine.handle()) : Value::nil();
    check(client.call("Entity:rpc", {Value("Golpe"), Value("Todos"), Value(true), Value(10), Value("fuego")}, self).truthy(),
          "el cliente: bola:rpc(\"Golpe\", \"Todos\", true, 10, \"fuego\")");
    for (int i = 0; i < 100 && !(hasLog(server.messages, "Golpe") && hasLog(client.messages, "Golpe")); ++i) step();
    check(hasLog(server.messages, "OnNetRpc") && hasLog(server.messages, "\"fuego\"") && hasLog(client.messages, "\"Golpe\""),
          "llega como OnNetRpc a los scripts del objeto en el servidor y en el cliente");
    std::string payload;
    for (const std::string& m : server.messages) {
        if (m.rfind("OnNetRpc ", 0) == 0) payload = m.substr(9);
    }
    const json j = json::parse(payload, nullptr, false);
    check(!j.is_discarded() && j["name"] == "Golpe" && j["from"] == 2 && j["args"].is_array() && j["args"].size() == 2 &&
              j["args"][0] == 10,
          "con {name, args, from} (lo que leen onRpc / onNetRpc del SDK)");
    // RPC publicos del componente (los aplica el servidor al crear el objeto).
    const Value other = theirs.valid() ? Value::entity(theirs.handle()) : Value::nil();
    server.messages.clear();
    client.call("Entity:rpc", {Value("Tocar"), Value("Servidor")}, other);
    client.call("Entity:rpc", {Value("Patear"), Value("Servidor")}, other);
    for (int i = 0; i < 100 && !(hasLog(server.messages, "Tocar") && hasLog(server.log, "Patear")); ++i) step();
    check(hasLog(server.messages, "\"Tocar\"") && !hasLog(server.messages, "\"Patear\"") && hasLog(server.log, "rechazado"),
          "en una bola del servidor: Tocar (publico en el NetworkObject) pasa, Patear no");
    // Modo de envio.
    check(client.call("Network.send", {Value("Estado"), Value("listo"), Value("server"), Value("secuenciado")}).truthy(),
          "Network.send con modo secuenciado");
    for (int i = 0; i < 100 && !hasLog(server.log, "estado listo"); ++i) step();
    check(hasLog(server.log, "estado listo"), "llega a Network.on del servidor");
    check(!client.call("Network.send", {Value("Estado"), Value("x"), Value(), Value("rarisimo")}).truthy() &&
              hasLog(client.log, "modo no valido"),
          "un modo que no existe da error");
    const Value st = server.call("Network.stats");
    check(st["protocol"].asNumber() == 2.0 && st["rpcReceived"].asNumber() >= 2.0 && st["rpcRejected"].asNumber() >= 1.0,
          "Network.stats con protocolo y RPC");
    client.scripts.shutdownNetwork();
    server.scripts.shutdownNetwork();
    server.scripts.stop();
    client.scripts.stop();
    offline.scripts.stop();
    std::filesystem::remove_all(root);
}

// Cliente con deltas y paquetes hechos a mano (receiveForTest): lo que la red
// de verdad hace de vez en cuando (una instantanea antes del spawn o despues
// del despawn, una base perdida) con la hora del servidor de muchos dias.
void testSnapshotClientEdges() {
    std::printf("\nCliente con deltas: antes del spawn, despues del despawn\n");
    const auto put32 = [](std::string& p, std::uint32_t v) {
        for (int i = 0; i < 4; ++i) p.push_back(static_cast<char>((v >> (8 * i)) & 0xff));
    };
    const auto putD = [](std::string& p, double v) {
        std::uint64_t bits = 0;
        std::memcpy(&bits, &v, sizeof(bits));
        for (int i = 0; i < 8; ++i) p.push_back(static_cast<char>((bits >> (8 * i)) & 0xff));
    };
    const auto putF = [&put32](std::string& p, float v) {
        std::uint32_t bits = 0;
        std::memcpy(&bits, &v, sizeof(bits));
        put32(p, bits);
    };
    const std::uint64_t identity = net::packRotation(core::Quat{}, 10);
    // kSnapshot `seq` a la hora `t`, con una entrada entera (posicion en mm) o vacia.
    const auto snapshot = [&](std::uint32_t seq, double t, std::uint32_t id, const std::int64_t* mm) {
        std::string p(1, '\x0f');
        put32(p, seq);
        putD(p, t);
        if (mm != nullptr) {
            net::putVarint(p, id);
            p.push_back('\x06');  // entera: posicion y giro
            for (int i = 0; i < 3; ++i) net::putVarint(p, net::zigzag(mm[i]));
            for (int i = 0; i < 4; ++i) p.push_back(static_cast<char>((identity >> (8 * i)) & 0xff));
        }
        return p;
    };
    // kSnapshot con una diferencia de posicion sobre la instantanea `seq - age`.
    const auto delta = [&](std::uint32_t seq, double t, std::uint32_t id, std::uint8_t age) {
        std::string p(1, '\x0f');
        put32(p, seq);
        putD(p, t);
        net::putVarint(p, id);
        p.push_back('\x03');
        p.push_back(static_cast<char>(age));
        for (int i = 0; i < 3; ++i) net::putVarint(p, net::zigzag(5));
        return p;
    };
    const auto transformOf = [](const std::vector<NetEvent>& events, std::uint32_t id) -> const NetEvent* {
        for (const NetEvent& e : events) {
            if (e.type == NetEvent::Type::Transform && e.net_id == id) return &e;
        }
        return nullptr;
    };
    net::NetworkSession c;
    c.overrideProtocol(net::kProtocolDelta);
    const auto receive = [&c](const std::string& p) { c.receiveForTest(net::NetRole::Client, net::kServerId, p); };
    {
        std::string welcome(1, '\x01');
        put32(welcome, 7);  // mi id
        put32(welcome, 1);  // jugadores: el servidor
        put32(welcome, net::kServerId);
        put32(welcome, net::kProtocolDelta);
        put32(welcome, net::kFeaturesAll);
        putD(welcome, 0.001);
        welcome.push_back('\x0a');
        putF(welcome, 20.0f);
        receive(welcome);
    }
    check(c.localId() == 7 && c.takeEvents().size() == 1, "dentro de un servidor con deltas (1 mm, 10 bits)");

    // Un servidor con 11 dias encendido: en float, 1000000,05 seria 1000000,0625.
    const double t1 = 1000000.05;
    const std::int64_t at1[3] = {1000, 2000, -3000};
    receive(snapshot(1, t1, 3, at1));
    check(c.snapshotObjects() == 1 && c.takeEvents().empty(), "una instantanea antes de su spawn se guarda (aun no hay objeto)");
    {
        std::string spawn(1, '\x05');
        put32(spawn, 3);
        put32(spawn, net::kServerId);
        put32(spawn, 4);
        spawn += "Caja";
        net::encodePosition(spawn, net::NetPosition{0.0, 0.0, 0.0});
        for (const float f : {0.0f, 0.0f, 0.0f, 1.0f}) putF(spawn, f);
        receive(spawn);
    }
    std::vector<NetEvent> events = c.takeEvents();
    const NetEvent* moved = transformOf(events, 3);
    check(moved != nullptr && std::abs(moved->position.x - 1.0) < 1e-9 && std::abs(moved->position.z + 3.0) < 1e-9,
          "al llegar el spawn se aplica su estado");
    check(moved != nullptr && moved->time == t1,
          "con la hora del servidor (como las demas instantaneas del objeto) y en doble precision");
    const std::int64_t at2[3] = {1500, 2000, -3000};
    receive(snapshot(4, t1 + 0.15, 3, at2));
    events = c.takeEvents();
    moved = transformOf(events, 3);
    check(moved != nullptr && moved->time == t1 + 0.15 && std::abs(moved->position.x - 1.5) < 1e-9,
          "las siguientes, igual (la hora exacta de cada una)");

    receive(delta(5, t1 + 0.2, 3, 2));  // sobre la 3, que no llego
    check(c.pendingResyncs() == 1 && c.stats().entries_missing_base == 1, "un delta sin su base: lo pide entero");
    {
        std::string despawn(1, '\x06');
        put32(despawn, 3);
        receive(despawn);
    }
    check(c.pendingResyncs() == 0 && c.snapshotObjects() == 0, "con su despawn deja de pedirlo y lo olvida");
    receive(delta(6, t1 + 0.25, 3, 1));
    check(c.pendingResyncs() == 0 && c.snapshotObjects() == 0,
          "un delta que llega despues del despawn no se pide (no se pediria sin fin en cada ack)");
    receive(snapshot(7, t1 + 0.3, 3, at1));
    check(c.snapshotObjects() == 1 && transformOf(c.takeEvents(), 3) == nullptr,
          "una entera que llega despues del despawn se guarda un rato (podria ser un spawn que aun no llego)...");
    for (std::uint32_t seq = 8; seq < 1600; ++seq) receive(snapshot(seq, t1 + seq * 0.05, 0, nullptr));
    // 5 + 1592 instantaneas; la limpieza (cada 256) quita lo de mas de 1024 instantaneas sin objeto.
    check(c.snapshotObjects() == 0 && c.stats().snapshots_received == 1597, "...y luego se olvida (en una partida larga no crece)");
}

}  // namespace

int main() {
    std::printf("Valores\n");
    {
        NetValue table;
        table.type = NetValue::Type::Table;
        table.entries.emplace_back(NetValue::str("vida"), NetValue::num(87.5));
        table.entries.emplace_back(NetValue::num(1), NetValue::vec3(core::Vec3{1.0f, 2.0f, 3.0f}));
        NetValue inner;
        inner.type = NetValue::Type::Table;
        inner.entries.emplace_back(NetValue::str("ok"), NetValue::boolean(true));
        table.entries.emplace_back(NetValue::str("anidada"), inner);
        std::string bytes;
        net::encodeValue(bytes, table);
        NetValue back;
        std::size_t at = 0;
        check(net::decodeValue(bytes, at, back) && back == table && at == bytes.size(), "tabla anidada con numeros, texto, Vec3 y bool");
        std::string cut = bytes.substr(0, bytes.size() - 3);
        at = 0;
        check(!net::decodeValue(cut, at, back), "un paquete cortado se rechaza");
        std::string huge;
        huge.push_back(static_cast<char>(NetValue::Type::Table));
        huge.append("\xff\xff\xff\x7f", 4);
        at = 0;
        check(!net::decodeValue(huge, at, back), "una tabla con 2.000 millones de entradas falsas se rechaza");
    }

    std::printf("\nPosiciones absolutas (protocolo %u)\n", static_cast<unsigned>(net::kProtocolVersion));
    {
        const auto roundTrip = [](const net::NetPosition& p, net::NetPosition& out) {
            std::string bytes;
            net::encodePosition(bytes, p);
            std::size_t at = 0;
            return net::decodePosition(bytes, at, out) && at == bytes.size() && bytes.size() == 18;
        };
        net::NetPosition back;
        check(roundTrip(net::NetPosition{1.0, 2.0, 3.0}, back) && back == net::NetPosition(1.0, 2.0, 3.0),
              "cerca del origen, exacta (18 bytes)");
        check(roundTrip(net::NetPosition{-1.0, -0.5, -1024.0}, back) && back == net::NetPosition(-1.0, -0.5, -1024.0),
              "negativas y en el borde de un sector");
        check(roundTrip(net::NetPosition{5000000.25, 12.5, -3000000.75}, back) &&
                  back == net::NetPosition(5000000.25, 12.5, -3000000.75),
              "a 5.000 km, exacta");
        check(roundTrip(net::NetPosition{2500000.123, 0.001, -987654.321}, back) && std::abs(back.x - 2500000.123) < 1e-4 &&
                  std::abs(back.y - 0.001) < 1e-6 && std::abs(back.z + 987654.321) < 1e-4,
              "a 2.500 km, menos de 0,1 mm de error (un float a esa distancia: 25 cm)");
        check(net::distanceBetween(net::NetPosition{1e6, 0.0, 0.0}, net::NetPosition{1e6 + 3.0, 4.0, 0.0}) == 5.0,
              "distancia en doble precision");
        std::string bytes;
        net::encodePosition(bytes, net::NetPosition{1.0, 2.0, 3.0});
        bytes.pop_back();
        std::size_t at = 0;
        check(!net::decodePosition(bytes, at, back), "una posicion cortada se rechaza");
    }

    const std::uint16_t port = 27777;
    Peer server, a, b;
    std::string error;
    std::printf("\nConexion\n");
    check(server.session.host(port, 8, &error), ("el servidor abre el puerto " + error).c_str());
    check(server.session.isServer() && server.session.localId() == net::kServerId, "el servidor es el jugador 1");
    check(a.session.connect("127.0.0.1", port, &error), "el cliente A conecta");
    check(until({&server, &a}, [&] { return a.session.connected(); }), "A recibe su id");
    check(a.session.localId() == 2 && a.find(NetEvent::Type::Connected) != nullptr, "A es el jugador 2 (evento Connected)");
    check(server.find(NetEvent::Type::PlayerJoined) != nullptr && server.session.players().size() == 2, "el servidor ve entrar a A");

    std::printf("\nVersion del protocolo\n");
    {
        Peer old;
        old.session.overrideProtocol(1);  // un juego de antes (posiciones en float locales)
        check(old.session.connect("127.0.0.1", port, &error), "un cliente de otra version intenta entrar...");
        const NetEvent* out = nullptr;
        until({&server, &a, &old}, [&] {
            out = old.find(NetEvent::Type::Disconnected);
            return out != nullptr;
        });
        check(out != nullptr && out->text.find("version") != std::string::npos, "...y el servidor lo rechaza con el motivo");
        check(!old.session.connected() && server.session.players().size() == 2, "no cuenta como jugador");
        for (int i = 0; i < 10; ++i) server.pump();
        int left = 0;
        for (const NetEvent& e : server.events) left += e.type == NetEvent::Type::PlayerLeft ? 1 : 0;
        check(left == 0, "y su desconexion no avisa de ninguna salida");
    }

    std::printf("\nObjetos\n");
    const std::uint32_t box = server.session.spawn("Prefabs/Caja", core::Vec3{1, 2, 3}, core::Quat{}, net::kServerId);
    const std::uint32_t avatar_a = server.session.spawn("Prefabs/Jugador", core::Vec3{0, 0, 0}, core::Quat{}, 2);
    server.session.setVar(box, "color", NetValue::str("rojo"));
    check(until({&server, &a}, [&] { return a.session.object(avatar_a) != nullptr && a.find(NetEvent::Type::Var, "color") != nullptr; }),
          "A recibe los dos objetos y la variable");
    const NetEvent* spawn = a.find(NetEvent::Type::Spawn);
    check(spawn != nullptr && spawn->text == "Prefabs/Caja" && spawn->position.y == 2.0f, "con su prefab y su posicion");
    check(a.session.owns(avatar_a) && !a.session.owns(box), "A es dueno de su jugador, no de la caja");

    // A mueve su jugador; tambien intenta mover la caja (no es suya).
    a.session.sendTransform(avatar_a, core::Vec3{5, 0, 0}, core::Quat{});
    a.session.sendTransform(box, core::Vec3{99, 99, 99}, core::Quat{});
    check(until({&server, &a}, [&] { return server.find(NetEvent::Type::Transform) != nullptr; }), "el servidor recibe la posicion de A");
    check(server.session.object(avatar_a)->position.x == 5.0f, "y la guarda");
    check(server.session.object(box)->position.x == 1.0f, "la caja no se mueve: A no es su dueno");

    std::printf("\nEntrar tarde y mensajes\n");
    check(b.session.connect("127.0.0.1", port, &error), "el cliente B conecta tarde");
    check(until({&server, &a, &b}, [&] {
              return b.session.connected() && b.session.object(avatar_a) != nullptr &&
                     b.find(NetEvent::Type::Var, "color") != nullptr;
          }),
          "B recibe los objetos que ya habia, su variable...");
    check(b.session.object(avatar_a)->position.x == 5.0f, "...y la ultima posicion del jugador de A");
    check(a.find(NetEvent::Type::PlayerJoined) != nullptr, "A ve entrar a B");
    check(b.session.players().size() == 3, "B conoce a los 3 jugadores");

    a.events.clear();
    b.events.clear();
    server.events.clear();
    NetValue hello;
    hello.type = NetValue::Type::Table;
    hello.entries.emplace_back(NetValue::str("texto"), NetValue::str("hola"));
    a.session.send("chat", hello);  // a todos
    check(until({&server, &a, &b}, [&] { return server.find(NetEvent::Type::Message, "chat") && b.find(NetEvent::Type::Message, "chat"); }),
          "un mensaje de A a todos llega al servidor y a B");
    check(b.find(NetEvent::Type::Message, "chat")->peer == 2, "B sabe que lo mando A (el servidor lo reenvia)");
    check(a.find(NetEvent::Type::Message, "chat") == nullptr, "a A no le vuelve su propio mensaje");
    b.session.send("privado", NetValue::num(7), 2);
    check(until({&server, &a, &b}, [&] { return a.find(NetEvent::Type::Message, "privado") != nullptr; }), "B manda solo a A");
    check(server.find(NetEvent::Type::Message, "privado") == nullptr, "el servidor lo reenvia sin quedarselo");
    server.session.send("ronda", NetValue::num(3));
    check(until({&server, &a, &b}, [&] { return a.find(NetEvent::Type::Message, "ronda") && b.find(NetEvent::Type::Message, "ronda"); }),
          "el servidor manda a todos");

    // Variable del dueno: llega a todos.
    a.session.setVar(avatar_a, "vida", NetValue::num(50));
    check(until({&server, &a, &b}, [&] { return b.find(NetEvent::Type::Var, "vida") != nullptr; }), "la variable de A llega a B por el servidor");

    // Lejos del origen: la posicion absoluta llega entera (antes, un float
    // local: a 2.500 km, pasos de 25 cm; y cada equipo con su origen).
    a.session.sendTransform(avatar_a, net::NetPosition{2500000.125, 10.0, -1500000.5}, core::Quat{});
    check(until({&server, &a, &b}, [&] {
              const net::NetObject* o = b.session.object(avatar_a);
              return o != nullptr && o->position.x > 1.0e6;
          }),
          "una posicion a 2.500 km llega a B por el servidor");
    const net::NetObject* far = b.session.object(avatar_a);
    check(far != nullptr && far->position == net::NetPosition(2500000.125, 10.0, -1500000.5) &&
              server.session.object(avatar_a)->position == far->position,
          "exacta en el servidor y en B");

    std::printf("\nSalidas y escena\n");
    b.events.clear();
    a.session.close();
    check(until({&server, &b}, [&] { return b.find(NetEvent::Type::PlayerLeft) != nullptr && b.find(NetEvent::Type::Despawn) != nullptr; }),
          "al irse A, B lo ve salir y su jugador desaparece");
    check(server.session.object(avatar_a) == nullptr && server.session.object(box) != nullptr, "la caja del servidor sigue");
    server.session.loadScene("Nivel2");
    check(until({&server, &b}, [&] { return b.find(NetEvent::Type::Scene, "Nivel2") != nullptr; }), "el servidor manda cargar otra escena");
    check(b.session.objects().empty(), "y los objetos se olvidan");
    server.session.close();
    check(until({&b}, [&] { return b.find(NetEvent::Type::Disconnected) != nullptr; }), "al cerrar el servidor, B se entera");
    check(!b.session.connected(), "B queda desconectado");

    Peer lost;
    check(lost.session.connect("127.0.0.1", 27779, &error), "conectar a un puerto sin servidor...");
    bool gave_up = false;
    for (int i = 0; i < 1200 && !gave_up; ++i) {  // ENet se rinde en unos segundos
        lost.pump();
        gave_up = lost.find(NetEvent::Type::Disconnected) != nullptr;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    check(gave_up, "...acaba en Disconnected (no se queda colgado)");

    testScripts();
    testFarOrigin();
    testQuantization();
    testDeltaReplication();
    testBudgetAndInterest();
    testDeltaVersions();
    testRpc();
    testLegacyPeers();
    testScriptRpc();
    testSnapshotClientEdges();
    std::printf("\n%d comprobaciones, %d fallos\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
