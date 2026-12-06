#ifndef CRAMION_CORE_NET_NETWORK_H
#define CRAMION_CORE_NET_NETWORK_H

// Multijugador: una sesion de red (servidor o cliente) sobre UDP con ENet.
//
//   Servidor   Network.host(puerto): escucha y ademas juega (es el jugador 1).
//   Cliente    Network.connect(ip, puerto): recibe su id (2, 3...) al entrar.
//
// Todo pasa por el servidor: un cliente manda al servidor y este reenvia a los
// demas (y dice quien lo mando). Asi los clientes no necesitan verse entre
// si y el servidor puede comprobar lo que llega.
//
// Mensajes     nombre + un valor (nil, bool, numero, texto, Vec3 o una
//              tabla de ellos), fiables y en orden.
// Objetos      el servidor crea (spawn) un prefab en todos con un id de red y
//              un dueno (un jugador o el servidor). El dueno manda su posicion
//              y giro (sin fiabilidad: el ultimo que llega manda) y sus
//              variables de red (fiables); el servidor solo acepta lo que
//              manda el dueno de verdad. Los que entran tarde reciben todos
//              los objetos, su ultima posicion y sus variables.
// Salidas      si un jugador se va, sus objetos desaparecen en todos.
// Netcode      cada posicion lleva la hora del dueno (interpolacion con
//              bufer en los demas, como Source/Overwatch) y el giro va
//              comprimido (smallest three, 4 bytes). El servidor solo reenvia
//              a cada jugador lo que tiene cerca (relevancia), rechaza
//              movimientos imposibles (velocidad maxima: corrige al dueno) y
//              guarda un segundo y medio de historia para la compensacion de
//              lag (positionAt). CVars net.SimLatencyMs / net.SimJitterMs /
//              net.SimLossPercent simulan una red mala para probar.
//
// La sesion no sabe nada del ECS: da eventos (takeEvents) y el sistema de
// scripts crea, mueve y borra las entidades.
//
// Posiciones absolutas (protocolo 2): cada equipo tiene su origen flotante
// (a mas de 2 km de la camara el mundo se desplaza en pasos de 1024 m) y sus
// posiciones locales no valen en los demas. Por eso la sesion solo trabaja con
// posiciones absolutas en doble precision (NetPosition = origen + local, la
// convierte el sistema de scripts) y por la red van relativas a un sector de
// 1024 m: el sector en 3 x int16 y el resto en 3 x float (18 bytes; ~0,06 mm
// de precision en cualquier sitio hasta +-33.000 km). Al conectar, el cliente
// manda su version del protocolo (el dato de conexion de ENet) y el servidor
// rechaza las distintas con un motivo claro; el Welcome lleva la del
// servidor (un cliente nuevo no se queda con un servidor viejo). Los valores
// Vec3 de los mensajes (NetValue) siguen siendo float tal cual: para mandar
// una posicion del mundo en un mensaje, mejor en coordenadas absolutas
// (Scene.toAbsolute: tres numeros en doble precision) o relativas a algo.
//
// 3.0 (todo apagado por defecto: sin usarlo, por la red va lo mismo que en
// 2.8 y un servidor 2.8 o el de Node de Horizonz siguen sirviendo):
// RPC          rpc(objeto, nombre, destino, fiable, argumentos): Servidor,
//              Dueno, Todos, Otros o un Cliente. Pasa por el servidor, que
//              valida quien lo pide (por defecto solo el dueno del objeto;
//              setRpcPermission y los RPC publicos del objeto lo abren) y
//              limita cuantos por segundo manda cada conexion.
// Modos        send(..., SendMode): fiable (lo de siempre), no fiable (puede
//              perderse o desordenarse, nunca atasca) o secuenciado (no
//              fiable y solo el mas nuevo de cada nombre y remitente).
// Capacidades  con el protocolo 2, el Welcome de un servidor 3.0 lleva al
//              final lo que sabe hacer (un servidor viejo no lo manda) y el
//              cliente 3.0 contesta con lo suyo (Hello); a quien no lo sabe
//              se le manda lo de antes (o nada, si es un RPC, con un aviso).
// Deltas       NetSettings::delta (CVar net.Replication 1): protocolo 3. El
//              servidor manda instantaneas de los objetos a cada cliente con
//              solo lo que cambio respecto al ultimo estado que ese cliente
//              confirmo (ack), con la posicion cuantizada (precision
//              configurable) y el giro en smallest three de N bits; cada
//              conexion tiene un presupuesto de bytes por segundo que se
//              reparte por prioridad (cerca del jugador del cliente y tiempo
//              sin mandarse) y solo va lo que esta en su radio de interes.
//              Cliente y servidor tienen que usar el mismo protocolo: si no,
//              el que entra recibe Disconnected con el motivo claro.
// Fuera de este bloque (ver docs/red.html): prediccion y reconciliacion del
// cliente y compensacion de lag por hueso.

#include <CramionFX/core/Math.h>

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace cramion::net {

// Un valor de los scripts que viaja por la red.
struct NetValue {
    enum class Type : std::uint8_t { Nil = 0, Bool = 1, Number = 2, String = 3, Vec3 = 4, Table = 5 };
    Type type = Type::Nil;
    bool flag = false;
    double number = 0.0;
    std::string text;
    core::Vec3 vector{};
    std::vector<std::pair<NetValue, NetValue>> entries;  // tabla: clave -> valor

    // Fuera de linea (en Network.cpp): el par de la tabla necesita el tipo
    // completo y libstdc++ lo comprueba al generar los implicitos aqui dentro.
    NetValue();
    NetValue(const NetValue& other);
    NetValue(NetValue&& other) noexcept;
    NetValue& operator=(const NetValue& other);
    NetValue& operator=(NetValue&& other) noexcept;
    ~NetValue();

    static NetValue boolean(bool b);
    static NetValue num(double n);
    static NetValue str(std::string s);
    static NetValue vec3(const core::Vec3& v);
    bool operator==(const NetValue& other) const;
};

// Binario compacto (tambien lo usan las pruebas).
void encodeValue(std::string& out, const NetValue& value);
bool decodeValue(const std::string& in, std::size_t& at, NetValue& out, int depth = 0);

// Posicion absoluta del mundo en doble precision (origen flotante + local).
// Se construye desde un Vec3 (cerca del origen, o ya absoluta) para que el
// codigo de antes siga valiendo.
struct NetPosition {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
    NetPosition() = default;
    NetPosition(double px, double py, double pz) : x(px), y(py), z(pz) {}
    NetPosition(const core::Vec3& v) : x(v.x), y(v.y), z(v.z) {}  // NOLINT: implicita a proposito
    core::Vec3 toVec3() const { return core::Vec3{static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)}; }
    friend bool operator==(const NetPosition&, const NetPosition&) = default;
};
// Distancia entre dos posiciones absolutas (en doble precision).
double distanceBetween(const NetPosition& a, const NetPosition& b);

// Version del protocolo de red. 1: posiciones en float locales (sin
// version). 2: posiciones absolutas por sector y version al conectar (la de
// siempre, por defecto). 3: replicacion por deltas (NetSettings::delta).
inline constexpr std::uint32_t kProtocolVersion = 2;
inline constexpr std::uint32_t kProtocolDelta = 3;
inline constexpr double kSectorSize = 1024.0;  // metros por sector (el paso del origen flotante)
// Por la red: sector (3 x int16) + resto (3 x float). Tambien lo usan las pruebas.
void encodePosition(std::string& out, const NetPosition& p);
bool decodePosition(const std::string& in, std::size_t& at, NetPosition& out);

inline constexpr std::uint32_t kServerId = 1;   // el servidor es el jugador 1
inline constexpr std::uint32_t kEveryone = 0;   // destino: todos (menos quien lo manda)
inline constexpr std::uint16_t kDefaultPort = 7777;
inline constexpr int kConnectTimeoutSeconds = 6;  // conectar: si no responde, Disconnected

enum class NetRole { None, Server, Client };

// --- 3.0 ---------------------------------------------------------------------

// Como viaja un mensaje: fiable y en orden (lo de siempre), no fiable (puede
// perderse o llegar desordenado; nunca atasca a los demas) o secuenciado (no
// fiable y, de cada nombre y remitente, solo el mas nuevo: los viejos que
// llegan tarde se tiran). Para lo frecuente (estados que se repiten).
enum class SendMode : std::uint8_t { Reliable = 0, Unreliable = 1, Sequenced = 2 };

// A quien va un RPC. Client: el jugador `client` (el servidor es kServerId).
enum class RpcTarget : std::uint8_t { Server = 0, Owner = 1, All = 2, Others = 3, Client = 4 };
// Quien puede pedir un RPC que pasa por el servidor (el servidor siempre puede).
enum class RpcPermission : std::uint8_t { Owner = 0, Anyone = 1, ServerOnly = 2 };

// Lo que sabe hacer el otro lado (capacidades: ver el comentario de arriba).
inline constexpr std::uint32_t kFeatureRpc = 1u << 0;
inline constexpr std::uint32_t kFeatureSendModes = 1u << 1;
inline constexpr std::uint32_t kFeaturesAll = kFeatureRpc | kFeatureSendModes;

// Ajustes de una sesion (antes de host/connect). Si no se configuran, salen
// de las CVars net.* (fromCVars) al abrir la partida.
struct NetSettings {
    bool delta = false;                  // replicacion por deltas (protocolo 3); false = la de siempre (2)
    double position_precision = 0.001;   // m por paso de la posicion cuantizada (protocolo 3)
    int rotation_bits = 10;              // bits por componente del giro (smallest three, 6..15)
    float snapshot_rate = 20.0f;         // instantaneas por segundo (servidor, protocolo 3)
    float bandwidth = 64000.0f;          // bytes/s por conexion para las instantaneas (0 = sin limite)
    float interest_radius = 0.0f;        // m: objetos mas lejos del jugador no se mandan (0 = todos)
    float priority_distance = 25.0f;     // m: a esta distancia un objeto pesa la mitad
    float rpc_rate = 60.0f;              // RPC por segundo que acepta el servidor de cada conexion (0 = sin limite)
    std::uint32_t rpc_max_bytes = 8192;  // tamano maximo de un RPC (nombre + argumentos)
    static NetSettings fromCVars();
    std::uint32_t protocol() const { return delta ? kProtocolDelta : kProtocolVersion; }
};

// Contadores de la sesion (Network.stats y las pruebas).
struct NetStats {
    // Instantaneas (protocolo 3).
    std::uint64_t snapshots_sent = 0;
    std::uint64_t snapshot_bytes = 0;
    std::uint64_t entries_full = 0;       // objetos mandados enteros (sin base confirmada)
    std::uint64_t entries_delta = 0;      // objetos mandados como diferencia
    std::uint64_t entries_unchanged = 0;  // no se mandaron: el cliente ya los tiene
    std::uint64_t entries_deferred = 0;   // esperan: no cabian en el presupuesto
    std::uint64_t entries_out_of_interest = 0;
    std::uint64_t acks_received = 0;
    std::uint64_t resyncs = 0;            // el cliente pidio el estado entero (le faltaba la base)
    std::uint64_t snapshots_received = 0;
    std::uint64_t entries_applied = 0;
    std::uint64_t entries_missing_base = 0;
    // RPC.
    std::uint64_t rpc_sent = 0;
    std::uint64_t rpc_received = 0;   // ejecutados aqui
    std::uint64_t rpc_rejected = 0;   // el servidor no los acepto (permiso, limite, tamano, objeto)
    std::uint64_t rpc_rate_limited = 0;
    // Mensajes secuenciados viejos que se tiraron.
    std::uint64_t stale_dropped = 0;
    // Paquetes de un tipo que no se entiende (de un motor mas nuevo, o rotos).
    std::uint64_t unknown_packets = 0;
};

// Cuantizacion (protocolo 3, tambien la usan las pruebas): la posicion en
// pasos de `precision` metros y el giro en smallest three de `bits` por
// componente (2 bits dicen cual se reconstruye).
std::int64_t quantizeCoord(double v, double precision);
double dequantizeCoord(std::int64_t q, double precision);
std::uint64_t packRotation(const core::Quat& q, int bits);
core::Quat unpackRotation(std::uint64_t packed, int bits);
// Enteros de longitud variable (7 bits por byte) y zigzag (los negativos pequenos, cortos).
void putVarint(std::string& out, std::uint64_t v);
bool getVarint(const std::string& in, std::size_t& at, std::uint64_t& v);
inline std::uint64_t zigzag(std::int64_t v) { return (static_cast<std::uint64_t>(v) << 1) ^ static_cast<std::uint64_t>(v >> 63); }
inline std::int64_t unzigzag(std::uint64_t v) { return static_cast<std::int64_t>(v >> 1) ^ -static_cast<std::int64_t>(v & 1); }
// "Todos", "Otros"... (avisos y pruebas).
const char* rpcTargetName(RpcTarget target);

struct NetEvent {
    enum class Type {
        Connected,     // cliente: dentro (peer = mi id)
        Disconnected,  // cliente: fuera (text = motivo); servidor: cerrado
        PlayerJoined,  // peer = el que entra
        PlayerLeft,    // peer = el que sale
        Message,       // peer = quien lo manda, text = nombre, value
        Spawn,         // net_id, owner, text = prefab, position, rotation
        Despawn,       // net_id
        Transform,     // net_id, position, rotation
        Var,           // net_id, text = clave, value
        Scene,         // text = escena que cargan todos
        Correction,    // net_id, position, rotation: el servidor corrige lo mio
        Voice,         // peer = quien habla, text = 20 ms de voz (mu-law)
        Rpc,           // net_id, peer = quien lo pidio, text = nombre, value = argumentos (lista)
        Warning,       // text = aviso para la consola (RPC rechazado, jugador de otra version...)
    };
    Type type = Type::Message;
    std::uint32_t peer = 0;
    std::uint32_t net_id = 0;
    std::uint32_t owner = 0;
    std::string text;
    NetValue value;
    NetPosition position{};  // absoluta
    core::Quat rotation{};
    double time = 0.0;  // Transform: hora del dueno (s) cuando la mando
};

// Objeto replicado (lo que sabe la sesion de el).
struct NetObject {
    std::uint32_t owner = kServerId;
    std::string prefab;
    NetPosition position{};  // absoluta
    core::Quat rotation{};
    std::map<std::string, NetValue> vars;
    float relevance = 0.0f;  // servidor: solo a jugadores a menos de esto (0 = a todos)
    float max_speed = 0.0f;  // servidor: m/s maximos del dueno (0 = sin comprobar)
    double last_time = -1.0; // servidor: hora local del ultimo movimiento aceptado
    float priority = 1.0f;   // servidor (protocolo 3): peso en el presupuesto (mas = mas a menudo)
    std::vector<std::string> public_rpcs;  // servidor: RPC que cualquier jugador puede pedir en este objeto
};

class NetworkSession {
public:
    NetworkSession();
    ~NetworkSession();
    NetworkSession(const NetworkSession&) = delete;
    NetworkSession& operator=(const NetworkSession&) = delete;

    // Servidor en `port` para `max_players` (contandose a si mismo).
    bool host(std::uint16_t port, int max_players, std::string* error = nullptr);
    // Cliente: conecta en segundo plano (llega Connected o Disconnected).
    bool connect(const std::string& address, std::uint16_t port, std::string* error = nullptr);
    // Cierra (avisando a los demas). Tambien lo hace el destructor.
    void close();

    // Recibe y manda lo pendiente. Una vez por frame.
    void update();
    // Eventos desde la ultima llamada.
    std::vector<NetEvent> takeEvents();

    NetRole role() const { return role_; }
    bool isServer() const { return role_ == NetRole::Server; }
    bool isClient() const { return role_ == NetRole::Client; }
    // Servidor abierto o cliente ya dentro (con id).
    bool connected() const;
    bool connecting() const { return role_ == NetRole::Client && local_id_ == 0; }
    std::uint32_t localId() const { return local_id_; }
    // Ids de todos los jugadores, incluido el local.
    std::vector<std::uint32_t> players() const;
    // Ida y vuelta en ms con ese jugador (el cliente solo conoce la del servidor).
    int ping(std::uint32_t player) const;

    // Mensaje a `target` (kEveryone = todos menos yo, kServerId = el servidor,
    // u otro id). Un cliente lo manda al servidor y este lo reenvia.
    void send(const std::string& name, const NetValue& value, std::uint32_t target = kEveryone);
    // ENVIO-RAPIDO: igual pero por el canal rapido (no fiable): estados periodicos (criaturas, aldeanos) que el
    // siguiente envio reemplaza; si se pierde uno no atasca a los fiables. Mantenerlo por debajo de ~1200 bytes
    // (mas grande, ENet lo trocea como fiable).
    void sendFast(const std::string& name, const NetValue& value, std::uint32_t target = kEveryone);

    // --- Objetos (el spawn y el despawn, solo el servidor) ---
    // Devuelve el id de red (0 si no es servidor). No genera evento local: el
    // servidor ya crea la entidad.
    // Posiciones absolutas (NetPosition: origen del mundo + local).
    std::uint32_t spawn(const std::string& prefab, const NetPosition& position, const core::Quat& rotation,
                        std::uint32_t owner = kServerId);
    void despawn(std::uint32_t net_id);
    // Posicion y giro (solo el dueno; sin fiabilidad).
    void sendTransform(std::uint32_t net_id, const NetPosition& position, const core::Quat& rotation);
    // Variable de red (solo el dueno o el servidor; fiable).
    void setVar(std::uint32_t net_id, const std::string& key, const NetValue& value);
    // Todos cargan una escena (solo el servidor): los objetos se olvidan.
    void loadScene(const std::string& scene);

    const std::map<std::uint32_t, NetObject>& objects() const { return objects_; }
    const NetObject* object(std::uint32_t net_id) const;
    // Soy yo quien manda en este objeto.
    bool owns(std::uint32_t net_id) const;

    // Chat de voz: un trozo (VoiceChat) a todos (sin fiabilidad).
    void sendVoice(const std::string& frame);

    // --- Netcode ---
    // Hora de la sesion (s desde que se abrio).
    double time() const;
    // Relevancia y velocidad maxima de un objeto (las usa el servidor).
    void setRelevance(std::uint32_t net_id, float meters);
    void setMaxSpeed(std::uint32_t net_id, float meters_per_second);
    // Compensacion de lag: donde estaba el objeto hace `seconds_ago` (en
    // este equipo; el servidor lo usa con el ping del que dispara).
    bool positionAt(std::uint32_t net_id, float seconds_ago, NetPosition& position, core::Quat& rotation) const;
    // Perdida de paquetes (0..1) con ese jugador.
    float packetLoss(std::uint32_t player) const;
    // Bytes por segundo (media del ultimo segundo).
    float sendRate() const { return send_rate_; }
    float receiveRate() const { return receive_rate_; }

    // Bytes enviados y recibidos desde que se abrio (estadisticas).
    std::uint64_t bytesSent() const { return bytes_sent_; }
    std::uint64_t bytesReceived() const { return bytes_received_; }

    // Pruebas: se presenta con otra version del protocolo (un juego viejo o
    // uno mas nuevo). Antes de connect / host.
    void overrideProtocol(std::uint32_t version) { protocol_override_ = protocol_ = version; }
    // El de la partida abierta (cerrada: el que usaria con sus ajustes).
    std::uint32_t protocol() const;

    // Pruebas y fuzzing (CramionCore/fuzz): procesa `data` como un paquete que
    // llega de `from` haciendo de `role`, sin red. Solo con la sesion cerrada:
    // lo que habria que reenviar no sale (no hay conexiones).
    void receiveForTest(NetRole role, std::uint32_t from, const std::string& data);

    // --- 3.0: ajustes, modos de envio, RPC y replicacion por deltas ---
    // Antes de host/connect (con la partida abierta vale para la siguiente).
    // Sin llamarla, host/connect toman NetSettings::fromCVars().
    void configure(const NetSettings& settings);
    // Los de la partida abierta (o los que se usaran en la siguiente).
    NetSettings settings() const;
    // Mensaje con modo de envio (send(nombre, valor, destino) es Reliable).
    // Con un servidor o un jugador que no conoce los modos (motor anterior),
    // los no fiables van como sendFast.
    void send(const std::string& name, const NetValue& value, std::uint32_t target, SendMode mode);
    // RPC del objeto `net_id`. args: lo que reciben (una lista). Ejecuta aqui
    // lo que toca (Todos, Dueno si soy yo...) como un evento Rpc y manda el
    // resto por el servidor. false (y `error`) si no se pudo.
    bool rpc(std::uint32_t net_id, const std::string& name, RpcTarget target, std::uint32_t client, const NetValue& args,
             bool reliable = true, std::string* error = nullptr);
    // Servidor: quien puede pedir ese RPC (por defecto solo el dueno del objeto).
    void setRpcPermission(const std::string& name, RpcPermission permission);
    RpcPermission rpcPermission(const std::string& name) const;
    // Todas vuelven a "solo el dueno" (los scripts que las pusieron se fueron).
    void clearRpcPermissions() { rpc_rules_.clear(); }
    // Servidor: RPC que cualquiera puede pedir en este objeto (sus RPC publicos).
    void setPublicRpcs(std::uint32_t net_id, std::vector<std::string> names);
    // Servidor (protocolo 3): peso del objeto en el presupuesto (1 = normal).
    void setPriority(std::uint32_t net_id, float priority);
    // Ese jugador (o el servidor, para un cliente) sabe hacer `feature`
    // (kFeatureRpc...). Con el protocolo 3, todos.
    bool supports(std::uint32_t player, std::uint32_t feature) const;
    const NetStats& stats() const { return stats_; }
    // Pruebas: se comporta como un motor 2.8 (sin capacidades: no las anuncia
    // ni contesta al Welcome). Antes de host/connect.
    void simulateLegacy(bool on) { legacy_ = on; }
    // Pruebas: cuanto espera el servidor el Hello de un cliente antes de
    // tratarlo como de una version anterior (s).
    void setHelloTimeout(double seconds) { hello_timeout_ = seconds; }
    // Pruebas (cliente, protocolo 3): objetos de los que guarda instantaneas
    // (las bases de los deltas) y cuantos pide enteros (le falta la base).
    std::size_t snapshotObjects() const;
    std::size_t pendingResyncs() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    NetRole role_ = NetRole::None;
    std::uint32_t local_id_ = 0;
    std::uint32_t next_net_id_ = 1;
    std::uint32_t protocol_ = kProtocolVersion;
    std::map<std::uint32_t, NetObject> objects_;
    std::vector<NetEvent> events_;
    std::uint64_t bytes_sent_ = 0;
    std::uint64_t bytes_received_ = 0;

    struct HistorySample {
        double time = 0.0;
        NetPosition position{};
        core::Quat rotation{};
    };
    std::map<std::uint32_t, std::vector<HistorySample>> history_;
    std::map<std::uint32_t, NetPosition> focus_;  // servidor: donde esta cada jugador
    struct Delayed {
        double at = 0.0;
        std::uint32_t to = 0;
        bool broadcast = false;
        std::uint32_t except = 0;
        std::string data;
        bool reliable = false;
    };
    std::vector<Delayed> delayed_;
    float send_rate_ = 0.0f;
    float receive_rate_ = 0.0f;
    double rate_time_ = 0.0;
    std::uint64_t rate_sent_ = 0;
    std::uint64_t rate_received_ = 0;
    void record(std::uint32_t net_id, const NetPosition& position, const core::Quat& rotation);
    void forwardTransform(const std::string& data, std::uint32_t from, std::uint32_t net_id);
    bool relevantTo(const NetObject& o, std::uint32_t player) const;
    void sendNow(std::uint32_t to, const std::string& data, bool reliable);
    void broadcastNow(const std::string& data, bool reliable, std::uint32_t except);

    void handlePacket(std::uint32_t from, const std::string& data);
    void sendRaw(std::uint32_t to, const std::string& data, bool reliable);
    void broadcastRaw(const std::string& data, bool reliable, std::uint32_t except = 0);
    void despawnOwnedBy(std::uint32_t player);

    // --- 3.0 ---
    NetSettings settings_{};               // los de la partida abierta
    NetSettings next_settings_{};          // configure(): los de la siguiente
    bool configured_ = false;              // configure() (si no, las CVars al abrir)
    std::uint32_t protocol_override_ = 0;  // overrideProtocol (pruebas)
    bool legacy_ = false;                  // simulateLegacy (pruebas)
    double hello_timeout_ = 2.0;
    std::uint32_t server_features_ = 0;    // cliente: lo que sabe hacer el servidor
    NetStats stats_{};
    std::map<std::string, RpcPermission> rpc_rules_;
    void applySettings();
    // Paquetes nuevos (RPC, modos) a un jugador: si aun no se sabe si los
    // entiende, esperan a su Hello; si no los entiende, `fallback` (o nada).
    void sendFeature(std::uint32_t to, std::uint32_t feature, const std::string& data, std::uint8_t channel,
                     std::uint32_t flags, const std::string& fallback = {}, bool fallback_reliable = false);
    void sendPacket(std::uint32_t to, const std::string& data, std::uint8_t channel, std::uint32_t flags);
    void deliverRpc(std::uint32_t from, std::uint32_t net_id, const std::string& name, const NetValue& args);
    void routeRpc(std::uint32_t from, std::uint32_t net_id, RpcTarget target, std::uint32_t client,
                  const std::string& packet, const std::string& name, const NetValue& args, bool reliable);
    void relayUser(std::uint32_t from, std::uint32_t target, SendMode mode, std::uint16_t seq, const std::string& name,
                   const NetValue& value);
    bool freshSequence(std::uint32_t from, const std::string& name, std::uint16_t seq);
    void warn(std::string text);
    // Protocolo 3: instantaneas del servidor, su lectura y los ack.
    void replicate();
    void readSnapshot(const std::string& data);
    void readSnapshotAck(std::uint32_t from, const std::string& data);
    void sendSnapshotAck();
};

}  // namespace cramion::net

#endif  // CRAMION_CORE_NET_NETWORK_H
